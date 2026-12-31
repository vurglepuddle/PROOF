// SPDX-License-Identifier: GPL-2.0-or-later
#include "plate-scene.h"

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <stdexcept>
#include <tuple>
#include <hb-ot.h>
#include "colors/spaces/base.h"
#include "display/cairo-utils.h"
#include "display/retained-samples.h"
#include "document.h"
#include "extension/internal/pdfoutput/overprint.h"
#include "libnrtype/font-instance.h"
#include "libnrtype/text-paint.h"
#include "object/even-stroke.h"
#include "object/fillable-path.h"
#include "object/knockout.h"
#include "object/gradient-perceptual.h"
#include "object/gradient-rendering.h"
#include "object/paint-visibility.h"
#include "object/sp-gradient.h"
#include "object/sp-clippath.h"
#include "object/sp-image.h"
#include "object/sp-item-group.h"
#include "object/sp-marker.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/sp-shape.h"
#include "object/sp-string.h"
#include "object/sp-symbol.h"
#include "object/sp-text.h"
#include "object/sp-tspan.h"
#include "object/sp-use.h"
#include "page-manager.h"
#include "preflight/text.h"
#include "style.h"
#include "util/uri.h"
#include "xml/href-attribute-helper.h"
#include "xml/node.h"

namespace Inkscape::Ink {

void PlatePath::append(cairo_t *cr) const
{
    feed_pathvector_to_cairo(cr, *path);
}

namespace {

#ifdef WITH_CAPYPDF
namespace PDF = Extension::Internal::PdfBuilder;
#endif

std::optional<PlatePen> pen(SPStyle const &style)
{
    if (style.stroke_extensions.hairline || style.vector_effect.stroke) return {};
    PlatePen p;
    p.width = style.stroke_width.computed;
    p.miter_limit = style.stroke_miterlimit.value;
    p.dashes = style.stroke_dasharray.get_computed();
    p.dash_offset = style.stroke_dashoffset.computed;
    if (!std::isfinite(p.width) || !std::isfinite(p.miter_limit) || p.miter_limit < 1 ||
        !std::isfinite(p.dash_offset) || p.dashes.size() > 65536 ||
        !std::ranges::all_of(p.dashes, [](double v) { return std::isfinite(v) && v >= 0; })) return {};
    switch (style.stroke_linecap.as_enum()) {
        case SP_STROKE_LINECAP_ROUND: p.cap = CAIRO_LINE_CAP_ROUND; break;
        case SP_STROKE_LINECAP_SQUARE: p.cap = CAIRO_LINE_CAP_SQUARE; break;
        case SP_STROKE_LINECAP_BUTT: p.cap = CAIRO_LINE_CAP_BUTT; break;
        default: return {};
    }
    switch (style.stroke_linejoin.as_enum()) {
        case SP_STROKE_LINEJOIN_ROUND: p.join = CAIRO_LINE_JOIN_ROUND; break;
        case SP_STROKE_LINEJOIN_BEVEL: p.join = CAIRO_LINE_JOIN_BEVEL; break;
        case SP_STROKE_LINEJOIN_MITER: p.join = CAIRO_LINE_JOIN_MITER; break;
        default: return {};
    }
    return p;
}

Geom::OptRect paint_bounds(PlatePath const &outline)
{
    auto box = outline.path->boundsFast();
    if (!box || !box->isFinite()) return {};
    if (auto const &pen = outline.pen) {
        // Include both a miter tip and the corner of a projecting square
        // cap. Expand before applying any non-uniform scale or shear.
        box->expandBy(0.5 * pen->width * std::max(1.5, pen->miter_limit));
    }
    return *box * outline.to_document;
}

// The PDF operand lists may have implicit caps. Compare all of their values
// with the end stops and compare the original offsets and midpoints exactly.
// The PDF writer omits zero-width pieces inside a ramp. At 0 or 1 it
// can insert a narrow constant piece instead, so still exclude those.
bool match_stops(InkGradient const &ramp, auto const &printed, auto matches)
{
    auto const lead = std::size_t(ramp.stops.front().offset > 0);
    auto const end = lead + ramp.stops.size();
    if (printed.size() != end + std::size_t(ramp.stops.back().offset < 1)) return false;
    for (std::size_t i = 0; i < printed.size(); ++i) {
        auto const &src = ramp.stops[std::clamp(i, lead, end - 1) - lead];
        auto const offset = i < lead ? 0. : i == end ? 1. : src.offset;
        if (printed[i].offset != offset || !(src.alpha >= 0 && src.alpha <= 1) ||
            !matches(src, i, i >= lead && i < end)) return false;
        if (i) {
            auto const previous = printed[i - 1].offset;
            if (offset < previous || (offset == previous && !(offset > 0 && offset < 1))) return false;
        }
    }
    return true;
}

bool matching_process(SPGradient const *gradient, InkGradient const &ramp)
{
    std::vector<double> midpoints;
    auto const printed = GradientRendering::pdf_vector(gradient, &midpoints);
    if (printed.stops.size() != midpoints.size()) return false;
    return match_stops(ramp, printed.stops, [&](auto const &src, std::size_t i, bool original) {
        auto const &stop = printed.stops[i];
        if (src.colour.source != SourceSpace::DeviceCMYK || src.colour.n_process != 4 ||
            !stop.color || stop.color->getOpacity() != src.alpha ||
            stop.color->getSpace()->getComponentType() != Colors::Space::Type::CMYK ||
            stop.color->getSpace() != printed.stops.front().color->getSpace() ||
            (original && src.midpoint != midpoints[i])) return false;
        for (unsigned c = 0; c < FirstSpot; ++c) {
            auto const tint = src.colour.process[c];
            if (!(tint >= 0 && tint <= 1 && std::abs((*stop.color)[c] - tint) <= 1e-9)) return false;
        }
        return true;
    });
}

bool matching_inks(SPGradient const *gradient, InkGradient const &ramp, InkTable const &table)
{
    auto const printed = GradientRendering::ink_ramp(gradient);
    if (!printed || !printed->cmyk || printed->inks.size() != ramp.spots.size()) return false;
    // PDF uses encounter order. The scene uses the table's IDs, which may
    // include other inks and must never be interpreted as component indices.
    std::vector<InkId> ids;
    for (auto const &ink : printed->inks) {
        auto const id = table.find(ink.name);
        if (!id || *id < FirstSpot || ink.name == "All" || ink.name == "None" ||
            ink.alternate.getOpacity() != 1 ||
            !std::binary_search(ramp.spots.begin(), ramp.spots.end(), *id) ||
            std::ranges::find(table.conflicts(), *id, &InkConflict::ink) != table.conflicts().end()) return false;
        ids.push_back(*id);
    }
    auto const used = printed->process_used();
    return match_stops(ramp, printed->stops, [&](auto const &src, std::size_t i, bool original) {
        auto const &stop = printed->stops[i];
        auto const &colour = src.colour;
        bool const spot = colour.source == SourceSpace::Separation;
        if (spot ? colour.spots.size() != 1 || colour.named_process
                 : colour.source != SourceSpace::DeviceCMYK || colour.n_process != 4) return false;
        if (stop.tints.size() != ids.size() || stop.opacity != src.alpha ||
            (original && stop.midpoint != src.midpoint)) return false;
        for (std::size_t j = 0; j < ids.size(); ++j) {
            auto const tint = spot && colour.spots.front().ink == ids[j] ? colour.spots.front().tint : 0.;
            if (!(tint >= 0 && tint <= 1 && std::abs(tint - stop.tints[j]) <= 1e-9)) return false;
        }
        for (unsigned c = 0; c < FirstSpot; ++c) {
            auto const tint = colour.process[c];
            if ((!used[c] && tint != 0) ||
                !(tint >= 0 && tint <= 1 && std::abs(tint - stop.process[c]) <= 1e-9)) return false;
        }
        return true;
    });
}

// Each placement gets its own transform, never a reference to the server.
// The PDF writer may convert stops, lift named inks or sample a different
// interpolation. Admit a Classic ramp only if its printed operands
// and the original press numbers agree.
std::optional<Geom::Affine> gradient_placement(SPShape const &shape, bool stroke, InkGradient const &ramp,
                                                InkTable const &table)
{
    auto const server = stroke ? shape.style->getStrokePaintServer() : shape.style->getFillPaintServer();
    auto const gradient = cast<SPGradient>(server);
    if (!gradient || (ramp.process && ramp.process != SourceSpace::DeviceCMYK) ||
        ramp.stops.size() < 2 || ramp.perceptual || PerceptualGradient::enabled(gradient) ||
        ramp.spread != SP_GRADIENT_SPREAD_PAD) return {};

    auto const &g = ramp.geometry;
    if (!std::ranges::all_of(g, [](double x) { return std::isfinite(x); })) return {};
    if (ramp.radial) {
        // Only a point focus inside the circle, without the writer's clamp.
        if (g.size() != 6 || !(g[2] > 0) || g[5] != 0 ||
            std::hypot(g[3] - g[0], g[4] - g[1]) > .999 * g[2]) return {};
    } else if (g.size() != 4 || (g[0] == g[2] && g[1] == g[3])) {
        return {};
    }

    auto const box = shape.geometricBounds();
    if (!box || !box->isFinite()) return {};
    auto matrix = gradient->gradientTransform;
    if (ramp.object_bbox) {
        if (box->hasZeroArea(0)) return {};
        matrix *= Geom::Affine(box->width(), 0, 0, box->height(), box->left(), box->top());
    }
    if (matrix.isSingular()) return {};
    matrix *= shape.i2doc_affine();
    if (matrix.isSingular()) return {};
    auto const inverse = matrix.inverse();
    for (unsigned i = 0; i < 6; ++i) if (!std::isfinite(inverse[i])) return {};

    if (ramp.spots.empty() ? !matching_process(gradient, ramp) : !matching_inks(gradient, ramp, table)) {
        return {};
    }
    return inverse;
}

struct Capture {
    PlateScene &scene;
    PaintResolver resolver;
    std::set<InkId> spots;
    unsigned items = 0;

    void unknown(SPItem const &item)
    {
        // The bounds of an unsupported item are an exclusion, never evidence
        // that the bounding rectangle is painted. No bound excludes the page.
        scene.ops.emplace_back(UnknownArea{item.visualBounds(item.i2doc_affine())});
    }

    // Bound the extra decoded storage independently of the page and tile
    // buffers. Only embedded samples already verified at load time qualify.
    std::size_t picture_budget = 128u << 20;

    void picture(SPImage const &image)
    {
        using Model = RasterPixels::Model;
        using State = SPImage::RetainedState;
        auto const node = image.getRepr();
        auto const href = node ? getHrefAttribute(*node).second : nullptr;
        auto const flags = PaintResolver::instance_overprint(image);
        if (!href || !image.pixbuf || image.missing || image.color_profile ||
            std::get<1>(extract_uri_data(href)) != Base64Data::RASTER ||
            !flags.unknown.empty() || flags.fill || flags.stroke) return unknown(image);
        auto const rendering = image.style->image_rendering.computed;
        bool const nearest = rendering == SP_CSS_IMAGE_RENDERING_PIXELATED ||
                             rendering == SP_CSS_IMAGE_RENDERING_CRISPEDGES ||
                             rendering == SP_CSS_IMAGE_RENDERING_OPTIMIZESPEED;
        if (!nearest && rendering != SP_CSS_IMAGE_RENDERING_AUTO) return unknown(image);

        // Match the PDF's fitted rectangle and clip to its viewport. In
        // particular, slice must keep the pixel spacing of the uncropped image.
        auto const w = image.pixbuf->width(), h = image.pixbuf->height();
        auto const viewport = image.bbox(Geom::identity(), SPItem::GEOMETRIC_BBOX);
        if (!viewport || w <= 0 || h <= 0) return unknown(image);
        auto const fitted = image.get_paintbox(w, h, viewport);
        if (!fitted || !fitted->isFinite() || fitted->hasZeroArea(0)) return unknown(image);
        auto const area = Geom::intersect(*viewport, *fitted);
        if (!area || area->hasZeroArea(0)) return;
        auto const tr = image.i2doc_affine();
        auto const pixels_to_doc = Geom::Scale(fitted->width() / w, fitted->height() / h) *
                                   Geom::Translate(fitted->min()) * tr;
        if (pixels_to_doc.isSingular()) return unknown(image);
        for (unsigned i = 0; i < 6; ++i) if (!std::isfinite(pixels_to_doc[i])) return unknown(image);

        gsize length = 0;
        std::string type;
        auto const raw = image.pixbuf->getMimeData(length, type);
        if (!raw || !length || length > (16u << 20) || std::uint64_t(w) * h > picture_budget / 10) {
            return unknown(image);
        }
        std::string_view const display(reinterpret_cast<char const *>(raw), length);
        std::optional<RasterPixels> pixels;
        std::optional<SpotComponent> spot;
        auto const state = image.retainedState();
        if (state == State::Absent) {
            // The modern PDF backend takes these bytes through read_tiff()
            // as well. Never measure the screen preview as process ink.
            if (node->attribute("proof:samples") || node->attribute("proof:ink") ||
                type != "image/tiff" || !is_cmyk_tiff(display)) return unknown(image);
            pixels = read_tiff(display);
            if (!pixels || pixels->model != Model::CMYK) return unknown(image);
        } else {
            auto const samples = node->attribute("proof:samples");
            if ((state != State::CMYK && state != State::Gray && state != State::Spot) ||
                !samples || std::string_view(samples).size() > (24u << 20)) return unknown(image);
            auto kept = RetainedSamples::read(*node, display, w, h);
            if (kept.state != RetainedSamples::State::Valid || !kept.pixels) return unknown(image);
            if (kept.ink) {
                auto const &table = *resolver.context().inks;
                auto const id = table.find(kept.ink->name);
                if (!kept.can_take_ink() || !id || *id < FirstSpot || !table.inks()[*id].canonical ||
                    std::ranges::find(table.conflicts(), *id, &InkConflict::ink) != table.conflicts().end() ||
                    kept.ink->alternate.getOpacity() != 1 ||
                    !(kept.ink->tint >= 0 && kept.ink->tint <= 1)) return unknown(image);
                spot = SpotComponent{*id, kept.ink->tint};
            } else if (kept.pixels->model != Model::CMYK &&
                       (kept.pixels->model != Model::Gray || RetainedSamples::calibrated_gray(*node) ||
                        !kept.pixels->profile.empty())) {
                return unknown(image);
            }
            pixels = std::move(kept.pixels);
        }
        if (pixels->width != unsigned(w) || pixels->height != unsigned(h) || pixels->left_out ||
            (pixels->bits != 8 && pixels->bits != 16)) return unknown(image);
        auto const plane = std::size_t(w) * h * (pixels->bits / 8);
        if (pixels->colour.size() != plane * pixels->channels() ||
            (!pixels->alpha.empty() && pixels->alpha.size() != plane)) return unknown(image);
        picture_budget -= pixels->colour.size() + pixels->alpha.size();
        std::string{}.swap(pixels->profile); // CMYK is already in document numbers.
        if (spot) spots.insert(spot->ink);
        PlatePath shape{std::make_shared<Geom::PathVector const>(Geom::Path(*area)), tr, false, {}};
        scene.ops.emplace_back(PlatePicture{std::move(shape), *area * tr, pixels_to_doc,
            std::make_shared<RasterPixels const>(std::move(*pixels)), spot, nearest});
    }

    void qualify_flat(Paint &paint, SPObject const &owner, SPStyle const &style,
                      bool stroke, bool op, unsigned mode, bool blocked)
    {
        auto const *colour = std::get_if<InkColour>(&paint.value);
        bool const named = colour && (colour->source == SourceSpace::Separation ||
                                      colour->source == SourceSpace::All || colour->source == SourceSpace::None);
        if (op || named) {
#ifdef WITH_CAPYPDF
            // The PDF writer can fall back to preview colour for a
            // malformed Registration, None or stop-only ink. Require its
            // solid swatch check even for knockout paint. A transparent
            // ancestor only blocks overprint, not the ink itself.
            auto result = PDF::qualify_overprint(resolver, owner, style, stroke, mode, op && blocked);
            std::visit([&](auto &value) { paint.value = std::move(value); }, result);
            // In mode 1 the order of rounding and testing for zero can
            // change a whole plate. Some 8-bit RIPs test the quantized
            // amount. A nonzero PDF operand below half an 8-bit step
            // is ambiguous there. Keep this uncertainty local to the
            // affected paint, without changing the PDF or its paint.
            auto const *flat = std::get_if<InkColour>(&paint.value);
            if (op && mode == 1 && flat && flat->source == SourceSpace::DeviceCMYK &&
                std::ranges::any_of(flat->process, [](double v) {
                    return v > 0 && v < .002 && std::format("{:f}", v) < "0.001961";
                })) {
                paint.value = UnknownPaint{"Overprint depends on output precision."};
            }
#else
            paint.value = UnknownPaint{"PDF ink qualification unavailable."};
#endif
        }
    }

    // Keep the extra geometry bounded across the page. Unlike ordinary
    // paths the glyph outlines are copied from shared font data.
    std::size_t glyph_segments_left = 200000;

    struct LetterPaint {
        InkColour ink;
        bool overprint;
        unsigned mode;
    };

    std::optional<LetterPaint> letter_paint(SPText const &text, Preflight::TextRun const &run, bool blocked)
    {
        if (!run.issues.empty() || !run.em || run.decoration_only) return {};
        auto const decorated = [](SPStyle const &style) {
            auto const &d = style.text_decoration_line;
            return d.underline || d.overline || d.line_through || d.blink;
        };
        auto const &owner = *run.carrier;
        for (auto const *item = &owner; item != &text; item = item->parent) {
            auto const *span = cast<SPTSpan>(item);
            if (!span || !span->style || decorated(*span->style) || span->getClipObject() || span->getMaskObject() ||
                span->isFiltered() || span->style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL ||
                span->getAttribute("proof:knockout") || span->getAttribute("proof:isolation")) return {};
#ifdef WITH_CAPYPDF
            blocked |= PDF::blocks_overprint(*span);
#endif
        }
        auto const &style = *run.style;
        auto const flags = PaintResolver::instance_overprint(owner);
        if (!flags.unknown.empty() || flags.stroke || decorated(*text.style) || decorated(style) ||
            !style.stroke.isNone() || style.fill.paintOrigin != SP_CSS_PAINT_ORIGIN_NORMAL) {
            return {};
        }
        unsigned const mode = flags.mode.value_or(1);
        auto paint = resolver.fill(style, owner);
        if (paint.alpha != 1 || !std::holds_alternative<InkColour>(paint.value)) return {};
        qualify_flat(paint, owner, style, false, flags.fill, mode, blocked);
        auto const *ink = std::get_if<InkColour>(&paint.value);
        if (!ink) return {};
        if (ink->source == SourceSpace::Separation) {
            if (ink->named_process || ink->spots.size() != 1) return {};
            auto const id = ink->spots.front().ink;
            auto const &table = *resolver.context().inks;
            if (id < FirstSpot || !table.inks()[id].canonical ||
                std::ranges::find(table.conflicts(), id, &InkConflict::ink) != table.conflicts().end()) {
                return {};
            }
            auto const &name = table.inks()[id].name;
            if (!g_utf8_validate(name.data(), name.size(), nullptr) ||
                std::ranges::any_of(name, [](unsigned char c) { return c < 0x20 || c == 0x7f; })) return {};
        } else if (!style.fill.isColor() || ink->source != SourceSpace::DeviceCMYK || ink->n_process != 4) {
            return {};
        }

        // Require the same static face as the live PDF. A missing contour
        // must never turn a visible letter into a measured patch of paper.
        auto const &font = text.layout.spans()[run.span_index].font;
        auto *hb = font && font->get_font() ? pango_font_get_hb_font(font->get_font()) : nullptr;
        auto *face = hb ? hb_font_get_face(hb) : nullptr;
        if (!face || hb_face_get_index(face) || hb_ot_var_has_data(face) ||
            hb_ot_color_has_svg(face) || hb_ot_color_has_png(face)) return {};
        // Cover both versions of COLR, including on older HarfBuzz.
        auto *table = hb_face_reference_table(face, HB_TAG('C', 'O', 'L', 'R'));
        bool const colour_font = hb_blob_get_length(table) != 0;
        hb_blob_destroy(table);
        if (colour_font) return {};
        return LetterPaint{*ink, flags.fill, mode};
    }

    void letters(SPText const &text, bool blocked)
    {
        auto const &layout = text.layout;
        auto const &spans = layout.spans();
        auto const &inputs = layout.input_stream();
        if (text.cloned || !text.is_horizontal() || text.has_shape_inside() || text.has_inline_size() ||
            inputs.size() > 128 || spans.size() > 128 || layout.glyphs().empty() ||
            layout.glyphs().size() > 4096 || !glyph_segments_left) return unknown(text);

        for (auto input : inputs) {
            if (auto const *source = dynamic_cast<Text::Layout::InputStreamTextSource const *>(input)) {
                if (!source->style || Text::span_paint(*source) != Text::SpanPaint::Visible) return unknown(text);
                if (!is<SPString>(source->source)) {
                    // An empty paragraph carries line metrics but paints no glyph.
                    auto const *line = cast<SPTSpan>(source->source);
                    if (!line || line->role != SP_TSPAN_ROLE_LINE || line->parent != &text ||
                        source->text_length || line->hasChildren()) return unknown(text);
                }
            } else {
                auto const *line = cast<SPTSpan>(input->source);
                if (!line || line->role != SP_TSPAN_ROLE_LINE || line->parent != &text) return unknown(text);
            }
        }

        auto const matrix = text.i2doc_affine();
        auto const inspection = Preflight::inspect_text(text, matrix, 1);
        if (!inspection.issues.empty() || inspection.hidden_runs || inspection.runs.empty() ||
            inspection.runs.size() > 32) return unknown(text);
        std::vector<std::optional<LetterPaint>> paints(spans.size());
        for (auto const &run : inspection.runs) {
            auto &paint = paints[run.span_index];
            paint = letter_paint(text, run, blocked);
            if (!paint) return unknown(text);
        }

        // Only an explicit paragraph break may occupy a character position
        // without a glyph. Never treat a gap from shaping as empty paper.
        unsigned index = 0;
        auto const length = static_cast<unsigned>(layout.iteratorToCharIndex(layout.end()));
        auto const skip_breaks = [&](unsigned to) {
            if (to < index || to > length) return false;
            while (index < to) {
                auto const it = layout.charIndexToIterator(index++);
                SPObject *owner = nullptr;
                layout.getSourceOfCharacter(it, &owner);
                auto const *line = cast<SPTSpan>(owner);
                if (it.hasGlyph() || !line || line->role != SP_TSPAN_ROLE_LINE) return false;
            }
            return true;
        };

        // Disjoint glyphs of one run can share a fill. Preserve the
        // order of runs and the individual outlines of overlapping letters.
        struct Batch {
            std::size_t span;
            std::shared_ptr<Geom::PathVector> paths;
        };
        std::vector<Batch> batches;
        Geom::OptRect box;
        std::size_t remaining = glyph_segments_left;
        for (auto const &glyph : layout.glyphs()) {
            if (glyph.hidden || glyph.line(&layout).hidden || !skip_breaks(glyph.in_character) ||
                !glyph.glyph || glyph.glyph > 0xffff || glyph.vertical_scale != 1) return unknown(text);
            ++index;
            auto const &span = glyph.span(&layout);
            auto const id = static_cast<std::size_t>(&span - spans.data());
            if (!paints[id] || (!batches.empty() && batches.back().span > id)) return unknown(text);
            auto const chars = glyph.characters(&layout);
            if (chars.size() != 1 || g_unichar_iscntrl(chars.front())) return unknown(text);
            auto const *outline = span.font->PathVector(glyph.glyph);
            if (!outline || outline->empty()) {
                if (chars.front() == ' ') continue;
                return unknown(text);
            }
            auto const tr = glyph.transform(layout);
            auto const raw = outline->boundsFast();
            if (!raw) return unknown(text);
            auto const bounds = *raw * tr;
            if (!bounds.isFinite() || !(bounds * matrix).isFinite()) return unknown(text);
            if (!box || batches.back().span != id || box->intersects(bounds)) {
                if (batches.size() == 32) return unknown(text);
                batches.push_back({id, std::make_shared<Geom::PathVector>()});
                box = bounds;
            } else {
                box.unionWith(bounds);
            }
            for (auto const &path : *outline) {
                if (path.size() >= remaining) return unknown(text);
                remaining -= path.size() + 1;
                batches.back().paths->push_back(path * tr);
            }
        }
        if (batches.empty() || !skip_breaks(length)) return unknown(text);

        // Commit only after every run qualifies. A bad last span cannot
        // leak earlier spot names or leave half the label on a plate.
        glyph_segments_left = remaining;
        for (auto &batch : batches) {
            auto const &paint = *paints[batch.span];
            for (auto const &spot : paint.ink.spots) spots.insert(spot.ink);
            PlatePath outline{std::move(batch.paths), matrix, false, {}};
            auto const bounds = paint_bounds(outline);
            scene.ops.emplace_back(PlatePaint{std::move(outline), Paint{paint.ink}, paint.overprint,
                                              paint.mode, bounds, {}, {}});
        }
    }

    void path(SPShape const &shape, bool blocked)
    {
        auto const &style = *shape.style;
        if (shape.hasMarkers()) return unknown(shape);
        if (!shape.curve() || shape.curve()->empty()) return;
        auto const path = std::make_shared<Geom::PathVector const>(*shape.curve());
        auto const flags = PaintResolver::instance_overprint(shape);
        if (!flags.unknown.empty()) return unknown(shape);
        auto const mode = flags.mode.value_or(1);
        for (auto layer : style.paint_order.get_layers()) {
            bool const stroke = layer == SP_CSS_PAINT_ORDER_STROKE;
            if (!stroke && layer != SP_CSS_PAINT_ORDER_FILL) continue;
            if (stroke ? style.stroke.isNone() : style.fill.isNone()) continue;
            if (!stroke && !std::ranges::any_of(*path, can_fill_subpath)) continue;
            PlatePath outline{path, shape.i2doc_affine(), style.fill_rule.computed == SP_WIND_RULE_EVENODD, {}};
            if (stroke) {
                if (!style.stroke_extensions.hairline && style.stroke_width.computed < 1e-9) continue;
                outline.pen = pen(style);
                if (!outline.pen) {
                    unknown(shape);
                    continue;
                }
                if (uses_even_stroke(&style)) {
                    auto const tr = pen_space(shape);
                    outline.path = std::make_shared<Geom::PathVector const>(*path * tr);
                    outline.to_document = tr.inverse() * outline.to_document;
                }
            }
            auto paint = stroke ? resolver.stroke(style, shape) : resolver.fill(style, shape);
            if (paint.alpha == 0 || std::holds_alternative<std::monostate>(paint.value)) continue;
            bool const op = stroke ? flags.stroke : flags.fill;
            qualify_flat(paint, shape, style, stroke, op, mode, blocked);
            if (auto ink = std::get_if<InkColour>(&paint.value)) {
                for (auto const &spot : ink->spots) spots.insert(spot.ink);
            }
            auto const bounds = paint_bounds(outline);
            std::optional<Geom::Affine> to_gradient;
            std::vector<double> jumps;
            auto const *ramp = std::get_if<std::shared_ptr<InkGradient const>>(&paint.value);
            if (!op && ramp && *ramp) {
                to_gradient = gradient_placement(shape, stroke, **ramp, *resolver.context().inks);
                if (to_gradient) {
                    spots.insert((*ramp)->spots.begin(), (*ramp)->spots.end());
                    auto const &stops = (*ramp)->stops;
                    for (std::size_t i = 1; i < stops.size(); ++i) {
                        auto const offset = stops[i].offset;
                        if (offset == stops[i - 1].offset && (jumps.empty() || jumps.back() != offset)) {
                            jumps.push_back(offset);
                        }
                    }
                }
            }
            scene.ops.emplace_back(PlatePaint{std::move(outline), std::move(paint), op, mode, bounds, to_gradient,
                                              std::move(jumps)});
        }
    }

    void visit(SPItem const &item, unsigned depth = 0, bool blocked = false)
    {
        if (++items > 100000 || depth > 128) {
            throw std::runtime_error("Too many objects or nested groups for an ink sample.");
        }
        if (!item.style) return unknown(item);
        if (paint_hidden(item) || is<SPMarker>(&item) || (is<SPSymbol>(&item) && !item.cloned)) return;
        auto const &style = *item.style;
        auto const opacity = style.opacity.as_double();
        if (!opacity) return;
        auto const knockout = item.getAttribute("proof:knockout");
        auto const children = cast<SPGroup>(&item);
        bool const simple = knockout && children && knockout_mode(*children) == KnockoutMode::SimpleFills;
        if (item.getMaskObject() || item.isFiltered() || style.mix_blend_mode.value != SP_CSS_BLEND_NORMAL ||
            (knockout && !simple && std::string_view(knockout) != "false") || item.getAttribute("proof:isolation") ||
            (depth && is<SPRoot>(&item))) {
            return unknown(item);
        }
#ifdef WITH_CAPYPDF
        blocked |= PDF::blocks_overprint(item);
#endif
        // Each returned part is a further intersection. Never interpret an
        // empty part as an absent clip.
        std::size_t clips = 0;
        if (auto clip = item.getClipObject()) {
            auto parts = clip->getParts(item.geometricBounds(), item.i2doc_affine());
            if (std::ranges::any_of(parts, [](auto const &part) { return part.path.empty(); })) return;
            for (auto &part : parts) {
                auto path = std::make_shared<Geom::PathVector const>(std::move(part.path));
                scene.ops.emplace_back(BeginClip{{std::move(path), Geom::identity(), part.evenodd, {}}});
                ++clips;
            }
        }
        bool const group = simple || opacity < 1 || style.isolation.value == SP_CSS_ISOLATION_ISOLATE;
        if (group) scene.ops.emplace_back(GroupSpec{true, simple, opacity});
        if (auto shape = cast<SPShape>(&item)) {
            path(*shape, blocked);
        } else if (auto text = cast<SPText>(&item)) {
            letters(*text, blocked);
        } else if (auto image = cast<SPImage>(&item)) {
            picture(*image);
        } else if (auto use = cast<SPUse>(&item)) {
            if (use->child) visit(*use->child, depth + 1, blocked);
            else unknown(item);
        } else if (children) {
            for (auto const &node : children->children) {
                if (auto child = cast<SPItem>(&node)) visit(*child, depth + 1, blocked);
            }
        } else {
            unknown(item);
        }
        if (group) scene.ops.emplace_back(EndGroup{});
        for (std::size_t i = 0; i < clips; ++i) scene.ops.emplace_back(EndClip{});
    }
};

} // namespace

// An axial gradient's parameter is linear in document space. Measure
// perpendicular to its bands, which need not follow the transformed handle.
static std::optional<GradientSteps> estimate_steps(PlatePaint const &paint, std::function<void()> const &checkpoint)
{
    if (!paint.to_gradient || paint.overprint || paint.shape.pen || paint.ink.alpha != 1) return {};
    auto const *ptr = std::get_if<std::shared_ptr<InkGradient const>>(&paint.ink.value);
    if (!ptr || !*ptr) return {};
    auto const &ramp = **ptr;
    auto const &g = ramp.geometry;
    if (ramp.radial || ramp.perceptual || ramp.spread != SP_GRADIENT_SPREAD_PAD ||
        g.size() != 4 || ramp.process != SourceSpace::DeviceCMYK || !ramp.spots.empty() ||
        ramp.stops.size() < 2 || ramp.stops.front().offset != 0 || ramp.stops.back().offset != 1) return {};

    auto const &m = *paint.to_gradient;
    double const dx = g[2] - g[0], dy = g[3] - g[1];
    double const scale = std::hypot(m[0] * dx + m[1] * dy, m[2] * dx + m[3] * dy);
    if (!(scale > 0)) return {};
    double const mm = (dx * dx + dy * dy) / scale * (25.4 / 96);
    if (!(mm > 0) || !std::isfinite(mm)) return {};

    GradientSteps result;
    result.length_mm = mm;
    result.stops = ramp.stops.size();
    std::array<bool, FirstSpot> changed{};
    std::array<int, FirstSpot> level;
    level.fill(-1);
    std::array<double, FirstSpot> band_start{};
    for (std::size_t i = 1; i < ramp.stops.size(); ++i) {
        if (checkpoint && i % 16 == 0) checkpoint();
        auto const &a = ramp.stops[i - 1];
        auto const &b = ramp.stops[i];
        if (!(b.offset > a.offset) || a.alpha != 1 || b.alpha != 1 ||
            !(a.midpoint >= PerceptualGradient::MIDPOINT_MIN && a.midpoint <= PerceptualGradient::MIDPOINT_MAX)) {
            return {};
        }
        for (unsigned k = 0; k < FirstSpot; ++k) {
            double const start = a.colour.process[k], end = b.colour.process[k];
            if (!(start >= 0 && start <= 1 && end >= 0 && end <= 1)) return {};
            changed[k] |= start != end;
            auto &channel = result.channels[k];
            double previous = a.offset;
            // The first positive-width interval is below the starting
            // threshold when descending, at or above it otherwise.
            int step = 0, high = 256;
            while (step + 1 < high) {
                int const j = (step + high) / 2;
                if (j / 255. < start || (j / 255. == start && end >= start)) step = j;
                else high = j;
            }
            auto extend = [&](double at) {
                // Crossing a stop is not itself a change in ink level. A
                // reversal can turn inside one band, and an intentional
                // constant stretch belongs to its own 8-bit level.
                if (step != level[k]) {
                    level[k] = step;
                    band_start[k] = previous;
                    ++channel.bands;
                }
                auto const width = (at - band_start[k]) * mm;
                if (!channel.widest_mm || width > channel.widest_mm + mm * 1e-12) {
                    channel.widest_mm = width;
                    channel.position = (at + band_start[k]) * .5;
                }
                previous = at;
            };
            if (start != end) {
                int const direction = start < end ? 1 : -1;
                for (int j = step + (direction > 0); j > 0 && j < 255; j += direction) {
                    auto const threshold = j / 255.;
                    if (direction > 0 ? threshold >= end : threshold <= end) break;
                    auto const t = PerceptualGradient::place_of(a.midpoint, (threshold - start) / (end - start));
                    auto const at = std::lerp(double(a.offset), double(b.offset), t);
                    if (!(at > previous && at < b.offset)) return {};
                    extend(at);
                    step += direction;
                }
            }
            extend(b.offset);
        }
    }
    if (std::ranges::none_of(changed, [](bool value) { return value; })) return {};
    for (unsigned k = 0; k < FirstSpot; ++k) {
        if (!changed[k]) result.channels[k] = {};
    }
    result.id = ramp.id;
    return result;
}

GradientReport gradient_steps(PlateScene const &scene, std::function<void()> const &checkpoint)
{
    GradientReport report;
    unsigned depth = 0;
    for (auto const &op : scene.ops) {
        if (checkpoint) checkpoint();
        if (std::holds_alternative<GroupSpec>(op) || std::holds_alternative<BeginClip>(op)) {
            ++depth;
        } else if (std::holds_alternative<EndGroup>(op) || std::holds_alternative<EndClip>(op)) {
            if (depth) --depth;
        } else if (!depth) {
            auto const *paint = std::get_if<PlatePaint>(&op);
            if (!paint || !paint->bounds || paint->bounds->hasZeroArea(0) ||
                !scene.area.interiorIntersects(*paint->bounds)) continue;
            if (auto estimate = estimate_steps(*paint, checkpoint)) {
                if (report.fills.size() == 12) {
                    report.more = true;
                    break;
                }
                report.fills.push_back(std::move(*estimate));
            }
        }
    }
    return report;
}

PlateScene PlateScene::capture(SPDocument &document, unsigned page)
{
    document.ensureUpToDate();
    auto &pages = document.getPageManager();
    if (page == 0 || page > static_cast<unsigned>(std::max(1, pages.getPageCount()))) {
        throw std::runtime_error("Choose one page by number for ink samples.");
    }
    auto const sheet = pages.getPage(page - 1);
    PlateScene scene{sheet ? sheet->getDocumentRect() : *document.preferredBounds(), {}, {}, {}};
    Capture capture{scene, PaintResolver(document), {}};
    auto const &context = capture.resolver.context();
    if (!context.colour.cmyk || !context.colour.unknown.empty()) {
        throw std::runtime_error("Ink samples require a CMYK document with a valid colour setup.");
    }
    capture.visit(*document.getRoot());
    scene.spots.assign(capture.spots.begin(), capture.spots.end());
    auto const inks = context.inks->inks();
    for (InkId id = 0; id < FirstSpot; ++id) scene.names.push_back(inks[id].name);
    for (auto id : scene.spots) scene.names.push_back(inks[id].name);
    return scene;
}

} // namespace Inkscape::Ink

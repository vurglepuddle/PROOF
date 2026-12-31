// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Provide a capypdf interface that understands 2geom, styles, etc.
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "build-drawing.h"

#include "build-document.h"
#include "build-page.h"
#include "build-patterns.h"
#include "build-text.h"
#include "object/sp-anchor.h"
#include "object/even-stroke.h"
#include "object/fillable-path.h"
#include "object/knockout.h"
#include "object/sp-shape.h"
#include "object/sp-flowtext.h"
#include "object/sp-gradient.h"
#include "object/paint-visibility.h"
#include "object/sp-image.h"
#include "object/sp-item.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-page.h"
#include "object/sp-pattern.h"
#include "object/nested-root.h"
#include "object/sp-root.h"
#include "object/sp-symbol.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "object/uri.h"
#include "style.h"
#include "text-editing.h"
#include "util/scope_exit.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

/**
 * Set the transformation matrix for this context Group.
 */
void DrawContext::set_matrix(Geom::Affine const &tr)
{
    _ctx.set_group_matrix(tr[0], tr[1], tr[2], tr[3], tr[4], tr[5]);
}

/**
 * Add a transform to the current context stream.
 */
void DrawContext::transform(Geom::Affine const &tr)
{
    if (tr != Geom::identity()) {
        _ctx.cmd_cm(tr[0], tr[1], tr[2], tr[3], tr[4], tr[5]);
        _ctm = tr * _ctm;
    }
}

// Some items cannot be drawn using pdf primitives alone.
// If this returns true, we should render the item to an image and insert that into the pdf instead.
bool DrawContext::should_rasterize(SPObject const &object, bool recursive)
{
    if (auto item = cast<SPItem>(&object)) {
        if (_doc.get_filter_resolution() && item->isFiltered()) {
            return true;
        }

        // Our rendering pipeline isn't set up to render something directly from defs.
        // So if the mask would need rendering, we flag the base object itself for rendering (which includes its mask).
        // Note that we don't also check the clip object, because clips don't support filters.
        if (auto mask = item->getMaskObject()) {
            if (should_rasterize(*mask, true)) {
                return true;
            }
        }
    }

    if (recursive) {
        for (auto &child : object.children) {
            if (should_rasterize(child, true)) {
                return true;
            }
        }
    }

    return false;
}

/**
 * PROOF: whether what an item holds blends only inside the item.
 *
 * A group with anything of its own to apply is written as a transparency group of its own
 * (one without is drawn in place: paint_item_group). Isolated, such a group starts
 * from nothing, and a shape in it that is set to Multiply darkens only what else is in the
 * group: in a layer or a plain group it comes out as its own flat colour, and prints so.
 * A group is isolated on the canvas only when it has opacity, a blend mode, a mask or a
 * filter of its own, or is told to be (`isolation`). A plain group, a layer and a group
 * with only a clipping path aren't, and neither are they here: what is in them blends with
 * what lies under them, as it shows, and as in Illustrator.
 */
bool is_isolated(SPItem const *item)
{
    if (!is<SPGroup>(item) && !is<SPUse>(item)) {
        // A clone can contain a whole group whose children blend with the backdrop.
        return true;
    }
    auto const *style = item->style;
    if (!style) {
        return true;
    }
    return style->opacity.as_double() < 1.0
        || (style->mix_blend_mode.set && style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL)
        || style->isolation.value == SP_CSS_ISOLATION_ISOLATE
        || item->getMaskObject()
        || item->isFiltered();
}

GroupContext::GroupContext(Document &doc, Geom::OptRect const &clip, bool soft_mask, bool isolate)
    : DrawContext(doc,
                  doc.generator().new_transparency_group_context(
                      // CapyPDF is very strict about clipping regions being valid. We want to
                      // be more flexible to allow our painting flow to be less repetative
                      // So we check the clip before constructing the new capypdf context.
                      clip ? clip->left() : 0, clip ? clip->top() : 0,
                      clip ? std::max(clip->right(), clip->left() + 0.0001) : 1,
                      clip ? std::max(clip->bottom(), clip->top() + 0.0001) : 1),
                  soft_mask)
{
    capypdf::TransparencyGroupProperties props;
    if (soft_mask) {
        props.set_CS(CAPY_DEVICE_CS_GRAY);
    } else {
        // Do groups have a color space?
    }
    props.set_I(isolate);
    props.set_K(false); // Do not knock out
    _ctx.set_transparency_group_properties(props);
    _form = true;
}

/**
 * Paint the given object into the given context, making groups if needed.
 */
void DrawContext::export_item(SPItem const *item, std::function<void()> const &paint)
{
    auto const previous = _doc.current_object;
    _doc.current_object = get_id(item);
    auto restore_object = scope_exit([&] { _doc.current_object = previous; });
    auto const depth = _save_depth, ocgs = _open_ocgs;
    try { paint(); return; }
    catch (std::exception const &e) { _doc.report.error(_doc.current_object, std::string(_("Object export failed: ")) + e.what()); }
    catch (...) { _doc.report.error(_doc.current_object, _("Object export failed: unknown exception.")); }
    // Discard an unfinished path and close only this object's states/marked content.
    _ctx.cmd_n();
    while (_open_ocgs > ocgs) end_ocg();
    while (_save_depth > depth) restore_state();
}

void DrawContext::paint_item(SPItem const *item, Geom::Affine const &tr, SPStyle const *context_style)
{
    export_item(item, [&] { paint_item_impl(item, tr, context_style); });
}

void DrawContext::paint_item_impl(SPItem const *item, Geom::Affine const &tr, SPStyle const *context_style)
{
    // Directly painted shapes, images and text must honour visibility just as
    // item_to_transparency_group does. Hidden native objects remain editable.
    if (paint_hidden(*item)) return;
    auto const viewport = nested_viewport(*item);
    if (viewport && viewport->hasZeroArea(0)) return;
    auto const rasterize = should_rasterize(*item);
    std::vector<SPClipPath::Part> clips;
    if (auto clip = item->getClipObject(); viewport || clip) {
        // Both the viewport and any extra clip are outside the inner
        // viewBox. A raster is placed without entering item coordinates.
        auto const inner = cast<SPRoot>(item);
        auto frame = inner && inner->parent ? inner->c2p.inverse() : Geom::identity();
        if (rasterize) frame *= tr;
        if (clip) {
            clips = clip->getParts(item->geometricBounds(), frame);
            // An empty path would not clip at all.
            if (std::ranges::any_of(clips, [](auto const &part) { return part.path.empty(); })) return;
        }
        if (viewport) clips.push_back({Geom::PathVector(Geom::Path(*viewport)) * frame});
    }
    // Mask, marker and pattern definitions can enter outside the page tree.
    if (is<SPShape>(item) && !_doc._path_inks.contains(item) && (item->cloned || item->getAttribute("proof:overprint"))) {
        auto flags = Ink::PaintResolver::instance_overprint(*item);
        if (flags.fill || flags.stroke || !flags.unknown.empty()) {
            _doc.report.add(get_id(item), _("Overprint in a paint or mask definition was left off in the PDF."), Severity::Warning);
        }
    }
    // Special exception, return without drawing anything when using LaTeX
    if (!_doc.get_text_enabled() && (is<SPText>(item) || is<SPFlowtext>(item))) {
        return;
    }

    // Normally groups inherit from their parent, PDF and SVG are the same. But markers don't exist
    // in PDF land, so their special style handling which does NOT inherit must be a special case.
    // What is first in a form has to say what it inherits as well. The drawing itself inherits nothing.
    auto style_map = _form && !_save_depth && item->parent ? _doc.paint_memory().get_all(item->style)
                   : is<SPMarker>(item)                    ? _doc.paint_memory().get_changes(item->style)
                                                           : _doc.paint_memory().get_ifset(item->style);

    bool const per_span = (is<SPText>(item) || is<SPFlowtext>(item)) && splits_text(*item);
    // Set dashes inside the span's q/Q. Otherwise an explicitly solid
    // span inherits the text's dash array, which CapyPDF cannot clear.
    if (per_span) {
        style_map.erase(SPAttr::STROKE_DASHARRAY);
        style_map.erase(SPAttr::STROKE_DASHOFFSET);
    }
    auto style_scope = _doc.paint_memory().remember(style_map);

    bool isolate = tr != Geom::identity() || !style_map.empty() || true; // has_pattern || has_opacity etc etc
    if (isolate) {
        // Isolate everything in the item
        save_state();
        if (export_test_failure("object", _doc.current_object)) throw std::runtime_error("injected object export failure");

        if (!rasterize) {
            transform(tr);
            // Decide before setting a process pattern and reporting lost plates.
            // An inherited paint server can leave the shape in its parent's
            // stream. The paired fill then needs an isolated Form of its own.
            if (_form && !_soft_mask && !context_style && item->style->fill.isPaintserver()) {
                if (auto shape = cast<SPShape>(item); shape && paint_rgb_ink_fill(*shape, clips)) {
                    if (!shape->style->stroke.isNone() && shape->style->stroke_width.computed > 0) {
                        // With no frame set_paint_style skips the already painted
                        // gradient and sets the ordinary solid outline only.
                        set_paint_style(style_map, shape->style, nullptr);
                        paint_shape(shape, nullptr, true);
                    }
                    restore_state();
                    return;
                }
            }
            // Set styles for cascading
            // Use the painted child's own bounds and transform, including when
            // a marker takes its tile pattern from the line.
            bool const painted = (is<SPShape>(item) || is<SPText>(item) || is<SPFlowtext>(item)) &&
                                 (layer_paint(*item->style, false, context_style).isPaintserver() ||
                                  layer_paint(*item->style, true, context_style).isPaintserver());
            set_paint_style(style_map, item->style, context_style, painted ? frame_of(*item) : PaintFrame{});
        }

        for (auto const &clip : clips) {
            if (clip.text) {
                // This text is not affected by the get_text_enabled option.
                clip_text_layout(*te_get_layout(clip.text));
            } else {
                set_clip_path(clip.path, clip.evenodd);
            }
        }
    }

    if (rasterize) {
        // Turn the item into a raster for the PDF
        paint_item_to_raster(item, tr, _doc.get_filter_resolution(), true);
    } else if (auto shape = cast<SPShape>(item)) {
        if (shape->curve() && !shape->curve()->empty()) {
            paint_shape(shape, context_style);
        }
    } else if (auto use = cast<SPUse>(item)) {
        paint_item_clone(use, context_style);
    } else if (auto text = cast<SPText>(item)) {
        paint_text_layout(text->layout, context_style, *text);
    } else if (auto flowtext = cast<SPFlowtext>(item)) {
        paint_text_layout(flowtext->layout, context_style, *flowtext);
    } else if (auto image = cast<SPImage>(item)) {
        paint_raster(image);
    } else if (auto group = cast<SPGroup>(item)) { // SPSymbol, SPRoot, SPMarker

        // Optional Content Group tracks layers
        char const *const label = group->isLayer() ? group->label() : nullptr;
        bool const has_ocg = label && _doc._layers;
        if (has_ocg) {
            auto ocg = capypdf::OptionalContentGroup(label);
            start_ocg(_doc._gen.add_optional_content_group(ocg));
        }
        // Counted without its marked content too, so that the layers in it are drawn the same either way.
        if (label) ++_open_layers;
        auto leave_layer = scope_exit([&] { if (label) --_open_layers; });

        // PROOF: a symbol's own space is fitted to the size it is shown at.
        if (auto symbol = cast<SPSymbol>(group)) transform(symbol->c2p);
        paint_item_group(group, context_style);

        if (has_ocg) {
            end_ocg();
        }
    } else {
        _doc.report.error(get_id(item), _("Unsupported object in PDF export."));
    }
    if (isolate) {
        restore_state();
    }
}

// A paint server on a container supplies paint to descendants. It cannot
// make the backdrop disappear, including when a clone sets context-fill.
// Keep ordinary containers in the current stream. Poppler's Cairo backend
// starts even a non-isolated Form on empty paper. A layer inside a layer
// needs a separate Form because their marked content cannot nest.
static bool inline_container(SPItem const *item, int open_layers)
{
    if (is<SPUse>(item)) return !is_isolated(item);
    auto const group = cast<SPGroup>(item);
    return group && !is<SPAnchor>(item) && !is<SPSymbol>(item) && !is<SPMarker>(item) &&
           !is_isolated(item) && !(group->isLayer() && open_layers > 0);
}

static std::optional<double> common_opacity(SPGroup const &group)
{
    std::optional<double> value;
    for (auto const &node : group.children) {
        if (auto shape = cast<SPShape>(&node)) {
            auto const &style = *shape->style;
            auto const opacity = style.opacity.as_double() * layer_opacity(style, false, nullptr);
            if (value && *value != opacity) return {};
            value = opacity;
        }
    }
    return value;
}

// Some PDF renderers ignore /K even on a dedicated transparency Form.
// For normal solid fills the result is equivalently a set of disjoint
// paints. Cut each later silhouette out of the earlier ones. Keep the
// original order, colours, vector curves and group opacity.
static std::vector<Geom::PathVector> knockout_clips(SPGroup const &group)
{
    std::vector<Geom::PathVector> clips;
    auto bounds = group.geometricBounds();
    if (!bounds) return clips;
    bounds->expandBy(1);
    for (auto const &node : group.children) {
        if (auto shape = cast<SPShape>(&node)) {
            auto const &style = *shape->style;
            auto &inverse = clips.emplace_back();
            // An opaque paint already hides its siblings. A separate
            // inverse clip would antialias the same edge twice.
            if (style.opacity.as_double() == 1 && style.fill_opacity.as_double() == 1 &&
                style.fill.getColor().getOpacity() == 1) continue;
            inverse = *shape->curve() * to_parent(*shape);
            inverse.push_back(Geom::Path(*bounds));
        }
    }
    return clips;
}

void DrawContext::paint_item_group(SPGroup const *group, SPStyle const *context_style)
{
    auto const mode = knockout_mode(*group);
    std::vector<Geom::PathVector> clips;
    if (mode == KnockoutMode::SimpleFills) {
        auto const common = common_opacity(*group);
        if (common && *common < 1 && !_soft_mask) {
            // With equal alphas, painting opaque fills in order and fading
            // the result once avoids two antialiasing passes at a join.
            GroupContext solid(_doc, group->geometricBounds());
            for (auto const &node : group->children) {
                if (auto shape = cast<SPShape>(&node)) {
                    solid.export_item(shape, [&] {
                        auto const &style = *shape->style;
                        auto color = _doc.get_color(style.fill.getColor(), {});
                        solid._ctx.set_nonstroke(color);
                        solid.set_shape_pathvector(*shape->curve() * to_parent(*shape));
                        if (style.fill_rule.computed == SP_WIND_RULE_EVENODD) solid._ctx.cmd_fstar();
                        else solid._ctx.cmd_f();
                    });
                }
            }
            auto state = capypdf::GraphicsState();
            state.set_ca(*common);
            save_state();
            _ctx.cmd_gs(_doc._gen.add_graphics_state(state));
            _ctx.cmd_Do(_doc._gen.add_transparency_group(solid._ctx));
            restore_state();
            return;
        }
        if (!common || _soft_mask) clips = knockout_clips(*group);
    }
    std::size_t next = 0;
    unsigned visible = 0;
    // Render children in the group
    for (auto &obj : group->children) {
        if (auto child_item = cast<SPItem>(&obj)) {
            // Only what uses them shows these, also where they stand outside <defs>.
            if (is<SPMarker>(child_item) || (is<SPSymbol>(child_item) && !child_item->cloned)) continue;
            if (mode == KnockoutMode::Unsupported && !paint_hidden(*child_item) &&
                child_item->style->opacity.value && ++visible == 2) {
                SPItem const *placement = group;
                bool seen = true;
                for (SPObject const *p = group; p; p = p->parent) {
                    if (auto owner = cast<SPUse>(p)) placement = owner;
                    if (auto part = cast<SPItem>(p); part && !part->style->opacity.value) seen = false;
                }
                if (seen) _doc.report.add(get_id(placement),
                    _("This knockout group was drawn as an ordinary group in the PDF. Check the overlaps."),
                    Severity::Warning);
            }
            ++next;
            export_item(child_item, [&] {
                if (next < clips.size()) {
                    save_state();
                    // Intersect the complements separately. Combining
                    // them would turn an overlap of two cuts back on.
                    for (auto j = next; j < clips.size(); ++j) {
                        if (!clips[j].empty()) set_clip_path(clips[j], true);
                    }
                }
                // If the item needs to be rasterized, that process will handle masking for us, no need to do it ourselves
                bool const masked = child_item->getMaskObject() && !should_rasterize(*child_item);

                // Find out if this object is a source for a clone
                std::vector<SPObject *> links;
                child_item->getLinkedRecursive(links, SPObject::LinkedObjectNature::DEPENDENT);

                if (_doc._direct.contains(child_item) || inline_container(child_item, _open_layers) ||
                    (!is<SPGroup>(child_item) && !is<SPUse>(child_item) && !masked &&
                     links.empty() && !style_needs_group(child_item->style))) {
                    paint_item(child_item, to_parent(*child_item), context_style);
                } else {
                    paint_grouped(*child_item, context_style);
                }
                if (next < clips.size()) restore_state();
            });
        }
    }
}

void DrawContext::paint_grouped(SPItem const &item, SPStyle const *context_style, Geom::Affine const &tr)
{
    std::optional<CapyPDF_TransparencyGroupId> mask;
    // A picture of the item has the mask in it.
    if (item.getMaskObject() && !should_rasterize(item)) {
        mask = _doc.mask_to_transparency_group(item);
        if (!mask) return; // Nothing shows through an empty mask.
    }
    if (auto group = _doc.item_to_transparency_group(&item, context_style)) {
        // Each reused transparency group has to re-specify it's transform and opacity settings
        // since PDF applies properties from the outside of the group being drawn.
        paint_group(*group, item.style, tr, mask);
    }
}

/**
 * Paint the given clone object, finding or generating a transparency group from it.
 */
void DrawContext::paint_item_clone(SPUse const *use, SPStyle const *context_style)
{
    // Children contains a copy of the clone with the right context style
    // if (auto child_item = use->get_original()) {
    for (auto &child_obj : use->children) {
        if (auto child_item = cast<SPItem>(&child_obj)) {
            // Consume the SPUse object as the context style
            if (_doc._direct.contains(child_item) || inline_container(child_item, _open_layers)) {
                paint_item(child_item, to_parent(*child_item) * Geom::Translate(use->x.computed, use->y.computed), use->style);
            } else {
                paint_grouped(*child_item, use->style, Geom::Translate(use->x.computed, use->y.computed));
            }
        }
    }
}

/**
 * Paint a child group at the requested location
 */
void DrawContext::paint_group(CapyPDF_TransparencyGroupId child_id, SPStyle const *style, Geom::Affine const &tr,
                              std::optional<CapyPDF_TransparencyGroupId> soft_mask)
{
    auto gsid = _doc.get_group_graphics_state(style, soft_mask);

    if (gsid || tr != Geom::identity()) {
        save_state();
    }

    transform(tr);
    if (gsid) {
        _ctx.cmd_gs(*gsid);
    }

    _ctx.cmd_Do(child_id);

    if (gsid || tr != Geom::identity()) {
        restore_state();
    }
}

/**
 * Paint a single shape path
 *
 * @param shape - The shape we want to paint
 */
void DrawContext::paint_shape(SPShape const *shape, SPStyle const *context_style, bool fill_done)
{
    auto const style = shape->style;
    auto const found = _doc._path_inks.find(shape);
    auto const *ink = found != _doc._path_inks.end() ? &found->second : nullptr;
    bool active = false;
    auto operation = [&](bool stroke) {
        auto const *paint = ink ? (stroke ? &ink->stroke : &ink->fill) : nullptr;
        active = paint && paint->has_value();
        if (active && (*paint)->source == Ink::SourceSpace::Separation) {
            // get_paint can fall back to the preview when a tint transform fails.
            auto swatch = cast<SPGradient>(stroke ? style->getStrokePaintServer() : style->getFillPaintServer());
            auto name = swatch->getAttribute("proof:ink");
            auto plate = _doc._plates.find(name);
            if (plate == _doc._plates.end() || !plate->second.second) {
                active = false;
                _doc.report.add(get_id(shape), _("The ink could not be separated. Its preview colour was used without overprint."), Severity::Warning);
            }
        }
        if (active && (*paint)->source == Ink::SourceSpace::DeviceCMYK) {
            // The style reader can have assigned an ICC space since the declaration.
            // Emit the original device numbers, without a colour conversion.
            auto const &c = (*paint)->process;
            capypdf::Color colour;
            colour.set_cmyk(c[0], c[1], c[2], c[3]);
            if (stroke) _ctx.set_stroke(colour);
            else _ctx.set_nonstroke(colour);
        }
        _ctx.cmd_gs(_doc.overprint_state(active, ink ? ink->mode : 1));
    };

    bool evenodd = style->fill_rule.computed == SP_WIND_RULE_EVENODD;
    auto pen = uses_even_stroke(style) ? pen_space(*shape) : Geom::identity();
    // PDF interpreters can rasterize a filled line as a device hairline,
    // including through the gaps of a dashed stroke. Filter only the fill.
    std::optional<Geom::PathVector> filled;
    if (!fill_done && !style->fill.isNone() && !std::ranges::all_of(*shape->curve(), can_fill_subpath)) {
        filled.emplace();
        for (auto const &path : *shape->curve()) {
            if (can_fill_subpath(path)) filled->push_back(path);
        }
        if (filled->empty()) fill_done = true;
        else if (!pen.isIdentity()) *filled *= pen;
    }
    auto draw = [&](DrawContext &to, bool stroke) {
        if (!pen.isIdentity()) {
            to.save_state();
            to.transform(pen.inverse());
        }
        // A miter limit nobody set is 4 in SVG and 10 in PDF. Left out, sharp
        // corners print as long points where the canvas cuts them off.
        if (stroke && !style->stroke_miterlimit.set) {
            to._ctx.cmd_M(style->stroke_miterlimit.value);
        }
        bool const closed = !stroke && filled ? to.set_shape_pathvector(*filled) : to.set_shape(shape);
        if (stroke) {
            closed ? to._ctx.cmd_s() : to._ctx.cmd_S();
        } else {
            evenodd ? to._ctx.cmd_fstar() : to._ctx.cmd_f();
        }
        if (!pen.isIdentity()) to.restore_state();
    };
    bool const server = layer_paint(*style, false, context_style).isPaintserver() ||
                        layer_paint(*style, true, context_style).isPaintserver();
    auto const frame = server ? frame_of(*shape) : PaintFrame{};

    // Fill and stroke are always separate operations, PDF's own fill and stroke in one being atomic.
    for (auto layer : get_paint_layers(style, context_style, shape->hasMarkers())) {
        if (fill_done && layer == PAINT_FILL) continue;
        if (layer == PAINT_MARKERS) {
            if (active) _ctx.cmd_gs(_doc.overprint_state(false, 1));
            // Markers can still be visible if no_stroke is true
            for (auto [loc, marker, tr] : shape->get_markers()) {
                // Isolate each marker render
                if (auto item_id = _doc.item_to_transparency_group(marker, style)) {
                    // We don't pass on the style at this stage
                    paint_group(*item_id, nullptr, tr);
                }
            }
            continue;
        }
        bool const stroke = layer == PAINT_STROKE;
        bool const layered = begin_layer(*style, stroke, context_style, frame, [&](DrawContext &mask, PaintFrame const &there) {
            mask.set_paint_style(_doc.paint_memory().get_all(style), style, context_style, there);
            draw(mask, stroke);
        });
        operation(stroke);
        draw(*this, stroke);
        if (layered) restore_state();
    }
}

/**
 * Apply the clip path to the existing context.
 */
void DrawContext::set_clip_path(Geom::PathVector const &clip, bool evenodd)
{
    set_shape_pathvector(clip);
    if (evenodd) {
        _ctx.cmd_Wstar();
    } else {
        _ctx.cmd_W();
    }
    _ctx.cmd_n();
}

/**
 * Apply the clipping rectangle with a NONZERO fill rule.
 */
void DrawContext::set_clip_rectangle(Geom::OptRect const &rect)
{
    if (rect) {
        set_clip_path(Geom::PathVector(Geom::Path(*rect)));
    }
}

void DrawContext::start_ocg(CapyPDF_OptionalContentGroupId ocgid)
{
    _ctx.cmd_BDC(ocgid);
    ++_open_ocgs;
}

void DrawContext::end_ocg()
{
    _ctx.cmd_EMC();
    --_open_ocgs;
}

ItemContext::ItemContext(Document &doc, SPItem const *item)
    : GroupContext(doc, item ? form_bounds(item) : Geom::OptRect(), false)
    , _item{item}
{}

bool ItemContext::is_valid() const
{
    return !paint_hidden(*_item);
}

void ItemContext::paint()
{
    paint_item(_item);
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

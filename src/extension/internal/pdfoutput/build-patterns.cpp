// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Gradient functions to generate pdf shading funtions.
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "build-patterns.h"
#include "build-dashes.h"
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
#include "3rdparty/capypdf-version.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

#include "colors/document-colors.h"
#include "colors/manager.h"
#include "colors/spaces/base.h"
#include "colors/spaces/cms.h"
#include "display/drawing.h"
#include "object/even-stroke.h"
#include "object/sp-gradient.h"
#include "object/gradient-perceptual.h"
#include "object/gradient-rendering.h"
#include "object/mask-paint.h"
#include "object/sp-hatch.h"
#include "object/sp-hatch-path.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-pattern.h"
#include "object/sp-root.h"
#include "object/sp-shape.h"
#include "object/sp-stop.h"
#include "spot-ink.h"
#include "style.h"
#include "svg/stringstream.h"
#include "xml/node.h"
#include "object/sp-radial-gradient.h"

using Geom::X;
using Geom::Y;

namespace Inkscape::Extension::Internal::PdfBuilder {

template <typename Shading>
struct ProfiledShading : Shading {
    using Shading::Shading;
    void set_tensors(std::vector<std::array<double, 8>> interiors)
    {
        if (interiors.empty()) return;
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
        capypdf::proof::set_shading_tensors(*this, std::move(interiors));
#else
        throw std::runtime_error("This PDF backend cannot preserve mesh tensor controls.");
#endif
    }
    void set_profile(std::optional<CapyPDF_IccColorSpaceId> profile)
    {
        if (!profile) return;
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
        capypdf::proof::set_shading_profile(*this, *profile);
#else
        throw std::runtime_error("Cannot keep the shading's color profile.");
#endif
    }
};

/// A number as a calculator function takes one: plain decimals.
static std::string calculator_number(double v)
{
    auto s = std::format("{:.6f}", v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.') s.pop_back();
    return s;
}

// An unresolved ICC name keeps its fallback for screen display. It
// cannot be used as the destination of a shading conversion.
static Colors::Color shading_stop(std::optional<Colors::Color> const &value,
                                  std::shared_ptr<Colors::Space::AnySpace> const &space)
{
    if (value && value->getSpace()) {
        if (auto color = value->converted(space)) return *color;
    }
    throw std::runtime_error("Cannot convert a gradient color. Check the profiles used by its stops.");
}

// Shared with the diagnostic pass: retain the existing mixed-model selection exactly.
static std::shared_ptr<Colors::Space::AnySpace> gradient_space(SPGradientVector const &vector, SPDocument *document)
{
    if (vector.stops.empty()) return Colors::Manager::get().find(Colors::Space::Type::RGB);
    if (!vector.stops[0].color || !vector.stops[0].color->getSpace()) {
        throw std::runtime_error("Missing the first gradient color.");
    }
    auto color_space = vector.stops[0].color->getSpace();
    // PROOF: stops of more than one colour model (CMYK or a spot ink's Lab beside RGB: an .ai
    // gradient's stops each have a model of their own) blend in the document's colour mode, as
    // Illustrator 29.2.1 blends process colours of two models (in an RGB document within 1 level of
    // the canvas, which blends every gradient in RGB). The space is the first stop's in that mode,
    // whose numbers stay as they are (a CMYK stop in the document's profile); otherwise the first
    // stop's space, as before. Illustrator prints an ink beside process colour on its own plate;
    // here it is its alternate (PROOF-ai-interchange.md, "Gradient stops of different colour models").
    auto const model = [](SPGradientStop const &stop) {
        auto const space = stop.color ? stop.color->getSpace() : nullptr;
        return space ? space->getComponentType() : Colors::Space::Type::NONE;
    };
    if (std::any_of(vector.stops.begin(), vector.stops.end(),
                    [&](SPGradientStop const &stop) { return model(stop) != model(vector.stops.front()); })) {
        auto const mode = Colors::DocumentColors::mode(document);
        auto const first = std::find_if(vector.stops.begin(), vector.stops.end(),
                                        [&](SPGradientStop const &stop) { return model(stop) == mode; });
        color_space = first != vector.stops.end() ? first->color->getSpace() : Colors::Manager::get().find(mode);
    }

    if (!color_space || !color_space->hasValidCmsProfile()) {
        return Colors::Manager::get().find(Colors::Space::Type::RGB);
    }
    return color_space;
}

static bool process_plate_name(std::string_view name)
{
    return name == "Cyan" || name == "Magenta" || name == "Yellow" || name == "Black";
}

/**
 * PROOF: how a gradient with spot inks prints on their plates: tints of one ink in its Separation;
 * inks beside each other or beside process colour, in a CMYK document, in a DeviceN of them and the
 * process plates used, whose tint transform shows the inks printed over the process colour, as
 * Illustrator writes one. Nothing for a gradient without inks, or one whose inks can't have plates
 * here: beside RGB (Illustrator paints those twice, overprinting), or blended in Oklab.
 */
std::optional<Document::InkShading> Document::ink_shading(SPGradient const *gradient)
{
    auto const ramp = gradient ? GradientRendering::ink_ramp(gradient) : std::nullopt;
    if (!ramp || (!ramp->one_ink() && !ramp->cmyk)) return {};
    // An identically named spot would print on the process plate, or even
    // list that plate twice in DeviceN. Use the reported process fallback.
    for (auto const &ink : ramp->inks) {
        if (process_plate_name(ink.name)) return {};
    }
    std::vector<std::pair<std::string, CapyPDF_SeparationId>> plates;
    for (auto const &ink : ramp->inks) {
        if (!ramp->one_ink() && ink.name == "All") return {}; // Not a plate among others.
        auto const plate = ink_plate(ink, gradient->document);
        if (!plate) return {};
        plates.emplace_back(ink.name, *plate);
    }
    InkShading out;
    auto const used = ramp->process_used();
    for (auto const &stop : ramp->stops) {
        if (std::any_of(stop.tints.begin(), stop.tints.end(), [](double t) { return !(t >= 0 && t <= 1); })) return {};
        out.offsets.push_back(stop.offset);
        out.midpoints.push_back(stop.midpoint);
        auto &values = out.values.emplace_back(stop.tints);
        for (unsigned j = 0; j < 4; ++j) {
            if (used[j]) values.push_back(std::clamp(stop.process[j], 0.0, 1.0));
        }
    }
    auto known = std::string();
    for (auto const &[name, plate] : plates) known += std::to_string(plate.id) + ' ';
    for (unsigned j = 0; j < 4; ++j) known += used[j] ? "CMYK"[j] : '-';
    if (auto const it = _ink_spaces.find(known); it != _ink_spaces.end()) {
        out.space = it->second;
        return out;
    }
    std::optional<CapyPDF_IccColorSpaceId> space;
    if (ramp->one_ink()) {
        space = _gen.separation_space(plates.front().second);
    } else {
        // For each of C, M, Y and K: 1 - (1 - process) x (1 - tint x the ink's own) of every ink.
        // The amounts stay at the bottom of the stack until the four are above them.
        std::vector<std::string_view> process;
        std::array<int, 4> place{};
        int const inks = plates.size();
        for (unsigned j = 0; j < 4; ++j) {
            if (!used[j]) continue;
            place[j] = inks + process.size();
            process.push_back(std::array{"/Cyan", "/Magenta", "/Yellow", "/Black"}[j]);
        }
        int const count = inks + process.size();
        std::string code = "{ ";
        for (int j = 0; j < 4; ++j) {
            code += "1 ";
            for (int i = 0; i < inks; ++i) {
                if (ramp->full[i][j] > 1e-6) {
                    code += std::format("{} index {} mul 1 exch sub mul ", count - i + j, calculator_number(ramp->full[i][j]));
                }
            }
            if (used[j]) code += std::format("{} index 1 exch sub mul ", count - place[j] + j);
            code += "1 exch sub ";
        }
        code += std::format("{} 4 roll ", count + 4);
        for (int i = 0; i < count; ++i) code += "pop ";
        code += "}";
        std::vector<double> domain, range;
        for (int i = 0; i < count; ++i) domain.insert(domain.end(), {0.0, 1.0});
        for (int i = 0; i < 4; ++i) range.insert(range.end(), {0.0, 1.0});
        capypdf::Type4Function shown(domain.data(), domain.size(), range.data(), range.size(), code.c_str(), code.size());
        auto const cmyk = foreign_cmyk(Colors::DocumentColors::assignedSpace(gradient->document));
        space = _gen.add_ink_space(plates, process, cmyk, _gen.add_function(shown));
    }
    if (!space) return {};
    out.space = *space;
    _ink_spaces.emplace(known, out.space);
    return out;
}

void Document::note_gradient(SPGradient const *gradient, std::optional<double> opacity, bool raster)
{
    // The ramp can keep valid plates alongside a stop whose ink definition
    // can't be read. That stop prints in its display colour (read_ramp).
    bool const plated = !raster && !opacity && !gradient->isSolid() && ink_shading(gradient);
    bool lab = false;
    std::set<std::string> inks;
    auto visit = [&](auto const &self, SPObject const *object) -> void {
        if (auto const *name = object->getRepr()->attribute("proof:ink"); name && !*name) {
            report.error(current_object, _("Spot ink name is empty."));
        }
        auto const ink = SpotInk::read(object->getRepr());
        if (auto const *stop = cast<SPStop>(object)) {
            auto const name = stop->getAttribute("proof:ink");
            auto const space = stop->getColor().getSpace();
            if (!opacity && space && !space->hasValidCmsProfile()) {
                report.add(current_object, Glib::ustring::compose(
                    _("Profile %1 is unavailable. The gradient uses its SVG fallback color."), space->getName()).raw(),
                    Severity::Warning);
            }
            if (name && *name && !(plated && ink) && !SpotInk::recoloured(stop->getRepr())) inks.emplace(name);
            lab = lab || (space && space->getComponentType() == Colors::Space::Type::LAB && !(plated && ink));
        }
        if (ink && !plated) {
            lab = lab || ink->alternate.getSpace()->getComponentType() == Colors::Space::Type::LAB;
        }
        for (auto const &child : object->children) self(self, &child);
    };
    visit(visit, gradient);
    if (auto const *vector = gradient->getVector(); vector && vector != gradient) visit(visit, vector);
    // The opacity mask is a second pass over an already reported colour shading.
    if (!inks.empty() && !opacity) {
        std::string names;
        for (auto const &name : inks) {
            if (!names.empty()) names += ", ";
            names += name;
        }
        auto const message = plated
            ? _("Gradient %1 has stops with unreadable ink definitions for %2. These stops print as process colour.")
            : _("Gradient %1 was converted to process colour. These inks lost their plates: %2");
        report.add(current_object, Glib::ustring::compose(message, get_id(gradient), names).raw(), Severity::Warning);
    }
    if (!raster && gradient->isSolid()) return;
    if (raster) {
        if (lab) report.add(current_object, _("Lab colour was converted to RGB."), Severity::Warning);
        return;
    }
    if (plated) {
        foreign_cmyk(Colors::DocumentColors::assignedSpace(gradient->document));
        if (lab) report.add(current_object, _("Lab colour was converted to CMYK."), Severity::Warning);
        return;
    }
    // Run before the pattern-cache lookup, so every painted user receives its own finding.
    auto space = Colors::Manager::get().find(Colors::Space::Type::RGB);
    if (auto const *mesh = cast<SPMeshGradient>(gradient)) {
        mesh->ensureArray();
        if (!mesh->array.nodes.empty() && !mesh->array.nodes[0].empty() && mesh->array.nodes[0][0]->color) {
            space = mesh->array.nodes[0][0]->color->getSpace();
        }
    } else {
        space = gradient_space(GradientRendering::pdf_vector(gradient), gradient->document);
    }
    if (!opacity) foreign_cmyk(space);
    if (!lab) return;
    report.add(current_object, opacity ? _("Lab colour was converted to gray for an opacity mask.")
        : get_colorspace(space) == CAPY_DEVICE_CS_CMYK ? _("Lab colour was converted to CMYK.")
                                                     : _("Lab colour was converted to RGB."), Severity::Warning);
}

PatternContext::PatternContext(Document &doc, Geom::Rect const &bbox)
    : DrawContext(doc, doc.generator().new_tiling_pattern_context(bbox.left(), bbox.top(), bbox.right(), bbox.bottom()),
                  false)
{}

/**
 * Return true if the SVG gradient is repeated and reflected, false if it's repeated but not reflected.
 */
static std::optional<bool> repeat_is_reflection(SPGradientSpread spread)
{
    switch (spread) {
        case SP_GRADIENT_SPREAD_REFLECT:
            return true;
        case SP_GRADIENT_SPREAD_REPEAT:
            return false;
        default: // Everything else is none
            break;
    }
    return {};
}

/**
 * Whether the pattern's tile or its art is sized by the painted object's box, so that each object
 * needs a tiling pattern of its own.
 */
static bool sized_to_object(SPPattern const *pat)
{
    return pat->patternUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX ||
           (!pat->viewbox() && pat->patternContentUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX);
}

/**
 * Returns true if the gradient has transparency.
 */
bool gradient_has_transparency(SPPaintServer const *paint)
{
    if (!paint || !paint->isValid())
        return false;

    if (auto linear = cast<SPLinearGradient>(paint)) {
        for (auto &stop : linear->getGradientVector()->stops) {
            if (stop.color->getOpacity() < 1.0) {
                return true;
            }
        }
    } else if (auto radial = cast<SPRadialGradient>(paint)) {
        for (auto &stop : radial->getGradientVector()->stops) {
            if (stop.color->getOpacity() < 1.0) {
                return true;
            }
        }
    } else if (auto mesh = cast<SPMeshGradient>(paint)) {
        mesh->ensureArray();
        for (auto const &a : mesh->array.nodes) {
            for (auto &b : a) {
                if (b->color && b->color->getOpacity() < 1.0) {
                    return true;
                }
            }
        }
    }

    return false;
}

/**
 * Construct a PDF pattern object from the given paintserver. Gradients or patterns.
 *
 * @arg paint - The paint server vector.
 * @arg bbox - The bounding box for this pattern
 * @arg opacity - The total paint opacity, used for softmasking. Only used for soft-masking
 */
std::optional<CapyPDF_PatternId> Document::get_pattern(SPPaintServer const *paint, std::optional<double> opacity,
                                                       PaintFrame const &frame)
{
    if (!paint || !paint->isValid())
        return {};

    // Patterns are cached so they can be reused
    std::string cache_key = get_id(paint);
    auto const *tiled = cast<SPPattern>(paint);
    std::ostringstream placement;
    placement.imbue(std::locale::classic());
    placement << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto place = [&](Geom::OptRect const &box) {
        if (box) placement << " [" << box->left() << ',' << box->top() << ',' << box->right() << ',' << box->bottom() << ']';
    };
    if (!tiled || sized_to_object(tiled)) {
        // Different instances can share stops, but not an object-bounding-box
        // placement (or the paintable area used for repeat/reflect).
        place(frame.box);
        if (auto const *gradient = cast<SPGradient>(paint); gradient && gradient->fetchSpread() != SP_GRADIENT_SPREAD_PAD) {
            place(frame.cover);
        }
    }
    if (!frame.to_stream.isIdentity(0)) {
        for (int i = 0; i < 6; ++i) placement << (i ? ',' : '(') << frame.to_stream[i];
    }
    if (opacity) {
        // The mask bakes fill or stroke opacity into its stops. Keep the
        // same precision as the placement, even within a single percent.
        placement << " @mask " << *opacity;
    }
    if (frame.luminosity && !opacity) placement << " @luminosity";
    cache_key += placement.str();

    if (auto const it = _pattern_cache.find(cache_key); it != _pattern_cache.end()) {
        return it->second;
    }

    std::optional<CapyPDF_PatternId> pattern_id;
    if (auto linear = cast<SPLinearGradient>(paint)) {
        pattern_id = get_linear_pattern(linear, opacity, frame);
    } else if (auto radial = cast<SPRadialGradient>(paint)) {
        pattern_id = get_radial_pattern(radial, opacity, frame);
    } else if (auto mesh = cast<SPMeshGradient>(paint)) {
        pattern_id = get_mesh_pattern(mesh, opacity, frame);
    } else if (auto hatch = cast<SPHatch>(paint)) {
        pattern_id = get_hatch_pattern(hatch, frame);
    } else if (tiled) {
        // The art is the first pattern's along the href chain that has any; the tile and its
        // placement can come from any pattern along it.
        for (SPPattern const *root = tiled; root; root = root->ref.getObject()) {
            if (root->hasItemChildren()) {
                pattern_id = get_tiling_pattern(tiled, root, frame);
                break;
            }
        }
    }
    if (pattern_id) {
        _pattern_cache[cache_key] = *pattern_id;
    }
    return pattern_id;
}

/// PROOF: the most often a gradient is repeated. Finer stripes than this can't be seen.
static constexpr double MOST_REPEATS = 1000;
static constexpr double RADIAL_FOCUS_LIMIT = 0.999;

/**
 * From a gradient's units to the object's.
 */
static Geom::Affine gradient_to_object(SPGradient const *gradient, SPGradientUnits units, Geom::Rect const &box)
{
    auto m = gradient->gradientTransform;
    if (units == SP_GRADIENT_UNITS_OBJECTBOUNDINGBOX) {
        m *= Geom::Affine(box.width(), 0, 0, box.height(), box.left(), box.top());
    }
    // The canvas draws a gradient that is squashed flat, on a level line for one, unplaced.
    return m.inverse().isIdentity() && !m.isIdentity() ? Geom::identity() : m;
}

static bool geometric_clip(SPClipPath::Part const &clip)
{
    auto const bounds = clip.path.boundsFast();
    return !clip.text && bounds && !bounds->hasZeroArea(0) && std::isfinite(bounds->area());
}

// A single geometric clip in user space can also be written as a native clipping group.
static bool single_user_clip(SPClipPath const &clip)
{
    auto const path = cast<SPShape>(clip.firstChild());
    return path && path == clip.lastChild() && !clip.clippath_units() && !clip.getClipObject() &&
           !path->getClipObject() && !path->getMaskObject() && !path->isFiltered();
}

static bool has_print_flags(SPItem const &item)
{
    return item.getAttribute("proof:knockout") || item.getAttribute("proof:knockout-shape") ||
           item.getAttribute("proof:overprint") || item.getAttribute("proof:overprint-fill") ||
           item.getAttribute("proof:overprint-stroke");
}

// The ordinary stroke pass sets the pattern and phase after restoring
// the fill's graphics state. Keep to dashes that also survive native
// save/reopen: one scale for the pen and at most 64 entries in Reader::dash.
static bool ordinary_outline_dashes(SPShape const &shape)
{
    auto const &array = shape.style->stroke_dasharray;
    auto const phase = shape.style->stroke_dashoffset.computed;
    if (array.values.size() > 64 || !array.is_valid() || !std::isfinite(phase)) return false;
    auto const to_points = shape.i2doc_affine().withoutTranslation() * px2pt;
    if (!to_points.preservesAngles(1e-6)) return false;
    double const scale = to_points.descrim() * stroke_scale(&shape);
    // A changed phase shifts every dash. A rounded length adds up with
    // each repeat. Use the native writer's pen scale and 0.0001 pt units,
    // allowing for transform roundoff only.
    auto const exact = [scale](double value) {
        double const units = value * scale * 1e4;
        return std::isfinite(units) && (value == 0 || units != 0) &&
               std::abs(units - std::round(units)) <= 8 * std::numeric_limits<double>::epsilon() * std::abs(units);
    };
    if (!(scale > 0) || !exact(phase)) return false;
    double total = 0;
    for (auto const &dash : array.values) {
        if (!(dash.computed > 0) || !exact(dash.computed)) return false;
        total += dash.computed;
    }
    return std::isfinite(total) && std::isfinite(total * scale);
}

// One opaque child completes the two shadings before its group applies
// opacity. With a sibling, the backdrop for the pair could be different.
static bool single_shape_opacity(SPGroup const &group, SPShape const &shape, bool in_parent)
{
    auto const style = group.style;
    auto const clip = group.getClipObject();
    if (!style || group.isLayer() || group.cloned ||
        group.firstChild() != &shape || group.lastChild() != &shape ||
        shape.style->opacity.as_double() != 1 || shape.getClipObject() ||
        !(style->opacity.as_double() > 0 && style->opacity.as_double() < 1) ||
        style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL || style->isolation.value == SP_CSS_ISOLATION_ISOLATE ||
        group.getMaskObject() || group.isFiltered() || has_print_flags(group)) {
        return false;
    }
    if (!clip) {
        // Keep the mixed fill and its optional solid RGB outline together
        // in the child's own Form. The caller has checked colour, stroke
        // opacity, pen and paint order. Apply the group's alpha only once.
        auto const &paint = *shape.style;
        bool const plain_stroke = paint.stroke.isNone() ||
                                  (!paint.stroke.isDerived() && paint.stroke.isColor() &&
                                   paint.stroke_width.computed > 0 && paint.stroke_dasharray.values.empty());
        return !in_parent && !paint.fill.isDerived() &&
               paint.fill.paintOrigin == SP_CSS_PAINT_ORIGIN_NORMAL &&
               paint.fill_opacity.as_double() == 1 && plain_stroke &&
               paint.isolation.value != SP_CSS_ISOLATION_ISOLATE && !has_print_flags(shape) &&
               !shape.getAttribute("proof:overprint-mode") && !group.getAttribute("proof:overprint-mode");
    }
    // A clipped shape can reopen from native artwork with opacity on
    // the clipping group and its outline on the child.
    // The native clip is a single path in user space. As on a directly
    // clipped shape, verify the resolved geometry before registering ink.
    if (!single_user_clip(*clip)) return false;
    auto const parts = clip->getParts({});
    return parts.size() == 1 && geometric_clip(parts.front());
}

/**
 * A Classic fill with opaque stops and one spot beside RGB. Illustrator paints the
 * Separation first, then a DeviceRGB shading over it with overprint enabled.
 * In the shape's isolated Form the first pass knocks out the backdrop. The
 * second can therefore also use Multiply to show the same two ramps in
 * readers that ignore overprint, without multiplying against artwork below.
 * A uniform fill opacity applies to the finished pair in an inner Form.
 * The object's opacity applies once to the entire shape, including its
 * opaque outline. The gradient stops themselves must stay opaque.
 */
bool DrawContext::paint_rgb_ink_fill(SPShape const &shape, std::vector<SPClipPath::Part> const &clips)
{
    auto const &style = *shape.style;
    auto const *gradient = cast<SPGradient>(style.getFillPaintServer());
    auto const *linear = cast<SPLinearGradient>(gradient);
    auto const *radial = cast<SPRadialGradient>(gradient);
    // get_paint_layers omits a zero-width ordinary stroke, as does the
    // native writer. Still validate its style below: a hairline prints
    // even at zero, and the two writers differ on tiny positive widths.
    bool const has_stroke = !style.stroke.isNone();
    bool const outline = has_stroke && style.stroke_width.computed != 0;
    double const opacity = style.opacity.as_double();
    double const fill_opacity = style.fill_opacity.as_double(); // Includes inherited fill-opacity.
    // A shape painted directly in its parent's stream does not have
    // the usual item Form. Only accept an inherited fill alone here.
    bool const in_parent = _save_depth > 1;
    if (in_parent && (style.fill.set || style.fill.paintOrigin != SP_CSS_PAINT_ORIGIN_NORMAL ||
                      outline || opacity != 1 || !clips.empty() || has_print_flags(shape) ||
                      style.isolation.value == SP_CSS_ISOLATION_ISOLATE)) return false;
    if ((!linear && !radial) || !gradient->isValid() || gradient->isSolid() ||
        gradient->fetchSpread() != SP_GRADIENT_SPREAD_PAD ||
        Colors::DocumentColors::mode(shape.document) != Colors::Space::Type::RGB ||
        !style.fill.isPaintserver() || !(fill_opacity > 0 && fill_opacity <= 1) ||
        !(opacity > 0 && opacity <= 1) ||
        style.mix_blend_mode.value != SP_CSS_BLEND_NORMAL ||
        shape.cloned || shape.hasMarkers() || shape.getMaskObject() || shape.isFiltered() ||
        shape.getAttribute("proof:overprint") || shape.getAttribute("proof:overprint-fill") ||
        shape.getAttribute("proof:overprint-stroke") || _doc._path_inks.contains(&shape) ||
        !shape.curve() || shape.curve()->empty()) {
        return false;
    }
    if (fill_opacity < 1) {
        // A clipped native save puts object opacity on the clipping group
        // and fill opacity on the path. Keep these two alphas separate.
        auto const clip = shape.getClipObject();
        if (clip && (opacity != 1 || clips.size() != 1 || !single_user_clip(*clip))) return false;
        // The direct clip stays on the item Form for both paints. Restore
        // the inner fill Form's alpha before drawing the ordinary outline.
        // Native writing still refuses separate fill and stroke opacity.
        if (outline && ((!clip && !clips.empty()) || !style.stroke_dasharray.values.empty() ||
                        has_print_flags(shape) || shape.getAttribute("proof:overprint-mode") ||
                        style.isolation.value == SP_CSS_ISOLATION_ISOLATE)) return false;
    }
    if (has_stroke) {
        if (!style.stroke.isColor() || style.stroke.paintOrigin != SP_CSS_PAINT_ORIGIN_NORMAL ||
            (style.stroke.href && style.stroke.href->getURI())) return false;
        auto const order = style.paint_order.get_layers();
        // A native RGB file can reopen with its own assigned profile. The
        // ordinary stroke path will then emit ICCBased with the same values.
        // Do not treat a foreign or unresolved profile as that assignment.
        auto const &colour = style.stroke.getColor();
        auto const space = colour.getSpace();
        if (order[0] != SP_CSS_PAINT_ORDER_FILL || order[1] != SP_CSS_PAINT_ORDER_STROKE ||
            (space->getType() != Colors::Space::Type::RGB &&
             space->getType() != Colors::Space::Type::CSSNAME &&
             space != Colors::DocumentColors::assignedSpace(shape.document)) ||
            colour.getOpacity() != 1 || style.stroke_opacity.as_double() != 1 ||
            (outline && style.stroke_width.computed < 1e-9) || !std::isfinite(style.stroke_width.computed) ||
            (!style.stroke_dasharray.values.empty() && (!outline || !ordinary_outline_dashes(shape))) ||
            style.stroke_extensions.hairline || style.vector_effect.stroke || uses_even_stroke(&style)) {
            return false;
        }
    }
    // Exclude mask, marker and pattern definitions as well as composited groups.
    auto const blocked_parent = [in_parent](SPGroup const &group) {
        return in_parent && (group.getClipObject() || has_print_flags(group) ||
                             group.getAttribute("proof:overprint-mode") || group.cloned);
    };
    auto parent = shape.parent;
    while (parent && !is<SPRoot>(parent)) {
        auto group = cast<SPGroup>(parent);
        if (!group || group->tag() != tag_of<SPGroup> || blocked_parent(*group) ||
            (fill_opacity < 1 && group->getClipObject()) ||
            (is_isolated(group) && !single_shape_opacity(*group, shape, in_parent))) return false;
        parent = parent->parent;
    }
    auto const root = cast<SPRoot>(parent);
    if (!root || root->parent || is_isolated(root) || blocked_parent(*root)) return false;
    auto const ramp = GradientRendering::ink_ramp(gradient);
    if (!ramp || ramp->inks.size() != 1 || ramp->one_ink() || ramp->stops.size() < 2) return false;
    auto const &ink = ramp->inks.front();
    if (ink.name == "All" || ink.name == "None" || process_plate_name(ink.name)) return false;
    // Preserve note_gradient's diagnostics for an unreadable ink. The ramp
    // alone would have treated that stop as an ordinary process colour.
    for (auto const &child : gradient->getVector()->children) {
        if (is<SPStop>(&child) && child.getAttribute("proof:ink") && !SpotInk::read(child.getRepr())) return false;
    }

    auto const box = shape.geometricBounds();
    if (!box || !box->width() || !box->height() || gradient->gradientTransform.isSingular()) return false;
    // Check the entire intersection before registering an ink or changing
    // the graphics state. Leave live text and degenerate clips to the
    // ordinary writer, even if the other parts are simple paths.
    if (!std::ranges::all_of(clips, geometric_clip)) return false;
    auto const cm = gradient_to_object(gradient, gradient->getUnits(), *box);
    // One transform for both paints, including when it makes a circle elliptical.
    // Use the actual point focus only where the ordinary radial PDF writer
    // can reproduce it on reopening without moving it away from the rim.
    std::array<double, 6> coords{};
    if (radial) {
        auto const x = radial->cx.computed, y = radial->cy.computed, r = radial->r.computed;
        double const fx = radial->fx.computed, fy = radial->fy.computed;
        if (!(r > 0) || radial->fr.computed != 0 || std::hypot(fx - x, fy - y) > RADIAL_FOCUS_LIMIT * r) return false;
        coords = {fx, fy, 0, x, y, r};
    } else {
        coords = {linear->x1.computed, linear->y1.computed, linear->x2.computed, linear->y2.computed};
        if (coords[0] == coords[2] && coords[1] == coords[3]) return false;
    }
    if (!std::ranges::all_of(coords, [](double v) { return std::isfinite(v); })) return false;
    std::vector<double> offsets, midpoints;
    for (auto const &stop : ramp->stops) {
        if (stop.opacity != 1 || !(stop.tints[0] >= 0 && stop.tints[0] <= 1) ||
            !std::ranges::all_of(stop.process, [](double c) { return c >= 0 && c <= 1; })) return false;
        offsets.push_back(stop.offset);
        midpoints.push_back(stop.midpoint);
    }
    auto const plate = _doc.ink_plate(ink, shape.document);
    if (!plate) return false;
    auto const space = _doc._gen.separation_space(*plate);
    if (!space) return false;

    // Both functions use exactly the same intervals and midpoint powers.
    auto const tint = _doc.get_ramp_function(offsets, midpoints, [&](std::size_t i) {
        capypdf::Color color;
        auto value = ramp->stops[i].tints[0];
        color.set_icc(*space, &value, 1);
        return color;
    });
    auto const rgb = _doc.get_ramp_function(offsets, midpoints, [&](std::size_t i) {
        auto const &v = ramp->stops[i].process; // amounts taken away from white
        capypdf::Color color;
        color.set_rgb(1 - v[0], 1 - v[1], 1 - v[2]);
        return color;
    });
    if (!tint || !rgb) return false;
    auto shading = [&](CapyPDF_FunctionId fn, std::optional<CapyPDF_IccColorSpaceId> profile) {
        auto add = [&](auto &sh) {
            sh.set_profile(profile);
            sh.set_extend(true, true);
            sh.set_domain(0, 1);
            return _doc._gen.add_shading(sh);
        };
        if (radial) {
            ProfiledShading<capypdf::Type3Shading> sh(CAPY_DEVICE_CS_RGB, coords.data(), coords.size(), fn);
            return add(sh);
        }
        ProfiledShading<capypdf::Type2Shading> sh(CAPY_DEVICE_CS_RGB, coords[0], coords[1], coords[2], coords[3], fn);
        return add(sh);
    };
    auto const first = shading(*tint, space);
    auto const second = shading(*rgb, {});
    capypdf::GraphicsState over;
    over.set_BM(CAPY_BM_MULTIPLY);
    over.set_op(true);
    over.set_OP(true);
    over.set_OPM(1);
    auto const state = _doc._gen.add_graphics_state(over);
    auto const check = [](auto ec) {
        if (ec) throw capypdf::PdfException(capy_error_message(ec));
    };
    // Successive W/W* n operators intersect the resolved paths in item
    // coordinates, each with its own winding rule. The intersection applies
    // to both shadings and the entire outline. Only the fill's clip and
    // gradient transform end before the ordinary stroke is painted.
    for (auto const &clip : clips) set_clip_path(clip.path, clip.evenodd);
    auto paint_pair = [&](DrawContext &to) {
        check(capy_dc_cmd_BMC(to._ctx, "MultiChannelPaint"));
        ++to._open_ocgs; // Close the marked content on export errors too.
        to.set_clip_path(*shape.curve(), style.fill_rule.computed == SP_WIND_RULE_EVENODD);
        to.transform(cm);
        to._ctx.cmd_gs(_doc.overprint_state(false, 1));
        check(capy_dc_cmd_sh(to._ctx, first));
        to._ctx.cmd_gs(state);
        check(capy_dc_cmd_sh(to._ctx, second));
        to.end_ocg();
    };
    if (in_parent || fill_opacity < 1) {
        // Keep Multiply inside the pair. The parent stream already has
        // the item's transform, so the new Form uses the local box and
        // coordinates. Apply any fill opacity once to its finished paint.
        GroupContext fill(_doc, box);
        paint_pair(fill);
        auto const id = _doc._gen.add_transparency_group(fill._ctx);
        if (fill_opacity < 1) {
            capypdf::GraphicsState alpha;
            alpha.set_ca(fill_opacity);
            save_state();
            _ctx.cmd_gs(_doc._gen.add_graphics_state(alpha));
            _ctx.cmd_Do(id);
            restore_state();
        } else {
            _ctx.cmd_Do(id);
        }
    } else {
        bool const scope_fill = outline || !clips.empty();
        if (scope_fill) save_state();
        paint_pair(*this);
        if (scope_fill) restore_state();
    }
    return true;
}

/**
 * The ends of a gradient that shows only its last colour in all of the area: one with no length.
 */
static std::array<Geom::Point, 2> before(Geom::Rect const &area, Geom::Affine const &to_object)
{
    auto const x = (area * to_object.inverse()).left();
    return {Geom::Point(x - 2, 0), Geom::Point(x - 1, 0)};
}

// A repeated stop at 0 or 1 supplies the pad colour. Put that constant piece
// beyond the original line so the full interval is available to the curve.
// Limit this to opaque, unprofiled Classic process CMYK with no ink or mask.
static std::array<double, 2> linear_pad_domain(SPLinearGradient const *linear, Geom::Point const &from,
                                               Geom::Point const &along)
{
    constexpr std::array<double, 2> unit{0, 1};
    auto const &stops = linear->getGradientVector()->stops;
    if (stops.size() < 3 || stops.front().offset != 0 || stops.back().offset != 1) return unit;
    bool const left = stops[1].offset == 0;
    bool const right = stops[stops.size() - 2].offset == 1;
    if ((!left && !right) || PerceptualGradient::enabled(linear) ||
        Colors::DocumentColors::mode(linear->document) != Colors::Space::Type::CMYK ||
        Colors::DocumentColors::assignedSpace(linear->document)) return unit;
    for (auto const &child : linear->getVector()->children) {
        if (is<SPStop>(&child) && child.getAttribute("proof:ink")) return unit;
    }

    // PDF coordinates are written to six places. Keep both original endpoints
    // in exactly the same places after that rounding, including on oblique axes.
    auto const coordinate = [](double v) -> std::optional<double> {
        auto const scaled = v * 1e6;
        // Don't depend on the formatter's tie rule or lose half-unit resolution.
        if (!(std::abs(scaled) < 0x1p52) || std::abs(scaled - std::round(scaled)) == .5) return {};
        return std::round(scaled);
    };
    auto const preserves = [&](double extended, double expected) {
        if (coordinate(extended) != expected) return false;
        // PDF import writes the printed coordinate through setAttributeSvgDouble.
        // Its significant digits can run out when the extension crosses a power of ten.
        auto const printed = expected / 1e6;
        if (std::abs(printed) > std::numeric_limits<int>::max()) return false;
        if (printed == std::trunc(printed)) return true;
        SVGOStringStream svg;
        svg << printed;
        return g_ascii_strtod(svg.str().c_str(), nullptr) == printed;
    };
    for (auto const axis : {X, Y}) {
        double const a = from[axis], d = along[axis];
        if (d == 0 && std::isfinite(a)) continue;
        auto const u = coordinate(a), v = coordinate(a + d);
        if (!u || !v || (left && !preserves(a - d, *u - (*v - *u))) ||
            (right && !preserves(a + 2 * d, *v + (*v - *u)))) return unit;
    }

    // Reopening stretches the whole shading back onto SVG offsets in [0,1].
    // Distinct floats alone aren't enough. Don't displace either knot by
    // more than the third of a narrow interval allowed by get_ramp_function.
    double const lo = left ? -1 : 0, hi = right ? 2 : 1;
    double last = -1, previous = -1;
    for (auto const &stop : stops) {
        if (!stop.color || stop.color->getOpacity() != 1 ||
            stop.color->getSpace()->getType() != Colors::Space::Type::CMYK) return unit;
        double const position = lo + (hi - lo) * static_cast<float>((stop.offset - lo) / (hi - lo));
        if (!std::isfinite(position)) return unit;
        if (last >= 0 && stop.offset > last) {
            auto const limit = (stop.offset - last) / 3;
            if (std::abs(position - stop.offset) > limit || std::abs(previous - last) > limit) return unit;
        }
        previous = position;
        last = stop.offset;
    }
    return {lo, hi};
}

/**
 * Generate a linear gradient or linear gradient mask
 *
 * @arg linear - The Linear Gradient object to paint into the PDF Document
 * @arg opacity - If set, generate the linear gradient mask instead of the color gradient
 *
 * @returns A PDF Id of the new gradient object in the PDF document, if created.
 */
std::optional<CapyPDF_PatternId> Document::get_linear_pattern(SPLinearGradient const *linear,
                                                              std::optional<double> opacity,
                                                              PaintFrame const &frame)
{
    auto const bbox = frame.box ? frame.box : linear->getAllItemsBox();
    if (!bbox) {
        g_warning("Linear gradient has no paintable area: '%s'", get_id(linear).c_str());
        return {};
    }
    auto const cover = frame.cover ? *frame.cover : *bbox;

    auto color_space = opacity ? CAPY_DEVICE_CS_GRAY : get_default_colorspace();
    auto const from = Geom::Point(linear->x1.computed, linear->y1.computed);
    auto const along = Geom::Point(linear->x2.computed, linear->y2.computed) - from;
    auto const to_object = gradient_to_object(linear, linear->getUnits(), *bbox);
    auto const cm = to_object * frame.to_stream;

    std::optional<CapyPDF_IccColorSpaceId> icc;
    std::array<double, 2> domain{0, 1};
    if (!opacity && linear->fetchSpread() == SP_GRADIENT_SPREAD_PAD && along != Geom::Point() && !cm.isSingular()) {
        domain = linear_pad_domain(linear, from, along);
    }
    if (auto func = gradient_function(linear, opacity, color_space, icc, domain, frame.luminosity)) {
        auto [d1, d2] = domain;
        auto p1 = d1 == 0 ? from : from - along, p2 = from + along * d2;

        if (along == Geom::Point()) {
            auto const ends = before(cover, to_object);
            p1 = ends[0];
            p2 = ends[1];
        } else if (auto is_reflection = repeat_is_reflection(linear->fetchSpread())) {
            // PROOF: how far along the gradient the area to paint starts and ends, in the gradient's
            // own units: stretched, it isn't square to its line in the object's.
            Geom::OptInterval reach;
            for (int i = 0; i < 4; ++i) {
                reach.unionWith(Geom::Interval(Geom::dot(cover.corner(i) * to_object.inverse() - from, along) / Geom::dot(along, along)));
            }
            auto const middle = std::floor(reach->middle());
            d1 = std::max(std::floor(reach->min()), middle - MOST_REPEATS / 2);
            d2 = std::min(std::floor(reach->max()) + 1, middle + MOST_REPEATS / 2);
            func = get_repeat_function(*func, *is_reflection, d1, d2);

            // In PDF the shading space must be the total function space include repeats
            p1 = from + along * d1;
            p2 = from + along * d2;
        }

        // x1, y1, x2, y2, interpolation function, extend past x1/y1, exend past x2/y2
        ProfiledShading<capypdf::Type2Shading> shading(color_space, p1[X], p1[Y], p2[X], p2[Y], *func);
        shading.set_profile(icc);
        shading.set_extend(true, true);
        shading.set_domain(d1, d2);
        auto sid = _gen.add_shading(shading);

        auto pattern = capypdf::ShadingPattern(sid);
        pattern.set_matrix(cm[0], cm[1], cm[2], cm[3], cm[4], cm[5]);
        return _gen.add_shading_pattern(pattern);
    }
    return {};
}

/**
 * Generate a radial gradient or radial gradient mask
 *
 * @arg radial - The Radial Gradient object to paint into the PDF Document
 * @arg opacity - If set, generate the radial gradient mask instead of the color gradient
 *
 * @returns A PDF Id of the new gradient object in the PDF document, if created.
 */
std::optional<CapyPDF_PatternId> Document::get_radial_pattern(SPRadialGradient const *radial,
                                                              std::optional<double> opacity,
                                                              PaintFrame const &frame)
{
    auto const bbox = frame.box ? frame.box : radial->getAllItemsBox();
    if (!bbox) {
        g_warning("Radial gradient has no paintable area: '%s'", get_id(radial).c_str());
        return {};
    }
    auto const cover = frame.cover ? *frame.cover : *bbox;

    auto color_space = opacity ? CAPY_DEVICE_CS_GRAY : get_default_colorspace();
    auto const to_object = gradient_to_object(radial, radial->getUnits(), *bbox);
    auto const cm = to_object * frame.to_stream;
    Geom::Point center(radial->cx.computed, radial->cy.computed);
    Geom::Point focal(radial->fx.computed, radial->fy.computed);

    double r = radial->r.computed;
    double fr = radial->fr.computed;

    // PROOF: as on the canvas, a focus outside the circle is brought just inside it.
    if (auto const off = Geom::distance(focal, center); off > RADIAL_FOCUS_LIMIT * r && r > 0) {
        focal = Geom::lerp(RADIAL_FOCUS_LIMIT * r / off, center, focal);
    }

    std::optional<CapyPDF_IccColorSpaceId> icc;
    if (auto func = gradient_function(radial, opacity, color_space, icc, {0, 1}, frame.luminosity)) {
        if (!(r > 0)) {
            // Only its last colour, as a linear gradient that has ended before the object starts.
            auto const [p1, p2] = before(cover, to_object);
            ProfiledShading<capypdf::Type2Shading> shading(color_space, p1[X], p1[Y], p2[X], p2[Y], *func);
            shading.set_profile(icc);
            shading.set_extend(true, true);
            shading.set_domain(0.0, 1.0);
            auto pattern = capypdf::ShadingPattern(_gen.add_shading(shading));
            pattern.set_matrix(cm[0], cm[1], cm[2], cm[3], cm[4], cm[5]);
            return _gen.add_shading_pattern(pattern);
        }

        double d1 = 0.0;
        double d2 = 1.0;
        auto const centre = center - focal; // From the focus.
        double const grows = r - fr;

        if (auto is_reflection = repeat_is_reflection(radial->fetchSpread()); is_reflection && grows > 0) {
            // PROOF: the circles go from the focal one (0) through the end one (1) and on by the same
            // step in place and size. The last to need is the one that reaches the area's farthest corner.
            double const a = Geom::dot(centre, centre) - grows * grows;
            for (int i = 0; i < 4 && a < 0; ++i) {
                auto const corner = cover.corner(i) * to_object.inverse() - focal;
                double const b = Geom::dot(corner, centre) + fr * grows;
                double const c = Geom::dot(corner, corner) - fr * fr;
                d2 = std::max(d2, std::ceil((b - std::sqrt(std::max(0.0, b * b - a * c))) / a));
            }
            d2 = std::min(d2, MOST_REPEATS);
            // And they go on inwards, down to a point.
            d1 = -fr / grows;
            func = get_repeat_function(*func, *is_reflection, std::floor(d1), d2);
        }

        // The circles at both ends of all the repeats.
        auto const start = focal + centre * d1, end = focal + centre * d2;
        auto coords = std::to_array({start[X], start[Y], std::max(0.0, fr + grows * d1), end[X], end[Y], fr + grows * d2});

        ProfiledShading<capypdf::Type3Shading> shading(color_space, coords.data(), coords.size(), *func);
        shading.set_profile(icc);
        shading.set_extend(true, true);
        shading.set_domain(d1, d2);
        auto sid = _gen.add_shading(shading);
        auto pattern = capypdf::ShadingPattern(sid);
        pattern.set_matrix(cm[0], cm[1], cm[2], cm[3], cm[4], cm[5]);
        return _gen.add_shading_pattern(pattern);
    }
    return {};
}

/**
 * Generate a mesh gradient or mesh gradient mask
 *
 * @arg mesh - The Mesh Gradient object to paint into the PDF Document
 * @arg opacity - If set, generate the mesh gradient mask instead of the color gradient
 *
 * @returns A PDF Id of the new gradient object in the PDF document, if created.
 */
std::optional<CapyPDF_PatternId> Document::get_mesh_pattern(SPMeshGradient const *mesh, std::optional<double> opacity,
                                                            PaintFrame const &frame)
{
    auto bbox = frame.box ? frame.box : mesh->getAllItemsBox();
    if (!bbox) {
        g_warning("Mesh gradient has no paintable area: '%s'", get_id(mesh).c_str());
        return {};
    }

    auto color_space = opacity ? CAPY_DEVICE_CS_GRAY : get_default_colorspace();
    auto to_userspace = Geom::Affine(bbox->width(), 0, 0, bbox->height(), bbox->left(), bbox->top());
    auto cm = mesh->getGradientTransform();
    if (mesh->getUnits() == SP_GRADIENT_UNITS_OBJECTBOUNDINGBOX) {
        cm *= to_userspace;
    }
    cm *= frame.to_stream;

    // Use the same built array as the canvas, including a mesh obtained through href.
    mesh->ensureArray();

    if (mesh->array.nodes.size() == 0 || mesh->array.nodes[0].size() == 0) {
        g_warning("Mesh gradient has no paintable nodes.");
        return {};
    }

    // The first node is given as the color space of the whole gradient
    auto const &first = mesh->array.nodes[0][0]->color;
    if (!first || !first->getSpace()) {
        throw std::runtime_error("Cannot read the first mesh color. Check its profile.");
    }
    auto space = first->getSpace();
    if (!space->hasValidCmsProfile()) space = Colors::Manager::get().find(Colors::Space::Type::RGB);
    auto &array = mesh->drawnArray(space);
    if (!opacity) {
        color_space = get_colorspace(space);
    }

    // PDF encodes each control point in this rectangle. It must enclose the control polygons in
    // mesh space: a painted item's box is in a different space, and can clip or collapse every
    // encoded coordinate when the item is translated or the mesh is reused elsewhere.
    Geom::OptRect box;
    bool tensor = false;
    for (unsigned i = 0; i < array.patch_rows(); ++i) {
        for (unsigned j = 0; j < array.patch_columns(); ++j) {
            auto patch = SPMeshPatchI(&array.nodes, i, j);
            tensor |= patch.tensorIsSet();
            for (unsigned k = 0; k < 4; ++k) {
                for (unsigned l = 0; l < 3; ++l) {
                    auto const p = patch.getPoint(k, l);
                    if (box) box->expandTo(p);
                    else box = Geom::Rect(p, p);
                }
            }
        }
    }
    // PDF uses one type throughout the shading. In a mixed array
    // getTensorPoint derives the Coons-equivalent controls for the
    // patches without explicit tensors. Include those in Decode too.
    std::vector<std::array<double, 8>> interiors;
    if (tensor && box) {
        for (unsigned i = 0; i < array.patch_rows(); ++i) {
            for (unsigned j = 0; j < array.patch_columns(); ++j) {
                auto patch = SPMeshPatchI(&array.nodes, i, j);
                auto &points = interiors.emplace_back();
                for (unsigned k = 0; k < 4; ++k) {
                    auto p = patch.getTensorPoint(k);
                    if (!p.isFinite()) throw std::runtime_error("Invalid mesh interior coordinate.");
                    box->expandTo(p);
                    points[2 * k] = p[X];
                    points[2 * k + 1] = p[Y];
                }
            }
        }
    }
    if (!box || box->width() == 0 || box->height() == 0) return {};
    ProfiledShading<capypdf::Type6Shading> shading(color_space, box->left(), box->top(), box->right(), box->bottom());
    if (!opacity) shading.set_profile(shading_profile(space));

    for (unsigned i = 0; i < array.patch_rows(); i++) {
        for (unsigned j = 0; j < array.patch_columns(); j++) {
            auto patch = SPMeshPatchI(&array.nodes, i, j);
            std::vector<double> coords;
            std::vector<capypdf::Color> colors;

            for (int k = 0; k < 4; k++) {
                // A side ends at the first point of the next side.
                for (unsigned l : {0, 1, 2}) {
                    auto p = patch.getPoint(k, l);
                    coords.emplace_back(p[X]);
                    coords.emplace_back(p[Y]);
                }
                colors.push_back(get_shading_color(shading_stop(patch.getColor(k), space), opacity));
            }

            shading.add_patch(coords.data(), coords.size(), colors.data(), colors.size());
        }
    }
    shading.set_tensors(std::move(interiors));

    auto sid = _gen.add_shading(shading);
    auto pattern = capypdf::ShadingPattern(sid);
    pattern.set_matrix(cm[0], cm[1], cm[2], cm[3], cm[4], cm[5]);
    return _gen.add_shading_pattern(pattern);
}

/**
 * Render a pattern out to a transparency group context, as the canvas draws it
 * (SPPattern::update_view): the tile from 0,0 in pattern space, placed at x, y by the pattern
 * transform; the art of `root` fitted to it by a view box, or in the units of the painted object's
 * box. Every value is looked up along the href chain from `pat`, the pattern painted with.
 *
 * The matrix maps pattern space into the space of the content stream the pattern paints in, most
 * often the painted object's own (item_to_transparency_group).
 */
std::optional<CapyPDF_PatternId> Document::get_tiling_pattern(SPPattern const *pat, SPPattern const *root,
                                                              PaintFrame const &frame)
{
    auto const &bbox = frame.box;
    // This means we don't want to inherit changes from calling group.
    auto style_map = _paint_memory.get_ifset(root->style);
    auto style_scope = _paint_memory.remember(style_map);

    double x = pat->x(), y = pat->y(), width = pat->width(), height = pat->height();
    if (bbox && pat->patternUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX) {
        x = bbox->left() + x * bbox->width();
        y = bbox->top() + y * bbox->height();
        width *= bbox->width();
        height *= bbox->height();
    }
    if (!(width > 0) || !(height > 0)) {
        return {};
    }
    auto const tile = Geom::Rect::from_xywh(0, 0, width, height);
    Geom::Affine content;
    if (auto const view = pat->viewbox()) {
        // The chain's view box, fitted by the painted pattern's own preserveAspectRatio.
        SPViewBox fit = *pat;
        fit.viewBox = *view;
        fit.c2p.setIdentity();
        fit.apply_viewbox(tile);
        content = fit.c2p;
    } else if (bbox && pat->patternContentUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX) {
        content = Geom::Scale(bbox->width(), bbox->height());
    }
    auto pattern = PdfBuilder::PatternContext(*this, tile);
    pattern.set_matrix(Geom::Translate(x, y) * pat->getTransform() * frame.to_stream);
    pattern.set_paint_style(style_map, root->style, nullptr);
    pattern.transform(content);

    for (auto &obj : root->children) {
        if (auto child_item = cast<SPItem>(&obj)) {
            pattern.paint_grouped(*child_item);
        }
    }

    return _gen.add_tiling_pattern(pattern._ctx);
}

/**
 * PROOF: a hatch: its lines over one strip as wide as its pitch, which the canvas works out for the
 * painted object's size (SPHatch::show) and which repeats from there. It was printed solid black.
 */
std::optional<CapyPDF_PatternId> Document::get_hatch_pattern(SPHatch const *hatch, PaintFrame const &frame)
{
    if (frame.box.hasZeroArea()) {
        return {}; // The lines are as long as the painted object needs.
    }
    Drawing drawing;
    auto const key = SPItem::display_key_new(1);
    auto *shown = const_cast<SPHatch *>(hatch);
    shown->show(drawing, key, frame.box);
    auto hide = scope_exit([&] { shown->hide(key); });

    auto const strip = hatch->calculateRenderInfo(key);
    if (strip.tile_rect.hasZeroArea()) {
        return {};
    }
    // What is painted with the hatch has nothing to do with how its lines are painted.
    auto style_scope = _paint_memory.remember(_paint_memory.get_ifset(hatch->style));
    auto pattern = PdfBuilder::PatternContext(*this, strip.tile_rect);
    pattern.set_matrix(strip.pattern_to_user_transform * frame.to_stream);

    // Lines that reach out of the strip show in the next ones too (overflow).
    auto step = strip.overflow_initial_transform;
    for (int i = 0; i < std::max(1, strip.overflow_steps); ++i, step *= strip.overflow_step_transform) {
        pattern.save_state();
        pattern.transform(strip.child_transform * step);
        for (auto const *line : hatch->hatchPaths()) {
            auto const *style = line->style;
            if (style->stroke.isNone() || !(style->stroke_width.computed > 0)) continue;
            auto colour = get_paint(style->stroke, nullptr, {});
            if (!colour) continue;
            pattern.save_state();
            pattern._ctx.set_stroke(*colour);
            pattern._ctx.cmd_w(style->stroke_width.computed);
            pattern._ctx.cmd_M(style->stroke_miterlimit.value);
            pattern._ctx.cmd_J(get_linecap(style->stroke_linecap.computed));
            pattern._ctx.cmd_j(get_linejoin(style->stroke_linejoin.computed));
            if (auto dashes = pdf_dashes(*style); !dashes.empty()) {
                pattern._ctx.cmd_d(dashes.data(), dashes.size(), style->stroke_dashoffset.computed);
            }
            if (auto const opacity = style->stroke_opacity.as_double(); opacity < 1.0) {
                capypdf::GraphicsState state;
                state.set_CA(opacity);
                pattern._ctx.cmd_gs(_gen.add_graphics_state(state));
            }
            pattern.transform(Geom::Translate(line->offset.computed, 0));
            pattern.set_shape_pathvector(line->calculateRenderCurve(key));
            pattern._ctx.cmd_S();
            pattern.restore_state();
        }
        pattern.restore_state();
    }
    return _gen.add_tiling_pattern(pattern._ctx);
}

/// PROOF: the function of a linear or radial gradient, and the colour space it is in: its inks' where
/// they have plates, otherwise the one its colours blend in.
std::optional<CapyPDF_FunctionId> Document::gradient_function(SPGradient const *gradient, std::optional<double> opacity,
                                                              CapyPDF_Device_Colorspace &color_space,
                                                              std::optional<CapyPDF_IccColorSpaceId> &icc,
                                                              std::array<double, 2> domain, bool luminosity)
{
    if (luminosity && !opacity) {
        if (auto ramp = MaskPaint::coverage_ramp(gradient, false)) {
            return get_gradient_function(*ramp, PerceptualGradient::midpoints(gradient), {}, &color_space,
                                         gradient->document, icc, domain);
        }
    }
    if (auto const inks = opacity ? std::nullopt : ink_shading(gradient)) {
        icc = inks->space;
        return get_ramp_function(inks->offsets, inks->midpoints, [&](std::size_t stop) {
            auto values = inks->values[stop];
            capypdf::Color color;
            color.set_icc(inks->space, values.data(), values.size());
            return color;
        });
    }
    // A Classic gradient's opacity follows its original midpoint, even when the canvas
    // needed extra colour samples to show a mixture of inks. Keep straight masks on
    // their existing route: changing the subdivisions can shift RIP rounding.
    if (opacity && !PerceptualGradient::enabled(gradient)) {
        auto const points = PerceptualGradient::midpoints(gradient);
        if (std::any_of(points.begin(), points.end(), [](double m) { return m != .5; })) {
            return get_gradient_function(*gradient->getGradientVector(), points, opacity, &color_space,
                                         gradient->document, icc);
        }
    }
    std::vector<double> midpoints;
    auto const vector = GradientRendering::pdf_vector(gradient, &midpoints);
    return get_gradient_function(vector, midpoints, opacity, &color_space, gradient->document, icc, domain);
}

/**
 * Generate a non-continous gradient from the gradient vector and add to the document.
 *
 * @returns The FunctionId for the new gradient and sets the pdf_space Color Space if needed.
 */
std::optional<CapyPDF_FunctionId> Document::get_gradient_function(SPGradientVector const &vector,
                                                                  std::vector<double> const &midpoints,
                                                                  std::optional<double> opacity,
                                                                  CapyPDF_Device_Colorspace *pdf_space,
                                                                  SPDocument *document,
                                                                  std::optional<CapyPDF_IccColorSpaceId> &icc,
                                                                  std::array<double, 2> domain)
{
    if (vector.stops.empty()) {
        return {};
    }
    auto color_space = gradient_space(vector, document);

    // Update the caller on what the color space should be for this gradient
    if (!opacity) {
        *pdf_space = get_colorspace(color_space);
        icc = shading_profile(color_space);
    }
    std::vector<double> offsets;
    for (auto const &stop : vector.stops) offsets.push_back(stop.offset);
    return get_ramp_function(offsets, midpoints, [&](std::size_t stop) {
        return get_shading_color(shading_stop(vector.stops[stop].color, color_space), opacity);
    }, domain);
}

/**
 * The function that goes through the colours of stops at these offsets, a midpoint after each: an
 * exponential function's exponent, as Illustrator writes them.
 */
std::optional<CapyPDF_FunctionId> Document::get_ramp_function(std::vector<double> const &offsets,
                                                              std::vector<double> const &midpoints,
                                                              std::function<capypdf::Color(std::size_t)> const &color,
                                                              std::array<double, 2> domain)
{
    static auto unit = std::to_array({0.0, 1.0});
    auto const stops = offsets.size();

    // PROOF: the pieces of the gradient, each up to its end and from one colour to another. Two
    // stops at one place (a hard stop) have nothing between them, and PDF's Bounds must increase:
    // Poppler, which PROOF's check of an .ai against its page and its PDF import draw with, draws
    // equal ones wrongly. Inside the gradient such a pair is left out, which changes nothing. At an
    // end it decides the colour the gradient extends with. Use an outer constant piece
    // on an extended domain, retaining the narrow inside piece on the other paths.
    struct Piece
    {
        double to;
        std::size_t from_stop, to_stop;
    };
    std::vector<Piece> pieces;
    for (std::size_t i = 0; i + 1 < stops; ++i) {
        if (offsets[i + 1] > offsets[i]) {
            pieces.push_back({offsets[i + 1], i, i + 1});
        }
    }
    if (pieces.empty()) {
        // A single stop gradient is a swatch, this makes a gradient but it might be better as a Spot Color
        pieces.push_back({1.0, 0, 0});
    } else {
        double const front = offsets.front(), back = offsets.back();
        double const first_width = pieces.front().to - front;
        double const last_width = back - (pieces.size() > 1 ? pieces[pieces.size() - 2].to : front);
        if (offsets[1] <= front) {
            double const sliver = domain[0] < 0 ? 0 : std::min(1e-5, first_width / 3);
            pieces.insert(pieces.begin(), {front + sliver, 0, 0});
        }
        if (offsets[stops - 2] >= back) {
            double const sliver = domain[1] > 1 ? 0 : std::min(1e-5, last_width / 3);
            pieces.back().to = back - sliver;
            pieces.push_back({domain[1] > 1 ? domain[1] : back, stops - 1, stops - 1});
        }
    }

    // Type3 Function, a collection of Type2 functions between each color stop pair
    std::vector<CapyPDF_FunctionId> functs;
    std::vector<double> bounds;
    std::vector<double> encode;

    for (auto const &piece : pieces) {
        double const midpoint = piece.from_stop == piece.to_stop ? .5 : midpoints[piece.from_stop];
        // Illustrator reverses both the endpoints and Encode below 50%, including
        // for an opacity mask. This mirrors the curve, keeping its exponent >= 1.
        bool const reverse = midpoint < .5;
        auto c1 = color(reverse ? piece.to_stop : piece.from_stop);
        auto c2 = color(reverse ? piece.from_stop : piece.to_stop);
        auto func = capypdf::Type2Function(unit.data(), unit.size(), c1, c2,
                                           PerceptualGradient::midpoint_exponent(midpoint));
        functs.push_back(_gen.add_function(func));
        encode.emplace_back(reverse ? 1.0 : 0.0);
        encode.emplace_back(reverse ? 0.0 : 1.0);

        if (&piece != &pieces.back()) {
            bounds.emplace_back(piece.to);
        }
    }

    // A lone reversed pair still needs the stitching function's Encode.
    if (functs.size() == 1 && encode.front() == 0.0) {
        return functs[0];
    }

    // Stitch the segments, with one direction per interval.
    auto func = capypdf::Type3Function(domain.data(), domain.size(), functs.data(), functs.size(), bounds.data(),
                                       bounds.size(), encode.data(), encode.size());
    return _gen.add_function(func);
}

/**
 * Generate a type3 gradient function which repeats the given gradient for the given ranges.
 */
std::optional<CapyPDF_FunctionId> Document::get_repeat_function(CapyPDF_FunctionId gradient, bool reflected, int from,
                                                                int to)
{
    auto domain = std::to_array({(double)from, (double)to});
    std::vector<CapyPDF_FunctionId> functs;
    std::vector<double> bounds;
    std::vector<double> encode;

    for (auto i = from + 1; i <= to; i++) {
        functs.push_back(gradient);
        if (i < to) {
            bounds.push_back(i);
        }
        if (reflected && i % 2 == 0) {
            encode.push_back(1.0);
            encode.push_back(0.0);
        } else {
            encode.push_back(0.0);
            encode.push_back(1.0);
        }
    }
    if (functs.empty()) {
        return gradient;
    }

    auto func = capypdf::Type3Function(domain.data(), domain.size(), functs.data(), functs.size(), bounds.data(),
                                       bounds.size(), encode.data(), encode.size());
    return _gen.add_function(func);
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

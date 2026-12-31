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
#include "build-dashes.h"
#include "build-patterns.h"
#include "overprint.h"
#include "object/sp-pattern.h"
#include "object/sp-text.h"
#include "object/sp-flowtext.h"
#include "object/sp-string.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <hb-ot.h>

#include "colors/cms/profile.h"
#include "colors/cms/standard-rgb.h"
#include "colors/color.h"
#include "colors/document-colors.h"
#include "colors/manager.h"
#include "colors/spaces/cms.h"
#include "colors/spaces/cmyk.h"
#include "colors/spaces/lab.h"
#include "object/sp-gradient.h"
#include "object/mask-paint.h"
#include "object/sp-root.h"
#include "object/paint-visibility.h"
#include "object/sp-shape.h"
#include "object/sp-marker.h"
#include "object/sp-symbol.h"
#include "object/sp-use.h"
#include "document.h"
#include <glibmm/ustring.h>
#include "libnrtype/font-instance.h"
#include "libnrtype/text-paint.h"
#include "object/sp-paint-server.h"
#include "spot-ink.h"
#include "style.h"
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
#include "3rdparty/capypdf-version.h"
#endif

namespace Inkscape::Extension::Internal::PdfBuilder {

namespace {

/// The bundled C++ Color wrapper omits Separation, while the C API supports it.
class SeparationColor : public capypdf::Color
{
public:
    SeparationColor(CapyPDF_SeparationId ink, double tint)
    {
        auto const error = capy_color_set_separation(*this, ink, tint);
        if (error) throw capypdf::PdfException(capy_error_message(error));
    }
};

class LabPaint : public capypdf::Color
{
public:
    LabPaint(CapyPDF_LabColorSpaceId id, double l, double a, double b)
    {
        auto const error = capy_color_set_lab(*this, id, l, a, b);
        if (error) throw capypdf::PdfException(capy_error_message(error));
    }
};

/// A number as a calculator function takes one: plain decimals.
std::string calculator_number(double v)
{
    auto s = std::format("{:.6f}", std::abs(v) < 5e-7 ? 0.0 : v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.') s.pop_back();
    return s;
}

/**
 * Calculator code that takes the tint on the stack to its colour by straight lines between
 * samples `from` and `to`, `samples[i]` being the colour at tint i / (samples.size() - 1):
 * halving the span at each test, so the deepest is a few procedures down.
 */
std::string between_samples(std::vector<std::vector<double>> const &samples, std::size_t from, std::size_t to)
{
    double const n = samples.size() - 1;
    if (to - from > 1) {
        auto const middle = (from + to) / 2;
        return std::format("dup {} lt {{ {} }} {{ {} }} ifelse", calculator_number(middle / n),
                           between_samples(samples, from, middle), between_samples(samples, middle, to));
    }
    // From the tint u past this segment's start, each channel a + u * slope, left in order.
    auto const &a = samples[from], &b = samples[to];
    std::string out = from ? calculator_number(from / n) + " sub" : std::string();
    for (std::size_t c = 0; c < a.size(); ++c) {
        auto const line = std::format("{} mul {} add", calculator_number((b[c] - a[c]) * n), calculator_number(a[c]));
        out += (out.empty() ? "" : " ") + (c + 1 < a.size() ? "dup " + line + " exch" : line);
    }
    return out;
}

} // namespace

CapyPDF_LabColorSpaceId DocumentGenerator::add_lab()
{
    CapyPDF_LabColorSpaceId id;
    // D50, matching LittleCMS's Lab profile; PROOF's stored a/b scale is -128..127.
    auto const error = capy_generator_add_lab_colorspace(*this, 0.9642, 1.0, 0.8249, -128, 127, -128, 127, &id);
    if (error) throw capypdf::PdfException(capy_error_message(error));
    return id;
}

CapyPDF_SeparationId DocumentGenerator::add_registration_ink(CapyPDF_FunctionId tint_transform,
                                                            CapyPDF_Device_Colorspace alternate)
{
    return add_ink("All", tint_transform, alternate);
}

CapyPDF_SeparationId DocumentGenerator::add_ink(std::string_view name, CapyPDF_FunctionId tint_transform,
                                                CapyPDF_Device_Colorspace alternate)
{
    CapyPDF_SeparationId separation;
    auto const error = capy_generator_add_separation(*this, name.data(), static_cast<int32_t>(name.size()), alternate,
                                                     tint_transform, &separation);
    if (error) throw capypdf::PdfException(capy_error_message(error));
    return separation;
}

std::optional<CapyPDF_SeparationId> DocumentGenerator::add_icc_ink(std::string_view name, CapyPDF_FunctionId tint_transform,
                                                                   CapyPDF_IccColorSpaceId alternate)
{
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
    return capypdf::proof::add_icc_separation(*this, name, alternate, tint_transform);
#else
    return {};
#endif
}

std::optional<CapyPDF_IccColorSpaceId> DocumentGenerator::separation_space(CapyPDF_SeparationId plate)
{
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
    return capypdf::proof::separation_space(*this, plate);
#else
    return {};
#endif
}

std::optional<CapyPDF_IccColorSpaceId>
DocumentGenerator::add_ink_space(std::vector<std::pair<std::string, CapyPDF_SeparationId>> const &inks,
                                 std::vector<std::string_view> const &process,
                                 std::optional<CapyPDF_IccColorSpaceId> alternate, CapyPDF_FunctionId tint_transform)
{
#ifdef PROOF_CAPYPDF_ICC_SEPARATION
    return capypdf::proof::add_ink_space(*this, inks, process, alternate, tint_transform);
#else
    return {};
#endif
}

// The generic swatch reader has no document with which to resolve a named ICC space.
static std::optional<SpotInk::Ink> pdf_ink(SPGradient const &swatch)
{
    auto text = swatch.getAttribute("proof:ink-alternate");
    auto name = swatch.getAttribute("proof:ink");
    if (name && *name && text && std::string_view(text).find("icc-color(") != std::string_view::npos) {
        auto alternate = Ink::Detail::original(*swatch.document, text);
        if (alternate && alternate->getSpace()->getComponentType() == Colors::Space::Type::CMYK) {
            auto tint = swatch.getAttribute("proof:ink-tint");
            return SpotInk::Ink{name, *alternate, tint ? Ink::Detail::number(tint).value_or(-1.) : 1.};
        }
    }
    return SpotInk::read(swatch.getRepr());
}

std::optional<CapyPDF_SeparationId> Document::ink_plate(SpotInk::Ink const &ink, SPDocument *document)
{
    using Colors::Space::Type;
    auto const &alternate = ink.alternate;
    if (!std::isfinite(ink.tint) || ink.tint < 0.0 || ink.tint > 1.0 || alternate.getOpacity() != 1.0) return {};
    if (ink.name != "All") return spot_plate(ink.name, alternate, document);

    // The imported Registration swatch is the reserved ink All. Its canonical CMYK definition
    // prints on every plate, rather than becoming four process inks or an ordinary spot.
    auto const space = alternate.getSpace();
    auto const type = space ? space->getComponentType() : Type::NONE;
    bool const cmyk = type == Type::CMYK && alternate[0] == 1.0 && alternate[1] == 1.0 && alternate[2] == 1.0 &&
                      alternate[3] == 1.0;
    // An RGB document's Registration is RGB black, and Illustrator's pages draw it
    // /Separation /All /DeviceRGB.
    bool const rgb = type == Type::RGB && alternate[0] == 0.0 && alternate[1] == 0.0 && alternate[2] == 0.0;
    if (!cmyk && !rgb) return {};
    auto &registration = cmyk ? _registration_ink : _registration_rgb_ink;
    if (!registration) {
        // CapyPDF accepts only calculator functions for Separation tint transforms. This maps t to
        // the CMYK alternate t,t,t,t, or to the RGB alternate 1-t,1-t,1-t.
        double domain[]{0, 1};
        double range[]{0, 1, 0, 1, 0, 1, 0, 1};
        capypdf::Type4Function tint_transform(domain, 2, range, cmyk ? 8 : 6,
                                              cmyk ? "{ dup dup dup }" : "{ 1 exch sub dup dup }", -1);
        auto const function = _gen.add_function(tint_transform);
        registration = _gen.add_registration_ink(function, cmyk ? CAPY_DEVICE_CS_CMYK : CAPY_DEVICE_CS_RGB);
    }
    return registration;
}

/**
 * A spot ink's plate, its tint transform taking a tint to the colour the ink shows at it
 * (SpotInk::display_color) as the document prints colour. In a CMYK document that is the
 * document's CMYK, as the canvas and the .ai writer take paint there: a CMYK ink's own numbers
 * times the tint, a Lab or RGB ink converted, in the document's ICC space when it has a profile
 * (so the alternate draws as its process colour does). Elsewhere a CMYK ink keeps its numbers in
 * DeviceCMYK, and the others are RGB. A press gets the ink on its own plate; a proof without it
 * the alternate. A straight scale is one line; a converted ink's tints are 32 straight pieces of
 * its own curve.
 */
std::optional<CapyPDF_SeparationId> Document::spot_plate(std::string const &name, Colors::Color const &alternate,
                                                         SPDocument *document)
{
    using Colors::Space::Type;
    if (name.empty()) {
        report.error(current_object, _("Spot ink name is empty."));
        return {};
    }
    if (alternate.getSpace() && alternate.getSpace()->getComponentType() == Type::LAB) {
        report.add(current_object, document && Colors::DocumentColors::mode(document) == Type::CMYK
            ? _("Lab spot alternate was converted to CMYK.") : _("Lab spot alternate was converted to RGB."), Severity::Warning);
    }
    auto const foreign = foreign_cmyk(alternate.getSpace());
    auto const definition = alternate.toString(false);
    if (auto const known = _plates.find(name); known != _plates.end()) {
        // One name, one plate: what PDF names an ink by is its plate.
        if (known->second.first != definition) {
            g_warning("Spot ink '%s' has two definitions; PDF output gives it the first one's alternate.", name.c_str());
        }
        return known->second.second;
    }
    auto &plate = _plates[name];
    plate.first = definition;
    bool const valid_name = g_utf8_validate(name.data(), name.size(), nullptr) &&
        std::all_of(name.begin(), name.end(), [](unsigned char c) { return c >= 0x20 && c != 0x7f; });
    auto const space = alternate.getSpace();
    if (!valid_name || name == "None" || !space) {
        g_warning("Spot ink '%s' can't be named in PDF: it is drawn in its display colour, without a plate.",
                  name.c_str());
        return {};
    }
    bool const ink_cmyk = space->getComponentType() == Type::CMYK && space->getComponentCount() == 4;
    std::shared_ptr<Colors::Space::AnySpace> target;
    if (document && Colors::DocumentColors::mode(document) == Type::CMYK) {
        target = Colors::DocumentColors::assignedSpace(document);
        if (!target) target = Colors::Manager::get().find(Type::CMYK);
    }
    bool const cmyk = ink_cmyk || target;
    std::vector<std::vector<double>> samples;
    for (int i = 0; i <= 32; ++i) {
        std::optional<Colors::Color> values;
        if (ink_cmyk) {
            // CMS colours can have any model. Scale CMYK toward zero ink.
            samples.push_back({alternate[0] * i / 32., alternate[1] * i / 32.,
                               alternate[2] * i / 32., alternate[3] * i / 32.});
            continue;
        }
        auto const shown = SpotInk::display_color(alternate, i / 32.0);
        if (target) {
            auto const read = Colors::DocumentColors::interpret(document, shown);
            values = read.getSpace()->getComponentType() == Type::CMYK ? std::optional(read) : read.converted(target);
        } else {
            values = shown.converted(Type::RGB);
        }
        if (!values || values->getValues().size() < (cmyk ? 4u : 3u)) return {};
        std::vector<double> channels;
        for (unsigned c = 0; c < (cmyk ? 4u : 3u); ++c) channels.push_back(std::clamp((*values)[c], 0.0, 1.0));
        samples.push_back(std::move(channels));
    }
    // Straight from paper to the full ink: two samples say it all.
    bool straight = true;
    for (std::size_t i = 1; i + 1 < samples.size() && straight; ++i) {
        for (std::size_t c = 0; c < samples[i].size(); ++c) {
            auto const on_line = samples.front()[c] + (samples.back()[c] - samples.front()[c]) * i / (samples.size() - 1.0);
            straight = straight && std::abs(samples[i][c] - on_line) < 1e-6;
        }
    }
    if (straight) samples = {samples.front(), samples.back()};
    double domain[]{0, 1};
    std::vector<double> range;
    for (std::size_t c = 0; c < samples.front().size(); ++c) range.insert(range.end(), {0.0, 1.0});
    auto const code = "{ " + between_samples(samples, 0, samples.size() - 1) + " }";
    capypdf::Type4Function transform(domain, 2, range.data(), static_cast<int32_t>(range.size()), code.c_str(),
                                     static_cast<int32_t>(code.size()));
    auto const function = _gen.add_function(transform);
    if (foreign) {
        if (auto const ink = _gen.add_icc_ink(name, function, *foreign)) return plate.second = ink;
        throw std::runtime_error("Cannot keep the spot ink's CMYK profile.");
    }
    plate.second = _gen.add_ink(name, function, cmyk ? CAPY_DEVICE_CS_CMYK : CAPY_DEVICE_CS_RGB);
    return plate.second;
}

/**
 * Get the blend mode for capyPDF output.
 */
CapyPDF_Blend_Mode get_blendmode(SPBlendMode mode)
{
    switch (mode) {
        case SP_CSS_BLEND_MULTIPLY:
            return CAPY_BM_MULTIPLY;
        case SP_CSS_BLEND_SCREEN:
            return CAPY_BM_SCREEN;
        case SP_CSS_BLEND_DARKEN:
            return CAPY_BM_DARKEN;
        case SP_CSS_BLEND_LIGHTEN:
            return CAPY_BM_LIGHTEN;
        case SP_CSS_BLEND_OVERLAY:
            return CAPY_BM_OVERLAY;
        case SP_CSS_BLEND_COLORDODGE:
            return CAPY_BM_COLORDODGE;
        case SP_CSS_BLEND_COLORBURN:
            return CAPY_BM_COLORBURN;
        case SP_CSS_BLEND_HARDLIGHT:
            return CAPY_BM_HARDLIGHT;
        case SP_CSS_BLEND_SOFTLIGHT:
            return CAPY_BM_SOFTLIGHT;
        case SP_CSS_BLEND_DIFFERENCE:
            return CAPY_BM_DIFFERENCE;
        case SP_CSS_BLEND_EXCLUSION:
            return CAPY_BM_EXCLUSION;
        case SP_CSS_BLEND_HUE:
            return CAPY_BM_HUE;
        case SP_CSS_BLEND_SATURATION:
            return CAPY_BM_SATURATION;
        case SP_CSS_BLEND_COLOR:
            return CAPY_BM_COLOR;
        case SP_CSS_BLEND_LUMINOSITY:
            return CAPY_BM_LUMINOSITY;
        default:
            break;
    }
    return CAPY_BM_NORMAL;
}

CapyPDF_Line_Cap get_linecap(SPStrokeCapType mode)
{
    switch (mode) {
        case SP_STROKE_LINECAP_SQUARE:
            return CAPY_LC_PROJECTION;
        case SP_STROKE_LINECAP_ROUND:
            return CAPY_LC_ROUND;
        case SP_STROKE_LINECAP_BUTT:
        default:
            break;
    }
    return CAPY_LC_BUTT;
}

CapyPDF_Line_Join get_linejoin(SPStrokeJoinType mode)
{
    switch (mode) {
        case SP_STROKE_LINEJOIN_ROUND:
            return CAPY_LJ_ROUND;
        case SP_STROKE_LINEJOIN_BEVEL:
            return CAPY_LJ_BEVEL;
        case SP_STROKE_LINEJOIN_MITER:
        default:
            break;
    }
    return CAPY_LJ_MITER;
}

/**
 * Returns true if the gradient has transparency.
 */
bool style_has_gradient_transparency(SPStyle const *style)
{
    if (style->fill.set && style->fill.href) {
        if (gradient_has_transparency(style->fill.href->getObject())) {
            return true;
        }
    }
    if (style->stroke.set && style->stroke.href) {
        if (gradient_has_transparency(style->stroke.href->getObject())) {
            return true;
        }
    }
    return false;
}

bool inherits_dashes(SPStyle const *style)
{
    for (auto object = style->object ? style->object->parent : nullptr; object; object = object->parent) {
        if (object->style && !object->style->stroke_dasharray.get_computed().empty()) return true;
    }
    return false;
}

/**
 * A transparent solid colour or a paint server with no stops, size or art
 * leaves no mark. Keep markers and the other paint operation independent.
 */
static bool empty_paint(SPIPaint const &paint)
{
    if (paint.isColor()) return paint.getColor().getOpacity() == 0.0;
    if (!paint.isPaintserver()) return false;
    auto const *server = paint.href->getObject();
    if (!server->isValid()) return true;
    if (auto const *pattern = cast<SPPattern>(server)) {
        auto const *root = pattern->rootPattern();
        return !root || !root->hasItemChildren();
    }
    return false;
}

/// A PDF hairline still draws at width zero. Fill and stroke opacities
/// are the computed values, including those inherited from a group.
static bool zero_coverage(SPStyle const &style, bool stroke)
{
    if (!stroke) return style.fill_opacity.value == 0;
    return style.stroke_opacity.value == 0 ||
           (!style.stroke_extensions.hairline && style.stroke_width.computed < 1e-9);
}

/**
 * Get a PDF specific layer painting pattern for fill, stroke and markers.
 */
std::vector<PaintLayer> get_paint_layers(SPStyle const *style, SPStyle const *context_style, bool markers)
{
    std::vector<PaintLayer> output;

    // If context paint is used outside of a marker or clone, we do not output them if not context_style is provided.
    auto context_paint_is_none = [context_style](SPIPaint const &paint) {
        return (paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL && (!context_style || context_style->fill.isNone())) ||
               (paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE && (!context_style || context_style->stroke.isNone()));
    };
    auto empty = [context_style](SPIPaint const &paint) {
        if (context_style && paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL) return empty_paint(context_style->fill);
        if (context_style && paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE) return empty_paint(context_style->stroke);
        return empty_paint(paint);
    };
    bool no_fill = style->fill.isNone() || zero_coverage(*style, false) ||
                   context_paint_is_none(style->fill) || empty(style->fill);
    bool no_stroke = style->stroke.isNone() || zero_coverage(*style, true) ||
                     context_paint_is_none(style->stroke) || empty(style->stroke);

    if (no_fill && no_stroke && !markers) {
        return output;
    }

    auto layers = style->paint_order.get_layers();

    for (auto i = 0; i < 3; i++) {
        auto layer = layers[i];
        /* PDF's FillStroke paint operator is Atomic, not two operations like it is in SVG:

        https://github.com/pdf-association/pdf-differences/tree/main/Atomic-Fill%2BStroke

        auto next = i < 2 ? layers[i + 1] : SP_CSS_PAINT_ORDER_NORMAL;
        if (layer == SP_CSS_PAINT_ORDER_FILL && next == SP_CSS_PAINT_ORDER_STROKE && !no_fill && !no_stroke) {
            output.push_back(PAINT_FILLSTROKE);
            i++; // Stroke is already done, skip it.
        } else */
        if (layer == SP_CSS_PAINT_ORDER_FILL && !no_fill) {
            output.push_back(PAINT_FILL);
        } else if (layer == SP_CSS_PAINT_ORDER_STROKE && !no_stroke) {
            output.push_back(PAINT_STROKE);
        } else if (layer == SP_CSS_PAINT_ORDER_MARKER) {
            output.push_back(PAINT_MARKERS);
        }
    }
    return output;
}

/**
 * Return true if this shape's style requires a PDF transparency group.
 */
bool style_needs_group(SPStyle const *style)
{
    // These things are in the graphics-state, plus gradients and pattern use.
    return style->opacity.as_double() < 1.0 || get_blendmode(style->mix_blend_mode.value) ||
           (style->fill.set && style->fill.href && style->fill.href->getObject()) ||
           (style->stroke.set && style->stroke.href && style->stroke.href->getObject());
}

/**
 * Set the style for any graphic from the SVG style
 *
 * @param style - The SPStyle for this SPObject
 *
 * @returns A GraphicsStateId for the object added to the document, or none if none is needed.
 */
std::optional<CapyPDF_GraphicsStateId>
Document::get_group_graphics_state(SPStyle const *style, std::optional<CapyPDF_TransparencyGroupId> soft_mask)
{
    if (!style) {
        return {};
    }

    auto gstate = capypdf::GraphicsState();
    bool gs_used = false;

    if (soft_mask) {
        auto smask = capypdf::SoftMask(CAPY_SOFT_MASK_LUMINOSITY, *soft_mask);
        gstate.set_SMask(_gen.add_soft_mask(smask));
        gs_used = true;
    }
    if (style->mix_blend_mode.set) {
        gstate.set_BM(get_blendmode(style->mix_blend_mode.value));
        gs_used = true;
    }
    if (style->opacity.as_double() < 1.0) {
        gstate.set_ca(style->opacity.as_double());
        gs_used = true;
    }
    if (gs_used) {
        return _gen.add_graphics_state(gstate);
    }

    return {};
}

SPIPaint const &layer_paint(SPStyle const &style, bool stroke, SPStyle const *context_style)
{
    SPIPaint const &own = stroke ? static_cast<SPIPaint const &>(style.stroke) : style.fill;
    if (context_style && own.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL) return context_style->fill;
    if (context_style && own.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE) return context_style->stroke;
    return own;
}

double layer_opacity(SPStyle const &style, bool stroke, SPStyle const *context_style)
{
    auto const &paint = layer_paint(style, stroke, context_style);
    double const alpha = stroke ? style.stroke_opacity.as_double() : style.fill_opacity.as_double();
    // A colour's PDF operands have no alpha channel. A fading gradient
    // supplies its stop alphas through a separate luminosity mask.
    return paint.isColor() ? alpha * paint.getColor().getOpacity() : alpha;
}

/**
 * PROOF: Gives one fill or stroke its opacity, in a graphics state of its own. One whose gradient fades
 * is painted through a mask of itself, which must not reach what else the object is painted with.
 *
 * @arg frame - Where the paint goes. A fading gradient's mask covers all of it.
 * @arg paint - Paints the same fill or stroke into the mask, in the coordinates that are in force here.
 *
 * @returns Whether there is a state to restore once it is painted.
 */
bool DrawContext::begin_layer(SPStyle const &style, bool stroke, SPStyle const *context_style, PaintFrame const &frame,
                              std::function<void(DrawContext &, PaintFrame const &)> const &paint)
{
    if (_soft_mask) return false; // The opacity is in its grey.
    auto const &ink = layer_paint(style, stroke, context_style);
    double const opacity = layer_opacity(style, stroke, context_style);
    capypdf::GraphicsState state;
    if (frame.cover && ink.isPaintserver() && gradient_has_transparency(ink.href->getObject())) {
        GroupContext mask(_doc, frame.cover, true);
        paint(mask, {frame.box, frame.cover, Geom::identity()});
        auto const group = _doc._gen.add_transparency_group(mask._ctx);
        capypdf::SoftMask luminosity(CAPY_SOFT_MASK_LUMINOSITY, group);
        state.set_SMask(_doc._gen.add_soft_mask(luminosity));
    } else if (opacity < 1.0) {
        // Both, whichever this is: Poppler draws the strokes in a pattern's tile with the opacity for strokes.
        state.set_ca(opacity);
        state.set_CA(opacity);
    } else {
        return false;
    }
    save_state();
    _ctx.cmd_gs(_doc._gen.add_graphics_state(state));
    return true;
}

// M1: fill and stroke are separate PDF operations here. Select both flags for
// each pass, including ordinary paint. These states change no alpha or mask.
CapyPDF_GraphicsStateId Document::overprint_state(bool on, unsigned mode)
{
    auto &id = _overprint_states[on][mode];
    if (!id) {
        capypdf::GraphicsState state;
        state.set_OP(on);
        state.set_op(on);
        state.set_OPM(mode);
        id = _gen.add_graphics_state(state);
    }
    return *id;
}

bool blocks_overprint(SPItem const &item)
{
    auto const *style = item.style;
    auto const knockout = item.getAttribute("proof:knockout");
    return !style || item.getMaskObject() || item.isFiltered() ||
           style->opacity.as_double() < 1 || style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL ||
           style->isolation.value == SP_CSS_ISOLATION_ISOLATE ||
           (knockout && std::string_view(knockout) != "false") || is<SPSymbol>(&item) || is<SPMarker>(&item);
}

std::variant<Ink::InkColour, Ink::UnknownPaint> qualify_overprint(
    Ink::PaintResolver &resolver, SPObject const &owner, SPStyle const &style,
    bool stroke, unsigned mode, bool blocked)
{
    using namespace Ink;
    auto const &context = resolver.context();
    auto reject = [](char const *why) { return UnknownPaint{why}; };
    if (blocked || style_has_gradient_transparency(&style)) {
        return reject(_("Check the group, mask or transparency settings."));
    }
    if (!context.colour.cmyk || !context.colour.unknown.empty()) {
        return reject(_("Use a CMYK document with a valid colour setup."));
    }
    auto paint = stroke ? resolver.stroke(style, owner) : resolver.fill(style, owner);
    if (std::holds_alternative<UnknownPaint>(paint.value)) {
        return reject(_("Check the colour or ink definition. Use a solid CMYK colour or ink."));
    }
    auto colour = std::get_if<InkColour>(&paint.value);
    if (!colour) return reject(_("Choose a solid CMYK colour or ink."));
    if (colour->source == SourceSpace::Separation || colour->source == SourceSpace::All) {
        auto server = stroke ? style.getStrokePaintServer() : style.getFillPaintServer();
        auto swatch = cast<SPGradient>(server);
        if (!swatch || !swatch->isSolid()) return reject(_("Choose a solid ink swatch."));
        auto ink = pdf_ink(*swatch);
        if (!ink || ink->alternate.getOpacity() != 1) return reject(_("Give the ink an opaque alternate colour."));
        if (colour->source == SourceSpace::All) {
            auto const &a = ink->alternate;
            if (a.getSpace()->getComponentType() != Colors::Space::Type::CMYK ||
                a[0] != 1 || a[1] != 1 || a[2] != 1 || a[3] != 1) {
                return reject(_("Use Registration with all four inks at 100%."));
            }
        }
    } else if (colour->source != SourceSpace::DeviceCMYK) {
        switch (colour->source) {
            case SourceSpace::IccCMYK: return reject(_("Use the document's CMYK profile or an ink."));
            case SourceSpace::IccRGB:
            case SourceSpace::DeviceRGB: return reject(_("Use CMYK or ink instead of RGB."));
            case SourceSpace::Lab: return reject(_("Use CMYK or ink instead of Lab."));
            case SourceSpace::IccGray:
            case SourceSpace::DeviceGray: return reject(_("Use CMYK or ink instead of grey."));
            default: return reject(_("Choose a solid CMYK colour or ink."));
        }
    }
    // CapyPDF writes k/K operands with six decimal places. In OPM 1 a
    // value rounded to zero leaves the whole plate underneath untouched.
    // Qualify the exported copy before both the plate scene and PDF use it.
    if (mode == 1 && colour->source == SourceSpace::DeviceCMYK) {
        for (auto &v : colour->process) {
            if (v > 0 && v < 1e-6 && std::format("{:f}", v) == "0.000000") v = 0;
        }
    }
    auto const device = EffectiveSpace::DeviceCMYK;
    auto set = painted_colourants(*colour, PaintClass::Flat, true, mode, {device, device}, context.target);
    if (std::holds_alternative<UnknownPaint>(set)) return reject(_("Check which inks will print on this press."));
    return *colour;
}

void Document::prepare_overprint(SPDocument &doc, bool native)
{
    using namespace Ink;
    if (auto space = Colors::DocumentColors::assignedSpace(&doc);
        space && space->getComponentType() == Colors::Space::Type::CMYK) {
        _press = _profiles.freeze(space->getProfile());
    }
    std::optional<PaintResolver> resolver;
    auto visit = [&](auto &self, SPItem const *item, bool blocked, SPUse const *owner) -> void {
        if (paint_hidden(*item)) return;
        auto const use = cast<SPUse>(item);
        if (use && !owner) owner = use;
        auto target = use ? use->child : nullptr;
        while (auto link = cast<SPUse>(target)) target = link->child;
        auto carrier = [](SPObject const *o) { return is<SPShape>(o) || is<SPText>(o) || is<SPFlowtext>(o); };
        blocked = blocked || blocks_overprint(*item) || (use && !carrier(target) && !is<SPGroup>(target));

        auto prepare = [&](SPObject const *paint, SPStyle const *style, bool unavailable,
                           Text::Layout::InputStreamTextSource const *src) {
            auto flags = carrier(item) ? PaintResolver::instance_overprint(*paint) : PaintResolver::overprint(*paint);
            if (!flags.fill && !flags.stroke && flags.unknown.empty() && !flags.mode) return;

            auto id = get_id(owner ? static_cast<SPItem const *>(owner) : item);
            if (src) id += " “" + Glib::ustring(src->text_begin, src->text_end).raw() + "”";
            auto warn = [&](std::string reason) { report.add(id, std::move(reason), Severity::Warning); };
            if (!carrier(item)) {
                if (flags.fill || flags.stroke || !flags.unknown.empty()) {
                    warn(_("Only flat paths and text support overprint. This object's overprint was left off in the PDF."));
                }
                return;
            }
            auto &ink = src ? _text_inks[src->source] : _path_inks[item];
            ink.label = id;
            ink.mode = flags.mode.value_or(1);
            if (!flags.unknown.empty()) {
                warn(_("Invalid overprint flags or mode. Overprint was left off in the PDF."));
                return;
            }
            if (!flags.fill && !flags.stroke) return;
            if (!resolver) resolver.emplace(doc);
            auto resolve = [&](bool stroke) -> std::optional<InkColour> {
                auto result = qualify_overprint(*resolver, *paint, *style, stroke, ink.mode, unavailable);
                if (auto why = std::get_if<UnknownPaint>(&result)) {
                    warn(Glib::ustring::compose(stroke ? _("Stroke overprint was left off in the PDF. %1")
                                                       : _("Fill overprint was left off in the PDF. %1"), why->reason).raw());
                    return {};
                }
                return std::get<InkColour>(std::move(result));
            };
            if (flags.fill) ink.fill = resolve(false);
            if (flags.stroke) ink.stroke = resolve(true);
            if (native && !ink.mode) {
                warn(_("The PDF page uses overprint mode 0. Private Illustrator records keep the flags only."));
            }
            if (!ink.fill && !ink.stroke) return;
            _direct.insert(item);
            // An isolated wrapper around the instance would lose its backdrop.
            if (owner) {
                for (auto parent = item->parent; parent; parent = parent->parent) {
                    if (auto link = cast<SPUse>(parent)) _direct.insert(link);
                    if (parent == owner) break;
                }
            }
        };
        auto layout = is<SPText>(item) ? &cast<SPText>(item)->layout :
                      is<SPFlowtext>(item) ? &cast<SPFlowtext>(item)->layout : nullptr;
        if (layout) {
            for (auto entry : layout->input_stream()) {
                auto src = dynamic_cast<Text::Layout::InputStreamTextSource const *>(entry);
                if (!src || !src->source || !src->text_length || !Text::span_paints(*src)) continue;
                auto paint = is<SPString>(src->source) ? src->source->parent : src->source;
                bool unavailable = blocked;
                for (auto p = paint; p && p != item; p = p->parent) {
                    if (auto span = cast<SPItem>(p)) unavailable |= blocks_overprint(*span);
                }
                prepare(paint, src->style, unavailable, src);
            }
            return;
        }
        if (!carrier(target) && !is<SPGroup>(target)) prepare(item, item->style, blocked, nullptr);
        for (auto const &child : item->children) {
            if (auto next = cast<SPItem>(&child)) self(self, next, blocked, owner);
        }
    };
    visit(visit, doc.getRoot(), false, nullptr);
}


/**
 * Load a font and cache the results.
 *
 * @param filename - The filename to the font to use.
 *
 * @returns the FontId in capypdf to use.
 */
std::optional<std::pair<std::string, CapyPDF_FontId>> Document::get_font(std::shared_ptr<FontInstance> font)
{
    auto filename = font->GetFilename();
    if (export_test_failure("font", current_object)) filename = "PROOF-test-unloadable-font";
    auto key = filename;
    auto *hb = pango_font_get_hb_font(font->get_font());
    auto *face = hb ? hb_font_get_face(hb) : nullptr;
    bool const variable = face && hb_ot_var_has_data(face);
    if (variable) {
        // Cache actual loaded coordinates, including named instances and CSS defaults.
        key += "#" + std::to_string(hb_face_get_index(face));
        unsigned count = hb_ot_var_get_axis_count(face), set = 0;
        std::vector<hb_ot_var_axis_info_t> axes(count);
        hb_ot_var_get_axis_infos(face, 0, &count, axes.data());
        auto const *coords = hb_font_get_var_coords_design(hb, &set);
        if (set && (set != count || !coords)) return {};
        for (unsigned i = 0; i < count; ++i) {
            key += "/" + std::to_string(set ? coords[i] : axes[i].default_value);
        }
    }

    if (!_font_cache.contains(key)) {
        try {
            auto fontprops = capypdf::FontProperties();
            if (variable) {
                auto frozen = static_font(*font);
                auto const id = _gen.load_font(frozen->path.c_str(), fontprops);
                _static_fonts.emplace(key, std::move(frozen));
                _font_cache[key] = id;
            } else {
                _font_cache[key] = _gen.load_font(filename.c_str(), fontprops);
            }
        } catch (std::exception const &err) {
            std::cerr << "Can't load font: '" << filename.c_str() << "': " << err.what() << "\n";
            return {};
        }
    }
    return {{key, _font_cache[key]}};
}

// A marker takes its context from the owning shape. A clone takes it from
// an SPUse. Only markers fit a context tile to each child on the canvas
// (DrawingItem::setChildrenStyle).
static bool marker_pattern(SPIPaint const &paint, SPStyle const *context_style)
{
    if (!context_style || !paint.isContext() || !is<SPShape>(context_style->object)) return false;
    return is<SPPattern>(paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL
                             ? context_style->getFillPaintServer() : context_style->getStrokePaintServer());
}

/**
 * Generate a solid color, gradient or pattern based on the SPIPaint
 */
std::optional<capypdf::Color> Document::get_paint(SPIPaint const &paint, SPStyle const *context_style,
                                                  std::optional<double> opacity, PaintFrame const &frame)
{
    if (context_style && paint.isContext()) {
        auto const &source = paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL
                           ? static_cast<SPIPaint const &>(context_style->fill) : context_style->stroke;
        // Preserve the original placement of gradients and clone paints.
        if (marker_pattern(paint, context_style)) return get_paint(source, nullptr, opacity, frame);
        return get_paint(source, nullptr, opacity);
    }

    if (paint.isNone()) {
        return {};
    }

    // The mask has its own RGB luminosity group. Opacity-only passes
    // still describe the alpha of this paint, independently of its K.
    auto flat = [&](Colors::Color const &value) {
        if (frame.luminosity && !opacity) {
            if (auto coverage = MaskPaint::neutral_coverage(value)) {
                capypdf::Color grey;
                grey.set_rgb(*coverage, *coverage, *coverage);
                return grey;
            }
        }
        return get_color(value, opacity);
    };
    if (paint.isColor()) {
        return flat(paint.getColor());
    }

    if (empty_paint(paint)) {
        return {};
    }

    capypdf::Color out;
    if (paint.isPaintserver()) {
        auto swatch = cast<SPGradient>(paint.href ? paint.href->getObject() : nullptr);
        if (swatch) note_gradient(swatch, opacity);
        if (swatch && swatch->isSolid()) {
            // A mask still needs its preview luminosity; do not introduce an ink into that
            // rendering pass.
            auto ink = pdf_ink(*swatch);
            if (!ink && swatch->getVector()) ink = pdf_ink(*swatch->getVector());
            // PROOF: any other ink goes on its own plate.
            if (auto const plate = !opacity && ink ? ink_plate(*ink, swatch->document) : std::nullopt) {
                return capypdf::Color{SeparationColor(*plate, ink->tint)};
            }
            // A plain swatch is flat paint. Its RGB preview loses Lab and press numbers.
            auto const *vector = swatch->getGradientVector();
            if (!ink && vector && !vector->stops.empty() && vector->stops[0].color &&
                (frame.luminosity || vector->stops[0].color->getSpace()->getComponentType() == Colors::Space::Type::LAB ||
                 vector->stops[0].color->getSpace()->getComponentType() == Colors::Space::Type::CMYK)) {
                return flat(*vector->stops[0].color);
            }
            return get_color(swatch->getPreviewAverageColor(), opacity);
        } else if (auto pattern_id = get_pattern(paint.href ? paint.href->getObject() : nullptr, opacity, frame)) {
            out.set_pattern(*pattern_id);
        } else {
            // PROOF: it was painted solid black.
            report.add(current_object, _("A gradient or pattern could not be made for the PDF. It was left out."), Severity::Warning);
            if (!_empty_pattern) {
                auto nothing = PatternContext(*this, Geom::Rect(0, 0, 1, 1));
                _empty_pattern = _gen.add_tiling_pattern(nothing._ctx);
            }
            out.set_pattern(*_empty_pattern);
        }
    } else if (!context_style && (paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL ||
                                  paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE)) {
        g_warning("Context style requested but no context style available.");
        out.set_rgb(0, 0, 0);
    } else {
        g_warning("Fill style not supported: '%s'", paint.get_value().c_str());
        out.set_rgb(0, 0, 0); // Black default on error
    }
    return out;
}

capypdf::Color Document::get_color(Colors::Color const &color, std::optional<double> opacity)
{
    auto space = color.getSpace();

    capypdf::Color out;
    if (opacity) {
        if (space->getComponentType() == Colors::Space::Type::LAB) report.add(current_object,
            _("Lab colour was converted to gray for an opacity mask."), Severity::Warning);
        out.set_gray(*opacity * color.getOpacity());
    } else if (auto cmyk = std::dynamic_pointer_cast<Colors::Space::DeviceCMYK>(space)) {
        out.set_cmyk(color[0], color[1], color[2], color[3]);
    } else if (auto cms = std::dynamic_pointer_cast<Colors::Space::CMS>(space)) {
        if (!cms->hasValidCmsProfile()) {
            // An unresolved profile stores the three fallback channels in
            // front of the original components. They aren't one ICC colour.
            auto const rgb = color.converted(Colors::Space::Type::RGB);
            if (!rgb) throw std::runtime_error("Could not read the SVG fallback color.");
            report.add(current_object, Glib::ustring::compose(
                _("Profile %1 is unavailable. The SVG fallback color was used."), cms->getName()).raw(),
                Severity::Warning);
            return get_color(*rgb, {});
        }
        if (cms->getComponentType() == Colors::Space::Type::LAB) {
            // SVG icc-color stores normalized channels. Writing those directly
            // as ICCBased Lab makes a middle lightness read as almost black.
            // Honour the source profile, then emit ordinary D50 PDF Lab units.
            auto const lab = color.converted(Colors::Space::Type::LAB);
            if (!lab) throw std::runtime_error("Could not convert the Lab profile to PDF Lab.");
            report.add(current_object, Glib::ustring::compose(
                _("Lab profile %1 was converted to D50 Lab for PDF."), cms->getName()).raw(),
                Severity::Warning, true);
            return get_color(*lab, {});
        }
        if (auto icc_id = cms->getComponentType() == Colors::Space::Type::CMYK
                             ? foreign_cmyk(cms) : get_icc_profile(cms)) {
            auto vals = color.getValues();
            out.set_icc(*icc_id, vals.data(), cms->getComponentCount());
        } else if (cms->getComponentType() == Colors::Space::Type::CMYK) {
            out.set_cmyk(color[0], color[1], color[2], color[3]);
        } else {
            g_warning("Couldn't set icc color, icc profile didn't load.");
        }
    } else if (space->getType() == Colors::Space::Type::LAB) {
        auto const l = color[0] * 100, a = color[1] * 255 - 128, b = color[2] * 255 - 128;
        if (std::isfinite(l) && std::isfinite(a) && std::isfinite(b) && l >= 0 && l <= 100 &&
            a >= -128 && a <= 127 && b >= -128 && b <= 127) {
            if (!_lab) _lab = _gen.add_lab();
            out = LabPaint(*_lab, l, a, b);
        } else {
            report.add(current_object, _("Lab colour outside the PDF Lab range was converted to RGB."), Severity::Warning);
            auto const rgb = color.converted(Colors::Space::Type::RGB);
            if (!rgb) throw std::runtime_error("Could not convert Lab colour.");
            out.set_rgb((*rgb)[0], (*rgb)[1], (*rgb)[2]);
        }
    } else if (auto rgb = color.converted(Colors::Space::Type::RGB)) {
        out.set_rgb(rgb->get(0), rgb->get(1), rgb->get(2));
    } else {
        g_warning("Problem outputting color '%s' to PDF.", color.toString().c_str());
        out.set_rgb(0, 0, 0); // Black default on error
    }
    return out;
}

capypdf::Color Document::get_shading_color(Colors::Color const &color, std::optional<double> opacity)
{
    if (color.getSpace()->getComponentType() == Colors::Space::Type::LAB) {
        // E2 will supply a shading colour-space reference. Until then retain the RGB fallback.
        report.add(current_object, _("Lab colour was converted to RGB."), Severity::Warning);
        auto rgb = color.converted(Colors::Space::Type::RGB);
        if (!rgb) throw std::runtime_error("Could not convert Lab shading colour.");
        return get_color(*rgb, opacity);
    }
    // CapyPDF's shading functions accept device components, not ICC color objects.
    // Keep the profile's RGB/CMYK channels in the device space selected below.
    if (!opacity) {
        if (auto cms = std::dynamic_pointer_cast<Colors::Space::CMS>(color.getSpace())) {
            capypdf::Color out;
            if (cms->getComponentType() == Colors::Space::Type::CMYK) {
                out.set_cmyk(color[0], color[1], color[2], color[3]);
                return out;
            }
            if (cms->getComponentType() == Colors::Space::Type::RGB) {
                out.set_rgb(color[0], color[1], color[2]);
                return out;
            }
            // Other profile models use the same RGB fallback as get_colorspace().
            auto rgb = color.converted(Colors::Space::Type::RGB);
            if (!rgb) throw std::runtime_error("Could not convert the shading color to RGB.");
            return get_color(*rgb, opacity);
        }
    }
    return get_color(color, opacity);
}

std::optional<CapyPDF_IccColorSpaceId> Document::get_icc_profile(std::shared_ptr<Colors::Space::CMS> const &profile)
{
    auto bytes = _profiles.freeze(profile->getProfile());
    if (!bytes) throw std::runtime_error("Could not read colour profile.");
    if (auto it = _icc_cache.find(bytes); it != _icc_cache.end()) {
        return it->second;
    }
    std::optional<CapyPDF_IccColorSpaceId> id;
    if (profile->getComponentType() != Colors::Space::Type::CMYK || !Ink::press_numbers(_press, *bytes)) {
        // CapyPDF deduplicates different handles with identical bytes.
        id = _gen.add_icc_profile(reinterpret_cast<char const *>(bytes->data()), bytes->size(),
                                  profile->getComponentCount());
    }
    _icc_cache.emplace(bytes, id);
    return id;
}

// Shading functions carry the original components. A nonstandard RGB
// profile must accompany those numbers just as it does on a flat fill.
std::optional<CapyPDF_IccColorSpaceId> Document::shading_profile(std::shared_ptr<Colors::Space::AnySpace> const &space)
{
    auto const cms = std::dynamic_pointer_cast<Colors::Space::CMS>(space);
    if (!cms || !cms->hasValidCmsProfile()) return {};
    if (cms->getComponentType() != Colors::Space::Type::RGB) return foreign_cmyk(space);
    auto const profile = cms->getProfile();
    auto const bytes = _profiles.freeze(profile);
    if (!bytes) throw std::runtime_error("Could not read the RGB shading profile.");
    if (auto it = _rgb_shadings.find(bytes); it != _rgb_shadings.end()) return it->second;
    std::optional<CapyPDF_IccColorSpaceId> id;
    if (!Colors::CMS::is_standard_srgb(*profile)) id = get_icc_profile(cms);
    _rgb_shadings.emplace(bytes, id);
    return id;
}

std::optional<CapyPDF_IccColorSpaceId> Document::foreign_cmyk(std::shared_ptr<Colors::Space::AnySpace> const &space)
{
    auto cms = std::dynamic_pointer_cast<Colors::Space::CMS>(space);
    if (!cms || cms->getComponentType() != Colors::Space::Type::CMYK) return {};
    auto id = get_icc_profile(cms);
    if (id) {
        report.add(current_object, Glib::ustring::compose(
            _("PDF kept a different CMYK profile (%1, profile %2). Its ink amounts may change at print time."),
            cms->getProfile()->getName(), id->id + 1).raw(), Severity::Warning, true);
    }
    return id;
}

CapyPDF_Device_Colorspace Document::get_default_colorspace() const
{
    // TODO: Make this return the correct color space (icc, etc) for the document
    return CAPY_DEVICE_CS_RGB;
}

CapyPDF_Device_Colorspace Document::get_colorspace(std::shared_ptr<Colors::Space::AnySpace> const &space) const
{
    if (*space == Colors::Space::Type::CMYK) {
        return CAPY_DEVICE_CS_CMYK;
    } else if (*space == Colors::Space::Type::RGB) {
        return CAPY_DEVICE_CS_RGB;
    } else if (auto cms = std::dynamic_pointer_cast<Colors::Space::CMS>(space)) {
        // Component layout. A foreign CMYK shading carries its profile separately.
        switch (cms->getComponentType()) {
            case Colors::Space::Type::RGB:
                return CAPY_DEVICE_CS_RGB;
            case Colors::Space::Type::CMYK:
                return CAPY_DEVICE_CS_CMYK;
            default:
                break;
        }
    }
    return CAPY_DEVICE_CS_RGB;
}

// Because soft masks negate the use of draw opacities, we must fold them in.
std::optional<double> DrawContext::get_softmask(double opacity) const
{
    if (_soft_mask) {
        return opacity;
    }
    return {};
}

/**
 * Set the style for drawing shapes from the SVG style, this is all the styles
 * that relate to how vector paths are drawn with stroke, fill and other shape
 * properties. But NOT item styles such as opacity, blending mode etc.
 *
 * @arg map - The style map indicating changes in the PDF remndering stack
 * @arg style - The style to apply to the stream
 */
void DrawContext::set_paint_style(StyleMap const &map, SPStyle const *style, SPStyle const *context_style,
                                  PaintFrame const &frame)
{
    // An inherited server needs this object's placement. Don't create its resources
    // or warn about lost plates for a shape layer that get_paint_layers skips.
    // Text spans and marker contents can override the style of their parent.
    auto const use_paint = [&](SPIPaint const &paint, bool stroke) {
        if (!paint.isPaintserver() && !marker_pattern(paint, context_style)) {
            return map.contains(stroke ? SPAttr::STROKE : SPAttr::FILL);
        }
        return frame.box && !(style->object && is<SPShape>(style->object) && zero_coverage(*style, stroke));
    };
    auto placement = frame;
    if (auto const item = cast<SPItem>(style->object); item && item->isInMask()) placement.luminosity = true;
    if (use_paint(style->fill, false)) {
        if (auto color = _doc.get_paint(style->fill, context_style, get_softmask(style->fill_opacity.as_double()), placement)) {
            _ctx.set_nonstroke(*color);
        }
    }
    if (use_paint(style->stroke, true)) {
        if (auto color = _doc.get_paint(style->stroke, context_style, get_softmask(style->stroke_opacity.as_double()), placement)) {
            _ctx.set_stroke(*color);
        }
    }
    if (map.contains(SPAttr::STROKE_WIDTH)) {
        // TODO: if (style->stroke_extensions.hairline) {
        // ink_cairo_set_hairline(_cr);
        _ctx.cmd_w(style->stroke_width.computed);
    }
    if (map.contains(SPAttr::STROKE_MITERLIMIT)) {
        _ctx.cmd_M(style->stroke_miterlimit.value);
    }
    if (map.contains(SPAttr::STROKE_LINECAP)) {
        _ctx.cmd_J(get_linecap(style->stroke_linecap.computed));
    }
    if (map.contains(SPAttr::STROKE_LINEJOIN)) {
        _ctx.cmd_j(get_linejoin(style->stroke_linejoin.computed));
    }
    // PDF's d operator sets both lengths and phase, even when SVG only
    // changes the phase of an inherited dash pattern.
    if (map.contains(SPAttr::STROKE_DASHARRAY) || map.contains(SPAttr::STROKE_DASHOFFSET)) {
        set_dashes(style);
    }
}

void DrawContext::set_dashes(SPStyle const *style)
{
    auto values = pdf_dashes(*style);
    if (!values.empty()) {
        _ctx.cmd_d(values.data(), values.size(), style->stroke_dashoffset.computed);
    } else if (inherits_dashes(style)) {
        _ctx.cmd_d(solid_line.data(), solid_line.size(), 0);
    }
}

PaintFrame DrawContext::frame_of(SPItem const &item) const
{
    return {item.geometricBounds(), form_bounds(&item), _ctm};
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

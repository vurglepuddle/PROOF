// SPDX-License-Identifier: GPL-2.0-or-later
#include "paint.h"

#include <cmath>

#include "colors/color.h"
#include "colors/spaces/base.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-radial-gradient.h"
#include "object/sp-stop.h"
#include "style.h"

namespace Inkscape::Preflight {
namespace {

PaintInspection known(PaintModel model, bool white = false)
{
    return {model, model == PaintModel::RGB, model == PaintModel::Spot, false, white};
}

PaintInspection flat(Ink::InkColour const &paint)
{
    using Ink::SourceSpace;
    auto const &v = paint.process;
    switch (paint.source) {
        case SourceSpace::DeviceRGB:
        case SourceSpace::IccRGB:
            return known(PaintModel::RGB, v[0] == 1 && v[1] == 1 && v[2] == 1);
        case SourceSpace::DeviceCMYK:
        case SourceSpace::IccCMYK:
            return known(PaintModel::CMYK, v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 0);
        case SourceSpace::DeviceGray:
        case SourceSpace::IccGray:
            return known(PaintModel::Gray, v[0] == 1);
        case SourceSpace::Lab:
            return known(PaintModel::Lab, v[0] == 100 && v[1] == 0 && v[2] == 0);
        case SourceSpace::Separation:
        case SourceSpace::DeviceN:
            if (paint.spots.empty()) return known(PaintModel::CMYK);
            if (paint.named_process) return {PaintModel::Mixed, false, true, false, false};
            return known(PaintModel::Spot);
        case SourceSpace::All:
            // Registration names all plates, not a particular spot ink.
            return known(PaintModel::Mixed);
        case SourceSpace::None:
            return known(PaintModel::None);
    }
    return {};
}

} // namespace

PaintInspection PaintInspector::gradient(SPGradient const &g)
{
    auto const *linear = cast<SPLinearGradient>(&g);
    auto const *radial = cast<SPRadialGradient>(&g);
    if (!linear && !radial) return {};
    auto const *source = g.getVector();
    if (!source || !source->hasStops()) return {};
    for (auto const *owner : {&g, source}) {
        if (owner->getAttribute("proof:ink") || owner->getAttribute("proof:ink-tint") ||
            owner->getAttribute("proof:ink-alternate")) return {};
    }

    // With no length, both canvas and PDF paint only the final stop, even
    // for repeat or reflect. Geometry belongs to the referring gradient,
    // while the original stop (including its ink and alpha) can live elsewhere.
    auto const &children = source->children;
    auto first = children.begin();
    if ((linear && std::isfinite(linear->x1.computed) && std::isfinite(linear->y1.computed) &&
         linear->x1.computed == linear->x2.computed && linear->y1.computed == linear->y2.computed) ||
        (radial && radial->r.computed == 0)) {
        first = children.end();
        while (first != children.begin()) {
            --first;
            if (is<SPStop>(&*first)) break;
        }
    }

    // Resolve original stops separately. The full gradient resolver requires
    // a qualified common blending space, which an inventory need not assume.
    auto result = known(PaintModel::None);
    bool transparent = true;
    for (auto it = first; it != children.end(); ++it) {
        auto const *stop = cast<SPStop>(&*it);
        if (!stop) continue;
        auto paint = _resolver.gradient_stop(*stop);
        auto const *colour = std::get_if<Ink::InkColour>(&paint.value);
        if (!colour) {
            result.incomplete = true;
            continue;
        }
        transparent &= paint.alpha == 0;
        auto const sample = flat(*colour);
        if (sample.model == PaintModel::None) continue;
        if (result.model == PaintModel::None) result.model = sample.model;
        else if (result.model != sample.model) result.model = PaintModel::Mixed;
        result.has_rgb |= sample.has_rgb;
        result.has_spot |= sample.has_spot;
    }
    // A transparent endpoint can still contribute colour during interpolation.
    // Only a completely transparent, fully resolved ramp paints nothing.
    if (result.incomplete) result.model = PaintModel::Unknown;
    else if (transparent) return known(PaintModel::None);
    return result;
}

PaintInspection PaintInspector::inspect(SPObject const &carrier, SPStyle const &style, bool stroke, SPStyle const *context)
{
    SPIPaint const &paint = stroke ? static_cast<SPIPaint const &>(style.stroke) : style.fill;
    if (paint.isContext()) {
        if (!context || !context->object) return {};
        return inspect(*context->object, *context, paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE);
    }
    if (paint.isPaintserver()) {
        auto const *g = cast<SPGradient>(paint.href->getObject());
        if (!g) return {}; // Patterns need their own content traversal.
        auto const *source = g->getVector();
        if (!g->isSolid() && !(source && source->isSolid())) {
            auto [it, inserted] = _gradients.try_emplace(g);
            if (inserted) it->second = gradient(*g);
            return it->second;
        }
    }
    auto resolved = stroke ? _resolver.stroke(style, carrier) : _resolver.fill(style, carrier);
    if (std::holds_alternative<std::monostate>(resolved.value)) return known(PaintModel::None);
    if (auto const *colour = std::get_if<Ink::InkColour>(&resolved.value)) {
        // The caller checks the operation's opacity. A context paint supplies
        // only the colour, never its referring object's fill/stroke opacity.
        if (paint.isColor() && paint.getColor().getOpacity() == 0) return known(PaintModel::None);
        auto const opacity = stroke ? style.stroke_opacity.value : style.fill_opacity.value;
        if (opacity && resolved.alpha == 0) return known(PaintModel::None);
        return flat(*colour);
    }

    // A failed URL can still have a visible fallback. Keep positive evidence
    // for plain RGB without treating an unresolved profile's preview as RGB.
    PaintInspection result;
    if (paint.isColor()) {
        auto const type = paint.getColor().getSpace()->getType();
        result.has_rgb = type == Colors::Space::Type::RGB || type == Colors::Space::Type::CSSNAME;
    }
    return result;
}

} // namespace Inkscape::Preflight

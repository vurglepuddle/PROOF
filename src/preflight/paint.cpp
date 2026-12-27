// SPDX-License-Identifier: GPL-2.0-or-later
#include "paint.h"

#include <algorithm>
#include <cmath>
#include <2geom/pathvector.h>

#include "colors/color.h"
#include "colors/spaces/base.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-radial-gradient.h"
#include "object/sp-stop.h"
#include "style.h"

namespace Inkscape::Preflight {
namespace {

PaintInspection known(PaintModel model, bool white = false)
{
    return {model, model == PaintModel::RGB, model == PaintModel::Spot, false, white, {}, false};
}

// InkTable assigns spot IDs in exact name order. Keep only the first
// 256 in that order even if the stop sequence is reversed. Accumulate
// straight into the ramp so a repeated ink needs no per-stop allocation.
void add_spots(PaintInspection &result, Ink::InkColour const &paint)
{
    auto &ids = result.spot_inks;
    for (auto const &spot : paint.spots) {
        if (spot.ink < Ink::FirstSpot) continue;
        auto const pos = std::lower_bound(ids.begin(), ids.end(), spot.ink);
        if (pos != ids.end() && *pos == spot.ink) continue;
        if (ids.size() < 256) {
            ids.insert(pos, spot.ink);
        } else {
            result.spot_inks_truncated = true;
            if (pos == ids.end()) continue;
            std::move_backward(pos, ids.end() - 1, ids.end());
            *pos = spot.ink;
        }
    }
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
        case SourceSpace::IccCMYK: {
            auto result = known(PaintModel::CMYK, v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 0);
            result.max_process_cmyk_percent = 100 * (v[0] + v[1] + v[2] + v[3]);
            return result;
        }
        case SourceSpace::DeviceGray:
        case SourceSpace::IccGray:
            return known(PaintModel::Gray, v[0] == 1);
        case SourceSpace::Lab:
            return known(PaintModel::Lab, v[0] == 100 && v[1] == 0 && v[2] == 0);
        case SourceSpace::Separation:
        case SourceSpace::DeviceN:
            if (paint.spots.empty()) return known(PaintModel::CMYK);
            if (paint.named_process) return {PaintModel::Mixed, false, true, false, false, {}, false};
            return known(PaintModel::Spot);
        case SourceSpace::All:
            // Registration names all plates, not a particular spot ink.
            return known(PaintModel::Mixed);
        case SourceSpace::None:
            return known(PaintModel::None);
    }
    return {};
}

bool ink_metadata(SPObject const &object)
{
    return object.getAttribute("proof:ink") || object.getAttribute("proof:ink-tint") ||
           object.getAttribute("proof:ink-alternate");
}

// Read the actual corner owners once per definition. A stop that supplies a
// shared edge can have an unused colour. Smoothing creates additional colours
// that are not source recipes. Neither belongs in the maximum.
PaintInspection mesh_corners(SPMeshGradient const &owner, Ink::PaintResolver &resolver)
{
    SPMeshNodeArray grid;
    grid.read(&owner);
    if (!grid.patch_rows() || !grid.patch_columns() || grid.corners.empty()) return {};
    auto const box = grid.outline_path().boundsExact();
    if (!box || box->hasZeroArea(0) || !box->dimensions().isFinite()) return {};

    auto result = known(PaintModel::CMYK);
    bool transparent = true;
    for (auto const *corner : grid.corners) {
        if (!corner || !corner->stop || !corner->color) return {};
        transparent &= corner->color->getOpacity() == 0;
        auto const &stop = *corner->stop;
        // Named inks and Registration may have CMYK previews. Mesh ink
        // separation is unqualified, so never count those as process paint.
        if (ink_metadata(stop)) {
            result.incomplete = true;
            continue;
        }
        auto const paint = resolver.gradient_stop(stop);
        auto const *colour = std::get_if<Ink::InkColour>(&paint.value);
        if (!colour || (colour->source != Ink::SourceSpace::DeviceCMYK &&
                        colour->source != Ink::SourceSpace::IccCMYK)) {
            result.incomplete = true;
            continue;
        }
        auto const amount = flat(*colour).max_process_cmyk_percent;
        result.max_process_cmyk_percent = std::max(result.max_process_cmyk_percent, amount);
    }
    // A transparent corner can still influence an adjacent visible colour.
    if (transparent) return result.incomplete ? PaintInspection{} : known(PaintModel::None);
    if (result.incomplete) result.model = PaintModel::Unknown;
    return result;
}

} // namespace

PaintInspection PaintInspector::gradient(SPGradient const &g, SPGradient const &source)
{
    auto const *linear = cast<SPLinearGradient>(&g);
    auto const *radial = cast<SPRadialGradient>(&g);
    if ((!linear && !radial) || !source.hasStops()) return {};
    for (auto const *owner : {&g, &source}) {
        if (ink_metadata(*owner)) return {};
    }

    // With no length, both canvas and PDF paint only the final stop, even
    // for repeat or reflect. Geometry belongs to the referring gradient,
    // while the original stop (including its ink and alpha) can live elsewhere.
    bool const collapsed = (linear && std::isfinite(linear->x1.computed) && std::isfinite(linear->y1.computed) &&
                            linear->x1.computed == linear->x2.computed && linear->y1.computed == linear->y2.computed) ||
                           (radial && radial->r.computed == 0);
    // Many distinct geometries can share one long stop list. Each list
    // has at most two inventories, the full ramp and its final stop.
    auto &cache = collapsed ? _collapsed : _gradients;
    auto [entry, inserted] = cache.try_emplace(&source);
    if (!inserted) return entry->second;
    auto const &children = source.children;
    auto first = children.begin();
    if (collapsed) {
        first = children.end();
        while (first != children.begin()) {
            --first;
            if (is<SPStop>(&*first)) break;
        }
    }

    // Resolve original stops separately. The full gradient resolver requires
    // a qualified common blending space, which an inventory need not assume.
    auto &result = entry->second;
    result = known(PaintModel::None);
    bool transparent = true;
    double previous_offset = -1, previous_amount = 0, peak = 0;
    bool previous_visible = false, valid_offsets = true;
    for (auto it = first; it != children.end(); ++it) {
        auto const *stop = cast<SPStop>(&*it);
        if (!stop) continue;
        auto paint = _resolver.gradient_stop(*stop);
        auto const *colour = std::get_if<Ink::InkColour>(&paint.value);
        auto const sample = colour ? flat(*colour) : PaintInspection{};
        bool const visible = (colour ? paint.alpha : stop->getColor().getOpacity()) != 0;
        transparent &= !visible;

        // Follow SVG's running offset maximum. At a jump only the outer
        // stops supply adjacent intervals. Either visible end makes both
        // recipes relevant, without scaling any channel by its opacity.
        // Start before 0 to include the first pad colour even at a jump.
        valid_offsets &= collapsed || std::isfinite(stop->offset);
        if (valid_offsets) {
            auto const offset = std::clamp<double>(collapsed ? 0. : stop->offset, std::max(0., previous_offset), 1.);
            if (offset > previous_offset && (previous_visible || visible)) {
                peak = std::max({peak, previous_amount, sample.max_process_cmyk_percent});
            }
            previous_offset = offset;
            previous_amount = sample.max_process_cmyk_percent;
            previous_visible = visible;
        }
        if (!colour) {
            result.incomplete = true;
            continue;
        }
        if (sample.model == PaintModel::None) continue;
        if (result.model == PaintModel::None) result.model = sample.model;
        else if (result.model != sample.model) result.model = PaintModel::Mixed;
        result.has_rgb |= sample.has_rgb;
        result.has_spot |= sample.has_spot;
        result.max_process_cmyk_percent = std::max(result.max_process_cmyk_percent, sample.max_process_cmyk_percent);
        if (sample.has_spot) add_spots(result, *colour);
    }
    if (valid_offsets) {
        result.max_process_cmyk_percent = previous_visible ? std::max(peak, previous_amount) : peak;
    } else {
        result.incomplete = true; // Keep all known recipes when placement is uncertain.
    }
    // A transparent endpoint can still contribute colour during interpolation.
    // Only a completely transparent, fully resolved ramp paints nothing.
    if (result.incomplete) {
        result.model = PaintModel::Unknown;
        if (transparent) result.max_process_cmyk_percent = 0;
    } else if (transparent) {
        result = known(PaintModel::None);
    }
    return result;
}

PaintInspection PaintInspector::inspect(SPObject const &carrier, SPStyle const &style, bool stroke, SPStyle const *context)
{
    if (!(stroke ? style.stroke_opacity.value : style.fill_opacity.value)) return known(PaintModel::None);
    SPIPaint const &paint = stroke ? static_cast<SPIPaint const &>(style.stroke) : style.fill;
    if (paint.isContext()) {
        if (!context || !context->object) return {};
        // The context supplies colour, independently of its own operation's opacity.
        return source_paint(*context->object, *context, paint.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE);
    }
    return source_paint(carrier, style, stroke);
}

PaintInspection PaintInspector::source_paint(SPObject const &carrier, SPStyle const &style, bool stroke)
{
    SPIPaint const &paint = stroke ? static_cast<SPIPaint const &>(style.stroke) : style.fill;
    if (paint.isContext()) return {};
    auto const opacity = stroke ? style.stroke_opacity.value : style.fill_opacity.value;
    SPStop const *context_stop = nullptr;
    if (paint.isPaintserver()) {
        auto const g = cast<SPGradient>(paint.href->getObject());
        if (!g) return {}; // Patterns need their own content traversal.
        if (auto const *mesh = cast<SPMeshGradient>(g)) {
            if (!_check_mesh_cmyk || ink_metadata(*mesh)) return {};
            auto const *owner = cast<SPMeshGradient>(mesh->getArray());
            if (!owner || owner->document != mesh->document || ink_metadata(*owner)) return {};
            auto const tr = mesh->getGradientTransform();
            if (!std::isfinite(tr.det()) || tr.det() == 0 || !tr.translation().isFinite()) return {};
            auto [it, inserted] = _gradients.try_emplace(owner);
            if (inserted) it->second = mesh_corners(*owner, _resolver);
            return it->second;
        }
        auto const source = g->getVector();
        if (!g->isSolid() && !(source && source->isSolid())) {
            if (!source) return {};
            return gradient(*g, *source);
        }
        // A zero-opacity context operation masks the swatch's own alpha
        // in the resolved product. Its stop may still supply visible colour.
        if (!opacity && source) context_stop = source->getFirstStop();
    }
    auto resolved = stroke ? _resolver.stroke(style, carrier) : _resolver.fill(style, carrier);
    if (std::holds_alternative<std::monostate>(resolved.value)) return known(PaintModel::None);
    if (auto const *colour = std::get_if<Ink::InkColour>(&resolved.value)) {
        // The caller checks the operation's opacity. A context paint supplies
        // only the colour, never its referring object's fill/stroke opacity.
        if (paint.isColor() && paint.getColor().getOpacity() == 0) return known(PaintModel::None);
        if (opacity && resolved.alpha == 0) return known(PaintModel::None);
        auto result = flat(*colour);
        if (context_stop && context_stop->getColor().getOpacity() == 0) result.max_process_cmyk_percent = 0;
        if (result.has_spot) add_spots(result, *colour);
        return result;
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

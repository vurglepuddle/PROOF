// SPDX-License-Identifier: GPL-2.0-or-later
#include "gradient-rendering.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <string>

#include "colors/color.h"
#include "colors/document-colors.h"
#include "colors/manager.h"
#include "colors/spaces/base.h"
#include "colors/spaces/cms.h"
#include "gradient-perceptual.h"
#include "mask-paint.h"
#include "sp-gradient.h"
#include "sp-stop.h"
#include "spot-ink.h"
#include <glib.h>

namespace Inkscape::GradientRendering {
namespace {

using Type = Colors::Space::Type;

/// Samples between two stops whose inks differ by a whole channel; fewer for a smaller step. Cairo
/// joins them in RGB; with these, the ramps of Illustrator's controls agree with its own within 1
/// to 4 levels over most of their length (PROOF-document-colors.md).
constexpr double MOST_SAMPLES = 64;

/// A long vector gets fewer rendering samples per stop.
constexpr double SAMPLE_BUDGET = 8192;

/// Cuts along each side of a mesh patch whose corners differ by a whole channel; fewer for less.
constexpr double MOST_CUTS = 8;

/// Samples between two stops `step` apart, in their most different channel. An opacity follows the
/// midpoint's curve too, whatever the colours do.
unsigned samples(double step, double midpoint, double most)
{
    double const least = midpoint == .5 ? 1 : std::min(24.0, most);
    return static_cast<unsigned>(std::clamp(std::ceil(step * most), least, most));
}

using Ink = std::array<double, 4>;

/// The document's CMYK: its profile's, or the working CMYK profile's when it has none.
std::shared_ptr<Colors::Space::AnySpace> document_cmyk(SPDocument *document)
{
    if (Colors::DocumentColors::mode(document) != Type::CMYK) {
        return {};
    }
    std::shared_ptr<Colors::Space::AnySpace> target = Colors::DocumentColors::assignedSpace(document);
    return target ? target : Colors::Manager::get().find(Type::CMYK);
}

/// A colour's inks in the document's CMYK: a CMYK colour's own numbers, as the document reads
/// them (interpret); other paint converted, as Illustrator converts it into a CMYK document.
std::optional<Ink> inks(SPDocument *document, std::shared_ptr<Colors::Space::AnySpace> const &target,
                        Colors::Color const &paint)
{
    auto const color = Colors::DocumentColors::interpret(document, paint);
    auto const cmyk = color.getSpace()->getComponentType() == Type::CMYK ? std::optional(color)
                                                                          : color.converted(target);
    if (!cmyk || cmyk->getValues().size() < 4) {
        return {};
    }
    auto const &v = cmyk->getValues();
    return Ink{v[0], v[1], v[2], v[3]};
}

Colors::Color ink_color(std::shared_ptr<Colors::Space::AnySpace> const &target, Ink const &ink, double opacity)
{
    auto color = Colors::Color(target, {ink[0], ink[1], ink[2], ink[3]});
    color.setOpacity(opacity);
    return color;
}

using StopInk = std::optional<SpotInk::Ink>;

/// The ink on each stop of the vector, read from its stop element. The vector holds the stop
/// elements of the gradient that has them, in order, with a copy of the first at 0 and of the last
/// at 1 when they don't reach the ends (SPGradient::rebuildVector).
std::vector<StopInk> stop_inks(SPGradient const *gradient, SPGradientVector const &vector)
{
    std::vector<StopInk> result(vector.stops.size());
    auto const *source = gradient->getVector();
    std::vector<SPStop const *> stops;
    for (auto const &child : source->children) {
        if (auto const stop = cast<SPStop>(&child)) {
            stops.push_back(stop);
        }
    }
    if (stops.empty()) {
        return result;
    }
    std::size_t const lead = std::clamp<double>(stops.front()->offset, 0, 1) > 0 ? 1 : 0;
    if (vector.stops.size() < stops.size() + lead || vector.stops.size() > stops.size() + lead + 1) {
        return result; // Not the vector of these stops.
    }
    for (std::size_t i = 0; i < vector.stops.size(); ++i) {
        auto const k = std::min<std::size_t>(i < lead ? 0 : i - lead, stops.size() - 1);
        result[i] = SpotInk::read(stops[k]->getRepr());
    }
    return result;
}

/// Whether an ink stands beside process colour (or beside another ink) in the vector: what
/// Illustrator draws overprinting.
bool ink_beside_process(std::vector<StopInk> const &paints)
{
    std::optional<std::string> name;
    bool process = false, other_ink = false;
    for (auto const &ink : paints) {
        if (!ink) {
            process = true;
        } else if (!name) {
            name = ink->name;
        } else if (*name != ink->name) {
            other_ink = true;
        }
    }
    return name && (process || other_ink);
}

/// Colour as amounts of colorant: the inks themselves in a CMYK document, 1 - each channel in an
/// RGB one (what a channel takes away from white paper).
std::optional<Amounts> amounts(SPDocument *document, Colors::Color const &color)
{
    if (Colors::DocumentColors::mode(document) == Type::CMYK) {
        auto const target = document_cmyk(document);
        return target ? inks(document, target, color) : std::nullopt;
    }
    auto const rgb = color.converted(Type::RGB);
    if (!rgb || rgb->getValues().size() < 3) {
        return {};
    }
    auto const &v = rgb->getValues();
    return Amounts{1 - v[0], 1 - v[1], 1 - v[2], 0};
}

/// What the vector's stops print, or nothing when one of them can't be told.
std::optional<InkRamp> read_ramp(SPDocument *document, SPGradientVector const &vector,
                                 std::vector<StopInk> const &paints, std::vector<double> const &midpoints)
{
    // Bound the per-stop tint vectors by the number of components the PDF
    // reader can handle. A new name on every stop must not cost quadratic space.
    constexpr std::size_t max_components = 32;
    InkRamp ramp;
    ramp.cmyk = Colors::DocumentColors::mode(document) == Type::CMYK;
    for (std::size_t i = 0; i < vector.stops.size(); ++i) {
        auto const &shown = vector.stops[i].color;
        InkRamp::Stop stop{vector.stops[i].offset, shown ? shown->getOpacity() : 1, {}, {}, midpoints[i]};
        if (auto const &ink = paints[i]) {
            auto known = std::find_if(ramp.inks.begin(), ramp.inks.end(), [&](auto const &k) { return k.name == ink->name; });
            if (known != ramp.inks.end() && !known->alternate.isClose(ink->alternate, 1e-3)) {
                return {}; // Never use the first definition for a conflicting stop.
            }
            if (known == ramp.inks.end()) {
                if (ramp.inks.size() == max_components) return {};
                auto const full = amounts(document, ink->alternate);
                if (!full) {
                    return {};
                }
                ramp.full.push_back(*full);
                ramp.inks.push_back({ink->name, ink->alternate, 1.0});
                known = std::prev(ramp.inks.end());
            }
            stop.tints.resize(ramp.inks.size());
            stop.tints[known - ramp.inks.begin()] = ink->tint;
        } else {
            auto const taken = shown ? amounts(document, *shown) : std::nullopt;
            if (!taken) {
                return {};
            }
            stop.process = *taken;
        }
        ramp.stops.push_back(std::move(stop));
    }
    auto const used = ramp.process_used();
    if (ramp.inks.size() + std::count(used.begin(), used.end(), true) > max_components) return {};
    for (auto &stop : ramp.stops) {
        stop.tints.resize(ramp.inks.size());
    }
    return ramp;
}

} // namespace

std::array<bool, 4> InkRamp::process_used() const
{
    std::array<bool, 4> used{};
    for (auto const &stop : stops) {
        for (unsigned j = 0; j < 4; ++j) {
            used[j] = used[j] || stop.process[j] > 1e-6;
        }
    }
    return used;
}

bool InkRamp::one_ink() const
{
    auto const used = process_used();
    return inks.size() == 1 && std::none_of(used.begin(), used.end(), [](bool u) { return u; });
}

/**
 * PROOF: an ink beside process colour, as Illustrator draws it. A CMYK document's page paints such
 * a gradient in DeviceN, its tint transform giving each CMYK channel 1 - (1 - tint x the ink's
 * CMYK)(1 - process), the tints and process channels blended linearly: the ink overprinting the
 * process ramp. An RGB document's page paints the ink's Separation shading and the RGB shading
 * over it with overprint on (`/MultiChannelPaint`), which Illustrator shows as the ink's tint
 * ramp multiplied over the process ramp, each against white: the same rule in what each channel
 * takes away from white. The Separation's tints are the ink's own: its inks scaled for a CMYK
 * definition, blended towards white in Lab or RGB (SpotInk::display_color). A blend of the
 * stops' colours is up to 26 levels from Illustrator's renders, darker mid-ramp
 * (PROOF-document-colors.md, "An ink beside process colour").
 */
static Colors::Color overprinted(SPDocument *document, std::shared_ptr<Colors::Space::AnySpace> const &target,
                                 InkRamp const &ramp, InkRamp::Stop const &stop)
{
    // What an ink takes away at a tint: in a CMYK document the tint times its inks at full
    // strength, as the DeviceN tint transform has it; in an RGB document the Separation's own
    // tint (SpotInk::display_color).
    auto const at_tint = [&](std::size_t ink, double tint) -> Amounts {
        if (ramp.cmyk) {
            auto const &f = ramp.full[ink];
            return {f[0] * tint, f[1] * tint, f[2] * tint, f[3] * tint};
        }
        return amounts(document, SpotInk::display_color(ramp.inks[ink].alternate, tint)).value_or(Amounts{});
    };
    Amounts paper;
    for (unsigned j = 0; j < 4; ++j) {
        paper[j] = 1 - stop.process[j];
    }
    for (std::size_t i = 0; i < stop.tints.size(); ++i) {
        if (stop.tints[i] == 0) continue;
        auto const taken = at_tint(i, stop.tints[i]);
        for (unsigned j = 0; j < 4; ++j) {
            paper[j] *= 1 - taken[j];
        }
    }
    std::vector<double> values(ramp.cmyk ? 4 : 3);
    for (unsigned j = 0; j < values.size(); ++j) {
        values[j] = ramp.cmyk ? 1 - paper[j] : paper[j];
    }
    auto color = Colors::Color(target, std::move(values));
    color.setOpacity(stop.opacity);
    return color;
}

/// The space `overprinted` colours are in.
static std::shared_ptr<Colors::Space::AnySpace> overprint_space(SPDocument *document, InkRamp const &ramp)
{
    return ramp.cmyk ? document_cmyk(document) : Colors::Manager::get().find(Type::RGB);
}

static SPGradientVector ink_blend(SPDocument *document, SPGradientVector const &vector, InkRamp const &ramp)
{
    auto const target = overprint_space(document, ramp);
    if (!target) {
        return vector;
    }
    auto const shown = [&](InkRamp::Stop const &stop) { return overprinted(document, target, ramp, stop); };

    double const most = std::clamp(SAMPLE_BUDGET / vector.stops.size(), 1.0, MOST_SAMPLES);
    auto result = vector;
    result.stops.clear();
    for (std::size_t i = 0; i < ramp.stops.size(); ++i) {
        auto const &a = ramp.stops[i];
        result.stops.push_back({shown(a), a.offset});
        if (i + 1 == ramp.stops.size()) {
            break;
        }
        auto const &b = ramp.stops[i + 1];
        if (b.offset <= a.offset) {
            continue; // A hard edge.
        }
        bool const same = a.process == b.process && a.tints == b.tints &&
                          (a.opacity == b.opacity || a.midpoint == .5);
        auto const divisions = same ? 1u : static_cast<unsigned>(most);
        for (unsigned d = 1; d < divisions; ++d) {
            auto const mix = a.towards(b, double(d) / divisions);
            result.stops.push_back({shown(mix), mix.offset});
        }
    }
    return result;
}

InkRamp::Stop InkRamp::Stop::towards(Stop const &to, double u) const
{
    double const t = PerceptualGradient::blend_at(midpoint, u);
    auto const between = [t](double a, double b) { return a + (b - a) * t; };
    Stop mix{offset + (to.offset - offset) * u, between(opacity, to.opacity), tints, {}};
    for (std::size_t i = 0; i < tints.size(); ++i) {
        mix.tints[i] = between(tints[i], to.tints[i]);
    }
    for (unsigned j = 0; j < 4; ++j) {
        mix.process[j] = between(process[j], to.process[j]);
    }
    return mix;
}

/// PROOF: tints of one ink, or that ink and bare paper: every colour between two stops is the one a
/// swatch of that tint shows, which is what its plate prints there. (For a CMYK ink that is a blend
/// of the stops in CMYK; for a Lab or RGB one it isn't.)
static SPGradientVector tint_ramp(SPDocument *document, SPGradientVector const &vector, InkRamp const &ramp)
{
    double const most = std::clamp(SAMPLE_BUDGET / vector.stops.size(), 1.0, MOST_SAMPLES);
    auto result = vector;
    result.stops.clear();
    auto const add = [&](InkRamp::Stop const &stop) {
        auto color = SpotInk::display_color(ramp.inks.front().alternate, stop.tints.front());
        color.setOpacity(stop.opacity);
        result.stops.push_back({std::move(color), stop.offset});
    };
    for (std::size_t i = 0; i < ramp.stops.size(); ++i) {
        auto const &a = ramp.stops[i];
        add(a);
        if (i + 1 == ramp.stops.size() || ramp.stops[i + 1].offset <= a.offset) continue;
        auto const &b = ramp.stops[i + 1];
        auto const divisions = samples(std::abs(b.tints.front() - a.tints.front()), a.midpoint, most);
        for (unsigned d = 1; d < divisions; ++d) add(a.towards(b, double(d) / divisions));
    }
    return cmyk_blend(document, result);
}

/// The stops of a gradient with an ink in it, drawn as they print, or nothing.
static std::optional<SPGradientVector> with_inks(SPGradient const *gradient, SPGradientVector const &vector)
{
    auto const paints = stop_inks(gradient, vector);
    if (std::none_of(paints.begin(), paints.end(), [](auto const &ink) { return ink.has_value(); })) {
        return {};
    }
    auto const ramp = read_ramp(gradient->document, vector, paints, PerceptualGradient::midpoints(gradient));
    if (!ramp) {
        return {};
    }
    if (ramp->one_ink()) {
        auto const space = ramp->inks.front().alternate.getSpace();
        if (ramp->cmyk && space->getComponentType() == Type::CMYK && !ink_beside_process(paints)) {
            return {}; // A blend of the stops, midpoints and all, is the same.
        }
        return tint_ramp(gradient->document, vector, *ramp);
    }
    return ink_blend(gradient->document, vector, *ramp);
}

std::optional<InkRamp> ink_ramp(SPGradient const *gradient)
{
    if (PerceptualGradient::enabled(gradient)) {
        return {};
    }
    auto const &vector = *gradient->getGradientVector();
    auto const paints = stop_inks(gradient, vector);
    if (std::none_of(paints.begin(), paints.end(), [](auto const &ink) { return ink.has_value(); })) {
        return {};
    }
    return read_ramp(gradient->document, vector, paints, PerceptualGradient::midpoints(gradient));
}

static Colors::Color mixed_components(Colors::Color const &a, Colors::Color const &b, double t)
{
    auto values = a.getValues();
    auto const &other = b.getValues();
    auto const channels = std::min({std::size_t(a.getSpace()->getComponentCount()), values.size(), other.size()});
    for (std::size_t k = 0; k < channels; ++k) values[k] += (other[k] - values[k]) * t;
    values.resize(channels);
    auto color = Colors::Color(a.getSpace(), std::move(values));
    color.setOpacity(a.getOpacity() + (b.getOpacity() - a.getOpacity()) * t);
    return color;
}

/// What stands between two colours of a gradient, `t` of the second: in the document's CMYK, or in
/// the space two colours of an RGB document share, else in RGB.
static Colors::Color mixed(SPDocument *document, Colors::Color const &a, Colors::Color const &b, double t)
{
    std::shared_ptr<Colors::Space::AnySpace> space = document_cmyk(document);
    if (space) {
        auto const from = inks(document, space, a), to = inks(document, space, b);
        if (from && to) {
            Ink mix;
            for (unsigned k = 0; k < 4; ++k) mix[k] = (*from)[k] + ((*to)[k] - (*from)[k]) * t;
            return ink_color(space, mix, a.getOpacity() + (b.getOpacity() - a.getOpacity()) * t);
        }
    }
    if (a.getSpace() != b.getSpace()) {
        auto const from = a.converted(Type::RGB), to = b.converted(Type::RGB);
        if (from && to) return mixed(document, *from, *to, t);
    }
    return mixed_components(a, b, t);
}

char const *ReferenceField::reason(Status status)
{
    switch (status) {
        case Status::Ok: return "";
        case Status::UnsupportedGradient: return "Unsupported gradient type or interpolation method.";
        case Status::MissingStops: return "Gradient has no resolved stops.";
        case Status::StopLimit: return "Gradient exceeds the reference stop limit.";
        case Status::InvalidStop: return "Invalid gradient stop or opacity.";
        case Status::InvalidMidpoint: return "Invalid gradient midpoint.";
        case Status::NamedInk: return "Classic named inks require an ink ramp.";
        case Status::PerceptualInk: return "Perceptual gradients cannot preserve named inks. Switch to Classic.";
        case Status::NonFinite: return "Non-finite gradient value.";
        case Status::OutsideDomain: return "Gradient parameter must be between 0 and 1 after spread.";
        case Status::ConversionFailed: return "Gradient colour conversion failed.";
    }
    return "Unknown gradient error.";
}

static ReferenceField::Status check_color(Colors::Color const &color)
{
    using Status = ReferenceField::Status;
    auto const &space = color.getSpace();
    auto const &values = color.getValues();
    auto const channels = space ? space->getComponentCount() : 0;
    if (!channels || (values.size() != channels && values.size() != channels + 1)) return Status::InvalidStop;
    if (!std::ranges::all_of(values, [](double c) { return std::isfinite(c); })) return Status::NonFinite;
    if (color.getOpacity() < 0 || color.getOpacity() > 1) return Status::InvalidStop;
    return Status::Ok;
}

ReferenceField ReferenceField::build(SPGradient const &gradient)
try {
    auto const kind = gradient.getPaintType();
    if (!gradient.document || (kind != PaintServerType::LINEAR_GRADIENT && kind != PaintServerType::RADIAL_GRADIENT)) {
        return ReferenceField(Status::UnsupportedGradient);
    }
    auto const source = gradient.getVector();
    if (!source || !source->hasStops()) return ReferenceField(Status::MissingStops);
    auto const perceptual = PerceptualGradient::enabled(source);
    auto const method = source->getAttribute("proof:gradient-method");
    if (method && !perceptual && std::strcmp(method, "classic")) return ReferenceField(Status::UnsupportedGradient);
    // Don't evaluate named inks as their display alternates, even if the
    // metadata is incomplete. InkRamp remains the Classic ink route.
    auto const named = [](SPObject const &object) {
        return object.getAttribute("proof:ink") || object.getAttribute("proof:ink-alternate") ||
               object.getAttribute("proof:ink-tint");
    };
    auto const ink_status = perceptual ? Status::PerceptualInk : Status::NamedInk;
    if (named(gradient) || named(*source)) return ReferenceField(ink_status);
    std::size_t count = 0;
    for (auto const &child : source->children) {
        auto const stop = cast<SPStop>(&child);
        if (!stop) continue;
        if (++count > MAX_STOPS) return ReferenceField(Status::StopLimit);
        if (named(*stop)) return ReferenceField(ink_status);
        if (!std::isfinite(stop->offset)) return ReferenceField(Status::NonFinite);
        if (!PerceptualGradient::checked_midpoint(*stop)) return ReferenceField(Status::InvalidMidpoint);
    }

    // Take the same SVG-normalised vector and implicit caps as the renderer.
    // In particular do not sort authored offsets or coalesce near neighbours.
    auto const &stops = source->getGradientVector()->stops;
    if (stops.size() > MAX_STOPS) return ReferenceField(Status::StopLimit);
    if (!count || stops.size() < count || stops.size() > count + 2 ||
        stops.front().offset != 0 || stops.back().offset != 1) return ReferenceField(Status::InvalidStop);
    auto const midpoints = PerceptualGradient::midpoints(source);
    auto const target = perceptual ? nullptr : document_cmyk(gradient.document);
    if (!perceptual && !target && Colors::DocumentColors::mode(gradient.document) == Type::CMYK) {
        return ReferenceField(Status::ConversionFailed);
    }
    ReferenceField field(Status::Ok);
    field._perceptual = perceptual;
    field._colors.reserve(stops.size());
    field._breaks.reserve(stops.size());
    for (std::size_t i = 0; i < stops.size(); ++i) {
        auto const &[color, offset] = stops[i];
        if (!std::isfinite(offset)) return ReferenceField(Status::NonFinite);
        if (!color || (i && offset < stops[i - 1].offset)) return ReferenceField(Status::InvalidStop);
        if (auto status = check_color(*color); status != Status::Ok) return ReferenceField(status);
        if (target) {
            auto const converted = inks(gradient.document, target, *color);
            if (!converted) return ReferenceField(Status::ConversionFailed);
            field._colors.push_back(ink_color(target, *converted, color->getOpacity()));
            if (auto status = check_color(field._colors.back()); status != Status::Ok) return ReferenceField(status);
        } else {
            field._colors.push_back(*color);
        }
        if (i && offset == stops[i - 1].offset) {
            field._breaks.back().last = i;
            field._breaks.back().midpoint = midpoints[i];
        } else {
            field._breaks.push_back({offset, i, i, midpoints[i]});
        }
    }
    return field;
} catch (Colors::ColorError const &) {
    return ReferenceField(Status::ConversionFailed);
}

ReferenceField::Sample ReferenceField::eval(double v, Side side) const
try {
    if (_status != Status::Ok) return {_status, {}};
    if (!std::isfinite(v)) return {Status::NonFinite, {}};
    if (v < 0 || v > 1) return {Status::OutsideDomain, {}};
    auto const next = std::ranges::lower_bound(_breaks, v, {}, &Break::offset);
    if (next == _breaks.end()) return {Status::MissingStops, {}};
    std::optional<Colors::Color> color;
    if (next->offset == v) {
        auto const &endpoint = _colors[side == Side::Left ? next->first : next->last];
        if (_perceptual) color = PerceptualGradient::rendering_endpoint(endpoint);
        else color = endpoint;
    } else {
        auto const &left = *(next - 1);
        auto const &a = _colors[left.last];
        auto const &b = _colors[next->first];
        double const u = (v - left.offset) / (next->offset - left.offset);
        // Both production methods mirror the power curve for midpoints below .5.
        double const t = PerceptualGradient::blend_at(left.midpoint, u);
        if (_perceptual) {
            color = PerceptualGradient::interpolate(a, b, t);
            if (color) color->setOpacity(a.getOpacity() + (b.getOpacity() - a.getOpacity()) * t);
        } else if (a.getSpace() == b.getSpace()) {
            color = mixed_components(a, b, t);
        } else {
            auto const from = a.converted(Type::RGB), to = b.converted(Type::RGB);
            if (from && to) color = mixed_components(*from, *to, t);
        }
    }
    if (!color) return {Status::ConversionFailed, {}};
    if (auto status = check_color(*color); status != Status::Ok) return {status, {}};
    return {Status::Ok, std::move(color)};
} catch (Colors::ColorError const &) {
    return {Status::ConversionFailed, {}};
}

/// The stops of an RGB document's Classic gradient with samples where a midpoint bends the blend.
static SPGradientVector bent(SPDocument *document, SPGradientVector const &vector, std::vector<double> const &midpoints)
{
    if (std::all_of(midpoints.begin(), midpoints.end(), [](double m) { return m == .5; })) {
        return vector;
    }
    double const most = std::clamp(SAMPLE_BUDGET / vector.stops.size(), 1.0, MOST_SAMPLES);
    auto result = vector;
    result.stops.clear();
    for (std::size_t i = 0; i < vector.stops.size(); ++i) {
        auto const &a = vector.stops[i];
        result.stops.push_back(a);
        if (i + 1 == vector.stops.size()) break;
        auto const &b = vector.stops[i + 1];
        if (midpoints[i] == .5 || b.offset <= a.offset || !a.color || !b.color) continue;
        for (unsigned d = 1; d < most; ++d) {
            double const u = d / most;
            result.stops.push_back({mixed(document, *a.color, *b.color, PerceptualGradient::blend_at(midpoints[i], u)),
                                    a.offset + (b.offset - a.offset) * u});
        }
    }
    return result;
}

NewStop between(SPStop const *from, SPStop const *to, double offset)
{
    auto const *gradient = cast<SPGradient>(from->parent);
    bool const perceptual = gradient && PerceptualGradient::enabled(gradient);
    double const midpoint = PerceptualGradient::midpoint(*from);
    double const span = to->offset - from->offset;
    double const u = span > 0 ? std::clamp((offset - from->offset) / span, 0.0, 1.0) : .5;
    double const t = PerceptualGradient::blend_at(midpoint, u);

    // Where the parts before and after the new stop are half way.
    auto const place = [&](double amount, double start, double length) {
        double const at = length > 0 ? (PerceptualGradient::place_of(midpoint, amount) - start) / length : .5;
        return std::clamp(at, PerceptualGradient::MIDPOINT_MIN, PerceptualGradient::MIDPOINT_MAX);
    };
    auto const a = from->getColor(), b = to->getColor();
    NewStop result{{}, a, .5, .5};
    if (midpoint != .5) {
        result.before = place(t / 2, 0, u);
        result.after = place((1 + t) / 2, u, 1 - u);
    }

    double const opacity = a.getOpacity() + (b.getOpacity() - a.getOpacity()) * t;
    auto const ink_a = SpotInk::read(from->getRepr()), ink_b = SpotInk::read(to->getRepr());
    if (ink_a && ink_b && ink_a->name == ink_b->name && ink_a->alternate.isClose(ink_b->alternate, 1e-3)) {
        result.ink = SpotInk::Ink{ink_a->name, ink_a->alternate, ink_a->tint + (ink_b->tint - ink_a->tint) * t};
        result.color = SpotInk::display_color(result.ink->alternate, result.ink->tint);
        result.color.setOpacity(opacity);
        return result;
    }
    if ((ink_a || ink_b) && !perceptual) {
        SPGradientVector pair;
        pair.stops = {{a, 0}, {b, 1}};
        auto const ramp = read_ramp(from->document, pair, {ink_a, ink_b}, {midpoint, .5});
        if (ramp && ramp->one_ink()) {
            // The other end is paper. Insert the colour of this tint, without binding it.
            auto const mix = ramp->stops[0].towards(ramp->stops[1], u);
            result.color = SpotInk::display_color(ramp->inks[0].alternate, mix.tints[0]);
            result.color.setOpacity(opacity);
            return result;
        }
        auto const target = ramp ? overprint_space(from->document, *ramp) : nullptr;
        if (target) {
            result.color = overprinted(from->document, target, *ramp, ramp->stops[0].towards(ramp->stops[1], u));
            return result;
        }
    }
    if (perceptual) {
        result.color = PerceptualGradient::interpolate(a, b, t).value_or(a.averaged(b, t));
    } else {
        result.color = mixed(from->document, a, b, t);
    }
    result.color.setOpacity(opacity);
    return result;
}

namespace {

using Cubic = std::array<Geom::Point, 4>;
using Grid = std::array<Cubic, 4>; ///< A tensor patch's control points, [row][column].

/// The part of a cubic from `a` to `b`, by de Casteljau.
Cubic part(Cubic const &c, double a, double b)
{
    auto split = [](Cubic const &q, double t, bool first) {
        auto const l = [t](Geom::Point const &p, Geom::Point const &r) { return p + (r - p) * t; };
        auto const p01 = l(q[0], q[1]), p12 = l(q[1], q[2]), p23 = l(q[2], q[3]);
        auto const p012 = l(p01, p12), p123 = l(p12, p23), m = l(p012, p123);
        return first ? Cubic{q[0], p01, p012, m} : Cubic{m, p123, p23, q[3]};
    };
    auto const head = b < 1 ? split(c, b, true) : c;
    return a > 0 ? split(head, a / b, false) : head;
}

/// The tensor grid of a patch as Cairo takes it: corner Ck starts side k, which runs to C(k+1);
/// the inner point k is the one next to Ck; one not set is the Coons patch's (ISO 32000, as
/// Cairo computes it). Rows run from side 0 (C0 to C1) to side 2, columns from side 3 to side 1.
Grid tensor_grid(SPGradientPatch const &patch)
{
    std::array<Cubic, 4> sides;
    for (unsigned k = 0; k < 4; ++k) {
        auto const start = k == 0 ? patch.points[0][0] : sides[k - 1][3];
        auto const end = patch.points[k][3];
        if (patch.pathtype[k] && std::strchr("lLzZ", patch.pathtype[k])) {
            sides[k] = {start, start + (end - start) / 3, start + (end - start) * 2 / 3, end};
        } else {
            sides[k] = {start, patch.points[k][1], patch.points[k][2], end};
        }
    }
    Grid g;
    for (unsigned i = 0; i < 4; ++i) {
        g[0][i] = sides[0][i];
        g[i][3] = sides[1][i];
        g[3][3 - i] = sides[2][i];
        g[3 - i][0] = sides[3][i];
    }
    auto const coons = [&g](unsigned r, unsigned c) {
        // The corner this inner point is next to, and the far ones, by the symmetry of the formula.
        unsigned const r0 = r == 1 ? 0 : 3, r3 = 3 - r0, c0 = c == 1 ? 0 : 3, c3 = 3 - c0;
        unsigned const r1 = r0 == 0 ? 1 : 2, c1 = c0 == 0 ? 1 : 2;
        return (g[r0][c0] * -4 + (g[r0][c1] + g[r1][c0]) * 6 - (g[r0][c3] + g[r3][c0]) * 2 +
                (g[r3][c1] + g[r1][c3]) * 3 - g[r3][c3]) / 9;
    };
    std::array<std::pair<unsigned, unsigned>, 4> const inner = {{{1, 1}, {1, 2}, {2, 2}, {2, 1}}};
    std::array<Geom::Point, 4> points;
    for (unsigned k = 0; k < 4; ++k) {
        auto const [r, c] = inner[k];
        points[k] = patch.tensorIsSet[k] ? patch.tensorpoints[k] : coons(r, c);
    }
    for (unsigned k = 0; k < 4; ++k) {
        g[inner[k].first][inner[k].second] = points[k];
    }
    return g;
}

/// The patch of the grid between rows s0..s1 and columns t0..t1 of its parameters.
SPGradientPatch sub_patch(Grid const &g, double s0, double s1, double t0, double t1)
{
    Grid rows, h;
    for (unsigned r = 0; r < 4; ++r) {
        rows[r] = part(g[r], t0, t1);
    }
    for (unsigned c = 0; c < 4; ++c) {
        auto const column = part({rows[0][c], rows[1][c], rows[2][c], rows[3][c]}, s0, s1);
        for (unsigned r = 0; r < 4; ++r) {
            h[r][c] = column[r];
        }
    }
    SPGradientPatch patch{};
    for (unsigned i = 0; i < 4; ++i) {
        patch.points[0][i] = h[0][i];
        patch.points[1][i] = h[i][3];
        patch.points[2][i] = h[3][3 - i];
        patch.points[3][i] = h[3 - i][0];
    }
    std::array<std::pair<unsigned, unsigned>, 4> const inner = {{{1, 1}, {1, 2}, {2, 2}, {2, 1}}};
    for (unsigned k = 0; k < 4; ++k) {
        patch.pathtype[k] = 'C';
        patch.tensorIsSet[k] = true;
        patch.tensorpoints[k] = h[inner[k].first][inner[k].second];
    }
    return patch;
}

} // namespace

SPGradientVector canvas_vector(SPGradient const *gradient)
{
    if (PerceptualGradient::enabled(gradient)) {
        return PerceptualGradient::rendering_vector(gradient);
    }
    auto const &vector = *gradient->getGradientVector();
    if (auto inked = with_inks(gradient, vector)) {
        return std::move(*inked);
    }
    auto const midpoints = PerceptualGradient::midpoints(gradient);
    if (Colors::DocumentColors::mode(gradient->document) != Type::CMYK) {
        return bent(gradient->document, vector, midpoints);
    }
    return cmyk_blend(gradient->document, vector, midpoints);
}

SPGradientVector pdf_vector(SPGradient const *gradient, std::vector<double> *midpoints)
{
    auto result = *gradient->getGradientVector();
    bool sampled = true;
    if (PerceptualGradient::enabled(gradient)) {
        result = PerceptualGradient::rendering_vector(gradient);
    } else if (auto inked = with_inks(gradient, result)) {
        result = std::move(*inked);
    } else {
        sampled = false;
    }
    if (midpoints) {
        *midpoints = sampled ? std::vector<double>(result.stops.size(), .5) : PerceptualGradient::midpoints(gradient);
    }
    return result;
}

SPGradientVector cmyk_blend(SPDocument *document, SPGradientVector const &vector, std::vector<double> const &midpoints)
{
    auto const target = vector.stops.size() < 2 ? nullptr : document_cmyk(document);
    if (!target) {
        return vector;
    }
    std::vector<Ink> stop_inks;
    for (auto const &stop : vector.stops) {
        auto const ink = stop.color ? inks(document, target, *stop.color) : std::nullopt;
        if (!ink) {
            return vector;
        }
        stop_inks.push_back(*ink);
    }
    double const most = std::clamp(SAMPLE_BUDGET / vector.stops.size(), 1.0, MOST_SAMPLES);

    auto result = vector;
    result.stops.clear();
    for (std::size_t i = 0; i < vector.stops.size(); ++i) {
        auto const &a = vector.stops[i];
        double const opacity_a = a.color->getOpacity();
        result.stops.push_back({ink_color(target, stop_inks[i], opacity_a), a.offset});
        if (i + 1 == vector.stops.size()) {
            break;
        }
        auto const &b = vector.stops[i + 1];
        if (b.offset <= a.offset) {
            continue; // A hard edge.
        }
        double step = 0;
        for (unsigned k = 0; k < 4; ++k) {
            step = std::max(step, std::abs(stop_inks[i + 1][k] - stop_inks[i][k]));
        }
        double const midpoint = i < midpoints.size() ? midpoints[i] : .5;
        auto const divisions = samples(step, midpoint, most);
        double const opacity_b = b.color->getOpacity();
        for (unsigned d = 1; d < divisions; ++d) {
            double const u = double(d) / divisions;
            double const t = PerceptualGradient::blend_at(midpoint, u);
            Ink mix;
            for (unsigned k = 0; k < 4; ++k) {
                mix[k] = stop_inks[i][k] + (stop_inks[i + 1][k] - stop_inks[i][k]) * t;
            }
            result.stops.push_back({ink_color(target, mix, opacity_a + (opacity_b - opacity_a) * t),
                                    a.offset + (b.offset - a.offset) * u});
        }
    }
    return result;
}

SPGradientMesh canvas_mesh(SPDocument *document, SPGradientMesh const &mesh)
{
    auto const target = document_cmyk(document);
    if (!target) {
        return mesh;
    }
    auto result = mesh;
    result.patches.clear();
    for (auto const &row : mesh.patches) {
        auto &cut = result.patches.emplace_back();
        for (auto const &patch : row) {
            // The corners' inks and opacities, C0 to C3.
            std::array<Ink, 4> corner;
            std::array<double, 4> opacity;
            bool converted = true;
            for (unsigned k = 0; k < 4 && converted; ++k) {
                auto const ink = patch.color[k] ? inks(document, target, *patch.color[k]) : std::nullopt;
                converted = ink.has_value();
                if (ink) {
                    corner[k] = *ink;
                    opacity[k] = patch.color[k]->getOpacity();
                }
            }
            if (!converted) {
                cut.push_back(patch);
                continue;
            }
            double spread = 0;
            for (unsigned c = 0; c < 4; ++c) {
                auto const [low, high] = std::minmax({corner[0][c], corner[1][c], corner[2][c], corner[3][c]});
                spread = std::max(spread, high - low);
            }
            auto const cuts = static_cast<unsigned>(std::clamp(std::ceil(spread * MOST_CUTS), 1.0, MOST_CUTS));

            // Bilinear in the patch's parameters, as Cairo blends: C0 at s 0 t 0, C1 at s 0 t 1,
            // C2 at s 1 t 1, C3 at s 1 t 0.
            auto const color_at = [&](double s, double t) {
                double const w[4] = {(1 - s) * (1 - t), (1 - s) * t, s * t, s * (1 - t)};
                Ink mix{};
                double alpha = 0;
                for (unsigned k = 0; k < 4; ++k) {
                    for (unsigned c = 0; c < 4; ++c) {
                        mix[c] += w[k] * corner[k][c];
                    }
                    alpha += w[k] * opacity[k];
                }
                return ink_color(target, mix, alpha);
            };
            auto const grid = tensor_grid(patch);
            for (unsigned i = 0; i < cuts; ++i) {
                double const s0 = double(i) / cuts, s1 = double(i + 1) / cuts;
                for (unsigned j = 0; j < cuts; ++j) {
                    double const t0 = double(j) / cuts, t1 = double(j + 1) / cuts;
                    auto piece = sub_patch(grid, s0, s1, t0, t1);
                    piece.color[0] = color_at(s0, t0);
                    piece.color[1] = color_at(s0, t1);
                    piece.color[2] = color_at(s1, t1);
                    piece.color[3] = color_at(s1, t0);
                    cut.push_back(std::move(piece));
                }
            }
        }
    }
    return result;
}

} // namespace Inkscape::GradientRendering

namespace Inkscape::MaskPaint {

// A mask reopened from native AI carries its greys as tagged RGB.
// Resolve them here so a PDF viewer does not apply a press profile
// while computing luminosity. Coloured input keeps its usual route.
std::optional<double> neutral_coverage(Colors::Color const &color)
{
    if (auto coverage = black_coverage(color)) return coverage;
    using Type = Colors::Space::Type;
    auto const &space = color.getSpace();
    if (!space || !space->hasValidCmsProfile() || space->getComponentType() != Type::RGB ||
        color.size() < 3 || color[0] != color[1] || color[1] != color[2]) return {};
    auto const rgb = color.converted(Type::RGB);
    if (!rgb || std::abs((*rgb)[0] - (*rgb)[1]) > 1e-4 || std::abs((*rgb)[1] - (*rgb)[2]) > 1e-4) return {};
    auto const grey = 0.2125 * (*rgb)[0] + 0.7154 * (*rgb)[1] + 0.0721 * (*rgb)[2];
    if (!(grey >= -1e-4 && grey <= 1.0001)) return {};
    return std::clamp(grey, 0., 1.);
}

std::optional<SPGradientVector> coverage_ramp(SPGradient const *gradient, bool canvas)
{
    if (!gradient || PerceptualGradient::enabled(gradient) || gradient->getAttribute("proof:ink")) return {};
    auto const source = gradient->getVector();
    if (!source || source->getAttribute("proof:ink")) return {};
    for (auto const &node : source->children) {
        if (node.getAttribute("proof:ink")) return {};
    }
    auto vector = *gradient->getGradientVector();
    if (vector.stops.empty()) return {};
    for (auto &stop : vector.stops) {
        if (!stop.color) return {};
        auto const &color = *stop.color;
        auto const coverage = neutral_coverage(color);
        if (!coverage) return {};
        stop.color = grey(*coverage, color.getOpacity());
    }
    // Interpolate the coverage in neutral RGB, without the document's
    // CMYK conversion. Coincident stops and stop alpha are still present.
    if (canvas) return GradientRendering::bent(nullptr, vector, PerceptualGradient::midpoints(gradient));
    return vector;
}

} // namespace Inkscape::MaskPaint

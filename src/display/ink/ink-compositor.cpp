// SPDX-License-Identifier: GPL-2.0-or-later
#include "ink-compositor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace Inkscape::Ink {
namespace {

bool unit(double value)
{
    return 0 <= value && value <= 1;
}

constexpr auto spot_limit = 28u;

} // namespace

InkCompositor::InkCompositor(std::size_t width, std::size_t height, std::span<InkId const> spots,
                             RenderLimits limits)
    : _limits(limits)
{
    if (!width || !height) return;
    if (spots.size() > std::min(spot_limit, limits.max_spots) ||
        width > limits.max_scratch_bytes / height) {
        _tile.status = RenderStatus::LimitExceeded;
        return;
    }
    _pixels = width * height;
    _tile.width = width;
    _tile.height = height;
    _tile.plates = {Cyan, Magenta, Yellow, Black};
    for (auto id : spots) {
        if (id < FirstSpot || std::ranges::find(_tile.plates, id) != _tile.plates.end()) return;
        _tile.plates.push_back(id);
    }
    _tile.status = RenderStatus::Complete;
    push_group({.isolated = true});
    if (active()) _tile.unknown.resize(_pixels);
}

bool InkCompositor::active() const
{
    return status() == RenderStatus::Complete || status() == RenderStatus::CompleteWithUnknown;
}

bool InkCompositor::valid(InkCoverage coverage)
{
    if (!active()) return false;
    auto const [amount, bytes, stride] = coverage;
    // The last row needs only its pixels, not the optional padding.
    bool const fits = bytes.empty() ? stride == 0
        : stride >= _tile.width && bytes.size() >= _tile.width &&
          (bytes.size() - _tile.width) / stride >= _tile.height - 1;
    if (!unit(amount) || !fits) {
        _tile.status = RenderStatus::InvalidScene;
        return false;
    }
    return true;
}

double InkCompositor::sample(InkCoverage coverage, std::size_t pixel) const
{
    if (coverage.a8.empty()) return coverage.amount;
    auto const index = (pixel / _tile.width) * coverage.stride + pixel % _tile.width;
    return coverage.amount * coverage.a8[index] / 255;
}

void InkCompositor::push_group(GroupSpec group)
{
    if (!active()) return;
    if (!unit(group.opacity)) {
        _tile.status = RenderStatus::InvalidScene;
        return;
    }
    auto const channels = _tile.plates.size() + 2;
    // Include the unknown plane and the page frame. Check before multiplying.
    auto const budget = (_limits.max_scratch_bytes / _pixels - 1) / sizeof(float);
    if (_frames.size() > _limits.max_group_depth || _frames.size() >= budget / channels) {
        _tile.status = RenderStatus::LimitExceeded;
        return;
    }
    std::size_t base = zero_backdrop;
    if (!group.isolated) {
        // In a knockout group every sibling sees the same initial backdrop.
        base = _frames.back().group.knockout ? _frames.back().backdrop : _frames.size() - 1;
    }
    Frame next{group, base, std::vector<float>(_pixels * channels)};
    if (base != zero_backdrop) {
        std::copy_n(_frames[base].planes.begin(), _pixels * _tile.plates.size(), next.planes.begin());
    }
    _frames.push_back(std::move(next));
}

void InkCompositor::pop_group(InkCoverage mask)
{
    if (!valid(mask)) return;
    if (_frames.size() <= 1) {
        _tile.status = RenderStatus::InvalidScene;
        return;
    }
    auto const child = std::move(_frames.back());
    _frames.pop_back();
    composite(mask, child.group.opacity, {}, nullptr, &child);
}

double InkCompositor::initial(Frame const &frame, std::size_t offset) const
{
    return frame.backdrop == zero_backdrop ? 0 : _frames[frame.backdrop].planes[offset];
}

void InkCompositor::paint_unknown(InkCoverage shape)
{
    if (!valid(shape)) return;
    for (std::size_t i = 0; i < _pixels; ++i) {
        if (sample(shape, i) <= 0) continue;
        _tile.unknown[i] = 255;
        _tile.status = RenderStatus::CompleteWithUnknown;
    }
}

void InkCompositor::paint(InkColour const &colour, InkCoverage shape, double opacity,
                          bool overprint, unsigned mode)
{
    if (!valid(shape) || colour.source == SourceSpace::None) return;
    if (!unit(opacity) || (overprint && mode > 1)) return paint_unknown(shape);

    std::array<double, FirstSpot + spot_limit> values{};
    switch (colour.source) {
        case SourceSpace::DeviceCMYK:
            if (colour.n_process != 4 || colour.named_process || !colour.spots.empty() ||
                !std::ranges::all_of(colour.process, unit)) return paint_unknown(shape);
            std::copy(colour.process.begin(), colour.process.end(), values.begin());
            break;
        case SourceSpace::Separation:
            if (colour.named_process) {
                auto const bits = colour.named_process;
                if (!std::has_single_bit(bits) || bits > 8 || !colour.spots.empty()) return paint_unknown(shape);
                auto const i = std::countr_zero(bits);
                if (!unit(colour.process[i])) return paint_unknown(shape);
                values[i] = colour.process[i];
            } else {
                if (colour.spots.size() != 1) return paint_unknown(shape);
                auto const [id, tint] = colour.spots.front();
                auto const found = std::ranges::find(_tile.plates, id);
                if (id < FirstSpot || found == _tile.plates.end() || !unit(tint)) return paint_unknown(shape);
                values[found - _tile.plates.begin()] = tint;
            }
            break;
        case SourceSpace::All:
            if (!unit(colour.tint_all)) return paint_unknown(shape);
            values.fill(colour.tint_all);
            break;
        default:
            return paint_unknown(shape);
    }

    constexpr auto device = EffectiveSpace::DeviceCMYK;
    auto const selected = painted_colourants(colour, PaintClass::Flat, overprint, mode, {device, device});
    auto const *painted = std::get_if<ColourantSet>(&selected);
    if (!painted) return paint_unknown(shape);
    if (!painted->skip) composite(shape, opacity, values, painted, nullptr);
}

void InkCompositor::paint_process(ProcessSampler const &sampler, InkCoverage shape, double opacity)
{
    if (!valid(shape)) return;
    if (!sampler) return paint_unknown(shape);
    paint_samples([&](std::size_t x, std::size_t y, std::span<InkId const>,
                      std::span<double> out) -> std::optional<double> {
        auto const values = sampler(x, y);
        if (!values) return {};
        std::copy(values->begin(), values->end(), out.begin());
        return 1.;
    }, shape, opacity);
}

void InkCompositor::paint_samples(InkSampler const &sampler, InkCoverage shape, double opacity)
{
    if (!valid(shape)) return;
    if (!sampler || !unit(opacity)) return paint_unknown(shape);
    composite(shape, opacity, {}, nullptr, nullptr, &sampler);
}

// Normal blend in subtractive space. Store P, the premultiplied tint including
// the backdrop, and the group's own shape and alpha. Unpainted channels in
// compatible overprint take their blend value from the applicable backdrop.
void InkCompositor::composite(InkCoverage coverage, double opacity, std::span<double const> values,
                              ColourantSet const *painted, Frame const *child, InkSampler const *sampler)
{
    std::array<double, FirstSpot + spot_limit> varying{};
    auto &dst = _frames.back();
    auto const shape = _pixels * _tile.plates.size();
    auto const alpha = shape + _pixels;
    std::array<bool, FirstSpot + spot_limit> preserve{};
    if (painted) {
        for (std::size_t k = 0; k < _tile.plates.size(); ++k) {
            preserve[k] = !painted->contains(_tile.plates[k]);
        }
    }
    for (std::size_t i = 0; i < _pixels; ++i) {
        auto const amount = sample(coverage, i);
        auto const f = child ? child->planes[shape + i] : amount;
        if (f == 0) continue;
        auto q = child ? opacity * amount : opacity;
        if (sampler) {
            auto const tints = std::span(varying).first(_tile.plates.size());
            std::ranges::fill(tints, 0.);
            auto const alpha_here = (*sampler)(i % _tile.width, i / _tile.width, _tile.plates, tints);
            if (!alpha_here || !unit(*alpha_here) || !std::ranges::all_of(tints, unit)) {
                _tile.unknown[i] = 255;
                _tile.status = RenderStatus::CompleteWithUnknown;
                continue;
            }
            values = tints;
            q *= *alpha_here;
        }
        auto const a = child ? child->planes[alpha + i] : f;
        auto const source_alpha = q * a;
        // Even a transparent source can knock out its sibling at full shape.
        auto const remove = dst.group.knockout ? f : source_alpha;
        for (std::size_t k = 0; k < _tile.plates.size(); ++k) {
            auto const at = k * _pixels + i;
            auto &p = dst.planes[at];
            if (preserve[k]) {
                if (dst.group.knockout) p += f * (initial(dst, at) - p);
                continue;
            }
            // Strip a non-isolated child's backdrop exactly once. No division
            // by a small group alpha, even under a nearly transparent mask.
            double const source = child
                ? std::clamp(child->planes[at] - (1 - a) * initial(*child, at), 0.0, a)
                : a * values[k];
            p = (1 - remove) * p + (remove - source_alpha) * initial(dst, at) + q * source;
        }
        auto &fg = dst.planes[shape + i];
        auto &ag = dst.planes[alpha + i];
        fg += f * (1 - fg);
        ag = (1 - remove) * ag + source_alpha;
    }
}

InkTile InkCompositor::finish() &&
{
    if (active() && _frames.size() != 1) _tile.status = RenderStatus::InvalidScene;
    if (!active()) {
        InkTile failure;
        failure.status = status();
        return failure;
    }
    // On paper (tint zero) a CMYK page's premultiplied tints are final.
    _tile.data = std::move(_frames.front().planes);
    _tile.data.resize(_pixels * _tile.plates.size());
    _frames.clear();
    return std::exchange(_tile, InkTile{});
}

} // namespace Inkscape::Ink

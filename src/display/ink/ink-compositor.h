// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_INK_COMPOSITOR_H
#define INKSCAPE_DISPLAY_INK_COMPOSITOR_H

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <cstdint>
#include <span>
#include <vector>
#include "colors/ink/paint-resolver.h"

namespace Inkscape::Ink {

struct RenderLimits {
    unsigned max_group_depth = 64;
    unsigned max_spots = 28;
    std::size_t max_scratch_bytes = 256u << 20;
};

enum class RenderStatus { Complete, CompleteWithUnknown, InvalidScene, LimitExceeded };

struct InkTile {
    RenderStatus status = RenderStatus::InvalidScene;
    std::size_t width = 0, height = 0;
    std::vector<InkId> plates; // CMYK, then the requested spot IDs
    std::vector<float> data; // one row-major plane per plate, tints on paper
    std::vector<std::uint8_t> unknown; // any nonzero value invalidates all readings at this pixel
};

// Either a constant, or an A8 mask with row padding. Borrowed for just one call.
struct InkCoverage {
    double amount = 1;
    std::span<std::uint8_t const> a8{};
    std::size_t stride = 0;
};

struct GroupSpec {
    bool isolated = false;
    bool knockout = false;
    double opacity = 1;
};

// Varying process paint is evaluated once per covered pixel in tile
// coordinates. A missing result excludes that pixel from measurements.
using ProcessTints = std::array<double, FirstSpot>;
using ProcessSampler = std::function<std::optional<ProcessTints>(std::size_t x, std::size_t y)>;

// Set straight tints in the order of the supplied plate IDs. The span starts
// at zero for every sample. Return intrinsic opacity (separate from shape)
// or no value if even one channel is unknown.
using InkSampler = std::function<std::optional<double>(std::size_t x, std::size_t y,
                                                        std::span<InkId const>, std::span<double>)>;

// One tile in the document's DeviceCMYK space. Normal blend.
// The caller qualifies the output space and supplies shape after clipping.
// Unsupported content must be marked with paint_unknown(), never approximated
// from its RGB appearance. No live document, drawing or style references.
class InkCompositor {
public:
    InkCompositor(std::size_t width, std::size_t height, std::span<InkId const> spots = {},
                  RenderLimits limits = {});

    void push_group(GroupSpec group);
    void pop_group(InkCoverage mask = {});
    void paint(InkColour const &colour, InkCoverage shape = {}, double opacity = 1,
               bool overprint = false, unsigned mode = 1);
    // Ordinary knockout only. Overprint needs explicit colourant membership.
    void paint_samples(InkSampler const &sampler, InkCoverage shape = {}, double opacity = 1);
    void paint_process(ProcessSampler const &sampler, InkCoverage shape = {}, double opacity = 1);
    void paint_unknown(InkCoverage shape = {});
    RenderStatus status() const { return _tile.status; }
    InkTile finish() &&;

private:
    struct Frame {
        GroupSpec group;
        std::size_t backdrop; // index of an unchanged outer frame or zero_backdrop
        std::vector<float> planes; // premultiplied tints followed by group shape and group alpha
    };
    static constexpr std::size_t zero_backdrop = static_cast<std::size_t>(-1);
    RenderLimits _limits;
    InkTile _tile;
    std::vector<Frame> _frames;
    std::size_t _pixels = 0;

    bool active() const;
    bool valid(InkCoverage coverage);
    double sample(InkCoverage coverage, std::size_t pixel) const;
    double initial(Frame const &frame, std::size_t offset) const;
    void composite(InkCoverage coverage, double opacity, std::span<double const> values,
                   ColourantSet const *painted, Frame const *child, InkSampler const *sampler = nullptr);
};

} // namespace Inkscape::Ink
#endif

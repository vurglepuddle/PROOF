// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <functional>
#include "colors/spaces/enum.h"
#include "ink-compositor.h"

namespace Inkscape::Ink {

struct PlateScene;

// Render one bounded diagnostic page. The resolution is in pixels per inch.
// A caller may throw from checkpoint to stop work between tiles or drawing operations.
InkTile render_plates(PlateScene const &scene, double dpi, RenderLimits limits = {},
                      std::function<void()> const &checkpoint = {});

struct ProcessCoverage {
    struct Peak {
        double percent;
        std::size_t x, y; // zero-based from the top left of the sampled page
    };
    std::size_t assessed = 0, unknown = 0;
    std::optional<Peak> peak; // absent if all samples are unassessed
    std::optional<std::size_t> above_limit; // only for an explicitly supplied limit
};

// CMYK percentage on paper, after compositing. Spot and finishing plates
// are separate. Round the sum once to 0.001%, before any TIFF quantization.
std::optional<double> process_percent(InkTile const &tile, std::size_t x, std::size_t y);
std::optional<ProcessCoverage> measure_process(InkTile const &tile, std::optional<double> percent_limit = {});

// Optional document press profile, copied before leaving the GTK thread.
// Missing or incompatible profiles leave the measured densities available.
struct ProcessProfile {
    std::vector<unsigned char> bytes;
    Colors::RenderingIntent intent = Colors::RenderingIntent::UNKNOWN;
};

struct PlatePreview {
    ProcessCoverage coverage;
    std::size_t width = 0, height = 0;
    enum Flag : std::uint8_t { Unassessed = 1, OverLimit = 2 };
    std::vector<std::uint8_t> flags; // per cell, both flags may be set

    // First is total CMYK (0 to 400%), then the tile's plates (0 to 100%).
    // Density is the maximum in each cell scaled to 0..255, plane by plane.
    // Read exact percentages from the original tile. Peaks use that tile's
    // coordinates and are absent when the entire page is unassessed.
    std::vector<std::uint8_t> density;
    std::vector<ProcessCoverage::Peak> peaks;
    // Optional sampled process colour in sRGB 0xRRGGBB. Ignore unassessed cells.
    std::vector<std::uint32_t> process_rgb;
};

// Produce a small overview in the same pass as the coverage statistics.
// Preserve even isolated over-limit and unknown samples in the overview.
std::optional<PlatePreview> preview_plates(InkTile const &tile, std::optional<double> percent_limit = {},
                                          std::size_t max_side = 512, std::function<void()> const &checkpoint = {},
                                          ProcessProfile const *press = nullptr);

} // namespace Inkscape::Ink

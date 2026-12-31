// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <functional>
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

} // namespace Inkscape::Ink

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>

namespace Inkscape {

// Only the display tree has this choice. A new drawing (including one
// created for export) always starts with its usual artwork colours.
enum class SpotPreview { Normal, Definition, Process };

// Ready for the render threads. No swatch, profile or document pointers.
struct SpotPreviewColors {
    using RGB = std::array<double, 3>;
    RGB definition;
    RGB process;
    double opacity;
};

} // namespace Inkscape

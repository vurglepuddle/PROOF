// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <optional>
#include "colors/color.h"
#include "colors/spaces/base.h"
#include "sp-paint-server-data.h"

class SPGradient;

namespace Inkscape::MaskPaint {

// In an opacity mask K-only process paint means coverage, just like
// the greys in native Illustrator mask records. Ordinary black paint
// continues to use its press profile. Keep alpha separate from K.
inline std::optional<double> black_coverage(Colors::Color const &color)
{
    using Type = Colors::Space::Type;
    auto const &space = color.getSpace();
    if (!space || space->getComponentType() != Type::CMYK || color.size() < 4 ||
        (space->getType() != Type::CMYK && !(space->getType() == Type::CMS && space->hasValidCmsProfile())) ||
        color[0] != 0 || color[1] != 0 || color[2] != 0 || !(color[3] >= 0 && color[3] <= 1)) return {};
    return 1 - color[3];
}

inline Colors::Color grey(double coverage, double opacity)
{
    return Colors::Color(Colors::Space::Type::RGB, {coverage, coverage, coverage, opacity});
}

std::optional<double> neutral_coverage(Colors::Color const &color);

// A private copy of a neutral Classic ramp in a mask. Canvas stops
// include midpoint samples. PDF uses the original stops and midpoints.
std::optional<SPGradientVector> coverage_ramp(SPGradient const *gradient, bool canvas);

} // namespace Inkscape::MaskPaint

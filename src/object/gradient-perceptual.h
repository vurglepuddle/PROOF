// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GRADIENT_PERCEPTUAL_H
#define PROOF_GRADIENT_PERCEPTUAL_H

#include <optional>
#include <vector>
#include "sp-paint-server-data.h"

class SPGradient;
class SPStop;

namespace Inkscape::PerceptualGradient {
bool enabled(SPGradient const *gradient);
/// Absent means .5. An invalid declaration gives no value.
std::optional<double> checked_midpoint(SPStop const &stop);
double midpoint(SPStop const &stop);
/// CMYK Perceptual endpoints are re-separated like the interior samples.
std::optional<Colors::Color> rendering_endpoint(Colors::Color const &color);
std::optional<Colors::Color> interpolate(Colors::Color const &a, Colors::Color const &b, double t);

/// Where between each stop and the next the two are half and half (proof:gradient-midpoint on the
/// stop, .13 to .87 as Illustrator has it; .5 without one), for the stops of the gradient's vector.
/// Both kinds of gradient have them.
std::vector<double> midpoints(SPGradient const *gradient);

/// Both Classic and Perceptual gradients mirror the power curve below the halfway mark.
/// Illustrator's PDF uses the same exponent with swapped ends and reversed Encode.
double blend_at(double midpoint, double u);
double midpoint_exponent(double midpoint);
/// The other way: how far along that much of the next stop's colour is reached.
double place_of(double midpoint, double amount);

/// The least and the greatest midpoint Illustrator's Gradient panel takes.
constexpr double MIDPOINT_MIN = .13, MIDPOINT_MAX = .87;

/// Rendering samples only. Original XML stops and native writer stops stay editable.
SPGradientVector rendering_vector(SPGradient const *gradient);
}

#endif

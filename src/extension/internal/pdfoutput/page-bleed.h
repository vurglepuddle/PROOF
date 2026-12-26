// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef EXTENSION_INTERNAL_PDFOUTPUT_PAGE_BLEED_H
#define EXTENSION_INTERNAL_PDFOUTPUT_PAGE_BLEED_H

#include <2geom/rect.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

class SPPage;
namespace Inkscape::Extension { class Output; }

namespace Inkscape::Extension::Internal::PdfBuilder::PageBleed {

// Clockwise in printer's points, independent of the SVG viewBox.
using Sides = std::array<double, 4>;
inline constexpr std::array<char const *, 4> KEYS{"bleedTop", "bleedRight", "bleedBottom", "bleedLeft"};
inline constexpr double MAXIMUM = 1440;

inline double points(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.0, MAXIMUM) : 0.0;
}

/// No override uses each page's own bleed. Four zeroes mean trim only.
using Choice = std::optional<Sides>;

/// Only a standalone PDF without a LaTeX overlay can override the document.
Choice read(Output const &output);

/// Physical margins around the already scaled trim rectangle.
inline Geom::Rect expand(Geom::Rect const &trim, Sides const &sides)
{
    auto const [top, right, bottom, left] = sides;
    constexpr double px = 96.0 / 72.0;
    return {trim.left() - points(left) * px, trim.top() - points(top) * px,
            trim.right() + points(right) * px, trim.bottom() + points(bottom) * px};
}

/// The same document-space rectangle for selecting the artwork and printing it.
Geom::Rect bounds(SPPage const &page, Choice const &choice);

} // namespace Inkscape::Extension::Internal::PdfBuilder::PageBleed

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: where the trim marks of a PDF page go.
 */

#ifndef EXTENSION_INTERNAL_PDFOUTPUT_TRIM_MARKS_H
#define EXTENSION_INTERNAL_PDFOUTPUT_TRIM_MARKS_H

#include <2geom/rect.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace Inkscape::Extension::Internal::PdfBuilder::TrimMarks {

// In points, as the Export PDF window states them.
inline constexpr double OFFSET = 6;  ///< The least distance from the trim.
inline constexpr double LENGTH = 18;
inline constexpr double WEIGHT = 0.25;

inline double offset(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.0, 144.0) : OFFSET;
}

inline double weight(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.1, 2.0) : WEIGHT;
}

struct Settings {
    double gap;
    double line_width;
};

/// Document pixels in a point. The boxes below are in document pixels, with y pointing down.
inline constexpr double PX_PER_PT = 96.0 / 72.0;

/// The box the marks start from. Each side is at the bleed where that is wider than the offset.
inline Geom::Rect inner_box(Geom::Rect const &trim, Geom::Rect const &bleed, double gap = OFFSET)
{
    auto box = trim;
    box.expandBy(offset(gap) * PX_PER_PT);
    box.unionWith(bleed);
    return box;
}

/// The sheet that holds the page, its bleed and all of the marks.
inline Geom::Rect sheet(Geom::Rect const &trim, Geom::Rect const &bleed, double gap = OFFSET)
{
    auto box = inner_box(trim, bleed, gap);
    box.expandBy(LENGTH * PX_PER_PT);
    return box;
}

/// The two marks of each corner, in line with the trim and outside the bleed.
inline std::array<std::array<Geom::Point, 2>, 8> lines(Geom::Rect const &trim, Geom::Rect const &bleed,
                                                       double gap = OFFSET)
{
    using Geom::Point;
    auto const from = inner_box(trim, bleed, gap);
    auto const to = sheet(trim, bleed, gap);
    return {{
        {Point(trim.left(), from.top()), Point(trim.left(), to.top())},
        {Point(trim.right(), from.top()), Point(trim.right(), to.top())},
        {Point(trim.left(), from.bottom()), Point(trim.left(), to.bottom())},
        {Point(trim.right(), from.bottom()), Point(trim.right(), to.bottom())},
        {Point(from.left(), trim.top()), Point(to.left(), trim.top())},
        {Point(from.left(), trim.bottom()), Point(to.left(), trim.bottom())},
        {Point(from.right(), trim.top()), Point(to.right(), trim.top())},
        {Point(from.right(), trim.bottom()), Point(to.right(), trim.bottom())},
    }};
}

} // namespace Inkscape::Extension::Internal::PdfBuilder::TrimMarks

#endif /* !EXTENSION_INTERNAL_PDFOUTPUT_TRIM_MARKS_H */

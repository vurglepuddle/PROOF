// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: layout of printer's marks outside an exported page.
 */

#ifndef EXTENSION_INTERNAL_PDFOUTPUT_TRIM_MARKS_H
#define EXTENSION_INTERNAL_PDFOUTPUT_TRIM_MARKS_H

#include <2geom/rect.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>

namespace Inkscape::Extension::Internal::PdfBuilder::TrimMarks {

// In points, as the Export PDF window states them.
inline constexpr double OFFSET = 6;  ///< The least distance from the trim.
inline constexpr double LENGTH = 18;
inline constexpr double WEIGHT = 0.25;

// A registration mark is a circle and a cross in the middle of a strip as wide as the trim marks
// are long. That leaves its cross CLEARANCE from both edges of the strip.
inline constexpr double TARGET_RADIUS = 5;
inline constexpr double TARGET_REACH = 7; ///< Half the length of the cross.
inline constexpr double TARGET_WEIGHT = 0.25;
inline constexpr double CLEARANCE = LENGTH / 2 - TARGET_REACH;

// The colour bar is a row of square patches in a strip of its own, which is as wide as the others and
// leaves them the same CLEARANCE.
inline constexpr double PATCH = 2 * TARGET_REACH;
/// The amounts of cyan, magenta, yellow and black in each patch, every ink alone at full strength and at
/// half. They are plain ink amounts and not a calibration target.
inline constexpr std::array<std::array<double, 4>, 8> PATCHES = {{
    {1, 0, 0, 0}, {0.5, 0, 0, 0},
    {0, 1, 0, 0}, {0, 0.5, 0, 0},
    {0, 0, 1, 0}, {0, 0, 0.5, 0},
    {0, 0, 0, 1}, {0, 0, 0, 0.5},
}};

inline double offset(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.0, 144.0) : OFFSET;
}

inline double weight(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.1, 2.0) : WEIGHT;
}

struct Settings {
    double gap = OFFSET;
    double line_width = WEIGHT; ///< Of the trim marks alone.
    bool trim = true;
    bool registration = false;
    bool colour_bar = false;
    unsigned info_pages = 0; ///< Final page count when printing information, zero otherwise.
};

/// Document pixels in a point. The boxes below are in document pixels, with y pointing down.
inline constexpr double PX_PER_PT = 96.0 / 72.0;

// The page information uses only output geometry and numbering.
inline constexpr double INFO_ADVANCE = 6;
inline std::string page_information(Geom::Rect const &trim, unsigned page, unsigned total)
{
    return std::format("{}/{}  {:.2f} x {:.2f} pt", page, total,
                       trim.width() / PX_PER_PT, trim.height() / PX_PER_PT);
}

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

/**
 * How many strips the marks take up outside the inner box, on the left and right as X and above
 * and below as Y. It is one, or two where the registration marks have to go outside the first.
 */
inline Geom::Point strips(Geom::Rect const &trim, Geom::Rect const &bleed, Settings const &settings)
{
    if (!settings.registration) return {1, 1};
    // The trim marks are in line with the trim. Without them only the targets of the next sides
    // can be in the way, on a page so tiny that they meet at its corners.
    auto const limits = settings.trim ? trim : inner_box(trim, bleed, settings.gap);
    double const needed = TARGET_REACH + (settings.trim ? CLEARANCE + settings.line_width / 2 : 0);
    auto tight = [&](Geom::Dim2 along) {
        double const middle = trim[along].middle();
        return std::min(middle - limits[along].min(), limits[along].max() - middle) < needed * PX_PER_PT;
    };
    bool const narrow = tight(Geom::X), shallow = tight(Geom::Y);
    if (settings.trim) return {shallow ? 2.0 : 1.0, narrow ? 2.0 : 1.0};
    return {1, narrow && shallow ? 2.0 : 1.0};
}

/// The page with room for its trim and registration marks, and just the inner box without any.
inline Geom::Rect marks_box(Geom::Rect const &trim, Geom::Rect const &bleed, Settings const &settings)
{
    auto box = inner_box(trim, bleed, settings.gap);
    if (settings.trim || settings.registration) {
        auto const out = strips(trim, bleed, settings) * (LENGTH * PX_PER_PT);
        box.expandBy(out.x(), out.y());
    }
    return box;
}

/// The colour bar, below everything else and in line with the middle of the trim.
inline Geom::Rect colour_bar(Geom::Rect const &trim, Geom::Rect const &bleed, Settings const &settings)
{
    double const top = marks_box(trim, bleed, settings).bottom() + CLEARANCE * PX_PER_PT;
    double const middle = trim.midpoint().x();
    double const half = PATCH * PATCHES.size() / 2 * PX_PER_PT;
    return Geom::Rect(middle - half, top, middle + half, top + PATCH * PX_PER_PT);
}

/// Room above the marks for the longest page number in this file.
/// A link to another page can then use its sheet without looking up the index.
inline Geom::Rect information_strip(Geom::Rect const &trim, Geom::Rect const &bleed, Settings const &settings)
{
    auto const count = settings.info_pages;
    auto const chars = page_information(trim, count, count).size();
    double const half = (INFO_ADVANCE * chars / 2 + CLEARANCE) * PX_PER_PT;
    double const middle = trim.midpoint().x();
    double const bottom = marks_box(trim, bleed, settings).top();
    return {middle - half, bottom - LENGTH * PX_PER_PT, middle + half, bottom};
}

/// The sheet with room for all requested marks, including on very narrow pages.
inline Geom::Rect sheet(Geom::Rect const &trim, Geom::Rect const &bleed, Settings const &settings)
{
    auto box = marks_box(trim, bleed, settings);
    if (settings.info_pages) box.unionWith(information_strip(trim, bleed, settings));
    if (settings.colour_bar) {
        auto bar = colour_bar(trim, bleed, settings);
        bar.expandBy(CLEARANCE * PX_PER_PT);
        box.unionWith(bar);
    }
    return box;
}

/// The centres of the registration marks above, below, left and right of the middle of the trim.
inline std::array<Geom::Point, 4> targets(Geom::Rect const &trim, Geom::Rect const &bleed, Settings const &settings)
{
    using Geom::Point;
    auto const box = inner_box(trim, bleed, settings.gap);
    auto const out = (strips(trim, bleed, settings) - Point(0.5, 0.5)) * (LENGTH * PX_PER_PT);
    auto const middle = trim.midpoint();
    return {{
        Point(middle.x(), box.top() - out.y()),
        Point(middle.x(), box.bottom() + out.y()),
        Point(box.left() - out.x(), middle.y()),
        Point(box.right() + out.x(), middle.y()),
    }};
}

} // namespace Inkscape::Extension::Internal::PdfBuilder::TrimMarks

#endif /* !EXTENSION_INTERNAL_PDFOUTPUT_TRIM_MARKS_H */

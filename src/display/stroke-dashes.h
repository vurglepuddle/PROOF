// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_STROKE_DASHES_H
#define INKSCAPE_DISPLAY_STROKE_DASHES_H

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>
#include <cairo.h>

namespace Inkscape {

// Apply the pattern only after setting the final pen transform. Cairo can
// discard very short gaps in user units before checking the device scale.
// For visible gaps that it dropped, change the units of the pen and pattern
// together. The path and paint have already been placed.
inline void stroke_with_dashes(cairo_t *cr, std::span<double const> dash, double offset, bool preserve)
{
    auto stroke = [cr, preserve] {
        if (preserve) cairo_stroke_preserve(cr);
        else cairo_stroke(cr);
    };
    cairo_set_dash(cr, dash.data(), dash.size(), offset);
    if (dash.empty() || cairo_get_dash_count(cr) || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
        return stroke();
    }

    // In odd-length lists each entry also serves as a gap on alternate cycles.
    double gap = 0;
    for (std::size_t i = 0; i < dash.size(); ++i) {
        if (i % 2 || dash.size() % 2) gap = std::max(gap, dash[i]);
    }
    cairo_matrix_t m;
    cairo_get_matrix(cr, &m);
    auto const scale = std::hypot(std::hypot(m.xx, m.xy), std::hypot(m.yx, m.yy));
    if (!(gap > 0 && gap * scale >= cairo_get_tolerance(cr))) return stroke();

    double units = 1;
    while (gap * units < 1 && units < 0x1p20) units *= 2;
    std::vector<double> adjusted(dash.begin(), dash.end());
    for (auto &length : adjusted) length *= units;
    cairo_save(cr);
    cairo_scale(cr, 1 / units, 1 / units);
    cairo_set_line_width(cr, cairo_get_line_width(cr) * units);
    cairo_set_dash(cr, adjusted.data(), adjusted.size(), offset * units);
    stroke();
    cairo_restore(cr);
}

} // namespace Inkscape

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_TOOL_LIVE_CORNER_PREVIEW_H
#define INKSCAPE_UI_TOOL_LIVE_CORNER_PREVIEW_H

#include <2geom/affine.h>
#include <2geom/point.h>
#include <cmath>
#include <vector>

namespace Inkscape::UI::LiveCorners {

inline constexpr std::size_t widget_limit = 100;

// The widget positions already use Model::nodePoints(), including the live
// frame and the shared radius limit. Reuse that result without rebuilding
// the path or creating editable nodes during a drag.
template <typename Place>
std::size_t previewAnchors(std::vector<std::vector<Geom::Point>> const &points,
                           std::vector<std::size_t> const &editing,
                           Geom::Affine const &to_desktop, Place place)
{
    if (editing.size() > widget_limit) return 0;
    std::size_t count = 0;
    for (auto corner : editing) {
        if (corner >= points.size()) continue;
        auto const &ends = points[corner];
        if (ends.empty() || ends.size() > 2) continue;
        auto const a = ends.front() * to_desktop;
        auto const b = ends.back() * to_desktop;
        if (!std::isfinite(a[0]) || !std::isfinite(a[1]) || !std::isfinite(b[0]) || !std::isfinite(b[1])) continue;
        place(count++, a);
        if (ends.size() == 2) place(count++, b);
    }
    return count;
}

} // namespace Inkscape::UI::LiveCorners
#endif

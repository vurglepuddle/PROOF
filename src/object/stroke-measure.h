// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_STROKE_MEASURE_H
#define INKSCAPE_STROKE_MEASURE_H

#include <functional>
#include <optional>
#include <string>
class SPItem;

namespace Inkscape {
struct PrintedStroke {
    double major; // document px along the two principal axes of the pen
    double minor;
    bool resource;
    bool uneven() const;
    std::string description() const;
};

// The instance is the named owner on the page, also for shadows and paint servers.
using StrokeVisitor = std::function<void(SPItem &instance, PrintedStroke const &)>;
void measure_strokes(SPItem &root, StrokeVisitor const &visit);
// As wide as the first stroke an object shows, in pixels on the page. A clone's own style
// doesn't tell: its original's does, with the scale of the clone.
std::optional<double> shown_stroke_width(SPItem &item);
}
#endif

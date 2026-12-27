// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_STROKE_MEASURE_H
#define INKSCAPE_STROKE_MEASURE_H

#include <functional>
#include <optional>
#include <string>
class SPItem;
class SPObject;

namespace Inkscape {
// A stretch of a use can resize its source's mask pen independently of
// the ordinary clone width control. This belongs only to that occurrence.
inline constexpr char MASK_PEN_SCALE[] = "proof:mask-stroke-scale";
bool can_set_mask_pen(SPItem const &owner);
// True only while visiting an individual shape in an overridden mask.
bool instance_mask_pen(SPObject const *part);
std::optional<double> clone_mask_pen(SPItem const &owner);
struct PrintedStroke {
    double major; // document px along the two principal axes of the pen
    double minor;
    bool resource;
    bool clone_dashes = false; // This occurrence's pen factor also changes its dash pattern.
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

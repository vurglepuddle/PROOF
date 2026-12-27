// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_CONTROL_LIVE_CORNER_CTRL_H
#define INKSCAPE_DISPLAY_CONTROL_LIVE_CORNER_CTRL_H

#include "canvas-item-ctrl.h"

namespace Inkscape {

// Direct Selection only. The transform box uses the same circle style on ordinary knots.
class LiveCornerCtrl final : public CanvasItemCtrl
{
public:
    explicit LiveCornerCtrl(CanvasItemGroup *parent) : CanvasItemCtrl(parent, CANVAS_ITEM_CTRL_TYPE_BOX_RADIUS) {}

    bool contains(Geom::Point const &p, double tolerance = 0) override
    {
        return _bounds && closest_distance_to(p) <= (tolerance ? tolerance : get_total_width() / 2 + padding);
    }

protected:
    void _update(bool propagate) override
    {
        CanvasItemCtrl::_update(propagate);
        // The group must reach the extra hit area too. The painted circle keeps its original size.
        if (_bounds) _bounds->expandBy(padding);
    }

private:
    static constexpr double padding = 2;
};

} // namespace Inkscape
#endif

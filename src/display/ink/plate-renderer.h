// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ink-compositor.h"

namespace Inkscape::Ink {

struct PlateScene;

// Render one bounded diagnostic page. The resolution is in pixels per inch.
InkTile render_plates(PlateScene const &scene, double dpi, RenderLimits limits = {});

} // namespace Inkscape::Ink

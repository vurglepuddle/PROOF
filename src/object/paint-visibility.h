// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_OBJECT_PAINT_VISIBILITY_H
#define INKSCAPE_OBJECT_PAINT_VISIBILITY_H

class SPItem;

namespace Inkscape {

// Use at paint time only. Hidden paths still take part in geometric bounds.
// A group or clone can have visible descendants. Text tests individual runs.
bool paint_hidden(SPItem const &item);

} // namespace Inkscape

#endif

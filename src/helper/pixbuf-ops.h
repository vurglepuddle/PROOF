// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_HELPER_PIXBUF_OPS_H
#define INKSCAPE_HELPER_PIXBUF_OPS_H

/*
 * Helpers for SPItem -> gdk_pixbuf related stuff
 *
 * Authors:
 *   John Cliff <simarilius@yahoo.com>
 *
 * Copyright (C) 2008 John Cliff
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <vector>
#include <cstdint>
#include <2geom/forward.h>
#include "display/drawing-item.h"

class SPDocument;
class SPItem;
namespace Inkscape { class Pixbuf; }

Inkscape::Pixbuf *sp_generate_internal_bitmap(SPDocument *document,
                                              Geom::Rect const &area,
                                              double dpi,
                                              std::vector<SPItem const *> items = {},
                                              uint32_t const *checkerboard_color = nullptr,
                                              double device_scale = 1.0,
                                              std::optional<Inkscape::Antialiasing> antialias = {});

/**
 * PROOF: A picture of one item by itself, for an output that can't draw the item's effects.
 *
 * What the output applies to the picture isn't in it: the item's own opacity, and what the groups
 * around it do to it (their opacity, masks and clips). The item's own clip and mask are. The item
 * can also be in a mask, a pattern or a marker.
 *
 * @param area Where the item is, in its document's coordinates (SPItem::i2doc_affine()).
 */
Inkscape::Pixbuf *sp_generate_item_bitmap(SPItem const &item, Geom::Rect const &area, double dpi,
                                          std::optional<Inkscape::Antialiasing> antialias = {});

#endif // INKSCAPE_HELPER_PIXBUF_OPS_H

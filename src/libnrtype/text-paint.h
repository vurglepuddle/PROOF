// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_LIBNRTYPE_TEXT_PAINT_H
#define INKSCAPE_LIBNRTYPE_TEXT_PAINT_H

#include "Layout-TNG.h"

namespace Inkscape::Text {

/// A visible run contributes its silhouette even inside a transparent clip.
bool span_visible(Layout::InputStreamTextSource const &source);

/// Visibility and zero group opacity suppress paint without changing layout.
bool span_paints(Layout::InputStreamTextSource const &source);

enum class SpanPaint : unsigned char { Hidden, Visible, PartialOpacity };
/// Partial opacity on a span is distinct from supported whole-text opacity.
SpanPaint span_paint(Layout::InputStreamTextSource const &source);

/// Outlining keeps clipping geometry even if the source is transparent.
bool span_outlines(Layout::InputStreamTextSource const &source);

} // namespace Inkscape::Text

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_LIBNRTYPE_TEXT_PAINT_H
#define INKSCAPE_LIBNRTYPE_TEXT_PAINT_H

#include "Layout-TNG.h"
#include <vector>

namespace Inkscape::Text {

/// A visible run contributes its silhouette even inside a transparent clip.
bool span_visible(Layout::InputStreamTextSource const &source);

/// Visibility and zero group opacity suppress paint without changing layout.
bool span_paints(Layout::InputStreamTextSource const &source);

enum class SpanPaint : unsigned char { Hidden, Visible, PartialOpacity };
/// Partial opacity on a span is distinct from supported whole-text opacity.
SpanPaint span_paint(Layout::InputStreamTextSource const &source);

/// The partially transparent spans containing these letters, outermost first.
/// Equal opacity on two siblings still makes two different groups.
std::vector<SPObject const *> span_opacity_groups(SPStyle const &style);

/// True only for a layout that needs span grouping and has supported paint.
bool simple_span_opacity(Layout const &layout);

/// An independently coloured decoration can remain visible without glyph paint.
bool span_has_ink(Layout const &layout, unsigned index);

/// Outlining keeps clipping geometry even if the source is transparent.
bool span_outlines(Layout::InputStreamTextSource const &source);

} // namespace Inkscape::Text

#endif

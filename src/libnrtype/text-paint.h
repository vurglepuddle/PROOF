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

/// Is there a fitted path using the curved decoration code?
bool has_curved_text_path(SPObject const &text);

/// A visible span on a curved path requested a solid line that layout omitted.
/// Pass the existing decoration when checking the lines being painted.
bool missing_path_decoration(Layout const &layout, unsigned index, Layout::Decoration const *drawn = nullptr);

/// Two independently decorated runs meet at a bend but leave a gap between
/// their painted lines. Only the incoming run reports the gap.
bool path_decoration_gap(Layout const &layout, unsigned index);

/// Outlining keeps clipping geometry even if the source is transparent.
bool span_outlines(Layout::InputStreamTextSource const &source);

} // namespace Inkscape::Text

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_TEXT_DECORATION_H
#define INKSCAPE_TEXT_DECORATION_H

#include "libnrtype/Layout-TNG.h"

class SPCSSAttr;
class SPItem;
class SPStyle;

namespace Inkscape::Text {

/// Edit one line independently, preserving the other lines on each span.
struct DecorationChange {
    enum class Line { Underline, Strikethrough };
    Line line;
    bool enabled;

    bool needed(SPStyle const &style) const;
    void set_css(SPCSSAttr *css, SPStyle const &style) const;
    void apply(SPItem &text) const;
    void apply(SPItem &text, Layout::iterator start, Layout::iterator end) const;
};

} // namespace Inkscape::Text

#endif

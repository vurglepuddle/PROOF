// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_CLONE_DASH_NOTICE_H
#define INKSCAPE_UI_CLONE_DASH_NOTICE_H

class SPCSSAttr;
class SPDesktop;
class SPDocument;

namespace Inkscape::UI {
void warn_scaled_clone_dashes(SPDesktop *desktop, SPDocument const *document);
// Apply the status bar's width edit, deferring any dash warning until release.
bool adjust_stroke_width(SPDesktop *desktop, SPCSSAttr *css);
}

#endif

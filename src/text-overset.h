// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_TEXT_OVERSET_H
#define INKSCAPE_TEXT_OVERSET_H

class SPItem;

namespace Inkscape::Text {

/// An imported area story ends in a paragraph return. Spaces can be real content.
inline bool has_retained_text(char const *suffix)
{
    if (!suffix) return false;
    while (*suffix == '\n') ++suffix;
    return *suffix != '\0';
}

/// Live layout truncation or text held beyond the positioned lines of an imported frame.
bool has_overset(SPItem const *item);

} // namespace Inkscape::Text

#endif

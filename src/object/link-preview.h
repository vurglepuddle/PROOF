// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "object/sp-image.h"
#include "xml/node.h"

namespace Inkscape {

/// A sharper stand-in. The native writer still needs the original Illustrator thumbnail.
inline constexpr char LINK_PAGE_PREVIEW_ATTRIBUTE[] = "proof:link-page-preview";

inline void clear_link_previews(XML::Node *repr)
{
    repr->removeAttribute(SPImage::LINK_PREVIEW_ATTRIBUTE);
    repr->removeAttribute(LINK_PAGE_PREVIEW_ATTRIBUTE);
}

} // namespace Inkscape

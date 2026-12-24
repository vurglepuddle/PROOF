// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "colors/ink/paint-resolver.h"

class SPItem;

namespace Inkscape::Extension::Internal::PdfBuilder {

// The panel and both PDF writers must make the same decision for flat paint.
bool blocks_overprint(SPItem const &item);
std::variant<Ink::InkColour, Ink::UnknownPaint> qualify_overprint(
    Ink::PaintResolver &, SPObject const &, SPStyle const &, bool stroke, unsigned mode, bool blocked);

} // namespace Inkscape::Extension::Internal::PdfBuilder

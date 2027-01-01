// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_TOOLBAR_PAGE_INPUT_H
#define INKSCAPE_UI_TOOLBAR_PAGE_INPUT_H

#include <optional>
#include <string>
#include "svg/svg-box.h"

class SPDocument;
namespace Inkscape::Util { class Unit; }

namespace Inkscape::UI::Toolbar::PageInput {

enum class Field { Margin, Bleed };
enum class Result { Invalid, Unchanged, Changed };

/// Return the two positive page dimensions in desktop pixels.
std::optional<Geom::Point> parseSize(std::string const &input, Util::Unit const &display);

/// Validate the whole edit before enabling pages or recording a single undo step.
Result apply(SPDocument &document, Field field, std::string const &text);
Result applyMarginSide(SPDocument &document, BoxSide side, double display_value);

} // namespace Inkscape::UI::Toolbar::PageInput
#endif

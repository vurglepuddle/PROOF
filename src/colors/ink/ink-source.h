// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_COLORS_INK_SOURCE_H
#define INKSCAPE_COLORS_INK_SOURCE_H

#include "ink-table.h"
#include "colors/color.h"
#include <map>

namespace Inkscape::Colors::CMS { class Profile; }
namespace Inkscape::Ink::Detail {

// The editor and the output checks must agree before two names become one.
bool valid_ink_name(std::string_view name);
bool conflicting_definitions(std::span<Definition const> definitions);

// Main-thread scratch space only. A profile can be several MB.
struct Sources {
    std::map<std::shared_ptr<Colors::CMS::Profile>, ProfileRef> profiles;
    ProfileRef freeze(std::shared_ptr<Colors::CMS::Profile> const &profile);
    std::optional<AlternateColour> components(Colors::Color const &colour);
};

std::optional<double> number(char const *text);
std::optional<Colors::Color> original(SPDocument const &doc, std::string const &text);

} // namespace Inkscape::Ink::Detail
#endif

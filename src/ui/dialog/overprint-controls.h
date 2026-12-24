// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

class SPItem;

namespace Inkscape::UI::Dialog {

struct PrintSelection {
    std::vector<SPItem *> items;
    // Half-open layout character range of the single text being edited.
    std::optional<std::pair<int, int>> range;
};

struct PrintControl {
    bool enabled = false;
    bool active = false;
    bool mixed = false;
    std::string warning;
};

PrintControl overprint_control(PrintSelection const &, bool stroke);
bool set_overprint(PrintSelection const &, bool stroke, bool active);

} // namespace Inkscape::UI::Dialog

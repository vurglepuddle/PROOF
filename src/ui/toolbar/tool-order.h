// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_TOOLBAR_TOOL_ORDER_H
#define INKSCAPE_UI_TOOLBAR_TOOL_ORDER_H

#include <string>
#include <vector>

namespace Inkscape::UI::Toolbar::ToolOrder {

inline constexpr char PATH[] = "/toolbox/tools/order";

struct Tool {
    std::string id; ///< Exact win.tool-switch target, independent of translation and visibility.
    std::string icon;
};

using Order = std::vector<std::string>;

/// The active toolbar resource in its original order. Empty for an unsupported layout.
std::vector<Tool> catalog();
/// Ignore a saved order for a different set of tools. Reading never changes the profile.
Order read(Order const &defaults);
/// Accept only a full permutation, including hidden tools. The original order resets the preference.
bool write(Order const &defaults, Order const &next);

} // namespace Inkscape::UI::Toolbar::ToolOrder

#endif

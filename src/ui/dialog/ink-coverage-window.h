// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <optional>

class SPDesktop;

namespace Inkscape::UI::Dialog {

// A supplied limit comes from Print Preflight and applies to this view only.
void show_ink_coverage(SPDesktop &desktop, std::optional<unsigned> limit = {});

} // namespace Inkscape::UI::Dialog

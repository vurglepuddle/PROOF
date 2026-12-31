// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

class SPGroup;

namespace Inkscape {

// Imported Illustrator group intent. All consumers use the same decision
// after updating the children. Never inspect SPObjects on a drawing worker.
enum class KnockoutMode { Ordinary, SimpleFills, Unsupported };
KnockoutMode knockout_mode(SPGroup const &group);

} // namespace Inkscape

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UTIL_DISPLAY_UNITS_H
#define INKSCAPE_UTIL_DISPLAY_UNITS_H

#include "preferences.h"
#include "util/units.h"

namespace Inkscape::Util::DisplayUnits {

inline constexpr char GENERAL[] = "/options/units/general";
inline constexpr char STROKE[] = "/options/units/stroke";
inline constexpr char TYPE[] = "/options/font/unitType";

inline Unit const *preferred(char const *path)
{
    auto const abbr = Preferences::get()->getString(path);
    if (abbr.empty()) return nullptr;
    auto const unit = UnitTable::get().getUnit(abbr);
    // The lookup uses only the first two characters. Reject stale or malformed values.
    return unit->abbr == abbr && unit->type == UNIT_TYPE_LINEAR && unit->svgUnit() > 0 ? unit : nullptr;
}

// Only for documents without a supplied or inferred display unit.
inline Unit const *general()
{
    if (auto unit = preferred(GENERAL)) return unit;
    return UnitTable::get().getUnit("px");
}

// An explicit choice in a stroke control takes precedence over this default.
inline Unit const *stroke(Unit const *document)
{
    if (auto unit = preferred(STROKE)) return unit;
    return document ? document : general();
}

} // namespace Inkscape::Util::DisplayUnits

#endif // INKSCAPE_UTIL_DISPLAY_UNITS_H

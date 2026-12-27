// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_SPOT_INK_NAME_H
#define INKSCAPE_SPOT_INK_NAME_H

#include "spot-ink.h"

namespace Inkscape::SpotInk {

// Only the name editor can explicitly combine two definitions.
// Importers preserve the names in their source.
enum class NameUse {
    Free,       ///< A plate of its own, or the name it has already.
    Blank,      ///< Nothing to see in it.
    Invalid,    ///< Invalid UTF-8 or a control byte.
    EveryPlate, ///< "All" prints on every plate. "[Registration]" would only look as if it did.
    NoPlate,    ///< "None".
    Process,    ///< The Cyan, Magenta, Yellow or Black plate.
    Same,       ///< The plate of another ink with the same definition.
    Conflict,   ///< The plate of another ink with a different definition.
    PlateRecord, ///< The edit would split or combine a separate plate definition.
    Fixed,      ///< This ink is Registration. Under any other name it would leave the other plates.
};
NameUse name_use(SPDocument *doc, Ink const &ink, std::string const &new_name);
/// The same for a swatch that is to become a spot ink.
NameUse name_use(SPDocument *doc, XML::Node const *swatch, std::string const &name);

/// Can a document swatch edit this ink without leaving another definition under the same plate name?
/// A conflicting stop needs repair even when there is no separate plate record.
bool can_edit_definition(SPDocument *doc, Ink const &ink, bool *conflicting_stop = nullptr);
/// Apply a full-strength edit in the original space without rounding other channels.
int edit_definition(SPDocument *doc, Ink const &ink, Colors::Color const &new_alternate,
                    bool *conflicting_stop = nullptr);

/// A separate record under this name would be left inconsistent by recolouring.
bool plate_blocks_recolour(SPDocument *doc, Ink const &ink);

/// Explicitly combine compatible inks. An ordinary rename never does this.
/// Returns the number of changed nodes, or zero if the names cannot be combined.
int join(SPDocument *doc, Ink const &ink, std::string const &name);

} // namespace Inkscape::SpotInk

#endif

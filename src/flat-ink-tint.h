// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_FLAT_INK_TINT_H
#define INKSCAPE_FLAT_INK_TINT_H

#include "spot-ink.h"

class SPGradient;
class SPItem;

namespace Inkscape::FlatInkTint {

enum class Result { Changed, Unchanged, Stale, Conflict, Unsupported };

/// Read a shape's own solid spot fill (true) or stroke (false), if it still uses expected.
/// Panel refreshes during a drag. Keep this check local and check for document-wide
/// ink name conflicts in apply() before changing the paint.
std::optional<SpotInk::Ink> inspect(SPItem *item, bool fill, SPGradient *expected);

/// Relink only this paint to a tint in [0, 1]. The caller guards the selection and
/// lifetime of item and expected, then records one undo step only for Changed.
Result apply(SPItem *item, bool fill, SPGradient *expected, SpotInk::Ink const &before, double tint);

} // namespace Inkscape::FlatInkTint

#endif

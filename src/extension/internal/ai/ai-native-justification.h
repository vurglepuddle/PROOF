// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_AI_NATIVE_JUSTIFICATION_H
#define INKSCAPE_AI_NATIVE_JUSTIFICATION_H

class SPText;

namespace Inkscape::Extension::Internal::AiNative {

/// Measure in the line's own coordinates, excluding its end indent and final tracking.
/// Only lines stretched on native import have this. Leave ordinary SVG spacing alone.
inline constexpr char const *JUSTIFIED_WIDTH_ATTRIBUTE = "proof:justified-width";

/// Called on text insertion and deletion, in the same Undo operation.
/// The text must already be laid out. True asks the caller to lay it out again.
bool refit_justified_lines(SPText &text);

} // namespace Inkscape::Extension::Internal::AiNative

#endif

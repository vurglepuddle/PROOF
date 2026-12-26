// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_EXTENSION_INTERNAL_PDFINPUT_AI_PICTURE_INTERPOLATION_H
#define SEEN_EXTENSION_INTERNAL_PDFINPUT_AI_PICTURE_INTERPOLATION_H

class PDFDoc;

namespace Inkscape::Extension::Internal {
namespace AiNative { struct Document; }

/// Recover the uniform rendering hint of a PROOF-written picture page before comparing the art.
bool proof_nearest_process_pictures(PDFDoc &pdf, AiNative::Document const &art);

} // namespace Inkscape::Extension::Internal

#endif

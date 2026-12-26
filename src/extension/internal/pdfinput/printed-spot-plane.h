// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PDFINPUT_PRINTED_SPOT_PLANE_H
#define INKSCAPE_PDFINPUT_PRINTED_SPOT_PLANE_H

#include <string>

class Stream;

namespace Inkscape::Extension::Internal {

/// Read the predicted 8-bit ink and coverage emitted by placed-pages.cpp.
/// The caller bounds the pixel count and verifies the plate. Only the native
/// matcher can request a Decode entry after validating its [0 tint] values.
bool read_printed_spot_planes(Stream *picture, Stream *mask, int width, int height,
                              std::string &colour, std::string &alpha, bool decoded_tint = false);

} // namespace Inkscape::Extension::Internal

#endif

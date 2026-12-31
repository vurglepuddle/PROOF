// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_PICTURE_CHANNELS_H
#define INKSCAPE_DISPLAY_PICTURE_CHANNELS_H

#include <cairo.h>
#include <string_view>

namespace Inkscape {

// A saved selection can look just like another printing ink. Neither is
// transparency unless the source specifically marks it as such.
enum class PictureChannels { Ordinary, Extra, OtherInks };

/// Inspect layout only, without allocating or decompressing a pixel plane.
PictureChannels tiff_channels(std::string_view bytes);
PictureChannels psd_channels(std::string_view bytes);

/// Keep the result on the preview when the original bytes are discarded.
inline cairo_user_data_key_t picture_channels_key;

} // namespace Inkscape

#endif

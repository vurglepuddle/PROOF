// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_GRAY_PROFILE_TIFF_H
#define INKSCAPE_DISPLAY_GRAY_PROFILE_TIFF_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Inkscape {

inline constexpr std::size_t MAX_GRAY_PROFILE_BYTES = 1024 * 1024;

/// A grey samples TIFF with the original, already validated one-channel ICC
/// profile. Ignore incomplete or inconsistent profile bytes without losing pixels.
std::optional<std::string> gray_profile_tiff(std::uint32_t width, std::uint32_t height, std::string_view colour,
                                             std::string_view alpha, std::string_view profile);

/// PDF grey or CMYK with two big-endian bytes per sample,
/// including any separate straight alpha plane. Bit c of inverted means
/// Decode [1 0] for colour channel c, never for alpha. Grey pictures can
/// carry the same already validated ICC profile as gray_profile_tiff.
std::optional<std::string> device16_tiff(std::uint32_t width, std::uint32_t height, std::string big_endian,
                                         unsigned channels, unsigned inverted, std::string alpha = {},
                                         std::string_view gray_profile = {});

} // namespace Inkscape

#endif

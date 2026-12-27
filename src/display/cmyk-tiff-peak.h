// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_CMYK_TIFF_PEAK_H
#define INKSCAPE_DISPLAY_CMYK_TIFF_PEAK_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace Inkscape {

inline constexpr std::size_t MAX_CMYK_TIFF_BYTES = 16u << 20;
inline constexpr std::size_t MAX_CMYK_TIFF_PIXELS = 16u << 20;
inline constexpr std::uint32_t MAX_CMYK_TIFF_DIMENSION = 32768;

/// Largest C+M+Y+K percentage of any single pixel in an opaque retained
/// CMYK TIFF from samples_tiff or device16_tiff. The caller verifies its
/// binding to the picture. Unsupported, oversized or corrupt data returns
/// no result, distinct from a verified all-paper picture (0%).
std::optional<double> cmyk_tiff_peak(std::string_view data, std::uint32_t expected_width,
                                     std::uint32_t expected_height);

} // namespace Inkscape

#endif

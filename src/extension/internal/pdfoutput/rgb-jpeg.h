// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef EXTENSION_INTERNAL_PDFOUTPUT_RGB_JPEG_H
#define EXTENSION_INTERNAL_PDFOUTPUT_RGB_JPEG_H

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Inkscape::Extension::Internal::PdfBuilder {

/// Baseline JPEG with full chroma resolution for tightly packed, opaque RGB8.
/// Quality is 60, 80 or 95. Keep the original if the encoder is unavailable
/// or the input or output exceeds its limits.
std::optional<std::vector<std::uint8_t>> encode_rgb_jpeg(std::span<std::uint8_t const> source,
                                                       int width, int height, int quality);

/// Same limits for a single 8-bit grayscale channel, with no color conversion.
std::optional<std::vector<std::uint8_t>> encode_gray_jpeg(std::span<std::uint8_t const> source,
                                                        int width, int height, int quality);

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif

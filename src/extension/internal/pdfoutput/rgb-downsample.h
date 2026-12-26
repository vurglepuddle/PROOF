// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef EXTENSION_INTERNAL_PDFOUTPUT_RGB_DOWNSAMPLE_H
#define EXTENSION_INTERNAL_PDFOUTPUT_RGB_DOWNSAMPLE_H

#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Inkscape::Extension::Internal::PdfBuilder {

struct RgbDownsample {
    int source_width, source_height;
    int width, height;
    auto operator<=>(RgbDownsample const &) const = default;
};

/// Reduce both dimensions by the same ratio only when the weakest fitted
/// resolution strictly exceeds the preset's threshold. Round both sizes up.
std::optional<RgbDownsample> plan_rgb_downsample(int width, int height, double ppi_min, int target_ppi);

/// Pre-decode eligibility only. The PNG decoder still checks CRCs and pixels.
bool plain_rgb_png(std::string_view data, RgbDownsample const &plan);

/// Opaque, tightly packed RGB8 source and result, in the same row order.
/// On failure keep the original full-resolution image.
std::optional<std::vector<std::uint8_t>> downsample_rgb8(std::span<std::uint8_t const> source,
                                                        RgbDownsample const &plan);

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif

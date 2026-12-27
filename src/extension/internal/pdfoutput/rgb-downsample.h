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

/// A placement can be measured before the linked or embedded PNG has been read.
/// The file's colour type selects its size. Monochrome is always full-size.
struct PngPlans {
    std::optional<RgbDownsample> rgb, gray;
    std::optional<RgbDownsample> mono = {};
    auto const &select(bool is_gray, bool one_bit = false) const
    {
        return is_gray ? (one_bit ? mono : gray) : rgb;
    }
};

/// Reduce both dimensions by the same ratio only when the weakest fitted
/// resolution strictly exceeds the preset's threshold. Round both sizes up.
std::optional<RgbDownsample> plan_rgb_downsample(int width, int height, double ppi_min, int target_ppi);

/// Used to select a plan only. Eligibility still requires the complete PNG checks.
bool gray_png_header(std::string_view data);
bool mono_png_header(std::string_view data);

/// Pre-decode eligibility only. The PNG decoder still checks CRCs and pixels.
bool plain_rgb_png(std::string_view data, RgbDownsample const &plan);
bool plain_gray_png(std::string_view data, RgbDownsample const &plan);
bool plain_mono_png(std::string_view data, RgbDownsample const &plan);

/// Repack libpng's expanded black and white samples with byte-aligned PDF rows.
std::optional<std::vector<std::uint8_t>> pack_mono_png(std::span<std::uint8_t const> samples,
                                                     RgbDownsample const &plan);

/// Opaque, tightly packed RGB8 or Gray8 source and result, in the same row order.
/// On failure keep the original full-resolution image.
std::optional<std::vector<std::uint8_t>> downsample_rgb8(std::span<std::uint8_t const> source,
                                                        RgbDownsample const &plan);
std::optional<std::vector<std::uint8_t>> downsample_gray8(std::span<std::uint8_t const> source,
                                                         RgbDownsample const &plan);

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif

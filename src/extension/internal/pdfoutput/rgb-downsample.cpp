// SPDX-License-Identifier: GPL-2.0-or-later
#include "rgb-downsample.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>

namespace Inkscape::Extension::Internal::PdfBuilder {
namespace {

constexpr int MAX_SIDE = 65536;
constexpr int MAX_PIXELS = 16 * 1024 * 1024;
constexpr int MAX_ROW_BYTES = 12 * 1024 * 1024;

bool allowed_size(int w, int h)
{
    return w > 0 && h > 0 && w <= MAX_SIDE && h <= MAX_SIDE && w <= MAX_PIXELS / h;
}

double catmull_rom(double x)
{
    if (x < 1) return 1 + x * x * (1.5 * x - 2.5);
    if (x < 2) return -0.5 * (x - 1) * (2 - x) * (2 - x);
    return 0;
}

struct Kernel {
    int first;
    int count;
    int offset;
    int total;
};

struct Axis {
    std::vector<Kernel> kernels;
    std::vector<int> weights;

    Axis(int source, int output)
    {
        kernels.reserve(output);
        weights.reserve(4 * source + output);
        for (int i = 0; i < output; ++i) {
            // In units of 1/(2*output) source pixels the centre and the
            // widened radius are integers. Mirrored distances match exactly.
            auto const centre = (2LL * i + 1) * source - output;
            int const radius = 4 * source;
            auto const step = 2LL * output;
            int const first = centre < radius ? 0 : int((centre - radius) / step) + 1;
            int const end = std::min(source, int((centre + radius + step - 1) / step));
            int const count = end - first;
            Kernel kernel{first, count, int(weights.size()), 0};

            // Truncate the support at the image edge. Normalize by the actual
            // weight totals after both passes. Since |k| <= 1, the absolute
            // sum on each axis is at most 2^27 and 255 * 2^54 fits in int64.
            int const scale = (1 << 27) / count;
            for (int j = first; j < end; ++j) {
                auto const distance = std::abs(j * step - centre) / (2.0 * source);
                int const weight = int(std::lround(scale * catmull_rom(distance)));
                weights.push_back(weight);
                kernel.total += weight;
            }
            kernels.push_back(kernel);
        }
    }
};

template <int channels>
void filter_row(Axis const &axis, std::uint8_t const *source, std::int64_t *out)
{
    for (auto const &k : axis.kernels) {
        std::array<std::int64_t, channels> sums{};
        auto pixel = source + channels * k.first;
        for (int i = 0; i < k.count; ++i) {
            std::int64_t const weight = axis.weights[k.offset + i];
            for (int c = 0; c < channels; ++c) sums[c] += weight * *pixel++;
        }
        for (auto value : sums) *out++ = value;
    }
}

} // namespace

std::optional<RgbDownsample> plan_rgb_downsample(int width, int height, double ppi_min, int target_ppi)
{
    if ((target_ppi != 96 && target_ppi != 150 && target_ppi != 300) ||
        !std::isfinite(ppi_min) || ppi_min <= 1.5 * target_ppi || !allowed_size(width, height)) return {};
    auto const reduced = [&](int side) {
        // A fitted rectangle can accumulate a few ulps across viewBox,
        // pixel spacing and PPI conversions. An exact 100 x 50 target
        // must not become 101 x 51. Round real fractional sizes upward.
        double const pixels = double(side) * target_ppi / ppi_min;
        double const error = 8 * std::numeric_limits<double>::epsilon() * pixels;
        return std::max(1, int(std::ceil(pixels - error)));
    };
    RgbDownsample result{width, height, reduced(width), reduced(height)};
    if (result.width == width && result.height == height) return {};
    return result;
}

bool gray_png_header(std::string_view data)
{
    return data.size() > 25 && data.starts_with("\x89PNG\r\n\x1a\n") && data.substr(12, 4) == "IHDR" &&
           data[25] == 0;
}

bool mono_png_header(std::string_view data)
{
    return gray_png_header(data) && data[24] == 1;
}

static bool plain_png(std::string_view data, RgbDownsample const &plan, int colour_type, int depth = 8)
{
    if (!allowed_size(plan.source_width, plan.source_height) || data.size() > 64 * 1024 * 1024 ||
        !data.starts_with("\x89PNG\r\n\x1a\n")) return false;
    data.remove_prefix(8);

    auto const word = [](std::string_view bytes) {
        std::uint32_t n = 0;
        for (unsigned char c : bytes.substr(0, 4)) n = (n << 8) | c;
        return n;
    };
    bool pixels = false, after_pixels = false, physical = false, time = false;
    for (int i = 0; i < 16384 && data.size() >= 12; ++i) {
        auto const size = word(data);
        if (size > data.size() - 12) return false;
        auto const type = data.substr(4, 4);
        auto const body = data.substr(8, size);
        data.remove_prefix(size + 12);
        if (i == 0) {
            // Only non-interlaced, opaque gray or RGB with standard compression and filters.
            if (type != "IHDR" || size != 13 || word(body) != std::uint32_t(plan.source_width) ||
                word(body.substr(4)) != std::uint32_t(plan.source_height) ||
                body[8] != depth || body[9] != colour_type || body[10] || body[11] || body[12]) return false;
        } else if (type == "IDAT") {
            if (!size || after_pixels) return false;
            pixels = true;
        } else if (type == "IEND") {
            return pixels && size == 0 && data.empty();
        } else {
            // Allow only metadata which cannot affect the picture's samples.
            if (pixels) after_pixels = true;
            if (type == "pHYs" && !pixels && !physical && size == 9) physical = true;
            else if (type == "tIME" && !time && size == 7) time = true;
            else if (type != "tEXt" || size < 2) return false;
        }
    }
    return false;
}

bool plain_rgb_png(std::string_view data, RgbDownsample const &plan)
{
    return plain_png(data, plan, 2);
}

bool plain_gray_png(std::string_view data, RgbDownsample const &plan)
{
    return plain_png(data, plan, 0);
}

bool plain_mono_png(std::string_view data, RgbDownsample const &plan)
{
    return plan.width == plan.source_width && plan.height == plan.source_height && plain_png(data, plan, 0, 1);
}

std::optional<std::vector<std::uint8_t>> pack_mono_png(std::span<std::uint8_t const> samples,
                                                     RgbDownsample const &plan)
try {
    auto const [sw, sh, w, h] = plan;
    if (!allowed_size(w, h) || w != sw || h != sh || samples.size() != std::size_t(w) * h) return {};
    auto const stride = (std::size_t(w) + 7) / 8;
    std::vector<std::uint8_t> packed(stride * h);
    for (int y = 0; y < h; ++y) {
        auto const row = samples.subspan(std::size_t(y) * w, w);
        auto *dst = packed.data() + y * stride;
        for (int x = 0; x < w; ++x) {
            // DeviceGray and a grayscale PNG agree on black (0) and white (1).
            // The first sample is the high bit. Unused bits stay zero in each row.
            if (row[x] == 255) dst[x / 8] |= std::uint8_t(0x80u >> (x % 8));
            else if (row[x] != 0) return {};
        }
    }
    return packed;
} catch (std::bad_alloc const &) {
    return {};
}

template <int channels>
static std::optional<std::vector<std::uint8_t>> downsample(std::span<std::uint8_t const> source,
                                                          RgbDownsample const &plan)
try {
    auto const [sw, sh, w, h] = plan;
    if (!allowed_size(sw, sh) || w <= 0 || w > sw || h <= 0 || h > sh || (w == sw && h == sh) ||
        source.size() != std::size_t(sw * sh * channels)) return {};

    // The next output row can only move forward in the source. Keep just
    // one vertical kernel's worth of filtered rows, never a full-size copy.
    int const rows = std::min(sh, (4 * sh + h - 1) / h);
    int const stride = channels * w;
    if (rows + 1 > MAX_ROW_BYTES / int(sizeof(std::int64_t)) / stride) return {};
    Axis const x(sw, w), y(sh, h);
    std::vector<std::int64_t> ring(rows * stride), sum(stride);
    std::vector<std::uint8_t> result(stride * h);
    auto out = result.begin();
    int next = 0;
    for (auto const &v : y.kernels) {
        std::fill(sum.begin(), sum.end(), 0);
        for (int i = 0; i < v.count; ++i) {
            int const row = v.first + i;
            auto const line = ring.data() + (row % rows) * stride;
            if (row >= next) {
                filter_row<channels>(x, source.data() + channels * sw * row, line);
                next = row + 1;
            }
            auto const weight = y.weights[v.offset + i];
            for (int j = 0; j < stride; ++j) sum[j] += weight * line[j];
        }
        int j = 0;
        for (auto const &u : x.kernels) {
            auto const divisor = std::int64_t(u.total) * v.total;
            if (divisor <= 0) return {};
            for (int c = 0; c < channels; ++c) {
                auto const rounded = (sum[j++] + divisor / 2) / divisor;
                *out++ = std::uint8_t(std::clamp<std::int64_t>(rounded, 0, 255));
            }
        }
    }
    return result;
} catch (std::bad_alloc const &) {
    return {};
}

std::optional<std::vector<std::uint8_t>> downsample_rgb8(std::span<std::uint8_t const> source,
                                                        RgbDownsample const &plan)
{
    return downsample<3>(source, plan);
}

std::optional<std::vector<std::uint8_t>> downsample_gray8(std::span<std::uint8_t const> source,
                                                         RgbDownsample const &plan)
{
    return downsample<1>(source, plan);
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

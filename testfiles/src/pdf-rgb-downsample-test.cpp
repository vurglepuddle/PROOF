// SPDX-License-Identifier: GPL-2.0-or-later
#include "config.h"
#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <string>

#include "extension/internal/pdfoutput/rgb-downsample.h"
#include "extension/internal/pdfoutput/rgb-jpeg.h"

namespace {

using namespace Inkscape::Extension::Internal::PdfBuilder;
using namespace std::string_literals;
using Bytes = std::vector<std::uint8_t>;

TEST(PdfRgbDownsample, StrictThresholdAndRoundedUpDimensions)
{
    for (int target : {96, 150, 300}) {
        double const threshold = 1.5 * target;
        EXPECT_FALSE(plan_rgb_downsample(300, 150, threshold, target));
        EXPECT_FALSE(plan_rgb_downsample(300, 150, target / 2., target));
        auto plan = plan_rgb_downsample(300, 150, std::nextafter(threshold, 1000.), target);
        ASSERT_TRUE(plan);
        EXPECT_EQ(*plan, (RgbDownsample{300, 150, 200, 100}));
    }
    EXPECT_EQ(plan_rgb_downsample(300, 150, std::nextafter(900., 0.), 300),
              (RgbDownsample{300, 150, 100, 50}));
    EXPECT_EQ(plan_rgb_downsample(300, 150, std::nextafter(450., 0.), 96),
              (RgbDownsample{300, 150, 64, 32}));
    EXPECT_EQ(plan_rgb_downsample(300, 150, 899.9999, 300), (RgbDownsample{300, 150, 101, 51}));
    auto plan = plan_rgb_downsample(17, 13, 781, 300);
    ASSERT_TRUE(plan);
    EXPECT_EQ(*plan, (RgbDownsample{17, 13, 7, 5}));
    EXPECT_FALSE(plan_rgb_downsample(1, 1, 2000, 300));
}

TEST(PdfRgbDownsample, LimitsAndMismatchesKeepTheOriginal)
{
    EXPECT_FALSE(plan_rgb_downsample(100, 50, 600, 200));
    EXPECT_FALSE(plan_rgb_downsample(100, 50, std::numeric_limits<double>::quiet_NaN(), 300));
    EXPECT_FALSE(plan_rgb_downsample(100, 50, std::numeric_limits<double>::infinity(), 300));
    EXPECT_FALSE(plan_rgb_downsample(0, 50, 600, 300));
    EXPECT_FALSE(plan_rgb_downsample(65537, 5, 600, 300));
    EXPECT_FALSE(plan_rgb_downsample(4096, 4097, 600, 300));
    EXPECT_TRUE(plan_rgb_downsample(4096, 4096, 600, 300));
    EXPECT_TRUE(plan_rgb_downsample(65536, 256, 600, 300));
    Bytes const source(12, 42);
    EXPECT_FALSE(downsample_rgb8(source, {2, 2, 2, 2}));
    EXPECT_FALSE(downsample_rgb8(source, {2, 2, 3, 1}));
    EXPECT_FALSE(downsample_rgb8(source, {2, 2, 1, 0}));
    EXPECT_FALSE(downsample_rgb8(source, {1, 2, 1, 1}));
    EXPECT_FALSE(downsample_rgb8(source, {3, 2, 1, 1}));
    EXPECT_FALSE(downsample_rgb8(source, {std::numeric_limits<int>::max(), 2, 1, 1}));
}

// Two RGB pixels in one uncompressed DEFLATE block.
auto const png = "\x89PNG\r\n\x1a\n"
                 "\0\0\0\x0dIHDR\0\0\0\x02\0\0\0\x01\x08\x02\0\0\0\x7b\x40\xe8\xdd"
                 "\0\0\0\x12IDAT\x78\x01\x01\x07\0\xf8\xff\0\0\x7f\xff\xff\0\x7f\x09\xfa\x02\xfd\x03\x5f\x2e\x49"
                 "\0\0\0\0IEND\xae\x42\x60\x82"s;
constexpr RgbDownsample png_plan{2, 1, 1, 1};

// One 8-bit gray row, black then white, with no ancillary chunks.
auto const gray_png = "\x89PNG\r\n\x1a\n"
                      "\0\0\0\x0dIHDR\0\0\0\x02\0\0\0\x01\x08\0\0\0\0\xd1\x49\x20\x56"
                      "\0\0\0\x0eIDAT\x78\x01\x01\x03\0\xfc\xff\0\0\xff\x01\x02\x01\0\xb7\x01\x2e\xf7"
                      "\0\0\0\0IEND\xae\x42\x60\x82"s;

TEST(PdfGrayDownsample, OnlyPlainOpaqueGray8WithMatchingDimensions)
{
    EXPECT_TRUE(gray_png_header(gray_png));
    EXPECT_FALSE(gray_png_header(png));
    EXPECT_TRUE(plain_gray_png(gray_png, png_plan));
    EXPECT_FALSE(plain_gray_png(png, png_plan));
    EXPECT_FALSE(plain_rgb_png(gray_png, png_plan));
    EXPECT_FALSE(plain_gray_png(gray_png, {2, 2, 1, 1}));
    for (int bits : {1, 2, 4, 16}) {
        auto changed = gray_png;
        changed[24] = char(bits);
        EXPECT_FALSE(plain_gray_png(changed, png_plan)) << bits;
    }
    for (int type : {2, 3, 4, 6}) {
        auto changed = gray_png;
        changed[25] = char(type);
        EXPECT_FALSE(plain_gray_png(changed, png_plan)) << type;
    }
    auto interlaced = gray_png;
    interlaced[28] = 1;
    EXPECT_FALSE(plain_gray_png(interlaced, png_plan));
    auto annotated = gray_png;
    annotated.insert(33, "\0\0\0\x03tEXtK\0V\xc8\x27\x95\xb8"s);
    EXPECT_TRUE(plain_gray_png(annotated, png_plan));
    for (auto tag : {"iCCP", "cHRM", "sRGB", "gAMA", "tRNS", "PLTE", "eXIf", "acTL", "sBIT"}) {
        auto changed = annotated;
        changed.replace(37, 4, tag);
        EXPECT_FALSE(plain_gray_png(changed, png_plan)) << tag;
    }
    for (std::size_t n = 0; n < gray_png.size(); ++n) {
        EXPECT_FALSE(plain_gray_png(std::string_view(gray_png).substr(0, n), png_plan)) << n;
    }
}

TEST(PdfGrayDownsample, MonoRestartsEachRowAndRefusesPartialSamples)
{
    RgbDownsample const size{9, 2, 9, 2};
    Bytes raw{255, 0, 0, 0, 0, 0, 0, 255, 255, 0, 255, 0, 0, 0, 0, 0, 0, 0};
    auto bits = pack_mono_png(raw, size);
    ASSERT_TRUE(bits);
    EXPECT_EQ(*bits, (Bytes{0x81, 0x80, 0x40, 0x00}));
    EXPECT_FALSE(pack_mono_png(raw, {9, 2, 8, 2}));
    EXPECT_FALSE(pack_mono_png({}, {0, 0, 0, 0}));
    raw[0] = 254;
    EXPECT_FALSE(pack_mono_png(raw, size));
    raw[0] = 0;
    raw.pop_back();
    EXPECT_FALSE(pack_mono_png(raw, size));
}

TEST(PdfGrayDownsample, MonoRequiresDirectOneBitGrayAtFullSize)
{
    // One row, a black pixel and a white one.
    auto const mono = "\x89PNG\r\n\x1a\n"
                      "\0\0\0\x0dIHDR\0\0\0\x02\0\0\0\x01\x01\0\0\0\0\xdc\x59\x42\x27"
                      "\0\0\0\x0aIDAT\x78\x9c\x63\x70\0\0\0\x42\0\x41\x29\x37\xf4\xef"
                      "\0\0\0\0IEND\xae\x42\x60\x82"s;
    RgbDownsample const size{2, 1, 2, 1};
    EXPECT_TRUE(mono_png_header(mono));
    EXPECT_TRUE(plain_mono_png(mono, size));
    EXPECT_FALSE(plain_mono_png(mono, {2, 1, 1, 1}));
    EXPECT_FALSE(plain_mono_png(gray_png, size));
    EXPECT_FALSE(mono_png_header(gray_png));
    for (std::size_t n = 0; n < mono.size(); ++n) {
        if (n <= 25) {
            EXPECT_FALSE(mono_png_header(std::string_view(mono).substr(0, n)));
        }
        EXPECT_FALSE(plain_mono_png(std::string_view(mono).substr(0, n), size)) << n;
    }
    for (auto tag : {"iCCP", "sRGB", "gAMA", "tRNS", "PLTE", "eXIf", "acTL", "sBIT"}) {
        auto tagged = mono;
        tagged.insert(33, "\0\0\0\x03tEXtK\0V\xc8\x27\x95\xb8"s);
        tagged.replace(37, 4, tag);
        EXPECT_FALSE(plain_mono_png(tagged, size)) << tag;
    }
}

TEST(PdfGrayDownsample, IndependentPlacementSizesAndJpeg)
{
    PngPlans plans{plan_rgb_downsample(300, 150, 600, 150), plan_rgb_downsample(300, 150, 600, 300)};
    EXPECT_EQ(plans.select(gray_png_header(gray_png)), (RgbDownsample{300, 150, 150, 75}));
    EXPECT_EQ(plans.select(gray_png_header(png)), (RgbDownsample{300, 150, 75, 38}));
    plans.rgb = RgbDownsample{300, 150, 300, 150}; // Full-size RGB JPEG.
    plans.gray = plan_rgb_downsample(300, 150, 450, 300);
    EXPECT_FALSE(plans.select(gray_png_header(gray_png)));
    EXPECT_TRUE(plans.select(gray_png_header(png)));
    plans.rgb.reset();
    plans.gray = plan_rgb_downsample(300, 150, 450, 96);
    EXPECT_FALSE(plans.select(gray_png_header(png)));
    EXPECT_TRUE(plans.select(gray_png_header(gray_png)));
    plans.gray = RgbDownsample{300, 150, 300, 150}; // Full-size grayscale JPEG.
    EXPECT_FALSE(plans.select(gray_png_header(png)));
    EXPECT_EQ(plans.select(gray_png_header(gray_png)), plans.gray);
}

TEST(PdfGrayDownsample, OneChannelMatchesBicubicRgbAndRejectsWrongLayouts)
{
    Bytes gray, rgb;
    for (int i = 0; i < 17 * 13; ++i) {
        auto const value = std::uint8_t(37 * i + 13 * i * i);
        gray.push_back(value);
        rgb.insert(rgb.end(), {0, value, 255});
    }
    RgbDownsample const size{17, 13, 7, 5};
    auto const reduced = downsample_gray8(gray, size);
    auto const reference = downsample_rgb8(rgb, size);
    ASSERT_TRUE(reduced && reference);
    ASSERT_EQ(reduced->size(), 7u * 5);
    ASSERT_EQ(reference->size(), 3 * reduced->size());
    for (std::size_t i = 0; i < reduced->size(); ++i) {
        EXPECT_EQ((*reduced)[i], (*reference)[3 * i + 1]) << i;
    }
    EXPECT_FALSE(downsample_gray8(rgb, size));
    EXPECT_FALSE(downsample_rgb8(gray, size));
    EXPECT_FALSE(downsample_gray8(gray, {17, 13, 17, 13}));
    EXPECT_FALSE(downsample_gray8(gray, {17, 13, 18, 5}));
    gray.pop_back();
    EXPECT_FALSE(downsample_gray8(gray, size));
}

TEST(PdfRgbDownsample, OnlyPlainOpaqueUntaggedPngWithMatchingDimensions)
{
    EXPECT_TRUE(plain_rgb_png(png, png_plan));
    EXPECT_FALSE(plain_rgb_png(png, {3, 1, 1, 1}));
    EXPECT_FALSE(plain_rgb_png(png, {2, 2, 1, 1}));
    auto annotated = png;
    annotated.insert(33, "\0\0\0\x09pHYs\0\0\x0e\xc4\0\0\x0e\xc4\x01\x95\x2b\x0e\x1b"
                         "\0\0\0\x03tEXtK\0V\xc8\x27\x95\xb8"s);
    annotated.insert(annotated.size() - 12, "\0\0\0\x07tIME\x07\xea\x0b\x01\x01\x02\x03\x1e\x9a\x9d\x3f"s);
    ASSERT_TRUE(plain_rgb_png(annotated, png_plan));
    for (auto type : {"iCCP", "gAMA", "sRGB", "cHRM", "eXIf", "tRNS", "acTL", "fcTL", "zzZZ"}) {
        auto changed = annotated;
        changed.replace(changed.find("tEXt"), 4, type);
        EXPECT_FALSE(plain_rgb_png(changed, png_plan)) << type;
    }
    for (int offset : {0, 24, 25, 26, 27, 28}) {
        auto changed = png;
        changed[offset] ^= 4;
        EXPECT_FALSE(plain_rgb_png(changed, png_plan)) << offset;
    }
}

TEST(PdfRgbDownsample, RequiresBoundedCompletePngChunks)
{
    for (std::size_t n = 0; n < png.size(); ++n) {
        EXPECT_FALSE(plain_rgb_png(std::string_view(png).substr(0, n), png_plan)) << n;
    }
    EXPECT_FALSE(plain_rgb_png(png + "extra", png_plan));
    auto no_data = png.substr(0, 33) + png.substr(png.size() - 12);
    EXPECT_FALSE(plain_rgb_png(no_data, png_plan));
    auto huge = png;
    huge.replace(33, 4, 4, '\xff');
    EXPECT_FALSE(plain_rgb_png(huge, png_plan));
    auto split = png;
    split.insert(split.size() - 12, "\0\0\0\x03tEXtK\0V\xc8\x27\x95\xb8"s + png.substr(33, png.size() - 45));
    EXPECT_FALSE(plain_rgb_png(split, png_plan));
}

TEST(PdfRgbDownsample, ConstantChannelsAndRoundHalfUp)
{
    Bytes constant;
    for (int i = 0; i < 23 * 19; ++i) constant.insert(constant.end(), {0, 83, 255});
    auto const reduced = downsample_rgb8(constant, {23, 19, 11, 9});
    ASSERT_TRUE(reduced);
    EXPECT_EQ(*reduced, Bytes(constant.begin(), constant.begin() + 11 * 9 * 3));
    Bytes const pair{0, 20, 153, 255, 21, 152};
    auto const one = downsample_rgb8(pair, {1, 2, 1, 1});
    ASSERT_TRUE(one);
    EXPECT_EQ(*one, (Bytes{128, 21, 153}));
}

TEST(PdfRgbDownsample, RenormalizesOuterTapsAndClampsOvershoot)
{
    Bytes strip;
    for (int i = 0; i < 8; ++i) strip.insert(strip.end(), {0, 255, 0});
    strip[0] = 255;
    strip[1] = 0;
    strip.back() = 255;
    auto const reduced = downsample_rgb8(strip, {8, 1, 4, 1});
    ASSERT_TRUE(reduced);
    // The leftmost kernel is proportional to 111, 111, 29, -9, -3.
    // The second has a negative contribution from the outside pixel.
    EXPECT_EQ(*reduced, (Bytes{118, 137, 0, 0, 255, 0, 0, 255, 0, 0, 255, 118}));
}

TEST(PdfRgbDownsample, AntialiasesAnOddFactorCheckerboard)
{
    // A fixed four-tap cubic would land exactly on a black or white pixel.
    Bytes board;
    for (int i = 0; i < 165 * 105; ++i) board.insert(board.end(), 3, i % 2 ? 255 : 0);
    auto const reduced = downsample_rgb8(board, {165, 105, 11, 7});
    ASSERT_TRUE(reduced);
    ASSERT_EQ(reduced->size(), 11u * 7 * 3);
    for (auto sample : *reduced) EXPECT_NEAR(int(sample), 127.5, 1.5);
}

TEST(PdfRgbDownsample, UnevenReductionIsSymmetricAcrossBothAxes)
{
    Bytes source(17 * 13 * 3), mirrored(source.size()), transposed(source.size());
    for (int y = 0; y < 13; ++y) {
        for (int x = 0; x < 17; ++x) {
            for (int c = 0; c < 3; ++c) {
                auto const pixel = std::uint8_t(37 * x + 13 * y * y + c * 61);
                source[3 * (y * 17 + x) + c] = pixel;
                mirrored[3 * (y * 17 + 16 - x) + c] = pixel;
                transposed[3 * (x * 13 + y) + c] = pixel;
            }
        }
    }
    auto const normal = downsample_rgb8(source, {17, 13, 7, 5});
    auto const flip = downsample_rgb8(mirrored, {17, 13, 7, 5});
    auto const swap = downsample_rgb8(transposed, {13, 17, 5, 7});
    ASSERT_TRUE(normal && flip && swap);
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 7; ++x) {
            for (int c = 0; c < 3; ++c) {
                auto const sample = (*normal)[3 * (y * 7 + x) + c];
                EXPECT_EQ(sample, (*flip)[3 * (y * 7 + 6 - x) + c]);
                EXPECT_EQ(sample, (*swap)[3 * (x * 5 + y) + c]);
            }
        }
    }
}

TEST(PdfRgbJpeg, RejectsUnsupportedQualityDimensionsAndByteCounts)
{
    Bytes const source(12, 42);
    for (int quality : {-1, 0, 59, 61, 79, 81, 94, 96, 100}) {
        EXPECT_FALSE(encode_rgb_jpeg(source, 2, 2, quality)) << quality;
    }
    EXPECT_FALSE(encode_rgb_jpeg({}, 0, 1, 80));
    EXPECT_FALSE(encode_rgb_jpeg(source, -2, -2, 80));
    EXPECT_FALSE(encode_rgb_jpeg(source, 1, 1, 80));
    EXPECT_FALSE(encode_rgb_jpeg(source, 2, 3, 80));
    EXPECT_FALSE(encode_rgb_jpeg(source, std::numeric_limits<int>::max(), 2, 80));
    EXPECT_FALSE(encode_rgb_jpeg(source, 4096, 4097, 80));
    Bytes const wide(65536 * 3, 42);
    EXPECT_FALSE(encode_rgb_jpeg(wide, 65536, 1, 80));
    EXPECT_FALSE(encode_rgb_jpeg(wide, 1, 65536, 80));
}

TEST(PdfGrayJpeg, RefusesExtraChannelsInvalidSizesAndUnknownQuality)
{
    EXPECT_FALSE(encode_gray_jpeg(Bytes(12, 128), 2, 2, 80));
    EXPECT_FALSE(encode_gray_jpeg(Bytes(3, 128), 2, 2, 80));
    EXPECT_FALSE(encode_gray_jpeg(Bytes(4, 128), 2, 2, 90));
    EXPECT_FALSE(encode_gray_jpeg({}, 0, 0, 80));
    EXPECT_FALSE(encode_gray_jpeg(Bytes(4, 128), -2, -2, 80));
    EXPECT_FALSE(encode_gray_jpeg(Bytes(65536, 128), 65536, 1, 80));
}

#ifdef HAVE_JPEG
TEST(PdfGrayJpeg, AllQualitiesKeepOneChannelAndOddDimensions)
{
    Bytes source(129 * 97);
    for (unsigned i = 0; i < source.size(); ++i) source[i] = (i * 31) % 256;
    auto const original = source;
    int previous_dc = 256;
    for (int quality : {60, 80, 95}) {
        SCOPED_TRACE(quality);
        auto jpeg = encode_gray_jpeg(source, 129, 97, quality);
        ASSERT_TRUE(jpeg);
        std::string_view const bytes(reinterpret_cast<char const *>(jpeg->data()), jpeg->size());
        EXPECT_TRUE(bytes.starts_with("\xff\xd8"));
        EXPECT_TRUE(bytes.ends_with("\xff\xd9"));
        auto const frame = bytes.find("\xff\xc0");
        ASSERT_NE(frame, bytes.npos);
        // 8-bit samples, 97 rows by 129 columns and exactly one component.
        EXPECT_EQ(bytes.substr(frame + 2, 8), "\x00\x0b\x08\x00\x61\x00\x81\x01"s);
        auto const table = bytes.find("\xff\xdb");
        ASSERT_NE(table, bytes.npos);
        ASSERT_GE(bytes.size() - table, 6u);
        int const dc = (*jpeg)[table + 5];
        EXPECT_GT(dc, 0);
        EXPECT_LT(dc, previous_dc);
        previous_dc = dc;
        EXPECT_EQ(source, original);
    }
    EXPECT_TRUE(encode_gray_jpeg(Bytes{128}, 1, 1, 95));
}

TEST(PdfRgbJpeg, AllQualitiesKeepOddDimensionsAndFullChromaResolution)
{
    // Noise exercises multiple destination buffer expansions. Check the
    // actual JPEG markers independently of the encoder's in-memory settings.
    Bytes source(129 * 97 * 3);
    std::uint32_t state = 1;
    for (auto &byte : source) {
        state = 1664525u * state + 1013904223u;
        byte = std::uint8_t(state >> 24);
    }
    auto const original = source;
    int previous_dc = 256;
    for (int quality : {60, 80, 95}) {
        SCOPED_TRACE(quality);
        auto jpeg = encode_rgb_jpeg(source, 129, 97, quality);
        ASSERT_TRUE(jpeg);
        ASSERT_GT(jpeg->size(), 4096u);
        std::string_view const bytes(reinterpret_cast<char const *>(jpeg->data()), jpeg->size());
        EXPECT_TRUE(bytes.starts_with("\xff\xd8"));
        EXPECT_TRUE(bytes.ends_with("\xff\xd9"));
        auto const frame = bytes.find("\xff\xc0");
        ASSERT_NE(frame, bytes.npos);
        ASSERT_GE(bytes.size() - frame, 19u);
        EXPECT_EQ(bytes.substr(frame + 4, 6), "\x08\x00\x61\x00\x81\x03"s);
        for (auto i : {11, 14, 17}) EXPECT_EQ((*jpeg)[frame + i], 0x11);
        auto const table = bytes.find("\xff\xdb");
        ASSERT_NE(table, bytes.npos);
        ASSERT_GE(bytes.size() - table, 6u);
        EXPECT_EQ((*jpeg)[table + 4], 0);
        int const dc = (*jpeg)[table + 5];
        EXPECT_GT(dc, 0);
        EXPECT_LT(dc, previous_dc);
        previous_dc = dc;
        EXPECT_EQ(source, original);
    }
    EXPECT_TRUE(encode_rgb_jpeg(Bytes{255, 0, 32}, 1, 1, 80));
}
#else
TEST(PdfRgbJpeg, MissingEncoderKeepsTheOriginal)
{
    EXPECT_FALSE(encode_rgb_jpeg(Bytes{255, 0, 32}, 1, 1, 80));
    EXPECT_FALSE(encode_gray_jpeg(Bytes{128}, 1, 1, 80));
}
#endif

} // namespace

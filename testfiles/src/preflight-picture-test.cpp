// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <cairo.h>
#include <glib/gstdio.h>
#include <gtest/gtest.h>
#include <zlib.h>

#include "colors/color.h"
#include "colors/spaces/enum.h"
#include "display/cmyk-tiff-peak.h"
#include "display/gray-profile-tiff.h"
#include "display/retained-samples.h"
#include "display/tiff-pixels.h"
#include "doc-per-case-test.h"
#include "object/sp-image.h"
#include "object/uri.h"
#include "preflight/picture.h"
#include "preflight/report.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace {

using namespace Inkscape;
using namespace Inkscape::Preflight;

std::string data_uri(char const *format, std::string_view bytes)
{
    auto const encoded = g_base64_encode(reinterpret_cast<guchar const *>(bytes.data()), bytes.size());
    auto result = std::string("data:image/") + format + ";base64," + encoded;
    g_free(encoded);
    return result;
}

bool has(PictureInspection const &result, PictureIssue issue)
{
    return std::find(result.issues.begin(), result.issues.end(), issue) != result.issues.end();
}

class PreflightPicture : public DocPerCaseTest {
protected:
    static std::string picture_png(double red = 0)
    {
        auto surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 4, 2);
        auto cr = cairo_create(surface);
        cairo_set_source_rgb(cr, red, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
        std::string bytes;
        auto status = cairo_surface_write_to_png_stream(surface, [](void *out, unsigned char const *data, unsigned size) {
            static_cast<std::string *>(out)->append(reinterpret_cast<char const *>(data), size);
            return CAIRO_STATUS_SUCCESS;
        }, &bytes);
        cairo_surface_destroy(surface);
        EXPECT_EQ(status, CAIRO_STATUS_SUCCESS);
        return bytes;
    }

    void SetUp() override
    {
        png = picture_png();
        uri = data_uri("png", png);
    }

    SPImage *load(std::string const &source, char const *aspect = "xMidYMid meet", bool cached = false)
    {
        doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
          <svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 100 50">
           <g transform="scale(2,3)">
            <image id="photo" x="3" y="4" width="4" height="4" transform="rotate(90)"/>
           </g>
          </svg>)svg"));
        if (!doc) return nullptr;
        auto const image = cast<SPImage>(doc->getObjectById("photo"));
        if (!image) return nullptr;
        auto node = image->getRepr();
        node->setAttribute("preserveAspectRatio", aspect);
        if (cached) node->setAttribute(SPImage::LINK_PREVIEW_ATTRIBUTE, uri);
        node->setAttribute("href", source);
        doc->ensureUpToDate();
        return image;
    }

    std::unique_ptr<SPDocument> doc;
    std::string png, uri;
};

TEST_F(PreflightPicture, CmykPeakPreservesRetainedTiffBytes)
{
    // Independent copy of the original 2x1 opaque CMYK directory. Use the
    // same compression level so different zlib builds can choose their stream.
    auto check = [](std::optional<std::string> const &encoded, std::string_view raw, std::uint8_t depth) {
        ASSERT_TRUE(encoded);
        Bytef compressed[64];
        uLongf size = sizeof(compressed);
        ASSERT_EQ(compress2(compressed, &size, reinterpret_cast<Bytef const *>(raw.data()), raw.size(), 3), Z_OK);
        std::uint8_t const header[] = {
            'I','I',42,0, 8,0,0,0, 11,0,
             0,1,4,0, 1,0,0,0, 2,0,0,0,
             1,1,4,0, 1,0,0,0, 1,0,0,0,
             2,1,3,0, 4,0,0,0, 146,0,0,0,
             3,1,3,0, 1,0,0,0, 8,0,0,0,
             6,1,3,0, 1,0,0,0, 5,0,0,0,
            17,1,4,0, 1,0,0,0, 154,0,0,0,
            21,1,3,0, 1,0,0,0, 4,0,0,0,
            22,1,4,0, 1,0,0,0, 1,0,0,0,
            23,1,4,0, 1,0,0,0, std::uint8_t(size),0,0,0,
            28,1,3,0, 1,0,0,0, 1,0,0,0,
            76,1,3,0, 1,0,0,0, 1,0,0,0,
            0,0,0,0, depth,0,depth,0,depth,0,depth,0
        };
        static_assert(sizeof(header) == 154);
        std::string expected(reinterpret_cast<char const *>(header), sizeof(header));
        expected.append(reinterpret_cast<char const *>(compressed), size);
        EXPECT_EQ(*encoded, expected);
    };
    check(samples_tiff(2, 1, "ABCDEFGH", 4), "ABCDEFGH", 8);
    check(device16_tiff(2, 1, "ABCDEFGHIJKLMNOP", 4, 0), "BADCFEHGJILKNMPO", 16);
}

TEST_F(PreflightPicture, CmykPeakUsesEachFullPrecisionPixel)
{
    // Channel maxima occur in different pixels. The peak is on the second row.
    std::string raw("\xff\xff\0\0\0\0\xff\xff\xff\xff\xff\0\0\0\0\0", 16);
    auto exact = samples_tiff(2, 2, raw, 4);
    ASSERT_TRUE(exact);
    EXPECT_EQ(cmyk_tiff_peak(*exact, 2, 2), 300.);
    raw[11] = 1;
    auto over = samples_tiff(2, 2, raw, 4);
    ASSERT_TRUE(over);
    EXPECT_EQ(cmyk_tiff_peak(*over, 2, 2), 100. * 766 / 255);

    // The first channel has a reversed PDF Decode. The retained words
    // already measure ink. One low bit above 300% must survive.
    std::string words("\0\0\xff\xff\xff\xff\0\0", 8);
    auto wide = device16_tiff(1, 1, words, 4, 1);
    ASSERT_TRUE(wide);
    EXPECT_EQ(cmyk_tiff_peak(*wide, 1, 1), 300.);
    words.back() = 1;
    wide = device16_tiff(1, 1, words, 4, 1);
    ASSERT_TRUE(wide);
    EXPECT_EQ(cmyk_tiff_peak(*wide, 1, 1), 100. * (3 * 65535 + 1) / 65535);
    auto paper = samples_tiff(1, 1, std::string(4, '\0'), 4);
    ASSERT_TRUE(paper);
    EXPECT_EQ(cmyk_tiff_peak(*paper, 1, 1), 0.);
}

TEST_F(PreflightPicture, CmykPeakDeclinesMaskedUnsupportedAndCorruptData)
{
    auto const gray = samples_tiff(1, 2, "AB", 1);
    auto const alpha = samples_tiff(1, 2, "ABCDEFGH", 4, "XY");
    auto const wide_alpha = device16_tiff(1, 2, "ABCDEFGHIJKLMNOP", 4, 0, "WXYZ");
    ASSERT_TRUE(gray && alpha && wide_alpha);
    for (auto tiff : {&*gray, &*alpha, &*wide_alpha}) EXPECT_FALSE(cmyk_tiff_peak(*tiff, 1, 2));

    auto const full = samples_tiff(1, 2, std::string(8, '\xff'), 4);
    ASSERT_TRUE(full);
    EXPECT_EQ(cmyk_tiff_peak(*full, 1, 2), 400.);
    EXPECT_FALSE(cmyk_tiff_peak(*full, 2, 1));
    EXPECT_FALSE(cmyk_tiff_peak(*full, 0, 2));
    EXPECT_FALSE(cmyk_tiff_peak(*full, MAX_CMYK_TIFF_DIMENSION + 1, 1));
    EXPECT_FALSE(cmyk_tiff_peak({}, 1, 2));
    ASSERT_GT(full->size(), 154u);
    // Keep a valid first row at 400%. A broken trailer still invalidates the scan.
    auto damaged = *full;
    damaged.back() ^= 1;
    EXPECT_FALSE(cmyk_tiff_peak(damaged, 1, 2));
    damaged.pop_back();
    --damaged[114]; // StripByteCounts
    EXPECT_FALSE(cmyk_tiff_peak(damaged, 1, 2));
    damaged = *full + 'x';
    ++damaged[114];
    EXPECT_FALSE(cmyk_tiff_peak(damaged, 1, 2));
    // Canonical headers for either too many or too few pixels in the stream.
    damaged = *full;
    damaged[18] = 2; // ImageWidth
    EXPECT_FALSE(cmyk_tiff_peak(damaged, 2, 2));
    damaged = *full;
    damaged[30] = damaged[102] = 1; // ImageLength and RowsPerStrip
    EXPECT_FALSE(cmyk_tiff_peak(damaged, 1, 1));
    auto reject = [&](unsigned offset, char value) {
        auto changed = *full;
        changed[offset] = value;
        EXPECT_FALSE(cmyk_tiff_peak(changed, 1, 2));
    };
    reject(54, 7);   // JPEG
    reject(70, 68);  // TileOffsets instead of StripOffsets
    reject(126, 2);  // planar
    reject(138, 2);  // non-CMYK ink set
}

TEST_F(PreflightPicture, FittedRectanglesAndViewBox)
{
    for (auto aspect : {"xMinYMin meet", "xMaxYMax slice", "none"}) {
        auto const image = load(uri, aspect);
        ASSERT_TRUE(image);
        auto const before = sp_repr_save_buf(doc->getReprDoc());
        auto const cached = image->pixbuf;
        auto const result = inspect_picture(*image, Geom::identity(), 1);
        ASSERT_TRUE(result.resolution) << aspect;
        EXPECT_FALSE(result.linked);
        EXPECT_TRUE(result.issues.empty());
        EXPECT_EQ(result.model, PictureModel::RGB);
        EXPECT_EQ(result.resolution->width, 4);
        EXPECT_EQ(result.resolution->height, 2);
        EXPECT_DOUBLE_EQ(result.resolution->ppi_min, std::string_view(aspect).ends_with("meet") ? 96 : 48);
        EXPECT_DOUBLE_EQ(result.resolution->ppi_max, std::string_view(aspect).ends_with("slice") ? 48 : 96);
        EXPECT_EQ(image->pixbuf, cached);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    }
    auto const image = load(uri, "none");
    ASSERT_TRUE(image);
    // One source step maps to (0, 6) or (-8, 0) after the image's quarter
    // turn, the group and the viewBox. The final sheet is half that size.
    auto const placed = inspect_picture(*image, image->i2doc_affine(), .5);
    ASSERT_TRUE(placed.resolution);
    EXPECT_NEAR(placed.resolution->ppi_min, 24, 1e-10);
    EXPECT_NEAR(placed.resolution->ppi_max, 32, 1e-10);
}

TEST_F(PreflightPicture, EmptyMarginsDoNotPrintOnAnotherPage)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <defs>
          <view id="front" viewBox="0 0 100 100"/>
          <view id="back" viewBox="0 120 100 100"/>
        </defs>
        <image id="photo" x="10" y="50" width="80" height="200"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const photo = cast<SPImage>(doc->getObjectById("photo"));
    ASSERT_TRUE(photo);
    photo->getRepr()->setAttribute("href", uri);
    for (auto aspect : {"xMidYMid meet", "xMidYMid slice", "none"}) {
        SCOPED_TRACE(aspect);
        photo->getRepr()->setAttribute("preserveAspectRatio", aspect);
        doc->ensureUpToDate();
        auto const report = inspect(*doc);
        ASSERT_EQ(report.pages.size(), 2u);
        EXPECT_EQ(report.pictures, 1u);
        // The viewport spans both pages. With meet, all 4 x 2 pixels
        // fit at y = 130..170 on the second page, wholly inside trim.
        bool const meet = std::string_view(aspect).ends_with("meet");
        bool const slice = std::string_view(aspect).ends_with("slice");
        std::vector<unsigned> rgb, low, bleed;
        for (auto const &row : report.findings) {
            if (row.rule == Rule::RgbImage) rgb.push_back(row.page);
            if (row.rule == Rule::BleedQuestion) bleed.push_back(row.page);
            if (row.rule == Rule::LowResolution) {
                low.push_back(row.page);
                ASSERT_TRUE(row.value);
                // Neither the crop nor the page edge changes the sample spacing.
                EXPECT_NEAR(row.value->low, meet ? 4.8 : .96, 1e-10);
                EXPECT_NEAR(row.value->high, slice ? .96 : 4.8, 1e-10);
            }
        }
        auto const both = std::vector<unsigned>{1, 2};
        EXPECT_EQ(rgb, meet ? std::vector<unsigned>{2} : both);
        EXPECT_EQ(low, rgb);
        EXPECT_EQ(bleed, meet ? std::vector<unsigned>{} : both);
    }
}

TEST_F(PreflightPicture, RotatedClonesAndClipsUseFittedPictureBounds)
{
    doc = SPDocument::createNewDocFromMem(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='100' height='100'>"
        "<defs><image id='photo' x='10' y='50' width='80' height='200' preserveAspectRatio='xMidYMid meet' "
        "xlink:href='" + uri + "'/><clipPath id='left'><rect width='20' height='100'/></clipPath></defs>"
        "<use id='outside' xlink:href='#photo' transform='matrix(0 1 -1 0 100 0)'/>"
        "<use id='inside' xlink:href='#photo' transform='matrix(0 1 -1 0 200 0)'/>"
        "<g clip-path='url(#left)'><use id='margin' xlink:href='#photo' transform='matrix(0 1 -1 0 200 0)'/></g>"
        "</svg>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    // The first picture lies at x = -70..-30. The others reach x = 30..70,
    // beyond the clip on the last instance.
    Policy policy;
    policy.output_scale = 2;
    auto const report = inspect(*doc, policy);
    EXPECT_EQ(report.pictures, 1u);
    EXPECT_EQ(report.placements, 1u);
    unsigned low = 0;
    for (auto const &row : report.findings) {
        EXPECT_NE(row.rule, Rule::BleedQuestion);
        if (row.rule != Rule::LowResolution) continue;
        ++low;
        EXPECT_EQ(row.object, "inside");
        EXPECT_EQ(row.source, "photo");
        ASSERT_TRUE(row.value);
        EXPECT_NEAR(row.value->low, 2.4, 1e-10);
    }
    EXPECT_EQ(low, 1u);
}

TEST_F(PreflightPicture, RotatedCropsMissEmptyCorners)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <defs>
          <view id="front" viewBox="0 0 100 100"/>
          <view id="back" viewBox="100 0 100 100"/>
        </defs>
        <image id="crop" width="80" height="50" transform="matrix(.8 .6 -.6 .8 117 82)" preserveAspectRatio="xMidYMid slice"/>
        <image id="fit" width="80" height="50" transform="matrix(.8 .6 -.6 .8 117 82)" preserveAspectRatio="xMidYMid meet"/>
        <image id="sliver" width="80" height="50" transform="matrix(.8 .6 -.6 .8 113.49 82)" preserveAspectRatio="xMidYMid slice"/>
        <image id="outside" width="80" height="50" transform="matrix(.8 .6 -.6 .8 -30 82)" preserveAspectRatio="xMidYMid slice"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    for (auto id : {"crop", "fit", "sliver", "outside"}) {
        auto const image = doc->getObjectById(id);
        ASSERT_TRUE(image);
        image->getRepr()->setAttribute("href", uri);
    }
    doc->ensureUpToDate();
    // At y = 100 the leftmost visible x is 103.5 for both crop and fit,
    // and 99.99 for the sliver. The last picture reaches only x = -6.
    for (bool bleed : {false, true}) {
        SCOPED_TRACE(bleed);
        Policy policy;
        policy.include_page_bleed = false;
        if (bleed) policy.custom_bleed_pt[1] = 3; // Four extra pixels at the right.
        auto const report = inspect(*doc, policy);
        EXPECT_EQ(report.pictures, 3u);
        EXPECT_EQ(report.placements, 3u);
        if (!bleed) {
            auto first = std::ranges::find_if(report.findings, [](auto const &row) {
                return row.rule == Rule::BleedQuestion && row.page == 1;
            });
            ASSERT_NE(first, report.findings.end());
            EXPECT_EQ(first->object, "sliver");
        }
        for (auto id : {"crop", "fit", "sliver", "outside"}) {
            SCOPED_TRACE(id);
            std::vector<unsigned> rgb, low;
            for (auto const &row : report.findings) {
                if (row.object != id) continue;
                if (row.rule == Rule::RgbImage) rgb.push_back(row.page);
                if (row.rule != Rule::LowResolution) continue;
                low.push_back(row.page);
                ASSERT_TRUE(row.value);
                EXPECT_NEAR(row.value->low, std::string_view(id) == "fit" ? 4.8 : 3.84, 1e-6);
            }
            std::vector<unsigned> expected;
            if (std::string_view(id) != "outside") {
                if (bleed || std::string_view(id) == "sliver") expected.push_back(1);
                expected.push_back(2);
            }
            EXPECT_EQ(rgb, expected);
            EXPECT_EQ(low, expected);
        }
    }
}

TEST_F(PreflightPicture, UncertainPicturesKeepIssuesInEmptyMargins)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <defs><mask id="mask"><rect width="100" height="250" fill="white"/></mask></defs>
        <image id="photo" x="10" y="50" width="80" height="200" preserveAspectRatio="xMidYMid meet"/>
        <g mask="url(#mask)">
          <image id="masked" x="10" y="50" width="80" height="200" preserveAspectRatio="xMidYMid meet"/>
        </g>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const image = doc->getObjectById("photo");
    auto const masked = doc->getObjectById("masked");
    ASSERT_TRUE(image && masked);
    auto const photo = image->getRepr();
    auto const gray = samples_tiff(4, 2, "12345678", 1);
    ASSERT_TRUE(gray);
    photo->setAttribute("href", uri);
    masked->getRepr()->setAttribute("href", uri);
    RetainedSamples::keep(*photo, *gray, png);
    photo->setAttribute("proof:samples-for", "stale");
    doc->ensureUpToDate();
    auto const report = inspect(*doc);
    EXPECT_EQ(report.pictures, 2u);
    EXPECT_TRUE(std::any_of(report.findings.begin(), report.findings.end(), [](auto const &row) {
        return row.rule == Rule::StaleSamples && row.object == "photo";
    }));
    EXPECT_TRUE(std::any_of(report.findings.begin(), report.findings.end(), [](auto const &row) {
        return row.rule == Rule::Effects && row.object == "masked";
    }));

    // The plain picture starts 30 px below trim. A 30 pt bottom bleed
    // includes its first 10 px, while trim alone sees only the masked group.
    RetainedSamples::drop(*photo);
    doc->ensureUpToDate();
    EXPECT_EQ(inspect(*doc).pictures, 1u);
    Policy policy;
    policy.include_page_bleed = false;
    policy.custom_bleed_pt[2] = 30;
    EXPECT_EQ(inspect(*doc, policy).pictures, 2u);
}

TEST_F(PreflightPicture, WorstDirectionAndSingular)
{
    auto const image = load(uri);
    ASSERT_TRUE(image);
    auto const reflected = inspect_picture(*image, Geom::Affine(-.8, .6, .6, .8, 500, -600), 2);
    ASSERT_TRUE(reflected.resolution);
    EXPECT_NEAR(reflected.resolution->ppi_min, 48, 1e-10);
    EXPECT_NEAR(reflected.resolution->ppi_max, 48, 1e-10);
    auto const shear = inspect_picture(*image, Geom::Affine(1, 0, 1, 1, 0, 0), 1);
    ASSERT_TRUE(shear.resolution);
    auto const phi = (1 + std::sqrt(5.)) / 2;
    EXPECT_NEAR(shear.resolution->ppi_min, 96 / phi, 1e-10);
    EXPECT_NEAR(shear.resolution->ppi_max, 96 * phi, 1e-10);
    auto const narrow = inspect_picture(*image, Geom::Affine(1, 0, 0, 1e-12, 0, 0), 1);
    ASSERT_TRUE(narrow.resolution);
    EXPECT_NEAR(narrow.resolution->ppi_max, 96e12, 1);
    auto const inf = std::numeric_limits<double>::infinity();
    for (auto const &tr : {Geom::Affine(1, 2, 2, 4, 0, 0), Geom::Affine(1, 3, 3, 9, 0, 0), Geom::Affine(0, 0, 0, 0, 0, 0),
                           Geom::Affine(1, 0, 0, 1, 0, inf)}) {
        auto const invalid = inspect_picture(*image, tr, 1);
        EXPECT_FALSE(invalid.resolution);
        EXPECT_TRUE(has(invalid, PictureIssue::InvalidPlacement));
    }
    for (double scale : {0., -1., inf}) {
        EXPECT_TRUE(has(inspect_picture(*image, Geom::identity(), scale), PictureIssue::InvalidPlacement));
    }
}

TEST_F(PreflightPicture, SavedSizeAtTheLimitIsNotLowResolution)
{
    // Four pixels at 300 ppi are 0.338666... mm. Saved with eight digits,
    // the photo measures 299.999997 ppi and its doubled clone half that.
    doc = SPDocument::createNewDocFromMem(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
        "width='20mm' height='20mm' viewBox='0 0 20 20'>"
        "<image id='photo' x='5' y='5' width='0.33866667' height='0.16933333' preserveAspectRatio='none' "
        "xlink:href='" + uri + "'/><use id='copy' xlink:href='#photo' transform='scale(2)'/></svg>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const photo = cast<SPImage>(doc->getObjectById("photo"));
    ASSERT_TRUE(photo);
    auto const measured = measure_picture(*photo, photo->i2doc_affine());
    ASSERT_TRUE(measured);
    ASSERT_LT(measured->ppi_min, 300); // Otherwise this can't exercise the limit.
    EXPECT_NEAR(measured->ppi_min, 300, 1e-4);

    auto const low = [&](double limit) {
        Policy policy;
        policy.minimum_ppi = limit;
        auto const report = inspect(*doc, policy);
        EXPECT_EQ(report.pictures, 2u);
        std::vector<std::string> objects;
        for (auto const &row : report.findings) {
            if (row.rule == Rule::LowResolution) objects.push_back(row.object);
        }
        return objects;
    };
    EXPECT_EQ(low(150), std::vector<std::string>{});
    EXPECT_EQ(low(300), std::vector<std::string>{"copy"});
    // A real shortfall still counts, even one of a thousandth of a ppi.
    EXPECT_EQ(low(300.001), (std::vector<std::string>{"photo", "copy"}));
}

TEST_F(PreflightPicture, SourceCmykUsesVerifiedSamplesAtEachPlacement)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
           xmlns:xlink="http://www.w3.org/1999/xlink" width="120" height="50">
        <image id="photo" x="10" width="4" height="2"/>
        <use id="copy" xlink:href="#photo" x="20" opacity=".1"/>
        <use id="hidden" xlink:href="#photo" x="30" display="none"/>
        <use id="outside" xlink:href="#photo" x="200"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto image = cast<SPImage>(doc->getObjectById("photo"));
    ASSERT_TRUE(image);
    auto node = image->getRepr();
    node->setAttribute("href", uri);
    std::string words(64, '\0');
    words.replace(56, 6, 6, '\xff');
    words.back() = 1; // 300% plus one 16-bit step in the last pixel.
    auto wide = device16_tiff(4, 2, words, 4, 0);
    ASSERT_TRUE(wide);
    RetainedSamples::keep(*node, *wide, png);
    doc->ensureUpToDate();
    doc->setModifiedSinceSave(false);
    auto const xml = sp_repr_save_buf(doc->getReprDoc());
    Policy policy;
    policy.minimum_ppi = 1;
    auto const off = inspect(*doc, policy);
    EXPECT_EQ(off.pictures, 2u);
    EXPECT_TRUE(off.findings.empty());
    policy.maximum_cmyk_percent = 300;
    auto const report = inspect(*doc, policy);
    EXPECT_EQ(report.pictures, 2u);
    ASSERT_EQ(report.findings.size(), 2u);
    EXPECT_NE(report.findings[0].object, report.findings[1].object);
    for (auto const &f : report.findings) {
        EXPECT_TRUE(f.object == "photo" || f.object == "copy");
        EXPECT_EQ(f.source, "photo");
        EXPECT_EQ(f.rule, Rule::HighCmykImage);
        EXPECT_EQ(f.severity, Severity::Warning);
        ASSERT_TRUE(f.value);
        EXPECT_DOUBLE_EQ(f.value->high, 100. * (3 * 65535 + 1) / 65535);
        EXPECT_EQ(f.value->limit, 300.);
        EXPECT_NE(describe(f).find("300.001"), std::string::npos);
    }
    EXPECT_NE(json(report).find("high-cmyk-image"), std::string::npos);
    EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
    EXPECT_FALSE(doc->isModifiedSinceSave());
    std::string pixels(32, '\0');
    pixels.replace(4, 3, 3, '\xff');
    auto const safe = samples_tiff(4, 2, pixels, 4);
    ASSERT_TRUE(safe);
    RetainedSamples::keep(*node, *safe, png);
    doc->ensureUpToDate();
    EXPECT_TRUE(inspect(*doc, policy).findings.empty()); // New check, new source, exactly 300%.
}

TEST_F(PreflightPicture, SourceCmykDeclinesMaskedSamplesAndStaleBindings)
{
    auto image = load(uri);
    ASSERT_TRUE(image);
    auto node = image->getRepr();
    node->removeAttribute("transform");
    auto const tiff = samples_tiff(4, 2, std::string(32, '\xff'), 4, std::string(8, '\x80'));
    ASSERT_TRUE(tiff);
    RetainedSamples::keep(*node, *tiff, png);
    doc->ensureUpToDate();
    Policy policy;
    policy.minimum_ppi = 1;
    EXPECT_TRUE(inspect(*doc, policy).findings.empty());
    policy.maximum_cmyk_percent = 300;
    auto const report = inspect(*doc, policy);
    ASSERT_EQ(report.findings.size(), 1u);
    EXPECT_EQ(report.findings.front().rule, Rule::PictureCmykUnknown);
    EXPECT_EQ(report.findings.front().severity, Severity::NotChecked);
    node->setAttribute("proof:samples-for", "stale");
    doc->ensureUpToDate();
    auto const stale = inspect(*doc, policy);
    ASSERT_EQ(stale.findings.size(), 1u);
    EXPECT_EQ(stale.findings.front().rule, Rule::StaleSamples);
}

TEST_F(PreflightPicture, RegistrationAndMaskArtworkDoNotCountAsNamedSpots)
{
    doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" width="100" height="50">
        <defs>
          <linearGradient id="unused" proof:ink="Lake" proof:ink-alternate="device-cmyk(1 0 0 0)"/>
          <mask id="mask"><image id="coverage" width="4" height="2"/></mask>
        </defs>
        <rect width="4" height="2" mask="url(#mask)"/>
        <image id="picture" x="10" width="4" height="2"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const image = cast<SPImage>(doc->getObjectById("picture"));
    auto const coverage = cast<SPImage>(doc->getObjectById("coverage"));
    ASSERT_TRUE(image && coverage);
    auto const gray = samples_tiff(4, 2, "12345678", 1);
    ASSERT_TRUE(gray);
    SpotInk::Ink const registration{"All", Colors::Color(Colors::Space::Type::CMYK, {1, 1, 1, 1})};
    SpotInk::Ink const named{"Lake", Colors::Color(Colors::Space::Type::CMYK, {1, .2, 0, 0})};
    image->getRepr()->setAttribute("href", uri);
    coverage->getRepr()->setAttribute("href", uri);
    RetainedSamples::keep(*image->getRepr(), *gray, png, &registration);
    RetainedSamples::keep(*coverage->getRepr(), *gray, png, &named);
    doc->ensureUpToDate();

    auto const result = inspect_picture(*image, Geom::identity(), 1);
    EXPECT_EQ(result.model, PictureModel::Registration);
    EXPECT_TRUE(result.spot_name.empty());
    EXPECT_TRUE(inspect_picture(*coverage, Geom::identity(), 1).spot_name.empty());
    EXPECT_TRUE(result.issues.empty());
    ASSERT_TRUE(result.resolution);
    EXPECT_DOUBLE_EQ(result.resolution->ppi_min, 96);
    auto const report = inspect(*doc);
    EXPECT_EQ(report.pictures, 1u);
    EXPECT_EQ(report.spot_paints, 0u);
    EXPECT_TRUE(report.spot_inks.empty());
    // Mask artwork still contributes to the document-wide definition check.
    auto const conflict = std::find_if(report.findings.begin(), report.findings.end(),
                                       [](auto const &f) { return f.rule == Rule::InkConflict; });
    ASSERT_NE(conflict, report.findings.end());
    EXPECT_EQ(conflict->page, 0u);
    EXPECT_EQ(conflict->definitions, (std::vector<std::string>{"unused", "coverage"}));

    image->getRepr()->setAttribute("proof:samples-for", "stale");
    doc->ensureUpToDate();
    auto const stale = inspect_picture(*image, Geom::identity(), 1);
    EXPECT_EQ(stale.model, PictureModel::Unknown);
    EXPECT_TRUE(has(stale, PictureIssue::StaleSamples));
    RetainedSamples::keep(*image->getRepr(), *gray, png, &named);
    auto const active = inspect(*doc);
    EXPECT_EQ(active.spot_paints, 1u);
    ASSERT_EQ(active.spot_inks.size(), 1u);
    EXPECT_EQ(active.spot_inks[0].name, "Lake");
    EXPECT_EQ(active.spot_inks[0].pages, std::vector<unsigned>{1});
    EXPECT_FALSE(active.spot_inks[0].unplaced || active.spot_inks_truncated);

    SpotInk::Ink const process{"Black", Colors::Color(Colors::Space::Type::CMYK, {0, 0, 0, 1})};
    RetainedSamples::keep(*image->getRepr(), *gray, png, &process);
    EXPECT_TRUE(inspect(*doc).spot_inks.empty());
}

TEST_F(PreflightPicture, SpotInventoryOnlyNamesVerifiedActivePictures)
{
    auto const image = load(uri);
    ASSERT_TRUE(image);
    auto const node = image->getRepr();
    auto const gray = samples_tiff(4, 2, "12345678", 1);
    ASSERT_TRUE(gray);
    auto const read = [&] { return inspect_picture(*image, Geom::identity(), 1); };
    SpotInk::Ink const ink{"Lake  Blue", Colors::Color(Colors::Space::Type::CMYK, {1, .2, 0, 0}), 0};
    RetainedSamples::keep(*node, *gray, png, &ink);
    EXPECT_TRUE(read().spot_name.empty()); // Pending, before validation.
    doc->ensureUpToDate();
    auto const checked = read();
    ASSERT_EQ(checked.model, PictureModel::Spot);
    EXPECT_EQ(checked.spot_name, "Lake  Blue"); // Exact name, even at tint zero.
    EXPECT_TRUE(inspect_picture(*image, Geom::Scale(0, 1), 1).spot_name.empty());
    for (auto style : {"opacity:0", "visibility:hidden", "display:none"}) {
        node->setAttribute("style", style);
        doc->ensureUpToDate();
        EXPECT_TRUE(read().spot_name.empty()) << style;
    }
    node->removeAttribute("style");
    doc->ensureUpToDate();
    EXPECT_EQ(read().spot_name, checked.spot_name);
    node->setAttribute("proof:samples-for", "stale");
    EXPECT_TRUE(read().spot_name.empty());
    doc->ensureUpToDate();
    EXPECT_TRUE(read().spot_name.empty());
    EXPECT_EQ(checked.spot_name, "Lake  Blue");
}

TEST_F(PreflightPicture, RetainedPrintModelAndEdits)
{
    auto const image = load(uri);
    ASSERT_TRUE(image);
    auto const node = image->getRepr();
    auto inspect = [&] { return inspect_picture(*image, Geom::identity(), 1); };
    auto const gray = samples_tiff(4, 2, "12345678", 1);
    auto const process = samples_tiff(4, 2, std::string(32, 'x'), 4);
    ASSERT_TRUE(gray && process);
    RetainedSamples::keep(*node, *gray, png);
    EXPECT_TRUE(has(inspect(), PictureIssue::UnassessedContent));
    doc->ensureUpToDate();
    EXPECT_EQ(inspect().model, PictureModel::Gray);
    RetainedSamples::keep(*node, *process, png);
    doc->ensureUpToDate();
    EXPECT_EQ(inspect().model, PictureModel::CMYK);
    SpotInk::Ink const ink{"Lake", Colors::Color(Colors::Space::Type::CMYK, {1, .2, 0, 0})};
    RetainedSamples::keep(*node, *gray, png, &ink);
    doc->ensureUpToDate();
    EXPECT_TRUE(image->hasVerifiedInk());
    EXPECT_EQ(inspect().model, PictureModel::Spot);
    node->setAttribute("proof:samples-for", "old");
    EXPECT_FALSE(image->hasVerifiedInk());
    EXPECT_FALSE(inspect().resolution);
    doc->ensureUpToDate();
    auto const stale = inspect();
    EXPECT_TRUE(has(stale, PictureIssue::StaleSamples));
    EXPECT_EQ(stale.model, PictureModel::Unknown);
    EXPECT_TRUE(stale.resolution);
    RetainedSamples::keep(*node, "broken", png);
    doc->ensureUpToDate();
    EXPECT_TRUE(has(inspect(), PictureIssue::UnreadableSamples));
    RetainedSamples::drop(*node);
    doc->ensureUpToDate();
    EXPECT_TRUE(inspect().issues.empty());
    EXPECT_EQ(inspect().model, PictureModel::RGB);
}

TEST_F(PreflightPicture, LinkedFileAndCachedPreview)
{
    auto dir = g_dir_make_tmp("proof-preflight-picture-XXXXXX", nullptr);
    ASSERT_TRUE(dir);
    auto const path = std::string(dir) + G_DIR_SEPARATOR_S "raster.png";
    auto cleanup = scope_exit([&] {
        doc.reset();
        g_remove(path.c_str());
        g_rmdir(dir);
        g_free(dir);
    });
    auto const link = URI::from_native_filename(path.c_str()).str();
    ASSERT_TRUE(g_file_set_contents(path.c_str(), png.data(), png.size(), nullptr));
    auto image = load(link);
    ASSERT_TRUE(image);
    auto inspect = [&] { return inspect_picture(*image, Geom::identity(), 1); };
    auto const fresh = inspect();
    EXPECT_TRUE(fresh.linked);
    EXPECT_EQ(fresh.model, PictureModel::RGB);
    EXPECT_TRUE(fresh.resolution);
    ASSERT_TRUE(g_file_set_contents(path.c_str(), "replaced", -1, nullptr));
    EXPECT_TRUE(has(inspect(), PictureIssue::ChangedLink));
    EXPECT_FALSE(inspect().resolution);
    EXPECT_FALSE(has(inspect(), PictureIssue::StaleSamples));

    // Two valid PNGs with the same size and first 16 KiB. Even a late
    // difference in a comment changes the exact bytes bound to the TIFF.
    auto annotated = [&](char end) {
        std::string note("tEXtComment\0", 12);
        note.append(17000, 'a');
        note.push_back(end);
        auto word = [](std::uint32_t n) {
            n = g_htonl(n);
            return std::string(reinterpret_cast<char const *>(&n), 4);
        };
        auto const crc = crc32(0, reinterpret_cast<Bytef const *>(note.data()), note.size());
        return std::string(png).insert(png.size() - 12, word(note.size() - 4) + note + word(crc));
    };
    auto const first = annotated('x');
    ASSERT_TRUE(g_file_set_contents(path.c_str(), first.data(), first.size(), nullptr));
    image = load(link);
    ASSERT_TRUE(image);
    auto const gray = samples_tiff(4, 2, "12345678", 1);
    ASSERT_TRUE(gray);
    RetainedSamples::keep(*image->getRepr(), *gray, first);
    doc->ensureUpToDate();
    ASSERT_EQ(inspect().model, PictureModel::Gray);

    std::filesystem::path const file(std::u8string(path.begin(), path.end()));
    auto const stamp = std::filesystem::last_write_time(file);
    std::filesystem::last_write_time(file, stamp + std::chrono::seconds(10));
    auto const touched = inspect();
    EXPECT_TRUE(has(touched, PictureIssue::ChangedLink));
    EXPECT_FALSE(has(touched, PictureIssue::StaleSamples));

    auto const second = annotated('y');
    ASSERT_TRUE(g_file_set_contents(path.c_str(), second.data(), second.size(), nullptr));
    std::filesystem::last_write_time(file, stamp);
    auto const same_size = inspect();
    EXPECT_TRUE(has(same_size, PictureIssue::ChangedLink));
    EXPECT_TRUE(has(same_size, PictureIssue::StaleSamples));

    // Same dimensions and a different display PNG, without refreshing.
    auto const replacement = picture_png(1);
    ASSERT_NE(replacement, png);
    ASSERT_TRUE(g_file_set_contents(path.c_str(), replacement.data(), replacement.size(), nullptr));
    std::filesystem::last_write_time(file, stamp + std::chrono::seconds(20));
    auto const changed = inspect();
    EXPECT_TRUE(has(changed, PictureIssue::ChangedLink));
    EXPECT_TRUE(has(changed, PictureIssue::StaleSamples));
    EXPECT_EQ(changed.model, PictureModel::Unknown);
    EXPECT_FALSE(changed.resolution);
    std::filesystem::last_write_time(file, stamp);
    EXPECT_TRUE(has(inspect(), PictureIssue::StaleSamples));

    ASSERT_EQ(g_remove(path.c_str()), 0);
    EXPECT_TRUE(has(inspect(), PictureIssue::MissingLink));
    EXPECT_TRUE(has(inspect(), PictureIssue::StaleSamples));
    image = load(link, "none", true);
    ASSERT_TRUE(image && image->pixbuf && image->linkMissing());
    EXPECT_FALSE(inspect().resolution);
    EXPECT_TRUE(has(inspect(), PictureIssue::MissingLink));
    EXPECT_FALSE(has(inspect(), PictureIssue::StaleSamples));
    EXPECT_EQ(inspect().model, PictureModel::Unknown);
    // A fragment is not a whole, local raster file. No network request.
    image = load(link + "#fragment");
    ASSERT_TRUE(image);
    EXPECT_TRUE(has(inspect(), PictureIssue::BlockedLink));
}

TEST_F(PreflightPicture, UnreadableAndVector)
{
    auto const broken = load("data:image/png;base64,bm8=", "none", true);
    ASSERT_TRUE(broken);
    auto const error = inspect_picture(*broken, Geom::identity(), 1);
    EXPECT_TRUE(has(error, PictureIssue::Unreadable));
    EXPECT_FALSE(error.resolution);
    auto const svg = data_uri("svg+xml", R"(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="2">
                                              <rect width="4" height="2"/></svg>)");
    auto const vector = load(svg);
    ASSERT_TRUE(vector);
    auto const unknown = inspect_picture(*vector, Geom::identity(), 1);
    EXPECT_TRUE(has(unknown, PictureIssue::UnassessedContent));
    EXPECT_FALSE(unknown.resolution);
}

} // namespace

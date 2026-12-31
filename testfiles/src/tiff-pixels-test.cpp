// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: a TIFF's own pixels (display/tiff-pixels.h), for the screen and for print.
 */

#include "display/tiff-pixels.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <glib.h>
#include <glibmm/base64.h>
#include <glibmm/convert.h>
#include <glibmm/i18n.h>
#include <glibmm/markup.h>
#include <glib/gstdio.h>
#include <memory>
#include <gtest/gtest.h>
#include <string>
#include <tiffio.h>
#include <vector>

#include "colors/cms/profile.h"
#include "colors/document-colors.h"
#include "display/cairo-utils.h"
#include "display/drawing-context.h"
#include "display/drawing-surface.h"
#include "display/drawing.h"
#include "doc-per-case-test.h"
#include "document-undo.h"
#include "io/file.h"
#include "object/sp-image.h"
#include "object/sp-root.h"

using namespace Inkscape;

namespace {

struct Shape
{
    std::uint32_t w = 4, h = 2;
    std::uint16_t photometric = PHOTOMETRIC_SEPARATED;
    std::uint16_t bits = 8;
    std::uint16_t spp = 4;
    std::vector<std::uint16_t> extras;
    bool tiled = false;
    bool lzw = true; // with the horizontal predictor, as Photoshop writes
    std::uint16_t planar = PLANARCONFIG_CONTIG;
    std::uint16_t orientation = ORIENTATION_TOPLEFT;
    bool omit_last_plane = false;
    std::string icc;
};

/// A TIFF of `samples` (every sample of a pixel together; 16 bits in native order), as bytes.
std::string make_tiff(Shape const &s, std::vector<std::uint8_t> const &samples)
{
    gchar *path = nullptr;
    int fd = g_file_open_tmp("proof-tiff-XXXXXX.tif", &path, nullptr);
    EXPECT_GE(fd, 0);
    g_close(fd, nullptr);
    TIFF *t = TIFFOpen(path, "w");
    EXPECT_NE(t, nullptr);
    TIFFSetField(t, TIFFTAG_IMAGEWIDTH, s.w);
    TIFFSetField(t, TIFFTAG_IMAGELENGTH, s.h);
    TIFFSetField(t, TIFFTAG_BITSPERSAMPLE, s.bits);
    TIFFSetField(t, TIFFTAG_SAMPLESPERPIXEL, s.spp);
    TIFFSetField(t, TIFFTAG_PHOTOMETRIC, s.photometric);
    TIFFSetField(t, TIFFTAG_PLANARCONFIG, s.planar);
    TIFFSetField(t, TIFFTAG_ORIENTATION, s.orientation);
    if (s.photometric == PHOTOMETRIC_SEPARATED) TIFFSetField(t, TIFFTAG_INKSET, INKSET_CMYK);
    if (!s.extras.empty()) TIFFSetField(t, TIFFTAG_EXTRASAMPLES, std::uint16_t(s.extras.size()), s.extras.data());
    if (s.lzw) {
        TIFFSetField(t, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
        TIFFSetField(t, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
    }
    if (!s.icc.empty()) TIFFSetField(t, TIFFTAG_ICCPROFILE, std::uint32_t(s.icc.size()), s.icc.data());
    std::size_t const pixel = std::size_t(s.spp) * s.bits / 8;
    bool const separate = s.planar == PLANARCONFIG_SEPARATE;
    auto const planes = separate ? s.spp : 1;
    auto const stride = separate ? pixel / s.spp : pixel;
    if (s.tiled) {
        TIFFSetField(t, TIFFTAG_TILEWIDTH, 16);
        TIFFSetField(t, TIFFTAG_TILELENGTH, 16);
    } else {
        TIFFSetField(t, TIFFTAG_ROWSPERSTRIP, 2);
    }
    auto const width = s.tiled ? 16u : s.w;
    auto const height = s.tiled ? 16u : 1u;
    std::vector<std::uint8_t> block(width * height * stride);
    for (int p = 0; p < planes - s.omit_last_plane; ++p) {
        for (std::uint32_t y = 0; y < s.h; y += height) {
            for (std::uint32_t x = 0; x < s.w; x += width) {
                std::fill(block.begin(), block.end(), 0);
                for (std::uint32_t r = 0; r < height && y + r < s.h; ++r) {
                    for (std::uint32_t c = 0; c < width && x + c < s.w; ++c) {
                        std::memcpy(block.data() + (r * width + c) * stride,
                                    samples.data() + ((y + r) * s.w + x + c) * pixel + p * stride, stride);
                    }
                }
                if (s.tiled) {
                    EXPECT_GE(TIFFWriteTile(t, block.data(), x, y, 0, p), 0);
                } else {
                    EXPECT_EQ(TIFFWriteScanline(t, block.data(), y, p), 1);
                }
            }
        }
    }
    TIFFClose(t);
    gchar *data = nullptr;
    gsize len = 0;
    EXPECT_TRUE(g_file_get_contents(path, &data, &len, nullptr));
    std::string out(data, len);
    g_free(data);
    g_unlink(path);
    g_free(path);
    return out;
}

std::vector<std::uint8_t> bytes16(std::vector<std::uint16_t> const &v)
{
    std::vector<std::uint8_t> out(v.size() * 2);
    std::memcpy(out.data(), v.data(), out.size());
    return out;
}

std::uint16_t at16(std::vector<std::uint8_t> const &v, std::size_t i)
{
    std::uint16_t x;
    std::memcpy(&x, v.data() + 2 * i, 2);
    return x;
}

std::string icc_of(char const *path)
{
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, nullptr)) return {};
    std::string out(data, len);
    g_free(data);
    return out;
}

constexpr char const *GRACOL = "C:/Windows/System32/spool/drivers/color/CoatedGRACoL2006.icc";
constexpr char const *FOGRA = "C:/Windows/System32/spool/drivers/color/CoatedFOGRA39.icc";

} // namespace

TEST(TiffPixels, CmykWithPremultipliedTransparencyIsReadStraight)
{
    // As Photoshop keeps a cut-out CMYK picture: the inks multiplied by the alpha.
    Shape s;
    s.spp = 5;
    s.extras.push_back(EXTRASAMPLE_ASSOCALPHA);
    std::vector<std::uint8_t> px = {
        0, 57, 35, 0, 58,     0, 250, 153, 0, 255,  0, 0, 0, 0, 0,  10, 20, 30, 40, 255,
        0, 118, 72, 0, 120,   0, 22, 13, 0, 22,     0, 0, 0, 0, 0,  255, 255, 255, 255, 255,
    };
    auto const data = make_tiff(s, px);
    EXPECT_TRUE(looks_like_tiff(data));
    EXPECT_TRUE(is_cmyk_tiff(data));
    std::string error;
    auto t = read_tiff(data, &error);
    ASSERT_TRUE(t) << error;
    EXPECT_EQ(t->model, RasterPixels::Model::CMYK);
    EXPECT_EQ(t->width, 4u);
    EXPECT_EQ(t->height, 2u);
    EXPECT_EQ(t->bits, 8u);
    EXPECT_TRUE(t->premultiplied);
    EXPECT_EQ(t->left_out, 0u);
    ASSERT_EQ(t->colour.size(), 8u * 4);
    ASSERT_EQ(t->alpha.size(), 8u);
    // 57 of 58 is 250.6 of 255.
    EXPECT_EQ(std::vector<int>(t->colour.begin(), t->colour.begin() + 4), (std::vector<int>{0, 251, 154, 0}));
    EXPECT_EQ(t->alpha[0], 58);
    // Opaque pixels keep their numbers exactly; transparent ones have no ink.
    EXPECT_EQ(std::vector<int>(t->colour.begin() + 4, t->colour.begin() + 8), (std::vector<int>{0, 250, 153, 0}));
    EXPECT_EQ(std::vector<int>(t->colour.begin() + 8, t->colour.begin() + 12), (std::vector<int>{0, 0, 0, 0}));
    EXPECT_EQ(std::vector<int>(t->colour.begin() + 12, t->colour.begin() + 16), (std::vector<int>{10, 20, 30, 40}));
    EXPECT_EQ(std::vector<int>(t->colour.begin() + 16, t->colour.begin() + 20), (std::vector<int>{0, 251, 153, 0}));
    EXPECT_EQ(t->alpha[4], 120);
}

TEST(TiffPixels, SixteenBitTiledCmykKeepsEveryNumber)
{
    Shape s;
    s.w = 20; // more than one tile across
    s.h = 3;
    s.bits = 16;
    s.spp = 5;
    s.extras.push_back(EXTRASAMPLE_UNASSALPHA);
    s.tiled = true;
    s.lzw = false;
    std::vector<std::uint16_t> px;
    for (std::uint32_t i = 0; i < s.w * s.h; ++i) {
        px.insert(px.end(), {std::uint16_t(i * 1000), std::uint16_t(65535 - i), 12345, std::uint16_t(i), 32768});
    }
    auto t = read_tiff(make_tiff(s, bytes16(px)));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->bits, 16u);
    EXPECT_FALSE(t->premultiplied);
    for (std::uint32_t i = 0; i < s.w * s.h; ++i) {
        ASSERT_EQ(at16(t->colour, i * 4), std::uint16_t(i * 1000)) << i;
        ASSERT_EQ(at16(t->colour, i * 4 + 1), std::uint16_t(65535 - i)) << i;
        ASSERT_EQ(at16(t->colour, i * 4 + 3), std::uint16_t(i)) << i;
        ASSERT_EQ(at16(t->alpha, i), 32768) << i;
    }
}

TEST(TiffPixels, ChannelsThatArentItsTransparencyAreLeftOut)
{
    // A spot channel before the transparency, and a saved selection after it.
    Shape s;
    s.spp = 7;
    s.extras.push_back(EXTRASAMPLE_UNSPECIFIED);
    s.extras.push_back(EXTRASAMPLE_UNASSALPHA);
    s.extras.push_back(EXTRASAMPLE_UNSPECIFIED);
    std::vector<std::uint8_t> px(8 * 7, 0);
    for (std::size_t i = 0; i < 8; ++i) {
        px[i * 7 + 1] = 100; // magenta
        px[i * 7 + 4] = 77;  // the spot channel
        px[i * 7 + 5] = 200; // transparency
        px[i * 7 + 6] = 9;   // selection
    }
    auto t = read_tiff(make_tiff(s, px));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->left_out, 2u);
    ASSERT_EQ(t->alpha.size(), 8u);
    EXPECT_EQ(t->alpha[3], 200);
    EXPECT_EQ(t->colour[3 * 4 + 1], 100);
}

TEST(TiffPixels, RgbAndGrayWithTransparency)
{
    Shape rgb;
    rgb.photometric = PHOTOMETRIC_RGB;
    rgb.spp = 4;
    rgb.extras.push_back(EXTRASAMPLE_UNASSALPHA);
    std::vector<std::uint8_t> px(8 * 4, 0);
    for (std::size_t i = 0; i < 8; ++i) {
        px[i * 4] = 255;
        px[i * 4 + 3] = std::uint8_t(i * 30);
    }
    auto data = make_tiff(rgb, px);
    EXPECT_FALSE(is_cmyk_tiff(data));
    auto t = read_tiff(data);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->model, RasterPixels::Model::RGB);
    EXPECT_EQ(t->alpha[5], 150);
    EXPECT_EQ(t->colour[5 * 3], 255);

    Shape gray;
    gray.photometric = PHOTOMETRIC_MINISBLACK;
    gray.spp = 2;
    gray.extras.push_back(EXTRASAMPLE_ASSOCALPHA);
    std::vector<std::uint8_t> g(8 * 2);
    for (std::size_t i = 0; i < 8; ++i) {
        g[i * 2] = 50;
        g[i * 2 + 1] = 100;
    }
    t = read_tiff(make_tiff(gray, g));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->model, RasterPixels::Model::Gray);
    EXPECT_EQ(t->colour[2], 128); // 50 of 100 is half
}

TEST(TiffPixels, SeparatePlanesMatchInterleavedSamplesAcrossBlocks)
{
    for (auto model : {PHOTOMETRIC_MINISBLACK, PHOTOMETRIC_RGB, PHOTOMETRIC_SEPARATED}) {
        for (auto bits : {8, 16}) {
            for (bool tiled : {false, true}) {
                Shape s;
                s.w = 19;
                s.h = 17;
                s.photometric = model;
                s.spp = (model == PHOTOMETRIC_RGB ? 3 : model == PHOTOMETRIC_SEPARATED ? 4 : 1) + 2;
                s.bits = bits;
                s.extras = {EXTRASAMPLE_UNSPECIFIED, EXTRASAMPLE_UNASSALPHA};
                s.icc = "opaque test profile bytes";
                s.tiled = tiled;
                SCOPED_TRACE(testing::Message() << model << " " << bits << " " << tiled);
                std::vector<std::uint8_t> pixels(s.w * s.h * s.spp * bits / 8);
                for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = (i * 31 + i / 9) % 256;
                auto reference = read_tiff(make_tiff(s, pixels));
                ASSERT_TRUE(reference);
                s.planar = PLANARCONFIG_SEPARATE;
                std::string error;
                auto image = read_tiff(make_tiff(s, pixels), &error);
                ASSERT_TRUE(image) << error;
                EXPECT_EQ(image->model, reference->model);
                EXPECT_EQ(image->bits, bits);
                EXPECT_EQ(image->left_out, 1u);
                EXPECT_EQ(image->profile, s.icc);
                EXPECT_EQ(image->colour, reference->colour);
                EXPECT_EQ(image->alpha, reference->alpha);
            }
        }
    }
}

TEST(TiffPixels, SeparateCmykAndPremultipliedTransparency)
{
    Shape s;
    s.planar = PLANARCONFIG_SEPARATE;
    s.lzw = false;
    std::vector<std::uint8_t> inks(8 * 4, 10);
    auto image = read_tiff(make_tiff(s, inks));
    ASSERT_TRUE(image);
    EXPECT_EQ(image->colour, inks);
    EXPECT_TRUE(image->alpha.empty());

    s.spp = 5;
    s.extras = {EXTRASAMPLE_ASSOCALPHA};
    std::vector<std::uint8_t> p(8 * 5);
    std::uint8_t const samples[] = {0, 57, 35, 0, 58, 10, 20, 30, 40, 255};
    std::memcpy(p.data(), samples, sizeof(samples));
    image = read_tiff(make_tiff(s, p));
    ASSERT_TRUE(image);
    EXPECT_TRUE(image->premultiplied);
    std::vector<std::uint8_t> expected(8 * 4);
    std::uint8_t const straight[] = {0, 251, 154, 0, 10, 20, 30, 40};
    std::memcpy(expected.data(), straight, sizeof(straight));
    EXPECT_EQ(image->colour, expected);
    EXPECT_EQ(image->alpha, (std::vector<std::uint8_t>{58, 255, 0, 0, 0, 0, 0, 0}));
}

TEST(TiffPixels, OtherKindsAreRefused)
{
    std::string error;
    EXPECT_FALSE(read_tiff("not a TIFF at all", &error));
    EXPECT_FALSE(error.empty());
    Shape s;
    s.planar = PLANARCONFIG_SEPARATE;
    s.lzw = false;
    auto refused = [&](Shape const &shape) {
        error.clear();
        std::vector<std::uint8_t> data(shape.w * shape.h * shape.spp * shape.bits / 8, 23);
        bool separate = false;
        EXPECT_FALSE(read_tiff(make_tiff(shape, data), &error, &separate));
        EXPECT_TRUE(separate);
        EXPECT_FALSE(error.empty());
    };
    s.bits = 32;
    refused(s);
    s.bits = 8;
    s.orientation = ORIENTATION_TOPRIGHT;
    refused(s);
    s.orientation = ORIENTATION_TOPLEFT;
    s.omit_last_plane = true;
    for (int channels : {4, 5}) {
        s.spp = channels;
        if (channels == 5) s.extras = {EXTRASAMPLE_UNASSALPHA};
        s.tiled = false;
        refused(s);
        s.tiled = true;
        refused(s);
    }
}

TEST(TiffPixels, CmykShowsThroughTheDocumentsProfileNotItsOwn)
{
    auto gracol = Colors::CMS::Profile::create_from_uri(GRACOL);
    auto const fogra_icc = icc_of(FOGRA);
    if (!gracol || fogra_icc.empty()) GTEST_SKIP() << "CoatedGRACoL2006.icc and CoatedFOGRA39.icc are needed";
    Shape s;
    s.spp = 5;
    s.extras.push_back(EXTRASAMPLE_ASSOCALPHA);
    // No ink, opaque; a grey-green mid-tone, opaque; nothing at all; cyan, a quarter there.
    std::vector<std::uint8_t> px = {
        0, 0, 0, 0, 255,  128, 60, 110, 40, 255,  0, 0, 0, 0, 0,  64, 0, 0, 0, 64,
        0, 0, 0, 255, 255, 0, 0, 0, 0, 255,  0, 0, 0, 0, 0,  0, 0, 0, 0, 255,
    };
    auto plain = read_tiff(make_tiff(s, px));
    s.icc = fogra_icc;
    auto tagged = read_tiff(make_tiff(s, px));
    ASSERT_TRUE(plain && tagged);
    EXPECT_EQ(tagged->profile, fogra_icc);
    auto *a = raster_surface(*plain, gracol);
    auto *b = raster_surface(*tagged, gracol);
    auto *none = raster_surface(*plain, nullptr);
    auto *none_tagged = raster_surface(*tagged, nullptr);
    auto *fogra = raster_surface(*plain, Colors::CMS::Profile::create_from_uri(FOGRA));
    ASSERT_TRUE(a && b && none && none_tagged && fogra);
    auto pixel = [](cairo_surface_t *s, int x, int y) {
        auto const *row = cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s);
        return reinterpret_cast<std::uint32_t const *>(row)[x];
    };
    // Preserve Numbers: the given profile, whatever the picture carries.
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            EXPECT_EQ(pixel(a, x, y), pixel(b, x, y)) << x << "," << y;
            // With none given, the working press, still not the picture's own.
            EXPECT_EQ(pixel(none, x, y), pixel(none_tagged, x, y)) << x << "," << y;
        }
    }
    // The press does matter: FOGRA39 shows a mid-tone otherwise than GRACoL.
    EXPECT_NE(pixel(fogra, 1, 0), pixel(a, 1, 0));
    // No ink is near white, full black is dark, nothing at all is transparent.
    auto const white = pixel(a, 0, 0);
    EXPECT_EQ(white >> 24, 255u);
    EXPECT_GT((white >> 16) & 0xff, 235u);
    EXPECT_GT(white & 0xff, 235u);
    EXPECT_LT((pixel(a, 0, 1) >> 16) & 0xff, 70u);
    EXPECT_EQ(pixel(a, 2, 0), 0u);
    // A quarter there: premultiplied, so no channel above the alpha, and cyan's red low.
    auto const quarter = pixel(a, 3, 0);
    EXPECT_EQ(quarter >> 24, 64u);
    EXPECT_LE((quarter >> 16) & 0xff, 64u);
    EXPECT_LT((quarter >> 16) & 0xff, quarter & 0xff);
    cairo_surface_destroy(a);
    cairo_surface_destroy(b);
    cairo_surface_destroy(none);
    cairo_surface_destroy(none_tagged);
    cairo_surface_destroy(fogra);
}

class TiffPlacement : public DocPerCaseTest {};

TEST_F(TiffPlacement, AssigningAnotherPressRepaintsExistingLinksAndEmbeds)
{
    auto const gracol = Colors::CMS::Profile::create_from_uri(GRACOL);
    auto const fogra = Colors::CMS::Profile::create_from_uri(FOGRA);
    if (!gracol || !fogra) GTEST_SKIP() << "CoatedGRACoL2006.icc and CoatedFOGRA39.icc are needed";

    Shape s;
    s.planar = PLANARCONFIG_SEPARATE;
    s.spp = 5;
    s.extras = {EXTRASAMPLE_UNASSALPHA};
    auto const bytes = make_tiff(s, {
        0, 0, 0, 0, 255,  128, 60, 110, 40, 255,  0, 0, 0, 0, 0,  255, 0, 0, 0, 64,
        0, 0, 0, 255, 255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255,
    });
    auto const pixels = read_tiff(bytes);
    ASSERT_TRUE(pixels);
    IO::TempFilename file("proof-linked-XXXXXX.tif");
    ASSERT_FALSE(file.get_filename().empty());
    ASSERT_TRUE(std::ofstream(file.get_filename(), std::ios::binary).write(bytes.data(), bytes.size()));
    std::string const uri = Glib::filename_to_uri(file.get_filename());
    std::string const embedded = "data:image/tiff;base64," + Glib::Base64::encode(bytes);
    auto doc = SPDocument::createNewDocFromMem(
        "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='2'>"
        "<image id='link' width='4' height='2' href='" + Glib::Markup::escape_text(uri).raw() + "'/>"
        "<image id='embed' x='4' width='4' height='2' href='" + embedded + "'/></svg>");
    ASSERT_TRUE(doc);
    auto assign = [&](auto const &profile) {
        auto error = Colors::DocumentColors::assign(doc.get(), Colors::Space::Type::CMYK, profile,
                                                   Colors::RenderingIntent::RELATIVE_COLORIMETRIC);
        EXPECT_TRUE(error.empty()) << error;
        DocumentUndo::done(doc.get(), RC_("Undo", "Assign press"), "");
        doc->ensureUpToDate();
    };
    assign(gracol);

    // Keep the same drawing alive through the change and the history steps.
    Drawing drawing;
    unsigned const key = SPItem::display_key_new(1);
    drawing.setRoot(doc->getRoot()->invoke_show(drawing, key, SP_ITEM_SHOW_DISPLAY));
    drawing.setCacheBudget(2u << 20);
    auto check = [&](auto const &profile) {
        doc->ensureUpToDate();
        drawing.update();
        auto const area = Geom::IntRect::from_xywh(0, 0, 8, 2);
        auto page = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, 8, 2);
        {
            DrawingSurface surface(page->cobj(), area.min());
            DrawingContext context(surface);
            drawing.render(context, area);
        }
        page->flush();
        auto *expected = raster_surface(*pixels, profile);
        ASSERT_TRUE(expected);
        for (int y = 0; y < 2; ++y) {
            auto const *row = page->get_data() + y * page->get_stride();
            auto const *ref = cairo_image_surface_get_data(expected) + y * cairo_image_surface_get_stride(expected);
            EXPECT_EQ(std::memcmp(row, ref, 16), 0) << "linked row " << y;
            EXPECT_EQ(std::memcmp(row + 16, ref, 16), 0) << "embedded row " << y;
        }
        cairo_surface_destroy(expected);
        auto *link = cast<SPImage>(doc->getObjectById("link"));
        auto *embed = cast<SPImage>(doc->getObjectById("embed"));
        ASSERT_TRUE(link && !link->missing && link->href);
        ASSERT_TRUE(embed && !embed->missing && embed->href);
        EXPECT_EQ(link->href, uri);
        EXPECT_EQ(embed->href, embedded);
    };
    check(gracol);
    assign(fogra);
    check(fogra);
    EXPECT_TRUE(DocumentUndo::undo(doc.get()));
    check(gracol);
    EXPECT_TRUE(DocumentUndo::redo(doc.get()));
    check(fogra);
    doc->getRoot()->invoke_hide(key);
}

TEST(TiffPixels, UntaggedCutoutsKeepTheirAlphaAndPremultiplyOnce)
{
    for (auto model : {PHOTOMETRIC_MINISBLACK, PHOTOMETRIC_RGB}) {
        bool const gray = model == PHOTOMETRIC_MINISBLACK;
        for (auto bits : {8, 16}) {
            for (auto layout : {PLANARCONFIG_CONTIG, PLANARCONFIG_SEPARATE}) {
                SCOPED_TRACE(testing::Message() << model << " " << bits << " " << layout);
                Shape s;
                s.photometric = model;
                s.planar = layout;
                s.bits = bits;
                s.spp = gray ? 2 : 4;
                s.extras = {EXTRASAMPLE_UNASSALPHA};
                std::vector<std::uint8_t> p(8 * s.spp);
                p[0] = 200;
                if (!gray) {
                    p[1] = 120;
                    p[2] = 40;
                }
                p[s.spp - 1] = 128;
                if (bits == 16) {
                    std::vector<std::uint16_t> words;
                    for (auto v : p) words.push_back(v * 257);
                    p = bytes16(words);
                }
                auto const data = make_tiff(s, p);
                std::unique_ptr<Pixbuf> pb(Pixbuf::create_from_buffer(data, 0, "cutout.tif", {}));
                ASSERT_TRUE(pb);
                auto const *row = reinterpret_cast<std::uint32_t const *>(
                    cairo_image_surface_get_data(pb->getSurfaceRaw()));
                EXPECT_EQ(row[0], gray ? 0x80646464u : 0x80643c14u);
                EXPECT_EQ(row[1], 0u);
            }
        }
    }
}

TEST(TiffPixels, APixbufOfACmykTiffKeepsItsTransparency)
{
    auto gracol = Colors::CMS::Profile::create_from_uri(GRACOL);
    if (!gracol) GTEST_SKIP() << "CoatedGRACoL2006.icc not installed";
    Shape s;
    s.spp = 5;
    s.extras.push_back(EXTRASAMPLE_ASSOCALPHA);
    std::vector<std::uint8_t> px(8 * 5, 0);
    px[4] = 255; // the first pixel opaque, no ink; the rest transparent
    auto const data = make_tiff(s, px);
    std::unique_ptr<Pixbuf> pb(Pixbuf::create_from_buffer(data, 0, "picture.tif", gracol));
    ASSERT_TRUE(pb);
    EXPECT_EQ(pb->width(), 4);
    EXPECT_EQ(pb->height(), 2);
    auto *surface = pb->getSurfaceRaw();
    auto const *row = reinterpret_cast<std::uint32_t const *>(cairo_image_surface_get_data(surface));
    EXPECT_EQ(row[0] >> 24, 255u);
    EXPECT_EQ(row[1], 0u); // transparent, not a white box
}

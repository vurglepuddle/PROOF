// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: a placed picture's own pixels, shown. See raster-pixels.h.
 */

#include "raster-pixels.h"
#include "config.h"

#ifdef HAVE_JPEG
#include <csetjmp>
#include <jpeglib.h>
#endif

#include <lcms2.h>
#include <map>
#include <tuple>
#include <glib.h>

#include "colors/cms/profile.h"
#include "colors/cms/transform.h"
#include "colors/document-colors.h"

namespace Inkscape {

std::optional<RasterPixels> read_cmyk_jpeg(std::string_view bytes)
{
#ifdef HAVE_JPEG
    if (!bytes.starts_with("\xff\xd8") || bytes.size() > G_MAXULONG) return {};
    // libjpeg's default fatal error handler exits the application. Keep all
    // mutable state on the heap and create no owning objects across a jump.
    struct Reader {
        jpeg_decompress_struct jpeg{};
        jpeg_error_mgr errors{};
        std::jmp_buf jump;
        RasterPixels result;
        ~Reader() { jpeg_destroy_decompress(&jpeg); }
    };
    auto reader = std::make_unique<Reader>();
    auto &jpeg = reader->jpeg;
    jpeg.err = jpeg_std_error(&reader->errors);
    jpeg.client_data = reader.get();
    reader->errors.error_exit = [](j_common_ptr p) {
        std::longjmp(static_cast<Reader *>(p->client_data)->jump, 1);
    };
    if (setjmp(reader->jump)) return {};
    jpeg_create_decompress(&jpeg);
    jpeg_mem_src(&jpeg, reinterpret_cast<unsigned char const *>(bytes.data()), bytes.size());
    if (jpeg_read_header(&jpeg, TRUE) != JPEG_HEADER_OK || jpeg.data_precision != 8 ||
        (jpeg.jpeg_color_space != JCS_CMYK && jpeg.jpeg_color_space != JCS_YCCK)) return {};
    jpeg.out_color_space = JCS_CMYK;
    if (!jpeg_start_decompress(&jpeg) || jpeg.output_components != 4) return {};
    auto &pixels = reader->result;
    pixels.model = RasterPixels::Model::CMYK;
    pixels.width = jpeg.output_width;
    pixels.height = jpeg.output_height;
    auto stride = std::size_t(pixels.width) * 4;
    if (!stride || pixels.height > G_MAXINT / stride) return {};
    pixels.colour.resize(stride * pixels.height);
    while (jpeg.output_scanline < pixels.height) {
        auto row = pixels.colour.data() + jpeg.output_scanline * stride;
        if (!jpeg_read_scanlines(&jpeg, &row, 1)) return {};
    }
    // Adobe JPEG samples measure remaining light. PDF uses the matching Decode array.
    if (jpeg.saw_Adobe_marker || jpeg.jpeg_color_space == JCS_YCCK) {
        for (auto &v : pixels.colour) v = 255 - v;
    }
    jpeg_finish_decompress(&jpeg);
    return std::move(pixels);
#else
    return {};
#endif
}

unsigned raster_profile_channels(std::string_view bytes)
{
    auto profile = cmsOpenProfileFromMem(bytes.data(), bytes.size());
    if (!profile) return 0;
    auto const space = cmsGetColorSpace(profile);
    cmsCloseProfile(profile);
    return space == cmsSigRgbData ? 3 : space == cmsSigGrayData ? 1 : space == cmsSigCmykData ? 4 : 0;
}

namespace {
cmsHTRANSFORM embedded_transform(RasterPixels const &pixels, Colors::RenderingIntent intent)
{
    using Handle = std::unique_ptr<void, decltype(&cmsDeleteTransform)>;
    using Key = std::tuple<std::string, unsigned, unsigned, Colors::RenderingIntent>;
    // Thread-local handles avoid sharing LittleCMS's mutable pixel cache across render threads.
    // Bound the cache; image loading performs conversion once, never on each canvas draw.
    static thread_local std::map<Key, Handle> cache;
    Key key{pixels.profile, pixels.channels(), pixels.bits, intent};
    if (auto it = cache.find(key); it != cache.end()) return it->second.get();
    auto input = cmsOpenProfileFromMem(pixels.profile.data(), pixels.profile.size());
    if (!input) return nullptr;
    unsigned const channels = cmsGetColorSpace(input) == cmsSigRgbData ? 3 :
                              cmsGetColorSpace(input) == cmsSigGrayData ? 1 : 0;
    if (channels != pixels.channels()) { cmsCloseProfile(input); return nullptr; }
    auto srgb = Colors::CMS::Profile::create_srgb();
    auto const format = channels == 1 ? (pixels.bits == 16 ? TYPE_GRAY_16 : TYPE_GRAY_8)
                                     : (pixels.bits == 16 ? TYPE_RGB_16 : TYPE_RGB_8);
    auto transform = cmsCreateTransform(input, format, srgb->getHandle(), TYPE_RGB_8,
        Colors::CMS::Transform::lcms_intent(intent), Colors::CMS::Transform::lcms_bpc(intent));
    cmsCloseProfile(input);
    if (!transform) return nullptr;
    if (cache.size() >= 32) cache.erase(cache.begin());
    cache.emplace(std::move(key), Handle(transform, cmsDeleteTransform));
    return transform;
}
} // namespace

cairo_surface_t *raster_surface(RasterPixels const &pixels, std::shared_ptr<Colors::CMS::Profile> profile,
                                Colors::RenderingIntent intent)
{
    bool const cmyk = pixels.model == RasterPixels::Model::CMYK;
    cmsHTRANSFORM transform = nullptr;
    if (cmyk) {
        // A linked profile never decides what press these numbers preview on.
        if (!profile) profile = Colors::DocumentColors::workingProfile(Colors::Space::Type::CMYK);
        if (profile && profile->getHandle()) {
            auto srgb = Colors::CMS::Profile::create_srgb();
            transform = cmsCreateTransform(profile->getHandle(), pixels.bits == 16 ? TYPE_CMYK_16 : TYPE_CMYK_8,
                                           srgb->getHandle(), TYPE_RGB_8, Colors::CMS::Transform::lcms_intent(intent),
                                           Colors::CMS::Transform::lcms_bpc(intent));
            if (!transform) return nullptr;
        }
    }
    if (!cmyk && !pixels.profile.empty()) {
        transform = embedded_transform(pixels, intent);
        if (!transform) {
            g_warning("Could not apply the picture's embedded RGB/gray profile.");
            return nullptr;
        }
    }
    auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, int(pixels.width), int(pixels.height));
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        if (cmyk && transform) cmsDeleteTransform(transform);
        cairo_surface_destroy(surface);
        return nullptr;
    }
    cairo_surface_flush(surface);
    auto *data = cairo_image_surface_get_data(surface);
    int const stride = cairo_image_surface_get_stride(surface);
    unsigned const channels = pixels.channels();
    std::size_t const row_bytes = std::size_t(pixels.width) * channels * pixels.bits / 8;
    // A sample at 8 bits.
    auto sample = [&](std::uint8_t const *row, std::size_t i) -> std::uint32_t {
        return pixels.bits == 16 ? reinterpret_cast<std::uint16_t const *>(row)[i] >> 8 : row[i];
    };
    std::vector<std::uint8_t> rgb(std::size_t(pixels.width) * 3);
    for (std::uint32_t y = 0; y < pixels.height; ++y) {
        auto const *in = pixels.colour.data() + y * row_bytes;
        if (transform) {
            cmsDoTransform(transform, in, rgb.data(), pixels.width);
        } else {
            for (std::uint32_t x = 0; x < pixels.width; ++x) {
                for (unsigned k = 0; k < 3; ++k) {
                    auto v = sample(in, std::size_t(x) * channels + (channels == 1 ? 0 : k));
                    // Same uncalibrated formula as DeviceCMYK vector paint if
                    // neither a document nor a working profile is available.
                    if (cmyk) v = ((255 - v) * (255 - sample(in, 4 * x + 3)) + 127) / 255;
                    rgb[x * 3 + k] = std::uint8_t(v);
                }
            }
        }
        auto *row = reinterpret_cast<std::uint32_t *>(data + std::size_t(y) * stride);
        for (std::uint32_t x = 0; x < pixels.width; ++x) {
            std::uint32_t a = 255;
            if (!pixels.alpha.empty()) {
                std::size_t const i = std::size_t(y) * pixels.width + x;
                a = pixels.bits == 16 ? reinterpret_cast<std::uint16_t const *>(pixels.alpha.data())[i] >> 8
                                      : pixels.alpha[i];
            }
            auto premultiply = [a](std::uint32_t v) { return (v * a + 127) / 255; };
            row[x] = (a << 24) | (premultiply(rgb[x * 3]) << 16) | (premultiply(rgb[x * 3 + 1]) << 8) |
                     premultiply(rgb[x * 3 + 2]);
        }
    }
    if (cmyk && transform) cmsDeleteTransform(transform);
    cairo_surface_mark_dirty(surface);
    return surface;
}

} // namespace Inkscape

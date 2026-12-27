// SPDX-License-Identifier: GPL-2.0-or-later
#include "rgb-jpeg.h"
#include "config.h"

#include <new>

#ifdef HAVE_JPEG
#include <csetjmp>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <utility>
#include <jpeglib.h>
#endif

namespace Inkscape::Extension::Internal::PdfBuilder {

static std::optional<std::vector<std::uint8_t>> encode_jpeg(std::span<std::uint8_t const> source,
                                                            int width, int height, int quality, bool gray)
try {
#ifdef HAVE_JPEG
    int const channels = gray ? 1 : 3;
    if ((quality != 60 && quality != 80 && quality != 95) ||
        width <= 0 || height <= 0 || width > JPEG_MAX_DIMENSION || height > JPEG_MAX_DIMENSION ||
        width > 16 * 1024 * 1024 / height || source.size() != std::size_t(width * height * channels)) return {};

    // libjpeg's default error handler exits the application. Keep mutable
    // state on the heap and no owners between setjmp and a possible jump.
    struct Writer {
        jpeg_compress_struct jpeg{};
        jpeg_error_mgr errors{};
        jpeg_destination_mgr dest{};
        std::jmp_buf jump;
        std::vector<std::uint8_t> bytes;
        ~Writer() { jpeg_destroy_compress(&jpeg); }
    };
    auto writer = std::make_unique<Writer>();
    auto &jpeg = writer->jpeg;
    auto &dest = writer->dest;
    jpeg.err = jpeg_std_error(&writer->errors);
    jpeg.client_data = writer.get();
    writer->errors.error_exit = [](j_common_ptr p) {
        std::longjmp(static_cast<Writer *>(p->client_data)->jump, 1);
    };
    if (setjmp(writer->jump)) return {};
    jpeg_create_compress(&jpeg);

    // jpeg_mem_dest grows without a limit. Start small, cap the stream at
    // 64 MiB and abandon any suspended write. Never throw through libjpeg.
    writer->bytes.resize(4096);
    jpeg.dest = &dest;
    dest.next_output_byte = writer->bytes.data();
    dest.free_in_buffer = writer->bytes.size();
    dest.init_destination = [](j_compress_ptr) {};
    dest.term_destination = [](j_compress_ptr) {};
    dest.empty_output_buffer = [](j_compress_ptr p) -> boolean {
        auto &bytes = static_cast<Writer *>(p->client_data)->bytes;
        auto const full = bytes.size();
        if (full >= 64 * 1024 * 1024) return FALSE;
        try {
            bytes.resize(2 * full);
        } catch (std::bad_alloc const &) {
            return FALSE;
        }
        p->dest->next_output_byte = bytes.data() + full;
        p->dest->free_in_buffer = full;
        return TRUE;
    };

    jpeg.image_width = width;
    jpeg.image_height = height;
    jpeg.input_components = channels;
    jpeg.in_color_space = gray ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_set_defaults(&jpeg);
    jpeg_set_quality(&jpeg, quality, TRUE);
    for (int i = 0; i < jpeg.num_components; ++i) {
        jpeg.comp_info[i].h_samp_factor = jpeg.comp_info[i].v_samp_factor = 1;
    }
    jpeg_start_compress(&jpeg, TRUE);
    while (jpeg.next_scanline < jpeg.image_height) {
        // The scanline API predates const. It only reads the caller's row.
        auto row = const_cast<JSAMPLE *>(source.data() + jpeg.next_scanline * width * channels);
        if (jpeg_write_scanlines(&jpeg, &row, 1) != 1) return {};
    }
    jpeg_finish_compress(&jpeg);
    writer->bytes.resize(writer->bytes.size() - dest.free_in_buffer);
    return std::move(writer->bytes);
#else
    return {};
#endif
} catch (std::bad_alloc const &) {
    return {};
}

std::optional<std::vector<std::uint8_t>> encode_rgb_jpeg(std::span<std::uint8_t const> source,
                                                       int width, int height, int quality)
{
    return encode_jpeg(source, width, height, quality, false);
}

std::optional<std::vector<std::uint8_t>> encode_gray_jpeg(std::span<std::uint8_t const> source,
                                                        int width, int height, int quality)
{
    return encode_jpeg(source, width, height, quality, true);
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

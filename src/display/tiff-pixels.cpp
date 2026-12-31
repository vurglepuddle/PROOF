// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: a TIFF's own pixels, for the screen and for print. See tiff-pixels.h.
 */

#include "tiff-pixels.h"
#include "picture-channels.h"
#include "cmyk-tiff-peak.h"
#include "gray-profile-tiff.h"
#include "util/scope_exit.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <limits>
#include <tiffio.h>
#include <vector>
#include <zlib.h>

namespace Inkscape {
namespace {

/// The most pixels read from one picture: 1 GiB of 8-bit CMYK and more.
constexpr std::uint64_t MAX_PIXELS = std::uint64_t(1) << 28;

struct Memory
{
    std::string_view data;
    toff_t at = 0;
};

tmsize_t read_memory(thandle_t h, void *buf, tmsize_t size)
{
    auto &m = *static_cast<Memory *>(h);
    if (size < 0 || m.at >= m.data.size()) return 0;
    auto const n = std::min<toff_t>(toff_t(size), m.data.size() - m.at);
    std::memcpy(buf, m.data.data() + m.at, n);
    m.at += n;
    return tmsize_t(n);
}

tmsize_t write_memory(thandle_t, void *, tmsize_t) { return 0; }

toff_t seek_memory(thandle_t h, toff_t off, int whence)
{
    auto &m = *static_cast<Memory *>(h);
    toff_t base = whence == SEEK_CUR ? m.at : whence == SEEK_END ? m.data.size() : 0;
    m.at = base + off;
    return m.at;
}

int close_memory(thandle_t) { return 0; }
toff_t size_memory(thandle_t h) { return static_cast<Memory *>(h)->data.size(); }
int map_memory(thandle_t, void **, toff_t *) { return 0; }
void unmap_memory(thandle_t, void *, toff_t) {}

/// libtiff's errors land here; Photoshop's own tags make it warn, which is said nowhere.
int quiet(TIFF *, void *, char const *, char const *, va_list) { return 1; }
int keep_error(TIFF *, void *user, char const *, char const *fmt, va_list ap)
{
    if (auto *error = static_cast<std::string *>(user); error && error->empty()) {
        char text[256];
        std::vsnprintf(text, sizeof(text), fmt, ap);
        *error = text;
    }
    return 1;
}

struct Closer
{
    void operator()(TIFF *t) const { TIFFClose(t); }
};
using Tiff = std::unique_ptr<TIFF, Closer>;

Tiff open(Memory &memory, std::string *error)
{
    auto *options = TIFFOpenOptionsAlloc();
    TIFFOpenOptionsSetErrorHandlerExtR(options, keep_error, error);
    TIFFOpenOptionsSetWarningHandlerExtR(options, quiet, nullptr);
    TIFFOpenOptionsSetMaxSingleMemAlloc(options, tmsize_t(1) << 31);
    Tiff tif(TIFFClientOpenExt("picture", "rm", &memory, read_memory, write_memory, seek_memory, close_memory,
                               size_memory, map_memory, unmap_memory, options));
    TIFFOpenOptionsFree(options);
    return tif;
}

bool fail(std::string *error, char const *why)
{
    if (error && error->empty()) *error = why;
    return false;
}

// libtiff returns decoded samples in native byte order. Stream rows or
// tiles into the final colour and alpha buffers. A separate-plane TIFF
// needs only one block of one plane in scratch space, even with extras.
bool read_samples(TIFF *tif, RasterPixels &out, unsigned spp, unsigned colours, int alpha_at,
                  bool separate, std::string *error)
{
    auto const w = out.width, h = out.height;
    bool const tiled = TIFFIsTiled(tif);
    std::uint32_t bw = w, bh = 1;
    if (tiled) {
        if (!TIFFGetField(tif, TIFFTAG_TILEWIDTH, &bw) || !TIFFGetField(tif, TIFFTAG_TILELENGTH, &bh) ||
            !bw || !bh || std::uint64_t(bw) * bh > MAX_PIXELS) {
            return fail(error, "invalid TIFF tile size");
        }
    }
    std::size_t const bytes = out.bits / 8;
    std::size_t const step = (separate ? 1 : spp) * bytes;
    auto const block_size = tiled ? TIFFTileSize64(tif) : TIFFScanlineSize64(tif);
    if (block_size != std::uint64_t(bw) * bh * step || block_size > (std::uint64_t(1) << 31)) {
        return fail(error, "invalid TIFF sample block size");
    }

    std::vector<std::uint8_t> block(block_size);
    std::size_t const pixels = std::size_t(w) * h;
    out.colour.resize(pixels * colours * bytes);
    if (alpha_at >= 0) out.alpha.resize(pixels * bytes);
    auto const planes = separate ? spp : 1u;
    for (unsigned plane = 0; plane < planes; ++plane) {
        bool const alpha = static_cast<int>(plane) == alpha_at;
        if (separate && plane >= colours && !alpha) continue; // counted in left_out
        for (std::uint32_t y = 0; y < h; y += bh) {
            for (std::uint32_t x = 0; x < w; x += bw) {
                if (tiled) {
                    auto const read = TIFFReadTile(tif, block.data(), x, y, 0, plane);
                    if (read < 0 || std::uint64_t(read) != block_size) return fail(error, "a tile can't be read");
                } else if (TIFFReadScanline(tif, block.data(), y, plane) != 1) {
                    return fail(error, "a row can't be read");
                }

                // Ignore padding in the last tile at the right and bottom.
                auto const width = std::min(bw, w - x), height = std::min(bh, h - y);
                for (std::uint32_t row = 0; row < height; ++row) {
                    std::size_t const first = std::size_t(y + row) * w + x;
                    auto const *source = block.data() + std::size_t(row) * bw * step;
                    auto *dest = out.colour.data() + first * colours * bytes;
                    if (separate && alpha) {
                        std::memcpy(out.alpha.data() + first * bytes, source, width * bytes);
                    } else if (step == colours * bytes) {
                        std::memcpy(dest, source, width * step);
                    } else {
                        for (std::uint32_t i = 0; i < width; ++i, source += step, dest += colours * bytes) {
                            std::memcpy(dest + plane * bytes, source, separate ? bytes : colours * bytes);
                            if (!separate && alpha_at >= 0) {
                                std::memcpy(out.alpha.data() + (first + i) * bytes, source + alpha_at * bytes, bytes);
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}

// The alpha plane can follow all the colours. Divide it out only when
// every required block is present.
template <typename T>
void unpremultiply(RasterPixels &out, unsigned colours)
{
    auto *colour = reinterpret_cast<T *>(out.colour.data());
    auto const *alpha = reinterpret_cast<T const *>(out.alpha.data());
    constexpr double top = std::numeric_limits<T>::max();
    for (std::size_t i = 0; i < out.alpha.size() / sizeof(T); ++i) {
        for (unsigned k = 0; k < colours; ++k, ++colour) {
            *colour = alpha[i] ? T(std::min(top, std::round(*colour * top / alpha[i]))) : T(0);
        }
    }
}

} // namespace

bool looks_like_tiff(std::string_view data)
{
    return data.size() >= 8 && (data.substr(0, 4) == std::string_view("II*\0", 4) ||
                                data.substr(0, 4) == std::string_view("MM\0*", 4));
}

PictureChannels tiff_channels(std::string_view data)
{
    if (!looks_like_tiff(data)) return PictureChannels::Ordinary;
    Memory memory{data};
    auto tif = open(memory, nullptr);
    if (!tif) return PictureChannels::Ordinary;
    std::uint16_t model = 0, spp = 0, inks = INKSET_CMYK;
    TIFFGetField(tif.get(), TIFFTAG_PHOTOMETRIC, &model);
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_SAMPLESPERPIXEL, &spp);
    unsigned colours = 0;
    switch (model) {
        case PHOTOMETRIC_MINISBLACK: case PHOTOMETRIC_MINISWHITE: colours = 1; break;
        case PHOTOMETRIC_RGB: colours = 3; break;
        case PHOTOMETRIC_SEPARATED:
            TIFFGetFieldDefaulted(tif.get(), TIFFTAG_INKSET, &inks);
            if (inks != INKSET_CMYK) return PictureChannels::OtherInks;
            colours = 4;
            break;
        default: return PictureChannels::Ordinary;
    }
    if (spp <= colours) return PictureChannels::Ordinary;
    std::uint16_t count = 0;
    std::uint16_t *types = nullptr;
    if (spp == colours + 1 && TIFFGetField(tif.get(), TIFFTAG_EXTRASAMPLES, &count, &types) &&
        count == 1 && (types[0] == EXTRASAMPLE_ASSOCALPHA || types[0] == EXTRASAMPLE_UNASSALPHA)) {
        return PictureChannels::Ordinary;
    }
    return PictureChannels::Extra;
}

bool is_cmyk_tiff(std::string_view data)
{
    return cmyk_tiff_profile(data).has_value();
}

bool is_plain_gray_tiff(std::string_view data)
{
    if (!looks_like_tiff(data)) return false;
    Memory memory{data};
    auto tif = open(memory, nullptr);
    if (!tif) return false;
    std::uint16_t photometric = 0, bits = 0, orientation = 0;
    std::uint32_t size = 0;
    void *profile = nullptr;
    return TIFFGetField(tif.get(), TIFFTAG_PHOTOMETRIC, &photometric) && photometric == PHOTOMETRIC_MINISBLACK &&
           TIFFGetFieldDefaulted(tif.get(), TIFFTAG_BITSPERSAMPLE, &bits) && bits == 8 &&
           TIFFGetFieldDefaulted(tif.get(), TIFFTAG_ORIENTATION, &orientation) && orientation == ORIENTATION_TOPLEFT &&
           !TIFFGetField(tif.get(), TIFFTAG_ICCPROFILE, &size, &profile);
}

std::optional<std::string> cmyk_tiff_profile(std::string_view data)
{
    if (!looks_like_tiff(data)) return {};
    Memory memory{data};
    auto tif = open(memory, nullptr);
    if (!tif) return {};
    std::uint16_t photometric = 0, inkset = INKSET_CMYK;
    TIFFGetField(tif.get(), TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_INKSET, &inkset);
    if (photometric != PHOTOMETRIC_SEPARATED || inkset != INKSET_CMYK) return {};
    std::uint32_t icc_size = 0;
    void *icc = nullptr;
    if (TIFFGetField(tif.get(), TIFFTAG_ICCPROFILE, &icc_size, &icc) && icc && icc_size) {
        return std::string(static_cast<char const *>(icc), icc_size);
    }
    return std::string();
}

std::string tiff_embedded_profile(std::string_view data, std::uint16_t *orientation)
{
    if (!looks_like_tiff(data)) return {};
    Memory memory{data};
    auto tif = open(memory, nullptr);
    if (!tif) return {};
    if (orientation) TIFFGetFieldDefaulted(tif.get(), TIFFTAG_ORIENTATION, orientation);
    std::uint32_t size = 0;
    void *profile = nullptr;
    if (TIFFGetField(tif.get(), TIFFTAG_ICCPROFILE, &size, &profile) && profile && size) {
        return {static_cast<char const *>(profile), size};
    }
    return {};
}

std::optional<RasterPixels> read_tiff(std::string_view data, std::string *error, bool *separate_planes)
{
    if (separate_planes) *separate_planes = false;
    if (!looks_like_tiff(data)) {
        fail(error, "it isn't a TIFF");
        return {};
    }
    Memory memory{data};
    std::string libtiff_error;
    auto tif = open(memory, &libtiff_error);
    if (!tif) {
        fail(error, libtiff_error.empty() ? "it can't be opened" : libtiff_error.c_str());
        return {};
    }
    RasterPixels out;
    std::uint16_t bits = 0, spp = 0, photometric = 0, planar = PLANARCONFIG_CONTIG, format = SAMPLEFORMAT_UINT;
    std::uint16_t inkset = INKSET_CMYK;
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_PLANARCONFIG, &planar);
    bool const separate = planar == PLANARCONFIG_SEPARATE;
    if (separate_planes) *separate_planes = separate;
    if (!TIFFGetField(tif.get(), TIFFTAG_IMAGEWIDTH, &out.width) ||
        !TIFFGetField(tif.get(), TIFFTAG_IMAGELENGTH, &out.height) ||
        !TIFFGetField(tif.get(), TIFFTAG_PHOTOMETRIC, &photometric)) {
        fail(error, "it lacks its size or colour model");
        return {};
    }
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_SAMPLESPERPIXEL, &spp);
    if (separate) {
        std::uint16_t orientation = ORIENTATION_TOPLEFT;
        TIFFGetFieldDefaulted(tif.get(), TIFFTAG_ORIENTATION, &orientation);
        if (orientation != ORIENTATION_TOPLEFT) {
            fail(error, "its separate planes need an orientation transform");
            return {};
        }
    }
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_SAMPLEFORMAT, &format);
    TIFFGetFieldDefaulted(tif.get(), TIFFTAG_INKSET, &inkset);
    unsigned colours = 0;
    switch (photometric) {
        case PHOTOMETRIC_MINISBLACK: out.model = RasterPixels::Model::Gray; colours = 1; break;
        case PHOTOMETRIC_RGB: out.model = RasterPixels::Model::RGB; colours = 3; break;
        case PHOTOMETRIC_SEPARATED:
            if (inkset != INKSET_CMYK) {
                fail(error, "its inks aren't CMYK");
                return {};
            }
            out.model = RasterPixels::Model::CMYK;
            colours = 4;
            break;
        default:
            fail(error, "its colour model isn't gray, RGB or CMYK");
            return {};
    }
    if ((bits != 8 && bits != 16) || format != SAMPLEFORMAT_UINT) {
        fail(error, "its samples aren't 8 or 16 bits");
        return {};
    }
    if (spp < colours || (!separate && planar != PLANARCONFIG_CONTIG)) {
        fail(error, "invalid TIFF channel count or layout");
        return {};
    }
    if (!out.width || !out.height || std::uint64_t(out.width) * out.height > MAX_PIXELS) {
        fail(error, "it is empty or too large");
        return {};
    }
    out.bits = bits;
    // The first extra sample that is its transparency; the others are left out.
    int alpha_at = -1;
    std::uint16_t extras = 0;
    std::uint16_t *kinds = nullptr;
    if (spp > colours && TIFFGetField(tif.get(), TIFFTAG_EXTRASAMPLES, &extras, &kinds)) {
        for (std::uint16_t i = 0; i < extras && colours + i < spp; ++i) {
            if (alpha_at < 0 && (kinds[i] == EXTRASAMPLE_ASSOCALPHA || kinds[i] == EXTRASAMPLE_UNASSALPHA)) {
                alpha_at = int(colours + i);
                out.premultiplied = kinds[i] == EXTRASAMPLE_ASSOCALPHA;
            }
        }
    }
    out.left_out = spp - colours - (alpha_at >= 0 ? 1 : 0);
    std::uint32_t icc_size = 0;
    void *icc = nullptr;
    if (TIFFGetField(tif.get(), TIFFTAG_ICCPROFILE, &icc_size, &icc) && icc && icc_size) {
        out.profile.assign(static_cast<char const *>(icc), icc_size);
    }
    if (!read_samples(tif.get(), out, spp, colours, alpha_at, separate, error)) return {};
    if (out.premultiplied) {
        if (bits == 8) unpremultiply<std::uint8_t>(out, colours);
        else unpremultiply<std::uint16_t>(out, colours);
    }
    return out;
}

// A PDF stream can be longer than the ICC profile declared in its header.
// Never pass through trailing data, an incomplete profile or a different model.
static bool gray_profile_header(std::string_view profile)
{
    if (profile.size() < 132 || profile.size() > MAX_GRAY_PROFILE_BYTES || profile.size() % 4 ||
        profile.substr(16, 4) != "GRAY" || profile.substr(36, 4) != "acsp") return false;
    std::uint32_t length = 0;
    for (unsigned char byte : profile.substr(0, 4)) length = (length << 8) | byte;
    return length == profile.size();
}

static std::string samples_header(std::uint32_t w, std::uint32_t h, int channels, bool with_alpha, bool wide,
                                  std::string_view profile, std::size_t strip_bytes);

static std::optional<std::string> encode_samples(std::uint32_t w, std::uint32_t h, std::string_view colour, int channels,
                                                 std::string_view alpha, std::string_view profile, bool wide = false)
{
    std::uint64_t const pixels = std::uint64_t(w) * h;
    if (!pixels || pixels > MAX_PIXELS || (channels != 1 && channels != 4)) return {};
    if (channels != 1 || !gray_profile_header(profile)) profile = {};
    unsigned const bytes = wide ? 2 : 1;
    auto const size = pixels * channels * bytes;
    if (colour.size() < size) return {};
    bool const with_alpha = alpha.size() >= pixels * bytes;
    std::uint16_t const spp = channels + (with_alpha ? 1 : 0);
    auto raw = colour.substr(0, size);
    std::string interleaved;
    if (with_alpha) {
        interleaved.resize(pixels * spp * bytes);
        for (std::uint64_t i = 0; i < pixels; ++i) {
            auto *pixel = interleaved.data() + i * spp * bytes;
            std::copy_n(colour.data() + i * channels * bytes, channels * bytes, pixel);
            std::copy_n(alpha.data() + i * bytes, bytes, pixel + channels * bytes);
        }
        raw = interleaved;
    }
    uLongf len = compressBound(raw.size());
    std::string z(len, '\0');
    if (compress2(reinterpret_cast<Bytef *>(z.data()), &len, reinterpret_cast<Bytef const *>(raw.data()), raw.size(),
                  3) != Z_OK) {
        return {};
    }
    z.resize(len);

    auto out = samples_header(w, h, channels, with_alpha, wide, profile, z.size());
    if (out.empty()) return {};
    out += z;
    return out;
}

static std::string samples_header(std::uint32_t w, std::uint32_t h, int channels, bool with_alpha, bool wide,
                                  std::string_view profile, std::size_t strip_bytes)
{
    std::uint16_t const spp = channels + (with_alpha ? 1 : 0);
    struct Entry
    {
        std::uint16_t tag, type;
        std::uint32_t count, value;
    };
    constexpr std::uint16_t SHORT = 3, LONG = 4;
    bool const cmyk = channels == 4;
    std::vector<Entry> e = {{256, LONG, 1, w},        {257, LONG, 1, h},
                            {258, SHORT, spp, 0},     {259, SHORT, 1, 8}, // Adobe Deflate
                            {262, SHORT, 1, cmyk ? 5u : 1u}, {273, LONG, 1, 0}, // separated, or black at 0
                            {277, SHORT, 1, spp},     {278, LONG, 1, h},
                            {279, LONG, 1, std::uint32_t(strip_bytes)}, {284, SHORT, 1, 1}};
    if (cmyk) e.push_back({332, SHORT, 1, 1});                            // InkSet: CMYK
    if (with_alpha) e.push_back({338, SHORT, 1, 2});                      // unassociated alpha
    if (!profile.empty()) e.push_back({TIFFTAG_ICCPROFILE, TIFF_UNDEFINED, std::uint32_t(profile.size()), 0});
    std::uint32_t const ifd = 8;
    std::uint32_t const bits = ifd + 2 + 12 * std::uint32_t(e.size()) + 4;
    std::uint32_t const after_bits = bits + (spp > 2 ? 2 * spp : 0);
    if (!profile.empty()) e.back().value = after_bits;
    std::uint32_t const strip = after_bits + std::uint32_t(profile.size());
    if (strip_bytes > std::numeric_limits<std::uint32_t>::max() - strip) return {};
    // Up to two shorts fit in the entry itself (TIFF 6.0, section 2).
    unsigned const depth = wide ? 16 : 8;
    e[2].value = spp > 2 ? bits : spp == 1 ? depth : depth | (depth << 16);
    e[5].value = strip;

    std::string out = "II";
    auto put16 = [&](std::uint16_t v) {
        out.push_back(char(v & 0xff));
        out.push_back(char(v >> 8));
    };
    auto put32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(char((v >> (8 * i)) & 0xff));
    };
    put16(42);
    put32(ifd);
    put16(std::uint16_t(e.size()));
    for (auto const &x : e) {
        put16(x.tag);
        put16(x.type);
        put32(x.count);
        if (x.type == SHORT && x.count == 1) {
            put16(std::uint16_t(x.value));
            put16(0);
        } else {
            put32(x.value);
        }
    }
    put32(0);
    if (spp > 2) for (int i = 0; i < spp; ++i) put16(depth);
    out += profile;
    return out;
}

std::optional<double> cmyk_tiff_peak(std::string_view data, std::uint32_t expected_width,
                                     std::uint32_t expected_height)
{
    if (!expected_width || !expected_height || expected_width > MAX_CMYK_TIFF_DIMENSION ||
        expected_height > MAX_CMYK_TIFF_DIMENSION || data.size() > MAX_CMYK_TIFF_BYTES ||
        std::uint64_t(expected_width) * expected_height > MAX_CMYK_TIFF_PIXELS) return {};

    // Only our own opaque, single-strip CMYK layout. Compare every byte
    // before the Deflate stream without following offsets in arbitrary TIFFs.
    static auto const header_bytes = samples_header(1, 1, 4, false, false, {}, 0).size();
    if (data.size() <= header_bytes) return {};
    auto const matches = [&](bool wide) {
        return data.substr(0, header_bytes) == samples_header(expected_width, expected_height, 4, false, wide,
                                                             {}, data.size() - header_bytes);
    };
    bool const wide = !matches(false);
    if (wide && !matches(true)) return {};
    data.remove_prefix(header_bytes);

    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) return {};
    auto cleanup = scope_exit([&] { inflateEnd(&stream); });
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());

    auto const samples = expected_width * 4;
    auto const row_bytes = samples * (wide ? 2u : 1u);
    std::vector<Bytef> row(row_bytes + 1);
    auto const sample = [&](unsigned i) -> std::uint32_t {
        // device16_tiff always writes little-endian, already adjusted for Decode.
        return wide ? row[2 * i] | (std::uint32_t(row[2 * i + 1]) << 8) : row[i];
    };
    std::uint32_t peak = 0;
    for (std::uint32_t y = 0; y < expected_height; ++y) {
        // Give the final row one extra byte to detect unexpected samples
        // and require a complete stream, including its checksum.
        bool const last = y + 1 == expected_height;
        stream.next_out = row.data();
        stream.avail_out = row_bytes + (last ? 1u : 0u);
        auto const status = inflate(&stream, last ? Z_FINISH : Z_NO_FLUSH);
        if (last ? status != Z_STREAM_END || stream.avail_out != 1 || stream.avail_in
                 : status != Z_OK || stream.avail_out) return {};
        for (unsigned i = 0; i < samples; i += 4) {
            peak = std::max(peak, sample(i) + sample(i + 1) + sample(i + 2) + sample(i + 3));
        }
    }
    return 100.0 * peak / (wide ? 65535 : 255);
}

std::optional<std::string> samples_tiff(std::uint32_t w, std::uint32_t h, std::string_view colour, int channels,
                                        std::string_view alpha)
{
    return encode_samples(w, h, colour, channels, alpha, {});
}

std::optional<std::string> device16_tiff(std::uint32_t w, std::uint32_t h, std::string big_endian,
                                         unsigned channels, unsigned inverted, std::string alpha,
                                         std::string_view gray_profile)
{
    auto const pixels = std::uint64_t(w) * h;
    if ((channels != 1 && channels != 4) || (inverted >> channels) || !pixels || pixels > MAX_PIXELS ||
        big_endian.size() != pixels * channels * 2 || (!alpha.empty() && alpha.size() != pixels * 2)) return {};
    // Our retained TIFF uses little-endian samples on all hosts.
    for (std::size_t i = 0; i < big_endian.size();) {
        for (unsigned c = 0; c < channels; ++c, i += 2) {
            auto const flip = (inverted & (1u << c)) ? 0xff : 0;
            auto const high = big_endian[i];
            big_endian[i] = char(big_endian[i + 1] ^ flip);
            big_endian[i + 1] = char(high ^ flip);
        }
    }
    for (std::size_t i = 0; i < alpha.size(); i += 2) std::swap(alpha[i], alpha[i + 1]);
    return encode_samples(w, h, big_endian, channels, alpha, gray_profile, true);
}

std::optional<std::string> gray_profile_tiff(std::uint32_t w, std::uint32_t h, std::string_view colour,
                                             std::string_view alpha, std::string_view profile)
{
    return encode_samples(w, h, colour, 1, alpha, profile);
}

} // namespace Inkscape

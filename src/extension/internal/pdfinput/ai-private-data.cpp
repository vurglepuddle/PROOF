// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: read Adobe Illustrator's native records from an .ai file. See ai-private-data.h.
 */
#include "ai-private-data.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

#include <glib.h>
#include <zlib.h>
#include <zstd.h>

#include <Object.h>
#include <PDFDoc.h>
#include <Page.h>
#include <Stream.h>
#include <goo/GooString.h>

#include "io/sys.h"
#include "poppler-transition-api.h"

namespace Inkscape::Extension::Internal {
namespace {

constexpr std::string_view ZSTD_MARKER = "%AI24_ZStandard_Data";
constexpr std::string_view ZLIB_MARKER = "%AI12_CompressedData";
constexpr std::size_t MAX_COMPRESSED = 512u * 1024 * 1024;

// Only the bytes through the requested marker count toward the limit. The
// decoder may have returned a much larger chunk containing artwork as well.
bool append_records(AiNativeRecords &out, char const *data, std::size_t size, std::string_view stop_marker,
                    std::size_t limit, std::string &error)
{
    auto const before = out.text.size();
    auto const take = std::min(size, limit - before);
    out.text.append(data, take);
    if (!stop_marker.empty()) {
        auto const from = before > stop_marker.size() ? before - stop_marker.size() : 0;
        if (auto const pos = out.text.find(stop_marker, from); pos != std::string::npos) {
            out.text.resize(pos + stop_marker.size());
            out.stopped_early = true;
            return true;
        }
    }
    if (take < size) {
        error = "Illustrator data exceeds the size limit";
        return false;
    }
    return true;
}

/// Skip whitespace between a compression marker and its payload.
std::size_t payload_start(std::string const &data, std::size_t after_marker)
{
    while (after_marker < data.size() && g_ascii_isspace(data[after_marker])) {
        ++after_marker;
    }
    return after_marker;
}

bool decode_zstd(std::string const &data, std::size_t start, AiNativeRecords &out, std::string_view stop_marker,
                 std::size_t limit, std::string &error)
{
    auto stream = std::unique_ptr<ZSTD_DStream, decltype(&ZSTD_freeDStream)>(ZSTD_createDStream(), ZSTD_freeDStream);
    if (!stream) {
        error = "Zstandard decoder unavailable";
        return false;
    }
    ZSTD_initDStream(stream.get());
    std::vector<char> buffer(ZSTD_DStreamOutSize());
    ZSTD_inBuffer in{data.data() + start, data.size() - start, 0};
    // A frame that says how much it holds: room for it at once, where growing by halves
    // would for a while take twice the memory of records of several hundred megabytes.
    if (auto const size = ZSTD_getFrameContentSize(in.src, in.size);
        stop_marker.empty() && size != ZSTD_CONTENTSIZE_UNKNOWN && size != ZSTD_CONTENTSIZE_ERROR &&
        size <= limit - out.text.size()) {
        out.text.reserve(out.text.size() + static_cast<std::size_t>(size));
    }
    // A full output buffer means the decoder may still hold data, even with no input left.
    bool full = false;
    while (in.pos < in.size || full) {
        ZSTD_outBuffer chunk{buffer.data(), buffer.size(), 0};
        auto const result = ZSTD_decompressStream(stream.get(), &chunk, &in);
        if (ZSTD_isError(result)) {
            error = std::string("Zstandard data is damaged: ") + ZSTD_getErrorName(result);
            return false;
        }
        if (!append_records(out, buffer.data(), chunk.pos, stop_marker, limit, error)) return false;
        if (out.stopped_early) return true;
        full = chunk.pos == chunk.size;
        if (result == 0) {
            // A frame ended. Illustrator pads with zeros; anything else is another frame.
            while (in.pos < in.size && static_cast<char const *>(in.src)[in.pos] == 0) {
                ++in.pos;
            }
            if (in.pos == in.size) return true;
            ZSTD_initDStream(stream.get());
        }
    }
    // Even a missing checksum byte can leave all the artwork in the output.
    // Only a frame end certifies the complete stream.
    error = "Zstandard data is incomplete";
    return false;
}

bool decode_zlib(std::string const &data, std::size_t start, AiNativeRecords &out, std::string_view stop_marker,
                 std::size_t limit, std::string &error)
{
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) {
        error = "zlib decoder unavailable";
        return false;
    }
    std::vector<char> buffer(256 * 1024);
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data() + start));
    zs.avail_in = static_cast<uInt>(data.size() - start);
    int status = Z_OK;
    while (status == Z_OK) {
        zs.next_out = reinterpret_cast<Bytef *>(buffer.data());
        zs.avail_out = static_cast<uInt>(buffer.size());
        status = inflate(&zs, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END) {
            inflateEnd(&zs);
            error = "zlib data is damaged";
            return false;
        }
        auto const produced = buffer.size() - zs.avail_out;
        if (!append_records(out, buffer.data(), produced, stop_marker, limit, error)) {
            inflateEnd(&zs);
            return false;
        }
        if (out.stopped_early) break;
    }
    inflateEnd(&zs);
    return true;
}

/// Join page 1's AIPrivateDataN (or AIPDFPrivateDataN) streams in numeric order.
std::optional<std::string> pdf_private_data(std::string const &path, std::string &error)
{
    auto doc = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
    if (!doc || !doc->isOk() || doc->getNumPages() < 1) {
        error = "not a readable PDF-based Illustrator file";
        return {};
    }
    auto page = doc->getPage(1);
    auto piece_info = page ? page->getPieceInfo() : nullptr;
    if (!piece_info) {
        error = "no Illustrator data (saved without PDF compatibility, or not from Illustrator)";
        return {};
    }
    auto illustrator = piece_info->lookup("Illustrator");
    if (!illustrator.isDict()) {
        error = "no Illustrator data in this PDF";
        return {};
    }
    auto priv = illustrator.getDict()->lookup("Private");
    if (!priv.isDict()) {
        error = "no Illustrator private data in this PDF";
        return {};
    }
    for (auto prefix : {"AIPrivateData", "AIPDFPrivateData"}) {
        // Some versions omit NumBlock. Count the numbered keys themselves
        // so a gap or non-stream cannot quietly turn a prefix into a file.
        int count = 0;
        for (int i = 0; i < priv.getDict()->getLength(); ++i) {
            std::string_view key = priv.getDict()->getKey(i);
            if (!key.starts_with(prefix)) continue;
            key.remove_prefix(std::string_view(prefix).size());
            if (!key.empty() && key.find_first_not_of("0123456789") == std::string_view::npos) ++count;
        }
        if (!count) continue;
        if (count > 100000) {
            error = "Illustrator data has too many blocks";
            return {};
        }
        std::string joined;
        for (int index = 1; index <= count; ++index) {
            auto block = priv.getDict()->lookup(std::string(prefix) + std::to_string(index));
            if (!block.isStream()) {
                error = "Illustrator data block is missing";
                return {};
            }
            auto stream = block.getStream();
#if POPPLER_CHECK_VERSION(26, 0, 0)
            if (!stream->rewind()) {
                error = "Illustrator data block could not be read";
                return {};
            }
#else
            stream->reset();
#endif
            unsigned char buf[65536];
            int got;
            while ((got = stream->doGetChars(sizeof(buf), buf)) > 0) {
                if (joined.size() + got > MAX_COMPRESSED) {
                    error = "Illustrator data exceeds the size limit";
                    return {};
                }
                joined.append(reinterpret_cast<char const *>(buf), got);
            }
            stream->close();
            if (got < 0) {
                error = "Illustrator data block could not be read";
                return {};
            }
        }
        return joined;
    }
    error = "no Illustrator data blocks found";
    return {};
}

} // namespace

std::optional<AiNativeRecords> read_ai_native_records(std::string const &path, std::string_view stop_marker,
                                                      std::size_t limit, std::string &error)
{
    // UTF-8 safe open: plain std::ifstream cannot open non-ASCII paths on Windows.
    auto file = std::unique_ptr<FILE, decltype(&std::fclose)>(Inkscape::IO::fopen_utf8name(path.c_str(), "rb"),
                                                              std::fclose);
    char head[8] = {};
    if (!file || std::fread(head, 1, sizeof(head), file.get()) != sizeof(head)) {
        error = "file could not be read";
        return {};
    }
    AiNativeRecords out;

    if (std::string_view(head, 5) != "%PDF-") {
        // Illustrator 8 and older: the file is PostScript records.
        if (std::string_view(head, 4) != "%!PS") {
            error = "not an Illustrator file";
            return {};
        }
        out.encoding = "PostScript";
        if (!append_records(out, head, sizeof(head), stop_marker, limit, error)) return {};
        if (out.stopped_early) return out;
        std::vector<char> buffer(256 * 1024);
        while (auto const got = std::fread(buffer.data(), 1, buffer.size(), file.get())) {
            if (!append_records(out, buffer.data(), got, stop_marker, limit, error)) return {};
            if (out.stopped_early) return out;
        }
        if (std::ferror(file.get())) {
            error = "Illustrator file could not be read completely";
            return {};
        }
        return out;
    }
    file.reset();

    auto data = pdf_private_data(path, error);
    if (!data) {
        return {};
    }
    // The compressed data may follow plain header comments and a thumbnail (CS-era files
    // put the marker kilobytes in); the header is part of the records.
    auto const zstd_at = data->find(ZSTD_MARKER);
    auto const zlib_at = data->find(ZLIB_MARKER);
    auto const at = std::min(zstd_at, zlib_at);
    if (at == std::string::npos) {
        out.encoding = "plain";
        if (stop_marker.empty()) {
            if (data->size() > limit) {
                error = "Illustrator data exceeds the size limit";
                return {};
            }
            out.text = std::move(*data);
        } else if (!append_records(out, data->data(), data->size(), stop_marker, limit, error)) {
            return {};
        }
    } else {
        bool const zstd = at == zstd_at;
        out.encoding = zstd ? "AI24 Zstandard" : "AI12 zlib";
        if (!append_records(out, data->data(), at, stop_marker, limit, error)) return {};
        if (out.stopped_early) return out;
        auto const start = payload_start(*data, at + (zstd ? ZSTD_MARKER : ZLIB_MARKER).size());
        auto decode = zstd ? decode_zstd : decode_zlib;
        if (!decode(*data, start, out, stop_marker, limit, error)) return {};
    }
    return out;
}

} // namespace Inkscape::Extension::Internal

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

#include "extension/internal/ai/ai-native-lexer.h"
#include "io/sys.h"
#include "util/scope_exit.h"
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
        auto const pos = stop_marker.starts_with('%') ? AiNative::find_line_marker(out.text, stop_marker, from)
                                                       : out.text.find(stop_marker, from);
        if (pos != std::string::npos) {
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

// Keep a single decoded string for the lexer. Feed each private block straight
// to the decoder instead of retaining a second copy of all the compressed data.
class PrivateDecoder
{
public:
    PrivateDecoder(AiNativeRecords &out, std::string_view marker, std::size_t limit,
                   std::string &error, AiOpenProgress const *progress)
        : _out(out), _marker(marker), _limit(limit), _error(error), _progress(progress)
    {}

    ~PrivateDecoder() { if (_inflating) inflateEnd(&_zs); }

    bool feed(std::string_view bytes)
    {
        if (_kind != Header) return payload(bytes);
        // The compression marker can straddle two buffers, even two PDF
        // objects. The comments and thumbnail before it are part of the art.
        _header.append(bytes);
        auto const zstd = _header.find(ZSTD_MARKER);
        auto const zlib = _header.find(ZLIB_MARKER);
        auto const at = std::min(zstd, zlib);
        if (at == std::string::npos) {
            constexpr auto keep = std::max(ZSTD_MARKER.size(), ZLIB_MARKER.size()) - 1;
            if (_header.size() <= keep) return true;
            auto const count = _header.size() - keep;
            if (!append(_header.data(), count)) return false;
            _header.erase(0, count);
            return true;
        }
        _kind = at == zstd ? Zstd : Zlib;
        _out.encoding = _kind == Zstd ? "AI24 Zstandard" : "AI12 zlib";
        if (!append(_header.data(), at)) return false;
        if (_out.stopped_early) return true;
        auto const start = at + (_kind == Zstd ? ZSTD_MARKER : ZLIB_MARKER).size();
        return payload(std::string_view(_header).substr(start));
    }

    bool finish()
    {
        if (_kind == Header) {
            _out.encoding = "plain";
            return append(_header.data(), _header.size());
        }
        if (!_complete) {
            _error = _kind == Zstd ? "Zstandard data is incomplete" : "zlib data is incomplete";
            return false;
        }
        return true;
    }

private:
    enum { Header, Zstd, Zlib } _kind = Header;
    AiNativeRecords &_out;
    std::string_view const _marker;
    std::size_t const _limit;
    std::string &_error;
    AiOpenProgress const *_progress;
    std::string _header;
    std::vector<char> _buffer;
    std::unique_ptr<ZSTD_DStream, decltype(&ZSTD_freeDStream)> _stream{nullptr, ZSTD_freeDStream};
    z_stream _zs{};
    bool _inflating = false;
    bool _complete = false;

    bool append(char const *data, std::size_t n)
    {
        if (_progress) _progress->throw_if_cancelled();
        return append_records(_out, data, n, _marker, _limit, _error);
    }

    bool payload(std::string_view bytes)
    {
        if (_buffer.empty()) {
            while (!bytes.empty() && g_ascii_isspace(bytes.front())) bytes.remove_prefix(1);
            if (bytes.empty()) return true;
            if (_kind == Zstd) {
                _stream.reset(ZSTD_createDStream());
                if (!_stream) {
                    _error = "Zstandard decoder unavailable";
                    return false;
                }
                ZSTD_initDStream(_stream.get());
                _buffer.resize(ZSTD_DStreamOutSize());
                // Reserve once for large frames that declare their decoded size.
                auto const size = ZSTD_getFrameContentSize(bytes.data(), bytes.size());
                if (_marker.empty() && size != ZSTD_CONTENTSIZE_UNKNOWN && size != ZSTD_CONTENTSIZE_ERROR &&
                    size <= _limit - _out.text.size()) {
                    _out.text.reserve(_out.text.size() + static_cast<std::size_t>(size));
                }
            } else {
                if (inflateInit(&_zs) != Z_OK) {
                    _error = "zlib decoder unavailable";
                    return false;
                }
                _inflating = true;
                _buffer.resize(256 * 1024);
            }
        }
        return _kind == Zstd ? decode_zstd(bytes) : decode_zlib(bytes);
    }

    bool decode_zstd(std::string_view bytes)
    {
        ZSTD_inBuffer in{bytes.data(), bytes.size(), 0};
        bool full = false;
        while (in.pos < in.size || full) {
            if (_complete) {
                // Illustrator pads complete frames with zero bytes.
                while (in.pos < in.size && bytes[in.pos] == 0) ++in.pos;
                if (in.pos == in.size) break;
                ZSTD_initDStream(_stream.get());
            }
            ZSTD_outBuffer chunk{_buffer.data(), _buffer.size(), 0};
            auto const status = ZSTD_decompressStream(_stream.get(), &chunk, &in);
            if (ZSTD_isError(status)) {
                _error = std::string("Zstandard data is damaged: ") + ZSTD_getErrorName(status);
                return false;
            }
            if (!append(_buffer.data(), chunk.pos)) return false;
            if (_out.stopped_early) return true;
            // A full buffer can leave unflushed output even with no input left.
            _complete = status == 0;
            full = !_complete && chunk.pos == chunk.size;
        }
        return true;
    }

    bool decode_zlib(std::string_view bytes)
    {
        _zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(bytes.data()));
        _zs.avail_in = static_cast<uInt>(bytes.size());
        while (!_complete) {
            _zs.next_out = reinterpret_cast<Bytef *>(_buffer.data());
            _zs.avail_out = static_cast<uInt>(_buffer.size());
            auto const status = inflate(&_zs, Z_NO_FLUSH);
            if (status == Z_BUF_ERROR && !_zs.avail_in) break; // waiting for the next block
            if (status != Z_OK && status != Z_STREAM_END) {
                _error = "zlib data is damaged";
                return false;
            }
            if (!append(_buffer.data(), _buffer.size() - _zs.avail_out)) return false;
            if (_out.stopped_early) return true;
            _complete = status == Z_STREAM_END;
            if (!_zs.avail_in && _zs.avail_out) break;
        }
        return true;
    }
};

/// Read page 1's AIPrivateDataN (or AIPDFPrivateDataN) streams in numeric order.
bool pdf_private_data(std::string const &path, AiNativeRecords &out, std::string_view stop_marker,
                      std::size_t limit, std::string &error, AiOpenProgress const *progress)
{
    auto doc = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
    if (!doc || !doc->isOk() || doc->getNumPages() < 1) {
        error = "not a readable PDF-based Illustrator file";
        return false;
    }
    auto page = doc->getPage(1);
    auto piece_info = page ? page->getPieceInfo() : nullptr;
    if (!piece_info) {
        error = "no Illustrator data (saved without PDF compatibility, or not from Illustrator)";
        return false;
    }
    auto illustrator = piece_info->lookup("Illustrator");
    if (!illustrator.isDict()) {
        error = "no Illustrator data in this PDF";
        return false;
    }
    auto priv = illustrator.getDict()->lookup("Private");
    if (!priv.isDict()) {
        error = "no Illustrator private data in this PDF";
        return false;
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
            return false;
        }
        PrivateDecoder decoder(out, stop_marker, limit, error, progress);
        std::size_t received = 0;
        for (int index = 1; index <= count; ++index) {
            if (progress) progress->throw_if_cancelled();
            auto block = priv.getDict()->lookup(std::string(prefix) + std::to_string(index));
            if (!block.isStream()) {
                error = "Illustrator data block is missing";
                return false;
            }
            auto stream = block.getStream();
#if POPPLER_CHECK_VERSION(26, 0, 0)
            if (!stream->rewind()) {
                error = "Illustrator data block could not be read";
                return false;
            }
#else
            stream->reset();
#endif
            auto close = scope_exit([&] { stream->close(); });
            unsigned char buf[65536];
            int got;
            while ((got = stream->doGetChars(sizeof(buf), buf)) > 0) {
                received += got;
                if (received > MAX_COMPRESSED) {
                    error = "Illustrator data exceeds the size limit";
                    return false;
                }
                if (progress) progress->throw_if_cancelled();
                if (!decoder.feed({reinterpret_cast<char const *>(buf), static_cast<std::size_t>(got)})) return false;
                if (out.stopped_early) return true;
            }
            if (got < 0) {
                error = "Illustrator data block could not be read";
                return false;
            }
        }
        return decoder.finish();
    }
    error = "no Illustrator data blocks found";
    return false;
}

} // namespace

std::optional<AiNativeRecords> read_ai_native_records(std::string const &path, std::string_view stop_marker,
                                                      std::size_t limit, std::string &error,
                                                      AiOpenProgress const *progress)
{
    if (progress) progress->throw_if_cancelled();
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
            if (progress) progress->throw_if_cancelled();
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

    if (!pdf_private_data(path, out, stop_marker, limit, error, progress)) return {};
    return out;
}

} // namespace Inkscape::Extension::Internal

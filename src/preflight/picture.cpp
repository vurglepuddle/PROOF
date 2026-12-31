// SPDX-License-Identifier: GPL-2.0-or-later
#include "preflight/picture.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <2geom/affine.h>
#include <glib/gstdio.h>

#include "display/cairo-utils.h"
#include "display/picture-channels.h"
#include "display/psd-pixels.h"
#include "display/tiff-pixels.h"
#include "document.h"
#include "io/link-policy.h"
#include "object/sp-image.h"
#include "object/uri.h"
#include "style.h"
#include "util/uri.h"
#include "xml/href-attribute-helper.h"
#include "xml/node.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace Inkscape::Preflight {

std::optional<PictureResolution> measure_picture(SPImage const &image, Geom::Affine const &tr, double output_scale)
{
    if (!image.pixbuf) return {};
    auto const w = image.pixbuf->width(), h = image.pixbuf->height();
    if (w <= 0 || h <= 0 || !std::isfinite(output_scale) || output_scale <= 0) return {};
    for (unsigned i = 0; i < 6; ++i) if (!std::isfinite(tr[i])) return {};

    // The PDF paints the fitted rectangle, then clips it to the viewport.
    // Cropping a picture leaves the sample spacing unchanged.
    auto const viewport = image.bbox(Geom::identity(), SPItem::GEOMETRIC_BBOX);
    if (!viewport) return {};
    auto const fitted = image.get_paintbox(w, h, viewport);
    if (!fitted || !std::isfinite(fitted->left()) || !std::isfinite(fitted->top())) return {};
    auto const sx = fitted->width() / w, sy = fitted->height() / h;
    if (!std::isfinite(sx) || !std::isfinite(sy) || sx <= 0 || sy <= 0) return {};

    // 2Geom uses row vectors. Each pair below is one sample step in
    // document pixels. Translation and the PDF's Y flip do not affect PPI.
    // Scale by a power of two so normalization cannot turn exactly parallel
    // directions into an apparently very high resolution.
    int exponent = 0;
    std::frexp(std::max({std::abs(tr[0]), std::abs(tr[1]), std::abs(tr[2]), std::abs(tr[3])}), &exponent);
    auto const scaled = [&](unsigned i) { return std::ldexp(static_cast<long double>(tr[i]), -exponent); };
    auto const a = scaled(0), b = scaled(1), c = scaled(2), d = scaled(3);
    auto const largest = (std::hypot(a * sx + d * sy, b * sx - c * sy) +
                          std::hypot(a * sx - d * sy, b * sx + c * sy)) / 2;
    if (!std::isfinite(largest) || largest <= 0) return {};
    // Computing the smaller value by subtraction loses precision for
    // almost parallel steps. A rank-deficient map has no finite PPI range.
    auto const bc = b * c;
    auto const det = std::fma(a, d, -bc) + std::fma(-b, c, bc);
    auto const smallest = std::abs(det) * (sx / largest) * sy;
    if (!(smallest > 0)) return {};
    auto const factor = std::ldexp(96.L / output_scale, -exponent);
    double const low = static_cast<double>(factor / largest), high = static_cast<double>(factor / smallest);
    if (!std::isfinite(low) || !std::isfinite(high) || low <= 0 || high <= 0) return {};
    return PictureResolution{w, h, low, high};
}

namespace {

using State = SPImage::RetainedState;
using Issue = PictureIssue;
using Model = PictureModel;

// These are headers of pictures already decoded by SPImage. Never infer
// a print model from the RGB values of the displayed pixels.
Model jpeg_model(std::string_view bytes)
{
    bytes.remove_prefix(2);
    while (bytes.size() >= 4 && static_cast<unsigned char>(bytes.front()) == 0xff) {
        bytes.remove_prefix(1);
        while (!bytes.empty() && static_cast<unsigned char>(bytes.front()) == 0xff) bytes.remove_prefix(1);
        if (bytes.size() < 3) break;
        auto const marker = static_cast<unsigned char>(bytes[0]);
        if (marker == 0xda || marker == 0xd9) break;
        auto const length = std::size_t(std::uint8_t(bytes[1])) * 256 + std::uint8_t(bytes[2]);
        if (length < 2 || length >= bytes.size()) break;
        if (marker >= 0xc0 && marker <= 0xc2 && length >= 8) {
            switch (bytes[8]) { // Number of components in the frame header.
                case 1: return Model::Gray;
                case 3: return Model::RGB;
                case 4: return Model::CMYK;
            }
            break;
        }
        bytes.remove_prefix(length + 1);
    }
    return Model::Unknown;
}

// Inspect only scalar fields in a complete directory in the prefix. A
// missing preview must never trigger a full TIFF decode during Preflight.
struct TiffHeader {
    Model model = Model::Unknown;
    bool other_inks = false;
};

TiffHeader tiff_header(std::string_view bytes)
{
    if (!looks_like_tiff(bytes)) return {};
    bool const little = bytes[0] == 'I';
    auto const word = [&](std::size_t i) -> unsigned {
        return unsigned(std::uint8_t(bytes[i + !little])) | (unsigned(std::uint8_t(bytes[i + little])) << 8);
    };
    std::size_t const offset = word(little ? 4 : 6) | (word(little ? 6 : 4) << 16);
    if (offset < 8 || offset > bytes.size() - 2) return {};
    auto const count = word(offset);
    if (count > (bytes.size() - offset - 2) / 12) return {};
    auto model = Model::Unknown;
    bool other_inks = false;
    for (unsigned i = 0; i < count; ++i) {
        auto const pos = offset + 2 + 12 * i;
        auto const tag = word(pos);
        if (tag != 262 && tag != 332) continue;
        if (word(pos + 2) != 3 || word(pos + (little ? 4 : 6)) != 1 || word(pos + (little ? 6 : 4)) != 0) {
            return {};
        }
        auto const value = word(pos + 8);
        if (tag == 332 && value != 1) other_inks = true;
        if (tag == 262) {
            if (value == 1) model = Model::Gray;
            if (value == 2) model = Model::RGB;
            if (value == 5) model = Model::CMYK;
        }
    }
    if (other_inks) return {Model::Unknown, model == Model::CMYK};
    return {model, false};
}

// An empty optional means even the presence of a raster is uncertain.
// In particular, placed PDFs and SVGs have a raster preview on the canvas.
std::optional<Model> raster_model(std::string_view bytes)
{
    if (bytes.size() >= 26 && bytes.starts_with("\x89PNG\r\n\x1a\n") && bytes.substr(12, 4) == "IHDR") {
        switch (bytes[25]) {
            case 0: case 4: return Model::Gray;
            case 2: case 6: return Model::RGB;
            default: return Model::Unknown; // Palette.
        }
    }
    if (bytes.starts_with("\xff\xd8")) return jpeg_model(bytes);
    if (looks_like_tiff(bytes)) return tiff_header(bytes).model;
    if (looks_like_psd(bytes)) {
        if (bytes[24] != 0) return Model::Unknown;
        switch (bytes[25]) {
            case 1: return Model::Gray;
            case 3: return Model::RGB;
            case 4: return Model::CMYK;
            default: return Model::Unknown;
        }
    }
    if (bytes.starts_with("BM") || bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a")) return Model::Unknown;
    return {};
}

using Prefix = std::array<unsigned char, 16384>;

bool local_file(std::string const &path, char const *base)
{
    // A read-only report must not initiate a network lookup, even when a
    // previously trusted share would be allowed during an explicit export.
    if (!IO::network_share(path).empty() || !IO::may_follow_link(path, base)) return false;
#ifdef _WIN32
    if (path.size() < 3 || !g_ascii_isalpha(path[0]) || path[1] != ':') return false;
    wchar_t const root[] = {static_cast<wchar_t>(path[0]), L':', L'\\', 0};
    if (GetDriveTypeW(root) == DRIVE_REMOTE) return false;
#endif
    return true;
}

std::optional<Issue> linked_source(SPImage const &image, std::string_view loaded, Prefix &buffer,
                                   std::string_view &source, bool &bytes_changed)
{
    auto const uri = image.getURI();
    if (!uri.hasScheme("file") || uri.getFragment() || uri.getQuery()) return Issue::BlockedLink;
    // Some filename converters discard a URI's host component.
    auto const address = uri.str();
    if (address.size() > 7 && !g_ascii_strncasecmp(address.c_str(), "file://", 7) && address[7] != '/') {
        return Issue::BlockedLink;
    }
    auto const path = uri.toNativeFilename();
    if (!local_file(path, image.document->getDocumentBase())) return Issue::BlockedLink;
    GStatBuf stat{};
    if (g_stat(path.c_str(), &stat) != 0) {
        return errno == ENOENT || errno == ENOTDIR ? Issue::MissingLink : Issue::Unreadable;
    }
    if (!g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR) || stat.st_size <= 0) return Issue::Unreadable;
    if (image.linkMissing() || !image.pixbuf) {
        // A non-CMYK ink set can fail to make a preview altogether.
        // Inspect only the same local, regular file and bounded prefix.
        std::unique_ptr<FILE, decltype(&std::fclose)> file(g_fopen(path.c_str(), "rb"), &std::fclose);
        if (file) {
            auto const n = std::fread(buffer.data(), 1, buffer.size(), file.get());
            if (tiff_header({reinterpret_cast<char const *>(buffer.data()), n}).other_inks) {
                return Issue::OtherInks;
            }
        }
        return Issue::Unreadable;
    }
    auto const &original = image.pixbuf->originalPath();
    bool const metadata_changed = (!original.empty() && original != path) ||
        (image.pixbuf->modificationTime() && image.pixbuf->modificationTime() != stat.st_mtime);
    bool const retained = image.getRepr()->attribute("proof:samples") && !loaded.empty();
    if (metadata_changed && !retained) return Issue::ChangedLink;
    auto mismatch = [&] {
        bytes_changed = true;
        return Issue::ChangedLink;
    };
    if (!loaded.empty() && loaded.size() != std::uint64_t(stat.st_size)) return mismatch();

    std::unique_ptr<FILE, decltype(&std::fclose)> file(g_fopen(path.c_str(), "rb"), &std::fclose);
    if (!file) return Issue::Unreadable;
    auto const n = std::fread(buffer.data(), 1, buffer.size(), file.get());
    if (std::ferror(file.get()) || !n) return Issue::Unreadable;
    source = {reinterpret_cast<char const *>(buffer.data()), n};
    if (!loaded.empty() && !loaded.starts_with(source)) return mismatch();

    // Only the exact same display bytes can vouch for the retained TIFF.
    // Compare in bounded chunks and decline very large linked sources.
    if (retained) {
        if (loaded.size() > (16u << 20)) return metadata_changed ? Issue::ChangedLink : Issue::UnassessedContent;
        source = loaded.substr(0, n);
        loaded.remove_prefix(n);
        while (!loaded.empty()) {
            auto const count = std::min(loaded.size(), buffer.size());
            if (std::fread(buffer.data(), 1, count, file.get()) != count) return Issue::Unreadable;
            if (loaded.compare(0, count, reinterpret_cast<char const *>(buffer.data()), count)) return mismatch();
            loaded.remove_prefix(count);
        }
        if (std::fgetc(file.get()) != EOF) return mismatch();
        if (std::ferror(file.get())) return Issue::Unreadable;
        if (metadata_changed) return Issue::ChangedLink;
    }
    return {};
}

std::string_view embedded_source(char const *href, std::string_view loaded, Prefix &buffer)
{
    auto const [encoded, type] = extract_uri_data(href);
    if (type != Base64Data::RASTER) return {};
    if (!loaded.empty()) return loaded.substr(0, buffer.size());
    // Formats such as plain grey TIFF are not cached as MIME data.
    gsize n = 0;
    while (n < buffer.size() && encoded[n]) ++n;
    int state = 0;
    guint save = 0;
    auto const len = g_base64_decode_step(encoded, n, buffer.data(), &state, &save);
    return {reinterpret_cast<char const *>(buffer.data()), len};
}

} // namespace

PictureInspection inspect_picture(SPImage const &image, Geom::Affine const &tr, double output_scale)
{
    PictureInspection result;
    auto const node = image.getRepr();
    auto const href = node ? getHrefAttribute(*node).second : nullptr;
    result.linked = href && *href && g_ascii_strncasecmp(href, "data:", 5) != 0;
    auto const state = image.retainedState();
    if (state == State::Pending) {
        result.issues.push_back(Issue::UnassessedContent);
        return result;
    }
    if (state == State::Stale) result.issues.push_back(Issue::StaleSamples);
    if (state == State::Unreadable) result.issues.push_back(Issue::UnreadableSamples);
    if (!href || !*href || !image.document) {
        result.issues.push_back(Issue::Unreadable);
        return result;
    }
    if (!result.linked && (image.missing || !image.pixbuf)) {
        Prefix buffer;
        auto const source = embedded_source(href, {}, buffer);
        result.issues.push_back(tiff_header(source).other_inks ? Issue::OtherInks : Issue::Unreadable);
        return result;
    }

    gsize len = 0;
    std::string mime;
    auto const data = image.pixbuf && !image.missing ? image.pixbuf->getMimeData(len, mime) : nullptr;
    std::string_view const loaded = data ? std::string_view(reinterpret_cast<char const *>(data), len) : std::string_view{};
    Prefix buffer;
    std::string_view source;
    if (result.linked) {
        try {
            bool bytes_changed = false;
            if (auto issue = linked_source(image, loaded, buffer, source, bytes_changed)) {
                result.issues.push_back(*issue);
                // PDF export checks the bytes on disk. Only a previously
                // verified binding can be invalidated by a byte difference.
                // A new modification time alone proves no such change.
                bool const verified = state == State::Gray || state == State::RGB ||
                                      state == State::CMYK || state == State::Spot;
                if ((bytes_changed && verified) ||
                    (*issue == Issue::MissingLink && state != State::Absent &&
                     state != State::Stale && state != State::Unreadable)) {
                    result.issues.push_back(Issue::StaleSamples);
                }
                return result;
            }
        } catch (std::exception const &) {
            result.issues.push_back(Issue::Unreadable);
            return result;
        }
    } else {
        source = embedded_source(href, loaded, buffer);
    }
    if (image.pixbuf) {
        auto const stored = cairo_surface_get_user_data(image.pixbuf->getSurfaceRaw(), &picture_channels_key);
        auto const channels = static_cast<PictureChannels>(GPOINTER_TO_INT(stored));
        if (channels != PictureChannels::Ordinary || tiff_header(source).other_inks) {
            result.issues.push_back(channels == PictureChannels::Extra ? Issue::ExtraChannels : Issue::OtherInks);
            result.resolution = measure_picture(image, tr, output_scale);
            return result;
        }
    }
    auto const raster = raster_model(source);
    if (!raster) {
        result.issues.push_back(Issue::UnassessedContent);
        return result;
    }
    switch (state) {
        case State::Absent: result.model = *raster; break;
        case State::Gray: result.model = Model::Gray; break;
        case State::RGB: result.model = Model::RGB; break;
        case State::CMYK: result.model = Model::CMYK; break;
        case State::Spot:
            // A verified /All picture marks every plate, just like Registration paint.
            result.model = g_strcmp0(node->attribute("proof:ink"), "All") == 0 ? Model::Registration : Model::Spot;
            break;
        case State::Unassessed: result.issues.push_back(Issue::UnassessedContent); break;
        default: break; // Stale or unreadable samples leave the print colour unknown.
    }
    result.resolution = measure_picture(image, tr, output_scale);
    if (!result.resolution) result.issues.push_back(Issue::InvalidPlacement);
    // Reuse SPImage's verified binding. The displayed PNG alone cannot
    // establish a spot name, and mask artwork supplies coverage only.
    if (result.model == Model::Spot && result.resolution && image.style && image.style->opacity.value &&
        image.style->visibility.computed == SP_CSS_VISIBILITY_VISIBLE && !image.isHidden() && !image.isInMask()) {
        if (auto const name = node->attribute("proof:ink")) result.spot_name = name;
    }
    return result;
}

} // namespace Inkscape::Preflight

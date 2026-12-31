// SPDX-License-Identifier: GPL-2.0-or-later
#include "ink-plates.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <format>
#include <memory>
#include <set>
#include <system_error>
#include <vector>

#include <glib.h>
#include <glibmm/markup.h>
#include <tiffio.h>

#include "display/ink/plate-renderer.h"

namespace Inkscape::IO {
namespace {

using Ink::InkTile;
using Ink::RenderStatus;

constexpr std::size_t MAX_SIDE = 16384;
constexpr double MIN_DPI = 0.1, MAX_DPI = 1e6; // what a TIFF resolution holds with room to spare
constexpr float ROUNDING = 1e-4f;              // far below one 8-bit step

/// Whether a name from the document can stand in an XML attribute and reads as it is stored.
bool valid_name(std::string const &name)
{
    if (name.empty() || !g_utf8_validate(name.data(), static_cast<gssize>(name.size()), nullptr)) return false;
    for (auto p = name.c_str(); *p; p = g_utf8_next_char(p)) {
        auto const c = g_utf8_get_char(p);
        auto const type = g_unichar_type(c);
        bool const control = type == G_UNICODE_CONTROL || type == G_UNICODE_LINE_SEPARATOR ||
                             type == G_UNICODE_PARAGRAPH_SEPARATOR;
        bool const reorders = (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
        if (control || reorders || c == 0xfffe || c == 0xffff) return false;
    }
    return true;
}

/// Why this tile can't be written, or null.
char const *find_problem(InkTile const &tile, std::span<std::string const> names, double dpi)
{
    if (tile.status != RenderStatus::Complete && tile.status != RenderStatus::CompleteWithUnknown) {
        return "The ink tile was not rendered.";
    }
    if (!tile.width || !tile.height || tile.width > MAX_SIDE || tile.height > MAX_SIDE) {
        return "The ink tile is empty or too large.";
    }
    // These comparisons are written so that NaN fails them.
    if (!(dpi >= MIN_DPI && dpi <= MAX_DPI)) return "The resolution is out of range.";

    auto const pixels = tile.width * tile.height;
    if (tile.unknown.size() != pixels || tile.data.size() % pixels || tile.data.size() / pixels != tile.plates.size()) {
        return "The ink tile's data does not match its size.";
    }
    if (tile.plates.size() < Ink::FirstSpot) return "The ink tile lacks a process plate.";
    for (Ink::InkId id = Ink::Cyan; id < Ink::FirstSpot; ++id) {
        if (tile.plates[id] != id) return "The process plates are out of order.";
    }
    if (std::set(tile.plates.begin(), tile.plates.end()).size() != tile.plates.size()) {
        return "The ink tile has the same plate twice.";
    }
    if (names.size() != tile.plates.size()) return "The ink names do not match the plates.";
    if (!std::ranges::all_of(names, valid_name)) return "An ink name is empty or has characters that can't be shown.";

    if (!std::ranges::all_of(tile.data, [](float tint) { return tint >= -ROUNDING && tint <= 1 + ROUNDING; })) {
        return "The ink tile has a tint outside 0 to 1.";
    }
    auto const unknown = std::ranges::any_of(tile.unknown, [](auto u) { return u != 0; });
    if ((tile.status == RenderStatus::CompleteWithUnknown) != unknown) {
        return "The ink tile status disagrees with its unknown pixels.";
    }
    return nullptr;
}

// Set for one file at a time, so that libtiff prints nothing and other users keep their handlers.
int ignore_warning(TIFF *, void *, char const *, char const *, va_list) { return 1; }
int keep_first_error(TIFF *, void *user, char const *, char const *format, va_list arguments)
{
    if (auto &reason = *static_cast<std::string *>(user); reason.empty()) {
        char text[256];
        std::vsnprintf(text, sizeof(text), format, arguments);
        reason = text;
    }
    return 1;
}

struct CloseTiff { void operator()(TIFF *tif) const { TIFFClose(tif); } };
struct FreeOptions { void operator()(TIFFOpenOptions *options) const { TIFFOpenOptionsFree(options); } };
using Tiff = std::unique_ptr<TIFF, CloseTiff>;

/// `reason` must outlive the file.
Tiff create_tiff(std::filesystem::path const &path, std::string &reason)
{
    std::unique_ptr<TIFFOpenOptions, FreeOptions> const options(TIFFOpenOptionsAlloc());
    if (!options) return {};
    TIFFOpenOptionsSetErrorHandlerExtR(options.get(), keep_first_error, &reason);
    TIFFOpenOptionsSetWarningHandlerExtR(options.get(), ignore_warning, nullptr);
#ifdef _WIN32
    return Tiff(TIFFOpenWExt(path.c_str(), "w", options.get()));
#else
    return Tiff(TIFFOpenExt(path.c_str(), "w", options.get()));
#endif
}

/// Write one 8-bit plane of the tile's size. `sample` gives the value of a pixel by its index.
template <typename Sample>
bool write_plane(std::filesystem::path const &folder, std::string const &file, InkTile const &tile, double dpi,
                 int photometric, Sample const &sample, std::string &error)
{
    auto const width = static_cast<std::uint32_t>(tile.width);
    auto const height = static_cast<std::uint32_t>(tile.height);
    std::string reason;
    auto const owner = create_tiff(folder / file, reason);
    auto const tif = owner.get();

    bool ok = tif &&
              TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width) &&
              TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height) &&
              TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8) &&
              TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1) &&
              TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG) &&
              TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_NONE) &&
              TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, photometric) &&
              TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT) &&
              TIFFSetField(tif, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH) &&
              TIFFSetField(tif, TIFFTAG_XRESOLUTION, dpi) &&
              TIFFSetField(tif, TIFFTAG_YRESOLUTION, dpi) &&
              TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, 0));

    std::vector<std::uint8_t> row(width);
    for (std::uint32_t y = 0; ok && y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) row[x] = sample(std::size_t(y) * width + x);
        ok = TIFFWriteScanline(tif, row.data(), y, 0) == 1;
    }
    // TIFFClose can't report a failure. Write the last strip and the directory before it.
    ok = ok && TIFFWriteDirectory(tif);
    if (!ok) error = file + " can't be written" + (reason.empty() ? "." : ": " + reason);
    return ok;
}

std::string plate_file(std::size_t index) { return std::format("plate-{}.tif", index); }

/// Only the output order and ink names are portable across documents.
std::string manifest(InkTile const &tile, std::span<std::string const> names, double dpi,
                     Ink::ProcessCoverage const &coverage)
{
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    xml += std::format(R"(<plates width="{}" height="{}" status="{}" dpi="{}">)", tile.width, tile.height,
                       tile.status == RenderStatus::Complete ? "complete" : "partial", dpi);
    for (std::size_t i = 0; i < tile.plates.size(); ++i) {
        xml += std::format("\n  <plate file=\"{}\" name=\"{}\" index=\"{}\"/>", plate_file(i),
                           Glib::Markup::escape_text(names[i]).raw(), i);
    }
    xml += "\n  <unknown file=\"unknown.tif\"/>\n  ";
    xml += std::format(R"(<process-coverage assessed-pixels="{}" unknown-pixels="{}")",
                       coverage.assessed, coverage.unknown);
    if (auto const &peak = coverage.peak) {
        xml += std::format(R"( peak-percent="{}" peak-x="{}" peak-y="{}")", peak->percent, peak->x, peak->y);
    }
    return xml + "/>\n</plates>\n";
}

/// GLib writes a temporary file beside it and renames that, so the name never shows a partial file.
bool write_manifest(std::filesystem::path const &folder, std::string const &xml, std::string &error)
{
    auto const path = (folder / "plates.xml").u8string();
    GError *failure = nullptr;
    if (g_file_set_contents(reinterpret_cast<char const *>(path.c_str()), xml.data(),
                            static_cast<gssize>(xml.size()), &failure)) return true;
    error = std::string("plates.xml can't be written: ") + failure->message;
    g_error_free(failure);
    return false;
}

} // namespace

bool write_ink_plates(std::filesystem::path const &folder, Ink::InkTile const &tile,
                      std::span<std::string const> names, double dpi, std::string &error,
                      Ink::ProcessCoverage *summary)
try {
    error.clear();
    if (auto const problem = find_problem(tile, names, dpi)) {
        error = problem;
        return false;
    }

    auto const coverage = Ink::measure_process(tile);
    if (!coverage) {
        error = "The process ink levels could not be measured.";
        return false;
    }

    // One step both checks and creates. It makes no parents, and anything already there stops it, links too.
    std::error_code failure;
    if (!std::filesystem::create_directory(folder, failure)) {
        error = !failure || failure == std::errc::file_exists
                    ? "The folder for the plates already exists."
                    : "The folder for the plates can't be created. Its parent folder must exist and be writable.";
        return false;
    }

    // After a failure the files stay as they are. Without a manifest they are not a result.
    auto const pixels = tile.width * tile.height;
    for (std::size_t i = 0; i < tile.plates.size(); ++i) {
        auto const *plane = tile.data.data() + i * pixels;
        auto const tint = [plane](std::size_t pixel) {
            return static_cast<std::uint8_t>(std::lround(std::clamp(plane[pixel], 0.0f, 1.0f) * 255.0));
        };
        if (!write_plane(folder, plate_file(i), tile, dpi, PHOTOMETRIC_MINISWHITE, tint, error)) return false;
    }
    auto const unknown = [&tile](std::size_t pixel) -> std::uint8_t { return tile.unknown[pixel] ? 255 : 0; };
    if (!write_plane(folder, "unknown.tif", tile, dpi, PHOTOMETRIC_MINISBLACK, unknown, error)) return false;

    if (!write_manifest(folder, manifest(tile, names, dpi, *coverage), error)) return false;
    if (summary) *summary = *coverage;
    return true;
} catch (std::exception const &e) {
    error = std::string("The plates can't be written: ") + e.what();
    return false;
}

} // namespace Inkscape::IO

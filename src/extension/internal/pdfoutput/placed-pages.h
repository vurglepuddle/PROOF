// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: placed PDF pages (linked .pdf and .ai files) into an exported PDF, as they are.
 *
 * Illustrator prints a placed page as the page itself. CapyPDF, which writes PROOF's PDFs, draws
 * only what it makes and can't take a page from another PDF. So the export draws a stand-in
 * where each placed page goes. This Form has the page's crop box and an empty marked-content
 * sequence with a unique tag. Once CapyPDF has written the file, the stand-ins are replaced by their
 * pages in an update appended to it (a PDF's incremental update, with cross-references of the
 * kind the file has): each page's content
 * becomes its form's content, and its resources are copied from its file with every object
 * they use, renumbered and otherwise as they are. Spot inks, DeviceN pictures, type and
 * transparency go to print untouched. See pdfinput/placed-page.h for the screen.
 *
 * A picture printed in a spot ink goes in the same way, since CapyPDF knows only grey, RGB and
 * CMYK pictures: its stand-in becomes the picture itself, in the colour space of the ink's plate.
 */
#ifndef SEEN_EXTENSION_INTERNAL_PDFOUTPUT_PLACED_PAGES_H
#define SEEN_EXTENSION_INTERNAL_PDFOUTPUT_PLACED_PAGES_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "extension/internal/pdfinput/placed-page.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

struct PlacedPage
{
    std::string file;   ///< The placed PDF (UTF-8).
    std::string marker; ///< What the stand-in's content holds and no other's does.
    int index = 1;      ///< The selected page, from 1.
    PlacedPageGeometry geometry; ///< Fixed when sizing the stand-in, checked before replacement.
};

/// A picture in a spot ink. Zero is paper and the maximum is the chosen tint.
struct InkPicture
{
    std::string marker; ///< As a placed page's.
    std::string ink;    ///< The name of its plate, which the PDF has as a /Separation.
    double tint = 1.0;
    unsigned width = 0, height = 0;
    unsigned bits = 8;
    std::string samples; ///< One sample per pixel, packed (packed_samples()).
    std::string alpha;   ///< The same for its transparency, or empty.
    std::optional<bool> interpolate;
};

/// Deflate a single channel. Only the 8-bit path uses PNG predictors.
std::string packed_samples(std::vector<std::uint8_t> const &samples, unsigned width, unsigned height, unsigned bits = 8);

bool placed_pages_pdf17_compatible(std::vector<PlacedPage> const &pages, std::string &error);

struct PlacedPageOptions
{
    bool pdf17;
    bool compress_content;
    bool layer_switches;
};

/// Replace the stand-ins in the PDF at `path` with their pages and pictures.
/// On success, flag linked content with hidden or conditional layers.
/// On failure the file stays as it was written and `error` says why.
bool splice_placed_pages(std::string const &path, std::vector<PlacedPage> const &pages,
                         std::vector<InkPicture> const &pictures, PlacedPageOptions options,
                         std::string &error, bool &conditional_layers);

/// The most that thumbnails may add to a PDF, 64 MiB for the pictures, the pages' new versions and the
/// cross-references together. A picture is 48 KiB at most before it is compressed, so even about 1300
/// pages of nothing but noise fit, and ordinary pages take far less.
inline constexpr std::size_t THUMBNAILS_LIMIT = std::size_t(64) << 20;

/// Gives each page of the PDF at `path` a small opaque picture of itself (/Thumb), in one more
/// update of `limit` bytes at most. It is drawn from the finished file, so this goes last. Everything
/// is made before the file is touched, and too much is refused by then. When this fails `error` says
/// why, and the file may end in part of the update if writing it is what failed, so it should not be
/// kept.
bool embed_thumbnails(std::string const &path, std::string &error, std::size_t limit = THUMBNAILS_LIMIT);

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif

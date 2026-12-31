// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: open an .ai file from Illustrator's own copy of its art.
 *
 * The records are read (ai-private-data.h, ai/ai-native-reader.h) and made into a
 * document (ai/ai-native-import.h), in the colour profile the file's PDF part names for its
 * process colours when it names one. An artboard that the records list nowhere, and whose
 * place is a guess, is put where the PDF part's page lies. Then the safety net: every artboard of that
 * document is drawn and weighed against the file's PDF page for it, drawn by Poppler,
 * the page that every other application shows. Pixels are compared as seen on white,
 * by lightness and by colour, each allowed to match any pixel next to it, so that
 * edges drawn a pixel apart and the two colour conversions don't count; art that is
 * missing, extra, out of place or in the wrong colour does. An artboard that differs is
 * weighed once more from larger pictures averaged down, with lines thinner than a pixel
 * kept a pixel wide in both: the two renderers draw such lines differently, and a page
 * of hairlines isn't different art.
 *
 * Type whose font isn't installed is set in another font, as Illustrator sets it, and
 * can't look like the page: where it lies, on the page and in the document, is left out of
 * the comparison, and the notes say how much of an artboard that was when it is much.
 * A missing link is compared using the verified page image or at the saved thumbnail's
 * resolution. A box with no usable preview is still left out on both sides.
 *
 * When the records hold anything that isn't read, or the art draws differently from
 * the page, nothing is returned and the caller imports the page as before. Art that reads
 * in full and only draws differently can be returned all the same, with how far it differs:
 * the page may be what is wrong, and the import dialog offers the art (the owner's decision
 * of 2026-10-14).
 *
 * A PostScript .ai (Illustrator 8 and older, and Photoshop's paths exported to Illustrator)
 * has no page to weigh against, and nothing else opens it: it opens from its records alone,
 * with a note that its art wasn't checked against a page. The same applies when the
 * sole page contains only Illustrator's tiled warning about missing PDF content.
 */
#ifndef SEEN_EXTENSION_INTERNAL_PDFINPUT_AI_NATIVE_OPEN_H
#define SEEN_EXTENSION_INTERNAL_PDFINPUT_AI_NATIVE_OPEN_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "async/progress.h"

class SPDocument;

namespace Inkscape::Extension::Internal {

/// Checkpoints on the opening thread. Page numbers start at one.
struct AiOpenStep {
    enum Stage { Records, Artwork, Build, Page, Detail } stage;
    std::size_t page = 0;
    std::size_t pages = 0;
};
using AiOpenProgress = Async::Progress<AiOpenStep>;

/// How one artboard of the built document compares with its page: the share (0-1) of its
/// pixels that look different.
struct AiPageDifference
{
    double lightness = 0.0;
    double colour = 0.0;
};

/// On the root of a document opened from its records alone, with no page to weigh them
/// against: "postscript" for a PostScript .ai or "no-pdf-content" for a tiled warning.
inline constexpr char const *AI_UNCHECKED_ATTRIBUTE = "proof:unchecked";

/// More of an artboard than this differing, by lightness or by colour, and the page is used.
inline constexpr double AI_NATIVE_MAX_LIGHTNESS = 0.01;
inline constexpr double AI_NATIVE_MAX_COLOUR = 0.02;

/// What open_ai_native() does with art that reads in full but draws differently from its page.
enum class AiKeepDiffering
{
    No,    ///< Nothing is returned: the caller imports the page.
    First, ///< The document is returned once an artboard differs, the rest not drawn: to offer it.
    All,   ///< Every artboard is compared and the document returned: for tests.
};

/// How far art that draws differently from its page differs: on which artboard (from 0) of
/// how many, and the share (0-1) of that artboard, the most of those compared.
struct AiArtDiffering
{
    std::size_t artboard = 0;
    std::size_t artboards = 1;
    double share = 0.0;
};

struct AiNativeOpen
{
    std::unique_ptr<SPDocument> document;
    std::vector<std::string> notes;
    std::vector<AiPageDifference> differences; ///< Each artboard compared, in order.
    /// Set when the art draws differently from its page (returned only when that was asked for).
    std::optional<AiArtDiffering> differing;
    /// The fonts that aren't installed, by PostScript name: their type is set in another font.
    std::vector<std::string> missing_fonts;
    /// The linked pictures that show and can't be found, by file name.
    std::vector<std::string> missing_links;
    /// The document's own colour profile, by its description, when the file carries one.
    std::string profile;
    /// How long each part of opening took, in seconds: "records" (decoding them), "read",
    /// "build" (the document), "compare" (drawing it and the pages).
    std::vector<std::pair<std::string, double>> timings;
    /// Pages drawn at an earlier opening of the same file and used again (pages slow to draw are
    /// kept; see SLOW_PAGE in ai-native-open.cpp).
    unsigned pages_reused = 0;
};

/// Optional local test caches. The caller supplies trusted directories keyed by source
/// content and the relevant decoder/PDF renderer dependencies. Ordinary imports do not
/// use them. Damaged entries are ignored. Counters describe this call only.
struct AiNativeCache
{
    std::string records_directory;
    std::string reference_directory;
    unsigned records_reused = 0;
    unsigned references_reused = 0;
    // Remaining allowance for a new decoded file and its 64-byte digest.
    // A zero allowance still permits reads. Neither option limits decoding.
    std::optional<std::uint64_t> records_write_budget;
    std::uint64_t records_bytes_needed = 0;
};

/**
 * Open the .ai at `path` (a file name in UTF-8) from its native records.
 *
 * @return the document, or nothing with the reason in `reason` when the records can't be
 *         read fully or don't draw like the page. With `keep`, a document that draws
 *         differently is still returned, with the reason and `differing` set.
 *         A nonempty diagnostic_directory also writes the compared pictures there.
 *         cache is for the content-addressed development runner; it is off by default.
 *         A cancelled progress callback throws Async::CancelledException. Do not open a fallback page.
 */
std::optional<AiNativeOpen> open_ai_native(std::string const &path, std::string &reason,
                                           AiKeepDiffering keep = AiKeepDiffering::No,
                                           std::string const &diagnostic_directory = {}, AiNativeCache *cache = nullptr,
                                           AiOpenProgress *progress = nullptr);

} // namespace Inkscape::Extension::Internal

#endif // SEEN_EXTENSION_INTERNAL_PDFINPUT_AI_NATIVE_OPEN_H

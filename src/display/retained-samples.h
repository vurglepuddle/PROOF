// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: what a picture keeps for print beside the RGB it is shown with.
 *
 * An <image> of an opened Illustrator file or PDF shows an RGB PNG. Its own CMYK or grey samples
 * stay beside it as a TIFF (proof:samples), bound to that PNG by a checksum (proof:samples-for),
 * so that a picture which was changed since doesn't print its old samples.
 *
 * A picture printed in a spot ink says so with the attributes of an ink's swatch (proof:ink,
 * proof:ink-alternate, proof:ink-tint; spot-ink.h). Its samples are grey, as Illustrator keeps
 * them: black is the ink at its tint, white is paper.
 */
#ifndef INKSCAPE_DISPLAY_RETAINED_SAMPLES_H
#define INKSCAPE_DISPLAY_RETAINED_SAMPLES_H

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "display/tiff-pixels.h"
#include "spot-ink.h"

class SPDocument;
class SPImage;
typedef struct _cairo_surface cairo_surface_t;

namespace Inkscape::XML {
class Node;
}

namespace Inkscape::RetainedSamples {

/// Of the image file's bytes, not of its URI's spelling, path, decoded RGB or profile. The
/// importer hashes the PNG it made; exporters hash the same immutable input bytes.
std::string fingerprint(std::string_view bytes);

/// What proof:samples-for says of samples kept for an image file of these bytes.
std::string binding(std::string_view display, bool in_ink);

/// Notes the samples in `tiff` on `image`, which shows `display` (the bytes of its image file).
void keep(XML::Node &image, std::string_view tiff, std::string_view display, SpotInk::Ink const *ink = nullptr);

/// Poppler already applied the source grey calibration to this picture's display PNG.
/// Use only for valid retained grey samples. Print still uses their original values.
void mark_calibrated_gray(XML::Node &image);
bool calibrated_gray(XML::Node const &image);

/// Takes the samples and the ink off again.
void drop(XML::Node &image);

enum class State { Absent, Valid, Stale, Unreadable };
struct Checked {
    State state = State::Absent;
    std::string tiff;
    std::optional<RasterPixels> pixels;
    std::optional<SpotInk::Ink> ink; ///< What the picture prints in, when that is a spot ink.
    char const *reason() const;
    /// Pictures that the spot plate writer can preserve without reducing their samples.
    bool can_take_ink() const;
};

/// The samples of `image`, whose image file has the bytes `display` and w by h pixels.
Checked read(XML::Node const &image, std::string_view display, int w, int h);

/// Whether the samples of `image` were kept for an image file of these bytes.
bool belongs(XML::Node const &image, std::string_view display);

/// How the 256 greys of a picture in this ink show in `document`, as RGB.
std::array<std::array<std::uint8_t, 3>, 256> ink_colours(SpotInk::Ink const &ink, SPDocument *document);
/// A picture in an ink, for the screen (premultiplied ARGB32), or nothing.
cairo_surface_t *ink_surface(RasterPixels const &grey, SpotInk::Ink const &ink, SPDocument *document);
/// The same as a PNG file; empty when it can't be made.
std::string ink_png(RasterPixels const &grey, SpotInk::Ink const &ink, SPDocument *document);

/// After its ink was given another colour: makes the PNG of an embedded picture anew.
void redraw(XML::Node &image, SPDocument *document);

enum class Assignment { Changed, Unchanged, Linked, InvalidSamples, UnsupportedInk, Conflict };

/// Recolour only this embedded picture. The caller records undo on Changed.
Assignment assign_ink(SPImage &image, SpotInk::Ink const &ink);

/// Turn the supplied ink pictures into process pictures together. If any picture cannot
/// be converted from its own samples, leave them all unchanged.
bool make_process(SPDocument *document, std::vector<XML::Node *> const &images);

} // namespace Inkscape::RetainedSamples

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: a placed picture's own pixels, where PROOF reads them itself.
 *
 * The usual picture loader shows a CMYK TIFF through plain arithmetic, without its profile or
 * its transparency, and can't read a Photoshop file at all; the PDF library's own TIFF reader
 * loses the transparency. Those pictures are read here instead (tiff-pixels.h, psd-pixels.h),
 * into one form, and shown and printed from it.
 *
 * CMYK numbers are the document's (Illustrator's "Preserve Numbers"): on screen they show
 * through the document's CMYK profile or the working CMYK profile. In a PDF they go
 * out unchanged as DeviceCMYK. RGB and gray retain embedded profile handling.
 */
#ifndef SEEN_INKSCAPE_DISPLAY_RASTER_PIXELS_H
#define SEEN_INKSCAPE_DISPLAY_RASTER_PIXELS_H

#include <cairo.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "colors/spaces/enum.h"

namespace Inkscape {
namespace Colors::CMS {
class Profile;
}

struct RasterPixels
{
    enum class Model { Gray, RGB, CMYK };
    Model model = Model::RGB;
    std::uint32_t width = 0, height = 0;
    unsigned bits = 8; ///< Of every sample: 8 or 16.
    /// The colour samples of each pixel, in order (16 bits: native byte order), never
    /// premultiplied. CMYK as inks: 0 is none.
    std::vector<std::uint8_t> colour;
    /// One sample a pixel at `bits`, straight; empty when the picture has no transparency.
    std::vector<std::uint8_t> alpha;
    bool premultiplied = false; ///< How the file kept it (it is straight here).
    std::string profile;        ///< Its own ICC profile, or empty.
    unsigned left_out = 0;      ///< Extra channels that aren't its transparency, not read.

    unsigned channels() const { return model == Model::Gray ? 1 : model == Model::RGB ? 3 : 4; }
};

/// The channel count of an embedded RGB, Gray or CMYK profile; zero when invalid/unsupported.
unsigned raster_profile_channels(std::string_view profile);

/// Decode four-component JPEGs before the general loader reduces them to RGB.
std::optional<RasterPixels> read_cmyk_jpeg(std::string_view bytes);

/// For the screen: a premultiplied ARGB32 surface. CMYK goes through the document
/// or working profile into sRGB. RGB and gray go
/// through their embedded profile when present. Nothing when a required transform cannot be made.
cairo_surface_t *raster_surface(RasterPixels const &pixels, std::shared_ptr<Colors::CMS::Profile> profile,
                                Colors::RenderingIntent intent = Colors::RenderingIntent::RELATIVE_COLORIMETRIC);

} // namespace Inkscape

#endif

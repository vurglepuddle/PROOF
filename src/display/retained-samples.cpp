// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: what a picture keeps for print beside the RGB it is shown with. See retained-samples.h.
 */
#include "display/retained-samples.h"

#include <cairo.h>
#include <glib.h>
#include <glibmm/i18n.h>

#include "colors/document-colors.h"
#include "colors/utils.h"
#include "object/gradient-rendering.h"
#include "util/uri.h"
#include "xml/href-attribute-helper.h"
#include "xml/node.h"

namespace Inkscape::RetainedSamples {
namespace {

constexpr char const *SAMPLES = "proof:samples";
constexpr char const *BINDING = "proof:samples-for";
/// Ends the binding of a picture in an ink. Its samples alone look like a black and white
/// picture, and a program that doesn't know of the ink must not print them as one.
constexpr char const *IN_INK = "-ink";

std::string decoded(char const *base64)
{
    gsize len = 0;
    auto *bytes = g_base64_decode(base64, &len);
    std::string result(reinterpret_cast<char const *>(bytes), len);
    g_free(bytes);
    return result;
}

std::string data_uri(char const *type, std::string_view bytes)
{
    auto *base64 = g_base64_encode(reinterpret_cast<guchar const *>(bytes.data()), bytes.size());
    auto result = std::string("data:") + type + ";base64," + base64;
    g_free(base64);
    return result;
}

} // namespace

std::string fingerprint(std::string_view bytes)
{
    auto *hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<guchar const *>(bytes.data()), bytes.size());
    std::string result(hash, 16);
    g_free(hash);
    return result;
}

std::string binding(std::string_view display, bool in_ink)
{
    return fingerprint(display) + (in_ink ? IN_INK : "");
}

void keep(XML::Node &image, std::string_view tiff, std::string_view display, SpotInk::Ink const *ink)
{
    drop(image);
    if (ink) SpotInk::write(&image, *ink);
    image.setAttribute(SAMPLES, data_uri("image/tiff", tiff));
    image.setAttribute(BINDING, binding(display, ink));
}

void drop(XML::Node &image)
{
    for (auto name : {SAMPLES, BINDING, "proof:ink", "proof:ink-alternate", "proof:ink-tint"}) {
        if (image.attribute(name)) image.removeAttribute(name);
    }
}

char const *Checked::reason() const
{
    return state == State::Stale ? _("Retained samples are stale.") : _("Retained samples are unreadable.");
}

bool belongs(XML::Node const &image, std::string_view display)
{
    auto const bound = image.attribute(BINDING);
    return bound && *bound && !display.empty() && binding(display, image.attribute("proof:ink")) == bound;
}

Checked read(XML::Node const &image, std::string_view display, int w, int h)
{
    auto const samples = image.attribute(SAMPLES);
    if (!samples) return {};
    // Old documents are deliberately untrusted. Dimensions cannot establish identity.
    if (!belongs(image, display)) return {State::Stale, {}, {}, {}};
    Checked result{State::Unreadable, {}, {}, {}};
    auto [base64, type] = extract_uri_data(samples);
    if (type != Base64Data::RASTER) return result;
    result.tiff = decoded(base64);
    bool const inked = image.attribute("proof:ink");
    try {
        result.pixels = read_tiff(result.tiff);
        if (inked) result.ink = SpotInk::read(&image);
        if (result.pixels && int(result.pixels->width) == w && int(result.pixels->height) == h &&
            (!inked || (result.ink && result.pixels->model == RasterPixels::Model::Gray))) {
            result.state = State::Valid;
        }
    } catch (...) { /* A malformed retained image must not prevent the display-image fallback. */ }
    return result;
}

std::array<std::array<std::uint8_t, 3>, 256> ink_colours(SpotInk::Ink const &ink, SPDocument *document)
{
    // As a swatch of each tint shows, which draws as a gradient's stop does.
    SPGradientVector tints{};
    for (int grey = 0; grey < 256; ++grey) {
        tints.stops.push_back({SpotInk::display_color(ink.alternate, ink.tint * (255 - grey) / 255.0), 0.0});
    }
    auto const shown = GradientRendering::cmyk_blend(document, tints);
    std::array<std::array<std::uint8_t, 3>, 256> result;
    for (int grey = 0; grey < 256; ++grey) {
        auto const rgb = Colors::DocumentColors::interpret(document, *shown.stops[grey].color).toRGBA();
        result[grey] = {std::uint8_t(SP_RGBA32_R_U(rgb)), std::uint8_t(SP_RGBA32_G_U(rgb)), std::uint8_t(SP_RGBA32_B_U(rgb))};
    }
    return result;
}

cairo_surface_t *ink_surface(RasterPixels const &grey, SpotInk::Ink const &ink, SPDocument *document)
{
    if (grey.model != RasterPixels::Model::Gray || (grey.bits != 8 && grey.bits != 16)) return nullptr;
    auto const colours = ink_colours(ink, document);
    RasterPixels rgb;
    rgb.width = grey.width;
    rgb.height = grey.height;
    auto const pixels = std::size_t(grey.width) * grey.height;
    auto const eight = [&](std::vector<std::uint8_t> const &samples, std::size_t i) {
        return grey.bits == 8 ? samples[i] : std::uint8_t(reinterpret_cast<std::uint16_t const *>(samples.data())[i] >> 8);
    };
    rgb.colour.reserve(pixels * 3);
    for (std::size_t i = 0; i < pixels; ++i) {
        auto const &colour = colours[eight(grey.colour, i)];
        rgb.colour.insert(rgb.colour.end(), colour.begin(), colour.end());
    }
    if (!grey.alpha.empty()) {
        rgb.alpha.reserve(pixels);
        for (std::size_t i = 0; i < pixels; ++i) rgb.alpha.push_back(eight(grey.alpha, i));
    }
    return raster_surface(rgb, {});
}

std::string ink_png(RasterPixels const &grey, SpotInk::Ink const &ink, SPDocument *document)
{
    std::string result;
    if (auto surface = ink_surface(grey, ink, document)) {
        auto const status = cairo_surface_write_to_png_stream(surface, [](void *to, unsigned char const *data, unsigned length) {
            static_cast<std::string *>(to)->append(reinterpret_cast<char const *>(data), length);
            return CAIRO_STATUS_SUCCESS;
        }, &result);
        cairo_surface_destroy(surface);
        if (status != CAIRO_STATUS_SUCCESS) result.clear();
    }
    return result;
}

void redraw(XML::Node &image, SPDocument *document)
{
    auto const [key, href] = getHrefAttribute(image);
    auto const [base64, type] = extract_uri_data(href ? href : "");
    auto const samples = image.attribute(SAMPLES);
    if (type != Base64Data::RASTER || !samples || !belongs(image, decoded(base64))) return;
    auto const ink = SpotInk::read(&image);
    auto const [tiff, tiff_type] = extract_uri_data(samples);
    if (!ink || tiff_type != Base64Data::RASTER) return;
    auto const grey = read_tiff(decoded(tiff));
    auto const png = grey ? ink_png(*grey, *ink, document) : std::string();
    if (png.empty()) return;
    // Not through setHrefAttribute(), which takes a new picture for another one.
    image.setAttribute(key, data_uri("image/png", png));
    image.setAttribute(BINDING, binding(png, true));
}

} // namespace Inkscape::RetainedSamples

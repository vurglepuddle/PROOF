// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: what a picture keeps for print beside the RGB it is shown with. See retained-samples.h.
 */
#include "display/retained-samples.h"

#include <algorithm>
#include <cairo.h>
#include <cmath>
#include <cstring>
#include <glib.h>
#include <glibmm/i18n.h>

#include "colors/document-colors.h"
#include "colors/spaces/base.h"
#include "colors/utils.h"
#include "display/cairo-utils.h"
#include "display/gray-icc-binding.h"
#include "display/gray-profile-tiff.h"
#include "document.h"
#include "object/gradient-rendering.h"
#include "object/sp-image.h"
#include "util/uri.h"
#include "xml/href-attribute-helper.h"
#include "xml/node.h"

namespace Inkscape::RetainedSamples {
namespace {

constexpr char const *SAMPLES = "proof:samples";
constexpr char const *BINDING = "proof:samples-for";
constexpr char const *CALIBRATED_GRAY = "proof:calibrated-gray";
constexpr char const *GRAY_ICC_FOR = "proof:gray-icc-for";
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

void mark_calibrated_gray(XML::Node &image)
{
    if (image.attribute(GRAY_ICC_FOR)) image.removeAttribute(GRAY_ICC_FOR);
    auto const bound = image.attribute(BINDING);
    if (bound && *bound && !image.attribute("proof:ink")) image.setAttribute(CALIBRATED_GRAY, bound);
}

bool calibrated_gray(XML::Node const &image)
{
    auto const marked = image.attribute(CALIBRATED_GRAY);
    return marked && *marked && !image.attribute("proof:ink") && g_strcmp0(marked, image.attribute(BINDING)) == 0;
}

// The original preview binding alone cannot detect a profile replaced
// inside a valid TIFF. Both byte sequences already exist at this point.
static std::string gray_icc_binding(XML::Node const &image, std::string_view tiff)
{
    return std::string(image.attribute(BINDING)) + "-" + fingerprint(tiff);
}

void bind_gray_icc(XML::Node &image, std::string_view tiff)
{
    if (!tiff.empty() && calibrated_gray(image)) image.setAttribute(GRAY_ICC_FOR, gray_icc_binding(image, tiff));
}

bool gray_icc_matches(XML::Node const &image, std::string_view tiff)
{
    auto const key = image.attribute(GRAY_ICC_FOR);
    return key && *key && !tiff.empty() && calibrated_gray(image) && gray_icc_binding(image, tiff) == key;
}

void drop(XML::Node &image)
{
    for (auto name : {SAMPLES, BINDING, CALIBRATED_GRAY, GRAY_ICC_FOR, "proof:ink", "proof:ink-alternate", "proof:ink-tint"}) {
        if (image.attribute(name)) image.removeAttribute(name);
    }
}

char const *Checked::reason() const
{
    return state == State::Stale ? _("Retained samples are stale.") : _("Retained samples are unreadable.");
}

bool Checked::can_take_ink() const
{
    return state == State::Valid && pixels && pixels->model == RasterPixels::Model::Gray &&
           (pixels->bits == 8 || pixels->bits == 16);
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
        if (result.pixels && !result.pixels->left_out &&
            int(result.pixels->width) == w && int(result.pixels->height) == h &&
            (!inked || (result.ink && result.pixels->model == RasterPixels::Model::Gray))) {
            result.state = State::Valid;
        }
    } catch (...) { /* A malformed retained image must not prevent the display-image fallback. */ }
    return result;
}

static SPGradientVector ink_tints(SpotInk::Ink const &ink, SPDocument *document)
{
    // As a swatch of each tint shows, which draws as a gradient's stop does.
    SPGradientVector tints{};
    for (int grey = 0; grey < 256; ++grey) {
        tints.stops.push_back({SpotInk::display_color(ink.alternate, ink.tint * (255 - grey) / 255.0), 0.0});
    }
    return GradientRendering::cmyk_blend(document, tints);
}

std::array<std::array<std::uint8_t, 3>, 256> ink_colours(SpotInk::Ink const &ink, SPDocument *document)
{
    auto const shown = ink_tints(ink, document);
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

Assignment assign_ink(SPImage &image, SpotInk::Ink const &ink)
{
    auto node = image.getRepr();
    auto doc = image.document;
    if (!node || !doc || image.cloned || image.isInMask()) return Assignment::InvalidSamples;
    if (ink.name.empty() || ink.name == "All" || ink.name == "None" || ink.name == "[Registration]" ||
        ink.name == "Cyan" || ink.name == "Magenta" || ink.name == "Yellow" || ink.name == "Black" ||
        !(ink.tint >= 0 && ink.tint <= 1)) {
        return Assignment::UnsupportedInk;
    }
    auto const href = getHrefAttribute(*node).second;
    if (!href || g_ascii_strncasecmp(href, "data:", 5)) return Assignment::Linked;
    if (image.missing || !image.pixbuf) return Assignment::InvalidSamples;
    auto const [base64, type] = extract_uri_data(href);
    if (type != Base64Data::RASTER) return Assignment::InvalidSamples;
    // Never infer a grey plate from the RGB preview, even if all its pixels look neutral.
    auto const kept = read(*node, decoded(base64), image.pixbuf->width(), image.pixbuf->height());
    if (!kept.can_take_ink()) return Assignment::InvalidSamples;
    if (kept.pixels->bits == 16 && !kept.pixels->alpha.empty() &&
        ink.alternate.getSpace()->getComponentType() != Colors::Space::Type::CMYK) {
        return Assignment::UnsupportedInk;
    }
    if (SpotInk::conflicts(doc, ink)) return Assignment::Conflict;
    if (kept.ink && kept.ink->name == ink.name && std::abs(kept.ink->tint - ink.tint) < 1e-12) {
        return Assignment::Unchanged;
    }

    // Validate and render before adding a swatch or replacing anything. setHrefAttribute
    // clears the previous binding. Rebind the exact same TIFF, including straight alpha.
    auto const png = ink_png(*kept.pixels, ink, doc);
    if (png.empty()) return Assignment::InvalidSamples;
    auto const uri = data_uri("image/png", png);
    SpotInk::ensure(doc, ink, SpotInk::TintMatch::Precise);
    setHrefAttribute(*node, uri);
    keep(*node, kept.tiff, png, &ink);
    return Assignment::Changed;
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

namespace {

struct ProcessPicture {
    XML::Node *image;
    std::string display;
    std::string tiff;
};

std::optional<ProcessPicture> as_process(SPDocument *document, XML::Node *image)
{
    auto const *item = cast<SPImage>(document->getObjectByRepr(image));
    auto const href = getHrefAttribute(*image).second;
    if (!item || item->missing || !item->pixbuf || !href || g_ascii_strncasecmp(href, "data:", 5)) return {};
    auto const [base64, type] = extract_uri_data(href);
    if (type != Base64Data::RASTER) return {};
    auto display = decoded(base64);
    auto const kept = read(*image, display, item->pixbuf->width(), item->pixbuf->height());
    if (kept.state != State::Valid || !kept.ink) return {};
    auto const &grey = *kept.pixels;

    using Colors::Space::Type;
    if (grey.bits == 16) {
        // Only a direct CMYK definition can be scaled without the eight-bit
        // tint table or a colour conversion. Keep the original display PNG.
        auto const &ink = *kept.ink;
        auto const &components = ink.alternate.getValues();
        if (ink.alternate.getSpace()->getComponentType() != Type::CMYK || components.size() < 4 ||
            ink.alternate.getOpacity() != 1 || !(ink.tint >= 0 && ink.tint <= 1)) return {};
        for (unsigned c = 0; c < 4; ++c) {
            if (!(components[c] >= 0 && components[c] <= 1)) return {};
        }

        // Match PDF import's 64 MiB budget for colour and coverage together.
        auto const pixels = std::uint64_t(grey.width) * grey.height;
        if (pixels > (64u << 20) / (grey.alpha.empty() ? 8 : 10) || grey.colour.size() != 2 * pixels ||
            (!grey.alpha.empty() && grey.alpha.size() != 2 * pixels)) return {};
        auto word = [](std::uint8_t const *bytes) {
            std::uint16_t value;
            std::memcpy(&value, bytes, sizeof(value)); // RasterPixels uses native order.
            return value;
        };
        auto append = [](std::string &plane, std::uint16_t value) {
            plane.push_back(char(value >> 8));
            plane.push_back(char(value & 255));
        };
        std::string cmyk, alpha;
        cmyk.reserve(grey.colour.size() * 4);
        alpha.reserve(grey.alpha.size());
        for (std::size_t i = 0; i < grey.colour.size(); i += 2) {
            double const amount = (65535 - word(grey.colour.data() + i)) * ink.tint;
            for (unsigned c = 0; c < 4; ++c) {
                append(cmyk, std::uint16_t(std::lround(amount * components[c])));
            }
            if (!grey.alpha.empty()) append(alpha, word(grey.alpha.data() + i));
        }
        auto tiff = device16_tiff(grey.width, grey.height, std::move(cmyk), 4, 0, std::move(alpha));
        if (!tiff) return {};
        return ProcessPicture{image, std::move(display), std::move(*tiff)};
    }
    if (grey.bits != 8) return {};

    // A CMYK definition keeps its own numbers even in an RGB document. Other definitions
    // in RGB become the picture as it looks now (the imported PNG may use another profile).
    if (Colors::DocumentColors::mode(document) != Type::CMYK &&
        kept.ink->alternate.getSpace()->getComponentType() != Type::CMYK) {
        auto png = ink_png(grey, *kept.ink, document);
        if (png.empty()) return {};
        return ProcessPicture{image, std::move(png), {}};
    }

    // Take the press amounts before converting to screen RGB. In particular a K-only ink
    // stays K-only, and a Lab ink goes through the document profile at each tint.
    auto const tints = ink_tints(*kept.ink, document);
    std::array<std::array<char, 4>, 256> table;
    for (unsigned i = 0; i < table.size(); ++i) {
        auto const &colour = *tints.stops[i].color;
        if (colour.getSpace()->getComponentType() != Type::CMYK) return {};
        for (unsigned c = 0; c < 4; ++c) {
            table[i][c] = static_cast<char>(std::lround(255 * std::clamp(colour[c], 0., 1.)));
        }
    }
    std::string cmyk;
    cmyk.reserve(grey.colour.size() * 4);
    for (auto value : grey.colour) cmyk.append(table[value].data(), 4);
    std::string_view alpha;
    if (!grey.alpha.empty()) alpha = {reinterpret_cast<char const *>(grey.alpha.data()), grey.alpha.size()};
    auto tiff = samples_tiff(grey.width, grey.height, cmyk, 4, alpha);
    if (!tiff) return {};
    return ProcessPicture{image, std::move(display), std::move(*tiff)};
}

} // namespace

bool make_process(SPDocument *document, std::vector<XML::Node *> const &images)
{
    std::vector<ProcessPicture> ready;
    for (auto *image : images) {
        auto picture = as_process(document, image);
        if (!picture) return false;
        ready.push_back(std::move(*picture));
    }
    for (auto const &[image, display, tiff] : ready) {
        if (tiff.empty()) {
            drop(*image);
            setHrefAttribute(*image, data_uri("image/png", display));
        } else {
            keep(*image, tiff, display);
        }
    }
    return true;
}

} // namespace Inkscape::RetainedSamples

// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Spot (named) inks, stored in the document as PROOF swatches. See spot-ink.h.
 */
#include "spot-ink.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>
#include <vector>
#include <glib.h>

#include "colors/spaces/base.h"
#include "colors/spaces/enum.h"
#include "colors/spaces/lab.h"
#include "display/retained-samples.h"
#include "document.h"
#include "object/sp-defs.h"
#include "object/sp-object-iterator.h"
#include "object/sp-root.h"
#include "svg/css-ostringstream.h"
#include "xml/document.h"
#include "xml/node.h"
#include "xml/repr.h"

namespace Inkscape::SpotInk {
namespace {

constexpr char const *ATTR_INK = "proof:ink";
constexpr char const *ATTR_ALTERNATE = "proof:ink-alternate";
constexpr char const *ATTR_TINT = "proof:ink-tint";
constexpr double TINT_EPSILON = 1e-4;

double clamp01(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 1.0;
}

std::string tint_text(double tint)
{
    CSSOStringStream os;
    os << clamp01(tint);
    return os.str();
}

/// Pick an unused id, preferring the readable stem.
std::string unique_id(SPDocument *doc, std::string const &stem)
{
    if (!doc || !doc->getObjectById(stem)) {
        return stem;
    }
    for (int n = 2;; ++n) {
        auto candidate = stem + "-" + std::to_string(n);
        if (!doc->getObjectById(candidate)) {
            return candidate;
        }
    }
}

/// An ink's name as people see it. PDF's registration ink, which prints on every plate, is
/// Illustrator's [Registration].
std::string shown_name(std::string const &name)
{
    return name == "All" ? "[Registration]" : name;
}

/// The end of a tint's label, such as " 62.5%", and nothing for full ink. It is stored in the
/// document, so it has a decimal point in every locale.
std::string tint_suffix(double tint)
{
    tint = std::fabs(clamp01(tint)); // Not a negative zero.
    if (!(tint < 1.0)) {
        return {};
    }
    char number[G_ASCII_DTOSTR_BUF_SIZE];
    std::string percent = g_ascii_formatd(number, sizeof number, "%.4f", tint * 100);
    while (percent.back() == '0') {
        percent.pop_back();
    }
    if (percent.back() == '.') {
        percent.pop_back();
    }
    return " " + percent + "%";
}

/// The suffix this swatch's label has, or is due. Labels were once rounded to whole percentages.
/// One that was stays so: the panel renames with each key typed, and its text still ends in the
/// rounded number then.
std::string label_suffix(XML::Node const *swatch, std::string const &name, double tint)
{
    auto const exact = tint_suffix(tint);
    auto const label = swatch->attribute("inkscape:label");
    if (exact.empty() || !label) {
        return exact;
    }
    auto const rounded = " " + std::to_string(static_cast<int>(std::lround(clamp01(tint) * 100))) + "%";
    // The name itself can end in the same number.
    return std::string_view(label).ends_with(rounded) && label != shown_name(name) ? rounded : exact;
}

} // namespace

std::string id_stem(std::string const &name)
{
    std::string stem = "ink-";
    bool dash = false;
    // ASCII only: under a Windows-1252 locale std::isalnum takes a UTF-8 byte for a letter,
    // and std::tolower turned an ink named "Orange spécial" into an id no XML reader accepts.
    for (char ch : name) {
        if (g_ascii_isalnum(ch)) {
            stem += g_ascii_tolower(ch);
            dash = false;
        } else if (!dash && stem.size() > 4) {
            stem += '-';
            dash = true;
        }
    }
    while (stem.size() > 4 && stem.back() == '-') {
        stem.pop_back();
    }
    return stem.size() > 4 ? stem : "ink-unnamed";
}

Colors::Color display_color(Colors::Color const &alternate, double tint)
{
    using Colors::Space::Type;
    tint = clamp01(tint);
    auto values = alternate.getValues();
    auto const space = alternate.getSpace();
    auto const channels = std::min<std::size_t>(space->getComponentCount(), values.size());

    switch (space->getType()) {
        case Type::CMYK:
        case Type::CMY:
            // Inks scale with the tint; paper is zero ink.
            for (std::size_t i = 0; i < channels; ++i) {
                values[i] *= tint;
            }
            break;
        case Type::LAB: {
            // Blend towards paper white (L 100, a 0, b 0), as PDF Separation tints do.
            using Lab = Colors::Space::Lab;
            auto const span = Lab::MAX_SCALE - Lab::MIN_SCALE;
            values[0] = 1.0 - tint * (1.0 - values[0]);
            for (std::size_t i = 1; i < std::min<std::size_t>(channels, 3); ++i) {
                auto const actual = Lab::MIN_SCALE + values[i] * span;
                values[i] = (tint * actual - Lab::MIN_SCALE) / span;
            }
            break;
        }
        case Type::RGB:
        case Type::linearRGB:
        case Type::Gray:
            for (std::size_t i = 0; i < channels; ++i) {
                values[i] = 1.0 - tint * (1.0 - values[i]);
            }
            break;
        default:
            // Other spaces: blend in sRGB.
            if (auto rgb = alternate.converted(Type::RGB)) {
                return display_color(*rgb, tint);
            }
            return alternate;
    }
    return Colors::Color(space, std::move(values));
}

namespace {

bool is_element(XML::Node const *node, char const *name)
{
    return node->name() && std::string_view(node->name()) == name;
}

/// The ink an element names, whatever colour it has.
std::optional<Ink> named(XML::Node const *swatch)
{
    if (!swatch) {
        return {};
    }
    auto const name = swatch->attribute(ATTR_INK);
    auto const alternate_text = swatch->attribute(ATTR_ALTERNATE);
    if (!name || !*name || !alternate_text) {
        return {};
    }
    auto alternate = Colors::Color::parse(alternate_text);
    if (!alternate) {
        return {};
    }
    double tint = 1.0;
    if (auto text = swatch->attribute(ATTR_TINT)) {
        tint = clamp01(g_ascii_strtod(text, nullptr));
    }
    return Ink{name, *alternate, tint};
}

/// A stop's colour as its style or attribute has it, or nothing when it has none of its own.
std::optional<std::string> own_stop_color(XML::Node const *stop)
{
    std::optional<std::string> result;
    auto css = sp_repr_css_attr(stop, "style");
    if (auto text = sp_repr_css_property(css, "stop-color", nullptr); text && *text) {
        result = text;
    }
    sp_repr_css_attr_unref(css);
    if (!result) {
        if (auto text = stop->attribute("stop-color"); text && *text) {
            result = text;
        }
    }
    return result;
}

bool other_colour(XML::Node const *stop, Ink const &ink)
{
    auto const text = own_stop_color(stop);
    if (!text) {
        return false;
    }
    // One in a profile of the document's doesn't parse here: an ink's stop is never written so.
    auto const color = Colors::Color::parse(*text);
    return !color || !shows(ink, *color);
}

} // namespace

bool shows(Ink const &ink, Colors::Color const &color)
{
    using Colors::Space::Type;
    // Numbers of the same colour model compare as they are, also in a profile; half a percent is
    // more than #rrggbb rounds by.
    auto const plain = [](Colors::Color const &c) {
        auto const type = c.getSpace()->getComponentType();
        bool const known = type == Type::CMYK || type == Type::LAB || type == Type::RGB;
        return known ? std::optional(c) : c.converted(Type::RGB);
    };
    auto own = plain(display_color(ink.alternate, ink.tint));
    auto const given = plain(color);
    if (!own || !given) {
        return false;
    }
    if (own->getSpace()->getComponentType() != given->getSpace()->getComponentType()) {
        own = own->converted(given->getSpace());
        if (!own) {
            return false;
        }
    }
    auto const channels = given->getSpace()->getComponentCount();
    auto const &a = own->getValues(), &b = given->getValues();
    if (a.size() < channels || b.size() < channels) {
        return false;
    }
    for (unsigned i = 0; i < channels; ++i) {
        if (!(std::fabs(std::clamp(a[i], 0.0, 1.0) - std::clamp(b[i], 0.0, 1.0)) < 5e-3)) {
            return false;
        }
    }
    return true;
}

std::optional<Ink> read(XML::Node const *element)
{
    auto ink = named(element);
    if (ink && is_element(element, "svg:stop") && other_colour(element, *ink)) {
        return {};
    }
    return ink;
}

bool recoloured(XML::Node const *stop)
{
    auto const ink = named(stop);
    return ink && is_element(stop, "svg:stop") && other_colour(stop, *ink);
}

void write(XML::Node *node, Ink const &ink, TintMatch match)
{
    auto const tint = clamp01(ink.tint);
    node->setAttribute(ATTR_INK, ink.name);
    node->setAttribute(ATTR_ALTERNATE, ink.alternate.toString(false));
    if (tint < 1.0 && (match == TintMatch::Precise || is_element(node, "svg:image") || is_element(node, "svg:stop"))) {
        // Swatch grouping must not discard levels in a 16-bit picture or
        // round a chosen stop tint just below full strength up to 100%.
        char value[G_ASCII_DTOSTR_BUF_SIZE];
        node->setAttribute(ATTR_TINT, g_ascii_dtostr(value, sizeof value, tint));
    } else if (tint < 1.0 - TINT_EPSILON) {
        node->setAttribute(ATTR_TINT, tint_text(tint));
    } else {
        node->removeAttribute(ATTR_TINT);
    }
}

std::string ensure(XML::Document *xml_doc, XML::Node *defs, SPDocument *doc, Ink const &ink, TintMatch match)
{
    auto const tint = clamp01(ink.tint);
    // The complement stored in a native file can leave a few bits of rounding error.
    double const tolerance = match == TintMatch::Precise ? 1e-12 : TINT_EPSILON;

    // Reuse an existing swatch for the same ink, definition and tint.
    for (auto child = defs->firstChild(); child; child = child->next()) {
        if (auto existing = read(child)) {
            if (existing->name == ink.name && std::fabs(existing->tint - tint) < tolerance &&
                existing->alternate.isClose(ink.alternate, 1e-3)) {
                if (auto id = child->attribute("id")) {
                    return id;
                }
            }
        }
    }

    auto stem = id_stem(ink.name);
    bool const tinted = match == TintMatch::Precise ? tint < 1.0 : tint < 1.0 - TINT_EPSILON;
    auto const label = label_for(ink.name, tinted ? tint : 1.0);
    if (tinted) {
        stem += "-t" + std::to_string(static_cast<int>(std::lround(tint * 100)));
    }
    auto const id = unique_id(doc, stem);

    auto grad = xml_doc->createElement("svg:linearGradient");
    grad->setAttribute("id", id);
    grad->setAttribute("inkscape:swatch", "solid");
    grad->setAttribute("inkscape:label", label);
    write(grad, ink, match);

    auto stop = xml_doc->createElement("svg:stop");
    stop->setAttribute("offset", "0");
    auto const shown = display_color(ink.alternate, tint).toString(false);
    stop->setAttribute("style", "stop-color:" + shown + ";stop-opacity:1");
    grad->appendChild(stop);
    GC::release(stop);

    defs->appendChild(grad);
    GC::release(grad);
    return id;
}

std::string ensure(SPDocument *doc, Ink const &ink, TintMatch match)
{
    return ensure(doc->getReprDoc(), doc->getDefs()->getRepr(), doc, ink, match);
}

std::string label_for(std::string const &name, double tint)
{
    return shown_name(name) + tint_suffix(tint);
}

std::string name_from_label(XML::Node const *swatch, std::string const &label)
{
    auto const ink = read(swatch);
    // The ink's own name is no new one, even if it ends in a percentage.
    if (!ink || label == ink->name) {
        return label;
    }
    for (auto const &suffix : {tint_suffix(ink->tint), label_suffix(swatch, ink->name, ink->tint)}) {
        if (label.ends_with(suffix)) {
            return label.substr(0, label.size() - suffix.size());
        }
    }
    return label;
}

Colors::Color alternate_for(Colors::Color const &shown, double tint)
{
    using Colors::Space::Type;
    tint = clamp01(tint);
    if (tint < 1e-3 || tint > 1.0 - TINT_EPSILON) {
        return shown; // full strength, or no ink to scale back up from
    }
    auto values = shown.getValues();
    auto const space = shown.getSpace();
    auto const channels = std::min<std::size_t>(space->getComponentCount(), values.size());
    switch (space->getType()) {
        case Type::CMYK:
        case Type::CMY:
            for (std::size_t i = 0; i < channels; ++i) {
                values[i] = clamp01(values[i] / tint);
            }
            break;
        case Type::LAB: {
            using Lab = Colors::Space::Lab;
            auto const span = Lab::MAX_SCALE - Lab::MIN_SCALE;
            values[0] = clamp01(1.0 - (1.0 - values[0]) / tint);
            for (std::size_t i = 1; i < std::min<std::size_t>(channels, 3); ++i) {
                auto const actual = std::clamp((Lab::MIN_SCALE + values[i] * span) / tint, Lab::MIN_SCALE,
                                               Lab::MAX_SCALE);
                values[i] = (actual - Lab::MIN_SCALE) / span;
            }
            break;
        }
        case Type::RGB:
        case Type::linearRGB:
        case Type::Gray:
            for (std::size_t i = 0; i < channels; ++i) {
                values[i] = clamp01(1.0 - (1.0 - values[i]) / tint);
            }
            break;
        default:
            if (auto rgb = shown.converted(Type::RGB)) {
                return alternate_for(*rgb, tint);
            }
            return shown;
    }
    return Colors::Color(space, std::move(values));
}

namespace {

/// Everything in this ink (same name and definition): swatches, stops of gradients, pictures.
struct Member {
    XML::Node *node;
    double tint;
};

std::vector<Member> family(SPDocument *doc, Ink const &ink, bool include_recoloured = false)
{
    // Read tints before editing. Updating a swatch also writes its first stop,
    // which can temporarily disagree with that stop's old ink definition.
    std::vector<Member> members;
    auto const root = doc->getReprRoot();
    for (auto node = root; node;) {
        if (node->attribute(ATTR_INK)) {
            auto const member = include_recoloured ? named(node) : read(node);
            if (member && member->name == ink.name && member->alternate.isClose(ink.alternate, 1e-3)) {
                members.push_back({node, member->tint});
            }
        }
        if (node->firstChild()) {
            node = node->firstChild();
        } else {
            while (node != root && !node->next()) node = node->parent();
            node = node == root ? nullptr : node->next();
        }
    }
    return members;
}

/// The colour of a stop, or of a swatch's first.
void set_stop_color(XML::Node *node, Colors::Color const &color)
{
    if (!is_element(node, "svg:stop")) {
        node = node->firstChild();
        while (node && !is_element(node, "svg:stop")) {
            node = node->next();
        }
        if (!node) {
            return;
        }
    }
    auto css = sp_repr_css_attr(node, "style");
    sp_repr_css_set_property_string(css, "stop-color", color.toString(false));
    sp_repr_css_change(node, css, "style");
    sp_repr_css_attr_unref(css);
}

} // namespace

void follow_colour(XML::Node *stop, Colors::Color const &color)
{
    auto const ink = named(stop);
    if (!ink) {
        return;
    }
    if (shows(*ink, color)) {
        set_stop_color(stop, display_color(ink->alternate, ink->tint));
    } else {
        make_process(stop);
    }
}

bool conflicts(SPDocument *doc, Ink const &ink)
{
    for (auto object : doc->getRoot()) {
        auto name = object->getAttribute(ATTR_INK);
        if (!name || ink.name != name) continue;
        auto current = read(object->getRepr());
        if (current && !current->alternate.isClose(ink.alternate, 1e-3)) return true;
    }
    return false;
}

int redefine(SPDocument *doc, Ink const &ink, Colors::Color const &new_alternate)
{
    auto const text = new_alternate.toString(false);
    int changed = 0;
    for (auto [member, tint] : family(doc, ink)) {
        member->setAttribute(ATTR_ALTERNATE, text);
        if (is_element(member, "svg:image")) {
            RetainedSamples::redraw(*member, doc);
        } else {
            set_stop_color(member, display_color(new_alternate, tint));
        }
        ++changed;
    }
    return changed;
}

int rename(SPDocument *doc, Ink const &ink, std::string const &new_name)
{
    if (new_name.empty()) {
        return 0;
    }
    int changed = 0;
    for (auto [member, tint] : family(doc, ink)) {
        member->setAttribute(ATTR_INK, new_name);
        if (!is_element(member, "svg:stop") && !is_element(member, "svg:image")) {
            member->setAttribute("inkscape:label", shown_name(new_name) + label_suffix(member, ink.name, tint));
        }
        ++changed;
    }
    return changed;
}

bool make_spot(SPDocument *doc, XML::Node *swatch, std::string const &name)
{
    if (!swatch || name.empty()) {
        return false;
    }
    for (auto child = swatch->firstChild(); child; child = child->next()) {
        if (is_element(child, "svg:stop")) {
            auto const shown = own_stop_color(child);
            auto const color = shown ? Colors::Color::parse(*shown) : std::nullopt;
            if (!color) {
                return false;
            }
            swatch->setAttribute(ATTR_INK, name);
            swatch->setAttribute(ATTR_ALTERNATE, color->toString(false));
            swatch->removeAttribute(ATTR_TINT);
            swatch->setAttribute("inkscape:label", name);
            return true;
        }
    }
    return false;
}

int make_process(SPDocument *doc, Ink const &ink)
{
    // Release even obsolete ink labels on recoloured stops without changing their colours.
    auto const members = family(doc, ink, true);
    std::vector<XML::Node *> images;
    for (auto const &member : members) {
        if (is_element(member.node, "svg:image")) images.push_back(member.node);
    }
    if (!RetainedSamples::make_process(doc, images)) return 0;

    for (auto [member, tint] : members) {
        if (is_element(member, "svg:image")) continue;
        if (is_element(member, "svg:stop") && !own_stop_color(member)) {
            set_stop_color(member, display_color(ink.alternate, tint));
        }
        make_process(member);
    }
    return static_cast<int>(members.size());
}

void make_process(XML::Node *node)
{
    if (!node) {
        return;
    }
    node->removeAttribute(ATTR_INK);
    node->removeAttribute(ATTR_ALTERNATE);
    node->removeAttribute(ATTR_TINT);
}

} // namespace Inkscape::SpotInk

// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Spot (named) inks, stored in the document as PROOF swatches. See spot-ink.h.
 */
#include "spot-ink-name.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <string_view>
#include <vector>
#include <glib.h>

#include "colors/ink/ink-source.h"
#include "colors/spaces/base.h"
#include "colors/spaces/enum.h"
#include "colors/spaces/lab.h"
#include "display/retained-samples.h"
#include "document.h"
#include "object/sp-defs.h"
#include "object/sp-gradient.h"
#include "object/sp-stop.h"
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
    auto name = label;
    for (auto const &suffix : {tint_suffix(ink->tint), label_suffix(swatch, ink->name, ink->tint)}) {
        if (label.ends_with(suffix)) {
            name.resize(label.size() - suffix.size());
            break;
        }
    }
    // "[Registration]" on Registration's own swatch is the ink All, and no ink of that name.
    return name == shown_name(ink->name) ? ink->name : name;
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

template <typename Visit>
void visit_nodes(SPDocument *doc, Visit visit)
{
    auto const root = doc->getReprRoot();
    for (auto node = root; node;) {
        if (node->type() == XML::NodeType::ELEMENT_NODE) visit(node);
        if (node->firstChild()) {
            node = node->firstChild();
        } else {
            while (node != root && !node->next()) node = node->parent();
            node = node == root ? nullptr : node->next();
        }
    }
}

std::vector<Member> family_including_recoloured(SPDocument *doc, Ink const &ink)
{
    std::vector<Member> members;
    visit_nodes(doc, [&](XML::Node *node) {
        auto const name = node->attribute(ATTR_INK);
        if (!name || name != ink.name) return;
        auto const member = named(node);
        if (member && member->alternate.isClose(ink.alternate, 1e-3)) {
            members.push_back({node, member->tint});
        }
    });
    return members;
}

XML::Node *preview_stop(XML::Node *node)
{
    if (is_element(node, "svg:stop")) return node;
    for (auto child = node->firstChild(); child; child = child->next()) {
        if (is_element(child, "svg:stop")) return child;
    }
    return nullptr;
}

// The ordinary CSS spelling can round a process component to three decimal
// places or an RGB component to a byte. Only the full-ink editor needs more.
std::string definition_text(Colors::Color const &color)
{
    using Colors::Space::Type;
    using Lab = Colors::Space::Lab;
    auto const ordinary = color.toString(false);
    auto const type = color.getSpace()->getType();
    if (type != Type::CMYK && type != Type::RGB && type != Type::LAB) return ordinary;
    auto const back = Colors::Color::parse(ordinary);
    if (back && back->getSpace() == color.getSpace() && back->getValues() == color.getValues()) return ordinary;

    std::string text = type == Type::CMYK ? "device-cmyk(" : type == Type::RGB ? "rgb(" : "lab(";
    for (unsigned i = 0; i < color.getSpace()->getComponentCount(); ++i) {
        double value = color[i];
        if (type == Type::RGB) value *= 255;
        if (type == Type::LAB) {
            value = i == 0 ? value * Lab::LUMA_SCALE : Lab::MIN_SCALE + value * (Lab::MAX_SCALE - Lab::MIN_SCALE);
        }
        char buf[350]; // Shortest fixed spelling, including subnormal values.
        auto const [end, ec] = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::fixed);
        if (ec != std::errc{}) return ordinary;
        if (i) text += ' ';
        text.append(buf, end);
    }
    text += ')';
    return text;
}

/// The colour of a stop, or of a swatch's first.
void set_stop_color(XML::Node *node, Colors::Color const &color, bool precise = false)
{
    node = preview_stop(node);
    if (!node) return;
    auto css = sp_repr_css_attr(node, "style");
    sp_repr_css_set_property_string(css, "stop-color", precise ? definition_text(color) : color.toString(false));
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

namespace {

/// Whether a name has nothing to see: it is empty, or all spaces and invisible characters.
bool is_blank(std::string const &name)
{
    for (auto p = name.c_str(); *p; p = g_utf8_next_char(p)) {
        auto const c = g_utf8_get_char(p);
        auto const type = g_unichar_type(c);
        if (!g_unichar_isspace(c) && type != G_UNICODE_CONTROL && type != G_UNICODE_FORMAT) {
            return false;
        }
    }
    return true;
}

/// The colour of a swatch's first stop, if it can be read.
std::optional<Colors::Color> swatch_colour(XML::Node const *swatch)
{
    if (!swatch) return {};
    for (auto child = swatch->firstChild(); child; child = child->next()) {
        if (is_element(child, "svg:stop")) {
            auto const shown = own_stop_color(child);
            return shown ? Colors::Color::parse(*shown) : std::nullopt;
        }
    }
    return {};
}

bool valid_tint(XML::Node const *node)
{
    auto const text = node->attribute(ATTR_TINT);
    if (!text) return true;
    auto const tint = Inkscape::Ink::Detail::number(text);
    return tint && *tint >= 0 && *tint <= 1;
}

// A swatch and its first stop share a single preview. Check both directions
// before a recolour, even if two different inks happen to look identical.
bool conflicting_preview(XML::Node *node, Ink const &ink, double tint)
{
    if (is_element(node, "svg:image")) return false;
    bool const stop = is_element(node, "svg:stop");
    auto const other = stop ? node->parent() : preview_stop(node);
    if (!other || (!other->attribute(ATTR_INK) && !other->attribute(ATTR_ALTERNATE) && !other->attribute(ATTR_TINT))) {
        return false;
    }
    if (stop && preview_stop(other) != node) return false;
    auto const owner = read(other);
    return !owner || owner->name != ink.name || !owner->alternate.isClose(ink.alternate, 1e-3) ||
           owner->tint != tint || !valid_tint(node) || !valid_tint(other);
}

// An explicit plate record is keyed by name, independently of the swatches.
// It may follow one complete family to a free name or a new colour. Never
// assign its role, laydown or density to another family by combining names.
struct PlateEdit {
    XML::Node *record = nullptr;
    std::vector<Member> moving;
    bool conflicting_stop = false;

    NameUse check(SPDocument *doc, std::string const &name, Ink const *ink, XML::Node const *swatch,
                  bool prepare = false);
    // Without a target name the existing ink is being recoloured in place.
    enum class Scope { Check, Prepare, WholePlate };
    NameUse collect(SPDocument *doc, Ink const *ink, std::string const *target = nullptr,
                    XML::Node const *swatch = nullptr, Scope scope = Scope::Prepare);
};

NameUse PlateEdit::check(SPDocument *doc, std::string const &name, Ink const *ink, XML::Node const *swatch,
                         bool prepare)
{
    namespace Table = Inkscape::Ink;
    if (ink && !name.empty() && ink->name == name) return NameUse::Free;
    if (ink && ink->name == "All") return NameUse::Fixed;
    if (!Table::Detail::valid_ink_name(name)) {
        return std::all_of(name.begin(), name.end(), [](unsigned char c) { return g_ascii_isspace(c); })
                   ? NameUse::Blank : NameUse::Invalid;
    }
    if (is_blank(name)) return NameUse::Blank;
    if (name == "All" || name == shown_name("All")) return NameUse::EveryPlate;
    if (name == "None") return NameUse::NoPlate;
    if (name == "Cyan" || name == "Magenta" || name == "Yellow" || name == "Black") return NameUse::Process;
    return collect(doc, ink, &name, swatch, prepare ? Scope::Prepare : Scope::Check);
}

NameUse PlateEdit::collect(SPDocument *doc, Ink const *ink, std::string const *target, XML::Node const *swatch,
                           Scope scope)
{
    namespace Table = Inkscape::Ink;
    // A keypress normally proposes a free name. Read only names on that
    // path, without rebuilding every definition or accessing picture data.
    std::vector<XML::Node *> from, to;
    bool ambiguous = false;
    visit_nodes(doc, [&](XML::Node *node) {
        if (node == swatch) return; // A process swatch can replace its own unreadable ink label.
        bool const entry = is_element(node, "proof:ink") && node->parent() && is_element(node->parent(), "proof:inks");
        auto const current = node->attribute(entry ? "name" : ATTR_INK);
        if (!current) return;
        if (target && current == *target) {
            if (entry) ambiguous = true;
            else if (!is_element(node, "svg:stop") || !recoloured(node)) to.push_back(node);
        } else if (ink && current == ink->name) {
            if (entry) {
                if (record) ambiguous = true;
                record = node;
            } else {
                from.push_back(node);
            }
        }
    });
    if (ambiguous || (record && !to.empty())) return NameUse::PlateRecord;
    if (scope == Scope::Check && !record && to.empty()) return NameUse::Free;
    bool const whole = scope == Scope::WholePlate;
    // Read tints before editing. Updating a swatch also writes its first stop,
    // which can temporarily disagree with that stop's old ink definition.
    for (auto node : from) {
        auto member = read(node);
        if (member && member->alternate.isClose(ink->alternate, 1e-3)) {
            if (!target && conflicting_preview(node, *ink, member->tint)) {
                conflicting_stop = true;
                return record ? NameUse::PlateRecord : NameUse::Conflict;
            }
            if (whole && !is_element(node, "svg:stop") && !is_element(node, "svg:image")) {
                auto gradient = cast<SPGradient>(doc->getObjectByRepr(node));
                if (!gradient || !gradient->isSolid() || !shows(*member, gradient->getFirstStop()->getColor())) {
                    return NameUse::Conflict;
                }
            }
            moving.push_back({node, member->tint});
        } else if ((whole || record || !to.empty()) && !recoloured(node)) {
            // A free name can repair one of two imported definitions.
            // Combining plates must not leave the other definition behind.
            return record ? NameUse::PlateRecord : NameUse::Conflict;
        }
    }
    if (!whole && !record && to.empty()) return NameUse::Free;

    // Check the complete span of the definitions that would share a plate.
    // Comparing only each one with the selected swatch misses opposite deviations.
    Table::Detail::Sources sources;
    std::vector<Table::Definition> definitions;
    auto add = [&](char const *text) {
        auto colour = text ? Table::Detail::original(*doc, text) : std::nullopt;
        auto alt = colour && colour->getOpacity() == 1 ? sources.components(*colour) : std::nullopt;
        if (!alt) return false;
        definitions.push_back({{}, *alt, {}});
        return true;
    };
    if (record && (moving.empty() || !add(record->attribute("alternate")))) return NameUse::PlateRecord;
    for (auto const &member : moving) {
        if (whole && !valid_tint(member.node)) return NameUse::Conflict;
        if (!add(member.node->attribute(ATTR_ALTERNATE))) return record ? NameUse::PlateRecord : NameUse::Conflict;
    }
    auto const alternate = ink ? std::optional(ink->alternate) : swatch_colour(swatch);
    if (!alternate || (moving.empty() && !add(alternate->toString(false).c_str()))) return NameUse::Conflict;
    for (auto node : to) {
        // The editor must also treat these as one family after the join.
        // E.g. CSS names and RGB triples can export the same plate numbers.
        auto const member = read(node);
        if (!member || !member->alternate.isClose(*alternate, 1e-3) || !add(node->attribute(ATTR_ALTERNATE))) {
            return NameUse::Conflict;
        }
    }
    if (Table::Detail::conflicting_definitions(definitions)) return record ? NameUse::PlateRecord : NameUse::Conflict;
    return whole || record ? NameUse::Free : NameUse::Same;
}

/// Validate and collect the complete edit before touching the XML.
int put_name(SPDocument *doc, Ink const &ink, std::string const &new_name, NameUse required)
{
    PlateEdit edit;
    if (edit.check(doc, new_name, &ink, nullptr, true) != required || edit.moving.empty()) return 0;
    int changed = 0;
    if (edit.record) {
        edit.record->setAttribute("name", new_name);
        ++changed;
    }
    for (auto [member, tint] : edit.moving) {
        member->setAttribute(ATTR_INK, new_name);
        if (!is_element(member, "svg:stop") && !is_element(member, "svg:image")) {
            member->setAttribute("inkscape:label", shown_name(new_name) + label_suffix(member, ink.name, tint));
        }
        ++changed;
    }
    return changed;
}

bool collect_definition(PlateEdit &edit, SPDocument *doc, Ink const &ink)
{
    auto const &name = ink.name;
    if (!doc || !Inkscape::Ink::Detail::valid_ink_name(name) || is_blank(name) ||
        name == "All" || name == "[Registration]" || name == "None" ||
        name == "Cyan" || name == "Magenta" || name == "Yellow" || name == "Black") return false;
    auto const result = edit.collect(doc, &ink, nullptr, nullptr, PlateEdit::Scope::WholePlate);
    return result == NameUse::Free && !edit.moving.empty();
}

} // namespace

bool can_edit_definition(SPDocument *doc, Ink const &ink, bool *conflicting_stop)
{
    PlateEdit edit;
    bool const allowed = collect_definition(edit, doc, ink);
    if (conflicting_stop) *conflicting_stop = edit.conflicting_stop;
    return allowed;
}

bool plate_blocks_recolour(SPDocument *doc, Ink const &ink)
{
    // XML element names are interned. Until a plate table has been opened
    // there is no reason to search the drawing every time the picker updates.
    if (!g_quark_try_string("proof:inks")) return false;
    return PlateEdit{}.collect(doc, &ink, nullptr, nullptr, PlateEdit::Scope::Check) == NameUse::PlateRecord;
}

static int write_alternate(SPDocument *doc, PlateEdit const &edit, Colors::Color const &new_alternate, bool precise)
{
    auto const text = precise ? definition_text(new_alternate) : new_alternate.toString(false);
    int changed = 0;
    if (edit.record || precise) {
        namespace Table = Inkscape::Ink;
        auto const colour = Table::Detail::original(*doc, text);
        if (!colour || colour->getOpacity() != 1 || !Table::Detail::Sources{}.components(*colour)) return 0;
    }
    if (edit.record) {
        edit.record->setAttribute("alternate", text);
        ++changed;
    }
    for (auto [member, tint] : edit.moving) {
        member->setAttribute(ATTR_ALTERNATE, text);
        if (is_element(member, "svg:image")) {
            RetainedSamples::redraw(*member, doc);
        } else {
            set_stop_color(member, display_color(new_alternate, tint), precise);
        }
        ++changed;
    }
    return changed;
}

int redefine(SPDocument *doc, Ink const &ink, Colors::Color const &new_alternate)
{
    PlateEdit edit;
    if (edit.collect(doc, &ink) != NameUse::Free || edit.moving.empty()) return 0;
    return write_alternate(doc, edit, new_alternate, false);
}

int edit_definition(SPDocument *doc, Ink const &ink, Colors::Color const &new_alternate, bool *conflicting_stop)
{
    PlateEdit edit;
    bool const allowed = new_alternate.getSpace() == ink.alternate.getSpace() && new_alternate.getOpacity() == 1 &&
                         collect_definition(edit, doc, ink);
    if (conflicting_stop) *conflicting_stop = edit.conflicting_stop;
    return allowed ? write_alternate(doc, edit, new_alternate, true) : 0;
}

NameUse name_use(SPDocument *doc, Ink const &ink, std::string const &new_name)
{
    return PlateEdit{}.check(doc, new_name, &ink, nullptr);
}

NameUse name_use(SPDocument *doc, XML::Node const *swatch, std::string const &name)
{
    auto const own = read(swatch);
    if (own && own->name == name) {
        return NameUse::Free;
    }
    return PlateEdit{}.check(doc, name, nullptr, swatch);
}

int rename(SPDocument *doc, Ink const &ink, std::string const &new_name)
{
    // The panel renames with each key typed. Passing through another ink's name must not take that
    // ink along with the next key.
    return put_name(doc, ink, new_name, NameUse::Free);
}

int join(SPDocument *doc, Ink const &ink, std::string const &name)
{
    return put_name(doc, ink, name, NameUse::Same);
}

bool make_spot(SPDocument *doc, XML::Node *swatch, std::string const &name)
{
    // Undo can restore an ink between a panel refresh and the click. A
    // second activation must not replace a tint with a new full-strength ink.
    if (!swatch || read(swatch)) return false;
    auto const color = swatch_colour(swatch);
    if (!color) {
        return false;
    }
    // One more swatch of an ink with the same definition is fine: no other swatch changes.
    if (auto const use = name_use(doc, swatch, name); use != NameUse::Free && use != NameUse::Same) {
        return false;
    }
    swatch->setAttribute(ATTR_INK, name);
    swatch->setAttribute(ATTR_ALTERNATE, color->toString(false));
    swatch->removeAttribute(ATTR_TINT);
    swatch->setAttribute("inkscape:label", name);
    return true;
}

int make_process(SPDocument *doc, Ink const &ink)
{
    // Release even obsolete ink labels on recoloured stops without changing their colours.
    auto const members = family_including_recoloured(doc, ink);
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

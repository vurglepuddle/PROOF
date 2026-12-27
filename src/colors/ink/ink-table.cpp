// SPDX-License-Identifier: GPL-2.0-or-later
#include "ink-source.h"

#include <algorithm>
#include <cmath>
#include <glibmm/ustring.h>
#include "colors/cms/profile.h"
#include "colors/document-cms.h"
#include "colors/parser.h"
#include "colors/spaces/cms.h"
#include "document.h"
#include "object/sp-root.h"
#include "spot-ink.h"
#include "xml/node.h"

namespace Inkscape::Ink {
namespace Detail {

std::optional<double> number(char const *text)
{
    if (!text) return {};
    char *end = nullptr;
    auto value = g_ascii_strtod(text, &end);
    if (end == text || !std::isfinite(value)) return {};
    while (g_ascii_isspace(*end)) ++end;
    if (*end) return {};
    return value;
}

// DocumentCMS::parse interprets untagged colours in the assigned space. Here
// we need the original numbers, and an unresolved ICC name must stay unknown.
std::optional<Colors::Color> original(SPDocument const &doc, std::string const &text)
{
    Colors::Space::Type type;
    std::string name;
    std::vector<double> values, fallback;
    if (!Colors::Parsers::get().parse(text, type, name, values, fallback)) return {};
    if (type != Colors::Space::Type::CMS) {
        if (text.find("icc-color(") != std::string::npos) return {};
        return Colors::Color::ifValid(type, std::move(values));
    }
    auto space = doc.getDocumentCMS().getSpace(name);
    if (!space || !space->hasValidCmsProfile() || values.size() != space->getComponentCount()) return {};
    return Colors::Color(space, std::move(values));
}

ProfileRef Sources::freeze(std::shared_ptr<Colors::CMS::Profile> const &profile)
{
    if (!profile) return {};
    auto [it, inserted] = profiles.try_emplace(profile);
    if (inserted) {
        try {
            auto data = profile->dumpData();
            if (!data.empty()) it->second = std::make_shared<std::vector<unsigned char> const>(std::move(data));
        } catch (Colors::CMS::CmsProfileError const &) {
            // Remember the failed extraction for every use in this capture.
            return {};
        }
    }
    return it->second;
}

std::optional<AlternateColour> Sources::components(Colors::Color const &colour)
{
    using Colors::Space::Type;
    auto const &space = colour.getSpace();
    auto const icc = space->getType() == Type::CMS;
    AlternateColour result{};
    if (icc) {
        if (!space->hasValidCmsProfile()) return {};
        result.profile = freeze(space->getProfile());
        if (!result.profile) return {};
    }
    auto const count = space->getComponentCount();
    if (count > 4 || colour.getValues().size() < count) return {};
    for (unsigned i = 0; i < count; ++i) {
        auto const value = colour[i];
        if (!std::isfinite(value) || value < 0 || value > 1) return {};
        result.solid[i] = value;
    }
    switch (icc ? space->getComponentType() : space->getType()) {
        case Type::CMYK: result.space = icc ? SourceSpace::IccCMYK : SourceSpace::DeviceCMYK; break;
        case Type::Gray: result.space = icc ? SourceSpace::IccGray : SourceSpace::DeviceGray; break;
        case Type::CSSNAME:
        case Type::RGB: result.space = icc ? SourceSpace::IccRGB : SourceSpace::DeviceRGB; break;
        case Type::LAB:
            if (icc) return {};
            result.space = SourceSpace::Lab;
            result.solid[0] *= 100;
            for (int i : {1, 2}) result.solid[i] = 255 * result.solid[i] - 128;
            break;
        default: return {};
    }
    return result;
}

} // namespace Detail

static bool same_space(AlternateColour const &a, AlternateColour const &b)
{
    return a.space == b.space && (a.profile == b.profile ||
           (a.profile && b.profile && *a.profile == *b.profile));
}

bool AlternateColour::operator==(AlternateColour const &other) const
{
    return same_space(*this, other) && solid == other.solid;
}

bool Detail::valid_ink_name(std::string_view name)
{
    return !name.empty() && name.size() <= G_MAXSSIZE &&
           g_utf8_validate(name.data(), static_cast<gssize>(name.size()), nullptr) &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

bool Detail::conflicting_definitions(std::span<Definition const> seen)
{
    if (seen.size() < 2) return false;
    auto const &first = seen.front().alternate;
    auto lo = first.solid, hi = lo;
    std::optional<InkProperties> properties;
    // Comparing only against the canonical definition misses opposite deviations.
    for (auto const &def : seen) {
        if (def.properties) {
            if (properties && properties != def.properties) return true;
            properties = def.properties;
        }
        auto const &alt = def.alternate;
        if (!same_space(first, alt)) return true;
        for (unsigned i = 0; i < lo.size(); ++i) {
            lo[i] = std::min(lo[i], alt.solid[i]);
            hi[i] = std::max(hi[i], alt.solid[i]);
            auto const scale = first.space == SourceSpace::Lab ? (i == 0 ? 100. : 255.) : 1.;
            if (hi[i] - lo[i] > scale * 1e-4) return true;
        }
    }
    return false;
}

static std::string search_key(std::string const &name)
{
    auto normalized = Glib::ustring(name).normalize(Glib::NormalizeMode::NFKC).casefold();
    Glib::ustring key;
    bool space = false;
    for (auto c : normalized) {
        if (g_unichar_isspace(c)) {
            space = !key.empty();
        } else {
            if (space) key += ' ';
            key += c;
            space = false;
        }
    }
    return key.raw();
}

InkTable::InkTable(SPDocument const &doc)
{
    struct Row {
        InkDef ink;
        int priority = 0;
        std::vector<Definition> definitions;
    };
    std::map<std::string, Row, std::less<>> rows;
    for (auto name : {"Cyan", "Magenta", "Yellow", "Black"}) {
        auto &ink = rows[name].ink;
        ink.name = name;
        ink.process = true;
    }

    Detail::Sources sources;
    unsigned index = 0;
    auto visit = [&](XML::Node const &node) {
        bool const entry = std::string_view(node.name()) == "proof:ink" && node.parent() &&
                           std::string_view(node.parent()->name()) == "proof:inks";
        auto const name = node.attribute(entry ? "name" : "proof:ink");
        if (!name && !entry) return;
        if (std::string_view(node.name()) == "svg:stop" && SpotInk::recoloured(&node)) return;
        ++index;
        auto const id = node.attribute("id");
        auto const carrier = id && *id ? std::string(id) : std::string(node.name()) + " #" + std::to_string(index);
        auto problem = [&](char const *reason) { _problems.push_back({carrier, reason}); };
        if (!name || !*name) return problem("Spot ink name is empty.");
        if (!Detail::valid_ink_name(name)) return problem("Invalid ink name.");
        if (std::string_view(name) == "All" || std::string_view(name) == "None") return;
        auto &row = rows[name];
        row.ink.name = name;
        auto const tint_text = node.attribute("proof:ink-tint");
        auto tint = tint_text ? Detail::number(tint_text) : std::optional(1.);
        bool const valid_tint = tint && *tint >= 0 && *tint <= 1;
        if (!valid_tint) problem("Invalid spot tint.");
        auto const text = node.attribute(entry ? "alternate" : "proof:ink-alternate");
        auto colour = text ? Detail::original(doc, text) : std::nullopt;
        auto alt = colour && colour->getOpacity() == 1 ? sources.components(*colour) : std::nullopt;
        if (!alt) return problem("Unresolved full-strength ink alternate.");
        auto &def = row.definitions.emplace_back(Definition{carrier, *alt, {}});
        if (entry) {
            auto &properties = def.properties.emplace();
            auto attr = [&](char const *key) -> std::string_view {
                auto value = node.attribute(key);
                return value ? value : "";
            };
            auto role = attr("role"), laydown = attr("laydown");
            if (role == "White") properties.role = InkRole::White;
            else if (role == "Varnish") properties.role = InkRole::Varnish;
            else if (role == "Cut") properties.role = InkRole::Cut;
            else if (role == "OtherFinishing") properties.role = InkRole::OtherFinishing;
            else if (!role.empty() && role != "Colour") problem("Unknown ink role.");
            if (laydown == "Opaque") properties.laydown = InkLaydown::Opaque;
            else if (laydown == "OpaqueIgnore") properties.laydown = InkLaydown::OpaqueIgnore;
            else if (!laydown.empty() && laydown != "Transparent") problem("Unknown ink laydown.");
            if (auto density = node.attribute("density")) {
                properties.neutral_density = Detail::number(density);
                if (!properties.neutral_density) problem("Invalid ink density.");
            }
        }
        int const priority = entry ? 3 : tint == 1 ? 2 : 1;
        if (!valid_tint || priority <= row.priority) return;
        row.priority = priority;
        row.ink.canonical = def;
        if (def.properties) static_cast<InkProperties &>(row.ink) = *def.properties;
    };
    // Walk XML once. Clone shadow trees must not create extra definitions.
    auto const *root = doc.getRoot()->getRepr();
    for (auto node = root; node;) {
        if (node->type() == XML::NodeType::ELEMENT_NODE) visit(*node);
        if (node->firstChild()) {
            node = node->firstChild();
        } else {
            while (node != root && !node->next()) node = node->parent();
            node = node == root ? nullptr : node->next();
        }
    }
    std::map<std::string, std::vector<InkId>> similar;
    auto append = [&](Row &row) {
        auto id = static_cast<InkId>(_inks.size());
        similar[search_key(row.ink.name)].push_back(id);
        if (Detail::conflicting_definitions(row.definitions)) _conflicts.push_back({id, std::move(row.definitions)});
        _inks.push_back(std::move(row.ink));
    };
    for (auto name : {"Cyan", "Magenta", "Yellow", "Black"}) {
        append(rows.at(name));
        rows.erase(name);
    }
    for (auto &[name, row] : rows) append(row);
    for (auto &[key, ids] : similar) if (ids.size() > 1) _near.push_back(std::move(ids));
}

std::optional<InkId> InkTable::find(std::string_view name) const
{
    for (InkId i = 0; i < FirstSpot; ++i) if (_inks[i].name == name) return i;
    auto it = std::lower_bound(_inks.begin() + FirstSpot, _inks.end(), name,
                               [](InkDef const &ink, auto key) { return ink.name < key; });
    if (it == _inks.end() || it->name != name) return {};
    return static_cast<InkId>(it - _inks.begin());
}

std::shared_ptr<InkTable const> InkTable::build(SPDocument const &doc)
{
    return doc.getDocumentCMS().inkTable();
}

} // namespace Inkscape::Ink

namespace Inkscape::Colors {

std::shared_ptr<Ink::InkTable const> DocumentCMS::inkTable() const
{
    // XML metadata edits need not trigger a style update. Reconcile at the
    // snapshot boundary, never while resolving individual objects.
    auto next = std::shared_ptr<Ink::InkTable>(new Ink::InkTable(*_document));
    if (_inks) {
        if (_inks->_inks == next->_inks && _inks->_conflicts == next->_conflicts &&
            _inks->_problems == next->_problems) return _inks;
        next->_revision = _inks->_revision + 1;
    }
    return _inks = std::move(next);
}

} // namespace Inkscape::Colors

// SPDX-License-Identifier: GPL-2.0-or-later
#include "page-input.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <glibmm/regex.h>
#include <glibmm/i18n.h>

#include "document.h"
#include "document-undo.h"
#include "object/sp-page.h"
#include "page-manager.h"
#include "ui/icon-names.h"
#include "util/expression-evaluator.h"
#include "xml/node.h"

namespace Inkscape::UI::Toolbar::PageInput {
namespace {

struct Measure {
    double value;
    bool percent = false;
};

std::optional<Measure> literal(std::string const &token, Util::Unit const &unit)
{
    char *end = nullptr;
    auto const number = g_ascii_strtod(token.c_str(), &end);
    if (end == token.c_str() || !std::isfinite(number)) return {};
    if (*end == '%' && !end[1]) {
        static auto const percent = Util::Unit::create("%");
        if (auto value = Util::ExpressionEvaluator::evaluateInput(token, *percent)) return Measure{*value, true};
        return {};
    }
    for (; *end; ++end) {
        if (!g_ascii_isalpha(*end)) return {};
    }
    if (auto value = Util::ExpressionEvaluator::evaluateInput(token, unit)) return Measure{*value};
    return {};
}

// Retain the original one-to-four side notation, including mixed lengths
// and percentages. A space before a signed number starts another side.
// Only an unambiguous single calculation can replace the entire list.
std::optional<std::array<Measure, 4>> parse(std::string const &text, Util::Unit const &unit)
{
    if (text.empty() || text.size() > 256 || text.find('\0') != std::string::npos ||
        !g_utf8_validate(text.c_str(), -1, nullptr)) return {};

    auto const start = text.find_first_not_of(" \r\n\t");
    if (start == std::string::npos) return {};
    auto const input = text.substr(start, text.find_last_not_of(" \r\n\t") + 1 - start);
    if (input.front() == ',' || input.back() == ',') return {};
    auto const parts = Glib::Regex::split_simple("\\s*[,\\s]\\s*", input.c_str());
    std::array<Measure, 4> values{};
    if (!parts.empty() && parts.size() <= 4) {
        unsigned i = 0;
        for (auto const &token : parts) {
            auto const item = literal(token.raw(), unit);
            if (!item) break;
            values[i++] = *item;
        }
        if (i == parts.size()) {
            // Expand before scaling. Top and right can have different
            // document scales even when their printed sizes are equal.
            for (; i < 4; ++i) values[i] = values[i < 2 ? 0 : i - 2];
            return values;
        }
    }
    if (input.find(',') != std::string::npos) return {};
    auto const value = Util::ExpressionEvaluator::evaluateInput(input, unit);
    if (!value) return {};
    values.fill(Measure{*value});
    return values;
}

std::optional<double> user_length(SPDocument &document, BoxSide side, double value)
{
    auto const scale = document.getDocumentScale()[SVGBox::get_scale_axis(side)];
    if (!std::isfinite(scale) || scale <= 0) return {};
    auto const size = document.getDisplayUnit()->convert(value, "px") / scale;
    if (!std::isfinite(size) || (!size && value)) return {};
    return size;
}

// Keep the shortest round-trip representation for each side. A one-side
// edit must not round its neighbours to the SVG export precision.
std::optional<std::string> encoded(SVGBox const &box)
{
    std::array<std::string, 4> terms;
    unsigned count = 0;
    for (auto const &side : {box.top(), box.right(), box.bottom(), box.left()}) {
        auto const percent = side.unit == SVGLength::PERCENT;
        auto const value = percent ? side.value * 100 : side.computed;
        // Page labels and subsequent SVG writes use integer conversions.
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<int>::max()) return {};
        char buffer[64];
        auto const result = std::to_chars(buffer, buffer + sizeof(buffer), value == 0 ? 0. : value);
        if (result.ec != std::errc{}) return {};
        terms[count++] = std::string(buffer, result.ptr) + (percent ? "%" : "");
    }
    if (terms[3] == terms[1]) {
        --count;
        if (terms[2] == terms[0]) {
            --count;
            if (terms[1] == terms[0]) --count;
        }
    }
    auto text = terms[0];
    for (unsigned i = 1; i < count; ++i) text += " " + terms[i];
    return text;
}

Result commit(SPDocument &document, Field field, SVGBox const &box)
{
    auto &pages = document.getPageManager();
    auto const margin = field == Field::Margin;
    auto const data = encoded(box);
    if (!data) return Result::Invalid;
    if (auto page = pages.getSelected()) {
        auto const &current = margin ? page->getMarginBox() : page->getBleedBox();
        if (current ? encoded(current) == data : box.isZero()) return Result::Unchanged;
    } else if (box.isZero()) {
        return Result::Unchanged;
    }

    // Only now may a single-page drawing acquire a page. Write all
    // four sides in user coordinates through the normal XML listener.
    if (!pages.hasPages() && (!document.preferredBounds() || !document.getDefs())) return Result::Invalid;
    pages.enablePages();
    auto const page = pages.getSelected();
    if (!page || !page->getRepr()) return Result::Invalid;
    page->getRepr()->setAttributeOrRemoveIfEmpty(margin ? "inkscape:margin" : "inkscape:bleed", *data);
    DocumentUndo::maybeDone(&document, margin ? "page-margin" : "page-bleed",
                            margin ? RC_("Undo", "Edit page margin") : RC_("Undo", "Edit page bleed"),
                            INKSCAPE_ICON("tool-pages"));
    return Result::Changed;
}

} // namespace

std::optional<Geom::Point> parseSize(std::string const &input, Util::Unit const &display)
{
    if (input.empty() || input.size() > 256 || input.find('\0') != std::string::npos ||
        !g_utf8_validate(input.c_str(), -1, nullptr)) return {};

    auto length = [&](std::string const &text) -> std::optional<double> {
        auto const value = Util::ExpressionEvaluator::evaluateInput(text, display);
        if (!value) return {};
        auto const px = display.convert(*value, "px");
        if (!std::isfinite(px) || px <= 0 || px > std::numeric_limits<int>::max()) return {};
        return px;
    };
    auto dimensions = [&](std::string const &w, std::string const &h) -> std::optional<Geom::Point> {
        auto const width = length(w);
        auto const height = length(h);
        if (!width || !height) return {};
        return Geom::Point(*width, *height);
    };

    // Retain shorthand such as 15x10cm (both in cm), 30,4-40.2,
    // 20',40" and a pair separated by a space or an asterisk.
    static auto const number = R"re(([0-9]+[.,]?[0-9]*|\.[0-9]+) *(px|pt|pc|mm|cm|m|in|"|ft|')?)re";
    static auto const pair = Glib::Regex::create(Glib::ustring{"^ *"} + number + " *[ *Xx×,-] *" + number + " *$",
                                                 Glib::Regex::CompileFlags::OPTIMIZE |
                                                 Glib::Regex::CompileFlags::CASELESS);
    Glib::MatchInfo match;
    auto compact = input;
    std::replace_if(compact.begin(), compact.end(), [](char c) { return g_ascii_isspace(c); }, ' ');
    if (pair->match(compact.c_str(), match)) {
        auto part = [&](int i, int fallback) {
            auto value = match.fetch(i).raw();
            std::replace(value.begin(), value.end(), ',', '.');
            auto unit = match.fetch(i + 1).raw();
            if (unit.empty()) unit = match.fetch(fallback).raw();
            if (unit == "\"") unit = "in";
            if (unit == "'") unit = "ft";
            return value + unit;
        };
        return dimensions(part(1, 4), part(3, 2));
    }

    // With arithmetic, require an explicit width-by-height separator.
    // Keep parentheses inside the measurements, and skip the x in px.
    auto text = input;
    for (auto at = text.find("×"); at != std::string::npos; at = text.find("×", at + 1)) {
        text.replace(at, sizeof("×") - 1, "x");
    }
    for (auto i = text.find_first_of("xX"); i != std::string::npos; i = text.find_first_of("xX", i + 1)) {
        if (i && g_ascii_tolower(text[i - 1]) == 'p') continue;
        return dimensions(text.substr(0, i), text.substr(i + 1));
    }
    return {};
}

Result apply(SPDocument &document, Field field, std::string const &text)
{
    auto const values = parse(text, *document.getDisplayUnit());
    if (!values) return Result::Invalid;
    if (auto page = document.getPageManager().getSelected()) {
        // The toolbar shows rounded labels. Enter on an untouched label
        // must preserve the original full-precision measurements.
        if (text == (field == Field::Margin ? page->getMarginLabel() : page->getBleedLabel())) {
            return Result::Unchanged;
        }
    }
    SVGBox box;
    box.set(0.);
    for (auto side : {BOX_TOP, BOX_RIGHT, BOX_BOTTOM, BOX_LEFT}) {
        auto const &[value, percent] = (*values)[side];
        if (percent) {
            char buffer[G_ASCII_DTOSTR_BUF_SIZE];
            auto const token = std::string(g_ascii_dtostr(buffer, sizeof(buffer), value)) + "%";
            if (!box.fromString(side, token, "", Geom::Scale(1))) return Result::Invalid;
        } else {
            auto size = user_length(document, side, value);
            if (!size) return Result::Invalid;
            box.set(side, *size);
        }
    }
    return commit(document, field, box);
}

Result applyMarginSide(SPDocument &document, BoxSide side, double display_value)
{
    auto size = user_length(document, side, display_value);
    if (!size) return Result::Invalid;
    SVGBox box;
    auto page = document.getPageManager().getSelected();
    if (page && page->getMarginBox()) {
        box = page->getMarginBox();
    } else {
        box.set(0.);
    }
    box.set(side, *size);
    return commit(document, Field::Margin, box);
}

} // namespace Inkscape::UI::Toolbar::PageInput

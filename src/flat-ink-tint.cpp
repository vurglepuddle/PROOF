// SPDX-License-Identifier: GPL-2.0-or-later
#include "flat-ink-tint.h"

#include <string_view>
#include <glib.h>

#include "document.h"
#include "object/sp-defs.h"
#include "object/sp-gradient.h"
#include "object/sp-shape.h"
#include "object/sp-stop.h"
#include "style.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace Inkscape::FlatInkTint {
namespace {

bool same_definition(SpotInk::Ink const &a, SpotInk::Ink const &b)
{
    // Color::operator== allows a small difference for display round trips.
    return a.name == b.name && a.alternate.getSpace() == b.alternate.getSpace() &&
           a.alternate.getValues() == b.alternate.getValues();
}

std::optional<SpotInk::Ink> solid_ink(SPGradient *swatch)
{
    if (!swatch || !swatch->isSolid() || !swatch->getId()) return {};
    auto const ink = SpotInk::read(swatch->getRepr());
    if (!ink || ink->name == "All" || ink->name == "None" || ink->name == "[Registration]") return {};
    // The generic swatch reader cannot resolve a document's named ICC profile.
    if (std::string_view(swatch->getAttribute("proof:ink-alternate")).find("icc-color(") != std::string_view::npos) {
        return {};
    }
    if (auto value = swatch->getAttribute("proof:ink-tint")) {
        // read() clamps bad input for display. Do not silently repair it during an edit.
        char *end = nullptr;
        auto const number = g_ascii_strtod(value, &end);
        if (end == value || *end || number != ink->tint) return {};
    }
    auto const stop = swatch->getFirstStop();
    if (!stop || !stop->style) return {};
    auto const colour = stop->getColor();
    if (colour.getOpacity() != 1 || !SpotInk::shows(*ink, colour)) return {};
    return ink;
}

bool owns_paint(SPItem *item, bool fill, SPGradient *expected)
{
    if (!item || !item->document || !item->style || !expected || expected->document != item->document) return false;
    auto paint = item->style->getFillOrStroke(fill);
    return paint->isPaintserver() && paint->href->getObject() == expected;
}

std::optional<SpotInk::Ink> editable(SPItem *item, bool fill, SPGradient *expected)
{
    auto const paint = item->style->getFillOrStroke(fill);
    auto const defs = item->document->getDefs();
    if (!is<SPShape>(item) || item->cloned || !item->parent || item->isLocked() || item->isInMask() ||
        !defs || defs->isAncestorOf(item) || expected->parent != defs || paint->isDerived() || paint->important) {
        return {};
    }
    return solid_ink(expected);
}

SPGradient *new_swatch(SPDocument *doc, SPGradient *source, SpotInk::Ink const &ink)
{
    // Use the ordinary swatch builder and the document's id space, but
    // isolate its fuzzy lookup. Even 99.9999% is a distinct requested tint.
    auto draft = sp_repr_document_new("svg:defs");
    auto release = scope_exit([&] { GC::release(draft); });
    SpotInk::ensure(draft, draft->root(), doc, ink);
    auto node = draft->root()->firstChild();
    node->setAttribute("proof:ink-alternate", source->getAttribute("proof:ink-alternate"));
    if (ink.tint < 1) {
        char number[G_ASCII_DTOSTR_BUF_SIZE];
        node->setAttribute("proof:ink-tint", g_ascii_dtostr(number, sizeof number, ink.tint));
        std::string percent = g_ascii_formatd(number, sizeof number, "%.4f", ink.tint * 100);
        while (percent.back() == '0') percent.pop_back();
        if (percent.back() == '.') percent.pop_back();
        node->setAttribute("inkscape:label", ink.name + " " + percent + "%");
    }

    auto defs = doc->getDefs()->getRepr();
    auto repr = node->duplicate(doc->getReprDoc());
    defs->appendChild(repr);
    auto swatch = cast<SPGradient>(doc->getObjectByRepr(repr));
    // A stylesheet can override even a newly created stop's inline style.
    auto const actual = solid_ink(swatch);
    if (!actual || !same_definition(*actual, ink) || actual->tint != ink.tint) {
        defs->removeChild(repr);
        swatch = nullptr;
    }
    GC::release(repr);
    return swatch;
}

} // namespace

std::optional<SpotInk::Ink> inspect(SPItem *item, bool fill, SPGradient *expected)
{
    if (!owns_paint(item, fill, expected)) return {};
    return editable(item, fill, expected);
}

Result apply(SPItem *item, bool fill, SPGradient *expected, SpotInk::Ink const &before, double tint)
{
    if (!(tint >= 0 && tint <= 1)) return Result::Unsupported;
    if (!owns_paint(item, fill, expected)) return Result::Stale;
    auto ink = editable(item, fill, expected);
    if (!ink) return Result::Unsupported;
    if (!same_definition(*ink, before) || ink->tint != before.tint) return Result::Stale;
    if (ink->tint == tint) return Result::Unchanged;
    auto doc = item->document;
    if (SpotInk::conflicts(doc, *ink)) return Result::Conflict;
    ink->tint = tint;

    // Never retint a shared definition in place. Reuse only a real, intact
    // swatch at the requested tint, not a nearby tint or another kind of object.
    SPGradient *target = nullptr;
    for (auto &child : doc->getDefs()->children) {
        auto swatch = cast<SPGradient>(&child);
        if (!swatch) continue;
        auto const candidate = SpotInk::read(swatch->getRepr());
        if (!candidate || candidate->name != ink->name || candidate->tint != tint) continue;
        if (!same_definition(*candidate, *ink)) return Result::Conflict;
        if (!solid_ink(swatch)) return Result::Unsupported;
        target = swatch;
        break;
    }
    if (!target) target = new_swatch(doc, expected, *ink);
    if (!target) return Result::Unsupported;
    sp_style_set_property_url(item, fill ? "fill" : "stroke", target, false);
    return Result::Changed;
}

} // namespace Inkscape::FlatInkTint

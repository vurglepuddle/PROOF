// SPDX-License-Identifier: GPL-2.0-or-later
#include "overprint-controls.h"

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <algorithm>
#include <glibmm/i18n.h>
#include "document-undo.h"
#include "extension/internal/pdfoutput/overprint.h"
#include "object/sp-flowtext.h"
#include "object/sp-shape.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "style.h"
#include "text-editing.h"
#include "xml/repr.h"

namespace Inkscape::UI::Dialog {
namespace {

namespace PDF = Extension::Internal::PdfBuilder;
using Ink::PaintResolver;

struct Target {
    SPItem *item;
    SPObject *owner;
    Ink::Overprint flags;
    SPString *part = nullptr;
    unsigned start = 0, length = 0;
};

// Capture all inherited pairs before editing any parent. A local pair replaces
// both flags, so changing one must preserve the other on every selected run.
std::vector<Target> targets(PrintSelection const &selection, bool stroke)
{
    std::vector<Target> out;
    auto add = [&](SPItem *item, SPObject *owner) {
        auto style = owner->style;
        if (!style || (stroke ? style->stroke.isNone() : style->fill.isNone())) return false;
        if (stroke && style->stroke_width.computed <= 0 && !style->stroke_extensions.hairline) return false;
        auto flags = PaintResolver::overprint(*owner);
        if (is<SPUse>(item)) {
            for (auto use = cast<SPUse>(owner->parent); use; use = cast<SPUse>(use->parent)) {
                auto copy = PaintResolver::overprint(*use);
                if (use->getAttribute("proof:overprint")) {
                    flags.fill = copy.fill;
                    flags.stroke = copy.stroke;
                }
                if (copy.mode) flags.mode = copy.mode;
            }
        }
        out.push_back({item, owner, flags});
        return true;
    };
    for (auto item : selection.items) {
        if (is<SPShape>(item)) {
            add(item, item);
        } else if (is<SPUse>(item)) {
            auto child = item;
            while (auto use = cast<SPUse>(child)) child = use->child;
            if (!is<SPShape>(child)) return {};
            add(item, child);
        } else if (is<SPText>(item) || is<SPFlowtext>(item)) {
            if (!selection.range) {
                auto collect = [&](auto &self, SPObject *parent) -> void {
                    bool added = false;
                    for (auto &child : parent->children) {
                        if (is<SPString>(&child)) {
                            if (!added) add(item, parent);
                            added = true;
                        } else {
                            self(self, &child);
                        }
                    }
                };
                collect(collect, item);
                continue;
            }
            auto const layout = te_get_layout(item);
            auto [first, last] = *selection.range;
            if (last < first) std::swap(first, last);
            SPString *previous = nullptr;
            bool eligible = false;
            auto end = layout->charIndexToIterator(last);
            for (auto it = layout->charIndexToIterator(first); it < end; it.nextCharacter()) {
                SPObject *object = nullptr;
                layout->getSourceOfCharacter(it, &object);
                auto str = cast<SPString>(object);
                if (!str) continue;
                if (str != previous) {
                    previous = str;
                    eligible = add(item, str->parent);
                    if (!eligible) continue;
                    Glib::ustring::iterator start;
                    layout->getSourceOfCharacter(it, &object, &start);
                    auto &target = out.back();
                    target.part = str;
                    target.start = std::distance(str->string.begin(), start);
                }
                if (eligible) ++out.back().length;
            }
        } else {
            return {}; // no group-level overprint in the PDF model
        }
    }
    return out;
}

void apply(Target const &target, char const *pair)
{
    auto str = target.part;
    if (!str || (!str->getPrev() && !str->getNext() && target.length == str->string.size())) {
        auto dest = is<SPUse>(target.item) ? target.item : target.owner;
        dest->getRepr()->setAttribute("proof:overprint", pair);
        return;
    }

    // Only wrap the selected characters. A parent may also own text on
    // either side of an existing tspan, or position a whole line.
    auto parent = target.owner->getRepr();
    auto xml = parent->document();
    auto before = str->getPrev() ? str->getPrev()->getRepr() : nullptr;
    auto const value = str->string;
    if (target.start) {
        auto prefix = xml->createTextNode(value.substr(0, target.start).c_str());
        parent->addChild(prefix, before);
        before = prefix;
        GC::release(prefix);
    }
    auto span = xml->createElement(is<SPFlowtext>(target.item) ? "svg:flowSpan" : "svg:tspan");
    span->setAttribute("proof:overprint", pair);
    // SPString has already collapsed the source. Do not collapse it a
    // second time now that the selected spaces are at a span's edges.
    auto word = value.substr(target.start, target.length);
    if (!word.empty() && (word[0] == ' ' || word[word.size() - 1] == ' ')) {
        span->setAttribute("xml:space", "preserve");
    }
    auto chars = xml->createTextNode(word.c_str());
    span->appendChild(chars);
    GC::release(chars);
    parent->addChild(span, before);
    GC::release(span);
    auto tail = value.substr(target.start + target.length);
    if (tail.empty()) parent->removeChild(str->getRepr());
    else str->getRepr()->setContent(tail.c_str());
}

} // namespace

PrintControl overprint_control(PrintSelection const &selection, bool stroke)
{
    PrintControl state;
#ifdef WITH_CAPYPDF
    std::optional<PaintResolver> resolver;
#endif
    bool white = false;
    bool private_mode = false;
    bool private_copy = false;
    for (auto const &t : targets(selection, stroke)) {
        bool on = stroke ? t.flags.stroke : t.flags.fill;
        if (state.enabled && on != state.active) state.mixed = true;
        state.enabled = true;
        state.active |= on;
        if (!t.flags.unknown.empty()) state.warning = _("Invalid overprint flags or mode. Overprint was left off in the PDF.");
        if (!on) continue;
        private_mode |= t.flags.mode == 0u;
        if (is<SPUse>(t.item)) {
            auto source = PaintResolver::overprint(*t.owner);
            private_copy |= source.fill != t.flags.fill || source.stroke != t.flags.stroke;
        }
#ifdef WITH_CAPYPDF
        if (!resolver) resolver.emplace(*t.item->document);
        bool blocked = false;
        for (auto p = t.owner; p; p = p->parent) {
            if (auto item = cast<SPItem>(p)) blocked |= PDF::blocks_overprint(*item);
        }
        auto mode = t.flags.mode.value_or(1);
        auto paint = PDF::qualify_overprint(*resolver, *t.owner, *t.owner->style, stroke, mode, blocked);
        if (auto why = std::get_if<Ink::UnknownPaint>(&paint)) {
            if (state.warning.empty()) state.warning = std::string(_("PDF will leave overprint off. ")) + why->reason;
        } else {
            auto &colour = std::get<Ink::InkColour>(paint);
            white |= mode == 1 && colour.source == Ink::SourceSpace::DeviceCMYK &&
                     std::all_of(colour.process.begin(), colour.process.end(), [](double c) { return c == 0; });
        }
#else
        state.warning = _("This build has no PDF overprint support.");
#endif
    }
    auto note = [&](char const *message) {
        if (!state.warning.empty()) state.warning += "\n";
        state.warning += message;
    };
    if (white) note(_("Overprinting process white will disappear."));
    if (private_mode) note(_("Private Illustrator records keep the flags only, without mode 0."));
    if (private_copy) note(_("Private Illustrator records keep the original's overprint flags."));
    return state;
}

bool set_overprint(PrintSelection const &selection, bool stroke, bool active)
{
    bool changed = false;
    for (auto &t : targets(selection, stroke)) {
        auto &flag = stroke ? t.flags.stroke : t.flags.fill;
        if (flag == active && t.flags.unknown.empty()) continue;
        flag = active;
        apply(t, t.flags.fill ? (t.flags.stroke ? "fill stroke" : "fill") :
                               (t.flags.stroke ? "stroke" : "none"));
        changed = true;
    }
    if (!changed) return false;
    if (selection.range) te_update_layout_now_recursive(selection.items.front());
    DocumentUndo::done(selection.items.front()->document,
                       stroke ? RC_("Undo", "Overprint stroke") : RC_("Undo", "Overprint fill"), "");
    return true;
}

} // namespace Inkscape::UI::Dialog

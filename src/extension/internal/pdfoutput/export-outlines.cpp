// SPDX-License-Identifier: GPL-2.0-or-later
/** @file Outlining on an export copy, preserving cutting layers and inks. */

#include "export-outlines.h"

#include <algorithm>
#include <vector>
#include <stdexcept>
#include <glibmm/ustring.h>
#include <pango/pango-font.h>

#include "document.h"
#include "colors/ink/paint-resolver.h"
#include "libnrtype/text-paint.h"
#include "object/sp-clippath.h"
#include "object/sp-defs.h"
#include "object/sp-flowtext.h"
#include "object/sp-gradient.h"
#include "object/sp-item-group.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-pattern.h"
#include "object/sp-root.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "path-chemistry.h"
#include "path/path-outline.h"
#include "preferences.h"
#include "spot-ink.h"
#include "style.h"
#include "text-editing.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

void check_text_opacity(Text::Layout const &layout, std::string const &id, ExportReport &report)
{
    for (unsigned i = 0; i < layout.spans().size(); ++i) {
        auto const &span = layout.spans()[i];
        auto src = dynamic_cast<Text::Layout::InputStreamTextSource const *>(
            layout.input_stream()[span.in_input_stream_item]);
        if (!src || span.line(&layout).hidden || Text::span_paint(*src) != Text::SpanPaint::PartialOpacity) continue;
        auto const &style = *src->style;
        // A clip uses the silhouette regardless of alpha. There is no
        // partial colour to lose when this letter becomes a clipping path.
        for (auto p = style.object; p; p = p->parent) {
            if (is<SPClipPath>(p)) return;
        }
        if (!Text::span_has_ink(layout, i)) continue;
        report.add(id, _("Partial opacity on a text span was ignored. Set fill or stroke opacity instead."),
                   Severity::Warning, true);
        break;
    }
}

void report_missing_path_decoration(std::string const &id, ExportReport &report)
{
    report.add(id, _("An underline or strikethrough on a path could not be drawn. Check the lettering before printing."),
               Severity::Warning, true);
}

void check_path_decoration_gaps(Text::Layout const &layout, std::string const &id, ExportReport &report)
{
    for (unsigned i = 0; i + 1 < layout.spans().size(); ++i) {
        if (!Text::path_decoration_gap(layout, i)) continue;
        report.add(id, _("Check the gap at the bend between the separately styled underlines or strikethroughs."), Severity::Warning, true);
        break;
    }
}

bool is_cut_name(std::string_view name)
{
    static constexpr char const *names[] = {
        "cut", "cuts", "cutline", "cutlines", "cutcontour", "cutter", "cutting", "thrucut", "kisscut",
        "die", "dies", "dieline", "dielines", "diecut", "perf", "perfs", "perforation", "crease",
        "creases", "score", "scoreline", "fold", "foldline"
    };
    Glib::ustring word;
    auto matches = [&] { return std::any_of(std::begin(names), std::end(names), [&](auto n) { return word == n; }); };
    Glib::ustring const input{std::string(name)};
    std::vector<gunichar> const chars(input.begin(), input.end());
    for (unsigned i = 0; i < chars.size(); ++i) {
        auto const c = chars[i];
        bool const camel = i && g_unichar_isupper(c) &&
            (g_unichar_islower(chars[i - 1]) || (g_unichar_isupper(chars[i - 1]) &&
             i + 1 < chars.size() && g_unichar_islower(chars[i + 1])));
        if (!g_unichar_isalnum(c) || camel) {
            if (matches()) return true;
            word.clear();
        }
        if (g_unichar_isalnum(c)) word += g_unichar_tolower(c);
    }
    return matches();
}

namespace {

bool cutting_ink(SPObject *object)
{
    auto swatch = cast<SPGradient>(object->style ? object->style->getStrokePaintServer() : nullptr);
    if (!swatch || !swatch->isSolid()) return false;
    auto ink = SpotInk::read(swatch->getRepr());
    if (!ink && swatch->getVector()) ink = SpotInk::read(swatch->getVector()->getRepr());
    return ink && is_cut_name(ink->name);
}

bool has_cutting_ink(SPObject *object)
{
    if (cutting_ink(object)) return true;
    for (auto &child : object->children) {
        if (has_cutting_ink(&child)) return true;
    }
    return false;
}

bool has_stroke(SPObject *object)
{
    return object->style && !object->style->stroke.isNone() && object->style->stroke_width.computed > 0;
}

bool has_stroked_child(SPObject *object)
{
    if (has_stroke(object)) return true;
    for (auto &child : object->children) {
        if (has_stroked_child(&child)) return true;
    }
    return false;
}

bool can_paint_outline(SPItem *item)
{
    // Clones are detached before outlining. Check the copy where it now
    // stands, and skip unused templates even when grouped inside defs.
    for (SPObject *node = item; node; node = node->parent) {
        // The PDF paints referenced resources at their point of use.
        // A transparent group outside the resource cannot suppress it.
        if (is<SPMask>(node) || is<SPPattern>(node) || is<SPMarker>(node)) return node->isReferenced();
        if (node->style && (!node->style->opacity.value || node->style->display.computed == SP_CSS_DISPLAY_NONE)) {
            return false;
        }
        if (is<SPDefs>(node->parent)) return node->isReferenced();
    }
    return true;
}

// A failed glyph load can leave all neighbouring letters intact. Once the
// text becomes a path, there is no way to distinguish the gap from a space.
bool missing_outline_glyph(SPItem *item, Text::Layout const &layout)
{
    bool clip = false;
    bool transparent = false;
    for (SPObject *node = item; node; node = node->parent) {
        // Detached copies now carry their own IDs. Don't also blame a
        // template left behind in defs, including a group of text objects.
        if (is<SPDefs>(node->parent) && !node->isReferenced()) return false;
        if (node->style && node->style->display.computed == SP_CSS_DISPLAY_NONE) return false;
        if (node->style && !node->style->opacity.value) transparent = true;
        if (is<SPClipPath>(node)) clip = true;
    }
    if (!clip && transparent) return false;

    for (auto const &glyph : layout.glyphs()) {
        // As in Print Preflight, ignore invisible layout controls, spaces
        // and overflow. Glyph zero may produce a .notdef box instead.
        if (glyph.glyph == PANGO_GLYPH_EMPTY || (glyph.glyph && !(glyph.glyph & PANGO_GLYPH_UNKNOWN_FLAG))) continue;
        if (glyph.hidden || glyph.line(&layout).hidden) continue;
        auto const chars = glyph.characters(&layout);
        if (std::ranges::all_of(chars, [](gunichar c) { return g_unichar_isspace(c) || g_unichar_iscntrl(c); })) continue;
        auto const &span = glyph.span(&layout);
        if (clip) {
            auto src = dynamic_cast<Text::Layout::InputStreamTextSource const *>(
                layout.input_stream()[span.in_input_stream_item]);
            if (src && Text::span_outlines(*src)) return true;
        } else if (Text::span_has_ink(layout, &span - layout.spans().data())) {
            return true;
        }
    }
    return false;
}

// Called before replacing a carrier. Its proof attributes may disappear or
// the old stroke may become a fill, so do not apply a stale flag to new art.
void note_outline_overprint(SPObject *object, ExportReport &report)
{
    if (object->getAttribute("proof:overprint")) {
        auto const flags = Ink::PaintResolver::overprint(*object);
        if (flags.fill || flags.stroke || !flags.unknown.empty()) {
            report.add(object->getId() ? object->getId() : "(unnamed)",
                       _("Outlining changes the paint operations. Overprint was left off the outlines in the PDF."),
                       Severity::Warning);
        }
        object->getRepr()->removeAttribute("proof:overprint");
    }
    for (auto &child : object->children) note_outline_overprint(&child, report);
}

void unlink_clones(SPObject *object, ExportReport &report)
{
    if (auto use = cast<SPUse>(object)) {
        auto const id = std::string(use->getId() ? use->getId() : "(unnamed)");
        auto const flags = use->getAttribute("proof:overprint");
        auto const mode = use->getAttribute("proof:overprint-mode");
        std::string const overprint = flags ? flags : "", opm = mode ? mode : "";
        try { object = use->unlink(); }
        catch (std::exception const &e) { report.error(id, std::string(_("Could not unlink clone: ")) + e.what()); return; }
        catch (...) { report.error(id, _("Could not unlink clone: unknown exception.")); return; }
        if (!object) {
            report.error(id, _("Could not unlink clone for outline conversion."));
            return;
        }
        if (!overprint.empty()) object->getRepr()->setAttribute("proof:overprint", overprint.c_str());
        if (!opm.empty()) object->getRepr()->setAttribute("proof:overprint-mode", opm.c_str());
    }
    for (auto child : object->childList(false)) unlink_clones(child, report);
}

void outline(SPObject *object, bool text, bool strokes, ExportReport &report)
{
    if (!object) return;
    auto const object_id = std::string(object->getId() ? object->getId() : "(unnamed)");
    try {
        // A clip uses geometry alone; expanding its children's strokes would widen it.
        if (is<SPClipPath>(object)) strokes = false;
        if (auto layer = cast<SPGroup>(object); layer && layer->isLayer() && layer->label() && is_cut_name(layer->label())) return;
        if (is<SPUse>(object) || (!is<SPGroup>(object) && cutting_ink(object))) return;

        if (auto item = cast<SPItem>(object); item && (is<SPText>(item) || is<SPFlowtext>(item))) {
            // display:none suppresses text layout entirely, including on
            // a detached clone. An empty layout here is not a failure.
            if (item->style && item->style->display.computed == SP_CSS_DISPLAY_NONE) return;
            // Text is converted as a whole; preserve it if a span carries a cutting ink.
            if (has_cutting_ink(item)) return;
            if (text || (strokes && has_stroked_child(item))) {
                auto doc = object->document;
                auto const id = std::string(item->getId() ? item->getId() : "(unnamed)");
                if (export_test_failure("outline", object_id)) throw std::runtime_error("injected outline conversion failure");
                te_update_layout_now_recursive(item);
                // A wholly hidden story has no outlines to emit. Its source
                // is still valid, just as it is for live PDF text.
                if (auto const *layout = te_get_layout(item); layout && !layout->spans().empty()) {
                    bool hidden = false;
                    auto const contributes = [&](auto const &span) {
                        auto src = dynamic_cast<Text::Layout::InputStreamTextSource const *>(
                            layout->input_stream()[span.in_input_stream_item]);
                        if (!src) return false;
                        if (Text::span_outlines(*src)) return true;
                        hidden = true;
                        return false;
                    };
                    if (!std::ranges::any_of(layout->spans(), contributes) && hidden) return;
                    if (missing_outline_glyph(item, *layout)) {
                        report.add(id, _("Some characters have no matching glyph and may be missing or replaced in the "
                                         "outlined text. Choose a font that contains them."),
                                   Severity::Warning, true);
                    }
                    if (can_paint_outline(item)) {
                        if (!Text::simple_span_opacity(*layout)) check_text_opacity(*layout, id, report);
                        if (Text::has_curved_text_path(*item)) {
                            check_path_decoration_gaps(*layout, id, report);
                            for (unsigned i = 0; i < layout->spans().size(); ++i) {
                                if (!Text::missing_path_decoration(*layout, i)) continue;
                                report_missing_path_decoration(id, report);
                                break;
                            }
                        }
                    }
                }
                // Glyph paths keep the flags of each run. Painting paths
                // separately can change the result where stroked runs overlap.
                bool const stroked = has_stroked_child(item);
                auto check = [&](auto &self, SPObject const *node) -> void {
                    if (auto str = cast<SPString>(node)) {
                        auto flags = Ink::PaintResolver::overprint(*node->parent);
                        auto label = id + " “" + str->string.raw() + "”";
                        if (!flags.unknown.empty()) {
                            report.add(label, _("Invalid overprint flags or mode. Overprint was left off in the PDF."), Severity::Warning);
                        } else if ((flags.fill || flags.stroke) && stroked) {
                            report.add(label, strokes
                                ? _("Outlining strokes changes the paint operations. Overprint was left off the affected outlines in the PDF.")
                                : _("Text was outlined. Check overprint where strokes and letters overlap."), Severity::Warning);
                        }
                    }
                    for (auto const &child : node->children) self(self, &child);
                };
                check(check, item);
                std::vector<SPItem *> selected;
                std::vector<XML::Node *> converted;
                sp_item_list_to_curves({item}, selected, converted);
                if (converted.empty()) {
                    report.error(id, _("Could not convert text to outlines."));
                    return;
                }
                for (auto repr : converted) {
                    if (strokes) outline(doc->getObjectByRepr(repr), false, true, report);
                }
            }
            return;
        }
        if (is<SPGroup>(object) || !is<SPItem>(object)) {
            for (auto child : object->childList(false)) outline(child, text, strokes, report);
        } else if (strokes && has_stroke(object)) {
            auto item = cast<SPItem>(object);
            auto const id = std::string(item->getId() ? item->getId() : "(unnamed)");
            if (export_test_failure("outline", object_id)) throw std::runtime_error("injected outline conversion failure");
            note_outline_overprint(item, report);
            if (!item_to_paths(item)) report.error(id, _("Could not convert stroke to outlines."));
        }
    } catch (std::exception const &e) { report.error(object_id, std::string(_("Outline conversion failed: ")) + e.what()); }
    catch (...) { report.error(object_id, _("Outline conversion failed: unknown exception.")); }
}

} // namespace

void outline_for_export(SPDocument *document, bool text, bool strokes, ExportReport *report)
{
    if (!text && !strokes) return;
    ExportReport local;
    auto &findings = report ? *report : local;
    auto prefs = Preferences::get();
    char const *scale_stroke = "/options/transform/stroke";
    bool const was_set = prefs->hasPref(scale_stroke);
    bool const previous = prefs->getBool(scale_stroke, true);
    auto restore = scope_exit([&] {
        if (was_set) prefs->setBool(scale_stroke, previous);
        else prefs->remove(scale_stroke);
    });
    // Stroke to Path enables stroke scaling while replacing transformed objects.
    prefs->setBool(scale_stroke, true);
    document->ensureUpToDate();
    // Detach clones before changing their sources, including clones on cutting layers.
    unlink_clones(document->getRoot(), findings);
    document->ensureUpToDate();
    outline(document->getRoot(), text, strokes, findings);
    document->ensureUpToDate();
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

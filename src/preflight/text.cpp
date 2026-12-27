// SPDX-License-Identifier: GPL-2.0-or-later
#include "preflight/text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>
#include <2geom/affine.h>
#include <2geom/bezier-curve.h>
#include <2geom/svg-path-parser.h>
#include <glibmm/ustring.h>

#include "extension/internal/ai/ai-native-fonts.h"
#include "extension/internal/ai/ai-native-import.h"
#include "libnrtype/Layout-TNG.h"
#include "libnrtype/font-factory.h"
#include "libnrtype/font-instance.h"
#include "libnrtype/text-paint.h"
#include "object/sp-defs.h"
#include "object/sp-item.h"
#include "object/sp-string.h"
#include "object/sp-text.h"
#include "object/sp-textpath.h"
#include "style.h"
#include "text-editing.h"
#include "text-overset.h"
#include "xml/node.h"

namespace Inkscape::Preflight {
namespace {

using Text::Layout;
namespace AI = Extension::Internal::AiNative;

void add(std::vector<TextIssue> &issues, TextIssue issue)
{
    if (std::ranges::find(issues, issue) == issues.end()) issues.push_back(issue);
}

// A collapsed frame can have a large bounding box along a diagonal.
bool spans_plane(Geom::Path const &path)
{
    auto const start = path.initialPoint();
    Geom::Point axis(0, 0);
    for (auto const &curve : path) {
        auto const *bezier = dynamic_cast<Geom::BezierCurve const *>(&curve);
        if (!bezier) return !curve.isDegenerate(); // SVG arc
        for (unsigned i = 1; i < bezier->size(); ++i) {
            auto const offset = bezier->controlPoint(i) - start;
            if (axis == Geom::Point(0, 0)) axis = offset;
            else if (Geom::cross(axis, offset) != 0) return true;
        }
    }
    return false;
}

// Bound parsing per source and reject partial parses quietly. Inspection
// needs only the local extent. Navigation measures the transformed outline.
Geom::OptRect frame_bounds(char const *path, Geom::Affine const *to_desktop = nullptr)
{
    if (!path || std::string_view(path).size() > 1024 * 1024) return {};
    try {
        auto outline = Geom::parse_svg_path(path);
        auto const box = outline.boundsFast();
        if (!box || !std::isfinite(box->width()) || !std::isfinite(box->height()) ||
            box->width() <= 0 || box->height() <= 0) return {};
        if (!to_desktop) return box;
        if (std::none_of(outline.begin(), outline.end(), spans_plane)) return {};
        outline *= *to_desktop;
        auto const target = outline.boundsExact();
        // Match SPDesktop::zoom_selection's minimum extent.
        if (!target || !std::isfinite(target->width()) || !std::isfinite(target->height()) ||
            !target->midpoint().isFinite() || target->minExtent() < 0.1) return {};
        return target;
    } catch (Geom::SVGPathParseError const &) {
        return {};
    } catch (Geom::Exception const &) {
        return {};
    }
}

// The native importer records the original PostScript name on the text
// or a span. A different family declared lower down ends that substitution.
char const *stand_in(SPObject const *carrier, SPItem const &text)
{
    for (auto o = carrier; o; o = o->parent) {
        auto repr = o->getRepr();
        if (repr && repr->attribute(AI::FONT_MISSING_ATTRIBUTE)) {
            return AI::stands_in(repr) ? repr->attribute(AI::FONT_MISSING_ATTRIBUTE) : nullptr;
        }
        if (o == &text || (o->style && o->style->font_family.set && !o->style->font_family.inherit)) break;
    }
    return nullptr;
}

bool matches_family(std::string_view list, std::string const &actual)
{
    static constexpr std::array generic = {"serif", "sans", "sans-serif", "monospace", "cursive", "fantasy",
                                           "system-ui", "ui-serif", "ui-sans-serif", "ui-monospace",
                                           "ui-rounded", "emoji", "math", "fangsong"};
    auto rendered = Glib::ustring(actual).casefold();
    while (!list.empty()) {
        auto comma = list.find(',');
        auto name = list.substr(0, comma);
        auto start = name.find_first_not_of(" \t'\"");
        if (start != name.npos) {
            name = name.substr(start, name.find_last_not_of(" \t'\"") + 1 - start);
            auto folded = Glib::ustring(std::string(name)).casefold();
            if (folded == rendered || std::ranges::find(generic, folded.raw()) != generic.end()) return true;
        }
        if (comma == list.npos) break;
        list.remove_prefix(comma + 1);
    }
    return false;
}

void inspect_font(TextRun &run, Layout::Span const &span, SPItem const &text)
{
    if (span.font && span.font->get_font()) {
        // Describe the actual Pango font. The cached request can still
        // bear the name of a family the renderer had to replace.
        auto desc = pango_font_describe(span.font->get_font());
        if (auto family = sp_font_description_get_family(desc)) run.actual_family = family;
        pango_font_description_free(desc);
    }
    if (run.actual_family.empty()) add(run.issues, TextIssue::LayoutUnavailable);
    if (auto original = stand_in(run.carrier, text)) {
        run.requested_family = original;
        add(run.issues, TextIssue::MissingFont);
    } else if (auto family = run.style->font_family.value(); family && *family) {
        run.requested_family = family;
        // An unmatched rendered span alone can simply be Unicode fallback.
        if (!run.actual_family.empty() && !matches_family(run.requested_family, run.actual_family)) {
            add(run.issues, TextIssue::FontSubstituted);
        }
    }
}

// Singular values of the em map. Taking the smaller one from the
// determinant avoids subtracting nearly equal lengths for thin letters.
std::optional<EmRange> extent(Geom::Affine const &m, double scale)
{
    for (int i = 0; i < 6; ++i) {
        if (!std::isfinite(m[i])) return {};
    }
    auto const high = (std::hypot(m[0] + m[3], m[1] - m[2]) +
                       std::hypot(m[0] - m[3], m[1] + m[2])) * .5;
    if (!(high > 0 && std::isfinite(high))) return {};
    auto const bc = m[1] * m[2];
    auto const det = std::fma(m[0], m[3], -bc) - std::fma(m[1], m[2], -bc);
    auto const small = std::abs(det) / high * scale;
    auto const large = high * scale;
    if (!(small > 0 && std::isfinite(small) && std::isfinite(large))) return {};
    return EmRange{std::min(small, large), large};
}

} // namespace

Geom::OptRect retained_frame_bounds(SPItem const &item)
{
    auto const *text = cast<SPText>(&item);
    if (!text || text->cloned || !text->document || !text->getRepr() || !text->style || text->isHidden() ||
        text->has_shape_inside() || text->has_inline_size() || SP_IS_TEXT_TEXTPATH(text)) return {};
    for (auto parent = text->parent; parent; parent = parent->parent) {
        if (parent->cloned || is<SPDefs>(parent)) return {};
    }
    auto const matrix = text->i2dt_affine();
    if (!extent(matrix, 1.)) return {};
    return frame_bounds(text->getAttribute(AI::TEXT_FRAME_ATTRIBUTE), &matrix);
}

TextInspection inspect_text(SPItem const &text, Geom::Affine const &local_to_document_px, double output_scale,
                            TextFrameCache *frames)
{
    TextInspection result;
    // The live layout never sees an imported frame's hidden suffix. As in
    // the native reader, paragraph returns alone don't count as overset.
    auto const *frame = text.getAttribute(AI::TEXT_FRAME_ATTRIBUTE);
    auto const *suffix = text.getAttribute(AI::TEXT_OVERFLOW_ATTRIBUTE);
    if (frame || suffix) {
        auto const issue = [&]() -> std::optional<TextIssue> {
            if (frames) {
                if (auto const found = frames->find(&text); found != frames->end()) return found->second;
            }
            bool const hidden = Text::has_retained_text(suffix);
            std::optional<TextIssue> value;
            if (frame ? !frame_bounds(frame) : hidden) value = TextIssue::LayoutUnavailable;
            else if (hidden) value = TextIssue::Overset;
            if (frames) frames->emplace(&text, value);
            return value;
        }();
        if (issue) add(result.issues, *issue);
    }
    auto const layout = te_get_layout(&text);
    if (!layout) {
        add(result.issues, TextIssue::LayoutUnavailable);
        return result;
    }
    if (layout->inputTruncated()) add(result.issues, TextIssue::Overset);
    if (!layout->outputExists()) {
        if (layout->inputExists()) add(result.issues, TextIssue::LayoutUnavailable);
        return result;
    }
    auto const scale = output_scale * (72. / 96.);
    auto const valid = extent(local_to_document_px, scale).has_value();
    if (!valid) add(result.issues, TextIssue::InvalidPlacement);

    auto const &spans = layout->spans();
    auto const &input = layout->input_stream();
    auto source_of = [&](Layout::Span const &span) {
        return span.in_input_stream_item < input.size()
             ? dynamic_cast<Layout::InputStreamTextSource const *>(input[span.in_input_stream_item])
             : nullptr;
    };
    bool const grouped_opacity = Text::simple_span_opacity(*layout);
    bool const curved = Text::has_curved_text_path(text);
    auto check_lines = [&](TextRun &run, Text::SpanPaint paint) {
        if (paint == Text::SpanPaint::PartialOpacity && !grouped_opacity && Text::span_has_ink(*layout, run.span_index)) {
            add(run.issues, TextIssue::SpanOpacity);
        }
        if (curved && Text::missing_path_decoration(*layout, run.span_index)) {
            add(run.issues, TextIssue::PathDecoration);
        }
        if (curved && Text::path_decoration_gap(*layout, run.span_index)) {
            add(run.issues, TextIssue::PathDecorationGap);
        }
    };
    std::vector<std::optional<std::size_t>> index(spans.size());
    // One input can be split into many spans by positioning or font fallback.
    std::vector<std::optional<Text::SpanPaint>> paints(input.size());
    for (auto const &glyph : layout->glyphs()) {
        if (glyph.hidden || glyph.line(layout).hidden || glyph.glyph == PANGO_GLYPH_EMPTY) continue;
        auto const &span = glyph.span(layout);
        auto const chars = glyph.characters(layout);
        if (std::ranges::all_of(chars, [](gunichar c) { return g_unichar_isspace(c) || g_unichar_iscntrl(c); })) continue;
        auto const i = static_cast<unsigned>(&span - spans.data());
        if (!index[i]) {
            auto const source = source_of(span);
            if (!source || !source->style || !source->source) {
                add(result.issues, TextIssue::LayoutUnavailable);
                continue;
            }
            auto &paint = paints[span.in_input_stream_item];
            if (!paint) paint = Text::span_paint(*source);
            if (*paint == Text::SpanPaint::Hidden) {
                result.hidden_runs = true;
                continue;
            }
            auto carrier = is<SPString>(source->source) ? source->source->parent : source->source;
            if (!carrier) {
                add(result.issues, TextIssue::LayoutUnavailable);
                continue;
            }
            index[i] = result.runs.size();
            auto &run = result.runs.emplace_back(
                TextRun{carrier, source->style, i, span.in_input_stream_item, {}, {}, {}, {}});
            check_lines(run, *paint);
            inspect_font(run, span, text);
        }
        auto &run = result.runs[*index[i]];
        if (!glyph.glyph || (glyph.glyph & PANGO_GLYPH_UNKNOWN_FLAG)) add(run.issues, TextIssue::MissingGlyph);
        if (!valid || std::ranges::find(run.issues, TextIssue::InvalidPlacement) != run.issues.end()) continue;

        // The writer uses this matrix for each glyph. It already includes
        // the laid-out size, rotation and lengthAdjust corrections.
        auto const size = extent(glyph.transform(*layout) * local_to_document_px, scale);
        if (!size) {
            add(run.issues, TextIssue::InvalidPlacement);
            run.em.reset();
        } else if (!run.em) {
            run.em = size;
        } else {
            run.em->min_pt = std::min(run.em->min_pt, size->min_pt);
            run.em->max_pt = std::max(run.em->max_pt, size->max_pt);
        }
    }
    // The glyph pass skips spaces, but a blank field can print a line
    // across them. Check each skipped span once, never a leading space
    // in a span already covered by a real letter.
    if (!grouped_opacity || curved) {
        for (unsigned i = 0; i < spans.size(); ++i) {
            auto const &span = spans[i];
            if (index[i] || !span.font || span.line(layout).hidden) continue;
            auto const source = source_of(span);
            if (!source || !source->style || !source->source) continue;
            auto const &lines = source->style->text_decoration_line;
            if (!(lines.underline || lines.overline || lines.line_through || lines.blink)) continue;
            auto &paint = paints[span.in_input_stream_item];
            if (!paint) paint = Text::span_paint(*source);
            if (*paint == Text::SpanPaint::Hidden) continue;
            auto carrier = is<SPString>(source->source) ? source->source->parent : source->source;
            if (carrier) {
                TextRun run{carrier, source->style, i, span.in_input_stream_item, {}, {}, {}, {}, true};
                check_lines(run, *paint);
                if (!run.issues.empty()) result.runs.push_back(std::move(run));
            }
        }
    }
    return result;
}

} // namespace Inkscape::Preflight

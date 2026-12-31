// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Type as Illustrator's text documents. See ai-native-writer-text.h.
 *
 * The numbered keys are the ones PROOF's reader reads (ai-native-text.cpp; the key meanings in
 * doc/PROOF-ai-native-records.md). The two normal styles and the document's defaults are
 * Illustrator 30.6's own, as it saved them in a document of the owner's (2026-10-22).
 */
#include "ai-native-writer-text.h"
#include "ai-native-fonts.h"
#include "ai-native-import.h"
#include "ai-native-justification.h"
#include "ai-native-lexer.h"
#include "ai-native-text.h"
#include "ai-native-writer-ink.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string_view>

#include <glib.h>
#include <2geom/bezier-curve.h>
#include <2geom/pathvector.h>
#include <2geom/transforms.h>

#include "colors/color.h"
#include "colors/spaces/base.h"
#include "document.h"
#include "helper/geom.h"
#include "libnrtype/Layout-TNG.h"
#include "object/even-stroke.h"
#include "object/sp-gradient.h"
#include "object/sp-pattern.h"
#include "object/sp-shape.h"
#include "object/sp-shape-reference.h"
#include "object/sp-string.h"
#include "colors/ink/paint-resolver.h"
#include "object/sp-text.h"
#include "object/sp-textpath.h"
#include "object/sp-tspan.h"
#include "spot-ink.h"
#include "style.h"
#include "svg/svg-length.h"
#include "svg/svg.h"
#include "type-settings.h"
#include "xml/node.h"
#include "xml/repr.h"

namespace Inkscape::Extension::Internal::AiNative {
namespace {

using Type = Colors::Space::Type;
using Features = std::map<int, std::string>;

/// Illustrator 30.6's [Normal Character Style]: every character feature, in the font of index 0.
constexpr std::string_view NORMAL_CHARACTER =
    "/0 0 /1 12.0 /2 false /3 false /4 true /5 27.0 /6 1.0 /7 1.0 /8 0 /9 0.0 /10 0.0 /11 1 /12 0 /13 0 /14 0 "
    "/15 0 /16 0 /17 0.0 /18 true /19 false /20 true /21 false /22 false /23 false /24 false /25 false /26 false "
    "/27 true /28 false /29 false /30 0 /31 false /32 false /33 false /34 false /35 1 /36 0.0 /37 2 /38 0 /39 0 "
    "/40 false /41 2 /42 0 /43 << /0 0.5 >> /44 2 /45 2 /46 7 /47 0 /48 0 /49 -1.0 /50 -1.0 /51 0 /52 false "
    "/53 << /99 /SimplePaint /0 << /0 2 /1 [ 1.0 0.0 0.0 0.0 1.0 ] >> >> "
    "/54 << /99 /SimplePaint /0 << /0 2 /1 [ 1.0 0.0 0.0 0.0 1.0 ] >> >> /55 << /99 /CAITextBlender >> "
    "/56 true /57 false /58 true /59 false /60 false /61 0 /62 0 /63 1.0 /64 4.0 /65 0.0 /66 [ ] /67 [ ] /68 0 "
    "/69 0 /70 0 /71 4 /72 0.0 /73 0.0 /74 false /75 false /76 false /77 true /78 true "
    "/79 << /99 /SimplePaint /0 << /0 1 /1 [ 1.0 1.0 1.0 0.0 ] >> >> /80 false /81 0 /82 3.0 /83 3.0 /84 false "
    "/85 0 /86 << /99 /SimpleCustomFeature >> /87 100.0 /88 true /89 12.0 /90 0 /91 2 /92 0.0 /93 0.0 /94 0.0 "
    "/95 << /0 0.0 /1 0 >> /96 true";

/// Illustrator 30.6's [Normal Paragraph Style].
constexpr std::string_view NORMAL_PARAGRAPH =
    "/0 0 /1 0.0 /2 0.0 /3 0.0 /4 0.0 /5 0.0 /6 1 /7 1.2 /8 0 /9 false /10 6 /11 2 /12 2 /13 0 /14 36.0 /15 true "
    "/16 0.5 /17 [ 0.8 1.0 1.33 ] /18 [ 0.0 0.0 0.0 ] /19 [ 1.0 1.0 1.0 ] /20 6 /21 false /22 0 /23 false /24 0 "
    "/25 0 /27 /nil /26 false /28 /nil /29 false /30 << >> /31 36.0 /32 << >> /33 0 /34 0 /35 0 /36 /nil /37 0 "
    "/38 false /39 0 /40 2 /41 0 /47 false /48 /nil";

/// The share of its size Illustrator sets automatic leading at (the normal paragraph's 7).
constexpr double AUTO_LEADING = 1.2;
/// The sizes Illustrator sets type at, in points.
constexpr double SMALLEST = 0.1, LARGEST = 1296;
/// Also enforced on the actual paragraph features by the native reader.
constexpr double MAX_PARAGRAPH_INDENT = 1e6;

/// A real number as the text documents have one: with a point, to five decimals.
std::string real(double v)
{
    auto s = std::format("{:.5f}", v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.') s += '0';
    return s == "-0.0" ? "0.0" : s;
}

/// A whole number when it is one, else a real: Illustrator keeps tracking whole.
std::string number(double v)
{
    return v == std::round(v) && std::abs(v) < 1e9 ? std::to_string(std::lround(v)) : real(v);
}

/// A string as the text documents have one: UTF-16BE after its mark, its parentheses and
/// backslashes escaped and every other byte as it is, as Illustrator writes them.
std::string utf16(std::string const &utf8)
{
    std::string out = "(\xfe\xff";
    glong count = 0;
    gunichar2 *units = g_utf8_to_utf16(utf8.c_str(), -1, nullptr, &count, nullptr);
    for (glong i = 0; units && i < count; ++i) {
        for (char const c : {char(units[i] >> 8), char(units[i] & 0xff)}) {
            if (c == '(' || c == ')' || c == '\\') out += '\\';
            out += c;
        }
    }
    g_free(units);
    return out + ")";
}

std::string dict(Features const &entries)
{
    std::string out = "<<";
    for (auto const &[key, value] : entries) out += std::format(" /{} {}", key, value);
    return out + " >>";
}

std::string pair(double x, double y)
{
    return "[ " + real(x) + " " + real(y) + " ]";
}

/// The text documents' encoding: ASCII85 on lines that start with %, ending ~>.
std::string ascii85(std::string const &data)
{
    std::string out = "%";
    std::size_t column = 0;
    auto put = [&](char c) {
        if (column == 100) {
            out += "\n%";
            column = 0;
        }
        out += c;
        ++column;
    };
    for (std::size_t i = 0; i < data.size(); i += 4) {
        auto const n = std::min<std::size_t>(4, data.size() - i);
        std::uint32_t v = 0;
        for (std::size_t j = 0; j < 4; ++j) v = v << 8 | (j < n ? std::uint8_t(data[i + j]) : 0u);
        if (n == 4 && v == 0) {
            put('z');
            continue;
        }
        char digits[5];
        for (int j = 4; j >= 0; --j) {
            digits[j] = char('!' + v % 85);
            v /= 85;
        }
        for (std::size_t j = 0; j <= n; ++j) put(digits[j]);
    }
    return out + "~>";
}

/// Whether the character is of a script read from right to left (as ai-native-text.cpp).
bool reads_from_the_right(gunichar c)
{
    return (c >= 0x590 && c <= 0x8ff) || (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfeff) ||
           (c >= 0x10800 && c <= 0x10fff) || (c >= 0x1e800 && c <= 0x1efff);
}

/// Whether a list of numbers (dx, dy, rotate) moves or turns anything.
bool moves(char const *list)
{
    if (!list) return false;
    for (char const *at = list; *at;) {
        char *end = nullptr;
        double const v = g_ascii_strtod(at, &end);
        if (end == at) {
            ++at;
            continue;
        }
        if (v != 0) return true;
        at = end;
    }
    return false;
}

/// Whether an element names a font of its own.
bool declares_font(XML::Node const *repr)
{
    if (repr->attribute("font-family")) return true;
    auto *css = sp_repr_css_attr(repr, "style");
    bool const has = sp_repr_css_property(css, "font-family", nullptr) != nullptr;
    sp_repr_css_attr_unref(css);
    return has;
}

/// A colour as a paint's colour dictionary: CMYK, else RGB.
std::optional<std::string> colour_values(Colors::Color const &c)
{
    auto channel = [](double v) { return real(std::clamp(v, 0.0, 1.0)); };
    if (c.getSpace() && c.getSpace()->getComponentType() == Type::CMYK) {
        return std::format("<< /0 2 /1 [ 1.0 {} {} {} {} ] >>", channel(c[0]), channel(c[1]), channel(c[2]), channel(c[3]));
    }
    if (auto rgb = c.converted(Type::RGB)) {
        return std::format("<< /0 1 /1 [ 1.0 {} {} {} ] >>", channel((*rgb)[0]), channel((*rgb)[1]), channel((*rgb)[2]));
    }
    return {};
}

/// A paint on type, as its dictionary; nothing for none, and for what is refused. `by_ink`
/// names the art style of an ink's swatch (TextStories::ink_operator), or refuses it.
std::optional<std::string> type_paint(SPIPaint const &p, SPStyle const *style, double opacity, std::set<std::string> &why,
                                      std::function<std::optional<std::string>(SPIPaint const &)> const &by_ink,
                                      bool &lab_to_rgb)
{
    if (p.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_FILL || p.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE) {
        why.insert("context paint on type");
        return {};
    }
    std::optional<Colors::Color> c;
    if (p.paintOrigin == SP_CSS_PAINT_ORIGIN_CURRENT_COLOR) {
        c = style->color.getColor();
    } else if (p.isNone()) {
        return {};
    } else if (p.isColor()) {
        c = p.getColor();
    } else {
        auto *server = p.isPaintserver() && p.href ? p.href->getObject() : nullptr;
        auto *swatch = cast<SPGradient>(server);
        if (swatch && swatch->isSolid()) {
            // Illustrator's type takes an ink by an art style that paints with it, and keeps
            // what it looks like beside the style's name (Illustrator 29.2.1, 2026-10-24).
            if (SpotInk::read(swatch->getRepr()) || (swatch->getVector() && SpotInk::read(swatch->getVector()->getRepr()))) {
                c = swatch->getPreviewAverageColor();
                if (c->getOpacity() * opacity < 1.0 - 1e-6) {
                    why.insert("translucent fills or strokes on type");
                    return {};
                }
                auto const shown = colour_values(*c);
                if (!shown) {
                    why.insert("colours on type that are neither CMYK nor RGB");
                    return {};
                }
                auto const name = by_ink(p);
                if (!name) return {};
                return "<< /99 /CAITextPaint /5 " + utf16(*name) + " /0 " + *shown + " >>";
            }
            c = process_swatch_colour(*swatch, lab_to_rgb);
        } else if (is<SPPattern>(server)) {
            why.insert("patterns on type");
            return {};
        } else {
            why.insert("gradients on type");
            return {};
        }
    }
    // A character has no opacity of its own in Illustrator.
    if (c->getOpacity() * opacity < 1.0 - 1e-6) {
        why.insert("translucent fills or strokes on type");
        return {};
    }
    if (auto const values = colour_values(*c)) {
        // A named ink keeps its definition in the art style above. Only a
        // simple paint loses its Lab channels in the character features.
        if (c->getSpace()->getComponentType() == Type::LAB) lab_to_rgb = true;
        return "<< /99 /SimplePaint /0 " + *values + " >>";
    }
    why.insert("colours on type that are neither CMYK nor RGB");
    return {};
}

/// Whether `owner`, or the nearest element above it up to the text that has `name`, says `value`.
bool says(SPObject const *owner, SPText const *text, char const *name, std::string_view value)
{
    for (auto const *o = owner; o; o = o == text ? nullptr : o->parent) {
        if (auto const *v = o->getAttribute(name)) return value == v;
    }
    return false;
}

/// An import's paragraph margins are metadata: explicit SVG lines already include them.
std::array<double, 3> paragraph_indents(SPObject const *owner, SPText const *text, std::set<std::string> &why)
{
    std::array<double, 3> result{};
    for (auto const *o = owner; o; o = o == text ? nullptr : o->parent) {
        auto const *value = o->getAttribute(PARAGRAPH_INDENTS_ATTRIBUTE);
        if (!value) continue;
        auto const *at = value;
        for (auto &v : result) {
            while (g_ascii_isspace(*at)) ++at;
            char *end = nullptr;
            v = g_ascii_strtod(at, &end);
            if (end == at || !std::isfinite(v) || std::abs(v) > MAX_PARAGRAPH_INDENT) {
                why.insert("invalid paragraph indents on type");
                return {};
            }
            at = end;
            if (*at && !g_ascii_isspace(*at)) break;
        }
        while (g_ascii_isspace(*at)) ++at;
        if (*at) why.insert("invalid paragraph indents on type");
        break;
    }
    return result;
}

/// How an import's area type aligns a paragraph: it keeps that in text-align, which Inkscape
/// follows only for lines it lays out in a frame, and places the lines by their anchors.
/// Without one, text-anchor says. A justified paragraph gives how its last line is aligned
/// (TEXT_ALIGN_LAST_ATTRIBUTE beside its text-align, start when that doesn't say), and puts
/// Illustrator's alignment for it, 3 to 6, in `justification`; nothing without that.
std::optional<unsigned> frame_alignment(SPObject const *owner, SPText const *text, unsigned *justification = nullptr)
{
    SPObject const *aligner = nullptr;
    for (auto const *o = owner; o && !aligner; o = o == text ? nullptr : o->parent) {
        if (o->style->text_align.set) aligner = o;
    }
    auto const *st = owner->style;
    bool const rtl = st->direction.computed == SP_CSS_DIRECTION_RTL;
    if (justification) *justification = 0;
    if (aligner) {
        switch (st->text_align.computed) {
            case SP_CSS_TEXT_ALIGN_JUSTIFY: {
                auto const *said = aligner->getAttribute(TEXT_ALIGN_LAST_ATTRIBUTE);
                std::string_view const last = said ? said : "start";
                unsigned const j = last == "start" ? 3 : last == "end" ? 4 : last == "center" ? 5 : last == "justify" ? 6 : 0;
                if (!justification || !j) return {};
                *justification = j;
                return j == 5 ? 2u : (j == 4) != rtl ? 1u : 0u;
            }
            case SP_CSS_TEXT_ALIGN_RIGHT: return 1;
            case SP_CSS_TEXT_ALIGN_LEFT: return 0;
            case SP_CSS_TEXT_ALIGN_END: return rtl ? 0 : 1;
            case SP_CSS_TEXT_ALIGN_CENTER: return 2;
            default: return rtl ? 1 : 0;
        }
    }
    return st->text_anchor.computed == SP_CSS_TEXT_ANCHOR_MIDDLE ? 2 :
           (st->text_anchor.computed == SP_CSS_TEXT_ANCHOR_END) != rtl ? 1 : 0;
}

/// Whether a frame is one rectangle with its sides along the axes, each point a corner: PROOF's
/// reader then finds a justified line's measure from the frame's right side.
bool axis_rectangle(Geom::Path const &outline)
{
    auto const box = outline.boundsExact();
    if (!box || box->width() <= 0 || box->height() <= 0) return false;
    for (auto const &c : outline) {
        auto const *bezier = dynamic_cast<Geom::BezierCurve const *>(&c);
        if (!bezier) return false;
        for (unsigned i = 0; i < bezier->size(); ++i) {
            auto const p = bezier->controlPoint(i);
            bool const across = std::abs(p.x() - box->left()) < 1e-6 || std::abs(p.x() - box->right()) < 1e-6;
            bool const down = std::abs(p.y() - box->top()) < 1e-6 || std::abs(p.y() - box->bottom()) < 1e-6;
            if (!across || !down) return false;
        }
    }
    return true;
}

/// The tab stops a character's tabs step to: the nearest element up to the text that has PROOF's
/// (tab-stops.h), as the layout finds them. Nothing when none has, or they can't be read.
std::optional<Text::LeftTabStops> tab_stops(SPObject const *owner, SPText const *text)
{
    for (auto const *o = owner; o; o = o == text ? nullptr : o->parent) {
        if (auto const *repr = o->getRepr(); repr && repr->attribute("proof:tab-interval")) return Text::LeftTabStops::read(repr);
    }
    return {};
}

/// A paragraph's tab ruler as its features have one (31 the default interval, 30 the stops:
/// each its position, left-aligned), in points; nothing for Illustrator's own defaults.
std::optional<std::string> ruler(Text::LeftTabStops const &tabs, double scale,
                                 std::string_view anchor, std::string_view character_scale)
{
    // The reader undoes the written character scale before checking the ruler.
    auto const origin = parse_number(anchor);
    auto const hscale = parse_number(character_scale);
    if (!origin || !hscale || *hscale <= 0) return {};
    Text::LeftTabStops reopened;
    reopened.origin = *origin / *hscale;
    std::string out;
    auto write = [&](double value, double &local) {
        // Five decimal places can merge adjacent stops or zero a small interval.
        char buffer[350]; // A fixed decimal even for a subnormal double.
        auto const [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed);
        if (error != std::errc{}) return false;
        std::string_view const token(buffer, end - buffer);
        auto const written = parse_number(token);
        if (!written) return false;
        local = *written / *hscale;
        out += token;
        if (token.find('.') == token.npos) out += ".0";
        return true;
    };
    if (!tabs.positions.empty()) {
        out += " /30 << /0 [";
        for (auto const p : tabs.positions) {
            out += " << /0 ";
            if (!write(p * scale, reopened.positions.emplace_back())) return {};
            out += " /1 0 >>";
        }
        out += " ] >>";
    }
    if (tabs.interval * scale == 36) {
        reopened.interval = 36 / *hscale;
    } else {
        out += " /31 ";
        if (!write(tabs.interval * scale, reopened.interval)) return {};
    }
    if (!reopened.valid()) return {};
    return out;
}

/// SVG can also supply a straight quadratic. Its one handle must lie on the
/// segment itself, or the curve turns back before reaching an endpoint.
bool horizontal_svg_baseline(Geom::Path const &path)
{
    if (path.closed() || path.size() != 1) return false;
    if (auto const *q = dynamic_cast<Geom::QuadraticBezier const *>(&path[0])) {
        auto const a = path.initialPoint(), b = path.finalPoint();
        return a.y() == b.y() && Geom::Rect(a, b).contains((*q)[1]);
    }
    return horizontal_baseline(path);
}

/// A path as Illustrator's frames have one: each segment a cubic, a line's handles at its ends.
/// Path type's brackets are places on these by each segment's own time, which for such a line
/// isn't its share of the length.
std::vector<Geom::CubicBezier> frame_segments(Geom::Path const &path)
{
    std::vector<Geom::CubicBezier> out;
    for (auto const &c : path) {
        auto const *cubic = dynamic_cast<Geom::CubicBezier const *>(&c);
        out.emplace_back(c.initialPoint(), cubic ? (*cubic)[1] : c.initialPoint(), cubic ? (*cubic)[2] : c.finalPoint(),
                         c.finalPoint());
    }
    return out;
}

/// The bracket `d` along `segments` is at: the segment's index and the time in it.
double bracket(std::vector<Geom::CubicBezier> const &segments, double d)
{
    for (std::size_t i = 0; i < segments.size(); ++i) {
        double const length = segments[i].length(1e-6);
        if (d > length && i + 1 < segments.size()) {
            d -= length;
            continue;
        }
        double low = 0, high = 1;
        for (int k = 0; k < 50 && d < length; ++k) {
            double const t = (low + high) / 2;
            (std::unique_ptr<Geom::Curve>(segments[i].portion(0, t))->length(1e-6) < d ? low : high) = t;
        }
        return i + (d < length ? (low + high) / 2 : 1.0);
    }
    return 0;
}

} // namespace

TextStories::TextStories(SPDocument const *document)
    : _document(document)
{
    // The normal style's font, and the one Illustrator draws what doesn't show in.
    font("MyriadPro-Regular", false, {});
    font("AdobeInvisFont", false, {});
}

std::size_t TextStories::font(std::string const &name, bool truetype, std::vector<double> const &design)
{
    auto key = name;
    for (auto const v : design) key += " " + real(v);
    if (auto const it = _font_at.find(key); it != _font_at.end()) return it->second;
    auto entry = "<< /0 << /99 /CoolTypeFont /0 << /0 " + utf16(name) + " /2 " + (truetype ? "1" : "0");
    if (!design.empty()) {
        // An instance of a variable font: its value on each axis, in 16.16 fixed point.
        entry += " /4 [";
        for (auto const v : design) entry += " " + std::to_string(std::llround(v * 65536));
        entry += " ]";
    }
    entry += " >> >> >>";
    _fonts.push_back(std::move(entry));
    return _font_at[key] = _fonts.size() - 1;
}

bool skewed_text_frame(Geom::Affine const &m)
{
    return std::abs(m[0] * m[2] + m[1] * m[3]) > 1e-6 * m.expansionX() * m.expansionY();
}

WrittenStory TextStories::add(SPText const *text, Geom::Affine const &to_canvas)
{
    WrittenStory out;
    std::set<std::string> why;
    auto finish = [&] {
        out.refused.assign(why.begin(), why.end());
        out.frame.reset();
        return out;
    };
    // A hidden text's normal SVG layout has no input. Lay it out on a temporary
    // document; the scene writer still takes visibility from the original item.
    // Per-span hiding has no supported character-level Illustrator equivalent.
    std::function<bool(SPObject const *)> has_text = [&](SPObject const *o) {
        bool typed = false;
        if (auto const *string = cast<SPString>(o)) typed = !string->string.empty();
        for (auto const &child : o->children) typed = has_text(&child) || typed;
        if (typed && o != text && (is<SPTSpan>(o) || is<SPTextPath>(o)) && o->style &&
            o->style->display.computed == SP_CSS_DISPLAY_NONE) why.insert("hidden spans inside type");
        return typed;
    };
    bool const has_characters = has_text(text);
    if (!why.empty()) return finish();
    if (has_characters && text->style->display.computed == SP_CSS_DISPLAY_NONE) {
        auto copy = _document->copy();
        auto *shown = text->getId() ? cast<SPText>(copy->getObjectById(text->getId())) : nullptr;
        if (!shown) {
            why.insert("hidden type without a stable object identity");
            return finish();
        }
        shown->setHidden(false);
        copy->ensureUpToDate();
        if (shown->isHidden()) {
            why.insert("hidden type whose layout can't be computed");
            return finish();
        }
        return add(shown, to_canvas);
    }
    // Area type: the frame an import kept, or the one shape Inkscape flows the text into, in the
    // text's own coordinates. What an import's frame was too small to show comes after its lines.
    bool const flowed = text->has_shape_inside();
    std::optional<Geom::PathVector> frame;
    std::string overflow;
    if (flowed) {
        auto const &style = *text->style;
        auto const &inside = style.shape_inside.hrefs;
        auto *shape = inside.size() == 1 ? inside[0]->getObject() : nullptr;
        if (inside.size() != 1) {
            why.insert("type flowed into several shapes");
        } else if (!shape) {
            why.insert("type flowed into something that isn't a shape");
        } else {
            if (!shape->curve()) shape->set_shape();
            if (shape->curve()) frame = *shape->curve() * shape->transform;
        }
        if (style.shape_subtract.set && !style.shape_subtract.hrefs.empty()) {
            why.insert("type flowed around other shapes (shape-subtract)");
        }
        if (style.shape_padding.set && std::abs(style.shape_padding.computed) > 1e-9) {
            why.insert("type flowed with padding inside its shape (shape-padding)");
        }
        // The layout leaves out what doesn't fit: there is nothing of it to write.
        if (text->layout.inputTruncated()) why.insert("type that overflows the shape it flows into");
    } else if (text->has_inline_size()) {
        why.insert("auto-wrapped type (inline-size)");
    } else if (auto const *d = text->getAttribute(TEXT_FRAME_ATTRIBUTE)) {
        frame = sp_svg_read_pathv(d);
        if (auto const *more = text->getAttribute(TEXT_OVERFLOW_ATTRIBUTE)) overflow = more;
    }
    bool const area = frame.has_value();
    // Type on a path: one textPath that holds it all, along the path it names as Inkscape lays it
    // out, with the path's own transform and turned round for the other side (side="right").
    SPTextPath const *on_path = nullptr;
    std::optional<Geom::Path> path;
    bool horizontal_source = false;
    for (auto const &child : text->children) {
        auto const *tp = cast<SPTextPath>(&child);
        if (!tp) continue;
        if (on_path) why.insert("type on several paths");
        on_path = tp;
    }
    if (on_path) {
        auto *shape = cast<SPShape>(sp_textpath_get_path_item(on_path));
        if (shape && !shape->curve()) shape->set_shape();
        if (!shape || !shape->curve()) {
            why.insert("type on a path that isn't there");
        } else {
            // Conversion can straighten a shallow bend or discard collinear
            // handles that turn back. Check the original in text layout space.
            auto const source = *shape->curve() * shape->transform;
            horizontal_source = source.size() == 1 && horizontal_svg_baseline(source.front());
            auto pv = pathv_to_linear_and_cubic_beziers(source, QUARTER_ARCS);
            if (on_path->side == SP_TEXT_PATH_SIDE_RIGHT) pv.reverse();
            if (pv.size() != 1 || pv[0].empty() || pv[0].length() < 0.01) {
                why.insert("type on a path of several pieces, or none");
            } else {
                path = pv[0];
            }
        }
        if (area || flowed) why.insert("type on a path in a frame");
    }
    if (!text->is_horizontal()) why.insert("vertical type");
    bool const rtl = text->style->direction.computed == SP_CSS_DIRECTION_RTL;
    auto const bidi = text->style->unicode_bidi.computed;
    bool const unordered = !rtl && bidi == SP_CSS_UNICODE_BIDI_OVERRIDE;
    if (bidi != SP_CSS_UNICODE_BIDI_NORMAL && !unordered) why.insert("type with unsupported reading-order overrides");
    if (on_path && (rtl || unordered)) why.insert("bidirectional type on a path");
    // What the layout doesn't keep of each character: pieces moved, turned or stretched.
    bool size_outside = false;
    std::function<void(SPObject const *)> look = [&](SPObject const *o) {
        if (is<SPString>(o) && o->parent && o->parent->style) {
            double const pt = o->parent->style->font_size.computed * to_canvas.expansionY();
            if (pt < SMALLEST || pt > LARGEST) size_outside = true;
        }
        if (on_path && o != text && o != on_path && (o->getAttribute("x") || o->getAttribute("y"))) {
            why.insert("characters on a path placed by x or y");
        }
        if (moves(o->getAttribute("dx")) || moves(o->getAttribute("dy")) || moves(o->getAttribute("rotate"))) {
            why.insert("characters moved or turned one by one (dx, dy, rotate)");
        }
        if (o->getAttribute("textLength")) why.insert("type stretched to a length (textLength)");
        if (auto const *style = o->style) {
            if ((style->direction.computed == SP_CSS_DIRECTION_RTL) != rtl ||
                (style->unicode_bidi.set && style->unicode_bidi.computed != bidi)) {
                why.insert("type with mixed character directions or reading-order overrides");
            }
        }
        for (auto const &child : o->children) look(&child);
    };
    look(text);
    double const det = to_canvas.det();
    if (!std::isfinite(det) || std::abs(det) < 1e-12) why.insert("type that can't be placed");
    if (!why.empty()) return finish();
    // Illustrator sets the size from the vertical axis and the horizontal
    // scale from the ratio. Only the remaining frame acts on the pen.
    // Keep the old point-type matrix for skewed letters without a stroke.
    double const pen = std::sqrt(std::abs(det));
    bool const skewed = skewed_text_frame(to_canvas);
    bool const stretched = !(Geom::Scale(1 / pen) * to_canvas.withoutTranslation()).preservesAngles(1e-6);
    out.scaled = stretched && !skewed;
    // Preserve the existing matrix route for unpainted pens when the
    // equivalent character settings would exceed Illustrator's limits.
    if (out.scaled && !area && !path && !shows_even_stroke(*text)) {
        auto const scale = to_canvas.expansionX() / to_canvas.expansionY();
        if (size_outside || scale < .01 || scale > 100) out.scaled = false;
    }
    double s = out.scaled ? to_canvas.expansionY() : pen;
    // A turn recorded to five decimals can be a few millionths from 1.
    if (!out.scaled && std::abs(s - 1) < 1e-5) s = 1;
    double const horizontal = out.scaled ? to_canvas.expansionX() : s;
    double const ratio = horizontal / s;
    if (ratio < .01 || ratio > 100) {
        why.insert("horizontal character scale outside 1% to 10000%");
        return finish();
    }
    auto const matrix = Geom::Scale(1 / horizontal, 1 / s) * to_canvas;
    // Reopening a rounded turn must not introduce a new stretch, or
    // move a distant anchor. Keep extra digits on the factored axes.
    auto parameter = [&](double value) {
        return out.scaled ? std::format("{:.9f}", value) : real(value);
    };
    std::optional<Geom::Path> outline;
    if (path && stretched && (skewed || !horizontal_source || !horizontal_baseline(*path))) {
        why.insert("type on a path stretched or skewed (only a straight horizontal baseline can take character scale)");
        return finish();
    }
    if (area) {
        if (skewed) why.insert("area type stretched or skewed");
        auto const pv = pathv_to_linear_and_cubic_beziers(*frame, QUARTER_ARCS);
        auto const bounds = pv.size() == 1 ? pv.boundsExact() : Geom::OptRect();
        if (!bounds || bounds->width() * horizontal < 0.01 || bounds->height() * s < 0.01) {
            why.insert("area type in a frame that isn't one outline");
        } else {
            outline = pv[0];
            outline->close(true);
        }
        if (!why.empty()) return finish();
    }

    // The characters, line by line. A line is the layout's chunk: plain SVG text (an import's)
    // sets each of its lines as a chunk of one layout line, by its own x and y; Inkscape's lines,
    // and those it flows into a shape, are layout lines of a chunk each.
    struct Char
    {
        std::string utf8;
        unsigned units;
        SPObject const *owner;
    };
    struct Line
    {
        Geom::Point anchor;  ///< The x it is aligned to, on its baseline.
        double left = 0;     ///< Where its first character starts.
        unsigned alignment = 0;
        /// An import's justified paragraph: Illustrator's alignment for it, 3 to 6; else 0.
        unsigned justification = 0;
        bool measured = false;
        bool interior_space = false;
        bool unequal = false, unequal_interior = false;
        std::optional<double> space_share;
        std::optional<double> justified_end;
        unsigned layout_line = 0;
        unsigned paragraph = 0; ///< The layout's paragraph.
        /// A line feed or a line separator typed at its end, which Inkscape's layout keeps as a
        /// character of the line inside its paragraph (white-space:pre, as for type in a shape).
        std::optional<bool> typed_break; ///< True for a line separator.
        double right = 0;        ///< Where its last character's advance ends.
        double last_spacing = 0; ///< The tracking after its last character.
        double extent_left = 0, extent_right = 0; ///< Physical advance bounds, including reordered runs.
        bool ordered_rtl = false; ///< Contains script characters resolved by the bidi algorithm.
        std::optional<Text::LeftTabStops> tabs; ///< The stops its tabs step to.
        std::array<double, 3> indents{};
        bool automatic_hyphen = false;
        SPObject const *hyphen_owner = nullptr;
        std::vector<Char> chars;
    };
    std::map<unsigned, Line> lines;
    bool off_path = false;
    auto const &layout = text->layout;
    if (on_path) {
        auto const *spacing = on_path->getAttribute("proof:path-spacing");
        if (spacing && std::strcmp(spacing, "auto") != 0) why.insert("type on a path with unknown curve spacing");
        if (spacing && !layout.automaticPathSpacingSupported()) {
            why.insert("automatic type spacing on a sharp, very tight or collapsed path");
        }
        if (!why.empty()) return finish();
    }
    // begin() starts at glyph zero even when the first character is a
    // paragraph control. Start at the character's actual glyph index.
    for (auto it = layout.charIndexToIterator(0); it != layout.end() && why.empty(); it.nextCharacter()) {
        SPObject *source = nullptr;
        Glib::ustring::iterator at;
        layout.getSourceOfCharacter(it, &source, &at);
        auto const *string = cast<SPString>(source);
        // A break between lines is a character of the line's element, with nothing to draw.
        if (!string && !it.hasGlyph()) continue;
        if (!string || !string->parent) {
            why.insert("type with characters that aren't text");
            break;
        }
        gunichar const c = *at;
        // Breaks are the layout's lines. One typed at the end of a line ends it there.
        if (c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029) {
            if (auto const typed = lines.find(layout.chunkIndex(it)); typed != lines.end()) typed->second.typed_break = c == 0x2028;
            continue;
        }
        // A tab steps to its paragraph's next stop. PROOF's stops (an import's) are Illustrator's,
        // and the layout sets tabs by them only in type that doesn't flow into a shape.
        std::optional<Text::LeftTabStops> stops;
        if (c == '\t') {
            if (on_path) {
                why.insert("tabs on a path");
            } else if (flowed) {
                why.insert("tabs in type flowed into a shape");
            } else if (!(stops = tab_stops(string->parent, text))) {
                why.insert("tabs in type without tab stops");
            }
            if (!why.empty()) break;
        } else if (c < 0x20 || c == 0x7f) {
            why.insert("control characters in type");
            break;
        }
        if ((c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069)) {
            why.insert("explicit directional controls on type");
            break;
        }
        bool const right_script = reads_from_the_right(c);
        if (right_script && on_path) {
            why.insert("bidirectional type on a path");
            break;
        }
        if (right_script && unordered && g_unichar_get_script(c) == G_UNICODE_SCRIPT_ARABIC) {
            why.insert("Arabic shaping in type with its reading order overridden");
            break;
        }
        if (on_path) {
            bool inside = false;
            for (auto const *o = string->parent; o && o != text && !inside; o = o->parent) inside = o == on_path;
            if (!inside) {
                why.insert("type partly on a path");
                break;
            }
            // What runs off the path isn't drawn.
            if (!it.hasGlyph()) off_path = true;
        }
        auto [found, fresh] = lines.try_emplace(layout.chunkIndex(it));
        auto &line = found->second;
        line.ordered_rtl |= right_script && !unordered;
        if (stops) {
            if (line.tabs && *line.tabs != *stops) {
                why.insert("lines of type with two tab rulers");
                break;
            }
            line.tabs = stops;
        }
        if (fresh) {
            line.indents = paragraph_indents(string->parent, text, why);
            if (!area && line.indents != std::array<double, 3>{}) why.insert("indents on point or path type");
            line.anchor = layout.chunkPlacement(it);
            line.left = layout.characterAnchorPoint(it)[Geom::X];
            line.extent_left = layout.characterBoundingBox(it).left();
            line.extent_right = layout.characterBoundingBox(it).right();
            line.layout_line = layout.lineIndex(it);
            line.paragraph = layout.paragraphIndex(it);
            // Inkscape aligns the lines it flows into a shape by their paragraph. An import's area
            // type keeps its paragraphs' alignment in text-align, the lines placed by their anchors.
            // Its lines are where the import stretched them; Illustrator justifies them again.
            std::optional<unsigned> alignment;
            if (area && !flowed) {
                alignment = frame_alignment(string->parent, text, &line.justification);
                // A wrapped row uses the paragraph's original alignment
                // even if its own span's text-align has since changed.
                for (auto o = string->parent; o && o != text; o = o->parent) {
                    if (o->getAttribute(JUSTIFIED_WIDTH_ATTRIBUTE)) line.measured = true;
                }
            } else {
                auto const a = layout.paragraphAlignment(it);
                if (a != Text::Layout::FULL) alignment = a == Text::Layout::RIGHT ? 1 : a == Text::Layout::CENTER ? 2 : 0;
            }
            if (!alignment) {
                // Inkscape justifies what it flows into a shape otherwise than Illustrator: it only
                // widens word spaces, and not a line a break ends.
                why.insert(flowed ? "justified type flowed into a shape" : "justified type");
                break;
            }
            line.alignment = *alignment;
        }
        if (line.indents != paragraph_indents(string->parent, text, why)) why.insert("different paragraph indents within one line");
        gchar bytes[8];
        auto const n = g_unichar_to_utf8(c, bytes);
        if (says(string->parent, text, AUTOMATIC_HYPHEN_ATTRIBUTE, "true")) {
            if (!area || flowed || c != '-' || line.chars.empty() || line.automatic_hyphen || string->string != "-")
                why.insert("an automatic hyphen that isn't a single area line ending");
            line.automatic_hyphen = true;
            line.hyphen_owner = string->parent;
        } else {
            if (line.automatic_hyphen) why.insert("text after an automatic wrap hyphen");
            line.chars.push_back({std::string(bytes, n), c > 0xffff ? 2u : 1u, string->parent});
        }
        line.right = layout.characterBoundingBox(it).right();
        line.extent_left = std::min(line.extent_left, layout.characterBoundingBox(it).left());
        line.extent_right = std::max(line.extent_right, layout.characterBoundingBox(it).right());
        line.last_spacing = string->parent->style->letter_spacing.computed;
        if (line.measured) {
            if (!g_unichar_isspace(c)) {
                line.justified_end = line.right - line.last_spacing;
                line.interior_space = line.space_share.has_value();
                line.unequal_interior = line.unequal;
            } else if (c == ' ') {
                // Equal and opposite changes in two styled gaps can
                // leave the last glyph in place while moving a word.
                auto const &spacing = string->parent->style->word_spacing;
                double const extra = spacing.normal ? 0. : spacing.computed;
                double const natural = layout.characterBoundingBox(it).width() - extra;
                if (!(natural > 0) || !std::isfinite(extra)) {
                    line.unequal = true;
                } else if (!line.space_share) {
                    line.space_share = extra / natural;
                } else if (std::abs(*line.space_share * natural - extra) > .01) {
                    line.unequal = true;
                }
            }
        }
    }
    for (auto &[index, line] : lines) {
        if (line.ordered_rtl) {
            line.left = line.extent_left;
            line.right = line.extent_right;
            // The logical last character need not be the physical rightmost one.
            // Qualify tracking and end-space alignment separately before widening this.
            bool const tracked = std::any_of(line.chars.begin(), line.chars.end(), [](auto const &c) {
                return std::abs(c.owner->style->letter_spacing.computed) > 1e-9;
            });
            auto const &last = line.chars.back().utf8;
            if (tracked || g_unichar_isspace(g_utf8_get_char(last.c_str()))) {
                why.insert("bidirectional type with tracking or trailing spaces");
            }
        }
        if (line.tabs && (rtl || unordered || line.ordered_rtl)) why.insert("tabs with bidirectional type");
    }
    if (!why.empty()) return finish();
    auto const *composer = text->getAttribute("proof:ai-text-composer");
    if (composer && std::strcmp(composer, "middle-eastern") != 0 && std::strcmp(composer, "latin") != 0) {
        why.insert("type with an unknown paragraph composer");
    }
    bool const ordered_script = std::any_of(lines.begin(), lines.end(), [](auto const &entry) {
        return entry.second.ordered_rtl;
    });
    bool const world_ready = composer ? std::strcmp(composer, "middle-eastern") == 0 : !unordered && (rtl || ordered_script);
    if (world_ready && unordered) why.insert("a Middle Eastern composer with forced typed-order text");
    if (!world_ready && ordered_script) why.insert("right-to-left script ordered by a Latin composer");
    if (on_path && world_ready) why.insert("a Middle Eastern composer on a path");
    if (world_ready && std::any_of(lines.begin(), lines.end(), [](auto const &entry) { return bool(entry.second.tabs); })) {
        why.insert("tabs with a Middle Eastern composer");
    }
    bool const justified = std::any_of(lines.begin(), lines.end(), [](auto const &entry) { return entry.second.justification != 0; });
    if (justified && (rtl || unordered || ordered_script || world_ready)) why.insert("justified type that reads from the right");
    if (justified && outline && !axis_rectangle(*outline)) why.insert("justified type in a frame that isn't a rectangle");
    if (flowed && !rtl && std::any_of(lines.begin(), lines.end(), [](auto const &entry) { return entry.second.ordered_rtl; })) {
        why.insert("mixed-direction type flowed into a shape");
    }
    if (!why.empty()) return finish();
    bool const hidden = overflow.find_first_not_of('\n') != std::string::npos;
    if (lines.empty() && !hidden) {
        if (has_characters) {
            why.insert("nonempty type without a writable layout");
            return finish();
        }
        out.empty = true;
        return out;
    }
    // Count the cubics the reader will see, including any closing side added to an area.
    if ((outline && outline->size() > MAX_TEXT_FRAME_SEGMENTS) || (path && path->size() > MAX_TEXT_FRAME_SEGMENTS)) {
        why.insert(std::format("text frame with more than {} segments", MAX_TEXT_FRAME_SEGMENTS));
        return finish();
    }
    // The matrix on disk includes the canvas offset. Check the rounded axes and
    // translation together, even when the original transform was invertible.
    std::array<double, 6> written_matrix{};
    std::string placement = "[";
    for (unsigned i = 0; i < written_matrix.size(); ++i) {
        auto const token = i < 4 ? parameter(matrix[i]) : real(matrix[i]);
        auto const value = parse_number(token);
        if (!value) {
            why.insert("type with an invalid native frame matrix");
            return finish();
        }
        written_matrix[i] = *value;
        placement += " " + token;
    }
    if (!valid_text_frame_matrix(written_matrix)) {
        why.insert("type with an invalid native frame matrix");
        return finish();
    }
    placement += " ]";
    // Path type's brackets, as lengths along its path: an import's, which say what Illustrator
    // showed of it, or for Inkscape's type where its start offset puts it by its alignment, the
    // path's whole length when it fits. Round a closed path the type runs on past the path's
    // start, as Inkscape sets it, and the end bracket after it.
    std::vector<Geom::CubicBezier> segments;
    double path_length = 0, from = 0, to = 0;
    if (path) {
        if (lines.size() != 1 || lines.begin()->second.typed_break) {
            why.insert("type in several lines on a path");
            return finish();
        }
        segments = frame_segments(*path);
        for (auto const &c : segments) path_length += c.length(1e-6);
        bool const loop = path->closed();
        auto const alignment = lines.begin()->second.alignment;
        auto const &offset = on_path->startOffset;
        double const at = !offset._set ? 0.0 : offset.unit == SVGLength::PERCENT ? offset.computed * path_length : offset.computed;
        auto const *start = on_path->getAttribute("proof:path-start"), *end = on_path->getAttribute("proof:path-end");
        if (start || end) {
            char *after_start = nullptr, *after_end = nullptr;
            double const a = start ? g_ascii_strtod(start, &after_start) : -1, b = end ? g_ascii_strtod(end, &after_end) : -1;
            if (!start || !end || after_start == start || after_end == end || *after_start || *after_end || !std::isfinite(a) ||
                !std::isfinite(b) || a < 0 || b <= a || (loop ? a > path_length + 0.01 : a >= path_length) ||
                b > (loop ? a : 0) + path_length + 0.01) {
                why.insert("type on a path with brackets that can't be written");
            } else if (std::abs((alignment == 2 ? (a + b) / 2 : alignment == 1 ? b : a) - at) > 0.01) {
                why.insert("type on a path moved off its brackets");
            }
            from = a;
            to = b;
        } else if (loop) {
            double const x = at - std::floor(at / path_length) * path_length;
            from = alignment == 2 ? x - path_length / 2 : x;
            if (from < 0) from += path_length;
            to = from + path_length;
        } else if (at < -0.01 || at > path_length + 0.01) {
            why.insert("type that starts off its path");
        } else {
            double const x = std::clamp(at, 0.0, path_length), half = std::min(x, path_length - x);
            from = alignment == 0 ? x : alignment == 1 ? 0 : x - half;
            to = alignment == 0 ? path_length : alignment == 1 ? x : x + half;
        }
        // Inkscape's type that the path is too short for: Illustrator would leave out the rest. Its
        // width from its first character's start to its last one's end, wherever the path put them.
        double const width = layout.characterAnchorPoint(layout.end())[Geom::X] - layout.characterAnchorPoint(layout.begin())[Geom::X];
        if (!start && !end && (off_path || width > to - from + 0.01)) why.insert("type that runs off its path");
        if (!why.empty()) return finish();
    }
    // Point type has one anchor, its lines aligned to it, each its leading below the one before.
    // Area type's lines lie where the frame put them.
    enum class End { Paragraph, Break, Wrap };
    struct Row
    {
        Line const *line; ///< Nothing for an empty line between two others.
        double y;
        End end = End::Paragraph;
        SPObject const *owner = nullptr; ///< An explicitly positioned empty line.
    };
    std::vector<Row> rows;
    // Illustrator aligns a line of point type by its width with the spaces at its end and
    // without the tracking after its last letter (Illustrator 29.2.1's own layout of PROOF's
    // controls, 2026-10-23). The layout does so for type that says so (Text::
    // LINE_ALIGNMENT_ATTRIBUTE); elsewhere the anchor Illustrator centres a line on, or ends it
    // at, is where that width from the line's start puts it.
    auto aligned_at = [&](Line const &l) {
        if (l.ordered_rtl) return l.anchor;
        double const share = l.alignment == 2 ? 0.5 : l.alignment == 1 ? 1.0 : 0.0;
        if (!share || path) return l.anchor;
        return Geom::Point(l.left + share * (l.right - l.left - l.last_spacing), l.anchor.y());
    };
    // An empty line created with Enter has a paragraph span but no
    // printable character. Use the caret's actual line and y offset. A
    // positioned import can place several baselines on one layout line.
    std::map<unsigned, Row> blanks;
    if (!path && !flowed && !lines.empty()) {
        auto printed = lines.begin();
        for (auto const &span : layout.spans()) {
            auto const *owner = cast<SPTSpan>(layout.input_stream()[span.in_input_stream_item]->source);
            if (!owner || owner->parent != text || owner->role != SP_TSPAN_ROLE_LINE) continue;
            // A control span also ends a nonempty line. Both sequences
            // follow layout order, even when a paragraph contains RTL text.
            auto const index = span.chunk(&layout).in_line;
            while (printed != lines.end() && printed->second.layout_line < index) ++printed;
            if (printed != lines.end() && printed->second.layout_line == index) continue;
            auto const y = span.line(&layout).baseline_y + span.y_offset;
            blanks.try_emplace(index, Row{nullptr, y, End::Paragraph, owner});
        }
    }
    auto first = lines.empty() ? Geom::Point() : aligned_at(lines.begin()->second);
    if (!blanks.empty()) {
        for (auto const &[index, row] : blanks) {
            if (index >= lines.begin()->second.layout_line) break;
            rows.push_back(row);
        }
    }
    for (auto it = lines.begin(); it != lines.end(); ++it) {
        auto const &line = it->second;
        if (!area && std::abs(aligned_at(line).x() - first.x()) * horizontal > 1e-3) {
            bool const set_alike = std::abs(line.anchor.x() - lines.begin()->second.anchor.x()) * horizontal <= 1e-3;
            why.insert(set_alike ? "centred or right-aligned lines that Illustrator would align apart (spaces or tracking at their ends)"
                                 : "lines of type that don't share one anchor");
        }
        if (it != lines.begin()) {
            auto const &before = std::prev(it)->second;
            double const down = (line.anchor.y() - before.anchor.y()) * s;
            if (std::abs(down) <= 0.01) {
                why.insert("lines of type set in pieces");
            } else if (down < 0) {
                why.insert("lines of type that don't each lie below the one before");
            }
            // Fall back to evenly spaced rows for implicit gaps without a paragraph span.
            auto const steps = std::max(1u, line.layout_line - std::min(line.layout_line, before.layout_line));
            for (unsigned k = 1; k < steps; ++k) {
                if (auto const blank = blanks.find(before.layout_line + k); blank != blanks.end()) {
                    rows.push_back(blank->second);
                } else {
                    rows.push_back({nullptr, before.anchor.y() + (line.anchor.y() - before.anchor.y()) * k / steps});
                }
            }
        }
        rows.push_back({&line, line.anchor.y()});
    }
    if (!blanks.empty()) {
        for (auto it = blanks.upper_bound(lines.rbegin()->second.layout_line); it != blanks.end(); ++it) {
            rows.push_back(it->second);
        }
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (!std::isfinite(rows[i].y) || (i && !((rows[i].y - rows[i - 1].y) * s > .01))) {
                why.insert("an empty paragraph without a separate baseline (adjust the line spacing)");
                break;
            }
        }
    }
    if (!why.empty()) return finish();
    // An empty line of plain SVG text is an element placed by its own y with nothing in it.
    auto positioned_row = [&](SPObject const &child) {
        auto const *span = cast<SPTSpan>(&child);
        if (!span || span->role != SP_TSPAN_ROLE_UNSPECIFIED || !child.getAttribute("y")) return;
        bool typed = false;
        std::function<void(SPObject const *)> look_in = [&](SPObject const *o) {
            if (auto const *string = cast<SPString>(o); string && !string->string.empty()) typed = true;
            for (auto const &inner : o->children) look_in(&inner);
        };
        look_in(span);
        SVGLength y;
        if (typed || !y.read(child.getAttribute("y"))) return;
        auto const at = std::find_if(rows.begin(), rows.end(), [&](Row const &r) { return r.y > y.computed; });
        if ((at == rows.begin() || (at - 1)->y < y.computed) &&
            (at == rows.end() || y.computed < at->y)) {
            rows.insert(at, {nullptr, y.computed, says(&child, text, LINE_END_ATTRIBUTE, "break") ? End::Break : End::Paragraph, &child});
        }
    };
    for (auto const &child : text->children) {
        // Enter wraps previously positioned lines in a shared paragraph.
        auto const *span = cast<SPTSpan>(&child);
        if (span && span->role == SP_TSPAN_ROLE_LINE && !path && !flowed) {
            for (auto const &inner : child.children) positioned_row(inner);
        } else {
            positioned_row(child);
        }
    }
    // Empty positioned lines still belong to the story. Point type's anchor is
    // its first baseline, including an empty one before the first visible glyph.
    if (!area && !rows.empty()) first.y() = rows.front().y;
    // How each line ends. The layout's paragraphs, and lines that end with a line feed, end with
    // a typed end. Inside one, Inkscape's own lines in a shape are where it wrapped them; an
    // import's lines say how they ended.
    for (std::size_t i = 0; i < rows.size(); ++i) {
        auto &row = rows[i];
        if (!row.line) {
            // Deleting the last character of a wrapped span can leave its
            // baseline behind. A return there would split the paragraph.
            if (area && !flowed && (i + 1 < rows.size() || hidden) && says(row.owner, text, LINE_END_ATTRIBUTE, "wrap")) {
                why.insert("an empty wrapped line in a text frame (restore its text or remove the empty line)");
                return finish();
            }
            continue;
        }
        if (row.line->typed_break) {
            row.end = *row.line->typed_break ? End::Break : End::Paragraph;
            continue;
        }
        auto const *next = i + 1 < rows.size() ? rows[i + 1].line : nullptr;
        if (next && next->paragraph != row.line->paragraph) continue;
        auto const *last = row.line->chars.back().owner;
        if (says(last, text, LINE_END_ATTRIBUTE, "break")) {
            row.end = End::Break;
        } else if (area && i + 1 < rows.size() && (flowed || says(last, text, LINE_END_ATTRIBUTE, "wrap"))) {
            row.end = End::Wrap;
        }
    }
    // The story ends its last paragraph, unless an import's last line ends where its frame
    // stopped showing the rest, which comes after it.
    if (hidden && rows.empty()) {
        // The reader needs a laid-out line for an area story. A positioned
        // empty span counts, but inventing a line would change the story.
        why.insert("a frame with only overset text (restore a line in the frame or save as SVG to keep that text)");
        return finish();
    }
    // An imported frame can end at a forced break, even on a positioned
    // empty line. Keep that break on the line and the final return after it.
    bool const final_break = area && !flowed && !rows.empty() && rows.back().end == End::Break;
    if (!rows.empty() && !final_break) {
        auto &last = rows.back();
        auto const *owner = last.line ? last.line->chars.back().owner : nullptr;
        last.end = hidden && owner && says(owner, text, LINE_END_ATTRIBUTE, "wrap") ? End::Wrap : End::Paragraph;
    }
    for (auto const &row : rows) {
        if (row.line && row.line->automatic_hyphen &&
            (row.end != End::Wrap || row.line->chars.back().units != 1 ||
             !says(row.line->chars.back().owner, text, HYPHENATE_ATTRIBUTE, "true"))) {
            why.insert("an automatic hyphen outside a hyphenated area wrap");
        }
    }
    if (!why.empty()) return finish();

    // An ink on type: the art style that paints with it, by its name. Nothing when the writer
    // refuses the ink, which it then says.
    auto by_ink = [&](SPIPaint const &paint) -> std::optional<std::string> {
        if (!ink_operator) {
            why.insert("spot inks on type");
            return {};
        }
        auto const line = ink_operator(paint);
        if (!line) return {};
        auto at = std::find(_styles.begin(), _styles.end(), *line);
        if (at == _styles.end()) at = _styles.insert(at, *line);
        return std::format("Anon PROOF {}", std::distance(_styles.begin(), at) + 1);
    };
    // Each owner's features, but for leading, which is the line's.
    auto const settings = TypeSettings::of(_document);
    std::map<SPObject const *, std::optional<Features>> known;
    auto features_of = [&](SPObject const *owner) -> std::optional<Features> const & {
        auto [it, fresh] = known.try_emplace(owner);
        if (!fresh) return it->second;
        auto const *st = owner->style;
        Features f;
        std::set<std::string> own;
        // The font: the one a font stands in for, else the one that sets it.
        std::optional<std::size_t> index;
        for (auto const *o = owner; o; o = o->parent) {
            auto const *repr = o->getRepr();
            if (repr && repr->attribute(FONT_MISSING_ATTRIBUTE)) {
                if (stands_in(repr)) {
                    std::vector<double> design;
                    if (auto const *axes = repr->attribute(FONT_MISSING_AXES_ATTRIBUTE)) {
                        for (char const *at = axes; *at;) {
                            char *end = nullptr;
                            double const v = g_ascii_strtod(at, &end);
                            if (end == at) {
                                ++at;
                                continue;
                            }
                            design.push_back(v);
                            at = end;
                        }
                    }
                    index = font(repr->attribute(FONT_MISSING_ATTRIBUTE), false, design);
                }
                break;
            }
            // A font named further down isn't the one stood in for further up.
            if ((repr && declares_font(repr)) || o == text) break;
        }
        if (!index) {
            std::string reason;
            if (auto const ps = postscript_font(st, reason)) {
                index = font(ps->name, ps->truetype, ps->design);
            } else {
                own.insert(reason);
            }
        }
        if (index) f[0] = std::to_string(*index);
        double const size = st->font_size.computed * s;
        if (!(size >= SMALLEST && size <= LARGEST)) own.insert("type sizes Illustrator can't set (under 0.1 or over 1296 pt)");
        f[1] = real(size);
        // A rounded 1/3 moves the last glyph of a long line on every save.
        if (out.scaled) f[6] = parameter(ratio);
        // Superscript and subscript keep the type's size; the layout sets them smaller.
        auto const position = st->font_variant_position.computed;
        double share = 1;
        if (position == SP_CSS_FONT_VARIANT_POSITION_SUPER) {
            f[13] = "1";
            share = settings.superscript_size;
        } else if (position == SP_CSS_FONT_VARIANT_POSITION_SUB) {
            f[13] = "2";
            share = settings.subscript_size;
        } else {
            f[13] = "0";
        }
        // Tracking, in thousandths of the size the characters are set at.
        double tracking = 0;
        if (!st->letter_spacing.normal && st->font_size.computed > 0) {
            tracking = std::round(st->letter_spacing.computed / (st->font_size.computed * share) * 1e6) / 1e3;
        }
        if (!(tracking >= -1000 && tracking <= 10000)) own.insert("tracking Illustrator can't set");
        f[8] = number(tracking);
        // A justified line's word spacing is how far the import stretched it across the frame,
        // which Illustrator does again: not its characters'. Set on the text itself it is theirs;
        // on a line that isn't stretched too (below).
        if (!st->word_spacing.normal && st->word_spacing.computed != 0) {
            unsigned justification = 0;
            if (!area || flowed || !frame_alignment(owner, text, &justification) || !justification || text->style->word_spacing.set) {
                own.insert("word spacing on type");
            }
        }
        // A shift is from the baseline of what holds the span. The cascade has already added that
        // one's to the computed value, which is what the layout draws: adding up the parents'
        // here would count them twice. Their declarations are still checked for unsupported ones.
        double const shift = st->baseline_shift.computed;
        bool underline = false, strikethrough = false;
        for (auto const *o = owner; o; o = o->parent) {
            auto const &b = o->style->baseline_shift;
            if (b.set && b.type == SP_BASELINE_SHIFT_LITERAL && b.literal != SP_CSS_BASELINE_SHIFT_BASELINE) {
                own.insert("superscript or subscript made by a baseline shift");
            }
            auto const &d = o->style->text_decoration_line;
            if (d.set) {
                underline = underline || d.underline;
                strikethrough = strikethrough || d.line_through;
                if (d.overline || d.blink) own.insert("overlines on type");
            }
            if (o->style->text_decoration_style.set && !o->style->text_decoration_style.solid) {
                own.insert("underlines that aren't solid");
            }
            if (o->style->text_decoration_color.set) own.insert("underlines in colours of their own");
            if (o != text && o->style->opacity.value < SP_SCALE24_MAX) own.insert("transparency on part of a text");
            if (o == text) break;
        }
        f[9] = real(shift * s);
        // A span can clear either inherited line. Keep checking all declarations
        // for unsupported cases, but write only what the layout draws on this run.
        auto const &decoration = st->text_decoration_line;
        f[15] = strikethrough && decoration.line_through ? "1" : "0";
        f[16] = underline && decoration.underline ? "1" : "0";
        // Not yet on a path: PROOF's reader doesn't read them there.
        if (on_path && (shift != 0 || f[13] != "0")) own.insert("type on a path raised, lowered or shifted");
        if (on_path && (underline || strikethrough)) own.insert("type on a path underlined or struck through");
        // Kerning by the font's own pairs, or none.
        std::string features = st->font_feature_settings.value() ? st->font_feature_settings.value() : "normal";
        std::erase_if(features, [](char c) { return c == ' ' || c == '\'' || c == '"'; });
        if (features == "normal" || features.empty()) {
            f[11] = "1";
        } else if (features == "kern0" || features == "kernoff") {
            f[11] = "0";
        } else {
            own.insert("OpenType feature settings on type");
        }
        auto const ligatures = st->font_variant_ligatures.computed;
        if (ligatures & (SP_CSS_FONT_VARIANT_LIGATURES_DISCRETIONARY | SP_CSS_FONT_VARIANT_LIGATURES_HISTORICAL)) {
            own.insert("discretionary or historical ligatures");
        }
        f[18] = ligatures & SP_CSS_FONT_VARIANT_LIGATURES_COMMON ? "true" : "false";
        f[20] = ligatures & SP_CSS_FONT_VARIANT_LIGATURES_CONTEXTUAL ? "true" : "false";
        if (st->font_variant_numeric.computed != SP_CSS_FONT_VARIANT_NUMERIC_NORMAL ||
            st->font_variant_east_asian.computed != SP_CSS_FONT_VARIANT_EAST_ASIAN_NORMAL ||
            st->font_variant_alternates.computed != SP_CSS_FONT_VARIANT_ALTERNATES_NORMAL) {
            own.insert("OpenType figure, alternate or East Asian forms on type");
        }
        // Capitals: 0 as typed, 1 small caps, 2 all caps. The story keeps what was typed.
        auto const transform = st->text_transform.computed;
        auto const caps = st->font_variant_caps.computed;
        if (transform != SP_CSS_TEXT_TRANSFORM_NONE && transform != SP_CSS_TEXT_TRANSFORM_UPPERCASE) {
            own.insert("type set in lower case or capitalised");
        }
        if (caps != SP_CSS_FONT_VARIANT_CAPS_NORMAL && caps != SP_CSS_FONT_VARIANT_CAPS_SMALL) {
            own.insert("capitals other than all caps and small caps");
        }
        if (transform == SP_CSS_TEXT_TRANSFORM_UPPERCASE && caps == SP_CSS_FONT_VARIANT_CAPS_SMALL) {
            own.insert("all caps and small caps together");
        }
        f[12] = transform == SP_CSS_TEXT_TRANSFORM_UPPERCASE ? "2" : caps == SP_CSS_FONT_VARIANT_CAPS_SMALL ? "1" : "0";
        // Fill and stroke. Illustrator strokes characters over their fill.
        auto const fill = type_paint(st->fill, st, st->fill_opacity.value / double(SP_SCALE24_MAX), own, by_ink, out.lab_to_rgb);
        // Illustrator 29.2.1 stores these character features separately from paint.
        auto const over = Inkscape::Ink::PaintResolver::instance_overprint(*owner);
        if (!over.unknown.empty()) own.insert("invalid overprint on type");
        if (over.fill) f[59] = "true";
        if (over.stroke) f[60] = "true";
        f[56] = fill ? "true" : "false";
        if (fill) f[53] = *fill;
        std::optional<std::string> stroke;
        if (!st->stroke.isNone() && st->stroke_width.computed > 0) {
            stroke = type_paint(st->stroke, st, st->stroke_opacity.value / double(SP_SCALE24_MAX), own, by_ink, out.lab_to_rgb);
        }
        f[57] = stroke ? "true" : "false";
        if (stroke) {
            if (clone_hairline_width(st->object)) own.insert("non-scaling strokes on cloned type");
            if (stretched && (!out.scaled || !uses_even_stroke(st))) {
                auto prefix = !out.scaled && text->getId() ? std::string(text->getId()) + ": " : "";
                own.insert(prefix + "uneven stroke on stretched type. Convert the stroke to paths first");
            }
            f[54] = *stroke;
            f[63] = real(st->stroke_width.computed * (out.scaled ? pen : s) * stroke_scale(st->object));
            f[64] = real(st->stroke_miterlimit.value);
            if (st->stroke_linecap.computed != SP_STROKE_LINECAP_BUTT || st->stroke_linejoin.computed != SP_STROKE_LINEJOIN_MITER) {
                own.insert("stroke caps or joins on type other than butt and miter");
            }
            for (auto const v : st->stroke_dasharray.get_computed()) {
                if (v > 0) own.insert("dashed strokes on type");
            }
            if (st->paint_order.layer[0] == SP_CSS_PAINT_ORDER_STROKE) own.insert("strokes painted under type's fill");
        }
        if (!own.empty()) {
            why.insert(own.begin(), own.end());
            return it->second;
        }
        it->second = std::move(f);
        return it->second;
    };

    // The story: what was typed, a return ending each paragraph and a line break each line
    // typed inside one, in runs of one set of features. A paragraph run ends at either, as
    // Illustrator writes them.
    std::string typed, paragraph_runs, style_runs, laid;
    std::optional<std::string> run_features;
    std::size_t run_units = 0, paragraph_units = 0;
    std::optional<Row const *> paragraph_start;
    std::optional<Text::LeftTabStops> paragraph_tabs;
    std::optional<std::array<double, 3>> indents;
    auto flush = [&] {
        if (run_units) style_runs += std::format(" << /0 << /0 << /0 {} /5 0 /6 {} >> >> /1 {} >>", utf16(""), *run_features, run_units);
        run_units = 0;
    };
    auto append = [&](std::string const &features, unsigned units) {
        if (run_features != features) {
            flush();
            run_features = features;
        }
        run_units += units;
    };
    // Wrapped rows share the alignment of the paragraph we actually emit,
    // even if a continuation has its own text-align style.
    auto paragraph_alignment = [&] {
        auto const *row = *paragraph_start;
        unsigned justification = row->line ? row->line->justification : 0u;
        auto const physical_alignment = row->line ? row->line->alignment :
            row->owner ? frame_alignment(row->owner, text, &justification).value_or(0) : 0u;
        return justification ? justification : rtl && physical_alignment != 2 ? 1u - physical_alignment : physical_alignment;
    };
    // Where the layout PROOF's reader reads starts: point type's anchor, area type's frame's
    // top-left corner. Lines are placed down and across from it.
    auto const origin = area ? outline->boundsExact()->min() : first;
    auto end_paragraph = [&] {
        auto const *row = *paragraph_start;
        auto const alignment = paragraph_alignment();
        // An empty positioned line still has a span with paragraph settings.
        auto const *owner = row->line ? row->line->chars.front().owner : row->owner;
        bool const hyphenate = area && !flowed && says(owner, text, HYPHENATE_ATTRIBUTE, "true");
        std::string margins;
        if (indents) {
            for (unsigned i = 0; i < indents->size(); ++i) {
                // Scaling can push a valid local indent past the reader's limit,
                // including on a positioned line that has no characters.
                auto const token = real((*indents)[i] * horizontal);
                auto const written = parse_number(token);
                if (!written || std::abs(*written) > MAX_PARAGRAPH_INDENT) {
                    why.insert("a paragraph indent outside the native range (reduce the indent or the text scale)");
                    return false;
                }
                margins += std::format(" /{} {}", i + 1, token);
            }
        }
        std::string stops;
        if (paragraph_tabs) {
            auto written = ruler(*paragraph_tabs, horizontal, real(origin.x() * horizontal), parameter(ratio));
            if (!written) {
                why.insert("a tab ruler outside the native range after scaling (adjust the tab stops or interval)");
                return false;
            }
            stops = std::move(*written);
        }
        paragraph_runs += std::format(" << /0 << /0 << /0 {} /5 << /0 {} /33 {} /35 {}{}{}{} >> /6 0 >> >> /1 {} >>", utf16(""), alignment,
                                      rtl ? 1 : 0, world_ready ? 1 : 0, hyphenate ? " /9 true" : "", stops, margins,
                                      paragraph_units);
        paragraph_units = 0;
        paragraph_start.reset();
        paragraph_tabs.reset();
        indents.reset();
        return true;
    };
    std::optional<Features> last_features;
    std::optional<std::array<double, 3>> last_indents;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        auto const &p = rows[i];
        if (!paragraph_start) paragraph_start = &p;
        auto const margins = p.line ? p.line->indents : paragraph_indents(p.owner, text, why);
        if (indents && *indents != margins) {
            why.insert("different paragraph indents within one paragraph");
            return finish();
        }
        indents = margins;
        last_indents = margins;
        auto const alignment = paragraph_alignment();
        // A paragraph has one ruler, from the anchor (point type) or the frame's left
        // (area type), as Illustrator's does; PROOF's stops are left-aligned only.
        if (p.line && p.line->tabs) {
            auto const &tabs = *p.line->tabs;
            if (paragraph_tabs && *paragraph_tabs != tabs) {
                why.insert("paragraphs of type with two tab rulers");
            } else if (p.line->alignment != 0 || p.line->justification || alignment != 0 || rtl) {
                why.insert("tabs in type that isn't left-aligned");
            } else if (std::abs(tabs.origin - origin.x()) * horizontal > 1e-3) {
                why.insert("tab stops measured from elsewhere than the type's anchor");
            }
            if (!why.empty()) return finish();
            paragraph_tabs = tabs;
        }
        // Its leading: down from the line before; the first takes the second's.
        std::optional<double> leading;
        if (i > 0) leading = (p.y - rows[i - 1].y) * s;
        else if (rows.size() > 1) leading = (rows[1].y - p.y) * s;
        std::vector<Char> const empty{{"", 0, p.owner ? p.owner : text}};
        auto const &chars = p.line ? p.line->chars : empty;
        if (p.line && p.line->automatic_hyphen && features_of(p.line->hyphen_owner) != features_of(chars.back().owner)) {
            why.insert("an automatic hyphen styled differently from its word");
            return finish();
        }
        // Illustrator stretches a justified paragraph's lines but its last (unless that is justified
        // too): word spacing elsewhere would be lost.
        bool const stretched = area && alignment >= 3 && (p.end != End::Paragraph || alignment == 6);
        bool no_break = false;
        for (auto const &c : chars) {
            // Match check_justified_spaces across style runs. Widening an
            // interior no-break space would change the measure on reopening.
            if (stretched) {
                if (c.utf8 == "\xc2\xa0") {
                    no_break = true;
                } else if (no_break && c.utf8 != " ") {
                    why.insert("no-break spaces between words on justified lines");
                    return finish();
                }
            }
            auto const &spacing = c.owner->style->word_spacing;
            if (!stretched && !spacing.normal && spacing.computed != 0) {
                why.insert("word spacing on type");
                return finish();
            }
        }
        // The writer has no per-line boxes. A marked line will be set
        // across the remaining rectangular measure on reopen. Decline
        // stale spacing and edits that would need a different break.
        if (stretched && p.line && p.line->justified_end) {
            if (p.line->unequal_interior) {
                why.insert("uneven word spacing on a justified line (restore automatic spacing)");
                return finish();
            }
            double const target = outline->boundsExact()->right() - margins[2];
            double const delta = *p.line->justified_end - target;
            if (delta > .01 || (p.line->interior_space && delta < -.01)) {
                why.insert("a justified line no longer fits its frame (adjust its text or spacing)");
                return finish();
            }
        }
        double largest = 0;
        for (auto const &c : chars) largest = std::max(largest, c.owner->style->font_size.computed * s);
        bool const automatic = !leading || std::abs(*leading - AUTO_LEADING * largest) < 1e-3;
        std::size_t units = 0;
        for (auto const &c : chars) {
            auto const &own = features_of(c.owner);
            if (!own) continue;
            auto f = *own;
            f[4] = automatic ? "true" : "false";
            if (!automatic) f[5] = real(*leading);
            typed += c.utf8;
            units += c.units;
            // What ends the line is in the features of its last character.
            if (&c == &chars.back() && p.end != End::Wrap) {
                typed += p.end == End::Break ? '\x03' : '\r';
                ++units;
                append(dict(f), c.units + 1);
            } else {
                append(dict(f), c.units);
            }
            if (&c == &chars.back()) last_features = std::move(f);
        }
        if (!why.empty()) return finish();
        paragraph_units += units;
        if (p.end != End::Wrap && !end_paragraph()) return finish();
        // The line where PROOF sets it, for PROOF's reader: down from where the layout starts,
        // and where it starts across from there.
        double const across = p.line && !path ? (p.line->left - origin.x()) * horizontal : 0.0;
        laid += "<< /99 /L";
        if (area || i > 0) laid += " /0 << /0 " + pair(0, (p.y - origin.y()) * s) + " >>";
        std::string const ordered = p.line && p.line->ordered_rtl ? std::format(" /7 << /0 {} >>", units) : "";
        bool const hyphen = p.line && p.line->automatic_hyphen;
        auto const extra = hyphen ? std::format(" /1 [ << /0 2 /1 {} /2 2 >> ]", units - 1) : "";
        laid += std::format(" /6 [ << /99 /S /15 << /0 {}{} /2 {} /5 {}{} >> /0 << /0 {} >> >> ] >> ", units,
                            extra, hyphen ? 1 : 0, ordered.empty() ? "false" : "true", ordered, pair(across, 0));
    }
    // Hidden paragraphs inherit the last visible character's features and
    // line's margins. Re-emit those margins after each paragraph reset.
    if (hidden || final_break) {
        if (!last_features) last_features = features_of(text);
        if (!last_features) return finish();
        auto const features = dict(*last_features);
        auto const *after = &rows.back();
        if (!paragraph_start) paragraph_start = after;
        indents = last_indents;
        if (overflow.empty() || overflow.back() != '\n') overflow += '\n';
        for (auto const *at = overflow.c_str(); *at; at = g_utf8_next_char(at)) {
            gunichar const c = g_utf8_get_char(at);
            if (c == '\n') {
                typed += '\r';
                append(features, 1);
                ++paragraph_units;
                if (!end_paragraph()) return finish();
                paragraph_start = after;
                indents = last_indents;
                continue;
            }
            if (c < 0x20 || c == 0x7f || reads_from_the_right(c)) {
                why.insert("type the frame doesn't show that can't be written");
                return finish();
            }
            gchar bytes[8];
            typed.append(bytes, g_unichar_to_utf8(c, bytes));
            append(features, c > 0xffff ? 2 : 1);
            paragraph_units += c > 0xffff ? 2 : 1;
        }
        paragraph_start.reset();
    }
    flush();

    auto const frame_index = _frames.size();
    // The bounds apply to all four points, including handles outside the visible
    // curve. Measure path brackets on these same rounded coordinates below.
    std::string points;
    auto coordinate = [&](double value) {
        auto const token = real(value);
        auto const written = parse_number(token);
        if (!written || std::abs(*written) > MAX_TEXT_FRAME_COORDINATE) {
            why.insert("text frame with a coordinate outside the native range");
            return 0.0;
        }
        points += " " + token;
        return *written;
    };
    if (area) {
        // The outline, each segment four points (a start, two handles and an end) in the
        // story's own space; Illustrator's kind for area type (1) and its gutters.
        for (auto const &c : *outline) {
            auto const *cubic = dynamic_cast<Geom::CubicBezier const *>(&c);
            for (auto const &q : {c.initialPoint(), cubic ? (*cubic)[1] : c.initialPoint(), cubic ? (*cubic)[2] : c.finalPoint(),
                                  c.finalPoint()}) {
                coordinate(q.x() * horizontal);
                coordinate(q.y() * s);
                if (!why.empty()) return finish();
            }
        }
        // Where its first baseline goes: by the rule an import's frame had (Illustrator's
        // default, Ascent, unless it says), and for type Inkscape flowed into a shape where
        // Inkscape set it, fixed (rule 0) that far below the frame's top. Illustrator 29.2.1's
        // rules, found by having it lay out each (2026-10-23): 0 fixed at the minimum, 1 Ascent,
        // 2 cap height, 3 leading, 4 x-height, 5 em box, 6 legacy.
        std::string first_baseline;
        if (auto const *rule = text->getAttribute(FIRST_BASELINE_ATTRIBUTE)) {
            char *end = nullptr, *stop = nullptr;
            auto const kind = std::strtoul(rule, &end, 10);
            double const minimum = g_ascii_strtod(end, &stop);
            if (end != rule && kind <= 6 && stop != end && std::isfinite(minimum)) {
                first_baseline = std::format(" /10 << /0 {} /1 {} >>", kind, real(minimum * (out.scaled ? s : 1)));
            }
        } else if (flowed && !rows.empty()) {
            first_baseline = std::format(" /10 << /0 0 /1 {} >>", real(std::max(0.0, (rows.front().y - origin.y()) * s)));
        }
        _frames.push_back(std::format("<< /1 << /0 [{} ] >> /2 << /0 1 /2 {} /7 18.0 /8 18.0{} >> >>",
                                      points, placement, first_baseline));
        out.frame = *outline;
    } else if (path) {
        // The path the same way; Illustrator's kind for path type (2), and its brackets.
        // Only the supported spacing mode is an instruction. Source caches remain
        // provenance in SVG; Illustrator recomputes its font-dependent values itself.
        std::string const options = on_path->getAttribute("proof:path-spacing") ? " /11 << /6 false >>" : "";
        // SVG coordinates and distances round independently. Match layout:
        // clip a tolerated overrun at the endpoint or at one full turn.
        bool const loop = path->closed();
        double const limit = (loop ? from : 0) + path_length;
        double const end = std::min(to, limit);
        double const shift = loop && from >= path_length ? path_length : 0;
        double const first_time = bracket(segments, from - shift);
        double const stop = end - shift;
        // Invert the distance once for a whole turn. The two times must
        // differ by exactly the number of segments, even near a cusp.
        double const last = loop && end == limit ? segments.size() + first_time
                          : stop > path_length ? segments.size() + bracket(segments, stop - path_length)
                          : bracket(segments, stop);
        // These are cubic times, not distances. Five decimal places can
        // move letters on a long segment or collapse a short editable span.
        auto const start_time = std::format("{:.9f}", first_time);
        auto const end_time = std::format("{:.9f}", last);
        // Even distinct times can round to less than the reader's
        // minimum distance. Measure the actual serialized cubics and
        // times, including the reader's rule for a closed frame.
        for (auto &c : segments) {
            std::array<Geom::Point, 4> p;
            for (unsigned k = 0; k < 4; ++k) {
                p[k] = {coordinate(c[k].x() * horizontal), coordinate(c[k].y() * s)};
                if (!why.empty()) return finish();
            }
            c = Geom::CubicBezier(p[0], p[1], p[2], p[3]);
        }
        PathText check;
        bool const closed = !segments.empty() &&
                            Geom::distance(segments.front()[0], segments.back()[3]) < 1e-6;
        if ((end - from) * horizontal < 1e-6 ||
            check.set_brackets(segments, closed, {g_ascii_strtod(start_time.c_str(), nullptr),
                                                  g_ascii_strtod(end_time.c_str(), nullptr)})) {
            why.insert("type on a path with brackets that can't be written");
            return finish();
        }
        _frames.push_back(std::format("<< /1 << /0 [{} ] >> /2 << /0 2 /2 {} /6 [ {} {} ]{} >> >>",
                                      points, placement, start_time, end_time, options));
        out.frame = *path;
    } else {
        _frames.push_back(std::format("<< /0 {} /2 << /2 {} >> >>", pair(first.x() * horizontal, first.y() * s), placement));
    }
    out.story = _stories.size();
    _stories.push_back(std::format(
        "<< /0 << /0 {} /5 << /0 [{} ] >> /6 << /0 [{} ] >> /10 << /0 4 /2 true >> >> "
        "/1 << /0 [ << /0 {} >> ] /2 [ << /99 /PC /5 0 /6 [ << /99 /F /10 {} /0 << /0 {} >> /5 2 "
        "/6 [ << /99 /R /6 [ << /99 /R /5 2 /6 [ {}] >> ] >> ] >> ] >> ] >> >>",
        utf16(typed), paragraph_runs, style_runs, frame_index, frame_index, pair(origin.x() * horizontal, origin.y() * s), laid));
    return out;
}

std::string TextStories::document(bool typed) const
{
    auto const settings = TypeSettings::of(_document);
    std::string out = " /98 << /0 14 >> /0 << /1 << /0 [";
    for (auto const &f : _fonts) out += " " + f;
    out += " ] /1 [";
    for (std::size_t i = 0; i < _fonts.size(); ++i) out += std::format(" << /0 {} >>", i);
    out += " ] >> /5 << /0 [ << /0 << /0 " + utf16("[Normal Character Style]") + " /6 << " + std::string(NORMAL_CHARACTER) +
           " >> >> >> ] /1 [ << /0 0 >> ] >> /6 << /0 [ << /0 << /0 " + utf16("[Normal Paragraph Style]") + " /5 << " +
           std::string(NORMAL_PARAGRAPH) + " >> >> >> ] /1 [ << /0 0 >> ] >>";
    if (typed && !_frames.empty()) {
        out += " /8 << /0 [";
        for (auto const &f : _frames) out += " << /0 " + f + " >>";
        out += " ] >>";
    }
    // How the document sets superscripts, subscripts and made-up small capitals.
    out += std::format(" >> /1 << /0 << /1 0 /2 0 /3 {} /4 {} /5 {} /6 {} /7 {} /8 true /11 6 /16 true /17 0 >>",
                       real(settings.superscript_size), real(settings.superscript_shift), real(settings.subscript_size),
                       real(settings.subscript_shift), real(settings.small_caps_size));
    if (typed) {
        out += " /1 [";
        for (auto const &story : _stories) out += " " + story;
        out += " ]";
    }
    out += " /2 << " + std::string(NORMAL_CHARACTER) + " >> /3 << " + std::string(NORMAL_PARAGRAPH) + " >> >>";
    return out;
}

std::string TextStories::art_styles() const
{
    if (_styles.empty()) return {};
    // Each as Illustrator 29.2.1 writes the style a run in an ink names: the ink's line between
    // an opaque fill's state, with nothing stroked (2026-10-24).
    std::string out = "%AI5_Begin_NonPrinting\nNp\n%AI9_BeginArtStyles\n";
    for (std::size_t i = 0; i < _styles.size(); ++i) {
        out += std::format("/KnownStyle :\n(Anon PROOF {}) /Name ,\n/SimpleStyle :\n0 O\n{}\n0 1 0 0 0 Xy\n"
                           "0 J 0 j 1 w 10 M []0 d\n0 XR\n0 1 Xd\n/Paint ;\n /Def ;\n",
                           i + 1, _styles[i]);
    }
    return out + "%AI9_EndArtStyles\n%AI5_End_NonPrinting--\n";
}

std::string TextStories::section(Geom::Point const &ruler_origin) const
{
    return "%AI11_BeginTextDocument\n/AI11TextDocument : /ASCII85Decode ,\n" + ascii85(document(true)) + "\n" +
           real(ruler_origin.x()) + " " + real(ruler_origin.y()) + " /RulerOrigin ,\n;\n" +
           "/AI11UndoFreeTextDocument : /ASCII85Decode ,\n" + ascii85(document(false)) + "\n;\n%AI11_EndTextDocument\n";
}

} // namespace Inkscape::Extension::Internal::AiNative

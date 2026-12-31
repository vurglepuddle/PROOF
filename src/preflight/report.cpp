// SPDX-License-Identifier: GPL-2.0-or-later
#include "report.h"
#include "extension/internal/pdfoutput/page-bleed.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>
#include <glibmm/i18n.h>
#include <glibmm/ustring.h>

namespace Inkscape::Preflight {

bool Policy::uses_custom_bleed() const
{
    return !include_page_bleed && custom_bleed_pt != std::array<double, 4>{};
}

bool Policy::valid() const
{
    if (!(maximum_cmyk_percent >= 0 && maximum_cmyk_percent <= 400 &&
          maximum_cmyk_percent == std::floor(maximum_cmyk_percent))) return false;
    if (text_margin_mm != 0 && !(text_margin_mm >= 0.01 && text_margin_mm <= 100000)) return false;
    for (auto value : {output_scale, minimum_ppi, minimum_em_pt, minimum_line_pt}) {
        if (!(value > 0 && std::isfinite(value))) return false;
    }
    return include_page_bleed || std::all_of(custom_bleed_pt.begin(), custom_bleed_pt.end(), [](double amount) {
        return amount == Extension::Internal::PdfBuilder::PageBleed::points(amount);
    });
}

std::size_t Report::count(Severity severity) const
{
    return std::count_if(findings.begin(), findings.end(), [severity](auto const &f) { return f.severity == severity; });
}

namespace {
struct Description {
    char const *code;
    char const *message;
};

Description description(Rule rule)
{
    switch (rule) {
        case Rule::RgbFill: return {"rgb-fill", N_("The fill uses RGB. Check its conversion for print.")};
        case Rule::RgbStroke: return {"rgb-stroke", N_("The stroke uses RGB. Check its conversion for print.")};
        case Rule::RgbImage: return {"rgb-image", N_("The picture uses RGB. Check its conversion for print.")};
        case Rule::DeviceNPreview: return {"devicen-preview", N_("This RGB preview lost the PDF picture’s separate ink channels (DeviceN). Keep the original PDF for printing with separate inks.")};
        case Rule::HighCmykFill: return {"high-cmyk-fill", N_("The highest CMYK mix in this fill is %1. The source colour limit is %2.")};
        case Rule::HighCmykStroke: return {"high-cmyk-stroke", N_("The highest CMYK mix in this stroke is %1. The source colour limit is %2.")};
        case Rule::HighCmykImage: return {"high-cmyk-image", N_("The highest CMYK mix in a source pixel is %1. The source colour limit is %2.")};
        case Rule::PictureCmykUnknown: return {"picture-cmyk-unknown", N_("The source CMYK limit could not be checked for this picture. Check the original pixels and the final separations.")};
        case Rule::WhiteOverprint: return {"white-overprint", N_("White is set to overprint. It can disappear on the printed page.")};
        case Rule::InkConflict: return {"ink-conflict", N_("The ink %1 has conflicting full-strength definitions. Compare %2 before printing.")};
        case Rule::SimilarInkNames: return {"similar-ink-names", N_("Similar ink names %1 can produce separate plates. Check the names in Swatches.")};
        case Rule::InkDefinition: return {"ink-definition", N_("The ink definition at %1 is incomplete or invalid. Check the ink name, alternate colour and tint.")};
        case Rule::PaintUnknown: return {"paint-unknown", N_("The source colours of this paint could not all be checked.")};
        case Rule::Effects: return {"effects", N_("This mask or filter can change the output. Its contents and rasterization were not assessed.")};
        case Rule::KnockoutGroup: return {"knockout-group", N_("Overlaps in this knockout group may print darker. PROOF draws its objects on top of one another.")};
        case Rule::GroupBlendIsolation: return {"group-blend-isolation", N_("This group has reduced opacity. A blend inside it may also affect the background in Illustrator. Check Isolate Blending on the group in Layers and Objects.")};
        case Rule::Marker: return {"marker", N_("Colours and line widths inside the marker were not checked.")};
        case Rule::MissingLink: return {"missing-link", N_("This picture is missing. Relink it before printing.")};
        case Rule::BlockedLink: return {"blocked-link", N_("Access to this picture is restricted. Its contents were not checked.")};
        case Rule::ChangedLink: return {"changed-link", N_("This linked picture has changed. Refresh it and check again.")};
        case Rule::UnreadablePicture: return {"unreadable-picture", N_("The picture could not be read.")};
        case Rule::StaleSamples: return {"stale-samples", N_("The retained print samples no longer match the picture.")};
        case Rule::UnreadableSamples: return {"unreadable-samples", N_("The retained print samples could not be read.")};
        case Rule::ExtraPictureChannels: return {"extra-picture-channels", N_("This picture has extra channels. Check the source for spot inks or saved selections. PROOF cannot print those channels.")};
        case Rule::UnsupportedPictureInks: return {"unsupported-picture-inks", N_("This TIFF uses an ink set other than CMYK. Supply the individual plates or replace the picture before printing.")};
        case Rule::PictureContent: return {"picture-content", N_("Picture content or resolution could not be assessed.")};
        case Rule::PictureColour: return {"picture-colour", N_("The colour model of the picture could not be determined.")};
        case Rule::LowResolution: return {"low-resolution", N_("This picture reaches %1 ppi in its weakest direction at final size. The advisory minimum is %2 ppi.")};
        case Rule::InvalidPlacement: return {"invalid-placement", N_("The final size of this placement could not be measured.")};
        case Rule::SmallType: return {"small-type", N_("This text measures %1 pt in its smallest direction at final size. The advisory minimum is %2 pt.")};
        case Rule::TextNearTrim: return {"text-near-trim", N_("Check the text near the trim edge.")};
        case Rule::MissingFont: return {"missing-font", N_("A substitute is being used for the missing font “%1”.")};
        case Rule::FontSubstituted: return {"font-substituted", N_("Text requesting “%1” uses “%2”. Check the font and character coverage.")};
        case Rule::MissingGlyph: return {"missing-glyph", N_("A character has no glyph in the rendered text.")};
        case Rule::Overset: return {"overset", N_("Some text does not fit its frame.")};
        case Rule::TextLayout: return {"text-layout", N_("The text layout could not be checked completely.")};
        case Rule::TextSpanOpacity: return {"text-span-opacity", N_("Partial opacity on this text span may be ignored. Check the exported text before printing.")};
        case Rule::TextPathDecorationGap: return {"text-path-decoration-gap", N_("Check the gap at the bend between the separately styled underlines or strikethroughs.")};
        case Rule::TextPathDecoration: return {"text-path-decoration", N_("An underline or strikethrough on a path could not be drawn. Check the lettering before printing.")};
        case Rule::ThinStroke: return {"thin-stroke", N_("The minimum stroke width is at most %1 pt at final size. The advisory minimum is %2 pt.")};
        case Rule::UnevenStroke: return {"uneven-stroke", N_("Depending on the stroke direction, the width could fall below %2 pt. Its lower bound is %1 pt.")};
        case Rule::Hairline: return {"hairline", N_("This is a hairline. Check how the output device handles it.")};
        case Rule::StrokeUnknown: return {"stroke-unknown", N_("The final stroke width could not be determined.")};
        case Rule::BleedQuestion: return {"check-bleed", N_("Artwork bounds extend past this page edge. Did you mean to add bleed?")};
        case Rule::SolidCrossing: return {"fill-crosses-trim", N_("This solid fill crosses the page edge. No bleed is set for this page. Check its bleed with the Page tool.")};
        case Rule::BleedOmitted: return {"bleed-omitted", N_("Artwork bounds extend past this page edge. The planned output omits the page bleed. Check Marks and Bleeds before saving.")};
        case Rule::SolidCrossingOmitted: return {"fill-crosses-trim-omitted", N_("This solid fill crosses the page edge, but the planned output omits the bleed. Did you mean to turn on Use document bleed?")};
        case Rule::UnbledEdge: return {"check-unbled-edge", N_("Artwork bounds extend past the %1 edge. The planned output has no bleed on this side. Check Marks and Bleeds or the Page tool.")};
        case Rule::SolidCrossingUnbledEdge: return {"fill-crosses-unbled-edge", N_("This solid fill crosses the %1 edge. The planned output has no bleed on this side. Check Marks and Bleeds or the Page tool.")};
        case Rule::UnknownItem: return {"unknown-item", N_("This object could not be inspected.")};
        case Rule::MissingSource: return {"missing-source", N_("This clone has no source.")};
        case Rule::Limits: return {"limits", N_("The inspection reached its limit. Some artwork was not checked.")};
        case Rule::PageSize: return {"page-size", N_("The page size or bleed is invalid.")};
    }
    return {"unknown", N_("This rule could not be evaluated.")};
}

std::string number(double value, int precision = 5)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(precision) << value;
    return out.str();
}

std::string quote(std::string_view s)
{
    std::string result = "\"";
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') result += '\\';
        if (c < 32) {
            result += "\\u00";
            result += digits[c >> 4];
            result += digits[c & 15];
        } else {
            result += char(c);
        }
    }
    result += '"';
    return result;
}

// Keep the window readable even if one ink has hundreds of definitions.
// JSON carries every name verbatim, including significant spaces.
Glib::ustring short_list(std::vector<std::string> const &names)
{
    Glib::ustring list;
    constexpr std::size_t limit = 4;
    for (std::size_t i = 0; i < std::min(limit, names.size()); ++i) {
        if (i) list += ", ";
        list += Glib::ustring::compose(_("“%1”"), names[i]);
    }
    return names.size() > limit ? Glib::ustring::compose(_("%1 and %2 more"), list, names.size() - limit) : list;
}

char const *edge_name(TrimEdge edge)
{
    switch (edge) {
        case TrimEdge::Top: return N_("top");
        case TrimEdge::Right: return N_("right");
        case TrimEdge::Bottom: return N_("bottom");
        case TrimEdge::Left: return N_("left");
    }
    return "";
}

char const *severity_name(Severity value)
{
    switch (value) {
        case Severity::Problem: return "problem";
        case Severity::Warning: return "warning";
        case Severity::NotChecked: return "not-checked";
    }
    return "not-checked";
}
} // namespace

char const *identifier(Rule rule)
{
    return description(rule).code;
}

std::string describe(Finding const &f)
{
    auto message = _(description(f.rule).message);
    if (f.rule == Rule::TextNearTrim && f.edge && f.value) {
        auto const edge = _(edge_name(*f.edge));
        auto const gap = f.value->low;
        if (gap < 0) {
            return Glib::ustring::compose(_("Text bounds extend %1 mm past the %2 trim edge. Check for cut-off letters."),
                                          number(-gap), edge).raw();
        }
        return Glib::ustring::compose(_("Text bounds are %1 mm from the %2 trim edge. Check the %3 mm text margin."),
                                      number(gap), edge, number(f.value->limit)).raw();
    }
    if (f.edge) return Glib::ustring::compose(message, _(edge_name(*f.edge))).raw();
    if (f.rule == Rule::InkConflict) {
        return Glib::ustring::compose(message, short_list(f.inks), short_list(f.definitions)).raw();
    }
    if (f.rule == Rule::SimilarInkNames) return Glib::ustring::compose(message, short_list(f.inks)).raw();
    if (f.rule == Rule::InkDefinition) return Glib::ustring::compose(message, short_list(f.definitions)).raw();
    if (f.value) {
        if (f.rule == Rule::HighCmykFill || f.rule == Rule::HighCmykStroke || f.rule == Rule::HighCmykImage) {
            // Show enough digits to distinguish e.g. 300.0001% from a 300% limit.
            auto const amount = f.value->high;
            auto const limit = number(f.value->limit);
            auto shown = number(amount);
            if (shown == limit) shown = number(amount, 14);
            return Glib::ustring::compose(message, shown + "%", limit + "%").raw();
        }
        auto const width = f.rule == Rule::ThinStroke ? f.value->high : f.value->low;
        return Glib::ustring::compose(message, number(width), number(f.value->limit)).raw();
    }
    if (f.rule == Rule::MissingFont || f.rule == Rule::FontSubstituted) {
        return Glib::ustring::compose(message, f.requested_font, f.actual_font).raw();
    }
    return message;
}

std::string json(Report const &report)
{
    auto const &p = report.policy;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    // A source inventory cannot certify the exported page or its separations.
    out << std::setprecision(15) << std::boolalpha
        << R"({"version":1,"destination":"print","scope":"document-source","clean":false)"
        << R"(,"truncated":)" << report.truncated
        << R"(,"output_scale":)" << p.output_scale
        << R"(,"include_page_bleed":)" << p.include_page_bleed;
    if (p.uses_custom_bleed()) {
        auto const &[top, right, bottom, left] = p.custom_bleed_pt;
        out << R"(,"custom_bleed_pt":{"top":)" << top << R"(,"right":)" << right
            << R"(,"bottom":)" << bottom << R"(,"left":)" << left << '}';
    }
    out << R"(,"advisory":{"minimum_ppi":)" << p.minimum_ppi
        << R"(,"minimum_em_pt":)" << p.minimum_em_pt << R"(,"minimum_line_pt":)" << p.minimum_line_pt
        << R"(,"text_margin_mm":)" << p.text_margin_mm
        << R"(,"maximum_cmyk_percent":)" << p.maximum_cmyk_percent
        << R"(},"counts":{"problems":)" << report.count(Severity::Problem)
        << R"(,"warnings":)" << report.count(Severity::Warning)
        << R"(,"not_checked":)" << report.count(Severity::NotChecked)
        << R"(,"placements":)" << report.placements << R"(,"pictures":)" << report.pictures
        << R"(,"text_objects":)" << report.text_objects << R"(,"paints":)" << report.paints
        << R"(,"spot_paints":)" << report.spot_paints << R"(},"pages":[)";
    bool first = true;
    for (auto const &page : report.pages) {
        if (!first) out << ',';
        out << R"({"width_mm":)" << page.width_mm << R"(,"height_mm":)" << page.height_mm
            << R"(,"bleed":)" << page.bleed << R"(,"bleed_included":)" << page.bleed_included << '}';
        first = false;
    }
    out << R"(],"spot_inks_truncated":)" << (report.spot_inks_truncated || report.truncated)
        << R"(,"spot_inks":[)";
    first = true;
    for (auto const &ink : report.spot_inks) {
        if (!first) out << ',';
        out << R"({"name":)" << quote(ink.name) << R"(,"unplaced":)" << ink.unplaced << R"(,"pages":[)";
        for (std::size_t i = 0; i < ink.pages.size(); ++i) {
            if (i) out << ',';
            out << ink.pages[i];
        }
        out << "]}";
        first = false;
    }
    out << R"(],"findings":[)";
    auto names = [&](char const *key, std::vector<std::string> const &values) {
        if (values.empty()) return;
        out << ',' << quote(key) << ":[" << quote(values.front());
        for (std::size_t i = 1; i < values.size(); ++i) out << ',' << quote(values[i]);
        out << ']';
    };
    first = true;
    for (auto const &f : report.findings) {
        if (!first) out << ',';
        out << R"({"rule":)" << quote(identifier(f.rule)) << R"(,"severity":)" << quote(severity_name(f.severity))
            << R"(,"object":)" << quote(f.object) << R"(,"source":)" << quote(f.source)
            << R"(,"page":)" << f.page << R"(,"message":)" << quote(describe(f));
        if (f.value) {
            out << R"(,"measurement":{"low":)" << f.value->low << R"(,"high":)" << f.value->high
                << R"(,"limit":)" << f.value->limit << '}';
        }
        if (!f.requested_font.empty()) out << R"(,"requested_font":)" << quote(f.requested_font);
        if (!f.actual_font.empty()) out << R"(,"actual_font":)" << quote(f.actual_font);
        if (f.edge) out << R"(,"edge":)" << quote(edge_name(*f.edge));
        names("inks", f.inks);
        names("definitions", f.definitions);
        out << '}';
        first = false;
    }
    out << "]}";
    return out.str();
}
} // namespace Inkscape::Preflight

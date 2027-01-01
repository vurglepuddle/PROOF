// SPDX-License-Identifier: GPL-2.0-or-later
/** @file PROOF's PDF export options, shared by saving and the Export panel. */

#include "export-pdf-dialog.h"
#include "pdf-job-options-dialog.h"
#include "preset-name.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <giomm/file.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtk/gtk.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/cellrenderertext.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/dialog.h>
#include <gtkmm/droptarget.h>
#include <gtkmm/entry.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/frame.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/separator.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/stack.h>
#include <gtkmm/stylecontext.h>
#include <gtkmm/textview.h>
#include <sigc++/scoped_connection.h>

#include "desktop.h"
#include "extension/internal/pdfoutput/page-bleed.h"
#ifdef WITH_CAPYPDF
#include "extension/internal/pdfoutput/pdf-output.h"
#endif
#include "extension/internal/pdfoutput/trim-marks.h"
#include "extension/output.h"
#include "inkscape.h"
#include "preferences.h"
#include "ui/dialog-run.h"
#include "util/expression-evaluator.h"

namespace Inkscape::UI::Dialog {

namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
namespace PageBleed = Extension::Internal::PdfBuilder::PageBleed;

static bool has_flag(Extension::Output const &output, char const *option)
{
    try {
        output.get_param_bool(option);
        return true;
    } catch (Extension::Extension::param_not_exist const &) {
        return false;
    }
}

bool PdfExportSettings::can_embed_thumbnails(Extension::Output const &output)
{
    return has_flag(output, "embedThumbnails");
}

bool PdfExportSettings::offers_fast_web_view(Extension::Output const &output)
{
    return has_flag(output, "fastWebView");
}

// A writer that exposes the option can keep it in presets even when its helper is missing.
static bool fast_web_view_available(Extension::Output &output)
{
#ifdef WITH_CAPYPDF
    if (auto pdf = dynamic_cast<Extension::Internal::PdfOutput *>(output.get_imp())) {
        return pdf->fast_web_view_available();
    }
#endif
    return PdfExportSettings::offers_fast_web_view(output);
}

bool PdfExportSettings::can_add_colour_bar(Extension::Output const &output)
{
    return has_flag(output, "colourBars");
}

bool PdfExportSettings::can_add_page_information(Extension::Output const &output)
{
    return has_flag(output, "pageInformation");
}

bool PdfExportSettings::can_add_bleed_marks(Extension::Output const &output)
{
    return has_flag(output, "bleedMarks");
}

bool PdfExportSettings::can_choose_compression(Extension::Output const &output)
{
    return has_flag(output, "compressContent");
}

bool PdfExportSettings::can_predict_rgb(Extension::Output const &output)
{
    return has_flag(output, "predictRgbImages");
}

bool PdfExportSettings::can_keep_mono_png(Extension::Output const &output)
{
    return has_flag(output, "monoPng1Bit");
}

bool PdfExportSettings::can_keep_retained_gray_icc(Extension::Output const &output)
{
    return has_flag(output, "keepRetainedGrayIcc");
}

namespace {
// Also for grayscale, which has an option of its own with the same sizes.
bool known_rgb_size(std::string_view value)
{
    return value == "off" || std::ranges::any_of(RGB_SIZES, [=](auto size) { return size.ppi == value; });
}

bool offers_sizes(Extension::Output const &output, char const *option)
{
    if (!output.get_param_optiongroup(option, nullptr)) return false;
    return output.get_param_optiongroup_contains(option, "off") &&
           std::ranges::all_of(RGB_SIZES, [&](auto size) {
               return output.get_param_optiongroup_contains(option, size.ppi);
           });
}

// RGB and grayscale pictures each have an option of their own with these values.
constexpr char const *JPEG_QUALITIES[] = {"off", "95", "80", "60"};

bool known_jpeg_quality(std::string_view value)
{
    return std::ranges::any_of(JPEG_QUALITIES, [=](auto quality) { return quality == value; });
}

bool offers_jpeg(Extension::Output const &output, char const *option)
{
    if (!output.get_param_optiongroup(option, nullptr)) return false;
    return std::ranges::all_of(JPEG_QUALITIES, [&](auto quality) {
        return output.get_param_optiongroup_contains(option, quality);
    });
}

std::string read_jpeg_quality(Extension::Output const &output, char const *option)
{
    if (!offers_jpeg(output, option)) return "off";
    std::string const quality = output.get_param_optiongroup(option);
    return known_jpeg_quality(quality) ? quality : "off";
}

void write_jpeg_quality(Extension::Output &output, char const *option, std::string const &quality)
{
    if (offers_jpeg(output, option)) {
        output.set_param_optiongroup(option, known_jpeg_quality(quality) ? quality.c_str() : "off");
    }
}
} // namespace

bool PdfExportSettings::can_encode_jpeg(Extension::Output const &output)
{
    return offers_jpeg(output, "jpegRgb");
}

bool PdfExportSettings::can_encode_gray_jpeg(Extension::Output const &output)
{
    return offers_jpeg(output, "jpegGray");
}

bool PdfExportSettings::can_downsample_rgb(Extension::Output const &output)
{
    return offers_sizes(output, "downsampleRgb");
}

bool PdfExportSettings::can_downsample_gray(Extension::Output const &output)
{
    return offers_sizes(output, "downsampleGray");
}

PdfExportSettings PdfExportSettings::defaults(Extension::Output const &output)
{
    PdfExportSettings settings;
    if (!output.get_param_optiongroup_contains("PDFversion", settings.version.c_str())) settings.version = "PDF-2.0";
    return settings;
}

PdfExportSettings PdfExportSettings::load(Extension::Output const &output)
{
    PdfExportSettings settings;
    settings.version = output.get_param_optiongroup("PDFversion");
    if (!output.get_param_optiongroup_contains("PDFversion", settings.version.c_str())) {
        settings.version = defaults(output).version;
    }
    settings.text = output.get_param_optiongroup("textToPath");
    if (!output.get_param_optiongroup_contains("textToPath", settings.text.c_str())) settings.text = "embed";
    settings.strokes = output.get_param_bool("strokesToPath");
    settings.page_bleed = output.get_param_bool("usePageBleed", true);
    for (unsigned i = 0; i < PageBleed::KEYS.size(); ++i) {
        settings.custom_bleed[i] = PageBleed::points(output.get_param_float(PageBleed::KEYS[i], 0));
    }
    settings.trim_marks = output.get_param_bool("trimMarks", false);
    settings.bleed_marks = output.get_param_bool("bleedMarks", false);
    settings.trim_mark_offset = TrimMarks::offset(output.get_param_float("trimMarkOffset", TrimMarks::OFFSET));
    settings.trim_mark_weight = TrimMarks::weight(output.get_param_float("trimMarkWeight", TrimMarks::WEIGHT));
    settings.registration_marks = output.get_param_bool("registrationMarks", false);
    settings.colour_bar = output.get_param_bool("colourBars", false);
    settings.page_information = output.get_param_bool("pageInformation", false);
    settings.hyperlinks = output.get_param_bool("preserveHyperlinks", true);
    settings.layers = output.get_param_bool("preserveLayers", true);
    settings.thumbnails = output.get_param_bool("embedThumbnails", false);
    settings.fast_web_view = output.get_param_bool("fastWebView", false);
    settings.compress_content = output.get_param_bool("compressContent", true);
    settings.rgb_prediction = output.get_param_bool("predictRgbImages", false);
    settings.mono_png_1bit = output.get_param_bool("monoPng1Bit", false);
    settings.keep_retained_gray_icc = output.get_param_bool("keepRetainedGrayIcc", false);
    settings.jpeg_rgb = read_jpeg_quality(output, "jpegRgb");
    settings.jpeg_gray = read_jpeg_quality(output, "jpegGray");
    if (can_downsample_rgb(output)) {
        auto const size = output.get_param_optiongroup("downsampleRgb");
        if (known_rgb_size(size)) settings.downsample_rgb = size;
    }
    if (can_downsample_gray(output)) {
        auto const size = output.get_param_optiongroup("downsampleGray");
        if (known_rgb_size(size)) settings.downsample_gray = size;
    }
    settings.rasterize = output.get_param_bool("blurToBitmap");
    settings.resolution = std::clamp(output.get_param_int("resolution"), 1, 10000);
    return settings;
}

void PdfExportSettings::apply(Extension::Output &output) const
{
    output.set_param_optiongroup("PDFversion", version.c_str());
    output.set_param_optiongroup("textToPath", text.c_str());
    output.set_param_bool("strokesToPath", strokes);
    output.set_param_bool("usePageBleed", page_bleed);
    for (unsigned i = 0; i < PageBleed::KEYS.size(); ++i) {
        output.set_param_float(PageBleed::KEYS[i], PageBleed::points(custom_bleed[i]));
    }
    output.set_param_bool("trimMarks", trim_marks);
    if (can_add_bleed_marks(output)) output.set_param_bool("bleedMarks", bleed_marks);
    output.set_param_float("trimMarkOffset", TrimMarks::offset(trim_mark_offset));
    output.set_param_float("trimMarkWeight", TrimMarks::weight(trim_mark_weight));
    output.set_param_bool("registrationMarks", registration_marks);
    if (can_add_colour_bar(output)) output.set_param_bool("colourBars", colour_bar);
    if (can_add_page_information(output)) output.set_param_bool("pageInformation", page_information);
    output.set_param_bool("preserveHyperlinks", hyperlinks);
    output.set_param_bool("preserveLayers", layers);
    if (can_embed_thumbnails(output)) output.set_param_bool("embedThumbnails", thumbnails);
    if (offers_fast_web_view(output)) output.set_param_bool("fastWebView", fast_web_view);
    if (can_choose_compression(output)) output.set_param_bool("compressContent", compress_content);
    if (can_predict_rgb(output)) output.set_param_bool("predictRgbImages", rgb_prediction);
    if (can_keep_mono_png(output)) output.set_param_bool("monoPng1Bit", mono_png_1bit);
    if (can_keep_retained_gray_icc(output)) output.set_param_bool("keepRetainedGrayIcc", keep_retained_gray_icc);
    write_jpeg_quality(output, "jpegRgb", jpeg_rgb);
    write_jpeg_quality(output, "jpegGray", jpeg_gray);
    if (can_downsample_rgb(output)) {
        output.set_param_optiongroup("downsampleRgb", known_rgb_size(downsample_rgb) ? downsample_rgb.c_str() : "off");
    }
    if (can_downsample_gray(output)) {
        output.set_param_optiongroup("downsampleGray",
                                     known_rgb_size(downsample_gray) ? downsample_gray.c_str() : "off");
    }
    output.set_param_bool("blurToBitmap", rasterize);
    output.set_param_int("resolution", std::clamp(resolution, 1, 10000));
}

namespace {

/// What can differ from a preset. The bleed with its four sides is one choice, and so are the filter effects
/// with their resolution.
enum class PdfChange
{
    Text, Bleed, DownsampleRgb, JpegRgb, DownsampleGray, JpegGray, PredictRgb, MonoPng, GrayIcc, Effects, Strokes,
    TrimMarks, BleedMarks, Registration, ColourBar, PageInformation, MarkOffset, MarkWeight,
    Version, Hyperlinks, Layers, Thumbnails, FastWebView, CompressContent
};

/// Everything that gives another PDF than the preset, in the order Summary lists it. The Modified label and
/// that list both come from here, so they can't disagree.
std::vector<PdfChange> pdf_changes(PdfExportSettings const &current, PdfExportSettings const &preset)
{
    using enum PdfChange;
    std::vector<PdfChange> changes;
    auto compare = [&](PdfChange change, bool differs) {
        if (differs) changes.push_back(change);
    };
    // Two sizes are the same if the window shows them with the same two decimals. Stepping one up and
    // down again may not give back exactly the number it had.
    auto differ = [](double a, double b) { return std::abs(a - b) >= 0.005; };

    // Keep the standalone PDF choices for later. None of them affects a LaTeX overlay, so those stored with one
    // don't tell what its PDF is like either. If only one of the two is an overlay, the text differs anyway.
    bool const standalone = current.text != "LaTeX" && preset.text != "LaTeX";

    compare(Text, current.text != preset.text);
    if (standalone) {
        bool sides = false;
        for (unsigned i = 0; i < current.custom_bleed.size(); ++i) {
            sides |= differ(current.custom_bleed[i], preset.custom_bleed[i]);
        }
        compare(Bleed, current.page_bleed != preset.page_bleed || (!current.page_bleed && sides));
        compare(DownsampleRgb, current.downsample_rgb != preset.downsample_rgb);
        compare(JpegRgb, current.jpeg_rgb != preset.jpeg_rgb);
        compare(DownsampleGray, current.downsample_gray != preset.downsample_gray);
        compare(JpegGray, current.jpeg_gray != preset.jpeg_gray);
        compare(PredictRgb, current.rgb_prediction != preset.rgb_prediction);
        compare(MonoPng, current.mono_png_1bit != preset.mono_png_1bit);
        compare(GrayIcc, current.keep_retained_gray_icc != preset.keep_retained_gray_icc);
    }
    compare(Effects, current.rasterize != preset.rasterize ||
                     (current.rasterize && current.resolution != preset.resolution));
    compare(Strokes, current.strokes != preset.strokes);
    if (standalone) {
        compare(TrimMarks, current.trim_marks != preset.trim_marks);
        compare(BleedMarks, current.bleed_marks != preset.bleed_marks);
        compare(Registration, current.registration_marks != preset.registration_marks);
        compare(ColourBar, current.colour_bar != preset.colour_bar);
        compare(PageInformation, current.page_information != preset.page_information);
        // The sizes do nothing until there is a mark that uses them.
        bool const lines = current.trim_marks || current.bleed_marks;
        bool const any = lines || current.registration_marks || current.colour_bar || current.page_information;
        compare(MarkOffset, any && differ(current.trim_mark_offset, preset.trim_mark_offset));
        compare(MarkWeight, lines && differ(current.trim_mark_weight, preset.trim_mark_weight));
    }
    compare(Version, current.version != preset.version);
    compare(Hyperlinks, current.hyperlinks != preset.hyperlinks);
    compare(Layers, current.layers != preset.layers);
    if (standalone) {
        compare(Thumbnails, current.thumbnails != preset.thumbnails);
        compare(FastWebView, current.fast_web_view != preset.fast_web_view);
        compare(CompressContent, current.compress_content != preset.compress_content);
    }
    return changes;
}

} // namespace

bool PdfExportSettings::is_modified(PdfExportSettings const &preset) const
{
    return !pdf_changes(*this, preset).empty();
}

namespace {

// Each preset is a group in here, with its name as a value like the options. The options have the names of
// the writer's parameters.
constexpr char const *PRESETS = "/dialogs/export/pdf/presets";

// Everything that commit() stores in the group, besides the four sides of the bleed.
constexpr char const *PRESET_KEYS[] = {
    "name", "PDFversion", "textToPath", "strokesToPath", "usePageBleed", "trimMarks", "bleedMarks", "trimMarkOffset",
    "trimMarkWeight", "registrationMarks", "colourBars", "pageInformation", "preserveHyperlinks", "preserveLayers",
    "embedThumbnails", "fastWebView", "compressContent", "predictRgbImages", "downsampleRgb", "downsampleGray",
    "jpegRgb", "jpegGray", "monoPng1Bit", "keepRetainedGrayIcc", "blurToBitmap", "resolution"};

/// A group of the preferences as it is now, with its id. Values of the groups in it have a path as their key,
/// such as "name/id".
std::map<std::string, std::string> stored_record(Glib::ustring const &path)
{
    auto prefs = Preferences::get();
    std::map<std::string, std::string> record;
    for (auto const &entry : prefs->getAllEntries(path)) {
        record[entry.getEntryName().raw()] = entry.getString().raw();
    }
    for (auto const &group : prefs->getAllDirs(path)) {
        auto const id = group.raw().substr(path.bytes() + 1);
        if (id.find_first_not_of('/') == std::string::npos) continue; // It would lead back to this group.
        for (auto const &[key, value] : stored_record(group)) record[id + '/' + key] = value;
    }
    return record;
}

Glib::ustring record_name(std::map<std::string, std::string> const &record)
{
    auto const found = record.find("name");
    return found == record.end() ? Glib::ustring() : Glib::ustring(found->second);
}

using PresetName::trimmed;
using PresetName::name_key;

/// Whether a name can be used at all, whatever presets there are.
PdfPresets::NameCheck check_name(Glib::ustring const &text)
{
    using enum PdfPresets::NameCheck;
    if (!text.validate()) return Invalid;
    auto const name = trimmed(text);
    auto const key = name_key(name);
    if (key.empty()) return Empty;
    if (name.length() > PdfPresets::MAX_NAME) return TooLong;
    for (gunichar c : name) {
        auto const type = g_unichar_type(c);
        // XML has no way to write the last two. One of them would spoil the whole preferences file.
        if (type == G_UNICODE_CONTROL || type == G_UNICODE_LINE_SEPARATOR || type == G_UNICODE_PARAGRAPH_SEPARATOR ||
            c == 0xfffe || c == 0xffff) return Invalid;
    }
    // In English too, as a preset outlasts a change of language.
    for (auto const &factory : {Glib::ustring("[PROOF Default]"), Glib::ustring(_("[PROOF Default]"))}) {
        if (key == name_key(factory)) return Reserved;
    }
    for (auto const &mark : {Glib::ustring("(Modified)"), PdfPresets::modified_label("")}) {
        if (key.ends_with(name_key(mark))) return Reserved;
    }
    return Free;
}

/// The settings of a stored preset. There are none unless every option is there with a value the window
/// can show, since a guess would pass for what the user has saved. Only an option that came later than
/// the presets may be missing, and then it is what PDFs had before.
std::optional<PdfExportSettings> read_preset(std::map<std::string, std::string> const &record)
{
    PdfExportSettings settings;
    bool valid = true;
    auto raw = [&](char const *option) {
        auto const found = record.find(option);
        return found == record.end() ? std::string() : found->second;
    };
    auto choice = [&](char const *option, std::string &value, std::initializer_list<std::string_view> known) {
        value = raw(option);
        if (std::find(known.begin(), known.end(), value) == known.end()) valid = false;
    };
    auto flag = [&](char const *option, bool &value) {
        auto const text = raw(option);
        value = text == "1";
        if (!value && text != "0") valid = false;
    };
    auto number = [&](char const *option, auto &value) {
        auto const text = raw(option);
        auto const end = text.data() + text.size();
        auto const result = std::from_chars(text.data(), end, value);
        if (result.ec != std::errc{} || result.ptr != end) valid = false;
    };
    choice("PDFversion", settings.version, {"PDF-1.7", "PDF-2.0"});
    choice("textToPath", settings.text, {"embed", "paths", "LaTeX"});
    flag("strokesToPath", settings.strokes);
    flag("usePageBleed", settings.page_bleed);
    // Old presets have no sides. Once present, the four amounts form a single setting.
    if (std::ranges::any_of(PageBleed::KEYS, [&](auto key) { return record.contains(key); })) {
        for (unsigned i = 0; i < PageBleed::KEYS.size(); ++i) {
            auto &side = settings.custom_bleed[i];
            number(PageBleed::KEYS[i], side);
            if (side != PageBleed::points(side)) return {};
        }
    }
    flag("trimMarks", settings.trim_marks);
    if (record.contains("bleedMarks")) flag("bleedMarks", settings.bleed_marks);
    number("trimMarkOffset", settings.trim_mark_offset);
    number("trimMarkWeight", settings.trim_mark_weight);
    flag("registrationMarks", settings.registration_marks);
    if (record.contains("colourBars")) flag("colourBars", settings.colour_bar);
    if (record.contains("pageInformation")) flag("pageInformation", settings.page_information);
    flag("preserveHyperlinks", settings.hyperlinks);
    if (record.contains("preserveLayers")) flag("preserveLayers", settings.layers);
    if (record.contains("embedThumbnails")) flag("embedThumbnails", settings.thumbnails);
    if (record.contains("fastWebView")) flag("fastWebView", settings.fast_web_view);
    if (record.contains("compressContent")) flag("compressContent", settings.compress_content);
    if (record.contains("predictRgbImages")) flag("predictRgbImages", settings.rgb_prediction);
    if (record.contains("monoPng1Bit")) flag("monoPng1Bit", settings.mono_png_1bit);
    if (record.contains("keepRetainedGrayIcc")) flag("keepRetainedGrayIcc", settings.keep_retained_gray_icc);
    auto jpeg = [&](char const *option, std::string &quality) {
        if (record.contains(option)) quality = raw(option);
        if (!known_jpeg_quality(quality)) valid = false;
    };
    jpeg("jpegRgb", settings.jpeg_rgb);
    jpeg("jpegGray", settings.jpeg_gray);
    if (record.contains("downsampleRgb")) {
        settings.downsample_rgb = raw("downsampleRgb");
        if (!known_rgb_size(settings.downsample_rgb)) return {};
    }
    if (record.contains("downsampleGray")) {
        settings.downsample_gray = raw("downsampleGray");
        if (!known_rgb_size(settings.downsample_gray)) return {};
    }
    flag("blurToBitmap", settings.rasterize);
    number("resolution", settings.resolution);
    if (!valid || settings.trim_mark_offset != TrimMarks::offset(settings.trim_mark_offset) ||
        settings.trim_mark_weight != TrimMarks::weight(settings.trim_mark_weight) ||
        settings.resolution != std::clamp(settings.resolution, 1, 10000)) return {};
    return settings;
}

} // namespace

PdfPresets PdfPresets::load(Extension::Output const &output)
{
    PdfPresets presets;
    auto prefs = Preferences::get();
    for (auto const &path : prefs->getAllDirs(PRESETS)) {
        auto const record = stored_record(path);
        auto const name = record_name(record);
        if (check_name(name) != NameCheck::Free) continue;
        auto settings = read_preset(record);
        // A second preset with one name isn't listed either. If the first is removed or renamed, a new one
        // must not get the name, or it would be the one that isn't listed.
        if (!settings || presets.find(name)) {
            presets._unreadable.push_back(name_key(name));
            continue;
        }
        if (!output.get_param_optiongroup_contains("PDFversion", settings->version.c_str())) {
            settings->version = PdfExportSettings::defaults(output).version;
        }
        if (!PdfExportSettings::can_embed_thumbnails(output)) settings->thumbnails = false;
        if (!PdfExportSettings::offers_fast_web_view(output)) settings->fast_web_view = false;
        if (!PdfExportSettings::can_choose_compression(output)) settings->compress_content = true;
        if (!PdfExportSettings::can_predict_rgb(output)) settings->rgb_prediction = false;
        if (!PdfExportSettings::can_keep_mono_png(output)) settings->mono_png_1bit = false;
        if (!PdfExportSettings::can_keep_retained_gray_icc(output)) settings->keep_retained_gray_icc = false;
        if (!PdfExportSettings::can_downsample_rgb(output)) settings->downsample_rgb = "off";
        if (!PdfExportSettings::can_downsample_gray(output)) settings->downsample_gray = "off";
        if (!PdfExportSettings::can_encode_jpeg(output)) settings->jpeg_rgb = "off";
        if (!PdfExportSettings::can_encode_gray_jpeg(output)) settings->jpeg_gray = "off";
        if (!PdfExportSettings::can_add_colour_bar(output)) settings->colour_bar = false;
        if (!PdfExportSettings::can_add_page_information(output)) settings->page_information = false;
        if (!PdfExportSettings::can_add_bleed_marks(output)) settings->bleed_marks = false;
        presets._list.push_back({trimmed(name), *settings, path, false, false, record});
    }
    return presets;
}

Glib::ustring PdfPresets::modified_label(Glib::ustring const &name)
{
    return Glib::ustring::compose(_("%1 (Modified)"), name);
}

std::optional<std::size_t> PdfPresets::find(Glib::ustring const &name) const
{
    auto const key = name_key(name);
    for (std::size_t i = 0; i < _list.size(); ++i) {
        if (name_key(_list[i].name) == key) return i;
    }
    return {};
}

PdfPresets::NameCheck PdfPresets::check(Glib::ustring const &name) const
{
    auto const result = check_name(name);
    if (result != NameCheck::Free) return result;
    if (find(name)) return NameCheck::Exists;
    bool const unreadable = std::find(_unreadable.begin(), _unreadable.end(), name_key(name)) != _unreadable.end();
    return unreadable ? NameCheck::Unreadable : NameCheck::Free;
}

PdfPresets::NameCheck PdfPresets::check_rename(std::size_t index, Glib::ustring const &name) const
{
    auto const result = check(name);
    return result == NameCheck::Exists && find(name) == index ? NameCheck::Free : result;
}

std::optional<std::size_t> PdfPresets::stage(Glib::ustring const &name, PdfExportSettings const &settings,
                                             bool replace)
{
    auto const result = check(name);
    if (result != NameCheck::Free && !(replace && result == NameCheck::Exists)) return {};
    // Complete before the list changes, as the arguments may come from there.
    Preset preset{trimmed(name), settings, {}, true};
    for (auto &side : preset.settings.custom_bleed) side = PageBleed::points(side);
    preset.settings.trim_mark_offset = TrimMarks::offset(settings.trim_mark_offset);
    preset.settings.trim_mark_weight = TrimMarks::weight(settings.trim_mark_weight);
    preset.settings.resolution = std::clamp(settings.resolution, 1, 10000);
    if (auto const index = find(name)) {
        preset.path = _list[*index].path;
        preset.record = _list[*index].record;
        _list[*index] = std::move(preset);
        return index;
    }
    _list.push_back(std::move(preset));
    return _list.size() - 1;
}

bool PdfPresets::rename(std::size_t index, Glib::ustring const &name)
{
    if (index >= _list.size() || check_rename(index, name) != NameCheck::Free) return false;
    auto &preset = _list[index];
    preset.name = trimmed(name);
    // To the letter, as comparing the names themselves goes by the language's sorting.
    preset.renamed = !preset.staged && preset.name.raw() != trimmed(record_name(preset.record)).raw();
    return true;
}

bool PdfPresets::remove(std::size_t index)
{
    if (index >= _list.size()) return false;
    if (!_list[index].path.empty()) _removed.push_back(std::move(_list[index]));
    _list.erase(_list.begin() + index);
    return true;
}

bool PdfPresets::commit()
{
    // Accepting export options alone leaves the preset library untouched.
    if (_removed.empty() && std::ranges::none_of(_list, &Preset::changed)) return true;
    auto prefs = Preferences::get();
    // Read everything once. Nothing is written until all of the changes are known to fit.
    auto const used = prefs->getAllDirs(PRESETS);
    std::map<std::string, decltype(Preset::record)> others;
    for (auto const &path : used) others[path.raw()] = stored_record(path);
    // A changed preset has to be just as it was read. Its old name is then free, so two can swap theirs.
    auto const take = [&](Preset const &preset) {
        auto const found = others.find(preset.path.raw());
        if (found == others.end() || found->second != preset.record) return false;
        others.erase(found);
        return true;
    };
    for (auto const &preset : _removed) {
        if (!take(preset)) return false;
    }
    for (auto const &preset : _list) {
        if (preset.changed() && !preset.path.empty() && !take(preset)) return false;
    }
    std::set<std::string> names;
    for (auto const &[path, record] : others) {
        auto const name = record_name(record);
        if (check_name(name) == NameCheck::Free) names.insert(name_key(name));
    }
    for (auto const &preset : _list) {
        auto const key = name_key(preset.name);
        // One that keeps its name may share it with a preset that load() left out of the list.
        if (preset.changed() && key != name_key(record_name(preset.record)) && names.contains(key)) return false;
    }

    for (auto const &preset : std::exchange(_removed, {})) {
        // Only what is known here goes, value by value, as the preferences remember each one. The group stays
        // for the rest. Without a name it isn't listed, and its number never becomes another preset's.
        auto const clear = [&](char const *key) {
            if (!preset.record.contains(key)) return;
            auto const value = preset.path + '/' + key;
            // Preferences::remove() would take a group of the same name, and leave the value.
            if (preset.record.contains(std::string(key) + "/id")) {
                prefs->setString(value, "");
            } else {
                prefs->remove(value);
            }
        };
        for (auto key : PRESET_KEYS) clear(key);
        for (auto key : PageBleed::KEYS) clear(key);
    }
    unsigned number = 0;
    for (auto &preset : _list) {
        if (!preset.changed()) continue;
        if (preset.renamed) {
            prefs->setString(preset.path + "/name", preset.name);
            preset.renamed = false;
            preset.record = stored_record(preset.path);
            continue;
        }
        if (preset.path.empty()) {
            // Groups that couldn't be read count as used too.
            do {
                preset.path = std::string(PRESETS) + "/preset" + std::to_string(++number);
            } while (std::find(used.begin(), used.end(), preset.path) != used.end());
        }
        auto const key = [&](char const *option) { return preset.path + '/' + option; };
        auto const &settings = preset.settings;
        prefs->setString(key("name"), preset.name);
        prefs->setString(key("PDFversion"), settings.version);
        prefs->setString(key("textToPath"), settings.text);
        prefs->setBool(key("strokesToPath"), settings.strokes);
        prefs->setBool(key("usePageBleed"), settings.page_bleed);
        for (unsigned i = 0; i < PageBleed::KEYS.size(); ++i) {
            prefs->setDouble(key(PageBleed::KEYS[i]), settings.custom_bleed[i]);
        }
        prefs->setBool(key("trimMarks"), settings.trim_marks);
        prefs->setBool(key("bleedMarks"), settings.bleed_marks);
        prefs->setDouble(key("trimMarkOffset"), settings.trim_mark_offset);
        prefs->setDouble(key("trimMarkWeight"), settings.trim_mark_weight);
        prefs->setBool(key("registrationMarks"), settings.registration_marks);
        prefs->setBool(key("colourBars"), settings.colour_bar);
        prefs->setBool(key("pageInformation"), settings.page_information);
        prefs->setBool(key("preserveHyperlinks"), settings.hyperlinks);
        prefs->setBool(key("preserveLayers"), settings.layers);
        prefs->setBool(key("embedThumbnails"), settings.thumbnails);
        prefs->setBool(key("fastWebView"), settings.fast_web_view);
        prefs->setBool(key("compressContent"), settings.compress_content);
        prefs->setBool(key("predictRgbImages"), settings.rgb_prediction);
        prefs->setBool(key("monoPng1Bit"), settings.mono_png_1bit);
        prefs->setBool(key("keepRetainedGrayIcc"), settings.keep_retained_gray_icc);
        prefs->setString(key("downsampleRgb"), settings.downsample_rgb);
        prefs->setString(key("downsampleGray"), settings.downsample_gray);
        prefs->setString(key("jpegRgb"), settings.jpeg_rgb);
        prefs->setString(key("jpegGray"), settings.jpeg_gray);
        prefs->setBool(key("blurToBitmap"), settings.rasterize);
        prefs->setInt(key("resolution"), settings.resolution);
        preset.staged = false;
        preset.record = stored_record(preset.path);
    }
    return true;
}

namespace {

Gtk::Label *label(Glib::ustring const &text)
{
    auto widget = Gtk::make_managed<Gtk::Label>(text);
    widget->set_xalign(0);
    widget->set_wrap();
    return widget;
}

// A wheel scroll over a closed combo must not replace the preset or change what is exported.
// Keys don't come through here.
void guard_scroll(Gtk::ComboBoxText &combo)
{
    auto wheel = Gtk::EventControllerScroll::create();
    wheel->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
    wheel->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    // The open list is a child of the combo with a surface of its own. Leave the wheel to it there.
    gtk_event_controller_set_propagation_limit(GTK_EVENT_CONTROLLER(wheel->gobj()), GTK_LIMIT_SAME_NATIVE);
    wheel->signal_scroll().connect([](double, double) { return true; }, false);
    combo.add_controller(wheel);
}

Gtk::Box &group(Gtk::Box &page, Glib::ustring const &title)
{
    auto frame = Gtk::make_managed<Gtk::Frame>(title);
    auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    box->set_margin(10);
    frame->set_child(*box);
    page.append(*frame);
    return *box;
}

// Let the input method detach while the window still has a surface.
// In particular, returning from Save Preset can immediately focus a
// different numeric entry in the parent dialog.
void clear_focus_on_close(Gtk::Dialog &dialog)
{
    dialog.signal_response().connect([&dialog](int) { dialog.unset_focus(); }, false);
    dialog.signal_close_request().connect([&dialog] {
        dialog.unset_focus();
        return false;
    }, false);
}

/// What is wrong with a name that no preset can get, whatever it is for.
Glib::ustring name_problem(PdfPresets::NameCheck check)
{
    using enum PdfPresets::NameCheck;
    switch (check) {
        case TooLong:
            return Glib::ustring::compose(_("This name is too long. Use up to %1 characters."), PdfPresets::MAX_NAME);
        case Invalid:
            return _("A name can't have line breaks or control characters.");
        case Reserved:
            return _("[PROOF Default] and names that end in “(Modified)” are used by PROOF. Type another name.");
        case Unreadable:
            return _("A saved preset has this name but can't be read here. Type another name, so it isn't lost.");
        case Free:
        case Exists:
        case Empty:
            break;
    }
    return {};
}

/// Asks for the name of a preset. It says what is wrong with a name, and when a preset would be replaced.
class PresetNameDialog : public Gtk::Dialog
{
public:
    /// @arg accept - The button of the parent that stores the preset in the end.
    PresetNameDialog(Gtk::Window &parent, PdfPresets const &presets, Glib::ustring const &name,
                     Glib::ustring const &accept)
        : Gtk::Dialog(_("Save PDF Preset"), parent, true)
        , _presets(presets)
    {
        set_name("PdfPresetNameDialog");
        clear_focus_on_close(*this);
        set_resizable(false);
        auto content = get_content_area();
        content->set_margin(10);
        content->set_spacing(8);
        auto title = label(_("Preset _name:"));
        title->set_use_underline();
        title->set_mnemonic_widget(_name);
        content->append(*title);
        _name.set_name("PdfPresetName");
        content->append(_name);
        _message.set_name("PdfPresetMessage");
        auto note = label(Glib::ustring::compose(_("The preset is kept when you choose %1."), accept));
        for (auto text : {&_message, note}) {
            text->set_xalign(0);
            text->set_wrap();
            text->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            text->set_width_chars(46);
            text->set_max_width_chars(46);
            content->append(*text);
        }
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_name.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _message.gobj(), nullptr, -1);

        auto buttons = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        buttons->set_halign(Gtk::Align::END);
        auto cancel = Gtk::make_managed<Gtk::Button>(_("Cancel"));
        _accept.set_name("PdfPresetAccept");
        cancel->set_name("PdfPresetCancel");
        for (auto button : {&_accept, cancel}) {
            button->set_size_request(90, -1);
            button->add_css_class("dialog-cmd-button");
            buttons->append(*button);
        }
        content->append(*buttons);

        _name.signal_changed().connect(sigc::mem_fun(*this, &PresetNameDialog::update));
        _name.signal_activate().connect([this] {
            // Enter saves a new name. It only goes to the button if that would replace a preset.
            if (_check == PdfPresets::NameCheck::Free) {
                response(Gtk::ResponseType::OK);
            } else if (replaces()) {
                _accept.grab_focus();
            }
        });
        _accept.signal_clicked().connect([this] { response(Gtk::ResponseType::OK); });
        cancel->signal_clicked().connect([this] { response(Gtk::ResponseType::CANCEL); });
        _name.set_text(name);
        update();
        _name.grab_focus();
        _name.select_region(0, -1);
    }

    Glib::ustring name() const { return _name.get_text(); }
    /// Whether the user was told that the name exists, and the button said Replace.
    bool replaces() const { return _check == PdfPresets::NameCheck::Exists; }

private:
    void update()
    {
        using enum PdfPresets::NameCheck;
        _check = _presets.check(name());
        _accept.set_sensitive(_check == Free || _check == Exists);
        _accept.set_label(_check == Exists ? _("_Replace") : _("_Save"));
        Glib::ustring text;
        if (_check == Exists) {
            text = Glib::ustring::compose(
                _("“%1” already exists. Choose Replace to put the current settings in it, or type another name."),
                _presets.list()[*_presets.find(name())].name);
        } else if (_check == Empty) {
            text = _("Type a name for these settings.");
        } else {
            text = name_problem(_check);
        }
        _message.set_text(text);
    }

    PdfPresets const &_presets;
    PdfPresets::NameCheck _check = PdfPresets::NameCheck::Empty;
    Gtk::Entry _name;
    Gtk::Label _message;
    Gtk::Button _accept{_("_Save"), true};
};

/// Fill a small window for managing presets: text that wraps instead of making it wider, and the buttons.
void finish_window(Gtk::Dialog &dialog, std::initializer_list<Gtk::Label *> texts, Gtk::Button &accept,
                   Gtk::Button &cancel)
{
    clear_focus_on_close(dialog);
    dialog.set_resizable(false);
    auto content = dialog.get_content_area();
    content->set_margin(10);
    content->set_spacing(8);
    for (auto text : texts) {
        text->set_xalign(0);
        text->set_wrap();
        text->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        text->set_width_chars(46);
        text->set_max_width_chars(46);
        content->append(*text);
    }
    auto buttons = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
    buttons->set_halign(Gtk::Align::END);
    for (auto button : {&accept, &cancel}) {
        button->set_size_request(90, -1);
        button->add_css_class("dialog-cmd-button");
        buttons->append(*button);
    }
    content->append(*buttons);
    accept.signal_clicked().connect([&dialog] { dialog.response(Gtk::ResponseType::OK); });
    cancel.signal_clicked().connect([&dialog] { dialog.response(Gtk::ResponseType::CANCEL); });
}

/// Renames one of the user's presets, or tells which one to remove. It has a list of its own, without the
/// factory preset, because choosing a preset in the window below would replace the settings there.
class ManagePresetsDialog : public Gtk::Dialog
{
public:
    /// The response for Remove…, after which the user still has to confirm it.
    static constexpr auto REMOVE = Gtk::ResponseType::REJECT;

    /// @arg index - The preset to begin with. There has to be one.
    /// @arg accept - The button of the parent that stores the change in the end.
    ManagePresetsDialog(Gtk::Window &parent, PdfPresets const &presets, std::size_t index, Glib::ustring const &accept)
        : Gtk::Dialog(_("Manage PDF Presets"), parent, true)
        , _presets(presets)
    {
        set_name("PdfManagePresetsDialog");
        auto grid = Gtk::make_managed<Gtk::Grid>();
        grid->set_column_spacing(8);
        grid->set_row_spacing(8);
        get_content_area()->append(*grid);
        auto add = [&](Glib::ustring const &caption, Gtk::Widget &widget, int row) {
            auto title = label(caption);
            title->set_use_underline();
            title->set_mnemonic_widget(widget);
            widget.set_hexpand();
            grid->attach(*title, 0, row);
            grid->attach(widget, 1, row);
        };
        _preset.set_name("PdfManagedPreset");
        for (auto const &preset : _presets.list()) _preset.append(preset.name);
        // The window is as wide as its contents ask for. A long name must not decide that.
        if (auto cell = dynamic_cast<Gtk::CellRendererText *>(_preset.get_first_cell())) {
            cell->property_ellipsize() = Pango::EllipsizeMode::MIDDLE;
            cell->property_max_width_chars() = 24;
        }
        guard_scroll(_preset);
        add(_("_Preset:"), _preset, 0);
        auto remove = Gtk::make_managed<Gtk::Button>(_("Re_move…"), true);
        remove->set_name("PdfRemovePreset");
        grid->attach(*remove, 2, 0);
        _name.set_name("PdfManagedName");
        add(_("_Name:"), _name, 1);
        _message.set_name("PdfManageMessage");
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_name.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _message.gobj(), nullptr, -1);
        _rename.set_name("PdfRenamePreset");
        auto cancel = Gtk::make_managed<Gtk::Button>(_("Cancel"));
        cancel->set_name("PdfManageCancel");
        finish_window(*this, {&_message, label(Glib::ustring::compose(
            _("The current settings stay as they are. Changes to presets are kept when you choose %1."), accept))},
            _rename, *cancel);

        remove->signal_clicked().connect([this] { response(REMOVE); });
        _preset.signal_changed().connect(sigc::mem_fun(*this, &ManagePresetsDialog::choose));
        _name.signal_changed().connect(sigc::mem_fun(*this, &ManagePresetsDialog::update));
        _name.signal_activate().connect([this] {
            if (_rename.get_sensitive()) response(Gtk::ResponseType::OK);
        });
        _preset.set_active(int(index));
        // Say first which preset it is about.
        _preset.grab_focus();
    }

    std::size_t index() const { return _preset.get_active_row_number(); }
    Glib::ustring name() const { return _name.get_text(); }

private:
    void choose()
    {
        auto const &current = _presets.list()[index()].name;
        _preset.set_tooltip_text(current);
        _name.set_text(current);
        update();
    }

    void update()
    {
        using enum PdfPresets::NameCheck;
        auto const check = _presets.check_rename(index(), name());
        bool const same = check == Free && trimmed(name()).raw() == _presets.list()[index()].name.raw();
        _rename.set_sensitive(check == Free && !same);
        Glib::ustring text;
        if (same || check == Empty) {
            text = _("Type a new name to rename this preset.");
        } else if (check == Exists) {
            text = Glib::ustring::compose(_("“%1” already exists. Type another name."),
                                          _presets.list()[*_presets.find(name())].name);
        } else {
            text = name_problem(check);
        }
        _message.set_text(text);
    }

    PdfPresets const &_presets;
    Gtk::ComboBoxText _preset;
    Gtk::Entry _name;
    Gtk::Label _message;
    Gtk::Button _rename{_("_Rename"), true};
};

/// Ask before a preset is removed. Cancel has the focus, so Enter alone keeps it.
bool confirm_removal(Gtk::Window &parent, Glib::ustring const &name, Glib::ustring const &accept)
{
    Gtk::Dialog dialog(_("Remove PDF Preset"), parent, true);
    dialog.set_name("PdfRemovePresetDialog");
    auto text = label(Glib::ustring::compose(
        _("Remove the preset “%1” from the list? The current settings stay as they are."), name));
    text->set_name("PdfRemoveMessage");
    auto note = label(Glib::ustring::compose(_("The preset is deleted when you choose %1."), accept));
    Gtk::Button remove(_("_Remove Preset"), true), cancel(_("Cancel"));
    remove.set_name("PdfRemoveAccept");
    cancel.set_name("PdfRemoveCancel");
    finish_window(dialog, {text, note}, remove, cancel);
    for (auto button : {&remove, &cancel}) {
        gtk_accessible_update_relation(GTK_ACCESSIBLE(button->gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       text->gobj(), nullptr, -1);
    }
    cancel.grab_focus();
    return UI::dialog_run(dialog) == Gtk::ResponseType::OK;
}

// Gtk can update the adjustment on focus loss, before Save is clicked.
// Keep an unfinished number visible for correction and the previous value
// in the adjustment, including when a checkbox hides the field.
class PdfNumber : public Gtk::SpinButton
{
public:
    enum class Kind { Length, Resolution };

    explicit PdfNumber(Kind kind = Kind::Length)
        : _kind(kind)
    {
        set_update_policy(UpdatePolicy::IF_VALID);
        set_tooltip_text(kind == Kind::Length
            ? _("Enter points, a length such as 3 mm or 1/8 in, or a calculation such as 3 mm + 2 pt.")
            : _("Enter a whole resolution in ppi or a calculation such as 150 * 2."));
        signal_input().connect([this](double &value) {
            _unfinished = !read(value);
            return _unfinished ? GTK_INPUT_ERROR : 1;
        }, false);
        signal_output().connect([this] { return std::exchange(_unfinished, false); }, false);
    }

    bool read(double &value) const
    {
        static auto const ppi = Util::Unit::create("ppi");
        auto const unit = _kind == Kind::Length ? Util::UnitTable::get().getUnit("pt") : ppi.get();
        auto const parsed = Util::ExpressionEvaluator::evaluateInput(get_text().raw(), *unit);
        if (!parsed) return false;
        double low, high;
        get_range(low, high);
        // An exact 2 in can convert to slightly more than the 144 pt
        // maximum. Allow only round-off at the limits, before rounding
        // distances to the hundredths shown by these controls.
        auto const tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(1., std::abs(*parsed));
        if (*parsed < low - tolerance || *parsed > high + tolerance) return false;
        auto const bounded = std::clamp(*parsed, low, high);
        if (_kind == Kind::Resolution) {
            value = std::round(bounded);
            return std::abs(value - bounded) <= tolerance;
        }
        value = std::round(bounded * 100) / 100;
        return value != 0 || *parsed == 0;
    }

private:
    Kind const _kind;
    bool _unfinished = false;
};

/// The name of an option and what these settings choose for it, in the words of the window.
std::pair<Glib::ustring, Glib::ustring> describe_option(PdfChange option, PdfExportSettings const &settings)
{
    using enum PdfChange;
    using Description = std::pair<Glib::ustring, Glib::ustring>;
    auto flag = [](char const *name, bool on) { return Description(name, on ? _("On") : _("Off")); };
    auto points = [](char const *name, double size) {
        return Description(name, Glib::ustring::compose(_("%1 pt"), size));
    };
    auto reduction = [](char const *name, std::string const &ppi) {
        Glib::ustring value = _("Off");
        for (auto const &size : RGB_SIZES) {
            if (ppi == size.ppi) value = Glib::ustring::compose(_("%1 ppi (above %2 ppi)"), size.ppi, size.above);
        }
        return Description(name, value);
    };
    auto jpeg = [](char const *name, std::string const &quality) {
        return Description(name, quality == "95" ? _("High (95)") : quality == "80" ? _("Medium (80)")
                                 : quality == "60" ? _("Low (60)") : _("Off"));
    };
    switch (option) {
        case Text:
            return Description(_("Text"), settings.text == "LaTeX" ? _("Omit text, write a LaTeX file")
                                          : settings.text == "paths" ? _("Convert to outlines") : _("Embed fonts"));
        case Bleed: {
            auto const &[top, right, bottom, left] = settings.custom_bleed;
            Glib::ustring value;
            if (settings.page_bleed) {
                value = _("Document bleed");
            } else if (settings.trim_only()) {
                value = _("None, stops at the trim edge");
            } else if (top == right && right == bottom && bottom == left) {
                value = Glib::ustring::compose(_("%1 pt on all sides"), top);
            } else {
                value = Glib::ustring::compose(_("Top %1 pt, right %2 pt, bottom %3 pt, left %4 pt"),
                                               top, right, bottom, left);
            }
            return Description(_("Bleed"), value);
        }
        case DownsampleRgb: return reduction(_("Downsample RGB PNGs"), settings.downsample_rgb);
        case JpegRgb: return jpeg(_("JPEG quality for RGB PNGs"), settings.jpeg_rgb);
        case DownsampleGray: return reduction(_("Downsample grayscale PNGs"), settings.downsample_gray);
        case JpegGray: return jpeg(_("JPEG quality for grayscale PNGs"), settings.jpeg_gray);
        case PredictRgb: return flag(_("Optimize RGB pictures without losing detail"), settings.rgb_prediction);
        case MonoPng: return flag(_("Keep monochrome PNGs at 1 bit"), settings.mono_png_1bit);
        case GrayIcc:
            return flag(_("Keep grayscale ICC profiles from PDF pictures"), settings.keep_retained_gray_icc);
        case Effects:
            return Description(_("Filter effects"), settings.rasterize
                ? Glib::ustring::compose(_("Rasterize at %1 ppi"), settings.resolution)
                : Glib::ustring(_("Not rasterized")));
        case Strokes: return flag(_("Convert strokes to outlines"), settings.strokes);
        case TrimMarks: return flag(_("Trim marks"), settings.trim_marks);
        case BleedMarks: return flag(_("Bleed marks"), settings.bleed_marks);
        case Registration: return flag(_("Registration marks"), settings.registration_marks);
        case ColourBar: return flag(_("CMYK colour bar"), settings.colour_bar);
        case PageInformation: return flag(_("Page information"), settings.page_information);
        case MarkOffset: return points(_("Mark offset"), settings.trim_mark_offset);
        case MarkWeight: return points(_("Mark weight"), settings.trim_mark_weight);
        case Version:
            return Description(_("Compatibility"),
                               settings.version == "PDF-1.7" ? _("Acrobat 8 (PDF 1.7)") : _("PDF 2.0"));
        case Hyperlinks: return flag(_("Preserve hyperlinks"), settings.hyperlinks);
        case Layers: return flag(_("Preserve visible layers"), settings.layers);
        case Thumbnails: return flag(_("Embed page thumbnails"), settings.thumbnails);
        case FastWebView: return flag(_("Optimize for Fast Web View"), settings.fast_web_view);
        case CompressContent: return flag(_("Compress text and line art"), settings.compress_content);
    }
    return {};
}

/// A line for each change, with the current choice and the one in the preset.
Glib::ustring describe_changes(std::vector<PdfChange> const &changes, PdfExportSettings const &current,
                               PdfExportSettings const &preset)
{
    Glib::ustring text;
    for (auto change : changes) {
        auto const now = describe_option(change, current);
        if (!text.empty()) text += "\n";
        text += Glib::ustring::compose(_("%1: %2. Preset: %3."), now.first, now.second,
                                       describe_option(change, preset).second);
    }
    if ((current.text == "LaTeX") != (preset.text == "LaTeX")) {
        // Don't let a short list pass for the same bleed and marks.
        text += "\n";
        text += _("With LaTeX text, the PDF uses the document bleed and has no printer’s marks. "
                  "Options that LaTeX text leaves out are not compared.");
    }
    return text;
}

struct IntentGuidance {
    Glib::ustring summary;
    Glib::ustring detail;
    bool warning = false;
};

// Snapshot this drawing once. Changing a preset cannot change its press.
IntentGuidance intent_guidance([[maybe_unused]] SPDocument *document)
{
#ifdef WITH_CAPYPDF
    if (document) {
        using Writer = Extension::Internal::PdfOutput;
        using Kind = Writer::OutputIntent::Kind;
        auto const intent = Writer::output_intent(*document);
        switch (intent.kind) {
            case Kind::RGB:
                return {_("RGB document. No CMYK output intent."),
                        _("This PDF writer includes a press profile only for a CMYK document.")};
            case Kind::NoPress:
                return {_("CMYK document. No output intent."),
                        _("This document has no usable CMYK print profile. To assign one, open Document Properties "
                          "and choose Color, then Document Color."), true};
            case Kind::Unsupported:
                return {_("This PDF writer cannot embed the assigned CMYK print profile."),
                        _("Saving with the current profile requires a PDF writer that supports output intents."), true};
            case Kind::Press: {
                // Only the ICC description is for display. Keep path-like
                // metadata and embedded line breaks out of the summary.
                auto const &name = intent.name;
                bool const show = name.size() <= 256 && g_utf8_validate(name.c_str(), -1, nullptr) &&
                                  name.find_first_of("/\\\r\n") == std::string::npos;
                return {show ? Glib::ustring::compose(_("CMYK output intent with %1"), name)
                             : Glib::ustring(_("CMYK output intent with the assigned print profile")),
                        _("The PDF embeds the assigned profile to identify the intended printing conditions. "
                          "Individual colors and pictures can still use other profiles.")};
            }
        }
    }
#endif
    return {_("Output intent depends on the document."),
            _("Check the document mode and assigned print profile in Document Properties under Color.")};
}

class ExportPdfDialog : public Gtk::Dialog
{
public:
    ExportPdfDialog(Extension::Output &output, bool settings, bool offer_view, SPDocument *document)
        : Gtk::Dialog(_("Export PDF"), true)
        , _settings(PdfExportSettings::load(output))
        , _defaults(PdfExportSettings::defaults(output))
        , _presets(PdfPresets::load(output))
        , _intent(intent_guidance(document))
        , _accept(settings ? _("OK") : _("Save PDF"))
        , _can_embed_thumbnails(PdfExportSettings::can_embed_thumbnails(output))
        , _offers_fast_web_view(PdfExportSettings::offers_fast_web_view(output))
        , _fast_web_view_available(_offers_fast_web_view && fast_web_view_available(output))
        , _can_choose_compression(PdfExportSettings::can_choose_compression(output))
        , _can_predict_rgb(PdfExportSettings::can_predict_rgb(output))
        , _can_keep_mono_png(PdfExportSettings::can_keep_mono_png(output))
        , _can_keep_retained_gray_icc(PdfExportSettings::can_keep_retained_gray_icc(output))
        , _can_downsample_rgb(PdfExportSettings::can_downsample_rgb(output))
        , _can_downsample_gray(PdfExportSettings::can_downsample_gray(output))
        , _can_encode_jpeg(PdfExportSettings::can_encode_jpeg(output))
        , _can_encode_gray_jpeg(PdfExportSettings::can_encode_gray_jpeg(output))
        , _can_add_colour_bar(PdfExportSettings::can_add_colour_bar(output))
        , _can_add_page_information(PdfExportSettings::can_add_page_information(output))
        , _can_add_bleed_marks(PdfExportSettings::can_add_bleed_marks(output))
    {
        set_name("ExportPdfDialog");
        clear_focus_on_close(*this);
        _css = Gtk::CssProvider::create();
        _css->load_from_data("#ExportPdfDialog, #ExportPdfDialog *, #PdfPresetNameDialog, #PdfPresetNameDialog *, "
                             "#PdfManagePresetsDialog, #PdfManagePresetsDialog *, "
                             "#PdfRemovePresetDialog, #PdfRemovePresetDialog * { border-radius: 0; }");
        Gtk::StyleContext::add_provider_for_display(get_display(), _css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        // Keep a consistent minimum for the section list, including
        // the larger Windows button metrics once the dialog is mapped.
        set_size_request(-1, 440);
        set_default_size(665, 563);
        if (auto desktop = SP_ACTIVE_DESKTOP) desktop->setWindowTransient(*this);

        auto content = get_content_area();
        content->set_margin(10);
        content->set_spacing(10);
        auto top = Gtk::make_managed<Gtk::Grid>();
        top->set_column_spacing(8);
        top->set_row_spacing(10);
        content->append(*top);
        _preset.set_name("PdfPreset");
        if (has_flag(output, "trimMarks") && has_flag(output, "usePageBleed")) {
            auto print = _defaults;
            print.trim_marks = true;
            _builtins.push_back({"print-trim", _("[Print with trim marks]"), print,
                                 _("Adds trim marks and includes each page's document bleed, if set.")});
        }
        if (_can_downsample_rgb && _can_downsample_gray) {
            auto preview = _defaults;
            preview.downsample_rgb = preview.downsample_gray = "150";
            _builtins.push_back({"small-preview", _("[Small preview]"), preview,
                                 _("Reduces eligible RGB and grayscale PNGs above 225 ppi to 150 ppi. "
                                   "This discards detail. No JPEG compression is added.")});
        }
        list_presets();
        _preset.set_active(0);
        _preset.set_hexpand();
        // A long name loses its middle, because the end may say that it's modified.
        if (auto cell = dynamic_cast<Gtk::CellRendererText *>(_preset.get_first_cell())) {
            cell->property_ellipsize() = Pango::EllipsizeMode::MIDDLE;
        }
        guard_scroll(_preset);
        auto preset_label = label(_("PDF _Preset:"));
        preset_label->set_use_underline();
        preset_label->set_mnemonic_widget(_preset);
        auto save_as = Gtk::make_managed<Gtk::Button>(_("_Save Preset…"), true);
        save_as->set_name("PdfSavePreset");
        save_as->set_tooltip_text(Glib::ustring::compose(
            _("Save the current settings as a preset. It is kept when you choose %1."), _accept));
        save_as->signal_clicked().connect(sigc::mem_fun(*this, &ExportPdfDialog::save_preset));
        auto preset_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        preset_row->append(_preset);
        auto copy_from = Gtk::make_managed<Gtk::Button>(_("Copy from _File…"), true);
        copy_from->set_name("PdfCopyJobOptions");
        copy_from->set_tooltip_text(_("Choose or drop one local .joboptions file here. Review its settings before applying them."));
        copy_from->signal_clicked().connect([this] {
            if (!_review_drop.connected()) copy_settings();
        });
        auto drop = Gtk::DropTarget::create(GDK_TYPE_FILE_LIST, Gdk::DragAction::COPY);
        drop->signal_drop().connect(sigc::mem_fun(*this, &ExportPdfDialog::drop_settings), false);
        copy_from->add_controller(drop);
        preset_row->append(*copy_from);
        preset_row->append(*save_as);
        _manage.set_name("PdfManagePresets");
        _manage.signal_clicked().connect(sigc::mem_fun(*this, &ExportPdfDialog::manage_presets));
        preset_row->append(_manage);
        auto standard = Gtk::make_managed<Gtk::ComboBoxText>();
        standard->append(_("None"));
        standard->set_active(0);
        standard->set_sensitive(false);
        standard->set_hexpand();
        top->attach(*preset_label, 0, 0);
        top->attach(*preset_row, 1, 0, 3, 1);
        top->attach(*label(_("Standard:")), 0, 1);
        top->attach(*standard, 1, 1);
        top->attach(*label(_("Compatibility:")), 2, 1);
        top->attach(_compatibility, 3, 1);
        _compatibility.set_name("PdfCompatibility");
        if (output.get_param_optiongroup_contains("PDFversion", "PDF-1.7")) {
            _compatibility.append("PDF-1.7", _("Acrobat 8 (PDF 1.7)"));
        }
        _compatibility.append("PDF-2.0", _("PDF 2.0"));
        guard_scroll(_compatibility);

        auto body = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
        body->set_vexpand();
        content->append(*body);
        auto sidebar = Gtk::make_managed<Gtk::Frame>();
        sidebar->set_child(_sections);
        sidebar->set_size_request(105, -1);
        body->append(*sidebar);
        _pages.set_hexpand();
        body->append(_pages);
        _sections.set_name("PdfSections");
        _sections.set_selection_mode(Gtk::SelectionMode::SINGLE);
        _sections.set_activate_on_single_click();

        std::array<Glib::ustring, 7> const titles = {
            _("General"), _("Compression"), _("Marks and Bleeds"), _("Output"),
            _("Advanced"), _("Security"), _("Summary")
        };
        std::array<Gtk::Box *, 7> pages;
        for (unsigned i = 0; i < titles.size(); ++i) {
            auto name = label(titles[i]);
            name->set_margin(4);
            _sections.append(*name);
            if (i == 6) _summary_title = name;
            auto page = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
            page->append(*label(titles[i]));
            page->append(*Gtk::make_managed<Gtk::Separator>());
            // Keep the buttons in place when a warning, a longer
            // translation or a larger system font makes a section grow.
            auto scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
            scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
            scroll->set_child(*page);
            _pages.add(*scroll, std::to_string(i));
            pages[i] = page;
        }

        auto description = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        auto description_label = label(_("Description:"));
        description_label->set_valign(Gtk::Align::START);
        description->append(*description_label);
        auto scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
        scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
        scroll->set_has_frame();
        scroll->set_min_content_height(95);
        scroll->set_hexpand();
        _description.set_name("PdfPresetDescription");
        _description.set_editable(false);
        _description.set_cursor_visible(false);
        _description.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
        _description.set_margin(6);
        scroll->set_child(_description);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_preset.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _description.gobj(), nullptr, -1);
        description->append(*scroll);
        pages[0]->append(*description);
        _trim_warning.set_name("PdfTrimWarning");
        auto reminder = label(_("This PDF will stop at the trim edge. Did you mean to leave out the document bleed?"));
        reminder->set_hexpand();
        _trim_warning.append(*reminder);
        auto include = Gtk::make_managed<Gtk::Button>(_("Include _bleed"), true);
        include->set_name("PdfIncludeBleed");
        include->set_valign(Gtk::Align::CENTER);
        include->signal_clicked().connect([this] {
            _sections.get_row_at_index(0)->grab_focus();
            _bleed.set_active(true);
        });
        _trim_warning.append(*include);
        pages[0]->append(_trim_warning);
        auto &options = group(*pages[0], _("Options"));
        _hyperlinks.set_name("PdfPreserveHyperlinks");
        _hyperlinks.set_label(_("Preserve _hyperlinks"));
        _hyperlinks.set_use_underline();
        _layers.set_name("PdfPreserveLayers");
        _layers.set_label(_("Preserve visible _layers"));
        _layers.set_use_underline();
        _layers.set_tooltip_text(Glib::ustring(_("Show switches for named, visible layers in PDF viewers. "
                                                "This drawing’s hidden layers are omitted.")) + "\n" +
                                 _("Linked PDFs can still contain hidden artwork even with switches off. "
                                   "Remove sensitive content from the linked files before sharing."));
        // Side by side like the marks, so the page needs no more height.
        auto kept = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 18);
        kept->append(_hyperlinks);
        kept->append(_layers);
        options.append(*kept);
        if (offer_view) {
            _view.set_name("PdfViewAfterSaving");
            _view.set_label(_("_View PDF after Saving"));
            _view.set_use_underline();
            _view.set_tooltip_text(_("Open this PDF in the system viewer after a successful save. "
                                     "This choice applies only to this save."));
            options.append(_view);
        }
        _thumbnails.set_name("PdfEmbedThumbnails");
        _thumbnails.set_label(_("_Embed page thumbnails"));
        _thumbnails.set_use_underline();
        _thumbnails.set_tooltip_text(_("Adds a small picture of each page for PDF viewers that show them. Many viewers draw "
                                       "their own. Exporting takes a little longer, and the pages themselves stay the same."));
        options.append(_thumbnails);
        // Takes the place of the box, so that nothing looks chosen that the PDF won't have.
        _thumbnails_detail.set_name("PdfThumbnailsDetail");
        _thumbnails_detail.set_text(_("A PDF with a LaTeX text overlay has no page thumbnails."));
        _thumbnails_detail.set_xalign(0);
        _thumbnails_detail.set_wrap();
        options.append(_thumbnails_detail);
        _fast_web_view.set_name("PdfFastWebView");
        _fast_web_view.set_label(_("Optimize for Fast _Web View"));
        _fast_web_view.set_use_underline();
        _fast_web_view.set_tooltip_text(_("Arrange the PDF so a web viewer can show the first page before "
                                         "the whole file has downloaded."));
        options.append(_fast_web_view);
        _fast_web_detail.set_name("PdfFastWebDetail");
        _fast_web_detail.set_xalign(0);
        _fast_web_detail.set_wrap();
        options.append(_fast_web_detail);
        if (_offers_fast_web_view && !_fast_web_view_available) {
            gtk_accessible_update_relation(GTK_ACCESSIBLE(_fast_web_view.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                           _fast_web_detail.gobj(), nullptr, -1);
        }
        options.append(*label(_("Editing capabilities will come in a later version.")));
        _compress_content.set_name("PdfCompressContent");
        _compress_content.set_label(_("Co_mpress text and line art"));
        _compress_content.set_use_underline();
        _compress_content.set_tooltip_text(_("Reduce the PDF size without losing detail."));
        pages[1]->append(_compress_content);
        _compression_detail.set_xalign(0);
        _compression_detail.set_wrap();
        pages[1]->append(_compression_detail);
        _rgb_prediction.set_name("PdfRgbPrediction");
        _rgb_prediction.set_label(_("_Optimize RGB pictures without losing detail"));
        _rgb_prediction.set_use_underline();
        _rgb_prediction.set_tooltip_text(_("Try a second lossless compression method and keep the smaller result. "
                                           "This option alone does not change picture resolution."));
        pages[1]->append(_rgb_prediction);
        _rgb_detail.set_name("PdfRgbDetail");
        _rgb_detail.set_xalign(0);
        _rgb_detail.set_wrap();
        _rgb_detail.set_text(_("Only opaque 8-bit RGB pictures without a color profile qualify. "
                               "This option skips JPEGs, pictures with transparency, grayscale, CMYK and 16-bit pictures."));
        pages[1]->append(_rgb_detail);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_rgb_prediction.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _rgb_detail.gobj(), nullptr, -1);
        _mono_png_1bit.set_name("PdfMonoPng1Bit");
        _mono_png_1bit.set_label(_("_Keep monochrome PNGs at 1 bit"));
        _mono_png_1bit.set_use_underline();
        pages[1]->append(_mono_png_1bit);
        _mono_detail.set_name("PdfMonoPngDetail");
        _mono_detail.set_xalign(0);
        _mono_detail.set_wrap();
        _mono_detail.set_text(_("Off uses standard PNG handling. On keeps the original pixel dimensions with lossless "
                                "Flate compression. Only directly placed, opaque 1-bit grayscale PNGs without color "
                                "tags, masks or interlacing qualify. Skips pixelated rendering and retained inks."));
        _mono_png_1bit.set_tooltip_text(_mono_detail.get_text());
        pages[1]->append(_mono_detail);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_mono_png_1bit.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _mono_detail.gobj(), nullptr, -1);
        auto downsample_label = label(_("_Downsample RGB PNGs:"));
        downsample_label->set_use_underline();
        downsample_label->set_mnemonic_widget(_downsample_rgb);
        _downsample_row.append(*downsample_label);
        _downsample_rgb.set_name("PdfDownsampleRgb");
        _downsample_rgb.append("off", _("Off"));
        for (auto size : RGB_SIZES) {
            _downsample_rgb.append(size.ppi, Glib::ustring::compose(_("%1 ppi (above %2 ppi)"), size.ppi, size.above));
        }
        guard_scroll(_downsample_rgb);
        _downsample_row.append(_downsample_rgb);
        pages[1]->append(_downsample_row);
        _downsample_detail.set_name("PdfDownsampleDetail");
        _downsample_detail.set_xalign(0);
        _downsample_detail.set_wrap();
        _downsample_detail.set_text(_("Bicubic downsampling is lossy. It reduces detail only in opaque 8-bit RGB PNGs "
                                      "without a color profile."));
        _downsample_rgb.set_tooltip_text(_downsample_detail.get_text());
        pages[1]->append(_downsample_detail);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_downsample_rgb.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _downsample_detail.gobj(), nullptr, -1);
        auto gray_label = label(_("Downsample gra_yscale PNGs:"));
        gray_label->set_use_underline();
        gray_label->set_mnemonic_widget(_downsample_gray);
        _gray_row.append(*gray_label);
        _downsample_gray.set_name("PdfDownsampleGray");
        _downsample_gray.append("off", _("Off"));
        for (auto size : RGB_SIZES) {
            _downsample_gray.append(size.ppi, Glib::ustring::compose(_("%1 ppi (above %2 ppi)"), size.ppi, size.above));
        }
        guard_scroll(_downsample_gray);
        _gray_row.append(_downsample_gray);
        pages[1]->append(_gray_row);
        _gray_detail.set_name("PdfDownsampleGrayDetail");
        _gray_detail.set_xalign(0);
        _gray_detail.set_wrap();
        _gray_detail.set_text(_("Bicubic downsampling is lossy. It reduces detail only in opaque 8-bit grayscale PNGs "
                                "without a color profile. JPEGs, 16-bit pictures, masks and spot plates stay unchanged."));
        _downsample_gray.set_tooltip_text(_gray_detail.get_text());
        pages[1]->append(_gray_detail);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_downsample_gray.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _gray_detail.gobj(), nullptr, -1);
        // RGB and grayscale pictures get the same list, each with an explanation below it.
        auto jpeg = [&](Gtk::Box &row, Gtk::ComboBoxText &quality, Gtk::Label &detail, char const *title,
                        char const *explanation) {
            auto title_label = label(title);
            title_label->set_use_underline();
            title_label->set_mnemonic_widget(quality);
            row.append(*title_label);
            quality.append("off", _("Off"));
            quality.append("95", _("High (95)"));
            quality.append("80", _("Medium (80)"));
            quality.append("60", _("Low (60)"));
            guard_scroll(quality);
            row.append(quality);
            pages[1]->append(row);
            detail.set_xalign(0);
            detail.set_wrap();
            detail.set_text(explanation);
            quality.set_tooltip_text(explanation);
            pages[1]->append(detail);
            gtk_accessible_update_relation(GTK_ACCESSIBLE(quality.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                           detail.gobj(), nullptr, -1);
        };
        _jpeg_rgb.set_name("PdfJpegRgb");
        _jpeg_detail.set_name("PdfJpegDetail");
        jpeg(_jpeg_row, _jpeg_rgb, _jpeg_detail, _("_JPEG quality for RGB PNGs:"),
             _("JPEG is lossy even at high quality. It can blur type and sharp edges. "
               "It applies after any resizing to opaque 8-bit RGB PNGs without a color profile."));
        _jpeg_gray.set_name("PdfJpegGray");
        _jpeg_gray_detail.set_name("PdfJpegGrayDetail");
        jpeg(_jpeg_gray_row, _jpeg_gray, _jpeg_gray_detail, _("JPEG _quality for grayscale PNGs:"),
             _("JPEG is lossy even at high quality. It can blur type and sharp edges. It applies after any resizing "
               "to opaque 8-bit grayscale PNGs without a color profile. They stay grayscale."));
        auto &bleed = group(*pages[2], _("Bleed"));
        _bleed.set_name("PdfUsePageBleed");
        _bleed.set_label(_("Use _document bleed"));
        _bleed.set_use_underline();
        _bleed.set_tooltip_text(_("Clear to set the bleed for this PDF without changing the document."));
        _link_bleed.set_name("PdfLinkBleedSides");
        _link_bleed.set_label(_("Lin_k sides"));
        _link_bleed.set_use_underline();
        _link_bleed.set_tooltip_text(_("The next amount you change will apply to all four sides."));
        auto bleed_options = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 18);
        bleed_options->append(_bleed);
        bleed_options->append(_link_bleed);
        bleed.append(*bleed_options);
        _bleed_sizes.set_column_spacing(6);
        _bleed_sizes.set_row_spacing(6);
        auto side = [this](unsigned i, int column, int row, char const *title, char const *name) {
            auto &amount = _bleed_amounts[i];
            amount.set_name(name);
            amount.set_digits(2);
            amount.set_width_chars(7);
            amount.set_range(0, PageBleed::MAXIMUM);
            amount.set_increments(1, 10);
            auto caption = label(title);
            caption->set_mnemonic_widget(amount);
            if (column) caption->set_margin_start(12);
            _bleed_sizes.attach(*caption, column, row);
            _bleed_sizes.attach(amount, column + 1, row);
            _bleed_sizes.attach(*label(_("pt")), column + 2, row);
        };
        // Opposite sides share a row. The writer stores them clockwise from the top.
        side(0, 0, 0, _("Top"), "PdfBleedTop");
        side(2, 3, 0, _("Bottom"), "PdfBleedBottom");
        side(3, 0, 1, _("Left"), "PdfBleedLeft");
        side(1, 3, 1, _("Right"), "PdfBleedRight");
        bleed.append(_bleed_sizes);
        _bleed_detail.set_xalign(0);
        _bleed_detail.set_wrap();
        bleed.append(_bleed_detail);
        auto &marks = group(*pages[2], _("Printer's Marks"));
        _all_marks.set_name("PdfAllPrinterMarks");
        _all_marks.set_label(_("_All printer’s marks"));
        _all_marks.set_use_underline();
        _all_marks.set_tooltip_text(_("Select every available mark, or clear them if all are selected."));
        marks.append(_all_marks);
        _marks.set_name("PdfTrimMarks");
        _marks.set_label(_("_Trim marks"));
        _marks.set_use_underline();
        _bleed_marks.set_name("PdfBleedMarks");
        _bleed_marks.set_label(_("Blee_d marks"));
        _bleed_marks.set_use_underline();
        _bleed_marks.set_tooltip_text(_("Mark the outer edge of the included bleed. Pages without bleed get no bleed marks."));
        _registration.set_name("PdfRegistrationMarks");
        _registration.set_label(_("_Registration marks"));
        _registration.set_use_underline();
        _colour_bar.set_name("PdfColourBar");
        _colour_bar.set_label(_("_CMYK colour bar"));
        _colour_bar.set_use_underline();
        _colour_bar.set_tooltip_text(_("Adds eight patches below the page to check how cyan, magenta, yellow "
                                       "and black print at full and half strength."));
        _page_information.set_name("PdfPageInformation");
        _page_information.set_label(_("Page _information"));
        _page_information.set_use_underline();
        _page_information.set_tooltip_text(_("Print the exported page number, page count and trim size in points "
                                             "at the top of each sheet on all plates."));
        auto kinds = Gtk::make_managed<Gtk::Grid>();
        kinds->set_column_spacing(18);
        kinds->set_row_spacing(6);
        kinds->attach(_marks, 0, 0);
        kinds->attach(_bleed_marks, 1, 0);
        kinds->attach(_registration, 0, 1);
        kinds->attach(_colour_bar, 1, 1);
        kinds->attach(_page_information, 0, 2);
        // Keep GTK's accessible mnemonic labels and allow long translations to wrap.
        // CheckButton::get_child() only returns a custom child.
        for (auto kind : {&_bleed, &_link_bleed, &_all_marks, &_marks, &_bleed_marks, &_registration,
                          &_colour_bar, &_page_information}) {
            for (auto child = kind->get_first_child(); child; child = child->get_next_sibling()) {
                if (auto text = dynamic_cast<Gtk::Label *>(child)) {
                    text->set_ellipsize(Pango::EllipsizeMode::NONE);
                    text->set_wrap();
                    text->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
                }
            }
        }
        marks.append(*kinds);
        auto add_size = [](Gtk::Box &row, Glib::ustring const &text, char const *name, Gtk::SpinButton &size) {
            auto title = label(text);
            title->set_use_underline();
            title->set_mnemonic_widget(size);
            size.set_name(name);
            size.set_digits(2);
            size.set_width_chars(6);
            row.append(*title);
            row.append(size);
            row.append(*label(_("pt")));
        };
        add_size(_mark_sizes, _("_Offset"), "PdfTrimMarkOffset", _mark_offset);
        _mark_offset.set_range(0, 144);
        _mark_offset.set_increments(1, 10);
        add_size(_weight_size, _("Mark _weight"), "PdfTrimMarkWeight", _mark_weight);
        _mark_weight.set_range(0.1, 2);
        _mark_weight.set_increments(0.05, 0.25);
        _weight_size.set_margin_start(12);
        _mark_sizes.append(_weight_size);
        marks.append(_mark_sizes);
        _marks_detail.set_xalign(0);
        _marks_detail.set_wrap();
        marks.append(_marks_detail);
        auto intent = label(_intent.summary);
        intent->set_name("PdfOutputIntent");
        intent->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        intent->set_selectable();
        intent->add_css_class("heading");
        pages[3]->append(*intent);
        auto detail = label(_intent.detail);
        detail->set_name("PdfOutputIntentDetail");
        pages[3]->append(*detail);
        pages[3]->append(*label(_("Changing the PDF preset leaves the document’s color mode and profile unchanged.")));
        _keep_retained_gray_icc.set_name("PdfKeepRetainedGrayIcc");
        _keep_retained_gray_icc.set_label(_("Keep _grayscale ICC profiles from PDF pictures"));
        _keep_retained_gray_icc.set_use_underline();
        pages[3]->append(_keep_retained_gray_icc);
        _gray_icc_detail.set_name("PdfRetainedGrayIccDetail");
        _gray_icc_detail.set_xalign(0);
        _gray_icc_detail.set_wrap();
        _gray_icc_detail.set_text(_("Applies only to retained gray levels with their original ICC profile. "
                                    "Leave off for DeviceGray. A printer may convert profiled gray to multiple inks. "
                                    "CalGray and other calibrated pictures without a usable ICC profile "
                                    "still use DeviceGray and trigger a warning on save."));
        _keep_retained_gray_icc.set_tooltip_text(_gray_icc_detail.get_text());
        pages[3]->append(_gray_icc_detail);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_keep_retained_gray_icc.gobj()),
                                       GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _gray_icc_detail.gobj(), nullptr, -1);

        auto text_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        text_row->append(*label(_("Text:")));
        _text.set_name("PdfTextMode");
        _text.append("embed", _("Embed fonts"));
        _text.append("paths", _("Convert to outlines"));
        _text.append("LaTeX", _("Omit text, write a LaTeX file"));
        guard_scroll(_text);
        _text.set_hexpand();
        text_row->append(_text);
        auto &outlines = group(*pages[4], _("Outlines"));
        outlines.append(*text_row);
        _strokes.set_name("PdfOutlineStrokes");
        _strokes.set_label(_("Convert strokes to outlines"));
        outlines.append(_strokes);
        outlines.append(*label(_("Layers and inks named for cutting (Cut, CutContour, Die line, Thru-cut, ...) are never converted.")));
        auto &effects_group = group(*pages[4], _("Effects"));
        _rasterize.set_label(_("Rasterize filter effects"));
        effects_group.append(_rasterize);
        auto effects = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        effects->append(*label(_("Resolution:")));
        _resolution_preset.set_name("PdfResolutionPreset");
        _resolution_preset.append("72", _("Screen (72 ppi)"));
        _resolution_preset.append("150", _("Medium (150 ppi)"));
        _resolution_preset.append("300", _("High (300 ppi)"));
        _resolution_preset.append("other", _("Other"));
        guard_scroll(_resolution_preset);
        effects->append(_resolution_preset);
        _resolution.set_name("PdfResolution");
        _resolution.set_range(1, 10000);
        _resolution.set_increments(1, 10);
        _resolution.set_digits(0);
        _resolution.set_width_chars(5);
        _custom_resolution.append(_resolution);
        _custom_resolution.append(*label(_("ppi")));
        effects->append(_custom_resolution);
        effects_group.append(*effects);
        pages[5]->append(*label(_("Passwords and permissions aren't offered.")));
        auto part = [&](Glib::ustring const &title, char const *name, Gtk::Label &text) {
            auto &box = group(*pages[6], title);
            text.set_name(name);
            text.set_xalign(0);
            text.set_yalign(0);
            text.set_wrap();
            text.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            // Tab reaches the text, and the usual keys select and copy it.
            text.set_selectable();
            box.append(text);
            auto frame = dynamic_cast<Gtk::Frame *>(box.get_parent());
            // The title names the group for screen readers. The text keeps its own words.
            gtk_accessible_update_relation(GTK_ACCESSIBLE(frame->gobj()), GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                           frame->get_label_widget()->gobj(), nullptr, -1);
            return frame;
        };
        // The warnings come first, so that a long list of settings can't push them out of view.
        _warnings_group = part(_("Warnings"), "PdfSummaryWarnings", _warnings);
        _warnings_group->get_label_widget()->add_css_class("heading");
        _changes_group = part(_("Changes from Preset"), "PdfSummaryChanges", _changes);
        part(_("Settings"), "PdfSummary", _summary);

        _sections.signal_row_selected().connect([this](Gtk::ListBoxRow *row) {
            if (!row) return;
            _pages.set_visible_child(std::to_string(row->get_index()));
            // Summary always opens at its warnings, also after it was scrolled down.
            if (row->get_index() != 6) return;
            if (auto view = dynamic_cast<Gtk::ScrolledWindow *>(_pages.get_visible_child())) {
                view->get_vadjustment()->set_value(0);
            }
        });
        _sections.select_row(*_sections.get_row_at_index(0));
        set_controls(_settings);
        // The writer keeps settings, not the name they came from.
        _base = matching_row();
        _preset.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::choose_preset));
        _compatibility.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _text.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _strokes.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _hyperlinks.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _layers.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _thumbnails.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _fast_web_view.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _compress_content.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _rgb_prediction.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _mono_png_1bit.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _keep_retained_gray_icc.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _downsample_rgb.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _downsample_gray.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _jpeg_rgb.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _jpeg_gray.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _bleed.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        for (auto &amount : _bleed_amounts) {
            amount.signal_value_changed().connect([this, &amount] {
                if (_restoring) return;
                // Linking affects edits only. Choosing a preset or enabling the link must never
                // replace four different amounts with whichever side happened to be set last.
                // GTK also signals after Enter or a focus change if it rejects what was typed. The field
                // keeps that text and its old value, which is no edit to pass on to the other sides.
                double typed;
                if (_bleed_sizes.get_visible() && _link_bleed.get_active() && amount.read(typed)) {
                    _restoring = true;
                    for (auto &other : _bleed_amounts) {
                        if (&other != &amount) other.set_value(amount.get_value());
                    }
                    _restoring = false;
                }
                update();
            });
        }
        _all_marks.signal_toggled().connect([this] {
            if (_restoring) return;
            // Update the preset and summary only once for the whole change.
            _restoring = true;
            for (auto mark : {&_marks, &_bleed_marks, &_registration, &_colour_bar, &_page_information}) {
                if (mark->get_visible()) mark->set_active(_all_marks.get_active());
            }
            _restoring = false;
            update();
        });
        _marks.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _bleed_marks.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _registration.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _colour_bar.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _page_information.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _mark_offset.signal_value_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _mark_weight.signal_value_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _rasterize.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _resolution_preset.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _resolution.signal_value_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        update();

        auto buttons = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        _number_warning.set_name("PdfNumberWarning");
        _number_warning.set_xalign(0);
        _number_warning.set_hexpand();
        _number_warning.set_wrap();
        buttons->append(_number_warning);
        auto describe_number = [this](PdfNumber &field) {
            field.signal_changed().connect([this] { _number_warning.set_text({}); });
            gtk_accessible_update_relation(GTK_ACCESSIBLE(field.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                           _number_warning.gobj(), nullptr, -1);
        };
        for (auto field : {&_resolution, &_mark_offset, &_mark_weight}) describe_number(*field);
        for (auto &field : _bleed_amounts) describe_number(field);
        auto save = Gtk::make_managed<Gtk::Button>(_accept);
        auto cancel = Gtk::make_managed<Gtk::Button>(_("Cancel"));
        save->set_name("PdfSave");
        cancel->set_name("PdfCancel");
        for (auto button : {save, cancel}) {
            button->set_size_request(90, -1);
            button->add_css_class("dialog-cmd-button");
            buttons->append(*button);
        }
        save->signal_clicked().connect([this] {
            if (!read_typed()) return;
            if (fast_web_blocked()) {
                _sections.select_row(*_sections.get_row_at_index(0));
                _fast_web_view.grab_focus();
                return;
            }
            response(Gtk::ResponseType::OK);
        });
        cancel->signal_clicked().connect([this] { response(Gtk::ResponseType::CANCEL); });
        content->append(*buttons);
        set_default_widget(*save);
    }

    ~ExportPdfDialog() override
    {
        Gtk::StyleContext::remove_provider_for_display(get_display(), _css);
    }

    /// Store the settings and the changes to the presets, once the window has been accepted. Gives false if
    /// only the settings were stored, because something else had changed the presets in the meantime.
    bool store(Extension::Output &output)
    {
        _settings.apply(output);
        return _presets.commit();
    }

    bool view_requested() const { return _settings.text != "LaTeX" && _view.get_active(); }

private:
    bool fast_web_blocked() const
    {
        return _settings.fast_web_view && _settings.text != "LaTeX" && !_fast_web_view_available;
    }

    /// Put every option in its control, also in those that are hidden just now.
    void set_controls(PdfExportSettings const &settings, bool link_bleed = false)
    {
        _compatibility.set_active_id(settings.version);
        _text.set_active_id(settings.text);
        _strokes.set_active(settings.strokes);
        _hyperlinks.set_active(settings.hyperlinks);
        _layers.set_active(settings.layers);
        _thumbnails.set_active(settings.thumbnails);
        _fast_web_view.set_active(settings.fast_web_view);
        _compress_content.set_active(settings.compress_content);
        _rgb_prediction.set_active(settings.rgb_prediction);
        _mono_png_1bit.set_active(settings.mono_png_1bit);
        _keep_retained_gray_icc.set_active(settings.keep_retained_gray_icc);
        _downsample_rgb.set_active_id(settings.downsample_rgb);
        _downsample_gray.set_active_id(settings.downsample_gray);
        _jpeg_rgb.set_active_id(settings.jpeg_rgb);
        _jpeg_gray.set_active_id(settings.jpeg_gray);
        _bleed.set_active(settings.page_bleed);
        _link_bleed.set_active(link_bleed);
        for (unsigned i = 0; i < _bleed_amounts.size(); ++i) {
            _bleed_amounts[i].set_value(settings.custom_bleed[i]);
        }
        _marks.set_active(settings.trim_marks);
        _bleed_marks.set_active(settings.bleed_marks);
        _registration.set_active(settings.registration_marks);
        _colour_bar.set_active(settings.colour_bar);
        _page_information.set_active(settings.page_information);
        _mark_offset.set_value(settings.trim_mark_offset);
        _mark_weight.set_value(settings.trim_mark_weight);
        _rasterize.set_active(settings.rasterize);
        auto const dpi = settings.resolution;
        _resolution_preset.set_active_id(dpi == 72 || dpi == 150 || dpi == 300 ? std::to_string(dpi) : "other");
        _resolution.set_value(dpi);
    }

    /// Take up numbers that were typed without Enter.
    bool read_typed()
    {
        auto accept = [this](PdfNumber &field, int section, char const *message) {
            double value;
            if (!field.read(value)) {
                _sections.select_row(*_sections.get_row_at_index(section));
                field.grab_focus();
                field.select_region(0, -1);
                _number_warning.set_text(message);
                return false;
            }
            field.update();
            return true;
        };
        if (_bleed_sizes.get_visible()) {
            for (auto &field : _bleed_amounts) {
                if (!accept(field, 2, _("Enter 0 or a bleed from 0.01 to 1440 pt, such as 3 mm."))) return false;
            }
        }
        if (_mark_sizes.get_visible() &&
            !accept(_mark_offset, 2, _("Enter 0 or an offset from 0.01 to 144 pt, such as 1/8 in."))) return false;
        if (_weight_size.get_visible() &&
            !accept(_mark_weight, 2, _("Enter a mark weight from 0.1 to 2 pt."))) return false;
        if (_custom_resolution.get_visible() && _resolution.get_sensitive() &&
            !accept(_resolution, 4, _("Enter a resolution from 1 to 10000 ppi in whole numbers."))) return false;
        update();
        return true;
    }

    // Preserve the positions and matching priority of the default and the user's presets.
    // The extra built-ins come next, followed by the optional Modified row.
    struct Builtin {
        char const *id;
        Glib::ustring name;
        PdfExportSettings settings;
        Glib::ustring description;
    };

    int first_builtin() const { return 1 + int(_presets.list().size()); }
    bool saved_base() const { return _base > 0 && _base < first_builtin(); }
    int modified_row() const { return first_builtin() + int(_builtins.size()); }
    bool has_modified_row() const { return int(_preset.get_model()->children().size()) > modified_row(); }

    Glib::ustring builtin_name(Builtin const &preset) const
    {
        // An earlier version or a different language may have allowed this exact name.
        if (!_presets.find(preset.name)) return preset.name;
        auto const marked = Glib::ustring::compose(_("%1 (Built-in)"), preset.name);
        auto name = marked;
        for (unsigned n = 2; _presets.find(name); ++n) name = Glib::ustring::format(marked, " ", n);
        return name;
    }

    void list_presets()
    {
        // A save, rename or removal can also change a built-in's display name.
        _restoring = true;
        _preset.remove_all();
        _preset.append("default", _("[PROOF Default]"));
        for (auto const &preset : _presets.list()) _preset.append(preset.name);
        for (auto const &preset : _builtins) _preset.append(preset.id, builtin_name(preset));
        _restoring = false;
    }

    PdfExportSettings const &base_settings() const
    {
        if (_base >= first_builtin()) return _builtins[_base - first_builtin()].settings;
        return _base ? _presets.list()[_base - 1].settings : _defaults;
    }

    Glib::ustring base_name() const
    {
        if (_base >= first_builtin()) return builtin_name(_builtins[_base - first_builtin()]);
        return _base ? _presets.list()[_base - 1].name : Glib::ustring(_("[PROOF Default]"));
    }

    /// The row of the first preset that has the current settings, or else of the factory preset.
    int matching_row() const
    {
        if (!_settings.is_modified(_defaults)) return 0;
        auto const &list = _presets.list();
        auto const found = std::find_if(list.begin(), list.end(), [this](auto const &preset) {
            return !_settings.is_modified(preset.settings);
        });
        if (found != list.end()) return 1 + int(found - list.begin());
        for (int row = first_builtin(); row < modified_row(); ++row) {
            if (!_settings.is_modified(_builtins[row - first_builtin()].settings)) return row;
        }
        return 0;
    }

    /// Take over a preset when it is chosen from the list. Like any edit, only OK stores it.
    void choose_preset()
    {
        int const row = _preset.get_active_row_number();
        if (_restoring || row < 0 || row >= modified_row()) return;
        if (row == _base && !_settings.is_modified(base_settings())) return;
        _base = row;
        _restoring = true;
        set_controls(base_settings());
        _restoring = false;
        update();
    }

    /// The grayscale reduction that this PDF gets, if any.
    RgbSize const *gray_reduction() const
    {
        if (!_can_downsample_gray || _settings.text == "LaTeX") return nullptr;
        for (auto const &size : RGB_SIZES) {
            if (_settings.downsample_gray == size.ppi) return &size;
        }
        return nullptr;
    }

    bool drop_settings(Glib::ValueBase const &value, double, double)
    {
        if (_review_drop.connected() || !get_mapped() || !is_sensitive() ||
            !G_VALUE_HOLDS(value.gobj(), GDK_TYPE_FILE_LIST)) return false;
        auto const list = static_cast<GdkFileList *>(g_value_get_boxed(value.gobj()));
        auto const files = list ? gdk_file_list_get_files(list) : nullptr;
        if (!files || files->next || !G_IS_FILE(files->data)) return false;
        auto file = Glib::wrap(G_FILE(files->data), true);
        if (!JobOptions::local_settings_path(*file)) return false;

        // End the native drag before opening a modal review. Closing the
        // PDF window disconnects this idle and releases the file.
        _review_drop = Glib::signal_idle().connect([this, file] {
            if (get_mapped() && is_sensitive()) copy_settings(file);
            return false;
        });
        return true;
    }

    void copy_settings(Glib::RefPtr<Gio::File> file = {})
    {
        if (!read_typed()) return;
        auto const draft = JobOptions::choose(*this, _settings, {
            .pdf17 = _defaults.version == "PDF-1.7",
            .thumbnails = _can_embed_thumbnails,
            .web = _fast_web_view_available,
            .compression = _can_choose_compression,
            .bars = _can_add_colour_bar,
            .info = _can_add_page_information,
            .downsample_rgb = _can_downsample_rgb,
            .jpeg_rgb = _can_encode_jpeg,
            .bleed_marks = _can_add_bleed_marks,
            .downsample_gray = _can_downsample_gray,
            .jpeg_gray = _can_encode_gray_jpeg,
        }, std::move(file));
        if (!draft) return;

        // A partial edit keeps the original preset and one-save viewer
        // choice. Only a change to bleed should unlink the fields.
        bool const keep_link = _link_bleed.get_active() && draft->page_bleed == _settings.page_bleed &&
                               draft->custom_bleed == _settings.custom_bleed;
        _restoring = true;
        set_controls(*draft, keep_link);
        _restoring = false;
        update();
    }

    /// Ask for a name and keep the settings under it. OK stores the preset, and Cancel forgets it.
    void save_preset()
    {
        if (!read_typed()) return;
        PresetNameDialog dialog(*this, _presets, saved_base() ? base_name() : Glib::ustring(), _accept);
        if (UI::dialog_run(dialog) != Gtk::ResponseType::OK) return;
        auto const index = _presets.stage(dialog.name(), _settings, dialog.replaces());
        if (!index) return;
        _base = 1 + int(*index);
        list_presets();
        show_preset();
    }

    /// Rename or remove one of the user's presets, which OK stores and Cancel forgets. The settings in the
    /// window stay as they are, so this doesn't read or set any control for them.
    void manage_presets()
    {
        if (_presets.list().empty()) return;
        ManagePresetsDialog dialog(*this, _presets, saved_base() ? _base - 1 : 0, _accept);
        auto const response = UI::dialog_run(dialog);
        auto const index = dialog.index();
        int const row = 1 + int(index);
        if (response == Gtk::ResponseType::OK) {
            if (!_presets.rename(index, dialog.name())) return;
        } else if (response == ManagePresetsDialog::REMOVE) {
            if (!confirm_removal(*this, _presets.list()[index].name, _accept) || !_presets.remove(index)) return;
            if (row < _base) {
                --_base;
            } else if (row == _base) {
                // The settings are still there. Without their preset they are another one's, or the
                // factory preset's with changes.
                _base = matching_row();
            }
            // The button is about to be switched off. Don't lose the keyboard focus with it.
            if (_presets.list().empty()) _preset.grab_focus();
        } else {
            return;
        }
        list_presets();
        show_preset();
    }

    /// Show the preset the settings come from and whether they are still the same, with any changes in
    /// Summary. The list of presets is left alone until that changes.
    void show_preset()
    {
        bool const any = !_presets.list().empty();
        _manage.set_sensitive(any);
        _manage.set_tooltip_text(any ? Glib::ustring::compose(
            _("Rename or remove a saved preset. Changes are kept when you choose %1."), _accept)
            : Glib::ustring(_("There are no saved presets to rename or remove.")));
        auto const changes = pdf_changes(_settings, base_settings());
        bool const modified = !changes.empty();
        _changes.set_text(describe_changes(changes, _settings, base_settings()));
        _changes_group->set_visible(modified);
        Glib::ustring description;
        if (!modified && _base >= first_builtin()) {
            description = _builtins[_base - first_builtin()].description + "\n";
        }
        description += _settings.version == "PDF-1.7"
            ? _("Creates PDF 1.7 files that open in Illustrator and in Acrobat and Adobe Reader 8 and later.")
            : _("Creates PDF 2.0 files. Illustrator 29 can't open them; Acrobat and Adobe Reader open them.");
        _description.get_buffer()->set_text(description);
        auto const text = modified ? PdfPresets::modified_label(base_name()) : base_name();
        if (modified) {
            if (has_modified_row() && _modified_text != text) _preset.remove_text(modified_row());
            if (!has_modified_row()) _preset.append(text);
            _modified_text = text;
        }
        int const row = modified ? modified_row() : _base;
        if (_preset.get_active_row_number() != row) _preset.set_active(row);
        _preset.set_tooltip_text(text);
        if (modified || !has_modified_row()) return;
        // Choosing a preset leads here too. Let the list finish with that before it loses a row.
        _remove_modified = Glib::signal_idle().connect([this] {
            if (has_modified_row() && _preset.get_active_row_number() != modified_row()) {
                _preset.remove_text(modified_row());
            }
            return false;
        });
    }

    void update()
    {
        if (_restoring) return;
        _number_warning.set_text({});
        _settings.version = _compatibility.get_active_id();
        _settings.text = _text.get_active_id();
        _settings.strokes = _strokes.get_active();
        _settings.hyperlinks = _hyperlinks.get_active();
        _settings.layers = _layers.get_active();
        _settings.thumbnails = _thumbnails.get_active();
        _settings.fast_web_view = _fast_web_view.get_active();
        _settings.compress_content = _compress_content.get_active();
        _settings.rgb_prediction = _rgb_prediction.get_active();
        _settings.mono_png_1bit = _mono_png_1bit.get_active();
        _settings.keep_retained_gray_icc = _keep_retained_gray_icc.get_active();
        _settings.downsample_rgb = _downsample_rgb.get_active_id();
        _settings.downsample_gray = _downsample_gray.get_active_id();
        _settings.jpeg_rgb = _jpeg_rgb.get_active_id();
        _settings.jpeg_gray = _jpeg_gray.get_active_id();
        _settings.page_bleed = _bleed.get_active();
        for (unsigned i = 0; i < _bleed_amounts.size(); ++i) {
            _settings.custom_bleed[i] = _bleed_amounts[i].get_value();
        }
        bool const latex = _settings.text == "LaTeX";
        _view.set_sensitive(!latex);
        if (latex) _view.set_active(false);
        // The choice is kept for when the text goes into the PDF again.
        _thumbnails.set_visible(_can_embed_thumbnails && !latex);
        _thumbnails_detail.set_visible(_can_embed_thumbnails && latex);
        _fast_web_view.set_visible(_offers_fast_web_view && !latex);
        // A saved choice must remain visible and reversible if the helper has gone away.
        _fast_web_view.set_sensitive(_fast_web_view_available || _settings.fast_web_view);
        _fast_web_detail.set_visible(_offers_fast_web_view && !_fast_web_view_available && !latex);
        if (_fast_web_detail.get_visible()) {
            _fast_web_detail.set_text(fast_web_blocked()
                ? _("The qpdf helper is unavailable. Turn off Fast Web View to continue.")
                : _("Fast Web View requires the qpdf helper, which is unavailable."));
        }
        _compress_content.set_visible(_can_choose_compression && !latex);
        _rgb_prediction.set_visible(_can_predict_rgb && !latex);
        _rgb_detail.set_visible(_can_predict_rgb && !latex);
        _mono_png_1bit.set_visible(_can_keep_mono_png && !latex);
        _mono_detail.set_visible(_can_keep_mono_png && !latex);
        _keep_retained_gray_icc.set_visible(_can_keep_retained_gray_icc && !latex);
        _gray_icc_detail.set_visible(_can_keep_retained_gray_icc && !latex);
        _downsample_row.set_visible(_can_downsample_rgb && !latex);
        _downsample_detail.set_visible(_can_downsample_rgb && !latex);
        _gray_row.set_visible(_can_downsample_gray && !latex);
        _gray_detail.set_visible(_can_downsample_gray && !latex);
        _jpeg_row.set_visible(_can_encode_jpeg && !latex);
        _jpeg_detail.set_visible(_can_encode_jpeg && !latex);
        _jpeg_gray_row.set_visible(_can_encode_gray_jpeg && !latex);
        _jpeg_gray_detail.set_visible(_can_encode_gray_jpeg && !latex);
        _compression_detail.set_visible(_can_choose_compression);
        _compression_detail.set_text(latex
            ? _("A PDF with a LaTeX text overlay always uses lossless compression for drawing commands.")
            : _("PROOF compresses drawing commands without losing detail, including the commands it writes for "
                "placed PDF pages. Picture data and fonts are handled separately. Turning this off may make the "
                "PDF larger."));
        _bleed.set_visible(!latex);
        _bleed_sizes.set_visible(!latex && !_settings.page_bleed);
        _link_bleed.set_visible(_bleed_sizes.get_visible());
        _trim_warning.set_visible(_settings.trim_only());
        Glib::ustring bleed_description;
        if (latex) {
            bleed_description = _("LaTeX always uses the document bleed to align the text overlay.");
            _bleed_detail.set_text(bleed_description);
        } else if (_settings.page_bleed) {
            bleed_description = _("Each PDF page includes its document bleed, if set.");
            _bleed_detail.set_text(_("Set each page’s bleed with the Page tool. Clear the checkbox to enter amounts "
                                     "for this PDF. Bleed does not extend the artwork."));
        } else {
            auto const &[top, right, bottom, left] = _settings.custom_bleed;
            bleed_description = Glib::ustring::compose(_("Bleed on every page is %1 pt at the top, %2 pt at the right, "
                                                         "%3 pt at the bottom and %4 pt at the left."),
                                                       top, right, bottom, left);
            _bleed_detail.set_text(_("These amounts apply to every exported artboard. Use zero on all sides to stop "
                                     "at trim. Bleed does not extend the artwork."));
        }
        _settings.trim_marks = _marks.get_active();
        _settings.bleed_marks = _bleed_marks.get_active();
        _settings.trim_mark_offset = _mark_offset.get_value();
        _settings.trim_mark_weight = _mark_weight.get_value();
        _settings.registration_marks = _registration.get_active();
        _settings.colour_bar = _colour_bar.get_active();
        _settings.page_information = _page_information.get_active();
        bool const trim = !latex && _settings.trim_marks;
        bool const bleed_marks = !latex && _settings.bleed_marks;
        bool const registration = !latex && _settings.registration_marks;
        bool const colour_bar = !latex && _settings.colour_bar;
        bool const info = !latex && _settings.page_information;
        _marks.set_visible(!latex);
        _bleed_marks.set_visible(_can_add_bleed_marks && !latex);
        _registration.set_visible(!latex);
        _colour_bar.set_visible(_can_add_colour_bar && !latex);
        _page_information.set_visible(_can_add_page_information && !latex);
        // Keep the requested marks and their editable sizes. A zero
        // override rules out bleed marks on every page, unlike document
        // bleed, which can vary from one artboard to another.
        bool const other_marks = trim || registration || colour_bar || info;
        bool const any = other_marks || bleed_marks;
        bool const omit_bleed_marks = bleed_marks && _settings.trim_only();
        bool const prints_marks = other_marks || (bleed_marks && !omit_bleed_marks);
        auto const omitted = _("No bleed marks will be drawn, because the bleed is 0 pt on every side.");
        bool const all = trim && (!_can_add_bleed_marks || bleed_marks) && registration &&
                         (!_can_add_colour_bar || colour_bar) &&
                         (!_can_add_page_information || info);
        _all_marks.set_visible(!latex);
        // A partial selection starts unchecked, so activating it selects the remaining marks.
        _restoring = true;
        _all_marks.set_active(all);
        _all_marks.set_inconsistent(any && !all);
        _restoring = false;
        _mark_sizes.set_visible(any);
        _weight_size.set_visible(trim || bleed_marks);
        Glib::ustring marks;
        if (latex) {
            marks = _("A PDF with a LaTeX text overlay has no printer's marks.");
        } else {
            if (trim) {
                marks += Glib::ustring::compose(_("Each corner gets two Roman trim marks, %1 pt long and %2 pt thick. "),
                                                TrimMarks::LENGTH, _settings.trim_mark_weight);
            }
            if (omit_bleed_marks) {
                marks += omitted;
                if (other_marks) marks += " ";
            } else if (bleed_marks) {
                marks += _("Bleed marks follow the outer edge of the included bleed. "
                           "A trim line doubles as a bleed mark where the two would overlap. ");
            }
            if (registration) marks += _("Registration targets sit at the middle of each side. ");
            if (colour_bar) marks += _("The bar shows each process ink at full and half strength below the page. ");
            if (info) marks += _page_information.get_tooltip_text() + " ";
            if (!omit_bleed_marks || other_marks) {
                marks += Glib::ustring::compose(_("Marks start at least %1 pt from trim and clear the bleed. "
                                                  "Only pages can have marks."), _settings.trim_mark_offset);
            }
        }
        _marks_detail.set_text(marks);
        _settings.rasterize = _rasterize.get_active();
        auto const preset = _resolution_preset.get_active_id();
        bool const custom = preset == "other";
        _settings.resolution = custom ? _resolution.get_value_as_int() : std::stoi(preset.raw());
        _custom_resolution.set_visible(custom);
        _resolution_preset.set_sensitive(_settings.rasterize);
        _resolution.set_sensitive(_settings.rasterize);
        bool const pdf17 = _settings.version == "PDF-1.7";
        Glib::ustring text = _("Compatibility:") + Glib::ustring(" ") + _compatibility.get_active_text() + "\n" +
            _("Text:") + Glib::ustring(" ") + _text.get_active_text() + "\n";
        text += _settings.strokes ? _("Strokes: Convert to outlines\n") : _("Strokes: Keep strokes\n");
        if (_can_choose_compression && !latex) {
            text += _settings.compress_content ? _("Compress text and line art\n") : _("Do not compress text and line art\n");
        }
        if (_can_predict_rgb && !latex) {
            text += _settings.rgb_prediction ? _("Try lossless optimization for eligible RGB pictures\n")
                                             : _("Use standard compression for lossless RGB pictures\n");
        }
        if (_can_keep_mono_png && !latex) {
            text += _settings.mono_png_1bit ? _("Keep eligible 1-bit monochrome PNGs at full size (lossless Flate).\n")
                                            : _("Use standard handling for monochrome PNGs.\n");
        }
        if (_can_downsample_rgb && !latex) {
            if (_settings.downsample_rgb == "off") {
                text += _("RGB PNG downsampling is off.\n");
            } else {
                for (auto size : RGB_SIZES) {
                    if (_settings.downsample_rgb != size.ppi) continue;
                    text += Glib::ustring::compose(_("Eligible opaque, untagged 8-bit RGB PNGs above %1 ppi can be reduced "
                                                     "to %2 ppi using lossy bicubic downsampling.\n"),
                                                   size.above, size.ppi);
                }
            }
        }
        if (auto const size = gray_reduction()) {
            text += Glib::ustring::compose(_("Eligible opaque, untagged 8-bit grayscale PNGs above %1 ppi can be reduced "
                                             "to %2 ppi using lossy bicubic downsampling.\n"),
                                           size->above, size->ppi);
        } else if (_can_downsample_gray && !latex) {
            text += _("Grayscale PNG downsampling is off.\n");
        }
        auto describe_jpeg = [&](bool offered, std::string const &quality, char const *off, char const *lossy) {
            if (!offered || latex) return;
            text += quality == "off" ? Glib::ustring(off) : Glib::ustring::compose(lossy, quality);
        };
        describe_jpeg(_can_encode_jpeg, _settings.jpeg_rgb, _("JPEG compression of RGB PNGs is off.\n"),
                      _("Lossy JPEG compression at quality %1 for eligible RGB PNGs. Fine details can blur.\n"));
        describe_jpeg(_can_encode_gray_jpeg, _settings.jpeg_gray, _("JPEG compression of grayscale PNGs is off.\n"),
                      _("Lossy JPEG compression at quality %1 for eligible grayscale PNGs. Fine details can blur.\n"));
        text += _settings.rasterize
            ? Glib::ustring::compose(_("Rasterize filter effects at %1 ppi"), _settings.resolution)
            : _("Filter effects are not rasterized.");
        text += Glib::ustring("\n") + bleed_description;
        text += Glib::ustring("\n") + _intent.summary;
        if (_can_keep_retained_gray_icc && !latex) {
            text += Glib::ustring("\n") + (_settings.keep_retained_gray_icc
                ? _("Keep the original ICC profile for eligible retained grayscale pictures.")
                : _("Use DeviceGray for retained calibrated gray levels."));
        }
        if (trim) {
            text += "\n" + Glib::ustring::compose(_("Trim marks with %1 pt offset and %2 pt weight"),
                                                  _settings.trim_mark_offset, _settings.trim_mark_weight);
        }
        if (omit_bleed_marks) {
            text += "\n" + Glib::ustring(omitted);
        } else if (bleed_marks) {
            text += "\n" + Glib::ustring::compose(_("Bleed marks on pages with bleed, %1 pt offset and %2 pt weight"),
                                                  _settings.trim_mark_offset, _settings.trim_mark_weight);
        }
        if (registration) {
            text += "\n" + Glib::ustring::compose(_("Registration marks with %1 pt offset"), _settings.trim_mark_offset);
        }
        if (colour_bar) {
            text += "\n" + Glib::ustring::compose(_("CMYK colour bar with %1 pt offset"), _settings.trim_mark_offset);
        }
        if (info) {
            text += "\n" + Glib::ustring::compose(_("Page information with %1 pt offset"), _settings.trim_mark_offset);
        }
        if (!prints_marks) text += "\n" + Glib::ustring(_("No printer’s marks"));
        text += "\n" + Glib::ustring(_settings.hyperlinks ? _("Preserve hyperlinks") : _("Do not preserve hyperlinks"));
        text += "\n" + Glib::ustring(_settings.layers ? _("Preserve visible layers") : _("Omit layer switches"));
        if (_can_embed_thumbnails) {
            text += "\n" + Glib::ustring(_settings.thumbnails && !latex ? _("Embed page thumbnails")
                                                                        : _("Do not embed page thumbnails"));
        }
        if (_offers_fast_web_view && !latex) {
            text += "\n" + Glib::ustring(_settings.fast_web_view ? _("Optimize for Fast Web View")
                                                                 : _("Do not optimize for Fast Web View"));
        }
        _summary.set_text(text);

        // Each thing to watch out for, once. Saved choices that do nothing in this PDF stay out. Without any
        // warnings the group is hidden, as that doesn't mean that the drawing has been checked.
        Glib::ustring warnings;
        auto warn = [&](bool active, Glib::ustring const &warning) {
            if (!active) return;
            if (!warnings.empty()) warnings += "\n\n";
            warnings += warning;
        };
        warn(fast_web_blocked(), _fast_web_detail.get_text()); // First, as the PDF can't be saved like this.
        warn(!pdf17, _("PDF 2.0 cannot be opened in Illustrator 29."));
        warn(latex, _("Text will be omitted from the PDF and written to a LaTeX file."));
        warn(_settings.text == "paths", _("Text will be converted to outlines."));
        warn(_settings.strokes, _("Strokes will be converted to outlines."));
        warn(_settings.trim_only(), _("This PDF will stop at the trim edge. Did you mean to leave out the bleed?"));
        // The list below has the sizes, the qualities and which pictures are eligible.
        warn(!latex && (_settings.downsample_rgb != "off" || _settings.jpeg_rgb != "off"),
             _("Eligible RGB PNGs can lose detail. To avoid this, turn off their lossy options in Compression."));
        warn(!latex && (_settings.downsample_gray != "off" || _settings.jpeg_gray != "off"),
             _("Eligible grayscale PNGs can lose detail. To avoid this, turn off their lossy options in Compression."));
        warn(_intent.warning, _intent.summary + " " + _intent.detail);
        warn(_can_keep_retained_gray_icc && !latex && _settings.keep_retained_gray_icc,
             _("A printer may convert profiled gray to multiple inks. "
               "For DeviceGray, turn off grayscale ICC profiles in Output."));
        _warnings.set_text(warnings);
        _warnings_group->set_visible(!warnings.empty());
        _summary_title->set_text(_settings.has_warnings() || _intent.warning || fast_web_blocked()
                                     ? _("Summary!") : _("Summary"));
        show_preset();
    }

    PdfExportSettings _settings;
    PdfExportSettings const _defaults;
    PdfPresets _presets;
    std::vector<Builtin> _builtins;
    IntentGuidance const _intent;
    Glib::ustring const _accept; ///< What the button says that stores everything.
    bool const _can_embed_thumbnails;
    bool const _offers_fast_web_view;
    bool const _fast_web_view_available;
    bool const _can_choose_compression;
    bool const _can_predict_rgb;
    bool const _can_keep_mono_png;
    bool const _can_keep_retained_gray_icc;
    bool const _can_downsample_rgb;
    bool const _can_downsample_gray;
    bool const _can_encode_jpeg;
    bool const _can_encode_gray_jpeg;
    bool const _can_add_colour_bar;
    bool const _can_add_page_information;
    bool const _can_add_bleed_marks;
    int _base = 0; ///< The row of the preset that the settings come from.
    Glib::ustring _modified_text;
    bool _restoring = false;
    Glib::RefPtr<Gtk::CssProvider> _css;
    Gtk::ComboBoxText _preset;
    Gtk::Button _manage{_("Mana_ge…"), true};
    sigc::scoped_connection _remove_modified;
    sigc::scoped_connection _review_drop;
    Gtk::ComboBoxText _compatibility;
    Gtk::ComboBoxText _text;
    Gtk::CheckButton _strokes;
    Gtk::CheckButton _hyperlinks;
    Gtk::CheckButton _layers;
    Gtk::CheckButton _view;
    Gtk::CheckButton _thumbnails;
    Gtk::Label _thumbnails_detail;
    Gtk::CheckButton _fast_web_view;
    Gtk::Label _fast_web_detail;
    Gtk::CheckButton _compress_content;
    Gtk::Label _compression_detail;
    Gtk::CheckButton _rgb_prediction;
    Gtk::Label _rgb_detail;
    Gtk::CheckButton _mono_png_1bit;
    Gtk::Label _mono_detail;
    Gtk::CheckButton _keep_retained_gray_icc;
    Gtk::Label _gray_icc_detail;
    Gtk::Box _downsample_row{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::ComboBoxText _downsample_rgb;
    Gtk::Label _downsample_detail;
    Gtk::Box _gray_row{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::ComboBoxText _downsample_gray;
    Gtk::Label _gray_detail;
    Gtk::Box _jpeg_row{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::ComboBoxText _jpeg_rgb;
    Gtk::Label _jpeg_detail;
    Gtk::Box _jpeg_gray_row{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::ComboBoxText _jpeg_gray;
    Gtk::Label _jpeg_gray_detail;
    Gtk::CheckButton _bleed;
    Gtk::CheckButton _link_bleed;
    Gtk::Grid _bleed_sizes;
    std::array<PdfNumber, 4> _bleed_amounts;
    Gtk::Box _trim_warning{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Label _bleed_detail;
    Gtk::CheckButton _all_marks;
    Gtk::CheckButton _marks;
    Gtk::CheckButton _bleed_marks;
    Gtk::CheckButton _registration;
    Gtk::CheckButton _colour_bar;
    Gtk::CheckButton _page_information;
    Gtk::Box _mark_sizes{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Box _weight_size{Gtk::Orientation::HORIZONTAL, 6};
    PdfNumber _mark_offset;
    PdfNumber _mark_weight;
    Gtk::Label _marks_detail;
    Gtk::CheckButton _rasterize;
    Gtk::ComboBoxText _resolution_preset;
    Gtk::Box _custom_resolution{Gtk::Orientation::HORIZONTAL, 6};
    PdfNumber _resolution{PdfNumber::Kind::Resolution};
    Gtk::Label _number_warning;
    Gtk::ListBox _sections;
    Gtk::Stack _pages;
    Gtk::TextView _description;
    Gtk::Label _warnings;
    Gtk::Frame *_warnings_group = nullptr;
    Gtk::Label _changes; ///< What differs from the preset. Its group is hidden if nothing does.
    Gtk::Frame *_changes_group = nullptr;
    Gtk::Label _summary;
    Gtk::Label *_summary_title = nullptr;
};

} // namespace

bool export_pdf_dialog(Extension::Output &output, bool settings, bool *view_this_save, SPDocument *document)
{
    if (view_this_save) *view_this_save = false;
    ExportPdfDialog dialog(output, settings, view_this_save && !settings, document);
    if (UI::dialog_run(dialog) != Gtk::ResponseType::OK) return false;
    if (!dialog.store(output)) {
        if (auto desktop = SP_ACTIVE_DESKTOP) {
            desktop->showNotice(_("The PDF presets were changed elsewhere in the meantime, so none of your changes to "
                                  "the preset list were saved. The PDF options you chose are kept."));
        }
    }
    if (view_this_save && !settings) *view_this_save = dialog.view_requested();
    return true;
}

} // namespace Inkscape::UI::Dialog

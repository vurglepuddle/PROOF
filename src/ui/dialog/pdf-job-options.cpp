// SPDX-License-Identifier: GPL-2.0-or-later
/** Copy explicitly supported Adobe PDF creation settings into a reviewable draft. */

#include "pdf-job-options.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <glibmm/i18n.h>

#include "pdf-job-options-reader.h"

namespace Inkscape::UI::Dialog::JobOptions {
namespace {

Value const *find(Fields const &fields, char const *key)
{
    auto const it = fields.find(key);
    return it != fields.end() ? &it->second : nullptr;
}

// The PDF options window displays and saves these distances to two decimals.
// Tell the user about rounding, including 1/8 pt printer's marks.
double points(double n, bool &rounded)
{
    double const display = std::round(n * 100) / 100;
    if (std::abs(n - display) > 1e-8) rounded = true;
    return display;
}

} // namespace

Preview preview(std::string_view bytes, PdfExportSettings const &current, Capabilities available)
{
    Preview draft;
    draft.settings = current;
    auto const file = parse(bytes);
    if (!file) {
        draft.error = _("This file could not be read as a supported .joboptions settings file.");
        return draft;
    }
    auto const &common = file->common;
    auto const &suite = file->suite;
    auto &settings = draft.settings;
    draft.skipped = common.size() + suite.size();
    if (file->page_device || file->other_namespaces) {
        draft.warnings.emplace_back(_("Page device instructions and other application settings are omitted."));
    }

    auto copied = [&](Glib::ustring text) {
        --draft.skipped;
        draft.choices.push_back(std::move(text));
    };
    auto invalid = [&](char const *key) {
        if (draft.error.empty()) draft.error = Glib::ustring::compose(_("Check the value of %1 in this file."), key);
    };
    // Without an option the writer always does what `fixed` says, so a request for exactly that is met.
    // This also clears a saved Fast Web View request, which stops the export while the helper is missing.
    auto flag = [&](Fields const &fields, char const *key, char const *label, bool &setting, bool supported = true,
                    bool fixed = false) {
        if (auto const *value = find(fields, key)) {
            auto const *on = std::get_if<bool>(value);
            if (!on) {
                invalid(key);
            } else if (supported || *on == fixed) {
                setting = *on;
                copied(Glib::ustring::compose(*on ? _("%1 on") : _("%1 off"), label));
            } else {
                draft.warnings.emplace_back(Glib::ustring::compose(_("%1 is unavailable here and will stay unchanged."), label));
            }
        }
    };

    if (auto const *value = find(common, "CompatibilityLevel")) {
        auto const *level = std::get_if<double>(value);
        if (!level || !std::isfinite(*level) || *level <= 0) {
            invalid("CompatibilityLevel");
        } else if ((*level == 1.7 && available.pdf17) || *level == 2.0) {
            settings.version = *level == 1.7 ? "PDF-1.7" : "PDF-2.0";
            copied(*level == 1.7 ? _("PDF 1.7 compatibility") : _("PDF 2.0 compatibility"));
        } else {
            draft.warnings.emplace_back(Glib::ustring::compose(
                _("PDF %1 is unavailable here. Compatibility will stay at %2."), *level, settings.version));
        }
    }
    flag(common, "CompressPages", _("Compress text and line art"), settings.compress_content, available.compression, true);
    flag(common, "DoThumbnails", _("Embed page thumbnails"), settings.thumbnails, available.thumbnails);
    flag(common, "Optimize", _("Fast Web View"), settings.fast_web_view, available.web);
    flag(suite, "IncludeHyperlinks", _("Preserve hyperlinks"), settings.hyperlinks);
    flag(suite, "IncludeLayers", _("Preserve visible layers"), settings.layers);
    flag(suite, "AddCropMarks", _("Trim marks"), settings.trim_marks);
    flag(suite, "AddRegMarks", _("Registration marks"), settings.registration_marks);
    flag(suite, "AddColorBars", _("CMYK colour bar"), settings.colour_bar, available.bars);
    flag(suite, "AddPageInfo", _("Page information"), settings.page_information, available.info);
    // The number of skipped settings alone wouldn't show that a requested mark won't print.
    if (auto const *value = find(suite, "AddBleedMarks"); value && *value == Value(true)) {
        draft.warnings.emplace_back(_("Bleed marks are unavailable here and will be left out."));
    }

    bool rounded = false;
    auto distance = [&](char const *key, char const *label, double min, double max, double &setting) {
        if (auto value = find(suite, key)) {
            auto n = std::get_if<double>(value);
            if (!n || !std::isfinite(*n) || *n < min || *n > max) {
                invalid(key);
            } else {
                setting = points(*n, rounded);
                copied(Glib::ustring::compose(_("%1 %2 pt"), label, setting));
            }
        }
    };
    distance("MarksOffset", _("Printer’s mark offset"), 0, 144, settings.trim_mark_offset);
    distance("MarksWeight", _("Trim mark weight"), 0.1, 2, settings.trim_mark_weight);

    // Adobe stores top, left, bottom, right. PROOF uses clockwise order from the top.
    auto const *use = find(suite, "UseDocumentBleed");
    auto const *document = use ? std::get_if<bool>(use) : nullptr;
    auto const *offset = find(suite, "BleedOffset");
    auto const *sides = offset ? std::get_if<std::vector<double>>(offset) : nullptr;
    if (use && !document) {
        invalid("UseDocumentBleed");
    } else if (document && *document) {
        settings.page_bleed = true;
        copied(_("Use document bleed"));
    } else if (offset) {
        if (!sides || sides->size() != 4 || !std::all_of(sides->begin(), sides->end(), [](double n) {
                return std::isfinite(n) && n >= 0 && n <= 432;
            })) {
            invalid("BleedOffset");
        } else {
            auto &[top, right, bottom, left] = settings.custom_bleed;
            top = points((*sides)[0], rounded);
            left = points((*sides)[1], rounded);
            bottom = points((*sides)[2], rounded);
            right = points((*sides)[3], rounded);
            settings.page_bleed = false;
            copied(Glib::ustring::compose(_("Bleed in points, top %1, right %2, bottom %3, left %4"),
                                          top, right, bottom, left));
            if (use) --draft.skipped;
        }
    } else if (document) {
        draft.warnings.emplace_back(_("No custom bleed amounts were supplied. Bleed will stay unchanged."));
    }

    if (rounded) draft.warnings.emplace_back(_("The amounts shown have been rounded to the nearest 0.01 pt."));
    if (settings.text == "LaTeX") {
        draft.warnings.emplace_back(_("LaTeX keeps its own rules for bleed, marks, compression and page previews."));
    }
    if (!draft.error.empty()) {
        draft.settings = current;
        draft.choices.clear();
        draft.warnings.clear();
    }
    return draft;
}

} // namespace Inkscape::UI::Dialog::JobOptions

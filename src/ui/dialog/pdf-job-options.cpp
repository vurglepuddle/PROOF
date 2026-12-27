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

template <typename T>
bool holds(Fields const &fields, char const *key)
{
    auto const *value = find(fields, key);
    return value && std::holds_alternative<T>(*value);
}

// Press requests PROOF has no choice for, one warning per group. Only these direct Common keys
// count, with a value of the documented type. The warnings never repeat what the file says.
void warn_press_requests(Fields const &common, std::vector<Glib::ustring> &warnings)
{
    auto const on = [&](char const *key) {
        auto const *value = find(common, key);
        return value && *value == Value(true);
    };
    // The Common setting takes precedence over the older individual flags,
    // including when the selected standard is explicitly /None.
    if (common.contains("CheckCompliance") ? holds<Request>(common, "CheckCompliance")
                                           : on("PDFX1aCheck") || on("PDFX3Check")) {
        warnings.emplace_back(_("This file asks for a PDF standard, such as PDF/X or PDF/A. "
                                "That request will be left out."));
    }
    if (holds<Request>(common, "ColorConversionStrategy") || holds<Request>(common, "ColorSettingsFile") ||
        holds<Request>(common, "PDFXOutputIntentProfile") || holds<Request>(common, "PDFXOutputConditionIdentifier")) {
        warnings.emplace_back(_("Color management or output profile settings in this file will be left out."));
    }
    // PROOF has no matching choice for either value of these two flags.
    if (holds<bool>(common, "EmbedAllFonts") || holds<bool>(common, "SubsetFonts") ||
        holds<double>(common, "MaxSubsetPct") || holds<Request>(common, "AlwaysEmbed") ||
        holds<Request>(common, "NeverEmbed")) {
        warnings.emplace_back(_("Font embedding or subsetting settings in this file will be left out."));
    }
}

// Adobe has the same four Common settings for color and for grayscale pictures. Each kind is
// read from its own keys only, so neither fills in for the other.
struct Sampling {
    char const *flag, *type, *resolution, *threshold;
    // Whole sentences for each kind, as they can't be put together from parts in every language.
    char const *off, *reduced, *unset, *kept, *unchanged;
};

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
    warn_press_requests(common, draft.warnings);
    // Adobe's image filters and their quality are never copied. A JPEG quality that is already on stays on
    // whatever the file says about pictures, so name each one here, before Apply.
    auto const keeps_jpeg = [&](std::string const &quality, char const *warning) {
        if (quality == "off" || settings.text == "LaTeX") return;
        draft.warnings.emplace_back(Glib::ustring::compose(warning, quality));
    };
    if (available.jpeg_rgb) {
        keeps_jpeg(settings.jpeg_rgb, _("Lossy JPEG compression will stay on at quality %1 for eligible RGB PNGs."));
    }
    if (available.jpeg_gray) {
        keeps_jpeg(settings.jpeg_gray, _("Lossy JPEG compression will stay on at quality %1 for eligible grayscale PNGs."));
    }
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
    // Image reduction throws away detail. Copy a complete match to the option
    // the user can choose manually. A fragment must never turn it on.
    // Tells whether the file turns the reduction on.
    auto sampling = [&](Sampling const &kind, bool offered, std::string &setting) {
        auto const flag = find(common, kind.flag);
        auto const mode = find(common, kind.type);
        auto const resolution = find(common, kind.resolution);
        auto const threshold = find(common, kind.threshold);
        auto const reject = [&](char const *key) {
            invalid(key);
            return false;
        };
        // A reduction that is already on stays on unless the file replaces it, so give its actual numbers.
        // Nothing is reduced by a writer without the option, with LaTeX or at a saved size that isn't offered.
        RgbSize const *active = nullptr;
        if (offered && settings.text != "LaTeX") {
            for (auto const &size : RGB_SIZES) {
                if (setting == size.ppi) active = &size;
            }
        }
        if (!flag && !mode && !resolution && !threshold) {
            if (active) draft.warnings.emplace_back(Glib::ustring::compose(kind.unset, active->above, active->ppi));
            return false;
        }

        auto const on = flag ? std::get_if<bool>(flag) : nullptr;
        auto const method = mode ? std::get_if<DownsampleType>(mode) : nullptr;
        if (flag && !on) return reject(kind.flag);
        if ((on && !*on) || (method && *method == DownsampleType::None)) {
            // The other parameters are inactive. Keep those in the skipped count.
            setting = "off";
            copied(kind.off);
            if (on && method && *method == DownsampleType::None) --draft.skipped;
            return false;
        }
        if (mode && !method) return reject(kind.type);
        auto const ppi = resolution ? std::get_if<double>(resolution) : nullptr;
        auto const ratio = threshold ? std::get_if<double>(threshold) : nullptr;
        if (resolution && (!ppi || !std::isfinite(*ppi) || *ppi < 9 || *ppi > 2400 || std::trunc(*ppi) != *ppi)) {
            return reject(kind.resolution);
        }
        if (threshold && (!ratio || !std::isfinite(*ratio) || *ratio < 1 || *ratio > 10)) {
            return reject(kind.threshold);
        }
        if (offered && settings.text != "LaTeX" && on && method && *method == DownsampleType::Bicubic && ppi && ratio) {
            auto const target = std::to_string(static_cast<int>(*ppi));
            for (auto size : RGB_SIZES) {
                if (target != size.ppi || *ratio != double(size.above) / *ppi) continue;
                setting = target;
                copied(Glib::ustring::compose(kind.reduced, target, size.above));
                draft.skipped -= 3; // Four explicit fields describe this one choice.
                return true;
            }
        }
        draft.warnings.emplace_back(active ? Glib::ustring::compose(kind.kept, active->above, active->ppi)
                                           : Glib::ustring(kind.unchanged));
        return false;
    };
    bool const reduces_rgb = sampling({
        .flag = "DownsampleColorImages",
        .type = "ColorImageDownsampleType",
        .resolution = "ColorImageResolution",
        .threshold = "ColorImageDownsampleThreshold",
        .off = _("Downsample RGB PNGs off"),
        .reduced = _("Bicubic downsampling of RGB PNGs to %1 ppi above %2 ppi"),
        .unset = _("This file does not set color image downsampling. Eligible RGB PNGs above %1 ppi will still be "
                   "reduced to %2 ppi."),
        .kept = _("PROOF cannot copy this combination of color image settings here. Eligible RGB PNGs above %1 ppi "
                  "will still be reduced to %2 ppi."),
        .unchanged = _("PROOF cannot copy this combination of color image settings here. "
                       "RGB PNG downsampling will stay unchanged."),
    }, available.downsample_rgb, settings.downsample_rgb);
    bool const reduces_gray = sampling({
        .flag = "DownsampleGrayImages",
        .type = "GrayImageDownsampleType",
        .resolution = "GrayImageResolution",
        .threshold = "GrayImageDownsampleThreshold",
        .off = _("Downsample grayscale PNGs off"),
        .reduced = _("Bicubic downsampling of grayscale PNGs to %1 ppi above %2 ppi"),
        .unset = _("This file does not set grayscale image downsampling. Eligible grayscale PNGs above %1 ppi will "
                   "still be reduced to %2 ppi."),
        .kept = _("PROOF cannot copy this combination of grayscale image settings here. Eligible grayscale PNGs above "
                  "%1 ppi will still be reduced to %2 ppi."),
        .unchanged = _("PROOF cannot copy this combination of grayscale image settings here. "
                       "Grayscale PNG downsampling will stay unchanged."),
    }, available.downsample_gray, settings.downsample_gray);
    // Most files set both kinds, so say this once.
    if (reduces_rgb && reduces_gray) {
        draft.warnings.emplace_back(_("Downsampling removes detail. It applies only to eligible opaque "
                                      "8-bit RGB and grayscale PNGs without a color profile."));
    } else if (reduces_rgb) {
        draft.warnings.emplace_back(_("Downsampling removes detail. It applies only to eligible opaque "
                                      "8-bit RGB PNGs without a color profile."));
    } else if (reduces_gray) {
        draft.warnings.emplace_back(_("Downsampling removes detail. It applies only to eligible opaque "
                                      "8-bit grayscale PNGs without a color profile."));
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
    flag(suite, "AddBleedMarks", _("Bleed marks"), settings.bleed_marks, available.bleed_marks);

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
    distance("MarksWeight", _("Trim and bleed mark weight"), 0.1, 2, settings.trim_mark_weight);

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
    // The writer draws bleed marks only where there is some bleed, so four zeroes leave them out on every page.
    // The file can ask for the marks, or take the bleed away from marks that are already on. The choice itself
    // is kept for when there is a bleed again. With document bleed it depends on each page, not on this file.
    if ((offset || find(suite, "AddBleedMarks")) && available.bleed_marks && settings.bleed_marks &&
        settings.trim_only()) {
        draft.warnings.emplace_back(_("No bleed marks will be drawn, because the bleed is 0 pt on every side."));
    }

    if (rounded) draft.warnings.emplace_back(_("The amounts shown have been rounded to the nearest 0.01 pt."));
    if (settings.text == "LaTeX") {
        draft.warnings.emplace_back(_("LaTeX keeps its own rules for bleed, marks, compression and page previews, "
                                      "and never uses Fast Web View."));
    }
    if (!draft.error.empty()) {
        draft.settings = current;
        draft.choices.clear();
        draft.warnings.clear();
    }
    return draft;
}

} // namespace Inkscape::UI::Dialog::JobOptions

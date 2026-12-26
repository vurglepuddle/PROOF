// SPDX-License-Identifier: GPL-2.0-or-later
/** @file PROOF's PDF export options, shared by saving and the Export panel. */

#include "export-pdf-dialog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/dialog.h>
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
#include "extension/internal/pdfoutput/trim-marks.h"
#include "extension/output.h"
#include "inkscape.h"
#include "ui/dialog-run.h"

namespace Inkscape::UI::Dialog {

namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;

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
    settings.trim_marks = output.get_param_bool("trimMarks", false);
    settings.trim_mark_offset = TrimMarks::offset(output.get_param_float("trimMarkOffset", TrimMarks::OFFSET));
    settings.trim_mark_weight = TrimMarks::weight(output.get_param_float("trimMarkWeight", TrimMarks::WEIGHT));
    settings.registration_marks = output.get_param_bool("registrationMarks", false);
    settings.hyperlinks = output.get_param_bool("preserveHyperlinks", true);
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
    output.set_param_bool("trimMarks", trim_marks);
    output.set_param_float("trimMarkOffset", TrimMarks::offset(trim_mark_offset));
    output.set_param_float("trimMarkWeight", TrimMarks::weight(trim_mark_weight));
    output.set_param_bool("registrationMarks", registration_marks);
    output.set_param_bool("preserveHyperlinks", hyperlinks);
    output.set_param_bool("blurToBitmap", rasterize);
    output.set_param_int("resolution", std::clamp(resolution, 1, 10000));
}

bool PdfExportSettings::is_modified(PdfExportSettings const &preset) const
{
    // Two sizes are the same if the window shows them with the same two decimals. Stepping one up and
    // down again may not give back exactly the number it had.
    auto differ = [](double a, double b) { return std::abs(a - b) >= 0.005; };
    return version != preset.version || text != preset.text || strokes != preset.strokes ||
           rasterize != preset.rasterize || (rasterize && resolution != preset.resolution) ||
           page_bleed != preset.page_bleed || hyperlinks != preset.hyperlinks ||
           trim_marks != preset.trim_marks || registration_marks != preset.registration_marks ||
           ((trim_marks || registration_marks) && differ(trim_mark_offset, preset.trim_mark_offset)) ||
           (trim_marks && differ(trim_mark_weight, preset.trim_mark_weight));
}

namespace {

Gtk::Label *label(Glib::ustring const &text)
{
    auto widget = Gtk::make_managed<Gtk::Label>(text);
    widget->set_xalign(0);
    widget->set_wrap();
    return widget;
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

class ExportPdfDialog : public Gtk::Dialog
{
public:
    ExportPdfDialog(Extension::Output &output, bool settings)
        : Gtk::Dialog(_("Export PDF"), true)
        , _settings(PdfExportSettings::load(output))
        , _defaults(PdfExportSettings::defaults(output))
    {
        set_name("ExportPdfDialog");
        _css = Gtk::CssProvider::create();
        _css->load_from_data("#ExportPdfDialog, #ExportPdfDialog * { border-radius: 0; }");
        Gtk::StyleContext::add_provider_for_display(get_display(), _css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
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
        _preset.append("default", _("[PROOF Default]"));
        _preset.set_active_id("default");
        _preset.set_hexpand();
        // Without this the wheel could choose the preset, and drop every change, in passing.
        auto wheel = Gtk::EventControllerScroll::create();
        wheel->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
        wheel->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        wheel->signal_scroll().connect([](double, double) { return true; }, false);
        _preset.add_controller(wheel);
        auto preset_label = label(_("PDF _Preset:"));
        preset_label->set_use_underline();
        preset_label->set_mnemonic_widget(_preset);
        auto standard = Gtk::make_managed<Gtk::ComboBoxText>();
        standard->append(_("None"));
        standard->set_active(0);
        standard->set_sensitive(false);
        standard->set_hexpand();
        top->attach(*preset_label, 0, 0);
        top->attach(_preset, 1, 0, 3, 1);
        top->attach(*label(_("Standard:")), 0, 1);
        top->attach(*standard, 1, 1);
        top->attach(*label(_("Compatibility:")), 2, 1);
        top->attach(_compatibility, 3, 1);
        _compatibility.set_name("PdfCompatibility");
        if (output.get_param_optiongroup_contains("PDFversion", "PDF-1.7")) {
            _compatibility.append("PDF-1.7", _("Acrobat 8 (PDF 1.7)"));
        }
        _compatibility.append("PDF-2.0", _("PDF 2.0"));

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
            _pages.add(*page, std::to_string(i));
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
        _description.set_editable(false);
        _description.set_cursor_visible(false);
        _description.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
        _description.set_margin(6);
        scroll->set_child(_description);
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
        options.append(_hyperlinks);
        options.append(*label(_("Editing capabilities, viewing after saving, layers, thumbnails and Fast Web View options will come in later versions.")));
        pages[1]->append(*label(_("Image downsampling, compression and quality options will come in later versions.")));
        auto &bleed = group(*pages[2], _("Bleed"));
        _bleed.set_name("PdfUsePageBleed");
        _bleed.set_label(_("Include _document bleed"));
        _bleed.set_use_underline();
        bleed.append(_bleed);
        _bleed_detail.set_xalign(0);
        _bleed_detail.set_wrap();
        bleed.append(_bleed_detail);
        bleed.append(*label(_("Set the bleed amounts for each page with the Page tool. This option does not extend your artwork.")));
        auto &marks = group(*pages[2], _("Printer's Marks"));
        _marks.set_name("PdfTrimMarks");
        _marks.set_label(_("_Trim marks"));
        _marks.set_use_underline();
        _registration.set_name("PdfRegistrationMarks");
        _registration.set_label(_("_Registration marks"));
        _registration.set_use_underline();
        // Side by side, so the second option takes no row of its own.
        auto kinds = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 18);
        kinds->append(_marks);
        kinds->append(_registration);
        marks.append(*kinds);
        auto add_size = [](Gtk::Box &row, Glib::ustring const &text, char const *name, Gtk::SpinButton &size) {
            auto title = label(text);
            title->set_use_underline();
            title->set_mnemonic_widget(size);
            size.set_name(name);
            size.set_digits(2);
            size.set_numeric();
            size.set_width_chars(6);
            row.append(*title);
            row.append(size);
            row.append(*label(_("pt")));
        };
        add_size(_mark_sizes, _("_Offset"), "PdfTrimMarkOffset", _mark_offset);
        _mark_offset.set_range(0, 144);
        _mark_offset.set_increments(1, 10);
        add_size(_weight_size, _("Trim mark _weight"), "PdfTrimMarkWeight", _mark_weight);
        _mark_weight.set_range(0.1, 2);
        _mark_weight.set_increments(0.05, 0.25);
        _weight_size.set_margin_start(12);
        _mark_sizes.append(_weight_size);
        marks.append(_mark_sizes);
        _marks_detail.set_xalign(0);
        _marks_detail.set_wrap();
        marks.append(_marks_detail);
        pages[3]->append(*label(_("Color conversion, profiles and output intent options will come in later versions.")));

        auto text_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        text_row->append(*label(_("Text:")));
        _text.set_name("PdfTextMode");
        _text.append("embed", _("Embed fonts"));
        _text.append("paths", _("Convert to outlines"));
        _text.append("LaTeX", _("Omit text, write a LaTeX file"));
        _text.set_hexpand();
        text_row->append(_text);
        auto &outlines = group(*pages[4], _("Outlines"));
        outlines.append(*text_row);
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
        effects->append(_resolution_preset);
        _resolution.set_name("PdfResolution");
        _resolution.set_range(1, 10000);
        _resolution.set_increments(1, 10);
        _resolution.set_digits(0);
        _resolution.set_numeric();
        _resolution.set_width_chars(5);
        _custom_resolution.append(_resolution);
        _custom_resolution.append(*label(_("ppi")));
        effects->append(_custom_resolution);
        effects_group.append(*effects);
        pages[5]->append(*label(_("Passwords and permissions aren't offered.")));
        _summary.set_name("PdfSummary");
        _summary.set_xalign(0);
        _summary.set_yalign(0);
        _summary.set_wrap();
        pages[6]->append(_summary);

        _sections.signal_row_selected().connect([this](Gtk::ListBoxRow *row) {
            if (row) _pages.set_visible_child(std::to_string(row->get_index()));
        });
        _sections.select_row(*_sections.get_row_at_index(0));
        set_controls(_settings);
        _preset.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::choose_preset));
        _compatibility.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _text.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _strokes.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _hyperlinks.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _bleed.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _marks.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _registration.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _mark_offset.signal_value_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _mark_weight.signal_value_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _rasterize.signal_toggled().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _resolution_preset.signal_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        _resolution.signal_value_changed().connect(sigc::mem_fun(*this, &ExportPdfDialog::update));
        update();

        auto buttons = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
        buttons->set_halign(Gtk::Align::END);
        buttons->set_margin_top(0);
        auto save = Gtk::make_managed<Gtk::Button>(settings ? _("OK") : _("Save PDF"));
        auto cancel = Gtk::make_managed<Gtk::Button>(_("Cancel"));
        save->set_name("PdfSave");
        cancel->set_name("PdfCancel");
        for (auto button : {save, cancel}) {
            button->set_size_request(90, -1);
            button->add_css_class("dialog-cmd-button");
            buttons->append(*button);
        }
        save->signal_clicked().connect([this] {
            _resolution.update();
            _mark_offset.update();
            _mark_weight.update();
            update();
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

    PdfExportSettings const &settings() const { return _settings; }

private:
    /// Put every option in its control, also in those that are hidden just now.
    void set_controls(PdfExportSettings const &settings)
    {
        _compatibility.set_active_id(settings.version);
        _text.set_active_id(settings.text);
        _strokes.set_active(settings.strokes);
        _hyperlinks.set_active(settings.hyperlinks);
        _bleed.set_active(settings.page_bleed);
        _marks.set_active(settings.trim_marks);
        _registration.set_active(settings.registration_marks);
        _mark_offset.set_value(settings.trim_mark_offset);
        _mark_weight.set_value(settings.trim_mark_weight);
        _rasterize.set_active(settings.rasterize);
        auto const dpi = settings.resolution;
        _resolution_preset.set_active_id(dpi == 72 || dpi == 150 || dpi == 300 ? std::to_string(dpi) : "other");
        _resolution.set_value(dpi);
    }

    /// Go back to the preset when it is chosen from the list. Like any edit, only OK stores it.
    void choose_preset()
    {
        if (!_modified || _preset.get_active_id() != "default") return;
        _restoring = true;
        set_controls(_defaults);
        _restoring = false;
        update();
    }

    /// Say whether the settings are still the preset's. The list is left alone until that changes.
    void show_preset()
    {
        bool const modified = _settings.is_modified(_defaults);
        if (modified == _modified) return;
        _modified = modified;
        if (modified && _preset.get_model()->children().size() < 2) {
            _preset.append("modified", _("[PROOF Default] (Modified)"));
        }
        _preset.set_active_id(modified ? "modified" : "default");
        if (modified) return;
        // Choosing the preset leads here too. Let the list finish with that before it loses a row.
        _remove_modified = Glib::signal_idle().connect([this] {
            if (!_modified) _preset.remove_text(1);
            return false;
        });
    }

    void update()
    {
        if (_restoring) return;
        _settings.version = _compatibility.get_active_id();
        _settings.text = _text.get_active_id();
        _settings.strokes = _strokes.get_active();
        _settings.hyperlinks = _hyperlinks.get_active();
        _settings.page_bleed = _bleed.get_active();
        bool const latex = _settings.text == "LaTeX";
        _bleed.set_visible(!latex);
        _trim_warning.set_visible(!latex && !_settings.page_bleed);
        auto const bleed_description = latex
            ? _("LaTeX always uses the document bleed to align the text overlay.")
            : _settings.page_bleed
                ? _("Each PDF page includes its document bleed, if set.")
                : _("This PDF will stop at the trim edge. Did you mean to leave out the bleed?");
        _bleed_detail.set_text(bleed_description);
        _settings.trim_marks = _marks.get_active();
        _settings.trim_mark_offset = _mark_offset.get_value();
        _settings.trim_mark_weight = _mark_weight.get_value();
        _settings.registration_marks = _registration.get_active();
        bool const trim = !latex && _settings.trim_marks;
        bool const registration = !latex && _settings.registration_marks;
        _marks.set_visible(!latex);
        _registration.set_visible(!latex);
        _mark_sizes.set_visible(trim || registration);
        _weight_size.set_visible(trim);
        _marks_detail.set_text(latex
            ? Glib::ustring(_("A PDF with a LaTeX text overlay has no printer's marks."))
            : Glib::ustring::compose(
                _("Each corner gets two Roman trim marks, %2 pt long and %3 pt thick. Registration targets sit "
                  "at the middle of each side. Marks start at least %1 pt from trim and clear the bleed. "
                  "Only pages can have marks."),
                _settings.trim_mark_offset, TrimMarks::LENGTH, _settings.trim_mark_weight));
        _settings.rasterize = _rasterize.get_active();
        auto const preset = _resolution_preset.get_active_id();
        bool const custom = preset == "other";
        _settings.resolution = custom ? _resolution.get_value_as_int() : std::stoi(preset.raw());
        _custom_resolution.set_visible(custom);
        _resolution_preset.set_sensitive(_settings.rasterize);
        _resolution.set_sensitive(_settings.rasterize);
        bool const pdf17 = _settings.version == "PDF-1.7";
        _description.get_buffer()->set_text(pdf17
            ? _("Creates PDF 1.7 files that open in Illustrator and in Acrobat and Adobe Reader 8 and later.")
            : _("Creates PDF 2.0 files. Illustrator 29 can't open them; Acrobat and Adobe Reader open them."));
        Glib::ustring text = _("Compatibility:") + Glib::ustring(" ") + _compatibility.get_active_text() + "\n" +
            _("Text:") + Glib::ustring(" ") + _text.get_active_text() + "\n";
        text += _settings.strokes ? _("Strokes: Convert to outlines\n") : _("Strokes: Keep strokes\n");
        text += _settings.rasterize
            ? Glib::ustring::compose(_("Rasterize filter effects at %1 ppi"), _settings.resolution)
            : _("Filter effects are not rasterized.");
        text += Glib::ustring("\n") + bleed_description;
        if (trim) {
            text += "\n" + Glib::ustring::compose(_("Trim marks with %1 pt offset and %2 pt weight"),
                                                  _settings.trim_mark_offset, _settings.trim_mark_weight);
        }
        if (registration) {
            text += "\n" + Glib::ustring::compose(_("Registration marks with %1 pt offset"), _settings.trim_mark_offset);
        }
        if (!trim && !registration) text += "\n" + Glib::ustring(_("No printer’s marks"));
        text += "\n" + Glib::ustring(_settings.hyperlinks ? _("Preserve hyperlinks") : _("Do not preserve hyperlinks"));
        if (!pdf17) text += "\n\n" + Glib::ustring(_("PDF 2.0 cannot be opened in Illustrator 29."));
        if (_settings.text == "paths") text += "\n\n" + Glib::ustring(_("Text will be converted to outlines."));
        if (_settings.text == "LaTeX") text += "\n\n" + Glib::ustring(_("Text will be omitted from the PDF and written to a LaTeX file."));
        if (_settings.strokes) text += "\n\n" + Glib::ustring(_("Strokes will be converted to outlines."));
        _summary.set_text(text);
        _summary_title->set_text(_settings.has_warnings() ? _("Summary!") : _("Summary"));
        show_preset();
    }

    PdfExportSettings _settings;
    PdfExportSettings const _defaults;
    bool _modified = false;
    bool _restoring = false;
    Glib::RefPtr<Gtk::CssProvider> _css;
    Gtk::ComboBoxText _preset;
    sigc::scoped_connection _remove_modified;
    Gtk::ComboBoxText _compatibility;
    Gtk::ComboBoxText _text;
    Gtk::CheckButton _strokes;
    Gtk::CheckButton _hyperlinks;
    Gtk::CheckButton _bleed;
    Gtk::Box _trim_warning{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Label _bleed_detail;
    Gtk::CheckButton _marks;
    Gtk::CheckButton _registration;
    Gtk::Box _mark_sizes{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Box _weight_size{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::SpinButton _mark_offset;
    Gtk::SpinButton _mark_weight;
    Gtk::Label _marks_detail;
    Gtk::CheckButton _rasterize;
    Gtk::ComboBoxText _resolution_preset;
    Gtk::Box _custom_resolution{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::SpinButton _resolution;
    Gtk::ListBox _sections;
    Gtk::Stack _pages;
    Gtk::TextView _description;
    Gtk::Label _summary;
    Gtk::Label *_summary_title = nullptr;
};

} // namespace

bool export_pdf_dialog(Extension::Output &output, bool settings)
{
    ExportPdfDialog dialog(output, settings);
    if (UI::dialog_run(dialog) != Gtk::ResponseType::OK) return false;
    dialog.settings().apply(output);
    return true;
}

} // namespace Inkscape::UI::Dialog

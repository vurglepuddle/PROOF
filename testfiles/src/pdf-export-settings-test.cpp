// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <algorithm>
#include <functional>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <giomm/file.h>
#include <glib/gstdio.h>
#include <glibmm/fileutils.h>
#include <glibmm/i18n.h>
#include <glibmm/miscutils.h>
#include <glibmm/main.h>
#include <gtk/gtk.h>
#include <gtkmm/button.h>
#include <gtkmm/cellrenderertext.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/dialog.h>
#include <gtkmm/entry.h>
#include <gtkmm/frame.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/textview.h>

#include "colors/cms/profile.h"
#include "colors/document-cms.h"
#include "colors/spaces/enum.h"
#include "document.h"
#include "extension/db.h"
#include "extension/implementation/implementation.h"
#include "extension/internal/pdfoutput/page-bleed.h"
#include "extension/internal/pdfoutput/pdf-output.h"
#include "extension/internal/pdfoutput/trim-marks.h"
#include "extension/output.h"
#include "extension/system.h"
#include "inkscape.h"
#include "preferences.h"
#include "ui/dialog/export-pdf-dialog.h"
#include "ui/dialog/pdf-job-options-dialog.h"
#include "ui/dialog/pdf-viewer.h"
#include "ui/dialog/export-window/state.h"
#include "ui/util.h"
#include "util/scope_exit.h"
#include "xml/repr.h"

namespace {
using namespace Inkscape;
using UI::Dialog::PdfExportSettings;
using UI::Dialog::PdfPresets;
namespace PageBleed = Extension::Internal::PdfBuilder::PageBleed;
constexpr char const *PRESETS = "/dialogs/export/pdf/presets";
constexpr char const *MIGRATED = "/dialogs/export/pdf/compatibility_migrated";
constexpr char const *VERSION = "/extensions/org.inkscape.output.pdf.capypdf.PDFversion";

/// Settings with every option different from the factory settings.
PdfExportSettings changed_settings()
{
    PdfExportSettings settings;
    settings.version = "PDF-2.0";
    settings.text = "paths";
    settings.strokes = true;
    settings.rasterize = false;
    settings.resolution = 450;
    settings.page_bleed = false;
    settings.custom_bleed = {3, 6.5, 9.25, 12};
    settings.trim_marks = true;
    settings.bleed_marks = true;
    settings.trim_mark_offset = 12.5;
    settings.trim_mark_weight = 0.4;
    settings.registration_marks = true;
    settings.colour_bar = true;
    settings.page_information = true;
    settings.hyperlinks = false;
    settings.layers = false;
    settings.thumbnails = true;
    settings.fast_web_view = true;
    settings.compress_content = false;
    settings.rgb_prediction = true;
    settings.mono_png_1bit = true;
    settings.keep_retained_gray_icc = true;
    settings.downsample_rgb = "150";
    settings.downsample_gray = "300";
    settings.jpeg_rgb = "80";
    settings.jpeg_gray = "60";
    return settings;
}

void expect_settings(PdfExportSettings const &actual, PdfExportSettings const &expected)
{
    EXPECT_EQ(actual.version, expected.version);
    EXPECT_EQ(actual.text, expected.text);
    EXPECT_EQ(actual.strokes, expected.strokes);
    EXPECT_EQ(actual.rasterize, expected.rasterize);
    EXPECT_EQ(actual.resolution, expected.resolution);
    EXPECT_EQ(actual.page_bleed, expected.page_bleed);
    EXPECT_EQ(actual.custom_bleed, expected.custom_bleed);
    EXPECT_EQ(actual.trim_marks, expected.trim_marks);
    EXPECT_EQ(actual.bleed_marks, expected.bleed_marks);
    EXPECT_DOUBLE_EQ(actual.trim_mark_offset, expected.trim_mark_offset);
    EXPECT_DOUBLE_EQ(actual.trim_mark_weight, expected.trim_mark_weight);
    EXPECT_EQ(actual.registration_marks, expected.registration_marks);
    EXPECT_EQ(actual.colour_bar, expected.colour_bar);
    EXPECT_EQ(actual.page_information, expected.page_information);
    EXPECT_EQ(actual.hyperlinks, expected.hyperlinks);
    EXPECT_EQ(actual.layers, expected.layers);
    EXPECT_EQ(actual.thumbnails, expected.thumbnails);
    EXPECT_EQ(actual.fast_web_view, expected.fast_web_view);
    EXPECT_EQ(actual.compress_content, expected.compress_content);
    EXPECT_EQ(actual.rgb_prediction, expected.rgb_prediction);
    EXPECT_EQ(actual.mono_png_1bit, expected.mono_png_1bit);
    EXPECT_EQ(actual.keep_retained_gray_icc, expected.keep_retained_gray_icc);
    EXPECT_EQ(actual.downsample_rgb, expected.downsample_rgb);
    EXPECT_EQ(actual.downsample_gray, expected.downsample_gray);
    EXPECT_EQ(actual.jpeg_rgb, expected.jpeg_rgb);
    EXPECT_EQ(actual.jpeg_gray, expected.jpeg_gray);
}

/// Every value in the preferences below a path, as it is stored.
std::map<std::string, std::string> stored_values(Glib::ustring const &path = "")
{
    auto prefs = Preferences::get();
    std::map<std::string, std::string> values;
    for (auto const &entry : prefs->getAllEntries(path)) values[entry.getPath().raw()] = entry.getString().raw();
    for (auto const &dir : prefs->getAllDirs(path)) values.merge(stored_values(dir));
    return values;
}

/// Would write 2400 as 2.400 and 12.75 as 12,75.
struct CommaNumbers : std::numpunct<char>
{
    char do_decimal_point() const override { return ','; }
    char do_thousands_sep() const override { return '.'; }
    std::string do_grouping() const override { return "\3"; }
};

/// The open window with a name, if there is one.
Gtk::Dialog *open_window(char const *name)
{
    for (auto window : Gtk::Window::list_toplevels()) {
        if (window && window->get_visible() && window->get_name() == name) return dynamic_cast<Gtk::Dialog *>(window);
    }
    return nullptr;
}

/// A control by its name, also one that is hidden just now.
template <typename T>
T *control(Gtk::Dialog &dialog, char const *name)
{
    return dynamic_cast<T *>(UI::find_widget_by_name(dialog, name, false));
}

bool click(Gtk::Dialog &dialog, char const *name)
{
    auto button = control<Gtk::Button>(dialog, name);
    bool const ready = button && button->is_sensitive();
    EXPECT_TRUE(ready) << name;
    if (ready) g_signal_emit_by_name(button->gobj(), "clicked");
    return ready;
}

using Work = std::function<void(Gtk::Dialog &)>;

/// Open the PDF options, work in them and close them with a button. Tells whether they were accepted.
bool run_dialog(char const *finish, Work const &work, std::function<bool()> const &open)
{
    bool done = false;
    auto callback = Glib::signal_timeout().connect([&] {
        auto dialog = open_window("ExportPdfDialog");
        if (!dialog) return true;
        work(*dialog);
        // Save may reject an unfinished entry. Don't leave the modal loop waiting for a correction.
        bool responded = false;
        auto response = dialog->signal_response().connect([&](int) { responded = true; });
        done = click(*dialog, finish);
        response.disconnect();
        if (!responded) dialog->response(Gtk::ResponseType::CANCEL);
        return false;
    }, 250);
    bool const accepted = open();
    callback.disconnect();
    EXPECT_TRUE(done);
    return accepted;
}

/// @arg settings - As from the Export window. Otherwise the button says that it saves the PDF.
bool run_options(Extension::Output &out, char const *finish, Work const &work, bool settings = true,
                 bool *view_this_save = nullptr)
{
    return run_dialog(finish, work, [&] { return UI::Dialog::export_pdf_dialog(out, settings, view_this_save); });
}

/// Press Save Preset and work in the window that asks for the name. It's cancelled if it is left open.
void ask_name(Gtk::Dialog &options, Work const &work, bool expect_open = true)
{
    bool asked = false;
    auto callback = Glib::signal_timeout().connect([&] {
        auto dialog = open_window("PdfPresetNameDialog");
        if (!dialog) return true;
        asked = true;
        work(*dialog);
        if (dialog->get_visible()) dialog->response(Gtk::ResponseType::CANCEL);
        return false;
    }, 100);
    click(options, "PdfSavePreset");
    callback.disconnect();
    EXPECT_EQ(asked, expect_open);
}

/// Press Manage and work in the window for the presets, and then in the one that asks before a preset is
/// removed. That one has to open only if there is work for it. Each is cancelled if it is left open.
void manage(Gtk::Dialog &options, Work const &work, Work const &confirm = {})
{
    bool managed = false, asked = false;
    auto callback = Glib::signal_timeout().connect([&] {
        auto dialog = open_window(managed ? "PdfRemovePresetDialog" : "PdfManagePresetsDialog");
        if (!dialog) return true;
        auto const &step = managed ? confirm : work;
        (managed ? asked : managed) = true;
        if (step) step(*dialog);
        if (dialog->get_visible()) dialog->response(Gtk::ResponseType::CANCEL);
        return !asked;
    }, 100);
    click(options, "PdfManagePresets");
    callback.disconnect();
    EXPECT_TRUE(managed);
    EXPECT_EQ(asked, bool(confirm));
}

class PdfPrefsImplementation : public Extension::Implementation::Implementation
{
public:
    unsigned calls = 0;
    bool settings = false;
    bool accepted = false;
    std::optional<bool> output_prefs(Extension::Output *, bool mode) override
    {
        ++calls;
        settings = mode;
        return accepted;
    }
};

class PdfExportSettingsTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!Application::exists()) Application::create(false);
        _gui = INKSCAPE.use_gui();
        INKSCAPE.use_gui(false);
        _migrated = Preferences::get()->getBool(MIGRATED);
        Preferences::get()->setBool(MIGRATED, false);
    }

    void TearDown() override
    {
        INKSCAPE.use_gui(_gui);
        Preferences::get()->setBool(MIGRATED, _migrated);
    }

    /// @arg thumbnails - Whether there is an option for them, which some builds don't have.
    /// @arg colour_bar - The same for the colour bar.
    /// @arg page_information - The same for the number and size printed above the page.
    /// @arg compression - Whether compression can be switched off.
    /// @arg fast_web_view - Whether the writer offers linearization.
    /// @arg rgb_prediction - Whether the writer can optimize opaque RGB pictures.
    /// @arg downsample_rgb - Whether the writer can reduce eligible RGB PNGs.
    /// @arg jpeg_rgb - Whether the writer offers JPEG compression.
    /// @arg bleed_marks - Whether the writer can add bleed marks.
    /// @arg downsample_gray - Whether the writer can reduce eligible grayscale PNGs.
    /// @arg jpeg_gray - Whether the writer offers JPEG compression for them.
    /// @arg mono_png_1bit - Whether the writer can keep eligible monochrome PNGs at 1 bit.
    /// @arg keep_retained_gray_icc - Whether the writer can reattach retained grayscale ICC profiles.
    Extension::Output *output(bool pdf17 = true, bool thumbnails = true, bool colour_bar = true,
                              bool page_information = true, bool compression = true, bool fast_web_view = true,
                              bool rgb_prediction = true, bool downsample_rgb = true, bool jpeg_rgb = true,
                              bool bleed_marks = true, bool downsample_gray = true, bool jpeg_gray = true,
                              bool mono_png_1bit = true, bool keep_retained_gray_icc = true)
    {
        static unsigned serial = 0;
        auto const id = "org.inkscape.test.pdf-options." + std::to_string(++serial);
        auto implementation = std::make_unique<PdfPrefsImplementation>();
        imp = implementation.get();
        std::string xml = "<inkscape-extension xmlns='http://www.inkscape.org/namespace/inkscape/extension'>"
            "<name>PDF options test</name><id>" + id + "</id>"
            "<param name='PDFversion' gui-text='Version' type='optiongroup'><option value='PDF-2.0'>PDF 2.0</option>";
        if (pdf17) xml += "<option value='PDF-1.7'>PDF 1.7</option>";
        xml += "</param><param name='textToPath' gui-text='Text' type='optiongroup'><option value='embed'>Embed</option>"
            "<option value='paths'>Paths</option><option value='LaTeX'>LaTeX</option></param>"
            "<param name='strokesToPath' gui-text='Strokes' type='bool'>false</param>"
            "<param name='usePageBleed' gui-text='Bleed' type='bool'>true</param>"
            "<param name='bleedTop' gui-text='Top' type='float' min='0' max='1440' precision='2'>0</param>"
            "<param name='bleedRight' gui-text='Right' type='float' min='0' max='1440' precision='2'>0</param>"
            "<param name='bleedBottom' gui-text='Bottom' type='float' min='0' max='1440' precision='2'>0</param>"
            "<param name='bleedLeft' gui-text='Left' type='float' min='0' max='1440' precision='2'>0</param>"
            "<param name='trimMarks' gui-text='Trim marks' type='bool'>false</param>"
            "<param name='trimMarkOffset' gui-text='Offset' type='float' min='0' max='144' precision='2'>6</param>"
            "<param name='trimMarkWeight' gui-text='Weight' type='float' min='0.1' max='2' precision='2'>0.25</param>"
            "<param name='registrationMarks' gui-text='Registration marks' type='bool'>false</param>"
            "<param name='preserveHyperlinks' gui-text='Hyperlinks' type='bool'>true</param>"
            "<param name='preserveLayers' gui-text='Layers' type='bool'>true</param>";
        if (thumbnails) xml += "<param name='embedThumbnails' gui-text='Thumbnails' type='bool'>false</param>";
        if (fast_web_view) xml += "<param name='fastWebView' gui-text='Fast Web View' type='bool'>false</param>";
        if (colour_bar) xml += "<param name='colourBars' gui-text='Colour bar' type='bool'>false</param>";
        if (page_information) xml += "<param name='pageInformation' gui-text='Page information' type='bool'>false</param>";
        if (bleed_marks) xml += "<param name='bleedMarks' gui-text='Bleed marks' type='bool'>false</param>";
        if (compression) xml += "<param name='compressContent' gui-text='Compression' type='bool'>true</param>";
        if (rgb_prediction) xml += "<param name='predictRgbImages' gui-text='RGB pictures' type='bool'>false</param>";
        if (mono_png_1bit) xml += "<param name='monoPng1Bit' gui-text='Monochrome PNGs' type='bool'>false</param>";
        if (keep_retained_gray_icc) {
            xml += "<param name='keepRetainedGrayIcc' gui-text='Retained gray ICC' type='bool'>false</param>";
        }
        if (downsample_rgb) xml += "<param name='downsampleRgb' gui-text='RGB reduction' type='optiongroup'>"
            "<option value='off'>Off</option><option value='96'>96</option>"
            "<option value='150'>150</option><option value='300'>300</option></param>";
        if (downsample_gray) xml += "<param name='downsampleGray' gui-text='Gray reduction' type='optiongroup'>"
            "<option value='off'>Off</option><option value='96'>96</option>"
            "<option value='150'>150</option><option value='300'>300</option></param>";
        if (jpeg_rgb) xml += "<param name='jpegRgb' gui-text='JPEG' type='optiongroup'>"
            "<option value='off'>Off</option><option value='95'>95</option>"
            "<option value='80'>80</option><option value='60'>60</option></param>";
        if (jpeg_gray) xml += "<param name='jpegGray' gui-text='Gray JPEG' type='optiongroup'>"
            "<option value='off'>Off</option><option value='95'>95</option>"
            "<option value='80'>80</option><option value='60'>60</option></param>";
        xml += "<param name='blurToBitmap' gui-text='Filters' type='bool'>true</param>"
            "<param name='resolution' gui-text='Resolution' type='int' min='1' max='10000'>300</param>"
            "<output><extension>.pdf</extension><mimetype>application/pdf</mimetype>"
            "<filetypename>PDF options test</filetypename></output></inkscape-extension>";
        Extension::build_from_mem(xml.c_str(), std::move(implementation));
        return dynamic_cast<Extension::Output *>(Extension::db.get(id.c_str()));
    }

    PdfPrefsImplementation *imp = nullptr;
    bool _gui = false;
    bool _migrated = false;
};

TEST_F(PdfExportSettingsTest, DocumentBleedReminderAndCancel)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    out->set_param_bool("usePageBleed", false);
    out->set_param_float("trimMarkOffset", 4.5);
    out->set_param_float("trimMarkWeight", 0.5);
    for (bool save : {false, true}) {
        bool seen = false;
        auto visit = [&] {
            for (auto window : Gtk::Window::list_toplevels()) {
                if (!window || !window->get_visible() || window->get_name() != "ExportPdfDialog") continue;
                auto dialog = dynamic_cast<Gtk::Dialog *>(window);
                ASSERT_TRUE(dialog);
                auto close = scope_exit([&] { if (!seen) dialog->response(Gtk::ResponseType::CANCEL); });
                auto named = [dialog](char const *name) { return UI::find_widget_by_name(*dialog, name, true); };
                auto reminder = named("PdfTrimWarning");
                auto fix = dynamic_cast<Gtk::Button *>(named("PdfIncludeBleed"));
                auto links = dynamic_cast<Gtk::CheckButton *>(named("PdfPreserveHyperlinks"));
                auto layers = dynamic_cast<Gtk::CheckButton *>(named("PdfPreserveLayers"));
                auto bleed = dynamic_cast<Gtk::CheckButton *>(named("PdfUsePageBleed"));
                auto marks = dynamic_cast<Gtk::CheckButton *>(named("PdfTrimMarks"));
                auto registration = dynamic_cast<Gtk::CheckButton *>(named("PdfRegistrationMarks"));
                auto mode = dynamic_cast<Gtk::ComboBoxText *>(named("PdfTextMode"));
                auto sections = dynamic_cast<Gtk::ListBox *>(named("PdfSections"));
                auto finish = dynamic_cast<Gtk::Button *>(named(save ? "PdfSave" : "PdfCancel"));
                ASSERT_TRUE(reminder && fix && links && layers && bleed && marks && registration && mode && sections &&
                            finish);
                // On in the second round too, as the first one was cancelled with them off.
                for (auto option : {links, layers}) {
                    EXPECT_TRUE(option->get_mapped() && option->get_active());
                    EXPECT_TRUE(option->get_use_underline() && option->get_label().find("_") != Glib::ustring::npos);
                }
                EXPECT_TRUE(layers->get_tooltip_text().find(
                    _("Linked PDFs can still contain hidden artwork even with switches off. "
                      "Remove sensitive content from the linked files before sharing.")) != Glib::ustring::npos);
                EXPECT_FALSE(marks->get_active() || registration->get_active());
                EXPECT_TRUE(marks->get_use_underline() && registration->get_use_underline());
                EXPECT_TRUE(reminder->get_mapped());
                EXPECT_TRUE(fix->get_mapped());
                EXPECT_GE(fix->get_height(), 22);
                EXPECT_FALSE(bleed->get_active());
                g_signal_emit_by_name(fix->gobj(), "clicked");
                EXPECT_TRUE(bleed->get_active());
                EXPECT_FALSE(reminder->get_visible());
                sections->select_row(*sections->get_row_at_index(2));
                EXPECT_TRUE(bleed->get_mapped());
                EXPECT_TRUE(marks->get_mapped() && registration->get_mapped());
                marks->set_active(true);
                EXPECT_FALSE(registration->get_active());
                auto offset = dynamic_cast<Gtk::SpinButton *>(named("PdfTrimMarkOffset"));
                auto weight = dynamic_cast<Gtk::SpinButton *>(named("PdfTrimMarkWeight"));
                auto summary = dynamic_cast<Gtk::Label *>(named("PdfSummary"));
                ASSERT_TRUE(offset && weight && summary);
                auto says = [summary](char const *choice) {
                    return summary->get_text().find("\n" + Glib::ustring(choice)) != Glib::ustring::npos;
                };
                EXPECT_TRUE(says(_("Preserve hyperlinks")));
                for (bool keep : {false, true, false}) {
                    links->set_active(keep);
                    EXPECT_EQ(says(_("Preserve hyperlinks")), keep);
                    EXPECT_EQ(says(_("Do not preserve hyperlinks")), !keep);
                }
                EXPECT_TRUE(says(_("Preserve visible layers")));
                for (bool keep : {false, true, false}) {
                    layers->set_active(keep);
                    EXPECT_EQ(says(_("Preserve visible layers")), keep);
                    EXPECT_EQ(says(_("Omit layer switches")), !keep);
                    EXPECT_FALSE(links->get_active());
                }
                // The second round shows that Cancel left the stored sizes alone.
                EXPECT_DOUBLE_EQ(offset->get_value(), 4.5);
                EXPECT_DOUBLE_EQ(weight->get_value(), 0.5);
                for (auto size : {offset, weight}) {
                    EXPECT_TRUE(size->is_visible());
                    EXPECT_TRUE(size->is_sensitive());
                    EXPECT_EQ(size->get_digits(), 2u);
                    EXPECT_FALSE(size->list_mnemonic_labels().empty());
                    int minimum, natural;
                    gtk_widget_measure(GTK_WIDGET(size->gobj()), GTK_ORIENTATION_VERTICAL, -1,
                                       &minimum, &natural, nullptr, nullptr);
                    EXPECT_GE(minimum, 22);
                }
                int width, natural;
                gtk_widget_measure(GTK_WIDGET(dialog->gobj()), GTK_ORIENTATION_HORIZONTAL, -1,
                                   &width, &natural, nullptr, nullptr);
                EXPECT_LE(width, dialog->get_width());
                int height;
                gtk_widget_measure(GTK_WIDGET(dialog->gobj()), GTK_ORIENTATION_VERTICAL, dialog->get_width(),
                                   &height, &natural, nullptr, nullptr);
                EXPECT_LE(height, dialog->get_height());
                double low = -1, high = -1;
                offset->get_range(low, high);
                EXPECT_DOUBLE_EQ(low, 0);
                EXPECT_DOUBLE_EQ(high, 144);
                weight->get_range(low, high);
                EXPECT_DOUBLE_EQ(low, 0.1);
                EXPECT_DOUBLE_EQ(high, 2);
                offset->set_value(7.25);
                weight->set_value(0.4);
                auto const gap = Glib::ustring::compose("%1", 7.25);
                auto const thickness = Glib::ustring::compose("%1", 0.4);
                EXPECT_TRUE(summary->get_text().find(gap) != Glib::ustring::npos);
                EXPECT_TRUE(summary->get_text().find(thickness) != Glib::ustring::npos);
                marks->set_active(false);
                EXPECT_TRUE(summary->get_text().find(gap) == Glib::ustring::npos);
                EXPECT_FALSE(offset->is_visible() || weight->is_visible());
                // Registration marks alone keep the offset. The weight is for trim marks.
                registration->set_active(true);
                EXPECT_FALSE(marks->get_active());
                EXPECT_TRUE(offset->is_visible());
                EXPECT_FALSE(weight->is_visible());
                EXPECT_TRUE(summary->get_text().find(gap) != Glib::ustring::npos);
                EXPECT_TRUE(summary->get_text().find(thickness) == Glib::ustring::npos);
                marks->set_active(true);
                EXPECT_TRUE(registration->get_active());
                EXPECT_TRUE(offset->is_visible() && weight->is_visible());
                EXPECT_TRUE(bleed->get_active());
                bleed->set_active(false);
                EXPECT_TRUE(reminder->get_visible());
                EXPECT_TRUE(marks->get_active());
                mode->set_active_id("LaTeX");
                EXPECT_FALSE(bleed->get_visible());
                EXPECT_FALSE(marks->get_visible() || registration->get_visible());
                EXPECT_FALSE(offset->is_visible() || weight->is_visible());
                EXPECT_FALSE(reminder->get_visible());
                // Unlike the marks, links and layers are still the user's choice with a LaTeX overlay.
                EXPECT_TRUE(links->get_visible() && links->is_sensitive());
                EXPECT_TRUE(layers->get_visible() && layers->is_sensitive());
                EXPECT_TRUE(says(_("Do not preserve hyperlinks")) && says(_("Omit layer switches")));
                mode->set_active_id("embed");
                EXPECT_FALSE(links->get_active() || layers->get_active());
                EXPECT_TRUE(bleed->get_visible());
                EXPECT_FALSE(bleed->get_active());
                EXPECT_TRUE(marks->get_visible() && registration->get_visible());
                EXPECT_TRUE(marks->get_active() && registration->get_active());
                EXPECT_TRUE(offset->is_visible() && weight->is_visible());
                EXPECT_DOUBLE_EQ(offset->get_value(), 7.25);
                EXPECT_DOUBLE_EQ(weight->get_value(), 0.4);
                bleed->set_active(true);
                // Typed but not confirmed with Enter. Saving has to take it up.
                offset->set_text("12");
                EXPECT_FALSE(out->get_param_bool("usePageBleed"));
                EXPECT_FALSE(out->get_param_bool("trimMarks"));
                EXPECT_FALSE(out->get_param_bool("registrationMarks"));
                EXPECT_TRUE(out->get_param_bool("preserveHyperlinks") && out->get_param_bool("preserveLayers"));
                EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkOffset"), 4.5);
                EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkWeight"), 0.5);
                seen = true;
                g_signal_emit_by_name(finish->gobj(), "clicked");
                return;
            }
            FAIL() << "PDF options did not open";
        };
        auto callback = Glib::signal_timeout().connect([&] { visit(); return false; }, 250);
        EXPECT_EQ(UI::Dialog::export_pdf_dialog(*out, true), save);
        callback.disconnect();
        EXPECT_TRUE(seen);
        EXPECT_EQ(out->get_param_bool("usePageBleed"), save);
        EXPECT_EQ(out->get_param_bool("trimMarks"), save);
        EXPECT_EQ(out->get_param_bool("registrationMarks"), save);
        EXPECT_EQ(out->get_param_bool("preserveHyperlinks"), !save);
        EXPECT_EQ(out->get_param_bool("preserveLayers"), !save);
        EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkOffset"), save ? 12 : 4.5);
        EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkWeight"), save ? 0.4 : 0.5);
    }
}

TEST_F(PdfExportSettingsTest, PresetShowsChangesAndRestoresEveryOption)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    // The list has only built-in presets, whatever has been saved here before.
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto const custom = changed_settings();
    auto const factory = PdfExportSettings::defaults(*out);
    custom.apply(*out);
    // The first round chooses the preset and cancels. The second chooses and saves it. The third
    // opens with it and is cancelled after some edits.
    for (int round : {1, 2, 3}) {
        SCOPED_TRACE(round);
        bool const save = round == 2;
        bool seen = false;
        auto visit = [&] {
            for (auto window : Gtk::Window::list_toplevels()) {
                if (!window || !window->get_visible() || window->get_name() != "ExportPdfDialog") continue;
                auto dialog = dynamic_cast<Gtk::Dialog *>(window);
                ASSERT_TRUE(dialog);
                auto close = scope_exit([&] { if (!seen) dialog->response(Gtk::ResponseType::CANCEL); });
                auto named = [dialog](char const *name) { return UI::find_widget_by_name(*dialog, name, true); };
                auto preset = dynamic_cast<Gtk::ComboBoxText *>(named("PdfPreset"));
                auto version = dynamic_cast<Gtk::ComboBoxText *>(named("PdfCompatibility"));
                auto resolution = dynamic_cast<Gtk::ComboBoxText *>(named("PdfResolutionPreset"));
                auto links = dynamic_cast<Gtk::CheckButton *>(named("PdfPreserveHyperlinks"));
                auto layers = dynamic_cast<Gtk::CheckButton *>(named("PdfPreserveLayers"));
                auto marks = dynamic_cast<Gtk::CheckButton *>(named("PdfTrimMarks"));
                auto finish = dynamic_cast<Gtk::Button *>(named(save ? "PdfSave" : "PdfCancel"));
                ASSERT_TRUE(preset && version && resolution && links && layers && marks && finish);
                auto modified = [preset] {
                    auto const text = preset->get_active_text();
                    EXPECT_TRUE(text == _("[PROOF Default]") || text == _("[PROOF Default] (Modified)")) << text.raw();
                    return text == _("[PROOF Default] (Modified)");
                };
                EXPECT_TRUE(preset->is_sensitive());
                EXPECT_FALSE(preset->list_mnemonic_labels().empty());
                EXPECT_EQ(modified(), round != 3);
                if (round != 3) {
                    auto offset = dynamic_cast<Gtk::SpinButton *>(named("PdfTrimMarkOffset"));
                    auto dpi = dynamic_cast<Gtk::SpinButton *>(named("PdfResolution"));
                    ASSERT_TRUE(offset && dpi);
                    // Typed but not confirmed. It has to go with the rest.
                    offset->set_text("20");
                    preset->grab_focus();
                    preset->set_active_id("default");
                    EXPECT_FALSE(modified());
                    EXPECT_TRUE(UI::contains_focus(*preset));
                    EXPECT_EQ(version->get_active_id(), "PDF-1.7");
                    EXPECT_EQ(resolution->get_active_id(), "300");
                    EXPECT_FALSE(dpi->is_visible());
                    EXPECT_TRUE(links->get_active() && layers->get_active());
                    EXPECT_FALSE(marks->get_active());
                    EXPECT_DOUBLE_EQ(offset->get_value(), 6);
                } else {
                    for (auto option : {links, layers}) {
                        for (bool keep : {false, true}) {
                            option->set_active(keep);
                            EXPECT_EQ(modified(), !keep);
                        }
                    }
                    for (auto id : {"PDF-2.0", "PDF-1.7"}) {
                        version->set_active_id(id);
                        ASSERT_EQ(version->get_active_id(), id);
                        EXPECT_EQ(modified(), id != factory.version);
                    }
                    resolution->set_active_id("150");
                    EXPECT_TRUE(modified());
                    // The same number is still the preset's when it is entered as another one.
                    resolution->set_active_id("other");
                    EXPECT_FALSE(modified());
                    auto dpi = dynamic_cast<Gtk::SpinButton *>(named("PdfResolution"));
                    ASSERT_TRUE(dpi);
                    for (int value : {301, 300}) {
                        dpi->set_value(value);
                        EXPECT_EQ(modified(), value == 301);
                    }
                    marks->set_active(true);
                    auto offset = dynamic_cast<Gtk::SpinButton *>(named("PdfTrimMarkOffset"));
                    ASSERT_TRUE(offset);
                    offset->set_value(9);
                    EXPECT_TRUE(modified());
                    // The size stays, but it does nothing without marks.
                    marks->set_active(false);
                    EXPECT_FALSE(modified());
                    links->set_active(false);
                    EXPECT_TRUE(modified());
                    EXPECT_EQ(preset->get_model()->children().size(), 4u);
                }
                // Nothing is stored before the window closes.
                expect_settings(PdfExportSettings::load(*out), round == 3 ? factory : custom);
                seen = true;
                g_signal_emit_by_name(finish->gobj(), "clicked");
                return;
            }
            FAIL() << "PDF options did not open";
        };
        auto callback = Glib::signal_timeout().connect([&] { visit(); return false; }, 250);
        EXPECT_EQ(UI::Dialog::export_pdf_dialog(*out, true), save);
        callback.disconnect();
        EXPECT_TRUE(seen);
        expect_settings(PdfExportSettings::load(*out), round == 1 ? custom : factory);
    }
}

TEST_F(PdfExportSettingsTest, PrintFieldsAcceptLengthsFractionsAndArithmetic)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto expected = PdfExportSettings::defaults(*out);
    expected.page_bleed = false;
    expected.trim_marks = true;
    expected.resolution = 457;
    expected.apply(*out);
    auto const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto link = control<Gtk::CheckButton>(dialog, "PdfLinkBleedSides");
        auto top = control<Gtk::SpinButton>(dialog, "PdfBleedTop");
        auto left = control<Gtk::SpinButton>(dialog, "PdfBleedLeft");
        auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
        auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
        auto dpi = control<Gtk::SpinButton>(dialog, "PdfResolution");
        ASSERT_TRUE(sections && link && top && left && offset && weight && dpi);
        for (auto field : {top, left, offset, weight, dpi}) {
            EXPECT_FALSE(field->get_numeric());
            EXPECT_FALSE(field->get_tooltip_text().empty());
        }
        sections->select_row(*sections->get_row_at_index(2));
        link->set_active(true);
        top->set_text("20 in");
        top->update();
        EXPECT_DOUBLE_EQ(left->get_value(), 1440);
        top->set_text("3 mm");
        top->update();
        EXPECT_DOUBLE_EQ(top->get_value(), 8.5);
        EXPECT_DOUBLE_EQ(left->get_value(), 8.5);
        link->set_active(false);
        left->set_text("1/8 in");
        offset->set_text("2 in");
        offset->update();
        EXPECT_DOUBLE_EQ(offset->get_value(), 144);
        offset->set_text("20 mm + 3 pt");
        weight->set_text("1pt / 4");
        sections->select_row(*sections->get_row_at_index(4));
        for (auto bad : {"12pt", "72 /", "301 / 2", "2ppi * 3ppi", "1 / 0", "10000 + .01"}) {
            dpi->set_text(bad);
            dpi->update();
            EXPECT_EQ(dpi->get_text(), bad);
            EXPECT_EQ(dpi->get_value_as_int(), 457);
        }
        dpi->set_text("150 ppi * 2");
    });
    ASSERT_TRUE(accepted);
    expected.custom_bleed = {8.5, 8.5, 8.5, 9};
    expected.trim_mark_offset = 59.69;
    expected.trim_mark_weight = 0.25;
    expected.resolution = 300;
    expect_settings(PdfExportSettings::load(*out), expected);
}

TEST_F(PdfExportSettingsTest, PendingNumbersOnSave)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto original = PdfExportSettings::defaults(*out);
    original.resolution = 457;
    original.trim_marks = true;
    enum class Blank { Resolution, Offset, Weight, Inactive };
    for (auto blank : {Blank::Resolution, Blank::Offset, Blank::Weight, Blank::Inactive}) {
        SCOPED_TRACE(static_cast<int>(blank));
        original.apply(*out);
        bool const inactive = blank == Blank::Inactive;
        bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
            auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfResolutionPreset");
            auto dpi = control<Gtk::SpinButton>(dialog, "PdfResolution");
            auto marks = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
            auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
            auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
            ASSERT_TRUE(sections && preset && dpi && marks && offset && weight);
            ASSERT_EQ(preset->get_active_id(), "other");
            ASSERT_TRUE(dpi->is_sensitive() && marks->get_active());
            if (blank == Blank::Resolution || inactive) {
                sections->select_row(*sections->get_row_at_index(4));
                dpi->set_text("");
                dpi->update(); // As when focus leaves the field before the click.
                ASSERT_TRUE(dpi->get_text().empty());
                EXPECT_EQ(dpi->get_value_as_int(), 457);
                if (inactive) preset->set_active_id("150");
            }
            if (blank != Blank::Resolution) {
                sections->select_row(*sections->get_row_at_index(2));
                auto size = blank == Blank::Offset ? offset : weight;
                size->set_text("");
                if (blank != Blank::Offset) size->update();
                ASSERT_TRUE(size->get_text().empty());
                if (inactive) marks->set_active(false);
            }
        }, false);
        EXPECT_EQ(accepted, inactive);
        auto expected = original;
        if (inactive) {
            expected.resolution = 150;
            expected.trim_marks = false;
        }
        expect_settings(PdfExportSettings::load(*out), expected);
    }
}

TEST_F(PdfExportSettingsTest, PendingMarkCanBeCorrectedBeforeSavingAPreset)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::defaults(*out);
    settings.registration_marks = true;
    settings.apply(*out);
    auto const before = stored_values();
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto warning = control<Gtk::Label>(dialog, "PdfNumberWarning");
        ASSERT_TRUE(offset && sections && warning);
        sections->select_row(*sections->get_row_at_index(2));
        offset->grab_focus();
        offset->set_text("145");
        sections->select_row(*sections->get_row_at_index(0));
        ask_name(dialog, [](auto &) {}, false);
        EXPECT_FALSE(warning->get_text().empty());
        EXPECT_EQ(sections->get_selected_row(), sections->get_row_at_index(2));
        EXPECT_TRUE(UI::contains_focus(*offset));
        EXPECT_EQ(offset->get_text(), "145");
        EXPECT_DOUBLE_EQ(offset->get_value(), 6);
        EXPECT_EQ(stored_values(), before);
        offset->set_text("7.25");
        EXPECT_TRUE(warning->get_text().empty());
    });
    EXPECT_TRUE(accepted);
    settings.trim_mark_offset = 7.25;
    expect_settings(PdfExportSettings::load(*out), settings);
}

TEST_F(PdfExportSettingsTest, PresetSaveKeepsANewNameOnlyOnOk)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto const factory = PdfExportSettings::defaults(*out);
    factory.apply(*out);
    auto expected = factory;
    expected.trim_marks = true;
    expected.trim_mark_offset = 12.5;
    expected.trim_mark_weight = 0.4;
    expected.hyperlinks = false;
    expected.resolution = 457;
    Glib::ustring const name = "Größe A4 / 印刷用 & <b>100%</b>";
    for (bool accept : {false, true}) {
        SCOPED_TRACE(accept);
        auto const before = stored_values();
        bool const accepted = run_options(*out, accept ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto save = control<Gtk::Button>(dialog, "PdfSavePreset");
            auto links = control<Gtk::CheckButton>(dialog, "PdfPreserveHyperlinks");
            auto marks = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
            auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
            auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
            auto resolution = control<Gtk::ComboBoxText>(dialog, "PdfResolutionPreset");
            auto dpi = control<Gtk::SpinButton>(dialog, "PdfResolution");
            ASSERT_TRUE(preset && save && links && marks && offset && weight && resolution && dpi);
            EXPECT_EQ(preset->get_active_text(), _("[PROOF Default]"));
            EXPECT_TRUE(save->get_mapped() && save->get_use_underline());
            EXPECT_TRUE(save->get_label().find("_") != Glib::ustring::npos);
            EXPECT_FALSE(save->get_tooltip_text().empty());
            links->set_active(false);
            marks->set_active(true);
            resolution->set_active_id("other");
            // Typed but not confirmed with Enter.
            offset->set_text("12.5");
            weight->set_text("0.4");
            dpi->set_text("457");
            ask_name(dialog, [&](Gtk::Dialog &ask) {
                auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
                auto button = control<Gtk::Button>(ask, "PdfPresetAccept");
                ASSERT_TRUE(entry && button);
                // The factory preset can't be replaced, so its name isn't suggested.
                EXPECT_TRUE(entry->get_text().empty());
                EXPECT_FALSE(button->is_sensitive());
                entry->set_text("  " + name + " ");
                EXPECT_EQ(button->get_label(), _("_Save"));
                click(ask, "PdfPresetAccept");
            });
            EXPECT_EQ(preset->get_active_text(), name);
            EXPECT_DOUBLE_EQ(offset->get_value(), 12.5);
            EXPECT_EQ(dpi->get_value_as_int(), 457);
            links->set_active(true);
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(name));
            links->set_active(false);
            EXPECT_EQ(preset->get_active_text(), name);
            EXPECT_EQ(stored_values(), before);
        });
        EXPECT_EQ(accepted, accept);
        auto const saved = PdfPresets::load(*out);
        expect_settings(PdfExportSettings::load(*out), accept ? expected : factory);
        if (!accept) {
            EXPECT_EQ(stored_values(), before);
            continue;
        }
        ASSERT_EQ(saved.list().size(), 1u);
        EXPECT_EQ(saved.list()[0].name, name);
        expect_settings(saved.list()[0].settings, expected);
    }
}

TEST_F(PdfExportSettingsTest, PresetSaveReplacesOnlyOnPurpose)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto const original = changed_settings();
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", original));
    ASSERT_TRUE(presets.stage("Press B", {}));
    presets.commit();
    original.apply(*out);
    auto const before = stored_values();
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto links = control<Gtk::CheckButton>(dialog, "PdfPreserveHyperlinks");
        ASSERT_TRUE(preset && links);
        // The window recognizes the settings it opens with.
        EXPECT_EQ(preset->get_active_text(), "Press A");
        links->set_active(true);
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label("Press A"));
        ask_name(dialog, [&](Gtk::Dialog &ask) {
            auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
            auto button = control<Gtk::Button>(ask, "PdfPresetAccept");
            auto message = control<Gtk::Label>(ask, "PdfPresetMessage");
            ASSERT_TRUE(entry && button && message);
            EXPECT_EQ(entry->get_text(), "Press A");
            EXPECT_EQ(button->get_label(), _("_Replace"));
            EXPECT_TRUE(message->get_text().find("Press A") != Glib::ustring::npos);
            // Enter in the name isn't enough to replace a preset.
            g_signal_emit_by_name(entry->gobj(), "activate");
            EXPECT_TRUE(ask.get_visible());
            EXPECT_TRUE(ask.get_focus() == button);
            click(ask, "PdfPresetCancel");
        });
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label("Press A"));
        ask_name(dialog, [&](Gtk::Dialog &ask) {
            auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
            auto button = control<Gtk::Button>(ask, "PdfPresetAccept");
            ASSERT_TRUE(entry && button);
            entry->set_text("press b");
            EXPECT_EQ(button->get_label(), _("_Replace"));
            click(ask, "PdfPresetAccept");
        });
        EXPECT_EQ(preset->get_active_text(), "press b");
        // The first preset still has what it had, and the second has the changes.
        preset->set_active(1);
        EXPECT_EQ(preset->get_active_text(), "Press A");
        EXPECT_FALSE(links->get_active());
        preset->set_active(2);
        EXPECT_EQ(preset->get_active_text(), "press b");
        EXPECT_TRUE(links->get_active());
        EXPECT_EQ(stored_values(), before);
    });
    EXPECT_TRUE(accepted);
    auto replaced = original;
    replaced.hyperlinks = true;
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    EXPECT_EQ(presets.list()[0].name, "Press A");
    EXPECT_EQ(presets.list()[1].name, "press b");
    expect_settings(presets.list()[0].settings, original);
    expect_settings(presets.list()[1].settings, replaced);
    expect_settings(PdfExportSettings::load(*out), replaced);
}

TEST_F(PdfExportSettingsTest, PresetSaveExplainsNamesAndFitsALongOne)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    PdfExportSettings::defaults(*out).apply(*out);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Broken", {}));
    presets.commit();
    prefs->setString(presets.list()[0].path + "/resolution", "many");
    auto const before = stored_values();
    std::vector<Glib::ustring> const refused = {"", "A\nB", std::string(PdfPresets::MAX_NAME + 1, 'x'),
                                                "[proof default]", "broken"};
    // As wide as a name can get.
    Glib::ustring const name(PdfPresets::MAX_NAME, gunichar(0x5370));
    bool const accepted = run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto links = control<Gtk::CheckButton>(dialog, "PdfPreserveHyperlinks");
        ASSERT_TRUE(preset && links);
        int const width = dialog.get_width(), height = dialog.get_height();
        ask_name(dialog, [&](Gtk::Dialog &ask) {
            auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
            auto button = control<Gtk::Button>(ask, "PdfPresetAccept");
            auto message = control<Gtk::Label>(ask, "PdfPresetMessage");
            ASSERT_TRUE(entry && button && message);
            std::set<std::string> messages;
            for (auto const &text : refused) {
                SCOPED_TRACE(text.raw());
                entry->set_text(text);
                EXPECT_FALSE(button->is_sensitive());
                EXPECT_FALSE(message->get_text().empty());
                messages.insert(message->get_text().raw());
                g_signal_emit_by_name(entry->gobj(), "activate");
                ASSERT_TRUE(ask.get_visible());
            }
            // Each has a reason of its own.
            EXPECT_EQ(messages.size(), refused.size());
            entry->set_text(name);
            EXPECT_TRUE(button->is_sensitive());
            EXPECT_TRUE(message->get_text().empty());
            // Enter is enough for a new name.
            g_signal_emit_by_name(entry->gobj(), "activate");
            EXPECT_FALSE(ask.get_visible());
        });
        auto cell = dynamic_cast<Gtk::CellRendererText *>(preset->get_first_cell());
        ASSERT_TRUE(cell);
        // Without its end a long name wouldn't say that it's modified.
        EXPECT_TRUE(cell->property_ellipsize().get_value() == Pango::EllipsizeMode::MIDDLE);
        for (bool modified : {false, true}) {
            links->set_active(!modified);
            auto const text = modified ? PdfPresets::modified_label(name) : name;
            EXPECT_EQ(preset->get_active_text(), text);
            EXPECT_EQ(preset->get_tooltip_text(), text);
            int minimum, natural;
            gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural,
                               nullptr, nullptr);
            EXPECT_LE(minimum, width);
            gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_VERTICAL, width, &minimum, &natural,
                               nullptr, nullptr);
            EXPECT_LE(minimum, height);
        }
    });
    EXPECT_FALSE(accepted);
    EXPECT_EQ(stored_values(), before);
}

TEST_F(PdfExportSettingsTest, ManagePresetsRenamesAndRemovesOnlyOnOk)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto const original = changed_settings();
    auto other = PdfExportSettings::defaults(*out);
    other.hyperlinks = false;
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", original));
    ASSERT_TRUE(presets.stage("Press B", other));
    presets.commit();
    original.apply(*out);
    auto changed = original;
    changed.hyperlinks = true;
    for (bool accept : {false, true}) {
        SCOPED_TRACE(accept);
        auto const before = stored_values();
        bool const accepted = run_options(*out, accept ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto button = control<Gtk::Button>(dialog, "PdfManagePresets");
            auto links = control<Gtk::CheckButton>(dialog, "PdfPreserveHyperlinks");
            ASSERT_TRUE(preset && button && links);
            EXPECT_TRUE(button->get_mapped() && button->is_sensitive() && button->get_use_underline());
            EXPECT_TRUE(button->get_label().find("_") != Glib::ustring::npos);
            EXPECT_FALSE(button->get_tooltip_text().empty());
            auto rows = [&] { return preset->get_model()->children().size(); };
            EXPECT_EQ(preset->get_active_text(), "Press A");
            links->set_active(true);
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label("Press A"));

            manage(dialog, [&](Gtk::Dialog &window) {
                auto list = control<Gtk::ComboBoxText>(window, "PdfManagedPreset");
                auto name = control<Gtk::Entry>(window, "PdfManagedName");
                auto rename = control<Gtk::Button>(window, "PdfRenamePreset");
                ASSERT_TRUE(list && name && rename);
                // The factory preset isn't offered. The first choice is the one shown in the options.
                EXPECT_EQ(list->get_model()->children().size(), 2u);
                EXPECT_EQ(list->get_active_text(), "Press A");
                EXPECT_EQ(name->get_text(), "Press A");
                EXPECT_FALSE(rename->is_sensitive());
                auto focus = window.get_focus();
                EXPECT_TRUE(focus && (focus == list || focus->is_ancestor(*list)));
                name->set_text("  Nightly ");
                EXPECT_TRUE(rename->is_sensitive());
                g_signal_emit_by_name(name->gobj(), "activate");
                EXPECT_FALSE(window.get_visible());
            });
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label("Nightly"));

            auto remove_second = [](Gtk::Dialog &window) {
                auto list = control<Gtk::ComboBoxText>(window, "PdfManagedPreset");
                auto name = control<Gtk::Entry>(window, "PdfManagedName");
                ASSERT_TRUE(list && name);
                list->set_active(1);
                EXPECT_EQ(name->get_text(), "Press B");
                click(window, "PdfRemovePreset");
            };
            manage(dialog, remove_second, [](Gtk::Dialog &window) {
                auto message = control<Gtk::Label>(window, "PdfRemoveMessage");
                auto cancel = control<Gtk::Button>(window, "PdfRemoveCancel");
                ASSERT_TRUE(message && cancel);
                EXPECT_TRUE(message->get_text().find("Press B") != Glib::ustring::npos);
                EXPECT_TRUE(window.get_focus() == cancel);
                click(window, "PdfRemoveCancel");
            });
            // Three built-ins, both of the user's presets and the row for the changes.
            EXPECT_EQ(rows(), 6u);
            auto const confirm = [](Gtk::Dialog &window) { click(window, "PdfRemoveAccept"); };
            manage(dialog, remove_second, confirm);
            EXPECT_EQ(rows(), 5u);
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label("Nightly"));

            // Without their preset, the settings are the factory preset's with changes.
            manage(dialog, [](Gtk::Dialog &window) { click(window, "PdfRemovePreset"); }, confirm);
            EXPECT_EQ(rows(), 4u);
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[PROOF Default]")));
            EXPECT_TRUE(links->get_active());
            EXPECT_FALSE(button->is_sensitive());

            // A name is free again once its preset is removed.
            ask_name(dialog, [&](Gtk::Dialog &ask) {
                auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
                auto save = control<Gtk::Button>(ask, "PdfPresetAccept");
                ASSERT_TRUE(entry && save);
                entry->set_text("Press A");
                EXPECT_EQ(save->get_label(), _("_Save"));
                click(ask, "PdfPresetAccept");
            });
            EXPECT_EQ(preset->get_active_text(), "Press A");
            EXPECT_TRUE(button->is_sensitive());
            EXPECT_EQ(stored_values(), before);
        });
        EXPECT_EQ(accepted, accept);
        expect_settings(PdfExportSettings::load(*out), accept ? changed : original);
        if (!accept) {
            EXPECT_EQ(stored_values(), before);
            continue;
        }
        auto const saved = PdfPresets::load(*out);
        ASSERT_EQ(saved.list().size(), 1u);
        EXPECT_EQ(saved.list()[0].name, "Press A");
        expect_settings(saved.list()[0].settings, changed);
    }
}

TEST_F(PdfExportSettingsTest, ManagePresetsExplainsNamesAndFitsALongOne)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    PdfExportSettings::defaults(*out).apply(*out);
    // There is nothing to manage yet, and the button says so.
    EXPECT_FALSE(run_options(*out, "PdfCancel", [](Gtk::Dialog &dialog) {
        auto button = control<Gtk::Button>(dialog, "PdfManagePresets");
        ASSERT_TRUE(button);
        EXPECT_FALSE(button->is_sensitive());
        EXPECT_FALSE(button->get_tooltip_text().empty());
    }));

    // As wide as a name can get.
    Glib::ustring const wide(PdfPresets::MAX_NAME, gunichar(0x5370));
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage(wide, changed_settings()));
    ASSERT_TRUE(presets.stage("Press B", changed_settings()));
    ASSERT_TRUE(presets.stage("Broken", {}));
    presets.commit();
    prefs->setString(presets.list()[2].path + "/resolution", "many");
    auto const before = stored_values();
    std::vector<Glib::ustring> const refused = {"", "A\nB", std::string(PdfPresets::MAX_NAME + 1, 'x'),
                                                "[proof default]", "broken", "press b"};
    bool const accepted = run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        int const width = dialog.get_width();
        auto expect_fit = [&](Gtk::Dialog &window) {
            int minimum, natural;
            gtk_widget_measure(GTK_WIDGET(window.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural,
                               nullptr, nullptr);
            EXPECT_LE(natural, width);
        };
        manage(dialog, [&](Gtk::Dialog &window) {
            auto name = control<Gtk::Entry>(window, "PdfManagedName");
            auto rename = control<Gtk::Button>(window, "PdfRenamePreset");
            auto message = control<Gtk::Label>(window, "PdfManageMessage");
            ASSERT_TRUE(name && rename && message);
            EXPECT_EQ(name->get_text(), wide);
            expect_fit(window);
            std::set<std::string> messages;
            for (auto const &text : refused) {
                SCOPED_TRACE(text.raw());
                name->set_text(text);
                EXPECT_FALSE(rename->is_sensitive());
                EXPECT_FALSE(message->get_text().empty());
                messages.insert(message->get_text().raw());
                g_signal_emit_by_name(name->gobj(), "activate");
                ASSERT_TRUE(window.get_visible());
            }
            // Each has a reason of its own.
            EXPECT_EQ(messages.size(), refused.size());
            name->set_text("Press C");
            EXPECT_TRUE(rename->is_sensitive());
            EXPECT_TRUE(message->get_text().empty());
            // The name in the entry is only for Rename. Remove is about the chosen preset.
            click(window, "PdfRemovePreset");
        }, [&](Gtk::Dialog &window) {
            auto message = control<Gtk::Label>(window, "PdfRemoveMessage");
            ASSERT_TRUE(message);
            EXPECT_TRUE(message->get_text().find(wide) != Glib::ustring::npos);
            expect_fit(window);
        });
    });
    EXPECT_FALSE(accepted);
    EXPECT_EQ(stored_values(), before);
}

TEST_F(PdfExportSettingsTest, BuiltinPresetsRestoreTheWriterAndExportRows)
{
    using namespace UI::Dialog::ExportPlanning;
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto const factory = PdfExportSettings::defaults(*out);
    auto print = factory, preview = factory;
    print.trim_marks = true;
    preview.downsample_rgb = preview.downsample_gray = "150";
    changed_settings().apply(*out);
    for (int round : {0, 1, 2}) {
        SCOPED_TRACE(round);
        auto const before = PdfExportSettings::load(*out);
        bool const accept = round != 0;
        bool const printing = round == 2;
        auto const accepted = run_options(*out, accept ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto description = control<Gtk::TextView>(dialog, "PdfPresetDescription");
            auto marks = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
            auto bleed = control<Gtk::CheckButton>(dialog, "PdfUsePageBleed");
            auto rgb = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleRgb");
            auto gray = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleGray");
            auto warnings = control<Gtk::Label>(dialog, "PdfSummaryWarnings");
            auto manager = control<Gtk::Button>(dialog, "PdfManagePresets");
            ASSERT_TRUE(preset && description && marks && bleed && rgb && gray && warnings && manager);
            EXPECT_FALSE(manager->is_sensitive());
            if (printing) EXPECT_EQ(preset->get_active_id(), "small-preview");
            ASSERT_TRUE(preset->set_active_id("print-trim"));
            EXPECT_EQ(preset->get_active_text(), _("[Print with trim marks]"));
            EXPECT_TRUE(bleed->get_active() && marks->get_active());
            EXPECT_EQ(rgb->get_active_id(), "off");
            EXPECT_EQ(gray->get_active_id(), "off");
            auto const trim_description = description->get_buffer()->get_text();
            EXPECT_TRUE(warnings->get_text().empty());
            marks->set_active(false);
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[Print with trim marks]")));
            marks->set_active(true);
            EXPECT_EQ(preset->get_active_id(), "print-trim");

            ASSERT_TRUE(preset->set_active_id("small-preview"));
            EXPECT_EQ(preset->get_active_text(), _("[Small preview]"));
            EXPECT_EQ(preset->get_tooltip_text(), preset->get_active_text());
            EXPECT_TRUE(bleed->get_active());
            EXPECT_FALSE(marks->get_active());
            EXPECT_EQ(rgb->get_active_id(), "150");
            EXPECT_EQ(gray->get_active_id(), "150");
            EXPECT_FALSE(warnings->get_text().empty());
            auto const purpose = description->get_buffer()->get_text();
            EXPECT_NE(purpose, trim_description);
            for (auto token : {"225", "150", "1.7"}) EXPECT_TRUE(purpose.find(token) != Glib::ustring::npos);
            gray->set_active_id("off");
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[Small preview]")));
            EXPECT_NE(description->get_buffer()->get_text(), purpose);
            gray->set_active_id("150");
            EXPECT_EQ(preset->get_active_id(), "small-preview");
            if (printing) preset->set_active_id("print-trim");
            expect_settings(PdfExportSettings::load(*out), before);
        });
        EXPECT_EQ(accepted, accept);
        auto const &expected = !accept ? before : printing ? print : preview;
        expect_settings(PdfExportSettings::load(*out), expected);
        EXPECT_TRUE(stored_values(PRESETS).empty());
        if (!accept) continue;
        Recipe recipe;
        recipe.id = "org.inkscape.output.pdf.capypdf";
        recipe.options = read_options(*out);
        auto const rows = decode_rows(encode_rows({recipe}));
        ASSERT_EQ(rows.size(), 1u);
        changed_settings().apply(*out);
        apply_options(*out, rows[0].options);
        expect_settings(PdfExportSettings::load(*out), expected);
    }
}

TEST_F(PdfExportSettingsTest, BuiltinPresetsRespectTheAvailableWriter)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    // PDF 2.0 only. Each writer has just one of the two kinds of reduction.
    for (bool rgb : {false, true}) {
        auto out = output(false, false, false, false, false, false, false, rgb, false, false, !rgb, false);
        ASSERT_TRUE(out);
        auto expected = PdfExportSettings::defaults(*out);
        expected.apply(*out);
        expected.trim_marks = true;
        auto const accepted = run_options(*out, "PdfSave", [](Gtk::Dialog &dialog) {
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            ASSERT_TRUE(preset);
            EXPECT_FALSE(preset->set_active_id("small-preview"));
            EXPECT_TRUE(preset->set_active_id("print-trim"));
        });
        EXPECT_TRUE(accepted);
        expect_settings(PdfExportSettings::load(*out), expected);
    }
}

TEST_F(PdfExportSettingsTest, BuiltinPresetsLeaveSameNamedUserChoicesIntact)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto saved = PdfExportSettings::defaults(*out);
    saved.layers = false;
    auto presets = PdfPresets::load(*out);
    auto const user_name = Glib::ustring(_("[Small preview]"));
    ASSERT_TRUE(presets.stage(user_name, saved));
    ASSERT_TRUE(presets.commit());
    saved.apply(*out);
    auto const before = stored_values();
    bool const accepted = run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto layers = control<Gtk::CheckButton>(dialog, "PdfPreserveLayers");
        ASSERT_TRUE(preset && layers);
        EXPECT_EQ(preset->get_active_text(), user_name);
        EXPECT_FALSE(layers->get_active());
        ASSERT_TRUE(preset->set_active_id("small-preview"));
        EXPECT_NE(preset->get_active_text(), user_name);
        EXPECT_TRUE(layers->get_active());
        manage(dialog, [&](Gtk::Dialog &window) {
            auto list = control<Gtk::ComboBoxText>(window, "PdfManagedPreset");
            ASSERT_TRUE(list);
            EXPECT_EQ(list->get_model()->children().size(), 1u);
            EXPECT_EQ(list->get_active_text(), user_name);
            click(window, "PdfRemovePreset");
        }, [](Gtk::Dialog &window) { click(window, "PdfRemoveAccept"); });
        EXPECT_EQ(preset->get_active_id(), "small-preview");
        EXPECT_EQ(preset->get_active_text(), user_name);
        ask_name(dialog, [&](Gtk::Dialog &ask) {
            auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
            ASSERT_TRUE(entry);
            EXPECT_TRUE(entry->get_text().empty());
            entry->set_text(user_name);
            click(ask, "PdfPresetAccept");
        });
        EXPECT_EQ(preset->get_active_text(), user_name);
        EXPECT_EQ(preset->get_active_row_number(), 1);
        ASSERT_TRUE(preset->set_active_id("small-preview"));
        EXPECT_NE(preset->get_active_text(), user_name);
    });
    EXPECT_FALSE(accepted);
    EXPECT_EQ(stored_values(), before);
    expect_settings(PdfExportSettings::load(*out), saved);
}

TEST_F(PdfExportSettingsTest, PresetListAppliesSavedPresetsToTheWriter)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output(), old = output(false);
    ASSERT_TRUE(out && old);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    // The sizes are part of the preset although no marks are on.
    auto hidden = changed_settings();
    hidden.version = "PDF-1.7";
    hidden.trim_marks = hidden.registration_marks = hidden.colour_bar = hidden.page_information = false;
    hidden.bleed_marks = false;
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", hidden));
    ASSERT_TRUE(presets.stage("Press B", changed_settings()));
    presets.commit();
    auto const saved = stored_values(PRESETS);
    for (auto writer : {out, old}) {
        SCOPED_TRACE(writer == old ? "without PDF 1.7" : "with PDF 1.7");
        auto const factory = PdfExportSettings::defaults(*writer);
        factory.apply(*writer);
        auto expected = hidden;
        expected.version = factory.version;
        bool accepted = run_options(*writer, "PdfSave", [&](Gtk::Dialog &dialog) {
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto version = control<Gtk::ComboBoxText>(dialog, "PdfCompatibility");
            auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
            auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
            auto dpi = control<Gtk::SpinButton>(dialog, "PdfResolution");
            ASSERT_TRUE(preset && version && offset && weight && dpi);
            EXPECT_EQ(preset->get_active_text(), _("[PROOF Default]"));
            preset->set_active(2);
            EXPECT_EQ(preset->get_active_text(), "Press B");
            EXPECT_TRUE(offset->is_visible());
            // Typed but not confirmed. It has to go when another preset is chosen.
            offset->set_text("99");
            preset->set_active(1);
            EXPECT_EQ(preset->get_active_text(), "Press A");
            EXPECT_EQ(version->get_active_id().raw(), expected.version);
            EXPECT_FALSE(offset->is_visible());
            EXPECT_DOUBLE_EQ(offset->get_value(), 12.5);
            EXPECT_DOUBLE_EQ(weight->get_value(), 0.4);
            EXPECT_EQ(dpi->get_value_as_int(), 450);
        });
        EXPECT_TRUE(accepted);
        expect_settings(PdfExportSettings::load(*writer), expected);
        accepted = run_options(*writer, "PdfCancel", [&](Gtk::Dialog &dialog) {
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            ASSERT_TRUE(preset);
            EXPECT_EQ(preset->get_active_text(), "Press A");
        });
        EXPECT_FALSE(accepted);
        // Using a preset doesn't store it again, so its version stays too.
        EXPECT_EQ(stored_values(PRESETS), saved);
    }
}

TEST_F(PdfExportSettingsTest, PresetIgnoresStoredChoicesAndFallsBackWithoutPdf17)
{
    for (bool pdf17 : {true, false}) {
        SCOPED_TRACE(pdf17);
        auto out = output(pdf17);
        ASSERT_TRUE(out);
        auto const custom = changed_settings();
        custom.apply(*out);
        PdfExportSettings factory;
        if (!pdf17) factory.version = "PDF-2.0";
        auto const preset = PdfExportSettings::defaults(*out);
        expect_settings(preset, factory);
        EXPECT_TRUE(PdfExportSettings::load(*out).is_modified(preset));
        expect_settings(PdfExportSettings::load(*out), custom);
        preset.apply(*out);
        expect_settings(PdfExportSettings::load(*out), factory);
        EXPECT_FALSE(PdfExportSettings::load(*out).is_modified(preset));
    }
}

TEST_F(PdfExportSettingsTest, PresetIsModifiedByEachOptionUntilItIsPutBack)
{
    PdfExportSettings const preset;
    auto const custom = changed_settings();
    auto modified = [&](auto option) {
        auto settings = preset;
        settings.*option = custom.*option;
        bool const result = settings.is_modified(preset);
        settings.*option = preset.*option;
        EXPECT_FALSE(settings.is_modified(preset));
        return result;
    };
    EXPECT_TRUE(modified(&PdfExportSettings::version));
    EXPECT_TRUE(modified(&PdfExportSettings::text));
    EXPECT_TRUE(modified(&PdfExportSettings::strokes));
    EXPECT_TRUE(modified(&PdfExportSettings::rasterize));
    EXPECT_TRUE(modified(&PdfExportSettings::resolution));
    EXPECT_TRUE(modified(&PdfExportSettings::page_bleed));
    EXPECT_TRUE(modified(&PdfExportSettings::trim_marks));
    EXPECT_TRUE(modified(&PdfExportSettings::bleed_marks));
    EXPECT_TRUE(modified(&PdfExportSettings::registration_marks));
    EXPECT_TRUE(modified(&PdfExportSettings::colour_bar));
    EXPECT_TRUE(modified(&PdfExportSettings::page_information));
    EXPECT_TRUE(modified(&PdfExportSettings::hyperlinks));
    EXPECT_TRUE(modified(&PdfExportSettings::layers));
    EXPECT_TRUE(modified(&PdfExportSettings::thumbnails));
    EXPECT_TRUE(modified(&PdfExportSettings::fast_web_view));
    EXPECT_TRUE(modified(&PdfExportSettings::compress_content));
    EXPECT_TRUE(modified(&PdfExportSettings::rgb_prediction));
    EXPECT_TRUE(modified(&PdfExportSettings::mono_png_1bit));
    EXPECT_TRUE(modified(&PdfExportSettings::keep_retained_gray_icc));
    EXPECT_TRUE(modified(&PdfExportSettings::downsample_rgb));
    EXPECT_TRUE(modified(&PdfExportSettings::downsample_gray));
    EXPECT_TRUE(modified(&PdfExportSettings::jpeg_rgb));
    EXPECT_TRUE(modified(&PdfExportSettings::jpeg_gray));
    // These choices do not change a PDF with a LaTeX overlay.
    PdfExportSettings overlay;
    overlay.text = "LaTeX";
    auto chosen = overlay;
    chosen.bleed_marks = true;
    chosen.thumbnails = true;
    chosen.fast_web_view = true;
    chosen.compress_content = false;
    chosen.rgb_prediction = true;
    chosen.mono_png_1bit = true;
    chosen.keep_retained_gray_icc = true;
    chosen.downsample_rgb = "96";
    chosen.downsample_gray = "150";
    chosen.jpeg_rgb = "80";
    chosen.jpeg_gray = "60";
    EXPECT_FALSE(chosen.is_modified(overlay));
}

TEST_F(PdfExportSettingsTest, LaTeXPresetIgnoresHiddenMarksAndKeepsThem)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto settings = changed_settings();
    settings.text = "LaTeX";
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Overlay", settings));
    presets.commit();
    auto const saved = PdfPresets::load(*out);
    ASSERT_EQ(saved.list().size(), 1u);
    auto preset = saved.list().front().settings;
    preset.apply(*out);
    auto current = PdfExportSettings::load(*out);
    expect_settings(current, settings);

    // Opening the dialog matches the first preset with the same effective choices.
    current.trim_mark_offset = 9;
    current.trim_mark_weight = 0.5;
    EXPECT_FALSE(current.is_modified(preset));
    current.trim_marks = current.registration_marks = current.colour_bar = current.page_information = false;
    current.bleed_marks = false;
    EXPECT_FALSE(current.is_modified(preset));
    EXPECT_FALSE(preset.is_modified(current));
    current.hyperlinks = !preset.hyperlinks;
    EXPECT_TRUE(current.is_modified(preset));
    current.hyperlinks = preset.hyperlinks;
    current.text = "embed";
    EXPECT_TRUE(current.is_modified(preset));
    preset.text = "embed";
    EXPECT_TRUE(current.is_modified(preset));
}

TEST_F(PdfExportSettingsTest, PresetCountsMarkSizesOnlyWithTheirMarks)
{
    for (bool trim : {false, true}) {
        for (bool registration : {false, true}) {
            for (auto const &[bar, bleed] : {std::pair{false, false}, {false, true}, {true, false}, {true, true}}) {
                PdfExportSettings preset;
                preset.trim_marks = trim;
                preset.registration_marks = registration;
                preset.colour_bar = bar;
                preset.bleed_marks = bleed;
                auto settings = preset;
                settings.trim_mark_offset = 12.5;
                EXPECT_EQ(settings.is_modified(preset), trim || registration || bar || bleed);
                settings = preset;
                settings.trim_mark_weight = 0.4;
                EXPECT_EQ(settings.is_modified(preset), trim || bleed);
                // What stepping up and down again can leave behind.
                settings = preset;
                settings.trim_mark_offset += 1e-9;
                settings.trim_mark_weight -= 1e-9;
                EXPECT_FALSE(settings.is_modified(preset));
            }
        }
    }
}

TEST_F(PdfExportSettingsTest, PresetMatchesAFreshWriter)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    for (auto name : {"PDFversion", "textToPath", "strokesToPath", "usePageBleed", "trimMarks", "trimMarkOffset",
                      "trimMarkWeight", "registrationMarks", "preserveHyperlinks", "preserveLayers", "embedThumbnails",
                      "colourBars", "pageInformation", "compressContent", "fastWebView", "blurToBitmap", "resolution",
                      "bleedTop", "bleedRight", "bleedBottom", "bleedLeft", "predictRgbImages", "downsampleRgb",
                      "bleedMarks", "downsampleGray", "jpegRgb", "jpegGray", "monoPng1Bit", "keepRetainedGrayIcc"}) {
        prefs->remove(std::string("/extensions/org.inkscape.output.pdf.capypdf.") + name);
    }
    Extension::Internal::PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    expect_settings(PdfExportSettings::load(*out), PdfExportSettings::defaults(*out));
}

TEST_F(PdfExportSettingsTest, SavedPresetsKeepEveryOptionAndTheirNames)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto const locale = std::locale::global(std::locale(std::locale::classic(), new CommaNumbers));
    auto reset = scope_exit([&] { std::locale::global(locale); });

    auto changed = changed_settings();
    changed.resolution = 2400;
    changed.trim_mark_offset = 12.75;
    // The sizes and the resolution do nothing here, but they are part of the preset.
    auto hidden = changed;
    hidden.trim_marks = hidden.registration_marks = hidden.colour_bar = hidden.page_information = false;
    hidden.bleed_marks = false;
    std::vector<std::pair<Glib::ustring, PdfExportSettings>> const saved = {
        {"Größe A4 / 100% & <\"Beschnitt\">", changed}, {"印刷用 PDF", hidden}, {"%1 ../_x", PdfExportSettings{}}};

    auto presets = PdfPresets::load(*out);
    EXPECT_TRUE(presets.list().empty());
    for (std::size_t i = 0; i < saved.size(); ++i) {
        EXPECT_EQ(presets.stage(" " + saved[i].first + "\t", saved[i].second), i);
    }
    presets.commit();
    auto const loaded = PdfPresets::load(*out);
    ASSERT_EQ(loaded.list().size(), saved.size());
    for (std::size_t i = 0; i < saved.size(); ++i) {
        SCOPED_TRACE(i);
        auto const &preset = loaded.list()[i];
        EXPECT_EQ(preset.name, saved[i].first);
        EXPECT_EQ(preset.path, presets.list()[i].path);
        EXPECT_FALSE(preset.staged || presets.list()[i].staged);
        expect_settings(preset.settings, saved[i].second);
    }
    auto const path = loaded.list()[0].path;
    EXPECT_EQ(prefs->getString(path + "/resolution"), "2400");
    EXPECT_EQ(prefs->getString(path + "/trimMarkOffset"), "12.75");
}

TEST_F(PdfExportSettingsTest, SavedPresetNamesAreChecked)
{
    using enum PdfPresets::NameCheck;
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Größe A4", {}));

    std::vector<std::pair<Glib::ustring, PdfPresets::NameCheck>> const names = {
        // The same name in other case, spacing or encoding, or with a character that doesn't show.
        {"Größe A4", Exists}, {"  GRÖSSE a4 ", Exists}, {"Gro\u0308ße \u00a0A4", Exists}, {"Größe\u200b A4", Exists},
        {"", Empty}, {" \t\u3000", Empty}, {"\u200b", Empty},
        {std::string(PdfPresets::MAX_NAME + 1, 'x'), TooLong},
        {"A\nB", Invalid}, {"A\u2028B", Invalid}, {"A\x7f", Invalid}, {"A\xef\xbf\xbf", Invalid}, {"A\xff", Invalid},
        {"[PROOF Default]", Reserved}, {" [proof  default]", Reserved}, {"［PROOF Default］", Reserved},
        {"[PROOF Default] (Modified)", Reserved}, {"Größe A4 (MODIFIED)", Reserved},
        {PdfPresets::modified_label("Größe A4"), Reserved},
        {std::string(PdfPresets::MAX_NAME, 'x'), Free}, {Glib::ustring(PdfPresets::MAX_NAME, gunichar(0xe9)), Free},
        {"Größe A5", Free}, {"PROOF Default", Free}, {"(Modified) A4", Free}, {"A/B & C", Free}, {"فارسی", Free},
        {"👩\u200d🎨", Free}};
    for (auto const &[name, expected] : names) {
        SCOPED_TRACE(name.raw());
        EXPECT_EQ(presets.check(name), expected);
        EXPECT_EQ(presets.find(name).has_value(), expected == Exists);
        if (expected == Free) continue;
        EXPECT_FALSE(presets.stage(name, changed_settings()));
        // Only an existing name can be replaced.
        if (expected != Exists) EXPECT_FALSE(presets.stage(name, changed_settings(), true));
    }
    ASSERT_EQ(presets.list().size(), 1u);
    expect_settings(presets.list()[0].settings, {});
}

TEST_F(PdfExportSettingsTest, SavedPresetsAreReplacedOnlyOnPurpose)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", {}));
    ASSERT_TRUE(presets.stage("Press B", {}));
    presets.commit();
    auto const other = stored_values(presets.list()[1].path);

    presets = PdfPresets::load(*out);
    auto const changed = changed_settings();
    EXPECT_FALSE(presets.stage("press a", changed));
    expect_settings(presets.list()[0].settings, {});
    EXPECT_EQ(presets.stage("press a", changed, true), 0u);
    // A preset can be copied straight from the list.
    EXPECT_EQ(presets.stage("Press C", presets.list()[0].settings), 2u);
    presets.commit();
    presets.commit();

    EXPECT_EQ(prefs->getAllDirs(PRESETS).size(), 3u);
    auto const loaded = PdfPresets::load(*out);
    ASSERT_EQ(loaded.list().size(), 3u);
    EXPECT_EQ(loaded.list()[0].name, "press a");
    EXPECT_EQ(loaded.list()[2].name, "Press C");
    expect_settings(loaded.list()[0].settings, changed);
    expect_settings(loaded.list()[2].settings, changed);
    EXPECT_EQ(stored_values(loaded.list()[1].path), other);
}

TEST_F(PdfExportSettingsTest, SavedPresetsAreStoredOnlyOnCommit)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    prefs->setString("/dialogs/export-window/rows", "kept");
    auto const before = stored_values();
    auto const writer = PdfExportSettings::load(*out);
    {
        auto presets = PdfPresets::load(*out);
        EXPECT_EQ(stored_values(), before);
        ASSERT_TRUE(presets.stage("Press A", changed_settings()));
        ASSERT_TRUE(presets.stage("Press A", {}, true));
    }
    EXPECT_EQ(stored_values(), before);
    EXPECT_TRUE(PdfPresets::load(*out).list().empty());

    auto presets = PdfPresets::load(*out);
    presets.commit();
    EXPECT_EQ(stored_values(), before);
    ASSERT_TRUE(presets.stage("Press A", changed_settings()));
    presets.commit();
    auto after = stored_values();
    EXPECT_GT(after.size(), before.size());
    std::erase_if(after, [](auto const &value) { return value.first.starts_with(std::string(PRESETS) + "/"); });
    EXPECT_EQ(after, before);
    expect_settings(PdfExportSettings::load(*out), writer);
}

TEST_F(PdfExportSettingsTest, SavedPresetsThatCannotBeReadAreKept)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    // What becomes of one value of each preset. Nothing means that it's missing.
    std::vector<std::pair<std::string, std::optional<std::string>>> const broken = {
        {"PDFversion", "PDF-3.0"}, {"textToPath", ""}, {"usePageBleed", "maybe"}, {"preserveHyperlinks", {}},
        {"bleedTop", {}}, {"bleedRight", "1440.1"}, {"bleedBottom", "nan"}, {"bleedLeft", "-1"},
        {"preserveLayers", "maybe"}, {"embedThumbnails", "maybe"}, {"colourBars", "maybe"}, {"pageInformation", "maybe"},
        {"compressContent", "maybe"}, {"resolution", "300 dpi"}, {"resolution", "0"}, {"resolution", "99999999999"},
        {"trimMarkOffset", "6,5"}, {"fastWebView", "maybe"}, {"predictRgbImages", "maybe"}, {"downsampleRgb", "72"},
        {"trimMarkOffset", "nan"}, {"trimMarkWeight", "-1"}, {"trimMarkWeight", {}}, {"bleedMarks", "maybe"},
        {"downsampleGray", "72"}, {"jpegRgb", "72"}, {"jpegGray", "72"}, {"monoPng1Bit", "maybe"},
        {"keepRetainedGrayIcc", "maybe"},
        {"name", {}}, {"name", "A\nB"}, {"name", std::string(1000, 'x')}, {"name", "[PROOF Default]"}, {"name", "GOOD"}};
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Good", changed_settings()));
    for (std::size_t i = 0; i < broken.size(); ++i) ASSERT_TRUE(presets.stage("Broken " + std::to_string(i), {}));
    presets.commit();
    for (std::size_t i = 0; i < broken.size(); ++i) {
        auto const path = presets.list()[i + 1].path + "/" + broken[i].first;
        if (broken[i].second) {
            prefs->setString(path, *broken[i].second);
        } else {
            prefs->remove(path);
        }
    }
    prefs->setString(std::string(PRESETS) + "/stray/value", "kept");
    prefs->setString(std::string(PRESETS) + "/note", "kept");
    auto const before = stored_values();

    presets = PdfPresets::load(*out);
    EXPECT_EQ(stored_values(), before);
    ASSERT_EQ(presets.list().size(), 1u);
    EXPECT_EQ(presets.list()[0].name, "Good");
    expect_settings(presets.list()[0].settings, changed_settings());
    for (std::size_t i = 0; i < broken.size(); ++i) {
        SCOPED_TRACE(i);
        // The name still belongs to what is stored, unless that is what went missing.
        auto const name = "Broken " + std::to_string(i);
        bool const named = broken[i].first != "name";
        EXPECT_EQ(presets.check(name), named ? PdfPresets::NameCheck::Unreadable : PdfPresets::NameCheck::Free);
        if (named) EXPECT_FALSE(presets.stage(name, {}, true));
    }
    ASSERT_TRUE(presets.stage("New", {}));
    presets.commit();
    auto const after = stored_values();
    for (auto const &[path, value] : before) {
        auto const found = after.find(path);
        ASSERT_TRUE(found != after.end()) << path;
        EXPECT_EQ(found->second, value) << path;
    }
    EXPECT_EQ(PdfPresets::load(*out).list().size(), 2u);
}

TEST_F(PdfExportSettingsTest, SavedPresetsAreRenamedInPlaceOnCommit)
{
    using enum PdfPresets::NameCheck;
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    for (auto name : {"Press A", "Press B", "Broken"}) ASSERT_TRUE(presets.stage(name, changed_settings()));
    EXPECT_TRUE(presets.commit());
    auto const a = presets.list()[0].path, b = presets.list()[1].path;
    prefs->setString(a + "/fromLater", "kept");
    prefs->setString(presets.list()[2].path + "/resolution", "many");
    auto const before = stored_values();

    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    std::vector<std::pair<Glib::ustring, PdfPresets::NameCheck>> const refused = {
        {"press b", Exists}, {"broken", Unreadable}, {" ", Empty}, {"A\nB", Invalid}, {"[PROOF Default]", Reserved},
        {std::string(PdfPresets::MAX_NAME + 1, 'x'), TooLong}};
    for (auto const &[name, expected] : refused) {
        SCOPED_TRACE(name.raw());
        EXPECT_EQ(presets.check_rename(0, name), expected);
        EXPECT_FALSE(presets.rename(0, name));
    }
    EXPECT_FALSE(presets.rename(2, "Press C"));
    EXPECT_EQ(presets.list()[0].name, "Press A");
    // Its own name in another spelling is no conflict.
    EXPECT_EQ(presets.check_rename(0, " press a "), Free);

    // Two names can be swapped, although one of them is still stored when the other is written.
    ASSERT_TRUE(presets.rename(0, "Press C"));
    ASSERT_TRUE(presets.rename(1, "press a"));
    ASSERT_TRUE(presets.rename(0, " Press B "));
    expect_settings(presets.list()[0].settings, changed_settings());
    EXPECT_EQ(stored_values(), before);
    EXPECT_TRUE(presets.commit());
    auto expected = before;
    expected[a.raw() + "/name"] = "Press B";
    expected[b.raw() + "/name"] = "press a";
    EXPECT_EQ(stored_values(), expected);

    // A preset that also gets other settings stays in its group, and a new one takes its last name.
    ASSERT_TRUE(presets.stage("Press B", {}, true));
    ASSERT_TRUE(presets.rename(0, "Press D"));
    ASSERT_TRUE(presets.stage("New", {}));
    ASSERT_TRUE(presets.rename(2, "Newer"));
    EXPECT_TRUE(presets.commit());
    EXPECT_EQ(prefs->getString(a + "/name"), "Press D");
    EXPECT_EQ(prefs->getString(a + "/fromLater"), "kept");
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 3u);
    expect_settings(presets.list()[0].settings, {});
    EXPECT_EQ(presets.list()[2].name, "Newer");
}

TEST_F(PdfExportSettingsTest, SavedPresetsAreRemovedWithoutTouchingOthers)
{
    using enum PdfPresets::NameCheck;
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    for (auto name : {"Press A", "Press B", "Press C", "Broken"}) {
        ASSERT_TRUE(presets.stage(name, changed_settings()));
    }
    EXPECT_TRUE(presets.commit());
    auto const a = presets.list()[0].path, b = presets.list()[1].path;
    prefs->setString(b + "/fromLater", "kept");
    prefs->setString(presets.list()[3].path + "/resolution", "many");
    prefs->setString(std::string(PRESETS) + "/stray/value", "kept");
    prefs->setString(std::string(PRESETS) + "/note", "kept");
    EXPECT_EQ(prefs->getString(a + "/name"), "Press A");
    auto const before = stored_values();

    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 3u);
    EXPECT_FALSE(presets.remove(3));
    ASSERT_TRUE(presets.remove(0));
    ASSERT_TRUE(presets.remove(0));
    ASSERT_EQ(presets.list().size(), 1u);
    EXPECT_EQ(presets.list()[0].name, "Press C");
    EXPECT_EQ(presets.check("Press A"), Free);
    EXPECT_EQ(presets.check("Broken"), Unreadable);
    EXPECT_EQ(stored_values(), before);
    EXPECT_TRUE(presets.commit());
    // Only the empty group is left of the first. The second also keeps what this version doesn't know.
    auto expected = before;
    std::erase_if(expected, [&](auto const &value) {
        auto const &path = value.first;
        return (path.starts_with(a.raw() + "/") || path.starts_with(b.raw() + "/")) && !path.ends_with("/id") &&
               !path.ends_with("/fromLater");
    });
    EXPECT_EQ(stored_values(), expected);
    // The preferences remember values, which mustn't outlast the preset.
    EXPECT_TRUE(prefs->getString(a + "/name").empty());

    // The names are free again, also that of a preset removed just now. What is left isn't a new preset's.
    ASSERT_TRUE(presets.remove(0));
    for (auto name : {"Press A", "Press B", "Press C"}) ASSERT_TRUE(presets.stage(name, {}));
    EXPECT_TRUE(presets.commit());
    EXPECT_EQ(prefs->getString(b + "/fromLater"), "kept");
    EXPECT_TRUE(prefs->getString(b + "/name").empty());
    auto const loaded = PdfPresets::load(*out);
    EXPECT_EQ(loaded.list().size(), 3u);
    for (auto name : {"Press A", "Press B", "Press C"}) {
        SCOPED_TRACE(name);
        auto const index = loaded.find(name);
        ASSERT_TRUE(index);
        expect_settings(loaded.list()[*index].settings, {});
    }

    // One that was never stored leaves nothing.
    auto const after = stored_values();
    ASSERT_TRUE(presets.stage("Press D", {}));
    ASSERT_TRUE(presets.remove(3));
    EXPECT_TRUE(presets.commit());
    EXPECT_EQ(stored_values(), after);
}

TEST_F(PdfExportSettingsTest, SavedPresetHiddenByAnotherKeepsItsName)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", {}));
    ASSERT_TRUE(presets.stage("Press B", changed_settings()));
    EXPECT_TRUE(presets.commit());
    prefs->setString(presets.list()[1].path + "/name", "PRESS A");

    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 1u);
    ASSERT_TRUE(presets.remove(0));
    EXPECT_EQ(presets.check("Press A"), PdfPresets::NameCheck::Unreadable);
    EXPECT_FALSE(presets.stage("Press A", {}));
    EXPECT_TRUE(presets.commit());
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 1u);
    EXPECT_EQ(presets.list()[0].name, "PRESS A");
    expect_settings(presets.list()[0].settings, changed_settings());
}

TEST_F(PdfExportSettingsTest, StalePresetChangesAreLeftAlone)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    // What happens to the stored preset while the window with it is open.
    std::vector<std::pair<std::string, std::function<void(Glib::ustring const &)>>> const changes = {
        {"option", [&](Glib::ustring const &path) { prefs->setString(path + "/resolution", "72"); }},
        {"unknown value", [&](Glib::ustring const &path) { prefs->setString(path + "/fromLater", "new"); }},
        {"unknown group", [&](Glib::ustring const &path) { prefs->setString(path + "/name/future", "new"); }},
        {"another in its place", [&](Glib::ustring const &path) {
            prefs->remove(path);
            prefs->setString(path + "/name", "Press G");
        }},
        {"removed and made again", [&](Glib::ustring const &) {
            auto other = PdfPresets::load(*out);
            ASSERT_TRUE(other.remove(0));
            ASSERT_TRUE(other.stage("Press A", changed_settings()));
            EXPECT_TRUE(other.commit());
        }}};
    for (auto const &[what, change] : changes) {
        for (auto action : {"replace", "rename", "remove"}) {
            SCOPED_TRACE(what + ", " + action);
            prefs->remove(PRESETS);
            auto presets = PdfPresets::load(*out);
            ASSERT_TRUE(presets.stage("Press A", changed_settings()));
            EXPECT_TRUE(presets.commit());
            auto const path = presets.list()[0].path;

            presets = PdfPresets::load(*out);
            // It would fit on its own, but is stored with the rest or not at all.
            ASSERT_TRUE(presets.stage("New", {}));
            if (action == std::string("replace")) ASSERT_TRUE(presets.stage("Press A", {}, true));
            if (action == std::string("rename")) ASSERT_TRUE(presets.rename(0, "Press E"));
            if (action == std::string("remove")) ASSERT_TRUE(presets.remove(0));
            change(path);
            auto const before = stored_values();
            EXPECT_FALSE(presets.commit());
            EXPECT_EQ(stored_values(), before);
            // Trying again doesn't force it.
            EXPECT_FALSE(presets.commit());
            EXPECT_EQ(stored_values(), before);
        }
    }
}

TEST_F(PdfExportSettingsTest, PresetNamesTakenElsewhereStoreNothing)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    for (auto name : {"Press A", "Press B"}) ASSERT_TRUE(presets.stage(name, changed_settings()));
    EXPECT_TRUE(presets.commit());
    auto const a = presets.list()[0].path;
    auto expect_refused = [&] {
        auto const before = stored_values();
        EXPECT_FALSE(presets.commit());
        EXPECT_EQ(stored_values(), before);
    };

    // The first can't become C any more. The second would then be another A.
    presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.rename(0, "Press C"));
    ASSERT_TRUE(presets.rename(1, "Press A"));
    auto other = PdfPresets::load(*out);
    ASSERT_TRUE(other.stage("Press C", {}));
    EXPECT_TRUE(other.commit());
    expect_refused();

    // The other window goes on without loading again, and gets a name that a new preset has here.
    presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press D", {}));
    ASSERT_TRUE(presets.stage("Press E", {}));
    ASSERT_TRUE(other.rename(*other.find("Press C"), "press d"));
    EXPECT_TRUE(other.commit());
    expect_refused();

    // The old A can't be removed, so there must not be a new one.
    auto const make_again = [&] {
        presets = PdfPresets::load(*out);
        ASSERT_TRUE(presets.remove(*presets.find("Press A")));
        ASSERT_TRUE(presets.stage("Press A", {}));
    };
    make_again();
    prefs->setString(a + "/resolution", "72");
    expect_refused();

    // With what is stored now, the same is fine.
    make_again();
    EXPECT_TRUE(presets.commit());
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 3u);
    auto const index = presets.find("Press A");
    ASSERT_TRUE(index);
    expect_settings(presets.list()[*index].settings, {});
    EXPECT_TRUE(presets.find("Press B") && presets.find("Press D"));
}

TEST_F(PdfExportSettingsTest, PresetChangesKeepGroupsNamedLikeOptions)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    for (auto name : {"Press A", "Press B", "Press C"}) ASSERT_TRUE(presets.stage(name, changed_settings()));
    EXPECT_TRUE(presets.commit());
    std::vector<std::string> paths;
    for (auto const &preset : presets.list()) {
        paths.push_back(preset.path.raw());
        for (auto key : {"/name/future", "/jpegRgb/future", "/bleedTop/deep/future"}) {
            prefs->setString(paths.back() + key, "kept");
        }
    }

    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 3u);
    ASSERT_TRUE(presets.stage("Press C", {}, true));
    ASSERT_TRUE(presets.rename(1, "Press E"));
    ASSERT_TRUE(presets.remove(0));
    EXPECT_TRUE(presets.commit());
    auto values = stored_values(PRESETS);
    for (auto const &path : paths) {
        SCOPED_TRACE(path);
        for (auto key : {"/name/future", "/jpegRgb/future", "/bleedTop/deep/future"}) {
            EXPECT_EQ(values[path + key], "kept") << key;
        }
    }
    // The values with those names are gone from the removed preset all the same, and so are the others.
    for (auto key : {"/name", "/jpegRgb", "/bleedTop", "/resolution"}) {
        EXPECT_TRUE(values[paths[0] + key].empty()) << key;
        EXPECT_TRUE(prefs->getString(paths[0] + key).empty()) << key;
    }

    // A new preset with the name doesn't get what was kept of the old one.
    ASSERT_TRUE(presets.stage("Press A", {}));
    EXPECT_TRUE(presets.commit());
    EXPECT_NE(presets.list().back().path.raw(), paths[0]);
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 3u);
    EXPECT_EQ(presets.list()[0].name, "Press E");
    expect_settings(presets.list()[0].settings, changed_settings());
    expect_settings(presets.list()[1].settings, {});
    EXPECT_EQ(presets.list()[2].name, "Press A");
}

TEST_F(PdfExportSettingsTest, SavedPresetsFitTheWriterAndKeepTheirVersion)
{
    auto out = output(), old = output(false);
    ASSERT_TRUE(out && old);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", {}));
    presets.commit();

    presets = PdfPresets::load(*old);
    ASSERT_EQ(presets.list().size(), 1u);
    EXPECT_EQ(presets.list()[0].settings.version, "PDF-2.0");
    EXPECT_FALSE(presets.list()[0].settings.is_modified(PdfExportSettings::defaults(*old)));
    // Saving another one leaves this one as it was stored.
    ASSERT_TRUE(presets.stage("Press B", presets.list()[0].settings));
    presets.commit();
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    EXPECT_EQ(presets.list()[0].settings.version, "PDF-1.7");
    EXPECT_EQ(presets.list()[1].settings.version, "PDF-2.0");
}

TEST_F(PdfExportSettingsTest, SavedPresetsFromBeforeTheLayersOptionKeepLayers)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", changed_settings()));
    ASSERT_TRUE(presets.stage("Flat", changed_settings()));
    presets.commit();
    auto const path = presets.list()[0].path;
    prefs->remove(path + "/preserveLayers");
    // The answer of the last export has no part in this.
    out->set_param_bool("preserveLayers", false);
    auto const before = stored_values();
    ASSERT_FALSE(before.contains(path.raw() + "/preserveLayers"));

    presets = PdfPresets::load(*out);
    EXPECT_EQ(stored_values(), before);
    EXPECT_EQ(presets.check("Old"), PdfPresets::NameCheck::Exists);
    ASSERT_EQ(presets.list().size(), 2u);
    auto expected = changed_settings();
    expected.layers = true;
    expect_settings(presets.list()[0].settings, expected);
    expect_settings(presets.list()[1].settings, changed_settings());

    // Saving another preset leaves the old one alone, and replacing it stores the answer.
    ASSERT_TRUE(presets.stage("Flat", {}, true));
    presets.commit();
    EXPECT_FALSE(stored_values(path).contains(path.raw() + "/preserveLayers"));
    ASSERT_TRUE(presets.stage("Old", changed_settings(), true));
    presets.commit();
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    expect_settings(presets.list()[0].settings, changed_settings());
    expect_settings(presets.list()[1].settings, {});
}

TEST_F(PdfExportSettingsTest, LayersArePreservedByDefaultAndStagedUntilAccepted)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    EXPECT_TRUE(PdfExportSettings{}.layers);
    EXPECT_TRUE(settings.layers);
    settings.layers = false;
    // The artwork is all there, so this is nothing to warn about.
    EXPECT_FALSE(settings.has_warnings());
    EXPECT_TRUE(out->get_param_bool("preserveLayers"));
    for (auto text : {"embed", "paths", "LaTeX"}) {
        for (bool keep : {false, true}) {
            settings.text = text;
            settings.layers = keep;
            settings.apply(*out);
            auto const loaded = PdfExportSettings::load(*out);
            EXPECT_EQ(loaded.text, text);
            EXPECT_EQ(loaded.layers, keep);
            EXPECT_TRUE(loaded.hyperlinks);
        }
    }
}

TEST_F(PdfExportSettingsTest, FreshWriterPreservesLayersAndKeepsASavedChoice)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    char const *layers = "/extensions/org.inkscape.output.pdf.capypdf.preserveLayers";
    for (bool saved : {true, false}) {
        if (saved) {
            prefs->setBool(layers, false);
        } else {
            prefs->remove(layers);
        }
        Extension::Internal::PdfOutput::init();
        auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
        ASSERT_TRUE(out);
        // The other answer stands in for a writer that doesn't have the option.
        EXPECT_EQ(out->get_param_bool("preserveLayers", saved), !saved);
        EXPECT_EQ(PdfExportSettings::load(*out).layers, !saved);
    }
}

TEST_F(PdfExportSettingsTest, ExportRowsKeepTheirLayersChoice)
{
    using namespace UI::Dialog::ExportPlanning;
    constexpr char const *id = "org.inkscape.output.pdf.capypdf";
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(std::string("/extensions/") + id + ".preserveLayers");
    Extension::Internal::PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get(id));
    ASSERT_TRUE(out);
    auto encode = [&](Options const &options, char const *writer) {
        Recipe recipe;
        recipe.row.format.suffix = "-print";
        recipe.id = writer;
        recipe.options = options;
        return encode_rows({recipe});
    };
    for (bool keep : {false, true}) {
        SCOPED_TRACE(keep);
        out->set_param_bool("preserveLayers", keep);
        auto const options = read_options(*out);
        ASSERT_TRUE(options.contains("preserveLayers"));
        auto const rows = decode_rows(encode(options, id));
        ASSERT_EQ(rows.size(), 1u);
        // Older writers have no switch for these options. Their rows keep the original defaults.
        auto expected = options;
        expected.emplace("embedThumbnails", "false");
        expected.emplace("fastWebView", "false");
        expected.emplace("compressContent", "true");
        expected.emplace("predictRgbImages", "false");
        expected.emplace("monoPng1Bit", "false");
        expected.emplace("keepRetainedGrayIcc", "false");
        expected.emplace("downsampleRgb", "off");
        expected.emplace("downsampleGray", "off");
        expected.emplace("jpegRgb", "off");
        expected.emplace("jpegGray", "off");
        EXPECT_EQ(rows[0].options, expected);
        // The row decides, whatever was chosen for another PDF since.
        out->set_param_bool("preserveLayers", !keep);
        apply_options(*out, rows[0].options);
        EXPECT_EQ(PdfExportSettings::load(*out).layers, keep);
    }
    // A row from before the option has layers, also after a PDF without them.
    auto old = read_options(*out);
    ASSERT_EQ(old.erase("preserveLayers"), 1u);
    auto rows = decode_rows(encode(old, id));
    ASSERT_EQ(rows.size(), 1u);
    out->set_param_bool("preserveLayers", false);
    apply_options(*out, rows[0].options);
    EXPECT_TRUE(PdfExportSettings::load(*out).layers);
    // Nothing is added to a row without options of its own, or to another writer's.
    rows = decode_rows(encode({}, id));
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_TRUE(rows[0].options.empty());
    rows = decode_rows(encode(old, "org.inkscape.output.ai.native"));
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].options, old);
}

TEST_F(PdfExportSettingsTest, ReviewDroppedSettingsPreservesUnrelatedBleedEdits)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto original = PdfExportSettings::defaults(*out);
    original.page_bleed = false;
    original.custom_bleed.fill(3);
    original.apply(*out);
    auto const dir = g_dir_make_tmp("proof-review-XXXXXX", nullptr);
    ASSERT_TRUE(dir);
    auto const path = Glib::build_filename(dir, "Print settings.JOBOPTIONS");
    auto cleanup = scope_exit([&] {
        g_unlink(path.c_str());
        g_rmdir(dir);
        g_free(dir);
    });
    auto const file = Gio::File::create_for_path(path);
    bool const accepted = run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto button = control<Gtk::Button>(dialog, "PdfCopyJobOptions");
        auto link = control<Gtk::CheckButton>(dialog, "PdfLinkBleedSides");
        auto thumbs = control<Gtk::CheckButton>(dialog, "PdfEmbedThumbnails");
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        std::array fields{control<Gtk::SpinButton>(dialog, "PdfBleedTop"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedRight"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedBottom"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedLeft")};
        ASSERT_TRUE(button && link && thumbs && sections);
        for (auto field : fields) ASSERT_TRUE(field);
        sections->select_row(*sections->get_row_at_index(2));
        link->set_active(true);
        ASSERT_FALSE(thumbs->get_active());

        auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(button->gobj()));
        auto release = scope_exit([&] { g_object_unref(controllers); });
        GtkDropTarget *target = nullptr;
        for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            auto control = g_list_model_get_item(controllers, i);
            if (GTK_IS_DROP_TARGET(control)) target = GTK_DROP_TARGET(control);
            g_object_unref(control); // The button owns its controllers.
        }
        ASSERT_TRUE(target);
        EXPECT_EQ(gtk_drop_target_get_actions(target), GDK_ACTION_COPY);
        auto drop = [&](std::vector<GFile *> files) {
            GValue value = G_VALUE_INIT;
            g_value_init(&value, GDK_TYPE_FILE_LIST);
            g_value_take_boxed(&value, gdk_file_list_new_from_array(files.data(), files.size()));
            gboolean handled = false;
            g_signal_emit_by_name(target, "drop", &value, 1., 1., &handled);
            g_value_unset(&value);
            return bool(handled);
        };
        EXPECT_FALSE(drop({file->gobj(), file->gobj()}));
        EXPECT_FALSE(drop({Gio::File::create_for_path(path + ".txt")->gobj()}));
        EXPECT_FALSE(drop({Gio::File::create_for_uri("https://example.invalid/file.joboptions")->gobj()}));

        auto review = [&](std::string const &bytes, char const *choice) {
            Glib::file_set_contents(path, bytes);
            ASSERT_TRUE(drop({file->gobj()}));
            EXPECT_FALSE(drop({file->gobj()}));
            EXPECT_FALSE(open_window("PdfJobOptionsReview"));
            bool seen = false;
            auto response = Glib::signal_timeout().connect([&] {
                auto modal = open_window("PdfJobOptionsReview");
                if (!modal) return true;
                seen = true;
                if (!click(*modal, choice)) modal->response(Gtk::ResponseType::CANCEL);
                return false;
            }, 50);
            auto const end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
            while (!seen && g_get_monotonic_time() < end) Glib::MainContext::get_default()->iteration(true);
            response.disconnect();
            EXPECT_TRUE(seen);
            EXPECT_EQ(Glib::file_get_contents(path), bytes);
        };
        auto const preview = "<< /DoThumbnails true >> setdistillerparams";
        review(preview, "PdfJobOptionsCancel");
        EXPECT_TRUE(link->get_active() && !thumbs->get_active());
        review(preview, "PdfJobOptionsApply");
        EXPECT_TRUE(link->get_active() && thumbs->get_active());
        fields[0]->set_value(6);
        for (auto field : fields) EXPECT_DOUBLE_EQ(field->get_value(), 6);
        review("<< /OtherNamespaces [ << /Namespace [(Adobe)(CreativeSuite)(2.0)] "
               "/BleedOffset [1 2 3 4] >> ] >> setdistillerparams", "PdfJobOptionsApply");
        EXPECT_FALSE(link->get_active());
        std::array const sides{1, 4, 3, 2};
        for (unsigned i = 0; i < fields.size(); ++i) EXPECT_DOUBLE_EQ(fields[i]->get_value(), sides[i]);
        fields[0]->set_value(8);
        EXPECT_DOUBLE_EQ(fields[3]->get_value(), 2);
        // Closing the PDF dialog before the idle must discard the queued file.
        EXPECT_TRUE(drop({file->gobj()}));
    });
    EXPECT_FALSE(accepted);
    expect_settings(PdfExportSettings::load(*out), original);
    auto context = Glib::MainContext::get_default();
    for (int i = 0; i < 60 && context->pending(); ++i) context->iteration(false);
    EXPECT_FALSE(open_window("PdfJobOptionsReview"));
}

TEST_F(PdfExportSettingsTest, ReviewJobOptionsRequiresExplicitApply)
{
    namespace JO = UI::Dialog::JobOptions;
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto const original = PdfExportSettings::load(*out);
    auto const before = stored_values(PRESETS);

    auto const accepted = run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto button = control<Gtk::Button>(dialog, "PdfCopyJobOptions");
        ASSERT_TRUE(button && button->get_mapped() && button->is_sensitive());
        EXPECT_TRUE(button->get_use_underline() && !button->get_tooltip_text().empty());
        auto prompt = [&](JO::Preview const &draft, char const *action, bool narrow = false) {
            bool reached = false, resized = false;
            auto callback = Glib::signal_timeout().connect([&] {
                auto modal = open_window("PdfJobOptionsReview");
                if (!modal) return true;
                if (narrow && !resized) {
                    modal->set_default_size(320, -1);
                    resized = true;
                    return true; // Let GTK wrap the labels at the new width.
                }
                reached = true;
                auto cancel = control<Gtk::Button>(*modal, draft.can_apply() ? "PdfJobOptionsCancel" : "PdfJobOptionsClose");
                EXPECT_TRUE(cancel && modal->get_default_widget() == cancel);
                EXPECT_EQ(control<Gtk::Button>(*modal, "PdfJobOptionsApply") != nullptr, draft.can_apply());
                if (draft.can_apply()) {
                    auto listed = control<Gtk::Label>(*modal, "PdfJobOptionsChoices");
                    auto skipped = control<Gtk::Label>(*modal, "PdfJobOptionsSkipped");
                    EXPECT_TRUE(listed && !listed->get_use_markup() && !listed->get_text().empty());
                    EXPECT_TRUE(skipped && !skipped->get_text().empty());
                    if (narrow) {
                        auto warnings = control<Gtk::Label>(*modal, "PdfJobOptionsWarnings");
                        for (auto label : {listed, warnings}) {
                            EXPECT_TRUE(label && label->get_mapped() && label->get_wrap() && label->get_selectable() &&
                                        !label->get_use_markup() && !label->get_layout()->is_ellipsized());
                        }
                        if (listed && warnings) {
                            auto const choices = listed->get_text().raw();
                            auto const detail = warnings->get_text().raw();
                            EXPECT_NE(choices.find(draft.choices.front().raw()), std::string::npos);
                            for (auto const &warning : draft.warnings) {
                                EXPECT_NE(detail.find(warning.raw()), std::string::npos) << warning.raw();
                            }
                            auto const shown = choices + "\n" + detail;
                            for (auto term : {"150", "225", "PNG"}) EXPECT_NE(shown.find(term), std::string::npos);
                        }
                    }
                } else {
                    auto error = control<Gtk::Label>(*modal, "PdfJobOptionsError");
                    EXPECT_TRUE(error && !error->get_use_markup() && !error->get_text().empty());
                }
                if (!click(*modal, action)) modal->response(Gtk::ResponseType::CANCEL);
                return false;
            }, 120);
            auto const ok = JO::review(dialog, draft);
            callback.disconnect();
            EXPECT_TRUE(reached);
            return ok;
        };
        JO::Capabilities all{true, true, true, true, true, true, true};
        auto const valid = JO::preview("<< /DoThumbnails true /Unsupported 1 >> setdistillerparams", original, all);
        ASSERT_TRUE(valid.can_apply());
        EXPECT_FALSE(prompt(valid, "PdfJobOptionsCancel"));
        EXPECT_TRUE(prompt(valid, "PdfJobOptionsApply"));
        auto const rgb = JO::preview("<< /DownsampleColorImages true /ColorImageDownsampleType /Bicubic "
                                     "/ColorImageResolution 150 /ColorImageDownsampleThreshold 1.5 >> setdistillerparams",
                                     original, all);
        ASSERT_TRUE(rgb.can_apply());
        ASSERT_FALSE(rgb.warnings.empty());
        EXPECT_EQ(rgb.skipped, 0u);
        auto expected = original;
        expected.downsample_rgb = "150";
        expect_settings(rgb.settings, expected);
        // The review returns a choice to the surrounding dialog. Neither
        // button commits it to the writer or saves a preset.
        EXPECT_FALSE(prompt(rgb, "PdfJobOptionsCancel", true));
        expect_settings(PdfExportSettings::load(*out), original);
        EXPECT_EQ(stored_values(PRESETS), before);
        EXPECT_TRUE(prompt(rgb, "PdfJobOptionsApply", true));
        expect_settings(PdfExportSettings::load(*out), original);
        EXPECT_EQ(stored_values(PRESETS), before);
        // A grayscale reduction that stays on is named here, before Apply, and wraps in a narrow window too.
        auto with_gray = all;
        with_gray.downsample_gray = true;
        auto active = original;
        active.downsample_gray = "150";
        auto const kept = JO::preview("<< /DoThumbnails true >> setdistillerparams", active, with_gray);
        ASSERT_TRUE(kept.can_apply());
        ASSERT_EQ(kept.warnings.size(), 1u);
        EXPECT_FALSE(prompt(kept, "PdfJobOptionsCancel", true));
        expect_settings(PdfExportSettings::load(*out), original);
        // So is each JPEG quality that stays on, although this file says nothing about pictures.
        with_gray.jpeg_rgb = true;
        with_gray.jpeg_gray = true;
        active.jpeg_rgb = "95";
        active.jpeg_gray = "60";
        auto const lossy = JO::preview("<< /DoThumbnails true >> setdistillerparams", active, with_gray);
        ASSERT_TRUE(lossy.can_apply());
        ASSERT_EQ(lossy.warnings.size(), 3u);
        EXPECT_FALSE(prompt(lossy, "PdfJobOptionsCancel", true));
        expect_settings(PdfExportSettings::load(*out), original);
        EXPECT_FALSE(prompt(JO::preview("<< /Bad (value) >> setdistillerparams", original, all), "PdfJobOptionsClose"));
        EXPECT_FALSE(prompt(JO::preview("incomplete", original, all), "PdfJobOptionsClose"));
    });
    EXPECT_FALSE(accepted);
    EXPECT_FALSE(PdfExportSettings::load(*out).is_modified(original));
    EXPECT_EQ(stored_values(PRESETS), before);
}

TEST_F(PdfExportSettingsTest, LongJobOptionsReviewShowsWarningsWithoutScrolling)
{
    namespace JO = UI::Dialog::JobOptions;
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto const original = PdfExportSettings::load(*out);
    auto current = original;
    current.downsample_rgb = "96";
    auto draft = JO::preview(R"ps(
        << /CompatibilityLevel 1.7 /CompressPages true /Optimize false /DoThumbnails true
           /DownsampleColorImages true /ColorImageDownsampleType /Average
           /ColorImageResolution 300 /ColorImageDownsampleThreshold 1.5
           /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)]
             /AddCropMarks true /AddRegMarks true /AddColorBars true /AddPageInfo true
             /MarksOffset 6 /MarksWeight .25 /IncludeHyperlinks true /IncludeLayers true
             /UseDocumentBleed false /BleedOffset [9 9 9 9]
           >>]
        >> setdistillerparams
    )ps", current, JO::Capabilities{true, true, true, true, true, true, true});
    ASSERT_TRUE(draft.can_apply()) << draft.error;
    EXPECT_EQ(draft.choices.size(), 13u);
    EXPECT_EQ(draft.skipped, 4u);
    ASSERT_EQ(draft.warnings.size(), 1u);
    // Make the list too long for the window with any font.
    for (int i = 1; i <= 20; ++i) draft.choices.emplace_back("Synthetic setting " + std::to_string(i));

    EXPECT_FALSE(run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto inspect = [&](Gtk::Dialog &modal) {
            auto cancel = control<Gtk::Button>(modal, "PdfJobOptionsCancel");
            auto title = control<Gtk::Label>(modal, "PdfJobOptionsWarningsTitle");
            auto warnings = control<Gtk::Label>(modal, "PdfJobOptionsWarnings");
            auto heading = control<Gtk::Label>(modal, "PdfJobOptionsChoicesTitle");
            auto choices = control<Gtk::Label>(modal, "PdfJobOptionsChoices");
            ASSERT_TRUE(cancel && title && warnings && heading && choices);
            EXPECT_TRUE(modal.get_modal());
            EXPECT_TRUE(modal.get_default_widget() == cancel);
            EXPECT_TRUE(modal.get_focus() == cancel);
            // The numbers that stay active, not the 300 ppi the file asks for.
            for (auto number : {"96", "144"}) {
                EXPECT_NE(warnings->get_text().raw().find(number), std::string::npos) << number;
            }

            auto view = gtk_widget_get_ancestor(GTK_WIDGET(warnings->gobj()), GTK_TYPE_SCROLLED_WINDOW);
            ASSERT_TRUE(view);
            auto adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(view));
            EXPECT_DOUBLE_EQ(gtk_adjustment_get_value(adjustment), 0);
            // If everything fitted, the order would prove nothing.
            ASSERT_GT(gtk_adjustment_get_upper(adjustment), gtk_adjustment_get_page_size(adjustment));
            auto bounds = [view](Gtk::Label &label) {
                graphene_rect_t box{};
                EXPECT_TRUE(gtk_widget_compute_bounds(GTK_WIDGET(label.gobj()), view, &box));
                return box;
            };
            auto const height = gtk_widget_get_height(view);
            for (auto label : {title, warnings}) {
                auto const box = bounds(*label);
                EXPECT_TRUE(label->get_mapped());
                EXPECT_GT(box.size.height, 0);
                EXPECT_GE(box.origin.y, 0);
                EXPECT_LE(box.origin.y + box.size.height, height) << label->get_text().raw();
            }
            auto const list = bounds(*choices);
            EXPECT_LT(bounds(*warnings).origin.y, bounds(*heading).origin.y);
            EXPECT_GT(list.origin.y + list.size.height, height);
        };
        bool reached = false;
        int ticks = 0;
        auto callback = Glib::signal_timeout().connect([&] {
            auto modal = open_window("PdfJobOptionsReview");
            if (!modal || ++ticks < 3) return true; // Let GTK lay out the labels.
            reached = true;
            inspect(*modal);
            if (!click(*modal, "PdfJobOptionsCancel")) modal->response(Gtk::ResponseType::CANCEL);
            return false;
        }, 120);
        EXPECT_FALSE(JO::review(dialog, draft));
        callback.disconnect();
        EXPECT_TRUE(reached);
    }));
    expect_settings(PdfExportSettings::load(*out), original);
}

TEST_F(PdfExportSettingsTest, WheelLeavesClosedListsAloneAndKeysStillChangeThem)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto const original = PdfExportSettings::defaults(*out);
    original.apply(*out);
    EXPECT_FALSE(run_options(*out, "PdfCancel", [](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        ASSERT_TRUE(sections);
        struct Row { char const *name; int section; char const *next; };
        for (auto const &row : {Row{"PdfCompatibility", 0, "PDF-2.0"}, Row{"PdfTextMode", 4, "paths"},
                                Row{"PdfResolutionPreset", 4, "other"}, Row{"PdfDownsampleGray", 1, "96"},
                                Row{"PdfJpegRgb", 1, "95"}, Row{"PdfJpegGray", 1, "95"}}) {
            SCOPED_TRACE(row.name);
            sections->select_row(*sections->get_row_at_index(row.section));
            auto combo = control<Gtk::ComboBoxText>(dialog, row.name);
            ASSERT_TRUE(combo && combo->get_mapped() && combo->is_sensitive());
            auto const before = combo->get_active_id();
            auto const widget = GTK_WIDGET(combo->gobj());

            unsigned guards = 0;
            auto controllers = gtk_widget_observe_controllers(widget);
            for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
                auto item = g_list_model_get_item(controllers, i);
                auto unref = scope_exit([&] { g_object_unref(item); });
                if (!GTK_IS_EVENT_CONTROLLER_SCROLL(item)) continue;
                auto wheel = GTK_EVENT_CONTROLLER(item);
                if (gtk_event_controller_get_propagation_phase(wheel) != GTK_PHASE_CAPTURE) continue;
                ++guards;
                // With this limit GTK keeps events for the open list away from the guard.
                EXPECT_EQ(gtk_event_controller_get_propagation_limit(wheel), GTK_LIMIT_SAME_NATIVE);
                gboolean handled = FALSE;
                g_signal_emit_by_name(wheel, "scroll", 0., 1., &handled);
                EXPECT_TRUE(handled);
            }
            g_object_unref(controllers);
            EXPECT_EQ(guards, 1u);
            EXPECT_EQ(combo->get_active_id(), before);

            // That only holds if the list really has a surface of its own.
            unsigned lists = 0;
            for (auto child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
                if (!GTK_IS_POPOVER(child)) continue;
                ++lists;
                EXPECT_TRUE(gtk_widget_get_native(child) != gtk_widget_get_native(widget));
            }
            EXPECT_EQ(lists, 1u);

            // GTK's own action for the arrow keys.
            g_signal_emit_by_name(widget, "move-active", GTK_SCROLL_STEP_DOWN);
            EXPECT_EQ(combo->get_active_id(), row.next);
        }
    }));
    expect_settings(PdfExportSettings::load(*out), original);
}

TEST_F(PdfExportSettingsTest, FastWebViewDefaultsOffAndFollowsPresetsAndRows)
{
    using namespace UI::Dialog::ExportPlanning;
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::offers_fast_web_view(*out));
    EXPECT_FALSE(PdfExportSettings::offers_fast_web_view(*bare));
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_FALSE(settings.fast_web_view);
    settings.fast_web_view = true;
    settings.apply(*out);
    EXPECT_TRUE(PdfExportSettings::load(*out).fast_web_view);
    EXPECT_NO_THROW(settings.apply(*bare));
    EXPECT_FALSE(PdfExportSettings::load(*bare).fast_web_view);

    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("Web", settings));
    presets.commit();
    prefs->remove(presets.list()[0].path + "/fastWebView");
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    EXPECT_FALSE(presets.list()[0].settings.fast_web_view);
    EXPECT_TRUE(presets.list()[1].settings.fast_web_view);

    Recipe web;
    web.id = "org.inkscape.output.pdf.capypdf";
    web.options = read_options(*out);
    auto old = web;
    ASSERT_EQ(old.options.erase("fastWebView"), 1u);
    auto const rows = decode_rows(encode_rows({old, web}));
    ASSERT_EQ(rows.size(), 2u);
    apply_options(*out, rows.front().options);
    EXPECT_FALSE(PdfExportSettings::load(*out).fast_web_view);
    apply_options(*out, rows.back().options);
    EXPECT_TRUE(PdfExportSettings::load(*out).fast_web_view);
}

TEST_F(PdfExportSettingsTest, FastWebViewIsStagedForStandalonePdf)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    PdfExportSettings::defaults(*out).apply(*out);
    for (bool save : {false, true}) {
        bool const accepted = run_options(*out, save ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
            auto web = control<Gtk::CheckButton>(dialog, "PdfFastWebView");
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
            auto summary = control<Gtk::Label>(dialog, "PdfSummary");
            ASSERT_TRUE(web && preset && mode && summary);
            EXPECT_TRUE(web->get_mapped() && web->is_sensitive() && web->grab_focus());
            EXPECT_TRUE(web->get_use_underline() && !web->get_tooltip_text().empty());
            EXPECT_FALSE(web->get_active());
            ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(web->gobj())));
            EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[PROOF Default]")));
            EXPECT_TRUE(summary->get_text().find(_("Optimize for Fast Web View")) != Glib::ustring::npos);
            mode->set_active_id("LaTeX");
            EXPECT_FALSE(web->get_visible());
            EXPECT_TRUE(summary->get_text().find(_("Optimize for Fast Web View")) == Glib::ustring::npos);
            mode->set_active_id("paths");
            EXPECT_TRUE(web->is_visible() && web->get_active());
            EXPECT_FALSE(out->get_param_bool("fastWebView"));
        }, save);
        EXPECT_EQ(accepted, save);
        EXPECT_EQ(PdfExportSettings::load(*out).fast_web_view, save);
    }
}

TEST_F(PdfExportSettingsTest, FastWebViewKeepsTheRequestWhenTheHelperIsMissing)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    using Extension::Internal::PdfOutput;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out && PdfExportSettings::offers_fast_web_view(*out));
    auto pdf = dynamic_cast<PdfOutput *>(out->get_imp());
    ASSERT_TRUE(pdf);
    if (pdf->fast_web_view_available()) GTEST_SKIP() << "The local helper is available";
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    settings.fast_web_view = true;
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Web", settings));
    presets.commit();
    auto const before = stored_values(PRESETS);
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto web = control<Gtk::CheckButton>(dialog, "PdfFastWebView");
        auto detail = control<Gtk::Label>(dialog, "PdfFastWebDetail");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto warnings = control<Gtk::Label>(dialog, "PdfSummaryWarnings");
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        ASSERT_TRUE(web && detail && preset && warnings && sections);
        EXPECT_TRUE(web->get_mapped() && detail->get_mapped());
        EXPECT_FALSE(web->get_active() || web->is_sensitive());
        preset->set_active(1);
        ASSERT_TRUE(web->get_active() && web->is_sensitive());
        auto const blocked = detail->get_text();
        EXPECT_FALSE(blocked.empty());
        // It comes before any other warning, because the PDF can't be saved.
        EXPECT_TRUE(warnings->is_visible());
        EXPECT_EQ(warnings->get_text().raw().find(blocked.raw()), 0u);
        sections->select_row(*sections->get_row_at_index(6));
        bool responded = false;
        auto connection = dialog.signal_response().connect([&](int) { responded = true; });
        click(dialog, "PdfSave");
        connection.disconnect();
        ASSERT_FALSE(responded);
        EXPECT_TRUE(UI::contains_focus(*web));
        EXPECT_TRUE(gtk_widget_activate(GTK_WIDGET(web->gobj())));
        EXPECT_FALSE(web->get_active() || web->is_sensitive());
        EXPECT_EQ(warnings->get_text().raw().find(blocked.raw()), std::string::npos);
    }, false);
    EXPECT_TRUE(accepted);
    EXPECT_FALSE(out->get_param_bool("fastWebView"));
    EXPECT_EQ(stored_values(PRESETS), before);
}

TEST_F(PdfExportSettingsTest, ContentCompressionDefaultsOnForOlderPresetsAndRows)
{
    using namespace UI::Dialog::ExportPlanning;
    auto out = output(), bare = output(true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    EXPECT_TRUE(PdfExportSettings::can_choose_compression(*out));
    EXPECT_FALSE(PdfExportSettings::can_choose_compression(*bare));
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_TRUE(settings.compress_content);
    settings.compress_content = false;
    settings.apply(*out);
    EXPECT_FALSE(PdfExportSettings::load(*out).compress_content);
    EXPECT_NO_THROW(settings.apply(*bare));
    EXPECT_TRUE(PdfExportSettings::load(*bare).compress_content);

    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    presets.commit();
    prefs->remove(presets.list()[0].path + "/compressContent");
    for (auto writer : {bare, out}) {
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        EXPECT_TRUE(loaded.list()[0].settings.compress_content);
        EXPECT_EQ(loaded.list()[1].settings.compress_content, writer == bare);
    }

    Recipe current;
    current.id = "org.inkscape.output.pdf.capypdf";
    current.options = read_options(*out);
    auto old = current;
    ASSERT_EQ(old.options.erase("compressContent"), 1u);
    auto const rows = decode_rows(encode_rows({old, current}));
    ASSERT_EQ(rows.size(), 2u);
    apply_options(*out, rows[0].options);
    EXPECT_TRUE(PdfExportSettings::load(*out).compress_content);
    apply_options(*out, rows[1].options);
    EXPECT_FALSE(PdfExportSettings::load(*out).compress_content);
}

TEST_F(PdfExportSettingsTest, RgbPredictionDefaultsOffForOldRowsPresetsAndWriters)
{
    using namespace UI::Dialog::ExportPlanning;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_predict_rgb(*out));
    EXPECT_FALSE(PdfExportSettings::can_predict_rgb(*bare));
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_FALSE(settings.rgb_prediction);
    settings.compress_content = false;
    settings.rgb_prediction = true;
    settings.apply(*out);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    presets.commit();
    Preferences::get()->remove(presets.list()[0].path + "/predictRgbImages");
    Recipe web;
    web.id = "org.inkscape.output.pdf.capypdf";
    web.options = read_options(*out);
    auto old = web;
    ASSERT_EQ(old.options.erase("predictRgbImages"), 1u);
    auto const rows = decode_rows(encode_rows({old, web}));
    ASSERT_EQ(rows.size(), 2u);
    for (auto writer : {bare, out}) {
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        for (unsigned i : {0u, 1u}) {
            auto expected = settings;
            expected.rgb_prediction = i == 1 && writer == out;
            expect_settings(loaded.list()[i].settings, expected);
            ASSERT_NO_THROW(apply_options(*writer, rows[i].options));
            expect_settings(PdfExportSettings::load(*writer), expected);
        }
    }
}

TEST_F(PdfExportSettingsTest, RgbPredictionIsIndependentAndStagedForStandalonePdf)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto const enabled = _("Try lossless optimization for eligible RGB pictures\n");
    auto const standard = _("Use standard compression for lossless RGB pictures\n");
    auto settings = PdfExportSettings::defaults(*out);
    settings.compress_content = false;
    for (auto writer : {bare, out}) {
        settings.apply(*writer);
        bool const accepted = run_options(*writer, "PdfSave", [&](Gtk::Dialog &dialog) {
            auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
            auto rgb = control<Gtk::CheckButton>(dialog, "PdfRgbPrediction");
            auto detail = control<Gtk::Label>(dialog, "PdfRgbDetail");
            auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
            auto summary = control<Gtk::Label>(dialog, "PdfSummary");
            ASSERT_TRUE(sections && rgb && detail && mode && summary);
            sections->select_row(*sections->get_row_at_index(1));
            if (writer == bare) {
                EXPECT_FALSE(rgb->get_visible() || detail->get_visible());
                EXPECT_TRUE(summary->get_text().find(standard) == Glib::ustring::npos);
                return;
            }
            EXPECT_TRUE(rgb->get_mapped() && rgb->get_use_underline() && rgb->grab_focus());
            EXPECT_TRUE(detail->is_visible() && !detail->get_text().empty());
            EXPECT_TRUE(summary->get_text().find(standard) != Glib::ustring::npos);
            ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(rgb->gobj())));
            EXPECT_TRUE(summary->get_text().find(enabled) != Glib::ustring::npos);
            mode->set_active_id("LaTeX");
            EXPECT_FALSE(rgb->get_visible() || detail->get_visible());
            EXPECT_TRUE(summary->get_text().find(enabled) == Glib::ustring::npos);
            mode->set_active_id("embed");
            EXPECT_TRUE(rgb->is_visible() && rgb->get_active());
            EXPECT_FALSE(out->get_param_bool("predictRgbImages"));
        });
        ASSERT_TRUE(accepted);
        settings.rgb_prediction = writer == out;
        expect_settings(PdfExportSettings::load(*writer), settings);
    }
}

TEST_F(PdfExportSettingsTest, MonoPng1BitDefaultsOffForOldRowsPresetsAndWriters)
{
    using namespace UI::Dialog::ExportPlanning;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_keep_mono_png(*out));
    EXPECT_FALSE(PdfExportSettings::can_keep_mono_png(*bare));
    EXPECT_FALSE(PdfExportSettings::load(*out).mono_png_1bit);
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_FALSE(settings.mono_png_1bit);
    settings.mono_png_1bit = true;
    EXPECT_FALSE(settings.has_warnings());
    settings.rgb_prediction = true;
    settings.downsample_rgb = "150";
    settings.downsample_gray = "300";
    settings.jpeg_rgb = "80";
    settings.jpeg_gray = "60";
    settings.apply(*out);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    ASSERT_TRUE(presets.commit());
    Preferences::get()->remove(presets.list()[0].path + "/monoPng1Bit");

    Recipe blank;
    blank.id = "org.inkscape.output.pdf.capypdf";
    auto latest = blank;
    latest.options = read_options(*out);
    auto old = latest;
    ASSERT_EQ(old.options.erase("monoPng1Bit"), 1u);
    auto const rows = decode_rows(encode_rows({old, latest, blank}));
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_TRUE(rows[2].options.empty());
    for (auto writer : {bare, out}) {
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        for (unsigned i : {0u, 1u}) {
            auto expected = settings;
            expected.mono_png_1bit = i == 1 && writer == out;
            expect_settings(loaded.list()[i].settings, expected);
            ASSERT_NO_THROW(apply_options(*writer, rows[i].options));
            expect_settings(PdfExportSettings::load(*writer), expected);
        }
    }
}

TEST_F(PdfExportSettingsTest, MonoPng1BitIsIndependentOfAdobeImageOptions)
{
    namespace JO = UI::Dialog::JobOptions;
    JO::Capabilities const available{true, true, true, true, true, true, true};
    for (bool keep : {false, true}) {
        PdfExportSettings current;
        current.mono_png_1bit = keep;
        current.downsample_rgb = "150";
        auto const draft = JO::preview("<< /DownsampleColorImages false /DownsampleMonoImages true "
                                       "/MonoImageFilter /CCITTFaxEncode >> setdistillerparams", current, available);
        ASSERT_TRUE(draft.can_apply()) << draft.error;
        EXPECT_EQ(draft.skipped, 2u);
        auto expected = current;
        expected.downsample_rgb = "off";
        expect_settings(draft.settings, expected);
    }
}

TEST_F(PdfExportSettingsTest, MonoPng1BitIsStagedAndHiddenForLatex)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto const enabled = _("Keep eligible 1-bit monochrome PNGs at full size (lossless Flate).\n");
    auto const standard = _("Use standard handling for monochrome PNGs.\n");
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    auto check = [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto mono = control<Gtk::CheckButton>(dialog, "PdfMonoPng1Bit");
        auto detail = control<Gtk::Label>(dialog, "PdfMonoPngDetail");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && mono && detail && mode && summary);
        sections->select_row(*sections->get_row_at_index(1));
        EXPECT_TRUE(mono->get_mapped() && mono->get_use_underline() && mono->grab_focus());
        EXPECT_TRUE(detail->is_visible() && detail->get_wrap() && !detail->get_text().empty());
        EXPECT_FALSE(mono->get_active());
        EXPECT_TRUE(summary->get_text().find(standard) != Glib::ustring::npos);
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(mono->gobj())));
        EXPECT_TRUE(summary->get_text().find(enabled) != Glib::ustring::npos);
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(mono->get_visible() || detail->get_visible());
        EXPECT_TRUE(summary->get_text().find(enabled) == Glib::ustring::npos);
        EXPECT_TRUE(summary->get_text().find(standard) == Glib::ustring::npos);
        mode->set_active_id("embed");
        EXPECT_TRUE(mono->is_visible() && mono->get_active());
        EXPECT_FALSE(out->get_param_bool("monoPng1Bit"));
    };
    EXPECT_FALSE(run_options(*out, "PdfCancel", check));
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_TRUE(run_options(*out, "PdfSave", check));
    settings.mono_png_1bit = true;
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_FALSE(run_options(*bare, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto mono = control<Gtk::CheckButton>(dialog, "PdfMonoPng1Bit");
        auto detail = control<Gtk::Label>(dialog, "PdfMonoPngDetail");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(mono && detail && summary);
        EXPECT_FALSE(mono->get_visible() || detail->get_visible());
        EXPECT_TRUE(summary->get_text().find(standard) == Glib::ustring::npos);
        EXPECT_TRUE(summary->get_text().find(enabled) == Glib::ustring::npos);
    }));
}

TEST_F(PdfExportSettingsTest, MonoPng1BitAndGrayJpegStayReachableInSmallWindow)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto const original = PdfExportSettings::defaults(*out);
    original.apply(*out);
    EXPECT_FALSE(run_options(*out, "PdfCancel", [](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto mono = control<Gtk::CheckButton>(dialog, "PdfMonoPng1Bit");
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfJpegGray");
        ASSERT_TRUE(sections && mono && gray);
        sections->select_row(*sections->get_row_at_index(1));

        // Use the minimum size for this theme and wait for GTK's layout and paint cycle.
        auto window = GTK_WIDGET(dialog.gobj());
        ASSERT_TRUE(gtk_widget_get_mapped(window));
        int width, height;
        gtk_widget_measure(window, GTK_ORIENTATION_HORIZONTAL, -1, &width, nullptr, nullptr, nullptr);
        gtk_widget_measure(window, GTK_ORIENTATION_VERTICAL, width, &height, nullptr, nullptr, nullptr);
        dialog.set_default_size(width, height);
        gtk_test_widget_wait_for_draw(window);
        auto scroll = gtk_widget_get_ancestor(GTK_WIDGET(mono->gobj()), GTK_TYPE_SCROLLED_WINDOW);
        ASSERT_TRUE(scroll);
        ASSERT_EQ(gtk_widget_get_ancestor(GTK_WIDGET(gray->gobj()), GTK_TYPE_SCROLLED_WINDOW), scroll);
        auto viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll));
        ASSERT_TRUE(GTK_IS_VIEWPORT(viewport));
        auto page = gtk_viewport_get_child(GTK_VIEWPORT(viewport));
        ASSERT_TRUE(page);
        auto adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
        ASSERT_GT(gtk_adjustment_get_page_size(adjustment), 0);
        GtkPolicyType vertical;
        gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(scroll), nullptr, &vertical);
        EXPECT_TRUE(vertical == GTK_POLICY_AUTOMATIC || vertical == GTK_POLICY_ALWAYS);

        // A mapped control can still be below the viewport. Scroll to each actual allocation.
        auto reach = [&](Gtk::Widget &widget) {
            SCOPED_TRACE(widget.get_name().raw());
            ASSERT_TRUE(widget.get_mapped() && widget.is_sensitive());
            graphene_rect_t box{};
            ASSERT_TRUE(gtk_widget_compute_bounds(widget.gobj(), page, &box));
            auto const before = gtk_adjustment_get_value(adjustment);
            auto const bottom = box.origin.y + box.size.height;
            gtk_adjustment_clamp_page(adjustment, box.origin.y, bottom);
            gtk_test_widget_wait_for_draw(window);
            if (bottom > before + gtk_adjustment_get_page_size(adjustment) + 1) {
                EXPECT_GT(gtk_adjustment_get_value(adjustment), before);
            }
            ASSERT_TRUE(gtk_widget_compute_bounds(widget.gobj(), viewport, &box));
            EXPECT_GT(box.size.width, 0);
            EXPECT_GT(box.size.height, 0);
            EXPECT_GE(box.origin.x, -1);
            EXPECT_GE(box.origin.y, -1);
            EXPECT_LE(box.origin.x + box.size.width, gtk_widget_get_width(viewport) + 1);
            EXPECT_LE(box.origin.y + box.size.height, gtk_widget_get_height(viewport) + 1);
            EXPECT_TRUE(widget.grab_focus() && UI::contains_focus(widget));
        };
        ASSERT_NO_FATAL_FAILURE(reach(*mono));
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(mono->gobj())));
        EXPECT_TRUE(mono->get_active());
        ASSERT_NO_FATAL_FAILURE(reach(*gray));
        g_signal_emit_by_name(gray->gobj(), "move-active", GTK_SCROLL_STEP_DOWN);
        EXPECT_EQ(gray->get_active_id(), "95");
        EXPECT_TRUE(mono->get_active());
    }));
    expect_settings(PdfExportSettings::load(*out), original);
}

TEST_F(PdfExportSettingsTest, RgbDownsamplingIsOptInForRowsPresetsAndWriters)
{
    using namespace UI::Dialog::ExportPlanning;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, false, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_downsample_rgb(*out));
    EXPECT_FALSE(PdfExportSettings::can_downsample_rgb(*bare));
    EXPECT_TRUE(PdfExportSettings::can_encode_jpeg(*out));
    EXPECT_FALSE(PdfExportSettings::can_encode_jpeg(*bare));
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_EQ(settings.jpeg_rgb, "off");
    auto const defaults = settings;
    settings.jpeg_rgb = "95";
    EXPECT_TRUE(settings.has_warnings());
    EXPECT_TRUE(settings.is_modified(defaults));
    EXPECT_EQ(settings.downsample_rgb, "off");
    settings.downsample_rgb = "300";
    EXPECT_TRUE(settings.has_warnings());
    settings.rgb_prediction = true;
    settings.compress_content = false;
    settings.apply(*out);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    presets.commit();
    Preferences::get()->remove(presets.list()[0].path + "/downsampleRgb");
    Preferences::get()->remove(presets.list()[0].path + "/jpegRgb");

    Recipe recent;
    recent.id = "org.inkscape.output.pdf.capypdf";
    recent.options = read_options(*out);
    auto old = recent;
    ASSERT_EQ(old.options.erase("downsampleRgb"), 1u);
    ASSERT_EQ(old.options.erase("jpegRgb"), 1u);
    auto rows = decode_rows(encode_rows({old, recent}));
    ASSERT_EQ(rows.size(), 2u);
    for (auto writer : {bare, out}) {
        ASSERT_NO_THROW(settings.apply(*writer));
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        for (unsigned i : {0u, 1u}) {
            auto expected = settings;
            if (i == 0 || writer == bare) {
                expected.downsample_rgb = "off";
                expected.jpeg_rgb = "off";
            }
            expect_settings(loaded.list()[i].settings, expected);
            ASSERT_NO_THROW(apply_options(*writer, rows[i].options));
            expect_settings(PdfExportSettings::load(*writer), expected);
        }
    }
    out->set_param_any("downsampleRgb", "150ppi");
    EXPECT_EQ(PdfExportSettings::load(*out).downsample_rgb, "off");
    settings.jpeg_rgb = "95percent";
    settings.apply(*out);
    EXPECT_STREQ(out->get_param_optiongroup("jpegRgb"), "off");
}

TEST_F(PdfExportSettingsTest, RgbDownsamplingIsStagedForStandalonePdf)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, false, false);
    ASSERT_TRUE(out && bare);
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    auto check = [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto sampling = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleRgb");
        auto jpeg = control<Gtk::ComboBoxText>(dialog, "PdfJpegRgb");
        auto jpeg_detail = control<Gtk::Label>(dialog, "PdfJpegDetail");
        ASSERT_TRUE(jpeg && jpeg_detail);
        auto detail = control<Gtk::Label>(dialog, "PdfDownsampleDetail");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && sampling && detail && mode && preset && summary);
        sections->select_row(*sections->get_row_at_index(1));
        ASSERT_TRUE(sampling->get_mapped() && !sampling->list_mnemonic_labels().empty());
        EXPECT_TRUE(detail->is_visible() && !detail->get_text().empty());
        EXPECT_EQ(sampling->get_active_id(), "off");
        EXPECT_TRUE(jpeg->get_mapped() && !jpeg->list_mnemonic_labels().empty());
        EXPECT_TRUE(jpeg_detail->is_visible() && !jpeg_detail->get_text().empty());
        EXPECT_EQ(jpeg->get_active_id(), "off");
        for (auto quality : {"95", "80", "60"}) {
            jpeg->set_active_id(quality);
            EXPECT_EQ(sampling->get_active_id(), "off");
            EXPECT_TRUE(summary->get_text().find(quality) != Glib::ustring::npos);
        }
        EXPECT_TRUE(summary->get_text().find(_("RGB PNG downsampling is off.\n")) != Glib::ustring::npos);
        for (auto [size, above] : {std::pair{"96", 144}, std::pair{"150", 225}, std::pair{"300", 450}}) {
            sampling->set_active_id(size);
            EXPECT_EQ(sampling->get_active_text(), Glib::ustring::compose(_("%1 ppi (above %2 ppi)"), size, above));
            EXPECT_TRUE(summary->get_text().find(std::to_string(above)) != Glib::ustring::npos);
        }
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[PROOF Default]")));
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(sampling->is_visible() || detail->is_visible());
        EXPECT_FALSE(jpeg->is_visible() || jpeg_detail->is_visible());
        EXPECT_TRUE(summary->get_text().find("450") == Glib::ustring::npos);
        mode->set_active_id("embed");
        EXPECT_TRUE(sampling->is_visible());
        EXPECT_EQ(sampling->get_active_id(), "300");
        EXPECT_EQ(jpeg->get_active_id(), "60");
        preset->set_active_id("default");
        EXPECT_EQ(sampling->get_active_id(), "off");
        EXPECT_EQ(jpeg->get_active_id(), "off");
        jpeg->set_active_id("80");
        sampling->set_active_id("150");
        EXPECT_STREQ(out->get_param_optiongroup("jpegRgb"), "off");
        EXPECT_STREQ(out->get_param_optiongroup("downsampleRgb"), "off");
    };
    EXPECT_FALSE(run_options(*out, "PdfCancel", check));
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_TRUE(run_options(*out, "PdfSave", check));
    settings.downsample_rgb = "150";
    settings.jpeg_rgb = "80";
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_FALSE(run_options(*bare, "PdfCancel", [](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto sampling = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleRgb");
        auto jpeg = control<Gtk::ComboBoxText>(dialog, "PdfJpegRgb");
        auto detail = control<Gtk::Label>(dialog, "PdfDownsampleDetail");
        ASSERT_TRUE(sections && sampling && detail);
        sections->select_row(*sections->get_row_at_index(1));
        EXPECT_FALSE(sampling->is_visible() || detail->is_visible());
        ASSERT_TRUE(jpeg);
        EXPECT_FALSE(jpeg->is_visible());
    }));
}

TEST_F(PdfExportSettingsTest, GrayDownsamplingIsOptInForRowsPresetsAndWriters)
{
    using namespace UI::Dialog::ExportPlanning;
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_downsample_gray(*out));
    EXPECT_FALSE(PdfExportSettings::can_downsample_gray(*bare));
    EXPECT_TRUE(PdfExportSettings::can_downsample_rgb(*bare));
    EXPECT_EQ(PdfExportSettings::load(*out).downsample_gray, "off");
    auto const defaults = PdfExportSettings::defaults(*out);
    EXPECT_EQ(defaults.downsample_gray, "off");
    EXPECT_FALSE(defaults.has_warnings());
    auto settings = defaults;
    for (auto size : {"96", "150", "300"}) {
        SCOPED_TRACE(size);
        settings.downsample_gray = size;
        EXPECT_TRUE(settings.has_warnings());
        EXPECT_TRUE(settings.is_modified(defaults));
        settings.apply(*out);
        EXPECT_STREQ(out->get_param_optiongroup("downsampleGray"), size);
        // The choice for RGB is another one.
        EXPECT_STREQ(out->get_param_optiongroup("downsampleRgb"), "off");
        expect_settings(PdfExportSettings::load(*out), settings);
    }

    settings.downsample_rgb = "96";
    settings.apply(*out);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    EXPECT_TRUE(presets.commit());
    prefs->remove(presets.list()[0].path + "/downsampleGray");
    auto const stored = stored_values(PRESETS);

    Recipe recent;
    recent.id = "org.inkscape.output.pdf.capypdf";
    recent.options = read_options(*out);
    auto old = recent;
    ASSERT_EQ(old.options.erase("downsampleGray"), 1u);
    auto const rows = decode_rows(encode_rows({old, recent}));
    ASSERT_EQ(rows.size(), 2u);
    for (auto writer : {bare, out}) {
        SCOPED_TRACE(writer == bare ? "without the option" : "with the option");
        // A row or preset from before the option must not pick up what was used last.
        ASSERT_NO_THROW(settings.apply(*writer));
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        for (unsigned i : {0u, 1u}) {
            SCOPED_TRACE(i);
            auto expected = settings;
            if (i == 0 || writer == bare) expected.downsample_gray = "off";
            expect_settings(loaded.list()[i].settings, expected);
            ASSERT_NO_THROW(apply_options(*writer, rows[i].options));
            expect_settings(PdfExportSettings::load(*writer), expected);
        }
    }
    // The writer without the option leaves the stored choice for one that has it.
    EXPECT_EQ(stored_values(PRESETS), stored);

    // A LaTeX overlay doesn't use the choice, but it's there again with the text.
    for (auto text : {"LaTeX", "embed"}) {
        settings.text = text;
        settings.apply(*out);
        expect_settings(PdfExportSettings::load(*out), settings);
    }
    // Only the four known values count.
    out->set_param_any("downsampleGray", "150ppi");
    EXPECT_EQ(PdfExportSettings::load(*out).downsample_gray, "off");
    settings.downsample_gray = "72";
    settings.apply(*out);
    EXPECT_STREQ(out->get_param_optiongroup("downsampleGray"), "off");
}

TEST_F(PdfExportSettingsTest, GrayDownsamplingIsStagedForStandalonePdf)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    Glib::ustring const off = _("Grayscale PNG downsampling is off.\n");
    auto says = [](Gtk::Label const &summary, Glib::ustring const &text) {
        return summary.get_text().find(text) != Glib::ustring::npos;
    };
    auto check = [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleGray");
        auto detail = control<Gtk::Label>(dialog, "PdfDownsampleGrayDetail");
        auto rgb = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleRgb");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && gray && detail && rgb && mode && preset && summary);
        sections->select_row(*sections->get_row_at_index(1));
        ASSERT_TRUE(gray->get_mapped() && gray->is_sensitive() && !gray->list_mnemonic_labels().empty());
        EXPECT_TRUE(detail->is_visible() && detail->get_wrap() && !detail->get_text().empty());
        EXPECT_EQ(gray->get_active_id(), "off");
        EXPECT_TRUE(says(*summary, off));
        // The page scrolls, so another row must not make the window need more room.
        int minimum, natural;
        gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 665);
        gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_VERTICAL, 665, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 563);

        rgb->set_active_id("96");
        EXPECT_EQ(gray->get_active_id(), "off");
        for (auto [size, above] : {std::pair{"96", 144}, std::pair{"150", 225}, std::pair{"300", 450}}) {
            gray->set_active_id(size);
            EXPECT_EQ(gray->get_active_text(), Glib::ustring::compose(_("%1 ppi (above %2 ppi)"), size, above));
            EXPECT_TRUE(says(*summary, Glib::ustring::compose(
                _("Eligible opaque, untagged 8-bit grayscale PNGs above %1 ppi can be reduced "
                  "to %2 ppi using lossy bicubic downsampling.\n"), above, size)));
            EXPECT_EQ(rgb->get_active_id(), "96");
        }
        EXPECT_FALSE(says(*summary, off));
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[PROOF Default]")));
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(gray->is_visible() || detail->is_visible());
        EXPECT_FALSE(says(*summary, "450") || says(*summary, off));
        mode->set_active_id("embed");
        EXPECT_TRUE(gray->is_visible() && detail->is_visible());
        EXPECT_EQ(gray->get_active_id(), "300");
        preset->set_active_id("default");
        EXPECT_EQ(gray->get_active_id(), "off");
        gray->set_active_id("150");
        EXPECT_STREQ(out->get_param_optiongroup("downsampleGray"), "off");
    };
    EXPECT_FALSE(run_options(*out, "PdfCancel", check));
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_TRUE(run_options(*out, "PdfSave", check));
    settings.downsample_gray = "150";
    expect_settings(PdfExportSettings::load(*out), settings);

    // Saving with a LaTeX overlay keeps the choice that is hidden then.
    EXPECT_TRUE(run_options(*out, "PdfSave", [](Gtk::Dialog &dialog) {
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleGray");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        ASSERT_TRUE(gray && mode);
        EXPECT_EQ(gray->get_active_id(), "150");
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(gray->is_visible());
    }));
    settings.text = "LaTeX";
    expect_settings(PdfExportSettings::load(*out), settings);

    EXPECT_FALSE(run_options(*bare, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleGray");
        auto detail = control<Gtk::Label>(dialog, "PdfDownsampleGrayDetail");
        auto rgb = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleRgb");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && gray && detail && rgb && summary);
        sections->select_row(*sections->get_row_at_index(1));
        EXPECT_FALSE(gray->is_visible() || detail->is_visible());
        EXPECT_TRUE(rgb->is_visible());
        EXPECT_FALSE(says(*summary, off));
    }));
}

TEST_F(PdfExportSettingsTest, GrayJpegIsOptInForRowsPresetsAndWriters)
{
    using namespace UI::Dialog::ExportPlanning;
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_encode_gray_jpeg(*out));
    EXPECT_FALSE(PdfExportSettings::can_encode_gray_jpeg(*bare));
    EXPECT_TRUE(PdfExportSettings::can_encode_jpeg(*bare));
    EXPECT_EQ(PdfExportSettings::load(*out).jpeg_gray, "off");
    auto const defaults = PdfExportSettings::defaults(*out);
    EXPECT_EQ(defaults.jpeg_gray, "off");
    EXPECT_FALSE(defaults.has_warnings());
    auto settings = defaults;
    for (auto quality : {"95", "80", "60"}) {
        SCOPED_TRACE(quality);
        settings.jpeg_gray = quality;
        EXPECT_TRUE(settings.has_warnings());
        EXPECT_TRUE(settings.is_modified(defaults));
        settings.apply(*out);
        EXPECT_STREQ(out->get_param_optiongroup("jpegGray"), quality);
        // The choice for RGB is another one.
        EXPECT_STREQ(out->get_param_optiongroup("jpegRgb"), "off");
        expect_settings(PdfExportSettings::load(*out), settings);
    }

    settings.jpeg_rgb = "95";
    settings.apply(*out);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    EXPECT_TRUE(presets.commit());
    prefs->remove(presets.list()[0].path + "/jpegGray");
    auto const stored = stored_values(PRESETS);

    Recipe recent;
    recent.id = "org.inkscape.output.pdf.capypdf";
    recent.options = read_options(*out);
    auto old = recent;
    ASSERT_EQ(old.options.erase("jpegGray"), 1u);
    auto const rows = decode_rows(encode_rows({old, recent}));
    ASSERT_EQ(rows.size(), 2u);
    for (auto writer : {bare, out}) {
        SCOPED_TRACE(writer == bare ? "without the option" : "with the option");
        // A row or preset from before the option keeps its RGB quality, and must not pick up what was used last.
        ASSERT_NO_THROW(settings.apply(*writer));
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        for (unsigned i : {0u, 1u}) {
            SCOPED_TRACE(i);
            auto expected = settings;
            if (i == 0 || writer == bare) expected.jpeg_gray = "off";
            expect_settings(loaded.list()[i].settings, expected);
            ASSERT_NO_THROW(apply_options(*writer, rows[i].options));
            expect_settings(PdfExportSettings::load(*writer), expected);
        }
    }
    // The writer without the option leaves the stored choice for one that has it.
    EXPECT_EQ(stored_values(PRESETS), stored);

    // A LaTeX overlay doesn't use the choice, but it's there again with the text.
    for (auto text : {"LaTeX", "embed"}) {
        settings.text = text;
        settings.apply(*out);
        expect_settings(PdfExportSettings::load(*out), settings);
    }
    // Only the four known values count.
    out->set_param_any("jpegGray", "95percent");
    EXPECT_EQ(PdfExportSettings::load(*out).jpeg_gray, "off");
    settings.jpeg_gray = "72";
    settings.apply(*out);
    EXPECT_STREQ(out->get_param_optiongroup("jpegGray"), "off");
}

TEST_F(PdfExportSettingsTest, GrayJpegIsStagedForStandalonePdf)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    Glib::ustring const off = _("JPEG compression of grayscale PNGs is off.\n");
    auto lossy = [](char const *quality) {
        return Glib::ustring::compose(
            _("Lossy JPEG compression at quality %1 for eligible grayscale PNGs. Fine details can blur.\n"), quality);
    };
    auto says = [](Gtk::Label const &summary, Glib::ustring const &text) {
        return summary.get_text().find(text) != Glib::ustring::npos;
    };
    auto check = [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfJpegGray");
        auto detail = control<Gtk::Label>(dialog, "PdfJpegGrayDetail");
        auto rgb = control<Gtk::ComboBoxText>(dialog, "PdfJpegRgb");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && gray && detail && rgb && mode && preset && summary);
        sections->select_row(*sections->get_row_at_index(1));
        ASSERT_TRUE(gray->get_mapped() && gray->is_sensitive());
        EXPECT_TRUE(detail->is_visible() && detail->get_wrap() && !detail->get_text().empty());
        EXPECT_EQ(gray->get_tooltip_text(), detail->get_text());
        EXPECT_EQ(gray->get_active_id(), "off");
        EXPECT_TRUE(says(*summary, off));
        // Each list of the page has a letter of its own.
        std::set<guint> letters;
        for (auto name : {"PdfDownsampleRgb", "PdfDownsampleGray", "PdfJpegRgb", "PdfJpegGray"}) {
            SCOPED_TRACE(name);
            auto list = control<Gtk::ComboBoxText>(dialog, name);
            ASSERT_TRUE(list && !list->list_mnemonic_labels().empty());
            auto title = dynamic_cast<Gtk::Label *>(list->list_mnemonic_labels().front());
            ASSERT_TRUE(title && title->get_use_underline() && title->get_wrap());
            EXPECT_TRUE(letters.insert(title->get_mnemonic_keyval()).second);
        }
        // The page scrolls, so another row must not make the window need more room.
        int minimum, natural;
        auto const window = GTK_WIDGET(dialog.gobj());
        gtk_widget_measure(window, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 665);
        gtk_widget_measure(window, GTK_ORIENTATION_VERTICAL, 665, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 563);

        rgb->set_active_id("95");
        EXPECT_EQ(gray->get_active_id(), "off");
        EXPECT_TRUE(says(*summary, off));
        for (auto quality : {"95", "80", "60"}) {
            SCOPED_TRACE(quality);
            gray->set_active_id(quality);
            EXPECT_TRUE(says(*summary, lossy(quality)));
            EXPECT_FALSE(says(*summary, off));
            EXPECT_EQ(rgb->get_active_id(), "95");
        }
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[PROOF Default]")));
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(gray->is_visible() || detail->is_visible());
        EXPECT_FALSE(says(*summary, lossy("60")) || says(*summary, off));
        mode->set_active_id("embed");
        EXPECT_TRUE(gray->is_visible() && detail->is_visible());
        EXPECT_EQ(gray->get_active_id(), "60");
        preset->set_active_id("default");
        EXPECT_EQ(gray->get_active_id(), "off");
        EXPECT_EQ(rgb->get_active_id(), "off");
        gray->set_active_id("80");
        EXPECT_STREQ(out->get_param_optiongroup("jpegGray"), "off");
    };
    EXPECT_FALSE(run_options(*out, "PdfCancel", check));
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_TRUE(run_options(*out, "PdfSave", check));
    settings.jpeg_gray = "80";
    expect_settings(PdfExportSettings::load(*out), settings);

    // Saving with a LaTeX overlay keeps the choice that is hidden then.
    EXPECT_TRUE(run_options(*out, "PdfSave", [](Gtk::Dialog &dialog) {
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfJpegGray");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        ASSERT_TRUE(gray && mode);
        EXPECT_EQ(gray->get_active_id(), "80");
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(gray->is_visible());
    }));
    settings.text = "LaTeX";
    expect_settings(PdfExportSettings::load(*out), settings);

    EXPECT_FALSE(run_options(*bare, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto gray = control<Gtk::ComboBoxText>(dialog, "PdfJpegGray");
        auto detail = control<Gtk::Label>(dialog, "PdfJpegGrayDetail");
        auto rgb = control<Gtk::ComboBoxText>(dialog, "PdfJpegRgb");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && gray && detail && rgb && summary);
        sections->select_row(*sections->get_row_at_index(1));
        EXPECT_FALSE(gray->is_visible() || detail->is_visible());
        EXPECT_TRUE(rgb->is_visible());
        EXPECT_FALSE(says(*summary, off));
    }));
}

TEST_F(PdfExportSettingsTest, JobOptionsKeepColorAndGrayReductionsIndependent)
{
    namespace JO = UI::Dialog::JobOptions;
    JO::Capabilities const all{true, true, true, true, true, true, true};
    for (auto size : {"off", "96", "150", "300"}) {
        for (bool offered : {false, true}) {
            SCOPED_TRACE(std::string(size) + (offered ? "" : " without the option"));
            auto available = all;
            available.downsample_gray = offered;
            PdfExportSettings current;
            current.downsample_rgb = "300";
            current.downsample_gray = size;
            // Settings for color alone don't touch the grayscale choice. The review names one that stays active.
            auto const color = JO::preview("<< /DownsampleColorImages false >> setdistillerparams", current, available);
            ASSERT_TRUE(color.can_apply()) << color.error;
            EXPECT_EQ(color.choices.size(), 1u);
            EXPECT_EQ(color.skipped, 0u);
            auto expected = current;
            expected.downsample_rgb = "off";
            expect_settings(color.settings, expected);
            bool const active = offered && size != std::string_view("off");
            ASSERT_EQ(color.warnings.size(), active ? 1u : 0u);
            if (active) EXPECT_NE(color.warnings.front().raw().find(size), std::string::npos);

            // Its own settings are copied, but a writer without the option can't turn it on.
            for (bool on : {false, true}) {
                std::string const gray = on ? "/DownsampleGrayImages true /GrayImageDownsampleType /Bicubic"
                                            : "/DownsampleGrayImages false /GrayImageDownsampleType /None";
                auto const draft = JO::preview("<< /DownsampleColorImages false " + gray + " /GrayImageResolution 96 "
                                               "/GrayImageDownsampleThreshold 1.5 >> setdistillerparams",
                                               current, available);
                ASSERT_TRUE(draft.can_apply()) << draft.error;
                bool const copied = offered || !on;
                EXPECT_EQ(draft.choices.size(), copied ? 2u : 1u);
                EXPECT_EQ(draft.skipped, !on ? 2u : offered ? 0u : 4u);
                expected.downsample_gray = !copied ? size : on ? "96" : "off";
                expect_settings(draft.settings, expected);
            }
        }
    }
}

TEST_F(PdfExportSettingsTest, ContentCompressionIsStagedAndInactiveForLatex)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto compress = control<Gtk::CheckButton>(dialog, "PdfCompressContent");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && compress && preset && mode && summary);
        sections->select_row(*sections->get_row_at_index(1));
        EXPECT_TRUE(compress->get_mapped() && compress->get_active() && compress->grab_focus());
        EXPECT_TRUE(compress->get_use_underline() && !compress->get_tooltip_text().empty());
        EXPECT_TRUE(summary->get_text().find(_("Compress text and line art\n")) != Glib::ustring::npos);
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(compress->gobj())));
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label(_("[PROOF Default]")));
        auto const off = _("Do not compress text and line art\n");
        EXPECT_TRUE(summary->get_text().find(off) != Glib::ustring::npos);
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(compress->get_visible());
        EXPECT_TRUE(summary->get_text().find(off) == Glib::ustring::npos);
        mode->set_active_id("embed");
        EXPECT_TRUE(compress->is_visible() && !compress->get_active());
        EXPECT_TRUE(out->get_param_bool("compressContent"));
    });
    ASSERT_TRUE(accepted);
    settings.compress_content = false;
    expect_settings(PdfExportSettings::load(*out), settings);
}

TEST_F(PdfExportSettingsTest, ViewerRequiresPublishedLocalPdf)
{
    using UI::Dialog::can_view_pdf;
    using UI::Dialog::local_pdf_destination;
    for (auto const name : {"preview.pdf", "file:///tmp/book.pdf", "http://example.invalid/book.pdf",
                            "//example.invalid/share/book.pdf", R"(\\.\pipe\file.pdf)"}) {
        EXPECT_FALSE(local_pdf_destination(name)) << name;
    }
    auto *tmp = g_dir_make_tmp("proof-pdf-view-XXXXXX", nullptr);
    ASSERT_TRUE(tmp);
    auto const path = Glib::build_filename(tmp, "Art #2 %23.PDF");
    auto cleanup = scope_exit([&] {
        g_remove(path.c_str());
        g_rmdir(tmp);
        g_free(tmp);
    });
    ASSERT_TRUE(local_pdf_destination(path));
    EXPECT_FALSE(local_pdf_destination(path + ".exe"));
    EXPECT_FALSE(local_pdf_destination(path + ".pdf~"));
    EXPECT_FALSE(local_pdf_destination(path + std::string("\0.pdf", 5)));
    EXPECT_FALSE(can_view_pdf(path));
    ASSERT_TRUE(g_file_set_contents(path.c_str(), "", 0, nullptr));
    EXPECT_FALSE(can_view_pdf(path));
    ASSERT_TRUE(g_file_set_contents(path.c_str(), "another format", -1, nullptr));
    EXPECT_FALSE(can_view_pdf(path));
    ASSERT_TRUE(g_file_set_contents(path.c_str(), "%PDF-1.7\n", -1, nullptr));
    EXPECT_TRUE(can_view_pdf(path));
    ASSERT_TRUE(g_file_set_contents(path.c_str(), "", 0, nullptr));
    EXPECT_FALSE(can_view_pdf(path));
}

TEST_F(PdfExportSettingsTest, RetainedGrayIccDefaultsOffForOldRowsPresetsAndWriters)
{
    using namespace UI::Dialog::ExportPlanning;
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    auto bare = output(true, true, true, true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_keep_retained_gray_icc(*out));
    EXPECT_FALSE(PdfExportSettings::can_keep_retained_gray_icc(*bare));
    EXPECT_FALSE(PdfExportSettings::load(*out).keep_retained_gray_icc);
    auto const defaults = PdfExportSettings::defaults(*out);
    EXPECT_FALSE(defaults.keep_retained_gray_icc);
    auto tagged = defaults;
    tagged.keep_retained_gray_icc = true;
    EXPECT_TRUE(tagged.has_warnings());
    tagged.apply(*out);
    EXPECT_NO_THROW(tagged.apply(*bare));
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", tagged));
    ASSERT_TRUE(presets.stage("Tagged gray", tagged));
    ASSERT_TRUE(presets.commit());
    Preferences::get()->remove(presets.list()[0].path + "/keepRetainedGrayIcc");
    auto const before = stored_values(PRESETS);

    Recipe latest;
    latest.id = "org.inkscape.output.pdf.capypdf";
    latest.options = read_options(*out);
    auto old = latest;
    ASSERT_EQ(old.options.erase("keepRetainedGrayIcc"), 1u);
    auto const rows = decode_rows(encode_rows({old, latest}));
    ASSERT_EQ(rows.size(), 2u);
    for (auto writer : {out, bare}) {
        auto const loaded = PdfPresets::load(*writer);
        ASSERT_EQ(loaded.list().size(), 2u);
        EXPECT_EQ(loaded.list()[1].name, "Tagged gray");
        for (unsigned i : {0u, 1u}) {
            auto const &expected = i && writer == out ? tagged : defaults;
            expect_settings(loaded.list()[i].settings, expected);
            ASSERT_NO_THROW(apply_options(*writer, rows[i].options));
            expect_settings(PdfExportSettings::load(*writer), expected);
        }
    }
    EXPECT_EQ(stored_values(PRESETS), before);
}

TEST_F(PdfExportSettingsTest, RetainedGrayIccIsIndependentOfAdobeProfileRequests)
{
    namespace JO = UI::Dialog::JobOptions;
    JO::Capabilities const available{true, true, true, true, true, true, true};
    for (bool keep : {false, true}) {
        PdfExportSettings current;
        current.keep_retained_gray_icc = keep;
        auto const draft = JO::preview("<< /CompressPages false /ColorConversionStrategy /CMYK "
                                       "/PDFXOutputIntentProfile (Synthetic) >> setdistillerparams", current, available);
        ASSERT_TRUE(draft.can_apply()) << draft.error;
        EXPECT_FALSE(draft.warnings.empty());
        auto expected = current;
        expected.compress_content = false;
        expect_settings(draft.settings, expected);
    }
}

TEST_F(PdfExportSettingsTest, OutputIntentFollowsOnlyTheSuppliedDocument)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    using Extension::Internal::PdfOutput;
    auto restore = Preferences::get()->temporaryPreferences();
    PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    auto writer = dynamic_cast<PdfOutput *>(out->get_imp());
    ASSERT_TRUE(writer);
    auto const defaults = PdfExportSettings::defaults(*out);
    defaults.apply(*out);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:proof='urn:x-proof:document:1' "
        "width='100' height='100' proof:color-mode='CMYK'/>"));
    ASSERT_TRUE(doc);
    auto profile = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(profile);
    doc->getDocumentCMS().addProfile(profile, "Press", Colors::RenderingIntent::RELATIVE_COLORIMETRIC);
    auto show = [&](bool settings, Glib::ustring const &expected, bool warns = false) {
        auto const xml = sp_repr_save_buf(doc->getReprDoc());
        auto const accepted = run_dialog("PdfCancel", [&](Gtk::Dialog &dialog) {
            auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
            auto intent = control<Gtk::Label>(dialog, "PdfOutputIntent");
            auto detail = control<Gtk::Label>(dialog, "PdfOutputIntentDetail");
            auto summary = control<Gtk::Label>(dialog, "PdfSummary");
            auto warnings = control<Gtk::Label>(dialog, "PdfSummaryWarnings");
            auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
            ASSERT_TRUE(sections && intent && detail && summary && warnings && mode);
            // Only a known problem is a warning, and it says what to do. An unknown intent isn't one.
            auto expect_warning = [&] {
                auto const text = warnings->is_visible() ? warnings->get_text().raw() : std::string();
                for (auto const &part : {expected.raw(), detail->get_text().raw()}) {
                    EXPECT_EQ(text.find(part) != std::string::npos, warns) << part;
                }
            };
            expect_warning();
            sections->select_row(*sections->get_row_at_index(3));
            EXPECT_TRUE(intent->get_mapped() && intent->get_selectable() && intent->get_wrap());
            EXPECT_EQ(intent->get_text(), expected);
            EXPECT_FALSE(detail->get_text().empty());
            EXPECT_EQ(intent->get_text().raw().find("default_cmyk.icc"), std::string::npos);
            EXPECT_NE(summary->get_text().raw().find(expected.raw()), std::string::npos);
            // The PDF under the overlay gets the same press.
            mode->set_active_id("LaTeX");
            EXPECT_NE(summary->get_text().raw().find(expected.raw()), std::string::npos);
            expect_warning();
        }, [&] { return writer->output_prefs(out, settings).value_or(false); });
        EXPECT_FALSE(accepted);
        EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
        expect_settings(PdfExportSettings::load(*out), defaults);
    };
    {
        // A profile available to individual colors is not the assigned press.
        PdfOutput::DialogDocument scope(out, doc.get());
        show(true, _("CMYK document. No output intent."), true);
    }
    doc->getReprRoot()->setAttribute("proof:color-profile", "Press");
    {
        PdfOutput::DialogDocument scope(out, doc.get());
        if (PdfOutput::supports_pdf17()) {
            show(false, Glib::ustring::compose(_("CMYK output intent with %1"), profile->getName()));
        } else {
            show(false, _("This PDF writer cannot embed the assigned CMYK print profile."), true);
        }
        // A second dialog cannot borrow the first caller's document.
        show(true, _("Output intent depends on the document."));
    }
    doc->getReprRoot()->setAttribute("proof:color-mode", "RGB");
    PdfOutput::DialogDocument scope(out, doc.get());
    show(true, _("RGB document. No CMYK output intent."));
}

/// The warnings that Summary shows, which have an empty line between them.
std::vector<std::string> summary_warnings(Gtk::Dialog &dialog)
{
    std::vector<std::string> result;
    auto label = control<Gtk::Label>(dialog, "PdfSummaryWarnings");
    EXPECT_TRUE(label);
    if (!label || !label->is_visible()) return result;
    std::string const text = label->get_text().raw();
    for (std::size_t start = 0, end; start < text.size(); start = end + 2) {
        end = std::min(text.find("\n\n", start), text.size());
        result.push_back(text.substr(start, end - start));
    }
    return result;
}

TEST_F(PdfExportSettingsTest, RetainedGrayIccIsStagedAndExplainedInOutputAndSummary)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    auto bare = output(true, true, true, true, true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    auto const standard = _("Use DeviceGray for retained calibrated gray levels.");
    auto const enabled = _("Keep the original ICC profile for eligible retained grayscale pictures.");
    auto check = [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto keep = control<Gtk::CheckButton>(dialog, "PdfKeepRetainedGrayIcc");
        auto detail = control<Gtk::Label>(dialog, "PdfRetainedGrayIccDetail");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        ASSERT_TRUE(sections && keep && detail && summary && preset && mode);
        sections->select_row(*sections->get_row_at_index(3));
        EXPECT_TRUE(keep->get_mapped() && keep->get_use_underline() && keep->grab_focus());
        EXPECT_TRUE(detail->is_visible() && detail->get_wrap() && !detail->get_text().empty());
        EXPECT_FALSE(keep->get_active());
        EXPECT_NE(summary->get_text().find(standard), std::string::npos);
        EXPECT_TRUE(summary_warnings(dialog).empty());
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(keep->gobj())));
        EXPECT_EQ(preset->get_active_text(), _("[PROOF Default] (Modified)"));
        EXPECT_NE(summary->get_text().find(enabled), std::string::npos);
        EXPECT_EQ(summary->get_text().find(standard), std::string::npos);
        auto const warnings = summary_warnings(dialog);
        ASSERT_EQ(warnings.size(), 1u);
        EXPECT_EQ(warnings.front(), _("A printer may convert profiled gray to multiple inks. "
                                      "For DeviceGray, turn off grayscale ICC profiles in Output."));
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(keep->get_visible() || detail->get_visible());
        EXPECT_EQ(summary->get_text().find(enabled), std::string::npos);
        EXPECT_EQ(summary->get_text().find(standard), std::string::npos);
        auto const overlay = summary_warnings(dialog);
        ASSERT_EQ(overlay.size(), 1u);
        EXPECT_NE(overlay, warnings);
        mode->set_active_id("embed");
        EXPECT_TRUE(keep->is_visible() && keep->get_active());
        EXPECT_EQ(summary_warnings(dialog), warnings);
        EXPECT_FALSE(out->get_param_bool("keepRetainedGrayIcc"));
    };
    EXPECT_FALSE(run_options(*out, "PdfCancel", check));
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_TRUE(run_options(*out, "PdfSave", check));
    settings.keep_retained_gray_icc = true;
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_FALSE(run_options(*bare, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto keep = control<Gtk::CheckButton>(dialog, "PdfKeepRetainedGrayIcc");
        auto detail = control<Gtk::Label>(dialog, "PdfRetainedGrayIccDetail");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(keep && detail && summary);
        EXPECT_FALSE(keep->get_visible() || detail->get_visible());
        EXPECT_EQ(summary->get_text().find(enabled), std::string::npos);
        EXPECT_EQ(summary->get_text().find(standard), std::string::npos);
    }));
}

TEST_F(PdfExportSettingsTest, SummaryWarnsOnceOfEachActiveChoice)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto const defaults = PdfExportSettings::defaults(*out);
    defaults.apply(*out);
    EXPECT_FALSE(run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        auto bleed = control<Gtk::CheckButton>(dialog, "PdfUsePageBleed");
        auto strokes = control<Gtk::CheckButton>(dialog, "PdfOutlineStrokes");
        ASSERT_TRUE(sections && summary && bleed && strokes);
        auto title = dynamic_cast<Gtk::Label *>(sections->get_row_at_index(6)->get_child());
        ASSERT_TRUE(title);
        // A safe start shows no warnings, and doesn't claim that anything was checked either.
        EXPECT_TRUE(summary_warnings(dialog).empty());
        auto const plain = title->get_text();
        auto const settings = summary->get_text();

        struct Choice { char const *name, *safe, *risky; };
        std::set<std::string> seen;
        auto expect_warning = [&](std::function<void(bool)> const &choose) {
            choose(true);
            auto const shown = summary_warnings(dialog);
            ASSERT_EQ(shown.size(), 1u);
            EXPECT_NE(title->get_text(), plain);
            // The list of settings shows the choice as well, but doesn't repeat the warning.
            EXPECT_NE(summary->get_text(), settings);
            EXPECT_EQ(summary->get_text().raw().find(shown[0]), std::string::npos);
            seen.insert(shown[0]);
            choose(false);
            EXPECT_TRUE(summary_warnings(dialog).empty());
            EXPECT_EQ(title->get_text(), plain);
            EXPECT_EQ(summary->get_text().raw(), settings.raw());
        };
        for (auto const &choice : {Choice{"PdfCompatibility", "PDF-1.7", "PDF-2.0"},
                                   Choice{"PdfTextMode", "embed", "paths"}, Choice{"PdfTextMode", "embed", "LaTeX"},
                                   Choice{"PdfDownsampleRgb", "off", "96"}, Choice{"PdfJpegRgb", "off", "80"},
                                   Choice{"PdfDownsampleGray", "off", "150"}, Choice{"PdfJpegGray", "off", "95"}}) {
            SCOPED_TRACE(std::string(choice.name) + " " + choice.risky);
            auto list = control<Gtk::ComboBoxText>(dialog, choice.name);
            ASSERT_TRUE(list);
            expect_warning([&](bool on) { list->set_active_id(on ? choice.risky : choice.safe); });
        }
        expect_warning([&](bool on) { strokes->set_active(on); });
        expect_warning([&](bool on) { bleed->set_active(!on); });
        // Size and quality share a warning for each kind of picture. All the others differ.
        EXPECT_EQ(seen.size(), 7u);
    }));
    expect_settings(PdfExportSettings::load(*out), defaults);

    // With a LaTeX overlay these saved choices do nothing, until the text goes into the PDF again.
    auto saved = defaults;
    saved.text = "LaTeX";
    saved.page_bleed = false;
    saved.fast_web_view = true;
    saved.downsample_rgb = "96";
    saved.jpeg_rgb = "80";
    saved.jpeg_gray = "60";
    saved.apply(*out);
    EXPECT_FALSE(run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        ASSERT_TRUE(mode);
        auto const overlay = summary_warnings(dialog);
        EXPECT_EQ(overlay.size(), 1u);
        // Trim only, RGB and grayscale. The two choices for RGB are still one warning.
        mode->set_active_id("embed");
        EXPECT_EQ(summary_warnings(dialog).size(), 3u);
        mode->set_active_id("LaTeX");
        EXPECT_EQ(summary_warnings(dialog), overlay);
    }));
    expect_settings(PdfExportSettings::load(*out), saved);
}

/// The lines that Summary shows under Changes from Preset, if it shows any.
std::vector<std::string> summary_changes(Gtk::Dialog &dialog)
{
    std::vector<std::string> result;
    auto label = control<Gtk::Label>(dialog, "PdfSummaryChanges");
    EXPECT_TRUE(label);
    if (!label || !label->is_visible()) return result;
    std::string const text = label->get_text().raw();
    for (std::size_t start = 0, end; start < text.size(); start = end + 1) {
        end = std::min(text.find('\n', start), text.size());
        result.push_back(text.substr(start, end - start));
    }
    return result;
}

TEST_F(PdfExportSettingsTest, SummaryListsWhatDiffersFromThePreset)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    // PDF 2.0 only, and without any of the optional features.
    auto bare = output(false, false, false, false, false, false, false, false, false, false, false, false, false, false);
    ASSERT_TRUE(out && bare);
    auto line = [](Glib::ustring const &name, Glib::ustring const &now, Glib::ustring const &before) {
        return Glib::ustring::compose(_("%1: %2. Preset: %3."), name, now, before).raw();
    };

    // Each option has a line of its own.
    changed_settings().apply(*out);
    EXPECT_FALSE(run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto const lines = summary_changes(dialog);
        EXPECT_EQ(lines.size(), 24u);
        EXPECT_EQ(std::set<std::string>(lines.begin(), lines.end()).size(), lines.size());
    }));

    auto press = PdfExportSettings::defaults(*out);
    press.page_bleed = false;
    press.custom_bleed = {9, 9, 9, 9};
    press.trim_marks = true;
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press", press));
    ASSERT_TRUE(presets.stage("Everything", changed_settings()));
    ASSERT_TRUE(presets.commit());
    auto const stored = stored_values(PRESETS);
    press.apply(*out);
    EXPECT_FALSE(run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto rgb = control<Gtk::ComboBoxText>(dialog, "PdfDownsampleRgb");
        auto jpeg = control<Gtk::ComboBoxText>(dialog, "PdfJpegRgb");
        auto bleed = control<Gtk::CheckButton>(dialog, "PdfUsePageBleed");
        auto top = control<Gtk::SpinButton>(dialog, "PdfBleedTop");
        auto marks = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
        auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
        auto warnings = control<Gtk::Label>(dialog, "PdfSummaryWarnings");
        auto changes = control<Gtk::Label>(dialog, "PdfSummaryChanges");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(preset && mode && rgb && jpeg && bleed && top && marks && offset && warnings && changes && summary);
        // The list is there exactly when the preset is called modified.
        auto expect = [&](Glib::ustring const &name, std::vector<std::string> const &lines) {
            EXPECT_EQ(summary_changes(dialog), lines);
            EXPECT_EQ(preset->get_active_text(), lines.empty() ? name : PdfPresets::modified_label(name));
        };
        expect("Press", {});

        // Warnings, changes and then all of the settings.
        auto group = [](Gtk::Widget *text) { return text->get_parent()->get_parent(); };
        EXPECT_EQ(group(warnings)->get_next_sibling(), group(changes));
        EXPECT_EQ(group(changes)->get_next_sibling(), group(summary));

        // Text, bleed and picture detail come first, whatever was changed last.
        jpeg->set_active_id("80");
        rgb->set_active_id("150");
        top->set_value(3);
        mode->set_active_id("paths");
        auto const all_sides = Glib::ustring::compose(_("%1 pt on all sides"), 9);
        std::vector<std::string> const pictures{
            line(_("Downsample RGB PNGs"), Glib::ustring::compose(_("%1 ppi (above %2 ppi)"), 150, 225), _("Off")),
            line(_("JPEG quality for RGB PNGs"), _("Medium (80)"), _("Off"))};
        std::vector<std::string> const edited{
            line(_("Text"), _("Convert to outlines"), _("Embed fonts")),
            line(_("Bleed"), Glib::ustring::compose(_("Top %1 pt, right %2 pt, bottom %3 pt, left %4 pt"), 3, 9, 9, 9),
                 all_sides),
            pictures[0], pictures[1]};
        expect("Press", edited);
        EXPECT_FALSE(summary_warnings(dialog).empty());
        EXPECT_NE(summary->get_text().raw().find(_("Preserve hyperlinks")), std::string::npos);

        // Choices that do nothing with a LaTeX overlay stay out, and come back with the text.
        mode->set_active_id("LaTeX");
        auto const overlay = summary_changes(dialog);
        ASSERT_EQ(overlay.size(), 2u);
        EXPECT_EQ(overlay[0], line(_("Text"), _("Omit text, write a LaTeX file"), _("Embed fonts")));
        EXPECT_EQ(preset->get_active_text(), PdfPresets::modified_label("Press"));
        mode->set_active_id("paths");
        expect("Press", edited);

        // The sides are kept but have no effect with the document bleed.
        mode->set_active_id("embed");
        bleed->set_active(true);
        expect("Press", {line(_("Bleed"), _("Document bleed"), all_sides), pictures[0], pictures[1]});
        preset->set_active(1);
        expect("Press", {});

        // The offset counts only while there is a mark to use it.
        offset->set_value(12.5);
        expect("Press", {line(_("Mark offset"), Glib::ustring::compose(_("%1 pt"), 12.5),
                              Glib::ustring::compose(_("%1 pt"), 6))});
        marks->set_active(false);
        expect("Press", {line(_("Trim marks"), _("Off"), _("On"))});
        offset->set_value(20);
        expect("Press", {line(_("Trim marks"), _("Off"), _("On"))});

        // Saved as a preset of their own, the same settings have no changes.
        ask_name(dialog, [](Gtk::Dialog &ask) {
            auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
            ASSERT_TRUE(entry);
            entry->set_text("Mine");
            click(ask, "PdfPresetAccept");
        });
        expect("Mine", {});
        expect_settings(PdfExportSettings::load(*out), press);
    }));
    expect_settings(PdfExportSettings::load(*out), press);
    EXPECT_EQ(stored_values(PRESETS), stored);

    // What this writer can't do is no change, although the presets ask for it.
    PdfExportSettings::defaults(*bare).apply(*bare);
    EXPECT_FALSE(run_options(*bare, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto layers = control<Gtk::CheckButton>(dialog, "PdfPreserveLayers");
        ASSERT_TRUE(preset && layers);
        for (int row : {1, 2}) {
            SCOPED_TRACE(row);
            preset->set_active(row);
            EXPECT_TRUE(summary_changes(dialog).empty());
            bool const keep = layers->get_active();
            layers->set_active(!keep);
            EXPECT_EQ(summary_changes(dialog), std::vector<std::string>{line(
                _("Preserve visible layers"), keep ? _("Off") : _("On"), keep ? _("On") : _("Off"))});
        }
    }));
    EXPECT_EQ(stored_values(PRESETS), stored);
}

TEST_F(PdfExportSettingsTest, SummaryOpensAtItsWarningsAndCanBeCopied)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto out = output();
    ASSERT_TRUE(out);
    auto risky = changed_settings(); // Has a long list of settings too.
    risky.custom_bleed = {};
    risky.apply(*out);
    // Let GTK lay out the window while it stays open.
    auto settle = [] {
        auto loop = Glib::MainLoop::create();
        Glib::signal_timeout().connect_once([&] { loop->quit(); }, 200);
        loop->run();
    };
    EXPECT_FALSE(run_options(*out, "PdfCancel", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto warnings = control<Gtk::Label>(dialog, "PdfSummaryWarnings");
        auto changes = control<Gtk::Label>(dialog, "PdfSummaryChanges");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && warnings && changes && summary);
        // PDF 2.0, text, strokes, trim only, RGB, grayscale compression and retained gray profiles.
        EXPECT_EQ(summary_warnings(dialog).size(), 7u);
        auto const view = gtk_widget_get_ancestor(GTK_WIDGET(warnings->gobj()), GTK_TYPE_SCROLLED_WINDOW);
        ASSERT_TRUE(view);
        EXPECT_EQ(gtk_widget_get_ancestor(GTK_WIDGET(summary->gobj()), GTK_TYPE_SCROLLED_WINDOW), view);
        auto const adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(view));
        auto bounds = [view](Gtk::Widget &widget) {
            graphene_rect_t box{};
            EXPECT_TRUE(gtk_widget_compute_bounds(GTK_WIDGET(widget.gobj()), view, &box));
            return box;
        };

        int narrow, natural;
        gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &narrow, &natural, nullptr,
                           nullptr);
        EXPECT_LE(narrow, 665);
        for (int width : {665, narrow}) {
            SCOPED_TRACE(width);
            sections->select_row(*sections->get_row_at_index(6));
            dialog.set_default_size(width, 563);
            settle();
            // If everything fitted, the order would prove nothing.
            ASSERT_GT(gtk_adjustment_get_upper(adjustment), gtk_adjustment_get_page_size(adjustment));
            EXPECT_DOUBLE_EQ(gtk_adjustment_get_value(adjustment), 0);
            auto const first = bounds(*warnings), second = bounds(*summary);
            EXPECT_GE(first.origin.y, 0);
            EXPECT_LT(first.origin.y, gtk_widget_get_height(view) / 2);
            EXPECT_LE(first.origin.y + first.size.height, second.origin.y);

            // Don't focus these here. GTK selects the text of a focused label, which can reach the clipboard
            // for the middle mouse button.
            for (auto text : {warnings, changes, summary}) {
                SCOPED_TRACE(text->get_name().raw());
                EXPECT_TRUE(text->get_mapped() && text->get_selectable() && text->get_focusable());
                EXPECT_TRUE(text->get_wrap() && !text->get_use_markup() && !text->get_layout()->is_ellipsized());
                auto group = dynamic_cast<Gtk::Frame *>(text->get_parent()->get_parent());
                ASSERT_TRUE(group);
                EXPECT_FALSE(group->get_label().empty());
                auto const box = bounds(*text);
                EXPECT_GE(box.origin.x, 0);
                EXPECT_LE(box.origin.x + box.size.width, gtk_widget_get_width(view));
                // Even a long word can break, so the text never needs a wider window.
                int minimum;
                gtk_widget_measure(GTK_WIDGET(text->gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural,
                                   nullptr, nullptr);
                EXPECT_LT(minimum, gtk_widget_get_width(view) / 2);
            }

            // Scrolled down and left, it starts at the warnings again.
            gtk_adjustment_set_value(adjustment, gtk_adjustment_get_upper(adjustment));
            EXPECT_GT(gtk_adjustment_get_value(adjustment), 0);
            sections->select_row(*sections->get_row_at_index(1));
            sections->select_row(*sections->get_row_at_index(6));
            EXPECT_DOUBLE_EQ(gtk_adjustment_get_value(adjustment), 0);
        }
    }));
    expect_settings(PdfExportSettings::load(*out), risky);
}

TEST_F(PdfExportSettingsTest, ViewPdfOnlyForThisAcceptedSave)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto const defaults = PdfExportSettings::defaults(*out);
    defaults.apply(*out);

    enum class Case { Checked, Unchecked, Cancel, Settings, NoRequest, Latex };
    for (auto test : {Case::Checked, Case::Unchecked, Case::Cancel, Case::Settings, Case::NoRequest, Case::Latex}) {
        SCOPED_TRACE(static_cast<int>(test));
        bool view = true; // Even on cancellation an earlier request must not survive.
        auto const finish = test == Case::Cancel ? "PdfCancel" : "PdfSave";
        auto const accepted = run_options(*out, finish, [&](Gtk::Dialog &dialog) {
            if (test != Case::NoRequest) EXPECT_FALSE(view);
            auto choice = control<Gtk::CheckButton>(dialog, "PdfViewAfterSaving");
            if (test == Case::Settings || test == Case::NoRequest) {
                EXPECT_FALSE(choice);
                return;
            }
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
            ASSERT_TRUE(choice && preset && mode);
            EXPECT_TRUE(choice->get_mapped() && choice->is_sensitive() && !choice->get_active());
            EXPECT_TRUE(choice->get_use_underline() && !choice->get_tooltip_text().empty());
            if (test == Case::Unchecked) return;
            ASSERT_TRUE(choice->grab_focus() && UI::contains_focus(*choice));
            ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(choice->gobj())));
            EXPECT_TRUE(choice->get_active());
            EXPECT_EQ(preset->get_active_text(), _("[PROOF Default]"));
            EXPECT_FALSE(view);
            if (test == Case::Latex) {
                mode->set_active_id("LaTeX");
                EXPECT_FALSE(choice->is_sensitive() || choice->get_active());
            }
            int minimum, natural;
            gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, nullptr, nullptr);
            EXPECT_LE(minimum, 665);
            gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_VERTICAL, 665, &minimum, &natural, nullptr, nullptr);
            EXPECT_LE(minimum, 563);
        }, test == Case::Settings, test == Case::NoRequest ? nullptr : &view);
        EXPECT_EQ(accepted, test != Case::Cancel);
        if (test != Case::NoRequest) EXPECT_EQ(view, test == Case::Checked);
        if (test != Case::Latex) expect_settings(PdfExportSettings::load(*out), defaults);
    }
}

TEST_F(PdfExportSettingsTest, ThumbnailsAreOfferedForPdfTextAndLeftOutWithLatex)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output(), bare = output(true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto says = [](Gtk::Label const &summary, char const *choice) {
        return summary.get_text().find("\n" + Glib::ustring(choice)) != Glib::ustring::npos;
    };
    // Without the page bleed there is a reminder too, which makes the General page as tall as it gets.
    PdfExportSettings opened;
    opened.page_bleed = false;

    // A writer without the option shows nothing of it and can still be saved.
    int width = 0, height = 0;
    opened.apply(*bare);
    bool accepted = run_options(*bare, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto thumbnails = control<Gtk::CheckButton>(dialog, "PdfEmbedThumbnails");
        auto detail = control<Gtk::Label>(dialog, "PdfThumbnailsDetail");
        auto layers = control<Gtk::CheckButton>(dialog, "PdfPreserveLayers");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(thumbnails && detail && layers && mode && summary);
        width = dialog.get_width();
        height = dialog.get_height();
        for (auto text : {"LaTeX", "embed"}) {
            mode->set_active_id(text);
            EXPECT_FALSE(thumbnails->get_visible() || detail->get_visible());
            EXPECT_FALSE(says(*summary, _("Embed page thumbnails")) || says(*summary, _("Do not embed page thumbnails")));
        }
        layers->set_active(false);
    });
    EXPECT_TRUE(accepted);
    EXPECT_FALSE(PdfExportSettings::load(*bare).layers);
    EXPECT_FALSE(PdfExportSettings::can_embed_thumbnails(*bare));

    for (bool settings : {true, false}) {
        for (bool save : {false, true}) {
            SCOPED_TRACE(std::string(settings ? "settings" : "save as") + (save ? ", accepted" : ", cancelled"));
            opened.apply(*out);
            accepted = run_options(*out, save ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
                auto thumbnails = control<Gtk::CheckButton>(dialog, "PdfEmbedThumbnails");
                auto detail = control<Gtk::Label>(dialog, "PdfThumbnailsDetail");
                auto reminder = control<Gtk::Widget>(dialog, "PdfTrimWarning");
                auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
                auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
                auto summary = control<Gtk::Label>(dialog, "PdfSummary");
                ASSERT_TRUE(thumbnails && detail && reminder && preset && mode && summary);
                // The option takes no more room than the window has without it.
                EXPECT_TRUE(reminder->get_mapped());
                EXPECT_EQ(dialog.get_width(), width);
                EXPECT_EQ(dialog.get_height(), height);
                EXPECT_TRUE(thumbnails->get_mapped() && thumbnails->is_sensitive());
                EXPECT_TRUE(thumbnails->get_use_underline());
                EXPECT_TRUE(thumbnails->get_label().find("_") != Glib::ustring::npos);
                EXPECT_FALSE(thumbnails->get_tooltip_text().empty() || detail->get_text().empty());
                EXPECT_FALSE(thumbnails->get_active() || detail->get_visible());
                EXPECT_TRUE(says(*summary, _("Do not embed page thumbnails")));

                preset->set_active_id("default");
                EXPECT_EQ(preset->get_active_text(), _("[PROOF Default]"));
                for (bool embed : {true, false, true}) {
                    thumbnails->set_active(embed);
                    EXPECT_EQ(says(*summary, _("Embed page thumbnails")), embed);
                    EXPECT_EQ(says(*summary, _("Do not embed page thumbnails")), !embed);
                    EXPECT_EQ(preset->get_active_text() == PdfPresets::modified_label(_("[PROOF Default]")), embed);
                }
                // Neither the box nor the summary promises what the PDF won't have.
                mode->set_active_id("LaTeX");
                EXPECT_FALSE(thumbnails->get_visible());
                EXPECT_TRUE(detail->is_visible());
                EXPECT_TRUE(says(*summary, _("Do not embed page thumbnails")));
                EXPECT_FALSE(says(*summary, _("Embed page thumbnails")));
                // The choice comes back with the text.
                mode->set_active_id("paths");
                EXPECT_TRUE(thumbnails->is_visible() && thumbnails->get_active());
                EXPECT_FALSE(detail->get_visible());
                EXPECT_TRUE(says(*summary, _("Embed page thumbnails")));
                expect_settings(PdfExportSettings::load(*out), opened);
            }, settings);
            EXPECT_EQ(accepted, save);
            auto expected = opened;
            if (save) {
                expected = {};
                expected.text = "paths";
                expected.thumbnails = true;
            }
            expect_settings(PdfExportSettings::load(*out), expected);
        }
    }
}

TEST_F(PdfExportSettingsTest, ThumbnailsAreOffByDefaultAndStagedUntilAccepted)
{
    auto out = output();
    ASSERT_TRUE(out);
    EXPECT_FALSE(PdfExportSettings{}.thumbnails);
    EXPECT_FALSE(PdfExportSettings::defaults(*out).thumbnails);
    // The option is there whether it is on or off.
    for (bool embed : {true, false}) {
        out->set_param_bool("embedThumbnails", embed);
        EXPECT_TRUE(PdfExportSettings::can_embed_thumbnails(*out));
        EXPECT_EQ(PdfExportSettings::load(*out).thumbnails, embed);
    }
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    settings.thumbnails = true;
    EXPECT_FALSE(settings.has_warnings());
    EXPECT_FALSE(out->get_param_bool("embedThumbnails"));
    for (auto text : {"embed", "paths", "LaTeX"}) {
        for (bool embed : {true, false}) {
            settings.text = text;
            settings.thumbnails = embed;
            settings.apply(*out);
            expect_settings(PdfExportSettings::load(*out), settings);
        }
    }
}

TEST_F(PdfExportSettingsTest, ThumbnailsAreIgnoredByAWriterWithoutThem)
{
    auto out = output(), bare = output(true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto expected = changed_settings();
    expected.thumbnails = false;
    EXPECT_FALSE(PdfExportSettings::can_embed_thumbnails(*bare));
    EXPECT_NO_THROW(changed_settings().apply(*bare));
    expect_settings(PdfExportSettings::load(*bare), expected);

    // A preset with thumbnails can be used there, and still has them for a writer that can add them.
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Press A", changed_settings()));
    presets.commit();
    presets = PdfPresets::load(*bare);
    ASSERT_EQ(presets.list().size(), 1u);
    expect_settings(presets.list()[0].settings, expected);
    EXPECT_FALSE(PdfExportSettings::load(*bare).is_modified(presets.list()[0].settings));
    ASSERT_TRUE(presets.stage("Press B", {}));
    presets.commit();
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    expect_settings(presets.list()[0].settings, changed_settings());
}

TEST_F(PdfExportSettingsTest, ThumbnailsAreOffInPresetsFromBeforeTheOption)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", changed_settings()));
    ASSERT_TRUE(presets.stage("New", changed_settings()));
    presets.commit();
    auto const path = presets.list()[0].path;
    prefs->remove(path + "/embedThumbnails");
    // The answer of the last export has no part in this.
    out->set_param_bool("embedThumbnails", true);
    auto const before = stored_values();
    ASSERT_FALSE(before.contains(path.raw() + "/embedThumbnails"));

    presets = PdfPresets::load(*out);
    EXPECT_EQ(stored_values(), before);
    ASSERT_EQ(presets.list().size(), 2u);
    auto expected = changed_settings();
    expected.thumbnails = false;
    expect_settings(presets.list()[0].settings, expected);
    expect_settings(presets.list()[1].settings, changed_settings());

    // Only replacing the old preset stores an answer in it, and only once that is committed.
    ASSERT_TRUE(presets.stage("Old", changed_settings(), true));
    EXPECT_EQ(stored_values(), before);
    presets.commit();
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    expect_settings(presets.list()[0].settings, changed_settings());
}

TEST_F(PdfExportSettingsTest, ThumbnailsStayWithTheirExportRow)
{
    using namespace UI::Dialog::ExportPlanning;
    auto out = output(), bare = output(true, false);
    ASSERT_TRUE(out && bare);
    // Rows are read by the name of the writer. The options may come from any that has the same ones.
    auto stored = [](Options const &options, char const *writer) {
        Recipe recipe;
        recipe.row.format.suffix = "-print";
        recipe.id = writer;
        recipe.options = options;
        auto const rows = decode_rows(encode_rows({recipe}));
        EXPECT_EQ(rows.size(), 1u);
        return rows.empty() ? Options{} : rows[0].options;
    };
    constexpr char const *id = "org.inkscape.output.pdf.capypdf";
    for (bool embed : {true, false}) {
        SCOPED_TRACE(embed);
        out->set_param_bool("embedThumbnails", embed);
        auto const options = read_options(*out);
        ASSERT_TRUE(options.contains("embedThumbnails"));
        auto const row = stored(options, id);
        EXPECT_EQ(row, options);
        out->set_param_bool("embedThumbnails", !embed);
        apply_options(*out, row);
        EXPECT_EQ(PdfExportSettings::load(*out).thumbnails, embed);
    }
    // A row from before the option has none, also after a PDF with them.
    auto old = read_options(*out);
    ASSERT_EQ(old.erase("embedThumbnails"), 1u);
    auto const row = stored(old, id);
    out->set_param_bool("embedThumbnails", true);
    apply_options(*out, row);
    EXPECT_FALSE(PdfExportSettings::load(*out).thumbnails);
    // A writer without the option takes the rest of the row.
    bare->set_param_bool("preserveLayers", false);
    EXPECT_NO_THROW(apply_options(*bare, row));
    EXPECT_TRUE(PdfExportSettings::load(*bare).layers);
    EXPECT_EQ(stored(old, "org.inkscape.output.ai.native"), old);
    EXPECT_TRUE(stored({}, id).empty());
}

TEST_F(PdfExportSettingsTest, ThumbnailsAreOffInAFreshWriterAndKeepASavedChoice)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    char const *thumbnails = "/extensions/org.inkscape.output.pdf.capypdf.embedThumbnails";
    for (bool saved : {true, false}) {
        if (saved) {
            prefs->setBool(thumbnails, true);
        } else {
            prefs->remove(thumbnails);
        }
        Extension::Internal::PdfOutput::init();
        auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
        ASSERT_TRUE(out);
        if (!PdfExportSettings::can_embed_thumbnails(*out)) GTEST_SKIP() << "This build has no page thumbnails";
        EXPECT_EQ(PdfExportSettings::load(*out).thumbnails, saved);
    }
}

TEST_F(PdfExportSettingsTest, ColourBarUsesTheOffsetAloneAndFitsTheWindow)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output(), bare = output(true, true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);

    // A writer without the option shows nothing of it and can still be saved. With no marks on, its window
    // has the normal size.
    int width = 0, height = 0;
    PdfExportSettings{}.apply(*bare);
    bool accepted = run_options(*bare, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto bar = control<Gtk::CheckButton>(dialog, "PdfColourBar");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        ASSERT_TRUE(bar && mode);
        width = dialog.get_width();
        height = dialog.get_height();
        for (auto text : {"LaTeX", "embed"}) {
            mode->set_active_id(text);
            EXPECT_FALSE(bar->get_visible());
        }
    });
    EXPECT_TRUE(accepted);

    // Every warning and the trim, bleed and registration marks, for a long summary.
    auto opened = changed_settings();
    opened.colour_bar = opened.page_information = false;
    opened.custom_bleed = {}; // Keep the trim-only reminder in this layout check.
    for (bool settings : {true, false}) {
        for (bool save : {false, true}) {
            SCOPED_TRACE(std::string(settings ? "settings" : "save as") + (save ? ", accepted" : ", cancelled"));
            opened.apply(*out);
            accepted = run_options(*out, save ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
                auto bar = control<Gtk::CheckButton>(dialog, "PdfColourBar");
                auto marks = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
                auto registration = control<Gtk::CheckButton>(dialog, "PdfRegistrationMarks");
                auto bleed = control<Gtk::CheckButton>(dialog, "PdfBleedMarks");
                auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
                auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
                auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
                auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
                auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
                auto reminder = control<Gtk::Widget>(dialog, "PdfTrimWarning");
                auto summary = control<Gtk::Label>(dialog, "PdfSummary");
                ASSERT_TRUE(bar && marks && registration && bleed && offset && weight && preset && mode && sections &&
                            reminder && summary);
                auto says = [summary](Glib::ustring const &line) {
                    return ("\n" + summary->get_text() + "\n").find("\n" + line + "\n") != Glib::ustring::npos;
                };
                auto const none = _("No printer’s marks");
                auto fits = [&] {
                    int minimum, natural;
                    gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural,
                                       nullptr, nullptr);
                    EXPECT_LE(minimum, width);
                    gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_VERTICAL, width, &minimum, &natural,
                                       nullptr, nullptr);
                    EXPECT_LE(minimum, height);
                };
                EXPECT_TRUE(reminder->get_mapped());
                EXPECT_EQ(dialog.get_width(), width);
                EXPECT_EQ(dialog.get_height(), height);
                sections->select_row(*sections->get_row_at_index(2));
                EXPECT_TRUE(bar->get_mapped() && bar->is_sensitive());
                EXPECT_TRUE(bar->get_use_underline() && bar->get_label().find("_") != Glib::ustring::npos);
                EXPECT_FALSE(bar->get_tooltip_text().empty());
                EXPECT_FALSE(bar->get_active());
                bar->set_active(true);
                EXPECT_TRUE(marks->get_active() && registration->get_active() && bleed->get_active());
                fits();

                // The bar alone keeps the offset. The weight is for trim and bleed marks.
                for (auto mark : {marks, registration, bleed}) mark->set_active(false);
                EXPECT_TRUE(bar->get_active());
                EXPECT_TRUE(offset->is_visible() && offset->is_sensitive());
                EXPECT_FALSE(weight->is_visible());
                offset->set_value(7.25);
                auto const line = Glib::ustring::compose(_("CMYK colour bar with %1 pt offset"), 7.25);
                EXPECT_TRUE(says(line));
                EXPECT_FALSE(says(none));
                fits();
                // Like the other marks it makes way for a LaTeX overlay and comes back with the text.
                mode->set_active_id("LaTeX");
                EXPECT_FALSE(bar->get_visible() || offset->is_visible());
                EXPECT_FALSE(says(line));
                EXPECT_TRUE(says(none));
                mode->set_active_id("embed");
                EXPECT_TRUE(bar->is_visible() && bar->get_active() && offset->is_visible());
                EXPECT_TRUE(says(line));

                preset->set_active_id("default");
                EXPECT_FALSE(bar->get_active());
                EXPECT_TRUE(says(none));
                auto const modified = PdfPresets::modified_label(_("[PROOF Default]"));
                for (bool on : {true, false, true}) {
                    bar->set_active(on);
                    EXPECT_EQ(offset->is_visible(), on);
                    EXPECT_FALSE(weight->is_visible());
                    EXPECT_EQ(says(none), !on);
                    EXPECT_EQ(preset->get_active_text() == modified, on);
                }
                offset->set_value(9);
                expect_settings(PdfExportSettings::load(*out), opened);
            }, settings);
            EXPECT_EQ(accepted, save);
            auto expected = opened;
            if (save) {
                expected = {};
                expected.colour_bar = true;
                expected.trim_mark_offset = 9;
            }
            expect_settings(PdfExportSettings::load(*out), expected);
        }
    }
}

TEST_F(PdfExportSettingsTest, ColourBarIsOffByDefaultAndStagedUntilAccepted)
{
    auto out = output();
    ASSERT_TRUE(out);
    EXPECT_FALSE(PdfExportSettings{}.colour_bar);
    EXPECT_FALSE(PdfExportSettings::defaults(*out).colour_bar);
    // The option is there whether it is on or off.
    for (bool bar : {true, false}) {
        out->set_param_bool("colourBars", bar);
        EXPECT_TRUE(PdfExportSettings::can_add_colour_bar(*out));
        EXPECT_EQ(PdfExportSettings::load(*out).colour_bar, bar);
    }
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    settings.colour_bar = true;
    EXPECT_FALSE(settings.has_warnings());
    EXPECT_FALSE(out->get_param_bool("colourBars"));
    for (auto text : {"embed", "paths", "LaTeX"}) {
        for (bool bar : {true, false}) {
            settings.text = text;
            settings.colour_bar = bar;
            settings.apply(*out);
            expect_settings(PdfExportSettings::load(*out), settings);
        }
    }
}

TEST_F(PdfExportSettingsTest, ColourBarIsOffInPresetsFromBeforeTheOption)
{
    auto out = output(), bare = output(true, true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", changed_settings()));
    ASSERT_TRUE(presets.stage("New", changed_settings()));
    presets.commit();
    auto const path = presets.list()[0].path;
    prefs->remove(path + "/colourBars");
    // The answer of the last export has no part in this.
    out->set_param_bool("colourBars", true);
    auto const before = stored_values();
    ASSERT_FALSE(before.contains(path.raw() + "/colourBars"));

    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    auto without = changed_settings();
    without.colour_bar = false;
    expect_settings(presets.list()[0].settings, without);
    expect_settings(presets.list()[1].settings, changed_settings());
    // A writer without the option can use both and leaves them as they are.
    auto const there = PdfPresets::load(*bare);
    ASSERT_EQ(there.list().size(), 2u);
    for (auto const &preset : there.list()) expect_settings(preset.settings, without);
    EXPECT_EQ(stored_values(), before);

    // Only replacing the old preset stores an answer in it, and only once that is committed.
    ASSERT_TRUE(presets.stage("Old", changed_settings(), true));
    EXPECT_EQ(stored_values(), before);
    presets.commit();
    presets = PdfPresets::load(*out);
    ASSERT_EQ(presets.list().size(), 2u);
    expect_settings(presets.list()[0].settings, changed_settings());

    EXPECT_FALSE(PdfExportSettings::can_add_colour_bar(*bare));
    EXPECT_NO_THROW(changed_settings().apply(*bare));
    expect_settings(PdfExportSettings::load(*bare), without);
}

TEST_F(PdfExportSettingsTest, ColourBarStaysWithItsExportRow)
{
    using namespace UI::Dialog::ExportPlanning;
    auto out = output(), bare = output(true, true, false);
    ASSERT_TRUE(out && bare);
    auto stored = [](Options const &options, char const *writer) {
        Recipe recipe;
        recipe.row.format.suffix = "-print";
        recipe.id = writer;
        recipe.options = options;
        auto const rows = decode_rows(encode_rows({recipe}));
        EXPECT_EQ(rows.size(), 1u);
        return rows.empty() ? Options{} : rows[0].options;
    };
    constexpr char const *id = "org.inkscape.output.pdf.capypdf";
    for (bool bar : {true, false}) {
        SCOPED_TRACE(bar);
        out->set_param_bool("colourBars", bar);
        auto const options = read_options(*out);
        ASSERT_TRUE(options.contains("colourBars"));
        auto const row = stored(options, id);
        EXPECT_EQ(row, options);
        out->set_param_bool("colourBars", !bar);
        apply_options(*out, row);
        EXPECT_EQ(PdfExportSettings::load(*out).colour_bar, bar);
    }
    // A row from before the option has no bar, also after a PDF with one.
    auto old = read_options(*out);
    ASSERT_EQ(old.erase("colourBars"), 1u);
    auto const row = stored(old, id);
    out->set_param_bool("colourBars", true);
    apply_options(*out, row);
    EXPECT_FALSE(PdfExportSettings::load(*out).colour_bar);
    EXPECT_NO_THROW(apply_options(*bare, row));
    // Nothing is added to another writer's row or to one without options of its own.
    EXPECT_EQ(stored(old, "org.inkscape.output.ai.native"), old);
    EXPECT_TRUE(stored({}, id).empty());
}

TEST_F(PdfExportSettingsTest, PageInformationStaysWithItsPresetAndExportRow)
{
    using namespace UI::Dialog::ExportPlanning;
    auto out = output(), bare = output(true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_FALSE(settings.page_information);
    settings.page_information = true;
    auto changed = settings;
    changed.trim_mark_weight = 0.5;
    EXPECT_FALSE(changed.is_modified(settings));
    changed.trim_mark_offset = 7;
    EXPECT_TRUE(changed.is_modified(settings));
    settings.apply(*out);
    EXPECT_TRUE(PdfExportSettings::load(*out).page_information);
    EXPECT_NO_THROW(settings.apply(*bare));
    EXPECT_FALSE(PdfExportSettings::load(*bare).page_information);

    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    presets.commit();
    auto const key = presets.list()[0].path + "/pageInformation";
    prefs->remove(key);
    auto const before = stored_values(PRESETS);
    for (auto writer : {out, bare}) {
        auto const saved = PdfPresets::load(*writer);
        ASSERT_EQ(saved.list().size(), 2u);
        EXPECT_FALSE(saved.list()[0].settings.page_information);
        EXPECT_EQ(saved.list()[1].settings.page_information, writer == out);
    }
    EXPECT_EQ(stored_values(PRESETS), before);

    Recipe current;
    current.id = "org.inkscape.output.pdf.capypdf";
    current.options = read_options(*out);
    auto old = current;
    ASSERT_EQ(old.options.erase("pageInformation"), 1u);
    auto const rows = decode_rows(encode_rows({old, current}));
    ASSERT_EQ(rows.size(), 2u);
    apply_options(*out, rows[0].options);
    EXPECT_FALSE(PdfExportSettings::load(*out).page_information);
    apply_options(*out, rows[1].options);
    expect_settings(PdfExportSettings::load(*out), settings);
}

TEST_F(PdfExportSettingsTest, BleedMarksStayWithTheirPresetAndExportRow)
{
    using namespace UI::Dialog::ExportPlanning;
    auto out = output(), bare = output(true, true, true, true, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    EXPECT_TRUE(PdfExportSettings::can_add_bleed_marks(*out));
    EXPECT_FALSE(PdfExportSettings::can_add_bleed_marks(*bare));
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto settings = PdfExportSettings::defaults(*out);
    EXPECT_FALSE(settings.bleed_marks);
    settings.bleed_marks = true;
    // A LaTeX overlay has no marks, but the request is there again with the text.
    for (auto text : {"LaTeX", "embed"}) {
        settings.text = text;
        settings.apply(*out);
        expect_settings(PdfExportSettings::load(*out), settings);
    }
    EXPECT_FALSE(PdfExportSettings::load(*out).trim_marks);
    EXPECT_NO_THROW(settings.apply(*bare));
    EXPECT_FALSE(PdfExportSettings::load(*bare).bleed_marks);

    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", settings));
    ASSERT_TRUE(presets.stage("New", settings));
    presets.commit();
    prefs->remove(presets.list()[0].path + "/bleedMarks");
    auto const before = stored_values(PRESETS);
    for (auto writer : {out, bare}) {
        auto const saved = PdfPresets::load(*writer);
        ASSERT_EQ(saved.list().size(), 2u);
        EXPECT_FALSE(saved.list()[0].settings.bleed_marks);
        EXPECT_EQ(saved.list()[1].settings.bleed_marks, writer == out);
    }
    EXPECT_EQ(stored_values(PRESETS), before);

    Recipe current;
    current.id = "org.inkscape.output.pdf.capypdf";
    current.options = read_options(*out);
    auto old = current;
    ASSERT_EQ(old.options.erase("bleedMarks"), 1u);
    auto const rows = decode_rows(encode_rows({old, current}));
    ASSERT_EQ(rows.size(), 2u);
    apply_options(*out, rows[0].options);
    EXPECT_FALSE(PdfExportSettings::load(*out).bleed_marks);
    apply_options(*out, rows[1].options);
    expect_settings(PdfExportSettings::load(*out), settings);
    EXPECT_NO_THROW(apply_options(*bare, rows[1].options));
}

TEST_F(PdfExportSettingsTest, PageInformationUsesOffsetWithoutOtherMarks)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto settings = PdfExportSettings::defaults(*out);
    settings.apply(*out);
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto info = control<Gtk::CheckButton>(dialog, "PdfPageInformation");
        auto bar = control<Gtk::CheckButton>(dialog, "PdfColourBar");
        auto marks = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
        auto registration = control<Gtk::CheckButton>(dialog, "PdfRegistrationMarks");
        auto bleed = control<Gtk::CheckButton>(dialog, "PdfBleedMarks");
        auto offset = control<Gtk::SpinButton>(dialog, "PdfTrimMarkOffset");
        auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && info && bar && marks && registration && bleed && offset && weight && mode && summary);
        sections->select_row(*sections->get_row_at_index(2));
        EXPECT_TRUE(info->get_mapped() && info->is_sensitive() && info->grab_focus());
        EXPECT_TRUE(info->get_use_underline() && info->get_label().find("_") != Glib::ustring::npos);
        EXPECT_FALSE(info->get_tooltip_text().empty());
        EXPECT_FALSE(info->get_active() || offset->is_visible());
        info->set_active(true);
        EXPECT_FALSE(bar->get_active());
        for (auto option : {marks, registration, bar, bleed}) option->set_active(true);
        int minimum, natural;
        gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 665);
        gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_VERTICAL, 665, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 563);
        for (auto option : {marks, registration, bar, bleed}) option->set_active(false);
        EXPECT_TRUE(info->get_active() && offset->is_visible());
        EXPECT_FALSE(weight->is_visible());
        offset->set_value(7);
        auto const line = Glib::ustring::compose(_("Page information with %1 pt offset"), 7);
        EXPECT_TRUE(summary->get_text().find(line) != Glib::ustring::npos);
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(info->get_visible() || offset->is_visible());
        EXPECT_TRUE(summary->get_text().find(line) == Glib::ustring::npos);
        mode->set_active_id("embed");
        EXPECT_TRUE(info->is_visible() && info->get_active() && offset->is_visible());
        offset->set_text("9.5");
    });
    EXPECT_TRUE(accepted);
    settings.page_information = true;
    settings.trim_mark_offset = 9.5;
    expect_settings(PdfExportSettings::load(*out), settings);
}

TEST_F(PdfExportSettingsTest, ZeroBleedExplainsWhySelectedMarksDoNotPrint)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto restore = Preferences::get()->temporaryPreferences();
    Preferences::get()->remove(PRESETS);
    auto expected = PdfExportSettings::defaults(*out);
    expected.page_bleed = false;
    expected.bleed_marks = true;
    expected.apply(*out);
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto all = control<Gtk::CheckButton>(dialog, "PdfAllPrinterMarks");
        auto trim = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
        auto bleed = control<Gtk::CheckButton>(dialog, "PdfBleedMarks");
        auto document = control<Gtk::CheckButton>(dialog, "PdfUsePageBleed");
        auto right = control<Gtk::SpinButton>(dialog, "PdfBleedRight");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && all && trim && bleed && document && right && mode && summary);
        sections->select_row(*sections->get_row_at_index(2));
        auto const omitted = _("No bleed marks will be drawn, because the bleed is 0 pt on every side.");
        auto const none = _("No printer’s marks");
        auto const marks = Glib::ustring::compose(_("Bleed marks on pages with bleed, %1 pt offset and %2 pt weight"),
                                                  expected.trim_mark_offset, expected.trim_mark_weight);
        auto shows = [&](Glib::ustring const &line) { return summary->get_text().find(line) != Glib::ustring::npos; };
        EXPECT_TRUE(bleed->get_active() && all->get_inconsistent());
        EXPECT_TRUE(shows(omitted) && shows(none) && !shows(marks));
        trim->set_active(true);
        EXPECT_TRUE(shows(omitted) && !shows(none) && !shows(marks));
        trim->set_active(false);
        right->set_value(0.01);
        EXPECT_TRUE(!shows(omitted) && !shows(none) && shows(marks));
        right->set_value(0);
        EXPECT_TRUE(shows(omitted) && shows(none));
        document->set_active(true);
        EXPECT_TRUE(!shows(omitted) && !shows(none) && shows(marks));
        document->set_active(false);
        mode->set_active_id("LaTeX");
        EXPECT_TRUE(!shows(omitted) && shows(none) && !shows(marks));
        mode->set_active_id("embed");
        EXPECT_TRUE(bleed->get_active() && shows(omitted) && shows(none));
        bleed->set_active(false);
        EXPECT_TRUE(!shows(omitted) && shows(none) && !shows(marks));
        bleed->set_active(true);
    });
    ASSERT_TRUE(accepted);
    expect_settings(PdfExportSettings::load(*out), expected);
}

TEST_F(PdfExportSettingsTest, AllPrinterMarksFollowsTheAvailableChoices)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output(), bare = output(true, true, false, false, true, true, true, true, true, false);
    ASSERT_TRUE(out && bare);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto partial = PdfExportSettings::defaults(*out);
    partial.trim_marks = true;
    partial.trim_mark_offset = 11;
    partial.trim_mark_weight = 0.5;
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Trim only", partial));
    presets.commit();
    for (auto writer : {bare, out}) {
        bool const full = writer == out;
        SCOPED_TRACE(full);
        partial.apply(*writer);
        bool const accepted = run_options(*writer, full ? "PdfSave" : "PdfCancel", [&](Gtk::Dialog &dialog) {
            auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
            auto all = control<Gtk::CheckButton>(dialog, "PdfAllPrinterMarks");
            auto trim = control<Gtk::CheckButton>(dialog, "PdfTrimMarks");
            auto registration = control<Gtk::CheckButton>(dialog, "PdfRegistrationMarks");
            auto bar = control<Gtk::CheckButton>(dialog, "PdfColourBar");
            auto info = control<Gtk::CheckButton>(dialog, "PdfPageInformation");
            auto bleed = control<Gtk::CheckButton>(dialog, "PdfBleedMarks");
            auto weight = control<Gtk::SpinButton>(dialog, "PdfTrimMarkWeight");
            auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
            auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
            auto summary = control<Gtk::Label>(dialog, "PdfSummary");
            ASSERT_TRUE(sections && all && trim && registration && bar && info && bleed && weight && preset && mode &&
                        summary);
            sections->select_row(*sections->get_row_at_index(2));
            // A writer without the option shows nothing of it.
            EXPECT_EQ(bleed->is_visible(), full);
            EXPECT_FALSE(bleed->get_active());
            EXPECT_TRUE(all->get_mapped() && all->grab_focus() && UI::contains_focus(*all));
            EXPECT_TRUE(all->get_use_underline() && all->get_label().find("_") != Glib::ustring::npos);
            EXPECT_FALSE(all->get_tooltip_text().empty());
            EXPECT_TRUE(all->get_inconsistent() && !all->get_active());
            ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(all->gobj())));
            EXPECT_TRUE(all->get_active() && !all->get_inconsistent());
            EXPECT_TRUE(trim->get_active() && registration->get_active());
            EXPECT_EQ(bar->get_active(), full);
            EXPECT_EQ(info->get_active(), full);
            EXPECT_EQ(bleed->get_active(), full);
            auto const line = Glib::ustring::compose(_("Registration marks with %1 pt offset"), 11);
            EXPECT_TRUE(summary->get_text().find(line) != Glib::ustring::npos);
            mode->set_active_id("LaTeX");
            EXPECT_FALSE(all->get_visible() || bleed->get_visible());
            mode->set_active_id("embed");
            EXPECT_TRUE(all->is_visible() && all->get_active());
            EXPECT_EQ(bleed->is_visible() && bleed->get_active(), full);
            ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(all->gobj())));
            EXPECT_FALSE(all->get_active() || all->get_inconsistent());
            EXPECT_FALSE(trim->get_active() || registration->get_active() || bar->get_active() || info->get_active() ||
                         bleed->get_active());
            EXPECT_TRUE(summary->get_text().find(_("No printer’s marks")) != Glib::ustring::npos);
            preset->set_active_id("default");
            preset->set_active(1);
            EXPECT_TRUE(all->get_inconsistent() && trim->get_active() && !registration->get_active());
            all->set_active(true);
            trim->set_active(false);
            EXPECT_TRUE(all->get_inconsistent() && !all->get_active() && registration->get_active());
            // Trim and bleed marks share the weight, so either of them keeps it.
            EXPECT_EQ(weight->is_visible(), full);
            trim->set_active(true);
            EXPECT_TRUE(all->get_active() && weight->is_visible());
            if (full) {
                bleed->set_active(false);
                EXPECT_TRUE(all->get_inconsistent() && !all->get_active() && weight->is_visible());
            }
            all->set_active(true);
        });
        EXPECT_EQ(accepted, full);
        auto expected = partial;
        if (full) {
            expected.registration_marks = expected.colour_bar = expected.page_information = true;
            expected.bleed_marks = true;
        }
        expect_settings(PdfExportSettings::load(*writer), expected);
    }
}

TEST_F(PdfExportSettingsTest, StagingAndDiscardDoNotChangeParametersOrMigration)
{
    auto out = output();
    ASSERT_TRUE(out);
    {
        auto settings = PdfExportSettings::load(*out);
        EXPECT_EQ(settings.version, "PDF-2.0");
        EXPECT_EQ(settings.text, "embed");
        EXPECT_TRUE(settings.rasterize);
        EXPECT_FALSE(settings.strokes);
        EXPECT_TRUE(settings.page_bleed);
        settings.page_bleed = false;
        EXPECT_FALSE(settings.trim_marks);
        settings.trim_marks = true;
        EXPECT_EQ(settings.resolution, 300);
        settings.text = "paths";
        settings.strokes = true;
        settings.rasterize = false;
        settings.resolution = 150;
        EXPECT_TRUE(settings.has_warnings());
    }
    EXPECT_TRUE(out->get_param_optiongroup_is("PDFversion", "PDF-2.0"));
    EXPECT_TRUE(out->get_param_optiongroup_is("textToPath", "embed"));
    EXPECT_TRUE(out->get_param_bool("blurToBitmap"));
    EXPECT_FALSE(out->get_param_bool("strokesToPath"));
    EXPECT_TRUE(out->get_param_bool("usePageBleed"));
    EXPECT_FALSE(out->get_param_bool("trimMarks"));
    EXPECT_EQ(out->get_param_int("resolution"), 300);
    EXPECT_FALSE(Preferences::get()->getBool(MIGRATED));
}

TEST_F(PdfExportSettingsTest, AcceptanceAppliesAllOptionsWithoutMigration)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    EXPECT_FALSE(settings.has_warnings());
    settings.strokes = true;
    EXPECT_TRUE(settings.has_warnings());
    settings.text = "LaTeX";
    settings.rasterize = false;
    settings.resolution = 150;
    settings.apply(*out);
    EXPECT_TRUE(out->get_param_optiongroup_is("PDFversion", "PDF-1.7"));
    EXPECT_TRUE(out->get_param_optiongroup_is("textToPath", "LaTeX"));
    EXPECT_FALSE(out->get_param_bool("blurToBitmap"));
    EXPECT_TRUE(out->get_param_bool("strokesToPath"));
    EXPECT_EQ(out->get_param_int("resolution"), 150);
    EXPECT_FALSE(Preferences::get()->getBool(MIGRATED));
    settings.version = "PDF-2.0";
    settings.apply(*out);
    EXPECT_EQ(PdfExportSettings::load(*out).version, "PDF-2.0");
}

TEST_F(PdfExportSettingsTest, CustomBleedKeepsOlderTrimOnlyPresetsAndRowsAtZero)
{
    using namespace UI::Dialog::ExportPlanning;
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    PdfExportSettings trim;
    trim.page_bleed = false;
    auto custom = trim;
    custom.custom_bleed = {3, 6.5, 9.25, 12};
    EXPECT_TRUE(trim.trim_only() && trim.has_warnings());
    EXPECT_FALSE(custom.trim_only() || custom.has_warnings());
    EXPECT_TRUE(custom.is_modified(trim));
    auto inactive = custom;
    inactive.page_bleed = true;
    EXPECT_FALSE(inactive.is_modified({}));
    inactive = custom;
    inactive.text = "LaTeX";
    auto overlay = inactive;
    overlay.custom_bleed = {};
    EXPECT_FALSE(inactive.is_modified(overlay));

    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Old", custom));
    ASSERT_TRUE(presets.stage("New", custom));
    presets.commit();
    custom.apply(*out);
    Recipe current;
    current.id = "org.inkscape.output.pdf.capypdf";
    current.options = read_options(*out);
    auto old = current;
    for (auto key : PageBleed::KEYS) {
        prefs->remove(presets.list()[0].path + "/" + key);
        ASSERT_EQ(old.options.erase(key), 1u);
    }
    auto const loaded = PdfPresets::load(*out);
    ASSERT_EQ(loaded.list().size(), 2u);
    expect_settings(loaded.list()[0].settings, trim);
    expect_settings(loaded.list()[1].settings, custom);
    auto const rows = decode_rows(encode_rows({old, current}));
    ASSERT_EQ(rows.size(), 2u);
    apply_options(*out, rows[0].options);
    expect_settings(PdfExportSettings::load(*out), trim);
    apply_options(*out, rows[1].options);
    expect_settings(PdfExportSettings::load(*out), custom);
}

TEST_F(PdfExportSettingsTest, CustomBleedLinksOnlyEditsAndValidatesActiveSides)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(PRESETS);
    auto expected = PdfExportSettings::defaults(*out);
    expected.apply(*out);
    expected.page_bleed = false;
    expected.custom_bleed = {3, 6, 9, 12};
    auto presets = PdfPresets::load(*out);
    ASSERT_TRUE(presets.stage("Asymmetric", expected));
    presets.commit();
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto preset = control<Gtk::ComboBoxText>(dialog, "PdfPreset");
        auto mode = control<Gtk::ComboBoxText>(dialog, "PdfTextMode");
        auto document = control<Gtk::CheckButton>(dialog, "PdfUsePageBleed");
        auto link = control<Gtk::CheckButton>(dialog, "PdfLinkBleedSides");
        auto reminder = control<Gtk::Widget>(dialog, "PdfTrimWarning");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        auto warning = control<Gtk::Label>(dialog, "PdfNumberWarning");
        ASSERT_TRUE(sections && preset && mode && document && link && reminder && summary && warning);
        std::array fields{control<Gtk::SpinButton>(dialog, "PdfBleedTop"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedRight"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedBottom"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedLeft")};
        for (auto field : fields) ASSERT_TRUE(field);
        sections->select_row(*sections->get_row_at_index(2));
        EXPECT_FALSE(link->is_visible() || fields[0]->is_visible());
        document->set_active(false);
        EXPECT_TRUE(reminder->get_visible());
        EXPECT_TRUE(link->get_mapped() && !link->get_active() && link->grab_focus());
        EXPECT_TRUE(link->get_use_underline() && !link->get_tooltip_text().empty());
        for (auto field : fields) {
            EXPECT_TRUE(field->is_visible() && !field->list_mnemonic_labels().empty());
            EXPECT_DOUBLE_EQ(field->get_value(), 0);
        }
        int minimum, natural;
        gtk_widget_measure(GTK_WIDGET(dialog.gobj()), GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, nullptr, nullptr);
        EXPECT_LE(minimum, 665);
        ASSERT_TRUE(gtk_widget_activate(GTK_WIDGET(link->gobj())));
        fields[3]->set_value(8.5);
        for (auto field : fields) EXPECT_DOUBLE_EQ(field->get_value(), 8.5);
        EXPECT_FALSE(reminder->get_visible());
        preset->set_active(1);
        EXPECT_FALSE(link->get_active());
        link->set_active(true);
        for (unsigned i = 0; i < fields.size(); ++i) EXPECT_DOUBLE_EQ(fields[i]->get_value(), expected.custom_bleed[i]);
        auto const line = Glib::ustring::compose(_("Bleed on every page is %1 pt at the top, %2 pt at the right, "
                                                   "%3 pt at the bottom and %4 pt at the left."), 3, 6, 9, 12);
        EXPECT_TRUE(summary->get_text().find(line) != Glib::ustring::npos);
        mode->set_active_id("LaTeX");
        EXPECT_FALSE(link->is_visible() || fields[1]->is_visible());
        EXPECT_TRUE(summary->get_text().find(line) == Glib::ustring::npos);
        mode->set_active_id("embed");
        fields[1]->set_text("7.25");
        ask_name(dialog, [&](Gtk::Dialog &ask) {
            auto entry = control<Gtk::Entry>(ask, "PdfPresetName");
            ASSERT_TRUE(entry);
            ASSERT_TRUE(entry->grab_focus());
            entry->set_text("Equal sides");
            click(ask, "PdfPresetAccept");
            EXPECT_EQ(ask.get_focus(), nullptr);
        });
        for (auto field : fields) EXPECT_DOUBLE_EQ(field->get_value(), 7.25);
        link->set_active(false);
        fields[2]->set_text("1441");
        ask_name(dialog, [](auto &) {}, false);
        EXPECT_TRUE(UI::contains_focus(*fields[2]) && !warning->get_text().empty());
        fields[2]->set_text("11.5");
        expect_settings(PdfExportSettings::load(*out), {});
    }, false);
    ASSERT_TRUE(accepted);
    auto const saved = PdfPresets::load(*out);
    ASSERT_EQ(saved.list().size(), 2u);
    expect_settings(saved.list()[0].settings, expected);
    expected.custom_bleed.fill(7.25);
    expect_settings(saved.list()[1].settings, expected);
    expected.custom_bleed[2] = 11.5;
    expect_settings(PdfExportSettings::load(*out), expected);

    // Hiding an unfinished field keeps the last valid number and must not block OK.
    EXPECT_TRUE(run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto top = control<Gtk::SpinButton>(dialog, "PdfBleedTop");
        auto document = control<Gtk::CheckButton>(dialog, "PdfUsePageBleed");
        ASSERT_TRUE(top && document);
        top->set_text("");
        document->set_active(true);
    }));
    expected.page_bleed = true;
    expect_settings(PdfExportSettings::load(*out), expected);
}

TEST_F(PdfExportSettingsTest, RejectedLinkedBleedKeepsTheOtherSides)
{
    if (g_strcmp0(g_getenv("PROOF_SHOW_WINDOWS"), "1")) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    auto out = output();
    ASSERT_TRUE(out);
    auto expected = PdfExportSettings::defaults(*out);
    expected.page_bleed = false;
    expected.custom_bleed = {3, 6, 9, 12};
    expected.apply(*out);
    bool const accepted = run_options(*out, "PdfSave", [&](Gtk::Dialog &dialog) {
        auto sections = control<Gtk::ListBox>(dialog, "PdfSections");
        auto link = control<Gtk::CheckButton>(dialog, "PdfLinkBleedSides");
        auto summary = control<Gtk::Label>(dialog, "PdfSummary");
        ASSERT_TRUE(sections && link && summary);
        std::array fields{control<Gtk::SpinButton>(dialog, "PdfBleedTop"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedRight"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedBottom"),
                          control<Gtk::SpinButton>(dialog, "PdfBleedLeft")};
        for (auto field : fields) ASSERT_TRUE(field);
        auto top = fields[0];
        auto const line = Glib::ustring::compose(_("Bleed on every page is %1 pt at the top, %2 pt at the right, "
                                                   "%3 pt at the bottom and %4 pt at the left."), 3, 6, 9, 12);
        auto expect_unchanged = [&](char const *text) {
            EXPECT_EQ(top->get_text(), text); // Still there to correct.
            for (unsigned i = 0; i < fields.size(); ++i) {
                EXPECT_DOUBLE_EQ(fields[i]->get_value(), expected.custom_bleed[i]);
            }
            EXPECT_TRUE(summary->get_text().find(line) != Glib::ustring::npos);
        };
        link->set_active(true);
        for (auto text : {"1441", "", "3 mm +", "1/0", "3cm * 5pt", "2ppi", "0.001 mm", "1e-20", "-1e-20",
                          "20in + 0.001pt"}) {
            SCOPED_TRACE(text);
            sections->select_row(*sections->get_row_at_index(2));
            ASSERT_TRUE(top->grab_focus());
            top->set_text(text);
            // Enter goes to the text inside the field.
            g_signal_emit_by_name(gtk_editable_get_delegate(GTK_EDITABLE(top->gobj())), "activate");
            expect_unchanged(text);
            // Then on to Summary, which takes the focus out of the field.
            auto const row = sections->get_row_at_index(6);
            sections->select_row(*row);
            EXPECT_TRUE(row->grab_focus());
            EXPECT_FALSE(UI::contains_focus(*top));
            expect_unchanged(text);
        }
        // Correct only this side. Saving takes it up along with the other three as they were.
        sections->select_row(*sections->get_row_at_index(2));
        link->set_active(false);
        top->set_text("4");
    }, false);
    EXPECT_TRUE(accepted);
    expected.custom_bleed[0] = 4;
    expect_settings(PdfExportSettings::load(*out), expected);
}

TEST_F(PdfExportSettingsTest, IncludeDocumentBleedByDefaultAndWarnAtTrim)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    EXPECT_TRUE(settings.page_bleed);
    EXPECT_FALSE(settings.has_warnings());
    settings.page_bleed = false;
    EXPECT_TRUE(settings.has_warnings());
    settings.apply(*out);
    EXPECT_FALSE(PdfExportSettings::load(*out).page_bleed);
    settings.page_bleed = true;
    settings.apply(*out);
    EXPECT_TRUE(PdfExportSettings::load(*out).page_bleed);
}

TEST_F(PdfExportSettingsTest, TrimMarksAreOffByDefaultAndKeptOnceAccepted)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    EXPECT_FALSE(PdfExportSettings{}.trim_marks);
    EXPECT_FALSE(settings.trim_marks);
    settings.trim_marks = true;
    EXPECT_FALSE(settings.has_warnings());
    settings.apply(*out);
    EXPECT_TRUE(PdfExportSettings::load(*out).trim_marks);
    EXPECT_TRUE(PdfExportSettings::load(*out).page_bleed);
    settings.trim_marks = false;
    settings.apply(*out);
    EXPECT_FALSE(PdfExportSettings::load(*out).trim_marks);
}

TEST_F(PdfExportSettingsTest, RegistrationMarksAreOffByDefaultAndIndependentOfTrimMarks)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    EXPECT_FALSE(PdfExportSettings{}.registration_marks);
    EXPECT_FALSE(settings.registration_marks);
    settings.registration_marks = true;
    EXPECT_FALSE(out->get_param_bool("registrationMarks"));
    for (bool trim : {false, true}) {
        for (bool registration : {true, false}) {
            settings.trim_marks = trim;
            settings.registration_marks = registration;
            EXPECT_FALSE(settings.has_warnings());
            settings.apply(*out);
            auto const loaded = PdfExportSettings::load(*out);
            EXPECT_EQ(loaded.trim_marks, trim);
            EXPECT_EQ(loaded.registration_marks, registration);
        }
    }
}

TEST_F(PdfExportSettingsTest, HyperlinksArePreservedByDefaultAndStagedUntilAccepted)
{
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    EXPECT_TRUE(PdfExportSettings{}.hyperlinks);
    EXPECT_TRUE(settings.hyperlinks);
    settings.hyperlinks = false;
    // Leaving links out is a plain choice, not something to warn about.
    EXPECT_FALSE(settings.has_warnings());
    EXPECT_TRUE(out->get_param_bool("preserveHyperlinks"));
    for (auto text : {"embed", "paths", "LaTeX"}) {
        for (bool keep : {false, true}) {
            settings.text = text;
            settings.hyperlinks = keep;
            settings.apply(*out);
            auto const loaded = PdfExportSettings::load(*out);
            EXPECT_EQ(loaded.text, text);
            EXPECT_EQ(loaded.hyperlinks, keep);
        }
    }
}

TEST_F(PdfExportSettingsTest, FreshWriterPreservesHyperlinksAndKeepsASavedChoice)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    char const *links = "/extensions/org.inkscape.output.pdf.capypdf.preserveHyperlinks";
    for (bool saved : {true, false}) {
        if (saved) {
            prefs->setBool(links, false);
        } else {
            prefs->remove(links);
        }
        Extension::Internal::PdfOutput::init();
        auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
        ASSERT_TRUE(out);
        // The other answer stands in for a writer that doesn't have the option.
        EXPECT_EQ(out->get_param_bool("preserveHyperlinks", saved), !saved);
        EXPECT_EQ(PdfExportSettings::load(*out).hyperlinks, !saved);
    }
}

TEST_F(PdfExportSettingsTest, TrimMarkSizesAreStagedLimitedAndKeptWithTheMarksOff)
{
    namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
    EXPECT_EQ(PdfExportSettings{}.trim_mark_offset, TrimMarks::OFFSET);
    EXPECT_EQ(PdfExportSettings{}.trim_mark_weight, TrimMarks::WEIGHT);
    auto out = output();
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    settings.version = "PDF-1.7";
    auto stored = [&](double offset, double weight) {
        auto const loaded = PdfExportSettings::load(*out);
        EXPECT_DOUBLE_EQ(loaded.trim_mark_offset, offset);
        EXPECT_DOUBLE_EQ(loaded.trim_mark_weight, weight);
        EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkOffset"), offset);
        EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkWeight"), weight);
    };
    auto apply = [&](double offset, double weight) {
        settings.trim_mark_offset = offset;
        settings.trim_mark_weight = weight;
        settings.apply(*out);
    };
    stored(6, 0.25);
    settings.trim_mark_offset = 12.25;
    settings.trim_mark_weight = 0.4;
    EXPECT_FALSE(settings.has_warnings());
    stored(6, 0.25);
    settings.apply(*out);
    EXPECT_FALSE(out->get_param_bool("trimMarks"));
    stored(12.25, 0.4);
    apply(-3, 0);
    stored(0, 0.1);
    apply(500, 9);
    stored(144, 2);
    apply(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity());
    stored(6, 0.25);
}

TEST_F(PdfExportSettingsTest, FreshWriterHasTrimMarksOff)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    for (auto name : {"trimMarks", "trimMarkOffset", "trimMarkWeight", "registrationMarks", "colourBars",
                      "pageInformation", "bleedMarks"}) {
        prefs->remove(std::string("/extensions/org.inkscape.output.pdf.capypdf.") + name);
    }
    Extension::Internal::PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    EXPECT_FALSE(out->get_param_bool("trimMarks"));
    EXPECT_FALSE(out->get_param_bool("registrationMarks"));
    EXPECT_FALSE(out->get_param_bool("colourBars"));
    EXPECT_FALSE(out->get_param_bool("pageInformation"));
    ASSERT_TRUE(PdfExportSettings::can_add_bleed_marks(*out));
    EXPECT_FALSE(out->get_param_bool("bleedMarks"));
    EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkOffset"), 6);
    EXPECT_DOUBLE_EQ(out->get_param_float("trimMarkWeight"), 0.25);
}

TEST(PdfTrimMarksTest, StartOutsideEachSideOfTheBleedAndFitTheSheet)
{
    namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
    // In CSS pixels 6 pt is 8 and 18 pt is 24. The page is away from the origin.
    Geom::Rect const trim(240, -16, 320, 48);
    // Bleed of 4 above, 12 on the right, 16 below and none on the left.
    Geom::Rect const bleed(240, -20, 332, 64);
    for (auto const &[art, inner] : {std::pair{bleed, Geom::Rect(232, -24, 332, 64)},
                                     std::pair{trim, Geom::Rect(232, -24, 328, 56)}}) {
        auto const sheet = TrimMarks::sheet(trim, art);
        for (auto side : {Geom::X, Geom::Y}) {
            EXPECT_NEAR(sheet[side].min(), inner[side].min() - 24, 1e-9);
            EXPECT_NEAR(sheet[side].max(), inner[side].max() + 24, 1e-9);
        }
        unsigned across = 0;
        for (auto const &[from, to] : TrimMarks::lines(trim, art)) {
            EXPECT_NEAR(Geom::distance(from, to), 24, 1e-9);
            EXPECT_TRUE(sheet.contains(from) && sheet.contains(to));
            EXPECT_FALSE(art.interiorContains(from) || art.interiorContains(to));
            auto const along = from[Geom::Y] == to[Geom::Y] ? Geom::X : Geom::Y;
            auto const still = along == Geom::X ? Geom::Y : Geom::X;
            across += along == Geom::X;
            // In line with a side of the trim, from the inner box outwards.
            EXPECT_EQ(from[still], to[still]);
            EXPECT_TRUE(from[still] == trim[still].min() || from[still] == trim[still].max());
            bool const low = to[along] < from[along];
            EXPECT_NEAR(from[along], low ? inner[along].min() : inner[along].max(), 1e-9);
        }
        EXPECT_EQ(across, 4u);
    }
}

TEST(PdfTrimMarksTest, RegistrationMarksMoveOutOnlyWhereTrimMarksAreInTheWay)
{
    namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
    // In CSS pixels the offset of 6 pt is 8, half a strip is 12 and a whole one is 24.
    TrimMarks::Settings const both{6, 0.25, true, true};
    auto check = [&](Geom::Rect const &page, double out_x, double out_y) {
        SCOPED_TRACE(testing::Message() << page.width() << " by " << page.height());
        auto const sheet = TrimMarks::sheet(page, page, both);
        EXPECT_NEAR(sheet.left(), page.left() - 8 - out_x - 12, 1e-9);
        EXPECT_NEAR(sheet.right(), page.right() + 8 + out_x + 12, 1e-9);
        EXPECT_NEAR(sheet.top(), page.top() - 8 - out_y - 12, 1e-9);
        EXPECT_NEAR(sheet.bottom(), page.bottom() + 8 + out_y + 12, 1e-9);
        auto const middle = page.midpoint();
        auto const targets = TrimMarks::targets(page, page, both);
        EXPECT_NEAR(Geom::distance(targets[0], Geom::Point(middle.x(), page.top() - 8 - out_y)), 0, 1e-9);
        EXPECT_NEAR(Geom::distance(targets[1], Geom::Point(middle.x(), page.bottom() + 8 + out_y)), 0, 1e-9);
        EXPECT_NEAR(Geom::distance(targets[2], Geom::Point(page.left() - 8 - out_x, middle.y())), 0, 1e-9);
        EXPECT_NEAR(Geom::distance(targets[3], Geom::Point(page.right() + 8 + out_x, middle.y())), 0, 1e-9);
    };
    check(Geom::Rect(40, -20, 440, 280), 12, 12);
    check(Geom::Rect(40, -20, 52, 280), 12, 36);
    check(Geom::Rect(40, -20, 440, -8), 36, 12);
    check(Geom::Rect(40, -20, 44, -16), 36, 36);
}

TEST(PdfTrimMarksTest, RegistrationMarksClearTheArtworkTrimMarksAndEachOther)
{
    namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
    using Geom::Point;
    double const pt = TrimMarks::PX_PER_PT;
    auto check = [&](Point const &size, double gap, double width, bool bled, bool trim_marks) {
        SCOPED_TRACE(testing::Message() << size.x() << " by " << size.y() << " pt, offset " << gap << ", weight "
                                        << width << (bled ? ", bleed" : "") << (trim_marks ? ", trim marks" : ""));
        Geom::Rect const trim(Point(-30, 45) * pt, (Point(-30, 45) + size) * pt);
        // A bleed that is different on each side, with none on the left.
        auto const art = bled ? Geom::Rect(trim.min() - Point(0, 3) * pt, trim.max() + Point(9, 12) * pt) : trim;
        TrimMarks::Settings const settings{gap, width, trim_marks, true};
        auto const sheet = TrimMarks::sheet(trim, art, settings);
        EXPECT_TRUE(sheet.contains(TrimMarks::sheet(trim, art, gap)));
        std::vector<Geom::Rect> taken{art};
        if (trim_marks) {
            for (auto const &line : TrimMarks::lines(trim, art, gap)) {
                Geom::Rect mark(line[0], line[1]);
                bool const across = line[0].y() == line[1].y();
                mark.expandBy(across ? 0.0 : width / 2 * pt, across ? width / 2 * pt : 0.0);
                taken.push_back(mark);
            }
        }
        for (auto const &center : TrimMarks::targets(trim, art, settings)) {
            Geom::Rect target(center, center);
            target.expandBy(TrimMarks::TARGET_REACH * pt);
            EXPECT_TRUE(sheet.contains(target));
            for (auto const &other : taken) EXPECT_FALSE(target.intersects(other));
            taken.push_back(target);
        }
    };
    for (auto const &size : {Point(300, 200), Point(19, 19), Point(10, 200), Point(200, 10), Point(4, 4), Point(1, 1)}) {
        for (double gap : {0.0, 6.0, 144.0}) {
            for (double width : {0.25, 2.0}) {
                for (bool bled : {false, true}) {
                    for (bool trim_marks : {false, true}) check(size, gap, width, bled, trim_marks);
                }
            }
        }
    }
}

TEST(PdfTrimMarksTest, BleedMarksFollowUnevenAndSmallBleeds)
{
    namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
    double const pt = TrimMarks::PX_PER_PT;
    auto expect_box = [](Geom::Rect const &actual, Geom::Rect const &expected) {
        for (auto side : {Geom::X, Geom::Y}) {
            EXPECT_NEAR(actual[side].min(), expected[side].min(), 1e-9);
            EXPECT_NEAR(actual[side].max(), expected[side].max(), 1e-9);
        }
    };
    // In CSS pixels, with bleed of 4 above, 12 on the right, 16 below and none on the left.
    Geom::Rect const trim(240, -16, 320, 48), bleed(240, -20, 332, 64);
    for (bool trim_marks : {false, true}) {
        SCOPED_TRACE(trim_marks);
        TrimMarks::Settings const settings{6, 0.25, trim_marks, false, false, 0, true};
        // The marks start 6 pt from the trim or 2 pt from the bleed, whichever is further out.
        expect_box(TrimMarks::sheet(trim, bleed, settings),
                   Geom::Rect(232 - 24, -24 - 24, 332 + 2 * pt + 24, 64 + 2 * pt + 24));
        auto const lines = TrimMarks::bleed_lines(trim, bleed, settings);
        EXPECT_EQ(lines.size(), trim_marks ? 6u : 8u);
        for (auto const &[from, to] : lines) {
            EXPECT_NEAR(Geom::distance(from, to), 24, 1e-9);
            auto const still = from[Geom::X] == to[Geom::X] ? Geom::X : Geom::Y;
            EXPECT_TRUE(from[still] == bleed[still].min() || from[still] == bleed[still].max());
            // The trim marks are already there on the side without bleed.
            EXPECT_FALSE(trim_marks && still == Geom::X && from[still] == trim.left());
        }
    }

    // The same bleed on every side, in points. A line beside the trim mark needs more than its own width.
    struct Small { double bleed, width; bool trim_marks; std::size_t lines; };
    for (auto const &small : {Small{0, 0.25, false, 0}, Small{0.004, 0.25, false, 0}, Small{0.01, 2, false, 8},
                              Small{0, 0.25, true, 0}, Small{2, 2, true, 0}, Small{2.01, 2, true, 8}}) {
        SCOPED_TRACE(testing::Message() << small.bleed << " pt, weight " << small.width
                                        << (small.trim_marks ? ", trim marks" : ""));
        auto art = trim;
        art.expandBy(small.bleed * pt);
        TrimMarks::Settings settings{6, small.width, small.trim_marks, false, false, 0, true};
        EXPECT_EQ(TrimMarks::bleed_lines(trim, art, settings).size(), small.lines);
        if (small.lines) continue;
        // Without a line to draw the sheet is what it would be without the option.
        auto const sheet = TrimMarks::sheet(trim, art, settings);
        settings.bleed = false;
        expect_box(sheet, small.trim_marks ? TrimMarks::sheet(trim, art, settings) : art);
    }
}

TEST(PdfTrimMarksTest, BleedMarksClearTheOtherMarksAndFitTheSheet)
{
    namespace TrimMarks = Extension::Internal::PdfBuilder::TrimMarks;
    using Geom::Point;
    double const pt = TrimMarks::PX_PER_PT;
    auto check = [&](Point const &size, double gap, double width, bool trim_marks) {
        SCOPED_TRACE(testing::Message() << size.x() << " by " << size.y() << " pt, offset " << gap << ", weight "
                                        << width << (trim_marks ? ", trim marks" : ""));
        Geom::Rect const trim(Point(-30, 45) * pt, (Point(-30, 45) + size) * pt);
        // A bleed that is different on each side, with none on the left.
        Geom::Rect const art(trim.min() - Point(0, 3) * pt, trim.max() + Point(9, 12) * pt);
        TrimMarks::Settings const settings{gap, width, trim_marks, true, true, 12, true};
        auto const sheet = TrimMarks::sheet(trim, art, settings);
        auto stroke = [&](TrimMarks::Line const &line) {
            Geom::Rect mark(line[0], line[1]);
            bool const across = line[0].y() == line[1].y();
            mark.expandBy(across ? 0.0 : width / 2 * pt, across ? width / 2 * pt : 0.0);
            return mark;
        };
        std::vector<Geom::Rect> taken{art};
        if (trim_marks) {
            for (auto const &line : TrimMarks::lines(trim, art, settings)) taken.push_back(stroke(line));
        }
        // Nothing added from here on may touch what is there already.
        auto add = [&](Geom::Rect const &mark) {
            EXPECT_TRUE(sheet.contains(mark));
            for (auto const &other : taken) EXPECT_FALSE(mark.intersects(other));
            taken.push_back(mark);
        };
        for (auto const &line : TrimMarks::bleed_lines(trim, art, settings)) add(stroke(line));
        for (auto const &center : TrimMarks::targets(trim, art, settings)) {
            Geom::Rect target(center, center);
            target.expandBy(TrimMarks::TARGET_REACH * pt);
            add(target);
        }
        add(TrimMarks::colour_bar(trim, art, settings));
        // The strip of the page information, without the margin around its text.
        auto label = TrimMarks::information_strip(trim, art, settings);
        label.expandBy(-TrimMarks::CLEARANCE * pt);
        add(label);
    };
    for (auto const &size : {Point(300, 200), Point(19, 19), Point(10, 200), Point(200, 10), Point(4, 4), Point(1, 1)}) {
        for (double gap : {0.0, 6.0, 144.0}) {
            for (double width : {0.25, 2.0}) {
                for (bool trim_marks : {false, true}) check(size, gap, width, trim_marks);
            }
        }
    }
}

TEST_F(PdfExportSettingsTest, FreshResolutionIsPrintQualityAndSaved96IsNotMigrated)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    char const *resolution = "/extensions/org.inkscape.output.pdf.capypdf.resolution";
    prefs->remove(resolution);
    Extension::Internal::PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    EXPECT_EQ(PdfExportSettings{}.resolution, 300);
    EXPECT_EQ(PdfExportSettings::load(*out).resolution, 300);
    prefs->setInt(resolution, 96);
    Extension::Internal::PdfOutput::init();
    out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    EXPECT_EQ(PdfExportSettings::load(*out).resolution, 96);
}

TEST_F(PdfExportSettingsTest, InitializationMigratesSavedPdf20BeforeReadingParametersOnlyOnce)
{
    using Extension::Internal::PdfOutput;
    if (!PdfOutput::supports_pdf17()) GTEST_SKIP() << "PDF 1.7 backend unavailable";
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->remove(MIGRATED);
    prefs->setString(VERSION, "PDF-2.0");
    PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    EXPECT_TRUE(prefs->getBool(MIGRATED));
    EXPECT_EQ(prefs->getString(VERSION), "PDF-1.7");
    EXPECT_TRUE(out->get_param_optiongroup_is("PDFversion", "PDF-1.7"));
    out->set_param_optiongroup("PDFversion", "PDF-2.0");
    PdfOutput::init();
    out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    EXPECT_EQ(prefs->getString(VERSION), "PDF-2.0");
    EXPECT_TRUE(out->get_param_optiongroup_is("PDFversion", "PDF-2.0"));
}

TEST_F(PdfExportSettingsTest, InitializationMarksFreshAndPdf17ProfilesBeforeAnExplicitPdf20Choice)
{
    using Extension::Internal::PdfOutput;
    if (!PdfOutput::supports_pdf17()) GTEST_SKIP() << "PDF 1.7 backend unavailable";
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    for (char const *saved : {"", "PDF-1.7"}) {
        SCOPED_TRACE(saved);
        prefs->remove(MIGRATED);
        prefs->remove(VERSION);
        if (*saved) prefs->setString(VERSION, saved);
        PdfOutput::init();
        auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
        ASSERT_TRUE(out);
        EXPECT_TRUE(prefs->getBool(MIGRATED));
        EXPECT_TRUE(out->get_param_optiongroup_is("PDFversion", "PDF-1.7"));
        out->set_param_optiongroup("PDFversion", "PDF-2.0");
        PdfOutput::init();
        out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
        ASSERT_TRUE(out);
        EXPECT_EQ(prefs->getString(VERSION), "PDF-2.0");
        EXPECT_TRUE(out->get_param_optiongroup_is("PDFversion", "PDF-2.0"));
    }
}

TEST_F(PdfExportSettingsTest, BackendWithoutPdf17KeepsPdf20)
{
    auto out = output(false);
    ASSERT_TRUE(out);
    auto settings = PdfExportSettings::load(*out);
    EXPECT_EQ(settings.version, "PDF-2.0");
    EXPECT_TRUE(settings.has_warnings());
    EXPECT_FALSE(out->get_param_optiongroup_contains("PDFversion", "PDF-1.7"));
}

TEST_F(PdfExportSettingsTest, HeadlessPreferencesNeverInvokeTheDialog)
{
    auto out = output();
    ASSERT_TRUE(out);
    EXPECT_TRUE(out->prefs());
    EXPECT_TRUE(out->prefs(true));
    EXPECT_EQ(imp->calls, 0u);
}

TEST_F(PdfExportSettingsTest, ExtensionGuiFlagSuppressesDialogEvenInGuiApplication)
{
    auto out = output();
    ASSERT_TRUE(out);
    INKSCAPE.use_gui(true); // Only the flag: no GTK application or window is created.
    out->set_gui(false);
    EXPECT_TRUE(out->prefs());
    EXPECT_TRUE(out->prefs(true));
    EXPECT_EQ(imp->calls, 0u);
}

TEST_F(PdfExportSettingsTest, HookPreservesCancellationAndSettingsMode)
{
    auto out = output();
    ASSERT_TRUE(out);
    INKSCAPE.use_gui(true);
    EXPECT_FALSE(out->prefs(true));
    EXPECT_EQ(imp->calls, 1u);
    EXPECT_TRUE(imp->settings);
    imp->accepted = true;
    EXPECT_TRUE(out->prefs());
    EXPECT_EQ(imp->calls, 2u);
    EXPECT_FALSE(imp->settings);
}

} // namespace

// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <limits>
#include <vector>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/dialog.h>
#include <gtkmm/init.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/spinbutton.h>

#include "extension/db.h"
#include "extension/implementation/implementation.h"
#include "extension/internal/pdfoutput/pdf-output.h"
#include "extension/internal/pdfoutput/trim-marks.h"
#include "extension/output.h"
#include "extension/system.h"
#include "inkscape.h"
#include "preferences.h"
#include "ui/dialog/export-pdf-dialog.h"
#include "ui/util.h"
#include "util/scope_exit.h"

namespace {
using namespace Inkscape;
using UI::Dialog::PdfExportSettings;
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
    settings.trim_marks = true;
    settings.trim_mark_offset = 12.5;
    settings.trim_mark_weight = 0.4;
    settings.registration_marks = true;
    settings.hyperlinks = false;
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
    EXPECT_EQ(actual.trim_marks, expected.trim_marks);
    EXPECT_DOUBLE_EQ(actual.trim_mark_offset, expected.trim_mark_offset);
    EXPECT_DOUBLE_EQ(actual.trim_mark_weight, expected.trim_mark_weight);
    EXPECT_EQ(actual.registration_marks, expected.registration_marks);
    EXPECT_EQ(actual.hyperlinks, expected.hyperlinks);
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

    Extension::Output *output(bool pdf17 = true)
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
            "<param name='trimMarks' gui-text='Trim marks' type='bool'>false</param>"
            "<param name='trimMarkOffset' gui-text='Offset' type='float' min='0' max='144' precision='2'>6</param>"
            "<param name='trimMarkWeight' gui-text='Weight' type='float' min='0.1' max='2' precision='2'>0.25</param>"
            "<param name='registrationMarks' gui-text='Registration marks' type='bool'>false</param>"
            "<param name='preserveHyperlinks' gui-text='Hyperlinks' type='bool'>true</param>"
            "<param name='blurToBitmap' gui-text='Filters' type='bool'>true</param>"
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
                auto bleed = dynamic_cast<Gtk::CheckButton *>(named("PdfUsePageBleed"));
                auto marks = dynamic_cast<Gtk::CheckButton *>(named("PdfTrimMarks"));
                auto registration = dynamic_cast<Gtk::CheckButton *>(named("PdfRegistrationMarks"));
                auto mode = dynamic_cast<Gtk::ComboBoxText *>(named("PdfTextMode"));
                auto sections = dynamic_cast<Gtk::ListBox *>(named("PdfSections"));
                auto finish = dynamic_cast<Gtk::Button *>(named(save ? "PdfSave" : "PdfCancel"));
                ASSERT_TRUE(reminder && fix && links && bleed && marks && registration && mode && sections && finish);
                // On in the second round too, as the first one was cancelled with it off.
                EXPECT_TRUE(links->get_mapped() && links->get_active());
                EXPECT_TRUE(links->get_use_underline() && links->get_label().find("_") != Glib::ustring::npos);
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
                // Unlike the marks, links are still the user's choice with a LaTeX overlay.
                EXPECT_TRUE(links->get_visible() && links->is_sensitive());
                EXPECT_TRUE(says(_("Do not preserve hyperlinks")));
                mode->set_active_id("embed");
                EXPECT_FALSE(links->get_active());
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
                EXPECT_TRUE(out->get_param_bool("preserveHyperlinks"));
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
                auto marks = dynamic_cast<Gtk::CheckButton *>(named("PdfTrimMarks"));
                auto finish = dynamic_cast<Gtk::Button *>(named(save ? "PdfSave" : "PdfCancel"));
                ASSERT_TRUE(preset && version && resolution && links && marks && finish);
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
                    EXPECT_TRUE(links->get_active());
                    EXPECT_FALSE(marks->get_active());
                    EXPECT_DOUBLE_EQ(offset->get_value(), 6);
                } else {
                    for (bool keep : {false, true}) {
                        links->set_active(keep);
                        EXPECT_EQ(modified(), !keep);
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
                    EXPECT_EQ(preset->get_model()->children().size(), 2u);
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
    EXPECT_TRUE(modified(&PdfExportSettings::registration_marks));
    EXPECT_TRUE(modified(&PdfExportSettings::hyperlinks));
}

TEST_F(PdfExportSettingsTest, PresetCountsMarkSizesOnlyWithTheirMarks)
{
    for (bool trim : {false, true}) {
        for (bool registration : {false, true}) {
            PdfExportSettings preset;
            preset.trim_marks = trim;
            preset.registration_marks = registration;
            auto settings = preset;
            settings.trim_mark_offset = 12.5;
            EXPECT_EQ(settings.is_modified(preset), trim || registration);
            settings = preset;
            settings.trim_mark_weight = 0.4;
            EXPECT_EQ(settings.is_modified(preset), trim);
            // What stepping up and down again can leave behind.
            settings = preset;
            settings.trim_mark_offset += 1e-9;
            settings.trim_mark_weight -= 1e-9;
            EXPECT_FALSE(settings.is_modified(preset));
        }
    }
}

TEST_F(PdfExportSettingsTest, PresetMatchesAFreshWriter)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    for (auto name : {"PDFversion", "textToPath", "strokesToPath", "usePageBleed", "trimMarks", "trimMarkOffset",
                      "trimMarkWeight", "registrationMarks", "preserveHyperlinks", "blurToBitmap", "resolution"}) {
        prefs->remove(std::string("/extensions/org.inkscape.output.pdf.capypdf.") + name);
    }
    Extension::Internal::PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    expect_settings(PdfExportSettings::load(*out), PdfExportSettings::defaults(*out));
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
    for (auto name : {"trimMarks", "trimMarkOffset", "trimMarkWeight", "registrationMarks"}) {
        prefs->remove(std::string("/extensions/org.inkscape.output.pdf.capypdf.") + name);
    }
    Extension::Internal::PdfOutput::init();
    auto out = dynamic_cast<Extension::Output *>(Extension::db.get("org.inkscape.output.pdf.capypdf"));
    ASSERT_TRUE(out);
    EXPECT_FALSE(out->get_param_bool("trimMarks"));
    EXPECT_FALSE(out->get_param_bool("registrationMarks"));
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

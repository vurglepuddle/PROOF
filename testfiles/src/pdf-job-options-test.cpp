// SPDX-License-Identifier: GPL-2.0-or-later
/** @file Headless checks for the literal .joboptions reader, using synthetic data. */
#include <gtest/gtest.h>

#include <string>
#include <variant>
#include <vector>

#include "ui/dialog/pdf-job-options-reader.h"
#include <glib/gstdio.h>
#include <giomm/file.h>
#include <giomm/init.h>
#include <glibmm/fileutils.h>
#include <glibmm/miscutils.h>
#include "util/scope_exit.h"
#include "ui/dialog/pdf-job-options-dialog.h"

namespace JO = Inkscape::UI::Dialog::JobOptions;

TEST(PdfJobOptions, ReadsCommonFieldsAndKeepsPageDeviceSeparate)
{
    auto const file = JO::parse(
        "% Generated preset\r\n\t<< /CompatibilityLevel 1.7 /CompressPages true\n"
        " /ColorImageResolution % /CompressPages false\r\n 300 /EmbedAllFonts false >> setdistillerparams\n"
        "<< /PageSize [612 792] /CompressPages false >> setpagedevice % end");
    ASSERT_TRUE(file);
    JO::Fields const expected{{"CompatibilityLevel", 1.7}, {"CompressPages", true},
                              {"ColorImageResolution", 300.0}, {"EmbedAllFonts", false}};
    EXPECT_EQ(file->common, expected);
    EXPECT_TRUE(file->suite.empty());
    EXPECT_TRUE(file->page_device);
    EXPECT_FALSE(file->other_namespaces);
}

TEST(PdfJobOptions, ReadsBothCommonVersionsAndPreservesSuiteBleedOrder)
{
    for (std::string const version : {"1.0", "2.0"}) {
        SCOPED_TRACE(version);
        auto const file = JO::parse(
            "<< /Namespace [(Adobe)(Common)(" + version + ")] /TrimMarks false\n"
            " /OtherNamespaces [ << /Namespace [(Adobe) (CreativeSuite) (2.0)]\n"
            "  /TrimMarks true /BleedOffset [1.5 2 3.25 4] >> ] >> setdistillerparams");
        ASSERT_TRUE(file);
        JO::Fields const common{{"TrimMarks", false}};
        // Preserve top, left, bottom, right until the settings adapter translates them.
        JO::Fields const suite{{"TrimMarks", true}, {"BleedOffset", std::vector<double>{1.5, 2, 3.25, 4}}};
        EXPECT_EQ(file->common, common);
        EXPECT_EQ(file->suite, suite);
        EXPECT_FALSE(file->page_device);
        EXPECT_FALSE(file->other_namespaces);
    }
}

TEST(PdfJobOptions, SkipsUnrelatedNamespacesWithoutMergingTheirFields)
{
    auto const file = JO::parse(R"ps(
        << /OtherNamespaces [
            << /Namespace [(Elsewhere)(CreativeSuite)(2.0)] /TrimMarks false >>
            << /TrimMarks true /Namespace [(Adobe)(CreativeSuite)(2.0)] >>
            << /Namespace [(Adobe)(Other)(2.0)] /BleedOffset [5 5 5 5] >>
        ] >> setdistillerparams
    )ps");
    ASSERT_TRUE(file);
    EXPECT_TRUE(file->other_namespaces);
    EXPECT_TRUE(file->common.empty());
    JO::Fields const suite{{"TrimMarks", true}};
    EXPECT_EQ(file->suite, suite);
}

TEST(PdfJobOptions, StringsCommentsAndNestedDictionariesCannotSupplySettings)
{
    auto const file = JO::parse(R"ps(
        << /Description <<
             /ENU (A (nested) description with \( and \) and % /TrimMarks true)
             /FRA <2f5472696d4d61726b732074727565>
             /BleedOffset [1 2 3 4]
           >>
           /Label (>> setdistillerparams << /PageSize [1 1] >> setpagedevice)
           % /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] >>]
           /CompressPages false
        >> setdistillerparams
    )ps");
    ASSERT_TRUE(file);
    JO::Fields const expected{{"Description", std::monostate{}}, {"Label", std::monostate{}},
                              {"CompressPages", false}};
    EXPECT_EQ(file->common, expected);
    EXPECT_TRUE(file->suite.empty());
    EXPECT_FALSE(file->page_device);
    EXPECT_FALSE(file->other_namespaces);
}

TEST(PdfJobOptions, RefusesDuplicateFieldsAndSuiteContainers)
{
    for (auto entries : {
             "/TrimMarks false /TrimMarks true",
             "/OtherNamespaces [] /OtherNamespaces []",
             "/OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] /TrimMarks true /TrimMarks true >>]",
             "/OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] /TrimMarks true >>"
             " << /Namespace [(Adobe)(CreativeSuite)(2.0)] /BleedOffset [0 0 0 0] >>]"}) {
        EXPECT_FALSE(JO::parse(std::string("<< ") + entries + " >> setdistillerparams")) << entries;
    }
}

TEST(PdfJobOptions, RefusesUnknownRootsMalformedLiteralsAndExecutableSyntax)
{
    for (auto text : {
             "", "<< /TrimMarks true >>", "<< /Key >> setdistillerparams",
             "<< /Namespace [(Adobe)(Common)(3.0)] >> setdistillerparams",
             "<< /Namespace [(Adobe)(CreativeSuite)(2.0)] >> setdistillerparams",
             "<< /Key [1 2 >> setdistillerparams", "<< /Key (unfinished >> setdistillerparams",
             "<< /Key <gg> >> setdistillerparams", "<< /Key 1 2 add >> setdistillerparams",
             "<< /Key { true } >> setdistillerparams", "<< /Key true >> dup setdistillerparams",
             "<< /Key true >> setdistillerparams dup", "<< >> setdistillerparams << >> setdistillerparams",
             "<< >> setdistillerparams << /PageSize [1 2 add] >> setpagedevice"}) {
        EXPECT_FALSE(JO::parse(text)) << text;
    }
}

TEST(PdfJobOptions, BoundsWholeInputAndNestedValues)
{
    std::string text = "<< /CompressPages true >> setdistillerparams";
    text.resize(1024 * 1024, ' ');
    EXPECT_TRUE(JO::parse(text));
    text += ' ';
    EXPECT_FALSE(JO::parse(text));

    auto const nested = std::string(512, '[') + "1" + std::string(512, ']');
    EXPECT_FALSE(JO::parse("<< /Description << /Unknown " + nested + " >> >> setdistillerparams"));
}

namespace {
constexpr JO::Capabilities complete{true, true, true, true, true, true};

JO::Preview suite(std::string_view entries, Inkscape::UI::Dialog::PdfExportSettings current = {},
                  JO::Capabilities available = complete)
{
    return JO::preview("<< /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] " +
                       std::string(entries) + " >>] >> setdistillerparams", current, available);
}
} // namespace

TEST(PdfJobOptions, ReadsOneLocalSettingsFileAndLeavesItsBytesIntact)
{
    Gio::init();
    auto dir = g_dir_make_tmp("proof-settings-XXXXXX", nullptr);
    ASSERT_TRUE(dir);
    auto const name = Glib::build_filename(dir, "Settings.JOBOPTIONS");
    auto const wrong = Glib::build_filename(dir, "Settings.txt");
    auto cleanup = scope_exit([&] {
        g_unlink(name.c_str());
        g_unlink(wrong.c_str());
        g_rmdir(dir);
        g_free(dir);
    });
    std::string const bytes = "<< /CompressPages false /DoThumbnails true >> setdistillerparams\r\n";
    Glib::file_set_contents(name, bytes);
    Glib::file_set_contents(wrong, bytes);
    auto file = Gio::File::create_for_path(name);
    auto const got = JO::read_file(*file, {}, complete);
    ASSERT_TRUE(got.can_apply()) << got.error;
    EXPECT_TRUE(got.settings.thumbnails);
    EXPECT_FALSE(got.settings.compress_content);
    EXPECT_EQ(Glib::file_get_contents(name), bytes);
    EXPECT_FALSE(JO::read_file(*Gio::File::create_for_path(wrong), {}, complete).can_apply());
    Glib::file_set_contents(name, std::string(1024 * 1024 + 1, ' '));
    auto const large = JO::read_file(*file, {}, complete);
    EXPECT_FALSE(large.can_apply());
    EXPECT_FALSE(large.error.empty());
}

TEST(PdfJobOptions, DraftCopiesOnlyExplicitSettings)
{
    Inkscape::UI::Dialog::PdfExportSettings current;
    current.text = "paths";
    current.strokes = true;
    current.rgb_prediction = true;
    current.resolution = 175;
    auto result = JO::preview(R"ps(
        << /CompatibilityLevel 2.0 /CompressPages false /Optimize true /DoThumbnails true
           /NeverEmbed [true /Unused] /Description (Some description)
           /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)]
             /AddCropMarks true /AddRegMarks true /AddColorBars true /AddPageInfo true
             /MarksOffset 6 /MarksWeight .25 /IncludeHyperlinks false /IncludeLayers false
             /UseDocumentBleed false /BleedOffset [3 6 9 12]
             /PreserveEditing true /ConvertColors /ConvertToCMYK
           >>]
        >> setdistillerparams
    )ps", current, complete);
    ASSERT_TRUE(result.can_apply()) << result.error;
    auto const &s = result.settings;
    EXPECT_EQ(s.version, "PDF-2.0");
    EXPECT_TRUE(s.fast_web_view && s.thumbnails && !s.compress_content);
    EXPECT_TRUE(s.trim_marks && s.registration_marks && s.colour_bar && s.page_information);
    EXPECT_FALSE(s.hyperlinks || s.layers || s.page_bleed);
    EXPECT_EQ(s.custom_bleed, (std::array<double, 4>{3, 12, 9, 6}));
    EXPECT_EQ(s.trim_mark_offset, 6);
    EXPECT_EQ(s.trim_mark_weight, .25);
    EXPECT_EQ(s.resolution, 175);
    EXPECT_TRUE(s.strokes && s.rgb_prediction);
    EXPECT_EQ(s.text, "paths");
    EXPECT_EQ(result.skipped, 4u);
    EXPECT_EQ(result.choices.size(), 13u);
    EXPECT_TRUE(current.hyperlinks && current.layers && current.page_bleed && !current.trim_marks);
}

TEST(PdfJobOptions, ExplicitDocumentBleedWinsAndMissingSidesStayUnchanged)
{
    Inkscape::UI::Dialog::PdfExportSettings current;
    current.page_bleed = false;
    current.custom_bleed = {12, 15, 18, 21};
    auto document = suite("/UseDocumentBleed true /BleedOffset [1 2 3 4]", current);
    ASSERT_TRUE(document.can_apply());
    EXPECT_TRUE(document.settings.page_bleed);
    EXPECT_EQ(document.settings.custom_bleed, current.custom_bleed);
    EXPECT_EQ(document.skipped, 1u);
    auto missing = suite("/UseDocumentBleed false", current);
    EXPECT_FALSE(missing.can_apply());
    EXPECT_FALSE(missing.warnings.empty());
    EXPECT_EQ(missing.settings.custom_bleed, current.custom_bleed);
    auto sides = suite("/BleedOffset [0 0 0 0] /MarksWeight 0.125", current);
    ASSERT_TRUE(sides.can_apply());
    EXPECT_TRUE(sides.settings.trim_only());
    EXPECT_DOUBLE_EQ(sides.settings.trim_mark_weight, 0.13);
    EXPECT_FALSE(sides.warnings.empty());
}

TEST(PdfJobOptions, UnsupportedValuesDoNotReconfigureTheWriter)
{
    auto result = JO::preview(R"ps(<< /CompatibilityLevel 1.4 /DoThumbnails true /Optimize true
        /CompressPages false /PDFX1aCheck true /OtherNamespaces [
          << /Namespace [(Adobe)(CreativeSuite)(2.0)] /AddPageInfo true /AddColorBars true
             /AddCropMarks true /IncludeProfiles true >>
          << /Namespace [(Adobe)(CreativeSuite)(2.0)(Other)] /AddRegMarks true >>
        ] >> setdistillerparams << /PageSize [500 600] >> setpagedevice)ps", {}, {});
    ASSERT_TRUE(result.can_apply()) << result.error;
    EXPECT_EQ(result.choices.size(), 1u);
    EXPECT_EQ(result.skipped, 8u);
    EXPECT_TRUE(result.settings.trim_marks);
    EXPECT_FALSE(result.settings.thumbnails || result.settings.fast_web_view || result.settings.colour_bar ||
                 result.settings.page_information || result.settings.registration_marks);
    EXPECT_TRUE(result.settings.compress_content);
    EXPECT_EQ(result.settings.version, "PDF-1.7");
    EXPECT_FALSE(result.warnings.empty());
    EXPECT_FALSE(JO::preview("<< /CompatibilityLevel 1.7 /Optimize true >> setdistillerparams", {}, {}).can_apply());
}

TEST(PdfJobOptions, MissingOptionsHonourWhatTheWriterDoesWithoutThem)
{
    Inkscape::UI::Dialog::PdfExportSettings current;
    current.fast_web_view = true; // Saved while the helper was there. Without it this stops the export.
    auto met = JO::preview(R"ps(<< /CompressPages true /DoThumbnails false /Optimize false
        /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] /AddColorBars false /AddPageInfo false >>]
        >> setdistillerparams)ps", current, {});
    ASSERT_TRUE(met.can_apply()) << met.error;
    EXPECT_FALSE(met.settings.fast_web_view);
    EXPECT_TRUE(met.settings.compress_content);
    EXPECT_FALSE(met.settings.thumbnails || met.settings.colour_bar || met.settings.page_information);
    EXPECT_EQ(met.choices.size(), 5u);
    EXPECT_EQ(met.skipped, 0u);
    EXPECT_TRUE(met.warnings.empty());
    // The opposite of each still can't be had here.
    for (auto entry : {"/CompressPages false", "/DoThumbnails true", "/Optimize true"}) {
        auto result = JO::preview(std::string("<< ") + entry + " >> setdistillerparams", current, {});
        EXPECT_FALSE(result.can_apply()) << entry;
        EXPECT_EQ(result.warnings.size(), 1u) << entry;
        EXPECT_EQ(result.skipped, 1u) << entry;
        EXPECT_TRUE(result.settings.compress_content && result.settings.fast_web_view) << entry;
        EXPECT_FALSE(result.settings.thumbnails) << entry;
    }
}

TEST(PdfJobOptions, RequestedBleedMarksAreReportedAsLeftOut)
{
    auto result = suite("/AddCropMarks true /AddBleedMarks true");
    ASSERT_TRUE(result.can_apply()) << result.error;
    EXPECT_TRUE(result.settings.trim_marks);
    EXPECT_EQ(result.choices.size(), 1u);
    EXPECT_EQ(result.skipped, 1u);
    EXPECT_EQ(result.warnings.size(), 1u);
    EXPECT_TRUE(suite("/AddCropMarks true /AddBleedMarks false").warnings.empty());
    EXPECT_FALSE(suite("/AddBleedMarks true").can_apply());
}

TEST(PdfJobOptions, BadValueDiscardsTheWholeDraft)
{
    for (auto bad : {"/MarksOffset -2", "/MarksWeight 8", "/AddRegMarks (true)",
                     "/BleedOffset [1 2 3]", "/BleedOffset [1 2 3 433]", "/BleedOffset [1 (2) 3 4]",
                     "/UseDocumentBleed 0", "/MarksOffset 9999"}) {
        auto result = suite(std::string("/AddCropMarks true ") + bad);
        EXPECT_FALSE(result.can_apply()) << bad;
        EXPECT_FALSE(result.error.empty()) << bad;
        EXPECT_FALSE(result.settings.trim_marks) << bad;
        EXPECT_TRUE(result.choices.empty()) << bad;
    }
    EXPECT_FALSE(JO::preview("<< /DoThumbnails 1 >> setdistillerparams", {}, complete).can_apply());
    EXPECT_FALSE(JO::preview("<< /Description (preset) >> setdistillerparams", {}, complete).can_apply());
}

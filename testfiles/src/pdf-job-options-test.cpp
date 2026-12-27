// SPDX-License-Identifier: GPL-2.0-or-later
/** @file Headless checks for the literal .joboptions reader, using synthetic data. */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <utility>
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
constexpr JO::Capabilities complete{true, true, true, true, true, true, true};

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
        /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] /AddColorBars false /AddPageInfo false
          /AddBleedMarks false >>]
        >> setdistillerparams)ps", current, {});
    ASSERT_TRUE(met.can_apply()) << met.error;
    EXPECT_FALSE(met.settings.fast_web_view);
    EXPECT_TRUE(met.settings.compress_content);
    EXPECT_FALSE(met.settings.thumbnails || met.settings.colour_bar || met.settings.page_information ||
                 met.settings.bleed_marks);
    EXPECT_EQ(met.choices.size(), 6u);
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

TEST(PdfJobOptions, ColorSamplingNeedsADirectLiteralName)
{
    using Mode = JO::DownsampleType;
    for (auto [token, wanted] : {std::pair{"/Bicubic", Mode::Bicubic}, {"/None", Mode::None},
                                 {"/Subsample", Mode::Subsample}, {"/Average", Mode::Average},
                                 {"/BICUBIC", Mode::Other}}) {
        auto file = JO::parse(std::string("<< /ColorImageDownsampleType ") + token + " >> setdistillerparams");
        ASSERT_TRUE(file) << token;
        EXPECT_EQ(file->common.at("ColorImageDownsampleType"), JO::Value(wanted)) << token;
    }
    auto file = JO::parse(R"ps(<< /Description << /ColorImageDownsampleType /Bicubic >>
        /OtherNamespaces [<< /Namespace [(Adobe)(CreativeSuite)(2.0)] /ColorImageDownsampleType /Bicubic >>]
        >> setdistillerparams)ps");
    ASSERT_TRUE(file);
    EXPECT_FALSE(file->common.contains("ColorImageDownsampleType"));
    EXPECT_EQ(file->suite.at("ColorImageDownsampleType"), JO::Value{});
    for (auto bad : {"Bicubic", "{ /Bicubic }", "/Bicubic /ColorImageDownsampleType /None"}) {
        EXPECT_FALSE(JO::parse(std::string("<< /ColorImageDownsampleType ") + bad + " >> setdistillerparams"));
    }
}

namespace {
std::string color_sampling(std::string method, std::string resolution, std::string ratio)
{
    return "<< /DownsampleColorImages true /ColorImageDownsampleType /" + method +
           " /ColorImageResolution " + resolution + " /ColorImageDownsampleThreshold " + ratio +
           " >> setdistillerparams";
}
} // namespace

TEST(PdfJobOptions, ColorSamplingMatchesOnlyReviewedRgbSizes)
{
    Inkscape::UI::Dialog::PdfExportSettings current;
    current.rgb_prediction = true;
    current.resolution = 175; // Rasterized effects are a different setting.
    for (auto [size, threshold] : {std::pair{"96", "144"}, {"150", "225"}, {"300", "450"}}) {
        auto result = JO::preview(color_sampling("Bicubic", size, "1.500"), current, complete);
        ASSERT_TRUE(result.can_apply()) << result.error;
        EXPECT_EQ(result.settings.downsample_rgb, size);
        EXPECT_EQ(result.settings.resolution, 175);
        EXPECT_TRUE(result.settings.rgb_prediction);
        ASSERT_EQ(result.choices.size(), 1u);
        EXPECT_NE(result.choices.front().raw().find(size), std::string::npos);
        EXPECT_NE(result.choices.front().raw().find(threshold), std::string::npos);
        EXPECT_FALSE(result.warnings.empty());
        EXPECT_EQ(result.skipped, 0u);
        EXPECT_EQ(current.downsample_rgb, "off");
    }
}

TEST(PdfJobOptions, ColorSamplingOffClearsASavedReduction)
{
    Inkscape::UI::Dialog::PdfExportSettings current;
    current.downsample_rgb = "96";
    for (auto fields : {"/DownsampleColorImages false", "/ColorImageDownsampleType /None",
                        "/DownsampleColorImages true /ColorImageDownsampleType /None"}) {
        auto off = JO::preview(std::string("<< ") + fields + " >> setdistillerparams", current, complete);
        ASSERT_TRUE(off.can_apply());
        EXPECT_EQ(off.settings.downsample_rgb, "off");
        EXPECT_EQ(off.skipped, 0u);
    }
    auto off = JO::preview(R"ps(<< /DownsampleColorImages false /ColorImageResolution 300
        /ColorImageDownsampleType /Bicubic /ColorImageDownsampleThreshold 1.5 >> setdistillerparams)ps", current, {});
    EXPECT_TRUE(off.can_apply());
    EXPECT_EQ(off.settings.downsample_rgb, "off");
    EXPECT_EQ(off.skipped, 3u);
}

TEST(PdfJobOptions, UnsupportedSamplingLeavesTheDraftAlone)
{
    Inkscape::UI::Dialog::PdfExportSettings current;
    current.downsample_rgb = "300";
    auto const valid = color_sampling("Bicubic", "96", "1.5");
    auto unchanged = [&](std::string const &data, JO::Capabilities capabilities = complete) {
        auto draft = JO::preview(data, current, capabilities);
        EXPECT_TRUE(draft.error.empty()) << data;
        EXPECT_FALSE(draft.can_apply()) << data;
        EXPECT_GT(draft.skipped, 0u) << data;
        EXPECT_FALSE(draft.warnings.empty()) << data;
        EXPECT_EQ(draft.settings.downsample_rgb, "300") << data;
    };
    unchanged("<< /ColorImageResolution 96 >> setdistillerparams");
    unchanged("<< /DownsampleColorImages true /ColorImageResolution 96 /ColorImageDownsampleType /Bicubic "
              ">> setdistillerparams");
    for (auto mode : {"Average", "Subsample", "BICUBIC"}) unchanged(color_sampling(mode, "96", "1.5"));
    unchanged(color_sampling("Bicubic", "72", "1.5"));
    unchanged(color_sampling("Bicubic", "96", "1.6"));
    unchanged(valid, {});
    current.text = "LaTeX";
    unchanged(valid);
    auto other = JO::preview("<< /DoThumbnails true /DownsampleColorImages true >> setdistillerparams",
                             current, complete);
    ASSERT_TRUE(other.can_apply());
    EXPECT_TRUE(other.settings.thumbnails);
    EXPECT_EQ(other.skipped, 1u);
    EXPECT_EQ(other.settings.downsample_rgb, "300");
}

TEST(PdfJobOptions, MissingOrPartialSamplingWarnsWithTheActiveSizeAndThreshold)
{
    auto const mentions = [](JO::Preview const &draft, std::string const &number) {
        return std::ranges::any_of(draft.warnings, [&](auto const &warning) {
            return warning.raw().find(number) != std::string::npos;
        });
    };
    // The size a file asks for in vain. It must not be mistaken for the one that stays active.
    auto const partial = [](std::string const &wanted) {
        return "<< /DoThumbnails true /ColorImageResolution " + wanted + " >> setdistillerparams";
    };
    auto const unsupported = [](std::string const &wanted) {
        return "<< /DoThumbnails true /DownsampleColorImages true /ColorImageDownsampleType /Average "
               "/ColorImageResolution " + wanted + " /ColorImageDownsampleThreshold 1.5 >> setdistillerparams";
    };
    std::string const missing = "<< /DoThumbnails true >> setdistillerparams";

    Inkscape::UI::Dialog::PdfExportSettings current;
    for (auto const &[size, above, wanted] : {std::array{"96", "144", "300"}, std::array{"150", "225", "300"},
                                              std::array{"300", "450", "96"}}) {
        current.downsample_rgb = size;
        for (auto const &[data, skipped] : {std::pair{missing, 0u}, std::pair{partial(wanted), 1u},
                                            std::pair{unsupported(wanted), 4u}}) {
            SCOPED_TRACE(std::string(size) + ": " + data);
            auto const draft = JO::preview(data, current, complete);
            ASSERT_TRUE(draft.can_apply()) << draft.error;
            EXPECT_EQ(draft.settings.downsample_rgb, size);
            EXPECT_TRUE(draft.settings.thumbnails);
            EXPECT_EQ(draft.choices.size(), 1u);
            EXPECT_EQ(draft.skipped, skipped);
            EXPECT_EQ(draft.warnings.size(), 1u);
            EXPECT_TRUE(mentions(draft, size) && mentions(draft, above));
            EXPECT_FALSE(mentions(draft, wanted));
        }
    }

    // Nothing is reduced in these cases, so there is no size to warn about, and the saved one is kept.
    auto bare = complete;
    bare.downsample_rgb = false;
    struct Inactive { char const *size, *text; JO::Capabilities available; std::size_t others; };
    for (auto const &[size, text, available, others] : {
             Inactive{"off", "embed", complete, 0}, Inactive{"96", "embed", bare, 0},
             Inactive{"72", "embed", complete, 0}, Inactive{"96", "LaTeX", complete, 1}}) {
        SCOPED_TRACE(std::string(size) + " " + text);
        current.downsample_rgb = size;
        current.text = text;
        auto const absent = JO::preview(missing, current, available);
        EXPECT_EQ(absent.warnings.size(), others);
        EXPECT_EQ(absent.settings.downsample_rgb, size);
        for (auto const &data : {partial("300"), unsupported("300")}) {
            auto const draft = JO::preview(data, current, available);
            EXPECT_EQ(draft.warnings.size(), others + 1) << data;
            for (auto number : {"72", "96", "144"}) EXPECT_FALSE(mentions(draft, number)) << data;
            EXPECT_EQ(draft.settings.downsample_rgb, size) << data;
        }
    }

    // A file that sets the reduction itself leaves nothing of the old one to report.
    current.text = "embed";
    current.downsample_rgb = "96";
    auto const replaced = JO::preview(color_sampling("Bicubic", "300", "1.5"), current, complete);
    EXPECT_EQ(replaced.settings.downsample_rgb, "300");
    EXPECT_FALSE(mentions(replaced, "96") || mentions(replaced, "144"));
    auto const off = JO::preview("<< /DownsampleColorImages false >> setdistillerparams", current, complete);
    EXPECT_EQ(off.settings.downsample_rgb, "off");
    EXPECT_TRUE(off.warnings.empty());
    auto const rejected = JO::preview("<< /DoThumbnails 1 >> setdistillerparams", current, complete);
    EXPECT_FALSE(rejected.error.empty());
    EXPECT_TRUE(rejected.warnings.empty());
}

TEST(PdfJobOptions, InvalidSamplingRejectsTheEntireDraft)
{
    for (auto bad : {"/DownsampleColorImages 1", "/ColorImageDownsampleType (Bicubic)",
                     "/ColorImageDownsampleType [/Bicubic]", "/ColorImageResolution 0",
                     "/ColorImageResolution 2401", "/ColorImageResolution 150.1", "/ColorImageResolution true",
                     "/ColorImageDownsampleThreshold (1.5)", "/ColorImageDownsampleThreshold 0.9",
                     "/ColorImageDownsampleThreshold 10.1"}) {
        auto draft = JO::preview(std::string("<< /CompatibilityLevel 2.0 ") + bad + " >> setdistillerparams",
                                 {}, complete);
        EXPECT_FALSE(draft.can_apply()) << bad;
        EXPECT_FALSE(draft.error.empty()) << bad;
        EXPECT_TRUE(draft.choices.empty()) << bad;
        EXPECT_EQ(draft.settings.version, "PDF-1.7") << bad;
    }
}

TEST(PdfJobOptions, RequestedBleedMarksAreReportedAsLeftOut)
{
    // An older writer has no option for them.
    ASSERT_FALSE(complete.bleed_marks);
    auto result = suite("/AddCropMarks true /AddBleedMarks true");
    ASSERT_TRUE(result.can_apply()) << result.error;
    EXPECT_TRUE(result.settings.trim_marks);
    EXPECT_FALSE(result.settings.bleed_marks);
    EXPECT_EQ(result.choices.size(), 1u);
    EXPECT_EQ(result.skipped, 1u);
    EXPECT_EQ(result.warnings.size(), 1u);
    EXPECT_TRUE(suite("/AddCropMarks true /AddBleedMarks false").warnings.empty());
    EXPECT_FALSE(suite("/AddBleedMarks true").can_apply());
}

TEST(PdfJobOptions, BleedMarksAreCopiedWhereTheWriterHasThem)
{
    auto available = complete;
    available.bleed_marks = true;
    for (bool wanted : {true, false}) {
        SCOPED_TRACE(wanted);
        Inkscape::UI::Dialog::PdfExportSettings current;
        current.bleed_marks = !wanted;
        auto const result = suite(wanted ? "/AddBleedMarks true" : "/AddBleedMarks false", current, available);
        ASSERT_TRUE(result.can_apply()) << result.error;
        EXPECT_EQ(result.settings.bleed_marks, wanted);
        EXPECT_FALSE(result.settings.trim_marks);
        EXPECT_EQ(result.choices.size(), 1u);
        EXPECT_EQ(result.skipped, 0u);
        EXPECT_TRUE(result.warnings.empty());
        // Neither trim marks nor the same key among the Common settings ask for them.
        EXPECT_EQ(suite("/AddCropMarks true", current, available).settings.bleed_marks, !wanted);
        auto const common = JO::preview("<< /DoThumbnails true /AddBleedMarks true >> setdistillerparams", current,
                                        available);
        EXPECT_EQ(common.settings.bleed_marks, !wanted);
        EXPECT_EQ(common.skipped, 1u);
    }
}

namespace {
JO::Preview direct(std::string const &entries)
{
    return JO::preview("<< " + entries + " >> setdistillerparams", {}, complete);
}
} // namespace

TEST(PdfJobOptions, WarnsAboutActiveJpegWithoutCopyingQuality)
{
    auto capabilities = complete;
    capabilities.jpeg_rgb = true;
    Inkscape::UI::Dialog::PdfExportSettings current;
    constexpr auto data = "<< /DoThumbnails true /ColorImageDict << /QFactor 0.1 >> >> setdistillerparams";
    EXPECT_TRUE(JO::preview(data, current, capabilities).warnings.empty());
    current.jpeg_rgb = "80";
    auto const result = JO::preview(data, current, capabilities);
    ASSERT_TRUE(result.can_apply());
    EXPECT_EQ(result.settings.jpeg_rgb, "80");
    ASSERT_EQ(result.warnings.size(), 1u);
    EXPECT_NE(result.warnings.front().raw().find("80"), std::string::npos);
    EXPECT_TRUE(JO::preview(data, current, complete).warnings.empty());
    current.text = "LaTeX";
    for (auto const &warning : JO::preview(data, current, capabilities).warnings) {
        EXPECT_EQ(warning.raw().find("80"), std::string::npos);
    }
}

TEST(PdfJobOptions, PressRequestsWarnOncePerGroup)
{
    auto const disabled = direct("/DoThumbnails true /PDFX1aCheck true /PDFX3Check true /CheckCompliance [/None]");
    ASSERT_TRUE(disabled.can_apply());
    EXPECT_EQ(disabled.skipped, 3u);
    EXPECT_TRUE(disabled.warnings.empty());
    struct Group { char const *term; std::vector<char const *> entries; };
    for (auto const &[term, entries] : {
             Group{"PDF/X", {"/PDFX1aCheck true", "/PDFX3Check true", "/CheckCompliance [/PDFX1a:2001]",
                             "/CheckCompliance [ /None % list\n /PDFA1B:2005 ]"}},
             Group{"output profile", {"/ColorConversionStrategy /CMYK", "/ColorSettingsFile (Synthetic)",
                                      "/PDFXOutputIntentProfile (Synthetic \\050v2\\051)",
                                      "/PDFXOutputConditionIdentifier (Synthetic)"}},
             Group{"subsetting", {"/EmbedAllFonts true", "/EmbedAllFonts false", "/SubsetFonts true",
                                  "/SubsetFonts false", "/MaxSubsetPct 35", "/AlwaysEmbed [true /Synthetic]",
                                  "/NeverEmbed [true /Synthetic]"}}}) {
        for (auto entry : entries) {
            SCOPED_TRACE(entry);
            auto const draft = direct(std::string("/DoThumbnails true ") + entry);
            ASSERT_TRUE(draft.can_apply()) << draft.error;
            EXPECT_EQ(draft.choices.size(), 1u);
            EXPECT_EQ(draft.skipped, 1u);
            ASSERT_EQ(draft.warnings.size(), 1u);
            EXPECT_NE(draft.warnings.front().raw().find(term), std::string::npos);

            // A file with nothing else to copy still says what it asked for.
            auto const alone = direct(entry);
            EXPECT_TRUE(alone.error.empty() && !alone.can_apply());
            EXPECT_TRUE(alone.warnings == draft.warnings);
        }
    }

    auto const all = direct("/Namespace [(Adobe)(Common)(1.0)] /DoThumbnails true /PDFX1aCheck true "
                            "/CheckCompliance [/PDFX1a:2001] /ColorConversionStrategy /CMYK "
                            "/PDFXOutputIntentProfile (Synthetic <b>press</b>) /EmbedAllFonts true /SubsetFonts false "
                            "/NeverEmbed [true /Synthetic]");
    ASSERT_TRUE(all.can_apply()) << all.error;
    EXPECT_EQ(all.choices.size(), 1u);
    EXPECT_EQ(all.skipped, 7u);
    EXPECT_EQ(all.warnings.size(), 3u);
    for (auto const &warning : all.warnings) {
        for (auto detail : {"Synthetic", "2001", "CMYK"}) {
            EXPECT_EQ(warning.raw().find(detail), std::string::npos) << warning;
        }
    }
    EXPECT_EQ(all.settings.version, "PDF-1.7");
    EXPECT_EQ(all.settings.text, "embed");
    // A rejected file reports only its error.
    EXPECT_TRUE(direct("/PDFX1aCheck true /EmbedAllFonts true /DoThumbnails 1").warnings.empty());
}

TEST(PdfJobOptions, UnusedAndLookalikePressSettingsAskForNothing)
{
    for (auto entry : {
             "/PDFX1aCheck false", "/PDFX3Check false", "/CheckCompliance [/None]", "/CheckCompliance []",
             "/ColorConversionStrategy /LeaveColorUnchanged", "/ColorConversionStrategy /None",
             "/ColorSettingsFile ()", "/ColorSettingsFile (None)", "/PDFXOutputIntentProfile ()",
             "/PDFXOutputIntentProfile (None)", "/PDFXOutputConditionIdentifier ()",
             "/AlwaysEmbed [true]", "/NeverEmbed [true]",
             // Other types
             "/PDFX1aCheck (true)", "/PDFX3Check 1", "/CheckCompliance (PDFX1a:2001)",
             "/CheckCompliance [(PDFX1a:2001) [/PDFX1a:2001]]", "/ColorConversionStrategy (CMYK)",
             "/PDFXOutputIntentProfile /Synthetic", "/EmbedAllFonts (true)", "/NeverEmbed [true (Synthetic)]",
             // Other keys and places
             "/PDFX1ACheck true", "/PDFXCompliantPDFOnly true", "/CalCMYKProfile (Synthetic)",
             "/Description (/PDFX1aCheck true /CheckCompliance [/PDFX1a:2001])",
             "/Description << /PDFX1aCheck true /ColorConversionStrategy /CMYK /EmbedAllFonts true >>",
             "/Description null % /PDFX1aCheck true"}) {
        SCOPED_TRACE(entry);
        auto const draft = direct(std::string("/DoThumbnails true ") + entry + "\n");
        ASSERT_TRUE(draft.can_apply()) << draft.error;
        EXPECT_EQ(draft.skipped, 1u);
        EXPECT_TRUE(draft.warnings.empty());
    }

    std::string const requests = "/PDFX1aCheck true /CheckCompliance [/PDFX1a:2001] /ColorConversionStrategy /CMYK "
                                 "/PDFXOutputIntentProfile (Synthetic) /EmbedAllFonts true ";
    EXPECT_TRUE(suite(requests).warnings.empty());
    // Only the existing note about page device and other application settings.
    EXPECT_EQ(direct("/OtherNamespaces [<< /Namespace [(Adobe)(Other)(1.0)] " + requests + ">>]").warnings.size(), 1u);
    EXPECT_EQ(JO::preview("<< >> setdistillerparams << " + requests + ">> setpagedevice", {}, complete).warnings.size(),
              1u);
}

TEST(PdfJobOptions, PressRequestsKeepTheReadersLimits)
{
    auto const file = JO::parse(R"ps(<< /CheckCompliance [/PDFX3:2002] /ColorConversionStrategy /LeaveColorUnchanged
        /PDFXOutputIntentProfile (A (nested\) \101) name) /AlwaysEmbed [true [1 << /Key /Name >>]]
        >> setdistillerparams)ps");
    ASSERT_TRUE(file);
    JO::Fields const expected{{"CheckCompliance", JO::Request{}}, {"ColorConversionStrategy", std::monostate{}},
                              {"PDFXOutputIntentProfile", JO::Request{}}, {"AlwaysEmbed", std::monostate{}}};
    EXPECT_EQ(file->common, expected);
    for (auto bad : {"/CheckCompliance [/PDFX1a:2001", "/CheckCompliance [{ /None }]", "/CheckCompliance [/ None]",
                     "/CheckCompliance [/None] /CheckCompliance [/None]", "/ColorConversionStrategy CMYK",
                     "/PDFXOutputIntentProfile (open", "/ColorSettingsFile (None) pop"}) {
        EXPECT_FALSE(JO::parse(std::string("<< ") + bad + " >> setdistillerparams")) << bad;
    }
    auto const nested = std::string(64, '[') + "1" + std::string(64, ']');
    EXPECT_FALSE(JO::parse("<< /NeverEmbed " + nested + " >> setdistillerparams"));
}

TEST(PdfJobOptions, BadValueDiscardsTheWholeDraft)
{
    for (auto bad : {"/MarksOffset -2", "/MarksWeight 8", "/AddRegMarks (true)", "/AddBleedMarks (true)",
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

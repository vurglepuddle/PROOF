// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Unit tests for color objects.
 *
 * Copyright (C) 2023 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <glib/gstdio.h>
#include <glibmm/miscutils.h>

#include "colors/cms/profile.h"
#include "colors/cms/screen-proof.h"
#include "colors/cms/system.h"
#include "preferences.h"
#include "ui/widget/canvas/screen-proof-status.h"
#include "util/scope_exit.h"

#if LCMS_VERSION == 2190 && __has_include(<lcms2_plugin.h>)
#include "gradient-q1.h"
#endif

static std::string icc_dir = INKSCAPE_TESTS_DIR "/data/colors/";
static std::string grb_profile = INKSCAPE_TESTS_DIR "/data/colors/SwappedRedAndGreen.icc";
static std::string display_profile = INKSCAPE_TESTS_DIR "/data/colors/display.icc";

using namespace Inkscape::Colors;
using namespace Inkscape::Colors::CMS;

namespace {

TEST(GradientQ1, BundledSrgbToCmyk)
{
    auto const flag = std::getenv("INKSCAPE_TEST_GRADIENT_Q1");
    if (!flag || std::string_view(flag) != "1") GTEST_SKIP() << "Set INKSCAPE_TEST_GRADIENT_Q1=1";
#if LCMS_VERSION == 2190 && __has_include(<lcms2_plugin.h>)
    if (cmsGetEncodedCMMversion() != 2190) GTEST_SKIP() << "This probe requires LittleCMS 2.19";
    Inkscape::GradientQ1Probe::measure(icc_dir + "default_cmyk.icc");
#else
    GTEST_SKIP() << "Requires LittleCMS 2.19 headers including lcms2_plugin.h";
#endif
}

// ================= CMS::System ================= //

class ColorCmsSystem : public ::testing::Test
{
protected:
    void SetUp() override
    {
        cms = &CMS::System::get();
        cms->clearDirectoryPaths();
        cms->addDirectoryPath(icc_dir, false);
        cms->refreshProfiles();

        Inkscape::Preferences *prefs = Inkscape::Preferences::get();
        prefs->setString("/options/displayprofile/uri", display_profile);
        prefs->setBool("/options/displayprofile/enabled", true);
    }
    void TearDown() override {}
    Inkscape::Colors::CMS::System *cms = nullptr;
};

TEST_F(ColorCmsSystem, getDirectoryPaths)
{
    ASSERT_EQ(cms->getDirectoryPaths().size(), 1);
    ASSERT_EQ(cms->getDirectoryPaths()[0].first, icc_dir);
}

TEST_F(ColorCmsSystem, addDirectoryPath)
{
    cms->clearDirectoryPaths();
    cms->addDirectoryPath("nope", false);
    cms->addDirectoryPath("yep", true);
    ASSERT_EQ(cms->getDirectoryPaths().size(), 2);
    ASSERT_EQ(cms->getDirectoryPaths()[0].first, "nope");
    ASSERT_EQ(cms->getDirectoryPaths()[1].first, "yep");
}

TEST_F(ColorCmsSystem, clearDirectoryPaths)
{
    cms->clearDirectoryPaths();
    ASSERT_GE(cms->getDirectoryPaths().size(), 2);
}

TEST_F(ColorCmsSystem, getProfiles)
{
    auto profiles = cms->getProfiles();
    ASSERT_EQ(profiles.size(), 3);

    ASSERT_EQ(profiles[0]->getName(), "Artifex CMYK SWOP Profile");
    ASSERT_EQ(profiles[1]->getName(), "C.icc");
    ASSERT_EQ(profiles[2]->getName(), "Swapped Red and Green");
}

TEST_F(ColorCmsSystem, getProfileByName)
{
    auto profile = cms->getProfile("Swapped Red and Green");
    ASSERT_TRUE(profile);
    ASSERT_EQ(profile->getPath(), grb_profile);
}

TEST_F(ColorCmsSystem, getProfileByID)
{
    auto profile = cms->getProfile("f9eda5a42a222a28f0adb82a938eeb0e");
    ASSERT_TRUE(profile);
    ASSERT_EQ(profile->getName(), "Swapped Red and Green");
}

TEST_F(ColorCmsSystem, getProfileByPath)
{
    auto profile = cms->getProfile(grb_profile);
    ASSERT_TRUE(profile);
    ASSERT_EQ(profile->getId(), "f9eda5a42a222a28f0adb82a938eeb0e");
}

TEST_F(ColorCmsSystem, getDisplayProfiles)
{
    auto profiles = cms->getDisplayProfiles();
    ASSERT_EQ(profiles.size(), 1);
    ASSERT_EQ(profiles[0]->getName(), "C.icc");
}

TEST_F(ColorCmsSystem, getDisplayProfile)
{
    bool updated = false;
    auto profile = cms->getDisplayProfile(updated);
    ASSERT_TRUE(updated);
    ASSERT_TRUE(profile);
    ASSERT_EQ(profile->getName(), "C.icc");
}

TEST_F(ColorCmsSystem, getOutputProfiles)
{
    auto profiles = cms->getOutputProfiles();
    ASSERT_EQ(profiles.size(), 1);
    ASSERT_EQ(profiles[0]->getName(), "Artifex CMYK SWOP Profile");
}

TEST_F(ColorCmsSystem, ScreenProofRequiresTheChosenProfiles)
{
    auto prefs = Inkscape::Preferences::get();
    auto reset = prefs->temporaryPreferences();
    auto const press = icc_dir + "default_cmyk.icc";
    prefs->setBool("/options/displayprofile/use_user_profile", false);
    prefs->setBool("/options/softproof/enable", false);
    prefs->setBool("/options/softproof/gamutwarn", false);
    prefs->setString("/options/softproof/uri", press);
    EXPECT_FALSE(ScreenProof::create(true)); // Selecting a profile alone has no effect.
    prefs->setBool("/options/softproof/enable", true);
    EXPECT_FALSE(ScreenProof::create(false)); // This document window has management off.
    EXPECT_TRUE(ScreenProof::create(true));
    prefs->setString("/options/softproof/uri", "");
    EXPECT_FALSE(ScreenProof::create(true));
    prefs->setString("/options/softproof/uri", icc_dir + "not-present.icc");
    EXPECT_FALSE(ScreenProof::create(true));
    prefs->setString("/options/softproof/uri", display_profile);
    EXPECT_FALSE(ScreenProof::create(true));
    prefs->setString("/options/softproof/uri", press);
    prefs->setBool("/options/displayprofile/use_user_profile", true);
    EXPECT_TRUE(ScreenProof::create(true));
    prefs->setString("/options/displayprofile/uri", press);
    EXPECT_FALSE(ScreenProof::create(true));
    prefs->setString("/options/displayprofile/uri", icc_dir + "not-present.icc");
    EXPECT_FALSE(ScreenProof::create(true));
    prefs->setString("/options/displayprofile/uri", display_profile);
    prefs->setBool("/options/softproof/enable", false);
    EXPECT_TRUE(ScreenProof::create(true)); // Standalone user monitor correction.
}

TEST_F(ColorCmsSystem, ScreenProofStatusWarnsOncePerFailedChoice)
{
    auto prefs = Inkscape::Preferences::get();
    auto reset = prefs->temporaryPreferences();
    prefs->setBool("/options/displayprofile/use_user_profile", false);
    prefs->setBool("/options/softproof/enable", true);
    prefs->setBool("/options/softproof/gamutwarn", false);
    prefs->setString("/options/softproof/uri", icc_dir + "missing-private-name.icc");
    Inkscape::UI::Widget::ScreenProofStatus status;
    unsigned warnings = 0;
    Inkscape::MessageStack messages;
    messages.push(Inkscape::NORMAL_MESSAGE, "Tool help");
    messages.connectChanged([&](Inkscape::MessageType type, char const *message) {
        if (type == Inkscape::WARNING_MESSAGE) {
            ++warnings;
            ASSERT_NE(message, nullptr);
            EXPECT_EQ(std::string(message).find("missing-private-name"), std::string::npos);
        }
    });
    EXPECT_FALSE(status.refresh(false, messages));
    EXPECT_EQ(warnings, 0u);
    EXPECT_FALSE(status.refresh(true, messages));
    EXPECT_EQ(messages.currentMessageType(), Inkscape::WARNING_MESSAGE);
    EXPECT_FALSE(status.refresh(true, messages));
    prefs->setBool("/options/displayprofile/enable", false); // Another window.
    status.invalidate();
    EXPECT_FALSE(status.refresh(true, messages));
    EXPECT_EQ(warnings, 1u);
    prefs->setString("/options/softproof/uri", "");
    status.invalidate();
    EXPECT_FALSE(status.refresh(true, messages));
    EXPECT_EQ(warnings, 2u);
    EXPECT_FALSE(status.refresh(false, messages));
    EXPECT_STREQ(messages.currentMessage(), "Tool help");
    EXPECT_FALSE(status.refresh(true, messages));
    EXPECT_EQ(warnings, 3u);
    prefs->setString("/options/softproof/uri", icc_dir + "default_cmyk.icc");
    status.invalidate();
    EXPECT_TRUE(status.refresh(true, messages));
    EXPECT_STREQ(messages.currentMessage(), "Tool help");
    EXPECT_FALSE(status.refresh(false, messages));
    EXPECT_EQ(warnings, 3u);
}

TEST_F(ColorCmsSystem, ScreenProofReadsTheChosenUnicodeFileAndDropsStaleData)
{
    auto folder = g_dir_make_tmp("inkscape-screen-proof-XXXXXX", nullptr);
    ASSERT_TRUE(folder);
    auto const path = Glib::build_filename(folder, "Print \xc3\xa9 \xe6\xb5\x8b.icc");
    auto const broken = Glib::build_filename(folder, "broken-header.icc");
    auto cleanup = scope_exit([&] {
        g_remove(broken.c_str());
        g_remove(path.c_str());
        g_rmdir(folder);
        g_free(folder);
    });
    auto const original = Profile::create_from_uri(icc_dir + "default_cmyk.icc");
    ASSERT_TRUE(original);
    auto const data = original->dumpData();
    ASSERT_TRUE(g_file_set_contents(path.c_str(), reinterpret_cast<char const *>(data.data()), data.size(), nullptr));

    // The size and signature pass the initial header check, but the
    // impossible tag count must not leave a null entry in the selector.
    std::string malformed(132, '\0');
    malformed[3] = static_cast<char>(132);
    malformed.replace(36, 4, "acsp");
    malformed[128] = 1;
    ASSERT_TRUE(g_file_set_contents(broken.c_str(), malformed.data(), malformed.size(), nullptr));
    {
        cms->clearDirectoryPaths();
        cms->addDirectoryPath(folder, true);
        auto restore = scope_exit([&] {
            cms->clearDirectoryPaths();
            cms->addDirectoryPath(icc_dir, false);
            cms->refreshProfiles();
        });
        cms->refreshProfiles();
        auto const profiles = cms->getProfiles();
        ASSERT_EQ(profiles.size(), 1u);
        ASSERT_TRUE(profiles.front());
        EXPECT_EQ(profiles.front()->getPath(), path);
        EXPECT_TRUE(profiles.front()->inHome());
        EXPECT_EQ(profiles.front()->getProfileClass(), cmsSigOutputClass);
    }

    auto prefs = Inkscape::Preferences::get();
    auto reset = prefs->temporaryPreferences();
    prefs->setBool("/options/displayprofile/use_user_profile", false);
    prefs->setBool("/options/softproof/enable", true);
    prefs->setBool("/options/softproof/gamutwarn", false);
    prefs->setString("/options/softproof/uri", path);
    Inkscape::UI::Widget::ScreenProofStatus status;
    Inkscape::MessageStack messages;
    ASSERT_TRUE(status.refresh(true, messages));
    EXPECT_EQ(messages.currentMessage(), nullptr);
    // Simulate two toggles while a tile is busy. There is no "off" frame.
    status.note_disabled();
    ASSERT_EQ(g_remove(path.c_str()), 0);
    EXPECT_FALSE(status.refresh(true, messages));
    EXPECT_EQ(messages.currentMessageType(), Inkscape::WARNING_MESSAGE);
}

TEST_F(ColorCmsSystem, ScreenProofUsesChosenMonitorOnNativeArgb)
{
    auto prefs = Inkscape::Preferences::get();
    auto reset = prefs->temporaryPreferences();
    prefs->setBool("/options/displayprofile/use_user_profile", true);
    prefs->setString("/options/displayprofile/uri", display_profile);
    prefs->setInt("/options/displayprofile/intent", INTENT_RELATIVE_COLORIMETRIC);
    prefs->setString("/options/softproof/uri", icc_dir + "default_cmyk.icc");
    prefs->setInt("/options/softproof/intent", INTENT_PERCEPTUAL);
    prefs->setBool("/options/softproof/bpc", false);
    prefs->setBool("/options/softproof/gamutwarn", false);
    auto rgb = Profile::create_srgb();
    auto monitor = Profile::create_from_uri(display_profile);
    auto press = Profile::create_from_uri(icc_dir + "default_cmyk.icc");
    ASSERT_TRUE(rgb && monitor && press);
    for (bool const simulate : {false, true}) {
        SCOPED_TRACE(simulate);
        prefs->setBool("/options/softproof/enable", simulate);
        auto proof = ScreenProof::create(true);
        ASSERT_TRUE(proof);
        auto reference = simulate
            ? cmsCreateProofingTransform(rgb->getHandle(), TYPE_RGB_16, monitor->getHandle(), TYPE_RGB_16,
                                         press->getHandle(), INTENT_RELATIVE_COLORIMETRIC, INTENT_PERCEPTUAL,
                                         cmsFLAGS_SOFTPROOFING)
            : cmsCreateTransform(rgb->getHandle(), TYPE_RGB_16, monitor->getHandle(), TYPE_RGB_16,
                                 INTENT_RELATIVE_COLORIMETRIC, 0);
        ASSERT_NE(reference, nullptr);
        std::array<cmsUInt16Number, 3> in{37 * 257, 81 * 257, 196 * 257}, out{};
        cmsDoTransform(reference, in.data(), out.data(), 1);
        cmsDeleteTransform(reference);

        std::uint32_t pixel = 0;
        auto surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char *>(&pixel),
                                                            CAIRO_FORMAT_ARGB32, 1, 1, 4);
        auto cr = cairo_create(surface);
        auto cleanup = scope_exit([&] { cairo_destroy(cr); cairo_surface_destroy(surface); });
        ScreenProof::attach(cr, proof);
        ScreenProof::paint_artwork(cr, false, [&] {
            cairo_set_source_rgb(cr, 37 / 255., 81 / 255., 196 / 255.);
            cairo_paint(cr);
        });
        cairo_surface_flush(surface);
        ASSERT_EQ(cairo_status(cr), CAIRO_STATUS_SUCCESS);
        EXPECT_EQ(pixel >> 24, 255u);
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ((pixel >> (16 - 8 * i)) & 255u, (out[i] + 128u) / 257u);
        }
    }
}

TEST_F(ColorCmsSystem, ScreenProofMatchesTheChosenIntentsOnNativeArgb)
{
    auto prefs = Inkscape::Preferences::get();
    auto reset = prefs->temporaryPreferences();
    prefs->setBool("/options/displayprofile/use_user_profile", false);
    prefs->setInt("/options/displayprofile/intent", INTENT_RELATIVE_COLORIMETRIC);
    prefs->setBool("/options/softproof/enable", true);
    prefs->setString("/options/softproof/uri", icc_dir + "default_cmyk.icc");
    prefs->setInt("/options/softproof/intent", INTENT_ABSOLUTE_COLORIMETRIC);
    prefs->setBool("/options/softproof/bpc", true);
    prefs->setBool("/options/softproof/gamutwarn", false);
    auto proof = ScreenProof::create(true);
    ASSERT_TRUE(proof);

    auto rgb = Profile::create_srgb();
    auto press = Profile::create_from_uri(icc_dir + "default_cmyk.icc");
    ASSERT_TRUE(rgb && press);
    auto reference = cmsCreateProofingTransform(
        rgb->getHandle(), TYPE_RGB_16, rgb->getHandle(), TYPE_RGB_16, press->getHandle(),
        INTENT_RELATIVE_COLORIMETRIC, INTENT_ABSOLUTE_COLORIMETRIC,
        cmsFLAGS_SOFTPROOFING | cmsFLAGS_BLACKPOINTCOMPENSATION);
    ASSERT_NE(reference, nullptr);
    std::array<cmsUInt16Number, 3> red{65535, 0, 0}, out{};
    cmsDoTransform(reference, red.data(), out.data(), 1);
    cmsDeleteTransform(reference);

    std::uint32_t pixel = 0;
    auto surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char *>(&pixel),
                                                        CAIRO_FORMAT_ARGB32, 1, 1, 4);
    auto cr = cairo_create(surface);
    auto cleanup = scope_exit([&] { cairo_destroy(cr); cairo_surface_destroy(surface); });
    ScreenProof::attach(cr, proof);
    ScreenProof::paint_artwork(cr, false, [&] {
        cairo_set_source_rgb(cr, 1, 0, 0);
        cairo_paint(cr);
    });
    cairo_surface_flush(surface);
    ASSERT_EQ(cairo_status(cr), CAIRO_STATUS_SUCCESS);
    EXPECT_EQ(pixel >> 24, 255u);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ((pixel >> (16 - 8 * i)) & 255u, (out[i] + 128u) / 257u);
    }
}

TEST_F(ColorCmsSystem, ScreenProofKeepsOverlaysAlphaAndWindowState)
{
    auto prefs = Inkscape::Preferences::get();
    auto reset = prefs->temporaryPreferences();
    prefs->setBool("/options/displayprofile/use_user_profile", false);
    prefs->setInt("/options/displayprofile/intent", 0);
    prefs->setBool("/options/softproof/enable", true);
    prefs->setString("/options/softproof/uri", icc_dir + "default_cmyk.icc");
    prefs->setInt("/options/softproof/intent", 0);
    prefs->setBool("/options/softproof/bpc", false);
    prefs->setBool("/options/softproof/gamutwarn", true);
    prefs->setString("/options/softproof/gamutcolor", "");
    EXPECT_EQ(ScreenProof::request(true).alarm, std::optional<std::string>("#808080"));
    ASSERT_TRUE(ScreenProof::create(true));
    prefs->setString("/options/softproof/gamutcolor", "#12a4e6");
    auto first = ScreenProof::create(true);
    ASSERT_TRUE(first);
    prefs->setString("/options/softproof/gamutcolor", "#f02367");
    auto second = ScreenProof::create(true);
    ASSERT_TRUE(second);

    // Saturated magenta is outside this bundled press profile's gamut.
    // Cover a second batch and a second scan line, including a clear gap.
    constexpr int width = 260, stride = 264;
    std::array<std::uint32_t, stride * 2> pixels{};
    auto surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char *>(pixels.data()),
                                                        CAIRO_FORMAT_ARGB32, width, 2, 4 * stride);
    auto cr = cairo_create(surface);
    auto cleanup = scope_exit([&] { cairo_destroy(cr); cairo_surface_destroy(surface); });
    auto dot = [&](int x, int y, bool cyan = false, double alpha = 1) {
        cairo_set_source_rgba(cr, !cyan, cyan, 1, alpha);
        cairo_rectangle(cr, x, y, 1, 1);
        cairo_fill(cr);
    };
    ScreenProof::attach(cr, first);
    first.reset(); // The tile still owns its original snapshot.
    dot(3, 0, true); // Grid behind the artwork.
    ScreenProof::paint_artwork(cr, false, [&] {
        dot(0, 0);
        dot(1, 0, false, .5);
        dot(4, 0);
        dot(259, 1);
    });
    dot(4, 0, true); // A cyan selection cue above it.
    ScreenProof::paint_artwork(cr, true, [&] { dot(5, 0); });
    ScreenProof::attach(cr, second);
    ScreenProof::paint_artwork(cr, false, [&] { dot(6, 0); });
    ScreenProof::attach(cr, {});
    ScreenProof::paint_artwork(cr, false, [&] { dot(7, 0); });
    cairo_surface_flush(surface);
    ASSERT_EQ(cairo_status(cr), CAIRO_STATUS_SUCCESS);
    EXPECT_EQ(pixels[0], 0xff12a4e6u);
    EXPECT_EQ(pixels[1], 0x80095273u);
    EXPECT_EQ(pixels[2], 0u);
    EXPECT_EQ(pixels[3], 0xff00ffffu);
    EXPECT_EQ(pixels[4], 0xff00ffffu);
    EXPECT_EQ(pixels[5], 0xffff00ffu);
    EXPECT_EQ(pixels[6], 0xfff02367u);
    EXPECT_EQ(pixels[7], 0xffff00ffu);
    EXPECT_EQ(pixels[stride + 259], 0xff12a4e6u);
    EXPECT_EQ(pixels[stride + 260], 0u);
}

TEST_F(ColorCmsSystem, getLinearRgbProfile)
{
    auto linear = CMS::Profile::create_linearrgb();
    EXPECT_EQ(linear->getName(), "linearRGB identity with D65");
}

TEST_F(ColorCmsSystem, refreshProfiles)
{
    ASSERT_EQ(cms->getDirectoryPaths().size(), 1);
    cms->clearDirectoryPaths();
    cms->refreshProfiles();
    ASSERT_GE(cms->getDirectoryPaths().size(), 5);
}

} // namespace

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: expandtab:shiftwidth=4:tabstop=8:softtabstop=4 :

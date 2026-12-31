// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <future>
#include <limits>
#include <sstream>
#include <gtest/gtest.h>

#include "display/ink/ink-compositor.h"
#include "display/ink/plate-renderer.h"
#include "display/retained-samples.h"
#include "colors/cms/profile.h"
#include "colors/ink/plate-scene.h"
#include "doc-per-case-test.h"
#include "document-undo.h"
#include "object/sp-object.h"
#include "xml/repr.h"

namespace Inkscape::Ink {
namespace {

constexpr InkId S = FirstSpot + 7;
constexpr InkId V = FirstSpot + 2;
constexpr std::array spots{S, V};

InkColour process(double c, double m, double y, double k)
{
    InkColour colour;
    colour.source = SourceSpace::DeviceCMYK;
    colour.process = {c, m, y, k};
    colour.n_process = 4;
    return colour;
}

InkColour spot(InkId ink, double tint)
{
    InkColour colour;
    colour.source = SourceSpace::Separation;
    colour.spots.push_back({ink, tint});
    return colour;
}

InkColour registration(double tint)
{
    InkColour colour;
    colour.source = SourceSpace::All;
    colour.tint_all = tint;
    return colour;
}

using Tints = std::array<double, 6>;

void expect_pixel(InkTile const &tile, Tints expected, std::size_t pixel = 0)
{
    ASSERT_EQ(tile.status, RenderStatus::Complete);
    EXPECT_EQ(tile.plates, (std::vector<InkId>{Cyan, Magenta, Yellow, Black, S, V}));
    auto const n = tile.width * tile.height;
    ASSERT_LT(pixel, n);
    ASSERT_EQ(tile.unknown.size(), n);
    ASSERT_EQ(tile.data.size(), expected.size() * n);
    EXPECT_EQ(tile.unknown[pixel], 0);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_NEAR(tile.data[n * i + pixel], expected[i], 1e-5) << "plate " << i << ", pixel " << pixel;
    }
}

TEST(InkCompositorTest, ProcessCoverageMeasuresCompositedPixelsAndKeepsSpotsSeparate)
{
    InkCompositor page(4, 2, spots);
    page.paint(process(1, .8, .7, 0));
    auto mask = [](std::array<std::uint8_t, 8> const &a) { return InkCoverage{1, a, 4}; };
    page.paint(spot(S, 1), mask({255, 0, 0, 0, 0, 0, 0, 0}), 1, true);
    page.paint(spot(V, 1), mask({0, 255, 0, 0, 0, 0, 0, 0}));
    page.paint(process(0, 0, 0, .5), mask({0, 0, 255, 0, 0, 0, 0, 0}), 1, true);
    page.paint(process(0, 0, 0, .5001), mask({0, 0, 0, 0, 0, 255, 0, 255}), 1, true);
    page.paint_unknown(mask({0, 0, 0, 255, 0, 0, 0, 0}));
    page.paint(registration(1), mask({0, 0, 0, 255, 0, 0, 0, 0}));
    auto tile = std::move(page).finish();
    ASSERT_EQ(tile.status, RenderStatus::CompleteWithUnknown);
    EXPECT_EQ(process_percent(tile, 0, 0), 250.); // spot over process
    EXPECT_EQ(process_percent(tile, 1, 0), 0.);   // spot knockout
    EXPECT_EQ(process_percent(tile, 2, 0), 300.);
    EXPECT_FALSE(process_percent(tile, 3, 0)); // still unknown after new paint
    EXPECT_FALSE(process_percent(tile, 4, 0));
    EXPECT_FALSE(process_percent(tile, 0, 2));
    auto stats = measure_process(tile, 300.);
    ASSERT_TRUE(stats && stats->peak && stats->above_limit);
    EXPECT_EQ(stats->assessed, 7u);
    EXPECT_EQ(stats->unknown, 1u);
    EXPECT_EQ(*stats->above_limit, 2u);
    EXPECT_EQ(stats->peak->percent, 300.01);
    EXPECT_EQ(stats->peak->x, 1u);
    EXPECT_EQ(stats->peak->y, 1u); // first equal maximum in page order
    auto const without_limit = measure_process(tile);
    ASSERT_TRUE(without_limit);
    EXPECT_FALSE(without_limit->above_limit);
}

TEST(InkCompositorTest, PlatePreviewKeepsThinPeaksLimitsAndUnknownRegionsIndependent)
{
    InkCompositor page(5, 2, spots);
    page.paint(process(1, .8, .7, .5));
    auto mask = [](std::array<std::uint8_t, 10> const &a) { return InkCoverage{1, a, 5}; };
    page.paint(spot(S, 1), mask({255}), 1, true);
    page.paint(spot(V, .25), mask({0, 0, 0, 0, 0, 255}));
    page.paint_unknown(mask({0, 0, 0, 255}));
    page.paint(registration(1), mask({0, 0, 0, 0, 0, 0, 0, 0, 0, 255}));
    auto tile = std::move(page).finish();
    auto view = preview_plates(tile, 300., 2);
    ASSERT_TRUE(view);
    EXPECT_EQ(view->width, 2u);
    EXPECT_EQ(view->height, 1u);
    ASSERT_EQ(view->flags.size(), 2u);
    EXPECT_EQ(view->flags[0], 0u); // Exactly at the threshold.
    EXPECT_EQ(view->flags[1], PlatePreview::Unassessed | PlatePreview::OverLimit);
    EXPECT_EQ(view->coverage.unknown, 1u);
    EXPECT_EQ(view->coverage.assessed, 9u);
    EXPECT_EQ(view->coverage.above_limit, 1u);
    ASSERT_EQ(view->peaks.size(), 7u);
    EXPECT_DOUBLE_EQ(view->peaks[0].percent, 400.);
    EXPECT_EQ(view->peaks[0].x, 4u);
    EXPECT_EQ(view->peaks[0].y, 1u);
    EXPECT_EQ(view->peaks[5].x, 0u);
    EXPECT_EQ(view->peaks[6].x, 4u);
    ASSERT_EQ(view->density.size(), 14u);
    EXPECT_EQ(view->density[0], 192u);
    EXPECT_EQ(view->density[1], 255u);
    EXPECT_EQ(view->density[2], 255u);
    EXPECT_EQ(view->density[8], 128u);
    EXPECT_EQ(view->density[10], 255u); // S then V, even with reversed registry IDs.
    EXPECT_EQ(view->density[12], 64u);

    auto full = preview_plates(tile);
    ASSERT_TRUE(full);
    EXPECT_EQ(full->width, 5u);
    EXPECT_EQ(full->height, 2u);
    EXPECT_FALSE(full->coverage.above_limit);
    EXPECT_EQ(full->flags[3], PlatePreview::Unassessed);
    EXPECT_EQ(full->flags[9], 0u);
    EXPECT_EQ(full->density[5], 0u); // Plain spot knocks out all process ink.
    EXPECT_EQ(full->density[3], 0u);
    EXPECT_FALSE(preview_plates(tile, {}, 0));
    EXPECT_FALSE(preview_plates(tile, {}, 769));
    EXPECT_FALSE(preview_plates(tile, 401));
    struct Stopped {};
    EXPECT_THROW(preview_plates(tile, {}, 512, [] { throw Stopped{}; }), Stopped);
    tile.data.back() = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(preview_plates(tile)); // Even spot planes must be valid.
    tile.unknown.assign(tile.unknown.size(), 1);
    auto missing = preview_plates(tile, 300, 1);
    ASSERT_TRUE(missing);
    EXPECT_TRUE(missing->peaks.empty());
    EXPECT_FALSE(missing->coverage.peak);
    EXPECT_EQ(missing->flags.at(0), PlatePreview::Unassessed);
}

TEST(InkCompositorTest, ProcessColorUsesOneCompositeSampleAndTheSuppliedPress)
{
    auto const cmyk = Colors::CMS::Profile::create_from_uri(INKSCAPE_TESTS_DIR "/data/colors/default_cmyk.icc");
    ASSERT_TRUE(cmyk);
    ProcessProfile press{cmyk->dumpData(), Colors::RenderingIntent::RELATIVE_COLORIMETRIC};
    InkCompositor page(6, 1, spots);
    auto mask = [](std::array<std::uint8_t, 6> const &a) { return InkCoverage{1, a, 6}; };
    page.paint(process(1, 0, 0, 0), mask({255}));
    page.paint(process(0, 1, 0, 0), mask({0, 255}));
    page.paint(process(0, 0, 1, 0), mask({0, 0, 255, 255, 255}));
    page.paint(process(0, 0, 0, 1), mask({0, 0, 255, 255}), .5);
    page.paint(spot(S, 1), mask({0, 0, 0, 255}), 1, true);
    page.paint(spot(S, 1), mask({0, 0, 0, 0, 255}));
    page.paint_unknown(mask({0, 0, 0, 0, 0, 255}));
    auto const tile = std::move(page).finish();
    auto const view = preview_plates(tile, 80., 512, {}, &press);
    ASSERT_TRUE(view);
    ASSERT_EQ(view->process_rgb.size(), 6u);
    auto rgb = [](std::uint32_t pixel, int r, int g, int b) {
        EXPECT_NEAR(int(pixel >> 16), r, 3);
        EXPECT_NEAR(int((pixel >> 8) & 255), g, 3);
        EXPECT_NEAR(int(pixel & 255), b, 3);
    };
    // SWOP to sRGB, relative with black point compensation. The overlap
    // converts 50% Y and 50% K together before conversion to display RGB.
    rgb(view->process_rgb[0], 0, 174, 239);
    rgb(view->process_rgb[1], 236, 0, 140);
    rgb(view->process_rgb[2], 149, 144, 90);
    EXPECT_EQ(view->process_rgb[2], view->process_rgb[3]); // Spot overprint.
    rgb(view->process_rgb[4], 255, 255, 255); // Spot knockout.
    EXPECT_EQ(view->flags[5], PlatePreview::Unassessed);
    EXPECT_EQ(view->process_rgb[5], 0u);
    auto reduced = preview_plates(tile, 80., 3, {}, &press);
    ASSERT_TRUE(reduced);
    ASSERT_EQ(reduced->process_rgb.size(), 3u);
    EXPECT_EQ(reduced->process_rgb[0], view->process_rgb[1]); // Magenta, never C + M.
    EXPECT_EQ(reduced->process_rgb[2], 0u);
    EXPECT_EQ(reduced->coverage.above_limit, view->coverage.above_limit);
    press.intent = Colors::RenderingIntent::ABSOLUTE_COLORIMETRIC;
    auto absolute = preview_plates(tile, {}, 512, {}, &press);
    ASSERT_TRUE(absolute);
    ASSERT_EQ(absolute->process_rgb.size(), 6u);
    rgb(absolute->process_rgb[4], 225, 223, 216);
    auto const srgb = Colors::CMS::Profile::create_srgb();
    ASSERT_TRUE(srgb);
    press.bytes = srgb->dumpData();
    auto invalid = preview_plates(tile, 80., 512, {}, &press);
    ASSERT_TRUE(invalid);
    EXPECT_TRUE(invalid->process_rgb.empty());
    EXPECT_EQ(invalid->density, view->density);
    EXPECT_EQ(invalid->flags, view->flags);
}

TEST(InkCompositorTest, ProcessCoverageDistinguishesPaperFromUnassessedAndInvalidPages)
{
    auto page = InkCompositor(1, 1).finish();
    auto const paper = measure_process(page, 0.);
    ASSERT_TRUE(paper && paper->peak);
    EXPECT_EQ(paper->peak->percent, 0.);
    EXPECT_EQ(paper->above_limit, 0u);
    EXPECT_FALSE(measure_process(page, -1.));
    EXPECT_FALSE(measure_process(page, 401.));
    EXPECT_FALSE(measure_process(page, std::numeric_limits<double>::quiet_NaN()));
    page.status = RenderStatus::CompleteWithUnknown;
    EXPECT_FALSE(measure_process(page));
    page.unknown[0] = 1;
    auto const missing = measure_process(page);
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing->unknown, 1u);
    EXPECT_EQ(missing->assessed, 0u);
    EXPECT_FALSE(missing->peak);
    page.unknown[0] = 0;
    page.status = RenderStatus::Complete;
    page.data[0] = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(measure_process(page));
    page.data[0] = 1;
    std::swap(page.plates[0], page.plates[1]);
    EXPECT_FALSE(measure_process(page));
    std::swap(page.plates[0], page.plates[1]);
    page.width = std::numeric_limits<std::size_t>::max();
    EXPECT_FALSE(measure_process(page));
    EXPECT_FALSE(measure_process(InkTile{}));
}

TEST(InkCompositorTest, VaryingProcessPaintKnocksOutSpotInkAndReportsBadSamples)
{
    InkCompositor page(2, 2, spots);
    page.paint(spot(V, .8));
    std::array<std::uint8_t, 5> coverage{255, 0, 255, 255, 255};
    unsigned calls = 0;
    page.paint_process([&](std::size_t x, std::size_t y) {
        ++calls;
        return ProcessTints{double(x), 0, double(y), .2};
    }, {1, coverage, 3}, .5);
    auto const tile = std::move(page).finish();
    EXPECT_EQ(calls, 3u);
    expect_pixel(tile, {0, 0, 0, .1, 0, .4}, 0);
    expect_pixel(tile, {0, 0, 0, 0, 0, .8}, 1);
    expect_pixel(tile, {0, 0, .5, .1, 0, .4}, 2);
    expect_pixel(tile, {.5, 0, .5, .1, 0, .4}, 3);

    InkCompositor invalid(3, 1);
    invalid.paint_process([](std::size_t x, std::size_t) -> std::optional<ProcessTints> {
        if (x == 0) return {};
        return ProcessTints{0, x == 1 ? std::numeric_limits<double>::quiet_NaN() : 1., 0, 0};
    });
    auto const partial = std::move(invalid).finish();
    EXPECT_EQ(partial.status, RenderStatus::CompleteWithUnknown);
    EXPECT_EQ(partial.unknown, (std::vector<std::uint8_t>{255, 255, 0}));
}

TEST(InkCompositorTest, SampledSpotTintsAndOpacityAreIndependentOfShape)
{
    InkCompositor page(3, 1, spots);
    page.paint(spot(V, .8));
    page.push_group({false, true, 1});
    page.paint(process(.2, .4, 0, 0));
    page.paint_samples([](std::size_t x, std::size_t, std::span<InkId const> ids,
                          std::span<double> out) -> std::optional<double> {
        EXPECT_EQ(ids[4], S);
        EXPECT_EQ(ids[5], V);
        if (x == 0) {
            out[4] = .6;
            out[5] = .4;
            return .5;
        }
        if (x == 1) out[Black] = 1;
        return x == 1 ? 1. : 0.;
    }, {}, .5);
    page.pop_group();
    auto const tile = std::move(page).finish();
    expect_pixel(tile, {0, 0, 0, 0, .15, .7}, 0);
    expect_pixel(tile, {0, 0, 0, .5, 0, .4}, 1); // no tints carried from the previous pixel
    expect_pixel(tile, {0, 0, 0, 0, 0, .8}, 2); // even zero opacity knocks out the sibling

    InkCompositor invalid(4, 1, spots);
    invalid.paint_samples([](std::size_t x, std::size_t, std::span<InkId const>,
                             std::span<double> out) -> std::optional<double> {
        if (x == 0) out[5] = 1.01;
        if (x == 1) return std::numeric_limits<double>::quiet_NaN();
        if (x == 2) return -.1;
        return 1.;
    });
    auto const partial = std::move(invalid).finish();
    EXPECT_EQ(partial.status, RenderStatus::CompleteWithUnknown);
    EXPECT_EQ(partial.unknown, (std::vector<std::uint8_t>{255, 255, 255, 0}));
}

TEST(InkCompositorTest, OverprintRespectsZerosAndMembership)
{
    auto check = [](InkColour const &paint, bool op, unsigned mode, Tints expected) {
        InkCompositor page(1, 1, spots);
        page.paint(process(.2, .6, 0, 0));
        page.paint(spot(S, 1), {}, 1, true);
        page.paint(paint, {}, 1, op, mode);
        expect_pixel(std::move(page).finish(), expected);
    };
    auto yellow = process(0, 0, 1, 0);
    check(yellow, true, 1, {.2, .6, 1, 0, 1, 0});
    check(yellow, true, 0, {0, 0, 1, 0, 1, 0});
    check(yellow, false, 1, {0, 0, 1, 0, 0, 0});
    check(spot(S, 0), true, 1, {.2, .6, 0, 0, 0, 0});
    check(spot(S, 0), false, 1, {});
    check(process(0, 0, 0, 0), true, 1, {.2, .6, 0, 0, 1, 0});
    check(spot(V, .4), true, 0, {.2, .6, 0, 0, 1, .4});
    check(registration(.5), true, 1, {.5, .5, .5, .5, .5, .5});
    check({}, false, 0, {.2, .6, 0, 0, 1, 0});
    InkColour named;
    named.source = SourceSpace::Separation;
    named.named_process = 1u << Cyan;
    check(named, true, 1, {0, .6, 0, 0, 1, 0});
}

TEST(InkCompositorTest, KnockoutUsesShapeAndTheOriginalBackdrop)
{
    auto group = [](bool knockout, double shape, double opacity, double mask) {
        InkCompositor page(1, 1, spots);
        page.paint(process(0, 0, 0, .4));
        page.push_group({.knockout = knockout});
        page.paint(spot(S, .8));
        page.paint(spot(V, 1), {shape}, opacity, true);
        page.pop_group({mask});
        return std::move(page).finish();
    };
    expect_pixel(group(true, 1, .5, .5), {0, 0, 0, .4, 0, .25});
    expect_pixel(group(false, 1, .5, .5), {0, 0, 0, .2, .4, .25});
    // Same source alpha, different coverage.
    expect_pixel(group(true, .5, .5, 1), {0, 0, 0, .2, .4, .25});
    expect_pixel(group(true, 1, .25, 1), {0, 0, 0, .4, 0, .25});
    expect_pixel(group(true, 1, 0, 1), {0, 0, 0, .4, 0, 0});
}

TEST(InkCompositorTest, IsolationAndNestedKnockout)
{
    for (auto isolated : {false, true}) {
        InkCompositor page(1, 1, spots);
        page.paint(process(0, 0, 0, .4));
        page.push_group({.knockout = true});
        page.paint(spot(V, .8));
        page.push_group({.isolated = isolated, .opacity = .5});
        page.paint(spot(S, 1), {}, 1, true);
        page.pop_group();
        page.pop_group();
        expect_pixel(std::move(page).finish(), {0, 0, 0, isolated ? .2 : .4, .5, 0});
    }
}

TEST(InkCompositorTest, PaddedCoverageAndGroupMask)
{
    InkCompositor page(2, 2, spots);
    constexpr std::array<std::uint8_t, 6> coverage{255, 0, 100, 0, 85, 255};
    constexpr std::array<std::uint8_t, 4> mask{255, 255, 255, 0};
    page.paint(spot(S, 1));
    page.push_group({.isolated = true, .opacity = .6});
    page.paint(process(1, 0, 0, 0), {1, coverage, 4});
    page.pop_group({1, mask, 2});
    auto const tile = std::move(page).finish();
    expect_pixel(tile, {.6, 0, 0, 0, .4, 0}, 0);
    expect_pixel(tile, {0, 0, 0, 0, 1, 0}, 1);
    expect_pixel(tile, {.2, 0, 0, 0, .8, 0}, 2);
    expect_pixel(tile, {0, 0, 0, 0, 1, 0}, 3);
}

TEST(InkCompositorTest, UnassessedPaintIsLocalAndVisible)
{
    InkCompositor page(4, 1, spots);
    constexpr std::array<std::uint8_t, 4> left{1, 0, 0, 0}, middle{0, 255, 0, 0}, right{0, 0, 27, 0};
    page.paint(process(.2, 0, 0, 0));
    page.paint(spot(FirstSpot, .5), {1, left, 4});
    auto icc = process(1, 0, 0, 0);
    icc.source = SourceSpace::IccCMYK;
    page.paint(icc, {1, middle, 4}, 1, true);
    page.paint(process(0, std::numeric_limits<double>::quiet_NaN(), 0, 0), {1, right, 4});
    page.paint_unknown({0});
    auto const tile = std::move(page).finish();
    ASSERT_EQ(tile.status, RenderStatus::CompleteWithUnknown);
    EXPECT_EQ(tile.unknown, (std::vector<std::uint8_t>{255, 255, 255, 0}));
    ASSERT_EQ(tile.data.size(), 24u);
    EXPECT_NEAR(tile.data[3], .2, 1e-5);
}

TEST(InkCompositorTest, InvalidOrExcessiveWorkNeverReturnsAPartialTile)
{
    auto check = [](InkCompositor &&page, RenderStatus expected) {
        auto tile = std::move(page).finish();
        EXPECT_EQ(tile.status, expected);
        EXPECT_TRUE(tile.data.empty());
        EXPECT_TRUE(tile.unknown.empty());
    };
    constexpr auto invalid = RenderStatus::InvalidScene;
    constexpr auto limit = RenderStatus::LimitExceeded;
    check(InkCompositor(0, 1), invalid);
    check(InkCompositor(1, 1, std::array{S, S}), invalid);
    check(InkCompositor(1, 1, std::array{Black}), invalid);
    check(InkCompositor(1, 1, spots, {.max_spots = 1}), limit);
    check(InkCompositor(2, std::numeric_limits<std::size_t>::max()), limit);
    InkCompositor bytes(2, 1, {}, {.max_scratch_bytes = 50});
    ASSERT_EQ(bytes.status(), RenderStatus::Complete);
    bytes.push_group({});
    check(std::move(bytes), limit);
    InkCompositor depth(1, 1, {}, {.max_group_depth = 1});
    depth.push_group({});
    depth.push_group({});
    check(std::move(depth), limit);
    InkCompositor stride(1, 2);
    constexpr std::array<std::uint8_t, 2> a8{1, 1};
    stride.paint(spot(S, .6), {1, a8, 3});
    check(std::move(stride), invalid);
    InkCompositor open(1, 1);
    open.push_group({});
    check(std::move(open), invalid);
    InkCompositor closed(1, 1);
    closed.pop_group();
    check(std::move(closed), invalid);
}

struct PlateSceneTest : DocPerCaseTest {};

TEST_F(PlateSceneTest, GradientStepsMeasureAcrossTheBandsPerFill)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg width="220mm" height="90mm" viewBox="0 0 220 90"
           xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
        <defs>
          <linearGradient id="sky">
            <stop stop-color="device-cmyk(0 0 0 0)"/>
            <stop offset="1" stop-color="device-cmyk(.1 0 0 0)"/>
          </linearGradient>
          <linearGradient id="late">
            <stop stop-color="device-cmyk(0 .1 .002 0)" proof:gradient-midpoint=".7"/>
            <stop offset="1" stop-color="device-cmyk(.1 0 0 0)"/>
          </linearGradient>
        </defs>
        <rect width="100" height="8" fill="url(#sky)"/>
        <rect y="10" width="200" height="8" fill="url(#sky)"/>
        <rect y="20" width="100" height="8" transform="matrix(1 0 1 1 0 0)" fill="url(#sky)"/>
        <rect y="30" width="100" height="8" fill="url(#late)"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    doc->setModifiedSinceSave(false);
    auto const scene = PlateScene::capture(*doc, 1);
    auto const steps = gradient_steps(scene);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    EXPECT_FALSE(steps.more);
    ASSERT_EQ(steps.fills.size(), 4u);
    for (int i = 0; i < 3; ++i) {
        auto const &fill = steps.fills[i];
        double const mm = i == 0 ? 100. : i == 1 ? 200. : 100. / std::sqrt(2.);
        EXPECT_EQ(fill.id, "sky");
        EXPECT_NEAR(fill.length_mm, mm, .001);
        EXPECT_EQ(fill.channels[0].bands, 26u);
        EXPECT_NEAR(fill.channels[0].widest_mm, mm / 25.5, .001);
        EXPECT_EQ(fill.channels[1].bands, 0u);
    }
    auto const &late = steps.fills.back().channels;
    EXPECT_EQ(late[0].bands, 26u);
    EXPECT_EQ(late[1].bands, 26u);
    EXPECT_NEAR(late[0].widest_mm, 18.890, .002);
    EXPECT_NEAR(late[1].widest_mm, 13.223, .002);
    EXPECT_EQ(late[2].bands, 1u);
    EXPECT_NEAR(late[2].widest_mm, 100., .001);
    struct Stopped {};
    EXPECT_THROW(gradient_steps(scene, [] { throw Stopped{}; }), Stopped);
}

TEST_F(PlateSceneTest, GradientStepsJoinAcrossStopsAndRespectReversalsAndHolds)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg width="100mm" height="40mm" viewBox="0 0 100 40" xmlns="http://www.w3.org/2000/svg"
           xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
        <defs>
          <linearGradient id="through">
            <stop stop-color="device-cmyk(0 1 0 0)"/>
            <stop offset=".5" stop-color="device-cmyk(.5 .5 .2 0)"/>
            <stop offset="1" stop-color="device-cmyk(1 0 0 0)"/>
          </linearGradient>
          <linearGradient id="hold">
            <stop stop-color="device-cmyk(0 0 .4 0)"/>
            <stop offset=".25" stop-color="device-cmyk(.004 1 .4 .002)"/>
            <stop offset=".75" stop-color="device-cmyk(.004 1 .4 .002)"/>
            <stop offset="1" stop-color="device-cmyk(0 0 .4 0)"/>
          </linearGradient>
          <linearGradient id="mirror">
            <stop stop-color="device-cmyk(0 0 0 0)" proof:gradient-midpoint=".7"/>
            <stop offset=".5" stop-color="device-cmyk(.1 0 0 0)" proof:gradient-midpoint=".3"/>
            <stop offset="1" stop-color="device-cmyk(0 0 0 0)"/>
          </linearGradient>
          <linearGradient id="exact">
            <stop stop-color="device-cmyk(0 .4 0 0)"/>
            <stop offset=".5" stop-color="device-cmyk(.2 .2 0 0)"/>
            <stop offset="1" stop-color="device-cmyk(.4 0 0 0)"/>
          </linearGradient>
        </defs>
        <rect width="100" height="8" fill="url(#through)"/>
        <rect y="10" width="100" height="8" fill="url(#hold)"/>
        <rect y="20" width="100" height="8" fill="url(#mirror)"/>
        <rect y="30" width="100" height="8" fill="url(#exact)"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const report = gradient_steps(PlateScene::capture(*doc, 1));
    ASSERT_EQ(report.fills.size(), 4u);
    auto const &through = report.fills[0];
    EXPECT_EQ(through.stops, 3u);
    for (auto k : {0, 1}) {
        // Splitting either direction at 50% must not split its central band.
        EXPECT_EQ(through.channels[k].bands, 255u);
        EXPECT_NEAR(through.channels[k].widest_mm, 100. / 255, .001);
        EXPECT_NEAR(through.channels[k].position, .5 / 255, .0001);
        // A stop exactly on the 51st threshold must count it once.
        EXPECT_EQ(report.fills[3].channels[k].bands, 102u);
        EXPECT_NEAR(report.fills[3].channels[k].widest_mm, 100. / 102, .001);
    }
    EXPECT_EQ(through.channels[2].bands, 101u); // Merely touches 51/255.
    EXPECT_NEAR(through.channels[2].widest_mm, 100. / 51, .001);
    EXPECT_NEAR(through.channels[2].position, .5, .0001);
    EXPECT_EQ(through.channels[3].bands, 0u);

    auto const &hold = report.fills[1];
    EXPECT_EQ(hold.stops, 4u);
    EXPECT_EQ(hold.channels[0].bands, 3u);
    EXPECT_NEAR(hold.channels[0].widest_mm, 100. - 50. / (255 * .004), .001);
    EXPECT_NEAR(hold.channels[0].position, .5, .0001);
    EXPECT_EQ(hold.channels[1].bands, 511u); // 255 up, a solid interval at 100%, 255 down.
    EXPECT_NEAR(hold.channels[1].widest_mm, 50., .001);
    EXPECT_EQ(hold.channels[2].bands, 0u);
    EXPECT_EQ(hold.channels[3].bands, 1u);
    EXPECT_NEAR(hold.channels[3].widest_mm, 100., .001);

    auto const &mirror = report.fills[2].channels[0];
    EXPECT_EQ(mirror.bands, 51u);
    EXPECT_NEAR(mirror.widest_mm, 9.445, .003);
    EXPECT_NEAR(mirror.position, .047225, .0001);
}

TEST_F(PlateSceneTest, GradientStepsCanCancelInsideOneLongRamp)
{
    std::string svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="20"
        xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK"><defs><linearGradient id="many">)svg";
    for (int i = 0; i <= 32; ++i) {
        svg += "<stop offset='" + std::to_string(i / 32.) + "' stop-color='device-cmyk(0 0 0 " +
               (i % 2 ? "1" : "0") + ")'/>";
    }
    svg += R"svg(</linearGradient></defs><rect width="100" height="20" fill="url(#many)"/></svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(std::string_view(svg));
    ASSERT_TRUE(doc);
    auto const scene = PlateScene::capture(*doc, 1);
    ASSERT_EQ(scene.ops.size(), 1u);
    ASSERT_EQ(gradient_steps(scene).fills.size(), 1u);
    struct Stopped {};
    int checks = 0;
    EXPECT_THROW(gradient_steps(scene, [&] { if (++checks == 2) throw Stopped{}; }), Stopped);
}

TEST_F(PlateSceneTest, GradientStepsExcludeUnsupportedAndOffPageFillsAndBoundTheList)
{
    std::string svg = R"svg(
      <svg width="100" height="100" xmlns="http://www.w3.org/2000/svg"
           xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
        <defs>
          <linearGradient id="k">
            <stop stop-color="device-cmyk(0 0 0 1)"/>
            <stop offset="1" stop-color="device-cmyk(0 0 0 0)"/>
          </linearGradient>
          <linearGradient id="jump">
            <stop stop-color="device-cmyk(0 0 0 1)"/>
            <stop offset=".5" stop-color="device-cmyk(0 0 0 .8)"/>
            <stop offset=".5" stop-color="device-cmyk(0 0 0 .5)"/>
            <stop offset="1" stop-color="device-cmyk(0 0 0 0)"/>
          </linearGradient>
          <linearGradient id="translucent">
            <stop stop-color="device-cmyk(0 0 0 1)"/>
            <stop offset=".5" stop-color="device-cmyk(0 0 0 .5)" stop-opacity=".5"/>
            <stop offset="1" stop-color="device-cmyk(0 0 0 0)"/>
          </linearGradient>
          <clipPath id="cut"><rect width="4" height="4"/></clipPath>
        </defs>
        <rect width="32" height="8" x="100" fill="url(#k)"/>
        <rect width="32" height="8" y="200" fill="url(#k)"/>
        <rect width="32" height="8" opacity=".5" fill="url(#k)"/>
        <rect width="32" height="8" fill-opacity=".5" fill="url(#k)"/>
        <rect width="32" height="8" fill="none" stroke="url(#k)"/>
        <rect width="32" height="8" fill="url(#jump)"/>
        <rect width="32" height="8" fill="url(#translucent)"/>
        <rect width="32" height="8" clip-path="url(#cut)" fill="url(#k)"/>)svg";
    for (int n = 0; n <= 13; ++n) {
        if (n == 0 || n >= 12) {
            auto doc = SPDocument::createNewDocFromMem(std::string_view(svg + "</svg>"));
            ASSERT_TRUE(doc);
            doc->ensureUpToDate();
            auto const report = gradient_steps(PlateScene::capture(*doc, 1));
            ASSERT_EQ(report.fills.size(), n ? 12u : 0u);
            EXPECT_EQ(report.more, n > 12);
            for (auto const &fill : report.fills) EXPECT_EQ(fill.channels[3].bands, 255u);
        }
        svg += R"svg(<rect width="25" height="4" fill="url(#k)"/>)svg";
    }
}

TEST_F(PlateSceneTest, CaptureLeavesTheDocumentAndUndoAloneAndSurvivesClose)
{
    std::string_view const markup = R"svg(<svg width="272" height="56"
      xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
      <defs><clipPath id="c"><rect x="246" y="8" width="20" height="36"/></clipPath></defs>
      <path id="p" d="M0 0H272V56H0Z" fill="device-cmyk(.25 0 0 0)" clip-path="url(#c)"/>
    </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(markup);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const path = doc->getObjectById("p")->getRepr();
    path->setAttribute("fill", "device-cmyk(.75 0 0 0)");
    DocumentUndo::done(doc.get(), RC_("Undo", "Change cyan"), "");
    doc->ensureUpToDate();
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const edited = PlateScene::capture(*doc, 1);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    auto const original = PlateScene::capture(*doc, 1);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    doc.reset();

    // Cancelling a partial render must not consume or damage the captured scene.
    struct Stopped {};
    int checks = 0;
    EXPECT_THROW(render_plates(edited, 96, {}, [&] { if (++checks == 3) throw Stopped{}; }), Stopped);
    EXPECT_EQ(checks, 3);
    auto future = std::async(std::launch::async, [&] { return render_plates(edited, 96); });
    auto first = render_plates(original, 96);
    auto second = future.get();
    ASSERT_EQ(first.status, RenderStatus::Complete);
    ASSERT_EQ(second.status, RenderStatus::Complete);
    ASSERT_EQ(first.data.size(), 4u * 272 * 56);
    ASSERT_EQ(second.data.size(), first.data.size());
    // Both sides of the tile boundary and both boundaries of the clip.
    for (unsigned x : {245, 246, 255, 256, 265, 266}) {
        bool const visible = x >= 246 && x < 266;
        EXPECT_NEAR(first.data[272 * 20 + x], visible ? .25 : 0, 1e-5);
        EXPECT_NEAR(second.data[272 * 20 + x], visible ? .75 : 0, 1e-5);
    }
}

TEST_F(PlateSceneTest, InkSamplesOwnTheLettersAfterClosingTheDocument)
{
    std::string_view const markup = R"svg(<svg width="160" height="80" xmlns="http://www.w3.org/2000/svg"
        xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
      <rect width="160" height="80" fill="device-cmyk(.8 0 0 0)"/>
      <text x="16" y="58" font-family="Arial, sans-serif" font-size="48" letter-spacing="-14"
            fill="device-cmyk(0 .6 0 .7)">HH</text>
    </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(markup);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    doc->setModifiedSinceSave(false);
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const scene = PlateScene::capture(*doc, 1);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    EXPECT_FALSE(doc->isModifiedSinceSave());
    doc.reset();

    // The letters overlap. A single compound fill could cancel their ink.
    EXPECT_EQ(std::ranges::count_if(scene.ops, [](auto const &op) {
        return std::holds_alternative<PlatePaint>(op);
    }), 3);
    auto const sheet = std::async(std::launch::async, [&] { return render_plates(scene, 96); }).get();
    ASSERT_EQ(sheet.status, RenderStatus::Complete);
    constexpr unsigned n = 160 * 80;
    ASSERT_EQ(sheet.data.size(), 4u * n);
    unsigned printed = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (sheet.data[3 * n + i] < .6999) continue;
        ++printed;
        EXPECT_NEAR(sheet.data[i], 0, .001);
        EXPECT_NEAR(sheet.data[n + i], .6, .001);
        EXPECT_NEAR(sheet.data[3 * n + i], .7, .001);
    }
    EXPECT_GT(printed, 100u);
    EXPECT_NEAR(sheet.data[40 * 160 + 120], .8, .001);
}

TEST_F(PlateSceneTest, BlankParagraphsKeepBothColouredLinesInTheSample)
{
    std::string_view const markup = R"svg(<svg width="160" height="100" xmlns="http://www.w3.org/2000/svg"
        xmlns:proof="urn:x-proof:document:1" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
        proof:color-mode="CMYK">
      <text x="12" y="22" font-family="Arial, sans-serif" font-size="20" style="line-height:24px"
        ><tspan sodipodi:role="line" fill="device-cmyk(1 0 0 0)">Hi</tspan><tspan sodipodi:role="line"
        /><tspan sodipodi:role="line" fill="device-cmyk(0 1 0 0)">Hi</tspan></text>
    </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(markup);
    ASSERT_TRUE(doc);
    auto const scene = PlateScene::capture(*doc, 1);
    auto const sheet = render_plates(scene, 96);
    ASSERT_EQ(sheet.status, RenderStatus::Complete);
    constexpr unsigned n = 160 * 100;
    ASSERT_EQ(sheet.data.size(), 4u * n);
    auto const cyan = sheet.data.begin();
    auto const magenta = cyan + n;
    EXPECT_GT(std::count_if(cyan, cyan + 160 * 24, [](float x) { return x > .7f; }), 8);
    EXPECT_EQ(*std::max_element(cyan + 160 * 24, magenta), 0);
    EXPECT_EQ(*std::max_element(magenta, magenta + 160 * 44), 0);
    EXPECT_GT(std::count_if(magenta + 160 * 44, magenta + n, [](float x) { return x > .7f; }), 8);
}

TEST_F(PlateSceneTest, ComplexOrUncertainLettersLeaveJustTheirBoundsUnknown)
{
    std::string_view const markup = R"svg(<svg width="280" height="84" xmlns="http://www.w3.org/2000/svg"
        xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
      <g font-family="Arial, sans-serif" font-size="32" fill="device-cmyk(0 0 0 1)">
        <text x="4" y="42" fill-opacity=".5">H</text>
        <text x="44" y="42" proof:overprint="fill" fill="device-cmyk(.0001 0 0 1)">H</text>
        <text x="84" y="42" opacity=".5" proof:overprint="fill">H</text>
        <text x="124" y="42"><tspan opacity=".5">H</tspan></text>
        <text x="164" y="42" fill="#ff0000">H</text>
        <text x="204" y="42" font-family="PROOF Missing Family 729">H</text>
        <text x="244" y="42" text-decoration="underline">H</text>
      </g>
      <rect y="60" width="280" height="16" fill="device-cmyk(.25 0 0 0)"/>
    </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(markup);
    ASSERT_TRUE(doc);
    auto const sheet = render_plates(PlateScene::capture(*doc, 1), 96);
    ASSERT_EQ(sheet.status, RenderStatus::CompleteWithUnknown);
    ASSERT_EQ(sheet.unknown.size(), 280u * 84);
    for (unsigned x = 15; x < 280; x += 40) {
        EXPECT_EQ(sheet.unknown[30 * 280 + x], 255) << x;
        EXPECT_EQ(sheet.unknown[68 * 280 + x], 0) << x;
        EXPECT_NEAR(sheet.data[68 * 280 + x], .25, .001);
    }
}

TEST_F(PlateSceneTest, EnlargedCyanDashesKeepTheirVisibleGaps)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
           width="160" height="40" proof:color-mode="CMYK">
        <path d="M0 0H.0012" fill="none" stroke="device-cmyk(1 0 0 0)" stroke-width=".00006"
              stroke-dasharray=".0002 .0001" stroke-dashoffset="-.00005"
              transform="translate(20 20) scale(100000)"/>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const sheet = render_plates(PlateScene::capture(*doc, 1), 96);
    ASSERT_EQ(sheet.status, RenderStatus::Complete);
    ASSERT_EQ(sheet.data.size(), 4u * 160 * 40);
    for (int x : {2, 12, 28, 42, 59, 89, 104, 117}) {
        EXPECT_NEAR(sheet.data[160 * 20 + 20 + x], (x + 25) % 30 < 20 ? 1. : 0., .001) << x;
    }
}

TEST_F(PlateSceneTest, KnockoutKeepsOnlyTheTopTintAndItsBackdrop)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
           width="100" height="20" proof:color-mode="CMYK">
        <rect width="100" height="20" fill="device-cmyk(1 0 0 0)"/>
        <g proof:knockout="on" opacity=".5">
          <rect width="40" height="20" fill="device-cmyk(0 0 0 1)" opacity=".5"/>
          <rect x="20" width="40" height="20" fill="device-cmyk(0 1 0 0)" fill-opacity=".5"/>
        </g>
        <g proof:knockout="on">
          <rect x="70" width="20" height="20" fill="device-cmyk(0 0 0 1)" opacity=".5"/>
          <rect x="75" width="15" height="20" fill="device-cmyk(0 1 0 0)" stroke="black"/>
        </g>
      </svg>)svg"));
    ASSERT_TRUE(doc);
    auto const sheet = render_plates(PlateScene::capture(*doc, 1), 96);
    ASSERT_EQ(sheet.status, RenderStatus::CompleteWithUnknown);
    ASSERT_EQ(sheet.data.size(), 4u * 100 * 20);
    for (int x : {10, 30, 50}) {
        auto const i = 100 * 10 + x;
        EXPECT_EQ(sheet.unknown[i], 0);
        EXPECT_NEAR(sheet.data[i], .75, 1e-5);
        EXPECT_NEAR(sheet.data[2000 + i], x > 10 ? .25 : 0., 1e-5);
        EXPECT_NEAR(sheet.data[6000 + i], x > 10 ? 0. : .25, 1e-5);
    }
    EXPECT_EQ(sheet.unknown[1080], 255);
}

TEST_F(PlateSceneTest, BoundPicturesRemainUsableAfterTheDocumentCloses)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"svg(
        <svg width="16" height="6" xmlns="http://www.w3.org/2000/svg"
             xmlns:xlink="http://www.w3.org/1999/xlink" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
          <image id="photo" x="2" y="2" width="2" height="1"/>
          <use xlink:href="#photo" x="8"/>
        </svg>)svg"));
    ASSERT_TRUE(doc);
    auto photo = doc->getObjectById("photo")->getRepr();
    auto surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 2, 1);
    std::string png;
    auto const result = cairo_surface_write_to_png_stream(surface, [](void *out, unsigned char const *p, unsigned n) {
        static_cast<std::string *>(out)->append(reinterpret_cast<char const *>(p), n);
        return CAIRO_STATUS_SUCCESS;
    }, &png);
    cairo_surface_destroy(surface);
    ASSERT_EQ(result, CAIRO_STATUS_SUCCESS);
    auto const encoded = g_base64_encode(reinterpret_cast<guchar const *>(png.data()), png.size());
    photo->setAttribute("xlink:href", std::string("data:image/png;base64,") + encoded);
    g_free(encoded);
    auto const tiff = samples_tiff(2, 1, std::string_view("\xff\0\0\0\0\xff\0\0", 8), 4, "\xff\x80");
    ASSERT_TRUE(tiff);
    RetainedSamples::keep(*photo, *tiff, png);
    doc->ensureUpToDate();
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const valid = PlateScene::capture(*doc, 1);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    photo->setAttribute("proof:samples-for", "stale");
    auto const stale = PlateScene::capture(*doc, 1);
    doc.reset();

    auto job = std::async(std::launch::async, [&] { return render_plates(valid, 96); });
    auto const changed = render_plates(stale, 96);
    auto const enlarged = render_plates(valid, 192);
    auto const page = job.get();
    ASSERT_EQ(page.status, RenderStatus::Complete);
    ASSERT_EQ(changed.status, RenderStatus::CompleteWithUnknown);
    ASSERT_EQ(enlarged.status, RenderStatus::CompleteWithUnknown);
    for (unsigned x : {2, 10}) {
        auto const i = 2 * 16 + x;
        EXPECT_FLOAT_EQ(page.data[i], 1);
        EXPECT_FLOAT_EQ(page.data[16 * 6 + i + 1], 128.f / 255);
        EXPECT_EQ(changed.unknown[i], 255);
        EXPECT_EQ(enlarged.unknown[4 * 32 + x * 2], 255);
    }
    EXPECT_EQ(changed.unknown[2 * 16 + 7], 0);
    EXPECT_EQ(enlarged.unknown[4 * 32 + 14], 0);
}

// testfiles/cli_tests/ink-reference.py independently evaluates straight
// colors. One text line is a whole reproducer, including the expected tints.
TEST(InkCompositorTest, IndependentStraightColourReference)
{
    auto const *path = std::getenv("PROOF_INK_REFERENCE");
    if (!path) GTEST_SKIP() << "Generate cases with ink-reference.py first.";
    std::ifstream input(path);
    ASSERT_TRUE(input);
    std::string line;
    unsigned count = 0;
    while (std::getline(input, line)) {
        ++count;
        SCOPED_TRACE(::testing::Message() << "case " << count << ' ' << line);
        InkCompositor page(1, 1, spots);
        std::istringstream row(line);
        char op;
        while (row >> op && op != '=') {
            if (op == 'P') {
                unsigned kind, mode;
                bool overprint;
                double f, q;
                Tints values;
                ASSERT_TRUE(row >> kind >> overprint >> mode >> f >> q);
                for (auto &v : values) ASSERT_TRUE(row >> v);
                InkColour paint;
                switch (kind) {
                    case 0: paint = process(values[0], values[1], values[2], values[3]); break;
                    case 1: paint = spot(S, values[4]); break;
                    case 2: paint = spot(V, values[5]); break;
                    case 3: paint = registration(values[0]); break;
                    case 4: break;
                    default: FAIL() << "Bad paint kind";
                }
                page.paint(paint, {f}, q, overprint, mode);
            } else if (op == 'G') {
                GroupSpec group;
                double mask;
                ASSERT_TRUE(row >> group.isolated >> group.knockout >> group.opacity >> mask);
                group.opacity *= mask;
                page.push_group(group);
            } else if (op == 'E') {
                page.pop_group();
            } else {
                FAIL() << "Unknown operator " << op;
            }
        }
        ASSERT_TRUE(row);
        Tints expected;
        for (auto &v : expected) ASSERT_TRUE(row >> v);
        EXPECT_FALSE(row >> op);
        expect_pixel(std::move(page).finish(), expected);
        if (HasFailure()) return;
    }
    EXPECT_TRUE(input.eof());
    EXPECT_GE(count, 2u);
}

} // namespace
} // namespace Inkscape::Ink

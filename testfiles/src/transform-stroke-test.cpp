// SPDX-License-Identifier: GPL-2.0-or-later
/** @file Transform previews compared with the document's actual commit path, without a window. */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <locale>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <2geom/elliptical-arc.h>
#include <cairomm/surface.h>
#include <gtest/gtest.h>

#include "display/drawing.h"
#include "display/drawing-context.h"
#include "display/drawing-surface.h"
#include "document.h"
#include "document-undo.h"
#include "desktop-style.h"
#include "enums.h"
#include "extension/implementation/implementation.h"
#include "extension/print.h"
#include "inkscape.h"
#include "object/object-set.h"
#include "object/sp-ellipse.h"
#include "object/sp-path.h"
#include "object/sp-rect.h"
#include "object/sp-star.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "object/sp-root.h"
#include "object/stroke-measure.h"
#include "object/stroke-plan.h"
#include "object/even-stroke.h"
#include "path/path-outline.h"
#include "preferences.h"
#include "print.h"
#include "selection.h"
#include "style.h"
#include "svg/svg.h"
#include "ui/dialog/clonetiler.h"
#include "util/transform-objects.h"
#include "xml/repr.h"
#include "xml/node-observer.h"

using namespace Inkscape;

namespace {

class ReprChanges : public XML::NodeObserver
{
public:
    explicit ReprChanges(XML::Node &root) : root(root) { root.addSubtreeObserver(*this); }
    ~ReprChanges() override { root.removeSubtreeObserver(*this); }
    void notifyAttributeChanged(XML::Node &, GQuark, Util::ptr_shared, Util::ptr_shared) override { ++count; }
    void notifyChildAdded(XML::Node &, XML::Node &, XML::Node *) override { ++count; }
    void notifyChildRemoved(XML::Node &, XML::Node &, XML::Node *) override { ++count; }
    void notifyContentChanged(XML::Node &, Util::ptr_shared, Util::ptr_shared) override { ++count; }
    XML::Node &root;
    unsigned count = 0;
};

std::string const path = "<path id='item' d='M 30,30 H 90 V 80 H 30 Z'/>";
std::string const gradient_path =
    "<defs><linearGradient id='paint'><stop stop-color='#f00'/>"
    "<stop offset='1' stop-color='#00f'/></linearGradient></defs>"
    "<path id='item' d='M 30,30 H 90 V 80 H 30 Z' stroke='url(#paint)'/>";
std::vector<std::string> const bodies = {
    path,
    "<rect id='item' x='30' y='30' width='60' height='50'/>",
    "<g id='item'><path id='child' d='M 30,30 H 90 V 80 H 30 Z'/></g>",
    "<defs><path id='source' stroke-width='6' d='M 30,30 H 90 V 80 H 30 Z'/></defs>"
    "<use id='item' xlink:href='#source'/>",
    "<defs><path id='source' d='M 30,30 H 90 V 80 H 30 Z'/></defs><use id='item' xlink:href='#source'/>",
    "<text id='item' x='30' y='70' font-family='sans-serif' font-size='35'>Ab<tspan stroke-width='3'>c</tspan></text>",
    "<ellipse id='item' cx='60' cy='55' rx='30' ry='25'/>",
    "<line id='item' x1='30' y1='30' x2='90' y2='80'/>",
    "<g id='item'><g transform='matrix(1 .2 .1 1 0 0)'><path d='M 30,30 H 90 V 80 H 30 Z'/></g></g>",
    "<defs><clipPath id='clip'><rect width='160' height='160'/></clipPath></defs>"
    "<path id='item' clip-path='url(#clip)' d='M 30,30 H 90 V 80 H 30 Z'/>",
    "<text id='item' x='30' y='70' font-family='sans-serif' font-size='35' style='inline-size:120px'>Abc</text>"
};

std::vector<Geom::Affine> const transforms = {
    Geom::Affine(4, 0, 0, 1, 0, 0),
    Geom::Affine(1, .3, .5, 1, 0, 0),
    Geom::Affine(Geom::Rotate(.4)) * Geom::Translate(90, 0),
    Geom::Affine(Geom::Translate(20, 15)),
    Geom::Affine(Geom::Scale(2)),
    Geom::Affine(-2, 0, 0, 1, 240, 0),
    Geom::Affine(1, 0, 0, .25, 0, 40)
};

class Display
{
public:
    explicit Display(SPDocument &doc) : root(doc.getRoot()), key(SPItem::display_key_new(1))
    {
        drawing.setRoot(root->invoke_show(drawing, key, SP_ITEM_SHOW_DISPLAY));
        drawing.setExact();
        drawing.setCacheBudget(16 * 1024 * 1024);
        drawing.setCacheLimit(Geom::IntRect::from_xywh(0, 0, 640, 420));
    }
    ~Display() { root->invoke_hide(key); }

    std::vector<unsigned char> pixels(double zoom = 1.0)
    {
        drawing.update(Geom::IntRect::infinite(), Geom::Scale(zoom));
        auto area = Geom::IntRect::from_xywh(0, 0, 640, 420);
        auto surface = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, area.width(), area.height());
        auto ds = DrawingSurface(surface->cobj(), area.min());
        auto dc = DrawingContext(ds);
        drawing.render(dc, area);
        EXPECT_EQ(cairo_status(dc.raw()), CAIRO_STATUS_SUCCESS);
        surface->flush();
        auto data = surface->get_data();
        return {data, data + surface->get_stride() * surface->get_height()};
    }

    Drawing drawing;
    SPRoot *root;
    unsigned key;
};

class TransformStrokeTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!Application::exists()) Application::create(false);
        auto prefs = Preferences::get();
        old_scale = prefs->getBool("/options/transform/stroke", true);
        old_preserve = prefs->getBool("/options/preservetransform/value", false);
        prefs->setBool("/options/preservetransform/value", false);
    }
    void TearDown() override
    {
        Preferences::get()->setBool("/options/transform/stroke", old_scale);
        Preferences::get()->setBool("/options/preservetransform/value", old_preserve);
    }

    std::unique_ptr<SPDocument> load(std::string const &body, std::string const &style = "",
                                    std::string const &parent_transform = "")
    {
        return SPDocument::createNewDocFromMem(
            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
            "xmlns:inkscape='http://www.inkscape.org/namespaces/inkscape' "
            "xmlns:sodipodi='http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd' "
            "xmlns:proof='urn:x-proof:document:1' width='640' height='420'><g transform='" + parent_transform +
            "' style='fill:none;stroke:#000;stroke-width:6;stroke-linejoin:round;" + style + "'>" + body + "</g></svg>");
    }

    // Same threshold as the 600 x 300 regression images, including alpha.
    void check_pixels(std::vector<unsigned char> const &a, std::vector<unsigned char> const &b)
    {
        ASSERT_EQ(a.size(), b.size());
        unsigned different = 0;
        Geom::OptRect extent;
        int delta = 0;
        for (size_t i = 0; i < a.size(); i += 4) {
            for (size_t c = i; c < i + 4; ++c) {
                if (std::abs(int(a[c]) - int(b[c])) <= 24) continue;
                ++different;
                extent.expandTo(Geom::Point(i / 4 % 640, i / 4 / 640));
                delta += int(a[i + 3]) - int(b[i + 3]);
                break;
            }
        }
        EXPECT_EQ(different, 0u) << *extent << " alpha delta " << delta;
    }

    void same(std::vector<unsigned char> const &a, std::vector<unsigned char> const &b, bool alpha_only = false)
    {
        ASSERT_EQ(a.size(), b.size());
        double error = 0, ink = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            error += std::abs(int(a[i]) - int(b[i]));
            ink += std::max(a[i], b[i]);
        }
        ASSERT_GT(ink, 0);
        if (alpha_only) {
            max_color_error = std::max(max_color_error, error / ink);
            error = ink = 0;
            for (size_t i = 0; i < a.size(); i += 4) {
                uint32_t pa, pb;
                std::memcpy(&pa, &a[i], 4);
                std::memcpy(&pb, &b[i], 4);
                auto aa = int(pa >> 24), ab = int(pb >> 24);
                error += std::abs(aa - ab);
                ink += std::max(aa, ab);
            }
            ASSERT_GT(ink, 0);
        }
        EXPECT_LT(error / ink, .015);
    }

    void compare(std::string const &body, Geom::Affine const &affine, bool scale,
                 std::string const &style = "", std::string const &parent = "", double zoom = 1,
                 bool alpha_only = false, bool even = false)
    {
        SCOPED_TRACE(body);
        SCOPED_TRACE(scale ? "stroke scaling on" : "stroke scaling off");
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load(body, style, parent);
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item);
        Display display(*doc);
        auto initial = display.pixels(zoom);
        if (even) DocumentUndo::setUndoSensitive(doc.get(), true);
        ObjectSet selection(doc.get());
        selection.set(item);
        auto also = cast<SPItem>(doc->getObjectById("also"));
        Geom::Affine also_original;
        if (also) {
            selection.setList(std::vector<SPItem*>{item, also});
            also_original = also->i2dt_affine();
        }
        auto xml = sp_repr_save_buf(doc->getReprDoc());
        auto serial = doc->serial();
        auto modified = doc->isModifiedSinceSave();
        ReprChanges changes(*doc->getReprRoot());
        auto original = item->i2dt_affine();
        auto width = item->style->stroke_width.computed;
        item->set_i2d_affine(original * affine);
        if (also) also->set_i2d_affine(also_original * affine);
        auto preview = item->getStrokeTransform(item->transform);
        auto view = item->get_arenaitem(display.key);
        ASSERT_TRUE(view);
        selection.setTransformPreview(affine, display.key);
        doc->ensureUpToDate();
        auto before = display.pixels(zoom);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
        EXPECT_EQ(doc->serial(), serial);
        EXPECT_EQ(doc->isModifiedSinceSave(), modified);
        EXPECT_EQ(changes.count, 0u);
        item->setTransformPreview(display.key, std::nullopt);
        selection.applyAffine(affine, false);
        doc->ensureUpToDate();
        item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item);
        EXPECT_TRUE(selection.includes(item));
        if (also) also->setTransformPreview(display.key, std::nullopt);
        // What a clone shows has a pen of its own: only the pixels can be compared.
        if (!also && !is<SPUse>(item)) {
            auto frame = pen_space(*item).inverse() * item->transform;
            for (int i = 0; i < 6; ++i) EXPECT_NEAR(preview.transform[i], frame[i], 1e-5);
            if (item->style->stroke_width.inherit) {
                // adjust_stroke can change computed without writing an inherited width.
                auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
                ASSERT_TRUE(reopened);
                reopened->ensureUpToDate();
                auto saved = cast<SPItem>(reopened->getObjectById("item"));
                ASSERT_TRUE(saved);
                EXPECT_NEAR(saved->style->stroke_width.computed, width * preview.width_expansion, 1e-5);
            } else {
                EXPECT_NEAR(item->style->stroke_width.computed, width * preview.width_expansion, 1e-5);
            }
        }
        if (even) {
            auto outline_bounds = [](SPItem &shape) {
                Geom::PathVector fill, outline;
                EXPECT_TRUE(item_find_paths(&shape, fill, outline));
                return (outline * shape.i2doc_affine()).boundsExact();
            };
            std::vector<Geom::OptRect> leaves;
            measure_strokes(*item, [&](SPItem &leaf, PrintedStroke const &pen) {
                leaves.push_back(outline_bounds(leaf));
                EXPECT_FALSE(pen.uneven());
                EXPECT_NEAR(pen.major, 6 * (scale ? affine.descrim() : 1), .0001);
            });
            EXPECT_FALSE(leaves.empty());
            auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
            ASSERT_TRUE(saved);
            saved->ensureUpToDate();
            unsigned restored = 0;
            auto copy = cast<SPItem>(saved->getObjectById("item"));
            ASSERT_TRUE(copy);
            measure_strokes(*copy, [&](SPItem &leaf, PrintedStroke const &pen) {
                auto outline = outline_bounds(leaf);
                ASSERT_LT(restored, leaves.size());
                auto const &source = leaves[restored++];
                ASSERT_TRUE(outline);
                ASSERT_TRUE(source);
                EXPECT_TRUE(Geom::are_near(source->min(), outline->min(), .01));
                EXPECT_TRUE(Geom::are_near(source->max(), outline->max(), .01));
                EXPECT_FALSE(pen.uneven());
                EXPECT_NEAR(pen.major, 6 * (scale ? affine.descrim() : 1), .0001);
            });
            EXPECT_EQ(restored, leaves.size());
        }
        auto after = display.pixels(zoom);
        same(before, after, alpha_only);
        if (even) {
            DocumentUndo::done(doc.get(), Util::Internal::ContextString("Change shape"), "");
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
            doc->ensureUpToDate();
            same(initial, display.pixels(zoom));
            ASSERT_TRUE(DocumentUndo::redo(doc.get()));
            doc->ensureUpToDate();
            same(after, display.pixels(zoom));
        }
    }

    bool old_scale, old_preserve;
    double max_color_error = 0;
};

using Case = std::tuple<unsigned, unsigned, bool>;
class TransformStrokeReleaseTest : public TransformStrokeTest, public ::testing::WithParamInterface<Case> {};

TEST_P(TransformStrokeReleaseTest, PreviewEqualsActualRelease)
{
    auto [body, transform, scale] = GetParam();
    compare(bodies[body], transforms[transform], scale);
}

INSTANTIATE_TEST_SUITE_P(ObjectsAndAffines, TransformStrokeReleaseTest,
                        ::testing::Combine(::testing::Range(0u, unsigned(bodies.size())),
                                           ::testing::Range(0u, unsigned(transforms.size())), ::testing::Bool()));

TEST_F(TransformStrokeTest, PreservedTransformsMatchRelease)
{
    Preferences::get()->setBool("/options/preservetransform/value", true);
    for (auto scale : {false, true}) for (auto const &body : bodies) compare(body, transforms[0], scale);
}

TEST_F(TransformStrokeTest, ExistingTransformsAndZoomMatchRelease)
{
    for (auto scale : {false, true}) for (auto const &body : bodies) {
        compare(body, transforms[1], scale, "", "matrix(1.2 .1 .3 .9 10 5)", 1.5);
    }
}

TEST_F(TransformStrokeTest, DashesMatchRelease)
{
    for (auto scale : {false, true}) for (auto const &body : bodies) {
        compare(body, transforms[0], scale, "stroke-dasharray:8,3;stroke-dashoffset:2");
    }
}

TEST_F(TransformStrokeTest, TextDashLengthsAndPhaseScaleWithWidth)
{
    // A uniform scale can be folded into the font and pen. Comparing the
    // preview to release alone let both of them keep the old dash lengths.
    std::string const cases[] = {
        "<text id='item' x='30' y='60' stroke-width='2' stroke-dasharray='8 3' stroke-dashoffset='-1'>ABC</text>",
        "<text id='item' x='30' y='60' style='stroke-width:2;stroke-dasharray:8 3;stroke-dashoffset:-1'>ABC</text>",
        "<text id='item' x='30' y='60' style='stroke-width:2' stroke-dasharray='8 3' stroke-dashoffset='-1'>ABC</text>",
        "<text id='item' x='30' y='60' stroke-width='1.5pt' stroke-dasharray='6pt 2.25pt' stroke-dashoffset='-.75pt'>ABC</text>",
        "<style>.pen {stroke-width:2;stroke-dasharray:8 3;stroke-dashoffset:-1}</style>"
        "<text id='item' x='30' y='60' class='pen'>ABC</text><text id='other' x='30' y='200' class='pen'>D</text>",
        "<style>.pen {stroke-width:2;stroke-dasharray:8 3;stroke-dashoffset:-1}</style>"
        "<text id='item' x='30' y='60'><tspan id='run' class='pen'>ABC</tspan></text>",
        "<text id='item' x='30' y='60'><tspan id='run' stroke-width='2' stroke-dasharray='8 3' "
        "stroke-dashoffset='-1'>ABC</tspan></text>",
        "<text id='item' x='30' y='60' stroke-width='2' stroke-dashoffset='-1'>"
        "<tspan id='run' stroke-dasharray='8 3'>ABC</tspan></text>",
        "<text id='item' x='30' y='60' stroke-width='2' stroke-dasharray='8 3' stroke-dashoffset='-1'>"
        "<tspan id='run'>ABC</tspan></text>",
        "<g stroke-width='2' stroke-dasharray='8 3' stroke-dashoffset='-1'>"
        "<text id='item' x='30' y='60' stroke-width='inherit' stroke-dasharray='inherit' stroke-dashoffset='inherit'>ABC</text></g>",
        "<g stroke-width='2' stroke-dasharray='8 3' stroke-dashoffset='-1'><text id='item' x='30' y='60'>ABC</text></g>"
    };
    for (auto const &body : cases) for (bool scale : {false, true}) {
        SCOPED_TRACE(::testing::Message() << body << " scale stroke " << scale);
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load(body, "font-size:30px;font-family:Arial");
        doc->ensureUpToDate();
        auto check = [](SPDocument &doc, double factor) {
            auto item = cast<SPItem>(doc.getObjectById("item"));
            ASSERT_TRUE(item);
            auto run = doc.getObjectById("run");
            auto style = (run ? run : item)->style;
            double const frame = item->i2doc_affine().descrim();
            EXPECT_NEAR(style->stroke_width.computed * frame, 2 * factor, 1e-5);
            auto const &dashes = style->stroke_dasharray.values;
            ASSERT_EQ(dashes.size(), 2u);
            EXPECT_NEAR(dashes[0].computed * frame, 8 * factor, 1e-5);
            EXPECT_NEAR(dashes[1].computed * frame, 3 * factor, 1e-5);
            EXPECT_NEAR(style->stroke_dashoffset.computed * frame, -factor, 1e-5);
            if (auto other = doc.getObjectById("other")) {
                EXPECT_EQ(other->style->stroke_width.computed, 2);
                ASSERT_EQ(other->style->stroke_dasharray.values.size(), 2u);
                EXPECT_EQ(other->style->stroke_dasharray.values[0].computed, 8);
                EXPECT_EQ(other->style->stroke_dashoffset.computed, -1);
            }
        };
        check(*doc, 1);
        auto item = cast<SPItem>(doc->getObjectById("item"));
        Display display(*doc);
        auto initial = display.pixels();
        Selection selection(doc.get());
        selection.set(item);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        ReprChanges watch(*doc->getReprRoot());
        Geom::Affine const edit = Geom::Scale(2);
        item->set_i2d_affine(item->i2dt_affine() * edit);
        selection.setTransformPreview(edit, display.key);
        doc->ensureUpToDate();
        auto preview = display.pixels();
        EXPECT_EQ(watch.count, 0u);
        item->setTransformPreview(display.key, std::nullopt);
        selection.applyAffine(edit, false);
        doc->ensureUpToDate();
        auto result = display.pixels();
        same(preview, result);
        check(*doc, scale ? 2 : 1);
        auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(saved);
        saved->ensureUpToDate();
        check(*saved, scale ? 2 : 1);
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Scale type"), "");
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        check(*doc, 1);
        same(initial, display.pixels());
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        doc->ensureUpToDate();
        check(*doc, scale ? 2 : 1);
        same(result, display.pixels());
    }
}

TEST_F(TransformStrokeTest, ExplicitAndInheritedStrokePropertiesMatchRelease)
{
    std::vector<std::string> const cases = {
        "<path id='item' d='M 30,30 H 90 V 80 H 30 Z' style='stroke-dasharray:8,3;stroke-dashoffset:2'/>",
        "<g id='item' style='stroke-dasharray:8,3;stroke-dashoffset:2'><path d='M 30,30 H 90 V 80 H 30 Z'/></g>",
        "<g id='item'><path d='M 30,30 H 90 V 80 H 30 Z' style='stroke-dasharray:8,3;stroke-dashoffset:2'/></g>",
        "<path id='item' d='M 30,30 H 90 V 80 H 30 Z' style='stroke-width:inherit'/>",
        "<g id='item'><path d='M 30,30 H 90 V 80 H 30 Z' style='stroke-width:inherit'/></g>"
    };
    for (auto scale : {false, true}) for (auto const &body : cases) for (auto const &affine : transforms) {
        compare(body, affine, scale);
    }
}

TEST_F(TransformStrokeTest, NonScalingStrokesMatchRelease)
{
    for (auto scale : {false, true}) for (auto const &body : bodies) for (auto const &affine : transforms) {
        compare(body, affine, scale, "vector-effect:non-scaling-stroke");
    }
}

TEST_F(TransformStrokeTest, MarkersMatchRelease)
{
    std::string const markers =
        "<defs><marker id='arrow' orient='auto' markerWidth='4' markerHeight='4' refX='1' refY='2'>"
        "<path d='M 0,0 4,2 0,4 Z' fill='#000' stroke='none'/></marker></defs>"
        "<path id='item' d='M 30,30 L 90,80' marker-start='url(#arrow)' marker-end='url(#arrow)'/>";
    for (auto scale : {false, true}) for (auto const &affine : transforms) compare(markers, affine, scale);
    Preferences::get()->setBool("/options/preservetransform/value", true);
    for (auto scale : {false, true}) compare(markers, transforms[1], scale);
}

TEST_F(TransformStrokeTest, GradientStrokeGeometryMatchesRelease)
{
    for (auto scale : {false, true}) for (auto const &affine : transforms) {
        compare(gradient_path, affine, scale, "", "", 1, true);
    }
    RecordProperty("gradient_rgba_error_max", std::to_string(max_color_error));
    EXPECT_LT(max_color_error, .015);
}

TEST_F(TransformStrokeTest, GradientTranslationGeometryWithoutPreviewOverride)
{
    auto doc = load(gradient_path);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display display(*doc);
    auto item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item);
    ObjectSet selection(doc.get());
    selection.set(item);
    item->set_i2d_affine(item->i2dt_affine() * transforms[3]);
    doc->ensureUpToDate();
    auto before = display.pixels();
    selection.applyAffine(transforms[3], false);
    doc->ensureUpToDate();
    same(before, display.pixels(), true);
    RecordProperty("gradient_rgba_error_without_preview", std::to_string(max_color_error));
}

TEST_F(TransformStrokeTest, CloneAndOriginalTogetherMatchRelease)
{
    std::string const body = "<path id='also' stroke-width='6' d='M 30,30 H 90 V 80 H 30 Z'/>"
                             "<use id='item' xlink:href='#also' transform='translate(100)'/>";
    for (auto scale : {false, true}) for (auto const &affine : transforms) compare(body, affine, scale);
}

TEST_F(TransformStrokeTest, TextDecorationsMatchRelease)
{
    for (auto scale : {false, true}) for (auto const &affine : transforms) {
        compare(bodies[5], affine, scale, "text-decoration:underline line-through");
    }
}

TEST_F(TransformStrokeTest, CloneAndTransformedOriginalMoveTogether)
{
    std::string const body =
        "<path id='also' transform='matrix(1.2 .1 .3 .9 0 0)' stroke-width='6' d='M 30,30 H 90 V 80 H 30 Z'/>"
        "<use id='item' xlink:href='#also' transform='translate(100)'/>";
    for (auto scale : {false, true}) compare(body, transforms[3], scale);
}

TEST_F(TransformStrokeTest, HairlineBelongsToTheClone)
{
    auto const hairline = "stroke-width:1;vector-effect:non-scaling-stroke;-inkscape-stroke:hairline";
    for (auto ref : {"line", "group", "nested"}) {
        SCOPED_TRACE(ref);
        auto doc = load(std::string(
            "<defs><path id='line' d='M10 30H160' stroke-width='8'/>"
            "<g id='group'><path d='M10 30H160' stroke-width='8'/></g>"
            "<use id='nested' xlink:href='#group'/></defs>"
            "<use id='item' xlink:href='#") + ref + "'/>"
            "<use id='other' xlink:href='#line' y='40'/>");
        auto reference = load(std::string("<path d='M10 30H160' style='") + hairline +
                              "'/><path d='M10 70H160' stroke-width='8'/>");
        doc->ensureUpToDate();
        reference->ensureUpToDate();
        Display display(*doc), expected(*reference);
        auto original = display.pixels(2);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        auto use = cast<SPUse>(doc->getObjectById("item"));
        ASSERT_TRUE(use);
        use->setAttribute("style", hairline);
        doc->ensureUpToDate();
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Hairline"), "");
        // This fixture's cached Drawing keeps its first zoom. Use independent
        // views for 1x and the existing 2x view for the live style change.
        same(expected.pixels(2), display.pixels(2));
        same(Display(*reference).pixels(), Display(*doc).pixels());
        auto source = doc->getObjectById("line");
        ASSERT_TRUE(source);
        EXPECT_EQ(source->style->stroke_width.computed, 8);
        EXPECT_FALSE(source->style->stroke_extensions.hairline);
        auto copy = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(copy);
        copy->ensureUpToDate();
        Display saved(*copy);
        same(expected.pixels(2), saved.pixels(2));
        auto clone = cast<SPUse>(copy->getObjectById("item"));
        ASSERT_TRUE(clone);
        ASSERT_TRUE(clone->unlink());
        copy->ensureUpToDate();
        same(expected.pixels(2), saved.pixels(2));
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        same(original, display.pixels(2));
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        doc->ensureUpToDate();
        same(expected.pixels(2), display.pixels(2));

        // As in both width controls, returning to a numeric pen clears
        // both extension properties before fitting the instance width.
        use->setAttribute("style", "stroke-width:4");
        match_clone_widths({use}, 4);
        doc->ensureUpToDate();
        auto width = shown_stroke_width(*use);
        ASSERT_TRUE(width);
        EXPECT_NEAR(*width, 4, 1e-6);
        EXPECT_EQ(source->style->stroke_width.computed, 8);
    }
}

TEST_F(TransformStrokeTest, HairlineDashesMatchRelease)
{
    for (auto scale : {false, true}) for (auto const &affine : transforms) {
        compare("<path id='item' style='-inkscape-stroke:hairline;stroke-dasharray:8,3' d='M 30,30 H 90 V 80 H 30 Z'/>",
                affine, scale);
    }
}

TEST_F(TransformStrokeTest, PatternStrokeMatchesRelease)
{
    std::string const pattern =
        "<defs><pattern id='paint' patternUnits='userSpaceOnUse' width='10' height='10'>"
        "<rect width='5' height='10' fill='#08f' stroke='none'/></pattern></defs>"
        "<path id='item' d='M 30,30 H 90 V 80 H 30 Z' stroke='url(#paint)'/>";
    for (auto scale : {false, true}) for (auto const &affine : transforms) {
        compare(pattern, affine, scale);
    }
}

TEST_F(TransformStrokeTest, LargeCachedShapeMatchesRelease)
{
    std::string const large = "<path id='item' d='M 30,30 H 420 V 240 H 30 Z'/>";
    for (auto scale : {false, true}) compare(large, Geom::Affine(1.1, 0, 0, .8, 0, 0), scale);
}

TEST_F(TransformStrokeTest, ClearingPreviewRestoresOriginalRenderingWithoutWriting)
{
    auto doc = load(bodies[0]);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display display(*doc);
    auto original = display.pixels();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    auto affine = item->i2dt_affine();
    auto xml = sp_repr_save_buf(doc->getReprDoc());
    auto view = item->get_arenaitem(display.key);
    for (auto const &transform : transforms) {
        item->set_i2d_affine(affine * transform);
        item->setTransformPreview(display.key, item->getStrokeTransform(item->transform));
        doc->ensureUpToDate();
        display.pixels();
        item->setTransformPreview(display.key, std::nullopt);
        item->set_i2d_affine(affine);
        doc->ensureUpToDate();
        EXPECT_EQ(display.pixels(), original);
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
    }
}

TEST_F(TransformStrokeTest, SnapshotDefersPreviewAndRestorationWithoutWriting)
{
    auto doc = load(path);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display display(*doc);
    auto original_pixels = display.pixels();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    auto original = item->i2dt_affine();
    ReprChanges changes(*doc->getReprRoot());
    display.drawing.snapshot();
    item->set_i2d_affine(original * transforms[0]);
    item->setTransformPreview(display.key, item->getStrokeTransform(item->transform));
    doc->ensureUpToDate();
    item->setTransformPreview(display.key, std::nullopt);
    item->set_i2d_affine(original);
    doc->ensureUpToDate();
    display.drawing.unsnapshot();
    EXPECT_EQ(display.pixels(), original_pixels);
    EXPECT_EQ(changes.count, 0u);
}

TEST_F(TransformStrokeTest, ManySelectedItemsPreviewWithoutWriting)
{
    Preferences::get()->setBool("/options/transform/stroke", false);
    std::string body;
    constexpr unsigned count = 1000;
    for (unsigned i = 0; i < count; ++i) {
        body += "<path id='p" + std::to_string(i) + "' transform='translate(" +
                std::to_string(5 * (i % 100)) + "," + std::to_string(8 * (i / 100)) +
                ")' d='M 0,0 h 3 v 5 h -3 Z' stroke-width='1'/>";
    }
    auto doc = load(body);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display display(*doc);
    display.pixels();
    std::vector<SPItem*> items;
    std::vector<Geom::Affine> originals;
    for (unsigned i = 0; i < count; ++i) {
        auto item = cast<SPItem>(doc->getObjectById("p" + std::to_string(i)));
        ASSERT_TRUE(item);
        items.push_back(item);
        originals.push_back(item->i2dt_affine());
    }
    ObjectSet selection(doc.get());
    selection.setList(items);
    ReprChanges changes(*doc->getReprRoot());
    auto xml = sp_repr_save_buf(doc->getReprDoc());
    std::chrono::nanoseconds planning{};
    for (auto const &affine : transforms) {
        auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < count; ++i) items[i]->set_i2d_affine(originals[i] * affine);
        selection.setTransformPreview(affine, display.key);
        planning += std::chrono::steady_clock::now() - start;
        doc->ensureUpToDate();
        display.pixels();
    }
    for (unsigned i = 0; i < count; ++i) {
        items[i]->setTransformPreview(display.key, std::nullopt);
        items[i]->set_i2d_affine(originals[i]);
    }
    doc->ensureUpToDate();
    EXPECT_EQ(changes.count, 0u);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), xml);
    RecordProperty("planning_us_per_1000_items", std::to_string(
        std::chrono::duration_cast<std::chrono::microseconds>(planning).count() / transforms.size()));
}

std::vector<std::string> const shapes = {
    path, bodies[7], bodies[1], bodies[6],
    "<path id='item' sodipodi:type='arc' sodipodi:cx='60' sodipodi:cy='55' sodipodi:rx='30' sodipodi:ry='24' "
        "sodipodi:start='0' sodipodi:end='4' d='M90,55A30,24 0 1 1 40,36Z'/>",
    "<path id='item' sodipodi:type='star' sodipodi:cx='60' sodipodi:cy='55' sodipodi:sides='5' "
        "sodipodi:r1='30' sodipodi:r2='15' sodipodi:arg1='0' sodipodi:arg2='0.62831853'/>",
    "<path id='item' sodipodi:type='spiral' sodipodi:cx='60' sodipodi:cy='55' sodipodi:expansion='1' "
        "sodipodi:revolution='2' sodipodi:radius='26' sodipodi:argument='0' sodipodi:t0='0'/>",
    "<g id='item' opacity='.75'><path d='M15,15h50v20'/><rect x='30' y='45' width='60' height='40'/></g>",
    "<g id='item'><g transform='translate(10 12)'><g><path d='M15,15h50v20'/></g></g></g>"
};

std::vector<Geom::Affine> const edits = {
    transforms[3], transforms[2], transforms[4], Geom::Scale(5, 1), Geom::Scale(2, .5),
    transforms[1], Geom::Affine(-1, 0, 0, 1, 140, 0), Geom::Affine(1, 0, 0, .0001, 0, 40)
};

class EvenStrokeTest : public TransformStrokeTest, public ::testing::WithParamInterface<Case> {};
TEST_P(EvenStrokeTest, PhysicalWidthAndPreview)
{
    auto [s, t, scale] = GetParam();
    compare(shapes[s], edits[t], scale, "", "", 1, false, true);
}

INSTANTIATE_TEST_SUITE_P(ShapesAndGroups, EvenStrokeTest,
                         ::testing::Combine(::testing::Range(0u, unsigned(shapes.size())),
                                            ::testing::Range(0u, unsigned(edits.size())), ::testing::Bool()));

TEST_F(TransformStrokeTest, CircularStrokeMakesAnAnnulusOrADisk)
{
    for (auto const &shape : {"<circle cx='40' cy='70' r='50'",
                              "<path d='M90 70 A50 50 0 0 0 -10 70 A50 50 0 0 0 90 70 Z'"}) {
        for (auto width : {"10mm", "100", "200"}) {
            SCOPED_TRACE(std::string(shape) + " " + width);
            auto doc = load(std::string(shape) + " id='item' stroke-width='" + width + "'/>");
            doc->ensureUpToDate();
            auto item = cast<SPItem>(doc->getObjectById("item"));
            ASSERT_TRUE(item);
            auto half = 0.5 * item->style->stroke_width.computed;
            Geom::Point const center(40, 70);
            for (auto bounds_only : {true, false}) {
                Geom::PathVector fill, stroke;
                ASSERT_TRUE(item_find_paths(item, fill, stroke, bounds_only));
                ASSERT_EQ(stroke.size(), half < 50 ? 2u : 1u);
                EXPECT_EQ(std::abs(stroke.winding(center)), half < 50 ? 0 : 1);
                EXPECT_EQ(std::abs(stroke.winding({75, 70})), 1);
                EXPECT_EQ(stroke.winding({191, 70}), 0);
                for (size_t i = 0; i < stroke.size(); ++i) {
                    auto const &ring = stroke[i];
                    EXPECT_TRUE(ring.closed());
                    ASSERT_EQ(ring.size_open(), 4u);
                    for (auto const &curve : ring) {
                        ASSERT_TRUE(dynamic_cast<Geom::EllipticalArc const *>(&curve));
                        for (auto t : {0., .3, .7, 1.}) {
                            EXPECT_NEAR(Geom::distance(curve.pointAt(t), center), 50 + (i ? -half : half), 1e-9);
                        }
                    }
                }
            }
        }
    }
}

TEST_F(TransformStrokeTest, CircularStrokePreservesAreaAcrossArcJoins)
{
    // The units here stand for mm. All forty source arcs belong to a
    // single turn. Sample both offset contours independently of their
    // bounds, with an error allowance below 1 micron times the perimeter.
    auto const r = 300 / (2 * M_PI);
    std::ostringstream data;
    data.imbue(std::locale::classic());
    data << std::setprecision(17) << "<path id='item' stroke-width='1' d='M" << r << " 0";
    for (int i = 1; i <= 40; ++i) {
        auto angle = 2 * M_PI * i / 40;
        data << " A" << r << " " << r << " 0 0 1 " << r * std::cos(angle) << " " << r * std::sin(angle);
    }
    data << " Z'/>";
    auto doc = load(data.str());
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item);
    Geom::PathVector fill, stroke;
    ASSERT_TRUE(item_find_paths(item, fill, stroke));
    ASSERT_EQ(stroke.size(), 2u);
    double area = 0;
    for (size_t i = 0; i < stroke.size(); ++i) {
        auto const &ring = stroke[i];
        ASSERT_EQ(ring.size_open(), 4u);
        auto previous = ring.initialPoint();
        double error = 0;
        for (int j = 1; j <= 10000; ++j) {
            auto point = ring.pointAt(j / 2500.);
            error = std::max(error, std::abs(Geom::L2(point) - (r + (i ? -.5 : .5))));
            area += .5 * (previous.x() * point.y() - previous.y() * point.x());
            previous = point;
        }
        EXPECT_LT(error, 1e-8);
    }
    EXPECT_NEAR(std::abs(area), 300., .0001);
}

TEST_F(TransformStrokeTest, CircularStrokeSkipsOtherCurvesAndPens)
{
    for (auto spec : {
             "<ellipse rx='50' ry='40'",
             "<circle r='50' stroke-dasharray='14 16'",
             "<circle r='50' proof:even-stroke='true' transform='scale(3 1)'",
             "<path d='M50 0 A50 50 0 1 1 0 -50 Z'",
             "<path d='M50 0 A50 50 0 0 1 -50 0 A50 50 0 0 1 50 0 "
             "A50 50 0 0 1 -50 0 A50 50 0 0 1 50 0 Z'",
             "<path d='M50 0 A50 50 0 0 1 -50 0 A50 50 0 0 1 50 0 Z M0 0 L10 10'"}) {
        SCOPED_TRACE(spec);
        auto doc = load(std::string(spec) + " id='item'/>");
        doc->ensureUpToDate();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item);
        Geom::PathVector fill, stroke;
        ASSERT_TRUE(item_find_paths(item, fill, stroke));
        // These all require the general outline. Replacing them with two
        // concentric four-arc paths would silently change the drawing.
        bool ring = stroke.size() == 2;
        for (auto const &path : stroke) {
            ring &= path.size_open() == 4;
            for (auto const &segment : path) ring &= dynamic_cast<Geom::EllipticalArc const *>(&segment) != nullptr;
        }
        EXPECT_FALSE(ring);
    }
}

TEST_F(TransformStrokeTest, CircularStrokeSurvivesExtremeScaleAndUndo)
{
    auto doc = load("<circle id='item' r='0.0005' stroke-width='0.0002' "
                    "transform='translate(200 160) scale(-100000 100000)'/>");
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    ObjectSet selection(doc.get());
    selection.set(item);
    ASSERT_TRUE(selection.strokesToPaths());
    doc->ensureUpToDate();
    auto check = [](SPDocument &d) {
        auto converted = cast<SPPath>(d.getObjectById("item"));
        ASSERT_TRUE(converted && converted->curve());
        auto result = *converted->curve() * converted->i2doc_affine();
        ASSERT_EQ(result.size(), 2u);
        EXPECT_EQ(result.winding({200, 160}), 0);
        EXPECT_EQ(std::abs(result.winding({150, 160})), 1);
        EXPECT_EQ(result.winding({261, 160}), 0);
        auto box = result.boundsExact();
        ASSERT_TRUE(box);
        EXPECT_NEAR(box->width(), 120, .0001);
        EXPECT_NEAR(box->height(), 120, .0001);
    };
    check(*doc);
    auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    saved->ensureUpToDate();
    check(*saved);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    ASSERT_TRUE(is<SPGenericEllipse>(doc->getObjectById("item")));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    check(*doc);
}

TEST_F(TransformStrokeTest, EnlargedDashesKeepTheirVisibleGaps)
{
    auto doc = load("<path d='M0 0H.0012' stroke-width='.00006' stroke-dasharray='.0002 .0001' "
                    "stroke-dashoffset='-.00005' transform='translate(20 20) scale(100000)'/>"
                    "<path d='M0 0H.0012' stroke-width='.00006' stroke-dasharray='.0002 .0001' "
                    "stroke-dashoffset='-.00005' style='paint-order:stroke fill' "
                    "transform='translate(140 40) scale(-100000 100000)'/>"
                    "<path d='M20 60H140'/>");
    doc->ensureUpToDate();
    Display display(*doc);
    auto image = display.pixels();
    auto painted = [&](int x, int y) { return image[(y * 640 + x) * 4 + 3] > 127; };
    for (int x : {2, 12, 28, 42, 59, 89, 104, 117}) {
        SCOPED_TRACE(x);
        bool on = (x + 25) % 30 < 20;
        EXPECT_EQ(painted(20 + x, 20), on);
        EXPECT_EQ(painted(139 - x, 40), on);
        EXPECT_TRUE(painted(20 + x, 60));
    }
}

TEST_F(TransformStrokeTest, OutlinedDashesUseLocalLengthsAndWrapThePhase)
{
    // Four ways of drawing the same 120-unit rule, plus the phase and
    // odd-length equivalents. Check the actual paint at each unit midpoint.
    struct Example {
        char const *attrs;
        int period;
        int painted;
        int offset;
    };
    for (auto const &[attrs, period, painted, offset] : std::vector<Example>{
            {"d='M0 0H120' stroke-width='6' stroke-dasharray='20 10'", 30, 20, 0},
            {"d='M0 0H600' stroke-width='30' stroke-dasharray='100 50' transform='scale(.2)'", 30, 20, 0},
            {"d='M0 0H30' stroke-width='1.5' stroke-dasharray='5 2.5' transform='scale(4)'", 30, 20, 0},
            {"d='M0 0H.0012' stroke-width='.00006' stroke-dasharray='.0002 .0001' transform='scale(100000)'", 30, 20, 0},
            {"d='M0 0H120' stroke-dasharray='20 10' stroke-dashoffset='-5'", 30, 20, 25},
            {"d='M0 0H120' stroke-dasharray='20 10' stroke-dashoffset='85'", 30, 20, 25},
            {"d='M0 0H120' stroke-dasharray='10' stroke-dashoffset='15'", 20, 10, 15},
            {"d='M0 0H120' stroke-dasharray='10 10' stroke-dashoffset='15'", 20, 10, 15},
            {"d='M0 0H120' stroke-dasharray='10' stroke-dashoffset='-45'", 20, 10, 15}}) {
        SCOPED_TRACE(attrs);
        auto doc = load(std::string("<path id='item' ") + attrs + "/>");
        doc->ensureUpToDate();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item);
        Geom::PathVector fill, stroke;
        ASSERT_TRUE(item_find_paths(item, fill, stroke));
        stroke *= item->i2doc_affine();
        ASSERT_FALSE(stroke.empty());
        for (int x = 0; x < 120; ++x) {
            auto const expected = (x + offset) % period < painted;
            if ((stroke.winding({x + .5, 0}) != 0) != expected) {
                ADD_FAILURE() << "Wrong paint at " << x + .5;
                break;
            }
        }
        auto box = stroke.boundsExact();
        ASSERT_TRUE(box);
        EXPECT_NEAR(box->height(), 6, .002);
    }
}

TEST_F(TransformStrokeTest, ReplaceMoveUndoAndOutline)
{
    auto doc = load("<g id='item' transform='scale(2,1)'><path id='p' d='M 0,0 H 80 V 50'/></g>");
    doc->ensureUpToDate();
    auto group = cast<SPItem>(doc->getObjectById("item"));
    auto check = [](SPItem &parent, double major, double minor) {
        int count = 0;
        measure_strokes(parent, [&](auto &, PrintedStroke const &p) {
            ++count;
            EXPECT_NEAR(p.major, major, .0001);
            EXPECT_NEAR(p.minor, minor, .0001);
        });
        EXPECT_EQ(count, 1);
    };
    check(*group, 12, 6);
    group->move_rel(Geom::Translate(3, 4));
    doc->ensureUpToDate();
    check(*group, 12, 6);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    DocumentUndo::done(doc.get(), Util::Internal::ContextString("Move"), "");
    Preferences::get()->setBool("/options/transform/stroke", false);
    transform_item(*group, Geom::Scale(5, 1), TransformReason::ReplaceMatrix);
    doc->ensureUpToDate();
    DocumentUndo::done(doc.get(), Util::Internal::ContextString("Replace matrix"), "");
    auto w = 6 * std::sqrt(2.);
    check(*group, w, w);
    auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    saved->ensureUpToDate();
    for (auto d : {doc.get(), saved.get()}) {
        auto p = cast<SPItem>(d->getObjectById("p"));
        Geom::PathVector fill, stroke;
        ASSERT_TRUE(item_find_paths(p, fill, stroke));
        auto bounds = stroke.boundsExact();
        ASSERT_TRUE(bounds);
        EXPECT_NEAR(bounds->height(), 50 + w / 2, .002);
    }
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    check(*group, 12, 6);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    check(*group, w, w);
}

TEST_F(TransformStrokeTest, FixedPaintMatchesRelease)
{
    auto prefs = Preferences::get();
    auto old_gradient = prefs->getBool("/options/transform/gradient", true);
    auto old_pattern = prefs->getBool("/options/transform/pattern", true);
    prefs->setBool("/options/transform/gradient", false);
    prefs->setBool("/options/transform/pattern", false);
    compare(gradient_path, edits[3], false);
    compare(gradient_path, edits[0], true);
    compare("<defs><pattern id='stripes' patternUnits='userSpaceOnUse' width='10' height='10'>"
            "<rect width='5' height='10' fill='red' stroke='none'/></pattern></defs>"
            "<g id='item'><path fill='url(#stripes)' d='M30 30H90V80H30Z'/></g>", edits[3], true);
    prefs->setBool("/options/transform/gradient", old_gradient);
    prefs->setBool("/options/transform/pattern", old_pattern);
}

TEST_F(TransformStrokeTest, ResourcesStayWithTheShape)
{
    auto clip = "<defs><clipPath id='cut'><rect width='65' height='70'/></clipPath></defs>";
    auto mask = "<defs><mask id='window'><rect width='65' height='70' fill='white' stroke='none'/></mask></defs>";
    auto gradient = "<defs><linearGradient id='ramp' gradientTransform='rotate(12)'><stop stop-color='red'/>"
                    "<stop offset='1' stop-color='blue'/></linearGradient></defs>";
    auto markers = "<defs><marker id='tip' orient='auto' markerWidth='4' markerHeight='4' refY='2'>"
                   "<path d='M0,0 4,2 0,4Z' fill='black' stroke='none'/></marker></defs>";
    for (auto scale : {false, true}) {
        for (auto edit : {edits[3], edits[5]}) {
            compare(clip + std::string("<g id='item' clip-path='url(#cut)'><path d='M30 30H90V80H30Z'/></g>"), edit, scale);
            compare(mask + std::string("<path id='item' mask='url(#window)' d='M30 30H90V80H30Z'/>"), edit, scale);
            compare(gradient + std::string("<g id='item'><path stroke='url(#ramp)' d='M30 30H90V80H30Z'/></g>"), edit, scale);
            compare(markers + std::string("<g id='item'><path marker-end='url(#tip)' d='M30 30L90 80'/></g>"), edit, scale);
            compare("<g id='item'><path d='M30 30H90V80H30Z'/></g>", edit, scale,
                    "stroke-dasharray:7,3;stroke-dashoffset:2;", "scale(1.4,1)");
        }
    }
}

TEST_F(TransformStrokeTest, SharedClipForkAndRetainedSibling)
{
    auto doc = load("<defs><clipPath id='cut'><rect width='70' height='80'/></clipPath>"
                    "<path id='source' d='M0 0L15 15'/></defs>"
                    "<path id='other' clip-path='url(#cut)' d='M45 45h55'/>"
                    "<g id='item' opacity='.6'><path id='p' clip-path='url(#cut)' d='M30 30h60'/>"
                    "<use id='copy' xlink:href='#source'/></g>");
    doc->ensureUpToDate();
    auto group = cast<SPItem>(doc->getObjectById("item"));
    auto other = cast<SPItem>(doc->getObjectById("other"));
    auto clip = other->getClipObject();
    ASSERT_TRUE(clip);
    ObjectSet selection(doc.get());
    selection.set(group);
    selection.applyAffine(edits[3]);
    doc->ensureUpToDate();
    EXPECT_EQ(doc->getObjectById("item"), group);
    EXPECT_TRUE(group->transform.isIdentity());
    EXPECT_EQ(other->getClipObject(), clip);
    auto path = cast<SPItem>(doc->getObjectById("p"));
    EXPECT_NE(path->getClipObject(), nullptr);
    EXPECT_NE(path->getClipObject(), clip);
    unsigned n = 0;
    measure_strokes(*group, [&](auto &owner, PrintedStroke const &p) {
        ++n;
        EXPECT_FALSE(p.uneven()) << owner.getId();
        EXPECT_NEAR(p.major, 6 * edits[3].descrim(), 1e-4) << owner.getId();
    });
    EXPECT_EQ(n, 2u);
}

TEST_F(TransformStrokeTest, SharedClipDefinitionTransformSurvivesMoveAndUndo)
{
    constexpr auto style = "fill:#036;stroke:none;";
    auto doc = load("<defs><clipPath id='cut' transform='scale(2 1)'>"
                    "<rect x='10' y='20' width='20' height='20'/></clipPath></defs>"
                    "<path id='item' clip-path='url(#cut)' d='M0 0H120V100H0Z'/>"
                    "<path id='other' transform='translate(180 0)' clip-path='url(#cut)' d='M0 0H120V100H0Z'/>", style);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display view(*doc);
    auto const before = view.pixels();
    auto check = [&](int x, int y) {
        auto truth = load("<rect x='" + std::to_string(x) + "' y='" + std::to_string(y) +
                          "' width='40' height='20'/><rect x='205' y='24' width='40' height='20'/>", style);
        truth->ensureUpToDate();
        same(Display(*truth).pixels(), view.pixels());
    };
    auto cut = doc->getObjectById("cut");
    ASSERT_TRUE(cut);
    cut->setAttribute("transform", "matrix(2 0 0 1 5 4)");
    doc->ensureUpToDate();
    EXPECT_NE(before, view.pixels());
    check(25, 24);
    DocumentUndo::done(doc.get(), Util::Internal::ContextString("Adjust clip"), "");
    auto item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item);
    ObjectSet objects(doc.get());
    objects.set(item);
    objects.applyAffine(Geom::Translate(16, 54));
    doc->ensureUpToDate();
    check(41, 78);
    DocumentUndo::done(doc.get(), Util::Internal::ContextString("Move clipped path"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    check(25, 24);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    check(41, 78);
}

TEST_F(TransformStrokeTest, SharedClipIntersectionSurvivesMoveAndUndo)
{
    constexpr auto style = "fill:#036;stroke:none;";
    auto doc = load("<defs><clipPath id='outer' clip-path='url(#limit)'>"
                    "<rect x='10' y='10' width='90' height='60'/></clipPath>"
                    "<clipPath id='limit'><rect x='20' y='20' width='40' height='35'/></clipPath>"
                    "<clipPath id='alternate'><rect x='40' y='30' width='20' height='10'/></clipPath></defs>"
                    "<path id='item' clip-path='url(#outer)' d='M0 0H130V100H0Z'/>"
                    "<path id='other' transform='translate(180 0)' clip-path='url(#outer)' d='M0 0H130V100H0Z'/>",
                    style);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display view(*doc);
    auto check = [&](int x, int y, int width, int height, int dx = 0, int dy = 0) {
        auto rect = [&](int left, int top) {
            return "<rect x='" + std::to_string(left) + "' y='" + std::to_string(top) + "' width='" +
                   std::to_string(width) + "' height='" + std::to_string(height) + "'/>";
        };
        doc->ensureUpToDate();
        auto expected = load(rect(x + dx, y + dy) + rect(x + 180, y), style);
        expected->ensureUpToDate();
        same(Display(*expected).pixels(), view.pixels());
        auto item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item);
        auto const box = item->visualBounds(item->transform);
        ASSERT_TRUE(box);
        EXPECT_NEAR(box->left(), x + dx, 1e-7);
        EXPECT_NEAR(box->top(), y + dy, 1e-7);
        EXPECT_NEAR(box->width(), width, 1e-7);
        EXPECT_NEAR(box->height(), height, 1e-7);
    };
    check(20, 20, 40, 35);
    auto outer = doc->getObjectById("outer");
    auto limit = doc->getObjectById("limit");
    ASSERT_TRUE(outer && limit);
    limit->setAttribute("transform", "translate(7 3)");
    check(27, 23, 40, 35);
    outer->setAttribute("clip-path", "url(#alternate)");
    check(40, 30, 20, 10);
    outer->removeAttribute("clip-path");
    check(10, 10, 90, 60);
    outer->setAttribute("clip-path", "url(#limit)");
    check(27, 23, 40, 35);
    DocumentUndo::done(doc.get(), Util::Internal::ContextString("Change clip"), "");
    ObjectSet objects(doc.get());
    objects.set(cast<SPItem>(doc->getObjectById("item")));
    objects.applyAffine(Geom::Translate(16, 54));
    check(27, 23, 40, 35, 16, 54);
    DocumentUndo::done(doc.get(), Util::Internal::ContextString("Move clipped path"), "");
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    check(27, 23, 40, 35);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(27, 23, 40, 35, 16, 54);
}

TEST_F(TransformStrokeTest, ResourceAndTypeDiagnostics)
{
    auto doc = load("<defs><pattern id='p' patternUnits='userSpaceOnUse' width='20' height='20'>"
                    "<path d='M0 0L10 10'/></pattern>"
                    "<marker id='m' markerWidth='8' markerHeight='8'><path d='M0 0L2 2'/></marker></defs>"
                    "<g id='item' transform='scale(5 1)'><path id='decorated' d='M10 10L50 50' "
                    "marker-end='url(#m)' fill='url(#p)'/><text id='type' x='20' y='80'>Ab</text></g>");
    doc->ensureUpToDate();
    auto group = cast<SPItem>(doc->getObjectById("item"));
    unsigned resources = 0, words = 0;
    measure_strokes(*group, [&](auto &owner, PrintedStroke const &p) {
        EXPECT_TRUE(p.uneven());
        if (p.resource) ++resources;
        if (std::string_view(owner.getId()) == "type") ++words;
    });
    EXPECT_EQ(resources, 2u);
    EXPECT_EQ(words, 1u);
}

TEST_F(TransformStrokeTest, InvalidEditDoesNotChangeDocument)
{
    auto doc = load(path);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    auto xml = sp_repr_save_buf(doc->getReprDoc());
    for (double s : {0., std::numeric_limits<double>::infinity()}) {
        StrokePlan plan(*item, Geom::Scale(s, 1), TransformReason::ReplaceMatrix);
        EXPECT_FALSE(plan.valid());
        plan.commit();
    }
    EXPECT_EQ(xml, sp_repr_save_buf(doc->getReprDoc()));
}

struct LinkCase {
    std::string name, inside, outside;
};

std::vector<LinkCase> linked_cases()
{
    std::string rect = "<rect id='a' x='20' y='20' width='40' height='40' fill='#fc0'/>";
    std::string clone = "<use xlink:href='#a' transform='translate(60,80)'/>";
    return {
        {"clone-inside", rect + clone, ""},
        {"clone-inside-xy", rect + "<use xlink:href='#a' x='60' y='80'/>", ""},
        {"clone-outside", rect, "<use xlink:href='#a' transform='translate(300,150)'/>"},
        {"type-on-path", "<path id='a' d='M20 100 H180'/><text font-size='24' font-family='sans-serif'>"
                         "<textPath xlink:href='#a'>Along</textPath></text>", ""},
        {"type-in-shape", "<rect id='a' x='20' y='20' width='120' height='100'/>"
                          "<text font-size='20' font-family='sans-serif' style='shape-inside:url(#a);white-space:pre'>"
                          "In a frame</text>", ""},
        {"clone-clip", rect, "<defs><clipPath id='cut'><use xlink:href='#a'/></clipPath></defs>"
                             "<rect width='200' height='200' transform='translate(300,100)' "
                             "fill='#0070c0' clip-path='url(#cut)'/>"},
        {"star-clone", "<path id='a' sodipodi:type='star' sodipodi:sides='5' sodipodi:cx='60' sodipodi:cy='60' "
                       "sodipodi:r1='40' sodipodi:r2='18' sodipodi:arg1='0.3' sodipodi:arg2='0.93' "
                       "inkscape:rounded='0' fill='#00a050' d='M0 0'/>"
                       "<use xlink:href='#a' transform='translate(120,120)'/>", ""}
    };
}

TEST_F(TransformStrokeTest, LinkedArtworkMatchesHandMatrix)
{
    // The hand matrix leaves the original's pen in its own coordinates.
    // For protected branches we can check even the stroke pixels.
    for (auto const &scene : linked_cases()) {
        for (int depth : {1, 2}) {
            for (auto parent : {"", "rotate(8 100 100)"}) {
                for (auto stroke : {"stroke:none", "stroke:#232323;stroke-width:3"}) {
                    for (Geom::Affine m : {Geom::Affine(Geom::Scale(2, 1)), Geom::Affine(Geom::Scale(1.3)),
                                           Geom::Affine(Geom::Rotate::from_degrees(15)) * Geom::Translate(55, 0)}) {
                        SCOPED_TRACE(::testing::Message() << scene.name << " " << depth << parent << stroke << m);
                        auto children = depth == 1 ? scene.inside : "<g transform='translate(3,4)'>" + scene.inside + "</g>";
                        auto body = "<g id='item'>" + children + "</g>" + scene.outside;
                        auto doc = load(body, stroke, parent);
                        auto hand = load(body, stroke, parent);
                        doc->ensureUpToDate();
                        hand->ensureUpToDate();
                        auto original = doc->getObjectById("a");
                        ASSERT_GT(original->hrefcount, 0u);
                        auto item = cast<SPItem>(doc->getObjectById("item"));
                        ASSERT_GT(item->_total_hrefcount, item->hrefcount);
                        auto reference = hand->getObjectById("item");
                        reference->setAttribute("transform", sp_svg_transform_write(m));
                        // Everything in the group keeps its frame and gets an even pen,
                        // which the same matrix makes as wide. Nothing else changes.
                        if (!m.preservesAngles()) {
                            auto mark = [](auto &&self, SPObject &object) -> void {
                                if (is<SPGroup>(&object)) {
                                    for (auto &child : object.children) self(self, child);
                                } else if (is<SPItem>(&object)) {
                                    object.setAttribute(EVEN_STROKE, "true");
                                }
                            };
                            mark(mark, *reference);
                        }
                        hand->ensureUpToDate();
                        Display display(*doc), expected(*hand);
                        display.pixels();
                        Selection selection(doc.get());
                        selection.set(item);
                        auto world = cast<SPItem>(item->parent)->i2dt_affine();
                        auto edit = world.inverse() * m * world;
                        ReprChanges watch(*original->getRepr());
                        item->set_i2d_affine(item->i2dt_affine() * edit);
                        selection.setTransformPreview(edit, display.key);
                        doc->ensureUpToDate();
                        auto preview = display.pixels();
                        item->setTransformPreview(display.key, std::nullopt);
                        selection.applyAffine(edit, false);
                        doc->ensureUpToDate();
                        ASSERT_EQ(original, doc->getObjectById("a"));
                        EXPECT_EQ(watch.count, m.preservesAngles() ? 0u : 1u);
                        EXPECT_EQ(has_even_stroke(original), !m.preservesAngles());
                        auto release = display.pixels();
                        {
                            SCOPED_TRACE("hand");
                            check_pixels(release, expected.pixels());
                        }
                        {
                            SCOPED_TRACE("preview");
                            check_pixels(release, preview);
                        }
                    }
                }
            }
        }
    }
}

TEST_F(TransformStrokeTest, LinkProtectionLeavesIndependentPensFree)
{
    auto rect = "<rect id='a' x='20' y='20' width='40' height='40' fill='#fc0'/>";
    for (auto link : {
        "<mask id='k'><use xlink:href='#a'/></mask>",
        "<pattern id='pt' width='12' height='12'><use xlink:href='#a'/></pattern>",
        "<marker id='m'><use xlink:href='#a'/></marker>",
        "<path sodipodi:type='inkscape:offset' inkscape:radius='2' inkscape:original='M20 20H60V60Z' xlink:href='#a'/>",
        "<path d='M20 20L120 70' inkscape:connector-type='polyline' inkscape:connection-start='#a'/>",
        "<inkscape:path-effect effect='clone_original' id='link' linkeditem='#a'/>"
    }) {
        SCOPED_TRACE(link);
        auto doc = load(std::string("<g id='group'><g>") + rect + "<path id='free' d='M10 20L50 60'/></g></g>"
                        "<defs>" + link + "</defs>", "", "rotate(17)");
        doc->ensureUpToDate();
        auto group = cast<SPItem>(doc->getObjectById("group"));
        auto source = cast<SPItem>(doc->getObjectById("a"));
        ASSERT_GT(source->hrefcount, 0u);
        ReprChanges watch(*source->getRepr());
        transform_item(*group, Geom::Scale(2, 1), TransformReason::ReplaceMatrix);
        doc->ensureUpToDate();
        // Only told to draw an even pen: its points stay for whatever is made from them.
        EXPECT_EQ(watch.count, 1u);
        EXPECT_TRUE(has_even_stroke(source));
        EXPECT_TRUE(Geom::are_near(group->transform, Geom::Scale(2, 1)));
        EXPECT_TRUE(Geom::are_near(source->transform, Geom::identity()));
        unsigned seen = 0;
        measure_strokes(*group, [&](SPItem &, PrintedStroke const &pen) {
            ++seen;
            EXPECT_FALSE(pen.uneven());
            EXPECT_NEAR(pen.major, 6 * std::sqrt(2.), 1e-5);
        });
        EXPECT_EQ(seen, 2u);
    }
}

TEST_F(TransformStrokeTest, DirectOriginalAndUseMatchOriginalOptimizer)
{
    struct Edit {
        Geom::Affine local;
        char const *parent;
    };
    Edit const edits[] = {
        {Geom::Scale(2, 1), ""},
        {Geom::Scale(2, 1), "rotate(8 100 100)"},
        {Geom::Scale(1.3), "rotate(8 100 100)"},
        {Geom::Rotate::from_degrees(15) * Geom::Translate(55, 0), "rotate(8 100 100)"}
    };
    auto prefs = Preferences::get();
    auto option = "/options/clonecompensation/value";
    int old = prefs->getInt(option, SP_CLONE_COMPENSATION_PARALLEL);
    for (auto mode : {SP_CLONE_COMPENSATION_NONE, SP_CLONE_COMPENSATION_PARALLEL, SP_CLONE_COMPENSATION_UNMOVED}) {
        prefs->setInt(option, mode);
        for (unsigned kind = 0; kind < 5; ++kind) {
            auto body = std::vector<std::string>{shapes[2], shapes[0], shapes[5],
                "<g id='item'><g><rect id='a' x='15' y='20' width='34' height='32'/></g></g>",
                "<g id='item'><path id='a' d='M20 20H60V60Z'/></g>"}[kind];
            auto ref = kind == 3 ? "a" : "item";
            for (bool xy : {false, true}) for (bool together : {false, true}) {
                auto scene = body + "<use id='copy' xlink:href='#" + ref + "' " +
                    (xy ? "x='120' y='90'" : "transform='translate(120,90)'") + "/>";
                for (auto const &[local, parent] : edits) for (bool scale : {false, true}) {
                    SCOPED_TRACE(::testing::Message() << mode << " kind " << kind << " xy " << xy
                                 << " together " << together << " scale " << scale << parent << local);
                    prefs->setBool("/options/transform/stroke", scale);
                    auto doc = load(scene, "fill:#187b91", parent);
                    auto old_doc = load(scene, "fill:#187b91", parent);
                    doc->ensureUpToDate();
                    old_doc->ensureUpToDate();
                    Display display(*doc), expected(*old_doc);
                    display.pixels();
                    auto item = cast<SPItem>(doc->getObjectById("item"));
                    auto copy = cast<SPUse>(doc->getObjectById("copy"));
                    Selection selection(doc.get());
                    selection.set(item);
                    if (together) selection.add(copy);
                    auto world = cast<SPItem>(item->parent)->i2dt_affine();
                    auto m = world.inverse() * local * world;
                    for (auto obj : selection.items()) obj->set_i2d_affine(obj->i2dt_affine() * m);
                    selection.setTransformPreview(m, display.key);
                    doc->ensureUpToDate();
                    auto preview = display.pixels();
                    for (auto obj : selection.items()) obj->setTransformPreview(display.key, std::nullopt);
                    selection.applyAffine(m, false);
                    doc->ensureUpToDate();
                    auto result = display.pixels();
                    check_pixels(result, preview);

                    // b99aceb760 applied the shape optimizer, then conjugated
                    // a directly selected clone. A child's outside use moves
                    // independently, as its source's local frame did not move.
                    auto source = cast<SPItem>(old_doc->getObjectById("item"));
                    auto use = cast<SPUse>(old_doc->getObjectById("copy"));
                    source->set_i2d_affine(source->i2dt_affine() * m);
                    source->doWriteTransform(source->transform);
                    if (together) {
                        if (kind == 3) {
                            use->set_i2d_affine(use->i2dt_affine() * m);
                            use->doWriteTransform(use->transform);
                        } else {
                            use->doWriteTransform(local.inverse() * use->transform * local, &local);
                        }
                    }
                    old_doc->ensureUpToDate();
                    if (kind == 4) {
                        if (std::abs(local.descrim() - 1) > 1e-10) EXPECT_TRUE(item->transform.isIdentity());
                        auto free = cast<SPItem>(doc->getObjectById("a"));
                        unsigned seen = 0;
                        measure_strokes(*free, [&](SPItem &, PrintedStroke const &pen) {
                            ++seen;
                            EXPECT_FALSE(pen.uneven());
                            EXPECT_NEAR(pen.major, 6 * (scale ? local.descrim() : 1), 1e-5);
                        });
                        EXPECT_EQ(seen, 1u);
                    }
                    // Pens are deliberately even now, and the same whatever holds the
                    // shape. Where the old optimizer differed, compare the fill below.
                    bool const same_pens = local.withoutTranslation().preservesAngles() && (kind < 3 || (kind == 3 && scale));
                    if (same_pens) {
                        check_pixels(result, expected.pixels());
                    } else {
                        for (auto d : {doc.get(), old_doc.get()}) {
                            d->getObjectById(kind < 3 ? "item" : "a")->setAttribute("style", "stroke:none;fill:#187b91");
                            d->ensureUpToDate();
                        }
                        check_pixels(display.pixels(), expected.pixels());
                    }
                    EXPECT_EQ(is<SPStar>(doc->getObjectById("item")), kind == 2);
                }
            }
        }
    }
    prefs->setInt(option, old);
}

// Every stroke that prints, by its owner. All of them are even, and what one clone shows is
// equally wide.
std::map<std::string, double> pens(SPDocument &doc)
{
    std::map<std::string, double> out;
    measure_strokes(*doc.getRoot(), [&](SPItem &owner, PrintedStroke const &pen) {
        EXPECT_FALSE(pen.uneven()) << owner.getId();
        auto [found, first] = out.emplace(owner.getId(), pen.major);
        EXPECT_NEAR(found->second, pen.major, 1e-5) << owner.getId();
    });
    return out;
}

void append_tile(SPItem &source, char const *id, Geom::Affine const &placement)
{
    auto tile = source.getRepr()->document()->createElement("svg:use");
    tile->setAttribute("id", id);
    tile->setAttribute("x", "0");
    tile->setAttribute("y", "0");
    auto const href = std::string("#") + source.getId();
    tile->setAttribute("inkscape:tiled-clone-of", href.c_str());
    tile->setAttribute("xlink:href", href.c_str());
    tile->setAttribute("fill", "none");
    tile->setAttribute("stroke", "#123456");
    UI::Dialog::CloneTiler::append_tile(*source.parent, *tile, placement);
    Inkscape::GC::release(tile);
}

TEST_F(TransformStrokeTest, TiledCloneRowsFollowScaleStrokeWidth)
{
    using UI::Dialog::CloneTiler;
    for (bool scale : {false, true}) {
        SCOPED_TRACE(scale);
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load("<path id='source' d='M30 30H90V80Z' stroke-width='6'/>"
                        "<use id='other' xlink:href='#source' x='120'/>");
        doc->ensureUpToDate();
        auto source = cast<SPItem>(doc->getObjectById("source"));
        ASSERT_TRUE(source);
        ReprChanges original(*source->getRepr());
        ReprChanges sibling(*doc->getObjectById("other")->getRepr());
        append_tile(*source, "plain", Geom::Translate(0, 80));
        append_tile(*source, "wide", Geom::Affine(4, 0, 0, 1, 0, 160));
        append_tile(*source, "large", Geom::Affine(1.5, 0, 0, 1.5, 0, 240));
        auto check = [scale](SPDocument &shown) {
            shown.ensureUpToDate();
            auto const widths = pens(shown);
            ASSERT_EQ(widths.size(), 5u);
            for (auto id : {"source", "other", "plain"}) EXPECT_NEAR(widths.at(id), 6., 1e-5);
            EXPECT_NEAR(widths.at("wide"), scale ? 12. : 6., 1e-5);
            EXPECT_NEAR(widths.at("large"), scale ? 9. : 6., 1e-5);
            auto src = shown.getObjectById("source");
            EXPECT_FALSE(CloneTiler::is_a_clone_of(shown.getObjectById("other"), src));
            for (auto id : {"plain", "wide", "large"}) {
                auto tile = cast<SPUse>(shown.getObjectById(id));
                ASSERT_TRUE(tile);
                EXPECT_EQ(tile->get_original(), src);
                EXPECT_TRUE(CloneTiler::is_a_clone_of(tile, src));
            }
            EXPECT_FALSE(shown.getObjectById("plain")->getAttribute(EVEN_STROKE));
            EXPECT_TRUE(Geom::are_near(cast<SPUse>(shown.getObjectById("wide"))->transform,
                                      Geom::Affine(4, 0, 0, 1, 0, 160)));
        };
        check(*doc);
        EXPECT_EQ(original.count, 0u);
        EXPECT_EQ(sibling.count, 0u);
        auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(reopened);
        check(*reopened);
    }
}

TEST_F(TransformStrokeTest, TiledCloneKeepsSingularAndReferencedArrayPlacements)
{
    auto doc = load("<g id='array'><path id='source' d='M30 30H90V80Z'/></g>"
                    "<use id='copy' xlink:href='#array' x='200'/>"
                    "<path id='separate' d='M30 30H90V80Z'/>");
    doc->ensureUpToDate();
    ReprChanges sibling(*doc->getObjectById("copy")->getRepr());
    append_tile(*cast<SPItem>(doc->getObjectById("source")), "linked", Geom::Scale(4, 1));
    append_tile(*cast<SPItem>(doc->getObjectById("separate")), "flat", Geom::Scale(0, 1));
    doc->ensureUpToDate();
    auto linked = cast<SPUse>(doc->getObjectById("linked"));
    auto flat = cast<SPUse>(doc->getObjectById("flat"));
    ASSERT_TRUE(linked && flat);
    EXPECT_TRUE(Geom::are_near(linked->transform, Geom::Scale(4, 1)));
    EXPECT_TRUE(Geom::are_near(flat->transform, Geom::Scale(0, 1)));
    EXPECT_FALSE(linked->getAttribute(EVEN_STROKE));
    EXPECT_FALSE(flat->getAttribute(EVEN_STROKE));
    EXPECT_EQ(sibling.count, 0u);
}

struct CloneScene {
    char const *name, *body;
    std::vector<char const *> selected;
    std::map<std::string, bool> edited; // Every stroke, and whether the edit is about it.
};

std::vector<CloneScene> const &clone_scenes()
{
    static std::vector<CloneScene> const scenes = {
        {"clone", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>",
         {"u"}, {{"o", false}, {"u", true}}},
        {"original", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>",
         {"o"}, {{"o", true}, {"u", true}}},
        {"both", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>",
         {"o", "u"}, {{"o", true}, {"u", true}}},
        {"both in a group", "<g id='g'><rect id='o' x='30' y='30' width='60' height='50'/>"
         "<use id='u' xlink:href='#o' x='100' y='40'/></g>", {"g"}, {{"o", true}, {"u", true}}},
        {"original in a group", "<g id='g'><g><path id='o' d='M30 30H90V80H30Z'/></g></g>"
         "<use id='u' xlink:href='#o' transform='translate(100 40)'/>", {"g"}, {{"o", true}, {"u", false}}},
        {"clone in a group", "<path id='o' d='M30 30H90V80H30Z'/>"
         "<g id='g'><g><use id='u' xlink:href='#o' transform='translate(100 40)'/></g></g>", {"g"}, {{"o", false}, {"u", true}}},
        {"clone of a group", "<g id='o'><path id='a' d='M30 30H60V80H30Z'/><rect id='b' x='70' y='40' width='20' height='40' "
         "transform='rotate(20)'/></g><use id='u' xlink:href='#o' transform='translate(100 40)'/>",
         {"u"}, {{"a", false}, {"b", false}, {"u", true}}},
        {"group and its clone", "<g id='o'><path id='a' d='M30 30H60V80H30Z'/><rect id='b' x='70' y='40' width='20' height='40' "
         "transform='rotate(20)'/></g><use id='u' xlink:href='#o' transform='translate(100 40)'/>",
         {"o", "u"}, {{"a", true}, {"b", true}, {"u", true}}},
        {"type", "<text id='o' x='30' y='80' font-size='50' font-family='Arial'>Ag</text>"
         "<use id='u' xlink:href='#o' transform='translate(100 40)'/>", {"u"}, {{"o", false}, {"u", true}}},
        {"type and its clone", "<text id='o' x='30' y='80' font-size='50' font-family='Arial'>Ag</text>"
         "<use id='u' xlink:href='#o' transform='translate(100 40)'/>", {"o", "u"}, {{"o", true}, {"u", true}}},
        {"clone of a clone", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>"
         "<use id='v' xlink:href='#u' transform='translate(20 100)'/>", {"v"}, {{"o", false}, {"u", false}, {"v", true}}},
        {"cloned clone", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>"
         "<use id='v' xlink:href='#u' transform='translate(20 100)'/>", {"u"}, {{"o", false}, {"u", true}, {"v", true}}},
        {"both clones", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>"
         "<use id='v' xlink:href='#u' transform='translate(20 100)'/>", {"u", "v"}, {{"o", false}, {"u", true}, {"v", true}}},
        {"all three", "<path id='o' d='M30 30H90V80H30Z'/><use id='u' xlink:href='#o' transform='translate(100 40)'/>"
         "<use id='v' xlink:href='#u' transform='translate(20 100)'/>", {"o", "u", "v"}, {{"o", true}, {"u", true}, {"v", true}}},
        {"clone in a cloned group", "<path id='o' d='M30 30H90V80H30Z'/><g id='g'><use id='u' xlink:href='#o' "
         "transform='translate(100 40)'/></g><use id='v' xlink:href='#g' transform='translate(20 100)'/>",
         {"v"}, {{"o", false}, {"u", false}, {"v", true}}},
        {"stretched clone in a cloned group", "<path id='o' d='M30 30H90V80H30Z'/><g id='g'><use id='u' xlink:href='#o' "
         "transform='translate(100 40)'/></g><use id='v' xlink:href='#g' transform='translate(20 100)'/>",
         {"u"}, {{"o", false}, {"u", true}, {"v", true}}},
        {"symbol", "<defs><symbol id='s' viewBox='0 0 100 100'><path id='o' d='M30 30H90V80H30Z'/></symbol></defs>"
         "<use id='u' xlink:href='#s' x='100' y='40' width='100' height='100'/>", {"u"}, {{"u", true}}}
    };
    return scenes;
}

TEST_F(TransformStrokeTest, ClonesStayEvenAndAsWideAsTheyShould)
{
    for (auto const &scene : clone_scenes()) for (auto parent : {"", "rotate(9 100 100)"}) {
        for (Geom::Affine const &edit : {Geom::Affine(Geom::Scale(2, 1)), Geom::Affine(1, .3, .5, 1, 0, 0),
                                         Geom::Affine(Geom::Scale(1.6)), Geom::Affine(Geom::Scale(-1, 1)) * Geom::Translate(300, 0),
                                         Geom::Affine(Geom::Rotate(.4)) * Geom::Translate(90, 0)}) {
            for (bool scale : {false, true}) {
                SCOPED_TRACE(::testing::Message() << scene.name << ' ' << parent << edit << (scale ? " scaled" : " kept"));
                Preferences::get()->setBool("/options/transform/stroke", scale);
                auto doc = load(scene.body, "", parent);
                doc->ensureUpToDate();
                Display display(*doc);
                auto const initial = display.pixels();
                auto const untouched = pens(*doc);
                ASSERT_EQ(untouched.size(), scene.edited.size());
                Selection selection(doc.get());
                for (auto id : scene.selected) selection.add(doc->getObjectById(id));
                auto check = [&](SPDocument &shown) {
                    auto const found = pens(shown);
                    ASSERT_EQ(found.size(), scene.edited.size());
                    for (auto const &[id, edited] : scene.edited) {
                        EXPECT_NEAR(found.at(id), 6 * (edited && scale ? edit.descrim() : 1.), 1e-4) << id;
                    }
                };
                DocumentUndo::setUndoSensitive(doc.get(), true);

                // The drag, then the release.
                std::vector<unsigned char> preview;
                {
                    ReprChanges watch(*doc->getReprRoot());
                    for (auto item : selection.items()) item->set_i2d_affine(item->i2dt_affine() * edit);
                    selection.setTransformPreview(edit, display.key);
                    doc->ensureUpToDate();
                    preview = display.pixels();
                    EXPECT_EQ(watch.count, 0u);
                }
                for (auto item : selection.items()) item->setTransformPreview(display.key, std::nullopt);
                selection.applyAffine(edit, false);
                doc->ensureUpToDate();
                auto const release = display.pixels();
                { SCOPED_TRACE("Preview"); same(preview, release); }
                { SCOPED_TRACE("Release"); check(*doc); }

                auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
                reopened->ensureUpToDate();
                {
                    SCOPED_TRACE("Reopened");
                    check(*reopened);
                    Display again(*reopened);
                    same(again.pixels(), release);
                    // The clones become objects of their own, and look the same.
                    ObjectSet clones(reopened.get());
                    for (int turn = 0; turn < 4; ++turn) {
                        std::vector<SPItem *> uses;
                        for (auto id : {"u", "v"}) {
                            if (auto use = cast<SPUse>(reopened->getObjectById(id))) uses.push_back(use);
                        }
                        if (uses.empty()) break;
                        clones.setList(uses);
                        clones.unlink(true, true);
                        reopened->ensureUpToDate();
                    }
                    std::vector<double> before, after;
                    for (auto shown : {std::pair{doc.get(), &before}, std::pair{reopened.get(), &after}}) {
                        measure_strokes(*shown.first->getRoot(), [&](SPItem &, PrintedStroke const &pen) {
                            EXPECT_FALSE(pen.uneven());
                            shown.second->push_back(pen.major);
                        });
                    }
                    SCOPED_TRACE("Unlinked");
                    ASSERT_EQ(before.size(), after.size());
                    for (size_t i = 0; i < before.size(); ++i) EXPECT_NEAR(before[i], after[i], 1e-4) << i;
                    same(again.pixels(), release);
                }

                DocumentUndo::done(doc.get(), Util::Internal::ContextString("Transform clone"), "");
                ASSERT_TRUE(DocumentUndo::undo(doc.get()));
                doc->ensureUpToDate();
                { SCOPED_TRACE("Undo"); same(display.pixels(), initial); }
                ASSERT_TRUE(DocumentUndo::redo(doc.get()));
                doc->ensureUpToDate();
                { SCOPED_TRACE("Redo"); same(display.pixels(), release); check(*doc); }

                // Back again: nothing is left behind.
                selection.clear();
                for (auto id : scene.selected) selection.add(doc->getObjectById(id));
                selection.applyAffine(edit.inverse());
                doc->ensureUpToDate();
                SCOPED_TRACE("Back");
                same(display.pixels(), initial);
                for (auto const &[id, width] : pens(*doc)) EXPECT_NEAR(width, 6, 1e-4) << id;
                if (edit.isScale()) {
                    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()).raw().find("proof:stroke-scale"), std::string::npos);
                    for (auto id : {"u", "v"}) {
                        if (auto use = doc->getObjectById(id)) EXPECT_FALSE(use->getAttribute(EVEN_STROKE)) << id;
                    }
                }
            }
        }
    }
}

// What a mask holds is art like any other, wherever its object ends up.
TEST_F(TransformStrokeTest, MasksStayEvenAndAsWideAsTheyShould)
{
    std::string const art = "<rect x='45' y='45' width='30' height='20' fill='#888' stroke='none'/>"
                            "<path id='a' d='M30 30H90V80H30Z' stroke='white'/>";
    auto mask = [](std::string const &inside, std::string const &id = "m", std::string const &more = "") {
        return "<defs><mask id='" + id + "' maskUnits='userSpaceOnUse' " + more + "><g fill='none' stroke='white' stroke-width='6'>" +
               inside + "</g></mask></defs>";
    };
    std::string const host = "<path id='o' mask='url(#m)' fill='#036' stroke='none' d='M20 20H100V90H20Z'/>";
    std::string const box = "<rect id='o' mask='url(#m)' fill='#036' stroke='none' x='20' y='20' width='80' height='70'/>";
    struct Scene {
        char const *name;
        std::string body;
        std::map<std::string, bool> edited; // The strokes shown through each object's mask.
    };
    std::vector<Scene> const scenes = {
        {"path", mask(art) + host, {{"o", true}}},
        {"rectangle", mask(art) + box, {{"o", true}}},
        {"of its box", "<defs><mask id='m' maskUnits='userSpaceOnUse' maskContentUnits='objectBoundingBox'>"
                       "<path d='M.2 .2H.8V.8H.2Z' fill='none' stroke='white' stroke-width='.08'/></mask></defs>"
                       "<rect id='o' mask='url(#m)' fill='#036' stroke='none' x='20' y='20' width='75' height='75'/>", {{"o", true}}},
        {"group", mask(art) + "<g id='o' mask='url(#m)'><path fill='#036' stroke='none' d='M20 20H100V90H20Z'/></g>", {{"o", true}}},
        {"in a group", mask(art) + "<g id='g'>" + host + "</g>", {{"o", true}}},
        {"picture", mask(art) + "<image id='o' mask='url(#m)' x='20' y='20' width='80' height='70' preserveAspectRatio='none' "
                    "href='data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNgYGAAAAAEAAH2FzhVAAAAAElFTkSuQmCC'/>",
         {{"o", true}}},
        {"type", mask(art) + "<text id='o' mask='url(#m)' x='20' y='90' font-size='70' font-family='Arial' fill='#036' stroke='none'>MH</text>",
         {{"o", true}}},
        {"clone", mask(art) + "<defs><path id='original' fill='#036' stroke='none' d='M20 20H100V90H20Z'/></defs>"
                  "<use id='o' xlink:href='#original' mask='url(#m)'/>", {{"o", true}}},
        {"type in it", mask("<text x='30' y='80' font-size='60' font-family='Arial'>R</text>") + host, {{"o", true}}},
        {"clone in it", "<defs><path id='original' d='M30 30H90V80H30Z'/></defs>" + mask("<use xlink:href='#original'/>") + host, {{"o", true}}},
        {"turned art", mask("<g transform='rotate(20 60 60)'>" + art + "</g><rect x='50' y='40' width='20' height='40' transform='rotate(30 60 60)'/>") + host,
         {{"o", true}}},
        {"shared", mask(art) + host + "<path id='other' mask='url(#m)' fill='#036' stroke='none' d='M20 20H100V90H20Z' transform='translate(200 200)'/>",
         {{"o", true}, {"other", false}}},
        {"shared in a group", mask(art) + "<g id='g'>" + host + "<rect id='other' mask='url(#m)' fill='#630' stroke='none' x='30' y='25' width='60' "
                              "height='50' transform='translate(120 30) scale(1.5)'/></g>", {{"o", true}, {"other", true}}},
        {"mask in it", mask("<path d='M10 60H110' stroke-width='30'/>", "n") + mask("<g mask='url(#n)'>" + art + "</g>") + host, {{"o", true}}},
    };
    for (auto const &scene : scenes) for (auto parent : {"", "rotate(9 100 100)"}) {
        for (Geom::Affine const &edit : {Geom::Affine(Geom::Scale(2, 1)), Geom::Affine(1, .3, .5, 1, 0, 0), Geom::Affine(Geom::Scale(1.6)),
                                         Geom::Affine(Geom::Scale(-1, 1)) * Geom::Translate(300, 0)}) {
            for (int way = 0; way < 4; ++way) {
                bool const scale = way & 1, preserve = way & 2;
                SCOPED_TRACE(::testing::Message() << scene.name << ' ' << parent << edit << (scale ? " scaled" : " kept")
                                                  << (preserve ? ", transforms preserved" : ""));
                Preferences::get()->setBool("/options/transform/stroke", scale);
                Preferences::get()->setBool("/options/preservetransform/value", preserve);
                auto doc = load(scene.body, "stroke:none;", parent);
                doc->ensureUpToDate();
                Display display(*doc);
                auto const initial = display.pixels();
                auto widths = [](SPDocument &shown) {
                    std::map<std::string, std::vector<double>> out;
                    measure_strokes(*shown.getRoot(), [&](SPItem &owner, PrintedStroke const &pen) {
                        EXPECT_TRUE(pen.resource) << owner.getId();
                        EXPECT_FALSE(pen.uneven()) << owner.getId() << ' ' << pen.description();
                        out[owner.getId()].push_back(pen.major);
                    });
                    return out;
                };
                auto const untouched = widths(*doc);
                ASSERT_EQ(untouched.size(), scene.edited.size());
                auto check = [&](SPDocument &shown) {
                    auto const found = widths(shown);
                    ASSERT_EQ(found.size(), untouched.size());
                    for (auto const &[id, old] : untouched) {
                        ASSERT_EQ(found.at(id).size(), old.size()) << id;
                        for (size_t i = 0; i < old.size(); ++i) {
                            EXPECT_NEAR(found.at(id)[i], old[i] * (scene.edited.at(id) && scale ? edit.descrim() : 1.), 1e-3) << id << ' ' << i;
                        }
                    }
                };
                Selection selection(doc.get());
                auto whole = doc->getObjectById("g");
                selection.set(whole ? whole : doc->getObjectById("o"));
                DocumentUndo::setUndoSensitive(doc.get(), true);
                auto item = selection.singleItem();
                std::vector<unsigned char> preview;
                {
                    ReprChanges watch(*doc->getReprRoot());
                    item->set_i2d_affine(item->i2dt_affine() * edit);
                    selection.setTransformPreview(edit, display.key);
                    doc->ensureUpToDate();
                    preview = display.pixels();
                    EXPECT_EQ(watch.count, 0u);
                }
                item->setTransformPreview(display.key, std::nullopt);
                selection.applyAffine(edit, false);
                doc->ensureUpToDate();
                auto const release = display.pixels();
                { SCOPED_TRACE("Preview"); same(preview, release); }
                { SCOPED_TRACE("Release"); check(*doc); }
                auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
                reopened->ensureUpToDate();
                {
                    SCOPED_TRACE("Reopened");
                    check(*reopened);
                    Display again(*reopened);
                    same(again.pixels(), release);
                }
                DocumentUndo::done(doc.get(), Util::Internal::ContextString("Transform"), "");
                ASSERT_TRUE(DocumentUndo::undo(doc.get()));
                doc->ensureUpToDate();
                { SCOPED_TRACE("Undo"); same(display.pixels(), initial); }
                ASSERT_TRUE(DocumentUndo::redo(doc.get()));
                doc->ensureUpToDate();
                { SCOPED_TRACE("Redo"); same(display.pixels(), release); check(*doc); }
            }
        }
    }
}

std::string const masked_source =
    "<defs><mask id='hole' maskUnits='userSpaceOnUse'>"
    "<path id='ring' fill='none' stroke='white' stroke-width='6' d='M20 20H80V80H20Z'/>"
    "</mask></defs>"
    "<path id='original' fill='#036' stroke='none' d='M5 5H95V95H5Z' mask='url(#hole)'/>";

// A mask on the source is shown by three objects. Only the middle view
// is stretched. Its coordinates follow the edit and its pen stays round.
TEST_F(TransformStrokeTest, ClonedSourceMaskKeepsItsOwnPen)
{
    auto const &source = masked_source;
    for (bool scale : {false, true}) {
        SCOPED_TRACE(scale ? "scaled" : "kept");
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load(source + "<use id='item' xlink:href='#original' y='110'/>"
                                 "<use id='sibling' xlink:href='#original' x='340' y='110'/>", "stroke:none;stroke-linejoin:miter;");
        double const wanted = scale ? 12 : 6;
        auto truth = load(source + "<path fill='none' stroke='#036' stroke-width='" + std::to_string(wanted) +
                          "' stroke-linejoin='miter' d='M80 130H320V190H80Z'/>"
                          "<use id='sibling' xlink:href='#original' x='340' y='110'/>", "stroke:none;stroke-linejoin:miter;");
        doc->ensureUpToDate();
        truth->ensureUpToDate();
        Display display(*doc), reference(*truth);
        auto initial = display.pixels();
        auto target = reference.pixels();
        Selection selection(doc.get());
        selection.set(doc->getObjectById("item"));
        auto use = cast<SPUse>(selection.singleItem());
        ASSERT_TRUE(use);
        auto check = [&](SPDocument &shown) {
            std::map<std::string, double> widths;
            measure_strokes(*shown.getRoot(), [&](SPItem &owner, PrintedStroke const &pen) {
                EXPECT_TRUE(pen.resource);
                EXPECT_FALSE(pen.uneven()) << owner.getId();
                EXPECT_NEAR(pen.minor, pen.major, 1e-5) << owner.getId();
                widths[owner.getId()] = pen.major;
            });
            EXPECT_EQ(widths.size(), 3u);
            EXPECT_NEAR(widths["original"], 6, 1e-5);
            EXPECT_NEAR(widths["sibling"], 6, 1e-5);
            EXPECT_NEAR(widths["item"], wanted, 1e-5);
            auto clone = cast<SPUse>(shown.getObjectById("item"));
            ASSERT_TRUE(clone);
            EXPECT_EQ(clone->get_original(), shown.getObjectById("original"));
            EXPECT_STREQ(shown.getObjectById("ring")->getAttribute("d"), "M20 20H80V80H20Z");
        };
        DocumentUndo::setUndoSensitive(doc.get(), true);
        Geom::Affine const edit(Geom::Scale(4, 1));
        {
            SCOPED_TRACE("preview");
            ReprChanges watch(*doc->getReprRoot());
            use->set_i2d_affine(use->i2dt_affine() * edit);
            selection.setTransformPreview(edit, display.key);
            doc->ensureUpToDate();
            same(target, display.pixels());
            EXPECT_EQ(watch.count, 0u);
        }
        use->setTransformPreview(display.key, std::nullopt);
        selection.applyAffine(edit, false);
        doc->ensureUpToDate();
        { SCOPED_TRACE("commit"); same(target, display.pixels()); check(*doc); }
        auto copy = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(copy);
        copy->ensureUpToDate();
        { SCOPED_TRACE("reopen"); same(target, Display(*copy).pixels()); check(*copy); }
        {
            SCOPED_TRACE("unlink");
            auto linked = cast<SPUse>(copy->getObjectById("item"));
            ASSERT_TRUE(linked);
            ASSERT_TRUE(linked->unlink());
            copy->ensureUpToDate();
            same(target, Display(*copy).pixels());
            EXPECT_STREQ(copy->getObjectById("ring")->getAttribute("d"), "M20 20H80V80H20Z");
        }
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Stretch"), "");
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        same(initial, display.pixels());
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        doc->ensureUpToDate();
        { SCOPED_TRACE("redo"); same(target, display.pixels()); check(*doc); }
    }
}

TEST_F(TransformStrokeTest, UnlinkKeepsInstanceContextPaint)
{
    auto doc = load(
        "<defs><rect id='source' x='20' y='10' width='100' height='70' color='#f0f'"
        " fill='context-stroke' stroke='context-fill' stroke-width='6'/></defs>"
        "<use id='item' xlink:href='#source' fill='currentColor' color='#d22' stroke='#06c'/>"
        "<use id='other' xlink:href='#source' y='100' fill='none' stroke='#fb0'/>");
    auto expected = load(
        "<rect x='20' y='10' width='100' height='70' fill='#06c' stroke='#d22'/>"
        "<rect x='20' y='110' width='100' height='70' fill='#fb0' stroke='none'/>");
    doc->ensureUpToDate();
    expected->ensureUpToDate();
    auto const reference = Display(*expected).pixels();
    Display display(*doc);
    same(reference, display.pixels());
    DocumentUndo::setUndoSensitive(doc.get(), true);
    for (auto id : {"item", "other"}) {
        SCOPED_TRACE(id);
        auto use = cast<SPUse>(doc->getObjectById(id));
        ASSERT_TRUE(use);
        ASSERT_TRUE(use->unlink());
        doc->ensureUpToDate();
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Unlink"), "");
        auto const shape = doc->getObjectById(id);
        ASSERT_TRUE(is<SPRect>(shape));
        EXPECT_FALSE(shape->style->fill.isContext());
        EXPECT_FALSE(shape->style->stroke.isContext());
        EXPECT_TRUE(doc->getObjectById("source")->style->fill.isContext());
        same(reference, display.pixels());
        auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(saved);
        saved->ensureUpToDate();
        same(reference, Display(*saved).pixels());
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        ASSERT_TRUE(is<SPUse>(doc->getObjectById(id)));
        same(reference, display.pixels());
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        doc->ensureUpToDate();
        same(reference, display.pixels());
    }
}

TEST_F(TransformStrokeTest, UnlinkKeepsGradientWithNoneFallback)
{
    auto doc = load(
        "<defs><linearGradient id='g'><stop stop-color='red'/>"
        "<stop offset='1' stop-color='blue'/></linearGradient>"
        "<rect id='source' x='20' y='10' width='100' height='70' fill='context-fill'/></defs>"
        "<use id='item' xlink:href='#source' fill='url(#g) none'/>", "stroke:none");
    doc->ensureUpToDate();
    auto use = cast<SPUse>(doc->getObjectById("item"));
    ASSERT_TRUE(use && use->style->fill.isPaintserver());
    EXPECT_TRUE(use->style->fill.isNoneSet());
    Display display(*doc);
    auto const original = display.pixels();
    auto shape = use->unlink();
    ASSERT_TRUE(shape);
    doc->ensureUpToDate();
    ASSERT_TRUE(shape->style->fill.isPaintserver());
    same(original, display.pixels());
    auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(saved);
    saved->ensureUpToDate();
    same(original, Display(*saved).pixels());
}

TEST_F(TransformStrokeTest, UnlinkLeavesInheritedPaintOpenToDependentUses)
{
    auto doc = load(
        "<defs><rect id='source' x='20' y='10' width='60' height='40' fill='context-fill'/></defs>"
        "<g fill='#d22'><use id='item' xlink:href='#source'/></g>"
        "<use id='other' x='80' xlink:href='#item' fill='#06c'/>", "stroke:none");
    auto expected = load(
        "<rect x='20' y='10' width='60' height='40' fill='#d22'/>"
        "<rect x='100' y='10' width='60' height='40' fill='#06c'/>", "stroke:none");
    doc->ensureUpToDate();
    expected->ensureUpToDate();
    auto const reference = Display(*expected).pixels();
    Display display(*doc);
    same(reference, display.pixels());
    auto use = cast<SPUse>(doc->getObjectById("item"));
    ASSERT_TRUE(use && use->unlink());
    doc->ensureUpToDate();
    same(reference, display.pixels());
    auto saved = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(saved);
    saved->ensureUpToDate();
    same(reference, Display(*saved).pixels());
}

TEST_F(TransformStrokeTest, UnlinkedGroupChildrenStillInheritContextPaint)
{
    auto doc = load(
        "<defs><g id='source' fill='context-stroke'>"
        "<rect x='20' y='10' width='100' height='70' stroke='none'/></g></defs>"
        "<use id='item' xlink:href='#source' stroke='#06c'/>");
    doc->ensureUpToDate();
    auto use = cast<SPUse>(doc->getObjectById("item"));
    ASSERT_TRUE(use);
    auto group = use->unlink();
    ASSERT_TRUE(group);
    doc->ensureUpToDate();
    auto child = group->firstChild();
    ASSERT_TRUE(child && child->style->fill.isColor());
    EXPECT_FALSE(child->style->fill.set);
    auto const previous = child->style->fill.getColor();
    group->setAttribute("style", "fill:#ee4433");
    doc->ensureUpToDate();
    EXPECT_TRUE(child->style->fill.isColor());
    EXPECT_EQ(child->style->fill.getColor(), group->style->fill.getColor());
    EXPECT_NE(child->style->fill.getColor(), previous);
}

TEST_F(TransformStrokeTest, ClonedMaskComposesAcrossEdits)
{
    for (bool scale : {false, true}) {
        SCOPED_TRACE(scale ? "scaled" : "kept");
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load(masked_source + "<use id='item' xlink:href='#original' y='110'/>"
                                        "<use id='other' xlink:href='#original' y='220'/>",
                        "stroke:none;stroke-linejoin:miter;");
        doc->ensureUpToDate();
        Display display(*doc);
        auto initial = display.pixels();
        Selection selection(doc.get());
        auto use = cast<SPUse>(doc->getObjectById("item"));
        ASSERT_TRUE(use);
        selection.set(use);
        auto edit = [&](Geom::Affine const &matrix, double width) {
            SCOPED_TRACE(::testing::Message() << matrix);
            use->set_i2d_affine(use->i2dt_affine() * matrix);
            selection.setTransformPreview(matrix, display.key);
            doc->ensureUpToDate();
            auto const preview = display.pixels();
            use->setTransformPreview(display.key, std::nullopt);
            selection.applyAffine(matrix, false);
            doc->ensureUpToDate();
            auto release = display.pixels();
            same(preview, release);
            auto const widths = pens(*doc);
            EXPECT_NEAR(widths.at("item"), width, 1e-5);
            EXPECT_NEAR(widths.at("other"), 6, 1e-5);
            EXPECT_NEAR(widths.at("original"), 6, 1e-5);
            auto copy = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
            ASSERT_TRUE(copy);
            copy->ensureUpToDate();
            same(release, Display(*copy).pixels());
            auto clone = cast<SPUse>(copy->getObjectById("item"));
            ASSERT_TRUE(clone && clone->unlink());
            copy->ensureUpToDate();
            same(release, Display(*copy).pixels());
        };
        Geom::Affine const stretch(Geom::Scale(4, 1)), shear(1, 0, .5, 1, 0, 0);
        auto const width = scale ? 12. : 6.;
        edit(stretch, width);
        auto bounds = use->documentVisualBounds();
        ASSERT_TRUE(bounds);
        EXPECT_NEAR(bounds->width(), 240 + width, .01);
        EXPECT_NEAR(bounds->height(), 60 + width, .01);
        edit(shear, width);
        edit(shear.inverse(), width);
        edit(stretch.inverse(), 6);
        same(initial, display.pixels());
        EXPECT_FALSE(use->getAttribute(MASK_PEN_SCALE));
    }
}

TEST_F(TransformStrokeTest, ClonedMaskFollowsItsSource)
{
    for (bool preserve : {false, true}) for (bool scale : {false, true}) {
        SCOPED_TRACE(::testing::Message() << "preserve=" << preserve << " scale=" << scale);
        Preferences::get()->setBool("/options/preservetransform/value", preserve);
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load(masked_source + "<use id='item' xlink:href='#original' y='110'/>"
                                        "<use id='other' xlink:href='#original' y='220'/>",
                        "stroke:none;stroke-linejoin:miter;");
        double const width = scale ? 12 : 6;
        auto truth = load("<path stroke='#036' stroke-width='" + std::to_string(width) +
                          "' stroke-linejoin='miter' d='M80 20H320V80H80Z M80 130H320V190H80Z M80 240H320V300H80Z'/>");
        doc->ensureUpToDate();
        truth->ensureUpToDate();
        auto target = Display(*truth).pixels();
        Display display(*doc);
        display.pixels();
        Selection selection(doc.get());
        selection.add(doc->getObjectById("original"));
        selection.add(doc->getObjectById("item"));
        Geom::Affine const edit(Geom::Scale(4, 1));
        {
            SCOPED_TRACE("preview");
            ReprChanges watch(*doc->getReprRoot());
            for (auto item : selection.items()) item->set_i2d_affine(item->i2dt_affine() * edit);
            selection.setTransformPreview(edit, display.key);
            doc->ensureUpToDate();
            same(target, display.pixels());
            EXPECT_EQ(watch.count, 0u);
        }
        for (auto item : selection.items()) item->setTransformPreview(display.key, std::nullopt);
        selection.applyAffine(edit, false);
        doc->ensureUpToDate();
        { SCOPED_TRACE("release"); same(target, display.pixels()); }
        auto widths = pens(*doc);
        ASSERT_EQ(widths.size(), 3u);
        for (auto const &[id, actual] : widths) EXPECT_NEAR(actual, width, 1e-5) << id;
        auto copy = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(copy);
        copy->ensureUpToDate();
        { SCOPED_TRACE("reopen"); same(target, Display(*copy).pixels()); }
    }
}

TEST_F(TransformStrokeTest, ClonedMaskRefreshesWhenItsPenChanges)
{
    // Both instances use the same mask at the same scale but with different
    // pen factors. A mask cache keyed only by transform mixes up their bounds.
    auto doc = load(masked_source +
                    "<use id='thin' xlink:href='#original' y='110' transform='scale(4 1)' "
                    "proof:even-stroke='true' proof:mask-stroke-scale='.5'/>"
                    "<use id='thick' xlink:href='#original' y='220' transform='scale(4 1)' "
                    "proof:even-stroke='true' proof:mask-stroke-scale='1'/>", "stroke:none;stroke-linejoin:miter;");
    doc->ensureUpToDate();
    Display display(*doc);
    auto check = [&](int width) {
        auto truth = load("<path stroke='#036' stroke-width='" + std::to_string(width) +
                          "' d='M20 20H80V80H20Z M80 130H320V190H80Z'/>"
                          "<path stroke='#036' stroke-width='" + std::to_string(2 * width) +
                          "' d='M80 240H320V300H80Z'/>", "stroke-linejoin:miter;");
        truth->ensureUpToDate();
        same(Display(*truth).pixels(), display.pixels());
        for (auto name : {"thin", "thick", "thin"}) {
            auto const bounds = cast<SPItem>(doc->getObjectById(name))->documentVisualBounds();
            ASSERT_TRUE(bounds);
            auto const pen = std::string_view(name) == "thin" ? width : 2 * width;
            EXPECT_NEAR(bounds->width(), 240 + pen, .01);
            EXPECT_NEAR(bounds->height(), 60 + pen, .01);
        }
    };
    check(6);
    doc->getObjectById("ring")->setAttribute("stroke-width", "8");
    doc->ensureUpToDate();
    check(8);
}

TEST_F(TransformStrokeTest, ClonedMaskKeepsUnsupportedResourcesUneven)
{
    for (auto const &inside : {"<g><path d='M20 20H80' stroke='white' stroke-width='6'/></g>",
                               "<use xlink:href='#line'/>"}) {
        SCOPED_TRACE(inside);
        auto doc = load(std::string("<defs><path id='line' d='M20 20H80' stroke='white' stroke-width='6'/>"
                                    "<mask id='m' maskUnits='userSpaceOnUse'>") + inside +
                        "</mask></defs><path id='o' mask='url(#m)' d='M0 0H100V100H0Z'/>"
                        "<use id='item' xlink:href='#o' y='110'/>", "fill:#036;stroke:none;");
        doc->ensureUpToDate();
        Selection selection(doc.get());
        auto use = cast<SPUse>(doc->getObjectById("item"));
        ASSERT_TRUE(use);
        selection.set(use);
        selection.applyAffine(Geom::Affine(Geom::Scale(4, 1)));
        doc->ensureUpToDate();
        EXPECT_FALSE(use->getAttribute(MASK_PEN_SCALE));
        bool found = false;
        measure_strokes(*doc->getRoot(), [&](SPItem &owner, PrintedStroke const &pen) {
            if (&owner != use) return;
            EXPECT_TRUE(pen.resource && pen.uneven());
            found = true;
        });
        EXPECT_TRUE(found);
    }
}

TEST_F(TransformStrokeTest, CloneKeepsDashesWhenItSuppliesWidthOrPattern)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/options/dash/scale", false);
    for (bool width : {false, true}) for (bool percent : {false, true}) {
        SCOPED_TRACE(::testing::Message() << (width ? "use width" : "use dashes") << (percent ? " 200%" : " 16px"));
        // 3pt is 4px. The absolute edit starts with an existing pen factor
        // from a previous transform, so it has twice the page width and dashes.
        std::string const pen = " stroke-width='3pt'";
        std::string const pattern = " style='stroke-dasharray:9pt,3.75pt;stroke-dashoffset:-2.25pt'";
        auto const source = "<defs><path id='o' d='M20 30H240'" + (width ? pattern : pen) + "/></defs>";
        auto const sibling = "<use xlink:href='#o' y='60'" + (width ? pen : pattern) + "/>";
        auto doc = load(source + "<use id='u' xlink:href='#o'" + (width ? pen : pattern) +
                        (percent ? "" : " proof:even-stroke='true' proof:stroke-scale='2'") + "/>" + sibling);
        auto reference = load(source + "<path d='M20 30H240' style='" +
                              (percent ? "stroke-width:8;stroke-dasharray:12,5;stroke-dashoffset:-3"
                                       : "stroke-width:16;stroke-dasharray:24,10;stroke-dashoffset:-6") +
                              "'/>" + sibling);
        ASSERT_TRUE(doc && reference);
        doc->ensureUpToDate();
        reference->ensureUpToDate();
        Display display(*doc), expected(*reference);
        auto const before = display.pixels();
        auto const wanted = expected.pixels();
        auto use = cast<SPUse>(doc->getObjectById("u"));
        ASSERT_TRUE(use && use->get_original());
        DocumentUndo::setUndoSensitive(doc.get(), true);
        if (percent) {
            EXPECT_FALSE(scale_stroke_widths({use}, 2, false));
        } else {
            auto css = sp_repr_css_attr_new();
            sp_repr_css_set_property_double(css, "stroke-width", 16);
            sp_desktop_apply_css_recursive(use, css, true);
            sp_repr_css_attr_unref(css);
            EXPECT_FALSE(match_clone_widths({use}, 16));
        }
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Set stroke width"), "");
        doc->ensureUpToDate();
        EXPECT_EQ(use->get_original(), doc->getObjectById("o"));
        EXPECT_NEAR(shown_stroke_width(*use).value_or(0), percent ? 8 : 16, 1e-5);
        check_pixels(display.pixels(), wanted);
        auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        ASSERT_TRUE(reopened);
        reopened->ensureUpToDate();
        Display again(*reopened);
        check_pixels(again.pixels(), wanted);
        auto clone = cast<SPUse>(reopened->getObjectById("u"));
        ASSERT_TRUE(clone && clone->child);
        auto check = [&](SPItem const &item, double scale) {
            auto const &dashes = item.style->stroke_dasharray.values;
            ASSERT_EQ(dashes.size(), 2u);
            EXPECT_NEAR(item.style->stroke_width.computed * scale, percent ? 8 : 16, 1e-5);
            EXPECT_NEAR(dashes[0].computed * scale, percent ? 12 : 24, 1e-5);
            EXPECT_NEAR(dashes[1].computed * scale, percent ? 5 : 10, 1e-5);
            EXPECT_NEAR(item.style->stroke_dashoffset.computed * scale, percent ? -3 : -6, 1e-5);
        };
        check(*clone->child, stroke_scale(clone->child));
        auto copy = clone->unlink();
        ASSERT_TRUE(copy);
        reopened->ensureUpToDate();
        check(*copy, 1);
        check_pixels(again.pixels(), wanted);
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        check_pixels(display.pixels(), before);
    }
}

TEST_F(TransformStrokeTest, CloneKeepsProtectedAndSourceOwnedDashDeclarations)
{
    struct Case { char const *source; char const *use; bool scale; };
    for (auto const &c : {
            Case{"stroke-dasharray:9,4", "stroke-dasharray:12,5", false},
            Case{"stroke-dashoffset:3", "stroke-dasharray:12,5;stroke-dashoffset:2", false},
            Case{"", "stroke-dasharray:12,5;fill:none !important", false},
            Case{"", "stroke-dasharray:2em,1em", false},
            Case{"", "stroke-dasharray:12,5;stroke-dashoffset:3", true}}) {
        SCOPED_TRACE(::testing::Message() << c.source << " / " << c.use);
        auto doc = load(std::string("<defs><path id='o' d='M20 30H240' style='stroke-width:4;") + c.source +
                        "'/></defs><use id='u' xlink:href='#o' style='" + c.use + "'/>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto use = cast<SPUse>(doc->getObjectById("u"));
        ASSERT_TRUE(use && use->get_original());
        std::string const source = use->get_original()->getAttribute("style");
        std::string const local = use->getAttribute("style");
        EXPECT_EQ(scale_stroke_widths({use}, 2, c.scale), !c.scale);
        doc->ensureUpToDate();
        EXPECT_EQ(use->get_original()->getAttribute("style"), source);
        EXPECT_EQ(use->getAttribute("style"), local);
        EXPECT_NEAR(shown_stroke_width(*use).value_or(0), 8, 1e-5);
    }
}

TEST_F(TransformStrokeTest, CloneDashNoticeOnlyForChangedPatterns)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/options/dash/scale", false);
    auto doc = load("<defs><path id='line' d='M20 30H240' stroke-width='4' stroke-dasharray='12,5'/>"
                    "<path id='solid' d='M20 40H240' stroke-width='4'/>"
                    "<g id='pair'><use xlink:href='#solid'/><use xlink:href='#line'/></g></defs>"
                    "<use id='u' xlink:href='#line'/>"
                    "<use id='s' xlink:href='#solid'/>"
                    "<use id='p' xlink:href='#pair'/>"
                    "<use id='off' xlink:href='#line' opacity='0'/>"
                    "<path id='plain' d='M20 50H240' stroke-width='4' stroke-dasharray='12,5'/>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = [&](char const *id) { return cast<SPItem>(doc->getObjectById(id)); };
    auto use = cast<SPUse>(item("u"));
    ASSERT_TRUE(use && use->child && item("s") && item("p") && item("off") && item("plain"));
    EXPECT_FALSE(match_clone_widths({use}, 4));
    EXPECT_TRUE(match_clone_widths({use}, 8));
    doc->ensureUpToDate();
    EXPECT_DOUBLE_EQ(shown_stroke_width(*use).value_or(0), 8);
    ASSERT_EQ(use->child->style->stroke_dasharray.values.size(), 2u);
    EXPECT_DOUBLE_EQ(use->child->style->stroke_dasharray.values[0].computed * stroke_scale(use->child), 24);
    EXPECT_FALSE(match_clone_widths({use}, 8));
    EXPECT_FALSE(scale_stroke_widths({item("plain"), item("s"), item("off")}, 2, false));
    EXPECT_TRUE(scale_stroke_widths({item("s"), item("p")}, 2, false));
    prefs->setBool("/options/dash/scale", true);
    EXPECT_FALSE(match_clone_widths({use}, 4));
}

TEST_F(TransformStrokeTest, CloneInReferencedGroupKeepsEachInheritedWidth)
{
    auto doc = load("<defs><path id='line' d='M20 30H240' stroke-dasharray='12,5'/></defs>"
                    "<g stroke-width='4'><g id='part'><g><use id='inner' xlink:href='#line'/></g></g></g>"
                    "<use id='copy' xlink:href='#part' y='60' stroke-width='10'/>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto inner = cast<SPUse>(doc->getObjectById("inner"));
    auto copy = cast<SPUse>(doc->getObjectById("copy"));
    ASSERT_TRUE(inner && copy);
    ASSERT_EQ(inner->hrefcount, 0u);
    ASSERT_DOUBLE_EQ(shown_stroke_width(*inner).value_or(0), 4);
    ASSERT_DOUBLE_EQ(shown_stroke_width(*copy).value_or(0), 10);

    // Writing 8 on the inner use would also replace the copy's inherited 10.
    scale_stroke_widths({inner}, 2, false);
    doc->ensureUpToDate();
    EXPECT_FALSE(inner->style->stroke_width.set);
    EXPECT_DOUBLE_EQ(shown_stroke_width(*inner).value_or(0), 8);
    EXPECT_DOUBLE_EQ(shown_stroke_width(*copy).value_or(0), 20);
}

TEST_F(TransformStrokeTest, WidthsAskedForReachClones)
{
    for (auto const &scene : clone_scenes()) for (bool own : {false, true}) for (bool reverse : {false, true}) {
        for (Geom::Affine const &edit : {Geom::Affine(), Geom::Affine(Geom::Scale(2, 1)), Geom::Affine(Geom::Scale(1.6))}) {
            SCOPED_TRACE(::testing::Message() << scene.name << edit << (own ? " own width" : " inherited") << reverse);
            Preferences::get()->setBool("/options/transform/stroke", false);
            auto doc = load(scene.body, "", "rotate(9 100 100) scale(1.1)");
            // A width of the original's own beats whatever is written on the clone.
            if (own) {
                for (auto id : {"o", "a", "b"}) {
                    if (auto item = doc->getObjectById(id); is<SPShape>(item) || is<SPText>(item)) {
                        item->setAttribute("style", "stroke-width:6;stroke-dasharray:9,4");
                    }
                }
            }
            doc->ensureUpToDate();
            Selection selection(doc.get());
            for (auto id : scene.selected) selection.add(doc->getObjectById(id));
            if (!edit.isIdentity()) selection.applyAffine(edit);
            doc->ensureUpToDate();
            auto items = selection.items_vector();
            if (reverse) std::reverse(items.begin(), items.end());
            auto expect = [&](std::map<std::string, double> const &found, auto &&wanted) {
                for (auto const &[id, edited] : scene.edited) {
                    // The clone of something in the group that was asked goes along with it.
                    if (std::string_view(scene.name) == "original in a group" && id == "u") continue;
                    EXPECT_NEAR(found.at(id), wanted(id, edited), 1e-4) << id;
                }
            };
            auto const before = pens(*doc);

            scale_stroke_widths(items, 1.5, true);
            doc->ensureUpToDate();
            auto const half_more = pens(*doc);
            {
                SCOPED_TRACE("percent");
                expect(half_more, [&](auto const &id, bool edited) { return before.at(id) * (edited ? 1.5 : 1); });
            }
            auto css = sp_repr_css_attr_new();
            sp_repr_css_set_property_double(css, "stroke-width", 9);
            for (auto item : items) sp_desktop_apply_css_recursive(item, css, true);
            sp_repr_css_attr_unref(css);
            match_clone_widths(items, 9);
            doc->ensureUpToDate();
            SCOPED_TRACE("typed");
            expect(pens(*doc), [&](auto const &id, bool edited) { return edited ? 9 : before.at(id); });
            for (auto item : items) EXPECT_NEAR(shown_stroke_width(*item).value_or(0), 9, 1e-4);
        }
    }

    // Strokes of different widths: a percentage works on each, one width can't.
    auto doc = load("<g id='o'><path d='M30 30H90V80H30Z' style='stroke-width:2'/><path d='M30 100H90' style='stroke-width:8'/></g>"
                    "<use id='u' xlink:href='#o' transform='translate(100 40)'/>");
    doc->ensureUpToDate();
    auto use = cast<SPItem>(doc->getObjectById("u"));
    auto widths = [&] {
        doc->ensureUpToDate();
        std::vector<double> out;
        measure_strokes(*use, [&](SPItem &, PrintedStroke const &pen) { out.push_back(pen.major); });
        return out;
    };
    match_clone_widths({use}, 5);
    EXPECT_EQ(widths(), (std::vector<double>{2, 8}));
    scale_stroke_widths({use}, .5, true);
    auto const halved = widths();
    ASSERT_EQ(halved.size(), 2u);
    EXPECT_NEAR(halved[0], 1, 1e-6);
    EXPECT_NEAR(halved[1], 4, 1e-6);
}

TEST_F(TransformStrokeTest, RigidMotionKeepsStyleBytes)
{
    std::string const css = "stroke:#123456; stroke-width:3.123456789;stroke-dasharray:2.875, 1;fill:none";
    for (auto scale : {false, true}) {
        Preferences::get()->setBool("/options/transform/stroke", scale);
        for (auto parent : {"", "rotate(37)"}) {
            for (auto frame : {"", "scale(2 1)"}) {
                for (bool group : {false, true}) for (bool center : {false, true}) {
                    SCOPED_TRACE(::testing::Message() << parent << frame << group << scale << " center " << center);
                    std::string leaf = "<path id='p' d='M20 20H40V70' style='" + css + "' transform='" + frame + "'/>";
                    auto doc = load(group ? "<g id='g' transform='rotate(19)'>" + leaf + "</g>" : leaf, "", parent);
                    doc->ensureUpToDate();
                    auto item = cast<SPItem>(doc->getObjectById(group ? "g" : "p"));
                    auto p = doc->getObjectById("p");
                    if (center) item->setAttribute("inkscape:transform-center-x", "7");
                    Selection selection(doc.get());
                    selection.set(item);
                    for (int i = 0; i < 236; ++i) {
                        if (i < 200) selection.moveRelative(.3, -.4);
                        else selection.applyAffine(Geom::Rotate::from_degrees(10));
                        doc->ensureUpToDate();
                        ASSERT_EQ(css, p->getAttribute("style")) << i;
                        // A shape in an ordinary frame takes the motion into its points.
                        // Otherwise Remove Transforms would undo every earlier move.
                        if (!group && !*frame) {
                            ASSERT_FALSE(p->getAttribute("transform")) << i << ' ' << p->getAttribute("transform");
                        }
                    }
                }
            }
        }
    }
}

TEST_F(TransformStrokeTest, MoveKeepsPenWhenSharedGradientForks)
{
    auto doc = load("<linearGradient id='g'><stop stop-color='red'/><stop offset='1' stop-color='blue'/></linearGradient>"
                    "<rect id='a' x='10' y='10' width='40' height='30' "
                    "style='fill:url(#g);stroke:#000;stroke-width:3.123456789'/>"
                    "<rect id='b' x='70' y='10' width='40' height='30' style='fill:url(#g)'/>");
    doc->ensureUpToDate();
    auto rect = cast<SPRect>(doc->getObjectById("a"));
    Selection selection(doc.get());
    selection.set(rect);
    selection.moveRelative(5, 0);
    doc->ensureUpToDate();
    EXPECT_FALSE(rect->getAttribute("transform"));
    EXPECT_NEAR(rect->x.computed, 15, 1e-9);
    std::string style = rect->getAttribute("style");
    EXPECT_NE(style.find("stroke-width:3.123456789"), std::string::npos) << style;
    ASSERT_TRUE(rect->style->getFillPaintServer());
    EXPECT_NE(rect->style->getFillPaintServer(), cast<SPItem>(doc->getObjectById("b"))->style->getFillPaintServer());
}

std::string six_stars()
{
    std::string body;
    for (int i = 0; i < 6; ++i) {
        auto shape = shapes[5];
        shape.replace(shape.find("item"), 4, "s" + std::to_string(i));
        shape.replace(shape.find("60"), 2, std::to_string(40 + i * 60));
        body += shape;
    }
    return body;
}

TEST_F(TransformStrokeTest, SixStarsKeepOrderAcrossEveryTransform)
{
    for (std::string route : {"matrix", "multiply", "scale", "rotate", "percent", "angle", "linear",
                              "paste", "paste-whole", "stamp", "selection"}) {
        SCOPED_TRACE(route);
        auto doc = load(six_stars());
        doc->ensureUpToDate();
        Selection selection(doc.get());
        std::vector<std::string> ids{"s2", "s4", "s3", "s0", "s5", "s1"};
        for (auto const &id : ids) selection.add(doc->getObjectById(id.c_str()));
        auto check = [&](bool paths) {
            ASSERT_EQ(selection.size(), 6);
            int i = 0;
            for (auto obj : selection.items()) {
                EXPECT_EQ(ids[i++], obj->getId());
                EXPECT_EQ(is<SPPath>(obj), paths);
                EXPECT_EQ(is<SPStar>(obj), !paths);
            }
            EXPECT_STREQ(selection.firstItem()->getId(), "s2");
            EXPECT_STREQ(selection.lastItem()->getId(), "s1");
        };
        check(false);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        Geom::Affine stretch = Geom::Scale(2, 1);
        if (route == "matrix") transform_apply_matrix(&selection, stretch, true);
        if (route == "multiply") transform_apply_matrix(&selection, stretch, false);
        if (route == "scale") transform_scale(&selection, 200, 100, true, true, true, false);
        if (route == "rotate") transform_rotate(&selection, 10, true);
        if (route == "percent") transform_skew(&selection, 10, 0, SkewUnits::Percent, true, 1);
        if (route == "angle") transform_skew(&selection, .2, 0, SkewUnits::AngleRadians, true, 1);
        if (route == "linear") transform_skew(&selection, 8, 0, SkewUnits::Absolute, true, 1);
        if (route == "paste") UI::paste_size_separately(selection, {108, 50}, true, true);
        if (route == "paste-whole") selection.scaleRelative({100, 100}, Geom::Scale(2, 1));
        if (route == "stamp") {
            for (auto obj : TransformTargets(selection)) transform_item(*obj, stretch, TransformReason::Stamp, &selection);
        }
        if (route == "selection") selection.applyAffine(stretch);
        doc->ensureUpToDate();
        check(route != "rotate");
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Transform"), "");
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        check(false);
        ASSERT_TRUE(DocumentUndo::redo(doc.get()));
        check(route != "rotate");
    }
}

TEST_F(TransformStrokeTest, GroupAndSelectedChildConvertedOnce)
{
    for (bool group_first : {false, true}) {
        auto doc = load("<g id='g'>" + six_stars() + "</g>");
        doc->ensureUpToDate();
        Selection selection(doc.get());
        auto group = cast<SPItem>(doc->getObjectById("g"));
        auto child = cast<SPItem>(doc->getObjectById("s2"));
        std::vector<SPItem *> both{group, child};
        if (!group_first) std::reverse(both.begin(), both.end());
        selection.add(both.begin(), both.end());
        TransformTargets held(both);
        selection.applyAffine(Geom::Scale(2, 1));
        doc->ensureUpToDate();
        auto result = cast<SPPath>(doc->getObjectById("s2"));
        ASSERT_TRUE(result);
        ASSERT_EQ(selection.size(), 2);
        EXPECT_EQ(held.current(group_first ? 1 : 0), result);
        EXPECT_EQ(selection.firstItem(), held.current(0));
        EXPECT_EQ(selection.lastItem(), held.current(1));
        EXPECT_NEAR(result->geometricBounds()->max().x(), 380, .001);
    }
}

TEST_F(TransformStrokeTest, UnnamedShapeAndMetadataSurviveConversion)
{
    for (auto shape : {shapes[5], shapes[2]}) {
        auto doc = load(shape);
        doc->ensureUpToDate();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        Selection selection(doc.get());
        selection.set(item);
        item->removeAttribute("id");
        ASSERT_FALSE(item->getId());
        item->setAttribute("inkscape:label", "Turned");
        item->setAttribute("class", "proof-test");
        item->setAttribute("data-extra", "keep");
        item->setAttribute("sodipodi:custom", "also keep");
        for (auto attr : {"inkscape:rounded", "inkscape:randomized", "inkscape:flatsided",
                          "x1", "y1", "x2", "y2", "points"}) item->setAttribute(attr, "0");
        doc->ensureUpToDate();
        TransformTargets held(selection.items_vector());
        selection.applyAffine(Geom::Affine(1, 0, .2, 1, 0, 0));
        doc->ensureUpToDate();
        auto result = held.current(0);
        ASSERT_TRUE(is<SPPath>(result));
        EXPECT_EQ(result, selection.singleItem());
        for (auto attr : {"sodipodi:type", "inkscape:rounded", "inkscape:randomized",
                          "inkscape:flatsided", "x1", "y1", "x2", "y2", "points",
                          "x", "y", "width", "height"}) EXPECT_FALSE(result->getAttribute(attr)) << attr;
        EXPECT_STREQ(result->getAttribute("inkscape:label"), "Turned");
        EXPECT_STREQ(result->getAttribute("class"), "proof-test");
        EXPECT_STREQ(result->getAttribute("data-extra"), "keep");
        EXPECT_STREQ(result->getAttribute("sodipodi:custom"), "also keep");
    }
}

TEST_F(TransformStrokeTest, LaterStrokeAndPanelWidth)
{
    for (auto body : {"<text id='t' x='20' y='80'>Pen</text>",
                      "<rect id='t' width='100' height='80'/>",
                      "<rect id='t' width='100' height='80' filter='url(#blur)'/>"}) {
        for (bool preserve : {false, true}) {
            SCOPED_TRACE(body);
            Preferences::get()->setBool("/options/preservetransform/value", preserve);
            auto doc = load(std::string("<defs><filter id='blur'><feGaussianBlur stdDeviation='2'/></filter></defs>") +
                            body, "stroke:none");
            doc->ensureUpToDate();
            auto item = cast<SPItem>(doc->getObjectById("t"));
            transform_item(*item, Geom::Scale(5, 1), TransformReason::ReplaceMatrix);
            doc->ensureUpToDate();
            EXPECT_EQ(has_even_stroke(item), !item->i2doc_affine().preservesAngles());
            EXPECT_FALSE(shows_even_stroke(*item));
            auto css = sp_repr_css_attr_new();
            sp_repr_css_set_property(css, "stroke", "#000000");
            sp_repr_css_set_property_double(css, "stroke-width", 960. / 25.4);
            sp_desktop_apply_css_recursive(item, css, true);
            sp_repr_css_attr_unref(css);
            doc->ensureUpToDate();
            EXPECT_EQ(shows_even_stroke(*item), has_even_stroke(item));
            int count = 0;
            measure_strokes(*item, [&](SPItem &, PrintedStroke const &pen) {
                EXPECT_FALSE(pen.uneven());
                EXPECT_NEAR(pen.major, 960. / 25.4, .00001);
                ++count;
            });
            EXPECT_EQ(count, 1);
        }
    }
    auto doc = load("<text id='t' proof:even-stroke='true' stroke='none'>A<tspan id='s' stroke='red'>B</tspan></text>");
    doc->ensureUpToDate();
    EXPECT_TRUE(shows_even_stroke(*doc->getObjectById("t")));
    doc->getObjectById("s")->setAttribute("stroke-opacity", "0");
    doc->ensureUpToDate();
    EXPECT_FALSE(shows_even_stroke(*doc->getObjectById("t")));
}

TEST_F(TransformStrokeTest, RetainedPenSurvivesLayerCopyAndUngroup)
{
    for (bool scale : {false, true}) {
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load("<g id='layer' transform='scale(3,2)' inkscape:groupmode='layer'/>"
                        "<g id='g' transform='scale(2,1)'><text id='t' x='15' y='80' font-size='42' "
                        "style='stroke-width:4;stroke:#000' proof:even-stroke='true'>Pen</text></g>");
        doc->ensureUpToDate();
        Selection selection(doc.get());
        selection.set(doc->getObjectById("g"));
        auto check = [&] {
            doc->ensureUpToDate();
            auto t = selection.singleItem();
            ASSERT_TRUE(t);
            EXPECT_TRUE(shows_even_stroke(*t));
            EXPECT_NEAR(t->i2doc_affine()[0], 2, .00001);
            EXPECT_NEAR(t->i2doc_affine()[3], 1, .00001);
            EXPECT_NEAR(t->style->stroke_width.computed, 4, .00001);
        };
        selection.ungroup(true);
        check();
        selection.duplicate(true);
        check();
        // toLayer exercises sp_selection_copy_impl and sp_selection_paste_impl.
        selection.toLayer(doc->getObjectById("layer"));
        check();
        selection.group();
        selection.ungroup(true);
        check();
    }
}

TEST_F(TransformStrokeTest, NestedViewportPickingAndUpdates)
{
    auto doc = load("<svg id='frame' x='60' y='40' width='80' height='40' viewBox='0 0 40 20'>"
                    "<rect x='-8' y='-4' width='56' height='28' fill='black' stroke='none'/></svg>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto frame = cast<SPRoot>(doc->getObjectById("frame"));
    ASSERT_TRUE(frame);
    Display display(*doc);
    auto const view = frame->get_arenaitem(display.key);
    ASSERT_TRUE(view);
    auto check = [&](bool overflow) {
        doc->ensureUpToDate();
        auto const pixels = display.pixels();
        EXPECT_TRUE(view->pick(Geom::Point(68, 44), 0, {}));
        EXPECT_EQ(bool(view->pick(Geom::Point(49, 44), 0, {})), overflow);
        EXPECT_EQ(pixels[4 * (44 * 640 + 49) + 3], overflow ? 255 : 0);
        EXPECT_EQ(pixels[4 * (44 * 640 + 68) + 3], 255);
        auto const transform = frame->i2doc_affine();
        auto const whole = Geom::Rect::from_xywh(44, 32, 112, 56);
        auto const trim = Geom::Rect::from_xywh(60, 40, 80, 40);
        EXPECT_TRUE(frame->geometricBounds(transform) == whole);
        EXPECT_TRUE(frame->visualBounds(transform) == (overflow ? whole : trim));
    };
    check(false);
    frame->setAttribute("overflow", "visible");
    check(true);
    frame->setAttribute("overflow", "hidden");
    check(false);
    frame->setAttribute("width", "0");
    doc->ensureUpToDate();
    auto const hidden = display.pixels();
    EXPECT_FALSE(view->pick(Geom::Point(68, 44), 0, {}));
    EXPECT_FALSE(frame->visualBounds(frame->i2doc_affine()));
    EXPECT_EQ(hidden[4 * (44 * 640 + 68) + 3], 0);
    frame->setAttribute("width", "80");
    check(false);
}

TEST_F(TransformStrokeTest, PickAndUnionRetainedPath)
{
    auto doc = load("<path id='a' d='M20 40 H100 V100 H20Z' transform='scale(4,1)' "
                    "proof:even-stroke='true' style='fill:none;stroke-width:10;stroke:black'/>"
                    "<path id='b' d='M300 50H440V80H300Z'/>");
    doc->ensureUpToDate();
    Display display(*doc);
    display.pixels();
    auto a = cast<SPItem>(doc->getObjectById("a"));
    auto view = a->get_arenaitem(display.key);
    ASSERT_TRUE(view);
    for (auto pt : {Geom::Point(72, 60), Geom::Point(160, 32)}) EXPECT_TRUE(view->pick(pt, 0, {}));
    for (auto pt : {Geom::Point(68, 60), Geom::Point(160, 28)}) EXPECT_FALSE(view->pick(pt, 0, {}));
    Selection selection(doc.get());
    selection.setList(std::vector<SPItem *>{a, cast<SPItem>(doc->getObjectById("b"))});
    selection.pathUnion(true, true);
    doc->ensureUpToDate();
    auto result = selection.singleItem();
    ASSERT_TRUE(result);
    EXPECT_TRUE(shows_even_stroke(*result));
    measure_strokes(*result, [&](SPItem &, PrintedStroke const &pen) {
        EXPECT_NEAR(pen.major, 20, .00001);
        EXPECT_FALSE(pen.uneven());
    });
}

TEST_F(TransformStrokeTest, TextPointerMove)
{
    std::string body = "<g id='item'>";
    for (int i = 0; i < 200; ++i) {
        body += "<text proof:even-stroke='true' font-size='16' stroke-width='.6' transform='translate(" +
                std::to_string(60 * (i % 10)) + " " + std::to_string(18 * (i / 10 + 1)) +
                ") scale(2 1)'>Ab</text>";
    }
    auto doc = load(body + "</g>");
    doc->ensureUpToDate();
    Display display(*doc);
    display.pixels();
    auto group = cast<SPItem>(doc->getObjectById("item"));
    Selection selection(doc.get());
    selection.set(group);
    ReprChanges watch(*doc->getReprRoot());
    auto original = group->i2dt_affine();
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    for (int i = 1; i <= 10; ++i) {
        auto edit = Geom::Scale(1 + i * .005, 1);
        group->set_i2d_affine(original * edit);
        selection.setTransformPreview(edit, display.key);
        doc->ensureUpToDate();
        display.pixels();
    }
    auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
    std::cout << "200 texts including pixels: " << elapsed.count() / 10. << " us/move\n";
    EXPECT_EQ(watch.count, 0u);
}

TEST_F(TransformStrokeTest, TextFramesPreviewAndReopen)
{
    std::string const cases[] = {
        "<text id='t' x='30' y='60'>ABC</text>",
        "<text id='t' x='30' y='60' style='inline-size:120px'>ABC</text>",
        "<defs><rect id='frame' x='30' y='30' width='135' height='85'/></defs>"
        "<text id='t' style='shape-inside:url(#frame);white-space:pre'>ABC</text>",
        "<defs><path id='line' d='M30 60 Q100 30 160 60'/></defs>"
        "<text id='t'><textPath xlink:href='#line'>ABC</textPath></text>",
        "<flowRoot id='t'><flowRegion><rect x='30' y='30' width='150' height='100'/></flowRegion>"
        "<flowPara>ABC</flowPara></flowRoot>",
        "<text id='t' x='30' y='60' textLength='70' lengthAdjust='spacingAndGlyphs'>ABC</text>",
        "<text id='t' x='30' y='60' style='text-decoration:underline'>A"
        "<tspan stroke-width='3' stroke-dasharray='5,3' stroke-dashoffset='1'>BC</tspan></text>",
        "<text id='t' x='108' y='60' direction='rtl'>&#x5d0;&#x5d1;</text>",
        "<text id='t' x='50' y='30' style='writing-mode:vertical-rl'>ABC</text>"
    };
    for (auto const &body : cases) for (auto const &edit : edits) for (bool scale : {false, true}) {
        SCOPED_TRACE(::testing::Message() << body << edit << scale);
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load("<g id='item'><g>" + body + "</g></g>", "font-size:30px;font-family:Arial", "rotate(8)");
        doc->ensureUpToDate();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        Display display(*doc);
        auto initial = display.pixels();
        Selection selection(doc.get());
        selection.set(item);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        ReprChanges watch(*doc->getReprRoot());
        item->set_i2d_affine(item->i2dt_affine() * edit);
        selection.setTransformPreview(edit, display.key);
        doc->ensureUpToDate();
        auto preview = display.pixels();
        EXPECT_EQ(watch.count, 0u);
        item->setTransformPreview(display.key, std::nullopt);
        selection.applyAffine(edit, false);
        doc->ensureUpToDate();
        auto result = display.pixels();
        { SCOPED_TRACE("Preview"); check_pixels(preview, result); }
        auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
        reopened->ensureUpToDate();
        auto saved = cast<SPItem>(reopened->getObjectById("t"));
        ASSERT_TRUE(saved);
        EXPECT_EQ(has_even_stroke(saved), !edit.preservesAngles(1e-10));
        Display copy(*reopened);
        { SCOPED_TRACE("Reload"); check_pixels(result, copy.pixels()); }
        int runs = 0;
        measure_strokes(*saved, [&](SPItem &, PrintedStroke pen) {
            EXPECT_FALSE(pen.uneven());
            EXPECT_NEAR(pen.major, (++runs == 1 ? 6 : 3) * (scale ? edit.descrim() : 1.), .0001);
        });
        EXPECT_GT(runs, 0);
        DocumentUndo::done(doc.get(), Util::Internal::ContextString("Stretch type"), "");
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        { SCOPED_TRACE("Undo"); check_pixels(initial, display.pixels()); }
    }
}

TEST_F(TransformStrokeTest, TextWidthAndEditing)
{
    for (bool scale : {false, true}) {
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto doc = load("<text id='item' x='20' y='40' style='stroke-width:6;stroke-dasharray:7,3'>ABC</text>");
        doc->ensureUpToDate();
        auto item = cast<SPItem>(doc->getObjectById("item"));
        Selection selection(doc.get());
        selection.set(item);
        auto change = [&](Geom::Affine edit) {
            selection.applyAffine(edit);
            doc->ensureUpToDate();
        };
        for (int i = 0; i < 50; ++i) {
            change(Geom::Scale(5, 1));
            ASSERT_TRUE(has_even_stroke(item));
            change(Geom::Scale(.2, 1));
            ASSERT_FALSE(has_even_stroke(item));
            EXPECT_NEAR(item->style->stroke_width.computed * item->i2doc_affine().descrim(), 6, 1e-6);
        }
        change(Geom::Scale(5, 1));
        auto css = std::string(item->getAttribute("style"));
        for (int i = 0; i < 236; ++i) {
            if (i < 200) selection.moveRelative(.25, -.1);
            else change(Geom::Rotate::from_degrees(10));
            ASSERT_EQ(item->getAttribute("style"), css);
            ASSERT_STREQ(item->getAttribute(EVEN_STROKE), "true");
        }
        item->firstChild()->getRepr()->setContent("Changed");
        item->setAttribute("font-size", "20");
        item->setAttribute("font-family", "Arial");
        doc->ensureUpToDate();
        measure_strokes(*item, [&](SPItem &, PrintedStroke pen) {
            EXPECT_FALSE(pen.uneven());
            EXPECT_NEAR(pen.major, 6 * (scale ? std::sqrt(5.) : 1.), .00001);
        });
        change(Geom::Scale(1, 5));
        EXPECT_FALSE(has_even_stroke(item));
        EXPECT_NEAR(item->style->stroke_width.computed * item->i2doc_affine().descrim(), scale ? 30 : 6, .00001);
    }
}

TEST_F(TransformStrokeTest, TextComparedWithIndependentPaths)
{
    for (bool scale : {false, true}) {
        Preferences::get()->setBool("/options/transform/stroke", scale);
        auto render = [&](bool paths, bool outline) {
            auto doc = load("<text id='t' x='15' y='110' font-size='90' font-family='Arial'>HI</text>");
            doc->ensureUpToDate();
            Selection selection(doc.get());
            selection.set(doc->getObjectById("t"));
            if (paths) selection.toCurves(true);
            doc->ensureUpToDate();
            selection.applyAffine(Geom::Scale(5, 1));
            doc->ensureUpToDate();
            if (outline) selection.strokesToPaths(false, true);
            doc->ensureUpToDate();
            Display display(*doc);
            return display.pixels();
        };
        auto judge = render(true, false);
        same(judge, render(false, false));
        same(judge, render(false, true));
    }
}

TEST_F(TransformStrokeTest, LargeGroupPointerMove)
{
    std::string body = "<g id='item'>";
    for (int i = 0; i < 2000; ++i) {
        body += "<path d='M" + std::to_string(i % 50 * 2) + "," + std::to_string(i / 50 * 6) + "h1v3'/>";
    }
    auto doc = load(body + "</g>");
    doc->ensureUpToDate();
    Display display(*doc);
    display.pixels();
    auto group = cast<SPItem>(doc->getObjectById("item"));
    ReprChanges watch(*doc->getReprRoot());
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    group->set_i2d_affine(group->i2dt_affine() * edits[3]);
    StrokePlan plan(*group, group->transform, TransformReason::Edit);
    auto planned = Clock::now();
    plan.preview(display.key);
    auto applied = Clock::now();
    doc->ensureUpToDate();
    display.pixels();
    auto end = Clock::now();
    auto us = [](auto t) { return std::chrono::duration_cast<std::chrono::microseconds>(t).count(); };
    std::cout << "2000 grouped paths, microseconds: plan " << us(planned - start)
              << ", preview " << us(applied - planned) << ", total including pixels " << us(end - start) << std::endl;
    EXPECT_EQ(watch.count, 0u);
}

TEST_F(TransformStrokeTest, MarkerPatternFollowsEachOwner)
{
    // A shared marker has a pattern and a solid colour simultaneously.
    // Compare with separate, explicitly painted marker definitions.
    auto scene = [&](std::string const &a, std::string const &b, bool shared) {
        auto marker = [](std::string id, std::string const &ink) {
            return "<marker id='" + id + "' overflow='visible' markerUnits='userSpaceOnUse'>"
                   "<g fill='" + ink + "' stroke='none'><rect x='-15' y='-15' width='30' height='30'"
                   " fill-opacity='.6'/></g></marker>";
        };
        return load(
            "<defs><pattern id='tiles' patternUnits='userSpaceOnUse' width='10' height='10'>"
            "<rect width='5' height='10' fill='#08f' stroke='none'/></pattern>"
            "<pattern id='paint' xlink:href='#tiles'/>" +
            marker("tip", shared ? "context-stroke" : a) + (shared ? "" : marker("other", b)) +
            "<path id='line' d='M30 110H140' marker-end='url(#" + (shared ? "tip" : "other") + ")'/></defs>"
            "<path id='item' d='M30 40H140' stroke='" + a + "' marker-end='url(#tip)'/>"
            "<use id='clone' xlink:href='#line' stroke='" + b + "'/>");
    };
    std::string const tiles = "url(#paint)", solid = "#d42";
    auto doc = scene(tiles, solid, true);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    Display display(*doc);
    auto check = [&](std::string const &a, std::string const &b) {
        auto expected = scene(a, b, false);
        ASSERT_TRUE(expected);
        expected->ensureUpToDate();
        doc->ensureUpToDate();
        check_pixels(Display(*expected).pixels(), display.pixels());
    };
    check(tiles, solid);
    auto item = doc->getObjectById("item");
    auto clone = doc->getObjectById("clone");
    ASSERT_TRUE(item && clone);
    item->setAttribute("stroke", solid.c_str());
    clone->setAttribute("stroke", tiles.c_str());
    check(solid, tiles);
    item->setAttribute("stroke", tiles.c_str());
    check(tiles, tiles);

    // Tear down a second view while the first survives. Releasing the
    // pattern must also detach its marker views during a drawing snapshot.
    check_pixels(Display(*doc).pixels(), display.pixels());
    auto server = doc->getObjectById("paint");
    ASSERT_TRUE(server);
    display.drawing.snapshot();
    server->deleteObject();
    doc->ensureUpToDate();
    display.drawing.unsnapshot();
    check("none", "none");
}

TEST_F(TransformStrokeTest, SplitMarkerBounds)
{
    auto doc = load(
        "<defs><marker id='tip' overflow='visible' markerUnits='userSpaceOnUse' stroke='none'>"
        "<rect x='-11' y='-16' width='22' height='16' fill='context-stroke'/>"
        "<path d='M-11 -16H11V0H-11Z' transform='translate(0 16)' fill='context-fill'/>"
        "<rect x='350' y='220' width='80' height='80' display='none'/></marker></defs>"
        "<path id='item' d='M20 25H80' stroke='#26d' fill='#d32' stroke-width='4'"
        " marker-start='url(#tip)' marker-end='url(#tip)'/>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item);
    auto const box = item->visualBounds();
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->left(), 9., 1e-6);
    EXPECT_NEAR(box->right(), 91., 1e-6);
    EXPECT_NEAR(box->top(), 9., 1e-6);
    EXPECT_NEAR(box->bottom(), 41., 1e-6);
}

TEST_F(TransformStrokeTest, MarkerAttachedDuringSnapshot)
{
    auto doc = load(
        "<defs><pattern id='paint' patternUnits='userSpaceOnUse' width='10' height='10'>"
        "<rect width='5' height='10' fill='#08f' stroke='none'/></pattern>"
        "<marker id='tip' overflow='visible' markerUnits='userSpaceOnUse' stroke='none'>"
        "<g fill='context-stroke'><rect x='-15' y='-15' width='30' height='30'/></g></marker></defs>"
        "<path id='item' d='M30 40H140' stroke='url(#paint)' marker-mid='url(#tip)'/>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPPath>(doc->getObjectById("item"));
    ASSERT_TRUE(item);
    ASSERT_TRUE(item->get_markers().empty());
    Display display(*doc);
    auto const before = display.pixels();
    // Adding a node splits the same straight segment without changing
    // the outline, but creates the first instance of its mid marker.
    display.drawing.snapshot();
    item->setAttribute("d", "M30 40H85H140");
    doc->ensureUpToDate();
    display.drawing.unsnapshot();
    ASSERT_EQ(item->get_markers().size(), 1u);
    auto const expected = Display(*doc).pixels();
    ASSERT_TRUE(before != expected);
    check_pixels(expected, display.pixels());

    // A second split replaces the existing set of marker instances.
    display.drawing.snapshot();
    item->setAttribute("d", "M30 40H60H85H140");
    doc->ensureUpToDate();
    display.drawing.unsnapshot();
    ASSERT_EQ(item->get_markers().size(), 2u);
    check_pixels(Display(*doc).pixels(), display.pixels());

    // A paint update can queue a refresh whose owner is then deleted.
    display.drawing.snapshot();
    item->setAttribute("stroke", "#d42");
    doc->ensureUpToDate();
    item->deleteObject();
    doc->ensureUpToDate();
    display.drawing.unsnapshot();
    EXPECT_FALSE(doc->getObjectById("item"));
    check_pixels(Display(*doc).pixels(), display.pixels());
}

TEST_F(TransformStrokeTest, PrintMarkerSiblingsWithoutNestedMarkers)
{
    // Exercise the legacy print traversal without registering a device.
    struct Counter final : Extension::Implementation::Implementation {
        unsigned binds = 0, releases = 0;
        std::vector<Colors::Color> paints;
        unsigned bind(Extension::Print *, Geom::Affine const &, float) override { return ++binds; }
        unsigned release(Extension::Print *) override { return ++releases; }
        unsigned fill(Extension::Print *, Geom::PathVector const &, Geom::Affine const &, SPStyle const *style,
                      Geom::OptRect const &, Geom::OptRect const &, Geom::OptRect const &) override
        {
            EXPECT_TRUE(style->fill.isColor());
            if (style->fill.isColor()) paints.push_back(style->fill.getColor());
            return 0;
        }
    } counter;
    constexpr char descriptor[] =
        "<inkscape-extension xmlns='" INKSCAPE_EXTENSION_URI "'><name>Marker test</name>"
        "<id>org.inkscape.test.marker-print</id><print/></inkscape-extension>";
    auto xml = sp_repr_read_mem(descriptor, sizeof(descriptor) - 1, INKSCAPE_EXTENSION_URI);
    ASSERT_TRUE(xml);
    Extension::Print module(xml->root(), Extension::Print::ImplementationHolder::make_nonowning(&counter), nullptr);
    Inkscape::GC::release(xml);
    SPPrintContext ctx{&module};
    auto doc = load(
        "<defs><marker id='extra'><rect width='8' height='8' fill='#ff0'/></marker>"
        "<marker id='tip' markerUnits='userSpaceOnUse' stroke='none'>"
        "<rect id='sibling' width='10' height='8' fill='#08f'/>"
        "<path id='inside' d='M0 0H10V10Z' fill='context-stroke' marker-end='url(#extra)'/></marker></defs>"
        "<path id='item' d='M30 40H140' stroke='#d42' marker-end='url(#tip)'/>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPPath>(doc->getObjectById("item"));
    auto inside = cast<SPPath>(doc->getObjectById("inside"));
    auto sibling = doc->getObjectById("sibling");
    ASSERT_TRUE(item && inside && sibling);
    ASSERT_FALSE(inside->hasMarkers());
    ASSERT_EQ(inside->get_markers().size(), 1u);
    item->invoke_print(&ctx);
    EXPECT_EQ(ctx.context_item, nullptr);
    EXPECT_EQ(counter.binds, 1u);
    EXPECT_EQ(counter.releases, 1u);
    ASSERT_EQ(counter.paints.size(), 2u);
    EXPECT_EQ(counter.paints[0], sibling->style->fill.getColor());
    EXPECT_EQ(counter.paints[1], item->style->stroke.getColor());
}

} // namespace

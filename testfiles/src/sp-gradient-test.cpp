// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Unit tests migrated from cxxtest
 *
 * Authors:
 *   Adrian Boguszewski
 *
 * Copyright (C) 2018 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <glibmm/i18n.h>
#include <cairo.h>
#include <doc-per-case-test.h>
#include <src/object/sp-gradient.h>
#include <src/attributes.h>
#include <2geom/transforms.h>
#include <src/xml/node.h>
#include <src/xml/simple-document.h>
#include <src/svg/svg.h>
#include "display/drawing-paintserver.h"
#include "document-undo.h"
#include "gradient-chemistry.h"
#include "mesh-copy.h"
#include "inkscape.h"
#include "spot-ink.h"
#include "colors/color.h"
#include "colors/spaces/base.h"
#include "object/gradient-perceptual.h"
#include "object/gradient-rendering.h"
#include "object/mesh-object.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-path.h"
#include "object/sp-stop.h"
#include "object/sp-defs.h"
#include "object/sp-star.h"
#include "preferences.h"
#include "style.h"
#include "xml/repr.h"

using namespace Inkscape;
using namespace Inkscape::XML;

class SPGradientTest: public DocPerCaseTest {
public:
    SPGradientTest() {
        DocPerCaseTest::SetUpTestCase();
        gr = new SPGradient();
    }

    ~SPGradientTest() override {
        delete gr;
        DocPerCaseTest::TearDownTestCase();
    }

    SPGradient *gr;
};

TEST_F(SPGradientTest, Init) {
    ASSERT_TRUE(gr != nullptr);
    EXPECT_TRUE(gr->gradientTransform.isIdentity());
    EXPECT_TRUE(Geom::are_near(Geom::identity(), gr->gradientTransform));
}

TEST_F(SPGradientTest, SetGradientTransform) {
    gr->document = _doc.get();

    gr->setKeyValue(SPAttr::GRADIENTTRANSFORM, "translate(5, 8)");
    EXPECT_TRUE(Geom::are_near(Geom::Affine(Geom::Translate(5.0, 8.0)), gr->gradientTransform));

    gr->setKeyValue(SPAttr::GRADIENTTRANSFORM, "");
    EXPECT_TRUE(Geom::are_near(Geom::identity(), gr->gradientTransform));

    gr->setKeyValue(SPAttr::GRADIENTTRANSFORM, "rotate(90)");
    EXPECT_TRUE(Geom::are_near(Geom::Affine(Geom::Rotate::from_degrees(90.0)), gr->gradientTransform));
}

TEST_F(SPGradientTest, Write) {
    gr->document = _doc.get();

    gr->setKeyValue(SPAttr::GRADIENTTRANSFORM, "matrix(0, 1, -1, 0, 0, 0)");
    Document *xml_doc = _doc->getReprDoc();

    ASSERT_TRUE(xml_doc != nullptr);

    Node *repr = xml_doc->createElement("svg:radialGradient");
    gr->updateRepr(xml_doc, repr, SP_OBJECT_WRITE_ALL);

    gchar const *tr = repr->attribute("gradientTransform");
    Geom::Affine svd;
    bool const valid = sp_svg_transform_read(tr, &svd);

    EXPECT_TRUE(valid);
    EXPECT_TRUE(Geom::are_near(Geom::Affine(Geom::Rotate::from_degrees(90.0)), svd));
}

TEST_F(SPGradientTest, GetG2dGetGs2dSetGs2) {
    gr->document = _doc.get();

    Geom::Affine grXform(2, 1,
                         1, 3,
                         4, 6);
    gr->gradientTransform = grXform;

    Geom::Rect unit_rect(Geom::Point(0, 0), Geom::Point(1, 1));
    {
        Geom::Affine g2d(gr->get_g2d_matrix(Geom::identity(), unit_rect));
        Geom::Affine gs2d(gr->get_gs2d_matrix(Geom::identity(), unit_rect));
        EXPECT_TRUE(Geom::are_near(Geom::identity(), g2d));
        EXPECT_TRUE(Geom::are_near(gs2d, gr->gradientTransform * g2d, 1e-12));

        gr->set_gs2d_matrix(Geom::identity(), unit_rect, gs2d);
        EXPECT_TRUE(Geom::are_near(gr->gradientTransform, grXform, 1e-12));
    }

    gr->gradientTransform = grXform;
    Geom::Affine funny(2, 3,
                       4, 5,
                       6, 7);
    {
        Geom::Affine g2d(gr->get_g2d_matrix(funny, unit_rect));
        Geom::Affine gs2d(gr->get_gs2d_matrix(funny, unit_rect));
        EXPECT_TRUE(Geom::are_near(funny, g2d));
        EXPECT_TRUE(Geom::are_near(gs2d, gr->gradientTransform * g2d, 1e-12));

        gr->set_gs2d_matrix(funny, unit_rect, gs2d);
        EXPECT_TRUE(Geom::are_near(gr->gradientTransform, grXform, 1e-12));
    }

    gr->gradientTransform = grXform;
    Geom::Rect larger_rect(Geom::Point(5, 6), Geom::Point(8, 10));
    {
        Geom::Affine g2d(gr->get_g2d_matrix(funny, larger_rect));
        Geom::Affine gs2d(gr->get_gs2d_matrix(funny, larger_rect));
        EXPECT_TRUE(Geom::are_near(Geom::Affine(3, 0,
                                                0, 4,
                                                5, 6) * funny, g2d ));
        EXPECT_TRUE(Geom::are_near(gs2d, gr->gradientTransform * g2d, 1e-12));

        gr->set_gs2d_matrix(funny, larger_rect, gs2d);
        EXPECT_TRUE(Geom::are_near(gr->gradientTransform, grXform, 1e-12));

        gr->setKeyValue( SPAttr::GRADIENTUNITS, "userSpaceOnUse");
        Geom::Affine user_g2d(gr->get_g2d_matrix(funny, larger_rect));
        Geom::Affine user_gs2d(gr->get_gs2d_matrix(funny, larger_rect));
        EXPECT_TRUE(Geom::are_near(funny, user_g2d));
        EXPECT_TRUE(Geom::are_near(user_gs2d, gr->gradientTransform * user_g2d, 1e-12));
    }
}

class MeshObjectTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        Application::create(false);
        auto prefs = Preferences::get();
        rows = prefs->getInt("/tools/mesh/mesh_rows", 1);
        columns = prefs->getInt("/tools/mesh/mesh_cols", 1);
        geometry = prefs->getInt("/tools/mesh/mesh_geometry", 0);
        prefs->setInt("/tools/mesh/mesh_rows", 2);
        prefs->setInt("/tools/mesh/mesh_cols", 2);
        prefs->setInt("/tools/mesh/mesh_geometry", 0);
        constexpr std::string_view svg = R"svg(
            <svg xmlns="http://www.w3.org/2000/svg"
                 xmlns:proof="urn:x-proof:document:1"
                 xmlns:xlink="http://www.w3.org/1999/xlink"
                 xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
                 xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
                 width="400" height="300" viewBox="0 0 400 300">
              <defs><meshgradient id="mesh"/>
                <meshgradient id="inherited" xlink:href="#mesh" gradientUnits="userSpaceOnUse"
                              gradientTransform="translate(300,0)"/>
              </defs>
              <rect id="shape" x="20" y="40" width="120" height="90" fill="#cc2244"/>
              <path id="ordinary" d="M20,40 H140 V130 H20 Z" fill="url(#mesh)"/>
              <path id="inherited-shape" proof:mesh-object="true"
                    d="M320,40 H440 V130 H320 Z" fill="url(#inherited)"/>
              <path id="stroke" proof:mesh-object="true" d="M20,40 H140 V130 H20 Z"
                    fill="none" stroke="url(#mesh)"/>
              <path id="triangle" d="M200,50 L280,110 L180,140 Z" fill="#cc2244"/>
              <rect id="rounded" x="190" y="170" width="130" height="85" rx="20" fill="#cc2244"/>
              <path id="star" sodipodi:type="star" sodipodi:sides="5"
                    sodipodi:cx="220" sodipodi:cy="160" sodipodi:r1="60" sodipodi:r2="27"
                    sodipodi:arg1="0" sodipodi:arg2="0.628318530718"
                    inkscape:flatsided="false" inkscape:rounded="0" inkscape:randomized="0"
                    fill="#cc2244"/>
            </svg>)svg";
        doc = SPDocument::createNewDocFromMem({svg.data(), svg.size()}, "");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        mesh = cast<SPMeshGradient>(doc->getObjectById("mesh"));
        auto shape = cast<SPItem>(doc->getObjectById("shape"));
        ASSERT_TRUE(mesh);
        mesh->array.create(mesh, shape, shape->geometricBounds());
        sp_style_set_property_url(shape, "fill", mesh, false);
        path = MeshObject::create(shape, mesh);
        ASSERT_TRUE(path);
        doc->ensureUpToDate();
        DocumentUndo::done(doc.get(), RC_("Undo", "Create mesh object"), "");
    }

    void TearDown() override
    {
        auto prefs = Preferences::get();
        prefs->setInt("/tools/mesh/mesh_rows", rows);
        prefs->setInt("/tools/mesh/mesh_cols", columns);
        prefs->setInt("/tools/mesh/mesh_geometry", geometry);
    }

    std::string outline() const { return path->getRepr()->attribute("d"); }
    SPPath *make(char const *id)
    {
        auto repr = doc->getReprDoc()->createElement("svg:meshgradient");
        doc->getDefs()->getRepr()->appendChild(repr);
        auto gradient = cast<SPMeshGradient>(doc->getObjectByRepr(repr));
        auto item = cast<SPItem>(doc->getObjectById(id));
        gradient->array.create(gradient, item, item->geometricBounds());
        sp_style_set_property_url(item, "fill", gradient, false);
        auto result = MeshObject::create(item, gradient);
        GC::release(repr);
        return result;
    }
    std::unique_ptr<SPDocument> doc;
    SPMeshGradient *mesh = nullptr;
    SPPath *path = nullptr;
    int rows = 1, columns = 1, geometry = 0;
};

TEST_F(MeshObjectTest, BoundaryMoveUpdatesOutlineInTheSameUndoStep)
{
    auto original = outline();
    mesh->array.nodes.front().back()->p += Geom::Point(50, -25);
    mesh->array.write(mesh);
    auto moved = outline();
    EXPECT_NE(original, moved);
    auto bounds = path->curve()->boundsExact();
    ASSERT_TRUE(bounds);
    EXPECT_NEAR(bounds->right(), 190, 1e-6);
    EXPECT_NEAR(bounds->top(), 15, 1e-6);
    DocumentUndo::done(doc.get(), RC_("Undo", "Move mesh corner"), "");
    EXPECT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(outline(), original);
    EXPECT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(outline(), moved);
}

TEST_F(MeshObjectTest, ACmykColourInTheDocumentProfileReachesAMeshPoint)
{
    // The owner, 2026-10-26: a mesh point picked with the Mesh tool "insists it's color X". In a
    // CMYK document a picked colour arrives as "#hex icc-color(profile, ...)", which parsing
    // without the document's profiles dropped.
    auto gradient = cast<SPMeshGradient>(path->style->getFillPaintServer());
    ASSERT_TRUE(gradient);
    gradient->ensureArray(); // as the Mesh tool's handles do
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "stop-color", "#cc007f icc-color(Test-CMYK, 0.17, 1, 0, 0)");
    sp_repr_css_set_property(css, "stop-opacity", "1");
    sp_item_gradient_stop_set_style(path, POINT_MG_CORNER, 0, Inkscape::FOR_FILL, css);
    sp_repr_css_attr_unref(css);
    doc->ensureUpToDate();
    gradient->ensureArray();
    auto color = sp_item_gradient_stop_query_style(path, POINT_MG_CORNER, 0, Inkscape::FOR_FILL);
    EXPECT_EQ(color.getSpace()->getName(), "Test-CMYK");
    EXPECT_EQ(color.toRGBA() >> 8, 0xcc007fu); // no such profile here, so its fallback; it was #cc2244
    ASSERT_FALSE(gradient->array.corners.empty());
    auto stop = gradient->array.corners[0]->stop;
    ASSERT_TRUE(stop);
    EXPECT_NE(std::string(stop->getRepr()->attribute("style")).find("icc-color(Test-CMYK"), std::string::npos);
}

TEST_F(MeshObjectTest, EveryPointColourSetReachesWhatTheCanvasDraws)
{
    // The owner, 2026-10-27, setting mesh point colours: "it DOES set colors. You need to do about
    // 3 other things to the mesh for colors to propagate". The stops changed; what the canvas
    // draws (the gradient's patches) didn't, until some unrelated change came along. The sidebar's
    // paint popover committed with a session counter as the modified tag (1, 2, 3, ...): with
    // modified-state bits in it, the document's notification was refused and nothing redrew.
    auto gradient = cast<SPMeshGradient>(path->style->getFillPaintServer());
    ASSERT_TRUE(gradient);
    gradient->getGradientMesh(); // drawn once, as the canvas does
    auto drawn = [&](std::uint32_t rgb) {
        for (auto const &row : gradient->getGradientMesh()->patches) {
            for (auto const &patch : row) {
                for (auto const &color : patch.color) {
                    if (color && color->toRGBA() >> 8 == rgb) return true;
                }
            }
        }
        return false;
    };
    for (auto [point, color, rgb, tag] : {std::tuple{0u, "#00ff00", 0x00ff00u, 0u}, {1u, "#0000ff", 0x0000ffu, 1u},
                                          {4u, "#ff0000", 0xff0000u, 2u}, {8u, "#ffff00", 0xffff00u, 3u}}) {
        gradient->ensureArray(); // as the Mesh tool's handles do
        auto css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, "stop-color", color);
        sp_repr_css_set_property(css, "stop-opacity", "1");
        sp_item_gradient_stop_set_style(path, POINT_MG_CORNER, point, Inkscape::FOR_FILL, css);
        sp_repr_css_attr_unref(css);
        DocumentUndo::maybeDone(doc.get(), "fill:flatcolor", RC_("Undo", "Set fill color"), "", tag);
        EXPECT_TRUE(drawn(rgb)) << "point " << point << " " << color << " tag " << tag;
    }
}

TEST_F(MeshObjectTest, ChoosingMeshKeepsTheObjectsOwnMesh)
{
    // The owner, 2026-10-27: with a point picked, choosing Mesh in a paint panel "resets the entire
    // mesh to a standard mesh". The panels showed the point's colour, so Mesh was a mode switch,
    // which names no particular mesh.
    auto gradient = cast<SPMeshGradient>(path->style->getFillPaintServer());
    ASSERT_TRUE(gradient);
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "stop-color", "#00ff00");
    sp_repr_css_set_property(css, "stop-opacity", "1");
    gradient->ensureArray();
    sp_item_gradient_stop_set_style(path, POINT_MG_CORNER, 0, Inkscape::FOR_FILL, css);
    sp_repr_css_attr_unref(css);
    doc->ensureUpToDate();
    sp_item_apply_mesh(path, nullptr, doc.get(), FILL);
    doc->ensureUpToDate();
    EXPECT_EQ(path->style->getFillPaintServer(), gradient);
    auto color = sp_item_gradient_stop_query_style(path, POINT_MG_CORNER, 0, Inkscape::FOR_FILL);
    EXPECT_EQ(color.toRGBA() >> 8, 0x00ff00u);
    // Picking its own mesh in the list changes nothing either.
    sp_item_apply_mesh(path, gradient, doc.get(), FILL);
    doc->ensureUpToDate();
    EXPECT_EQ(path->style->getFillPaintServer(), gradient);
    // An object without a mesh still gets a new one.
    auto shape = cast<SPItem>(doc->getObjectById("triangle"));
    sp_item_apply_mesh(shape, nullptr, doc.get(), FILL);
    doc->ensureUpToDate();
    EXPECT_TRUE(is<SPMeshGradient>(shape->style->getFillPaintServer()));
}

TEST_F(MeshObjectTest, APickedMeshIsAppliedToAnObjectWithoutOne)
{
    // The owner, 2026-10-27: a new rectangle, "select that mesh in the Meshes - it creates a
    // standard mesh ... every time it's a new standard mesh". A first mesh was always a default.
    auto gradient = cast<SPMeshGradient>(path->style->getFillPaintServer());
    ASSERT_TRUE(gradient);
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "stop-color", "#00ff00");
    sp_repr_css_set_property(css, "stop-opacity", "1");
    gradient->ensureArray();
    sp_item_gradient_stop_set_style(path, POINT_MG_CORNER, 0, Inkscape::FOR_FILL, css);
    sp_repr_css_attr_unref(css);
    doc->ensureUpToDate();
    auto shape = cast<SPItem>(doc->getObjectById("triangle"));
    sp_item_apply_mesh(shape, gradient, doc.get(), FILL);
    doc->ensureUpToDate();
    auto applied = cast<SPMeshGradient>(shape->style->getFillPaintServer());
    ASSERT_TRUE(applied);
    EXPECT_NE(applied, gradient); // its own copy, fitted to the shape
    applied->ensureArray();
    ASSERT_FALSE(applied->array.corners.empty());
    EXPECT_EQ(applied->array.corners[0]->color->toRGBA() >> 8, 0x00ff00u);
    auto count = doc->getResourceList("gradient").size();
    sp_item_apply_mesh(shape, applied, doc.get(), FILL); // picked again: no new mesh
    doc->ensureUpToDate();
    EXPECT_EQ(shape->style->getFillPaintServer(), applied);
    EXPECT_EQ(doc->getResourceList("gradient").size(), count);
}

TEST_F(MeshObjectTest, FittingAReferencedMeshKeepsTheOriginalRowsAndDropsTheLink)
{
    auto source = cast<SPMeshGradient>(doc->getObjectById("inherited"));
    auto target = cast<SPItem>(doc->getObjectById("triangle"));
    ASSERT_TRUE(source && target);
    source->setAttribute("x", "20");
    source->setAttribute("y", "40");
    source->setAttribute("gradientTransform", "matrix(0 1 -1 0 280 20)");
    doc->ensureUpToDate();
    source->ensureArray(); // Thumbnails and the canvas may have read the shared rows already.
    auto const row = mesh->getRepr()->firstChild();
    ASSERT_TRUE(row);
    auto const patch = row->firstChild();
    ASSERT_TRUE(patch);
    auto const corner = patch->firstChild();
    ASSERT_TRUE(corner);
    auto const original = outline();
    sp_item_apply_mesh(target, source, doc.get(), FILL);
    doc->ensureUpToDate();
    ASSERT_EQ(mesh->getRepr()->firstChild(), row);
    ASSERT_EQ(row->firstChild(), patch);
    EXPECT_EQ(patch->firstChild(), corner);
    EXPECT_EQ(outline(), original);
    EXPECT_STREQ(source->getAttribute("xlink:href"), "#mesh");
    auto applied = cast<SPMeshGradient>(target->style->getFillPaintServer());
    ASSERT_TRUE(applied);
    ASSERT_NE(applied, mesh);
    ASSERT_NE(applied, source);
    EXPECT_FALSE(applied->getAttribute("href"));
    EXPECT_FALSE(applied->getAttribute("xlink:href"));
    ASSERT_TRUE(applied->getRepr()->firstChild());
    applied->ensureArray();
    ASSERT_EQ(applied->array.patch_rows(), 2u);
    EXPECT_EQ(applied->array.patch_columns(), 2u);
    EXPECT_EQ(applied->getUnits(), SP_GRADIENT_UNITS_USERSPACEONUSE);
    auto const fitted = (applied->array.outline_path() * applied->gradientTransform).boundsExact();
    ASSERT_TRUE(fitted);
    auto const box = target->geometricBounds();
    ASSERT_TRUE(box);
    EXPECT_TRUE(Geom::are_near(box->min(), fitted->min(), 1e-4));
    EXPECT_TRUE(Geom::are_near(box->max(), fitted->max(), 1e-4));
    EXPECT_GT(applied->gradientTransform[1], 0);
    EXPECT_LT(applied->gradientTransform[2], 0);
}

TEST_F(MeshObjectTest, BatchFillsAreFittedIndependentlyAcrossUndoAndReload)
{
    auto first = cast<SPItem>(doc->getObjectById("triangle"));
    auto second = cast<SPItem>(doc->getObjectById("rounded"));
    ASSERT_TRUE(first && second);
    auto const count = doc->getResourceList("gradient").size();
    auto const original = outline();
    ASSERT_TRUE(sp_items_copy_mesh_fill({first, second}, mesh));
    DocumentUndo::done(doc.get(), RC_("Undo", "Copy mesh fill"), "");
    auto check = [count](SPDocument &d) {
        d.ensureUpToDate();
        EXPECT_EQ(d.getResourceList("gradient").size(), count + 2);
        auto source = cast<SPMeshGradient>(d.getObjectById("mesh"));
        ASSERT_TRUE(source);
        SPMeshGradient *previous = nullptr;
        for (auto id : {"triangle", "rounded"}) {
            auto item = cast<SPItem>(d.getObjectById(id));
            ASSERT_TRUE(item);
            auto gradient = cast<SPMeshGradient>(item->style->getFillPaintServer());
            ASSERT_TRUE(gradient);
            ASSERT_NE(gradient, previous);
            ASSERT_NE(gradient, source);
            EXPECT_EQ(gradient->getArray(), gradient);
            gradient->ensureArray();
            ASSERT_EQ(gradient->array.patch_rows(), 2u);
            ASSERT_EQ(gradient->array.patch_columns(), 2u);
            auto const box = item->geometricBounds();
            auto const fit = (gradient->array.outline_path() * gradient->gradientTransform).boundsExact();
            ASSERT_TRUE(box && fit);
            EXPECT_TRUE(Geom::are_near(box->min(), fit->min(), 1e-4));
            EXPECT_TRUE(Geom::are_near(box->max(), fit->max(), 1e-4));
            previous = gradient;
        }
    };
    check(*doc);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(doc->getResourceList("gradient").size(), count);
    EXPECT_FALSE(first->style->getFillPaintServer());
    EXPECT_FALSE(second->style->getFillPaintServer());
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(*doc);
    EXPECT_EQ(outline(), original);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(MeshObjectTest, InvalidBatchDoesNotAddDefinitionsOrChangeAnyFill)
{
    auto valid = cast<SPItem>(doc->getObjectById("triangle"));
    auto same = cast<SPItem>(doc->getObjectById("ordinary"));
    ASSERT_TRUE(valid && same);
    auto before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_FALSE(sp_items_copy_mesh_fill({}, mesh));
    for (SPItem *invalid : std::array<SPItem *, 4>{nullptr, path, valid, same}) {
        EXPECT_FALSE(sp_items_copy_mesh_fill({valid, invalid}, mesh));
        EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
    }
    mesh->setAttribute("gradientTransform", "scale(0,1)");
    before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_FALSE(sp_items_copy_mesh_fill({valid}, mesh));
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(MeshObjectTest, MeshStopRulesSurviveNewIdsAndReload)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg">
          <style>
            #point { stop-color:#00aaff; stop-opacity:.375 }
            #fixed { fill:red !important }
          </style>
          <defs><meshgradient id="source" gradientUnits="userSpaceOnUse">
            <meshrow><meshpatch>
              <stop id="point" path="l 40,0"/><stop path="l 0,30"/>
              <stop path="l -40,0"/><stop path="l 0,-30"/>
            </meshpatch></meshrow>
          </meshgradient></defs>
          <rect id="target" width="40" height="30"/>
          <rect id="fixed" x="50" width="20" height="10"/>
        </svg>)svg";
    auto d = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(d);
    d->ensureUpToDate();
    auto source = cast<SPMeshGradient>(d->getObjectById("source"));
    auto target = cast<SPItem>(d->getObjectById("target"));
    auto fixed = cast<SPItem>(d->getObjectById("fixed"));
    ASSERT_TRUE(source && fixed && target);
    auto const before = sp_repr_save_buf(d->getReprDoc());
    EXPECT_FALSE(sp_items_copy_mesh_fill({target, fixed}, source));
    EXPECT_EQ(sp_repr_save_buf(d->getReprDoc()), before);
    ASSERT_TRUE(sp_items_copy_mesh_fill({target}, source));
    auto check = [](SPDocument &doc) {
        doc.ensureUpToDate();
        auto target = cast<SPItem>(doc.getObjectById("target"));
        auto original = cast<SPStop>(doc.getObjectById("point"));
        ASSERT_TRUE(target && original);
        auto applied = cast<SPMeshGradient>(target->style->getFillPaintServer());
        ASSERT_TRUE(applied);
        applied->ensureArray();
        ASSERT_FALSE(applied->array.corners.empty());
        auto copied = applied->array.corners.front()->stop;
        ASSERT_TRUE(copied);
        EXPECT_NE(copied, original);
        EXPECT_EQ(copied->getColor().toRGBA() >> 8, 0x00aaffu);
        EXPECT_NEAR(copied->getColor().getOpacity(), .375, 1e-5);
        EXPECT_TRUE(applied->gradientTransform.isIdentity());
    };
    check(*d);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(d->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(MeshObjectTest, MeshCurrentColorTracksLiveOverrides)
{
    mesh->ensureArray();
    ASSERT_FALSE(mesh->array.corners.empty());
    auto stop = mesh->array.corners.front()->stop;
    auto linked = cast<SPMeshGradient>(doc->getObjectById("inherited"));
    ASSERT_TRUE(stop && stop->parent && stop->parent->parent && linked);
    auto patch = stop->parent;
    auto row = patch->parent;
    stop->setAttribute("style", "stop-color:currentColor;stop-opacity:0.5");
    auto expect_color = [&](unsigned rgb) {
        doc->ensureUpToDate();
        EXPECT_EQ(stop->getColor().toRGBA() >> 8, rgb);
        for (auto paint : {mesh, linked}) {
            auto drawn = paint->getGradientMesh();
            ASSERT_TRUE(drawn && !drawn->patches.empty() && !drawn->patches.front().empty());
            auto const &color = drawn->patches.front().front().color[0];
            ASSERT_TRUE(color);
            EXPECT_EQ(color->toRGBA() >> 8, rgb);
            EXPECT_NEAR(color->getOpacity(), .5, 1e-5);
        }
    };
    mesh->setAttribute("style", "color:#cc2200");
    expect_color(0xcc2200);
    row->setAttribute("color", "#0088dd");
    expect_color(0x0088dd);
    patch->setAttribute("style", "color:#22aa66");
    expect_color(0x22aa66);
    stop->setAttribute("color", "#bb7711");
    expect_color(0xbb7711);
    mesh->setAttribute("style", "color:#8811dd");
    expect_color(0xbb7711);
    stop->removeAttribute("color");
    expect_color(0x22aa66);
    patch->removeAttribute("style");
    expect_color(0x0088dd);
    DocumentUndo::done(doc.get(), RC_("Undo", "Set mesh colours"), "");
    row->removeAttribute("color");
    DocumentUndo::done(doc.get(), RC_("Undo", "Use the gradient colour"), "");
    expect_color(0x8811dd);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    expect_color(0x0088dd);
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    expect_color(0x8811dd);
}

TEST_F(MeshObjectTest, CopiedRowsKeepInheritedCurrentColorAfterReload)
{
    // A referenced mesh may have a different colour from the owner of
    // the rows. Each copy must use the stop's actual inherited paint.
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">
          <defs>
            <meshgradient id="rows" color="#00aaff" gradientUnits="userSpaceOnUse">
              <meshrow><meshpatch>
                <stop id="point" path="l 40,0" style="stop-color:currentColor;stop-opacity:0.375"/>
                <stop path="l 0,30"/><stop path="l -40,0"/><stop path="l 0,-30"/>
              </meshpatch></meshrow>
            </meshgradient>
            <meshgradient id="view" color="#aa0000" xlink:href="#rows" gradientUnits="userSpaceOnUse"/>
          </defs>
          <rect id="small" width="40" height="30"/>
          <rect id="wide" x="50" width="120" height="20"/>
        </svg>)svg";
    auto d = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(d);
    d->ensureUpToDate();
    auto view = cast<SPMeshGradient>(d->getObjectById("view"));
    auto point = cast<SPStop>(d->getObjectById("point"));
    auto small = cast<SPItem>(d->getObjectById("small"));
    auto wide = cast<SPItem>(d->getObjectById("wide"));
    ASSERT_TRUE(view && point && small && wide);
    ASSERT_EQ(point->getColor().toRGBA() >> 8, 0x00aaffu);
    ASSERT_TRUE(sp_items_copy_mesh_fill({small, wide}, view));

    auto check = [](SPDocument &doc) {
        doc.ensureUpToDate();
        auto previous = cast<SPStop>(doc.getObjectById("point"));
        ASSERT_TRUE(previous);
        for (auto id : {"small", "wide"}) {
            SCOPED_TRACE(id);
            auto target = cast<SPItem>(doc.getObjectById(id));
            ASSERT_TRUE(target);
            auto applied = cast<SPMeshGradient>(target->style->getFillPaintServer());
            ASSERT_TRUE(applied);
            EXPECT_EQ(applied->getArray(), applied);
            applied->ensureArray();
            ASSERT_FALSE(applied->array.corners.empty());
            auto copied = applied->array.corners.front()->stop;
            ASSERT_TRUE(copied);
            EXPECT_NE(copied, previous);
            EXPECT_EQ(copied->getColor().toRGBA() >> 8, 0x00aaffu);
            EXPECT_NEAR(copied->getColor().getOpacity(), .375, 1e-5);
            previous = copied;
        }
    };
    check(*d);
    point->setAttribute("style", "stop-color:#ff9900;stop-opacity:1");
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(d->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(MeshObjectTest, MeshImportantTargetsKeepTheirOriginalPaintOnRefusal)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg">
          <style>#fixed { fill:green !important; stroke:black !important }</style>
          <defs><meshgradient id="source" gradientUnits="userSpaceOnUse">
            <meshrow><meshpatch>
              <stop path="l 40,0"/><stop path="l 0,30"/>
              <stop path="l -40,0"/><stop path="l"/>
            </meshpatch></meshrow>
          </meshgradient></defs>
          <rect id="first" width="40" height="30"/>
          <rect id="fixed" x="50" width="20" height="10"
                style="fill:red !important;stroke:blue !important;fill-opacity:.5"/>
        </svg>)svg";
    auto d = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(d);
    d->ensureUpToDate();
    auto source = cast<SPMeshGradient>(d->getObjectById("source"));
    auto first = cast<SPItem>(d->getObjectById("first"));
    auto fixed = cast<SPItem>(d->getObjectById("fixed"));
    ASSERT_TRUE(source && first && fixed);
    ASSERT_TRUE(fixed->style->fill.important && fixed->style->stroke.important);
    ASSERT_EQ(fixed->style->fill.style_src, SPStyleSrc::STYLE_PROP);
    ASSERT_EQ(fixed->style->stroke.style_src, SPStyleSrc::STYLE_PROP);
    auto const before = sp_repr_save_buf(d->getReprDoc());
    EXPECT_FALSE(sp_items_copy_mesh_fill({first, fixed}, source));
    d->ensureUpToDate();
    EXPECT_EQ(sp_repr_save_buf(d->getReprDoc()), before);
    // The list can replace a mesh deliberately, but must not expose the
    // competing stylesheet rule on either paint when a copy cannot apply.
    for (auto kind : {FILL, STROKE}) {
        EXPECT_FALSE(sp_item_apply_mesh(fixed, source, d.get(), kind));
        EXPECT_FALSE(sp_item_apply_mesh(fixed, nullptr, d.get(), kind));
        d->ensureUpToDate();
        EXPECT_EQ(sp_repr_save_buf(d->getReprDoc()), before);
    }
}

TEST_F(MeshObjectTest, MeshImportantCornerRuleSurvivesNewIdsOrCopyIsRefused)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg">
          <style>
            stop { stop-color:#008800 !important; stop-opacity:.75 !important }
            #point { stop-color:#aa0044 !important; stop-opacity:.25 !important }
          </style>
          <defs><meshgradient id="source" gradientUnits="userSpaceOnUse">
            <meshrow><meshpatch>
              <stop id="point" path="l 40,0"/><stop path="l 0,30"/>
              <stop path="l -40,0"/><stop path="l"/>
            </meshpatch></meshrow>
          </meshgradient></defs>
          <rect id="target" width="40" height="30"/>
        </svg>)svg";
    for (bool const batch : {true, false}) {
        SCOPED_TRACE(batch);
        auto d = SPDocument::createNewDocFromMem(svg);
        ASSERT_TRUE(d);
        d->ensureUpToDate();
        auto source = cast<SPMeshGradient>(d->getObjectById("source"));
        auto target = cast<SPItem>(d->getObjectById("target"));
        auto point = cast<SPStop>(d->getObjectById("point"));
        ASSERT_TRUE(source && target && point);
        auto const expected = point->getColor();
        ASSERT_EQ(expected.toRGBA() >> 8, 0xaa0044u);
        ASSERT_NEAR(expected.getOpacity(), .25, 1e-5);
        auto const before = sp_repr_save_buf(d->getReprDoc());
        bool success = false;
        if (batch) {
            success = sp_items_copy_mesh_fill({target}, source);
        } else {
            sp_item_apply_mesh(target, source, d.get(), FILL);
        }
        d->ensureUpToDate();
        auto copied = cast<SPMeshGradient>(target->style->getFillPaintServer());
        if (batch) EXPECT_EQ(success, copied != nullptr);
        if (!copied) {
            EXPECT_EQ(sp_repr_save_buf(d->getReprDoc()), before);
            continue;
        }
        ASSERT_NE(copied, source);
        copied->ensureArray();
        ASSERT_FALSE(copied->array.corners.empty());
        auto corner = copied->array.corners.front()->stop;
        ASSERT_TRUE(corner);
        EXPECT_NE(corner, point);
        EXPECT_EQ(corner->getColor().toRGBA(), expected.toRGBA());
        EXPECT_DOUBLE_EQ(corner->getColor().getOpacity(), expected.getOpacity());
    }
}

TEST_F(MeshObjectTest, IncompleteRowsAndInvalidSidesCannotPopulateOrCopyAMesh)
{
    std::string const first = R"(<meshpatch><stop path="l 10,0"/><stop path="l 0,10"/>
                                 <stop path="l -10,0"/><stop path="l"/></meshpatch>)";
    std::string const right = R"(<meshpatch><stop path="l 10,0"/><stop path="l 0,10"/>
                                 <stop path="l"/></meshpatch>)";
    std::string const below = R"(<meshpatch><stop path="l 0,10"/><stop path="l -10,0"/>
                                 <stop path="l"/></meshpatch>)";
    std::string const last = R"(<meshpatch><stop path="l 0,10"/><stop path="l"/></meshpatch>)";
    auto row = [](std::string const &s) { return "<meshrow>" + s + "</meshrow>"; };
    auto broken = [&](std::string const &s) {
        SCOPED_TRACE(s);
        auto svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg"><defs>
            <meshgradient type="bicubic" id="bad">)svg" + s + R"svg(</meshgradient></defs>
            <rect id="dest" width="20" height="30"/></svg>)svg";
        auto d = SPDocument::createNewDocFromMem(svg);
        ASSERT_TRUE(d);
        d->ensureUpToDate();
        auto source = cast<SPMeshGradient>(d->getObjectById("bad"));
        auto target = cast<SPItem>(d->getObjectById("dest"));
        ASSERT_TRUE(source && target);
        auto const xml = sp_repr_save_buf(d->getReprDoc());
        source->ensureArray();
        EXPECT_TRUE(source->array.nodes.empty());
        EXPECT_TRUE(source->array.corners.empty());
        EXPECT_TRUE(source->getGradientPatches().empty());
        EXPECT_FALSE(sp_items_copy_mesh_fill({target}, source));
        EXPECT_EQ(sp_repr_save_buf(d->getReprDoc()), xml);
    };
    broken("");
    broken(row("") + row(below));
    broken(row(first + right) + row(below));
    broken(row(first) + row(below + last));
    broken(row(right));
    for (auto side : {"", "l 1", "C 1,2 3,4", "l 0x10 0", "c 0,0 3,4 nan,0", "l 1e500,0"}) {
        auto patch = first;
        patch.replace(patch.find("l 10,0"), 6, side);
        broken(row(patch));
    }
}

TEST_F(MeshObjectTest, ClearedPathsAndTensorsInvalidateAndRecoverTheMesh)
{
    auto gradient = cast<SPMeshGradient>(doc->getObjectById("inherited"));
    auto target = cast<SPItem>(doc->getObjectById("triangle"));
    ASSERT_TRUE(gradient && target);
    auto const row = mesh->getRepr()->firstChild();
    ASSERT_TRUE(row && row->firstChild());
    auto const patch = row->firstChild();
    auto const stop = patch->firstChild();
    ASSERT_TRUE(stop && stop->attribute("path"));
    auto const original = std::string(stop->attribute("path"));
    patch->setAttribute("tensor", "1,2 3,4 5,6 7,8");
    doc->ensureUpToDate();
    mesh->ensureArray();
    gradient->ensureArray();
    ASSERT_EQ(mesh->array.patch_rows(), 2u);
    EXPECT_TRUE(mesh->array.nodes[1][1]->set);
    patch->removeAttribute("tensor");
    doc->ensureUpToDate();
    mesh->ensureArray();
    ASSERT_EQ(mesh->array.patch_rows(), 2u);
    EXPECT_FALSE(mesh->array.nodes[1][1]->set);
    stop->removeAttribute("path");
    doc->ensureUpToDate();
    mesh->ensureArray();
    EXPECT_TRUE(mesh->array.nodes.empty());
    EXPECT_TRUE(mesh->array.corners.empty());
    EXPECT_TRUE(mesh->array.handles.empty());
    EXPECT_TRUE(mesh->array.tensors.empty());
    EXPECT_FALSE(sp_items_copy_mesh_fill({target}, gradient));
    stop->setAttribute("path", original.c_str());
    doc->ensureUpToDate();
    gradient->ensureArray();
    EXPECT_EQ(gradient->array.patch_rows(), 2u);
    EXPECT_TRUE(sp_items_copy_mesh_fill({target}, gradient));
}

TEST_F(MeshObjectTest, MeshChainFollowsEditsThroughAnUnusedIntermediate)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">
          <defs>
            <meshgradient id="source" gradientUnits="userSpaceOnUse">
              <meshrow><meshpatch>
                <stop id="side" path="l 40,0"/><stop path="l 0,30"/>
                <stop path="L 0,30"/><stop path="l"/>
              </meshpatch></meshrow>
            </meshgradient>
            <meshgradient id="middle" xlink:href="#source"/>
            <meshgradient id="paint" xlink:href="#middle"/>
          </defs>
          <rect width="100" height="30" fill="url(#paint)"/>
        </svg>)svg";
    auto d = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(d);
    d->ensureUpToDate();
    auto paint = cast<SPMeshGradient>(d->getObjectById("paint"));
    auto side = cast<SPStop>(d->getObjectById("side"));
    ASSERT_TRUE(paint && side);
    auto check = [&](double width) {
        d->ensureUpToDate();
        auto const &patches = paint->getGradientMesh()->patches;
        ASSERT_EQ(patches.size(), 1u);
        ASSERT_EQ(patches.front().size(), 1u);
        EXPECT_DOUBLE_EQ(patches.front().front().points[1][0].x(), width);
    };
    check(40);
    // Only the last reference is painted. Never warm the intermediate
    // cache between edits, even if it was built when loading the file.
    side->setAttribute("path", "l 50,0");
    check(50);
    side->setAttribute("path", "l 60,0");
    check(60);
    side->removeAttribute("path");
    d->ensureUpToDate();
    EXPECT_TRUE(paint->getGradientMesh()->patches.empty());
    side->setAttribute("path", "l 70,0");
    check(70);
}

TEST_F(MeshObjectTest, MeshRowRemovalRevalidatesCachedPatches)
{
    ASSERT_EQ(mesh->getGradientMesh()->patches.size(), 2u);
    auto const rows = mesh->getRepr();
    auto const row = rows->firstChild();
    ASSERT_TRUE(row && row->next());
    rows->removeChild(row->next());
    doc->ensureUpToDate();
    EXPECT_EQ(mesh->getGradientMesh()->patches.size(), 1u);
    EXPECT_EQ(mesh->array.corners.size(), 6u);
    rows->removeChild(row);
    doc->ensureUpToDate();
    EXPECT_TRUE(mesh->getGradientMesh()->patches.empty());
    EXPECT_TRUE(mesh->array.corners.empty());
}

TEST_F(MeshObjectTest, MeshRowRemovalIncludesStopsAndPatches)
{
    auto const row = mesh->getRepr()->firstChild();
    ASSERT_TRUE(row && row->firstChild());
    for (auto node : {row->firstChild(), row}) {
        ASSERT_EQ(mesh->getGradientMesh()->patches.size(), 2u);
        auto child = node->firstChild();
        ASSERT_TRUE(child);
        while (child->next()) child = child->next();
        auto const copy = child->duplicate(doc->getReprDoc());
        node->removeChild(child);
        doc->ensureUpToDate();
        EXPECT_TRUE(mesh->getGradientMesh()->patches.empty());
        EXPECT_TRUE(mesh->array.corners.empty());
        node->appendChild(copy);
        GC::release(copy);
        doc->ensureUpToDate();
        ASSERT_EQ(mesh->getGradientMesh()->patches.size(), 2u);
        EXPECT_EQ(mesh->array.corners.size(), 9u);
    }
}

TEST_F(MeshObjectTest, ClosedSidesCanOmitTheirLastPoint)
{
    for (auto closing : {"l", " L ", "C 1,6 1,3", " c 1,-4 1,-7"}) {
        SCOPED_TRACE(closing);
        auto svg = std::string(R"svg(<svg xmlns="http://www.w3.org/2000/svg">
            <defs><meshgradient id="grid"><meshrow><meshpatch>
            <stop path="  l 10,0"/><stop path="l 0,10"/>
            <stop path="l -10,0"/><stop path=")svg") + closing + R"svg("/>
            </meshpatch></meshrow></meshgradient></defs></svg>)svg";
        auto d = SPDocument::createNewDocFromMem(svg);
        ASSERT_TRUE(d);
        auto grid = cast<SPMeshGradient>(d->getObjectById("grid"));
        ASSERT_TRUE(grid);
        grid->ensureArray();
        ASSERT_EQ(grid->array.patch_rows(), 1u);
        EXPECT_EQ(grid->array.corners.size(), 4u);
    }
}

TEST_F(MeshObjectTest, AMeshEditRepairsAnOutlineRoundedOrMovedAwayFromItsMesh)
{
    // Saved 2026-10-18 before Direct Selection left mesh objects alone: Live
    // Corners rounded the outline, then its anchors moved; the mesh stayed.
    auto original = outline();
    EXPECT_TRUE(MeshObject::is_mesh_object(path));
    EXPECT_FALSE(MeshObject::is_mesh_object(doc->getObjectById("ordinary")));
    path->setAttribute("d", "M 30,50 C 40,30 120,30 130,50 V 120 H 30 Z");
    path->setAttribute("inkscape:live-corners", "1|M20,40 H140 V130 H20 Z|0,0,10,0,0;|1,0,0,1,0,0");
    path->setAttribute("sodipodi:nodetypes", "sssss");
    doc->ensureUpToDate();
    DocumentUndo::done(doc.get(), RC_("Undo", "Rounded by Direct Selection"), "");
    mesh->array.nodes.front().back()->p += Geom::Point(50, -25);
    mesh->array.write(mesh);
    EXPECT_NE(outline(), original);
    EXPECT_FALSE(path->getRepr()->attribute("inkscape:live-corners"));
    EXPECT_FALSE(path->getRepr()->attribute("sodipodi:nodetypes"));
    auto bounds = path->curve()->boundsExact();
    ASSERT_TRUE(bounds);
    EXPECT_NEAR(bounds->left(), 20, 1e-6);
    EXPECT_NEAR(bounds->right(), 190, 1e-6);
    DocumentUndo::done(doc.get(), RC_("Undo", "Move mesh corner"), "");
    EXPECT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_TRUE(path->getRepr()->attribute("inkscape:live-corners"));
    EXPECT_STREQ(path->getRepr()->attribute("sodipodi:nodetypes"), "sssss");
}

TEST_F(MeshObjectTest, InnerGeometryAndColourDoNotRewriteTheBoundary)
{
    auto original = outline();
    mesh->array.nodes[3][3]->p += Geom::Point(11, 17);
    mesh->array.nodes[3][4]->p += Geom::Point(3, 8);
    mesh->array.nodes[3][3]->color = Colors::Color(0x00ff00ff);
    mesh->array.write(mesh);
    EXPECT_EQ(outline(), original);
}

TEST_F(MeshObjectTest, LegacyFillAndStrokeRemainClippedByTheirOwnPaths)
{
    auto ordinary = doc->getObjectById("ordinary")->getRepr();
    auto stroke = doc->getObjectById("stroke")->getRepr();
    std::string old_fill = ordinary->attribute("d");
    std::string old_stroke = stroke->attribute("d");
    mesh->array.nodes.front().back()->p += Geom::Point(50, -25);
    mesh->array.write(mesh);
    EXPECT_EQ(old_fill, ordinary->attribute("d"));
    EXPECT_EQ(old_stroke, stroke->attribute("d"));
}

TEST_F(MeshObjectTest, BoundaryHandleAndSubdivisionKeepTheirExactCurves)
{
    mesh->array.nodes[0][1]->p += Geom::Point(0, -45);
    mesh->array.write(mesh);
    auto curved = path->curve()->boundsExact();
    ASSERT_TRUE(curved);
    EXPECT_LT(curved->top(), 40);
    mesh->array.split_row(0, 0.5);
    mesh->array.split_column(0, 0.5);
    mesh->array.write(mesh);
    auto split = path->curve()->boundsExact();
    ASSERT_TRUE(split);
    EXPECT_NEAR(split->top(), curved->top(), 1e-6);
    EXPECT_NEAR(split->right(), curved->right(), 1e-6);
}

TEST_F(MeshObjectTest, PreviewDoesNotWriteXmlAndCommitWritesThePreview)
{
    auto original = outline();
    mesh->array.nodes.front().back()->p += Geom::Point(50, -25);
    EXPECT_TRUE(MeshObject::sync(path, mesh, false));
    EXPECT_EQ(outline(), original);
    EXPECT_NEAR(path->curve()->boundsExact()->right(), 190, 1e-6);
    mesh->array.write(mesh);
    EXPECT_NE(outline(), original);
    EXPECT_EQ(outline(), sp_svg_write_path(*path->curve()));
}

TEST_F(MeshObjectTest, GradientTransformIsAppliedInItemCoordinates)
{
    path->setAttribute("transform", "translate(30,40)");
    mesh->getRepr()->setAttribute("gradientTransform", "matrix(2,0,0,3,5,7)");
    mesh->array.write(mesh);
    auto bounds = path->curve()->boundsExact();
    ASSERT_TRUE(bounds);
    EXPECT_NEAR(bounds->left(), 45, 1e-6);
    EXPECT_NEAR(bounds->top(), 127, 1e-6);
    EXPECT_NEAR(bounds->right(), 285, 1e-6);
    EXPECT_STREQ(path->getRepr()->attribute("transform"), "translate(30,40)");
}

TEST_F(MeshObjectTest, StarKeepsItsTenCornersWithoutAStrokedRadialSeam)
{
    auto star = cast<SPStar>(doc->getObjectById("star"));
    ASSERT_TRUE(star);
    auto original = *star->curve();
    auto converted = make("star");
    ASSERT_TRUE(converted);
    ASSERT_EQ(converted->curve()->size(), 1u);
    EXPECT_EQ(converted->curve()->front().size(), 10u);
    auto const &outline = converted->curve()->front();
    for (unsigned i = 0; i < original.front().size(); ++i) {
        EXPECT_TRUE(Geom::are_near(outline[i].initialPoint(), original.front()[i].initialPoint(), 1e-6));
    }
}

TEST_F(MeshObjectTest, GenericTriangleKeepsItsContourInsteadOfItsBox)
{
    auto converted = make("triangle");
    ASSERT_TRUE(converted);
    auto const &outline = converted->curve()->front();
    ASSERT_EQ(outline.size(), 3u);
    EXPECT_TRUE(Geom::are_near(outline[0].initialPoint(), Geom::Point(200, 50)));
    EXPECT_TRUE(Geom::are_near(outline[1].initialPoint(), Geom::Point(280, 110)));
    EXPECT_TRUE(Geom::are_near(outline[2].initialPoint(), Geom::Point(180, 140)));
}

TEST_F(MeshObjectTest, RadialInteriorChangesKeepTheOuterRingBoundary)
{
    auto converted = make("star");
    ASSERT_TRUE(converted);
    EXPECT_STREQ(converted->getRepr()->attribute(MeshObject::BOUNDARY_ATTRIBUTE), "outer-ring");
    std::string original = converted->getRepr()->attribute("d");
    auto gradient = cast<SPMeshGradient>(converted->style->getFillPaintServer());
    ASSERT_TRUE(gradient);
    // The coincident inner ring can separate during interior editing. That
    // must not turn the radial seam or inner handles into the outer contour.
    gradient->array.nodes.back()[1]->p += Geom::Point(4, 7);
    gradient->array.nodes.back()[3]->p += Geom::Point(9, 5);
    gradient->array.write(gradient);
    EXPECT_EQ(original, converted->getRepr()->attribute("d"));

    auto copied = doc->copy();
    copied->ensureUpToDate();
    auto reopened = cast<SPPath>(copied->getObjectById("star"));
    ASSERT_TRUE(reopened);
    EXPECT_STREQ(reopened->getRepr()->attribute(MeshObject::BOUNDARY_ATTRIBUTE), "outer-ring");
    auto reopened_mesh = cast<SPMeshGradient>(reopened->style->getFillPaintServer());
    ASSERT_TRUE(reopened_mesh);
    reopened_mesh->ensureArray();
    reopened_mesh->array.nodes.back()[1]->p += Geom::Point(3, 2);
    reopened_mesh->array.write(reopened_mesh);
    EXPECT_EQ(original, reopened->getRepr()->attribute("d"));
    reopened_mesh->array.nodes.front()[3]->p += Geom::Point(10, -10);
    reopened_mesh->array.write(reopened_mesh);
    EXPECT_NE(original, reopened->getRepr()->attribute("d"));
}

TEST_F(MeshObjectTest, RoundedRectangleKeepsItsCurvedBoundary)
{
    auto converted = make("rounded");
    ASSERT_TRUE(converted);
    auto const &outline = converted->curve()->front();
    EXPECT_GE(outline.size(), 8u);
    bool curved = false;
    for (auto const &segment : outline) {
        if (auto cubic = dynamic_cast<Geom::CubicBezier const *>(&segment)) {
            curved = curved || !Geom::are_near((*cubic)[1], cubic->initialPoint() +
                (cubic->finalPoint() - cubic->initialPoint()) / 3, 1e-6);
        }
    }
    EXPECT_TRUE(curved);
}

TEST_F(MeshObjectTest, SvgCopyRetainsTheMarkerAndRemainsEditable)
{
    auto copied = doc->copy();
    copied->ensureUpToDate();
    auto copy_path = cast<SPPath>(copied->getObjectById("shape"));
    auto copy_mesh = cast<SPMeshGradient>(copied->getObjectById("mesh"));
    ASSERT_TRUE(copy_path);
    ASSERT_TRUE(copy_mesh);
    EXPECT_STREQ(copy_path->getRepr()->attribute(MeshObject::ATTRIBUTE), "true");
    copy_mesh->ensureArray();
    copy_mesh->array.nodes.front().back()->p += Geom::Point(50, -25);
    copy_mesh->array.write(copy_mesh);
    EXPECT_NEAR(copy_path->curve()->boundsExact()->right(), 190, 1e-6);
    EXPECT_NEAR(path->curve()->boundsExact()->right(), 140, 1e-6);
}

TEST_F(MeshObjectTest, ReferencedMeshUsesItsOwnTransformAndFreshSourceGeometry)
{
    auto inherited = cast<SPPath>(doc->getObjectById("inherited-shape"));
    ASSERT_TRUE(inherited);
    mesh->array.nodes.front().back()->p += Geom::Point(50, -25);
    mesh->array.write(mesh);
    EXPECT_NEAR(inherited->curve()->boundsExact()->right(), 490, 1e-6);
    EXPECT_NEAR(inherited->curve()->boundsExact()->top(), 15, 1e-6);
}

// PROOF: a CMYK document's gradients are drawn blended in CMYK, as Illustrator blends them
// (object/gradient-rendering.h).
namespace {

std::unique_ptr<SPDocument> blend_document(char const *mode, char const *stops, char const *extra = "")
{
    auto const svg = std::string(R"S(<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" )S"
                                 R"S(width="100" height="10" proof:color-mode=")S") + mode + R"S(">)S" +
                     R"S(<defs><linearGradient id="g" x1="0" x2="100" y1="0" y2="0" gradientUnits="userSpaceOnUse" )S" +
                     extra + ">" + stops + R"S(</linearGradient></defs>)S" +
                     R"S(<rect width="100" height="10" fill="url(#g)"/></svg>)S";
    auto document = SPDocument::createNewDocFromMem(svg);
    if (document) document->ensureUpToDate();
    return document;
}

SPGradient *blend_gradient(SPDocument &document)
{
    return cast<SPGradient>(document.getObjectById("g"));
}

constexpr auto PROCESS_STOPS = R"S(<stop offset="0" style="stop-color:device-cmyk(1 0 0 0);stop-opacity:1"/>)S"
                               R"S(<stop offset="1" style="stop-color:device-cmyk(0 0 1 0.2);stop-opacity:0.5"/>)S";

} // namespace

class GradientRenderingTest : public DocPerCaseTest {};

TEST_F(GradientRenderingTest, PaintOpacityScalesEachRadialAndLinearStopOnce)
{
    auto document = SPDocument::createNewDocFromMem(std::string(R"S(
      <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">
        <defs>
          <linearGradient id="linear">
            <stop offset="0" stop-color="#336699"/>
            <stop offset="1" stop-color="#996633" stop-opacity=".5"/>
          </linearGradient>
          <radialGradient id="radial" href="#linear" fx=".3" fy=".4"/>
        </defs>
        <g fill-opacity=".5">
          <rect id="both" width="90" height="90" fill="url(#radial)"
                stroke="url(#radial)" stroke-opacity=".25"/>
        </g>
      </svg>)S"));
    ASSERT_TRUE(document);
    document->ensureUpToDate();
    auto const item = document->getObjectById("both");
    ASSERT_TRUE(item && item->style);
    auto const fill = item->style->fill_opacity.as_double();
    auto const stroke = item->style->stroke_opacity.as_double();
    EXPECT_NEAR(fill, .5, 1e-6);
    EXPECT_NEAR(stroke, .25, 1e-6);
    std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1), cairo_surface_destroy);
    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> context(cairo_create(surface.get()), cairo_destroy);
    for (auto id : {"radial", "linear"}) {
        SCOPED_TRACE(id);
        auto const gradient = cast<SPGradient>(document->getObjectById(id));
        ASSERT_TRUE(gradient);
        auto server = create_drawing_paintserver(gradient);
        ASSERT_TRUE(server);
        for (double amount : {0., stroke, fill, 1.}) {
            SCOPED_TRACE(amount);
            std::unique_ptr<cairo_pattern_t, decltype(&cairo_pattern_destroy)> pattern(
                server->create_pattern(context.get(), Geom::Rect(0, 0, 90, 90), amount), cairo_pattern_destroy);
            ASSERT_TRUE(pattern);
            for (int stop = 0; stop < 2; ++stop) {
                double at, red, green, blue, alpha;
                ASSERT_EQ(cairo_pattern_get_color_stop_rgba(pattern.get(), stop, &at, &red, &green, &blue, &alpha),
                          CAIRO_STATUS_SUCCESS);
                EXPECT_DOUBLE_EQ(at, stop);
                EXPECT_NEAR(alpha, amount * (stop ? .5 : 1.), 1e-6);
            }
        }
    }
}

TEST_F(GradientRenderingTest, AnRgbDocumentsGradientIsDrawnFromItsOwnStops)
{
    auto document = blend_document("RGB", PROCESS_STOPS);
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    ASSERT_EQ(vector.stops.size(), 2u);
    EXPECT_EQ(vector.stops[0].color->getSpace()->getComponentType(), Colors::Space::Type::CMYK);
}

TEST_F(GradientRenderingTest, ACmykDocumentsGradientIsBlendedInCmyk)
{
    auto document = blend_document("CMYK", PROCESS_STOPS);
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    // A whole channel's step gets the most samples.
    ASSERT_EQ(vector.stops.size(), 65u);
    double last = -1;
    for (auto const &stop : vector.stops) {
        ASSERT_TRUE(stop.color);
        EXPECT_EQ(stop.color->getSpace()->getComponentType(), Colors::Space::Type::CMYK);
        EXPECT_GT(stop.offset, last);
        last = stop.offset;
    }
    // The ends keep their inks; between them every channel and the opacity move in step.
    auto const &first = vector.stops.front().color->getValues();
    EXPECT_NEAR(first[0], 1, 1e-9);
    EXPECT_NEAR(first[3], 0, 1e-9);
    EXPECT_NEAR(vector.stops.back().color->getOpacity(), 0.5, 1e-9);
    auto const &middle = vector.stops[32];
    EXPECT_NEAR(middle.offset, 0.5, 1e-9);
    auto const &m = middle.color->getValues();
    EXPECT_NEAR(m[0], 0.5, 1e-9);
    EXPECT_NEAR(m[1], 0, 1e-9);
    EXPECT_NEAR(m[2], 0.5, 1e-9);
    EXPECT_NEAR(m[3], 0.1, 1e-9);
    EXPECT_NEAR(middle.color->getOpacity(), 0.75, 1e-9);
}

TEST_F(GradientRenderingTest, ASmallStepGetsFewerSamplesAndAHardEdgeNone)
{
    auto document = blend_document("CMYK",
        R"S(<stop offset="0" style="stop-color:device-cmyk(0 0.5 0 0)"/>)S"
        R"S(<stop offset="0.5" style="stop-color:device-cmyk(0 0.6 0 0)"/>)S"
        R"S(<stop offset="0.5" style="stop-color:device-cmyk(1 0 0 0)"/>)S"
        R"S(<stop offset="1" style="stop-color:device-cmyk(1 0 0 0)"/>)S");
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    // 0.1 of magenta: seven steps, six samples; none at the edge; none between equal stops.
    EXPECT_EQ(vector.stops.size(), 4u + 6u);
    EXPECT_NEAR(vector.stops[7].offset, 0.5, 1e-9);
    EXPECT_NEAR(vector.stops[8].offset, 0.5, 1e-9);
}

TEST_F(GradientRenderingTest, AnRgbStopInACmykDocumentIsBlendedAsTheDocumentConvertsIt)
{
    auto document = blend_document("CMYK",
        R"S(<stop offset="0" style="stop-color:#c8503c"/>)S"
        R"S(<stop offset="1" style="stop-color:device-cmyk(0 0 0 1)"/>)S");
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    ASSERT_GT(vector.stops.size(), 2u);
    auto const expected = Colors::Color::parse("#c8503c")->converted(Colors::Space::Type::CMYK);
    ASSERT_TRUE(expected);
    auto const &first = vector.stops.front().color;
    EXPECT_EQ(first->getSpace()->getComponentType(), Colors::Space::Type::CMYK);
    for (unsigned k = 0; k < 4; ++k) {
        EXPECT_NEAR(first->getValues()[k], expected->getValues()[k], 1e-6);
    }
}

TEST_F(GradientRenderingTest, APerceptualGradientKeepsItsOklabSamples)
{
    auto document = blend_document("CMYK", PROCESS_STOPS, R"S(proof:gradient-method="oklab")S");
    ASSERT_TRUE(document);
    auto const gradient = blend_gradient(*document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(gradient);
    auto const oklab = Inkscape::PerceptualGradient::rendering_vector(gradient);
    ASSERT_EQ(vector.stops.size(), oklab.stops.size());
    for (std::size_t i = 0; i < vector.stops.size(); ++i) {
        EXPECT_EQ(vector.stops[i].offset, oklab.stops[i].offset);
    }
}

TEST_F(GradientRenderingTest, PerceptualMidpointBelowHalfMatchesIllustrator306)
{
    auto document = blend_document("RGB",
        R"S(<stop stop-color="#ff0000" proof:gradient-midpoint="0.35"/>)S"
        R"S(<stop offset="1" stop-color="#0000ff"/>)S", R"S(proof:gradient-method="oklab")S");
    ASSERT_TRUE(document);
    auto *gradient = blend_gradient(*document);
    auto const samples = PerceptualGradient::rendering_vector(gradient);
    ASSERT_EQ(samples.stops.size(), 129u);
    // Independent 72-ppi Illustrator 30.6 PNG probes of the synthetic red/blue
    // qualification ramp. Its start is x=195, length 150; sample pixel centres.
    struct Probe { int x; std::array<double, 3> rgb; };
    for (auto const &probe : {Probe{210, {219, 62, 85}}, Probe{240, {154, 83, 150}},
                              Probe{285, {75, 69, 214}}, Probe{330, {13, 21, 251}}}) {
        SCOPED_TRACE(probe.x);
        double const position = (probe.x + .5 - 195) / 150 * 128;
        auto const index = unsigned(position);
        auto const from = samples.stops[index].color->converted(Colors::Space::Type::RGB);
        auto const to = samples.stops[index + 1].color->converted(Colors::Space::Type::RGB);
        ASSERT_TRUE(from);
        ASSERT_TRUE(to);
        for (unsigned c = 0; c < 3; ++c) {
            EXPECT_NEAR(((*from)[c] + ((*to)[c] - (*from)[c]) * (position - index)) * 255,
                        probe.rgb[c], 2);
        }
    }
    EXPECT_EQ(gradient->getGradientVector()->stops.size(), 2u);
    EXPECT_STREQ(gradient->getRepr()->firstChild()->attribute("proof:gradient-midpoint"), "0.35");
}

TEST_F(GradientRenderingTest, ReversingPerceptualStopsAndMidpointReversesColourAndOpacity)
{
    for (auto const midpoint : {.13, .35, .5, .65, .87}) {
        SCOPED_TRACE(midpoint);
        auto make = [&](bool reverse) {
            auto const first = reverse ? "#0000ff" : "#ff0000";
            auto const last = reverse ? "#ff0000" : "#0000ff";
            auto const stops = std::string("<stop stop-color=\"") + first + "\" stop-opacity=\"" +
                (reverse ? "0.2" : "0.8") + "\" proof:gradient-midpoint=\"" +
                std::to_string(reverse ? 1 - midpoint : midpoint) + "\"/><stop offset=\"1\" stop-color=\"" +
                last + "\" stop-opacity=\"" + (reverse ? "0.8" : "0.2") + "\"/>";
            return blend_document("RGB", stops.c_str(), R"S(proof:gradient-method="oklab")S");
        };
        auto forward = make(false), reverse = make(true);
        ASSERT_TRUE(forward);
        ASSERT_TRUE(reverse);
        auto const a = PerceptualGradient::rendering_vector(blend_gradient(*forward));
        auto const b = PerceptualGradient::rendering_vector(blend_gradient(*reverse));
        ASSERT_EQ(a.stops.size(), b.stops.size());
        for (std::size_t k = 0; k < a.stops.size(); ++k) {
            auto const &x = a.stops[k], &y = b.stops[b.stops.size() - 1 - k];
            ASSERT_TRUE(x.color);
            ASSERT_TRUE(y.color);
            EXPECT_NEAR(x.offset, 1 - y.offset, 1e-12);
            auto const p = x.color->getValues(), q = y.color->getValues();
            ASSERT_EQ(p.size(), q.size());
            for (std::size_t c = 0; c < p.size(); ++c) EXPECT_NEAR(p[c], q[c], 1e-6);
            EXPECT_NEAR(x.color->getOpacity(), y.color->getOpacity(), 1e-12);
        }
    }
}

namespace {

/// One patch from (10, 20), 80 wide and 40 high, its corners cyan, magenta, yellow and black, or
/// with a curved top side.
std::unique_ptr<SPDocument> mesh_document(char const *mode, bool curved = false)
{
    auto const top = curved ? "C 20,-15 60,15 80,0" : "l 80,0";
    auto const svg = std::string(R"S(<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" )S"
                                 R"S(width="100" height="100" proof:color-mode=")S") + mode + R"S("><defs>)S" +
                     R"S(<meshgradient id="m" x="10" y="20" gradientUnits="userSpaceOnUse"><meshrow><meshpatch>)S" +
                     R"S(<stop path=")S" + top + R"S(" style="stop-color:device-cmyk(1 0 0 0)"/>)S" +
                     R"S(<stop path="l 0,40" style="stop-color:device-cmyk(0 1 0 0)"/>)S" +
                     R"S(<stop path="l -80,0" style="stop-color:device-cmyk(0 0 1 0);stop-opacity:0.5"/>)S" +
                     R"S(<stop path="l 0,-40" style="stop-color:device-cmyk(0 0 0 1)"/>)S" +
                     R"S(</meshpatch></meshrow></meshgradient></defs>)S" +
                     R"S(<rect x="10" y="20" width="80" height="40" fill="url(#m)"/></svg>)S";
    auto document = SPDocument::createNewDocFromMem(svg);
    if (document) document->ensureUpToDate();
    return document;
}

SPGradientMesh const &mesh_of(SPDocument &document)
{
    return *cast<SPGradient>(document.getObjectById("m"))->getGradientMesh();
}

std::vector<SPGradientPatch> all_patches(SPGradientMesh const &mesh)
{
    std::vector<SPGradientPatch> all;
    for (auto const &row : mesh.patches) all.insert(all.end(), row.begin(), row.end());
    return all;
}

} // namespace

TEST_F(GradientRenderingTest, AnRgbDocumentsMeshKeepsItsPatches)
{
    auto document = mesh_document("RGB");
    ASSERT_TRUE(document);
    auto const &mesh = mesh_of(*document);
    auto const drawn = Inkscape::GradientRendering::canvas_mesh(document.get(), mesh);
    EXPECT_EQ(all_patches(drawn).size(), all_patches(mesh).size());
}

TEST_F(GradientRenderingTest, ACmykDocumentsMeshPatchIsCutAndBlendedInCmyk)
{
    auto document = mesh_document("CMYK");
    ASSERT_TRUE(document);
    auto const &mesh = mesh_of(*document);
    ASSERT_EQ(all_patches(mesh).size(), 1u);
    auto const patches = all_patches(Inkscape::GradientRendering::canvas_mesh(document.get(), mesh));
    // Corners a whole channel apart: eight cuts a side.
    ASSERT_EQ(patches.size(), 64u);
    // Row by row from C0's side; each piece's corners lie on the patch, its inner points those
    // of a flat patch (a third of the way in), and every corner is a CMYK colour.
    for (unsigned i = 0; i < 8; ++i) {
        for (unsigned j = 0; j < 8; ++j) {
            auto const &piece = patches[i * 8 + j];
            Geom::Point const c0(10 + 10.0 * j, 20 + 5.0 * i);
            EXPECT_TRUE(Geom::are_near(piece.points[0][0], c0, 1e-9)) << i << " " << j;
            EXPECT_TRUE(Geom::are_near(piece.points[1][0], c0 + Geom::Point(10, 0), 1e-9));
            EXPECT_TRUE(Geom::are_near(piece.points[2][0], c0 + Geom::Point(10, 5), 1e-9));
            EXPECT_TRUE(Geom::are_near(piece.points[3][0], c0 + Geom::Point(0, 5), 1e-9));
            EXPECT_TRUE(Geom::are_near(piece.tensorpoints[0], c0 + Geom::Point(10.0 / 3, 5.0 / 3), 1e-9));
            for (auto const &color : piece.color) {
                ASSERT_TRUE(color);
                EXPECT_EQ(color->getSpace()->getComponentType(), Colors::Space::Type::CMYK);
            }
        }
    }
    // The middle of the patch is the four inks blended evenly, the opacity too.
    auto const &middle = patches[4 * 8 + 4].color[0];
    for (unsigned c = 0; c < 4; ++c) {
        EXPECT_NEAR(middle->getValues()[c], 0.25, 1e-9);
    }
    EXPECT_NEAR(middle->getOpacity(), 0.875, 1e-9);
    // C2 (yellow, half opaque) is the far corner of the last piece.
    auto const &far = patches.back().color[2];
    EXPECT_NEAR(far->getValues()[2], 1, 1e-9);
    EXPECT_NEAR(far->getOpacity(), 0.5, 1e-9);
}

TEST_F(GradientRenderingTest, ACutMeshKeepsItsCurvedSides)
{
    auto document = mesh_document("CMYK", true);
    ASSERT_TRUE(document);
    auto const &mesh = mesh_of(*document);
    auto const original = all_patches(mesh).front();
    auto const patches = all_patches(Inkscape::GradientRendering::canvas_mesh(document.get(), mesh));
    ASSERT_EQ(patches.size(), 64u);
    // The top side, cut in eight, traces the original curve: the pieces' top sides join at the
    // curve's points at eighths, and the first piece's ends where the original's eighth is.
    auto const &side = original.points[0];
    auto const at = [&side](double t) {
        double const u = 1 - t;
        return side[0] * (u * u * u) + side[1] * (3 * u * u * t) + side[2] * (3 * u * t * t) + side[3] * (t * t * t);
    };
    for (unsigned j = 0; j < 8; ++j) {
        EXPECT_TRUE(Geom::are_near(patches[j].points[0][0], at(j / 8.0), 1e-9)) << j;
        EXPECT_TRUE(Geom::are_near(patches[j].points[0][3], at((j + 1) / 8.0), 1e-9)) << j;
    }
}

namespace {

std::string ink_stop(char const *offset, char const *name, char const *alternate, char const *tint = nullptr)
{
    auto const shown = SpotInk::display_color(*Colors::Color::parse(alternate), tint ? std::stod(tint) : 1.0);
    return std::string(R"S(<stop offset=")S") + offset + R"S(" style="stop-color:)S" + shown.toString(false) +
           R"S(" proof:ink=")S" + name + R"S(" proof:ink-alternate=")S" + alternate + R"S(")S" +
           (tint ? std::string(R"S( proof:ink-tint=")S") + tint + R"S(")S" : std::string()) + "/>";
}

/// The sample of the vector at this offset.
Colors::Color const &at(SPGradientVector const &vector, double offset)
{
    for (auto const &stop : vector.stops) {
        if (std::abs(stop.offset - offset) < 1e-6) return *stop.color; // Stop offsets are floats.
    }
    throw std::runtime_error("no sample at that offset");
}

/// What is drawn at this offset, between two samples.
Colors::Color between_samples(SPGradientVector const &vector, double offset)
{
    for (std::size_t i = 1; i < vector.stops.size(); ++i) {
        auto const &a = vector.stops[i - 1], &b = vector.stops[i];
        if (b.offset < offset - 1e-9 || b.offset <= a.offset) continue;
        return a.color->averaged(*b.color, std::clamp((offset - a.offset) / (b.offset - a.offset), 0.0, 1.0));
    }
    return *vector.stops.back().color;
}

} // namespace

TEST_F(GradientRenderingTest, AnInkBesideProcessOverprintsItInACmykDocument)
{
    auto const stops = ink_stop("0", "Leaf", "device-cmyk(0.306 0 0.6 0)") +
                       R"S(<stop offset="1" style="stop-color:device-cmyk(0 0.666 0.743 0.321)"/>)S";
    auto document = blend_document("CMYK", stops.c_str());
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    ASSERT_EQ(vector.stops.size(), 65u);
    // Halfway: the ink at half its tint over half the process colour, each channel
    // 1 - (1 - 0.5 x ink)(1 - 0.5 x process), as Illustrator's DeviceN tint transform has it.
    auto const &middle = at(vector, 0.5);
    EXPECT_EQ(middle.getSpace()->getComponentType(), Colors::Space::Type::CMYK);
    auto const &v = middle.getValues();
    EXPECT_NEAR(v[0], 0.153, 1e-6);
    EXPECT_NEAR(v[1], 0.333, 1e-6);
    EXPECT_NEAR(v[2], 1 - (1 - 0.3) * (1 - 0.3715), 1e-6); // 0.560, where a blend has 0.672.
    EXPECT_NEAR(v[3], 0.1605, 1e-6);
    // The ends are the ink at its tint and the process colour.
    EXPECT_NEAR(at(vector, 0).getValues()[2], 0.6, 1e-6);
    EXPECT_NEAR(at(vector, 1).getValues()[1], 0.666, 1e-6);
}

TEST_F(GradientRenderingTest, AnInkBesideProcessMultipliesOverItInAnRgbDocument)
{
    auto const stops = ink_stop("0", "Green", "#33cc66") +
                       R"S(<stop offset="1" style="stop-color:#808080;stop-opacity:0.5"/>)S";
    auto document = blend_document("RGB", stops.c_str());
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    ASSERT_EQ(vector.stops.size(), 65u);
    // The ink's tint ramp multiplied over the process ramp, each against white.
    auto const &middle = at(vector, 0.5);
    double const grey = 128 / 255.0;
    double const expected[3] = {0.2, 0.8, 0.4};
    for (unsigned j = 0; j < 3; ++j) {
        double const ink = 1 - 0.5 * (1 - expected[j]), process = 1 - 0.5 * (1 - grey);
        EXPECT_NEAR(middle.getValues()[j], ink * process, 1e-6) << j;
    }
    EXPECT_NEAR(middle.getOpacity(), 0.75, 1e-9);
}

TEST_F(GradientRenderingTest, OneInksTintsAreDrawnAsSwatchesOfThemAre)
{
    // No process colour and no second ink: nothing overprints, and every colour between the stops
    // is the one a swatch of that tint shows, which its plate prints.
    for (auto const mode : {"RGB", "CMYK"}) {
        for (auto const full : {"device-cmyk(0.306 0 0.6 0)", "lab(45.3 22.1 -31.7)", "#33cc66"}) {
            SCOPED_TRACE(std::string(mode) + " " + full);
            auto const ink = *Colors::Color::parse(full);
            auto const stops = ink_stop("0", "Leaf", full) + ink_stop("1", "Leaf", full, "0.5");
            auto document = blend_document(mode, stops.c_str());
            ASSERT_TRUE(document);
            auto const vector = GradientRendering::canvas_vector(blend_gradient(*document));
            auto const &middle = at(vector, 0.5);
            auto const swatch = SpotInk::display_color(ink, 0.75).converted(middle.getSpace());
            ASSERT_TRUE(swatch);
            for (unsigned k = 0; k < middle.getSpace()->getComponentCount(); ++k) {
                EXPECT_NEAR(middle.getValues()[k], swatch->getValues()[k], 2e-3) << k;
            }
        }
    }
}

TEST_F(GradientRenderingTest, ReferenceFieldMatchesProductionSamplesIncludingPerceptualCmykEndpoints)
{
    using Field = GradientRendering::ReferenceField;
    for (auto mode : {"RGB", "CMYK"}) {
        for (auto method : {"classic", "oklab"}) {
            SCOPED_TRACE(std::string(mode) + " " + method);
            auto const cmyk = std::string_view(mode) == "CMYK";
            auto const stops = cmyk
                ? R"s(<stop offset="0" stop-color="device-cmyk(1 0 0 0.4)" proof:gradient-midpoint="0.35"/>
                      <stop offset="1" stop-color="device-cmyk(0 0.5 1 0)" stop-opacity="0"/>)s"
                : R"s(<stop offset="0" stop-color="#863fdb" proof:gradient-midpoint=".35"/>
                      <stop offset="1" stop-color="#75c610" stop-opacity="0"/>)s";
            auto const attr = std::string("proof:gradient-method=\"") + method + "\"";
            auto doc = blend_document(mode, stops, attr.c_str());
            ASSERT_TRUE(doc);
            auto gradient = blend_gradient(*doc);
            ASSERT_TRUE(gradient);
            auto const field = Field::build(*gradient);
            ASSERT_EQ(field.status(), Field::Status::Ok) << Field::reason(field.status());
            auto const vector = GradientRendering::canvas_vector(gradient);
            ASSERT_GT(vector.stops.size(), 2u);
            for (auto const &stop : vector.stops) {
                SCOPED_TRACE(stop.offset);
                auto const sample = field.eval(stop.offset);
                ASSERT_EQ(sample.status, Field::Status::Ok) << Field::reason(sample.status);
                ASSERT_TRUE(sample.color && stop.color);
                EXPECT_EQ(sample.color->getSpace(), stop.color->getSpace());
                for (unsigned k = 0; k < stop.color->getSpace()->getComponentCount(); ++k) {
                    EXPECT_NEAR((*sample.color)[k], (*stop.color)[k], 1e-12);
                }
                EXPECT_NEAR(sample.color->getOpacity(), stop.color->getOpacity(), 1e-12);
            }
            EXPECT_EQ(gradient->getGradientVector()->stops.size(), 2u);
        }
    }
}

TEST_F(GradientRenderingTest, ReferenceFieldUsesTheCurrentMixedProcessConversion)
{
    using Field = GradientRendering::ReferenceField;
    for (auto mode : {"RGB", "CMYK"}) {
        SCOPED_TRACE(mode);
        auto doc = blend_document(mode,
            R"s(<stop offset="0" stop-color="device-cmyk(1 0 0 0)" proof:gradient-midpoint="0.35"/>
                <stop offset="1" stop-color="#cc3300" stop-opacity="0.2"/>)s");
        ASSERT_TRUE(doc);
        auto const gradient = blend_gradient(*doc);
        ASSERT_TRUE(gradient);
        auto const field = Field::build(*gradient);
        ASSERT_EQ(field.status(), Field::Status::Ok);
        auto const vector = GradientRendering::canvas_vector(gradient);
        ASSERT_GT(vector.stops.size(), 2u);
        for (auto const &stop : vector.stops) {
            auto const sample = field.eval(stop.offset);
            ASSERT_TRUE(sample.color && stop.color) << Field::reason(sample.status);
            EXPECT_EQ(sample.color->getSpace(), stop.color->getSpace());
            EXPECT_TRUE(sample.color->isClose(*stop.color, 1e-10)) << stop.offset;
            EXPECT_NEAR(sample.color->getOpacity(), stop.color->getOpacity(), 1e-12);
        }
    }
}

TEST_F(GradientRenderingTest, ReferenceFieldKeepsTheClassicPowerAndAlphaTogether)
{
    using Field = GradientRendering::ReferenceField;
    for (auto m : {.13, .35, .5, .87}) {
        SCOPED_TRACE(m);
        auto const stops = std::string(R"s(<stop offset="0" stop-color="device-cmyk(0 0 0 0)" proof:gradient-midpoint=")s")
                         + std::to_string(m) + R"s("/><stop offset="1" stop-color="device-cmyk(0 0 0 1)" stop-opacity="0"/>)s";
        auto doc = blend_document("CMYK", stops.c_str());
        ASSERT_TRUE(doc);
        auto const field = Field::build(*blend_gradient(*doc));
        ASSERT_EQ(field.status(), Field::Status::Ok);
        // Today's Classic and Perceptual curves both mirror below .5.
        auto const exponent = std::log(.5) / std::log(m < .5 ? 1 - m : m);
        for (auto v : {0., .2, m, .73, 1.}) {
            auto const sample = field.eval(v);
            ASSERT_TRUE(sample.color) << Field::reason(sample.status);
            auto const t = m < .5 ? 1 - std::pow(1 - v, exponent) : std::pow(v, exponent);
            EXPECT_NEAR((*sample.color)[3], t, 1e-12);
            EXPECT_NEAR(sample.color->getOpacity(), 1 - t, 1e-12);
            if (v == m) EXPECT_NEAR((*sample.color)[3], .5, 1e-12);
        }
    }
}

TEST_F(GradientRenderingTest, ReferenceFieldUsesEffectiveRadialStopsAndBothSidesOfAJump)
{
    using Field = GradientRendering::ReferenceField;
    auto doc = SPDocument::createNewDocFromMem(std::string(R"s(
      <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
           xmlns:proof="urn:x-proof:document:1" width="20" height="20" proof:color-mode="RGB">
        <defs><linearGradient id="source">
          <stop offset=".1" stop-color="#ff0000"/>
          <stop offset=".4" stop-color="#00ff00" stop-opacity=".5"/>
          <stop offset=".3" stop-color="#0000ff" proof:gradient-midpoint=".35"/>
          <stop offset=".5" stop-color="#000000"/>
          <stop offset=".50000012" stop-color="#ffffff"/>
        </linearGradient><radialGradient id="g" xlink:href="#source"/></defs>
        <rect width="20" height="20" fill="url(#g)"/>
      </svg>)s"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const g = blend_gradient(*doc);
    ASSERT_TRUE(g);
    auto const field = Field::build(*g);
    ASSERT_EQ(field.status(), Field::Status::Ok);
    auto const &breaks = field.breaks();
    ASSERT_EQ(breaks.size(), 6u); // Two end caps, one stack, two very close neighbours.
    EXPECT_DOUBLE_EQ(breaks.front().offset, 0);
    EXPECT_DOUBLE_EQ(breaks.back().offset, 1);
    EXPECT_LT(breaks[3].offset, breaks[4].offset);
    auto const &edge = breaks[2];
    EXPECT_DOUBLE_EQ(edge.offset, double(.4f)); // The effective SPStop position is a float.
    EXPECT_EQ(edge.first, 2u);
    EXPECT_EQ(edge.last, 3u);
    EXPECT_DOUBLE_EQ(edge.midpoint, .35);
    auto const incoming = field.eval(edge.offset, Field::Side::Left);
    auto const before = field.eval(std::nextafter(edge.offset, 0.));
    auto const exact = field.eval(edge.offset);
    auto const middle = field.eval(edge.offset + (.5 - edge.offset) * .35);
    ASSERT_TRUE(incoming.color && before.color && exact.color && middle.color);
    EXPECT_DOUBLE_EQ((*incoming.color)[1], 1);
    EXPECT_NEAR(incoming.color->getOpacity(), .5, 1e-6);
    EXPECT_NEAR((*before.color)[1], 1, 1e-12);
    EXPECT_DOUBLE_EQ((*exact.color)[2], 1);
    EXPECT_DOUBLE_EQ(exact.color->getOpacity(), 1);
    EXPECT_NEAR((*middle.color)[2], .5, 1e-12);
}

TEST_F(GradientRenderingTest, ReferenceFieldReportsUnsupportedOrInvalidInputsWithoutAColour)
{
    using Field = GradientRendering::ReferenceField;
    using Status = Field::Status;
    auto check = [](SPGradient const &gradient, Status status) {
        auto const field = Field::build(gradient);
        EXPECT_EQ(field.status(), status);
        EXPECT_TRUE(field.breaks().empty());
        auto const sample = field.eval(.5);
        EXPECT_EQ(sample.status, status);
        EXPECT_FALSE(sample.color);
        EXPECT_STRNE(Field::reason(status), "");
    };
    auto empty = blend_document("RGB", "");
    ASSERT_TRUE(empty);
    check(*blend_gradient(*empty), Status::MissingStops);
    auto unknown = blend_document("RGB", PROCESS_STOPS, R"(proof:gradient-method="other")");
    ASSERT_TRUE(unknown);
    check(*blend_gradient(*unknown), Status::UnsupportedGradient);
    auto invalid = blend_document("RGB", R"(<stop offset="0" proof:gradient-midpoint="nan"/><stop offset="1"/>)");
    ASSERT_TRUE(invalid);
    check(*blend_gradient(*invalid), Status::InvalidMidpoint);
    auto const named = ink_stop("0", "Leaf", "#00ff00") + R"(<stop offset="1" stop-color="white"/>)";
    auto classic = blend_document("RGB", named.c_str());
    auto perceptual = blend_document("RGB", named.c_str(), R"(proof:gradient-method="oklab")");
    ASSERT_TRUE(classic && perceptual);
    check(*blend_gradient(*classic), Status::NamedInk);
    check(*blend_gradient(*perceptual), Status::PerceptualInk);
    EXPECT_STREQ(Field::reason(Status::PerceptualInk), "Perceptual gradients cannot preserve named inks. Switch to Classic.");

    auto doc = blend_document("CMYK", PROCESS_STOPS);
    ASSERT_TRUE(doc);
    auto const gradient = blend_gradient(*doc);
    auto const field = Field::build(*gradient);
    ASSERT_EQ(field.status(), Status::Ok);
    auto const nan = std::numeric_limits<double>::quiet_NaN();
    auto const inf = std::numeric_limits<double>::infinity();
    for (auto v : {nan, inf, -inf, -.01, 1.01}) {
        auto const sample = field.eval(v);
        EXPECT_EQ(sample.status, std::isfinite(v) ? Status::OutsideDomain : Status::NonFinite);
        EXPECT_FALSE(sample.color);
    }
    // Exercise corrupt effective data without constructing thousands of XML stops.
    auto &stops = gradient->vector.stops;
    ASSERT_TRUE(stops.front().color);
    stops.front().color->setOpacity(nan);
    check(*gradient, Status::NonFinite);
    stops.front().color.reset();
    check(*gradient, Status::InvalidStop);
    stops.resize(Field::MAX_STOPS + 1);
    check(*gradient, Status::StopLimit);
    EXPECT_TRUE(field.eval(.5).color); // An earlier snapshot holds no live stop pointers.
}

TEST_F(GradientRenderingTest, AMidpointBendsTheBlend)
{
    // Half way at 80%, along Illustrator's u^n. An RGB document samples the bent part only.
    double const n = std::log(0.5) / std::log(0.8);
    auto const stops = R"S(<stop offset="0" style="stop-color:#ff0000;stop-opacity:1" proof:gradient-midpoint="0.8"/>)S"
                       R"S(<stop offset="0.5" style="stop-color:#0000ff;stop-opacity:0.5"/>)S"
                       R"S(<stop offset="1" style="stop-color:#00ff00;stop-opacity:0.5"/>)S";
    auto rgb = blend_document("RGB", stops);
    ASSERT_TRUE(rgb);
    auto const vector = GradientRendering::canvas_vector(blend_gradient(*rgb));
    ASSERT_EQ(vector.stops.size(), 64u + 2);
    for (std::size_t i = 0; i < 65; ++i) {
        double const v = std::pow(vector.stops[i].offset / 0.5, n);
        EXPECT_NEAR(vector.stops[i].color->getValues()[0], 1 - v, 1e-6);
        EXPECT_NEAR(vector.stops[i].color->getValues()[2], v, 1e-6);
        EXPECT_NEAR(vector.stops[i].color->getOpacity(), 1 - 0.5 * v, 1e-6);
    }
    // PDF output takes the stops and the midpoints: its functions have an exponent.
    std::vector<double> midpoints;
    EXPECT_EQ(GradientRendering::pdf_vector(blend_gradient(*rgb), &midpoints).stops.size(), 3u);
    EXPECT_EQ(midpoints, (std::vector<double>{0.8, 0.5, 0.5}));
    EXPECT_NEAR(PerceptualGradient::midpoint_exponent(0.8), n, 1e-12);

    auto const inks = R"S(<stop offset="0" style="stop-color:device-cmyk(1 0 0 0)" proof:gradient-midpoint="0.8"/>)S"
                      R"S(<stop offset="1" style="stop-color:device-cmyk(0 0.5 0 0)"/>)S";
    auto cmyk = blend_document("CMYK", inks);
    ASSERT_TRUE(cmyk);
    auto const blended = GradientRendering::canvas_vector(blend_gradient(*cmyk));
    auto const &middle = at(blended, 0.5).getValues();
    EXPECT_NEAR(middle[0], 1 - std::pow(0.5, n), 1e-6);
    EXPECT_NEAR(middle[1], 0.5 * std::pow(0.5, n), 1e-6);
}

TEST_F(GradientRenderingTest, AnInksPlateFollowsTheMidpoint)
{
    // An ink to a process colour, half way at 30%, and on to another ink.
    double const n = std::log(0.5) / std::log(0.7);
    auto const stops = R"S(<stop offset="0" style="stop-color:device-cmyk(0.306 0 0.6 0)" proof:ink="Leaf" )S"
                       R"S(proof:ink-alternate="device-cmyk(0.306 0 0.6 0)" proof:gradient-midpoint="0.3"/>)S"
                       R"S(<stop offset="0.5" style="stop-color:device-cmyk(0 0.6 0 0)"/>)S" +
                       ink_stop("1", "Plum", "device-cmyk(0.5 1 0 0)");
    auto document = blend_document("CMYK", stops.c_str());
    ASSERT_TRUE(document);
    auto const ramp = GradientRendering::ink_ramp(blend_gradient(*document));
    ASSERT_TRUE(ramp);
    ASSERT_EQ(ramp->inks.size(), 2u);
    ASSERT_EQ(ramp->stops.size(), 3u);
    EXPECT_FALSE(ramp->one_ink());
    EXPECT_EQ(ramp->process_used(), (std::array<bool, 4>{false, true, false, false}));
    auto const mix = ramp->stops[0].towards(ramp->stops[1], 0.5);
    double const v = 1 - std::pow(0.5, n);
    EXPECT_NEAR(mix.offset, 0.25, 1e-9);
    EXPECT_NEAR(mix.tints[0], 1 - v, 1e-9);
    EXPECT_NEAR(mix.process[1], 0.6 * v, 1e-6);
    auto const next = ramp->stops[1].towards(ramp->stops[2], 0.5);
    EXPECT_NEAR(next.tints[0], 0, 1e-9);
    EXPECT_NEAR(next.tints[1], 0.5, 1e-9);
    EXPECT_NEAR(next.process[1], 0.3, 1e-6);
    // The screen shows those plates printed over each other.
    auto const drawn = GradientRendering::canvas_vector(blend_gradient(*document));
    auto const &shown = at(drawn, 0.25).getValues();
    EXPECT_NEAR(shown[2], 0.6 * (1 - v), 1e-6);
    EXPECT_NEAR(shown[1], 0.6 * v, 1e-6);
}

TEST_F(GradientRenderingTest, ClassicMidpointsMatchIllustratorsReversedEncode)
{
    // Illustrator 29.2 PDF, two intervals with midpoints 70% and 20%.
    // The second is encoded [1 0], N = 3.10628. A forward power also hits
    // the midpoint, but misses the spot plate by up to 29 levels of 255.
    EXPECT_NEAR(PerceptualGradient::midpoint_exponent(.7), 1.94336, 5e-6);
    EXPECT_NEAR(PerceptualGradient::midpoint_exponent(.2), 3.10628, 5e-6);
    for (double m : {.13, .2, .35, .5, .7, .87}) {
        EXPECT_NEAR(PerceptualGradient::blend_at(m, m), .5, 1e-12);
        for (double u : {0., .05, .25, .5, .75, .95, 1.}) {
            auto const t = PerceptualGradient::blend_at(m, u);
            EXPECT_NEAR(t, 1 - PerceptualGradient::blend_at(1 - m, 1 - u), 1e-12);
            EXPECT_NEAR(PerceptualGradient::place_of(m, t), u, 1e-10);
        }
    }
}

TEST_F(GradientRenderingTest, AssignStopInkIsolatesSharedPaintAndUndoesInOneStep)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK">
          <defs><linearGradient id="ramp" x1="15%" x2="85%">
            <stop id="left" offset="0" style="stop-color:device-cmyk(1 0 0 0)" proof:ink="Leaf"
                  proof:ink-alternate="device-cmyk(1 0 0 0)"/>
            <stop id="middle" offset=".5" style="stop-color:#ff0000;stop-opacity:0.375" proof:gradient-midpoint=".3"/>
            <stop id="right" offset="1" style="stop-color:#ffffff"/>
          </linearGradient></defs>
          <rect id="one" width="20" height="10" style="fill:url(#ramp)"/>
          <rect id="two" x="30" width="20" height="10" style="fill:url(#ramp)"/>
        </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto one = cast<SPItem>(doc->getObjectById("one"));
    auto two = cast<SPItem>(doc->getObjectById("two"));
    ASSERT_TRUE(one && two);
    auto original = getGradient(two, FOR_FILL);
    ASSERT_TRUE(original);
    ASSERT_EQ(getGradient(one, FOR_FILL), original);
    auto const ink = SpotInk::Ink{"Stone", *Colors::Color::parse("device-cmyk(0 0 0 1)"), .5};
    auto const pick = GradientStopHandle{one, POINT_LG_MID, 1, FOR_FILL};
    using Result = GradientStopInkResult;
    ASSERT_EQ(sp_gradient_assign_stop_ink({pick}, ink), Result::Changed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Assign spot ink to gradient stop"), "");
    doc->ensureUpToDate();
    auto const check = [](SPDocument &current) {
        auto one = cast<SPItem>(current.getObjectById("one"));
        auto two = cast<SPItem>(current.getObjectById("two"));
        ASSERT_TRUE(one && two);
        auto changed = getGradient(one, FOR_FILL);
        auto original = getGradient(two, FOR_FILL);
        ASSERT_TRUE(changed && original);
        ASSERT_NE(changed, original);
        EXPECT_EQ(original, current.getObjectById("ramp"));
        EXPECT_STREQ(changed->getAttribute("x1"), "15%");
        unsigned index = 0;
        for (auto id : {"left", "middle", "right"}) {
            auto old_stop = sp_get_nth_stop(original, index);
            auto copy = sp_get_nth_stop(changed, index++);
            ASSERT_TRUE(old_stop && copy && copy->getId());
            EXPECT_EQ(current.getObjectById(id), old_stop);
            EXPECT_STRNE(id, copy->getId());
            EXPECT_EQ(current.getObjectById(copy->getId()), copy);
        }
        auto untouched = sp_get_nth_stop(original, 1);
        ASSERT_TRUE(untouched);
        EXPECT_FALSE(SpotInk::read(untouched->getRepr()));
        EXPECT_NEAR(untouched->getColor().getValues()[0], 1, 1e-6);
        auto stop = sp_get_nth_stop(changed, 1);
        ASSERT_TRUE(stop);
        auto assigned = SpotInk::read(stop->getRepr());
        ASSERT_TRUE(assigned);
        EXPECT_EQ(assigned->name, "Stone");
        EXPECT_NEAR(assigned->tint, .5, 1e-6);
        EXPECT_TRUE(assigned->alternate.isClose(*Colors::Color::parse("device-cmyk(0 0 0 1)"), 1e-3));
        EXPECT_NEAR(stop->getColor().getOpacity(), .375, 1e-6);
        EXPECT_NEAR(stop->offset, .5, 1e-6);
        EXPECT_NEAR(PerceptualGradient::midpoint(*stop), .3, 1e-6);
        auto ramp = GradientRendering::ink_ramp(changed);
        ASSERT_TRUE(ramp);
        ASSERT_EQ(ramp->inks.size(), 2u);
        ASSERT_EQ(ramp->stops.size(), 3u);
        EXPECT_EQ(ramp->inks[0].name, "Leaf");
        EXPECT_NEAR(ramp->stops.front().tints[0], 1, 1e-6);
        EXPECT_NEAR(ramp->stops[1].tints[1], .5, 1e-6);
        EXPECT_NEAR(ramp->stops.back().tints[1], 0, 1e-6);
        EXPECT_TRUE(current.getObjectById("ink-stone-t50"));
    };
    check(*doc);
    EXPECT_EQ(sp_gradient_assign_stop_ink({pick}, ink), Result::Unchanged);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(getGradient(one, FOR_FILL), original);
    EXPECT_FALSE(doc->getObjectById("ink-stone-t50"));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    doc->ensureUpToDate();
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    reopened->ensureUpToDate();
    check(*reopened);
}

TEST_F(GradientRenderingTest, AssignStopInkMergesRadialHandlesAndSplitsSharedVector)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
             xmlns:proof="urn:x-proof:document:1">
          <defs><linearGradient id="ramp">
            <stop offset="0" stop-color="#ffffff"/>
            <stop offset="1" stop-color="#808080" stop-opacity=".4"
                  proof:ink="Old" proof:ink-alternate="#000000" proof:ink-tint=".5"/>
          </linearGradient>
          <radialGradient id="stroke" xlink:href="#ramp"/></defs>
          <rect id="one" width="20" height="10" style="fill:url(#ramp);stroke:url(#stroke)"/>
        </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("one"));
    ASSERT_TRUE(item);
    auto const red = SpotInk::Ink{"New", *Colors::Color::parse("#ff0000"), 1};
    auto const swatch = SpotInk::ensure(doc.get(), red);
    auto const existing = SpotInk::read(doc->getObjectById(swatch)->getRepr());
    ASSERT_TRUE(existing);
    auto const r1 = GradientStopHandle{item, POINT_RG_R1, 1, FOR_STROKE};
    auto const r2 = GradientStopHandle{item, POINT_RG_R2, 1, FOR_STROKE};
    ASSERT_EQ(sp_gradient_assign_stop_ink({r1, r2}, *existing), GradientStopInkResult::Changed);
    doc->ensureUpToDate();
    auto fill = getGradient(item, FOR_FILL);
    auto stroke = getGradient(item, FOR_STROKE);
    ASSERT_TRUE(fill && stroke && stroke->getVector());
    EXPECT_NE(fill, stroke->getVector());
    EXPECT_EQ(fill, doc->getObjectById("ramp"));
    auto stop = sp_last_stop(stroke->getVector());
    ASSERT_TRUE(stop);
    auto assigned = SpotInk::read(stop->getRepr());
    ASSERT_TRUE(assigned);
    EXPECT_EQ(assigned->name, "New");
    EXPECT_FALSE(stop->getAttribute("proof:ink-tint"));
    EXPECT_NEAR(stop->getColor().getOpacity(), .4, 1e-6);
    EXPECT_STREQ(sp_last_stop(fill)->getAttribute("proof:ink"), "Old");
    EXPECT_FALSE(doc->getObjectById("ink-new-2"));
}

TEST_F(GradientRenderingTest, AssignStopInkKeepsIdStyledStopsWhenForking)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
          <style>
            #left { stop-color: #0044ff; stop-opacity: 0.25 }
            #middle { stop-color: #ff0000; stop-opacity: 0.375 }
            .end { stop-color: #00ff00; stop-opacity: 0.75 }
          </style>
          <defs><linearGradient id="ramp">
            <stop id="left" offset="0"/>
            <stop id="middle" offset=".5"/>
            <stop id="right" class="end" offset="1"/>
          </linearGradient></defs>
          <rect id="one" width="20" height="10" fill="url(#ramp)"/>
          <rect id="two" x="30" width="20" height="10" fill="url(#ramp)"/>
        </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto one = cast<SPItem>(doc->getObjectById("one"));
    ASSERT_TRUE(one);
    auto const ink = SpotInk::Ink{"Blue", *Colors::Color::parse("#0000ff"), .5};
    ASSERT_EQ(sp_gradient_assign_stop_ink({{one, POINT_LG_MID, 1, FOR_FILL}}, ink), GradientStopInkResult::Changed);
    DocumentUndo::done(doc.get(), RC_("Undo", "Assign spot ink to gradient stop"), "");
    auto const check = [](SPDocument &doc) {
        doc.ensureUpToDate();
        auto changed = getGradient(cast<SPItem>(doc.getObjectById("one")), FOR_FILL);
        auto original = getGradient(cast<SPItem>(doc.getObjectById("two")), FOR_FILL);
        ASSERT_TRUE(changed && original && changed != original);
        for (auto gradient : {original, changed}) {
            auto first = sp_get_nth_stop(gradient, 0);
            auto middle = sp_get_nth_stop(gradient, 1);
            auto last = sp_get_nth_stop(gradient, 2);
            ASSERT_TRUE(first && middle && last);
            EXPECT_EQ(first->getColor().toRGBA() >> 8, 0x0044ffu);
            EXPECT_NEAR(first->getColor().getOpacity(), .25, 1e-6);
            EXPECT_NEAR(middle->getColor().getOpacity(), .375, 1e-6);
            EXPECT_EQ(last->getColor().toRGBA() >> 8, 0x00ff00u);
            EXPECT_NEAR(last->getColor().getOpacity(), .75, 1e-6);
            EXPECT_EQ(last->style->stop_color.style_src, SPStyleSrc::STYLE_SHEET);
            auto assigned = SpotInk::read(middle->getRepr());
            if (gradient == original) {
                EXPECT_FALSE(assigned);
                EXPECT_EQ(middle->getColor().toRGBA() >> 8, 0xff0000u);
                EXPECT_EQ(middle, doc.getObjectById("middle"));
            } else {
                ASSERT_TRUE(assigned);
                EXPECT_EQ(assigned->name, "Blue");
                EXPECT_NEAR(assigned->tint, .5, 1e-6);
                EXPECT_TRUE(SpotInk::shows(*assigned, middle->getColor()));
            }
        }
    };
    check(*doc);
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(getGradient(one, FOR_FILL), doc->getObjectById("ramp"));
    ASSERT_TRUE(DocumentUndo::redo(doc.get()));
    check(*doc);
    auto reopened = SPDocument::createNewDocFromMem(sp_repr_save_buf(doc->getReprDoc()).raw());
    ASSERT_TRUE(reopened);
    check(*reopened);
}

TEST_F(GradientRenderingTest, AssignStopInkHonoursImportantRulesWithoutWrites)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg">
          <style>
            #left { stop-color: #ff0000 !important }
            #one { fill: url(#ramp) !important }
          </style>
          <defs><linearGradient id="ramp">
            <stop id="left" offset="0"/><stop offset="1" stop-color="#ffffff"/>
          </linearGradient></defs>
          <rect id="one" width="20" height="10"/>
          <rect id="two" x="30" width="20" height="10" fill="url(#ramp)"/>
        </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto one = cast<SPItem>(doc->getObjectById("one"));
    auto two = cast<SPItem>(doc->getObjectById("two"));
    ASSERT_TRUE(one && two && getGradient(one, FOR_FILL));
    ASSERT_EQ(getGradient(one, FOR_FILL), getGradient(two, FOR_FILL));
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    auto const ink = SpotInk::Ink{"Blue", *Colors::Color::parse("#0000ff"), .5};
    EXPECT_EQ(sp_gradient_assign_stop_ink({{one, POINT_LG_END, 1, FOR_FILL}}, ink), GradientStopInkResult::Unsupported);
    EXPECT_EQ(sp_gradient_assign_stop_ink({{two, POINT_LG_BEGIN, 0, FOR_FILL}}, ink), GradientStopInkResult::Unsupported);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);
}

TEST_F(GradientRenderingTest, AssignStopInkRefusesAmbiguityAndConflictsWithoutWrites)
{
    constexpr std::string_view svg = R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1">
          <defs><linearGradient id="ramp">
            <stop offset="0" stop-color="#ffffff"/>
            <stop offset="1" stop-color="#000000" proof:ink="Stone" proof:ink-alternate="#000000"/>
          </linearGradient></defs>
          <rect id="one" width="20" height="10" style="fill:url(#ramp);stroke:url(#ramp)"/>
        </svg>)svg";
    auto doc = SPDocument::createNewDocFromMem(svg);
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto item = cast<SPItem>(doc->getObjectById("one"));
    ASSERT_TRUE(item);
    using Result = GradientStopInkResult;
    auto const ink = SpotInk::Ink{"Stone", *Colors::Color::parse("#ff0000"), .5};
    auto const begin = GradientStopHandle{item, POINT_LG_BEGIN, 0, FOR_FILL};
    auto const end = GradientStopHandle{item, POINT_LG_END, 1, FOR_FILL};
    auto const stroke = GradientStopHandle{item, POINT_LG_BEGIN, 0, FOR_STROKE};
    auto const before = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(sp_gradient_assign_stop_ink({}, ink), Result::NotApplicable);
    EXPECT_EQ(sp_gradient_assign_stop_ink({begin, end}, ink), Result::Ambiguous);
    EXPECT_EQ(sp_gradient_assign_stop_ink({begin, stroke}, ink), Result::Ambiguous);
    EXPECT_EQ(sp_gradient_assign_stop_ink({begin}, ink), Result::Conflict);
    EXPECT_EQ(sp_gradient_assign_stop_ink({{item, POINT_LG_MID, 5, FOR_FILL}}, ink), Result::Unsupported);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), before);

    // A name collision in a separate document swatch must also be caught
    // before cloning the shared gradient or adding a tint swatch.
    SpotInk::ensure(doc.get(), {"Wood", *Colors::Color::parse("#00ff00"), 1});
    auto const library = SpotInk::Ink{"Wood", *Colors::Color::parse("#ff0000"), .25};
    auto const with_swatch = sp_repr_save_buf(doc->getReprDoc());
    EXPECT_EQ(sp_gradient_assign_stop_ink({begin}, library), Result::Conflict);
    EXPECT_EQ(sp_repr_save_buf(doc->getReprDoc()), with_swatch);
}

TEST_F(GradientRenderingTest, AStopGivenAnotherColourLeavesItsInk)
{
    auto const stops = ink_stop("0", "Leaf", "device-cmyk(0.306 0 0.6 0)") +
                       ink_stop("1", "Plum", "lab(45.3 22.1 -31.7)");
    auto document = blend_document("CMYK", stops.c_str());
    ASSERT_TRUE(document);
    auto *gradient = blend_gradient(*document);
    auto *first = gradient->getFirstStop();
    auto *last = first->getNextStop();
    ASSERT_TRUE(SpotInk::read(first->getRepr()));
    ASSERT_TRUE(SpotInk::read(last->getRepr()));

    // Another opacity is no other colour, however the picker spells the ink's own.
    auto same = *Colors::Color::parse("device-cmyk(0.306 0 0.6 0)");
    same.setOpacity(0.4);
    first->setColor(same);
    ASSERT_TRUE(SpotInk::read(first->getRepr()));
    document->ensureUpToDate();
    EXPECT_NEAR(first->getColor().getOpacity(), 0.4, 1e-6);
    auto in_rgb = *last->getColor().converted(Colors::Space::Type::RGB);
    last->setColor(in_rgb);
    ASSERT_TRUE(SpotInk::read(last->getRepr()));

    first->setColor(*Colors::Color::parse("device-cmyk(0 1 1 0)"));
    document->ensureUpToDate();
    EXPECT_FALSE(SpotInk::read(first->getRepr()));
    EXPECT_FALSE(first->getAttribute("proof:ink"));
    auto const ramp = GradientRendering::ink_ramp(gradient);
    ASSERT_TRUE(ramp);
    EXPECT_EQ(ramp->inks.size(), 1u);
    EXPECT_NEAR(ramp->stops.front().process[1], 1, 1e-6);

    // One written past PROOF's own commands counts as its colour too.
    last->getRepr()->setAttribute("style", "stop-color:#00ff00;stop-opacity:1");
    document->ensureUpToDate();
    EXPECT_TRUE(SpotInk::recoloured(last->getRepr()));
    EXPECT_FALSE(SpotInk::read(last->getRepr()));
    EXPECT_FALSE(GradientRendering::ink_ramp(gradient));
}

TEST_F(GradientRenderingTest, AStopAddedBetweenTwoLeavesTheGradientAsItWas)
{
    auto const bent = [](std::string stop) {
        return stop.replace(stop.rfind("/>"), 2, " proof:gradient-midpoint=\"0.7\"/>");
    };
    auto const leaf = std::string("device-cmyk(0.306 0 0.6 0)");
    struct Case { char const *mode; std::string stops; bool ink; double most; };
    for (auto const &c : {
             // Two tints of an ink, an ink beside process colour, process colours, RGB.
             Case{"CMYK", bent(ink_stop("0", "Leaf", leaf.c_str())) + ink_stop("1", "Leaf", leaf.c_str(), "0.2"), true, 0.004},
             Case{"CMYK", bent(ink_stop("0", "Leaf", leaf.c_str())) + R"S(<stop offset="1" style="stop-color:device-cmyk(0 0.8 0 0)"/>)S", false, 0.06},
             Case{"CMYK", bent(R"S(<stop offset="0" style="stop-color:device-cmyk(1 0 0 0)"/>)S") +
                              R"S(<stop offset="1" style="stop-color:device-cmyk(0 0.8 0 0)"/>)S", false, 0.03},
             Case{"RGB", bent(R"S(<stop offset="0" style="stop-color:#ff0000"/>)S") +
                             R"S(<stop offset="1" style="stop-color:#0000ff;stop-opacity:0.5"/>)S", false, 0.03}}) {
        SCOPED_TRACE(c.stops);
        auto document = blend_document(c.mode, c.stops.c_str());
        ASSERT_TRUE(document);
        auto *gradient = blend_gradient(*document);
        auto const before = GradientRendering::canvas_vector(gradient);
        auto *stop = sp_gradient_add_stop_at(gradient, 0.5);
        ASSERT_TRUE(stop);
        document->ensureUpToDate();
        EXPECT_EQ(SpotInk::read(stop->getRepr()).has_value(), c.ink);
        if (c.ink) {
            EXPECT_NEAR(SpotInk::read(stop->getRepr())->tint, 1 - 0.8 * PerceptualGradient::blend_at(0.7, 0.5), 1e-4);
        }
        auto const after = GradientRendering::canvas_vector(gradient);
        for (double x : {0.0, 0.25, 0.5, 0.75, 1.0}) {
            auto const p = between_samples(before, x), q = between_samples(after, x);
            ASSERT_EQ(p.getSpace(), q.getSpace());
            for (unsigned k = 0; k < p.getSpace()->getComponentCount(); ++k) {
                EXPECT_NEAR(p.getValues()[k], q.getValues()[k], c.most) << x << " " << k;
            }
            EXPECT_NEAR(p.getOpacity(), q.getOpacity(), 0.03) << x;
        }
    }
}

TEST_F(GradientRenderingTest, GradientInkEditsUndoAndRedoTogether)
{
    auto stops = ink_stop("0", "Leaf", "device-cmyk(1 0 0 0)");
    stops.insert(stops.size() - 2, R"( proof:gradient-midpoint=".25" stop-opacity=".6")");
    stops += ink_stop("100%", "Leaf", "device-cmyk(1 0 0 0)", "0.2");
    auto doc = blend_document("CMYK", stops.c_str());
    ASSERT_TRUE(doc);
    auto *g = blend_gradient(*doc);
    auto const second = [g] { return g->getFirstStop()->getNextStop(); };
    auto const undo = [&] {
        EXPECT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
    };
    auto const redo = [&] {
        EXPECT_TRUE(DocumentUndo::redo(doc.get()));
        doc->ensureUpToDate();
    };
    ASSERT_TRUE(sp_gradient_add_stop_at(g, .25));
    doc->ensureUpToDate();
    // The right interval of the mirrored power retains its 25% midpoint.
    // The left reaches one quarter of the original blend at this fraction.
    double const left = (1 - std::pow(.75, std::log(.75) / std::log(.5))) / .25;
    auto const restored = [&] {
        auto const ink = SpotInk::read(second()->getRepr());
        ASSERT_TRUE(ink);
        EXPECT_NEAR(ink->tint, .6, 1e-5);
        EXPECT_NEAR(second()->getColor().getOpacity(), .8, 1e-5);
        EXPECT_NEAR(PerceptualGradient::midpoint(*g->getFirstStop()), left, 1e-5);
        EXPECT_NEAR(PerceptualGradient::midpoint(*second()), .25, 1e-5);
    };
    restored();
    undo();
    ASSERT_FALSE(second()->getNextStop());
    EXPECT_DOUBLE_EQ(PerceptualGradient::midpoint(*g->getFirstStop()), .25);
    redo();
    restored();

    sp_set_gradient_stop_color(doc.get(), second(), *Colors::Color::parse("#ff0000"));
    EXPECT_FALSE(SpotInk::read(second()->getRepr()));
    undo();
    restored();
    redo();
    EXPECT_FALSE(second()->getRepr()->attribute("proof:ink"));
    undo();
    auto const ink = SpotInk::read(g->getFirstStop()->getRepr());
    ASSERT_TRUE(ink);
    auto const new_colour = *Colors::Color::parse("device-cmyk(0 1 0 0)");
    EXPECT_EQ(SpotInk::redefine(doc.get(), *ink, new_colour), 3);
    DocumentUndo::done(doc.get(), RC_("Undo", "Edit ink"), "");
    doc->ensureUpToDate();
    restored();
    EXPECT_NEAR(second()->getColor()[1], .6, 1e-5);
    undo();
    restored();
    EXPECT_NEAR(second()->getColor()[0], .6, 1e-5);
    redo();
    EXPECT_NEAR(second()->getColor()[1], .6, 1e-5);

    sp_gradient_reverse_vector(g);
    DocumentUndo::done(doc.get(), RC_("Undo", "Reverse"), "");
    doc->ensureUpToDate();
    auto const reversed = [&] {
        auto const ramp = GradientRendering::ink_ramp(g);
        ASSERT_TRUE(ramp);
        ASSERT_EQ(ramp->stops.size(), 3u);
        EXPECT_DOUBLE_EQ(ramp->stops[0].offset, 0);
        EXPECT_NEAR(ramp->stops[0].tints[0], .2, 1e-5);
        EXPECT_NEAR(ramp->stops[0].midpoint, .75, 1e-5);
        EXPECT_NEAR(ramp->stops[1].offset, .75, 1e-5);
        EXPECT_NEAR(ramp->stops[1].midpoint, 1 - left, 1e-5);
    };
    reversed();
    undo();
    restored();
    redo();
    reversed();
}

TEST_F(GradientRenderingTest, PerceptualInsertionUsesTheRenderedColourAndOpacity)
{
    auto doc = blend_document("RGB",
        R"(<stop offset="0" stop-color="red" proof:gradient-midpoint=".25"/>)"
        R"(<stop offset="1" stop-color="blue" stop-opacity=".5"/>)", R"(proof:gradient-method="oklab")");
    ASSERT_TRUE(doc);
    auto *g = blend_gradient(*doc);
    auto const before = PerceptualGradient::rendering_vector(g);
    auto *added = sp_gradient_add_stop_at(g, .5);
    ASSERT_TRUE(added);
    doc->ensureUpToDate();
    auto const expected = at(before, .5);
    // The SVG stop can be written as hex even when the input was a named colour.
    auto const actual = added->getColor().converted(Colors::Space::Type::RGB);
    auto const rgb = expected.converted(Colors::Space::Type::RGB);
    ASSERT_TRUE(actual && rgb);
    for (int c = 0; c < 3; ++c) {
        EXPECT_NEAR((*actual)[c], (*rgb)[c], .005) << added->getColor().toString() << " vs " << expected.toString();
    }
    EXPECT_NEAR(added->getColor().getOpacity(), expected.getOpacity(), 1e-5);
}

TEST_F(GradientRenderingTest, ReversingAGradientTurnsItsMidpointsRound)
{
    auto document = blend_document("RGB",
        R"S(<stop offset="0" style="stop-color:#ff0000" proof:gradient-midpoint="0.8"/>)S"
        R"S(<stop offset="0.4" style="stop-color:#00ff00"/>)S"
        R"S(<stop offset="1" style="stop-color:#0000ff"/>)S");
    ASSERT_TRUE(document);
    sp_gradient_reverse_vector(blend_gradient(*document));
    document->ensureUpToDate();
    auto const midpoints = PerceptualGradient::midpoints(blend_gradient(*document));
    ASSERT_EQ(midpoints.size(), 3u);
    EXPECT_NEAR(midpoints[0], 0.5, 1e-9);
    EXPECT_NEAR(midpoints[1], 0.2, 1e-9);
    EXPECT_NEAR(blend_gradient(*document)->getFirstStop()->getNextStop()->offset, 0.6, 1e-6);
}

TEST_F(GradientRenderingTest, InksAreFoundWhenTheStopsDoNotReachTheEnds)
{
    // The vector adds a copy of the first stop at 0 and of the last at 1.
    auto const stops = ink_stop("0.2", "Leaf", "device-cmyk(0.306 0 0.6 0)") +
                       R"S(<stop offset="0.8" style="stop-color:device-cmyk(0 1 0 0)"/>)S";
    auto document = blend_document("CMYK", stops.c_str());
    ASSERT_TRUE(document);
    auto const vector = Inkscape::GradientRendering::canvas_vector(blend_gradient(*document));
    // Overprinted only between the two stops: 0 to 0.2 and 0.8 to 1 are flat.
    auto const &middle = at(vector, 0.5).getValues();
    EXPECT_NEAR(middle[1], 0.5, 1e-6);
    EXPECT_NEAR(middle[2], 0.3, 1e-6);
    EXPECT_NEAR(at(vector, 0).getValues()[2], 0.6, 1e-6);
    EXPECT_NEAR(at(vector, 1).getValues()[1], 1, 1e-6);
}

TEST(GradientPaintTest, OneWithNoStopsPaintsNothing)
{
    auto document = SPDocument::createNewDocFromMem(R"""(<svg xmlns="http://www.w3.org/2000/svg"><defs>
        <linearGradient id="full"><stop stop-color="#f00"/></linearGradient><radialGradient id="linked" href="#full"/>
        <linearGradient id="none"/><linearGradient id="chain" href="#none"/><radialGradient id="lost" href="#nowhere"/>
        <meshgradient id="mesh"/></defs></svg>)""");
    ASSERT_TRUE(document);
    auto const paints = [&](char const *id) { return cast<SPPaintServer>(document->getObjectById(id))->isValid(); };
    EXPECT_TRUE(paints("full"));
    EXPECT_TRUE(paints("linked"));
    EXPECT_FALSE(paints("none"));
    EXPECT_FALSE(paints("chain"));
    EXPECT_FALSE(paints("lost"));
    EXPECT_TRUE(paints("mesh")); // It has patches instead.
}

TEST(GradientPaintTest, SmoothMeshKeepsItsInks)
{
    auto document = SPDocument::createNewDocFromMem(R"""(<svg xmlns="http://www.w3.org/2000/svg"><defs>
        <meshgradient id="mesh" type="bicubic" gradientUnits="userSpaceOnUse" x="0" y="0"><meshrow><meshpatch>
        <stop path="l 10,0" style="stop-color:device-cmyk(0 0 0 0)"/><stop path="l 0,10" style="stop-color:device-cmyk(0 0 0 1)"/>
        <stop path="l -10,0" style="stop-color:device-cmyk(0 0 0 0.5)"/><stop path="l 0,-10" style="stop-color:device-cmyk(0 0 0 1)"/>
        </meshpatch></meshrow></meshgradient></defs></svg>)""");
    ASSERT_TRUE(document);
    auto *mesh = cast<SPMeshGradient>(document->getObjectById("mesh"));
    mesh->ensureArray();
    ASSERT_EQ(mesh->array.patch_rows(), 1u);
    auto const space = mesh->array.nodes[0][0]->color->getSpace();
    auto &smooth = mesh->drawnArray(space);
    ASSERT_EQ(smooth.patch_rows(), 8u);
    for (unsigned i = 0; i <= 8; ++i) {
        for (unsigned j = 0; j <= 8; ++j) {
            auto const &color = *smooth.nodes[3 * i][3 * j]->color;
            ASSERT_EQ(color.getSpace(), space);
            for (unsigned ink : {0, 1, 2}) EXPECT_EQ(color[ink], 0) << i << " " << j;
        }
    }
    EXPECT_NEAR((*smooth.nodes[0][24]->color)[3], 1, 1e-6);
    EXPECT_NEAR((*smooth.nodes[24][24]->color)[3], 0.5, 1e-6);
}

TEST_F(GradientRenderingTest, PdfOutputDrawsAnInkBesideProcessAsTheCanvasDoes)
{
    // An ink beside process colour: the same overprinted samples, so a page that has no plate for
    // the ink looks as the canvas does.
    auto const stops = ink_stop("0", "Leaf", "device-cmyk(0.306 0 0.6 0)") +
                       R"S(<stop offset="1" style="stop-color:device-cmyk(0 0.666 0.743 0.321)"/>)S";
    auto document = blend_document("CMYK", stops.c_str());
    ASSERT_TRUE(document);
    auto const gradient = blend_gradient(*document);
    auto const pdf = Inkscape::GradientRendering::pdf_vector(gradient);
    auto const canvas = Inkscape::GradientRendering::canvas_vector(gradient);
    ASSERT_EQ(pdf.stops.size(), canvas.stops.size());
    EXPECT_NEAR(at(pdf, 0.5).getValues()[2], at(canvas, 0.5).getValues()[2], 1e-12);

    // Process stops alone: the stops themselves; a CMYK shading blends in CMYK by itself.
    auto plain = blend_document("CMYK", PROCESS_STOPS);
    ASSERT_TRUE(plain);
    EXPECT_EQ(Inkscape::GradientRendering::pdf_vector(blend_gradient(*plain)).stops.size(), 2u);
}

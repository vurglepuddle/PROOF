// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Multiindex container for selection
 *
 * Authors:
 *   Adrian Boguszewski
 *
 * Copyright (C) 2016 Adrian Boguszewski
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */
#include <gtest/gtest.h>
#include <doc-per-case-test.h>
#include <colors/color.h>
#include <document-undo.h>
#include <style.h>
#include <src/object/sp-clippath.h>
#include <src/enums.h>
#include <src/object/clip-actions.h>
#include <src/object/sp-factory.h>
#include <src/object/sp-marker.h>
#include <src/object/sp-mask.h>
#include <src/object/sp-rect.h>
#include <src/object/sp-path.h>
#include <src/object/sp-use.h>
#include <src/object/sp-root.h>
#include <src/object/object-set.h>
#include <src/preferences.h>
#include <xml/node.h>
#include <src/xml/text-node.h>
#include <src/xml/simple-document.h>
//#include <unistd.h>
#include <2geom/transforms.h>
using namespace Inkscape;
using namespace Inkscape::XML;

class ObjectSetTest: public DocPerCaseTest {
public:
    ObjectSetTest() {
        auto *const _doc = this->_doc.get();
        N = _doc->getRoot()->children.size();

        A = new SPObject();
        B = new SPObject();
        C = new SPObject();
        D = new SPObject();
        E = new SPObject();
        F = new SPObject();
        G = new SPObject();
        H = new SPObject();
        X = new SPObject();
        set = new ObjectSet(_doc);
        set2 = new ObjectSet(_doc);
        auto sd = _doc->getReprDoc();
        auto xt = new TextNode(Util::share_string("x"), sd);
        auto ht = new TextNode(Util::share_string("h"), sd);
        auto gt = new TextNode(Util::share_string("g"), sd);
        auto ft = new TextNode(Util::share_string("f"), sd);
        auto et = new TextNode(Util::share_string("e"), sd);
        auto dt = new TextNode(Util::share_string("d"), sd);
        auto ct = new TextNode(Util::share_string("c"), sd);
        auto bt = new TextNode(Util::share_string("b"), sd);
        auto at = new TextNode(Util::share_string("a"), sd);
        X->invoke_build(_doc, xt, 0);
        H->invoke_build(_doc, ht, 0);
        G->invoke_build(_doc, gt, 0);
        F->invoke_build(_doc, ft, 0);
        E->invoke_build(_doc, et, 0);
        D->invoke_build(_doc, dt, 0);
        C->invoke_build(_doc, ct, 0);
        B->invoke_build(_doc, bt, 0);
        A->invoke_build(_doc, at, 0);
        
        //create 3 rects at root of document
        Inkscape::XML::Node *repr = _doc->getReprDoc()->createElement("svg:rect");
        _doc->getRoot()->appendChild(repr);
        r1.reset(cast<SPRect>(_doc->getObjectByRepr(repr)));
        repr = _doc->getReprDoc()->createElement("svg:rect");
        _doc->getRoot()->appendChild(repr);
        r2.reset(cast<SPRect>(_doc->getObjectByRepr(repr)));
        repr = _doc->getReprDoc()->createElement("svg:rect");
        _doc->getRoot()->appendChild(repr);
        r3.reset(cast<SPRect>(_doc->getObjectByRepr(repr)));
        EXPECT_EQ(N + 3, _doc->getRoot()->children.size());// defs, namedview, and those three rects.
        r1->x = r1->y = r2->x = r2->y = r3->x = r3->y = 0;
        r1->width = r1->height = r2->width = r2->height = r3->width = r3->height = 10;
        r1->set_shape();
        r2->set_shape();
        r3->set_shape();

    }
    ~ObjectSetTest() override {
        delete set;
        delete set2;
        delete X;
        delete H;
        delete G;
        delete F;
        delete E;
        delete D;
        delete C;
        delete B;
        delete A;
    }
    SPObject* A;
    SPObject* B;
    SPObject* C;
    SPObject* D;
    SPObject* E;
    SPObject* F;
    SPObject* G;
    SPObject* H;
    SPObject* X;
    std::unique_ptr<SPRect> r1;
    std::unique_ptr<SPRect> r2;
    std::unique_ptr<SPRect> r3;
    ObjectSet* set;
    ObjectSet* set2;
    int N; //!< Number of root children in default document
};

bool containsClone(ObjectSet* set) {
    for (auto it : set->items()) {
        if (is<SPUse>(it)) {
            return true;
        }
        if (is<SPGroup>(it)) {
            ObjectSet tmp_set(set->document());
            std::vector<SPObject*> c = it->childList(false);
            tmp_set.setList(c);
            if (containsClone(&tmp_set)) {
                return true;
            }
        }
    }
    return false;
}

TEST_F(ObjectSetTest, Basics) {
    EXPECT_EQ(0, set->size());
    set->add(A);
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(set->includes(A));
    EXPECT_TRUE(set->includes(A->getRepr()));
    set->add(B);
    set->add(C);
    EXPECT_EQ(3, set->size());
    EXPECT_TRUE(set->includes(B));
    EXPECT_TRUE(set->includes(C));
    EXPECT_FALSE(set->includes(D));
    EXPECT_FALSE(set->includes(D->getRepr()));
    EXPECT_FALSE(set->includes(X));
    EXPECT_FALSE(set->includes((SPObject*)nullptr));
    EXPECT_FALSE(set->includes((Inkscape::XML::Node*)nullptr));
    set->remove(A);
    EXPECT_EQ(2, set->size());
    EXPECT_FALSE(set->includes(A));
    set->clear();
    EXPECT_EQ(0, set->size());
    bool resultNull = set->add((SPObject*)nullptr);
    EXPECT_FALSE(resultNull);
    EXPECT_EQ(0, set->size());
    bool resultNull2 = set->remove(nullptr);
    EXPECT_FALSE(resultNull2);
}

TEST_F(ObjectSetTest, Advanced) {
    set->add(A);
    set->add(B);
    set->add(C);
    EXPECT_TRUE(set->includes(C));
    set->toggle(C);
    EXPECT_EQ(2, set->size());
    EXPECT_FALSE(set->includes(C));
    set->toggle(D);
    EXPECT_EQ(3, set->size());
    EXPECT_TRUE(set->includes(D));
    set->toggle(D);
    EXPECT_EQ(2, set->size());
    EXPECT_FALSE(set->includes(D));
    EXPECT_EQ(nullptr, set->single());
    set->set(X);
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(set->includes(X));
    EXPECT_EQ(X, set->single());
    EXPECT_FALSE(set->isEmpty());
    set->clear();
    EXPECT_TRUE(set->isEmpty());
    std::vector<SPObject*> list1 {A, B, C, D};
    std::vector<SPObject*> list2 {E, F};
    set->addList(list1);
    EXPECT_EQ(4, set->size());
    set->addList(list2);
    EXPECT_EQ(6, set->size());
    EXPECT_TRUE(set->includes(A));
    EXPECT_TRUE(set->includes(B));
    EXPECT_TRUE(set->includes(C));
    EXPECT_TRUE(set->includes(D));
    EXPECT_TRUE(set->includes(E));
    EXPECT_TRUE(set->includes(F));
    set->setList(list2);
    EXPECT_EQ(2, set->size());
    EXPECT_TRUE(set->includes(E));
    EXPECT_TRUE(set->includes(F));
}

TEST_F(ObjectSetTest, Items) {
    // cannot test smallestItem and largestItem functions due to too many dependencies
    // uncomment if the problem is fixed

    SPRect* rect10x100 = &*r1;
    rect10x100->x = rect10x100->x = 0;
    rect10x100->width = 10;
    rect10x100->height = 100;
    rect10x100->set_shape();

    SPRect* rect20x40 = &*r2;
    rect20x40->x = rect20x40->x = 0;
    rect20x40->width = 20;
    rect20x40->height = 40;
    rect20x40->set_shape();

    SPRect* rect30x30 = &*r3;
    rect30x30->x = rect30x30->x = 0;
    rect30x30->width = 30;
    rect30x30->height = 30;
    rect30x30->set_shape();
    
    
    set->add(rect10x100);
    EXPECT_EQ(rect10x100, set->singleItem());
    EXPECT_EQ(rect10x100->getRepr(), set->singleRepr());
    set->add(rect20x40);
    EXPECT_EQ(nullptr, set->singleItem());
    EXPECT_EQ(nullptr, set->singleRepr());
    set->add(rect30x30);
    EXPECT_EQ(3, set->size());
    EXPECT_EQ(rect10x100, set->smallestItem(ObjectSet::CompareSize::HORIZONTAL));
    EXPECT_EQ(rect30x30, set->smallestItem(ObjectSet::CompareSize::VERTICAL));
    EXPECT_EQ(rect20x40, set->smallestItem(ObjectSet::CompareSize::AREA));
    EXPECT_EQ(rect30x30, set->largestItem(ObjectSet::CompareSize::HORIZONTAL));
    EXPECT_EQ(rect10x100, set->largestItem(ObjectSet::CompareSize::VERTICAL));
    EXPECT_EQ(rect10x100, set->largestItem(ObjectSet::CompareSize::AREA));
}

TEST_F(ObjectSetTest, Ranges) {
    std::vector<SPObject*> objs {A, D, B, E, C, F};
    set->add(objs.begin() + 1, objs.end() - 1);
    EXPECT_EQ(4, set->size());
    auto it = set->objects().begin();
    EXPECT_EQ(D, *it++);
    EXPECT_EQ(B, *it++);
    EXPECT_EQ(E, *it++);
    EXPECT_EQ(C, *it++);
    EXPECT_EQ(set->objects().end(), it);
    SPObject* rect1 = SPFactory::createObject("svg:rect");
    SPObject* rect2 = SPFactory::createObject("svg:rect");
    SPObject* rect3 = SPFactory::createObject("svg:rect");
    set->add(rect1);
    set->add(rect2);
    set->add(rect3);
    EXPECT_EQ(7, set->size());
    auto xmlNodes = set->xmlNodes();
    auto xmlNode = xmlNodes.begin();
    EXPECT_EQ(3, std::ranges::distance(set->xmlNodes()));
    EXPECT_EQ(rect1->getRepr(), *xmlNode++);
    EXPECT_EQ(rect2->getRepr(), *xmlNode++);
    EXPECT_EQ(rect3->getRepr(), *xmlNode++);
    EXPECT_EQ(xmlNodes.end(), xmlNode);
    auto items = set->items();
    auto item = items.begin();
    EXPECT_EQ(3, std::ranges::distance(set->items()));
    EXPECT_EQ(rect1, *item++);
    EXPECT_EQ(rect2, *item++);
    EXPECT_EQ(rect3, *item++);
    EXPECT_EQ(items.end(), item);
}

TEST_F(ObjectSetTest, Autoremoving) {
    set->add(A);
    EXPECT_TRUE(set->includes(A));
    EXPECT_EQ(1, set->size());
    A->releaseReferences();
    EXPECT_EQ(0, set->size());
}

TEST_F(ObjectSetTest, BasicDescendants) {
    A->attach(B, nullptr);
    B->attach(C, nullptr);
    A->attach(D, nullptr);
    bool resultB = set->add(B);
    bool resultB2 = set->add(B);
    EXPECT_TRUE(resultB);
    EXPECT_FALSE(resultB2);
    EXPECT_TRUE(set->includes(B));
    bool resultC = set->add(C);
    EXPECT_FALSE(resultC);
    EXPECT_FALSE(set->includes(C));
    EXPECT_EQ(1, set->size());
    bool resultA = set->add(A);
    EXPECT_TRUE(resultA);
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(set->includes(A));
    EXPECT_FALSE(set->includes(B));
}

TEST_F(ObjectSetTest, AdvancedDescendants) {
    A->attach(B, nullptr);
    A->attach(C, nullptr);
    A->attach(X, nullptr);
    B->attach(D, nullptr);
    B->attach(E, nullptr);
    C->attach(F, nullptr);
    C->attach(G, nullptr);
    C->attach(H, nullptr);
    set->add(A);
    bool resultF = set->remove(F);
    EXPECT_TRUE(resultF);
    EXPECT_EQ(4, set->size());
    EXPECT_FALSE(set->includes(F));
    EXPECT_TRUE(set->includes(B));
    EXPECT_TRUE(set->includes(G));
    EXPECT_TRUE(set->includes(H));
    EXPECT_TRUE(set->includes(X));
    bool resultF2 = set->add(F);
    EXPECT_TRUE(resultF2);
    EXPECT_EQ(5, set->size());
    EXPECT_TRUE(set->includes(F));
}

TEST_F(ObjectSetTest, Removing) {
    A->attach(B, nullptr);
    A->attach(C, nullptr);
    A->attach(X, nullptr);
    B->attach(D, nullptr);
    B->attach(E, nullptr);
    C->attach(F, nullptr);
    C->attach(G, nullptr);
    C->attach(H, nullptr);
    bool removeH = set->remove(H);
    EXPECT_FALSE(removeH);
    set->add(A);
    bool removeX = set->remove(X);
    EXPECT_TRUE(removeX);
    EXPECT_EQ(2, set->size());
    EXPECT_TRUE(set->includes(B));
    EXPECT_TRUE(set->includes(C));
    EXPECT_FALSE(set->includes(X));
    EXPECT_FALSE(set->includes(A));
    bool removeX2 = set->remove(X);
    EXPECT_FALSE(removeX2);
    EXPECT_EQ(2, set->size());
    bool removeA = set->remove(A);
    EXPECT_FALSE(removeA);
    EXPECT_EQ(2, set->size());
    bool removeC = set->remove(C);
    EXPECT_TRUE(removeC);
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(set->includes(B));
    EXPECT_FALSE(set->includes(C));
}

TEST_F(ObjectSetTest, TwoSets) {
    A->attach(B, nullptr);
    A->attach(C, nullptr);
    set->add(A);
    set2->add(A);
    EXPECT_EQ(1, set->size());
    EXPECT_EQ(1, set2->size());
    set->remove(B);
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(set->includes(C));
    EXPECT_EQ(1, set2->size());
    EXPECT_TRUE(set2->includes(A));
    C->releaseReferences();
    EXPECT_EQ(0, set->size());
    EXPECT_EQ(1, set2->size());
    EXPECT_TRUE(set2->includes(A));
}

TEST_F(ObjectSetTest, SetRemoving) {
    ObjectSet *objectSet = new ObjectSet(_doc.get());
    A->attach(B, nullptr);
    objectSet->add(A);
    objectSet->add(C);
    EXPECT_EQ(2, objectSet->size());
    delete objectSet;
    EXPECT_STREQ(nullptr, A->getId());
    EXPECT_STREQ(nullptr, C->getId());
}

TEST_F(ObjectSetTest, Delete) {
    //we cannot use the same item as in other tests since it will be freed at the test destructor

    EXPECT_EQ(_doc->getRoot(), r1->parent);
    set->add(r1.get());
    set->deleteItems();
    r1.release();
    EXPECT_EQ(0, set->size());
    //EXPECT_EQ(nullptr, r1->parent);
}

TEST_F(ObjectSetTest, Ops) {
    set->add(r1.get());
    set->add(r2.get());
    set->add(r3.get());
    set->duplicate();
    EXPECT_EQ(N + 6, _doc->getRoot()->children.size());// defs, namedview, and those 3x2 rects.
    EXPECT_EQ(3, set->size());
    EXPECT_FALSE(set->includes(r1.get()));
    set->deleteItems();
    EXPECT_TRUE(set->isEmpty());
    set->add(r1.get());
    set->add(r2.get());
    set->add(r3.get());
    set->group();//r1-3 are now invalid (grouping makes copies)
    r1.release();
    r2.release();
    r3.release();
    EXPECT_EQ(N + 1, _doc->getRoot()->children.size());
    EXPECT_EQ(1, set->size());
    set->ungroup();
    EXPECT_EQ(N + 3, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    /* Uncomment this when toNextLayer is made desktop-independent
    set->group();
    set2->add(set->singleItem()->childList(false)[0]);
    EXPECT_EQ(3, set->singleItem()->children.size());
    EXPECT_EQ(4, _doc->getRoot()->children.size());
    set2->popFromGroup();
    EXPECT_EQ(2, set->singleItem()->children.size());
    EXPECT_EQ(5, _doc->getRoot()->children.size());
    set->ungroup();
    set->add(set2->singleItem());
    */
    set->clone();
    EXPECT_EQ(N + 6, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    EXPECT_TRUE(is<SPUse>(set->items().front()));
    EXPECT_FALSE(is<SPRect>(set->items().front()));
    set->unlink();
    EXPECT_EQ(N + 6, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    EXPECT_FALSE(is<SPUse>(set->items().front()));
    EXPECT_TRUE(is<SPRect>(set->items().front()));
    set->clone(); //creates 3 clones
    set->clone(); //creates 3 clones of clones
    EXPECT_EQ(N + 12, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    EXPECT_TRUE(is<SPUse>(cast_unsafe<SPUse>(set->items().front())->get_original())); // original is a Use
    set->unlink(); //clone of clone of rect -> rect
    EXPECT_FALSE(is<SPUse>(set->items().front()));
    EXPECT_TRUE(is<SPRect>(set->items().front()));
    set->clone();
    set->set(set->items().front());
    set->cloneOriginal();//get clone original
    EXPECT_EQ(N + 15, _doc->getRoot()->children.size());
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(is<SPRect>(set->items().front()));
    //let's stop here.
    // TODO: write a hundred more tests to check clone (non-)displacement when grouping, ungrouping and unlinking...
    TearDownTestCase();
    SetUpTestCase();
}

TEST_F(ObjectSetTest, unlinkRecursiveBasic) {
    // This is the same as the test (ObjectSetTest, Ops), but with unlinkRecursive instead of unlink.
    set->set(r1.get());
    set->add(r2.get());
    set->add(r3.get());
    EXPECT_FALSE(containsClone(set));
    set->duplicate();
    EXPECT_FALSE(containsClone(set));
    EXPECT_EQ(N + 6, _doc->getRoot()->children.size());// defs, namedview, and those 3x2 rects.
    EXPECT_EQ(3, set->size());
    EXPECT_FALSE(set->includes(r1.get()));
    set->deleteItems();
    EXPECT_FALSE(containsClone(set));
    EXPECT_TRUE(set->isEmpty());
    set->add(r1.get());
    set->add(r2.get());
    set->add(r3.get());
    EXPECT_FALSE(containsClone(set));
    set->group();//r1-3 are now invalid (grouping makes copies)
    r1.release();
    r2.release();
    r3.release();
    EXPECT_FALSE(containsClone(set));
    EXPECT_EQ(N + 1, _doc->getRoot()->children.size());
    EXPECT_EQ(1, set->size());
    set->ungroup();
    EXPECT_FALSE(containsClone(set));
    EXPECT_EQ(N + 3, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    /* Uncomment this when toNextLayer is made desktop-independent
    set->group();
    set2->add(set->singleItem()->childList(false)[0]);
    EXPECT_EQ(3, set->singleItem()->children.size());
    EXPECT_EQ(4, _doc->getRoot()->children.size());
    set2->popFromGroup();
    EXPECT_EQ(2, set->singleItem()->children.size());
    EXPECT_EQ(5, _doc->getRoot()->children.size());
    set->ungroup();
    set->add(set2->singleItem());
    */
    set->clone();
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(N + 6, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    EXPECT_TRUE(is<SPUse>(set->items().front()));
    EXPECT_FALSE(is<SPRect>(set->items().front()));
    set->unlinkRecursive(false, true);
    EXPECT_FALSE(containsClone(set));
    EXPECT_EQ(N + 6, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    EXPECT_FALSE(is<SPUse>(set->items().front()));
    EXPECT_TRUE(is<SPRect>(set->items().front()));
    set->clone(); //creates 3 clones
    EXPECT_TRUE(containsClone(set));
    set->clone(); //creates 3 clones of clones
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(N + 12, _doc->getRoot()->children.size());
    EXPECT_EQ(3, set->size());
    EXPECT_TRUE(is<SPUse>(cast_unsafe<SPUse>(set->items().front())->get_original())); // original is a Use
    set->unlinkRecursive(false, true); //clone of clone of rect -> rect
    EXPECT_FALSE(containsClone(set));
    EXPECT_FALSE(is<SPUse>(set->items().front()));
    EXPECT_TRUE(is<SPRect>(set->items().front()));
    set->clone();
    EXPECT_TRUE(containsClone(set));
    set->set(set->items().front());
    set->cloneOriginal();//get clone original
    EXPECT_EQ(N + 15, _doc->getRoot()->children.size());
    EXPECT_EQ(1, set->size());
    EXPECT_TRUE(is<SPRect>(set->items().front()));
    TearDownTestCase();
    SetUpTestCase();
}

TEST_F(ObjectSetTest, unlinkRecursiveAdvanced) {
    set->set(r1.get());
    set->add(r2.get());
    set->add(r3.get());
    set->group();//r1-3 are now invalid (grouping makes copies)
    r1.release();
    r2.release();
    r3.release();
    EXPECT_FALSE(containsClone(set));
    EXPECT_EQ(1, set->size());
    SPItem* original = set->singleItem();
    set->clone();
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(1, set->size());
    set->add(original);
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(2, set->size());
    set->group();
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(1, set->size());
    original = set->singleItem();
    set->clone();
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(1, set->size());
    set->add(original);
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(2, set->size());
    set->group();
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(1, set->size());
    original = set->singleItem();
    set->clone();
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(1, set->size());
    set->add(original);
    EXPECT_TRUE(containsClone(set));
    EXPECT_EQ(2, set->size());
    set->unlinkRecursive(false, true);
    EXPECT_FALSE(containsClone(set));
    EXPECT_EQ(2, set->size());

    TearDownTestCase();
    SetUpTestCase();
}

TEST_F(ObjectSetTest, ZOrder) {
    //sp_object_compare_position_bool == true iff "r1<r2" iff r1 is "before" r2 in the file, ie r1 is lower than r2
    EXPECT_TRUE(sp_object_compare_position_bool(r1.get(),r2.get()));
    EXPECT_TRUE(sp_object_compare_position_bool(r2.get(),r3.get()));
    EXPECT_TRUE(sp_object_compare_position_bool(r1.get(),r3.get()));
    EXPECT_FALSE(sp_object_compare_position_bool(r2.get(),r1.get()));
    EXPECT_FALSE(sp_object_compare_position_bool(r3.get(),r1.get()));
    EXPECT_FALSE(sp_object_compare_position_bool(r3.get(),r2.get()));
    //1 2 3
    set->set(r2.get());
    set->raise();
    //1 3 2
    EXPECT_TRUE(sp_object_compare_position_bool(r1.get(),r3.get()));
    EXPECT_TRUE(sp_object_compare_position_bool(r3.get(),r2.get()));//!
    set->set(r3.get());
    set->lower();
    //3 1 2
    EXPECT_TRUE(sp_object_compare_position_bool(r3.get(),r1.get()));
    EXPECT_TRUE(sp_object_compare_position_bool(r1.get(),r2.get()));
    set->raiseToTop();
    //1 2 3
    EXPECT_TRUE(sp_object_compare_position_bool(r1.get(),r2.get()));
    EXPECT_TRUE(sp_object_compare_position_bool(r2.get(),r3.get()));
    set->lowerToBottom();
    //3 1 2
    EXPECT_TRUE(sp_object_compare_position_bool(r3.get(),r1.get()));
    EXPECT_TRUE(sp_object_compare_position_bool(r1.get(),r2.get()));
}

TEST_F(ObjectSetTest, Combine) {
    set->add(r1.get());
    set->add(r2.get());
    set->combine();
    r1.release();
    r2.release();
    EXPECT_EQ(1, set->size());
    EXPECT_EQ(N + 2, _doc->getRoot()->children.size());
    set->breakApart();
    EXPECT_EQ(2, set->size());
    EXPECT_EQ(N + 3, _doc->getRoot()->children.size());
    set->deleteItems();
    set->set(r3.get());
    set->toCurves();
    r3.release();
    auto x = set->singleItem();
    EXPECT_TRUE(is<SPPath>(x));
    EXPECT_FALSE(is<SPRect>(x));
    set->deleteItems();
}

TEST_F(ObjectSetTest, Moves) {
    set->add(r1.get());
    set->moveRelative(15,15);
    EXPECT_EQ(15,r1->x.value);
    Geom::Point p(20,20);
    Geom::Scale s(2);
    set->scaleRelative(p,s);
    EXPECT_EQ(10,r1->x.value);
    EXPECT_EQ(20,r1->width.value);
    set->toCurves();
    r1.release();
    auto x = set->singleItem();
    EXPECT_EQ(20,(*(x->documentVisualBounds()))[0].extent());
    set->rotateRelative(*set->center(), 180);
    EXPECT_EQ(20,(*(x->documentVisualBounds()))[0].extent());
    set->deleteItems();
}

TEST_F(ObjectSetTest, toMarker) {
    r1->x = 12;
    r1->y = 34;
    r1->width = 56;
    r1->height = 78;
    r1->set_shape();
    r1->updateRepr();

    r2->x = 6;
    r2->y = 7;
    r2->width = 8;
    r2->height = 9;
    r2->set_shape();
    r2->updateRepr();

    r3->x = 10;
    r3->y = 10;
    r3->width = 10;
    r3->height = 10;
    r3->set_shape();
    r3->updateRepr();

    // add rects to set in different order than they appear in the document,
    // to verify selection order independence.
    set->set(r1.get());
    set->add(r3.get());
    set->add(r2.get());
    set->toMarker();

    // original items got deleted
    r1.release();
    r2.release();
    r3.release();

    auto markers = _doc->getObjectsByElement("marker");
    ASSERT_EQ(markers.size(), 1);

    auto marker = cast<SPMarker>(markers[0]);
    ASSERT_NE(marker, nullptr);

    EXPECT_FLOAT_EQ(marker->refX.computed, 31);
    EXPECT_FLOAT_EQ(marker->refY.computed, 52.5);
    EXPECT_FLOAT_EQ(marker->markerWidth.computed, 62);
    EXPECT_FLOAT_EQ(marker->markerHeight.computed, 105);

    auto markerchildren = marker->childList(false);
    ASSERT_EQ(markerchildren.size(), 3);

    auto *markerrect1 = cast<SPRect>(markerchildren[0]);
    auto *markerrect2 = cast<SPRect>(markerchildren[1]);

    ASSERT_NE(markerrect1, nullptr);
    ASSERT_NE(markerrect2, nullptr);

    EXPECT_FLOAT_EQ(markerrect1->x.value, 6);
    EXPECT_FLOAT_EQ(markerrect1->y.value, 27);
    EXPECT_FLOAT_EQ(markerrect1->width.value, 56);
    EXPECT_FLOAT_EQ(markerrect1->height.value, 78);

    EXPECT_FLOAT_EQ(markerrect2->x.value, 0);
    EXPECT_FLOAT_EQ(markerrect2->y.value, 0);
    EXPECT_FLOAT_EQ(markerrect2->width.value, 8);
    EXPECT_FLOAT_EQ(markerrect2->height.value, 9);
}

// What a clone shows goes away with it. Selecting it with the clone left the next
// command an object that no longer existed.
TEST_F(ObjectSetTest, LookupsLeaveOutWhatClonesShow)
{
    auto doc = SPDocument::createNewDocFromMem(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='200' height='200'>"
        "<rect id='o' class='kind' width='20' height='20'/><use id='u' class='kind' xlink:href='#o' x='30'/>"
        "<use id='v' class='kind' xlink:href='#u' y='30'/></svg>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    EXPECT_EQ(doc->getObjectsByElement("use").size(), 2u);
    EXPECT_EQ(doc->getObjectsByElement("rect").size(), 1u);
    EXPECT_EQ(doc->getObjectsByClass("kind").size(), 3u);
    EXPECT_EQ(doc->getObjectsBySelector(".kind").size(), 3u);

    ObjectSet clones(doc.get());
    for (auto object : doc->getObjectsByElement("use")) clones.add(object);
    clones.unlink(true, true);
    doc->ensureUpToDate();
    EXPECT_FALSE(is<SPUse>(doc->getObjectById("u")));
    EXPECT_TRUE(doc->getObjectById("v"));
}

namespace {

/// Where an outline's corners are.
std::vector<Geom::Point> corners(Geom::PathVector const &outline)
{
    std::vector<Geom::Point> out;
    for (auto const &path : outline) {
        for (auto const &curve : path) out.push_back(curve.initialPoint());
    }
    return out;
}

void expect_corners(std::vector<Geom::Point> const &now, std::vector<Geom::Point> const &was)
{
    ASSERT_FALSE(was.empty());
    ASSERT_EQ(now.size(), was.size());
    for (std::size_t i = 0; i < was.size(); ++i) {
        EXPECT_NEAR(now[i].x(), was[i].x(), 1e-3) << i;
        EXPECT_NEAR(now[i].y(), was[i].y(), 1e-3) << i;
    }
}

/// What a clip lets through of an item, in the document.
std::vector<Geom::Point> clip_corners(SPItem const &item)
{
    auto const clip = item.getClipObject();
    return clip ? corners(clip->getPathVector(item.geometricBounds(), item.i2doc_affine())) : std::vector<Geom::Point>{};
}

/// The one path a release put in the selection with its item, or null.
SPPath *released_path(ObjectSet &chosen, SPItem const *item)
{
    SPPath *path = nullptr;
    for (auto other : chosen.items()) {
        if (other != item) path = cast<SPPath>(other);
    }
    return chosen.size() == 2 ? path : nullptr;
}

std::string const svg_start = "<svg xmlns='http://www.w3.org/2000/svg' width='400' height='300'>";
// A frame of its own for the item, in a group with another: the order of all of them matters.
std::string const in_group = "<g transform='translate(30 20) scale(2 1)'>";
std::string const item_start = " id='item' transform='translate(40 10) rotate(90) scale(1 2)' ";

} // namespace

// A clip draws its shapes through its own transform and, where it is measured in the item's box,
// through that. Released, they have to be where they were drawn.
TEST_F(ObjectSetTest, ReleasedClipStaysWhereItWasDrawn)
{
    struct Case
    {
        char const *name, *clip, *shape;
        Geom::Point start; ///< Where the shape's first corner is in the document, worked out by hand.
    };
    for (auto const &c : {
             Case{"user space", "clipPathUnits='userSpaceOnUse' transform='translate(9 4) rotate(90) scale(2 .5)'",
                  "transform='translate(3 8) skewX(20)' d='M0 0H20V6L5 14Z'", {70, 35}},
             Case{"object box", "clipPathUnits='objectBoundingBox' transform='translate(.1 .2) rotate(90) scale(.5 .4)'",
                  "transform='translate(.1 .05) skewX(20)' d='M0 0H1V.4L.3 .8Z'", {50, 44.8}},
             Case{"no transform of its own", "clipPathUnits='userSpaceOnUse'",
                  "transform='translate(3 8) skewX(20)' d='M0 0H20V6L5 14Z'", {78, 33}}}) {
        for (bool shared : {false, true}) {
            SCOPED_TRACE(std::string(c.name) + (shared ? ", shared" : ""));
            auto doc = SPDocument::createNewDocFromMem(
                svg_start + "<defs><clipPath id='clip' " + c.clip + "><path fill='#336699' " + c.shape + "/></clipPath></defs>" +
                in_group + "<rect" + item_start + "x='10' y='5' width='60' height='40' clip-path='url(#clip)'/></g>" +
                (shared ? "<rect id='other' transform='rotate(10)' x='200' y='50' width='30' height='70' clip-path='url(#clip)'/>" : "") +
                "</svg>");
            ASSERT_TRUE(doc);
            DocumentUndo::setUndoSensitive(doc.get(), true);
            DocumentUndo::done(doc.get(), RC_("Undo", "Prepare clip"), "");
            doc->ensureUpToDate();
            auto item = cast<SPItem>(doc->getObjectById("item"));
            ASSERT_TRUE(item && item->getClipObject());
            auto const drawn = clip_corners(*item);
            ASSERT_FALSE(drawn.empty());
            EXPECT_NEAR(drawn[0].x(), c.start.x(), 1e-3);
            EXPECT_NEAR(drawn[0].y(), c.start.y(), 1e-3);
            auto const paint = item->getClipObject()->firstChild()->style->fill.getColor().toString();
            auto const other = cast<SPItem>(doc->getObjectById("other"));
            auto const other_drawn = other ? clip_corners(*other) : std::vector<Geom::Point>{};

            ObjectSet chosen(doc.get());
            chosen.add(item);
            chosen.unsetMask(true, true, true);
            DocumentUndo::done(doc.get(), RC_("Undo", "Release clipping path"), "");
            doc->ensureUpToDate();
            EXPECT_FALSE(item->getClipObject());
            auto const path = released_path(chosen, item);
            ASSERT_TRUE(path && path->curve());
            EXPECT_EQ(path->parent, item->parent);
            expect_corners(corners(*path->curve() * path->i2doc_affine()), drawn);
            ASSERT_TRUE(path->style->fill.isColor());
            EXPECT_EQ(path->style->fill.getColor().toString(), paint);
            // Only a clip that nothing else uses goes, and what else uses it is clipped as before.
            EXPECT_EQ(bool(doc->getObjectById("clip")), shared);
            if (shared) {
                ASSERT_TRUE(other);
                expect_corners(clip_corners(*other), other_drawn);
            }

            chosen.clear();
            ASSERT_TRUE(DocumentUndo::undo(doc.get()));
            doc->ensureUpToDate();
            item = cast<SPItem>(doc->getObjectById("item"));
            ASSERT_TRUE(item && item->getClipObject());
            expect_corners(clip_corners(*item), drawn);
        }
    }
}

TEST_F(ObjectSetTest, ClipCommandsReleaseEverySharedPlacement)
{
    for (bool keep_other : {true, false}) {
        SCOPED_TRACE(keep_other);
        // Two disjoint parts, placed through each owner's box. The first and
        // third owners coincide on the page but live in different groups.
        auto doc = SPDocument::createNewDocFromMem(
            svg_start + "<defs><clipPath id='clip' clipPathUnits='objectBoundingBox' transform='translate(.05 .1)'>"
            "<path id='left' fill='blue' d='M0 0H.2V.4H0Z'/>"
            "<path id='right' stroke='green' transform='translate(.5 .1)' d='M0 0H.3V.4H0Z'/>"
            "</clipPath></defs>" +
            in_group + "<rect" + item_start + "x='10' y='5' width='60' height='40' clip-path='url(#clip)'/></g>"
            "<g transform='translate(120 90)'><rect id='second' transform='rotate(-90)' "
            "width='30' height='90' clip-path='url(#clip)'/></g>" +
            in_group + "<rect id='third' transform='translate(40 10) rotate(90) scale(1 2)' "
            "x='10' y='5' width='60' height='40' clip-path='url(#clip)'/></g>" +
            (keep_other ? "<rect id='other' width='70' height='50' clip-path='url(#clip)'/>" : "") + "</svg>");
        ASSERT_TRUE(doc);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::done(doc.get(), RC_("Undo", "Prepare clip"), "");
        doc->ensureUpToDate();
        ObjectSet chosen(doc.get());
        std::vector<std::vector<Geom::Point>> before;
        for (auto id : {"item", "second", "third"}) {
            auto owner = cast<SPItem>(doc->getObjectById(id));
            ASSERT_TRUE(owner && owner->getClipObject());
            chosen.add(owner);
            before.push_back(clip_corners(*owner));
        }
        expect_corners(before[2], before[0]);
        auto other = cast<SPItem>(doc->getObjectById("other"));
        auto const untouched = other ? clip_corners(*other) : std::vector<Geom::Point>{};
        ClipActions::release(chosen, true);
        DocumentUndo::done(doc.get(), RC_("Undo", "Release clipping path"), "");
        doc->ensureUpToDate();
        EXPECT_EQ(chosen.size(), 9u);
        unsigned index = 0;
        for (auto id : {"item", "second", "third"}) {
            SCOPED_TRACE(id);
            auto owner = cast<SPItem>(doc->getObjectById(id));
            ASSERT_TRUE(owner && !owner->getClipObject());
            std::vector<Geom::Point> now;
            for (auto node = owner->getNext(); node; node = node->getNext()) {
                auto path = cast<SPPath>(node);
                ASSERT_TRUE(path && path->curve());
                EXPECT_TRUE(chosen.includes(path));
                EXPECT_TRUE(path->style->fill.isNone() && path->style->stroke.isNone());
                auto part = corners(*path->curve() * path->i2doc_affine());
                now.insert(now.end(), part.begin(), part.end());
            }
            expect_corners(now, before[index++]);
        }
        EXPECT_EQ(bool(doc->getObjectById("clip")), keep_other);
        if (keep_other) {
            ASSERT_TRUE(other && other->getClipObject());
            expect_corners(clip_corners(*other), untouched);
            EXPECT_TRUE(other->getClipObject()->firstChild()->style->fill.isColor());
        }
        chosen.clear();
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        index = 0;
        for (auto id : {"item", "second", "third"}) {
            auto owner = cast<SPItem>(doc->getObjectById(id));
            ASSERT_TRUE(owner && owner->getClipObject());
            EXPECT_FALSE(owner->getNext());
            expect_corners(clip_corners(*owner), before[index++]);
        }
    }
}

TEST_F(ObjectSetTest, InternalReleaseKeepsOneSharedTemplate)
{
    auto doc = SPDocument::createNewDocFromMem(
        svg_start + "<defs><clipPath id='clip'><path fill='#36c' d='M0 0H10V6Z'/></clipPath></defs>"
        "<rect id='first' width='30' height='20' clip-path='url(#clip)'/>"
        "<rect id='second' transform='translate(50)' width='30' height='20' clip-path='url(#clip)'/></svg>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    ObjectSet chosen(doc.get());
    chosen.add(doc->getObjectById("first"));
    chosen.add(doc->getObjectById("second"));
    chosen.unsetMask(true, true, true);
    doc->ensureUpToDate();
    ASSERT_EQ(chosen.size(), 3u);
    auto paths = chosen.objects_of_type<SPPath>();
    ASSERT_EQ(std::ranges::distance(paths), 1);
    EXPECT_TRUE((*paths.begin())->style->fill.isColor());
}

// Neither an item without a box nor one whose box has no area gives a clip measured in it a size.
// The shape keeps the clip's own units, and isn't flattened.
TEST_F(ObjectSetTest, ReleasedClipOfAnItemWithoutAnAreaKeepsItsShape)
{
    for (std::string const &body : {"<g" + item_start + "clip-path='url(#clip)'/>",
                                    "<path" + item_start + "d='M10 5H70' clip-path='url(#clip)'/>"}) {
        SCOPED_TRACE(body);
        auto doc = SPDocument::createNewDocFromMem(
            svg_start + "<defs><clipPath id='clip' clipPathUnits='objectBoundingBox' transform='translate(.1 .2) rotate(90) scale(.5 .4)'>"
            "<path transform='translate(.1 .05)' d='M0 0H1V.4L.3 .8Z'/></clipPath></defs>" + in_group + body + "</g></svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        auto const item = cast<SPItem>(doc->getObjectById("item"));
        ASSERT_TRUE(item && item->getClipObject());
        // The same clip with no box to be measured in.
        auto const own = corners(item->getClipObject()->getPathVector({}, item->i2doc_affine()));
        ObjectSet chosen(doc.get());
        chosen.add(item);
        chosen.unsetMask(true, true, true);
        doc->ensureUpToDate();
        auto const path = released_path(chosen, item);
        ASSERT_TRUE(path && path->curve());
        expect_corners(corners(*path->curve() * path->i2doc_affine()), own);
        auto const box = path->documentGeometricBounds();
        ASSERT_TRUE(box);
        EXPECT_FALSE(box->hasZeroArea());
    }
}

// Releasing a user-space opacity mask leaves the clip alone.
TEST_F(ObjectSetTest, ReleasedMaskIgnoresTheClip)
{
    auto doc = SPDocument::createNewDocFromMem(
        svg_start + "<defs><clipPath id='clip' transform='translate(9 4) scale(2 .5)'><path d='M0 0H20V6L5 14Z'/></clipPath>"
        "<mask id='mask' maskUnits='userSpaceOnUse' x='0' y='0' width='99' height='99'>"
        "<path fill='white' transform='translate(3 8)' d='M0 0H20V6L5 14Z'/></mask></defs>" +
        in_group + "<rect" + item_start + "x='10' y='5' width='60' height='40' clip-path='url(#clip)' mask='url(#mask)'/></g></svg>");
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto const item = cast<SPItem>(doc->getObjectById("item"));
    ASSERT_TRUE(item && item->getClipObject() && item->getMaskObject());
    auto const clipped = clip_corners(*item);
    ObjectSet chosen(doc.get());
    chosen.add(item);
    chosen.unsetMask(false, true, true);
    doc->ensureUpToDate();
    EXPECT_FALSE(item->getMaskObject());
    ASSERT_TRUE(item->getClipObject());
    expect_corners(clip_corners(*item), clipped);
    auto const path = released_path(chosen, item);
    ASSERT_TRUE(path && path->curve());
    auto const now = corners(*path->curve() * path->i2doc_affine());
    ASSERT_FALSE(now.empty());
    EXPECT_NEAR(now[0].x(), 78, 1e-3);
    EXPECT_NEAR(now[0].y(), 33, 1e-3);
}

TEST_F(ObjectSetTest, ReleasedMaskUsesEachOwnersContentUnits)
{
    for (bool relative : {true, false}) {
        SCOPED_TRACE(relative);
        // The default region is box-relative but the default content isn't.
        auto doc = SPDocument::createNewDocFromMem(
            svg_start + "<defs><mask id='shade' " +
            (relative ? "maskUnits='userSpaceOnUse' maskContentUnits='objectBoundingBox' " : "") +
            "><path fill='#abc' stroke='none' transform='translate(.125 .25)' d='M0 0H.5V.5H0Z'/></mask></defs>" +
            in_group + "<rect id='a' transform='translate(20 10)' x='4' y='6' width='80' height='40' mask='url(#shade)'/></g>"
            "<rect id='b' transform='translate(180 100) rotate(90)' x='6' y='8' width='32' height='60' mask='url(#shade)'/>"
            "<rect id='other' width='24' height='24' mask='url(#shade)'/></svg>");
        ASSERT_TRUE(doc);
        DocumentUndo::setUndoSensitive(doc.get(), true);
        DocumentUndo::done(doc.get(), RC_("Undo", "Prepare mask"), "");
        doc->ensureUpToDate();
        auto a = cast<SPItem>(doc->getObjectById("a"));
        auto b = cast<SPItem>(doc->getObjectById("b"));
        auto other = cast<SPItem>(doc->getObjectById("other"));
        ASSERT_TRUE(a && b && other);
        auto mask = other->getMaskObject();
        ASSERT_TRUE(mask && mask->firstChild() && mask->firstChild()->style->fill.isColor());
        auto const paint = mask->firstChild()->style->fill.getColor().toString();
        ObjectSet chosen(doc.get());
        chosen.add(a);
        chosen.add(b);
        ClipActions::release_mask(chosen, true);
        DocumentUndo::done(doc.get(), RC_("Undo", "Release mask"), "");
        doc->ensureUpToDate();
        EXPECT_EQ(chosen.size(), 4u);
        auto const check = [&](SPItem *owner, double x, double y, double width, double height) {
            EXPECT_FALSE(owner->getMaskObject());
            auto copy = cast<SPPath>(owner->getNext());
            ASSERT_TRUE(copy && chosen.includes(copy));
            ASSERT_TRUE(copy->style->fill.isColor());
            EXPECT_EQ(copy->style->fill.getColor().toString(), paint);
            auto const bounds = copy->documentGeometricBounds();
            ASSERT_TRUE(bounds);
            EXPECT_NEAR(bounds->min().x(), x, 1e-3);
            EXPECT_NEAR(bounds->min().y(), y, 1e-3);
            EXPECT_NEAR(bounds->width(), width, 1e-3);
            EXPECT_NEAR(bounds->height(), height, 1e-3);
        };
        if (relative) {
            check(a, 98, 46, 80, 20);
            check(b, 127, 110, 30, 16);
        } else {
            check(a, 70.25, 30.25, 1, .5);
            check(b, 179.25, 100.125, .5, .5);
        }
        EXPECT_EQ(other->getMaskObject(), mask);
        EXPECT_EQ(mask->firstChild()->style->fill.getColor().toString(), paint);
        chosen.clear();
        ASSERT_TRUE(DocumentUndo::undo(doc.get()));
        doc->ensureUpToDate();
        EXPECT_EQ(a->getMaskObject(), mask);
        EXPECT_EQ(b->getMaskObject(), mask);
        EXPECT_EQ(b->getNext(), other);
    }
}

TEST_F(ObjectSetTest, ReleasedMaskLeavesInternalOrStrokedTemplatesAlone)
{
    for (bool internal : {true, false}) {
        SCOPED_TRACE(internal);
        auto doc = SPDocument::createNewDocFromMem(
            svg_start + "<defs><mask id='shade' maskContentUnits='objectBoundingBox'>"
            "<path fill='white' stroke='" + (internal ? "none" : "black") + "' d='M0 0H1V1Z'/></mask></defs>"
            "<rect id='a' width='25' height='30' mask='url(#shade)'/>"
            "<rect id='b' width='35' height='45' mask='url(#shade)'/></svg>");
        ASSERT_TRUE(doc);
        doc->ensureUpToDate();
        ObjectSet chosen(doc.get());
        chosen.add(doc->getObjectById("a"));
        chosen.add(doc->getObjectById("b"));
        if (internal) {
            chosen.unsetMask(false, true, true);
        } else {
            ClipActions::release_mask(chosen, true);
        }
        doc->ensureUpToDate();
        ASSERT_EQ(chosen.size(), 3u);
        auto paths = chosen.objects_of_type<SPPath>();
        ASSERT_EQ(std::ranges::distance(paths), 1);
        auto const box = (*paths.begin())->documentGeometricBounds();
        ASSERT_TRUE(box);
        EXPECT_NEAR(box->width(), 1, 1e-3);
    }
}

TEST_F(ObjectSetTest, ClipCommandsClearOnlyTheGeometricCopy)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/options/maskobject/topmost", true);
    prefs->setInt("/options/maskobject/grouping", PREFS_MASKOBJECT_GROUPING_NONE);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"SVG(<svg xmlns="http://www.w3.org/2000/svg">
        <defs><linearGradient id="ink"><stop stop-color="#f00"/><stop offset="1" stop-color="#00f"/></linearGradient></defs>
        <style>.shape {stroke:#00f !important}</style>
        <rect id="art" width="40" height="40" fill="url(#ink)"/>
        <path id="source" d="M5 5H25V25H5Z M10 10H20V20H10Z" class="shape" fill="url(#ink)"
              stroke="#fff" style="clip-rule:evenodd !important;stroke-width:3"/>
        </svg>)SVG"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto art = cast<SPItem>(doc->getObjectById("art"));
    auto source = cast<SPItem>(doc->getObjectById("source"));
    ASSERT_TRUE(art && source);
    ASSERT_TRUE(source->style->fill.isPaintserver());
    ASSERT_TRUE(source->style->stroke.important);
    std::string const original = source->getAttribute("style");
    auto ink = doc->getObjectById("ink");
    ObjectSet selected(doc.get());
    selected.add(art);
    selected.add(source);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    ClipActions::set(selected, false); // Keep the original in the drawing.
    DocumentUndo::done(doc.get(), RC_("Undo", "Set clipping path"), "");
    doc->ensureUpToDate();
    auto clip = art->getClipObject();
    ASSERT_TRUE(clip);
    auto copy = cast<SPPath>(clip->firstChild());
    ASSERT_TRUE(copy);
    EXPECT_TRUE(copy->style->fill.isNone());
    EXPECT_TRUE(copy->style->stroke.isNone());
    EXPECT_FALSE(copy->getAttribute("fill"));
    EXPECT_FALSE(copy->getAttribute("stroke"));
    EXPECT_EQ(copy->style->clip_rule.computed, SP_WIND_RULE_EVENODD);
    EXPECT_TRUE(copy->style->clip_rule.important);
    EXPECT_DOUBLE_EQ(copy->style->stroke_width.computed, 3);
    EXPECT_EQ(doc->getObjectById("source"), source);
    EXPECT_EQ(source->getAttribute("style"), original);
    EXPECT_TRUE(source->style->fill.isPaintserver());
    EXPECT_TRUE(source->style->stroke.isColor());
    EXPECT_TRUE(art->style->fill.isPaintserver());
    EXPECT_EQ(doc->getObjectById("ink"), ink);
    EXPECT_FALSE(ink->getAttribute("gradientTransform"));
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_FALSE(art->getClipObject());
    EXPECT_EQ(source->getAttribute("style"), original);
}

TEST_F(ObjectSetTest, ClipCommandsReleaseAnImportedOutlineWithoutInheritedPaint)
{
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"SVG(<svg xmlns="http://www.w3.org/2000/svg">
        <defs><clipPath id="clip" clipPathUnits="userSpaceOnUse"><path id="edge"
             d="M5 5H25V25H5Z M10 10H20V20H10Z" style="clip-rule:evenodd"/></clipPath></defs>
        <g fill="#123456" stroke="#f00">
            <g id="art" clip-path="url(#clip)"><rect width="40" height="40"/></g>
            <rect id="other" width="30" height="30" clip-path="url(#clip)"/>
        </g></svg>)SVG"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto art = cast<SPItem>(doc->getObjectById("art"));
    auto other = cast<SPItem>(doc->getObjectById("other"));
    auto edge = doc->getObjectById("edge");
    ASSERT_TRUE(art && other && edge);
    auto clip = art->getClipObject();
    ASSERT_TRUE(clip);
    ObjectSet selected(doc.get());
    selected.set(art);
    DocumentUndo::setUndoSensitive(doc.get(), true);
    ClipActions::release(selected, true);
    DocumentUndo::done(doc.get(), RC_("Undo", "Release clipping path"), "");
    doc->ensureUpToDate();
    EXPECT_FALSE(art->getClipObject());
    auto copy = cast<SPPath>(art->getNext());
    ASSERT_TRUE(copy);
    EXPECT_TRUE(selected.includes(copy));
    EXPECT_TRUE(copy->style->fill.isNone());
    EXPECT_TRUE(copy->style->stroke.isNone());
    EXPECT_EQ(copy->style->clip_rule.computed, SP_WIND_RULE_EVENODD);
    EXPECT_EQ(other->getClipObject(), clip);
    EXPECT_EQ(clip->firstChild(), edge);
    EXPECT_TRUE(edge->style->fill.isColor());
    ASSERT_TRUE(DocumentUndo::undo(doc.get()));
    doc->ensureUpToDate();
    EXPECT_EQ(art->getClipObject(), clip);
    EXPECT_EQ(art->getNext(), other);
}

TEST_F(ObjectSetTest, ClipCommandsKeepInternalClipsAndGroupsPainted)
{
    auto prefs = Preferences::get();
    auto restore = prefs->temporaryPreferences();
    prefs->setBool("/options/maskobject/topmost", true);
    prefs->setInt("/options/maskobject/grouping", PREFS_MASKOBJECT_GROUPING_NONE);
    auto doc = SPDocument::createNewDocFromMem(std::string_view(R"SVG(<svg xmlns="http://www.w3.org/2000/svg">
        <rect id="art" width="50" height="50"/>
        <rect id="shape" width="30" height="30" style="fill:red;stroke:blue"/>
        <g id="group" fill="blue" stroke="green"><rect width="30" height="30"/></g>
        </svg>)SVG"));
    ASSERT_TRUE(doc);
    doc->ensureUpToDate();
    auto art = cast<SPItem>(doc->getObjectById("art"));
    ASSERT_TRUE(art);
    ObjectSet selected(doc.get());
    selected.add(art);
    selected.add(doc->getObjectById("shape"));
    selected.setMask(true, false, true);
    doc->ensureUpToDate();
    ASSERT_TRUE(art->getClipObject());
    auto shape = art->getClipObject()->firstChild();
    ASSERT_TRUE(shape);
    EXPECT_TRUE(shape->style->fill.isColor());
    EXPECT_TRUE(shape->style->stroke.isColor());
    selected.unsetMask(true, true, true);
    doc->ensureUpToDate();
    auto restored = cast<SPRect>(art->getNext());
    ASSERT_TRUE(restored);
    EXPECT_TRUE(restored->style->fill.isColor());
    EXPECT_TRUE(restored->style->stroke.isColor());

    selected.set(art);
    selected.add(doc->getObjectById("group"));
    ClipActions::set(selected, true);
    doc->ensureUpToDate();
    ASSERT_TRUE(art->getClipObject());
    auto group = art->getClipObject()->firstChild();
    ASSERT_TRUE(group && group->firstChild());
    EXPECT_TRUE(group->firstChild()->style->fill.isColor());
    EXPECT_TRUE(group->firstChild()->style->stroke.isColor());
}

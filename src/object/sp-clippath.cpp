// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * SVG <clipPath> implementation
 *
 * Authors:
 *   Lauris Kaplinski <lauris@kaplinski.com>
 *   Jon A. Cruz <jon@joncruz.org>
 *   Abhishek Sharma
 *
 * Copyright (C) 2001-2002 authors
 * Copyright (C) 2001 Ximian, Inc.
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "sp-clippath.h"

#include <cstring>

#include <2geom/transforms.h>

#include "enums.h"
#include "attributes.h"
#include "document.h"
#include "style.h"
#include "util/uri.h"

#include "paint-visibility.h"
#include "sp-item.h"
#include "clip-transform.h"
#include "sp-item-group.h"
#include "sp-defs.h"
#include "sp-shape.h"
#include "sp-symbol.h"
#include "sp-use.h"
#include "text-editing.h"

#include "display/drawing-item.h"
#include "display/drawing-group.h"
#include "libnrtype/Layout-TNG.h"
#include "path/path-boolop.h"
#include "path/unite-geometry.h"

SPClipPath::SPClipPath()
{
    clipPathUnits_set = false;
    clipPathUnits = SP_CONTENT_UNITS_USERSPACEONUSE;
}

SPClipPath::~SPClipPath() = default;

void SPClipPath::build(SPDocument *doc, Inkscape::XML::Node *repr)
{
    SPObjectGroup::build(doc, repr);

    readAttr(SPAttr::STYLE);
    readAttr(SPAttr::CLIPPATHUNITS);
    readAttr(SPAttr::CLIP_PATH);

    doc->addResource("clipPath", this);
}

void SPClipPath::release()
{
    if (document) {
        document->removeResource("clipPath", this);
    }

    // Detach while both the reference and every drawing view still exist.
    if (_clip) {
        _clip->detach();
        _clip.reset();
    }
    views.clear();

    SPObjectGroup::release();
}

void SPClipPath::set(SPAttr key, char const *value)
{
    switch (key) {
        case SPAttr::CLIP_PATH: {
            auto const uri = extract_uri(value);
            if (!_clip && !uri.empty()) {
                _clip = std::make_unique<SPClipPathReference>(this);
                _clip->changedSignal().connect([this](auto before, auto after) { clip_changed(before, after); });
            }
            if (_clip) _clip->try_attach(uri.c_str());
            break;
        }
        case SPAttr::TRANSFORM:
            requestDisplayUpdate(SP_OBJECT_MODIFIED_FLAG);
            break;
        case SPAttr::CLIPPATHUNITS:
            clipPathUnits = SP_CONTENT_UNITS_USERSPACEONUSE;
            clipPathUnits_set = false;
            
            if (value) {
                if (!std::strcmp(value, "userSpaceOnUse")) {
                    clipPathUnits_set = true;
                } else if (!std::strcmp(value, "objectBoundingBox")) {
                    clipPathUnits = SP_CONTENT_UNITS_OBJECTBOUNDINGBOX;
                    clipPathUnits_set = true;
                }
            }
            
            requestDisplayUpdate(SP_OBJECT_MODIFIED_FLAG);
            break;

        default:
            if (SP_ATTRIBUTE_IS_CSS(key)) {
                style->clear(key);
                requestDisplayUpdate(SP_OBJECT_MODIFIED_FLAG | SP_OBJECT_STYLE_MODIFIED_FLAG);
            } else {
                SPObjectGroup::set(key, value);
            }
            break;
    }
}

void SPClipPath::child_added(Inkscape::XML::Node *child, Inkscape::XML::Node *ref)
{
    SPObjectGroup::child_added(child, ref);

    if (auto item = cast<SPItem>(document->getObjectByRepr(child))) {
        for (auto &v : views) {
            auto ac = item->invoke_show(v.drawingitem->drawing(), v.key, SP_ITEM_REFERENCE_FLAGS);
            if (ac) {
                v.drawingitem->prependChild(ac);
            }
        }
    }
}

void SPClipPath::update(SPCtx *ctx, unsigned flags)
{
    auto const cflags = cascade_flags(flags);

    for (auto c : childList(true)) {
        if (cflags || (c->uflags & (SP_OBJECT_MODIFIED_FLAG | SP_OBJECT_CHILD_MODIFIED_FLAG))) {
            c->updateDisplay(ctx, cflags);
        }
        sp_object_unref(c);
    }

    for (auto &v : views) {
        update_view(v);
    }
}

SPClipPath *SPClipPath::getClipObject() const
{
    return _clip ? _clip->getObject() : nullptr;
}

void SPClipPath::show_clip(View &v, SPClipPath &clip)
{
    auto root = v.drawingitem.get();
    auto const key = SPItem::ensure_key(root) + ITEM_KEY_CLIP;
    auto const box = clip.clippath_units() ? content_bounds() : Geom::OptRect{};
    root->setClip(clip.show(root->drawing(), key, box));
}

void SPClipPath::clip_changed(SPObject *old_clip, SPObject *new_clip)
{
    _clip->modified_connection.disconnect();
    if (auto previous = cast<SPClipPath>(old_clip)) {
        for (auto &v : views) previous->hide(v.drawingitem->key() + ITEM_KEY_CLIP);
    }
    if (auto clip = cast<SPClipPath>(new_clip)) {
        for (auto &v : views) show_clip(v, *clip);
        _clip->modified_connection = clip->connectModified([this](auto, unsigned flags) {
            if (flags & (SP_OBJECT_MODIFIED_FLAG | SP_OBJECT_CHILD_MODIFIED_FLAG)) {
                requestDisplayUpdate(SP_OBJECT_MODIFIED_FLAG);
            }
        });
    }
    requestDisplayUpdate(SP_OBJECT_MODIFIED_FLAG);
}

void SPClipPath::update_view(View &v)
{
    auto tr = Inkscape::clip_transform(*this);
    if (clipPathUnits == SP_CONTENT_UNITS_OBJECTBOUNDINGBOX && v.bbox) {
        tr *= Geom::Scale(v.bbox->dimensions()) * Geom::Translate(v.bbox->min());
    }
    // The clip on the definition intersects its combined children in the
    // same local coordinates. The transform belongs to the entire group.
    v.drawingitem->setTransform(tr);
    if (auto clip = getClipObject(); clip && clip->clippath_units()) {
        clip->setBBox(v.drawingitem->key() + ITEM_KEY_CLIP, content_bounds());
    }
}

void SPClipPath::modified(unsigned flags)
{
    auto const cflags = cascade_flags(flags);

    for (auto c : childList(true)) {
        if (cflags || (c->mflags & (SP_OBJECT_MODIFIED_FLAG | SP_OBJECT_CHILD_MODIFIED_FLAG))) {
            c->emitModified(cflags);
        }
        sp_object_unref(c);
    }
}

Inkscape::XML::Node *SPClipPath::write(Inkscape::XML::Document *xml_doc, Inkscape::XML::Node *repr, unsigned flags)
{
    if ((flags & SP_OBJECT_WRITE_BUILD) && !repr) {
        repr = xml_doc->createElement("svg:clipPath");
    }

    SPObjectGroup::write(xml_doc, repr, flags);
    if (repr != getRepr()) {
        repr->setAttribute("transform", getAttribute("transform"));
        repr->setAttribute("clipPathUnits", getAttribute("clipPathUnits"));
        repr->setAttribute("clip-path", getAttribute("clip-path"));
    }

    return repr;
}

Inkscape::DrawingItem *SPClipPath::show(Inkscape::Drawing &drawing, unsigned key, Geom::OptRect const &bbox)
{
    views.emplace_back(make_drawingitem<Inkscape::DrawingGroup>(drawing), bbox, key);
    auto &v = views.back();
    auto root = v.drawingitem.get();

    for (auto &child : children) {
        if (auto item = cast<SPItem>(&child)) {
            auto ac = item->invoke_show(drawing, key, SP_ITEM_REFERENCE_FLAGS);
            if (ac) {
                // The order is not important in clippath.
                root->appendChild(ac);
            }
        }
    }

    root->setStyle(style);
    if (auto clip = getClipObject()) show_clip(v, *clip);

    update_view(v);

    return root;
}

void SPClipPath::hide(unsigned key)
{
    for (auto &child : children) {
        if (auto item = cast<SPItem>(&child)) {
            item->invoke_hide(key);
        }
    }

    auto it = std::find_if(views.begin(), views.end(), [=] (auto &v) {
        return v.key == key;
    });

    if (it == views.end()) {
        return;
    }

    if (auto clip = getClipObject()) clip->hide(it->drawingitem->key() + ITEM_KEY_CLIP);
    views.erase(it);
}

void SPClipPath::setBBox(unsigned key, Geom::OptRect const &bbox)
{
    auto it = std::find_if(views.begin(), views.end(), [=] (auto &v) {
        return v.key == key;
    });
    assert(it != views.end());
    auto &v = *it;

    v.bbox = bbox;
    update_view(v);
}

Geom::OptRect SPClipPath::geometricBounds(Geom::Affine const &transform) const
{
    return content_bounds(Inkscape::clip_transform(*this) * transform);
}

Geom::OptRect SPClipPath::content_bounds(Geom::Affine const &transform) const
{
    Geom::OptRect bbox;
    for (auto &child : children) {
        // Match SPGroup::bbox. A display:none sibling must not move a
        // box-relative clip. Transparent geometry still contributes.
        if (auto item = cast<SPItem>(&child); item && !item->isHidden()) {
            bbox.unionWith(item->geometricBounds(item->transform * transform));
        }
    }
    return bbox;
}

Geom::OptRect SPClipPath::visualBounds(Geom::Affine const &transform) const
{
    auto bounds = geometricBounds(transform);
    if (auto clip = getClipObject(); clip && bounds) {
        auto tr = Inkscape::clip_transform(*this) * transform;
        if (clip->clippath_units()) {
            auto const box = content_bounds();
            if (!box) return {};
            tr = Geom::Scale(box->dimensions()) * Geom::Translate(box->min()) * tr;
        }
        bounds.intersectWith(clip->visualBounds(tr));
    }
    return bounds;
}

void SPClipPath::transform_multiply(Geom::Affine postmul, bool set)
{
    // When a path absorbs its transform the same change belongs outside
    // the existing clip transform. In particular a translation must not
    // be scaled a second time by the clip definition.
    auto const tr = Inkscape::clip_transform(*this);
    if (!tr.isIdentity() || getClipObject()) {
        if (set) {
            getRepr()->setAttributeOrRemoveIfEmpty("transform", sp_svg_transform_write(tr * postmul));
            return;
        }
        if (!tr.isSingular()) postmul = tr * postmul * tr.inverse();
    }
    for (auto &clip : children) {
        if (auto item = cast<SPItem>(&clip)) {
            if (set) {
                item->doWriteTransform(item->transform * postmul);
            } else {
                item->set_item_transform(item->transform * postmul);
            }
        }
    }
}

void SPClipPath::removeTransformsRecursively(SPObject const *root)
{
    for (auto &clip : children) {
        if (auto item = cast<SPItem>(&clip)) {
            item->removeTransformsRecursively(root);
        }
    }
}

namespace {

using Part = SPClipPath::Part;
using Inkscape::Unite::ClipOp;
using Inkscape::Unite::clip_boolean;

FillRule rule(Part const &part)
{
    return part.evenodd ? fill_oddEven : fill_nonZero;
}

/// Everything within all of the parts, as one outline.
Part common(std::vector<Part> const &parts)
{
    auto result = parts.front();
    for (std::size_t i = 1; i < parts.size() && !result.path.empty(); ++i) {
        if (parts[i].path.empty()) return {};
        auto const &other = parts[i];
        if (auto path = clip_boolean(result.path, result.evenodd, other.path, other.evenodd, ClipOp::Intersection)) {
            result = {std::move(*path)};
        } else {
            result = {sp_pathvector_boolop(result.path, other.path, bool_op_inters, rule(result), rule(other))};
        }
    }
    return result;
}

// Give holes opposite winding before combining paths with different rules.
void use_nonzero(Part &part)
{
    if (!part.evenodd) return;
    if (auto paths = clip_boolean(part.path, true, {}, false, ClipOp::Union)) {
        part.path = std::move(*paths);
    } else {
        flatten(part.path, fill_oddEven);
    }
    part.evenodd = false;
}

/// Everything within either of two shapes that may overlap.
Part joined(Part a, Part b)
{
    // The older polygon grid can erase a narrow hole without changing either
    // outside bound, especially before applying the clipped item's transform.
    if (auto path = clip_boolean(a.path, a.evenodd, b.path, b.evenodd, ClipOp::Union)) {
        return {std::move(*path)};
    }
    auto const box = *a.path.boundsExact() | *b.path.boundsExact();
    Part result{sp_pathvector_boolop(a.path, b.path, bool_op_union, rule(a), rule(b))};
    auto const got = result.path.boundsExact();
    auto const slack = 1e-3 * box.maxExtent();
    if (got && Geom::are_near(got->min(), box.min(), slack) && Geom::are_near(got->max(), box.max(), slack)) return result;
    // A part of it got lost. Both in one path can leave a hole, but keeps the rest of the artwork.
    use_nonzero(a);
    use_nonzero(b);
    a.path.insert(a.path.end(), b.path.begin(), b.path.end());
    return {std::move(a.path)};
}

/**
 * Everything within any of the shapes. They can't simply be put in one path: where two of them overlap,
 * outlines that run in opposite directions, or the even-odd rule, would leave a hole.
 */
Part together(std::vector<Part> shapes)
{
    std::vector<Part> apart;
    for (auto &shape : shapes) {
        for (std::size_t i = 0; i < apart.size();) {
            auto const mine = shape.path.boundsFast(), other = apart[i].path.boundsFast();
            if (!mine || !other || !mine->intersects(*other)) {
                ++i;
                continue;
            }
            shape = joined(std::move(shape), std::move(apart[i]));
            apart.erase(apart.begin() + i);
            i = 0; // It has grown and can reach one that it didn't.
        }
        apart.push_back(std::move(shape));
    }
    Part result;
    for (auto &shape : apart) {
        use_nonzero(shape);
        result.path.insert(result.path.end(), shape.path.begin(), shape.path.end());
    }
    return result;
}

/**
 * Collect the shapes in a clip, each with the clips of its own that it has to pass. As on the canvas:
 * groups, clones and symbols count with all they hold, hidden objects and pictures don't count, and
 * strokes make no difference.
 */
void collect(SPItem const &item, Geom::Affine const &tr, std::vector<Part> limits, std::vector<std::vector<Part>> &shapes)
{
    if (Inkscape::paint_hidden(item)) return;
    if (auto clip = item.getClipObject()) {
        for (auto &part : clip->getParts(item.geometricBounds(), tr)) limits.push_back(std::move(part));
    }
    if (auto group = cast<SPGroup>(&item)) {
        auto symbol = cast<SPSymbol>(group);
        auto const inner = symbol ? symbol->c2p * tr : tr;
        for (auto const &child : group->children) {
            if (auto part = cast<SPItem>(&child)) collect(*part, part->transform * inner, limits, shapes);
        }
    } else if (auto use = cast<SPUse>(&item)) {
        if (use->child) {
            collect(*use->child, use->child->transform * Geom::Translate(use->x.computed, use->y.computed) * tr,
                    std::move(limits), shapes);
        }
    } else {
        Part part;
        part.evenodd = item.style->clip_rule.computed == SP_WIND_RULE_EVENODD;
        if (auto shape = cast<SPShape>(&item)) {
            if (shape->curve()) part.path = *shape->curve() * tr;
        } else if (auto layout = te_get_layout(&item)) {
            part.path = layout->convertToCurves() * tr;
            if (tr.isIdentity()) part.text = &item;
        }
        if (!part.path.empty()) {
            limits.insert(limits.begin(), std::move(part));
            shapes.push_back(std::move(limits));
        }
    }
}

} // namespace

std::vector<SPClipPath::Part> SPClipPath::getParts(Geom::OptRect const &bbox, Geom::Affine const &transform) const
{
    auto tr = transform;
    if (clipPathUnits == SP_CONTENT_UNITS_OBJECTBOUNDINGBOX && bbox) {
        tr = Geom::Scale(bbox->dimensions()) * Geom::Translate(bbox->min()) * tr;
    }

    tr = Inkscape::clip_transform(*this) * tr;
    std::vector<std::vector<Part>> shapes;
    for (auto const &child : children) {
        if (auto item = cast<SPItem>(&child)) collect(*item, item->transform * tr, {}, shapes);
    }

    if (shapes.empty()) return {Part{}};
    std::vector<Part> result;
    if (shapes.size() == 1) {
        result = std::move(shapes.front());
    } else {
        std::vector<Part> all;
        for (auto const &shape : shapes) {
            if (auto part = common(shape); !part.path.empty()) all.push_back(std::move(part));
        }
        result.push_back(together(std::move(all)));
    }
    // A clip on a child applies only to that shape. A clip on the
    // definition is an additional intersection after the union.
    if (auto clip = getClipObject()) {
        auto const box = clip->clippath_units() ? content_bounds() : Geom::OptRect{};
        for (auto &part : clip->getParts(box, tr)) result.push_back(std::move(part));
    }
    return result;
}

Geom::PathVector SPClipPath::getPathVector(Geom::OptRect const &bbox, Geom::Affine const &transform) const
{
    auto result = common(getParts(bbox, transform));
    use_nonzero(result);
    return std::move(result.path);
}

// Create a mask element (using passed elements), add it to <defs>
char const *SPClipPath::create(std::vector<Inkscape::XML::Node*> &reprs, SPDocument *document)
{
    auto defsrepr = document->getDefs()->getRepr();

    auto xml_doc = document->getReprDoc();
    auto repr = xml_doc->createElement("svg:clipPath");
    repr->setAttribute("clipPathUnits", "userSpaceOnUse");

    defsrepr->appendChild(repr);
    auto id = repr->attribute("id");
    auto clip_path_object = document->getObjectById(id);

    for (auto node : reprs) {
        clip_path_object->appendChildRepr(node);
    }

    Inkscape::GC::release(repr);
    return id;
}

bool SPClipPathReference::_acceptObject(SPObject *obj) const
{
    if (!is<SPClipPath>(obj)) {
        return false;
    }

    if (URIReference::_acceptObject(obj)) {
        return true;
    }

    auto const owner = getOwner();
    //XML Tree being used directly here while it shouldn't be...
    auto const owner_repr = owner->getRepr();
    //XML Tree being used directly here while it shouldn't be...
    auto const obj_repr = obj->getRepr();
    char const *owner_name = "";
    char const *owner_clippath = "";
    char const *obj_name = "";
    char const *obj_id = "";
    if (owner_repr) {
        owner_name = owner_repr->name();
        owner_clippath = owner_repr->attribute("clippath");
    }
    if (obj_repr) {
        obj_name = obj_repr->name();
        obj_id = obj_repr->attribute("id");
    }
    std::cerr << "WARNING: Ignoring recursive clippath reference "
        << "<" << (owner_name ? owner_name : "(null)") << " clippath=\"" <<  (owner_clippath ? owner_clippath : "(null)") << "\">"
        << " in <" << (obj_name ? obj_name : "(null)") << " id=\"" << (obj_id ? obj_id : "(null)") << "\">" << std::endl;

    return false;
}

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :

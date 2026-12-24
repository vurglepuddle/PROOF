// SPDX-License-Identifier: GPL-2.0-or-later
#include "stroke-plan.h"

#include <algorithm>
#include <unordered_map>

#include "box-frame.h"
#include "document.h"
#include "display/drawing-shape.h"
#include "object-set.h"
#include "preferences.h"
#include "sp-clippath.h"
#include "sp-ellipse.h"
#include "sp-gradient.h"
#include "sp-pattern.h"
#include "sp-item-group.h"
#include "sp-line.h"
#include "sp-mask.h"
#include "sp-offset.h"
#include "sp-path.h"
#include "sp-rect.h"
#include "sp-spiral.h"
#include "sp-star.h"
#include "sp-textpath.h"
#include "sp-use.h"
#include "style.h"
#include "svg/svg.h"
#include "xml/document.h"
#include "xml/attribute-record.h"

namespace Inkscape {

TransformTargets::TransformTargets(std::vector<SPItem *> items)
    : _items(std::move(items))
{
    for (auto item : _items) sp_object_ref(item);
}

TransformTargets::TransformTargets(ObjectSet &selection)
    : TransformTargets(selection.items_vector())
{
    // add(begin,end) also permits a parent and child in the same set.
    // The parent owns the whole edit, whichever came first.
    std::erase_if(_items, [&](SPItem *item) {
        if (!item->parent || !selection.includesAncestor(item->parent)) return false;
        sp_object_unref(item);
        return true;
    });
}

TransformTargets::~TransformTargets()
{
    for (auto item : _items) sp_object_unref(item);
}

SPItem *TransformTargets::current(size_t index) const
{
    auto item = _items[index];
    if (!item->document) item = cast<SPItem>(item->successor());
    return item && item->document ? item : nullptr;
}

bool linked_shape(SPItem &item)
{
    return is<SPUse>(&item) || (item.hrefcount && is<SPShape>(&item));
}

namespace {

bool regular(Geom::Affine const &m)
{
    return std::isfinite(m.det()) && std::isfinite(m[4]) && std::isfinite(m[5]) && !m.isSingular(1e-15);
}

bool similarity(Geom::Affine const &m)
{
    double a = m[0]*m[0] + m[1]*m[1];
    double b = m[2]*m[2] + m[3]*m[3];
    return std::hypot(a - b, 2 * (m[0]*m[2] + m[1]*m[3])) <= 1e-10 * (a + b);
}

bool basic(SPItem &item)
{
    return is<SPPath>(&item) || is<SPLine>(&item) || is<SPRect>(&item) ||
           is<SPGenericEllipse>(&item) || is<SPStar>(&item) || is<SPSpiral>(&item);
}

// A sheared rectangle or stretched live star cannot express these points
// with its original parameters. Replace only that shape, preserving all the
// presentation attributes (including ones absent from the CSS style).
SPItem *as_path(SPItem &item, ObjectSet *selection)
{
    auto doc = item.document;
    auto old = item.getRepr();
    auto parent = old->parent();
    auto pos = old->position();
    auto path = old->document()->createElement("svg:path");
    for (auto const &attr : old->attributeList()) {
        auto name = g_quark_to_string(attr.key);
        std::string_view key(name);
        static constexpr std::string_view geometry[] = {
            "x", "y", "width", "height", "cx", "cy", "r", "rx", "ry",
            "x1", "y1", "x2", "y2", "points",
            "inkscape:rounded", "inkscape:randomized", "inkscape:flatsided",
            "sodipodi:type", "sodipodi:sides", "sodipodi:cx", "sodipodi:cy",
            "sodipodi:r1", "sodipodi:r2", "sodipodi:arg1", "sodipodi:arg2",
            "sodipodi:expansion", "sodipodi:revolution", "sodipodi:radius",
            "sodipodi:argument", "sodipodi:t0", "sodipodi:rx", "sodipodi:ry",
            "sodipodi:start", "sodipodi:end", "sodipodi:open", "sodipodi:arc-type"
        };
        if (std::ranges::find(geometry, key) != std::end(geometry)) continue;
        path->setAttribute(name, attr.value);
    }
    path->setAttribute("d", sp_svg_write_path(*cast<SPShape>(&item)->curveForEdit()));
    for (auto child = old->firstChild(); child; child = child->next()) {
        auto copy = child->duplicate(old->document());
        path->appendChild(copy);
        GC::release(copy);
    }
    bool selected = selection && selection->includes(&item);
    auto index = selected ? std::ranges::find(selection->objects(), &item) - selection->objects().begin() : 0;
    sp_object_ref(&item);
    item.deleteObject(false);
    parent->addChildAtPos(path, pos);
    auto result = cast<SPItem>(doc->getObjectByRepr(path));
    GC::release(path);
    item.setSuccessor(result);
    sp_object_unref(&item);
    if (selected) selection->addReplacement(result, index);
    return result;
}

// Preserve the old resource coordinate system. Object-bounding-box content
// must use the box from before embedding, including for rotated paths.
void move_resource(SPItem &item, SPObject *resource, bool clip, bool bbox, Geom::Affine move)
{
    if (!resource || move.isIdentity()) return;
    if (bbox) {
        auto box = item.geometricBounds();
        if (!box) return;
        move = Geom::Scale(box->dimensions()) * Geom::Translate(box->min()) * move;
    }
    if (resource->hrefcount > 1) {
        auto original = resource->getRepr();
        auto copy = original->duplicate(original->document());
        copy->setAttribute("id", nullptr);
        original->parent()->appendChild(copy);
        resource = item.document->getObjectByRepr(copy);
        GC::release(copy);
        sp_style_set_property_url(&item, clip ? "clip-path" : "mask", resource, false);
    }
    if (bbox) resource->setAttribute(clip ? "clipPathUnits" : "maskContentUnits", "userSpaceOnUse");
    for (auto &child : resource->children) {
        if (auto part = cast<SPItem>(&child)) {
            part->setAttribute("transform", sp_svg_transform_write(part->transform * move));
        }
    }
}

void set_pen(SPItem &item, double width, double offset, std::vector<double> const &dashes)
{
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property_double(css, "stroke-width", width);
    if (!dashes.empty()) {
        Inkscape::SVGOStringStream list;
        for (auto dash : dashes) list << dash << ' ';
        sp_repr_css_set_property(css, "stroke-dasharray", list.str().c_str());
        sp_repr_css_set_property_double(css, "stroke-dashoffset", offset);
    }
    sp_repr_css_change(item.getRepr(), css, "style");
    sp_repr_css_attr_unref(css);
}

// Move or turn the points themselves, as the optimizer always did, so that no
// transform piles up on the shape. Writing the object rounds its whole style, yet
// the pen can't have changed: put the stored text back. If a shared gradient
// had to be copied, keep the new reference and put back only the pen.
void write_rigid(SPItem &item, Geom::Affine const &target)
{
    auto node = item.getRepr();
    std::string const old = node->attribute("style") ? node->attribute("style") : "";
    auto fill = item.style->getFillPaintServer();
    auto stroke = item.style->getStrokePaintServer();
    item.doWriteTransform(target);
    if (fill == item.style->getFillPaintServer() && stroke == item.style->getStrokePaintServer()) {
        node->setAttributeOrRemoveIfEmpty("style", old);
        return;
    }
    auto before = sp_repr_css_attr_new();
    sp_repr_css_attr_add_from_string(before, old.c_str());
    auto css = sp_repr_css_attr_new();
    for (auto name : {"stroke-width", "stroke-dasharray", "stroke-dashoffset", "stroke-miterlimit"}) {
        if (auto value = sp_repr_css_property(before, name, nullptr)) sp_repr_css_set_property(css, name, value);
    }
    sp_repr_css_change(node, css, "style");
    sp_repr_css_attr_unref(css);
    sp_repr_css_attr_unref(before);
}

} // namespace

StrokePlan::StrokePlan(SPItem &root, Geom::Affine target, TransformReason why)
    : _root(root), _target(target)
{
    auto before = sp_item_transform_repr(&root);
    auto parent = cast<SPItem>(root.parent);
    auto world = parent ? parent->i2doc_affine() : Geom::identity();
    if (!regular(before) || !regular(target) || !regular(world)) {
        _valid = false;
        return;
    }
    _delta = before.inverse() * target;
    auto edit = world.inverse() * _delta * world;
    _stretch = why != TransformReason::Move && (!similarity(edit) || std::abs(edit.descrim() - 1) > 1e-10);
    auto prefs = Preferences::get();
    if (prefs->getBool("/options/preservetransform/value", false)) return;
    // The ordinary optimizer is fine for an unstroked shape with a unit
    // frame. For a pen, even embedding an old uniform scale on a move
    // would change its stored width. Keep that frame and its style intact.
    if (!_stretch && root.style->stroke.isNone() && !is<SPGroup>(&root) &&
        similarity(before * world) && similarity(world) && std::abs(before.descrim() - 1) <= 1e-10 &&
        why != TransformReason::ReplaceMatrix) return;
    // A direct edit of a referenced shape must still use the original
    // shape's own optimizer and clone compensation. Never change its type.
    if (linked_shape(root) || root.unoptimized() || root.style->getFilter() ||
        (!basic(root) && !is<SPGroup>(&root))) return;
    _rigid = !_stretch && why != TransformReason::ReplaceMatrix && basic(root) &&
             similarity(before * world) && similarity(world) && std::abs(before.descrim() - 1) <= 1e-10;
    if (_stretch && prefs->getBool("/options/transform/stroke", true)) _factor = edit.descrim();
    if (is<SPGroup>(&root)) keep_links(root);
    plan(root, target, world, world, world);
}

bool StrokePlan::keep_links(SPItem &item)
{
    // Count incoming references on artwork, not references to a gradient
    // in defs, or a use of the entire selected group. Consumers may be
    // under a different branch. Keep every frame on either path intact.
    auto use = cast<SPUse>(&item);
    auto original = use ? use->get_original() : nullptr;
    if (&item != &_root && (item.hrefcount || (original && _root.isAncestorOf(original)) ||
        SP_IS_TEXT_TEXTPATH(&item) || !item.style->shape_inside.hrefs.empty() ||
        (is<SPOffset>(&item) && cast<SPOffset>(&item)->sourceHref) ||
        item.getAttribute("inkscape:connection-start") || item.getAttribute("inkscape:connection-end") ||
        item.getAttribute("inkscape:path-effect"))) {
        _fixed.insert(&item);
        return true;
    }
    if (!is<SPGroup>(&item)) return false;
    bool linked = false;
    for (auto &child : item.children) {
        if (auto part = cast<SPItem>(&child); part && keep_links(*part)) linked = true;
    }
    if (linked) {
        _frames.insert(&item);
        // An opaque subtree cannot be planned leaf by leaf. Leave its
        // dependent descendants alone, including style compensation.
        if (&item != &_root && (item.style->getFilter() ||
            item.getRepr()->name() != std::string_view("svg:g"))) _fixed.insert(&item);
    }
    return linked;
}

void StrokePlan::plan(SPItem &item, Geom::Affine target, Geom::Affine old_parent,
                      Geom::Affine new_parent, Geom::Affine preview_parent)
{
    if (_fixed.contains(&item)) return;
    auto before = (&item == &_root ? sp_item_transform_repr(&item) : item.transform) * old_parent;
    auto during = item.transform * preview_parent;
    auto style = item.style;
    Node node{};
    node.item = &item;
    node.target = target;
    node.remaining = target;
    bool eligible = _stretch && regular(before) && regular(target) && !item.unoptimized() &&
                    !style->getFilter();
    node.group = eligible && is<SPGroup>(&item) && item.getRepr()->name() == std::string_view("svg:g");
    bool push = false;
    if (node.group) {
        // A clipped group's old frame keeps the region and the definition
        // unchanged. Its children can still bake in document coordinates.
        if (!_frames.contains(&item) && !item.getClipObject() && !item.getMaskObject()) {
            push = true;
            node.remaining = Geom::identity();
        }
    } else if (eligible && basic(item) && cast<SPShape>(&item)->curveForEdit() &&
               !cast<SPShape>(&item)->curveForEdit()->empty()) {
        node.bake = true;
        auto frame = similarity(new_parent) ? Geom::identity() : new_parent;
        node.embed = target * frame;
        node.post = frame.inverse();
        StrokeTransform dry{};
        auto rest = item.set_transform(node.embed, &dry);
        // Rotation and reflection may stay on a shape. A shear may not.
        if (!similarity(rest) && !style->stroke.isNone()) {
            node.convert = !is<SPPath>(&item);
            rest = Geom::identity();
        }
        node.remaining = rest * node.post;
    } else if (_rigid && item.canEmbedTransform(target)) {
        // Foretell what write_rigid leaves on the shape.
        StrokeTransform dry{};
        node.remaining = item.set_transform(target, &dry);
    }
    auto after = node.remaining * new_parent;
    auto expansion = regular(after) ? _factor * before.descrim() / after.descrim() : 1.;
    if (node.group || !_stretch || std::abs(expansion - 1) <= 1e-10 ||
        style->stroke_extensions.hairline || style->vector_effect.stroke) expansion = 1;
    auto &p = node.preview;
    p.transform = node.remaining * new_parent * preview_parent.inverse();
    p.expansion = p.width_expansion = p.dash_expansion = p.offset_expansion = expansion;
    node.width = style->stroke_width.computed * expansion;
    node.offset = style->stroke_dashoffset.computed * expansion;
    for (auto const &v : style->stroke_dasharray.values) node.dashes.push_back(v.computed * expansion);
    bool recurse = node.group;
    auto pushed = push ? target : Geom::identity();
    _nodes.push_back(std::move(node));
    if (recurse) {
        for (auto &child : item.children) {
            if (auto part = cast<SPItem>(&child)) {
                plan(*part, part->transform * pushed, before, after, during);
            }
        }
    }
}

void preview_fixed_paints(SPItem &item, unsigned key, bool gradient, bool pattern, Geom::Affine const &parent_delta,
                          std::unordered_set<SPItem *> const *fixed)
{
    if ((fixed && fixed->contains(&item)) || item.transform.isSingular()) return;
    auto delta = sp_item_transform_repr(&item) * parent_delta * item.transform.inverse();
    if (auto shape = cast<DrawingShape>(item.get_arenaitem(key))) {
        auto pinned = [=](SPPaintServer *server) {
            return (gradient && is<SPGradient>(server)) || (pattern && is<SPPattern>(server));
        };
        shape->setPaintPreview(delta, pinned(item.style->getFillPaintServer()),
                               pinned(item.style->getStrokePaintServer()));
    } else if (is<SPGroup>(&item)) {
        for (auto &child : item.children) {
            if (auto part = cast<SPItem>(&child)) preview_fixed_paints(*part, key, gradient, pattern, delta, fixed);
        }
    }
}

void StrokePlan::preview(unsigned key) const
{
    // Clear any overrides from the previous pointer position. Every child
    // gets the pen it will have after release, relative to its live parent.
    _root.setTransformPreview(key, std::nullopt);
    for (auto const &node : _nodes) {
        if (_stretch && !node.group) node.item->setTransformPreview(key, node.preview);
    }
    auto prefs = Preferences::get();
    bool gradients = !prefs->getBool("/options/transform/gradient", true);
    bool patterns = !prefs->getBool("/options/transform/pattern", true);
    if (gradients || patterns) preview_fixed_paints(_root, key, gradients, patterns, {}, &_fixed);
}

void StrokePlan::preview_copy(SPItem &shadow, unsigned key) const
{
    if (!_nodes.front().group) return;
    // A clone's drawing uses separate items backed by the original XML.
    // Its root is already displayed in the requested frame. Reuse each
    // child's local pen without changing the clone or any representation.
    std::unordered_map<XML::Node *, StrokeTransform const *> pens;
    for (auto const &node : _nodes) {
        if (!node.group) pens.emplace(node.item->getRepr(), &node.preview);
    }
    auto apply = [&](auto &&visit, SPItem &item) -> void {
        if (auto found = pens.find(item.getRepr()); found != pens.end()) {
            item.setTransformPreview(key, *found->second);
        } else if (is<SPGroup>(&item)) {
            for (auto &child : item.children) {
                if (auto part = cast<SPItem>(&child)) visit(visit, *part);
            }
        }
    };
    apply(apply, shadow);
}

SPItem *StrokePlan::commit(ObjectSet *selection)
{
    if (!_valid) {
        _root.set_item_transform(sp_item_transform_repr(&_root));
        return &_root;
    }
    if (!active()) {
        _root.doWriteTransform(_target);
        return &_root;
    }
    if (_rigid) {
        write_rigid(_root, _target);
        return &_root;
    }
    if (!_stretch) {
        auto prefs = Preferences::get();
        if (!prefs->getBool("/options/transform/gradient", true) ||
            !prefs->getBool("/options/transform/pattern", true) ||
            !prefs->getBool("/options/transform/hatch", true)) {
            prepare_transform_paints(_root, _delta, &_fixed);
        }
        // updateRepr would serialize all the CSS, including rounded widths.
        _root.set_item_transform(_target);
        _root.getRepr()->setAttributeOrRemoveIfEmpty("transform", sp_svg_transform_write(_target));
        _root._transformed_signal.emit(&_delta, &_root);
        return &_root;
    }
    prepare_transform_paints(_root, _delta, &_fixed);
    for (auto &node : _nodes) {
        auto item = node.item;
        if (node.group && _frames.contains(item)) {
            // SPGroup::updateRepr also serializes every descendant, including
            // the protected source. Only the outer frame actually moved.
            if (item == &_root) {
                item->set_item_transform(node.remaining);
                item->getRepr()->setAttributeOrRemoveIfEmpty("transform", sp_svg_transform_write(node.remaining));
            }
            continue;
        }
        if (node.convert) node.item = item = as_path(*item, selection);
        if (node.bake) {
            auto baked = node.target * node.remaining.inverse();
            auto clip = item->getClipObject();
            auto mask = item->getMaskObject();
            move_resource(*item, clip, true, clip && clip->clippath_units(), baked);
            move_resource(*item, mask, false, mask && mask->mask_content_units(), baked);
            if ((clip || mask) && is<SPPath>(item)) {
                // The legacy optimizer refuses a clip or mask unconditionally.
                // We moved its coordinate system above, so bake the very same
                // affine into the path, without changing LPE settings.
                auto path = cast<SPPath>(item);
                path->setCurve(*path->curveForEdit() * baked);
                path->adjust_pattern(baked);
                path->adjust_gradient(baked);
            } else {
                item->set_transform(node.embed);
            }
            box_angle_embed(*item, baked);
        } else if (!node.group && std::abs(node.preview.expansion - 1) > 1e-10) {
            item->adjust_stroke_width_recursive(node.preview.expansion);
        }
        item->set_item_transform(node.remaining);
        item->updateRepr();
        if (node.bake && !item->style->stroke.isNone() && !item->style->stroke_extensions.hairline) {
            set_pen(*item, node.width, node.offset, node.dashes);
        }
    }
    auto result = _nodes.front().item;
    result->_transformed_signal.emit(&_delta, result);
    return result;
}

SPItem *transform_item(SPItem &item, Geom::Affine target, TransformReason why, ObjectSet *selection)
{
    if (why == TransformReason::ReplaceMatrix && linked_shape(item)) {
        item.set_item_transform(target);
        item.updateRepr();
        return &item;
    }
    return StrokePlan(item, target, why).commit(selection);
}

} // namespace Inkscape

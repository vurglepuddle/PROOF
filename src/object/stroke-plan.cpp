// SPDX-License-Identifier: GPL-2.0-or-later
#include "stroke-plan.h"

#include <algorithm>
#include <charconv>
#include <unordered_map>

#include "box-frame.h"
#include "document.h"
#include "even-stroke.h"
#include "display/drawing-shape.h"
#include "object-set.h"
#include "preferences.h"
#include "sp-clippath.h"
#include "clip-transform.h"
#include "sp-ellipse.h"
#include "sp-flowtext.h"
#include "sp-flowregion.h"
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
#include "sp-symbol.h"
#include "sp-text.h"
#include "sp-textpath.h"
#include "sp-use.h"
#include "stroke-measure.h"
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

bool type(SPItem const &item)
{
    return is<SPText>(&item) || is<SPFlowtext>(&item);
}

// Repeated rotations of an anisotropic frame must preserve orthogonality
// and the ratio of its axes. The regular SVG formatter rounds each entry
// independently and can turn the final uniform frame into a slight shear.
std::string retained_matrix(Geom::Affine const &m)
{
    if (m.isIdentity()) return {};
    std::string out = "matrix(";
    char buf[G_ASCII_DTOSTR_BUF_SIZE];
    for (int i = 0; i < 6; ++i) {
        if (i) out += ' ';
        out += g_ascii_dtostr(buf, sizeof(buf), m[i]);
    }
    return out + ')';
}

// How far a matrix read back from the file can be from even without anyone
// seeing it. The panel calls a pen uneven from a millionth on.
bool shows_even(Geom::Affine const &m)
{
    double a = m[0]*m[0] + m[1]*m[1];
    double b = m[2]*m[2] + m[3]*m[3];
    return std::hypot(a - b, 2 * (m[0]*m[2] + m[1]*m[3])) <= 5e-7 * (a + b);
}

bool same_scale(double a, double b)
{
    return std::abs(a / b - 1) <= 1e-10;
}

// A clone whose strokes nobody sees: it only gives the shape of a clip or a text frame.
bool shape_only(SPUse const &use)
{
    for (auto p = use.parent; p; p = p->parent) {
        if (is<SPClipPath>(p) || is<SPFlowregion>(p) || is<SPFlowregionExclude>(p)) return true;
        if (is<SPGroup>(p)) return false;
    }
    return false;
}

// Whether anything in here has a stroke. A mask in here counts too.
bool has_stroke(SPObject const &object, std::unordered_set<SPObject const *> &masks)
{
    if (auto item = cast<SPItem>(&object)) {
        auto s = item->style;
        if (!is<SPGroup>(item) && !is<SPUse>(item) && s && !s->stroke.isNone() && s->stroke_width.computed > 0) return true;
        auto mask = item->getMaskObject(); // Masks can hold each other.
        if (mask && masks.insert(mask).second && has_stroke(*mask, masks)) return true;
    }
    return std::ranges::any_of(object.children, [&](auto const &child) { return has_stroke(child, masks); });
}

bool has_stroke(SPObject const &object)
{
    std::unordered_set<SPObject const *> masks;
    return has_stroke(object, masks);
}

bool has_masked_stroke(SPItem const &item)
{
    auto mask = item.getMaskObject();
    return mask && has_stroke(*mask);
}

// Whether a part of this has a mask with strokes. Then its parts are planned one by one.
bool has_masked_part(SPItem const &item)
{
    if (is<SPUse>(&item)) return false;
    return std::ranges::any_of(item.children, [](auto const &child) {
        auto part = cast<SPItem>(&child);
        return part && (has_masked_stroke(*part) || has_masked_part(*part));
    });
}

// Whether something else is made from a part of this.
bool has_links(SPObject const &object)
{
    if (is<SPItem>(&object) && object.hrefcount) return true;
    return !is<SPUse>(&object) && std::ranges::any_of(object.children, [](auto const &child) { return has_links(child); });
}

// Whether everything a clone shows has an even pen without an instruction.
// Leaves without a stroke count: they can get one later.
bool shows_even(SPItem &item)
{
    if (is<SPShape>(&item) || type(item)) return shows_even(to_page(item));
    for (auto &child : item.children) {
        if (auto part = cast<SPItem>(&child); part && !shows_even(*part)) return false;
    }
    return true;
}

} // namespace

void set_clone_pen(SPUse &use, double scale)
{
    if (!has_even_stroke(&use)) use.setAttribute(EVEN_STROKE, "true");
    if (same_scale(scale, 1)) {
        if (use.getAttribute(STROKE_SCALE)) use.removeAttribute(STROKE_SCALE);
    } else if (!same_scale(scale, clone_stroke_scale(use))) {
        char buf[G_ASCII_DTOSTR_BUF_SIZE];
        use.setAttribute(STROKE_SCALE, g_ascii_dtostr(buf, sizeof(buf), scale));
    }
}

namespace {

// Leave no instruction that changes nothing. "even" says that this edit may give one
// to a clone that had none.
void write_clone_pen(SPUse &use, double scale, bool even)
{
    if (!same_scale(scale, 1) ||
        ((even || has_even_stroke(&use)) && use.child && !shows_even(*use.child))) {
        set_clone_pen(use, scale);
        return;
    }
    if (use.getAttribute(EVEN_STROKE)) use.removeAttribute(EVEN_STROKE);
    if (use.getAttribute(STROKE_SCALE)) use.removeAttribute(STROKE_SCALE);
}

// The mask's strokes follow changes of frame, but never a width typed for
// the clone itself. Keep their factor separate and drop it on a full return.
void write_clone_mask_pen(SPUse &use, double next_scale, bool reshape)
{
    auto owner = use.child;
    if (!owner || !owner->getMaskObject() || !can_set_mask_pen(*owner)) return;
    auto const by = next_scale / clone_stroke_scale(use);
    if (!reshape && same_scale(by, 1.)) return;
    auto const scale = clone_mask_pen(*owner).value_or(1.) * by;
    if (same_scale(scale, 1.)) {
        auto const frame = to_page(*owner);
        auto const needs_pen = std::ranges::any_of(owner->getMaskObject()->children, [&](auto const &child) {
            auto part = cast<SPShape>(&child);
            return part && !part->style->stroke.isNone() && !shows_even(part->transform * frame);
        });
        if (!needs_pen) {
            if (use.getAttribute(MASK_PEN_SCALE)) use.removeAttribute(MASK_PEN_SCALE);
            return;
        }
    }
    char value[G_ASCII_DTOSTR_BUF_SIZE];
    use.setAttribute(MASK_PEN_SCALE, g_ascii_dtostr(value, sizeof(value), scale));
}

template <typename Visit> void each_item(SPItem &root, Visit &&visit)
{
    visit(root);
    if (is<SPUse>(&root)) return; // Its child belongs to the original.
    for (auto &child : root.children) {
        if (auto item = cast<SPItem>(&child)) each_item(*item, visit);
    }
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
    if (auto definition = cast<SPClipPath>(resource)) {
        auto const tr = Inkscape::clip_transform(*definition);
        if (!tr.isIdentity() || definition->getClipObject()) {
            definition->getRepr()->setAttributeOrRemoveIfEmpty("transform", sp_svg_transform_write(tr * move));
            return;
        }
    }
    for (auto &child : resource->children) {
        if (auto part = cast<SPItem>(&child)) {
            part->setAttribute("transform", sp_svg_transform_write(part->transform * move));
        }
    }
}

} // namespace

void write_pen(SPItem &item, double width, double offset, std::vector<double> const &dashes)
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

namespace {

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
    auto world = parent_to_page(root);
    if (!regular(before) || !regular(target) || !regular(world)) {
        _valid = false;
        return;
    }
    _delta = before.inverse() * target;
    auto edit = world.inverse() * _delta * world;
    auto clone = cast<SPUse>(&root);
    bool const flagged = has_even_stroke(&root);
    _settle = why == TransformReason::Settle;
    _reshape = _settle || (why != TransformReason::Move && !similarity(edit));
    _stretch = _reshape || (why != TransformReason::Move && std::abs(edit.descrim() - 1) > 1e-10);
    auto prefs = Preferences::get();
    _preserve = prefs->getBool("/options/preservetransform/value", false);
    // Ordinary edits still go through the old optimizer, including text
    // positions and font sizes. A retained pen needs its frame preserved.
    bool const masked = _stretch && (has_masked_stroke(root) || has_masked_part(root));
    if (clone ? (!_stretch && !flagged) || shape_only(*clone)
              : !masked && !_reshape && !flagged && (_preserve || root.unoptimized() || root.style->getFilter() ||
                                          (!basic(root) && !is<SPGroup>(&root)))) return;
    // The ordinary optimizer is fine for an unstroked shape with a unit
    // frame. For a pen, even embedding an old uniform scale on a move
    // would change its stored width. Keep that frame and its style intact.
    if (!_stretch && root.style->stroke.isNone() && !clone && !is<SPGroup>(&root) && !type(root) &&
        similarity(before * world) && similarity(world) && std::abs(before.descrim() - 1) <= 1e-10 &&
        why != TransformReason::ReplaceMatrix) return;
    if (!is<SPShape>(&root) && !type(root) && !is<SPGroup>(&root) && !clone && !masked) return;
    _rigid = !_stretch && !_preserve && why != TransformReason::ReplaceMatrix && basic(root) &&
             !root.unoptimized() && !root.style->getFilter() &&
             similarity(before * world) && similarity(world) && std::abs(before.descrim() - 1) <= 1e-10;
    if (_stretch && prefs->getBool("/options/transform/stroke", true)) _factor = edit.descrim();
    if (is<SPGroup>(&root)) keep_links(root);
    plan(root, target, world, world, world);
    if (_stretch) plan_clones();
}

bool StrokePlan::keep_links(SPItem &item, bool shown)
{
    // Count incoming references on artwork, not references to a gradient
    // in defs, or a use of the entire selected group. Consumers may be
    // under a different branch. Keep every frame on either path intact.
    auto use = cast<SPUse>(&item);
    auto original = use ? use->get_original() : nullptr;
    bool linked = &item != &_root && (item.hrefcount || (original && _root.isAncestorOf(original)) ||
        SP_IS_TEXT_TEXTPATH(&item) || !item.style->shape_inside.hrefs.empty() ||
        (is<SPOffset>(&item) && cast<SPOffset>(&item)->sourceHref) ||
        item.getAttribute("inkscape:connection-start") || item.getAttribute("inkscape:connection-end") ||
        item.getAttribute("inkscape:path-effect"));
    if (linked) _fixed.insert(&item);
    // A clone elsewhere shows these points in a frame of its own. Only the
    // pens can change here, and the clone takes that back for itself.
    shown |= &item != &_root && item.hrefcount;
    if (shown) _shown.insert(&item);
    if (is<SPGroup>(&item)) {
        for (auto &child : item.children) {
            if (auto part = cast<SPItem>(&child); part && keep_links(*part, shown)) linked = true;
        }
        if (linked || shown) _frames.insert(&item);
    }
    return linked;
}

/**
 * What a clone shows is as wide as its original's strokes, times the clone's frame, times
 * the clone's own scale. This edit changes the first two; the scale makes up the difference,
 * whether the clone, its original or both are in here.
 */
void StrokePlan::plan_clones()
{
    std::unordered_map<SPObject *, Node *> nodes;
    for (auto &node : _nodes) nodes.emplace(node.item, &node);
    auto change = [&](SPObject *object) {
        for (auto p = object; p; p = p->parent) {
            if (auto found = nodes.find(p); found != nodes.end()) {
                auto const &node = *found->second;
                return regular(node.before) && regular(node.after)
                    ? _factor * node.before.descrim() / node.after.descrim() : 1.;
            }
        }
        return 1.;
    };
    std::unordered_set<SPUse *> done;
    each_item(_root, [&](SPItem &item) {
        if (auto use = cast<SPUse>(&item); use && !shape_only(*use)) {
            auto original = use->get_original();
            auto by = change(use);
            if (original && _root.isAncestorOf(original)) by /= change(original->parent);
            auto const old = clone_stroke_scale(*use);
            auto const scale = same_scale(by, 1) ? old : old * by;
            if (auto found = nodes.find(use); found != nodes.end()) {
                auto &node = *found->second;
                node.scale = scale;
                node.preview.expansion = node.preview.width_expansion = node.preview.dash_expansion =
                    node.preview.offset_expansion = scale / old;
            } else {
                _clones.emplace_back(use, scale);
            }
        }
        if (&item == &_root) return;
        for (auto ref : item.hrefList) {
            auto use = cast<SPUse>(ref);
            if (!use || use->cloned || _root.isAncestorOf(use) || shape_only(*use) || !done.insert(use).second) continue;
            auto const by = change(item.parent);
            if (!same_scale(by, 1)) _clones.emplace_back(use, clone_stroke_scale(*use) / by);
        }
    });
    for (auto &node : _nodes) {
        auto use = node.host < 0 || node.still ? nullptr : cast<SPUse>(node.item);
        if (!use) continue;
        auto const by = regular(node.before) && regular(node.after) ? _factor * node.before.descrim() / node.after.descrim() : 1.;
        auto const old = clone_stroke_scale(*use);
        node.scale = same_scale(by, 1) ? old : old * by;
        node.preview.expansion = node.preview.width_expansion = node.preview.dash_expansion =
            node.preview.offset_expansion = node.scale / old;
    }
}

bool StrokePlan::planned(SPMask const &mask) const
{
    return std::ranges::any_of(_masks, [&](auto const &m) { return m.mask == &mask; });
}

/**
 * A mask is shown in the frame of its object, so its strokes stretch along with it. Give what it
 * holds the same care as the object's own parts. Its other art goes where it always went.
 */
void StrokePlan::plan_mask(int host)
{
    auto const &node = _nodes[host];
    auto &item = *node.item;
    auto mask = item.getMaskObject();
    if (!_stretch || !mask || !regular(node.before) || !regular(node.after) || !regular(node.live) || !has_stroke(*mask)) return;
    for (int i = host; i >= 0; i = _nodes[i].host) { // A mask can come back in itself.
        if (std::ranges::any_of(_masks, [&](auto const &m) { return m.mask == mask && m.host == _nodes[i].host; })) return;
    }
    auto fit = Geom::identity();
    if (mask->mask_content_units()) {
        auto box = item.geometricBounds();
        if (!box) return;
        fit = Geom::Scale(box->dimensions()) * Geom::Translate(box->min());
        if (!regular(fit)) return;
    }
    // What went into the points of the object goes into its mask.
    auto const move = node.bake ? fit * node.target * node.remaining.inverse() : Geom::identity();
    _masks.push_back({host, mask, node.bake && mask->mask_content_units()});
    auto const before = fit * node.before, after = node.bake ? node.after : fit * node.after, live = fit * node.live;
    for (auto &child : mask->children) {
        if (auto part = cast<SPItem>(&child)) plan(*part, part->transform * move, before, after, live, host);
    }
}

void StrokePlan::plan(SPItem &item, Geom::Affine target, Geom::Affine old_parent,
                      Geom::Affine new_parent, Geom::Affine preview_parent, int host)
{
    // Whatever other objects are made from keeps its points and its frame.
    // Its own strokes are evened out like any others.
    bool const fixed = _fixed.contains(&item);
    bool const shown = _shown.contains(&item);
    auto before = (&item == &_root ? sp_item_transform_repr(&item) : item.transform) * old_parent;
    auto during = item.transform * preview_parent;
    auto style = item.style;
    Node node{};
    node.item = &item;
    node.target = target;
    node.remaining = target;
    node.host = host;
    node.still = host >= 0 && ((!is<SPShape>(&item) && !type(item) && !is<SPGroup>(&item) && !is<SPUse>(&item)) ||
                               !has_stroke(item) || has_links(item));
    if (node.still) {
        node.before = before;
        node.after = target * new_parent;
        node.live = during;
        _nodes.push_back(std::move(node));
        return;
    }
    bool stretch = _stretch && regular(before) && regular(target);
    bool eligible = stretch && !_preserve && !item.unoptimized() && !style->getFilter();
    bool const keeps = _frames.contains(&item);
    std::string_view const name = item.getRepr()->name();
    bool const parts = _reshape || keeps || (is<SPGroup>(&item) && has_masked_part(item));
    node.group = is<SPGroup>(&item) && stretch &&
                 ((name == "svg:g" && (eligible || parts)) || ((name == "svg:a" || name == "svg:switch") && parts));
    node.use = is<SPUse>(&item);
    bool push = false;
    if (node.use) {
        // Only its frame and its scale can change: see plan_clones().
    } else if (node.group) {
        // A clipped group's old frame keeps the region and the definition
        // unchanged. Its children can still bake in document coordinates.
        if (eligible && name == "svg:g" && !keeps && !item.getClipObject() && !item.getMaskObject()) {
            push = true;
            node.remaining = Geom::identity();
        }
    } else if (eligible && !fixed && !shown && basic(item) && cast<SPShape>(&item)->curveForEdit() &&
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
        // The original of a clone stays the object it is. So does one that is only settled.
        if (node.convert && (item.hrefcount || _settle)) {
            node.bake = node.convert = false;
            node.remaining = target;
        }
    } else if (_rigid && item.canEmbedTransform(target)) {
        // Foretell what write_rigid leaves on the shape.
        StrokeTransform dry{};
        node.remaining = item.set_transform(target, &dry);
    }
    auto after = node.remaining * new_parent;
    node.before = before;
    node.after = after;
    node.live = during;
    auto expansion = regular(after) ? _factor * before.descrim() / after.descrim() : 1.;
    node.retained = stretch && (_reshape || shown || has_even_stroke(&item)) &&
                    !node.bake && (type(item) || is<SPShape>(&item));
    if (node.group || node.use || !_stretch || std::abs(expansion - 1) <= 1e-10 ||
        (!type(item) && (style->stroke_extensions.hairline || style->vector_effect.stroke))) expansion = 1;
    if (node.retained) {
        node.even = !similarity(after);
        // Read all spans before changing any inherited style. Use absolute
        // local lengths so subsequent font edits cannot change the pen.
        auto record = [&](auto &&visit, SPItem &part) -> void {
            auto s = part.style;
            if (!s->stroke.isNone() && !s->stroke_extensions.hairline && !s->vector_effect.stroke) {
                auto &pen = node.spans.emplace_back();
                pen.item = &part;
                pen.width = s->stroke_width.computed * expansion;
                pen.offset = s->stroke_dashoffset.computed * expansion;
                for (auto const &d : s->stroke_dasharray.values) pen.dashes.push_back(d.computed * expansion);
            }
            if (!type(item)) return;
            for (auto &child : part.children) {
                auto run = cast<SPItem>(&child);
                if (run && !is<SPShape>(run) && !is<SPUse>(run) && !is<SPFlowregion>(run) &&
                    !is<SPFlowregionExclude>(run)) visit(visit, *run);
            }
        };
        record(record, item);
    }
    auto &p = node.preview;
    p.transform = node.remaining * new_parent * preview_parent.inverse();
    if (node.even) p.transform = pen_space(after).inverse() * p.transform;
    p.expansion = p.width_expansion = p.dash_expansion = p.offset_expansion = expansion;
    // Decorations inherit the pen of the element declaring them. When
    // that is outside this text its local width has not changed.
    if (stroke_style(*style).own_decoration) p.decoration_expansion = expansion;
    node.width = style->stroke_width.computed * expansion;
    node.offset = style->stroke_dashoffset.computed * expansion;
    for (auto const &v : style->stroke_dasharray.values) node.dashes.push_back(v.computed * expansion);
    bool recurse = node.group;
    auto pushed = push ? target : Geom::identity();
    int const index = _nodes.size();
    _nodes.push_back(std::move(node));
    if (recurse) {
        for (auto &child : item.children) {
            if (auto part = cast<SPItem>(&child)) {
                plan(*part, part->transform * pushed, before, after, during, host);
            }
        }
    }
    plan_mask(index);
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
    auto inside = [&](SPUse &use, double scale, Geom::Affine const &after, Geom::Affine const &live) {
        if (!use.child) return;
        auto const xy = Geom::Affine(use.get_xy_offset());
        auto const own = use.child->transform * xy;
        preview_clone(use, scale, own * after, own * live, xy * live, 1, key);
    };
    auto const page_key = key;
    for (auto const &node : _nodes) {
        if (!_stretch || node.group || node.still) continue;
        key = key_of(node, page_key);
        if (!key) continue;
        if (auto use = cast<SPUse>(node.item)) {
            inside(*use, node.scale, node.after, node.live);
        } else {
            node.item->setTransformPreview(key, node.preview);
        }
    }
    key = page_key;
    // Clones in a group whose parts weren't planned one by one.
    for (auto [use, scale] : _clones) {
        if (!_root.isAncestorOf(use)) continue;
        auto more = use->transform;
        for (auto p = cast<SPItem>(use->parent); p; p = cast<SPItem>(p->parent)) {
            auto node = std::ranges::find(_nodes, p, &Node::item);
            if (node != _nodes.end()) {
                inside(*use, scale, more * node->after, more * node->live);
                break;
            }
            more *= p->transform;
        }
    }
    auto prefs = Preferences::get();
    bool gradients = !prefs->getBool("/options/transform/gradient", true);
    bool patterns = !prefs->getBool("/options/transform/pattern", true);
    if (gradients || patterns) preview_fixed_paints(_root, key, gradients, patterns, {}, &_fixed);
}

// A mask is drawn once for every drawing of its object, under a key of that drawing's own.
unsigned StrokePlan::key_of(Node const &node, unsigned key) const
{
    if (node.host < 0) return key;
    auto const &host = _nodes[node.host];
    auto const above = key_of(host, key);
    auto view = above ? host.item->get_arenaitem(above) : nullptr;
    return view && view->key() ? view->key() + ITEM_KEY_MASK : 0;
}

struct StrokePlan::Shown {
    std::unordered_map<XML::Node *, Node const *> nodes;
    double expansion;
    unsigned key;
};

void StrokePlan::preview_clone(SPUse &use, double scale, Geom::Affine const &after, Geom::Affine const &live,
                               Geom::Affine const &live_parent, double expansion, unsigned key) const
{
    if (use.child) preview_shown(*use.child, scale, has_even_stroke(&use), after, live, live_parent, expansion, key);
}

void StrokePlan::preview_shown(SPItem &item, double scale, bool even, Geom::Affine const &after,
                               Geom::Affine const &live, Geom::Affine const &live_parent, double expansion,
                               unsigned key) const
{
    if (!regular(live_parent)) return;
    // A clone's drawing uses separate items backed by the original XML, so
    // they are found by it. Neither the clone nor any XML is changed.
    Shown shown{{}, expansion, key};
    for (auto const &node : _nodes) shown.nodes.emplace(node.item->getRepr(), &node);
    show(item, after, live, live_parent, scale, _reshape || scale != 1 || even, shown);
}

void StrokePlan::show(SPItem &item, Geom::Affine const &after, Geom::Affine const &live,
                      Geom::Affine const &live_parent, double scale, bool even, Shown const &shown) const
{
    auto found = shown.nodes.find(item.getRepr());
    auto node = found == shown.nodes.end() ? nullptr : found->second;
    auto inside = [&](SPItem &child, Geom::Affine const &more, double scale, bool even) {
        auto own = shown.nodes.find(child.getRepr());
        auto const &rest = own == shown.nodes.end() ? child.transform : own->second->remaining;
        show(child, rest * more * after, child.transform * more * live, more * live, scale, even, shown);
    };
    if (auto use = cast<SPUse>(&item)) {
        auto const own = node ? node->scale : clone_stroke_scale(*use);
        auto value = use->getAttribute(EVEN_STROKE);
        even |= own != 1 || (value && value == std::string_view("true"));
        if (use->child) inside(*use->child, use->get_xy_offset(), scale * own, even);
    } else if (is<SPGroup>(&item)) {
        auto symbol = cast<SPSymbol>(&item);
        if (node && !node->group && shown.expansion != node->preview.expansion) {
            // Its parts weren't planned one by one: all follow it.
            auto parts = shown;
            parts.expansion = node->preview.expansion;
            parts.nodes.erase(item.getRepr());
            show(item, after, live, live_parent, scale, even, parts);
            return;
        }
        for (auto &child : item.children) {
            if (auto part = cast<SPItem>(&child)) inside(*part, symbol ? symbol->c2p : Geom::identity(), scale, even);
        }
    } else if (is<SPShape>(&item) || type(item)) {
        StrokeTransform pen{};
        if (node) {
            pen = node->preview;
        } else {
            pen.expansion = pen.width_expansion = pen.dash_expansion = pen.offset_expansion = shown.expansion;
        }
        pen.transform = after * live_parent.inverse();
        auto value = item.getAttribute(EVEN_STROKE);
        if (even || (node ? node->even : value && value == std::string_view("true"))) {
            pen.transform = Geom::Scale(scale) * pen_space(after).inverse() * pen.transform;
        }
        item.setTransformPreview(shown.key, pen);
    }
    if ((even || (_stretch && node)) && item.getMaskObject() && can_set_mask_pen(item)) {
        auto factor = clone_mask_pen(item).value_or(1.) * scale / stroke_scale(&item);
        // The mask itself is edited when its source is selected. The clone
        // still sees the old mask XML until release, so include that change
        // once, whether the source's new frame is retained or baked.
        if (node && _stretch && regular(node->before) && regular(node->after)) {
            factor *= _factor * node->before.descrim() / node->after.descrim();
        }
        show_clone_mask(item, shown.key, after, live, factor);
    }
}

void preview_clone_of(SPItem &original, SPUse &use, Geom::Affine const &final, unsigned key)
{
    auto view = use.child ? use.child->get_arenaitem(key) : nullptr;
    if (!view || use.transform.isSingular()) return;
    auto parent = cast<SPItem>(use.parent);
    auto const world = parent ? parent->i2doc_affine() : Geom::identity();
    auto const place = Geom::Affine(use.get_xy_offset());
    auto const correction = place * final * use.get_parent_transform().inverse();
    view->setTransformPreview(original.transform * correction);
    StrokePlan plan(original, original.transform, TransformReason::Edit);
    auto stroke = original.getStrokeTransform(original.transform);
    if (!plan.active() && !has_even_stroke(&use)) {
        stroke.transform *= correction;
        use.child->setTransformPreview(key, stroke);
        return;
    }
    // Clear what an earlier pointer position left on its parts.
    use.child->setTransformPreview(key, std::nullopt);
    auto const live_parent = use.get_parent_transform() * world;
    auto const &rest = plan.active() ? plan.root_frame() : stroke.transform;
    plan.preview_clone(use, clone_stroke_scale(use), rest * place * final * world,
                       original.transform * correction * live_parent, live_parent,
                       plan.active() ? 1. : stroke.expansion, key);
}

namespace {
// Every place a clone of a group around "item" shows it.
template <typename Visit> void each_shown_in_groups(SPItem &item, Visit &&visit)
{
    std::vector<XML::Node *> path{item.getRepr()};
    for (auto group = item.parent; group; group = group->parent) {
        for (auto ref : group->hrefList) {
            auto use = cast<SPUse>(ref);
            if (!use || use->cloned || !use->child) continue;
            SPObject *shown = use->child;
            for (auto step = path.rbegin(); shown && step != path.rend(); ++step) {
                auto found = std::ranges::find_if(shown->children, [&](auto &child) { return child.getRepr() == *step; });
                shown = found == shown->children.end() ? nullptr : &*found;
            }
            if (auto part = cast<SPItem>(shown)) visit(*part);
        }
        path.push_back(group->getRepr());
    }
}
} // namespace

void preview_in_groups(SPItem &item, unsigned key)
{
    each_shown_in_groups(item, [&](SPItem &shown) {
        auto view = shown.get_arenaitem(key);
        auto parent = cast<SPItem>(shown.parent);
        if (!view || !parent || shown.transform.isSingular()) return;
        view->setTransformPreview(item.transform);
        StrokePlan plan(item, item.transform, TransformReason::Edit);
        auto stroke = item.getStrokeTransform(item.transform);
        shown.setTransformPreview(key, std::nullopt);
        if (!plan.active() && !has_even_stroke(parent)) {
            shown.setTransformPreview(key, stroke);
            return;
        }
        auto const world = i2anc_affine(&shown, nullptr);
        auto const frame = shown.transform.inverse() * world;
        auto const &rest = plan.active() ? plan.root_frame() : stroke.transform;
        plan.preview_shown(shown, stroke_scale(parent), has_even_stroke(parent), rest * frame, item.transform * frame,
                           frame, plan.active() ? 1. : stroke.expansion, key);
    });
}

void clear_preview_in_groups(SPItem &item, unsigned key)
{
    each_shown_in_groups(item, [&](SPItem &shown) {
        if (auto view = shown.get_arenaitem(key)) {
            view->setTransformPreview(std::nullopt);
            shown.setTransformPreview(key, std::nullopt);
        }
    });
}

void scale_strokes(SPItem &root, double expansion)
{
    // A clone's child is the ghost of its original: we must not touch it. A width of the
    // clone's own does nothing where the original has one, so the clone carries a factor.
    if (is<SPUse>(&root)) return;
    root.adjust_stroke(expansion);
    for (auto &child : root.children) {
        if (auto item = cast<SPItem>(&child)) scale_strokes(*item, expansion);
    }
}

void scale_clone_pens(SPItem &root, double expansion)
{
    if (same_scale(expansion, 1)) return;
    std::unordered_set<SPUse *> done;
    each_item(root, [&](SPItem &item) {
        if (auto use = cast<SPUse>(&item); use && !use->cloned && !shape_only(*use)) {
            auto original = use->get_original();
            if (!original || &root == use || !root.isAncestorOf(original)) {
                write_clone_pen(*use, clone_stroke_scale(*use) * expansion, false);
            }
        }
        if (&item == &root) return;
        for (auto ref : item.hrefList) {
            auto use = cast<SPUse>(ref);
            if (!use || use->cloned || root.isAncestorOf(use) || shape_only(*use) || !done.insert(use).second) continue;
            write_clone_pen(*use, clone_stroke_scale(*use) / expansion, false);
        }
    });
}

void settle_clones(SPItem &root)
{
    std::unordered_set<SPUse *> seen;
    std::vector<SPUse *> clones;
    auto follow = [&](SPObject &object) {
        if (auto use = cast<SPUse>(&object); use && !use->cloned && seen.insert(use).second) clones.push_back(use);
        for (auto ref : object.hrefList) {
            auto use = cast<SPUse>(ref);
            if (use && !use->cloned && seen.insert(use).second) clones.push_back(use);
        }
    };
    auto around = [&](SPObject *object) {
        for (; object; object = object->parent) follow(*object);
    };
    each_item(root, follow);
    around(root.parent);
    // A clone is shown again by the clones of whatever holds it.
    for (size_t i = 0; i < clones.size(); ++i) around(clones[i]);
    for (auto use : clones) {
        if (!shape_only(*use)) write_clone_pen(*use, clone_stroke_scale(*use), true);
    }
}

namespace {

struct CloneWidth {
    SPUse *use;
    double first; // Wanted for the first stroke it shows.
};

// A clone's pen factor multiplies every length, including the dash phase.
// When dashes should stay put, use ordinary SVG inheritance if the clone
// controls either the width or the entire dash pattern. Never write to
// the shared source or to its copy in the shadow tree.
bool fit_fixed_dashes(SPUse &use, double by)
{
    auto const shape = cast<SPShape>(use.child);
    if (!shape || use.hrefcount || shape->hasMarkers() || !std::isfinite(by) || by <= 0) return false;
    // Another instance of an ancestor can supply a different width or
    // phase. A local override here would also replace that inheritance.
    for (auto ancestor = use.parent; ancestor; ancestor = ancestor->parent) {
        if (ancestor->hrefcount) return false;
    }
    auto const &shown = *shape->style;
    if (!shown.stroke.isColor() || shown.stroke_extensions.hairline || shown.vector_effect.stroke ||
        shown.stroke_dasharray.values.empty() || !shown.stroke_dasharray.is_valid()) return false;

    auto const &local = *use.style;
    // The style rewrite cannot preserve inline !important flags.
    if (std::ranges::any_of(local.properties(), [](auto const prop) {
            return prop->important && prop->style_src == SPStyleSrc::STYLE_PROP;
        })) return false;
    auto inherits = [](auto const &prop) { return !prop.set || prop.inherit; };
    auto owned = [&](auto const &prop) {
        return !inherits(prop) && !prop.important && prop.style_src != SPStyleSrc::STYLE_SHEET;
    };
    auto absolute = [](auto const &length) {
        return length.unit <= SP_CSS_UNIT_IN && std::isfinite(length.computed);
    };
    // Keep the full correction without exponent notation in the SVG style.
    auto number = [](double value) {
        char buf[350]; // Also fits subnormal doubles in fixed notation.
        auto const [end, ec] = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed);
        return ec == std::errc{} ? std::string(buf, end) : std::string{};
    };
    if (inherits(shown.stroke_width)) {
        // The use supplies the width. Leave both the source's dashes and
        // any existing scale from an earlier transform exactly as they are.
        auto const width = local.stroke_width.computed * by;
        if ((local.stroke_width.set && !owned(local.stroke_width)) || !absolute(local.stroke_width) ||
            !(width > 0 && std::isfinite(width))) return false;
        auto const value = number(width);
        if (value.empty()) return false;
        auto css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, "stroke-width", value.c_str());
        sp_repr_css_change(use.getRepr(), css, "style");
        sp_repr_css_attr_unref(css);
        return true;
    }

    // An explicit source width requires the pen factor. Cancel it only
    // in dashes the use already owns, including a nonzero phase.
    if (!inherits(shown.stroke_dasharray) || !owned(local.stroke_dasharray)) return false;
    auto const offset = shown.stroke_dashoffset.computed / by;
    if (shown.stroke_dashoffset.computed != 0 &&
        (!inherits(shown.stroke_dashoffset) || !owned(local.stroke_dashoffset) ||
         !absolute(local.stroke_dashoffset) || !std::isfinite(offset) || offset == 0)) return false;
    std::string list;
    for (auto const &dash : local.stroke_dasharray.values) {
        auto const length = dash.computed / by;
        if (!absolute(dash) || !std::isfinite(length) || !(length > 1e-8)) return false;
        auto const value = number(length);
        if (value.empty()) return false;
        if (!list.empty()) list += ',';
        list += value;
    }
    auto const scale = clone_stroke_scale(use) * by;
    auto const phase = number(offset);
    if (list.empty() || phase.empty() || !std::isfinite(scale) || scale <= 0) return false;
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "stroke-dasharray", list.c_str());
    if (offset != 0) sp_repr_css_set_property(css, "stroke-dashoffset", phase.c_str());
    sp_repr_css_change(use.getRepr(), css, "style");
    sp_repr_css_attr_unref(css);
    write_clone_pen(use, scale, false);
    return true;
}

bool fit_clone_widths(std::vector<CloneWidth> const &clones, bool several, bool dashes)
{
    bool scaled_dashes = false;
    // One clone can show another, so go round until nothing changes any more.
    for (size_t turn = 0; turn < clones.size() + 2; ++turn) {
        bool changed = false;
        for (auto [use, wanted] : clones) {
            use->document->ensureUpToDate();
            std::optional<double> first;
            bool uneven = false, mixed = false, dashed = false;
            measure_strokes(*use, [&](SPItem &, PrintedStroke const &pen) {
                if (pen.resource) return;
                if (!first) first = pen.major;
                dashed |= pen.clone_dashes;
                uneven |= pen.uneven();
                mixed |= std::abs(pen.major - *first) > 1e-6 * *first;
            });
            if (!first) continue;
            if (uneven) {
                set_clone_pen(*use, clone_stroke_scale(*use));
            } else if ((mixed && !several) || std::abs(wanted - *first) <= 1e-9 * wanted) {
                continue;
            } else {
                if (dashes || !fit_fixed_dashes(*use, wanted / *first)) {
                    auto const before = clone_stroke_scale(*use);
                    write_clone_pen(*use, before * wanted / *first, false);
                    if (!dashes && dashed && !same_scale(before, clone_stroke_scale(*use))) scaled_dashes = true;
                }
            }
            changed = true;
        }
        if (!changed) break;
    }
    return scaled_dashes;
}

} // namespace

bool match_clone_widths(std::vector<SPItem *> const &items, double width)
{
    if (!std::isfinite(width) || width <= 0) return false;
    std::vector<CloneWidth> clones;
    std::unordered_set<SPItem *> done;
    for (auto root : items) {
        each_item(*root, [&](SPItem &item) {
            auto use = cast<SPUse>(&item);
            if (use && !use->cloned && !shape_only(*use) && done.insert(use).second) clones.push_back({use, width});
        });
    }
    return fit_clone_widths(clones, false, Preferences::get()->getBool("/options/dash/scale", true));
}

bool scale_stroke_widths(std::vector<SPItem *> const &items, double by, bool dashes)
{
    if (!std::isfinite(by) || by <= 0) return false;
    struct Pen {
        SPItem *item;
        double width, offset;
        std::vector<double> dashes;
    };
    // Read them all before writing one: styles inherit, and clones follow.
    std::vector<Pen> pens;
    std::vector<CloneWidth> clones;
    std::unordered_set<SPItem *> done;
    auto read = [&](auto &self, SPItem &item) -> void {
        if (item.cloned || is<SPFlowregion>(&item) || is<SPFlowregionExclude>(&item) || !done.insert(&item).second) return;
        if (auto use = cast<SPUse>(&item)) {
            if (auto width = shown_stroke_width(*use); width && !shape_only(*use)) clones.push_back({use, *width * by});
            return;
        }
        auto const s = item.style;
        if (!is<SPGroup>(&item) && !s->stroke.isNone() && !s->stroke_extensions.hairline && !s->vector_effect.stroke) {
            auto &pen = pens.emplace_back(&item, s->stroke_width.computed * by, s->stroke_dashoffset.computed * by);
            if (dashes) for (auto const &dash : s->stroke_dasharray.values) pen.dashes.push_back(dash.computed * by);
        }
        for (auto &child : item.children) {
            if (auto part = cast<SPItem>(&child)) self(self, *part);
        }
    };
    for (auto item : items) read(read, *item);
    for (auto const &pen : pens) write_pen(*pen.item, pen.width, pen.offset, pen.dashes);
    return fit_clone_widths(clones, true, dashes);
}

// Give every object the mask planned for it, if others show the same one.
void StrokePlan::own_masks()
{
    for (auto &masking : _masks) {
        auto &host = *_nodes[masking.host].item;
        auto mask = host.getMaskObject();
        if (!mask) continue;
        bool const shared = std::ranges::any_of(mask->hrefList, [&](auto user) { return user != &host && !user->cloned; });
        if (shared) {
            auto original = mask->getRepr();
            auto copy = original->duplicate(original->document());
            copy->setAttribute("id", nullptr);
            original->parent()->appendChild(copy);
            auto own = cast<SPMask>(host.document->getObjectByRepr(copy));
            GC::release(copy);
            if (!own) continue;
            std::unordered_map<SPItem *, SPItem *> copies;
            auto pair = [&](auto &&self, SPObject &from, SPObject &to) -> void {
                auto b = to.children.begin();
                for (auto a = from.children.begin(); a != from.children.end() && b != to.children.end(); ++a, ++b) {
                    if (auto part = cast<SPItem>(&*a)) copies[part] = cast<SPItem>(&*b);
                    if (!is<SPUse>(&*a)) self(self, *a, *b);
                }
            };
            pair(pair, *mask, *own);
            auto turn_to = [&](SPItem *&item) {
                if (auto found = copies.find(item); found != copies.end() && found->second) item = found->second;
            };
            for (auto &node : _nodes) {
                if (node.host != masking.host) continue;
                turn_to(node.item);
                for (auto &pen : node.spans) turn_to(pen.item);
            }
            sp_style_set_property_url(&host, "mask", own, false);
            mask = own;
        }
        masking.mask = mask;
        if (masking.own_units) mask->setAttribute("maskContentUnits", "userSpaceOnUse");
    }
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
        _root.getRepr()->setAttributeOrRemoveIfEmpty("transform", has_even_stroke(&_root)
                                                   ? retained_matrix(_target) : sp_svg_transform_write(_target));
        _root._transformed_signal.emit(&_delta, &_root);
        return &_root;
    }
    prepare_transform_paints(_root, _delta, &_fixed);
    own_masks();
    for (auto &node : _nodes) {
        auto item = node.item;
        if (node.still) {
            if (node.remaining != item->transform) {
                item->setAttributeOrRemoveIfEmpty("transform", sp_svg_transform_write(node.remaining));
            }
            continue;
        }
        if (node.use) {
            if (item == &_root || node.remaining != item->transform) {
                if (node.remaining.isIdentity(1e-5 * node.remaining.descrim())) node.remaining = Geom::identity();
                item->set_item_transform(node.remaining);
                bool const exact = node.scale != 1 || !similarity(node.after);
                item->getRepr()->setAttributeOrRemoveIfEmpty("transform", exact
                                             ? retained_matrix(node.remaining) : sp_svg_transform_write(node.remaining));
            }
            continue;
        }
        if ((node.group && (_reshape || _frames.contains(item))) || node.retained) {
            // SPGroup::updateRepr also serializes every descendant, including
            // the protected source. Only the outer frame actually moved.
            if (item == &_root || node.remaining != item->transform) {
                item->set_item_transform(node.remaining);
                item->getRepr()->setAttributeOrRemoveIfEmpty("transform", node.retained
                                             ? retained_matrix(node.remaining) : sp_svg_transform_write(node.remaining));
            }
            if (node.retained) {
                if (node.even != has_even_stroke(item)) item->setAttribute(EVEN_STROKE, node.even ? "true" : nullptr);
                // An original's clones read the same style. Don't write what stays the same.
                bool const same = _shown.contains(item) && std::abs(node.preview.expansion - 1) <= 1e-10;
                for (auto const &pen : node.spans) {
                    if (!same) write_pen(*pen.item, pen.width, pen.offset, pen.dashes);
                }
            }
            continue;
        }
        // An original, a connector: nothing about it changes, so don't write it again.
        if (_fixed.contains(item) && !node.group && !node.bake && node.remaining == item->transform &&
            std::abs(node.preview.expansion - 1) <= 1e-10) continue;
        if (node.convert) node.item = item = as_path(*item, selection);
        if (node.bake) {
            if (item->getAttribute(EVEN_STROKE)) item->removeAttribute(EVEN_STROKE);
            auto baked = node.target * node.remaining.inverse();
            auto clip = item->getClipObject();
            auto mask = item->getMaskObject();
            move_resource(*item, clip, true, clip && clip->clippath_units(), baked);
            if (mask && !planned(*mask)) move_resource(*item, mask, false, mask->mask_content_units(), baked);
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
            scale_strokes(*item, node.preview.expansion);
        }
        item->set_item_transform(node.remaining);
        item->updateRepr();
        if (node.bake && !item->style->stroke.isNone() && !item->style->stroke_extensions.hairline) {
            write_pen(*item, node.width, node.offset, node.dashes);
        }
    }
    auto result = _nodes.front().item;
    for (auto &node : _nodes) {
        if (!node.use) continue;
        auto &use = *cast<SPUse>(node.item);
        if (!_settle && node.host < 0) write_clone_mask_pen(use, node.scale, _reshape);
        write_clone_pen(use, node.scale, _reshape);
    }
    for (auto [use, scale] : _clones) {
        if (!_settle) write_clone_mask_pen(*use, scale, _reshape && _root.isAncestorOf(use));
        write_clone_pen(*use, scale, _reshape);
    }
    if (_reshape) settle_clones(*result);
    if (_settle) return result; // Nothing moved.
    result->_transformed_signal.emit(&_delta, result);
    return result;
}

SPItem *transform_item(SPItem &item, Geom::Affine target, TransformReason why, ObjectSet *selection)
{
    StrokePlan plan(item, target, why);
    if (why == TransformReason::ReplaceMatrix && linked_shape(item) && !plan.stretches()) {
        // Only a matrix was asked for: no clone moves along or stays behind.
        item.set_item_transform(target);
        item.getRepr()->setAttributeOrRemoveIfEmpty("transform", has_even_stroke(&item)
                                             ? retained_matrix(target) : sp_svg_transform_write(target));
        return &item;
    }
    return plan.commit(selection);
}

} // namespace Inkscape

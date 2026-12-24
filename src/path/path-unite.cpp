// SPDX-License-Identifier: GPL-2.0-or-later
#include "path-unite.h"
#include "unite-geometry.h"
#include "path-util.h"
#include "path-chemistry.h"
#include "colors/ink/paint-resolver.h"
#include "colors/spaces/base.h"
#include "desktop.h"
#include "document.h"
#include "document-undo.h"
#include "object/even-stroke.h"
#include "message-stack.h"
#include "object/object-set.h"
#include "object/sp-ellipse.h"
#include "object/sp-flowtext.h"
#include "object/sp-hatch.h"
#include "object/sp-image.h"
#include "object/sp-item-group.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-path.h"
#include "object/sp-pattern.h"
#include "object/sp-radial-gradient.h"
#include "object/sp-rect.h"
#include "object/sp-text.h"
#include "object/sp-string.h"
#include "object/sp-use.h"
#include "style.h"
#include "svg/svg.h"
#include "ui/icon-names.h"
#include "xml/attribute-record.h"
#include "xml/document.h"
#include "xml/repr.h"
#include <2geom/elliptical-arc.h>
#include <glibmm/i18n.h>
#include <glibmm/markup.h>
#include <algorithm>
#include <cmath>

namespace Inkscape {
namespace {
using namespace Unite;

struct Wait {
    SPDesktop *desktop;
    explicit Wait(SPDesktop *d) : desktop(d && !d->isWaitingCursor() ? d : nullptr) {
        if (desktop) desktop->setWaitingCursor();
    }
    ~Wait() { if (desktop) desktop->clearWaitingCursor(); }
};

std::string name(SPItem *item)
{
    auto label = item->label();
    if (!label) label = item->getId();
    return label ? label : _("Unnamed object");
}

// What the outline alone doesn't say. Of a shape that is only cut out, the look doesn't matter.
std::string appearance(SPItem *item, bool cutter = false)
{
    if (item->getClipObject()) return _("has a clip");
    if (item->getMaskObject()) return _("has a mask");
    if (cutter) return {};
    if (item->isFiltered()) return _("has a filter");
    if (is<SPGroup>(item)) {
        if (item->style->opacity.value != SP_SCALE24_MAX) return _("has group opacity");
        if (item->style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL) return _("has a group blend mode");
        if (item->style->isolation.value != SP_CSS_ISOLATION_AUTO) return _("isolates its contents");
    }
    return {};
}

// One path takes one paint. Whether all the letters of this type have the paint it takes.
bool one_paint(SPItem const &type)
{
    auto run = paint_owner(type);
    auto flags = Ink::PaintResolver::instance_overprint(*run);
    auto same = [&](SPObject const &other) {
        auto a = run->style, b = other.style;
        auto more = Ink::PaintResolver::instance_overprint(other);
        return a->fill == b->fill && a->stroke == b->stroke && a->fill_opacity == b->fill_opacity &&
               a->stroke_opacity == b->stroke_opacity && a->stroke_width.computed == b->stroke_width.computed &&
               a->stroke_dasharray == b->stroke_dasharray && flags.fill == more.fill && flags.stroke == more.stroke &&
               flags.mode == more.mode && flags.unknown == more.unknown;
    };
    auto visit = [&](auto &self, SPObject const &parent) -> bool {
        for (auto &child : parent.children) {
            if (auto text = cast<SPString>(&child)) {
                bool const blank = text->string.find_first_not_of(" \n\t") == Glib::ustring::npos;
                if (!blank && &parent != run && !same(parent)) return false;
            } else if (!self(self, child)) {
                return false;
            }
        }
        return true;
    };
    return visit(visit, type);
}

bool opaque(SPGradient &gradient)
{
    if (is<SPMeshGradient>(&gradient)) return false;
    if (auto g = cast<SPRadialGradient>(&gradient)) {
        // With its focus on or beyond the rim it leaves places without paint.
        if (std::hypot(g->fx.computed - g->cx.computed, g->fy.computed - g->cy.computed) >= g->r.computed) return false;
    }
    gradient.ensureVector();
    auto &stops = gradient.vector.stops;
    return !stops.empty() && std::ranges::all_of(stops, [](auto &s) { return s.color && s.color->getOpacity() >= 1; });
}

// How a fill goes with what is under and beside it.
struct Fill {
    SPStyle const *style = nullptr;
    Ink::Overprint print;
    double opacity = 1; // the object's, its fill's and the colour's
    unsigned blend = SP_CSS_BLEND_NORMAL;
    bool see_through = false;

    Fill(SPItem const &item, SPItem const &shown)
    {
        auto run = paint_owner(shown);
        style = run->style;
        print = Ink::PaintResolver::instance_overprint(*run);
        opacity = style->fill_opacity.as_double();
        for (SPObject const *o = run; o; o = o->parent) {
            opacity *= o->style->opacity.as_double();
            if (o->style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL) blend = o->style->mix_blend_mode.value;
            if (o == &item) break;
        }
        if (style->fill.isColor()) opacity *= style->fill.getColor().getOpacity();
        auto server = style->fill.isPaintserver() ? style->fill.href->getObject() : nullptr;
        auto gradient = cast<SPGradient>(server);
        see_through = opacity < 1 || blend != SP_CSS_BLEND_NORMAL || print.fill || !print.unknown.empty() ||
                      (server && !(gradient && opaque(*gradient)));
    }
    Colors::Color colour() const
    {
        auto c = style->fill.getColor();
        if (c.getSpace()->getType() == Colors::Space::Type::CSSNAME) c = c.converted(Colors::Space::Type::RGB).value_or(c);
        c.enableOpacity(false); // Counted above.
        return c;
    }
    bool prints_like(Fill const &other) const
    {
        return style->fill.isColor() && other.style->fill.isColor() && colour() == other.colour() &&
               opacity == other.opacity && blend == other.blend && print.fill == other.print.fill &&
               print.mode == other.print.mode && print.unknown.empty() && other.print.unknown.empty();
    }
};

// Paint that is measured from the box of its shape, and can't be fixed in place.
bool follows_box(SPIPaint const &paint)
{
    auto server = paint.isPaintserver() ? paint.href->getObject() : nullptr;
    if (auto pattern = cast<SPPattern>(server)) {
        return pattern->patternUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX ||
               pattern->patternContentUnits() == SPPattern::UNITS_OBJECTBOUNDINGBOX;
    }
    if (auto hatch = cast<SPHatch>(server)) {
        return hatch->hatchUnits() == SPHatch::HatchUnits::ObjectBoundingBox ||
               hatch->hatchContentUnits() == SPHatch::HatchUnits::ObjectBoundingBox;
    }
    return is<SPMeshGradient>(server) && server->getUnits() == SP_GRADIENT_UNITS_OBJECTBOUNDINGBOX;
}

struct Refusal { std::string reason; };
std::string because(std::string const &object, std::string const &reason)
{
    return Glib::ustring::compose(_("“%1” %2"), object, reason).raw();
}

// Estimate the precision the file can express, not the distance to
// another object. An integer coordinate is not a one-pixel snap licence.
// Old eight-significant-digit files and the current ten-digit writer
// coexist. Trailing digits actually present take precedence.
double quantum(char const *first, char const *last, double x)
{
    if (!std::isfinite(x) || x == 0) return 0;
    std::string_view token(first, last - first);
    if (token.find_first_of(".eE") == token.npos) return 0;
    unsigned significant = 0;
    for (auto c : token) {
        if (c == 'e' || c == 'E') break;
        if (g_ascii_isdigit(c) && (significant || c != '0')) ++significant;
    }
    return .5 * std::pow(10., std::floor(std::log10(std::abs(x))) + 1 - std::max(8u, significant));
}

double rounding(SPItem *item, Leaf const &leaf)
{
    auto numbers = [](char const *str, auto accept) {
        if (!str) return;
        while (*str) {
            char *end = nullptr;
            double x = g_ascii_strtod(str, &end);
            if (end == str) { ++str; continue; }
            accept(x, quantum(str, end, x));
            str = end;
        }
    };
    double error = 0, radius = 0;
    for (auto name : {"d","points","x","y","x1","x2","y1","y2","cx","cy","r","rx","ry","width","height"}) {
        numbers(item->getAttribute(name), [&](double, double e) { error = std::max(e, error); });
    }
    error *= std::sqrt(2.);
    for (auto paths : {&leaf.paths, &leaf.lines}) for (auto &p : *paths) {
        auto bounds = p.boundsFast();
        if (bounds) for (unsigned j = 0; j < 4; ++j) radius = std::max(radius, Geom::L2(bounds->corner(j)));
    }
    auto stretch = [](auto const &m) {
        return .5 * (std::hypot(m[0]+m[3], m[1]-m[2]) + std::hypot(m[0]-m[3], m[1]+m[2]));
    };
    error *= stretch(leaf.page);
    for (auto o = item; o; o = cast<SPItem>(o->parent)) {
        auto attr = o->getAttribute("transform");
        if (attr) {
            std::vector<std::pair<double, double>> v;
            numbers(attr, [&](double x, double e) { v.emplace_back(x, e); });
            auto q = [&](size_t j) { return j < v.size() ? v[j].second : 0.; };
            std::string_view s(attr);
            auto delta = std::hypot(q(0), q(1));
            if (s.starts_with("matrix")) {
                delta = std::hypot(q(4), q(5)) + radius * std::hypot(delta, std::hypot(q(2), q(3)));
            } else if (s.starts_with("rotate")) {
                double centre = v.size() == 3 ? std::hypot(v[1].first, v[2].first) : 0;
                delta = (radius + centre)*q(0)*M_PI/180 +
                        2*std::abs(std::sin(v.empty() ? 0 : v[0].first*M_PI/360))*std::hypot(q(1), q(2));
            } else if (s.starts_with("scale")) {
                delta = radius * std::max(q(0), q(1));
            }
            error += stretch(i2anc_affine(o->parent, nullptr)) * delta;
        }
        radius = radius*stretch(o->transform) + std::hypot(o->transform[4], o->transform[5]);
    }
    return error;
}

struct Snapshot {
    Plan plan;
    std::vector<SPItem *> roots, groups;
    // For each leaf of the plan: its object, what that shows (a clone's original), and where
    // in the stack its result would go.
    std::vector<SPItem *> members, paints, slots;
    std::vector<Geom::OptRect> boxes;
    std::vector<Fill> fills;
    std::vector<SPItem *> dropped; // They have no fill and leave nothing.
    SPItem *front = nullptr; // The last shape, known before the walk.
    std::string warning;
    SPItem *place() const { return slots[plan.owner()]; }

    void look_ahead()
    {
        front = roots.back();
        while (auto group = cast<SPGroup>(front)) {
            SPItem *last = nullptr;
            for (auto child = group->firstChild(); child; child = child->getNext()) {
                if (auto item = cast<SPItem>(child)) last = item;
            }
            if (!last) break;
            front = last;
        }
    }

    // Its area only takes away from another shape.
    bool cuts(SPItem *item) const
    {
        if (plan.command == PathCommand::MinusFront) return !members.empty(); // The shape at the back comes first.
        if (plan.command == PathCommand::Crop) return item == front;
        return plan.command == PathCommand::MinusBack && item != front && !item->isAncestorOf(front);
    }

    void visit(SPItem *item, SPItem *parent_slot)
    {
        auto reject = [&](char const *why) { throw Refusal{because(name(item), why)}; };
        if (item->isLocked()) reject(_("is locked"));
        if (item->isHidden()) reject(_("is hidden"));
        auto fallback = [&](std::string why) {
            if (why.empty()) return;
            if (plan.several()) throw Refusal{because(name(item), why)};
            if (warning.empty()) warning = because(name(item), why);
            plan.older(plan.leaves.size(), std::move(why));
        };
        bool const cutter = cuts(item);
        auto effect = appearance(item, cutter);
        fallback(effect);
        if (auto g = cast<SPGroup>(item)) {
            if (g->isLayer() || std::string_view(g->getRepr()->name()) != "svg:g")
                reject(_("is not a plain group"));
            if (g->hasPathEffect()) reject(_("has a group effect that needs expanding first"));
            auto before = members.size() + dropped.size();
            groups.push_back(g);
            for (auto child = g->firstChild(); child; child = child->getNext()) {
                if (auto leaf = cast<SPItem>(child)) visit(leaf, effect.empty() ? parent_slot : leaf);
            }
            if (members.size() + dropped.size() == before) reject(_("has no paths"));
            return;
        }
        auto use = cast<SPUse>(item);
        auto original = use ? use->root() : item;
        if (!original) reject(_("has lost its original"));
        if (use) {
            // root() is the styled instance in the shadow tree. A direct
            // instance has one accumulated placement and one paint cascade.
            if (use->cloneDepth() != 1 && !plan.several()) fallback(_("is a clone of a clone"));
            fallback(appearance(original, cutter));
        }
        auto page = use ? use->get_root_transform() * i2anc_affine(item->parent, nullptr) : item->i2doc_affine();
        if (!std::isfinite(page.det()) || page.det() == 0) reject(_("has a collapsed transform"));
        Leaf leaf{name(item), {}, page, original->style->fill_rule.computed == SP_WIND_RULE_EVENODD, {}, {}};
        leaf.filled = !paint_owner(*original)->style->fill.isNone();
        std::string_view types; // see PathManipulator::_createTypeString
        auto add = [&](Geom::PathVector const &paths) {
            size_t nodes = 0;
            bool arcs = false;
            for (auto p : paths) {
                if (p.empty()) continue;
                auto marks = types.substr(0, p.size_default() + 1);
                types.remove_prefix(marks.size());
                auto line = plan.command == PathCommand::Divide ? p : Geom::Path();
                if (!p.closed() && original->style->fill.isNone()) {
                    if (!line.empty()) leaf.lines.push_back(std::move(line));
                    continue;
                }
                p.close();
                if (p.size() <= 2 && std::ranges::all_of(p, [](auto &c) { return c.isLineSegment(); })) {
                    if (!line.empty()) {
                        line.close(false);
                        leaf.lines.push_back(std::move(line));
                    }
                    continue;
                }
                leaf.nodes += marks;
                nodes += p.size_default() + 1;
                // An open path doesn't repeat its first mark.
                if (!marks.empty() && leaf.nodes.size() + 1 == nodes) leaf.nodes += marks.front();
                for (auto &c : p) arcs |= dynamic_cast<Geom::EllipticalArc const *>(&c) != nullptr;
                leaf.paths.push_back(std::move(p));
            }
            if (arcs || leaf.nodes.size() != nodes) leaf.nodes.clear();
        };
        if (auto shape = cast<SPShape>(original)) {
            if (!shape->curve() || shape->curve()->empty()) reject(_("has no visible curve"));
            // An effect's outline has other nodes than the path that carries it.
            if (auto marks = shape->getAttribute("sodipodi:nodetypes"); marks && !shape->hasPathEffectRecursive()) types = marks;
            add(*shape->curve()); // curveForEdit() would lose the effect
            if (auto e = cast<SPGenericEllipse>(shape); e && e->is_whole() && !e->hasPathEffectRecursive()) {
                leaf.ellipse = Ellipse{{e->cx.computed, e->cy.computed}, {e->rx.computed, e->ry.computed}};
            }
            leaf.rectangle = is<SPRect>(shape) && !shape->hasPathEffectRecursive();
        } else if (is<SPText>(original) || is<SPFlowtext>(original)) {
            if (!cutter && !one_paint(*original)) fallback(_("is type in more than one colour or stroke"));
            if (auto path = curve_for_item(original)) add(*path);
            if (leaf.paths.empty()) reject(_("has no text outlines"));
        } else if (is<SPImage>(original)) {
            reject(_("is a picture. Select the paths without it"));
        } else {
            reject(_("cannot be converted to a path"));
        }
        if (plan.several()) {
            if (plan.command != PathCommand::Divide && !cutter && (!leaf.filled || leaf.paths.empty())) {
                dropped.push_back(item);
                return;
            }
            auto &style = *paint_owner(*original)->style;
            if (!cutter && (follows_box(style.fill) || (plan.command == PathCommand::Divide && follows_box(style.stroke))))
                reject(_("has a pattern or mesh sized to the whole shape, which would shrink to each piece"));
            Fill fill(*item, *original);
            leaf.see_through = fill.see_through;
            auto alike = std::ranges::find_if(fills, [&](Fill const &other) { return other.prints_like(fill); });
            leaf.paint = alike - fills.begin();
            fills.push_back(std::move(fill));
        }
        if (!(leaf.paths.empty() && leaf.lines.empty()) && plan.reason.empty()) leaf.rounding = rounding(item, leaf);
        plan.leaves.push_back(std::move(leaf));
        members.push_back(item);
        paints.push_back(original);
        slots.push_back(parent_slot);
        boxes.push_back(original->geometricBounds());
    }

    // No event dispatch between snapshot and commit. Check identities,
    // ancestry, transforms and selection again before touching the XML.
    bool current(ObjectSet &selection) const
    {
        auto selected = selection.items_vector();
        if (!std::ranges::is_permutation(selected, roots)) return false;
        for (size_t i = 0; i < members.size(); ++i) {
            auto p = members[i];
            if (!p->getRepr() || !p->getRepr()->parent() || p->document != selection.document()) return false;
            if (!is<SPUse>(p) && p->i2doc_affine() != plan.leaves[i].page) return false;
        }
        for (auto p : dropped) if (!p->getRepr() || !p->getRepr()->parent() || p->document != selection.document()) return false;
        return true;
    }
};

std::string matrix(Geom::Affine const &m)
{
    std::string result = "matrix(";
    char buf[G_ASCII_DTOSTR_BUF_SIZE];
    for (int i = 0; i < 6; ++i) {
        if (i) result += ' ';
        result += g_ascii_dtostr(buf, sizeof(buf), m[i]);
    }
    return result + ')';
}

// Each step from one place in the drawing up to where the way to the other one branches off.
void apart(SPObject *from, SPObject *to, auto visit)
{
    for (auto o = from; o && o != to && !o->isAncestorOf(to); o = o->parent) visit(*o);
}

// What an object inherits differs between layers. Write what would change in the new place.
void settle(SPStyle &style, SPObject *before, SPObject *after)
{
    auto &own = style.properties();
    apart(before, after, [&](SPObject &o) {
        for (size_t i = 0; i < own.size(); ++i) if (own[i]->inherits) own[i]->merge(o.style->properties()[i]);
    });
    apart(after, before, [&](SPObject &o) {
        for (size_t i = 0; i < own.size(); ++i) {
            if (!own[i]->inherits || own[i]->set || !o.style->properties()[i]->set) continue;
            own[i]->cascade(before->style->properties()[i]);
            own[i]->set = true;
        }
    });
}

// The shape that gives the paint, as a path without its outline.
XML::Node *replacement(Snapshot const &s, size_t leaf)
{
    auto owner = s.members[leaf], paint = s.paints[leaf];
    auto parent = s.place()->parent;
    auto old = owner->getRepr();
    auto path = old->document()->createElement("svg:path");
    for (auto const &attr : old->attributeList()) {
        auto key = g_quark_to_string(attr.key);
        std::string_view k(key);
        static constexpr std::string_view geometry[] = {
            "d", "x", "y", "width", "height", "cx", "cy", "r", "rx", "ry", "x1", "y1", "x2", "y2", "points",
            "href", "xlink:href", "inkscape:path-effect", "inkscape:original-d", "inkscape:live-corners",
            "inkscape:rounded", "inkscape:randomized", "inkscape:flatsided", "inkscape:connector-type",
            "inkscape:connection-start", "inkscape:connection-end", "inkscape:tiled-clone-of",
            "proof:overprint-fill", "proof:overprint-stroke", EVEN_STROKE, STROKE_SCALE // a clone's. Resolved below.
        };
        if (k.starts_with("sodipodi:") || std::ranges::find(geometry, k) != std::end(geometry)) continue;
        path->setAttribute(key, attr.value);
    }
    bool const here = parent->isAncestorOf(owner);
    bool const loose = owner->parent != parent;
    if (loose || owner != paint) {
        auto transform = is<SPUse>(owner) ? cast<SPUse>(owner)->get_root_transform() : owner->transform;
        transform *= here ? i2anc_affine(owner->parent, parent) :
                            i2anc_affine(owner->parent, nullptr) * i2anc_affine(parent, nullptr).inverse();
        path->setAttributeOrRemoveIfEmpty("transform", transform.isIdentity() ? "" : matrix(transform));
    }
    auto run = paint_owner(*paint);
    if (loose || run != owner) {
        // The groups around it go. Keep what it took from them, as Ungroup does.
        SPStyle combined(owner->document);
        combined.readFromObject(run);
        if (owner == paint) {
            auto top = s.slots[leaf]->parent;
            for (auto o = run->parent; o != top; o = o->parent) combined.merge(o->style);
            settle(combined, top, parent);
            path->setAttributeOrRemoveIfEmpty("style", combined.write());
        } else {
            // As when a clone is made independent, but on a temporary style:
            // finding out whether Union will work must not change the clone.
            bool inside = run != paint;
            for (auto o = run->parent; o && (inside || is<SPUse>(o)); o = o->parent) {
                combined.merge(o->style);
                if (o == paint) inside = false;
            }
            path->setAttribute("style", combined.write(SP_STYLE_FLAG_ALWAYS));
            // Its stroke can be wider or narrower than its size alone would make it.
            scale_stroke(path, *run->style, stroke_scale(paint));
            for (auto const &attr : paint->getRepr()->attributeList()) {
                auto key = g_quark_to_string(attr.key);
                if (std::string_view(key).starts_with("proof:") && !path->attribute(key)) path->setAttribute(key, attr.value);
            }
        }
    }
    // Also what a clone sets for itself, and what type keeps on its run.
    copy_print_settings(path, *paint);
    for (auto child = old->firstChild(); child; child = child->next()) {
        std::string_view key(child->name());
        if (key != "svg:title" && key != "svg:desc" && key != "svg:metadata") continue;
        auto copy = child->duplicate(old->document());
        path->appendChild(copy);
        GC::release(copy);
    }
    return path;
}

// A gradient sized to the whole shape would shrink to each piece of it. Fix it in
// place, on a stand-in with the shape's box.
void keep_gradients(XML::Node *path, Snapshot const &s, size_t leaf)
{
    auto &style = *paint_owner(*s.paints[leaf])->style;
    auto sized = [](SPIPaint const &paint) {
        auto g = cast<SPGradient>(paint.isPaintserver() ? paint.href->getObject() : nullptr);
        return g && !g->isSolid() && g->getUnits() == SP_GRADIENT_UNITS_OBJECTBOUNDINGBOX;
    };
    if (!s.boxes[leaf] || !(sized(style.fill) || sized(style.stroke))) return;
    auto doc = s.members[leaf]->document;
    auto whole = path->duplicate(path->document());
    whole->removeAttribute("id");
    whole->setAttribute("d", sp_svg_write_path(Geom::PathVector(Geom::Path(*s.boxes[leaf]))));
    s.place()->parent->getRepr()->appendChild(whole);
    if (auto item = cast<SPItem>(doc->getObjectByRepr(whole))) {
        doc->ensureUpToDate();
        item->adjust_gradient(Geom::identity());
        path->setAttribute("style", whole->attribute("style"));
    }
    sp_repr_unparent(whole);
    GC::release(whole);
}

void remove_stroke(XML::Node *path, SPItem const &paint)
{
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "stroke", "none");
    for (auto key : {"marker", "marker-start", "marker-mid", "marker-end"}) {
        path->removeAttribute(key);
        sp_repr_css_unset_property(css, key);
    }
    path->removeAttribute("stroke");
    sp_repr_css_change(path, css, "style");
    sp_repr_css_attr_unref(css);
    auto flags = Ink::PaintResolver::instance_overprint(*paint_owner(paint));
    flags.stroke = false;
    if (flags.unknown.empty()) Ink::write_overprint(*path, flags);
}

void outline(XML::Node *path, Piece const &piece, SPItem const &paint)
{
    if (!piece.nodes.empty()) path->setAttribute("sodipodi:nodetypes", piece.nodes);
    path->setAttribute("d", piece.data);
    if (!piece.stroked) remove_stroke(path, paint);
}

// Shapes that are apart become a group of separate paths, as in Illustrator.
// All look like the shape that gives the paint. Only the last is that shape.
// With several paints, the same goes for the pieces of each shape.
struct Result {
    XML::Node *top = nullptr;
    std::vector<XML::Node *> paths; // one for each piece
};
Result result_of(Snapshot const &s)
{
    auto &pieces = s.plan.pieces;
    Result result;
    if (pieces.size() > 1) result.top = s.place()->getRepr()->document()->createElement("svg:g");
    for (size_t i = 0; i < pieces.size();) {
        auto const leaf = pieces[i].leaf;
        auto &paint = *s.paints[leaf];
        auto path = replacement(s, leaf);
        if (s.plan.several()) keep_gradients(path, s, leaf);
        for (; i + 1 < pieces.size() && pieces[i + 1].leaf == leaf; ++i) {
            auto part = path->document()->createElement("svg:path");
            for (auto const &attr : path->attributeList()) {
                auto key = g_quark_to_string(attr.key);
                std::string_view k(key);
                // Its label, export file and centre of rotation are its own.
                if (k == "id" || k == "d" || k.starts_with("inkscape:") || k.starts_with("sodipodi:")) continue;
                part->setAttribute(key, attr.value);
            }
            outline(part, pieces[i], paint);
            result.top->appendChild(part);
            result.paths.push_back(part);
            GC::release(part);
        }
        outline(path, pieces[i++], paint);
        result.paths.push_back(path);
        if (result.top) {
            result.top->appendChild(path);
            GC::release(path);
        } else {
            result.top = path;
        }
    }
    return result;
}

void done(SPDocument *doc, PathCommand command)
{
    switch (command) {
        case PathCommand::Unite: DocumentUndo::done(doc, RC_("Undo", "Union"), INKSCAPE_ICON("path-union")); break;
        case PathCommand::MinusFront: DocumentUndo::done(doc, RC_("Undo", "Difference"), INKSCAPE_ICON("path-difference")); break;
        case PathCommand::Intersect: DocumentUndo::done(doc, RC_("Undo", "Intersection"), INKSCAPE_ICON("path-intersection")); break;
        case PathCommand::Exclude: DocumentUndo::done(doc, RC_("Undo", "Exclusion"), INKSCAPE_ICON("path-exclusion")); break;
        case PathCommand::MinusBack: DocumentUndo::done(doc, RC_("Undo", "Minus Back"), INKSCAPE_ICON("path-difference")); break;
        case PathCommand::Divide: DocumentUndo::done(doc, RC_("Undo", "Divide"), INKSCAPE_ICON("path-fracture")); break;
        case PathCommand::Trim: DocumentUndo::done(doc, RC_("Undo", "Trim"), INKSCAPE_ICON("path-flatten")); break;
        case PathCommand::Merge: DocumentUndo::done(doc, RC_("Undo", "Merge"), INKSCAPE_ICON("path-flatten")); break;
        case PathCommand::Crop: DocumentUndo::done(doc, RC_("Undo", "Crop"), INKSCAPE_ICON("path-intersection")); break;
    }
}

void publish(Snapshot const &s, ObjectSet &selection)
{
    auto doc = selection.document();
    auto xml = doc->getReprDoc();
    bool sensitive = DocumentUndo::getUndoSensitive(doc);
    // Deleting a source can unlink a selected clone or cause an effect
    // to replace its host. Retain objects and delete uses before originals.
    auto release = [](SPObject *o) { sp_object_unref(o); };
    std::vector<std::unique_ptr<SPObject, decltype(release)>> held;
    for (auto all : {&s.groups, &s.members, &s.dropped}) for (auto p : *all) held.emplace_back(sp_object_ref(p));
    std::vector<XML::Node *> restore;
    for (auto root : selection.items_vector()) restore.push_back(root->getRepr());
    if (sensitive) {
        // Preserve any preceding partial transaction across our rollback.
        DocumentUndo::setUndoSensitive(doc, false);
        DocumentUndo::setUndoSensitive(doc, true);
    } else {
        xml->beginTransaction();
    }
    try {
        auto [node, paths] = result_of(s);
        auto place = s.place()->getRepr();
        auto parent = place->parent();
        selection.clear();
        // Removing a live effect via deleteObject can replace the object
        // itself. Detach each owner without emitting delete to its dependants.
        std::vector<SPItem *> owners;
        for (auto &piece : s.plan.pieces) {
            auto item = s.members[piece.leaf];
            if (owners.empty() || owners.back() != item) owners.push_back(item);
        }
        auto owns = [&](SPItem *item) { return std::ranges::find(owners, item) != owners.end(); };
        for (bool uses : {true, false}) {
            for (auto item : owners) if (item != s.place() && is<SPUse>(item) == uses) sp_repr_unparent(item->getRepr());
        }
        auto pos = place->position();
        if (owns(s.place())) sp_repr_unparent(place);
        parent->addChildAtPos(node, pos);
        GC::release(node);
        for (size_t i = 0; i < paths.size(); ++i) {
            auto path = cast<SPPath>(doc->getObjectByRepr(paths[i]));
            if (!path || !path->curve() || path->curve()->empty() ||
                *path->curve() != sp_svg_read_pathv(s.plan.pieces[i].data.c_str())) {
                throw Refusal{_("The result could not be read back.")};
            }
        }
        for (bool uses : {true, false}) {
            for (auto all : {&s.members, &s.dropped}) for (auto item : *all) {
                if (item->parent && is<SPUse>(item) == uses && !owns(item)) item->deleteObject();
            }
        }
        for (auto it = s.groups.rbegin(); it != s.groups.rend(); ++it) {
            auto group = *it;
            if (!group->parent) continue;
            bool keep = false;
            for (auto child = group->firstChild(); child; child = child->getNext()) keep |= is<SPItem>(child);
            if (!keep) group->deleteObject();
        }
        selection.set(cast<SPItem>(doc->getObjectByRepr(node)));
    } catch (...) {
        xml->rollback();
        if (sensitive) xml->beginTransaction();
        selection.setReprList(restore);
        throw;
    }
    if (sensitive) done(doc, s.plan.command);
    else xml->commit();
}

char const *title(PathCommand command)
{
    return command == PathCommand::MinusFront ? _("Difference") :
           command == PathCommand::Intersect ? _("Intersection") :
           command == PathCommand::Exclude ? _("Exclusion") :
           command == PathCommand::MinusBack ? _("Minus Back") :
           command == PathCommand::Divide ? _("Divide") :
           command == PathCommand::Trim ? _("Trim") :
           command == PathCommand::Merge ? _("Merge") :
           command == PathCommand::Crop ? _("Crop") : _("Union");
}

// The pieces of all the shapes end up in one place. On the way there they must not lose the
// look of a layer, or gain that of another.
void check_layers(Snapshot const &s)
{
    if (!s.plan.several()) return;
    auto check = [](SPObject &o) {
        auto layer = cast<SPItem>(&o);
        if (auto why = layer ? appearance(layer) : std::string(); !why.empty()) throw Refusal{because(name(layer), why)};
    };
    auto place = s.place()->parent;
    for (size_t i = 0; i < s.members.size(); ++i) {
        apart(place, s.slots[i]->parent, check);
        if (!s.cuts(s.members[i])) apart(s.slots[i]->parent, place, check);
    }
}

// Without area there is nothing to cut out of, or to share.
void check_areas(Snapshot const &s)
{
    auto &leaves = s.plan.leaves;
    auto bare = [](Leaf const &leaf) { return leaf.paths.empty(); };
    if (s.plan.command == PathCommand::Unite || s.plan.command == PathCommand::Divide) return;
    if (leaves.size() + s.dropped.size() < 2) throw Refusal{_("Select at least two shapes.")};
    if (s.plan.command == PathCommand::MinusFront) {
        if (bare(leaves.front())) throw Refusal{because(leaves.front().name, _("is at the back and encloses no area"))};
    } else if (s.plan.command == PathCommand::MinusBack) {
        if (bare(leaves.back())) throw Refusal{because(leaves.back().name, _("is in front and encloses no area"))};
    } else if (s.plan.command == PathCommand::Intersect) {
        auto found = std::ranges::find_if(leaves, bare);
        if (found != leaves.end()) throw Refusal{because(found->name, _("encloses no area"))};
    } else if (s.plan.command == PathCommand::Crop) {
        if (bare(leaves.back())) throw Refusal{because(leaves.back().name, _("is in front and encloses no area"))};
        if (leaves.size() < 2) throw Refusal{because(leaves.back().name, _("has nothing with a fill behind it"))};
    } else if (s.plan.several() && leaves.empty()) {
        throw Refusal{_("None of the selected shapes has a fill.")};
    }
}
}

UniteReport combine_paths(ObjectSet &selection, PathCommand command, std::chrono::milliseconds deadline,
                          bool account_for_rounding)
{
    Wait wait(selection.desktop());
    UniteReport report;
    auto start = Clock::now();
    try {
        Snapshot s;
        s.plan.command = command;
        s.roots = selection.items_vector();
        if (s.roots.empty()) throw Refusal{_("Select at least one path.")};
        std::ranges::sort(s.roots, sp_object_compare_position_bool);
        s.look_ahead();
        for (auto root : s.roots) s.visit(root, root);
        check_areas(s);
        check_layers(s);
        report.snapshot_ms = ms(start);
        if (s.plan.reason.empty()) {
            try {
                exact(s.plan, report, start + deadline, account_for_rounding);
            } catch (std::exception const &e) {
                report.detail = e.what();
                s.plan.older(0, _("could not be joined exactly"));
            }
        }
        if (!s.plan.reason.empty()) {
            if (s.warning.empty()) s.warning = because(s.plan.leaves.at(s.plan.source).name, s.plan.reason);
            if (command == PathCommand::Divide) throw Refusal{s.warning + _(". Path › Fracture may still cut it.")};
            if (command == PathCommand::Trim) throw Refusal{s.warning + _(". Path › Flatten may still do it.")};
            if (s.plan.several()) throw Refusal{s.warning};
            try {
                if (!older(s.plan)) throw Refusal{s.warning};
            } catch (std::exception const &e) {
                report.detail = e.what();
                throw Refusal{s.warning};
            }
            report.legacy = true;
            report.message = Glib::ustring::compose(
                _("%1 used the older method, which can shift curves slightly: %2."), title(command), s.warning).raw();
        }
        if (s.plan.empty && (command == PathCommand::MinusFront || command == PathCommand::MinusBack)) {
            throw Refusal{because(s.plan.leaves.at(s.plan.owner()).name, _("is covered completely, so nothing would be left."))};
        }
        if (s.plan.empty && command == PathCommand::Intersect) {
            throw Refusal{_("There is no area that all the shapes share.")};
        }
        if (s.plan.empty && command == PathCommand::Crop) {
            throw Refusal{because(s.plan.leaves.back().name, _("covers nothing with a fill, so nothing would be left."))};
        }
        if (s.plan.empty && s.plan.several()) throw Refusal{_("The selection encloses no area.")};
        if (s.plan.empty) throw Refusal{_("The shapes cover each other completely, so nothing would be left.")};
        if (s.plan.pieces.empty()) throw Refusal{_("The selection encloses no area.")};
        named_last(s.plan);
        if (!s.current(selection)) throw Refusal{_("The selection changed. Try again.")};
        auto commit = Clock::now();
        publish(s, selection);
        report.commit_ms = ms(commit);
        report.changed = true;
    } catch (Refusal const &e) {
        report.legacy = false;
        report.message = Glib::ustring::compose(_("%1 made no changes: %2"), title(command), e.reason).raw();
    } catch (std::exception const &e) {
        report.detail = e.what();
        report.legacy = false;
        report.message = Glib::ustring::compose(_("%1 made no changes. The selected paths could not be combined."),
                                                title(command)).raw();
    }
    if (!report.message.empty()) {
        if (auto desk = selection.desktop()) {
            desk->messageStack()->flash(report.changed ? WARNING_MESSAGE : ERROR_MESSAGE,
                                       Glib::Markup::escape_text(report.message));
        } else {
            g_printerr("%s\n", report.message.c_str());
        }
    }
    return report;
}
}

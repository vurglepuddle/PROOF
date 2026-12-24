// SPDX-License-Identifier: GPL-2.0-or-later
#include "path-unite.h"
#include "unite-geometry.h"
#include "path-util.h"
#include "path-chemistry.h"
#include "colors/ink/paint-resolver.h"
#include "desktop.h"
#include "document.h"
#include "document-undo.h"
#include "object/even-stroke.h"
#include "message-stack.h"
#include "object/object-set.h"
#include "object/sp-ellipse.h"
#include "object/sp-flowtext.h"
#include "object/sp-image.h"
#include "object/sp-item-group.h"
#include "object/sp-path.h"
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
    for (auto &p : leaf.paths) {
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
    std::vector<SPItem *> roots, members, groups;
    SPItem *owner = nullptr; // Its paint, place and name are the result's.
    SPItem *place = nullptr;
    SPItem *paint = nullptr;
    SPItem *front = nullptr; // The last shape, known before the walk.
    std::string warning;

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
        if (plan.command == PathCommand::MinusFront) return owner; // The shape at the back comes first.
        return plan.command == PathCommand::MinusBack && item != front && !item->isAncestorOf(front);
    }

    void visit(SPItem *item, SPItem *parent_slot)
    {
        auto reject = [&](char const *why) { throw Refusal{because(name(item), why)}; };
        if (item->isLocked()) reject(_("is locked"));
        if (item->isHidden()) reject(_("is hidden"));
        auto fallback = [&](std::string why) {
            if (why.empty()) return;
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
            auto before = members.size();
            groups.push_back(g);
            for (auto child = g->firstChild(); child; child = child->getNext()) {
                if (auto leaf = cast<SPItem>(child)) visit(leaf, effect.empty() ? parent_slot : leaf);
            }
            if (members.size() == before) reject(_("has no paths"));
            return;
        }
        auto use = cast<SPUse>(item);
        auto original = use ? use->root() : item;
        if (!original) reject(_("has lost its original"));
        if (use) {
            // root() is the styled instance in the shadow tree. A direct
            // instance has one accumulated placement and one paint cascade.
            if (use->cloneDepth() != 1) fallback(_("is a clone of a clone"));
            fallback(appearance(original, cutter));
        }
        auto page = use ? use->get_root_transform() * i2anc_affine(item->parent, nullptr) : item->i2doc_affine();
        if (!std::isfinite(page.det()) || page.det() == 0) reject(_("has a collapsed transform"));
        Leaf leaf{name(item), {}, page, original->style->fill_rule.computed == SP_WIND_RULE_EVENODD, {}, {}};
        std::string_view types; // see PathManipulator::_createTypeString
        auto add = [&](Geom::PathVector const &paths) {
            size_t nodes = 0;
            bool arcs = false;
            for (auto p : paths) {
                if (p.empty()) continue;
                auto marks = types.substr(0, p.size_default() + 1);
                types.remove_prefix(marks.size());
                if (!p.closed() && original->style->fill.isNone()) continue;
                p.close();
                if (p.size() <= 2 && std::ranges::all_of(p, [](auto &c) { return c.isLineSegment(); })) continue;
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
        if (!leaf.paths.empty() && plan.reason.empty()) leaf.rounding = rounding(item, leaf);
        plan.leaves.push_back(std::move(leaf));
        members.push_back(item);
        if (cutter) return;
        owner = item;
        paint = original;
        place = parent_slot;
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

// The shape that gives the paint, as a path without its outline.
XML::Node *replacement(Snapshot const &s)
{
    auto old = s.owner->getRepr();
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
    if (s.owner != s.place || s.owner != s.paint) {
        auto transform = is<SPUse>(s.owner) ? cast<SPUse>(s.owner)->get_root_transform() : s.owner->transform;
        transform *= i2anc_affine(s.owner->parent, s.place->parent);
        path->setAttributeOrRemoveIfEmpty("transform", transform.isIdentity() ? "" : matrix(transform));
    }
    auto run = paint_owner(*s.paint);
    if (s.owner != s.place || run != s.owner) {
        // The groups around it go. Keep what it took from them, as Ungroup does.
        SPStyle combined(s.owner->document);
        combined.readFromObject(run);
        if (s.owner == s.paint) {
            for (auto o = run->parent; o != s.place->parent; o = o->parent) combined.merge(o->style);
            path->setAttributeOrRemoveIfEmpty("style", combined.write());
        } else {
            // As when a clone is made independent, but on a temporary style:
            // finding out whether Union will work must not change the clone.
            bool inside = run != s.paint;
            for (auto o = run->parent; o && (inside || is<SPUse>(o)); o = o->parent) {
                combined.merge(o->style);
                if (o == s.paint) inside = false;
            }
            path->setAttribute("style", combined.write(SP_STYLE_FLAG_ALWAYS));
            // Its stroke can be wider or narrower than its size alone would make it.
            scale_stroke(path, *run->style, stroke_scale(s.paint));
            for (auto const &attr : s.paint->getRepr()->attributeList()) {
                auto key = g_quark_to_string(attr.key);
                if (std::string_view(key).starts_with("proof:") && !path->attribute(key)) path->setAttribute(key, attr.value);
            }
        }
    }
    // Also what a clone sets for itself, and what type keeps on its run.
    copy_print_settings(path, *s.paint);
    for (auto child = old->firstChild(); child; child = child->next()) {
        std::string_view key(child->name());
        if (key != "svg:title" && key != "svg:desc" && key != "svg:metadata") continue;
        auto copy = child->duplicate(old->document());
        path->appendChild(copy);
        GC::release(copy);
    }
    return path;
}

void outline(XML::Node *path, Piece const &piece)
{
    if (!piece.nodes.empty()) path->setAttribute("sodipodi:nodetypes", piece.nodes);
    path->setAttribute("d", piece.data);
}

// Shapes that are apart become a group of separate paths, as in Illustrator.
// All look like the shape that gives the paint. Only the last is that shape.
XML::Node *result_of(Snapshot const &s)
{
    auto &pieces = s.plan.pieces;
    auto path = replacement(s);
    outline(path, pieces.back());
    if (pieces.size() == 1) return path;
    auto group = path->document()->createElement("svg:g");
    for (size_t i = 0; i + 1 < pieces.size(); ++i) {
        auto part = path->document()->createElement("svg:path");
        for (auto const &attr : path->attributeList()) {
            auto key = g_quark_to_string(attr.key);
            std::string_view k(key);
            // Its label, export file and centre of rotation are its own.
            if (k == "id" || k == "d" || k.starts_with("inkscape:") || k.starts_with("sodipodi:")) continue;
            part->setAttribute(key, attr.value);
        }
        outline(part, pieces[i]);
        group->appendChild(part);
        GC::release(part);
    }
    group->appendChild(path);
    GC::release(path);
    return group;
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
    for (auto p : s.groups) held.emplace_back(sp_object_ref(p));
    for (auto p : s.members) held.emplace_back(sp_object_ref(p));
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
        auto node = result_of(s);
        auto parent = s.place->getRepr()->parent();
        auto pos = s.place->getRepr()->position();
        selection.clear();
        // Removing a live effect via deleteObject can replace the object
        // itself. Detach the owner without emitting delete to its dependants.
        sp_repr_unparent(s.owner->getRepr());
        parent->addChildAtPos(node, pos);
        GC::release(node);
        auto child = s.plan.pieces.size() > 1 ? node->firstChild() : node;
        for (auto &piece : s.plan.pieces) {
            auto path = child ? cast<SPPath>(doc->getObjectByRepr(child)) : nullptr;
            if (!path || !path->curve() || path->curve()->empty() ||
                *path->curve() != sp_svg_read_pathv(piece.data.c_str())) {
                throw Refusal{_("The result could not be read back.")};
            }
            child = child->next();
        }
        for (bool uses : {true, false}) {
            for (auto item : s.members) {
                if (item != s.owner && item->parent && is<SPUse>(item) == uses) item->deleteObject();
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
    if (!sensitive) {
        xml->commit();
    } else if (s.plan.command == PathCommand::MinusFront) {
        DocumentUndo::done(doc, RC_("Undo", "Difference"), INKSCAPE_ICON("path-difference"));
    } else if (s.plan.command == PathCommand::Intersect) {
        DocumentUndo::done(doc, RC_("Undo", "Intersection"), INKSCAPE_ICON("path-intersection"));
    } else if (s.plan.command == PathCommand::Exclude) {
        DocumentUndo::done(doc, RC_("Undo", "Exclusion"), INKSCAPE_ICON("path-exclusion"));
    } else if (s.plan.command == PathCommand::MinusBack) {
        DocumentUndo::done(doc, RC_("Undo", "Minus Back"), INKSCAPE_ICON("path-difference"));
    } else {
        DocumentUndo::done(doc, RC_("Undo", "Union"), INKSCAPE_ICON("path-union"));
    }
}

char const *title(PathCommand command)
{
    return command == PathCommand::MinusFront ? _("Difference") :
           command == PathCommand::Intersect ? _("Intersection") :
           command == PathCommand::Exclude ? _("Exclusion") :
           command == PathCommand::MinusBack ? _("Minus Back") : _("Union");
}

// Without area there is nothing to cut out of, or to share.
void check_areas(Snapshot const &s)
{
    auto &leaves = s.plan.leaves;
    auto bare = [](Leaf const &leaf) { return leaf.paths.empty(); };
    if (s.plan.command == PathCommand::Unite) return;
    if (leaves.size() < 2) throw Refusal{_("Select at least two shapes.")};
    if (s.plan.command == PathCommand::MinusFront) {
        if (bare(leaves.front())) throw Refusal{because(leaves.front().name, _("is at the back and encloses no area"))};
    } else if (s.plan.command == PathCommand::MinusBack) {
        if (bare(leaves.back())) throw Refusal{because(leaves.back().name, _("is in front and encloses no area"))};
    } else if (s.plan.command == PathCommand::Intersect) {
        auto found = std::ranges::find_if(leaves, bare);
        if (found != leaves.end()) throw Refusal{because(found->name, _("encloses no area"))};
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

// SPDX-License-Identifier: GPL-2.0-or-later
#include "live-corner-controller.h"

#include <algorithm>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtkmm/stringlist.h>
#include <gtkmm/eventcontrollerkey.h>
#include "control-point.h"
#include "control-point-selection.h"
#include "desktop.h"
#include "document-undo.h"
#include "display/control/canvas-item-bpath.h"
#include "display/control/canvas-item-ctrl.h"
#include "live-corner-preview.h"
#include "message-stack.h"
#include "object/sp-item.h"
#include "object/sp-rect.h"
#include "object/sp-namedview.h"
#include "path-manipulator.h"
#include "multi-path-manipulator.h"
#include "preferences.h"
#include "ui/icon-names.h"
#include "ui/tools/tool-base.h"
#include "ui/widget/canvas.h"
#include "ui/widget/events/canvas-event.h"
#include "xml/repr.h"
#include "util/expression-evaluator.h"
#include "util/units.h"

namespace Inkscape::UI {
using namespace LiveCorners;

class CornerDisplayPreferences {
public:
    Pref<bool> visible{show_widgets_preference, true};
    Pref<double> maximum_angle{maximum_angle_preference, 180, 0, 180};
    explicit CornerDisplayPreferences(std::function<void()> changed) {
        visible.action = changed;
        maximum_angle.action = std::move(changed);
    }
};

class LiveCornerWidget final : public ControlPoint {
public:
    LiveCornerWidget(LiveCornerController &owner, std::size_t corner)
        : ControlPoint(owner._pm._desktop, Geom::Point(), SP_ANCHOR_CENTER,
                       // Keep anchors and their handles above the enlarged corner target.
                       CANVAS_ITEM_CTRL_TYPE_BOX_RADIUS, owner._pm.mpm()._path_data.dragpoint_group)
        , _owner(owner), _corner(corner)
    {
        _canvas_item_ctrl->set_name("CanvasItemCtrl:LiveCorner");
    }
    void display(Geom::Point const &point, bool selected, bool limit = false)
    {
        setPosition(point);
        set_selected_appearance(selected);
        _canvas_item_ctrl->set_stroke(limit ? 0xe53935ff : 0x277fffff);
    }
protected:
    bool grabbed(MotionEvent const &) override { _owner.begin(_corner); return false; }
    void dragged(Geom::Point &at, MotionEvent const &event) override
    {
        // An external edit can end the group before the button is released.
        if (!_owner._dragging) {
            at = position();
            return;
        }
        at = _owner.drag(_corner, at - _last_drag_origin(), _is_drag_cancelled(event));
    }
    void ungrabbed(ButtonReleaseEvent const *event) override { _owner.finish(event == nullptr); }
    bool clicked(ButtonReleaseEvent const &event) override
    {
        if (event.button != 1) return false;
        _restore_on_double_click = false;
        if (event.modifiers & GDK_ALT_MASK) {
            _owner.cycle(_corner);
        } else {
            _restore_on_double_click = _owner._selected.contains(_corner);
            _owner.choose(_corner, event.modifiers & GDK_SHIFT_MASK);
        }
        return true;
    }
    bool doubleclicked(ButtonReleaseEvent const &event) override
    {
        if (event.button != 1) return false;
        // The first release of a double-click is an ordinary click. Restore
        // just that member so the popup can still edit the original group.
        if (_restore_on_double_click && !_owner._selected.contains(_corner)) {
            _owner.choose(_corner, true);
        }
        _restore_on_double_click = false;
        _owner.open(_corner, position());
        return true;
    }
    Glib::ustring _getTip(unsigned) const override
    {
        return _("Live Corner: drag to round; Shift-click selects corners; Alt-click changes type; double-click edits radius");
    }
    Glib::ustring _getDragTip(MotionEvent const &) const override
    {
        auto unit = _owner._pm._desktop->getNamedView()->getDisplayUnit();
        auto const amount = _owner._model.corners[_corner].radius * _owner.displayScale();
        auto const abbreviation = unit ? unit->abbr.c_str() : "px";
        if (_owner.hasApproximateRadius()) {
            return format_tip(_owner._limit_preview ? _("Approximate radius limited to %.2f %s")
                                                   : _("Approximate radius %.2f %s"), amount, abbreviation);
        }
        if (_owner._limit_preview) return format_tip(_("Radius limited to %.2f %s"), amount, abbreviation);
        return format_tip(_("Corner radius: %.2f %s"), amount, abbreviation);
    }
    bool _hasDragTips() const override { return true; }
private:
    LiveCornerController &_owner;
    std::size_t _corner;
    bool _restore_on_double_click = false;
};

bool isLiveCorner(ControlPoint const *point) { return dynamic_cast<LiveCornerWidget const *>(point); }

LiveCornerController::LiveCornerController(PathManipulator &pm) : _pm(pm)
{
    _title.set_text(_("Corners"));
    _radius_label.set_text(_("Radius (px)"));
    _type_label.set_text(_("Corner type"));
    _rounding_label.set_text(_("Rounding"));
    _type.set_model(Gtk::StringList::create({_ ("Round"), _ ("Inverted Round"), _ ("Chamfer")}));
    _rounding.set_model(Gtk::StringList::create({_ ("Absolute"), _ ("Relative")}));
    _radius.set_range(0, 1e9);
    _radius.set_increments(1, 10);
    _radius.set_digits(2);
    _radius.set_numeric(false);
    _radius.set_update_policy(Gtk::SpinButton::UpdatePolicy::IF_VALID);
    _radius.set_tooltip_text(_("Enter a radius of zero or more. Try 1/8 in or 3 mm + 2 pt."));
    _radius.signal_input().connect(sigc::mem_fun(*this, &LiveCornerController::inputRadius), false);
    // A focus change can update the spin before the dropdown or popup reacts.
    // Leave rejected text in place so it cannot become a valid previous value.
    _radius.signal_output().connect([this] { return _invalid_radius; }, false);
    _radius_label.set_mnemonic_widget(_radius);
    _type_label.set_mnemonic_widget(_type);
    _rounding_label.set_mnemonic_widget(_rounding);
    _fields.set_margin(10);
    for (Gtk::Widget *widget : std::initializer_list<Gtk::Widget *>{&_title, &_type_label, &_type,
         &_radius_label, &_radius, &_rounding_label, &_rounding}) _fields.append(*widget);
    _popup.set_child(_fields);
    _popup.set_autohide(true);
    _radius.signal_value_changed().connect([this] {
        if (_updating || _invalid_radius || !_dragging || _editing.empty()) return;
        // GTK can deliver another notification after set_value() clamps
        // the entry. Keep the limit cue until the user changes the number.
        if (_limit_preview && std::abs(_radius.get_value() -
                _model.corners[_editing.front()].radius * displayScale()) < 1e-8) return;
        applyFields();
    });
    auto change_style = [this] {
        if (_updating || !_dragging || _editing.empty()) return;
        // A dropdown can change with text still pending. Only parse it
        // here. Re-parsing a rounded value in value_changed can alternate
        // forever between e.g. a 99.9999 limit and a 100.00 display.
        _updating = true;
        if (!updateRadius()) {
            // A group can contain different styles. Restore the one shown
            // for the corner that opened the popup, even if it was not first.
            auto const &corner = _model.corners[_popup_corner];
            _type.set_selected(unsigned(corner.style));
            _rounding.set_selected(unsigned(corner.rounding));
        }
        _updating = false;
        if (!_invalid_radius) applyFields();
    };
    _type.property_selected().signal_changed().connect(change_style);
    _rounding.property_selected().signal_changed().connect(change_style);
    _popup.signal_closed().connect([this] {
        if (_updating || _editing.empty()) return;
        // Clicking outside can close the popup before the entry loses
        // focus. Do not round an untouched radius to the display precision.
        bool const valid = updateRadius();
        if (!valid) {
            _pm._desktop->messageStack()->flash(WARNING_MESSAGE, _("Invalid radius. Corner changes cancelled."));
        }
        finish(!valid);
    });
    auto keys = Gtk::EventControllerKey::create();
    keys->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    keys->signal_key_pressed().connect([this](guint key, guint, Gdk::ModifierType) {
        if (key != GDK_KEY_Escape && key != GDK_KEY_Return && key != GDK_KEY_KP_Enter) return false;
        // Nested dropdown lists consume Enter/Escape themselves. Only accept or
        // cancel Corners after the list has closed and focus returned to a field.
        auto root = gtk_widget_get_root(GTK_WIDGET(_popup.gobj()));
        auto focus = root ? gtk_root_get_focus(root) : nullptr;
        auto dropdown_open = [this](GtkWidget *widget, auto const &self) -> bool {
            for (auto child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
                if (GTK_IS_POPOVER(child) && child != GTK_WIDGET(_popup.gobj()) && gtk_widget_get_mapped(child)) return true;
                if (self(child, self)) return true;
            }
            return false;
        };
        bool nested = dropdown_open(GTK_WIDGET(_pm._desktop->getCanvas()->gobj()), dropdown_open);
        if (nested) return false;
        if (key != GDK_KEY_Escape && (!focus ||
            (focus != GTK_WIDGET(_radius.gobj()) && !gtk_widget_is_ancestor(focus, GTK_WIDGET(_radius.gobj()))))) return false;
        if (key != GDK_KEY_Escape && !updateRadius()) return true;
        finish(key == GDK_KEY_Escape);
        _popup.popdown();
        _pm._desktop->getCanvas()->grab_focus();
        return true;
    }, false);
    _popup.add_controller(keys);
    _display = std::make_unique<CornerDisplayPreferences>([this] { queueRefresh(); });
    queueRefresh();
}

LiveCornerController::~LiveCornerController()
{
    if (_leader) _leader->finish(true);
    _display.reset();
    _refresh_idle.disconnect();
    _updating = true;
    if (_dragging && _pm._path) _pm.previewCorners(_pm._spcurve);
    _popup.popdown();
    if (_popup.get_parent()) _popup.unparent();
    _widgets.clear();
}

void LiveCornerController::queueRefresh(bool reset_selection)
{
    if (_dragging) return;
    if (reset_selection) _selected.clear();
    if (_refresh_idle.connected()) return;
    _refresh_idle = Glib::signal_idle().connect([this] { refresh(); return false; });
}

void LiveCornerController::geometryChanged()
{
    if (_dragging) return; // The corner edit itself owns its preview and controls.
    _refresh_idle.disconnect();
    refresh();
}

// A position alone cannot identify an anchor. Subpaths, or two selected
// objects, may touch or even share their entire outline.
static std::vector<std::vector<Node *>> indexNodes(SubpathList &subpaths, Model::NodeMap &map,
                                                   Geom::PathVector const *native_rect)
{
    std::vector<std::vector<Node *>> nodes(map.size());
    if (subpaths.size() != map.size()) return nodes;
    std::size_t p = 0;
    for (auto const &subpath : subpaths) {
        auto &indices = map[p];
        auto &row = nodes[p++];
        if (subpath->size() != indices.count) {
            // SPRect omits a straight side when its two radii fill the
            // side. The adjoining rounds then share a single anchor.
            if (!native_rect || native_rect->size() != 1 || indices.anchors.size() != 4 ||
                indices.count != 8 || subpath->size() < 4 || subpath->size() > 6) continue;
            auto const &path = native_rect->front();
            if (path.size_default() < subpath->size()) continue;
            std::size_t arcs = 0;
            for (std::size_t i = 0; i < subpath->size(); ++i) {
                if (!path[i].isLineSegment()) {
                    indices.anchors[++arcs % 4] = {i, (i + 1) % subpath->size()};
                }
            }
            if (arcs != 4) continue;
        }
        row.reserve(subpath->size());
        for (auto &node : *subpath) row.push_back(&node);
    }
    return nodes;
}

void LiveCornerController::refresh()
{
    if (_dragging) return;
    auto shape = _pm._path ? cast<SPShape>(_pm._path) : nullptr;
    if (!shape || shape->hasPathEffectRecursive() || shape->hasMarkers()) {
        _selected.clear();
        _shown.clear();
        _widgets.clear();
        return;
    }
    auto previous = std::move(_model.corners);
    auto text = _pm._path->getRepr()->attribute(attribute);
    auto parsed = Model::read(text);
    if (parsed && parsed->reconcile(_pm._spcurve)) _model = std::move(*parsed);
    else _model = Model::fromPath(_pm._spcurve);
    // Recover native rectangle radii without replacing their elliptical outline.
    // Unequal rx/ry use the same affine frame as a nonuniformly scaled round.
    if (!parsed) {
        if (auto rect = cast<SPRect>(_pm._path)) {
            auto rx = std::min(rect->width.computed / 2, rect->rx._set ? rect->rx.computed : rect->ry.computed);
            auto ry = std::min(rect->height.computed / 2, rect->ry._set ? rect->ry.computed : rect->rx.computed);
            if (rx > 0 && ry > 0) {
                double ratio = ry / rx;
                double x = rect->x.computed, y = rect->y.computed / ratio;
                double w = rect->width.computed, h = rect->height.computed / ratio;
                Geom::Path outline(Geom::Point(x, y));
                outline.appendNew<Geom::LineSegment>(Geom::Point(x + w, y));
                outline.appendNew<Geom::LineSegment>(Geom::Point(x + w, y + h));
                outline.appendNew<Geom::LineSegment>(Geom::Point(x, y + h));
                outline.close();
                _model = Model::fromPath({outline});
                _model.frame = Geom::Scale(1, ratio);
                _model.setRadius({0, 1, 2, 3}, rx);
                // SPRect uses C1 = .554 rather than the circular kappa. Keep
                // that outline exact, so a later node edit only bakes its damage.
                for (auto &corner : _model.corners) corner.handle_factor = .554 / (4. / 3. * std::tan(M_PI / 8));
            }
        }
    }
    Model::NodeMap map;
    _points = _model.nodePoints(_pm._selection.empty() ? nullptr : &map);
    if (!_display->visible) {
        _selected.clear();
        _shown.clear();
        _widgets.clear();
        return;
    }
    // A different path can occupy the same manipulator after an external
    // edit or Undo. An old widget index might now identify another corner.
    bool const same = std::equal(previous.begin(), previous.end(), _model.corners.begin(), _model.corners.end(),
        [](auto const &a, auto const &b) { return a.node == b.node && a.path == b.path; });
    if (!same) _selected.clear();
    bool any = !_pm._selection.empty();
    auto nodes = indexNodes(_pm._subpaths, map, is<SPRect>(_pm._path) ? &_pm._spcurve : nullptr);
    std::vector<std::size_t> shown;
    for (std::size_t c = 0; c < _model.corners.size(); ++c) {
        if (_display->maximum_angle < 180) {
            auto angle = _model.displayAngle(_model.corners[c], _model.frame * _pm._getTransform());
            if (!angle || *angle > _display->maximum_angle * M_PI / 180 + 1e-8) continue;
        }
        // A split can leave some original anchors selected alongside
        // corners now selected by their widgets.
        bool show = !any || _selected.contains(c);
        auto const &corner = _model.corners[c];
        if (!show && corner.path < nodes.size() && !nodes[corner.path].empty() &&
            corner.node < map[corner.path].anchors.size()) {
            auto const ends = map[corner.path].anchors[corner.node];
            auto const &row = nodes[corner.path];
            show = row[ends.incoming]->selected() || row[ends.outgoing]->selected();
        }
        if (show) shown.push_back(c);
    }
    // Keep thousands of on-canvas widgets out of large drawings, as Illustrator
    // does. Geometry and saved live parameters are unaffected by this display cap.
    if (shown.size() > widget_limit) shown.clear();
    std::erase_if(_selected, [&](auto c) { return !std::binary_search(shown.begin(), shown.end(), c); });
    if (!same || shown != _shown || _widgets.size() != shown.size()) {
        _widgets.clear();
        _shown = std::move(shown);
        for (auto c : _shown) _widgets.push_back(std::make_unique<LiveCornerWidget>(*this, c));
    }
    for (std::size_t i = 0; i < _shown.size(); ++i) {
        auto c = _shown[i];
        _widgets[i]->display(widgetPosition(c), _selected.contains(c));
    }
}

Geom::Point LiveCornerController::widgetPosition(std::size_t c) const
{
    auto info = _model.geometry(_model.corners[c]);
    if (!info) return {};
    Geom::Point at = info->anchor * _model.frame;
    if (_points[c].size() == 2) at = (_points[c][0] + _points[c][1]) / 2;
    auto transform = _pm._getTransform();
    auto anchor = info->anchor * _model.frame * transform;
    auto direction = Geom::unit_vector((info->anchor + info->direction) * _model.frame * transform - anchor);
    return at * transform + direction * (21 / _pm._desktop->current_zoom());
}

double LiveCornerController::displayScale() const
{
    auto item = cast<SPItem>(_pm._path);
    auto unit = _pm._desktop->getNamedView()->getDisplayUnit();
    return item && unit ? std::max(1e-9, std::abs((_model.frame * item->i2doc_affine()).descrim())) / unit->factor : 1;
}

void LiveCornerController::choose(std::size_t c, bool add)
{
    if (add || _selected.contains(c)) {
        if (!_selected.erase(c)) _selected.insert(c);
    } else {
        for (auto const &entry : _pm._multi_path_manipulator._mmap) {
            auto peer = entry.second->_corners.get();
            if (!peer || peer == this) continue;
            peer->_selected.clear();
            for (std::size_t i = 0; i < peer->_widgets.size(); ++i) {
                peer->_widgets[i]->display(peer->widgetPosition(peer->_shown[i]), false);
            }
        }
        _selected.clear();
        _selected.insert(c);
    }
    for (std::size_t i = 0; i < _widgets.size(); ++i) _widgets[i]->display(widgetPosition(_shown[i]), _selected.contains(_shown[i]));
}

std::vector<std::size_t> LiveCornerController::targets(std::size_t c) const
{
    if (_selected.contains(c)) return {_selected.begin(), _selected.end()};
    if (_selected.empty() && std::find(_shown.begin(), _shown.end(), c) != _shown.end()) return _shown;
    return {c};
}

void LiveCornerController::begin(std::size_t c)
{
    bool explicit_selection = false;
    for (auto const &entry : _pm._multi_path_manipulator._mmap) {
        if (auto peer = entry.second->_corners.get()) explicit_selection |= !peer->_selected.empty();
    }
    bool group = !explicit_selection || _selected.contains(c);
    _peers.clear();
    if (group) {
        for (auto const &entry : _pm._multi_path_manipulator._mmap) {
            auto peer = entry.second->_corners.get();
            if (!peer || peer == this) continue;
            auto chosen = explicit_selection ? std::vector<std::size_t>(peer->_selected.begin(), peer->_selected.end()) : peer->_shown;
            if (chosen.empty()) continue;
            _peers.push_back(entry.second);
            peer->_editing = std::move(chosen);
        }
    }
    _editing = group ? targets(c) : std::vector<std::size_t>{c};
    if (_editing.empty()) _editing.push_back(c);
    for (auto peer : groupControllers()) {
        peer->_refresh_idle.disconnect();
        peer->_before = peer->_model;
        peer->_dragging = true;
        peer->_cancelled = false;
        peer->_leader = this;
    }
    _start_radius = _model.corners[c].radius;
}

std::vector<LiveCornerController *> LiveCornerController::groupControllers()
{
    std::vector<LiveCornerController *> result{this};
    for (auto const &pm : _peers) if (pm->_corners) result.push_back(pm->_corners.get());
    return result;
}

bool LiveCornerController::hasApproximateRadius()
{
    for (auto peer : groupControllers()) {
        for (auto i : peer->_editing) if (peer->_model.approximateRadius(i)) return true;
    }
    return false;
}

double LiveCornerController::updateGroupRadius(double displayed_amount)
{
    auto peers = groupControllers();
    std::vector<RadiusGroup> groups;
    for (auto peer : peers) groups.push_back({&peer->_model, peer->_editing, peer->displayScale()});
    double applied = setSharedRadius(groups, displayed_amount);
    bool limit = displayed_amount > applied + 1e-5;
    for (auto peer : peers) {
        peer->_points = peer->_model.nodePoints();
        for (std::size_t i = 0; i < peer->_widgets.size(); ++i) {
            auto const corner = peer->_shown[i];
            bool const limited = limit && std::binary_search(peer->_editing.begin(), peer->_editing.end(), corner);
            peer->_widgets[i]->display(peer->widgetPosition(corner), peer->_selected.contains(corner), limited);
        }
        if (limit) {
            if (!peer->_limit_preview) peer->_limit_preview = make_canvasitem<Inkscape::CanvasItemBpath>(peer->_pm._desktop->getCanvasTemp());
            peer->_limit_preview->set_stroke(0xe53935ff);
            peer->_limit_preview->set_bpath(peer->_model.roundedCurves(peer->_editing) * peer->_pm._getTransform());
        } else peer->_limit_preview.reset();
        peer->_pm.previewCorners(peer->_model.render());
    }
    return applied;
}

void LiveCornerController::previewSplitAnchors()
{
    auto const count = previewAnchors(_points, _editing, _pm._getTransform(), [&](std::size_t i, Geom::Point at) {
        if (i < _anchor_preview.size()) {
            _anchor_preview[i]->set_position(at);
            return;
        }
        // Cyan squares distinguish the proposed endpoints from the original
        // anchors. Leave their selection, handles and the widget's grab alone.
        auto mark = make_canvasitem<CanvasItemCtrl>(_pm._desktop->getCanvasControls(), CANVAS_ITEM_CTRL_TYPE_NODE_SMOOTH, at);
        mark->set_name("CanvasItemCtrl:LiveCornerAnchor");
        mark->set_pickable(false);
        mark->set_shape(CANVAS_ITEM_CTRL_SHAPE_SQUARE);
        mark->set_fill(0x00ffffff);
        mark->set_stroke(0x000000ff);
        _anchor_preview.push_back(std::move(mark));
    });
    _anchor_preview.resize(count);
}

Geom::Point LiveCornerController::drag(std::size_t c, Geom::Point const &delta, bool cancelled)
{
    if (cancelled) {
        _cancelled = true;
        for (auto peer : groupControllers()) {
            peer->_model = peer->_before;
            peer->_points = peer->_model.nodePoints();
            peer->_limit_preview.reset();
            peer->_anchor_preview.clear();
            peer->_pm.previewCorners(peer->_pm._spcurve);
        }
    }
    else {
        auto info = _before.geometry(_before.corners[c]);
        auto inverse = (_model.frame * _pm._getTransform()).inverse();
        auto local_delta = delta * inverse - Geom::Point(0, 0) * inverse;
        double amount = _start_radius + Geom::dot(local_delta, info->direction) *
            (_model.corners[c].rounding == Rounding::Relative ? 1 : std::tan(info->angle / 2)) /
            std::cos(info->angle / 2);
        auto const peers = groupControllers();
        for (auto peer : peers) peer->_model = peer->_before;
        updateGroupRadius(amount * displayScale());
        for (auto peer : peers) peer->previewSplitAnchors();
    }
    return widgetPosition(c);
}

void LiveCornerController::finish(bool cancelled)
{
    if (!_dragging) return;
    auto peers = groupControllers();
    // Capture the active group before any participant rebuilds its anchors.
    // If a chosen corner splits, transfer the whole group to its widgets,
    // including already rounded peers. Keep a pre-existing widget group intact.
    bool transfer = false;
    if (!cancelled && !_cancelled && !_pm._selection.empty()) {
        bool const widgets = std::any_of(_pm._multi_path_manipulator._mmap.begin(),
                                         _pm._multi_path_manipulator._mmap.end(), [](auto const &entry) {
            auto peer = entry.second->_corners.get();
            return peer && !peer->_selected.empty();
        });
        if (!widgets && std::any_of(_pm._selection.begin(), _pm._selection.end(), [&](auto point) {
                auto node = dynamic_cast<Node *>(point);
                // A segment can be the only reason a corner was visible.
                return node && !node->implicitSelection();
            })) {
            for (auto peer : peers) for (auto i : peer->_editing) {
                if (peer->_before.corners[i].radius == 0 && peer->_model.corners[i].radius > 0) transfer = true;
            }
        }
    }
    bool changed = false;
    for (auto peer : peers) {
        peer->_limit_preview.reset();
        peer->_anchor_preview.clear();
        if (cancelled || _cancelled) {
            peer->_model = peer->_before;
            if (peer->_pm._path) peer->_pm.previewCorners(peer->_pm._spcurve);
        } else if (peer->_pm._path && peer->_model.write() != peer->_before.write()) {
            peer->commit();
            changed = true;
        }
    }
    if (changed) DocumentUndo::done(_pm._desktop->getDocument(), RC_("Undo", "Edit live corners"), INKSCAPE_ICON("tool-node-editor"));
    for (auto peer : peers) {
        if (changed && transfer) peer->_selected.insert(peer->_editing.begin(), peer->_editing.end());
        peer->_dragging = false;
        peer->_leader = nullptr;
        peer->_editing.clear();
        peer->queueRefresh();
    }
    // Losing a peer cancels the whole edit. Close the leader's popup
    // only after its closed handler can no longer commit the preview.
    if ((cancelled || _cancelled) && _popup.get_visible()) {
        // The owning path may be about to disappear. End text input
        // while the spin button still has a native window on Windows.
        auto root = gtk_widget_get_root(GTK_WIDGET(_popup.gobj()));
        if (auto focus = root ? gtk_root_get_focus(root) : nullptr;
            focus && gtk_widget_is_ancestor(focus, GTK_WIDGET(_popup.gobj()))) {
            gtk_root_set_focus(root, nullptr);
        }
        _popup.popdown();
    }
    _peers.clear();
}

void LiveCornerController::commit()
{
    Model::NodeMap before, after;
    _before.render(&before);
    auto geometry = _model.render(&after);
    auto nodes = indexNodes(_pm._subpaths, before, is<SPRect>(_pm._path) ? &_pm._spcurve : nullptr);
    std::vector<std::vector<PathManipulator::CornerAnchor>> restored(after.size());
    for (std::size_t p = 0; p < after.size(); ++p) {
        if (p >= nodes.size() || nodes[p].empty() || before[p].anchors.size() != after[p].anchors.size()) continue;
        restored[p].resize(after[p].count);
        // Only carry across an explicit edge when both of its original
        // endpoints survive unambiguously and are still neighbours.
        std::vector<std::size_t> destination;
        if (_pm._selection.hasSegments() && before[p].count == nodes[p].size()) {
            destination.assign(nodes[p].size(), after[p].count);
        }
        for (std::size_t i = 0; i < before[p].anchors.size(); ++i) {
            auto const from = before[p].anchors[i], to = after[p].anchors[i];
            // Never select the two new endpoints of a previously sharp
            // corner. A collapsed round keeps either endpoint's selection.
            if (!from.split() && to.split()) continue;
            auto copy = [&](std::size_t a, std::size_t b) {
                auto node = nodes[p][a];
                auto &result = restored[p][b];
                result.selected |= _pm._selection.individuallySelected(node) && !node->implicitSelection();
                if (!destination.empty() && from.split() == to.split()) destination[a] = b;
                if (!from.split() && !to.split()) result.type = node->type();
            };
            copy(from.incoming, to.incoming);
            if (from.split()) copy(from.outgoing, to.outgoing);
        }
        for (std::size_t i = 0; i < destination.size(); ++i) {
            auto const next = (i + 1) % destination.size();
            auto const first = destination[i];
            if (first < after[p].count && destination[next] == (first + 1) % after[p].count &&
                _pm._selection.segmentSelected(nodes[p][i], nodes[p][next])) {
                restored[p][first].segment = true;
            }
        }
    }
    _pm.commitCorners(geometry, _model.write(), restored);
}

void LiveCornerController::cycle(std::size_t c)
{
    begin(c);
    for (auto peer : groupControllers()) {
        for (auto i : peer->_editing) peer->_model.corners[i].style = Style((int(peer->_model.corners[i].style) + 1) % 3);
    }
    finish();
}

void LiveCornerController::open(std::size_t c, Geom::Point const &at)
{
    begin(c);
    _updating = true;
    _popup_corner = c;
    setRadiusError(false);
    auto const &corner = _model.corners[c];
    auto unit = _pm._desktop->getNamedView()->getDisplayUnit();
    _radius_label.set_text(Glib::ustring(_("Radius")) + " (" + (unit ? unit->abbr : "px") + ")");
    _radius.set_value(corner.radius * displayScale());
    _displayed_radius = _radius.get_text();
    _type.set_selected(unsigned(corner.style));
    _rounding.set_selected(unsigned(corner.rounding));
    _updating = false;
    if (!_popup.get_parent()) _popup.set_parent(*_pm._desktop->getCanvas());
    auto window = _pm._desktop->d2w(at);
    _popup.set_pointing_to(Gdk::Rectangle(int(window[0]), int(window[1]), 1, 1));
    _popup.popup();
    _radius.grab_focus();
}

int LiveCornerController::inputRadius(double &value)
{
    // GTK can also request input for an untouched spin. Its two displayed
    // decimals are not the full radius, particularly at a shared limit.
    value = _radius.get_value();
    if (_editing.empty()) return 1;
    auto const text = _radius.get_text();
    if (text != _displayed_radius) {
        auto unit = _pm._desktop->getNamedView()->getDisplayUnit();
        if (!unit) unit = Util::UnitTable::get().getUnit("px");
        auto const result = Util::ExpressionEvaluator::evaluateInput(text.raw(), *unit);
        double low, high;
        _radius.get_range(low, high);
        if (!result || *result < low || *result > high) {
            setRadiusError(true);
            return GTK_INPUT_ERROR;
        }
        value = *result;
    }
    if (_invalid_radius) setRadiusError(false);
    return 1;
}

bool LiveCornerController::updateRadius()
{
    if (_invalid_radius || _radius.get_text() != _displayed_radius) _radius.update();
    return !_invalid_radius;
}

void LiveCornerController::setRadiusError(bool invalid)
{
    _invalid_radius = invalid;
    if (invalid) {
        _radius.add_css_class("error");
        gtk_accessible_update_state(GTK_ACCESSIBLE(_radius.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                    GTK_ACCESSIBLE_INVALID_TRUE, -1);
        _title.set_text(_("Invalid radius"));
    } else {
        _radius.remove_css_class("error");
        gtk_accessible_reset_state(GTK_ACCESSIBLE(_radius.gobj()), GTK_ACCESSIBLE_STATE_INVALID);
        _title.set_text(_limit_preview ? _("Radius limit reached") :
                        hasApproximateRadius() ? _("Approximate radius") : _("Corners"));
    }
}

void LiveCornerController::applyFields()
{
    if (_updating || !_dragging || _editing.empty()) return;
    auto const peers = groupControllers();
    auto const rounding = Rounding(_rounding.get_selected());
    bool resize = false;
    for (auto peer : peers) {
        for (auto c : peer->_editing) {
            auto &corner = peer->_model.corners[c];
            resize |= corner.rounding != rounding ||
                      std::abs(corner.radius * peer->displayScale() - _radius.get_value()) > 1e-8;
            corner.style = Style(_type.get_selected());
            corner.rounding = rounding;
        }
    }
    // Like Alt-click, a style-only change keeps the split anchors.
    // In particular, do not refit a saved version 1 round here.
    if (!resize) {
        for (auto peer : peers) {
            if (peer->_limit_preview) {
                peer->_limit_preview->set_bpath(peer->_model.roundedCurves(peer->_editing) * peer->_pm._getTransform());
            }
            peer->_pm.previewCorners(peer->_model.render());
        }
        return;
    }
    auto amount = updateGroupRadius(_radius.get_value());
    _updating = true;
    setRadiusError(false);
    _radius.set_value(amount);
    _displayed_radius = _radius.get_text();
    _updating = false;
}

void LiveCornerController::updateMetadata()
{
    if (_dragging || !_pm._path) return;
    auto repr = _pm._path->getRepr();
    auto text = repr->attribute(attribute);
    if (!text) return;
    auto model = Model::read(text);
    std::string value;
    if (model && model->reconcile(_pm._spcurve)) value = model->write();
    repr->setAttribute(attribute, value.empty() ? nullptr : value.c_str());
    queueRefresh();
}

void LiveCornerController::captureNativeCorners()
{
    if (_dragging || !is<SPRect>(_pm._path)) return;
    // Native rx/ry already represent live rounds before auxiliary data exists.
    // Capture them before an ordinary anchor edit replaces the rectangle.
    refresh();
    auto model = _model;
    if (!model.hasRounding() || !model.reconcile(_pm._spcurve)) return;
    auto value = model.write();
    _pm._path->getRepr()->setAttribute(attribute, value.empty() ? nullptr : value.c_str());
}

void LiveCornerController::cancelPreview()
{
    if (_leader) _leader->finish(true);
}

void LiveCornerController::pathReleased()
{
    cancelPreview();
    _limit_preview.reset();
    _anchor_preview.clear();
    _dragging = false;
    _editing.clear();
    _updating = true;
    _popup.popdown();
    _updating = false;
    for (auto &widget : _widgets) widget->setVisible(false);
    queueRefresh();
}

} // namespace Inkscape::UI

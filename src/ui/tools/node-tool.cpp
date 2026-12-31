// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file
 * New node tool - implementation.
 */
/* Authors:
 *   Krzysztof Kosiński <tweenk@gmail.com>
 *   Abhishek Sharma
 *
 * Copyright (C) 2009 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "ui/tools/node-tool.h"
#include "ui/tools/clip-edit.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <unordered_set>
#include <glib/gi18n.h>

#include "actions/actions-tools.h"
#include "box-frame.h"
#include "desktop.h"
#include "display/control/canvas-item-bpath.h"
#include "display/control/canvas-item-ctrl.h"
#include "display/control/canvas-item-group.h"
#include "display/control/snap-indicator.h"
#include "document-undo.h"
#include "document.h"
#include "layer-manager.h"
#include "path/path-curve.h"
#include "live_effects/effect.h"
#include "message-context.h"
#include "object/sp-clippath.h"
#include "object/sp-item-group.h"
#include "object/sp-mask.h"
#include "object/sp-namedview.h"
#include "object/sp-root.h"
#include "object/sp-shape.h"
#include "object/sp-text.h"
#include "object/weakptr.h"
#include "rubberband.h"
#include "selection-chemistry.h"
#include "selection.h"
#include "selcue.h"
#include "style.h"
#include "ui/knot/knot-holder.h"
#include "ui/modifiers.h"
#include "ui/shape-editor.h" // temporary!
#include "ui/tool/control-point-selection.h"
#include "ui/tool/curve-drag-point.h"
#include "ui/tool/multi-path-manipulator.h"
#include "ui/tool/node.h"
#include "ui/tool/path-manipulator.h"
#include "ui/tool/live-corner-controller.h"
#include "ui/tool/selectable-control-point.h"
#include "ui/icon-names.h"
#include "util/units.h"
#include "ui/widget/canvas.h"
#include "ui/widget/events/canvas-event.h"
#include "util-string/ustring-format.h"

using Inkscape::Modifiers::Modifier;

/** @struct NodeTool
 *
 * Node tool event context.
 *
 * @par Architectural overview of the tool
 * @par
 * Here's a breakdown of what each object does.
 * - Handle: shows a handle and keeps the node type constraint (smooth / symmetric) by updating
 *   the other handle's position when dragged. Its move() method cannot violate the constraints.
 * - Node: keeps node type constraints for auto nodes and smooth nodes at ends of linear segments.
 *   Its move() method cannot violate constraints. Handles linear grow and dispatches spatial grow
 *   to MultiPathManipulator. Keeps a reference to its NodeList.
 * - NodeList: exposes an iterator-based interface to nodes. It is possible to obtain an iterator
 *   to a node from the node. Keeps a reference to its SubpathList.
 * - SubpathList: list of NodeLists that represents an editable pathvector. Keeps a reference
 *   to its PathManipulator.
 * - PathManipulator: performs most of the single-path actions like reverse subpaths,
 *   delete segment, shift selection, etc. Keeps a reference to MultiPathManipulator.
 * - MultiPathManipulator: performs additional operations for actions that are not per-path,
 *   for example node joins and segment joins. Tracks the control transforms for PMs that edit
 *   clipping paths and masks. It is more or less equivalent to ShapeEditor and in the future
 *   it might handle all shapes. Handles XML commit of actions that affect all paths or
 *   the node selection and removes PathManipulators that have no nodes left after e.g. node
 *   deletes.
 * - ControlPointSelection: keeps track of node selection and a set of nodes that can potentially
 *   be selected. There can be more than one selection. Performs actions that require no
 *   knowledge about the path, only about the nodes, like dragging and transforms. It is not
 *   specific to nodes and can accommodate any control point derived from SelectableControlPoint.
 *   Transforms nodes in response to transform handle events.
 * - TransformHandleSet: displays nodeset transform handles and emits transform events. The aim
 *   is to eventually use a common class for object and control point transforms.
 * - SelectableControlPoint: base for any type of selectable point. It can belong to only one
 *   selection.
 *
 * @par Functionality that resides in weird places
 * @par
 *
 * This list is probably incomplete.
 * - Curve dragging: CurveDragPoint, controlled by PathManipulator
 * - Single handle shortcuts: MultiPathManipulator::event(), ModifierTracker
 * - Linear and spatial grow: Node, spatial grow routed to ControlPointSelection
 * - Committing handle actions performed with the mouse: PathManipulator
 * - Sculpting: ControlPointSelection
 *
 * @par Plans for the future
 * @par
 * - MultiPathManipulator should become a generic shape editor that manages all active manipulator,
 *   more or less like the old ShapeEditor.
 * - Knotholder should be rewritten into one manipulator class per shape, using the control point
 *   classes. Interesting features like dragging rectangle sides could be added along the way.
 * - Better handling of clip and mask editing, particularly in response to undo.
 * - High level refactoring of the event context hierarchy. All aspects of tools, like toolbox
 *   controls, icons, event handling should be collected in one class, though each aspect
 *   of a tool might be in an separate class for better modularity. The long term goal is to allow
 *   tools to be defined in extensions or shared library plugins.
 */

namespace Inkscape::UI::Tools {

Inkscape::CanvasItemGroup *create_control_group(SPDesktop *desktop)
{
    auto group = new Inkscape::CanvasItemGroup(desktop->getCanvasControls());
    group->set_name("CanvasItemGroup:NodeTool");
    return group;
}

// Remember just the owners near the pointer. Recheck their outlines and visibility on each move.
struct ClipHoverCache {
    SPWeakPtr<SPGroup> root;
    Geom::OptRect area;
    std::vector<SPWeakPtr<SPItem>> owners;

    void clear()
    {
        root.reset();
        area = {};
        owners.clear();
    }

    void collect(SPDesktop *desktop, Geom::Point const &point, double tolerance, std::vector<SPItem *> &items);
};

NodeTool::NodeTool(SPDesktop *desktop)
    : ToolBase(desktop, "/tools/nodes", "node.svg")
    , mod_move_no_snapping(Modifiers::Modifier::get(Modifiers::Type::MOVE_NO_SNAPPING))
    , mod_node_invert(Modifiers::Modifier::get(Modifiers::Type::NODE_INVERT))
    , mod_node_remove_from(Modifiers::Modifier::get(Modifiers::Type::NODE_REMOVE_FROM))
    , mod_select_add_to(Modifiers::Modifier::get(Modifiers::Type::SELECT_ADD_TO))
    , mod_select_force_drag(Modifiers::Modifier::get(Modifiers::Type::SELECT_FORCE_DRAG))
    , mod_select_touch_path(Modifiers::Modifier::get(Modifiers::Type::SELECT_TOUCH_PATH))
{
    this->_path_data = new Inkscape::UI::PathSharedData();

    Inkscape::UI::PathSharedData &data = *this->_path_data;
    data.node_data.desktop = desktop;

    // Prepare canvas groups for controls. This guarantees correct z-order, so that
    // for example a dragpoint won't obscure a node
    data.outline_group          = create_control_group(desktop);
    data.node_data.handle_line_group = new Inkscape::CanvasItemGroup(desktop->getCanvasControls());
    data.dragpoint_group        = create_control_group(desktop);
    _transform_handle_group     = create_control_group(desktop);
    data.node_data.node_group   = create_control_group(desktop);
    data.node_data.handle_group = create_control_group(desktop);

    data.node_data.handle_line_group->set_name("CanvasItemGroup:NodeTool:handle_line_group");

    Inkscape::Selection *selection = desktop->getSelection();

    this->_selection_changed_connection.disconnect();
    this->_selection_changed_connection =
        selection->connectChanged(sigc::mem_fun(*this, &NodeTool::selection_changed));

    this->_mouseover_changed_connection.disconnect();
    this->_mouseover_changed_connection =
        Inkscape::UI::ControlPoint::signal_mouseover_change.connect(sigc::mem_fun(*this, &NodeTool::mouseover_changed));

    if (this->_transform_handle_group) {
        this->_selected_nodes = new Inkscape::UI::ControlPointSelection(desktop, this->_transform_handle_group);
    }
    data.node_data.selection = this->_selected_nodes;

    this->_multipath = new Inkscape::UI::MultiPathManipulator(data);

    this->_multipath->signal_coords_changed.connect([this] {
        _desktop->emit_control_point_selected(_selected_nodes);
    });

    _selected_nodes->signal_selection_changed.connect([this] (auto, auto) { update_tip(); });

    // read prefs before adding items to selection to prevent momentarily showing the outline
    sp_event_context_read(this, "show_handles");
    sp_event_context_read(this, "show_outline");
    sp_event_context_read(this, "live_outline");
    sp_event_context_read(this, "live_objects");
    sp_event_context_read(this, "show_path_direction");
    // PROOF: no box with scale and skew handles around the selected anchors. Direct Selection
    // has none in Illustrator, and while it showed, a click on a selected anchor switched the
    // box's mode where it should have selected that anchor alone.
    _selected_nodes->showTransformHandles(false, false);
    sp_event_context_read(this, "edit_clipping_paths");
    sp_event_context_read(this, "edit_masks");

    // A picked clipping path's centre follows its edits, and an undo of them.
    _clip_cache = std::make_unique<ClipHoverCache>();
    auto watch_clips = [this, previous = desktop->getDocument()](SPDesktop *, SPDocument *doc) mutable {
        if (previous != doc) {
            // A direct desktop rebind can retain the tool. Consume the old
            // button release without moving anything or starting a new pick.
            if (_direct_press) _direct_press.emplace().fixed = true;
            _clip_targets.clear();
            _clip_content_targets.clear();
            _clip_centres.clear();
            previous = doc;
        }
        _clip_cache->clear();
        _clip_hover.reset();
        _clip_objects_changed = doc->connectObjectBound([this] { _clip_cache->clear(); });
        _clip_document_modified = doc->connectModified([this, doc](unsigned) {
            _clip_cache->clear();
            // Undo can put the original rectangle back in a clip without
            // touching the selected owner. Discard released manipulators
            // before looking up replacement objects by address.
            if ((!_clip_targets.empty() || !_clip_content_targets.empty()) &&
                !_direct_press && !_multipath->isReplacingItem() &&
                !_desktop->getCanvas()->get_grabbed_canvas_item()) {
                if (doc->isSeeking()) _multipath->cleanup();
                selection_changed(_desktop->getSelection());
                return;
            }
            _updateClipCentres();
        });
    };
    watch_clips(desktop, desktop->getDocument());
    _clip_document_replaced = desktop->connectDocumentReplaced(watch_clips);

    selection_changed(selection);
    update_tip();

    auto prefs = Preferences::get();

    // Direct Selection identifies the object by its path and anchors.
    // Keep the bounding-box cue for the Selection tool only.
    if (prefs->getBool("/tools/nodes/selcue", true)) {
        _text_cue = std::make_unique<SelCue>(desktop, true);
    }

    if (prefs->getBool("/tools/nodes/gradientdrag")) {
        this->enableGrDrag();
    }

    desktop->emit_control_point_selected(_selected_nodes); // sets the coord entry fields to inactive
    sp_update_helperpath(desktop);
}

NodeTool::~NodeTool()
{
    this->_selected_nodes->clear();
    this->get_rubberband()->stop();

    this->enableGrDrag(false);

    if (this->flash_tempitem) {
        _desktop->remove_temporary_canvasitem(this->flash_tempitem);
    }
    for (auto hp : this->_helperpath_tmpitem) {
        _desktop->remove_temporary_canvasitem(hp);
    }
    this->_selection_changed_connection.disconnect();
    // this->_selection_modified_connection.disconnect();
    this->_mouseover_changed_connection.disconnect();

    delete this->_multipath;
    delete this->_selected_nodes;

    _path_data->node_data.node_group->unlink();
    _path_data->node_data.handle_group->unlink();
    _path_data->node_data.handle_line_group->unlink();
    _path_data->outline_group->unlink();
    _path_data->dragpoint_group->unlink();
    _transform_handle_group->unlink();
}

Inkscape::Rubberband *NodeTool::get_rubberband() const
{
    return Inkscape::Rubberband::get(_desktop);
}

void NodeTool::deleteSelected()
{
    auto prefs = Preferences::get();
    // This takes care of undo internally
    _multipath->deleteNodes((NodeDeleteMode)prefs->getInt("/tools/node/delete-mode-default", (int)NodeDeleteMode::automatic));
}

// show helper paths of the applied LPE, if any
void sp_update_helperpath(SPDesktop *desktop)
{
    if (!desktop) {
        return;
    }

    auto nt = dynamic_cast<Tools::NodeTool*>(desktop->getTool());
    if (!nt) {
        // We remove this warning and just stop execution
        // because we are updating helper paths also from LPE dialog so we not unsure the tool used
        // std::cerr << "sp_update_helperpath called when Node Tool not active!" << std::endl;
        return;
    }

    Inkscape::Selection *selection = desktop->getSelection();
    for (auto hp : nt->_helperpath_tmpitem) {
        desktop->remove_temporary_canvasitem(hp);
    }
    nt->_helperpath_tmpitem.clear();
    std::vector<std::pair<Geom::PathVector, Geom::Affine>> cs;
    for (auto item : selection->items_vector()) {
        auto lpeitem = cast<SPLPEItem>(item);
        if (lpeitem && lpeitem->hasPathEffectRecursive()) {
            Inkscape::LivePathEffect::Effect *lpe = lpeitem->getCurrentLPE();
            if (lpe && lpe->isVisible()/* && lpe->showOrigPath()*/) {
                std::vector<Geom::Point> selectedNodesPositions;
                if (nt->_selected_nodes) {
                    Inkscape::UI::ControlPointSelection *selectionNodes = nt->_selected_nodes;
                    for (auto selectionNode : *selectionNodes) {
                        Inkscape::UI::Node *n = dynamic_cast<Inkscape::UI::Node *>(selectionNode);
                        selectedNodesPositions.push_back(n->position());
                    }
                }
                lpe->setSelectedNodePoints(selectedNodesPositions);
                lpe->setCurrentZoom(desktop->current_zoom());
                Geom::PathVector c;
                std::vector<Geom::PathVector> cs = lpe->getCanvasIndicators(lpeitem);
                for (auto &p : cs) {
                    p *= desktop->dt2doc();
                    pathvector_append(c, p);
                }
                if (!c.empty()) {
                    auto helperpath = new Inkscape::CanvasItemBpath(desktop->getCanvasTemp(), c, true);
                    helperpath->set_stroke(0x0000ff9a);
                    helperpath->set_fill(0x0, SP_WIND_RULE_NONZERO); // No fill
                    nt->_helperpath_tmpitem.emplace_back(desktop->add_temporary_canvasitem(helperpath, 0));
                }
            }
        }
    }
}

void NodeTool::set(const Inkscape::Preferences::Entry& value) {
    Glib::ustring entry_name = value.getEntryName();

    if (entry_name == "show_handles") {
        this->show_handles = value.getBool(true);
        this->_multipath->showHandles(this->show_handles);
    } else if (entry_name == "show_outline") {
        this->show_outline = value.getBool();
        this->_multipath->showOutline(this->show_outline);
    } else if (entry_name == "live_outline") {
        this->live_outline = value.getBool();
        this->_multipath->setLiveOutline(this->live_outline);
    } else if (entry_name == "live_objects") {
        this->live_objects = value.getBool();
        this->_multipath->setLiveObjects(this->live_objects);
    } else if (entry_name == "show_path_direction") {
        this->show_path_direction = value.getBool();
        this->_multipath->showPathDirection(this->show_path_direction);
    } else if (entry_name == "edit_clipping_paths") {
        this->edit_clipping_paths = value.getBool();
        this->selection_changed(_desktop->getSelection());
    } else if (entry_name == "edit_masks") {
        this->edit_masks = value.getBool();
        this->selection_changed(_desktop->getSelection());
    } else {
        ToolBase::set(value);
    }
}

/** Recursively collect ShapeRecords */
static
void gather_items(NodeTool *nt, SPItem *base, SPObject *obj, Inkscape::UI::ShapeRole role,
    std::set<Inkscape::UI::ShapeRecord> &s)
{
    using namespace Inkscape::UI;

    if (!obj) {
        return;
    }

    //XML Tree being used directly here while it shouldn't be.
    if (role != SHAPE_ROLE_NORMAL && (is<SPGroup>(obj) || is<SPObjectGroup>(obj))) {
        for (auto& c: obj->children) {
            gather_items(nt, base, &c, role, s);
        }
    } else if (auto item = cast<SPItem>(obj)) {
        ShapeRecord r;
        r.object = obj;
        r.role = role;

        if (role == SHAPE_ROLE_CLIPPING_PATH && base) {
            auto const frame = editable_clip_to_desktop(*base);
            if (!frame || item->i2dt_affine().isSingular()) return;
            // The child's i2dt already includes doc2dt, but stops at the clip definition.
            r.edit_transform = nt->getDesktop()->dt2doc() * *frame;
        } else if (role != SHAPE_ROLE_NORMAL && base) {
            r.edit_transform = base->i2doc_affine();
        }

        if (s.insert(r).second && nt) {
            // this item was encountered the first time
            if (nt->edit_clipping_paths) {
                gather_items(nt, item, item->getClipObject(), SHAPE_ROLE_CLIPPING_PATH, s);
            }

            if (nt->edit_masks) {
                gather_items(nt, item, item->getMaskObject(), SHAPE_ROLE_MASK, s);
            }
        }
    }
}

static bool editable_clip_owner(SPDesktop &desktop, SPItem const &item)
{
    return item.document == desktop.getDocument() && item.style &&
           item.isVisibleAndUnlocked(desktop.dkey) &&
           item.style->visibility.computed == SP_CSS_VISIBILITY_VISIBLE;
}

// Expose ordinary controls without selecting children of the selected
// owner or also picking up its clip and opacity mask from toolbar toggles.
static void clip_contents(SPDesktop &desktop, SPItem &item, std::set<ShapeRecord> &shapes, bool &skipped,
                          bool first_only = false)
{
    if (!item.style || item.isLocked() || desktop.itemIsHidden(&item) || desktop.layerManager().isLayer(&item) ||
        item.style->visibility.computed != SP_CSS_VISIBILITY_VISIBLE || item.transform.isSingular()) {
        skipped = true;
    } else if (is<SPGroup>(&item)) {
        for (auto &child : item.children) {
            if (auto content = cast<SPItem>(&child)) clip_contents(desktop, *content, shapes, skipped, first_only);
            if (first_only && !shapes.empty()) break;
        }
    } else if (auto const shape = cast<SPShape>(&item);
               (shape && shape->curve() && shape->curve()->curveCount()) || is<SPText>(&item)) {
        gather_items(nullptr, nullptr, &item, SHAPE_ROLE_NORMAL, shapes);
    } else {
        skipped = true;
    }
}

void NodeTool::selection_changed(Inkscape::Selection *sel)
{
    // Replacing a primitive at commit temporarily releases it from Selection.
    // Its existing manipulator is retargeted without destroying grabbed controls.
    if (_multipath->isReplacingItem()) return;
    std::set<ShapeRecord> shapes;

    // A clipping path stays picked while the object it is on stays selected.
    auto const gone = [sel](auto const &item) {
        return !item || !sel->includes(item.get()) || !item->getClipObject();
    };
    std::erase_if(_clip_targets, gone);
    std::erase_if(_clip_content_targets, gone);
    std::unordered_set<SPItem *> picked, contents;
    for (auto const &item : _clip_targets) picked.insert(item.get());
    for (auto const &item : _clip_content_targets) contents.insert(item.get());

    for (auto item : sel->items()) {
        if (item && picked.contains(item)) {
            if (editable_clip_owner(*_desktop, *item)) {
                gather_items(this, item, item->getClipObject(), SHAPE_ROLE_CLIPPING_PATH, shapes);
            }
        } else if (item && contents.contains(item)) {
            // An empty set is valid after locking the last editable child.
            // Only an explicit command should show a message or switch tools.
            bool skipped = false;
            clip_contents(*_desktop, *item, shapes, skipped);
        } else if (item) {
            gather_items(this, nullptr, item, SHAPE_ROLE_NORMAL, shapes);
        }
    }

    _showShapes(shapes);
}

void NodeTool::_showShapes(std::set<ShapeRecord> const &shapes)
{
    // use multiple ShapeEditors for now, to allow editing many shapes at once
    // needs to be rethought
    std::erase_if(_shape_editors, [&] (auto const &i) {
        ShapeRecord s;
        s.object = i.first;
        return !shapes.contains(s) || PathManipulator::canEditShape(i.first);
    });

    for (auto const &r : shapes) {
        if (PathManipulator::canEditShape(r.object)) continue;
        auto item = cast<SPItem>(r.object);
        auto [it, inserted] = _shape_editors.try_emplace(item);
        if (inserted) {
            auto transform = r.edit_transform;
            if (r.role == SHAPE_ROLE_CLIPPING_PATH) {
                // Knot holders apply their edit transform before the item transform.
                auto const frame = item->i2dt_affine();
                transform = frame * transform * frame.inverse();
            }
            auto si = std::make_unique<ShapeEditor>(_desktop, transform);
            si->set_item(item);
            it->second = std::move(si);
        }
    }

    _multipath->setItems(shapes);
    _updateClipCentres();
    update_tip();
    sp_update_helperpath(_desktop);
}

bool NodeTool::root_handler(CanvasEvent const &event)
{
    /* things to handle here:
     * 1. selection of items
     * 2. passing events to manipulators
     * 3. some keybindings
     */

    auto selection = _desktop->getSelection();
    auto prefs = Preferences::get();
    auto rubberband = get_rubberband();

    // checks if the modifier for touch path selection is active and sets the cursor accordingly
    auto switch_rubberband_mode = [&](int state) {
        if (mod_select_touch_path->active(state)){
            set_cursor("node-lasso.svg");
            if(rubberband->isStarted()){
                rubberband->setMode(Rubberband::Mode::TOUCHPATH);
                rubberband->setHandle(RUBBERBAND_TOUCHPATH);
            }
        } else {
            set_cursor("node.svg");
            if(rubberband->isStarted()){
                rubberband->setMode(Rubberband::Mode::RECT);
                rubberband->setHandle(RUBBERBAND_RECT);
             }
        }
    };

    if (!rubberband->isStarted()) {
        if (_multipath->event(this, event) || _selected_nodes->event(this, event)) {
            return true;
        }
    }

    bool ret = false;

    inspect_event(event,
    [&] (MotionEvent const &event) {
        if (_direct_press && (event.modifiers & GDK_BUTTON1_MASK)) {
            _directDrag(event);
            ret = true;
            return;
        }

        sp_update_helperpath(_desktop);
        auto over_item = sp_event_context_find_item(_desktop, event.pos, false, true);

        auto const motion_w = event.pos;
        auto const motion_dt = _desktop->w2d(motion_w);

        if (event.modifiers & GDK_BUTTON1_MASK) {
            if (rubberband->isStarted()) {
                rubberband->move(motion_dt);
                _updateSelectionColor(event);
            }

            auto touch_path = mod_select_touch_path->get_label();
            if (rubberband->getMode() == Rubberband::Mode::TOUCHPATH) {
                defaultMessageContext()->setF(Inkscape::NORMAL_MESSAGE,
                    _("<b>Draw over</b> lines to select their nodes; release <b>%s</b> to switch to rubberband selection"), touch_path.c_str());
            } else {
                defaultMessageContext()->setF(Inkscape::NORMAL_MESSAGE,
                    _("<b>Drag around</b> nodes to select them; press <b>%s</b> to switch to box selection"), touch_path.c_str());
            }
            ret = true;
            return;
        } else if (rubberband->isMoved()) {
            // Mouse button is up, but rubberband is still kicking.
            rubberband->stop();
        }

        _hoverClip(motion_w, over_item);

        auto &m = _desktop->getNamedView()->snap_manager;

        // We will show a pre-snap indication for when the user adds a node through double-clicking
        // Adding a node will only work when a path has been selected; if that's not the case then snapping is useless
        if (!_desktop->getSelection()->isEmpty()) {
            if (!mod_move_no_snapping->active(event.modifiers)) {
                m.setup(_desktop);
                auto scp = Inkscape::SnapCandidatePoint(motion_dt, Inkscape::SNAPSOURCE_OTHER_HANDLE);
                m.preSnap(scp, true);
                m.unSetup();
            }
        }

        if (over_item && over_item != _last_over) {
            _last_over = over_item;
            update_tip(event);
        }
        // create pathflash outline

        if (prefs->getBool("/tools/nodes/pathflash_enabled")) {
            if (over_item == flashed_item) {
                return;
            }

            if (!prefs->getBool("/tools/nodes/pathflash_selected") && over_item && selection->includes(over_item)) {
                return;
            }

            if (flash_tempitem) {
                _desktop->remove_temporary_canvasitem(flash_tempitem);
                flash_tempitem = nullptr;
                flashed_item = nullptr;
            }

            auto shape = cast<SPShape>(over_item);
            if (!shape) {
                return; // for now, handle only shapes
            }

            flashed_item = over_item;
            if (!shape->curveForEdit()) {
                return; // break out when curve doesn't exist
            }

            auto c = *shape->curveForEdit() * over_item->i2dt_affine();

            auto flash = new Inkscape::CanvasItemBpath(_desktop->getCanvasTemp(), c, true);
            flash->set_stroke(over_item->highlight_color().toRGBA());
            flash->set_fill(0x0, SP_WIND_RULE_NONZERO); // No fill.
            flash_tempitem =
                _desktop->add_temporary_canvasitem(flash, prefs->getInt("/tools/nodes/pathflash_timeout", 500));
        }
        // do not return true, because we need to pass this event to the parent context
        // otherwise some features cease to work
    },

    [&] (KeyPressEvent const &event) {
        _updateSelectionColor(event);
        switch_rubberband_mode(event.modifiersAfter());
        rubberband->move(_desktop->point());

        // Unconfigurable shortcuts
        switch (auto const key = get_latin_keyval(event)) {
        case GDK_KEY_Escape: // deselect everything
            if (_direct_press) {
                _directCancel();
                ret = true;
                return;
            }
            if (_selected_nodes->empty()) {
                Inkscape::SelectionHelper::selectNone(_desktop);
            } else {
                _selected_nodes->clear();
            }
            update_tip(event);
            ret = true;
            return;

        case GDK_KEY_a:
        case GDK_KEY_A:
            if (mod_ctrl(event) && mod_alt(event)) {
                _selected_nodes->selectAll();
                // Ctrl+A is handled in selection-chemistry.cpp via verb
                update_tip(event);
                ret = true;
                return;
            }
            break;

        case GDK_KEY_h:
        case GDK_KEY_H:
            if (mod_ctrl_only(event)) {
                prefs->setBool("/tools/nodes/show_handles", !show_handles);
                ret = true;
                return;
            }
            break;

        case GDK_KEY_Tab:
        case GDK_KEY_ISO_Left_Tab: {
            if (mod_ctrl(event)) return; // ToolBase switches document tabs.
            ret = true;
            if (_direct_press || rubberband->isStarted() || _desktop->getCanvas()->is_dragging()) return;
            // With no path nodes, use the same object traversal as the Selection tool.
            bool const backwards = key == GDK_KEY_ISO_Left_Tab || mod_shift(event);
            if (!_multipath->empty()) {
                _multipath->shiftSelection(backwards ? -1 : 1);
            } else if (backwards) {
                sp_selection_item_prev(_desktop);
            } else {
                sp_selection_item_next(_desktop);
            }
            return;
        }

        default:
            break;
        }
        update_tip(event);
    },

    [&] (KeyReleaseEvent const &event) {
        _updateSelectionColor(event);
        switch_rubberband_mode(event.modifiersAfter());
        rubberband->move(_desktop->point());
        update_tip(event);

    },

    [&] (ButtonPressEvent const &event) {
        if (event.button != 1) {
            return;
        }

        auto const event_pt = event.pos;
        auto const desktop_pt = _desktop->w2d(event_pt);
        _clip_hover.reset();

        if (event.num_press == 1) {
            if (_directPress(event)) {
                ret = true;
                return;
            }
            rubberband->start(_desktop, desktop_pt, true);
            switch_rubberband_mode(event.modifiers);
            ret = true;
            return;

        }
    },

    [&] (ButtonReleaseEvent const &event) {

        if (event.button != 1) {
            return;
        }

        if (_direct_press) {
            _directRelease();
            ret = true;
            return;
        }

        if (rubberband->isStarted() && rubberband->isMoved()) {
            select_area(rubberband->getPath(), event);
        } else {
            select_point(event);
        }
        rubberband->stop();
        switch_rubberband_mode(event.modifiersAfter());
        ret = true;
        return;
    },

    [&] (CanvasEvent const &event) {}
    );

    return ret || ToolBase::root_handler(event);
}

bool NodeTool::item_handler(SPItem *item, CanvasEvent const &event)
{
    if (ToolBase::item_handler(item, event)) {
        return true;
    }

    bool ret = false;

    // Node shape editors are handled differently than shape tools
    inspect_event(event,
    [&] (ButtonPressEvent const &event) {
        if (event.num_press != 1 || event.button != 1) {
            return;
        }
        for (auto &se : _shape_editors) {
            // This allows users to select an arbitary position in a pattern to edit on canvas.
            if (auto &knotholder = se.second->knotholder) {
                auto const point = event.pos;

                // This allows us to dive into groups and find what the real item is
                if (_desktop->getItemAtPoint(point, true) != knotholder->getItem()) {
                    continue;
                }

                ret |= knotholder->set_item_clickpos(_desktop->w2d(point) * _desktop->dt2doc());
            }
        }
    },
    [&] (CanvasEvent const &event) {}
    );

    return ret;
}

void NodeTool::update_tip(CanvasEvent const &event)
{
    if (event.type() == EventType::KEY_PRESS || event.type() == EventType::KEY_RELEASE) {
        auto modifiers_change = event.modifiersChange();

        if (modifiers_change == 0) {
            return;
        }

        auto modifiers_after = event.modifiers ^ modifiers_change;

        if (mod_select_add_to->active(modifiers_after)) {
            if (_last_over) {
                message_context->setF(Inkscape::NORMAL_MESSAGE,
                    C_("Node tool tip", "<b>%s</b>: drag to add nodes to the selection, "
                    "click to toggle object selection"), mod_select_add_to->get_label().c_str());
            } else {
                message_context->setF(Inkscape::NORMAL_MESSAGE,
                    C_("Node tool tip", "<b>%s</b>: drag to add nodes to the selection"),
                    mod_select_add_to->get_label().c_str());
            }

            return;
        }
    }

    update_tip();
}

void NodeTool::update_tip()
{
    unsigned sz = _selected_nodes->size();
    unsigned total = _selected_nodes->allPoints().size();

    if (sz != 0) {
        // TRANSLATORS: %1 is the number of nodes selected. %2 is the total number of nodes.
        auto nodestring = Glib::ustring::compose(
            ngettext("<b>%1 of %2</b> node selected.", "<b>%1 of %2</b> nodes selected.", total),
            sz, total);

        if (sz == 2) {
            // if there are only two nodes selected, display the angle
            // of a line going through them relative to the X axis.
            Inkscape::UI::ControlPointSelection::Set &selection_nodes = this->_selected_nodes->allPoints();
            std::vector<Geom::Point> positions;
            for (auto selection_node : selection_nodes) {
                if (selection_node->selected()) {
                    Inkscape::UI::Node *n = dynamic_cast<Inkscape::UI::Node *>(selection_node);
                    positions.push_back(n->position());
                }
            }
            g_assert(positions.size() == 2);
            const double angle = Geom::deg_from_rad(Geom::Line(positions[0], positions[1]).angle());
            nodestring += " ";
            // TRANSLATORS: %1 is an angle in degrees, formatted with two decimal places.
            nodestring += Glib::ustring::compose(_("Angle: %1°."),
                                                 Inkscape::ustring::format_classic(std::fixed, std::setprecision(2), angle));
        }

        if (this->_last_over) {
            // TRANSLATORS: The %1 below is where the previous "%1 of %2 nodes selected" sentence gets put.
            auto const dyntip = Glib::ustring::compose(C_("Node tool tip",
                                                          "%1 Drag to select nodes, click to edit only this object (more: Shift)"),
                                                       nodestring);
            this->message_context->set(Inkscape::NORMAL_MESSAGE, dyntip.c_str());
        } else {
            // TRANSLATORS: The %1 below is where the previous "%1 of %2 nodes selected" sentence gets put.
            auto const dyntip = Glib::ustring::compose(C_("Node tool tip",
                                                          "%1 Drag to select nodes, click to clear the selection"),
                                                       nodestring);
            this->message_context->set(Inkscape::NORMAL_MESSAGE, dyntip.c_str());
        }
    } else if (!this->_multipath->empty()) {
        if (this->_last_over) {
            this->message_context->set(Inkscape::NORMAL_MESSAGE, C_("Node tool tip",
                                                                    "Drag to select nodes, click to edit only this object"));
        } else {
            this->message_context->set(Inkscape::NORMAL_MESSAGE, C_("Node tool tip",
                                                                    "Drag to select nodes, click to clear the selection"));
        }
    } else {
        if (this->_last_over) {
            this->message_context->set(Inkscape::NORMAL_MESSAGE, C_("Node tool tip",
                                                                    "Drag to select objects to edit, click to edit this object (more: Shift)"));
        } else {
            this->message_context->set(Inkscape::NORMAL_MESSAGE, C_("Node tool tip",
                                                                    "Drag to select objects to edit"));
        }
    }
}

void NodeTool::DirectPress::set_anchor(SelectableControlPoint *point)
{
    reference = point->position();
    // A first drag must honour the same source switches as a visible node.
    if (auto node = dynamic_cast<Node *>(point)) source = node->snapCandidatePoint().getSourceType();
}

Inkscape::UI::SelectableControlPoint *NodeTool::_nodeNear(Geom::Point const &window_point, double radius) const
{
    Inkscape::UI::SelectableControlPoint *nearest = nullptr;
    double best = radius;
    for (auto point : _selected_nodes->allPoints()) {
        double const d = Geom::distance(_desktop->d2w(point->position()), window_point);
        if (d <= best) {
            best = d;
            nearest = point;
        }
    }
    return nearest;
}

/// A press collects pickable objects. A hover region includes locked or hidden owners too,
/// since those can become pickable again without a geometry change.
static void collect_clipped(SPObject &parent, SPDesktop *desktop, std::vector<SPItem *> &items,
                            Geom::OptRect const &area = {}, bool current_layer = false)
{
    for (auto &child : parent.children) {
        auto item = cast<SPItem>(&child);
        if (!item || (!area && (desktop->itemIsHidden(item) || item->isLocked())) ||
            (current_layer && desktop->layerManager().isLayer(item))) {
            continue;
        }
        if (auto clip = item->getClipObject(); clip && (!area || area->intersects(clip->geometricBounds(item->i2dt_affine())))) {
            items.push_back(item);
        }
        if (is<SPGroup>(item)) {
            collect_clipped(*item, desktop, items, area, current_layer);
        }
    }
}

void ClipHoverCache::collect(SPDesktop *desktop, Geom::Point const &point, double tolerance, std::vector<SPItem *> &items)
{
    auto const layer = desktop->layerManager().currentRoot();
    auto const doc_root = desktop->getDocument()->getRoot();
    // The modified signal can arrive after the next motion event.
    if (doc_root->uflags || doc_root->mflags) {
        clear();
        collect_clipped(*layer, desktop, items);
        return;
    }

    Geom::Rect grab(point, point);
    grab.expandBy(tolerance);
    if (root.get() == layer && area.contains(grab)) {
        for (auto const &owner : owners) {
            if (owner) items.push_back(owner.get());
        }
    } else {
        clear();
        // The whole grab area must stay in this region, even after a zoom or preference change.
        grab.expandBy(64.0 / desktop->current_zoom());
        collect_clipped(*layer, desktop, items, grab);
        if (items.size() <= 128) {
            root = layer;
            area = grab;
            owners.reserve(items.size());
            for (auto item : items) owners.emplace_back(item);
        }
    }
    std::erase_if(items, [desktop](SPItem *item) { return desktop->itemIsHidden(item) || item->isLocked(); });
}

// A centre drag moves every top-level child of the clip. Do not offer it
// if it could move locked or hidden shapes alongside editable paths.
static bool editable_clip_shapes(SPObject &parent)
{
    bool found = false;
    for (auto &child : parent.children) {
        auto item = cast<SPItem>(&child);
        if (!item) continue;
        if (!item->style || item->getClipObject() || item->getMaskObject() ||
            item->isHidden() || item->isLocked() || item->transform.isSingular() ||
            item->style->visibility.computed != SP_CSS_VISIBILITY_VISIBLE) return false;
        if (is<SPGroup>(item)) {
            if (!editable_clip_shapes(*item)) return false;
        } else {
            auto shape = cast<SPShape>(item);
            if (!shape || !shape->curve() || !shape->curve()->curveCount()) return false;
        }
        found = true;
    }
    return found;
}

static bool editable_clip_target(SPDesktop &desktop, SPItem &item)
{
    auto clip = item.getClipObject();
    auto layer = desktop.layerManager().currentLayer();
    return clip && layer && &item != layer && !clip->clippath_units() && !clip->getClipObject() &&
           editable_clip_owner(desktop, item) && desktop.layerManager().layerForObject(&item) == layer &&
           editable_clip_to_desktop(item) && editable_clip_shapes(*clip);
}

ClipEditAvailability clip_edit_availability(SPDesktop &desktop, SPItem &owner)
{
    if (!editable_clip_target(desktop, owner)) return {};
    bool skipped = false;
    std::set<ShapeRecord> shapes;
    clip_contents(desktop, owner, shapes, skipped, true);
    return {true, !shapes.empty()};
}

bool NodeTool::clipAction(SPDesktop *desktop, ClipAction action)
{
    if (!desktop || !desktop->getDocument() || !desktop->getTool() || !desktop->getSelection() ||
        !desktop->getCanvas() || desktop->getCanvas()->get_grabbed_canvas_item()) return false;
    auto const document = desktop->getDocument();
    auto const selection = desktop->getSelection();
    auto const layer = desktop->layerManager().currentLayer();
    auto const nodes = dynamic_cast<NodeTool *>(desktop->getTool());
    if (!layer || (nodes && (nodes->_direct_press || nodes->_multipath->isReplacingItem()))) return false;
    auto const reject = [desktop](char const *reason) {
        desktop->messageStack()->flash(WARNING_MESSAGE, reason);
        return false;
    };
    bool const select = action == ClipAction::SelectMasks;
    bool const contents = action == ClipAction::EditContents;
    std::vector<SPItem *> candidates;
    if (select) {
        collect_clipped(*layer, desktop, candidates, {}, true);
    } else {
        candidates = selection->items_vector();
    }

    bool skipped = false, shared = false;
    std::vector<SPItem *> targets;
    std::set<ShapeRecord> shapes;
    std::unordered_set<SPObject *> owners, definitions;
    for (auto item : candidates) {
        auto const clip = item->getClipObject();
        if (!editable_clip_target(*desktop, *item)) {
            if (!select) {
                return reject(_("Select only visible, unlocked objects with editable clipping paths on this layer."));
            }
            skipped = true;
            continue;
        }
        if (contents) {
            auto const before = shapes.size();
            clip_contents(*desktop, *item, shapes, skipped);
            if (before == shapes.size()) {
                return reject(_("The clipped artwork has no visible, unlocked paths or text to edit."));
            }
        } else {
            // Selection cannot contain both an ancestor and its descendant.
            auto ancestor = item->parent;
            while (ancestor && ancestor != layer && !owners.contains(ancestor)) ancestor = ancestor->parent;
            if (ancestor != layer) {
                skipped = true;
                continue;
            }
            owners.insert(item);
            // One definition has a single manipulator and must move only once.
            shared |= clip->hrefcount > 1;
            if (!definitions.insert(clip).second) {
                if (!select) return reject(_("Select one object per shared clipping path. Edits affect every use."));
                shared = true;
                continue;
            }
        }
        targets.push_back(item);
    }
    if (targets.empty()) {
        return reject(select ? _("No visible, unlocked clipping masks can be edited on this layer.")
                             : _("Select an object with an editable clipping path."));
    }

    // Tool changes can replace the selection or document. Resolve everything
    // again after switching, without retaining any owners in an action callback.
    sigc::scoped_connection closing{desktop->connectDestroy([&desktop](SPDesktop *) { desktop = nullptr; })};
    if (!nodes) {
        if (!desktop->getDesktopWidget() || !desktop->getInkscapeWindow()) return false;
        set_active_tool(desktop, "Node");
        if (!desktop || desktop->getDocument() != document || desktop->getSelection() != selection ||
            desktop->layerManager().currentLayer() != layer || !dynamic_cast<NodeTool *>(desktop->getTool()) ||
            (!select && desktop->getSelection()->items_vector() != candidates)) return false;
        return clipAction(desktop, action);
    }

    nodes->_clip_hover.reset();
    nodes->_clip_targets.clear();
    nodes->_clip_content_targets.clear();
    if (contents) {
        nodes->_clip_content_targets.reserve(targets.size());
        for (auto item : targets) nodes->_clip_content_targets.emplace_back(item);
        nodes->_showShapes(shapes);
    } else {
        nodes->_clip_targets.reserve(targets.size());
        for (auto item : targets) nodes->_clip_targets.emplace_back(item);
        if (select) selection->setList(targets);
        else nodes->selection_changed(selection);
    }
    if (!desktop || desktop->getDocument() != document || desktop->getTool() != nodes) return false;
    Glib::ustring message = contents ? _("Editing clipped artwork.")
                            : select ? _("Editing visible, unlocked outer clipping masks on this layer.")
                                     : _("Editing clipping paths.");
    if (skipped) {
        message += " ";
        message += contents ? _("Some artwork could not be edited.") : _("Nested or unsupported masks were skipped.");
    }
    if (shared) {
        message += " ";
        message += _("Shared masks appear once. Edits affect every use.");
    }
    desktop->messageStack()->flash(shared || skipped ? WARNING_MESSAGE : NORMAL_MESSAGE, message);
    return true;
}

/// The clipping path shape whose outline is under the pointer, within the grab sensitivity.
static std::optional<ClipOutline> clip_outline_under(SPDesktop *desktop, Geom::Point const &window_point,
                                                     ClipHoverCache *hover = nullptr, SPItem *over_item = nullptr)
{
    auto const point = desktop->w2d(window_point);
    auto const tolerance = Preferences::get()->getIntLimited("/options/grabsensitivity/value", 8, 1, 100) /
                           desktop->current_zoom();
    std::vector<SPItem *> items;
    if (hover) {
        hover->collect(desktop, point, tolerance, items);
    } else {
        collect_clipped(*desktop->layerManager().currentRoot(), desktop, items);
    }
    std::ranges::reverse(items); // Topmost first.
    auto const nearest = [&] { return clip_outline_at(items, point, tolerance); };
    auto clip = nearest();
    if (!clip) return {};

    // Only pick the artwork near an outline. A group's own contents never cover its clip.
    if (auto const hit = hover ? over_item : desktop->getItemAtPoint(window_point, true)) {
        auto const covered = [hit](SPItem const *owner) {
            return !owner->isAncestorOf(hit) && sp_object_compare_position(owner, hit) < 0;
        };
        if (covered(clip->clipped)) {
            // A slightly farther outline may still be in front of the artwork.
            std::erase_if(items, covered);
            clip = nearest();
        }
    }
    return clip;
}

/// The selection box's blue, in which PROOF outlines what shows nothing of itself.
constexpr std::uint32_t CLIP_OUTLINE_COLOR = 0x277fffff;

/**
 * PROOF: a press on the outline of a clipping path, or on the centre of a picked one, as with
 * Illustrator's Direct Selection, where the outline is all that shows of a mask's path. The
 * outline picks the clipping path: the object it is on is selected, with the clipping path's
 * anchors in place of its own; the press then takes the anchor or segment under the pointer, as
 * on any path, and elsewhere the clipping path moves alone. The centre moves the picked clipping
 * paths alone. Anchors already shown come first; Shift adds a clipping path or puts it down.
 */
bool NodeTool::_pressClip(ButtonPressEvent const &event)
{
    auto const tolerance = Preferences::get()->getIntLimited("/options/grabsensitivity/value", 8, 1, 100);
    if (_nodeNear(event.pos, tolerance)) {
        return false;
    }
    bool const add = event.modifiers & GDK_SHIFT_MASK;
    auto const point = _desktop->w2d(event.pos);
    DirectPress press;
    press.origin = point;
    press.origin_w = event.pos;
    press.reference = point;
    auto const add_shapes = [&press](SPItem *clipped) {
        auto const frame = editable_clip_to_desktop(*clipped);
        if (!frame) return;
        auto const dt2u = frame->inverse().withoutTranslation();
        for (auto &child : clipped->getClipObject()->children) {
            if (auto shape = cast<SPItem>(&child)) {
                press.clip_shapes.emplace_back(shape, dt2u);
            }
        }
    };

    if (!add) {
        for (auto const &clipped : _clip_targets) {
            if (!clipped || !editable_clip_owner(*_desktop, *clipped) || !editable_clip_to_desktop(*clipped)) continue;
            auto const box = clipped->getClipObject()->geometricBounds(clipped->i2dt_affine());
            if (box && Geom::distance(_desktop->d2w(box->midpoint()), event.pos) <= tolerance) {
                press.reference = box->midpoint();
                // Shift can pick several uses of a single definition.
                // Move it once, in the frame of the centre being dragged.
                add_shapes(clipped.get());
                std::unordered_set<SPClipPath *> moved{clipped->getClipObject()};
                for (auto const &target : _clip_targets) {
                    if (target && editable_clip_owner(*_desktop, *target) && target->getClipObject() &&
                        moved.insert(target->getClipObject()).second) {
                        add_shapes(target.get());
                    }
                }
                _direct_press = press;
                return true;
            }
        }
    }

    auto const clip = clip_outline_under(_desktop, event.pos);
    if (!clip) {
        return false;
    }
    auto const clipped = clip->clipped;
    auto selection = _desktop->getSelection();
    auto const existing = std::ranges::find(_clip_targets, clipped, &SPWeakPtr<SPItem>::get);
    if (existing != _clip_targets.end() && add) {
        _clip_targets.erase(existing);
        selection->remove(clipped);
        press.fixed = true;
        _direct_press = press;
        return true;
    }
    if (!add) {
        _clip_targets.clear();
        _clip_content_targets.clear();
    } else {
        std::erase_if(_clip_content_targets, [clipped](auto const &owner) { return owner.get() == clipped; });
    }
    _clip_targets.emplace_back(clipped);
    if (add) {
        selection->add(clipped);
    } else if (selection->single() != clipped) {
        selection->set(clipped);
    }
    selection_changed(selection); // The clipping path's anchors, also when the object was selected.

    if (auto node = _nodeNear(event.pos, tolerance)) {
        if (!add) _selected_nodes->clear();
        _selected_nodes->insert(node);
        press.set_anchor(node);
    } else if (_multipath->pressSegment(clip->shape, this, event)) {
        return true;
    } else {
        _selected_nodes->clear();
        add_shapes(clipped);
    }
    _direct_press = press;
    return true;
}

/// While nothing is pressed, the outline of a clipping path under the pointer shows, as in
/// Illustrator, unless the clipping path is picked and its own outline shows already.
void NodeTool::_hoverClip(Geom::Point const &window_point, SPItem *over_item)
{
    auto const clip = clip_outline_under(_desktop, window_point, _clip_cache.get(), over_item);
    if (!clip || std::ranges::find(_clip_targets, clip->clipped, &SPWeakPtr<SPItem>::get) != _clip_targets.end()) {
        if (_clip_hover) {
            _clip_hover.reset();
            update_tip();
        }
        return;
    }
    if (!_clip_hover) {
        _clip_hover = make_canvasitem<CanvasItemBpath>(_desktop->getCanvasControls());
        _clip_hover->set_stroke(CLIP_OUTLINE_COLOR);
        _clip_hover->set_fill(0x0, SP_WIND_RULE_NONZERO);
    }
    _clip_hover->set_bpath(clip->path, true);
    message_context->set(Inkscape::NORMAL_MESSAGE,
                         C_("Node tool tip", "<b>Clipping path</b>: click to edit its anchors, drag to reshape it"));
}

/// Move clipping path shapes by a step in desktop coordinates, in the user space of what they clip.
void NodeTool::_moveClipShapes(DirectPress const &press, Geom::Point const &step)
{
    for (auto const &[shape, dt2u] : press.clip_shapes) {
        if (!shape || shape->document != _desktop->getDocument() || !is<SPClipPath>(shape->parent)) continue;
        shape->doWriteTransform(shape->transform * Geom::Translate(step * dt2u), nullptr, false);
    }
}

/// The centre of each picked clipping path, which moves it alone, as in Illustrator.
void NodeTool::_updateClipCentres()
{
    std::vector<Geom::Point> centres;
    for (auto const &clipped : _clip_targets) {
        if (!clipped || !editable_clip_owner(*_desktop, *clipped) || !editable_clip_to_desktop(*clipped)) continue;
        auto const clip = clipped->getClipObject();
        if (auto const box = clip->geometricBounds(clipped->i2dt_affine())) {
            centres.push_back(box->midpoint());
        }
    }
    _clip_centres.resize(std::min(_clip_centres.size(), centres.size()));
    for (std::size_t i = 0; i < centres.size(); ++i) {
        if (i < _clip_centres.size()) {
            _clip_centres[i]->set_position(centres[i]);
        } else {
            _clip_centres.push_back(make_canvasitem<CanvasItemCtrl>(_desktop->getCanvasControls(),
                                                                    CANVAS_ITEM_CTRL_TYPE_BOX_CENTER, centres[i]));
        }
    }
}

/**
 * PROOF: Illustrator's Direct Selection press, for a press on an object outside any handle with
 * no modifier. It selects that object alone, inside groups too. With the pointer on one of its
 * anchors only that anchor is selected; otherwise all of them are, and a drag moves the whole
 * object. An unselected object's anchor can so be selected and dragged in one gesture, where
 * Inkscape needed a click to show the anchors first and dragged a selection box over the fill.
 */
bool NodeTool::_directPress(ButtonPressEvent const &event)
{
    if (event.modifiers & GDK_CONTROL_MASK) {
        return false;
    }
    if (!(event.modifiers & GDK_ALT_MASK) && _pressClip(event)) {
        return true;
    }
    auto item = sp_event_context_find_item(_desktop, event.pos, false, true);
    if (!item) {
        return false;
    }

    if (event.modifiers & GDK_ALT_MASK) {
        // Resolve Alt bending from the press position as well. The invisible
        // curve control can still be at the previous hover position when GTK
        // delivers a press after motion; relying on that control loses the drag.
        auto const tolerance = Preferences::get()->getIntLimited("/options/grabsensitivity/value", 8, 1, 100);
        if (_nodeNear(event.pos, tolerance)) return false;
        return _multipath->pressSegment(item, this, event);
    }

    auto selection = _desktop->getSelection();
    bool const add = event.modifiers & GDK_SHIFT_MASK;
    bool const added_item = add && !selection->includes(item);
    if (added_item) {
        selection->add(item);
    } else if (!add && selection->single() != item) {
        selection->set(item); // Builds the anchors at once.
    }

    DirectPress press;
    press.origin = _desktop->w2d(event.pos);
    press.origin_w = event.pos;
    press.reference = press.origin;

    auto const tolerance = Preferences::get()->getIntLimited("/options/grabsensitivity/value", 8, 1, 100);
    if (auto node = _nodeNear(event.pos, tolerance)) {
        if (!add) _selected_nodes->clear();
        if (add && node->selected()) _selected_nodes->erase(node);
        else _selected_nodes->insert(node);
        press.set_anchor(node);
    } else if (_multipath->pressSegment(item, this, event)) {
        return true;
    } else if (add) {
        if (added_item) selection->remove(item);
        return false;
    } else if (PathManipulator::canEditShape(item)) {
        _selected_nodes->clear();
        press.whole_items = true; // A fill drag keeps the live shape.
    } else if (!_selected_nodes->allPoints().empty()) {
        _selected_nodes->clear();
        _selected_nodes->selectAll(/*implicit=*/true);
        if (auto nearest = _nodeNear(event.pos, Geom::infinity())) {
            press.reference = nearest->position();
        }
    } else {
        press.whole_items = true;
    }
    _direct_press = press;
    return true;
}

void NodeTool::_directDrag(MotionEvent const &event)
{
    auto &press = *_direct_press;
    if (press.fixed) {
        gobble_motion_events(GDK_BUTTON1_MASK);
        return;
    }
    if (!press.moved) {
        auto const tolerance = Preferences::get()->getIntLimited("/options/dragtolerance/value", 0, 0, 100);
        if (Geom::LInfty(event.pos - press.origin_w) < tolerance) {
            return;
        }
        press.moved = true;
        // Whole-object drags here bypass SelTrans. Hide the text baselines
        // during the move, keeping them visible for a click inside tolerance.
        if (press.whole_items && _text_cue) _text_cue->setTransforming(true);
    }

    Geom::Point delta = _desktop->w2d(event.pos) - press.origin;
    if (event.modifiers & GDK_SHIFT_MASK) {
        // Horizontal, vertical or diagonal, as in Illustrator.
        double const step = M_PI / 4;
        double const angle = std::round(Geom::atan2(delta) / step) * step;
        delta = Geom::Point::polar(angle, Geom::dot(delta, Geom::Point::polar(angle)));
        _desktop->getSnapIndicator()->remove_snaptarget();
    } else if (!mod_move_no_snapping->active(event.modifiers)) {
        auto &m = _desktop->getNamedView()->snap_manager;
        std::vector<Inkscape::SnapCandidatePoint> unselected;
        if (!press.whole_items && press.clip_shapes.empty()) {
            _selected_nodes->getUnselectedPoints(unselected);
        }
        m.setupIgnoreSelection(_desktop, true, &unselected);
        Inkscape::SnapCandidatePoint scp(press.reference + delta, press.source);
        auto const sp = m.freeSnap(scp, Geom::OptRect(), false);
        m.unSetup();
        if (sp.getSnapped()) {
            delta = sp.getPoint() - press.reference;
            _desktop->getSnapIndicator()->set_new_snaptarget(sp);
        } else {
            _desktop->getSnapIndicator()->remove_snaptarget();
        }
    }

    auto const step = delta - press.applied;
    if (!press.clip_shapes.empty()) {
        _moveClipShapes(press, step);
    } else if (press.whole_items) {
        _desktop->getSelection()->moveRelative(step);
    } else {
        _selected_nodes->transform(Geom::Translate(step));
    }
    press.applied = delta;

    auto const units = _desktop->getNamedView()->display_units;
    defaultMessageContext()->setF(Inkscape::NORMAL_MESSAGE, _("<b>Move</b> by %s, %s; with <b>Shift</b> to restrict the angle"),
                                  Inkscape::Util::Quantity(delta.x(), "px").string(units).c_str(),
                                  Inkscape::Util::Quantity(delta.y(), "px").string(units).c_str());
    gobble_motion_events(GDK_BUTTON1_MASK);
}

void NodeTool::_directRelease()
{
    auto const press = *_direct_press;
    _direct_press.reset();
    _desktop->getSnapIndicator()->remove_snaptarget();
    if (_text_cue) _text_cue->setTransforming(false);
    if (!press.moved || press.applied == Geom::Point()) {
        return;
    }
    if (!press.clip_shapes.empty()) {
        DocumentUndo::done(_desktop->getDocument(), RC_("Undo", "Move clipping path"), INKSCAPE_ICON("tool-node-editor"));
    } else if (press.whole_items) {
        DocumentUndo::done(_desktop->getDocument(), RC_("Undo", "Move"), INKSCAPE_ICON("tool-node-editor"));
    } else {
        _selected_nodes->signal_commit.emit(Inkscape::UI::COMMIT_MOUSE_MOVE);
    }
    update_tip();
}

void NodeTool::_directCancel()
{
    auto const press = *_direct_press;
    _direct_press.reset();
    _desktop->getSnapIndicator()->remove_snaptarget();
    if (!press.clip_shapes.empty()) {
        _moveClipShapes(press, -press.applied);
    } else if (press.whole_items) {
        _desktop->getSelection()->moveRelative(-press.applied);
    } else {
        _selected_nodes->transform(Geom::Translate(-press.applied));
    }
    if (_text_cue) _text_cue->setTransforming(false);
    _desktop->messageStack()->flash(Inkscape::NORMAL_MESSAGE, _("Move canceled."));
}

void NodeTool::select_area(Geom::Path const &path, ButtonReleaseEvent const &event)
{
    if (_multipath->empty()) {
        // if multipath is empty, select rubberbanded items rather than nodes
        auto selection = _desktop->getSelection();
        auto sel_doc = _desktop->dt2doc() * *path.boundsFast();
        auto items = _desktop->getDocument()->getItemsInBox(_desktop->dkey, sel_doc);
        selection->setList(items);
    } else {
        bool add_to = mod_select_add_to->active(event.modifiers);
        bool remove_from = mod_node_remove_from->active(event.modifiers);
        bool invert = mod_node_invert->active(event.modifiers);

        if (remove_from) {
            // D. Shift+Ctrl pressed, removes nodes under box from existing selection.
            _selected_nodes->selectArea(path, true);
        } else {
            if (!add_to) {
                // A/C. No modifier, selects all nodes, or selects all other nodes.
                _selected_nodes->clear();
            }
            // A/B/C. Adds nodes under box to existing selection.
            _selected_nodes->selectArea(path);
            if (invert) {
                // C. Selects the inverse of all nodes under the box.
                _selected_nodes->invertSelection();
            }
        }
    }
}

void NodeTool::select_point(ButtonReleaseEvent const &event)
{
    if (event.button != 1) {
        return;
    }

    auto selection = _desktop->getSelection();

    auto const force_drag = mod_select_force_drag->active(event.modifiers);
    auto item_clicked = sp_event_context_find_item(_desktop, event.pos, force_drag, true);

    if (!item_clicked) { // nothing under cursor
        // if no Shift, deselect
        // if there are nodes selected, the first click should deselect the nodes
        // and the second should deselect the items
        if (!mod_shift(event)) {
            if (_selected_nodes->empty()) {
                selection->clear();
            } else {
                _selected_nodes->clear();
            }
        }
    } else {
        if (mod_shift(event)) {
            selection->toggle(item_clicked);
        } else if (!selection->includes(item_clicked)) {
            selection->set(item_clicked);
        }
    }
}

void NodeTool::mouseover_changed(Inkscape::UI::ControlPoint *p) {
    using Inkscape::UI::CurveDragPoint;

    CurveDragPoint *cdp = dynamic_cast<CurveDragPoint*>(p);

    if (isLiveCorner(p)) {
        this->set_cursor("node-corner.svg");
        this->cursor_drag = true;
    } else if (cdp) {
        this->set_cursor("node-mouseover.svg");
        this->cursor_drag = true;
    } else if (!cdp && this->cursor_drag) {
        this->set_cursor("node.svg");
        this->cursor_drag = false;
    }
}

void NodeTool::handleControlUiStyleChange() {
    this->_multipath->updateHandles();
}

void NodeTool::_updateSelectionColor(CanvasEvent const &event)
{
    auto rubberband = get_rubberband();
    if (mod_node_remove_from->active(event.modifiersAfter())) {
        // if Ctrl+Shift is pressed, change rubberband operation to remove
        rubberband->setOperation(Rubberband::Operation::REMOVE);
    } else if (mod_node_invert->active(event.modifiersAfter())) {
        // Ctrl pressed, it's an invert option
        rubberband->setOperation(Rubberband::Operation::INVERT);
    } else {
        // Nothing pressed, switch back to add
        rubberband->setOperation(Rubberband::Operation::ADD);
    }
}

} // namespace Inkscape::UI::Tools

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

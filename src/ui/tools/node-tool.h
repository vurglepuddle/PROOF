// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * @brief New node tool with support for multiple path editing
 */
/* Authors:
 *   Krzysztof Kosiński <tweenk@gmail.com>
 *
 * Copyright (C) 2009 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef INKSCAPE_UI_TOOLS_NODE_TOOL_H
#define INKSCAPE_UI_TOOLS_NODE_TOOL_H

#include <memory>
#include <optional>
#include <set>

#include "display/control/canvas-item-ptr.h"
#include "snap-enums.h"
#include "ui/tools/tool-base.h"

namespace Inkscape {
    namespace Display {
        class TemporaryItem;
    }

    namespace UI {
        class MultiPathManipulator;
        class ControlPointSelection;
        class Selector;
        class ControlPoint;
        class SelectableControlPoint;

        struct PathSharedData;
        struct ShapeRecord;
    }

    class Selection;
    class Rubberband;
    class CanvasItemBpath;
    class CanvasItemCtrl;
    class CanvasItemGroup;
    struct ButtonPressEvent;
    struct ButtonReleaseEvent;
    struct MotionEvent;
}

namespace Inkscape::UI::Tools {

struct ClipHoverCache;

class NodeTool : public ToolBase
{
public:
    NodeTool(SPDesktop *desktop);
    ~NodeTool() override;

    Inkscape::UI::ControlPointSelection* _selected_nodes = nullptr;
    Inkscape::UI::MultiPathManipulator* _multipath = nullptr;
    std::vector<Inkscape::Display::TemporaryItem *> _helperpath_tmpitem;
    std::map<SPItem *, std::unique_ptr<ShapeEditor>> _shape_editors;

    bool edit_clipping_paths = false;
    bool edit_masks = false;

    void set(Preferences::Entry const &val) override;
    bool root_handler(CanvasEvent const &event) override;
    bool item_handler(SPItem *item, CanvasEvent const &event) override;
    void deleteSelected();

    enum class ClipAction { EditMask, EditContents, SelectMasks };
    static bool clipAction(SPDesktop *desktop, ClipAction action);

private:
    std::unique_ptr<SelCue> _text_cue;
    Inkscape::Rubberband *get_rubberband() const;

    sigc::connection _selection_changed_connection;
    sigc::connection _mouseover_changed_connection;

    SPItem *flashed_item = nullptr;

    Inkscape::Display::TemporaryItem *flash_tempitem = nullptr;
    Inkscape::UI::Selector* _selector = nullptr;
    Inkscape::UI::PathSharedData* _path_data = nullptr;
    Inkscape::CanvasItemGroup *_transform_handle_group = nullptr;
    SPItem *_last_over = nullptr;

    /**
     * PROOF: a press on an object outside any handle, as with Illustrator's Direct Selection. It
     * selects the object and the anchor under the pointer, or all its anchors, and a drag moves
     * what was selected. Objects without anchors move whole.
     */
    struct DirectPress
    {
        Geom::Point origin;        ///< Desktop point of the press.
        Geom::Point origin_w;      ///< Window point of the press, for the drag tolerance.
        Geom::Point reference;     ///< The point that snaps: the grabbed anchor, or the nearest one.
        Geom::Point applied;       ///< The move applied so far.
        SnapSourceType source = SNAPSOURCE_NODE_CUSP;
        void set_anchor(SelectableControlPoint *point);
        bool whole_items = false;
        bool moved = false;
        bool fixed = false;        ///< The press only picked or put down; a drag moves nothing.
        /// Clipping path shapes that move alone, each with the linear part of its clipped
        /// object's desktop-to-user transform.
        std::vector<std::pair<SPWeakPtr<SPItem>, Geom::Affine>> clip_shapes;
    };
    std::optional<DirectPress> _direct_press;

    /**
     * PROOF: clipping paths picked by their outline, as with Illustrator's Direct Selection. The
     * objects they are on stay selected, and the anchors of their clipping paths are edited
     * instead of their own.
     */
    std::vector<SPWeakPtr<SPItem>> _clip_targets;
    // Explicit Edit Contents keeps the owners selected. The children can
    // change identity on conversion and Undo, so resolve them on refresh.
    std::vector<SPWeakPtr<SPItem>> _clip_content_targets;
    CanvasItemPtr<CanvasItemBpath> _clip_hover;                ///< The outline under the pointer.
    std::vector<CanvasItemPtr<CanvasItemCtrl>> _clip_centres; ///< A drag moves the clipping paths alone.
    std::unique_ptr<ClipHoverCache> _clip_cache;
    sigc::scoped_connection _clip_document_modified, _clip_objects_changed, _clip_document_replaced;
    bool _pressClip(ButtonPressEvent const &event);
    void _hoverClip(Geom::Point const &window_point, SPItem *over_item);
    void _moveClipShapes(DirectPress const &press, Geom::Point const &step);
    void _updateClipCentres();
    void _showShapes(std::set<Inkscape::UI::ShapeRecord> const &shapes);

    bool _directPress(ButtonPressEvent const &event);
    void _directDrag(MotionEvent const &event);
    void _directRelease();
    void _directCancel();
    Inkscape::UI::SelectableControlPoint *_nodeNear(Geom::Point const &window_point, double radius) const;

    bool cursor_drag = false;
    bool show_handles = false;
    bool show_outline =false;
    bool live_outline = false;
    bool live_objects = false;
    bool show_path_direction = false;

    Modifiers::Modifier *mod_move_no_snapping;
    Modifiers::Modifier *mod_node_invert;
    Modifiers::Modifier *mod_node_remove_from;
    Modifiers::Modifier *mod_select_add_to;
    Modifiers::Modifier *mod_select_force_drag;
    Modifiers::Modifier *mod_select_touch_path;

    void selection_changed(Inkscape::Selection *sel);

    void select_area(Geom::Path const &path, ButtonReleaseEvent const &event);
    void select_point(ButtonReleaseEvent const &event);
    void mouseover_changed(Inkscape::UI::ControlPoint *p);
    void update_tip(CanvasEvent const &event);
    void update_tip();
    void handleControlUiStyleChange();

    void _updateSelectionColor(CanvasEvent const &event);
};

void sp_update_helperpath(SPDesktop *desktop);

} // namespace Inkscape::UI::Tools

// Todo: Remove
inline bool INK_IS_NODE_TOOL(Inkscape::UI::Tools::ToolBase const *obj) { return dynamic_cast<Inkscape::UI::Tools::NodeTool const *>(obj); }

#endif // INKSCAPE_UI_TOOLS_NODE_TOOL_H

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

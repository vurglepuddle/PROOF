// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Authors:
 *   Tavmjong Bah
 *
 * Copyright (C) 2023 Tavmjong Bah
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef SEEN_TOOLBAR_TOOL_H
#define SEEN_TOOLBAR_TOOL_H

#include <gtkmm/box.h>
#include <giomm/simpleaction.h>
#include <array>

#include "preferences.h"
#include "ui/widget/generic/popover-bin.h"

namespace Gtk {
class Builder;
class Button;
class ScrolledWindow;
} // namespace Gtk

class InkscapeWindow;
class SPDesktop;

namespace Inkscape::UI {

namespace Widget {
class PopoverMenu;
class FillStrokeControls;
} // namespace Widget

namespace Toolbar {

class ToolToolbar : public Gtk::Box
{
public:
    ToolToolbar(InkscapeWindow *window);
    ~ToolToolbar() override;

    static Glib::ustring get_tool_visible_button_path(const Glib::ustring& button_action_name);
    void setDesktop(SPDesktop *desktop);

    /// Bind the tool buttons of one window. The scrolled window must outlive this binding.
    class ButtonLayout
    {
    public:
        explicit ButtonLayout(Gtk::ScrolledWindow &toolbar);
    private:
        PrefObserver _buttons, _order;
    };

private:
    static void set_visible_buttons(Gtk::ScrolledWindow &tool_toolbar);
    std::unique_ptr<UI::Widget::PopoverMenu> makeContextMenu(InkscapeWindow *window);
    void showContextMenu(InkscapeWindow *window,
                         Gtk::Button &button, Glib::ustring const &tool_name);
    void attachHandlers(Glib::RefPtr<Gtk::Builder> builder, InkscapeWindow *window);
    void updatePaintActions();

    static constexpr const char* tools_button_path = "/toolbox/tools/buttons";

    std::unique_ptr<UI::Widget::PopoverMenu> _context_menu;
    Glib::ustring _context_menu_tool_name;
    UI::Widget::PopoverBin _popoverbin;
    std::unique_ptr<UI::Widget::FillStrokeControls> _paint_controls;
    SPDesktop *_desktop = nullptr;
    std::array<Glib::RefPtr<Gio::SimpleAction>, 6> _paint_actions;
    std::array<sigc::scoped_connection, 6> _paint_activated;
    sigc::scoped_connection _focus_changed, _tool_changed, _desktop_destroyed;

    std::unique_ptr<ButtonLayout> _button_layout;
};

} // namespace Toolbar

} // namespace Inkscape::UI

#endif /* SEEN_TOOLBAR_TOOL_H */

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

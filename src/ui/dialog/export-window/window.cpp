// SPDX-License-Identifier: GPL-2.0-or-later
#include "window.h"
#include "desktop.h"
#include "document.h"
#include "extension/extension.h"
#include "inkscape-window.h"
#include "object/sp-root.h"
#include "preferences.h"
#include "selection.h"
#include "util/expression-evaluator.h"
#include "util/units.h"
#include "ui/dialog-run.h"
#include "ui/dialog/pdf-viewer.h"
#include "ui/util.h"

#include <glibmm/convert.h>
#include <glibmm/main.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/filedialog.h>
#include <gtkmm/messagedialog.h>
#include <gtkmm/textview.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Inkscape::UI::Dialog::ExportPlanning {

namespace {
constexpr char const *coordinate_labels[] = {"X", "Y", "W", "H"};

void field(Gtk::Box &box, char const *name, Gtk::Widget &control)
{
    auto label = Gtk::make_managed<Gtk::Label>(name);
    label->set_xalign(0);
    label->set_size_request(64, -1);
    label->set_mnemonic_widget(control);
    accessible(control, name);
    box.append(*label);
    box.append(control);
}

auto &windows()
{
    static std::map<SPDesktop *, std::shared_ptr<ExportWindow>> instances;
    return instances;
}
}

void show_export_window(SPDesktop &desktop)
{
    auto &window = windows()[&desktop];
    if (!window || !window->get_visible()) {
        window = std::make_shared<ExportWindow>(*desktop.getDocument(), &desktop);
        window->signal_hide().connect([key = &desktop, weak = window->weak_from_this()] {
            // The originating signal can still be executing when the document closes.
            Glib::signal_idle().connect_once([key, weak] {
                auto it = windows().find(key);
                if (it != windows().end() && it->second == weak.lock() && !it->second->get_visible()) {
                    windows().erase(it);
                }
            });
        });
    }
    window->present();
}

ExportWindow::ExportWindow(SPDocument &doc, SPDesktop *desktop)
    : _doc(&doc)
    , _desktop(desktop)
    , _preferences(desktop != nullptr)
{
    auto prefs = Preferences::get();
    set_title(Glib::ustring::compose(_("Export — %1"), doc.getDocumentName() ? doc.getDocumentName() : _("Untitled")));
    set_hide_on_close(true);
    if (_desktop && _desktop->getDesktopWidget()) {
        if (auto owner = _desktop->getInkscapeWindow()) set_transient_for(*owner);
    }
    set_default_size(prefs->getInt("/dialogs/export-window/width", 1180),
                     prefs->getInt("/dialogs/export-window/height", 1000));
    set_size_request(720, 540);
    set_theme(*this, prefs->getBool("/theme/darkTheme", false));
    set_child(_root);
    _root.append(_outer);
    _outer.set_child(_halves);
    _outer.set_policy(Gtk::PolicyType::EXTERNAL, Gtk::PolicyType::AUTOMATIC);
    _outer.set_vexpand(true);
    _halves.append(_left);
    _halves.append(_right);
    _left.set_hexpand(true);
    _left.set_margin(20);
    _right.set_hexpand(false);
    _right.set_size_request(490, 690);
    _right.add_css_class("controls");
    _right.set_margin(0);
    build_left();
    build_right();
    build_footer();
    restore();
    connect_document();
    _updating = false;
    mode(_mode);
    property_default_width().signal_changed().connect(sigc::mem_fun(*this, &ExportWindow::resize));
    auto keys = Gtk::EventControllerKey::create();
    keys->set_propagation_phase(Gtk::PropagationPhase::BUBBLE);
    keys->signal_key_pressed().connect(sigc::mem_fun(*this, &ExportWindow::key), false);
    add_controller(keys);
    auto shortcut = Gtk::EventControllerKey::create();
    shortcut->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    shortcut->signal_key_pressed().connect([this](guint val, guint code, Gdk::ModifierType mods) {
        if (val != GDK_KEY_Return && val != GDK_KEY_KP_Enter) return false;
        return key(val, code, mods);
    }, false);
    add_controller(shortcut);
    signal_map().connect([this] {
        resize();
        set_theme(*this, has_css_class("dark"));
        if (_preferences) restore_position(*this);
    });
    signal_close_request().connect([this] {
        if (!_busy) return false;
        cancel();
        return true;
    }, false);
    signal_hide().connect([this] {
        if (_run) _run->cancel();
        set_pdf_action();
        if (_preferences) remember();
        _closed = true;
    });
}

ExportWindow::~ExportWindow()
{
    _advance.disconnect();
    _grid.focus_note = {};
    _files.focus_note = {};
    release_document();
}

void ExportWindow::resize()
{
    int width, height;
    get_default_size(width, height);
    // Leave enough room for all five translated choices before stacking.
    int minimum, natural, a, b;
    _left.measure(Gtk::Orientation::HORIZONTAL, -1, minimum, natural, a, b);
    bool narrow = width < std::max(900, minimum + 510);
    if (narrow != _narrow) {
        _narrow = narrow;
        _halves.set_orientation(narrow ? Gtk::Orientation::VERTICAL : Gtk::Orientation::HORIZONTAL);
        _grid.set_vexpand(!narrow);
        _grid.set_min_content_height(narrow ? 456 : -1);
        _empty.set_size_request(-1, narrow ? 456 : -1);
        _empty.set_vexpand(!narrow);
    }
}

ExportWindow::Coordinate::Coordinate()
{
    // A unit conversion can leave more precision in the adjustment than the two
    // decimals on screen. Only a deliberate edit should replace that number.
    set_update_policy(UpdatePolicy::IF_VALID);
    signal_changed().connect([this] { _edited = true; });
    signal_output().connect([this] {
        // A focus change can update an invalid spin before Export is clicked.
        // Keep the text for correction as well as the last valid adjustment.
        if (std::exchange(_unfinished, false)) return true;
        char text[64];
        g_snprintf(text, sizeof(text), "%.*f", int(get_digits()), get_value());
        if (get_text() != text) set_text(text);
        _edited = false;
        return true;
    }, false);
}

int ExportWindow::Coordinate::input(double &value, std::string const &unit)
{
    _unfinished = !read(value, unit);
    return _unfinished ? GTK_INPUT_ERROR : 1;
}

bool ExportWindow::Coordinate::read(double &value, std::string const &unit) const
{
    if (!_edited) {
        value = get_value();
        return true;
    }
    auto const display = Util::UnitTable::get().getUnit(unit.c_str());
    auto const result = Util::ExpressionEvaluator::evaluateInput(get_text().raw(), *display);
    if (!result) return false;
    value = *result;
    return in_range(value);
}

bool ExportWindow::Coordinate::in_range(double &value) const
{
    double low, high;
    get_range(low, high);
    // Conversion can miss an exact endpoint (e.g. 0.72 pt = 0.01 in) by a few ulps.
    auto const bounded = std::clamp(value, low, high);
    if (!std::isfinite(value) ||
        std::abs(value - bounded) > 4 * std::numeric_limits<double>::epsilon() * std::abs(bounded)) return false;
    value = bounded;
    return true;
}

void ExportWindow::build_left()
{
    _left.append(_tabs);
    for (auto [choice, title] : std::initializer_list<std::pair<Mode, char const *>>{
            {Mode::Pages, _("Artboards")}, {Mode::Selection, _("Selection")}, {Mode::Layers, _("Layers")},
            {Mode::Document, _("Whole drawing")}, {Mode::Custom, _("Custom area")}}) {
        auto button = Gtk::make_managed<Gtk::ToggleButton>(title);
        button->add_css_class("tab");
        if (!_choices.empty()) button->set_group(*_choices.begin()->second);
        _choices[choice] = button;
        _tabs.append(*button);
        button->signal_toggled().connect([this, choice, button] {
            if (!_updating && button->get_active()) mode(choice);
        });
    }
    _left.append(_tools);
    _tools.append(_all);
    _tools.append(_none);
    _tools.append(_count);
    auto ticks_changed = [this] {
        _grid.ticks();
        if (_updating || !_doc || _busy || _closed) return;
        // A size suggested by the new target is not a manual row edit.
        _updating = true;
        apply_hints(false);
        _updating = false;
        update_plan();
    };
    _all.signal_clicked().connect([this, ticks_changed] {
        _tiles.all(true);
        ticks_changed();
    });
    _none.signal_clicked().connect([this, ticks_changed] {
        _tiles.all(false);
        ticks_changed();
    });
    _left.append(_options);
    _options.append(_each);
    _options.append(_only);
    _options.append(_selected_only);
    _selected_only.signal_toggled().connect(sigc::mem_fun(*this, &ExportWindow::refresh_pictures));
    _each.signal_toggled().connect(sigc::mem_fun(*this, &ExportWindow::update_plan));
    _only.signal_toggled().connect(sigc::mem_fun(*this, &ExportWindow::refresh_pictures));
    _left.append(_custom);
    char const *names[] = {_("X position"), _("Y position"), _("Width"), _("Height")};
    for (unsigned i = 0; i < _coords.size(); ++i) {
        auto &spin = _coords[i];
        spin.set_width_chars(5);
        spin.set_max_width_chars(6);
        spin.set_digits(2);
        spin.set_range(i >= 2 ? .01 : -1.e7, 1.e7);
        spin.set_increments(1, 10);
        spin.set_enable_undo();
        spin.set_tooltip_text(_("Enter a length or a calculation such as 20 mm + 3 pt. Numbers use the selected unit."));
        auto label = Gtk::make_managed<Gtk::Label>(coordinate_labels[i]);
        label->set_mnemonic_widget(spin);
        _custom.append(*label);
        _custom.append(spin);
        accessible(spin, names[i]);
        spin.signal_input().connect([this, i](double &value) {
            auto const result = _coords[i].input(value, _unit);
            if (result == GTK_INPUT_ERROR) custom_error(i);
            return result;
        }, false);
        spin.signal_changed().connect([this, &spin] {
            if (!spin.has_css_class("error")) return;
            spin.remove_css_class("error");
            gtk_accessible_reset_state(GTK_ACCESSIBLE(spin.gobj()), GTK_ACCESSIBLE_STATE_INVALID);
            if (!_updating && !_busy && !_closed) status(idle_status());
        });
        spin.signal_value_changed().connect([this, &spin] {
            // GTK may report the old value again on failed validation.
            if (!spin.has_css_class("error")) update_custom();
        });
    }
    for (auto unit : {"px", "pt", "mm", "cm", "in", "pc"}) _units.append(unit);
    _units.set_active(0);
    _custom.append(_units);
    accessible(_units, _("Custom area units"));
    _units.signal_changed().connect([this] {
        if (_updating) return;
        if (!accept_custom(_units.get_active_text().raw())) {
            _updating = true;
            _units.set_active_text(_unit);
            _updating = false;
        }
    });
    _left.append(_grid);
    _left.append(_empty);
    _empty.set_vexpand(true);
    _grid.tick = [this, ticks_changed](unsigned pos, bool range) {
        _tiles.toggle(pos, range);
        ticks_changed();
    };
    _grid.focus_note = [this](auto name) {
        if (!_busy) _status.set_text(name.empty() ? _message : name);
    };
}

void ExportWindow::build_right()
{
    auto append = [&](Gtk::Widget &child) {
        child.set_margin_start(20);
        child.set_margin_end(20);
        _right.append(child);
    };
    for (auto label : {&_sizes, &_save}) {
        label->add_css_class("heading");
        label->set_xalign(0);
    }
    _sizes.set_margin_top(20);
    append(_sizes);
    append(_formats);
    _formats.defaults.signal_clicked().connect(sigc::mem_fun(*this, &ExportWindow::toggle_defaults));
    _formats.document = [this] { return _doc; };
    _formats.changed = [this] {
        if (!_updating) {
            if (!_rows_edited || !_restore_rows.empty()) {
                _restore_rows.clear();
                _formats.defaults_action(false, true);
            }
            _rows_edited = true;
        }
        update_plan();
    };
    append(_background);
    auto label = Gtk::make_managed<Gtk::Label>(_("Background behind the art"));
    label->set_hexpand(true);
    label->set_xalign(0);
    _background.append(*label);
    for (auto text : {_("Transparent"), _("White"), _("Black"), _("A colour")}) _colour.append(text);
    accessible(_colour, _("Background behind the art"));
    _background.append(_colour);
    _background.append(_picker);
    _picker.set_visible(false);
    _colour.set_active(0);
    auto change_background = [this] {
        _grid.set_background(background());
        if (_updating || _busy || !_doc || _closed) return;
        _background_edited = true;
        // A colour drag cannot change any names or sizes. Only recheck files
        // when leaving a completed run, whose retry used a frozen background.
        if (_run && !_after.get_visible()) {
            _snapshot.reset();
            update_plan();
        }
    };
    _colour.signal_changed().connect([this, change_background] {
        _picker.set_visible(_colour.get_active_row_number() == 3);
        change_background();
    });
    _picker.connectChanged([change_background](auto const &) { change_background(); });
    _save.set_margin_top(10);
    append(_save);
    append(_folder_line);
    field(_folder_line, _("Folder"), _folder);
    _folder_line.append(_browse);
    _browse.signal_clicked().connect(sigc::mem_fun(*this, &ExportWindow::browse));
    append(_name_line);
    field(_name_line, _("Name"), _name);
    _name_line.append(_create);
    _create.signal_clicked().connect([this] {
        if (g_mkdir_with_parents(Glib::filename_from_utf8(directory()).c_str(), 0755) == 0) update_plan();
        else status(_("Could not create the folder. Check its name and permissions."));
    });
    for (auto entry : {&_name, &_folder}) {
        entry->set_hexpand(true);
        entry->set_enable_undo();
        entry->set_width_chars(6);
        entry->signal_changed().connect([this, entry] {
            if (!_updating) {
                if (entry == &_name) _name_edited = true;
                else _folder_edited = true;
            }
            update_plan();
        });
    }
    _folder.signal_changed().connect([this] {
        _folder.set_tooltip_text(_folder.get_text());
        if (!_folder.has_focus()) _folder.set_position(-1);
    });
    append(_files);
    _files.focus_note = _grid.focus_note;
    _files.set_margin_bottom(20);
}

void ExportWindow::build_footer()
{
    _root.append(_footer);
    _footer.add_css_class("export-footer");
    _feedback.set_valign(Gtk::Align::CENTER);
    for (auto button : {&_show_details, &_retry, &_open, &_open_pdf}) button->set_valign(Gtk::Align::CENTER);
    _feedback.set_margin_start(20);
    _feedback.set_hexpand(true);
    truncate(_status);
    _feedback.append(_status);
    _feedback.append(_progress);
    _progress.set_visible(false);
    _footer.append(_feedback);
    _footer.append(_show_details);
    _footer.append(_retry);
    _footer.append(_open);
    _footer.append(_open_pdf);
    _footer.append(_after);
    _footer.append(_export);
    _show_details.set_visible(false);
    _retry.set_visible(false);
    _open.set_visible(false);
    set_pdf_action();
    _open_pdf.set_tooltip_text(_("Open the exported PDF in the system PDF viewer"));
    accessible(_open_pdf, _("Open PDF in the system viewer"));
    _export.add_css_class("primary");
    _export.set_margin_top(14);
    _export.set_margin_bottom(14);
    _export.set_margin_end(20);
    _show_details.signal_clicked().connect(sigc::mem_fun(*this, &ExportWindow::details));
    _retry.signal_clicked().connect([this] { start(true); });
    _open.signal_clicked().connect(sigc::mem_fun(*this, &ExportWindow::open_folder));
    _open_pdf.signal_clicked().connect([this] {
        if (_busy || _closed || !_doc || _pdf_path.empty()) return;
        auto keep = shared_from_this();
        auto const path = _pdf_path;
        if (!view_pdf(path) && !_closed && path == _pdf_path) {
            status(_("Could not open the exported PDF. Use Open folder to find it."));
            if (!can_view_pdf(path)) set_pdf_action();
        }
    });
    _export.signal_clicked().connect([this] {
        if (_busy) cancel();
        else submit();
    });
}

void ExportWindow::custom_error(unsigned index)
{
    if (_updating || _closed || _mode != Mode::Custom) return;
    auto &spin = _coords[index];
    spin.add_css_class("error");
    gtk_accessible_update_state(GTK_ACCESSIBLE(spin.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                GTK_ACCESSIBLE_INVALID_TRUE, -1);
    auto message = index < 2 ? _("%1 must be between -10000000 and 10000000 %2. Try -3 mm.")
                             : _("%1 must be between 0.01 and 10000000 %2. Try 20 mm + 3 pt.");
    status(Glib::ustring::compose(message, coordinate_labels[index], _unit).raw());
}

bool ExportWindow::accept_custom(std::string const &unit)
{
    bool const converting = unit != _unit;
    if (!converting && _mode != Mode::Custom) return true;
    std::array<double, 4> values;
    // Ctrl+Enter runs in the capture phase. A click can arrive after focus
    // moved. Check every coordinate in either case, including a previous error.
    for (unsigned i = 0; i < _coords.size(); ++i) {
        auto &spin = _coords[i];
        auto &value = values[i];
        // The menu may already show the new unit. Pending input belongs to the old one.
        if (!spin.read(value, _unit)) {
            spin.grab_focus();
            spin.select_region(0, -1);
            custom_error(i);
            return false;
        }
        if (converting) {
            // A spin would clamp an unrepresentable dimension. Keep the whole
            // rectangle in its previous unit until all four values fit.
            value = Util::Quantity::convert(value, _unit, unit);
            if (!spin.in_range(value)) {
                status(Glib::ustring::compose(_("The custom area is outside the range for %1. "
                                               "The values remain in %2."), unit, _unit).raw());
                return false;
            }
        }
    }
    if (converting) {
        _updating = true;
        for (unsigned i = 0; i < _coords.size(); ++i) _coords[i].set_value(values[i]);
        _updating = false;
        _unit = unit;
        update_custom();
    } else {
        for (auto &spin : _coords) spin.update();
    }
    return true;
}

void ExportWindow::submit()
{
    if (!_busy && !_closed && _doc && accept_custom(_unit) && _export.get_sensitive()) start(false);
}

bool ExportWindow::key(guint keyval, guint, Gdk::ModifierType mods)
{
    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right) {
        if (auto button = get_focus(); button && button->get_parent() == &_tabs) {
            auto next = keyval == GDK_KEY_Left ? button->get_prev_sibling() : button->get_next_sibling();
            if (auto toggle = dynamic_cast<Gtk::ToggleButton *>(next)) {
                toggle->grab_focus();
                toggle->set_active(true);
            }
            return true;
        }
    }
    if (keyval == GDK_KEY_Escape) {
        if (_busy) cancel();
        else close();
        return true;
    }
    if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) && bool(mods & Gdk::ModifierType::CONTROL_MASK)) {
        submit();
        return true;
    }
    return false;
}

void ExportWindow::status(std::string const &text)
{
    _message = text;
    _status.set_text(text);
    _status.set_tooltip_text(text);
}

void ExportWindow::browse()
{
    auto dialog = Gtk::FileDialog::create();
    dialog->set_title(_("Choose export folder"));
    if (!directory().empty()) dialog->set_initial_folder(Gio::File::create_for_path(Glib::filename_from_utf8(directory())));
    dialog->select_folder(*this, [weak = weak_from_this(), dialog](auto const &result) {
        auto window = weak.lock();
        if (!window || window->_closed) return;
        try {
            if (auto file = dialog->select_folder_finish(result)) {
                window->_folder.set_text(Glib::filename_to_utf8(file->get_path()));
            }
        } catch (Glib::Error const &) {
            // Cancelling the system picker leaves the field alone.
        }
    });
}

void ExportWindow::set_pdf_action(std::string path)
{
    _pdf_path = std::move(path);
    _open_pdf.set_visible(!_pdf_path.empty());
}

void ExportWindow::open_folder()
{
    bool opened = false;
    try {
        opened = UI::open_folder(Glib::filename_from_utf8(_destination));
    } catch (Glib::Error const &) {}
    if (!opened) status(Glib::ustring::compose(_("Could not open the folder. The files are in %1"), _destination));
}

bool ExportWindow::confirm(std::string const &title, std::string const &message, std::string const &accept)
{
    Gtk::MessageDialog dialog(*this, title, false, Gtk::MessageType::QUESTION, Gtk::ButtonsType::NONE);
    dialog.set_secondary_text(message);
    dialog.add_button(_("Cancel"), Gtk::ResponseType::CANCEL);
    dialog.add_button(accept, Gtk::ResponseType::ACCEPT);
    dialog.set_default_response(Gtk::ResponseType::CANCEL);
    return UI::dialog_run(dialog) == Gtk::ResponseType::ACCEPT;
}

void ExportWindow::details()
{
    auto keep = shared_from_this();
    Gtk::Dialog dialog(_("Export details"), *this, true);
    dialog.set_default_size(700, 450);
    Gtk::ScrolledWindow scroll;
    Gtk::TextView text;
    text.set_editable(false);
    text.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    text.get_buffer()->set_text(_details);
    scroll.set_child(text);
    scroll.set_vexpand(true);
    dialog.get_content_area()->append(scroll);
    dialog.add_button(_("Close"), Gtk::ResponseType::CLOSE);
    UI::dialog_run(dialog);
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

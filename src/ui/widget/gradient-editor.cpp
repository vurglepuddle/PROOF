// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * Gradient editor widget for "Fill and Stroke" dialog
 *
 * Author:
 *   Michael Kowalski
 *
 * Copyright (C) 2020-2021 Michael Kowalski
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "gradient-editor.h"

#include <glibmm/i18n.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/expander.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

#include "desktop.h"
#include "display/cairo-utils.h"
#include "color-picker-panel.h"
#include "document-undo.h"
#include "gradient-chemistry.h"
#include "gradient-drag.h"
#include "gradient-selector.h"
#include "ink-inspector.h"
#include "ink-tint.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-stop.h"
#include "selection.h"
#include "ui/builder-utils.h"
#include "ui/icon-names.h"
#include "ui/tools/tool-base.h"
#include "ui/util.h"
#include "ui/widget/color-notebook.h"
#include "ui/widget/generic/spin-button.h"
#include "ui/widget/generic/popover-menu.h"

namespace Inkscape::UI::Widget {

using namespace Inkscape::IO;
using Inkscape::UI::Widget::ColorNotebook;

const std::array<std::tuple<SPGradientSpread, const char*, const char*>, 3>& sp_get_spread_repeats() {
    static auto const repeats = std::to_array({std::tuple
        {SP_GRADIENT_SPREAD_PAD    , C_("Gradient repeat type", "None"),      "gradient-spread-pad"},
        {SP_GRADIENT_SPREAD_REPEAT , C_("Gradient repeat type", "Direct"),    "gradient-spread-repeat"},
        {SP_GRADIENT_SPREAD_REFLECT, C_("Gradient repeat type", "Reflected"), "gradient-spread-reflect"},
    });
    return repeats;
}

GradientEditor::GradientEditor(const char* prefs, Space::Type space, bool show_type_selector, bool show_colorwheel_expander):
    _prefs(prefs),
    _builder(Inkscape::UI::create_builder("gradient-edit.glade")),
    _selector(Gtk::make_managed<GradientSelector>()),
    _colors(new Colors::ColorSet()),
    _repeat_popover{std::make_unique<UI::Widget::PopoverMenu>(Gtk::PositionType::BOTTOM)},
    _offset_btn(get_widget<InkSpinButton>(_builder, "offsetSpin")),
    _turn_gradient(get_widget<Gtk::Button>(_builder, "turnBtn")),
    _angle_adj(get_object<Gtk::Adjustment>(_builder, "adjustmentAngle")),
    _angle_btn(get_widget<InkSpinButton>(_builder, "angle")),
    _main_box(get_widget<Gtk::Box>(_builder, "main-box")),
    _color_picker(ColorPickerPanel::create(space, get_plate_type_preference(prefs, ColorPickerPanel::None), _colors)),
    _linear_btn(get_widget<Gtk::ToggleButton>(_builder, "type-linear")),
    _radial_btn(get_widget<Gtk::ToggleButton>(_builder, "type-radial")),
    _repeat_mode_btn(get_widget<Gtk::MenuButton>(_builder, "repeat-mode"))
{
    // gradient type buttons
    _linear_btn.set_active();
    _linear_btn.signal_clicked().connect([this]{ fire_change_type(true); });
    _radial_btn.signal_clicked().connect([this]{ fire_change_type(false); });
    if (!show_type_selector) {
        _linear_btn.set_visible(false);
        _radial_btn.set_visible(false);
    }

    auto& reverse = get_widget<Gtk::Button>(_builder, "reverseBtn");
    reverse.signal_clicked().connect([this]{ reverse_gradient(); });

    _turn_gradient.signal_clicked().connect([this]{ turn_gradient(90, true); });
    _angle_adj->signal_value_changed().connect([this]{
        turn_gradient(_angle_adj->get_value(), false);
    });

    auto& gradBox = get_widget<Gtk::Box>(_builder, "gradientBox");
    _gradient_image.signal_stop_picked().connect(sigc::mem_fun(*this, &GradientEditor::pick_ink_stop));
    _gradient_image.signal_unmap().connect(sigc::mem_fun(*this, &GradientEditor::forget_ink_stop));
    // gradient stop selected in a gradient widget; sync list selection
    _gradient_image.signal_stop_selected().connect([this](int index) {
        if (index < 0) {
            _current_stop_index = -1;
            stop_selected();
        } else {
            select_stop(index);
        }
        fire_stop_selected(current_stop());
    });
    _gradient_image.signal_stop_offset_changed().connect([this](size_t index, double offset) {
        set_stop_offset(index, offset);
    });
    _gradient_image.signal_add_stop_at().connect([this](double offset) {
        insert_stop_at(offset);
    });
    _gradient_image.signal_delete_stop().connect([this](size_t index) {
        delete_stop(index);
    });
    gradBox.append(_gradient_image);

    _ink_info = Gtk::make_managed<InkInspector>();
    _main_box.append(*_ink_info);
    _gradient_image.signal_stop_info().connect(sigc::track_object([ink = _ink_info](SPStop *stop) {
        ink->set_source(stop);
    }, *_ink_info));
    _tint = make_tint_button(_("Change the ink's tint at this gradient stop only. Enter on the stop does the same."));
    _main_box.append(*_tint);
    _tint->signal_clicked().connect(sigc::track_object([this] { edit_tint(); }, *this));
    _ink_info->signal_refreshed().connect(sigc::track_object(
        [this](SPObject *, std::optional<SpotInk::Ink> const &) { show_tint_button(); }, *this));
    // Tab visits each stop before it leaves the strip. By then the button would only ever get the last.
    auto const key = Gtk::EventControllerKey::create();
    key->signal_key_pressed().connect([this](unsigned keyval, unsigned, Gdk::ModifierType) {
        if ((keyval != GDK_KEY_Return && keyval != GDK_KEY_KP_Enter) || !_tint->get_visible()) return false;
        edit_tint();
        return true;
    }, true);
    _gradient_image.add_controller(key);

    if (show_colorwheel_expander) {
        auto expander = Gtk::make_managed<Gtk::Expander>();
        expander->set_label(_("Color wheel"));
        expander->set_margin_top(8);
        expander->property_expanded().signal_changed().connect([this, expander]{
            _color_picker->set_plate_type(expander->get_expanded() ? ColorPickerPanel::Circle : ColorPickerPanel::None);
        });
        _main_box.append(*expander);
    }

    // add color selector
    _main_box.append(*_color_picker);

    // gradient library in a popup
    get_widget<Gtk::Popover>(_builder, "libraryPopover").set_child(*_selector);
    const int h = 5;
    const int v = 3;
    _selector->set_margin_start(h);
    _selector->set_margin_end(h);
    _selector->set_margin_top(v);
    _selector->set_margin_bottom(v);
    _selector->set_visible(true);
    _selector->show_edit_button(false);
    _selector->set_gradient_size(160, 20);
    _selector->set_name_col_size(120);
    // gradient changed is currently the only signal that GradientSelector can emit:
    _selector->signal_changed().connect([this](SPGradient* gradient) {
        // new gradient selected from the library
        _signal_changed.emit(gradient);
    });

    // connect gradient repeat modes menu
    for (auto [mode, text, icon] : sp_get_spread_repeats()) {
        auto const item = Gtk::make_managed<UI::Widget::PopoverMenuItem>(text, false, icon);
        item->signal_activate().connect([this, mode]{ set_repeat_mode(mode); });
        _repeat_popover->append(*item);
    }
    _repeat_mode_btn.set_popover(*_repeat_popover);
    set_repeat_icon(SP_GRADIENT_SPREAD_PAD);

    _colors->signal_changed.connect([this]() {
        set_stop_color(_colors->getAverage());
    });

    _offset_btn.signal_value_changed().connect([this](double offset) {
        if (auto index = current_stop_index()) {
            set_stop_offset(index.value(), offset / 100.0);
        }
    });

    auto pattern = "99";
    _angle_btn.set_min_size(pattern);
    _offset_btn.set_min_size(pattern);
    _color_picker->get_last_column_size()->add_widget(get_widget<Gtk::Box>(_builder, "offset-box"));
    _color_picker->get_last_column_size()->add_widget(get_widget<Gtk::Box>(_builder, "angle-box"));

    append(_main_box);
}

GradientEditor::~GradientEditor() noexcept = default;

void GradientEditor::set_stop_color(Inkscape::Colors::Color const &color)
{
    if (_update.pending() || !current_stop()) return;

    SPGradient* vector = get_gradient_vector();
    if (!vector) return;

    if (auto stop = current_stop()) {
        if (_document) {
            auto scoped(_update.block());
            sp_set_gradient_stop_color(_document, stop, color);
        }
    }
}

SPStop* GradientEditor::current_stop() {
    SPGradient* vector = _gradient ? _gradient->getVector() : nullptr;

    if (!vector || !vector->hasStops()) return nullptr;

    vector->ensureVector();
    int index = 0;
    for (auto& child : vector->children) {
        if (auto stop = cast<SPStop>(&child)) {
            if (index == _current_stop_index) return stop;

            ++index;
        }
    }

    return nullptr;
}

std::optional<int> GradientEditor::current_stop_index() {
    if (current_stop()) {
        return _current_stop_index;
    }
    return std::nullopt;
}

std::optional<int> GradientEditor::get_stop_index(SPStop* stop) {
    SPGradient* vector = _gradient ? _gradient->getVector() : nullptr;
    if (!vector || !stop) return std::nullopt;

    return sp_number_of_stops_before_stop(vector, stop);
}

SPStop* GradientEditor::get_nth_stop(size_t index) {
    if (SPGradient* vector = get_gradient_vector()) {
        return sp_get_nth_stop(vector, index);
    }
    return nullptr;
}

// stop has been selected in a list view
void GradientEditor::stop_selected() {
    auto scoped(_update.block());
    _colors->clear();

    if (auto stop = current_stop()) {
        _color_picker->set_color(stop->getColor());

        auto [before, after] = sp_get_before_after_stops(stop);
        _offset_btn.set_range(before ? before->offset * 100 : 0, after ? after->offset * 100 : 100);
        _offset_btn.set_sensitive();
        _offset_btn.set_value(stop->offset * 100);

        _gradient_image.set_focused_stop(current_stop_index().value_or(-1));
    }
    else {
        // no selection
        _offset_btn.set_range(0, 0);
        _offset_btn.set_value(0);
        _offset_btn.set_sensitive(false);
    }
}

void GradientEditor::insert_stop_at(double offset) {
    if (SPGradient* vector = get_gradient_vector()) {
        // only insert a new stop if there are some stops present
        if (vector->hasStops()) {
            SPStop* stop = sp_gradient_add_stop_at(vector, offset);
            // select the next stop
            auto pos = sp_number_of_stops_before_stop(vector, stop);
            auto selected = select_stop(pos);
            fire_stop_selected(stop);
            if (!selected) {
                select_stop(pos);
            }
        }
    }
}

void GradientEditor::add_stop(int index) {
    if (SPGradient* vector = get_gradient_vector()) {
        if (SPStop* current = sp_get_nth_stop(vector, index)) {
            SPStop* stop = sp_gradient_add_stop(vector, current);
            // select the next stop
            select_stop(sp_number_of_stops_before_stop(vector, stop));
            fire_stop_selected(stop);
        }
    }
}

void GradientEditor::delete_stop(int index) {
    if (SPGradient* vector = get_gradient_vector()) {
        if (SPStop* stop = sp_get_nth_stop(vector, index)) {
            // try deleting a stop if it can be
            sp_gradient_delete_stop(vector, stop);
        }
    }
}

double line_angle(const Geom::Line& line) {
    auto d = line.finalPoint() - line.initialPoint();
    return std::atan2(d.y(), d.x());
}

// turn linear gradient 90 degrees
void GradientEditor::turn_gradient(double angle, bool relative) {
    if (_update.pending() || !_document || !_gradient) return;

    if (auto linear = cast<SPLinearGradient>(_gradient)) {
        auto scoped(_update.block());

        auto line = Geom::Line(
            Geom::Point(linear->x1.computed, linear->y1.computed),
            Geom::Point(linear->x2.computed, linear->y2.computed)
        );
        auto center = line.pointAt(0.5);
        auto radians = angle / 180 * M_PI;
        if (!relative) {
            radians -= line_angle(line);
        }
        auto rotate = Geom::Translate(-center) * Geom::Rotate(radians) * Geom::Translate(center);
        auto rotated = line.transformed(rotate);

        linear->x1 = rotated.initialPoint().x();
        linear->y1 = rotated.initialPoint().y();
        linear->x2 = rotated.finalPoint().x();
        linear->y2 = rotated.finalPoint().y();

        _gradient->updateRepr();

        DocumentUndo::done(_document, RC_("Undo", "Rotate gradient"), INKSCAPE_ICON("color-gradient"));
    }
}

void GradientEditor::reverse_gradient() {
    if (_document && _gradient) {
        // reverse works on a gradient definition, the one with stops:
        if (SPGradient* vector = get_gradient_vector()) {
            sp_gradient_reverse_vector(vector);
            DocumentUndo::done(_document, RC_("Undo", "Reverse gradient"), INKSCAPE_ICON("color-gradient"));
        }
    }
}

void GradientEditor::set_repeat_mode(SPGradientSpread mode) {
    if (_update.pending()) return;

    if (_document && _gradient) {
        auto scoped(_update.block());

        // spread is set on a gradient reference, which is _gradient object
        _gradient->setSpread(mode);
        _gradient->updateRepr();

        DocumentUndo::done(_document, RC_("Undo", "Set gradient repeat"), INKSCAPE_ICON("color-gradient"));

        set_repeat_icon(mode);
    }
}

void GradientEditor::set_repeat_icon(SPGradientSpread mode) {
    for (auto [repeat_mode, _label, icon_name] : sp_get_spread_repeats()) {
        if (mode == repeat_mode) {
             _repeat_mode_btn.set_icon_name(icon_name);
             break;
        }
    }
}

void GradientEditor::setGradient(SPGradient* gradient) {
    auto scoped(_update.block());
    auto scoped2(_notification.block());
    if (_gradient != gradient) forget_ink_stop();
    _gradient = gradient;
    _document = gradient ? gradient->document : nullptr;
    // The editor keeps its gradient while another paint shows, and the gradient can be deleted
    // meanwhile (left unused when a mesh replaced it): forget it then. A mesh point released on
    // the canvas reached a deleted one through selectStop and crashed (2026-10-17).
    _gradient_release.disconnect();
    if (gradient) _gradient_release = gradient->connectRelease([this](auto) {
        forget_ink_stop();
        _gradient = nullptr;
        _document = nullptr;
        _gradient_image.set_gradient(nullptr);
    });
    set_gradient(gradient);
}

void GradientEditor::set_ink_target(SPDesktop *desktop, PaintTarget paint)
{
    if (_ink_desktop != desktop || _ink_paint != paint) {
        forget_ink_stop();
        _tint_selection.disconnect();
        if (_tint_dialog) _tint_dialog->expire();
    }
    _ink_desktop = desktop;
    _ink_paint = paint;
    show_tint_button();
}

void GradientEditor::forget_ink_stop()
{
    _ink_stop = nullptr;
    _stop_release.disconnect();
    _selection_change.disconnect();
    _tool_change.disconnect();
    _canvas_change.disconnect();
    _focus_change.disconnect();
}

void GradientEditor::pick_ink_stop(int index)
{
    forget_ink_stop();
    if (!_ink_desktop || index < 0 || _current_stop_index != index) return;
    auto window = dynamic_cast<Gtk::Window *>(_gradient_image.get_root());
    if (!window || window->get_focus() != &_gradient_image) return;
    if (auto previous = focused_ink_editor(_ink_desktop)) previous->forget_ink_stop();
    // The Gradient tool may have selected a canvas handle synchronously
    // for this pick. It takes priority, and toggling off the last handle
    // doesn't always emit another stop selection.
    auto tool = _ink_desktop->getTool();
    auto drag = tool ? tool->get_drag() : nullptr;
    if (drag && drag->hasSelection()) return;

    _ink_stop = current_stop();
    if (!_ink_stop) return;
    _stop_release = _ink_stop->connectRelease([this](auto) { forget_ink_stop(); });
    _selection_change = _ink_desktop->getSelection()->connectChanged([this](auto) { forget_ink_stop(); });
    _tool_change = _ink_desktop->connectEventContextChanged([this](auto, auto) { forget_ink_stop(); });
    // A floating panel retains its own focus while a canvas handle is
    // selected and deselected. Don't let the old panel target reappear.
    _canvas_change = _ink_desktop->connect_gradient_stop_selected([this](auto) { forget_ink_stop(); });
    // Moving to another control inside this window also cancels the pick.
    // Activating a different window to click a swatch keeps it.
    _focus_change = window->property_focus_widget().signal_changed().connect([this, window] {
        if (window->get_focus() != &_gradient_image) forget_ink_stop();
    });
}

GradientEditor *GradientEditor::focused_ink_editor(SPDesktop *desktop)
{
    // A floating Fill and Stroke panel keeps its own keyboard focus when a
    // swatch in the document window is clicked. Only inspect focus chains,
    // never an editor's automatically displayed first stop.
    for (auto window : Gtk::Window::list_toplevels()) {
        if (!window) continue;
        auto stops = dynamic_cast<GradientWithStops *>(window->get_focus());
        if (!stops || !stops->get_mapped() || !stops->is_sensitive()) continue;
        for (auto parent = stops->get_parent(); parent; parent = parent->get_parent()) {
            auto editor = dynamic_cast<GradientEditor *>(parent);
            if (editor && editor->_ink_desktop == desktop && editor->_ink_stop) return editor;
        }
    }
    return nullptr;
}

std::optional<PaintTarget> GradientEditor::ink_paint()
{
    auto item = _ink_desktop ? _ink_desktop->getSelection()->singleItem() : nullptr;
    if (!item || item->document != _document || !_ink_stop || !_gradient || getGradient(item, _ink_paint) != _gradient ||
        current_stop() != _ink_stop) return {};
    return _ink_paint;
}

GradientStopInkResult GradientEditor::assign_stop_ink(SpotInk::Ink const &ink)
{
    using Result = GradientStopInkResult;
    if (!ink_paint()) return Result::Ambiguous;
    auto item = _ink_desktop->getSelection()->singleItem();

    // Canvas handles include a synthetic start when the first stop is
    // inset. The panel counts real stop elements only.
    auto const first = _gradient->getVector()->getFirstStop();
    if (!first) return Result::Ambiguous;
    int const index = _current_stop_index + (first->offset != 0);
    auto const type = is<SPLinearGradient>(_gradient) ? POINT_LG_MID : POINT_RG_MID1;
    if (sp_item_gradient_get_stop(item, type, index, _ink_paint) != _ink_stop) return Result::Ambiguous;

    auto const result = sp_gradient_assign_stop_ink({{item, type, index, _ink_paint}}, ink);
    if (result == Result::Changed) {
        // Rebind immediately after a shared ramp was isolated. Further
        // clicks must still affect this same logical stop.
        setGradient(getGradient(item, _ink_paint));
        pick_ink_stop(_current_stop_index);
    }
    return result;
}

/// Why a stop didn't take the ink, in the words of a click on a swatch.
static char const *tint_refusal(GradientStopInkResult result)
{
    using Result = GradientStopInkResult;
    switch (result) {
        case Result::Changed:
        case Result::Unchanged:
            return "";
        case Result::Unsupported:
            return _("This ink cannot be applied to the selected gradient stop.");
        case Result::Conflict:
            return _("This document already uses the same ink name with a different colour.");
        case Result::NotApplicable:
        case Result::Ambiguous:
            break;
    }
    return _("Select a single gradient stop to apply a spot ink.");
}

void GradientEditor::show_tint_button()
{
    _tint->set_visible(_ink_desktop && can_choose_tint(_ink_info->ink(), false));
}

/// The stop whose ink the label shows, if nothing else is selected with it.
SPStop *GradientEditor::tint_stop()
{
    auto const item = _ink_desktop ? _ink_desktop->getSelection()->singleItem() : nullptr;
    auto const stop = current_stop();
    if (!item || !stop || _ink_info->source() != stop || item->document != _document ||
        getGradient(item, _ink_paint) != _gradient) return nullptr;
    // Handles on the canvas take priority. All of them have to be this stop's.
    auto const tool = _ink_desktop->getTool();
    if (auto const drag = tool ? tool->get_drag() : nullptr) {
        for (auto const knot : drag->selected) {
            for (auto const d : knot->draggables) {
                if (d->item != item || d->fill_or_stroke != _ink_paint ||
                    sp_item_gradient_get_stop(item, d->point_type, d->point_i, _ink_paint) != stop) return nullptr;
            }
        }
    }
    return stop;
}

/// Unlike a swatch, the button is beside the stop it is for. That needs no pick, and leaves none behind.
GradientStopInkResult GradientEditor::assign_shown_stop(SPStop *stop, SpotInk::Ink const &ink)
{
    using Result = GradientStopInkResult;
    if (!stop || tint_stop() != stop) return Result::Ambiguous;
    bool const picked = _ink_stop == stop;
    if (!picked) {
        forget_ink_stop();
        _ink_stop = stop;
    }
    // Selected handles stay selected, as they do for a swatch.
    auto const tool = _ink_desktop->getTool();
    auto drag = tool ? tool->get_drag() : nullptr;
    if (drag && !drag->hasSelection()) drag = nullptr;
    bool const previous = drag && drag->local_change;
    if (drag) drag->local_change = true;
    auto const result = assign_stop_ink(ink);
    if (drag && result != Result::Changed) drag->local_change = previous;
    if (!picked) forget_ink_stop();
    return result;
}

void GradientEditor::edit_tint()
{
    // Take up a change of the ink that the label is still waiting to show.
    _ink_info->set_source(_ink_info->source());
    if (!_tint->get_visible()) return;
    auto const ink = *_ink_info->ink();
    auto const stop = tint_stop();

    // The tint it already has goes through the same checks and changes nothing. Say it now rather than
    // after a tint was chosen.
    if (auto const result = assign_shown_stop(stop, ink); result != GradientStopInkResult::Unchanged) {
        _ink_desktop->showNotice(tint_refusal(result));
        return;
    }

    auto const selection = _ink_desktop->getSelection();
    auto const item = selection->singleItem();
    _tint_dialog = std::make_unique<InkTintDialog>(*_ink_info, _("Only this gradient stop changes. Other uses of the ink stay as they are."),
        [this, stop, item, ink](SpotInk::Ink const &chosen) -> Glib::ustring {
            // Either may be gone. They are only compared until tint_stop() finds the same one again.
            if (!_ink_desktop || _ink_desktop->getSelection()->singleItem() != item || tint_stop() != stop ||
                !same_ink(stop_ink(stop), ink)) {
                return InkTintDialog::changed();
            }
            auto const document = _ink_desktop->getDocument();
            auto const result = assign_shown_stop(stop, chosen);
            if (result == GradientStopInkResult::Changed) {
                DocumentUndo::done(document, RC_("Undo", "Change ink tint of gradient stop"), INKSCAPE_ICON("swatches"));
            }
            return tint_refusal(result);
        });
    // Another object can share this very stop, and the label wouldn't notice.
    _tint_selection = selection->connectChanged([this](auto) {
        if (_tint_dialog) _tint_dialog->expire();
    });
    _tint_dialog->show_over(*_tint);
}

SPGradient* GradientEditor::getVector() {
    return _selector->getVector();
}

void GradientEditor::setVector(SPDocument* doc, SPGradient* vector) {
    auto scoped(_update.block());
    _selector->setVector(doc, vector);
}

void GradientEditor::setMode(SelectorMode mode) {
    _selector->setMode(mode);
}

void GradientEditor::setUnits(SPGradientUnits units) {
    _selector->setUnits(units);
}

SPGradientUnits GradientEditor::getUnits() {
    return _selector->getUnits();
}

void GradientEditor::setSpread(SPGradientSpread spread) {
    _selector->setSpread(spread);
}

SPGradientSpread GradientEditor::getSpread() {
    return _selector->getSpread();
}

void GradientEditor::selectStop(SPStop* selected) {
    if (_notification.pending()) return;

    auto scoped(_notification.block());
    select_stop(get_stop_index(selected).value_or(-1));
}

void GradientEditor::set_color_picker_plate(ColorPickerPanel::PlateType type) {
    _color_picker->set_plate_type(type);
    set_plate_type_preference(_prefs.c_str(), type);
}

ColorPickerPanel::PlateType GradientEditor::get_color_picker_plate() const {
    return _color_picker->get_plate_type();
}

SPGradient* GradientEditor::get_gradient_vector() {
    if (!_gradient) return nullptr;
    auto const previous = _gradient->getVector();
    auto vector = sp_gradient_get_forked_vector_if_necessary(_gradient, false);
    if (vector != previous) _gradient_image.set_gradient(vector);
    return vector;
}

SPGradientType GradientEditor::get_type() const {
    return _linear_btn.get_active() ? SP_GRADIENT_TYPE_LINEAR : SP_GRADIENT_TYPE_RADIAL;
}

void GradientEditor::set_gradient(SPGradient* gradient) {
    auto scoped(_update.block());

    SPGradient* vector = gradient ? gradient->getVector() : nullptr;

    if (vector) {
        vector->ensureVector();
    }

    _gradient_image.set_gradient(vector);

    if (!vector || !vector->hasStops()) return;

    auto mode = gradient->isSpreadSet() ? gradient->getSpread() : SP_GRADIENT_SPREAD_PAD;
    set_repeat_icon(mode);

    auto can_rotate = false;
    // only linear gradient can be rotated currently
    if (auto linear = cast<SPLinearGradient>(gradient)) {
        can_rotate = true;
        auto line = Geom::Line(
            Geom::Point(linear->x1.computed, linear->y1.computed),
            Geom::Point(linear->x2.computed, linear->y2.computed)
        );
        auto angle = line_angle(line) * 180 / M_PI;
        _angle_adj->set_value(angle);

        _linear_btn.set_active();
    }
    else {
        _radial_btn.set_active();
    }
    _turn_gradient.set_sensitive(can_rotate);
    _angle_btn.set_sensitive(can_rotate);

    if (!select_stop(_current_stop_index)) select_stop(0);
}

void GradientEditor::set_stop_offset(size_t index, double offset) {
    if (_update.pending()) return;

    // A vertical drag or a pointer beyond the endpoint can report the
    // existing offset. Check it before get_nth_stop forks a shared ramp.
    auto const vector = _gradient ? _gradient->getVector() : nullptr;
    auto const current = vector ? sp_get_nth_stop(vector, index) : nullptr;
    if (!current || current->offset == offset) return;

    // adjust stop's offset after the user edits it in offset spin button or drags stop handle
    if (auto stop = get_nth_stop(index)) {
        auto scoped(_update.block());

        stop->offset = offset;
        if (auto repr = stop->getRepr()) {
            repr->setAttributeCssDouble("offset", stop->offset);
        }

        DocumentUndo::maybeDone(stop->document, "gradient:stop:offset", RC_("Undo", "Change gradient stop offset"), INKSCAPE_ICON("color-gradient"));
    }
}

// select the requested stop
bool GradientEditor::select_stop(int index) {
    // Focusing a handle or showing the ink label must not fork a shared
    // vector. get_nth_stop() obtains a writable vector for actual edits.
    auto vector = _gradient ? _gradient->getVector() : nullptr;
    if (index >= 0 && vector && sp_get_nth_stop(vector, index)) {
        _current_stop_index = index;
        // update related widgets
        stop_selected();
        return true;
    }
     return false;
}

void GradientEditor::fire_stop_selected(SPStop* stop) {
    if (!_notification.pending()) {
        auto scoped(_notification.block());
        emit_stop_selected(stop);
    }
}

void GradientEditor::fire_change_type(bool linear) {
    if (_notification.pending()) return;

    auto scoped(_notification.block());
    _signal_changed.emit(_gradient);
}

} // namespace Inkscape::UI::Widget

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim:filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99:

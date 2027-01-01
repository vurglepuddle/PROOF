// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <limits>
#include <glibmm/i18n.h>

#include "font-size-selector.h"
#include "style.h"
#include "svg/css-ostringstream.h"
#include "ui/accessible-status.h"
#include "util/expression-evaluator.h"

namespace Inkscape::UI::Widget {

#define INIT_PROPERTIES \
    , _unit("/options/font/unitType", SP_CSS_UNIT_PT) \
    , _max_size("/dialogs/textandfont/maxFontSize", 10000)

FontSizeSelector::FontSizeSelector()
    : Glib::ObjectBase("FontSizeSelector")
    INIT_PROPERTIES
{
    _construct();
}

FontSizeSelector::FontSizeSelector(GtkBox *cobject, const Glib::RefPtr<Gtk::Builder>& builder)
    : Glib::ObjectBase("FontSizeSelector")
    , BuildableWidget(cobject, builder)
    INIT_PROPERTIES
{
    _construct();
}

void FontSizeSelector::_construct()
{
    set_orientation(Gtk::Orientation::HORIZONTAL);
    set_spacing(4);

    // Set up size combo
    _size_combo = Gtk::make_managed<UI::Widget::NumberComboBox>();
    append(*_size_combo);

    // Ranges for size
    auto& entry = _size_combo->get_entry();
    entry.set_min_size("9999");
    entry.set_digits(3);
    entry.set_range(0.001, _max_size);

    // Set up unit combo
    _tracker = std::make_unique<UnitTracker>(Util::UNIT_TYPE_LINEAR);
    _unit_combo = _tracker->create_unit_dropdown();
    append(*_unit_combo);

    // Put the warning on the editable text. Correction and Escape both replace it.
    Gtk::Entry *editor = nullptr;
    for (auto child = entry.get_first_child(); child; child = child->get_next_sibling()) {
        editor = dynamic_cast<Gtk::Entry *>(child);
        if (editor) break;
    }
    if (editor) {
        editor->signal_changed().connect([editor] {
            if (!editor->has_css_class("error")) return;
            editor->remove_css_class("error");
            editor->unset_icon(Gtk::Entry::IconPosition::SECONDARY);
            gtk_accessible_reset_state(GTK_ACCESSIBLE(editor->gobj()), GTK_ACCESSIBLE_STATE_INVALID);
            gtk_accessible_reset_property(GTK_ACCESSIBLE(editor->gobj()), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
        });
    }
    entry.set_evaluator_function([this, editor](Glib::ustring const &text) {
        using Util::ExpressionEvaluator;
        auto const unit = _tracker->getActiveUnit();
        auto const size = ExpressionEvaluator::evaluateInput(text.raw(), *unit, ExpressionEvaluator::Syntax::Extended);
        auto const &adjustment = _size_combo->get_entry().get_adjustment();
        double const low = adjustment->get_lower(), high = adjustment->get_upper();
        // A unit conversion can miss an exact endpoint by a few ulps.
        constexpr double tolerance = 4 * std::numeric_limits<double>::epsilon();
        if (size && *size >= low - tolerance * low && *size <= high + tolerance * high) {
            return std::clamp(*size, low, high);
        }
        auto const message = Glib::ustring::compose(
            _("Font size unchanged. Enter a size from %1 to %2 %3. Try 1/8 in or 9 pt + 3 pt."), low, high, unit->abbr);
        if (editor) {
            editor->add_css_class("error");
            editor->set_icon_from_icon_name("dialog-warning-symbolic", Gtk::Entry::IconPosition::SECONDARY);
            editor->set_icon_tooltip_text(message, Gtk::Entry::IconPosition::SECONDARY);
            gtk_accessible_update_state(GTK_ACCESSIBLE(editor->gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                        GTK_ACCESSIBLE_INVALID_TRUE, -1);
            gtk_accessible_update_property(GTK_ACCESSIBLE(editor->gobj()), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                           message.c_str(), -1);
            announce_status(*editor, message);
        }
        throw Util::EvaluatorException("Invalid font size", nullptr);
    });

    // Now do initial values and track future changes
    _updateUnit();
    _unit.action = [this] { _updateUnit(); };
    _max_size.action = [this] { _size_combo->get_entry().set_range(0.001, _max_size); };
    _size_combo->signal_value_changed().connect(sigc::mem_fun(*this, &FontSizeSelector::_sizeChanged));
    _unit_combo->signal_changed().connect(sigc::mem_fun(*this, &FontSizeSelector::_unitChanged));
}

double FontSizeSelector::getSize() const
{
    return _size_combo->get_entry().get_value();
}

void FontSizeSelector::setSize(double size)
{
    _size_combo->get_entry().set_value(size);
}

int FontSizeSelector::getUnit() const
{
    return _unit;
}

void FontSizeSelector::setPopupPosition(Gtk::PositionType pos)
{
    _size_combo->set_popup_position(pos);
}

void FontSizeSelector::_sizeChanged(double size)
{
    // The spin button also emits while _updateUnit converts its display.
    // Forward only edits made in the current unit to the document.
    if (_previous_unit && *_previous_unit == _unit) {
        _signal_size_changed.emit(size, _unit);
    }
}

void FontSizeSelector::_unitChanged()
{
    // Another selector or Preferences may have changed the shared unit.
    if (!_previous_unit || *_previous_unit != _unit) return;
    auto menu_unit = _tracker->getActiveUnit();

    // This nonsense is to get SP_CSS_UNIT_xx value corresponding to unit.
    SPILength temp_size;
    CSSOStringStream temp_size_stream;
    temp_size_stream << 1 << menu_unit->abbr;
    temp_size.read(temp_size_stream.str().c_str());
    Preferences::get()->setInt("/options/font/unitType", temp_size.unit);
}

void FontSizeSelector::_updateUnit()
{
    if (_previous_unit && _unit == *_previous_unit) {
        return;
    }

    auto unit_str = sp_style_get_css_unit_string(_unit);
    _tracker->setActiveUnitByAbbr(unit_str);

    auto tooltip = Glib::ustring::compose(_("Font size (%1). Try 1/8 in or 9 pt + 3 pt."), unit_str);
    _size_combo->set_tooltip_text(tooltip);
    _size_combo->set_menu_options(sp_style_get_default_font_size_list(_unit));

    // Convert size value
    if (_previous_unit) {
        auto px_size = sp_style_css_size_units_to_px(getSize(), *_previous_unit);
        auto new_size = sp_style_css_size_px_to_units(px_size, _unit);
        new_size = sp_style_css_size_round_for_user_display(new_size);
        setSize(new_size);
    }

    _previous_unit = _unit;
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
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8 :

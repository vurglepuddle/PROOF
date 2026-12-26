// SPDX-License-Identifier: GPL-2.0-or-later
/** Choose another tint of an ink, for one gradient stop, one picture, or one fill or stroke. */
#ifndef INKSCAPE_UI_WIDGET_INK_TINT_H
#define INKSCAPE_UI_WIDGET_INK_TINT_H

#include <clocale>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <glib.h>
#include <glibmm/i18n.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/dialog.h>
#include <gtkmm/entry.h>
#include <gtkmm/label.h>
#include <gtkmm/popover.h>
#include <gtkmm/scale.h>

#include "ink-inspector.h"
#include "ui/operation-blocker.h"

namespace Inkscape::UI::Widget {

/// Registration prints on every plate, so it has no tint of its own. A picture can't be assigned a
/// process plate by name either. The assignment refuses these too.
inline bool can_choose_tint(std::optional<SpotInk::Ink> const &ink, bool picture)
{
    if (!ink) return false;
    auto const &name = ink->name;
    if (name == "All" || name == "None" || name == "[Registration]") return false;
    return !picture || (name != "Cyan" && name != "Magenta" && name != "Yellow" && name != "Black");
}

inline bool same_ink(std::optional<SpotInk::Ink> const &a, SpotInk::Ink const &b)
{
    return a && a->name == b.name && a->tint == b.tint && a->alternate.toString(false) == b.alternate.toString(false);
}

/// Goes below the InkInspector. It is hidden until there is a tint to choose.
inline Gtk::Button *make_tint_button(Glib::ustring const &tooltip)
{
    auto button = Gtk::make_managed<Gtk::Button>(_("Tint…"));
    button->set_name("InkTintButton");
    button->set_tooltip_text(tooltip);
    button->set_halign(Gtk::Align::START);
    button->set_focus_on_click(false); // A gradient stop picked for the next swatch stays picked.
    button->set_visible(false);
    return button;
}

/**
 * The tint as a slider and a number. Only Apply calls back, at most once, and nothing is drawn or decoded
 * before that. The panel that opens the dialog owns it, so neither outlives what the callback uses.
 */
class InkTintDialog final : public Gtk::Dialog
{
public:
    /// Assigns the ink at its new tint. Returns why it couldn't, or nothing when it's done.
    using Assign = std::function<Glib::ustring (SpotInk::Ink const &)>;

    /// @param shown It must show an ink. When it shows anything else, the dialog can't apply any more.
    InkTintDialog(InkInspector &shown, Glib::ustring const &note, Assign assign)
        : InkTintDialog(*shown.ink(), note, std::move(assign))
    {
        // The object is only compared, as it may be gone by then.
        _watch = shown.signal_refreshed().connect(
            [this, source = shown.source()](SPObject *now, std::optional<SpotInk::Ink> const &ink) {
                if (now != source || !same_ink(ink, _ink)) expire();
            });
    }

    /// Without an InkInspector to follow, the owner calls expire() when the ink isn't there any more.
    InkTintDialog(SpotInk::Ink const &ink, Glib::ustring const &note, Assign assign)
        : Gtk::Dialog(_("Ink Tint"), true)
        , _ink(ink)
        , _text(percent_text(_ink.tint * 100))
        , _assign(std::move(assign))
    {
        set_name("InkTintDialog");
        set_resizable(false);
        set_hide_on_close();
        auto content = get_content_area();
        content->set_margin(12);
        content->set_spacing(10);
        auto add_text = [content](Gtk::Label &label, Glib::ustring const &text) {
            label.set_text(text); // An ink's name is literal, also with '&' and '<'.
            label.set_xalign(0);
            label.set_wrap();
            label.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            label.set_width_chars(40);
            label.set_max_width_chars(40);
            content->append(label);
        };
        add_text(*Gtk::make_managed<Gtk::Label>(), ink_description(_ink));

        auto title = Gtk::make_managed<Gtk::Label>(_("_Tint:"), true);
        title->set_mnemonic_widget(_value);
        _row.append(*title);
        _slider.set_name("InkTintSlider");
        _slider.set_draw_value(false);
        _slider.set_range(0, 100);
        _slider.set_increments(1, 10);
        _slider.set_round_digits(0); // Dragging gives whole numbers. Any other can be typed.
        _slider.set_hexpand();
        _slider.set_value(_ink.tint * 100);
        gtk_accessible_update_property(GTK_ACCESSIBLE(_slider.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Tint"), -1);
        _row.append(_slider);
        _value.set_name("InkTintValue");
        _value.set_width_chars(8);
        _value.set_max_width_chars(8);
        _value.set_activates_default();
        _value.set_text(_text);
        _row.append(_value);
        _row.append(*Gtk::make_managed<Gtk::Label>("%"));
        content->append(_row);

        add_text(*Gtk::make_managed<Gtk::Label>(), note);
        _message.set_name("InkTintMessage");
        add_text(_message, {});
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_value.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _message.gobj(), nullptr, -1);

        _cancel = add_button(_("_Cancel"), Gtk::ResponseType::CANCEL);
        _cancel->set_name("InkTintCancel");
        _apply = add_button(_("_Apply"), Gtk::ResponseType::APPLY);
        _apply->set_name("InkTintApply");
        set_default_response(Gtk::ResponseType::APPLY);

        _slider.signal_value_changed().connect([this] {
            if (_sync.pending()) return;
            auto scoped(_sync.block());
            _value.set_text(percent_text(_slider.get_value()));
            check();
        });
        _value.signal_changed().connect([this] {
            if (_sync.pending()) return;
            auto scoped(_sync.block());
            if (auto const number = typed()) _slider.set_value(*number / 1e4);
            check();
        });
        signal_response().connect([this](int response) { answer(response); });
    }

    /// Show it over the window of the button that opened it. A panel outside any window has nowhere to.
    void show_over(Gtk::Widget &button)
    {
        auto window = dynamic_cast<Gtk::Window *>(button.get_root());
        if (!window) return;
        set_transient_for(*window);
        // The shared paint switch survives popdown. Release its input grab
        // before presenting the dialog, which has its own assignment callback.
        if (auto popover = dynamic_cast<Gtk::Popover *>(button.get_ancestor(GTK_TYPE_POPOVER))) {
            popover->popdown();
        }
        _value.grab_focus();
        _value.select_region(0, -1);
        present();
    }

    /// Whether Apply can still do something.
    bool waiting() const { return static_cast<bool>(_assign); }

    /// What this was opened for has changed. The dialog stays to say so.
    void expire()
    {
        if (waiting()) refuse(changed());
    }

    static Glib::ustring changed()
    {
        return _("The selection or its ink has changed, so no tint was applied. Cancel and choose Tint… again.");
    }

    /// The editable percentage shows up to four decimal places.
    static std::string percent_text(double percent)
    {
        char buffer[32];
        g_snprintf(buffer, sizeof buffer, "%.4f", percent);
        std::string text = buffer;
        text.erase(text.find_last_not_of('0') + 1);
        while (!text.empty() && !g_ascii_isdigit(text.back())) text.pop_back(); // The locale's decimal separator.
        return text;
    }

private:
    SpotInk::Ink const _ink;
    std::string const _text; ///< The number as the dialog opened. Untouched, it stands for the exact tint.
    Assign _assign;
    sigc::scoped_connection _watch;
    OperationBlocker _sync;
    Gtk::Box _row{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Scale _slider{Gtk::Orientation::HORIZONTAL};
    Gtk::Entry _value;
    Gtk::Label _message;
    Gtk::Button *_cancel = nullptr;
    Gtk::Button *_apply = nullptr;

    /// The number typed, in ten-thousandths of a percent. It is read digit by digit, because a double
    /// would round 99.9999999999999999 to full-strength ink before that could be refused.
    std::optional<unsigned> typed() const
    {
        auto const text = _value.get_text();
        auto at = text.c_str();
        at += std::strspn(at, " \t\n\v\f\r");
        bool const negative = *at == '-';
        if (negative || *at == '+') ++at;

        bool digits = false;
        unsigned number = 0;
        for (; g_ascii_isdigit(*at); ++at) {
            digits = true;
            number = number * 10 + (*at - '0');
            if (number > 100) return {};
        }
        number *= 10000;
        auto const point = *at == '.' ? "." : std::localeconv()->decimal_point;
        if (g_str_has_prefix(at, point)) {
            at += std::strlen(point);
            for (unsigned place = 1000; g_ascii_isdigit(*at); ++at, place /= 10) {
                digits = true;
                if (!place && *at != '0') return {}; // Only zeros may follow the fourth decimal.
                number += (*at - '0') * place;
            }
        }
        // Zero may have a minus sign.
        if (!digits || number > 100 * 10000 || (negative && number)) return {};

        at += std::strspn(at, " ");
        if (*at == '%') ++at;
        at += std::strspn(at, " ");
        if (*at) return {};
        return number;
    }

    std::optional<double> tint() const
    {
        if (_value.get_text().raw() == _text) return _ink.tint;
        auto const number = typed();
        if (!number) return {};
        return *number / 1e6;
    }

    void check()
    {
        bool const valid = typed().has_value();
        _apply->set_sensitive(valid && waiting());
        _message.set_text(valid ? "" : _("Enter a tint from 0 to 100 with up to four decimal places."));
    }

    void refuse(Glib::ustring const &reason)
    {
        _watch.disconnect();
        _assign = nullptr;
        _apply->set_sensitive(false);
        _row.set_sensitive(false);
        _message.set_text(reason);
        if (get_visible()) _cancel->grab_focus();
    }

    void answer(int response)
    {
        if (response == Gtk::ResponseType::APPLY) {
            auto const chosen = tint();
            if (!waiting() || !chosen) return;
            // From here on the assignment itself changes what the label shows.
            _watch.disconnect();
            auto const assign = std::exchange(_assign, nullptr);
            if (auto const reason = assign({_ink.name, _ink.alternate, *chosen}); !reason.empty()) {
                refuse(reason);
                return;
            }
        }
        _watch.disconnect();
        _assign = nullptr;
        unset_focus(); // The input method detaches while there still is a surface.
        set_visible(false);
    }
};

} // namespace Inkscape::UI::Widget

#endif

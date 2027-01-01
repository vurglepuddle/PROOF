// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_WIDGET_FIELD_INPUT_H
#define INKSCAPE_UI_WIDGET_FIELD_INPUT_H

#include <algorithm>
#include <cmath>
#include <limits>
#include <gtkmm/adjustment.h>

#include "desktop.h"
#include "message-stack.h"
#include "ui/accessible-status.h"
#include "ui/widget/generic/spin-button.h"
#include "util/expression-evaluator.h"
#include "util/units.h"

namespace Inkscape::UI::Widget {

// InkSpinButton treats an exception as a rejected edit. Check the
// adjustment here, before GTK can clamp a malformed edit into the artwork.
inline double parse_measurement(Glib::ustring const &text, InkSpinButton &spin, Util::Unit const &display,
                                SPDesktop *desktop, char const *message)
{
    using Util::ExpressionEvaluator;
    auto const value = ExpressionEvaluator::evaluateInput(text.raw(), display, ExpressionEvaluator::Syntax::Extended);
    if (value) {
        auto const &adjustment = spin.get_adjustment();
        auto const bounded = std::clamp(*value, adjustment->get_lower(), adjustment->get_upper());
        // Tolerate only conversion round-off at the endpoints. In particular,
        // never turn a negative line height into zero.
        if (std::abs(*value - bounded) <= 8 * std::numeric_limits<double>::epsilon() * std::abs(bounded)) {
            return bounded;
        }
    }
    if (desktop && desktop->messageStack()) desktop->messageStack()->flash(WARNING_MESSAGE, message);
    announce_status(spin, message);
    throw Util::EvaluatorException("Invalid measurement", nullptr);
}

inline double parse_rotation(Glib::ustring const &text, InkSpinButton &spin,
                             SPDesktop *desktop, char const *message)
{
    // The unit table uses the degree sign. The evaluator reads letter
    // suffixes, so give both spellings the same angular unit and scale.
    static auto const degrees = [] {
        auto unit = *Util::UnitTable::get().getUnit("°");
        unit.abbr = "deg";
        return unit;
    }();
    auto input = text;
    if (input.bytes() <= 256) {
        for (auto pos = input.find("°"); pos != input.npos; pos = input.find("°", pos + 3)) {
            input.replace(pos, 1, "deg");
        }
    }
    return parse_measurement(input, spin, degrees, desktop, message);
}

} // namespace Inkscape::UI::Widget

#endif

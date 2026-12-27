// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_WIDGET_STROKE_UNIT_WATCH_H
#define INKSCAPE_UI_WIDGET_STROKE_UNIT_WATCH_H

#include <sigc++/scoped_connection.h>
#include "desktop.h"
#include "object/sp-namedview.h"
#include "object/weakptr.h"
#include "util/display-units.h"

namespace Inkscape::UI::Widget {

// Compact stroke controls can survive a document change on the same desktop.
// A temporarily hidden attributes panel can also return to the same drawing.
class StrokeUnitWatch
{
public:
    void bind(SPDesktop *desktop, auto apply)
    {
        _document.disconnect();
        _ruler.disconnect();
        _pref.reset();
        if (!desktop) return;

        auto follow = [this, apply](SPDesktop *desk, SPDocument *) {
            auto view = desk->getNamedView();
            if (_local && _view.get() == view) {
                apply(_unit);
                return;
            }
            _view = view;
            _local = false;
            _unit = nullptr;
            auto refresh = [this, apply] {
                if (!_view) return;
                auto unit = Util::DisplayUnits::stroke(_view->getDisplayUnit());
                if (_unit == unit) return; // Guide and grid changes must leave pending edits alone.
                _unit = unit;
                apply(unit);
            };
            _ruler = view->connectModified([refresh](auto, unsigned) { refresh(); });
            _pref = Preferences::get()->createObserver(Util::DisplayUnits::STROKE, refresh);
            refresh();
        };
        _document = desktop->connectDocumentReplaced(follow);
        follow(desktop, desktop->getDocument());
    }

    void choose(Util::Unit const *unit)
    {
        _ruler.disconnect();
        _pref.reset();
        _local = true;
        _unit = unit;
    }

private:
    sigc::scoped_connection _document, _ruler;
    PrefObserver _pref;
    SPWeakPtr<SPNamedView> _view;
    Util::Unit const *_unit = nullptr;
    bool _local = false;
};

} // namespace Inkscape::UI::Widget

#endif // INKSCAPE_UI_WIDGET_STROKE_UNIT_WATCH_H

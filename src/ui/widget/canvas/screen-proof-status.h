// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_WIDGET_CANVAS_SCREEN_PROOF_STATUS_H
#define INKSCAPE_UI_WIDGET_CANVAS_SCREEN_PROOF_STATUS_H

#include <utility>
#include <glibmm/i18n.h>

#include "colors/cms/screen-proof.h"
#include "message-stack.h"

namespace Inkscape::UI::Widget {

/// Main-thread state local to one desktop. Ignore irrelevant preference
/// notifications, including the display toggle in another window.
class ScreenProofStatus
{
    using Proof = Colors::CMS::ScreenProof;
public:
    void invalidate() { _dirty = true; }

    // Off and on may both arrive before the next redraw. A new activation
    // must read the file again even if its name has stayed the same.
    void note_disabled() { if (_managed) _restart = true; }

    Proof::Snapshot refresh(bool managed, MessageStack &messages)
    {
        auto const restart = std::exchange(_restart, false);
        if (!restart && !_dirty && managed == _managed) return _snapshot;
        _dirty = false;
        _managed = managed;
        auto next = Proof::request(managed);
        if (!restart && next == _choice) return _snapshot;
        _choice = std::move(next);
        _snapshot = Proof::create(_choice);
        if (_warning) messages.cancel(std::exchange(_warning, 0));
        if (_choice.requested() && !_snapshot) {
            _warning = messages.flash(WARNING_MESSAGE,
                _("<b>Color preview unavailable.</b> Check your profiles in Preferences under Color management."));
        }
        return _snapshot;
    }

private:
    Proof::Request _choice;
    Proof::Snapshot _snapshot;
    MessageId _warning = 0;
    bool _managed = false;
    bool _restart = false;
    bool _dirty = false;
};

} // namespace Inkscape::UI::Widget

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
/** Read-only spot ink information shared by the image and gradient panels. */
#ifndef INKSCAPE_UI_WIDGET_INK_INSPECTOR_H
#define INKSCAPE_UI_WIDGET_INK_INSPECTOR_H

#include <optional>
#include <string>
#include <string_view>
#include <glibmm/main.h>
#include <glibmm/i18n.h>
#include <gtkmm/label.h>

#include "display/cairo-utils.h"
#include "display/retained-samples.h"
#include "object/sp-image.h"
#include "object/sp-stop.h"
#include "spot-ink.h"
#include "xml/helper-observer.h"

namespace Inkscape::UI::Widget {

// Use the same binding, sample dimensions and decoding checks as export. A
// replacement picture or an unavailable link cannot inherit an old ink label.
inline std::optional<SpotInk::Ink> picture_ink(SPImage const *image)
{
    if (!image || image->missing || !image->pixbuf || !image->getAttribute("proof:ink")) return {};
    // The canvas has already checked the binding and decoded the TIFF. Do not
    // allocate and decode a second copy of a large picture to show its name.
    if (image->hasVerifiedInk()) return SpotInk::read(image->getRepr());
    // During an edit the display update may still be queued. Check the current
    // attributes against the displayed bytes before showing anything.
    if (!(image->uflags & SP_IMAGE_HREF_MODIFIED_FLAG)) return {};
    gsize size = 0;
    std::string mime;
    auto const *data = image->pixbuf->getMimeData(size, mime);
    if (!data) return {};
    auto const kept = RetainedSamples::read(*image->getRepr(), {reinterpret_cast<char const *>(data), size},
                                           image->pixbuf->width(), image->pixbuf->height());
    return kept.state == RetainedSamples::State::Valid ? kept.ink : std::nullopt;
}

inline std::optional<SpotInk::Ink> stop_ink(SPStop const *stop)
{
    // The renderer also ignores obsolete metadata on a recoloured stop.
    return stop ? SpotInk::read(stop->getRepr()) : std::nullopt;
}

inline Glib::ustring ink_description(SpotInk::Ink const &ink)
{
    // Show the actual tint, including full strength. Opacity is independent.
    auto const tint = Glib::ustring::format(ink.tint * 100, "%");
    if (ink.name == "All") return Glib::ustring::compose(_("Registration · %1 tint"), tint);
    // TRANSLATORS: %1 is the name of a printing ink. %2 is its tint as a percentage.
    return Glib::ustring::compose(_("Spot ink %1 · %2 tint"), ink.name, tint);
}

class InkInspector final : public Gtk::Label
{
public:
    InkInspector()
    {
        set_visible(false);
        set_xalign(0);
        set_selectable(true);
        set_wrap(true);
        set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        set_max_width_chars(28);
        // An ink can be renamed without changing the PNG. Revalidate the source
        // after a batch of metadata changes, including undo and XML edits.
        _changes.signal_changed().connect([this](auto change, char const *key) {
            if (change != XML::SignalObserver::Attribute || !key) return;
            auto const name = std::string_view(key);
            if (name != "proof:ink" && name != "proof:ink-tint" && name != "proof:ink-alternate" &&
                name != "proof:samples" && name != "proof:samples-for") return;
            if (!_idle.connected()) {
                _idle = Glib::signal_idle().connect([this] {
                    refresh();
                    return false;
                });
            }
        });
    }

    void set_source(SPObject *source)
    {
        if (source != _source) {
            _changes.set(source);
            _source = source;
            _release = source ? source->connectRelease([this](SPObject*) { set_source(nullptr); })
                              : sigc::connection{};
        }
        _idle.disconnect();
        refresh();
    }

    bool pending() const { return _idle.connected(); }

private:
    SPObject *_source = nullptr;
    XML::SignalObserver _changes;
    sigc::scoped_connection _release;
    sigc::scoped_connection _idle;

    void refresh()
    {
        if (!_source || !_source->getRepr()) return set_ink({});
        if (auto *image = cast<SPImage>(_source)) return set_ink(picture_ink(image));
        set_ink(stop_ink(cast<SPStop>(_source)));
    }

    void set_ink(std::optional<SpotInk::Ink> const &ink)
    {
        // Ink names are user data, including literal '&' and '<' characters.
        auto const text = ink ? ink_description(*ink) : Glib::ustring{};
        if (text.raw() != get_text().raw()) set_text(text);
        set_visible(ink.has_value());
    }
};

} // namespace Inkscape::UI::Widget

#endif

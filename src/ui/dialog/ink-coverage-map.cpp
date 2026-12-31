// SPDX-License-Identifier: GPL-2.0-or-later
#include "ink-coverage-map.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <glibmm/i18n.h>
#include <gtk/gtk.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include "display/ink/plate-renderer.h"

namespace Inkscape::UI::Dialog {

InkCoverageMap::InkCoverageMap()
{
    set_name("CoverageMap");
    set_content_height(208);
    set_hexpand();
    set_vexpand();
    set_focusable();
    gtk_accessible_update_property(GTK_ACCESSIBLE(gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Page ink map"), -1);
    set_draw_func(sigc::mem_fun(*this, &InkCoverageMap::draw));
    property_has_focus().signal_changed().connect([this] { queue_draw(); });
    auto click = Gtk::GestureClick::create();
    click->set_button(1);
    click->signal_pressed().connect([this](int presses, double px, double py) {
        if (!_preview || get_width() < 24 || get_height() < 24) return;
        auto const box = frame(get_width(), get_height());
        px -= box.x;
        py -= box.y;
        if (px < 0 || px >= box.width || py < 0 || py >= box.height) return;
        grab_focus();
        pick(static_cast<int>(px * _width / box.width), static_cast<int>(py * _height / box.height));
        if (presses == 2) signal_locate.emit(_x, _y);
    });
    add_controller(click);
    auto keys = Gtk::EventControllerKey::create();
    keys->signal_key_pressed().connect(sigc::mem_fun(*this, &InkCoverageMap::key), false);
    add_controller(keys);
}

void InkCoverageMap::clear()
{
    _image.reset();
    _preview.reset();
    _layer = 0;
    _process_colors = false;
    queue_draw();
}

void InkCoverageMap::set_page(std::shared_ptr<Ink::PlatePreview const> preview, int width, int height)
{
    clear();
    if (!preview || !preview->width || !preview->height || width <= 0 || height <= 0) return;
    _preview = std::move(preview);
    _width = width;
    _height = height;
    home();
}

void InkCoverageMap::set_layer(unsigned layer, bool process_colors)
{
    if (!_preview || _preview->flags.empty() || layer >= _preview->density.size() / _preview->flags.size()) return;
    _layer = layer;
    _process_colors = process_colors && !layer && _preview->process_rgb.size() == _preview->flags.size();
    _image.reset();
    pick(_x, _y); // Hold the point fixed when comparing plates.
}

void InkCoverageMap::home()
{
    if (!_preview) return;
    if (_preview->peaks.empty()) return pick(0, 0);
    auto const &peak = _preview->peaks[_layer];
    pick(peak.x, peak.y);
}

void InkCoverageMap::pick(int x, int y)
{
    _x = std::clamp(x, 0, _width - 1);
    _y = std::clamp(y, 0, _height - 1);
    queue_draw();
    signal_sample.emit(_x, _y);
}

bool InkCoverageMap::key(guint keyval, guint, Gdk::ModifierType mods)
{
    if (!_preview || bool(mods & (Gdk::ModifierType::CONTROL_MASK | Gdk::ModifierType::ALT_MASK))) return false;
    auto const step = bool(mods & Gdk::ModifierType::SHIFT_MASK) ? 10 : 1;
    switch (keyval) {
        case GDK_KEY_Left: pick(_x - step, _y); break;
        case GDK_KEY_Right: pick(_x + step, _y); break;
        case GDK_KEY_Up: pick(_x, _y - step); break;
        case GDK_KEY_Down: pick(_x, _y + step); break;
        case GDK_KEY_Home: home(); break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: signal_locate.emit(_x, _y); break;
        default: return false;
    }
    return true;
}

InkCoverageMap::Frame InkCoverageMap::frame(int width, int height) const
{
    // Leave enough room for the outlined cursor, even at a page corner.
    auto const scale = std::min((width - 22.) / _width, (height - 22.) / _height);
    auto const w = std::max(1, static_cast<int>(std::round(scale * _width)));
    auto const h = std::max(1, static_cast<int>(std::round(scale * _height)));
    return {(width - w) / 2, (height - h) / 2, w, h};
}

void InkCoverageMap::image(int width, int height)
{
    if (_image && _image->get_width() == width && _image->get_height() == height) return;
    _image = Cairo::ImageSurface::create(Cairo::Surface::Format::RGB24, width, height);
    auto const &map = *_preview;
    auto const plane = map.density.data() + _layer * map.flags.size();
    // Take the darkest value and preserve both warnings when the widget
    // is smaller than the preview. Ordinary image filtering loses thin marks.
    for (int y = 0; y < height; ++y) {
        auto line = reinterpret_cast<std::uint32_t *>(_image->get_data() + y * _image->get_stride());
        auto const y0 = y * map.height / height;
        auto const y1 = std::max(y0 + 1, (y + 1) * map.height / height);
        for (int x = 0; x < width; ++x) {
            auto const x0 = x * map.width / width;
            auto const x1 = std::max(x0 + 1, (x + 1) * map.width / width);
            std::uint8_t tint = 0, flags = 0;
            for (auto j = y0; j < y1; ++j) {
                for (auto i = x0; i < x1; ++i) {
                    auto const cell = j * map.width + i;
                    tint = std::max(tint, plane[cell]);
                    flags |= map.flags[cell];
                }
            }
            bool const unknown = flags & Ink::PlatePreview::Unassessed;
            bool const high = !_layer && !_process_colors && (flags & Ink::PlatePreview::OverLimit);
            if (unknown && high) {
                line[x] = ((x / 3 + y / 3) % 2) ? 0xff113d : 0xffcc00;
            } else if (unknown) {
                line[x] = ((x + y) % 8 < 2 || (x + height - y) % 8 < 2) ? 0x402400 : 0xffcc00;
            } else if (high) {
                line[x] = (x + height - y) % 7 < 2 ? 0x50001b : 0xff1740;
            } else if (_process_colors) {
                // Sample one cell. The density view retains all limit flags.
                auto const mid = ((y0 + y1) / 2) * map.width + (x0 + x1) / 2;
                line[x] = map.process_rgb[mid];
            } else {
                line[x] = (255u - tint) * 0x010101;
            }
        }
    }
    _image->mark_dirty();
}

void InkCoverageMap::draw(Cairo::RefPtr<Cairo::Context> const &cr, int width, int height)
{
    if (!_preview || width < 24 || height < 24) return;
    auto const box = frame(width, height);
    image(box.width, box.height);
    auto const pixel = 1. / get_scale_factor();
    cr->save();
    cr->set_source_rgb(.25, .27, .30);
    cr->paint();
    cr->set_source(_image, box.x, box.y);
    cairo_pattern_set_filter(cairo_get_source(cr->cobj()), CAIRO_FILTER_NEAREST);
    cr->paint();
    // A cyan device-pixel stroke with dark outlines stays visible on both
    // paper and solid ink. The outside frame indicates keyboard focus.
    if (has_focus()) cr->rectangle(1.5 * pixel, 1.5 * pixel, width - 3 * pixel, height - 3 * pixel);
    auto centre = [pixel](int i, double length, int samples) {
        return (std::floor((i + .5) * length / samples / pixel) + .5) * pixel;
    };
    auto const cx = box.x + centre(_x, box.width, _width);
    auto const cy = box.y + centre(_y, box.height, _height);
    cr->rectangle(cx - 8, cy - 8, 16, 16);
    cr->set_line_width(3 * pixel);
    cr->set_source_rgb(0, .04, .08);
    cr->stroke_preserve();
    cr->set_line_width(pixel);
    cr->set_source_rgb(0, 1, 1);
    cr->stroke();
    cr->restore();
}

} // namespace Inkscape::UI::Dialog

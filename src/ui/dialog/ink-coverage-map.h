// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <memory>
#include <gtkmm/drawingarea.h>
#include <sigc++/signal.h>

namespace Inkscape::Ink { struct PlatePreview; }

namespace Inkscape::UI::Dialog {

// A diagnostic density map. Cursor and signals use full-resolution page
// pixels, even when multiple samples share one cell in the overview.
class InkCoverageMap final : public Gtk::DrawingArea
{
public:
    InkCoverageMap();
    void set_page(std::shared_ptr<Ink::PlatePreview const> preview, int width, int height);
    void set_layer(unsigned layer, bool process_colors = false);
    void clear();
    void home();
    sigc::signal<void(int, int)> signal_sample;
    sigc::signal<void(int, int)> signal_locate;

private:
    struct Frame { int x, y, width, height; };
    Frame frame(int width, int height) const;
    void pick(int x, int y);
    bool key(guint keyval, guint, Gdk::ModifierType mods);
    void draw(Cairo::RefPtr<Cairo::Context> const &cr, int width, int height);
    void image(int width, int height);
    std::shared_ptr<Ink::PlatePreview const> _preview;
    Cairo::RefPtr<Cairo::ImageSurface> _image;
    int _x = 0, _y = 0, _width = 0, _height = 0;
    unsigned _layer = 0;
    bool _process_colors = false;
};

} // namespace Inkscape::UI::Dialog

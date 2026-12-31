// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_WIDGET_CREATION_PATTERN_H
#define INKSCAPE_UI_WIDGET_CREATION_PATTERN_H

#include <optional>
#include <cairomm/surface.h>
#include <2geom/affine.h>
#include <2geom/transforms.h>
#include "colors/color.h"
#include "object/sp-pattern.h"
#include "object/weakptr.h"

class SPDesktop;
class SPDocument;
class SPItem;

namespace Inkscape::UI::Widget {

struct PatternSettings
{
    std::optional<Colors::Color> color;
    Glib::ustring label;
    Geom::Affine transform;
    Geom::Point offset;
    bool uniform;
    Geom::Scale gap;
};

// Borrowed only for the duration of the picker signal. A null library
// means the selected resource must belong to the desktop's document.
struct PatternChoice
{
    SPPattern *pattern;
    SPDocument *library;
    PatternSettings settings;
};

class CreationPattern
{
public:
    static std::optional<CreationPattern> capture(SPDocument *doc, PatternChoice const &choice);
    SPPattern *current(SPDocument *doc) const;
    Cairo::RefPtr<Cairo::ImageSurface> preview(SPPattern *root, int size, int scale) const;
    void apply(SPItem *item, bool fill);

private:
    CreationPattern(SPPattern *root, bool stock, PatternSettings settings);
    SPWeakPtr<SPPattern> _source;
    SPWeakPtr<SPPattern> _placed;
    bool _stock;
    PatternSettings _settings;
};

bool set_creation_pattern(SPDesktop *desktop, bool fill, PatternChoice const &choice);

} // namespace Inkscape::UI::Widget

#endif

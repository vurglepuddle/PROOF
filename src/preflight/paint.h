// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_PAINT_H
#define INKSCAPE_PREFLIGHT_PAINT_H

#include <unordered_map>
#include "colors/ink/paint-resolver.h"

class SPGradient;

namespace Inkscape::Preflight {

enum class PaintModel { None, RGB, CMYK, Spot, Lab, Gray, Mixed, Unknown };

/// Source paint, independent of how a destination converts it. Positive
/// evidence survives a partly unreadable ramp. Only flat process paint can
/// be identified as white.
struct PaintInspection {
    PaintModel model = PaintModel::Unknown;
    bool has_rgb = false;
    bool has_spot = false;
    bool incomplete = true;
    bool white = false;
};

/// One main-thread pass over an up-to-date document. The caller chooses
/// actual paint operations and supplies the style of the referring instance
/// for context-fill and context-stroke.
class PaintInspector {
public:
    explicit PaintInspector(SPDocument &doc) : _resolver(doc) {}
    Ink::InkTable const &inks() const { return *_resolver.context().inks; }
    PaintInspection inspect(SPObject const &carrier, SPStyle const &style, bool stroke,
                            SPStyle const *context = nullptr);

private:
    PaintInspection gradient(SPGradient const &gradient);
    Ink::PaintResolver _resolver;
    std::unordered_map<SPGradient const *, PaintInspection> _gradients;
};

} // namespace Inkscape::Preflight
#endif

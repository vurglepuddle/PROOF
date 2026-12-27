// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_PAINT_H
#define INKSCAPE_PREFLIGHT_PAINT_H

#include <unordered_map>
#include <vector>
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
    /// Unique named plates in this inspector's table, in exact name order.
    /// Preserve positive evidence on an incomplete ramp. No registration.
    std::vector<Ink::InkId> spot_inks;
    bool spot_inks_truncated = false;
    /// Largest explicit CMYK recipe in this paint, its stops or its mesh corners (0–400%).
    /// Measured before opacity, interpolation or destination conversion.
    double max_process_cmyk_percent = 0;
};

/// One main-thread pass over an up-to-date document. The caller chooses
/// actual paint operations and supplies the style of the referring instance
/// for context-fill and context-stroke.
class PaintInspector {
public:
    explicit PaintInspector(SPDocument &doc, bool check_mesh_cmyk = false)
        : _resolver(doc), _check_mesh_cmyk(check_mesh_cmyk) {}
    Ink::InkTable const &inks() const { return *_resolver.context().inks; }
    PaintInspection inspect(SPObject const &carrier, SPStyle const &style, bool stroke,
                            SPStyle const *context = nullptr);

private:
    PaintInspection source_paint(SPObject const &carrier, SPStyle const &style, bool stroke);
    PaintInspection gradient(SPGradient const &gradient, SPGradient const &source);
    Ink::PaintResolver _resolver;
    bool const _check_mesh_cmyk;
    std::unordered_map<SPGradient const *, PaintInspection> _gradients, _collapsed;
};

} // namespace Inkscape::Preflight
#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include <2geom/pathvector.h>
#include <cairo.h>
#include "display/ink/ink-compositor.h"
#include "display/raster-pixels.h"

class SPDocument;

namespace Inkscape::Ink {

struct PlatePen {
    double width, miter_limit, dash_offset;
    std::vector<double> dashes;
    cairo_line_cap_t cap;
    cairo_line_join_t join;
};

struct PlatePath {
    std::shared_ptr<Geom::PathVector const> path;
    Geom::Affine to_document;
    bool evenodd = false;
    std::optional<PlatePen> pen;

    void append(cairo_t *cr) const;
};

struct PlatePaint {
    PlatePath shape;
    Paint ink;
    bool overprint;
    unsigned mode;
    Geom::OptRect bounds; // conservative document bounds, absent disables tile culling
    std::optional<Geom::Affine> to_gradient; // per use, even for a shared gradient
    std::vector<double> jumps; // distinct hard-stop offsets, in increasing order
};

struct PlatePicture {
    PlatePath shape;
    Geom::OptRect bounds;
    Geom::Affine pixels_to_document;
    std::shared_ptr<RasterPixels const> pixels;
    std::optional<SpotComponent> spot;
    bool nearest;
};

struct EndGroup {};
struct BeginClip { PlatePath outline; };
struct EndClip {};
struct UnknownArea { Geom::OptRect bounds; };
using PlateOp = std::variant<PlatePaint, PlatePicture, GroupSpec, EndGroup, BeginClip, EndClip, UnknownArea>;

// Capture only on the main thread. The resulting operations own their geometry
// and paint. The spot order here also determines the names of the output planes.
struct PlateScene {
    Geom::Rect area;
    std::vector<PlateOp> ops;
    std::vector<InkId> spots;
    std::vector<std::string> names;

    static PlateScene capture(SPDocument &document, unsigned page);
};

/// Estimates for opaque Classic axial fills before overlap, at eight bits per ink.
/// Only channels with a nonconstant source tint are listed.
struct GradientSteps {
    struct Channel {
        std::size_t bands = 0;
        double widest_mm = 0;
        double position = 0; ///< Center of the first widest band, from 0 to 1.
    };
    std::string id;
    double length_mm = 0;
    std::size_t stops = 0;
    std::array<Channel, FirstSpot> channels{};
};

struct GradientReport {
    std::vector<GradientSteps> fills;
    bool more = false;
};

GradientReport gradient_steps(PlateScene const &scene, std::function<void()> const &checkpoint = {});

} // namespace Inkscape::Ink

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UNITE_GEOMETRY_H
#define INKSCAPE_UNITE_GEOMETRY_H
#include "path-unite.h"
#include <2geom/pathvector.h>
#include <optional>
#include <vector>

namespace Inkscape::Unite {
using Clock = std::chrono::steady_clock;
inline double ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
struct Ellipse { Geom::Point centre, radii; };
struct Leaf {
    std::string name;
    Geom::PathVector paths;
    Geom::Affine page;
    bool evenodd;
    std::optional<Ellipse> ellipse;
    std::string nodes; // a mark a node and the first again, for each path. Or empty.
    double rounding = 0; // estimated page-pixel radius of one written point
    bool rectangle = false;
};
// One outline with its holes.
struct Piece { std::string data, nodes; };
struct Plan {
    PathCommand command = PathCommand::Unite;
    std::vector<Leaf> leaves; // back to front
    // Several when shapes stay apart or meet only at a point.
    std::vector<Piece> pieces;
    // Worked out reliably, and nothing is left.
    bool empty = false;
    std::string reason;
    size_t source = 0;
    // The shape whose paint, place and coordinates the result has.
    size_t owner() const { return command == PathCommand::MinusFront ? 0 : leaves.size() - 1; }
    void older(size_t index, std::string why) {
        if (reason.empty()) {
            source = index;
            reason = std::move(why);
        }
    }
};
void exact(Plan &, UniteReport &, Clock::time_point until, bool account_for_rounding);
bool older(Plan &);
// The last piece carries on the name of the shape that gives the paint. For Union and
// Exclusion that is the piece that holds the front shape's edge, so another Union finds
// the same one again. For the others it is the largest.
void named_last(Plan &);
}
#endif

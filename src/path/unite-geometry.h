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
    // For the commands that keep several paints.
    Geom::PathVector lines; // Open, without a fill. They divide but cover nothing.
    bool filled = true, see_through = false;
    size_t paint = 0; // The first leaf that prints alike, or this one.
};
// One outline with its holes, in the coordinates of the leaf whose paint it takes.
struct Piece {
    std::string data, nodes;
    size_t leaf = 0;
    bool stroked = true;
};
struct Plan {
    PathCommand command = PathCommand::Unite;
    std::vector<Leaf> leaves; // back to front
    // Several when shapes stay apart or meet only at a point.
    std::vector<Piece> pieces;
    // Worked out reliably, and nothing is left.
    bool empty = false;
    std::string reason;
    size_t source = 0;
    bool several() const { return command >= PathCommand::Divide; }
    // The shape whose paint, place and coordinates the result has. With several paints, its place.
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
/// Combine two clip regions with their own fill rules. A successful result
/// uses nonzero winding and may be empty. Failure leaves the caller its fallback.
enum class ClipOp { Union, Intersection };
std::optional<Geom::PathVector> clip_boolean(Geom::PathVector const &a, bool evenodd_a,
                                             Geom::PathVector const &b, bool evenodd_b, ClipOp op);
// The last piece carries on the name of the shape that gives the paint. For Union and
// Exclusion that is the piece that holds the front shape's edge, so another Union finds
// the same one again. For the others it is the largest. With several paints, the pieces
// of each shape come together, from the back, and each shape has such a last one.
void named_last(Plan &);
}
#endif

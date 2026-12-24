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
    std::vector<Leaf> leaves;
    // Several when shapes stay apart or meet only at a point.
    std::vector<Piece> pieces;
    std::string reason;
    size_t source = 0;
    void older(size_t index, std::string why) {
        if (reason.empty()) {
            source = index;
            reason = std::move(why);
        }
    }
};
void exact(Plan &, UniteReport &, Clock::time_point until, bool account_for_rounding);
bool older(Plan &);
// Put the piece that holds the front shape last. It carries on that shape's
// name, and stays in front, so another Union finds the same one again.
void front_last(Plan &);
}
#endif

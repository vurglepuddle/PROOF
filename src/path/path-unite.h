// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PATH_UNITE_H
#define INKSCAPE_PATH_UNITE_H
#include <chrono>
#include <string>

namespace Inkscape {
class ObjectSet;

// Union, Difference (what is in front is cut out of the shape at the back), Intersection (what
// all the shapes share), Exclusion (what an odd number of them covers) and Minus Back (what is
// behind is cut out of the shape in front). From Divide on, the result is one path for each area
// that looks alike, each with the paint of the shape it came from: Divide (every area, strokes
// too), Trim (what is hidden goes, and strokes), Merge (Trim, and equal neighbours join) and Crop
// (what lies inside the shape in front). Menu and app.path-* only. ObjectSet::pathUnion, pathDiff, pathIntersect and pathSymDiff remain the tools' API.
enum class PathCommand { Unite, MinusFront, Intersect, Exclude, MinusBack, Divide, Trim, Merge, Crop };
struct UniteReport {
    bool changed = false, legacy = false;
    std::string message, detail;
    double epsilon = 0, writing = 0;
    double snapshot_ms = 0, map_ms = 0, extract_ms = 0, verify_ms = 0, commit_ms = 0;
};
UniteReport combine_paths(ObjectSet &, PathCommand, std::chrono::milliseconds deadline = std::chrono::seconds(4),
                          bool account_for_rounding = true);
inline UniteReport unite_paths(ObjectSet &set, std::chrono::milliseconds deadline = std::chrono::seconds(4),
                               bool account_for_rounding = true)
{
    return combine_paths(set, PathCommand::Unite, deadline, account_for_rounding);
}
}
#endif

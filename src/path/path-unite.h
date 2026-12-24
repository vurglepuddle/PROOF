// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PATH_UNITE_H
#define INKSCAPE_PATH_UNITE_H
#include <chrono>
#include <string>

namespace Inkscape {
class ObjectSet;

// Menu and app.path-union only. ObjectSet::pathUnion remains the tools' API.
struct UniteReport {
    bool changed = false, legacy = false;
    std::string message, detail;
    double epsilon = 0, writing = 0;
    double snapshot_ms = 0, map_ms = 0, extract_ms = 0, verify_ms = 0, commit_ms = 0;
};
UniteReport unite_paths(ObjectSet &, std::chrono::milliseconds deadline = std::chrono::seconds(4),
                        bool account_for_rounding = true);
}
#endif

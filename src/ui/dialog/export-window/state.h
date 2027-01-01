// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXPORT_WINDOW_STATE_H
#define INKSCAPE_EXPORT_WINDOW_STATE_H

#include "../export-file.h"
#include <map>
#include <set>
#include <string_view>
#include <cairomm/surface.h>

namespace Inkscape::UI::Dialog::ExportPlanning {

std::string export_directory(std::string const &path, char const *base);
Size hinted_size(double dpi, double base_dpi);
// Exact entries are reparsed when a row is restored or another field changes.
std::string size_text(double value);
Size read_size(SizeKind kind, std::string const &text);

struct Tile {
    Candidate item;
    bool checked = true;
    bool missing = false;
    // No filter shows the whole drawing. An empty filter shows no objects.
    std::optional<std::vector<std::string>> objects = std::nullopt;
};

class ExportTileModel {
public:
    void replace(Mode mode, std::vector<Tile> tiles);
    void toggle(std::size_t position, bool range);
    void all(bool on);
    void filter(bool only, std::vector<Candidate> const &selection, Geom::Point page_origin);
    std::size_t count() const;
    Input input(bool each, bool only, std::vector<Candidate> const &selection) const;
    Mode mode() const { return _mode; }
    auto const &tiles() const { return _tiles; }

private:
    Mode _mode = Mode::Pages;
    std::vector<Tile> _tiles;
    std::map<Mode, std::map<std::string, bool>> _saved;
    std::optional<std::size_t> _anchor;
};

// No drawing or widget lifetime is tied to a selection bit.
using Surface = Cairo::RefPtr<Cairo::ImageSurface>;
class ExportThumbnails {
public:
    using Render = std::function<Surface(Tile const &)>;
    Surface get(Tile const &tile, Render const &render);
    void invalidate(Geom::Rect const &area);
    void clear() { _cache.clear(); }
    bool needs(Tile const &tile) const;
private:
    struct Entry {
        Geom::Rect area;
        std::optional<std::vector<std::string>> objects;
        Surface surface;
    };
    std::map<std::string, Entry> _cache;
};

using Options = std::map<std::string, std::string>;
struct Recipe {
    Row row;
    std::string id;
    Options options;
    Row planned_row() const;
};
Options read_options(Extension::Output &ext);
void apply_options(Extension::Output &ext, Options const &options);
std::string encode_rows(std::vector<Recipe> const &rows);
std::vector<Recipe> decode_rows(std::string const &data);

class ExportRun {
public:
    using Progress = std::function<bool(float)>;
    using Write = std::function<Result(PlannedFile const &, Progress const &)>;
    explicit ExportRun(Plan plan);
    Plan plan;
    std::vector<Result> results;
    std::vector<std::size_t> pending;
    std::size_t position = 0;

    bool next(Write const &write, Progress const &progress);
    void cancel() { _cancelled = true; }
    bool cancelled() const { return _cancelled; }
    void retry();
    bool active() const { return !_cancelled && position < pending.size(); }
    // Native filename of a single completed, standalone PDF. Use the writer
    // and effective text mode of the frozen row, before settings are restored.
    std::string viewable_pdf(std::string_view writer, std::string_view text_mode) const;
private:
    bool _cancelled = false;
};

// Row-major focus order, including the last, partially filled row.
enum class Move { Left, Right, Up, Down, Home, End, PageUp, PageDown };
int move_focus(int pos, int count, int columns, int rows, Move move);

} // namespace Inkscape::UI::Dialog::ExportPlanning
#endif

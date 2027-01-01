// SPDX-License-Identifier: GPL-2.0-or-later
#include "state.h"
#include "extension/internal/pdfoutput/page-bleed.h"
#include "extension/output.h"
#include "ui/dialog/pdf-viewer.h"
#include "util/expression-evaluator.h"

#include <2geom/transforms.h>
#include <charconv>
#include <cmath>
#include <glibmm/convert.h>
#include <glibmm/miscutils.h>
#include <iomanip>
#include <numeric>
#include <sstream>

namespace Inkscape::UI::Dialog::ExportPlanning {

std::string export_directory(std::string const &path, char const *base)
{
    if (path.empty()) return {};
    auto file = Glib::filename_from_utf8(path);
    if (Glib::path_is_absolute(file)) return Glib::filename_to_utf8(Glib::canonicalize_filename(file));
    // GLib requires an absolute base, even for an in-memory SVG.
    auto dir = base && g_path_is_absolute(base) ? std::string(base) : Glib::get_home_dir();
    return Glib::filename_to_utf8(Glib::canonicalize_filename(file, dir));
}

Size hinted_size(double dpi, double base_dpi)
{
    // Only offer a preset for exactly its own DPI. A stored 95.999999 may be all that keeps
    // a side just below half a pixel, where 1x would add a pixel when exporting again.
    // The presets themselves store whole numbers, so their hints still match.
    for (auto scale : {.5, 1., 1.5, 2., 3., 4.}) {
        if (dpi == scale * base_dpi) return {SizeKind::Scale, scale};
    }
    return {SizeKind::Dpi, dpi};
}

std::string size_text(double value)
{
    // The shortest round-trip decimal keeps an exact DPI on its side of a half-pixel boundary.
    char buffer[G_ASCII_DTOSTR_BUF_SIZE];
    auto const result = std::to_chars(std::begin(buffer), std::end(buffer), value, std::chars_format::general);
    return result.ec == std::errc{} ? std::string(buffer, result.ptr) : std::string{};
}

Size read_size(SizeKind kind, std::string const &text)
{
    if (kind == SizeKind::Scale) return {kind, 0}; // Presets come from the menu.
    // Raster pixels are counts. Using the document's px unit would accept lengths such as 2 in.
    static auto const px = Util::Unit::create("px");
    static auto const dpi = Util::Unit::create("dpi");
    auto const value = Util::ExpressionEvaluator::evaluateInput(text, kind == SizeKind::Dpi ? *dpi : *px);
    // Keep the full result. The planner checks whole pixels and the output limits for each area.
    return {kind, value.value_or(0)};
}

int move_focus(int pos, int count, int columns, int rows, Move move)
{
    if (count <= 0) return -1;
    switch (move) {
        case Move::Left: --pos; break;
        case Move::Right: ++pos; break;
        case Move::Up: pos -= columns; break;
        case Move::Down: pos += columns; break;
        case Move::Home: pos = 0; break;
        case Move::End: pos = count - 1; break;
        case Move::PageUp: pos -= columns * rows; break;
        case Move::PageDown: pos += columns * rows; break;
    }
    return std::clamp(pos, 0, count - 1);
}

void ExportTileModel::replace(Mode mode, std::vector<Tile> tiles)
{
    for (auto const &tile : _tiles) _saved[_mode][tile.item.id] = tile.checked;
    _anchor.reset();
    _mode = mode;
    _tiles = std::move(tiles);
    auto const &previous = _saved[_mode];
    for (auto &tile : _tiles) {
        if (auto it = previous.find(tile.item.id); it != previous.end()) tile.checked = it->second;
    }
}

void ExportTileModel::toggle(std::size_t position, bool range)
{
    if (position >= _tiles.size()) return;
    auto anchor = range && _anchor ? *_anchor : position;
    bool on = anchor == position ? !_tiles[position].checked : _tiles[anchor].checked;
    for (auto i = std::min(anchor, position); i <= std::max(anchor, position); ++i) {
        _tiles[i].checked = on;
    }
    _anchor = anchor;
}

void ExportTileModel::all(bool on)
{
    _anchor.reset();
    for (auto &tile : _tiles) tile.checked = on;
}

void ExportTileModel::filter(bool only, std::vector<Candidate> const &selection, Geom::Point page_origin)
{
    for (auto &tile : _tiles) {
        auto const &c = tile.item;
        tile.objects.reset();
        if (!only && _mode != Mode::Layers) continue;
        auto &ids = tile.objects.emplace();
        if (_mode == Mode::Layers && only) {
            ids = c.selected_children;
        } else if (_mode == Mode::Layers || _mode == Mode::Selection) {
            // Each tile identifies a candidate, even before it is ticked.
            // The file list combines checked objects when requested.
            ids.push_back(c.id);
        } else {
            auto area = c.area;
            if (_mode == Mode::Pages && !c.id.empty()) area *= Geom::Translate(-page_origin);
            for (auto const &item : selection) {
                if (area.intersects(item.area)) ids.push_back(item.id);
            }
        }
        std::sort(ids.begin(), ids.end());
    }
}

std::size_t ExportTileModel::count() const
{
    return std::count_if(_tiles.begin(), _tiles.end(), [](auto const &tile) { return tile.checked; });
}

Input ExportTileModel::input(bool each, bool only, std::vector<Candidate> const &selection) const
{
    Input input;
    input.mode = _mode;
    input.each = each;
    input.hide = only;
    if (_mode != Mode::Selection) input.selection = selection;
    for (auto const &tile : _tiles) {
        if (!tile.checked) continue;
        switch (_mode) {
            case Mode::Pages: input.pages.push_back(tile.item); break;
            case Mode::Layers: input.layers.push_back(tile.item); break;
            case Mode::Selection: input.selection.push_back(tile.item); break;
            case Mode::Document: input.document = tile.item; break;
            case Mode::Custom: input.custom = tile.item; break;
        }
    }
    return input;
}

bool ExportThumbnails::needs(Tile const &tile) const
{
    auto it = _cache.find(tile.item.id);
    return it == _cache.end() || it->second.area != tile.item.area || it->second.objects != tile.objects;
}

Surface ExportThumbnails::get(Tile const &tile, Render const &render)
{
    if (needs(tile)) _cache[tile.item.id] = {tile.item.area, tile.objects, render(tile)};
    return _cache.at(tile.item.id).surface;
}

void ExportThumbnails::invalidate(Geom::Rect const &area)
{
    std::erase_if(_cache, [&](auto const &entry) { return area.intersects(entry.second.area); });
}

Row Recipe::planned_row() const
{
    auto result = row;
    auto const mode = options.find("textToPath");
    result.format.latex = latex_writer(id) && mode != options.end() && mode->second == "LaTeX";
    return result;
}

Options read_options(Extension::Output &ext)
{
    std::list<std::string> parameters;
    ext.paramListString(parameters);
    Options options;
    for (auto const &pair : parameters) {
        auto cut = pair.find('=');
        if (cut != std::string::npos && cut > 2) options[pair.substr(2, cut - 2)] = pair.substr(cut + 1);
    }
    return options;
}

void apply_options(Extension::Output &ext, Options const &options)
{
    auto old = read_options(ext);
    for (auto const &[key, value] : options) {
        if (old[key] == value) continue;
        try {
            ext.set_param_any(key.c_str(), value);
        } catch (Extension::Extension::param_not_exist const &) {
            // The installed extension no longer exposes this saved setting.
        }
    }
}

// Quoting preserves spaces, equals signs and literal suffixes. The preference
// value is base64 because option text can include newlines.
std::string encode_rows(std::vector<Recipe> const &rows)
{
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(17);
    for (auto const &[row, id, options] : rows) {
        auto const value = std::isfinite(row.size.value) ? row.size.value : 0;
        os << std::quoted(id) << ' ' << int(row.size.kind) << ' ' << value << ' '
           << std::quoted(row.format.suffix) << ' ' << row.format.one_pdf << ' ' << options.size() << ' ';
        for (auto const &[k, v] : options) os << std::quoted(k) << ' ' << std::quoted(v) << ' ';
    }
    auto data = os.str();
    auto encoded = g_base64_encode(reinterpret_cast<guchar const *>(data.data()), data.size());
    std::string result(encoded);
    g_free(encoded);
    return result;
}

std::vector<Recipe> decode_rows(std::string const &data)
{
    if (data.empty()) return {};
    gsize size = 0;
    auto bytes = g_base64_decode(data.c_str(), &size);
    if (!bytes) return {};
    std::istringstream stream(std::string(reinterpret_cast<char const *>(bytes), size));
    g_free(bytes);
    stream.imbue(std::locale::classic());
    std::vector<Recipe> rows;
    Recipe recipe;
    while (stream >> std::quoted(recipe.id)) {
        int kind;
        std::size_t count;
        auto &row = recipe.row;
        std::string number;
        if (!(stream >> kind >> number >> std::quoted(row.format.suffix) >> row.format.one_pdf >> count) ||
            kind < 0 || kind > int(SizeKind::Dpi)) return {};
        row.size.kind = SizeKind(kind);
        // Older rows can contain inf or nan from a pasted value. Keep that row invalid for
        // correction without letting a failed numeric extraction discard every other row.
        char *end = nullptr;
        auto value = g_ascii_strtod(number.c_str(), &end);
        row.size.value = end == number.c_str() + number.size() && std::isfinite(value) ? value : 0;
        recipe.options.clear();
        for (std::size_t i = 0; i < count; ++i) {
            std::string k, v;
            if (!(stream >> std::quoted(k) >> std::quoted(v))) return {};
            recipe.options.emplace(k, v);
        }
        // Older PDF rows keep their original defaults for options added later. Only a row
        // with no saved options inherits the settings used for the last PDF.
        if (count && recipe.id == "org.inkscape.output.pdf.capypdf") {
            recipe.options.emplace("usePageBleed", "true");
            recipe.options.emplace("trimMarks", "false");
            recipe.options.emplace("bleedMarks", "false");
            recipe.options.emplace("trimMarkOffset", "6");
            recipe.options.emplace("trimMarkWeight", "0.25");
            recipe.options.emplace("registrationMarks", "false");
            recipe.options.emplace("preserveHyperlinks", "true");
            recipe.options.emplace("preserveLayers", "true");
            recipe.options.emplace("compressContent", "true");
            recipe.options.emplace("predictRgbImages", "false");
            recipe.options.emplace("monoPng1Bit", "false");
            recipe.options.emplace("keepRetainedGrayIcc", "false");
            recipe.options.emplace("downsampleRgb", "off");
            recipe.options.emplace("downsampleGray", "off");
            recipe.options.emplace("jpegRgb", "off");
            recipe.options.emplace("jpegGray", "off");
            recipe.options.emplace("embedThumbnails", "false");
            recipe.options.emplace("fastWebView", "false");
            recipe.options.emplace("colourBars", "false");
            recipe.options.emplace("pageInformation", "false");
            for (auto side : Extension::Internal::PdfBuilder::PageBleed::KEYS) recipe.options.emplace(side, "0");
        }
        rows.push_back(recipe);
    }
    return rows;
}

ExportRun::ExportRun(Plan p)
    : plan(std::move(p))
    , results(plan.outputs.size(), Result{Outcome::Cancelled, {}, {}})
    , pending(results.size())
{
    std::iota(pending.begin(), pending.end(), 0);
}

bool ExportRun::next(Write const &write, Progress const &progress)
{
    if (!active()) return false;
    auto const i = pending[position];
    auto poll = [&](float value) {
        return !_cancelled && (!progress || progress(value)) && !_cancelled;
    };
    try {
        results[i] = write(plan.outputs[i], poll);
    } catch (std::exception const &e) {
        results[i] = {Outcome::Failed, e.what(), {}};
    } catch (...) {
        results[i] = {Outcome::Failed, _("Unexpected export error."), {}};
    }
    if (results[i].outcome == Outcome::Cancelled) _cancelled = true;
    ++position;
    return active();
}

std::string ExportRun::viewable_pdf(std::string_view writer, std::string_view text_mode) const
{
    if (active() || cancelled() || plan.state != State::Ready || plan.outputs.size() != 1 || results.size() != 1 ||
        writer != "org.inkscape.output.pdf.capypdf" || (text_mode != "embed" && text_mode != "paths")) return {};
    auto const &output = plan.outputs.front();
    auto const &result = results.front();
    if (output.extension != ".pdf" || output.pixels || output.latex_conflict || result.outcome != Outcome::Written ||
        !result.report.written || result.report.has_errors()) return {};
    try {
        auto path = Glib::filename_from_utf8(output.file.filename);
        if (can_view_pdf(path)) return path;
    } catch (Glib::Error const &) {
        // An unrepresentable filename cannot be passed to the system viewer.
    }
    return {};
}

void ExportRun::retry()
{
    pending = summarize(results).failed;
    position = 0;
    _cancelled = false;
    plan.replacements = 0;
    for (auto i : pending) plan.replacements += plan.outputs[i].refresh_conflicts();
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

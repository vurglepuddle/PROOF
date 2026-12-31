// SPDX-License-Identifier: GPL-2.0-or-later
#include "plate-renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include "colors/cms/transform.h"
#include "util/scope_exit.h"
#include "colors/ink/plate-scene.h"
#include "display/stroke-dashes.h"
#include "object/gradient-perceptual.h"

namespace Inkscape::Ink {
namespace {

InkTile failure(RenderStatus status)
{
    InkTile result;
    result.status = status;
    return result;
}

void set_matrix(cairo_t *cr, Geom::Affine const &tr)
{
    cairo_matrix_t matrix{tr[0], tr[1], tr[2], tr[3], tr[4], tr[5]};
    cairo_set_matrix(cr, &matrix);
}

void trace(cairo_t *cr, PlatePath const &path, Geom::Affine const &to_tile)
{
    set_matrix(cr, path.to_document * to_tile);
    cairo_set_fill_rule(cr, path.evenodd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
    path.append(cr);
}

void draw(cairo_t *cr, PlatePath const &path, Geom::Affine const &to_tile)
{
    trace(cr, path, to_tile);
    if (auto const &pen = path.pen) {
        cairo_set_line_width(cr, pen->width);
        cairo_set_miter_limit(cr, pen->miter_limit);
        cairo_set_line_cap(cr, pen->cap);
        cairo_set_line_join(cr, pen->join);
        stroke_with_dashes(cr, pen->dashes, pen->dash_offset, false);
    } else {
        cairo_fill(cr);
    }
}

// The printed side of a hard stop depends on rasterisation. Only assess a
// pixel whose entire footprint lies between the same two jumps. The radial
// circles are nested because the focus lies inside the outer circle.
bool clear_of_jumps(InkGradient const &ramp, std::span<double const> jumps, Geom::Point const &point,
                    Geom::Affine const &matrix, double t)
{
    auto const next = std::ranges::upper_bound(jumps, t);
    auto const &g = ramp.geometry;
    auto const x = Geom::Point(matrix[0], matrix[1]) * .5;
    auto const y = Geom::Point(matrix[2], matrix[3]) * .5;
    auto const extent = [&](Geom::Point const &axis) {
        return std::abs(Geom::dot(x, axis)) + std::abs(Geom::dot(y, axis));
    };
    constexpr double padding = 1e-6; // allow for rounding of the PDF function bounds
    if (!ramp.radial) {
        auto const d = Geom::Point(g[2] - g[0], g[3] - g[1]);
        auto const half = extent(d) / Geom::dot(d, d) + padding;
        return (next == jumps.begin() || t - half > *(next - 1)) &&
               (next == jumps.end() || t + half < *next);
    }

    auto const focus = Geom::Point(g[3], g[4]);
    auto const axis = Geom::Point(g[0], g[1]) - focus;
    if (next != jumps.begin()) {
        // Keep the whole pixel beyond a tangent to the smaller circle.
        double const u = *(next - 1) + padding;
        auto const q = point - focus - axis * u;
        auto const square = Geom::dot(q, q);
        if (!(square - extent(q) > g[2] * u * std::sqrt(square))) return false;
    }
    if (next != jumps.end()) {
        // The larger circle must contain all four transformed corners.
        double const u = *next - padding;
        auto const q = point - focus - axis * u;
        auto const radius = g[2] * u;
        for (auto const &v : {q + x + y, q + x - y, q - x + y, q - x - y}) {
            if (!(radius > 0 && Geom::dot(v, v) < radius * radius)) return false;
        }
    }
    return true;
}

// Intersect a ray from the focus with the expanding circle. The capture
// step requires a zero focal radius and a focus inside the outer circle.
std::optional<double> sample_gradient(InkGradient const &ramp, Geom::Point const &point,
                                      Geom::Affine const &matrix, std::span<double const> jumps,
                                      std::span<InkId const> plates, std::span<double> tints)
{
    auto const &g = ramp.geometry;
    double t;
    if (ramp.radial) {
        auto const focus = Geom::Point(g[3], g[4]);
        auto const d = Geom::Point(g[0], g[1]) - focus;
        auto const q = point - focus;
        auto const a = g[2] * g[2] - Geom::dot(d, d);
        auto const b = Geom::dot(q, d);
        auto const c = Geom::dot(q, q);
        auto const root = std::sqrt(b * b + a * c);
        t = b > 0 ? c / (root + b) : (root - b) / a;
    } else {
        auto const from = Geom::Point(g[0], g[1]);
        auto const d = Geom::Point(g[2], g[3]) - from;
        t = Geom::dot(point - from, d) / Geom::dot(d, d);
    }
    if (!std::isfinite(t) || (!jumps.empty() && !clear_of_jumps(ramp, jumps, point, matrix, t))) return {};
    auto const &stops = ramp.stops;
    // Interpolate up to the first coincident stop and from the last one.
    auto const after = std::ranges::upper_bound(stops, t, {}, &InkGradient::Stop::offset);
    auto const &first = after == stops.begin() ? stops.front() : *(after - 1);
    auto const &last = after == stops.end() ? stops.back() : *after;
    auto const amount = &first == &last ? 0. : PerceptualGradient::blend_at(
        first.midpoint, (t - first.offset) / (last.offset - first.offset));
    for (unsigned i = 0; i < FirstSpot; ++i) {
        tints[i] = std::lerp(first.colour.process[i], last.colour.process[i], amount);
    }
    // At most two different spots contribute. Interpolate straight tints
    // (including a zero on the opposite stop) separately from opacity.
    auto add = [&](InkColour const &colour, double weight) {
        for (auto const &[id, tint] : colour.spots) {
            auto const it = std::ranges::find(plates, id);
            if (it == plates.end()) return false;
            tints[it - plates.begin()] += weight * tint;
        }
        return true;
    };
    if (!add(first.colour, 1 - amount) || !add(last.colour, amount)) return {};
    return std::lerp(first.alpha, last.alpha, amount);
}

// With automatic interpolation a one-to-one, pixel-aligned placement has
// unambiguous centres. Accept quarter turns and reflections on that grid.
bool aligned(Geom::Affine const &matrix)
{
    for (unsigned i = 0; i < 6; ++i) {
        if (!std::isfinite(matrix[i]) || std::abs(matrix[i] - std::round(matrix[i])) > 1e-9) return false;
    }
    auto const a = std::abs(std::round(matrix[0])), b = std::abs(std::round(matrix[1]));
    auto const c = std::abs(std::round(matrix[2])), d = std::abs(std::round(matrix[3]));
    return a + b == 1 && c + d == 1 && a + c == 1;
}

void paint_picture(InkCompositor &canvas, PlatePicture const &picture, Geom::Affine const &to_tile,
                   InkCoverage coverage)
{
    auto const placement = picture.pixels_to_document * to_tile;
    if (!picture.pixels || placement.isSingular() || (!picture.nearest && !aligned(placement))) {
        return canvas.paint_unknown(coverage);
    }
    auto const tile_to_pixels = placement.inverse();
    auto const &pixels = *picture.pixels;
    auto channel = [&](auto const &data, std::size_t i) {
        if (pixels.bits == 8) return data[i] / 255.;
        // Decoded words are native-endian. The byte vector promises no alignment.
        std::uint16_t v;
        std::memcpy(&v, data.data() + 2 * i, sizeof(v));
        return v / 65535.;
    };
    canvas.paint_samples([&](std::size_t x, std::size_t y, std::span<InkId const> plates,
                             std::span<double> tints) -> std::optional<double> {
        auto const point = Geom::Point(x + .5, y + .5) * tile_to_pixels;
        if (!point.isFinite()) return {};
        // Edge pixels may be only partially covered. Shape from Cairo
        // accounts for that fraction, so extend the nearest sample here.
        auto const col = std::size_t(std::clamp(point.x(), 0., pixels.width - 1.));
        auto const row = std::size_t(std::clamp(point.y(), 0., pixels.height - 1.));
        auto const i = row * pixels.width + col;
        if (pixels.model == RasterPixels::Model::CMYK) {
            for (unsigned c = 0; c < FirstSpot; ++c) tints[c] = channel(pixels.colour, 4 * i + c);
        } else {
            auto const ink = 1 - channel(pixels.colour, i);
            if (picture.spot) {
                auto const plate = std::ranges::find(plates, picture.spot->ink);
                if (plate == plates.end()) return {};
                tints[plate - plates.begin()] = ink * picture.spot->tint;
            } else {
                tints[Black] = ink;
            }
        }
        return pixels.alpha.empty() ? 1. : channel(pixels.alpha, i);
    }, coverage);
}

// Reuse one A8 surface per tile. Cairo computes only the shape after clipping.
// Constant opacity, mask values and colourant membership belong to the compositor.
InkTile render_tile(PlateScene const &scene, int width, int height, Geom::Affine const &to_tile,
                    RenderLimits limits, std::function<void()> const &checkpoint)
{
    if (checkpoint) checkpoint();
    auto const stride = cairo_format_stride_for_width(CAIRO_FORMAT_A8, width);
    auto const count = static_cast<std::size_t>(stride) * height;
    if (count >= limits.max_scratch_bytes) return failure(RenderStatus::LimitExceeded);
    limits.max_scratch_bytes -= count;
    InkCompositor canvas(width, height, scene.spots, limits);
    if (canvas.status() != RenderStatus::Complete) return failure(canvas.status());

    std::vector<std::uint8_t> pixels(count);
    InkCoverage coverage{1, pixels, static_cast<std::size_t>(stride)};
    std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(
        cairo_image_surface_create_for_data(pixels.data(), CAIRO_FORMAT_A8, width, height, stride),
        cairo_surface_destroy);
    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> context(cairo_create(surface.get()), cairo_destroy);
    auto cr = context.get();
    unsigned clips = 0;
    auto const tile_area = Geom::Rect(-1, -1, width + 1, height + 1) * to_tile.inverse();

    for (auto const &op : scene.ops) {
        if (checkpoint) checkpoint();
        if (auto group = std::get_if<GroupSpec>(&op)) {
            canvas.push_group(*group);
        } else if (std::holds_alternative<EndGroup>(op)) {
            canvas.pop_group();
        } else if (auto clip = std::get_if<BeginClip>(&op)) {
            cairo_save(cr);
            ++clips;
            trace(cr, clip->outline, to_tile);
            cairo_clip(cr);
        } else if (std::holds_alternative<EndClip>(op)) {
            if (!clips) return failure(RenderStatus::InvalidScene);
            --clips;
            cairo_restore(cr);
        } else {
            auto const *paint = std::get_if<PlatePaint>(&op);
            auto const *picture = std::get_if<PlatePicture>(&op);
            auto const &bounds = paint ? paint->bounds : picture ? picture->bounds : std::get<UnknownArea>(op).bounds;
            if (bounds && bounds->isFinite() && !tile_area.intersects(*bounds)) continue;
            // Clear the entire surface, even outside a clip that has just changed.
            cairo_surface_flush(surface.get());
            std::fill(pixels.begin(), pixels.end(), 0);
            cairo_surface_mark_dirty(surface.get());
            if (paint) {
                draw(cr, paint->shape, to_tile);
            } else if (picture) {
                draw(cr, picture->shape, to_tile);
            } else {
                if (bounds && bounds->isFinite()) {
                    auto affected = *bounds * to_tile;
                    affected.expandBy(1);
                    cairo_identity_matrix(cr);
                    cairo_rectangle(cr, affected.left(), affected.top(), affected.width(), affected.height());
                    cairo_fill(cr);
                } else {
                    cairo_paint(cr);
                }
            }
            cairo_surface_flush(surface.get());
            if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) return failure(RenderStatus::InvalidScene);
            auto const *ink = paint ? std::get_if<InkColour>(&paint->ink.value) : nullptr;
            if (picture) {
                paint_picture(canvas, *picture, to_tile, coverage);
            } else if (ink) {
                canvas.paint(*ink, coverage, paint->ink.alpha, paint->overprint, paint->mode);
            } else if (paint && paint->to_gradient) {
                auto const &ramp = *std::get<std::shared_ptr<InkGradient const>>(paint->ink.value);
                auto const matrix = to_tile.inverse() * *paint->to_gradient;
                canvas.paint_samples([&](std::size_t x, std::size_t y, auto plates, auto tints) {
                    return sample_gradient(ramp, Geom::Point(x + .5, y + .5) * matrix, matrix, paint->jumps,
                                           plates, tints);
                }, coverage, paint->ink.alpha);
            } else {
                canvas.paint_unknown(coverage);
            }
        }
        if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) return failure(RenderStatus::InvalidScene);
        if (canvas.status() == RenderStatus::LimitExceeded || canvas.status() == RenderStatus::InvalidScene) {
            return failure(canvas.status());
        }
    }
    if (clips) return failure(RenderStatus::InvalidScene);
    return std::move(canvas).finish();
}

} // namespace

InkTile render_plates(PlateScene const &scene, double dpi, RenderLimits limits,
                      std::function<void()> const &checkpoint)
{
    if (checkpoint) checkpoint();
    if (!scene.area.isFinite() || !(dpi >= 1 && dpi <= 10000)) return failure(RenderStatus::InvalidScene);
    auto const scale = dpi / 96;
    auto const w = std::ceil(scene.area.width() * scale);
    auto const h = std::ceil(scene.area.height() * scale);
    if (!(w > 0 && h > 0)) return failure(RenderStatus::InvalidScene);
    if (w > 16384 || h > 16384 || scene.spots.size() > limits.max_spots) {
        return failure(RenderStatus::LimitExceeded);
    }
    auto const to_page = Geom::Translate(-scene.area.min()) * Geom::Scale(scale);
    constexpr int side = 256;
    auto const width = static_cast<int>(w), height = static_cast<int>(h);
    if (width <= side && height <= side) return render_tile(scene, width, height, to_page, limits, checkpoint);

    auto const pixels = std::size_t(width) * height;
    auto const bytes_per_pixel = 1 + sizeof(float) * (FirstSpot + scene.spots.size());
    if (pixels > limits.max_scratch_bytes / bytes_per_pixel) return failure(RenderStatus::LimitExceeded);
    limits.max_scratch_bytes -= pixels * bytes_per_pixel;
    InkTile page;
    page.width = width;
    page.height = height;
    page.status = RenderStatus::Complete;
    page.plates = {Cyan, Magenta, Yellow, Black};
    page.plates.insert(page.plates.end(), scene.spots.begin(), scene.spots.end());
    page.data.resize(pixels * page.plates.size());
    page.unknown.resize(pixels);
    for (int y = 0; y < height; y += side) {
        for (int x = 0; x < width; x += side) {
            auto const cols = std::min(side, width - x);
            auto const rows = std::min(side, height - y);
            auto const tile = render_tile(scene, cols, rows, to_page * Geom::Translate(-x, -y), limits, checkpoint);
            if (tile.status == RenderStatus::CompleteWithUnknown) page.status = tile.status;
            else if (tile.status != RenderStatus::Complete) return failure(tile.status);
            for (int row = 0; row < rows; ++row) {
                auto const start = (y + row) * width + x;
                std::copy_n(tile.unknown.data() + row * cols, cols, page.unknown.data() + start);
                for (std::size_t k = 0; k < page.plates.size(); ++k) {
                    std::copy_n(tile.data.data() + (k * rows + row) * cols, cols,
                                page.data.data() + k * pixels + start);
                }
            }
        }
    }
    return page;
}

namespace {

bool process_layout(InkTile const &tile)
{
    if (tile.status != RenderStatus::Complete && tile.status != RenderStatus::CompleteWithUnknown) return false;
    auto const n = tile.unknown.size();
    if (!n || !tile.width || n % tile.width || n / tile.width != tile.height ||
        tile.plates.size() < FirstSpot || tile.data.size() % n || tile.data.size() / n != tile.plates.size()) return false;
    for (InkId id = Cyan; id < FirstSpot; ++id) {
        if (tile.plates[id] != id) return false;
    }
    return true;
}

std::optional<double> total_at(InkTile const &tile, std::size_t index)
{
    // Ignore only the same tiny excursions tolerated when writing a TIFF.
    double amount = 0;
    for (InkId id = Cyan; id < FirstSpot; ++id) {
        auto const channel = tile.data[id * tile.unknown.size() + index];
        if (!(channel >= -1e-4f && channel <= 1 + 1e-4f)) return {};
        amount += std::clamp(channel, 0.f, 1.f);
    }
    // Float round-off in e.g. (.8 + .7) must not put an exact 300%
    // sample above a 300% limit. Keep the precision of a 16-bit component.
    return std::round(amount * 100000) / 1000;
}

} // namespace

std::optional<double> process_percent(InkTile const &tile, std::size_t x, std::size_t y)
{
    if (!process_layout(tile) || x >= tile.width || y >= tile.height) return {};
    auto const index = y * tile.width + x;
    if (tile.unknown[index]) return {};
    return total_at(tile, index);
}

namespace {

std::optional<ProcessCoverage> scan(InkTile const &tile, std::optional<double> percent_limit,
                                    PlatePreview *map, std::function<void()> const &checkpoint)
{
    if (!process_layout(tile) || (percent_limit && !(*percent_limit >= 0 && *percent_limit <= 400))) return {};
    ProcessCoverage result;
    if (percent_limit) result.above_limit = 0;
    auto const size = tile.unknown.size();
    for (std::size_t y = 0; y < tile.height; ++y) {
        if (checkpoint) checkpoint();
        auto const row = map ? (y * map->height / tile.height) * map->width : 0;
        for (std::size_t x = 0; x < tile.width; ++x) {
            auto const i = y * tile.width + x;
            auto const cell = map ? row + x * map->width / tile.width : 0;
            if (tile.unknown[i]) {
                ++result.unknown;
                if (map) map->flags[cell] |= PlatePreview::Unassessed;
                continue;
            }
            auto const percent = total_at(tile, i);
            if (!percent) return {};
            ++result.assessed;
            if (!result.peak || *percent > result.peak->percent) {
                result.peak = ProcessCoverage::Peak{*percent, x, y};
            }
            if (percent_limit && *percent > *percent_limit) {
                ++*result.above_limit;
                if (map) map->flags[cell] |= PlatePreview::OverLimit;
            }
            if (!map) continue;
            if (map->peaks.empty()) map->peaks.resize(1 + tile.plates.size(), {0., x, y});
            auto save = [&](std::size_t layer, double amount, double maximum) {
                auto &value = map->density[layer * map->flags.size() + cell];
                auto const tint = static_cast<std::uint8_t>(std::ceil(amount * 255 / maximum));
                value = std::max(value, tint);
                if (amount > map->peaks[layer].percent) map->peaks[layer] = {amount, x, y};
            };
            save(0, *percent, 400);
            for (std::size_t j = 0; j < tile.plates.size(); ++j) {
                auto const t = tile.data[j * size + i];
                if (!(t >= -1e-4f && t <= 1 + 1e-4f)) return {};
                save(j + 1, 100. * std::clamp(t, 0.f, 1.f), 100);
            }
        }
    }
    if ((tile.status == RenderStatus::CompleteWithUnknown) != (result.unknown != 0)) return {};
    return result;
}

// The density overview takes the maximum of each channel independently.
// For colour, sample one real CMYK tuple near the middle of each cell.
// Never turn adjacent cyan and magenta marks into an invented overprint.
void sample_colors(InkTile const &tile, PlatePreview &map, ProcessProfile const &press,
                   std::function<void()> const &checkpoint)
{
    if (press.bytes.empty() || press.bytes.size() > std::numeric_limits<cmsUInt32Number>::max()) return;
    auto input = cmsOpenProfileFromMem(press.bytes.data(), static_cast<cmsUInt32Number>(press.bytes.size()));
    if (!input) return;
    auto release_input = scope_exit([&] { cmsCloseProfile(input); });
    if (cmsGetColorSpace(input) != cmsSigCmykData) return;
    auto srgb = cmsCreate_sRGBProfile();
    if (!srgb) return;
    auto release_rgb = scope_exit([&] { cmsCloseProfile(srgb); });
    using Colors::CMS::Transform;
    auto convert = cmsCreateTransform(input, TYPE_CMYK_16, srgb, TYPE_RGB_8,
                                      Transform::lcms_intent(press.intent), Transform::lcms_bpc(press.intent));
    if (!convert) return;
    auto release_transform = scope_exit([&] { cmsDeleteTransform(convert); });

    auto middle = [](std::size_t cell, std::size_t count, std::size_t length) {
        // scan() assigns pixels using floor(x * count / length).
        auto edge = [&](std::size_t i) { return (i * length + count - 1) / count; };
        return (edge(cell) + edge(cell + 1)) / 2;
    };
    std::vector<std::uint16_t> cmyk(4 * map.width);
    std::vector<std::uint8_t> rgb(3 * map.width);
    map.process_rgb.resize(map.flags.size());
    for (std::size_t y = 0; y < map.height; ++y) {
        if (checkpoint) checkpoint();
        auto const row = middle(y, map.height, tile.height) * tile.width;
        for (std::size_t x = 0; x < map.width; ++x) {
            auto const i = row + middle(x, map.width, tile.width);
            for (std::size_t ink = 0; ink < 4; ++ink) {
                auto const value = tile.unknown[i] ? 0.f : tile.data[ink * tile.unknown.size() + i];
                cmyk[4 * x + ink] = std::lround(65535. * std::clamp(value, 0.f, 1.f));
            }
        }
        cmsDoTransform(convert, cmyk.data(), rgb.data(), static_cast<cmsUInt32Number>(map.width));
        for (std::size_t x = 0; x < map.width; ++x) {
            auto const cell = y * map.width + x;
            if (!(map.flags[cell] & PlatePreview::Unassessed)) {
                map.process_rgb[cell] = (rgb[3 * x] << 16) | (rgb[3 * x + 1] << 8) | rgb[3 * x + 2];
            }
        }
    }
}

} // namespace

std::optional<ProcessCoverage> measure_process(InkTile const &tile, std::optional<double> percent_limit)
{
    return scan(tile, percent_limit, nullptr, {});
}

std::optional<PlatePreview> preview_plates(InkTile const &tile, std::optional<double> percent_limit,
                                          std::size_t max_side, std::function<void()> const &checkpoint,
                                          ProcessProfile const *press)
{
    if (!process_layout(tile) || !max_side || max_side > 768 || tile.plates.size() > 32 ||
        tile.width > 16384 || tile.height > 16384) return {};
    PlatePreview map;
    auto const side = std::max({tile.width, tile.height, max_side});
    auto scaled = [&](std::size_t length) { return (length * max_side + side - 1) / side; };
    map.width = scaled(tile.width);
    map.height = scaled(tile.height);
    map.flags.resize(map.width * map.height);
    map.density.resize(map.flags.size() * (1 + tile.plates.size()));
    auto const summary = scan(tile, percent_limit, &map, checkpoint);
    if (!summary) return {};
    map.coverage = *summary;
    if (press && summary->assessed) sample_colors(tile, map, *press, checkpoint);
    return map;
}

} // namespace Inkscape::Ink

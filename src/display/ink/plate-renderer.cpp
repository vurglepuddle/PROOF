// SPDX-License-Identifier: GPL-2.0-or-later
#include "plate-renderer.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include "colors/ink/plate-scene.h"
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
        cairo_set_dash(cr, pen->dashes.data(), pen->dashes.size(), pen->dash_offset);
        cairo_stroke(cr);
    } else {
        cairo_fill(cr);
    }
}

// Intersect a ray from the focus with the expanding circle. The capture
// step requires a zero focal radius and a focus inside the outer circle.
std::optional<double> sample_gradient(InkGradient const &ramp, Geom::Point const &point,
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
    if (!std::isfinite(t)) return {};
    auto const &stops = ramp.stops;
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

// Reuse one A8 surface per tile. Cairo computes only the shape after clipping.
// Constant opacity, mask values and colourant membership belong to the compositor.
InkTile render_tile(PlateScene const &scene, int width, int height, Geom::Affine const &to_tile,
                    RenderLimits limits)
{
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
            auto const &bounds = paint ? paint->bounds : std::get<UnknownArea>(op).bounds;
            if (bounds && bounds->isFinite() && !tile_area.intersects(*bounds)) continue;
            // Clear the entire surface, even outside a clip that has just changed.
            cairo_surface_flush(surface.get());
            std::fill(pixels.begin(), pixels.end(), 0);
            cairo_surface_mark_dirty(surface.get());
            if (paint) {
                draw(cr, paint->shape, to_tile);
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
            if (ink) {
                canvas.paint(*ink, coverage, paint->ink.alpha, paint->overprint, paint->mode);
            } else if (paint && paint->to_gradient) {
                auto const &ramp = *std::get<std::shared_ptr<InkGradient const>>(paint->ink.value);
                auto const matrix = to_tile.inverse() * *paint->to_gradient;
                canvas.paint_samples([&](std::size_t x, std::size_t y, auto plates, auto tints) {
                    return sample_gradient(ramp, Geom::Point(x + .5, y + .5) * matrix, plates, tints);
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

InkTile render_plates(PlateScene const &scene, double dpi, RenderLimits limits)
{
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
    if (width <= side && height <= side) return render_tile(scene, width, height, to_page, limits);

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
            auto const tile = render_tile(scene, cols, rows, to_page * Geom::Translate(-x, -y), limits);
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

} // namespace Inkscape::Ink

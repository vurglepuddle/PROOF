// SPDX-License-Identifier: GPL-2.0-or-later
#include "unite-geometry.h"
#include "path-boolop.h"
#include "geom-kernel/api.h"
#include "geom-kernel/arc-decode.h"
#include "geom-kernel/serialization.h"
#include "helper/geom-pathstroke.h"
#include "livarot/Shape.h"
#include "svg/svg.h"
#include "util/numeric/precision.h"
#include <2geom/curves.h>
#include <2geom/utils.h>
#include <glibmm/i18n.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <condition_variable>
#include <ranges>
#include <thread>

namespace Inkscape::Unite {
namespace {
namespace GK = Proof::GK;
using Geom::Point;
using Handles = std::array<Point, 2>;

// Only this token crosses threads. No polling the GTK loop during a snapshot.
struct Deadline {
    GK::CancelToken token;
    std::condition_variable_any cv;
    std::mutex mutex;
    std::jthread watchdog;
    explicit Deadline(Clock::time_point until)
        : watchdog([this, until](std::stop_token stop) {
            std::unique_lock lock(mutex);
            cv.wait_until(lock, stop, until, [] { return false; });
            if (!stop.stop_requested()) token.cancel();
        })
    {
        if (Clock::now() >= until) token.cancel();
    }
};

std::optional<GK::Command> command(Geom::Curve const &c)
{
    auto p = c.finalPoint();
    if (dynamic_cast<Geom::LineSegment const *>(&c)) return GK::Command{p};
    if (auto q = dynamic_cast<Geom::QuadraticBezier const *>(&c)) return GK::Command{p, (*q)[1]};
    if (auto b = dynamic_cast<Geom::CubicBezier const *>(&c)) return GK::Command{p, Handles{(*b)[1], (*b)[2]}};
    if (auto a = dynamic_cast<Geom::EllipticalArc const *>(&c)) {
        if (a->isChord()) return GK::Command{p};
        return GK::Command{p, GK::ArcTo{a->ray(Geom::X), a->ray(Geom::Y),
            Geom::deg_from_rad(a->rotationAngle()), a->largeArc(), a->sweep()}};
    }
    return {};
}

// The mark for a joint that has none, much as the node tool guesses it.
GK::Node guess(GK::Subpath const &path, size_t j)
{
    auto n = path.commands.size();
    auto &in = path.commands[(j + n - 1) % n], &out = path.commands[j % n];
    auto from = [&](size_t k) { return k % n ? path.commands[k % n - 1].end : path.start; };
    auto a = std::get_if<Handles>(&in.controls), b = std::get_if<Handles>(&out.controls);
    if (!a && !b) return GK::Node::Corner;
    auto before = from(j) - (a ? (*a)[1] : from(j + n - 1));
    auto after = (b ? (*b)[0] : out.end) - from(j);
    if (before == Point() || after == Point()) return GK::Node::Corner;
    return Geom::are_near(Geom::unit_vector(before), Geom::unit_vector(after), 1e-4) ? GK::Node::Smooth : GK::Node::Corner;
}

bool read(Geom::PathVector const &lines, GK::Operand &op)
{
    op.cutter = true;
    for (auto const &path : lines) {
        GK::Subpath p{path.initialPoint(), {}, false, {}};
        for (size_t i = 0; i < path.size_open(); ++i) {
            auto c = command(path[i]);
            if (!c) return false;
            p.commands.push_back(*c);
        }
        op.paths.push_back(std::move(p));
    }
    return true;
}

bool read(Leaf const &leaf, GK::Operand &op)
{
    if (leaf.ellipse) {
        // Avoid the near-zero closing line from polar(2*pi), and keep exact
        // quadrant tangents. Never do this for a slice or an effected ellipse.
        auto [c, r] = *leaf.ellipse;
        Point x(r[0], 0), y(0, r[1]);
        GK::Subpath p{c + x, {}, true, {}};
        for (auto end : {c + y, c - x, c - y, c + x}) {
            p.commands.push_back({end, GK::ArcTo{r[0], r[1], 0, false, true}});
        }
        p.nodes.assign(5, GK::Node::Smooth);
        op.paths.push_back(std::move(p));
        return true;
    }
    size_t index = 0;
    for (auto const &path : leaf.paths) {
        GK::Subpath p{path.initialPoint(), {}, true, {}};
        // With the closing line, if there is one.
        for (size_t i = 0; i < path.size_default(); ++i) {
            auto c = command(path[i]);
            if (!c) return false;
            p.commands.push_back(*c);
        }
        if (!leaf.nodes.empty()) {
            for (size_t i = 0; i <= p.commands.size(); ++i) {
                char n = leaf.nodes.at(index++);
                p.nodes.push_back(n == 's' ? GK::Node::Smooth : n == 'z' ? GK::Node::Symmetric :
                                  n == 'a' ? GK::Node::Auto : n == 'c' ? GK::Node::Corner : guess(p, i));
            }
        }
        op.paths.push_back(std::move(p));
    }
    return true;
}

// The snapshot uses the displayed item-to-document matrices as its
// definition of page space. Bound the residual of frame inversion and
// composition on the actual control hulls (including the arc phase).
// Otherwise an ill-conditioned inverse can silently become the identity.
bool frame_agrees(GK::Operand const &op, Geom::Affine const &frame, Geom::Affine const &page)
{
    using I = GK::Interval;
    auto &m = op.to_kernel;
    if (m == Geom::identity() && page == frame) return true;
    auto residual = [&](int i) {
        int k = i & 1, j = i - k;
        return I(m[j])*I(frame[k]) + I(m[j+1])*I(frame[k+2]) + I(j==4 ? frame[k+4] : 0.) - I(page[i]);
    };
    GK::IPoint x{residual(0), residual(1)}, y{residual(2), residual(3)}, t{residual(4), residual(5)};
    auto ok = [&](GK::IPoint p) {
        auto e = GK::norm(x*p.x + y*p.y + t);
        return e && e.value->hi <= .00003; // under .008 micrometres on the page
    };
    auto point = [&](Point p) { return ok({I(p[0]), I(p[1])}); };
    for (auto &p : op.paths) {
        auto a = p.start;
        if (!point(a)) return false;
        for (auto &c : p.commands) {
            if (!point(c.end)) return false;
            if (auto q = std::get_if<Point>(&c.controls); q && !point(*q)) return false;
            if (auto b = std::get_if<Handles>(&c.controls); b && (!point((*b)[0]) || !point((*b)[1]))) return false;
            if (auto r = std::get_if<GK::ArcTo>(&c.controls)) {
                auto arc = GK::decode_arc({a, c.end, r->rx, r->ry, r->degrees, r->large_arc, r->sweep, {}}, 0x1p-20);
                if (!arc || !ok(arc.value->c + arc.value->u*I(-1,1) + arc.value->v*I(-1,1))) return false;
            }
            a = c.end;
        }
    }
    return true;
}

std::vector<GK::Subpath> boundary(GK::Shape const &shape)
{
    std::vector<GK::Subpath> paths;
    for (auto &contour : shape.contours) {
        GK::Subpath p;
        p.closed = true;
        for (auto use : contour.edges) {
            auto [a, c] = shape.geometry->at(use.primitive);
            if (use.reversed) {
                std::swap(a, c.end);
                if (auto b = std::get_if<Handles>(&c.controls)) std::swap((*b)[0], (*b)[1]);
                if (auto arc = std::get_if<GK::ArcTo>(&c.controls)) arc->sweep = !arc->sweep;
            }
            if (p.commands.empty()) p.start = a;
            p.commands.push_back(c);
        }
        paths.push_back(std::move(p));
    }
    return paths;
}

// Always absolute, including the last curve. Read the actual decimal tokens
// back in degrees (2geom stores radians), then check the application's parser
// too. Repeating a rounded relative step could otherwise accumulate drift.
std::string spell(std::vector<GK::Subpath> &paths, int precision)
{
    std::string d;
    auto value = [&](double &x) {
        char buf[64];
        auto result = std::to_chars(buf, buf + sizeof(buf), x == 0 ? 0. : x,
                                    std::chars_format::general, precision);
        *result.ptr = 0;
        d += ' ';
        d += buf;
        x = g_ascii_strtod(buf, nullptr);
    };
    auto point = [&](Point &p) { value(p[0]); value(p[1]); };
    for (auto &p : paths) {
        d += 'M';
        point(p.start);
        for (auto &c : p.commands) {
            if (auto b = std::get_if<Handles>(&c.controls)) {
                d += 'C';
                point((*b)[0]);
                point((*b)[1]);
            } else if (auto q = std::get_if<Point>(&c.controls)) {
                d += 'Q';
                point(*q);
            } else if (auto a = std::get_if<GK::ArcTo>(&c.controls)) {
                d += 'A';
                value(a->rx);
                value(a->ry);
                value(a->degrees);
                d += a->large_arc ? " 1" : " 0";
                d += a->sweep ? " 1" : " 0";
            } else if (&c == &p.commands.back()) {
                c.end = p.start; // Z is the closing line.
                continue;
            } else {
                d += 'L';
            }
            point(c.end);
        }
        d += 'Z';
    }
    return d;
}

std::vector<GK::Subpath> moved(std::vector<GK::Subpath> paths, Geom::Affine const &m)
{
    for (auto &p : paths) {
        auto from = p.start;
        for (auto &c : p.commands) {
            auto to = c.end;
            if (auto b = std::get_if<Handles>(&c.controls)) for (auto &h : *b) h *= m;
            if (auto q = std::get_if<Point>(&c.controls)) *q *= m;
            if (auto r = std::get_if<GK::ArcTo>(&c.controls)) {
                Geom::EllipticalArc arc(from, r->rx, r->ry, Geom::rad_from_deg(r->degrees), r->large_arc, r->sweep, to);
                arc *= m;
                *r = {arc.ray(Geom::X), arc.ray(Geom::Y), Geom::deg_from_rad(arc.rotationAngle()), arc.largeArc(), arc.sweep()};
            }
            from = to;
            c.end = to * m;
        }
        p.start *= m;
    }
    return paths;
}

bool parsed(std::string const &d, std::vector<GK::Subpath> const &paths)
{
    auto pv = sp_svg_read_pathv(d.c_str());
    if (pv.size() != paths.size()) return false;
    for (size_t i = 0; i < pv.size(); ++i) {
        auto &p = pv[i];
        if (!p.closed() || p.initialPoint() != paths[i].start || p.size() != paths[i].commands.size()) return false;
        for (size_t j = 0; j < p.size(); ++j) {
            auto x = command(p[j]);
            auto &c = paths[i].commands[j];
            // Path::close folds a final straight Bezier into Z. With
            // both handles retracted the parameter is 3t²-2t³, strictly
            // increasing. Its oriented image is exactly the closing line.
            if (x && !x->controls.index() && x->end == c.end && j + 1 == p.size()) {
                auto start = j ? paths[i].commands[j-1].end : paths[i].start;
                if (auto h = std::get_if<Handles>(&c.controls); h && (*h)[0] == start && (*h)[1] == c.end)
                    continue;
            }
            if (!x || x->end != c.end || x->controls.index() != c.controls.index()) return false;
            if (auto b = std::get_if<Handles>(&c.controls); b && *b != std::get<Handles>(x->controls)) return false;
            if (auto q = std::get_if<Point>(&c.controls); q && *q != std::get<Point>(x->controls)) return false;
            if (auto a = std::get_if<GK::ArcTo>(&c.controls)) {
                auto &r = std::get<GK::ArcTo>(x->controls);
                if (a->sweep != r.sweep || a->large_arc != r.large_arc) return false;
            }
        }
    }
    return true;
}

// A band of nearly coincident arcs can be a short shared edge, not a
// point contact. Restore an actual common anchor for consecutive copies
// of a native shape before asking the kernel to decide that distinction.
// Only translate equal boxes / quadrants in the same frame. Check against
// the ORIGINAL placement every time, so chains cannot accumulate movement.
std::shared_ptr<GK::InputSet> aligned(Plan const &plan, GK::InputSet const &in,
                                     double eps, double sigma, GK::CancelToken const &token)
{
    auto &ops = in.operands;
    // The shape that gives the coordinates never moves. Count the others from it.
    bool const backwards = plan.owner() == 0;
    auto nth = [&](size_t i) { return backwards ? ops.size() - 1 - i : i; };
    auto &fixed = ops[nth(ops.size() - 1)];
    auto &model = fixed.paths.front();
    auto &top = plan.leaves[fixed.tag];
    bool oval = top.ellipse.has_value();
    if ((!top.rectangle && !oval) || fixed.tag != plan.owner() ||
        ops.size() > 512 || model.commands.size() < 3 || model.commands.size() > 4) return {};
    for (auto &op : ops) {
        auto &s = plan.leaves[op.tag];
        if (s.rectangle != top.rectangle || s.ellipse.has_value() != oval ||
            op.paths.size() != 1 || op.paths[0].commands.size() != model.commands.size()) return {};
        for (int j = 0; j < 4; ++j) if (s.page[j] != top.page[j]) return {};
        auto &p = op.paths[0];
        for (size_t j = 0; j < p.commands.size(); ++j) {
            if ((!oval && p.commands[j].controls.index()) ||
                p.commands[j].end-p.start != model.commands[j].end-model.start) return {};
        }
    }
    auto out = std::make_shared<GK::InputSet>(in);
    GK::Work w({}, token);
    bool changed = false;
    for (size_t i = ops.size()-1; i-- > 0;) {
        if (token.cancelled()) return {};
        auto &a = ops[nth(i)];
        auto &p = a.paths.front();
        bool found = false;
        for (size_t j = ops.size(); j-- > i+1 && !found;) {
            auto &b = out->operands[nth(j)];
            double limit = std::min({GK::down(.20/sigma),
                (plan.leaves[a.tag].rounding + plan.leaves[b.tag].rounding) / in.output_scale});
            if (!(limit > 0)) continue;
            auto diagonal = model.commands[1].end - model.start;
            if (oval) {
                auto radii = std::get<GK::ArcTo>(model.commands[0].controls);
                if (std::min(radii.rx,radii.ry) <= 4*limit) continue;
            } else if (std::min(std::abs(diagonal[0]),std::abs(diagonal[1])) <= 4*limit) continue;
            auto &q = b.paths.front();
            auto vertex = [](auto &path, size_t k) { return k ? path.commands[k-1].end : path.start; };
            for (size_t u = 0; u < 4 && !found; ++u) for (size_t v = 0; v < 4; ++v) {
                if (oval && (u+2)%4 != v) continue;
                auto target = vertex(q,v) * b.to_kernel;
                auto from = vertex(p,u);
                double residual = Geom::L2(from * a.to_kernel - target);
                if (!residual || residual > limit) continue;
                auto proposed = p;
                auto move = [&](Point x) { return target + (x - from); };
                proposed.start = move(p.start);
                for (auto &c : proposed.commands) c.end = move(c.end);
                auto error = GK::snap_error(a, proposed, eps, w);
                if (!error || *error.value > limit) continue;
                out->operands[nth(i)].paths[0] = std::move(proposed);
                out->operands[nth(i)].to_kernel = Geom::identity();
                changed = found = true;
                break;
            }
        }
    }
    return changed ? out : nullptr;
}

// The marks of a contour, or nothing if no shape in it has any. The node tool
// cuts arcs into curves and counts their joints too, so it is left to guess there.
std::string marks(GK::InputSet const &in, GK::Contour const &contour, GK::Subpath const &path)
{
    auto n = path.commands.size();
    auto sources = [&](size_t span) {
        auto begin = contour.sources.begin();
        return std::ranges::subrange(begin + contour.source_begin[span], begin + contour.source_begin[span + 1]);
    };
    auto original = [&](GK::SourceRef const &s) -> auto & { return in.operands.at(s.operand).paths.at(s.path); };
    // The original node at one end of an edge, if the edge reaches it.
    auto node = [&](GK::SourceRef const &s, bool end) -> std::optional<size_t> {
        auto t = s.reversed == end ? s.t0 : s.t1;
        if (s.kind != GK::SourceKind::Original || (t != 0 && t != 1)) return {};
        return (s.segment + size_t(t)) % original(s).commands.size();
    };
    std::string result;
    bool known = false;
    for (size_t j = 0; j < n; ++j) {
        if (std::holds_alternative<GK::ArcTo>(path.commands[j].controls)) return {};
        std::optional<GK::Node> type;
        for (auto &after : sources(contour.span_begin[j])) {
            auto &nodes = original(after).nodes;
            if (nodes.empty()) continue;
            known = true;
            auto at = node(after, false);
            for (auto &before : sources(contour.span_begin[(j + n - 1) % n + 1] - 1)) {
                if (at && !type && before.operand == after.operand && before.path == after.path &&
                    node(before, true) == at) type = nodes[*at];
            }
        }
        result += "csza"[unsigned(type.value_or(guess(path, j)))];
    }
    return known ? result + result.front() : std::string();
}

// An outline inside a hole has that hole as its parent, but is a piece of
// its own. "d" is one closed, absolute subpath a contour, in their order.
std::vector<Piece> separate(GK::InputSet const &in, GK::Shape const &shape,
                            std::vector<GK::Subpath> const &paths, std::string const &d)
{
    auto &contours = shape.contours;
    std::vector<Piece> pieces;
    std::vector<size_t> owner(contours.size());
    for (size_t i = 0; i < contours.size(); ++i) {
        if (contours[i].kind == GK::ContourKind::Hole) continue;
        owner[i] = pieces.size();
        pieces.emplace_back();
    }
    std::vector<bool> guessed(pieces.size());
    for (size_t i = 0, start = 0; i < contours.size(); ++i) {
        auto &contour = contours[i];
        auto at = owner[contour.kind == GK::ContourKind::Hole ? contour.parent.value() : i];
        auto &piece = pieces.at(at);
        auto end = std::min(d.find('M', start + 1), d.size());
        piece.data += d.substr(start, end - start);
        start = end;
        // One string covers the whole piece. Without all of it, have none.
        auto types = marks(in, contour, paths[i]);
        if (types.empty()) guessed[at] = true;
        piece.nodes += types;
    }
    for (size_t i = 0; i < pieces.size(); ++i) if (guessed[i]) pieces[i].nodes.clear();
    return pieces;
}

// Whether the chord is shorter than a micrometre on the page.
bool short_chord(Point a, Point b, Geom::Affine const &page)
{
    auto v = b - a;
    return std::hypot(v[0]*page[0] + v[1]*page[2], v[0]*page[1] + v[1]*page[3]) < 96. / 25400.;
}

// Whether rounding brought two neighbouring anchors together. A side that is this short
// by itself is real, a sliver where two shapes overlap by a hair, and is written as it is.
bool rounding_joins(std::vector<GK::Subpath> const &exact, std::vector<GK::Subpath> const &rounded,
                    Geom::Affine const &page)
{
    for (size_t i = 0; i < rounded.size(); ++i) {
        auto a = exact[i].start, b = rounded[i].start;
        for (size_t j = 0; j < rounded[i].commands.size(); ++j) {
            auto c = exact[i].commands[j].end, d = rounded[i].commands[j].end;
            if (short_chord(b, d, page) && !short_chord(a, c, page)) return true;
            a = c;
            b = d;
        }
    }
    return false;
}

// A boundary in the coordinates of one shape, written and read back. "sigma" is the
// size on the page of a unit of the plan's own coordinates, in micrometres.
std::optional<std::string> written(Plan const &plan, UniteReport &report, GK::Shape const &shape,
                                   std::vector<GK::Subpath> const &paths, size_t leaf, double sigma,
                                   double allowance, GK::Work &work, GK::CancelToken const &token)
{
    auto &home = plan.leaves[plan.owner()].page, &page = plan.leaves[leaf].page;
    bool const same = home == page;
    Geom::Affine there;
    auto intent = paths;
    if (!same) {
        GK::Operand op;
        op.paths = paths;
        op.to_kernel = there = home * page.inverse();
        if (!frame_agrees(op, page, home)) {
            report.detail = "coordinates of another shape";
            return {};
        }
        intent = moved(paths, there);
        auto m = page * home.inverse();
        sigma *= .5000001 * (std::hypot(m[0]+m[3], m[1]-m[2]) + std::hypot(m[0]-m[3], m[1]+m[2]));
    }
    for (int precision : {std::clamp(Util::get_default_numeric_precision(), 1, 16), 17}) {
        if (token.cancelled()) break;
        auto rounded = intent;
        auto d = spell(rounded, precision);
        // Prefer a longer spelling over rounding an intact source command
        // of the object that gives the paint, including a reversed cubic.
        if (precision < 17 && same) {
            bool moved = false;
            for (size_t i = 0; i < paths.size(); ++i) {
                auto &contour = shape.contours[i];
                for (size_t j = 0; j < paths[i].commands.size(); ++j) {
                    auto &ref = contour.sources[contour.source_begin[contour.span_begin[j]]];
                    if (ref.tag != leaf || ref.t0 != 0 || ref.t1 != 1) continue;
                    auto &a = paths[i].commands[j];
                    auto &b = rounded[i].commands[j];
                    moved |= a.end != b.end || (!j && paths[i].start != rounded[i].start);
                    if (auto h = std::get_if<Handles>(&a.controls)) moved |= *h != std::get<Handles>(b.controls);
                    if (auto q = std::get_if<Point>(&a.controls)) moved |= *q != std::get<Point>(b.controls);
                    if (auto r = std::get_if<GK::ArcTo>(&a.controls)) {
                        auto v = std::get<GK::ArcTo>(b.controls);
                        moved |= r->rx != v.rx || r->ry != v.ry || r->degrees != v.degrees;
                    }
                }
            }
            if (moved) continue;
        }
        if (!parsed(d, rounded)) {
            report.detail = "SVG parser changed the commands";
            continue;
        }
        if (precision < 17 && rounding_joins(intent, rounded, page)) continue;
        auto check = GK::check_written(paths, rounded, report.epsilon, GK::down(allowance / sigma), work, there);
        if (check) {
            report.detail.clear();
            report.writing = std::max(report.writing, *check.value * sigma);
            return d;
        }
        report.detail = check.detail;
    }
    return {};
}

bool attempt(Plan &plan, UniteReport &report, std::shared_ptr<GK::InputSet const> const &input,
             GK::Tolerances t, GK::CancelToken const &token)
{
    auto reject = [&](GK::Diagnostics const &d) {
        report.detail = d.stage + " " + d.predicate;
        plan.source = d.involved.empty() ? input->operands.front().tag : d.involved.front().tag;
        return false;
    };
    auto start = Clock::now();
    auto map = GK::build_arrangement(input, t, {}, token);
    report.map_ms += ms(start);
    if (!map.result) return reject(map.diagnostics);
    start = Clock::now();
    constexpr GK::PathfinderOp ops[] = {GK::PathfinderOp::Unite, GK::PathfinderOp::MinusFront,
                                        GK::PathfinderOp::Intersect, GK::PathfinderOp::Exclude,
                                        GK::PathfinderOp::MinusBack, GK::PathfinderOp::Divide,
                                        GK::PathfinderOp::Trim, GK::PathfinderOp::Merge, GK::PathfinderOp::Crop};
    auto const op = ops[size_t(plan.command)];
    GK::PathfinderOptions options;
    if (plan.several()) {
        for (auto &operand : input->operands) {
            auto &leaf = plan.leaves[operand.tag];
            options.has_fill.push_back(leaf.filled && !operand.cutter);
            options.see_through.push_back(leaf.see_through);
            options.paint_class.push_back(leaf.paint);
        }
        options.drop_unpainted = plan.command != PathCommand::Divide;
    }
    auto answer = GK::pathfinder(*map.result.value, op, options, t, {}, token);
    report.extract_ms += ms(start);
    if (answer.result && answer.result.value->shapes.empty()) {
        report.detail.clear();
        plan.empty = true;
        return true;
    }
    if (!answer.result || (!plan.several() && answer.result.value->shapes.size() != 1)) return reject(answer.diagnostics);
    report.epsilon = answer.diagnostics.used_eps;
    start = Clock::now();
    GK::Work work({}, token);
    std::vector<Piece> pieces;
    report.writing = 0;
    for (auto &shape : answer.result.value->shapes) {
        auto paths = boundary(shape);
        // An area without any fill shows a stroke at most: the one at the back, as in Illustrator.
        std::vector<size_t> shown;
        if (!plan.several()) {
            shown.push_back(plan.owner());
        } else if (shape.visible.empty()) {
            shown.push_back(input->operands[shape.covering.front()].tag);
        } else {
            for (auto operand : shape.visible) shown.push_back(input->operands[operand].tag);
        }
        for (auto leaf : shown) {
            auto d = written(plan, report, shape, paths, leaf, answer.diagnostics.sigma, t.serialization, work, token);
            if (!d) {
                report.verify_ms += ms(start);
                plan.source = leaf;
                return false;
            }
            for (auto &piece : separate(*input, shape, paths, *d)) {
                piece.leaf = leaf;
                // Painted twice, an area has its stroke once, underneath.
                piece.stroked = !plan.several() || (plan.command == PathCommand::Divide && leaf == shown.front());
                pieces.push_back(std::move(piece));
            }
        }
    }
    plan.pieces = std::move(pieces);
    report.verify_ms += ms(start);
    return true;
}
}

std::optional<Geom::PathVector> clip_boolean(Geom::PathVector const &a, bool evenodd_a,
                                             Geom::PathVector const &b, bool evenodd_b, ClipOp op)
{
    // One export can repeat a clip many times. Limit the work per pair and
    // leave large or unsupported definitions to the existing clip builder.
    size_t remaining = 128;
    GK::InputSet input;
    auto add = [&](Geom::PathVector const &paths, bool evenodd) {
        Leaf leaf;
        for (auto const &path : paths) {
            if (path.empty()) continue; // A moveto alone covers no area.
            if (path.size_default() > remaining) return false;
            remaining -= path.size_default();
            leaf.paths.push_back(path);
        }
        auto &operand = input.operands.emplace_back();
        operand.rule = evenodd ? GK::FillRule::EvenOdd : GK::FillRule::NonZero;
        return read(leaf, operand);
    };
    if (!add(a, evenodd_a) || !add(b, evenodd_b)) return {};
    GK::Limits limits;
    limits.bytes = limits.output_bytes = 32u << 20;
    limits.candidates = limits.pairs = limits.intervals = limits.closure = 1u << 18;
    limits.roots = limits.cuts = limits.maps = limits.probes = 1u << 18;
    limits.queue = limits.edges = 1u << 16;
    auto const operation = op == ClipOp::Union ? GK::BoolOp::Union : GK::BoolOp::Intersection;
    auto const answer = GK::boolean(input, operation, {}, limits, {});
    if (!answer.result) return {};

    // Keep the oriented contours, including holes, in local coordinates.
    // Do not quantize a narrow gap to the SVG writer's decimal precision.
    Geom::PathVector result;
    for (auto const &contour : boundary(*answer.result.value)) {
        if (contour.commands.empty() || contour.commands.back().end != contour.start) return {};
        Geom::Path path(contour.start);
        for (auto const &c : contour.commands) {
            if (auto q = std::get_if<Point>(&c.controls)) {
                path.appendNew<Geom::QuadraticBezier>(*q, c.end);
            } else if (auto h = std::get_if<Handles>(&c.controls)) {
                path.appendNew<Geom::CubicBezier>((*h)[0], (*h)[1], c.end);
            } else if (auto r = std::get_if<GK::ArcTo>(&c.controls)) {
                path.appendNew<Geom::EllipticalArc>(r->rx, r->ry, Geom::rad_from_deg(r->degrees),
                                                    r->large_arc, r->sweep, c.end);
            } else {
                path.appendNew<Geom::LineSegment>(c.end);
            }
        }
        path.close();
        result.push_back(std::move(path));
    }
    return result;
}

void exact(Plan &plan, UniteReport &report, Clock::time_point until, bool account_for_rounding)
{
    Deadline deadline(until);
    auto &token = deadline.token;
    auto in = std::make_shared<GK::InputSet>();
    auto frame = plan.leaves[plan.owner()].page;
    // Work in the coordinates of the shape that gives the paint. The largest singular value
    // charges EVERY local movement, including the write, in physical units.
    auto scale = GK::page_scale(*in, frame);
    if (!scale) {
        plan.older(plan.owner(), _("has a very uneven stretch"));
        return;
    }
    in->output_scale = GK::up(*scale.value * GK::up(96. / 25400.));
    for (size_t i = 0; i < plan.leaves.size(); ++i) {
        auto &leaf = plan.leaves[i];
        for (bool line : {false, true}) {
            if (line ? leaf.lines.empty() : leaf.paths.empty()) continue;
            GK::Operand op;
            op.tag = i;
            op.rule = leaf.evenodd ? GK::FillRule::EvenOdd : GK::FillRule::NonZero;
            if (leaf.page != frame) op.to_kernel = leaf.page * frame.inverse();
            if (!(line ? read(leaf.lines, op) : read(leaf, op))) {
                plan.older(i, _("has a curve that needs conversion"));
                return;
            }
            if (!frame_agrees(op, frame, leaf.page)) {
                plan.older(i, _("has a transform too uneven to preserve exactly"));
                return;
            }
            in->operands.push_back(std::move(op));
        }
    }
    if (in->operands.empty()) return;
    plan.source = in->operands.front().tag;
    GK::Tolerances t;
    if (account_for_rounding && in->operands.size() > 1) {
        // A map has one epsilon. Bound W = 2 eps by the combined
        // precision of even the two most precisely written operands.
        // An unrelated coarse transform mustn't join two precise paths.
        double first = INFINITY, second = INFINITY;
        for (auto &op : in->operands) {
            auto e = plan.leaves[op.tag].rounding;
            if (e < first) std::swap(first, e);
            second = std::min(second, e);
        }
        auto sigma = GK::page_scale(*in);
        if (sigma) {
            t.eps = std::min(.5*(first+second) / in->output_scale,
                             .999999*t.max_perturbation / (5 * *sigma.value));
            if (t.eps > 0x1p-24) {
                if (auto snap = aligned(plan, *in, t.eps, *sigma.value, token)) {
                    // The proposed translations already used up to .20 um.
                    // Use only the numeric floor for the restored incidences.
                    auto low = t;
                    low.eps = 0;
                    low.max_perturbation = .05;
                    if (attempt(plan, report, snap, low, token) && !token.cancelled()) return;
                }
                if (!token.cancelled() && attempt(plan, report, in, t, token) && !token.cancelled()) return;
            }
            t.eps = 0;
            if (token.cancelled()) {
                plan.pieces.clear();
                plan.empty = false;
                plan.older(plan.source, _("took over four seconds"));
                return;
            }
        }
    }
    if (attempt(plan, report, in, t, token) && !token.cancelled()) return;
    plan.pieces.clear();
    plan.empty = false;
    auto reason = _("has edges too close to distinguish reliably");
    if (report.detail.starts_with("pieces ") || report.detail.starts_with("admission "))
        reason = _("has coordinates or curves outside the range for exact curves");
    if (report.verify_ms > 0)
        reason = _("could not keep the same outline when saved");
    plan.older(plan.source, token.cancelled() ? _("took over four seconds") : reason);
}

// Same Livarot path ids, simultaneous cuts, quantization and back data as
// ObjectSet::_pathBoolOp. Work entirely on copies until a result exists.
bool older(Plan &plan)
{
    struct Operand {
        Geom::PathVector paths;
        FillRule rule;
        std::vector<Geom::PathVectorTime> cuts;
        std::unique_ptr<Path> path;
    };
    std::vector<Operand> ops;
    for (auto &leaf : plan.leaves) {
        if (!leaf.paths.empty()) ops.push_back({leaf.paths * leaf.page, leaf.evenodd ? fill_oddEven : fill_nonZero, {}, {}});
    }
    if (ops.empty()) return false;
    for (auto &op : ops) {
        for (auto &other : ops) {
            if (&other == &op) break;
            distribute_intersection_times(op.cuts, other.cuts, op.paths.intersect(other.paths));
        }
        distribute_intersection_times(op.cuts, op.cuts, op.paths.intersectSelf());
    }
    auto a = std::make_unique<Shape>(), b = std::make_unique<Shape>(), tmp = std::make_unique<Shape>();
    std::vector<Path *> paths;
    for (auto &op : ops) {
        sort_and_clean_intersection_times(op.cuts);
        op.path = std::make_unique<Path>();
        op.path->LoadPathVector(op.paths, op.cuts);
        op.path->ConvertWithBackData(RELATIVE_THRESHOLD, true);
        if (op.path->descr_cmd.size() <= 1) return false;
        op.path->Fill(tmp.get(), paths.size());
        paths.push_back(op.path.get());
        b->ConvertToShape(tmp.get(), op.rule);
        if (&op == &ops.front()) {
            a.swap(b);
        } else if (plan.command == PathCommand::Intersect) {
            tmp->Booleen(b.get(), a.get(), bool_op_inters);
            a.swap(tmp);
        } else if (plan.command == PathCommand::MinusBack && &op == &ops.back()) {
            // Without an edge the shape in front has no area, whatever is behind it.
            if (b->numberOfEdges() && a->numberOfEdges()) {
                tmp->Booleen(b.get(), a.get(), bool_op_diff);
                a.swap(tmp);
            } else {
                a.swap(b);
            }
        } else if (!b->numberOfEdges()) {
            continue;
        } else if (plan.command == PathCommand::MinusFront) {
            tmp->Booleen(a.get(), b.get(), bool_op_diff);
            a.swap(tmp);
        } else if (!a->numberOfEdges()) {
            a.swap(b);
        } else {
            tmp->Booleen(b.get(), a.get(), plan.command == PathCommand::Exclude ? bool_op_symdiff : bool_op_union);
            a.swap(tmp);
        }
        if ((plan.command == PathCommand::MinusFront || plan.command == PathCommand::Intersect) && !a->numberOfEdges()) break;
    }
    if (plan.command != PathCommand::Unite && !a->numberOfEdges()) {
        plan.empty = true;
        return true;
    }
    Path result;
    a->ConvertToForme(&result, paths.size(), paths.data());
    if (result.descr_cmd.size() <= 1) return false;
    auto frame = plan.leaves[plan.owner()].page;
    auto inverse = frame.inverse();
    if (inverse == Geom::identity() && frame != Geom::identity()) return false;
    result.Transform(inverse);
    auto data = result.svg_dump_path();
    auto written = sp_svg_read_pathv(data.c_str());
    if (written.empty()) return false;
    auto parts = split_non_intersecting_paths(std::move(written), fill_nonZero);
    if (parts.size() < 2) {
        plan.pieces = {{data, {}}};
    } else {
        for (auto &part : parts) plan.pieces.push_back({sp_svg_write_path(part), {}});
    }
    for (auto &piece : plan.pieces) piece.leaf = plan.owner();
    return true;
}

void named_last(Plan &plan)
{
    if (plan.several()) {
        auto area = [](Piece const &piece) {
            auto box = sp_svg_read_pathv(piece.data.c_str()).boundsExact();
            return box ? box->area() : 0;
        };
        std::ranges::stable_sort(plan.pieces, {}, &Piece::leaf);
        for (auto first = plan.pieces.begin(); first != plan.pieces.end();) {
            auto last = std::find_if(first, plan.pieces.end(), [&](auto &p) { return p.leaf != first->leaf; });
            auto it = std::ranges::max_element(first, last, {}, area);
            std::rotate(it, it + 1, last);
            first = last;
        }
        return;
    }
    auto &front = plan.leaves.back().paths;
    bool const united = plan.command == PathCommand::Unite || plan.command == PathCommand::Exclude;
    if (plan.pieces.size() < 2 || (united && front.empty())) return;
    // On the result's edge the winding is a matter of rounding. The distance isn't.
    auto point = united ? front.front().front().pointAt(.5) : Point();
    size_t best = 0;
    double nearest = INFINITY;
    for (size_t i = 0; i < plan.pieces.size(); ++i) {
        auto piece = sp_svg_read_pathv(plan.pieces[i].data.c_str());
        double distance = 0;
        if (!united) {
            auto box = piece.boundsExact();
            distance = box ? -box->area() : 0;
        } else if (!piece.winding(point)) {
            piece.nearestTime(point, &distance);
        }
        if (distance < nearest) {
            nearest = distance;
            best = i;
        }
    }
    auto it = plan.pieces.begin() + best;
    std::rotate(it, it + 1, plan.pieces.end());
}
}

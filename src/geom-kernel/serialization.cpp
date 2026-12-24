// SPDX-License-Identifier: GPL-2.0-or-later
#include "serialization.h"
#include "face-detail.h"
#include "arc-repair.h"
#include <map>
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;

void require(bool pass)
{
    if (!pass) fail(Status::Unsupported, "serialized boundary changed");
}

DecodedArc decode(Point a, Command const &c, double eps, Geom::Affine const &m = {})
{
    auto r = std::get<ArcTo>(c.controls);
    return take(decode_arc({a, c.end, r.rx, r.ry, r.degrees, r.large_arc, r.sweep, m}, eps));
}

// Negating a coordinate is exact. A mirrored spelling walks its faces the other way round.
std::vector<Subpath> mirrored(std::span<Subpath const> paths)
{
    std::vector<Subpath> result(paths.begin(), paths.end());
    auto flip = [](Point &p) { p[0] = -p[0]; };
    for (auto &p : result) {
        flip(p.start);
        for (auto &c : p.commands) {
            flip(c.end);
            if (auto q = std::get_if<Point>(&c.controls)) flip(*q);
            if (auto b = std::get_if<std::array<Point, 2>>(&c.controls)) for (auto &h : *b) flip(h);
            if (auto r = std::get_if<ArcTo>(&c.controls)) {
                r->degrees = -r->degrees;
                r->sweep = !r->sweep;
            }
        }
    }
    return result;
}

// No pair cover or weld here. A new contact, even at the very last bit,
// must fail the strict test, not turn into a vertex that makes it pass.
// Number vertices by first visit, faces by positive walk in side order.
Topology embedding(std::span<Subpath const> paths, double eps, Work &w)
{
    Vertices v;
    Bundles b;
    Emission e;
    auto include = [&](IPoint p) {
        require(p.x.finite() && p.y.finite());
        e.magnitude = std::max({e.magnitude, abs(p.x).hi, abs(p.y).hi});
    };
    std::map<std::pair<double, double>, size_t> ids;
    auto node = [&](Point x) {
        auto [it, added] = ids.emplace(std::pair{x[0], x[1]}, ids.size());
        if (added) {
            take(w.reserve(1, 96));
            append(v.nodes, EventVertex{it->second, x, 0, 0}, w);
            append(v.vertex, it->second, w);
        }
        return it->second;
    };
    for (auto const &p : paths) {
        Point a = p.start;
        for (auto const &c : p.commands) {
            poll(w);
            size_t i = e.parts.size();
            append(b.members, Member{node(a), node(c.end), SourceRef{0, 0, i, 0}}, w);
            append(b.edges, BundleEdge{i, i + 1, 0, 0, 0}, w);
            append(e.begin, i, w);
            include(vector_box(a));
            if (auto q = std::get_if<Point>(&c.controls)) include(vector_box(*q));
            if (auto b = std::get_if<std::array<Point, 2>>(&c.controls))
                for (auto h : *b) include(vector_box(h));
            Emitted part{{a, c}, i, {0, 1}, {}, false, {}};
            if (std::holds_alternative<ArcTo>(c.controls)) {
                auto d = decode(a, c, eps);
                // A conservative box for every phase of this ellipse.
                auto radius = [](Interval x) { return Interval(-1, 1) * x; };
                include(d.c + IPoint{radius(d.u.x) + radius(d.v.x), radius(d.u.y) + radius(d.v.y)});
                part.arc = e.arcs.size();
                append(e.arcs, ArcReadback{d, d}, w);
            }
            append(e.parts, std::move(part), w);
            a = c.end;
        }
    }
    append(e.begin, e.parts.size(), w);
    require(e.magnitude <= 0x1p20);
    auto strict = take(strict_map(e, v, b, eps, w));
    // Walks and nesting query just the emitted side of the scene.
    InputSet in;
    Pieces pieces;
    Cover cover;
    Contacts contacts;
    Scene scene{in, pieces, cover, contacts, v, b, e, strict};
    Topology t;
    walks(scene, t, w);
    Rays rays(scene, t, w);
    nest(t, rays);
    return t;
}
}

Result<double> snap_error(Operand const &op, Subpath const &q, double eps, Work &w)
{
    using namespace Detail;
    return checked([&] {
        take(numeric_environment());
        require(op.paths.size() == 1);
        auto &p = op.paths[0];
        require(p.closed && q.closed && p.commands.size() == q.commands.size());
        auto &m = op.to_kernel;
        auto distance = [&](Point a, Point b) {
            // Each line is a convex combination of its endpoints.
            auto r = [&](int j) {
                return Interval(a[0])*Interval(m[j]) + Interval(a[1])*Interval(m[j+2])
                       + Interval(m[j+4]) - Interval(b[j]);
            };
            return take(norm({r(0), r(1)})).hi;
        };
        auto a = p.start, b = q.start;
        double error = distance(a, b);
        for (size_t i = 0; i < p.commands.size(); ++i) {
            poll(w);
            auto &u = p.commands[i], &v = q.commands[i];
            require(u.controls.index() == v.controls.index());
            error = std::max(error, distance(u.end, v.end));
            if (auto r = std::get_if<ArcTo>(&u.controls)) {
                auto d = take(decode_arc({a,u.end,r->rx,r->ry,r->degrees,r->large_arc,r->sweep,m}, eps));
                auto e = written_arc_error(d, decode(b,v,eps), b, v.end, std::get<ArcTo>(v.controls));
                require(std::isfinite(e));
                error = std::max(error, e);
            } else {
                require(std::holds_alternative<std::monostate>(u.controls));
            }
            a = u.end;
            b = v.end;
        }
        require(std::isfinite(error));
        return error;
    });
}

Result<double> check_written(std::span<Subpath const> intent, std::span<Subpath const> written,
                             double eps, double allowance, Work &w, Geom::Affine const &m)
{
    using namespace Detail;
    return checked([&] {
        take(numeric_environment());
        require(intent.size() == written.size());
        double error = 0, there = eps;
        bool const same = m == Geom::identity();
        if (!same) {
            // The same tolerance in the other frame, or what its numbers can resolve.
            double size = 0;
            for (auto &q : written) for (auto &c : q.commands) size = std::max({size, std::abs(c.end[0]), std::abs(c.end[1])});
            there = std::max(eps * std::sqrt(std::abs(m.det())), take(numeric_floor(2 * size)));
            require(std::isfinite(there) && m.det() != 0);
        }
        // Bernstein basis weights are nonnegative and sum to one.
        auto compare = [&](Point a, Point b) {
            auto at = vector_box(a);
            if (!same) at = {at.x*Interval(m[0]) + at.y*Interval(m[2]) + Interval(m[4]),
                             at.x*Interval(m[1]) + at.y*Interval(m[3]) + Interval(m[5])};
            auto bound = take(norm(at - vector_box(b)));
            require(bound.finite());
            error = std::max(error, bound.hi);
        };
        for (size_t i = 0; i < intent.size(); ++i) {
            auto &p = intent[i], &q = written[i];
            require(p.closed && q.closed && p.commands.size() == q.commands.size());
            auto a = p.start, b = q.start;
            compare(a, b);
            for (size_t j = 0; j < p.commands.size(); ++j) {
                poll(w);
                auto &u = p.commands[j], &v = q.commands[j];
                compare(u.end, v.end);
                require(u.controls.index() == v.controls.index());
                if (auto x = std::get_if<Point>(&u.controls)) compare(*x, std::get<Point>(v.controls));
                using Handles = std::array<Point, 2>;
                if (auto x = std::get_if<Handles>(&u.controls)) {
                    auto &y = std::get<Handles>(v.controls);
                    for (unsigned k : {0, 1}) compare((*x)[k], y[k]);
                }
                if (auto arc = std::get_if<ArcTo>(&v.controls)) {
                    auto d = written_arc_error(decode(a, u, there, m), decode(b, v, there), b, v.end, *arc);
                    require(std::isfinite(d));
                    error = std::max(error, d);
                }
                a = u.end;
                b = v.end;
            }
            require(a == p.start && b == q.start);
        }
        require(error <= allowance);
        auto x = m.det() < 0 ? embedding(mirrored(intent), eps, w) : embedding(intent, eps, w);
        auto y = embedding(written, there, w);
        require(x.cells.size() == y.cells.size() && x.sides.size() == y.sides.size());
        for (size_t i = 0; i < x.sides.size(); ++i) {
            poll(w);
            auto &a = x.sides[i], &b = y.sides[i];
            require(a.origin == b.origin && a.next == b.next && a.face == b.face);
        }
        return error;
    });
}
}

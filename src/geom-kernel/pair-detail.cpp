// SPDX-License-Identifier: GPL-2.0-or-later
#include "pair-detail.h"
#include "checked.h"
#include <algorithm>
#include <numeric>
#include <tuple>

namespace Proof::GK::Detail {
Point centre(IPoint p) { return {std::midpoint(p.x.lo,p.x.hi),std::midpoint(p.y.lo,p.y.hi)}; }
IPoint vector_box(Point d) { return {Interval(d[0]),Interval(d[1])}; }
IPoint endpoint(Piece const &p,bool end) { return p.bounds.controls[end?p.bounds.count-1:0]; }
static Point chord(Piece const &p) { return centre(endpoint(p,true))-centre(endpoint(p,false)); }

std::optional<Point> common_axis(Piece const &a,Piece const &b,bool reverse,Projection kind)
{
    if (a.point || b.point) return {};
    auto works=[&](Point d) {
        return projects(a.directions,d,kind) && projects(b.directions,reverse?-d:d,kind);
    };
    auto u=chord(a), v=chord(b);
    if (reverse) v=-v;
    for (auto d:{u,v,u+v}) if (works(d)) return d;
    auto x=find_axis(a.directions,kind),y=find_axis(b.directions,kind);
    if (!x || !y) return {};
    if (reverse) *y=-*y;
    for (auto d:{*x,*y,*x+*y}) if (works(d)) return d;
    return {};
}

std::optional<bool> declared(Pieces const &p,Range a,Range b)
{
    auto consecutive=[&](Range x,Range y) {
        return (x.segment==y.segment && x.b==y.a) ||
               (x.b==1 && y.a==0 && p.segments[x.segment].next==y.segment);
    };
    if (consecutive(a,b)) return true;
    if (consecutive(b,a)) return false;
    return {};
}

Interval distances(Piece const &a,Piece const &b)
{
    // The two chord normals can separate long thin hulls with overlapping boxes.
    std::array<Point,2> axes;
    unsigned n=0;
    for (auto d:{chord(a),chord(b)}) {
        if (std::max(std::abs(d[0]),std::abs(d[1]))>0x1p-480)
            axes[n++]={-d[1],d[0]};
    }
    return take(distance_bounds(a.bounds,b.bounds,{axes.data(),n}));
}

void tile(Pieces const &p,PairPlan const &plan,std::vector<Terminal> &out,double stop,LeafTest test,Work &w)
{
    std::vector<PendingPair> todo;
    auto remaining=plan.pending.size();
    take(w.reserve(remaining,sizeof(Terminal)));
    out.reserve(remaining);
    for (auto root:plan.pending) {
        --remaining;
        append(todo,root,w);
        while (!todo.empty()) {
            step<Cost::Pair>(w);
            auto box=todo.back();
            todo.pop_back();
            auto a=take(restrict_piece(p,box.first,w)),b=take(restrict_piece(p,box.second,w));
            Terminal record{box,a.bounds,b.bounds,distances(a,b),Apart{}};
            if (test(p,a,b,record,w)) {
                append(out,std::move(record),w);
                continue;
            }
            double x=a.bounds.radius,y=b.bounds.radius;
            if (x<=stop && y<=stop) fail(Status::NumericalFailure,"unresolved pair at stopping radius");
            bool first=x>y || (x==y && std::tie(box.first.segment,box.first.a)<
                                        std::tie(box.second.segment,box.second.a));
            auto halves=take(bisect(first?box.first:box.second,w));
            take(w.queue(remaining+todo.size()+2));
            for (auto h:{halves[1],halves[0]}) {
                auto next=box;
                (first?next.first:next.second)=h;
                append(todo,next,w);
            }
        }
    }
    poll(w);
}
} // namespace Proof::GK::Detail

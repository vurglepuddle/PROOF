// SPDX-License-Identifier: GPL-2.0-or-later
#include "spatial-index.h"
#include "checked.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>

namespace Proof::GK {
namespace {
using namespace Detail;
struct Key { uint64_t code; size_t index; };

// Morton codes suggest neighbours only. Ties keep input order. Culls always
// use the original interval boxes, including at quantization boundaries.
uint64_t spread(uint64_t v)
{
    v=(v | v<<16)&0x0000ffff0000ffffULL;
    v=(v | v<<8 )&0x00ff00ff00ff00ffULL;
    v=(v | v<<4 )&0x0f0f0f0f0f0f0f0fULL;
    v=(v | v<<2 )&0x3333333333333333ULL;
    return (v | v<<1)&0x5555555555555555ULL;
}

void order_boxes(Pieces const &p,PairPlan &plan,Work &w)
{
    size_t n=p.initial.size();
    take(w.reserve(n,2*sizeof(Key)));
    std::vector<Key> keys(n),temp(n);
    IPoint box=p.initial[0].bounds.box;
    for (auto const &part:p.initial) {
        poll(w);
        auto b=part.bounds.box;
        if (!b.x.finite() || !b.y.finite() || abs(b.x).hi>0x1p20 || abs(b.y).hi>0x1p20)
            fail(Status::InvalidInput,"index box");
        box=combined(box,b);
    }
    auto rank=[](Interval v,Interval full) {
        double span=full.hi-full.lo;
        double t=span>0?(std::midpoint(v.lo,v.hi)-full.lo)/span:0;
        return spread(static_cast<uint32_t>(std::clamp(t,0.,1.)*UINT32_MAX));
    };
    for (size_t i=0;i<n;++i) {
        poll(w);
        auto b=p.initial[i].bounds.box;
        keys[i]={rank(b.x,box.x) | (rank(b.y,box.y)<<1),i};
    }
    for (unsigned shift=0;shift<64;shift+=8) {
        auto byte=[&](Key key) { return (key.code>>shift)&255; };
        size_t offsets[256]={};
        for (auto k:keys) { poll(w); ++offsets[byte(k)]; }
        size_t sum=0;
        for (auto &v:offsets) { auto count=v; v=sum; sum+=count; }
        for (auto k:keys) { poll(w); temp[offsets[byte(k)]++]=k; }
        keys.swap(temp);
    }
    take(w.reserve(n,sizeof(size_t)));
    plan.order.reserve(n);
    for (auto k:keys) { poll(w); plan.order.push_back(k.index); }
}

struct Builder {
    Pieces const &pieces;
    Work &w;
    PairPlan plan;
    std::vector<Range> stack;
    double strict_stop; // zero for the proximity pass
    size_t build(size_t a,size_t b)
    {
        poll(w);
        size_t id=plan.nodes.size();
        auto box=pieces.initial[plan.order[a]].bounds.box;
        plan.nodes.push_back({box,a,b});
        if (b-a>1) {
            auto m=std::midpoint(a,b);
            auto l=build(a,m),r=build(m,b);
            plan.nodes[id]={combined(plan.nodes[l].box,plan.nodes[r].box),a,b,l,r};
        }
        return id;
    }
    void pending(Range a,Range b,size_t queued)
    {
        take(w.queue(plan.pending.size()+1+queued));
        if (std::tie(b.segment,b.a)<std::tie(a.segment,a.a)) std::swap(a,b);
        append(plan.pending,PendingPair{a,b},w);
    }
    void self(Piece const &source,size_t queued)
    {
        // An explicit stack bounds even deeply retracted or returning curves.
        take(w.queue(plan.pending.size()+queued+1));
        append(stack,source.range,w);
        while (!stack.empty()) {
            step<Cost::Pair>(w);
            auto r=stack.back();
            if (strict_stop) w.site.part=r.segment;
            stack.pop_back();
            auto p=r.depth==source.range.depth?source:take(restrict_piece(pieces,r,w));
            if (auto d=find_axis(p.directions,Projection::HalfLength)) {
                append(plan.diagonal,Diagonal{r,d,0,Projection::HalfLength},w);
                continue;
            }
            if (auto d=find_axis(p.directions,Projection::Strict)) {
                append(plan.diagonal,Diagonal{r,d},w);
                continue;
            }
            if (strict_stop) {
                if (p.point || p.bounds.radius<=strict_stop)
                    fail(Status::NumericalFailure,"unresolved strict diagonal");
            } else {
                auto u=take(distance_bounds(p.bounds,p.bounds)).hi;
                if (u<=pieces.eps) {
                    append(plan.diagonal,Diagonal{r,{},u},w);
                    continue;
                }
            }
            auto halves=take(bisect(r,w));
            pending(halves[0],halves[1],queued+stack.size()+2);
            append(stack,halves[1],w);
            append(stack,halves[0],w);
        }
    }
    void visit(size_t i,size_t j,size_t queued)
    {
        step<Cost::Candidate>(w);
        take(w.queue(plan.pending.size()+queued+1));
        auto const &a=plan.nodes[i],&b=plan.nodes[j];
        if (i==j) {
            if (a.leaf()) return self(pieces.initial[plan.order[a.begin]],queued);
            visit(a.left,a.left,queued+2);
            visit(a.left,a.right,queued+1);
            visit(a.right,a.right,queued);
            return;
        }
        auto gap=box_gap(a.box,b.box);
        if (gap>(strict_stop?0:pieces.eps*.5)) {
            append(plan.culls,IndexCull{i,j,gap},w);
        } else if (a.leaf() && b.leaf()) {
            pending(pieces.initial[plan.order[a.begin]].range,pieces.initial[plan.order[b.begin]].range,queued);
        } else if (a.end-a.begin>=b.end-b.begin) {
            visit(a.left,j,queued+1);
            visit(a.right,j,queued);
        } else {
            visit(i,b.left,queued+1);
            visit(i,b.right,queued);
        }
    }
};
}

static Result<PairPlan> index_pairs(Pieces const &p,Work &w,bool strict)
{
    return checked([&] {
        take(numeric_environment());
        poll(w);
        if (!std::isfinite(p.eps) || p.eps<take(numeric_floor(p.magnitude)))
            fail(Status::InvalidInput,"index epsilon");
        size_t n=p.initial.size();
        if (!n) return PairPlan{};
        Builder b{p,w,{},{},strict?take(numeric_floor(p.magnitude))/512:0};
        order_boxes(p,b.plan,w);
        take(w.reserve(n,2*sizeof(BoxNode)));
        b.plan.nodes.reserve(2*n-1);
        take(w.reserve(n,sizeof(Diagonal)));
        b.plan.diagonal.reserve(n);
        b.build(0,n);
        b.visit(0,0,0);
        poll(w);
        return std::move(b.plan);
    });
}
Result<PairPlan> plan_pairs(Pieces const &p,Work &w) { return index_pairs(p,w,false); }
Result<PairPlan> Detail::strict_index(Pieces const &p,Work &w) { return index_pairs(p,w,true); }
} // namespace Proof::GK

// SPDX-License-Identifier: GPL-2.0-or-later
#include "event-detail.h"
#include <algorithm>
#include <numeric>
#include <tuple>
#include <format>

namespace Proof::GK::Detail {
namespace {
using Form=Correspondence::Form;
struct Side {
    Place start,end,maximum;
    size_t run;
    bool inverse;
};

// Flat balanced interval tree. Touching a stretch end adds no partner.
Place build(std::span<Side> v,Work &w)
{
    poll(w);
    size_t n=v.size()/2;
    auto &s=v[n];
    s.maximum=s.end;
    if (n) s.maximum=std::max(s.maximum,build(v.first(n),w));
    if (n+1<v.size()) s.maximum=std::max(s.maximum,build(v.subspan(n+1),w));
    return s.maximum;
}

void visit(BuilderEvents &g,std::span<Side const> v,size_t id,Place x)
{
    if (v.empty()) return;
    take(g.w.charge(Cost::Closure));
    size_t n=v.size()/2;
    auto &s=v[n];
    if (s.maximum<=x) return;
    visit(g,v.first(n),id,x);
    if (x<=s.start) return;
    if (x<s.end) g.partner(s.run,s.inverse,id);
    visit(g,v.subspan(n+1),id,x);
}

// Preserve both ends of an explicit pause on the original relation. Split
// at its exact first knot, assigning the pause to the following traversal.
// Never replace an interval of possible projections by a guessed endpoint.
std::optional<double> pause_start(Correspondence const &m,double t,bool inverse,Work &w)
{
    step<Cost::Interval>(w);
    auto a=inverse?m.b:m.a;
    if (!a.domain().contains(t)) return {};
    if (a.from==a.to) return inverse?m.a.from:m.b.from;
    if (m.form!=Form::Joined) return {};
    if (auto q=pause_start(*m.left,t,inverse,w)) return q;
    return pause_start(*m.right,t,inverse,w);
}

double local_tube(Correspondence const &m,double t,bool inverse,Work &w)
{
    step<Cost::Interval>(w);
    if (m.form!=Form::Joined) return m.tube;
    double tube=0;
    for (auto const &child:{m.left,m.right})
        if ((inverse?child->b:child->a).domain().contains(t))
            tube=std::max(tube,local_tube(*child,t,inverse,w));
    return tube;
}
}

void BuilderEvents::partner(size_t i,bool inverse,size_t id)
{
    auto &run=e.runs[i];
    auto const &m=contacts.stretches[run.stretch].map;
    auto x=e.cuts[id];
    auto target=inverse?m->a:m->b;
    auto seg=target.segment;
    auto full=take(mapped(p,m,Interval(x.at.t),inverse,w));
    auto pause=pause_start(*m,x.at.t,inverse,w);
    auto y=pause?Interval(*pause):full;
    double t=std::midpoint(y.lo,y.hi);
    // Earlier witnesses bound the admissible order in *both* directions.
    // Clamp only the search hint. Every predicate still uses the real image.
    double sign=(m->a.from<m->a.to)==(m->b.from<m->b.to)?1:-1;
    auto allowed=target.domain();
    for (bool upper:{false,true}) {
        auto it=paired.lower_bound(Order{i,inverse,x.at.t,upper?2.:-2.});
        if (!upper) {
            if (it==paired.begin()) continue;
            --it;
        }
        if (it==paired.end()) continue;
        auto [r,inv,u,v]=*it;
        if (r!=i || inv!=inverse) continue;
        if (upper==(sign>0)) allowed.hi=sign*v;
        else allowed.lo=sign*v;
    }
    if (!allowed.finite()) fail(Status::Unsupported,"inconsistent partner constraints");
    t=std::clamp(t,allowed.lo,allowed.hi);
    auto tube=local_tube(*m,x.at.t,inverse,w);
    auto cap=(Interval(tube)+Interval(p.eps/64)).lo;
    auto accepts=[&](double u,IPoint box) {
        if (!allowed.contains(u) || (pause && *pause!=u)) return false;
        if (distance(x.box,box)>cap) return false;
        auto z=hull(y,Interval(u));
        if (z.lo==z.hi) return true;
        // The whole correction, not just the two sampled points, is small.
        if (auto &arc=p.segments[seg].arc;arc &&
            (abs(arc->theta_b-arc->theta_a)*Interval(z.width())).hi>=2) return false;
        auto const &s=p.segments[seg];
        if (!s.arc && s.degree>1) {
            // Every derivative lies in the source derivative hull.
            // The full correction from u, including its point box,
            // fits if max speed times span plus box diameter fits.
            double speed=0;
            for (unsigned j=0;j<s.degree;++j) speed=std::max(speed,take(norm(s.first[j])).hi);
            if ((Interval(speed)*Interval(z.width())+take(norm(box-box))).hi<=p.eps/64) return true;
        }
        auto v=take(restrict_piece(p,{seg,z.lo,z.hi},w));
        for (auto b:v.bounds.points()) if (distance(b,box)>p.eps/64) return false;
        return true;
    };
    auto near=[&](Index const &v,auto fn) {
        auto right=v.lower_bound({seg,t});
        if (right!=v.end() && right->first.segment==seg) {
            fn(right->second);
            if (&v==&index && right->first.t==target.domain().lo) {
                auto next=std::next(right);
                if (next!=v.end() && next->first.segment==seg) fn(next->second);
            }
        }
        if (right!=v.begin() && (--right)->first.segment==seg) fn(right->second);
    };
    std::optional<size_t> reuse;
    near(index,[&](size_t n) {
        auto &q=e.cuts[n];
        // Prefer a certified interior partner over creating two opposed
        // pauses at a shared end. The final order check is still mandatory.
        auto key=[&](Place a) {
            return std::tuple{a.t==target.from || a.t==target.to,std::abs(a.t-t),a.t};
        };
        if ((!reuse || key(q.at)<key(e.cuts[*reuse].at)) && accepts(q.at.t,q.box)) reuse=n;
    });
    size_t other;
    if (reuse) {
        ++e.reused;
        other=*reuse;
    } else {
        auto box=take(evaluate(p,seg,t,w));
        if (!accepts(t,box)) fail(Status::Unsupported,"partner bracket or residual");
        // Never snap to a nearby cut that failed accepts(). Keep the real
        // witness and propagate it too. Charge before queuing. The cut and
        // closure limits bound even a cycle producing successively nearer cuts.
        take(w.queue(e.cuts.size()-popped+1));
        ++e.inserted;
        other=cut({seg,t},true);
    }
    Tie tie=inverse?Tie{other,id}:Tie{id,other};
    double u=e.cuts[other].at.t;
    for (auto key:{Order{i,inverse,x.at.t,sign*u},Order{i,!inverse,u,sign*x.at.t}}) {
        if (!paired.contains(key)) {
            take(w.reserve(1,sizeof(Order)+5*sizeof(void *)));
            paired.insert(key);
        }
    }
    append(run.ties,tie,w);
    append(e.links,Link{LinkKind::B,tie.a,tie.b,distance(x.box,e.cuts[other].box),
                        run.stretch,full,inverse},w);
}

void BuilderEvents::close()
{
    std::vector<Side> sides;
    for (size_t i=0;i<e.runs.size();++i) {
        poll(w);
        auto &m=*contacts.stretches[e.runs[i].stretch].map;
        for (bool inv:{false,true}) {
            auto a=inv?m.b:m.a;
            append(sides,Side{{a.segment,a.domain().lo},{a.segment,a.domain().hi},{},i,inv},w);
        }
    }
    std::sort(sides.begin(),sides.end(),[&](Side const &a,Side const &b) {
        poll(w);
        auto key=[](Side const &s){return std::tuple{s.start,s.run,s.inverse};};
        return key(a)<key(b);
    });
    if (!sides.empty()) {
        build(sides,w);
        // Append-only FIFO. The index admits each source/parameter once.
        for (size_t i=0;i<e.cuts.size();++i) {
            try {
                take(w.queue(e.cuts.size()-i));
                popped=i+1;
                visit(*this,sides,i,e.cuts[i].at);
            } catch (Failure &f) { located(w,p,e.cuts[i],std::move(f)); }
        }
    }
    // Check final neighbours, after all insertions. A larger certified
    // chord separates all farther points in arclength. Every remaining
    // pair must collapse together, including the intervening source cuts.
    for (auto it=insertions.begin();it!=insertions.end();++it) {
        poll(w);
        auto next=std::next(it);
        auto a=it->second;
        if (next!=insertions.end() && next->first.segment==it->first.segment) {
            auto b=next->second;
            if (take(norm(e.cuts[a].box-e.cuts[b].box)).lo<=p.eps/2)
                append(e.close,Tie{a,b},w);
            continue;
        }
        // Neighbours on either side of a seam, including wraparound.
        // Chords of intervening restrictions add to an arclength lower
        // bound. If inconclusive, require the entire chain to collapse.
        // Anchor links already join each segment end to the next start.
        size_t id=it->first.segment,first=a;
        double length=0;
        for (;;) {
            take(w.charge(Cost::Closure));
            auto after=p.segments[id].next;
            if (!after) break;
            auto end=index.at({id,1});
            length=down(length+take(norm(e.cuts[first].box-e.cuts[end].box)).lo);
            if (length>p.eps/2) break;
            id=*after;
            first=index.at({id,0});
            auto q=insertions.lower_bound({id,0});
            if (q==insertions.end() || q->first.segment!=id) continue;
            auto b=q->second;
            if (a==b || down(length+take(norm(e.cuts[first].box-e.cuts[b].box)).lo)>p.eps/2) break;
            size_t start=it->first.segment;
            for (;;) {
                take(w.charge(Cost::Closure));
                append(e.close,Tie{a,index.at({start,1})},w);
                start=*p.segments[start].next;
                a=index.at({start,0});
                if (start==id) break;
            }
            append(e.close,Tie{a,b},w);
            break;
        }
    }
    for (auto &r:e.runs) {
        auto &m=*contacts.stretches[r.stretch].map;
        auto key=[&](Tie z) {
            auto oriented=[&](size_t i,Traversal a) {
                auto t=e.cuts[i].at.t;
                return a.from<a.to?t:-t;
            };
            return std::pair{oriented(z.a,m.a),oriented(z.b,m.b)};
        };
        auto &v=r.ties;
        std::sort(v.begin(),v.end(),[&](Tie a,Tie b){ poll(w); return key(a)<key(b); });
        v.erase(std::unique(v.begin(),v.end(),[&](Tie a,Tie b){ poll(w); return a==b; }),v.end());
        for (size_t i=1;i<v.size();++i) {
            poll(w);
            if (key(v[i]).second<key(v[i-1]).second)
                located(w,p,e.cuts[v[i].a],{Status::Unsupported,std::format(
                    "inconsistent partner order ({} to {})",e.cuts[v[i-1].b].at.t,e.cuts[v[i].b].at.t)});
        }
    }
    take(w.reserve(index.size(),sizeof(size_t)));
    e.order.reserve(index.size());
    for (auto &v:index) { poll(w); e.order.push_back(v.second); }
}
} // namespace Proof::GK::Detail

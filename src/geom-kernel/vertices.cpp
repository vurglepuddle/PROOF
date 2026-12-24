// SPDX-License-Identifier: GPL-2.0-or-later
#include "event-detail.h"
#include <algorithm>
#include <format>
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;
constexpr size_t none=size_t(-1);
struct Group {
    size_t parent,last,rep,count=1,next=none;
    size_t drop=none,node=none;
    double diameter=0;
};

struct Classes {
    Pieces const &p;
    Work &w;
    Vertices &out;
    std::vector<Group> g;
    auto const &cut(size_t i) const { return out.events.cuts[i]; }
    size_t root(size_t i) {
        while (g[i].parent!=i) {
            g[i].parent=g[g[i].parent].parent;
            i=g[i].parent;
        }
        return i;
    }
    size_t representative(size_t a,size_t b) const {
        auto key=[&](size_t i) { return std::pair{!cut(i).anchor(),cut(i).at}; };
        return key(a)<key(b)?a:b;
    }
    size_t join(size_t a,size_t b) {
        if (a==b) return a;
        if (g[a].count<g[b].count) std::swap(a,b);
        g[g[a].last].next=b;
        g[a].last=g[b].last;
        g[a].rep=representative(g[a].rep,g[b].rep);
        g[a].count+=g[b].count;
        g[b].parent=a;
        return a;
    }
    double apart(size_t i,size_t j) {
        step<Cost::Pair>(w);
        return distance(cut(i).box,cut(j).box);
    }
    Point position(size_t rep) const { return centre(cut(rep).box); }
    double radius(size_t i,size_t j,IPoint q) {
        auto a=cut(i).at,b=cut(j).at;
        if (auto &e=p.segments[a.segment].arc;e &&
            (abs(e->theta_b-e->theta_a)*(Interval(b.t)-Interval(a.t))).hi>=2)
            return std::numeric_limits<double>::infinity(); // no optional long-arc drop
        auto v=take(restrict_piece(p,{a.segment,a.t,b.t},w));
        double r=0;
        for (auto x:v.bounds.points()) r=std::max(r,distance(x,q));
        return r;
    }
    bool fits(size_t a,IPoint q) {
        for (size_t i=a;i!=none;i=g[i].next) {
            step<Cost::Candidate>(w);
            if (distance(cut(i).box,q)>2*p.eps) return false;
            if (g[i].drop!=none && radius(i,g[i].drop,q)>2*p.eps) return false;
        }
        return true;
    }
    void check(size_t a) {
        for (size_t i=a;i!=none;i=g[i].next) {
            poll(w);
            for (size_t j=g[i].next;j!=none;j=g[j].next) {
                g[a].diameter=std::max(g[a].diameter,apart(i,j));
                if (g[a].diameter>2*p.eps) {
                    auto d=take(norm(cut(i).box-cut(j).box));
                    auto &s=p.segments[cut(i).at.segment].source;
                    located(w,p,cut(j),{Status::Unsupported,std::format(
                        "degenerate cluster (distance [{}, {}] eps) — too many edges meet too closely to separate safely, "
                        "with operand {}, path {}, command {}",down(d.lo/p.eps),up(d.hi/p.eps),s.operand,s.path,s.segment)});
                }
            }
        }
        if (!fits(a,vector_box(position(g[a].rep))))
            located(w,p,cut(g[a].rep),{Status::Unsupported,"degenerate cluster"});
    }
    struct Family {
        size_t parent,tail,last=none,next=none,count=1;
        bool tried=false,held=false;
    };
    std::vector<Family> families{};
    size_t head(size_t i) {
        while (families[i].parent!=i) {
            families[i].parent=families[families[i].parent].parent;
            i=families[i].parent;
        }
        return i;
    }
    // Both ranges already have the same unordered pair of vertex classes.
    // Join their drop decisions, transitively, before changing any class.
    void synchronize(Tie x,Tie y) {
        if (x.a==y.a || x.b==y.b) {
            auto mark=[&](size_t i,size_t j) {
                if (i!=j) families[head(cut(i).at<cut(j).at?i:j)].held=true;
            };
            mark(x.a,y.a);
            mark(x.b,y.b);
            return;
        }
        auto first=[&](size_t i,size_t j) {
            if (cut(j).at<cut(i).at) std::swap(i,j);
            if (families[i].last!=j) located(w,p,cut(i),{Status::Unsupported,"drop skipped a cut"});
            return head(i);
        };
        auto a=first(x.a,y.a),b=first(x.b,y.b);
        if (a==b) return;
        if (families[a].count<families[b].count) std::swap(a,b);
        families[families[a].tail].next=b;
        families[a].tail=families[b].tail;
        families[a].count+=families[b].count;
        families[a].held|=families[b].held;
        families[b].parent=a;
    }
    // A short tied range can have one mandatory vertex at both ends.
    // A line would then be constant and an arc would be singular.
    // Suggest ONE interior source knot per such family before contraction.
    // Only injective arcs or lines, no held side, no genuine returns. Re-run closure
    // from scratch, including every partner of the knot. This is a hint,
    // never a drop certificate. Both halves still need all the usual tests.
    void suggest_knots(std::vector<Place> &knots) {
        for (auto i:out.events.order) {
            poll(w);
            if (families[i].parent!=i || families[i].held || families[i].last==none ||
                root(i)!=root(families[i].last)) continue;
            std::optional<Place> seed;
            for (auto u=i;u!=none;u=families[u].next) {
                step<Cost::Candidate>(w);
                auto &a=cut(u),&b=cut(families[u].last);
                auto &e=p.segments[a.at.segment].arc;
                if ((!e && p.segments[a.at.segment].degree!=1) ||
                    (e && (abs(e->theta_b-e->theta_a)*Interval(up(b.at.t-a.at.t))).hi>=2)) {
                    seed.reset();
                    break;
                }
                auto piece=take(restrict_piece(p,{a.at.segment,a.at.t,b.at.t},w));
                if (piece.bounds.radius>p.eps || !find_axis(piece.directions,Projection::Strict)) {
                    seed.reset();
                    break;
                }
                double t=std::midpoint(a.at.t,b.at.t);
                if (!seed && a.at.t<t && t<b.at.t && take(norm(a.box-b.box)).lo>p.eps/2)
                    seed=Place{a.at.segment,t};
            }
            if (seed) append(knots,*seed,w);
        }
    }
    void consider(size_t i,size_t j) {
        auto f=head(i);
        if (families[f].tried) return;
        families[f].tried=true;
        auto a=root(i),b=root(j);
        auto q=vector_box(position(representative(g[a].rep,g[b].rep)));
        for (size_t u=f;u!=none;u=families[u].next) {
            step<Cost::Candidate>(w);
            auto v=families[u].last;
            if (!((root(u)==a && root(v)==b) || (root(u)==b && root(v)==a))) return;
            if (take(norm(cut(u).box-cut(v).box)).lo>p.eps/2 ||
                radius(u,v,cut(u).box)>p.eps/2 || radius(u,v,q)>2*p.eps) return;
            // A strictly monotone projection rules out a genuine return.
            auto z=cut(u).at;
            auto &s=p.segments[z.segment];
            if (a==b && !s.point && (s.arc || s.degree!=1)) {
                auto piece=take(restrict_piece(p,{z.segment,z.t,cut(v).at.t},w));
                if (!find_axis(piece.directions,Projection::Strict)) return;
            }
        }
        double d=std::max(g[a].diameter,g[b].diameter);
        if (a!=b) for (size_t x=a;x!=none;x=g[x].next) for (size_t y=b;y!=none;y=g[y].next) {
            d=std::max(d,apart(x,y));
            if (d>2*p.eps) return;
        }
        // Unmoved classes already certified all their earlier drops at
        // this very representative. New drops were checked above.
        auto rep=representative(g[a].rep,g[b].rep);
        if ((g[a].rep!=rep && !fits(a,q)) || (g[b].rep!=rep && !fits(b,q))) return;
        for (size_t u=f;u!=none;u=families[u].next) { poll(w); g[u].drop=families[u].last; }
        g[join(a,b)].diameter=d;
    }
    void build(bool contract,std::vector<Place> *knots) {
        auto &e=out.events;
        size_t n=e.cuts.size();
        take(w.reserve(n,sizeof(Group)+sizeof(size_t)));
        g.reserve(n);
        out.vertex.resize(n);
        for (size_t i=0;i<n;++i) { poll(w); g.push_back({i,i,i}); }
        for (auto &l:e.links) { poll(w); join(root(l.a),root(l.b)); }
        for (size_t i=0;i<n;++i) if (g[i].parent==i) check(i);
        // Order includes both sides of each declared seam. Their endpoints
        // are already tied, so each nonempty interval is on a single segment.
        if (contract) {
            take(w.reserve(n,sizeof(Family)));
            families.reserve(n);
            for (size_t i=0;i<n;++i) { poll(w); families.push_back({i,i}); }
            for (size_t k=1;k<n;++k) {
                poll(w);
                auto i=e.order[k-1],j=e.order[k];
                if (cut(i).at.segment==cut(j).at.segment) families[i].last=j;
            }
            for (auto &run:e.runs) for (size_t k=1;k<run.ties.size();++k) {
                poll(w);
                synchronize(run.ties[k-1],run.ties[k]);
            }
            if (knots) {
                suggest_knots(*knots);
                if (!knots->empty()) return;
            }
            for (auto i:e.order) {
                poll(w);
                if (families[i].last!=none) consider(i,families[i].last);
            }
        }
        for (auto [a,b]:e.close) {
            for (auto i=a;i!=b;i=g[i].drop) {
                step<Cost::Candidate>(w);
                if (g[i].drop==none || root(i)!=root(b))
                    located(w,p,cut(i),{Status::Unsupported,"unresolved partner spacing"});
            }
        }
        for (size_t i:e.order) {
            poll(w);
            auto &r=g[root(i)];
            if (r.node==none) {
                r.node=out.nodes.size();
                append(out.nodes,EventVertex{r.rep,position(r.rep),r.diameter,0},w);
            }
            out.vertex[i]=r.node;
            auto &v=out.nodes[r.node];
            auto q=vector_box(v.position);
            v.shift=std::max(v.shift,distance(cut(i).box,q));
            if (g[i].drop!=none) {
                auto j=g[i].drop;
                append(out.dropped,Drop{i,j,radius(i,j,q)},w);
            }
        }
    }
};
}

Result<Vertices> vertices(Pieces const &p,Cover const &cover,Contacts const &c,Work &w,VertexOptions options)
{
    return Detail::checked([&] {
        Detail::poll(w);
        std::vector<Place> knots;
        for (bool retry=false;;retry=true) {
            Detail::BuilderEvents builder{p,c,w,{},{},{}};
            builder.seed(cover,options.revoke);
            for (auto knot:knots) builder.cut(knot);
            builder.close();
            Vertices out;
            out.events=std::move(builder.e);
            Classes{p,w,out,{}}.build(options.contract,retry?nullptr:&knots);
            Detail::poll(w);
            if (retry || knots.empty()) return out;
        }
    });
}
} // namespace Proof::GK

// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#ifndef PROOF_GK_REFERENCE
TEST(GKJudge, SharedSides) { GTEST_SKIP() << "External comparison disabled (PROOF_GK_REFERENCE)"; }
TEST(GKJudge, Controls) { GTEST_SKIP() << "External comparison disabled (PROOF_GK_REFERENCE)"; }
TEST(GKJudge, Sample) { GTEST_SKIP() << "External comparison disabled (PROOF_GK_REFERENCE)"; }
TEST(GKJudge, Findings) { GTEST_SKIP() << "External comparison disabled (PROOF_GK_REFERENCE)"; }
TEST(GKJudge, Seeds) { GTEST_SKIP() << "External comparison disabled (PROOF_GK_REFERENCE)"; }
#else
#include <clipper2/clipper.engine.h>
#include "judge-sets.h"
#include <algorithm>
#include <boost/multiprecision/cpp_int.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <cstdio>
#include <numeric>
#include <sstream>

namespace GKTest::Judge {
namespace {
namespace cl=Clipper2Lib;
using P=cl::Point64;
using Ring=cl::Path64;
using Paths=cl::Paths64;
using Real=long double;
constexpr Real flat=1.e-7L;
struct V {
    Real x,y;
    V operator+(V p) const {return {x+p.x,y+p.y};}
    V operator-(V p) const {return {x-p.x,y-p.y};}
    V operator*(Real k) const {return {x*k,y*k};}
};
V vec(Point p){return {p[0],p[1]};}
V vec(P p){return {Real(p.x),Real(p.y)};}
Real dot(V a,V b){return a.x*b.x+a.y*b.y;}
Real cross(V a,V b){return a.x*b.y-a.y*b.x;}
Real length(V p){return sqrtl(dot(p,p));}
struct Grid {
    Real unit=0x1p-20L,phase=0;
    P snap(V v) const {return P(llroundl(v.x/unit+phase),llroundl(v.y/unit+phase));}
};

// The interpolation remainder over an interval of length h is bounded
// by h^2 sup|f''| / 8. Reserve 1% for test arithmetic. Work in long
// double in a local frame; do not call any kernel or 2geom evaluator.
struct Flatten {
    Grid grid;
    Geom::Affine m;
    V linear(V p) const {return {m[0]*p.x+m[2]*p.y,m[1]*p.x+m[3]*p.y};}
    V page(V p) const {return linear(p)+V{m[4],m[5]};}
    void append(Ring &r,V p) const {
        auto q=grid.snap(p);
        if (r.empty() || r.back()!=q) r.push_back(q);
    }
    void curve(Ring &r,V a,V b,V c,V d,int depth=0) const {
        if (depth>32) throw std::runtime_error("test subdivision");
        if (.75L*std::max(length(a-b*2+c),length(b-c*2+d))<=.99L*flat) {
            append(r,d);
            return;
        }
        V l=(a+b)*.5L,h=(b+c)*.5L,u=(c+d)*.5L;
        V x=(l+h)*.5L,y=(h+u)*.5L,z=(x+y)*.5L;
        curve(r,a,l,x,z,depth+1);
        curve(r,z,y,u,d,depth+1);
    }
    void arc(Ring &r,V a,V b,ArcTo g) const {
        Real rx=fabsl(g.rx),ry=fabsl(g.ry);
        if (!rx || !ry || !length(b-a)) {append(r,page(b));return;}
        Real angle=g.degrees*std::numbers::pi_v<Real>/180;
        V d{cosl(angle),sinl(angle)},e{-d.y,d.x};
        V z{dot(a-b,d)/(2*rx),dot(a-b,e)/(2*ry)};
        Real k=dot(z,z);
        if (k>1) {
            Real s=sqrtl(k);
            z=z*(1/s); rx*=s; ry*=s; k=1;
        }
        V o=V{z.y,-z.x}*((g.large_arc==g.sweep?-1:1)*sqrtl((1-k)/k));
        V l=z-o,h=z*(-1)-o;
        Real t=atan2l(l.y,l.x),turn=atan2l(cross(l,h),dot(l,h));
        if ((turn>0)!=g.sweep) turn+=2*std::numbers::pi_v<Real>*(g.sweep?1:-1);
        V u=linear(d*rx),v=linear(e*ry),c=page((a+b)*.5L)+u*o.x+v*o.y;
        Real second=sqrtl(dot(u,u)+dot(v,v));
        size_t n=std::max<size_t>(1,ceill(fabsl(turn)*sqrtl(second/(8*.99L*flat))));
        Real step=turn/n,co=cosl(step),si=sinl(step),x=cosl(t),y=sinl(t);
        for (size_t i=1;i<n;++i) {
            if (i%64==0) {x=cosl(t+step*i); y=sinl(t+step*i);}
            else {Real old=x; x=co*x-si*y; y=si*old+co*y;}
            append(r,c+u*x+v*y);
        }
        append(r,page(b));
    }
    void command(Ring &r,Point start,Command const &cmd) const {
        V a=vec(start),d=vec(cmd.end);
        if (auto b=std::get_if<std::array<Point,2>>(&cmd.controls))
            curve(r,page(a),page(vec((*b)[0])),page(vec((*b)[1])),page(d));
        else if (auto b=std::get_if<Point>(&cmd.controls))
            curve(r,page(a),page((a+vec(*b)*2)*(1.L/3)),page((d+vec(*b)*2)*(1.L/3)),page(d));
        else if (auto g=std::get_if<ArcTo>(&cmd.controls)) arc(r,a,d,*g);
        else append(r,page(d));
    }
    Paths source(Operand const &op) const {
        Paths out;
        for (auto &p:op.paths) {
            auto &r=out.emplace_back();
            Point a=p.start;
            append(r,page(vec(a)));
            for (auto &cmd:p.commands) {command(r,a,cmd); a=cmd.end;}
            if (r.size()>1 && r.front()==r.back()) r.pop_back();
        }
        return out;
    }
    Paths result(PathfinderResult const &z) const {
        Paths out;
        for (auto &shape:z.shapes) for (auto &c:shape.contours) {
            auto &r=out.emplace_back();
            for (auto use:c.edges) {
                auto [a,b]=shape.geometry->at(use.primitive);
                if (use.reversed) {
                    std::swap(a,b.end);
                    if (auto g=std::get_if<ArcTo>(&b.controls)) g->sweep=!g->sweep;
                    if (auto h=std::get_if<std::array<Point,2>>(&b.controls)) std::swap((*h)[0],(*h)[1]);
                }
                append(r,vec(a));
                command(r,a,b);
            }
            if (r.size()>1 && r.front()==r.back()) r.pop_back();
        }
        return out;
    }
};

using Wide=__int128;
Wide twice(Ring const &r) {
    Wide s=0;
    if (!r.empty()) {
        P a=r.back();
        for (P b:r) {s+=Wide(a.x)*b.y-Wide(a.y)*b.x; a=b;}
    }
    return s;
}
Real area(Paths const &p,Grid g) {
    Wide sum=0;
    for (auto &r:p) sum+=twice(r);
    return Real(sum)*g.unit*g.unit/2;
}
Real perimeter(Paths const &p,Grid g) {
    Real total=0;
    for (auto &r:p) if (r.size()>1) {
        V a=vec(r.back());
        for (auto b:r) {total+=length(vec(b)-a); a=vec(b);}
    }
    return total*g.unit;
}
Paths clip(Paths const &a,Paths const &b,cl::ClipType cmd,FillRule rule=FillRule::NonZero)
{
    cl::Clipper64 c;
    c.AddSubject(a);
    c.AddClip(b);
    Paths p;
    if (!c.Execute(cmd,rule==FillRule::NonZero?cl::FillRule::NonZero:cl::FillRule::EvenOdd,p))
        throw std::runtime_error("Clipper64 execution failure");
    return p;
}

// A thin contour fits strictly between parallel lines at the charged
// distance. Try the axes and the normal of a long chord. Only remove
// a contour with an actual witness; never omit it from area or distance.
bool sliver(Ring const &r,Real width)
{
    if (r.size()<3) return true;
    V a=vec(r.front()),d{};
    Real far=0;
    for (auto p:r) {
        auto v=vec(p)-a;
        if (dot(v,v)>far) {far=dot(v,v); d=v;}
    }
    for (auto n:{V{1,0},V{0,1},V{-d.y,d.x}}) {
        Real lo=0,hi=0,w=width*length(n);
        for (auto p:r) {
            auto x=dot(vec(p)-a,n);
            lo=std::min(lo,x);hi=std::max(hi,x);
            if (hi-lo>=w) break;
        }
        if (hi-lo<w) return true;
    }
    return false;
}
struct Counts {
    int outer=0,hole=0;
    bool operator==(Counts const &) const=default;
};
// Raw path counts are not component counts. Clipper can put two
// point-touching loops in one walk, or a negative loop inside a
// positive walk. Resolve repeated grid vertices in both outputs by
// exact integer angle order, then split returns on the current stack.
// A sliver can also be a neck between two loops. For counts only,
// identify the ends of a sub-resolution neck, symmetrically. Complete
// linkage: every pair identified must be strictly within the budget.
// A chain of close points cannot collapse a resolved feature. Neither
// area nor either boundary check uses these identifications.
size_t necks(Paths &p,Real width)
{
    std::vector<P *> points;
    for (auto &r:p) for (auto &v:r) points.push_back(&v);
    std::sort(points.begin(),points.end(),[](P *a,P *b){return a->x!=b->x?a->x<b->x:a->y<b->y;});
    std::vector<P> group;
    size_t changes=0;
    for (size_t i=0;i<points.size();++i) {
        auto v=points[i];
        if (!v) continue;
        group.clear(); group.push_back(*v);
        for (size_t j=i+1;j<points.size();++j) {
            auto u=points[j];
            if (!u) continue;
            if (u->x-v->x>=width) break;
            if (*u==*v) {points[j]=nullptr; continue;}
            if (std::all_of(group.begin(),group.end(),[&](P x){
                auto d=vec(x)-vec(*u); return dot(d,d)<width*width;
            })) {
                group.push_back(*u);
                *u=*v; points[j]=nullptr; ++changes;
            }
        }
    }
    if (changes) for (auto &r:p) {
        r.erase(std::unique(r.begin(),r.end()),r.end());
        if (r.size()>1 && r.front()==r.back()) r.pop_back();
    }
    return changes;
}
Counts count(Paths const &p,Real width)
{
    struct Step {P point;size_t next,previous,at=SIZE_MAX,choice=SIZE_MAX;bool seen=false;};
    std::vector<Step> v;
    for (auto &r:p) if (r.size()>2) {
        size_t start=v.size();
        for (size_t j=0;j<r.size();++j)
            v.push_back({r[j],start+(j+1)%r.size(),start+(j+r.size()-1)%r.size()});
    }
    std::vector<size_t> order(v.size());
    std::iota(order.begin(),order.end(),0);
    auto less=[](P a,P b){return a.x!=b.x?a.x<b.x:a.y<b.y;};
    std::sort(order.begin(),order.end(),[&](auto a,auto b){return less(v[a].point,v[b].point);});
    auto turn=[](P a,P b) {return Wide(a.x)*b.y-Wide(a.y)*b.x;};
    for (size_t i=0,j;i<order.size();i=j) {
        auto origin=v[order[i]].point;
        j=i+1;
        while (j<order.size() && origin==v[order[j]].point) ++j;
        for (auto k=i;k<j;++k) v[order[k]].at=order[i];
        if (j==i+1) continue;
        for (auto k=i;k<j;++k) {
            auto &in=v[v[order[k]].previous];
            P ray=in.point-origin;
            auto half=[&](P a) {
                auto z=turn(ray,a);
                return z?z>0:Wide(ray.x)*a.x+Wide(ray.y)*a.y<0;
            };
            size_t first=i;
            for (auto l=i+1;l<j;++l) {
                P a=v[v[order[l]].next].point-origin,b=v[v[order[first]].next].point-origin;
                if (half(a)!=half(b)?half(a)<half(b):turn(a,b)<0) first=l;
            }
            in.choice=order[first];
        }
    }
    Counts c;
    std::vector<size_t> visited(v.size(),SIZE_MAX);
    std::vector<size_t> stack;
    Ring path;
    for (size_t i=0;i<v.size();++i) if (!v[i].seen) {
        auto h=i;
        do {
            auto &step=v[h];
            if (step.seen) return {-1,-1}; // snap has collapsed a fan
            step.seen=true;
            visited[step.at]=stack.size();
            stack.push_back(h);
            h=step.choice==SIZE_MAX?step.next:step.choice;
            auto start=visited[v[h].at];
            if (start==SIZE_MAX) continue;
            path.clear();
            for (auto k=start;k<stack.size();++k) {
                path.push_back(v[stack[k]].point);
                visited[v[stack[k]].at]=SIZE_MAX;
            }
            stack.resize(start);
            if (!sliver(path,width)) {
                auto area=twice(path);
                c.outer+=area>0;
                c.hole+=area<0;
            }
        } while (h!=i);
    }
    return c;
}

struct Edge {P a,b;};
struct Box {
    int64_t x,y,u,v;
    Box(Edge e):x(std::min(e.a.x,e.b.x)),y(std::min(e.a.y,e.b.y)),
                u(std::max(e.a.x,e.b.x)),v(std::max(e.a.y,e.b.y)){}
    void add(Box b) {
        x=std::min(x,b.x); y=std::min(y,b.y); u=std::max(u,b.u); v=std::max(v,b.v);
    }
    bool meets(Box b) const {return x<=b.u && y<=b.v && u>=b.x && v>=b.y;}
};
struct Span { Real a=0,b=1; };
struct Query {
    V a,d;
    Real dd,t;
    Box box;
    std::vector<Span> spans;
    Query(Edge e,Real t):a(vec(e.a)),d(vec(e.b)-a),dd(dot(d,d)),t(t),box(e) {
        int k=int(ceill(t));
        box.x-=k; box.y-=k; box.u+=k; box.v+=k;
    }
    // Intersect the test segment with both end disks and the
    // rectangular strip of a target segment. Their union is a capsule.
    bool cover(Edge e) {
        if (!box.meets(e)) return false;
        V p=vec(e.a)-a,q=vec(e.b)-a,v=q-p;
        auto save=[&](Span s) {
            if (s.b>=0 && s.a<=1) {
                if (s.a<=0 && s.b>=1) return true;
                spans.push_back(s);
            }
            return false;
        };
        for (auto z:{p,q}) {
            Real h=cross(z,d),f=t*t*dd-h*h;
            if (f<0) continue;
            Real u=dot(z,d),g=sqrtl(f);
            if (save({(u-g)/dd,(u+g)/dd})) return true;
        }
        Span s;
        auto trim=[&](Real x,Real dx,Real lo,Real hi) {
            if (!dx) return lo<=x && x<=hi;
            auto l=(lo-x)/dx,r=(hi-x)/dx;
            if (dx<0) std::swap(l,r);
            s.a=std::max(s.a,l); s.b=std::min(s.b,r);
            return s.a<=s.b;
        };
        Real z=t*length(v);
        return trim(-dot(p,v),dot(d,v),0,dot(v,v)) &&
               trim(-cross(p,v),cross(d,v),-z,z) && save(s);
    }
    bool complete() {
        std::sort(spans.begin(),spans.end(),[](Span x,Span y){return x.a<y.a;});
        Real r=0;
        for (auto s:spans) {
            if (s.a>r) return false;
            r=std::max(r,s.b);
        }
        return r>=1;
    }
};
struct Index {
    struct Node { Box box; size_t start,end,right; };
    std::vector<Edge> edges;
    std::vector<Node> tree;
    size_t build(size_t a,size_t b) {
        size_t i=tree.size();
        tree.push_back({edges[a],a,b,0});
        if (b-a<=8) {
            for (auto j=a+1;j<b;++j) tree[i].box.add(edges[j]);
        } else {
            auto m=std::midpoint(a,b);
            size_t left=build(a,m),right=build(m,b);
            tree[i].right=right;
            tree[i].box=tree[left].box;
            tree[i].box.add(tree[right].box);
        }
        return i;
    }
    Index(Paths const &p) {
        for (auto &r:p) if (r.size()>1) {
            P a=r.back();
            for (auto b:r) {if (a!=b) edges.push_back({a,b}); a=b;}
        }
        if (!edges.empty()) build(0,edges.size());
    }
    bool visit(Query &q,size_t id) const {
        auto &n=tree[id];
        if (!q.box.meets(n.box)) return false;
        if (n.right) return visit(q,id+1) || visit(q,n.right);
        for (size_t i=n.start;i<n.end;++i) if (q.cover(edges[i])) return true;
        return false;
    }
    bool includes(Index const &from,Real width,Grid grid,std::ostringstream &why) const {
        for (auto e:from.edges) {
            Query q(e,width);
            if ((!tree.empty() && visit(q,0)) || q.complete()) continue;
            why<<" at "<<std::setprecision(11)<<q.a.x*grid.unit<<","<<q.a.y*grid.unit<<" -> "<<(q.a.x+q.d.x)*grid.unit<<","<<(q.a.y+q.d.y)*grid.unit;
            return false;
        }
        return true;
    }
};

// A path may touch the middle of a collinear edge without a stored
// cut there. Insert all exact integer T's when raw counts differ. This
// changes neither the locus nor the signed area.
Paths split_at_t(Paths const &p,Index const &index)
{
    std::map<size_t,Ring> extra;
    auto visit=[&](auto &&self,size_t id,P q)->void {
        auto &n=index.tree[id];
        if (!n.box.meets(Edge{q,q})) return;
        if (n.right) {self(self,id+1,q); self(self,n.right,q); return;}
        for (size_t i=n.start;i<n.end;++i) {
            auto e=index.edges[i];
            if (q==e.a || q==e.b || !Box(e).meets(Edge{q,q})) continue;
            auto u=q-e.a,v=e.b-e.a;
            if (Wide(u.x)*v.y==Wide(u.y)*v.x) extra[i].push_back(q);
        }
    };
    for (auto e:index.edges) visit(visit,0,e.a);
    if (extra.empty()) return p;
    Paths out;
    size_t i=0;
    for (auto &r:p) if (r.size()>1) {
        auto &s=out.emplace_back();
        P a=r.back();
        for (P b:r) {
            if (a==b) continue;
            if (auto h=extra.find(i);h!=extra.end()) {
                auto &v=h->second;
                std::sort(v.begin(),v.end(),[&](P x,P y) {
                    return a.x==b.x?(a.y<b.y?x.y<y.y:x.y>y.y):(a.x<b.x?x.x<y.x:x.x>y.x);
                });
                s.insert(s.end(),v.begin(),std::unique(v.begin(),v.end()));
            }
            s.push_back(b); a=b; ++i;
        }
    }
    return out;
}

// Cancel exact reciprocal snapped segments of Divide, without asking
// the external engine to re-union the result being tested. The faces
// share traces. Equal but co-directed segments remain visible. Connect
// arbitrary Euler walks, then use the same fan resolution as elsewhere.
Paths walks(std::vector<Edge> e)
{
    auto less=[](P a,P b){return a.x!=b.x?a.x<b.x:a.y<b.y;};
    auto key=[&](Edge x) {
        if (less(x.b,x.a)) std::swap(x.a,x.b);
        return std::array{x.a.x,x.a.y,x.b.x,x.b.y};
    };
    std::sort(e.begin(),e.end(),[&](auto a,auto b){return key(a)<key(b);});
    size_t kept=0;
    for (size_t i=0,j;i<e.size();i=j) {
        j=i;
        ptrdiff_t net=0;
        auto z=e[i];
        while (j<e.size() && key(z)==key(e[j])) net+=e[j++].a==z.a?1:-1;
        if (net<0) std::swap(z.a,z.b);
        for (auto k=std::abs(net);k>0;--k) e[kept++]=z;
    }
    e.resize(kept);
    std::sort(e.begin(),e.end(),[&](auto a,auto b){return less(a.a,b.a);});
    Paths result;
    std::vector<bool> seen(kept);
    for (size_t i=0;i<kept;++i) if (!seen[i]) {
        auto &r=result.emplace_back();
        auto j=i;
        for (;;) {
            seen[j]=true;
            r.push_back(e[j].a);
            P to=e[j].b;
            if (to==r.front()) break;
            j=std::lower_bound(e.begin(),e.end(),to,[&](auto edge,P x){return less(edge.a,x);})-e.begin();
            while (j<kept && seen[j]) ++j;
            if (j==kept || e[j].a!=to) throw std::runtime_error("unbalanced Divide");
        }
    }
    return result;
}

Paths cancel(Paths const &faces)
{
    std::vector<Edge> e;
    for (auto &r:faces) if (r.size()>1) {
        P a=r.back();
        for (auto b:r) {if (a!=b) e.push_back({a,b}); a=b;}
    }
    return walks(std::move(e));
}

constexpr PathfinderOp ops[]={PathfinderOp::Unite,PathfinderOp::Intersect,PathfinderOp::MinusFront,
                              PathfinderOp::Exclude,PathfinderOp::Divide};
constexpr char const *names[]={"U","I","A-B","X","D"};
struct Trial {
    InputSet in;
    std::array<PathfinderResult,7> out;
    std::array<Real,5> move{};
    uint64_t bytes=0,hash=1469598103934665603ULL;
    std::ostringstream drops;
    void mix(uint64_t v){hash=(hash^v)*1099511628211ULL;}
    std::string solve() {
        CancelToken token;
        auto map=build_arrangement(std::make_shared<InputSet const>(in),{},{},token);
        bytes+=map.diagnostics.work.bytes;
        for (auto &d:map.diagnostics.collapses) {
            auto &s=d.sources.front();
            drops<<s.operand<<':'<<s.path<<':'<<s.segment<<'@'<<std::setprecision(17)<<s.t0<<'-'<<s.t1<<',';
        }
        if (!map.result) return map.diagnostics.stage+": "+map.result.detail;
        for (int j=0;j<5;++j) {
            auto z=pathfinder(*map.result.value,ops[j],{},{},{},token);
            bytes+=z.diagnostics.work.bytes;
            if (!z.result) return std::string(names[j])+": "+z.result.detail;
            out[j]=std::move(*z.result.value);
            move[j]=z.diagnostics.perturbation;
        }
        for (int i=0;i<2;++i) {
            auto solo=build_arrangement(std::make_shared<InputSet const>(InputSet{{in.operands[i]}}),{},{},token);
            bytes+=solo.diagnostics.work.bytes;
            if (!solo.result) return "solo "+solo.diagnostics.stage+": "+solo.result.detail;
            auto z=pathfinder(*solo.result.value,ops[0],{},{},{},token);
            bytes+=z.diagnostics.work.bytes;
            if (!z.result) return "solo: "+z.result.detail;
            out[5+i]=std::move(*z.result.value);
        }
        return {};
    }
};
struct Report {
    std::string problem;
    Real charge=0;
    std::string neck;
    std::ostringstream metrics;
    std::array<Real,5> error{};
    void bad(std::string s) {if (problem.empty()) problem=std::move(s);}
};
void picture(Paths const &a,Paths const &b,std::string const &file)
{
    if (file.empty()) return;
    Real l=1e30L,r=-l,t=l,u=-l;
    for (auto p:{&a,&b}) for (auto &s:*p) for (auto v:s) {
        l=std::min<Real>(l,v.x);r=std::max<Real>(r,v.x);
        t=std::min<Real>(t,v.y);u=std::max<Real>(u,v.y);
    }
    std::ofstream f(file);
    if (!f) throw std::runtime_error("cannot write judge drawing");
    f<<"<svg xmlns='http://www.w3.org/2000/svg' width='960' height='460'>"
       "<rect width='100%' height='100%' fill='white'/>";
    auto show=[&](Paths const &p,int x,char const *color) {
        f<<std::setprecision(12)<<"<path fill='"<<color<<"' fill-opacity='.45' stroke='"<<color<<"' d='";
        for (auto &s:p) if (!s.empty()) {
            f<<"M";
            for (auto v:s) f<<x+(v.x-l)*420/std::max(r-l,u-t)<<" "<<440-(v.y-t)*420/std::max(r-l,u-t)<<" ";
            f<<"Z";
        }
        f<<"'/>";
    };
    show(a,20,"#007c92");show(b,500,"#891345");
    f<<"</svg>";
}
Report compare(Trial &trial,Grid grid,std::string const &file)
{
    using C=cl::ClipType;
    Paths operands[2];
    bool curved=false;
    for (int i=0;i<2;++i) {
        auto &op=trial.in.operands[i];
        for (auto &p:op.paths) for (auto &c:p.commands) curved|=c.controls.index()!=0;
        auto raw=Flatten{grid,op.to_kernel}.source(op);
        operands[i]=clip(raw,{},C::Union,op.rule);
    }
    auto &[a,b]=operands;
    auto read=[&](int j){return Flatten{grid,{}}.result(trial.out[j]);};
    Real lhs[2][5]{};
    auto x=read(5),y=read(6);
    Real first[]={area(a,grid),area(x,grid)},second[]={area(b,grid),area(y,grid)};
    Real length[]={perimeter(a,grid)+perimeter(b,grid),perimeter(x,grid)+perimeter(y,grid)};
    Report check;
    for (int j=0;j<5;++j) {
        Paths ref,res=read(j);
        if (j==4) {
            // Divide sums BEFORE removing the seams. The judge's
            // disjoint cells are the two differences and intersection.
            auto p=clip(a,b,C::Difference),q=clip(b,a,C::Difference),r=clip(a,b,C::Intersection);
            lhs[0][j]=area(p,grid)+area(q,grid)+area(r,grid);
            lhs[1][j]=area(res,grid);
            p.insert(p.end(),q.begin(),q.end()); p.insert(p.end(),r.begin(),r.end());
            ref=clip(p,{},C::Union);
            res=cancel(res);
        } else {
            ref=clip(a,b,std::array{C::Union,C::Intersection,C::Difference,C::Xor}[j]);
            lhs[0][j]=area(ref,grid);
            lhs[1][j]=area(res,grid);
        }
        for (auto p:{&ref,&res}) for (auto &s:*p) {
            trial.mix(s.size());
            for (auto v:s) {trial.mix(v.x);trial.mix(v.y);}
        }
        Real charge=(curved?2*flat:0)+sqrtl(2.L)*grid.unit+trial.move[j];
        check.charge=std::max(check.charge,charge);
        auto width=(2e-6L+charge)/grid.unit;
        auto tol=std::max(perimeter(ref,grid),perimeter(res,grid))*1e-6L;
        auto err=check.error[j]=fabsl(lhs[0][j]-lhs[1][j]);
        auto f=count(ref,width),g=count(res,width);
        std::ostringstream why;
        Index left(ref),right(res);
        auto l=f==g?ref:split_at_t(ref,left),r=f==g?res:split_at_t(res,right);
        auto nc=necks(l,width),nd=necks(r,width);
        if (f==g && (nc || nd)) {
            // Equal raw counts can each miss a different point contact
            // (3173). A neck repair on just one side exposes the other.
            l=split_at_t(ref,left); r=split_at_t(res,right);
            nc=necks(l,width); nd=necks(r,width);
        }
        if (nc || nd) check.neck+=std::string(names[j])+":"+std::to_string(nc)+"/"+std::to_string(nd)+",";
        if (f!=g || nc || nd) {
            // Do not glue long parallel sides into a retrace. A
            // non-bijective fan cannot serve as a neck witness on
            // either side. Keep the pre-neck counts in that case.
            auto a=count(l,width),b=count(r,width);
            if (a.outer>=0 && b.outer>=0) {f=a; g=b;}
        }
        check.metrics<<std::setprecision(12)<<names[j]<<":"<<width*grid.unit<<"/"<<tol
                     <<"/"<<f.outer<<","<<f.hole<<"/"<<g.outer<<","<<g.hole<<";";
        if (err>tol) why<<" area "<<err<<">"<<tol;
        if (f!=g || f.outer<0) why<<" counts "<<f.outer<<","<<f.hole<<" vs "<<g.outer<<","<<g.hole;
        if (!left.includes(right,width,grid,why)) why<<" outside reference";
        if (!right.includes(left,width,grid,why)) why<<" outside kernel";
        if (!why.str().empty() && check.problem.empty()) {
            check.bad(names[j]+why.str());
            picture(ref,res,file);
        }
    }
    for (int i=0;i<2;++i) {
        auto [u,h,d,z,v]=lhs[i];
        check.metrics<<(i?" K=":" R=")<<length[i]*1e-6L<<"/";
        for (auto e:{u+h-first[i]-second[i],d+h-first[i],z-u+h,v-u}) {
            check.metrics<<e<<",";
            if (fabsl(e)>1e-6L*length[i]) check.bad(i?"kernel identity":"reference identity");
        }
    }
    return check;
}

// Independent second judge for the checkerboard findings. All input
// rectangles are axis-aligned before a single common similarity. Ordered
// binary64 endpoints are exact dyadics. On an open cell the membership
// test needs only comparisons of those endpoints. A side survives exactly
// when its two incident cells disagree. Transform only the true sides.
// Sum area independently in the common local frame.
using Lines=std::array<std::vector<Edge>,5>;
Lines oracle(InputSet const &in,Grid grid,std::array<Real,5> &areas)
{
    std::vector<double> x,y;
    auto const &m=in.operands[0].to_kernel;
    for (auto &o:in.operands) {
        for (int i=0;i<6;++i) EXPECT_EQ(m[i],o.to_kernel[i]);
        for (auto &p:o.paths) {
            if (p.commands.size()!=3) throw std::runtime_error("rectangle fixture");
            Point a=p.start,b=p.commands[1].end;
            EXPECT_EQ(p.commands[0].end,Point(b[0],a[1]));
            EXPECT_EQ(p.commands[2].end,Point(a[0],b[1]));
            x.insert(x.end(),{a[0],b[0]});
            y.insert(y.end(),{a[1],b[1]});
        }
    }
    for (auto v:{&x,&y}) {
        std::sort(v->begin(),v->end());
        v->erase(std::unique(v->begin(),v->end()),v->end());
    }
    auto mask=[&](size_t i,size_t j) {
        if (i>=x.size()-1 || j>=y.size()-1) return 0;
        auto filled=[&](Operand const &o) {
            int n=0;
            for (auto &p:o.paths) {
                auto a=p.start,b=p.commands[1].end;
                if (a[0]<=x[i] && x[i+1]<=b[0] && a[1]<=y[j] && y[j+1]<=b[1]) ++n;
            }
            return (o.rule==FillRule::EvenOdd?n%2:n)>0;
        };
        bool a=filled(in.operands[0]),b=filled(in.operands[1]);
        return 17*(a||b)+2*(a&&b)+4*(a&&!b)+8*(a!=b);
    };
    Real det=Real(m[0])*m[3]-Real(m[1])*m[2];
    auto point=[&](size_t i,size_t j) {
        return grid.snap({Real(m[0])*x[i]+Real(m[2])*y[j]+m[4],
                          Real(m[1])*x[i]+Real(m[3])*y[j]+m[5]});
    };
    Lines truth;
    for (size_t i=0;i+1<x.size();++i) for (size_t j=0;j+1<y.size();++j) {
        int cells=mask(i,j);
        for (int k=0;k<5;++k) if (cells&(1<<k)) {
            areas[k]+=(Real(x[i+1])-x[i])*(Real(y[j+1])-y[j])*det;
            auto add=[&](int neighbour,P a,P b) {
                if (!(neighbour&(1<<k))) truth[k].push_back({a,b});
            };
            auto a=point(i,j),b=point(i+1,j),c=point(i+1,j+1),d=point(i,j+1);
            add(mask(i,j-1),a,b); add(mask(i+1,j),b,c);
            add(mask(i,j+1),c,d); add(mask(i-1,j),d,a);
        }
    }
    return truth;
}

// Independent straight-sided reference. The generator supplies binary64
// dyadics under one orientation-preserving map. Scale to integers exactly,
// order the rational intersections on each edge, then classify the two
// infinitesimal sides of each open atom with exact signed ray crossings.
// Only the final area sum and conversion to the comparison grid use reals.
Lines polygon_oracle(InputSet const &in,Grid grid,std::array<Real,5> &areas)
{
    using Int=boost::multiprecision::cpp_int;
    struct Q {
        Int x,y;
        Q operator-(Q const &p) const {return {x-p.x,y-p.y};}
        Q operator*(Int const &n) const {return {x*n,y*n};}
    };
    auto cross=[](Q const &a,Q const &b)->Int{return a.x*b.y-a.y*b.x;};
    struct Frac {
        Int n,d;
        bool operator<(Frac const &b) const {return n*b.d<d*b.n;}
        bool operator==(Frac const &b) const {return n*b.d==d*b.n;}
    };
    struct Line {Q a,b,v; int operand;};
    std::vector<Line> lines;
    auto &m=in.operands[0].to_kernel;
    auto scale=[](double x) {
        Int a(ldexp(x,80));
        if (ldexp(a.convert_to<double>(),-80)!=x) throw std::runtime_error("reference coordinate");
        return a;
    };
    auto q=[&](Point x){return Q{scale(x[0]),scale(x[1])};};
    for (int j=0;j<2;++j) {
        auto &o=in.operands[j];
        for (int i=0;i<6;++i) EXPECT_EQ(m[i],o.to_kernel[i]);
        for (auto &p:o.paths) {
            auto a=q(p.start);
            auto add=[&](Q b) {
                if (a.x!=b.x || a.y!=b.y) lines.push_back({a,b,b-a,j});
                a=b;
            };
            for (auto &c:p.commands) {EXPECT_EQ(c.controls.index(),0u);add(q(c.end));}
            add(q(p.start));
        }
    }
    auto sign=[](Int const &v,Int const &tie) {return v==0?tie.sign():v.sign();};
    auto mask=[&](Line const &l,Frac t,int side) {
        Q n{-side*l.v.y,side*l.v.x},pt=l.a*t.d-l.v*(-t.n);
        int wind[2]{};
        for (auto &e:lines) {
            // y comparison first. Perturb by an infinitesimal normal only
            // on equality. The test point is never an endpoint.
            int a=sign(pt.y-e.a.y*t.d,n.y),b=sign(pt.y-e.b.y*t.d,n.y);
            if ((a<0)==(b<0)) continue;
            int c=sign(cross(e.v,pt-e.a*t.d),cross(e.v,n));
            if (a>=0 && c>0) ++wind[e.operand];
            if (a<0 && c<0) --wind[e.operand];
        }
        auto filled=[&](int j){return in.operands[j].rule==FillRule::EvenOdd?wind[j]%2!=0:wind[j]!=0;};
        bool a=filled(0),b=filled(1);
        return 17*(a||b)+2*(a&&b)+4*(a&&!b)+8*(a!=b);
    };
    Lines truth;
    Real determinant=Real(m[0])*m[3]-Real(m[1])*m[2];
    EXPECT_GT(determinant,0);
    auto snap=[&](V p){return grid.snap({m[0]*p.x+m[2]*p.y+m[4],m[1]*p.x+m[3]*p.y+m[5]});};
    for (auto &l:lines) {
        std::vector<Frac> cuts{{0,1},{1,1}};
        std::vector<std::pair<Frac,Frac>> seen;
        for (auto &e:lines) {
            auto d=cross(l.v,e.v),r=cross(e.a-l.a,l.v);
            if (d!=0) {
                auto t=cross(e.a-l.a,e.v);
                if (d<0) {d=-d;t=-t;r=-r;}
                if (0<=r && r<=d && 0<t && t<d) cuts.push_back({t,d});
            } else if (r==0) {
                auto at=[&](Q p) {
                    Frac t=l.v.x==0?Frac{p.y-l.a.y,l.v.y}:Frac{p.x-l.a.x,l.v.x};
                    if (t.d<0) {t.n=-t.n;t.d=-t.d;}
                    if (0<t.n && t.n<t.d) cuts.push_back(t);
                    return t;
                };
                auto a=at(e.a),b=at(e.b);
                if (b<a) std::swap(a,b);
                if (&e<&l) seen.emplace_back(a,b);
            }
        }
        std::sort(cuts.begin(),cuts.end());
        cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
        auto point=[&](Frac const &t) {
            Q p=l.a*t.d-l.v*(-t.n);
            auto f=0x1p-80L/t.d.convert_to<Real>();
            return V{p.x.convert_to<Real>()*f,p.y.convert_to<Real>()*f};
        };
        for (size_t i=1;i<cuts.size();++i) {
            auto &a=cuts[i-1],&b=cuts[i];
            Frac t{a.n+b.n,a.d+b.d}; // strict interior by mediant
            if (std::any_of(seen.begin(),seen.end(),[&](auto &v){return v.first<t && t<v.second;})) continue;
            int left=mask(l,t,1),right=mask(l,t,-1);
            auto u=point(a),v=point(b);
            auto x=snap(u),y=snap(v);
            for (int j=0;j<5;++j) if ((left^right)&(1<<j)) {
                if (x!=y) truth[j].push_back((left&(1<<j))?Edge{x,y}:Edge{y,x});
                areas[j]+=determinant*(u.x*v.y-u.y*v.x)*((left&(1<<j))?.5L:-.5L);
            }
        }
    }
    return truth;
}

std::string second_judge(Trial const &trial,bool polygon=false)
{
    Grid grid;
    std::array<Real,5> expected{};
    auto sides=polygon?polygon_oracle(trial.in,grid,expected):oracle(trial.in,grid,expected);
    Paths inputs[2];
    for (int i=0;i<2;++i) {
        auto &o=trial.in.operands[i];
        inputs[i]=clip(Flatten{grid,o.to_kernel}.source(o),{},cl::ClipType::Union,o.rule);
    }
    std::string failed;
    for (int j=0;j<5;++j) {
        auto result=Flatten{grid,{}}.result(trial.out[j]);
        Real per=0;
        Index truth(Paths{});
        truth.edges=sides[j];
        if (!truth.edges.empty()) truth.build(0,truth.edges.size());
        for (auto e:sides[j]) per+=length(vec(e.b)-vec(e.a))*grid.unit;
        EXPECT_LE(fabsl(area(result,grid)-expected[j]),per*1.e-6L);
        if (j==4) result=cancel(result);
        Index actual(result);
        Real width=(2.e-6L+trial.move[j])/grid.unit+sqrtl(2.L);
        std::ostringstream msg;
        EXPECT_TRUE(truth.includes(actual,width,grid,msg))<<names[j]<<msg.str();
        EXPECT_TRUE(actual.includes(truth,width,grid,msg))<<names[j]<<msg.str();
        using C=cl::ClipType;
        auto ref_result=[&]() {
            auto &a=inputs[0],&b=inputs[1];
            if (j!=4) return clip(a,b,std::array{C::Union,C::Intersection,C::Difference,C::Xor}[j]);
            auto p=clip(a,b,C::Difference),q=clip(b,a,C::Difference),r=clip(a,b,C::Intersection);
            p.insert(p.end(),q.begin(),q.end()); p.insert(p.end(),r.begin(),r.end());
            return clip(p,{},C::Union);
        };
        auto external=ref_result();
        Index ref(external);
        if (!truth.includes(ref,width,grid,msg) || !ref.includes(truth,width,grid,msg))
            failed+=std::string(names[j])+",";
    }
    return failed;
}

constexpr int seams[]={275,384,664,874,944};
constexpr int spurs[]={174,804,975};
bool known(int seed)
{
    return std::count(std::begin(seams),std::end(seams),seed) || std::count(std::begin(spurs),std::end(spurs),seed);
}
TEST(GKJudge, SharedSides)
{
    for (int seed:{275,384,664,874,944,174,804,975}) {
        SCOPED_TRACE(seed);
        auto in=drawing(seed,(seed/10+seed%10)%9);
        // For Unite retain the two bottom neighbours and the parity
        // rectangle. For intersection retain the two neighbours touched
        // by its end. Removing either neighbour removes the shared edge.
        auto a=seed==874?1:0,b=1-a;
        size_t l=seed==174?5:seed==804?4:1;
        size_t r=seed==174 || seed==804?4:seed==975?3:1;
        Trial z{};
        z.in=in;
        z.in.operands[a].paths={in.operands[a].paths[l]};
        z.in.operands[b].paths={in.operands[b].paths[r],in.operands[b].paths.back()};
        ASSERT_TRUE(z.solve().empty());
        std::string file;
        if (auto dir=std::getenv("GK_JUDGE_PICTURES")) {
            std::filesystem::create_directories(dir);
            file=std::string(dir)+"/reduced-"+std::to_string(seed)+".svg";
        }
        auto report=compare(z,{},file);
        auto bad=second_judge(z);
        std::cout<<"reduced "<<seed<<" reference="<<bad<<" "<<report.problem<<std::endl;
        auto problem=l==1 && r==1?"U,":"I,";
        EXPECT_NE(bad.find(problem),std::string::npos);
        // Check one-path minimality against the cell answer, even
        // when it leaves one operand empty.
        for (int j=0;j<3;++j) {
            Trial smaller{};
            smaller.in=z.in;
            auto &p=smaller.in.operands[j?b:a].paths;
            p.erase(p.begin()+(j==2));
            ASSERT_TRUE(smaller.solve().empty());
            EXPECT_EQ(second_judge(smaller).find(problem),std::string::npos)<<j;
        }
    }
}

TEST(GKJudge, Controls)
{
    // Known area and reversed sweep control for the endpoint decoder.
    Operand o{{ellipse(0,0,2,1)}};
    Grid g;
    auto ring=Flatten{g,{}}.source(o);
    EXPECT_NEAR(area(ring,g),2*std::numbers::pi_v<Real>,1e-6L*perimeter(ring,g));
    auto &p=o.paths.front();
    for (auto &q:p.commands) {q.end[1]*=-1;std::get<ArcTo>(q.controls).sweep=false;}
    EXPECT_NEAR(area(Flatten{g,{}}.source(o),g),-2*std::numbers::pi_v<Real>,1e-5L);
    // Endpoints alone miss the gap in the middle.
    Index reference(Paths{{{0,0},{10,0}}}),parts(Paths{{{0,0},{3,0}},{{7,0},{10,0}}});
    std::ostringstream msg;
    EXPECT_FALSE(parts.includes(reference,1,g,msg));
    EXPECT_TRUE(reference.includes(parts,1,g,msg));
    EXPECT_TRUE(parts.includes(reference,2,g,msg));
    // Simplified form of seed 670: a cut touches a long edge at
    // (4,0) without a stored vertex. Exactly two positive regions.
    Paths v{{{0,0},{8,0},{8,4},{4,0},{0,4}}};
    EXPECT_EQ(count(split_at_t(v,Index(v)),.5L),(Counts{2,0}));
    // Original T-contact control. After removing the 27 unrelated
    // paths, parity splits the large rectangle at the touching corner
    // and two intersections with the right-hand box. Four outer loops.
    Trial contact{};
    contact.in=drawing(670,4);
    auto &paths=contact.in.operands[1].paths;
    paths={paths[6],paths[7],paths[12]};
    contact.in.operands[0].paths.clear();
    auto outcome=contact.solve();
    ASSERT_TRUE(outcome.empty())<<outcome;
    auto u=Flatten{g,{}}.result(contact.out[0]);
    EXPECT_EQ(count(u,0),(Counts{4,0}));
    auto control=compare(contact,g,{});
    EXPECT_TRUE(control.problem.empty())<<control.problem;
    EXPECT_TRUE(cancel(Paths{{{0,0},{1,0},{1,1}},{{1,1},{1,0},{0,0}}}).empty());
    // Swaps, rotations and scales on the very same two polygons.
    for (int i=0;i<9;++i) {
        Trial trial{};
        trial.in=drawing(6,i);
        auto reason=trial.solve();
        ASSERT_TRUE(reason.empty())<<reason;
        auto r=compare(trial,g,{});
        EXPECT_TRUE(r.problem.empty())<<variants[i]<<" "<<r.problem;
    }
}

// Minimal path subsets from the fresh sweep (indices after swapping operands).
struct Regression { int seed; char const *op; std::vector<int> keep; };
std::vector<Regression> const findings{
    {3173,"I",{0,2,3,7,13,16}}, // T and a subgrid neck, both sides normalize to five
    {2550,"U",{5,8,21}},
    {3057,"U",{14,17}},
    {3311,"A-B",{4,21,23}},
    {1115,"U",{1,9,16}},
    {1185,"U",{1,9,16}},
    {1395,"U",{1,9,16}},
    {1434,"U",{4,10,16}},
    {1504,"U",{1,8,10}},
    {1510,"U",{13,15,23,28}},
    {1605,"I",{3,9,16}},
    {1714,"U",{1,9,16}},
    {1745,"U",{1,9,16}},
    {1994,"U",{1,9,16}},
    {2030,"U",{3,9}},
    {2064,"U",{4,12,16}},
    {2554,"U",{1,9,16}},
    {2694,"I",{5,11,16}},
    {2795,"U",{1,9,16}},
    {2834,"U",{1,9,16}},
    {2865,"U",{5,12,16}},
    {3101,"X",{8,10,16,18}},
    {3135,"A-B",{2,8,14}},
    {3175,"A-B",{2,3,12,18,19}},
    {3191,"D",{0,14,16,28}},
    {3224,"U",{3,12}},
    {3386,"D",{4,6,11,34}},
    {3427,"U",{10,13,17,21,24}},
    {3455,"U",{6,14}},
};

InputSet subset(Regression const &r)
{
    int s=r.seed;
    auto t=drawing(s,s>=3000?(s-3000)%9:(s/10+s%10)%9,s>=3000);
    int i=0;
    for (auto &o:t.operands)
        std::erase_if(o.paths,[&](auto const &){return !std::binary_search(r.keep.begin(),r.keep.end(),i++);});
    return t;
}
TEST(GKJudge, Findings)
{
    for (auto &r:findings) {
        SCOPED_TRACE(r.seed);
        for(bool reduced:{false,true}) {
            int s=r.seed;
            Trial z{};
            z.in=reduced?subset(r):drawing(s,s>=3000?(s-3000)%9:(s/10+s%10)%9,s>=3000);
            auto reason=z.solve();
            ASSERT_TRUE(reason.empty())<<reason;
            std::string f;
            if(auto dir=std::getenv("GK_JUDGE_PICTURES"))
                f=std::string(dir)+"/"+(reduced?"mini-":"full-")+std::to_string(r.seed)+".svg";
            auto a=compare(z,{},f);
            auto bad=second_judge(z,s>=3000 || s%10==0);
            if (s==3173) {
                EXPECT_TRUE(a.problem.empty())<<a.problem;
                std::array<Real,5> areas{};
                auto truth=polygon_oracle(z.in,{},areas);
                auto correct=Counts{reduced?5:13,0};
                EXPECT_EQ(count(walks(truth[1]),0),correct);
                EXPECT_NE(a.metrics.str().find(reduced?"5,0/5,0;":"13,0/13,0;"),std::string::npos);
                continue;
            }
            EXPECT_TRUE(a.problem.starts_with(std::string(r.op)+" "))<<a.problem;
            EXPECT_NE(bad.find(std::string(r.op)+","),std::string::npos)<<a.problem;
        }
    }
}

// The rectangle oracle does not apply to 8681. In page coordinates
// ellipses 0 and 2 overlap inside ellipse 1, away from ellipse 3.
// At each cusp of the intersection boundary solve right(0)=left(2)
// independently of both the polygon grid and the GK parameter cuts.
void ellipse_cusps(Trial const &trial)
{
    auto side=[](Real y,Real x,Real cy,Real a,Real b) {
        auto t=(y-cy)/b;
        return x+a*sqrtl(1-t*t);
    };
    auto right=[&](Real y){return side(y,.1318359375L,.66015625L,2.36435546875L,2.50537109375L);};
    auto gap=[&](Real y){return right(y)-side(y,5.56484375L,.822265625L,-3.071484375L,3.283203125L);};
    Grid grid;
    Paths src[2];
    for (int i=0;i<2;++i) {
        auto &o=trial.in.operands[i];
        src[i]=clip(Flatten{grid,o.to_kernel}.source(o),{},cl::ClipType::Union,o.rule);
    }
    auto external=clip(src[0],src[1],cl::ClipType::Intersection);
    auto result=Flatten{grid,{}}.result(trial.out[1]);
    // The two bracketed roots are the only ones here: the gap is
    // strictly concave (sum of two positive ellipse half-widths
    // minus the distance of the centres). Between them the intervals
    // overlap. In x=[2.49,2.50] ellipse 1 covers this entire y range
    // and ellipse 3 misses it, by substitution of the rectangle ends.
    Real roots[2]{};
    int k=0;
    for (auto [a,b]:{std::pair{.68L,.69L},std::pair{.77L,.78L}}) {
        ASSERT_LT(gap(a)*gap(b),0);
        for (int i=0;i<48;++i) {
            auto m=(a+b)/2;
            if (gap(a)*gap(m)>0) a=m; else b=m;
        }
        roots[k++]=a;
        V q{right(a),a};
        Real nearest=100;
        for (auto &r:result) for (auto p:r)
            nearest=std::min(nearest,length(q-vec(p)*grid.unit));
        EXPECT_LT(nearest,1.e-6L);
    }
    // A false cusp can lie almost on one ellipse, but on its buried
    // side. A small implicit residual would not detect it. Distance
    // inside this open rectangle bounds distance to the boundary below.
    auto intrusion=[&](Paths const &v) {
        Real depth=0;
        for (auto &r:v) for (auto p:r) {
            auto [x,y]=vec(p)*grid.unit;
            depth=std::max(depth,std::min({x-2.49L,2.50L-x,y-roots[0],roots[1]-y}));
        }
        return depth;
    };
    std::cout<<std::setprecision(16)<<"cusp "<<roots[0]<<","<<roots[1]
             <<" interior kernel "<<intrusion(result)<<" external "<<intrusion(external)<<std::endl;
    EXPECT_LT(intrusion(result),1.e-6L);
    EXPECT_GT(intrusion(external),2.e-5L);
}

TEST(GKJudge, BuriedCusp)
{
    Trial t{};
    t.in=drawing(8681,5);
    t.in.operands[1].paths.resize(1); // fourth ellipse is irrelevant
    ASSERT_TRUE(t.solve().empty());
    ellipse_cusps(t);
}

void judge(int seed,int variant,bool piles=false)
{
    auto start=std::chrono::steady_clock::now();
    Trial trial{};
    trial.in=drawing(seed,variant,piles);
    auto name=std::to_string(seed)+"-"+variants[variant];
    std::string file;
    if (auto dir=std::getenv("GK_JUDGE_PICTURES")) {
        std::filesystem::create_directories(dir);
        file=std::string(dir)+"/"+name+".svg";
    }
    std::string box="agree",reason=trial.solve();
    Report first;
    if (!reason.empty()) {
        box="refuse";
        for (unsigned char c:reason) trial.mix(c);
        if (!file.empty()) {
            auto raw=[&](int i) {
                auto &o=trial.in.operands[i];
                return Flatten{{},o.to_kernel}.source(o);
            };
            picture(raw(0),raw(1),file);
        }
    } else {
        first=compare(trial,{},file);
        if (!first.problem.empty()) {
            box="disagree";
            reason=first.problem;
            for (auto grid:{Grid{0x1p-21L,0},Grid{0x1p-20L,.48L},Grid{0x1p-20L,-.48L},
                            Grid{0x1p-21L,.48L},Grid{0x1p-21L,-.48L},Grid{0x1p-22L,0},Grid{0x1p-23L,0},
                            Grid{0x1p-24L,0},Grid{0x1p-25L,0},Grid{0x1p-26L,0}}) {
                auto alt=compare(trial,grid,{});
                if (alt.problem.empty()) {
                    box="unsure";
                    reason+=" resolved at grid="+std::to_string(int(1/grid.unit))+" phase="+std::to_string(double(grid.phase));
                    break;
                }
            }
        }
    }
    // Even a lucky alignment cannot settle a prescribed subgrid
    // gap. Record the changed answer at a second phase explicitly.
    if (box=="agree" && !piles && seed%10==9) {
        for (Real phase:{.25L,-.25L,.48L,-.48L}) {
            auto other=compare(trial,{0x1p-20L,phase},{});
            if (!other.problem.empty()) {
                box="unsure";
                reason="phase="+std::to_string(double(phase))+" "+other.problem;
                break;
            }
        }
    }
    if (box=="unsure" && seed==345) reason+=" cell-reference fault="+second_judge(trial);
    bool retained=seed!=3173 && std::any_of(findings.begin(),findings.end(),[&](auto &r){ return r.seed==seed; });
    if (box=="disagree") {
        std::string bad;
        if (seed==8681 && !piles) {
            ellipse_cusps(trial);
            bad="I,";
        } else bad=second_judge(trial,piles || seed%10==0);
        EXPECT_NE(bad.find(first.problem.substr(0,first.problem.find(' '))+","),std::string::npos);
        reason+=" external boundary differs from independent answer="+bad;
    }
    std::ostringstream line;
    line<<"judge "<<seed<<" "<<kinds[piles?0:seed%10]<<" "<<variants[variant]<<" "<<box
        <<" paths="<<trial.in.operands[0].paths.size()+trial.in.operands[1].paths.size()
        <<" digest="<<std::hex<<trial.hash<<std::dec<<" bytes="<<trial.bytes
        <<" seconds="<<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    if (box!="refuse") {
        line<<std::setprecision(12)<<" boundary="<<first.charge+2e-6L<<" P=";
        for (auto p:trial.move) line<<p<<",";
        line<<" areaErr=";
        for (auto a:first.error) line<<a<<",";
        line<<" checks="<<first.metrics.str();
    }
    line<<" neck="<<first.neck<<" drops="<<trial.drops.str()<<" reason="<<reason;
    std::cout<<line.str()<<std::endl;
    // These reproduce the retained seam/spur failures and the cusp
    // above. Require the second oracle's proof on every run, including
    // the operation that first failed. Leave the disagreement visible.
    if (known(seed) || (!piles && (seed==8364 || seed==8395 || seed==8504 || seed==8535 || seed==8681)))
        EXPECT_EQ(box,"disagree")<<line.str();
    else if (!retained) EXPECT_NE(box,"disagree")<<line.str();
}
void run(int seed) {judge(seed,(seed/10+seed%10)%9);}
TEST(GKJudge, Sample)
{
    for (int i:{0,11,22,33,44,55,66,77,88,99}) run(i);
    // No skipped operation is a pass on the former refusal controls.
    for (int seed:{120,190,370,675,861,952,973,1671,1893,2463,2513,2743,2951}) {
        SCOPED_TRACE(seed);
        Trial z{};
        z.in=drawing(seed,(seed/10+seed%10)%9);
        auto why=z.solve();
        EXPECT_TRUE(why.empty())<<why;
    }
}
TEST(GKJudge, Seeds)
{
    auto piles=std::getenv("GK_PILES");
    auto env=piles?piles:std::getenv("GK_SEEDS");
    if (!env) GTEST_SKIP()<<"Set GK_SEEDS=first,last (inclusive)";
    int a=-1,b=-1;
    ASSERT_EQ(std::sscanf(env,"%d,%d",&a,&b),2);
    ASSERT_TRUE(a<=b && a>=(piles?3000:0)); // any other seeds are fresh drawings
    for (int i=a;i<=b;++i) {
        if (piles) judge(i,(i-3000)%9,true);
        else run(i);
    }
}
}
}
#endif

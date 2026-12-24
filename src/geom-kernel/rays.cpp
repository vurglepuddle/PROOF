// SPDX-License-Identifier: GPL-2.0-or-later
#include "face-detail.h"
#include <algorithm>
#include <cmath>

namespace Proof::GK::Detail {
namespace {
using I=Interval;
int sign(I x){return x.negative()?-1:x.positive()?1:0;}
bool transverse(I dx,I dy)
{
    // Orthogonal coordinates with the same scale on both axes.
    return sign(dy) && (square(dy)*I(15)).lo>=square(dx).hi;
}
struct Cast {
    Rays &r;
    IPoint q;
    int a,b;
    size_t skip;
    Work &w;
    size_t id=0;
    // Dot and cross against an integer compass direction. Axis-aligned
    // box rejections are direct comparisons of enclosing endpoints.
    IPoint project(IPoint p) const {
        auto x=p.x-q.x,y=p.y-q.y;
        if (!b) return a>0?IPoint{x,y}:IPoint{-x,-y};
        if (!a) return b>0?IPoint{y,-x}:IPoint{-y,x};
        return {x*I(a)+y*I(b),y*I(a)-x*I(b)};
    }
    bool misses(IPoint p) const {
        if (!b) return p.y.hi<q.y.lo || p.y.lo>q.y.hi || (a>0?p.x.hi<q.x.lo:p.x.lo>q.x.hi);
        if (!a) return p.x.hi<q.x.lo || p.x.lo>q.x.hi || (b>0?p.y.hi<q.y.lo:p.y.lo>q.y.hi);
        auto m=project(p);
        return m.x.negative() || sign(m.y);
    }
    bool add(I x,int side) {
        if (x.negative()) return true;
        if (!side || !x.positive() || !x.finite()) return false;
        append(r.hits,Crossing{x,id,side},w);
        return true;
    }
    bool arc(Segment const &s) {
        // Intersect the whole ellipse analytically, then certify membership
        // between its endpoint rays. For a major arc use the complement of
        // the minor wedge. A root at an endpoint never gets an owner by fiat.
        auto &e=*s.arc;
        IPoint d{I(a),I(b)};
        auto h=project(e.c).y,x=cross(d,e.u),y=cross(d,e.v);
        auto den=square(x)+square(y),disc=den-square(h);
        if (disc.negative()) return true;
        if (!disc.positive() || !den.positive()) return false;
        auto root=take(sqrt(disc));
        auto delta=e.theta_b-e.theta_a;
        auto orient=cross(e.u,e.v)*delta;
        if (!sign(orient)) return false;
        auto l=s.controls[0]-e.c,z=s.controls[1]-e.c;
        int minor=sign(cross(l,z))*sign(orient);
        for (I det:{-root,root}) {
            I co=take(divide(-h*x-y*det,den)),si=take(divide(-h*y+x*det,den));
            auto v=e.u*co+e.v*si;
            I t=project(e.c+v).x;
            if (t.negative()) continue;
            int left=sign(cross(l,v))*sign(orient),right=sign(cross(v,z))*sign(orient);
            if ((left<0 && right<0) || (minor>0 && (left<0 || right<0))) continue;
            if (!left || !right || (!minor && left!=right)) return false;
            auto u=(e.v*co-e.u*si)*delta;
            I dy=cross(d,u);
            if (!transverse(dot(d,u),dy) || !add(t,sign(dy))) return false;
        }
        return true;
    }
    using Net=std::array<IPoint,4>;
    bool polynomial(Net const &p,unsigned n,unsigned depth) {
        step<Cost::Interval>(w);
        I h=p[0].y,range=p[0].x;
        for (unsigned i=1;i<=n;++i) {
            h=hull(h,p[i].y);
            range=hull(range,p[i].x);
        }
        if (range.negative() || sign(h)) return true;
        auto v=p[1]-p[0];
        for (unsigned i=2;i<=n;++i) {
            auto u=p[i]-p[i-1];
            v.x=hull(v.x,u.x); v.y=hull(v.y,u.y);
        }
        if (sign(v.y)) {
            int x=sign(p[0].y),y=sign(p[n].y);
            if (!x || !y) return false;
            if (x==y) return true;
            // The root is unique. The integrated derivative ratio between
            // it and either end belongs to this same interval.
            auto slope=take(divide(v.x,v.y));
            for (unsigned j:{0u,n}) range=intersection(range,p[j].x-p[j].y*slope);
            if (!range.finite()) return false;
            if (range.negative()) return true;
            if (range.positive() && transverse(v.x,v.y) &&
                (depth>=6 || range.width()<=.005*range.lo)) return add(range,y);
            if ((square(v.y)*I(15)).hi<square(v.x).lo) return false;
        }
        if (depth>=32 || depth>=w.limits.depth) return false;
        Net l=p,u;
        u[n]=p[n];
        for (unsigned i=1;i<=n;++i) {
            for (unsigned j=n;j>=i;--j) l[j]=(l[j-1]+l[j])*I(.5);
            u[n-i]=l[n];
        }
        return polynomial(l,n,depth+1) && polynomial(u,n,depth+1);
    }
    bool visit(Segment const &s) {
        step<Cost::Candidate>(w);
        if (s.arc) return arc(s);
        Net u;
        for (unsigned i=0;i<=s.degree;++i) u[i]=project(s.controls[i]);
        if (s.degree==1) {
            int x=sign(u[0].y),y=sign(u[1].y);
            if (!x || !y) return false;
            if (x==y) return true;
            auto v=u[1]-u[0];
            auto t=u[0].x-take(divide(u[0].y,v.y))*v.x;
            return t.negative() || (transverse(v.x,v.y) && add(t,y));
        }
        return polynomial(u,s.degree,0);
    }
    bool original(size_t index) {
        step<Cost::Interval>(w);
        auto &tree=r.s.cover.index;
        auto &node=tree.nodes[index];
        if (misses(node.box)) return true;
        if (!node.leaf()) return original(node.left) && original(node.right);
        id=r.s.p.initial[tree.order[node.begin]].range.segment;
        if (r.visited[id]==r.serial) return true;
        r.visited[id]=r.serial;
        auto &s=r.s.p.segments[id];
        return r.s.in.operands[s.source.operand].cutter || visit(s);
    }
    bool emitted(size_t index) {
        step<Cost::Interval>(w);
        auto &node=r.s.strict.disks.parts[index];
        if (misses(node.box)) return true;
        if (node.left!=node.right) return emitted(node.left) && emitted(node.right);
        id=node.left;
        if (skip!=absent) {
            auto c=r.top.sides[2*id].component;
            auto &u=r.top.components[c];
            if (c==skip || u.walks==1 || !u.box.x.contains(q.x.lo) || !u.box.y.contains(q.y.lo)) return true;
        }
        return visit(r.s.strict.exterior.segments[id]);
    }
};

// For diagnostic clearance only, subdivide the interval control net.
// This never rounds a child to a new source. The two hull exclusions
// suffice; do not construct cones, roots or derivative bounds here.
bool clear_net(Cast::Net const &p,unsigned n,IPoint q,double limit,unsigned depth,Work &w)
{
    step<Cost::Interval>(w);
    auto box=p[0];
    for (unsigned i=1;i<=n;++i) box=combined(box,p[i]);
    if (box_gap(q,box)>limit) return true;
    auto d=p[n]-p[0];
    auto proj=cross(d,q-p[0]);
    for (unsigned i=1;i<=n;++i) proj=hull(proj,cross(d,q-p[i]));
    if (square(proj).lo>(square(I(limit))*norm_sq(d)).hi) return true;
    if (depth>=std::min(w.limits.depth,28u) || n<=1 ||
        norm_sq(p[0]-q).hi<=square(I(limit)).lo) return false;
    Cast::Net l=p,r;
    r[n]=p[n];
    for (unsigned i=1;i<=n;++i) {
        for (unsigned j=n;j>=i;--j) l[j]=(l[j-1]+l[j])*I(.5);
        r[n-i]=l[n];
    }
    return clear_net(l,n,q,limit,depth+1,w) && clear_net(r,n,q,limit,depth+1,w);
}

bool separated(Pieces const &p,IPoint q,double limit,Piece const &piece,Work &w)
{
    auto &h=piece.bounds;
    if (box_gap(q,h.box)>limit) return true;
    if (!p.segments[piece.range.segment].arc)
        return clear_net(h.controls,h.count-1,q,limit,0,w);
    if (auto &e=p.segments[piece.range.segment].arc) {
        // The two cofactors have operator norm at most |u|+|v|.
        auto z=q-e->c;
        auto error=abs(take(norm({cross(e->v,z),cross(e->u,z)}))-abs(cross(e->u,e->v)));
        if (error.lo>((take(norm(e->u))+take(norm(e->v)))*I(limit)).hi) return true;
    }
    auto d=h.controls[h.count-1]-h.controls[0];
    auto proj=cross(d,q-h.controls[0]);
    for (unsigned i=1;i<h.count;++i) proj=hull(proj,cross(d,q-h.controls[i]));
    if (square(proj).lo>(square(I(limit))*norm_sq(d)).hi) return true;
    if (piece.point || piece.range.depth>=std::min(w.limits.depth,32u) ||
        take(norm(h.controls[0]-q)).hi<=limit) return false;
    auto ranges=bisect(piece.range,w);
    if (!ranges) {
        if (ranges.status==Status::Unsupported) return false;
        throw Failure{ranges.status,ranges.detail};
    }
    for (auto u:*ranges.value)
        if (!separated(p,q,limit,take(restrict_piece(p,u,w)),w)) return false;
    return true;
}
}

bool Rays::clear(Point q,double limit)
{
    auto u=vector_box(q);
    auto &tree=s.cover.index;
    auto traverse=[&](auto &self,size_t i)->bool{
        step<Cost::Interval>(w);
        auto &node=tree.nodes[i];
        if (box_gap(u,node.box)>limit) return true;
        if (!node.leaf()) return self(self,node.left) && self(self,node.right);
        return separated(s.p,u,limit,s.p.initial[tree.order[node.begin]],w);
    };
    return tree.nodes.empty() || traverse(traverse,0);
}

bool Rays::cast(IPoint p,bool source,size_t skip)
{
    for (Point d:std::array<Point,8>{{{1,0},{0,1},{-1,0},{0,-1},{1,1},{-1,1},{-1,-1},{1,-1}}}) {
        take(w.charge(Cost::Probe));
        Cast c{*this,p,int(d[0]),int(d[1]),skip,w};
        ++serial;
        hits.clear();
        if (source ? (!s.cover.index.nodes.empty() && !c.original(0))
                   : (!s.strict.disks.parts.empty() && !c.emitted(0))) continue;
        std::sort(hits.begin(),hits.end(),[&](auto &a,auto &b){
            poll(w);
            return a.distance.lo<b.distance.lo;
        });
        bool good=true;
        for (size_t i=1;i<hits.size();++i)
            if (hits[i-1].distance.hi>=hits[i].distance.lo) { good=false; break; }
        if (good) return true;
    }
    return false;
}

size_t Rays::face(IPoint q)
{
    if (!cast(q,false)) return absent;
    if (hits.empty()) return 0;
    auto &h=hits.front();
    return top.sides[2*h.segment+(h.sign<0)].face;
}
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "pair-detail.h"
#include "checked.h"
#include "dd.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;
int transverse(Piece const &a,Piece const &b)
{
    int sign=0;
    for (unsigned i=0;i<a.directions.count;++i) for (unsigned j=0;j<b.directions.count;++j) {
        auto g=a.directions.generators[i],h=b.directions.generators[j];
        auto det=cross(g,h);
        int s=det.positive()?1:det.negative()?-1:0;
        if (!s || !det.finite() || (sign && s!=sign)) return 0;
        auto required=take(norm(g))*take(norm(h))*Interval(.25);
        if (!required.finite() || abs(det).lo<required.hi) return 0;
        sign=s;
    }
    return sign;
}

// A point solve only proposes parameters. The certificate is entirely in
// the transversality and the outward residual evaluated on the original.
Point tangent(Segment const &s,double t)
{
    if (s.arc) {
        auto &e=*s.arc;
        auto f=take(det_sincos(take(angle_at(e,t))));
        return centre((e.v*f.cos-e.u*f.sin)*(e.theta_b-e.theta_a));
    }
    auto p=s.first;
    for (unsigned n=s.degree;n>1;--n) for (unsigned i=0;i<n-1;++i)
        p[i]=p[i]*(Interval(1)-Interval(t))+p[i+1]*Interval(t);
    return centre(p[0]);
}

std::optional<Cross> crossing(Pieces const &p,Range a,Range b,int sign,Work &w)
{
    // First two source ends that meet. A curve with a handle pulled in stands
    // still there, and the solve below then only halves its error each time.
    for (double t:{a.a,a.b}) for (double u:{b.a,b.b}) {
        if ((t!=0 && t!=1) || (u!=0 && u!=1)) continue;
        auto eta=take(norm(take(evaluate(p,a.segment,t,w))-take(evaluate(p,b.segment,u,w)))).hi;
        if (eta<=p.eps/64) return Cross{t,u,eta,sign};
    }
    double t=std::midpoint(a.a,a.b),u=std::midpoint(b.a,b.b);
    for (int i=0;i<8;++i) {
        auto x=take(evaluate(p,a.segment,t,w)),y=take(evaluate(p,b.segment,u,w));
        auto eta=take(norm(x-y)).hi;
        if (eta<=p.eps/64) return Cross{t,u,eta,sign};
        auto g=tangent(p.segments[a.segment],t),h=tangent(p.segments[b.segment],u),r=centre(y-x);
        auto det=[](Point x,Point y) { return x[0]*y[1]-x[1]*y[0]; };
        double d=det(g,h);
        if (!std::isfinite(d) || !d) break;
        double m=std::clamp(t+det(r,h)/d,a.a,a.b),n=std::clamp(u+det(r,g)/d,b.a,b.b);
        if (!std::isfinite(m) || !std::isfinite(n) || (m==t && n==u)) break;
        t=m; u=n;
    }
    return {};
}

Interval difference(Interval a,Interval b)
{
    if (a.lo==a.hi && b.lo==b.hi) {
        auto s=two_sum(a.lo,-b.lo);
        if (s && s.value->lo==0) return Interval(s.value->hi);
    }
    return a-b;
}
double hypotenuse(Interval x,Interval y)
{
    if (abs(x).hi==0) return abs(y).hi;
    if (abs(y).hi==0) return abs(x).hi;
    return take(norm({x,y})).hi;
}
} // namespace
double Detail::paired_controls(Bounds a,Bounds b,bool reverse)
{
    if (reverse) std::reverse(b.controls.begin(),b.controls.begin()+b.count);
    auto elevate=[](Bounds &v,unsigned count) {
        auto &p=v.controls;
        while (v.count<count) {
            p[v.count]=p[v.count-1];
            for (unsigned i=v.count-1;i;--i) {
                auto t=take(divide(Interval(i),Interval(v.count)));
                p[i]=p[i-1]*t+p[i]*(Interval(1)-t);
            }
            ++v.count;
        }
    };
    elevate(a,b.count);
    elevate(b,a.count);
    double r=0;
    for (unsigned i=0;i<a.count;++i) {
        auto x=a.controls[i],y=b.controls[i];
        r=std::max(r,hypotenuse(difference(x.x,y.x),difference(x.y,y.y)));
    }
    return r;
}

namespace {
struct Frame { IPoint c,u,v; Interval span; };
Frame frame(DecodedArc const &e,Range r,bool reverse)
{
    auto sc=take(det_sincos(take(angle_at(e,reverse?r.b:r.a))));
    auto rate=e.theta_b-e.theta_a;
    if (reverse) rate=-rate;
    if (rate.contains(0)) fail(Status::NumericalFailure,"unsigned arc frame");
    auto span=rate*(Interval(r.b)-Interval(r.a));
    auto y=e.v*sc.cos-e.u*sc.sin;
    if (rate.negative()) y=y*Interval(-1);
    return {e.c,e.u*sc.cos+e.v*sc.sin,y,abs(span)};
}

double arc_tube(Frame a,Frame b,bool circles,double eps)
{
    auto du=take(norm(a.u-b.u)),dv=take(norm(a.v-b.v));
    auto bound=take(norm(a.c-b.c))+take(norm({du,dv}))
               +(take(norm(b.u))+take(norm(b.v)))*abs(a.span-b.span);
    if (!bound.finite()) fail(Status::NumericalFailure,"arc tube");
    // For same-handed circles write each point as c + R(t*span)u.
    // From the initial difference, rotation of u1-u2 adds at most
    // span1*|u1-u2| and unequal progress adds |span1-span2|*|u2|.
    if (circles) {
        auto h=cross(a.u,a.v)*cross(b.u,b.v);
        if (h.finite() && h.positive()) {
            auto tight=take(norm((a.c-b.c)+(a.u-b.u)))+a.span*du+abs(a.span-b.span)*take(norm(b.u));
            if (tight.finite()) bound=min(bound,tight);
        }
    }
    // Same angle pairing on the same common cone, even for opposite
    // hands. Cancel the initial displacement before taking norms.
    // With t in [0,1], |cos(t*a)-1| <= a^2/2, |sin(t*a)| <= a.
    // The unmatched phase still pays the full speed bound.
    if (bound.hi>eps) {
        auto tight=take(norm((a.c-b.c)+(a.u-b.u)))+square(a.span)*Interval(.5)*du+a.span*dv
                  +(take(norm(b.u))+take(norm(b.v)))*abs(a.span-b.span);
        if (tight.finite()) bound=min(bound,tight);
    }
    return bound.hi;
}

// Project on a radial unit vector for each possible pair. If P on A
// is outside B's circle use (P-cB)/|P-cB|. If inside use (Q-cB)/rB.
// In either case the gap is at least ||P-cB|-rB|. Enclose the numerator
// of the rationalized difference as an affine function of P on A's hull.
double radial_gap(DecodedArc const &a,DecodedArc const &b,Bounds const &h)
{
    auto d=a.c-b.c;
    auto base=norm_sq(a.u)-norm_sq(b.u)+norm_sq(d);
    Interval delta=Interval::empty();
    for (auto q:h.points()) delta=hull(delta,base+dot(d,q-a.c)*Interval(2));
    if (!delta.finite() || delta.contains(0)) return 0;
    auto denominator=take(norm(a.u))+take(norm(d))+take(norm(b.u));
    auto gap=divide(abs(delta),denominator);
    return gap?std::max(0.,gap.value->lo):0;
}

Interval project(IPoint p,Point d)
{
    if (d[1]==0 && std::abs(d[0])==1) return d[0]>0?p.x:-p.x;
    if (d[0]==0 && std::abs(d[1])==1) return d[1]>0?p.y:-p.y;
    return dot(p,vector_box(d));
}

// A parameter suggestion only. Recompute both endpoint mismatches and the
// complete restricted hulls, including the part traversed during a pause.
double cut(Pieces const &p,Range r,bool reverse,Point d,double x,Work &w)
{
    double lo=r.a,hi=r.b;
    auto const &s=p.segments[r.segment];
    if (s.degree==1 && !s.arc) {
        auto start=project(s.controls[0],d),end=project(s.controls[1],d);
        double v=std::midpoint(start.lo,start.hi);
        double den=std::midpoint(end.lo,end.hi)-v;
        if (den!=0) return std::clamp((x-v)/den,lo,hi);
    }
    if (s.arc) {
        // Cheap suggestions on a short arc. The Taylor approximations
        // affect search only. No decisions consume their values.
        auto f=frame(*s.arc,r,false);
        auto middle=[](Interval z){return std::midpoint(z.lo,z.hi);};
        double u=middle(project(f.u,d)),v=middle(project(f.v,d)),c=middle(project(f.c,d));
        double angle=middle(f.span);
        double m=std::midpoint(lo,hi);
        for (int j=0;j<10;++j) {
            step<Cost::Interval>(w);
            if (m==lo || m==hi) break;
            double z=angle*((m-r.a)/(r.b-r.a)),cs=1,sn=1;
            for (int n=24;n>=2;n-=2) {
                cs=1-cs*z*z/(n*(n-1));
                sn=1-sn*z*z/(n*(n+1));
            }
            double value=(u*cs+v*z*sn)-(x-c);
            if (!value) return m;
            if ((value<0)!=reverse) lo=m; else hi=m;
            double derivative=angle*(v*cs-u*z*sn);
            double candidate=derivative?m-value*(r.b-r.a)/derivative:std::midpoint(lo,hi);
            if (candidate==m) return m;
            m=candidate>lo && candidate<hi?candidate:std::midpoint(lo,hi);
        }
        return m;
    }
    // The rounded scalar polynomial proposes a cut only. Its root
    // accuracy cannot grant a match. Keep the original outward control
    // and projection proofs on the restricted pieces.
    double controls[4]{};
    for (unsigned i=0;i<=s.degree;++i) {
        auto v=centre(s.controls[i]);
        controls[i]=(v[0]*d[0]+v[1]*d[1])-x;
    }
    for (int i=0;i<55;++i) {
        step<Cost::Interval>(w);
        double m=std::midpoint(lo,hi);
        if (m==lo || m==hi) break;
        double a=1-m;
        double h=a*controls[0]+m*controls[1],j=a*controls[1]+m*controls[2];
        double v=a*h+m*j;
        if (s.degree==3) v=a*v+m*(a*j+m*(a*controls[2]+m*controls[3]));
        if (v==0) return m;
        if ((v<0)!=reverse) lo=m; else hi=m;
    }
    return std::midpoint(lo,hi);
}

std::optional<Match> projected(Pieces const &p,Piece const &a,Piece const &b,bool rev,Point d,Work &w)
{
    if (d[0]==0 || d[1]==0) d=d[0]==0?Point{0,std::copysign(1.,d[1])}:Point{std::copysign(1.,d[0]),0};
    auto left=project(endpoint(a,false),d),right=project(endpoint(a,true),d);
    auto start=project(endpoint(b,rev),d),end=project(endpoint(b,!rev),d);
    if (std::max(left.hi,start.hi)>=std::min(right.lo,end.lo)) return {};
    Range x=a.range,y=b.range;
    auto mid=[](Interval i){return std::midpoint(i.lo,i.hi);};
    if (left.hi<start.lo) x.a=cut(p,x,false,d,mid(start),w);
    if (start.hi<left.lo) (rev?y.b:y.a)=cut(p,y,rev,d,mid(left),w);
    if (right.lo>end.hi) x.b=cut(p,x,false,d,mid(end),w);
    if (end.lo>right.hi) (rev?y.a:y.b)=cut(p,y,rev,d,mid(right),w);
    if (!(x.a<x.b && y.a<y.b)) return {};
    auto const &ea=p.segments[x.segment].arc,&eb=p.segments[y.segment].arc;
    if (ea && eb) {
        auto tau=arc_tube(frame(*ea,x,false),frame(*eb,y,rev),ea->circular && eb->circular,p.eps);
        if (tau<=p.eps) return Match{x,y,rev,false,Pairing::Angle,d,tau};
    }
    // Reuse an unchanged side of the restriction, including its
    // outward controls. Only a moved cut requires a fresh blossom.
    auto restrict=[&](Piece const &q,Range r) {
        return q.range.a==r.a && q.range.b==r.b?q:take(restrict_piece(p,r,w));
    };
    auto u=restrict(a,x),v=restrict(b,y);
    if (!ea && !eb && (p.segments[x.segment].degree>1 || p.segments[y.segment].degree>1)) {
        auto tau=paired_controls(u.bounds,v.bounds,rev);
        if (tau<=p.eps) return Match{x,y,rev,false,Pairing::Affine,d,tau};
    }
    auto bound=projection_tube(u,v,rev,d);
    if (bound && *bound<=p.eps) return Match{x,y,rev,false,Pairing::Projection,d,*bound};
    return {};
}
} // namespace

std::optional<double> Detail::projection_tube(Piece const &u,Piece const &v,bool rev,Point d,bool require_overlap)
{
    auto l=project(endpoint(u,false),d),r=project(endpoint(u,true),d);
    auto s=project(endpoint(v,rev),d),t=project(endpoint(v,!rev),d);
    if (require_overlap && std::max(l.hi,s.hi)>=std::min(r.lo,t.lo)) return {};
    Interval height=Interval::empty();
    for (auto h:{&u.bounds,&v.bounds}) for (auto q:h->points()) height=hull(height,project(q,{-d[1],d[0]}));
    auto transverse=difference(Interval(height.hi),Interval(height.lo));
    double bound=hypotenuse(transverse,max(abs(difference(l,s)),abs(difference(r,t))));
    if (!((d[0]==0 && std::abs(d[1])==1) || (d[1]==0 && std::abs(d[0])==1)))
        bound=take(divide(Interval(bound),take(norm(vector_box(d))))).hi;
    return bound;
}

namespace {
// A spanning band must contain at least one endpoint of either box.
// Skip expensive projection inversions for oblique line intersections when
// all four ends are beyond the tube even from the infinite opposing line.
bool remote_ends(Piece const &a,Piece const &b,double eps)
{
    auto d=b.directions.generators[0];
    auto limit=take(norm(d))*Interval(eps);
    for (bool end:{false,true}) {
        auto area=abs(cross(endpoint(a,end)-endpoint(b,false),d));
        if (!area.finite() || area.lo<=limit.hi) return false;
    }
    return true;
}

std::optional<Match> band(Pieces const &p,Piece const &a,Piece const &b,Work &w)
{
    auto const &x=p.segments[a.range.segment],&y=p.segments[b.range.segment];
    if (a.point || b.point) return {};
    if (!x.arc && !y.arc && x.degree==1 && y.degree==1 &&
        remote_ends(a,b,p.eps) && remote_ends(b,a,p.eps)) return {};
    for (bool rev:{false,true}) {
        if (x.arc || y.arc || x.degree>1 || y.degree>1) {
            // With a common half-length axis, any two oriented
            // generators are at most 120 degrees apart. Rule out the
            // wrong traversal before searching candidate axes.
            auto g=a.directions.generators[0],h=b.directions.generators[0];
            auto prod=dot(g,h);
            if (rev) prod=-prod;
            if (prod.negative() && (square(prod)*Interval(4)).lo>(norm_sq(g)*norm_sq(h)).hi) continue;
        }
        auto d=common_axis(a,b,rev,Projection::HalfLength);
        if (!d) continue;
        // A full angle pairing includes both pairs of endpoints.
        // A strictly greater gap can only skip that proposal.
        if (bool(x.arc)==bool(y.arc) && (!x.arc ||
            (box_gap(endpoint(a,false),endpoint(b,rev))<=p.eps &&
             box_gap(endpoint(a,true),endpoint(b,!rev))<=p.eps))) {
            double tau=x.arc?arc_tube(frame(*x.arc,a.range,false),frame(*y.arc,b.range,rev),
                                      x.arc->circular && y.arc->circular,p.eps)
                            :paired_controls(a.bounds,b.bounds,rev);
            if (tau<=p.eps) return Match{a.range,b.range,rev,false,x.arc?Pairing::Angle:Pairing::Affine,*d,tau};
        }
        if (auto m=projected(p,a,b,rev,*d,w)) return m;
        // A common cone with A ending where B starts (or vice versa)
        // permits short spanning restrictions on the two opposed tips.
        // Use an exact parameter suggestion only. Reprove the full tube.
        if (x.arc || y.arc || x.degree>1 || y.degree>1) for (bool end:{true,false}) {
            if (take(norm(endpoint(a,end)-endpoint(b,end==rev))).hi>p.eps/4) continue;
            auto tip=[](Piece const &v,bool at_end) {
                Range r=v.range;
                double s=at_end?r.b:r.a;
                // Next to zero the nearest number is so small that the square in
                // a derivative vanishes, and then no direction can be certified.
                double t=s+(at_end?-0x1p-52:0x1p-52);
                if (!(r.a<t && t<r.b)) t=std::nextafter(s,at_end?r.a:r.b);
                if (at_end) r.a=t; else r.b=t;
                return r;
            };
            auto u=tip(a,end),v=tip(b,end==rev);
            if (x.arc && y.arc) {
                double tau=arc_tube(frame(*x.arc,u,false),frame(*y.arc,v,rev),x.arc->circular && y.arc->circular,p.eps);
                if (tau<=p.eps) return Match{u,v,rev,false,Pairing::Angle,*d,tau};
            } else if (!x.arc && !y.arc) {
                double tau=paired_controls(take(restrict_piece(p,u,w)).bounds,take(restrict_piece(p,v,w)).bounds,rev);
                if (tau<=p.eps) return Match{u,v,rev,false,Pairing::Affine,*d,tau};
            }
        }
    }
    return {};
}

bool terminal(Pieces const &p,Piece const &a,Piece const &b,Terminal &r,Work &w)
{
    if (r.distances.lo>p.eps*.5) return true;
    auto const &ea=p.segments[a.range.segment].arc,&eb=p.segments[b.range.segment].arc;
    if (ea && eb && ea->circular && eb->circular) {
        double gap=std::max(radial_gap(*ea,*eb,a.bounds),radial_gap(*eb,*ea,b.bounds));
        if (gap>p.eps*.5) {
            r.distances.lo=gap;
            r.witness=Apart{gap};
            return true;
        }
    }
    auto shared=declared(p,a.range,b.range);
    if (shared) {
        if (auto d=common_axis(a,b,false,Projection::HalfLength)) {
            r.witness=Joint{*shared,*d};
            return true;
        }
    }
    if (int s=transverse(a,b)) {
        if (shared) {
            r.witness=Joint{*shared,{0,0},s};
            return true;
        }
        if (auto cross=crossing(p,a.range,b.range,s,w)) {
            r.witness=*cross;
            return true;
        }
    }
    if (r.distances.hi<=p.eps) {
        auto axis=common_axis(a,b,false,Projection::HalfLength);
        bool rev=!axis;
        if (rev) axis=common_axis(a,b,true,Projection::HalfLength);
        r.witness=Match{a.range,b.range,rev && bool(axis),!axis,Pairing::AllPairs,axis.value_or(Point(0,0)),r.distances.hi};
        return true;
    }
    if (auto m=band(p,a,b,w)) {
        r.witness=*m;
        return true;
    }
    if (a.bounds.radius<=p.eps/16 && b.bounds.radius<=p.eps/16) {
        // Here L<=eps/2 and U>eps. In particular U-L>eps/2. No
        // arithmetic slack estimate can justify a proximity exit.
        auto slack=(Interval(r.distances.hi)-Interval(r.distances.lo))
                  -(Interval(a.bounds.radius)+Interval(b.bounds.radius))*Interval(2);
        if (slack.hi>=p.eps/4) fail(Status::NumericalFailure,"pair arithmetic slack");
        fail(Status::NumericalFailure,"unproved pair at radius floor");
    }
    return false;
}
}

std::optional<Match> Detail::spanning_match(Pieces const &p,Range box_a,Range box_b,Range a,Range b,
                                           bool rev,Work &w)
{
    // Reprove the half-length projection over both full box hulls.
    // The two paired ranges need a fresh uniform tube on one traversal.
    auto x=restrict_piece(p,box_a,w),y=restrict_piece(p,box_b,w);
    for (auto status:{x.status,y.status}) if (status!=Status::Ok && status!=Status::Unsupported)
        throw Failure{status,"contact envelope restriction"};
    if (!x || !y) return {};
    auto d=common_axis(*x.value,*y.value,rev,Projection::HalfLength);
    if (!d) return {};
    auto u=take(restrict_piece(p,a,w)),v=take(restrict_piece(p,b,w));
    auto &ea=p.segments[a.segment].arc,&eb=p.segments[b.segment].arc;
    if (ea && eb) {
        auto tau=arc_tube(frame(*ea,a,false),frame(*eb,b,rev),ea->circular && eb->circular,p.eps);
        if (tau<=p.eps) return Match{a,b,rev,false,Pairing::Angle,*d,tau};
    } else if (!ea && !eb) {
        auto tau=paired_controls(u.bounds,v.bounds,rev);
        if (tau<=p.eps) return Match{a,b,rev,false,Pairing::Affine,*d,tau};
    }
    // In particular for mixed arc/polynomial pairs: the linear
    // interpolant of the difference stays inside the endpoint ball.
    // Bound its remainder by sup |difference''| / 8 in normalized
    // progress. Squaring the parameter rates also covers reversal.
    auto acc=u.second*square(Interval(a.b)-Interval(a.a))
            -v.second*square(Interval(b.b)-Interval(b.a));
    auto end=std::max(take(norm(endpoint(u,false)-endpoint(v,rev))).hi,
                      take(norm(endpoint(u,true)-endpoint(v,!rev))).hi);
    auto error=Interval(end)+take(norm(acc))*Interval(.125);
    if (error.hi<=p.eps) return Match{a,b,rev,false,Pairing::Affine,*d,error.hi};
    auto tube=projection_tube(u,v,rev,*d);
    if (tube && *tube<=p.eps) return Match{a,b,rev,false,Pairing::Projection,*d,*tube};
    return {};
}

Result<Cover> pair_cover(Pieces const &p,Work &w,bool replay)
{
    return checked([&] {
        Cover result;
        result.index=take(plan_pairs(p,w));
        // Exact shared anchors with many rays. Do not materialize O(n²)
        // subdivisions and contacts for a single node. The thresholds
        // enable an optimization only. All other pairs take the usual path.
        auto n=p.segments.size();
        if (result.index.pending.size()>=4096 && result.index.pending.size()>12*n) {
            std::vector<size_t> ends;
            auto point=[&](size_t i){return p.segments[i/2].controls[i%2];};
            for (size_t i=0;i<2*n;++i) {
                poll(w);
                auto &s=p.segments[i/2];
                if (s.arc || s.degree!=1 || s.point) continue;
                auto q=point(i);
                if (q.x.width()==0 && q.y.width()==0) append(ends,i,w);
            }
            auto key=[&](size_t i){auto q=point(i);return std::pair{q.x.lo,q.y.lo};};
            std::sort(ends.begin(),ends.end(),[&](auto a,auto b){
                poll(w);
                return std::pair{key(a),a}<std::pair{key(b),b};
            });
            for (size_t i=0,j;i<ends.size();i=j) {
                for (j=i+1;j<ends.size() && key(ends[i])==key(ends[j]);++j) poll(w);
                if (j-i<32) continue;
                if (result.centres.empty()) {
                    take(w.reserve(2*n,sizeof(size_t)));
                    result.centres.assign(2*n,SIZE_MAX);
                }
                for (size_t k=i;k<j;++k) result.centres[ends[k]]=ends[i];
            }
        }
        tile(p,result.index,result.leaves,p.eps/16,terminal,w,&result,replay);
        return result;
    });
}
} // namespace Proof::GK

// SPDX-License-Identifier: GPL-2.0-or-later
#include "arc-repair.h"
#include "event-detail.h"
#include <2geom/elliptical-arc.h>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Proof::GK::Detail {
namespace {
using I=Interval;
[[noreturn]] void refuse(char const *why) { fail(Status::Unsupported,why); }
int sign(I x)
{
    if (!x.finite() || x.contains(0)) refuse("singular or uncertain arc repair");
    return x.positive()?1:-1;
}
int hand(DecodedArc const &e) { return sign(cross(e.u,e.v)); }
int turn(DecodedArc const &e) { return hand(e)*sign(e.theta_b-e.theta_a); }
double mid(I x)
{
    if (!x.finite()) refuse("nonfinite repaired arc");
    return std::midpoint(x.lo,x.hi);
}
IPoint polar(DecodedArc const &e,I phase)
{
    auto sc=take(det_sincos(phase));
    return e.u*sc.cos+e.v*sc.sin;
}

// L' is computed in the source phase frame, even for a negative determinant.
// All endpoints, including intermediate anchors, are the actual stored bits.
DecodedArc moved(DecodedArc e,IPoint a,IPoint b,IPoint p,IPoint q)
{
    int before=hand(e);
    auto chord=b-a;
    if (e.circular) {
        auto len=norm_sq(chord);
        if (!len.positive()) refuse("uncertain circular chord");
        auto re=take(divide(dot(chord,q-p),len));
        auto im=take(divide(cross(chord,q-p),len));
        auto act=[&](IPoint z) { return IPoint{re*z.x-im*z.y,im*z.x+re*z.y}; };
        e.c=p+act(e.c-a);
        e.u=act(e.u);
        e.v=act(e.v);
    } else {
        auto det=cross(e.u,e.v);
        auto inverse=[&](IPoint z) {
            return IPoint{take(divide(cross(z,e.v),det)),take(divide(cross(e.u,z),det))};
        };
        auto h=inverse(chord);
        auto len=norm_sq(h);
        if (!len.positive()) refuse("uncertain elliptic chord");
        auto d=p-a,delta=(q-b)-d;
        e.c=e.c+d+delta*take(divide(dot(inverse(e.c-a),h),len));
        e.u=e.u+delta*take(divide(h.x,len));
        e.v=e.v+delta*take(divide(h.y,len));
    }
    if (before!=hand(e)) refuse("reversed elliptic repair");
    return e;
}

// Proposal only. Diagonalize L L^T on rounded columns. Near equal axes
// even an ill-determined eigenvector is harmless only if both readbacks pass.
ArcTo propose(DecodedArc const &e)
{
    auto u=centre(e.u),v=centre(e.v);
    double a=u[0]*u[0]+v[0]*v[0],d=u[1]*u[1]+v[1]*v[1],b=u[0]*u[1]+v[0]*v[1];
    double x,y,angle=0;
    if (e.circular) {
        x=y=std::sqrt(u[0]*u[0]+u[1]*u[1]);
    } else if (b==0) {
        x=std::sqrt(a);
        y=std::sqrt(d);
    } else {
        x=std::sqrt(.5*(a+d+std::sqrt((a-d)*(a-d)+4*b*b)));
        if (!(x>0)) refuse("collapsed ellipse axis");
        y=std::abs(u[0]*v[1]-u[1]*v[0])/x;
        angle=mid(take(divide(take(det_atan2(I(2*b),I(a-d)))*I(90),pi_interval())));
    }
    if (!(x>0 && y>0 && std::isfinite(x) && std::isfinite(y))) refuse("invalid ellipse axes");
    return {x,y,angle,false,turn(e)>0};
}

bool bits(Point a,Point b)
{
    for (int i:{0,1}) if (std::bit_cast<uint64_t>(a[i])!=std::bit_cast<uint64_t>(b[i])) return false;
    return true;
}

DecodedArc cached(Point a,Point b,ArcTo const &r)
{
    // Same radian conversion as SVGPathParser. Capture the double matrix
    // Ellipse::pointAt multiplies by and the phase law of AngleInterval.
    Geom::EllipticalArc arc(a,r.rx,r.ry,Geom::rad_from_deg(r.degrees),r.large_arc,r.sweep,b);
    if (arc.isChord() || !bits(arc.pointAt(0),a) || !bits(arc.pointAt(1),b))
        refuse("lib2geom lost arc incidence");
    auto m=arc.unitCircleTransform();
    I start(arc.initialAngle().radians0());
    I delta(arc.sweep()?arc.angularExtent():-arc.angularExtent());
    return {{I(m[4]),I(m[5])},{I(m[0]),I(m[1])},{I(m[2]),I(m[3])},start,start+delta};
}

struct Frame { IPoint radial,tangent; I angle; };
Frame frame(DecodedArc const &e)
{
    auto sc=take(det_sincos(e.theta_a));
    auto span=e.theta_b-e.theta_a;
    return {e.u*sc.cos+e.v*sc.sin,(e.v*sc.cos-e.u*sc.sin)*I(sign(span)),abs(span)};
}

// Parameter t is identical on both curves. First use a common angle at
// t*span, then pay |delta span| times an upper derivative bound. Expanding
// about t=0 avoids losing the centre cancellation of very short subarcs.
// |cos x - 1| <= min(2,x^2/2), |sin x| <= min(1,|x|). The cache may
// override the endpoint bits, so also cover its analytic one-sided limit.
double discrepancy(DecodedArc const &intent,DecodedArc const &actual,Point start)
{
    if (turn(intent)!=turn(actual)) refuse("arc readback direction");
    auto a=frame(intent),b=frame(actual);
    auto dr=take(norm(a.radial-b.radial)),ds=take(norm(a.tangent-b.tangent));
    auto limit=take(norm((actual.c+b.radial)-vector_box(start)));
    auto phase=abs(a.angle-b.angle)*(take(norm(b.radial))+take(norm(b.tangent)));
    auto error=limit+dr*min(I(2),square(a.angle)*I(.5))+ds*min(I(1),a.angle)+phase;
    if (!error.finite()) refuse("nonfinite arc discrepancy");
    return error.hi;
}

// The intent goes exactly through both stored endpoints (the repair
// maps the chord to that chord). Bound the error of linear interpolation
// of the DIFFERENCE by sup |difference''| / 8 on [0,1]. For positive
// phase spans a,b, the second derivatives use the same rotated frames
// as above, scaled by -a^2 and -b^2. Change frame at common phase, then
// change phase by at most |a-b|. Include both analytic cache limits even
// when pointAt substitutes the stored bits at an endpoint.
double anchored(DecodedArc const &intent,DecodedArc const &actual,Point start,Point end)
{
    if (turn(intent)!=turn(actual)) refuse("arc readback direction");
    auto a=frame(intent),b=frame(actual);
    auto l=take(norm((actual.c+b.radial)-vector_box(start)));
    auto r=take(norm((actual.c+polar(actual,actual.theta_b))-vector_box(end)));
    auto x=square(a.angle),y=square(b.angle);
    auto u=take(norm(a.radial*x-b.radial*y)),v=take(norm(a.tangent*x-b.tangent*y));
    auto phase=y*abs(a.angle-b.angle)*(take(norm(b.radial))+take(norm(b.tangent)));
    auto cost=max(l,r)+(take(norm({u,v}))+phase)*I(.125);
    if (!cost.finite()) refuse("nonfinite endpoint discrepancy");
    return cost.hi;
}

struct Anchor { I theta; IPoint original; Point stored; double error; };
}

double written_arc_error(DecodedArc const &intent, DecodedArc const &svg, Point a, Point b, ArcTo const &r)
{
    // Unlike an emission repair, the written arc may have moved BOTH ends.
    auto start = take(norm(intent.c + frame(intent).radial - vector_box(a)));
    auto error = std::max(discrepancy(intent, svg, a), discrepancy(intent, cached(a, b, r), a));
    return (start + Interval(error)).hi;
}

void bias_arc(Emitted &part,ArcReadback &old,int direction,double eps,Work &w)
{
    step<Cost::Interval>(w);
    auto &g=part.geometry;
    auto &r=std::get<ArcTo>(g.command.controls);
    // On a minor arc, scaling both radii up turns the initial tangent
    // towards the chord, down turns it away. This only suggests a candidate.
    // Short parts have a proportionally smaller angular response.
    double factor=1+direction*(abs(old.svg.theta_b-old.svg.theta_a).hi<.25?0x1p-39:0x1p-43);
    r.rx*=factor;
    r.ry*=factor;
    auto svg=take(decode_arc({g.start,g.command.end,r.rx,r.ry,r.degrees,r.large_arc,r.sweep,{}},eps));
    auto cache=cached(g.start,g.command.end,r);
    // Compose two equal-parameter comparisons. The original readback
    // remains charged. Pay the entire SVG change from arithmetic, and
    // include the new cache discrepancy in the readback limit.
    auto &c=part.cost;
    c.arithmetic=up(c.arithmetic+discrepancy(old.svg,svg,g.start));
    c.decoded=up(c.decoded+discrepancy(svg,cache,g.start));
    old={svg,cache};
    part.reused=false;
}

ArcParts repair_arc(DecodedArc const &e,Range range,IPoint a,IPoint b,Point start,Point end,
                    ArcTo const *reuse,double eps,Work &w)
{
    ArcParts out{};
    auto initial=take(angle_at(e,range.a)),final=take(angle_at(e,range.b));
    auto sweep=final-initial;
    sign(sweep);
    auto limit=take(divide(pi_interval()*I(2),I(3)));
    unsigned n=1;
    while (abs(sweep).hi/n>limit.lo && n<4) n*=2;
    if (abs(sweep).hi/n>limit.lo) refuse("uncertified arc split");

    auto p=vector_box(start),q=vector_box(end);
    double v=std::max(distance(a,p),distance(b,q));
    if (!(v<=2*eps)) refuse("arc endpoint move exceeds weld");
    auto scale=e.circular?take(divide(I(2),take(sqrt(I(3))))):I(1);
    // If even the endpoint comparison fails, try shorter chords.
    // Always recompute from the original source on the same ledger.
    for (;;n*=2) {
        out.count=n;
        out.reused=reuse && n==1;
        Anchor left{initial,a,start,0};
        for (unsigned j=1;j<=n;++j) {
            step<Cost::Interval>(w);
            double f=double(j)/n;
            Anchor right{final,b,end,0};
            if (j<n) {
                right.theta=initial*I(1-f)+final*I(f);
                right.original=e.c+polar(e,right.theta);
                auto point=right.original+(p-a)*I(1-f)+(q-b)*I(f);
                right.stored=centre(point);
                right.error=distance(point,vector_box(right.stored));
            }
            if (left.stored==right.stored) {
                // D2 would flag a line here. An SVG arc with these ends
                // vanishes even before D2. Allow the same one repartition.
                w.site.constant=true;
                refuse("collapsed arc part");
            }
            DecodedArc intent=e;
            intent.theta_a=left.theta;
            intent.theta_b=right.theta;
            if (!out.reused)
                intent=moved(intent,left.original,right.original,vector_box(left.stored),vector_box(right.stored));
            ArcTo r=out.reused?*reuse:propose(intent);
            auto svg=take(decode_arc({left.stored,right.stored,r.rx,r.ry,r.degrees,r.large_arc,r.sweep,{}},eps));
            auto cache=cached(left.stored,right.stored,r);
            Movement cost{};
            cost.move=v==0?0:(scale*I(v)).hi;
            double err=std::max(left.error,right.error);
            cost.arithmetic=err==0?0:(scale*I(err)).hi;
            cost.decoded=std::max(discrepancy(intent,svg,left.stored),discrepancy(intent,cache,left.stored));
            if (cost.decoded>eps/16) {
                cost.decoded=std::min(cost.decoded,std::max(anchored(intent,svg,left.stored,right.stored),
                                                           anchored(intent,cache,left.stored,right.stored)));
                if (cost.decoded>eps/16 && !out.reused && n<4) break;
            }
            out.parts[j-1]={{left.stored,{right.stored,r}},{double(j-1)/n,f},cost,{svg,cache}};
            left=right;
            if (j==n) return out;
        }
    }
}
} // namespace Proof::GK::Detail

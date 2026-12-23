// SPDX-License-Identifier: GPL-2.0-or-later
#include "pieces.h"
#include "api.h"
#include "checked.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;
using Net=std::array<IPoint,4>;
bool zero(Interval v) { return v.lo==0 && v.hi==0; }
bool same(Point a,Point b) { return a[0]==b[0] && a[1]==b[1]; }
bool valid(Range r) { return 0<=r.a && r.a<r.b && r.b<=1; }
void require_finite(IPoint p)
{
    if (!p.x.finite() || !p.y.finite()) fail(Status::NumericalFailure,"nonfinite restriction");
}

Interval mix(Interval a,Interval b,double t)
{
    if (t==0) return a;
    if (t==1) return b;
    if (a.lo==a.hi && b.lo==a.lo && b.hi==a.hi) return a;
    return intersection(a*(Interval(1)-Interval(t))+b*Interval(t),hull(a,b));
}

// Blossom with n-i copies of a, i of b. Always start at the source net.
Net restrict_net(Net const &source,unsigned n,Range r)
{
    if (r.a==0 && r.b==1) return source;
    Net out{};
    for (unsigned i=0;i<=n;++i) {
        Net p=source;
        for (unsigned j=0;j<n;++j) {
            double t=j<n-i?r.a:r.b;
            for (unsigned l=0;l<n-j;++l)
                p[l]={mix(p[l].x,p[l+1].x,t),mix(p[l].y,p[l+1].y,t)};
        }
        out[i]=p[0];
    }
    return out;
}

void generator(Piece &p,IPoint g)
{
    require_finite(g);
    if (!zero(g.x) || !zero(g.y)) p.directions.generators[p.directions.count++]=g;
}

void polynomial(Piece &p,Segment const &s)
{
    unsigned n=s.degree;
    auto controls=restrict_net(s.controls,n,p.range);
    p.bounds=take(bound_controls({controls.data(),s.point?1:n+1}));
    p.point=s.point;
    if (s.point) return;
    Net first{},second{};
    for (unsigned i=0;i<n;++i) {
        first[i]=s.first[i];
        if (i) second[i-1]=(first[i]-first[i-1])*Interval(n-1);
    }
    first=restrict_net(first,n-1,p.range);
    p.first=first[0];
    for (unsigned i=0;i<n;++i) {
        generator(p,first[i]);
        p.first=combined(p.first,first[i]);
    }
    if (n>1) {
        second=restrict_net(second,n-2,p.range);
        p.second=second[0];
        if (n==3) p.second=combined(p.second,second[1]);
        p.curvature_numerator=cross(p.first,p.second);
    }
}

void conic(Piece &p,Segment const &s)
{
    auto const &e=*s.arc;
    auto rate=e.theta_b-e.theta_a;
    auto a=take(angle_at(e,p.range.a)),b=take(angle_at(e,p.range.b));
    auto span=rate*(Interval(p.range.b)-Interval(p.range.a));
    if (!span.finite() || abs(span).hi>=2 || rate.contains(0))
        fail(Status::Unsupported,"split arc before tangent hull");
    auto radial=[&](SinCos sc) { return e.u*sc.cos+e.v*sc.sin; };
    auto tangent=[&](SinCos sc) { return (e.v*sc.cos-e.u*sc.sin)*rate; };
    auto start=take(det_sincos(a)),end=take(det_sincos(b));
    auto mid=take(det_sincos((a+b)*Interval(.5)));
    auto cosine=take(det_sincos(span*Interval(.5))).cos;
    if (!cosine.positive()) fail(Status::NumericalFailure,"arc tangent denominator");
    std::array<IPoint,3> h{
        p.range.a==0?s.controls[0]:e.c+radial(start),
        e.c+radial(mid)*take(divide(Interval(1),cosine)),
        p.range.b==1?s.controls[1]:e.c+radial(end)};
    p.bounds=take(bound_controls(h));
    generator(p,tangent(start));
    generator(p,tangent(end));
    auto full=take(det_sincos(hull(a,b)));
    p.first=tangent(full);
    p.second=radial(full)*(-square(rate));
    p.curvature_numerator=cross(e.u,e.v)*square(rate)*rate;
}

Piece restrict_source(Segment const &s,Range range,Work &w)
{
    take(w.charge(Cost::Interval));
    take(w.depth(range.depth));
    Piece p{};
    p.range=range;
    if (s.arc) conic(p,s);
    else polynomial(p,s);
    require_finite(p.first);
    require_finite(p.second);
    if (!p.curvature_numerator.finite() || (!p.point && !p.directions.count))
        fail(Status::NumericalFailure,"uncertified derivative bounds");
    return p;
}

void include(Pieces &out,IPoint p)
{
    require_finite(p);
    out.magnitude=std::max({out.magnitude,abs(p.x).hi,abs(p.y).hi});
}

void initial(Pieces &out,Range range,Work &w)
{
    auto const &s=out.segments[range.segment];
    if (s.arc) {
        auto span=(s.arc->theta_b-s.arc->theta_a)*(Interval(range.b)-Interval(range.a));
        if (!span.finite()) fail(Status::NumericalFailure,"arc span");
        if (abs(span).hi>=2) {
            auto halves=take(bisect(range,w));
            for (auto half:halves) initial(out,half,w);
            return;
        }
    }
    auto p=restrict_source(s,range,w);
    include(out,p.bounds.box);
    if (out.magnitude>0x1p20) fail(Status::Unsupported,"workspace hull not certified");
    take(w.charge(Cost::Edge));
    append(out.initial,std::move(p),w);
}

void add(Pieces &out,SourceRef ref,Point start,Command const &cmd,Geom::Affine const &m,Work &w)
{
    take(w.charge(Cost::Interval));
    Segment s{};
    s.source=ref;
    std::array<Point,4> v{start};
    if (auto arc=std::get_if<ArcTo>(&cmd.controls)) {
        auto decoded=take(decode_svg_segment({start,cmd.end,arc->rx,arc->ry,arc->degrees,
                                              arc->large_arc,arc->sweep,m},out.eps));
        if (std::holds_alternative<std::monostate>(decoded)) return;
        if (auto e=std::get_if<DecodedArc>(&decoded)) {
            if (cross(e->u,e->v).contains(0) || (e->theta_b-e->theta_a).contains(0))
                fail(Status::Unsupported,"uncertified arc direction");
            s.arc=*e;
            include(out,e->c); include(out,e->u); include(out,e->v);
        }
    } else if (auto q=std::get_if<Point>(&cmd.controls)) {
        v[s.degree++]=*q;
    } else if (auto cubic=std::get_if<std::array<Point,2>>(&cmd.controls)) {
        for (auto q:*cubic) v[s.degree++]=q;
    }
    v[s.degree]=cmd.end;
    s.point=!s.arc;
    for (unsigned j=0;j<=s.degree;++j) {
        auto p=take(page_point(v[j],m));
        s.controls[j]=p;
        include(out,p);
        // Equal source coordinates imply an exact zero even if the identical
        // transformed values have a nonzero enclosure width.
        if (j && !same(v[j-1],v[j])) {
            s.point=false;
            s.first[j-1]=(p-s.controls[j-1])*Interval(s.degree);
        }
    }
    auto knots=take(initial_knots(s,w));
    size_t id=out.segments.size();
    append(out.segments,std::move(s),w);
    for (unsigned i=1;i<knots.count;++i) initial(out,{id,knots.t[i-1],knots.t[i]},w);
}
}

Result<Piece> restrict_piece(Pieces const &p,Range r,Work &w)
{
    return checked([&] {
        take(numeric_environment());
        if (!valid(r) || r.segment>=p.segments.size()) fail(Status::InvalidInput,"source range");
        auto const &s=p.segments[r.segment];
        if (!s.degree || s.degree>3) fail(Status::InvalidInput,"source degree");
        return restrict_source(s,r,w);
    });
}

Result<std::array<Range,2>> bisect(Range r,Work &w)
{
    return checked([&] {
        if (!valid(r)) fail(Status::InvalidInput,"bisection range");
        if (r.depth>=w.limits.depth) fail(Status::LimitExceeded,"subdivision depth");
        take(w.depth(++r.depth));
        auto mid=std::midpoint(r.a,r.b);
        if (!(r.a<mid && mid<r.b)) fail(Status::NumericalFailure,"stalled parameter split");
        return std::array<Range,2>{{{r.segment,r.a,mid,r.depth},{r.segment,mid,r.b,r.depth}}};
    });
}

Result<Pieces> make_pieces(InputSet const &input,double eps,Work &w)
{
    return checked([&] {
        take(validate_input(input,w));
        if (!std::isfinite(eps) || eps<take(numeric_floor(0)))
            fail(Status::Unsupported,"piece epsilon below floor");
        Pieces out;
        out.eps=eps;
        for (size_t i=0;i<input.operands.size();++i) {
            auto const &op=input.operands[i];
            take(w.poll());
            for (size_t j=0;j<op.paths.size();++j) {
                auto const &path=op.paths[j];
                Point start=path.start;
                include(out,take(page_point(start,op.to_kernel)));
                for (size_t k=0;k<path.commands.size();++k) {
                    auto const &cmd=path.commands[k];
                    add(out,{i,j,k,op.tag},start,cmd,op.to_kernel,w);
                    start=cmd.end;
                }
                if ((!op.cutter || path.closed) && !same(start,path.start)) {
                    SourceRef ref{i,j,path.commands.size(),op.tag};
                    ref.kind=SourceKind::ImplicitClose;
                    add(out,ref,start,{path.start},op.to_kernel,w);
                }
                take(w.poll());
            }
        }
        if (eps<take(numeric_floor(out.magnitude))) fail(Status::Unsupported,"recheck generated magnitude floor");
        return out;
    });
}
} // namespace Proof::GK

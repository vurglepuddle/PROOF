// SPDX-License-Identifier: GPL-2.0-or-later
#include "api.h"
#include "dd.h"
#include <algorithm>
#include <cmath>

namespace Proof::GK {
namespace {
using Check = Result<bool>;
Check invalid(char const *message) { return Check::failure(Status::InvalidInput,message); }
bool finite(Point p) { return std::isfinite(p[0]) && std::isfinite(p[1]); }

Check command(Command const &c, Geom::Affine const &m)
{
    if (auto p=page_point(c.end,m); !p) return Check::failure(p.status,p.detail);
    if (auto q=std::get_if<Point>(&c.controls)) {
        if (auto p=page_point(*q,m); !p) return Check::failure(p.status,p.detail);
    } else if (auto cubic=std::get_if<std::array<Point,2>>(&c.controls)) {
        for (auto control:*cubic)
            if (auto p=page_point(control,m); !p) return Check::failure(p.status,p.detail);
    } else if (auto arc=std::get_if<ArcTo>(&c.controls)) {
        if (!std::isfinite(arc->rx) || !std::isfinite(arc->ry) || !std::isfinite(arc->degrees))
            return invalid("nonfinite arc");
    }
    return Check::success(true);
}

bool valid_source(SourceRef const &r, InputSet const &s)
{
    if (!(r.progress0>=0 && r.progress0<r.progress1 && r.progress1<=1) ||
        r.operand>=s.operands.size() || !(0<=r.t0 && r.t0<=r.t1 && r.t1<=1)) return false;
    auto const &op=s.operands[r.operand];
    if (r.tag!=op.tag || r.path>=op.paths.size()) return false;
    auto count=op.paths[r.path].commands.size();
    if (r.kind==SourceKind::ImplicitClose)
        return r.segment==count && (!op.cutter || op.paths[r.path].closed) && r.t0<r.t1;
    if (r.kind==SourceKind::GapBridge) return op.cutter && r.segment<count;
    if (r.kind>SourceKind::DashEnd || r.segment>=count) return false;
    return r.t0<r.t1 || (r.kind!=SourceKind::Original && r.map);
}

template<class T> Outcome<T> pending(char const *stage, Work &work)
{
    auto check=work.poll();
    Diagnostics d;
    d.work=work.counts();
    d.stage=stage;
    d.predicate=check ? "not implemented" : check.detail;
    return {Result<T>::failure(check ? Status::Unsupported : check.status,d.stage+": "+d.predicate),std::move(d)};
}
}

Result<IPoint> page_point(Point p, Geom::Affine const &m)
{
    using R = Result<IPoint>;
    if (auto env=numeric_environment(); !env) return R::failure(env.status,env.detail);
    if (!finite(p)) return R::failure(Status::InvalidInput,"nonfinite point");
    // Identity. Keep the DD route when two_product would widen a tiny product.
    auto ordinary=[](double x) { return !x || std::abs(x)>=0x1p-970; };
    if (m[0]==1 && m[1]==0 && m[2]==0 && m[3]==1 && m[4]==0 && m[5]==0 &&
        ordinary(p[0]) && ordinary(p[1])) {
        if (std::max(std::abs(p[0]),std::abs(p[1]))>0x1p20)
            return R::failure(Status::InvalidInput,"page coordinate outside workspace");
        return R::success({Interval(p[0]),Interval(p[1])});
    }
    auto coordinate=[&](unsigned i) {
        auto x=dd_multiply({p[0]},{m[i]}), y=dd_multiply({p[1]},{m[i+2]});
        if (!x || !y) return Interval::empty();
        auto sum=dd_add(*x.value,*y.value);
        if (!sum) return Interval::empty();
        auto z=dd_add(*sum.value,{m[i+4]});
        return z ? enclosure(*z.value) : Interval::empty();
    };
    IPoint out{coordinate(0),coordinate(1)};
    for (auto t : {out.x,out.y}) {
        if (!t.finite()) return R::failure(Status::Unsupported,"unbounded point transform");
        if (abs(t).hi>0x1p20) return R::failure(Status::InvalidInput,"page coordinate outside workspace");
    }
    return R::success(out);
}

Check validate_input(InputSet const &s, Work &work)
{
    if (auto check=work.poll(); !check) return check;
    if (auto scale=page_scale(s); !scale) return Check::failure(scale.status,scale.detail);
    for (auto const &op:s.operands) {
        if (auto check=work.charge(Cost::Interval); !check) return check;
        auto const &m=op.to_kernel;
        if (op.rule>FillRule::EvenOdd) return invalid("invalid fill rule");
        for (unsigned i=0;i<6;++i) if (!std::isfinite(m[i])) return invalid("nonfinite operand transform");
        auto det=Interval(m[0])*Interval(m[3])-Interval(m[1])*Interval(m[2]);
        if (!det.finite() || det.contains(0)) return Check::failure(Status::Unsupported,"uncertified operand transform");
        for (auto const &path:op.paths) {
            if (auto check=work.charge(Cost::Interval); !check) return check;
            if (auto p=page_point(path.start,m); !p) return Check::failure(p.status,p.detail);
            if (!path.nodes.empty() && path.nodes.size()-1!=path.commands.size()) return invalid("node count");
            for (auto n:path.nodes) {
                if (auto check=work.poll(); !check) return check;
                if (n>Node::Auto) return invalid("invalid node");
            }
            for (auto const &c:path.commands) {
                if (auto check=work.charge(Cost::Interval); !check) return check;
                if (auto check=command(c,m); !check) return check;
            }
        }
    }
    return Check::success(true);
}

Check validate_options(PathfinderOptions const &o, PathfinderOp op, size_t n)
{
    if (op<PathfinderOp::Unite || op>PathfinderOp::Outline || n==0) return invalid("invalid Pathfinder request");
    if ((op==PathfinderOp::Merge || !o.paint_class.empty()) && o.paint_class.size()!=n)
        return invalid("missing paint classes");
    if ((o.drop_unpainted || !o.has_fill.empty()) && o.has_fill.size()!=n)
        return invalid("missing fill presence");
    if (!o.see_through.empty() && (o.see_through.size()!=n || op<PathfinderOp::Divide || op>PathfinderOp::Crop))
        return invalid("unusable paint opacity");
    return Check::success(true);
}

Check validate_shape(Shape const &s, InputSet const &inputs, Work &work)
{
    if (auto check=work.poll(); !check) return check;
    if (s.paint_owner && *s.paint_owner>=inputs.operands.size()) return invalid("paint owner");
    for (size_t i=0;i<s.covering.size();++i) {
        if (auto check=work.charge(Cost::Interval); !check) return check;
        if (s.covering[i]>=inputs.operands.size() || (i && s.covering[i-1]>=s.covering[i]))
            return invalid("coverage order");
    }
    for (size_t i=0;i<s.visible.size();++i) {
        if (auto check=work.charge(Cost::Interval); !check) return check;
        if (!std::binary_search(s.covering.begin(),s.covering.end(),s.visible[i]) || (i && s.visible[i-1]>=s.visible[i]))
            return invalid("visible order");
    }
    for (auto const &c:s.contours) {
        if (auto check=work.charge(Cost::Interval); !check) return check;
        if (!s.geometry || c.edges.empty() || c.kind>ContourKind::Open) return invalid("contour geometry");
        if (c.nodes.size()!=c.edges.size()+(c.kind==ContourKind::Open)) return invalid("contour nodes");
        for (auto n:c.nodes) {
            if (auto check=work.poll(); !check) return check;
            if (n>Node::Auto) return invalid("invalid output node");
        }
        if ((c.kind==ContourKind::Open && c.parent) || (c.kind==ContourKind::Hole && !c.parent))
            return invalid("contour parent");
        size_t ancestors=0;
        for (auto child=&c; child->parent; ) {
            if (auto check=work.charge(Cost::Interval); !check) return check;
            if (*child->parent>=s.contours.size() || ++ancestors>=s.contours.size()) return invalid("parent cycle or index");
            auto parent=&s.contours[*child->parent];
            if (parent->kind==ContourKind::Open || parent->kind==child->kind) return invalid("contour nesting");
            child=parent;
        }
        if (s.provenance && c.span_vertices.size()!=c.spans.size()+1) return invalid("span vertex count");
        if (c.span_begin.size()!=c.edges.size()+1 || c.source_begin.size()!=c.spans.size()+1 ||
            c.span_begin.front()!=0 || c.span_begin.back()!=c.spans.size() ||
            c.source_begin.front()!=0 || c.source_begin.back()!=c.sources.size()) return invalid("span sentinel");
        for (size_t i=0;i<c.edges.size();++i) {
            if (auto check=work.charge(Cost::Interval); !check) return check;
            if (c.edges[i].primitive>=s.geometry->size()) return invalid("primitive index");
            auto const &p=(*s.geometry)[c.edges[i].primitive];
            if (auto start=page_point(p.start,{}); !start) return Check::failure(start.status,start.detail);
            if (auto check=command(p.command,{}); !check) return check;
            auto end=c.span_begin[i+1];
            if (end<=c.span_begin[i] || end>c.spans.size()) return invalid("span range");
            double t=0;
            for (size_t j=c.span_begin[i];j<end;++j) {
                if (auto check=work.charge(Cost::Interval); !check) return check;
                auto const &span=c.spans[j];
                if (span.from!=t || !(span.to>t && span.to<=1)) return invalid("span gap or overlap");
                t=span.to;
                auto stop=c.source_begin[j+1];
                if (stop<=c.source_begin[j] || stop>c.sources.size()) return invalid("source range");
                for (size_t k=c.source_begin[j];k<stop;++k) {
                    if (auto check=work.charge(Cost::Interval); !check) return check;
                    if (!valid_source(c.sources[k],inputs)) return invalid("invalid source");
                }
            }
            if (t!=1) return invalid("incomplete primitive");
        }
    }
    return Check::success(true);
}

Outcome<Shape> outline_stroke(InputSet const &, StrokeSpec const &, Tolerances const &, Limits l, CancelToken const &c)
{ Work w(l,c); return pending<Shape>("outline_stroke",w); }
Outcome<Shape> offset_path(InputSet const &, OffsetSpec const &, Tolerances const &, Limits l, CancelToken const &c)
{ Work w(l,c); return pending<Shape>("offset_path",w); }

Outcome<Hit> BuilderSession::hit(Point,double,Work &w) const { return pending<Hit>("hit",w); }
Outcome<std::vector<size_t>> BuilderSession::marquee(Point,Point,Work &w) const
{ return pending<std::vector<size_t>>("marquee",w); }
Outcome<Shape> BuilderSession::outline(Faces,Work &w) const { return pending<Shape>("outline",w); }
Outcome<bool> BuilderSession::merge(Faces,size_t,Work &w) { return pending<bool>("merge",w); }
Outcome<bool> BuilderSession::erase_faces(Faces,Work &w) { return pending<bool>("erase_faces",w); }
Outcome<bool> BuilderSession::erase_edge(size_t,Work &w) { return pending<bool>("erase_edge",w); }
Outcome<uint64_t> BuilderSession::checkpoint(Work &w) const { return pending<uint64_t>("checkpoint",w); }
Outcome<bool> BuilderSession::restore(uint64_t,Work &w) { return pending<bool>("restore",w); }
Outcome<PathfinderResult> BuilderSession::extract(PathfinderOptions const &,Tolerances const &,Work &w) const
{ return pending<PathfinderResult>("extract",w); }
} // namespace Proof::GK

// SPDX-License-Identifier: GPL-2.0-or-later
#include "map-detail.h"

namespace Proof::GK {
using namespace Detail;
namespace {
template<class T> Outcome<T> finish(Result<T> r,Diagnostics d,Work &w)
{
    d.work=w.counts();
    if (!r) d.predicate=r.detail;
    else {
        if constexpr (std::is_same_v<T,Shape>) {
            if (r.value->contours.empty()) r.status=Status::OkEmpty;
        } else if (r.value->shapes.empty()) r.status=Status::OkEmpty;
        d.stage="complete";
    }
    return {std::move(r),std::move(d)};
}
bool retry(std::string const &stage)
{
    // Admission, vertex diameter, bundle spread and movement caps are final.
    return stage=="cover" || stage=="contacts" || stage=="strict map" ||
           stage=="revoked strict map" || stage=="orders" || stage=="walks" ||
           stage=="nesting" || stage=="area" || stage=="contours";
}
}

Result<Interval> source_range(Map const &a,SourceRef const &ref,Interval x,bool inverse,Work &w)
{
    if (!a) return Result<Interval>::failure(Status::InvalidInput,"missing source map");
    return source_range(a->p,ref,x,inverse,w);
}

Outcome<PathfinderResult> pathfinder(Map const &a,PathfinderOp op,PathfinderOptions const &o,
                                    Tolerances const &t,Limits l,CancelToken const &c)
{
    Work w(l,c);
    Diagnostics d;
    d.stage="pathfinder";
    auto result=checked([&] {
        take(w.poll());
        if (!a) fail(Status::InvalidInput,"missing Pathfinder map");
        take(validate_options(o,op,a->input->operands.size()));
        auto b=take(admit(t,{a->p.magnitude,a->evidence.sigma}));
        if (b.eps!=a->p.eps) fail(Status::InvalidInput,"weld differs from certified map");
        take(w.reserve(a->evidence.collapses.size(),sizeof(Collapse)+sizeof(SourceRef)));
        take(w.reserve(a->evidence.unwitnessed_components.size(),sizeof(size_t)));
        d=a->evidence;
        d.requested_eps=t.eps;
        return extract(a,op,o,d,w);
    });
    return finish(std::move(result),std::move(d),w);
}

Outcome<Shape> boolean(InputSet const &in,BoolOp op,Tolerances const &t,Limits l,CancelToken const &c)
{
    Work w(l,c);
    Diagnostics d;
    d.stage="boolean";
    auto result=checked([&] {
        take(w.poll());
        if (in.operands.size()!=2 || in.operands[0].cutter || in.operands[1].cutter ||
            op<BoolOp::Union || op>BoolOp::Exclusion)
            fail(Status::InvalidInput,"boolean needs two region operands and a known operation");
        take(w.reserve(1,sizeof(InputSet)+2*sizeof(Operand)));
        for (auto &a:in.operands) {
            take(w.reserve(a.paths.size(),sizeof(Subpath)));
            for (auto &p:a.paths) {
                take(w.reserve(p.commands.size(),sizeof(Command)));
                take(w.reserve(p.nodes.size(),sizeof(Node)));
            }
        }
        auto snapshot=std::make_shared<InputSet const>(in);
        constexpr PathfinderOp commands[]={PathfinderOp::Unite,PathfinderOp::MinusFront,
                                           PathfinderOp::Intersect,PathfinderOp::Exclude};
        auto requested=t;
        for (;;) {
            try {
                auto a=build(snapshot,requested,d,w);
                d.requested_eps=t.eps;
                auto out=extract(a,commands[unsigned(op)],{},d,w);
                if (out.shapes.empty()) {
                    Shape empty;
                    empty.provenance=a;
                    return empty;
                }
                if (out.shapes.size()!=1) fail(Status::NumericalFailure,"boolean partition");
                return std::move(out.shapes.front());
            } catch (Failure const &f) {
                d.requested_eps=t.eps;
                if (t.eps || d.doublings>=3 || !d.used_eps || !retry(d.stage) || f.status!=Status::Unsupported)
                    throw;
                requested.eps=2*d.used_eps;
                unsigned retries=d.retries,n=d.doublings+1;
                d={};
                d.doublings=n;
                d.retries=retries;
                d.stage="admission";
                d.predicate=f.detail;
            }
        }
    });
    return finish(std::move(result),std::move(d),w);
}
}

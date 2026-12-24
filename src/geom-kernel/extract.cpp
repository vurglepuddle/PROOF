// SPDX-License-Identifier: GPL-2.0-or-later
#include "extract-detail.h"
#include <algorithm>
#include <map>
#include <numeric>

namespace Proof::GK::Detail {
namespace {
using Op=PathfinderOp;
struct Region { size_t owner=absent; uint64_t paint=0; };
using Group=std::pair<size_t,size_t>;

void include(Shape &s,size_t k)
{
    if (!s.paint_owner || k>*s.paint_owner) s.paint_owner=k;
}

// Equal paint does not join components across a vertex. Partition only
// visible regions sharing an edge. A bridge has the same face on both sides.
void select(Selection &q,Op op,PathfinderOptions const &o,PathfinderResult &out)
{
    auto &[a,w,part,degree,rings]=q;
    auto &top=a.t;
    size_t n=a.input->operands.size(),nf=top.cells.size();
    auto region=storage<Region>(nf,w);
    auto group=storage<size_t>(nf,w);
    bool compound=op<=Op::Exclude,layered=!o.see_through.empty();
    std::vector<std::vector<size_t>> shown(layered?nf:0);
    std::map<std::vector<uint64_t>,uint64_t> stacks;
    auto root=[&](size_t i){
        while (group[i]!=i) { poll(w); i=group[i]=group[group[i]]; }
        return i;
    };
    for (size_t i=1;i<nf;++i) {
        poll(w);
        auto &k=top.cells[i].covering;
        group[i]=compound?0:i;
        if (k.empty()) continue;
        size_t owner=n-1;
        switch (op) {
            case Op::MinusFront: if (k.size()!=1 || k[0]!=0) continue; owner=0; break;
            case Op::MinusBack: if (k.size()!=1 || k[0]!=n-1) continue; break;
            case Op::Intersect: if (k.size()!=n) continue; break;
            case Op::Exclude: if (k.size()%2==0) continue; break;
            case Op::Crop: if (k.size()<2 || k.back()!=n-1) continue; owner=k[k.size()-2]; break;
            case Op::Divide: case Op::Trim: case Op::Merge: owner=k.back(); break;
            case Op::Unite: break;
            default: fail(Status::InvalidInput,"region command");
        }
        if (layered) {
            auto &s=shown[i];
            std::vector<uint64_t> key;
            for (size_t j=k.size()-(op==Op::Crop);j-->0;) {
                step<Cost::Candidate>(w);
                if (!o.has_fill.empty() && !o.has_fill[k[j]]) continue;
                append(s,k[j],w);
                append(key,op==Op::Merge?o.paint_class[k[j]]:k[j],w);
                if (!o.see_through[k[j]]) break;
            }
            if (s.empty()) {
                if (o.drop_unpainted) continue;
                append(key,owner,w);
                append(key,~uint64_t(0),w); // apart from any stack that shows
            } else {
                owner=s.front();
                std::reverse(s.begin(),s.end());
            }
            take(w.reserve(1,96));
            region[i]={owner,stacks.emplace(std::move(key),stacks.size()).first->second};
            continue;
        }
        if (o.drop_unpainted && !o.has_fill[owner]) continue;
        region[i]={owner,op==Op::Merge?o.paint_class[owner]:owner};
    }
    if (!compound && op!=Op::Divide) for (size_t h=0;h<part.size();h+=2) {
        poll(w);
        auto x=top.sides[h].face,y=top.sides[h+1].face;
        if (region[x].owner!=absent && region[y].owner!=absent && region[x].paint==region[y].paint)
            group[root(x)]=root(y);
    }
    std::vector<Group> coverage;
    // A compound command has one owner list. Do not materialise and
    // sort a copy of every incidence in the entire face table.
    auto contributed=storage<unsigned char>(compound?n:0,w);
    auto label=storage<size_t>(nf,w,absent),index=storage<size_t>(nf,w,absent);
    for (size_t i=1;i<nf;++i) if (region[i].owner!=absent) {
        auto &id=index[root(i)];
        if (id==absent) {
            id=out.shapes.size();
            append(out.shapes,Shape{},w);
        }
        include(out.shapes[id],region[i].owner);
        label[i]=id;
        if (layered) {
            // Merged stacks are equally high. Each level shows its top member.
            auto &s=out.shapes[id].visible;
            for (size_t j=0;j<shown[i].size();++j) {
                if (j<s.size()) s[j]=std::max(s[j],shown[i][j]);
                else append(s,shown[i][j],w);
            }
        }
        for (size_t k:top.cells[i].covering) {
            step<Cost::Candidate>(w);
            if (compound) contributed[k]=1;
            else append(coverage,Group{id,k},w);
        }
    }
    for (size_t k=0;k<contributed.size();++k) {
        poll(w);
        if (contributed[k]) append(out.shapes.front().covering,k,w);
    }
    std::sort(coverage.begin(),coverage.end(),[&](auto x,auto y){poll(w);return x<y;});
    for (auto [id,k]:coverage) {
        poll(w);
        auto &c=out.shapes[id].covering;
        if (c.empty() || c.back()!=k) append(c,k,w);
    }
    for (size_t h=0;h<part.size();++h) {
        poll(w);
        auto x=label[top.sides[h].face],y=label[top.sides[h^1].face];
        if (x==y) continue;
        part[h]=x;
        ++degree[top.sides[h].origin];
    }
    out.grouped=!compound && !out.shapes.empty();
}

void outline(Selection &q,PathfinderOptions const &o,PathfinderResult &out)
{
    auto &[a,w,part,degree,rings]=q;
    for (size_t h=0;h<part.size();h+=2) {
        poll(w);
        auto &l=a.t.cells[a.t.sides[h].face].covering,&r=a.t.cells[a.t.sides[h+1].face].covering;
        if (l.empty() && r.empty()) continue;
        Shape s;
        auto &e=a.bundles.edges[a.e.parts[h/2].edge];
        for (size_t i=e.begin;i<e.end;++i) { poll(w); include(s,a.bundles.members[i].source.operand); }
        if (o.drop_unpainted && !o.has_fill[*s.paint_owner]) continue;
        take(w.reserve(l.size()+r.size(),sizeof(size_t)));
        s.covering.reserve(l.size()+r.size());
        std::set_union(l.begin(),l.end(),r.begin(),r.end(),std::back_inserter(s.covering));
        size_t id=part[h]=out.shapes.size();
        Ring ring{id,0,{}};
        append(ring.walk,h,w);
        append(rings,std::move(ring),w);
        Contour c; c.kind=ContourKind::Open;
        append(s.contours,std::move(c),w);
        append(out.shapes,std::move(s),w);
    }
    out.grouped=!out.shapes.empty();
}

void trace(Selection &q,PathfinderResult &out)
{
    auto &[a,w,part,degree,rings]=q;
    auto &s=a.t.sides;
    auto used=storage<unsigned char>(s.size(),w);
    auto at=storage<size_t>(degree.size(),w,absent);
    std::vector<size_t> path;
    for (size_t start=0;start<s.size();++start) {
        poll(w);
        auto id=part[start];
        if (id==absent || used[start]) continue;
        auto &cs=out.shapes[id].contours;
        auto h=start;
        do {
            step<Cost::Candidate>(w);
            if (used[h] || part[h]!=id) fail(Status::NumericalFailure,"selected side lost");
            used[h]=1;
            at[s[h].origin]=path.size();
            take(w.queue(path.size()+1));
            append(path,h,w);
            // Split every return, including a point contact on a hole.
            size_t from=at[s[h^1].origin];
            if (from!=absent) {
                Ring ring{id,cs.size(),{}};
                Interval sum(0);
                auto origin=vector_box(a.nodes[s[h^1].origin].position);
                for (size_t j=from;j<path.size();++j) {
                    size_t x=path[j];
                    auto z=integral(a.strict.exterior.segments[x/2],origin,w);
                    sum=sum+(x%2?-z:z);
                    append(ring.walk,x,w);
                    at[s[x].origin]=absent;
                }
                if (!sum.positive() && !sum.negative()) fail(Status::Unsupported,"unresolved contour orientation");
                Contour c;
                if (sum.negative()) c.kind=ContourKind::Hole;
                append(cs,std::move(c),w);
                append(rings,std::move(ring),w);
                path.resize(from);
            }
            h=s[h].next;
            for (size_t j=0;part[h]==absent;++j) {
                step<Cost::Candidate>(w);
                if (part[h^1]!=absent || j>=s.size()) fail(Status::NumericalFailure,"internal predecessor");
                h=s[h^1].next;
            }
        } while (h!=start);
        if (!path.empty()) fail(Status::NumericalFailure,"open selection");
    }
}

// The dual is connected including the certified nesting links (one face
// may have several walks). Its state is a persistent stack of Jordan
// interiors. Crossing an oriented boundary pushes on entry and pops on
// exit. Require identical parents and identical stack tops on every route.
void parents(Selection const &q,PathfinderResult &out,bool compound)
{
    auto &[a,w,part,degree,rings]=q;
    if (!compound) {
        // Each partition is edge-connected. Thus one positive contour
        // encloses all its holes, with islands in separate partitions.
        for (auto &shape:out.shapes) {
            size_t outer=absent;
            for (size_t i=0;i<shape.contours.size();++i) if (shape.contours[i].kind==ContourKind::Outer) {
                if (outer!=absent) fail(Status::Unsupported,"disconnected partition");
                outer=i;
            }
            if (outer==absent) fail(Status::Unsupported,"partition without outer");
            for (auto &c:shape.contours) if (c.kind==ContourKind::Hole) c.parent=outer;
        }
        return;
    }
    if (out.shapes.empty()) return;
    auto &cs=out.shapes[0].contours;
    auto &s=a.t.sides;
    auto tag=storage<size_t>(part.size(),w,absent);
    for (auto &r:rings) for (auto h:r.walk) {poll(w); tag[h]=r.contour;}
    auto stack=storage<size_t>(a.t.cells.size(),w,absent);
    auto seen=storage<unsigned char>(stack.size(),w);
    auto set=storage<unsigned char>(cs.size(),w);
    auto queue=storage<size_t>(stack.size(),w);
    seen[0]=1; queue[0]=0;
    size_t end=1;
    for (size_t i=0;i<end;++i) {
        auto face=queue[i];
        for (auto start:a.t.cells[face].walks) {
            auto h=start;
            do {
                step<Cost::Candidate>(w);
                size_t next=stack[face],id=tag[h]!=absent?tag[h]:tag[h^1];
                if (id!=absent) {
                    auto &c=cs[id];
                    if ((tag[h]==absent)==(c.kind==ContourKind::Outer)) {
                        if (set[id] && c.parent.value_or(absent)!=next)
                            fail(Status::NumericalFailure,"inconsistent ring parent");
                        if (next!=absent) c.parent=next;
                        set[id]=1;
                        next=id;
                    } else {
                        if (!set[id] || next!=id) fail(Status::NumericalFailure,"inconsistent ring exit");
                        next=c.parent.value_or(absent);
                    }
                }
                auto g=s[h^1].face;
                if (seen[g] && next!=stack[g]) fail(Status::NumericalFailure,"inconsistent dual stack");
                if (!seen[g]) {
                    stack[g]=next; seen[g]=1;
                    take(w.queue(end-i));
                    queue[end++]=g;
                }
                h=s[h].next;
            } while (h!=start);
        }
    }
    if (end!=stack.size()) fail(Status::NumericalFailure,"dual coverage");
    out.multi_component=std::count_if(cs.begin(),cs.end(),[](auto &c){return c.kind==ContourKind::Outer;})>1;
}

Node annotation(Arrangement const &a,size_t prev,size_t h)
{
    auto &v=a.strict.disks.nodes[a.t.sides[h].origin];
    if (v.last-v.first!=2 || h%2!=prev%2)
        return Node::Corner;
    auto &r=a.edges[h/2].sources.front(),&p=a.edges[prev/2].sources.front();
    if (r.kind!=SourceKind::Original || p.kind!=SourceKind::Original || r.operand!=p.operand ||
        r.path!=p.path || r.reversed || p.reversed) return Node::Corner;
    auto &path=a.input->operands[r.operand].paths[r.path];
    auto i=h%2?p.segment:r.segment,j=h%2?r.segment:p.segment;
    if (path.nodes.empty() || !((j+1==i) || (i==0 && j+1==path.commands.size() && path.closed)))
        return Node::Corner;
    return path.nodes[i];
}

void publish(Selection &q,Output const &o,PathfinderResult &out)
{
    auto &[a,w,part,degree,rings]=q;
    take(w.reserve(1,sizeof(std::vector<Primitive>),true));
    auto g=std::make_shared<std::vector<Primitive>>();
    take(w.reserve(o.edges.size(),sizeof(Primitive),true));
    g->reserve(o.edges.size());
    for (auto &e:o.edges) { poll(w); g->push_back(e.geometry); }
    for (auto &r:rings) {
        auto &c=out.shapes[r.shape].contours[r.contour];
        auto &path=r.walk;
        auto start=std::find_if(path.begin(),path.end(),[&](size_t h){return o.portions[h].span.from==0;});
        if (start==path.end()) fail(Status::NumericalFailure,"no first span");
        std::rotate(path.begin(),start,path.end());
        auto prev=path.back();
        for (size_t h:path) {
            step<Cost::Candidate>(w);
            auto [use,span]=o.portions[h];
            if (span.from==0) {
                append(c.edges,EdgeUse{use/2,bool(use%2)},w);
                auto type=c.kind==ContourKind::Open || !o.edges[use/2].reused || !o.edges[o.portions[prev].use/2].reused
                          ?Node::Corner:annotation(a,prev,h);
                append(c.nodes,type,w);
            }
            append(c.span_vertices,a.t.sides[h].origin,w);
            append(c.spans,span,w);
            for (auto ref:a.edges[h/2].sources) {
                if (h%2) {
                    ref.reversed=!ref.reversed;
                    if (ref.map) ref.map=take(reverse_map(ref.map,w));
                    auto t=ref.progress0;
                    ref.progress0=1-ref.progress1; ref.progress1=1-t;
                }
                append(c.sources,std::move(ref),w);
            }
            append(c.source_begin,c.sources.size(),w);
            if (span.to==1) append(c.span_begin,c.spans.size(),w);
            prev=h;
        }
        append(c.span_vertices,a.t.sides[prev^1].origin,w);
        if (c.kind==ContourKind::Open) append(c.nodes,Node::Corner,w);
        take(w.reserve(1,sizeof(Contour)+3*sizeof(size_t)+sizeof(Node),true));
        take(w.reserve(c.sources.size(),sizeof(SourceRef),true));
        take(w.reserve(c.spans.size(),sizeof(Span)+2*sizeof(size_t),true));
        take(w.reserve(c.edges.size(),sizeof(EdgeUse)+sizeof(Node)+sizeof(size_t),true));
    }
    for (auto &shape:out.shapes) {
        take(w.reserve(1,sizeof(Shape),true));
        take(w.reserve(shape.covering.size()+shape.visible.size(),sizeof(size_t),true));
        shape.geometry=g;
        shape.provenance=out.provenance;
        take(validate_shape(shape,*a.input,w));
    }
}
}

PathfinderResult extract(Map const &a,Op op,PathfinderOptions const &o,Diagnostics &d,Work &w,bool backwards)
{
    if (o.arcs_as_cubics && !a->e.arcs.empty()) fail(Status::Unsupported,"arc conversion needs sink certificate");
    PathfinderResult out;
    out.provenance=a;
    Selection q(*a,w);
    d.stage="selection";
    if (op==Op::Outline) outline(q,o,out);
    else {
        select(q,op,o,out);
        d.stage="contours";
        trace(q,out);
        parents(q,out,op<=Op::Exclude);
        if (op!=Op::Intersect) out.multi_component=false;
    }
    // Pay for a complete, validated plain publication first. Even a
    // limit reached on the last debit of a replacement cannot lose it.
    d.stage="output";
    publish(q,simplify(q,false),out);
    if (o.simplify && op!=Op::Outline && !out.shapes.empty()) {
        Work::Window budget{w};
        try {
            auto blocked=storage<unsigned char>(a->e.parts.size(),w);
            for (unsigned pass=1;pass<=3;++pass) {
                d.cleanup_rounds=pass;
                auto z=simplify(q,true,blocked);
                if (z.proposals.empty()) break;
                if (z.error && up(d.perturbation+z.error)>5*a->p.eps) break;
                auto n=d.blocked;
                bool ok=delta(q,z,d,blocked,backwards);
                if (pass==1 && !ok) {
                    d.first_check=budget.spent();
                    budget.repeat_once();
                }
                if (!ok) {
                    if (n==d.blocked) break;
                    continue;
                }
                PathfinderResult proposal;
                proposal.provenance=a;
                proposal.grouped=out.grouped;
                proposal.multi_component=out.multi_component;
                for (auto &shape:out.shapes) {
                    Shape x;
                    x.paint_owner=shape.paint_owner;
                    take(w.reserve(shape.covering.size()+shape.visible.size(),sizeof(size_t)));
                    x.covering=shape.covering;
                    x.visible=shape.visible;
                    for (auto &contour:shape.contours) {
                        Contour y;
                        y.kind=contour.kind;
                        y.parent=contour.parent;
                        append(x.contours,std::move(y),w);
                    }
                    append(proposal.shapes,std::move(x),w);
                }
                // A successful check includes validation of its output
                // and source spans. Even an exact splice with no strict
                // work may need intervals for reversed source maps.
                publish(q,z,proposal);
                if (d.blocked) d.predicate="kept subdivisions at failed checks";
                out=std::move(proposal);
                d.splices=z.splices;
                d.simplification=z.error;
                if (z.error) d.perturbation=up(d.perturbation+z.error);
                break;
            }
        } catch (Failure &f) {
            if (f.status==Status::Cancelled) throw;
            d.predicate=std::move(f.detail);
        } catch (std::bad_alloc const &) {
            // Retain the fully paid plain result.
        } catch (std::length_error const &) {
            // Likewise for container limits.
        }
        w.site={};
        d.cleanup_intervals=budget.spent();
        if (d.cleanup_rounds==1) d.first_check=d.cleanup_intervals;
    }
    take(w.poll());
    return out;
}
}

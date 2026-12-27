// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/api.h"
#include "reference.h"
#include <limits>

using namespace Proof::GK;
namespace {
InputSet sample()
{
    Operand op;
    op.tag=51;
    op.paths.push_back({{0,0},{{{1,0}},{{2,0}}},false,{}});
    return {{op}};
}
}

TEST(GKContracts, EmptyAndUnavailable)
{
    auto empty=Result<Shape>::empty({});
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty.status,Status::OkEmpty);
    EXPECT_TRUE(empty.value->contours.empty());
    EXPECT_EQ(Result<int>::failure(Status::Ok,"").status,Status::InvalidInput);
    CancelToken c;
    Work w({},c);
    auto s=sample();
    auto check=[](auto out) {
        EXPECT_EQ(out.result.status,Status::Unsupported);
        EXPECT_FALSE(out.result.value);
        EXPECT_FALSE(out.diagnostics.stage.empty());
        EXPECT_NE(out.result.detail.find(out.diagnostics.stage),std::string::npos);
    };
    EXPECT_EQ(build_arrangement({},{},{},c).result.status,Status::InvalidInput);
    EXPECT_EQ(view({},w).result.status,Status::InvalidInput);
    EXPECT_EQ(boolean(s,BoolOp::Union,{},{},c).result.status,Status::InvalidInput);
    EXPECT_EQ(pathfinder({},PathfinderOp::Unite,{},{},{},c).result.status,Status::InvalidInput);
    check(outline_stroke(s,{},{},{},c));
    check(offset_path(s,{},{},{},c));
    BuilderSession b({});
    check(b.hit({0,0},1,w)); check(b.marquee({0,0},{1,1},w)); check(b.outline({},w));
    check(b.merge({},0,w)); check(b.erase_faces({},w)); check(b.erase_edge(0,w));
    check(b.checkpoint(w)); check(b.restore(0,w)); check(b.extract({},{},w));
    c.cancel();
    EXPECT_EQ(b.checkpoint(w).result.status,Status::Cancelled);
    EXPECT_EQ(outline_stroke(s,{},{},{},c).result.status,Status::Cancelled);
}

TEST(GKContracts, WorkLedger)
{
    CancelToken c;
    Limits l;
    l.pairs=2; l.bytes=64; l.output_bytes=16; l.queue=5;
    l.roots=UINT64_MAX;
    Work w(l,c);
    ASSERT_TRUE(w.charge(Cost::Pair,2)); EXPECT_FALSE(w.charge(Cost::Pair));
    EXPECT_EQ(w.counts().pairs,2u);
    ASSERT_TRUE(w.charge(Cost::Root,UINT64_MAX)); EXPECT_FALSE(w.charge(Cost::Root));
    EXPECT_FALSE(w.reserve(UINT64_MAX,2));
    EXPECT_FALSE(w.reserve(17,1,true)); EXPECT_EQ(w.counts().bytes,0u);
    ASSERT_TRUE(w.reserve(2,8,true)); ASSERT_TRUE(w.reserve(6,8));
    EXPECT_FALSE(w.reserve(1,1)); EXPECT_EQ(w.counts().bytes,64u);
    ASSERT_TRUE(w.depth(64)); EXPECT_FALSE(w.depth(65));
    ASSERT_TRUE(w.queue(5)); EXPECT_FALSE(w.queue(6)); ASSERT_TRUE(w.queue(1));
    EXPECT_EQ(w.counts().peak_queue,5u);
    c.cancel();
    EXPECT_EQ(w.charge(Cost::Map).status,Status::Cancelled);
    EXPECT_EQ(w.reserve(0,0).status,Status::Cancelled);
    EXPECT_EQ(validate_input({},w).status,Status::Cancelled);
}

TEST(GKContracts, SnapshotAndPaint)
{
    CancelToken c;
    Work w({},c);
    auto s=sample();
    auto &op=s.operands.front();
    ASSERT_TRUE(validate_input(s,w));
    op.to_kernel=Geom::Affine(1,0,0,1,0x1p20-2,0);
    ASSERT_TRUE(validate_input(s,w));
    op.to_kernel[4]=up(op.to_kernel[4]);
    EXPECT_FALSE(validate_input(s,w));
    op.to_kernel[0]=0;
    EXPECT_EQ(validate_input(s,w).status,Status::Unsupported);
    op.to_kernel=Geom::Affine();
    op.paths[0].nodes={Node::Auto};
    EXPECT_FALSE(validate_input(s,w));
    op.paths[0].nodes.clear();
    op.paths[0].commands[1].controls=ArcTo{1,2,NAN,false,false};
    EXPECT_FALSE(validate_input(s,w));
    op.paths[0].commands[1].controls=Point(0,INFINITY);
    EXPECT_FALSE(validate_input(s,w));
    PathfinderOptions o;
    EXPECT_FALSE(validate_options(o,PathfinderOp::Merge,1));
    o.paint_class={0}; o.drop_unpainted=true;
    EXPECT_FALSE(validate_options(o,PathfinderOp::Merge,1));
    o.has_fill={false};
    EXPECT_TRUE(validate_options(o,PathfinderOp::Merge,1));
}

TEST(GKContracts, SourceSpansAndSimultaneousMembers)
{
    CancelToken token;
    Work work({},token);
    auto input=sample();
    Shape s;
    s.geometry=std::make_shared<std::vector<Primitive> const>(
        std::vector<Primitive>{{{0,0},{{2,0}}}});
    auto &c=s.contours.emplace_back();
    c.kind=ContourKind::Open;
    c.edges={{0}};
    c.nodes={Node::Corner,Node::Corner};
    c.span_begin={0,2};
    c.spans={{0,.5},{.5,1}};
    c.source_begin={0,2,3};
    c.sources={{0,0,0,51},{0,0,0,51},{0,0,1,51}};
    auto valid=[&] { return bool(validate_shape(s,input,work)); };
    EXPECT_TRUE(valid());
    c.span_begin.pop_back(); EXPECT_FALSE(valid()); c.span_begin.push_back(2);
    c.source_begin[1]=SIZE_MAX; EXPECT_FALSE(valid()); c.source_begin[1]=2;
    c.spans[1].from=up(.5); EXPECT_FALSE(valid()); c.spans[1].from=.5;
    c.sources[0].t0=1; EXPECT_FALSE(valid()); c.sources[0].t0=0;
    c.sources[1].tag=52; EXPECT_FALSE(valid()); c.sources[1].tag=51;
    c.sources[2].segment=2; EXPECT_FALSE(valid()); c.sources[2].segment=1;
    s.covering={0,0}; EXPECT_FALSE(valid()); s.covering={0}; EXPECT_TRUE(valid());
    c.edges[0].primitive=1; EXPECT_FALSE(valid());
}

TEST(GKContracts, PenAndPhysicalScale)
{
    InputSet s;
    auto a=page_scale(s); ASSERT_TRUE(a);
    EXPECT_NEAR(*a.value,25400./96,1e-12);
    s.output_scale=3;
    auto b=page_scale(s,Geom::Affine(3,4,4,-3,80,2)); ASSERT_TRUE(b);
    EXPECT_NEAR(*b.value,15*25400./96,1e-10);
    EXPECT_TRUE(page_scale(s,Geom::Affine(0x1p20,0,0,1,0,0)));
    EXPECT_FALSE(page_scale(s,Geom::Affine(up(0x1p20),0,0,1,0,0)));
    EXPECT_FALSE(page_scale(s,Geom::Affine(1,2,2,4,0,0)));
    s.output_scale=0;
    EXPECT_FALSE(page_scale(s));
    s.output_scale=1; s.units_per_mm=NAN;
    EXPECT_FALSE(page_scale(s));
}

TEST(GKContracts, EntryAndPerMetricGuards)
{
    Tolerances t;
    Entry e{65536,1};
    auto b=admit(t,e); ASSERT_TRUE(b);
    EXPECT_EQ(b.value->eps,0x1p-24);
    t.eps=down(0x1p-24); EXPECT_FALSE(admit(t,e));
    t.eps=.02*25400/72; t.max_perturbation=100; EXPECT_FALSE(admit(t,e));
    t={}; t.eps=.03125; t.max_perturbation=.15625;
    EXPECT_TRUE(admit(t,e)); t.max_perturbation=down(.15625); EXPECT_FALSE(admit(t,e));
    t={}; t.total=.2; EXPECT_TRUE(admit(t,e));
    e.convert_arcs=true; EXPECT_FALSE(admit(t,e));
    t={}; e.radius=10; e.dash=.1;
    b=admit(t,e); ASSERT_TRUE(b);
    EXPECT_NEAR(b.value->eps,.00390625,1e-17);
    EXPECT_NEAR(b.value->permitted_eps,.011118421052632,1e-15);
    e.radius=.25; b=admit(t,e); ASSERT_TRUE(b); EXPECT_EQ(b.value->fit,.0625);
    e.radius=10;
    EXPECT_FALSE(admit(t,Entry{0x1p26,25400./96,10,.1}));
    t.eps=1e-6; EXPECT_FALSE(admit(t,e));
    t={}; t.total=1.1; EXPECT_FALSE(admit(t,e));
    t={}; t.serialization=NAN; EXPECT_FALSE(admit(t,e));
    t={}; t.serialization=.125; t.dash_position=.125; e.dash=.125;
    Metrics local{{.5,{}},{.5,{}},{.5,{}}};
    auto result=page_metrics(t,e,local,.25); ASSERT_TRUE(result);
    EXPECT_EQ(result.value->boundary.bound,1);
    for (auto m:{&local.extra,&local.missing,&local.boundary}) {
        m->bound=up(.5); EXPECT_FALSE(page_metrics(t,e,local,.25)); m->bound=.5;
    }
    EXPECT_FALSE(page_metrics(t,e,local,up(.25)));
    e.convert_arcs=false; EXPECT_FALSE(page_metrics(t,e,local,.001));
}

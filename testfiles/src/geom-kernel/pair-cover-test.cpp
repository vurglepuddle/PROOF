// SPDX-License-Identifier: GPL-2.0-or-later
#include "geom-kernel/arrangement.h"
#include "geom-kernel/strict-pair.h"
#include "geom-kernel/stretches.h"
#include "geom-kernel/events.h"
#include "geom-kernel/emit.h"
#include "fixtures.h"
#include "leaf-digest.h"
#include "command-test.h"
#include "reference.h"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <numbers>

using namespace Proof::GK;
namespace F=GKTest::Fixtures;
namespace {
constexpr double eps=0x1p-24;
InputSet paths(std::vector<Subpath> v,Geom::Affine m={}) { return {{{std::move(v),m,FillRule::NonZero,true,1}}}; }
Subpath line(double x,double y,double a,double b) { return F::polygon({{x,y},{a,b}},false); }
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point t) { return std::chrono::duration<double>(Clock::now()-t).count(); }
}

TEST(GKCover, Exits)
{
    CancelToken c;
    Work w({},c);
    auto run=[&](Subpath a,Subpath b) {
        auto p=make_pieces(paths({a,b}),eps,w);
        EXPECT_TRUE(p);
        auto out=pair_cover(*p.value,w,true);
        EXPECT_TRUE(out) << out.detail;
        return std::move(*out.value);
    };
    auto unit=line(0,0,1,0);
    auto q=run(unit,line(.5,-1,.5,1));
    ASSERT_EQ(q.leaves.size(),1u);
    auto x=std::get<Cross>(q.leaves[0].witness);
    EXPECT_EQ(x.sign,1);
    EXPECT_LE(x.residual,eps/64);
    q=run(unit,line(1,0,1,1)); // coincident coordinates do not declare a Joint
    EXPECT_TRUE(std::holds_alternative<Cross>(q.leaves.at(0).witness));
    q=run(line(0,0,1,0),line(0,-.01,1,.01));
    EXPECT_GT(q.leaves.size(),1u);
    for (auto const &r:q.leaves) EXPECT_FALSE(std::holds_alternative<Cross>(r.witness));
    q=run(line(0,0,2,2),line(0,1,2,3));
    EXPECT_TRUE(std::holds_alternative<Apart>(q.leaves.at(0).witness));
    q=run(line(0,0,0,0),line(0,0,eps/2,0));
    EXPECT_TRUE(std::get<Match>(q.leaves.at(0).witness).ambiguous);
    for (double k:{0.,.125,.5,1.}) {
        auto quad=Subpath{{0,k*eps},{{{1,k*eps},Point(0,k*eps)}},false,{}};
        q=run(unit,quad);
        if (k>.5) {
            EXPECT_EQ(q.index.culls.size(),1u);
            continue;
        }
        ASSERT_EQ(q.leaves.size(),1u);
        EXPECT_EQ(std::get<Match>(q.leaves[0].witness).kind,Pairing::Projection);
    }
    q=run(unit,line(1,0,0,0));
    auto m=std::get<Match>(q.leaves[0].witness);
    EXPECT_EQ(m.kind,Pairing::Affine); EXPECT_TRUE(m.reverse);
    q=run(unit,line(.5,0,1.5,0));
    m=std::get<Match>(q.leaves[0].witness);
    EXPECT_EQ(m.kind,Pairing::Projection);
    EXPECT_EQ(m.a.a,.5); EXPECT_EQ(m.b.b,.5);
    auto a=F::circle(0,0,1); a.commands.resize(1); a.closed=false;
    q=run(a,a);
    EXPECT_EQ(std::get<Match>(q.leaves.at(0).witness).kind,Pairing::Angle);
}

TEST(GKCover, StrictHasNoProximityExits)
{
    CancelToken c;
    Work w({},c);
    for (auto path:{F::rectangle(0,0,1,1),F::circle(0,0,1),F::polygon({{0,0},{1,0},{1,1}},false)}) {
        auto p=make_pieces(paths({path}),eps,w);
        ASSERT_TRUE(p);
        auto q=pair_cover(*p.value,w);
        ASSERT_TRUE(q) << q.detail;
        auto strict=strict_pairs(*p.value,w);
        ASSERT_TRUE(strict) << strict.detail;
        for (auto const &r:strict.value->leaves)
            EXPECT_TRUE(std::holds_alternative<Joint>(r.witness) || r.distances.lo>0);
    }
    auto unit=line(0,0,1,0);
    auto p=make_pieces(paths({unit,line(0,eps/8,1,eps/8)}),eps,w);
    auto q=strict_pairs(*p.value,w);
    ASSERT_TRUE(q);
    EXPECT_EQ(q.value->index.culls.size(),1u);
    for (auto b:{unit,line(1,0,1,1),line(.5,-1,.5,1),line(.2,0,.2,0)}) {
        auto x=make_pieces(paths({unit,b}),eps,w);
        auto fail=strict_pairs(*x.value,w);
        EXPECT_FALSE(fail); EXPECT_FALSE(fail.value);
    }
    auto small=make_pieces(paths({line(0,0,1e-4,0),
        {{0,0},{{{1e-4,9e-10},Point(5e-5,-5e-11)}},false,{}}}),eps,w);
    EXPECT_FALSE(strict_pairs(*small.value,w));
    Limits l; l.pairs=2;
    Work low(l,c);
    EXPECT_EQ(pair_cover(*p.value,low).status,Status::LimitExceeded);
    c.cancel();
    EXPECT_EQ(strict_pairs(*p.value,w).status,Status::Cancelled);
}

TEST(GKCover, Hairpin)
{
    CancelToken c;
    for (double deg:{0.,37.}) for (bool split:{false,true}) {
        Work w({},c);
        double a=deg*std::numbers::pi/180;
        auto path=F::cubic({0,0},{1e-8/3,100},{2e-8/3,100},{1e-8,0});
        auto p=make_pieces(paths({path},Geom::Affine(cos(a),sin(a),-sin(a),cos(a),0,0)),eps,w);
        ASSERT_TRUE(p);
        if (!split) p.value->initial={*restrict_piece(*p.value,{0},w).value};
        auto q=pair_cover(*p.value,w);
        ASSERT_TRUE(q) << q.detail;
        int weak=0,near=0,all=0,marked=0;
        for (auto d:q.value->index.diagonal) {
            weak+=d.axis && d.proof==Projection::Strict;
            all+=!d.axis;
        }
        for (auto const &r:q.value->leaves) {
            near+=std::holds_alternative<Match>(r.witness);
            auto [x,y]=r.box;
            if (x.a<=.25 && .25<=x.b && y.a<=.75 && .75<=y.b) {
                ++marked;
                EXPECT_TRUE(std::holds_alternative<Match>(r.witness));
            }
        }
        if (split) EXPECT_GT(marked,0);
        if (weak) {
            for (auto const &d:q.value->index.diagonal) {
                if (d.axis && d.proof==Projection::Strict) {
                    EXPECT_FALSE(find_axis(restrict_piece(*p.value,d.range,w).value->directions,Projection::HalfLength));
                }
            }
        }
        if (!split && !deg) EXPECT_EQ(weak,1);
        auto s=strict_pairs(*p.value,w);
        auto runs=contacts(*p.value,*q.value,w);
        ASSERT_TRUE(runs) << runs.detail;
        unsigned unresolved=0,shorts=0;
        for (auto const &r:runs.value->stretches) {
            unresolved+=r.needs_disk;
            shorts+=r.short_pair;
        }
        std::cout<<"hairpin angle="<<deg<<" knots="<<split<<" initial="<<p.value->initial.size()
                 <<" diag="<<q.value->index.diagonal.size()<<" strictOnly="<<weak<<" tiny="<<all
                 <<" leaves="<<q.value->leaves.size()<<" near="<<near<<" marked="<<marked
                 <<" runs="<<runs.value->stretches.size()<<" disk="<<unresolved<<" short="<<shorts
                 <<" strictPass="<<bool(s)<<" "<<s.detail<<'\n';
    }
}

TEST(GKCost, Ledger)
{
    CancelToken c;
    Limits l;
    l.pairs=3'000'000;
    for (bool fast:{false,true}) {
        Work w(l,c);
        auto start=Clock::now();
        for (unsigned i=0;i<l.pairs;++i) {
            bool ok=fast?(w.running() && w.tick<Cost::Pair>()):(w.poll() && w.charge(Cost::Pair));
            if (!ok) FAIL();
        }
        std::cout<<"measure ledger fast="<<fast<<" seconds="<<elapsed(start)<<'\n';
        EXPECT_FALSE(w.tick<Cost::Pair>());
        EXPECT_EQ(w.counts().pairs,l.pairs);
        EXPECT_EQ(w.charge(Cost::Pair).status,Status::LimitExceeded);
    }
    Work w(l,c);
    c.cancel();
    EXPECT_FALSE(w.tick<Cost::Interval>());
    EXPECT_EQ(w.counts().intervals,0u);
}

TEST(GKCost, Layouts)
{
    if (!std::getenv("GK_LAYOUTS")) GTEST_SKIP() << "Run the separate GK_LAYOUTS measurement";
    CancelToken c;
    for (double step:{230.,100.,5.}) {
        std::vector<Subpath> v;
        for (int i=0;i<300;++i) {
            Subpath s{};
            s.closed=true;
            for (int j=0;j<100;++j) {
                double a=j*(2*std::numbers::pi/100);
                Point q{(i%20)*step+100*cos(a),(i/20)*step+100*sin(a)};
                if (!j) s.start=q;
                else s.commands.push_back({q});
            }
            v.push_back(std::move(s));
        }
        Work w({},c);
        auto inputs=paths(std::move(v));
        if (std::getenv("GK_COMMAND_TIME")) {
            inputs.operands[0].cutter=false;
            GKTest::timing("lines-"+std::to_string(int(step)),std::move(inputs));
            continue;
        }
        auto t=Clock::now();
        auto p=make_pieces(inputs,eps,w);
        ASSERT_TRUE(p); ASSERT_EQ(p.value->segments.size(),30000u);
        auto extraction=elapsed(t);
        auto plan=pair_cover(*p.value,w);
        auto duration=elapsed(t);
        auto counts=w.counts();
        int weak=0;
        if (plan) for (auto const &d:plan.value->index.diagonal) weak+=d.axis && d.proof==Projection::Strict;
        std::cout<<"measure spacing="<<step<<" extraction="<<extraction<<" seconds="<<duration
                 <<" pairs="<<counts.pairs<<" candidates="<<counts.candidates<<" bytes="<<counts.bytes
                 <<" weak="<<weak<<" leaves="<<(plan?plan.value->leaves.size()+plan.value->apart:0)
                 <<" ok="<<bool(plan)<<" "<<plan.detail<<'\n';
        ASSERT_TRUE(plan);
        auto runs=contacts(*p.value,*plan.value,w);
        auto final=elapsed(t);
        std::cout<<"measure 1c spacing="<<step<<" seconds="<<final<<" bytes="<<w.counts().bytes
                 <<" pairs="<<w.counts().pairs<<" ok="<<bool(runs)<<" "<<runs.detail<<std::endl;
        EXPECT_TRUE(runs);
        GKTest::LeafDigest h;
        h.add(*plan.value,*p.value);
        std::cout<<"measure spacing="<<step<<" apart="<<h.apart<<" joint="<<h.joint<<" cross="<<h.cross
                 <<" all="<<h.all<<" band="<<h.band<<" X="<<(runs?runs.value->cross.size():0)
                 <<" stretches="<<(runs?runs.value->stretches.size():0)
                 <<" digest="<<std::hex<<h.bits<<std::dec<<std::endl;
        if (runs && std::getenv("GK_VERTICES")) {
            auto start=Clock::now();
            auto vtx=vertices(*p.value,*plan.value,*runs.value,w);
            std::cout<<"measure 2a spacing="<<step<<" seconds="<<elapsed(start)
                     <<" bytes="<<w.counts().bytes<<" closure="<<w.counts().closure
                     <<" vertices="<<(vtx?vtx.value->nodes.size():0)<<" "<<vtx.detail<<std::endl;
            if (vtx) {
                start=Clock::now();
                auto groups=bundles(inputs,*p.value,*runs.value,*vtx.value,w);
                EXPECT_TRUE(groups) << groups.detail;
                std::cout<<"measure 2b1 spacing="<<step<<" seconds="<<elapsed(start)
                         <<" bytes="<<w.counts().bytes<<" edges="<<(groups?groups.value->edges.size():0)
                         <<" close="<<vtx.value->events.close.size()
                         <<" dropped="<<vtx.value->dropped.size()<<" "<<groups.detail<<std::endl;
                if (groups) {
                    start=Clock::now();
                    auto emitted=emit(inputs,*p.value,*vtx.value,*groups.value,w);
                    EXPECT_TRUE(emitted) << emitted.detail;
                    std::cout<<"measure 2b2 spacing="<<step<<" seconds="<<elapsed(start)
                             <<" bytes="<<w.counts().bytes<<" parts="<<(emitted?emitted.value->parts.size():0)
                             <<" P/eps="<<(emitted?emitted.value->perturbation/eps:0)<<" "<<emitted.detail<<std::endl;
                    if (emitted) {
                        start=Clock::now();
                        auto map=strict_map(*emitted.value,*vtx.value,*groups.value,eps,w);
                        std::cout<<"measure 2b3 spacing="<<step<<" seconds="<<elapsed(start)
                                 <<" bytes="<<w.counts().bytes<<" pairs="<<w.counts().pairs
                                 <<" ok="<<bool(map)<<" "<<map.detail<<std::endl;
                        ASSERT_TRUE(map) << map.detail;
                        size_t both=0,incident=0,unmoved=0,anchors=0;
                        for (auto &root:map.value->proof.index.pending) {
                            auto i=root.first.segment,j=root.second.segment;
                            auto &x=emitted.value->parts[i],&y=emitted.value->parts[j];
                            auto &s=map.value->disks.strands;
                            bool meet=false;
                            for (auto h:{2*i,2*i+1}) for (auto k:{2*j,2*j+1})
                                meet |= s[h].vertex==s[k].vertex;
                            both+=x.reused && y.reused;
                            incident+=meet;
                            unmoved+=x.cost.move==0 && y.cost.move==0;
                            anchors+=meet && x.reused && y.reused;
                        }
                        std::cout<<"strict proposal spacing="<<step<<" pending="<<map.value->proof.index.pending.size()
                                 <<" unchanged="<<both<<" incident="<<incident<<" unmoved="<<unmoved
                                 <<" shared_anchors="<<anchors<<std::endl;
                        if (std::getenv("GK_REPLAY_LINES")) {
                            auto replay=strict_pairs(map.value->exterior,w,true);
                            ASSERT_TRUE(replay)<<replay.detail;
                            EXPECT_EQ(replay.value->index.pending.size(),map.value->proof.index.pending.size());
                        }
                        Diagnostics d;
                        start=Clock::now();
                        auto topo=certify(inputs,*p.value,*plan.value,*runs.value,*vtx.value,*groups.value,*emitted.value,*map.value,d,w);
                        std::cout<<"measure 2c spacing="<<step<<" seconds="<<elapsed(start)
                                 <<" bytes="<<w.counts().bytes<<" faces="<<(topo?topo.value->cells.size():0)
                                 <<" compared="<<d.compared<<" skipped="<<d.skipped<<" unresolved="<<d.unresolved
                                 <<" stage="<<d.stage<<" intervals="<<w.counts().intervals<<" "<<topo.detail<<std::endl;
                        EXPECT_TRUE(topo) << topo.detail;
                    }
                }
            }
            EXPECT_TRUE(vtx) << vtx.detail;
        }
    }
}

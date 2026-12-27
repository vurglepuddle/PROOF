// SPDX-License-Identifier: GPL-2.0-or-later
#include "fixtures.h"
#include "leaf-digest.h"
#include "reference.h"
#include "geom-kernel/stretches.h"
#include <algorithm>
#include <iostream>
#include <map>
#include <numeric>
#include <tuple>

// Independent E. The source commands and observed records cross this boundary.
// No production geometry predicates or root solvers supply expected answers.
namespace {
using namespace Proof::GK;
using GKTest::MP;
namespace F=GKTest::Fixtures;
const MP tiny("1e-54"); // reference roundoff allowance on these bounded fixtures only
struct V { MP x=0,y=0; };
V operator+(V a,V b) { return {a.x+b.x,a.y+b.y}; }
V operator-(V a,V b) { return {a.x-b.x,a.y-b.y}; }
V operator*(V a,MP x) { return {a.x*x,a.y*x}; }
MP dp(V a,V b) { return a.x*b.x+a.y*b.y; }
MP cp(V a,V b) { return a.x*b.y-a.y*b.x; }
MP length(V a) { return sqrt(dp(a,a)); }
V unit(V a) { return a*(MP(1)/length(a)); }
V vec(Point p) { return {p[0],p[1]}; }
using Hull=std::vector<V>;
struct Curve {
    Hull p;
    V centre;
    MP angle=0;
    size_t path=0,command=0;
    bool arc() const { return angle!=0; }
    V at(MP t) const {
        if (t==0) return p.front();
        if (t==1) return p.back();
        if (arc()) {
            V u=p.front()-centre;
            return centre+u*cos(t*angle)+V{-u.y,u.x}*sin(t*angle);
        }
        MP s=1-t;
        if (p.size()==2) return p[0]*s+p[1]*t;
        if (p.size()==3) return p[0]*(s*s)+p[1]*(2*s*t)+p[2]*(t*t);
        return p[0]*(s*s*s)+p[1]*(3*s*s*t)+p[2]*(3*s*t*t)+p[3]*(t*t*t);
    }
    Hull clip(MP l,MP r) const {
        if (arc()) {
            V mid=at((l+r)/2)-centre;
            return {at(l),centre+mid*(1/cos((r-l)*angle/2)),at(r)};
        }
        auto derivative=[&](MP t) {
            MP z=1-t;
            if (p.size()==3) return ((p[1]-p[0])*z+(p[2]-p[1])*t)*2;
            return ((p[1]-p[0])*(z*z)+(p[2]-p[1])*(2*t*z)+(p[3]-p[2])*(t*t))*3;
        };
        Hull h{at(l)};
        if (p.size()>=3) h.push_back(at(l)+derivative(l)*((r-l)/(p.size()-1)));
        if (p.size()==4) h.push_back(at(r)-derivative(r)*((r-l)/3));
        h.push_back(at(r));
        return h;
    }
};
using Curves=std::vector<Curve>;
Curves reference(std::vector<Subpath> const &paths,double shift)
{
    Curves out;
    auto read=[&](Point p){return vec(p)+V{shift,-shift};};
    for (size_t i=0;i<paths.size();++i) {
        auto const &path=paths[i];
        auto a=read(path.start);
        for (size_t j=0;j<path.commands.size();++j) {
            auto const &cmd=path.commands[j];
            auto b=read(cmd.end);
            Curve e{};
            e.path=i; e.command=j;
            e.p.push_back(a);
            if (auto q=std::get_if<Point>(&cmd.controls)) e.p.push_back(read(*q));
            if (auto c=std::get_if<std::array<Point,2>>(&cmd.controls))
                for (auto p:*c) e.p.push_back(read(p));
            if (auto arc=std::get_if<ArcTo>(&cmd.controls)) {
                if (arc->rx!=arc->ry || arc->large_arc) throw std::invalid_argument("E circle expected");
                V chord=b-a;
                MP h=sqrt(MP(arc->rx)*arc->rx-dp(chord,chord)/4);
                e.centre=(a+b)*MP(.5)+unit({-chord.y,chord.x})*(arc->sweep?h:-h);
                e.angle=atan2(cp(a-e.centre,b-e.centre),dp(a-e.centre,b-e.centre));
            }
            e.p.push_back(b);
            out.push_back(e);
            a=b;
        }
    }
    return out;
}
struct Stats {
    GKTest::LeafDigest outcomes;
    uint64_t digest=0,pairs=0,close=0,leaves=0,weak=0,diagonal=0,maps=0,probes=0;
    unsigned max_grid=0;
};
struct Minimum { MP d,t,u; };
Minimum minimize(Curve const &a,Curve const &b,Range x,Range y,int iterations)
{
    Minimum z{MP("1e80"),0,0};
    auto trial=[&](MP t,MP u) {
        if (t<x.a || t>x.b || u<y.a || u>y.b) return;
        auto q=a.at(t)-b.at(u);
        MP d=dp(q,q);
        if (d<z.d) z={d,t,u};
    };
    MP dx=(MP(x.b)-x.a)/4,dy=(MP(y.b)-y.a)/4;
    for (int i=0;i<=4;++i) for (int j=0;j<=4;++j) trial(x.a+i*dx,y.a+j*dy);
    // The coarse sampled minimum may tie all along the diagonal of two
    // translated arcs. Seed both closest endpoint projections independently.
    auto phase=[](Curve const &c,V p) -> MP {
        auto u=c.p.front()-c.centre,v=p-c.centre;
        if (length(v)==0) return 0;
        return atan2(cp(u,v),dp(u,v))/c.angle;
    };
    if (a.arc()) for (auto t:{y.a,y.b}) trial(phase(a,b.at(t)),t);
    if (b.arc()) for (auto t:{x.a,x.b}) trial(t,phase(b,a.at(t)));
    for (int k=0;k<iterations && z.d!=0;++k) {
        auto t=z.t,u=z.u;
        dx/=2; dy/=2;
        for (int i:{-1,0,1}) for (int j:{-1,0,1}) if (i || j) trial(t+i*dx,u+j*dy);
    }
    z.d=sqrt(z.d);
    return z;
}

struct Tile { Range a,b; bool apart; };
using Grid=std::map<std::pair<size_t,size_t>,std::vector<Tile>>;
Grid tiles(Cover const &c,Pieces const &p)
{
    Grid g;
    auto add=[&](Range a,Range b,bool apart) {
        g[{a.segment,b.segment}].push_back({a,b,apart});
        if (a.segment!=b.segment || a.a!=b.a || a.b!=b.b)
            g[{b.segment,a.segment}].push_back({b,a,apart});
    };
    for (auto const &d:c.index.diagonal) add(d.range,d.range,false);
    for (auto const &r:c.leaves) add(r.box.first,r.box.second,std::holds_alternative<Apart>(r.witness));
    auto const &plan=c.index;
    for (auto z:plan.culls) {
        auto &a=plan.nodes.at(z.first),&b=plan.nodes.at(z.second);
        for (size_t i=a.begin;i<a.end;++i) for (size_t j=b.begin;j<b.end;++j)
            add(p.initial.at(plan.order.at(i)).range,p.initial.at(plan.order.at(j)).range,true);
    }
    return g;
}
void partition(std::vector<Tile> const &v)
{
    using Event=std::tuple<double,bool,double,double>;
    std::vector<Event> events;
    MP area=0;
    for (auto const &[a,b,apart]:v) {
        ASSERT_TRUE(0<=a.a && a.a<a.b && a.b<=1 && 0<=b.a && b.a<b.b && b.b<=1);
        events.emplace_back(a.a,true,b.a,b.b);
        events.emplace_back(a.b,false,b.a,b.b);
        area+=(MP(a.b)-a.a)*(MP(b.b)-b.a);
    }
    std::sort(events.begin(),events.end());
    std::map<double,double> active;
    for (auto [x,open,l,h]:events) {
        if (open) {
            auto r=active.lower_bound(l);
            ASSERT_TRUE(r==active.end() || r->first>=h);
            ASSERT_TRUE(r==active.begin() || std::prev(r)->second<=l);
            active.emplace(l,h);
        } else {
            ASSERT_EQ(active.at(l),h);
            active.erase(l);
        }
    }
    EXPECT_TRUE(active.empty());
    EXPECT_EQ(area,1);
}

void depth(Pieces const &p,Range r)
{
    ASSERT_LE(r.depth,64u);
    for (auto const &q:p.initial) {
        auto s=q.range;
        if (s.segment!=r.segment || r.a<s.a || r.b>s.b) continue;
        ASSERT_LE(s.depth,r.depth);
        while (s.depth++<r.depth) {
            double m=std::midpoint(s.a,s.b);
            if (r.a>=m) s.a=m; else s.b=m;
        }
        ASSERT_EQ(s.a,r.a); ASSERT_EQ(s.b,r.b);
        return;
    }
    FAIL()<<"no containing initial interval";
}
void check_hull(Hull const &a,Bounds const &b)
{
    ASSERT_TRUE(a.size()==b.count || b.count==1);
    for (size_t i=0;i<a.size();++i) {
        auto q=b.controls[b.count==1?0:i];
        ASSERT_TRUE(q.x.lo<=a[i].x+tiny && q.x.hi>=a[i].x-tiny &&
                    q.y.lo<=a[i].y+tiny && q.y.hi>=a[i].y-tiny);
        ASSERT_LE(length(a[i]-a.front()),MP(b.radius)+tiny);
    }
}
void cone(Hull const &h,V d,bool half)
{
    bool any=false;
    for (size_t i=1;i<h.size();++i) {
        auto v=h[i]-h[i-1];
        if (length(v)<=tiny) continue;
        any=true;
        ASSERT_GT(dp(v,d),0);
        if (half) ASSERT_GE(2*dp(v,d)+tiny,length(v));
    }
    ASSERT_TRUE(any);
}
void signs(Hull const &a,Hull const &b,int sign)
{
    ASSERT_EQ(std::abs(sign),1);
    for (size_t i=1;i<a.size();++i) for (size_t j=1;j<b.size();++j) {
        auto u=a[i]-a[i-1],v=b[j]-b[j-1];
        if (length(u)>tiny && length(v)>tiny) ASSERT_GE(4*sign*cp(u,v)+tiny,length(u)*length(v));
    }
}
MP radial(Curve const &a,Hull const &h,Curve const &b)
{
    // Bound the actual range of squared distances by a scalar affine
    // hull. Take square roots directly at high precision.
    MP lo=1e40,hi=-1e40;
    for (auto q:h) {
        auto z=dp(q-b.centre,q-b.centre)-dp(q-a.centre,q-a.centre)+
               dp(a.p.front()-a.centre,a.p.front()-a.centre);
        lo=std::min(lo,z); hi=std::max(hi,z);
    }
    MP radius=length(b.p.front()-b.centre);
    return std::max({MP(0),sqrt(std::max(lo,MP(0)))-radius,radius-sqrt(hi)});
}
MP separation(Hull const &a,Hull const &b,Curve const &x1,Curve const &x2)
{
    auto x=a.back()-a.front(),y=b.back()-b.front();
    MP bound=x1.arc() && x2.arc()?std::max(radial(x1,a,x2),radial(x2,b,x1)):MP(0);
    for (auto d:{V{1,0},V{0,1},V{-x.y,x.x},V{-y.y,y.x}}) {
        if (length(d)<=tiny) continue;
        d=unit(d);
        MP l=1e40,h=-1e40;
        for (auto u:a) for (auto v:b) {
            auto z=dp(u-v,d);
            l=std::min(l,z); h=std::max(h,z);
        }
        bound=std::max({bound,l,-h});
    }
    MP ra=0,rb=0;
    for (auto u:a) ra=std::max(ra,length(u-a.front()));
    for (auto v:b) rb=std::max(rb,length(v-b.front()));
    return std::max(bound,length(a.front()-b.front())-ra-rb);
}
MP maximum(Hull const &a,Hull const &b)
{
    MP v=0;
    for (auto x:a) for (auto y:b) v=std::max(v,length(x-y));
    return v;
}

void elevate(Hull &a,size_t n)
{
    while (a.size()<n) {
        auto p=a;
        a.push_back(p.back());
        for (size_t i=1;i<p.size();++i) a[i]=(p[i-1]*MP(i)+p[i]*MP(p.size()-i))*(MP(1)/p.size());
    }
}
MP speed(Hull const &a)
{
    MP upper=0;
    for (size_t i=1;i<a.size();++i) upper=std::max(upper,length(a[i]-a[i-1]));
    return upper*(a.size()-1);
}

// Independent all-samples bound. The common clock is linear parameter
// for polynomial/angle maps, projected distance with clamped ends otherwise.
// A synchronized walk is an upper bound on fixed-end discrete Frechet.
// Represent huge dyadic grids by a uniform speed enclosure, never by silently
// truncating the grid. Check 257 explicit nodes in addition to this bound.
void match(Terminal const &r,Match const &m,Curves const &curves,MP eps,MP m2,Stats &stats)
{
    auto [x,y]=r.box;
    auto const &a=curves[x.segment],&b=curves[y.segment];
    ASSERT_EQ(m.a.segment,x.segment); ASSERT_EQ(m.b.segment,y.segment);
    ASSERT_TRUE(x.a<=m.a.a && m.a.a<m.a.b && m.a.b<=x.b);
    ASSERT_TRUE(y.a<=m.b.a && m.b.a<m.b.b && m.b.b<=y.b);
    ASSERT_TRUE(x.a==m.a.a || (m.reverse?y.b==m.b.b:y.a==m.b.a));
    ASSERT_TRUE(x.b==m.a.b || (m.reverse?y.a==m.b.a:y.b==m.b.b));
    ASSERT_LE(m.tube,eps);
    if (m.kind==Pairing::AllPairs) {
        ASSERT_LE(maximum(a.clip(x.a,x.b),b.clip(y.a,y.b)),MP(m.tube)+tiny);
        return;
    }
    ++stats.maps;
    V d=unit(vec(m.axis));
    cone(a.clip(x.a,x.b),d,true);
    cone(b.clip(y.a,y.b),d*(m.reverse?-1:1),true);
    MP x0=m.a.a,x1=m.a.b,y0=m.reverse?m.b.b:m.b.a,y1=m.reverse?m.b.a:m.b.b;
    auto u=a.clip(x0,x1),v=b.clip(y0,y1);
    MP l=dp(u.front(),d),h=dp(u.back(),d),s=dp(v.front(),d),t=dp(v.back(),d);
    MP first=std::min(l,s),last=std::max(h,t);
    MP width=0,rate=0,upper=0;
    bool proj=m.kind==Pairing::Projection;
    if (proj) {
        ASSERT_LT(std::max(l,s),std::min(h,t));
        MP top=-1e30,bottom=1e30;
        for (auto hull:{&u,&v}) for (auto z:*hull) {
            auto k=cp(d,z);
            top=std::max(top,k); bottom=std::min(bottom,k);
        }
        width=top-bottom;
        upper=length({width,std::max(abs(l-s),abs(h-t))});
        rate=2*(last-first);
    } else if (a.arc() && b.arc()) {
        MP alpha=a.angle*(x1-x0),beta=b.angle*(y1-y0);
        auto start=u.front()-a.centre,other=v.front()-b.centre;

        upper=length(a.centre-b.centre)+length(start-other)+length(other)*abs(alpha-beta);
        if (alpha*beta>0)
            upper=std::min(upper,length(u.front()-v.front())+abs(alpha)*length(start-other)+length(other)*abs(alpha-beta));
        // Independent true radii and signed sweep. Factor the two unit
        // rotations about their start. The transverse term changes sign
        // for opposite angular directions.
        auto dv=alpha*beta>0?start-other:start+other;
        upper=std::min(upper,length(u.front()-v.front())+alpha*alpha*length(start-other)/2+
                             abs(alpha)*length(dv)+length(other)*abs(abs(alpha)-abs(beta)));
        rate=std::max(length(start)*abs(alpha),length(other)*abs(beta));
    } else {
        ASSERT_FALSE(a.arc() || b.arc());
        elevate(u,v.size()); elevate(v,u.size());
        for (size_t j=0;j<u.size();++j) upper=std::max(upper,length(u[j]-v[j]));
        rate=std::max(speed(u),speed(v));
    }
    ASSERT_LE(upper,MP(m.tube)+tiny);
    unsigned depth=8;
    MP spacing=rate/256;
    while (spacing>MP(m.tube)/16+ldexp(m2,-60) && depth<80) { spacing/=2; ++depth; }
    ASSERT_LT(depth,80u);
    stats.max_grid=std::max(stats.max_grid,depth);
    MP frechet=0;
    for (int i=0;i<=256;++i) {
        MP f=MP(i)/256;
        if (proj) {
            // Both normal coordinates are enclosed by the transverse hull.
            MP z=first+(last-first)*f;
            frechet=std::max(frechet,length({width,std::clamp(z,l,h)-std::clamp(z,s,t)}));
        } else {
            frechet=std::max(frechet,length(a.at(x0+(x1-x0)*f)-b.at(y0+(y1-y0)*f)));
        }
    }
    ASSERT_LE(frechet,MP(m.tube)+spacing+tiny);
    // Locator: first move to a matched pair. In the overhang case
    // both unmatched parameters are on opposite sides of that pair.
    for (int i=0;i<256;++i) {
        MP f=MP(i)/255;
        MP ta=x0+(x1-x0)*f,tb=y0+(y1-y0)*f;
        MP ax=dp(a.at(ta),d),bx=dp(b.at(tb),d);
        MP paired=proj?std::clamp(ax,s,t):bx;
        MP sample=dp(b.at(MP(y.a)+(MP(y.b)-y.a)*((73*i)%256)/255),d);
        ASSERT_LE(abs(paired-sample),abs(ax-sample)+m.tube+tiny);
        if (abs(ax-sample)<=eps/2) ASSERT_LE(2*abs(paired-sample),3*eps+tiny);
    }
}

void apart(Curve const &a,Curve const &b,Range x,Range y,MP eps)
{
    for (auto t:{x.a,x.b}) for (auto u:{y.a,y.b})
        ASSERT_GT(length(a.at(t)-b.at(u)),eps/2);
    for (int i=0;i<64;++i) {
        MP t=MP(x.a)+(MP(x.b)-x.a)*(2*i+1)/128;
        MP u=MP(y.a)+(MP(y.b)-y.a)*(2*((i*29+1)%64)+1)/128;
        ASSERT_GT(length(a.at(t)-b.at(u)),eps/2);
    }
    auto z=minimize(a,b,x,y,8);
    ASSERT_GT(z.d,eps/2);
}

void leaf(Curves const &curves,Pieces const &p,Terminal const &r,Cover::Hulls const &h,Stats &stats)
{
    auto [x,y]=r.box;
    depth(p,x); depth(p,y);
    auto const &a=curves.at(x.segment),&b=curves.at(y.segment);
    MP eps=p.eps;
    auto u=a.clip(x.a,x.b),v=b.clip(y.a,y.b);
    check_hull(u,h.a); check_hull(v,h.b);
    EXPECT_GE(separation(u,v,a,b)+tiny,r.distances.lo);
    EXPECT_LE(maximum(u,v),MP(r.distances.hi)+tiny);
    for (auto z:{x,y}) {
        GKTest::hash(stats.digest,{z.a,z.b});
        GKTest::hash(stats.digest,{double(z.segment),double(z.depth)});
    }
    GKTest::hash(stats.digest,r.distances);
    GKTest::hash(stats.digest,Interval(double(r.witness.index())));
    if (std::holds_alternative<Apart>(r.witness)) {
        ASSERT_GT(r.distances.lo,eps/2);
        return apart(a,b,x,y,eps);
    }
    if (auto m=std::get_if<Match>(&r.witness)) {
        GKTest::hash(stats.digest,Interval(m->tube));
        return match(r,*m,curves,eps,p.magnitude>65536?1048576:65536,stats);
    }
    MP t=0,s=0,eta=0;
    int scale=4;
    if (auto j=std::get_if<Joint>(&r.witness)) {
        auto &one=j->first_ends?a:b,&two=j->first_ends?b:a;
        ASSERT_EQ(one.path,two.path);
        auto from=j->first_ends?x:y,to=j->first_ends?y:x;
        if (from.segment==to.segment) ASSERT_EQ(from.b,to.a);
        else {
            ASSERT_EQ(from.b,1); ASSERT_EQ(to.a,0);
            ASSERT_TRUE(one.command+1==two.command || (one.command==3 && two.command==0));
        }
        t=j->first_ends?x.b:x.a; s=j->first_ends?y.a:y.b;
        ASSERT_LE(length(a.at(t)-b.at(s)),tiny);
        if (j->transverse_sign) signs(u,v,j->transverse_sign);
        else {
            cone(u,unit(vec(j->axis)),true); cone(v,unit(vec(j->axis)),true);
            scale=2;
        }
    } else {
        auto z=std::get<Cross>(r.witness);
        signs(u,v,z.sign);
        t=z.t; s=z.u; eta=z.residual;
        ASSERT_TRUE(x.a<=t && t<=x.b && y.a<=s && s<=y.b);
        ASSERT_LE(length(a.at(t)-b.at(s)),eta+tiny);
        ASSERT_LE(eta,eps/64);
    }
    auto left=a.at(t),right=b.at(s);
    for (int i=0;i<256;++i) {
        auto q=a.at(MP(x.a)+(MP(x.b)-x.a)*i/255);
        auto h=b.at(MP(y.a)+(MP(y.b)-y.a)*((i*157)%256)/255);
        ASSERT_LE(std::max(length(q-left),length(h-right)),scale*(length(q-h)+eta)+tiny);
    }
}

MP ordinate(Curve const &c,Traversal r,V d,MP x)
{
    MP a=r.from,b=r.to;
    for (int i=0;i<110;++i) {
        MP m=(a+b)/2;
        if (dp(c.at(m),d)<x) a=m; else b=m;
    }
    return cp(d,c.at((a+b)/2));
}
void stretch(Curves const &curves,Stretch const &s,MP eps)
{
    auto const &m=*s.map;
    auto const &a=curves[m.a.segment],&b=curves[m.b.segment];
    ASSERT_LE(m.tube,9*eps/8);
    ASSERT_LE(length(a.at(m.a.from)-b.at(m.b.from)),eps+tiny);
    ASSERT_LE(length(a.at(m.a.to)-b.at(m.b.to)),eps+tiny);
    for (auto const &f:{s.entry,s.exit}) if (f.side) {
        V d=unit(vec(f.axis));
        auto const &u=curves[f.a.segment],&v=curves[f.b.segment];
        for (MP z:{length(u.at(f.a.to)-u.at(f.a.from)),length(v.at(f.b.to)-v.at(f.b.from))}) {
            EXPECT_GE(z,2*eps); EXPECT_LE(z,4*eps);
        }
        auto y=ordinate(v,f.b,d,f.x)-ordinate(u,f.a,d,f.x);
        EXPECT_GT(f.side*y,0);
    }
    auto const &g=s.gap;
    if (g.decision==Gap::Decision::Bundle) return;
    V d=unit(vec(g.axis));
    Traversal u{m.a.segment,s.entry.a.from,s.exit.a.to},v{m.b.segment,s.entry.b.from,s.exit.b.to};
    auto value=[&](MP x){return g.side*(ordinate(b,v,d,x)-ordinate(a,u,d,x));};
    MP l=g.domain.lo,h=g.domain.hi;
    for (int i=0;i<96;++i) {
        MP x=(2*l+h)/3,y=(l+2*h)/3;
        if (value(x)<value(y)) h=y; else l=x;
    }
    MP z=value((l+h)/2);
    EXPECT_LE(MP(g.minimum.lo)-MP("1e-26"),z);
    EXPECT_GE(MP(g.minimum.hi)+MP("1e-26"),z);
    int n=g.decision==Gap::Decision::TwoRoots?2:g.decision==Gap::Decision::Touch?1:0;
    for (int i=0;i<n;++i) {
        auto q=g.links[i];
        EXPECT_LE(length(a.at(q.t)-b.at(q.u)),MP(q.residual)+tiny);
        EXPECT_LE(q.residual,n==2?eps/16:eps/2);
        if (n==2) EXPECT_LT(value(q.root.lo)*value(q.root.hi),0);
    }
}

// Compare the stored implementation to the independent definition, including
// overhangs. The returned interval is the observation, never the reference.
void observe(Curves const &curves,Pieces const &p,Relation const &m,Work &w)
{
    using Form=Correspondence::Form;
    if (m->form==Form::Joined) {
        ASSERT_EQ(m->left->a.to,m->right->a.from);
        ASSERT_EQ(m->left->b.to,m->right->b.from);
        ASSERT_GE(m->tube,std::max(m->left->tube,m->right->tube));
        observe(curves,p,m->left,w);
        observe(curves,p,m->right,w);
        return;
    }
    for (bool inverse:{false,true}) {
        auto s=inverse?m->b:m->a,t=inverse?m->a:m->b;
        auto const &a=curves[s.segment],&b=curves[t.segment];
        for (double u:{s.from,std::midpoint(s.from,s.to),s.to}) {
            auto q=mapped(p,m,Interval(u),inverse,w);
            ASSERT_TRUE(q) << q.detail;
            auto box=*q.value;
            if (s.from==s.to) {
                EXPECT_TRUE(box.contains(t.from) && box.contains(t.to));
                continue;
            }
            if (m->form==Form::Linear) {
                MP v=MP(t.from)+(MP(t.to)-t.from)*(MP(u)-s.from)/(MP(s.to)-s.from);
                ASSERT_TRUE(box.lo<=v+tiny && box.hi>=v-tiny);
            } else {
                auto d=unit(vec(m->axis));
                auto first=dp(b.at(t.from),d),last=dp(b.at(t.to),d);
                ASSERT_LT(first,last);
                auto target=std::clamp(dp(a.at(u),d),first,last);
                auto lower=dp(b.at(t.from<t.to?box.lo:box.hi),d);
                auto upper=dp(b.at(t.from<t.to?box.hi:box.lo),d);
                ASSERT_LE(lower,(u==s.from?first:target)+tiny);
                ASSERT_GE(upper,(u==s.to?last:target)-tiny);
            }
        }
    }
}

void verify(Curves const &curves,Pieces const &p,Cover const &cv,Contacts const &cs,Grid const &g,Stats &stats)
{
    ASSERT_EQ(curves.size(),p.segments.size());
    ASSERT_EQ(g.size(),curves.size()*curves.size());
    for (auto const &item:g) {
        partition(item.second);
        for (auto const &q:item.second) if (q.apart) {
            auto a=curves[q.a.segment].clip(q.a.a,q.a.b),b=curves[q.b.segment].clip(q.b.a,q.b.b);
            ASSERT_GT(separation(a,b,curves[q.a.segment],curves[q.b.segment]),MP(p.eps)/2);
        }
    }
    for (auto const &d:cv.index.diagonal) {
        ++stats.diagonal;
        depth(p,d.range);
        auto h=curves[d.range.segment].clip(d.range.a,d.range.b);
        if (d.axis) {
            stats.weak+=d.proof==Projection::Strict;
            cone(h,unit(vec(*d.axis)),d.proof==Projection::HalfLength);
        } else {
            EXPECT_LE(maximum(h,h),MP(d.upper)+tiny);
            EXPECT_LE(d.upper,p.eps);
        }
    }
    for (auto const &r:cv.leaves) {
        ++stats.leaves;
        leaf(curves,p,r,cv.replay.at(&r-cv.leaves.data()),stats);
        if (::testing::Test::HasFailure()) return;
    }
    CancelToken cancel;
    Work w({},cancel);
    size_t next=0;
    for (auto const &s:cs.stretches) {
        EXPECT_EQ(s.begin,next);
        next=s.end;
        observe(curves,p,s.map,w);
        stretch(curves,s,p.eps);
        GKTest::hash(stats.digest,{double(s.contact),s.map->tube});
    }
    EXPECT_EQ(next,cs.near.size());
}

void batch(Curves const &curves,Grid const &grid,size_t a,size_t b,double eps,uint64_t seed,Stats &stats)
{
    auto const &boxes=grid.at({a,b});
    auto const &x=curves[a],&y=curves[b];
    auto z=minimize(x,y,{a},{b},60);
    if (a==b) {
        // Prefer a nonlocal return over the tautological zero on the diagonal.
        z=minimize(x,y,{a,0,.5},{b,.5,1},60);
        if (x.p.size()==4 && x.p[1].x-x.p[0].x==3 && x.p[1].y-x.p[0].y==4) {
            z.t=(2-sqrt(MP(3)))/4;
            z.u=1-z.t;
        }
    }
    std::mt19937_64 rng(seed);
    // Two stratified 256 x 256 grids. Each takes 50000 different pairs
    // in seeded row permutations. Reuse high-precision values per row/column.
    for (bool close:{false,true}) {
        std::array<MP,256> t,u;
        std::array<V,256> q,r;
        for (int i=0;i<256;++i) {
            auto sample=[&](MP centre)->MP {
                auto random=MP(rng())/ldexp(MP(1),64);
                if (!close) return (MP(i)+random)/256;
                auto radius=MP(eps)*ldexp(MP(1),i%17-10);
                MP l=std::max(MP(0),centre-radius),h=std::min(MP(1),centre+radius);
                return l+(h-l)*random;
            };
            q[i]=x.at(t[i]=sample(z.t));
            r[i]=y.at(u[i]=sample(z.u));
        }
        unsigned total=0;
        for (unsigned i=0;i<256;++i) {
            std::vector<Tile const *> row;
            for (auto const &v:boxes) if (v.a.a<=t[i] && t[i]<=v.a.b) row.push_back(&v);
            unsigned start=rng()%256;
            for (unsigned j=0;j<195+(i<80);++j) {
                unsigned k=(start+73*j)%256;
                ++total;
                auto v=q[i]-r[k];
                if (dp(v,v)>MP(eps)*eps/4) continue;
                bool found=false;
                for (auto tile:row) if (tile->b.a<=u[k] && u[k]<=tile->b.b) {
                    ASSERT_FALSE(tile->apart);
                    found=true;
                }
                ASSERT_TRUE(found);
                ++stats.close;
            }
        }
        ASSERT_EQ(total,50000u);
        stats.probes+=total;
    }
    ++stats.pairs;
}

struct Case { std::vector<Subpath> paths; size_t a=0,b=1; };
Case fixture(int i,double e)
{
    auto line=[](double l,double r,double y=0.){ return F::polygon({{l,y},{r,y}},false); };
    auto a=line(0,1);
    if (i<21) {
        double k[]={0,.125,.5,.75,1,2,16};
        double y=k[i/3]*e;
        Subpath q{{0,y},{{{1,y},Point(0,y)}},false,{}};
        return {{a,i%3==0?line(0,1,y):i%3==1?line(1,0,y):q}};
    }
    if (i<30) {
        double m=.5;
        for (int j=20;j<i;++j) m/=10;
        return {{a,F::polygon({{0,-m},{1,m}},false)}};
    }
    auto circle=F::circle(0,0,50);
    switch (i) {
        case 30: return {{a,line(.5,1.5)}};
        case 31: return {{a,F::polygon({{1,-1},{1,1}},false)}};
        case 32: return {{a,F::cubic({0,0},{0,0},{1,0},{1,1})}};
        case 33: return {{a,line(0,0)}};
        case 34: return {{F::cubic({0,0},{3,4},{-2,4},{1,0})},0,0};
        case 35: return {{F::cubic({3,-1},{-1,1},{-1,-1},{3,1})},0,0};
        case 36: return {{F::cubic({0,0},{1,0},{-1,0},{0,0})},0,0};
        case 37: return {{circle,F::circle(60,0,50)},0,5};
        case 38: return {{circle,F::circle(100,0,50)},0,5};
        case 39: return {{circle,F::circle(25,0,25)},0,4};
        case 40: return {{circle,circle},0,4};
        case 41: return {{circle,F::circle(0,0,50,true)},0,7};
        case 42: return {{circle,F::circle(1e-6,0,50)},0,4};
        case 43: return {{circle,F::circle(1e-9,0,50)},0,4};
        case 44: return {{circle,F::circle(0,0,50,false,37*acos(-1.)/180)},0,4};
        case 45: {
            auto arc=F::circle(0,0,1);
            arc.commands.resize(1); arc.closed=false;
            double h=4*(sqrt(2.)-1)/3;
            return {{arc,F::cubic({1,0},{1,h},{h,1},{0,1})}};
        }
        case 46: return {{F::polygon({{0,0},{1,0},{1,1}},false)}};
        case 47: return {{F::polygon({{0,0},{1,0},{2,0}},false)}};
        case 48: return {{F::cubic({0,0},{1e-8/3,100},{2e-8/3,100},{1e-8,0})},0,0};
        default: throw std::invalid_argument("E fixture");
    }
}

void run(int i,bool shifted,Stats &stats,bool long_run)
{
    SCOPED_TRACE(i);
    SCOPED_TRACE(shifted);
    double e=shifted?0x1p-20:0x1p-24,offset=shifted?1048000:0;
    auto [paths,a,b]=fixture(i,e);
    auto curves=reference(paths,offset);
    CancelToken cancel;
    Limits limits;
    limits.pairs=100000; limits.bytes=256*1024*1024;
    Work w(limits,cancel);
    auto p=make_pieces({{{paths,Geom::Affine(1,0,0,1,offset,-offset),FillRule::NonZero,true,0}}},e,w);
    ASSERT_TRUE(p) << p.detail;
    auto cv=pair_cover(*p.value,w,true);
    ASSERT_TRUE(cv) << cv.detail;
    stats.outcomes.add(*cv.value,*p.value);
    Work compact(limits,cancel);
    auto small=pair_cover(*p.value,compact);
    ASSERT_TRUE(small) << small.detail;
    GKTest::LeafDigest full,retained;
    full.add(*cv.value,*p.value);
    retained.add(*small.value,*p.value);
    EXPECT_EQ(full.bits,retained.bits);
    EXPECT_EQ(cv.value->leaves.size(),small.value->leaves.size()+small.value->apart);
    EXPECT_EQ(cv.value->apart,small.value->apart);
    EXPECT_TRUE(small.value->replay.empty());
    if (long_run) std::cout<<"covered "<<i<<" boxes="<<cv.value->leaves.size()<<std::endl;
    auto cs=contacts(*p.value,*cv.value,w);
    ASSERT_TRUE(cs) << cs.detail;
    if (long_run) std::cout<<"case "<<i<<" shifted="<<shifted<<" leaves="<<cv.value->leaves.size()
                          <<" stretches="<<cs.value->stretches.size()<<std::endl;
    auto grid=tiles(*cv.value,*p.value);
    verify(curves,*p.value,*cv.value,*cs.value,grid,stats);
    if (long_run) {
        auto before=stats.close;
        batch(curves,grid,a,b,e,0x3500+2*i+shifted,stats);
        if (i==42 || i==44) EXPECT_GT(stats.close,before);
    }
}
void report(Stats const &s)
{
    std::cout<<"batch pairs="<<s.pairs<<" probes="<<s.probes<<" close="<<s.close<<" maps="<<s.maps
             <<" leaves="<<s.leaves<<" weak="<<s.weak<<"/"<<s.diagonal<<" maxGridPower="<<s.max_grid
             <<" digest="<<std::hex<<s.digest<<" contacts="<<s.outcomes.bits<<std::dec<<'\n';
}
TEST(GKIndependent, RoutineE)
{
    Stats s;
    for (int i:{0,1,2,4,12,13,18,21,29,30,31,33,34,40,46,47}) {
        run(i,false,s,false);
        ASSERT_FALSE(::testing::Test::HasFailure());
    }
    report(s);
}
TEST(GKIndependent, SeededE)
{
    auto value=std::getenv("GK_E_BATCH");
    if (!value) GTEST_SKIP()<<"Set GK_E_BATCH to first,last inclusive in [0,97]";
    int first=-1,last=-1;
    ASSERT_EQ(std::sscanf(value,"%d,%d",&first,&last),2);
    ASSERT_TRUE(first>=0 && first<=last && last<98);
    Stats stats;
    for (int id=first;id<=last;++id) {
        run(id/2,id%2,stats,true);
        ASSERT_FALSE(::testing::Test::HasFailure());
    }
    report(stats);
}
} // namespace

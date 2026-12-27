// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_JUDGE_SETS
#define PROOF_GK_JUDGE_SETS
#include "geom-kernel/api.h"
#include "fixtures.h"
#include <numbers>

namespace GKTest::Judge {
using namespace Proof::GK;
using Fixtures::rectangle;
using Fixtures::polygon;

constexpr char const *kinds[]={"line","arc","cubic","mixed","art","art","shared","gap3","gap5","gap7"};
constexpr char const *variants[]={"base","swap","turn90","turn37","half","double","triple","third","move"};

inline Subpath ellipse(double x,double y,double a,double b)
{
    Subpath p{{x+a,y},{},true,{}};
    for (Point q:{Point(x,y+b),Point(x-a,y),Point(x,y-b),p.start})
        p.commands.push_back({q,ArcTo{a,b,0,false,true}});
    return p;
}
inline Subpath leaf(double x,double y,double a,double b)
{
    return {{x,y},{{{x+a,y+b},std::array{Point(x+.6*a,y),Point(x+a,y+.3*b)}},
                   {{x,y},std::array{Point(x+.4*a,y+b),Point(x,y+.7*b)}}},true,{}};
}
inline Subpath rounded(double x,double y,double w,double h,double r)
{
    ArcTo g{r,r,0,false,true};
    return {{x+r,y},{{{x+w-r,y}},{{x+w,y+r},g},{{x+w,y+h-r}},{{x+w-r,y+h},g},
                     {{x+r,y+h}},{{x,y+h-r},g},{{x,y+r}},{{x+r,y},g}},true,{}};
}

inline InputSet drawing(int seed,int variant,bool piles=false)
{
    std::mt19937_64 rng(0x6ca42500u+seed);
    auto random=[&](unsigned n){return unsigned(rng()%n);};
    auto unit=[&]{return random(1024)/1024.;};
    int i=piles?seed-3000:seed/10,kind=piles?0:seed%10;
    InputSet in;
    in.operands.resize(2);
    auto &a=in.operands[0],&b=in.operands[1];
    a.rule=i&1?FillRule::EvenOdd:FillRule::NonZero;
    b.rule=i&2?FillRule::EvenOdd:FillRule::NonZero;
    auto add=[&](int owner,Subpath p){(owner?b:a).paths.push_back(std::move(p));};
    if (kind==0) {
        // Crowded and sparse polygon stacks, including self-overlap within an operand.
        int n=2+i%39;
        for (int j=0;j<n;++j) {
            double x=12*unit(),y=17*unit(),w=2+5*unit(),h=1+4*unit();
            add(j%2,j%3?rectangle(x,y,w,h):
                polygon({{x,y},{x+w,y+.2*h},{x+.81*w,y+h},{x-.17*w,y+.7*h}}));
        }
    } else if (kind<=3) {
        int n=2+random(3);
        for (int j=0;j<n;++j) {
            double x=1.25*j+unit()*.3,y=unit(),u=1+unit()*.65,v=i%3?1+unit()*.75:u;
            if (kind==1 || (kind==3 && !j)) add(j%2,ellipse(x,y,u,v));
            else if (kind==2 || j==1) add(j%2,leaf(x-u,y-v,2*u,2*v));
            else add(j%2,rectangle(x-u,y-v,2*u,2*v));
        }
        if (kind==3) add(1,polygon({{-.7,.2},{.45,-1.6},{1.8,.6}}));
    } else if (kind<=5) {
        double x=1+unit(),y=.3+unit(),w=6+unit(),h=4+unit();
        switch ((i*2+kind-4)%7) {
            case 0: // A counter, a bar and a crop crossing the counter.
                add(0,rectangle(0,0,w,h));
                add(0,polygon({{x,1},{x,h-1},{w-1,h-1},{w-1,1}}));
                add(1,rectangle(-1,y,4.5,1.5));
                break;
            case 1:
                add(0,rounded(0,0,w,h,.5));
                add(1,rounded(x,y,w,h,.75));
                break;
            case 2: {
                Subpath p{{w,0},{},true,{}};
                for (int j=1;j<10;++j) {
                    double phi=j*std::numbers::pi/5,r=j%2?x:w;
                    p.commands.push_back({{r*cos(phi),r*sin(phi)}});
                }
                add(0,p);
                add(1,rectangle(-2,-y,6,2*y));
                break;
            }
            case 3:
                for (int j=0;j<9;++j) add(0,rectangle(j*.5,0,.0002+unit()*.01,h));
                add(1,rectangle(-1,y,w,1));
                break;
            case 4: {
                auto p=leaf(x,y,w,h);
                add(0,p); add(1,p);
                // Repeated traversals, including parity cancellation.
                if (i%3) add(0,p);
                break;
            }
            case 5:
                add(0,leaf(-2,y,w,h)); add(1,leaf(-2,y,w,h));
                b.to_kernel=Geom::Affine(-1,0,0,1,x,0);
                break;
            case 6:
                for (int j=0;j<16;++j) add((j+j/4)%2,rectangle(j%4*2,j/4*2,2,2));
                add(1,rectangle(x,y,4.5,h));
                break;
        }
    } else {
        double gap=std::array{0.,.001,.00001,.0000001}[kind-6];
        double w=3+unit()*2,h=5+unit(),start=i%3?unit():0;
        add(0,rectangle(0,0,w,h));
        add(1,rectangle(w+gap,start,2+unit(),i%3?h-start-.25:h));
        if (i%4==3) add(1,rectangle(-1,1.+unit(),2,1.25));
    }
    if (variant==1) std::swap(a,b);
    double angle=variant==3?37*std::numbers::pi/180:0;
    double scale=std::array{1.,1.,1.,1.,.5,2.,3.,1./3,1.}[variant];
    double x=variant==2?0:scale*cos(angle),y=variant==2?1:scale*sin(angle);
    double shift=variant==8?100000:0;
    for (auto &o:in.operands) o.to_kernel*=Geom::Affine(x,y,-y,x,shift,shift);
    return in;
}
}
#endif

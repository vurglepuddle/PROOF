// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_ARC_REFERENCE_H
#define PROOF_GK_ARC_REFERENCE_H
#include "reference.h"
#include "geom-kernel/arc-decode.h"

namespace GKTest {
using Proof::GK::ArcInput;
struct ReferenceArc { MP cx,cy,ux,uy,vx,vy,t0,delta; bool scaled; };
inline ReferenceArc reference(ArcInput const &a) {
    MP rotation=MP(a.rotation_degrees)*acos(MP(-1))/180;
    MP rx=abs(MP(a.rx)),ry=abs(MP(a.ry)),cp=cos(rotation),sp=sin(rotation);
    // sin(k*pi) evaluated with a rounded 256-bit pi is not exactly zero.
    // Use powers of i for exact quarter turns, including negative turns.
    MP turns=MP(a.rotation_degrees)/90;
    if (turns==floor(turns)) {
        constexpr int axis[]={1,0,-1,0};
        auto quadrant=static_cast<int>(turns-4*floor(turns/4));
        cp=axis[quadrant];
        sp=axis[(quadrant+3)%4];
    }
    MP dx=(MP(a.start[0])-MP(a.end[0]))/2,dy=(MP(a.start[1])-MP(a.end[1]))/2;
    MP x=cp*dx+sp*dy,y=-sp*dx+cp*dy;
    MP lambda=rx==ry ? (dx*dx+dy*dy)/(rx*rx) : x*x/(rx*rx)+y*y/(ry*ry);
    bool scaled=lambda>1;
    if(scaled) { MP scale=sqrt(lambda);rx*=scale;ry*=scale; }
    MP q=rx*rx*ry*ry-ry*ry*x*x-rx*rx*y*y;
    if(rx==ry&&!scaled) q=rx*rx*(rx*rx-dx*dx-dy*dy);
    MP coeff=scaled||q==0?MP(0):sqrt(q/(ry*ry*x*x+rx*rx*y*y));
    if(a.large_arc==a.sweep) coeff=-coeff;
    MP px=coeff*rx*y/ry,py=-coeff*ry*x/rx;
    MP cx=cp*px-sp*py+(MP(a.start[0])+MP(a.end[0]))/2;
    MP cy=sp*px+cp*py+(MP(a.start[1])+MP(a.end[1]))/2;
    MP sx=(x-px)/rx,sy=(y-py)/ry,ex=(-x-px)/rx,ey=(-y-py)/ry;
    MP t0=atan2(sy,sx),delta=atan2(sx*ey-sy*ex,sx*ex+sy*ey),pi=acos(MP(-1));
    if(a.sweep&&delta<0) delta+=2*pi;
    if(!a.sweep&&delta>0) delta-=2*pi;
    MP ux=rx*cp,uy=rx*sp,vx=-ry*sp,vy=ry*cp;
    auto const &m=a.to_kernel;
    return {MP(m[0])*cx+MP(m[2])*cy+MP(m[4]),MP(m[1])*cx+MP(m[3])*cy+MP(m[5]),
            MP(m[0])*ux+MP(m[2])*uy,MP(m[1])*ux+MP(m[3])*uy,
            MP(m[0])*vx+MP(m[2])*vy,MP(m[1])*vx+MP(m[3])*vy,t0,delta,scaled};
}
} // namespace GKTest
#endif

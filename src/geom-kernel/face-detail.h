// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_FACE_DETAIL_H
#define PROOF_GK_FACE_DETAIL_H
#include "arrangement.h"
#include "checked.h"
#include "pair-detail.h"

namespace Proof::GK::Detail {
constexpr size_t absent=size_t(-1);
template<class T> std::vector<T> storage(size_t size,Work &w,T initial={})
{
    take(w.reserve(size,sizeof(T)));
    return std::vector<T>(size,initial);
}
struct Crossing { Interval distance; size_t segment; int sign; };
struct Rays {
    Scene const &s;
    Topology const &top;
    Work &w;
    std::vector<Crossing> hits;
    std::vector<size_t> visited;
    size_t serial=0;
    Rays(Scene const &s,Topology const &t,Work &w):s(s),top(t),w(w),
        visited(storage<size_t>(std::max(t.components.size(),s.p.segments.size()),w)) {}
    bool cast(IPoint,bool original,size_t skip=absent);
    size_t face(IPoint);
    size_t face(Point p) { return face(vector_box(p)); }
    bool clear(Point,double);
};
void orders(Scene const &,Work &);
void walks(Scene const &,Topology &,Work &);
void nest(Topology &,Rays &);
void wind(Scene const &,Topology &,Work &);
void validate(Scene const &,Topology const &,Rays &,Diagnostics &,Work &);
Interval integral(Segment const &,IPoint,Work &);
}
#endif

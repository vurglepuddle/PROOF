// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_EVENT_DETAIL_H
#define PROOF_GK_EVENT_DETAIL_H
#include "events.h"
#include "checked.h"
#include "pair-detail.h"
#include <map>
#include <set>

namespace Proof::GK::Detail {
double distance(IPoint,IPoint);
[[noreturn]] void located(Work &,Pieces const &,Occurrence const &,Failure);
struct BuilderEvents {
    Pieces const &p;
    Contacts const &contacts;
    Work &w;
    Events e;
    using Index=std::map<Place,size_t>;
    Index index,insertions;
    using Order=std::tuple<size_t,bool,double,double>;
    std::set<Order> paired{};
    size_t popped=0;
    size_t cut(Place,bool partner=false);
    void seed(Cover const &,std::span<size_t const>);
    void close();
    void partner(size_t run,bool inverse,size_t id);
    void push(Index &,Place,size_t);
};
}
#endif

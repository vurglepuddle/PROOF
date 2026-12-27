// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_DISK_DETAIL_H
#define PROOF_GK_DISK_DETAIL_H
#include "strict-map.h"
#include "checked.h"
#include "pair-detail.h"
#include <span>
namespace Proof::GK::Detail {
struct Prefix {
    size_t id;
    Directions cone;
    IPoint first,tangent,exit;
    Interval curvature;
    Interval sector;
    IPoint collar;
};
Result<StrictCover> strict_exterior(StrictMap const &,Work &,std::span<unsigned char> rejected);
void certify_disks(StrictMap &,Emission const &,Work &,StrictFaults *);
void rotate(Disks &,Disk &,std::span<Prefix>,Emission const &,Work &);
[[noreturn]] void disk_failure(Disk const &,char const *predicate);
}
#endif

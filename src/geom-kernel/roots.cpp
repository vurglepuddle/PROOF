// SPDX-License-Identifier: GPL-2.0-or-later
#include "roots.h"
#include "checked.h"
#include <numeric>

namespace Proof::GK {
namespace {
using namespace Detail;
using Coeff = std::array<Interval,6>;

void include(RootCover &out,Interval range)
{
    if (out.count && (range.lo<=out.ranges[out.count-1].hi || out.count==out.ranges.size())) {
        auto &last=out.ranges[out.count-1];
        last=hull(last,range);
    } else out.ranges[out.count++]=range;
}

struct Task { Coeff c; double a,b; unsigned depth; };
Interval middle(Interval a,Interval b)
{
    if (a.lo==a.hi && a.lo==b.lo && a.hi==b.hi) return a;
    auto v=(a+b)*Interval(.5);
    if (!v.finite()) fail(Status::NumericalFailure,"root subdivision overflow");
    return intersection(v,hull(a,b));
}
}

Result<RootCover> enclose_roots(std::span<Interval const> c,unsigned depth,Work &w)
{
    return checked([&] {
        take(numeric_environment());
        if (c.empty() || c.size()>6 || depth>52) fail(Status::InvalidInput,"Bernstein search size");
        RootCover out;
        out.identically_zero=true;
        // Dyadic endpoints through depth 52 give exact bisections on [0,1].
        std::array<Task,53> stack{};
        size_t n=1;
        take(w.queue(n));
        stack[0].b=1;
        for (size_t i=0;i<c.size();++i) {
            if (!c[i].finite()) fail(Status::InvalidInput,"root coefficient");
            stack[0].c[i]=c[i];
            out.identically_zero &= c[i].lo==0 && c[i].hi==0;
        }
        while (n) {
            take(w.charge(Cost::Root));
            auto z=stack[--n];
            take(w.depth(z.depth));
            bool nonnegative=true,nonpositive=true,uncertain=true;
            for (size_t i=0;i<c.size();++i) {
                nonnegative &= z.c[i].nonnegative();
                nonpositive &= z.c[i].nonpositive();
                uncertain &= z.c[i].contains(0);
            }
            // Every Bernstein basis function is strictly positive inside.
            if (!uncertain && (nonnegative || nonpositive)) {
                if (z.c[0].contains(0)) include(out,Interval(z.a));
                if (z.c[c.size()-1].contains(0)) include(out,Interval(z.b));
            } else if (uncertain || z.depth==depth || out.count==out.ranges.size()) {
                include(out,{z.a,z.b});
            } else {
                auto m=std::midpoint(z.a,z.b);
                take(w.queue(n+2));
                auto &right=stack[n++],&left=stack[n++];
                right={{},m,z.b,z.depth+1};
                left={{},z.a,m,z.depth+1};
                for (size_t k=0;k<c.size();++k) {
                    left.c[k]=z.c[0];
                    right.c[c.size()-k-1]=z.c[c.size()-k-1];
                    for (size_t j=1;j<c.size()-k;++j) z.c[j-1]=middle(z.c[j-1],z.c[j]);
                }
            }
        }
        return out;
    });
}
} // namespace Proof::GK

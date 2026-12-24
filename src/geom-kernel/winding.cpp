// SPDX-License-Identifier: GPL-2.0-or-later
#include "face-detail.h"

namespace Proof::GK::Detail {
namespace {
void accumulate(int64_t &z,int64_t increment,bool subtract)
{
    if (subtract?__builtin_sub_overflow(z,increment,&z):__builtin_add_overflow(z,increment,&z))
        fail(Status::LimitExceeded,"integer winding overflow");
}
}

void wind(Scene const &s,Topology &t,Work &w)
{
    size_t n=s.in.operands.size(),faces=t.cells.size();
    if (n && faces>SIZE_MAX/n) fail(Status::LimitExceeded,"face winding table");
    t.winding=storage<int64_t>(faces*n,w);
    auto weights=[&](size_t k,auto add) {
        auto &e=s.b.edges[s.e.parts[k/2].edge];
        for (size_t j=e.weights_begin;j<e.weights_end;++j) {
            poll(w);
            auto &z=s.b.weights[j];
            add(z.operand,z.winding);
        }
    };
    auto sum=storage<int64_t>(n,w);
    auto &d=s.strict.disks;
    for (auto &disk:d.nodes) {
        poll(w);
        for (size_t j=disk.first;j<disk.last;++j) {
            size_t k=d.rotation[j];
            weights(k,[&](size_t i,int64_t z){accumulate(sum[i],z,k%2);});
        }
        for (size_t j=disk.first;j<disk.last;++j)
            weights(d.rotation[j],[&](size_t i,int64_t){
                if (sum[i]) fail(Status::NumericalFailure,"unbalanced winding at vertex");
            });
    }
    auto seen=storage<unsigned char>(faces,w);
    std::vector<size_t> queue;
    auto enqueue=[&](size_t f,size_t read) {
        take(w.queue(queue.size()+1-read));
        append(queue,f,w);
        seen[f]=1;
    };
    enqueue(0,0);
    for (size_t j=0;j<queue.size();++j) {
        size_t f=queue[j];
        for (size_t start:t.cells[f].walks) {
            size_t h=start;
            do {
                // From the face on the left towards the face on the
                // right subtract the forward jump, even at a bridge.
                size_t g=t.sides[h^1].face;
                for (size_t i=0;i<n;++i) {
                    step<Cost::Candidate>(w);
                    sum[i]=t.winding[f*n+i];
                }
                weights(h,[&](size_t i,int64_t z){accumulate(sum[i],z,!(h%2));});
                for (size_t i=0;i<n;++i) {
                    poll(w);
                    auto &target=t.winding[g*n+i];
                    if (seen[g] && target!=sum[i]) fail(Status::NumericalFailure,"inconsistent winding via twin");
                    target=sum[i];
                }
                if (!seen[g]) enqueue(g,j+1);
                h=t.sides[h].next;
            } while (h!=start);
        }
    }
    if (queue.size()!=faces) fail(Status::NumericalFailure,"unreachable face");
    for (size_t f=0;f<faces;++f) {
        auto covered=[&](size_t i) {
            poll(w);
            auto &op=s.in.operands[i];
            auto z=t.winding[f*n+i];
            if (op.cutter && z) fail(Status::NumericalFailure,"cutter with winding");
            return op.rule==FillRule::EvenOdd?z%2!=0:z!=0;
        };
        // In a dense arrangement the sum of the covering counts can
        // reach millions even with only a few hundred inputs.
        size_t count=0;
        for (size_t i=0;i<n;++i) count+=covered(i);
        if (!count) continue;
        take(w.reserve(count,sizeof(size_t)));
        auto &list=t.cells[f].covering;
        list.reserve(count);
        for (size_t i=0;i<n;++i) if (covered(i)) list.push_back(i);
    }
}
}

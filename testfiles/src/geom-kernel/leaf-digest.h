// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_LEAF_DIGEST_H
#define PROOF_GK_LEAF_DIGEST_H
#include "geom-kernel/pair-cover.h"
#include "reference.h"

namespace GKTest {
struct LeafDigest {
    uint64_t bits=1469598103934665603ULL;
    size_t apart=0,joint=0,cross=0,all=0,band=0;
    void word(uint64_t i) { bits=(bits^i)*1099511628211ULL; }
    void scalar(double x) { word(GKTest::bits(x)); }
    void range(Proof::GK::Range r) { word(r.segment); scalar(r.a); scalar(r.b); word(r.depth); }
    void axis(Geom::Point d) { scalar(d[0]); scalar(d[1]); }
    void bounds(Proof::GK::Bounds const &h) {
        word(h.count); scalar(h.radius); hash(bits,h.box.x); hash(bits,h.box.y);
        for (auto q:h.points()) { hash(bits,q.x); hash(bits,q.y); }
    }
    void add(Proof::GK::Cover const &c,Proof::GK::Pieces const &p) {
        using namespace Proof::GK;
        CancelToken token;
        Work w({},token);
        size_t i=0;
        apart+=c.apart;
        for (auto const &r:c.leaves) {
            ++i;
            if (std::holds_alternative<Apart>(r.witness)) continue;
            word(r.witness.index());
            range(r.box.first); range(r.box.second);
            if (!c.replay.empty()) {
                bounds(c.replay.at(i-1).a); bounds(c.replay.at(i-1).b);
            } else {
                bounds(restrict_piece(p,r.box.first,w).value.value().bounds);
                bounds(restrict_piece(p,r.box.second,w).value.value().bounds);
            }
            hash(bits,r.distances);
            if (auto j=std::get_if<Joint>(&r.witness)) {
                ++joint;
                word(j->first_ends); axis(j->axis); word(j->transverse_sign);
            } else if (auto x=std::get_if<Cross>(&r.witness)) {
                ++cross;
                scalar(x->t); scalar(x->u); scalar(x->residual); word(x->sign);
            } else {
                auto const &m=std::get<Match>(r.witness);
                (m.kind==Pairing::AllPairs?all:band)++;
                range(m.a); range(m.b); word(m.reverse); word(m.ambiguous);
                word(static_cast<unsigned>(m.kind)); axis(m.axis); scalar(m.tube);
            }
        }
    }
};
}
#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_MAP_DETAIL_H
#define PROOF_GK_MAP_DETAIL_H
#include "face-detail.h"

namespace Proof::GK {
class Arrangement {
public:
    std::shared_ptr<InputSet const> input;
    Pieces p;
    Cover cover;
    Contacts contacts;
    Vertices vertices;
    Bundles bundles;
    Emission e;
    StrictMap strict;
    Topology t;
    std::vector<Face> faces;
    std::vector<Vertex> nodes;
    std::vector<std::vector<SourceRef>> links;
    std::vector<Primitive> geometry;
    std::vector<Contour> edges;

    Scene scene() const {return {*input,p,cover,contacts,vertices,bundles,e,strict};}
    Diagnostics evidence;
    void expose(Work &);
};
namespace Detail {
Map build(std::shared_ptr<InputSet const>,Tolerances const &,Diagnostics &,Work &);
PathfinderResult extract(Map const &,PathfinderOp,PathfinderOptions const &,Diagnostics &,Work &,bool backwards=false);
}
}
#endif

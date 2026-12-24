// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_API_H
#define PROOF_GK_API_H
#include "diagnostics.h"
#include <span>

namespace Proof::GK {

// Structural validation borrows its arguments only for the call. Geometry
// certificates (incidence, winding, correspondence and orientation) are separate.
Result<bool> validate_input(InputSet const &, Work &);
Result<IPoint> page_point(Point, Geom::Affine const &);
Result<bool> validate_shape(Shape const &, InputSet const &, Work &);
Result<bool> validate_options(PathfinderOptions const &, PathfinderOp, size_t operands);
Result<double> page_scale(InputSet const &, Geom::Affine const &pen = {});
Result<Budget> admit(Tolerances const &, Entry const &);
Result<Metrics> page_metrics(Tolerances const &, Entry const &, Metrics const &local, double conversion);

// An arrangement owns its immutable snapshot and all views. No borrowed view
// or index may outlive it or be used against a different arrangement.
class Arrangement;
using Map = std::shared_ptr<Arrangement const>;

// These slices borrow the immutable map kept alive by View::owner. The origin
// is a vertex index. Follow next with the given face on the left. Geometry
// references the canonical edge's open contour and its complete source spans.
struct Side { size_t origin, twin, next, face, component, geometry; bool reversed; };
struct Face {
    std::span<size_t const> walks; // One starting side per boundary walk.
    std::span<size_t const> covering;
};
struct Vertex {
    Point position;
    IPoint enclosure;
    std::span<SourceRef const> links; // Includes split and collapsed occurrences.
};
struct View {
    Map owner;
    size_t exterior;
    std::span<Vertex const> vertices;
    std::span<Side const> sides;
    std::span<Face const> faces;
    std::span<Contour const> edges;
    std::span<Primitive const> primitives;
};
Outcome<View> view(Map const &, Work &);
// Use one span's local progress. For inverse queries supply a source bracket.
// The reference must belong to this very map (or a Shape retaining it).
Result<Interval> source_range(Map const &,SourceRef const &,Interval,bool inverse,Work &);

// Blocking calls. Input and cancellation remain valid until return. Limits
// apply to the entire operation. All disabled routes return named failures.
Outcome<Map> build_arrangement(std::shared_ptr<InputSet const>, Tolerances const &, Limits, CancelToken const &);
Outcome<PathfinderResult> pathfinder(Map const &, PathfinderOp, PathfinderOptions const &,
                                    Tolerances const &, Limits, CancelToken const &);
Outcome<Shape> boolean(InputSet const &two, BoolOp, Tolerances const &, Limits, CancelToken const &);
Outcome<Shape> outline_stroke(InputSet const &one, StrokeSpec const &, Tolerances const &, Limits, CancelToken const &);
Outcome<Shape> offset_path(InputSet const &one, OffsetSpec const &, Tolerances const &, Limits, CancelToken const &);

// Only the session owner may mutate this overlay. Hit::None is a resolved
// miss. Discard all handles after rebuilding the underlying arrangement.
struct Hit {
    enum class Kind { None, Face, Edge } kind = Kind::None;
    size_t id = 0;
    double parameter = 0;
};
class BuilderSession {
public:
    explicit BuilderSession(Map map) : _map(std::move(map)) {}
    using Faces = std::span<size_t const>;
    Outcome<Hit> hit(Point, double, Work &) const;
    Outcome<std::vector<size_t>> marquee(Point, Point, Work &) const;
    Outcome<Shape> outline(Faces, Work &) const;
    Outcome<bool> merge(Faces, size_t owner, Work &);
    Outcome<bool> erase_faces(Faces, Work &);
    Outcome<bool> erase_edge(size_t, Work &);
    Outcome<uint64_t> checkpoint(Work &) const;
    Outcome<bool> restore(uint64_t, Work &);
    Outcome<PathfinderResult> extract(PathfinderOptions const &, Tolerances const &, Work &) const;
private:
    Map _map;
};
} // namespace Proof::GK
#endif

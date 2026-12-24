// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_TYPES_H
#define PROOF_GK_TYPES_H
#include "interval.h"
#include "work-limits.h"
#include <2geom/affine.h>
#include <2geom/point.h>
#include <array>
#include <memory>
#include <variant>
#include <vector>

namespace Proof::GK {

// All records below own their fields by value unless marked shared. Indices
// are zero-based and local to the owning snapshot. Never retain document pointers.
using Point = Geom::Point;
enum class FillRule { NonZero, EvenOdd };
enum class Node { Corner, Smooth, Symmetric, Auto };

// Endpoint SVG parameters in source coordinates. Keep the original command
// (including signed radii and degrees) until the SVG normalization step.
struct ArcTo { double rx, ry, degrees; bool large_arc, sweep; };

// Start is the preceding end or the subpath start. monostate means line,
// one control quadratic and two controls cubic. All coordinates must be finite.
struct Command {
    Point end;
    std::variant<std::monostate, Point, std::array<Point, 2>, ArcTo> controls{};
};
struct Subpath {
    Point start;
    std::vector<Command> commands;
    bool closed = false;
    std::vector<Node> nodes; // Empty or one per stored point, including start.
};

// A cutter never acquires a fill. to_kernel must be finite and invertible.
// The caller tag is opaque. Use the index, not the tag, as operand identity.
struct Operand {
    std::vector<Subpath> paths;
    Geom::Affine to_kernel;
    FillRule rule = FillRule::NonZero;
    bool cutter = false;
    uint64_t tag = 0;
};

// Ordered back to front. Publish as shared_ptr<const InputSet> with no mutable
// aliases. Lengths are in page units before applying the positive output scale.
struct InputSet {
    std::vector<Operand> operands;
    double units_per_mm = 96.0 / 25.4;
    double output_scale = 1;
};

// Physical micrometres except eps (calculation units, 0 selects the floor).
// Never use a nonzero weld for a stroke or spend more than total on any metric.
struct Tolerances {
    double eps = 0, max_perturbation = .25, offset_fit = .25, arc_to_cubic = .25;
    double dash_position = .10, serialization = .10, total = 1;
};

// Caller supplies certified bounds, including constructed controls. sigma is
// micrometres per local unit including output_scale once. No radius means boolean.
// dash is a separate certified page charge only when it is absent from local tubes.
struct Entry {
    double magnitude, sigma;
    std::optional<double> radius{};
    double dash = 0;
    bool convert_arcs = false;
};
// Owned admission result in local units. This is not a final-region certificate.
struct Budget {
    double floor, eps, perturbation;
    double fit = 0, transition = 0, permitted_eps = 0;
};

enum class SourceKind { Original, ImplicitClose, GapBridge, OffsetLeft, OffsetRight,
                        EndNormal, Critical, Join, Cap, DashEnd };
struct Correspondence; // Immutable witness owned jointly with the source snapshot.

// Sorted source range in [0,1]. Traverse backwards iff reversed. A collapsed
// spine parameter needs a generated source and its own generator parameter.
// A null map denotes the exact affine range map only. Never discard a nonlinear
// witness, bracket, margin or plateau in order to use the affine representation.
struct SourceRef {
    size_t operand, path, segment;
    uint64_t tag;
    double t0 = 0, t1 = 1;
    bool reversed = false;
    SourceKind kind = SourceKind::Original;
    std::optional<size_t> dash{};
    std::shared_ptr<Correspondence const> map{};
    // Restrict canonical progress BEFORE applying the oriented witness.
    // A vertex query may use equal bounds, an edge never does.
    double progress0=0,progress1=1;
};

// Every primitive lives once in a shared immutable store. Traversal changes
// orientation only. Spans and sources below are in contour traversal order.
struct Primitive { Point start; Command command; };
struct EdgeUse { size_t primitive; bool reversed = false; };
struct Span { double from, to; }; // Nonempty output subrange of [0,1].
enum class ContourKind { Outer, Hole, Open };

// Adjacent sentinels delimit a half-open range. Every primitive has consecutive
// spans covering [0,1]. Every span has at least one simultaneous source, canonical
// first. Parent refers to a containing closed contour in this same shape.
struct Contour {
    ContourKind kind = ContourKind::Outer;
    std::optional<size_t> parent;
    std::vector<EdgeUse> edges;
    std::vector<Node> nodes; // One per anchor (open paths include the last end).
    std::vector<size_t> span_begin{0}, source_begin{0};
    // One original vertex per span boundary including the last. Index
    // view(shape.provenance).vertices for occurrence and drop witnesses.
    // An intermediate entry on a splice is not an output anchor.
    std::vector<size_t> span_vertices;
    std::vector<Span> spans;
    std::vector<SourceRef> sources;
};

// A complete compound result. Coverage is sorted back to front. No paint owner
// means explicit adapter paint is required. Empty success has no contours.
class Arrangement;
struct Shape {
    std::shared_ptr<std::vector<Primitive> const> geometry;
    std::vector<Contour> contours;
    std::vector<size_t> covering;
    std::optional<size_t> paint_owner;
    // Divide to Crop, with see_through given: the operands that show here, back to front.
    // Empty where none of those that cover it has a fill.
    std::vector<size_t> visible;
    // Owns the ordered witnesses, vertex links and collapsed sources even on empty success.
    std::shared_ptr<Arrangement const> provenance;
};
enum class BoolOp { Union, Difference, Intersection, Exclusion };
enum class PathfinderOp { Unite, MinusFront, MinusBack, Intersect, Exclude, Divide, Trim, Merge, Crop, Outline };
// Adapter-owned arrays have one element per operand when supplied. A missing
// required style is an error. Never deduce paint equivalence from geometry.
// see_through tells whether what lies under an operand still shows. Regions are then
// cut wherever something else shows, and the owner is the highest operand with a fill.
struct PathfinderOptions {
    std::vector<uint64_t> paint_class;
    std::vector<bool> has_fill, see_through;
    bool drop_unpainted = false, simplify = true, arcs_as_cubics = false;
};
struct PathfinderResult {
    std::vector<Shape> shapes;
    bool grouped = false, multi_component = false;
    std::shared_ptr<Arrangement const> provenance;
};

enum class Cap { Butt, Square, Round };
enum class Join { Miter, Bevel, Round };
enum class Align { Centre, Inside, Outside };
enum class WidthKind { Absent, Finite, DeviceHairline };
// The adapter owns the pen decision after a stretch. Lengths and phase are
// in that pen frame. Never infer a width for a device hairline.
struct StrokeSpec {
    Geom::Affine stroke_to_kernel;
    WidthKind kind = WidthKind::Finite;
    double width = 1, miter_limit = 4;
    Cap cap = Cap::Butt;
    Join join = Join::Miter;
    Align align = Align::Centre;
    FillRule align_rule = FillRule::NonZero;
    std::vector<double> dashes;
    double phase = 0;
    bool closed_dash_seam_joins = false;
};
// Signed finite distance. The closed fill rule is independent of open-path mode.
struct OffsetSpec {
    double distance = 0, miter_limit = 4;
    Join join = Join::Miter;
    FillRule rule = FillRule::NonZero;
    bool open_paths_as_strokes = true;
};
} // namespace Proof::GK
#endif

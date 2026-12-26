// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_COLORS_INK_PAINT_RESOLVER_H
#define INKSCAPE_COLORS_INK_PAINT_RESOLVER_H

#include "ink-table.h"
#include "colors/spaces/enum.h"
#include <variant>

class SPObject;
class SPStop;
class SPStyle;

namespace Inkscape::XML { class Node; }
namespace Inkscape::Ink {

struct UnknownPaint { std::string reason; };
struct SpotComponent { InkId ink; double tint; };

struct InkColour {
    SourceSpace source = SourceSpace::None;
    ProfileRef profile;
    std::array<double, 4> process{};
    unsigned n_process = 0; // number of source coordinates, including explicit zeros
    unsigned named_process = 0; // named process plates, even in a Separation
    std::vector<SpotComponent> spots; // membership, including tint zero
    double tint_all = 0;
};

struct Overprint {
    bool fill = false, stroke = false;
    std::optional<unsigned> mode; // absence is distinct from explicit OPM 0/1
    std::string unknown;
};
// Neither flag set leaves no attribute, which means none except inside type.
void write_overprint(XML::Node &, Overprint const &);

enum class PaintClass { Flat, Shading, Image };
enum class EffectiveSpace { DeviceCMYK, Other, Unknown };
struct EffectiveSpaces {
    // Set by the consumer after qualifying the operation and any implicit conversion.
    EffectiveSpace source = EffectiveSpace::Unknown;
    EffectiveSpace blend = EffectiveSpace::Unknown;
};

struct ColourantSet {
    bool all_process = false, all_spots = false, skip = false;
    unsigned cmyk_mask = 0;
    std::vector<InkId> spots;
    bool contains(InkId id) const;
};

struct PressTarget {
    ProfileRef cmyk; // absent until a destination is specified
    std::optional<std::vector<InkId>> plates; // absent means all document spots
};

// Selects the compatible-overprint blend result. Never a traversal mask.
// Pass the actual operation's coordinates after any explicit conversion.
std::variant<ColourantSet, UnknownPaint> painted_colourants(
    InkColour const &, PaintClass, bool overprint, std::optional<unsigned> mode, EffectiveSpaces,
    PressTarget const &target = {});

struct InkGradient {
    struct Stop {
        double offset, midpoint, alpha;
        InkColour colour;
    };
    std::string id;
    bool radial = false, perceptual = false, object_bbox = false;
    int spread = 0;
    std::array<double, 6> transform{};
    std::vector<double> geometry;
    std::vector<Stop> stops; // original membership, before lifting
    std::vector<InkId> spots; // union of named spots over the ramp
    std::optional<SourceSpace> process;
    ProfileRef profile;
};

struct PatternRef {
    std::string id, content_id; // look up content in this snapshot only
};
using ResolvedPaint = std::variant<std::monostate, InkColour, std::shared_ptr<InkGradient const>,
                                   PatternRef, UnknownPaint>;
struct Paint {
    ResolvedPaint value;
    double alpha = 1; // paint opacity times flat colour alpha, separate from object opacity
};

struct DocumentColourState {
    bool cmyk = false;
    ProfileRef assigned, working_rgb, working_cmyk, srgb;
    Colors::RenderingIntent intent;
    bool black_point_compensation = false;
    std::string unknown; // a declared mode or profile could not be resolved
};
struct InkContext {
    std::shared_ptr<InkTable const> inks;
    DocumentColourState colour;
    PressTarget target;
};

struct ItemPaint {
    std::string id, element;
    std::optional<std::size_t> parent; // instance tree, including shadow children of <use>
    bool cloned = false;
    Paint fill, stroke;
    Overprint overprint;
    double opacity = 1;
    int blend = 0;
    bool isolated = false, knockout = false;
    std::optional<bool> explicit_isolation, explicit_knockout;
    std::string unknown; // item semantics beyond the qualified paint subset
};

// Scoped to one main-thread capture of an up-to-date document. Never publish
// this object, its scratch caches or live style references to a worker.
class PaintResolver {
public:
    explicit PaintResolver(SPDocument &doc, PressTarget target = {});
    ~PaintResolver();
    InkContext const &context() const { return _context; }
    Paint fill(SPStyle const &, SPObject const &);
    Paint stroke(SPStyle const &, SPObject const &);
    // One original stop of a non-solid ramp, before choosing an interpolation
    // space. A solid swatch's ink lives on the swatch. Use fill/stroke for it.
    Paint gradient_stop(SPStop const &stop);
    static Overprint overprint(SPObject const &owner);
    static Overprint instance_overprint(SPObject const &owner);
private:
    struct State;
    std::unique_ptr<State> _state;
    InkContext _context;
};

struct InkSnapshot {
    // Freeze on the main thread. A new capture never reuses an old revision.
    static std::shared_ptr<InkSnapshot const> capture(SPDocument &doc, PressTarget target = {});
    std::uint64_t revision;
    InkContext context;
    std::vector<ItemPaint> items; // pre-order, including definitions and text spans
};

} // namespace Inkscape::Ink
#endif

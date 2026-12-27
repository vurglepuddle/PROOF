// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_STROKE_PLAN_H
#define INKSCAPE_STROKE_PLAN_H

#include "display/stroke-transform.h"
#include <optional>
#include <vector>
#include <string>
#include <unordered_set>

class SPItem;
class SPMask;
class SPUse;
namespace Inkscape {
namespace XML { class Node; }
class ObjectSet;

// Only editing commands enter here. XML, undo, reparenting, clone maintenance
// and import use the low-level setters and never request a stroke plan.
// Settle moves nothing: it makes an object that shows even pens under a skewed
// frame an ordinary one, as a stretch would have left it.
enum class TransformReason { Edit, Move, ReplaceMatrix, Stamp, Settle };

// Selection views and even their SPItems can disappear mid-command. Retain
// the originals until the walk ends. A detached original has no document.
class TransformTargets {
public:
    explicit TransformTargets(ObjectSet &);
    explicit TransformTargets(std::vector<SPItem *> items);
    ~TransformTargets();
    TransformTargets(TransformTargets const &) = delete;
    TransformTargets &operator=(TransformTargets const &) = delete;
    auto begin() const { return _items.begin(); }
    auto end() const { return _items.end(); }
    SPItem *current(size_t index) const;

private:
    std::vector<SPItem *> _items;
};

bool linked_shape(SPItem &item);
namespace UI {
void paste_size_separately(ObjectSet &selection, Geom::Point dimensions, bool apply_x, bool apply_y);
}

class StrokePlan {
public:
    StrokePlan(SPItem &root, Geom::Affine target, TransformReason why);
    bool active() const { return !_nodes.empty(); }
    bool valid() const { return _valid; }
    bool stretches() const { return _stretch && active(); }
    StrokeTransform const &root_preview() const { return _nodes.front().preview; }
    void preview(unsigned key) const;
    // Show what a clone shows as release leaves it. "after" is the frame of the
    // original there, "live" the one it is drawn in now, under "live_parent".
    // "expansion" is for strokes that aren't in the plan.
    void preview_clone(SPUse &use, double scale, Geom::Affine const &after, Geom::Affine const &live,
                       Geom::Affine const &live_parent, double expansion, unsigned key) const;
    void preview_shown(SPItem &shown, double scale, bool even, Geom::Affine const &after, Geom::Affine const &live,
                       Geom::Affine const &live_parent, double expansion, unsigned key) const;
    Geom::Affine const &root_frame() const { return _nodes.front().remaining; }
    SPItem *commit(ObjectSet *selection = nullptr);

private:
    struct Node {
        struct Pen {
            SPItem *item;
            double width, offset;
            std::vector<double> dashes;
        };
        std::vector<Pen> spans;
        SPItem *item;
        Geom::Affine target, embed, post, remaining;
        Geom::Affine before, after, live; // The whole frame: stored, after release, shown now.
        StrokeTransform preview;
        double width;
        double offset;
        std::vector<double> dashes;
        bool bake = false;
        bool convert = false;
        bool group = false;
        bool retained = false;
        bool even = false;
        bool use = false;
        double scale = 1; // Of a clone, afterwards.
        int host = -1;     // The node of the object whose mask this is in.
        bool still = false; // Art of a mask without a stroke of its own: it only moves along.
    };
    // The art of a mask, planned along with the object that shows through it.
    struct Masking {
        int host;
        SPMask *mask;
        bool own_units; // From parts of the object's box to the object's own space.
    };
    void plan(SPItem &, Geom::Affine target, Geom::Affine old_parent,
              Geom::Affine new_parent, Geom::Affine preview_parent, int host = -1);
    void plan_mask(int host);
    bool planned(SPMask const &mask) const;
    unsigned key_of(Node const &node, unsigned key) const;
    void own_masks();
    bool keep_links(SPItem &, bool shown = false);
    void plan_clones();
    struct Shown;
    void show(SPItem &, Geom::Affine const &after, Geom::Affine const &live, Geom::Affine const &live_parent,
              double scale, bool even, Shown const &) const;
    std::unordered_set<SPItem *> _fixed;  // Their paints stay with them.
    std::unordered_set<SPItem *> _frames; // Groups that keep their frame.
    std::unordered_set<SPItem *> _shown;  // Shown elsewhere too: the points stay as they are.
    std::vector<std::pair<SPUse *, double>> _clones; // Not in _nodes, and their scale afterwards.
    SPItem &_root;
    Geom::Affine _target;
    Geom::Affine _delta;
    std::vector<Node> _nodes;
    std::vector<Masking> _masks;
    bool _valid = true;
    bool _stretch = false;
    bool _reshape = false;
    bool _rigid = false;
    bool _preserve = false;
    bool _settle = false;
    double _factor = 1;
};

SPItem *transform_item(SPItem &, Geom::Affine target, TransformReason, ObjectSet * = nullptr);
// Store a pen in the object's own style, without writing the rest of the style again.
void write_pen(SPItem &, double width, double offset, std::vector<double> const &dashes);
// Give a clone an even pen this many times as wide, whether or not it needs one.
void set_clone_pen(SPUse &, double scale);
void show_clone_mask(SPItem &, unsigned key, Geom::Affine const &after, Geom::Affine const &live,
                     std::optional<double> scale);
// Multiply the widths of the strokes in "root", but for what its clones show.
void scale_strokes(SPItem &root, double expansion);
// The widths of what "root" holds were multiplied. Its clones of other art follow, and
// clones elsewhere of what it holds stay as they were.
void scale_clone_pens(SPItem &root, double expansion);
// Even out the pens of every clone that shows "root", or something in or around it.
void settle_clones(SPItem &root);
// Both width edits return true only to report that a clone's dashes had to scale
// despite the fixed-dashes setting. This is an advisory, not a success indicator.
// "width", in pixels on the page, was just written into the styles of "items". The clones in
// there show their originals' strokes: make those as wide too. A clone that shows several
// widths stays as it is, since only its original can make them the same.
bool match_clone_widths(std::vector<SPItem *> const &items, double width);
// Make every stroke in "items" this many times as wide, those that clones show too.
bool scale_stroke_widths(std::vector<SPItem *> const &items, double by, bool dashes);
// An original is being dragged. Show its clone with the transform "final".
void preview_clone_of(SPItem &original, SPUse &use, Geom::Affine const &final, unsigned key);
// Clones of the groups around an object show it too. Let them follow its drag, and stop that.
void preview_in_groups(SPItem &item, unsigned key);
void clear_preview_in_groups(SPItem &item, unsigned key);
void commit_transform_center(SPItem &, Geom::Point const &center);
void prepare_transform_paints(SPItem &, Geom::Affine const &delta,
                              std::unordered_set<SPItem *> const *fixed = nullptr);
void preview_fixed_paints(SPItem &, unsigned key, bool gradient, bool pattern,
                          Geom::Affine const &parent_delta = {},
                          std::unordered_set<SPItem *> const *fixed = nullptr);
} // namespace Inkscape
#endif

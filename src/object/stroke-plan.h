// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_STROKE_PLAN_H
#define INKSCAPE_STROKE_PLAN_H

#include "display/stroke-transform.h"
#include <optional>
#include <vector>
#include <string>
#include <unordered_set>

class SPItem;
namespace Inkscape {
class ObjectSet;

// Only editing commands enter here. XML, undo, reparenting, clone maintenance
// and import use the low-level setters and never request a stroke plan.
enum class TransformReason { Edit, Move, ReplaceMatrix, Stamp };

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
    StrokeTransform const &root_preview() const { return _nodes.front().preview; }
    void preview(unsigned key) const;
    void preview_copy(SPItem &shadow, unsigned key) const;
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
        StrokeTransform preview;
        double width;
        double offset;
        std::vector<double> dashes;
        bool bake = false;
        bool convert = false;
        bool group = false;
        bool retained = false;
        bool even = false;
    };
    void plan(SPItem &, Geom::Affine target, Geom::Affine old_parent,
              Geom::Affine new_parent, Geom::Affine preview_parent);
    bool keep_links(SPItem &);
    std::unordered_set<SPItem *> _fixed;
    std::unordered_set<SPItem *> _frames;
    SPItem &_root;
    Geom::Affine _target;
    Geom::Affine _delta;
    std::vector<Node> _nodes;
    bool _valid = true;
    bool _stretch = false;
    bool _reshape = false;
    bool _rigid = false;
    bool _preserve = false;
    bool _referenced = false;
    double _factor = 1;
};

SPItem *transform_item(SPItem &, Geom::Affine target, TransformReason, ObjectSet * = nullptr);
void commit_transform_center(SPItem &, Geom::Point const &center);
void prepare_transform_paints(SPItem &, Geom::Affine const &delta,
                              std::unordered_set<SPItem *> const *fixed = nullptr);
void preview_fixed_paints(SPItem &, unsigned key, bool gradient, bool pattern,
                          Geom::Affine const &parent_delta = {},
                          std::unordered_set<SPItem *> const *fixed = nullptr);
} // namespace Inkscape
#endif

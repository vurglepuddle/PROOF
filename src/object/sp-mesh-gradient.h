// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * TODO: insert short description here
 *//*
 * Authors: see git history
 *
 * Copyright (C) 2018 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */
#ifndef SP_MESH_GRADIENT_H
#define SP_MESH_GRADIENT_H

/** \file
 * SPMeshGradient: SVG <meshgradient> implementation.
 */

#include "svg/svg-length.h"
#include "sp-gradient.h"

/** Mesh gradient. */
class SPMeshGradient final : public SPGradient {
public:
    SPMeshGradient();
    ~SPMeshGradient() override;
    int tag() const override { return tag_of<decltype(*this)>; }

    SVGLength x;  // Upper left corner of meshgradient
    SVGLength y;  // Upper right corner of mesh
    SPMeshType type;
    bool type_set;

    PaintServerType getPaintType() const override { return PaintServerType::MESH_GRADIENT; }
    std::vector<std::vector<SPGradientPatch>> getGradientPatches() const override;
    /// PROOF: The patches to draw: those of the mesh, or the smaller ones a smooth (bicubic) mesh is made
    /// of, with their colours worked out in `space`.
    SPMeshNodeArray &drawnArray(std::shared_ptr<Inkscape::Colors::Space::AnySpace> const &space = {}) const;

protected:
    void update(SPCtx *ctx, unsigned flags) override;
    void build(SPDocument *document, Inkscape::XML::Node *repr) override;
    void set(SPAttr key, char const *value) override;
    Inkscape::XML::Node* write(Inkscape::XML::Document *xml_doc, Inkscape::XML::Node *repr, unsigned int flags) override;
};

#endif /* !SP_MESH_GRADIENT_H */

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_MESH_COPY_H
#define INKSCAPE_MESH_COPY_H

#include <vector>

class SPItem;
class SPMeshGradient;

/// Fit a separate mesh to each ordinary shape. Refuse the entire selection
/// if any shape already has a mesh fill. The caller owns the single undo step.
bool sp_items_copy_mesh_fill(std::vector<SPItem *> const &items, SPMeshGradient *mesh);

#endif

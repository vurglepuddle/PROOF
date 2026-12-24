// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_PATH_CHEMISTRY_H
#define SEEN_PATH_CHEMISTRY_H

/*
 * Here are handlers for modifying selections, specific to paths
 *
 * Authors:
 *   Lauris Kaplinski <lauris@kaplinski.com>
 *
 * Copyright (C) 1999-2002 authors
 * Copyright (C) 2001-2002 Ximian, Inc.
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <vector>

class SPDesktop;
class SPDocument;
class SPItem;
class SPObject;

class SPStyle;
namespace Inkscape {
class Selection;
class ObjectSet;
namespace XML {
class Node;
} // namespace XML

void convert_text_to_curves(SPDocument *);
void copy_object_properties(XML::Node *dest, XML::Node const *src);
// PROOF: whose paint one path made of this object takes. Type has its paint on its
// runs, and a path can take one: the first.
SPObject *paint_owner(SPItem const &item);
/// Give a path the paint of type. Its ink is often on its runs, not on the text object.
void copy_type_style(XML::Node *path, SPItem const &type);
// PROOF: what a new path needs, besides the style, to print as the object did:
// its overprint and its even stroke.
void copy_print_settings(XML::Node *path, SPItem const &item);
/// Write the stroke of "shown" onto a path in other coordinates: widths and dashes times "by".
void scale_stroke(XML::Node *path, SPStyle const &shown, double by);
// Paint in attributes instead of the style, as other programs write it.
void copy_paint_attributes(XML::Node *path, XML::Node const *src);
} // namespace Inkscape

typedef unsigned int guint32;

//void sp_selected_path_combine (SPDesktop *desktop, bool skip_undo = false);
//void sp_selected_path_break_apart (SPDesktop *desktop, bool skip_undo = false);
    //interactive=true only has an effect if desktop != NULL, i.e. if a GUI is available
//void sp_selected_path_to_curves (Inkscape::Selection *selection, SPDesktop *desktop, bool interactive = true);
//void sp_selected_to_lpeitems(ObjectSet *selection);
Inkscape::XML::Node *sp_selected_item_to_curved_repr(SPItem *item, guint32 text_grouping_policy);
//void sp_selected_path_reverse (SPDesktop *desktop);
bool sp_item_list_to_curves(const std::vector<SPItem*> &items, std::vector<SPItem*> &selected, std::vector<Inkscape::XML::Node*> &to_select, bool skip_all_lpeitems = false);

#endif // SEEN_PATH_CHEMISTRY_H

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

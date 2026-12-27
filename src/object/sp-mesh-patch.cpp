// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * @gradient meshpatch class.
 */
/* Authors:
 *   Lauris Kaplinski <lauris@kaplinski.com>
 *   bulia byak
 *   Johan Engelen <j.b.c.engelen@ewi.utwente.nl>
 *   Jon A. Cruz <jon@joncruz.org>
 *   Tavmjong Bah <tavjong@free.fr>
 *
 * Copyright (C) 1999,2005 authors
 * Copyright (C) 2010 Jon A. Cruz
 * Copyright (C) 2012 Tavmjong Bah
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */
#include "sp-mesh-patch.h"
#include "style.h"

#include "attributes.h"

void SPMeshpatch::child_added(Inkscape::XML::Node *child, Inkscape::XML::Node *ref)
{
    SPObject::child_added(child, ref);
    requestModified(SP_OBJECT_MODIFIED_FLAG);
}

void SPMeshpatch::remove_child(Inkscape::XML::Node *child)
{
    SPObject::remove_child(child);
    requestModified(SP_OBJECT_MODIFIED_FLAG);
}

void SPMeshpatch::order_changed(Inkscape::XML::Node *child, Inkscape::XML::Node *prev, Inkscape::XML::Node *next)
{
    SPObject::order_changed(child, prev, next);
    requestModified(SP_OBJECT_MODIFIED_FLAG);
}

SPMeshpatch* SPMeshpatch::getNextMeshpatch()
{
    SPMeshpatch *result = nullptr;

    for (SPObject* obj = getNext(); obj && !result; obj = obj->getNext()) {
        if (is<SPMeshpatch>(obj)) {
            result = cast<SPMeshpatch>(obj);
        }
    }

    return result;
}

SPMeshpatch* SPMeshpatch::getPrevMeshpatch()
{
    SPMeshpatch *result = nullptr;

    for (SPObject* obj = getPrev(); obj; obj = obj->getPrev()) {
        // The closest previous SPObject that is an SPMeshpatch *should* be ourself.
        if (is<SPMeshpatch>(obj)) {
            auto meshpatch = cast<SPMeshpatch>(obj);
            // Sanity check to ensure we have a proper sibling structure.
            if (meshpatch->getNextMeshpatch() == this) {
                result = meshpatch;
            } else {
                g_warning("SPMeshpatch previous/next relationship broken");
            }
            break;
        }
    }

    return result;
}


/*
 * Mesh Patch
 */
SPMeshpatch::SPMeshpatch() : SPObject() {
    this->tensor_string = nullptr;
}

SPMeshpatch::~SPMeshpatch()
{
    delete tensor_string;
}

void SPMeshpatch::build(SPDocument* doc, Inkscape::XML::Node* repr) {
    // Resolve inherited colour before constructing the stops that use currentColor.
    readAttr(SPAttr::STYLE);
    SPObject::build(doc, repr);

	this->readAttr(SPAttr::TENSOR);
}

/**
 * Virtual build: set meshpatch attributes from its associated XML node.
 */
void SPMeshpatch::set(SPAttr key, const gchar* value) {
    switch (key) {
        case SPAttr::TENSOR: {
            if (value || tensor_string) {
                auto replacement = value ? new Glib::ustring(value) : nullptr;
                delete tensor_string;
                tensor_string = replacement;
                requestModified(SP_OBJECT_MODIFIED_FLAG);
            }
            break;
        }
        case SPAttr::COLOR:
            readAttr(SPAttr::STYLE);
            break;
        default:
            SPObject::set(key, value);
            break;
    }
}

/**
 * modified
 */
void SPMeshpatch::modified(unsigned int flags) {

    // A parent colour change already covers the stops. Mark it as
    // inherited so a stop does not queue another update on its parent.
    flags = cascade_flags(flags);
    std::vector<SPObject *> l;
    for (auto& child: children) {
        sp_object_ref(&child);
        l.push_back(&child);
    }

    for (auto child:l) {
        if ((flags & SP_OBJECT_FLAGS_ALL) || (child->mflags & (SP_OBJECT_MODIFIED_FLAG | SP_OBJECT_CHILD_MODIFIED_FLAG))) {
            child->emitModified(flags);
        }
        sp_object_unref(child);
    }
}


/**
 * Virtual set: set attribute to value.
 */
Inkscape::XML::Node* SPMeshpatch::write(Inkscape::XML::Document* xml_doc, Inkscape::XML::Node* repr, guint flags) {
    if ((flags & SP_OBJECT_WRITE_BUILD) && !repr) {
        repr = xml_doc->createElement("svg:meshpatch");
    }

    SPObject::write(xml_doc, repr, flags);

    return repr;
}

/**
 * Virtual write: write object attributes to repr.
 */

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

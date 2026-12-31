// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Authors:
 *   Ted Gould <ted@gould.cx>
 *
 * Copyright (C) 2006 Johan Engelen <johan@shouraizou.nl>
 * Copyright (C) 2002-2004 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "output.h"
#include <algorithm>
#include <cstring>

#include "document.h"
#include "extension/internal/picture-channel-report.h"
#include "object/sp-image.h"
#include "object/even-stroke.h"
#include "object/stroke-measure.h"
#include "object/sp-root.h"
#include "object/sp-clippath.h"
#include "object/sp-use.h"
#include "object/sp-text.h"
#include "object/sp-flowtext.h"
#include "path-chemistry.h"
#include "path/path-outline.h"
#include "util/scope_exit.h"
#include "inkscape.h"

#include "io/sys.h"
#include "implementation/implementation.h"

#include "xml/attribute-record.h"
#include "xml/node.h"

/* Inkscape::Extension::Output */

namespace Inkscape {
namespace Extension {

static bool shows_round_pen(SPObject const &object, bool latex)
{
    if (is<SPText>(&object) || is<SPFlowtext>(&object)) return shows_even_stroke(object);
    if (is<SPShape>(&object)) return !latex && shows_even_stroke(object);
    return std::ranges::any_of(object.children, [=](auto const &child) { return shows_round_pen(child, latex); });
}

// A clone that needs more than its original drawn in another place: a scale of its own, or an
// even pen in a frame that would stretch the original's outline.
static bool needs_own_copy(SPUse const &use, bool latex)
{
    if (!latex && use.child && clone_mask_pen(*use.child)) return true;
    if (!use.child || !shows_round_pen(use, latex)) return false;
    if (has_even_stroke(&use)) return true;
    auto original = use.get_original();
    auto parent = original ? cast<SPItem>(original->parent) : nullptr;
    auto const from = parent ? parent->i2doc_affine() : Geom::identity();
    auto const to = use.get_xy_offset() * use.i2doc_affine();
    return from.isSingular() || !(from.inverse() * to).withoutTranslation().preservesAngles(1e-6);
}

static void unlink_round_pens(SPObject &object, ExportReport &report, bool latex)
{
    if (is<SPClipPath>(&object)) return;
    if (auto use = cast<SPUse>(&object)) {
        if (!needs_own_copy(*use, latex)) return;
        std::string const name = use->getId() ? use->getId() : _("Unnamed object");
        auto copy = use->unlink();
        if (!copy) {
            report.error(name, _("Could not unlink this clone to keep its stroke even."));
            return;
        }
        report.add(name, _("Unlinked this clone to keep its stroke even. It no longer follows its original in this copy."),
                   Severity::Warning);
        unlink_round_pens(*copy, report, latex); // It can hold more clones.
        return;
    }
    for (auto child : object.childList(false)) unlink_round_pens(*child, report, latex);
}

// Only the PROOF SVG dialect can store this editing instruction. Expand
// the affected leaves on the disposable output copy, before extensions
// strip namespaces or hand the SVG to another process.
static void expand_round_pens(SPObject &object, ExportReport &report, bool latex)
{
    if (is<SPUse>(&object) || is<SPClipPath>(&object)) return; // Clips use fill geometry alone.
    if (auto item = cast<SPItem>(&object); item && item->getAttribute(EVEN_STROKE) && shows_even_stroke(*item)) {
        std::string const name = item->getId() ? item->getId() : _("Unnamed object");
        if (latex) {
            // A LaTeX overlay cannot reproduce a stroked glyph. Keep the
            // letter curves and their real pens in the base graphic.
            if (!is<SPText>(item) && !is<SPFlowtext>(item)) return;
            std::vector<SPItem *> selected;
            std::vector<XML::Node *> converted;
            sp_item_list_to_curves({item}, selected, converted);
            if (converted.empty()) report.error(name, _("Could not convert stroked text for LaTeX."));
            else report.add(name, _("Converted stroked text to paths in the graphic. It cannot be edited in LaTeX."),
                            Severity::Warning);
        } else if (item_to_paths(item)) {
            report.add(name, _("Converted to paths to keep the stroke even. The original object is no longer editable in this copy."),
                       Severity::Warning);
        } else {
            report.error(name, _("Could not convert the even stroke to paths."));
        }
        return;
    }
    for (auto child : object.childList(false)) expand_round_pens(*child, report, latex);
}

// What still has the instruction shows no stroke. Without PROOF it means nothing.
static void drop_round_pens(SPObject &object)
{
    for (auto name : {EVEN_STROKE, STROKE_SCALE, MASK_PEN_SCALE}) {
        if (object.getAttribute(name)) object.removeAttribute(name);
    }
    for (auto child : object.childList(false)) drop_round_pens(*child);
}

bool Output::needs_picture_bytes() const
{
    return mimetype && (std::strcmp(mimetype, "application/pdf") == 0 ||
                        std::strcmp(mimetype, "application/illustrator") == 0);
}

bool Output::prefs()
{
    return prefs(false);
}

bool Output::prefs(bool settings)
{
    if (!INKSCAPE.use_gui() || !get_gui()) return true;
    if (!loaded()) set_state(STATE_LOADED);
    if (!loaded()) return false;
    if (auto result = imp->output_prefs(this, settings)) return *result;
    return Extension::prefs();
}

/**
    \brief    Builds an Output object from a XML description
    \param    in_repr        The XML description in a Inkscape::XML::Node tree
    \param    implementation The implementation of the extension

    Okay, so you want to build an Output object.

    This function looks for the <output> section of the
    XML description.  Under there should be several fields which
    describe the output module to excruciating detail.  Those are parsed,
    copied, and put into the structure that is passed in as module.
    Overall, there are many levels of indentation, just to handle the
    levels of indentation in the XML file.
*/
Output::Output(Inkscape::XML::Node *in_repr, ImplementationHolder implementation, std::string *base_directory)
    : Extension(in_repr, std::move(implementation), base_directory)
{
    mimetype = nullptr;
    extension = nullptr;
    filetypename = nullptr;
    filetypetooltip = nullptr;
    dataloss = true;
    savecopyonly = false;

    if (repr != nullptr) {
        Inkscape::XML::Node * child_repr;

        child_repr = repr->firstChild();

        while (child_repr != nullptr) {
            if (!strcmp(child_repr->name(), INKSCAPE_EXTENSION_NS "output")) {

                for (const auto &iter : child_repr->attributeList()) {
                    std::string name = g_quark_to_string(iter.key);
                    std::string value = std::string(iter.value);
                    if (name == "raster")
                        raster = value == "true";
                    else if (name == "is_exported")
                        exported = value == "true";
                    else if (name == "priority")
                        set_sort_priority(strtol(value.c_str(), nullptr, 0));
                }

                child_repr = child_repr->firstChild();
                while (child_repr != nullptr) {
                    char const * chname = child_repr->name();
					if (!strncmp(chname, INKSCAPE_EXTENSION_NS_NC, strlen(INKSCAPE_EXTENSION_NS_NC))) {
						chname += strlen(INKSCAPE_EXTENSION_NS);
					}
                    if (chname[0] == '_') /* Allow _ for translation of tags */
                        chname++;
                    if (!strcmp(chname, "extension")) {
                        g_free (extension);
                        extension = g_strdup(child_repr->firstChild()->content());
                    }
                    if (!strcmp(chname, "mimetype")) {
                        g_free (mimetype);
                        mimetype = g_strdup(child_repr->firstChild()->content());
                    }
                    if (!strcmp(chname, "filetypename")) {
                        g_free (filetypename);
                        filetypename = g_strdup(child_repr->firstChild()->content());
                    }
                    if (!strcmp(chname, "filetypetooltip")) {
                        g_free (filetypetooltip);
                        filetypetooltip = g_strdup(child_repr->firstChild()->content());
                    }
                    if (!strcmp(chname, "dataloss")) {
                        dataloss = strcmp(child_repr->firstChild()->content(), "false");
                    }
                    if (!strcmp(chname, "savecopyonly")) {
                        savecopyonly = !strcmp(child_repr->firstChild()->content(), "true");
                    }

                    child_repr = child_repr->next();
                }

                break;
            }

            child_repr = child_repr->next();
        }

    }
}

/**
    \brief  Destroy an output extension
*/
Output::~Output ()
{
    g_free(mimetype);
    g_free(extension);
    g_free(filetypename);
    g_free(filetypetooltip);
    return;
}

/**
    \return  Whether this extension checks out
	\brief   Validate this extension

	This function checks to make sure that the output extension has
	a filename extension and a MIME type.  Then it calls the parent
	class' check function which also checks out the implementation.
*/
bool
Output::check ()
{
	if (extension == nullptr)
		return FALSE;
	if (mimetype == nullptr)
		return FALSE;

	return Extension::check();
}

/**
    \return  IETF mime-type for the extension
	\brief   Get the mime-type that describes this extension
*/
gchar const *
Output::get_mimetype() const
{
    return mimetype;
}

/**
    \return  Filename extension for the extension
	\brief   Get the filename extension for this extension
*/
gchar const *
Output::get_extension() const
{
    return extension;
}

/**
    \return  The name of the filetype supported
	\brief   Get the name of the filetype supported
*/
const char *
Output::get_filetypename(bool translated) const
{
    const char *name;

    if (filetypename)
        name = filetypename;
    else
        name = get_name();

    if (name && translated && filetypename) {
        return get_translation(name);
    } else {
        return name;
    }
}

/**
    \return  Tooltip giving more information on the filetype
	\brief   Get the tooltip for more information on the filetype
*/
const char *
Output::get_filetypetooltip(bool translated) const
{
    if (filetypetooltip && translated) {
        return get_translation(filetypetooltip);
    } else {
        return filetypetooltip;
    }
}

/**
    \return  None
	\brief   Save a document as a file
	\param   doc  Document to save
	\param   filename  File to save the document as

	This function does a little of the dirty work involved in saving
	a document so that the implementation only has to worry about getting
	bits on the disk.

	The big thing that it does is remove and read the fields that are
	only used at runtime and shouldn't be saved.  One that may surprise
	people is the output extension.  This is not saved so that the IDs
	could be changed, and old files will still work properly.
*/
void
Output::save(SPDocument *doc, gchar const *filename, bool detachbase, MissingLinkAction links)
{
    export_report = {};
    if (needs_picture_bytes() && (links == MissingLinkAction::Cancel ||
        (links == MissingLinkAction::RequirePresent && !sp_images_missing(doc).empty()))) throw save_cancelled();
    auto const previous = missing_link_action;
    missing_link_action = links;
    auto restore = scope_exit([&] { missing_link_action = previous; });
    if (!loaded())
        set_state(Extension::STATE_LOADED);

    if (loaded()) {
        imp->setDetachBase(detachbase);
        auto new_doc = doc->copy();
        new_doc->ensureUpToDate();
        auto const id = std::string_view(get_id());
        auto const ext = std::string_view(extension ? extension : "");
        bool expand = !needs_picture_bytes() && !is_raster() &&
                      id != SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE && id != SP_MODULE_KEY_OUTPUT_SVGZ_INKSCAPE &&
                      ext != ".ai" && ext != ".ps" && ext != ".eps";
        bool const latex = (id == SP_MODULE_KEY_PRINT_CAIRO_PS || id == SP_MODULE_KEY_PRINT_CAIRO_EPS ||
                            id == "org.inkscape.output.pdf.capypdf") && get_param_optiongroup_is("textToPath", "LaTeX");
        if (expand || latex) {
            unlink_round_pens(*new_doc->getRoot(), export_report, latex);
            if (!export_report.findings.empty()) new_doc->ensureUpToDate();
            expand_round_pens(*new_doc->getRoot(), export_report, latex);
            if (export_report.has_errors()) {
                g_printerr("%s\n", export_report.summary(true).c_str());
                throw save_failed();
            }
            if (expand) drop_round_pens(*new_doc->getRoot());
            if (!export_report.findings.empty()) new_doc->ensureUpToDate();
        }
        run_processing_actions(new_doc.get());
        try {
            imp->save(this, new_doc.get(), filename);
        } catch (...) {
            if (!export_report.findings.empty()) g_printerr("%s\n", export_report.summary(true).c_str());
            throw;
        }
        if (needs_picture_bytes()) {
            for (auto *image : sp_images_missing(new_doc.get())) {
                Internal::report_missing_picture(export_report, *image, image->getId() ? image->getId() : "(unnamed)", links);
            }
            export_report.written = true;
        }
        if (!export_report.findings.empty()) {
            if (expand || (latex && !needs_picture_bytes())) {
                export_report.written = true;
                g_printerr("%s\n", export_report.details(true).c_str());
            } else {
                g_printerr("%s\n", export_report.summary(true).c_str());
            }
        }
    }
}

/**
    \return  None
    \brief   Save a rendered png as a raster output
    \param   png_filename source png file.
    \param   filename  File to save the raster as

*/
void
Output::export_raster(const SPDocument *doc, std::string png_filename, gchar const *filename, bool detachbase)
{
    if (!loaded())
        set_state(Extension::STATE_LOADED);

    if (loaded()) {
        imp->setDetachBase(detachbase);
        imp->export_raster(this, doc, png_filename, filename);
    }
}

/**
 * Adds a valid extension to the filename if it's missing. Only used by export-single.cpp.
 */
void
Output::add_extension(std::string &filename)
{
    auto current_ext = Inkscape::IO::get_file_extension(filename);
    if (extension && current_ext != extension) {
        filename = filename + extension;
    }
}

/**
    \return  True if the filename matches
    \brief   Match filename to extension that can open it.
*/
bool
Output::can_save_filename(gchar const *filename) const
{
    // Ignore raster Outputs, because those are only used as part of the "export-as" pipeline,
    // not for the "save/save-as" pipeline. Such output extensions don't override save().
    if (is_raster()) {
        return false;
    }

    gchar *filenamelower = g_utf8_strdown(filename, -1);
    gchar *extensionlower = g_utf8_strdown(extension, -1);
    bool result = g_str_has_suffix(filenamelower, extensionlower);
    g_free(filenamelower);
    g_free(extensionlower);
    return result;
}

} }  /* namespace Inkscape, Extension */

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4 :

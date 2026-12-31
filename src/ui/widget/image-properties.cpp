// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * Image properties widget for "Fill and Stroke" dialog
 *
 * Copyright (C) 2023 Michael Kowalski
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "image-properties.h"
#include "ink-inspector.h"
#include "ink-tint.h"

#include <giomm/file.h>
#include <glib/gi18n.h>
#include <glibmm/markup.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/window.h>

#include "display/cairo-utils.h"
#include "display/retained-samples.h"
#include "document-undo.h"
#include "enums.h"
#include "generic/spin-button.h"
#include "generic/text-entry.h"
#include "inkscape.h"
#include "io/link-policy.h"
#include "object/link-preview.h"
#include "object/sp-image.h"
#include "ui/builder-utils.h"
#include "ui/dialog/choose-file.h"
#include "ui/dialog/save-image.h"
#include "ui/icon-names.h"
#include "ui/themes.h"
#include "ui/util.h"
#include "util-string/ustring-format.h"
#include "util/format_size.h"
#include "util/object-renderer.h"
#include "xml/href-attribute-helper.h"

namespace Inkscape::UI::Widget {

namespace {

Cairo::RefPtr<Cairo::Surface> draw_preview(SPImage* image, double width, double height, int device_scale, uint32_t frame_color, uint32_t background, double opacity) {
    if (!image || !image->pixbuf) return Cairo::RefPtr<Cairo::Surface>();

    object_renderer r;
    object_renderer::options opt;
    opt.frame(frame_color);
    opt.image_opacity(opacity);
    opt.checkerboard(background);
    return r.render(*image, width, height, device_scale, opt);
}

void set_rendering_mode(SPImage* image, int index) {
    static const std::array<const char*, 5> render = {
        "auto", "optimizeSpeed", "optimizeQuality", "crisp-edges", "pixelated"
    }; // SPImageRendering values

    if (!image || index < 0 || index >= render.size()) return;

    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "image-rendering", render[index]);
    if (auto image_node = image->getRepr()) {
        sp_repr_css_change(image_node, css, "style");
        DocumentUndo::done(image->document, RC_("Undo", "Set image rendering option"), INKSCAPE_ICON("shape-image"));
    }
    sp_repr_css_attr_unref(css);
}

void set_aspect_ratio(SPImage* image, bool preserve_aspect_ratio) {
    if (!image) return;
    image->setAttribute("preserveAspectRatio", preserve_aspect_ratio ? "xMidYMid" : "none");
    DocumentUndo::done(image->document, RC_("Undo", "Preserve image aspect ratio"), INKSCAPE_ICON("shape-image"));
}

// An ink can only be assigned to a picture that the document holds itself.
bool is_embedded(SPObject const *image)
{
    auto const node = image ? image->getRepr() : nullptr;
    auto const href = node ? getHrefAttribute(*node).second : nullptr;
    return href && g_ascii_strncasecmp(href, "data:", 5) == 0;
}

/// Why a picture didn't take the ink, in the words of a click on a swatch.
char const *tint_refusal(RetainedSamples::Assignment result)
{
    using Result = RetainedSamples::Assignment;
    switch (result) {
        case Result::Changed:
        case Result::Unchanged:
            break;
        case Result::Linked:
            return _("Spot inks require an embedded picture. The linked picture was left unchanged.");
        case Result::InvalidSamples:
            return _("Choose a picture with its original 8-bit or 16-bit grey samples intact.");
        case Result::UnsupportedInk:
            return _("Choose a named spot ink. A 16-bit picture with transparency needs a CMYK ink definition.");
        case Result::Conflict:
            return _("This document already uses the same ink name with a different colour.");
    }
    return "";
}

} // unnamed namespace

ImageProperties::ImageProperties() :
    Glib::ObjectBase{"ImageProperties"}, WidgetVfuncsClassInit{}, // They are both needed w ClassInit
    Gtk::Box(Gtk::Orientation::HORIZONTAL),
    _main(get_widget<Gtk::Grid>(_builder, "main")),
    _builder(create_builder("image-properties.glade")),
    _preview(get_widget<Gtk::DrawingArea>(_builder, "preview")),
    _aspect(get_widget<Gtk::CheckButton>(_builder, "preserve")),
    _stretch(get_widget<Gtk::CheckButton>(_builder, "stretch")),
    _rendering(get_widget<Gtk::DropDown>(_builder, "rendering")),
    _resolution(get_widget<InkSpinButton>(_builder, "dpi")),
    _url(get_widget<TextEntry>(_builder, "href")),
    _embed(get_widget<Gtk::Button>(_builder, "embed"))
{
    append(_main);
    // Object Attributes reparents this grid row by row. Keep the ink next
    // to the picture summary, ahead of the controls for replacing the file.
    _ink = Gtk::make_managed<InkInspector>();
    _main.insert_row(1);
    _main.attach(*_ink, 2, 1, 2, 1);
    // A row of the same shape as the label's, so it is reparented the same way. The widgets then outlive
    // this panel, which is why these connections end with it.
    _tint = make_tint_button(_("Change the tint of the ink in this picture only."));
    _main.insert_row(2);
    _main.attach(*_tint, 2, 2, 2, 1);
    _tint->signal_clicked().connect(sigc::track_object([this] { edit_tint(); }, *this));
    _ink->signal_refreshed().connect(sigc::track_object(
        [this](SPObject *source, std::optional<SpotInk::Ink> const &ink) {
            _tint->set_visible(can_choose_tint(ink, true) && is_embedded(source));
        }, *this));

    // arbitrarily selected max preview size for image content:
    _preview_max_width = 120;
    _preview_max_height = 90;

    _preview.set_draw_func(sigc::track_object([this](Cairo::RefPtr<Cairo::Context> const &ctx, int, int) {
        if (_preview_image) {
            ctx->set_source(_preview_image, 0, 0);
            ctx->paint();
        }
    }, *this));

    // The reparented controls can lose focus after the picture has been
    // released, or even after their original panel has gone away.
    auto const edit = [this](auto action) {
        return sigc::track_object([this, action] {
            if (_image && !_update.pending()) action();
        }, *this);
    };

    auto& change = get_widget<Gtk::Button>(_builder, "change-img");
    change.signal_clicked().connect(edit([this] { link_image(); }));

    auto& extract = get_widget<Gtk::Button>(_builder, "export");
    extract.signal_clicked().connect(edit([this] {
        auto window = dynamic_cast<Gtk::Window*>(_preview.get_root());
        extract_image(window, _image);
    }));

    _url.signal_commit().connect(edit([this] { set_href(_url.get_text()); }));

    _embed.signal_clicked().connect(edit([this] {
        if (!_image->pixbuf) return;
        // embed image in the current document
        Inkscape::Pixbuf copy(*_image->pixbuf);
        sp_embed_image(_image->getRepr(), &copy);
        DocumentUndo::done(_image->document, RC_("Undo", "Embed image"), INKSCAPE_ICON("selection-make-bitmap-copy"));
    }));

    _rendering.property_selected().signal_changed().connect(edit([this] {
        auto index = _rendering.get_selected();
        set_rendering_mode(_image, index);
    }));

    _resolution.signal_value_changed().connect(sigc::track_object([this](double dpi) {
        if (_update.pending() || !_image) return;

        Glib::ustring dpi_value = Inkscape::ustring::format_classic(dpi);
        _image->setAttribute("inkscape:svg-dpi", dpi_value);
        DocumentUndo::maybeDone(_image->document, "set-image-dpi", RC_("Undo", "Set image DPI"), INKSCAPE_ICON("dialog-object-properties"));
    }, *this));

    _aspect.signal_toggled().connect(edit([this] {
        set_aspect_ratio(_image, _aspect.get_active());
    }));
    _stretch.signal_toggled().connect(edit([this] {
        set_aspect_ratio(_image, !_stretch.get_active());
    }));

    INKSCAPE.themecontext->getChangeThemeSignal().connect(sigc::track_object([this] { css_changed(nullptr); }, *this));
}

ImageProperties::~ImageProperties() = default;

void ImageProperties::update(SPImage* image) {
    if (!image && !_image) return; // nothing to do

    auto scoped(_update.block());
    // A hidden Object Attributes panel defers selection updates. Drop the
    // picture immediately so a theme refresh cannot redraw a released item.
    if (_image != image) {
        _image_release = image ? image->connectRelease([this](SPObject *) { update(nullptr); }) : sigc::connection{};
    }

    // The same selected object can acquire a new pixbuf on relink, ink
    // edits and undo. Avoid decoding its retained TIFF on every move.
    bool const new_source = _image != image || !image || !image->pixbuf || _preview_source.lock() != image->pixbuf;
    _image = image;
    if (new_source) {
        reset_preview();
        _preview_source.reset();
        if (image) _preview_source = image->pixbuf;
        _ink->set_source(image);
    } else if (_ink->pending()) {
        _ink->set_source(image);
    }

    // An opacity change affects the thumbnail without replacing the picture.
    auto const style = image ? image->style : nullptr;
    auto const opacity = style && style->opacity.set && !style->opacity.inherit ? style->opacity.as_double() : 1.0;
    if (opacity != _preview_opacity) {
        _preview_opacity = opacity;
        reset_preview();
    }

    auto small = [](const char* str) { return "<small>" + Glib::Markup::escape_text(str ? str : "") + "</small>"; };
    auto& name = get_widget<Gtk::Label>(_builder, "name");
    auto& info = get_widget<Gtk::Label>(_builder, "info");
    auto& url = get_widget<Gtk::Entry>(_builder, "href");

    if (!image) {
        name.set_markup(small("-"));
        info.set_markup(small("-"));
    }
    else {
        Glib::ustring id(image->getId() ? image->getId() : "");
        name.set_markup(small(id.empty() ? "-" : ("#" + id).c_str()));

        bool embedded = false;
        bool linked = false;
        auto href = Inkscape::getHrefAttribute(*image->getRepr()).second;
        if (href && std::strncmp(href, "data:", 5) == 0) {
            embedded = true;
        }
        else if (href && *href) {
            linked = true;
        }

        if (image->pixbuf) {
            std::ostringstream ost;
            if (!image->missing) {
                auto times = "\u00d7"; // multiplication sign
                // dimensions
                ost << image->pixbuf->width() << times << image->pixbuf->height() << " px\n";

                if (embedded) {
                    ost << _("Embedded");
                    // Avoid scanning a multi-megabyte data URI for every move.
                    if (new_source || (image->uflags & SP_IMAGE_HREF_MODIFIED_FLAG)) {
                        _embedded_size = std::strlen(href);
                    }
                    ost << " (" << Util::format_file_size(_embedded_size) << ")\n";
                }
                if (linked) {
                    ost << _("Linked");
                    ost << '\n';
                }
                // color space
                if (image->color_profile && *image->color_profile) {
                    ost << _("Color profile:") << ' ' << image->color_profile << '\n';
                }
            }
            else {
                ost << _("Missing image") << '\n';
            }
            info.set_markup(small(ost.str().c_str()));
        }
        else {
            info.set_markup(small("-"));
        }

        auto new_href = linked ? href : "";
        if (url.get_text() != new_href) { // avoid losing cursor spot for no reason
            url.set_text(new_href);
        }
        url.set_sensitive(linked);
        // PROOF: what stands in for a file that can't be found isn't the picture to embed.
        _embed.set_sensitive(linked && image->pixbuf && !image->missing);

        // aspect ratio
        bool aspect_none = false;
        if (image->aspect_set) {
            aspect_none = image->aspect_align == SP_ASPECT_NONE;
        }
        if (aspect_none) {
            _stretch.set_active();
        }
        else {
            _aspect.set_active();
        }

        // rendering
        _rendering.set_selected(image->style ? image->style->image_rendering.value : -1);
        // DPI
        auto dpi = image->getRepr()->getAttributeDouble("inkscape:svg-dpi", 96);
        _resolution.set_value(dpi);

    }

    if (!_preview_image) {
        int width = _preview_max_width;
        int height = _preview_max_height;
        if (image && image->pixbuf) {
            double sw = image->pixbuf->width();
            double sh = image->pixbuf->height();
            double sx = sw / width;
            double sy = sh / height;
            auto scale = 1.0 / std::max(sx, sy);
            width = std::max(1, int(sw * scale + 0.5));
            height = std::max(1, int(sh * scale + 0.5));
        }
        // expand size to account for a frame around the image
        int frame = 2;
        width += frame;
        height += frame;

        _preview.set_size_request(width, height);
        _preview.queue_draw();

        // prepare preview
        auto device_scale = _preview.get_scale_factor();
        auto const fg = _preview.get_color();
        auto foreground = conv_gdk_color_to_rgba(fg, 0.30);
        update_bg_color();
        _preview_image = draw_preview(_image, width, height, device_scale, foreground, _background_color, opacity);
    }
}

void ImageProperties::update_bg_color() {
    if (auto wnd = dynamic_cast<Gtk::Window*>(_preview.get_root())) {
        auto const color = get_color_with_class(*wnd, "theme_bg_color");
        _background_color = conv_gdk_color_to_rgba(color);
    }
    else {
        _background_color = 0x808080ff;
    }
}

void ImageProperties::reset_preview()
{
    _preview_image.reset();
}

void ImageProperties::link_image()
{
    auto window = dynamic_cast<Gtk::Window*>(_preview.get_root());

    if (!window || !_image) {
        return;
    }

    static std::string current_folder;
    std::vector<Glib::ustring> mime_types = {
        "image/png", "image/jpeg", "image/gif", "image/bmp", "image/tiff",
        "image/svg+xml"
    };
    auto const target = _image;
    auto file = choose_file_open(_("Change Image"), window, mime_types, current_folder);
    if (file && _image == target) {
        // PROOF: the user chose this file, so its share is followed (io/link-policy.h).
        Inkscape::IO::trust_link_share(file->get_path());
        set_href(file->get_uri());
    }
}

void ImageProperties::edit_tint()
{
    // Take up a change of the ink that the label is still waiting to show.
    _ink->set_source(_ink->source());
    auto const image = _image;
    // The label lets go of a deleted picture at once. Until they agree this one can't be used.
    if (!image || _ink->source() != image || !_tint->get_visible()) return;

    auto const binding = image->getAttribute("proof:samples-for");
    _tint_dialog = std::make_unique<InkTintDialog>(*_ink, _("Only this picture changes. Other uses of the ink stay as they are."),
        [this, image, was = *_ink->ink(), bound = std::string(binding ? binding : "")]
        (SpotInk::Ink const &chosen) -> Glib::ustring {
            if (_image != image || _ink->source() != image || !same_ink(picture_ink(image), was) ||
                g_strcmp0(image->getAttribute("proof:samples-for"), bound.c_str())) {
                return InkTintDialog::changed();
            }
            auto const result = RetainedSamples::assign_ink(*image, chosen);
            if (result == RetainedSamples::Assignment::Changed) {
                DocumentUndo::done(image->document, RC_("Undo", "Change ink tint of picture"), INKSCAPE_ICON("swatches"));
            }
            return tint_refusal(result);
        });
    // Object Attributes takes the widgets out of this box, so only the button knows the window.
    _tint_dialog->show_over(*_tint);
}

void ImageProperties::set_href(Glib::ustring const &href)
{
    auto const repr = _image->getRepr();
    if (getHrefAttribute(*repr).second == href) {
        return; // avoid adding an undo entry for nothing
    }

    setHrefAttribute(*repr, href);
    // PROOF: what was kept for the link before isn't this one's: the place its file was
    // last seen in, and the picture that stands in for a file that can't be found.
    repr->removeAttribute("sodipodi:absref");
    clear_link_previews(repr);

    // SPImage modifies size when href changes; trigger it now before undo concludes
    // TODO: this needs to be fixed in SPImage
    _image->document->_updateDocument(0);
    DocumentUndo::done(_image->document, RC_("Undo", "Change image"), INKSCAPE_ICON("shape-image"));

    reset_preview();
}

void ImageProperties::css_changed(GtkCssStyleChange * /*change*/)
{
    update_bg_color();
    reset_preview();
    update(_image);
}

} // namespace Inkscape::UI::Widget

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

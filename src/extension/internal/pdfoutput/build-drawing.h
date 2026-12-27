// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Build PDF drawing elements
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com?
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef EXTENSION_INTERNAL_PDFOUTPUT_BUILD_DRAWING_H
#define EXTENSION_INTERNAL_PDFOUTPUT_BUILD_DRAWING_H

#include "build-document.h"
#include "object/sp-clippath.h"
#include <functional>
#include <vector>

class SPGroup;
class SPImage;
class SPShape;
class SPText;
class SPUse;

namespace Inkscape::Text {
class Layout;
}

namespace Inkscape::Extension::Internal::PdfBuilder {

class DrawContext
{
public:
    DrawContext(Document &doc, capypdf::DrawContext ctx, bool soft_mask)
        : _ctx{std::move(ctx)}
        , _doc{doc}
        , _soft_mask{soft_mask}
    {}
    ~DrawContext() = default;

    void paint_item(SPItem const *item, Geom::Affine const &tr = Geom::identity(),
                    SPStyle const *context_style = nullptr);
    void paint_item_group(SPGroup const *group, SPStyle const *context_style);
    void paint_item_clone(SPUse const *use, SPStyle const *context_style);

    void paint_group(CapyPDF_TransparencyGroupId child_id, SPStyle const *style = nullptr,
                     Geom::Affine const &tr = Geom::identity(),
                     std::optional<CapyPDF_TransparencyGroupId> soft_mask = {});
    /// PROOF: an item as a transparency group of its own, through its mask.
    void paint_grouped(SPItem const &item, SPStyle const *context_style = nullptr,
                       Geom::Affine const &tr = Geom::identity());
    void paint_shape(SPShape const *shape, SPStyle const *context_style, bool fill_done = false);
    void paint_raster(SPImage const *image);
    void paint_item_to_raster(SPItem const *item, Geom::Affine const &tr, double resolution, bool antialias);
    void paint_text_layout(Text::Layout const &layout, SPStyle const *context_style, SPItem const &item);
    void clip_text_layout(Text::Layout const &layout);
    /// PROOF: the fill or the stroke of one span of text, by itself.
    void paint_text_span(Text::Layout const &layout, unsigned span, bool stroke, SPStyle const *context_style,
                         SPItem const &item, PaintFrame const &frame, bool scoped);
    /// PROOF: the line under or through a span of text.
    void paint_text_lines(Geom::PathVector const &lines, SPObject const *source, SPStyle const &text_style,
                          SPStyle const *context_style, SPItem const &item, PaintFrame const &frame);
    void paint_text_line(Geom::PathVector const &lines, SPObject const *source, SPStyle const &own, bool stroke,
                         SPStyle const *context_style, SPItem const &item, PaintFrame const &frame);

    void start_ocg(CapyPDF_OptionalContentGroupId ocgid);
    void end_ocg();

    bool set_shape(SPShape const *shape);
    bool set_shape_pathvector(Geom::PathVector const &pathv);
    void set_clip_path(Geom::PathVector const &clip, bool evenodd = false);
    void set_clip_rectangle(Geom::OptRect const &rect);

    void set_paint_style(StyleMap const &map, SPStyle const *style, SPStyle const *context_style,
                         PaintFrame const &frame = {});
    /// Where the item's gradients and patterns go when it is painted here and now.
    PaintFrame frame_of(SPItem const &item) const;
    void set_dashes(SPStyle const *style);

    Document &get_document() { return _doc; }
    std::optional<double> get_softmask(double opacity) const;

protected:
    friend class Document;

    void set_matrix(Geom::Affine const &affine);
    void transform(Geom::Affine const &affine);
    bool should_rasterize(SPObject const &object, bool recursive = false);

    // The C++ wrapper omits the C API's sh and BMC commands.
    struct DrawingStream : capypdf::DrawContext {
        using capypdf::DrawContext::operator CapyPDF_DrawContext *;
    };
    DrawingStream _ctx;
    Document &_doc;

    /// PROOF: a form (GroupContext) says all it is drawn with: some viewers start it from PDF's defaults, not from
    /// what is in force where it is placed.
    bool _form = false;

private:
    void export_item(SPItem const *item, std::function<void()> const &paint);
    bool paint_rgb_ink_fill(SPShape const &shape, std::vector<SPClipPath::Part> const &clips);
    void paint_opacity_spans(Text::Layout const &layout, SPItem const &item, PaintFrame const &frame,
                             bool split, SPStyle const *context_style);
    bool begin_layer(SPStyle const &style, bool stroke, SPStyle const *context_style, PaintFrame const &frame,
                     std::function<void(DrawContext &, PaintFrame const &)> const &paint);
    void paint_item_impl(SPItem const *item, Geom::Affine const &tr, SPStyle const *context_style);
    void save_state() { _ctx.cmd_q(); ++_save_depth; _saved_ctm.push_back(_ctm); }
    void restore_state()
    {
        _ctx.cmd_Q();
        --_save_depth;
        _ctm = _saved_ctm.back();
        _saved_ctm.pop_back();
    }
    int _save_depth = 0;
    /// PROOF: the `cm`s in force in this content stream.
    Geom::Affine _ctm;
    std::vector<Geom::Affine> _saved_ctm;
    void set_shape_path(Geom::Path const &path);
    bool set_shape_rectangle(Geom::Rect const &rect);

    bool _soft_mask = false;
    /// The marked content open in this stream (layers or a paired shading).
    int _open_ocgs = 0;
    /// The named layers being painted in this stream, whether or not they are marked in the PDF.
    int _open_layers = 0;
};

bool is_isolated(SPItem const *item);

class GroupContext : public DrawContext
{
public:
    /// @param isolate Whether what is in the group blends only inside it (see is_isolated()).
    GroupContext(Document &doc, Geom::OptRect const &clip, bool soft_mask = false, bool isolate = true);

private:
};

class ItemContext : public GroupContext
{
public:
    ItemContext(Document &doc, SPItem const *item);

    bool is_valid() const;
    void paint();

private:
    SPItem const *_item;
};

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif /* !EXTENSION_INTERNAL_PDF_CAPYPDF_H */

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

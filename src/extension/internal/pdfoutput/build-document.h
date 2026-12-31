// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Output an SVG to a PDF using capypdf
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef EXTENSION_INTERNAL_PDFOUTPUT_BUILDER_H
#define EXTENSION_INTERNAL_PDFOUTPUT_BUILDER_H

#include <2geom/2geom.h>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <vector>

#include "attributes.h"
#include "colors/ink/paint-resolver.h"
#include "colors/ink/ink-source.h"
#include "extension/export-report.h"
#include "capypdf.hpp"
#include "display/retained-samples.h"
#include "page-bleed.h"
#include "rgb-downsample.h"
#include "placed-pages.h"
#include "remember-styles.h"
#include "static-font.h"
#include "style-enums.h"
#include "trim-marks.h"

class FontInstance;
class SPIPaint;
class SPAnchor;
class SPImage;
class SPItem;
class SPGradientVector;
class SPHatch;
class SPLinearGradient;
class SPMeshGradient;
class SPRadialGradient;
class SPMask;
class SPPattern;
class SPPaintServer;
class SPStyle;

namespace Inkscape {
class URI;
namespace Colors {
class Color;
namespace Space {
class AnySpace;
class CMS;
} // namespace Space
} // namespace Colors
} // namespace Inkscape

inline auto const px2pt = Geom::Scale{72.0 / 96.0};

namespace Inkscape::Extension::Internal::PdfBuilder {

class DrawContext;
class PageContext;
class GroupContext;
class ShapeContext;
class ItemContext;

using ItemCacheKey = std::tuple<unsigned long, SPItem const *, SPStyle const *>;
using MaskCacheKey = std::tuple<unsigned long, SPMask const *, std::array<double, 10>>;

enum PaintLayer : std::uint_least8_t
{
    PAINT_FILLSTROKE,
    PAINT_FILL,
    PAINT_STROKE,
    PAINT_MARKERS
};

/// PROOF: where an object's gradients and patterns go.
struct PaintFrame
{
    Geom::OptRect box;   ///< The object's geometric bounds, which they are fitted to.
    Geom::OptRect cover; ///< All that is painted, its strokes too, which a repeating gradient must fill.
    /// From the object's coordinates to those of the content stream it is painted in, not counting the
    /// form's own matrix. A PDF pattern doesn't follow the `cm`s before it.
    Geom::Affine to_stream;
    bool luminosity = false; ///< Paint used by an SVG opacity mask.
};

CapyPDF_Blend_Mode get_blendmode(SPBlendMode mode);
CapyPDF_Line_Cap get_linecap(SPStrokeCapType mode);
CapyPDF_Line_Join get_linejoin(SPStrokeJoinType mode);

std::string get_id(SPObject const *obj);
Geom::OptRect form_bounds(SPItem const *item);
/// The paint of a fill or stroke, which a marker or a clone can take from what it is drawn for.
SPIPaint const &layer_paint(SPStyle const &style, bool stroke, SPStyle const *context_style);
/// Per-operation opacity, including the alpha channel of a flat paint.
double layer_opacity(SPStyle const &style, bool stroke, SPStyle const *context_style);
bool style_has_gradient_transparency(SPStyle const *style);
bool style_needs_group(SPStyle const *style);
bool gradient_has_transparency(SPPaintServer const *paint);
/// `markers` says whether there are any. They are drawn on a line without paint too.
std::vector<PaintLayer> get_paint_layers(SPStyle const *style, SPStyle const *context_style, bool markers = false);
/// Whether a solid line has to be asked for: it would get the dashes of something the style's object is in.
bool inherits_dashes(SPStyle const *style);
/// One dash with no gap after it, a solid line. CapyPDF has no way to take the dashes away.
inline constexpr std::array solid_line{10000.0, 0.0};

/// PROOF: the placed pages couldn't be put into the PDF; it lacks them (placed-pages.h).
struct PlacedPagesFailed : std::runtime_error
{
    explicit PlacedPagesFailed(std::string const &message, bool written = true)
        : std::runtime_error(message), file_written(written) {}
    bool file_written;
};

/// PROOF: the page thumbnails asked for couldn't be added. The file is there but may not be whole.
struct ThumbnailsFailed : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

/// The bundled C++ wrapper does not check add_separation's result. Keep the
/// checked Registration operation here, with access to its protected C handle.
class DocumentGenerator : public capypdf::Generator
{
public:
    using capypdf::Generator::Generator;

    CapyPDF_LabColorSpaceId add_lab();
    void set_press_intent(Ink::ProfileRef const &bytes, std::string_view description);
    CapyPDF_SeparationId add_registration_ink(CapyPDF_FunctionId tint_transform, CapyPDF_Device_Colorspace alternate);
    /// PROOF: a Separation colour space, the plate of the ink `name` (UTF-8), with its tint transform.
    CapyPDF_SeparationId add_ink(std::string_view name, CapyPDF_FunctionId tint_transform,
                                 CapyPDF_Device_Colorspace alternate);
    /// PROOF: the colour spaces of a shading in inks: a Separation's own, and a DeviceN
    /// (3rdparty/capypdf-version.h); nothing with a CapyPDF that has none.
    std::optional<CapyPDF_IccColorSpaceId> separation_space(CapyPDF_SeparationId plate);
    std::optional<CapyPDF_IccColorSpaceId> add_ink_space(std::vector<std::pair<std::string, CapyPDF_SeparationId>> const &inks,
                                                         std::vector<std::string_view> const &process,
                                                         std::optional<CapyPDF_IccColorSpaceId> alternate,
                                                         CapyPDF_FunctionId tint_transform);
    /// A Separation with an ICC-based alternate, available with PROOF's overlay.
    std::optional<CapyPDF_SeparationId> add_icc_ink(std::string_view name, CapyPDF_FunctionId tint_transform,
                                                    CapyPDF_IccColorSpaceId alternate);
};

class Document
{
public:
    Document(char const *filename, capypdf::DocumentProperties &opt)
        : _gen(filename, opt)
        , _filename(filename)
        , _paint_memory({
              SPAttr::FILL,
              SPAttr::FILL_OPACITY,
              SPAttr::STROKE,
              SPAttr::STROKE_OPACITY,
              SPAttr::STROKE_WIDTH,
              SPAttr::STROKE_LINECAP,
              SPAttr::STROKE_LINEJOIN,
              SPAttr::STROKE_MITERLIMIT,
              SPAttr::STROKE_DASHARRAY,
              SPAttr::STROKE_DASHOFFSET,
          })
    {}

    ExportReport report;
    MissingLinkAction missing_link_action = MissingLinkAction::RequirePresent;
    std::string current_object = "(document)";

    void add_page(PageContext &page);
    void set_label(uint32_t page, std::string const &label);
    /// Writes the file; then the placed pages go into it (placed-pages.h). Throws
    /// PlacedPagesFailed when they can't, the rest of the file written. The thumbnails go in
    /// last, and it throws ThumbnailsFailed when they can't.
    void write(bool compress_content = true);
    void set_pdf17(bool value) { _pdf17 = value; }
    void set_page_bleed(PageBleed::Choice const &choice) { _bleed_override = choice; }
    void set_hyperlinks(bool enabled) { _hyperlinks = enabled; }
    /// Whether named layers become layers of the PDF. What is in them is drawn the same without.
    void set_layers(bool enabled) { _layers = enabled; }
    /// Whether each page gets a small picture of itself (/Thumb).
    void set_thumbnails(bool enabled) { _thumbnails = enabled; }
    void keep_retained_gray_icc(SPDocument const &source) { _gray_icc_source = &source; }
    struct PngSettings {
        int ppi = 0;
        int jpeg_quality = 0;
    };
    void set_png_picture_options(SPDocument const &source, PngSettings rgb, PngSettings gray, bool mono = false)
    {
        _png_source = (rgb.ppi || gray.ppi || rgb.jpeg_quality || gray.jpeg_quality || mono) ? &source : nullptr;
        _rgb = rgb;
        _gray = gray;
        _mono_png = mono;
    }
    void set_printer_marks(bool trim, bool bleed, bool registration, bool colour_bar,
                           unsigned info_pages, double gap, double width)
    {
        _printer_marks = TrimMarks::Settings{TrimMarks::offset(gap), TrimMarks::weight(width), trim, registration,
                                             colour_bar, info_pages, bleed};
    }
    /// Visible artwork, with the page's own bleed or the export override.
    Geom::Rect page_bleed(SPPage const &page) const;
    /// The whole sheet, which has room for the printer's marks around the bleed when there are any.
    Geom::Rect page_media(SPPage const &page) const;

    // Resolve once on the actual export tree, including each clone instance.
    void prepare_overprint(SPDocument &doc, bool native);
    void add_output_intent(SPDocument &doc);
    CapyPDF_ImageId add_picture(capypdf::RasterImage image, capypdf::ImagePdfProperties &props);
    void report_picture(CapyPDF_ImageId image);
    CapyPDF_GraphicsStateId overprint_state(bool on, unsigned mode);

    void set_filter_resolution(unsigned res = 0) { _filter_resolution = res; }
    unsigned get_filter_resolution() const { return _filter_resolution; }

    void set_text_enabled(bool enabled) { _text_enabled = enabled; }
    bool get_text_enabled() const { return _text_enabled; }

    std::optional<CapyPDF_TransparencyGroupId> add_group(ItemContext &context);
    std::optional<CapyPDF_TransparencyGroupId>
    item_to_transparency_group(SPItem const *item, SPStyle const *context_style = nullptr);
    std::optional<CapyPDF_TransparencyGroupId> mask_to_transparency_group(SPItem const &masked);

    std::optional<CapyPDF_GraphicsStateId> get_group_graphics_state(SPStyle const *style,
                                                                    std::optional<CapyPDF_TransparencyGroupId> sm);
    std::optional<std::pair<std::string, CapyPDF_FontId>> get_font(std::shared_ptr<FontInstance> font);

    std::optional<capypdf::Color> get_paint(SPIPaint const &paint, SPStyle const *context_style,
                                            std::optional<double> opacity, PaintFrame const &frame = {});
    capypdf::Color get_color(Colors::Color const &color, std::optional<double> opacity);
    capypdf::Color get_shading_color(Colors::Color const &color, std::optional<double> opacity);

    std::optional<CapyPDF_PatternId> get_pattern(SPPaintServer const *paint, std::optional<double> opacity,
                                                 PaintFrame const &frame = {});

    std::optional<CapyPDF_ImageId> get_image(std::string const &filename, CapyPDF_Image_Interpolation interpolation,
                                            PngPlans const &plans = {});
    /// PROOF: the picture in `data` as a PDF image when CapyPDF's own reader would get it wrong
    /// (a Photoshop file; a TIFF of CMYK or with transparency); nothing otherwise. `samples`:
    /// write retained TIFF levels as device values. A verified grey picture that keeps its
    /// ICC profile uses the ordinary profiled TIFF route. See build-document.cpp.
    std::optional<CapyPDF_ImageId> add_own_pixels(std::string_view data, capypdf::ImagePdfProperties &props,
                                                  bool samples = false);
    /// PROOF: when `filename` is a PDF (a linked .pdf or .ai), the stand-in for its first page,
    /// drawn where it is placed and replaced by the page itself once the file is written
    /// (placed-pages.h), and that page's crop box (PDF units). Nothing otherwise.
    std::optional<std::pair<CapyPDF_TransparencyGroupId, Geom::Rect>> placed_page(std::string const &filename, int index = 1);
    /// PROOF: the stand-in of a picture printed in a spot ink, on the unit square, replaced by the picture
    /// once the file is written (placed-pages.h). Nothing when PDF has no plate for the ink.
    std::optional<CapyPDF_TransparencyGroupId> ink_picture(RetainedSamples::Checked const &kept,
                                                           std::optional<bool> interpolate, SPDocument *document);
private:
    std::optional<CapyPDF_PatternId> get_linear_pattern(SPLinearGradient const *linear, std::optional<double> opacity,
                                                        PaintFrame const &frame);
    std::optional<CapyPDF_PatternId> get_radial_pattern(SPRadialGradient const *radial, std::optional<double> opacity,
                                                        PaintFrame const &frame);
    std::optional<CapyPDF_PatternId> get_mesh_pattern(SPMeshGradient const *mesh, std::optional<double> opacity,
                                                      PaintFrame const &frame);
    std::optional<CapyPDF_PatternId> get_tiling_pattern(SPPattern const *pat, SPPattern const *root,
                                                        PaintFrame const &frame);
    std::optional<CapyPDF_PatternId> get_hatch_pattern(SPHatch const *hatch, PaintFrame const &frame);
    std::optional<CapyPDF_FunctionId> get_gradient_function(SPGradientVector const &vector,
                                                            std::vector<double> const &midpoints,
                                                            std::optional<double> opacity,
                                                            CapyPDF_Device_Colorspace *space, SPDocument *document,
                                                            std::optional<CapyPDF_IccColorSpaceId> &icc,
                                                            std::array<double, 2> domain = {0, 1});
    std::optional<CapyPDF_FunctionId> get_repeat_function(CapyPDF_FunctionId gradient, bool reflected, int from,
                                                          int to);
    std::optional<CapyPDF_FunctionId> get_ramp_function(std::vector<double> const &offsets,
                                                        std::vector<double> const &midpoints,
                                                        std::function<capypdf::Color(std::size_t)> const &color,
                                                        std::array<double, 2> domain = {0, 1});
    std::optional<CapyPDF_FunctionId> gradient_function(SPGradient const *gradient, std::optional<double> opacity,
                                                        CapyPDF_Device_Colorspace &color_space,
                                                        std::optional<CapyPDF_IccColorSpaceId> &icc,
                                                        std::array<double, 2> domain = {0, 1}, bool luminosity = false);
    /// PROOF: a gradient on its inks' plates: the colour space of its shading, and what each stop has of
    /// every colorant in it.
    struct InkShading
    {
        CapyPDF_IccColorSpaceId space;
        std::vector<double> offsets, midpoints;
        std::vector<std::vector<double>> values;
    };
    std::optional<InkShading> ink_shading(SPGradient const *gradient);
    std::map<std::string, CapyPDF_IccColorSpaceId> _ink_spaces;

public:
    CapyPDF_Device_Colorspace get_default_colorspace() const;
    CapyPDF_Device_Colorspace get_colorspace(std::shared_ptr<Colors::Space::AnySpace> const &space) const;
    void note_gradient(SPGradient const *gradient, std::optional<double> opacity, bool raster = false);
    std::optional<CapyPDF_IccColorSpaceId> get_icc_profile(std::shared_ptr<Colors::Space::CMS> const &profile);
    /// PROOF: the plate of a spot ink (named `name`, defined as `alternate` at full strength) in
    /// `document`, made once for each name. Nothing when PDF can't name it (invalid name or None), or
    /// its alternate has no colour: it is then drawn as its display colour, as before.
    std::optional<CapyPDF_SeparationId> spot_plate(std::string const &name, Colors::Color const &alternate,
                                                   SPDocument *document);

    /// PROOF: the plate that prints this ink: Registration's (the ink All), or spot_plate()'s.
    std::optional<CapyPDF_SeparationId> ink_plate(SpotInk::Ink const &ink, SPDocument *document);

protected:
    friend class DrawContext;
    friend class PageContext;
    friend class GroupContext;
    friend class PatternContext;
    friend class TextContext;

    capypdf::Generator &generator() { return _gen; }

    // Used by set_paint_style processes and should include all the SPAttrs used there.
    StyleMemory &paint_memory() { return _paint_memory; }

    std::vector<CapyPDF_AnnotationId> get_anchors_for_page(SPPage const *page);

private:
    // Outlive the generator, whose FreeType faces may keep these files open on Windows.
    std::map<std::string, std::unique_ptr<StaticFont>> _static_fonts;
    DocumentGenerator _gen;

    StyleMemory _paint_memory;

    struct PathInk {
        unsigned mode = 1;
        std::string label;
        std::optional<Ink::InkColour> fill, stroke;
    };
    std::map<SPItem const *, PathInk> _path_inks;
    // Key by layout input, since equal CSS need not mean equal print flags.
    std::map<SPObject const *, PathInk> _text_inks;
    std::set<SPItem const *> _direct;
    std::optional<CapyPDF_GraphicsStateId> _overprint_states[2][2];

    Ink::Detail::Sources _profiles;
    Ink::ProfileRef _press;
    std::map<Ink::ProfileRef, std::optional<CapyPDF_IccColorSpaceId>> _icc_cache;
    std::map<Ink::ProfileRef, std::optional<CapyPDF_IccColorSpaceId>> _rgb_shadings;
    std::optional<CapyPDF_IccColorSpaceId> shading_profile(std::shared_ptr<Colors::Space::AnySpace> const &space);
    std::optional<CapyPDF_IccColorSpaceId> foreign_cmyk(std::shared_ptr<Colors::Space::AnySpace> const &space);
    std::optional<CapyPDF_LabColorSpaceId> _lab;
    std::optional<CapyPDF_SeparationId> _registration_ink;
    std::optional<CapyPDF_SeparationId> _registration_rgb_ink; ///< An RGB document's Registration.
    std::optional<CapyPDF_PatternId> _empty_pattern; ///< Paints nothing.
    /// PROOF: each spot ink's plate by its name, with the definition it was made for; nothing for an
    /// ink that has none (spot_plate).
    std::map<std::string, std::pair<std::string, std::optional<CapyPDF_SeparationId>>> _plates;
    std::map<ItemCacheKey, CapyPDF_TransparencyGroupId> _item_cache;
    std::map<MaskCacheKey, CapyPDF_TransparencyGroupId> _mask_cache;
    std::map<std::string, CapyPDF_PatternId> _pattern_cache;
    std::map<std::string, CapyPDF_FontId> _font_cache;
    bool include_gray_icc(SPImage const &image, RasterPixels const &pixels);
    SPDocument const *_gray_icc_source = nullptr;
    std::size_t _remaining_gray_icc_bytes = 16u << 20; // Same total as the PDF importer.
    std::optional<CapyPDF_ImageId> try_process_png(std::string_view data, capypdf::ImagePdfProperties &props,
                                                  RgbDownsample const &plan, bool gray);
    SPDocument const *_png_source = nullptr;
    PngSettings _rgb;
    PngSettings _gray;
    bool _mono_png = false;
    // Limit extra work even for a link placed at many different output sizes.
    std::size_t _remaining_source_pixels = 64 * 1024 * 1024;
    // Full-size JPEG and packed monochrome have a plan too. Keep the original
    // separate for excluded placements. Options are fixed throughout one export.
    using RasterKey = std::pair<CapyPDF_Image_Interpolation, std::optional<RgbDownsample>>;
    struct LinkedRaster {
        bool gray = false;
        bool mono = false;
        std::map<RasterKey, CapyPDF_ImageId> images;
    };
    std::map<std::string, LinkedRaster> _raster_cache;
    void remember_picture(CapyPDF_ImageId image, std::string_view profile);
    std::map<std::string, std::string, std::less<>> _picture_profiles;
    std::map<int, std::string> _picture_warnings;
    std::set<int> _pictures_with_extra_channels;
    std::string _filename;
    std::map<std::pair<std::string, int>, std::optional<std::pair<CapyPDF_TransparencyGroupId, Geom::Rect>>> _placed_cache;
    std::vector<PlacedPage> _placed;
    std::vector<InkPicture> _ink_pictures;
    std::map<std::string, CapyPDF_TransparencyGroupId> _ink_picture_cache;
    /// An empty form that names itself, for something that goes in once the file is written.
    CapyPDF_TransparencyGroupId stand_in(Geom::Rect const &box, std::string &marker);
    std::string _placed_error; ///< A selected page that must fail the export at write(), before keeping a PDF.

    // Anchors are post-processed into pages
    std::optional<bool> _hyperlinks; ///< Only standalone PDF exports choose. Other writers keep hidden annotations.
    std::set<SPAnchor const *> _anchors;

    unsigned _filter_resolution = 0; // Do not rasterise
    bool _text_enabled = true;
    bool _pdf17 = false;
    PageBleed::Choice _bleed_override;
    bool _layers = true; ///< Only standalone PDF exports can leave them out.
    bool _thumbnails = false;
    std::optional<TrimMarks::Settings> _printer_marks;
};

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif /* !EXTENSION_INTERNAL_PDFOUTPUT_BUILDER_H */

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

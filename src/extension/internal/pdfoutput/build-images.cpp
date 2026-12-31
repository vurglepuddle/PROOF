// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Specific functionality for image handling
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "bad-uri-exception.h"
#include <algorithm>
#include <cstring>
#include <set>
#include "colors/color.h"
#include "colors/document-colors.h"
#include "colors/spaces/base.h"
#include "build-drawing.h"
#include "build-page.h"
#include "display/cairo-utils.h"
#include "display/drawing-item.h"
#include "display/tiff-pixels.h"
#include "display/gray-icc-binding.h"
#include "display/retained-samples.h"
#include "document.h"
#include "extension/internal/gray-picture-report.h"
#include "extension/internal/picture-channel-report.h"
#include "helper/pixbuf-ops.h"
#include "io/link-policy.h"
#include "object/paint-visibility.h"
#include "object/sp-image.h"
#include "object/sp-gradient.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-pattern.h"
#include "object/sp-use.h"
#include "object/sp-root.h"
#include "object/uri.h"
#include "page-manager.h"
#include "preflight/picture.h"
#include "style.h"
#include "svg/svg.h"
#include "util/units.h"
#include "util/uri.h"
#include "util/scope_exit.h"
#include "xml/href-attribute-helper.h"
#include "xml/repr.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

static CapyPDF_Image_Interpolation get_interpolation(SPImageRendering rendering)
{
    switch (rendering) {
        case SP_CSS_IMAGE_RENDERING_OPTIMIZEQUALITY:
            return CAPY_INTERPOLATION_SMOOTH;
            break;
        case SP_CSS_IMAGE_RENDERING_OPTIMIZESPEED:
        case SP_CSS_IMAGE_RENDERING_PIXELATED:
        case SP_CSS_IMAGE_RENDERING_CRISPEDGES:
            return CAPY_INTERPOLATION_PIXELATED;
            break;
        case SP_CSS_IMAGE_RENDERING_AUTO:
        default:
            break;
    }
    return CAPY_INTERPOLATION_AUTO;
}

// Both the filter rasterizer and an SPImage's immutable canvas view
// expose premultiplied Cairo pixels. PDF stores straight colour and
// separate coverage. Read the existing surface without changing it.
static capypdf::RasterImage display_picture(cairo_surface_t *surface, bool luminosity = false)
{
    cairo_surface_flush(surface);
    auto data = cairo_image_surface_get_data(surface);
    auto width = cairo_image_surface_get_width(surface);
    auto height = cairo_image_surface_get_height(surface);
    auto stride = cairo_image_surface_get_stride(surface);

    auto builder = capypdf::RasterImageBuilder();
    builder.set_size(width, height);
    builder.set_colorspace(luminosity ? CAPY_IMAGE_CS_GRAY : CAPY_IMAGE_CS_RGB);
    builder.set_pixel_depth(8);
    builder.set_alpha_depth(8);

    std::vector<char> pixels;
    std::vector<char> alpha;
    pixels.reserve(std::size_t(width) * height * (luminosity ? 1 : 3));
    alpha.reserve(std::size_t(width) * height);

    // Split the color and alpha from each other
    for (int y = 0; y < height; y++) {
        std::size_t p = std::size_t(y) * stride;
        for (int x = 0; x < width; x++) {
            // Cairo's ARGB32 word is in native byte order.
            guint32 pixel;
            std::memcpy(&pixel, data + p, sizeof(pixel));
            auto const a = pixel >> 24;
            auto const r = (pixel >> 16) & 255, g = (pixel >> 8) & 255, b = pixel & 255;
            if (luminosity) {
                // Match MaskLuminanceToAlpha on premultiplied canvas
                // pixels. PDF would give red and blue different weights.
                auto const light = (109 * r + 366 * g + 37 * b + 256) / 512;
                pixels.push_back(unpremul_alpha(light, a));
            } else {
                pixels.push_back(unpremul_alpha(r, a));
                pixels.push_back(unpremul_alpha(g, a));
                pixels.push_back(unpremul_alpha(b, a));
            }
            alpha.push_back(a);
            p += 4;
        }
    }

    builder.set_pixel_data(pixels.data(), pixels.size());
    builder.set_alpha_data(alpha.data(), alpha.size());

    return builder.build();
}

/**
 * Draw the raster data stored in URI into the PDF context.
 */
void DrawContext::paint_raster(SPImage const *image)
{
    if (image->linkMissing() && !export_test_failure("picture", get_id(image))) {
        report_missing_picture(_doc.report, *image, get_id(image), _doc.missing_link_action);
        // The existing PDF route omits absent links, including those with a canvas preview.
        // Ignoring a link must never hide an independently stale retained-samples error.
        if (image->getRepr()->attribute("proof:samples")) {
            auto const kept = RetainedSamples::read(*image->getRepr(), {}, 0, 0);
            _doc.report.error(get_id(image), kept.reason());
        }
        return;
    }
    auto image_box = image->bbox(Geom::identity(), SPItem::GEOMETRIC_BBOX);
    if (!image_box) {
        _doc.report.error(get_id(image), _("Could not determine picture size."));
        return;
    }

    auto const interpolation = get_interpolation(image->style->image_rendering.computed);

    // If pixbuf is requested AFTER getURI it will sometimes return zero. This is a bug.
    if (!image->pixbuf) {
        _doc.report.error(get_id(image), _("Could not read picture."));
        return;
    }
    auto img_width = image->pixbuf->width();
    auto img_height = image->pixbuf->height();

    // Measure the fitted source before clipping. The local PDF context can
    // start at a Form boundary and need not include all parent transforms.
    auto const plans = [&]() -> PngPlans {
        if (!_doc._png_source || image->document != _doc._png_source || _soft_mask ||
            interpolation == CAPY_INTERPOLATION_PIXELATED || image->isInMask()) return {};
        // A profile can belong to the placement. Either PNG type can also be a
        // preview of retained print samples, even when only some tags remain.
        auto const *repr = image->getRepr();
        if (repr->attribute("color-profile") || repr->attribute("proof:samples") ||
            repr->attribute("proof:samples-for") || repr->attribute("proof:calibrated-gray") ||
            repr->attribute("proof:ink") || repr->attribute("proof:ink-alternate") ||
            repr->attribute("proof:ink-tint")) return {};
        // Only ordinary document placements have an unambiguous print size.
        // A marker outside <defs> is itself a group. Its stroke-dependent
        // scale is applied when the path paints it, outside i2doc_affine().
        for (SPObject const *node = image; node; node = node->parent) {
            auto const item = cast<SPItem>(node);
            if (!item || item->cloned || is<SPMarker>(item) || item->getMaskObject()) return {};
            if (node != image->document->getRoot()) continue;
            auto const measured = Preflight::measure_picture(*image, image->i2doc_affine());
            if (!measured) return {};
            auto const plan = [&](Document::PngSettings settings) {
                auto size = plan_rgb_downsample(img_width, img_height, measured->ppi_min, settings.ppi);
                if (!size && settings.jpeg_quality) {
                    size = RgbDownsample{img_width, img_height, img_width, img_height};
                }
                return size;
            };
            PngPlans result{.rgb = plan(_doc._rgb), .gray = plan(_doc._gray)};
            if (_doc._mono_png) result.mono = RgbDownsample{img_width, img_height, img_width, img_height};
            return result;
        }
        return {};
    }();

    auto href = Inkscape::getHrefAttribute(*image->getRepr()).second;
    auto [base64, base64_type] = extract_uri_data(href);
    std::string picture_error = _("Could not read picture.");
    std::optional<CapyPDF_ImageId> raster_id;
    std::unique_ptr<SPDocument> svg;
    std::optional<std::pair<CapyPDF_TransparencyGroupId, Geom::Rect>> placed;

    gsize decoded_len = 0;
    const char *decoded = nullptr;
    auto free_decoded = scope_exit([&] { g_free(const_cast<char *>(decoded)); });

    if (export_test_failure("picture", get_id(image))) {
        try { _doc.get_image("PROOF-test-unreadable-picture", interpolation); }
        catch (std::exception const &) { _doc.report.error(get_id(image), _("Could not read picture.")); }
        return;
    }
    if (base64_type == Base64Data::NONE) {
        // We don't use Inkscape::URI for base64 because if it's memory limits
        try {
            auto uri = image->getURI();
            if (!Inkscape::IO::may_follow_link(uri.toNativeFilename(), image->document->getDocumentBase())) {
                // PROOF: a file on another computer isn't looked up (io/link-policy.h).
            } else if (uri.getMimeType() == "image/svg+xml") {
                svg = SPDocument::createNewDoc(uri.toNativeFilename().c_str());
            } else if ((placed = _doc.placed_page(uri.toNativeFilename(), image->pdfPage()))) {
                // PROOF: a placed PDF page (a linked .pdf or .ai), the page itself.
            } else {
                // This is cached against the doc cache as the same filename might
                // be loaded multiple times in the same document.
                if (image->getRepr()->attribute("proof:samples")) {
                    // One snapshot supplies both the identity check and the fallback PDF image.
                    gchar *bytes = nullptr;
                    if (!g_file_get_contents(uri.toNativeFilename().c_str(), &bytes, &decoded_len, nullptr)) {
                        throw std::runtime_error("Could not read picture bytes.");
                    }
                    decoded = bytes;
                    base64_type = Base64Data::RASTER;
                } else {
                    raster_id = _doc.get_image(uri.toNativeFilename(), interpolation, plans);
                }
            }
        } catch (Inkscape::BadURIException const &e) {
            picture_error = std::string(_("Could not read picture: ")) + e.what();
            _doc.report.error(get_id(image), picture_error);
        } catch (std::exception const &e) {
            picture_error = std::string(_("Could not export picture: ")) + e.what();
            _doc.report.error(get_id(image), picture_error);
        }
    } else {
        decoded = (char *)g_base64_decode(base64, &decoded_len);
    }

    auto props = capypdf::ImagePdfProperties();
    props.set_interpolate(interpolation);
    // TODO: props.set_conversion_intent(...)

    // PROOF: an Illustrator picture of CMYK or grey keeps its samples apart from the RGB it
    // shows with (proof:samples, a TIFF); they go to print, while the picture is still theirs.
    auto const kept = RetainedSamples::read(*image->getRepr(),
        decoded ? std::string_view(decoded, decoded_len) : std::string_view{}, img_width, img_height);
    // A nested Form may still be inside a luminosity mask. Use the
    // brightness and alpha seen on the canvas there. In particular, the
    // embedded PNG can predate the current document press or ink tint.
    bool const valid = kept.state == RetainedSamples::State::Valid;
    std::optional<CapyPDF_TransparencyGroupId> inked;
    if (valid && (_soft_mask || image->isInMask()) &&
        (kept.ink || kept.pixels->model == RasterPixels::Model::CMYK ||
         (kept.pixels->model == RasterPixels::Model::Gray && RetainedSamples::calibrated_gray(*image->getRepr())))) {
        // A lone picture can supply the mask's brightness directly.
        // Keep the RGB channels when other paints may blend with it.
        bool const single = is<SPMask>(image->parent) && !image->isFiltered() &&
                            image->style->mix_blend_mode.value == SP_CSS_BLEND_NORMAL &&
                            std::none_of(image->parent->children.begin(), image->parent->children.end(),
                                         [image](auto const &child) { return &child != image && is<SPItem>(&child); });
        raster_id = _doc.add_picture(display_picture(image->pixbuf->getSurfaceRaw(), single), props);
    } else if (valid && kept.ink) {
        inked = _doc.ink_picture(kept, interpolation == CAPY_INTERPOLATION_AUTO
                                           ? std::nullopt
                                           : std::optional(interpolation == CAPY_INTERPOLATION_SMOOTH),
                                 image->document);
        if (!inked) {
            _doc.report.add(get_id(image), Glib::ustring::compose(
                _("The picture's ink %1 could not be named in the PDF. It was converted to RGB."), kept.ink->name).raw(),
                Severity::Warning);
        }
    } else if (valid) {
        try {
            // A verified grey profile follows the same path as a tagged
            // TIFF placed directly. Coverage and ink took their own paths above.
            bool const device_samples = !_doc._gray_icc_source ||
                                        !RetainedSamples::gray_icc_matches(*image->getRepr(), kept.tiff) ||
                                        !_doc.include_gray_icc(*image, *kept.pixels);
            auto const id = _doc.add_own_pixels(kept.tiff, props, device_samples);
            if (id) {
                raster_id = id;
                if (device_samples && !_soft_mask) report_gray_calibration(_doc.report, *image->getRepr(), kept);
            } else {
                _doc.report.error(get_id(image), _("Retained samples are unreadable."));
            }
        } catch (std::exception const &) {
            _doc.report.error(get_id(image), _("Retained samples are unreadable."));
        }
    } else if (kept.state != RetainedSamples::State::Absent) {
        _doc.report.error(get_id(image), kept.reason());
    }

    if (decoded && base64_type == Base64Data::RASTER && !raster_id && !inked) {
        try {
            auto const data = std::string_view(decoded, decoded_len);
            bool const gray = gray_png_header(data);
            if (auto const &plan = plans.select(gray, _doc._mono_png && mono_png_header(data))) {
                raster_id = _doc.try_process_png(data, props, *plan, gray);
            }
            if (!raster_id) raster_id = _doc.add_own_pixels(data, props);
            if (!raster_id) {
                // Note this memory image is not cached.
                auto image = _doc._gen.load_image_from_memory(decoded, decoded_len);
                raster_id = _doc.add_picture(std::move(image), props);
            }
        } catch (std::exception &e) {
            picture_error = std::string(_("Could not export picture: ")) + e.what();
            _doc.report.error(get_id(image), picture_error);
        }
    }

    if (decoded && base64_type == Base64Data::SVG) {
        // Sizing and painting the loaded document depends on the SVG being
        // up to date and having a viewBox and width/height that makes sense.
        svg = SPDocument::createNewDocFromMem({decoded, decoded_len});
    }

    if (svg) {
        svg->ensureUpToDate();
        auto doc_width = svg->getWidth().value("px");
        auto doc_height = svg->getHeight().value("px");

        // The inside is how the SVG is painted wrt its own viewbox in the svg tag.
        auto inside_box = svg->getRoot()->get_paintbox(doc_width, doc_height, svg->getViewBox());
        auto inside =
            Geom::Affine(inside_box->width(), 0, 0, inside_box->height(), inside_box->left(), inside_box->bottom());

        // The outside is where on the document this svg will be placed.
        auto outside_box = image->get_paintbox(doc_width, doc_height, image_box);
        auto outside =
            Geom::Affine(outside_box->width(), 0, 0, outside_box->height(), outside_box->left(), outside_box->bottom());

        if (auto drawing_id = _doc.item_to_transparency_group(svg->getRoot())) {
            save_state();
            // Clip to the outside box, because svg's can run over their defined edges.
            set_clip_rectangle(outside_box);

            // The inverse of Inside reduces the svg rendering to a unit square.
            transform(inside.inverse() * outside);

            _ctx.cmd_Do(*drawing_id);
            restore_state();
        } else {
            _doc.report.error(get_id(image), _("Could not export embedded SVG picture."));
        }
    } else if (placed) {
        // The page's crop box (PDF units, y up) onto where the picture goes, as a picture's
        // pixels are: its x across, its y turned down.
        auto const &[group, crop] = *placed;
        auto const paint_box = image->get_paintbox(crop.width(), crop.height(), image_box);
        double const sx = paint_box->width() / crop.width(), sy = paint_box->height() / crop.height();
        save_state();
        set_clip_rectangle(image_box);
        transform(Geom::Affine(sx, 0, 0, -sy, paint_box->left() - crop.left() * sx, paint_box->bottom() + crop.top() * sy));
        _ctx.cmd_Do(group);
        restore_state();
    } else if (raster_id || inked) {
        if (raster_id) _doc.report_picture(*raster_id);
        // Format the width and height into a transformation matrix, the image is a unit square painted
        // from the bottom upwards so must be scaled out and flipped. A slice's paint box
        // can be larger than its viewport: clip before applying the pixel transform, as
        // the canvas does, keeping any existing explicit clip as well.
        auto paint_box = image->get_paintbox(img_width, img_height, image_box);
        auto outside =
            Geom::Affine(paint_box->width(), 0, 0, -paint_box->height(), paint_box->left(), paint_box->bottom());

        save_state();
        set_clip_rectangle(image_box);
        transform(outside);
        if (inked) _ctx.cmd_Do(*inked);
        else _ctx.cmd_Do(*raster_id);
        restore_state();
    } else {
        _doc.report.error(get_id(image), picture_error);
    }

}

/**
 * Draw an item as a bitmap and return.
 *
 * @arg item - The SPItem to convert to a bitmap
 * @arg tr - Item transformation to apply
 * @arg resolution - The DPI resolution to use.
 * @arg antialias - Optionally turn off antialiasing.
 */
void DrawContext::paint_item_to_raster(SPItem const *item, Geom::Affine const &tr, double resolution, bool antialias)
{
    auto doc = item->document;
    // Filter rasterization bypasses get_paint(). Audit its paint graph before Cairo converts it.
    if (Colors::DocumentColors::mode(doc) == Colors::Space::Type::CMYK) {
        _doc.report.add(get_id(item), _("This effect was rendered as an RGB picture. CMYK ink amounts may change."),
                        Severity::Warning);
    }
    std::set<SPObject const *> seen;
    auto note = [&](auto const &self, SPObject const *object) -> void {
        if (!object || !seen.insert(object).second) return;
        if (auto *gradient = cast<SPGradient>(object)) {
            _doc.note_gradient(gradient, {}, true);
            return;
        }
        auto const previous = _doc.current_object;
        auto restore = scope_exit([&] { _doc.current_object = previous; });
        if (auto *painted = cast<SPItem>(object)) {
            if (paint_hidden(*painted)) return;
            _doc.current_object = get_id(painted);
            SPIPaint const *paints[] = {&painted->style->fill, &painted->style->stroke};
            for (auto const *paint : paints) {
                if (paint->isColor() && paint->getColor().getSpace()->getComponentType() == Colors::Space::Type::LAB) {
                    _doc.report.add(_doc.current_object, _("Lab colour was converted to RGB."), Severity::Warning);
                } else if (paint->isPaintserver() && paint->href) self(self, paint->href->getObject());
            }
            self(self, painted->getMaskObject());
        }
        if (auto *use = cast<SPUse>(object)) self(self, use->child);
        if (auto *pattern = cast<SPPattern>(object)) self(self, pattern->ref.getObject());
        for (auto const &child : object->children) self(self, &child);
    };
    note(note, item);

    auto const i2doc = item->i2doc_affine();
    auto const bbox = item->visualBounds(i2doc, true, false, true);
    auto aa = antialias ? Antialiasing::Good : Antialiasing::None;

    // PROOF: only the item, without the opacity of its own and of what it is in, which are applied
    // where the picture is placed. The picture had them too.
    auto pb = std::unique_ptr<Pixbuf>{bbox ? sp_generate_item_bitmap(*item, *bbox, resolution, aa) : nullptr};
    if (!pb || pb->height() <= 0) {
        _doc.report.error(get_id(item), _("Could not render object to a picture."));
        return;
    }

    auto image = display_picture(pb->getSurfaceRaw());
    auto const width = pb->width();
    auto const height = pb->height();

    // The picture shows the item as it stands on the page, turned and stretched, so that is where it goes.
    // It is a whole number of pixels, which can be a little more than the box.
    auto const size = Geom::Point(width, height) * Util::Quantity::convert(1.0 / resolution, "in", "px");
    auto const boxtr = Geom::Affine(size.x(), 0, 0, -size.y(), bbox->left(), bbox->top() + size.y()) * i2doc.inverse();
    auto props = capypdf::ImagePdfProperties();

    auto image_id = _doc.generator().add_image(image, props);
    save_state();
    transform(boxtr * tr);
    _ctx.cmd_Do(image_id);
    restore_state();
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

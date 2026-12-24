// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Build a capypdf document.
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024-2025 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "build-document.h"
#include "display/raster-pixels.h"
#ifdef PROOF_CAPYPDF_RAW_PROFILE
#include "3rdparty/capypdf-version.h"
#endif

#include <cstdio>
#include <format>
#include <glib/gstdio.h>

#include "build-drawing.h"
#include "build-page.h"
#include "build-text.h"
#include "colors/cms/profile.h"
#include "display/psd-pixels.h"
#include "display/tiff-pixels.h"
#ifdef WITH_POPPLER
#include "extension/internal/pdfinput/placed-page.h"
#endif
#include "object/sp-anchor.h"
#include "object/even-stroke.h"
#include "object/sp-flowtext.h"
#include "object/sp-image.h"
#include "object/sp-item.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/sp-symbol.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "style.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

/**
 * Attempt to get an object's id, even if it's a clone.
 */
std::string get_id(SPObject const *obj)
{
    if (auto id = obj->getId()) {
        return id;
    }
    if (auto repr_id = obj->getRepr()->attribute("id")) {
        return repr_id;
    }
    g_error("Object doesn't have any sort of id.");
}

void Document::set_label(uint32_t page, std::string const &label)
{
    _gen.add_page_labeling(page, {}, label, {});
}

void Document::add_page(PageContext &page)
{
    page.finalize();
    _gen.add_page(page._ctx);
}

std::optional<CapyPDF_TransparencyGroupId> Document::add_group(ItemContext &group_ctx)
{
    if (!group_ctx.is_valid()) {
        return {};
    }
    // The page root is painted once without the item's transform. It must
    // never alias a form used for a placed item.
    group_ctx.paint();
    return _gen.add_transparency_group(group_ctx._ctx);
}

// A form's BBox is a hard clip. Layout::bounds allows half a pen for
// text, but a sharp corner of a V or an A can reach much farther. Enclose
// the pen in form coordinates, also in every containing form. This is
// a conservative clip allowance, not a new visual size for the editor.
static void include_text_joins(Geom::OptRect &box, SPObject const &object, Geom::Affine frame)
{
    if (auto item = cast<SPItem>(&object); item && (is<SPText>(item) || is<SPFlowtext>(item))) {
        double reach = 0;
        auto scan = [&](auto &&self, SPObject const &node) -> void {
            if (auto s = node.style; s && !s->stroke.isNone() && s->stroke_opacity.value &&
                                     !s->vector_effect.stroke && !s->stroke_extensions.hairline) {
                double const limit = std::max(std::sqrt(2.), double(s->stroke_miterlimit.value));
                reach = std::max(reach, .5 * s->stroke_width.computed * limit);
            }
            for (auto const &child : node.children) self(self, child);
        };
        scan(scan, object);
        if (reach == 0) return;
        if (auto letters = item->geometricBounds(frame)) {
            auto const m = pen_space(*item).inverse() * frame;
            letters->expandBy(reach * std::hypot(m[0], m[2]), reach * std::hypot(m[1], m[3]));
            box.unionWith(*letters);
        }
        return;
    }
    if (auto use = cast<SPUse>(&object)) {
        frame = Geom::Translate(use->x.computed, use->y.computed) * frame;
    } else if (auto symbol = cast<SPSymbol>(&object)) {
        frame = symbol->c2p * frame;
    }
    for (auto const &child : object.children) {
        if (auto leaf = cast<SPItem>(&child); leaf && !leaf->isHidden()) {
            include_text_joins(box, *leaf, leaf->transform * frame);
        }
    }
}

Geom::OptRect form_bounds(SPItem const *item)
{
    auto box = item->visualBounds(Geom::identity(), true, false, true);
    if (box) include_text_joins(box, *item, Geom::identity());
    return box;
}

/**
 * Render any type of item into a transparency group.
 *
 * @arg item - The item to render into a TransparencyGroup
 * @arg context_style - Used only for rendering markers with context-fill and context-stroke
 * @arg is_soft_mask - Used to indicate that this transparency group is a soft mask use
 */
std::optional<CapyPDF_TransparencyGroupId>
Document::item_to_transparency_group(SPItem const *item, SPStyle const *context_style, bool is_soft_mask)
{
    if (item->isHidden()) {
        return {};
    }

    // Clones share XML IDs, but have their own shadow items, inherited
    // paint and overprint decisions. Context also matters for markers.
    ItemCacheKey cache_key{item->document->serial(), item, context_style, is_soft_mask};
    auto tr = item->transform;
    if (auto marker = cast<SPMarker>(item)) {
        tr = marker->c2p * tr;
    }

    if (auto const it = _item_cache.find(cache_key); it != _item_cache.end()) {
        return it->second;
    }

    // Groups require pre-defined clipping regions which must not be transformed
    auto bbox = form_bounds(item);
    if (!bbox || bbox->width() == 0 || bbox->height() == 0) {
        return {};
    }

    // Remember all anchors for later post-processing
    if (auto anchor = cast<SPAnchor>(item)) {
        _anchors.insert(anchor);
    }

    // Draw item on a group so a mask, blend-mode, used-by-clone or opacity can be applied to it globally.
    auto group_ctx = PdfBuilder::GroupContext(*this, *bbox, is_soft_mask, is_soft_mask || is_isolated(item));
    group_ctx.set_matrix(tr);
    group_ctx.paint_item(item, Geom::identity(), context_style);

    // We save the group_ctx id so it can be painted in any other contexts (symbols, clones, markers, etc)
    auto const item_id = _gen.add_transparency_group(group_ctx._ctx);
    _item_cache[cache_key] = item_id;
    return item_id;
}

/**
 * Render the mask of an item out to a transparency group context.
 */
std::optional<CapyPDF_TransparencyGroupId> Document::mask_to_transparency_group(SPItem const &masked)
{
    auto const *mask = masked.getMaskObject();
    auto transform = masked.transform;
    if (mask->mask_content_units() == SP_CONTENT_UNITS_OBJECTBOUNDINGBOX) {
        // The mask is drawn as a part of the item's box.
        if (auto box = masked.geometricBounds()) {
            transform = Geom::Scale(box->dimensions()) * Geom::Translate(box->min()) * transform;
        }
    }

    // Note: This would normally run through item_to_transparency_group, but SPMask isn't an SPItem

    // Items are cached so they can be reused
    auto cache_key = std::make_tuple(mask->document->serial(), mask,
        std::array{transform[0], transform[1], transform[2], transform[3], transform[4], transform[5]});

    if (auto const it = _mask_cache.find(cache_key); it != _mask_cache.end()) {
        return it->second;
    }

    auto bbox = mask->visualBounds(transform);
    if (bbox) include_text_joins(bbox, *mask, transform);
    if (!bbox) {
        return {};
    }

    auto group_ctx = PdfBuilder::GroupContext(*this, *bbox);
    // A luminosity mask needs an explicit blending space, including when another
    // mask composites it. Without it, translucent white can become fully opaque.
    capypdf::TransparencyGroupProperties props;
    props.set_CS(CAPY_DEVICE_CS_RGB);
    props.set_I(true);
    props.set_K(false);
    group_ctx._ctx.set_transparency_group_properties(props);
    group_ctx.transform(transform);

    for (auto &obj : mask->children) {
        if (auto child_item = cast<SPItem>(&obj)) {
            std::optional<CapyPDF_TransparencyGroupId> nested_mask;
            if (auto child_mask = child_item->getMaskObject(); child_mask && !group_ctx.should_rasterize(*child_item)) {
                nested_mask = mask_to_transparency_group(*child_item);
                if (!nested_mask) continue; // Nothing shows through an empty mask.
            }
            if (auto item_id = item_to_transparency_group(child_item)) {
                group_ctx.paint_group(*item_id, child_item->style, Geom::identity(), nested_mask);
            }
        }
    }

    auto const item_id = _gen.add_transparency_group(group_ctx._ctx);
    _mask_cache[cache_key] = item_id;
    return item_id;
}

/**
 * Render gradient transparencies into a transparency mask
 */
std::optional<CapyPDF_TransparencyGroupId> Document::style_to_transparency_mask(SPStyle const *style,
                                                                                SPStyle const *context_style)
{
    // The mask is painted in this object's own user space, as is its colour group. A shared
    // gradient's other users have different transforms and must not contribute to this mask.
    auto const *item = cast<SPItem>(style->object);
    if (!item || !style_has_gradient_transparency(style)) return {};
    auto const bbox = form_bounds(item);
    if (!bbox) return {};
    auto gradient_mask = PdfBuilder::GroupContext(*this, *bbox, true);
    auto const style_map = _paint_memory.get_ifset(style);
    gradient_mask.set_paint_style(style_map, style, context_style);
    gradient_mask.paint_item(item, Geom::identity(), context_style);
    return _gen.add_transparency_group(gradient_mask._ctx);
}

/**
 * Load an anchor link and add it to the page.
 *
 * @arg page - Limit the anchors to just this page.
 * @arg page_tr - The transformation in the PDF used to place the anchor's box.
 */
std::vector<CapyPDF_AnnotationId> Document::get_anchors_for_page(SPPage const *page)
{
    auto page_tr = PageContext::page_transform(page);
    std::vector<CapyPDF_AnnotationId> result;
    for (auto a : _anchors) {
        auto bbox = a->visualBounds(a->i2doc_affine() * page_tr, true, false, true);
        if (!bbox || !a->href || !page->itemOnPage(a)) {
            continue;
        }

        auto annot = capypdf::Annotation();
        annot.set_rectangle(bbox->left(), bbox->bottom(), bbox->right(), bbox->top());
        annot.set_flags(CAPY_ANNOTATION_FLAG_HIDDEN);

        if (a->local_link) {
            auto obj = a->local_link->getObject();
            auto dest = capypdf::Destination();
            if (auto target_page = cast<SPPage>(obj)) {
                dest.set_page_fit(target_page->getPageIndex());
                annot.set_destination(dest);
            } else if (auto item = cast<SPItem>(obj)) {
                auto target_page = item->document->getPageManager().getPageFor(item, false);
                auto target_tr = PageContext::page_transform(target_page);
                auto item_box = item->visualBounds(item->i2doc_affine() * target_tr);
                dest.set_page_xyz(target_page->getPageIndex(), {}, item_box->bottom(), {});
                annot.set_destination(dest);
            } else {
                // This happens because of an Inkscape bug elsewhere in the code.
                annot.set_uri(std::string(a->href));
            }
        } else {
            // This pathway is currently not working because of the above bug
            annot.set_uri(std::string(a->href));
        }
        result.push_back(_gen.add_annotation(annot));
    }
    return result;
}

/**
 * PROOF: a picture from its own pixels (display/raster-pixels.h): a Photoshop file's merged
 * image, which CapyPDF doesn't read, or a TIFF of CMYK or with transparency. Its CMYK goes out
 * as its numbers, DeviceCMYK under the document's output profile (Illustrator's "Preserve
 * Numbers"), not tagged with the picture's own profile, which a RIP would convert from. Its
 * transparency goes into the SMask straight, though Photoshop keeps it premultiplied or matted,
 * and every sample keeps its depth. CapyPDF's own TIFF reader gives every pixel the first
 * pixel's alpha (separate_tif_alpha in imagefileops.cpp; PROOF-cmyk-pictures.md), so a cut-out
 * picture vanished from the PDF.
 */
std::optional<CapyPDF_ImageId> Document::add_own_pixels(std::string_view data, capypdf::ImagePdfProperties &props,
                                                        bool samples)
{
    std::optional<RasterPixels> tiff;
    if (looks_like_psd(data)) {
        tiff = read_psd(data);
    } else if (looks_like_tiff(data)) {
        tiff = read_tiff(data);
        // Opaque RGB keeps CapyPDF's reading and profile. Use our reader for tagged gray
        // too: CapyPDF rejects some gray TIFFs that omit tags with standard defaults.
        if (!samples && tiff && tiff->model != RasterPixels::Model::CMYK && tiff->alpha.empty() &&
            (tiff->model != RasterPixels::Model::Gray || tiff->profile.empty())) return {};
    }
    if (!tiff) return {};
    // PDF's samples of 16 bits are big-endian.
    auto big_endian = [&](std::vector<std::uint8_t> &samples) {
        if (tiff->bits != 16) return;
        auto *p = reinterpret_cast<std::uint16_t *>(samples.data());
        for (std::size_t i = 0; i < samples.size() / 2; ++i) {
            auto const v = p[i];
            samples[2 * i] = std::uint8_t(v >> 8);
            samples[2 * i + 1] = std::uint8_t(v & 0xff);
        }
    };
    big_endian(tiff->colour);
    big_endian(tiff->alpha);
    class ProfiledBuilder : public capypdf::RasterImageBuilder {
    public:
        void set_profile(std::string_view bytes) {
#ifdef PROOF_CAPYPDF_RAW_PROFILE
            capypdf::proof::set_raster_profile(*this, bytes);
#else
            throw std::runtime_error("This PDF backend cannot attach a raw picture profile.");
#endif
        }
    };
    auto builder = ProfiledBuilder();
    if (!samples && tiff->model != RasterPixels::Model::CMYK && !tiff->profile.empty()) {
        if (raster_profile_channels(tiff->profile) != tiff->channels()) {
            throw std::runtime_error("The picture's embedded profile does not match its samples.");
        }
        builder.set_profile(tiff->profile);
    }
    builder.set_size(tiff->width, tiff->height);
    builder.set_colorspace(tiff->model == RasterPixels::Model::CMYK  ? CAPY_IMAGE_CS_CMYK
                           : tiff->model == RasterPixels::Model::RGB ? CAPY_IMAGE_CS_RGB
                                                                   : CAPY_IMAGE_CS_GRAY);
    builder.set_pixel_depth(tiff->bits);
    builder.set_pixel_data(reinterpret_cast<char const *>(tiff->colour.data()), tiff->colour.size());
    if (!tiff->alpha.empty()) {
        builder.set_alpha_depth(tiff->bits);
        builder.set_alpha_data(reinterpret_cast<char const *>(tiff->alpha.data()), tiff->alpha.size());
    }
    auto image = builder.build();
    auto id = _gen.add_image(image, props);
    if (tiff->model == RasterPixels::Model::CMYK) remember_picture(id, tiff->profile);
    return id;
}

std::optional<std::pair<CapyPDF_TransparencyGroupId, Geom::Rect>> Document::placed_page(std::string const &filename, int index)
{
    auto const key = std::pair(filename, index);
    if (auto const it = _placed_cache.find(key); it != _placed_cache.end()) {
        return it->second;
    }
    auto &placed = _placed_cache[key];
#ifdef WITH_POPPLER
    gchar head[8] = {};
    if (FILE *f = g_fopen(filename.c_str(), "rb")) {
        auto const n = std::fread(head, 1, 5, f);
        std::fclose(f);
        if (n != 5) return placed;
    }
    if (!looks_like_pdf(std::string_view(head, 5))) return placed;
    std::string why;
    auto const crop = placed_page_crop(filename, &why, index);
    if (!crop) {
        if (index != 1 && _placed_error.empty()) _placed_error = "a selected placed page can't go into the PDF: " + why;
        g_warning("A placed page can't go into the PDF: %s (%s)", why.c_str(), filename.c_str());
        return placed;
    }
    // A stand-in that names itself, to be found and replaced once the file is written: a path
    // drawn with nothing, where no page draws (CapyPDF's C++ side has no marked content).
    double const name = 7'700'000.0 + double(_placed.size() + 1);
    auto const marker = std::format("{:f} {:f} {:f} {:f} re", name, name, 1.0, 1.0);
    GroupContext stand_in(*this, *crop, false, false);
    stand_in._ctx.cmd_re(name, name, 1.0, 1.0);
    stand_in._ctx.cmd_n();
    placed = std::pair(_gen.add_transparency_group(stand_in._ctx), *crop);
    _placed.push_back({filename, marker, index});
#endif
    return placed;
}

void Document::write()
{
    if (!_placed_error.empty()) throw PlacedPagesFailed(_placed_error, false);
    std::string error;
    if (_pdf17 && !placed_pages_pdf17_compatible(_placed, error)) {
        throw PlacedPagesFailed(error, false);
    }
    _gen.write();
    if (!splice_placed_pages(_filename, _placed, error, _pdf17)) {
        throw PlacedPagesFailed(error);
    }
}

void Document::remember_picture(CapyPDF_ImageId image, std::string_view profile)
{
    if (Ink::press_numbers(_press, {reinterpret_cast<unsigned char const *>(profile.data()), profile.size()})) return;
    auto known = _picture_profiles.find(profile);
    if (known == _picture_profiles.end()) {
        auto [it, inserted] = _picture_profiles.try_emplace(std::string(profile));
        std::string name;
        try {
            if (auto icc = Colors::CMS::Profile::create_from_data(it->first)) name = icc->getName();
        } catch (Colors::CMS::CmsProfileError const &) {
            // An unreadable description must not lose the ink amounts or the warning.
        }
        if (name.empty()) name = _("unnamed press");
        it->second = Glib::ustring::compose(
            _("CMYK ink amounts kept. These pictures were made for %1 (picture profile %2)."),
            name, _picture_profiles.size()).raw();
        known = it;
    }
    _picture_warnings.emplace(image.id, known->second);
}

void Document::report_picture(CapyPDF_ImageId image)
{
    // Even on a cache hit the placement has its own name.
    if (auto it = _picture_warnings.find(image.id); it != _picture_warnings.end()) {
        report.add(current_object, it->second, Severity::Warning, true);
    }
}

CapyPDF_ImageId Document::add_picture(capypdf::RasterImage image, capypdf::ImagePdfProperties &props)
{
#ifdef PROOF_CAPYPDF_RAW_PROFILE
    struct Picture : capypdf::RasterImage {
        using capypdf::RasterImage::operator CapyPDF_RasterImage *;
    };
    Picture picture{std::move(image)};
    auto data = capypdf::proof::cmyk_picture_profile(picture, false);
    if (data.empty()) return _gen.add_image(picture, props);
    std::string profile(data);
    capypdf::proof::cmyk_picture_profile(picture, true);
    auto id = _gen.add_image(picture, props);
    remember_picture(id, profile);
    return id;
#else
    return _gen.add_image(image, props);
#endif
}

std::optional<CapyPDF_ImageId> Document::get_image(std::string const &filename, capypdf::ImagePdfProperties &props)
{
    if (auto const it = _raster_cache.find(filename); it != _raster_cache.end()) {
        return it->second;
    }
    {
        gchar *data = nullptr;
        gsize len = 0;
        if (g_file_get_contents(filename.c_str(), &data, &len, nullptr)) {
            auto tiff = add_own_pixels(std::string_view(data, len), props);
            g_free(data);
            if (tiff) {
                _raster_cache[filename] = *tiff;
                return tiff;
            }
        }
    }
    auto image = _gen.load_image(filename.c_str());
    auto raster_id = add_picture(std::move(image), props);
    _raster_cache[filename] = raster_id;
    return raster_id;
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

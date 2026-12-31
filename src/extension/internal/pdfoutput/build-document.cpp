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
#include "display/gray-profile-tiff.h"
#include "util/scope_exit.h"
#include <lcms2.h>
#endif

#include <bit>
#include <cstdio>
#include <format>
#include <glib/gstdio.h>

#include "build-drawing.h"
#include "build-page.h"
#include "build-text.h"
#include "rgb-jpeg.h"
#include "trim-marks.h"
#include "colors/cms/profile.h"
#include "display/picture-channels.h"
#include "extension/internal/picture-channel-report.h"
#include "display/psd-pixels.h"
#include "display/tiff-pixels.h"
#ifdef WITH_POPPLER
#include "extension/internal/pdfinput/placed-page.h"
#endif
#include "object/sp-anchor.h"
#include "object/even-stroke.h"
#include "object/stroke-measure.h"
#include "object/nested-root.h"
#include "object/sp-flowtext.h"
#include "object/paint-visibility.h"
#include "object/sp-image.h"
#include "object/sp-item.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/sp-shape.h"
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
    // A clone needs its own form. Screen hairlines contribute no visual
    // width to its bounds, but PDF strokes with the fallback width. Include
    // that pen even on a horizontal or vertical line with a zero-area box.
    if (auto shape = cast<SPShape>(&object); shape && shape->style->stroke_extensions.hairline &&
                                              !shape->style->stroke.isNone() && clone_hairline_width(shape)) {
        if (auto ink = shape->geometricBounds(frame)) {
            double const limit = std::max(std::sqrt(2.), double(shape->style->stroke_miterlimit.value));
            double const reach = .5 * shape->style->stroke_width.computed * limit;
            ink->expandBy(reach * std::hypot(frame[0], frame[2]), reach * std::hypot(frame[1], frame[3]));
            box.unionWith(*ink);
        }
    }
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
        if (auto letters = item->visualBounds(frame, false, false, false)) { // Their underlines too.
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
        if (auto leaf = cast<SPItem>(&child); leaf && !paint_hidden(*leaf)) {
            include_text_joins(box, *leaf, to_parent(*leaf) * frame);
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
 */
std::optional<CapyPDF_TransparencyGroupId>
Document::item_to_transparency_group(SPItem const *item, SPStyle const *context_style)
{
    if (paint_hidden(*item)) {
        return {};
    }

    // Clones share XML IDs, but have their own shadow items, inherited
    // paint and overprint decisions. Context also matters for markers.
    ItemCacheKey cache_key{item->document->serial(), item, context_style};
    auto tr = to_parent(*item);
    if (auto marker = cast<SPMarker>(item)) {
        tr = marker->c2p * tr;
    }

    // Shapes in a shared source mask may have a different pen in each use.
    bool const local_pen = instance_mask_pen(item);
    if (auto const it = _item_cache.find(cache_key); !local_pen && it != _item_cache.end()) {
        return it->second;
    }

    // Groups require pre-defined clipping regions which must not be transformed
    auto bbox = form_bounds(item);
    if (!bbox || bbox->width() == 0 || bbox->height() == 0) {
        return {};
    }

    // Remember all anchors for later post-processing
    if (auto anchor = cast<SPAnchor>(item); anchor && _hyperlinks.value_or(true)) {
        _anchors.insert(anchor);
    }

    // Draw item on a group so a mask, blend-mode, used-by-clone or opacity can be applied to it globally.
    auto group_ctx = PdfBuilder::GroupContext(*this, *bbox, false, is_isolated(item));
    group_ctx.set_matrix(tr);
    group_ctx.paint_item(item, Geom::identity(), context_style);

    // We save the group_ctx id so it can be painted in any other contexts (symbols, clones, markers, etc)
    auto const item_id = _gen.add_transparency_group(group_ctx._ctx);
    if (!local_pen) _item_cache[cache_key] = item_id;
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
    // An even pen in it depends on the whole frame of the object that shows it.
    auto const pen = pen_space(to_page(masked));
    auto cache_key = std::make_tuple(mask->document->serial(), mask,
        std::array{transform[0], transform[1], transform[2], transform[3], transform[4], transform[5],
                   pen[0], pen[1], pen[2], pen[3]});

    bool const local_pen = clone_mask_pen(masked).has_value();
    if (auto const it = _mask_cache.find(cache_key); !local_pen && it != _mask_cache.end()) {
        return it->second;
    }

    MaskOwner const owner(masked);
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
            group_ctx.paint_grouped(*child_item);
        }
    }

    auto const item_id = _gen.add_transparency_group(group_ctx._ctx);
    if (!local_pen) _mask_cache[cache_key] = item_id;
    return item_id;
}

Geom::Rect Document::page_bleed(SPPage const &page) const
{
    return PageBleed::bounds(page, _bleed_override);
}

// Keep the page boxes, painted content and both ends of a link in the
// same frame, including when adjacent pages have different bleed amounts.
Geom::Rect Document::page_media(SPPage const &page) const
{
    auto const bleed = page_bleed(page);
    return _printer_marks ? TrimMarks::sheet(page.getDocumentRect(), bleed, *_printer_marks) : bleed;
}

// CapyPDF expects an ASCII URI. Only explicit web, mail and telephone
// targets become interactive external actions. Never resolve a local path.
static std::string external_hyperlink(char const *link)
{
    auto const scheme = g_uri_peek_scheme(link);
    if (!scheme || std::string_view(link).find_first_of("\r\n\t") != std::string_view::npos) return {};
    bool const web = !g_ascii_strcasecmp(scheme, "https") || !g_ascii_strcasecmp(scheme, "http");
    if (!web && g_ascii_strcasecmp(scheme, "mailto") && g_ascii_strcasecmp(scheme, "tel")) return {};
    auto escaped = g_uri_escape_string(link, G_URI_RESERVED_CHARS_GENERIC_DELIMITERS
                                             G_URI_RESERVED_CHARS_SUBCOMPONENT_DELIMITERS "%", false);
    auto const uri = g_uri_parse(escaped, G_URI_FLAGS_ENCODED, nullptr);
    auto const address = uri ? (web ? g_uri_get_host(uri) : g_uri_get_path(uri)) : nullptr;
    bool const valid = address && *address;
    std::string result = valid ? escaped : "";
    if (uri) g_uri_unref(uri);
    g_free(escaped);
    return result;
}

/// Load the visible anchors on this page in the same frame as its artwork.
std::vector<CapyPDF_AnnotationId> Document::get_anchors_for_page(SPPage const *page)
{
    auto page_tr = PageContext::page_transform(page_media(*page));
    std::vector<CapyPDF_AnnotationId> result;
    bool const active = _hyperlinks.value_or(false);
    for (auto a : _anchors) {
        auto bbox = a->visualBounds(a->i2doc_affine() * page_tr, true, false, true);
        auto const href = a->href;
        if (!bbox || !href || !*href) continue;
        // A printable link may lie wholly outside trim but inside the
        // bleed. Keep the hidden Illustrator anchors on their old rule.
        if (!active && !page->itemOnPage(a)) continue;
        if (active) {
            bbox.intersectWith(page_bleed(*page) * page_tr);
            if (!bbox || bbox->hasZeroArea(0)) continue;
        }

        auto annot = capypdf::Annotation();
        if (active) {
            annot.set_rectangle(bbox->left(), bbox->top(), bbox->right(), bbox->bottom());
        } else {
            annot.set_rectangle(bbox->left(), bbox->bottom(), bbox->right(), bbox->top());
        }
        annot.set_flags(active ? CAPY_ANNOTATION_FLAG_NONE : CAPY_ANNOTATION_FLAG_HIDDEN);

        if (active && *href != '#') {
            auto const uri = external_hyperlink(href);
            if (uri.empty()) {
                report.add(get_id(a), _("Unsupported hyperlink omitted from the PDF."), Severity::Warning, true);
                continue;
            }
            annot.set_uri(uri);
        } else if (a->local_link || active) {
            auto const missing = [&] {
                if (active) {
                    report.add(get_id(a), _("Missing hyperlink destination omitted from the PDF."), Severity::Warning, true);
                }
            };
            auto obj = a->local_link ? a->local_link->getObject() : nullptr;
            auto dest = capypdf::Destination();
            if (auto target_page = cast<SPPage>(obj)) {
                dest.set_page_fit(target_page->getPageIndex());
                annot.set_destination(dest);
            } else if (auto item = cast<SPItem>(obj)) {
                auto const &pages = item->document->getPageManager();
                SPPage *target_page = nullptr;
                Geom::OptRect item_box;
                if (!active) {
                    // Keep hidden Illustrator destinations on their original rule.
                    target_page = pages.getPageFor(item, false);
                    if (target_page) {
                        auto const target_tr = PageContext::page_transform(page_media(*target_page));
                        item_box = item->visualBounds(item->i2doc_affine() * target_tr);
                    }
                } else if (auto const visible = item->visualBounds(item->i2doc_affine())) {
                    // Keep the first visible bleed as a fallback. Touching a trim
                    // edge cannot take priority over artwork inside another trim.
                    for (auto candidate : pages.getPages()) {
                        auto const part = *visible & page_bleed(*candidate);
                        if (!part || part->hasZeroArea(0)) continue;
                        auto const inside = *part & candidate->getDocumentRect();
                        bool const in_trim = inside && !inside->hasZeroArea(0);
                        if (!target_page || in_trim) {
                            target_page = candidate;
                            // Aim at the printed part, even if the object extends into the marks.
                            item_box = *part * PageContext::page_transform(page_media(*candidate));
                        }
                        if (in_trim) break;
                    }
                }
                if (!target_page || !item_box) {
                    missing();
                    continue;
                }
                dest.set_page_xyz(target_page->getPageIndex(), {}, item_box->bottom(), {});
                annot.set_destination(dest);
            } else if (active) {
                missing();
                continue;
            } else {
                annot.set_uri(std::string(href));
            }
        } else {
            annot.set_uri(std::string(href));
        }
        result.push_back(_gen.add_annotation(annot));
    }
    return result;
}

// Called only after RetainedSamples::read has verified the current display
// bytes and dimensions. CalGray has a preview marker too, but no ICC bytes.
bool Document::include_gray_icc(SPImage const &image, RasterPixels const &pixels)
{
#ifdef PROOF_CAPYPDF_RAW_PROFILE
    auto const &bytes = pixels.profile;
    if (!_gray_icc_source || image.document != _gray_icc_source || pixels.model != RasterPixels::Model::Gray ||
        (pixels.bits != 8 && pixels.bits != 16) || pixels.left_out || pixels.premultiplied ||
        bytes.size() < 132 || bytes.size() % 4 || bytes.size() > MAX_GRAY_PROFILE_BYTES ||
        bytes.size() > _remaining_gray_icc_bytes || !RetainedSamples::calibrated_gray(*image.getRepr())) return false;

    // Restrict this choice to ordinary page artwork. A pattern or marker
    // can also be used in a luminosity mask, with its own colour rules.
    for (SPObject const *node = &image; node != image.document->getRoot(); node = node->parent) {
        if (!node || !is<SPItem>(node) || is<SPMarker>(node)) return false;
    }

    // The retained TIFF may have been edited separately. Require an exact
    // ICC length and a usable gray input transform without altering samples.
    std::uint32_t declared = 0;
    for (unsigned char b : std::string_view(bytes).substr(0, 4)) declared = (declared << 8) | b;
    if (declared != bytes.size() || bytes.compare(16, 4, "GRAY") || bytes.compare(36, 4, "acsp")) return false;
    auto const profile = cmsOpenProfileFromMem(bytes.data(), declared);
    if (!profile) return false;
    auto close = scope_exit([&] { cmsCloseProfile(profile); });
    auto const kind = cmsGetDeviceClass(profile);
    if (cmsGetColorSpace(profile) != cmsSigGrayData ||
        (kind != cmsSigInputClass && kind != cmsSigDisplayClass && kind != cmsSigOutputClass)) return false;
    auto const srgb = cmsCreate_sRGBProfile();
    if (!srgb) return false;
    auto const transform = cmsCreateTransform(profile, pixels.bits == 16 ? TYPE_GRAY_16 : TYPE_GRAY_8,
                                               srgb, TYPE_RGB_8, INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOOPTIMIZE);
    cmsCloseProfile(srgb);
    if (!transform) return false;
    cmsDeleteTransform(transform);
    _remaining_gray_icc_bytes -= bytes.size();
    return true;
#else
    return false;
#endif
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
    if (is_bigtiff(data)) throw std::runtime_error(_("BigTIFF pictures are unsupported."));
    if (looks_like_psd(data)) {
        tiff = read_psd(data);
    } else if (looks_like_tiff(data)) {
        bool separate = false;
        tiff = read_tiff(data, nullptr, &separate);
        if (!tiff) {
            // Never let a second decoder guess that the last ink is opacity.
            auto const channels = tiff_channels(data);
            if (channels == PictureChannels::OtherInks) {
                throw std::runtime_error(other_inks_message());
            }
            if (channels == PictureChannels::Extra) throw std::runtime_error(extra_channels_message());
            if (separate) throw std::runtime_error(_("Unsupported or incomplete separate-plane TIFF."));
        }
        // CapyPDF's TIFF reader rejects depths other than eight bits. Use
        // the same full-depth path as RGBA for upright, three-channel RGB16.
        // It also assumes interleaved samples even for RGB8.
        // Rotated images need a pixel transform and extra samples need a policy.
        if (!samples && tiff && tiff->model == RasterPixels::Model::RGB && tiff->alpha.empty()) {
            if (tiff->left_out && tiff->bits != 8) throw std::runtime_error(extra_channels_message());
            if (!separate && tiff->bits != 16 && !tiff->left_out) return {};
            std::uint16_t orientation = 0;
            tiff_embedded_profile(data, &orientation);
            if (orientation != 1) {
                if (tiff->left_out) throw std::runtime_error(extra_channels_message());
                return {};
            }
        }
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
    if (tiff->left_out) _pictures_with_extra_channels.insert(id.id);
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
    auto const page = placed_page_geometry(filename, &why, index);
    if (!page) {
        if (index != 1 && _placed_error.empty()) _placed_error = "a selected placed page can't go into the PDF: " + why;
        g_warning("A placed page can't go into the PDF: %s (%s)", why.c_str(), filename.c_str());
        return placed;
    }
    std::string marker;
    auto const box = page->display_box();
    placed = std::pair(stand_in(box, marker), box);
    _placed.push_back({filename, marker, index, *page});
#endif
    return placed;
}

CapyPDF_TransparencyGroupId Document::stand_in(Geom::Rect const &box, std::string &marker)
{
    // Give the temporary Form a unique marked-content tag. A rectangle
    // used to identify it by the exact spelling of its four coordinates.
    auto const tag = "PROOFStandIn" + std::to_string(_placed.size() + _ink_pictures.size() + 1);
    marker = "/" + tag;
    GroupContext form(*this, box, false, false);
    if (auto ec = capy_dc_cmd_BMC(form._ctx, tag.c_str())) {
        throw capypdf::PdfException(capy_error_message(ec));
    }
    form._ctx.cmd_EMC();
    return _gen.add_transparency_group(form._ctx);
}

std::optional<CapyPDF_TransparencyGroupId> Document::ink_picture(RetainedSamples::Checked const &kept,
                                                                 std::optional<bool> interpolate, SPDocument *document)
{
#ifdef WITH_POPPLER
    if (!kept.ink || !kept.can_take_ink() || !ink_plate(*kept.ink, document)) return {};
    auto const key = std::format("{} {} {} {}", RetainedSamples::fingerprint(kept.tiff), kept.ink->tint,
                                 interpolate ? int(*interpolate) : 2, kept.ink->name);
    if (auto const known = _ink_picture_cache.find(key); known != _ink_picture_cache.end()) return known->second;
    InkPicture picture;
    picture.ink = kept.ink->name;
    picture.tint = kept.ink->tint;
    picture.width = kept.pixels->width;
    picture.height = kept.pixels->height;
    picture.bits = kept.pixels->bits;
    picture.interpolate = interpolate;
    auto pack = [&](std::vector<std::uint8_t> const &samples, bool colour) {
        if (!colour && picture.bits == 8) return packed_samples(samples, picture.width, picture.height);
        auto bytes = samples;
        // Complement only the greys. Coverage remains straight even at zero opacity.
        if (colour) {
            for (auto &byte : bytes) byte = std::uint8_t(255 - byte);
        }
        // RasterPixels words are native-endian. PDF words are big-endian in both planes.
        if (picture.bits == 16 && std::endian::native == std::endian::little) {
            for (std::size_t i = 1; i < bytes.size(); i += 2) std::swap(bytes[i - 1], bytes[i]);
        }
        return packed_samples(bytes, picture.width, picture.height, picture.bits);
    };
    picture.samples = pack(kept.pixels->colour, true);
    if (!kept.pixels->alpha.empty()) picture.alpha = pack(kept.pixels->alpha, false);
    if (picture.samples.empty() || (picture.alpha.empty() && !kept.pixels->alpha.empty())) return {};
    auto const group = stand_in(Geom::Rect(0, 0, 1, 1), picture.marker);
    _ink_pictures.push_back(std::move(picture));
    return _ink_picture_cache[key] = group;
#else
    return {};
#endif
}

void Document::write(bool compress_content)
{
    if (!_placed_error.empty()) throw PlacedPagesFailed(_placed_error, false);
    std::string error;
    if (_pdf17 && !placed_pages_pdf17_compatible(_placed, error)) {
        throw PlacedPagesFailed(error, false);
    }
    _gen.write();
    bool conditional_layers = false;
    PlacedPageOptions const placement{.pdf17 = _pdf17, .compress_content = compress_content, .layer_switches = _layers};
    if (!splice_placed_pages(_filename, _placed, _ink_pictures, placement, error, conditional_layers)) {
        throw PlacedPagesFailed(error);
    }
    if (conditional_layers) {
        report.add("(document)", _("A linked PDF retains layers that can be hidden on screen or in print. "
                                   "Remove sensitive artwork from the source before sharing."), Severity::Warning);
    }
    if (!_thumbnails) return;
    try {
        if (export_test_failure("thumbnails", "(document)")) throw std::runtime_error("injected thumbnail failure");
        // A test lowers the limit, since reaching the real one takes more than a thousand pages.
        auto const limit = export_test_failure("thumbnail-limit", "(document)") ? std::size_t(256) : THUMBNAILS_LIMIT;
        if (embed_thumbnails(_filename, error, limit)) return;
    } catch (std::exception const &ex) {
        error = ex.what();
    }
    throw ThumbnailsFailed(error);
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
    // Only verified colour and the explicitly marked alpha were printed.
    // An incomplete page cannot replace a good editable Illustrator file.
    if (_pictures_with_extra_channels.contains(image.id)) report.error(current_object, extra_channels_message());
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

std::optional<CapyPDF_ImageId> Document::try_process_png(std::string_view data, capypdf::ImagePdfProperties &props,
                                                       RgbDownsample const &plan, bool gray)
{
#ifdef PROOF_CAPYPDF_RAW_PROFILE
    bool const mono = _mono_png && gray && plain_mono_png(data, plan);
    if (!mono && !(gray ? plain_gray_png(data, plan) : plain_rgb_png(data, plan))) return {};
    auto const pixels = std::size_t(plan.source_width) * plan.source_height;
    if (pixels > _remaining_source_pixels) {
        report.add(current_object, _("The picture was left unchanged because the PDF picture processing limit was reached."),
                   Severity::Warning, true);
        return {};
    }
    // Check both the file and CapyPDF's decoded representation. In particular
    // a canvas preview cannot stand in for the original colour samples.
    struct Picture : capypdf::RasterImage {
        using capypdf::RasterImage::operator CapyPDF_RasterImage *;
    };
    bool const resize = plan.width != plan.source_width || plan.height != plan.source_height;
    std::optional<std::vector<std::uint8_t>> processed;
    {
        Picture image{_gen.load_image_from_memory(data.data(), data.size())};
        auto raw = capypdf::proof::png8_samples(image, plan.source_width, plan.source_height, gray);
        if (raw.empty()) return {};
        _remaining_source_pixels -= pixels;
        std::span samples{reinterpret_cast<std::uint8_t const *>(raw.data()), raw.size()};
        if (mono) {
            processed = pack_mono_png(samples, plan);
            if (!processed) return {};
        } else if (resize) {
            processed = gray ? downsample_gray8(samples, plan) : downsample_rgb8(samples, plan);
            if (!processed) return {};
            samples = *processed;
        }
        if (auto quality = (gray ? _gray : _rgb).jpeg_quality; !mono && quality) {
            auto jpeg = gray ? encode_gray_jpeg(samples, plan.width, plan.height, quality)
                             : encode_rgb_jpeg(samples, plan.width, plan.height, quality);
            if (jpeg) {
                auto photo = _gen.load_image_from_memory(reinterpret_cast<char const *>(jpeg->data()), jpeg->size());
                return _gen.add_image(photo, props);
            }
            report.add(current_object, _("JPEG encoding failed. The picture will use lossless compression."),
                       Severity::Warning, true);
        }
        if (!processed) return _gen.add_image(image, props);
    }
    capypdf::RasterImageBuilder builder;
    builder.set_size(plan.width, plan.height);
    builder.set_colorspace(gray ? CAPY_IMAGE_CS_GRAY : CAPY_IMAGE_CS_RGB);
    builder.set_pixel_depth(mono ? 1 : 8);
    builder.set_pixel_data(reinterpret_cast<char const *>(processed->data()), processed->size());
    auto image = builder.build();
    return _gen.add_image(image, props);
#else
    return {};
#endif
}

std::optional<CapyPDF_ImageId> Document::get_image(std::string const &filename, CapyPDF_Image_Interpolation interpolation,
                                                   PngPlans const &plans)
{
    // Remember the file's colour type alongside its images so only the applicable
    // target size affects reuse. An excluded placement always selects the original.
    auto &link = _raster_cache[filename];
    RasterKey key{interpolation, plans.select(link.gray, link.mono)};
    if (auto const it = link.images.find(key); it != link.images.end()) {
        return it->second;
    }
    capypdf::ImagePdfProperties props;
    props.set_interpolate(interpolation);
    RasterKey const full{interpolation, std::nullopt};
    {
        gchar *data = nullptr;
        gsize len = 0;
        if (g_file_get_contents(filename.c_str(), &data, &len, nullptr)) {
            std::unique_ptr<gchar, decltype(&g_free)> const contents(data, g_free);
            std::string_view const bytes(data, len);
            auto const gray = gray_png_header(bytes);
            auto const mono = _mono_png && mono_png_header(bytes);
            if (!link.images.empty() && (gray != link.gray || mono != link.mono)) {
                throw std::runtime_error(_("The linked picture changed during export. Reload it and export again."));
            }
            link.gray = gray;
            link.mono = mono;
            key.second = plans.select(link.gray, link.mono);
            if (key.second) {
                if (auto processed = try_process_png(bytes, props, *key.second, link.gray)) {
                    link.images.emplace(key, *processed);
                    return processed;
                }
                // Excluded pictures share the ordinary full-size XObject.
                if (auto it = link.images.find(full); it != link.images.end()) {
                    link.images.emplace(key, it->second);
                    return it->second;
                }
            }
            if (auto id = add_own_pixels(bytes, props)) {
                link.images.emplace(full, *id);
                if (key.second) link.images.emplace(key, *id);
                return id;
            }
        }
    }
    auto image = _gen.load_image(filename.c_str());
    auto raster_id = add_picture(std::move(image), props);
    link.images.emplace(full, raster_id);
    if (key.second) link.images.emplace(key, raster_id);
    return raster_id;
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Native PDF import using libpoppler.
 *
 * Authors:
 *   miklos erdelyi
 *   Jon A. Cruz <jon@joncruz.org>
 *   Tavmjong Bah
 *
 * Copyright (C) 2007 Authors
 *               2024 Tavmjong Bah
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 *
 */

#include "svg-builder.h"

#ifdef HAVE_CONFIG_H
# include "config.h"  // only include where actually required!
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <glibmm/i18n.h>

#include <Dict.h>
#include <Function.h>
#include <GfxFont.h>
#include <GfxState.h>
#include <Page.h>
#include <Stream.h>
#include <goo/gmem.h>

#ifdef _WIN32
#undef near
#undef DOUBLE_CLICK
#endif

#include "document.h"
#include "pdf-parser.h"
#include "pdf-utils.h"
#include <png.h>
#include "poppler-cairo-font-engine.h"
#include "printed-spot-plane.h"
#include "rdf.h"

#include "colors/cms/profile.h"
#include "colors/document-cms.h"
#include "colors/manager.h"
#include "colors/spaces/cms.h"
#include "colors/spaces/lab.h"
#include "spot-ink.h"
#include "display/cairo-utils.h"
#include "display/gray-icc-binding.h"
#include "display/gray-profile-tiff.h"
#include "display/nr-filter-utils.h"
#include "display/retained-samples.h"
#include "display/tiff-pixels.h"
#include "object/color-profile.h"
#include "object/gradient-perceptual.h"
#include "object/sp-defs.h"
#include "object/sp-namedview.h"
#include "object/sp-text.h"
#include "path/path-outline.h"
#include "svg/css-ostringstream.h"
#include "svg/path-string.h"
#include "svg/svg.h"
#include "util/scope_exit.h"
#include "util/units.h"
#include "util/uri.h"
#include "xml/document.h"
#include "xml/node.h"
#include "xml/repr.h"
#include "xml/sp-css-attr.h"
#include "helper/geom.h"
#include "util-string/string-convert.h"

namespace Inkscape {
namespace Extension {
namespace Internal {

//#define IFTRACE(_code)  _code
#define IFTRACE(_code)

#define TRACE(_args) IFTRACE(g_print _args)


static Colors::RenderingIntent _getIntent(GfxState *state)
{
    if (auto c = state->getRenderingIntent()) {
        auto intent = std::string(c);
        if (intent == "AbsoluteColorimetric") {
            return Colors::RenderingIntent::ABSOLUTE_COLORIMETRIC;
        } else if(intent == "RelativeColorimetric") {
            return Colors::RenderingIntent::RELATIVE_COLORIMETRIC;
        } else if(intent == "Saturation") {
            return Colors::RenderingIntent::SATURATION;
        } else if(intent == "Perceptual") {
            return Colors::RenderingIntent::PERCEPTUAL;
        }
    }
    return Colors::RenderingIntent::RELATIVE_COLORIMETRIC;
}

/**
 * \class SvgBuilder
 *
 */

SvgBuilder::SvgBuilder(SPDocument *document, gchar *docname, XRef *xref)
{
    _is_top_level = true;
    _doc = document;
    _docname = docname;
    _xref = xref;
    _gray_profile_budget = std::make_shared<std::size_t>(16 * 1024 * 1024);
    _xml_doc = _doc->getReprDoc();
    _container = _root = _doc->getReprRoot();
    _init();
}

SvgBuilder::SvgBuilder(SvgBuilder *parent, Inkscape::XML::Node *root) {
    _is_top_level = false;
    _doc = parent->_doc;
    _docname = parent->_docname;
    _xref = parent->_xref;
    _xml_doc = parent->_xml_doc;
    _icc_profile = parent->_icc_profile;
    _gray_profile_budget = parent->_gray_profile_budget;
    // Keep the existing tile conversion for pictures, ICC colours and
    // shadings. The parent's mask stack is not visible in this sub-parser.
    _keep_pattern_inks = (!parent->_convert_colors || parent->_keep_pattern_inks) && !parent->_insideSoftMask();
    _container = this->_root = root;
    _init();
}

SvgBuilder::~SvgBuilder()
{
    if (_clip_history) {
        delete _clip_history;
        _clip_history = nullptr;
    }
}

void SvgBuilder::_init() {
    _clip_history = new ClipHistoryEntry();
    _css_font = nullptr;
    _in_text_object = false;
    _invalidated_style = true;
    _width = 0;
    _height = 0;

    _node_stack.push_back(_container);
}

/**
 * We're creating a multi-page document, push page number.
 */
void SvgBuilder::pushPage(const std::string &label)
{
    _graphics = {};
    _page_has_paint = false;
    _clip_history->clear(); // A user-selected box clips only its own page.
    _last_path.reset();
    // Move page over by the last page width
    if (_page_offset && this->_width) {
        int gap = 20;
        _page_left += this->_width + gap;
        // TODO: A more interesting page layout could be implemented here.
    }
    _page_num += 1;
    _page_offset = true;

    if (_page) {
        Inkscape::GC::release(_page);
    }

    if (_as_pages) {
        _page = _xml_doc->createElement("svg:view");

        if (!label.empty()) {
            _page->setAttribute("inkscape:label", validateString(label));
        }
        _doc->getDefs()->getRepr()->appendChild(_page);
    }

    // No OptionalContentGroups means no layers, so make a default layer for this page.
    if (_ocgs.empty()) {
        // Reset to root
        while (_container != _root) {
            _popGroup();
        }
        _pushGroup();
        setAsLayer(label.c_str(), true);
    }
}

void SvgBuilder::setDocumentSize(double width, double height) {
    this->_width = width;
    this->_height = height;

    // Build the document size to include all page widths together.
    if (!_as_pages) {
        width += _page_left;
    }
    if (_page_num < 2 || !_as_pages) {
        _root->setAttributeSvgDouble("width", width);
        _root->setAttributeSvgDouble("height", height);
    }
    if (_page) {
        auto rect = Geom::Rect::from_xywh(_page_left, _page_top, _width, _height);
        _page->setAttributeRect("viewBox", rect);
    }
}

/**
 * Clip to the chosen box after setPageBoxes().
 */
void SvgBuilder::cropPage(const Geom::Rect &bbox)
{   
    if (_container == _root) {
        // We're not going to crop when there's PDF Layers
        return;
    }
    // _checkClip applies the page placement to clip history. Only the
    // SVG layer itself needs its clip in document coordinates here.
    _clip_history->setClip(Geom::PathVector(Geom::Path(bbox)), FillRule::fill_nonZero);
    auto clip_path = _createClip(sp_svg_write_path(Geom::Path(bbox * _page_affine)), false);
    gchar *urltext = g_strdup_printf("url(#%s)", clip_path->attribute("id"));
    _container->setAttribute("clip-path", urltext);
    g_free(urltext);
}

/**
 * Place the transformed TrimBox at this page's origin in the SVG document.
 */
void SvgBuilder::setPageBoxes(const Geom::Rect &page, const Geom::Rect &margins, const Geom::Rect &bleed)
{
    _page_affine = Geom::Translate(_page_left - page.left(), _page_top - page.top());
    setDocumentSize(page.width(), page.height());
    if (_as_pages && page != margins) {
        if (!_page) {
            g_warning("Can not store PDF margins in bare document.");
            return;
        }
        // Calculate the margins from the pdf art box.
        Inkscape::CSSOStringStream val;
        val << margins.top() - page.top() << " "
            << page.right() - margins.right() << " "
            << page.bottom() - margins.bottom() << " "
            << margins.left() - page.left();
        _page->setAttribute("inkscape:margin", val.str());
    }
    if (_as_pages && page != bleed) {
        if (!_page) {
            g_warning("Can not store PDF bleed in bare document.");
            return;
        }
        Inkscape::CSSOStringStream val;
        val << page.top() - bleed.top() << " "
            << bleed.right() - page.right() << " "
            << bleed.bottom() - page.bottom() << " "
            << page.left() - bleed.left();
        _page->setAttribute("inkscape:bleed", val.str());
    }
}

void SvgBuilder::setMetadata(char const *name, const std::string &content)
{
    if (name && !content.empty()) {
        rdf_set_work_entity(_doc, rdf_find_entity(name), validateString(content).c_str());
    }
}

/**
 * \brief Sets groupmode of the current container to 'layer' and sets its label if given
 */
void SvgBuilder::setAsLayer(const char *layer_name, bool visible)
{
    _container->setAttribute("inkscape:groupmode", "layer");
    if (layer_name) {
        _container->setAttribute("inkscape:label", validateString(layer_name));
    }
    if (!visible) {
        SPCSSAttr *css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, "display", "none");
        sp_repr_css_change(_container, css, "style");
    }
}

/**
 * \brief Apply the caller's group state and report whether layer import pushed a wrapper.
 */
bool SvgBuilder::setGroupCompositing(GfxState *state, bool simple_group, bool page_form)
{
    auto const opacity = state->getFillOpacity();
    bool const isolated = simple_group && _mask_groups.empty() && _group_alpha == 1;
    bool const blend = isolated && state->getBlendMode() != gfxBlendNormal;
    // The first page Form can wrap the entire drawing. With no prior
    // paint to blend with, isolating it again would block overprint on
    // re-export and prevent reuse of the page's optional content groups.
    bool const first_page_paint = page_form && !_page_has_paint;
    if (opacity == 1 && !blend && (!isolated || first_page_paint)) return false;

    bool const layer_group = _group_by == GroupBy::BY_OCGS;
    if (layer_group) {
        if (!isolated) {
            _group_alpha = CLAMP(opacity, 0.0, 1.0);
            return false;
        }
        // Keep the whole Form together when ordinary Forms flatten into
        // layers. Apply /BM and /ca once, after overlapping paints combine.
        _layer_form_groups.push_back(_pushGroup());
    }
    if (opacity != 1) _container->setAttributeSvgDouble("opacity", CLAMP(opacity, 0.0, 1.0));
    if (blend) _setBlendMode(_container, state);
    // Opacity and a non-Normal blend already isolate the SVG group. With
    // neither, /I still keeps a child's blend away from the page backdrop.
    else if (isolated && opacity == 1) _container->setAttribute("style", "isolation:isolate");
    return layer_group;
}

void SvgBuilder::saveState(GfxState *state)
{
    _clip_history = _clip_history->save();
    _saved_graphics.push_back(_graphics);
}

void SvgBuilder::restoreState(GfxState *state) {
    auto close_masks = [&](std::size_t outer) {
        while (_mask_groups.size() > outer && _mask_groups.back().state == state) {
            popGroup(state);
            _mask_groups.pop_back();
        }
    };
    // Each extra clip has its own history entry and SVG group. Close
    // those in reverse order, leaving the parent clip active for later
    // siblings such as the stroke around a clipped gradient.
    while (!_clip_groups.empty() && _clip_groups.back().depth == _saved_graphics.size()) {
        close_masks(_clip_groups.back().masks);
        _clip_history = _clip_history->restore();
        popGroup(nullptr);
        _clip_groups.pop_back();
    }
    // A plain q/Q leaves the clip alone. A clip installed inside q must
    // never be carried onto the next sibling by a path merge.
    if (!_clip_history->isCopied()) {
        _last_path.reset();
    }
    _clip_history = _clip_history->restore();
    if (!_saved_graphics.empty()) {
        _graphics = _saved_graphics.back();
        _saved_graphics.pop_back();
    }
    close_masks(0);
}

Inkscape::XML::Node *SvgBuilder::_pushContainer(const char *name)
{
    return _pushContainer(_xml_doc->createElement(name));
}

Inkscape::XML::Node *SvgBuilder::_pushContainer(Inkscape::XML::Node *node)
{
    _last_path.reset();
    _node_stack.push_back(node);
    _container = node;
    return node;
}

Inkscape::XML::Node *SvgBuilder::_popContainer()
{
    _last_path.reset();
    Inkscape::XML::Node *node = nullptr;
    if ( _node_stack.size() > 1 ) {
        node = _node_stack.back();
        _node_stack.pop_back();
        _container = _node_stack.back();    // Re-set container
    } else {
        TRACE(("_popContainer() called when stack is empty\n"));
        node = _root;
    }
    return node;
}

/**
 * Create an svg element and append it to the current container object.
 */
Inkscape::XML::Node *SvgBuilder::_addToContainer(const char *name)
{
    Inkscape::XML::Node *node = _xml_doc->createElement(name);
    _addToContainer(node);
    return node;
}

/**
 * Append the given xml element to the current container object, clipping and masking as needed.
 *
 * if release is true (default), the XML node will be GC released too.
 */
void SvgBuilder::_addToContainer(Inkscape::XML::Node *node, bool release)
{
    _last_path.reset();
    // Paths, pictures and text (including outlines) attach here, also in
    // layers. Empty groups and clip or mask definitions do not paint.
    if (!_page_has_paint && !_clip_text_group && !_insideSoftMask() && g_strcmp0(node->name(), "svg:g") != 0) {
        _page_has_paint = true;
    }
    if (!node->parent()) {
        _container->appendChild(node);
    }
    if (release) {
        Inkscape::GC::release(node);
    }
    if (_group_alpha < 1) {
        _alpha_objs.push_back(node);
    }
}

void SvgBuilder::_setClipPath(Inkscape::XML::Node *node)
{
    if (_clip_history->hasClipPath() || _clip_text) {
        if (auto clip_path = _getClip(node)) {
            gchar *urltext = g_strdup_printf("url(#%s)", clip_path->attribute("id"));
            node->setAttribute("clip-path", urltext);
            g_free(urltext);
        }
    }
}

Inkscape::XML::Node *SvgBuilder::_pushGroup()
{
    Inkscape::XML::Node *saved_container = _container;
    Inkscape::XML::Node *node = _pushContainer("svg:g");
    saved_container->appendChild(node);
    Inkscape::GC::release(node);
    return _container;
}

Inkscape::XML::Node *SvgBuilder::_popGroup()
{
    if (_container != _root) { // Pop if the current container isn't root
        _popContainer();
    }
    return _container;
}

void SvgBuilder::setGroupBy(const std::string &group_by) {
    if (group_by == "by-xobject") {
        _group_by = GroupBy::BY_XOBJECT;
    } else if (group_by == "by-layer") {
        _group_by = GroupBy::BY_OCGS;
    } else {
        g_warning("Unknown group mode %s selected, falling back to XObjects\n", group_by.c_str());
        _group_by = GroupBy::BY_XOBJECT;
    }
}

// for poppler < 26.06.0
std::string SvgBuilder::convertGfxColor(const GfxColor *color, GfxColorSpace *space, Colors::RenderingIntent intent,
                                        PaintUse use) {
    if (!color) {
        return "";
    }
    return convertGfxColor(*color, space, intent, use);
}

std::string SvgBuilder::convertGfxColor(const GfxColor &color, GfxColorSpace *space, Colors::RenderingIntent intent,
                                        PaintUse use)
{
    using Colors::Space::Type;
    // In a soft mask DeviceGray is coverage, not a print ink. Turning 50% mask
    // grey into 50K applies the working CMYK profile and changes the opacity.
    if (space->getMode() == csDeviceGray && _insideSoftMask()) {
        double const value = colToDbl(color.c[0]);
        return Colors::Color(Type::RGB, {value, value, value}).toString();
    }
    auto icc_space = _icc_profile ? _icc_profile->getColorSpace() : cmsSigXYZData;
    auto &cm = Colors::Manager::get();

    // Each space can either be an icc profile applies to the whole PDF or
    // if there's no icc profile, we use the inkscape CSS color spaces.
    // Which might not always be correct for the PDFs color models.
    auto get_space = [this, intent, icc_space, &cm](int cmsSig, Type type) {
        return icc_space == cmsSig ? _getColorSpace(_icc_profile, intent) : cm.find(type);
    };

    // A direct Separation operand can link to a shared document swatch.
    // Exclude sampled shading colours and the contents of a tile's own mask.
    bool const tile_ink = _keep_pattern_inks && space->getMode() == csSeparation && use != PaintUse::Alternate &&
                          (use == PaintUse::Fill ? _graphics.fill_tint : _graphics.stroke_tint) && !_insideSoftMask();
    if (!_convert_colors || tile_ink) {
        switch (space->getMode()) {
            case csDeviceGray:
            case csCalGray:
                GfxGray gray;
                space->_POPPLER_GET_GRAY(color, &gray);
                if (icc_space == cmsSigGrayData) {
                    return Colors::Color(_getColorSpace(_icc_profile, intent), {colToDbl(gray)}).toString();
                }
                // Gray is an internal editing space with no CSS serialization. An
                // empty paint silently drops strokes (and makes fills inherit).
                // PDF DeviceGray prints on black; preserve it as K-only CMYK.
                return Colors::Color(Type::CMYK, {0, 0, 0, 1.0 - colToDbl(gray)}).toString();
            case csDeviceRGB:
            case csCalRGB:
                GfxRGB rgb;
                space->_POPPLER_GET_RGB(color, &rgb);
                return Colors::Color(get_space(cmsSigRgbData, Type::RGB), 
                    {colToDbl(rgb.r), colToDbl(rgb.g), colToDbl(rgb.b)}).toString();
            case csDeviceN:
                g_warning("DeviceN color unsupported, falling back to CMYK");
            case csDeviceCMYK:
                GfxCMYK cmyk;
                space->_POPPLER_GET_CMYK(color, &cmyk);
                return Colors::Color(get_space(cmsSigCmykData, Type::CMYK),
                    {colToDbl(cmyk.c), colToDbl(cmyk.m), colToDbl(cmyk.y), colToDbl(cmyk.k)}).toString();
            case csLab:
                g_warning("Lab color unsupported, falling back to sRGB");
                break;
            case csSeparation:
                // PROOF: keep the named ink instead of flattening it to sRGB.
                return _convertSeparation(color, static_cast<GfxSeparationColorSpace *>(space), use);
            case csPattern:
                g_warning("Pattern color unsupported, falling back to sRGB");
                break;
            case csIndexed:
                g_warning("Indexed color unsupported, falling back to sRGB");
                break;
            case csICCBased:
#if POPPLER_CHECK_VERSION(0, 90, 0)
                if (auto gfx_space = dynamic_cast<GfxICCBasedColorSpace *>(space)) {
                    if (auto profile = _objectProfile(*gfx_space)) {
                        if (auto space = _getColorSpace(profile, intent)) {
                            // Then the rest of the components after sRGB backup (see above)
                            std::vector<double> comps;
                            for (int i = 0; i < gfx_space->getNComps(); ++i) {
                                comps.emplace_back(colToDbl((color).c[i]));
                            }
                            return Colors::Color(std::move(space), std::move(comps)).toString();
                        }
                    }
                }
#else
                g_warning("ICC profile ignored; libpoppler >= 0.90.0 required.");
#endif
                break;
        }
    }
    // sRGB is the default and poppler will generate one for us
    GfxRGB rgb;
    space->_POPPLER_GET_RGB(color, &rgb);
    return Colors::Color(cm.find(Colors::Space::Type::RGB),
         {colToDbl(rgb.r), colToDbl(rgb.g), colToDbl(rgb.b)}).toString();
}

/**
 * PROOF: convert a Separation (spot ink) colour.
 *
 * The ink keeps its name, its full-strength alternate in the space the PDF used
 * (Lab for Illustrator's Pantone inks, CMYK for most others) and its tint. Fill and
 * stroke values become a link to a spot swatch; other uses get the tinted alternate.
 * Unusual alternate spaces fall back to CMYK rather than sRGB.
 */
std::string SvgBuilder::_convertSeparation(const GfxColor &color, GfxSeparationColorSpace *space, PaintUse use)
{
    bool const as_paint = use != PaintUse::Alternate;
    if (space->isNonMarking()) {
        return as_paint ? "none" : "#ffffff"; // the /None ink paints nothing
    }

    // Two different tints may have the same 16.16 GfxColor. Use only the
    // original operand of this paint. Keep the old rounding for derived colours.
    auto const &operand = use == PaintUse::Stroke ? _graphics.stroke_tint : _graphics.fill_tint;
    double const tint = as_paint && operand && dblToCol(*operand) == color.c[0]
                      ? *operand
                      : std::round(std::clamp(colToDbl(color.c[0]), 0.0, 1.0) * 1e4) / 1e4;
    auto const ink = _separationInk(space, tint);
    if (!as_paint) {
        return SpotInk::display_color(ink.alternate, tint).toString();
    }
    return "url(#" + SpotInk::ensure(_xml_doc, _doc->getDefs()->getRepr(), _doc, ink, SpotInk::TintMatch::Precise) + ")";
}

/// The ink of a Separation space, at `tint`.
SpotInk::Ink SvgBuilder::_separationInk(GfxSeparationColorSpace *space, double tint)
{
    using Colors::Space::Type;
    auto *alt = space->getAlt();
    double full[gfxColorMaxComps] = {};
    double const one = 1.0;
    space->getFunc()->transform(&one, full);

    auto mode = alt->getMode();
#if POPPLER_CHECK_VERSION(0, 90, 0)
    // Illustrator wraps every alternate in an ICCBased space: Lab profiles for Pantone books,
    // the document RGB profile for inks defined in RGB (e.g. RAL libraries). The tint function
    // still yields the library's own values, so keep them in the profile's data space rather
    // than converting to CMYK. RGB values are kept as sRGB numbers.
    if (mode == csICCBased) {
        if (auto icc = dynamic_cast<GfxICCBasedColorSpace *>(alt); icc && icc->getProfile()) {
            switch (cmsGetColorSpace(icc->getProfile().get())) {
                case cmsSigLabData:
                    mode = csLab;
                    break;
                case cmsSigCmykData:
                    mode = csDeviceCMYK;
                    break;
                case cmsSigRgbData:
                    mode = csDeviceRGB;
                    break;
                case cmsSigGrayData:
                    mode = csDeviceGray;
                    break;
                default:
                    break;
            }
        }
    }
#endif

    std::optional<Colors::Color> alternate;
    switch (mode) {
        case csDeviceCMYK:
            alternate = Colors::Color(Type::CMYK, {full[0], full[1], full[2], full[3]});
            break;
        case csLab: {
            // PDF gives actual L*a*b* values; Inkscape stores L/100 and a, b scaled from [-128, 127].
            using Lab = Colors::Space::Lab;
            auto const span = Lab::MAX_SCALE - Lab::MIN_SCALE;
            alternate = Colors::Color(Type::LAB, {full[0] / Lab::LUMA_SCALE, (full[1] - Lab::MIN_SCALE) / span,
                                                  (full[2] - Lab::MIN_SCALE) / span});
            break;
        }
        case csDeviceRGB:
        case csCalRGB:
            alternate = Colors::Color(Type::RGB, {full[0], full[1], full[2]});
            break;
        case csDeviceGray:
        case csCalGray:
            alternate = Colors::Color(Type::Gray, {full[0]});
            break;
        default:
            break;
    }
    if (!alternate) {
        // CMYK floor for ICC-based and other alternates.
        GfxColor full_color;
        full_color.c[0] = dblToCol(1.0);
        GfxCMYK cmyk;
        space->_POPPLER_GET_CMYK(full_color, &cmyk);
        alternate = Colors::Color(Type::CMYK, {colToDbl(cmyk.c), colToDbl(cmyk.m), colToDbl(cmyk.y), colToDbl(cmyk.k)});
    }

    auto const name = space->getName() ? space->getName()->toStr() : std::string("Unnamed ink");
    return {name, *alternate, tint};
}

static void svgSetTransform(Inkscape::XML::Node *node, Geom::Affine matrix) {
    if (node->attribute("clip-path")) {
        g_error("Adding transform AFTER clipping path.");
    }
    node->setAttributeOrRemoveIfEmpty("transform", sp_svg_transform_write(matrix));
}

/**
 * \brief Generates a SVG path string from poppler's data structure
 */
static gchar *svgInterpretPath(_POPPLER_CONST_83 GfxPath *path) {
    Inkscape::SVG::PathString pathString;
    for (int i = 0 ; i < path->getNumSubpaths() ; ++i ) {
        _POPPLER_CONST_83 GfxSubpath *subpath = path->getSubpath(i);
        if (subpath->getNumPoints() > 0) {
            pathString.moveTo(subpath->getX(0), subpath->getY(0));
            int j = 1;
            while (j < subpath->getNumPoints()) {
                if (subpath->getCurve(j)) {
                    pathString.curveTo(subpath->getX(j), subpath->getY(j),
                                       subpath->getX(j+1), subpath->getY(j+1),
                                       subpath->getX(j+2), subpath->getY(j+2));

                    j += 3;
                } else {
                    pathString.lineTo(subpath->getX(j), subpath->getY(j));
                    ++j;
                }
            }
            if (subpath->isClosed()) {
                pathString.closePath();
            }
        }
    }

    return g_strdup(pathString.c_str());
}

/**
 * \brief Sets stroke style from poppler's GfxState data structure
 * Uses the given SPCSSAttr for storing the style properties
 */
void SvgBuilder::_setStrokeStyle(SPCSSAttr *css, GfxState *state) {
    // Stroke color/pattern
    auto space = state->getStrokeColorSpace();
    if (space->getMode() == csPattern) {
        gchar *urltext = _createPattern(state->getStrokePattern(), state, true);
        sp_repr_css_set_property(css, "stroke", urltext);
        if (urltext) {
            g_free(urltext);
        }
    } else {
        sp_repr_css_set_property(css, "stroke", convertGfxColor(state->getStrokeColor(), space,
                                                                _getIntent(state), PaintUse::Stroke).c_str());
    }

    // Opacity
    Inkscape::CSSOStringStream os_opacity;
    os_opacity << state->getStrokeOpacity();
    sp_repr_css_set_property(css, "stroke-opacity", os_opacity.str().c_str());

    // Line width
    Inkscape::CSSOStringStream os_width;
    double lw = state->getLineWidth();
    // emit a stroke which is 1px in toplevel user units
    os_width << (lw > 0.0 ? lw : 1.0);
    sp_repr_css_set_property(css, "stroke-width", os_width.str().c_str());

    // Line cap
    switch (state->getLineCap()) {
        case 0:
            sp_repr_css_set_property(css, "stroke-linecap", "butt");
            break;
        case 1:
            sp_repr_css_set_property(css, "stroke-linecap", "round");
            break;
        case 2:
            sp_repr_css_set_property(css, "stroke-linecap", "square");
            break;
    }

    // Line join
    switch (state->getLineJoin()) {
        case 0:
            sp_repr_css_set_property(css, "stroke-linejoin", "miter");
            break;
        case 1:
            sp_repr_css_set_property(css, "stroke-linejoin", "round");
            break;
        case 2:
            sp_repr_css_set_property(css, "stroke-linejoin", "bevel");
            break;
    }

    // Miterlimit
    Inkscape::CSSOStringStream os_ml;
    os_ml << state->getMiterLimit();
    sp_repr_css_set_property(css, "stroke-miterlimit", os_ml.str().c_str());

    // Line dash
    int dash_length;
    double dash_start;
#if POPPLER_CHECK_VERSION(22, 9, 0)
    const double *dash_pattern;
    const std::vector<double> &dash = state->getLineDash(&dash_start);
    dash_pattern = dash.data();
    dash_length = dash.size();
#else
    double *dash_pattern;
    state->getLineDash(&dash_pattern, &dash_length, &dash_start);
#endif
    if ( dash_length > 0 ) {
        Inkscape::CSSOStringStream os_array;
        for ( int i = 0 ; i < dash_length ; i++ ) {
            os_array << dash_pattern[i];
            if (i < (dash_length - 1)) {
                os_array << ",";
            }
        }
        sp_repr_css_set_property(css, "stroke-dasharray", os_array.str().c_str());

        Inkscape::CSSOStringStream os_offset;
        os_offset << dash_start;
        sp_repr_css_set_property(css, "stroke-dashoffset", os_offset.str().c_str());
    } else {
        sp_repr_css_set_property(css, "stroke-dasharray", "none");
        sp_repr_css_set_property(css, "stroke-dashoffset", nullptr);
    }
}

/**
 * \brief Sets fill style from poppler's GfxState data structure
 * Uses the given SPCSSAttr for storing the style properties.
 */
void SvgBuilder::_setFillStyle(SPCSSAttr *css, GfxState *state, bool even_odd) {

    // Fill color/pattern
    auto space = state->getFillColorSpace();
    if (space->getMode() == csPattern) {
        gchar *urltext = _createPattern(state->getFillPattern(), state);
        sp_repr_css_set_property(css, "fill", urltext);
        if (urltext) {
            g_free(urltext);
        }
    } else {
        sp_repr_css_set_property(css, "fill", convertGfxColor(state->getFillColor(), space,
                                                              _getIntent(state), PaintUse::Fill).c_str());
    }

    // Opacity
    Inkscape::CSSOStringStream os_opacity;
    os_opacity << state->getFillOpacity();
    sp_repr_css_set_property(css, "fill-opacity", os_opacity.str().c_str());

    // Fill rule
    sp_repr_css_set_property(css, "fill-rule", even_odd ? "evenodd" : "nonzero");
}

// Poppler puts Overlay before Darken and Lighten. SVG lists it after both.
static SPBlendMode svg_blend_mode(GfxBlendMode mode)
{
    switch (mode) {
        case gfxBlendNormal:     return SP_CSS_BLEND_NORMAL;
        case gfxBlendMultiply:   return SP_CSS_BLEND_MULTIPLY;
        case gfxBlendScreen:     return SP_CSS_BLEND_SCREEN;
        case gfxBlendOverlay:    return SP_CSS_BLEND_OVERLAY;
        case gfxBlendDarken:     return SP_CSS_BLEND_DARKEN;
        case gfxBlendLighten:    return SP_CSS_BLEND_LIGHTEN;
        case gfxBlendColorDodge: return SP_CSS_BLEND_COLORDODGE;
        case gfxBlendColorBurn:  return SP_CSS_BLEND_COLORBURN;
        case gfxBlendHardLight:  return SP_CSS_BLEND_HARDLIGHT;
        case gfxBlendSoftLight:  return SP_CSS_BLEND_SOFTLIGHT;
        case gfxBlendDifference: return SP_CSS_BLEND_DIFFERENCE;
        case gfxBlendExclusion:  return SP_CSS_BLEND_EXCLUSION;
        case gfxBlendHue:        return SP_CSS_BLEND_HUE;
        case gfxBlendSaturation: return SP_CSS_BLEND_SATURATION;
        case gfxBlendColor:      return SP_CSS_BLEND_COLOR;
        case gfxBlendLuminosity: return SP_CSS_BLEND_LUMINOSITY;
    }
    return SP_CSS_BLEND_NORMAL;
}

/**
 * \brief Sets blend style properties from poppler's GfxState data structure
 * \update a SPCSSAttr with all mix-blend-mode set
 */
void SvgBuilder::_setBlendMode(Inkscape::XML::Node *node, GfxState *state)
{
    SPCSSAttr *css = sp_repr_css_attr(node, "style");
    auto const blendmode = svg_blend_mode(state->getBlendMode());
    if (blendmode) {
        sp_repr_css_set_property(css, "mix-blend-mode", enum_blend_mode[blendmode].key);
    }
    Glib::ustring value;
    sp_repr_css_write_string(css, value);
    node->setAttributeOrRemoveIfEmpty("style", value);
    sp_repr_css_attr_unref(css);
}

void SvgBuilder::_setTransform(Inkscape::XML::Node *node, GfxState *state, Geom::Affine extra)
{
    svgSetTransform(node, extra * stateToAffine(state) * _page_affine);
}

/**
 * \brief Sets style properties from poppler's GfxState data structure
 * \return SPCSSAttr with all the relevant properties set
 */
SPCSSAttr *SvgBuilder::_setStyle(GfxState *state, bool fill, bool stroke, bool even_odd) {
    SPCSSAttr *css = sp_repr_css_attr_new();
    if (fill) {
        _setFillStyle(css, state, even_odd);
    } else {
        sp_repr_css_set_property(css, "fill", "none");
    }

    if (stroke) {
        _setStrokeStyle(css, state);
    } else {
        sp_repr_css_set_property(css, "stroke", "none");
    }

    return css;
}

/**
 * Check the previous path's local geometry and whether it lacks this paint.
 */
bool SvgBuilder::shouldMergePath(bool is_fill, const std::string &path)
{
    auto prev = _container->lastChild();
    if (!prev || prev->attribute("mask"))
        return false;

    auto prev_d = prev->attribute("d");
    if (!prev_d)
        return false;

    if (path != prev_d && path != std::string(prev_d) + " Z")
        return false;

    auto prev_css = sp_repr_css_attr(prev, "style");
    std::string prev_val = sp_repr_css_property(prev_css, is_fill ? "fill" : "stroke", "");
    sp_repr_css_attr_unref(prev_css);
    // Very specific check excludes paths created elsewhere who's fill/stroke was unset.
    return prev_val == "none";
}

static void set_overprint(Inkscape::XML::Node *node, GfxState *state, bool fill, bool stroke)
{
    bool const f = fill && state->getFillOverprint();
    bool const s = stroke && state->getStrokeOverprint();
    if (!f && !s) return;
    node->setAttribute("proof:overprint", f && s ? "fill stroke" : f ? "fill" : "stroke");
    // PDF defaults to mode zero. A missing mode in a PROOF object means one.
    node->setAttribute("proof:overprint-mode", state->getOverprintMode() ? "1" : "0");
}

/**
 * Set the fill XOR stroke of the previously added path, if that path
 * is missing the given attribute AND the path is exactly the same.
 *
 * This effectively merges the two objects and is an 'interpretation' step.
 */
bool SvgBuilder::mergePath(GfxState *state, bool is_fill, const std::string &path, bool even_odd)
{
    // PDF path commands are local. The same rectangle under a different
    // cm must keep its own placement, including any overprinting stroke.
    if (!_last_path || _last_path->transform != stateToAffine(state) * _page_affine) return false;

    if (shouldMergePath(is_fill, path)) {
        auto prev = _container->lastChild();
        bool const over = is_fill ? state->getFillOverprint() : state->getStrokeOverprint();
        if ((over || prev->attribute("proof:overprint")) && _last_path->overprint_mode != state->getOverprintMode()) return false;
        _last_path.reset();
        if (over) {
            prev->setAttribute("proof:overprint-mode", state->getOverprintMode() ? "1" : "0");
            prev->setAttribute("proof:overprint", prev->attribute("proof:overprint") ? "fill stroke" :
                                                 is_fill ? "fill" : "stroke");
        }
        SPCSSAttr *css = sp_repr_css_attr_new();
        if (is_fill) {
            _setFillStyle(css, state, even_odd);
            // Fill after stroke indicates a different paint order.
            sp_repr_css_set_property(css, "paint-order", "stroke fill markers");
        } else {
            _setStrokeStyle(css, state);
        }
        sp_repr_css_change(prev, css, "style");
        sp_repr_css_attr_unref(css);
        return true;
    }
    return false;
}

/**
 * \brief Emits the current path in poppler's GfxState data structure
 * Can be used to do filling and stroking at once.
 *
 * \param fill whether the path should be filled
 * \param stroke whether the path should be stroked
 * \param even_odd whether the even-odd rule should be used when filling the path
 */
void SvgBuilder::addPath(GfxState *state, bool fill, bool stroke, bool even_odd) {
    gchar *pathtext = svgInterpretPath(state->getPath());

    if (!pathtext)
        return;

    // Blend and group opacity apply to the whole object. A text clip is
    // consumed by _setClipPath, so remember its presence before painting.
    bool const mergeable = fill != stroke && state->getBlendMode() == gfxBlendNormal && _group_alpha == 1 && !_clip_text;
    if (!strlen(pathtext) || (mergeable && mergePath(state, fill, pathtext, even_odd))) {
        g_free(pathtext);
        return;
    }

    Inkscape::XML::Node *path = _addToContainer("svg:path");
    path->setAttribute("d", pathtext);
    set_overprint(path, state, fill, stroke);
    g_free(pathtext);

    // Set style
    SPCSSAttr *css = _setStyle(state, fill, stroke, even_odd);
    sp_repr_css_change(path, css, "style");
    sp_repr_css_attr_unref(css);
    _setBlendMode(path, state);
    _setTransform(path, state);
    _setClipPath(path);
    if (mergeable) {
        _last_path = PathPaint{stateToAffine(state) * _page_affine, state->getOverprintMode()};
    }
}

// One non-folding process patch can keep its cubic sides, corner
// colours and (for type 7) the four independent interior controls.
bool SvgBuilder::_canImportMesh(GfxPatchMeshShading *shading) const
{
    if (_convert_colors || _insideSoftMask() || _clip_text || shading->getNPatches() != 1 ||
        shading->isParameterized() || shading->getHasBBox()) return false;
    auto space = shading->getColorSpace();
    if (space->getMode() != csDeviceCMYK && space->getMode() != csDeviceRGB) return false;
    auto const &patch = *shading->getPatch(0);
    auto point = [&](int i, int j) { return Geom::Point(patch.x[i][j], patch.y[i][j]); };
    // All pairs of derivative control vectors must turn in the same
    // direction. Leave folded and degenerate surfaces to subdivision.
    auto const cross = [](Geom::Point a, Geom::Point b) { return a[0] * b[1] - a[1] * b[0]; };
    auto const sign = cross(point(0, 3) - point(0, 0), point(3, 0) - point(0, 0));
    if (!std::isfinite(sign) || sign == 0) return false;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) {
            auto const du = point(i, j + 1) - point(i, j);
            for (int k = 0; k < 4; ++k) {
                for (int l = 0; l < 3; ++l) {
                    auto const dv = point(l + 1, k) - point(l, k);
                    double const area = cross(du, dv);
                    if (!std::isfinite(area) || !(area * sign > 0)) return false;
                }
            }
        }
    }

    for (auto const &row : patch.color) {
        for (auto const &value : row) {
            for (int c = 0; c < space->getNComps(); ++c) {
                if (!(value.c[c] >= 0 && value.c[c] <= gfxColorComp1)) return false;
            }
        }
    }
    return true;
}

gchar *SvgBuilder::_createMeshGradient(GfxState *state, GfxPatchMeshShading *shading,
                                       Geom::Affine const &matrix, std::string *boundary)
{
    auto space = shading->getColorSpace();
    auto const &patch = *shading->getPatch(0);
    auto point = [&](int i, int j) { return Geom::Point(patch.x[i][j], patch.y[i][j]); };
    std::array<std::string, 4> paints;
    for (int k = 0; k < 4; ++k) {
        auto const &value = patch.color[k >= 2][k == 1 || k == 2];
        GfxColor color = {{0}};
        for (int c = 0; c < space->getNComps(); ++c) {
            double const v = value.c[c];
            color.c[c] = static_cast<GfxColorComp>(std::round(v));
        }
        paints[k] = convertGfxColor(color, space, _getIntent(state));
        if (paints[k].empty()) return nullptr;
    }
    auto const start = point(0, 0);
    auto gradient = _xml_doc->createElement("svg:meshgradient");
    gradient->setAttribute("gradientUnits", "userSpaceOnUse");
    if (matrix != Geom::identity()) {
        gradient->setAttributeOrRemoveIfEmpty("gradientTransform", sp_svg_transform_write(matrix));
    }
    gradient->setAttribute("x", std::format("{}", start[0]));
    gradient->setAttribute("y", std::format("{}", start[1]));
    auto row = _xml_doc->createElement("svg:meshrow");
    auto cell = _xml_doc->createElement("svg:meshpatch");
    if (shading->getType() == 7) {
        // SVG tensor vectors are relative to their respective corners.
        auto const a = point(1, 1) - point(0, 0);
        auto const b = point(1, 2) - point(0, 3);
        auto const c = point(2, 2) - point(3, 3);
        auto const d = point(2, 1) - point(3, 0);
        cell->setAttribute("tensor", std::format("{} {} {} {} {} {} {} {}",
                                               a[0], a[1], b[0], b[1], c[0], c[1], d[0], d[1]));
    }
    auto d = std::format("M {} {}", start[0], start[1]);
    auto side = [&](int k, Geom::Point a, Geom::Point b, Geom::Point end) {
        auto curve = std::format("C {} {} {} {} {} {}", a[0], a[1], b[0], b[1], end[0], end[1]);
        auto stop = _xml_doc->createElement("svg:stop");
        stop->setAttribute("path", curve);
        stop->setAttribute("style", "stop-color:" + paints[k]);
        cell->appendChild(stop);
        Inkscape::GC::release(stop);
        d += " " + curve;
    };
    side(0, point(0, 1), point(0, 2), point(0, 3));
    side(1, point(1, 3), point(2, 3), point(3, 3));
    side(2, point(3, 2), point(3, 1), point(3, 0));
    side(3, point(2, 0), point(1, 0), start);
    row->appendChild(cell);
    Inkscape::GC::release(cell);
    gradient->appendChild(row);
    Inkscape::GC::release(row);
    _doc->getDefs()->getRepr()->appendChild(gradient);
    auto id = g_strdup(gradient->attribute("id"));
    Inkscape::GC::release(gradient);
    if (boundary) *boundary = std::move(d);
    return id;
}

bool SvgBuilder::addMeshPatch(GfxState *state, GfxPatchMeshShading *shading)
{
    // Mesh overprint cannot yet be written. Preserve it on solid strips.
    if (state->getFillOverprint() || !_canImportMesh(shading)) return false;
    std::string d;
    auto id = _createMeshGradient(state, shading, Geom::identity(), &d);
    if (!id) return false;
    _last_path.reset();
    auto path = _addToContainer("svg:path");
    path->setAttribute("d", d + " Z");
    path->setAttribute("proof:mesh-object", "true");
    path->setAttribute("style", std::format("fill:url(#{});fill-opacity:{};stroke:none",
                                           id, std::clamp(state->getFillOpacity(), 0., 1.)));
    g_free(id);
    set_overprint(path, state, true, false);
    _setBlendMode(path, state);
    _setTransform(path, state);
    _setClipPath(path);
    return true;
}

/**
 * \brief Emits the current path in poppler's GfxState data structure
 * Return the ID of the gradient used to fill the path, or an empty string if skipped.
 */
std::string SvgBuilder::addShadedFill(GfxState *state, GfxShading *shading, const Geom::Affine shading_tr)
{
    // A /None shading makes no mark, even over other artwork.
    if (shading->getColorSpace()->isNonMarking()) return {};
    auto path = _clip_history->getClipPath();
    if (_group_by == GroupBy::BY_OCGS) {
        path = _clip_history->getFlattenedClipPath();
    }

    if (path.empty()) {
        // For consistent behaviour with previous addClippedFill wrapper, but add a warning
        g_warning("No clipping path found, skipping shaded fill");
        return {};
    }

    auto prev = _container->lastChild();
    auto pathtext = sp_svg_write_path(path);
    // Create a new gradient object before comitting to creating a path for it
    // And package it into a css bundle which can be applied
    SPCSSAttr *css = sp_repr_css_attr_new();
    auto *created = _createGradient(state, shading, shading_tr);
    if (!created) {
        sp_repr_css_attr_unref(css);
        return {};
    }
    std::string id(created);
    g_free(created);
    sp_repr_css_set_property(css, "fill", ("url(#" + id + ")").c_str());
    if (_clip_history->getFillRule() == FillRule::fill_oddEven) {
        sp_repr_css_set_property(css, "fill-rule", "evenodd");
    }
    // sh uses the nonstroking graphics state. A transparency Form's
    // outer opacity is already on its group and reset to one in doForm1.
    auto const opacity = std::clamp(state->getFillOpacity(), 0.0, 1.0);
    if (opacity != 1) {
        Inkscape::CSSOStringStream value;
        value << opacity;
        sp_repr_css_set_property(css, "fill-opacity", value.str().c_str());
    }
    // Keep independent compositing and overprint on separate carriers.
    if (prev && !prev->attribute("proof:overprint") && opacity == 1 && !state->getFillOverprint() &&
        state->getBlendMode() == gfxBlendNormal && shouldMergePath(true, pathtext)) {
        // POSSIBLE: The gradientTransform might now incorrect if the
        // state of the transformation was different between the two paths.
        sp_repr_css_change(prev, css, "style");
        sp_repr_css_attr_unref(css);
        return id;
    }

    Inkscape::XML::Node *path_node = _addToContainer("svg:path");
    path_node->setAttribute("d", pathtext);
    // A mask supplies coverage. The RGB pass in a MultiChannelPaint pair
    // already uses Multiply for preview and is not a separate press ink.
    auto const space = shading->getColorSpace()->getMode();
    if (!_convert_colors && (space == csDeviceCMYK || space == csSeparation || space == csDeviceN) &&
        !_insideSoftMask()) {
        set_overprint(path_node, state, true, false);
    }

    // Don't add transforms to mask children.
    if (std::string("svg:mask") != _container->name()) {
        svgSetTransform(path_node, _page_affine);
    }

    // Set the gradient into this new path.
    sp_repr_css_set_property(css, "stroke", "none");
    sp_repr_css_change(path_node, css, "style");
    sp_repr_css_attr_unref(css);
    _setBlendMode(path_node, state);
    return id;
}
void SvgBuilder::_prepareClip(bool is_bbox)
{
    _last_path.reset();
    // When there's already a clip path, we add clipping groups to handle them.
    if (!is_bbox && _clip_history->hasClipPath() && _group_by == GroupBy::BY_XOBJECT) {
        _pushContainer("svg:g");
        _clip_groups.push_back({_saved_graphics.size(), _mask_groups.size()});
        _clip_history = _clip_history->save();
    }
}

void SvgBuilder::setClip(GfxState *state, GfxClipType clip, bool is_bbox)
{
    _prepareClip(is_bbox);
    _clip_history->setClip(state, clip);
}

// Poppler's clipToStrokePath only restricts the bounding box. Use the
// same pen and dash geometry as Stroke to Path before changing to the
// shading's coordinate system. An empty dash must paint nothing.
bool SvgBuilder::setStrokeClip(GfxState *state)
{
    double phase = 0;
#if POPPLER_CHECK_VERSION(22, 9, 0)
    auto const &dashes = state->getLineDash(&phase);
#else
    int count;
    double *pattern;
    state->getLineDash(&pattern, &count, &phase);
    std::vector<double> dashes;
    if (count > 0) dashes.assign(pattern, pattern + count);
#endif
    double const width = state->getLineWidth() > 0 ? state->getLineWidth() : 1.;
    auto const join = state->getLineJoin() == 1 ? SP_STROKE_LINEJOIN_ROUND :
                      state->getLineJoin() == 2 ? SP_STROKE_LINEJOIN_BEVEL : SP_STROKE_LINEJOIN_MITER;
    auto const cap = state->getLineCap() == 1 ? SP_STROKE_LINECAP_ROUND :
                     state->getLineCap() == 2 ? SP_STROKE_LINECAP_SQUARE : SP_STROKE_LINECAP_BUTT;
    auto stroke = stroke_outline(getPathV(state->getPath()), Geom::identity(), width,
                                 state->getMiterLimit(), join, cap, dashes, phase, false);
    if (stroke.empty()) return false;
    _prepareClip(false);
    _clip_history->setClip(stroke * stateToAffine(state), FillRule::fill_nonZero);
    return !_clip_history->getClipPath().empty();
}

/**
 * Return the active clip as a new xml node.
 */
Inkscape::XML::Node *SvgBuilder::_getClip(const Inkscape::XML::Node *node)
{
    // In SVG the path-clip transforms are compounded, so we have to do extra work to
    // pull transforms back out of the clipping object and set them. Otherwise this
    // would all be a lot simpler.

    // node_tr includes _page_affine
    Geom::Affine node_tr = Geom::identity();
    if (auto attr = node->attribute("transform")) {
        sp_svg_transform_read(attr, &node_tr);
    }

    if (_clip_text) {
        auto clip_node = _clip_text;

        // clip transform should now be baked into the path
        // auto text_tr = Geom::identity();
        // if (auto attr = clip_node->attribute("transform")) {
        //     sp_svg_transform_read(attr, &text_tr);
        //     clip_node->removeAttribute("transform");
        // }

        for (auto child = clip_node->firstChild(); child; child = child->next()) {
            Geom::Affine child_tr = _page_affine * node_tr.inverse();
            svgSetTransform(child, child_tr);
        }

        _clip_text = nullptr;
        return clip_node;
    }
    auto clip_pathv = _checkClip(node, node_tr);
    if (!clip_pathv.empty()) {
        // page and clip transforms are applied in _createClip, but we need to apply the
        // node inverse so that it compounds properly when clipping in SVG
        auto clip_d = sp_svg_write_path(clip_pathv * node_tr.inverse());
        return _createClip(clip_d, _clip_history->getFillRule() == FillRule::fill_oddEven);
    }
    return nullptr;
}

Geom::PathVector SvgBuilder::_checkClip(const Inkscape::XML::Node *node, const Geom::Affine &node_tr) const
{
    Geom::PathVector current_clip;
    if (node->attribute("clip-path")) {
        // If the node already has a clip path, compound it
        if (auto clip_txt = try_extract_uri(node->attribute("clip_path"))) {
            current_clip = sp_svg_read_pathv(clip_txt.value().c_str());
        }
    }

    // node_tr includes _page_affine, so we need to apply it to the clipping path
    auto clip_pathv = maybeIntersect(_clip_history->getClipPath() * _page_affine, current_clip);

    // if this is a clipping or masking group situation, just return the clip
    if (strcmp(node->name(), "svg:g") == 0 || !_clip_groups.empty() || !_mask_groups.empty()) {
        return clip_pathv;
    }

    if (_group_by == GroupBy::BY_OCGS) {
        // if we're not using clipping groups, flatten the clip path.
        clip_pathv = maybeIntersect(_clip_history->getFlattenedClipPath() * _page_affine, current_clip);
    }

    if (clip_pathv.empty()) {
        // possible to have an empty clipping path at this point
        return clip_pathv;
    }

    // Calculate bounding boxes for both the node and the clip path
    Geom::PathVector node_vec = sp_svg_read_pathv(node->attribute("d"));

    if (node_vec.empty()) {
        // Non-path node (text, image, etc)
        // Create a PathVector of the bounding box instead
        _doc->ensureUpToDate();
        auto item = cast<SPItem>(_doc->getObjectByRepr(const_cast<Inkscape::XML::Node *>(node)));
        // transform will be applied later, so default identity is good
        Geom::OptRect bounds;
        bounds = item ? item->visualBounds() : bounds;

        if (!bounds.empty()) {
            node_vec.push_back(Geom::Path(*bounds));
        } else {
            // Text nodes in forms in XObject mode haven't been added to the doc yet,
            // so bounds can't be computed in this way. Not an issue in OCG grouping mode.
            // Default to clipping.
            return clip_pathv;
        }
    }

    node_vec *= node_tr;

    if (pathv_fully_contains(clip_pathv, node_vec, _clip_history->getFillRule())) {
        return Geom::PathVector();
    } else {
        return clip_pathv;
    }
}

Inkscape::XML::Node *SvgBuilder::_createClip(const std::string &d, bool even_odd)
{
    if (_prev_clip) {
        // Check if the previous clipping path would be identical to the new one.
        auto prev_path = _prev_clip->firstChild();
        auto prev_d = prev_path->attribute("d");
        auto prev_even_odd =
            prev_path->attribute("clip-rule") ? std::string(prev_path->attribute("clip-rule")) == "evenodd" : false;

        // Don't create an identical new clipping path
        if (prev_d == d && prev_even_odd == even_odd) {
            return _prev_clip;
        }
    }

    Inkscape::XML::Node *clip_path = _xml_doc->createElement("svg:clipPath");
    clip_path->setAttribute("clipPathUnits", "userSpaceOnUse");

    // Create the path
    Inkscape::XML::Node *path = _xml_doc->createElement("svg:path");
    path->setAttribute("d", d);

    if (even_odd) {
        path->setAttribute("clip-rule", "evenodd");
    }
    clip_path->appendChild(path);
    Inkscape::GC::release(path);

    // Append clipPath to defs and get id
    _doc->getDefs()->getRepr()->appendChild(clip_path);
    Inkscape::GC::release(clip_path);

    // update the previous clip path
    _prev_clip = clip_path;

    return clip_path;
}

void SvgBuilder::beginMarkedContent(const char *name, const char *group)
{
    if (name && group && std::string(name) == "OC") {
        auto layer_id = std::string("layer-") + sanitizeId(group);
        if (auto existing = _doc->getObjectById(layer_id); existing && _layer_form_groups.empty()) {
            if (existing->getRepr()->parent() == _container) {
                _pushContainer(existing->getRepr());
            } else {
                g_warning("Unexpected marked content group in PDF!");
                _pushGroup();
            }
        } else {
            auto node = _pushGroup();
            // A layer inside a composited Form must stay local to
            // this invocation, even if the page uses the same OCG again.
            if (_layer_form_groups.empty()) node->setAttribute("id", layer_id);
            if (_ocgs.find(group) != _ocgs.end()) {
                auto pair = _ocgs[group];
                setAsLayer(pair.first.c_str(), pair.second);
            } else {
                // assume visible
                g_warning("Found undefined marked content group in PDF!");
                setAsLayer(group, true);
            }
        }
    } else {
        auto node = _pushGroup();
        if (group) {
            node->setAttribute("id", std::string("group-") + sanitizeId(group));
        }
    }
}

void SvgBuilder::addOptionalGroup(const std::string &oc, const std::string &label, bool visible)
{
    _ocgs[oc] = {label, visible};
}

void SvgBuilder::beginXObjectLayer(const std::string &label, bool at_root)
{
    // find the group key for the label (reverse map search)
    auto group = label;
    bool visible = true;
    for (const auto& [key, value] : _ocgs) {
        if (value.first == label) {
            group = key;
            visible = value.second;
            break;
        }
    }

    // Do opens the object's layer before entering its Form. Do not pop
    // a surrounding layer or pending Form here. Only the page annotation
    // layer needs to start at the root regardless of the current container.
    if (at_root) {
        while (_container != _root) _popGroup();
    } else if (_container != _root) {
        _pushGroup();
        setAsLayer(label.c_str(), visible);
        return;
    }

    beginMarkedContent("OC", group.c_str());
}

void SvgBuilder::endMarkedContent()
{
    _popGroup();
}

/**
 * PROOF: the profile of an ICC-tagged colour, with the bytes the PDF has. Poppler's copy comes
 * back from lcms in another encoding, and the document's own press would no longer match it.
 */
std::shared_ptr<Colors::CMS::Profile> SvgBuilder::_objectProfile(GfxICCBasedColorSpace &space)
{
    auto const ref = space.getRef();
    auto &known = _object_profiles[{ref.num, ref.gen}];
    if (!known) {
        if (auto const stream = _xref->fetch(ref); stream.isStream()) {
            std::string bytes;
            stream.getStream()->fillString(bytes);
            known = Colors::CMS::Profile::create_from_data(bytes);
        }
        if (!known && space.getProfile()) {
            known = Colors::CMS::Profile::create_from_copy(space.getProfile().get());
        }
    }
    return known;
}

/**
 * Return the color profile as an Inkscape color space or none if it can't be constructed.
 */
std::shared_ptr<Colors::Space::AnySpace> SvgBuilder::_getColorSpace(std::shared_ptr<Colors::CMS::Profile> const &profile, Colors::RenderingIntent intent)
{
    if (!profile)
        return {};

    auto &cms = _doc->getDocumentCMS();
    // Attempts to attach the profile to the document, if it already exists returns the name
    auto name = cms.attachProfileToDoc(*profile, ColorProfileStorage::HREF_DATA, intent);
    return cms.getSpace(name);
}

/**
 * \brief Checks whether the given pattern type can be represented in SVG
 * Used by PdfParser to decide when to do fallback operations.
 */
bool SvgBuilder::isPatternTypeSupported(GfxPattern *pattern, bool overprint) {
    if ( pattern != nullptr ) {
        if ( pattern->getType() == 2 ) {    // shading pattern
            GfxShading *shading = (static_cast<GfxShadingPattern *>(pattern))->getShading();
            int shadingType = shading->getType();
            if (shadingType == 6 || shadingType == 7) {
                return !overprint && !shading->getHasBackground() &&
                       _canImportMesh(static_cast<GfxPatchMeshShading *>(shading));
            }
            if ( shadingType == 2 || // axial shading
                 shadingType == 3 ) {   // radial shading
                return true;
            }
            return false;
        } else if ( pattern->getType() == 1 ) {   // tiling pattern
            return true;
        }
    }

    return false;
}

/**
 * \brief Creates a pattern from poppler's data structure
 * Handles linear and radial gradients. Creates a new PdfParser and uses it to
 * build a tiling pattern.
 * \return a url pointing to the created pattern
 */
gchar *SvgBuilder::_createPattern(GfxPattern *pattern, GfxState *state, bool is_stroke) {
    gchar *id = nullptr;
    if ( pattern != nullptr ) {
        if ( pattern->getType() == 2 ) {  // Shading pattern
            GfxShadingPattern *shading_pattern = static_cast<GfxShadingPattern *>(pattern);
            if (shading_pattern->getShading()->getColorSpace()->isNonMarking()) {
                return g_strdup("none");
            }
            // construct a (pattern space) -> (current space) transform matrix
            auto grad_affine = ctmToAffine(shading_pattern->getMatrix());
            auto obj_affine = stateToAffine(state);
            // SVG applies the object's affine on top of the gradient's affine,
            // So we must remove the object affine to move it back into place.
            // The pattern is relative to this content stream's initial user space.
            // A form may have its own transform; a fixed page flip/scale loses it.
            auto affine = (grad_affine * _base_matrix) * obj_affine.inverse();
            auto shading = shading_pattern->getShading();
            if (shading->getType() == 6 || shading->getType() == 7) {
                auto mesh = static_cast<GfxPatchMeshShading *>(shading);
                if (!_canImportMesh(mesh)) return nullptr;
                id = _createMeshGradient(state, mesh, affine);
                if (!id) return nullptr;
            } else {
                id = _createGradient(state, shading, affine, is_stroke);
            }
        } else if ( pattern->getType() == 1 ) {   // Tiling pattern
            id = _createTilingPattern(static_cast<GfxTilingPattern*>(pattern), state, is_stroke);
        }
    } else {
        return nullptr;
    }
    gchar *urltext = g_strdup_printf ("url(#%s)", id);
    g_free(id);
    return urltext;
}

/**
 * \brief Creates a tiling pattern from poppler's data structure
 * Creates a sub-page PdfParser and uses it to parse the pattern's content stream.
 * \return id of the created pattern
 */
gchar *SvgBuilder::_createTilingPattern(GfxTilingPattern *tiling_pattern,
                                        GfxState *state, bool is_stroke) {

    Inkscape::XML::Node *pattern_node = _xml_doc->createElement("svg:pattern");
    // A PDF tile, like a shading, is placed in the initial user space of
    // this stream (the innermost Form, if any). SVG applies the painted
    // object's transform too. Remove just the change since stream entry.
    auto pat_matrix = ctmToAffine(tiling_pattern->getMatrix());
    auto const object = stateToAffine(state);
    if (object != _base_matrix && std::isfinite(object.det()) && object.det() != 0) {
        auto const local = (pat_matrix * _base_matrix) * object.inverse();
        if (std::isfinite(local.det()) && std::isfinite(local[4]) && std::isfinite(local[5])) {
            pat_matrix = local;
        }
    }
    pattern_node->setAttributeOrRemoveIfEmpty("patternTransform", sp_svg_transform_write(pat_matrix));
    pattern_node->setAttribute("patternUnits", "userSpaceOnUse");
    // Set pattern tiling
    // FIXME: don't ignore XStep and YStep
    const auto& bbox = tiling_pattern->getBBox();
    pattern_node->setAttributeSvgDouble("x", 0.0);
    pattern_node->setAttributeSvgDouble("y", 0.0);
    pattern_node->setAttributeSvgDouble("width", bbox[2] - bbox[0]);
    pattern_node->setAttributeSvgDouble("height", bbox[3] - bbox[1]);

    // Convert BBox for PdfParser
    PDFRectangle box;
    box.x1 = bbox[0];
    box.y1 = bbox[1];
    box.x2 = bbox[2];
    box.y2 = bbox[3];
    // Create new SvgBuilder and sub-page PdfParser
    SvgBuilder *pattern_builder = new SvgBuilder(this, pattern_node);
    PdfParser *pdf_parser = new PdfParser(_xref, pattern_builder, tiling_pattern->getResDict(),
                                          &box);
    // Get pattern color space
    GfxPatternColorSpace *pat_cs = (GfxPatternColorSpace *)( is_stroke ? state->getStrokeColorSpace()
                                                            : state->getFillColorSpace() );
    // Set fill/stroke colors if this is an uncolored tiling pattern
    GfxColorSpace *cs = nullptr;
    if ( tiling_pattern->getPaintType() == 2 && ( cs = pat_cs->getUnder() ) ) {
        // Both paints inside a stencil take the colour supplied to this
        // pattern. An outlined letter can have an unrelated solid fill.
        auto const &color = is_stroke ? state->getStrokeColor() : state->getFillColor();
        GfxState *pattern_state = pdf_parser->getState();
        pattern_state->setFillColorSpace(cs->copy());
        pattern_state->setFillColor(color);
        pattern_state->setStrokeColorSpace(cs->copy());
        pattern_state->setStrokeColor(color);
        if (cs->getMode() == csSeparation) {
            auto const tint = is_stroke ? _graphics.stroke_tint : _graphics.fill_tint;
            pattern_builder->setFillTint(tint);
            pattern_builder->setStrokeTint(tint);
        }
    }

    // Generate the SVG pattern
    pdf_parser->parse(tiling_pattern->getContentStream());

    // Cleanup
    delete pdf_parser;
    _cmyk_picture = _cmyk_picture || pattern_builder->_cmyk_picture;
    delete pattern_builder;

    // Append the pattern to defs
    _doc->getDefs()->getRepr()->appendChild(pattern_node);
    gchar *id = g_strdup(pattern_node->attribute("id"));
    Inkscape::GC::release(pattern_node);

    return id;
}

/**
 * \brief Creates a linear or radial gradient from poppler's data structure
 * \param shading poppler's data structure for the shading
 * \param matrix gradient transformation, can be null
 * \return id of the created object
 */
gchar *SvgBuilder::_createGradient(GfxState *state, GfxShading *shading, const Geom::Affine pat_matrix, bool stroke)
{
    Inkscape::XML::Node *gradient;
    _POPPLER_CONST Function *func;
    int num_funcs;
    bool extend0, extend1;

    if ( shading->getType() == 2 ) {  // Axial shading
        gradient = _xml_doc->createElement("svg:linearGradient");
        GfxAxialShading *axial_shading = static_cast<GfxAxialShading*>(shading);
        double x1, y1, x2, y2;
        axial_shading->getCoords(&x1, &y1, &x2, &y2);
        gradient->setAttributeSvgDouble("x1", x1);
        gradient->setAttributeSvgDouble("y1", y1);
        gradient->setAttributeSvgDouble("x2", x2);
        gradient->setAttributeSvgDouble("y2", y2);
        extend0 = axial_shading->getExtend0();
        extend1 = axial_shading->getExtend1();
        num_funcs = axial_shading->getNFuncs();
        func = axial_shading->getFunc(0);
    } else if (shading->getType() == 3) {   // Radial shading
        gradient = _xml_doc->createElement("svg:radialGradient");
        GfxRadialShading *radial_shading = static_cast<GfxRadialShading*>(shading);
        double x1, y1, r1, x2, y2, r2;
        radial_shading->getCoords(&x1, &y1, &r1, &x2, &y2, &r2);
        // FIXME: the inner circle's radius is ignored here
        gradient->setAttributeSvgDouble("fx", x1);
        gradient->setAttributeSvgDouble("fy", y1);
        gradient->setAttributeSvgDouble("cx", x2);
        gradient->setAttributeSvgDouble("cy", y2);
        gradient->setAttributeSvgDouble("r", r2);
        extend0 = radial_shading->getExtend0();
        extend1 = radial_shading->getExtend1();
        num_funcs = radial_shading->getNFuncs();
        func = radial_shading->getFunc(0);
    } else {    // Unsupported shading type
        return nullptr;
    }
    gradient->setAttribute("gradientUnits", "userSpaceOnUse");
    // If needed, flip the gradient transform around the y axis
    if (pat_matrix != Geom::identity()) {
        gradient->setAttributeOrRemoveIfEmpty("gradientTransform", sp_svg_transform_write(pat_matrix));
    }

    if ( extend0 && extend1 ) {
        gradient->setAttribute("spreadMethod", "pad");
    }

    if ( num_funcs > 1 || !_addGradientStops(gradient, state, shading, func, pat_matrix, stroke) ) {
        Inkscape::GC::release(gradient);
        return nullptr;
    }

    _doc->getDefs()->getRepr()->appendChild(gradient);
    gchar *id = g_strdup(gradient->attribute("id"));
    Inkscape::GC::release(gradient);

    return id;
}

/// The numbers of a CMYK colour as this file's process colours are read.
std::string SvgBuilder::_processColor(std::array<double, 4> const &cmyk, Colors::RenderingIntent intent)
{
    using Colors::Space::Type;
    std::vector<double> values(cmyk.begin(), cmyk.end());
    if (_icc_profile && _icc_profile->getColorSpace() == cmsSigCmykData) {
        return Colors::Color(_getColorSpace(_icc_profile, intent), std::move(values)).toString();
    }
    return Colors::Color(Type::CMYK, std::move(values)).toString();
}

/// PROOF: what each number of a Separation's or a DeviceN's colours is an amount of: cyan, magenta,
/// yellow or black, or a spot ink. Empty for other spaces, and for one with a number that is
/// neither (/None, or the registration ink among others).
std::vector<SvgBuilder::Colorant> SvgBuilder::_colorants(GfxColorSpace *space)
{
    constexpr std::string_view PLATES[] = {"Cyan", "Magenta", "Yellow", "Black"};
    auto const plate = [&](std::string const &name) {
        auto const found = std::find(std::begin(PLATES), std::end(PLATES), name);
        return found == std::end(PLATES) ? -1 : int(found - std::begin(PLATES));
    };
    std::vector<Colorant> result;
    if (_convert_colors || space->isNonMarking()) {
        return result;
    }
    if (space->getMode() == csSeparation) {
        auto *separation = static_cast<GfxSeparationColorSpace *>(space);
        auto const process = plate(separation->getName() ? separation->getName()->toStr() : std::string());
        result.push_back({process, process < 0 ? std::optional(_separationInk(separation, 1.0)) : std::nullopt});
        return result;
    }
#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (space->getMode() == csDeviceN) {
        auto *mixed = static_cast<GfxDeviceNColorSpace *>(space);
        // The spot inks' own Separations, from the space's /Colorants: their definitions as the
        // file has them, Lab ones too. Splash asks for them so.
        std::vector<std::unique_ptr<GfxSeparationColorSpace>> own;
        // Mapping changes the space's plate indices. Don't change the parser's copy.
        auto mapped = mixed->copy();
        mapped->createMapping(&own, gfxColorMaxComps);
        for (int i = 0; i < mixed->getNComps(); ++i) {
            auto const &name = mixed->getColorantName(i);
            if (auto const process = plate(name); process >= 0) {
                result.push_back({process, {}});
                continue;
            }
            auto const ink = std::find_if(own.begin(), own.end(), [&](auto const &s) {
                return s && s->getName() && s->getName()->toStr() == name;
            });
            // Without /Colorants a mapping can supply the whole DeviceN transform.
            // It cannot be evaluated with a single tint.
            if (ink == own.end() || name.empty() || name == "None" || name == "All" ||
                !(*ink)->getFunc() || (*ink)->getFunc()->getInputSize() != 1 ||
                (*ink)->getFunc()->getOutputSize() != (*ink)->getAlt()->getNComps()) {
                return {};
            }
            result.push_back({-1, _separationInk(ink->get(), 1.0)});
        }
    }
#endif
    return result;
}

bool SvgBuilder::_insideSoftMask() const
{
    // The graphics state still has a soft mask while we paint its target. Only
    // the mask's own contents use DeviceGray as coverage instead of black ink.
    return !_mask_groups.empty() && std::any_of(_node_stack.begin(), _node_stack.end(), [](auto node) {
        return g_strcmp0(node->name(), "svg:mask") == 0;
    });
}

namespace {

/// PROOF: a stop of a shading: its colour, and where it is half way to the next one.
struct ShadingStop
{
    using Values = std::array<double, gfxColorMaxComps>;

    double offset;
    Values values;
    double midpoint = .5;

    GfxColor gfx_color(int comps) const
    {
        GfxColor color{};
        for (int i = 0; i < comps; ++i) color.c[i] = dblToCol(values[i]);
        return color;
    }
};

struct ShadingRange
{
    double lo = std::numeric_limits<double>::lowest();
    double hi = std::numeric_limits<double>::max();

    double clip(double value) const { return std::clamp(value, lo, hi); }
};

/// Reads a shading's function as stops. Each piece of a stitching function gives its own colours at
/// its ends, not the whole function's at the bounds, where two equal ones (a hard stop, as
/// Illustrator writes one) would both take the colour after it.
class ShadingStops
{
    using Values = ShadingStop::Values;
    using Ranges = std::array<ShadingRange, gfxColorMaxComps>;

public:
    ShadingStops(int comps, bool precise)
        : _comps(comps), _precise(precise)
    {}

    /// While the shading goes from offset `o0` to `o1`, the function's input goes from `x0` to `x1`.
    bool read(_POPPLER_CONST Function *func, double x0, double x1, double o0, double o1, int depth = 0, Ranges range = {})
    {
        if (!func || depth > 8 || func->getInputSize() != 1 || func->getOutputSize() != _comps ||
            _comps <= 0 || _comps > gfxColorMaxComps || !std::isfinite(x0) || !std::isfinite(x1) ||
            !std::isfinite(o0) || !std::isfinite(o1) || !(o1 > o0) || ++_pieces > LIMIT) {
            return false;
        }
        double const lo = func->getDomainMin(0), hi = func->getDomainMax(0);
        if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo)) return false;
        // Each function clips its own output before any enclosing stitching
        // function clips it again. Keep that order even for disjoint ranges.
        if (func->getHasRange()) {
            for (int i = 0; i < _comps; ++i) {
                double const low = func->getRangeMin(i), high = func->getRangeMax(i);
                if (!std::isfinite(low) || !std::isfinite(high) || high < low) return false;
                range[i] = {range[i].clip(low), range[i].clip(high)};
            }
        }
        auto const type = func->getType();
        auto const *curve = type == _POPPLER_FUNCTION_TYPE_EXPONENTIAL
            ? static_cast<_POPPLER_CONST ExponentialFunction *>(func) : nullptr;
        // At the ends of a Type 2 function use the PDF numbers themselves.
        // C0 + (C1 - C0) can lose a pale C1 and split a shared stitching stop.
        auto const endpoint = [&](double x) -> double const * {
            if (!_precise || !curve || !(curve->getE() > 0) || !std::isfinite(curve->getE()) ||
                x < lo || x > hi) return nullptr;
            return x == 0 ? curve->getC0() : x == 1 ? curve->getC1() : nullptr;
        };
        auto const evaluate = [&](double x) {
            Values values{};
            if (auto const *end = endpoint(x)) {
                std::copy_n(end, _comps, values.begin());
            } else {
                func->transform(&x, values.data());
            }
            for (int i = 0; i < _comps; ++i) values[i] = range[i].clip(values[i]);
            return values;
        };
        auto const offset = [=](double x) {
            return x == x0 ? o0 : x == x1 ? o1 : std::lerp(o0, o1, (x - x0) / (x1 - x0));
        };
        // A constant Encode can select a single point *inside a stitching function*.
        // A clipped input also holds that endpoint colour for the whole clipped part.
        auto const constant = [&](double x, double a, double b) {
            auto const value = evaluate(x);
            return add(a, value, .5) && add(b, value, .5);
        };
        double const from = std::clamp(x0, lo, hi), to = std::clamp(x1, lo, hi);
        if (from == to) return constant(from, o0, o1);
        if (from != x0 || to != x1) {
            double const left = from == x0 ? o0 : offset(from);
            double const right = to == x1 ? o1 : offset(to);
            return (from == x0 || constant(from, o0, left)) &&
                   read(func, from, to, left, right, depth, range) &&
                   (to == x1 || constant(to, right, o1));
        }
        if (type == _POPPLER_FUNCTION_TYPE_STITCHING) {
            auto const *stitched = static_cast<_POPPLER_CONST StitchingFunction *>(func);
            auto const *bounds = stitched->getBounds();
            auto const *encode = stitched->getEncode();
            int const count = stitched->getNumFuncs();
            if (count <= 0 || count > _remaining) return false;
            _remaining -= count;
            bool const back = x1 < x0;
            double const low = std::min(x0, x1), high = std::max(x0, x1);
            bool covered = false;
            for (int n = 0; n < count; ++n) {
                int const i = back ? count - 1 - n : n;
                if (!(bounds[i] <= bounds[i + 1])) return false;
                double from = std::max(bounds[i], low), to = std::min(bounds[i + 1], high);
                if (!(to > from)) {
                    continue; // Outside what is shown, or no wider than a point.
                }
                if (back) std::swap(from, to);
                auto const encoded = [&](double x) {
                    if (x == bounds[i]) return encode[2 * i];
                    if (x == bounds[i + 1]) return encode[2 * i + 1];
                    return encode[2 * i] + (x - bounds[i]) * (encode[2 * i + 1] - encode[2 * i]) / (bounds[i + 1] - bounds[i]);
                };
                if (!read(stitched->getFunc(i), encoded(from), encoded(to), offset(from), offset(to), depth + 1, range)) {
                    return false;
                }
                covered = true;
            }
            return covered;
        }
        // Follow an unrepresentable power or a clipped interval with extra stops. A range
        // can clip both ends symmetrically, leaving the midpoint exactly on the
        // chord. Test the quarters as well, including between sampled knots.
        auto const follow = [&](auto const &self, double l, Values const &a, double r, Values const &b, int level) -> bool {
            if (level < 20) {
                double const mid = std::lerp(l, r, .5);
                auto const m = evaluate(mid);
                auto const bent = [&](Values const &values, double t) {
                    for (int i = 0; i < _comps; ++i) {
                        if (std::abs(values[i] - std::lerp(a[i], b[i], t)) > .001) return true;
                    }
                    return false;
                };
                if (mid != l && mid != r && (bent(m, .5) || bent(evaluate(std::lerp(l, r, .25)), .25) ||
                                              bent(evaluate(std::lerp(l, r, .75)), .75))) {
                    return self(self, l, a, mid, m, level + 1) && self(self, mid, m, r, b, level + 1);
                }
            }
            return add(offset(r), b, .5);
        };
        if (type == _POPPLER_FUNCTION_TYPE_SAMPLED) {
            // Type 0 can have a one-sample peak between two points of any fixed grid.
            // Visit each sample boundary in traversal order, including a reversed Encode.
            auto const *sampled = static_cast<_POPPLER_CONST SampledFunction *>(func);
            auto const a = sampled->getEncodeMin(0), b = sampled->getEncodeMax(0);
            int const size = sampled->getSampleSize(0);
            if (size <= 0 || size > _remaining || !std::isfinite(a) || !std::isfinite(b)) return false;
            _remaining -= size;
            if (a == b || size == 1) return constant(x0, o0, o1);
            bool clipped = false;
            for (int i = 0; i < _comps; ++i) {
                for (auto v : {sampled->getDecodeMin(i), sampled->getDecodeMax(i)}) {
                    if (range[i].clip(v) != v) clipped = true;
                }
            }
            double prev = x0;
            auto value = evaluate(x0);
            if (!add(o0, value, .5)) return false;
            auto const sample = [&](double x) {
                auto const next = evaluate(x);
                bool const ok = clipped ? follow(follow, prev, value, x, next, 0) : add(offset(x), next, .5);
                prev = x;
                value = next;
                return ok;
            };
            for (int n = 0; n < size; ++n) {
                int const i = (x1 < x0) == (b < a) ? n : size - 1 - n;
                double const x = lo + (hi - lo) * ((i - a) / (b - a));
                if (x > std::min(x0, x1) && x < std::max(x0, x1) && !sample(x)) return false;
            }
            return sample(x1);
        }
        double midpoint = .5;
        bool straight = false;
        if (curve) {
            // Illustrator writes a midpoint below half with the ends exchanged
            // and Encode [1 0]. The forward and reversed exponents are both >= 1.
            double const power = curve->getE();
            straight = power == 1;
            if (power > 1 && ((x0 == 0 && x1 == 1) || (x0 == 1 && x1 == 0))) {
                midpoint = std::pow(.5, 1 / power);
                if (x0 == 1) midpoint = 1 - midpoint;
                // The PDF writer gives N six decimal places, including at 13% and 87%.
                auto const limited = std::clamp(midpoint, PerceptualGradient::MIDPOINT_MIN, PerceptualGradient::MIDPOINT_MAX);
                straight = std::abs(limited - midpoint) <= 1e-6;
                midpoint = limited;
            }
            if (straight) {
                for (int i = 0; i < _comps; ++i) {
                    auto const clipped = [&](double x) {
                        auto const *end = endpoint(x);
                        double const v = end ? end[i] : curve->getC0()[i] +
                            std::pow(x, power) * (curve->getC1()[i] - curve->getC0()[i]);
                        return range[i].clip(v) != v;
                    };
                    if (clipped(x0) || clipped(x1)) straight = false;
                }
            }
            if (!straight) {
                // A fractional exponent bends more sharply near zero than the
                // editable midpoint model can represent, even with reversed ends.
                auto const left = evaluate(x0);
                return add(o0, left, .5) && follow(follow, x0, left, x1, evaluate(x1), 0);
            }
        }
        constexpr int STEPS = 64;
        std::vector<Values> colors(straight ? 2 : STEPS + 1);
        int const last = colors.size() - 1;
        for (int k = 0; k <= last; ++k) {
            colors[k] = evaluate(std::lerp(x0, x1, double(k) / last));
        }
        std::vector<bool> kept(colors.size());
        kept[0] = kept[last] = true;
        keep_bends(colors, kept, 0, last);
        for (int k = 0; k <= last; ++k) {
            // Share the exact endpoint with the next piece, even when o0 + (o1 - o0) differs from o1.
            if (kept[k] && !add(std::lerp(o0, o1, double(k) / last), colors[k], straight && k == 0 ? midpoint : .5)) {
                return false;
            }
        }
        return true;
    }

    std::vector<ShadingStop> stops;

private:
    /// Keep the colour furthest from a straight line between two others, while it is far enough to see.
    void keep_bends(std::vector<Values> const &colors, std::vector<bool> &kept, int from, int to) const
    {
        double most = .004;
        int at = -1;
        for (int k = from + 1; k < to; ++k) {
            double const t = double(k - from) / (to - from);
            for (int c = 0; c < _comps; ++c) {
                double const off = std::abs(colors[k][c] - (colors[from][c] + (colors[to][c] - colors[from][c]) * t));
                if (off > most) {
                    most = off;
                    at = k;
                }
            }
        }
        if (at < 0) {
            return;
        }
        kept[at] = true;
        keep_bends(colors, kept, from, at);
        keep_bends(colors, kept, at, to);
    }

    bool add(double offset, Values const &values, double midpoint)
    {
        if (!std::isfinite(offset)) return false;
        for (int c = 0; c < _comps; ++c) {
            if (!std::isfinite(values[c]) || std::abs(values[c]) >= 32768) return false;
        }
        // A piece that starts in the colour the one before ended in goes on from its stop.
        // Both named inks and mask coverage can have a step finer than
        // Poppler's fixed-point colour at two stops with the same offset.
        auto const same = [this](double a, double b) { return _precise ? a == b : dblToCol(a) == dblToCol(b); };
        // A constant interval next to zero can be very short and still have two distinct ends.
        if (!stops.empty() && stops.back().offset == offset &&
            std::equal(values.begin(), values.begin() + _comps, stops.back().values.begin(), same)) {
            stops.back().midpoint = midpoint;
            return true;
        }
        if (stops.size() >= LIMIT) return false;
        stops.push_back({offset, values, midpoint});
        return true;
    }

    static constexpr int LIMIT = 65536;
    int _remaining = LIMIT; // Count even skipped knots in clipped or nested functions.
    int _pieces = 0;
    int const _comps;
    bool const _precise;
};

// The PDF writer repeats the very same ramp in alternating directions. Compare
// the functions themselves: matching endpoints need not give matching interiors.
bool same_ramp(_POPPLER_CONST Function *a, _POPPLER_CONST Function *b, int depth = 0)
{
    if (!a || !b || depth > 8 || a->getType() != b->getType() || a->getHasRange() || b->getHasRange() ||
        a->getInputSize() != 1 || b->getInputSize() != 1 || a->getOutputSize() != b->getOutputSize() ||
        a->getDomainMin(0) != 0 || b->getDomainMin(0) != 0 || a->getDomainMax(0) != 1 || b->getDomainMax(0) != 1) {
        return false;
    }
    if (a->getType() == _POPPLER_FUNCTION_TYPE_EXPONENTIAL) {
        auto const *x = static_cast<_POPPLER_CONST ExponentialFunction *>(a);
        auto const *y = static_cast<_POPPLER_CONST ExponentialFunction *>(b);
        int const n = x->getOutputSize();
        return x->getE() == y->getE() && std::equal(x->getC0(), x->getC0() + n, y->getC0()) &&
               std::equal(x->getC1(), x->getC1() + n, y->getC1());
    }
    if (a->getType() != _POPPLER_FUNCTION_TYPE_STITCHING) return false;
    auto const *x = static_cast<_POPPLER_CONST StitchingFunction *>(a);
    auto const *y = static_cast<_POPPLER_CONST StitchingFunction *>(b);
    int const n = x->getNumFuncs();
    if (n != y->getNumFuncs() || !std::equal(x->getBounds(), x->getBounds() + n + 1, y->getBounds()) ||
        !std::equal(x->getEncode(), x->getEncode() + 2 * n, y->getEncode())) return false;
    for (int i = 0; i < n; ++i) {
        if (!same_ramp(x->getFunc(i), y->getFunc(i), depth + 1)) return false;
    }
    return true;
}

// In a reflected DeviceN shading, sampling the return trip would give stops
// containing both process and spot colour. Restore the original interval and
// reflect it instead. Only do so where the finite PDF repeats cover the paint:
// outside them the PDF can extend with a flat colour and SVG would keep repeating.
bool restore_reflection(Inkscape::XML::Node *gradient, GfxShading *shading, GfxState *state,
                        Geom::Affine const &matrix, bool stroke, _POPPLER_CONST Function *func, double start, double end)
{
    if (shading->getColorSpace()->getMode() != csDeviceN || func->getType() != _POPPLER_FUNCTION_TYPE_STITCHING ||
        func->getHasRange() || matrix.isSingular() || std::floor(start) != start || std::abs(start) > 1e6) return false;
    auto const *repeat = static_cast<_POPPLER_CONST StitchingFunction *>(func);
    int const count = repeat->getNumFuncs();
    if (count < 2 || count > 1000 || end - start != count || repeat->getBounds()[count] != end) return false;
    for (int i = 0; i < count; ++i) {
        bool const odd = (int(start) + i) % 2 != 0;
        if (repeat->getBounds()[i] != start + i || repeat->getEncode()[2 * i] != int(odd) ||
            repeat->getEncode()[2 * i + 1] != int(!odd) ||
            !same_ramp(repeat->getFunc(0), repeat->getFunc(i))) return false;
    }
    double x0, y0, x1, y1, r0 = 0, r1 = 0;
    bool const radial = shading->getType() == 3;
    if (radial) {
        static_cast<GfxRadialShading *>(shading)->getCoords(&x0, &y0, &r0, &x1, &y1, &r1);
        if (start != 0 || r0 != 0 || !(std::hypot(x1 - x0, y1 - y0) < r1)) return false;
    } else {
        static_cast<GfxAxialShading *>(shading)->getCoords(&x0, &y0, &x1, &y1);
        if (x0 == x1 && y0 == y1) return false;
    }
    auto const inverse = matrix.inverse();
    double const dx = x1 - x0, dy = y1 - y0;
    auto const inside = [&](Geom::Point p) {
        p *= inverse;
        if (radial) return std::hypot(p[0] - x1, p[1] - y1) <= r1;
        double const t = ((p[0] - x0) * dx + (p[1] - y0) * dy) / (dx * dx + dy * dy);
        return t >= -1e-9 && t <= 1 + 1e-9;
    };
    auto const path = state->getPath();
    if (!path || !path->getNumSubpaths()) return false;
    double const reach = stroke ? state->getLineWidth() * .5 *
        (state->getLineJoin() == 0 ? std::max(1.5, state->getMiterLimit()) : 1.5) : 0;
    for (int i = 0; i < path->getNumSubpaths(); ++i) {
        auto const *sub = path->getSubpath(i);
        for (int j = 0; j < sub->getNumPoints(); ++j) {
            for (double x : {-reach, reach}) {
                for (double y : {-reach, reach}) {
                    if (!inside({sub->getX(j) + x, sub->getY(j) + y})) return false;
                }
            }
        }
    }
    gradient->setAttribute("spreadMethod", "reflect");
    if (radial) {
        gradient->setAttributeSvgDouble("cx", x0 + dx / count);
        gradient->setAttributeSvgDouble("cy", y0 + dy / count);
        gradient->setAttributeSvgDouble("r", r1 / count);
    } else {
        gradient->setAttributeSvgDouble("x1", x0 - start * dx / count);
        gradient->setAttributeSvgDouble("y1", y0 - start * dy / count);
        gradient->setAttributeSvgDouble("x2", x0 + (1 - start) * dx / count);
        gradient->setAttributeSvgDouble("y2", y0 + (1 - start) * dy / count);
    }
    return true;
}

} // namespace

bool SvgBuilder::_addGradientStops(Inkscape::XML::Node *gradient, GfxState *state, GfxShading *shading,
                                   _POPPLER_CONST Function *func, Geom::Affine const &matrix, bool stroke)
{
    auto space = shading->getColorSpace();
    auto intent = _getIntent(state);
    double start = 0, end = 1;
    if (shading->getType() == 2) {
        start = static_cast<GfxAxialShading *>(shading)->getDomain0();
        end = static_cast<GfxAxialShading *>(shading)->getDomain1();
    } else if (shading->getType() == 3) {
        start = static_cast<GfxRadialShading *>(shading)->getDomain0();
        end = static_cast<GfxRadialShading *>(shading)->getDomain1();
    }
    if (func && restore_reflection(gradient, shading, state, matrix, stroke, func, start, end)) {
        func = static_cast<_POPPLER_CONST StitchingFunction *>(func)->getFunc(0);
        start = 0;
        end = 1;
    }
    auto const colorants = _colorants(space);
    bool const coverage = space->getMode() == csDeviceGray && _insideSoftMask();
    ShadingStops ramp(space->getNComps(), coverage || !colorants.empty());
    if (!ramp.read(func, start, end, 0, 1)) {
        return false;
    }

    // PROOF: a stop in one spot ink, or in process colour alone, keeps its plates. When one mixes
    // them, all are converted, or the ink would end where the mixture starts.
    struct Plates
    {
        SpotInk::Ink const *ink = nullptr;
        double tint = 0;
        std::array<double, 4> process{};
    };
    std::vector<Plates> plates;
    bool const only_inks = std::all_of(colorants.begin(), colorants.end(), [](auto const &c) { return c.ink.has_value(); });
    for (auto const &stop : ramp.stops) {
        if (colorants.empty()) {
            break;
        }
        Plates mix;
        int inks = 0;
        bool process = false;
        for (std::size_t i = 0; i < colorants.size(); ++i) {
            auto const amount = std::clamp(stop.values[i], 0.0, 1.0);
            if (amount <= 0) continue;
            if (colorants[i].ink) {
                ++inks;
                mix.ink = &*colorants[i].ink;
                mix.tint = amount;
            } else {
                process = true;
                mix.process[colorants[i].plate] = amount;
            }
        }
        if (inks > 1 || (inks && process)) {
            plates.clear();
            break;
        }
        if (!inks && !process && only_inks) {
            mix.ink = &*colorants.front().ink; // Bare paper: none of the ink.
        }
        plates.push_back(mix);
    }

    for (std::size_t i = 0; i < ramp.stops.size(); ++i) {
        auto &stop = ramp.stops[i];
        // Fixed CSS precision can merge two PDF knots near zero before the
        // editor even reads them. Keep the shortest fixed decimal for each.
        char offset[350]; // Includes space for subnormal doubles and the terminator.
        auto const [tail, error] = std::to_chars(offset, offset + sizeof(offset) - 1,
                                                 stop.offset, std::chars_format::fixed);
        if (error != std::errc{}) return false;
        *tail = '\0';
        auto *node = _xml_doc->createElement("svg:stop");
        std::string color;
        double opacity = 1.0;
        if (i < plates.size()) {
            // Only convert a DeviceN colour to its fallback if plate recovery actually failed.
            auto const &own = plates[i];
            if (own.ink) {
                SpotInk::write(node, {own.ink->name, own.ink->alternate, own.tint});
                color = SpotInk::display_color(own.ink->alternate, own.tint).toString(false);
            } else {
                color = _processColor(own.process, intent);
            }
        } else if (coverage) {
            color = "#ffffff";
            opacity = std::clamp(stop.values[0], 0.0, 1.0);
        } else {
            color = convertGfxColor(stop.gfx_color(space->getNComps()), space, intent);
        }
        Inkscape::CSSOStringStream os_opacity;
        os_opacity.precision(10); // Enough for the editor's 24-bit stop opacity.
        os_opacity << opacity;
        auto css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, "stop-opacity", os_opacity.str().c_str());
        sp_repr_css_set_property_string(css, "stop-color", color);
        sp_repr_css_change(node, css, "style");
        sp_repr_css_attr_unref(css);
        node->setAttribute("offset", offset);
        if (stop.midpoint != .5) {
            node->setAttributeCssDouble("proof:gradient-midpoint", stop.midpoint);
        }
        gradient->appendChild(node);
        Inkscape::GC::release(node);
    }
    return true;
}

/**
 * \brief Sets _invalidated_style to true to indicate that styles have to be updated
 * Used for text output when glyphs are buffered till a font change
 */
void SvgBuilder::updateStyle(GfxState *state) {
    if (_in_text_object) {
        _invalidated_style = true;
    }
}

/**
 * \brief Updates _css_font according to the font set in parameter state
 */
void SvgBuilder::updateFont(GfxState *state, std::shared_ptr<CairoFont> cairo_font, bool flip)
{
    TRACE(("updateFont()\n"));
    // If the font size is negative, don't flip
    auto new_font_size = state->getFontSize();
    updateTextMatrix(state, flip && new_font_size > 0);    // Ensure that we have a text matrix built

    auto font = state->getFont();  // GfxFont
    auto font_id = font->getID()->num;

    if (font->getType() == fontType3) {
        const auto& font_matrix = font->getFontMatrix();
        if (font_matrix[0] != 0.0) {
            new_font_size *= font_matrix[3] / font_matrix[0];
        }
    }
    if (new_font_size != _css_font_size) {
        _css_font_size = fabs(new_font_size);
        _invalidated_style = true;
    }

    bool was_css_font = (bool)_css_font;
    // Clean up any previous css font
    if (_css_font) {
        sp_repr_css_attr_unref(_css_font);
        _css_font = nullptr;
    }

    auto font_strategy = FontFallback::AS_TEXT;
    if (_font_strategies.find(font_id) != _font_strategies.end()) {
        font_strategy = _font_strategies[font_id];
    }

    if (font_strategy == FontFallback::DELETE_TEXT) {
        // Delete all text when font is missing.
        _invalidated_strategy = true; // Flush any text in buffer.
        _cairo_font = nullptr;
        return;
    }

    if (font_strategy == FontFallback::AS_SHAPES) {
        // Render text as paths when font is missing.
        _invalidated_strategy = _invalidated_strategy || was_css_font;
        _invalidated_style = (_cairo_font != cairo_font);
        _cairo_font = cairo_font;
        return;
    }

    auto font_data = FontData(font);
    auto new_font_specification = font_data.getSpecification();
    TRACE(("FontSpecification: %s\n", new_font_specification.c_str()));
    if (_font_specification != new_font_specification) {
        // If any font property changes, we need a new <tspan> or <path>.
        _font_specification = new_font_specification;
        _invalidated_strategy = false; // We don't need to flush text which creates a <text> element,
                                       // we will just create new <tspan>.
        _invalidated_style = true; // Changed style
    }

    // Font family
    _cairo_font = nullptr;
    _css_font = sp_repr_css_attr_new();
    if (font_data.found) {
        sp_repr_css_set_property(_css_font, "font-family", font_data.family.c_str());
    } else if (font_strategy == FontFallback::AS_SUB) {
        sp_repr_css_set_property(_css_font, "font-family", font_data.getSubstitute().c_str());
    } else {
        auto keep_name = font_data.family.size() ? font_data.family : font_data.name;
        sp_repr_css_set_property(_css_font, "font-family", keep_name.c_str());
    }

    // Set the font data (are these really necessary if they have default values?).
    sp_repr_css_set_property(_css_font, "font-style", font_data.style.c_str());
    sp_repr_css_set_property(_css_font, "font-weight", font_data.weight.c_str());
    sp_repr_css_set_property(_css_font, "font-stretch", font_data.stretch.c_str());
    sp_repr_css_set_property(_css_font, "font-variant", "normal");

    // Writing mode
    if ( font->getWMode() == _POPPLER_WMODE_HORIZONTAL ) {
        sp_repr_css_set_property(_css_font, "writing-mode", "lr");
    } else {
        sp_repr_css_set_property(_css_font, "writing-mode", "tb");
    }
}

/**
 * \brief Shifts the current text position by the given amount (specified in text space)
 */
void SvgBuilder::updateTextShift(GfxState *state, double shift) {
    double shift_value = -shift * 0.001 * fabs(state->getFontSize());
    if (state->getFont()->getWMode() != _POPPLER_WMODE_HORIZONTAL) {
        _text_position[1] += shift_value;
    } else {
        _text_position[0] += shift_value;
    }
}

/**
 * \brief Updates current text position
 */
void SvgBuilder::updateTextPosition(double tx, double ty) {
    _text_position = Geom::Point(tx, ty);
}

/**
 * \brief Flushes the buffered characters
 */
void SvgBuilder::updateTextMatrix(GfxState *state, bool flip) {
    // Update text matrix, it contains an extra flip which we must undo.
    auto new_matrix = Geom::Scale(1, flip ? -1 : 1) * ctmToAffine(state->getTextMat());
    // TODO: Detect if the text matrix is actually just a rotational kern
    // this can help stich back together texts where letters are rotated
    if (new_matrix != _text_matrix) {
        _flushText(state);
        _text_matrix = new_matrix;
    }
}

/**
 * \brief Notifies the svg builder the state will change
 *
 * Used to flushText if we are in text object.
 * This is necessary as the state stored in glyphs is only a pointer to the current state,
 * thus changing the state changes a glyphs every glyph style. This needs fixing!
*/
void SvgBuilder::beforeStateChange(GfxState *old_state) {
    if (_in_text_object) {
        _flushText(old_state);
    }
}

/**
 * Create text node for text.
 */
Inkscape::XML::Node* SvgBuilder::_flushTextText(GfxState *state, double text_scale, const Geom::Affine& text_transform)
{
    auto text_node = _addToContainer("svg:text");
    assert (text_node);

    // We preserve spaces in the text objects we create, this applies to any descendant.
    text_node->setAttribute("xml:space", "preserve");

    // Text direction is a property of the <text> element.
    auto font = state->getFont();
    if (font->getWMode() == _POPPLER_WMODE_VERTICAL) {
        // Only set if vertical.
        auto css_text = sp_repr_css_attr_new();
        sp_repr_css_set_property(css_text, "writing-mode", "tb");
        sp_repr_css_change(text_node, css_text, "style");
        sp_repr_css_attr_unref(css_text);
    }

    // Prepare to loop over all glyphs in buffer.
    unsigned int glyphs_in_tspan = 0;
    Glib::ustring text_buffer;

    // SVG attributes, only spaces and digits.
    std::string x_coords;
    std::string y_coords;
    std::string dx_coords;
    std::string dy_coords;

    auto first_glyph = _glyphs.front();
    auto prev_glyph  = _glyphs.front();
    for (auto it = _glyphs.begin(); it != _glyphs.end();  ++it ) {

        // Add glyph
        auto glyph = *it;

        // Absolute position (used to position tspan, only on first character).
        if (glyphs_in_tspan == 0) {
            //first_glyph = glyph;
            prev_glyph = glyph; // So dx and dy for first glyph in tspan are both zero.
            Geom::Point delta_pos(glyph.text_position - first_glyph.text_position);
            delta_pos[1] += glyph.rise;
            delta_pos[1] *= -1.0;   // flip it
            delta_pos *= Geom::Scale(text_scale);
            delta_pos += glyph.origin; // Corrects vertical text position.

            Inkscape::CSSOStringStream os_x;
            os_x << delta_pos[0];
            x_coords.append(os_x.str());

            Inkscape::CSSOStringStream os_y;
            os_y << delta_pos[1];
            y_coords.append(os_y.str());
        }

        // Relative position (used to position characters within tspan).
        Geom::Point delta_dpos;
        if (glyphs_in_tspan != 0) {
            // Subtract off previous glyph position and advance.
            delta_dpos = glyph.text_position - prev_glyph.text_position - prev_glyph.advance;
        }

        // Eliminate small rounding errors.
        if (std::abs(delta_dpos[0]) < 0.005) {
            delta_dpos[0] = 0.0;
        }
        if (std::abs(delta_dpos[1]) < 0.005) {
            delta_dpos[1] = 0.0;
        }

        delta_dpos[1] += glyph.rise;
        delta_dpos[1] *= -1.0;   // flip it

        delta_dpos *= Geom::Scale(text_scale);


        Inkscape::CSSOStringStream os_dx;
        os_dx << delta_dpos[0] << " ";
        dx_coords.append(os_dx.str());

        Inkscape::CSSOStringStream os_dy;
        os_dy << delta_dpos[1] << " ";
        dy_coords.append(os_dy.str());

        // Add Unicode points to buffer.
        // There may be a glyph to many Unicode point mapping (e.g. a ligature).
        for (int i = 0; i < glyph.code.size(); i++) {
            text_buffer.append(1, glyph.code[i]);
            if (i != 0) {
                dx_coords.append("0 ");
                dy_coords.append("0 ");
            }
        }

        // Check to see if we need to output <tspan>.
        // We output if:
        //  1. Last glyph.
        //  2. Next glyph has different style.
        //  3. Next glyph on new line. TODO: remove this as we can have multiline text now without <tspan>s.

        auto writing_mode = state->getFont()->getWMode(); // Horizontal or vertical text.
        auto next_it = it + 1;
        bool output_tspan =
            next_it == _glyphs.end() ||
            next_it->style_changed   ||
            (writing_mode == _POPPLER_WMODE_HORIZONTAL && std::abs(glyph.text_position[1] - next_it->text_position[1]) > 0.1) ||
            (writing_mode == _POPPLER_WMODE_VERTICAL   && std::abs(glyph.text_position[0] - next_it->text_position[0]) > 0.1);

        if (output_tspan) {

            // Create and add new <tspan> to <text>.
            auto tspan_node = _xml_doc->createElement("svg:tspan");
            text_node->appendChild(tspan_node);
            Inkscape::GC::release(tspan_node);

            // Create and add text content node to <tspan>.
            Inkscape::XML::Node *text_content = _xml_doc->createTextNode(text_buffer.c_str());
            tspan_node->appendChild(text_content);
            Inkscape::GC::release(text_content);

            // Set style.
            double text_size = text_scale * glyph.text_size;
            sp_repr_css_set_property_double(glyph.css_font, "font-size", text_size);
            _setTextStyle(tspan_node, glyph.state, glyph.css_font, text_transform);

            // Unref SPCSSAttr if it won't be needed.
            // TODO: Remove 'if' wraper once we don't use <tspans> for new lines.
            // (Style is the same for all glyphs in a tspan.)
            if (next_it == _glyphs.end() ||
                next_it->style_changed  ) {
                sp_repr_css_attr_unref(glyph.css_font);
            }

            // Remove ' 0's at end.
            while (dx_coords.ends_with(" 0 ")) {
                dx_coords.erase(dx_coords.length() - 2);
            }

            while (dy_coords.ends_with(" 0 ")) {
                dy_coords.erase(dy_coords.length() - 2);
            }

            // Remove last entry if 0.
            if (dx_coords == "0 ") {
                dx_coords.clear();
            }

            if (dy_coords == "0 ") {
                dy_coords.clear();
            }

            // Remove space at end.
            if (dx_coords.length() > 0) {
                dx_coords.pop_back();
            }

            if (dy_coords.length() > 0) {
                dy_coords.pop_back();
            }

            tspan_node->setAttributeOrRemoveIfEmpty("x", x_coords);
            tspan_node->setAttributeOrRemoveIfEmpty("dx", dx_coords);

            tspan_node->setAttributeOrRemoveIfEmpty("y", y_coords);
            tspan_node->setAttributeOrRemoveIfEmpty("dy", dy_coords);

            // Reset.
            x_coords.clear();
            y_coords.clear();
            dx_coords.clear();
            dy_coords.clear();
            text_buffer.clear();
            glyphs_in_tspan = 0;

            TRACE(("tspan content: %s\n", text_buffer.c_str()));
        } else {
            glyphs_in_tspan++;
        }
        prev_glyph = glyph;
    }

    return text_node;
}

/**
 * Create path node(s) for text.
 */
Inkscape::XML::Node* SvgBuilder::_flushTextPath(GfxState *state, double text_scale, const Geom::Affine& text_transform)
{
    auto cairo_glyphs = (cairo_glyph_t *)gmallocn(_glyphs.size(), sizeof(cairo_glyph_t));
    unsigned int cairo_glyph_count = 0;

    Inkscape::XML::Node *node = nullptr;
    Inkscape::XML::Node *text_group = nullptr;  // Used to wrap paths if more that one path needed due
                                                // to style changes.

    auto first_glyph = _glyphs.front();
    for (auto it = _glyphs.begin(); it != _glyphs.end();  ++it ) {

        auto glyph = *it;

        // Append the coordinates to their respective strings
        Geom::Point delta_pos(glyph.text_position - first_glyph.text_position);
        delta_pos[1] += glyph.rise;
        delta_pos[1] *= -1.0;   // flip it
        delta_pos *= Geom::Scale(text_scale);

        // Push the data into the cairo glyph list for later rendering.
        cairo_glyphs[cairo_glyph_count].index = glyph.cairo_index;
        cairo_glyphs[cairo_glyph_count].x = delta_pos[Geom::X];
        cairo_glyphs[cairo_glyph_count].y = delta_pos[Geom::Y];
        cairo_glyph_count++;

        bool is_last_glyph = (it + 1) == _glyphs.end();
        bool flush_text = is_last_glyph ? true : (it+1)->style_changed;

        if (flush_text) {
            if (!is_last_glyph && !text_group) {
                text_group = _pushGroup(); // Create <g> wrapper if we have a style change mid-stream.
            }

            double text_size = text_scale * glyph.text_size;

            // Set to 'node' because if the style does NOT change, we won't have a group
            // but still need to set this text's position and blend modes.
            node = _renderText(glyph.cairo_font, text_size, text_transform, cairo_glyphs, cairo_glyph_count);
            if (!node) {
                g_warning("Empty or broken text in PDF file.");
                return nullptr;
            }
            _setTextStyle(node, glyph.state, nullptr, text_transform);

            if (text_group) {
                // Handled by _renderText
                // text_group->appendChild(node);
                // Inkscape::GC::release(node);
            }

            cairo_glyph_count = 0;

            if (is_last_glyph) {
                break;
            }
        }
    }

    // Clean up
    gfree(cairo_glyphs);
    cairo_glyphs = nullptr;

    if (text_group) {
        node = text_group;
        _popGroup();
    }

    node->setAttribute("aria-label", _aria_label);
    _aria_label = "";

    return node;
}

/**
 * \brief Writes the buffered characters to the SVG document.
 *
 * This is a dual path function that can produce either a text element
 * or a group of path elements depending on the font handling mode.
 */
void SvgBuilder::_flushText(GfxState *state)
{
    // Ignore empty strings
    if (_glyphs.empty()) {
        return;
    }

    // Set up a clipPath group (if required).
    if (state->getRender() & 4 && !_clip_text_group) {
        auto defs = _doc->getDefs()->getRepr();
        _clip_text_group = _pushContainer("svg:clipPath");
        _clip_text_group->setAttribute("clipPathUnits", "userSpaceOnUse");
        defs->appendChild(_clip_text_group);
        Inkscape::GC::release(_clip_text_group);
    }

    // Ignore invisible characters.
    if (state->getRender() == 3) {
        std::cerr << "SVGBuilder::_flushText: Invisible pdf glyphs removed!" << std::endl;
        _glyphs.clear();
        return;
    }

    // Strip out text size from text_matrix and remove from text_transform
    double text_scale = _text_matrix.expansionX();
    Geom::Affine tr = stateToAffine(state);
    Geom::Affine text_transform = _text_matrix * tr * Geom::Scale(text_scale).inverse();
    std::vector<SvgGlyph>::iterator i = _glyphs.begin();
    const SvgGlyph& first_glyph = (*i);

    // The glyph position must be moved by the document scale without flipping
    // the text object itself. This is why the text affine is applied to the
    // translation point and not simply used in the text element directly.
    auto pos = first_glyph.position * tr;
    text_transform.setTranslation(pos);

    // Cache the text transform when clipping
    if (_clip_text_group) {
        svgSetTransform(_clip_text_group, text_transform);
    }

    Inkscape::XML::Node *text_node = nullptr; // The text node or the path node.
    if (first_glyph.cairo_font) {
        text_node = _flushTextPath(state, text_scale, text_transform);
    } else {
        text_node = _flushTextText(state, text_scale, text_transform);
    }

    if (text_node) {
        _setBlendMode(text_node, state);
        svgSetTransform(text_node, text_transform * _page_affine);
        _setClipPath(text_node);
    }

    _aria_label = "";
    _glyphs.clear();
}

/**
 * Sets the style for the text, rendered or un-rendered, preserving the text_transform for any
 * gradients or other patterns. These values were promised to us when the font was updated.
 */
void SvgBuilder::_setTextStyle(Inkscape::XML::Node *node, GfxState *state, SPCSSAttr *font_style, Geom::Affine ta)
{
    int render_mode = state->getRender();
    bool has_fill = !(render_mode & 1);
    bool has_stroke = ( render_mode & 3 ) == 1 || ( render_mode & 3 ) == 2;

    state = state->save();
    state->setCTM(ta[0], ta[1], ta[2], ta[3], ta[4], ta[5]);
    set_overprint(node, state, has_fill, has_stroke);
    auto style = _setStyle(state, has_fill, has_stroke);
    sp_repr_css_change(node, style, "style");
    state = state->restore();
    if (font_style) {
        sp_repr_css_merge(style, font_style);
    }
    sp_repr_css_change(node, style, "style");
    sp_repr_css_attr_unref(style);
}

/**
 * Renders the text as a path object using cairo and returns the node object.
 *
 * If the path is empty (e.g. due to trying to render a color bitmap font),
 * return path node with empty "d" attribute. The aria attribute will still
 * contain the original text.
 *
 * cairo_font   - The font that cairo can use to convert text to path.
 * font_size    - The size of the text when drawing the path.
 * transform    - The matrix which will place the text on the page, this is critical
 *                to allow cairo to render all the required parts of the text.
 * cairo_glyphs - A pointer to a list of glyphs to render.
 * count        - A count of the number of glyphs to render.
 */
Inkscape::XML::Node *SvgBuilder::_renderText(std::shared_ptr<CairoFont> cairo_font, double font_size,
                                             const Geom::Affine &transform,
                                             cairo_glyph_t *cairo_glyphs, unsigned int count)
{
    Inkscape::XML::Node *path = _addToContainer("svg:path");
    path->setAttribute("d", "");

    if (!cairo_glyphs || !cairo_font || _aria_label.empty()) {
        std::cerr << "SvgBuilder::_renderText: Invalid argument!" << std::endl;
        return path;
    }

    // The surface isn't actually used, no rendering in cairo takes place.
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, _width, _height);
    cairo_t *cairo = cairo_create(surface);
    cairo_set_font_face(cairo, cairo_font->getFontFace());
    cairo_set_font_size(cairo, font_size);
    ink_cairo_transform(cairo, transform);
    cairo_glyph_path(cairo, cairo_glyphs, count);
    auto pathv = extract_pathvector_from_cairo(cairo);
    cairo_destroy(cairo);
    cairo_surface_destroy(surface);

    // Failing to render text.
    if (!pathv) {
        std::cerr << "SvgBuilder::_renderText: Failed to render PDF text! " << _aria_label << std::endl;
        return path;
    }

    auto textpath = sp_svg_write_path(*pathv);
    path->setAttribute("d", textpath);

    if (textpath.empty()) {
        std::cerr << "SvgBuilder::_renderText: Empty path! " << _aria_label << std::endl;
    }

    return path;
}

/**
 * Begin and end string is the inner most text processing step
 * which tells us we're about to have a certain number of chars.
 */
void SvgBuilder::beginString(GfxState *state, int len)
{
    if (!_glyphs.empty()) {
        // What to do about unflushed text in the buffer.
        if (_invalidated_strategy) {
            _flushText(state);
            _invalidated_strategy = false;
        } else {
            // Add seperator for aria text.
            _aria_space = true;
        }
    }
    IFTRACE(double *m = state->getTextMat());
    TRACE(("tm: %f %f %f %f %f %f\n",m[0], m[1],m[2], m[3], m[4], m[5]));
    IFTRACE(m = state->getCTM());
    TRACE(("ctm: %f %f %f %f %f %f\n",m[0], m[1],m[2], m[3], m[4], m[5]));
}
void SvgBuilder::endString(GfxState *state)
{
}

/**
 * \brief Adds the specified character to the text buffer
 * Takes care of converting it to UTF-8 and generates a new style repr if style
 * has changed since the last call.
 *
 * x, y:    Position of glyph.
 * dx, dy:  Advance of glyph.
 * originX, originY
 * code: 8-bit char code, 16 bit CID, or Unicode of glyph.
 * u: Unicode mapping of character. "Unicode" is an unsigned int.
 */
void SvgBuilder::addChar(GfxState *state,
                         double x, double y,
                         double dx, double dy,
                         double ax, double ay,
                         double originX, double originY,
                         CharCode code, int nBytes, Unicode const *u, int uLen)
{
    assert (state);

    if (_aria_space && !_glyphs.empty()) {
        const SvgGlyph& prev_glyph = _glyphs.back();
        // This helps reconstruct the aria text, though it could be made better.
        if (prev_glyph.position[Geom::Y] != (y - originY)) {
            _aria_label += "\n";
        }
    }
    _aria_space = false;

    std::string utf8_code;
    if (u) {
        // 'u' maybe null if there is not a "ToUnicode" table in the PDF!
        utf8_code = unicode_char_to_utf8(*u);
        _aria_label += utf8_code;
    }

    // Skip control characters, found in LaTeX generated PDFs
    // https://gitlab.com/inkscape/inkscape/-/issues/1369
    if (uLen > 0 && u[0] < 0x80 && g_ascii_iscntrl(u[0]) && !g_ascii_isspace(u[0])) {
        g_warning("Skipping ASCII control character %u", u[0]);
        _text_position += Geom::Point(dx, dy);
        return;
    }

    if (!_css_font && !_cairo_font) {
        // Deleted text.
        return;
    }

    Geom::Point delta(dx, dy);
    Geom::Point advance(ax, ay);

    bool is_space = ( uLen == 1 && u[0] == 32 );

    SvgGlyph new_glyph;
    new_glyph.code = utf8_code;
    new_glyph.is_space = is_space;
    new_glyph.delta = delta;
    new_glyph.advance = advance;
    new_glyph.position = Geom::Point( x - originX, y - originY );
    new_glyph.origin = Geom::Point(originX, -originY);
    new_glyph.text_position = _text_position;
    new_glyph.text_size = _css_font_size;
    new_glyph.state = state;
    if (_cairo_font) {
        // We are rendering text as a path.
        new_glyph.cairo_font = _cairo_font;
        new_glyph.cairo_index = _cairo_font->getGlyph(code, u, uLen);
    }
    _text_position += delta;

    // Copy current style if it has changed since the previous glyph
    if (_invalidated_style || _glyphs.empty()) {
        _invalidated_style = false;
        new_glyph.style_changed = true;
        if (_css_font) {
            new_glyph.css_font = sp_repr_css_attr_new();
            sp_repr_css_merge(new_glyph.css_font, _css_font);
        }
    } else {
        new_glyph.style_changed = false;
        // Point to previous glyph's style information
        const SvgGlyph& prev_glyph = _glyphs.back();
        new_glyph.css_font = prev_glyph.css_font;
    }
    new_glyph.font_specification = _font_specification;
    new_glyph.rise = state->getRise();
    new_glyph.char_space = state->getCharSpace();
    new_glyph.word_space = state->getWordSpace();
    new_glyph.horiz_scaling = state->getHorizScaling() / 100.0;
    _glyphs.push_back(new_glyph);

    IFTRACE(
    std::cout << "SVGBuilder::addChar:  " << new_glyph.code
              << "  style changed: " << std::boolalpha << new_glyph.style_changed
              << std::setprecision(4)
              << "  position: " << new_glyph.position
              << "  delta: "    << new_glyph.delta
              << "  x,y: (" << x << ", " << y << ") "
              << "  origin: ("   << originX << ", " << originY << ") "
              << "  rise: "          << new_glyph.rise
              << "  text_position: " << new_glyph.text_position
              << "  state: " << (void*)new_glyph.state
              << std::endl;
        );

    // ligatures without unicode mapping (e.g. "ti" in Calibri) may be represented in PDF as multiple characters.
    // Cairo handles this when drawing glyphs, but we need to append the characters individually otherwise.
    if (uLen > 1 && !_cairo_font) {
        addChar(state, x, y, dx, dy, ax, ay, originX, originY, code, nBytes, u + 1, uLen - 1);
    }
}

/**
 * These text object functions are the outer most calls for begining and
 * ending text. No text functions should be called outside of these two calls
 */
void SvgBuilder::beginTextObject(GfxState *state) {
    _in_text_object = true;
    _invalidated_style = true;  // Force copying of current state
}

void SvgBuilder::endTextObject(GfxState *state)
{
    _in_text_object = false;
    _flushText(state);

    if (_clip_text_group) {
        // Use the clip as a real clip path
        _clip_text = _popContainer();
        _clip_text_group = nullptr;
    }
}

/**
 * Helper functions for supporting direct PNG output into a base64 encoded stream
 */
void png_write_vector(png_structp png_ptr, png_bytep data, png_size_t length)
{
    auto *v_ptr = reinterpret_cast<std::vector<guchar> *>(png_get_io_ptr(png_ptr)); // Get pointer to stream
    v_ptr->insert(v_ptr->end(), data, data + length);
}

/// PROOF: the space of a picture's samples, or of the palette they choose from.
static GfxColorSpace *picture_space(GfxImageColorMap *map)
{
    auto *space = map->getColorSpace();
    return space->getMode() == csIndexed ? static_cast<GfxIndexedColorSpace *>(space)->getBase() : space;
}

// DeviceN also describes ordinary process channels. Only flag a picture
// with at least two distinct colourants, including a name outside CMYK.
// This says nothing about ink coverage or the meaning of the tint transform.
static bool multi_ink_picture(auto const &space)
{
    if constexpr (requires { std::string_view{space.getColorantName(0)}; }) {
        bool named = false, multiple = false;
        int first = -1;
        for (int i = 0; i < space.getNComps(); ++i) {
            auto const &name = space.getColorantName(i);
            if (name.empty() || name == "None" || name == "All" || name == "[Registration]") continue;
            if (first < 0) first = i;
            else if (name != space.getColorantName(first)) multiple = true;
            if (name != "Cyan" && name != "Magenta" && name != "Yellow" && name != "Black") named = true;
            if (multiple && named) return true;
        }
    }
    return false;
}

/// Require an opened profile for the declared number and kind of channels.
static bool picture_profile(GfxColorSpace *space, int channels)
{
#if POPPLER_CHECK_VERSION(0, 90, 0) && USE_CMS
    if (space->getMode() == csICCBased && space->getNComps() == channels) {
        auto const profile = static_cast<GfxICCBasedColorSpace *>(space)->getProfile();
        return profile && cmsGetColorSpace(profile.get()) == (channels == 1 ? cmsSigGrayData : cmsSigCmykData);
    }
#endif
    return false;
}

/// The preview of a calibrated grey already went through getRGBLine(). DeviceGray
/// and a picture on the Black separation still take the document's K preview.
static bool calibrated_gray_picture(GfxImageColorMap *map)
{
    auto *space = picture_space(map);
    if (space->getMode() == csCalGray) {
        auto *gray = static_cast<GfxCalGrayColorSpace *>(space);
        auto const positive = [](double v) { return v > 0 && std::isfinite(v); };
        return positive(gray->getGamma()) && positive(gray->getWhiteX()) && gray->getWhiteY() == 1 &&
               positive(gray->getWhiteZ());
    }
    return picture_profile(space, 1);
}

// Called only after Poppler has opened an actual grey profile. Keep the PDF
// stream's original bytes, as serializing the lcms handle would change them.
// Cap both the decompressed stream and the total copied into the document.
static std::string gray_profile_bytes(GfxImageColorMap *map, XRef *xref, std::size_t &remaining)
{
#if POPPLER_CHECK_VERSION(0, 90, 0) && USE_CMS
    auto *space = picture_space(map);
    if (!xref || space->getMode() != csICCBased || !remaining) return {};
    auto const ref = static_cast<GfxICCBasedColorSpace *>(space)->getRef();
    if (ref.num <= 0) return {};
    auto const object = xref->fetch(ref);
    if (!object.isStream()) return {};
    auto stream = object.getStream();
#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (!stream->rewind()) return {};
#else
    stream->reset();
#endif
    auto close = scope_exit([&] { stream->close(); });
    std::string bytes;
    std::array<unsigned char, 4096> block;
    auto const limit = std::min(remaining, MAX_GRAY_PROFILE_BYTES);
    while (bytes.size() < limit) {
        auto const n = stream->doGetChars(static_cast<int>(std::min(block.size(), limit - bytes.size())), block.data());
        if (n < 0) return {};
        if (!n) break;
        bytes.append(reinterpret_cast<char const *>(block.data()), n);
        remaining -= n;
    }
    if (stream->getChar() == EOF) return bytes;
#endif
    return {};
}

/// The one ink a picture is printed in, or nothing.
static GfxSeparationColorSpace *picture_ink(GfxImageColorMap *map)
{
    auto *space = picture_space(map);
    auto *ink = space->getMode() == csSeparation ? static_cast<GfxSeparationColorSpace *>(space) : nullptr;
    return ink && !ink->isNonMarking() ? ink : nullptr;
}

/// Which of cyan, magenta, yellow and black that ink is, or -1 for a spot ink.
static int process_plate(GfxSeparationColorSpace *ink)
{
    auto const name = ink->getName() ? ink->getName()->toStr() : std::string();
    std::string_view const names[] = {"Cyan", "Magenta", "Yellow", "Black"};
    for (int i = 0; i < 4; ++i) {
        if (name == names[i]) return i;
    }
    return -1;
}

static GfxSeparationColorSpace *named_picture_ink(GfxImageColorMap *map)
{
    if (map->getColorSpace()->getMode() != csSeparation) return nullptr;
    auto *ink = picture_ink(map);
    if (!ink || process_plate(ink) >= 0 || !ink->getName()) return nullptr;
    auto const &name = ink->getName()->toStr();
    if (name.empty() || name == "All" || name == "None" || name == "[Registration]") return nullptr;
    return ink;
}

/// How many channels a picture's own samples have when they are inks (4) or grey (1). A picture
/// in one ink is a grey one, which is what prints when that ink is black.
static int own_channels(GfxImageColorMap *map)
{
    if (auto *ink = picture_ink(map)) {
        auto const plate = process_plate(ink);
        return plate >= 0 && plate < 3 ? 4 : 1;
    }
    auto *space = picture_space(map);
    switch (space->getMode()) {
        case csDeviceCMYK:
            return 4;
        case csDeviceGray:
        case csCalGray:
            return 1;
        case csICCBased:
            return space->getNComps() == 4 ? 4 : space->getNComps() == 1 ? 1 : 0;
        default:
            return 0;
    }
}

using ReducedDecode = std::array<std::array<unsigned char, 256>, 4>;

/// Those samples for one row, through the picture's Decode array and its palette.
static void keep_own_samples(GfxImageColorMap *map, unsigned char const *row, int width, int channels,
                             std::optional<ReducedDecode> const &reduced, std::string &out)
{
    auto *space = map->getColorSpace();
    auto *indexed = space->getMode() == csIndexed ? static_cast<GfxIndexedColorSpace *>(space) : nullptr;
    int const step = map->getNumPixelComps();
    auto *ink = picture_ink(map);
    int const plate = ink ? process_plate(ink) : -1;
    auto add = [&](unsigned char const *samples) {
        if (!ink) {
            out.append(reinterpret_cast<char const *>(samples), channels);
        } else if (channels == 1) {
            out.push_back(char(255 - samples[0]));
        } else {
            for (int c = 0; c < channels; ++c) out.push_back(char(c == plate ? samples[0] : 0));
        }
    };
    for (int x = 0; x < width; ++x, row += step) {
        unsigned char samples[4] = {};
        if (reduced) {
            // A Separation has one input component, even when its process
            // plate expands to four channels in the retained TIFF.
            for (int c = 0; c < step; ++c) samples[c] = (*reduced)[c][row[c]];
            add(samples);
            continue;
        }
        GfxColor color;
        map->getColor(row, &color);
        if (indexed) {
            // Every space with these channels runs from 0 to 1, so a palette byte is the sample.
            auto const entry = std::clamp(int(std::lround(colToDbl(color.c[0]))), 0, indexed->getIndexHigh());
            add(reinterpret_cast<unsigned char const *>(indexed->getLookup()) + entry * (ink ? 1 : channels));
            continue;
        }
        for (int c = 0; c < (ink ? 1 : channels); ++c) samples[c] = colToByte(color.c[c]);
        add(samples);
    }
}

static bool read_picture_bytes(Stream *stream, unsigned char *bytes, std::size_t size)
{
    std::size_t count = 0;
    while (count < size) {
        int const n = stream->doGetChars(static_cast<int>(std::min<std::size_t>(16384, size - count)), bytes + count);
        if (n <= 0) return false;
        count += n;
    }
    return true;
}

// Require exactly the expected number of decoded bytes. ImageStream can
// pad a short row or discard the low byte of a 16-bit sample.
static bool read_picture_plane(Stream *stream, std::size_t size, std::string &bytes)
{
#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (!stream->rewind()) return false;
#else
    stream->reset();
#endif
    bytes.resize(size);
    bool const complete = read_picture_bytes(stream, reinterpret_cast<unsigned char *>(bytes.data()), size) &&
                          stream->getChar() == EOF;
    stream->close();
    return complete;
}

// A straight tint from paper to the full ink. A process plate must
// have exactly its own component at full strength.
static bool straight_separation(GfxSeparationColorSpace *ink, int plate = -1)
{
    if (!ink || ink->getAlt()->getMode() != csDeviceCMYK) return false;
    auto *func = ink->getFunc();
    if (!func || func->getType() != _POPPLER_FUNCTION_TYPE_EXPONENTIAL ||
        func->getInputSize() != 1 || func->getOutputSize() != 4 || func->getHasRange() ||
        func->getDomainMin(0) != 0 || func->getDomainMax(0) != 1) return false;
    auto *curve = static_cast<_POPPLER_CONST ExponentialFunction *>(func);
    if (curve->getE() != 1) return false;
    for (int i = 0; i < 4; ++i) {
        auto const full = curve->getC1()[i];
        if (curve->getC0()[i] != 0 || !(full >= 0 && full <= 1)) return false;
        if (plate >= 0 && full != (i == plate ? 1 : 0)) return false;
    }
    return true;
}

struct Picture16Decode {
    unsigned inverted = 0;
    double tint = 1.0;
    int plate = -1;
};

static std::optional<Picture16Decode> picture16_decode(Stream *stream, GfxImageColorMap *map, int channels,
                                                       std::size_t pixels)
{
    // An inline image shares its stream with the next drawing command. Only
    // read to EOF for a separate image XObject, up to 64 MiB of samples.
    if (map->getBits() != 16 || (channels != 1 && channels != 4) ||
        pixels > (1u << 25) / channels || dynamic_cast<EmbedStream *>(stream->getBaseStream())) return {};
    auto const mode = map->getColorSpace()->getMode();
    auto *ink = mode == csSeparation ? picture_ink(map) : nullptr;
    int const plate = ink ? process_plate(ink) : -1;
    int const components = map->getNumPixelComps();
    if (components != (plate >= 0 ? 1 : channels)) return {};
    bool const spot = channels == 1 && named_picture_ink(map);
    // An indexed picture's words are palette indices, never grey levels.
    bool const calibrated = channels == 1 ? (mode == csCalGray || mode == csICCBased) && calibrated_gray_picture(map)
                                          : picture_profile(map->getColorSpace(), 4);
    if (plate < 0 && !spot && !calibrated && mode != (channels == 1 ? csDeviceGray : csDeviceCMYK)) return {};
    auto *dict = stream->getDict();
    if (!dict || !dict->lookup("Subtype").isName("Image") || dict->hasKey("Mask") || dict->hasKey("SMask") ||
        dict->hasKey("Matte") || dict->hasKey("ImageMask") || dict->hasKey("IM") || dict->hasKey("SMaskInData") ||
        dict->hasKey("F") || dict->hasKey("DecodeParms") || dict->hasKey("DP")) return {};
    if (dict->hasKey("Filter") &&
        (!dict->lookup("Filter").isName("FlateDecode") || stream->getKind() != strFlate)) return {};
    if (plate >= 0 || spot || calibrated) {
        if (dict->hasKey("D") || dict->hasKey("CS") || dict->hasKey("BPC") ||
            dict->hasKey("W") || dict->hasKey("H") || dict->hasKey("I")) return {};
        auto decode = dict->lookup("Decode");
        if (dict->hasKey("Decode")) {
            if (!decode.isArray() || decode.arrayGetLength() != 2 * components) return {};
            for (int i = 0; i < 2 * components; ++i) {
                if (!decode.arrayGet(i).isNum()) return {};
            }
        }
    }
    if (plate >= 0) {
        auto space = dict->lookup("ColorSpace");
        if (!space.isArray() || space.arrayGetLength() != 4 || !space.arrayGet(0).isName("Separation") ||
            !space.arrayGet(1).isName(ink->getName()->toStr().c_str()) || !space.arrayGet(2).isName("DeviceCMYK") ||
            !straight_separation(ink, plate)) return {};
        auto const low = map->getDecodeLow(0), high = map->getDecodeHigh(0);
        if (!((low == 0 && high == 1) || (low == 1 && high == 0))) return {};
        // Black is retained as grey (paper at 65535). Process colour
        // retains the tint on its own plate, with zero on the others.
        unsigned const invert = plate == 3 ? unsigned(low == 0) : low == 1 ? 1u << plate : 0;
        return Picture16Decode{invert, 1.0, plate};
    }
    if (spot) {
        // Zero tint means paper, but zero grey means full ink. Keep the
        // strength as the picture's tint so changing it never costs a level.
        auto const low = map->getDecodeLow(0), high = map->getDecodeHigh(0);
        if (low == 0 && 0 <= high && high <= 1) return Picture16Decode{1, high};
        if (high == 0 && 0 <= low && low <= 1) return Picture16Decode{0, low};
        return {};
    }
    unsigned inverted = 0;
    for (int c = 0; c < channels; ++c) {
        auto const low = map->getDecodeLow(c), high = map->getDecodeHigh(c);
        if (low == 1 && high == 0) inverted |= 1u << c;
        else if (low != 0 || high != 1) return {};
    }
    return Picture16Decode{inverted};
}

// ImageStream gives the preview path the high byte of each 16-bit sample.
// A 16-bit colour map's getColor() would decode it as a value in 0..65535,
// turning full ink into 1/255. Use the same 0..255 domain as an eight-bit
// image with these Decode endpoints. Leave the row intact for Poppler.
static std::optional<ReducedDecode> reduced_picture16_decode(GfxImageColorMap *map, int channels)
{
    if (!map || map->getBits() != 16) return {};
    auto const mode = map->getColorSpace()->getMode();
    int const components = map->getNumPixelComps();
    if (mode == csSeparation) {
        if (components != 1 || !picture_ink(map)) return {};
    } else {
        // A broken ICC profile can fall back to grey or CMYK. Its high
        // bytes are still 8-bit samples, independent of calibration.
        bool const grey = channels == 1 && (mode == csDeviceGray || mode == csCalGray || mode == csICCBased);
        bool const cmyk = channels == 4 && (mode == csDeviceCMYK || mode == csICCBased);
        if (components != channels || !(grey || cmyk)) return {};
    }
    ReducedDecode table{};
    for (int c = 0; c < components; ++c) {
        auto const low = map->getDecodeLow(c), high = map->getDecodeHigh(c);
        if (mode == csSeparation) {
            if (!std::isfinite(low) || !std::isfinite(high)) return {};
        } else if (!(0 <= low && low <= 1 && 0 <= high && high <= 1)) return {};
        for (unsigned i = 0; i < 256; ++i) {
            auto const v = mode == csSeparation ? std::lerp(low, high, i / 255.0) : low + (high - low) * i / 255.0;
            table[c][i] = colToByte(dblToCol(std::clamp(v, 0.0, 1.0)));
        }
    }
    return table;
}

// A failed libpng write must not jump over a vector or an open image stream.
// The caller owns the row buffers and handles, including the PNG destination.
template <typename Write>
static bool write_picture_png(Write const &write)
{
    auto png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) return false;
    auto info = png_create_info_struct(png);
    if (!info) {
        png_destroy_write_struct(&png, nullptr);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        return false;
    }
    auto const ok = write(png, info);
    png_destroy_write_struct(&png, &info);
    return ok;
}

static bool read_opaque_spot_plane(Stream *stream, GfxImageColorMap *map, int width, int height, std::string &bytes);

/**
 * \brief Creates an <image> element containing the given ImageStream as a PNG
 *
 */
Inkscape::XML::Node *SvgBuilder::_createImage(Stream *str, int width, int height,
                                              GfxImageColorMap *color_map, bool interpolate,
                                              int *mask_colors, bool alpha_only,
                                              bool invert_alpha, std::string own_alpha, std::string own) {

    if (!str || width <= 0 || height <= 0 || (!color_map && !alpha_only)) return nullptr;
    auto const components = color_map ? color_map->getNumPixelComps() : 1;
    if (components <= 0 || width > std::numeric_limits<int>::max() / components ||
        std::size_t(width) > std::string{}.max_size() / height / 4) return nullptr;
    auto const pixels = std::size_t(width) * height;
    // A visible picture still has its own print samples while a group
    // mask is active. Only the artwork defining that mask is coverage.
    bool const visible = color_map && !alpha_only && !_insideSoftMask();
    if (visible) {
        auto *space = color_map->getColorSpace();
        if (space->getMode() == csIndexed) space = static_cast<GfxIndexedColorSpace *>(space)->getBase();
        auto const mode = space->getMode();
        _cmyk_picture = _cmyk_picture || mode == csDeviceCMYK || mode == csSeparation || mode == csDeviceN ||
                        (mode == csICCBased && space->getNComps() == 4);
    }

    // The PNG is RGB, for the screen. A CMYK or grey picture's own samples stay beside it for
    // print, as those of an .ai do: the ink amounts, and a grey picture on the black plate alone.
    // So does the ink of a picture printed in one.
    if (!own.empty() && alpha_only) return nullptr;
    bool const keyed16 = mask_colors && color_map && color_map->getBits() == 16;
    int const channels = visible && _embed_images && !_convert_colors ? own_channels(color_map) : 0;
    // Keep the unscaled eight-bit ink just as for a verified pair of ink
    // and coverage planes. Poppler still applies Decode to the preview.
    bool const opaque_spot = own.empty() && channels == 1 && !mask_colors && !invert_alpha && _is_top_level &&
                             read_opaque_spot_plane(str, color_map, width, height, own);
    bool const supplied = !own.empty();
    bool const coverage = alpha_only && !own_alpha.empty();
    bool const wide_coverage = coverage && color_map && color_map->getBits() == 16;
    if (coverage && (!color_map || components != 1 || own_alpha.size() != pixels * (wide_coverage ? 2 : 1))) {
        return nullptr;
    }
    bool const folded = !alpha_only && !own_alpha.empty();
    if (folded && !supplied) return nullptr;
    bool const straight_spot = opaque_spot || (folded && color_map->getColorSpace()->getMode() == csSeparation);
    double const spot_tint = straight_spot ? color_map->getDecodeHigh(0) : 1.0;
    auto exact = channels && !supplied && !mask_colors && !invert_alpha && _is_top_level
                     ? picture16_decode(str, color_map, channels, pixels) : std::nullopt;
    if (straight_spot && color_map->getBits() == 16) exact = Picture16Decode{1, spot_tint};
    bool const wide = supplied ? color_map->getBits() == 16
                               : exact && read_picture_plane(str, 2 * pixels * components, own);
    if (supplied) {
        auto const plane = pixels * (wide ? 2 : 1);
        if ((channels != 1 && channels != 4) || channels != components || mask_colors || invert_alpha ||
            own.size() != plane * channels || (folded && own_alpha.size() != plane)) return nullptr;
    } else if (channels && !wide) {
        // A short or overlong 16-bit stream keeps the ordinary preview path.
        own.clear();
        own.reserve(pixels * channels);
        if (mask_colors) own_alpha.reserve(pixels);
    }
    auto const reduced = channels && !wide && !supplied ? reduced_picture16_decode(color_map, channels) : std::nullopt;

    // All streams and C++ buffers stay outside libpng's error jump. Pictures
    // already read in full use the retained bytes below.
    std::optional<ImageStream> image_stream;
    if (keyed16) {
#if POPPLER_CHECK_VERSION(26, 0, 0)
        if (!str->rewind()) return nullptr;
#else
        str->reset();
#endif
    } else if (!supplied && !wide && !coverage) {
        image_stream.emplace(str, width, components, color_map ? color_map->getBits() : 1);
#if POPPLER_CHECK_VERSION(26, 0, 0)
        if (!image_stream->rewind()) {
            g_warning("ImageStream: Failed to rewind image stream");
            return nullptr;
        }
#else
        image_stream->reset();
#endif
    }

    auto close = scope_exit([&] {
        if (keyed16) str->close();
        if (image_stream) image_stream->close();
    });
    std::vector<guchar> png_buffer;
    std::unique_ptr<FILE, decltype(&std::fclose)> fp(nullptr, &std::fclose);
    std::unique_ptr<gchar, decltype(&g_free)> file_name(nullptr, &g_free);
    if (!_embed_images) {
        static int counter = 0;
        file_name.reset(g_strdup_printf("%s_img%d.png", _docname, counter++));
        fp.reset(fopen(file_name.get(), "wb"));
        if (!fp) return nullptr;
    }

    auto const mask_row = alpha_only && (!coverage || wide_coverage) ? width : 0;
    std::vector<unsigned char> single(keyed16 ? 2 * std::size_t(width) * components :
                                      wide || supplied ? width * components : mask_row);
    std::vector<unsigned int> rgb(alpha_only ? 0 : width);
    std::vector<bool> keyed(mask_colors ? width : 0);
    auto const written = write_picture_png([&](png_structp png_ptr, png_infop info_ptr) {
        if (_embed_images) {
            png_set_write_fn(png_ptr, &png_buffer, png_write_vector, nullptr);
        } else {
            png_init_io(png_ptr, fp.get());
        }

        if (!invert_alpha && !alpha_only) png_set_invert_alpha(png_ptr);
        png_set_IHDR(png_ptr, info_ptr, width, height, 8, alpha_only ? PNG_COLOR_TYPE_GRAY : PNG_COLOR_TYPE_RGB_ALPHA,
                     PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
        png_color_8 sig_bit{};
        sig_bit.red = sig_bit.green = sig_bit.blue = sig_bit.gray = sig_bit.alpha = 8;
        png_set_sBIT(png_ptr, info_ptr, &sig_bit);
        png_set_bgr(png_ptr);
        png_write_info(png_ptr, info_ptr);

        for (int y = 0; y < height; ++y) {
            auto const start = std::size_t(y) * width;
            if (coverage) {
                // The complete DeviceGray plane is coverage, not black ink.
                // Use its high bytes for display and keep the original below.
                if (wide_coverage) {
                    for (int x = 0; x < width; ++x) single[x] = static_cast<unsigned char>(own_alpha[2 * (start + x)]);
                    png_write_row(png_ptr, single.data());
                } else {
                    png_write_row(png_ptr, reinterpret_cast<png_bytep>(own_alpha.data() + start));
                }
                continue;
            }
            unsigned char *row;
            if (keyed16) {
                // Compare the original big-endian words. ImageStream drops the
                // low byte, which can turn a one-level key into 256 levels.
                // Compact the same row to its high bytes for the usual preview
                // and retained eight-bit colour, without reading past this row.
                row = single.data();
                if (!read_picture_bytes(str, row, single.size())) return false;
                for (int x = 0; x < width; ++x) {
                    bool in_range = true;
                    for (int c = 0; c < components; ++c) {
                        auto const i = std::size_t(x) * components + c;
                        int const v = 256 * row[2 * i] + row[2 * i + 1];
                        in_range = in_range && v >= mask_colors[2 * c] && v <= mask_colors[2 * c + 1];
                        row[i] = row[2 * i];
                    }
                    keyed[x] = in_range;
                }
            } else if (wide) {
                // Give Poppler the same high byte as ImageStream. It applies
                // Decode to the preview, leaving the print values untouched.
                row = single.data();
                for (int i = 0; i < width * components; ++i) {
                    row[i] = static_cast<unsigned char>(own[2 * (start * components + i)]);
                }
            } else if (supplied) {
                // Poppler can modify its input row. Keep straight ink even at
                // zero alpha. Only a separation tint runs opposite to TIFF grey.
                row = single.data();
                std::copy_n(own.data() + start * channels, width * channels, row);
                if (straight_spot) {
                    for (int x = 0; x < width; ++x) own[start + x] = char(255 - row[x]);
                }
            } else {
                row = image_stream->getLine();
                if (!row) return false;
            }
            if (alpha_only) {
                if (color_map) {
                    color_map->getGrayLine(row, single.data(), width);
                } else {
                    for (int x = 0; x < width; ++x) single[x] = (row[x] ^ int(invert_alpha)) ? 0 : 255;
                }
                png_write_row(png_ptr, single.data());
                continue;
            }

            if (channels && !supplied && !wide) {
                keep_own_samples(color_map, row, width, channels, reduced, own);
            }
            if (mask_colors && !keyed16) {
                // ISO 32000, 8.9.6.4. Test the input samples before getRGBLine applies Decode.
                int const step = color_map->getNumPixelComps();
                int const key_shift = std::max(0, color_map->getBits() - 8);
                for (int x = 0; x < width; ++x) {
                    bool in_range = true;
                    for (int i = 0; i < step && in_range; ++i) {
                        in_range = row[x * step + i] >= (mask_colors[2 * i] >> key_shift) &&
                                   row[x * step + i] <= (mask_colors[2 * i + 1] >> key_shift);
                    }
                    keyed[x] = in_range;
                }
            }
            color_map->getRGBLine(row, rgb.data(), width);
            if (folded || mask_colors) {
                for (int x = 0; x < width; ++x) {
                    // libpng inverts the high byte on output. TIFF keeps straight coverage.
                    unsigned const alpha = folded ? static_cast<unsigned char>(own_alpha[(start + x) * (wide ? 2 : 1)])
                                                  : (keyed[x] ? 0u : 255u);
                    rgb[x] = (rgb[x] & 0x00ffffffu) | ((255u - alpha) << 24);
                    if (mask_colors && channels) own_alpha.push_back(char(alpha));
                }
            }
            png_write_row(png_ptr, reinterpret_cast<png_bytep>(rgb.data()));
        }
        png_write_end(png_ptr, info_ptr);
        return true;
    });
    if (!written) return nullptr;

    // Create repr
    Inkscape::XML::Node *image_node = _xml_doc->createElement("svg:image");
    image_node->setAttributeSvgDouble("width", 1);
    image_node->setAttributeSvgDouble("height", 1);
    // SVG auto smooths on the canvas, but only optimizeQuality restores
    // /Interpolate true when this picture or coverage mask is printed again.
    image_node->setAttribute("style", interpolate ? "image-rendering:optimizeQuality" : "image-rendering:optimizeSpeed");

    // PS/PDF images are placed via a transformation matrix, no preserveAspectRatio used
    image_node->setAttribute("preserveAspectRatio", "none");

    // Create href
    if (_embed_images) {
        // Append format specification to the URI
        auto *base64String = g_base64_encode(png_buffer.data(), png_buffer.size());
        auto png_data = std::string("data:image/png;base64,") + base64String;
        g_free(base64String);
        image_node->setAttributeOrRemoveIfEmpty("xlink:href", png_data);
        auto *space = channels ? picture_ink(color_map) : nullptr;
        bool const calibrated = channels == 1 && !space && calibrated_gray_picture(color_map);
        auto const profile = calibrated ? gray_profile_bytes(color_map, _xref, *_gray_profile_budget) : std::string{};
        std::optional<std::string> tiff;
        if (wide_coverage) {
            tiff = device16_tiff(width, height, std::move(own_alpha), 1, 0);
        } else if (wide) {
            if (exact && exact->plate >= 0 && channels == 4) {
                // Poppler needed one tint per pixel for the preview.
                // Expand only the retained picture, already bounded as CMYK.
                std::string cmyk(pixels * 8, '\0');
                for (std::size_t i = 0; i < pixels; ++i) {
                    std::copy_n(own.data() + 2 * i, 2, cmyk.data() + 8 * i + 2 * exact->plate);
                }
                own = std::move(cmyk);
            }
            tiff = device16_tiff(width, height, std::move(own), channels, exact ? exact->inverted : 0,
                                 std::move(own_alpha), profile);
        } else if (calibrated) {
            tiff = gray_profile_tiff(width, height, own, own_alpha, profile);
        } else if (channels) {
            tiff = samples_tiff(width, height, own, channels, own_alpha);
        }
        if (tiff) {
            // A truncated or overlong plane used the reduced path and its
            // samples already include the Decode scale.
            double const strength = wide && exact ? exact->tint : spot_tint;
            auto const ink = space && process_plate(space) < 0 ? std::optional(_separationInk(space, strength)) : std::nullopt;
            RetainedSamples::keep(*image_node, *tiff, {reinterpret_cast<char const *>(png_buffer.data()), png_buffer.size()},
                                  ink ? &*ink : nullptr);
            if (calibrated) {
                RetainedSamples::mark_calibrated_gray(*image_node);
                if (!profile.empty()) RetainedSamples::bind_gray_icc(*image_node, *tiff);
            }
            // The ink is in the Swatches panel, as those of the shapes are.
            if (ink) SpotInk::ensure(_xml_doc, _doc->getDefs()->getRepr(), _doc, *ink, SpotInk::TintMatch::Precise);
        }
    } else {
        image_node->setAttribute("xlink:href", file_name.get());
    }

    if (visible && _is_top_level && !channels) {
        auto *space = picture_space(color_map);
        if (space->getMode() == csDeviceN && multi_ink_picture(*static_cast<GfxDeviceNColorSpace *>(space))) {
            if (!_warned_devicen_preview) {
                g_warning("%s", _("Some DeviceN pictures opened as RGB previews. Keep the original PDF to print the separate inks."));
                _warned_devicen_preview = true;
            }
            if (_embed_images) {
                // Bind only the advisory to this PNG. No retained print samples
                // or swatches can be reconstructed from the preview.
                image_node->setAttribute("proof:pdf-devicen-preview", RetainedSamples::fingerprint(
                    {reinterpret_cast<char const *>(png_buffer.data()), png_buffer.size()}));
            }
        }
    }
    return image_node;
}

/**
 * \brief Creates a <mask> with the specified width and height and adds to <defs>
 *  If we're not the top-level SvgBuilder, creates a <defs> too and adds the mask to it.
 * \return the created XML node
 */
Inkscape::XML::Node *SvgBuilder::_createMask(double width, double height) {
    Inkscape::XML::Node *mask_node = _xml_doc->createElement("svg:mask");
    mask_node->setAttribute("maskUnits", "userSpaceOnUse");
    mask_node->setAttributeSvgDouble("x", 0.0);
    mask_node->setAttributeSvgDouble("y", 0.0);
    mask_node->setAttributeSvgDouble("width", width);
    mask_node->setAttributeSvgDouble("height", height);
    // Append mask to defs
    if (_is_top_level) {
        _doc->getDefs()->getRepr()->appendChild(mask_node);
        Inkscape::GC::release(mask_node);
        return _doc->getDefs()->getRepr()->lastChild();
    } else {    // Work around for renderer bug when mask isn't defined in pattern
        static int mask_count = 0;
        gchar *mask_id = g_strdup_printf("_mask%d", mask_count++);
        mask_node->setAttribute("id", mask_id);
        g_free(mask_id);
        _doc->getDefs()->getRepr()->appendChild(mask_node);
        Inkscape::GC::release(mask_node);
        return mask_node;
    }
}

// PDF's nonstroking opacity (/ca) scales the painted image in addition to its
// own alpha. Leave pixel samples and separate masks intact. A transparency
// Form already moved its outer /ca to the group and reset this value to 1.
static void set_picture_opacity(Inkscape::XML::Node *node, GfxState *state)
{
    if (auto const opacity = state->getFillOpacity(); opacity != 1) {
        node->setAttributeSvgDouble("opacity", CLAMP(opacity, 0.0, 1.0));
    }
}

static bool unit_intervals(Object const &values, int channels);

// A mixed-depth soft mask prints as a separate luminosity Form. Read
// its plain gray image as numeric coverage again, including the low
// bytes that would be lost from an RGB preview. Leave other mask art
// (in particular calibrated gray, CMYK and ink pictures) on that preview.
static std::string read_gray_coverage(Stream *stream, GfxImageColorMap *map, int width, int height)
{
    if (!stream || !map || width <= 0 || height <= 0 || width > (1 << 25) / height ||
        dynamic_cast<EmbedStream *>(stream->getBaseStream()) || map->getColorSpace()->getMode() != csDeviceGray ||
        map->getNumPixelComps() != 1 || map->getDecodeLow(0) != 0 || map->getDecodeHigh(0) != 1 ||
        (map->getBits() != 8 && map->getBits() != 16)) return {};
    auto *dict = stream->getDict();
    if (!dict || !dict->lookup("Type").isName("XObject") || !dict->lookup("Subtype").isName("Image") ||
        !dict->lookup("ColorSpace").isName("DeviceGray") || !dict->hasKey("Length")) return {};
    auto const matches = [&](char const *key, int expected) {
        auto value = dict->lookup(key);
        return value.isInt() && value.getInt() == expected;
    };
    // Seven required keys and only the three optional ones checked here.
    if (!matches("Width", width) || !matches("Height", height) || !matches("BitsPerComponent", map->getBits()) ||
        dict->getLength() != 7 + dict->hasKey("Filter") + dict->hasKey("Interpolate") + dict->hasKey("Decode") ||
        (dict->hasKey("Filter") &&
         (!dict->lookup("Filter").isName("FlateDecode") || stream->getKind() != strFlate)) ||
        (dict->hasKey("Interpolate") && !dict->lookup("Interpolate").isBool()) ||
        (dict->hasKey("Decode") && !unit_intervals(dict->lookup("Decode"), 1))) return {};
    std::string coverage;
    if (!read_picture_plane(stream, std::size_t(width) * height * (map->getBits() / 8), coverage)) return {};
    return coverage;
}

void SvgBuilder::addImage(GfxState *state, Stream *str, int width, int height, GfxImageColorMap *color_map,
                          bool interpolate, int *mask_colors)
{
    std::string coverage;
    if (_is_top_level && _embed_images && !_convert_colors && !interpolate && !mask_colors &&
        _mask_groups.size() == 1 && _mask_groups.back().gray_coverage && _insideSoftMask()) {
        coverage = read_gray_coverage(str, color_map, width, height);
    }
    bool const alpha_only = !coverage.empty();
    auto *image_node = _createImage(str, width, height, color_map, interpolate, mask_colors,
                                    alpha_only, false, std::move(coverage));
    if (image_node) {
        set_picture_opacity(image_node, state);
        _setBlendMode(image_node, state);
        _setTransform(image_node, state, Geom::Affine(1.0, 0.0, 0.0, -1.0, 0.0, 1.0));
        _addToContainer(image_node);
        _setClipPath(image_node);
    }
}

void SvgBuilder::addImageMask(GfxState *state, Stream *str, int width, int height,
                              bool invert, bool interpolate) {
    if (width == 1 && height == 1) {
        // The high bit alone decides whether the whole rectangle paints.
        // Read just one decoded byte. An inline image shares its stream
        // with the following drawing commands.
#if POPPLER_CHECK_VERSION(26, 0, 0)
        if (!str->rewind()) return;
#else
        str->reset();
#endif
        int const sample = str->getChar();
        str->close();
        if (sample == EOF || (sample >= 0x80) != invert) return;
    }

    // Create a rectangle
    Inkscape::XML::Node *rect = _addToContainer("svg:rect");
    rect->setAttributeSvgDouble("x", 0.0);
    rect->setAttributeSvgDouble("y", 0.0);
    rect->setAttributeSvgDouble("width", 1.0);
    rect->setAttributeSvgDouble("height", 1.0);

    // Get current fill style and set it on the rectangle
    SPCSSAttr *css = sp_repr_css_attr_new();
    _setFillStyle(css, state, false);
    sp_repr_css_change(rect, css, "style");
    sp_repr_css_attr_unref(css);
    _setBlendMode(rect, state);
    _setTransform(rect, state, Geom::Affine(1.0, 0.0, 0.0, -1.0, 0.0, 1.0));
    _setClipPath(rect);

    // A painted single pixel already covers the rectangle.
    if ( width > 1 || height > 1 ) {
        Inkscape::XML::Node *mask_image_node =
            _createImage(str, width, height, nullptr, interpolate, nullptr, true, invert);
        if (mask_image_node) {
            // Create the mask
            Inkscape::XML::Node *mask_node = _createMask(1.0, 1.0);
            // Remove unnecessary transformation from the mask image
            mask_image_node->removeAttribute("transform");
            mask_node->appendChild(mask_image_node);
            Inkscape::GC::release(mask_image_node);
            gchar *mask_url = g_strdup_printf("url(#%s)", mask_node->attribute("id"));
            rect->setAttribute("mask", mask_url);
            g_free(mask_url);
        }
    }
}

void SvgBuilder::addMaskedImage(GfxState *state, Stream *str, int width, int height, GfxImageColorMap *color_map,
                                bool interpolate, Stream *mask_str, int mask_width, int mask_height, bool invert_mask,
                                bool mask_interpolate)
{
    Inkscape::XML::Node *mask_image_node = _createImage(mask_str, mask_width, mask_height,
                                          nullptr, mask_interpolate, nullptr, true, invert_mask);
    Inkscape::XML::Node *image_node = _createImage(str, width, height, color_map, interpolate, nullptr);
    if ( mask_image_node && image_node ) {
        // Create mask for the image
        Inkscape::XML::Node *mask_node = _createMask(1.0, 1.0);
        // Remove unnecessary transformation from the mask image
        mask_image_node->removeAttribute("transform");
        mask_node->appendChild(mask_image_node);
        // Scale the mask to the size of the image
        Geom::Affine mask_transform((double)width, 0.0, 0.0, (double)height, 0.0, 0.0);
        mask_node->setAttributeOrRemoveIfEmpty("maskTransform", sp_svg_transform_write(mask_transform));
        // Set mask and add image
        gchar *mask_url = g_strdup_printf("url(#%s)", mask_node->attribute("id"));
        image_node->setAttribute("mask", mask_url);
        g_free(mask_url);
        set_picture_opacity(image_node, state);
        _setBlendMode(image_node, state);
        _setTransform(image_node, state, Geom::Affine(1.0, 0.0, 0.0, -1.0, 0.0, 1.0));
        _addToContainer(image_node);
        _setClipPath(image_node);
    } else if (image_node) {
        Inkscape::GC::release(image_node);
    }
    if (mask_image_node) {
        Inkscape::GC::release(mask_image_node);
    }
}

static bool straight_spot_picture(GfxImageColorMap *map)
{
    return straight_separation(named_picture_ink(map));
}

// The exact straight CMYK calculator from build-styles.cpp::between_samples.
// Match the source bytes, not a few results of a possibly nonlinear function.
static bool straight_ink_calculator(Stream *stream)
{
    auto *dict = stream->getDict();
    if (!dict || dict->hasKey("F") || dict->hasKey("DP") || dict->hasKey("DecodeParms") ||
        (dict->hasKey("Filter") &&
         (!dict->lookup("Filter").isName("FlateDecode") || stream->getKind() != strFlate))) return false;
    auto type = dict->lookup("FunctionType");
    if (!type.isInt() || type.getInt() != 4) return false;
    auto const unit_pairs = [&](char const *key, int count) {
        auto values = dict->lookup(key);
        if (!values.isArray() || values.arrayGetLength() != count * 2) return false;
        for (int i = 0; i < count * 2; ++i) {
            auto value = values.arrayGet(i);
            if (!value.isNum() || value.getNum() != i % 2) return false;
        }
        return true;
    };
    if (!unit_pairs("Domain", 1) || !unit_pairs("Range", 4)) return false;

#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (!stream->rewind()) return false;
#else
    stream->reset();
#endif
    auto close = scope_exit([&] { stream->close(); });
    std::array<char, 128> bytes;
    std::size_t size = 0;
    for (int c = stream->getChar(); c != EOF; c = stream->getChar()) {
        if (size == bytes.size()) return false;
        bytes[size++] = char(c);
    }
    std::string_view code(bytes.data(), size);
    auto const take = [&](std::string_view token) {
        if (!code.starts_with(token)) return false;
        code.remove_prefix(token.size());
        return true;
    };
    if (!take("{ ")) return false;
    for (int c = 0; c < 4; ++c) {
        if (c < 3 && !take("dup ")) return false;
        auto const scale = code.substr(0, code.find(' '));
        // calculator_number writes 0, 1 or at most six decimal places,
        // stripping trailing zeroes. No offset, branch or extra operator.
        if (scale != "0" && scale != "1" &&
            !(scale.starts_with("0.") && scale.size() >= 3 && scale.size() <= 8 && scale.back() != '0' &&
              scale.find_first_not_of("0123456789", 2) == std::string_view::npos)) return false;
        code.remove_prefix(scale.size());
        if (!take(c < 3 ? " mul 0 add exch " : " mul 0 add }")) return false;
    }
    return code.empty();
}

static bool straight_direct_spot_picture(GfxImageColorMap *map, Dict *dict)
{
    auto *ink = named_picture_ink(map);
    if (!dict || !ink || ink->getAlt()->getMode() != csDeviceCMYK) return false;
    auto space = dict->lookup("ColorSpace");
    if (!space.isArray() || space.arrayGetLength() != 4 || !space.arrayGet(0).isName("Separation") ||
        !space.arrayGet(1).isName(ink->getName()->toStr().c_str()) ||
        !space.arrayGet(2).isName("DeviceCMYK")) return false;
    auto *func = ink->getFunc();
    if (!func || func->getInputSize() != 1 || func->getOutputSize() != 4) return false;
    if (func->getType() == _POPPLER_FUNCTION_TYPE_EXPONENTIAL) return straight_spot_picture(map);
    if (!func->getHasRange()) return false;
    auto calculator = space.arrayGet(3);
    if (!calculator.isStream()) return false;
    if (map->getBits() == 8) {
        auto *fn = calculator.getStream()->getDict();
        if (!fn || fn->getLength() != 5 || !fn->hasKey("Length") || !fn->lookup("Filter").isName("FlateDecode")) {
            return false;
        }
    }
    return straight_ink_calculator(calculator.getStream());
}

// The eight-bit pictures spliced into PROOF's PDF by placed-pages.cpp
// use a PNG predictor on the ink and optional coverage planes.
enum class SpotPlane { Opaque, Masked, Coverage };

static bool printed_spot_plane(Stream *stream, int width, int height, SpotPlane plane, bool decoded_tint)
{
    auto *dict = stream->getDict();
    if (!dict) return false;
    bool const hint_present = dict->hasKey("Interpolate");
    bool const masked = plane == SpotPlane::Masked;
    if (dict->getLength() != 9 + int(hint_present) + int(masked) + int(decoded_tint) ||
        dict->hasKey("Decode") != decoded_tint || dict->hasKey("SMask") != masked ||
        dynamic_cast<EmbedStream *>(stream->getBaseStream()) ||
        stream->getKind() != strFlate || !dict->lookup("Filter").isName("FlateDecode") ||
        !dict->lookup("Type").isName("XObject") || !dict->lookup("Subtype").isName("Image")) return false;
    auto const integer = [](Dict *d, char const *key, int expected) {
        auto value = d->lookup(key);
        return value.isInt() && value.getInt() == expected;
    };
    auto hint = dict->lookup("Interpolate"), length = dict->lookup("Length"), params = dict->lookup("DecodeParms");
    // A standalone plane is independent of a coverage grid. For a pair,
    // both planes must use nearest sampling, the PDF default.
    if ((hint_present && (!hint.isBool() || (plane != SpotPlane::Opaque && hint.getBool()))) ||
        !length.isInt() || length.getInt() <= 0 ||
        !integer(dict, "Width", width) || !integer(dict, "Height", height) || !integer(dict, "BitsPerComponent", 8) ||
        !params.isDict() || params.dictGetLength() != 4 || !integer(params.getDict(), "Predictor", 15) ||
        !integer(params.getDict(), "Colors", 1) || !integer(params.getDict(), "Columns", width) ||
        !integer(params.getDict(), "BitsPerComponent", 8)) return false;
    return plane == SpotPlane::Coverage ? dict->lookup("ColorSpace").isName("DeviceGray") : dict->hasKey("ColorSpace");
}

// Read after Flate but before predictor expansion. A predictor can pad
// a short final row. Only packed_samples()'s Sub, Up and Paeth are used.
static bool read_printed_spot_plane(Stream *stream, int width, int height, std::string &bytes)
{
#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (!stream->rewind()) return false;
#else
    stream->reset();
#endif
    auto close = scope_exit([&] { stream->close(); });
    bytes.resize(std::size_t(width) * height);
    auto *samples = reinterpret_cast<unsigned char *>(bytes.data());
    for (int y = 0; y < height; ++y) {
        int const filter = stream->getRawChar();
        if (filter != 1 && filter != 2 && filter != 4) return false;
        auto *row = samples + std::size_t(y) * width;
        for (int x = 0; x < width; ++x) {
            int const delta = stream->getRawChar();
            if (delta == EOF) return false;
            int const a = x ? row[x - 1] : 0, b = y ? row[x - width] : 0;
            int guess = filter == 1 ? a : b;
            if (filter == 4) {
                int const c = x && y ? row[x - width - 1] : 0;
                int const p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            row[x] = static_cast<unsigned char>(delta + guess);
        }
    }
    return stream->getRawChar() == EOF;
}

static bool read_opaque_spot_plane(Stream *stream, GfxImageColorMap *map, int width, int height, std::string &bytes)
{
    if (map->getBits() != 8 || map->getNumPixelComps() != 1 || map->getColorSpace()->getMode() != csSeparation ||
        width > (1 << 25) / height || map->getDecodeLow(0) != 0 ||
        !(0 <= map->getDecodeHigh(0) && map->getDecodeHigh(0) < 1) ||
        !printed_spot_plane(stream, width, height, SpotPlane::Opaque, true)) return false;
    auto *dict = stream->getDict();
    if (straight_spot_picture(map) || !straight_direct_spot_picture(map, dict)) return false;
    auto decode = dict->lookup("Decode");
    if (!decode.isArray() || decode.arrayGetLength() != 2) return false;
    auto low = decode.arrayGet(0), high = decode.arrayGet(1);
    if (!low.isNum() || low.getNum() != 0 || !high.isNum() || high.getNum() != map->getDecodeHigh(0)) return false;

    std::string plane;
    if (!read_printed_spot_plane(stream, width, height, plane)) return false;
    bytes = std::move(plane);
    return true;
}

bool read_printed_spot_planes(Stream *picture, Stream *mask, int width, int height,
                              std::string &colour, std::string &alpha, bool decoded_tint)
{
    // The writer emits the same sampling hint on both planes, or neither
    // when the source picture has automatic sampling. Reject a partial pair.
    return printed_spot_plane(picture, width, height, SpotPlane::Masked, decoded_tint) &&
           printed_spot_plane(mask, width, height, SpotPlane::Coverage, false) &&
           picture->getDict()->hasKey("Interpolate") == mask->getDict()->hasKey("Interpolate") &&
           read_printed_spot_plane(mask, width, height, alpha) &&
           read_printed_spot_plane(picture, width, height, colour);
}

static bool unit_intervals(Object const &values, int channels)
{
    if (!values.isArray() || values.arrayGetLength() != 2 * channels) return false;
    for (int i = 0; i < 2 * channels; ++i) {
        auto value = values.arrayGet(i);
        if (!value.isNum() || value.getNum() != i % 2) return false;
    }
    return true;
}

// Only accept direct grey or process calibration. No remapping or clipping
// of the input levels before applying straight alpha.
static bool direct_picture_calibration(Dict *dict, GfxColorSpace *space)
{
    auto spec = dict->lookup("ColorSpace");
    if (!spec.isArray() || spec.arrayGetLength() != 2) return false;
    auto profile = spec.arrayGet(1);
    if (space->getMode() == csCalGray) {
        if (!spec.arrayGet(0).isName("CalGray") || !profile.isDict()) return false;
        // Check the actual dictionary as a parser may have supplied
        // defaults for malformed values.
        auto *info = profile.getDict();
        auto white = info->lookup("WhitePoint");
        if (!white.isArray() || white.arrayGetLength() != 3) return false;
        for (int i = 0; i < 3; ++i) {
            auto v = white.arrayGet(i);
            if (!v.isNum() || !std::isfinite(v.getNum()) || !(v.getNum() > 0) || (i == 1 && v.getNum() != 1)) return false;
        }
        if (info->hasKey("Gamma")) {
            auto gamma = info->lookup("Gamma");
            if (!gamma.isNum() || !std::isfinite(gamma.getNum()) || !(gamma.getNum() > 0)) return false;
        }
        if (info->hasKey("BlackPoint")) {
            auto black = info->lookup("BlackPoint");
            if (!black.isArray() || black.arrayGetLength() != 3) return false;
            for (int i = 0; i < 3; ++i) {
                auto v = black.arrayGet(i);
                if (!v.isNum() || v.getNum() != 0) return false;
            }
        }
        return true;
    }
    if (!spec.arrayGet(0).isName("ICCBased")) return false;
    if (!profile.isStream()) return false;
    auto *info = profile.getStream()->getDict();
    if (!info) return false;
    auto count = info->lookup("N");
    auto const channels = space->getNComps();
    return count.isInt() && count.getInt() == channels &&
           (!info->hasKey("Alternate") || info->lookup("Alternate").isName(channels == 1 ? "DeviceGray" : "DeviceCMYK")) &&
           (!info->hasKey("Range") || unit_intervals(info->lookup("Range"), channels));
}

// A PDF image's own /SMask shares its unit square. With identical pixel grids,
// no interpolation and no matte, its grey bytes are ordinary straight alpha.
// Leave independent mask artwork and unsupported encodings as SVG masks.
struct PicturePlanes {
    std::string colour;
    std::string alpha;
};

static std::optional<PicturePlanes> picture_planes(Stream *picture, GfxImageColorMap *map, Stream *mask,
                                                    GfxImageColorMap *coverage, int width, int height)
{
    // Stay within the native reader's limit for one image.
    if (!map || !coverage || width <= 0 || height <= 0 || width > (1 << 25) / height) return {};
    int const depth = map->getBits();
    int const mask_depth = coverage->getBits();
    if ((depth != 8 && depth != 16) || (mask_depth != 8 && mask_depth != 16)) return {};
    bool const wide = depth == 16 || mask_depth == 16;
    auto const plain = [](GfxImageColorMap *m, int components) {
        if (m->getNumPixelComps() != components) return false;
        for (int c = 0; c < components; ++c) {
            if (m->getDecodeLow(c) != 0 || m->getDecodeHigh(c) != 1) return false;
        }
        return true;
    };
    if (!plain(coverage, 1) || coverage->getColorSpace()->getMode() != csDeviceGray) return {};
    auto const mode = map->getColorSpace()->getMode();
    bool const cmyk = mode == csDeviceCMYK || picture_profile(map->getColorSpace(), 4);
    bool const calibrated = (mode == csICCBased && cmyk) ||
                            ((mode == csCalGray || mode == csICCBased) && calibrated_gray_picture(map));
    bool const wide_spot = wide && mode == csSeparation;
    bool const printed_spot = !wide && mode == csSeparation && !straight_spot_picture(map);
    if (wide_spot || printed_spot) {
        if (depth != mask_depth || map->getNumPixelComps() != 1 || map->getDecodeLow(0) != 0 ||
            !(0 <= map->getDecodeHigh(0) && map->getDecodeHigh(0) <= 1)) return {};
    } else {
        if (!plain(map, cmyk ? 4 : 1)) return {};
        if (!cmyk && !calibrated && mode != csDeviceGray && mode != csSeparation) return {};
    }
    // Bound all colour planes and coverage together to 64 MiB.
    auto const pixels = std::size_t(width) * height;
    if (pixels > (64u << 20) / ((cmyk ? 4 : 1) * (depth / 8) + mask_depth / 8)) return {};

    PicturePlanes planes;
    if (printed_spot) {
        auto *dict = picture->getDict();
        if (!straight_direct_spot_picture(map, dict)) return {};
        // placed-pages.cpp writes [0 t] only for a partial tint on the
        // picture. Verify the explicit pair as well as Poppler's mapping.
        auto const tint = map->getDecodeHigh(0);
        if (tint < 1) {
            auto decode = dict->lookup("Decode");
            if (!decode.isArray() || decode.arrayGetLength() != 2) return {};
            auto low = decode.arrayGet(0), high = decode.arrayGet(1);
            if (!low.isNum() || low.getNum() != 0 || !high.isNum() || high.getNum() != tint) return {};
        }
        if (!read_printed_spot_planes(picture, mask, width, height, planes.colour, planes.alpha, tint < 1)) return {};
        return planes;
    }

    for (auto *stream : {picture, mask}) {
        auto *dict = stream->getDict();
        if (!dict || dict->hasKey("Matte") || dict->hasKey("Mask") || dict->hasKey("ImageMask") ||
            dict->hasKey("IM") || dict->hasKey("SMaskInData") || (stream == mask && dict->hasKey("SMask"))) return {};
        // A reader can fall back to DeviceGray for an unusable profile.
        // Do not promote that fallback into an exact plain eight-bit pair.
        if (!wide && !cmyk && !calibrated && (stream == mask || mode == csDeviceGray)) {
            auto spec = dict->lookup("ColorSpace");
            if (spec.isArray() && spec.arrayGetLength() &&
                (spec.arrayGet(0).isName("ICCBased") || spec.arrayGet(0).isName("CalGray"))) return {};
        }
        if (cmyk || calibrated || wide) {
            // Only plain XObjects with explicit colour spaces. Leave predictors,
            // JPEG colour transforms and ambiguous aliases to the ordinary path.
            bool const gray = stream == mask || !cmyk;
            if ((wide || calibrated) && (dynamic_cast<EmbedStream *>(stream->getBaseStream()) ||
                                         dict->hasKey("W") || dict->hasKey("H"))) return {};
            if (!dict->lookup("Subtype").isName("Image") ||
                dict->hasKey("F") || dict->hasKey("DecodeParms") || dict->hasKey("DP") || dict->hasKey("D") ||
                dict->hasKey("CS") || dict->hasKey("I") || dict->hasKey("BPC") ||
                (dict->hasKey("Interpolate") && !dict->lookup("Interpolate").isBool()) ||
                (dict->hasKey("Filter") &&
                 (!dict->lookup("Filter").isName("FlateDecode") || stream->getKind() != strFlate))) return {};
            auto decode = dict->lookup("Decode");
            if (dict->hasKey("Decode")) {
                if (!decode.isArray() || decode.arrayGetLength() != (gray ? 2 : 8)) return {};
                if (calibrated && !unit_intervals(decode, gray ? 1 : 4)) return {};
                if (wide_spot && (!decode.arrayGet(0).isNum() || !decode.arrayGet(1).isNum())) return {};
            }
            if (calibrated && stream == picture) {
                if (!direct_picture_calibration(dict, map->getColorSpace())) return {};
            } else if (wide_spot && stream == picture) {
                if (!straight_direct_spot_picture(map, dict)) return {};
            } else if (!dict->lookup("ColorSpace").isName(gray ? "DeviceGray" : "DeviceCMYK")) return {};
        }
    }
    if (!read_picture_plane(mask, pixels * (mask_depth / 8), planes.alpha) ||
        !read_picture_plane(picture, pixels * (depth / 8) * (cmyk ? 4 : 1), planes.colour)) return {};
    return planes;
}

void SvgBuilder::addSoftMaskedImage(GfxState *state, Stream *str, int width, int height, GfxImageColorMap *color_map,
                                    bool interpolate, Stream *mask_str, int mask_width, int mask_height,
                                    GfxImageColorMap *mask_color_map, bool mask_interpolate)
{
    PicturePlanes separate;
    if (_is_top_level && _embed_images && !_convert_colors && !_insideSoftMask() && !interpolate &&
        !mask_interpolate && width == mask_width && height == mask_height) {
        auto planes = picture_planes(str, color_map, mask_str, mask_color_map, width, height);
        if (planes && color_map->getBits() != mask_color_map->getBits()) {
            // A single retained TIFF has one depth. Keep unlike depths as
            // separate images, including on reprint. Native masks still refuse.
            separate = std::move(*planes);
        } else if (planes) {
            auto *node = _createImage(str, width, height, color_map, interpolate, nullptr, false, false,
                                      std::move(planes->alpha), std::move(planes->colour));
            bool const spot = color_map->getColorSpace()->getMode() == csSeparation;
            if (node && node->attribute("proof:samples") && (!spot || node->attribute("proof:ink"))) {
                set_picture_opacity(node, state);
                _addToContainer(node);
                _setBlendMode(node, state);
                _setTransform(node, state, Geom::Affine(1.0, 0.0, 0.0, -1.0, 0.0, 1.0));
                _setClipPath(node);
                return;
            }
            if (node) Inkscape::GC::release(node);
        }
    }
    Inkscape::XML::Node *mask_image_node = _createImage(mask_str, mask_width, mask_height,
                                                        mask_color_map, mask_interpolate, nullptr,
                                                        true, false, std::move(separate.alpha));
    Inkscape::XML::Node *image_node = _createImage(str, width, height, color_map, interpolate, nullptr,
                                                   false, false, {}, std::move(separate.colour));
    if ( mask_image_node && image_node ) {
        // Create mask for the image
        Inkscape::XML::Node *mask_node = _createMask(1.0, 1.0);
        // Remove unnecessary transformation from the mask image
        mask_image_node->removeAttribute("transform");
        mask_node->appendChild(mask_image_node);
        // Set mask and add image
        gchar *mask_url = g_strdup_printf("url(#%s)", mask_node->attribute("id"));
        image_node->setAttribute("mask", mask_url);
        g_free(mask_url);
        set_picture_opacity(image_node, state);
        _addToContainer(image_node);
        _setBlendMode(image_node, state);
        _setTransform(image_node, state, Geom::Affine(1.0, 0.0, 0.0, -1.0, 0.0, 1.0));
        _setClipPath(image_node);
    } else if (image_node) {
        Inkscape::GC::release(image_node);
    }
    if (mask_image_node) {
        Inkscape::GC::release(mask_image_node);
    }
}

/**
 * Find the fill or stroke gradient we previously set on this node.
 */
Inkscape::XML::Node *SvgBuilder::_getGradientNode(Inkscape::XML::Node *node, bool is_fill)
{
    auto css = sp_repr_css_attr(node, "style");
    auto const id = try_extract_uri_id(css->attribute(is_fill ? "fill" : "stroke"));
    sp_repr_css_attr_unref(css);
    if (id) {
        if (auto obj = _doc->getObjectById(*id)) {
            auto const repr = obj->getRepr();
            if (g_strcmp0(repr->name(), "svg:linearGradient") == 0 || g_strcmp0(repr->name(), "svg:radialGradient") == 0) {
                return repr;
            }
        }
    }
    return nullptr;
}

bool SvgBuilder::_attrEqual(Inkscape::XML::Node *a, Inkscape::XML::Node *b, char const *attr)
{
    return g_strcmp0(a->attribute(attr), b->attribute(attr)) == 0;
}

/**
 * Take a constructed mask and decide how to apply it to the target.
 */
void SvgBuilder::applyOptionalMask(Inkscape::XML::Node *mask, Inkscape::XML::Node *target)
{
    // Merge transparency gradient back into real gradient if possible
    if (mask->childCount() == 1 && g_strcmp0(target->name(), "svg:path") == 0) {
        auto source = mask->firstChild();
        auto source_gr = _getGradientNode(source, true);
        auto target_gr = _getGradientNode(target, true);
        // Both objects have a gradient, try and merge them
        if (source_gr && target_gr && source_gr->childCount() == target_gr->childCount()) {
            // Equal gradient axes say nothing about the area the mask paints.
            // Dropping a narrower mask would expose the rest of the target.
            auto source_style = sp_repr_css_attr(source, "style");
            auto target_style = sp_repr_css_attr(target, "style");
            bool same_pos = g_strcmp0(source_gr->name(), target_gr->name()) == 0 &&
                            _attrEqual(source, target, "d") && _attrEqual(source, target, "transform") &&
                            _attrEqual(source_style, target_style, "fill-rule") && !source->attribute("mask") &&
                            source->getAttributeDouble("opacity", 1.0) == 1.0 &&
                            source_style->getAttributeDouble("fill-opacity", 1.0) == 1.0 &&
                            g_strcmp0(source_style->attribute("stroke"), "none") == 0 &&
                            g_strcmp0(target_style->attribute("stroke"), "none") == 0;
            sp_repr_css_attr_unref(source_style);
            sp_repr_css_attr_unref(target_style);
            if (same_pos && source->attribute("clip-path") && !_attrEqual(source, target, "clip-path")) {
                // A PDF form also clips to its BBox. Discard a separate clip
                // only when that rectangle contains the entire painted path.
                auto const id = try_extract_uri_id(source->attribute("clip-path"));
                auto const object = id ? _doc->getObjectById(*id) : nullptr;
                auto const clip = object ? object->getRepr() : nullptr;
                auto const path = clip && clip->childCount() == 1 ? clip->firstChild() : nullptr;
                same_pos = false;
                if (path && path->attribute("d") && !path->attribute("transform") && source->attribute("d")) {
                    auto const rect = check_simple_rect(sp_svg_read_pathv(path->attribute("d")));
                    same_pos = rect && rect->contains(sp_svg_read_pathv(source->attribute("d")).boundsExact());
                }
            }
            for (auto key : {"x1", "x2", "y1", "y2", "cx", "cy", "fx", "fy", "r", "fr",
                             "gradientTransform", "gradientUnits", "spreadMethod"}) {
                same_pos = same_pos && _attrEqual(source_gr, target_gr, key);
            }

            bool white_mask = false;
            auto colour_stop = target_gr->firstChild();
            for (auto source_st = source_gr->firstChild(); source_st != nullptr; source_st = source_st->next()) {
                // An independent mask can have the same stop count but a different curve.
                if (!_attrEqual(source_st, colour_stop, "offset") ||
                    !_attrEqual(source_st, colour_stop, "proof:gradient-midpoint")) {
                    same_pos = false;
                    break;
                }
                colour_stop = colour_stop->next();
                auto source_css = sp_repr_css_attr(source_st, "style");
                white_mask = white_mask or source_css->getAttributeDouble("stop-opacity") != 1.0;
                auto const white = g_strcmp0(source_css->attribute("stop-color"), "#ffffff") == 0;
                sp_repr_css_attr_unref(source_css);
                if (!white) {
                    white_mask = false;
                    break;
                }
            }

            if (same_pos && white_mask) {
                // We move the stop-opacity from the source to the target
                auto target_st = target_gr->firstChild();
                for (auto source_st = source_gr->firstChild(); source_st != nullptr; source_st = source_st->next()) {
                    auto target_css = sp_repr_css_attr(target_st, "style");
                    auto source_css = sp_repr_css_attr(source_st, "style");
                    sp_repr_css_set_property(target_css, "stop-opacity", source_css->attribute("stop-opacity"));
                    sp_repr_css_change(target_st, target_css, "style");
                    sp_repr_css_attr_unref(source_css);
                    sp_repr_css_attr_unref(target_css);
                    target_st = target_st->next();
                }
                // Remove mask and gradient xml objects
                mask->parent()->removeChild(mask);
                source_gr->parent()->removeChild(source_gr);
                return;
            }
        }
    }
    gchar *mask_url = g_strdup_printf("url(#%s)", mask->attribute("id"));
    target->setAttribute("mask", mask_url);
    g_free(mask_url);
}


/**
 * \brief Starts building a new transparency group
 */
void SvgBuilder::startGroup(GfxState *state, double *bbox, GfxColorSpace *blending_color_space, bool isolated,
                           bool knockout, bool for_softmask, bool plain_luminosity)
{
    if (_group_by == GroupBy::BY_XOBJECT || for_softmask) {
        // Push group node, but don't attach to previous container yet
        _pushContainer("svg:g");
    }

    if (for_softmask) {
        bool const gray_coverage = plain_luminosity && isolated && !knockout && blending_color_space &&
                                   (blending_color_space->getMode() == csDeviceGray ||
                                    blending_color_space->getMode() == csDeviceRGB);
        _mask_groups.push_back({state, gray_coverage});
        // Create a container for the mask
        _pushContainer(_createMask(1.0, 1.0));
    }

    // TODO: In the future we could use state to insert transforms
    // and then remove the inverse from the items added into the children
    // to reduce the transformational duplication.
}

void SvgBuilder::finishGroup(GfxState *state, bool for_softmask, bool layer_group)
{

    if (for_softmask) {
        // Create mask
        auto mask_node = _popContainer();
        applyOptionalMask(mask_node, _container);
    } else if (_group_by == GroupBy::BY_XOBJECT) {
        popGroup(state);
    } else if (layer_group) {
        if (_container == _layer_form_groups.back()) _popGroup();
        _layer_form_groups.pop_back();
    } else {
        while (!_alpha_objs.empty()) {
            auto node = _alpha_objs.back();
            auto orig = node->getAttributeDouble("opacity", 1.0);
            node->setAttributeSvgDouble("opacity", orig * _group_alpha);
            _alpha_objs.pop_back();
        }
        _group_alpha = 1.0;
    }
}

void SvgBuilder::popGroup(GfxState *state)
{
    // Restore node stack
    auto parent = _popContainer();

    // Keep a Form's blend or isolation even for just one blending child.
    // The merge below drops styles.
    if (parent->childCount() == 1 && !parent->attribute("style")) {
        // Merge this opacity and remove unnecessary group
        auto child = parent->firstChild();

        // A second clip on the same node would replace the first. Keep
        // both coordinate systems and fill rules by keeping the wrapper.
        bool const two_clips = child->attribute("clip-path") &&
                               (parent->attribute("clip-path") || _clip_history->hasClipPath() || _clip_text);
        if (!two_clips && !(child->attribute("mask") && parent->attribute("mask"))) {
            auto orig = child->getAttributeDouble("opacity", 1.0);
            auto grp = parent->getAttributeDouble("opacity", 1.0);
            child->setAttributeSvgDouble("opacity", orig * grp);

            // compound the transforms
            Geom::Affine grp_tr;
            Geom::Affine child_tr;
            sp_svg_transform_read(child->attribute("transform"), &child_tr);
            if (sp_svg_transform_read(parent->attribute("transform"), &grp_tr)) {
                child_tr *= grp_tr;
                child->setAttribute("transform", sp_svg_transform_write(child_tr));
            }

            // if the parent has a mask, apply it to the child
            if (auto mask_id = try_extract_uri_id(parent->attribute("mask"))) {
                if (auto obj = _doc->getObjectById(*mask_id)) {
                    auto mask_node = obj->getRepr();
                    applyOptionalMask(obj->getRepr(), child);
                    // if the child has a transform, undo it on the mask children
                    if (child_tr != Geom::identity()) {
                        for (auto m_child = mask_node->firstChild(); m_child != nullptr; m_child = m_child->next()) {
                            Geom::Affine mask_tr;
                            sp_svg_transform_read(m_child->attribute("transform"), &mask_tr);
                            mask_tr *= child_tr.inverse();
                            m_child->setAttribute("transform", sp_svg_transform_write(mask_tr));
                        }
                    }
                }
            }
            // this really shouldn't happen, as we haven't set the clip path on the parent yet
            if (auto clip = parent->attribute("clip-path")) {
                if (child->attribute("clip-path")) {
                    g_warning("Discarding group clipping path");
                } else {
                    child->setAttribute("clip-path", clip);
                }
            }

            // This duplicate child will get applied in the place of the group
            parent->removeChild(child);
            Inkscape::GC::anchor(child);
            parent = child;
        }
    }

    // Add the parent to the last container
    _addToContainer(parent);
    _setClipPath(parent);
}

/**
 * Decide what to do for each font in the font list, with the given strategy.
 */
FontStrategies SvgBuilder::autoFontStrategies(FontStrategy s, FontList fonts)
{
    FontStrategies ret;
    for (auto font : *fonts.get()) {
        int id = font.first->getID()->num;
        bool found = font.second.found;
        switch (s) {
            case FontStrategy::RENDER_ALL:
                ret[id] = FontFallback::AS_SHAPES;
                break;
            case FontStrategy::DELETE_ALL:
                ret[id] = FontFallback::DELETE_TEXT;
                break;
            case FontStrategy::RENDER_MISSING:
                ret[id] = found ? FontFallback::AS_TEXT : FontFallback::AS_SHAPES;
                break;
            case FontStrategy::SUBSTITUTE_MISSING:
                ret[id] = found ? FontFallback::AS_TEXT : FontFallback::AS_SUB;
                break;
            case FontStrategy::KEEP_MISSING:
                ret[id] = FontFallback::AS_TEXT;
                break;
            case FontStrategy::DELETE_MISSING:
                ret[id] = found ? FontFallback::AS_TEXT : FontFallback::DELETE_TEXT;
                break;
        }
    }
    return ret;
}
} } } /* namespace Inkscape, Extension, Internal */

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4 :

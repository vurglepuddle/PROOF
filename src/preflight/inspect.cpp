// SPDX-License-Identifier: GPL-2.0-or-later
/** On-demand inspection of the current drawing at its intended print size. */
#include "report.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "bleed.h"
#include "display/cairo-utils.h"
#include "display/cmyk-tiff-peak.h"
#include "display/retained-samples.h"
#include "document.h"
#include "extension/internal/pdfoutput/page-bleed.h"
#include "object/fillable-path.h"
#include "object/knockout.h"
#include "object/sp-clippath.h"
#include "object/sp-flowtext.h"
#include "object/sp-image.h"
#include "object/sp-item-group.h"
#include "object/sp-marker.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "object/nested-root.h"
#include "object/sp-shape.h"
#include "object/sp-symbol.h"
#include "object/sp-text.h"
#include "object/sp-use.h"
#include "page-manager.h"
#include "paint.h"
#include "picture.h"
#include "style.h"
#include "text.h"
#include "stroke.h"
#include "xml/node.h"

namespace Inkscape::Preflight {
namespace {

// Limits apply to the expanded tree, not just the number of SVG elements.
// No resource limit can turn into a successful check.
constexpr unsigned max_pages = 4096;
constexpr unsigned max_depth = 128;
constexpr std::size_t max_items = 200000;
constexpr std::size_t max_page_tests = 4000000;
constexpr std::size_t max_findings = 5000;
constexpr std::size_t max_spots = 256;
constexpr std::size_t max_spot_pages = 5000;
constexpr std::size_t max_spot_name_bytes = 64 * 1024;
using SpotSet = std::bitset<max_spots>;

struct Sheet {
    Geom::Rect trim;
    Geom::Rect media;
    std::optional<std::size_t> bleed_finding;
};

std::string name_of(SPObject const &object)
{
    auto id = object.getId();
    // The shadow tree has no independent XML IDs.
    if (!id) id = object.getAttribute("id");
    return id ? id : "";
}

bool finite(Geom::Rect const &box)
{
    return std::isfinite(box.left()) && std::isfinite(box.right()) &&
           std::isfinite(box.top()) && std::isfinite(box.bottom());
}

bool intersects(Geom::Rect const &a, Geom::Rect const &b)
{
    return a.left() < b.right() && a.top() < b.bottom() &&
           b.left() < a.right() && b.top() < a.bottom();
}

struct PictureBounds {
    Geom::Rect local;
    Geom::Rect extent;
    bool oblique;
};

bool oblique_axes(Geom::Affine const &matrix)
{
    return (matrix[0] != 0 && matrix[1] != 0) || (matrix[2] != 0 && matrix[3] != 0);
}

// SPImage's visual bounds include empty margins. The PDF paints only the
// fitted raster inside its viewport. Clip in local space before transforming
// the rectangle, leaving the original pixel spacing for the resolution check.
std::optional<PictureBounds> fitted_picture(SPImage const &image, PictureInspection const &info,
                                            Geom::Affine const &matrix)
{
    if (!info.resolution || !info.issues.empty() || info.model == PictureModel::Unknown) return {};
    auto const viewport = image.geometricBounds();
    auto fitted = image.get_paintbox(info.resolution->width, info.resolution->height, viewport);
    bool const oblique = oblique_axes(matrix);
    if (!viewport || !fitted || !finite(*fitted) || (!oblique && fitted->contains(*viewport))) return {};
    fitted.intersectWith(viewport);
    if (!fitted) return {};
    auto const extent = *fitted * matrix;
    if (!finite(extent) || extent.hasZeroArea(0)) return {};
    return PictureBounds{*fitted, extent, oblique};
}

struct ObliqueViewport {
    Geom::Rect box;
    Geom::Affine frame;
};

// A knockout can change where two different children paint. Share the
// walk's page, instance and clip decisions, even for a child with many
// leaves. A null first child means we have already reported this page.
struct Knockout {
    Knockout *outer;
    SPItem const &group;
    SPItem const &placement;
    SPItem const *child = nullptr;
    std::unordered_map<unsigned, SPItem const *> first;
};

// The nearest group isolated by opacity alone may behave differently in
// Illustrator. Once an inner blend reaches it, follow that blend's whole
// subtree to find the pages it paints, including when the blend is on a
// group. A further opacity boundary can also have a blend of its own.
struct BlendGroup {
    BlendGroup *outer;
    SPItem const &group;
    SPItem const &placement;
    std::unordered_set<unsigned> pages;
};

struct Location {
    SPItem const *instance = nullptr;
    SPStyle const *context = nullptr;
    Geom::OptRect clip;
    ObliqueViewport const *viewport = nullptr;
    bool effects = false;
    Knockout *knockout = nullptr;
    BlendGroup *opacity_group = nullptr;
    BlendGroup *blending = nullptr;
};

// Scan only opaque retained CMYK samples that SPImage has already verified.
// Charge both failed and successful attempts. Clones share the source XML
// but have separate SPImage instances and separate placement checks.
class PicturePeaks {
    std::size_t encoded_left = 64u << 20;
    std::size_t pixels_left = 32u << 20;
    std::unordered_map<XML::Node const *, std::optional<double>> peaks;

    std::optional<double> scan(XML::Node const &node, PictureResolution const &r)
    {
        if (r.width <= 0 || r.height <= 0 || unsigned(r.width) > MAX_CMYK_TIFF_DIMENSION ||
            unsigned(r.height) > MAX_CMYK_TIFF_DIMENSION) return {};
        auto const pixels = std::size_t(r.width) * r.height;
        if (pixels > MAX_CMYK_TIFF_PIXELS || pixels > pixels_left) return {};
        // RetainedSamples::keep writes this exact prefix. Never open a URL,
        // decode the display PNG, or allocate from unbounded attribute text.
        auto data = node.attribute("proof:samples");
        constexpr std::string_view prefix = "data:image/tiff;base64,";
        if (!data || std::strncmp(data, prefix.data(), prefix.size()) != 0) return {};
        data += prefix.size();
        auto const cap = std::min(encoded_left, (MAX_CMYK_TIFF_BYTES + 2) / 3 * 4);
        std::size_t length = 0;
        while (length < cap && data[length]) ++length;
        encoded_left -= length;
        if (!length || data[length] || length % 4) return {};
        pixels_left -= pixels;
        gsize bytes = 0;
        std::unique_ptr<guchar, decltype(&g_free)> decoded(g_base64_decode(data, &bytes), g_free);
        if (!decoded) return {};
        return cmyk_tiff_peak({reinterpret_cast<char const *>(decoded.get()), bytes}, r.width, r.height);
    }

public:
    std::optional<double> maximum(SPImage const &image, PictureInspection const &info)
    {
        auto node = image.getRepr();
        if (!node || !info.resolution || !info.issues.empty() || image.isInMask() ||
            image.retainedState() != SPImage::RetainedState::CMYK) return {};
        auto [entry, fresh] = peaks.try_emplace(node);
        if (fresh) entry->second = scan(*node, *info.resolution);
        return entry->second;
    }
};

struct Capture {
    Report result;
    PaintInspector paints;
    PicturePeaks picture_peaks;
    std::unordered_map<XML::Node const *, bool> devicen_previews;
    TextFrameCache frames;
    std::vector<Sheet> sheets;
    std::size_t items = 0;
    std::size_t page_tests = 0;
    std::unordered_map<Ink::InkId, std::size_t> spot_columns;
    std::vector<SpotSet> page_spots;
    std::size_t spot_name_bytes = 0, spot_pages = 0;
    bool spot_pages_full = false;

    // Read the bytes already displayed, once per shared source. Replacing
    // an image, even with one of the same dimensions, ends the warning.
    bool devicen_preview(SPImage const &image, PictureInspection const &info)
    {
        auto const *node = image.getRepr();
        auto const key = node ? node->attribute("proof:pdf-devicen-preview") : nullptr;
        if (!key || !*key || info.linked || !image.pixbuf || image.missing || image.isInMask() ||
            image.retainedState() != SPImage::RetainedState::Absent) return false;
        auto [entry, fresh] = devicen_previews.try_emplace(node);
        if (fresh) {
            gsize length = 0;
            std::string mime;
            auto const *bytes = image.pixbuf->getMimeData(length, mime);
            entry->second = bytes && length && mime == "image/png" &&
                RetainedSamples::fingerprint({reinterpret_cast<char const *>(bytes), length}) == key;
        }
        return entry->second;
    }

    explicit Capture(SPDocument &doc, Policy const &policy)
        : paints(doc, policy.maximum_cmyk_percent > 0)
    {
        result.policy = policy;
        // Reading a bare SVG must not enable pages or add a named view.
        auto const &pages = doc.getPageManager().getPages();
        if (pages.empty()) {
            Geom::Rect const viewport(Geom::Point(0, 0), doc.getDimensions());
            page(viewport, viewport);
        } else {
            // SPPage scales the view's user coordinates. Item bounds also
            // include the root viewBox offset. Match the PDF export copy's
            // origin adjustment here without changing the source drawing.
            auto const &root = *doc.getRoot();
            auto const offset = root.viewBox_set
                ? -root.viewBox.min() * root.c2p.withoutTranslation() : Geom::Point(0, 0);
            auto const shift = Geom::Translate(offset);
            for (auto page_obj : pages) {
                if (sheets.size() == max_pages) {
                    stop();
                    break;
                }
                page(page_obj->getDocumentRect() * shift, page_obj->getDocumentBleed() * shift);
            }
        }
    }

    void stop()
    {
        if (!result.truncated) {
            result.truncated = true;
            result.findings.push_back({Rule::Limits, Severity::NotChecked});
        }
    }

    // Compact only the inks actually used. Ink IDs are local to this
    // capture and may be large in a document with many unused swatches.
    void add_spot(SpotSet &placement, Ink::InkId id)
    {
        if (spot_pages_full || id < Ink::FirstSpot) return;
        if (auto const it = spot_columns.find(id); it != spot_columns.end()) {
            placement.set(it->second);
            return;
        }
        auto const inks = paints.inks().inks();
        if (id >= inks.size() || inks[id].process) return;
        auto const bytes = inks[id].name.size();
        if (spot_columns.size() == max_spots || bytes > max_spot_name_bytes - spot_name_bytes) {
            result.spot_inks_truncated = true;
            return;
        }
        auto const column = spot_columns.size();
        spot_columns.emplace(id, column);
        spot_name_bytes += bytes;
        placement.set(column);
    }

    // Use one small set per page, including page zero for unplaced art.
    // Repeated placements and ramps cost a fixed number of word operations
    // per page. Only a new (ink, page) pair consumes the inventory budget.
    void publish_spots(unsigned page, SpotSet const &placement)
    {
        if (spot_pages_full || placement.none()) return;
        if (page_spots.empty()) page_spots.resize(sheets.size() + 1);
        auto &seen = page_spots[page];
        auto const fresh = placement & ~seen;
        if (fresh.none()) return;
        auto const count = fresh.count();
        if (count <= max_spot_pages - spot_pages) {
            seen |= fresh;
            spot_pages += count;
            return;
        }
        // Keep the portion that fits. Ordinary findings still run to
        // their own limits even after the ink list is incomplete.
        for (std::size_t i = 0; i < spot_columns.size() && spot_pages < max_spot_pages; ++i) {
            if (fresh.test(i)) {
                seen.set(i);
                ++spot_pages;
            }
        }
        spot_pages_full = result.spot_inks_truncated = true;
    }

    void finish_spots()
    {
        if (page_spots.empty()) return;
        auto const inks = paints.inks().inks();
        for (auto const &[id, column] : spot_columns) {
            SpotUse use{inks[id].name, {}, page_spots[0].test(column)};
            for (unsigned page = 1; page < page_spots.size(); ++page) {
                if (page_spots[page].test(column)) use.pages.push_back(page);
            }
            if (use.unplaced || !use.pages.empty()) result.spot_inks.push_back(std::move(use));
        }
        std::ranges::sort(result.spot_inks, {}, &SpotUse::name);
    }

    void ink_definitions()
    {
        // Use the same snapshot as paint inspection. The exporter's ink
        // decisions include definitions in <defs>, even for an unused ink.
        // Report a group once, independent of page and clone counts.
        auto const &table = paints.inks();
        auto &rows = result.findings;
        for (auto const &conflict : table.conflicts()) {
            if (rows.size() >= max_findings) return stop();
            auto &row = rows.emplace_back(Finding{Rule::InkConflict, Severity::Warning});
            row.inks.push_back(table.inks()[conflict.ink].name);
            for (auto const &def : conflict.seen) row.definitions.push_back(def.carrier);
        }
        for (auto const &group : table.near_duplicates()) {
            Finding row{Rule::SimilarInkNames, Severity::Warning};
            for (auto id : group) {
                auto const &ink = table.inks()[id];
                // A broken alternate alone is not evidence of another plate.
                if (ink.canonical || ink.process) row.inks.push_back(ink.name);
            }
            if (row.inks.size() < 2) continue;
            if (rows.size() >= max_findings) return stop();
            rows.push_back(std::move(row));
        }
        std::unordered_set<std::string_view> seen;
        for (auto const &problem : table.problems()) {
            if (!seen.insert(problem.carrier).second) continue;
            if (rows.size() >= max_findings) return stop();
            auto &row = rows.emplace_back(Finding{Rule::InkDefinition, Severity::NotChecked});
            row.definitions.push_back(problem.carrier);
        }
    }

    void page(Geom::Rect trim, Geom::Rect saved)
    {
        auto const &policy = result.policy;
        auto const mm = policy.output_scale * (25.4 / 96);
        auto const w = trim.width() * mm, h = trim.height() * mm;
        // The PDF override is in physical points even on a scaled SVG or a bare viewport.
        auto const media = policy.include_page_bleed ? saved
            : Extension::Internal::PdfBuilder::PageBleed::expand(trim, policy.custom_bleed_pt);
        auto const good = finite(trim) && finite(saved) && saved.contains(trim) && finite(media) && media.contains(trim) &&
                          w > 0 && h > 0 && std::isfinite(w) && std::isfinite(h);
        if (!good) {
            result.findings.push_back({Rule::PageSize, Severity::Problem, {}, {},
                                      static_cast<unsigned>(sheets.size() + 1)});
        }
        auto const has_bleed = good && saved != trim;
        auto const included = good && media != trim;
        result.pages.push_back({good ? w : 0., good ? h : 0., has_bleed, included});
        sheets.push_back({trim, included ? media : trim, {}});
    }

    // Collect only the current leaf's results. A multi-page placement has
    // the same physical size on all of its pages and is measured just once.
    struct Leaf {
        Capture &capture;
        SPItem const &item;
        Location const &where;
        std::vector<Finding> rows;
        bool painted = false;
        std::optional<PaintInspection> shape_fill;
        bool check_text_margin = false;
        SpotSet spots{};

        void add(Rule rule, Severity severity = Severity::NotChecked,
                 std::optional<Measurement> value = {}, TextRun const *run = nullptr)
        {
            if (rows.size() >= max_findings) {
                capture.stop();
                return;
            }
            auto &f = rows.emplace_back();
            f.rule = rule;
            f.severity = severity;
            f.object = name_of(where.instance ? *where.instance : item);
            f.source = name_of(run && run->carrier ? *run->carrier : item);
            f.value = value;
            if (run && (rule == Rule::MissingFont || rule == Rule::FontSubstituted)) {
                f.requested_font = run->requested_family;
                f.actual_font = run->actual_family;
            }
        }

        void picture(SPImage const &image, PictureInspection const &info)
        {
            auto &report = capture.result;
            ++report.pictures;
            painted = true;
            for (auto issue : info.issues) {
                switch (issue) {
                    case PictureIssue::MissingLink: add(Rule::MissingLink, Severity::Problem); break;
                    case PictureIssue::BlockedLink: add(Rule::BlockedLink); break;
                    case PictureIssue::ChangedLink: add(Rule::ChangedLink, Severity::Warning); break;
                    case PictureIssue::Unreadable: add(Rule::UnreadablePicture, Severity::Problem); break;
                    case PictureIssue::StaleSamples: add(Rule::StaleSamples, Severity::Problem); break;
                    case PictureIssue::UnreadableSamples: add(Rule::UnreadableSamples, Severity::Problem); break;
                    case PictureIssue::ExtraChannels: add(Rule::ExtraPictureChannels, Severity::Problem); break;
                    case PictureIssue::OtherInks: add(Rule::UnsupportedPictureInks, Severity::Problem); break;
                    case PictureIssue::UnassessedContent: add(Rule::PictureContent); break;
                    case PictureIssue::InvalidPlacement: add(Rule::InvalidPlacement); break;
                }
            }
            if (info.model == PictureModel::RGB) {
                add(capture.devicen_preview(image, info) ? Rule::DeviceNPreview : Rule::RgbImage, Severity::Warning);
            }
            auto const limit = report.policy.maximum_cmyk_percent;
            if (limit > 0 && info.model == PictureModel::CMYK) {
                // The peak is a property of the original picture. It may
                // lie outside the visible part of a crop or an artboard.
                auto const peak = where.effects || where.clip || item.getClipObject()
                    ? std::nullopt : capture.picture_peaks.maximum(image, info);
                if (!peak) add(Rule::PictureCmykUnknown);
                else if (*peak > limit) add(Rule::HighCmykImage, Severity::Warning, Measurement{*peak, *peak, limit});
            }
            if (info.model == PictureModel::Unknown && info.issues.empty()) add(Rule::PictureColour);
            if (info.model == PictureModel::Spot) {
                ++report.spot_paints;
                if (auto id = capture.paints.inks().find(info.spot_name)) capture.add_spot(spots, *id);
            }
            // A picture sized to exactly the limit can read back just below it.
            // Lengths and matrices are saved with eight significant digits, so
            // 1000 px at 300 ppi become 84.666667 mm, or 299.999999 ppi. Allow
            // for several such roundings, well below what the report displays.
            constexpr double rounding = 1e-6;
            auto const minimum = report.policy.minimum_ppi;
            if (auto const &r = info.resolution; r && r->ppi_min < minimum * (1. - rounding)) {
                add(Rule::LowResolution, Severity::Warning, Measurement{r->ppi_min, r->ppi_max, minimum});
            }
        }

        void text_issue(TextIssue issue, TextRun const *run = nullptr)
        {
            switch (issue) {
                case TextIssue::MissingFont: add(Rule::MissingFont, Severity::Problem, {}, run); break;
                case TextIssue::FontSubstituted: add(Rule::FontSubstituted, Severity::Warning, {}, run); break;
                case TextIssue::MissingGlyph: add(Rule::MissingGlyph, Severity::Problem, {}, run); break;
                case TextIssue::Overset: add(Rule::Overset, Severity::Problem); break;
                case TextIssue::LayoutUnavailable: add(Rule::TextLayout); break;
                case TextIssue::SpanOpacity: add(Rule::TextSpanOpacity, Severity::NotChecked, {}, run); break;
                case TextIssue::PathDecoration: add(Rule::TextPathDecoration, Severity::Warning, {}, run); break;
                case TextIssue::PathDecorationGap: add(Rule::TextPathDecorationGap, Severity::Warning, {}, run); break;
                case TextIssue::InvalidPlacement: add(Rule::InvalidPlacement); break;
            }
        }

        bool text(Geom::Affine const &matrix)
        {
            auto &report = capture.result;
            auto const layout = inspect_text(item, matrix, report.policy.output_scale, &capture.frames);
            // A visible frame with no painted line can still report overset.
            if (layout.runs.empty() && (item.style->visibility.computed != SP_CSS_VISIBILITY_VISIBLE ||
                                        (layout.hidden_runs && layout.issues.empty()))) return false;
            ++report.text_objects;
            check_text_margin = report.policy.text_margin_mm > 0 && !where.effects;
            for (auto issue : layout.issues) text_issue(issue);
            for (auto const &run : layout.runs) {
                if (report.truncated) break;
                if (!run.carrier || !run.style) {
                    check_text_margin = false;
                    add(Rule::TextLayout);
                    continue;
                }
                // A coloured underline can be the only visible part of a
                // run. Its opacity issue still matters without glyph paint.
                bool const painted = !run.decoration_only && paint(*run.carrier, *run.style, matrix, &run);
                for (auto issue : run.issues) {
                    if (painted || issue == TextIssue::SpanOpacity || issue == TextIssue::PathDecoration ||
                        issue == TextIssue::PathDecorationGap) {
                        text_issue(issue, &run);
                    }
                }
                if (!painted) continue;
                if (check_text_margin) {
                    // The whole placement shares a box. Avoid attributing
                    // hidden or filtered spans to a neighbouring visible run.
                    auto const part = cast<SPItem>(run.carrier);
                    if (!run.em || !run.style->opacity.value || run.style->visibility.computed != SP_CSS_VISIBILITY_VISIBLE ||
                        run.style->getFilter() || (part && part->getMaskObject())) check_text_margin = false;
                }
                // Layout stores span sizes in float pixels. Allow for that one
                // rounding step at the threshold (e.g. 7 pt is 28/3 px).
                constexpr double rounding = std::numeric_limits<float>::epsilon() * .5;
                auto const limit = report.policy.minimum_em_pt;
                if (auto const &e = run.em; e && e->min_pt < limit * (1. - rounding)) {
                    add(Rule::SmallType, Severity::Warning, Measurement{e->min_pt, e->max_pt, limit}, &run);
                }
            }
            return true;
        }
        void stroke(Geom::Affine const &matrix)
        {
            auto const shape = cast<SPShape>(&item);
            if (!shape || where.effects) {
                add(Rule::StrokeUnknown);
                return;
            }
            auto const &policy = capture.result.policy;
            auto const pen = inspect_stroke(*shape, matrix, policy.output_scale);
            auto const limit = policy.minimum_line_pt;
            switch (pen.kind) {
                case StrokeKind::Absent: break;
                case StrokeKind::Hairline: add(Rule::Hairline, Severity::Warning); break;
                case StrokeKind::Unknown: add(Rule::StrokeUnknown); break;
                case StrokeKind::Bounded:
                    // The lower bound alone never proves a thin stroke.
                    // A tangent on a dash gap, or one hidden by a clip,
                    // cannot establish that a visible segment is thin.
                    if ((pen.dashed || where.clip || item.getClipObject()) && pen.low_pt < limit) {
                        add(Rule::StrokeUnknown);
                    } else if (pen.high_pt < limit) {
                        add(Rule::ThinStroke, Severity::Warning, Measurement{pen.low_pt, pen.high_pt, limit});
                    } else if (pen.low_pt < limit) {
                        add(Rule::UnevenStroke, Severity::NotChecked, Measurement{pen.low_pt, pen.high_pt, limit});
                    }
            }
        }

        bool paint(SPObject const &carrier, SPStyle const &style, Geom::Affine const &matrix,
                   TextRun const *run = nullptr, bool can_fill = true)
        {
            bool any = false;
            for (bool line : {false, true}) {
                if (!line && !can_fill) continue;
                auto const &p = line ? static_cast<SPIPaint const &>(style.stroke) : style.fill;
                if (line ? !style.stroke_opacity.value : !style.fill_opacity.value) continue;
                if (line && !style.stroke_extensions.hairline && style.stroke_width.computed < 1e-9) continue;
                auto source = &p;
                if (p.isContext()) {
                    if (!where.context) continue;
                    source = p.paintOrigin == SP_CSS_PAINT_ORIGIN_CONTEXT_STROKE
                           ? static_cast<SPIPaint const *>(&where.context->stroke) : &where.context->fill;
                }
                if (source->isColor() && source->getColor().getOpacity() == 0) continue;
                // A missing URL without a fallback also looks like none, and
                // inheritance can leave the declaration only on an ancestor.
                // Resolve it before skipping the absent paint. It warrants a
                // finding, but there is no ink or line width to count.
                auto colour = capture.paints.inspect(carrier, style, line, where.context);
                if (colour.incomplete) add(Rule::PaintUnknown, Severity::NotChecked, {}, run);
                if (source->isNone() || (colour.model == PaintModel::None && !colour.incomplete)) continue;
                any = painted = true;
                ++capture.result.paints;
                if (colour.has_spot) {
                    ++capture.result.spot_paints;
                    if (style.opacity.value && style.display.computed != SP_CSS_DISPLAY_NONE &&
                        style.visibility.computed == SP_CSS_VISIBILITY_VISIBLE) {
                        capture.result.spot_inks_truncated |= colour.spot_inks_truncated;
                        for (auto id : colour.spot_inks) capture.add_spot(spots, id);
                    }
                }
                if (colour.has_rgb) add(line ? Rule::RgbStroke : Rule::RgbFill, Severity::Warning, {}, run);
                // This compares a source colour before opacity or press conversion.
                // Allow for double rounding in the four-channel sum at the limit.
                auto const max_cmyk = capture.result.policy.maximum_cmyk_percent;
                auto const amount = colour.max_process_cmyk_percent;
                if (max_cmyk > 0 && amount - max_cmyk > 1e-10) {
                    add(line ? Rule::HighCmykStroke : Rule::HighCmykFill, Severity::Warning,
                        Measurement{amount, amount, max_cmyk}, run);
                }
                if (colour.white) {
                    auto flags = Ink::PaintResolver::instance_overprint(carrier);
                    if (line ? flags.stroke : flags.fill) add(Rule::WhiteOverprint, Severity::Warning, {}, run);
                }
                if (line) stroke(matrix);
                else if (!run) shape_fill = std::move(colour);
            }
            return any;
        }

        void merge_runs()
        {
            // Layout spans can split at line breaks or font fallback. Keep one
            // finding per source and rule, preserving the worst measurement.
            auto key = [](Finding const &f) { return std::tie(f.rule, f.source, f.requested_font, f.actual_font); };
            std::stable_sort(rows.begin(), rows.end(), [&](auto const &a, auto const &b) { return key(a) < key(b); });
            std::size_t n = 0;
            for (auto &row : rows) {
                if (n && key(row) == key(rows[n - 1])) {
                    auto &v = rows[n - 1].value;
                    if (v && row.value) {
                        v->low = std::min(v->low, row.value->low);
                        v->high = std::max(v->high, row.value->high);
                    }
                } else {
                    if (&row != &rows[n]) rows[n] = std::move(row);
                    ++n;
                }
            }
            rows.resize(n);
        }

        void publish(unsigned page, Geom::OptRect const &bounds)
        {
            auto &report = capture.result;
            capture.publish_spots(page, spots);
            for (auto const &row : rows) {
                if (report.findings.size() >= max_findings) return capture.stop();
                report.findings.push_back(row);
                report.findings.back().page = page;
            }
            if (page && bounds && painted) {
                for (auto *group = where.blending; group; group = group->outer) {
                    if (++capture.page_tests > max_page_tests) return capture.stop();
                    // The same leaf already reported the enclosing groups.
                    if (!group->pages.insert(page).second) break;
                    if (report.findings.size() >= max_findings) return capture.stop();
                    report.findings.push_back({Rule::GroupBlendIsolation, Severity::Warning,
                                               name_of(group->placement), name_of(group->group), page});
                }
                for (auto *k = where.knockout; k; k = k->outer) {
                    if (++capture.page_tests > max_page_tests) return capture.stop();
                    auto [it, fresh] = k->first.try_emplace(page, k->child);
                    if (fresh || !it->second || it->second == k->child) continue;
                    if (report.findings.size() >= max_findings) return capture.stop();
                    report.findings.push_back({Rule::KnockoutGroup, Severity::Warning, name_of(k->placement),
                                               name_of(k->group), page});
                    it->second = nullptr;
                }
                auto &sheet = capture.sheets[page - 1];
                auto const &info = report.pages[page - 1];
                // The trim, even on a sheet with full bleed. These are the
                // clipped layout bounds, not a witness of visible glyph ink.
                if (check_text_margin && info.width_mm > 0 && info.height_mm > 0) {
                    auto const &policy = report.policy;
                    if (auto const gap = text_near_trim(*bounds, sheet.trim, policy.output_scale, policy.text_margin_mm)) {
                        if (report.findings.size() >= max_findings) return capture.stop();
                        Finding finding{Rule::TextNearTrim, Severity::Warning, name_of(where.instance ? *where.instance : item),
                                        name_of(item), page, Measurement{gap->gap_mm, gap->gap_mm, policy.text_margin_mm}};
                        finding.edge = gap->edge;
                        report.findings.push_back(std::move(finding));
                    }
                }
                if (sheet.trim.contains(*bounds)) return;
                // A later, topmost fill may establish a crossing when an
                // earlier object supplied only a bounding-box question.
                auto const crosses = [&](std::optional<TrimEdge> side) {
                    return capture.sheets.size() == 1 && shape_fill &&
                           bleed_witness(item, item.i2doc_affine(), sheet.trim, *shape_fill, side).has_value();
                };
                bool crossing = false;
                std::optional<TrimEdge> edge;
                if (info.bleed_included) {
                    // A page may have bleed on only some sides. The witness must
                    // be on the same exposed edge, even for art across a corner.
                    auto const &t = sheet.trim;
                    auto const &m = sheet.media;
                    if (!intersects(t, *bounds)) return;
                    auto const check = [&](TrimEdge side, bool exposed) {
                        if (crossing || !exposed) return;
                        crossing = crosses(side);
                        if (crossing || !edge) edge = side;
                    };
                    check(TrimEdge::Top, m.top() == t.top() && bounds->top() < t.top());
                    check(TrimEdge::Right, m.right() == t.right() && bounds->right() > t.right());
                    check(TrimEdge::Bottom, m.bottom() == t.bottom() && bounds->bottom() > t.bottom());
                    check(TrimEdge::Left, m.left() == t.left() && bounds->left() < t.left());
                    if (!edge) return;
                } else {
                    crossing = crosses({});
                }
                if (sheet.bleed_finding && !crossing) return;
                Rule rule = crossing ? Rule::SolidCrossing : Rule::BleedQuestion;
                if (edge) rule = crossing ? Rule::SolidCrossingUnbledEdge : Rule::UnbledEdge;
                else if (info.bleed) rule = crossing ? Rule::SolidCrossingOmitted : Rule::BleedOmitted;
                Finding finding{rule, Severity::Warning, name_of(where.instance ? *where.instance : item),
                                name_of(item), page};
                finding.edge = edge;
                if (sheet.bleed_finding) {
                    report.findings[*sheet.bleed_finding] = std::move(finding);
                } else {
                    if (report.findings.size() >= max_findings) return capture.stop();
                    sheet.bleed_finding = report.findings.size();
                    report.findings.push_back(std::move(finding));
                }
            }
        }
    };

    void leaf(SPItem const &item, Location const &where, Geom::Affine const &matrix)
    {
        // A descendant span can explicitly override inherited visibility.
        bool const text = is<SPText>(&item) || is<SPFlowtext>(&item);
        if (!text && item.style->visibility.computed != SP_CSS_VISIBILITY_VISIBLE) return;
        auto bounds = item.visualBounds(matrix);
        if (bounds && !finite(*bounds)) bounds = {};
        bool clip_excludes_fill = false;
        if (bounds && where.clip) {
            bool const had_area = bounds->width() > 0 && bounds->height() > 0;
            bounds.intersectWith(where.clip);
            if (!bounds) return;
            // Closed bounds can touch along an edge or at a point. This
            // rules out an ordinary shape fill, but keep checking strokes
            // (including hairlines), effects and unresolved placements.
            clip_excludes_fill = had_area && !where.effects && finite(*where.clip) &&
                                 (bounds->width() == 0 || bounds->height() == 0);
        }
        std::vector<unsigned> pages;
        if (bounds) {
            if (page_tests + sheets.size() > max_page_tests) return stop();
            page_tests += sheets.size();
            for (unsigned i = 0; i < sheets.size(); ++i) {
                auto const &media = sheets[i].media;
                if (!intersects(*bounds, media)) continue;
                // The page can lie in an empty corner of a turned viewport's
                // outer box. Test the viewport axes with the same outward
                // rounding as a fitted picture. Keep uncertain placements.
                if (where.viewport && !where.effects) {
                    auto const part = *bounds & media;
                    if (part && !part->hasZeroArea(0) &&
                        misses_picture(where.viewport->box, where.viewport->frame, *part)) continue;
                }
                pages.push_back(i + 1);
            }
            if (pages.empty()) return;
        } else {
            // An overset text or unresolved use has no visible bounding box.
            // Don't discard the failure that accounts for the missing ink.
            if (item.getClipObject()) return;
            pages.push_back(0);
        }

        Leaf target{*this, item, where, {}, false, {}};
        if (auto image = cast<SPImage>(&item)) {
            // Check links only after rejecting off-page viewports. Effects
            // can paint beyond the fitted picture, so keep their full bounds.
            auto const info = inspect_picture(*image, matrix, result.policy.output_scale);
            if (bounds && !where.effects) {
                if (auto const fitted = fitted_picture(*image, info, matrix)) {
                    bounds.intersectWith(fitted->extent);
                    if (!bounds || bounds->hasZeroArea(0)) return;
                    if (page_tests + pages.size() > max_page_tests) return stop();
                    page_tests += pages.size();
                    std::erase_if(pages, [&](unsigned page) {
                        auto const &media = sheets[page - 1].media;
                        if (!intersects(*bounds, media)) return true;
                        if (!fitted->oblique) return false;
                        auto const part = *bounds & media;
                        return part && !part->contains(fitted->extent) && misses_picture(fitted->local, matrix, *part);
                    });
                    if (pages.empty()) return;
                }
            }
            target.picture(*image, info);
        } else if (text) {
            if (!target.text(matrix)) return;
        } else if (auto shape = cast<SPShape>(&item)) {
            if (!shape->curve() || shape->curve()->empty()) return;
            bool const can_fill = std::ranges::any_of(*shape->curve(), can_fill_subpath);
            target.paint(item, *item.style, matrix, nullptr, can_fill && !clip_excludes_fill);
            if (shape->hasMarkers()) target.add(Rule::Marker);
        } else if (is<SPUse>(&item)) {
            target.add(Rule::MissingSource, Severity::Problem);
        } else {
            target.add(Rule::UnknownItem);
        }
        if (where.effects) target.add(Rule::Effects);
        if (!target.painted && target.rows.empty()) return;
        ++result.placements;
        target.merge_runs();
        for (auto index : pages) {
            if (result.truncated) break;
            target.publish(index, bounds);
        }
    }

    void walk(SPItem const &item, Location where = {}, unsigned depth = 0)
    {
        if (depth > max_depth || ++items > max_items) return stop();
        if (!item.style || item.isHidden() || !item.style->opacity.value || is<SPMarker>(&item) ||
            (is<SPSymbol>(&item) && !item.cloned)) return;
        // The shadow tree supplies the instance's computed style. Its
        // i2doc_affine includes use offsets, fitted symbols and nested roots.
        auto const matrix = item.i2doc_affine();
        where.effects |= item.getMaskObject() || item.style->getFilter();
        auto const blends = item.style->mix_blend_mode.set && item.style->mix_blend_mode.value != SP_CSS_BLEND_NORMAL;
        if (blends && where.opacity_group) where.blending = where.opacity_group;
        if (auto use = cast<SPUse>(&item); use && !use->child) {
            leaf(item, where, matrix);
            return;
        }
        if (is<SPGroup>(&item) || is<SPUse>(&item)) {
            // Keep the nearest oblique viewport for the duration of the
            // recursive walk. All enclosing boxes still constrain the clip.
            std::optional<ObliqueViewport> oblique;
            if (auto const viewport = nested_viewport(item)) {
                if (viewport->hasZeroArea(0)) return;
                auto const frame = to_parent(item).inverse() * matrix;
                if (oblique_axes(frame)) where.viewport = &oblique.emplace(ObliqueViewport{*viewport, frame});
                auto const box = *viewport * frame;
                if (where.clip) where.clip.intersectWith(box);
                else where.clip = box;
                if (!where.clip) return;
            }
            if (auto clip = item.getClipObject()) {
                auto transform = matrix;
                if (auto const root = cast<SPRoot>(&item); root && root->parent) {
                    transform = root->c2p.inverse() * matrix;
                }
                if (clip->clippath_units()) {
                    auto const geometry = item.geometricBounds();
                    if (!geometry) return;
                    transform = Geom::Scale(geometry->dimensions()) * Geom::Translate(geometry->min()) * transform;
                }
                auto const box = clip->visualBounds(transform);
                if (!box) return;
                if (where.clip) where.clip.intersectWith(box);
                else where.clip = box;
                if (!where.clip) return;
            }
            if (is<SPUse>(&item)) {
                if (!where.instance) where.instance = &item;
                where.context = item.style;
            }
            // Mirror the PDF writer's is_isolated(). A clip alone does not
            // stop a blend. A group's own blend reaches the parent even
            // when its contents blend on an isolated backdrop.
            std::optional<BlendGroup> opacity_group;
            if (blends || item.style->isolation.value == SP_CSS_ISOLATION_ISOLATE ||
                item.getMaskObject() || item.isFiltered()) {
                where.opacity_group = nullptr;
            } else if (item.style->opacity.as_double() < 1.0) {
                where.opacity_group = &opacity_group.emplace(BlendGroup{
                    where.blending, item, where.instance ? *where.instance : item, {}});
            }
            std::optional<Knockout> knockout;
            if (auto group = cast<SPGroup>(&item); group && knockout_mode(*group) == KnockoutMode::Unsupported) {
                where.knockout = &knockout.emplace(Knockout{where.knockout, item, where.instance ? *where.instance : item});
            }
            for (auto const &child : item.children) {
                if (result.truncated) break;
                if (auto part = cast<SPItem>(&child)) {
                    if (knockout) knockout->child = part;
                    walk(*part, where, depth + 1);
                }
            }
        } else {
            leaf(item, where, matrix);
        }
    }
};

} // namespace

Report inspect(SPDocument &document, Policy const &policy)
{
    if (!policy.valid()) throw std::invalid_argument("Invalid preflight limits, scale or bleed amounts");
    document.ensureUpToDate();
    Capture scan(document, policy);
    if (!scan.result.truncated) scan.ink_definitions();
    if (!scan.result.truncated) scan.walk(*document.getRoot());
    scan.finish_spots();
    auto &rows = scan.result.findings;
    std::stable_sort(rows.begin(), rows.end(), [](auto const &a, auto const &b) {
        return std::tie(a.severity, a.rule, a.page) < std::tie(b.severity, b.rule, b.page);
    });
    return std::move(scan.result);
}

} // namespace Inkscape::Preflight

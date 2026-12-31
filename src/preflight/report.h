// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_REPORT_H
#define INKSCAPE_PREFLIGHT_REPORT_H

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

class SPDocument;

namespace Inkscape::Preflight {

/// Advisory limits in final physical units. No printer-specific limits are assumed.
struct Policy {
    double output_scale = 1;
    double minimum_ppi = 150;
    double minimum_em_pt = 6;
    double minimum_line_pt = 0.25;
    bool include_page_bleed = true;
    /// When document bleed is off, top, right, bottom and left in PDF points. All zero means trim only.
    std::array<double, 4> custom_bleed_pt{};
    /// Distance inside the trim for a live text bounds warning at final size. Zero disables it.
    double text_margin_mm = 0;
    /// Advisory maximum for one process colour before compositing. Whole percent, zero disables.
    double maximum_cmyk_percent = 0;

    bool uses_custom_bleed() const;
    bool valid() const;
};

enum class Severity { Problem, Warning, NotChecked };

/// Corresponds to each segment from trim.corner(i) to the next corner.
enum class TrimEdge : unsigned { Top, Right, Bottom, Left };

enum class Rule {
    RgbFill, RgbStroke, RgbImage, HighCmykFill, HighCmykStroke, WhiteOverprint, PaintUnknown, Effects, Marker,
    MissingLink, BlockedLink, ChangedLink, UnreadablePicture, StaleSamples, UnreadableSamples,
    PictureContent, PictureColour, LowResolution, InvalidPlacement, SmallType,
    MissingFont, FontSubstituted, MissingGlyph, Overset, TextLayout, TextNearTrim,
    ThinStroke, UnevenStroke, Hairline, StrokeUnknown, BleedQuestion, SolidCrossing,
    BleedOmitted, SolidCrossingOmitted, UnbledEdge, SolidCrossingUnbledEdge, InkConflict, SimilarInkNames, InkDefinition,
    UnknownItem, MissingSource, Limits, PageSize, TextSpanOpacity, HighCmykImage, PictureCmykUnknown,
    DeviceNPreview, TextPathDecoration, TextPathDecorationGap, KnockoutGroup, ExtraPictureChannels, UnsupportedPictureInks,
    GroupBlendIsolation
};

struct Measurement {
    double low;
    double high;
    double limit;
};

/// Owned data only. IDs point to the selectable instance and the source
/// within it. An empty ID is different from an object on the root page.
struct Finding {
    Rule rule;
    Severity severity;
    std::string object;
    std::string source;
    unsigned page = 0; ///< One-based. Zero if the placement could not be determined.
    std::optional<Measurement> value;
    std::string requested_font;
    std::string actual_font;
    // Document-wide ink findings can refer to swatches, stops and table
    // entries. Their labels need not be selectable canvas object IDs.
    std::vector<std::string> inks;
    std::vector<std::string> definitions;
    std::optional<TrimEdge> edge; ///< A side without bleed or the nearest trim edge for live text.
};

struct Page {
    double width_mm;
    double height_mm;
    bool bleed;          ///< The page has document bleed.
    bool bleed_included; ///< The checked output has bleed on at least one side.
};

/// A named spot seen in a source paint. This is not an exported plate list.
struct SpotUse {
    std::string name;
    std::vector<unsigned> pages; ///< One-based, sorted, without duplicates.
    bool unplaced = false; ///< At least one use could not be assigned to a page.
};

struct Report {
    Policy policy;
    std::vector<Page> pages;
    std::vector<Finding> findings;
    std::size_t placements = 0, pictures = 0, text_objects = 0, paints = 0, spot_paints = 0;
    bool truncated = false;
    std::vector<SpotUse> spot_inks;
    bool spot_inks_truncated = false;

    std::size_t count(Severity severity) const;
};

/// Call from the main thread. Inspects the current document at page size
/// and the supplied scale. No export, document edits or on-disk report.
Report inspect(SPDocument &document, Policy const &policy = {});

/// Stable identifiers for scripts and translatable descriptions for people.
char const *identifier(Rule rule);
std::string describe(Finding const &finding);
std::string json(Report const &report);

} // namespace Inkscape::Preflight
#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_TEXT_H
#define INKSCAPE_PREFLIGHT_TEXT_H

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <2geom/rect.h>

class SPItem;
class SPObject;
class SPStyle;
namespace Geom { class Affine; }

namespace Inkscape::Preflight {

enum class TextIssue {
    MissingFont,       ///< An imported font explicitly has a stand-in.
    FontSubstituted,   ///< A different face was used, possibly only for this script.
    MissingGlyph,
    Overset,
    LayoutUnavailable,
    InvalidPlacement,
    SpanOpacity,
    PathDecoration,
    PathDecorationGap
};

/// Extremes of the transformed em in physical points over one rendered span.
struct EmRange {
    double min_pt;
    double max_pt;
};

struct TextRun {
    SPObject const *carrier;
    SPStyle const *style;
    unsigned span_index;
    unsigned input_index;
    std::string requested_family;
    std::string actual_family;
    std::optional<EmRange> em;
    std::vector<TextIssue> issues;
    bool decoration_only = false; ///< No letters to check for font, size or glyph paint.
};

struct TextInspection {
    std::vector<TextRun> runs;
    std::vector<TextIssue> issues;
    bool hidden_runs = false; ///< Laid-out characters suppressed by visibility or opacity.
};

/// The retained frame and hidden text are identical for each clone of
/// a given source. Never share this cache across document inspections.
using TextFrameCache = std::unordered_map<SPItem const *, std::optional<TextIssue>>;

/// Desktop bounds for navigating to a directly selected imported text frame
/// without a usable ink box. Clones and live flow shapes have no such fallback.
Geom::OptRect retained_frame_bounds(SPItem const &item);

/// Inspect one up-to-date placement of live text. The map includes this
/// item, its ancestors, any clone placement and the document viewBox.
/// output_scale is final size / document size. Run pointers and layout
/// indices are borrowed and valid only for this document snapshot.
TextInspection inspect_text(SPItem const &text, Geom::Affine const &local_to_document_px, double output_scale,
                            TextFrameCache *frames = nullptr);

} // namespace Inkscape::Preflight

#endif

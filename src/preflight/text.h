// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_TEXT_H
#define INKSCAPE_PREFLIGHT_TEXT_H

#include <optional>
#include <string>
#include <vector>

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
    InvalidPlacement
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
};

struct TextInspection {
    std::vector<TextRun> runs;
    std::vector<TextIssue> issues;
};

/// Inspect one up-to-date placement of live text. The map includes this
/// item, its ancestors, any clone placement and the document viewBox.
/// output_scale is final size / document size. Run pointers and layout
/// indices are borrowed and valid only for this document snapshot.
TextInspection inspect_text(SPItem const &text, Geom::Affine const &local_to_document_px, double output_scale);

} // namespace Inkscape::Preflight

#endif

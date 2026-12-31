// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_PREFLIGHT_PICTURE_H
#define INKSCAPE_PREFLIGHT_PICTURE_H

#include <optional>
#include <string>
#include <vector>

class SPImage;
namespace Geom { class Affine; }

namespace Inkscape::Preflight {

struct PictureResolution {
    int width;
    int height;
    double ppi_min;
    double ppi_max;
};

/// Measure only the geometry of the fitted pixels. The caller supplies an
/// up-to-date image and its full transform including the document viewBox.
/// No source file or retained sample data is read.
std::optional<PictureResolution> measure_picture(SPImage const &image, Geom::Affine const &local_to_document_px,
                                                 double output_scale = 1);

enum class PictureModel { Unknown, Gray, RGB, CMYK, Spot, Registration };
enum class PictureIssue {
    MissingLink,
    BlockedLink,
    ChangedLink,
    Unreadable,
    StaleSamples,
    UnreadableSamples,
    ExtraChannels,
    OtherInks,
    UnassessedContent,
    InvalidPlacement
};

struct PictureInspection {
    std::optional<PictureResolution> resolution;
    PictureModel model = PictureModel::Unknown;
    bool linked = false;
    std::vector<PictureIssue> issues;
    /// A verified named picture ink, never a registration or mask colour.
    std::string spot_name;
};

/// Inspect one placement of an up-to-date image. The supplied map already
/// includes this item's transform, ancestors and the document viewBox.
/// output_scale is the ratio of final size to document size (1 for 100%).
PictureInspection inspect_picture(SPImage const &image, Geom::Affine const &local_to_document_px, double output_scale);

} // namespace Inkscape::Preflight

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_INTERNAL_GRAY_PICTURE_REPORT_H
#define INKSCAPE_EXTENSION_INTERNAL_GRAY_PICTURE_REPORT_H

#include "display/retained-samples.h"
#include "extension/export-report.h"
#include "xml/node.h"

namespace Inkscape::Extension::Internal {

// Both the PDF page and Illustrator's private records write the very same
// samples as device grey. List the affected objects together in the export log.
inline void report_gray_calibration(ExportReport &report, XML::Node const &image, RetainedSamples::Checked const &kept)
{
    if (kept.state != RetainedSamples::State::Valid || kept.ink || kept.pixels->model != RasterPixels::Model::Gray ||
        !RetainedSamples::calibrated_gray(image)) return;
    auto const id = image.attribute("id");
    report.add(id ? id : "(unnamed)",
               _("Grey levels were kept without their calibration. The picture may look different when reopened. "
                 "Keep an SVG copy to preserve the preview."),
               Severity::Warning, true);
}

} // namespace Inkscape::Extension::Internal

#endif

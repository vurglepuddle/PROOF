// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_INTERNAL_PICTURE_CHANNEL_REPORT_H
#define INKSCAPE_EXTENSION_INTERNAL_PICTURE_CHANNEL_REPORT_H

#include <algorithm>
#include <2geom/affine.h>
#include "extension/export-report.h"
#include "object/sp-image.h"
#include "preflight/picture.h"

namespace Inkscape::Extension::Internal {

inline char const *other_inks_message()
{
    return _("This TIFF uses an ink set other than CMYK. PROOF cannot print its plates.");
}

inline char const *extra_channels_message()
{
    return _("Extra picture channels cannot be printed. Check the source for spot inks or saved selections.");
}

/// Use the same bounded, local lookup as Print Preflight when no preview
/// could be made. A file can be present even when the decoder rejected it.
inline bool unsupported_link_inks(SPImage const &image)
{
    auto const info = Preflight::inspect_picture(image, Geom::identity(), 1);
    return std::find(info.issues.begin(), info.issues.end(), Preflight::PictureIssue::OtherInks) != info.issues.end();
}

inline void report_missing_picture(ExportReport &report, SPImage const &image, std::string const &object,
                                   MissingLinkAction action)
{
    if (unsupported_link_inks(image)) {
        report.error(object, other_inks_message());
    } else {
        report.missing_link(object, image.linkedFile(), action);
    }
}

} // namespace Inkscape::Extension::Internal

#endif

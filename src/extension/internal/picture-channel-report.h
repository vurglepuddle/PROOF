// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_INTERNAL_PICTURE_CHANNEL_REPORT_H
#define INKSCAPE_EXTENSION_INTERNAL_PICTURE_CHANNEL_REPORT_H

#include <algorithm>
#include <optional>
#include <string_view>
#include <glibmm/ustring.h>
#include <2geom/affine.h>
#include "extension/export-report.h"
#include "object/sp-image.h"
#include "preflight/picture.h"

namespace Inkscape::Extension::Internal {

// BigTIFF uses 64-bit directories. The editor's classic TIFF reader
// cannot validate these samples. Do not send them to a fallback decoder
// that assumes interleaved pixels.
inline bool is_bigtiff(std::string_view bytes)
{
    return bytes.starts_with(std::string_view("II\x2b\0", 4)) ||
           bytes.starts_with(std::string_view("MM\0\x2b", 4));
}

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
inline std::optional<Preflight::PictureIssue> unreadable_link_issue(SPImage const &image)
{
    using Issue = Preflight::PictureIssue;
    auto const info = Preflight::inspect_picture(image, Geom::identity(), 1);
    for (auto issue : {Issue::OtherInks, Issue::Unreadable}) {
        if (std::find(info.issues.begin(), info.issues.end(), issue) != info.issues.end()) return issue;
    }
    return {};
}

inline void report_missing_picture(ExportReport &report, SPImage const &image, std::string const &object,
                                   MissingLinkAction action)
{
    auto const issue = unreadable_link_issue(image);
    if (issue == Preflight::PictureIssue::OtherInks) {
        report.error(object, other_inks_message());
    } else if (issue == Preflight::PictureIssue::Unreadable) {
        if (auto const page = image.pdfPage(); page > 1) {
            report.error(object, Glib::ustring::compose(
                _("Could not read page %1 of the linked picture. Check its page count and contents."), page));
        } else if (page == 0) {
            report.error(object, _("The linked picture has an invalid page number. Choose a page starting at 1."));
        } else {
            report.error(object, _("The linked picture could not be read. Check its format, contents and permissions."));
        }
    } else {
        report.missing_link(object, image.linkedFile(), action);
    }
}

} // namespace Inkscape::Extension::Internal

#endif

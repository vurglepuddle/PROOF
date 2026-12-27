// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_UI_DIALOG_PDF_JOB_OPTIONS_READER_H
#define SEEN_UI_DIALOG_PDF_JOB_OPTIONS_READER_H

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Inkscape::UI::Dialog::JobOptions {

/// Literal names for the direct Common ColorImageDownsampleType and
/// GrayImageDownsampleType settings. Other denotes an unrecognized name. Strings remain unmapped.
enum class DownsampleType { Bicubic, None, Subsample, Average, Other };

/// Marks a direct Common color, font list or compliance setting that names
/// something. The name itself isn't kept. An unused setting stays unmapped.
struct Request {
    bool operator==(Request const &) const = default;
};

/// Direct keys omit the slash. Unmapped literal types still have an entry
/// so the caller can account for settings it didn't import.
using Value = std::variant<std::monostate, bool, double, std::vector<double>, DownsampleType, Request>;
using Fields = std::map<std::string, Value>;

struct File {
    Fields common, suite;
    bool other_namespaces = false;
    bool page_device = false;
};

/// Read at most 1 MiB of literal job settings. No PostScript is executed.
std::optional<File> parse(std::string_view bytes);

} // namespace Inkscape::UI::Dialog::JobOptions

#endif

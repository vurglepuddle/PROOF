// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DISPLAY_GRAY_ICC_BINDING_H
#define INKSCAPE_DISPLAY_GRAY_ICC_BINDING_H

#include <string_view>

namespace Inkscape::XML { class Node; }

namespace Inkscape::RetainedSamples {

/// Pair the calibrated preview with the exact retained TIFF written on
/// PDF import, including its levels, optional coverage and ICC bytes.
void bind_gray_icc(XML::Node &image, std::string_view tiff);

/// Call after read() has validated the preview. Older working SVGs lack
/// this optional check and still print their levels as device grey.
bool gray_icc_matches(XML::Node const &image, std::string_view tiff);

} // namespace Inkscape::RetainedSamples

#endif

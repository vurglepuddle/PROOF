// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_INTERNAL_PDFOUTPUT_BUILD_DASHES_H
#define INKSCAPE_EXTENSION_INTERNAL_PDFOUTPUT_BUILD_DASHES_H

#include <vector>
#include "style.h"

namespace Inkscape::Extension::Internal::PdfBuilder {

// A pattern with an odd number of lengths reverses its paint state on
// every repeat. Some readers wrap the phase at the end of the list and
// lose that state. Give the PDF the full period explicitly.
inline std::vector<double> pdf_dashes(SPStyle const &style)
{
    auto values = style.stroke_dasharray.get_computed();
    if (auto const count = values.size(); count % 2) {
        values.reserve(2 * count);
        for (std::size_t i = 0; i < count; ++i) values.push_back(values[i]);
    }
    return values;
}

} // namespace Inkscape::Extension::Internal::PdfBuilder

#endif

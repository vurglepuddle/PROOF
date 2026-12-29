// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_TESTS_SWOP_REFERENCE_H
#define INKSCAPE_TESTS_SWOP_REFERENCE_H

#include <lcms2.h>
#include <string>

namespace SwopReference {

// The v2 default_cmyk.icc fixture has a slightly coloured black point.
// Little CMS 2.18 and 2.19 keep its chroma for perceptual and saturation
// transforms. See PROOF-document-colors.md and Little CMS commits bb60a46
// and 6a5a890. Match the library actually linked at runtime.
inline bool chromaticBlackPoint()
{
    auto const version = cmsGetEncodedCMMversion();
    return version >= 2180 && version < 2200;
}

inline std::string black()
{
    return chromaticBlackPoint() ? "#2b292a" : "#2c292a";
}

} // namespace SwopReference

#endif

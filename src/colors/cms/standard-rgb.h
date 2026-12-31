// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

namespace Inkscape::Colors::CMS {

class Profile;

/// Match the current and classic IEC sRGB encodings by colour data.
/// Profile names and creation dates are not colour definitions.
bool is_standard_srgb(Profile const &profile);

} // namespace Inkscape::Colors::CMS

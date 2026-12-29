// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <filesystem>
#include <span>
#include <string>

namespace Inkscape::Ink { struct InkTile; }

namespace Inkscape::IO {

// Write diagnostic CMYK and spot plates into a new folder. No overwriting.
// Only a folder with a completed manifest is usable.
bool write_ink_plates(std::filesystem::path const &folder, Ink::InkTile const &tile,
                      std::span<std::string const> names, double dpi, std::string &error);

} // namespace Inkscape::IO

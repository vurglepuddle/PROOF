// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the same TIFF bytes that embedded print pictures carry, without a desktop.
#include "display/tiff-pixels.h"

#include <iostream>
#include <string>

namespace {

bool round_trip(int channels, bool transparent)
{
    constexpr unsigned width = 257, height = 3;
    std::string colour, alpha;
    for (unsigned i = 0; i < width * height; ++i) {
        for (int c = 0; c < channels; ++c) colour += static_cast<char>(37 * i + 53 * c);
        if (transparent) alpha += static_cast<char>(i);
    }
    auto const bytes = Inkscape::samples_tiff(width, height, colour, channels, alpha);
    if (!bytes || Inkscape::is_plain_gray_tiff(*bytes) != (channels == 1)) return false;
    auto const read = Inkscape::read_tiff(*bytes);
    auto const same = [](auto const &plane, std::string const &expected) {
        return std::string(plane.begin(), plane.end()) == expected;
    };
    return read && read->width == width && read->height == height && read->bits == 8 &&
           read->channels() == static_cast<unsigned>(channels) && !read->premultiplied &&
           same(read->colour, colour) && same(read->alpha, alpha);
}

} // namespace

int main()
{
    for (int channels : {1, 4}) {
        for (bool transparent : {false, true}) {
            auto const ok = round_trip(channels, transparent);
            std::cout << (ok ? "PASS " : "FAIL ") << (channels == 1 ? "grey" : "CMYK")
                      << (transparent ? " with straight alpha" : " opaque") << '\n';
            if (!ok) return 1;
        }
    }
    if (Inkscape::samples_tiff(2, 1, "x", 1) || Inkscape::read_tiff("truncated")) return 1;
    std::cout << "PASS short input refused\n";
}

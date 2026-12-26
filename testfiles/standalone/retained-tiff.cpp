// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the same TIFF bytes that embedded print pictures carry, without a desktop.
#include "display/tiff-pixels.h"
#include "display/gray-profile-tiff.h"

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

bool gray_profile()
{
    // A stand-in for bytes already accepted by the PDF importer. The calibrated
    // grey CLI test uses a real lcms profile and checks the rendered page too.
    std::string profile(132, '\0');
    profile[3] = char(132);
    profile.replace(16, 4, "GRAY");
    profile.replace(36, 4, "acsp");
    for (auto alpha : {std::string(), std::string("\0\x57\xff", 3)}) {
        auto bytes = Inkscape::gray_profile_tiff(3, 1, "abc", alpha, profile);
        if (!bytes || Inkscape::is_plain_gray_tiff(*bytes)) return false;
        auto image = Inkscape::read_tiff(*bytes);
        if (!image || image->profile != profile || image->premultiplied ||
            std::string(image->colour.begin(), image->colour.end()) != "abc" ||
            std::string(image->alpha.begin(), image->alpha.end()) != alpha) return false;
    }
    auto const plain = Inkscape::samples_tiff(3, 1, "abc", 1);
    if (!plain) return false;
    auto rejected = [&](std::string const &bad) {
        return Inkscape::gray_profile_tiff(3, 1, "abc", {}, bad) == plain;
    };
    auto wrong = profile;
    wrong.replace(16, 4, "RGB ");
    auto large = profile;
    large.resize(Inkscape::MAX_GRAY_PROFILE_BYTES + 4);
    large[1] = 16;
    large[3] = 4;
    return rejected(wrong) && rejected(large) && rejected(profile + "tail") && rejected(profile.substr(0, 64));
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
    if (!gray_profile()) return 1;
    std::cout << "PASS grey ICC bytes, straight alpha and invalid profile fallback\n";
}

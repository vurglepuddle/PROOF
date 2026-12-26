// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the same TIFF bytes that embedded print pictures carry, without a desktop.
#include "display/tiff-pixels.h"
#include "display/gray-profile-tiff.h"

#include <cstring>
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
    std::string const words("\x7f\0\x7f\1\xff\xff", 6);
    auto const wide = Inkscape::device16_tiff(3, 1, words, 1, 1, {}, profile);
    if (!wide) return false;
    auto const kept = Inkscape::read_tiff(*wide);
    std::uint16_t const expected[] = {0x80ff, 0x80fe, 0};
    if (!kept || kept->bits != 16 || kept->channels() != 1 || kept->profile != profile ||
        !kept->alpha.empty() || kept->colour.size() != sizeof expected ||
        std::memcmp(kept->colour.data(), expected, sizeof expected)) return false;
    std::string const alpha("\0\0\x80\x01\xff\xff", 6);
    auto const masked = Inkscape::device16_tiff(3, 1, words, 1, 1, alpha, profile);
    if (!masked) return false;
    auto const tinted = Inkscape::read_tiff(*masked);
    std::uint16_t const opacity[] = {0, 0x8001, 65535};
    if (!tinted || tinted->bits != 16 || tinted->premultiplied || tinted->profile != profile ||
        tinted->colour != kept->colour || tinted->alpha.size() != sizeof opacity ||
        std::memcmp(tinted->alpha.data(), opacity, sizeof opacity)) return false;

    auto const plain = Inkscape::samples_tiff(3, 1, "abc", 1);
    auto const plain16 = Inkscape::device16_tiff(3, 1, words, 1, 1);
    if (!plain || !plain16) return false;
    auto rejected = [&](std::string const &bad) {
        return Inkscape::gray_profile_tiff(3, 1, "abc", {}, bad) == plain &&
               Inkscape::device16_tiff(3, 1, words, 1, 1, {}, bad) == plain16;
    };
    auto wrong = profile;
    wrong.replace(16, 4, "RGB ");
    auto large = profile;
    large.resize(Inkscape::MAX_GRAY_PROFILE_BYTES + 4);
    large[1] = 16;
    large[3] = 4;
    return rejected(wrong) && rejected(large) && rejected(profile + "tail") && rejected(profile.substr(0, 64));
}

bool gray16()
{
    std::string const bytes("\0\0\0\1\0\xff\1\0\x7f\xff\x80\0\xff\xfe\xff\xff", 16);
    for (bool invert : {false, true}) {
        auto const tiff = Inkscape::device16_tiff(4, 2, bytes, 1, invert);
        if (!tiff || Inkscape::is_plain_gray_tiff(*tiff)) return false;
        auto const read = Inkscape::read_tiff(*tiff);
        if (!read || read->bits != 16 || read->channels() != 1 || read->colour.size() != bytes.size() ||
            !read->alpha.empty() || !read->profile.empty()) return false;
        for (unsigned i = 0; i < bytes.size(); i += 2) {
            auto const value = (std::uint8_t(bytes[i]) << 8) | std::uint8_t(bytes[i + 1]);
            std::uint16_t sample;
            std::memcpy(&sample, read->colour.data() + i, sizeof sample);
            if (sample != (invert ? 65535 - value : value)) return false;
        }
    }
    return !Inkscape::device16_tiff(4, 2, bytes.substr(1), 1, 0) &&
           !Inkscape::device16_tiff(4, 2, bytes + "x", 1, 1) && !Inkscape::device16_tiff(0, 0, {}, 1, 0);
}

bool cmyk16()
{
    std::string const bytes("\0\0\x12\x34\xff\xfe\0\1\xfe\xff\xab\xcd\x7f\xff\x80\0", 16);
    auto const tiff = Inkscape::device16_tiff(1, 2, bytes, 4, 5); // Reverse C and Y only.
    if (!tiff) return false;
    auto const read = Inkscape::read_tiff(*tiff);
    std::uint16_t const expected[] = {65535, 0x1234, 1, 1, 0x100, 0xabcd, 0x8000, 0x8000};
    return read && read->bits == 16 && read->channels() == 4 && read->alpha.empty() &&
           read->colour.size() == sizeof expected && !std::memcmp(read->colour.data(), expected, sizeof expected) &&
           !Inkscape::device16_tiff(1, 2, bytes, 4, 16) && !Inkscape::device16_tiff(1, 2, bytes, 3, 0) &&
           !Inkscape::device16_tiff(1, 2, bytes.substr(1), 4, 0);
}

bool straight16(unsigned channels)
{
    // Neither zero coverage nor colour inversion changes the other plane.
    std::string const alpha("\0\0\x80\x01\xff\xff", 6);
    std::uint16_t const levels[] = {0, 0x8001, 0xffff};
    std::string colour;
    std::uint16_t expected[12]{};
    for (unsigned i = 0; i < 3 * channels; ++i) {
        colour += '\x47';
        colour += char(i);
        expected[i] = (i % channels == 0) ? 65535 - (0x4700 + i) : 0x4700 + i;
    }
    auto const bytes = Inkscape::device16_tiff(3, 1, colour, channels, 1, alpha);
    if (!bytes) return false;
    auto const read = Inkscape::read_tiff(*bytes);
    return read && read->bits == 16 && read->channels() == channels && !read->premultiplied &&
           read->colour.size() == colour.size() && !std::memcmp(read->colour.data(), expected, colour.size()) &&
           read->alpha.size() == sizeof levels && !std::memcmp(read->alpha.data(), levels, sizeof levels) &&
           !Inkscape::device16_tiff(3, 1, colour, channels, 0, alpha.substr(1)) &&
           !Inkscape::device16_tiff(3, 1, colour, channels, 0, alpha + "x");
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
    std::cout << "PASS 8- and 16-bit grey ICC bytes, straight alpha and invalid profile fallback\n";
    if (!gray16()) return 1;
    std::cout << "PASS exact 16-bit grey, both Decode directions and mismatched lengths\n";
    if (!cmyk16()) return 1;
    std::cout << "PASS 16-bit CMYK with independent channel inversion and invalid input checks\n";
    if (!straight16(1) || !straight16(4)) return 1;
    std::cout << "PASS straight 16-bit grey and CMYK with exact coverage and mask lengths\n";
}

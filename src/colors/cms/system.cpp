// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * A class to provide access to system/user ICC color profiles.
 *//*
 * Authors: see git history
 *
 * Copyright (C) 2018 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "system.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <glib/gstdio.h>
#include <glibmm.h> // home-dir and filename building
#include <iomanip>

#include "io/link-policy.h"
#include "io/resource.h"
#include "profile.h"
#include "screen-proof.h"
#include "transform-surface.h"

// clang-format off
#ifdef _WIN32
#undef NOGDI
#include <windows.h>
#include <icm.h>
#endif
// clang-format on

namespace Inkscape::Colors::CMS {

namespace {

cmsHPROFILE open_local_profile(std::string const &path);

// A header can pass the initial file check while the full profile cannot
// be opened or saved by LittleCMS. Keep ownership until construction succeeds.
std::shared_ptr<Profile> checked_profile(cmsHPROFILE handle, std::string const &path = {}, bool in_home = false)
{
    std::unique_ptr<void, decltype(&cmsCloseProfile)> owner(handle, cmsCloseProfile);
    if (!handle || cmsGetDeviceClass(handle) == cmsSigNamedColorClass) return {};
    try {
        auto profile = Profile::create(handle, path, in_home);
        owner.release();
        return profile;
    } catch (CmsProfileError const &) {
        return {};
    }
}

} // namespace

System &System::get()
{
    static System instance;
    return instance;
}

System::System()
{
    Inkscape::Preferences *prefs = Inkscape::Preferences::get();
    _prefs_observer = prefs->createObserver("/options/displayprofile", [this]() {
        _display_profile.reset();
        _display_transform.reset();
    });
}

/**
 * Search for system ICC profile files and add them to list.
 */
void System::refreshProfiles()
{
    _profiles.clear(); // Allows us to refresh list if necessary.

    // Get list of all possible file directories, with flag if they are "home" directories or not.
    // Look for icc files in specified directories.
    for (auto const &directory_path : getDirectoryPaths()) {
        using Inkscape::IO::Resource::get_filenames;
        for (auto &&filename : get_filenames(directory_path.first, {".icc", ".icm"})) {
            // Check if files are ICC files and extract out basic information, add to list.
            if (!Profile::isIccFile(filename)) {
                g_warning("System::load_profiles: '%s' is not an ICC file!", filename.c_str());
                continue;
            }

            // Keep regular discovery file-backed. On Windows a non-ASCII
            // UTF-8 filename cannot safely be passed to a narrow fopen().
#ifdef _WIN32
            auto handle = !g_str_is_ascii(filename.c_str()) ? open_local_profile(filename)
                                                            : cmsOpenProfileFromFile(filename.c_str(), "r");
#else
            auto handle = cmsOpenProfileFromFile(filename.c_str(), "r");
#endif
            auto profile = checked_profile(handle, filename, directory_path.second);
            if (!profile) continue;

            for (auto const &other : _profiles) {
                if (other->getName() == profile->getName() && other->getId() != profile->getId()) {
                    std::cerr << "System::load_profiles: Different ICC profile with duplicate name: "
                              << profile->getName() << ":" << std::endl;
                    std::cerr << "   " << profile->getPath() << " (" << profile->getId() << ")" << std::endl;
                    std::cerr << "   " << other->getPath() << " (" << other->getId() << ")" << std::endl;
                    continue;
                }
            }
            _profiles.emplace_back(std::move(profile));
        }
    }
}

static DirPaths get_directory_paths()
{
    DirPaths paths;

    // First try user's local directory.
    paths.emplace_back(Glib::build_filename(Glib::get_user_data_dir(), "color", "icc"), true);

    // See
    // https://github.com/hughsie/colord/blob/fe10f76536bb27614ced04e0ff944dc6fb4625c0/lib/colord/cd-icc-store.c#L590

    // User store
    paths.emplace_back(Glib::build_filename(Glib::get_user_data_dir(), "icc"), true);
    paths.emplace_back(Glib::build_filename(Glib::get_home_dir(), ".color", "icc"), true);

    // System store
    paths.emplace_back("/var/lib/color/icc", false);
    paths.emplace_back("/var/lib/colord/icc", false);

    auto data_directories = Glib::get_system_data_dirs();
    for (auto const &data_directory : data_directories) {
        paths.emplace_back(Glib::build_filename(data_directory, "color", "icc"), false);
    }

#ifdef __APPLE__
    paths.emplace_back("/System/Library/ColorSync/Profiles", false);
    paths.emplace_back("/Library/ColorSync/Profiles", false);

    paths.emplace_back(Glib::build_filename(Glib::get_home_dir(), "Library", "ColorSync", "Profiles"), true);
#endif // __APPLE__

#ifdef _WIN32
    wchar_t pathBuf[MAX_PATH + 1];
    pathBuf[0] = 0;
    DWORD pathSize = sizeof(pathBuf);
    g_assert(sizeof(wchar_t) == sizeof(gunichar2));
    if (GetColorDirectoryW(NULL, pathBuf, &pathSize)) {
        auto utf8Path = g_utf16_to_utf8((gunichar2 *)(&pathBuf[0]), -1, NULL, NULL, NULL);
        if (!g_utf8_validate(utf8Path, -1, NULL)) {
            g_warning("GetColorDirectoryW() resulted in invalid UTF-8");
        } else {
            paths.emplace_back(utf8Path, false);
        }
        g_free(utf8Path);
    }
#endif // _WIN32

    return paths;
}

/**
 * Create list of all directories where ICC profiles are expected to be found.
 */
DirPaths const &System::getDirectoryPaths()
{
    if (_paths.empty()) {
        _paths = get_directory_paths();
    }
    return _paths;
}

/**
 * Remove all directory paths that might have been generated (useful for refreshing)
 */
void System::clearDirectoryPaths()
{
    _paths.clear();
}

/**
 * Replace all generated profile paths with this single path, useful for testing.
 */
void System::addDirectoryPath(std::string path, bool is_user)
{
    _paths.emplace_back(std::move(path), is_user);
}

/**
 * Returns a list of profiles sorted by their internal names.
 */
std::vector<std::shared_ptr<Profile>> System::getProfiles() const
{
    auto result = _profiles; // copy
    std::sort(result.begin(), result.end(), Profile::sortByName);
    return result;
}

/**
 * Get the user set display profile, if set.
 */
const std::shared_ptr<Profile> &System::getDisplayProfile(bool &updated)
{
    Inkscape::Preferences *prefs = Inkscape::Preferences::get();
    std::string uri = prefs->getString("/options/displayprofile/uri");

    if (!uri.empty() && (!_display_profile || _display_profile->getPath() != uri)) {
        auto profile = Profile::create_from_uri(uri, false);
        if (!profile || !profile->isForDisplay()) {
            g_warning("System::get_display_profile: Not a display (display) profile: %s", uri.c_str());
        } else {
            updated = true;
            _display_profile = profile;
        }
    }
    return _display_profile;
}

/**
 * Returns a list of profiles that can apply to the display (display), sorted by their internal names.
 */
std::vector<std::shared_ptr<Profile>> System::getDisplayProfiles() const
{
    std::vector<std::shared_ptr<Profile>> result;
    result.reserve(_profiles.size());

    for (auto const &profile : _profiles) {
        if (profile->isForDisplay()) {
            result.push_back(profile);
        }
    }
    std::sort(result.begin(), result.end(), Profile::sortByName);
    return result;
}

/**
 * Return vector of profiles which can be used for cms output
 */
std::vector<std::shared_ptr<Profile>> System::getOutputProfiles() const
{
    std::vector<std::shared_ptr<Profile>> result;
    result.reserve(_profiles.size());

    for (auto const &profile : _profiles) {
        if (profile->getProfileClass() == cmsSigOutputClass) {
            result.push_back(profile);
        }
    }
    std::sort(result.begin(), result.end(), Profile::sortByName);
    return result;
}

/**
 * Return the profile object which is matched by the given name, id or path
 *
 * @arg name - A string that can contain either the profile name as stored in the icc file
 *             the ID which is a hex value different for each version of the profile also
 *             stored in the icc file. Or the path where the profile was found.
 * @returns A pointer to the profile object, or nullptr
 */
const std::shared_ptr<Profile> &System::getProfile(std::string const &name) const
{
    for (auto const &profile : _profiles) {
        if (name == profile->getName() || name == profile->getId() || name == profile->getPath()) {
            return profile;
        }
    }
    static std::shared_ptr<Profile> not_found;
    return not_found;
}

/**
 * Get the color managed transform for the screen.
 *
 * There is one transform for all displays, anything more complex and the user should
 * use their operating system CMS configurations instead of the Inkscape display cms.
 *
 * Transform immutably shared between System and Canvas.
 */
const std::shared_ptr<TransformSurface> &System::getDisplayTransform()
{
    bool need_to_update = false;

    Inkscape::Preferences *prefs = Inkscape::Preferences::get();
    bool display = prefs->getIntLimited("/options/displayprofile/enabled", false);
    int display_intent = prefs->getIntLimited("/options/displayprofile/intent", 0, 0, 3);

    if (_display != display || _display_intent != display_intent) {
        need_to_update = true;
        _display = display;
        _display_intent = display_intent;
    }

    auto display_profile = display ? getDisplayProfile(need_to_update) : nullptr;

    if (need_to_update) {
        if (display_profile) {
            // No High bit depths here! Just low resolution gamma curved sRGB.
            // TODO: Replace with something with a better gammut and depth.
            TransformSurface::Format in = {
                .profile = Profile::create_srgb(),
                .byte_count = sizeof(char), // Char 8 per channel
                .integral = true,
            };
            TransformSurface::Format out = {
                .profile = display_profile,
                .byte_count = sizeof(char),
                .integral = true,
            };
            _display_transform = std::make_shared<TransformSurface>(in, out);
        } else {
            _display_transform = nullptr;
        }
    }
    return _display_transform;
}

namespace {

cairo_user_data_key_t screen_proof_key;

cmsHPROFILE open_local_profile(std::string const &path)
{
    // Only the exact local file. A previously enumerated profile may
    // no longer exist when proofing is enabled.
    GStatBuf st;
    if (path.empty() || !g_path_is_absolute(path.c_str()) || !Inkscape::IO::network_share(path).empty() ||
        g_stat(path.c_str(), &st) || st.st_size < 132 || st.st_size > (16 << 20) ||
        !g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR)) return {};
    // LittleCMS takes a narrow filename on Windows. GLib accepts the
    // UTF-8 path from Preferences. Fail if the size changed while reading.
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(g_fopen(path.c_str(), "rb"), std::fclose);
    if (!file) return {};
    std::string bytes(static_cast<std::size_t>(st.st_size), '\0');
    if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size() ||
        std::fgetc(file.get()) != EOF || std::ferror(file.get())) return {};
    return cmsOpenProfileFromMem(bytes.data(), static_cast<cmsUInt32Number>(bytes.size()));
}

} // namespace

ScreenProof::Request ScreenProof::request(bool managed)
{
    Request settings;
    if (!managed) return settings;
    auto const prefs = Preferences::get();
    if (prefs->getBool("/options/displayprofile/use_user_profile")) {
        settings.monitor = prefs->getString("/options/displayprofile/uri").raw();
    }
    if (prefs->getBool("/options/softproof/enable")) {
        settings.output = prefs->getString("/options/softproof/uri").raw();
        settings.proof_intent = prefs->getIntLimited("/options/softproof/intent", 0, 0, 3);
        settings.bpc = prefs->getBool("/options/softproof/bpc");
        if (prefs->getBool("/options/softproof/gamutwarn")) {
            auto const color = prefs->getString("/options/softproof/gamutcolor");
            settings.alarm = color.empty() ? "#808080" : color.raw();
        }
    }
    if (settings.requested()) {
        settings.intent = prefs->getIntLimited("/options/displayprofile/intent", 0, 0, 3);
    }
    return settings;
}

ScreenProof::Snapshot ScreenProof::create(Request const &settings)
{
    if (!settings.requested()) return {};
    auto const source = Profile::create_srgb();
    auto const dest = settings.monitor ? checked_profile(open_local_profile(*settings.monitor)) : source;
    if (!source || !dest || (settings.monitor && !dest->isForDisplay())) return {};
    auto const proof = settings.output ? checked_profile(open_local_profile(*settings.output)) : nullptr;
    if (settings.output && (!proof || proof->getProfileClass() != cmsSigOutputClass)) return {};

    auto result = std::shared_ptr<ScreenProof>(new ScreenProof);
    result->_context = cmsCreateContext(nullptr, nullptr);
    if (!result->_context) return {};
    if (proof) {
        cmsUInt32Number flags = cmsFLAGS_SOFTPROOFING;
        if (settings.bpc) flags |= cmsFLAGS_BLACKPOINTCOMPENSATION;
        if (settings.alarm) {
            auto const &color = *settings.alarm;
            if (color.size() != 7 || color[0] != '#') return {};
            std::array<cmsUInt16Number, cmsMAXCHANNELS> alarm{};
            for (unsigned i = 0; i < 3; ++i) {
                int const hi = g_ascii_xdigit_value(color[1 + 2*i]);
                int const lo = g_ascii_xdigit_value(color[2 + 2*i]);
                if (hi < 0 || lo < 0) return {};
                alarm[i] = (hi * 16 + lo) * 257;
            }
            cmsSetAlarmCodesTHR(result->_context, alarm.data());
            flags |= cmsFLAGS_GAMUTCHECK;
        }
        result->_transform = cmsCreateProofingTransformTHR(
            result->_context, source->getHandle(), TYPE_RGB_16, dest->getHandle(), TYPE_RGB_16,
            proof->getHandle(), settings.intent, settings.proof_intent, flags);
    } else {
        result->_transform = cmsCreateTransformTHR(
            result->_context, source->getHandle(), TYPE_RGB_16, dest->getHandle(), TYPE_RGB_16, settings.intent, 0);
    }
    if (!result->_transform) return {};
    return result;
}

ScreenProof::~ScreenProof()
{
    if (_transform) cmsDeleteTransform(_transform);
    if (_context) cmsDeleteContext(_context);
}

void ScreenProof::attach(cairo_t *cr, Snapshot const &proof)
{
    auto copy = proof ? std::make_unique<Snapshot>(proof) : nullptr;
    auto const status = cairo_set_user_data(cr, &screen_proof_key, copy.get(),
                                           [](void *p) { delete static_cast<Snapshot *>(p); });
    if (status == CAIRO_STATUS_SUCCESS) copy.release();
}

ScreenProof const *ScreenProof::attached(cairo_t *cr)
{
    auto value = static_cast<Snapshot const *>(cairo_get_user_data(cr, &screen_proof_key));
    return value ? value->get() : nullptr;
}

void ScreenProof::convert(cairo_surface_t *surface) const
{
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS ||
        cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE ||
        cairo_image_surface_get_format(surface) != CAIRO_FORMAT_ARGB32) return;
    cairo_surface_flush(surface);
    auto const width = cairo_image_surface_get_width(surface);
    auto const height = cairo_image_surface_get_height(surface);
    auto const stride = cairo_image_surface_get_stride(surface);
    auto const data = cairo_image_surface_get_data(surface);
    if (!data || width <= 0 || height <= 0 || stride / 4 < width) return;

    // Native ARGB32 is premultiplied. Read words rather than assuming a
    // byte order, convert straight RGB at 16 bits, then restore coverage.
    constexpr int batch = 256;
    std::array<cmsUInt16Number, batch * 3> rgb;
    std::array<unsigned char, batch> alpha;
    for (int y = 0; y < height; ++y) {
        auto row = data + std::size_t(y) * stride;
        for (int x = 0; x < width; x += batch) {
            auto const n = std::min<int>(batch, width - x);
            for (int i = 0; i < n; ++i) {
                std::uint32_t pixel;
                std::memcpy(&pixel, row + (x + i) * 4, 4);
                unsigned const a = alpha[i] = pixel >> 24;
                for (int c = 0; c < 3; ++c) {
                    auto const value = (pixel >> (16 - c * 8)) & 255u;
                    rgb[i * 3 + c] = a ? (std::min<unsigned>(value, a) * 65535u + a / 2) / a : 0;
                }
            }
            {
                // Tile workers share this transform, including its pixel cache.
                std::lock_guard lock(_mutex);
                cmsDoTransform(_transform, rgb.data(), rgb.data(), n);
            }
            for (int i = 0; i < n; ++i) {
                std::uint32_t pixel = alpha[i];
                for (int c = 0; c < 3; ++c) {
                    pixel = (pixel << 8) | ((rgb[i * 3 + c] * alpha[i] + 32767u) / 65535u);
                }
                std::memcpy(row + (x + i) * 4, &pixel, 4);
            }
        }
    }
    cairo_surface_mark_dirty(surface);
}

} // namespace Inkscape::Colors::CMS

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :

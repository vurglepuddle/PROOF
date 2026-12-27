// SPDX-License-Identifier: GPL-2.0-or-later
// Tell whether two names lead to the same file, for checks before replacing one.
#ifndef INKSCAPE_IO_FILE_IDENTITY_H
#define INKSCAPE_IO_FILE_IDENTITY_H

#include <string>
#include <gio/gio.h>
#include <giomm/file.h>
#include <giomm/fileinfo.h>
#include <glibmm/miscutils.h>
#include <glibmm/ustring.h>

namespace Inkscape::IO {

// Names are in the filesystem encoding. They are only compared here, so keep
// passing the original spelling to the writer.
struct FileIdentity {
    // The absolute name without "." and "..", ignoring case on Windows. This
    // is all there is to compare for a file which has not been written yet.
    std::string path;
    // The same for every hard link, and for a symbolic link and its target.
    // Empty for a new file or if the filesystem does not supply it.
    std::string id;

    FileIdentity() = default;
    explicit FileIdentity(std::string const &name)
        : path(Glib::canonicalize_filename(name))
    {
#ifdef G_OS_WIN32
        path = Glib::ustring(path).casefold().raw();
#endif
        if (name.empty() || name == "-") return; // Standard output has no file.
        try {
            auto info = Gio::File::create_for_path(name)->query_info(G_FILE_ATTRIBUTE_ID_FILE);
            if (info && info->has_attribute(G_FILE_ATTRIBUTE_ID_FILE)) {
                id = info->get_attribute_string(G_FILE_ATTRIBUTE_ID_FILE);
            }
        } catch (Glib::Error const &) {
            // The usual case is a new destination. Write errors are reported by the exporter.
        }
    }

    bool same_file(FileIdentity const &other) const
    {
        return (!path.empty() && path == other.path) || (!id.empty() && id == other.id);
    }
};

} // namespace Inkscape::IO
#endif

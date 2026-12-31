// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_STARTUP_SPLASH_H
#define INKSCAPE_UI_STARTUP_SPLASH_H

#include <memory>
#include <string>
#include <utility>

namespace Inkscape::UI {

/// Only the matching, interactive File > Open is eligible for a loading
/// window. Nested imports, previews and command-line actions must stay quiet.
class OpeningDocument final
{
public:
    explicit OpeningDocument(std::string path)
        : _path(std::move(path)), _previous(_current)
    {
        _current = this;
    }

    ~OpeningDocument() { _current = _previous; }
    OpeningDocument(OpeningDocument const &) = delete;
    OpeningDocument &operator=(OpeningDocument const &) = delete;

    static bool requested(char const *path)
    {
        return _current && path && !_current->_path.empty() && _current->_path == path;
    }

private:
    inline static thread_local OpeningDocument *_current = nullptr;
    std::string _path;
    OpeningDocument *_previous;
};

/** A Windows startup indicator, independent of the editor's busy GTK thread.
 *  Owns only its picture and native window; never accesses editor/GTK objects.
 *  Other platforms currently leave their existing startup behaviour unchanged.
 */
class StartupSplash
{
public:
    explicit StartupSplash(std::string const &picture);

    /// A compact, delayed indicator for an existing editor window.
    struct Opening {
        std::string title, cancel, stopping;
    };
    explicit StartupSplash(Opening const &labels);
    bool cancelled() const;
    void finish(); ///< Close and join before deciding whether to accept the result.
    ~StartupSplash();
    StartupSplash(StartupSplash const &) = delete;
    StartupSplash &operator=(StartupSplash const &) = delete;

    void set_message(std::string const &message);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace Inkscape::UI

#endif

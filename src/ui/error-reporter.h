// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Interface for error handling.
 *
 * Copyright (C) 1999-2025 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef SEEN_UI_ERROR_HANDLER_H
#define SEEN_UI_ERROR_HANDLER_H

#include <gtkmm/messagedialog.h>
#include <string>
#include <utility>

#include "ui/dialog-run.h"

namespace Inkscape
{

// Capture a loader's explanation only while the caller is opening this
// file. Another format may still succeed, in which case the caller drops
// the message. Nested opens and unrelated previews cannot replace it.
class FileOpenFailure final
{
public:
    explicit FileOpenFailure(std::string path)
        : _path(std::move(path)), _previous(_current)
    {
        _current = this;
    }
    ~FileOpenFailure() { _current = _previous; }
    FileOpenFailure(FileOpenFailure const &) = delete;
    FileOpenFailure &operator=(FileOpenFailure const &) = delete;

    static void report(char const *path, std::string detail)
    {
        if (_current && path && !_current->_path.empty() && _current->_path == path) {
            _current->_detail = std::move(detail);
        }
    }

    std::string const &detail() const { return _detail; }

private:
    inline static thread_local FileOpenFailure *_current = nullptr;
    std::string _path;
    std::string _detail;
    FileOpenFailure *_previous;
};

class ErrorReporter {
public:
    explicit ErrorReporter(bool with_gui)
        : _with_gui(with_gui)
    {}

    void handleError(Glib::ustring const& primary, Glib::ustring const& secondary) const
    {
        if (_with_gui) {
            Gtk::MessageDialog err(primary, false, Gtk::MessageType::WARNING, Gtk::ButtonsType::OK, true);
            err.set_secondary_text(secondary);
            Inkscape::UI::dialog_run(err);
        } else {
            g_message("%s", primary.data());
            g_message("%s", secondary.data());
        }
    }

private:
    bool _with_gui;
};

}

#endif // INKSCAPE_UI_ERROR_HANDLER_H
/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0))
  indent-tabs-mode:nil
  fill-column:75
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4 :

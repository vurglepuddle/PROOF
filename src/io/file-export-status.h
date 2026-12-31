// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INK_FILE_EXPORT_STATUS_H
#define INK_FILE_EXPORT_STATUS_H

#include <string>
#include <utility>

namespace Inkscape::IO {
// Preserve an export failure across files/actions until main returns to the caller.
inline int export_exit_status = 0;

// An automatic export or print check must not use a partially recovered
// SVG as its source. Match only the top-level input, leaving other files
// opened on the same thread (preferences, templates, etc.) alone.
class ExportInput final
{
public:
    explicit ExportInput(std::string path, char const *buffer = nullptr)
        : _path(std::move(path)), _buffer(buffer), _previous(_current)
    {
        _current = this;
    }
    ~ExportInput() { _current = _previous; }
    ExportInput(ExportInput const &) = delete;
    ExportInput &operator=(ExportInput const &) = delete;

    static bool is_file(char const *path)
    {
        return _current && path && !_current->_path.empty() && _current->_path == path;
    }
    static bool is_buffer(char const *buffer)
    {
        return _current && buffer && _current->_buffer == buffer;
    }

private:
    inline static thread_local ExportInput const *_current = nullptr;
    std::string _path;
    char const *_buffer;
    ExportInput const *_previous;
};
}

#endif

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <unordered_map>
#include "object/sp-image.h"

namespace Inkscape {

/// While importing a document the builder knows which XML nodes have exactly
/// the same embedded picture, including any retained samples, ink and tint.
/// Hand that identity to SPImage once, while it loads each generated node.
/// No lookup on later edits, reloads, copies or opening a different document.
class ImportedPictures final
{
public:
    struct Decoded {
        std::shared_ptr<Pixbuf const> pixels;
        SPImage::RetainedState state = SPImage::RetainedState::Absent;
    };

    explicit ImportedPictures(SPDocument const *doc)
        : _doc(doc), _previous(_active)
    {
        _active = this;
    }

    ~ImportedPictures() { _active = _previous; }
    ImportedPictures(ImportedPictures const &) = delete;
    ImportedPictures &operator=(ImportedPictures const &) = delete;

    /// The builder owns the stable Decoded slots for the whole import.
    void add(XML::Node const *node, Decoded &slot)
    {
        _pending.insert_or_assign(node, &slot);
    }

    static Decoded *take(SPDocument const *doc, XML::Node const *node)
    {
        if (!_active || _active->_doc != doc) return nullptr;
        auto found = _active->_pending.extract(node);
        return found.empty() ? nullptr : found.mapped();
    }

private:
    inline static thread_local ImportedPictures *_active = nullptr;
    SPDocument const *_doc;
    ImportedPictures *_previous;
    std::unordered_map<XML::Node const *, Decoded *> _pending;
};

} // namespace Inkscape

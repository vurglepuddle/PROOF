// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_COLORS_CMS_SCREEN_PROOF_H
#define INKSCAPE_COLORS_CMS_SCREEN_PROOF_H

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <cairo.h>
#include <lcms2.h>

namespace Inkscape::Colors::CMS {

/// A display-only conversion of the composited sRGB artwork. The canvas
/// creates one snapshot on the main thread and shares it between tiles.
class ScreenProof final
{
public:
    using Snapshot = std::shared_ptr<ScreenProof const>;
    struct Request {
        // An empty path for a requested device is a failure, not "off".
        std::optional<std::string> monitor;
        std::optional<std::string> output;
        std::optional<std::string> alarm;
        unsigned intent = 0;
        unsigned proof_intent = 0;
        bool bpc = false;
        bool requested() const { return monitor || output; }
        bool operator==(Request const &) const = default;
    };
    static Request request(bool managed);
    static Snapshot create(Request const &request);
    static Snapshot create(bool managed) { return create(request(managed)); }
    ~ScreenProof();

    /// Only the desktop tile context receives a snapshot. Plain Drawing
    /// renders (export, eyedropper, thumbnails) never look one up.
    static void attach(cairo_t *cr, Snapshot const &proof);

    template <typename Draw>
    static void paint_artwork(cairo_t *cr, bool bypass, Draw draw)
    {
        auto const proof = bypass ? nullptr : attached(cr);
        if (!proof) return draw();

        // Isolate the drawing from the page, grid, handles and other
        // canvas items. Cairo gives the group the same offset and scale.
        cairo_save(cr);
        cairo_push_group_with_content(cr, CAIRO_CONTENT_COLOR_ALPHA);
        draw();
        proof->convert(cairo_get_group_target(cr));
        cairo_pop_group_to_source(cr);
        cairo_paint(cr);
        cairo_restore(cr);
    }

private:
    ScreenProof() = default;
    static ScreenProof const *attached(cairo_t *cr);
    void convert(cairo_surface_t *surface) const;
    cmsContext _context = nullptr;
    cmsHTRANSFORM _transform = nullptr;
    mutable std::mutex _mutex;
};

} // namespace Inkscape::Colors::CMS

#endif

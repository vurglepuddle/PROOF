// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Recover a better screen preview of a missing link from the PDF half of an AI
 * file. Never crop the rendered page: that would also copy unrelated artwork.
 */
#include "ai-link-preview.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Catalog.h>
#include <Dict.h>
#include <Object.h>
#include <PDFDoc.h>
#include <Page.h>
#include <Parser.h>
#include <Stream.h>
#include <XRef.h>

#include "poppler-transition-api.h"

namespace Inkscape::Extension::Internal {
namespace {

using Box = std::array<Geom::Point, 4>;
using AiNative::PagePicture;
using AiNative::Preview;

constexpr std::size_t MAX_IMAGE = 16u << 20;
constexpr std::size_t MAX_CONTENT = 1u << 20;
constexpr double TOLERANCE = 0.01; // document points

bool same_box(Box const &a, Box const &b)
{
    for (unsigned i = 0; i < 4; ++i) {
        if (!Geom::are_near(a[i], b[i], TOLERANCE)) return false;
    }
    return true;
}

// Only plain or single Flate streams. Bound decoded content before parsing
// and charge the entire image against the budget even if matching fails.
bool read_stream(Object &obj, std::size_t limit, std::vector<std::uint8_t> *data = nullptr)
{
    if (!obj.isStream()) return false;
    auto *stream = obj.getStream();
    auto *dict = stream->getDict();
    if (!dict || dict->hasKey("F") || dict->hasKey("DP") || dict->hasKey("DecodeParms")) return false;
    auto length = dict->lookup("Length");
    if (!length.isInt() || length.getInt() <= 0 || std::size_t(length.getInt()) > limit + 65536) return false;
    if (dict->hasKey("Filter")) {
        if (stream->getKind() != strFlate || !dict->lookup("Filter").isName("FlateDecode")) return false;
    } else if (data && std::size_t(length.getInt()) != limit) {
        return false;
    }
#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (!stream->rewind()) return false;
#else
    stream->reset();
#endif
    unsigned char block[16384];
    std::size_t total = 0;
    int n;
    while ((n = stream->doGetChars(sizeof(block), block)) > 0) {
        total += n;
        if (total > limit) break;
        if (data) data->insert(data->end(), block, block + n);
    }
    stream->close();
    return n == 0 && total && (!data || total == limit);
}

struct Placement {
    Box box;
    std::string name;
};

// A small grammar for direct picture placements alongside simple paths. Refuse
// the whole page on a clip, inline picture, Form, graphics state or unknown
// operator: another image or an altered appearance could be hidden there.
bool placements(PDFDoc &pdf, Page &page, Geom::Rect const &board, std::vector<Placement> &out)
{
    auto const &trim = page.getTrimBox();
    auto const &crop = page.getCropBox();
    if (!(std::abs(trim.x2 - trim.x1 - board.width()) <= TOLERANCE &&
          std::abs(trim.y2 - trim.y1 - board.height()) <= TOLERANCE &&
          crop.x1 <= trim.x1 && crop.y1 <= trim.y1 && crop.x2 >= trim.x2 && crop.y2 >= trim.y2)) return false;
    auto obj = pdf.getXRef()->fetch(page.getRef());
    if (!obj.isDict() || obj.getDict()->hasKey("UserUnit") || page.getRotate() || page.getGroup()) return false;
    auto *resources = page.getResourceDict();
    if (!resources) return false;
    auto spaces = resources->lookup("ColorSpace");
    if (!spaces.isNull() && (!spaces.isDict() || spaces.getDict()->hasKey("DefaultRGB"))) return false;
    auto images = resources->lookup("XObject");
    auto contents = page.getContents();
    if (!images.isDict() || !read_stream(contents, MAX_CONTENT)) return false;

    ::Parser parser(pdf.getXRef(), &contents, false);
    Geom::Affine ctm = Geom::identity();
    std::vector<Geom::Affine> stack;
    std::array<double, 6> v;
    unsigned n = 0;
    for (unsigned count = 0; count < 100000; ++count) {
        auto t = parser.getObj();
        if (t.isNum()) {
            if (n == v.size() || !std::isfinite(t.getNum())) return false;
            v[n++] = t.getNum();
        } else if (t.isCmd("cm") && n == 6) {
            ctm = Geom::Affine(v[0], v[1], v[2], v[3], v[4], v[5]) * ctm;
            n = 0;
        } else if ((n == 1 && (t.isCmd("g") || t.isCmd("G") || t.isCmd("w"))) ||
                   (n == 2 && (t.isCmd("m") || t.isCmd("l"))) ||
                   (n == 3 && (t.isCmd("rg") || t.isCmd("RG"))) ||
                   (n == 4 && (t.isCmd("re") || t.isCmd("v") || t.isCmd("y"))) ||
                   (n == 6 && t.isCmd("c"))) {
            n = 0;
        } else if (n) {
            return false;
        } else if (t.isCmd("q")) {
            if (stack.size() >= 64) return false;
            stack.push_back(ctm);
        } else if (t.isCmd("Q")) {
            if (stack.empty()) return false;
            ctm = stack.back();
            stack.pop_back();
        } else if (t.isName()) {
            if (out.size() >= 64 || !parser.getObj().isCmd("Do")) return false;
            auto image = images.getDict()->lookup(t.getName());
            if (!image.isStream() || !image.getStream()->getDict()->lookup("Subtype").isName("Image")) return false;
            Box box{Geom::Point(0, 1), Geom::Point(1, 1), Geom::Point(1, 0), Geom::Point(0, 0)};
            for (auto &p : box) {
                p *= ctm;
                p = Geom::Point(board.left() + p.x() - trim.x1, board.top() + trim.y2 - p.y());
            }
            out.push_back({box, t.getName()});
        } else if (t.isEOF()) {
            return stack.empty() && !out.empty();
        } else if (!t.isCmd("n") && !t.isCmd("h") && !t.isCmd("f") && !t.isCmd("f*") &&
                   !t.isCmd("S") && !t.isCmd("s") && !t.isCmd("B") && !t.isCmd("B*")) {
            return false;
        }
    }
    return false;
}

// Compare every straight RGB thumbnail sample with the corresponding area of
// the PDF image. Integer overlap weights handle a fractional reduction without
// moving narrow edges. A flat thumbnail provides too little identity.
bool agrees(PagePicture const &picture, Preview const &preview)
{
    auto const w = picture.width, h = picture.height;
    auto const tw = preview.width, th = preview.height;
    auto const *sample = reinterpret_cast<unsigned char const *>(preview.pixels.data());
    auto const area = std::uint64_t(w) * h;
    bool detail = false;
    for (int y = 0; y < th; ++y) {
        int const top = y * h, bottom = top + h;
        for (int x = 0; x < tw; ++x) {
            int const left = x * w, right = left + w;
            auto const *pixel = sample + (y * tw + x) * 4;
            if (pixel[3] != 255) return false;
            std::uint64_t sum[3]{};
            for (int j = top / th; j * th < bottom; ++j) {
                int const dy = std::min(bottom, (j + 1) * th) - std::max(top, j * th);
                for (int i = left / tw; i * tw < right; ++i) {
                    int const dx = std::min(right, (i + 1) * tw) - std::max(left, i * tw);
                    auto const *rgb = picture.rgb.data() + (j * w + i) * 3;
                    for (int c = 0; c < 3; ++c) sum[c] += std::uint64_t(dx) * dy * rgb[c];
                }
            }
            for (int c = 0; c < 3; ++c) {
                if (std::abs(int((sum[c] + area / 2) / area) - pixel[c]) > 2) return false;
                detail |= std::abs(pixel[c] - sample[c]) >= 16;
            }
        }
    }
    return detail;
}

std::optional<PagePicture> match(Page &page, std::string const &name, Preview const &preview, std::size_t &budget)
{
    auto images = page.getResourceDict()->lookup("XObject");
    if (!images.isDict()) return {};
    auto image = images.getDict()->lookup(name.c_str());
    if (!image.isStream()) return {};
    auto *dict = image.getStream()->getDict();
    auto w = dict->lookup("Width"), h = dict->lookup("Height"), bits = dict->lookup("BitsPerComponent");
    // Seven required entries only, plus optional interpolation and compression.
    // Reject masks, custom Decode, alternate versions, optional content, etc.
    if (!dict->lookup("Type").isName("XObject") || !dict->lookup("Subtype").isName("Image") ||
        !dict->lookup("ColorSpace").isName("DeviceRGB") || !bits.isInt() || bits.getInt() != 8 ||
        !w.isInt() || !h.isInt() || !dict->hasKey("Length") ||
        dict->getLength() != 7 + int(dict->hasKey("Filter")) + int(dict->hasKey("Interpolate")) ||
        (dict->hasKey("Interpolate") && !dict->lookup("Interpolate").isBool())) return {};
    int const width = w.getInt(), height = h.getInt();
    if (width <= preview.width || height <= preview.height || width > 32768 || height > 32768 ||
        std::abs(width * preview.height - height * preview.width) > std::max(width, height) / 2) return {};
    auto const bytes = std::size_t(width) * height * 3;
    if (bytes > MAX_IMAGE || bytes > budget) return {};
    budget -= bytes;
    PagePicture result{width, height, {}};
    result.rgb.reserve(bytes);
    if (!read_stream(image, bytes, &result.rgb) || !agrees(result, preview)) return {};
    return result;
}

struct Board {
    Geom::Rect rect;
    Page *page = nullptr;
    std::vector<Placement> pictures;
    bool checked = false;
};

} // namespace

AiNative::PictureLookup linked_page_pictures(PDFDoc &pdf, AiNative::Document const &art)
{
    if (pdf.isEncrypted() || art.artboards.empty() || art.artboards.size() > 64 ||
        pdf.getNumPages() != int(art.artboards.size()) || art.placed.size() > 256) return {};
    std::vector<Board> boards;
    for (auto const &a : art.artboards) {
        auto rect = a.rect;
        rect *= art.to_doc;
        boards.push_back({rect, nullptr, {}, false});
    }
    std::vector<Box> links;
    for (auto const &p : art.placed) {
        auto const m = p.matrix * art.to_doc;
        Box box;
        for (unsigned i = 0; i < 4; ++i) box[i] = p.box.corner(i) * m;
        links.push_back(box);
    }
    return [&pdf, boards = std::move(boards), links = std::move(links), budget = 2 * MAX_IMAGE]
           (Box const &box, Preview const &preview) mutable -> std::optional<PagePicture> {
        if (preview.width < 3 || preview.height < 3 || preview.width > 2048 || preview.height > 2048 ||
            preview.pixels.size() != std::size_t(preview.width) * preview.height * 4 || !budget) return {};
        if (std::count_if(links.begin(), links.end(), [&](auto const &p) { return same_box(p, box); }) != 1) return {};
        Board *board = nullptr;
        for (auto &b : boards) {
            if (!std::all_of(box.begin(), box.end(), [&](auto p) { return b.rect.contains(p); })) continue;
            if (board) return {};
            board = &b;
        }
        if (!board) return {};
        if (!board->checked) {
            board->checked = true;
            auto *page = pdf.getCatalog()->getPage(int(board - boards.data()) + 1);
            if (page && placements(pdf, *page, board->rect, board->pictures)) board->page = page;
        }
        if (!board->page) return {};
        Placement const *found = nullptr;
        for (auto const &p : board->pictures) {
            if (!same_box(p.box, box)) continue;
            if (found) return {};
            found = &p;
        }
        if (!found) return {};
        return match(*board->page, found->name, preview, budget);
    };
}

} // namespace Inkscape::Extension::Internal

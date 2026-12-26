// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF's XI raster record has the samples, but no image-rendering hint. The PDF
 * copy carries an explicit /Interpolate false for nearest-neighbour. Recover it
 * only for a complete match, before the usual independent page comparison.
 */
#include "ai-picture-interpolation.h"

#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <tuple>

#include <Catalog.h>
#include <Dict.h>
#include <Object.h>
#include <PDFDoc.h>
#include <Page.h>
#include <Parser.h>
#include <Stream.h>

#include "extension/internal/ai/ai-native-reader.h"
#include "poppler-transition-api.h"

namespace Inkscape::Extension::Internal {
namespace {

constexpr std::size_t MAX_SAMPLES = 16u << 20;
constexpr std::size_t MAX_PICTURES = 64;
using Pictures = std::multiset<std::tuple<int, int, std::string_view>>;

// Bound the content streams before parsing and the image data before matching.
bool flate(Object &obj, std::size_t limit, std::string *bytes = nullptr)
{
    if (!obj.isStream()) return false;
    auto *stream = obj.getStream();
    auto *dict = stream->getDict();
    if (!dict || stream->getKind() != strFlate || !dict->lookup("Filter").isName("FlateDecode") ||
        dict->hasKey("DecodeParms") || dict->hasKey("DP") || dict->hasKey("F")) return false;
    auto length = dict->lookup("Length");
    if (!length.isInt() || length.getInt() <= 0 || std::size_t(length.getInt()) > limit + 65536) return false;
#if POPPLER_CHECK_VERSION(26, 0, 0)
    if (!stream->rewind()) return false;
#else
    stream->reset();
#endif
    unsigned char block[16384];
    std::size_t size = 0;
    int n;
    while ((n = stream->doGetChars(sizeof(block), block)) > 0) {
        size += n;
        if (size > limit) break;
        if (bytes) bytes->append(reinterpret_cast<char const *>(block), n);
    }
    stream->close();
    return n == 0 && size > 0 && (!bytes || size == limit);
}

// Just the one transparency group and its picture placements, clips and layer
// marks. Every named XObject must be drawn once. No inline images or nested forms.
bool placements(PDFDoc &pdf, Object &content, std::string_view prefix, std::set<std::string> &names)
{
    if (!flate(content, 65536)) return false;
    ::Parser parser(pdf.getXRef(), &content, false);
    int depth = 0, marks = 0, numbers = 0;
    for (;;) {
        auto token = parser.getObj();
        if (token.isNum() && std::isfinite(token.getNum()) && numbers < 6) {
            ++numbers;
        } else if ((numbers == 6 && token.isCmd("cm")) ||
                   (numbers == 2 && (token.isCmd("m") || token.isCmd("l")))) {
            numbers = 0;
        } else if (numbers) {
            return false;
        } else if (token.isCmd("q")) {
            ++depth;
        } else if (token.isCmd("Q")) {
            if (--depth < 0) return false;
        } else if (token.isName("OC")) {
            if (!parser.getObj().isName() || !parser.getObj().isCmd("BDC")) return false;
            ++marks;
        } else if (token.isCmd("EMC")) {
            if (--marks < 0) return false;
        } else if (token.isName()) {
            std::string_view const name = token.getName();
            if (!name.starts_with(prefix) || name.size() == prefix.size() || name.size() > 20 ||
                name.find_first_not_of("0123456789", prefix.size()) != name.npos ||
                !parser.getObj().isCmd("Do") || !names.emplace(name).second || names.size() > MAX_PICTURES) return false;
        } else if (token.isEOF()) {
            return !depth && !marks && !names.empty();
        } else if (!token.isCmd("h") && !token.isCmd("W") && !token.isCmd("n")) {
            return false;
        }
    }
}

// Accept one model throughout. Plain DeviceGray and the matching unpainted
// XI raster both have black at zero. A spot tint has different semantics.
struct ProcessSpace
{
    int channels;
    char const *name;
};

bool match(Object &image, ProcessSpace space, Pictures &remaining, std::size_t &budget)
{
    if (!image.isStream()) return false;
    auto *dict = image.getStream()->getDict();
    // Exactly the seven entries below plus Filter and Length. Any Decode,
    // mask, alternate or other extra entry leaves normal rendering in place.
    if (!dict || dict->getLength() != 9 || !dict->lookup("Type").isName("XObject") ||
        !dict->lookup("Subtype").isName("Image") || !dict->lookup("ColorSpace").isName(space.name)) return false;
    auto hint = dict->lookup("Interpolate");
    auto w = dict->lookup("Width"), h = dict->lookup("Height"), b = dict->lookup("BitsPerComponent");
    if (!hint.isBool() || hint.getBool() || !w.isInt() || !h.isInt() || w.getInt() < 1 || h.getInt() < 1 ||
        !b.isInt() || (b.getInt() != 8 && b.getInt() != 16)) return false;
    auto const pixels = std::uint64_t(w.getInt()) * h.getInt();
    auto const stride = space.channels * (b.getInt() / 8);
    if (pixels > budget / stride) return false;
    std::string bytes;
    if (!flate(image, pixels * stride, &bytes)) return false;
    budget -= bytes.size();
    if (b.getInt() == 16) {
        // Big-endian PDF words reduced exactly as in ai-native-writer-picture.cpp.
        auto const *data = reinterpret_cast<unsigned char const *>(bytes.data());
        for (std::size_t i = 0; i < bytes.size() / 2; ++i) {
            unsigned const v = data[2 * i] * 256u + data[2 * i + 1];
            bytes[i] = static_cast<char>((v * 255u + 32767u) / 65535u);
        }
        bytes.resize(bytes.size() / 2);
    }
    auto const it = remaining.find({w.getInt(), h.getInt(), bytes});
    if (it == remaining.end()) return false;
    remaining.erase(it);
    return true;
}

} // namespace

bool proof_nearest_process_pictures(PDFDoc &pdf, AiNative::Document const &art)
{
    if (art.images.empty() || art.images.size() > MAX_PICTURES || !art.placed.empty() || !art.patterns.empty() ||
        !art.foreign.empty() || !art.left_out.empty() || art.artboards.size() != 1 || pdf.getNumPages() != 1) return false;

    // Include off-board and duplicate images. Uniform intent and equal multiplicity
    // make the order of native records and the PDF's XObject names immaterial.
    Pictures remaining;
    std::size_t budget = MAX_SAMPLES;
    int const channels = art.images.front().channels;
    if (channels != 1 && channels != 4) return false;
    ProcessSpace const space{channels, channels == 1 ? "DeviceGray" : "DeviceCMYK"};
    for (auto const &img : art.images) {
        if (img.channels != space.channels || img.space != space.name || img.bits != 8 || img.paint || !img.alpha.empty() ||
            img.samples.size() > budget) return false;
        budget -= img.samples.size();
        remaining.emplace(img.width, img.height, img.samples);
    }

    auto *page = pdf.getCatalog()->getPage(1);
    if (!page || !page->getResourceDict() || !page->getAnnotsObject().isNull()) return false;
    auto groups = page->getResourceDict()->lookup("XObject");
    auto content = page->getContents();
    std::set<std::string> names;
    if (!groups.isDict() || groups.dictGetLength() != 1 || !placements(pdf, content, "TG", names) ||
        names.size() != 1) return false;
    auto group = groups.getDict()->lookup(names.begin()->c_str());
    names.clear();
    if (!group.isStream() || !group.getStream()->getDict()->lookup("Subtype").isName("Form")) return false;
    auto resources = group.getStream()->getDict()->lookup("Resources");
    if (!resources.isDict()) return false;
    auto images = resources.getDict()->lookup("XObject");
    if (!images.isDict() || images.dictGetLength() != static_cast<int>(remaining.size()) ||
        !placements(pdf, group, "Image", names) || names.size() != remaining.size()) return false;
    budget = MAX_SAMPLES;
    for (auto const &name : names) {
        auto image = images.getDict()->lookup(name.c_str());
        if (!match(image, space, remaining, budget)) return false;
    }
    return remaining.empty();
}

} // namespace Inkscape::Extension::Internal

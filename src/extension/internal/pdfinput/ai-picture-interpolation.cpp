// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF's XI raster record has the samples, but no image-rendering hint. The PDF
 * copy carries an explicit /Interpolate false for nearest-neighbour. Recover it
 * only for a complete match, before the usual independent page comparison.
 */
#include "ai-picture-interpolation.h"

#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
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
#include "printed-spot-plane.h"

namespace Inkscape::Extension::Internal {
namespace {

constexpr std::size_t MAX_SAMPLES = 16u << 20;
constexpr std::size_t MAX_PICTURES = 64;
using Pictures = std::multiset<std::tuple<int, int, std::string_view, std::string_view>>;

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

// Round big-endian words exactly as in ai-native-writer-picture.cpp. A
// Separation amount is the complement of XI grey, even under zero opacity.
void reduce16(std::string &bytes, bool separation = false)
{
    auto const *data = reinterpret_cast<unsigned char const *>(bytes.data());
    for (std::size_t i = 0; i < bytes.size() / 2; ++i) {
        unsigned const word = data[2 * i] * 256u + data[2 * i + 1];
        unsigned const v = separation ? 65535u - word : word;
        bytes[i] = static_cast<char>((v * 255u + 32767u) / 65535u);
    }
    bytes.resize(bytes.size() / 2);
}

// Plain DeviceGray and the matching unpainted XI raster both have black at zero.
struct ProcessSpace
{
    int channels;
    char const *name;
};

bool nearest_plane(Dict *dict, int width, int height, int bits)
{
    auto hint = dict->lookup("Interpolate"), depth = dict->lookup("BitsPerComponent");
    auto w = dict->lookup("Width"), h = dict->lookup("Height");
    return dict->lookup("Type").isName("XObject") && dict->lookup("Subtype").isName("Image") &&
           hint.isBool() && !hint.getBool() && depth.isInt() && depth.getInt() == bits &&
           w.isInt() && w.getInt() == width && h.isInt() && h.getInt() == height;
}

bool match(Object &image, ProcessSpace space, Pictures &remaining, std::size_t &budget)
{
    if (!image.isStream()) return false;
    auto *dict = image.getStream()->getDict();
    // Only the writer's plain process image and optional straight grey mask.
    // Any Decode, Matte, alternate or extra entry leaves normal rendering in place.
    if (!dict || !dict->lookup("ColorSpace").isName(space.name)) return false;
    bool const masked = dict->hasKey("SMask");
    if (dict->getLength() != 9 + int(masked)) return false;
    auto w = dict->lookup("Width"), h = dict->lookup("Height"), b = dict->lookup("BitsPerComponent");
    if (!w.isInt() || !h.isInt() || w.getInt() < 1 || h.getInt() < 1 ||
        !b.isInt() || (b.getInt() != 8 && b.getInt() != 16) ||
        !nearest_plane(dict, w.getInt(), h.getInt(), b.getInt())) return false;
    auto const pixels = std::uint64_t(w.getInt()) * h.getInt();
    auto const unit = b.getInt() / 8;
    if (pixels > budget / ((space.channels + int(masked)) * unit)) return false;
    std::string bytes, coverage;
    if (masked) {
        auto mask = dict->lookup("SMask");
        if (!mask.isStream()) return false;
        auto *alpha = mask.getStream()->getDict();
        if (!alpha || alpha->getLength() != 9 || !alpha->lookup("ColorSpace").isName("DeviceGray") ||
            !nearest_plane(alpha, w.getInt(), h.getInt(), b.getInt()) ||
            !flate(mask, pixels * unit, &coverage)) return false;
    }
    if (!flate(image, pixels * space.channels * unit, &bytes)) return false;
    budget -= bytes.size() + coverage.size();
    if (b.getInt() == 16) {
        reduce16(bytes);
        if (masked) reduce16(coverage);
    }
    auto const it = remaining.find({w.getInt(), h.getInt(), bytes, coverage});
    if (it == remaining.end()) return false;
    remaining.erase(it);
    return true;
}

// Just one named CMYK ink, with a separate tint and straight opacity per
// placement. Keep the two planes paired throughout, including duplicate XI.
struct SpotPictures {
    std::string name;
    std::string calculator;
    std::multiset<std::tuple<int, int, double, std::string_view, std::string_view>> remaining;
};

bool collect_spots(AiNative::Document const &art, SpotPictures &spots)
{
    auto const index = art.images.front().paint->ink;
    if (art.incomplete_artboards || art.board_guessed || index < 0 || std::size_t(index) >= art.inks.size()) return false;
    auto const &ink = art.inks[index];
    auto const &name = ink.name;
    if (ink.kind != AiNative::Ink::Kind::Spot || ink.color.model != AiNative::Color::Model::Cmyk ||
        name.empty() || name.size() > 127 || name == "None" || name == "All" || name == "[Registration]" ||
        name == "Black" || name == "Cyan" || name == "Magenta" || name == "Yellow") return false;
    for (unsigned char c : name) if (c < 0x20 || c == 0x7f) return false;
    spots.name = name;

    // Compare the literal straight Type 4 code emitted by build-styles.cpp
    // for this alternate. A different curve may have the very same endpoints.
    spots.calculator = "{ ";
    for (int c = 0; c < 4; ++c) {
        auto const v = ink.color.v[c];
        if (!(v >= 0 && v <= 1)) return false;
        auto number = std::format("{:.6f}", v < 5e-7 ? 0.0 : v);
        number.erase(number.find_last_not_of('0') + 1);
        if (number.back() == '.') number.pop_back();
        if (c < 3) spots.calculator += "dup ";
        spots.calculator += number + (c < 3 ? " mul 0 add exch " : " mul 0 add }");
    }

    auto budget = MAX_SAMPLES;
    for (auto const &img : art.images) {
        if (!img.paint || img.paint->kind != AiNative::Paint::Kind::Solid || img.paint->ink != index ||
            img.paint->color != ink.color || !(img.paint->tint >= 0 && img.paint->tint <= 1) ||
            img.space != "DeviceGray" || img.channels != 1 || img.bits != 8 || img.width < 1 || img.height < 1) return false;
        auto const pixels = std::uint64_t(img.width) * img.height;
        if (pixels > budget / 2 || img.samples.size() != pixels || img.alpha.size() != pixels) return false;
        budget -= 2 * pixels;
        spots.remaining.emplace(img.width, img.height, img.paint->tint, img.samples, img.alpha);
    }
    return true;
}

bool same_plate(Object &space, SpotPictures const &spots)
{
    if (!space.isArray() || space.arrayGetLength() != 4 || !space.arrayGet(0).isName("Separation") ||
        !space.arrayGet(1).isName(spots.name.c_str()) || !space.arrayGet(2).isName("DeviceCMYK")) return false;
    auto fn = space.arrayGet(3);
    if (!fn.isStream()) return false;
    auto *dict = fn.getStream()->getDict();
    if (!dict || dict->getLength() != 5) return false;
    auto type = dict->lookup("FunctionType");
    if (!type.isInt() || type.getInt() != 4) return false;
    for (auto key : {"Domain", "Range"}) {
        auto values = dict->lookup(key);
        int const count = key[0] == 'D' ? 2 : 8;
        if (!values.isArray() || values.arrayGetLength() != count) return false;
        for (int i = 0; i < count; ++i) {
            auto value = values.arrayGet(i);
            if (!value.isNum() || value.getNum() != i % 2) return false;
        }
    }
    std::string code;
    return flate(fn, spots.calculator.size(), &code) && code == spots.calculator;
}

bool match_spot(Object &image, SpotPictures &spots, std::size_t &budget)
{
    if (!image.isStream()) return false;
    auto *dict = image.getStream()->getDict();
    if (!dict) return false;
    auto depth = dict->lookup("BitsPerComponent");
    if (!depth.isInt() || (depth.getInt() != 8 && depth.getInt() != 16)) return false;
    bool const predicted = depth.getInt() == 8;
    auto mask = dict->lookup("SMask");
    if (!mask.isStream()) return false;
    auto *alpha = mask.getStream()->getDict();
    if (!alpha) return false;
    auto w = dict->lookup("Width"), h = dict->lookup("Height");
    if (!w.isInt() || !h.isInt() || w.getInt() < 1 || h.getInt() < 1) return false;
    auto const pixels = std::uint64_t(w.getInt()) * h.getInt();
    auto const bytes = pixels * (predicted ? 2 : 4);
    if (bytes > budget) return false;
    double tint = 1;
    if (dict->hasKey("Decode")) {
        auto decode = dict->lookup("Decode");
        if (!decode.isArray() || decode.arrayGetLength() != 2) return false;
        auto low = decode.arrayGet(0), high = decode.arrayGet(1);
        if (!low.isNum() || low.getNum() != 0 || !high.isNum() || !(high.getNum() >= 0 && high.getNum() < 1)) return false;
        // placed-pages.cpp prints twelve fractional digits. Poppler can
        // parse that decimal a few ulps away from the editable XC number.
        // Restore that grid only for round-off, never for a changed tint.
        auto const parsed = high.getNum();
        tint = std::round(parsed * 1e12) / 1e12;
        if (tint >= 1 || std::abs(parsed - tint) > 4 * std::numeric_limits<double>::epsilon() * tint) return false;
    }
    auto space = dict->lookup("ColorSpace");
    if (!same_plate(space, spots)) return false;
    std::string grey, coverage;
    if (predicted) {
        // Saving the editable XI again writes two predicted byte planes.
        // Require explicit evidence of nearest sampling for native records,
        // even though a PDF opened directly can use the default on both planes.
        // Keep flate()'s input bound, allowing one filter byte per row.
        for (auto *plane : {dict, alpha}) {
            if (!plane->hasKey("Interpolate")) return false;
            auto length = plane->lookup("Length");
            if (!length.isInt() || length.getInt() <= 0 ||
                std::uint64_t(length.getInt()) > pixels + h.getInt() + 65536) return false;
        }
        if (!read_printed_spot_planes(image.getStream(), mask.getStream(), w.getInt(), h.getInt(),
                                      grey, coverage, tint < 1)) return false;
        for (char &sample : grey) sample = static_cast<char>(255 - static_cast<unsigned char>(sample));
    } else {
        if (dict->getLength() != 10 + int(dict->hasKey("Decode")) || alpha->getLength() != 9 ||
            !alpha->lookup("ColorSpace").isName("DeviceGray") ||
            !nearest_plane(dict, w.getInt(), h.getInt(), 16) ||
            !nearest_plane(alpha, w.getInt(), h.getInt(), 16) ||
            !flate(image, pixels * 2, &grey) || !flate(mask, pixels * 2, &coverage)) return false;
        reduce16(grey, true);
        reduce16(coverage);
    }
    budget -= bytes;
    auto const it = spots.remaining.find({w.getInt(), h.getInt(), tint, grey, coverage});
    if (it == spots.remaining.end()) return false;
    spots.remaining.erase(it);
    return true;
}

} // namespace

bool proof_nearest_pictures(PDFDoc &pdf, AiNative::Document const &art)
{
    if (art.images.empty() || art.images.size() > MAX_PICTURES || !art.placed.empty() || !art.patterns.empty() ||
        !art.foreign.empty() || !art.left_out.empty() || art.artboards.size() != 1 || pdf.getNumPages() != 1) return false;

    // Include off-board and duplicate images. Uniform intent and equal multiplicity
    // make the order of native records and the PDF's XObject names immaterial.
    Pictures remaining;
    SpotPictures spots;
    bool const painted = art.images.front().paint.has_value();
    std::size_t budget = MAX_SAMPLES;
    int const channels = art.images.front().channels;
    if (channels != 1 && channels != 4) return false;
    ProcessSpace const space{channels, channels == 1 ? "DeviceGray" : "DeviceCMYK"};
    if (painted) {
        if (!collect_spots(art, spots)) return false;
    } else {
        for (auto const &img : art.images) {
            if (img.channels != space.channels || img.space != space.name || img.bits != 8 || img.paint ||
                img.width < 1 || img.height < 1) return false;
            auto const pixels = std::uint64_t(img.width) * img.height;
            if (pixels > budget / (space.channels + int(!img.alpha.empty())) ||
                img.samples.size() != pixels * space.channels ||
                (!img.alpha.empty() && img.alpha.size() != pixels)) return false;
            budget -= img.samples.size() + img.alpha.size();
            remaining.emplace(img.width, img.height, img.samples, img.alpha);
        }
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
    // The spot writer replaces its transparency-group stand-ins in place,
    // keeping their TG names. The process writer emits Image names directly.
    if (!images.isDict() || images.dictGetLength() != static_cast<int>(art.images.size()) ||
        !placements(pdf, group, painted ? "TG" : "Image", names) || names.size() != art.images.size()) return false;
    budget = MAX_SAMPLES;
    for (auto const &name : names) {
        auto image = images.getDict()->lookup(name.c_str());
        if (painted ? !match_spot(image, spots, budget) : !match(image, space, remaining, budget)) return false;
    }
    return remaining.empty() && spots.remaining.empty();
}

} // namespace Inkscape::Extension::Internal

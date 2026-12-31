// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: placed PDF pages into an exported PDF, as they are. See placed-pages.h.
 */

#include "placed-pages.h"

#ifdef HAVE_CONFIG_H
#include "config.h" // HAVE_POPPLER_CAIRO
#endif

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <glib/gstdio.h>
#include <zlib.h>

#ifdef WITH_POPPLER
#include <Array.h>
#include <Dict.h>
#include <GlobalParams.h>
#include <Object.h>
#include <OptionalContent.h>
#include <PDFDoc.h>
#include <Page.h>
#include <Stream.h>
#include <XRef.h>

#ifdef HAVE_POPPLER_CAIRO
#include <cairo.h>
#include <glib/poppler-document.h>
#include <glib/poppler-page.h>
#include <glib/poppler.h>
#endif

#include "extension/internal/pdfinput/poppler-transition-api.h"
#include "pdf-update.h"
#endif

namespace Inkscape::Extension::Internal::PdfBuilder {

#ifdef WITH_POPPLER
namespace {

/// The most objects copied from one placed file.
constexpr std::size_t MAX_OBJECTS = 1'000'000;

std::string number(double v)
{
    char buf[40];
    g_ascii_formatd(buf, sizeof buf, "%.10g", v);
    return buf;
}

enum class DictionaryRole { Regular, Resources, Names };

/// Every object `root` refers to in `xref`, and those they refer to, in the order found. A page
/// tree's parent isn't followed. False when there are too many.
bool reach(Object const &root, DictionaryRole role, XRef *xref,
           std::set<std::pair<int, int>> &seen, std::vector<Ref> &found,
           std::string *incompatible = nullptr, bool *membership = nullptr)
{
    struct Entry { Object object; DictionaryRole role = DictionaryRole::Regular; };
    std::vector<Entry> todo;
    todo.push_back({root.copy(), role});
    while (!todo.empty()) {
        auto [o, here] = std::move(todo.back());
        todo.pop_back();
        // Poppler writes UTF-8 BOM strings as UTF-16BE, which PDF 1.7 supports.
        if (o.isRef()) {
            auto const r = o.getRef();
            if (!seen.insert({r.num, r.gen}).second) continue;
            if (seen.size() > MAX_OBJECTS) return false;
            found.push_back(r);
            todo.push_back({xref->fetch(r), here});
        } else if (o.isArray()) {
            for (int i = 0; i < o.arrayGetLength(); ++i) todo.push_back({o.getArray()->getNF(i).copy()});
        } else if (Dict *d = o.isDict() ? o.getDict() : o.isStream() ? o.getStream()->getDict() : nullptr) {
            for (int i = 0; i < d->getLength(); ++i) {
                std::string_view const key = d->getKey(i);
                // A resource name can be /Parent, /AF or /Type. It has
                // no dictionary-key semantics in a resource mapping.
                if (here == DictionaryRole::Names) {
                    todo.push_back({d->getValNF(i).copy()});
                    continue;
                }
                if (membership && key == "Type" && d->getVal(i).isName("OCMD")) *membership = true;
                if (incompatible && (key == "UseBlackPtComp" || key == "AF" || key == "AFRelationship")) {
                    *incompatible = "/" + std::string(key);
                    return false;
                }
                if (key == "Parent") continue;
                auto child = DictionaryRole::Regular;
                if (key == "Resources") {
                    child = DictionaryRole::Resources;
                } else if (here == DictionaryRole::Resources &&
                           (key == "Properties" || key == "XObject" || key == "ColorSpace" || key == "Pattern" ||
                            key == "Shading" || key == "ExtGState" || key == "Font")) {
                    child = DictionaryRole::Names;
                }
                todo.push_back({d->getValNF(i).copy(), child});
            }
        }
    }
    return true;
}

/// A stream's bytes, decoded.
std::string decoded(Object &o)
{
    std::string text;
    if (auto *s = o.isStream() ? o.getStream() : nullptr) {
        s->fillString(text);
        s->close();
    }
    return text;
}

// The linked file is reopened after CapyPDF has positioned the stand-in.
// A different crop or orientation would put the replacement in the wrong place.
bool same_page_geometry(::Page *page, PlacedPageGeometry const &expected)
{
    if (!page || (page->getRotate() % 360 + 360) % 360 != expected.rotation) return false;
    auto const &box = page->getCropBox();
    return box.x1 == expected.crop.left() && box.y1 == expected.crop.top() &&
           box.x2 == expected.crop.right() && box.y2 == expected.crop.bottom();
}

struct Source
{
    std::shared_ptr<PDFDoc> pdf;
    unsigned offset = 0; ///< Added to the number of every object copied from it.
};

template <typename T>
Object pdf_container(XRef *xref)
{
#if POPPLER_CHECK_VERSION(26, 3, 0)
    return Object(std::make_unique<T>(xref));
#else
    return Object(new T(xref));
#endif
}

// The marked content lives in the copied Form, but its initial layer
// visibility comes from the source catalog. Without that second half,
// even an explicitly hidden overlay becomes visible in the printed PDF.
struct PlacedLayers
{
    struct Group { Ref target; bool hidden; };
    std::vector<Group> groups;
    std::vector<Object> usage;
    std::vector<Object> radios;
    std::vector<Object> order;
    std::vector<Object> locked;
};

using LayerMap = std::unordered_map<Ref, Ref>;

/// Only references from the selected pages of this one file can participate.
Object mapped_layers(Object const &list, LayerMap const &mapped, XRef *target)
{
    auto result = pdf_container<Array>(target);
    if (list.isArray()) {
        for (int i = 0; i < list.arrayGetLength(); ++i) {
            auto const &ref = list.getArray()->getNF(i);
            if (!ref.isRef()) continue;
            if (auto it = mapped.find(ref.getRef()); it != mapped.end()) result.getArray()->add(Object(it->second));
        }
    }
    return result;
}

// Also count repeated indirect arrays. A shared list of groups can occur
// in many separate rules. Stop the export instead of dropping later rules.
bool count_entries(Object const &list, std::size_t &remaining)
{
    if (!list.isArray()) return true;
    auto const count = static_cast<std::size_t>(list.arrayGetLength());
    if (count > remaining) return false;
    remaining -= count;
    return true;
}

// A source's display order is a tree. Keep the order of the listed switches,
// without orphan labels or switches belonging only to an unplaced page.
// Bound both depth and total visits, including indirect arrays and cycles.
bool listed_layers(Object const &list, LayerMap const &mapped, std::vector<Object> &order, std::size_t &remaining,
                   unsigned depth = 0)
{
    if (!list.isArray()) return true;
    if (depth >= 32 || !count_entries(list, remaining)) return false;
    for (int i = 0; i < list.arrayGetLength(); ++i) {
        auto const &entry = list.getArray()->getNF(i);
        if (entry.isRef()) {
            if (auto it = mapped.find(entry.getRef()); it != mapped.end()) {
                order.emplace_back(it->second);
                continue;
            }
        }
        if ((entry.isRef() || entry.isArray()) &&
            !listed_layers(list.arrayGet(i), mapped, order, remaining, depth + 1)) return false;
    }
    return true;
}

bool collect_layers(Source const &source, std::vector<Ref> const &found, XRef *target, PlacedLayers &layers)
{
    auto const *config = source.pdf->getCatalog()->getOptContentConfig();
    if (!config || !config->isOk()) return true;
    auto const &groups = config->getOCGs();
    LayerMap mapped;
    for (auto const &r : found) {
        // One entry per copied object. Equal names in two files can have
        // opposite states, and unplaced pages must not supply extra groups.
        if (auto const it = groups.find(r); it != groups.end() && it->second) {
            Ref const to{int(r.num + source.offset), r.gen};
            mapped.emplace(r, to);
            layers.groups.push_back({to, it->second->getState() == OptionalContentGroup::Off});
        }
    }
    if (mapped.empty()) return true;
    auto const catalog = source.pdf->getXRef()->getCatalog();
    if (!catalog.isDict()) return true;
    auto const properties = catalog.dictLookup("OCProperties");
    if (!properties.isDict()) return true;
    auto const defaults = properties.dictLookup("D");
    if (!defaults.isDict()) return true;
    auto remaining = MAX_OBJECTS;
    if (!listed_layers(defaults.dictLookup("Order"), mapped, layers.order, remaining)) return false;
    auto const locks = defaults.dictLookup("Locked");
    if (!count_entries(locks, remaining)) return false;
    auto locked = mapped_layers(locks, mapped, target);
    for (int i = 0; i < locked.arrayGetLength(); ++i) {
        layers.locked.push_back(locked.getArray()->getNF(i).copy());
    }
    auto const radios = defaults.dictLookup("RBGroups");
    if (!count_entries(radios, remaining)) return false;
    if (radios.isArray()) {
        for (int i = 0; i < radios.arrayGetLength(); ++i) {
            auto const list = radios.arrayGet(i);
            if (!count_entries(list, remaining)) return false;
            auto members = mapped_layers(list, mapped, target);
            if (members.arrayGetLength() >= 2) layers.radios.push_back(std::move(members));
        }
    }
    auto const usage = defaults.dictLookup("AS");
    if (!usage.isArray()) return true;
    if (!count_entries(usage, remaining)) return false;
    // Preserve the distinction between viewing, printing and exporting.
    // The groups already carry /Usage, but it needs the matching rules in
    // the default configuration. Never let a rule apply to another file.
    for (int i = 0; i < usage.arrayGetLength(); ++i) {
        auto const entry = usage.arrayGet(i);
        if (!entry.isDict()) continue;
        auto event = entry.dictLookup("Event");
        auto const affected = entry.dictLookup("OCGs");
        auto const categories = entry.dictLookup("Category");
        if (!(event.isName("Print") || event.isName("View") || event.isName("Export")) ||
            !affected.isArray() || !categories.isArray()) continue;
        if (!count_entries(affected, remaining) || !count_entries(categories, remaining)) return false;
        auto refs = mapped_layers(affected, mapped, target);
        if (!refs.arrayGetLength()) continue;
        auto names = pdf_container<Array>(target);
        for (int n = 0; n < categories.arrayGetLength(); ++n) {
            // Resolve indirect names. Their original object numbers are not valid here.
            auto name = categories.arrayGet(n);
            if (name.isName()) names.getArray()->add(std::move(name));
        }
        if (!names.arrayGetLength()) continue;
        auto rule = pdf_container<Dict>(target);
        rule.dictSet("Event", std::move(event));
        rule.dictSet("Category", std::move(names));
        rule.dictSet("OCGs", std::move(refs));
        layers.usage.push_back(std::move(rule));
    }
    return true;
}

bool write_layers(PdfUpdate &update, XRef *xref, PlacedLayers &layers, bool switches, std::string &error)
{
    if (layers.groups.empty()) return true;
    // This is the catalog CapyPDF has just created. Keep the host's
    // existing layers and all unrelated catalog entries intact.
    auto catalog = xref->getCatalog();
    if (!catalog.isDict()) {
        error = "the output catalog for placed PDF layers is missing";
        return false;
    }
    auto properties = catalog.dictLookup("OCProperties");
    if (properties.isNull()) properties = pdf_container<Dict>(xref);
    if (!properties.isDict()) {
        error = "the output layer catalog is unreadable";
        return false;
    }
    auto groups = properties.dictLookup("OCGs");
    if (groups.isNull()) groups = pdf_container<Array>(xref);
    auto defaults = properties.dictLookup("D");
    if (defaults.isNull()) defaults = pdf_container<Dict>(xref);
    if (!groups.isArray() || !defaults.isDict()) {
        error = "the output layer catalog has invalid defaults";
        return false;
    }
    auto base = defaults.dictLookup("BaseState");
    auto off = defaults.dictLookup("OFF");
    if (off.isNull()) off = pdf_container<Array>(xref);
    if ((!base.isNull() && !base.isName("ON")) || !off.isArray()) {
        error = "the output layer catalog has an unsupported initial state";
        return false;
    }
    // CapyPDF lists host groups in /OCGs without an explicit /Order.
    // Include those first when supplying the linked sources' switch order.
    auto order = defaults.dictLookup("Order");
    if (order.isNull() || !switches) {
        order = pdf_container<Array>(xref);
        for (int i = 0; switches && i < groups.arrayGetLength(); ++i) {
            order.getArray()->add(groups.getArray()->getNF(i).copy());
        }
    }
    if (!order.isArray()) {
        error = "the output layer order is invalid";
        return false;
    }
    if (switches) {
        for (auto &ref : layers.order) order.getArray()->add(std::move(ref));
    }
    defaults.dictSet("Order", std::move(order));
    auto append = [&](char const *key, std::vector<Object> &items) {
        if (items.empty()) return true;
        auto array = defaults.dictLookup(key);
        if (array.isNull()) array = pdf_container<Array>(xref);
        if (!array.isArray()) return false;
        for (auto &item : items) array.getArray()->add(std::move(item));
        defaults.dictSet(key, std::move(array));
        return true;
    };
    if (!append("AS", layers.usage) || !append("Locked", layers.locked) || !append("RBGroups", layers.radios)) {
        error = "the output layer controls are invalid";
        return false;
    }
    for (auto const &layer : layers.groups) {
        groups.getArray()->add(Object(layer.target));
        if (layer.hidden) off.getArray()->add(Object(layer.target));
    }
    if (off.arrayGetLength()) defaults.dictSet("OFF", std::move(off));
    properties.dictSet("OCGs", std::move(groups));
    properties.dictSet("D", std::move(defaults));
    catalog.dictSet("OCProperties", std::move(properties));
    auto const root = xref->getRoot();
    update.begin(root);
    PDFDoc::writeObject(&catalog, &update.text(), xref, 0, nullptr, cryptRC4, 0, root, nullptr);
    update.end();
    return true;
}

/// The bytes compressed for /FlateDecode, or nothing when they can't be.
std::string deflate_bytes(char const *bytes, std::size_t length)
{
    if (length > std::numeric_limits<uLong>::max()) return {};
    uLongf size = compressBound(uLong(length));
    std::string out(size, '\0');
    if (compress2(reinterpret_cast<Bytef *>(out.data()), &size, reinterpret_cast<Bytef const *>(bytes),
                  uLong(length), 6) != Z_OK) return {};
    out.resize(size);
    return out;
}

} // namespace

std::string packed_samples(std::vector<std::uint8_t> const &samples, unsigned width, unsigned height, unsigned bits)
{
    if (!width || !height || (bits != 8 && bits != 16) || samples.size() % (bits / 8) ||
        samples.size() / (bits / 8) != std::uint64_t(width) * height) return {};
    // The exact 16-bit reader accepts plain Flate with no predictor.
    if (bits == 16) return deflate_bytes(reinterpret_cast<char const *>(samples.data()), samples.size());
    // Each row in the way that leaves the smallest differences: from its left neighbour, the row
    // above, or both (PNG's Sub, Up and Paeth).
    std::string rows;
    rows.reserve((std::size_t(width) + 1) * height);
    std::vector<std::uint8_t> const paper(width);
    std::string best, row(width, '\0');
    for (unsigned y = 0; y < height; ++y) {
        auto const *now = samples.data() + std::size_t(y) * width;
        auto const *up = y ? now - width : paper.data();
        auto least = std::numeric_limits<std::uint64_t>::max();
        char kind = 0;
        for (char k : {1, 2, 4}) {
            std::uint64_t sum = 0;
            for (unsigned x = 0; x < width; ++x) {
                int const a = x ? now[x - 1] : 0, b = up[x], c = x ? up[x - 1] : 0;
                int guess = k == 1 ? a : b;
                if (k == 4) {
                    int const p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                    guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                }
                auto const d = std::uint8_t(now[x] - guess);
                row[x] = char(d);
                sum += d < 128 ? d : 256 - d;
            }
            if (sum < least) {
                least = sum;
                kind = k;
                best.swap(row);
                row.resize(width);
            }
        }
        rows += kind;
        rows += best;
    }
    return deflate_bytes(rows.data(), rows.size());
}

bool placed_pages_pdf17_compatible(std::vector<PlacedPage> const &pages, std::string &error)
{
    error.clear();
    if (pages.empty()) return true;
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    std::map<std::string, std::shared_ptr<PDFDoc>> sources;
    std::map<std::string, std::set<std::pair<int, int>>> visited;
    for (auto const &p : pages) {
        auto &pdf = sources[p.file];
        if (!pdf) pdf = _POPPLER_MAKE_SHARED_PDFDOC(p.file.c_str());
        if (!pdf || !pdf->isOk() || p.index < 1 || p.index > pdf->getNumPages()) {
            error = "a placed file's selected page can't be read: " + p.file;
            return false;
        }
        auto page = pdf->getPage(p.index);
        if (!same_page_geometry(page, p.geometry)) {
            error = "a placed file's selected page is missing or its layout changed: " + p.file;
            return false;
        }
        std::vector<Ref> found;
        std::string incompatible;
        auto check = [&](Object const &object, DictionaryRole role) {
            return reach(object, role, pdf->getXRef(), visited[p.file], found, &incompatible);
        };
        bool ok = true;
        if (auto resources = page->getResourceDictObject()) ok = check(*resources, DictionaryRole::Resources);
        if (auto group = page->getGroup(); ok && group) {
            Object copy(group->copy(pdf->getXRef()));
            ok = check(copy, DictionaryRole::Regular);
        }
        if (!ok) {
            error = incompatible.empty() ? "a placed page uses too many objects: " + p.file
                                        : "a placed PDF uses PDF 2.0 features: " + incompatible;
            return false;
        }
    }
    return true;
}

bool splice_placed_pages(std::string const &path, std::vector<PlacedPage> const &pages,
                         std::vector<InkPicture> const &pictures, PlacedPageOptions options,
                         std::string &error, bool &conditional_layers)
{
    error.clear();
    conditional_layers = false;
    if (pages.empty() && pictures.empty()) return true;
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    auto out = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
    if (!out || !out->isOk()) {
        error = "the PDF just written can't be read back";
        return false;
    }
    XRef *xref = out->getXRef();

    // The stand-ins, by their marker, and the plates, by the name of their ink.
    std::map<std::string, Ref> stand_ins;
    std::map<std::string, Ref> plates;
    for (int num = 1; num < xref->getNumObjects(); ++num) {
        auto *entry = xref->getEntry(num, false);
        if (!entry || entry->type == xrefEntryFree) continue;
        int const gen = entry->type == xrefEntryUncompressed ? entry->gen : 0;
        Object o = xref->fetch(num, gen);
        if (o.isArray() && o.arrayGetLength() == 4 && o.arrayGet(0).isName("Separation")) {
            if (auto const name = o.arrayGet(1); name.isName()) plates.try_emplace(std::string(name.getNameString()), Ref{num, gen});
        }
        if (entry->type != xrefEntryUncompressed) continue;
        if (!o.isStream() || !o.getStream()->getDict()->lookup("Subtype").isName("Form")) continue;
        auto const length = o.getStream()->getDict()->lookup("Length");
        if (length.isInt() && length.getInt() > 4096) continue;
        auto const content = decoded(o);
        // Only the entire empty marked-content sequence identifies a
        // placeholder. A partial match in ordinary artwork is insufficient.
        if (content.find("/PROOFStandIn") == std::string::npos) continue;
        std::istringstream tokens(content);
        std::string marker, begin, end, extra;
        if (!(tokens >> marker >> begin >> end) || !marker.starts_with("/PROOFStandIn") ||
            begin != "BMC" || end != "EMC" || (tokens >> extra)) continue;
        if (!stand_ins.emplace(marker, Ref{num, entry->gen}).second) {
            error = "duplicate placeholder for a placed page or spot picture";
            return false;
        }
    }
    for (auto const &p : pictures) {
        if (!stand_ins.count(p.marker)) {
            error = "the place of a picture in a spot ink wasn't found in the PDF";
            return false;
        }
        if (!plates.count(p.ink)) {
            error = "the plate of a picture in a spot ink wasn't found in the PDF";
            return false;
        }
    }
    for (auto const &p : pages) {
        if (!stand_ins.count(p.marker)) {
            error = "the place of a placed page wasn't found in the PDF";
            return false;
        }
    }

    PdfUpdate update(path, xref);
    if (!update.ok()) {
        error = update.error();
        return false;
    }
    auto &text = update.text();
    int next = xref->getNumObjects();

    // Each placed file's objects, renumbered past what is there.
    std::map<std::string, Source> sources;
    PlacedLayers layers;
    bool membership = false;
    for (auto const &p : pages) {
        if (sources.count(p.file)) continue;
        auto pdf = _POPPLER_MAKE_SHARED_PDFDOC(p.file.c_str());
        if (!pdf || !pdf->isOk() || pdf->getNumPages() < 1) {
            error = "a placed file can't be read: " + p.file;
            return false;
        }
        std::set<std::pair<int, int>> seen;
        std::vector<Ref> found;
        bool ok = true;
        std::string incompatible;
        // A file may supply several different pages. Copy the union of their resources,
        // once, with one renumbering offset for the file, including shared fonts/pictures.
        for (auto const &selected : pages) {
            if (selected.file != p.file) continue;
            auto *page = selected.index >= 1 && selected.index <= pdf->getNumPages()
                             ? pdf->getPage(selected.index) : nullptr;
            if (!same_page_geometry(page, selected.geometry)) {
                error = "a placed file's selected page is missing or its layout changed: " + p.file;
                return false;
            }
            if (auto *resources = page->getResourceDictObject()) {
                ok = ok && reach(*resources, DictionaryRole::Resources, pdf->getXRef(), seen, found,
                                 options.pdf17 ? &incompatible : nullptr, &membership);
            }
            if (auto *group = page->getGroup()) {
                Object copy(group->copy(pdf->getXRef()));
                ok = ok && reach(copy, DictionaryRole::Regular, pdf->getXRef(), seen, found,
                                 options.pdf17 ? &incompatible : nullptr, &membership);
            }
        }
        if (!ok) {
            error = incompatible.empty() ? "a placed page uses too many objects: " + p.file
                                        : "a placed PDF uses PDF 2.0 features: " + incompatible;
            return false;
        }
        Source source{pdf, unsigned(next - 1)};
        if (!collect_layers(source, found, xref, layers)) {
            error = "a placed PDF has too many or too deeply nested layer settings";
            return false;
        }
        int last = next - 1;
        for (auto const &r : found) {
            Object o = pdf->getXRef()->fetch(r);
            Ref const to{int(r.num + source.offset), r.gen};
            update.begin(to);
            PDFDoc::writeObject(&o, &text, pdf->getXRef(), source.offset, nullptr, cryptRC4, 0, to, nullptr);
            update.end();
            last = std::max(last, to.num);
        }
        next = last + 1;
        sources.emplace(p.file, std::move(source));
    }

    // Each stand-in, now its page.
    for (auto const &p : pages) {
        auto const &source = sources.at(p.file);
        auto *page = source.pdf->getPage(p.index);
        auto *from = source.pdf->getXRef();
        Ref const at = stand_ins.at(p.marker);
        std::string content;
        Object contents = page->getContents();
        if (contents.isArray()) {
            for (int i = 0; i < contents.arrayGetLength(); ++i) {
                Object part = contents.arrayGet(i);
                content += decoded(part);
                content += "\n";
            }
        } else {
            content = decoded(contents);
        }
        // We generate the outer Form. Its resource graph above keeps
        // the original streams and filters of the placed PDF.
        if (options.compress_content) {
            content = deflate_bytes(content.data(), content.size());
            if (content.empty()) {
                error = "a placed page's content can't be compressed";
                return false;
            }
        }
        auto const &crop = page->getCropBox();
        update.begin(at);
        text << "<< /Type /XObject /Subtype /Form /BBox [" << number(crop.x1) << " " << number(crop.y1) << " "
             << number(crop.x2) << " " << number(crop.y2) << "]";
        // /Rotate belongs to a page, not a Form. Keep the original /BBox
        // and stream, mapping the turned crop to display_box() in PDF units.
        switch (p.geometry.rotation) {
            case 90:
                text << " /Matrix [0 -1 1 0 " << number(-crop.y1) << " " << number(crop.x2) << "]";
                break;
            case 180:
                text << " /Matrix [-1 0 0 -1 " << number(crop.x2) << " " << number(crop.y2) << "]";
                break;
            case 270:
                text << " /Matrix [0 1 -1 0 " << number(crop.y2) << " " << number(-crop.x1) << "]";
                break;
        }
        text << " /Resources ";
        if (auto *resources = page->getResourceDictObject(); resources && resources->isDict()) {
            PDFDoc::writeObject(resources, &text, from, source.offset, nullptr, cryptRC4, 0, at, nullptr);
        } else {
            text << "<< >>";
        }
        if (auto *group = page->getGroup()) {
            text << " /Group ";
            Object copy(group->copy(from));
            PDFDoc::writeObject(&copy, &text, from, source.offset, nullptr, cryptRC4, 0, at, nullptr);
        }
        if (options.compress_content) text << " /Filter /FlateDecode";
        text << " /Length " << std::to_string(content.size()) << " >>\nstream\n" << content << "\nendstream";
        update.end();
    }

    // Each stand-in of a picture, now the picture.
    for (auto const &p : pictures) {
        auto image = [&](Ref const &at, std::string const &space, std::string const &data, std::string const &more) {
            update.begin(at);
            text << "<< /Type /XObject /Subtype /Image /Width " << std::to_string(p.width) << " /Height "
                 << std::to_string(p.height) << " /BitsPerComponent " << std::to_string(p.bits) << " /ColorSpace " << space << more;
            if (p.interpolate) text << " /Interpolate " << (*p.interpolate ? "true" : "false");
            text << " /Filter /FlateDecode";
            if (p.bits == 8) {
                text << " /DecodeParms << /Predictor 15 /Colors 1 /BitsPerComponent 8 /Columns "
                     << std::to_string(p.width) << " >>";
            }
            text << " /Length " << std::to_string(data.size()) << " >>\nstream\n" << data << "\nendstream";
            update.end();
        };
        std::string more;
        // Very light tints must not use exponent notation in a PDF number.
        if (p.tint < 1.0) more += std::format(" /Decode [0 {:.12f}]", p.tint);
        if (!p.alpha.empty()) {
            Ref const mask{next++, 0};
            image(mask, "/DeviceGray", p.alpha, "");
            more += " /SMask " + std::to_string(mask.num) + " 0 R";
        }
        auto const plate = plates.at(p.ink);
        image(stand_ins.at(p.marker), std::to_string(plate.num) + " " + std::to_string(plate.gen) + " R", p.samples, more);
    }

    if (!write_layers(update, xref, layers, options.layer_switches, error)) return false;
    update.finish(next);
    out.reset();
    sources.clear();
    if (!update.write()) {
        error = "the placed pages and pictures couldn't be written into the PDF";
        return false;
    }
    conditional_layers = membership || !layers.usage.empty() ||
        std::any_of(layers.groups.begin(), layers.groups.end(), [](auto const &group) { return group.hidden; });
    return true;
}
#else
bool placed_pages_pdf17_compatible(std::vector<PlacedPage> const &pages, std::string &error)
{
    if (pages.empty()) return true;
    error = "this build can't put placed pages into a PDF";
    return false;
}

std::string packed_samples(std::vector<std::uint8_t> const &, unsigned, unsigned, unsigned) { return {}; }

bool splice_placed_pages(std::string const &, std::vector<PlacedPage> const &pages, std::vector<InkPicture> const &pictures,
                         PlacedPageOptions, std::string &error, bool &conditional_layers)
{
    conditional_layers = false;
    if (pages.empty() && pictures.empty()) return true;
    error = "this build can't put placed pages into a PDF";
    return false;
}
#endif

#if defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
namespace {

/// The longer side of a thumbnail in pixels, whatever the size of the page.
constexpr int THUMBNAIL_PIXELS = 128;

struct Thumbnail
{
    int width = 0, height = 0;
    std::string pixels; ///< Eight bits each of red, green and blue, deflated.
};

struct Release
{
    void operator()(gpointer object) const { g_object_unref(object); }
    void operator()(cairo_surface_t *surface) const { cairo_surface_destroy(surface); }
    void operator()(cairo_t *cr) const { cairo_destroy(cr); }
};

/// The page's crop box on white. Annotations stay out, as they do for placed pages on screen.
Thumbnail draw_thumbnail(PopplerPage *page, std::string &error)
{
    double w = 0, h = 0;
    poppler_page_get_size(page, &w, &h);
    if (!std::isfinite(w) || !std::isfinite(h) || w <= 0 || h <= 0) {
        error = "it has no area";
        return {};
    }
    double const scale = THUMBNAIL_PIXELS / std::max(w, h);
    Thumbnail drawn;
    drawn.width = std::max(1, int(std::lround(w * scale)));
    drawn.height = std::max(1, int(std::lround(h * scale)));
    std::unique_ptr<cairo_surface_t, Release> const surface(
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, drawn.width, drawn.height));
    std::unique_ptr<cairo_t, Release> const cr(cairo_create(surface.get()));
    if (cairo_status(cr.get()) == CAIRO_STATUS_SUCCESS) {
        cairo_save(cr.get());
        cairo_scale(cr.get(), drawn.width / w, drawn.height / h);
        poppler_page_render_full(page, cr.get(), FALSE, POPPLER_RENDER_ANNOTS_NONE);
        cairo_restore(cr.get());
        // The paper goes under the finished page, as in Poppler's own tools.
        cairo_set_operator(cr.get(), CAIRO_OPERATOR_DEST_OVER);
        cairo_set_source_rgb(cr.get(), 1, 1, 1);
        cairo_paint(cr.get());
        cairo_surface_flush(surface.get());
    }
    auto const *data = cairo_image_surface_get_data(surface.get());
    if (auto const status = cairo_status(cr.get()); status != CAIRO_STATUS_SUCCESS || !data) {
        error = cairo_status_to_string(status);
        return {};
    }
    auto const stride = std::size_t(cairo_image_surface_get_stride(surface.get()));
    std::string rgb;
    rgb.reserve(std::size_t(drawn.width) * drawn.height * 3);
    for (int y = 0; y < drawn.height; ++y) {
        auto const *row = reinterpret_cast<std::uint32_t const *>(data + y * stride);
        for (int x = 0; x < drawn.width; ++x) {
            for (int shift : {16, 8, 0}) rgb += char((row[x] >> shift) & 0xff);
        }
    }
    drawn.pixels = deflate_bytes(rgb.data(), rgb.size());
    // Flate reserves room for an incompressible page. Release that slack
    // before collecting all the previews, especially for simple artwork.
    drawn.pixels.shrink_to_fit();
    if (drawn.pixels.empty()) error = "its picture can't be compressed";
    return drawn;
}

/// Why thumbnails that add more than `limit` bytes are refused.
std::string too_large(std::size_t limit)
{
    gchar *size = g_format_size_full(limit, G_FORMAT_SIZE_IEC_UNITS);
    std::string text = std::string("together they need more than the limit of ") + size +
                       ", so export fewer pages at a time or leave them out";
    g_free(size);
    return text;
}

/// All pages of the PDF, which is closed again when this returns. It stops at the page that makes the
/// pictures larger than `limit`.
std::vector<Thumbnail> draw_thumbnails(std::string const &path, std::size_t limit, std::string &error)
{
    gchar *absolute = g_canonicalize_filename(path.c_str(), nullptr);
    gchar *uri = g_filename_to_uri(absolute, nullptr, nullptr);
    g_free(absolute);
    std::unique_ptr<PopplerDocument, Release> const pdf(
        uri ? poppler_document_new_from_file(uri, nullptr, nullptr) : nullptr);
    g_free(uri);
    int const count = pdf ? poppler_document_get_n_pages(pdf.get()) : 0;
    if (count < 1) {
        error = "the PDF just written can't be read back";
        return {};
    }
    std::vector<Thumbnail> drawn;
    std::size_t total = 0;
    for (int i = 0; i < count; ++i) {
        std::unique_ptr<PopplerPage, Release> const page(poppler_document_get_page(pdf.get(), i));
        std::string why;
        if (page) {
            drawn.push_back(draw_thumbnail(page.get(), why));
        } else {
            why = "it can't be read back";
        }
        if (!why.empty()) {
            error = "page " + std::to_string(i + 1) + " can't be drawn, " + why;
            return {};
        }
        auto const storage = drawn.back().pixels.capacity() + sizeof(Thumbnail);
        if (storage > limit - total) {
            error = too_large(limit);
            return {};
        }
        total += storage;
    }
    return drawn;
}

/// A PDF name for `key`.
std::string pdf_name(std::string_view key)
{
    std::string out = "/";
    for (unsigned char c : key) {
        if (c > 0x20 && c < 0x7f && std::string_view("#()<>[]{}/%").find(char(c)) == std::string_view::npos) {
            out += char(c);
        } else {
            out += std::format("#{:02X}", unsigned(c));
        }
    }
    return out;
}

} // namespace

bool embed_thumbnails(std::string const &path, std::string &error, std::size_t limit)
{
    error.clear();
    auto drawn = draw_thumbnails(path, limit, error);
    // Poppler's glib side drops these settings with its last document. The core needs them.
    if (!globalParams) globalParams = _POPPLER_NEW_GLOBAL_PARAMS();
    if (!error.empty()) return false;

    auto pdf = _POPPLER_MAKE_SHARED_PDFDOC(path.c_str());
    if (!pdf || !pdf->isOk() || pdf->getNumPages() != int(drawn.size())) {
        error = "the PDF just written can't be read back";
        return false;
    }
    XRef *xref = pdf->getXRef();
    PdfUpdate update(path, xref);
    if (!update.ok()) {
        error = update.error();
        return false;
    }
    auto &text = update.text();
    int next = xref->getNumObjects();
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        auto const unreadable = [&] {
            error = "page " + std::to_string(i + 1) + " can't be read back";
            return false;
        };
        auto *page = pdf->getPage(int(i) + 1);
        if (!page) return unreadable();
        Ref const at = page->getRef();
        Object const object = xref->fetch(at);
        if (!object.isDict()) return unreadable();
        // Taken out, so that its pixels aren't kept twice for longer than this page.
        auto const picture = std::move(drawn[i]);
        Ref const thumb{next++, 0};
        update.begin(thumb);
        text << "<< /Type /XObject /Subtype /Image /Width " << std::to_string(picture.width) << " /Height "
             << std::to_string(picture.height) << " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode /Length "
             << std::to_string(picture.pixels.size()) << " >>\nstream\n" << picture.pixels << "\nendstream";
        update.end();
        // The page keeps its number, which links go by, and every entry it has.
        update.begin(at);
        text << "<<";
        Dict *dict = object.getDict();
        for (int k = 0; k < dict->getLength(); ++k) {
            std::string_view const key = dict->getKey(k);
            if (key == "Thumb") continue;
            text << " " << pdf_name(key) << " ";
            Object value = dict->getValNF(k).copy();
            PDFDoc::writeObject(&value, &text, xref, 0, nullptr, cryptRC4, 0, at, nullptr);
        }
        text << " /Thumb " << std::to_string(thumb.num) << " 0 R >>";
        update.end();
        if (text.text.size() > limit) {
            error = too_large(limit);
            return false;
        }
    }
    update.finish(next);
    if (text.text.size() > limit) {
        error = too_large(limit);
        return false;
    }
    pdf.reset();
    if (!update.write()) {
        error = "they couldn't be written into the file";
        return false;
    }
    return true;
}
#else
bool embed_thumbnails(std::string const &, std::string &error, std::size_t)
{
    error = "this build can't draw them";
    return false;
}
#endif

} // namespace Inkscape::Extension::Internal::PdfBuilder

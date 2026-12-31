// SPDX-License-Identifier: GPL-2.0-or-later
#include "rgb-overprint.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <vector>

#include <Dict.h>
#include <PDFDoc.h>
#include <Page.h>
#include <Parser.h>
#include <Stream.h>
#include <XRef.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "poppler-transition-api.h"
#include "util/scope_exit.h"

namespace Inkscape::Extension::Internal {
namespace {

constexpr std::size_t CONTENT_LIMIT = 8u << 20;

bool bounded_contents(Object &contents, bool require_pairs, std::size_t *remaining = nullptr,
                      std::string *decoded = nullptr, bool check_forms = false)
{
    std::string bytes;
    auto append = [&](Object &object) {
        if (!object.isStream()) return false;
        auto *stream = object.getStream();
#if POPPLER_CHECK_VERSION(26, 0, 0)
        if (!stream->rewind()) return false;
#else
        stream->reset();
#endif
        for (int c; (c = stream->getChar()) != EOF;) {
            if (bytes.size() == CONTENT_LIMIT || (remaining && !*remaining)) { stream->close(); return false; }
            if (remaining) --*remaining;
            bytes += char(c);
        }
        stream->close();
        return true;
    };
    if (contents.isStream()) {
        if (!append(contents)) return false;
    } else if (contents.isArray() && contents.arrayGetLength() <= 256) {
        for (int i = 0; i < contents.arrayGetLength(); ++i) {
            auto stream = contents.arrayGet(i);
            if (!append(stream)) return false;
        }
    } else return false;
    // Only a fast exclusion: the parser below distinguishes names from strings/comments.
    if (require_pairs && bytes.find("MultiChannelPaint") == bytes.npos &&
        !(check_forms && bytes.find("Do") != bytes.npos)) return false;
    if (decoded) *decoded = std::move(bytes);
    return true;
}

bool full_state(Object const &s, bool overprint)
{
    if (!s.isDict() || !s.dictLookup("BM").isName("Normal")) return false;
    for (auto key : {"op", "OP"}) {
        auto v = s.dictLookup(key);
        if (!v.isBool() || v.getBool() != overprint) return false;
    }
    auto mode = s.dictLookup("OPM");
    if (!mode.isInt() || mode.getInt() != 1) return false;
    for (auto key : {"ca", "CA"}) {
        auto v = s.dictLookup(key);
        if (!v.isNum() || v.getNum() != 1) return false;
    }
    for (int i = 0; i < s.dictGetLength(); ++i) {
        std::string_view key(s.getDict()->getKey(i));
        auto v = s.dictGetVal(i);
        if (key == "Type" && v.isName("ExtGState")) continue;
        if (key == "BM" || key == "op" || key == "OP" || key == "OPM" || key == "ca" || key == "CA") continue;
        if (key == "SA" && v.isBool()) continue;
        if (key == "AIS" && v.isBool() && !v.getBool()) continue;
        if (key == "SMask" && (v.isName("None") || (v.isDict() && v.dictLookup("S").isName("Luminosity") &&
                                                    v.dictLookup("G").isStream()))) continue;
        return false;
    }
    return !s.dictLookup("SMask").isNull();
}

using Names = std::set<std::string>;

struct FormChange {
    Names states;
    std::string contents;
};

struct Changes {
    Names page;
    std::map<std::string, FormChange> forms;
};

// Count placements, not distinct streams. A cycle or a wide tree of repeated
// calls must stay inside the same page-wide limits as ordinary leaf Forms.
struct FormCalls {
    struct Call {
        Object stream;
        unsigned depth;
        std::string name; // Only set for direct placements under a neutral parent state.
    };
    bool add(Object stream, unsigned depth, std::string name = {})
    {
        if (calls.size() == 64 || depth > 8) return false;
        calls.push_back({std::move(stream), depth, std::move(name)});
        return true;
    }

    std::vector<Call> calls;
    std::size_t bytes_left = CONTENT_LIMIT;
    unsigned tokens_left = 1'000'000;
    bool uses_mask = false;
};

/// Inspect one stream. The caller moves it out of the queue before we add
/// children. Parse them only after this parser has released the parent stream.
std::optional<Names> form_states(FormCalls::Call call, FormCalls &forms, Object const &page_states,
                                 Object const &page_images, XRef *xref)
{
    auto &form = call.stream;
    auto resources = form.getStream()->getDict()->lookup("Resources");
    if (!resources.isNull() && !resources.isDict()) return {};
    struct Resource { Object object; bool inherited = false; };
    auto lookup = [&](char const *kind, char const *name, Object const &fallback) -> Resource {
        if (resources.isDict()) {
            auto local = resources.dictLookup(kind);
            if (local.isDict()) {
                auto object = local.dictLookup(name);
                if (!object.isNull()) return {std::move(object)};
            } else if (!local.isNull()) return {};
        }
        // Only direct placements can fall back to the page. At a deeper
        // level a parent could supply a different resource under this name.
        if (call.depth != 1 || !fallback.isDict()) return {};
        return {fallback.dictLookup(name), true};
    };
    static std::set<std::string_view> const allowed = {
        "q", "Q", "cm", "w", "J", "j", "M", "d", "ri", "i",
        "m", "l", "c", "v", "y", "h", "re", "W", "W*", "n",
        "S", "s", "f", "F", "f*", "B", "B*", "b", "b*",
        "g", "G", "rg", "RG", "k", "K", "sh", "gs", "Do", "BX", "EX"
    };
    ::Parser parser(xref, &form, false);
    std::vector<Object> args;
    Names inherited;
    unsigned saves = 0;
    while (forms.tokens_left) {
        --forms.tokens_left;
        auto object = parser.getObj();
        if (object.isEOF()) {
            if (!args.empty() || saves) return {};
            return inherited;
        }
        if (object.isError()) return {};
        if (!object.isCmd()) {
            if (args.size() == 64) return {};
            args.push_back(std::move(object));
            continue;
        }
        std::string_view op(object.getCmd());
        if (!allowed.count(op)) return {};
        if (op == "q") {
            if (!args.empty() || saves == 256) return {};
            ++saves;
        } else if (op == "Q") {
            if (!args.empty() || !saves) return {};
            --saves;
        } else if (op == "gs") {
            if (args.size() != 1 || !args[0].isName()) return {};
            auto const *name = args[0].getName();
            auto [state, from_page] = lookup("ExtGState", name, page_states);
            if ((!full_state(state, false) && !full_state(state, true)) ||
                !state.dictLookup("SMask").isName("None")) return {};
            if (from_page) inherited.insert(name);
        } else if (op == "Do") {
            if (args.size() != 1 || !args[0].isName()) return {};
            auto [child, from_page] = lookup("XObject", args[0].getName(), page_images);
            if (!child.isStream()) return {};
            auto subtype = child.getStream()->getDict()->lookup("Subtype");
            if (subtype.isName("Form")) {
                if (from_page || !forms.add(std::move(child), call.depth + 1)) return {};
            } else if (!subtype.isName("Image")) return {};
        }
        args.clear();
    }
    return {};
}

#if POPPLER_CHECK_VERSION(26, 8, 0)
// A transparency group has its own backdrop and colour space. Only copy
// ordinary Form streams with local resources and no replacement content.
bool local_form(Dict *dict)
{
    for (auto key : {"Group", "Ref", "F", "FFilter", "FDecodeParms", "OPI", "OC"}) {
        if (!dict->lookup(key).isNull()) return false;
    }
    auto type = dict->lookup("FormType");
    if (!type.isNull() && (!type.isInt() || type.getInt() != 1)) return false;
    auto numbers = [](Object const &array, int n) {
        if (!array.isArray() || array.arrayGetLength() != n) return false;
        for (int i = 0; i < n; ++i) {
            auto v = array.arrayGet(i);
            if (!v.isNum() || !std::isfinite(v.getNum())) return false;
        }
        return true;
    };
    auto bbox = dict->lookup("BBox");
    auto matrix = dict->lookup("Matrix");
    return numbers(bbox, 4) && bbox.arrayGet(0).getNum() < bbox.arrayGet(2).getNum() &&
           bbox.arrayGet(1).getNum() < bbox.arrayGet(3).getNum() && (matrix.isNull() || numbers(matrix, 6));
}
#endif

/// Qualify a page or a self-contained direct Form. Keep the two dictionaries
/// separate even when their state names or indirect references are identical.
/// A Form cannot place another object or use a mask in this path.
std::optional<Names> marked_states(Object &contents, Dict *resources, FormCalls &forms, XRef *xref, Changes *page)
{
    auto states = resources->lookup("ExtGState");
    auto shadings = resources->lookup("Shading");
    auto xobjects = resources->lookup("XObject");
    if ((!states.isDict() && !states.isNull()) || (!shadings.isDict() && !shadings.isNull())) return {};
    if (!page && (!states.isDict() || !shadings.isDict())) return {};
    struct Pair { bool valid = true; unsigned shades = 0; std::string second; };
    std::vector<Pair> pairs;
    std::vector<int> marks;
    std::vector<std::string> saves;
    std::string current;
    std::map<std::string, std::vector<int>> uses;
    ::Parser parser(xref, &contents, false);
    std::vector<Object> args;
    auto active = [&] {
        for (auto it = marks.rbegin(); it != marks.rend(); ++it) if (*it >= 0) return *it;
        return -1;
    };
    static std::set<std::string_view> const allowed = {
        "q", "Q", "cm", "m", "l", "c", "v", "y", "h", "re", "W", "W*", "n", "gs", "sh", "BX", "EX", "ri"
    };
    unsigned page_tokens = 1'000'000;
    auto &remaining = page ? page_tokens : forms.tokens_left;
    while (remaining) {
        --remaining;
        auto obj = parser.getObj();
        if (obj.isEOF()) {
            if (!args.empty() || !marks.empty() || !saves.empty()) return {};
            // Parse Forms after the page: a malformed file may alias their streams.
            // Bound the extra work across all Forms, including repeated placements.
            for (std::size_t i = 0; page && i < forms.calls.size(); ++i) {
                auto call = std::move(forms.calls[i]);
                std::string bytes;
                if (!bounded_contents(call.stream, false, &forms.bytes_left, &bytes)) return {};
#if POPPLER_CHECK_VERSION(26, 8, 0)
                if (!call.name.empty() && !forms.uses_mask && bytes.find("MultiChannelPaint") != bytes.npos) {
                    auto *dict = call.stream.getStream()->getDict();
                    auto own = dict->lookup("Resources");
                    if (own.isDict() && local_form(dict)) {
                        auto local = marked_states(call.stream, own.getDict(), forms, xref, nullptr);
                        if (local && !local->empty()) {
                            page->forms.try_emplace(call.name, FormChange{std::move(*local), std::move(bytes)});
                            continue;
                        }
                    }
                }
#endif
                auto inherited = form_states(std::move(call), forms, states, xobjects, xref);
                if (!inherited) return {};
                for (auto const &name : *inherited) uses[name].push_back(-1);
            }
            Names result;
            for (auto const &[name, places] : uses) {
                if (std::all_of(places.begin(), places.end(), [&](int i) {
                    return i >= 0 && pairs[i].valid && pairs[i].shades == 2 && pairs[i].second == name;
                })) result.insert(name);
            }
            if (!page) {
                for (auto const &pair : pairs) {
                    if (!pair.valid || pair.shades != 2 || !result.count(pair.second)) return {};
                }
            }
            return result;
        }
        if (obj.isError()) return {};
        if (!obj.isCmd()) {
            if (args.size() == 64) return {};
            args.push_back(std::move(obj));
            continue;
        }
        std::string_view op(obj.getCmd());
        int const in = active();
        if (op == "BI") return {}; // Inline image bytes require their own parser path.
        if (!page && op != "BDC" && op != "BMC" && op != "EMC" && !allowed.count(op)) return {};
        if (!page && op == "sh" && in < 0) return {};
        if (op == "BDC" || op == "BMC") {
            if (args.empty() || !args[0].isName() || marks.size() == 256) return {};
            if (!page && (in >= 0 || !args[0].isName("MultiChannelPaint") ||
                          (op == "BDC" ? args.size() != 2 || !args[1].isDict() : args.size() != 1))) return {};
            if (in >= 0) pairs[in].valid = false; // Nested marked paints need separate qualification.
            if (args[0].isName("MultiChannelPaint")) {
                if (pairs.size() == 4096) return {};
                marks.push_back(int(pairs.size()));
                pairs.emplace_back();
                if (in >= 0) pairs.back().valid = false;
            } else marks.push_back(-1);
        } else if (op == "EMC") {
            if (marks.empty() || !args.empty()) return {};
            marks.pop_back();
        } else {
            if (in >= 0 && !allowed.count(op)) pairs[in].valid = false;
            if (op == "q") {
                if (!args.empty() || saves.size() == 256) return {};
                saves.push_back(current);
            } else if (op == "Q") {
                if (!args.empty() || saves.empty()) return {};
                current = std::move(saves.back());
                saves.pop_back();
            } else if (op == "gs") {
                if (args.size() != 1 || !args[0].isName()) return {};
                if (!states.isDict()) return {};
                current = args[0].getName();
                auto full = states.dictLookup(current.c_str());
                if (!full_state(full, false) && !full_state(full, true)) return {};
                if (!full.dictLookup("SMask").isName("None")) {
                    if (!page) return {};
                    forms.uses_mask = true;
                }
                uses[current].push_back(in);
            } else if (op == "Do") {
                if (args.size() != 1 || !args[0].isName() || !xobjects.isDict()) return {};
                auto object = xobjects.dictLookup(args[0].getName());
                if (!object.isStream()) return {};
                auto subtype = object.getStream()->getDict()->lookup("Subtype");
                if (subtype.isName("Form")) {
                    if (!current.empty() && !states.dictLookup(current.c_str()).dictLookup("SMask").isName("None")) return {};
                    bool const neutral = in < 0 && (current.empty() || full_state(states.dictLookup(current.c_str()), false));
                    if (!forms.add(std::move(object), 1, neutral ? args[0].getName() : "")) return {};
                } else if (!subtype.isName("Image")) return {};
                if (!current.empty()) uses[current].push_back(-1);
            } else if (op == "sh" && in >= 0) {
                auto &pair = pairs[in];
                if (args.size() != 1 || !args[0].isName()) return {};
                if (!shadings.isDict() || !states.isDict() || current.empty()) return {};
                auto shade = shadings.dictLookup(args[0].getName());
                auto s = states.dictLookup(current.c_str());
                if (!shade.isDict()) return {};
                auto type = shade.dictLookup("ShadingType");
                auto space = shade.dictLookup("ColorSpace");
                bool const first = pair.shades++ == 0;
                bool const separation = space.isArray() && space.arrayGetLength() == 4 &&
                                        space.arrayGet(0).isName("Separation") &&
                                        space.arrayGet(1).isName() && !space.arrayGet(1).isName("All") && !space.arrayGet(1).isName("None");
                if (!type.isInt() || (type.getInt() != 2 && type.getInt() != 3) ||
                    !full_state(s, !first) || (first ? !separation : !space.isName("DeviceRGB"))) pair.valid = false;
                if (!first) pair.second = current;
            } else if (in < 0 && !current.empty() &&
                       (op == "sh" || op == "f" || op == "F" || op == "f*" || op == "S" || op == "B" || op == "B*" ||
                        op == "b" || op == "b*" || op == "s" || op == "Tj" || op == "TJ" || op == "'" || op == "\"")) {
                uses[current].push_back(-1); // A state that escapes EMC must not change later paint.
            }
        }
        args.clear();
    }
    return {};
}

Changes page_changes(Page &page, XRef *xref)
{
    auto group = page.getGroup();
    if (!group || !group->lookup("S").isName("Transparency") || !group->lookup("CS").isName("DeviceRGB")) return {};
    auto knockout = group->lookup("K");
    if (!knockout.isNull() && (!knockout.isBool() || knockout.getBool())) return {};
    auto contents = page.getContents();
    auto *resources = page.getResourceDict();
    if (!resources) return {};
    bool check_forms = false;
#if POPPLER_CHECK_VERSION(26, 8, 0)
    check_forms = resources->lookup("XObject").isDict();
#endif
    if (!bounded_contents(contents, true, nullptr, nullptr, check_forms)) return {};
    Changes changes;
    FormCalls forms;
    auto names = marked_states(contents, resources, forms, xref, &changes);
    if (!names) return {};
    changes.page = std::move(*names);
    return changes;
}

void apply_states(Object &resources, Names const &names)
{
    if (names.empty()) return;
    auto states = resources.dictLookup("ExtGState").deepCopy();
    for (auto const &name : names) {
        auto state = states.dictLookup(name.c_str()).deepCopy();
#if POPPLER_CHECK_VERSION(26, 4, 0)
        state.getDict()->set("BM", Object::name("Multiply"));
#else
        state.getDict()->set("BM", Object(objName, "Multiply"));
#endif
        states.getDict()->set(name.c_str(), std::move(state));
    }
    resources.getDict()->set("ExtGState", std::move(states));
}

#if POPPLER_CHECK_VERSION(26, 8, 0)
void apply_forms(Object &resources, std::map<std::string, FormChange> const &changes, XRef *xref)
{
    if (changes.empty()) return;
    auto images = resources.dictLookup("XObject").deepCopy();
    for (auto const &[name, change] : changes) {
        auto image = images.dictLookup(name.c_str());
        auto dict = image.getStream()->getDict()->copy(xref);
        auto own = dict->lookup("Resources").deepCopy();
        apply_states(own, change.states);
        dict->set("Resources", std::move(own));
        // Copy only decoded bytes. Reusing the source filters would decode
        // the drawing twice. addStreamObject supplies the new byte count.
        for (auto key : {"Length", "Filter", "DecodeParms", "DL"}) dict->remove(key);
        auto const ref = xref->addStreamObject(std::move(dict),
            std::vector<char>(change.contents.begin(), change.contents.end()), StreamCompression::None);
        images.getDict()->set(name.c_str(), Object(ref));
    }
    resources.getDict()->set("XObject", std::move(images));
}
#endif

} // namespace

std::optional<std::string> rgb_overprint_preview(PDFDoc &pdf)
{
    // A disposable appearance PDF is deliberately bounded. Large jobs retain existing handling.
    if (pdf.isEncrypted() || pdf.getNumPages() > 256 || pdf.getBaseStream()->getLength() > (100u << 20)) return {};
    // Check the aggregate cost before changing any page or adding streams.
    std::map<int, Changes> planned;
    std::size_t form_budget = 32u << 20;
    auto *xref = pdf.getXRef();
    for (int i = 1; i <= pdf.getNumPages(); ++i) {
        auto *page = pdf.getPage(i);
        if (!page) continue;
        auto changes = page_changes(*page, xref);
        if (changes.page.empty() && changes.forms.empty()) continue;
        for (auto const &[name, form] : changes.forms) {
            if (form.contents.size() > form_budget) return {};
            form_budget -= form.contents.size();
        }
        planned.emplace(i, std::move(changes));
    }
    if (planned.empty()) return {};
    gchar *path = nullptr;
    int fd = g_file_open_tmp("proof-rgb-overprint-XXXXXX", &path, nullptr);
    if (fd < 0) return {};
    auto cleanup = scope_exit([&] { g_unlink(path); g_free(path); });
    std::unique_ptr<FILE, decltype(&std::fclose)> file(fdopen(fd, "w+b"), &std::fclose);
    if (!file) { g_close(fd, nullptr); return {}; }
    for (auto const &[i, changes] : planned) {
        auto *page = pdf.getPage(i);
        // Give only this page new resource references. A Form's original
        // stream and any states shared with other pages must stay intact.
        auto resources = page->getResourceDictObject()->deepCopy();
        apply_states(resources, changes.page);
#if POPPLER_CHECK_VERSION(26, 8, 0)
        apply_forms(resources, changes.forms, xref);
#endif
        auto object = xref->fetch(page->getRef()).deepCopy();
        object.getDict()->set("Resources", std::move(resources));
        xref->setModifiedObject(&object, page->getRef());
    }
    {
        FileOutStream output(file.get(), 0);
        if (pdf.saveAs(&output, writeForceRewrite) != 0) return {};
    }
    if (std::fflush(file.get()) || std::fseek(file.get(), 0, SEEK_END)) return {};
    long const size = std::ftell(file.get());
    if (size <= 0 || size > (256L << 20) || std::fseek(file.get(), 0, SEEK_SET)) return {};
    std::string bytes(std::size_t(size), '\0');
    if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size()) return {};
    return bytes;
}

} // namespace Inkscape::Extension::Internal

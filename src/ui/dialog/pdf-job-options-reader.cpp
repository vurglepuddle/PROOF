// SPDX-License-Identifier: GPL-2.0-or-later
#include "pdf-job-options-reader.h"

#include <charconv>
#include <cmath>
#include <set>
#include <utility>

namespace Inkscape::UI::Dialog::JobOptions {
namespace {

constexpr unsigned max_depth = 32;
constexpr std::string_view spaces = " \t\r\n\f";
constexpr std::string_view delimiters = " \t\r\n\f()<>[]{}/%";

struct Invalid {};

void require(bool ok)
{
    if (!ok) throw Invalid{};
}

using Namespace = std::vector<std::string>;

bool common(Namespace const &id)
{
    return id.size() == 3 && id[0] == "Adobe" && id[1] == "Common" && (id[2] == "1.0" || id[2] == "2.0");
}

DownsampleType downsample_type(std::string_view name)
{
    if (name == "Bicubic") return DownsampleType::Bicubic;
    if (name == "None") return DownsampleType::None;
    if (name == "Subsample") return DownsampleType::Subsample;
    if (name == "Average") return DownsampleType::Average;
    return DownsampleType::Other;
}

bool is_downsample_type(std::string_view key)
{
    return key == "ColorImageDownsampleType" || key == "GrayImageDownsampleType";
}

bool is_name_list(std::string_view key)
{
    return key == "CheckCompliance" || key == "AlwaysEmbed" || key == "NeverEmbed";
}

bool is_profile(std::string_view key)
{
    return key == "ColorSettingsFile" || key == "PDFXOutputIntentProfile" || key == "PDFXOutputConditionIdentifier";
}

Value request(bool made)
{
    return made ? Value(Request{}) : Value{};
}

// Only two fixed trailers are accepted. Nested dictionaries and mixed
// arrays are checked for syntax without building a tree of their contents.
class Reader {
public:
    explicit Reader(std::string_view bytes) : input(bytes) {}

    File read()
    {
        dictionary(1, Scope::Common);
        space();
        require(word() == "setdistillerparams");
        space();
        if (!input.empty()) {
            dictionary(1, Scope::Nested);
            space();
            require(word() == "setpagedevice");
            result.page_device = true;
            space();
            require(input.empty());
        }
        return std::move(result);
    }

private:
    enum class Scope { Common, Other, Nested };
    std::string_view input;
    unsigned tokens = 0;
    File result;
    std::set<Namespace> namespaces;

    void space()
    {
        while (!input.empty()) {
            if (input.front() == '%') {
                auto const end = input.find_first_of("\r\n");
                if (end == input.npos) {
                    input = {};
                    return;
                }
                input.remove_prefix(end);
            } else if (spaces.find(input.front()) != spaces.npos) {
                input.remove_prefix(1);
            } else {
                break;
            }
        }
    }

    bool take(std::string_view mark)
    {
        space();
        if (!input.starts_with(mark)) return false;
        require(++tokens <= 65536);
        input.remove_prefix(mark.size());
        return true;
    }

    // No whitespace is allowed between the slash and a literal name.
    std::string_view word()
    {
        require(++tokens <= 65536);
        auto const text = input.substr(0, input.find_first_of(delimiters));
        require(!text.empty() && text.size() <= 255);
        for (unsigned char c : text) require(c >= 33 && c <= 126);
        input.remove_prefix(text.size());
        return text;
    }

    char character()
    {
        require(!input.empty());
        char const c = input.front();
        input.remove_prefix(1);
        return c;
    }

    // The opening parenthesis has been consumed. Decode escapes only
    // into the short namespace components, never store a description.
    void literal(unsigned depth, std::string *part = nullptr)
    {
        unsigned level = 1;
        while (level) {
            char c = character();
            if (c == '\\') {
                c = character();
                if (c == '\n' || c == '\r') {
                    if (c == '\r' && input.starts_with('\n')) input.remove_prefix(1);
                    continue;
                }
                if (c >= '0' && c <= '7') {
                    unsigned octal = c - '0';
                    for (int i = 0; i < 2 && !input.empty() && input.front() >= '0' && input.front() <= '7'; ++i) {
                        octal = octal * 8 + (character() - '0');
                    }
                    c = static_cast<char>(octal & 255);
                } else if (part) {
                    require(c == '(' || c == ')' || c == '\\');
                }
            } else if (c == '(') {
                require(depth + level < max_depth);
                ++level;
            } else if (c == ')') {
                --level;
            }
            if (part && level) {
                require(part->size() < 255 && static_cast<unsigned char>(c) >= 32 && c != 127);
                part->push_back(c);
            }
        }
    }

    // The opening bracket has been consumed. Report whether the list holds a
    // literal name other than /None. Other elements are checked for syntax.
    bool names(unsigned depth)
    {
        bool found = false;
        while (!take("]")) {
            if (take("/")) found |= word() != "None";
            else value(depth, false);
        }
        return found;
    }

    // The opening parenthesis has been consumed. An unused profile or color
    // settings file is written as () or (None).
    bool names_profile(unsigned depth)
    {
        auto text = input;
        literal(depth);
        text.remove_suffix(input.size());
        return text != ")" && text != "None)";
    }

    Namespace identifier(unsigned depth)
    {
        require(depth < max_depth && take("["));
        Namespace id;
        while (!take("]")) {
            require(id.size() < 16 && take("("));
            literal(depth + 1, &id.emplace_back());
            require(!id.back().empty());
        }
        require(id.size() >= 3);
        return id;
    }

    void dictionary(unsigned depth, Scope scope)
    {
        require(depth <= max_depth && take("<<"));
        std::set<std::string_view> seen;
        Fields fields;
        Namespace id;
        while (!take(">>")) {
            require(take("/"));
            auto const key = word();
            require(seen.insert(key).second);
            if (scope != Scope::Nested && key == "Namespace") {
                id = identifier(depth + 1);
            } else if (scope != Scope::Nested && key == "OtherNamespaces") {
                require(scope == Scope::Common && take("["));
                while (!take("]")) dictionary(depth + 2, Scope::Other);
            } else if (scope == Scope::Common && is_downsample_type(key) && take("/")) {
                fields.emplace(key, downsample_type(word()));
            } else if (scope == Scope::Common && key == "ColorConversionStrategy" && take("/")) {
                auto const name = word();
                fields.emplace(key, request(name != "LeaveColorUnchanged" && name != "None"));
            } else if (scope == Scope::Common && is_name_list(key) && take("[")) {
                fields.emplace(key, request(names(depth + 2)));
            } else if (scope == Scope::Common && is_profile(key) && take("(")) {
                fields.emplace(key, request(names_profile(depth + 1)));
            } else {
                auto field = value(depth + 1, scope != Scope::Nested);
                if (scope != Scope::Nested) fields.emplace(key, std::move(field));
            }
        }
        if (scope == Scope::Common) {
            require(id.empty() || common(id));
            result.common = std::move(fields);
        } else if (scope == Scope::Other) {
            require(!id.empty() && !common(id) && namespaces.insert(id).second);
            if (id.size() == 3 && id[0] == "Adobe" && id[1] == "CreativeSuite" && id[2] == "2.0") {
                result.suite = std::move(fields);
            } else {
                result.other_namespaces = true;
            }
        }
    }

    Value value(unsigned depth, bool collect)
    {
        require(depth <= max_depth);
        space();
        if (input.starts_with("<<")) {
            dictionary(depth, Scope::Nested);
        } else if (take("<")) {
            constexpr std::string_view hex = "0123456789abcdefABCDEF";
            for (char c = character(); c != '>'; c = character()) {
                require(spaces.find(c) != spaces.npos || hex.find(c) != hex.npos);
            }
        } else if (take("(")) {
            literal(depth);
        } else if (take("/")) {
            word();
        } else if (take("[")) {
            std::vector<double> numbers;
            while (!take("]")) {
                auto const element = value(depth + 1, false);
                if (auto n = std::get_if<double>(&element); collect && n) numbers.push_back(*n);
                else collect = false;
            }
            if (collect) return numbers;
        } else {
            auto token = word();
            if (token == "true") return true;
            if (token == "false") return false;
            if (token == "null") return {};
            if (token.starts_with('+')) {
                token.remove_prefix(1);
                require(!token.empty() && !token.starts_with('-'));
            }
            double number;
            auto const end = token.data() + token.size();
            auto const parsed = std::from_chars(token.data(), end, number, std::chars_format::general);
            require(parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(number));
            return number;
        }
        return {};
    }
};

} // namespace

std::optional<File> parse(std::string_view bytes)
{
    if (bytes.size() > (1u << 20) || bytes.find('\0') != bytes.npos) return {};
    try {
        return Reader(bytes).read();
    } catch (Invalid const &) {
        return {};
    }
}

} // namespace Inkscape::UI::Dialog::JobOptions

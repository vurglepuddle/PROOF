// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: the scanner of Illustrator's native records. See ai-native-lexer.h.
 *
 * Ported from VectorCraft's scanner (crates/eps/src/import/ai/lex.rs at 4cf912f),
 * Copyright (c) 2026 ArtCraft Team and the VectorCraft contributors, MIT licence;
 * see LICENSES/MIT-VectorCraft.txt.
 */
#include "ai-native-lexer.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>

namespace Inkscape::Extension::Internal::AiNative {
namespace {

constexpr std::string_view PREVIEW = "%AI26_BeginPlacedObjectPreview";

/// Binary sections skipped whole: (begin, end) markers.
constexpr std::array<std::pair<std::string_view, std::string_view>, 2> SKIPPED{{
    {PREVIEW, "%AI26_EndPlacedObjectPreview"},
    {"%%BeginDocument", "%%EndDocument"},
}};

constexpr std::string_view BEGIN_DATA = "%%BeginData:";
constexpr std::string_view END_DATA = "%%EndData";

/// Operators written as a line's last word after "%_": a gradient's ramp count and its stops.
constexpr std::array<std::string_view, 3> HIDDEN_OPERATORS{"BS", "Bs", "Br"};

bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\x0c' || c == '\0';
}

bool is_eol(char c)
{
    return c == '\r' || c == '\n';
}

bool is_delim(char c)
{
    switch (c) {
        case '(': case ')': case '<': case '>': case '[': case ']': case '{': case '}': case '/': case '%':
            return true;
        default:
            return false;
    }
}

int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

std::size_t find_line_marker(std::string_view records, std::string_view marker, std::size_t from)
{
    if (marker.empty()) return std::string_view::npos;
    for (auto hit = records.find(marker, from); hit != std::string_view::npos; hit = records.find(marker, hit + 1)) {
        auto pos = hit;
        while (pos && (records[pos - 1] == ' ' || records[pos - 1] == '\t')) --pos;
        if (!pos || is_eol(records[pos - 1])) return hit;
    }
    return std::string_view::npos;
}

std::optional<double> parse_number(std::string_view w)
{
    if (w.empty()) {
        return {};
    }
    char const first = w.front();
    if (!((first >= '0' && first <= '9') || first == '+' || first == '-' || first == '.')) {
        return {};
    }
    for (char c : w) {
        bool const alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (alpha && c != 'e' && c != 'E') {
            return {};
        }
    }
    // from_chars rejects a leading '+'.
    if (first == '+') {
        w.remove_prefix(1);
        if (w.empty() || w.front() == '-' || w.front() == '+') {
            return {};
        }
    }
    double value = 0.0;
    auto const [end, ec] = std::from_chars(w.data(), w.data() + w.size(), value);
    if (ec != std::errc() || end != w.data() + w.size() || !std::isfinite(value)) {
        return {};
    }
    return value;
}

std::optional<PreviewHead> preview_head(std::string_view data)
{
    PreviewHead head;
    std::size_t at = 0;
    for (auto *value : {&head.width, &head.height, &head.row_bytes, &head.bits, &head.kind}) {
        // Nine digits are more than any of them has, and can't overflow.
        auto const *first = data.data() + at;
        auto const *last = data.data() + std::min(data.size(), at + 9);
        auto const [end, ec] = std::from_chars(first, last, *value);
        if (ec != std::errc() || end == first) {
            return {};
        }
        at = end - data.data();
        if (at >= data.size() || data[at] != ' ') {
            return {};
        }
        ++at;
    }
    head.size = at;
    return head;
}

std::optional<std::string> hex_decode(std::string_view digits)
{
    std::string out;
    out.reserve(digits.size() / 2 + 1);
    int high = -1;
    for (char c : digits) {
        if (is_space(c)) {
            continue;
        }
        int const v = hex_value(c);
        if (v < 0) {
            return {};
        }
        if (high < 0) {
            high = v;
        } else {
            out.push_back(static_cast<char>((high << 4) | v));
            high = -1;
        }
    }
    if (high >= 0) {
        out.push_back(static_cast<char>(high << 4));
    }
    return out;
}

std::optional<std::string> ascii85_decode(std::string_view data, std::size_t limit)
{
    auto const end = data.find("~>");
    if (end == data.npos) return {};
    std::string out;
    std::uint64_t acc = 0;
    unsigned digits = 0;
    bool line_start = true;
    auto emit = [&](unsigned count) {
        if (acc > UINT32_MAX || count > limit - out.size()) return false;
        for (unsigned i = 0; i < count; ++i) out.push_back(char((acc >> (24 - 8 * i)) & 255));
        acc = 0;
        digits = 0;
        return true;
    };
    for (char c : data.substr(0, end)) {
        if (c == '\r' || c == '\n') { line_start = true; continue; }
        if (line_start && c == '%') { line_start = false; continue; }
        if (is_space(c)) continue;
        line_start = false;
        if (c == 'z' && digits == 0) {
            if (!emit(4)) return {};
        } else {
            if (c < '!' || c > 'u') return {};
            acc = acc * 85 + unsigned(c - '!');
            if (++digits == 5 && !emit(4)) return {};
        }
    }
    if (digits == 1) return {};
    if (digits) {
        unsigned const count = digits - 1;
        while (digits++ < 5) acc = acc * 85 + 84;
        if (!emit(count)) return {};
    }
    return out;
}

Lexer::Lexer(std::string_view src)
    : _src(src)
{}

bool Lexer::at_line_start() const
{
    return _pos == 0 || is_eol(_src[_pos - 1]);
}

std::string_view Lexer::line()
{
    auto const start = _pos;
    while (_pos < _src.size() && !is_eol(_src[_pos])) {
        ++_pos;
    }
    return _src.substr(start, _pos - start);
}

std::string_view Lexer::skip_past(std::string_view needle)
{
    auto const start = _pos;
    auto const at = _src.find(needle, _pos);
    _pos = at == std::string_view::npos ? _src.size() : at + needle.size();
    return _src.substr(start, _pos - start);
}

std::string_view Lexer::word()
{
    auto const start = _pos;
    while (_pos < _src.size() && !is_space(_src[_pos]) && !is_delim(_src[_pos])) {
        ++_pos;
    }
    return _src.substr(start, _pos - start);
}

std::string Lexer::literal_string()
{
    std::string out;
    std::size_t depth = 0;
    while (_pos < _src.size()) {
        char const c = _src[_pos++];
        if (c == '(') {
            ++depth;
            out.push_back(c);
        } else if (c == ')') {
            if (depth == 0) {
                break;
            }
            --depth;
            out.push_back(c);
        } else if (c == '\\') {
            if (_pos >= _src.size()) {
                break;
            }
            char const e = _src[_pos++];
            switch (e) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case '\r':
                    if (_pos < _src.size() && _src[_pos] == '\n') {
                        ++_pos;
                    }
                    break;
                case '\n':
                    break;
                default:
                    if (e >= '0' && e <= '7') {
                        unsigned v = e - '0';
                        for (int i = 0; i < 2 && _pos < _src.size() && _src[_pos] >= '0' && _src[_pos] <= '7'; ++i) {
                            v = v * 8 + (_src[_pos++] - '0');
                        }
                        out.push_back(static_cast<char>(v & 0xff));
                    } else {
                        out.push_back(e);
                    }
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::optional<Token> Lexer::special(std::string_view l)
{
    for (auto const &[begin, end] : SKIPPED) {
        if (l.substr(0, begin.size()) == begin) {
            // What the section holds starts on the next line.
            auto from = _pos;
            if (_src.substr(from, 2) == "\r\n") {
                from += 2;
            } else if (from < _src.size() && is_eol(_src[from])) {
                from += 1;
            }
            // A preview's rows are bytes of any value, and say how many they are: the marker
            // that ends them is looked for after them. A count that the marker doesn't follow
            // isn't one to go by.
            auto search = from;
            if (begin == PREVIEW) {
                if (auto const head = preview_head(_src.substr(from))) {
                    auto const rows = head->row_bytes * head->height;
                    if (rows <= _src.size() - from - head->size) {
                        auto after = from + head->size + rows;
                        while (after < _src.size() && is_eol(_src[after])) {
                            ++after;
                        }
                        if (_src.substr(after, end.size()) == end) {
                            search = after;
                        }
                    }
                }
            }
            auto const at = _src.find(end, search);
            _pos = at == std::string_view::npos ? _src.size() : at;
            Token t;
            t.kind = Token::Kind::Comment;
            t.view = l.substr(1);
            t.data = _src.substr(from, _pos - from);
            line();
            return t;
        }
    }
    if (l.substr(0, BEGIN_DATA.size()) != BEGIN_DATA) {
        return {};
    }
    auto rest = l.substr(BEGIN_DATA.size());
    while (!rest.empty() && is_space(rest.front())) {
        rest.remove_prefix(1);
    }
    auto const count_end = rest.find_first_of(" \t");
    std::size_t count = 0;
    auto const count_text = rest.substr(0, count_end);
    auto const [ptr, ec] = std::from_chars(count_text.data(), count_text.data() + count_text.size(), count);
    if (ec != std::errc() || ptr != count_text.data() + count_text.size()) {
        return {};
    }
    // The count starts after the comment's line end character (a following '\n' counts).
    auto const from = _pos + 1;
    if (from > _src.size()) {
        return {};
    }
    auto skip = from;
    while (skip < _src.size() && is_space(_src[skip])) {
        ++skip;
    }
    if (_src.substr(skip, 2) != "XI") {
        return {};
    }
    auto data = skip + 2;
    if (_src.substr(data, 2) == "\r\n") {
        data += 2;
    } else if (data < _src.size() && is_eol(_src[data])) {
        data += 1;
    }
    // The count leaves out an alpha channel: the data ends where %%EndData starts.
    auto const capped = std::min(count, _src.size());
    auto const declared = std::max(std::min(from + capped, _src.size()), data);
    auto const lo = std::max(declared >= 4 ? declared - 4 : 0, data);
    auto const span = capped > (_src.size() / 2) ? _src.size() : capped * 2 + 64;
    auto const hi = std::min(declared + span, _src.size());
    auto const window = _src.substr(lo, hi - lo);
    auto const found = window.find(END_DATA);
    auto const end = found == std::string_view::npos ? declared : lo + found;
    _pos = end;
    Token t;
    t.kind = Token::Kind::Data;
    t.view = _src.substr(data, end - data);
    return t;
}

std::optional<std::string> Lexer::legacy_raster(std::size_t bytes)
{
    // The old form has no byte count. Require whole %-prefixed hex
    // lines immediately after XI. Probe with a local cursor so that a
    // bad picture cannot swallow later art, even on a hidden layer.
    auto pos = _pos;
    while (pos < _src.size() && (_src[pos] == ' ' || _src[pos] == '\t')) ++pos;
    if (pos == _src.size() || !is_eol(_src[pos])) return {};

    std::string samples;
    int high = -1;
    bool ended = false;
    while (pos < _src.size()) {
        while (pos < _src.size() && is_eol(_src[pos])) ++pos;
        auto const start = pos;
        if (pos == _src.size() || _src[pos] != '%') return {};
        constexpr std::string_view marker = "%AI5_EndRaster";
        if (_src.substr(pos).starts_with(marker)) {
            pos += marker.size();
            while (pos < _src.size() && (_src[pos] == ' ' || _src[pos] == '\t')) ++pos;
            if ((pos < _src.size() && !is_eol(_src[pos])) || samples.size() != bytes || high >= 0) return {};
            _pos = start; // let the reader close the raster in the usual way
            return samples;
        }
        ++pos;
        while (pos < _src.size() && !is_eol(_src[pos])) {
            auto const c = _src[pos++];
            if (c == ' ' || c == '\t') continue;
            if (ended) return {};
            if (c == '>') {
                ended = true;
                continue;
            }
            auto const digit = hex_value(c);
            if (digit < 0 || samples.size() == bytes) return {};
            if (high < 0) {
                high = digit;
            } else {
                samples.push_back(static_cast<char>((high << 4) | digit));
                high = -1;
            }
        }
    }
    return {};
}

std::optional<std::string> Lexer::plugin_data(std::size_t bytes, bool hidden) const
{
    // XP ends a line. Its data occupies whole comment lines, also on
    // %_ lines when a styled object is itself hidden. Leave the lexer
    // untouched even for malformed counts or intervening records.
    auto pos = _pos;
    if (bytes > (_src.size() - pos) / 2) return {};
    while (pos < _src.size() && (_src[pos] == ' ' || _src[pos] == '\t')) ++pos;
    if (pos < _src.size() && !is_eol(_src[pos])) return {};

    std::string_view const prefix = hidden ? "%_%" : "%";
    std::string data;
    int high = -1;
    while (pos < _src.size()) {
        if (_src[pos] == '\r') ++pos;
        if (pos < _src.size() && _src[pos] == '\n') ++pos;
        if (!_src.substr(pos).starts_with(prefix)) break;
        pos += prefix.size();
        auto const start = pos;
        while (pos < _src.size() && !is_eol(_src[pos])) ++pos;
        auto const line = _src.substr(start, pos - start);
        bool digits = false;
        for (char c : line) {
            if (c == ' ' || c == '\t') continue;
            if (hex_value(c) < 0) {
                digits = false;
                break;
            }
            digits = true;
        }
        if (!digits) break;
        for (char c : line) {
            if (c == ' ' || c == '\t') continue;
            if (data.size() == bytes) return {};
            auto const digit = hex_value(c);
            if (high < 0) {
                high = digit;
            } else {
                data.push_back(static_cast<char>((high << 4) | digit));
                high = -1;
            }
        }
    }
    if (data.size() != bytes || high >= 0) return {};
    return data;
}

std::optional<Token> Lexer::next()
{
    while (_pos < _src.size()) {
        char const b = _src[_pos];
        if (is_eol(b)) {
            ++_pos;
            _hidden = false;
            continue;
        }
        if (is_space(b)) {
            ++_pos;
            continue;
        }
        if (b == '%') {
            // An object written on "%_" lines has its section markers and image data there
            // too ("%_%AI5_BeginRaster", "%_%%BeginData: n"): comments like any other.
            bool const after_hidden = _hidden && _pos == _hidden_from;
            if (at_line_start() || after_hidden) {
                if (!after_hidden && _src.substr(_pos, 2) == "%_") {
                    _pos += 2;
                    _hidden = true;
                    _hidden_from = _pos;
                    continue;
                }
                auto const l = line();
                if (auto t = special(l)) {
                    t->hidden = after_hidden;
                    return t;
                }
                Token t;
                t.kind = Token::Kind::Comment;
                t.view = l.substr(1);
                t.hidden = after_hidden;
                return t;
            }
            auto const rest = line(); // a comment later in a line
            // A gradient definition ends its lines with an operator kept out of the printed
            // format's sight ("c m y k 1 1 6 50 100 %_BS"). It takes that line's operands;
            // skipped, they piled up in front of the next operator's.
            for (auto const op : HIDDEN_OPERATORS) {
                if (rest.size() < op.size() + 2 || rest.substr(0, 2) != "%_" || rest.substr(2, op.size()) != op) {
                    continue;
                }
                auto tail = rest.substr(op.size() + 2);
                while (!tail.empty() && is_space(tail.back())) {
                    tail.remove_suffix(1);
                }
                if (tail.empty()) {
                    Token t;
                    t.kind = Token::Kind::Word;
                    t.view = rest.substr(2, op.size());
                    t.hidden = true;
                    return t;
                }
            }
            continue;
        }
        Token t;
        t.hidden = _hidden;
        ++_pos;
        switch (b) {
            case '(':
                t.kind = Token::Kind::String;
                t.string = literal_string();
                return t;
            case '<': {
                auto const close = _src.find('>', _pos);
                auto const end = close == std::string_view::npos ? _src.size() : close;
                t.kind = Token::Kind::String;
                // Malformed digits read as an empty string.
                t.string = hex_decode(_src.substr(_pos, end - _pos)).value_or(std::string());
                _pos = std::min(end + 1, _src.size());
                return t;
            }
            case '[': case ']': case '{': case '}': case ')': case '>':
                t.kind = Token::Kind::Word;
                t.view = _src.substr(_pos - 1, 1);
                return t;
            case '/':
                t.kind = Token::Kind::Name;
                t.view = word();
                return t;
            default: {
                --_pos;
                auto const w = word();
                if (auto n = parse_number(w)) {
                    t.kind = Token::Kind::Number;
                    t.number = *n;
                } else {
                    t.kind = Token::Kind::Word;
                    t.view = w;
                }
                return t;
            }
        }
    }
    return {};
}

} // namespace Inkscape::Extension::Internal::AiNative

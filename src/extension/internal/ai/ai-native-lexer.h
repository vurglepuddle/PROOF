// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: the scanner of Illustrator's native records.
 *
 * Illustrator's own copy of a document (a PDF-based .ai's AIPrivateData streams,
 * an Illustrator EPS after %%EOF, or an old PostScript .ai) is a PostScript-like
 * program of operators. This splits it into tokens. Nothing is executed.
 *
 * - A line starting with "%_" holds tokens like any other line; they are marked
 *   hidden (readers of the printed format skip them as comments).
 * - Any other line starting with "%" is a comment token (the section markers), and so
 *   is a "%" straight after "%_": an object written on hidden lines keeps its markers
 *   and its image data there ("%_%AI5_BeginRaster", "%_%%BeginData: n").
 *   A "%" later in a line starts a comment that is skipped, except a gradient
 *   definition's "%_BS", "%_Bs" and "%_Br" ending a line: a hidden operator.
 * - The binary image data after "%%BeginData:" and "XI" is one data token. A placed file's
 *   preview is passed over by the count of its rows, and comes with its marker's comment.
 *
 * Ported from VectorCraft's scanner (crates/eps/src/import/ai/lex.rs at 4cf912f),
 * Copyright (c) 2026 ArtCraft Team and the VectorCraft contributors, MIT licence;
 * see LICENSES/MIT-VectorCraft.txt.
 */
#ifndef SEEN_EXTENSION_INTERNAL_AI_NATIVE_LEXER_H
#define SEEN_EXTENSION_INTERNAL_AI_NATIVE_LEXER_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace Inkscape::Extension::Internal::AiNative {

struct Token
{
    enum class Kind
    {
        Number,  ///< A finite number.
        String,  ///< A literal (...) or hexadecimal <...> string, decoded into `string`.
        Name,    ///< A literal /name, without its slash, in `view`.
        Word,    ///< An operator (any other word, brackets and braces included), in `view`.
        Comment, ///< A comment line without its first '%', in `view`.
        Data,    ///< An image's samples after XI, in `view`.
    };

    Kind kind = Kind::Word;
    double number = 0.0;
    std::string_view view;
    std::string string;
    /// With the comment that begins a section passed over whole (a placed file's preview): what
    /// the section holds, from the line after the marker to the marker that ends it.
    std::string_view data;
    bool hidden = false; ///< Read from a "%_" line (comments and data after "%_" too).
};

/// The head of a placed file's preview, "width height row-bytes bits kind " before its rows.
struct PreviewHead
{
    std::size_t width = 0, height = 0, row_bytes = 0, bits = 0, kind = 0;
    std::size_t size = 0; ///< Of the head itself, the space that ends it included.
};

class Lexer
{
public:
    explicit Lexer(std::string_view src);

    /// The next token, or nothing at the end.
    std::optional<Token> next();

    /// Skip past the next `needle` (data that isn't tokens, such as ASCII85 after a
    /// /Binary dictionary entry). Returns what was skipped.
    std::string_view skip_past(std::string_view needle);

    /// Read exactly this many uncounted XI bytes. Leave EndRaster for next().
    /// On failure the next token stays where it was.
    std::optional<std::string> legacy_raster(std::size_t bytes);

    /// Read whole XP comment lines without consuming any of the following records.
    std::optional<std::string> plugin_data(std::size_t bytes, bool hidden) const;

    std::size_t position() const { return _pos; }

private:
    bool at_line_start() const;
    std::string_view line();
    std::optional<Token> special(std::string_view line);
    std::string_view word();
    std::string literal_string();

    std::string_view _src;
    std::size_t _pos = 0;
    bool _hidden = false;
    std::size_t _hidden_from = 0; ///< Where the tokens of the current "%_" line start.
};

/// The head `data` starts with, or nothing when it doesn't start with one.
std::optional<PreviewHead> preview_head(std::string_view data);

/// Find a record marker at the start of a line, allowing horizontal indentation.
/// A swatch name or other operand containing the same bytes is not a marker.
std::size_t find_line_marker(std::string_view records, std::string_view marker, std::size_t from = 0);

/// A finite number token ("12", "-3.5", ".5", "1e-3"), or nothing.
std::optional<double> parse_number(std::string_view word);

/// Decode hexadecimal digits (whitespace ignored, an odd last digit padded with 0).
/// Nothing when a character isn't a digit.
std::optional<std::string> hex_decode(std::string_view digits);

/// ASCII85 through its required ~> terminator, stripping exactly one leading '%' per
/// data line (the following '_' or '%' is data). Refuse malformed or oversized input.
std::optional<std::string> ascii85_decode(std::string_view data, std::size_t limit);

} // namespace Inkscape::Extension::Internal::AiNative

#endif // SEEN_EXTENSION_INTERNAL_AI_NATIVE_LEXER_H

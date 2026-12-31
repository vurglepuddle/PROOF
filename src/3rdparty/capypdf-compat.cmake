# SPDX-License-Identifier: GPL-2.0-or-later
# PROOF's small overlay for the pinned CapyPDF: select PDF 1.7 per document, and
# open and write files by their full Unicode names on Windows, and subset CFF
# fonts without assuming optional metadata entries are present. Serialize the
# TrueType maxp payload without the C++ variant's discriminator/padding.
# Give a spot ink's Separation an ICC-based alternate, which the C API lacks.
# Let a text object set a Separation colour, which it aborted on.
# Write a subset font's glyph widths exactly, which were cut to whole thousandths.
# Keep the submodule untouched, and fail on an upstream change needing review.
set(CAPYPDF_PROOF_DIR "${CMAKE_CURRENT_BINARY_DIR}/capypdf-proof")
file(MAKE_DIRECTORY "${CAPYPDF_PROOF_DIR}")

# Replace one exact, unique passage of a CapyPDF source in its PROOF copy.
# Several calls for the same file apply in turn. Keep intermediate
# versions in memory so a reconfigure never writes a partial version
# over an identical finished header and causes a needless rebuild.
function(proof_capypdf_overlay name needle replacement)
    get_property(overlaid GLOBAL PROPERTY PROOF_CAPYPDF_OVERLAID)
    if(name IN_LIST overlaid)
        get_property(text GLOBAL PROPERTY "PROOF_CAPYPDF_TEXT_${name}")
    else()
        set(source "${CMAKE_CURRENT_LIST_DIR}/capypdf/src/${name}")
        set_property(GLOBAL APPEND PROPERTY PROOF_CAPYPDF_OVERLAID "${name}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
        file(READ "${source}" text)
        string(REPLACE "\r\n" "\n" text "${text}")
    endif()
    string(FIND "${text}" "${needle}" first)
    string(FIND "${text}" "${needle}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "Review PROOF's CapyPDF overlay: ${name} changed")
    endif()
    string(REPLACE "${needle}" "${replacement}" text "${text}")
    set_property(GLOBAL PROPERTY "PROOF_CAPYPDF_TEXT_${name}" "${text}")
endfunction()

# The format 6 map carries one big-endian glyph id per subset entry.
# append_bytes accepts a byte span, not a vector of uint16_t.
proof_capypdf_overlay(ft_subsetter.cpp
    "    append_bytes(buf, glyphids);"
    "    append_bytes(buf, std::as_bytes(std::span{glyphids}));")

# Match a TrueType subset to its PDF descriptor. Only CFF uses
# FontFile3 and its mandatory subtype. Length1 is already present.
proof_capypdf_overlay(pdfwriter.cpp
    [==[        fmt.add_token_pair("/Subtype", "/OpenType");
        fmt.end_dict();]==]
    [==[        fmt.end_dict();]==])
proof_capypdf_overlay(pdfwriter.cpp
    [==[    fmt.add_token("/FontFile3");]==]
    [==[    fmt.add_token(font.fontdata.in_cff_format() ? "/FontFile3" : "/FontFile2");]==])

proof_capypdf_overlay(ft_subsetter.hpp
    [==[    void set_num_glyphs(uint16_t glyph_count);
    void swap_endian();]==]
    [==[    void set_num_glyphs(uint16_t glyph_count);
    void swap_endian();
    std::span<const std::byte> serialized_data() const;]==])
proof_capypdf_overlay(ft_subsetter.cpp
    [==[void TTMaxp::swap_endian() {
    std::visit([](auto &d) { d.swap_endian(); }, data);
}]==]
    [==[void TTMaxp::swap_endian() {
    std::visit([](auto &d) { d.swap_endian(); }, data);
}

std::span<const std::byte> TTMaxp::serialized_data() const {
    return std::visit([](auto const &d) {
        return std::span<const std::byte>(reinterpret_cast<const std::byte *>(&d), sizeof(d));
    }, data);
}]==])
proof_capypdf_overlay(ft_subsetter.cpp
    [==[odata, "maxp", std::span<const std::byte>((const std::byte *)&tf.maxp, sizeof(tf.maxp)))]==]
    [==[odata, "maxp", tf.maxp.serialized_data())]==])

proof_capypdf_overlay(document.hpp
    "std::variant<std::monostate, CapyPDF_PDFX_Type, CapyPDF_PDFA_Type> subtype;"
    "std::variant<std::monostate, CapyPDF_PDFX_Type, CapyPDF_PDFA_Type> subtype;\n    // PROOF: explicit compatibility for ordinary documents; PDF/X and PDF/A retain their versions.\n    std::optional<PdfVersion> pdf_version;")
proof_capypdf_overlay(document.cpp
    "return PdfVersion::v20;\n}\n\nbool DocumentProperties::use_rdf_metadata()"
    "return pdf_version.value_or(PdfVersion::v20);\n}\n\nbool DocumentProperties::use_rdf_metadata()")

# PDF's nonstroking overprint key is /op. /op2 is ignored by PDF consumers.
proof_capypdf_overlay(document.cpp
    [==[fmt.add_token_pair("/op2", *state.op ? "true" : "false");]==]
    [==[fmt.add_token_pair("/op", *state.op ? "true" : "false");]==])

# Unicode file names on Windows. Names arrive as UTF-8, as GLib gives them; the
# narrow C runtime and the -A Windows calls read them in the ANSI code page, so
# a file or folder named in Cyrillic, Hebrew, Chinese, with emoji or with an
# umlaut outside that code page could not be written or read (2026-10-18).
proof_capypdf_overlay(utils.hpp
    [==[#include <cstdio>
]==]
    [==[#include <cstdio>
#include <filesystem>
]==])
proof_capypdf_overlay(utils.hpp
    [==[rvoe<std::string> load_file_as_string(const char *fname);]==]
    [==[// PROOF: open by a UTF-8 name, with the wide calls on Windows.
std::filesystem::path utf8_path(const char *fname);
FILE *path_fopen(const std::filesystem::path &path, const char *mode);
FILE *utf8_fopen(const char *fname, const char *mode);

rvoe<std::string> load_file_as_string(const char *fname);]==])

proof_capypdf_overlay(utils.cpp
    [==[rvoe<std::string> load_file_as_string(const char *fname) {
    FILE *f = fopen(fname, "rb");]==]
    [==[std::filesystem::path utf8_path(const char *fname) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(fname)));
}

FILE *path_fopen(const std::filesystem::path &path, const char *mode) {
#ifdef _WIN32
    std::wstring wide_mode(mode, mode + strlen(mode));
    return _wfopen(path.c_str(), wide_mode.c_str());
#else
    return fopen(path.c_str(), mode);
#endif
}

FILE *utf8_fopen(const char *fname, const char *mode) { return path_fopen(utf8_path(fname), mode); }

rvoe<std::string> load_file_as_string(const char *fname) {
    FILE *f = utf8_fopen(fname, "rb");]==])
proof_capypdf_overlay(utils.cpp
    [==[    FILE *f = fopen(fname.c_str(), "rb");]==]
    [==[    FILE *f = utf8_fopen(fname.c_str(), "rb");]==])
proof_capypdf_overlay(utils.cpp
    [==[    FILE *f = fopen(ofname, "wb");]==]
    [==[    FILE *f = utf8_fopen(ofname, "wb");]==])

proof_capypdf_overlay(imagefileops.cpp
    [==[rvoe<RasterImage> load_png_file(const char *fname) {
    FILE *f = fopen(fname, "rb");]==]
    [==[rvoe<RasterImage> load_png_file(const char *fname) {
    FILE *f = utf8_fopen(fname, "rb");]==])
proof_capypdf_overlay(imagefileops.cpp
    [==[    TIFF *tif = TIFFOpen(fname, "rb");]==]
    [==[#ifdef _WIN32
    TIFF *tif = TIFFOpenW(utf8_path(fname).c_str(), "rb");
#else
    TIFF *tif = TIFFOpen(fname, "rb");
#endif]==])
proof_capypdf_overlay(imagefileops.cpp
    [==[rvoe<jpg_image> load_jpg_file(const char *fname) {
    FILE *f = fopen(fname, "rb");]==]
    [==[rvoe<jpg_image> load_jpg_file(const char *fname) {
    FILE *f = utf8_fopen(fname, "rb");]==])
proof_capypdf_overlay(imagefileops.cpp
    [==[    std::filesystem::path fobj(fname);]==]
    [==[    auto fobj = utf8_path(fname);]==])
proof_capypdf_overlay(imagefileops.cpp
    [==[    FILE *f = fopen(fname, "rb");
    auto rc = fread(buf, 1, bufsize, f);]==]
    [==[    FILE *f = utf8_fopen(fname, "rb");
    if(!f) {
        RETERR(CouldNotOpenFile);
    }
    auto rc = fread(buf, 1, bufsize, f);]==])

proof_capypdf_overlay(mmapper.cpp
    [==[    HANDLE file_handle = CreateFile(fname,]==]
    [==[    HANDLE file_handle = CreateFileW(utf8_path(fname).c_str(),]==])

proof_capypdf_overlay(pdfwriter.cpp
    [==[        fmt.add_token_pair("/Subtype", "/Link");]==]
    [==[        fmt.add_token_pair("/Subtype", "/Link");
        // A hidden annotation cannot be clicked. Suppress only its border
        // so an active hyperlink adds no rectangle to the page.
        if(annotation.a.flags == CAPY_ANNOTATION_FLAG_NONE) {
            fmt.add_token_pair("/Border", "[0 0 0]");
        }]==])

proof_capypdf_overlay(pdfwriter.cpp
    [==[    std::filesystem::path tempfname(ofilename);
    tempfname.replace_extension(".pdf~");
    FILE *out_file = fopen(tempfname.string().c_str(), "wb");]==]
    [==[    auto const target = utf8_path(ofilename);
    auto tempfname = target;
    tempfname.replace_extension(".pdf~");
    FILE *out_file = path_fopen(tempfname, "wb");]==])
proof_capypdf_overlay(pdfwriter.cpp
    [==[    std::filesystem::rename(tempfname, ofilename, ec);
    if(ec) {]==]
    [==[    std::filesystem::rename(tempfname, target, ec);
    if(ec) {
        std::error_code ignored;
        std::filesystem::remove(tempfname, ignored);]==])

proof_capypdf_overlay(capi.cpp
    [==[    std::filesystem::path fspath(path);
    auto pathless_name = fspath.filename().string();]==]
    [==[    auto const fspath = utf8_path(path);
    auto const u8name = fspath.filename().u8string();
    std::string pathless_name(reinterpret_cast<const char *>(u8name.data()), u8name.size());]==])

# FreeType opens a named font through the ANSI code page on Windows. Map and
# parse the file first (UTF-8 aware) and give FreeType those bytes; the face is
# declared after them, so it is destroyed first.
proof_capypdf_overlay(document.hpp
    [==[struct TtfFont {
    std::unique_ptr<FT_FaceRec_, FT_Error (*)(FT_Face)> face;
    TrueTypeFontFile fontdata;
};]==]
    [==[struct TtfFont {
    TrueTypeFontFile fontdata;
    std::unique_ptr<FT_FaceRec_, FT_Error (*)(FT_Face)> face;
};]==])
proof_capypdf_overlay(document.cpp
    [==[    TtfFont ttf{std::unique_ptr<FT_FaceRec_, FT_Error (*)(FT_Face)>{nullptr, guarded_face_close},
                {}};
    auto error = FT_New_Face(ft, fname, props.subfont, &face);]==]
    [==[    TtfFont ttf{{}, std::unique_ptr<FT_FaceRec_, FT_Error (*)(FT_Face)>{nullptr, guarded_face_close}};
    ERC(fontdata, load_and_parse_font_file(fname, props));
    if(!std::holds_alternative<TrueTypeFontFile>(fontdata)) {
        RETERR(UnsupportedFormat);
    }
    ttf.fontdata = std::move(std::get<TrueTypeFontFile>(fontdata));
    ERC(font_bytes, span_of_source(ttf.fontdata.original_data));
    auto error = FT_New_Memory_Face(ft,
                                    reinterpret_cast<const FT_Byte *>(font_bytes.data()),
                                    (FT_Long)font_bytes.size(),
                                    props.subfont,
                                    &face);]==])
proof_capypdf_overlay(document.cpp
    [==[    ERC(fontdata, load_and_parse_font_file(fname, props));
    assert(std::holds_alternative<TrueTypeFontFile>(fontdata));
    ttf.fontdata = std::move(std::get<TrueTypeFontFile>(fontdata));
]==]
    "")

# CFF Top DICT metadata is optional. The pinned subsetter copies it conditionally
# but then patches four offsets by fixed entry numbers, throwing or corrupting
# the output when an entry is absent. Record each placeholder's byte position
# as it is written instead. Input fonts and their glyph programs stay unchanged.
proof_capypdf_overlay(cffsubsetter.cpp
    [==[    create_topdict();]==]
    [==[    ERCV(create_topdict());]==])
proof_capypdf_overlay(cffsubsetter.cpp
    [==[    if(source.is_cid) {
        ERCV(copy_dict_item(topdict, DictOperator::CIDFontVersion));
        ERCV(copy_dict_item(topdict, DictOperator::CIDCount));
        ERCV(copy_dict_item(topdict, DictOperator::FDArray));  // offset needs to be fixed in post.
        ERCV(copy_dict_item(topdict, DictOperator::FDSelect)); // offset needs to be fixed in post.
    } else {
        std::vector<int32_t> operand;
        operand.push_back(-1);
        topdict.append_command(operand, DictOperator::CIDFontVersion);
        operand.clear();
        operand.push_back(65535);
        topdict.append_command(operand, DictOperator::CIDCount);
        operand.clear();
        operand.push_back(-1);
        topdict.append_command(operand, DictOperator::FDArray);
        topdict.append_command(operand, DictOperator::FDSelect);
    }
    ERCV(copy_dict_item(topdict, DictOperator::Charset)); // offset needs to be fixed in post.
    ERCV(copy_dict_item(topdict,
                        DictOperator::CharStrings)); // offset needs to be fixed in post.
]==]
    [==[    // These CID metadata entries also have defaults (CFF spec, Table 10).
    if(source.is_cid) {
        copy_dict_item_if_exists(topdict, DictOperator::CIDFontVersion);
    }
    // The output charset assigns consecutive CIDs to the subset's glyphs.
    topdict.append_command({static_cast<int32_t>(sub.size())}, DictOperator::CIDCount);
    auto placeholder = [&](DictOperator op) {
        // CFFDictWriter writes a 29 byte followed by a four-byte integer.
        auto const offset = topdict.current_size() + 1;
        topdict.append_command({-1}, op);
        return offset;
    };
    auto const fdarray_offset = placeholder(DictOperator::FDArray);
    auto const fdselect_offset = placeholder(DictOperator::FDSelect);
    auto const charset_offset = placeholder(DictOperator::Charset);
    auto const charstrings_offset = placeholder(DictOperator::CharStrings);
]==])
proof_capypdf_overlay(cffsubsetter.cpp
    [==[    fixups.fdarray.offset = serialization.offsets.at(8) + 1 + dict_start;
    fixups.fdselect.offset = serialization.offsets.at(9) + 1 + dict_start;
    fixups.charsets.offset = serialization.offsets.at(10) + 1 + dict_start;
    fixups.charstrings.offset = serialization.offsets.at(11) + 1 + dict_start;]==]
    [==[    fixups.fdarray.offset = fdarray_offset + dict_start;
    fixups.fdselect.offset = fdselect_offset + dict_start;
    fixups.charsets.offset = charset_offset + dict_start;
    fixups.charstrings.offset = charstrings_offset + dict_start;]==])

# A spot ink's plate with an ICC-based alternate: the document's own CMYK profile, so the
# alternate draws as the document's process colour does. The C API takes only device spaces.
proof_capypdf_overlay(document.hpp
    [==[    rvoe<CapyPDF_SeparationId> create_separation(const asciistring &name,
                                                 CapyPDF_Device_Colorspace cs,
                                                 CapyPDF_FunctionId fid);]==]
    [==[    rvoe<CapyPDF_SeparationId> create_separation(const asciistring &name,
                                                 CapyPDF_Device_Colorspace cs,
                                                 CapyPDF_FunctionId fid);
    // PROOF: a Separation whose alternate is an ICC-based colour space.
    rvoe<CapyPDF_SeparationId> create_icc_separation(const asciistring &name,
                                                     CapyPDF_IccColorSpaceId icc,
                                                     CapyPDF_FunctionId fid);
    // PROOF: colour spaces a shading takes in place of an ICC profile: a Separation's own, and a
    // /DeviceN of inks and process plates whose tint transform gives the CMYK they show as.
    CapyPDF_IccColorSpaceId separation_space(CapyPDF_SeparationId plate);
    rvoe<CapyPDF_IccColorSpaceId>
    create_ink_space(const std::vector<std::pair<u8string, CapyPDF_SeparationId>> &inks,
                     const std::vector<std::string_view> &process,
                     std::optional<CapyPDF_IccColorSpaceId> icc,
                     CapyPDF_FunctionId fid);]==])
proof_capypdf_overlay(document.cpp
    [==[    fmt.add_token(colorspace_names.at((int)cs));
    fmt.add_object_ref(f4.object_number);
    fmt.end_array();
    separation_objects.push_back(add_object(FullPDFObject{fmt.steal(), {}}));
    return CapyPDF_SeparationId{(int32_t)separation_objects.size() - 1};
}
]==]
    [==[    fmt.add_token(colorspace_names.at((int)cs));
    fmt.add_object_ref(f4.object_number);
    fmt.end_array();
    separation_objects.push_back(add_object(FullPDFObject{fmt.steal(), {}}));
    return CapyPDF_SeparationId{(int32_t)separation_objects.size() - 1};
}

rvoe<CapyPDF_SeparationId> PdfDocument::create_icc_separation(const asciistring &name,
                                                              CapyPDF_IccColorSpaceId icc,
                                                              const CapyPDF_FunctionId fid) {
    const auto &f4 = functions.at(fid.id);
    if(!std::holds_alternative<FunctionType4>(f4.original)) {
        RETERR(IncorrectFunctionType);
    }
    ObjectFormatter fmt;
    fmt.begin_array();
    fmt.add_token("/Separation");
    fmt.add_token(bytes2pdfstringliteral(name.sv(), true));
    fmt.add_object_ref(get(icc).object_num);
    fmt.add_object_ref(f4.object_number);
    fmt.end_array();
    separation_objects.push_back(add_object(FullPDFObject{fmt.steal(), {}}));
    return CapyPDF_SeparationId{(int32_t)separation_objects.size() - 1};
}

CapyPDF_IccColorSpaceId PdfDocument::separation_space(CapyPDF_SeparationId plate) {
    icc_profiles.emplace_back(IccInfo{-1, separation_objects.at(plate.id), 1});
    return CapyPDF_IccColorSpaceId{(int32_t)icc_profiles.size() - 1};
}

rvoe<CapyPDF_IccColorSpaceId>
PdfDocument::create_ink_space(const std::vector<std::pair<u8string, CapyPDF_SeparationId>> &inks,
                              const std::vector<std::string_view> &process,
                              std::optional<CapyPDF_IccColorSpaceId> icc,
                              CapyPDF_FunctionId fid) {
    const auto &f4 = functions.at(fid.id);
    if(!std::holds_alternative<FunctionType4>(f4.original)) {
        RETERR(IncorrectFunctionType);
    }
    ObjectFormatter fmt;
    auto add_process_space = [&] {
        if(icc) {
            fmt.add_object_ref(get(*icc).object_num);
        } else {
            fmt.add_token("/DeviceCMYK");
        }
    };
    fmt.begin_array();
    fmt.add_token("/DeviceN");
    fmt.begin_array();
    for(const auto &[name, plate] : inks) {
        fmt.add_token(bytes2pdfstringliteral(name.sv(), true));
    }
    for(const auto &name : process) {
        fmt.add_token(name);
    }
    fmt.end_array();
    add_process_space();
    fmt.add_object_ref(f4.object_number);
    fmt.begin_dict();
    fmt.add_token_pair("/Subtype", "/NChannel");
    fmt.add_token("/Colorants");
    fmt.begin_dict();
    for(const auto &[name, plate] : inks) {
        fmt.add_token(bytes2pdfstringliteral(name.sv(), true));
        fmt.add_object_ref(separation_objects.at(plate.id));
    }
    fmt.end_dict();
    fmt.add_token("/Process");
    fmt.begin_dict();
    fmt.add_token("/ColorSpace");
    add_process_space();
    fmt.add_token("/Components");
    fmt.begin_array();
    for(const auto *name : {"/Cyan", "/Magenta", "/Yellow", "/Black"}) {
        fmt.add_token(name);
    }
    fmt.end_array();
    fmt.end_dict();
    fmt.end_dict();
    fmt.end_array();
    auto const object = add_object(FullPDFObject{fmt.steal(), {}});
    icc_profiles.emplace_back(IccInfo{-1, object, (int32_t)(inks.size() + process.size())});
    return CapyPDF_IccColorSpaceId{(int32_t)icc_profiles.size() - 1};
}
]==])

# Those spaces stand among the profiles without a profile's stream, and their colours are as many
# numbers as they have inks.
proof_capypdf_overlay(document.cpp
    "        const auto &stream_obj = document_objects.at(icc_profiles.at(i).stream_num);"
    "        if(icc_profiles.at(i).stream_num < 0) continue;
        const auto &stream_obj = document_objects.at(icc_profiles.at(i).stream_num);")
proof_capypdf_overlay(document.cpp
    [==[        fmt.add_token(cmyk->k.v());
    } else {
        fprintf(stderr, "Colorspace not supported yet.\n");]==]
    [==[        fmt.add_token(cmyk->k.v());
    } else if(auto *icc = std::get_if<ICCColor>(&c)) {
        for(const auto value : icc->values) {
            fmt.add_token(value);
        }
    } else {
        fprintf(stderr, "Colorspace not supported yet.\n");]==])
proof_capypdf_overlay(generator.hpp
    [==[        return pdoc.create_separation(name, cs, fid);
    }
]==]
    [==[        return pdoc.create_separation(name, cs, fid);
    }

    // PROOF: see PdfDocument::create_icc_separation.
    rvoe<CapyPDF_SeparationId> create_icc_separation(const asciistring &name,
                                                     CapyPDF_IccColorSpaceId icc,
                                                     CapyPDF_FunctionId fid) {
        return pdoc.create_icc_separation(name, icc, fid);
    }

    // PROOF: see PdfDocument::separation_space and create_ink_space.
    CapyPDF_IccColorSpaceId separation_space(CapyPDF_SeparationId plate) { return pdoc.separation_space(plate); }
    rvoe<CapyPDF_IccColorSpaceId>
    create_ink_space(const std::vector<std::pair<u8string, CapyPDF_SeparationId>> &inks,
                     const std::vector<std::string_view> &process,
                     std::optional<CapyPDF_IccColorSpaceId> icc,
                     CapyPDF_FunctionId fid) {
        return pdoc.create_ink_space(inks, process, icc, fid);
    }
]==])

# Type 3 functions need strictly increasing knots inside their domain.
# Six decimals can merge adjacent stops or move a hard edge's sliver
# onto 0 or 1. Preserve these bounds without changing other PDF numbers.
proof_capypdf_overlay(document.cpp
    [==[#include <document.hpp>]==]
    [==[#include <document.hpp>
#include <charconv>
#include <cmath>]==])
proof_capypdf_overlay(document.cpp
    [==[    for(const auto b : func.bounds) {
        fmt.add_token(b);
    }]==]
    [==[    for(const auto b : func.bounds) {
        if(!std::isfinite(b)) {
            RETERR(Unreachable);
        }
        char buf[350];
        const auto [end, ec] = std::to_chars(buf, buf + sizeof buf, b, std::chars_format::fixed);
        if(ec != std::errc{}) {
            RETERR(Unreachable);
        }
        fmt.add_token(std::string_view(buf, end));
    }]==])

# In a Type 2 function a DeviceGray endpoint can be a stop's soft
# mask coverage. The default six places collapse neighbouring 24-bit
# values. LimitDouble already guarantees a number in the unit interval.
proof_capypdf_overlay(document.cpp
    [==[        fmt.add_token(gray->v.v());]==]
    [==[        fmt.add_token(std::format("{:.10f}", gray->v.v()));]==])

# The default double formatter can write "1e-06", an invalid PDF number.
# Six decimal places can also shift every dash under a large transform.
# Use shortest fixed decimals for both lengths and phase, on paths and text.
proof_capypdf_overlay(drawcontext.cpp
    [==[#include <drawcontext.hpp>]==]
    [==[#include <drawcontext.hpp>
#include <charconv>]==])
# Paths and their transforms need the same precision as dash lengths.
# A small clip in local coordinates can cover a whole page after scaling.
proof_capypdf_overlay(drawcontext.cpp
    [==[void write_matrix(ObjectFormatter &fmt, const PdfMatrix &gm) {]==]
    [==[bool append_pdf_number(std::string &cmd, double value) {
    if(!std::isfinite(value)) return false;
    char buf[350]; // Shortest fixed spelling, even for a subnormal double.
    const auto [end, ec] = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::fixed);
    if(ec != std::errc{}) return false;
    cmd.append(buf, end);
    cmd += ' ';
    return true;
}

void write_matrix(ObjectFormatter &fmt, const PdfMatrix &gm) {]==])

function(proof_capypdf_geometry op format values)
    proof_capypdf_overlay(drawcontext.cpp
        "    auto cmd = std::format(\"${format} ${op}\\n\", ${values});"
        "    std::string cmd;
    for(double value : {${values}}) {
        if(!append_pdf_number(cmd, value)) {
            RETERR(Unreachable);
        }
    }
    cmd += \"${op}\\n\";")
endfunction()
proof_capypdf_geometry(m "{:f} {:f}" "x, y")
proof_capypdf_geometry(l "{:f} {:f}" "x, y")
proof_capypdf_geometry(re "{:f} {:f} {:f} {:f}" "x, y, w, h")
proof_capypdf_geometry(v "{:f} {:f} {:f} {:f}" "x2, y2, x3, y3")
proof_capypdf_geometry(y "{:f} {:f} {:f} {:f}" "x1, y1, x3, y3")
proof_capypdf_geometry(c "{:f} {:f} {:f} {:f} {:f} {:f}" "x1, y1, x2, y2, x3, y3")
proof_capypdf_geometry(cm "{:f} {:f} {:f} {:f} {:f} {:f}" "m1, m2, m3, m4, m5, m6")

proof_capypdf_overlay(drawcontext.cpp
    [==[    auto app = std::back_inserter<std::string>(cmd);
    cmd += "[ ";
    for(size_t i = 0; i < dash_array_length; ++i) {
        std::format_to(app, "{:f} ", dash_array[i]);
    }
    std::format_to(app, "] {} d\n", phase);]==]
    [==[    cmd += "[ ";
    for(size_t i = 0; i < dash_array_length; ++i) {
        if(!append_pdf_number(cmd, dash_array[i])) {
            RETERR(Unreachable);
        }
    }
    cmd += "] ";
    if(!append_pdf_number(cmd, phase)) {
        RETERR(Unreachable);
    }
    cmd += "d\n";]==])
proof_capypdf_overlay(drawcontext.cpp
    [==[            if(dash.array.size() == 0) {
                RETERR(ZeroLengthArray);
            }
            for(auto val : dash.array) {
                if(val < 0) {
                    RETERR(NegativeDash);
                }
            }
            std::string cmd = "[ ";
            for(auto val : dash.array) {
                std::format_to(std::back_inserter(cmd), "{:f} ", val);
            }
            std::format_to(std::back_inserter(cmd), " ] {} d\n", dash.phase);
            cmds.append(cmd);
            RETOK;]==]
    [==[            return cmd_d(dash.array.data(), dash.array.size(), dash.phase);]==])

# A run of type in a spot ink after the first sets its Separation inside the text object,
# which CapyPDF's text serializer aborts on. Set it as the draw context sets one on a path.
proof_capypdf_overlay(drawcontext.cpp
    [==[            } else {
                printf("Given text stroke colorspace not supported yet.\n");]==]
    [==[            } else if(auto sep = std::get_if<SeparationColor>(&sarg.c)) {
                // PROOF: a spot ink's plate, as PdfDrawContext::set_color writes it.
                CHECK_INDEXNESS(sep->id.id, doc->separation_objects);
                const auto idnum = doc->separation_object_number(sep->id);
                used_colorspaces.insert(idnum);
                cmds.append(std::format("/CSpace{} CS\n{:f} SCN\n", idnum, sep->v.v()));
            } else {
                printf("Given text stroke colorspace not supported yet.\n");]==])
proof_capypdf_overlay(drawcontext.cpp
    [==[            } else {
                printf("Given text nonstroke colorspace not supported yet.\n");]==]
    [==[            } else if(auto sep = std::get_if<SeparationColor>(&nsarg.c)) {
                // PROOF: a spot ink's plate, as PdfDrawContext::set_color writes it.
                CHECK_INDEXNESS(sep->id.id, doc->separation_objects);
                const auto idnum = doc->separation_object_number(sep->id);
                used_colorspaces.insert(idnum);
                cmds.append(std::format("/CSpace{} cs\n{:f} scn\n", idnum, sep->v.v()));
            } else {
                printf("Given text nonstroke colorspace not supported yet.\n");]==])

# A subset font's widths (/W) were each cut to a whole thousandth of an em, so a viewer set every
# glyph up to that much short of where the layout put it, and a line of type ended short of its
# measure: a fraction of a point at 10 points (2026-10-24). PDF takes real numbers there.
proof_capypdf_overlay(pdfwriter.cpp
    [==[        std::format_to(bi, "{} ", (int32_t)(double(horiadvance) * 1000 / face->units_per_EM));]==]
    [==[        std::format_to(bi, "{:.3f} ", double(horiadvance) * 1000 / face->units_per_EM);]==])

# Separation names are UTF-8 byte strings, escaped by bytes2pdfstringliteral.
foreach(name document.hpp document.cpp generator.hpp)
    foreach(operation create_separation create_icc_separation)
        proof_capypdf_overlay(${name}
            "${operation}(const asciistring &name,"
            "${operation}(const u8string &name,")
    endforeach()
endforeach()
proof_capypdf_overlay(capi.cpp
    "auto name = validate_ascii(separation_name, strsize);"
    "auto name = validate_utf8(separation_name, strsize);")
# Escape all PDF name delimiters, as well as every non-ASCII UTF-8 byte.
proof_capypdf_overlay(utils.cpp
    "c == '#' || c == '(' || c == ')' || c == ' ' || c == '/'"
    "c == '#' || c == '(' || c == ')' || c == ' ' || c == '/' || c == '<' || c == '>' || c == '[' || c == ']' || c == '%'")

# The C API already creates Lab spaces and sets Lab colours. Text must serialize them too.
foreach(pair "sarg;CS;SCN" "nsarg;cs;scn")
    list(GET pair 0 arg)
    list(GET pair 1 select)
    list(GET pair 2 paint)
    if(arg STREQUAL "sarg")
        set(kind "stroke")
    else()
        set(kind "nonstroke")
    endif()
    proof_capypdf_overlay(drawcontext.cpp
        "            } else {\n                printf(\"Given text ${kind} colorspace not supported yet.\\n\");"
        "            } else if(auto lab = std::get_if<LabColor>(&${arg}.c)) {\n                CHECK_INDEXNESS(lab->id.id, doc->document_objects);\n                used_colorspaces.insert(lab->id.id);\n                cmds.append(std::format(\"/CSpace{} ${select}\\n{:f} {:f} {:f} ${paint}\\n\", lab->id.id, lab->l, lab->a, lab->b));\n            } else {\n                printf(\"Given text ${kind} colorspace not supported yet.\\n\");")
endforeach()

# Only the page, Form and tiling pattern commands are eligible for
# this choice. Keep image, font, object and other streams independent.
proof_capypdf_overlay(document.hpp
    "    bool compress_streams = true;"
    [==[    bool compress_streams = true;
    bool compress_content_streams = true;
    bool predict_rgb_images = false;]==])
proof_capypdf_overlay(pdfwriter.cpp
    "if(pobj.leave_uncompressed_in_debug && !doc.docprops.compress_streams) {"
    [==[if(pobj.leave_uncompressed_in_debug &&
               (!doc.docprops.compress_streams || !doc.docprops.compress_content_streams)) {]==])

# The RGB predictor only competes with a successful ordinary Flate stream.
# Keep the decision next to that stream, before taking its span and length.
proof_capypdf_overlay(document.hpp
    [==[    void copy_common_from(const RawPixelImage &rmd) {]==]
    [==[    bool try_rgb_prediction(std::span<const std::byte> samples, std::vector<std::byte> &compressed) const;

    void copy_common_from(const RawPixelImage &rmd) {]==])
proof_capypdf_overlay(document.cpp
    [==[    std::span<std::byte> compressed_bytes;]==]
    [==[    std::span<std::byte> compressed_bytes;
    bool predicted = false;]==])
proof_capypdf_overlay(document.cpp
    [==[        compression_buffer = std::move(trial_compressed);
        compressed_bytes = compression_buffer;]==]
    [==[        compression_buffer = std::move(trial_compressed);
        if(docprops.predict_rgb_images && docprops.compress_streams && !params.as_mask && !smask_id) {
            predicted = md.try_rgb_prediction(original_bytes, compression_buffer);
        }
        compressed_bytes = compression_buffer;]==])
proof_capypdf_overlay(document.cpp
    [==[    fmt.add_token_pair("/Length", compressed_bytes.size());
    fmt.add_token_pair("/Filter", "/FlateDecode");]==]
    [==[    fmt.add_token_pair("/Length", compressed_bytes.size());
    fmt.add_token_pair("/Filter", "/FlateDecode");
    if(predicted) {
        fmt.add_token("/DecodeParms");
        fmt.begin_dict();
        fmt.add_token_pair("/Predictor", 2);
        fmt.add_token_pair("/Colors", 3);
        fmt.add_token_pair("/BitsPerComponent", 8);
        fmt.add_token_pair("/Columns", md.w);
        fmt.end_dict();
    }]==])

# A blank command stream still needs stream/endstream and a direct
# object. The writer normally uses an empty span to mean a dictionary.
proof_capypdf_overlay(pdfwriter.hpp
    "std::span<std::byte> stream_data);"
    "std::span<std::byte> stream_data, bool force_stream = false);")
proof_capypdf_overlay(pdfwriter.cpp
    "write_finished_object(i, fmt.steal(), pobj.stream.span())"
    "write_finished_object(i, fmt.steal(), pobj.stream.span(), true)")
proof_capypdf_overlay(pdfwriter.cpp
    [==[std::span<std::byte> stream_data) {
    if(use_xref && stream_data.empty()) {]==]
    [==[std::span<std::byte> stream_data, bool force_stream) {
    if(use_xref && stream_data.empty() && !force_stream) {]==])
proof_capypdf_overlay(pdfwriter.cpp
    "if(!stream_data.empty()) {"
    "if(force_stream || !stream_data.empty()) {")
proof_capypdf_overlay(pdfwriter.cpp
    "buf += span2sv(stream_data);"
    "if(!stream_data.empty()) buf += span2sv(stream_data);")

# DeflatePDFObject supplies the final compressed length; a shading must not supply its own.
proof_capypdf_overlay(document.cpp
    [==[rvoe<int32_t> PdfDocument::serialize_shading(const ShadingType4 &shade) {
    const int shadingtype = 4;
    ERC(serialized, serialize_shade4(shade));
    ObjectFormatter fmt;
    fmt.begin_dict();
    fmt.add_token_pair("/ShadingType", shadingtype);
    fmt.add_token_pair("/ColorSpace", colorspace_names.at((int)shade.colorspace));
    fmt.add_token_pair("/BitsPerCoordinate", 32);
    fmt.add_token_pair("/BitsPerComponent", 16);
    fmt.add_token_pair("/BitsPerFlag", 8);
    fmt.add_token_pair("/Length", serialized.length());]==]
    [==[rvoe<int32_t> PdfDocument::serialize_shading(const ShadingType4 &shade) {
    const int shadingtype = 4;
    ERC(serialized, serialize_shade4(shade));
    ObjectFormatter fmt;
    fmt.begin_dict();
    fmt.add_token_pair("/ShadingType", shadingtype);
    fmt.add_token_pair("/ColorSpace", colorspace_names.at((int)shade.colorspace));
    fmt.add_token_pair("/BitsPerCoordinate", 32);
    fmt.add_token_pair("/BitsPerComponent", 16);
    fmt.add_token_pair("/BitsPerFlag", 8);]==])
proof_capypdf_overlay(document.cpp
    [==[rvoe<int32_t> PdfDocument::serialize_shading(const ShadingType6 &shade) {
    const int shadingtype = 6;
    ERC(serialized, serialize_shade6(shade));
    ObjectFormatter fmt;
    fmt.begin_dict();
    fmt.add_token_pair("/ShadingType", shadingtype);
    fmt.add_token_pair("/ColorSpace", colorspace_names.at((int)shade.colorspace));
    fmt.add_token_pair("/BitsPerCoordinate", 32);
    fmt.add_token_pair("/BitsPerComponent", 16);
    fmt.add_token_pair("/BitsPerFlag", 8);
    fmt.add_token_pair("/Length", serialized.length());]==]
    [==[rvoe<int32_t> PdfDocument::serialize_shading(const ShadingType6 &shade) {
    const int shadingtype = 6;
    ERC(serialized, serialize_shade6(shade));
    ObjectFormatter fmt;
    fmt.begin_dict();
    fmt.add_token_pair("/ShadingType", shadingtype);
    fmt.add_token_pair("/ColorSpace", colorspace_names.at((int)shade.colorspace));
    fmt.add_token_pair("/BitsPerCoordinate", 32);
    fmt.add_token_pair("/BitsPerComponent", 16);
    fmt.add_token_pair("/BitsPerFlag", 8);]==])

# The raw builder has no ICC setter. Keep this bridge beside its private C API definition.
proof_capypdf_overlay(capi.cpp
    [==[struct RasterImageBuilder : public _capyPDF_RasterImageBuilder {
    RawPixelImage i;
};]==]
    [==[struct RasterImageBuilder : public _capyPDF_RasterImageBuilder {
    RawPixelImage i;
};
namespace capypdf::proof {
void set_raster_profile(CapyPDF_RasterImageBuilder *builder, std::string_view profile) {
    auto &image = static_cast<::RasterImageBuilder *>(builder)->i;
    auto const *bytes = reinterpret_cast<std::byte const *>(profile.data());
    image.icc_profile.assign(bytes, bytes + profile.size());
}
}]==])

# PACKING unpacks 1/2/4-bit grey to 0..1/3/15 instead of 0..255. Select
# EXPAND only for direct grey or RGB up to 8 bits, where it also resolves
# tRNS to straight alpha. Expanding every PNG would lose the palette indices
# and change the 16-bit colour keys. Both input paths start at byte zero of
# a file or a temporary file. libpng still reads and validates the entire PNG.
proof_capypdf_overlay(imagefileops.cpp
    [==[    png_init_io(pclose.p, f);
    png_read_png(pclose.p, pclose.i, PNG_TRANSFORM_PACKING, nullptr);]==]
    [==[    unsigned char prefix[26];
    if(fread(prefix, 1, sizeof prefix, f) != sizeof prefix || fseek(f, 0, SEEK_SET) != 0 ||
       png_sig_cmp(prefix, 0, 8) || png_get_uint_32(prefix + 8) != 13 || std::memcmp(prefix + 12, "IHDR", 4))
        RETERR(UnsupportedFormat);
    const auto bits = prefix[24];
    const auto type = prefix[25];
    const bool expand = (type == PNG_COLOR_TYPE_GRAY && (bits == 1 || bits == 2 || bits == 4 || bits == 8)) ||
                        (type == PNG_COLOR_TYPE_RGB && bits == 8);
    png_init_io(pclose.p, f);
    png_read_png(pclose.p, pclose.i, expand ? PNG_TRANSFORM_EXPAND : PNG_TRANSFORM_PACKING, nullptr);]==])

# The ordinary PNG loaders take one byte per component, which would consume
# only half of a 16-bit row. libpng leaves these words in PDF byte order.
# Keep the existing ICC bytes and separate straight alpha without resampling.
proof_capypdf_overlay(imagefileops.cpp
    [==[    const auto image_format = png_get_color_type(png_ptr, info_ptr);
    if(image_format == PNG_COLOR_TYPE_RGB_ALPHA) {]==]
    [==[    const auto image_format = png_get_color_type(png_ptr, info_ptr);
    if(png_get_bit_depth(png_ptr, info_ptr) == 16) {
        const bool gray = image_format == PNG_COLOR_TYPE_GRAY || image_format == PNG_COLOR_TYPE_GRAY_ALPHA;
        const bool alpha = image_format == PNG_COLOR_TYPE_GRAY_ALPHA || image_format == PNG_COLOR_TYPE_RGB_ALPHA;
        if(!gray && image_format != PNG_COLOR_TYPE_RGB && image_format != PNG_COLOR_TYPE_RGB_ALPHA)
            RETERR(UnsupportedFormat);
        const size_t colour = gray ? 2 : 6;
        const size_t stride = colour + (alpha ? 2 : 0);
        // The same pixel limit as PROOF's TIFF reader, before multiplying sizes.
        auto rows = png_get_rows(png_ptr, info_ptr);
        if(!rows || !image.md.w || !image.md.h || image.md.w > (1u << 28) / image.md.h ||
           png_get_channels(png_ptr, info_ptr) != stride / 2 ||
           png_get_rowbytes(png_ptr, info_ptr) != image.md.w * stride)
            RETERR(UnsupportedFormat);
        png_color_16p key = nullptr;
        png_bytep entries = nullptr;
        int count = 0;
        const bool keyed = png_get_tRNS(png_ptr, info_ptr, &entries, &count, &key) == PNG_INFO_tRNS;
        if(keyed && (alpha || !key || count != 1)) RETERR(UnsupportedFormat);
        const size_t pixels = size_t(image.md.w) * image.md.h;
        image.md.cs = gray ? CAPY_IMAGE_CS_GRAY : CAPY_IMAGE_CS_RGB;
        image.md.pixel_depth = 16;
        image.pixels.resize(pixels * colour);
        if(alpha || keyed) {
            image.md.alpha_depth = 16;
            image.alpha.resize(pixels * 2);
        }
        for(size_t y = 0; y < image.md.h; ++y) {
            if(!rows[y]) RETERR(UnsupportedFormat);
            const size_t start = y * image.md.w;
            if(!alpha && !keyed) {
                std::memcpy(image.pixels.data() + start * colour, rows[y], image.md.w * colour);
                continue;
            }
            for(size_t x = 0; x < image.md.w; ++x) {
                const auto *pixel = rows[y] + x * stride;
                std::memcpy(image.pixels.data() + (start + x) * colour, pixel, colour);
                auto *coverage = image.alpha.data() + (start + x) * 2;
                if(alpha) {
                    std::memcpy(coverage, pixel + colour, 2);
                } else {
                    // A tRNS key matches the complete word, including its low byte.
                    auto sample = [&](size_t c) { return 256 * pixel[c] + pixel[c + 1]; };
                    const bool hidden = gray ? sample(0) == key->gray :
                        sample(0) == key->red && sample(2) == key->green && sample(4) == key->blue;
                    coverage[0] = coverage[1] = hidden ? std::byte{0} : std::byte{255};
                }
            }
        }
        return RasterImage(std::move(image));
    }
    if(image_format == PNG_COLOR_TYPE_RGB_ALPHA) {]==])

# Keep the two-entry and transparent three/four-entry untagged cases,
# plus tagged RGB palettes. A two-entry palette need not be black and
# white. A tRNS table holds alpha by index and can end before PLTE.
proof_capypdf_overlay(imagefileops.cpp
    [==[        png_color *palette;
        int palette_size;
        png_get_PLTE(png_ptr, info_ptr, &palette, &palette_size);
        std::span<png_color> pspan(palette, palette_size);
        unsigned char *trans;
        int num_trans;
        png_color_16p trcolor;
        auto trns_rc = png_get_tRNS(png_ptr, info_ptr, &trans, &num_trans, &trcolor);
        const int32_t num_channels = png_get_channels(png_ptr, info_ptr);
        if(num_channels != 1) {
            RETERR(UnsupportedFormat);
        }
        if(palette_size == 2) {
            // FIXME: validate that the two entries in the file are in fact black and white.

            // Some programs write ICC profiles to monochrome images. They confuse
            // PDF renderers quite a bit so delete.
            image.icc_profile.clear();
            // white
            load_mono_png(png_ptr, info_ptr, pspan, image);
        } else if((palette_size == 3 || palette_size == 4) && trns_rc == PNG_INFO_tRNS) {
            std::span<unsigned char> aspan(trans, num_trans);
            image.icc_profile.clear();
            ERCV(try_load_mono_alpha_png(png_ptr, info_ptr, pspan, aspan, image));
        } else {
            RETERR(NonBWColormap);
        }]==]
    [==[        png_colorp palette = nullptr;
        int size = 0;
        if(png_get_PLTE(png_ptr, info_ptr, &palette, &size) != PNG_INFO_PLTE ||
           !palette || size < 1 || size > 256) RETERR(UnsupportedFormat);
        png_bytep trans = nullptr;
        png_color_16p key = nullptr;
        int count = 0;
        const bool alpha = png_get_tRNS(png_ptr, info_ptr, &trans, &count, &key) == PNG_INFO_tRNS;
        if(alpha && (!trans || count < 1 || count > size)) RETERR(UnsupportedFormat);
        if(image.icc_profile.empty() && size != 2 && !(alpha && (size == 3 || size == 4)))
            RETERR(NonBWColormap);
        auto rows = png_get_rows(png_ptr, info_ptr);
        if(!rows || !image.md.w || !image.md.h || image.md.w > (1u << 28) / image.md.h ||
           png_get_channels(png_ptr, info_ptr) != 1 || png_get_rowbytes(png_ptr, info_ptr) != image.md.w)
            RETERR(UnsupportedFormat);
        const bool mono = image.icc_profile.empty() &&
            std::all_of(palette, palette + size, [](png_color const &c) {
                return is_white(c) || (c.red == 0 && c.green == 0 && c.blue == 0);
            });
        image.md.cs = mono ? CAPY_IMAGE_CS_GRAY : CAPY_IMAGE_CS_RGB;
        image.md.pixel_depth = mono ? 1 : 8;
        const size_t stride = mono ? (image.md.w + 7) / 8 : image.md.w * 3;
        image.pixels.resize(stride * image.md.h);
        if(alpha) {
            image.md.alpha_depth = 8;
            image.alpha.resize(size_t(image.md.w) * image.md.h);
        }
        for(size_t y = 0; y < image.md.h; ++y) {
            if(!rows[y]) RETERR(UnsupportedFormat);
            auto *dst = image.pixels.data() + y * stride;
            for(size_t x = 0; x < image.md.w; ++x) {
                const auto index = rows[y][x];
                if(index >= size) RETERR(UnsupportedFormat);
                const auto &c = palette[index];
                if(mono) {
                    // Most significant bit first, with fresh padding for every row.
                    if(is_white(c)) dst[x / 8] |= std::byte(0x80 >> (x % 8));
                } else {
                    dst[3 * x] = std::byte(c.red);
                    dst[3 * x + 1] = std::byte(c.green);
                    dst[3 * x + 2] = std::byte(c.blue);
                }
                if(alpha) image.alpha[y * image.md.w + x] = std::byte(index < count ? trans[index] : 255);
            }
        }]==])

# Preserve the compressed codestream. Only Adobe CMYK and YCCK are inverted.
proof_capypdf_overlay(imagefileops.cpp
    [==[        im.decode = std::vector<double>{1, 0, 1, 0, 1, 0, 1, 0};
        break;
    case JCS_YCCK:]==]
    [==[        if(cinfo.saw_Adobe_marker)
            im.decode = std::vector<double>{1, 0, 1, 0, 1, 0, 1, 0};
        break;
    case JCS_YCCK:]==])
proof_capypdf_overlay(capi.cpp
    [==[struct _capyPDF_RasterImage {
    RasterImage ri;
};]==]
    [==[struct _capyPDF_RasterImage {
    RasterImage ri;
};
namespace capypdf::proof {
std::string_view png8_samples(CapyPDF_RasterImage const *image, int width, int height, bool gray) {
    auto const *raw = std::get_if<RawPixelImage>(&image->ri);
    if(!raw || width <= 0 || height <= 0 || raw->md.w != uint32_t(width) || raw->md.h != uint32_t(height) ||
       raw->md.cs != (gray ? CAPY_IMAGE_CS_GRAY : CAPY_IMAGE_CS_RGB) || raw->md.pixel_depth != 8 ||
       raw->md.compression != CAPY_COMPRESSION_NONE || !raw->alpha.empty() ||
       !raw->icc_profile.empty() || !raw->decode.empty() ||
       raw->pixels.size() != uint64_t(width) * height * (gray ? 1 : 3)) return {};
    return {reinterpret_cast<const char *>(raw->pixels.data()), raw->pixels.size()};
}
std::string_view cmyk_picture_profile(CapyPDF_RasterImage *image, bool clear) {
    auto *jpg = std::get_if<jpg_image>(&image->ri);
    auto *raw = std::get_if<RawPixelImage>(&image->ri);
    if((jpg && jpg->cs != CAPY_DEVICE_CS_CMYK) || (raw && raw->md.cs != CAPY_IMAGE_CS_CMYK)) return {};
    auto &bytes = jpg ? jpg->icc_profile : raw->icc_profile;
    if(clear) bytes.clear();
    if(bytes.empty()) return {};
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
}]==])

# Shadings still encode four CMYK components. Allow an ICC reference for those
# components, scoped to the actual shading rather than the next generator call.
proof_capypdf_overlay(capi.cpp
    [==[struct _capyPDF_Shading {
    PdfShading sh;
};]==]
    [==[struct _capyPDF_Shading {
    PdfShading sh;
    std::optional<CapyPDF_IccColorSpaceId> profile{};
    std::vector<std::array<double, 8>> tensors{};
};
namespace capypdf::proof {
void set_shading_profile(CapyPDF_Shading *shading, CapyPDF_IccColorSpaceId profile) {
    shading->profile = profile;
}
void set_shading_tensors(CapyPDF_Shading *shading, std::vector<std::array<double, 8>> points) {
    shading->tensors = std::move(points);
}
}]==])
proof_capypdf_overlay(capi.cpp "g->add_shading(shade->sh)" "g->add_shading(shade->sh, shade->profile, shade->tensors)")
set(icc_arg "std::optional<CapyPDF_IccColorSpaceId> profile")
set(mesh_arg "const std::vector<std::array<double, 8>> &tensors")
proof_capypdf_overlay(generator.hpp
    "add_shading(const PdfShading &shade) { return pdoc.add_shading(shade); }"
    "add_shading(const PdfShading &shade, ${icc_arg}, ${mesh_arg}) { return pdoc.add_shading(shade, profile, tensors); }")
proof_capypdf_overlay(document.hpp "add_shading(PdfShading sh);" "add_shading(PdfShading sh, ${icc_arg}, ${mesh_arg});")
proof_capypdf_overlay(document.cpp "add_shading(PdfShading sh) {" "add_shading(PdfShading sh, ${icc_arg}, ${mesh_arg}) {")
proof_capypdf_overlay(document.cpp "serialize_shading(sh));" "serialize_shading(sh, profile, tensors));")
foreach(type PdfShading ShadingType2 ShadingType3 ShadingType6)
    set(extra "")
    if(type STREQUAL "PdfShading" OR type STREQUAL "ShadingType6")
        set(extra ", ${mesh_arg}")
    endif()
    foreach(file document.hpp document.cpp)
        proof_capypdf_overlay(${file} "serialize_shading(const ${type} &shade)"
                                    "serialize_shading(const ${type} &shade, ${icc_arg}${extra})")
    endforeach()
endforeach()
foreach(n 2 3 6)
    set(extra "")
    if(n EQUAL 6)
        set(extra ", tensors")
    endif()
    proof_capypdf_overlay(document.cpp "serialize_shading(*sh${n});" "serialize_shading(*sh${n}, profile${extra});")
    set(prefix "    const int shadingtype = ${n};")
    if(n EQUAL 6)
        string(APPEND prefix "\n    ERC(serialized, serialize_shade6(shade));")
    endif()
    string(APPEND prefix [==[

    ObjectFormatter fmt;
    fmt.begin_dict();
    fmt.add_token_pair("/ShadingType", shadingtype);]==])
    proof_capypdf_overlay(document.cpp
        "${prefix}\n    fmt.add_token_pair(\"/ColorSpace\", colorspace_names.at((int)shade.colorspace));"
        "${prefix}\n    fmt.add_token(\"/ColorSpace\");\n    if(profile) fmt.add_object_ref(get(*profile).object_num);\n    else fmt.add_token(colorspace_names.at((int)shade.colorspace));")
endforeach()

# Shading type 7 uses the same four corner colours and twelve edge coordinates
# as type 6, with four interior points immediately before the colours.
# Keep the coordinates with their own shading during registration.
proof_capypdf_overlay(document.cpp
    "serialize_shade6(const ShadingType6 &shade) {"
    "serialize_shade6(const ShadingType6 &shade, ${mesh_arg}) {
    if(!tensors.empty() && tensors.size() != shade.elements.size()) RETERR(IncorrectShadingType);
    size_t patch_index = 0;")
proof_capypdf_overlay(document.cpp
    [==[        for(const auto &p : e.p) {
            const double xratio =
                std::clamp((p.x - shade.minx) / (shade.maxx - shade.minx), 0.0, 1.0);
            const double yratio =
                std::clamp((p.y - shade.miny) / (shade.maxy - shade.miny), 0.0, 1.0);

            ERCV(append_floatvalue<uint32_t>(s, xratio));
            ERCV(append_floatvalue<uint32_t>(s, yratio));
        }
        for(const auto &colorobj : e.c) {]==]
    [==[        for(const auto &p : e.p) {
            const double xratio =
                std::clamp((p.x - shade.minx) / (shade.maxx - shade.minx), 0.0, 1.0);
            const double yratio =
                std::clamp((p.y - shade.miny) / (shade.maxy - shade.miny), 0.0, 1.0);

            ERCV(append_floatvalue<uint32_t>(s, xratio));
            ERCV(append_floatvalue<uint32_t>(s, yratio));
        }
        if(!tensors.empty()) {
            const auto &points = tensors.at(patch_index++);
            for(size_t k = 0; k < points.size(); k += 2) {
                const double xratio =
                    std::clamp((points[k] - shade.minx) / (shade.maxx - shade.minx), 0.0, 1.0);
                const double yratio =
                    std::clamp((points[k + 1] - shade.miny) / (shade.maxy - shade.miny), 0.0, 1.0);
                ERCV(append_floatvalue<uint32_t>(s, xratio));
                ERCV(append_floatvalue<uint32_t>(s, yratio));
            }
        }
        for(const auto &colorobj : e.c) {]==])
proof_capypdf_overlay(document.cpp
    [==[    const int shadingtype = 6;
    ERC(serialized, serialize_shade6(shade));]==]
    [==[    const int shadingtype = tensors.empty() ? 6 : 7;
    ERC(serialized, serialize_shade6(shade, tensors));]==])

# An ordinary print intent is catalog metadata. Do not change the generator's
# colour converter, device profiles, PDF version or conformance subtype.
proof_capypdf_overlay(generator.hpp
    [==[        return pdoc.add_icc_profile(bytes, num_channels);
    }]==]
    [==[        return pdoc.add_icc_profile(bytes, num_channels);
    }
    void set_press_intent(CapyPDF_IccColorSpaceId id, const u8string &description) {
        pdoc.set_press_intent(id, description);
    }]==])
proof_capypdf_overlay(document.hpp
    "    rvoe<CapyPDF_IccColorSpaceId> load_icc_file(const char *fname);"
    [==[    rvoe<CapyPDF_IccColorSpaceId> load_icc_file(const char *fname);
    void set_press_intent(CapyPDF_IccColorSpaceId id, const u8string &description);]==])
proof_capypdf_overlay(document.cpp
    "void PdfDocument::create_output_intent() {"
    [==[void PdfDocument::set_press_intent(CapyPDF_IccColorSpaceId id, const u8string &description) {
    ObjectFormatter fmt;
    fmt.begin_dict();
    fmt.add_token_pair("/Type", "/OutputIntent");
    fmt.add_token_pair("/S", "/GTS_PDFX");
    // The document stores no registry key. A profile description is not one.
    fmt.add_token_pair("/OutputConditionIdentifier", "(Custom)");
    fmt.add_token_pair("/OutputCondition", utf8_to_pdfutf16be(description));
    fmt.add_token_pair("/Info", utf8_to_pdfutf16be(description));
    fmt.add_token("/DestOutputProfile");
    fmt.add_object_ref(get(id).stream_num);
    fmt.end_dict();
    output_intent_object = add_object(FullPDFObject{fmt.steal(), {}});
}

void PdfDocument::create_output_intent() {]==])

# file(CONFIGURE) preserves the timestamp if the final content is unchanged.
function(proof_write_capypdf_overlays)
    get_property(overlaid GLOBAL PROPERTY PROOF_CAPYPDF_OVERLAID)
    foreach(name IN LISTS overlaid)
        get_property(text GLOBAL PROPERTY "PROOF_CAPYPDF_TEXT_${name}")
        file(CONFIGURE OUTPUT "${CAPYPDF_PROOF_DIR}/${name}" CONTENT "${text}" @ONLY)
        set_property(GLOBAL PROPERTY "PROOF_CAPYPDF_TEXT_${name}")
    endforeach()
    set_property(GLOBAL PROPERTY PROOF_CAPYPDF_OVERLAID)
endfunction()
proof_write_capypdf_overlays()

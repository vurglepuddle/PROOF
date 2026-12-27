// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SEEN_UI_DIALOG_EXPORT_PDF_DIALOG_H
#define SEEN_UI_DIALOG_EXPORT_PDF_DIALOG_H

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <glibmm/ustring.h>

class SPDocument;
namespace Inkscape::Extension { class Output; }

namespace Inkscape::UI::Dialog {

// Shared by the Compression tab and the review of Adobe PDF settings. Grayscale pictures have the same sizes.
struct RgbSize {
    char const *ppi;
    int above;
};

inline constexpr RgbSize RGB_SIZES[] = {{"96", 144}, {"150", 225}, {"300", 450}};

struct PdfExportSettings
{
    std::string version = "PDF-1.7";
    std::string text = "embed";
    bool strokes = false;
    bool rasterize = true;
    int resolution = 300;
    bool page_bleed = true;
    std::array<double, 4> custom_bleed{}; ///< Top, right, bottom and left in points when not using document bleed.
    bool trim_marks = false;
    bool bleed_marks = false; ///< Corner lines along the outside of the included bleed.
    double trim_mark_offset = 6; ///< In points, shared by all the printer's marks.
    double trim_mark_weight = 0.25;
    bool registration_marks = false;
    bool colour_bar = false; ///< Eight patches of the process inks below the page.
    bool page_information = false; ///< Output page number, page count and trim size on all plates.
    bool hyperlinks = true;
    bool layers = true; ///< Visible layers with a name become layers of the PDF. Their artwork is there either way.
    /// Each page gets a small picture of itself. This is kept but does nothing with a LaTeX overlay.
    bool thumbnails = false;
    bool fast_web_view = false; ///< Keep the request even when the local helper is unavailable.
    bool compress_content = true; ///< Lossless compression of the drawing commands written to the PDF.
    bool rgb_prediction = false; ///< Try horizontal prediction for eligible RGB pictures.
    std::string downsample_rgb = "off"; ///< Optional lossy reduction of eligible RGB PNGs, in ppi.
    std::string downsample_gray = "off"; ///< The same for grayscale PNGs, chosen on its own.
    std::string jpeg_rgb = "off"; ///< Optional JPEG compression, independent of picture size.
    std::string jpeg_gray = "off"; ///< The same for grayscale PNGs, which stay grayscale. Chosen on its own.
    bool mono_png_1bit = false; ///< Keep eligible 1-bit grayscale PNGs at full size with lossless Flate compression.
    bool keep_retained_gray_icc = false; ///< Keep the original ICC profile with eligible retained gray samples.

    /// Whether the writer has the option at all. Builds that can't draw PDF pages don't.
    static bool can_embed_thumbnails(Extension::Output const &output);
    static bool offers_fast_web_view(Extension::Output const &output);
    static bool can_add_colour_bar(Extension::Output const &output);
    static bool can_add_page_information(Extension::Output const &output);
    static bool can_add_bleed_marks(Extension::Output const &output);
    static bool can_choose_compression(Extension::Output const &output);
    static bool can_predict_rgb(Extension::Output const &output);
    static bool can_keep_mono_png(Extension::Output const &output);
    static bool can_keep_retained_gray_icc(Extension::Output const &output);
    static bool can_downsample_rgb(Extension::Output const &output);
    static bool can_downsample_gray(Extension::Output const &output);
    static bool can_encode_jpeg(Extension::Output const &output);
    static bool can_encode_gray_jpeg(Extension::Output const &output);
    /// The factory settings behind [PROOF Default], in PDF 2.0 for a writer without PDF 1.7.
    static PdfExportSettings defaults(Extension::Output const &output);
    static PdfExportSettings load(Extension::Output const &output);
    void apply(Extension::Output &output) const;
    /// Whether these give another PDF than the preset. Sizes don't count while their marks are off, nor
    /// do thumbnails, Fast Web View or compression choices with a LaTeX overlay.
    bool is_modified(PdfExportSettings const &preset) const;
    bool trim_only() const { return text != "LaTeX" && !page_bleed && custom_bleed == std::array<double, 4>{}; }
    bool has_warnings() const
    {
        return version == "PDF-2.0" || text != "embed" || strokes || trim_only() || keep_retained_gray_icc ||
               downsample_rgb != "off" || downsample_gray != "off" || jpeg_rgb != "off" || jpeg_gray != "off";
    }
};

/**
 * The user's own presets, kept by name in the preferences.
 *
 * Load them when the window opens, stage(), rename() or remove() them while it's open and commit() the changes
 * once it is accepted. Without commit() nothing is stored. The factory preset isn't one of these.
 */
class PdfPresets
{
public:
    struct Preset
    {
        Glib::ustring name; ///< Plain text from the user, never markup or a path.
        PdfExportSettings settings;
        Glib::ustring path; ///< Its group in the preferences. A new preset has none until commit().
        bool staged = false;
        bool renamed = false; ///< Only the name is to be stored. A staged preset stores its name anyway.
        std::map<std::string, std::string> record; ///< All of its group as last read or stored here.

        bool changed() const { return staged || renamed; }
    };

    enum class NameCheck
    {
        Free,
        Exists,     ///< One of the presets has it. Ask before staging it with replace.
        Empty,
        TooLong,
        Invalid,    ///< Has line breaks or other characters that aren't text.
        Reserved,   ///< Reads like the factory preset or like a preset with changes.
        Unreadable, ///< Belongs to a stored preset that isn't in the list. It's kept, so pick another name.
    };

    static constexpr std::size_t MAX_NAME = 60; ///< In characters.

    /// All presets that can be read, oldest first. PDF 1.7 becomes 2.0 for a writer without it, and
    /// thumbnails, colour bar and page information are off where unsupported or absent from old
    /// presets. Older presets keep layers and compress drawing commands.
    static PdfPresets load(Extension::Output const &output);
    /// What to call a preset whose settings have been changed.
    static Glib::ustring modified_label(Glib::ustring const &name);

    /// Positions in the list stay the same while presets are staged or renamed. Later ones move up when one
    /// is removed.
    std::vector<Preset> const &list() const { return _list; }
    /// Names are the same if they only differ in case, spacing or invisible characters.
    std::optional<std::size_t> find(Glib::ustring const &name) const;
    NameCheck check(Glib::ustring const &name) const;
    /// The same for a new name of the preset at this position. Its own is Free, also in another spelling.
    NameCheck check_rename(std::size_t index, Glib::ustring const &name) const;
    /// Keep the settings under a name until commit(). Gives the position in the list, or nothing if the
    /// name isn't Free. With replace, a name that Exists is taken over.
    std::optional<std::size_t> stage(Glib::ustring const &name, PdfExportSettings const &settings,
                                     bool replace = false);
    /// Give a preset another name until commit(), which stores that and nothing else of it. Does nothing and
    /// gives false if there is no such preset or check_rename() isn't Free.
    bool rename(std::size_t index, Glib::ustring const &name);
    /// Take a preset out of the list, and its name and options out of the preferences on commit(). Its name is
    /// Free again.
    bool remove(std::size_t index);
    /// Store all changes made here, or none of them. None are stored, and it gives false, if something else has
    /// changed one of these presets since it was read here, or another preset has got one of the new names.
    bool commit();

private:
    std::vector<Preset> _list;
    std::vector<Preset> _removed; ///< Those that are stored.
    std::vector<std::string> _unreadable;
};

/// Only an interactive save supplies view_this_save. It receives this save's
/// choice on acceptance, or false on cancellation and for settings alone.
/// The document supplies the Output page at the time the dialog opens.
bool export_pdf_dialog(Extension::Output &output, bool settings, bool *view_this_save = nullptr,
                       SPDocument *document = nullptr);

} // namespace Inkscape::UI::Dialog

#endif

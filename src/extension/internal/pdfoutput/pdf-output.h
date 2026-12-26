// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Output an SVG to a PDF using capypdf
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com?
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef EXTENSION_INTERNAL_PDFOUTPUT_H
#define EXTENSION_INTERNAL_PDFOUTPUT_H

#include <string>
#include "extension/implementation/implementation.h"
#include "extension/export-report.h"

namespace Inkscape::Extension::Internal {

void report_uneven_strokes(SPDocument &, ExportReport &);

class PdfOutput : public Inkscape::Extension::Implementation::Implementation
{
public:
    bool check(Inkscape::Extension::Extension *module) override;
    std::optional<bool> output_prefs(Inkscape::Extension::Output *module, bool settings) override;
    void save(Inkscape::Extension::Output *mod, SPDocument *doc, char const *filename) override;
    static void init();
    static bool supports_pdf17();
    static bool fast_web_view_available();

    struct OutputIntent {
        enum class Kind { RGB, NoPress, Press, Unsupported };
        Kind kind;
        std::string name;
    };
    static OutputIntent output_intent(SPDocument &doc);

    // Supply the actual drawing for one call to Output::prefs. Consume
    // it before the dialog opens, including for Export row settings.
    class DialogDocument {
    public:
        DialogDocument(Inkscape::Extension::Output *output, SPDocument *document);
        ~DialogDocument();
        DialogDocument(DialogDocument const &) = delete;
        DialogDocument &operator=(DialogDocument const &) = delete;
    private:
        PdfOutput *_pdf = nullptr;
        SPDocument *_previous = nullptr;
    };

    // The file chooser can offer to view this PDF. Consent is consumed
    // by one dialog and belongs to its caller, never to a saved option.
    class ViewAfterSaving {
    public:
        explicit ViewAfterSaving(Inkscape::Extension::Output *output);
        ~ViewAfterSaving();
        ViewAfterSaving(ViewAfterSaving const &) = delete;
        ViewAfterSaving &operator=(ViewAfterSaving const &) = delete;
        bool requested() const { return _requested; }
    private:
        PdfOutput *_pdf = nullptr;
        bool *_previous = nullptr;
        bool _requested = false;
    };

    // The Export window and the command line can fit an artificial
    // page to a selection or a drawing. Only the caller knows its origin.
    class AreaExport {
    public:
        AreaExport(Inkscape::Extension::Output &output, bool area);
        ~AreaExport();
        AreaExport(AreaExport const &) = delete;
        AreaExport &operator=(AreaExport const &) = delete;
    private:
        PdfOutput *_pdf;
        bool _previous = false;
    };

private:
    static void optimize_for_web(std::string const &draft, std::string const &destination);
    /// With thumbnails or Fast Web View this is a draft. Keep all diagnostics until publication.
    void write_pdf(Inkscape::Extension::Output *mod, SPDocument *doc, char const *filename,
                   bool thumbnails, bool staged);

    bool _area_export = false;
    SPDocument *_dialog_document = nullptr;
    bool *_view_choice = nullptr;
};

} // namespace Inkscape::Extension::Internal

#endif /* !EXTENSION_INTERNAL_PDFOUTPUT_H */

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :

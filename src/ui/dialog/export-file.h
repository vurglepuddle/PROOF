// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_EXPORT_FILE_H
#define INKSCAPE_UI_DIALOG_EXPORT_FILE_H

#include <memory>
#include <optional>
#include <string_view>
#include "export-panel-plan.h"
#include "extension/export-report.h"

class SPDocument;
class SPPage;
namespace Inkscape::Extension { class Output; }
namespace Inkscape::Colors { class Color; }

namespace Inkscape::UI::Dialog::ExportPlanning {

enum class SizeKind { Scale, Width, Height, Dpi };
struct Size {
    SizeKind kind = SizeKind::Scale;
    double value = 1;
};
struct Row {
    Format format;
    Size size;
};
struct Pixels {
    int width, height;
    double dpi;
};
struct PlannedFile {
    File file;
    std::string extension;
    std::optional<Pixels> pixels; // Empty for original-size vector files.
    std::size_t pages;
    bool area_only = false;
    // The graphic and the LaTeX companion form one result and retry together.
    // No value for a standalone file. Otherwise record a second conflict.
    std::optional<bool> latex_conflict = std::nullopt;
    std::size_t file_count() const { return latex_conflict ? 2 : 1; }
    std::string latex_name() const { return file.filename + "_tex"; }
    std::size_t refresh_conflicts();
};
enum class State { Ready, NothingTicked, NoSelection, NoFormats, MissingFolder, InvalidName, InvalidSize, OpenDocument };
struct Plan {
    State state;
    std::vector<PlannedFile> outputs;
    std::size_t replacements = 0;
    std::string open_document = {}; // The destination which gave State::OpenDocument.
    std::size_t file_count() const;
};

// Item rectangles are in CSS pixels. No desktop, selection or mutable extension
// state is needed to recalculate a file list.
bool latex_writer(std::string_view id);
double one_x_dpi(SPDocument const &doc);
std::optional<Row> next_size(std::vector<Row> const &rows, Format format);
// source_path is the open document's own file, in the filesystem encoding. An
// export holds only part of the drawing, so a plan never replaces that file.
Plan plan_files(Input const &input, std::vector<Row> const &rows, double base_dpi,
                std::string const &folder, std::string const &name, std::string const &source_path = {});

enum class Outcome { Written, Failed, Cancelled };
struct Result {
    Outcome outcome;
    std::string reason;
    Extension::ExportReport report;
};
struct Summary {
    std::size_t written = 0, cancelled = 0;
    std::vector<std::size_t> failed; // Indices into the frozen plan for Retry failed.
};
Summary summarize(std::vector<Result> const &results);

// The caller resolves missing links once before freezing the plan and prompts
// for replacements once. A new conflict after that decision is never approved.
// Neither is replacing the open document. If source is a snapshot, pass the path
// of the original in source_path, otherwise source's own path is used. It is read
// again just before publication, so progress can update it after a Save As.
Result write_file(SPDocument &source, PlannedFile const &output, Extension::Output &extension,
                  Colors::Color const &background, Extension::MissingLinkAction links,
                  bool replace, std::function<bool(float)> const &progress = {},
                  std::string const &source_path = {});

// Operates on the export copy. Pages must belong to that copy.
void normalize_page_origin(SPDocument &copy);
std::vector<SPPage const *> export_pages(SPDocument &copy, Item const &item);
void prepare_vector(SPDocument *copy_doc, std::vector<std::string> const &selected_ids,
                    std::vector<SPPage const *> const &pages, Extension::Output const *page_output = nullptr);
std::unique_ptr<SPDocument> vector_copy(SPDocument &source, Item const &item);

} // namespace Inkscape::UI::Dialog::ExportPlanning
#endif

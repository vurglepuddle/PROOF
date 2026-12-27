// SPDX-License-Identifier: GPL-2.0-or-later
// Shared export preparation, originally in Export::exportVector.
#include "export-file.h"

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <algorithm>
#include <cmath>
#include <climits>
#include <map>
#include <set>
#include <giomm/file.h>
#include <glib/gstdio.h>
#include <glibmm/convert.h>
#include <glibmm/fileutils.h>

#include "colors/color.h"
#include "document.h"
#include "extension/output.h"
#ifdef WITH_CAPYPDF
#include "extension/internal/pdfoutput/page-bleed.h"
#include "extension/internal/pdfoutput/pdf-output.h"
#endif
#include "helper/png-write.h"
#include "io/file-identity.h"
#include "object/object-set.h"
#include "object/sp-clippath.h"
#include "object/sp-defs.h"
#include "object/sp-marker.h"
#include "object/sp-mask.h"
#include "object/sp-page.h"
#include "object/sp-pattern.h"
#include "object/sp-root.h"
#include "object/sp-shape.h"
#include "object/sp-use.h"
#include "object/weakptr.h"
#include "page-manager.h"
#include "style.h"
#include "util/scope_exit.h"
#include "util/units.h"
#include "xml/document.h"
#include "xml/href-attribute-helper.h"
#include "export-latex-pair.h"

namespace Inkscape::UI::Dialog::ExportPlanning {

double one_x_dpi(SPDocument const &doc)
{
    // AI artboards are in points, even if the ruler caused the importer to
    // express the physical root width in px (ai-native-import.cpp, unit_of).
    auto path = doc.getDocumentFilename();
    if (path && Glib::filename_to_utf8(path).lowercase().raw().ends_with(".ai")) return 72;
    return doc.getWidth().unit->abbr == "px" ? 96 : 72;
}

static constexpr std::pair<double, char const *> presets[] = {
    {1, ""}, {2, "@2x"}, {3, "@3x"}, {4, "@4x"}, {.5, "@0.5x"}, {1.5, "@1.5x"}
};

std::optional<Row> next_size(std::vector<Row> const &rows, Format format)
{
    if (!format.raster) return {};
    for (auto [scale, suffix] : presets) {
        if (std::none_of(rows.begin(), rows.end(), [&](auto const &row) {
            return row.format.raster && row.format.extension == format.extension &&
                   row.size.kind == SizeKind::Scale && row.size.value == scale;
        })) {
            format.suffix = suffix;
            return Row{format, {SizeKind::Scale, scale}};
        }
    }
    return {};
}

static std::optional<Pixels> resolve_pixels(Geom::Rect const &area, Size size, double base)
{
    if (!(size.value > 0) || !std::isfinite(size.value)) return {};
    double dpi = 0;
    switch (size.kind) {
        case SizeKind::Scale:
            if (std::none_of(std::begin(presets), std::end(presets),
                             [&](auto p) { return p.first == size.value; })) return {};
            dpi = size.value * base;
            break;
        case SizeKind::Width:
        case SizeKind::Height:
            if (size.value != std::floor(size.value)) return {};
            dpi = 96 * size.value / (size.kind == SizeKind::Width ? area.width() : area.height());
            break;
        case SizeKind::Dpi: dpi = size.value; break;
    }
    // PNG pHYs uses unsigned 32-bit pixels per metre.
    if (!(dpi > 0 && dpi <= UINT32_MAX * .0254)) return {};
    auto w = std::round(area.width() * dpi / 96);
    auto h = std::round(area.height() * dpi / 96);
    // png-write.cpp allocates 64 RGBA rows with unsigned long arithmetic,
    // which is still 32 bit on 64-bit Windows.
    if (!(w >= 0 && w <= INT_MAX && w <= ULONG_MAX / (4 * 64) && h >= 0 && h <= INT_MAX)) return {};
    return Pixels{std::max(1, int(w)), std::max(1, int(h)), dpi};
}

bool latex_writer(std::string_view id)
{
    return id == "org.inkscape.output.pdf.capypdf" || id == "org.inkscape.output.pdf.cairorenderer" ||
           id == SP_MODULE_KEY_PRINT_CAIRO_PS || id == SP_MODULE_KEY_PRINT_CAIRO_EPS;
}

std::size_t Plan::file_count() const
{
    std::size_t count = 0;
    for (auto const &output : outputs) count += output.file_count();
    return count;
}

static bool destination_exists(std::string const &path)
{
    auto const name = Glib::filename_from_utf8(path);
    return g_file_test(name.c_str(), GFileTest(G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK));
}

std::size_t PlannedFile::refresh_conflicts()
{
    file.conflict = destination_exists(file.filename);
    if (latex_conflict) latex_conflict = destination_exists(latex_name());
    return file.conflict + latex_conflict.value_or(false);
}

// The name in this output, graphic or LaTeX companion, which leads to the open
// document's file. Empty if the output leaves that file alone.
static std::string open_document_name(PlannedFile const &output, IO::FileIdentity const &source)
{
    auto matches = [&](std::string const &name) {
        return source.same_file(IO::FileIdentity(Glib::filename_from_utf8(name)));
    };
    if (matches(output.file.filename)) return output.file.filename;
    if (output.latex_conflict && matches(output.latex_name())) return output.latex_name();
    return {};
}

Plan plan_files(Input const &input, std::vector<Row> const &rows, double base_dpi,
                std::string const &folder, std::string const &name, std::string const &source_path)
{
    auto chosen = items(input);
    if (chosen.empty()) {
        if ((input.mode == Mode::Selection || input.hide) && input.selection.empty()) return {State::NoSelection, {}};
        return {State::NothingTicked, {}};
    }
    if (rows.empty()) return {State::NoFormats, {}};
    std::vector<Format> formats;
    for (auto const &row : rows) {
        auto const &f = row.format;
        // Validate the suffix inside a filename, not as a standalone stem.
        // Keep literal spaces, dots and punctuation. Never create a subpath.
        auto const probe = "file" + f.suffix + f.extension;
        if (f.extension.size() < 2 || f.extension.front() != '.' || safe_page_filename(probe) != probe)
            return {State::InvalidName, {}};
        formats.push_back(f);
    }
    auto directory = Glib::filename_from_utf8(folder);
    Plan plan{g_file_test(directory.c_str(), G_FILE_TEST_IS_DIR) ? State::Ready : State::MissingFolder, {}};
    for (auto &file : files(chosen, formats, input.mode, folder, name, destination_exists, true)) {
        auto const &row = rows[file.format];
        std::optional<Pixels> pixels;
        if (row.format.raster) {
            pixels = resolve_pixels(file.item.area, row.size, base_dpi);
            if (!pixels) return {State::InvalidSize, {}};
        }
        auto count = std::max<std::size_t>(1, file.item.pages.size());
        plan.replacements += file.conflict;
        plan.outputs.push_back({std::move(file), row.format.extension, pixels, count, input.mode != Mode::Pages});
        if (row.format.latex) {
            auto &out = plan.outputs.back();
            out.latex_conflict = destination_exists(out.latex_name());
            plan.replacements += *out.latex_conflict;
        }
    }
    // Stop the whole batch before its first file, as for an invalid name.
    if (plan.state == State::Ready && !source_path.empty()) {
        IO::FileIdentity const source(source_path);
        for (auto const &output : plan.outputs) {
            plan.open_document = open_document_name(output, source);
            if (plan.open_document.empty()) continue;
            plan.state = State::OpenDocument;
            break;
        }
    }
    return plan;
}

Summary summarize(std::vector<Result> const &results)
{
    Summary summary;
    for (std::size_t i = 0; i < results.size(); ++i) {
        switch (results[i].outcome) {
            case Outcome::Written: ++summary.written; break;
            case Outcome::Failed: summary.failed.push_back(i); break;
            case Outcome::Cancelled: ++summary.cancelled; break;
        }
    }
    return summary;
}

// Definitions outside the crop can contain a use of a shape in the drawing.
// Keep that shape without expanding the selection or the output bounds.
static std::vector<SPObject *> crop_dependencies(std::vector<SPObject *> const &objects, bool follow_paint)
{
    auto keep = objects;
    auto pending = objects;
    std::set<SPObject *> visited;
    std::set<SPObject *> targets;
    auto effects = [&](SPObject *obj) {
        if (auto item = cast<SPItem>(obj)) {
            if (auto clip = item->getClipObject()) pending.push_back(clip);
            if (auto mask = item->getMaskObject()) pending.push_back(mask);
        } else if (auto path = cast<SPClipPath>(obj)) {
            if (auto clip = path->getClipObject()) pending.push_back(clip);
        }
    };
    // A selected child is also subject to its ancestors' clips and masks.
    for (auto obj : objects) {
        for (auto p = obj->parent; p; p = p->parent) effects(p);
    }
    while (!pending.empty()) {
        auto obj = pending.back();
        pending.pop_back();
        if (!visited.insert(obj).second) continue;
        effects(obj);
        if (follow_paint) {
            // Follow the resolved paint, including inherited styles. The
            // ordinary dependency walk below will keep each use's target.
            if (auto item = cast<SPItem>(obj); item && item->style) {
                auto style = item->style;
                for (auto server : {style->getFillPaintServer(), style->getStrokePaintServer()}) {
                    if (auto pattern = cast<SPPattern>(server)) pending.push_back(pattern);
                }
            }
            // Like rootPattern(), stop at the first pattern with content.
            // Take one hop per visit so shared definitions are walked once.
            if (auto pattern = cast<SPPattern>(obj); pattern && !pattern->firstChild()) {
                if (auto next = pattern->ref.getObject()) pending.push_back(next);
            }
            if (auto shape = cast<SPShape>(obj)) {
                for (auto marker : shape->_marker) {
                    if (marker) pending.push_back(marker);
                }
            }
        }
        for (auto linked : obj->getLinked(SPObject::LinkedObjectNature::DEPENDENCY)) {
            if (linked && targets.insert(linked).second) {
                keep.push_back(linked);
                pending.push_back(linked);
            }
        }
        if (!is<SPUse>(obj)) {
            for (auto &child : obj->children) {
                if (is<SPItem>(&child)) pending.push_back(&child);
            }
        }
    }
    return keep;
}

// Giving a copied definition fresh IDs can invalidate stylesheet
// selectors. Preserve just the winning rules from the original elements.
// Inherited paint must still come from each placement.
static void copy_matched_styles(SPDocument &doc, XML::Node *source, XML::Node *copy)
{
    if (auto obj = doc.getObjectByRepr(source); obj && obj->style) {
        auto const rules = obj->style->write(SPStyleSrc::STYLE_SHEET);
        if (!rules.empty()) {
            auto const style = source->attribute("style");
            copy->setAttribute("style", style ? Glib::ustring(style) + ";" + rules : rules);
        }
    }
    auto node = copy->firstChild();
    for (auto child = source->firstChild(); child && node; child = child->next(), node = node->next()) {
        copy_matched_styles(doc, child, node);
    }
}

// cropToObjects preserves what the selection refers to. A dependency in
// the drawing must still resolve, without painting a second placement.
static void keep_selection_paint(SPDocument &doc, std::vector<SPObject *> const &selected)
{
    auto root = doc.getRoot();
    std::vector<SPObject *> extra;
    root->getObjectsExcept(extra, selected);
    if (extra.empty()) return;

    // A selected child can share its parent group with a clone of the
    // entire group. Removing a sibling from the original would also cut
    // it out of that clone. Keep one complete definition per such group.
    std::set<SPObject *> partial;
    for (auto obj : extra) {
        for (auto p = obj->parent; p && p != root; p = p->parent) {
            if (!partial.insert(p).second) break;
        }
    }
    if (!partial.empty()) {
        std::map<SPObject *, std::string> complete;
        for (auto obj : doc.getObjectsByElement("use")) {
            auto use = cast<SPUse>(obj);
            auto source = use ? use->get_original() : nullptr;
            if (!partial.contains(source) || complete.contains(source)) continue;
            auto copy = source->getRepr()->duplicate(doc.getReprDoc());
            copy_matched_styles(doc, source->getRepr(), copy);
            doc.getDefs()->getRepr()->appendChild(copy);
            GC::release(copy);
            auto const id = copy->attribute("id");
            if (!id || doc.getObjectById(id) != doc.getObjectByRepr(copy) || !doc.getObjectById(id)) {
                throw std::runtime_error(_("A clone's full source could not be included in the export."));
            }
            complete.emplace(source, std::string("#") + id);
        }
        // Resolve references in the new definitions as well. A copied
        // group can contain a use of another partially selected group
        // which occurs later in the document.
        if (!complete.empty()) {
            for (auto obj : doc.getObjectsByElement("use")) {
                auto use = cast<SPUse>(obj);
                auto source = complete.find(use ? use->get_original() : nullptr);
                if (source != complete.end()) setHrefAttribute(*obj->getRepr(), source->second);
            }
        }
    }

    // Keep IDs and transforms in their original parent. Hiding the
    // source itself with display:none would hide all its uses as well.
    for (auto obj : extra) {
        auto repr = obj->getRepr();
        auto parent = repr->parent();
        auto defs = doc.getReprDoc()->createElement("svg:defs");
        parent->addChild(defs, repr->prev());
        GC::anchor(repr);
        parent->removeChild(repr);
        defs->appendChild(repr);
        GC::release(repr);
        GC::release(defs);
    }
    doc.ensureUpToDate();
}

void prepare_vector(SPDocument *copy_doc, std::vector<std::string> const &selected_ids,
                    std::vector<SPPage const *> const &pages, [[maybe_unused]] Extension::Output const *page_output)
{
    copy_doc->ensureUpToDate();

#ifdef WITH_CAPYPDF
    namespace Bleed = Extension::Internal::PdfBuilder::PageBleed;
    auto const choice = page_output ? Bleed::read(*page_output) : Bleed::Choice{};
#endif
    std::vector<SPObject *> objects;
    std::set<SPItem *> seen;
    std::set<std::string> page_ids;
    std::vector<Geom::Rect> areas;
    for (auto page : pages) {
        if (auto id = page->getId()) page_ids.emplace(id);
#ifdef WITH_CAPYPDF
        areas.push_back(Bleed::bounds(*page, choice));
#else
        areas.push_back(page->getDocumentBleed());
#endif
        if (selected_ids.empty()) {
            // Same query as getOverlappingItems(true, true), with the
            // output bleed in document coordinates, after fitting the copy.
            for (auto hit : copy_doc->getItemsPartiallyInBox(0, areas.back(), true, true)) {
                if (seen.insert(hit).second) objects.push_back(hit);
            }
        }
    }

    // The page query descends into layers. A selected layer's own ID need
    // not be among its hits. Check its bounds directly in document space.
    for (auto const &id : selected_ids) {
        auto *obj = cast<SPItem>(copy_doc->getObjectById(id));
        if (!obj) throw std::runtime_error(_("An export object is no longer available."));
        auto const box = obj->documentVisualBounds();
        if (areas.empty() || (box && std::any_of(areas.begin(), areas.end(), [&](auto const &area) {
                return area.intersects(*box);
            }))) objects.push_back(obj);
    }

    auto crop = [&](bool follow_paint) {
        auto keep = crop_dependencies(objects, follow_paint);
        bool const extra = keep.size() > objects.size();
        copy_doc->getRoot()->cropToObjects(std::move(keep));
        if (!selected_ids.empty() || (follow_paint && extra)) keep_selection_paint(*copy_doc, objects);
    };
    // A pattern or marker on a sheet can clone a shape on an omitted
    // artboard. Move those sources into definitions before page removal
    // fits the viewport and translates the top-level drawing.
    auto const id = page_output ? page_output->get_id() : nullptr;
    std::string_view const writer = id ? id : "";
    bool const page_paint = selected_ids.empty() && !pages.empty() &&
                            (writer == SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE || writer == SP_MODULE_KEY_OUTPUT_SVG ||
                             writer == "org.inkscape.output.pdf.capypdf");
    if (page_paint && !objects.empty()) crop(true);

    // Delete any pages not specified, delete all pages if none specified
    auto &pm = copy_doc->getPageManager();

    // Make weak pointers to pages, since deletePage() can delete more than just the requested page.
    std::vector<SPWeakPtr<SPPage>> copy_pages;
    copy_pages.reserve(pm.getPageCount());
    for (auto *page : pm.getPages()) {
        copy_pages.emplace_back(page);
    }

    for (auto &page : copy_pages) {
        if (page) {
            auto _id = page->getId();
            if (_id && page_ids.find(_id) == page_ids.end()) {
                pm.deletePage(page.get(), false);
            }
        }
    }

    if (!objects.empty()) {
        if (!page_paint) crop(!selected_ids.empty());
        if (pages.empty()) {
            Inkscape::ObjectSet object_set(copy_doc);
            for (auto obj : objects) object_set.add(obj, true);
            object_set.fitCanvas(false, true);
        }
    } else if (!pages.empty()) {
        // cropToObjects({}) is a no-op. Keep an empty page empty.
        std::vector<SPObject *> outside;
        copy_doc->getRoot()->getObjectsExcept(outside, {});
        for (auto obj : outside) obj->deleteObject(false, false);
    }

    // Remove all unused definitions
    copy_doc->vacuumDocument();
}

void normalize_page_origin(SPDocument &copy)
{
    // SVG views use root user coordinates. SPPage scales them into
    // pixels, but item bounds and PDF artwork also apply the viewBox
    // translation. Align their origins before pruning or printing pages.
    // A bare SVG instead uses its viewBox to frame its one viewport.
    if (!copy.getPageManager().hasPages()) return;
    auto const box = copy.getViewBox();
    if (box.left() || box.top()) {
        copy.setViewBox(Geom::Rect::from_xywh(0, 0, box.width(), box.height()));
        copy.ensureUpToDate();
    }
}

std::vector<SPPage const *> export_pages(SPDocument &copy, Item const &item)
{
    // A fresh copy has not resolved the viewBox transform yet. Fitting it
    // now would translate CSS pixels as if they were SVG user units.
    copy.ensureUpToDate();
    if (!item.pages.empty()) normalize_page_origin(copy);
    std::vector<SPPage const *> pages;
    for (auto const &id : item.pages) {
        auto *p = cast<SPPage>(copy.getObjectById(id));
        if (!p) throw std::runtime_error(_("An export page is no longer available."));
        pages.push_back(p);
    }
    if (pages.size() == 1 && pages.front()->getDocumentRect() != *copy.preferredBounds()) {
        // Also cover a single explicit view which is not the viewport.
        copy.fitToRect(pages.front()->getDocumentRect(), false);
    } else if (pages.empty()) {
        auto &pm = copy.getPageManager();
        SPPage::discardForExport(copy);
        copy.fitToRect(item.area, false);
        pm.enablePages();
        pages.push_back(pm.getFirstPage());
    }
    return pages;
}

static std::unique_ptr<SPDocument> vector_copy(SPDocument &source, Item const &item, Extension::Output const *page_output)
{
    auto copy = source.copy();
    auto pages = export_pages(*copy, item);
    prepare_vector(copy.get(), item.objects, pages, page_output);
    return copy;
}

std::unique_ptr<SPDocument> vector_copy(SPDocument &source, Item const &item)
{
    return vector_copy(source, item, nullptr);
}

namespace {
struct Progress {
    std::function<bool(float)> const &callback;
    bool cancelled = false;

    static unsigned update(float fraction, void *data)
    {
        auto &p = *static_cast<Progress *>(data);
        if (p.callback && !p.callback(fraction)) p.cancelled = true;
        return !p.cancelled;
    }
};

void render_raster(SPDocument &source, PlannedFile const &output, Extension::Output &ext,
                   Colors::Color const &background, std::string const &path, Progress &progress)
{
    auto const &item = output.file.item;
    auto const &size = *output.pixels;
    source.ensureUpToDate();
    std::vector<SPItem const *> selected;
    for (auto const &id : item.objects) {
        auto obj = cast<SPItem>(source.getObjectById(id));
        if (!obj) throw std::runtime_error(_("An export object is no longer available."));
        selected.push_back(obj);
    }
    std::string png;
    g_close(Glib::file_open_tmp(png, "ink_ext_"), nullptr);
    auto cleanup = scope_exit([&] { g_unlink(png.c_str()); });
    auto phys = ext.get_param_float("png_phys", size.dpi);
    if (phys < .01) phys = size.dpi;
    auto depth = ext.get_param_int("png_bitdepth", 99);
    auto area = item.area;
    if (!item.pages.empty()) {
        area *= Geom::Translate(-(source.getViewBox().min() * source.getDocumentScale()));
    }
    auto status = sp_export_png_file(&source, Glib::filename_to_utf8(png).c_str(), area,
        size.width, size.height, phys, phys, background, Progress::update, &progress, true,
        selected, ext.get_param_bool("png_interlacing", false), (depth & 0xf0) >> 4, 1 << (depth & 15),
        ext.get_param_int("png_compression", 1), ext.get_param_int("png_antialias", 2));
    if (progress.cancelled || status == EXPORT_ABORTED) throw Extension::Output::save_cancelled();
    if (status != EXPORT_OK) throw std::runtime_error(_("The raster image could not be rendered."));
    ext.export_raster(&source, png, path.c_str(), false);
}
} // namespace

Result write_file(SPDocument &source, PlannedFile const &output, Extension::Output &ext,
                  Colors::Color const &background, Extension::MissingLinkAction links,
                  bool replace, std::function<bool(float)> const &progress, std::string const &source_path)
{
    using Output = Extension::Output;
    auto const &file = output.file;
    if (links == Extension::MissingLinkAction::Cancel || (!replace && (file.conflict || output.latex_conflict.value_or(false))) ||
        (progress && !progress(0))) return {Outcome::Cancelled, {}, {}};
    ext.export_report = {};
    auto fail = [&](std::string reason) {
        ext.export_report.written = false;
        return Result{Outcome::Failed, std::move(reason), ext.export_report};
    };
    // Even an approved replacement must leave the open document's file alone.
    auto keep_open_document = [&] {
        std::string path = source_path;
        if (auto own = source.getDocumentFilename(); path.empty() && own) path = own;
        if (path.empty()) return;
        auto const name = open_document_name(output, IO::FileIdentity(path));
        if (name.empty()) return;
        throw std::runtime_error(Glib::ustring::compose(
            _("%1 is the open document. Choose another name or folder."), Glib::path_get_basename(name)).raw());
    };
    try {
        keep_open_document();
        bool const latex = ext.get_id() && latex_writer(ext.get_id()) && ext.get_param_optiongroup_is("textToPath", "LaTeX");
        if (!ext.get_extension() || output.extension != ext.get_extension() || ext.is_raster() != bool(output.pixels) ||
            latex != output.latex_conflict.has_value())
            throw std::runtime_error(_("The output format changed. Review the file list."));
        if (latex && (output.pages != 1 || file.item.pages.size() > 1 || output.pixels))
            throw std::runtime_error(_("Export one page per LaTeX file."));
        auto path = Glib::filename_from_utf8(file.filename);
        bool overwrite = file.conflict && replace;
        std::optional<LatexPair> pair;
        std::string stage;
        if (latex) {
            pair.emplace(path, file.conflict, *output.latex_conflict);
            stage = pair->graphic();
        } else {
            if (g_file_test(path.c_str(), G_FILE_TEST_IS_DIR))
                throw std::runtime_error(_("The output name belongs to a folder."));
            if (!overwrite && g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
                throw std::runtime_error(_("A new file appeared. Review replacements before exporting."));
            // Stay beside the target for relative links.
            auto uuid = g_uuid_string_random();
            stage = Glib::build_filename(Glib::path_get_dirname(path), std::string(".proof-") + uuid + output.extension);
            g_free(uuid);
        }
        auto cleanup = scope_exit([&] { if (!pair) g_unlink(stage.c_str()); });
        if (output.pixels) {
            Progress p{progress};
            render_raster(source, output, ext, background, stage, p);
        } else {
            auto copy = vector_copy(source, file.item, output.area_only ? nullptr : &ext);
#ifdef WITH_CAPYPDF
            Extension::Internal::PdfOutput::AreaExport area(ext, output.area_only);
#endif
            ext.save(copy.get(), stage.c_str(), false, links);
        }
        // Some extensions only log a failed copy. Require new, nonempty files.
        if (pair) {
            if (ext.export_report.has_errors()) throw Output::save_failed();
            pair->check_output();
        } else {
            GStatBuf info;
            if (g_stat(stage.c_str(), &info) != 0 || info.st_size <= 0)
                throw std::runtime_error(_("The output format did not produce a file."));
        }
        if (progress && !progress(1)) throw Output::save_cancelled();
        keep_open_document(); // The document can be saved under this name meanwhile.
        if (pair) {
            pair->publish(file.filename, ext.export_report);
        } else {
            auto destination = Gio::File::create_for_path(path);
            auto flags = overwrite ? Gio::File::CopyFlags::OVERWRITE : Gio::File::CopyFlags::NONE;
            if (!Gio::File::create_for_path(stage)->move(destination, flags)) throw Output::save_failed();
        }
        ext.export_report.written = true;
        return {Outcome::Written, {}, ext.export_report};
    } catch (Output::save_cancelled const &) {
        ext.export_report.written = false;
        return {Outcome::Cancelled, {}, {}};
    } catch (Output::file_read_only const &) {
        return fail(_("The file is read-only."));
    } catch (Output::save_failed const &) {
        return fail(_("The output format could not save this file."));
    } catch (std::exception const &e) {
        return fail(e.what());
    } catch (...) {
        return fail(_("Unexpected export error."));
    }
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

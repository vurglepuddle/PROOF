// SPDX-License-Identifier: GPL-2.0-or-later
#include "window.h"

#include "desktop.h"
#include "document.h"
#include "document-undo.h"
#include "extension/output.h"
#include "object/sp-image.h"
#include "object/sp-namedview.h"
#include "object/sp-root.h"
#include "preferences.h"
#include "ui/dialog/link-missing.h"
#include "util/scope_exit.h"

#include <algorithm>
#include <glibmm/convert.h>
#include <glibmm/main.h>
#include <gtkmm/recentmanager.h>

namespace Inkscape::UI::Dialog::ExportPlanning {

// Always ask the open document. Its snapshot can lack a filename, or keep the
// old one after a Save As.
static std::string source_path(SPDocument const &doc)
{
    auto const path = doc.getDocumentFilename();
    return path ? path : "";
}

uint32_t ExportWindow::background() const
{
    switch (_colour.get_active_row_number()) {
        case 1: return 0xffffffff;
        case 2: return 0x000000ff;
        case 3: return _picker.get_current_color().toRGBA();
        default: return 0xffffff00;
    }
}

std::string ExportWindow::idle_status() const
{
    switch (_plan.state) {
        case ExportPlanning::State::NothingTicked:
            if (_mode == Mode::Pages) return _("Tick at least one artboard.");
            if (_mode == Mode::Layers) return _("Tick at least one layer.");
            return _("Tick at least one item.");
        case ExportPlanning::State::NoSelection:
            return _selected.empty() ? _("Select objects in the document.") : _("Tick at least one object.");
        case ExportPlanning::State::NoFormats: return _("Add a format.");
        case ExportPlanning::State::MissingFolder: return _("Choose an existing folder or create one.");
        case ExportPlanning::State::InvalidName: return _("Remove invalid filename characters from the suffix.");
        case ExportPlanning::State::InvalidSize: return _("Check the exact size. Enter a positive pixel count or DPI.");
        case ExportPlanning::State::OpenDocument:
            return Glib::ustring::compose(_("%1 is the open document. Choose another name or folder."),
                                          Glib::path_get_basename(_plan.open_document)).raw();
        case ExportPlanning::State::Ready: break;
    }
    for (auto const &file : _plan.outputs) {
        if (file.file.conflict || file.latex_conflict.value_or(false)) {
            auto const path = file.file.conflict ? file.file.filename : file.latex_name();
            return Glib::ustring::compose(ngettext("Replace %1? You will be asked first.",
                "%2 replacements including %1. You will be asked first.", _plan.replacements),
                Glib::path_get_basename(path), _plan.replacements).raw();
        }
    }
    return _("Ready.");
}

void ExportWindow::update_plan()
{
    if (_updating || !_doc || _busy || _closed) return;
    set_pdf_action();
    bool only = _mode == Mode::Selection ? _only.get_active() : _selected_only.get_active();
    auto input = _tiles.input(_each.get_active(), only, _selected);
    std::vector<Row> rows;
    for (auto const &recipe : _formats.recipes()) rows.push_back(recipe.planned_row());
    _sizes.set_text(Glib::ustring::compose(_("Sizes and formats (%1)"), rows.size()));
    _plan = plan_files(input, rows, one_x_dpi(*_doc), directory(), _name.get_text(), source_path(*_doc));
    _count.set_text(Glib::ustring::compose(_("%1 of %2 ticked"), _tiles.count(), _tiles.tiles().size()));
    _formats.describe(_plan, _mode);
    _files.refresh(_plan);
    auto missing = _plan.state == ExportPlanning::State::MissingFolder;
    _create.set_sensitive(missing && !_folder.get_text().empty());
    _create.set_opacity(missing ? 1 : 0);
    _export.set_sensitive(_plan.state == ExportPlanning::State::Ready);
    auto n = _plan.file_count();
    _export.set_label(Glib::ustring::compose(ngettext("Export %1 file", "Export %1 files", n), n));
    _show_details.set_visible(false);
    _retry.set_visible(false);
    _open.set_visible(false);
    _after.set_visible(true);
    status(idle_status());
}

void ExportWindow::start(bool retry)
{
    if (!_doc || _busy || _closed) return;
    // Clear the previous result even if the user cancels a prompt.
    set_pdf_action();
    auto keep = shared_from_this();
    // An edit can still be pending on a busy window when Retry is
    // clicked or when a nested Replace dialog gives control back.
    auto current = [this] {
        _doc->ensureUpToDate();
        if (!_doc || _closed) return false;
        if (!_snapshot_stale && _snapshot) return true;
        _snapshot.reset();
        _refresh.disconnect();
        refresh_art();
        status(_("The document changed. Export again."));
        return false;
    };
    if (retry) {
        if (!_run || !_snapshot || !current()) return;
        _run->retry();
    } else {
        _links = Extension::MissingLinkAction::RequirePresent;
        if (!sp_images_missing(_doc).empty()) {
            _links = resolveMissingLinksForSave(_desktop, _doc, true);
            if (!_doc || _closed || _links == Extension::MissingLinkAction::Cancel) return;
        }
        // Relinks and discards must land on the working document first.
        _refresh.disconnect();
        refresh_art();
        if (_plan.state != ExportPlanning::State::Ready) return;
        _frozen = _formats.recipes();
        _back = background();
        _destination = directory();
        _art_changed = false;
        _run = std::make_unique<ExportRun>(_plan);
        _snapshot = _doc->copy();
        _snapshot_stale = false;
        _snapshot->ensureUpToDate();
    }

    if (_run->plan.replacements) {
        std::string text;
        unsigned shown = 0;
        auto show = [&](std::string const &path) {
            if (++shown <= 8) text += Glib::path_get_basename(path) + "\n";
        };
        for (auto i : _run->pending) {
            auto const &output = _run->plan.outputs[i];
            if (output.file.conflict) show(output.file.filename);
            if (output.latex_conflict.value_or(false)) show(output.latex_name());
        }
        if (shown > 8) text += Glib::ustring::compose(_("and %1 more"), shown - 8).raw() + "\n";
        text += _("Cancel exports nothing.");
        if (!confirm(_("Replace existing files?"), text, _("Replace")) || !_doc || _closed) return;
        if (!current()) return;
    }

    _busy = true;
    // Let a focused editor finish its input method session before disabling it.
    _export.grab_focus();
    _halves.set_sensitive(false);
    _progress.set_fraction(0);
    _progress.set_visible(true);
    _retry.set_visible(false);
    _show_details.set_visible(false);
    _open.set_visible(false);
    _after.set_visible(false);
    _export.set_label(_("Cancel"));
    _advance = Glib::signal_idle().connect(sigc::mem_fun(*this, &ExportWindow::advance));
}

bool ExportWindow::advance()
{
    auto keep = shared_from_this();
    // Extensions hold mutable settings and a report. A nested main loop can
    // dispatch a second document's idle while the first is inside a writer.
    static bool writing = false;
    if (_confirming || writing) return true;
    if (!_doc || _closed) return false;
    if (!_run->active()) {
        finish();
        return false;
    }
    auto index = _run->pending[_run->position];
    auto const &output = _run->plan.outputs[index];
    auto const &recipe = _frozen[output.file.format];
    std::string text_mode;
    auto source = source_path(*_doc);
    status(Glib::ustring::compose(_("Writing %1 of %2 · %3"), _run->position + 1, _run->pending.size(),
                                   Glib::path_get_basename(output.file.filename)).raw());
    auto write = [&](PlannedFile const &file, ExportRun::Progress const &poll) -> Result {
        auto ext = lookup(recipe.id);
        if (!ext) return {Outcome::Failed, _("The format is no longer available."), {}};
        auto original = read_options(*ext);
        auto restore = scope_exit([&] { apply_options(*ext, original); });
        apply_options(*ext, recipe.options);
        if (recipe.id == "org.inkscape.output.pdf.capypdf") {
            if (auto mode = ext->get_param_optiongroup("textToPath", nullptr)) text_mode = mode;
        }
        return write_file(*_snapshot, file, *ext, Colors::Color(_back), _links, true, poll, source);
    };
    writing = true;
    auto release = scope_exit([] { writing = false; });
    _run->next(write, [&](float value) {
        _progress.set_fraction((_run->position + double(value)) / _run->pending.size());
        // Pump one event at a time. A close here cancels publication.
        Glib::MainContext::get_default()->iteration(false);
        if (_closed || !_doc) return false;
        source = source_path(*_doc); // That event can have been a Save As.
        return true;
    });
    if (_closed || !_doc) return false;
    if (_run->active()) return true;
    finish(_run->viewable_pdf(recipe.id, text_mode));
    return false;
}

void ExportWindow::cancel()
{
    auto keep = shared_from_this();
    if (_confirming) return;
    _confirming = true;
    auto reset = scope_exit([this] { _confirming = false; });
    if (_busy && confirm(_("Stop exporting?"), _("Files already written will be kept."), _("Stop export"))) {
        _run->cancel();
    }
}

void ExportWindow::commit_hints()
{
    bool written = false;
    auto record = [](SPObject *target, PlannedFile const &out) {
        if (!target) return;
        target->setExportFilename(out.file.filename);
        if (out.pixels) target->setExportDpi(Geom::Point(out.pixels->dpi, out.pixels->dpi));
    };
    for (auto i : _run->pending) {
        if (_run->results[i].outcome != Outcome::Written) continue;
        auto const &out = _run->plan.outputs[i];
        written = true;
        auto const &id = out.file.item.hint_id;
        if (!id.empty()) record(_doc->getObjectById(id), out);
        // Detached desktops do not own a user-facing recent-files list.
        if (_desktop && _desktop->getDesktopWidget()) {
            if (auto recent = Gtk::RecentManager::get_default()) {
                recent->add_item(Glib::filename_to_uri(Glib::filename_from_utf8(out.file.filename)));
            }
        }
    }
    if (!written) return;
    auto root = _doc->getRoot();
    // After Retry only the files that had failed are pending. The drawing still keeps the first
    // file of the whole run, as its size goes with the batch name below. Taking the size of a
    // retried "panel@2x.png" would offer "panel.png" at 2x next time, over the 1x file.
    auto const first = std::ranges::find(_run->results, Outcome::Written, &Result::outcome);
    record(root, _run->plan.outputs[first - _run->results.begin()]);
    if (_background_edited) {
        if (auto view = _doc->getNamedView()) {
            view->setAttribute("inkscape:export-bgcolor", Colors::Color(_back).toString());
        }
    }
    root->setAttribute("inkscape:export-batch-path", _destination);
    root->setAttribute("inkscape:export-batch-name", _name.get_text());
    DocumentUndo::done(_doc, RC_("Undo", "Set Export Options"), "export");
    _doc->ensureUpToDate();
}

void ExportWindow::finish(std::string pdf)
{
    if (!_doc || _closed) return;
    // Writing the last file can let one more edit through. Have it reported
    // while _busy is set. Below, it would pass for a change made by the hints.
    _doc->ensureUpToDate();
    if (!_doc || _closed) return;
    if (_preferences && !_art_changed) {
        _updating = true;
        commit_hints();
        _updating = false;
    }
    _busy = false;
    if (_art_changed) refresh_art();
    _halves.set_sensitive(true);
    _progress.set_visible(false);
    auto const n = _run->plan.file_count();
    _export.set_label(Glib::ustring::compose(ngettext("Export %1 file", "Export %1 files", n), n));
    std::size_t written = 0, failed = 0, cancelled = 0;
    _details.clear();
    for (std::size_t i = 0; i < _run->results.size(); ++i) {
        auto const &r = _run->results[i];
        auto const &out = _run->plan.outputs[i];
        switch (r.outcome) {
            case Outcome::Written: written += out.file_count(); break;
            case Outcome::Failed: failed += out.file_count(); break;
            case Outcome::Cancelled: cancelled += out.file_count(); break;
        }
        if (r.reason.empty() && r.report.findings.empty()) continue;
        _details += out.file.filename + "\n";
        if (out.latex_conflict) _details += out.latex_name() + "\n";
        _details += r.reason + r.report.details(true) + "\n\n";
    }
    auto message = Glib::ustring::compose(ngettext("%1 file exported", "%1 files exported", written), written);
    if (failed) message = Glib::ustring::compose(_("%1 exported, %2 failed"), written, failed);
    if (cancelled) message += Glib::ustring::compose(_(" · %1 cancelled"), cancelled);
    if (!_details.empty()) message += _(" · See details");
    _show_details.set_visible(!_details.empty());
    if (_preferences && written) Preferences::get()->setString("/dialogs/export-window/last-folder", _destination);
    // Only Export takes a new snapshot. A retry would bring back old artwork.
    _retry.set_visible(failed != 0 && !_snapshot_stale);
    _open.set_visible(written > 0);
    if (!_art_changed) set_pdf_action(std::move(pdf));
    _after.set_visible(false);
    _files.refresh(_run->plan, &_run->results);
    if (failed && _snapshot_stale) message += _(" · Document changed during export. Export again.");
    else if (_art_changed) message += _(" · Document changed during export");
    status(message.raw());
    if (written == n && _after.get_active() && _preferences) open_folder();
    if (!failed || _snapshot_stale) _snapshot.reset();
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

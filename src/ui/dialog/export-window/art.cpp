// SPDX-License-Identifier: GPL-2.0-or-later
#include "window.h"

#include <algorithm>
#include <cmath>
#include <glibmm/convert.h>
#include <glibmm/main.h>
#include <unordered_set>
#include "desktop.h"
#include "display/drawing.h"
#include "display/drawing-context.h"
#include "display/drawing-item.h"
#include "document.h"
#include "layer-manager.h"
#include "object/sp-defs.h"
#include "object/sp-image.h"
#include "object/sp-namedview.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "page-manager.h"
#include "preferences.h"
#include "selection.h"
#include "util/scope_exit.h"
#include "util/units.h"

namespace Inkscape::UI::Dialog::ExportPlanning {

namespace {
// New documents have no persistent path. Their serial stays unique for
// this process, even if the allocator reuses a closed document's address.
std::map<unsigned long, std::string> session_folders;
constexpr auto rows_key = "/dialogs/export-window/rows";
// Two documents can have Export open at once. Even explicitly choosing
// the same row in a newer window supersedes a pending reset in an older one.
uint64_t rows_revision = 0;

double export_dpi(SPDocument &doc, SPObject *target, bool preferences)
{
    // The size hint and filename are independent SVG attributes. A switch to
    // an unhinted selection must forget the previous object's resolution.
    for (auto object : {target, static_cast<SPObject *>(doc.getRoot())}) {
        if (!object) continue;
        auto dpi = object->getExportDpi();
        for (double value : {dpi.x(), dpi.y()}) {
            if (std::isfinite(value) && value > 0) return value;
        }
    }
    if (preferences) {
        double value = Preferences::get()->getDouble("/dialogs/export/defaultxdpi/value", 0);
        if (std::isfinite(value) && value > 0 && value <= 6000) return value;
    }
    return one_x_dpi(doc);
}

Candidate candidate(SPItem *item)
{
    auto const *id = item->getId();
    auto const *label = item->label();
    auto box = item->documentVisualBounds();
    return {id ? id : "", label && *label ? label : id ? id : _("Object"), box ? *box : Geom::Rect(), {}};
}

Geom::Rect viewport(SPDocument &doc, Geom::Rect area)
{
    return area * Geom::Translate(-(doc.getViewBox().min() * doc.getDocumentScale()));
}

std::string folder_key(SPDocument *doc)
{
    if (auto path = doc->getDocumentFilename(); path && *path) {
        auto key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1);
        std::string result = std::string("/dialogs/export-window/folders/d") + key;
        g_free(key);
        return result;
    }
    return {};
}
}

void ExportWindow::restore()
{
    auto prefs = Preferences::get();
    _doc->ensureUpToDate();
    auto bounds = *_doc->preferredBounds();
    _coords[2].set_value(bounds.width());
    _coords[3].set_value(bounds.height());
    _after.set_active(_preferences && prefs->getBool("/dialogs/export-window/open", false));
    _row_revision = rows_revision;
    if (_preferences) _saved_rows = prefs->getString(rows_key);
    auto recipes = decode_rows(_saved_rows);
    _remembered_rows = std::any_of(recipes.begin(), recipes.end(), [](auto const &r) { return lookup(r.id); });
    _formats.reset(std::move(recipes));
    _formats.defaults_action(false, _remembered_rows);
    // The previous Export panel stored the background on the named view.
    if (auto view = _doc->getNamedView()) {
        if (auto color = Colors::Color::parse(view->getAttribute("inkscape:export-bgcolor"))) {
            auto rgba = color->toRGBA();
            _picker.setColor(*color);
            _colour.set_active(!(rgba & 0xff) ? 0 : rgba == 0xffffffff ? 1 : rgba == 0x000000ff ? 2 : 3);
        }
    }
    _mode = _doc->getPageManager().hasPages() ? Mode::Pages : Mode::Document;
    hints(_doc->getRoot());
    if (_preferences) {
        auto key = folder_key(_doc);
        if (auto it = session_folders.find(_doc->serial()); it != session_folders.end()) {
            _folder.set_text(it->second);
        } else if (!key.empty()) {
            _folder.set_text(prefs->getString(key, _folder.get_text()));
        } else {
            auto last = prefs->getString("/dialogs/export-window/last-folder");
            auto documents = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
            if (last.empty() || !g_file_test(Glib::filename_from_utf8(last).c_str(), G_FILE_TEST_IS_DIR)) {
                last = Glib::filename_to_utf8(documents ? documents : g_get_home_dir());
            }
            _folder.set_text(last);
        }
    }
}

void ExportWindow::remember()
{
    save_position(*this);
    auto prefs = Preferences::get();
    // A document hint is not a user choice for every drawing opened later.
    if (!_restore_rows.empty()) {
        if (!_saved_rows.empty() && _row_revision == rows_revision && prefs->getString(rows_key) == _saved_rows) {
            prefs->remove(rows_key);
            ++rows_revision;
        }
    } else if (_rows_edited) {
        prefs->setString(rows_key, encode_rows(_formats.recipes()));
        ++rows_revision;
    }
    prefs->setBool("/dialogs/export-window/open", _after.get_active());
    if (_doc) {
        // Merely visiting an object's destination must not replace the
        // remembered drawing folder.
        auto folder = _target_hint && !_folder_edited ? _target_hint->previous_folder : _folder.get_text();
        auto key = folder_key(_doc);
        if (!key.empty()) {
            session_folders.erase(_doc->serial());
            prefs->setString(key, folder);
        } else {
            session_folders[_doc->serial()] = folder;
        }
    }
}

std::string ExportWindow::directory() const
{
    return export_directory(_folder.get_text(), _doc ? _doc->getDocumentBase() : nullptr);
}

void ExportWindow::hints(SPObject *target)
{
    if (_name_edited && _folder_edited) return;
    auto root = _doc->getRoot();
    auto path = target ? target->getExportFilename() : Glib::ustring{};
    if (target != root) {
        // A target's filename is temporary. Return to the resolved drawing
        // defaults (including a remembered folder) when its hint goes away.
        if (path.empty()) {
            if (_target_hint) {
                if (!_name_edited) _name.set_text(_target_hint->previous_name);
                if (!_folder_edited) _folder.set_text(_target_hint->previous_folder);
                _target_hint.reset();
            }
            return;
        }
        if (_target_hint && _target_hint->path == path) return;
        if (!_target_hint) _target_hint = TargetHint{path, _name.get_text(), _folder.get_text()};
        else _target_hint->path = path;
    }
    if (path.empty() && _doc->getDocumentFilename()) path = Glib::filename_to_utf8(_doc->getDocumentFilename());
    auto leaf = Glib::path_get_basename(path.empty() ? _("Drawing") : path.raw());
    auto filename = leaf;
    auto pos = filename.rfind('.');
    if (pos != std::string::npos) filename.resize(pos);
    // setExportFilename stores nearby outputs relative to the document.
    auto dir = path.empty() ? "." : Glib::path_get_dirname(path.raw());
    auto folder = export_directory(dir, _doc->getDocumentBase());
    auto batch_path = root->getAttribute("inkscape:export-batch-path");
    auto batch_name = root->getAttribute("inkscape:export-batch-name");
    bool const use_folder = target == root || !folder_key(_doc).empty();
    std::vector<Format> formats;
    for (auto const &recipe : _formats.recipes()) formats.push_back(recipe.row.format);
    if (target == root) {
        if (batch_path) folder = batch_path;
        if (batch_name) filename = batch_name;
    } else if (batch_name && *batch_name && batch_path && *batch_path) {
        // A page or object's last output already includes the row suffix.
        // Restore the batch stem only when these rows explain the exact
        // hint. A literal suffix in an unrelated filename belongs to it.
        auto const destination = !use_folder && dir == "." ? directory() : folder;
        if (destination == batch_path && filename != batch_name) {
            auto outputs = files({Item{}}, formats, _mode, destination, batch_name, [](auto const &) { return false; }, true);
            auto hinted = Glib::build_filename(destination, leaf);
            if (std::any_of(outputs.begin(), outputs.end(), [&](auto const &file) { return file.filename == hinted; })) {
                filename = batch_name;
            }
        }
    }
    if (target != root && batch_path && batch_name && filename != batch_name && _tiles.tiles().size() == 1) {
        // Items exported together have their label before the suffix, which
        // the batch name alone cannot explain. Keeping "icons-Arrow@2x" would
        // aim an unsuffixed 1x row at the 2x file. The label is enough here,
        // since a later export can have replaced the saved batch name.
        // Only a single tile has its hint read, so it is the first one.
        auto stem = labelled_stem(leaf, _tiles.tiles().front().item, formats);
        if (!stem.empty()) filename = stem;
    }
    if (!_name_edited) _name.set_text(filename);
    if (use_folder && !_folder_edited) _folder.set_text(folder);
}

void ExportWindow::connect_document()
{
    if (_desktop) {
        _connections.push_back(_desktop->connectDestroy([this](auto) { close_document(); }));
        _connections.push_back(_desktop->connectDocumentReplaced([this](auto, auto) { close_document(); }));
        _connections.push_back(_desktop->getSelection()->connectChanged([this](auto) { schedule_refresh(false); }));
    }
    _connections.push_back(_doc->connectDestroy([this] { close_document(); }));
    _connections.push_back(_doc->connectModified([this](unsigned) { schedule_refresh(); }));
    _connections.push_back(_doc->getRoot()->connectModified([this](SPObject *, unsigned flags) {
        if (!_updating && (flags & SP_OBJECT_MODIFIED_FLAG)) _grid.thumbnails.clear();
    }));
    _connections.push_back(_doc->getPageManager().connectPagesChanged([this](auto) { schedule_refresh(); }));
    _connections.push_back(_doc->getPageManager().connectPageModified([this](auto) { schedule_refresh(); }));
}

void ExportWindow::release_document()
{
    _refresh.disconnect();
    _connections.clear();
    _objects.clear();
    _grid.detach();
    if (_vision && _doc && _doc->getRoot()) _doc->getRoot()->invoke_hide(_vision);
    _vision = 0;
    _drawing.reset();
    _desktop = nullptr;
    _doc = nullptr;
}

void ExportWindow::close_document()
{
    if (!_doc) return;
    auto serial = _doc->serial();
    if (_run) _run->cancel();
    hide();
    session_folders.erase(serial);
    release_document();
}

void ExportWindow::schedule_refresh(bool edited)
{
    if (_closed || _updating || !_doc) return;
    if (edited) _snapshot_stale = true;
    set_pdf_action();
    set_title(Glib::ustring::compose(_("Export — %1"), _doc->getDocumentName() ? _doc->getDocumentName() : _("Untitled")));
    if (_busy) {
        _art_changed = true;
        return;
    }
    if (_refresh.connected()) return;
    _refresh = Glib::signal_idle().connect([this] {
        refresh_art();
        return false;
    });
}

void ExportWindow::observe_art()
{
    // Invalidate both the old location and the new one. A mark can move
    // completely off a board, or change colour without changing its bounds.
    _objects.clear();
    std::map<std::string, Geom::Rect> current;
    auto visit = [&](auto &self, SPObject *parent) -> void {
        for (auto &child : parent->children) {
            auto item = cast<SPItem>(&child);
            if (!item) {
                if (is<SPDefs>(&child)) {
                    _objects.push_back(child.connectModified([this](SPObject *, unsigned) {
                        _grid.thumbnails.clear();
                        schedule_refresh();
                    }));
                }
                continue;
            }
            bool group = is<SPGroup>(item);
            if (group) self(self, item);
            if (!item->getId()) continue;
            std::string id = item->getId();
            if (auto bounds = item->documentVisualBounds()) current[id] = *bounds;
            _objects.push_back(item->connectModified([this, id, group](SPObject *, unsigned flags) {
                if (group && !(flags & (SP_OBJECT_MODIFIED_FLAG | SP_OBJECT_STYLE_MODIFIED_FLAG))) return;
                _dirty.insert(id);
                schedule_refresh();
            }));
        }
    };
    visit(visit, _doc->getRoot());
    auto invalidate = [&](auto const &from, auto const &to) {
        for (auto const &[id, box] : from) {
            auto it = to.find(id);
            if (_dirty.contains(id) || it == to.end() || it->second != box) {
                if (_mode == Mode::Pages && _doc->getPageManager().hasPages()) {
                    auto origin = _doc->getViewBox().min() * _doc->getDocumentScale();
                    _grid.thumbnails.invalidate(box * Geom::Translate(origin));
                } else {
                    _grid.thumbnails.invalidate(box);
                }
            }
        }
    };
    invalidate(_previous, current);
    invalidate(current, _previous);
    _previous = std::move(current);
    _dirty.clear();
}

void ExportWindow::mode(Mode next)
{
    _updating = true;
    _mode = next;
    _choices.at(next)->set_active(true);
    _each.set_visible(next == Mode::Selection);
    _only.set_visible(next == Mode::Selection);
    _custom.set_visible(next == Mode::Custom);
    _grid.thumbnails.clear();
    _updating = false;
    refresh_art();
}

void ExportWindow::update_custom()
{
    if (!_updating && _mode == Mode::Custom) refresh_art();
}

std::vector<Tile> ExportWindow::candidates()
{
    std::vector<Tile> result;
    auto missing = sp_images_missing(_doc);
    auto append = [&](Candidate c, SPItem *item = nullptr) {
        auto box = _mode == Mode::Pages && !c.id.empty() ? viewport(*_doc, c.area) : c.area;
        bool alert = std::any_of(missing.begin(), missing.end(), [&](SPImage *image) {
            if (item) return image == item || item->isAncestorOf(image);
            auto bounds = image->documentVisualBounds();
            return bounds && box.intersects(*bounds);
        });
        result.push_back({std::move(c), true, alert});
    };
    _selected.clear();
    if (_desktop) {
        for (auto item : _desktop->getSelection()->items()) _selected.push_back(candidate(item));
    }
    // A canvas selection can change while this window stays open. Keep the
    // filter row in place so the artboard checkboxes do not move under it.
    bool const selection_filter = _mode != Mode::Selection && _desktop;
    _selected_only.set_visible(selection_filter);
    _options.set_visible(_mode == Mode::Selection || selection_filter);
    switch (_mode) {
        case Mode::Pages:
            for (auto page : _doc->getPageManager().getPages()) {
                append({page->getId(), page->getLabel(), page->getDocumentRect(), {}});
            }
            if (result.empty()) append({"", _("Page 1"), *_doc->preferredBounds(), {}});
            break;
        case Mode::Selection:
            for (auto const &c : _selected) append(c, cast<SPItem>(_doc->getObjectById(c.id)));
            break;
        case Mode::Layers:
            if (_desktop) {
                for (auto layer : _desktop->layerManager().getAllLayers()) {
                    if (!layer->getId() || !layer->documentVisualBounds()) continue;
                    auto c = candidate(layer);
                    for (auto item : _desktop->getSelection()->items()) {
                        if (item->getId() && (layer == item || layer->isAncestorOf(item))) {
                            c.selected_children.emplace_back(item->getId());
                        }
                    }
                    append(std::move(c), layer);
                }
            }
            break;
        case Mode::Custom: {
            auto px = [&](int i) { return Util::Quantity::convert(_coords[i].get_value(), _unit, "px"); };
            append({"", _("Custom"), Geom::Rect::from_xywh(px(0), px(1), px(2), px(3)), {}});
            break;
        }
        case Mode::Document: {
            auto bounds = _doc->getRoot()->documentVisualBounds();
            append({"", _("Drawing"), bounds ? *bounds : *_doc->preferredBounds(), {}});
            break;
        }
    }
    return result;
}

void ExportWindow::apply_hints(bool include_path)
{
    auto const &tiles = _tiles.tiles();
    if (!_restore_rows.empty() || (!_remembered_rows && !_rows_edited)) {
        // A shared size only belongs to a specific target when exactly one
        // tile is ticked. A drawing hint still applies to a batch.
        SPObject *target = nullptr;
        if (_tiles.count() == 1) {
            auto tile = std::find_if(tiles.begin(), tiles.end(), [](auto const &t) { return t.checked; });
            if (!tile->item.id.empty()) target = _doc->getObjectById(tile->item.id);
        }
        _formats.hint(export_dpi(*_doc, target, _preferences), one_x_dpi(*_doc));
    }
    // Ticking a subset must leave the batch name and destination intact.
    if (include_path) {
        hints(tiles.size() == 1 && !tiles.front().item.id.empty() ? _doc->getObjectById(tiles.front().item.id) : nullptr);
    }
}

void ExportWindow::toggle_defaults()
{
    if (!_doc || _closed || _busy || _updating) return;
    _updating = true;
    // Leave a focused row before replacing its controls. Programmatic size
    // changes must not mark the new PNG as a manually chosen recipe.
    _formats.defaults.grab_focus();
    if (_restore_rows.empty()) {
        _restore_rows = _formats.recipes();
        _formats.reset({});
        apply_hints(false);
    } else {
        _formats.reset(std::move(_restore_rows));
        _restore_rows.clear();
    }
    _formats.defaults_action(!_restore_rows.empty(), true);
    _updating = false;
    if (_run && !_after.get_visible()) _snapshot.reset();
    update_plan();
}

void ExportWindow::refresh_art()
{
    if (!_doc || _busy || _closed) return;
    _updating = true;
    _doc->ensureUpToDate();
    observe_art();
    auto tiles = candidates();
    _empty.set_visible(_mode == Mode::Selection && tiles.empty());
    _grid.set_visible(!_empty.get_visible());
    _tiles.replace(_mode, std::move(tiles));
    apply_hints(true);
    _updating = false;
    refresh_pictures();
}

void ExportWindow::refresh_pictures()
{
    if (_updating || _busy || !_doc || _closed) return;
    // Clearing the selection must still leave a way to turn the filter off.
    bool const can_filter = !_selected.empty() || _selected_only.get_active();
    if (_selected_only.get_sensitive() != can_filter) {
        auto hint = can_filter ? "" : _("Select objects in the document.");
        _selected_only.set_sensitive(can_filter);
        _selected_only.set_tooltip_text(hint);
        gtk_accessible_update_property(GTK_ACCESSIBLE(_selected_only.gobj()),
                                       GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, hint, -1);
    }
    auto only = _mode == Mode::Selection ? _only.get_active() : _selected_only.get_active();
    _tiles.filter(only, _selected, _doc->getViewBox().min() * _doc->getDocumentScale());
    _grid.refresh(_tiles, one_x_dpi(*_doc), [this](auto const &tile) { return render(tile); });
    update_plan();
}

Surface ExportWindow::render(Tile const &tile)
{
    if (!_doc || tile.item.area.hasZeroArea()) return {};
    if (!_drawing) {
        _vision = SPItem::display_key_new(1);
        _drawing = std::make_shared<Drawing>();
        auto root = _doc->getRoot()->invoke_show(*_drawing, _vision, SP_ITEM_SHOW_DISPLAY);
        if (!root) {
            _drawing.reset();
            _vision = 0;
            return {};
        }
        _drawing->setRoot(root);
    }
    auto area = tile.item.area;
    if (_mode == Mode::Pages && !tile.item.id.empty()) area = viewport(*_doc, area);
    auto scale = std::min(300. / area.width(), 248. / area.height());
    if (!(scale > 0) || !std::isfinite(scale)) return {};
    auto w = std::max(1, int(std::round(area.width() * scale)));
    auto h = std::max(1, int(std::round(area.height() * scale)));
    auto transform = Geom::Scale(w / area.width(), h / area.height());
    auto box = area * transform;
    try {
        // Keep an alpha surface at the actual crop aspect ratio. The shared
        // preview helper bakes in a checkerboard which cannot be recoloured.
        auto image = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, w, h);
        if (tile.objects && tile.objects->empty()) return image;

        // Visibility skips geometry updates. Update all siblings first, so a
        // second tile at the same scale can reveal a different set of them.
        _drawing->root()->setTransform(transform);
        _drawing->update();

        // Render from the root to preserve ancestor clips, masks and opacity.
        // Hide siblings only in this window's private drawing for this call.
        std::vector<DrawingItem *> hidden;
        auto restore = scope_exit([&] {
            for (auto item : hidden) item->setVisible(true);
        });
        if (tile.objects) {
            std::unordered_set<SPObject *> keep, parents;
            for (auto const &id : *tile.objects) {
                auto item = cast<SPItem>(_doc->getObjectById(id));
                if (!item) continue;
                keep.insert(item);
                for (auto p = item->parent; p && parents.insert(p).second; p = p->parent) {}
            }
            if (keep.empty()) return image;
            for (auto parent : parents) {
                if (keep.contains(parent)) continue;
                for (auto &child : parent->children) {
                    auto item = cast<SPItem>(&child);
                    if (!item || keep.contains(item) || parents.contains(item)) continue;
                    if (auto view = item->get_arenaitem(_vision); view && view->visible()) {
                        hidden.push_back(view);
                        view->setVisible(false);
                    }
                }
            }
        }
        DrawingContext dc(image->cobj(), box.min());
        _drawing->render(dc, box.roundOutwards());
        image->flush();
        return image;
    } catch (std::bad_alloc const &) {
        return {};
    } catch (Cairo::logic_error const &) {
        return {};
    }
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

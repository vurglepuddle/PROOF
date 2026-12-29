// SPDX-License-Identifier: GPL-2.0-or-later
#include "links.h"

#include <algorithm>
#include <utility>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <giomm/file.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/window.h>

#include "choose-file.h"
#include "desktop.h"
#include "document.h"
#include "document-undo.h"
#include "io/link-policy.h"
#include "object/sp-image.h"
#include "object/sp-root.h"
#include "object/sp-use.h"
#include "object/weakptr.h"
#include "preflight-window.h"
#include "selection.h"
#include "ui/icon-names.h"
#include "xml/node.h"

namespace Inkscape::UI::Dialog {
namespace {

std::string filename(std::string const &file)
{
    auto const slash = file.find_last_of("/\\");
    return slash == std::string::npos ? file : file.substr(slash + 1);
}

std::string choose_picture(Gtk::Window *parent, Glib::ustring const &title)
{
    static std::string folder;
    std::vector<Glib::ustring> const types = {"image/png", "image/jpeg", "image/gif", "image/bmp",
                                              "image/tiff", "image/svg+xml"};
    auto file = choose_file_open(title, parent, types, folder, _("Relink"));
    return file ? file->get_path() : std::string{};
}

// A copy made by <use> shares its source's XML. Select the use on the
// canvas and never offer to replace the source through a copy.
SPItem *placement(SPImage *picture)
{
    if (!picture) return nullptr;
    SPObject *node = picture;
    while (node && node->cloned) node = node->parent;
    auto *item = cast<SPItem>(node);
    if (!item || !item->document || (node != picture && !is<SPUse>(node)) || item->isLocked()) return nullptr;
    for (SPObject *p = item; p; p = p->parent) {
        if (p == item->document->getRoot()) return item;
        auto *parent = cast<SPItem>(p);
        if (!parent || parent->isHidden()) return nullptr; // Includes definitions, clips and masks.
    }
    return nullptr;
}

bool pending(SPImage const &picture)
{
    return picture.retainedState() == SPImage::RetainedState::Pending;
}

} // namespace

struct LinksPanel::Entry
{
    SPWeakPtr<SPImage> picture;
    std::string file;
    bool missing;
    bool loading;

    bool matches(SPImage const *p) const
    {
        return picture.get() == p && loading == pending(*p) && missing == p->linkMissing() && file == p->linkedFile();
    }
};

LinksPanel::LinksPanel(PickFile pick)
    : DialogBase("/dialogs/links", "Links")
    , _pick(pick ? std::move(pick) : choose_picture)
    , _missing(_("Missing only"))
    , _go(_("Go to Link"))
    , _relink(_("Relink…"))
{
    set_spacing(6);
    set_margin(8);
    _summary.set_xalign(0);
    _summary.set_wrap(true);
    _summary.add_css_class("heading");
    _scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    _scroll.set_min_content_height(132);
    _scroll.set_vexpand(true);
    _scroll.set_child(_list);
    _list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    _list.set_activate_on_single_click(false);
    _list.set_name("PictureLinks");
    _detail.set_xalign(0);
    _detail.set_selectable(true);
    _detail.set_wrap(true);
    _detail.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    _detail.set_max_width_chars(34);
    _detail.set_lines(4);
    _detail.set_ellipsize(Pango::EllipsizeMode::MIDDLE);
    _actions.set_homogeneous(true);
    _go.set_size_request(-1, 36);
    _go.set_tooltip_text(_("Select this placement on the canvas. You can also double-click the row or press Enter."));
    _relink.set_size_request(-1, 36);
    _relink.set_tooltip_text(_("Replace this picture only. Copies made with Clone follow their original."));
    _actions.append(_go);
    _actions.append(_relink);
    append(_summary);
    append(_missing);
    append(_scroll);
    append(_detail);
    append(_actions);

    _missing.signal_toggled().connect([this] { filter(selected()); });
    _list.signal_row_selected().connect([this](auto) { _unreadable = false; describe(); });
    _list.signal_row_activated().connect([this](auto *row) { _list.select_row(*row); locate(); });
    _go.signal_clicked().connect(sigc::mem_fun(*this, &LinksPanel::locate));
    _relink.signal_clicked().connect(sigc::mem_fun(*this, &LinksPanel::relink));
    describe();
}

LinksPanel::~LinksPanel() = default;

void LinksPanel::documentReplaced()
{
    ++_generation;
    _pending.disconnect();
    _committed.disconnect();
    _modified.disconnect();
    if (auto *doc = getDocument()) {
        _modified = doc->connectModified([this](unsigned) { schedule(); });
        _committed = doc->connectCommit([this] { schedule(); });
    }
    rebuild(sp_images_linked(getDocument()), nullptr);
}

// Coalesce document signals, including Undo, until the loaded images are up to date.
// A normal edit to an unrelated path should leave the list and its scroll position alone.
void LinksPanel::schedule()
{
    if (_pending.connected() || !getShowing()) return;
    _pending = Glib::signal_idle().connect([this] { update(); return false; });
}

void LinksPanel::update()
{
    auto const pictures = sp_images_linked(getDocument());
    if (!std::equal(_entries.begin(), _entries.end(), pictures.begin(), pictures.end(),
                    [](auto const &entry, auto *picture) { return entry.matches(picture); })) {
        // If the canvas selected a filtered-out picture, keep Relink off
        // when the loader finishes and rebuilds the rows.
        bool const cleared = !_entries.empty() && !_list.get_selected_row();
        rebuild(pictures, selected(false));
        if (cleared) _list.unselect_all();
    } else {
        describe();
    }
}

void LinksPanel::rebuild(std::vector<SPImage *> const &pictures, SPImage *keep)
{
    _entries.clear();
    while (auto *row = _list.get_row_at_index(0)) _list.remove(*row);
    _entries.reserve(pictures.size());
    unsigned unresolved = 0;
    for (auto *picture : pictures) {
        auto const &entry = _entries.emplace_back(SPWeakPtr<SPImage>(picture), picture->linkedFile(),
                                                   picture->linkMissing(), pending(*picture));
        bool const missing = entry.missing && !entry.loading;
        if (missing) ++unresolved;
        auto *row = Gtk::make_managed<Gtk::ListBoxRow>();
        auto *box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 3);
        box->set_margin(6);
        auto *name = Gtk::make_managed<Gtk::Label>(filename(entry.file));
        name->set_xalign(0);
        name->set_ellipsize(Pango::EllipsizeMode::MIDDLE);
        name->set_max_width_chars(28);
        name->add_css_class("heading");
        box->append(*name);
        Glib::ustring status = entry.loading ? _("Loading") : missing ? _("Missing") : _("Linked");
        if (picture->cloned) status = Glib::ustring::compose(_("%1 · Clone"), status);
        auto *state = Gtk::make_managed<Gtk::Label>(Glib::ustring::compose(_("%1 · %2"), _entries.size(), status));
        state->set_xalign(0);
        if (missing) state->add_css_class("warning");
        box->append(*state);
        row->set_tooltip_text(entry.file);
        row->set_child(*box);
        _list.append(*row);
    }
    _summary.set_text(_entries.empty() ? Glib::ustring(_("No linked pictures"))
                        : Glib::ustring::compose(_("Links %1    Missing %2"), _entries.size(), unresolved));
    filter(keep);
}

void LinksPanel::filter(SPImage *keep)
{
    Gtk::ListBoxRow *choose = nullptr;
    for (std::size_t i = 0; i < _entries.size(); ++i) {
        auto const &entry = _entries[i];
        auto *row = _list.get_row_at_index(i);
        row->set_visible(!_missing.get_active() || (entry.missing && !entry.loading));
        if (row->get_visible() && (entry.picture.get() == keep || !choose)) choose = row;
    }
    if (choose) _list.select_row(*choose);
    else _list.unselect_all();
    describe();
}

SPImage *LinksPanel::selected(bool current) const
{
    auto const *row = _list.get_selected_row();
    if (!row || !row->get_visible() || row->get_index() < 0 || std::size_t(row->get_index()) >= _entries.size()) {
        return nullptr;
    }
    auto const &entry = _entries[row->get_index()];
    auto *picture = entry.picture.get();
    return picture && picture->document == getDocument() && (!current || entry.matches(picture)) ? picture : nullptr;
}

void LinksPanel::describe()
{
    auto *picture = selected();
    auto *item = placement(picture);
    _go.set_sensitive(item != nullptr);
    _relink.set_sensitive(item && item == picture && !pending(*picture));
    Glib::ustring detail;
    if (picture) {
        detail = picture->linkedFile();
        if (!item) detail = Glib::ustring::compose(_("Hidden, locked or in a definition\n%1"), detail);
        else if (picture->cloned) detail = Glib::ustring::compose(_("Relink the original to change this clone\n%1"), detail);
        if (_unreadable) {
            detail = Glib::ustring::compose(_("This file could not be read as a picture. The link is unchanged.\n%1"), detail);
        }
    } else if (!_entries.empty() && _missing.get_active()) {
        detail = std::any_of(_entries.begin(), _entries.end(), [](auto const &e) { return e.missing && !e.loading; })
                     ? _("Select a missing picture") : _("No missing pictures");
    }
    if (_detail.get_text() != detail) {
        _detail.set_text(detail);
        _detail.set_tooltip_text(detail);
    }
}

void LinksPanel::selectionChanged(Selection *selection)
{
    auto *item = selection ? selection->singleItem() : nullptr;
    if (!item || (!is<SPImage>(item) && !is<SPUse>(item))) return;
    // Several picture rows can belong to the same cloned group.
    if (placement(selected(false)) == item) return;
    auto follow = [&] {
        for (std::size_t i = 0; i < _entries.size(); ++i) {
            if (placement(_entries[i].picture.get()) != item) continue;
            auto *row = _list.get_row_at_index(i);
            if (row && row->get_visible()) _list.select_row(*row);
            else _list.unselect_all();
            return true;
        }
        return false;
    };
    // A newly placed or duplicated image can be selected before the idle refresh.
    if (!follow()) {
        update();
        follow();
    }
}

void LinksPanel::locate()
{
    auto *item = placement(selected());
    if (!item || !getSelection()) return;
    getSelection()->set(item);
    auto *desktop = getDesktop();
    if (!desktop || !desktop->getDesktopWidget() || getSelection()->singleItem() != item) return;
    if (auto const view = details::preflight_focus(*item).view) desktop->set_display_area(*view, 10);
}

void LinksPanel::relink()
{
    auto *picture = selected();
    if (!picture || placement(picture) != picture || pending(*picture)) return;

    // The native chooser runs a nested event loop. A document switch, a
    // deleted picture or another relink while it is open cancels this edit.
    auto const title = Glib::ustring::compose(_("Relink %1"), filename(picture->linkedFile()));
    sigc::slot<void (std::string const &)> accept = sigc::track_object(
        [this, generation = _generation, ref = SPWeakPtr<SPImage>(picture), old = picture->linkedFile()]
        (std::string const &file) {
            if (generation != _generation || !ref || ref.get() != selected() || placement(ref.get()) != ref.get() ||
                pending(*ref) || ref->linkedFile() != old || file.empty()) return;
            // Consent applies to the file chosen by the user. Leave missing
            // siblings to the separate Missing Links dialog and its folder search.
            _unreadable = !gdk_pixbuf_get_file_info(file.c_str(), nullptr, nullptr);
            if (!_unreadable) {
                IO::trust_link_share(file);
                auto const result = ref->relinkChecked(file);
                _unreadable = result == SPImage::RelinkResult::Failed;
                if (result == SPImage::RelinkResult::Replaced) {
                    DocumentUndo::done(getDocument(), RC_("Undo", "Relink picture"), INKSCAPE_ICON("shape-image"));
                }
            }
            update();
        }, *this);
    auto pick = _pick;
    auto const file = pick(dynamic_cast<Gtk::Window *>(get_root()), title);
    if (!file.empty() && accept) accept(file);
}

} // namespace Inkscape::UI::Dialog

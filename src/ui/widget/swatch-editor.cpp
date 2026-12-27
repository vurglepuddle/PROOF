// SPDX-License-Identifier: GPL-2.0-or-later
//
// Created by Michael Kowalski on 9/7/24.
//

#include "swatch-editor.h"

#include <giomm/file.h>
#include <glib/gi18n.h>
#include <glibmm/main.h>
#include <gtk/gtk.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/filterlistmodel.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/object.h>
#include <gtkmm/signallistitemfactory.h>
#include <gtkmm/window.h>

#include "color-preview.h"
#include "desktop.h"
#include "document-undo.h"
#include "document.h"
#include "flat-ink-tint.h"
#include "gradient-chemistry.h"
#include "ink-tint.h"
#include "selection.h"
#include "spot-ink.h"
#include "colors/spaces/base.h"
#include "preferences.h"
#include "object/sp-defs.h"
#include "object/sp-item.h"
#include "object/sp-stop.h"
#include "ui/builder-utils.h"
#include "ui/icon-names.h"
#include "ui/monitor.h"
#include "ui/util.h"
#include "ui/dialog/choose-file.h"
#include "ui/dialog/global-palettes.h"
#include "util/variant-visitor.h"

namespace Inkscape::UI::Widget {

namespace {

std::vector<Color> extract_palette_colors(const Dialog::PaletteFileData& palette) {
    std::vector<Color> colors;
    colors.reserve(palette.colors.size());

    for (auto& c : palette.colors) {
        std::visit(VariantVisitor {
            [&](const Color& c) { colors.push_back(c); },
            [&](const Dialog::PaletteFileData::SpotColor& s) { colors.push_back(s.color); },
            [](const Dialog::PaletteFileData::SpacerItem&) {},
            [](const Dialog::PaletteFileData::GroupStart&) {}
        }, c);
    }

    return colors;
}

void remove_unused_swatches(SPDocument* doc) {
    if (sp_cleanup_document_swatches(doc) > 0) {
        DocumentUndo::done(doc, RC_("Undo", "Removed unused swatches"), "");
    }
}

class  ListItem : public Glib::Object {
public:
    std::string id;
    Glib::ustring label;
    Color color{0};
    bool is_fill = false;
    bool is_stroke = false;

    static Glib::RefPtr<ListItem> create(
        const char* id,
        const Glib::ustring& label,
        const Color& color
    ) {
        auto item = Glib::make_refptr_for_instance<ListItem>(new ListItem());
        item->id = id ? id : "";
        item->label = label;
        item->color = color;
        return item;
    }

    bool operator == (const ListItem& item) const {
        return id == item.id &&
            label == item.label &&
            color == item.color &&
            is_fill == item.is_fill &&
            is_stroke == item.is_stroke;
    }

    ListItem& operator = (const ListItem& src) {
        id = src.id;
        label = src.label;
        color = src.color;
        is_fill = src.is_fill;
        is_stroke = src.is_stroke;
        return *this;
    }

private:
    ListItem() {}
};

Glib::RefPtr<ListItem> to_list_item(SPGradient* swatch) {
    Color color(0x000000ff);
    if (auto stop = swatch->getFirstStop()) {
        color = stop->getColor();
    }
    return ListItem::create(swatch->getId(), swatch->defaultLabel(), color);
}

// max height of the swatch list
int get_max_gridview_height() {
    static int max_height = std::max(100, get_monitor_geometry_primary().get_height() - 600);
    return max_height;
}

/// Why a fill or stroke didn't take the tint, or nothing when it did.
Glib::ustring tint_refusal(FlatInkTint::Result result)
{
    using Result = FlatInkTint::Result;
    switch (result) {
        case Result::Changed:
        case Result::Unchanged:
            return {};
        case Result::Stale:
            return InkTintDialog::changed();
        case Result::Conflict:
            return _("This document already uses the same ink name with a different colour.");
        case Result::Unsupported:
            break;
    }
    return _("The tint of this fill or stroke cannot be changed.");
}

/// Why an ink can't have a name, with %1 for the name, or nothing when it can.
Glib::ustring name_refusal(SpotInk::NameUse use)
{
    using Use = SpotInk::NameUse;
    switch (use) {
        case Use::Free:
            break;
        case Use::Blank:
            return _("An ink needs a name you can see.");
        case Use::Invalid:
            return _("Use valid text without control characters for an ink name.");
        case Use::EveryPlate:
            return _("“%1” is kept for Registration, which prints on every plate.");
        case Use::NoPlate:
            return _("“%1” cannot have a plate in a PDF.");
        case Use::Process:
            return _("“%1” is a process plate.");
        case Use::Same:
            return _("“%1” is already an ink with the same colour. Combine the two inks or type another name.");
        case Use::Conflict:
            return _("“%1” already has a different ink definition.");
        case Use::PlateRecord:
            return _("This change would split or combine a plate with separate print settings. Keep the plates distinct.");
        case Use::Fixed:
            return _("Registration prints on every plate and keeps its name.");
    }
    return {};
}

} // namespace

SwatchEditor::SwatchEditor(Colors::Space::Type space, Glib::ustring prefs_path):
    Box(Gtk::Orientation::VERTICAL),
    _colors(new Colors::ColorSet()),
    _color_picker(ColorPickerPanel::create(space, get_plate_type_preference(prefs_path.c_str(), ColorPickerPanel::None), _colors)),
    _prefs_path(prefs_path),
    _builder(create_builder("swatch-editor.ui")),
    _main(get_widget<Gtk::Box>(_builder, "main")),
    _search(get_widget<Gtk::SearchEntry2>(_builder, "search")),
    _settings(get_widget<Gtk::Popover>(_builder, "settings")),
    _label(get_widget<Gtk::Entry>(_builder, "label")),
    _new_btn(get_widget<Gtk::Button>(_builder, "new-btn")),
    _del_btn(get_widget<Gtk::Button>(_builder, "delete-btn")),
    _import_btn(get_widget<Gtk::Button>(_builder, "import-btn")),
    _export_btn(get_widget<Gtk::Button>(_builder, "export-btn")),
    _clean_btn(get_widget<Gtk::Button>(_builder, "clean-btn")),
    _scroll(get_widget<Gtk::ScrolledWindow>(_builder, "scroll")),
    _gridview(get_widget<Gtk::GridView>(_builder, "gridview")),
    _separator(get_derived_widget<ResizingSeparator>(_builder, "separator")),
    _spot_box(Gtk::Orientation::HORIZONTAL, 6),
    _spot_toggle(_("Spot ink"))
{
    set_name("SwatchEditor");

    // PROOF: Illustrator's "Color Type: Spot / Process", below the swatch name.
    _spot_toggle.set_name("SwatchSpotInk");
    _spot_info.set_name("SwatchSpotInfo");
    _spot_toggle.set_tooltip_text(_("A spot ink prints on its own plate. Turning it off converts all its "
                                    "tints, gradient stops and pictures in this document to process colour."));
    _spot_info.set_halign(Gtk::Align::START);
    _spot_info.set_ellipsize(Pango::EllipsizeMode::END);
    _spot_info.add_css_class("dim-label");
    _spot_box.append(_spot_toggle);
    _spot_box.append(_spot_info);
    _plate_note.set_name("SwatchPlateNote");
    _plate_note.set_xalign(0);
    _plate_note.set_wrap();
    _plate_note.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    _plate_note.set_max_width_chars(32);
    _plate_note.set_visible(false);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_spot_toggle.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _plate_note.gobj(), nullptr, -1);
    // Tint… goes under the switch, not beside it. The switch is for the ink everywhere in the document,
    // and a narrow panel has no room for both and the description.
    _tint = make_tint_button({});
    // Directly below the name: why the ink didn't take the one typed, and the one case with a choice.
    _name_note.set_name("SwatchNameNote");
    _name_note.set_xalign(0);
    _name_note.set_wrap();
    _name_note.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    _name_note.set_max_width_chars(32);
    _name_note.set_visible(false);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_label.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _name_note.gobj(), nullptr, -1);
    _join.set_name("SwatchJoinInks");
    _join.set_label(_("Combine inks"));
    _join.set_tooltip_text(_("Put everything in this ink on the plate of the ink with the name you typed."));
    _join.set_halign(Gtk::Align::START);
    _join.set_visible(false);
    _join.signal_clicked().connect([this] { join_inks(); });
    auto rows = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 4);
    rows->append(_name_note);
    rows->append(_join);
    rows->append(_spot_box);
    rows->append(_plate_note);
    rows->append(*_tint);
    if (auto grid = dynamic_cast<Gtk::Grid *>(_label.get_parent())) {
        grid->attach(*rows, 1, 2);
    }
    _tint->signal_clicked().connect([this] { edit_tint(); });
    _spot_toggle.signal_toggled().connect([this] { toggle_spot(); });

    _separator.set_orientation(ResizingSeparator::Orientation::Vertical);

    _colors->signal_changed.connect([this]() {
        if (_update.pending() || _plate_note.get_visible()) return;
        auto swatch = get_selected_vector();
        if (!swatch) return;

        auto c = _colors->getAverage();
        _signal_color_changed.emit(swatch, c);
    });

    auto& col_1 = get_widget<Gtk::Box>(_builder, "col-1");
    auto& col_3 = get_widget<Gtk::Box>(_builder, "col-3");
    _color_picker->get_first_column_size()->add_widget(col_1);
    _color_picker->get_last_column_size()->add_widget(col_3);

    _new_btn.signal_clicked().connect([this]() {
        _signal_changed.emit(nullptr, EditOperation::New, nullptr);
    });
    _del_btn.signal_clicked().connect([this]() {
        auto swatch = get_selected_vector();
        if (sp_can_delete_swatch(swatch)) {
            if (auto replacement = sp_find_replacement_swatch(swatch->document, swatch)) {
                _signal_changed.emit(swatch, EditOperation::Delete, replacement);
            } else if (_desktop) {
                _desktop->showNotice(_("A gradient or picture still uses this ink. Keep its last swatch, "
                                       "or turn off Spot ink to convert all uses of the ink to process colour."));
            }
        }
    });
    _label.signal_changed().connect([this]() {
        if (_update.pending() || !_document) return;
        // edit swatch label
        if (auto swatch = get_selected_vector()) {
            // PROOF: a name the ink can't have stays in the field only, so that typing can go on through it.
            auto const label = _label.get_text();
            if (check_label(swatch, label)) {
                _signal_label_changed.emit(swatch, label);
                if (get_selected_vector() == swatch) _model_label = swatch->defaultLabel();
            }
        }
    });
    // PROOF: once the user leaves the field it shows the ink's own name again. The note stays.
    auto focus = Gtk::EventControllerFocus::create();
    focus->set_name("SwatchNameFocus");
    _label_leave = focus->signal_leave().connect([this] {
        // An empty field can be a step in replacing selected text. Only
        // restore the saved name when the user has left the entry.
        if (auto swatch = get_selected_vector()) show_label(swatch);
        mark_label(false);
    });
    _label.add_controller(focus);
    _import_btn.signal_clicked().connect([this]() {
        // read color palette and create swatches
        import_swatches();
    });
    _export_btn.signal_clicked().connect([this]() {
        // save document swatches into a color palette
        export_swatches();
    });
    _clean_btn.signal_clicked().connect([this]() {
        // remove all unused swatches from the current document
        remove_unused_swatches(_document);
    });

    _search.signal_search_changed().connect([this]() {
        refilter();
    });

    build_grid();
    build_settings();

    _separator.resize(&_scroll, Geom::Point(-1, get_max_gridview_height()));
    _separator.get_signal_resized().connect([this](Geom::Point size) {
        _list_height = size.y();
        Preferences::get()->setInt(_prefs_path + "/list-height", _list_height);
    });
    _scroll.set_size_request(-1, _list_height);

    _main.append(*_color_picker);
    append(_main);
}

SwatchEditor::~SwatchEditor() noexcept = default;

void SwatchEditor::build_grid() {
    auto factory = Gtk::SignalListItemFactory::create();

    factory->signal_setup().connect([this](const Glib::RefPtr<Gtk::ListItem>& list_item) {
        auto box = Gtk::make_managed<Gtk::Box>();
        box->add_css_class("item-box");
        box->set_orientation(Gtk::Orientation::HORIZONTAL);
        box->set_spacing(4);

        auto color = Gtk::make_managed<ColorPreview>();
        color->set_size_request(_tile_size, _tile_size);
        color->setIndicator(ColorPreview::Swatch);
        color->set_frame(true);
        box->append(*color);

        if (_show_labels) {
            auto label = Gtk::make_managed<Gtk::Label>();
            label->set_hexpand();
            label->set_xalign(0);
            label->set_valign(Gtk::Align::CENTER);
            box->append(*label);
        }

        list_item->set_child(*box);
    });

    factory->signal_bind().connect([this](const Glib::RefPtr<Gtk::ListItem>& list_item) {
        auto obj = list_item->get_item();

        auto& box = dynamic_cast<Gtk::Box&>(*list_item->get_child());
        auto first = box.get_first_child();
        if (!first) throw std::runtime_error("Missing widget in swatch editor factory binding");
        auto& color = dynamic_cast<ColorPreview&>(*first);
        auto label = dynamic_cast<Gtk::Label*>(first->get_next_sibling());

        auto item = std::dynamic_pointer_cast<ListItem>(obj);

        color.set_size_request(_tile_size, _tile_size);
        color.setRgba32(item->color.toRGBA());
        color.set_fill(item->is_fill);
        color.set_stroke(item->is_stroke);
        color.set_tooltip_text(item->color.toString(false));
        if (label) {
            label->set_label(item->label);
        }
    });

    _store = Gio::ListStore<ListItem>::create();
    _filter = Gtk::BoolFilter::create({});
    auto filtered_model = Gtk::FilterListModel::create(_store, _filter);
    _selection_model = Gtk::SingleSelection::create(filtered_model);
    _selection_model->set_autoselect(false);
    _selection_model->signal_selection_changed().connect([this](auto, auto) {
        if (_update.pending() || !_document) return;
        // fire selection changed
        if (auto item = std::dynamic_pointer_cast<ListItem>(_selection_model->get_selected_item())) {
            if (auto swatch = cast<SPGradient>(_document->getObjectById(item->id))) {
                if (_cur_swatch_id != item->id) clear_name_note();
                _cur_swatch_id = item->id;
                _signal_changed.emit(swatch, EditOperation::Change, nullptr);
            }
        }
    });
    _gridview.set_factory(factory);
    _gridview.set_model(_selection_model);
    // max number of tiles horizontally; it impacts the number of virtual items created, so needs to be kept low
    _gridview.set_max_columns(16);
}

void SwatchEditor::build_settings() {
    _show_labels = Preferences::get()->getBool(_prefs_path + "/show-labels", _show_labels);
    auto labels = &get_widget<Gtk::CheckButton>(_builder, "show-labels");
    labels->set_active(_show_labels);
    labels->signal_toggled().connect([=,this] {
        _show_labels = labels->get_active();
        rebuild();
        Preferences::get()->setBool(_prefs_path + "/show-labels", _show_labels);
    });

    _tile_size = Preferences::get()->getIntLimited(_prefs_path + "/tile-size", _tile_size, 16, 32);
    {
        // tile size scale
        auto adj = get_object<Gtk::Adjustment>(_builder, "tiles");
        adj->set_value(_tile_size);
        adj->signal_value_changed().connect([=,this] {
            auto size = static_cast<int>(adj->get_value());
            _tile_size = size;
            rebuild();
            Preferences::get()->setInt(_prefs_path + "/tile-size", _tile_size);
        });
    }

    _list_height = Preferences::get()->getIntLimited(_prefs_path + "/list-height", _list_height, 40, get_max_gridview_height());
}

void SwatchEditor::set_desktop(SPDesktop* desktop) {
    set_tint_target(nullptr, _tint_fill, nullptr);
    _desktop = desktop;
    // A dialog may have supplied the selection before the desktop. The active swatch belongs to the
    // document, and changing that forgets it.
    if (!desktop) {
        _cur_swatch_id.clear();
        update_spot_ui(nullptr);
    }
}

void SwatchEditor::set_document(SPDocument* document) {
    if (_document == document) return;

    set_tint_target(nullptr, _tint_fill, nullptr);
    _document = document;
    _cur_swatch_id.clear();
    clear_name_note();
    update_spot_ui(nullptr);
    _rsrc_changed.disconnect();
    _defs_changed.disconnect();
    _label_undo.disconnect();

    if (!_document) return;

    _label_undo = _document->connectReconstructionFinish([this] {
        // Combining inks returns focus to the entry. Even then, undo or
        // redo of its label must be visible. Leave unrelated typing alone.
        auto swatch = get_selected_vector();
        if (swatch && _document->isSeeking()) {
            if (_model_label != swatch->defaultLabel()) {
                clear_name_note();
                show_label(swatch);
            }
            update_spot_ui(swatch);
        }
    });

    _rsrc_changed = _document->connectResourcesChanged("gradient", [this]() {
        schedule_update();
    });

    if (_document->getDefs()) {
        _defs_changed = _document->getDefs()->connectModified([this](SPObject*, unsigned int flags) {
            if (flags & SP_OBJECT_CHILD_MODIFIED_FLAG) {
                schedule_update();
            }
        });
    }

    schedule_update();
}

void SwatchEditor::select_vector(SPGradient* vector) {
    std::string const id = vector && vector->getId() ? vector->getId() : "";
    bool const other = id != _cur_swatch_id;
    _cur_swatch_id = id;
    if (other || !vector) clear_name_note();

    Color color(0x000000ff);
    if (vector && vector->hasStops()) {
        color = vector->getFirstStop()->getColor();
    }
    {
        auto scoped(_update.block());
        _color_picker->set_color(color);
    }

    if (vector) {
        // update if we are not editing the name
        // PROOF: or if it is another swatch's, which the next key would give to this one
        if (other || !contains_focus(_label)) {
            show_label(vector);
            _label.set_sensitive();
        }
    }
    else {
        auto scoped(_update.block());
        _label.set_text({});
        _label.set_sensitive(false);
    }

    // enable/disable buttons
    _del_btn.set_sensitive(sp_can_delete_swatch(vector));
    _label.set_sensitive(vector != nullptr);
    update_spot_ui(vector);
    // todo

    update_selection(_cur_swatch_id);
}

void SwatchEditor::update_spot_ui(SPGradient* swatch) {
    auto scoped(_update.block());
    auto const solid = swatch && swatch->isSolid();
    _spot_box.set_sensitive(solid);
    auto ink = solid ? Inkscape::SpotInk::read(swatch->getRepr()) : std::nullopt;
    // Undo can have given the ink another name than the note says it has.
    if (_name_note.get_visible() && (ink ? ink->name : std::string()) != _noted_ink) clear_name_note();
    _spot_toggle.set_active(ink.has_value());
    // Keep the name, Spot ink and Tint controls independent of the colour picker.
    bool const blocked = ink && _document && SpotInk::plate_blocks_recolour(_document, *ink);
    if (blocked != _plate_note.get_visible()) {
        _color_picker->set_sensitive(!blocked);
        _plate_note.set_text(blocked ? _("This ink has conflicting plate settings. In XML Editor, check that it "
                                         "has one plate record and one full-strength colour. Then reselect it.") : "");
        _plate_note.set_visible(blocked);
#if GTK_CHECK_VERSION(4, 14, 0)
        if (blocked && _spot_toggle.get_mapped()) {
            gtk_accessible_announce(GTK_ACCESSIBLE(_spot_toggle.gobj()), _plate_note.get_text().c_str(),
                                    GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
        }
#endif
    }
    if (!ink) {
        _spot_info.set_text({});
        _spot_info.set_tooltip_text({});
        return;
    }
    auto const space = ink->alternate.getSpace()->getName();
    auto text = ink->tint < 1.0
        ? Glib::ustring::compose(_("%1 tint of %2 · defined in %3"),
                                 InkTintDialog::percent_text(ink->tint * 100) + "%", ink->name, space)
        : Glib::ustring::compose(_("defined in %1"), space);
    _spot_info.set_text(text);
    _spot_info.set_tooltip_text(Glib::ustring::compose(_("Ink: %1\nDefinition: %2"), ink->name,
                                                       ink->alternate.toString(false)));
}

/// Whether the ink of this swatch can take the name in a label being typed. If not, the note says why.
bool SwatchEditor::check_label(SPGradient* swatch, const Glib::ustring& label) {
    auto const ink = SpotInk::read(swatch->getRepr());
    // Any swatch in no ink can have any label. An empty one changes nothing, and often a new name follows.
    if (ink && !label.empty()) {
        auto const name = SpotInk::name_from_label(swatch->getRepr(), label.raw());
        auto const use = SpotInk::name_use(_document, *ink, name);
        if (use != SpotInk::NameUse::Free) {
            refuse_name(use, name, ink);
            return false;
        }
    }
    clear_name_note();
    return true;
}

/// Say why a name can't be had, and what the ink is called now or, without one, what to do.
void SwatchEditor::refuse_name(SpotInk::NameUse use, const std::string& name, const std::optional<SpotInk::Ink>& ink) {
    auto text = Glib::ustring::compose(name_refusal(use), name);
    if (!ink) {
        text += Glib::ustring(" ") + _("Rename the swatch, then turn on Spot ink.");
    } else if (use != SpotInk::NameUse::Fixed) {
        text += Glib::ustring(" ") + Glib::ustring::compose(_("This ink is still called “%1”."), ink->name);
    }
    _name_note.set_text(text);
    _name_note.set_visible();
    _noted_ink = ink ? ink->name : std::string();
    bool const same = use == SpotInk::NameUse::Same;
    _join_name = same ? name : std::string();
    _join.set_visible(same);
    mark_label(true);
#if GTK_CHECK_VERSION(4, 14, 0)
    // The focus stays where it is, so a screen reader wouldn't read the note by itself. A blank name is
    // often only the moment before a new one is typed over it.
    if (use != SpotInk::NameUse::Blank && _label.get_mapped()) {
        gtk_accessible_announce(GTK_ACCESSIBLE(_label.gobj()), text.c_str(),
                                GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
    }
#endif
}

void SwatchEditor::clear_name_note() {
    _name_note.set_visible(false);
    _name_note.set_text({});
    _join.set_visible(false);
    _join_name.clear();
    _noted_ink.clear();
    mark_label(false);
}

/// Mark the name field for the eye and for screen readers.
void SwatchEditor::mark_label(bool wrong) {
    if (wrong) {
        _label.add_css_class("error");
    } else {
        _label.remove_css_class("error");
    }
    gtk_accessible_update_state(GTK_ACCESSIBLE(_label.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                wrong ? GTK_ACCESSIBLE_INVALID_TRUE : GTK_ACCESSIBLE_INVALID_FALSE, -1);
}

/// Show the label a swatch has. That is no renaming.
void SwatchEditor::show_label(SPGradient* swatch) {
    auto scoped(_update.block());
    _model_label = swatch->defaultLabel();
    if (_label.get_text().raw() != _model_label) _label.set_text(_model_label);
}

/// Rename the ink to that of another with the same definition, which typing the name alone doesn't do.
void SwatchEditor::join_inks() {
    auto swatch = _document ? get_selected_vector() : nullptr;
    auto const ink = swatch ? SpotInk::read(swatch->getRepr()) : std::nullopt;
    if (!ink || _join_name.empty()) return;

    // Either ink may have changed since the note was shown.
    if (ink->name != _noted_ink) {
        clear_name_note();
        show_label(swatch);
        return;
    }
    auto const name = _join_name;
    auto const use = SpotInk::name_use(_document, *ink, name);
    if (use != SpotInk::NameUse::Same) {
        clear_name_note();
        if (use != SpotInk::NameUse::Free) refuse_name(use, name, ink);
        return;
    }
    // The button goes away with the note. Leave the keyboard focus in the field it belongs to.
    if (_label.get_mapped()) _label.grab_focus();
    if (SpotInk::join(_document, *ink, name)) {
        DocumentUndo::done(_document, RC_("Undo", "Combine spot inks"), "");
    }
    clear_name_note();
    show_label(swatch);
    update_spot_ui(swatch);
    update_tint();
}

void SwatchEditor::toggle_spot() {
    if (_update.pending() || !_document) return;
    auto swatch = get_selected_vector();
    if (!swatch || !swatch->isSolid()) return;

    if (_spot_toggle.get_active()) {
        auto name = _label.get_text().raw();
        auto use = SpotInk::name_use(_document, swatch->getRepr(), name);
        if (use == SpotInk::NameUse::Blank) {
            name = swatch->getId() ? swatch->getId() : "Spot";
            use = SpotInk::name_use(_document, swatch->getRepr(), name);
        }
        if (Inkscape::SpotInk::make_spot(_document, swatch->getRepr(), name)) {
            clear_name_note();
            DocumentUndo::done(_document, RC_("Undo", "Make swatch a spot ink"), "");
        } else if (use != SpotInk::NameUse::Free && use != SpotInk::NameUse::Same) {
            refuse_name(use, name, {});
        }
    } else if (auto ink = Inkscape::SpotInk::read(swatch->getRepr())) {
        if (Inkscape::SpotInk::make_process(_document, *ink)) {
            DocumentUndo::done(_document, RC_("Undo", "Convert spot ink to process colour"), "");
        } else if (_desktop) {
            _desktop->showNotice(_("A picture in this ink could not be converted from its original samples. "
                                   "Nothing was changed."));
        }
    }
    update_spot_ui(swatch);
    update_tint();
}

void SwatchEditor::set_tint_target(SPItem *item, bool fill, SPGradient *server) {
    if (!item || !server) {
        item = nullptr;
        server = nullptr;
    }
    // The panel sets this again with every change of the object, such as a move. Only another paint
    // makes an open dialog useless.
    if (item != _tint_item || server != _tint_server || fill != _tint_fill) {
        if (_tint_dialog) _tint_dialog->expire();
        _tint_item = item;
        _tint_server = server;
        _tint_fill = fill;
        auto const forget = [this](SPObject *) { set_tint_target(nullptr, _tint_fill, nullptr); };
        _tint_item_release = item ? item->connectRelease(forget) : sigc::connection{};
        _tint_server_release = server ? server->connectRelease(forget) : sigc::connection{};
        // Selecting something else ends the dialog, also when this object is selected again after it.
        // The panel may have followed the selection already or do so later. Either order works, because
        // this keeps the target and only looks whether it still is the one selected.
        _tint_selection = item && _desktop ? _desktop->getSelection()->connectChanged([this](auto) {
            if (_tint_dialog) _tint_dialog->expire();
            update_tint();
        }) : sigc::connection{};
        _tint->set_tooltip_text(fill ? _("Change the tint of the ink in the selected object's fill only.")
                                     : _("Change the tint of the ink in the selected object's stroke only."));
    }
    update_tint();
}

/// The ink that Tint… would change now, if there is one.
std::optional<SpotInk::Ink> SwatchEditor::tint_ink() const {
    if (!_desktop || !_tint_item || _tint_item->document != _document ||
        _desktop->getSelection()->singleItem() != _tint_item) return {};
    auto ink = FlatInkTint::inspect(_tint_item, _tint_fill, _tint_server);
    if (!can_choose_tint(ink, false)) return {};
    return ink;
}

std::optional<SpotInk::Ink> SwatchEditor::update_tint() {
    auto ink = tint_ink();
    if (_tint_dialog && _tint_before && !same_ink(ink, *_tint_before)) _tint_dialog->expire();
    _tint->set_visible(ink.has_value());
    return ink;
}

void SwatchEditor::edit_tint() {
    auto const ink = update_tint();
    if (!ink) return;

    _tint_before = ink;
    _tint_dialog = std::make_unique<InkTintDialog>(*ink,
        _tint_fill ? _("Only the selected object's fill changes. Its stroke and other uses of the ink stay as they are.")
                   : _("Only the selected object's stroke changes. Its fill and other uses of the ink stay as they are."),
        [this, item = _tint_item, server = _tint_server, fill = _tint_fill, before = *ink]
        (SpotInk::Ink const &chosen) -> Glib::ustring {
            // Either may be gone. They are only compared until they prove to be the current target.
            if (item != _tint_item || server != _tint_server || fill != _tint_fill || !same_ink(tint_ink(), before)) {
                return InkTintDialog::changed();
            }
            // The list follows the paint to its new swatch. That must not assign the swatch once more.
            auto scoped(_update.block());
            auto const document = item->document;
            auto const result = FlatInkTint::apply(item, fill, server, before, chosen.tint);
            if (result == FlatInkTint::Result::Changed) {
                DocumentUndo::done(document, fill ? RC_("Undo", "Change ink tint of fill")
                                                  : RC_("Undo", "Change ink tint of stroke"), INKSCAPE_ICON("swatches"));
            }
            return tint_refusal(result);
        });
    _tint_dialog->show_over(*_tint);
}

void SwatchEditor::update_selection(const std::string& id) {
    // PROOF: the list only shows what is painted already. Without the block, selecting a row here
    // counted as the user's pick and assigned that swatch.
    auto scoped(_update.block());
    int pos = -1;
    if (!id.empty()) {
        // Positions are those of the rows the search lets through, not of all swatches.
        auto N = _selection_model->get_n_items();
        for (int i = 0; i < N; ++i) {
            auto item = std::dynamic_pointer_cast<ListItem>(_selection_model->get_object(i));
            if (item && item->id == id) {
                pos = i;
                break;
            }
        }
    }
    if (pos >= 0) {
        _selection_model->set_selected(pos);
        _gridview.scroll_to(pos);
    }
    else {
        // A filtered-out paint must leave no other swatch highlighted.
        // Only allow clearing the row while synchronizing with the artwork.
        _selection_model->set_can_unselect(true);
        _selection_model->unselect_all();
        _selection_model->set_can_unselect(false);
    }
}

SPGradient* SwatchEditor::get_selected_vector() const {
    // PROOF: not the row selected in the list, because the search can hide the active swatch.
    if (_document && !_cur_swatch_id.empty()) {
        return cast<SPGradient>(_document->getObjectById(_cur_swatch_id));
    }

    return nullptr;
}

void SwatchEditor::set_color_picker_plate(ColorPickerPanel::PlateType type) {
    _color_picker->set_plate_type(type);
    set_plate_type_preference(_prefs_path.c_str(), type);
}

ColorPickerPanel::PlateType SwatchEditor::get_color_picker_plate() const {
    return _color_picker->get_plate_type();
}

void SwatchEditor::import_swatches() {
    if (!_document) return;

    auto window = dynamic_cast<Gtk::Window*>(get_root());
    auto file = Dialog::choose_palette_file(window);
    if (!file) return;
    auto path = file->get_path();
    if (path.empty()) return;

    // load colors
    auto res = Dialog::load_palette(path);
    if (res.palette) {
        // import loaded palette
        auto colors = extract_palette_colors(*res.palette);
        if (colors.empty()) return;

        sp_create_document_swatches(_document, colors);
        DocumentUndo::done(_document, RC_("Undo", "Import swatches"), "");
    }
    else if (_desktop) {
        _desktop->showNotice(res.error_message);
    }
}

std::string choose_file(Glib::ustring title, Gtk::Window* parent, Glib::ustring mime_type, Glib::ustring file_name) {
    static std::string current_folder;
    auto file = Inkscape::choose_file_save(title, parent, mime_type, file_name, current_folder);
    return file ? file->get_path() : std::string();
}

void SwatchEditor::export_swatches() {
    auto N = _store->get_n_items();
    if (!_document || N == 0) return;

    auto window = dynamic_cast<Gtk::Window*>(get_root());
    //TODO: allow other, more capable formats, to record non-rgb colors
    auto fname = choose_file(_("Export Color Palette"), window, "application/color-palette", "swatch-palette.gpl");
    if (fname.empty()) return;

    std::vector<std::pair<int, std::string>> colors;
    colors.reserve(N);
    for (int i = 0; i < N; ++i) {
        auto item = std::dynamic_pointer_cast<ListItem>(_store->get_object(i));
        // save labels, but not auto generated IDs (starting with '#')
        colors.emplace_back(item->color.toARGB(1.0), item->label.raw()[0] != '#' ? item->label.raw() : std::string());
    }

    save_gimp_palette(fname, colors, _("Inkscape swatch list"));
}

void SwatchEditor::schedule_update() {
    if (_delayed_update) return;

    _delayed_update = add_tick_callback([this](auto&&) {
        update_store();
        _delayed_update = 0;
        return false; // return false to remove the callback
    });
}

void SwatchEditor::update_store() {
    auto swatches = sp_collect_all_swatches(_document);
    auto scoped(_update.block());

    _store->freeze_notify();

    bool changed = false;
    auto N = _store->get_n_items();
    if (N == swatches.size()) {
        // update in-place
        for (int i = 0; i < N; ++i) {
            auto obj = _store->get_object(i);
            auto item = std::dynamic_pointer_cast<ListItem>(obj);
            auto upd = to_list_item(swatches[i]);
            if (*item != *upd) {
                *item = *upd;
                changed = true;
            }
        }
    }
    else {
        // rebuild
        _store->remove_all();
        changed = true;

        for (auto swatch : swatches) {
            _store->append(to_list_item(swatch));
        }
    }

    _store->thaw_notify();

    if (changed) {
        rebuild();
    }
    // Undo and redo can change only the ink metadata, leaving the list colours and labels intact.
    update_spot_ui(get_selected_vector());
    update_tint();
}

bool SwatchEditor::is_item_visible(const Glib::RefPtr<Glib::ObjectBase>& item) const {
    auto ptr = std::dynamic_pointer_cast<ListItem>(item);
    if (!ptr) return false;

    const auto& swatch = *ptr;

    // filter by name
    auto str = _search.get_text().lowercase();
    if (str.empty()) return true;

    Glib::ustring text = swatch.label;
    return text.lowercase().find(str) != Glib::ustring::npos;
}

void SwatchEditor::refilter() {
    auto scoped(_update.block());
    // When a new expression is set in the BoolFilter, it emits signal_changed(),
    // and the FilterListModel re-evaluates the filter.
    auto expression = Gtk::ClosureExpression<bool>::create([this](auto& item){ return is_item_visible(item); });
    // filter results
    _filter->set_expression(expression);

    // selection gets cleared when its row is filtered out;
    // also, selection might have come before we updated our list of swatches;
    // select the active swatch if it is listed now, and nothing otherwise
    update_selection(_cur_swatch_id);
}

void SwatchEditor::rebuild() {
    auto scoped(_update.block());
    // remove all
    auto none = Gtk::ClosureExpression<bool>::create([this](auto& item){ return false; });
    _filter->set_expression(none);
    // restore
    refilter();
}

void SwatchEditor::set_view_list_mode(bool list) {
    if (_show_labels == list) return;

    _show_labels = list;
    refilter();
}

} // namespace

// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file
 * Page aux toolbar: Temp until we convert all toolbars to ui files with Gio::Actions.
 */
/* Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *   Vaibhav Malik <vaibhavmalik2018@gmail.com>

 * Copyright (C) 2021 Tavmjong Bah
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "page-toolbar.h"
#include "page-input.h"

#include <algorithm>
#include <gtkmm/adjustment.h>

#include <glibmm/i18n.h>
#include <gtkmm/box.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/label.h>
#include <gtkmm/liststore.h>
#include <gtkmm/separator.h>

#include "desktop.h"
#include "document-undo.h"
#include "extension/template.h"
#include "io/resource.h"
#include "message-stack.h"
#include "object/sp-page.h"
#include "ui/accessible-status.h"
#include "ui/builder-utils.h"
#include "ui/icon-names.h"
#include "ui/popup-menu.h"
#include "ui/widget/spinbutton.h"
#include "ui/widget/unit-tracker.h"
#include "util/expression-evaluator.h"
#include "util/units.h"

using Inkscape::IO::Resource::UIS;

namespace Inkscape::UI::Toolbar {

class SearchCols : public Gtk::TreeModel::ColumnRecord
{
public:
    // These types must match those for the model in the ui file
    SearchCols()
    {
        add(name);
        add(label);
        add(key);
    }
    Gtk::TreeModelColumn<Glib::ustring> name;  // translated name
    Gtk::TreeModelColumn<Glib::ustring> label; // translated label
    Gtk::TreeModelColumn<Glib::ustring> key;
};

PageToolbar::PageToolbar()
    : PageToolbar{create_builder("toolbar-page.ui")}
{}

PageToolbar::PageToolbar(Glib::RefPtr<Gtk::Builder> const &builder)
    : Toolbar{get_widget<Gtk::Box>(builder, "page-toolbar")}
    , _combo_page_sizes(get_widget<Gtk::ComboBoxText>(builder, "_combo_page_sizes"))
    , _text_page_margins(get_widget<Gtk::Entry>(builder, "_text_page_margins"))
    , _margin_popover(get_widget<Gtk::Popover>(builder, "margin_popover"))
    , _text_page_bleeds(get_widget<Gtk::Entry>(builder, "_text_page_bleeds"))
    , _text_page_label(get_widget<Gtk::Entry>(builder, "_text_page_label"))
    , _label_page_pos(get_widget<Gtk::Label>(builder, "_label_page_pos"))
    , _btn_page_duplicate(get_widget<Gtk::Button>(builder, "_btn_page_duplicate"))
    , _btn_page_backward(get_widget<Gtk::Button>(builder, "_btn_page_backward"))
    , _btn_page_foreward(get_widget<Gtk::Button>(builder, "_btn_page_foreward"))
    , _btn_page_delete(get_widget<Gtk::Button>(builder, "_btn_page_delete"))
    , _btn_move_toggle(get_widget<Gtk::Button>(builder, "_btn_move_toggle"))
    , _sep1(get_widget<Gtk::Separator>(builder, "_sep1"))
    , _sizes_list(get_object<Gtk::ListStore>(builder, "_sizes_list"))
    , _sizes_search(get_object<Gtk::ListStore>(builder, "_sizes_search"))
    , _margin_top(UI::get_derived_widget<UI::Widget::SpinButton>(builder, "_margin_top"))
    , _margin_right(UI::get_derived_widget<UI::Widget::SpinButton>(builder, "_margin_right"))
    , _margin_bottom(UI::get_derived_widget<UI::Widget::SpinButton>(builder, "_margin_bottom"))
    , _margin_left(UI::get_derived_widget<UI::Widget::SpinButton>(builder, "_margin_left"))
    , _unit_tracker{std::make_unique<UI::Widget::UnitTracker>(Util::UNIT_TYPE_LINEAR)}
{
    set_name("PageToolbar");


    get_object<Gtk::EntryCompletion>(builder, "_sizes_searcher")
        ->signal_match_selected()
        .connect(
            [this] (Gtk::TreeModel::iterator const &iter) {
                SearchCols cols;
                Gtk::TreeModel::Row row = *iter;
                Glib::ustring preset_key = row[cols.key];
                sizeChoose(preset_key);
                return false;
            },
            false);

    _text_page_label.signal_activate().connect(sigc::mem_fun(*this, &PageToolbar::labelEdited));
    _text_page_margins.set_name("PageMargins");
    _text_page_bleeds.set_name("PageBleed");
    _margin_top.set_name("PageMarginTop");
    _margin_right.set_name("PageMarginRight");
    _margin_bottom.set_name("PageMarginBottom");
    _margin_left.set_name("PageMarginLeft");
    for (auto entry : {&_text_page_margins, &_text_page_bleeds}) {
        entry->set_tooltip_text(_("Enter a length or calculation such as 1/8 in, or up to four sides such as 3mm 2mm."));
        entry->signal_activate().connect([this, entry] { boxEdited(*entry); });
        entry->signal_changed().connect([entry] {
            if (!entry->has_css_class("error")) return;
            entry->remove_css_class("error");
            entry->unset_icon(Gtk::Entry::IconPosition::SECONDARY);
            gtk_accessible_reset_state(GTK_ACCESSIBLE(entry->gobj()), GTK_ACCESSIBLE_STATE_INVALID);
            gtk_accessible_reset_property(GTK_ACCESSIBLE(entry->gobj()), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
        });
    }

    _margin_popover.set_name("MarginPopover");
    _margin_popover.set_parent(*this);

    _text_page_margins.signal_icon_press().connect([this](Gtk::Entry::IconPosition pos) {
        if (pos != Gtk::Entry::IconPosition::PRIMARY || !_document || _blocker.pending()) {
            return;
        }
        auto guard = _blocker.block();

        // Set the unit of the unit-selector, so the units of the margin spin-edits
        // are updated to the selected display unit.
        _unit_tracker->setActiveUnit(_document->getDisplayUnit());

        auto show = [](UI::Widget::SpinButton &spin, double value) {
            // Display an existing signed or oversized side exactly, even
            // when it lies outside the ordinary 0..1000 spin range.
            spin.set_range(std::min(0., value), std::max(1000., value));
            spin.set_value(value);
        };
        if (auto page = _document->getPageManager().getSelected()) {
            auto const &margin = page->getMarginBox();
            auto unit = _document->getDisplayUnit()->abbr;
            auto scale = _document->getDocumentScale();

            show(_margin_top, margin.top().toValue(unit) * scale[Geom::Y]);
            show(_margin_right, margin.right().toValue(unit) * scale[Geom::X]);
            show(_margin_bottom, margin.bottom().toValue(unit) * scale[Geom::Y]);
            show(_margin_left, margin.left().toValue(unit) * scale[Geom::X]);

            _text_page_bleeds.set_text(page->getBleedLabel());
        } else {
            for (auto spin : {&_margin_top, &_margin_right, &_margin_bottom, &_margin_left}) show(*spin, 0);
            _text_page_bleeds.set_text({});
        }
        UI::popup_at(_margin_popover, _text_page_margins);
    });

    auto const pairs = std::to_array({std::pair<UI::Widget::SpinButton &, BoxSide>
         {_margin_top, BoxSide::BOX_TOP},
         {_margin_right, BoxSide::BOX_RIGHT},
         {_margin_bottom, BoxSide::BOX_BOTTOM},
         {_margin_left, BoxSide::BOX_LEFT}
    });
    for (auto &[btn, side] : pairs) {
        btn.addUnitTracker(_unit_tracker.get());
        btn.set_evaluator_function([this, &btn](Glib::ustring const &text) {
            if (!_document) throw Util::EvaluatorException("No page document", nullptr);
            auto const result = Util::ExpressionEvaluator::evaluateInput(text.raw(), *_document->getDisplayUnit(),
                                                                         Util::ExpressionEvaluator::Syntax::Extended);
            auto const &range = btn.get_adjustment();
            if (result && *result >= range->get_lower() && *result <= range->get_upper()) return *result;
            _desktop->messageStack()->flash(WARNING_MESSAGE, _("Enter a margin from 0 to 1000 in the document display unit."));
            throw Util::EvaluatorException("Invalid margin", nullptr);
        });
        btn.signal_value_changed().connect(std::bind(&PageToolbar::marginSideEdited, this, side, std::ref(btn)));
    }

    dynamic_cast<Gtk::Entry &>(*_combo_page_sizes.get_child()).set_completion(get_object<Gtk::EntryCompletion>(builder, "_sizes_searcher"));

    _combo_page_sizes.set_id_column(2);
    _combo_page_sizes.signal_changed().connect([this] {
        std::string preset_key = _combo_page_sizes.get_active_id();
        if (!preset_key.empty()) {
            sizeChoose(preset_key);
        }
    });

    _entry_page_sizes = dynamic_cast<Gtk::Entry *>(_combo_page_sizes.get_child());
    // TODO(Gtk::DropDown migration): set up the tooltip for the dropdown's button.
    if (_entry_page_sizes) {
        _entry_page_sizes->set_name("PageSize");
        _entry_page_sizes->set_placeholder_text(_("ex.: 100x100cm"));
        _entry_page_sizes->set_tooltip_text(_("Choose a preset or enter a size such as 15x10cm or (210mm + 6mm) x 297mm."));
        _entry_page_sizes->signal_changed().connect([this] {
            if (!_entry_page_sizes->has_css_class("error")) return;
            _entry_page_sizes->remove_css_class("error");
            _entry_page_sizes->unset_icon(Gtk::Entry::IconPosition::PRIMARY);
            gtk_accessible_reset_state(GTK_ACCESSIBLE(_entry_page_sizes->gobj()), GTK_ACCESSIBLE_STATE_INVALID);
            gtk_accessible_reset_property(GTK_ACCESSIBLE(_entry_page_sizes->gobj()), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
        });
        _entry_page_sizes->add_css_class("symbolic");
        _entry_page_sizes->signal_activate().connect(sigc::mem_fun(*this, &PageToolbar::sizeChanged));

        _entry_page_sizes->signal_icon_press().connect([this] (Gtk::Entry::IconPosition pos) {
            if (pos != Gtk::Entry::IconPosition::SECONDARY || !_document) return;
            _document->getPageManager().changeOrientation();
            DocumentUndo::maybeDone(_document, "page-resize", RC_("Undo", "Resize Page"), INKSCAPE_ICON("tool-pages"));
            setSizeText();
        });
        _entry_page_sizes->set_icon_tooltip_text(_("Change page orientation"), Gtk::Entry::IconPosition::SECONDARY);
        _entry_page_sizes->property_has_focus().signal_changed().connect([this] {
            if (!_document)
                return;
            auto const display_only = !has_focus();
            setSizeText(nullptr, display_only);
        });

        populate_sizes();
    }

    _initMenuBtns();
}

PageToolbar::~PageToolbar() = default;

void PageToolbar::setDesktop(SPDesktop *desktop)
{
    if (_desktop) {
        // Disconnect previous page changed signal
        _page_selected.disconnect();
        _pages_changed.disconnect();
        _page_modified.disconnect();
        _document = nullptr;
    }

    Toolbar::setDesktop(desktop);

    if (_desktop) {
        _document = _desktop->getDocument();
        assert(_document);

        _doc_connection = _desktop->connectDocumentReplaced([this] (SPDesktop *, SPDocument *doc) {
            setDesktop(_desktop);
        });

        // Save the document and page_manager for future use.
        auto &page_manager = _document->getPageManager();
        // Connect the page changed signal and indicate changed
        _pages_changed = page_manager.connectPagesChanged(sigc::mem_fun(*this, &PageToolbar::pagesChanged));
        _page_selected = page_manager.connectPageSelected(sigc::mem_fun(*this, &PageToolbar::selectionChanged));
        // Update everything now.
        pagesChanged(nullptr);
    }
}

/**
 * Take all selectable page sizes and add to search and dropdowns
 */
void PageToolbar::populate_sizes()
{
    SearchCols cols;

    Inkscape::Extension::DB::TemplateList extensions;
    Inkscape::Extension::db.get_template_list(extensions);

    for (auto tmod : extensions) {
        if (!tmod->can_resize())
            continue;
        for (auto preset : tmod->get_presets()) {
            auto label = preset->get_label();
            if (!label.empty()) label = _(label.c_str());

            if (preset->is_visible(Inkscape::Extension::TEMPLATE_SIZE_LIST)) {
                // Goes into drop down
                Gtk::TreeModel::Row row = *_sizes_list->append();
                row[cols.name] = _(preset->get_name().c_str());
                row[cols.label] = " <small><span fgalpha=\"50%\">" + label + "</span></small>";
                row[cols.key] = preset->get_key();
            }
            if (preset->is_visible(Inkscape::Extension::TEMPLATE_SIZE_SEARCH)) {
                // Goes into text search
                Gtk::TreeModel::Row row = *_sizes_search->append();
                row[cols.name] = _(preset->get_name().c_str());
                row[cols.label] = label;
                row[cols.key] = preset->get_key();
            }
        }
    }
}

void PageToolbar::labelEdited()
{
    auto text = _text_page_label.get_text();
    if (auto page = _document->getPageManager().getSelected()) {
        page->setLabel(text.empty() ? nullptr : text.c_str());
        DocumentUndo::maybeDone(_document, "page-relabel", RC_("Undo", "Relabel Page"), INKSCAPE_ICON("tool-pages"));
    }
}

void PageToolbar::boxEdited(Gtk::Entry &entry)
{
    if (!_document || _blocker.pending()) return;
    auto guard = _blocker.block();
    auto const margin = &entry == &_text_page_margins;
    auto const field = margin ? PageInput::Field::Margin : PageInput::Field::Bleed;
    if (PageInput::apply(*_document, field, entry.get_text().raw()) == PageInput::Result::Invalid) {
        auto const message = _("Enter a length like 3 mm, a calculation like 1/8 in, or one to four sides like 3mm 2mm.");
        entry.add_css_class("error");
        entry.set_icon_from_icon_name("dialog-warning-symbolic", Gtk::Entry::IconPosition::SECONDARY);
        entry.set_icon_tooltip_text(message, Gtk::Entry::IconPosition::SECONDARY);
        gtk_accessible_update_state(GTK_ACCESSIBLE(entry.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                    GTK_ACCESSIBLE_INVALID_TRUE, -1);
        gtk_accessible_update_property(GTK_ACCESSIBLE(entry.gobj()), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, message, -1);
        entry.grab_focus();
        entry.select_region(0, -1);
        _desktop->messageStack()->flash(WARNING_MESSAGE, message);
        UI::announce_status(entry, message);
        return;
    }
    auto const page = _document->getPageManager().getSelected();
    if (margin) setMarginText(page);
    else _text_page_bleeds.set_text(page ? page->getBleedLabel() : "");
}

void PageToolbar::marginSideEdited(BoxSide side, UI::Widget::SpinButton const &entry)
{
    if (!_document || _blocker.pending()) return;
    auto guard = _blocker.block();
    // The spin has evaluated the expression. Its text may already be
    // hidden, and the displayed value has less precision than the result.
    PageInput::applyMarginSide(*_document, side, entry.get_value());
    setMarginText(_document->getPageManager().getSelected());
}

void PageToolbar::sizeChoose(const std::string &preset_key)
{
    if (auto preset = Extension::Template::get_any_preset(preset_key)) {
        auto &pm = _document->getPageManager();
        // The page orientation is a part of the toolbar widget, so we pass this
        // as a specially named pref, the extension can then decide to use it or not.
        auto p_rect = pm.getSelectedPageRect();
        std::string orient = p_rect.width() > p_rect.height() ? "land" : "port";

        auto page = pm.getSelected();
        preset->resize_to_template(_document, page, {
            {"orientation", orient},
        });
        if (page) {
            page->setSizeLabel(preset->get_name());
        }

        setSizeText();
        DocumentUndo::maybeDone(_document, "page-resize", RC_("Undo", "Resize Page"), INKSCAPE_ICON("tool-pages"));
    } else {
        // Page not found, i.e., "Custom" was selected or user is typing in.
        _entry_page_sizes->grab_focus();
    }
}

void PageToolbar::sizeChanged()
{
    if (!_document) return;
    auto const text = _entry_page_sizes->get_text();
    // Preset labels include parentheses. Unedited custom sizes display
    // only two decimals. Neither should resize a page on Enter.
    if (text == _displayed_size) return;
    auto const size = PageInput::parseSize(text.raw(), *_document->getDisplayUnit());
    if (!size) {
        auto const message = _("Enter a positive width and height, for example 15x10cm or (210mm + 6mm) x 297mm.");
        _entry_page_sizes->add_css_class("error");
        _entry_page_sizes->set_icon_from_icon_name("dialog-warning-symbolic", Gtk::Entry::IconPosition::PRIMARY);
        _entry_page_sizes->set_icon_tooltip_text(message, Gtk::Entry::IconPosition::PRIMARY);
        gtk_accessible_update_state(GTK_ACCESSIBLE(_entry_page_sizes->gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                    GTK_ACCESSIBLE_INVALID_TRUE, -1);
        gtk_accessible_update_property(GTK_ACCESSIBLE(_entry_page_sizes->gobj()), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                       message, -1);
        _entry_page_sizes->select_region(0, -1);
        _desktop->messageStack()->flash(WARNING_MESSAGE, message);
        UI::announce_status(*_entry_page_sizes, message);
        return;
    }
    _document->getPageManager().resizePage((*size)[Geom::X], (*size)[Geom::Y]);
    DocumentUndo::done(_document, RC_("Undo", "Set page size"), INKSCAPE_ICON("tool-pages"));
    setSizeText();
}

/**
 * Sets the label of the page to the text box
 */
void PageToolbar::setLabelText(SPPage *page)
{
    Glib::ustring label = page && page->label() ? page->label() : "";
    if (_text_page_label.get_text() != label) {
        _text_page_label.set_text(label);
    }
}

/**
 * Sets the size of the current page into the entry page size.
 */
void PageToolbar::setSizeText(SPPage *page, bool display_only)
{
    SearchCols cols;

    if (!page)
        page = _document->getPageManager().getSelected();

    auto label = _document->getPageManager().getSizeLabel(page);

    // If this is a known size in our list, add the size paren to it.
    for (auto &row : _sizes_search->children()) {
        if (label == row[cols.name].operator Glib::ustring().raw()) {
            label = label + " (" + row[cols.label] + ")";
            break;
        }
    }
    _displayed_size = label;
    _entry_page_sizes->set_text(label);

    // Orientation button
    auto box = page ? page->getDesktopRect() : *_document->preferredBounds();
    auto const icon = box.width() > box.height() ? "page-landscape" : "page-portrait";
    if (box.width() == box.height()) {
        _entry_page_sizes->unset_icon(Gtk::Entry::IconPosition::SECONDARY);
    } else {
        _entry_page_sizes->set_icon_from_icon_name(INKSCAPE_ICON(icon), Gtk::Entry::IconPosition::SECONDARY);
    }

    if (!display_only) {
        // The user has started editing the combo box; we set up a convenient initial state.
        // Select text if box is currently in focus.
        if (_entry_page_sizes->has_focus()) {
            _entry_page_sizes->select_region(0, -1);
        }
    }
}

void PageToolbar::setMarginText(SPPage *page)
{
    _text_page_margins.set_text(page ? page->getMarginLabel() : "");
    _text_page_margins.set_sensitive(true);
}

void PageToolbar::pagesChanged(SPPage *new_page)
{
    selectionChanged(_document->getPageManager().getSelected());
}

void PageToolbar::selectionChanged(SPPage *page)
{
    _page_modified.disconnect();
    auto &page_manager = _document->getPageManager();
    _text_page_label.set_tooltip_text(_("Page label"));

    // Set label widget content with page label.
    if (page) {
        _text_page_label.set_sensitive(true);
        _text_page_label.set_placeholder_text(page->getDefaultLabel());

        // TRANSLATORS: "%1" is replaced with the page we are on, and "%2" is the total number of pages.
        auto label = Glib::ustring::compose(_("%1/%2"), page->getPagePosition(), page_manager.getPageCount());
        _label_page_pos.set_label(label);

        _page_modified = page->connectModified([this] (SPObject *obj, unsigned flags) {
            if (auto page = cast<SPPage>(obj)) {
                // Make sure we don't 'select' on removal of the page
                if (flags & SP_OBJECT_MODIFIED_FLAG) {
                    selectionModified(page);
                }
            }
        });
    } else {
        _text_page_label.set_text("");
        _text_page_label.set_sensitive(false);
        _text_page_label.set_placeholder_text(_("Single Page Document"));
        _label_page_pos.set_label(_("1/-"));

        _page_modified = _document->connectModified([this] (unsigned) {
            selectionModified(nullptr);
        });
    }
    if (!page_manager.hasPrevPage() && !page_manager.hasNextPage()) {
        _sep1.set_visible(false);
        _label_page_pos.set_visible(false);
        _btn_page_backward.set_visible(false);
        _btn_page_foreward.set_visible(false);
        _btn_page_delete.set_visible(false);
        _btn_move_toggle.set_sensitive(false);
    } else {
        // Set the forward and backward button sensitivities
        _sep1.set_visible(true);
        _label_page_pos.set_visible(true);
        _btn_page_backward.set_visible(true);
        _btn_page_foreward.set_visible(true);
        _btn_page_backward.set_sensitive(page_manager.hasPrevPage());
        _btn_page_foreward.set_sensitive(page_manager.hasNextPage());
        _btn_page_delete.set_visible(true);
        _btn_move_toggle.set_sensitive(true);
    }
    selectionModified(page);
}

/**
 * Update all the elements that might have changed within a page
 */
void PageToolbar::selectionModified(SPPage *page)
{
    setLabelText(page);
    setMarginText(page);
    setSizeText(page);
}

} // namespace Inkscape::UI::Toolbar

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

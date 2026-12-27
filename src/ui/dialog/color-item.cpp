// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * @brief Color item used in palettes and swatches UI.
 */
/* Authors: PBS <pbs3141@gmail.com>
 * Copyright (C) 2022 PBS
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "color-item.h"

#include <glibmm/i18n.h>
#include <glibmm/markup.h>
#include <gdkmm/general.h>
#include <gtkmm/binlayout.h>
#include <gtkmm/button.h>
#include <gtkmm/dialog.h>
#include <gtkmm/dragsource.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/label.h>
#include <gtkmm/iconpaintable.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/popovermenu.h>
#include <gtkmm/snapshot.h>

#include "colors/color-set.h"
#include "colors/manager.h"
#include "colors/spaces/base.h"
#include "colors/document-colors.h"
#include "desktop.h"
#include "desktop-style.h"
#include "display/retained-samples.h"
#include "document.h"
#include "document-undo.h"
#include "gradient-chemistry.h"
#include "gradient-drag.h"
#include "message-context.h"
#include "message-stack.h"
#include "object/sp-image.h"
#include "object/weakptr.h"
#include "preferences.h"
#include "selection.h"
#include "actions/actions-tools.h"
#include "io/resource.h"
#include "style.h"
#include "ui/accessible-status.h"
#include "ui/containerize.h"
#include "ui/controller.h"
#include "ui/dialog-run.h"
#include "ui/dialog/dialog-base.h"
#include "ui/dialog/dialog-container.h"
#include "ui/icon-names.h"
#include "ui/snapshot-utils.h"
#include "ui/tools/tool-base.h"
#include "ui/widget/color-page.h"
#include "ui/widget/color-preview.h"
#include "ui/widget/gradient-editor.h"
#include "ui/util.h"
#include "util/value-utils.h"
#include "util/variant-visitor.h"
#include "colors/xml-color.h"
#include "spot-ink-name.h"

namespace Inkscape::UI::Dialog {
namespace {

char const *ink_stop_warning()
{
    return _("A swatch and its first stop disagree about this ink. In XML Editor, check the name, colour and tint on both.");
}

std::optional<SpotInk::Ink> swatch_ink(SPGradient *swatch)
{
    if (!swatch || !swatch->document || !swatch->isSolid() || !swatch->getId() ||
        swatch->document->getObjectById(swatch->getId()) != swatch) return {};
    return SpotInk::read(swatch->getRepr());
}

// Reuse the swatch picker's channel controls without its selection assignment,
// tint, opacity or canvas dropper. The draft is always the full-strength ink.
class InkDefinitionDialog final : public Gtk::Dialog
{
public:
    InkDefinitionDialog(DialogBase &panel, SPGradient *swatch, SpotInk::Ink const &ink)
        : Gtk::Dialog(_("Edit spot ink"), true)
        , _swatch(swatch)
        , _ink(ink)
    {
        using Colors::Space::Type;
        set_name("InkDefinitionDialog");
        auto body = get_content_area();
        body->set_margin(12);
        body->set_spacing(10);
        auto label = [body](Glib::ustring const &text) {
            auto result = Gtk::make_managed<Gtk::Label>(text);
            result->set_xalign(0);
            result->set_wrap();
            result->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            result->set_width_chars(42);
            result->set_max_width_chars(42);
            body->append(*result);
            return result;
        };
        auto const space = ink.alternate.getSpace();
        auto title = label(Glib::ustring::compose(_("%1 at full strength (%2)"), ink.name, space->getName()));
        title->add_css_class("heading");
        title->set_lines(2);
        title->set_ellipsize(Pango::EllipsizeMode::END);
        title->set_tooltip_text(title->get_text());
        auto scope = label(_("Changing this colour updates all tints of this ink in the document, "
                             "including gradient stops and pictures. Tint percentages stay the same."));
        scope->set_name("InkDefinitionScope");
        _preview.set_size_request(-1, 30);
        _preview.setStyle(UI::Widget::ColorPreview::Outlined);
        body->append(_preview);

        auto const type = space->getComponentType();
        auto const direct = type == Type::CMYK || type == Type::RGB;
        if (!direct) {
            label(Glib::ustring::compose(_("The RGB controls convert your edits back to %1."), space->getName()));
        }
        auto page = Gtk::make_managed<UI::Widget::ColorPage>(
            direct ? space : Colors::Manager::get().find(Type::RGB), _colors);
        page->show_expander(false);
        page->set_spinner_size_pattern("999.9%");
        body->append(*page);
        _message = label({});
        _message->set_visible(false);
        add_button(_("_Cancel"), Gtk::ResponseType::CANCEL);
        _apply = add_button(_("_Apply"), Gtk::ResponseType::APPLY);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(_apply->gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       title->gobj(), scope->gobj(), _message->gobj(), nullptr, -1);
        _colors->signal_changed.connect([this] {
            auto draft = colour();
            if (draft) _preview.setRgba32(draft->toRGBA());
            _apply->set_sensitive(_swatch && draft && changed(*draft));
        });
        _colors->set(ink.alternate);
        auto desktop = panel.getDesktop();
        _current = sigc::track_object([desktop, &panel, doc = swatch->document] {
            return panel.getDesktop() == desktop && desktop->getDocument() == doc;
        }, panel);
        _replaced = desktop->connectDocumentReplaced([this](auto, auto) { expire(); });
        _destroyed = desktop->connectDestroy([this](auto) { expire(); });
        signal_response().connect(sigc::mem_fun(*this, &InkDefinitionDialog::answer), false);
    }

private:
    std::optional<Colors::Color> colour() const
    {
        auto value = _colors->get();
        auto draft = value ? value->converted(_ink.alternate.getSpace()) : std::nullopt;
        if (!draft) return {};
        // An adjustment may scale every channel for display, even when only
        // one was edited. Restore an exact round trip through those controls.
        using Colors::Space::Type;
        auto const type = draft->getSpace()->getType();
        if (type == Type::CMYK || type == Type::RGB) {
            double const scale = type == Type::CMYK ? 100 : 255;
            for (unsigned i = 0; i < draft->getSpace()->getComponentCount(); ++i) {
                auto const old = _ink.alternate[i];
                if ((*draft)[i] == old * scale / scale) draft->set(i, old);
            }
        }
        return draft;
    }

    bool changed(Colors::Color const &draft) const
    {
        for (unsigned i = 0; i < draft.getSpace()->getComponentCount(); ++i) {
            if (draft[i] != _ink.alternate[i]) return true;
        }
        return false;
    }

    bool current_definition() const
    {
        auto const now = swatch_ink(_swatch.get());
        // The normal CSS spelling rounds channels and can hide an intervening edit.
        return now && now->name == _ink.name && now->tint == _ink.tint &&
               now->alternate.getSpace() == _ink.alternate.getSpace() &&
               now->alternate.getValues() == _ink.alternate.getValues();
    }

    void expire(bool conflicting_stop = false)
    {
        _swatch.reset();
        _apply->set_sensitive(false);
        _message->set_text(conflicting_stop ? ink_stop_warning() :
                           _("The ink or document changed. Cancel and reopen the swatch to edit it."));
        _message->set_visible();
        announce_status(*_apply, _message->get_text());
    }

    void answer(int response)
    {
        if (response != Gtk::ResponseType::APPLY) return;
        auto draft = colour();
        if (!draft || !changed(*draft)) return;
        auto doc = _swatch ? _swatch->document : nullptr;
        bool conflicting_stop = false;
        if (!doc || !_current() || !DocumentUndo::getUndoSensitive(doc) || !current_definition() ||
            !SpotInk::edit_definition(doc, _ink, *draft, &conflicting_stop)) {
            g_signal_stop_emission_by_name(gobj(), "response");
            expire(conflicting_stop);
            return;
        }
        DocumentUndo::done(doc, RC_("Undo", "Change spot ink colour"), INKSCAPE_ICON("swatches"));
    }

    SPWeakPtr<SPGradient> _swatch;
    SpotInk::Ink const _ink;
    std::shared_ptr<Colors::ColorSet> _colors = std::make_shared<Colors::ColorSet>(nullptr, false);
    UI::Widget::ColorPreview _preview;
    Gtk::Label *_message;
    Gtk::Button *_apply;
    sigc::slot<bool ()> _current;
    sigc::scoped_connection _replaced, _destroyed;
};

// A spot swatch routed through the ordinary style setter reaches GrDrag
// as a paint URL. At that point it would be reduced to an opaque colour.
bool assign_selected_stop(SPDesktop *desktop, SpotInk::Ink const &ink)
{
    auto tool = desktop->getTool();
    auto drag = tool ? tool->get_drag() : nullptr;
    using Result = GradientStopInkResult;
    auto result = Result::NotApplicable;
    if (drag && drag->hasSelection()) {
        std::vector<GradientStopHandle> handles;
        for (auto knot : drag->selected) {
            for (auto d : knot->draggables) {
                handles.push_back({d->item, d->point_type, d->point_i, d->fill_or_stroke});
            }
        }
        auto const previous = drag->local_change;
        drag->local_change = true;
        result = sp_gradient_assign_stop_ink(handles, ink);
        if (result != Result::Changed) drag->local_change = previous;
    } else if (auto editor = UI::Widget::GradientEditor::focused_ink_editor(desktop)) {
        result = editor->assign_stop_ink(ink);
    }
    switch (result) {
        case Result::NotApplicable:
            return false;
        case Result::Changed:
            DocumentUndo::done(desktop->getDocument(), RC_("Undo", "Assign spot ink to gradient stop"),
                               INKSCAPE_ICON("swatches"));
            break;
        case Result::Unchanged:
            break;
        case Result::Ambiguous:
            desktop->showNotice(_("Select a single gradient stop to apply a spot ink."));
            break;
        case Result::Unsupported:
            desktop->showNotice(_("This ink cannot be applied to the selected gradient stop."));
            break;
        case Result::Conflict:
            desktop->showNotice(_("This document already uses the same ink name with a different colour."));
            break;
    }
    return true;
}

// A picture has no SVG fill to change. Do not silently colour just the other
// members of a mixed selection or modify an external file.
bool assign_selected_picture(SPDesktop *desktop, SpotInk::Ink const &ink)
{
    auto selection = desktop->getSelection();
    auto image = cast<SPImage>(selection->singleItem());
    if (!image) {
        for (auto item : selection->items()) {
            if (!is<SPImage>(item)) continue;
            desktop->showNotice(_("Select one embedded grey picture to assign a spot ink."));
            return true;
        }
        return false;
    }
    using Result = RetainedSamples::Assignment;
    switch (RetainedSamples::assign_ink(*image, ink)) {
        case Result::Changed:
            DocumentUndo::done(desktop->getDocument(), RC_("Undo", "Assign spot ink to picture"),
                               INKSCAPE_ICON("swatches"));
            break;
        case Result::Unchanged:
            break;
        case Result::Linked:
            desktop->showNotice(_("Spot inks require an embedded picture. The linked picture was left unchanged."));
            break;
        case Result::InvalidSamples:
            desktop->showNotice(_("Choose a picture with its original 8-bit or 16-bit grey samples intact."));
            break;
        case Result::UnsupportedInk:
            desktop->showNotice(_("Choose a named spot ink. A 16-bit picture with transparency needs a CMYK ink definition."));
            break;
        case Result::Conflict:
            desktop->showNotice(_("This document already uses the same ink name with a different colour."));
            break;
    }
    return true;
}

bool assign_selected_ink(SPDesktop *desktop, SpotInk::Ink const &ink)
{
    return assign_selected_stop(desktop, ink) || assign_selected_picture(desktop, ink);
}

/// Get the "remove-color" image.
Glib::RefPtr<Gtk::IconPaintable> get_removecolor(int size)
{   
    static Glib::RefPtr<Gtk::IconPaintable> cached_icon;
    static int cached_size = 0;

    if (size > cached_size) {
        size *= 2; // step up 2x to avoid repeated redraws
        auto path = IO::Resource::get_path(IO::Resource::SYSTEM, IO::Resource::UIS, "resources", "remove-color.svg");
        auto icon = Gtk::IconPaintable::create(Gio::File::create_for_path(path.pointer()), size);
        if (icon) {
            cached_icon = std::move(icon);
            cached_size = size;
        } else {
            std::cerr << "Null icon for " << Glib::filename_to_utf8(path.pointer()) << std::endl;
        }

    }

    return cached_icon;
}

} // namespace

ColorItem::ColorItem(DialogBase *dialog)
    : dialog(dialog)
{
    data = PaintNone();
    pinned_default = true;
    add_css_class("paint-none");
    description = C_("Paint", "None");
    color_id = "none";
    common_setup();
}

ColorItem::ColorItem(Colors::Color color, DialogBase *dialog, bool spot, double spot_tint)
    : dialog(dialog)
    , spot(spot)
    , spot_tint(spot_tint)
{
    description = color.getName();
    color_id = color_to_id(color);
    if (spot) {
        tooltip = _("Spot ink: applied as a linked document swatch");
    }
    data = std::move(color);
    common_setup();
}

ColorItem::ColorItem(SPGradient *gradient, DialogBase *dialog)
    : dialog(dialog)
{
    data = GradientData{gradient};
    description = gradient->defaultLabel();
    color_id = gradient->getId();

    gradient->connectRelease(sigc::track_object([this] (SPObject*) {
        std::get<GradientData>(data).gradient = nullptr;
    }, *this));

    gradient->connectModified(sigc::track_object([this] (SPObject *obj, unsigned flags) {
        if (flags & (SP_OBJECT_STYLE_MODIFIED_FLAG | SP_OBJECT_CHILD_MODIFIED_FLAG)) {
            queue_draw();
        }
        description = obj->defaultLabel();
        if (get_focusable()) {
            set_tooltip_text(description);
            gtk_accessible_update_property(GTK_ACCESSIBLE(gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, description.c_str(), -1);
        }
        _signal_modified.emit();
        if (is_pinned() != was_grad_pinned) {
            was_grad_pinned = is_pinned();
            _signal_pinned.emit();
        }
    }, *this));

    was_grad_pinned = is_pinned();
    common_setup();
    if (gradient->isSolid() && is_spot()) {
        set_focusable(true);
        set_focus_on_click(false);
        auto keys = Gtk::EventControllerKey::create();
        keys->signal_key_pressed().connect([this](unsigned key, unsigned, Gdk::ModifierType state) {
            if (key != GDK_KEY_Menu && !(key == GDK_KEY_F10 && Controller::has_flag(state, Gdk::ModifierType::SHIFT_MASK))) {
                return false;
            }
            if (!this->dialog || !this->dialog->getDesktop()) return false;
            on_rightclick();
            return true;
        }, false);
        add_controller(keys);
        gtk_accessible_update_property(GTK_ACCESSIBLE(gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, description.c_str(),
                                       GTK_ACCESSIBLE_PROPERTY_KEY_SHORTCUTS, "Shift+F10", -1);
    }
}

ColorItem::ColorItem(Glib::ustring name)
    : description(std::move(name))
{
    bool group = !description.empty();
    set_name("ColorItem");
    set_tooltip_text(description);
    color_id = "-";
    add_css_class(group ? "group" : "filler");
}

ColorItem::~ColorItem() = default;

bool ColorItem::is_group() const {
    return !dialog && color_id == "-" && !description.empty();
}

bool ColorItem::is_spot() const
{
    if (spot) {
        return true;
    }
    if (auto const graddata = std::get_if<GradientData>(&data); graddata && graddata->gradient) {
        return SpotInk::read(graddata->gradient->getRepr()).has_value();
    }
    return false;
}

bool ColorItem::is_filler() const {
    return !dialog && color_id == "-" && description.empty();
}

void ColorItem::common_setup()
{
    containerize(*this);
    set_layout_manager(Gtk::BinLayout::create());
    set_name("ColorItem");
    set_tooltip_text(description + (tooltip.empty() ? tooltip : "\n" + tooltip));

    auto const drag = Gtk::DragSource::create();
    drag->set_button(1); // left
    drag->set_actions(Gdk::DragAction::MOVE | Gdk::DragAction::COPY);
    drag->signal_prepare().connect([this](auto &&...) { return on_drag_prepare(); }, false); // before
    drag->signal_drag_begin().connect([this, &drag = *drag](auto &&...) { on_drag_begin(drag); });
    add_controller(drag);

    auto const motion = Gtk::EventControllerMotion::create();
    motion->set_propagation_phase(Gtk::PropagationPhase::TARGET);
    motion->signal_enter().connect([this](auto &&...) { on_motion_enter(); });
    motion->signal_leave().connect([this](auto &&...) { on_motion_leave(); });
    add_controller(motion);

    auto const click = Gtk::GestureClick::create();
    click->set_button(0); // any
    click->signal_pressed().connect(Controller::use_state([this](auto& controller, auto &&...) { return on_click_pressed(controller); }, *click));
    click->signal_released().connect(Controller::use_state([this](auto& controller, auto &&...) { return on_click_released(controller); }, *click));
    add_controller(click);
}

void ColorItem::set_pinned_pref(const std::string &path)
{
    pinned_pref = path + "/pinned/" + color_id;
}

void ColorItem::draw_color(Glib::RefPtr<Gtk::Snapshot> const &snapshot, int w, int h) const
{
    std::visit(VariantVisitor{
    [&] (Undefined) {
        // there's no color to paint; indicate clearly that there is nothing to select:
        auto y = h / 2;
        auto width = w / 4;
        auto x = (w - width) / 2;
        auto fg = ::get_color(*this);
        fg.alpha = 0.5;
        gtk_snapshot_append_color(snapshot->gobj(), &fg, pass_in(Geom::IntRect::from_xywh(x, y, width, 1)));
    },
    [&] (PaintNone) {
        if (auto const icon = get_removecolor(w * get_scale_factor())) {
            icon->snapshot(snapshot, w, h);
        }
    },
    [&] (Colors::Color const &data) {
        // PROOF: a tint swatch of a spot ink shows its tinted colour.
        auto preview = spot && spot_tint < 1.0 ? SpotInk::display_color(data, spot_tint) : data;
        if (!spot && dialog && dialog->getDesktop())
            preview = Colors::DocumentColors::interpret(dialog->getDesktop()->getDocument(), preview);
        auto const col = to_gtk(preview);
        // there's no way to query background color to check if a color item stands out,
        // so we apply faint outline to let users make out color shapes blending with a background
        auto const fg = ::get_color(*this);
        constexpr float blend = 0.07;
        auto const blended = GdkRGBA(
            fg.red   * blend + col.red   * (1 - blend),
            fg.green * blend + col.green * (1 - blend),
            fg.blue  * blend + col.blue  * (1 - blend),
            1
        );
        gtk_snapshot_append_color(snapshot->gobj(), &blended, pass_in(Geom::IntRect::from_xywh(0, 0, w, h)));
        gtk_snapshot_append_color(snapshot->gobj(), &col, pass_in(Geom::IntRect::from_xywh(1, 1, w - 2, h - 2)));
    },
    [&] (GradientData data) {
        // Gradient pointer may be null if the gradient was destroyed.
        auto grad = data.gradient;
        if (!grad) {
            return;
        }

        auto checkerboard = create_checkerboard_node(Geom::IntRect::from_xywh(0, 0, w, h));
        gtk_snapshot_append_node(snapshot->gobj(), checkerboard.get());

        auto const stops = createPreviewStops(grad);
        gtk_snapshot_append_linear_gradient(
            snapshot->gobj(),
            pass_in(Geom::IntRect::from_xywh(0, 0, w, h)),
            pass_in(Geom::IntPoint{}),
            pass_in(Geom::IntPoint{w, 0}),
            stops.data(),
            stops.size()
        );
    }}, data);
}

void ColorItem::snapshot_vfunc(Glib::RefPtr<Gtk::Snapshot> const &snapshot)
{
    int w = get_width();
    int h = get_height();

    draw_color(snapshot, w, h);
    if (gtk_widget_has_visible_focus(gobj()) && w > 4 && h > 4) {
        auto outline = [&](int p, GdkRGBA const &c) {
            auto const box = pass_in(Geom::IntRect::from_xywh(p, p, w - 2 * p, h - 2 * p));
            GskRoundedRect border;
            gsk_rounded_rect_init_from_rect(&border, box, 0);
            float const widths[] = {1, 1, 1, 1};
            GdkRGBA const colours[] = {c, c, c, c};
            gtk_snapshot_append_border(snapshot->gobj(), &border, widths, colours);
        };
        outline(0, {0, 0, 0, 1});
        outline(1, {0, 1, 1, 1});
    }

    // PROOF: spot-ink marker, a white corner triangle with a dot (as in Illustrator).
    if (is_spot()) {
        auto const s = std::min(w, h) * 0.5;
        auto builder = gsk_path_builder_new();
        gsk_path_builder_move_to(builder, w, h - s);
        gsk_path_builder_line_to(builder, w, h);
        gsk_path_builder_line_to(builder, w - s, h);
        gsk_path_builder_close(builder);
        auto triangle = gsk_path_builder_free_to_path(builder);
        auto const white = GdkRGBA{1, 1, 1, 0.95};
        gtk_snapshot_append_fill(snapshot->gobj(), triangle, GSK_FILL_RULE_WINDING, &white);
        gsk_path_unref(triangle);

        builder = gsk_path_builder_new();
        gsk_path_builder_add_circle(builder, pass_in(Geom::Point(w - s * 0.3, h - s * 0.3)), s * 0.12);
        auto dot = gsk_path_builder_free_to_path(builder);
        auto const black = GdkRGBA{0, 0, 0, 0.9};
        gtk_snapshot_append_fill(snapshot->gobj(), dot, GSK_FILL_RULE_WINDING, &black);
        gsk_path_unref(dot);
    }

    // Draw fill/stroke indicators.
    if (is_fill || is_stroke) {
        double const lightness = Colors::get_perceptual_lightness(getColor());
        auto [grey, alpha] = Colors::get_contrasting_color(lightness);
        auto col = GdkRGBA(grey, grey, grey, alpha);

        // Scale so that the square -1...1 is the biggest possible square centred in the widget.
        auto minwh = std::min(w, h);
        snapshot->save();
        gtk_snapshot_translate(snapshot->gobj(), pass_in(Geom::Point(w - minwh, h - minwh) / 2));
        snapshot->scale(minwh / 2.0, minwh / 2.0);
        gtk_snapshot_translate(snapshot->gobj(), pass_in(Geom::IntPoint(1, 1)));

        if (is_fill) {
            static auto const path = [] {
                auto builder = gsk_path_builder_new();
                gsk_path_builder_add_circle(builder, pass_in(Geom::Point{}), 0.35);
                return gsk_path_builder_free_to_path(builder);
            }();
            gtk_snapshot_append_fill(snapshot->gobj(), path, GSK_FILL_RULE_EVEN_ODD, &col);
        }

        if (is_stroke) {
            static auto const path = [] {
                auto builder = gsk_path_builder_new();
                gsk_path_builder_add_circle(builder, pass_in(Geom::Point{}), 0.65);
                gsk_path_builder_add_circle(builder, pass_in(Geom::Point{}), 0.5);
                return gsk_path_builder_free_to_path(builder);
            }();
            gtk_snapshot_append_fill(snapshot->gobj(), path, GSK_FILL_RULE_EVEN_ODD, &col);
        }

        snapshot->restore();
    }
}

void ColorItem::on_motion_enter()
{
    assert(dialog);

    mouse_inside = true;
    if (auto desktop = dialog->getDesktop()) {
        auto tool = desktop->getTool();
        auto drag = tool ? tool->get_drag() : nullptr;
        if (is_spot()) {
            auto hint = [&](char const *action) {
                // GTK's text tooltip takes the name literally, including '&' and '<'.
                set_tooltip_text(description + "\n" + action);
                desktop->tipsMessageContext()->set(Inkscape::INFORMATION_MESSAGE,
                    Glib::Markup::escape_text(action).c_str());
            };
            auto stop_hint = [&](std::optional<PaintTarget> target) {
                if (!target) return hint(_("Select a single gradient stop."));
                hint(*target == FOR_STROKE ? _("Assign ink to the selected stroke gradient stop")
                                           : _("Assign ink to the selected fill gradient stop"));
            };
            if (drag && drag->hasSelection()) {
                if (drag->singleSelectedDraggerNumDraggables() &&
                    drag->singleSelectedDraggerSingleDraggableType() < POINT_MG_CORNER) {
                    if (drag->selected.size() == 1 && drag->singleSelectedDraggerNumDraggables() == 1) {
                        return stop_hint((*drag->selected.begin())->draggables.front()->fill_or_stroke);
                    }
                    return hint(_("Assign ink to a single gradient stop"));
                }
            } else if (auto editor = UI::Widget::GradientEditor::focused_ink_editor(desktop)) {
                return stop_hint(editor->ink_paint());
            }
            if (is<SPImage>(desktop->getSelection()->singleItem())) {
                return hint(_("Assign ink to an embedded grey picture"));
            }
            for (auto item : desktop->getSelection()->items()) {
                if (is<SPImage>(item)) return hint(_("Select one embedded grey picture."));
            }
            set_tooltip_text(description + "\n" + _("Set fill to this spot ink"));
        }
        auto msg = Glib::ustring::compose(_("Color: <b>%1</b>; <b>Click</b> to set fill, <b>Shift+click</b> to set stroke"),
                                          Glib::Markup::escape_text(description));
        desktop->tipsMessageContext()->set(Inkscape::INFORMATION_MESSAGE, msg.c_str());
    }
}

void ColorItem::on_motion_leave()
{
    assert(dialog);

    mouse_inside = false;
    set_tooltip_text(description + (tooltip.empty() ? tooltip : "\n" + tooltip));
    if (auto desktop = dialog->getDesktop()) {
        desktop->tipsMessageContext()->clear();
    }
}

Gtk::EventSequenceState ColorItem::on_click_pressed(Gtk::GestureClick const &click)
{
    assert(dialog);

    if (click.get_current_button() == 3) {
        on_rightclick();
        return Gtk::EventSequenceState::CLAIMED;
    }
    // Return true necessary to avoid stealing the canvas focus.
    return Gtk::EventSequenceState::CLAIMED;
}

Gtk::EventSequenceState ColorItem::on_click_released(Gtk::GestureClick const &click)
{
    assert(dialog);

    auto const button = click.get_current_button();
    if (mouse_inside && (button == 1 || button == 2)) {
        auto const state = click.get_current_event_state();
        auto const stroke = button == 2 || Controller::has_flag(state, Gdk::ModifierType::SHIFT_MASK);
        on_click(stroke);
        return Gtk::EventSequenceState::CLAIMED;
    }
    return Gtk::EventSequenceState::NONE;
}

void ColorItem::on_click(bool stroke)
{
    assert(dialog);

    auto desktop = dialog->getDesktop();
    if (!desktop) return;

    auto attr_name = stroke ? "stroke" : "fill";
    auto css = std::unique_ptr<SPCSSAttr, void(*)(SPCSSAttr*)>(sp_repr_css_attr_new(), [] (auto p) {sp_repr_css_attr_unref(p);});

    std::optional<Inkscape::Util::Internal::ContextString> description;
    if (is_paint_none()) {
        sp_repr_css_set_property(css.get(), attr_name, "none");
        description = stroke ? RC_("Undo", "Set stroke color to none") : RC_("Undo", "Set fill color to none");
    } else if (auto const color = std::get_if<Colors::Color>(&data); color && spot) {
        // PROOF: link to the ink's document swatch, creating it on first use.
        auto name = color->getName().empty() ? std::string(_("Unnamed ink")) : color->getName();
        auto const ink = SpotInk::Ink{name, *color, spot_tint};
        if (!stroke && assign_selected_ink(desktop, ink)) return;
        auto id = SpotInk::ensure(desktop->getDocument(), ink);
        sp_repr_css_set_property_string(css.get(), attr_name, "url(#" + id + ")");
        description = stroke ? RC_("Undo", "Set stroke to spot ink") : RC_("Undo", "Set fill to spot ink");
    } else if (auto const color = std::get_if<Colors::Color>(&data)) {
        sp_repr_css_set_property_string(css.get(), attr_name, color->toString());
        description = stroke ? RC_("Undo", "Set stroke color from swatch") : RC_("Undo", "Set fill color from swatch");
    } else if (auto const graddata = std::get_if<GradientData>(&data)) {
        auto grad = graddata->gradient;
        if (!grad) return;
        if (!stroke && grad->isSolid()) {
            if (auto ink = SpotInk::read(grad->getRepr()); ink && assign_selected_ink(desktop, *ink)) return;
        }
        auto colorspec = "url(#" + Glib::ustring(grad->getId()) + ")";
        sp_repr_css_set_property(css.get(), attr_name, colorspec.c_str());
        description = stroke ? RC_("Undo", "Set stroke color from swatch") : RC_("Undo", "Set fill color from swatch");
    }

    sp_desktop_set_style(desktop, css.get());

    DocumentUndo::done(desktop->getDocument(), *description, INKSCAPE_ICON("swatches"));
}

void ColorItem::on_rightclick()
{
    // Only re/insert actions on click, not in ctor, to avoid performance hit on rebuilding palette
    auto const main_actions = Gio::SimpleActionGroup::create();
    main_actions->add_action("set-fill"  , sigc::mem_fun(*this, &ColorItem::action_set_fill  ));
    main_actions->add_action("set-stroke", sigc::mem_fun(*this, &ColorItem::action_set_stroke));
    main_actions->add_action("delete"    , sigc::mem_fun(*this, &ColorItem::action_delete    ));
    main_actions->add_action("edit"      , sigc::mem_fun(*this, &ColorItem::action_edit      ));
    main_actions->add_action("toggle-pin", sigc::mem_fun(*this, &ColorItem::action_toggle_pin));
    insert_action_group("color-item", main_actions);

    auto const menu = Gio::Menu::create();

    // TRANSLATORS: An item in context menu on a colour in the swatches
    menu->append(_("Set Fill"), "color-item.set-fill");
    menu->append(_("Set Stroke"), "color-item.set-stroke");

    auto section = menu;

    if (auto const graddata = std::get_if<GradientData>(&data)) {
        section = Gio::Menu::create();
        menu->append_section(section);
        section->append(_("Delete" ), "color-item.delete");
        section->append(_("Edit..."), "color-item.edit");
        section = Gio::Menu::create();
        menu->append_section(section);
    }

    section->append(is_pinned() ? _("Unpin Color") : _("Pin Color"), "color-item.toggle-pin");

    // If document has gradients, add Convert section w/ actions to convert them to swatches.
    auto grad_names = std::vector<Glib::ustring>{};
    for (auto const obj : dialog->getDesktop()->getDocument()->getResourceList("gradient")) {
        auto const grad = static_cast<SPGradient *>(obj);
        if (grad->hasStops() && !grad->isSwatch()) {
            grad_names.emplace_back(grad->getId());
        }
    }
    if (!grad_names.empty()) {
        auto const convert_actions = Gio::SimpleActionGroup::create();
        auto const convert_submenu = Gio::Menu::create();

        std::sort(grad_names.begin(), grad_names.end());
        for (auto const &name: grad_names) {
            convert_actions->add_action(name, sigc::bind(sigc::mem_fun(*this, &ColorItem::action_convert), name));
            convert_submenu->append(name, "color-item-convert." + name);
        }

        insert_action_group("color-item-convert", convert_actions);

        section = Gio::Menu::create();
        section->append_submenu(_("Convert"), convert_submenu);
        menu->append_section(section);
    }


    if (_popover) {
        _popover->unparent();
    }

    _popover = std::make_unique<Gtk::PopoverMenu>(menu, Gtk::PopoverMenu::Flags::NESTED);
    _popover->set_parent(*this);

    _popover->popup();
}

void ColorItem::action_set_fill()
{
    on_click(false);
}

void ColorItem::action_set_stroke()
{
    on_click(true);
}

void ColorItem::action_delete()
{
    auto const grad = std::get<GradientData>(data).gradient;
    auto const desktop = dialog ? dialog->getDesktop() : nullptr;
    if (grad && grad->getId() && desktop && desktop->doc() == grad->document) {
        sp_gradient_unset_swatch(desktop, grad->getId());
    }
}

bool ColorItem::edit_ink()
{
    auto graddata = std::get_if<GradientData>(&data);
    auto swatch = graddata ? graddata->gradient : nullptr;
    auto desktop = dialog ? dialog->getDesktop() : nullptr;
    if (!swatch || !desktop || desktop->getDocument() != swatch->document) return false;
    bool conflicting_stop = false;
    auto ink = swatch_ink(swatch);
    if (!ink) return false;
    bool const allowed = SpotInk::can_edit_definition(swatch->document, *ink, &conflicting_stop);
    if (conflicting_stop) {
        if (_popover) _popover->popdown();
        desktop->messageStack()->flash(WARNING_MESSAGE, ink_stop_warning());
        announce_status(*this, ink_stop_warning());
        return true;
    }
    if (!allowed) return false;

    auto editor = std::make_unique<InkDefinitionDialog>(*dialog, swatch, *ink);
    if (_popover) _popover->popdown();
    dialog_show_modal_and_selfdestruct(std::move(editor), get_root());
    return true;
}

void ColorItem::action_edit()
{
    auto const graddata = std::get_if<GradientData>(&data);
    auto const grad = graddata ? graddata->gradient : nullptr;
    auto desktop = dialog ? dialog->getDesktop() : nullptr;
    if (!grad || !desktop || desktop->getDocument() != grad->document || edit_ink()) return;

    auto selection = desktop->getSelection();
    auto items = selection->items_vector();

    if (!items.empty()) {
        auto query = SPStyle(desktop->doc());
        int result = objects_query_fillstroke(items, &query, true);
        if (result == QUERY_STYLE_MULTIPLE_SAME || result == QUERY_STYLE_SINGLE) {
            if (query.fill.isPaintserver()) {
                if (cast<SPGradient>(query.getFillPaintServer()) == grad) {
                    desktop->getContainer()->new_dialog("FillStroke");
                    return;
                }
            }
        }
    }

    // Otherwise, invoke the gradient tool.
    set_active_tool(desktop, "Gradient");
}

void ColorItem::action_toggle_pin()
{
    if (auto const graddata = std::get_if<GradientData>(&data)) {
        auto const grad = graddata->gradient;
        if (!grad) return;

        grad->setPinned(!is_pinned());
        DocumentUndo::done(grad->document, is_pinned() ? RC_("Undo", "Pin swatch") : RC_("Undo", "Unpin swatch"), INKSCAPE_ICON("color-gradient"));
    } else {
        Inkscape::Preferences::get()->setBool(pinned_pref, !is_pinned());
    }
}

void ColorItem::action_convert(Glib::ustring const &name)
{
    // This will not be needed until next menu
    remove_action_group("color-item-convert");

    auto const doc = dialog->getDesktop()->getDocument();
    auto const resources = doc->getResourceList("gradient");
    auto const it = std::find_if(resources.cbegin(), resources.cend(),
                                 [&](auto &_){ return _->getId() == name; });
    if (it == resources.cend()) return;

    auto const grad = static_cast<SPGradient *>(*it);
    grad->setSwatch();
    DocumentUndo::done(doc, RC_("Undo", "Add gradient stop"), INKSCAPE_ICON("color-gradient"));
}

Glib::RefPtr<Gdk::ContentProvider> ColorItem::on_drag_prepare()
{
    if (!dialog) return {};

    Colors::Paint paint;
    if (!is_paint_none()) {
        paint = getColor();
    }

    return Gdk::ContentProvider::create(Util::GlibValue::create<Colors::Paint>(std::move(paint)));
}

void ColorItem::on_drag_begin(Gtk::DragSource &source)
{
    constexpr int w = 32;
    constexpr int h = 24;

    auto snapshot = Gtk::Snapshot::create();
    draw_color(snapshot, w, h);
    source.set_icon(snapshot->to_paintable(), 0, 0);
}

void ColorItem::set_fill(bool b)
{
    is_fill = b;
    queue_draw();
}

void ColorItem::set_stroke(bool b)
{
    is_stroke = b;
    queue_draw();
}

bool ColorItem::is_pinned() const
{
    if (auto const graddata = std::get_if<GradientData>(&data)) {
        auto const grad = graddata->gradient;
        return grad && grad->isPinned();
    } else {
        return Inkscape::Preferences::get()->getBool(pinned_pref, pinned_default);
    }
}

/**
 * Return the average color for this color item. If none, returns white
 * but if a gradient an average of the gradient in RGB is returned.
 */
Colors::Color ColorItem::getColor() const
{
    return std::visit(VariantVisitor{
    [] (Undefined) {
        assert(false);
        return Colors::Color{0xffffffff};
    },
    [] (PaintNone) {
        return Colors::Color(0xffffffff);
    },
    [] (Colors::Color const &color) {
        return color;
    },
    [] (GradientData graddata) {
        auto grad = graddata.gradient;
        if (!grad) {
            return Color{0x0};
        }
        auto color = grad->getPreviewAverageColor();
        color.setName(grad->getId());
        return color;
    }}, data);
}

bool ColorItem::is_paint_none() const {
    return std::holds_alternative<PaintNone>(data);
}

} // namespace Inkscape::UI::Dialog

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

// SPDX-License-Identifier: GPL-2.0-or-later
#include "fill-stroke-controls.h"

#include <cmath>
#include <algorithm>
#include <format>
#include <variant>
#include <glibmm/main.h>
#include <glibmm/i18n.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/popover.h>
#include <gtkmm/stylecontext.h>

#include "desktop.h"
#include "desktop-style.h"
#include "colors/document-cms.h"
#include "colors/document-colors.h"
#include "colors/spaces/cms.h"
#include "document.h"
#include "document-undo.h"
#include "gradient-chemistry.h"
#include "gradient-drag.h"
#include "object/sp-defs.h"
#include "object/sp-gradient.h"
#include "object/sp-item-group.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-mesh-gradient.h"
#include "object/sp-radial-gradient.h"
#include "object/sp-stop.h"
#include "object/weakptr.h"
#include "selection.h"
#include "spot-ink.h"
#include "style.h"
#include "svg/css-ostringstream.h"
#include "ui/controller.h"
#include "ui/icon-names.h"
#include "ui/tools/tool-base.h"
#include "ui/tools/text-tool.h"
#include "ui/widget/canvas.h"
#include "ui/widget/creation-paint.h"
#include "ui/widget/creation-pattern.h"
#include "ui/widget/paint-switch.h"
#include "ui/widget/selection-paint.h"
#include "util/object-renderer.h"
#include "util/scope_exit.h"
#include "util/units.h"
#include "xml/document.h"
#include "xml/href-attribute-helper.h"
#include "xml/node.h"
#include "xml/sp-css-attr.h"

namespace Inkscape::UI::Widget {
namespace {
// A tile is as large as a tool's icon and the pair a little larger than one tool, as in
// Illustrator (Illustrator_reference/size_reference.png: 18 px tiles, 28 px the pair).
constexpr int tile = 20;
constexpr int overlap = 10;  // how far the stroke's tile lies down and right of the fill's
constexpr double band = 5;   // width of the stroke tile's ring
// Over the tiles, the default paints at the left and swap at the right, 12 px as in Illustrator;
// under them, the paint kinds: 8 px squares 2 px apart. Nothing is wider than the tile pair, so
// the tools column keeps its width (the owner, 2026-10-20: three buttons in a row widened it).
constexpr int glyph = 12;
constexpr int kind = 10;                         // a paint kind's square and the gap after it
constexpr int above = glyph + 2;                 // where the tiles start
constexpr int below = above + tile + overlap + 4; // where the paint kinds start

// Square corners, as Illustrator's tiles (the owner, 2026-10-20: "rounded corners look weird").
void square(Cairo::RefPtr<Cairo::Context> const &cr, double x, double y, double w, double h)
{
    cr->rectangle(x, y, w, h);
}

void rgba(Cairo::RefPtr<Cairo::Context> const &cr, uint32_t c)
{
    cr->set_source_rgba((c >> 24) / 255.0, ((c >> 16) & 255) / 255.0,
                        ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
}

// Object-level commands must not repaint an entire text story or gradient
// when the user is editing a range of letters or a stop.
bool editing_part(SPDesktop *desktop)
{
    auto *tool = desktop->getTool();
    if (auto *text = dynamic_cast<Tools::TextTool *>(tool);
        text && text->textItem() && text->text_sel_start != text->text_sel_end) return true;
    auto *drag = tool ? tool->get_drag() : nullptr;
    return drag && drag->hasSelection();
}

bool valid_space(SPDocument *doc, Colors::Color const &color)
{
    auto const space = color.getSpace();
    return space && (space->getType() != Colors::Space::Type::CMS ||
                     doc->getDocumentCMS().getSpace(space->getName()) == space);
}

struct Ramp
{
    struct Stop {
        float offset;
        Colors::Color color;
        std::string midpoint;
        std::optional<SpotInk::Ink> ink;
    };
    bool radial;
    SPGradientSpread spread;
    std::string method;
    std::vector<Stop> stops;

    static std::optional<Ramp> capture(SPGradient &paint, SPGradient &vector)
    {
        if (!is<SPLinearGradient>(&paint) && !is<SPRadialGradient>(&paint)) return {};
        auto const method = vector.getRepr()->attribute("proof:gradient-method");
        Ramp ramp{is<SPRadialGradient>(&paint), paint.fetchSpread(), method ? method : "", {}};
        for (auto *stop = vector.getFirstStop(); stop; stop = stop->getNextStop()) {
            auto *node = stop->getRepr();
            auto const midpoint = node->attribute("proof:gradient-midpoint");
            auto ink = SpotInk::read(node);
            if ((node->attribute("proof:ink") && !ink) || !std::isfinite(stop->offset)) return {};
            ramp.stops.push_back({stop->offset, stop->getColor(), midpoint ? midpoint : "", std::move(ink)});
        }
        if (ramp.stops.size() < 2) return {};
        return ramp;
    }

    bool valid(SPDocument *doc) const
    {
        return std::all_of(stops.begin(), stops.end(), [doc](auto const &stop) {
            return valid_space(doc, stop.color) && (!stop.ink || !SpotInk::conflicts(doc, *stop.ink));
        });
    }

    // The previous vector may have been collected when None removed its
    // last user. Recreate its stops without reviving the old id or geometry.
    SPGradient *make_vector(SPDocument *doc) const
    {
        auto *xml = doc->getReprDoc();
        auto *defs = doc->getDefs()->getRepr();
        auto *vector = xml->createElement("svg:linearGradient");
        auto const id = doc->generate_unique_id("linearGradient");
        vector->setAttribute("id", id);
        vector->setAttribute("inkscape:collect", "always");
        if (!method.empty()) vector->setAttribute("proof:gradient-method", method);
        for (auto const &stop : stops) {
            auto *node = xml->createElement("svg:stop");
            node->setAttribute("offset", std::format("{}", stop.offset));
            node->setAttribute("style", std::format("stop-color:{};stop-opacity:{:.10g}",
                                                   stop.color.toString(false), stop.color.getOpacity()));
            if (!stop.midpoint.empty()) node->setAttribute("proof:gradient-midpoint", stop.midpoint);
            if (stop.ink) SpotInk::write(node, *stop.ink, SpotInk::TintMatch::Precise);
            vector->appendChild(node);
            GC::release(node);
        }
        defs->appendChild(vector);
        GC::release(vector);
        return cast<SPGradient>(doc->getObjectByRepr(vector));
    }

    void apply(SPDocument *doc, std::vector<SPItem *> const &items, bool fill, SPGradient *shared = nullptr) const
    {
        auto *vector = shared ? shared : make_vector(doc);
        if (!vector) return;
        auto const id = std::string(vector->getId());
        auto *xml = doc->getReprDoc();
        auto *defs = doc->getDefs()->getRepr();
        for (auto *item : items) {
            auto *node = xml->createElement(radial ? "svg:radialGradient" : "svg:linearGradient");
            node->setAttribute("inkscape:collect", "always");
            setHrefAttribute(*node, "#" + id);
            if (spread == SP_GRADIENT_SPREAD_REFLECT) node->setAttribute("spreadMethod", "reflect");
            if (spread == SP_GRADIENT_SPREAD_REPEAT) node->setAttribute("spreadMethod", "repeat");
            defs->appendChild(node);
            GC::release(node);
            auto *placed = cast<SPGradient>(doc->getObjectByRepr(node));
            // Measure the bounds with the stroke present. An unpainted line
            // alone can have zero width and make a radial fit singular.
            node->setAttribute("gradientUnits", "userSpaceOnUse");
            sp_style_set_property_url(item, fill ? "fill" : "stroke", placed, true);
            doc->ensureUpToDate();
            auto const box = item->visualBounds();
            if (box && box->width() > 0 && box->height() > 0) sp_gradient_reset_to_userspace(placed, item);
        }
    }
};

// A drawing default belongs to this view and this document. It must
// never put a document-local paint URL into a persistent tool style.
struct DrawingGradient
{
    Ramp ramp;
    SPWeakPtr<SPGradient> vector;

    SPGradient *live_vector(SPDocument *doc) const
    {
        if (!vector || vector->document != doc) return nullptr;
        auto id = vector->getAttribute("id");
        return id && doc->getObjectById(id) == vector.get() && vector->hasStops() ? vector.get() : nullptr;
    }

    std::optional<Ramp> current(SPDocument *doc) const
    {
        if (!ramp.valid(doc)) return {};
        auto live = live_vector(doc);
        if (!live) return ramp;
        auto now = Ramp::capture(*live, *live);
        if (!now || !now->valid(doc)) return {};
        now->radial = ramp.radial;
        now->spread = ramp.spread;
        return now;
    }

    void apply(SPItem *item, bool fill)
    {
        auto doc = item->document;
        auto value = current(doc);
        if (!value) return;
        if (!live_vector(doc)) vector = value->make_vector(doc);
        if (vector) value->apply(doc, {item}, fill, vector.get());
    }
};

struct DrawingMesh
{
    // Choosing Mesh creates a fresh grid. A missing named mesh is never
    // interchangeable with that choice, even if its id has been reused.
    bool fresh;
    SPWeakPtr<SPMeshGradient> source;
    SPWeakPtr<SPGradient> array;

    bool valid(SPDocument *doc) const
    {
        if (fresh) return true;
        if (!source || !array || source->document != doc || array->document != doc) return false;
        auto id = source->getAttribute("id");
        return id && doc->getObjectById(id) == source.get() && source->getArray() == array.get();
    }

    void apply(SPItem *item, bool fill) const
    {
        if (!valid(item->document)) return;
        // A tool can start from stroke:none. The mesh helper sees the
        // pre-paint box. Allow for the full pen once the outline exists.
        auto before = fill ? Geom::OptRect{} : item->visualBounds();
        if (!sp_item_apply_mesh(item, source.get(), item->document, fill ? FILL : STROKE) || !before) return;
        item->document->ensureUpToDate();
        auto after = item->visualBounds();
        auto placed = cast<SPMeshGradient>(item->style->getStrokePaintServer());
        if (placed && after && *before != *after && after->width() > 0 && after->height() > 0 &&
            after->dimensions().isFinite() && after->min().isFinite()) {
            sp_gradient_transform_multiply(placed, before->transformTo(*after), false);
        }
    }
};

using DrawingPaint = std::variant<DrawingGradient, DrawingMesh, CreationPattern>;

char const *drawing_paint_label(DrawingPaint const &paint, bool fill)
{
    if (auto mesh = std::get_if<DrawingMesh>(&paint)) {
        if (mesh->fresh) return fill ? _("New mesh fill for each shape") : _("New mesh stroke for each shape");
        return fill ? _("Copy mesh to new fills") : _("Copy mesh to new strokes");
    }
    if (std::holds_alternative<CreationPattern>(paint)) {
        return fill ? _("Pattern fill for new shapes") : _("Pattern stroke for new shapes");
    }
    return fill ? _("Gradient fill for new shapes") : _("Gradient stroke for new shapes");
}

struct DrawingPaints
{
    unsigned long document = 0;
    std::array<std::shared_ptr<DrawingPaint>, 2> targets;
};

DrawingPaints &drawing_paints(SPDesktop *desktop)
{
    static constexpr auto key = "proof-creation-paints";
    auto *canvas = G_OBJECT(desktop->getCanvas()->gobj());
    auto *paints = static_cast<DrawingPaints *>(g_object_get_data(canvas, key));
    if (!paints) {
        paints = new DrawingPaints{};
        g_object_set_data_full(canvas, key, paints, [](gpointer data) { delete static_cast<DrawingPaints *>(data); });
    }
    auto const serial = desktop->getDocument()->serial();
    if (paints->document != serial) {
        paints->targets = {};
        paints->document = serial;
    }
    return *paints;
}

} // namespace

bool set_creation_gradient(SPDesktop *desktop, bool fill, SPGradient *vector, bool radial)
{
    if (!desktop || !desktop->getSelection()->isEmpty() || editing_part(desktop)) return false;
    auto doc = desktop->getDocument();
    std::optional<Ramp> ramp;
    if (vector) {
        if (vector->document != doc || vector->isSolid()) return false;
        ramp = Ramp::capture(*vector, *vector);
    } else {
        // Switching to Gradient starts the same two opaque stops as
        // sp_document_default_gradient_vector, without writing any defs yet.
        SPStyle style(doc);
        style.mergeCSS(desktop->current);
        auto paint = style.getFillOrStroke(fill);
        auto color = paint->isColor() ? paint->getColor() : Colors::Color(0xffffffff);
        color.setOpacity(1.0);
        ramp = Ramp{radial, SP_GRADIENT_SPREAD_PAD, {}, {{0, color, {}, {}}, {1, color, {}, {}}}};
    }
    if (!ramp || !ramp->valid(doc)) return false;
    ramp->radial = radial;
    auto paint = std::make_shared<DrawingPaint>(DrawingGradient{std::move(*ramp), SPWeakPtr<SPGradient>(vector)});
    drawing_paints(desktop).targets[fill ? 0 : 1] = std::move(paint);
    return true;
}

bool set_creation_mesh(SPDesktop *desktop, bool fill, SPGradient *mesh)
{
    if (!desktop || !desktop->getSelection()->isEmpty() || editing_part(desktop)) return false;
    auto source = cast<SPMeshGradient>(mesh);
    if (mesh && (!source || source->document != desktop->getDocument())) return false;
    DrawingMesh choice{!mesh, SPWeakPtr<SPMeshGradient>(source), SPWeakPtr<SPGradient>(source ? source->getArray() : nullptr)};
    if (!choice.valid(desktop->getDocument())) return false;
    drawing_paints(desktop).targets[fill ? 0 : 1] = std::make_shared<DrawingPaint>(choice);
    return true;
}

bool set_creation_pattern(SPDesktop *desktop, bool fill, PatternChoice const &choice)
{
    if (!desktop || !desktop->getSelection()->isEmpty() || editing_part(desktop)) return false;
    auto pattern = CreationPattern::capture(desktop->getDocument(), choice);
    if (!pattern || (choice.settings.color && !valid_space(desktop->getDocument(), *choice.settings.color))) return false;
    drawing_paints(desktop).targets[fill ? 0 : 1] = std::make_shared<DrawingPaint>(std::move(*pattern));
    return true;
}

void apply_creation_paints(SPDesktop *desktop, SPItem *item, char const *tool_path)
{
    if (!desktop || !item || !item->style || !item->document || item->document != desktop->getDocument() ||
        !desktop->getCurrentOrToolStylePath(tool_path).raw().starts_with("/desktop/")) return;
    auto const paints = drawing_paints(desktop).targets;
    if (!paints[0] && !paints[1]) return;
    auto const bounds = item->geometricBounds();
    if (!bounds || !bounds->dimensions().isFinite() || !bounds->min().isFinite() ||
        !(bounds->width() > 0 || bounds->height() > 0)) return;
    bool const line = bounds->width() == 0 || bounds->height() == 0;
    // Fit the fill with the final stroke width already present.
    for (bool fill : {false, true}) {
        // A straight line can have a visible stroke but no fill area.
        if (line && (fill || !(item->style->stroke_width.computed > 0))) continue;
        if (auto paint = paints[fill ? 0 : 1]) {
            std::visit([&](auto &choice) { choice.apply(item, fill); }, *paint);
        }
    }
}

struct FillStrokeControls::History
{
    struct Target {
        std::optional<Colors::Color> solid;
        SPWeakPtr<SPGradient> swatch;
        std::optional<Ramp> ramp;
        bool using_solid = false;
        bool using_ramp = false;

        void remember(SPGradient &paint)
        {
            auto *vector = paint.getVector();
            if (vector->isSolid()) {
                // A spot colour must still follow its swatch, never its screen RGB.
                swatch = vector;
                solid.reset();
                using_solid = true;
            } else if (auto value = Ramp::capture(paint, *vector)) {
                ramp = std::move(value);
                using_ramp = true;
            }
        }

        bool has_solid(SPDocument *doc, bool selected) const
        {
            if (solid) return valid_space(doc, *solid);
            if (!selected || !swatch || swatch->document != doc || !swatch->isSolid()) return false;
            auto const id = swatch->getRepr()->attribute("id");
            return id && doc->getObjectById(id) == swatch.get();
        }
    };

    std::array<Target, 2> targets;
};

FillStrokeControls::FillStrokeControls() : Gtk::Box(Gtk::Orientation::VERTICAL, 3)
{
    set_name("FillStrokeControls");
    add_css_class("proof-paint-controls");
    set_halign(Gtk::Align::CENTER);
    set_margin(3);

    // Scope this to the sidebar: the other tool buttons retain their own sizes.
    static auto css = Gtk::CssProvider::create();
    static bool styled = false;
    if (!styled) {
        css->load_from_data(
            ".proof-paint-controls button { padding: 0; min-width: 0; min-height: 0; border-radius: 0; }"
            ".proof-paint-controls menubutton > button { background: none; border: none; box-shadow: none; }");
        Gtk::StyleContext::add_provider_for_display(get_display(), css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 10);
        styled = true;
    }

    _targets.set_size_request(tile + overlap, below + kind);
    _targets.set_halign(Gtk::Align::CENTER);
    append(_targets);
    _fill.set_name("FillPaint");
    _stroke.set_name("StrokePaint");
    _fill.set_child(_fill_preview);
    _stroke.set_child(_stroke_preview);
    for (auto area : {&_fill_preview, &_stroke_preview}) area->set_size_request(tile, tile);
    _fill_preview.set_draw_func([this](auto const &cr, int w, int h) { draw(cr, w, h, true); });
    _stroke_preview.set_draw_func([this](auto const &cr, int w, int h) { draw(cr, w, h, false); });
    _targets.put(_stroke, overlap, above + overlap);
    _targets.put(_fill, 0, above);
    updatePaintLabels();

    for (bool fill : {true, false}) {
        auto &button = fill ? _fill : _stroke;
        auto click = Gtk::GestureClick::create();
        click->set_button(1);
        click->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        click->signal_pressed().connect(Controller::use_state(
            [this, fill, &button](auto const &, int n, double, double) {
                setActive(fill);
                if (n == 2) button.popup();
                return Gtk::EventSequenceState::CLAIMED;
            }, *click), true);
        button.add_controller(click);
    }

    auto &manager = PaintPopoverManager::get();
    _fill_registration.emplace(manager.register_button(_fill, true,
        [this] { setupPaint(true); }, [this] { return connectPaint(true); }));
    _stroke_registration.emplace(manager.register_button(_stroke, false,
        [this] { setupPaint(false); }, [this] { return connectPaint(false); }));

    struct Place {
        Glyph glyph;
        int x, y, size;
        char const *tooltip, *label;
    };
    Place const places[] = {
        {Glyph::Defaults, 0, 0, glyph, N_("Default fill and stroke (D)"), N_("Default fill and stroke")},
        {Glyph::Swap, tile + overlap - glyph, 0, glyph, N_("Swap fill and stroke (Shift+X)"), N_("Swap fill and stroke")},
        {Glyph::Color, 0, below, kind, N_("Apply the last solid color to the active fill or stroke (,)"), N_("Last solid color")},
        {Glyph::Gradient, kind, below, kind, N_("Fit the last gradient to the active fill or stroke (.)"), N_("Last gradient")},
        {Glyph::None, 2 * kind, below, kind, N_("None: no paint on the active target (/)"), N_("None")},
    };
    for (auto const &place : places) {
        auto &[button, area] = _small[static_cast<int>(place.glyph)];
        area.set_size_request(place.size, place.size);
        area.set_draw_func([this, which = place.glyph](auto const &cr, int, int) { drawGlyph(cr, which); });
        button.set_child(area);
        button.set_has_frame(false);
        button.set_focus_on_click(false);
        button.set_tooltip_text(_(place.tooltip));
        gtk_accessible_update_property(GTK_ACCESSIBLE(button.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, _(place.label), -1);
        _targets.put(button, place.x, place.y);
    }
    _small[static_cast<int>(Glyph::Color)].button.set_sensitive(false);
    _small[static_cast<int>(Glyph::Gradient)].button.set_sensitive(false);
    _small[static_cast<int>(Glyph::Color)].button.signal_clicked().connect([this] { restorePaint(false); });
    _small[static_cast<int>(Glyph::Gradient)].button.signal_clicked().connect([this] { restorePaint(true); });
    _small[static_cast<int>(Glyph::Defaults)].button.signal_clicked().connect(sigc::mem_fun(*this, &FillStrokeControls::setDefaults));
    _small[static_cast<int>(Glyph::Swap)].button.signal_clicked().connect(sigc::mem_fun(*this, &FillStrokeControls::swapPaint));
    _small[static_cast<int>(Glyph::None)].button.signal_clicked().connect(sigc::mem_fun(*this, &FillStrokeControls::setNone));
    set_sensitive(false);
}

FillStrokeControls::~FillStrokeControls()
{
    setDesktop(nullptr);
    _fill_registration.reset();
    _stroke_registration.reset();
}

void FillStrokeControls::setDesktop(SPDesktop *desktop)
{
    if (_desktop == desktop) return;
    closePopovers();
    _selection_changed.disconnect();
    _selection_modified.disconnect();
    _document_changed.disconnect();
    _desktop_destroyed.disconnect();
    _style_changed.disconnect();
    _tool_changed.disconnect();
    _text_cursor.disconnect();
    _stop_selected.disconnect();
    _stop_refresh.disconnect();
    _history.reset();
    _desktop = desktop;
    set_sensitive(_desktop != nullptr);
    if (!_desktop) return;
    _desktop_destroyed = _desktop->connectDestroy([this](auto) { setDesktop(nullptr); });
    _document_changed = _desktop->connectDocumentReplaced([this](auto, auto) {
        closePopovers();
        bindSelection();
    });
    _tool_changed = _desktop->connectEventContextChanged([this](auto, auto) { updateCommands(); });
    _text_cursor = _desktop->connect_text_cursor_moved([this](auto) { updateCommands(); });
    _style_changed = _desktop->connectSetStyle([this](SPCSSAttr const *css, bool) {
        if (css && _desktop->getSelection()->isEmpty()) {
            auto &targets = drawing_paints(_desktop).targets;
            if (css->attribute("fill")) targets[0].reset();
            if (css->attribute("stroke")) targets[1].reset();
            refresh(css->attribute("fill"), css->attribute("stroke"));
        }
        return false; // Let the canvas/tool handle the style change.
    });
    // A gradient or mesh point picked (or dropped) by a tool: its colour is what the tiles show and
    // an open editor edits. Without this they kept the last colour set (owner, 2026-10-26). Once the
    // tool is done: it announces this midway through its own work on its points.
    _stop_selected = _desktop->connect_gradient_stop_selected([this](auto) {
        if (_stop_refresh.connected()) return;
        _stop_refresh = Glib::signal_idle().connect([this] {
            refresh();
            showOpenPaint();
            return false;
        });
    });
    bindSelection();
}

void FillStrokeControls::bindSelection()
{
    drawing_paints(_desktop); // Drop old resources even if the new view already has a selection.
    _history = std::make_unique<History>();
    _selection_changed.disconnect();
    _selection_modified.disconnect();
    auto selection = _desktop->getSelection();
    _selection_changed = selection->connectChanged([this](auto) { closePopovers(); refresh(); });
    _selection_modified = selection->connectModified([this](auto, unsigned flags) {
        if (flags & SP_OBJECT_STYLE_MODIFIED_FLAG) refresh();
    });
    refresh(true, true);
}

void FillStrokeControls::closePopovers()
{
    ++_context; // Pending focus-out commits must not reach a new document/selection.
    auto &manager = PaintPopoverManager::get();
    for (bool fill : {true, false}) {
        auto &registration = fill ? _fill_registration : _stroke_registration;
        if (!registration) continue;
        // get_popover is lazy; avoid creating an editor until it is actually used.
        auto &button = fill ? _fill : _stroke;
        if (auto popover = button.get_popover()) {
            popover->popdown();
            manager.get_switch(fill)->set_desktop(nullptr);
            manager.get_switch(fill)->set_document(nullptr);
        }
    }
}

void FillStrokeControls::setActive(bool fill)
{
    if (_fill_active == fill) return;
    closePopovers();
    _fill_active = fill;
    updateCommands();
    // The active target is in front, just like the two paint controls in Illustrator.
    auto &button = fill ? _fill : _stroke;
    // Reorder within the same parent. Unparenting on the first press cancels
    // its gesture, so a double-click on an inactive target never reaches n == 2.
    button.insert_after(_targets, fill ? _stroke : _fill);
    _fill_preview.queue_draw();
    _stroke_preview.queue_draw();
}

bool FillStrokeControls::queryStyle(SPStyle &style, bool fill) const
{
    if (!_desktop) return false;
    if (_desktop->getSelection()->isEmpty()) {
        style.mergeCSS(_desktop->current);
        return true;
    }
    auto property = fill ? QUERY_STYLE_PROPERTY_FILL : QUERY_STYLE_PROPERTY_STROKE;
    auto items = _desktop->getSelection()->items_vector();
    auto result = sp_desktop_query_style(_desktop, &style, property);
    if (std::any_of(items.begin(), items.end(), [](auto item) { return is<SPGroup>(item); })) {
        std::vector<SPItem *> leaves;
        auto gather = [&leaves](auto &self, SPItem *item) -> void {
            if (auto group = cast<SPGroup>(item)) {
                for (auto &child : group->children) {
                    if (auto item = cast<SPItem>(&child)) self(self, item);
                }
            } else leaves.push_back(item);
        };
        for (auto item : items) gather(gather, item);
        result = sp_desktop_query_style_from_list(sp_desktop_paint_sources(leaves), &style, property);
    }
    return result == QUERY_STYLE_SINGLE || result == QUERY_STYLE_MULTIPLE_SAME;
}

void FillStrokeControls::refresh(bool remember_fill, bool remember_stroke)
{
    if (!_desktop || !_history) return;
    // Deselecting shows the drawing defaults. Only an explicit change to
    // those defaults should replace the last colour seen on a selected object.
    bool const whole = !editing_part(_desktop);
    bool const selected = !_desktop->getSelection()->isEmpty();
    for (bool fill : {true, false}) {
        bool const remember = whole && (selected || (fill ? remember_fill : remember_stroke));
        auto &target = _history->targets[fill ? 0 : 1];
        target.using_solid = target.using_ramp = false;
        auto &preview = _preview[fill ? 0 : 1];
        preview.stops.clear();
        preview.image.reset();
        SPStyle style(_desktop->getDocument());
        if (!selected) {
            auto &choice = drawing_paints(_desktop).targets[fill ? 0 : 1];
            if (auto pattern = std::get_if<CreationPattern>(choice.get())) {
                if (auto root = pattern->current(_desktop->getDocument())) {
                    preview.kind = Preview::Kind::Pattern;
                    preview.image = pattern->preview(root, tile, get_scale_factor());
                    continue;
                }
                choice.reset();
            } else if (auto mesh = std::get_if<DrawingMesh>(choice.get())) {
                if (mesh->valid(_desktop->getDocument())) {
                    preview.kind = Preview::Kind::Mesh;
                    if (mesh->source) {
                        preview.image = object_renderer{}.render(*mesh->source.get(), tile, tile, get_scale_factor());
                    }
                    continue;
                }
                choice.reset();
            } else if (auto gradient = std::get_if<DrawingGradient>(choice.get())) {
                if (auto ramp = gradient->current(_desktop->getDocument())) {
                    queryStyle(style, fill);
                    auto opacity = fill ? style.fill_opacity.as_double() : style.stroke_opacity.as_double();
                    preview.kind = Preview::Kind::Gradient;
                    for (auto const &stop : ramp->stops) {
                        preview.stops.emplace_back(stop.offset, stop.color.toRGBA(opacity));
                    }
                    if (remember) target.ramp = std::move(*ramp);
                    target.using_ramp = true;
                    continue;
                }
                choice.reset();
            }
        }
        if (!queryStyle(style, fill)) {
            preview.kind = Preview::Kind::Mixed;
        } else {
            auto &paint = *style.getFillOrStroke(fill);
            auto opacity = fill ? style.fill_opacity.as_double() : style.stroke_opacity.as_double();
            if (paint.isNone()) {
                preview.kind = Preview::Kind::None;
            } else if (paint.isColor()) {
                if (remember) {
                    target.solid = paint.getColor();
                    target.swatch.reset();
                    target.using_solid = true;
                }
                preview.kind = Preview::Kind::Solid;
                preview.rgba = paint.getColor().toRGBA(opacity);
            } else if (paint.isPaintserver() && is<SPMeshGradient>(paint.href->getObject())) {
                preview.kind = Preview::Kind::Mesh;
                preview.image = object_renderer{}.render(*paint.href->getObject(), tile, tile, get_scale_factor());
            } else if (paint.isPaintserver() && is<SPGradient>(paint.href->getObject())) {
                preview.kind = Preview::Kind::Gradient;
                auto gradient = cast<SPGradient>(paint.href->getObject());
                if (remember) target.remember(*gradient);
                gradient->ensureVector();
                for (auto const &stop : gradient->vector.stops) {
                    if (stop.color) preview.stops.emplace_back(stop.offset, stop.color->toRGBA(opacity));
                }
            } else {
                preview.kind = Preview::Kind::Other;
            }
        }
    }
    _fill_preview.queue_draw();
    _stroke_preview.queue_draw();
    updatePaintLabels();
    updateCommands();
}

void FillStrokeControls::updatePaintLabels()
{
    for (bool fill : {true, false}) {
        auto &button = fill ? _fill : _stroke;
        char const *label = fill ? _("Fill paint") : _("Stroke paint");
        Glib::ustring tooltip = fill ? _("Fill: click to activate, double-click to edit (X switches target)")
                                     : _("Stroke: click to activate, double-click to edit (X switches target)");
        if (_desktop && _desktop->getSelection()->isEmpty()) {
            if (auto &choice = drawing_paints(_desktop).targets[fill ? 0 : 1]) {
                label = drawing_paint_label(*choice, fill);
                tooltip = Glib::ustring(label) + "\n" + tooltip;
            }
        }
        if (button.get_tooltip_text() == tooltip) continue;
        button.set_tooltip_text(tooltip);
        gtk_accessible_update_property(GTK_ACCESSIBLE(button.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    }
}

void FillStrokeControls::setupPaint(bool fill)
{
    setActive(fill);
    ++_context;
    auto paint_switch = PaintPopoverManager::get().get_switch(fill);
    paint_switch->set_desktop(_desktop);
    paint_switch->set_document(_desktop ? _desktop->getDocument() : nullptr);
    paint_switch->set_sensitive(_desktop != nullptr);
    if (!_desktop) return;
    showPaint(fill);
}

void FillStrokeControls::showOpenPaint()
{
    for (bool fill : {true, false}) {
        auto popover = (fill ? _fill : _stroke).get_popover();
        if (!popover || !popover->get_visible()) continue;
        _showing = true;
        auto done = scope_exit([this] { _showing = false; });
        showPaint(fill);
    }
}

void FillStrokeControls::showPaint(bool fill)
{
    auto paint_switch = PaintPopoverManager::get().get_switch(fill);
    SPStyle style(_desktop->getDocument());
    if (!queryStyle(style, fill)) {
        paint_switch->show_placeholder(_("Multiple styles"), true);
        return;
    }
    if (_desktop->getSelection()->isEmpty()) {
        if (auto &choice = drawing_paints(_desktop).targets[fill ? 0 : 1]) {
            paint_switch->show_placeholder(drawing_paint_label(*choice, fill), true);
            return;
        }
    }
    auto &paint = *style.getFillOrStroke(fill);
    paint_switch->set_mode(get_mode_from_paint(paint));
    paint_switch->update_from_paint(paint);
    if (paint.isColor()) {
        auto color = paint.getColor(); // Preserve its CMYK/ICC/spot space and channel values.
        color.setOpacity(fill ? style.fill_opacity.as_double() : style.stroke_opacity.as_double());
        paint_switch->set_color(color);
    }
    if (fill) paint_switch->set_fill_rule(style.fill_rule.computed == SP_WIND_RULE_EVENODD
        ? FillRule::EvenOdd : FillRule::NonZero);
}

std::vector<sigc::connection> FillStrokeControls::connectPaint(bool fill)
{
    auto desktop = _desktop;
    auto document = desktop ? desktop->getDocument() : nullptr;
    auto context = _context;
    return connect_selection_paint(*PaintPopoverManager::get().get_switch(fill), fill,
        [desktop] { return desktop; },
        [this, desktop, document, context] {
            return _showing || !_desktop || _desktop != desktop || _context != context || _desktop->getDocument() != document;
        }, 0, [this, fill] { refresh(fill, !fill); });
}

void FillStrokeControls::draw(Cairo::RefPtr<Cairo::Context> const &cr, int width, int height, bool fill)
{
    auto const &preview = _preview[fill ? 0 : 1];
    double w = width - 3, h = height - 3;
    cr->save();
    auto outline = [&] {
        square(cr, 1.5, 1.5, w, h);
        if (!fill) square(cr, 1.5 + band, 1.5 + band, w - 2 * band, h - 2 * band);
    };
    outline();
    cr->set_fill_rule(Cairo::Context::FillRule::EVEN_ODD);
    cr->clip();
    // Checkerboard remains visible under transparent paints, including a hollow stroke.
    for (int y = 0; y < height; y += 4) for (int x = 0; x < width; x += 4) {
        auto gray = ((x / 4 + y / 4) % 2) ? 0.72 : 1.0;
        cr->set_source_rgb(gray, gray, gray);
        cr->rectangle(x, y, 4, 4);
        cr->fill();
    }
    if (preview.kind == Preview::Kind::Solid) {
        rgba(cr, preview.rgba);
        cr->paint();
    } else if (preview.image) {
        cr->set_source(preview.image, 0, 0);
        cr->paint();
    } else if (preview.kind == Preview::Kind::Pattern) {
        cr->set_source_rgb(0.05, 0.05, 0.05);
        for (int y = 3; y < height; y += 5) for (int x = 3; x < width; x += 5) {
            cr->rectangle(x, y, 3, 3);
        }
        cr->fill();
    } else if (preview.kind == Preview::Kind::Mesh) {
        // A fresh grid has no stops until a shape exists. It must still
        // be recognisable inside the five-pixel band of a stroke.
        cr->set_source_rgb(1, 1, 1);
        cr->paint();
        cr->set_source_rgb(0.05, 0.05, 0.05);
        cr->set_line_width(1.5);
        for (double p : {5.5, 10.5, 15.5}) {
            cr->move_to(p, 0);
            cr->line_to(p, height);
            cr->move_to(0, p);
            cr->line_to(width, p);
        }
        cr->stroke();
    } else if (preview.kind == Preview::Kind::Gradient && !preview.stops.empty()) {
        auto gradient = Cairo::LinearGradient::create(0, 0, width, height);
        for (auto const &[offset, c] : preview.stops) {
            gradient->add_color_stop_rgba(offset, (c >> 24) / 255.0, ((c >> 16) & 255) / 255.0,
                                          ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
        }
        cr->set_source(gradient);
        cr->paint();
    } else {
        cr->set_source_rgb(0.98, 0.98, 0.98);
        cr->paint();
    }
    cr->restore();
    auto foreground = get_color();
    cr->set_source_rgba(foreground.get_red(), foreground.get_green(), foreground.get_blue(), 1);
    cr->set_line_width(_fill_active == fill ? 2 : 1);
    outline();
    cr->stroke();
    if (preview.kind == Preview::Kind::None) {
        cr->save();
        square(cr, 1.5, 1.5, w, h);
        cr->clip();
        cr->set_source_rgb(0.95, 0.05, 0.05);
        cr->set_line_width(2.5);
        cr->move_to(1, height - 1);
        cr->line_to(width - 1, 1);
        cr->stroke();
        cr->restore();
    } else if (preview.kind == Preview::Kind::Mixed || preview.kind == Preview::Kind::Other) {
        // A dash for paints that differ; with two ticks under it, a paint the tile can't show.
        cr->set_source_rgba(foreground.get_red(), foreground.get_green(), foreground.get_blue(), 1);
        cr->set_line_width(1.5);
        cr->move_to(4, 4.5);
        cr->line_to(width - 4, 4.5);
        if (preview.kind == Preview::Kind::Other) {
            cr->move_to(4.5, 3);
            cr->line_to(4.5, 7);
            cr->move_to(8.5, 3);
            cr->line_to(8.5, 7);
        }
        cr->stroke();
    }
}

void FillStrokeControls::drawGlyph(Cairo::RefPtr<Cairo::Context> const &cr, Glyph which)
{
    auto const foreground = get_color();
    auto ink = [&] { cr->set_source_rgba(foreground.get_red(), foreground.get_green(), foreground.get_blue(), 1); };
    auto paper = [&] { cr->set_source_rgb(0.98, 0.98, 0.98); };
    bool const faint = !_small[static_cast<int>(which)].button.get_sensitive();
    if (faint) cr->push_group();
    cr->set_line_width(1);
    switch (which) {
        case Glyph::Defaults:
            // A white fill in front of a black stroke's ring, as the tiles show them.
            ink();
            cr->set_line_width(2);
            cr->rectangle(5, 5, 6, 6);
            cr->stroke();
            cr->set_line_width(1);
            cr->rectangle(0.5, 0.5, 7, 7);
            paper();
            cr->fill_preserve();
            ink();
            cr->stroke();
            break;
        case Glyph::Swap:
            // Two curved arrows chasing each other (Illustrator_reference/color_flip.png).
            ink();
            cr->set_line_width(1.3);
            cr->move_to(1.5, 7);
            cr->curve_to(1.5, 3.5, 3.5, 2, 8, 2);
            cr->move_to(10.5, 5);
            cr->curve_to(10.5, 8.5, 8.5, 10, 4, 10);
            cr->stroke();
            cr->move_to(11.5, 2);
            cr->line_to(8, -0.5);
            cr->line_to(8, 4.5);
            cr->close_path();
            cr->move_to(0.5, 10);
            cr->line_to(4, 7.5);
            cr->line_to(4, 12.5);
            cr->close_path();
            cr->fill();
            break;
        case Glyph::Color:
        case Glyph::Gradient:
        case Glyph::None:
            // An 8 px square, Illustrator's: white, a ramp, white crossed out in red.
            cr->rectangle(0.5, 0.5, 7, 7);
            if (which == Glyph::Gradient) {
                auto ramp = Cairo::LinearGradient::create(0.5, 0, 7.5, 0);
                ramp->add_color_stop_rgb(0, 1, 1, 1);
                ramp->add_color_stop_rgb(1, 0, 0, 0);
                cr->set_source(ramp);
            } else {
                paper();
            }
            cr->fill_preserve();
            ink();
            cr->stroke();
            if (which == Glyph::None) {
                cr->set_source_rgb(0.95, 0.05, 0.05);
                cr->set_line_width(1.5);
                cr->move_to(1, 7);
                cr->line_to(7, 1);
                cr->stroke();
            }
            break;
    }
    if (faint) {
        cr->pop_group_to_source();
        cr->paint_with_alpha(0.35);
    }
}

void FillStrokeControls::updateCommands()
{
    if (!_desktop || !_history) return;
    auto const &target = _history->targets[_fill_active ? 0 : 1];
    bool const selected = !_desktop->getSelection()->isEmpty();
    bool const enabled = !editing_part(_desktop);
    auto set = [this](Glyph glyph, bool available) {
        auto &small = _small[static_cast<int>(glyph)];
        small.button.set_sensitive(available);
        small.area.queue_draw();
    };
    set(Glyph::Color, enabled && target.has_solid(_desktop->getDocument(), selected));
    set(Glyph::Gradient, enabled && target.ramp.has_value());
    _small[static_cast<int>(Glyph::Gradient)].button.set_tooltip_text(
        selected ? _("Fit the last gradient to the active fill or stroke (.)")
                 : _("Use the last gradient on new shapes and plain paths (.)"));
}

void FillStrokeControls::restorePaint(bool gradient)
{
    if (!_desktop || !_history || editing_part(_desktop)) return;
    closePopovers();
    auto *doc = _desktop->getDocument();
    bool const fill = _fill_active;
    // Applying paint triggers selection updates. Keep the chosen value stable
    // until every selected item has received it.
    auto const target = _history->targets[fill ? 0 : 1];
    auto const items = _desktop->getSelection()->items_vector();
    if (gradient) {
        if (!target.ramp || !target.ramp->valid(doc)) return;
        if (items.empty()) {
            drawing_paints(_desktop).targets[fill ? 0 : 1] =
                std::make_shared<DrawingPaint>(DrawingGradient{*target.ramp, {}});
            refresh();
            return;
        }
        if (target.using_ramp) return;
        for (auto *item : items) {
            auto const box = item->visualBounds();
            if (!box || !std::isfinite(box->width()) || !std::isfinite(box->height())) return;
            if (box->width() > 0 && box->height() > 0) continue;
            // A horizontal or vertical line has no area after clearing the
            // stroke. Its retained pen supplies the missing dimension.
            auto const &style = *item->style;
            if (fill || !style.stroke.isNone() || style.stroke_extensions.hairline ||
                !(box->maxExtent() > 0) || !(style.stroke_width.computed > 0)) return;
        }
    } else if (target.using_solid || !target.has_solid(doc, !items.empty())) {
        return;
    }

    // Changing a group's paint also reaches its descendants. Don't silently
    // replace a mesh or change a locked child through these shortcuts.
    auto allowed = [fill](auto const &self, SPItem *item) -> bool {
        if (!item || item->isLocked()) return false;
        auto *paint = item->style->getFillOrStroke(fill);
        if (paint->isPaintserver() && is<SPMeshGradient>(paint->href->getObject())) return false;
        if (auto *group = cast<SPGroup>(item)) {
            for (auto &child : group->children) {
                if (auto *placed = cast<SPItem>(&child); placed && !self(self, placed)) return false;
            }
        }
        return true;
    };
    for (auto *item : items) if (!allowed(allowed, item)) return;

    if (gradient) {
        target.ramp->apply(doc, items, fill);
    } else if (target.swatch) {
        for (auto *item : items) sp_style_set_property_url(item, fill ? "fill" : "stroke", target.swatch.get(), true);
    } else {
        auto *css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, fill ? "fill" : "stroke", target.solid->toString(false).c_str());
        sp_desktop_set_style(_desktop, css);
        sp_repr_css_attr_unref(css);
        remember_default_paint(_desktop, fill);
    }
    if (!items.empty()) {
        DocumentUndo::done(doc, gradient ? RC_("Undo", "Apply last gradient") : RC_("Undo", "Apply last solid color"),
                           INKSCAPE_ICON("dialog-fill-and-stroke"));
    }
    refresh();
}

void FillStrokeControls::setNone()
{
    if (!_desktop) return;
    closePopovers();
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, _fill_active ? "fill" : "stroke", "none");
    sp_desktop_set_style(_desktop, css);
    sp_repr_css_attr_unref(css);
    remember_default_paint(_desktop, _fill_active);
    DocumentUndo::done(_desktop->getDocument(), _fill_active ? RC_("Undo", "Remove fill") : RC_("Undo", "Remove stroke"), INKSCAPE_ICON("dialog-fill-and-stroke"));
    refresh();
}

void FillStrokeControls::applyStyle(char const *fill, char const *stroke)
{
    auto css = sp_repr_css_attr_new();
    sp_repr_css_set_property(css, "fill", fill);
    sp_repr_css_set_property(css, "stroke", stroke);
    sp_repr_css_set_property(css, "fill-opacity", "1");
    sp_repr_css_set_property(css, "stroke-opacity", "1");
    // 1 pt, as in Illustrator. The desktop takes a width in px: it divides it by each
    // item's scale to the document, the root's viewBox included.
    CSSOStringStream width;
    width << Util::Quantity::convert(1, "pt", "px");
    sp_repr_css_set_property(css, "stroke-width", width.str().c_str());
    sp_desktop_set_style(_desktop, css);
    sp_repr_css_attr_unref(css);
    remember_default_paint(_desktop, true);
    remember_default_paint(_desktop, false);
    refresh();
}

void FillStrokeControls::setDefaults()
{
    if (!_desktop) return;
    closePopovers();
    if (Colors::DocumentColors::mode(_desktop->getDocument()) == Colors::Space::Type::CMYK) {
        applyStyle("device-cmyk(0 0 0 0)", "device-cmyk(0 0 0 1)");
    } else {
        applyStyle("#ffffff", "#000000");
    }
    DocumentUndo::done(_desktop->getDocument(), RC_("Undo", "Default fill and stroke"), INKSCAPE_ICON("dialog-fill-and-stroke"));
}

void FillStrokeControls::swapPaint()
{
    if (!_desktop) return;
    closePopovers();
    if (!_desktop->getSelection()->isEmpty()) {
        _desktop->getSelection()->swapFillStroke();
    } else {
        // The style signal clears both drawing paints. Keep their values
        // across the write and swap them with the solid fallback colours.
        auto targets = drawing_paints(_desktop).targets;
        // Copy strings first: changing desktop->current invalidates borrowed values.
        auto fill = std::string(sp_repr_css_property(_desktop->current, "fill", "#000000"));
        auto stroke = std::string(sp_repr_css_property(_desktop->current, "stroke", "none"));
        auto fill_alpha = std::string(sp_repr_css_property(_desktop->current, "fill-opacity", "1"));
        auto stroke_alpha = std::string(sp_repr_css_property(_desktop->current, "stroke-opacity", "1"));
        auto css = sp_repr_css_attr_new();
        sp_repr_css_set_property(css, "fill", stroke.c_str());
        sp_repr_css_set_property(css, "stroke", fill.c_str());
        sp_repr_css_set_property(css, "fill-opacity", stroke_alpha.c_str());
        sp_repr_css_set_property(css, "stroke-opacity", fill_alpha.c_str());
        sp_desktop_set_style(_desktop, css);
        sp_repr_css_attr_unref(css);
        remember_default_paint(_desktop, true);
        remember_default_paint(_desktop, false);
        std::swap(targets[0], targets[1]);
        drawing_paints(_desktop).targets = std::move(targets);
    }
    refresh();
}

void FillStrokeControls::execute(Command command)
{
    switch (command) {
        case Command::ToggleTarget: setActive(!_fill_active); break;
        case Command::Swap: swapPaint(); break;
        case Command::Defaults: setDefaults(); break;
        case Command::None: setNone(); break;
        case Command::Color: restorePaint(false); break;
        case Command::Gradient: restorePaint(true); break;
    }
}
} // namespace Inkscape::UI::Widget

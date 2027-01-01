// SPDX-License-Identifier: GPL-2.0-or-later
#include "ink-coverage-window.h"
#include "ink-coverage-map.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/entry.h>
#include <gtkmm/expander.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/listitem.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/signallistitemfactory.h>
#include <gtkmm/stringlist.h>
#include <gtkmm/stringobject.h>
#include <gtkmm/window.h>
#include <sigc++/scoped_connection.h>

#include "async/async.h"
#include "async/channel.h"
#include "colors/cms/profile.h"
#include "colors/document-colors.h"
#include "colors/ink/plate-scene.h"
#include "colors/spaces/cms.h"
#include "colors/spaces/enum.h"
#include "desktop.h"
#include "display/control/canvas-item-ptr.h"
#include "display/control/canvas-item-rect.h"
#include "display/ink/plate-renderer.h"
#include "document.h"
#include "inkscape-window.h"
#include "page-manager.h"
#include "selection.h"
#include "ui/accessible-status.h"
#include "ui/widget/canvas.h"
#include "util/expression-evaluator.h"

namespace Inkscape::UI::Dialog {
namespace {

struct Sample {
    Ink::InkTile tile;
    Ink::GradientReport steps;
    std::optional<Ink::PlatePreview> view;
    Geom::Rect area;
    std::vector<std::string> names;
    std::string press_name;
    unsigned page = 1, ppi = 96, limit = 0;
};

Glib::ustring describe_steps(Ink::GradientReport const &report)
{
    Glib::ustring text = _("Uncalibrated estimate at 8 bits per ink for simple linear CMYK fills. "
                          "Widths include flat stretches before cropping or overlap. Positions run from the first stop "
                          "to the last. Printed results depend on your printer.");
    if (report.more) text += Glib::ustring::compose(_(" Showing the first %1 fills."), report.fills.size());
    auto const mm = [](double value) -> Glib::ustring {
        if (value < .01) return _("under 0.01 mm");
        return Glib::ustring::compose(_("%1 mm"), std::format("{:.2f}", value));
    };
    char const *names[] = {_("Cyan"), _("Magenta"), _("Yellow"), _("Black")};
    for (auto const &fill : report.fills) {
        Glib::ustring id = fill.id;
        if (id.size() > 64) id = id.substr(0, 63) + "…";
        text += Glib::ustring::compose(_("\n\n%1 · %2 across · %3 stops"), id.empty() ? Glib::ustring(_("Gradient")) : id,
                                       mm(fill.length_mm), fill.stops);
        for (unsigned k = 0; k < Ink::FirstSpot; ++k) {
            auto const &channel = fill.channels[k];
            if (!channel.bands) continue;
            if (channel.bands == 1) {
                text += Glib::ustring::compose(_("\n%1 · no step within the gradient"), names[k]);
            } else {
                text += Glib::ustring::compose(_("\n%1 · %2 bands · widest %3 near %4"), names[k], channel.bands,
                                               mm(channel.widest_mm), std::format("{:.1f}%", 100 * channel.position));
            }
        }
    }
    return text;
}

class CoverageWindow final : public Gtk::Window, public std::enable_shared_from_this<CoverageWindow>
{
public:
    explicit CoverageWindow(SPDesktop &desktop);
    void measure(std::optional<unsigned> limit = {});

private:
    void field(Gtk::Entry &entry, int column, char const *label, char const *name, unsigned initial);
    bool number(Gtk::Entry &entry, unsigned &value, unsigned low, unsigned high, Glib::ustring const &help);
    void start(unsigned page, unsigned ppi, unsigned limit);
    void complete(std::shared_ptr<Sample> result);
    void clear(Glib::ustring const &message);
    void status(Glib::ustring const &message);
    unsigned selected_plate() const;
    void change_layer();
    void read_sample(int x, int y);
    void locate(int x, int y);

    SPDesktop *_desktop;
    SPDocument *_doc;
    std::shared_ptr<Sample> _sample;
    Async::Channel::Dest _channel;
    std::vector<sigc::scoped_connection> _links;
    sigc::scoped_connection _pending, _timeout;
    CanvasItemPtr<CanvasItemRect> _cue;
    bool _busy = false;

    Gtk::Box _root{Gtk::Orientation::VERTICAL, 12}, _body{Gtk::Orientation::VERTICAL, 10};
    Gtk::ScrolledWindow _scroll;
    Gtk::Grid _settings;
    Gtk::Entry _page, _ppi, _limit;
    Gtk::Label _scope, _peak, _counts, _amounts, _status, _legend;
    Gtk::Box _preview{Gtk::Orientation::VERTICAL, 6}, _choose{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::DropDown _layer;
    InkCoverageMap _map;
    Gtk::Expander _steps;
    Gtk::Label _ramp_text;
    Gtk::Box _buttons{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Button _measure{_("_Measure"), true}, _locate{_("Show pea_k"), true}, _close{_("_Close"), true};
};

CoverageWindow::CoverageWindow(SPDesktop &desktop)
    : _desktop(&desktop), _doc(desktop.getDocument())
{
    set_name("InkCoverageWindow");
    set_title(Glib::ustring::compose(_("Ink Coverage — %1"),
                                     _doc->getDocumentName() ? _doc->getDocumentName() : _("Untitled")));
    set_hide_on_close();
    if (desktop.getDesktopWidget()) {
        if (auto parent = desktop.getInkscapeWindow()) set_transient_for(*parent);
    }
    set_default_size(620, 706);
    set_child(_root);
    _root.set_margin(18);
    _scroll.set_child(_body);
    _scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    _scroll.set_min_content_height(200);
    _scroll.set_vexpand();
    _root.append(_scroll);
    _body.set_margin_end(8);
    _settings.set_column_spacing(12);
    _settings.set_row_spacing(6);
    _body.append(_settings);
    field(_page, 0, _("_Page"), "CoveragePage", std::max(1, _doc->getPageManager().getSelectedPageIndex() + 1));
    field(_ppi, 1, _("_Resolution (ppi)"), "CoveragePpi", 96);
    field(_limit, 2, _("CMYK _limit (%)"), "CoverageLimit", 0);
    _scope.set_text(_("Samples the page after ink overlap and opacity. Spot inks stay separate. "
                      "Enter your printer’s limit, or 0 for no limit. Thin marks can fall between samples."));
    _peak.set_name("CoveragePeak");
    _peak.add_css_class("title-2");
    _counts.set_name("CoverageCounts");
    _amounts.set_name("CoverageAmounts");
    _amounts.add_css_class("heading");
    _amounts.set_yalign(0);
    _status.set_name("CoverageStatus");
    for (auto label : {&_scope, &_peak, &_counts, &_status, &_amounts, &_legend}) {
        label->set_xalign(0);
        label->set_wrap();
        label->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        label->set_hexpand();
        if (label == &_amounts || label == &_legend) _preview.append(*label);
        else _body.append(*label);
    }
    for (auto label : {&_peak, &_counts, &_amounts}) label->set_selectable(true);

    auto caption = Gtk::make_managed<Gtk::Label>(_("_View plate"), true);
    caption->set_mnemonic_widget(_layer);
    _layer.set_name("CoverageLayer");
    _layer.set_hexpand();
    // Long ink names must never stretch the window. Show the full name
    // in its popup, where the text can wrap onto multiple lines.
    auto factory = [](bool whole) {
        auto list = Gtk::SignalListItemFactory::create();
        list->signal_setup().connect([whole](Glib::RefPtr<Gtk::ListItem> const &item) {
            auto name = Gtk::make_managed<Gtk::Label>();
            name->set_xalign(0);
            name->set_max_width_chars(36);
            name->set_wrap(whole);
            name->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            if (!whole) name->set_ellipsize(Pango::EllipsizeMode::END);
            item->set_child(*name);
        });
        list->signal_bind().connect([](Glib::RefPtr<Gtk::ListItem> const &item) {
            auto const text = std::dynamic_pointer_cast<Gtk::StringObject>(item->get_item());
            auto name = dynamic_cast<Gtk::Label *>(item->get_child());
            if (text && name) name->set_text(text->get_string());
        });
        return list;
    };
    _layer.set_factory(factory(false));
    _layer.set_list_factory(factory(true));
    _layer.property_selected().signal_changed().connect([this] { change_layer(); });
    _choose.append(*caption);
    _choose.append(_layer);
    _preview.prepend(_map);
    _preview.prepend(_choose);
    _preview.set_visible(false);
    _body.append(_preview);
    _steps.set_name("CoverageSteps");
    _steps.set_label(_("Gradient steps"));
    _ramp_text.set_name("CoverageStepDetails");
    _ramp_text.set_xalign(0);
    _ramp_text.set_wrap();
    _ramp_text.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    _ramp_text.set_max_width_chars(64);
    _ramp_text.set_selectable();
    _ramp_text.set_margin_top(6);
    _steps.set_child(_ramp_text);
    _steps.set_visible(false);
    _body.append(_steps);
    _legend.set_name("CoverageLegend");
    _map.signal_sample.connect(sigc::mem_fun(*this, &CoverageWindow::read_sample));
    _map.signal_locate.connect(sigc::mem_fun(*this, &CoverageWindow::locate));
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_map.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _amounts.gobj(), _legend.gobj(), nullptr, -1);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_layer.gobj()), GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                   caption->gobj(), nullptr, GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _peak.gobj(), nullptr, -1);

    _root.append(_buttons);
    _measure.set_name("CoverageMeasure");
    _measure.add_css_class("suggested-action");
    _locate.set_name("CoverageLocate");
    _locate.set_sensitive(false);
    _locate.set_tooltip_text(_("Zoom to the first peak of the selected plate and mark it briefly with a cyan box."));
    _close.set_hexpand();
    _close.set_halign(Gtk::Align::END);
    for (auto button : {&_measure, &_locate, &_close}) _buttons.append(*button);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_measure.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _peak.gobj(), _counts.gobj(), _status.gobj(), nullptr, -1);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_limit.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _scope.gobj(), nullptr, -1);
    _measure.signal_clicked().connect([this] {
        if (_busy) clear(_("Measurement stopped."));
        else measure();
    });
    _locate.signal_clicked().connect([this] {
        auto const layer = selected_plate();
        if (!_sample || layer >= _sample->view->peaks.size()) return;
        auto const peak = _sample->view->peaks[layer];
        _map.home();
        locate(peak.x, peak.y);
    });
    _close.signal_clicked().connect([this] { close(); });
    auto keys = Gtk::EventControllerKey::create();
    keys->signal_key_pressed().connect([this](guint key, guint, Gdk::ModifierType) {
        if (key != GDK_KEY_Escape) return false;
        close();
        return true;
    }, false);
    add_controller(keys);
    set_focus(_measure);
    signal_close_request().connect([this] { unset_focus(); return false; }, false);

    auto dismiss = [this](auto...) { unset_focus(); hide(); };
    auto edited = [this](auto...) {
        if (_sample || _busy) clear(_("The drawing changed. Measure again for current readings."));
    };
    _links.emplace_back(desktop.connectDestroy(dismiss));
    _links.emplace_back(desktop.connectDocumentReplaced(dismiss));
    _links.emplace_back(desktop.signal_zoom_changed.connect([this](double) { _cue.reset(); }));
    _links.emplace_back(desktop.getSelection()->connectChanged([this](auto) { _cue.reset(); }));
    _links.emplace_back(_doc->connectDestroy(dismiss));
    _links.emplace_back(_doc->connectModified(edited));
    _links.emplace_back(_doc->connectCommit(edited));
    _links.emplace_back(_doc->connectReconstructionStart(edited));
    signal_hide().connect([this] {
        _links.clear();
        _pending.disconnect();
        _channel.close();
        _timeout.disconnect();
        _cue.reset();
        _map.clear();
        _sample.reset();
        _desktop = nullptr;
        _doc = nullptr;
    });
}

void CoverageWindow::field(Gtk::Entry &entry, int column, char const *text, char const *name, unsigned initial)
{
    auto label = Gtk::make_managed<Gtk::Label>(text, true);
    label->set_mnemonic_widget(entry);
    label->set_xalign(0);
    _settings.attach(*label, column, 0);
    entry.set_name(name);
    entry.set_width_chars(6);
    entry.set_hexpand();
    entry.set_tooltip_text(&entry == &_page ? _("Enter a page number or a calculation such as 3 + 1.")
                           : &entry == &_ppi ? _("Enter a whole resolution in ppi, such as 150 * 2.")
                                            : _("Enter a whole percentage, such as 320% - 20, or 0 for no limit."));
    entry.set_text(std::to_string(initial));
    entry.signal_activate().connect([this] { if (!_busy) measure(); });
    entry.signal_changed().connect([this, &entry] {
        entry.remove_css_class("error");
        gtk_accessible_reset_state(GTK_ACCESSIBLE(entry.gobj()), GTK_ACCESSIBLE_STATE_INVALID);
        clear(_("Settings changed. Measure again to update the results."));
    });
    _settings.attach(entry, column, 1);
}

bool CoverageWindow::number(Gtk::Entry &entry, unsigned &value, unsigned low, unsigned high, Glib::ustring const &help)
{
    static auto const ppi = Util::Unit::create("ppi");
    static auto const percent = Util::Unit::create("%");
    static auto const page = Util::Unit::create("");
    auto const &unit = &entry == &_ppi ? *ppi : &entry == &_limit ? *percent : *page;
    auto const input = entry.get_text();
    auto const result = Util::ExpressionEvaluator::evaluateInput(input.raw(), unit);
    if (result && *result >= low && *result <= high && std::round(*result) == *result) {
        value = static_cast<unsigned>(*result);
        if (input.raw() != std::to_string(value)) entry.set_text(std::to_string(value));
        return true;
    }
    entry.add_css_class("error");
    gtk_accessible_update_state(GTK_ACCESSIBLE(entry.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                GTK_ACCESSIBLE_INVALID_TRUE, -1);
    entry.grab_focus();
    entry.select_region(0, -1);
    status(help);
    return false;
}

void CoverageWindow::status(Glib::ustring const &message)
{
    _status.set_text(message);
    announce_status(_measure, message);
}

void CoverageWindow::clear(Glib::ustring const &message)
{
    _pending.disconnect();
    _channel.close();
    _timeout.disconnect();
    _cue.reset();
    _map.clear();
    _sample.reset();
    _steps.set_visible(false);
    _ramp_text.set_text({});
    _layer.set_model({});
    _preview.set_visible(false);
    _busy = false;
    _measure.set_label(_("_Measure"));
    _locate.set_sensitive(false);
    for (auto label : {&_peak, &_counts, &_amounts}) label->set_text({});
    status(message);
}

void CoverageWindow::measure(std::optional<unsigned> limit)
{
    if (!_doc) return;
    if (limit) _limit.set_text(std::to_string(*limit));
    clear({});
    auto const pages = std::max(1, _doc->getPageManager().getPageCount());
    unsigned page, ppi, maximum;
    if (!number(_page, page, 1, pages, Glib::ustring::compose(_("Choose a page from 1 to %1."), pages)) ||
        !number(_ppi, ppi, 1, 1200, _("Enter a whole resolution from 1 to 1200 ppi.")) ||
        !number(_limit, maximum, 0, 400, _("Enter a whole CMYK percentage from 1 to 400, or 0 for no limit."))) return;
    if (Colors::DocumentColors::mode(_doc) != Colors::Space::Type::CMYK) {
        return status(_("Ink coverage requires a CMYK document. This drawing is RGB."));
    }
    _busy = true;
    _measure.set_label(_("_Stop"));
    status(Glib::ustring::compose(_("Measuring page %1…"), page));
    _pending = Glib::signal_idle().connect([weak = weak_from_this(), page, ppi, maximum] {
        if (auto self = weak.lock(); self && self->_doc && self->_busy) self->start(page, ppi, maximum);
        return false;
    });
}

void CoverageWindow::start(unsigned page, unsigned ppi, unsigned limit)
{
    try {
        // Capture all document-owned data on the GTK thread. A closed
        // channel discards results even if delivery was already queued.
        auto scene = Ink::PlateScene::capture(*_doc, page);
        if (!_doc || !_busy) return;
        Ink::ProcessProfile press;
        std::string press_name;
        if (auto space = Colors::DocumentColors::assignedSpace(_doc)) {
            auto const profile = space->getProfile();
            press_name = profile->getName();
            press.intent = space->getIntent();
            try {
                press.bytes = profile->dumpData();
            } catch (Colors::CMS::CmsProfileError const &) {
                // A broken external profile must not hide valid ink readings.
            }
        }
        auto [sender, receiver] = Async::Channel::create();
        _channel = std::move(receiver);
        Async::fire_and_forget([weak = weak_from_this(), sender = std::move(sender),
                                scene = std::move(scene), press = std::move(press),
                                press_name = std::move(press_name), page, ppi, limit]() mutable {
            struct Stopped {};
            std::shared_ptr<Sample> result;
            try {
                auto checkpoint = [&] { if (!sender) throw Stopped{}; };
                checkpoint();
                result = std::make_shared<Sample>();
                result->page = page;
                result->ppi = ppi;
                result->limit = limit;
                result->area = scene.area;
                result->tile = Ink::render_plates(scene, ppi, {}, checkpoint);
                checkpoint();
                auto const maximum = limit ? std::optional<double>(limit) : std::nullopt;
                result->view = Ink::preview_plates(result->tile, maximum, 512, checkpoint, &press);
                if (result->view) result->steps = Ink::gradient_steps(scene, checkpoint);
                result->press_name = std::move(press_name);
                result->names = std::move(scene.names);
            } catch (Stopped const &) {
                return;
            } catch (std::exception const &) {
                result.reset();
            }
            sender.run([weak, result = std::move(result)] {
                if (auto self = weak.lock(); self && self->_doc) self->complete(result);
            });
        });
    } catch (std::exception const &e) {
        if (_doc) clear(Glib::ustring::compose(_("Could not measure this page. %1"), e.what()));
    }
}

void CoverageWindow::complete(std::shared_ptr<Sample> result)
{
    _channel.close();
    _busy = false;
    _measure.set_label(_("_Measure"));
    if (result && result->tile.status == Ink::RenderStatus::LimitExceeded) {
        return status(_("The page exceeds the sample size, ink or group limit. Try a lower resolution."));
    }
    if (!result || !result->view || result->names.size() != result->tile.plates.size()) {
        return status(_("Could not measure the page. Check the artwork and resolution."));
    }
    _sample = std::move(result);
    if (!_sample->steps.fills.empty()) {
        _ramp_text.set_text(describe_steps(_sample->steps));
        _steps.set_visible(true);
    }
    auto const &values = _sample->view->coverage;
    // Moving between paper, a spot and an unassessed area must not shift
    // the map under the pointer as the number of reading lines changes.
    auto rows = _amounts.create_pango_layout(_sample->names.size() > Ink::FirstSpot ? "0\n0\n0" : "0\n0");
    int w, h;
    rows->get_pixel_size(w, h);
    _amounts.set_size_request(-1, h);
    // Switching plates changes the legend. Reserve its wrapped lines
    // so the page and its marker do not jump as the warnings change.
    auto legend = _legend.create_pango_layout("0\n0\n0\n0");
    legend->get_pixel_size(w, h);
    _legend.set_size_request(-1, h);
    _legend.set_yalign(0);
    auto layers = Gtk::StringList::create({_("Combined CMYK"), _("Cyan"), _("Magenta"), _("Yellow"), _("Black")});
    for (auto i = std::size_t(Ink::FirstSpot); i < _sample->names.size(); ++i) {
        layers->append(Glib::ustring::compose(_("Spot %1 — %2"), i + 1 - Ink::FirstSpot, _sample->names[i]));
    }
    if (!_sample->view->process_rgb.empty()) layers->append(_("Process colors only"));
    _map.set_page(std::shared_ptr<Ink::PlatePreview const>(_sample, &*_sample->view),
                  _sample->tile.width, _sample->tile.height);
    _layer.set_model(layers);
    _layer.set_selected(0);
    _preview.set_visible(true);
    change_layer();
    _counts.set_text(Glib::ustring::compose(_("Page %1 at %2 ppi. %3 pixels measured, %4 unassessed."),
                                            _sample->page, _sample->ppi, values.assessed, values.unknown));
    if (!values.peak) return status(_("No CMYK samples could be assessed on this page."));
    Glib::ustring message = values.above_limit
        ? Glib::ustring::compose(_("%1 measured pixels exceed %2."), *values.above_limit, std::to_string(_sample->limit) + "%")
        : _("No process limit set.");
    if (values.unknown) message += _(" Unassessed areas may contain a higher total.");
    _status.set_text(message);
    announce_status(_measure, _peak.get_text() + ". " + message);
}

unsigned CoverageWindow::selected_plate() const
{
    auto const selected = _layer.get_selected();
    // The optional color view shares the total CMYK cursor and peak.
    if (_sample && !_sample->view->process_rgb.empty() && selected == _sample->names.size() + 1) return 0;
    return selected;
}

void CoverageWindow::change_layer()
{
    if (!_sample) return;
    auto const &view = *_sample->view;
    auto const layer = selected_plate();
    bool const colors = layer != _layer.get_selected();
    if (layer > _sample->names.size()) return;
    _cue.reset();
    _map.set_layer(layer, colors);
    if (!view.peaks.empty()) {
        auto const &peak = view.peaks[layer];
        auto const percent = std::format("{}%", std::round(peak.percent * 1000) / 1000);
        auto name = std::dynamic_pointer_cast<Gtk::StringObject>(_layer.get_selected_item());
        if (layer && name) {
            _peak.set_text(Glib::ustring::compose(_("Peak on %1 · %2"), name->get_string(), percent));
        } else {
            _peak.set_text(Glib::ustring::compose(_("Peak measured CMYK %1"), percent));
        }
        _locate.set_sensitive(peak.percent > 0 && _desktop && _desktop->getDesktopWidget());
    }
    Glib::ustring key = layer
        ? _("Darker means more ink on this plate, up to 100%.")
        : _("Darker means more CMYK, up to 400%.");
    if (colors) {
        key = _sample->press_name.empty() ? Glib::ustring(_("Sampled CMYK colors using the document profile."))
                                          : Glib::ustring::compose(_("Sampled CMYK colors using %1."), _sample->press_name);
        if (_sample->names.size() > Ink::FirstSpot) key += _(" Spot plates are hidden.");
        key += _(" Use Combined CMYK to check the limit.");
    } else if (!layer) {
        if (view.coverage.above_limit && *view.coverage.above_limit) {
            key += _(" Red stripes mark areas above the CMYK limit.");
        }
        if (view.process_rgb.empty() && view.coverage.assessed) {
            key += _sample->press_name.empty() ? _(" Assign a CMYK profile for a color preview.")
                                               : _(" Color preview unavailable for this profile.");
        }
    }
    if (view.coverage.unknown) {
        key += _(" Yellow hatching marks unassessed areas.");
        if (!layer && !colors && view.coverage.above_limit && *view.coverage.above_limit) {
            key += _(" Red and yellow checks mean both.");
        }
    }
    _legend.set_text(key + _("\nClick or use arrow keys to read a pixel. Home finds the peak. Enter zooms to the point."));
    if (_layer.has_focus()) announce_status(_layer, colors ? key + " " + _peak.get_text() : _peak.get_text());
}

void CoverageWindow::read_sample(int x, int y)
{
    if (!_sample) return;
    auto const &tile = _sample->tile;
    auto const total = Ink::process_percent(tile, x, y);
    if (!total) {
        _amounts.set_text(Glib::ustring::compose(_("Pixel (%1, %2) · Unassessed"), x, y));
    } else {
        auto const index = y * tile.width + x;
        auto const ink = [&](std::size_t plane) {
            auto const amount = tile.data[plane * tile.unknown.size() + index];
            return std::format("{}%", std::round(100000. * std::clamp(amount, 0.f, 1.f)) / 1000);
        };
        auto reading = Glib::ustring::compose(_("Pixel (%1, %2) · CMYK %3"), x, y, std::format("{}%", *total));
        if (_sample->limit && *total > _sample->limit) reading += _(" · Above limit");
        reading += Glib::ustring::compose(_("\nC %1    M %2    Y %3    K %4"),
                                          ink(Ink::Cyan), ink(Ink::Magenta), ink(Ink::Yellow), ink(Ink::Black));
        auto const layer = selected_plate();
        if (layer > Ink::FirstSpot && layer <= _sample->names.size()) {
            reading += Glib::ustring::compose(_("\n%1 · %2"), _sample->names[layer - 1], ink(layer - 1));
        } else if (_sample->names.size() == Ink::FirstSpot + 1) {
            reading += Glib::ustring::compose(_("\nSpot 1 · %1"), ink(Ink::FirstSpot));
        } else if (_sample->names.size() > Ink::FirstSpot) {
            unsigned present = 0;
            for (std::size_t i = Ink::FirstSpot; i < _sample->names.size(); ++i) {
                if (tile.data[i * tile.unknown.size() + index] > 0) ++present;
            }
            reading += Glib::ustring::compose(_("\nSpot inks here · %1 of %2"), present, _sample->names.size() - Ink::FirstSpot);
        }
        _amounts.set_text(reading);
    }
    if (_map.has_focus()) announce_status(_map, _amounts.get_text());
}

void CoverageWindow::locate(int x, int y)
{
    if (!_sample || !_desktop || !_desktop->getDesktopWidget()) return;
    // The last sample may cover only part of a pixel at the page edge.
    auto const step = 96. / _sample->ppi;
    auto const centre = [&](std::size_t i, double length) { return (step * i + std::min(length, step * (i + 1))) / 2; };
    auto const offset = Geom::Point(centre(x, _sample->area.width()), centre(y, _sample->area.height()));
    auto const point = _desktop->doc2dt(_sample->area.min() + offset);
    _timeout.disconnect();
    _cue.reset();
    _desktop->set_display_area(Geom::Rect(point, point).expandedBy(96), 8);
    if (!_desktop || !_sample || !_desktop->getCanvasTemp() || !_desktop->getCanvas()) return;
    auto const pixel = 1. / _desktop->getCanvas()->get_scale_factor();
    auto const box = Geom::Rect(point, point).expandedBy(10. / _desktop->current_zoom());
    _cue = make_canvasitem<CanvasItemRect>(_desktop->getCanvasTemp(), box);
    _cue->set_pickable(false);
    _cue->set_stroke(0x00ffffff);
    _cue->set_stroke_width(pixel);
    _cue->set_outline(0x101820ff);
    _cue->set_outline_width(pixel);
    _timeout = Glib::signal_timeout().connect([this] { _cue.reset(); return false; }, 3000);
}

auto &windows()
{
    static std::map<SPDesktop *, std::shared_ptr<CoverageWindow>> instances;
    return instances;
}

} // namespace

void show_ink_coverage(SPDesktop &desktop, std::optional<unsigned> limit)
{
    if (!desktop.getDocument()) return;
    auto &window = windows()[&desktop];
    if (!window || !window->get_visible()) {
        window = std::make_shared<CoverageWindow>(desktop);
        window->signal_hide().connect([key = &desktop, weak = window->weak_from_this()] {
            Glib::signal_idle().connect_once([key, weak] {
                auto it = windows().find(key);
                if (it != windows().end() && it->second == weak.lock() && !it->second->get_visible()) {
                    windows().erase(it);
                }
            });
        });
        window->present();
        window->measure(limit);
    } else {
        window->present();
        if (limit) window->measure(limit);
    }
}

} // namespace Inkscape::UI::Dialog

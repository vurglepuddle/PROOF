// SPDX-License-Identifier: GPL-2.0-or-later
#include "ink-coverage-window.h"

#include <algorithm>
#include <charconv>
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
#include <gtkmm/entry.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/window.h>
#include <sigc++/scoped_connection.h>

#include "async/async.h"
#include "async/channel.h"
#include "colors/document-colors.h"
#include "colors/ink/plate-scene.h"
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

namespace Inkscape::UI::Dialog {
namespace {

struct Sample {
    Ink::InkTile tile;
    std::optional<Ink::ProcessCoverage> coverage;
    Geom::Rect area;
    std::vector<std::string> names;
    unsigned page = 1, ppi = 96, limit = 0;
};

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
    void locate();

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
    Gtk::Label _scope, _peak, _counts, _amounts, _status;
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
    set_default_size(560, 410);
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
    _status.set_name("CoverageStatus");
    for (auto label : {&_scope, &_peak, &_counts, &_amounts, &_status}) {
        label->set_xalign(0);
        label->set_wrap();
        label->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        label->set_hexpand();
        _body.append(*label);
    }
    for (auto label : {&_peak, &_counts, &_amounts}) label->set_selectable(true);

    _root.append(_buttons);
    _measure.set_name("CoverageMeasure");
    _measure.add_css_class("suggested-action");
    _locate.set_name("CoverageLocate");
    _locate.set_sensitive(false);
    _locate.set_tooltip_text(_("Zoom to the first measured peak and mark it briefly with a cyan box."));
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
    _locate.signal_clicked().connect([this] { locate(); });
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
    entry.set_input_purpose(Gtk::InputPurpose::DIGITS);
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
    auto const input = entry.get_text();
    auto const end = input.c_str() + input.bytes();
    auto const result = std::from_chars(input.c_str(), end, value);
    if (result.ec == std::errc{} && end == result.ptr && value >= low && value <= high) return true;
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
    _sample.reset();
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
        auto [sender, receiver] = Async::Channel::create();
        _channel = std::move(receiver);
        Async::fire_and_forget([weak = weak_from_this(), sender = std::move(sender),
                                scene = std::move(scene), page, ppi, limit]() mutable {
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
                result->coverage = Ink::measure_process(result->tile, limit ? std::optional<double>(limit) : std::nullopt);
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
    if (!result || !result->coverage) return status(_("Could not measure the page. Check the artwork and resolution."));
    _sample = std::move(result);
    auto const &values = *_sample->coverage;
    _counts.set_text(Glib::ustring::compose(_("Page %1 at %2 ppi. %3 pixels measured, %4 unassessed."),
                                            _sample->page, _sample->ppi, values.assessed, values.unknown));
    if (!values.peak) return status(_("No CMYK samples could be assessed on this page."));
    auto const &peak = *values.peak;
    _peak.set_text(Glib::ustring::compose(_("Peak measured CMYK %1"), std::format("{}%", peak.percent)));
    auto const &tile = _sample->tile;
    auto const index = peak.y * tile.width + peak.x;
    auto const ink = [&](Ink::InkId id) {
        return std::format("{:.2f}%", 100. * std::clamp(tile.data[id * tile.unknown.size() + index], 0.f, 1.f));
    };
    _amounts.set_text(Glib::ustring::compose(
        _("First peak at pixel (%1, %2) from the top left, starting at zero.\nC %3    M %4    Y %5    K %6"),
        peak.x, peak.y, ink(Ink::Cyan), ink(Ink::Magenta), ink(Ink::Yellow), ink(Ink::Black)));
    _locate.set_sensitive(peak.percent > 0 && _desktop && _desktop->getDesktopWidget());
    Glib::ustring message = values.above_limit
        ? Glib::ustring::compose(_("%1 measured pixels exceed %2."), *values.above_limit, std::to_string(_sample->limit) + "%")
        : _("No process limit set.");
    if (values.unknown) message += _(" Unassessed areas may contain a higher total.");
    _status.set_text(message);
    announce_status(_measure, _peak.get_text() + ". " + message);
}

void CoverageWindow::locate()
{
    if (!_sample || !_sample->coverage->peak || !_desktop || !_desktop->getDesktopWidget()) return;
    auto const &peak = *_sample->coverage->peak;
    // The last sample may cover only part of a pixel at the page edge.
    auto const step = 96. / _sample->ppi;
    auto const centre = [&](std::size_t i, double length) { return (step * i + std::min(length, step * (i + 1))) / 2; };
    auto const offset = Geom::Point(centre(peak.x, _sample->area.width()), centre(peak.y, _sample->area.height()));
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

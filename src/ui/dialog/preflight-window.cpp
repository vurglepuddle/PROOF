// SPDX-License-Identifier: GPL-2.0-or-later
#include "preflight-window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtk/gtk.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/expander.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/textbuffer.h>
#include <gtkmm/textview.h>
#include <gtkmm/window.h>
#include <sigc++/scoped_connection.h>

#include "desktop.h"
#include "display/control/canvas-item-ptr.h"
#include "display/control/canvas-item-rect.h"
#include "document.h"
#include "extension/internal/pdfoutput/page-bleed.h"
#include "inkscape-window.h"
#include "object/sp-item.h"
#include "preflight/report.h"
#include "preflight/text.h"
#include "preferences.h"
#include "selection.h"
#include "ui/widget/canvas.h"
#include "ui/widget/drop-down-list.h"

namespace Inkscape::UI::Dialog {
namespace {

namespace PageBleed = Extension::Internal::PdfBuilder::PageBleed;

char const *severity(Preflight::Severity value)
{
    switch (value) {
        case Preflight::Severity::Problem: return _("Problem");
        case Preflight::Severity::Warning: return _("Warning");
        case Preflight::Severity::NotChecked: return _("Not checked");
    }
    return "";
}

// The choices in the filter after All findings, in the order of the report.
struct Category {
    char const *id;
    Preflight::Severity severity;
};
constexpr Category CATEGORIES[] = {{"problems", Preflight::Severity::Problem},
                                   {"warnings", Preflight::Severity::Warning},
                                   {"unchecked", Preflight::Severity::NotChecked}};

char const *category_name(Preflight::Severity value)
{
    switch (value) {
        case Preflight::Severity::Problem: return _("Problems");
        case Preflight::Severity::Warning: return _("Warnings");
        case Preflight::Severity::NotChecked: return _("Not checked");
    }
    return "";
}

void readable(Gtk::Label &label)
{
    label.set_xalign(0);
    label.set_wrap();
    label.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    label.set_hexpand();
}

Glib::ustring quoted_name(Glib::ustring const &text)
{
    // Keep significant spaces and distinguish an actual line break from
    // a literal backslash followed by n. The view takes plain text only.
    Glib::ustring name = "\"";
    for (auto c : text) {
        switch (c) {
            case '"':  name += "\\\""; break;
            case '\\': name += "\\\\"; break;
            case '\n': name += "\\n"; break;
            case '\r': name += "\\r"; break;
            case '\t': name += "\\t"; break;
            case 0x0085: name += "\\u0085"; break;
            case 0x2028: name += "\\u2028"; break;
            case 0x2029: name += "\\u2029"; break;
            default: name += c; break;
        }
    }
    name += '"';
    return name;
}

Glib::ustring ink_line(Preflight::SpotUse const &ink)
{
    auto const name = quoted_name(ink.name);
    if (ink.pages.empty()) return Glib::ustring::compose(_("%1    ·    Page unknown"), name);

    std::string pages;
    for (std::size_t i = 0; i < ink.pages.size(); ++i) {
        if (i) pages += ", ";
        auto const first = ink.pages[i];
        pages += std::to_string(first);
        while (i + 1 < ink.pages.size() && ink.pages[i + 1] == ink.pages[i] + 1) ++i;
        if (ink.pages[i] != first) pages += "–" + std::to_string(ink.pages[i]);
    }
    auto line = Glib::ustring::compose(ink.pages.size() == 1 ? _("%1    ·    Page %2") : _("%1    ·    Pages %2"),
                                      name, pages);
    if (ink.unplaced) line += _("    ·    Additional use with no page number");
    return line;
}

Glib::ustring finding_detail(Preflight::Finding const &finding, SPDocument const &doc)
{
    auto const page = finding.page ? Glib::ustring::compose(_("Page %1"), finding.page) : Glib::ustring(_("No page"));
    auto text = Glib::ustring::compose(_("%1    ·    %2"), severity(finding.severity), page);
    auto identify = [&](char const *format, std::string const &id) {
        if (id.empty()) return;
        text += "\n" + Glib::ustring::compose(format, id);
        if (auto object = doc.getObjectById(id)) {
            if (auto name = object->label(); name && *name) text += "    " + quoted_name(name);
        }
    };
    if (finding.object == finding.source) {
        identify(_("Object and source    #%1"), finding.object);
    } else {
        identify(_("Object    #%1"), finding.object);
        identify(_("Source    #%1"), finding.source);
    }
    text += "\n\n" + Preflight::describe(finding);
    // Stroke widths bound the minimum. A rounding interval can give the same displayed value twice.
    if (auto const &m = finding.value; m && m->low != m->high) {
        auto const low = Glib::ustring::format(m->low);
        auto const high = Glib::ustring::format(m->high);
        if (low != high) {
            auto const range = finding.rule == Preflight::Rule::LowResolution ? _("Resolution    %1–%2 ppi")
                             : finding.rule == Preflight::Rule::SmallType ? _("Type size    %1–%2 pt")
                             : _("Bounds on minimum stroke width    %1–%2 pt");
            text += "\n" + Glib::ustring::compose(range, low, high);
        }
    }
    return text;
}

// Focus can leave an entry before Recheck runs. Keep the last valid
// adjustment and leave an unfinished number visible for correction.
class PolicyField final : public Gtk::SpinButton
{
public:
    PolicyField()
    {
        set_update_policy(UpdatePolicy::IF_VALID);
        signal_input().connect([this](double &value) {
            _unfinished = !read(value);
            return _unfinished ? GTK_INPUT_ERROR : 1;
        }, false);
        signal_output().connect([this] { return std::exchange(_unfinished, false); }, false);
    }

    bool read(double &value) const
    {
        auto const text = get_text();
        char *end = nullptr;
        value = g_strtod(text.c_str(), &end);
        double low, high;
        get_range(low, high);
        if (end == text.c_str() || *end || !std::isfinite(value) || value < low || value > high) return false;
        if (!get_digits()) return value == std::floor(value);
        // Only the optional margin starts at zero. An extra decimal must
        // never turn the check off or use a different limit from the display.
        return low != 0 || value == std::round(value * 100.) / 100.;
    }

private:
    bool _unfinished = false;
};

class PreflightWindow final : public Gtk::Window, public std::enable_shared_from_this<PreflightWindow>
{
public:
    explicit PreflightWindow(SPDesktop &desktop);
    void recheck();

private:
    void changed();
    void bleed_options();
    void show_inks();
    /// Offer the categories of the current report with their counts, starting at all findings.
    void show_filter();
    void show_categories(int active);
    void apply_filter(Gtk::Widget &control);
    /// Document page number, zero for unplaced findings, or none for the full report.
    std::optional<unsigned> page_filter() const;
    /// The chosen category, or none for all findings.
    std::optional<Preflight::Severity> filter() const;
    Glib::ustring report_status() const;
    void check(Preflight::Policy const &policy);
    void show_page(std::size_t offset);
    Preflight::Finding const *finding(Gtk::ListBoxRow *row) const;
    void show_finding(Gtk::ListBoxRow *row);
    SPItem *target(Gtk::ListBoxRow *row) const;
    void select(Gtk::ListBoxRow *row);
    void field(char const *label, char const *name, Gtk::SpinButton &spin, int x, int y,
               double value, double step, int digits, double minimum = .01);

    SPDesktop *_desktop;
    SPDocument *_doc;
    std::optional<Preflight::Report> _report;
    static constexpr std::size_t page_size = 50;
    std::size_t _offset = 0; ///< Of the first row, in _shown.
    std::vector<std::size_t> _shown; ///< Places in the report of the findings that pass the filter.
    bool _filling = false;

    Gtk::Box _root{Gtk::Orientation::VERTICAL, 12};
    Gtk::Box _body{Gtk::Orientation::VERTICAL, 12};
    Gtk::Box _heading{Gtk::Orientation::HORIZONTAL, 12};
    Gtk::Label _scope, _counts, _summary, _status, _range;
    Gtk::Expander _inks;
    Gtk::TextView _ink_names;
    Gtk::Grid _settings;
    PolicyField _scale, _ppi, _type, _line, _margin, _cmyk;
    Gtk::SpinButton *_invalid = nullptr;
    Gtk::CheckButton _bleed{_("Include document _bleed in this check"), true};
    Gtk::CheckButton _custom{_("Use sa_ved custom PDF bleed in this check"), true}, _trim{_("Tr_im only"), true};
    PageBleed::Sides _saved_bleed{};
    Gtk::Button _recheck{_("_Recheck"), true}, _close{_("_Close"), true};
    Gtk::Button _previous{_("_Previous"), true}, _next{_("_Next"), true}, _go{_("_Go to object"), true};
    Gtk::ScrolledWindow _scroll;
    Gtk::Box _results{Gtk::Orientation::HORIZONTAL, 12}; ///< The status and the filter, right above the list.
    Gtk::Box _filter_box{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::ComboBoxText _filter;
    Gtk::Label _page_label{_("P_age:"), true};
    UI::Widget::DropDownList _page_filter;
    Gtk::MenuButton _details;
    Gtk::TextView _detail_text;
    Gtk::ListBox _list;
    Gtk::Box _footer{Gtk::Orientation::HORIZONTAL, 8};

    std::vector<sigc::scoped_connection> _connections;
    sigc::scoped_connection _pending;
    CanvasItemPtr<CanvasItemRect> _cue;
    sigc::scoped_connection _cue_timeout;
};

PreflightWindow::PreflightWindow(SPDesktop &desktop)
    : _desktop(&desktop), _doc(desktop.getDocument())
{
    set_name("PreflightWindow");
    set_title(Glib::ustring::compose(_("Preflight — %1"), _doc->getDocumentName() ? _doc->getDocumentName() : _("Untitled")));
    set_hide_on_close();
    if (desktop.getDesktopWidget()) {
        if (auto parent = desktop.getInkscapeWindow()) set_transient_for(*parent);
    }
    set_default_size(840, 680);
    set_child(_root);
    _root.set_margin(18);
    // At large text sizes the scope, limits and summary must also be able
    // to scroll. Keep only the navigation and close controls fixed.
    _scroll.set_child(_body);
    _scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    _scroll.set_min_content_height(230);
    _scroll.set_vexpand();
    _root.append(_scroll);
    _body.set_margin_end(10);
    for (auto label : {&_scope, &_counts, &_summary, &_status}) readable(*label);
    _scope.set_text(_("Advisory checks on the document at final size. The exported PDF and total ink coverage are outside this check."));
    _body.append(_scope);

    Preflight::Policy policy;
    _settings.set_column_spacing(12);
    _settings.set_row_spacing(8);
    field(_("_Output scale (%)"), "PreflightScale", _scale, 0, 0, policy.output_scale * 100, 1, 2);
    field(_("Minimum resol_ution (ppi)"), "PreflightPpi", _ppi, 2, 0, policy.minimum_ppi, 1, 0, 1);
    field(_("Minimum _type (pt)"), "PreflightType", _type, 0, 1, policy.minimum_em_pt, .5, 2);
    field(_("Minimum _line (pt)"), "PreflightLine", _line, 2, 1, policy.minimum_line_pt, .05, 2);
    field(_("Text _margin (mm)"), "PreflightTextMargin", _margin, 0, 2, policy.text_margin_mm, .1, 2, 0);
    _margin.set_width_chars(9);
    _margin.set_tooltip_text(_("Approximate distance from live text bounds to the nearest trim edge in mm at final size. "
                               "Text converted to paths is excluded. Set to 0 to turn off."));
    field(_("CMY_K limit (%)"), "PreflightCmykLimit", _cmyk, 2, 2, policy.maximum_cmyk_percent, 1, 0, 0);
    _cmyk.set_range(0, 400);
    _cmyk.set_tooltip_text(_("Sum of C, M, Y and K in a source colour, gradient stop, mesh corner or supported picture pixel. "
                             "Excludes spot inks and the effects of overlapping artwork."));
    auto hint = Gtk::make_managed<Gtk::Label>(
        _("Text margin checks the gap to trim. CMYK limit checks individual colours. Set either to 0 to turn it off."));
    readable(*hint);
    _settings.attach(*hint, 0, 3, 4, 1);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_margin.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   hint->gobj(), nullptr, -1);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_cmyk.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   hint->gobj(), nullptr, -1);
    bleed_options();
    _recheck.set_name("PreflightRecheck");
    _recheck.set_valign(Gtk::Align::CENTER);
    _recheck.add_css_class("suggested-action");
    _body.append(_settings);

    _counts.set_name("PreflightCounts");
    _counts.add_css_class("title-2");
    _summary.set_name("PreflightSummary");
    _status.set_name("PreflightStatus");
    _heading.append(_counts);
    _heading.append(_recheck);
    _body.append(_heading);
    _body.append(_summary);
    _inks.set_name("PreflightSpotInks");
    _inks.set_use_underline();
    _inks.set_visible(false);
    auto panel = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    auto scope = Gtk::make_managed<Gtk::Label>(
        _("Named spot paints in the source artwork. This list excludes pattern, marker and mask contents. "
          "Verify the final plates in the exported PDF."));
    readable(*scope);
    panel->append(*scope);
    auto scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll->set_has_frame();
    scroll->set_min_content_height(72);
    scroll->set_max_content_height(168);
    scroll->set_propagate_natural_height();
    _ink_names.set_name("PreflightSpotInkList");
    _ink_names.set_tooltip_text(_("Ink names are quoted. A line break appears as \\n and a backslash as \\\\."));
    _ink_names.set_editable(false);
    _ink_names.set_accepts_tab(false);
    _ink_names.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    _ink_names.set_pixels_below_lines(5);
    _ink_names.set_left_margin(8);
    _ink_names.set_right_margin(8);
    _ink_names.set_top_margin(6);
    gtk_accessible_update_property(GTK_ACCESSIBLE(_ink_names.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Source spot inks and page numbers"), -1);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_ink_names.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   scope->gobj(), nullptr, -1);
    scroll->set_child(_ink_names);
    panel->append(*scroll);
    _inks.set_child(*panel);
    _body.append(_inks);

    auto show = Gtk::make_managed<Gtk::Label>(_("S_how:"), true);
    show->set_mnemonic_widget(_filter);
    _filter.set_name("PreflightFilter");
    _filter.set_tooltip_text(_("Choose which findings to list. Counts follow the selected page."));
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_filter.gobj()),
                                   GTK_ACCESSIBLE_RELATION_LABELLED_BY, show->gobj(), nullptr,
                                   GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _status.gobj(), nullptr, -1);
    // Scrolling the page with the wheel must not hide findings when the pointer gets over the closed
    // filter. Its open list has a surface of its own and still scrolls.
    for (Gtk::Widget *control : std::array<Gtk::Widget *, 2>{&_filter, &_page_filter}) {
        auto wheel = Gtk::EventControllerScroll::create();
        wheel->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
        wheel->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        gtk_event_controller_set_propagation_limit(GTK_EVENT_CONTROLLER(wheel->gobj()), GTK_LIMIT_SAME_NATIVE);
        wheel->signal_scroll().connect([](double, double) { return true; }, false);
        control->add_controller(wheel);
    }
    _filter.signal_changed().connect([this] { apply_filter(_filter); });
    _page_filter.set_name("PreflightPageFilter");
    _page_filter.set_tooltip_text(_("Choose a document page. No page includes document-wide findings and unknown locations."));
    _page_label.set_mnemonic_widget(_page_filter);
    _page_label.set_margin_start(10);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_page_filter.gobj()),
                                   GTK_ACCESSIBLE_RELATION_LABELLED_BY, _page_label.gobj(), nullptr,
                                   GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _status.gobj(), nullptr, -1);
    _page_filter.signal_changed().connect([this] {
        if (_filling || !_report) return;
        show_categories(std::max(0, _filter.get_active_row_number()));
        apply_filter(_page_filter);
    });
    _filter_box.append(*show);
    _filter_box.append(_filter);
    _filter_box.append(_page_label);
    _filter_box.append(_page_filter);
    _filter_box.set_valign(Gtk::Align::CENTER);
    _filter_box.set_visible(false);
    _results.append(_status);
    _results.append(_filter_box);
    _body.append(_results);
    _list.set_name("PreflightFindings");
    _list.set_show_separators();
    _list.set_selection_mode(Gtk::SelectionMode::SINGLE);
    _list.set_activate_on_single_click(false);
    _body.append(_list);
    // It wraps, as the name of a category mustn't make a small window wider.
    readable(_range);
    _range.set_name("PreflightRange");
    _previous.set_name("PreflightPrevious");
    _next.set_name("PreflightNext");
    // Keep long IDs and labels selectable without expanding the footer or taking Enter from the list.
    _details.set_name("PreflightDetails");
    _details.set_label(_("_Details"));
    _details.set_use_underline();
    _details.set_direction(Gtk::ArrowType::UP);
    _details.set_tooltip_text(_("Read and copy the selected finding, including object and source IDs."));
    _detail_text.set_name("PreflightFindingText");
    _detail_text.set_editable(false);
    _detail_text.set_accepts_tab(false);
    _detail_text.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    _detail_text.set_right_margin(8);
    gtk_accessible_update_property(GTK_ACCESSIBLE(_detail_text.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Selected preflight finding"), -1);
    auto view = Gtk::make_managed<Gtk::ScrolledWindow>();
    view->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    view->set_size_request(340, -1);
    view->set_min_content_height(140);
    view->set_max_content_height(240);
    view->set_propagate_natural_height();
    view->set_child(_detail_text);
    auto popover = Gtk::make_managed<Gtk::Popover>();
    popover->set_child(*view);
    _details.set_popover(*popover);
    _details.set_sensitive(false);
    _footer.append(_previous);
    _footer.append(_next);
    _footer.append(_range);
    _footer.append(_details);
    _footer.append(_go);
    _footer.append(_close);
    _root.append(_footer);

    _go.set_name("PreflightGo");
    _recheck.signal_clicked().connect([this] { recheck(); });
    _close.signal_clicked().connect([this] { close(); });
    _list.signal_row_selected().connect(sigc::mem_fun(*this, &PreflightWindow::show_finding));
    _list.signal_row_activated().connect([this](auto row) { select(row); });
    _go.signal_clicked().connect([this] { select(_list.get_selected_row()); });
    _previous.signal_clicked().connect([this] { if (_offset >= page_size) show_page(_offset - page_size); });
    _next.signal_clicked().connect([this] { show_page(_offset + page_size); });
    auto keys = Gtk::EventControllerKey::create();
    gtk_event_controller_set_name(GTK_EVENT_CONTROLLER(keys->gobj()), "PreflightEscape");
    keys->signal_key_pressed().connect([this](guint key, guint, Gdk::ModifierType) {
        if (key != GDK_KEY_Escape) return false;
        if (_details.get_popover()->get_visible()) {
            _details.popdown();
            return true;
        }
        close();
        return true;
    }, false);
    add_controller(keys);

    set_focus(_recheck);
    signal_close_request().connect([this] { unset_focus(); return false; }, false);
    auto dismiss = [this](auto...) { unset_focus(); hide(); };
    _connections.emplace_back(desktop.connectDestroy(dismiss));
    _connections.emplace_back(desktop.connectDocumentReplaced(dismiss));
    _connections.emplace_back(desktop.signal_zoom_changed.connect([this](double) { _cue.reset(); }));
    _connections.emplace_back(desktop.getSelection()->connectChanged([this](auto) { _cue.reset(); }));
    _connections.emplace_back(_doc->connectDestroy(dismiss));
    _connections.emplace_back(_doc->connectModified([this](unsigned) { changed(); }));
    _connections.emplace_back(_doc->connectCommit([this] { changed(); }));
    _connections.emplace_back(_doc->connectReconstructionStart([this] { changed(); }));
    signal_hide().connect([this] {
        _cue_timeout.disconnect();
        _cue.reset();
        _pending.disconnect();
        _connections.clear();
        _report.reset();
        _desktop = nullptr;
        _doc = nullptr;
    });
}

void PreflightWindow::field(char const *text, char const *name, Gtk::SpinButton &spin, int x, int y,
                            double value, double step, int digits, double minimum)
{
    auto label = Gtk::make_managed<Gtk::Label>(text, true);
    readable(*label);
    label->set_mnemonic_widget(spin);
    spin.set_name(name);
    spin.set_numeric();
    spin.set_range(minimum, 100000.);
    spin.set_digits(digits);
    spin.set_increments(step, 10 * step);
    spin.set_width_chars(6);
    spin.set_value(value);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(spin.gobj()), GTK_ACCESSIBLE_RELATION_ERROR_MESSAGE,
                                   _status.gobj(), nullptr, -1);
    spin.signal_changed().connect([this] {
        if (_invalid) {
            _invalid->reset_state(Gtk::Accessible::State::INVALID);
            _invalid->remove_css_class("error");
            _invalid = nullptr;
            _status.set_text(_("The document or limits changed. Recheck to see current findings."));
        }
        changed();
    });
    spin.signal_value_changed().connect([this] { changed(); });
    _settings.attach(*label, x, y);
    _settings.attach(spin, x + 1, y);
}

void PreflightWindow::bleed_options()
{
    // Snapshot the saved plan once. Comparing other plans here must never
    // change the PDF preferences or reset the user's choice on Recheck.
    auto prefs = Preferences::get();
    Glib::ustring const prefix = "/extensions/org.inkscape.output.pdf.capypdf.";
    bool const document = prefs->getBool(prefix + "usePageBleed", true) ||
                          prefs->getString(prefix + "textToPath") == "LaTeX";
    if (!document) {
        for (std::size_t i = 0; i < _saved_bleed.size(); ++i) {
            _saved_bleed[i] = PageBleed::points(prefs->getDouble(prefix + PageBleed::KEYS[i]));
        }
    }
    _bleed.set_name("PreflightBleed");
    _bleed.set_active(document);
    _bleed.set_tooltip_text(_("This reads the saved PDF setting when the window opens. Change the actual PDF under Marks and Bleeds."));
    _bleed.signal_toggled().connect([this] { changed(); });
    if (_saved_bleed == PageBleed::Sides{}) {
        _settings.attach(_bleed, 0, 4, 4, 1);
        return;
    }

    _bleed.set_label(_("Document _bleed"));
    _trim.set_name("PreflightTrimOnly");
    _custom.set_name("PreflightCustomBleed");
    for (auto button : {&_trim, &_custom}) {
        button->set_group(_bleed);
        button->set_tooltip_text(_("This changes only the check. Change the actual PDF under Marks and Bleeds."));
        button->signal_toggled().connect([this] { changed(); });
    }
    _custom.set_active(true);
    _settings.attach(_bleed, 0, 4, 2, 1);
    _settings.attach(_trim, 2, 4, 2, 1);
    _settings.attach(_custom, 0, 5, 4, 1);
    auto const &[top, right, bottom, left] = _saved_bleed;
    auto details = Gtk::make_managed<Gtk::Label>(Glib::ustring::compose(
        _("Saved PDF bleed    Top %1 pt    Right %2 pt    Bottom %3 pt    Left %4 pt"), top, right, bottom, left));
    details->set_name("PreflightBleedAmounts");
    readable(*details);
    _settings.attach(*details, 0, 6, 4, 1);
}

void PreflightWindow::changed()
{
    _cue.reset();
    if (!_report) return;
    _report.reset();
    show_page(0);
    _status.set_text(_("The document or limits changed. Recheck to see current findings."));
}

void PreflightWindow::recheck()
{
    if (!_doc || _pending.connected()) return;
    _recheck.grab_focus();
    Preflight::Policy policy;
    auto accept = [this](PolicyField &field, double &value, char const *message) {
        if (field.read(value)) {
            field.set_value(value);
            return true;
        }
        changed();
        _invalid = &field;
        _status.set_text(message);
        field.add_css_class("error");
        gtk_accessible_update_state(GTK_ACCESSIBLE(field.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                    GTK_ACCESSIBLE_INVALID_TRUE, -1);
        field.grab_focus();
        field.select_region(0, -1);
        return false;
    };
    if (!accept(_scale, policy.output_scale, _("Enter an output scale from 0.01% to 100000%.")) ||
        !accept(_ppi, policy.minimum_ppi, _("For minimum resolution, enter a whole number from 1 to 100000 ppi.")) ||
        !accept(_type, policy.minimum_em_pt, _("Enter a minimum type size from 0.01 to 100000 pt.")) ||
        !accept(_line, policy.minimum_line_pt, _("Enter a minimum line width from 0.01 to 100000 pt.")) ||
        !accept(_margin, policy.text_margin_mm,
                _("Enter a text margin from 0.01 to 100000 mm with up to two decimal places, or 0 to turn off.")) ||
        !accept(_cmyk, policy.maximum_cmyk_percent,
                _("Enter a whole CMYK percentage from 1 to 400, or 0 to turn off."))) return;
    policy.output_scale /= 100;
    policy.include_page_bleed = _bleed.get_active();
    if (_custom.get_active()) policy.custom_bleed_pt = _saved_bleed;
    _report.reset();
    show_page(0);
    _status.set_text(_("Checking the document…"));
    _settings.set_sensitive(false);
    // Let the window paint before inspecting the live layout on the GTK thread.
    _pending = Glib::signal_idle().connect([weak = weak_from_this(), policy] {
        if (auto window = weak.lock(); window && window->_doc) window->check(policy);
        return false;
    });
}

void PreflightWindow::check(Preflight::Policy const &policy)
{
    try {
        auto report = Preflight::inspect(*_doc, policy);
        if (!_doc) return;
        _report = std::move(report);
    } catch (std::exception const &error) {
        g_warning("Preflight: %s", error.what());
        _status.set_text(_("Preflight could not finish. Recheck the document."));
    }
    _settings.set_sensitive(true);
    if (!_report) return;
    using enum Preflight::Severity;
    auto const &r = *_report;
    _counts.set_text(Glib::ustring::compose(_("Problems %1    Warnings %2    Not checked %3"),
                                           r.count(Problem), r.count(Warning), r.count(NotChecked)));
    _summary.set_text(Glib::ustring::compose(_("Pages %1    Placements %2    Pictures %3    Text objects %4    Spot paints %5"),
                                            r.pages.size(), r.placements, r.pictures, r.text_objects, r.spot_paints));
    show_inks();
    show_filter();
    show_page(0);
}

void PreflightWindow::show_inks()
{
    auto buffer = _ink_names.get_buffer();
    if (!_report || (_report->spot_inks.empty() && !_report->spot_inks_truncated && !_report->truncated)) {
        _inks.set_visible(false);
        _inks.set_label("");
        buffer->set_text("");
        return;
    }
    auto const &r = *_report;
    bool const partial = r.spot_inks_truncated || r.truncated;
    _inks.set_label(Glib::ustring::compose(partial ? _("_Source spot inks (%1 shown, list incomplete)")
                                                   : _("_Source spot inks (%1)"), r.spot_inks.size()));
    Glib::ustring text;
    for (auto const &ink : r.spot_inks) {
        if (!text.empty()) text += '\n';
        text += ink_line(ink);
    }
    if (text.empty()) text = _("No named spot paints were found before the check stopped.");
    buffer->set_text(text);
    buffer->place_cursor(buffer->begin());
    _inks.set_visible(true);
}

void PreflightWindow::show_filter()
{
    bool const useful = _report && !_report->findings.empty();
    // An edit can take the filter away while it has the focus. Recheck is what comes next then.
    auto const focus = get_focus();
    if (!useful && focus && focus->is_ancestor(_filter_box)) _recheck.grab_focus();
    _filling = true;
    _page_filter.remove_all();
    bool const multiple = useful && _report->pages.size() > 1;
    _page_label.set_visible(multiple);
    _page_filter.set_visible(multiple);
    _results.set_orientation(multiple ? Gtk::Orientation::VERTICAL : Gtk::Orientation::HORIZONTAL);
    _results.set_spacing(multiple ? 6 : 12);
    if (multiple) {
        // Keep page numbers aligned with the menu indices. Zero still means all pages in the menu.
        std::vector<std::size_t> counts(_report->pages.size() + 1);
        for (auto const &f : _report->findings) {
            if (f.page < counts.size()) ++counts[f.page];
        }
        _page_filter.append(Glib::ustring::compose(_("All pages (%1)"), _report->findings.size()));
        for (unsigned i = 1; i < counts.size(); ++i) {
            _page_filter.append(Glib::ustring::compose(_("Page %1 (%2)"), i, counts[i]));
        }
        if (counts[0]) _page_filter.append(Glib::ustring::compose(_("No page (%1)"), counts[0]));
        _page_filter.enable_search(counts.size() > 12);
        _page_filter.set_selected(0);
    }
    show_categories(0);
    _filter_box.set_visible(useful);
}

std::optional<unsigned> PreflightWindow::page_filter() const
{
    auto const index = _page_filter.get_selected();
    if (!_report || index == 0 || index == GTK_INVALID_LIST_POSITION) return {};
    return index > _report->pages.size() ? 0u : index;
}

void PreflightWindow::show_categories(int active)
{
    _filling = true;
    _filter.remove_all();
    if (_report && !_report->findings.empty()) {
        auto const page = page_filter();
        auto add = [&](char const *id, char const *name, std::optional<Preflight::Severity> category) {
            auto const count = std::ranges::count_if(_report->findings, [&](auto const &f) {
                return (!page || f.page == *page) && (!category || f.severity == *category);
            });
            _filter.append(id, Glib::ustring::compose(_("%1 (%2)"), name, count));
        };
        add("all", _("All findings"), {});
        for (auto const &c : CATEGORIES) add(c.id, category_name(c.severity), c.severity);
        _filter.set_active(active);
    }
    _filling = false;
}

std::optional<Preflight::Severity> PreflightWindow::filter() const
{
    auto const row = _filter.get_active_row_number();
    if (row < 1 || row > static_cast<int>(std::size(CATEGORIES))) return {};
    return CATEGORIES[row - 1].severity;
}

void PreflightWindow::apply_filter([[maybe_unused]] Gtk::Widget &control)
{
    if (_filling || !_report) return;
    auto view = _scroll.get_vadjustment();
    auto const place = view->get_value();
    show_page(0);
#if GTK_CHECK_VERSION(4, 14, 0)
    // The focus stays on the filter, so a screen reader wouldn't read the new status by itself.
    gtk_accessible_announce(GTK_ACCESSIBLE(control.gobj()), _status.get_text().c_str(),
                            GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
#endif

    // The filter scrolls with the results. Stay here if both it and the first result are in view, or else
    // bring the filter to the top with the results below it. The new rows have no place yet, so measure them.
    graphene_rect_t bar;
    if (!gtk_widget_compute_bounds(GTK_WIDGET(_results.gobj()), GTK_WIDGET(_body.gobj()), &bar)) return;
    auto height = [](Gtk::Widget &widget, int width) {
        int minimum, natural;
        gtk_widget_measure(GTK_WIDGET(widget.gobj()), GTK_ORIENTATION_VERTICAL, width, &minimum, &natural,
                           nullptr, nullptr);
        return minimum;
    };
    auto const width = _body.get_width();
    double end = bar.origin.y + height(_results, width) + _body.get_spacing();
    if (auto first = _list.get_row_at_index(0)) end += height(*first, width);
    // The old length would keep a short list from scrolling as far as a longer one needs.
    view->set_upper(std::max<double>(height(_body, width + _body.get_margin_end()), view->get_page_size()));
    bool const in_view = bar.origin.y >= place && end <= place + view->get_page_size();
    view->set_value(in_view ? place : bar.origin.y);
}

Glib::ustring PreflightWindow::report_status() const
{
    auto const &r = *_report;
    Glib::ustring const general = r.truncated ? _("The check reached its limit. Some artwork remains unchecked.") :
                                  r.findings.empty() ? _("No findings from these checks.") :
                                  _("Select a finding and press Enter to locate its object.");
    if (!filter() && !page_filter()) return general;
    if (!_shown.empty()) {
        return Glib::ustring::compose(_("This filter shows %1 of %2 findings."), _shown.size(), r.findings.size()) +
               " " + general;
    }
    // An empty category is not a clean report, and even less so if the check stopped early.
    auto const none = Glib::ustring::compose(
        _("No findings match this filter. The full report has %1 findings."), r.findings.size());
    return r.truncated ? none + " " + general : none;
}

void PreflightWindow::show_page(std::size_t offset)
{
    _scroll.get_vadjustment()->set_value(0);
    show_finding(nullptr);
    while (auto row = _list.get_row_at_index(0)) _list.remove(*row);
    // Without a report the filter goes back to all findings, so it can't hide any of the next one.
    if (!_report) show_filter();
    auto const category = filter();
    auto const page = page_filter();
    _shown.clear();
    for (std::size_t i = 0; _report && i < _report->findings.size(); ++i) {
        auto const &f = _report->findings[i];
        if ((!page || *page == f.page) && (!category || f.severity == *category)) _shown.push_back(i);
    }
    auto const size = _shown.size();
    _offset = offset < size ? offset : 0;
    auto const end = std::min(size, _offset + page_size);
    _previous.set_visible(size > page_size);
    _next.set_visible(size > page_size);
    _previous.set_sensitive(_offset > 0);
    _next.set_sensitive(end < size);
    auto range = size ? Glib::ustring::compose(_("%1–%2 of %3"), _offset + 1, end, size) : Glib::ustring{};
    if (category) {
        // This never scrolls away, so it also tells which findings are counted.
        if (!size) range = "0";
        range = Glib::ustring::compose(_("%1: %2"), category_name(*category), range);
    }
    if (page) {
        if (!size && !category) range = "0";
        auto const name = *page ? Glib::ustring::compose(_("Page %1"), *page) : Glib::ustring(_("No page"));
        range = Glib::ustring::compose(_("%1 · %2"), name, range);
    }
    _range.set_text(range);
    if (!_report) {
        show_inks();
        _counts.set_text("");
        _summary.set_text("");
        return;
    }
    _status.set_text(report_status());
    for (auto i = _offset; i < end; ++i) {
        auto const &f = _report->findings[_shown[i]];
        auto row = Gtk::make_managed<Gtk::ListBoxRow>();
        auto box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 4);
        box->set_margin(10);
        Glib::ustring title = severity(f.severity);
        if (f.page) title += Glib::ustring::compose(_("   ·   Page %1"), f.page);
        if (!f.object.empty()) {
            auto object = _doc->getObjectById(f.object);
            auto name = object ? object->label() : nullptr;
            title += "   ·   ";
            if (name && *name) title += Glib::ustring(name) + "  ";
            title += "#" + f.object;
        }
        auto heading = Gtk::make_managed<Gtk::Label>();
        heading->set_text(title);
        heading->set_xalign(0);
        heading->set_ellipsize(Pango::EllipsizeMode::END);
        heading->add_css_class("heading");
        auto description = Gtk::make_managed<Gtk::Label>();
        readable(*description);
        description->set_text(Preflight::describe(f));
        box->append(*heading);
        box->append(*description);
        row->set_child(*box);
        row->set_activatable(!f.object.empty());
        _list.append(*row);
    }
}

Preflight::Finding const *PreflightWindow::finding(Gtk::ListBoxRow *row) const
{
    if (!_report || !_desktop || !_doc || _desktop->getDocument() != _doc || !row) return nullptr;
    auto const index = row->get_index();
    if (index < 0 || _offset + index >= _shown.size()) return nullptr;
    return &_report->findings[_shown[_offset + index]];
}

void PreflightWindow::show_finding(Gtk::ListBoxRow *row)
{
    auto const *selected = finding(row);
    if (!selected) {
        if (_details.get_popover()->get_visible()) _details.popdown();
        if (auto focus = get_focus(); focus && (focus == &_details || focus->is_ancestor(_details))) {
            _recheck.grab_focus();
        }
    }
    _details.set_sensitive(selected != nullptr);
    _go.set_sensitive(target(row));
    auto buffer = _detail_text.get_buffer();
    buffer->set_text(selected ? finding_detail(*selected, *_doc) : Glib::ustring{});
    buffer->place_cursor(buffer->begin());
}

SPItem *PreflightWindow::target(Gtk::ListBoxRow *row) const
{
    auto const *selected = finding(row);
    return selected && !selected->object.empty() ? cast<SPItem>(_doc->getObjectById(selected->object)) : nullptr;
}

void PreflightWindow::select(Gtk::ListBoxRow *row)
{
    auto item = target(row);
    if (!item) return;
    _desktop->getSelection()->set(item);
    if (!_desktop || !_desktop->getDesktopWidget() || _desktop->getSelection()->singleItem() != item) return;
    auto const focus = details::preflight_focus(*item);
    _cue.reset();
    if (focus.view) _desktop->set_display_area(*focus.view, 10);
    if (!focus.cue || !_desktop) return;

    // Leave a gap around the selected object. Stroke widths are in canvas
    // pixels and stay crisp on a scaled display.
    auto const pixel = 1.0 / _desktop->getCanvas()->get_scale_factor();
    auto const box = focus.cue->expandedBy(6.0 / _desktop->current_zoom());
    _cue = make_canvasitem<CanvasItemRect>(_desktop->getCanvasTemp(), box);
    _cue->set_pickable(false);
    _cue->set_stroke(0x00ffffff);
    _cue->set_stroke_width(pixel);
    _cue->set_outline(0x101820ff);
    _cue->set_outline_width(pixel);
    _cue_timeout = Glib::signal_timeout().connect([this] {
        _cue.reset();
        return false;
    }, 1500);
}

auto &windows()
{
    static std::map<SPDesktop *, std::shared_ptr<PreflightWindow>> instances;
    return instances;
}

} // namespace

details::PreflightFocus details::preflight_focus(SPItem const &item)
{
    auto const box = item.desktopVisualBounds();
    if (box && box->isFinite() && box->minExtent() >= 0.1) return {box, {}};
    // A wholly overset story can have no visible letters to zoom to.
    if (auto frame = Preflight::retained_frame_bounds(item)) return {frame, {}};
    if (!box || !box->isFinite()) return {};

    // Hairlines can have zero width or height. Pad only the short axes
    // so a long rule still fits and a tiny mark stays in the centre.
    auto const pad = [](double extent) { return std::max(0.0, (2.0 - extent) / 2); };
    return {box->expandedBy(pad(box->width()), pad(box->height())), box};
}

void show_preflight(SPDesktop &desktop)
{
    if (!desktop.getDocument()) return;
    auto &window = windows()[&desktop];
    if (!window || !window->get_visible()) {
        window = std::make_shared<PreflightWindow>(desktop);
        window->signal_hide().connect([key = &desktop, weak = window->weak_from_this()] {
            Glib::signal_idle().connect_once([key, weak] {
                auto it = windows().find(key);
                if (it != windows().end() && it->second == weak.lock() && !it->second->get_visible()) {
                    windows().erase(it);
                }
            });
        });
        window->present();
        window->recheck();
    } else {
        window->present();
    }
}

} // namespace Inkscape::UI::Dialog

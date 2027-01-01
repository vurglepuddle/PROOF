// SPDX-License-Identifier: GPL-2.0-or-later
#include "preflight-window.h"
#include "ink-coverage-window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <iomanip>
#include <iterator>
#include <limits>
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
#include <gtkmm/entry.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/expander.h>
#include <gtkmm/grid.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>
#include <gtkmm/listitem.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/separator.h>
#include <gtkmm/signallistitemfactory.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/stringobject.h>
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
#include "preflight-limits.h"
#include "preflight/report.h"
#include "preflight/text.h"
#include "preferences.h"
#include "selection.h"
#include "ui/accessible-status.h"
#include "ui/widget/canvas.h"
#include "ui/widget/drop-down-list.h"
#include "util/expression-evaluator.h"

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

/// The same for texts that differ only in case or in the way their accents are encoded.
std::string search_key(Glib::ustring const &text)
{
    if (!text.validate()) return text.raw(); // GLib cannot fold it.
    return text.casefold().normalize(Glib::NormalizeMode::NFC).raw();
}

/// Shared artwork can have the same long label on thousands of findings.
/// Keep each ID and name once and search it just once per query.
struct SearchIndex {
    struct Name {
        std::string text;
        bool matches = false;
    };
    std::map<std::string, Name> names;
    std::vector<std::string> descriptions;

    void build(Preflight::Report const &report, SPDocument const &doc)
    {
        auto identify = [&](std::string const &id) {
            if (id.empty()) return;
            auto [entry, fresh] = names.try_emplace(id);
            if (!fresh) return;
            auto &key = entry->second.text;
            key = search_key("#" + id);
            if (auto object = doc.getObjectById(id)) {
                if (auto label = object->label(); label && *label) {
                    key += '\0'; // A match cannot span the ID and the label.
                    key += search_key(label);
                }
            }
        };
        descriptions.reserve(report.findings.size());
        for (auto const &f : report.findings) {
            descriptions.push_back(search_key(Preflight::describe(f)));
            identify(f.object);
            if (f.source != f.object) identify(f.source);
        }
    }

    void match_names(std::string const &query)
    {
        for (auto &[id, name] : names) name.matches = name.text.find(query) != std::string::npos;
    }

    bool matches(std::size_t i, Preflight::Finding const &f, std::string const &query) const
    {
        auto named = [&](std::string const &id) { return !id.empty() && names.at(id).matches; };
        return descriptions[i].find(query) != std::string::npos || named(f.object) || named(f.source);
    }
};

/// What a saved set holds, with the same decimals as the fields.
Glib::ustring limits_text(Preflight::Policy const &limits)
{
    auto number = [](double value, int digits) {
        return Glib::ustring::format(std::fixed, std::setprecision(digits), value);
    };
    auto const margin = limits.text_margin_mm > 0 ? Glib::ustring::compose(_("%1 mm"), number(limits.text_margin_mm, 2))
                                                  : Glib::ustring(_("off"));
    auto const cmyk = limits.maximum_cmyk_percent > 0
                          ? Glib::ustring::compose(_("%1%%"), number(limits.maximum_cmyk_percent, 0))
                          : Glib::ustring(_("off"));
    return Glib::ustring::compose(_("Resolution %1 ppi, type %2 pt, line %3 pt, text margin %4, CMYK limit %5"),
                                  number(limits.minimum_ppi, 0), number(limits.minimum_em_pt, 2),
                                  number(limits.minimum_line_pt, 2), margin, cmyk);
}

Glib::ustring save_error(PreflightLimits::Result result)
{
    using enum PreflightLimits::Result;
    switch (result) {
        case Saved: break;
        case InvalidName:
            return Glib::ustring::compose(_("Not saved. Enter a name of up to %1 characters on one line."),
                                          PreflightLimits::MAX_NAME);
        case Duplicate: return _("Not saved. A set with this name already exists. Enter a different name.");
        case InvalidLimits: return _("Not saved. Use no more than two decimal places in the limits.");
        case Full: return _("Not saved. There is no room for another set. Delete one first.");
        case WriteFailed: return _("The set could not be saved.");
    }
    return {};
}

/// Wrap whole names in the open list and shorten the one in the closed control. Neither may set the width.
Glib::RefPtr<Gtk::SignalListItemFactory> name_factory(bool whole)
{
    auto factory = Gtk::SignalListItemFactory::create();
    factory->signal_setup().connect([whole](Glib::RefPtr<Gtk::ListItem> const &item) {
        auto label = Gtk::make_managed<Gtk::Label>();
        if (whole) {
            readable(*label);
        } else {
            label->set_xalign(0);
            label->set_ellipsize(Pango::EllipsizeMode::END);
        }
        label->set_max_width_chars(whole ? 36 : 22);
        item->set_child(*label);
    });
    factory->signal_bind().connect([](Glib::RefPtr<Gtk::ListItem> const &item) {
        auto const text = std::dynamic_pointer_cast<Gtk::StringObject>(item->get_item());
        auto const label = dynamic_cast<Gtk::Label *>(item->get_child());
        if (text && label) label->set_text(text->get_string());
    });
    return factory;
}

// Focus can leave an entry before Recheck runs. Keep the last valid
// adjustment and leave an unfinished number visible for correction.
class PolicyField final : public Gtk::SpinButton
{
public:
    explicit PolicyField(Util::Unit const &unit) : _unit(unit)
    {
        set_numeric(false); // Allow units and arithmetic as well as plain numbers.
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
        auto const result = Util::ExpressionEvaluator::evaluateInput(text.raw(), _unit);
        if (!result) return false;

        auto const tolerance = [](double n) {
            return 8 * std::numeric_limits<double>::epsilon() * std::max(1., std::abs(n));
        };
        double low, high;
        get_range(low, high);
        // Zero turns off the margin or CMYK check. Never round a small value to "off".
        if (low == 0 && *result != 0) low = get_digits() ? .01 : 1.;
        if (*result < low - tolerance(low) || *result > high + tolerance(high)) return false;

        // Round a calculation or conversion once, including ties just below
        // a half-step due to floating-point error. Recheck and Save use this
        // same displayed value. Resolution and CMYK still require whole numbers.
        auto const factor = get_digits() ? 100. : 1.;
        auto const scaled = std::clamp(*result, low, high) * factor;
        value = std::round(scaled + tolerance(scaled)) / factor;
        if (value == *result) return true;
        if (!get_digits() && std::abs(*result - value) > tolerance(value)) return false;
        return !is_literal(text);
    }

private:
    // A number in the displayed unit still has to fit the displayed precision.
    bool is_literal(Glib::ustring const &text) const
    {
        char *end = nullptr;
        g_strtod(text.c_str(), &end);
        while (g_ascii_isspace(*end)) ++end;
        if (g_ascii_strncasecmp(end, _unit.abbr.c_str(), _unit.abbr.bytes()) == 0) {
            end += _unit.abbr.bytes();
            while (g_ascii_isspace(*end)) ++end;
        }
        return *end == '\0';
    }

    Util::Unit const _unit;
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
    /// Take the number as it is typed now, or mark the field, explain and move the focus there.
    bool accept(PolicyField &field, double &value, char const *message);
    /// The five limits that a set can hold. Scale and bleed belong to the job and are not looked at.
    bool read_limits(Preflight::Policy &policy);

    /// Build the popover for saved sets of limits.
    void limit_sets();
    /// Read the sets again and choose @a keep if its record is still the same.
    void list_sets(PreflightLimits::Preset keep = {});
    PreflightLimits::Preset const *chosen_set() const;
    /// Describe the choice. This never changes the limits in use.
    void show_set();
    /// Whether the record is still the one that was shown. If not, list the sets again, which
    /// invalidates references to the old ones, and say so.
    bool still_saved(PreflightLimits::Preset const &set);
    void set_note(Glib::ustring const &text);
    void save_set();
    void apply_set();
    void ask_delete();
    void delete_set();

    void show_inks();
    /// Offer the categories of the current report with their counts, starting at all findings.
    void show_filter();
    void show_categories(int active);
    /// List what passes now, from the first match or from the page of the list with the finding to @a keep.
    void apply_filter(Gtk::Widget &control, std::optional<std::size_t> keep = {});
    /// Show the Find field, if there is anything to find.
    bool open_find();
    /// Narrow the list to the text in the field. The selected finding stays selected while it matches.
    void find_changed();
    /// Escape in the field: clear the text first, then close the field and go to the list.
    void leave_find();
    /// Forget the text and everything kept for searching the report.
    void reset_find();
    /// Document page number, zero for unplaced findings, or none for the full report.
    std::optional<unsigned> page_filter() const;
    /// The chosen category, or none for all findings.
    std::optional<Preflight::Severity> filter() const;
    Glib::ustring report_status() const;
    Glib::ustring report_text() const;
    void check(Preflight::Policy const &policy);
    void show_page(std::size_t offset, std::optional<std::size_t> keep = {});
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
    std::string _query; ///< The folded text to find. Empty without a report.
    SearchIndex _index;
    bool _filling = false;

    Gtk::Box _root{Gtk::Orientation::VERTICAL, 12};
    Gtk::Box _body{Gtk::Orientation::VERTICAL, 12};
    Gtk::Box _heading{Gtk::Orientation::HORIZONTAL, 12};
    Gtk::Label _scope, _counts, _summary, _status, _range;
    Gtk::Expander _inks;
    Gtk::TextView _ink_names;
    Gtk::Grid _settings;
    PolicyField _scale{*Util::Unit::create("%")};
    PolicyField _ppi{*Util::Unit::create("ppi")};
    PolicyField _type{*Util::UnitTable::get().getUnit("pt")};
    PolicyField _line{*Util::UnitTable::get().getUnit("pt")};
    PolicyField _margin{*Util::UnitTable::get().getUnit("mm")};
    PolicyField _cmyk{*Util::Unit::create("%")};

    Gtk::MenuButton _saved;
    UI::Widget::DropDownList _set_choice; ///< Starts with a row that chooses nothing.
    Gtk::Label _set_values, _set_note, _ask_text;
    Gtk::Entry _set_name;
    Gtk::Button _apply_set{_("_Apply"), true}, _delete_set{_("_Delete…"), true}, _save_set{_("Sa_ve limits"), true};
    Gtk::Box _ask{Gtk::Orientation::VERTICAL, 8}; ///< The question before a set is deleted.
    Gtk::Button _confirm_delete{_("D_elete set"), true}, _keep_set{_("_Cancel"), true};
    std::vector<PreflightLimits::Preset> _sets;
    std::optional<PreflightLimits::Preset> _deleting; ///< Exactly what the question names.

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
    Gtk::MenuButton _details, _read_report;
    Gtk::TextView _detail_text, _report_text;
    Gtk::ListBox _list;
    Gtk::Box _find_box{Gtk::Orientation::HORIZONTAL, 8}; ///< Only takes up room while searching.
    Gtk::Entry _find;
    Gtk::Button _clear_find{_("Clear")};
    Gtk::Box _footer{Gtk::Orientation::HORIZONTAL, 8};

    std::vector<sigc::scoped_connection> _connections;
    sigc::scoped_connection _pending;
    sigc::scoped_connection _say; ///< Announces the result of Find after a pause in typing.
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
    _scope.set_text(_("Advisory checks at final size. Use Measure coverage to sample one CMYK page. Check the exported PDF separately."));
    _body.append(_scope);

    Preflight::Policy policy;
    _settings.set_column_spacing(12);
    _settings.set_row_spacing(8);
    field(_("_Output scale (%)"), "PreflightScale", _scale, 0, 0, policy.output_scale * 100, 1, 2);
    _scale.set_tooltip_text(_("Enter a percentage or a calculation such as 50% * 3."));
    field(_("Minimum resol_ution (ppi)"), "PreflightPpi", _ppi, 2, 0, policy.minimum_ppi, 1, 0, 1);
    _ppi.set_tooltip_text(_("Enter a whole number of pixels per inch or a calculation such as 600 ppi / 2."));
    field(_("Minimum _type (pt)"), "PreflightType", _type, 0, 1, policy.minimum_em_pt, .5, 2);
    field(_("Minimum _line (pt)"), "PreflightLine", _line, 2, 1, policy.minimum_line_pt, .05, 2);
    for (auto spin : {&_type, &_line}) {
        spin->set_tooltip_text(_("Enter points, another length such as 2 mm, or a calculation such as 12 pt / 2."));
    }
    field(_("Text _margin (mm)"), "PreflightTextMargin", _margin, 0, 2, policy.text_margin_mm, .1, 2, 0);
    _margin.set_tooltip_text(_("Approximate distance from live text bounds to the nearest trim edge in mm at final size. "
                               "Text converted to paths is excluded. Try 1/8 in or set to 0 to turn off."));
    field(_("CMY_K limit (%)"), "PreflightCmykLimit", _cmyk, 2, 2, policy.maximum_cmyk_percent, 1, 0, 0);
    _cmyk.set_range(0, 400);
    _cmyk.set_tooltip_text(_("Sum of C, M, Y and K in a source colour, gradient stop, mesh corner or supported picture pixel. "
                             "Excludes spot inks and the effects of overlapping artwork. "
                             "Enter a whole percentage or a calculation such as 300% - 20."));
    auto hint = Gtk::make_managed<Gtk::Label>(
        _("Text margin checks the gap to trim. CMYK limit checks individual colours. Set either to 0 to turn it off."));
    readable(*hint);
    _settings.attach(*hint, 0, 3, 3, 1);
    auto coverage = Gtk::make_managed<Gtk::Button>(_("Measure co_verage…"), true);
    coverage->set_name("PreflightCoverage");
    coverage->set_tooltip_text(_("Sample CMYK after overlap and opacity using this limit. Opens Ink Coverage."));
    coverage->signal_clicked().connect([this] {
        double limit;
        if (_desktop && accept(_cmyk, limit, _("Enter a whole CMYK percentage from 1 to 400, or 0 to turn off."))) {
            show_ink_coverage(*_desktop, static_cast<unsigned>(limit));
        }
    });
    _settings.attach(*coverage, 3, 3, 1, 1);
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
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_recheck.gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                   _status.gobj(), nullptr, -1);
    limit_sets();
    _read_report.set_name("PreflightReadReport");
    _read_report.set_label(_("Rep_ort"));
    _read_report.set_use_underline();
    _read_report.set_valign(Gtk::Align::CENTER);
    _read_report.set_sensitive(false);
    _read_report.set_tooltip_text(_("Read and copy the limits and matching findings, across the full list."));
    _report_text.set_name("PreflightReportText");
    _report_text.set_editable(false);
    _report_text.set_accepts_tab(false);
    _report_text.set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
    _report_text.set_right_margin(8);
    gtk_accessible_update_property(GTK_ACCESSIBLE(_report_text.gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Preflight report with matching findings"), -1);
    auto report_view = Gtk::make_managed<Gtk::ScrolledWindow>();
    report_view->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    report_view->set_size_request(400, 260);
    report_view->set_child(_report_text);
    auto report_popup = Gtk::make_managed<Gtk::Popover>();
    report_popup->set_child(*report_view);
    _read_report.set_popover(*report_popup);
    // Format only on request, never per keystroke in Find.
    report_popup->signal_show().connect([this] {
        auto buffer = _report_text.get_buffer();
        buffer->set_text(report_text());
        buffer->place_cursor(buffer->begin());
    });
    report_popup->signal_map().connect([this, report_view] {
        report_view->get_vadjustment()->set_value(0);
        _report_text.grab_focus();
    });
    report_popup->signal_hide().connect([this] { _report_text.get_buffer()->set_text(""); });
    _heading.append(_counts);
    _heading.append(_read_report);
    _heading.append(_saved);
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
    _filter.set_tooltip_text(_("Choose which findings to list. Counts follow the selected page. "
                               "Press Ctrl+F to find text in the findings."));
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_filter.gobj()),
                                   GTK_ACCESSIBLE_RELATION_LABELLED_BY, show->gobj(), nullptr,
                                   GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _status.gobj(), nullptr, -1);
    // Scrolling the page with the wheel must not hide findings when the pointer gets over the closed
    // filter, nor choose another saved set. An open list has a surface of its own and still scrolls.
    for (Gtk::Widget *control : std::array<Gtk::Widget *, 3>{&_filter, &_page_filter, &_set_choice}) {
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
    auto open = Gtk::make_managed<Gtk::Button>(_("Find…"));
    open->set_name("PreflightFindOpen");
    open->set_tooltip_text(_("Find in the report (Ctrl+F)"));
    open->signal_clicked().connect([this] { open_find(); });
    _filter_box.append(*open);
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

    // The field stays in view when scrolling through a long list.
    auto find = Gtk::make_managed<Gtk::Label>(_("_Find:"), true);
    find->set_mnemonic_widget(_find);
    _find.set_name("PreflightFind");
    _find.set_width_chars(10);
    _find.set_hexpand();
    _find.set_placeholder_text(_("Description, name or ID"));
    _find.set_tooltip_text(_("List only findings with this text in the description or in the name or ID of the object "
                             "or its source. Press Enter to go to the list. Press Escape to clear the text, and "
                             "again to close Find."));
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_find.gobj()),
                                   GTK_ACCESSIBLE_RELATION_LABELLED_BY, find->gobj(), nullptr,
                                   GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _status.gobj(), nullptr, -1);
    _find.signal_changed().connect([this] { find_changed(); });
    _find.signal_activate().connect([this] {
        auto row = _list.get_selected_row();
        if (!row) row = _list.get_row_at_index(0);
        if (!row) return;
        _list.select_row(*row);
        row->grab_focus();
    });
    _clear_find.set_name("PreflightFindClear");
    _clear_find.set_tooltip_text(_("Clear the text in Find"));
    _clear_find.set_sensitive(false);
    _clear_find.signal_clicked().connect([this] {
        _find.grab_focus(); // The button can't keep the focus once there is nothing to clear.
        _find.set_text("");
    });
    _find_box.append(*find);
    _find_box.append(_find);
    _find_box.append(_clear_find);
    auto close_find = Gtk::make_managed<Gtk::Button>();
    close_find->set_name("PreflightFindClose");
    close_find->set_icon_name("window-close-symbolic");
    close_find->set_tooltip_text(_("Close Find and keep the other filters"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(close_find->gobj()), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Close Find"), -1);
    close_find->signal_clicked().connect([this] {
        _find.set_text("");
        leave_find();
    });
    _find_box.append(*close_find);
    _find_box.set_visible(false);
    _root.append(_find_box);
    // A shortcut also matches the key on keyboard layouts without Latin letters.
    auto shortcuts = gtk_shortcut_controller_new();
    gtk_event_controller_set_name(shortcuts, "PreflightFindShortcut");
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(shortcuts), gtk_shortcut_new(
        gtk_keyval_trigger_new(GDK_KEY_f, GDK_CONTROL_MASK),
        gtk_callback_action_new([](GtkWidget *, GVariant *, gpointer window) -> gboolean {
            return static_cast<PreflightWindow *>(window)->open_find();
        }, this, nullptr)));
    gtk_widget_add_controller(GTK_WIDGET(gobj()), shortcuts);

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
        for (auto button : {&_details, &_read_report, &_saved}) {
            if (!button->get_popover()->get_visible()) continue;
            button->popdown();
            return true;
        }
        if (auto focus = get_focus(); focus && focus->is_ancestor(_find_box)) {
            leave_find();
            return true;
        }
        close();
        return true;
    }, false);
    add_controller(keys);

    set_focus(_recheck);
    signal_close_request().connect([this] { unset_focus(); return false; }, false);
    auto dismiss = [this](auto...) { _saved.popdown(); unset_focus(); hide(); };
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
        _say.disconnect();
        _pending.disconnect();
        _read_report.popdown();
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
    spin.set_range(minimum, 100000.);
    spin.set_digits(digits);
    spin.set_increments(step, 10 * step);
    spin.set_width_chars(9); // Room for 100000.00 or a short calculation.
    spin.set_value(value);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(spin.gobj()), GTK_ACCESSIBLE_RELATION_ERROR_MESSAGE,
                                   _status.gobj(), nullptr, -1);
    spin.signal_changed().connect([this, &spin] {
        // A mark stays until its own text changes. Applying a saved set must not hide a mistake in the scale.
        if (spin.has_css_class("error")) {
            spin.reset_state(Gtk::Accessible::State::INVALID);
            spin.remove_css_class("error");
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
    // Capture focus before removing rows, hiding the ink list and disabling
    // navigation. Never interrupt typing in a limit or the saved-set controls.
    auto focused = [focus = get_focus()](Gtk::Widget &widget) {
        return focus && (focus == &widget || focus->is_ancestor(widget));
    };
    bool const losing_focus = focused(_inks) || focused(_filter_box) || focused(_find_box) || focused(_list) ||
                              focused(_previous) || focused(_next) || focused(_details) || focused(_go) ||
                              focused(_read_report) || focused(_report_text);
    _report.reset();
    show_page(0);
    _status.set_text(_("The document or limits changed. Recheck to see current findings."));
    if (losing_focus) {
        _recheck.grab_focus();
        announce_status(_recheck, _status.get_text());
    }
}

bool PreflightWindow::accept(PolicyField &field, double &value, char const *message)
{
    if (field.read(value)) {
        field.set_value(value);
        return true;
    }
    changed();
    _status.set_text(message);
    field.add_css_class("error");
    gtk_accessible_update_state(GTK_ACCESSIBLE(field.gobj()), GTK_ACCESSIBLE_STATE_INVALID,
                                GTK_ACCESSIBLE_INVALID_TRUE, -1);
    // Closing a popover restores focus to its button. Select the field
    // afterwards so a keyboard user can fix the value immediately.
    _saved.popdown();
    field.grab_focus();
    field.select_region(0, -1);
    return false;
}

bool PreflightWindow::read_limits(Preflight::Policy &policy)
{
    return accept(_ppi, policy.minimum_ppi, _("For minimum resolution, enter a whole number from 1 to 100000 ppi.")) &&
           accept(_type, policy.minimum_em_pt, _("Enter a minimum type size from 0.01 to 100000 pt.")) &&
           accept(_line, policy.minimum_line_pt, _("Enter a minimum line width from 0.01 to 100000 pt.")) &&
           accept(_margin, policy.text_margin_mm,
                  _("Enter a text margin from 0.01 to 100000 mm with up to two decimal places, or 0 to turn off.")) &&
           accept(_cmyk, policy.maximum_cmyk_percent,
                  _("Enter a whole CMYK percentage from 1 to 400, or 0 to turn off."));
}

void PreflightWindow::limit_sets()
{
    _saved.set_name("PreflightSavedLimits");
    _saved.set_label(_("Sav_ed limits"));
    _saved.set_use_underline();
    _saved.set_valign(Gtk::Align::CENTER);
    _saved.set_tooltip_text(_("Save the limits in this window under a name, or use limits you saved before."));

    auto scope = Gtk::make_managed<Gtk::Label>(
        _("Save your limits for resolution, type, line width, text margin and CMYK. "
          "Use them in any document. Output scale, bleed and PDF settings stay as they are."));
    for (auto label : {scope, &_set_values, &_ask_text, &_set_note}) {
        // A popover takes its natural width, so a long name needs this limit as well as wrapping.
        readable(*label);
        label->set_max_width_chars(44);
    }

    auto choose = Gtk::make_managed<Gtk::Label>(_("_Set:"), true);
    choose->set_xalign(0);
    choose->set_mnemonic_widget(_set_choice);
    _set_choice.set_name("PreflightLimitSet");
    _set_choice.set_hexpand();
    _set_choice.set_factory(name_factory(false));
    _set_choice.set_list_factory(name_factory(true));
    _set_values.set_name("PreflightLimitValues");
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_set_choice.gobj()),
                                   GTK_ACCESSIBLE_RELATION_LABELLED_BY, choose->gobj(), nullptr,
                                   GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _set_values.gobj(), nullptr, -1);
    _set_choice.signal_changed().connect([this] { if (_doc) show_set(); });

    _apply_set.set_name("PreflightLimitApply");
    _apply_set.set_tooltip_text(_("Replace all five limits in this window with the chosen set. Recheck afterwards."));
    _apply_set.signal_clicked().connect([this] { apply_set(); });
    _delete_set.set_name("PreflightLimitDelete");
    _delete_set.set_tooltip_text(_("Remove the chosen set from your preferences. You are asked first."));
    _delete_set.signal_clicked().connect([this] { ask_delete(); });
    auto actions = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    actions->append(_apply_set);
    actions->append(_delete_set);

    _ask.set_name("PreflightLimitQuestion");
    _confirm_delete.set_name("PreflightLimitDeleteConfirm");
    _confirm_delete.signal_clicked().connect([this] { delete_set(); });
    _keep_set.set_name("PreflightLimitDeleteCancel");
    _keep_set.signal_clicked().connect([this] {
        _deleting.reset();
        _ask.set_visible(false);
        _delete_set.grab_focus();
    });
    auto answers = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
    for (auto button : {&_confirm_delete, &_keep_set}) {
        gtk_accessible_update_relation(GTK_ACCESSIBLE(button->gobj()), GTK_ACCESSIBLE_RELATION_DESCRIBED_BY,
                                       _ask_text.gobj(), nullptr, -1);
        answers->append(*button);
    }
    _ask.append(_ask_text);
    _ask.append(*answers);

    auto name = Gtk::make_managed<Gtk::Label>(_("_New name:"), true);
    name->set_xalign(0);
    name->set_mnemonic_widget(_set_name);
    _set_name.set_name("PreflightLimitName");
    _set_name.set_width_chars(10);
    _set_name.set_hexpand();
    _set_note.set_name("PreflightLimitNote");
    gtk_accessible_update_relation(GTK_ACCESSIBLE(_set_name.gobj()),
                                   GTK_ACCESSIBLE_RELATION_LABELLED_BY, name->gobj(), nullptr,
                                   GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, _set_note.gobj(), nullptr, -1);
    _set_name.signal_activate().connect([this] { save_set(); });
    _save_set.set_name("PreflightLimitSave");
    _save_set.set_tooltip_text(_("Save the five limits now in this window as a new set. Saved sets are never overwritten."));
    _save_set.signal_clicked().connect([this] { save_set(); });

    auto panel = Gtk::make_managed<Gtk::Grid>();
    panel->set_row_spacing(8);
    panel->set_column_spacing(8);
    panel->set_margin_end(8);
    panel->attach(*scope, 0, 0, 3, 1);
    panel->attach(*choose, 0, 1);
    panel->attach(_set_choice, 1, 1, 2, 1);
    panel->attach(_set_values, 0, 2, 3, 1);
    panel->attach(*actions, 0, 3, 3, 1);
    panel->attach(_ask, 0, 4, 3, 1);
    panel->attach(*Gtk::make_managed<Gtk::Separator>(), 0, 5, 3, 1);
    panel->attach(*name, 0, 6);
    panel->attach(_set_name, 1, 6);
    panel->attach(_save_set, 2, 6);
    panel->attach(_set_note, 0, 7, 3, 1);
    auto view = Gtk::make_managed<Gtk::ScrolledWindow>();
    view->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    view->set_propagate_natural_width();
    view->set_propagate_natural_height();
    view->set_max_content_height(440);
    view->set_child(*panel);
    auto popover = Gtk::make_managed<Gtk::Popover>();
    popover->set_child(*view);
    // Another window can save or delete sets while this list is closed. Only read them here.
    popover->signal_show().connect([this] {
        auto const *set = chosen_set();
        if (!set) list_sets();
        else if (still_saved(*set)) list_sets(*set);
    });
    _saved.set_popover(*popover);
    show_set();
}

void PreflightWindow::list_sets(PreflightLimits::Preset keep)
{
    _sets = PreflightLimits::list();
    _set_choice.remove_all();
    _set_choice.append(_sets.empty() ? _("No saved sets") : _("Choose a set"));
    unsigned chosen = 0;
    for (auto const &set : _sets) {
        auto const row = _set_choice.append(set.name);
        if (set.slot == keep.slot && set.record == keep.record) chosen = row;
    }
    _set_choice.enable_search(_sets.size() > 12);
    _set_choice.set_selected(chosen);
    show_set();
}

PreflightLimits::Preset const *PreflightWindow::chosen_set() const
{
    auto const index = _set_choice.get_selected();
    return index > 0 && index <= _sets.size() ? &_sets[index - 1] : nullptr;
}

void PreflightWindow::show_set()
{
    auto const *set = chosen_set();
    // A question or a message about the previous choice doesn't apply to this one.
    _deleting.reset();
    _ask.set_visible(false);
    set_note({});
    _set_values.set_text(set ? limits_text(set->limits) : Glib::ustring{});
    _set_values.set_visible(set != nullptr);
    _set_choice.set_tooltip_text(set ? set->name : Glib::ustring{});
    _set_choice.set_has_tooltip(set != nullptr);
    _apply_set.set_sensitive(set != nullptr);
    _delete_set.set_sensitive(set != nullptr);
}

bool PreflightWindow::still_saved(PreflightLimits::Preset const &set)
{
    if (PreflightLimits::current(set)) return true;
    list_sets();
    set_note(_("The chosen set was changed or deleted in another window. Choose a set again."));
    _set_choice.grab_focus();
    return false;
}

void PreflightWindow::set_note(Glib::ustring const &text)
{
    _set_note.set_text(text);
    _set_note.set_visible(!text.empty());
    if (!text.empty()) announce_status(_set_note, text);
}

void PreflightWindow::save_set()
{
    if (!_doc || _pending.connected()) return;
    Preflight::Policy limits;
    if (!read_limits(limits)) {
        // Keep the typed name for another try.
        _status.set_text(_status.get_text() + " " + _("The set was not saved."));
        announce_status(_status, _status.get_text());
        return;
    }
    PreflightLimits::Preset saved;
    auto const result = PreflightLimits::save_as(_set_name.get_text(), limits, saved);
    if (result != PreflightLimits::Result::Saved) {
        set_note(save_error(result));
        _set_name.grab_focus();
        return;
    }
    _set_name.set_text("");
    list_sets(saved);
    set_note(Glib::ustring::compose(_("Saved %1."), quoted_name(saved.name)));
}

void PreflightWindow::apply_set()
{
    auto const *set = chosen_set();
    if (!set || !_doc || _pending.connected() || !still_saved(*set)) return;
    // This also replaces unfinished text over an unchanged value. Any difference clears the report.
    auto const &limits = set->limits;
    _ppi.set_value(limits.minimum_ppi);
    _type.set_value(limits.minimum_em_pt);
    _line.set_value(limits.minimum_line_pt);
    _margin.set_value(limits.text_margin_mm);
    _cmyk.set_value(limits.maximum_cmyk_percent);
    if (_report) {
        set_note(_("The limits in this window already match this set."));
        return;
    }
    _status.set_text(Glib::ustring::compose(_("Applied %1. Recheck to see current findings."), quoted_name(set->name)));
    announce_status(_status, _status.get_text());
    _saved.popdown();
    _recheck.grab_focus();
}

void PreflightWindow::ask_delete()
{
    auto const *set = chosen_set();
    if (!set || !_doc || _pending.connected() || !still_saved(*set)) return;
    set_note({});
    _deleting = *set;
    _ask_text.set_text(Glib::ustring::compose(_("Delete %1? The limits now in this window stay as they are."),
                                              quoted_name(set->name)));
    _ask.set_visible(true);
    _keep_set.grab_focus();
}

void PreflightWindow::delete_set()
{
    auto const set = std::exchange(_deleting, {});
    if (!set || !_doc || _pending.connected() || !still_saved(*set)) return;
    bool const gone = PreflightLimits::erase(*set);
    if (gone) list_sets();
    else list_sets(*set);
    set_note(gone ? Glib::ustring::compose(_("Deleted %1."), quoted_name(set->name))
                  : Glib::ustring(_("The set could not be deleted.")));
    _set_choice.grab_focus();
}

void PreflightWindow::recheck()
{
    if (!_doc || _pending.connected()) return;
    _saved.popdown();
    _recheck.grab_focus();
    Preflight::Policy policy;
    if (!accept(_scale, policy.output_scale, _("Enter an output scale from 0.01% to 100000%.")) ||
        !read_limits(policy)) return;
    policy.output_scale /= 100;
    policy.include_page_bleed = _bleed.get_active();
    if (_custom.get_active()) policy.custom_bleed_pt = _saved_bleed;
    _report.reset();
    show_page(0);
    _status.set_text(_("Checking the document…"));
    _settings.set_sensitive(false);
    _saved.set_sensitive(false);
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
    _saved.set_sensitive(true);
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
    if (!useful) reset_find();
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

bool PreflightWindow::open_find()
{
    if (!_report || _report->findings.empty()) return false;
    // Closing a popover restores focus to its button, so do that first.
    _details.popdown();
    _read_report.popdown();
    _saved.popdown();
    _find_box.set_visible(true);
    _find.grab_focus();
    return true;
}

void PreflightWindow::find_changed()
{
    auto const text = _find.get_text();
    _clear_find.set_sensitive(!text.empty());
    auto query = search_key(text);
    if (!_report || query == _query) return;
    // Any edit replaces the report, so its descriptions and names only have to be read once.
    if (_index.descriptions.empty()) _index.build(*_report, *_doc);
    if (!query.empty()) _index.match_names(query);
    std::optional<std::size_t> keep;
    if (auto const *selected = finding(_list.get_selected_row())) keep = selected - _report->findings.data();
    _query = std::move(query);
    apply_filter(_find, keep);
}

void PreflightWindow::leave_find()
{
    if (!_find.get_text().empty()) {
        _find.grab_focus();
        _find.set_text("");
        return;
    }
    auto row = _list.get_selected_row();
    if (!row) row = _list.get_row_at_index(0);
    if (row) row->grab_focus();
    else _filter.grab_focus();
    _say.disconnect();
    _find_box.set_visible(false);
}

void PreflightWindow::reset_find()
{
    _say.disconnect();
    _query.clear();
    _index = {};
    _find.set_text("");
    _find_box.set_visible(false);
}

void PreflightWindow::apply_filter(Gtk::Widget &control, std::optional<std::size_t> keep)
{
    if (_filling || !_report) return;
    auto view = _scroll.get_vadjustment();
    auto const place = view->get_value();
    show_page(0, keep);
    // The focus stays on the filter, so a screen reader wouldn't read the new status by itself.
    if (&control == &_find) {
        // Not after every letter.
        _say = Glib::signal_timeout().connect([this] {
            announce_status(_find, _status.get_text());
            return false;
        }, 600);
    } else {
        announce_status(control, _status.get_text());
    }

    // The filter scrolls with the results. Stay here if both it and the first result are in view, or else
    // bring the filter to the top with the results below it. The new rows have no place yet, so measure them.
    // A finding that stayed selected further down is what has to be in view instead.
    graphene_rect_t bar;
    if (!gtk_widget_compute_bounds(GTK_WIDGET(_results.gobj()), GTK_WIDGET(_body.gobj()), &bar)) return;
    auto height = [](Gtk::Widget &widget, int width) {
        int minimum, natural;
        gtk_widget_measure(GTK_WIDGET(widget.gobj()), GTK_ORIENTATION_VERTICAL, width, &minimum, &natural,
                           nullptr, nullptr);
        return minimum;
    };
    auto const width = _body.get_width();
    double top = bar.origin.y;
    double end = top + height(_results, width) + _body.get_spacing();
    auto const kept = _list.get_selected_row();
    int const last = kept ? kept->get_index() : 0;
    for (int i = 0; i <= last; ++i) {
        auto row = _list.get_row_at_index(i);
        if (!row) break;
        if (i) top = end;
        end += height(*row, width);
    }
    // The old length would keep a short list from scrolling as far as a longer one needs.
    view->set_upper(std::max<double>(height(_body, width + _body.get_margin_end()), view->get_page_size()));
    bool const in_view = top >= place && end <= place + view->get_page_size();
    view->set_value(in_view ? place : top);
}

Glib::ustring PreflightWindow::report_text() const
{
    if (!_report || !_doc) return {};
    auto const &report = *_report;
    auto const &policy = report.policy;
    auto header = Glib::ustring(_("Print Preflight")) + "\n" + _scope.get_text() + "\n\n" +
                  Glib::ustring::compose(_("Output scale %1%%"), policy.output_scale * 100) + "\n" +
                  limits_text(policy) + "\n";
    if (policy.include_page_bleed) {
        header += _("Document bleed");
    } else if (policy.uses_custom_bleed()) {
        auto const &[top, right, bottom, left] = policy.custom_bleed_pt;
        header += Glib::ustring::compose(
            _("Saved PDF bleed    Top %1 pt    Right %2 pt    Bottom %3 pt    Left %4 pt"), top, right, bottom, left);
    } else {
        header += _("Trim only");
    }
    header += "\n\n" + _summary.get_text() + "\n" + _counts.get_text();
    if (report.truncated) header += "\n" + Glib::ustring(_("The check reached its limit. Some artwork remains unchecked."));
    header += "\n\n" + Glib::ustring::compose(_("Matching findings    %1 of %2"), _shown.size(), report.findings.size());
    if (auto const page = page_filter()) {
        header += "    " + (*page ? Glib::ustring::compose(_("Page %1"), *page) : Glib::ustring(_("No page")));
    }
    if (auto const category = filter()) header += "    " + Glib::ustring(category_name(*category));
    if (!_query.empty()) header += "\n" + Glib::ustring::compose(_("Find    %1"), quoted_name(_find.get_text()));

    // The check itself limits the number of findings. Long repeated labels
    // can still make a huge text buffer. Stop before a finding, never mid-ID.
    constexpr std::size_t budget = 2 * 1024 * 1024;
    std::string rows;
    std::size_t included = 0;
    for (auto i : _shown) {
        auto const detail = finding_detail(report.findings[i], *_doc);
        if (rows.size() + 2 + detail.bytes() > budget) {
            header += "\n" + Glib::ustring::compose(
                _("Text limit reached. Included %1 of %2 matches. Narrow the filter for the others."),
                included, _shown.size());
            break;
        }
        rows += "\n\n";
        rows += detail.raw();
        ++included;
    }
    return header + rows;
}

Glib::ustring PreflightWindow::report_status() const
{
    auto const &r = *_report;
    Glib::ustring const general = r.truncated ? _("The check reached its limit. Some artwork remains unchecked.") :
                                  r.findings.empty() ? _("No findings from these checks.") :
                                  _("Select a finding and press Enter to locate its object.");
    if (!filter() && !page_filter() && _query.empty()) return general;
    if (!_shown.empty()) {
        return Glib::ustring::compose(_("This filter shows %1 of %2 findings."), _shown.size(), r.findings.size()) +
               " " + general;
    }
    // An empty category is not a clean report, and even less so if the check stopped early.
    auto const none = Glib::ustring::compose(
        _("No findings match this filter. The full report has %1 findings."), r.findings.size());
    return r.truncated ? none + " " + general : none;
}

void PreflightWindow::show_page(std::size_t offset, std::optional<std::size_t> keep)
{
    if (_read_report.get_popover()->get_visible()) _read_report.popdown();
    _read_report.set_sensitive(_report.has_value());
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
        if ((!page || *page == f.page) && (!category || f.severity == *category) &&
            (_query.empty() || _index.matches(i, f, _query))) _shown.push_back(i);
    }
    auto const size = _shown.size();
    // Without a match for the finding to keep, this is the size.
    std::size_t const kept = keep ? std::ranges::find(_shown, *keep) - _shown.begin() : size;
    if (kept < size) offset = kept - kept % page_size;
    _offset = offset < size ? offset : 0;
    auto const end = std::min(size, _offset + page_size);
    _previous.set_visible(size > page_size);
    _next.set_visible(size > page_size);
    _previous.set_sensitive(_offset > 0);
    _next.set_sensitive(end < size);
    auto range = size ? Glib::ustring::compose(_("%1–%2 of %3"), _offset + 1, end, size) : Glib::ustring{};
    if (!size && !_query.empty()) range = "0";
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
    // Only now do the rows and _shown agree on which finding is which.
    if (kept < size) _list.select_row(*_list.get_row_at_index(static_cast<int>(kept - _offset)));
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

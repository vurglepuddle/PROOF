// SPDX-License-Identifier: GPL-2.0-or-later
#include "formats.h"

#include <algorithm>
#include <initializer_list>
#include <utility>
#include <gtkmm/cellrenderertext.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/entry.h>
#include <gtkmm/stack.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <gtk/gtk.h>

#include "extension/db.h"
#include "extension/internal/pdfoutput/page-bleed.h"
#ifdef WITH_CAPYPDF
#include "extension/internal/pdfoutput/pdf-output.h"
#endif
#include "extension/output.h"
#include "util/scope_exit.h"
#include "views.h"

namespace Inkscape::UI::Dialog::ExportPlanning {

Extension::Output *lookup(std::string const &id)
{
    auto ext = dynamic_cast<Extension::Output *>(Extension::db.get(id.c_str()));
    return ext && !ext->deactivated() ? ext : nullptr;
}

namespace {
constexpr double factors[] = {.5, 1, 1.5, 2, 3, 4};
constexpr int width_index = std::size(factors);
constexpr int dpi_index = width_index + 2;

void compact(Gtk::ComboBoxText &combo, int width)
{
    combo.set_size_request(width, 40);
    combo.set_popup_fixed_width(false);
    // A wheel over a closed format list could discard that row's PDF options. Disable only the
    // combo's wheel handler, leaving GTK to scroll the enclosing lists and the open popup normally.
    auto controllers = gtk_widget_observe_controllers(GTK_WIDGET(combo.gobj()));
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_SCROLL(controller)) {
            gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(controller), GTK_PHASE_NONE);
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    auto cell = dynamic_cast<Gtk::CellRendererText *>(combo.get_first_cell());
    if (cell) {
        cell->property_ellipsize() = Pango::EllipsizeMode::END;
        cell->property_max_width_chars() = 5;
    }
}

}

class ExportFormatRows::Line : public Gtk::Box {
public:
    Line(ExportFormatRows &owner, Recipe recipe)
        : Gtk::Box(Gtk::Orientation::VERTICAL, 6)
        , _owner(owner)
        , _recipe(std::move(recipe))
    {
        add_css_class("format-row");
        append(_top);
        append(_notes);
        _notes.add_css_class("note");
        _notes.append(_info);
        _info.set_hexpand(true);
        // The row already has this line, so showing or hiding the cue doesn't move the list.
        _notes.append(_lossy);
        _lossy.set_name("ExportLossyPdf");
        _lossy.add_css_class("alert");
        _lossy.set_visible(false);
        _top.append(_sizes);
        _sizes.add(_raster);
        _sizes.add(_original);
        _original.set_xalign(0);
        _raster.append(_size);
        _raster.append(_value);
        _value.add(_dash);
        _value.add(_exact);
        _value.set_size_request(67, 40);
        _exact.set_width_chars(4);
        _exact.set_max_width_chars(5);
        _exact.set_enable_undo();
        _exact.set_tooltip_text(_("Enter whole pixels for Width or Height (1920 px / 2) or a resolution for DPI (150 dpi * 2)."));
        for (auto factor : factors) _size.append(size_text(factor) + "x");
        _size.append(_("Width"));
        _size.append(_("Height"));
        _size.append(_("DPI"));
        compact(_size, 92);
        _top.append(_format);
        compact(_format, 88);
        Extension::DB::OutputList extensions;
        Extension::db.get_output_list(extensions);
        std::map<Glib::ustring, unsigned> counts;
        for (auto ext : extensions) {
            if (!ext->deactivated() && ext->get_extension()) ++counts[Glib::ustring(ext->get_extension()).uppercase()];
        }
        for (auto ext : extensions) {
            if (ext->deactivated() || !ext->get_extension()) continue;
            auto suffix = Glib::ustring(ext->get_extension());
            if (suffix.size() < 2) continue;
            auto label = suffix.substr(1).uppercase();
            auto id = std::string_view(ext->get_id());
            if (id != SP_MODULE_KEY_RASTER_PNG && id != SP_MODULE_KEY_OUTPUT_SVG_INKSCAPE &&
                id != "org.inkscape.output.pdf.capypdf" && counts[suffix.uppercase()] > 1) {
                label += " · " + Glib::ustring(ext->get_filetypename());
            }
            _format.append(ext->get_id(), label);
        }
        _top.append(_settings);
        _settings.set_name("ExportFormatSettings");
        _settings.set_icon_name("preferences-system-symbolic");
        _settings.set_tooltip_text(_("Format settings"));
        _top.append(_suffix);
        _suffix.set_hexpand(true);
        // Reserve the full label even alongside the permanent scrollbar.
        _suffix.set_width_chars(6);
        _suffix.set_max_width_chars(6);
        _suffix.set_enable_undo();
        _suffix.set_placeholder_text(_("Suffix"));
        _top.append(remove);
        remove.set_tooltip_text(_("Remove this format"));
        _info.add(_description);
        truncate(_description);
        _info.add(_omitted);
        _omitted.set_name("ExportPdfOmissions");
        _omitted.add_css_class("alert");
        truncate(_omitted);
        _info.add(_combined);
        _combined.append(_one);
        _combined.append(_count);
        _one.set_active(_recipe.row.format.one_pdf);
        _suffix.set_text(_recipe.row.format.suffix);
        if (!_format.set_active_id(_recipe.id)) _format.set_active_id(SP_MODULE_KEY_RASTER_PNG);
        set_size(_recipe.row.size);
        select_format();
        _format.signal_changed().connect([this] {
            select_format();
            changed();
        });
        _size.signal_changed().connect([this] {
            auto index = _size.get_active_row_number();
            if (index >= width_index) _exact.set_text(index == dpi_index ? "300" : "1080");
            changed();
        });
        _exact.signal_changed().connect([this] { changed(); });
        _suffix.signal_changed().connect([this] { changed(); });
        _one.signal_toggled().connect([this] { changed(); });
        _settings.signal_clicked().connect(sigc::mem_fun(*this, &Line::settings));
        remove.signal_clicked().connect([this] {
            // Finish dispatching the button click before destroying the row.
            _remove_idle = Glib::signal_idle().connect([this] {
                _owner.remove_row(this);
                return false;
            });
        });
        sync();
    }

    void label(unsigned i)
    {
        auto name = [&](Gtk::Widget &control, char const *text) {
            accessible(control, Glib::ustring::compose(_("Row %1, %2"), i, text));
        };
        name(_size, _("Size"));
        name(_exact, _("Exact value"));
        name(_format, _("Format"));
        name(_settings, _("Format settings"));
        name(_suffix, _("Suffix"));
        name(remove, _("Remove this format"));
        name(_one, _("All in one PDF"));
    }

    void set_size(Size size)
    {
        if (size.kind == SizeKind::Scale) {
            auto it = std::find(std::begin(factors), std::end(factors), size.value);
            _size.set_active(it == std::end(factors) ? -1 : int(it - std::begin(factors)));
        } else {
            _size.set_active(width_index + int(size.kind) - 1);
            _exact.set_text(size_text(size.value));
        }
    }

    void describe(PlannedFile const *first, unsigned n, Mode mode)
    {
        bool const area_only = mode != Mode::Pages;
        if (_area_only != area_only) {
            _area_only = area_only;
            show_pdf_notes();
        }
        if (_omitted.get_visible()) {
            _info.set_visible_child(_omitted);
            return;
        }
        auto const &f = _recipe.row.format;
        if (_recipe.planned_row().format.latex) {
            _info.set_visible_child(_description);
            auto const text = mode == Mode::Pages ? _("Graphic and LaTeX text per artboard")
                                                  : _("Graphic and LaTeX text");
            _description.set_text(text);
            _description.set_tooltip_text(text);
            return;
        }
        if (!f.raster && f.extension == ".pdf" && mode == Mode::Pages) {
            _info.set_visible_child(_combined);
            auto pages = first ? first->pages : 0;
            _count.set_text(f.one_pdf ? Glib::ustring::compose(ngettext("%1 page", "%1 pages", pages), pages)
                                     : Glib::ustring::compose(ngettext("%1 file", "%1 files", n), n));
            return;
        }
        _info.set_visible_child(_description);
        Glib::ustring text = f.raster ? _("No size yet") : _("Original size");
        if (first && first->pixels) {
            auto const &p = *first->pixels;
            text = Glib::ustring::compose(_("%1 %2 × %3 px"), first->file.item.label, p.width, p.height);
            switch (_recipe.row.size.kind) {
                case SizeKind::Scale:
                    text += Glib::ustring::compose(_(" · Each at %1x"), size_text(_recipe.row.size.value));
                    break;
                case SizeKind::Width: text += _(" · Each at same width"); break;
                case SizeKind::Height: text += _(" · Each at same height"); break;
                case SizeKind::Dpi:
                    text += Glib::ustring::compose(_(" · Each at %1 DPI"), size_text(p.dpi));
                    break;
            }
        }
        auto compression = _recipe.options.find("compression");
        bool quality = _recipe.id != "org.inkscape.raster.tiff_output" ||
                       (compression != _recipe.options.end() && compression->second == "tiff_jpeg");
        if (auto it = _recipe.options.find("quality"); quality && it != _recipe.options.end()) {
            text += Glib::ustring::compose(_(" · Quality %1%%"), it->second);
        }
        _description.set_text(text);
        _description.set_tooltip_text(text);
    }

    Recipe const &recipe() const { return _recipe; }
    Gtk::Button remove{"×"};

private:
    void select_format()
    {
        auto id = _format.get_active_id().raw();
        auto ext = lookup(id);
        if (!ext) return;
        if (id != _recipe.id || _recipe.options.empty()) _recipe.options = read_options(*ext);
        _recipe.id = id;
        auto &format = _recipe.row.format;
        format.extension = ext->get_extension();
        format.raster = ext->is_raster();
        _sizes.set_visible_child(format.raster ? static_cast<Gtk::Widget &>(_raster) : _original);
        _settings.set_sensitive(ext->widget_visible_count() || id == "org.inkscape.output.pdf.capypdf");
        _format.set_tooltip_text(ext->get_filetypename());
        show_pdf_notes();
    }

    /// Describe the row without applying its settings to the writer.
    void show_pdf_notes()
    {
        Glib::ustring text, omitted, detail;
        auto ext = lookup(_recipe.id);
        // An export with LaTeX text keeps these choices but doesn't use them.
        if (ext && _recipe.id == "org.inkscape.output.pdf.capypdf" && !_recipe.planned_row().format.latex) {
            if (_area_only) {
                namespace Bleed = Extension::Internal::PdfBuilder::PageBleed;
                auto flag = [&](char const *key, char const *value = "true") {
                    auto it = _recipe.options.find(key);
                    return it != _recipe.options.end() && it->second == value;
                };
                bool const marks = flag("trimMarks") || flag("bleedMarks") || flag("registrationMarks") ||
                                   flag("colourBars") || flag("pageInformation");
                bool const custom = flag("usePageBleed", "false") && std::ranges::any_of(Bleed::KEYS, [&](auto key) {
                    auto it = _recipe.options.find(key);
                    if (it == _recipe.options.end()) return false;
                    return Bleed::points(g_ascii_strtod(it->second.c_str(), nullptr)) > 0;
                });
                if (marks && custom) {
                    omitted = _("No marks or custom bleed");
                    detail = _("This PDF will omit printer’s marks and custom bleed. Both require Artboards.");
                } else if (marks) {
                    omitted = _("No printer’s marks");
                    detail = _("This PDF will omit printer’s marks. They require Artboards.");
                } else if (custom) {
                    omitted = _("No custom bleed");
                    detail = _("This PDF will omit custom bleed. Choose Artboards to include it.");
                }
            }
            for (auto [key, choice] : std::initializer_list<std::pair<char const *, char const *>>{
                     {"downsampleRgb", _("Eligible RGB PNGs: reduce to %1 ppi")},
                     {"jpegRgb", _("Eligible RGB PNGs: JPEG quality %1")},
                     {"downsampleGray", _("Eligible grayscale PNGs: reduce to %1 ppi")},
                     {"jpegGray", _("Eligible grayscale PNGs: JPEG quality %1")}}) {
                auto it = _recipe.options.find(key);
                if (it == _recipe.options.end() || it->second == "off") continue;
                // A row saved by another build can have a choice this writer doesn't offer.
                if (!ext->get_param_optiongroup(key, nullptr) ||
                    !ext->get_param_optiongroup_contains(key, it->second.c_str())) continue;
                if (!text.empty()) text += "\n";
                text += Glib::ustring::compose(choice, it->second);
            }
        }
        bool const lossy = !text.empty();
        _lossy.set_visible(lossy);
        _lossy.set_tooltip_text(text);
        _omitted.set_text(omitted);
        _omitted.set_tooltip_text(detail);
        _omitted.set_visible(!omitted.empty());
        if (!detail.empty()) text = lossy ? detail + "\n" + text : detail;
        Glib::ustring const name = _("Format settings");
        _settings.set_tooltip_text(text.empty() ? name : name + "\n" + text);
        auto button = GTK_ACCESSIBLE(_settings.gobj());
        if (!text.empty()) {
            gtk_accessible_update_property(button, GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, text.c_str(), -1);
        } else {
            gtk_accessible_reset_property(button, GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
        }
    }

    void sync()
    {
        int i = _size.get_active_row_number();
        bool exact = i >= width_index;
        _value.set_visible_child(exact ? static_cast<Gtk::Widget &>(_exact) : _dash);
        auto &row = _recipe.row;
        if (exact) {
            row.size = read_size(SizeKind(i - width_index + 1), _exact.get_text().raw());
        } else {
            row.size = {SizeKind::Scale, i < 0 ? 0 : factors[i]};
        }
        row.format.suffix = _suffix.get_text();
        row.format.one_pdf = _one.get_active();
    }

    void changed()
    {
        sync();
        if (_owner.changed) _owner.changed();
    }

    void settings()
    {
        auto ext = lookup(_recipe.id);
        if (!ext) return;
        auto previous = read_options(*ext);
        auto gui = ext->get_gui();
        auto restore = scope_exit([&] {
            apply_options(*ext, previous);
            ext->set_gui(gui);
        });
        ext->set_gui(true);
        apply_options(*ext, _recipe.options);
#ifdef WITH_CAPYPDF
        Extension::Internal::PdfOutput::DialogDocument context(ext, _owner.document ? _owner.document() : nullptr);
#endif
        if (ext->prefs(true)) {
            _recipe.options = read_options(*ext);
            show_pdf_notes();
            changed();
        }
    }

    ExportFormatRows &_owner;
    Recipe _recipe;
    bool _area_only = false;
    sigc::scoped_connection _remove_idle;
    Gtk::Box _top{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Stack _sizes, _value, _info;
    Gtk::Box _raster{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Label _original{_("Original size")}, _dash{"—"}, _description, _omitted;
    Gtk::ComboBoxText _size, _format;
    Gtk::Entry _exact, _suffix;
    Gtk::Button _settings;
    Gtk::Box _combined{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::CheckButton _one{_("All in one PDF")};
    Gtk::Label _count;
    Gtk::Box _notes{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Label _lossy{_("Lossy PDF")};
};

ExportFormatRows::ExportFormatRows()
    : Gtk::Box(Gtk::Orientation::VERTICAL, 9)
    , _add(_("+ Add size or format"))
{
    append(_header);
    _header.set_margin_start(10);
    for (auto [title, width] : std::initializer_list<std::pair<char const *, int>>{
             {_("Size"), 92}, {_("Exact"), 67}, {_("Format"), 136}, {_("Suffix"), 60}}) {
        auto label = Gtk::make_managed<Gtk::Label>(title);
        label->set_xalign(0);
        label->add_css_class("note");
        label->set_size_request(width, -1);
        _header.append(*label);
    }
    append(_scroll);
    _scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::ALWAYS);
    _scroll.set_overlay_scrolling(false);
    _scroll.set_min_content_height(316);
    _scroll.set_vexpand(true);
    _scroll.set_child(_list);
    _add.signal_clicked().connect(sigc::mem_fun(*this, &ExportFormatRows::add));
    append(_actions);
    _actions.set_homogeneous(true);
    _actions.append(_add);
    _actions.append(defaults);
    _defaults_label.set_wrap(true);
    _defaults_label.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    _defaults_label.set_justify(Gtk::Justification::CENTER);
    defaults.set_child(_defaults_label);
}

ExportFormatRows::~ExportFormatRows() = default;

void ExportFormatRows::defaults_action(bool restore, bool available)
{
    defaults.set_sensitive(available);
    _defaults_label.set_text(restore ? _("Restore rows") : _("Use drawing defaults"));
    accessible(defaults, restore ? _("Restore previous export sizes and formats")
                                 : _("Use drawing defaults for export sizes and formats"));
    defaults.set_tooltip_text(restore
        ? _("Restore the previous sizes and formats before editing a row or closing Export.")
        : _("Use one PNG at the object, drawing or Preferences resolution. Closing Export clears your saved sizes and formats."));
}

std::vector<Recipe> ExportFormatRows::recipes() const
{
    std::vector<Recipe> result;
    for (auto const &row : _rows) result.push_back(row->recipe());
    return result;
}

void ExportFormatRows::append_row(Recipe recipe)
{
    auto row = std::make_unique<Line>(*this, std::move(recipe));
    _list.append(*row);
    _rows.push_back(std::move(row));
    renumber();
}

void ExportFormatRows::reset(std::vector<Recipe> rows)
{
    for (auto const &row : _rows) _list.remove(*row);
    _rows.clear();
    for (auto &row : rows) {
        if (lookup(row.id)) append_row(std::move(row));
    }
    if (_rows.empty()) append_row({{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}});
}

void ExportFormatRows::add()
{
    std::vector<Row> rows;
    Recipe recipe{{{".png", ""}, {}}, SP_MODULE_KEY_RASTER_PNG, {}};
    for (auto const &line : _rows) {
        rows.push_back(line->recipe().row);
        if (rows.back().format.raster) recipe = line->recipe();
    }
    if (auto next = next_size(rows, recipe.row.format)) {
        recipe.row = *next;
    } else {
        // All presets are in use. Start another 1x row without carrying
        // the previous scale's suffix. The file plan resolves duplicates.
        recipe.row.size = {};
        recipe.row.format.suffix.clear();
    }
    append_row(std::move(recipe));
    _rows.back()->remove.grab_focus();
    if (changed) changed();
}

void ExportFormatRows::remove_row(Line *line)
{
    if (_rows.size() < 2) return;
    _list.remove(*line);
    std::erase_if(_rows, [line](auto const &r) { return r.get() == line; });
    renumber();
    if (changed) changed();
}

void ExportFormatRows::renumber()
{
    unsigned i = 0;
    for (auto const &row : _rows) {
        row->label(++i);
        row->remove.set_sensitive(_rows.size() > 1);
    }
}

void ExportFormatRows::describe(Plan const &plan, Mode mode)
{
    std::size_t pos = 0;
    for (std::size_t i = 0; i < _rows.size(); ++i) {
        auto start = pos;
        while (pos < plan.outputs.size() && plan.outputs[pos].file.format == i) ++pos;
        _rows[i]->describe(pos > start ? &plan.outputs[start] : nullptr, pos - start, mode);
    }
}

void ExportFormatRows::hint(double dpi, double base_dpi)
{
    if (_rows.size() == 1 && dpi > 0 && _rows.front()->recipe().row.format.raster) {
        _rows.front()->set_size(hinted_size(dpi, base_dpi));
    }
}

} // namespace Inkscape::UI::Dialog::ExportPlanning

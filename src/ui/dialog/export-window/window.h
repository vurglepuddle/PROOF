// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXPORT_WINDOW_H
#define INKSCAPE_EXPORT_WINDOW_H

#include "formats.h"
#include "views.h"
#include "ui/widget/color-picker.h"
#include <array>
#include <optional>
#include <gtkmm/checkbutton.h>
#include <gtkmm/comboboxtext.h>
#include <gtkmm/entry.h>
#include <gtkmm/progressbar.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/window.h>

class SPDesktop;
class SPObject;
class SPItem;
namespace Inkscape { class Drawing; }

namespace Inkscape::UI::Dialog::ExportPlanning {

void show_export_window(SPDesktop &desktop);
void set_theme(Gtk::Window &window, bool dark);
void restore_position(Gtk::Window &window);
void save_position(Gtk::Window &window);

class ExportWindow final : public Gtk::Window, public std::enable_shared_from_this<ExportWindow> {
public:
    ExportWindow(SPDocument &document, SPDesktop *desktop);
    ~ExportWindow() override;

private:
    friend class WindowPictures;
    void build_left();
    void build_right();
    void build_footer();
    void connect_document();
    void release_document();
    void close_document();
    void restore();
    void remember();
    void toggle_defaults();
    void apply_hints(bool include_path);
    void hints(SPObject *target);
    void commit_hints();
    void browse();
    void open_folder();
    void set_pdf_action(std::string path = {});
    void mode(Mode mode);
    void refresh_art();
    void refresh_pictures();
    void schedule_refresh(bool edited = true);
    void observe_art();
    void update_custom();
    void custom_error(unsigned index);
    bool accept_custom(std::string const &unit);
    void submit();
    void update_plan();
    void status(std::string const &text);
    void details();
    void start(bool retry);
    bool confirm(std::string const &title, std::string const &message, std::string const &accept);
    bool advance();
    void finish(std::string pdf = {});
    void cancel();
    bool key(guint keyval, guint code, Gdk::ModifierType mods);
    Surface render(Tile const &tile);
    std::vector<Tile> candidates();
    std::string directory() const;
    uint32_t background() const;
    std::string idle_status() const;
    void resize();

    SPDocument *_doc;
    SPDesktop *_desktop;
    std::vector<sigc::scoped_connection> _connections, _objects;
    sigc::scoped_connection _refresh, _advance;
    std::map<std::string, Geom::Rect> _previous;
    std::set<std::string> _dirty;
    std::shared_ptr<Drawing> _drawing;
    unsigned _vision = 0;
    bool _updating = true;
    bool _busy = false;
    bool _confirming = false;
    bool _name_edited = false;
    bool _folder_edited = false;
    struct TargetHint {
        Glib::ustring path, previous_name, previous_folder;
    };
    std::optional<TargetHint> _target_hint;
    bool _remembered_rows = false;
    bool _rows_edited = false;
    std::string _saved_rows;
    uint64_t _row_revision = 0;
    std::vector<Recipe> _restore_rows;
    bool _background_edited = false;
    bool _narrow = false;
    bool _closed = false;
    bool _art_changed = false;
    bool _preferences = true;
    Mode _mode = Mode::Pages;
    std::vector<Candidate> _selected;
    ExportTileModel _tiles;
    Plan _plan{};
    std::unique_ptr<ExportRun> _run;
    std::unique_ptr<SPDocument> _snapshot;
    // The document was edited after the snapshot, so a retry would write old
    // artwork. Unlike _art_changed, a mere change of selection doesn't count.
    bool _snapshot_stale = false;
    std::vector<Recipe> _frozen;
    Extension::MissingLinkAction _links = Extension::MissingLinkAction::RequirePresent;
    uint32_t _back = 0;
    std::string _message, _details, _destination, _pdf_path;

    Gtk::Box _root{Gtk::Orientation::VERTICAL};
    Gtk::ScrolledWindow _outer;
    Gtk::Box _halves;
    Gtk::Box _left{Gtk::Orientation::VERTICAL, 12};
    Gtk::Box _tabs;
    std::map<Mode, Gtk::ToggleButton *> _choices;
    Gtk::Box _tools{Gtk::Orientation::HORIZONTAL, 10};
    Gtk::Button _all{_("All")}, _none{_("None")};
    Gtk::Label _count;
    Gtk::Box _options{Gtk::Orientation::HORIZONTAL, 12};
    Gtk::CheckButton _each{_("One file for each object")};
    Gtk::CheckButton _only{_("Show only the ticked objects")};
    Gtk::CheckButton _selected_only{_("Show only the selected objects")};
    Gtk::Box _custom{Gtk::Orientation::HORIZONTAL, 5};
    class Coordinate final : public Gtk::SpinButton {
    public:
        Coordinate();
        int input(double &value, std::string const &unit);
        bool read(double &value, std::string const &unit) const;
        bool in_range(double &value) const;
    private:
        bool _edited = false;
        bool _unfinished = false;
    };
    std::string _unit = "px";
    std::array<Coordinate, 4> _coords;
    Gtk::ComboBoxText _units;
    ExportTileGrid _grid;
    Gtk::Label _empty{_("Select objects in the document.")};

    Gtk::Box _right{Gtk::Orientation::VERTICAL, 10};
    Gtk::Label _sizes{_("Sizes and formats")}, _save{_("Save to")};
    ExportFormatRows _formats;
    Gtk::Box _background{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::ComboBoxText _colour;
    Gtk::Button _browse{_("Browse…")};
    Gtk::Box _folder_line{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Box _name_line{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Entry _folder, _name;
    Gtk::Button _create{_("Create folder")};
    ExportFileList _files;
    Gtk::Box _footer{Gtk::Orientation::HORIZONTAL, 12};
    Gtk::Box _feedback{Gtk::Orientation::VERTICAL, 3};
    Gtk::Label _status;
    Gtk::ProgressBar _progress;
    Gtk::Button _show_details{_("Details")}, _retry{_("Retry failed")}, _open{_("Open folder")};
    Gtk::Button _open_pdf{_("Open PDF")};
    Gtk::CheckButton _after{_("Open the folder afterwards")};
    Gtk::Button _export{_("Export")};
    UI::Widget::ColorPicker _picker{_("Background behind the art"), _("Choose a colour"), Colors::Color(0xffffffff), false};
};

} // namespace Inkscape::UI::Dialog::ExportPlanning
#endif

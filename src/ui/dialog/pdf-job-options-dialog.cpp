// SPDX-License-Identifier: GPL-2.0-or-later
#include "pdf-job-options-dialog.h"

#include <giomm/file.h>
#include <giomm/fileinfo.h>
#include <giomm/fileinputstream.h>
#include <giomm/liststore.h>
#include <glibmm/i18n.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/dialog.h>
#include <gtkmm/filefilter.h>
#include <gtkmm/label.h>
#include <gtkmm/scrolledwindow.h>

#include "choose-file.h"
#include "io/link-policy.h"
#include "ui/dialog-run.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace Inkscape::UI::Dialog::JobOptions {

bool local_settings_path(Gio::File const &file)
{
    if (!file.is_native() || file.get_uri_scheme() != "file") return false;
    auto const path = file.get_path();
    constexpr std::string_view suffix = ".joboptions";
    if (!g_path_is_absolute(path.c_str()) || path.starts_with("//") || !IO::network_share(path).empty() ||
        path.size() <= suffix.size() || g_ascii_strcasecmp(path.c_str() + path.size() - suffix.size(), suffix.data())) {
        return false;
    }
#ifdef _WIN32
    // A drive letter may refer to a mapped share. Exclude device paths and alternate streams too.
    if (!g_ascii_isalpha(path[0]) || path[1] != ':' || path.find(':', 2) != std::string::npos) return false;
    char const drive[] = {path[0], ':', '\\', 0};
    auto const type = GetDriveTypeA(drive);
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK) return false;
#endif
    return true;
}

namespace {

Preview load_local(Gio::File &file, PdfExportSettings const &current, Capabilities available)
{
    Preview failed;
    failed.error = _("Choose a local .joboptions file.");
    if (!local_settings_path(file) ||
        file.query_file_type(Gio::FileQueryInfoFlags::NOFOLLOW_SYMLINKS) != Gio::FileType::REGULAR) return failed;

    auto input = file.read();
    auto const info = input->query_info("standard::type,standard::size");
    if (info->get_file_type() != Gio::FileType::REGULAR) return failed;

    // Bound the read itself in case the file grows after the size check.
    constexpr std::size_t limit = 1024 * 1024;
    failed.error = _("This .joboptions file is larger than 1 MiB.");
    if (info->get_size() > static_cast<goffset>(limit)) return failed;
    std::string bytes(limit + 1, '\0');
    gsize count = 0;
    if (!input->read_all(bytes.data(), bytes.size(), count)) {
        failed.error = _("The .joboptions file could not be read.");
        return failed;
    }
    if (count > limit) return failed;
    if (static_cast<goffset>(count) != info->get_size()) {
        failed.error = _("The file changed while it was being read. Choose it again.");
        return failed;
    }
    return preview(std::string_view(bytes.data(), count), current, available);
}

Glib::ustring lines(std::vector<Glib::ustring> const &items)
{
    Glib::ustring result;
    for (auto const &item : items) {
        if (!result.empty()) result += "\n";
        result += "• ";
        result += item;
    }
    return result;
}

} // namespace

Preview read_file(Gio::File &file, PdfExportSettings const &current, Capabilities available)
{
    try {
        return load_local(file, current, available);
    } catch (Glib::Error const &) {
        Preview failed;
        failed.error = _("The .joboptions file could not be read.");
        return failed;
    }
}

bool review(Gtk::Window &parent, Preview const &draft)
{
    Gtk::Dialog dialog(_("Review PDF Settings"), parent, true);
    dialog.set_name("PdfJobOptionsReview");
    dialog.set_default_size(510, -1);
    auto content = dialog.get_content_area();
    content->set_margin(12);
    auto scroll = Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll->set_min_content_height(90);
    scroll->set_max_content_height(345);
    scroll->set_propagate_natural_height();
    scroll->set_vexpand();
    auto list = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
    scroll->set_child(*list);
    content->append(*scroll);

    auto label = [&](char const *name, Glib::ustring const &text, bool heading = false) {
        auto widget = Gtk::make_managed<Gtk::Label>();
        widget->set_name(name);
        widget->set_text(text); // File content is always literal, including markup and mnemonics.
        widget->set_xalign(0);
        widget->set_wrap();
        widget->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        if (heading) widget->add_css_class("heading");
        else widget->set_selectable();
        list->append(*widget);
    };
    if (!draft.error.empty()) {
        label("PdfJobOptionsError", draft.error);
    } else {
        if (draft.can_apply()) {
            label("PdfJobOptionsNote", _("Only the listed settings will be copied. PROOF keeps its current PDF "
                                         "standard, color and font settings."));
        } else {
            label("PdfJobOptionsError", _("This file contains no PDF settings that PROOF can copy."));
        }
        // Apply is always in view, so a long list of settings must not push the warnings out of it.
        if (!draft.warnings.empty()) {
            label("PdfJobOptionsWarningsTitle", _("Warnings"), true);
            label("PdfJobOptionsWarnings", lines(draft.warnings));
        }
        if (draft.can_apply()) {
            label("PdfJobOptionsChoicesTitle", _("Settings to copy"), true);
            label("PdfJobOptionsChoices", lines(draft.choices));
        }
        label("PdfJobOptionsSkipped", Glib::ustring::compose(
            ngettext("%1 setting skipped", "%1 settings skipped", draft.skipped), draft.skipped));
    }

    auto const dismiss = draft.can_apply() ? Gtk::ResponseType::CANCEL : Gtk::ResponseType::CLOSE;
    auto cancel = dialog.add_button(draft.can_apply() ? _("_Cancel") : _("_Close"), dismiss);
    cancel->set_name(draft.can_apply() ? "PdfJobOptionsCancel" : "PdfJobOptionsClose");
    if (draft.can_apply()) {
        dialog.add_button(_("_Apply"), Gtk::ResponseType::APPLY)->set_name("PdfJobOptionsApply");
    }
    dialog.set_default_response(dismiss);
    dialog.set_focus(*cancel);
    return UI::dialog_run(dialog) == Gtk::ResponseType::APPLY && draft.can_apply();
}

std::optional<PdfExportSettings> choose(Gtk::Window &parent, PdfExportSettings const &current, Capabilities available,
                                        Glib::RefPtr<Gio::File> file)
{
    Preview draft;
    try {
        if (!file) {
            auto filters = Gio::ListStore<Gtk::FileFilter>::create();
            auto filter = Gtk::FileFilter::create();
            filter->set_name(_("PDF settings (*.joboptions)"));
            filter->add_suffix("joboptions");
            filters->append(filter);
            std::string folder;
            file = choose_file_open(_("Copy PDF Settings"), &parent, filters, folder, _("_Review"));
            if (!file) return {};
        }
        draft = read_file(*file, current, available);
    } catch (Glib::Error const &) {
        draft.error = _("The .joboptions file could not be read.");
    }
    if (!review(parent, draft)) return {};
    return draft.settings;
}

} // namespace Inkscape::UI::Dialog::JobOptions

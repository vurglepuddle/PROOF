// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_EXTENSION_EXPORT_REPORT_H
#define INKSCAPE_EXTENSION_EXPORT_REPORT_H

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <glibmm/i18n.h>
#include <glibmm/ustring.h>

namespace Inkscape::Extension {

enum class Severity { Warning, Error };
enum class MissingLinkAction { RequirePresent, Ignore, Cancel };
struct Finding {
    std::string object;
    std::string reason;
    Severity severity;
};

// An outcome of writing, not a preflight assessment of the document.
struct ExportReport {
    std::vector<Finding> findings;
    bool written = false;

    void add(std::string object, std::string reason, Severity severity, bool group_in_log = false)
    {
        auto &group = _groups[{severity, reason}];
        group.group_in_log |= group_in_log;
        if (!group.objects.insert(object).second) return;
        if (group.first.size() < 3) group.first.push_back(object);
        findings.push_back({std::move(object), std::move(reason), severity});
    }
    void error(std::string object, std::string reason) { add(std::move(object), std::move(reason), Severity::Error); }
    void missing_link(std::string object, std::string const &path, MissingLinkAction action) {
        add(std::move(object), std::string(_("Linked picture is missing: ")) + path,
            action == MissingLinkAction::Ignore ? Severity::Warning : Severity::Error);
    }
    bool has_errors() const
    {
        return std::any_of(findings.begin(), findings.end(), [](auto const &f) { return f.severity == Severity::Error; });
    }
    std::string details(bool full = false) const
    {
        std::string text;
        for (auto const &f : findings) {
            std::string who = f.object;
            auto const &group = _groups.at({f.severity, f.reason});
            if (full && group.group_in_log) {
                // Resource warnings are once per resource, even in the log.
                // Keep the full object list and the individual findings.
                if (who != group.first.front()) continue;
                for (auto const &other : group.objects) {
                    if (other != f.object) who += ", " + other;
                }
            } else if (!full) {
                auto const count = group.objects.size();
                if (who != group.first.front()) continue;
                if (count > 1) {
                    who = Glib::ustring::compose(_("%1 objects"), count).raw() + ": " + who;
                    for (size_t i = 1; i < group.first.size(); ++i) who += ", " + group.first[i];
                    if (count > group.first.size()) {
                        who += ", " + Glib::ustring::compose(_("and %1 more"), count - group.first.size()).raw();
                    }
                }
            }
            text += "\n" + std::string(f.severity == Severity::Error ? _("Error") : _("Warning")) +
                    " [" + who + "]: " + f.reason;
        }
        return text;
    }
    std::string summary(bool full = false) const
    {
        return std::string(!written ? _("Export failed.") : findings.empty() ? _("Export completed.") :
            _("PDF written with export findings. Some content may be missing or not converted.")) + details(full);
    }
private:
    struct Group {
        bool group_in_log = false;
        std::set<std::string> objects;
        std::vector<std::string> first;
    };
    std::map<std::pair<Severity, std::string>, Group> _groups;
};

// Fault injection for automated tests only. No preference or command-line option.
inline bool export_test_failure(char const *kind, std::string const &object)
{
    auto const value = g_getenv("PROOF_TEST_PDF_FAILURE");
    return value && std::string(value) == std::string(kind) + ":" + object;
}

} // namespace Inkscape::Extension
#endif

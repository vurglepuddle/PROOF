// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_UI_DIALOG_PREFLIGHT_LIMITS_H
#define INKSCAPE_UI_DIALOG_PREFLIGHT_LIMITS_H

#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "preferences.h"
#include "preflight/report.h"
#include "preset-name.h"

namespace Inkscape::UI::Dialog::PreflightLimits {

inline constexpr unsigned MAX_SETS = 64;
inline constexpr unsigned MAX_NAME = 60;
inline constexpr char ROOT[] = "/dialogs/printpreflight/limits";

/// A snapshot of one named set, independent of the open job. Never assign
/// the whole policy to a window. Scale and bleed belong to the current job.
struct Preset {
    Glib::ustring name;
    Preflight::Policy limits;
    unsigned slot = MAX_SETS;
    std::string record;
};

enum class Result { Saved, InvalidName, Duplicate, InvalidLimits, Full, WriteFailed };

namespace Detail {

inline std::string path(unsigned slot)
{
    return std::string(ROOT) + "/set" + std::to_string(slot);
}

inline bool valid_name(Glib::ustring const &name)
{
    if (name.bytes() > 4 * MAX_NAME || !name.validate() || name.size() > MAX_NAME ||
        PresetName::name_key(name).empty()) return false;
    for (gunichar c : name) {
        auto const type = g_unichar_type(c);
        if (type == G_UNICODE_CONTROL || type == G_UNICODE_LINE_SEPARATOR ||
            type == G_UNICODE_PARAGRAPH_SEPARATOR || c == 0xfffe || c == 0xffff) return false;
    }
    return true;
}

// Store each complete set as one XML attribute. Integers in display units
// (hundredths for sizes) avoid profile-locale rounding and partial writes.
// The name follows all fields so literal separators and slashes are safe.
inline std::optional<std::string> encode(Preflight::Policy const &p, Glib::ustring const &name)
{
    std::string data = "1|";
    auto field = [&](double value, int factor, int low, int high) {
        double const units = value * factor;
        if (!std::isfinite(units) || units < low || units > high || value != std::round(units) / factor) {
            return false;
        }
        data += std::to_string(std::lround(units)) + "|";
        return true;
    };
    if (!field(p.minimum_ppi, 1, 1, 100000) ||
        !field(p.minimum_em_pt, 100, 1, 10000000) || !field(p.minimum_line_pt, 100, 1, 10000000) ||
        !field(p.text_margin_mm, 100, 0, 10000000) || !field(p.maximum_cmyk_percent, 1, 0, 400)) return {};
    return data + name.raw();
}

inline std::optional<Preset> parse(unsigned slot, std::string const &record)
{
    std::string_view tail(record);
    if (record.size() > 320 || !tail.starts_with("1|")) return {};
    tail.remove_prefix(2);
    std::array<unsigned, 5> values;
    for (auto &n : values) {
        auto const split = tail.find('|');
        if (split == tail.npos || !split) return {};
        auto const end = tail.data() + split;
        auto const [p, ec] = std::from_chars(tail.data(), end, n);
        if (ec != std::errc{} || p != end) return {};
        tail.remove_prefix(split + 1);
    }
    Preset set{Glib::ustring(std::string(tail)), {}, slot, record};
    if (!valid_name(set.name) || PresetName::trimmed(set.name).raw() != tail) return {};
    auto &p = set.limits;
    p.minimum_ppi = values[0];
    p.minimum_em_pt = values[1] / 100.;
    p.minimum_line_pt = values[2] / 100.;
    p.text_margin_mm = values[3] / 100.;
    p.maximum_cmyk_percent = values[4];
    if (encode(p, set.name) != record) return {};
    return set;
}

} // namespace Detail

/// Leave unknown or damaged records untouched, including when saving another.
inline std::vector<Preset> list()
{
    std::vector<Preset> result;
    auto prefs = Preferences::get();
    for (unsigned i = 0; i < MAX_SETS; ++i) {
        if (auto row = Detail::parse(i, prefs->getString(Detail::path(i)).raw())) {
            result.push_back(std::move(*row));
        }
    }
    return result;
}

/// Another open window may have deleted a set and reused its slot.
inline bool current(Preset const &set)
{
    return set.slot < MAX_SETS && !set.record.empty() &&
           Preferences::get()->getString(Detail::path(set.slot)).raw() == set.record;
}

inline Result save_as(Glib::ustring const &text, Preflight::Policy const &p, Preset &saved)
{
    if (!text.validate()) return Result::InvalidName;
    auto const name = PresetName::trimmed(text);
    if (!Detail::valid_name(name)) return Result::InvalidName;
    auto const data = Detail::encode(p, name);
    if (!data) return Result::InvalidLimits;
    auto const key = PresetName::name_key(name);
    for (auto const &existing : list()) {
        if (PresetName::name_key(existing.name) == key) return Result::Duplicate;
    }
    auto prefs = Preferences::get();
    for (unsigned i = 0; i < MAX_SETS; ++i) {
        auto const path = Detail::path(i);
        if (prefs->hasPref(path)) continue;
        auto set = Detail::parse(i, *data);
        if (!set) return Result::InvalidLimits;
        prefs->setString(path, *data);
        if (!current(*set)) return Result::WriteFailed;
        saved = std::move(*set);
        return Result::Saved;
    }
    return Result::Full;
}

inline bool erase(Preset const &set)
{
    if (!current(set)) return false;
    auto const path = Detail::path(set.slot);
    auto prefs = Preferences::get();
    prefs->remove(path);
    return !prefs->hasPref(path);
}

} // namespace Inkscape::UI::Dialog::PreflightLimits
#endif

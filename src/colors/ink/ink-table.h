// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_COLORS_INK_TABLE_H
#define INKSCAPE_COLORS_INK_TABLE_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class SPDocument;
namespace Inkscape::Colors { class DocumentCMS; }

namespace Inkscape::Ink {

// Local to this table. Never serialise an id or compare ids across snapshots.
using InkId = std::uint32_t;
inline constexpr InkId Cyan = 0, Magenta = 1, Yellow = 2, Black = 3, FirstSpot = 4;

// An ICC file, never an lcms handle or a reference to a mutable document space.
using ProfileRef = std::shared_ptr<std::vector<unsigned char> const>;

// CMYK only. Equal names, ICC header IDs and lcms re-encodings are not
// evidence that two profile files describe the same press.
inline bool press_numbers(ProfileRef const &assigned, std::span<unsigned char const> profile)
{
    return profile.empty() || (assigned && std::ranges::equal(*assigned, profile));
}
enum class SourceSpace {
    DeviceGray, DeviceRGB, DeviceCMYK, IccGray, IccRGB, IccCMYK, Lab,
    Separation, DeviceN, All, None
};

struct AlternateColour {
    SourceSpace space;
    ProfileRef profile;
    std::array<double, 4> solid{}; // Lab in L*, a*, b* units. Other channels in [0,1].
    bool operator==(AlternateColour const &other) const;
};

enum class InkRole { Colour, White, Varnish, Cut, OtherFinishing };
enum class InkLaydown { Transparent, Opaque, OpaqueIgnore };

struct InkProperties {
    InkRole role = InkRole::Colour;
    InkLaydown laydown = InkLaydown::Transparent;
    std::optional<double> neutral_density;
    bool operator==(InkProperties const &) const = default;
};

struct Definition {
    std::string carrier;
    AlternateColour alternate;
    std::optional<InkProperties> properties; // explicit table entries only
    bool operator==(Definition const &) const = default;
};

struct InkDef : InkProperties {
    std::string name;
    bool process = false;
    std::optional<Definition> canonical;
    bool operator==(InkDef const &) const = default;
};

struct InkConflict {
    InkId ink;
    std::vector<Definition> seen; // document order, including the canonical carrier
    bool operator==(InkConflict const &) const = default;
};

struct InkProblem { // definition errors, independent of the sink's finding policy
    std::string carrier, reason;
    bool operator==(InkProblem const &) const = default;
};

class InkTable {
public:
    static std::shared_ptr<InkTable const> build(SPDocument const &doc);
    std::span<InkDef const> inks() const { return _inks; }
    std::optional<InkId> find(std::string_view name) const;
    std::span<InkConflict const> conflicts() const { return _conflicts; }
    std::span<InkProblem const> problems() const { return _problems; }
    // Each group shares a search key only. Its plates remain distinct.
    std::span<std::vector<InkId> const> near_duplicates() const { return _near; }
    std::uint64_t revision() const { return _revision; } // per document

private:
    friend class Colors::DocumentCMS;
    explicit InkTable(SPDocument const &doc);
    std::vector<InkDef> _inks;
    std::vector<InkConflict> _conflicts;
    std::vector<InkProblem> _problems;
    std::vector<std::vector<InkId>> _near;
    std::uint64_t _revision = 1;
};

} // namespace Inkscape::Ink
#endif

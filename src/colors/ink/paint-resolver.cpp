// SPDX-License-Identifier: GPL-2.0-or-later
#include "paint-resolver.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <set>
#include <sstream>

#include "ink-source.h"
#include "colors/cms/profile.h"
#include "colors/document-colors.h"
#include "colors/spaces/cms.h"
#include "document.h"
#include "object/sp-gradient.h"
#include "object/sp-image.h"
#include "object/sp-linear-gradient.h"
#include "object/sp-pattern.h"
#include "object/sp-radial-gradient.h"
#include "object/sp-root.h"
#include "object/sp-stop.h"
#include "object/sp-use.h"
#include "spot-ink.h"
#include "style.h"
#include "xml/repr.h"

namespace Inkscape::Ink {

bool ColourantSet::contains(InkId id) const
{
    if (skip) return false;
    if (id < FirstSpot) return all_process || (cmyk_mask & (1u << id));
    return all_spots || std::find(spots.begin(), spots.end(), id) != spots.end();
}

std::variant<ColourantSet, UnknownPaint> painted_colourants(
    InkColour const &colour, PaintClass kind, bool overprint, std::optional<unsigned> mode, EffectiveSpaces spaces,
    PressTarget const &target)
{
    if (target.plates) {
        for (auto const &spot : colour.spots) {
            if (std::find(target.plates->begin(), target.plates->end(), spot.ink) == target.plates->end()) {
                return UnknownPaint{"Spot conversion to process is not qualified."};
            }
        }
    }
    ColourantSet set;
    if (colour.source == SourceSpace::None) {
        set.skip = true;
    } else if (!overprint || colour.source == SourceSpace::All) {
        set.all_process = set.all_spots = true;
    } else if (colour.source == SourceSpace::Separation || colour.source == SourceSpace::DeviceN) {
        if (colour.named_process && spaces.blend != EffectiveSpace::DeviceCMYK) {
            return UnknownPaint{"Named process inks require a qualified CMYK blending space."};
        }
        set.cmyk_mask = colour.named_process;
        for (auto const &spot : colour.spots) set.spots.push_back(spot.ink);
    } else if (kind != PaintClass::Flat || mode == 0 ||
               (colour.source != SourceSpace::DeviceCMYK && colour.source != SourceSpace::IccCMYK) ||
               spaces.source == EffectiveSpace::Other || spaces.blend == EffectiveSpace::Other) {
        set.all_process = true;
    } else {
        if (mode != 1 || spaces.source == EffectiveSpace::Unknown || spaces.blend == EffectiveSpace::Unknown) {
            return UnknownPaint{"Unqualified overprint mode or effective CMYK space."};
        }
        for (unsigned i = 0; i < 4; ++i) if (colour.process[i] != 0) set.cmyk_mask |= 1u << i;
    }
    return set;
}

namespace {

std::string id_of(SPObject const &object)
{
    // Shadow children do not own ids. Keep the source id and instance ancestry.
    auto id = object.getAttribute("id");
    return id ? id : "";
}

bool text_descendant(SPObject const &object)
{
    auto const name = std::string_view(object.getRepr()->name());
    return name == "svg:tspan" || name == "svg:textPath" || name == "svg:tref" || name == "svg:a" ||
           name == "svg:flowSpan" || name == "svg:flowPara" || name == "svg:flowDiv";
}

char const *text_attribute(SPObject const &owner, char const *key)
{
    if (auto attr = owner.getAttribute(key)) return attr;
    if (!text_descendant(owner)) return nullptr;
    char const *found = nullptr;
    for (auto p = owner.parent; p; p = p->parent) {
        if (!found) found = p->getAttribute(key);
        auto const name = std::string_view(p->getRepr()->name());
        if (name == "svg:text" || name == "svg:flowRoot") return found;
        if (!text_descendant(*p)) break;
    }
    return nullptr;
}

} // namespace

void write_overprint(XML::Node &node, Overprint const &o)
{
    node.setAttribute("proof:overprint", o.fill && o.stroke ? "fill stroke" : o.fill ? "fill" : o.stroke ? "stroke" : nullptr);
    node.setAttribute("proof:overprint-mode", !o.mode ? nullptr : *o.mode ? "1" : "0");
}

Overprint PaintResolver::overprint(SPObject const &owner)
{
    Overprint result;
    if (auto flags = text_attribute(owner, "proof:overprint")) {
        std::istringstream words(flags);
        bool none = false;
        for (std::string token; words >> token;) {
            if (token == "fill") result.fill = true;
            else if (token == "stroke") result.stroke = true;
            else if (token == "none") none = true;
            else result.unknown = "Unknown overprint setting.";
        }
        if (none == (result.fill || result.stroke)) result.unknown = "Unknown overprint setting.";
    }
    if (auto mode = text_attribute(owner, "proof:overprint-mode")) {
        if (std::string_view(mode) == "0") result.mode = 0;
        else if (std::string_view(mode) == "1") result.mode = 1;
        else result.unknown = "Unknown overprint mode.";
    }
    return result;
}

namespace {

// Recover a winning, pre-interpretation declaration only where the style
// machinery identifies its origin. A sheet with an assigned profile can have
// lost the original model (RGB converted to document CMYK, for example).
std::optional<Colors::Color> source_colour(SPObject const &owner, SPIBase const &property,
                                           char const *key, Colors::Color const &computed)
{
    if (computed.getSpace()->getType() != Colors::Space::Type::CMS) return computed;
    if (!computed.getSpace()->hasValidCmsProfile()) return {};
    auto const *at = &owner;
    auto const *prop = &property;
    while ((!prop->set || prop->inherit) && at->parent && at->parent->style) {
        at = at->parent;
        auto const &style = *at->style;
        if (std::string_view(key) == "fill") prop = &style.fill;
        else if (std::string_view(key) == "stroke") prop = &style.stroke;
        else if (std::string_view(key) == "color") prop = &style.color;
        else prop = &style.stop_color;
    }
    if (prop->style_src == SPStyleSrc::STYLE_SHEET) {
        if (Colors::DocumentColors::assignedSpace(owner.document)) return {};
        return computed;
    }
    std::string text;
    if (prop->style_src == SPStyleSrc::ATTRIBUTE) {
        if (auto value = at->getAttribute(key)) text = value;
    } else {
        auto css = sp_repr_css_attr(at->getRepr(), "style");
        text = sp_repr_css_property(css, key, "");
        sp_repr_css_attr_unref(css);
    }
    if (text == "currentColor" && std::string_view(key) != "color") {
        return source_colour(owner, owner.style->color, "color", computed);
    }
    if (text.empty()) return {};
    return Detail::original(*owner.document, text);
}

Paint unknown(std::string reason)
{
    return {UnknownPaint{std::move(reason)}};
}

} // namespace

Overprint PaintResolver::instance_overprint(SPObject const &owner)
{
    auto flags = overprint(owner);
    // Only use instances can override a source. Ordinary groups never inherit
    // overprint. Walk from the shadow child out to the instance on the canvas.
    for (auto p = owner.parent; p; p = p->parent) {
        if (!is<SPUse>(p)) continue;
        auto copy = overprint(*p);
        // An old PDF import could leave mode 0 on unpainted halves. A new
        // instance tick starts at 1 on that leaf only, not on its siblings.
        if (!flags.fill && !flags.stroke) flags.mode.reset();
        if (p->getAttribute("proof:overprint")) {
            flags.fill = copy.fill;
            flags.stroke = copy.stroke;
        }
        if (copy.mode) flags.mode = copy.mode;
        if (!copy.unknown.empty()) flags.unknown = copy.unknown;
        // A clone of several paints has no single pair. A fill edit must
        // leave the source's differing stroke flags intact, and vice versa.
        auto override_flag = [&](char const *key, bool &value, bool present) {
            if (auto v = p->getAttribute(key)) {
                if (std::string_view(v) == "true") value = present;
                else if (std::string_view(v) == "false") value = false;
                else flags.unknown = "Unknown clone overprint setting.";
            }
        };
        auto style = owner.style;
        override_flag("proof:overprint-fill", flags.fill, style && !style->fill.isNone());
        override_flag("proof:overprint-stroke", flags.stroke, style && !style->stroke.isNone() &&
                      (style->stroke_width.computed > 0 || style->stroke_extensions.hairline));
    }
    return flags;
}

struct PaintResolver::State {
    Detail::Sources sources;
    std::map<SPGradient const *, Paint> gradients;

    Paint plain(Colors::Color const &colour, InkContext const &context)
    {
        auto components = sources.components(colour);
        if (!components) return unknown("Unsupported colour space, profile or channel value.");
        InkColour result{};
        result.source = components->space;
        result.profile = components->profile;
        result.process = components->solid;
        result.n_process = colour.getSpace()->getComponentCount();
        if (result.source == SourceSpace::IccCMYK && context.colour.cmyk &&
            press_numbers(context.colour.assigned, *result.profile)) {
            // Retain the original tag for snapshots. PDF emits the numbers directly.
            result.source = SourceSpace::DeviceCMYK;
        }
        if (result.source == SourceSpace::DeviceRGB) {
            result.source = SourceSpace::IccRGB;
            auto const &state = context.colour;
            if (!state.unknown.empty()) return unknown(state.unknown);
            result.profile = !state.cmyk && state.assigned ? state.assigned : state.srgb;
            if (!result.profile) return unknown("No RGB profile.");
        }
        return {std::move(result), colour.getOpacity()};
    }

    Paint named(SPObject const &carrier, InkTable const &table)
    {
        auto name = carrier.getAttribute("proof:ink");
        if (!name || !*name) return unknown("Spot ink name is empty.");
        auto text = carrier.getAttribute("proof:ink-tint");
        auto tint = text ? Detail::number(text) : std::optional(1.);
        if (!tint || *tint < 0 || *tint > 1) return unknown("Invalid spot tint.");
        InkColour result{};
        if (std::string_view(name) == "All") {
            result.source = SourceSpace::All;
            result.tint_all = *tint;
        } else if (std::string_view(name) == "None") {
            result.source = SourceSpace::None;
        } else {
            auto id = table.find(name);
            if (!id || !table.inks()[*id].canonical) return unknown("Missing or invalid ink definition.");
            auto alt = carrier.getAttribute("proof:ink-alternate");
            if (!alt) return unknown("Missing ink alternate.");
            auto colour = Detail::original(*carrier.document, alt);
            if (!colour || colour->getOpacity() != 1 || !sources.components(*colour)) {
                return unknown("Invalid ink alternate.");
            }
            result.source = SourceSpace::Separation;
            if (*id < FirstSpot) {
                result.named_process = 1u << *id;
                result.process[*id] = *tint;
            } else {
                result.spots.push_back({*id, *tint});
            }
        }
        return {std::move(result)};
    }

    Paint gradient_stop(SPStop const &stop, InkContext const &context, SPObject const *swatch = nullptr)
    {
        auto const display = stop.getColor();
        bool const recoloured = SpotInk::recoloured(stop.getRepr()); // Its ink no longer counts.
        Paint paint;
        if (swatch) {
            paint = named(*swatch, *context.inks);
        } else if (stop.getAttribute("proof:ink") && !recoloured) {
            paint = named(stop, *context.inks);
        } else {
            if (!recoloured && (stop.getAttribute("proof:ink-tint") || stop.getAttribute("proof:ink-alternate"))) {
                return unknown("Gradient stop has incomplete ink metadata.");
            }
            auto colour = source_colour(stop, stop.style->stop_color, "stop-color", display);
            if (!colour) return unknown("Unresolved gradient stop colour.");
            paint = plain(*colour, context);
        }
        paint.alpha = display.getOpacity(); // SPStop::getColor already includes stop-opacity.
        return paint;
    }

    Paint gradient(SPGradient const &g, InkContext const &context)
    {
        if (!is<SPLinearGradient>(&g) && !is<SPRadialGradient>(&g)) return unknown("Unsupported mesh paint.");
        auto const *source = g.getVector();
        if (!source || !source->hasStops()) return unknown("Gradient has no resolved stops.");
        auto ramp = std::make_shared<InkGradient>();
        ramp->id = id_of(g);
        ramp->radial = is<SPRadialGradient>(&g);
        ramp->object_bbox = g.getUnits() == SP_GRADIENT_UNITS_OBJECTBOUNDINGBOX;
        ramp->geometry = g.getGradientGeom();
        ramp->spread = g.fetchSpread();
        for (unsigned i = 0; i < 6; ++i) ramp->transform[i] = g.gradientTransform[i];
        if (auto method = source->getAttribute("proof:gradient-method")) {
            if (std::string_view(method) == "oklab") ramp->perceptual = true;
            else if (std::string_view(method) != "classic") return unknown("Unsupported gradient method.");
        }
        auto const solid = g.isSolid() || source->isSolid();
        auto const *ink_swatch = g.getAttribute("proof:ink") ? &g : source->getAttribute("proof:ink") ? source : nullptr;
        if (ink_swatch && !solid) return unknown("Ink metadata on a non-solid gradient.");
        if (!ink_swatch && (g.getAttribute("proof:ink-tint") || g.getAttribute("proof:ink-alternate") ||
                            source->getAttribute("proof:ink-tint") || source->getAttribute("proof:ink-alternate"))) {
            return unknown("Gradient has incomplete ink metadata.");
        }
        std::set<InkId> spots;
        for (auto const &child : source->children) {
            auto stop = cast<SPStop>(&child);
            if (!stop) continue;
            auto paint = gradient_stop(*stop, context, ink_swatch);
            if (solid || std::holds_alternative<UnknownPaint>(paint.value)) return paint;
            auto &colour = std::get<InkColour>(paint.value);
            if (colour.source == SourceSpace::All || colour.source == SourceSpace::None ||
                colour.named_process) return unknown("Unsupported named process or special gradient stop.");
            if (colour.source == SourceSpace::Separation) {
                spots.insert(colour.spots.front().ink);
            } else {
                if (ramp->process && (*ramp->process != colour.source ||
                    (colour.source != SourceSpace::DeviceCMYK && ramp->profile != colour.profile && (!colour.profile || !ramp->profile ||
                                                        *ramp->profile != *colour.profile)))) {
                    return unknown("Gradient needs a qualified process-space conversion.");
                }
                ramp->process = colour.source;
                ramp->profile = colour.profile;
            }
            auto const text = stop->getAttribute("proof:gradient-midpoint");
            auto midpoint = text ? Detail::number(text) : std::optional(.5);
            if (!midpoint || *midpoint < .13 || *midpoint > .87) return unknown("Invalid gradient midpoint.");
            auto previous = ramp->stops.empty() ? 0. : ramp->stops.back().offset;
            if (!std::isfinite(stop->offset)) return unknown("Invalid stop offset.");
            ramp->stops.push_back({std::clamp<double>(stop->offset, previous, 1.), *midpoint,
                                   paint.alpha, std::move(colour)});
        }
        if (ramp->stops.empty()) return unknown("Gradient has no stops.");
        if (!spots.empty()) {
            if (ramp->perceptual) return unknown("Perceptual gradient with named inks.");
            if (ramp->process && ramp->process != SourceSpace::DeviceCMYK) {
                return unknown("Unqualified mixed gradient space.");
            }
            ramp->spots.assign(spots.begin(), spots.end());
        }
        return {std::move(ramp)};
    }

    Paint resolve(SPIPaint const &paint, SPObject const &owner, char const *key, InkContext const &context)
    {
        if (paint.isContext()) return unknown("Context paint requires its referencing operation.");
        // Cascading an unresolved URI can leave only its fallback on a span.
        auto declaration = &paint;
        for (auto at = &owner; at; at = at->parent) {
            if (declaration->href && declaration->href->getURI() && !declaration->isPaintserver()) {
                return unknown("Unresolved paint server.");
            }
            if ((declaration->set && !declaration->inheritSource) || !at->parent || !at->parent->style) break;
            auto style = at->parent->style;
            if (std::string_view(key) == "fill") declaration = &style->fill;
            else declaration = &style->stroke;
        }
        if (paint.isNone()) return {};
        if (paint.isColor()) {
            auto source = source_colour(owner, paint, key, paint.getColor());
            if (!source) return unknown("Unresolved source colour or profile.");
            return plain(*source, context);
        }
        auto server = paint.href ? paint.href->getObject() : nullptr;
        if (auto g = cast<SPGradient>(server)) {
            auto [it, inserted] = gradients.try_emplace(g);
            if (inserted) it->second = gradient(*g, context);
            return it->second;
        }
        if (auto pattern = cast<SPPattern>(server)) {
            auto content = pattern;
            std::set<SPPattern const *> seen;
            for (auto at = pattern; at; at = at->ref.getObject()) {
                if (!seen.insert(at).second) return unknown("Circular pattern reference.");
                if (!content->hasItemChildren()) content = at;
                if (!at->href.empty() && !at->ref.getObject()) return unknown("Unresolved pattern reference.");
            }
            if (!content->hasItemChildren() || !pattern->isValid() ||
                id_of(*pattern).empty() || id_of(*content).empty()) return unknown("Invalid pattern tile.");
            return {PatternRef{id_of(*pattern), id_of(*content)}};
        }
        return unknown("Unsupported paint server.");
    }
};

PaintResolver::PaintResolver(SPDocument &doc, PressTarget target)
    : _state(std::make_unique<State>())
{
    using namespace Colors;
    using Space::Type;
    _context.inks = InkTable::build(doc);
    // A caller can retain a writable alias to a shared_ptr<const vector>.
    if (target.cmyk) target.cmyk = std::make_shared<std::vector<unsigned char> const>(*target.cmyk);
    _context.target = std::move(target);
    auto &state = _context.colour;
    auto &sources = _state->sources;
    state.cmyk = DocumentColors::mode(&doc) == Type::CMYK;
    auto assigned = DocumentColors::assignedSpace(&doc);
    if (assigned) state.assigned = sources.freeze(assigned->getProfile());
    auto root = doc.getReprRoot();
    if (root->attribute("proof:color-profile") && !state.assigned) {
        state.unknown = "Unresolved document colour profile.";
    }
    if (auto mode = root->attribute("proof:color-mode"); mode && !state.cmyk && std::string_view(mode) != "RGB") {
        state.unknown = "Unsupported document colour mode.";
    }
    state.working_rgb = sources.freeze(DocumentColors::workingProfile(Type::RGB));
    state.working_cmyk = sources.freeze(DocumentColors::workingProfile(Type::CMYK));
    state.srgb = sources.freeze(CMS::Profile::create_srgb());
    state.intent = assigned ? assigned->getIntent() : DocumentColors::workingIntent();
    state.black_point_compensation = state.intent == RenderingIntent::RELATIVE_COLORIMETRIC;
}

PaintResolver::~PaintResolver() = default;

Paint PaintResolver::gradient_stop(SPStop const &stop)
{
    return _state->gradient_stop(stop, _context);
}

Paint PaintResolver::fill(SPStyle const &style, SPObject const &owner)
{
    auto result = _state->resolve(style.fill, owner, "fill", _context);
    result.alpha *= style.fill_opacity.as_double();
    return result;
}

Paint PaintResolver::stroke(SPStyle const &style, SPObject const &owner)
{
    auto result = _state->resolve(style.stroke, owner, "stroke", _context);
    result.alpha *= style.stroke_opacity.as_double();
    return result;
}

std::shared_ptr<InkSnapshot const> InkSnapshot::capture(SPDocument &doc, PressTarget target)
{
    doc.ensureUpToDate();
    PaintResolver resolver(doc, std::move(target));
    static std::atomic<std::uint64_t> serial{0};
    auto snapshot = std::make_shared<InkSnapshot>();
    snapshot->revision = ++serial;
    snapshot->context = resolver.context();
    struct Pending {
        SPObject const *object;
        std::optional<std::size_t> parent;
    };
    std::vector<Pending> pending{{doc.getRoot(), {}}};
    while (!pending.empty()) {
        auto const [owner, parent] = pending.back();
        pending.pop_back();
        if (!owner->getRepr() || owner->getRepr()->type() != XML::NodeType::ELEMENT_NODE) continue;
        auto const index = snapshot->items.size();
        auto &entry = snapshot->items.emplace_back();
        entry.id = id_of(*owner);
        entry.element = owner->getRepr()->name();
        entry.parent = parent;
        entry.cloned = owner->cloned;
        if (auto const item = cast<SPItem>(owner)) {
            auto const *style = item->style;
            if (!style) {
                entry.unknown = "Missing item style.";
            } else {
                entry.fill = resolver.fill(*style, *owner);
                entry.stroke = resolver.stroke(*style, *owner);
                entry.overprint = resolver.instance_overprint(*owner);
                entry.opacity = style->opacity.as_double();
                entry.blend = style->mix_blend_mode.value;
                if (style->isolation.set) entry.explicit_isolation = style->isolation.value == SP_CSS_ISOLATION_ISOLATE;
                entry.isolated = style->isolation.value == SP_CSS_ISOLATION_ISOLATE ||
                    entry.opacity < 1 || entry.blend != SP_CSS_BLEND_NORMAL || item->getMaskObject() ||
                    item->isFiltered();
                if (auto isolation = owner->getAttribute("proof:isolation")) {
                    if (std::string_view(isolation) == "none") entry.explicit_isolation = entry.isolated = false;
                    else entry.unknown = "Unsupported isolation setting.";
                }
                if (auto knockout = owner->getAttribute("proof:knockout")) {
                    entry.knockout = std::string_view(knockout) == "true";
                    if (!entry.knockout && std::string_view(knockout) != "false") {
                        entry.unknown = "Unsupported knockout setting.";
                    } else {
                        entry.explicit_knockout = entry.knockout;
                    }
                }
                if (item->getMaskObject() || item->isFiltered() || item->getClipObject()) {
                    entry.unknown = "Mask, filter or clip requires scene resolution.";
                }
            }
            if (is<SPImage>(item)) {
                entry.unknown = "Picture samples require image resolution.";
                entry.fill = unknown(entry.unknown);
                entry.stroke = {};
            } else if (auto use = cast<SPUse>(item); use && !use->child) {
                entry.unknown = "Unresolved clone.";
                entry.fill = entry.stroke = unknown(entry.unknown);
            }
        }
        auto start = pending.size();
        for (auto const &child : owner->children) pending.push_back({&child, index});
        std::reverse(pending.begin() + start, pending.end());
    }
    return snapshot;
}

} // namespace Inkscape::Ink

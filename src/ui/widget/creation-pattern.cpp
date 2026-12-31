// SPDX-License-Identifier: GPL-2.0-or-later
#include "creation-pattern.h"

#include <cmath>
#include <string_view>
#include <utility>

#include "document.h"
#include "manipulation/copy-resource.h"
#include "object/sp-defs.h"
#include "object/sp-item.h"
#include "pattern-manager.h"
#include "pattern-manipulation.h"
#include "style.h"
#include "xml/document.h"
#include "xml/href-attribute-helper.h"
#include "xml/node.h"

namespace Inkscape::UI::Widget {
namespace {

bool owns(SPDocument *doc, SPPattern *root)
{
    if (!root || !doc || root->document != doc || root->rootPattern() != root || !root->hasChildren()) return false;
    auto id = root->getAttribute("id");
    return id && doc->getObjectById(id) == root;
}

// Stock resources can have clips and gradients with the same ids as objects
// in this drawing. Stage just this tile and its dependencies in an empty
// document. importDefs can then resolve collisions on the disposable copy.
// Never give it the live stock collection or the artist's original document.
SPPattern *copy_root(SPDocument *doc, SPPattern *source, PatternSettings const &settings)
{
    auto staging = SPDocument::createNewDocFromMem(std::string_view(
        "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink'/>"));
    if (!staging) return nullptr;
    SPPattern *copy = nullptr;
    if (source->document != doc) {
        copy = cast<SPPattern>(sp_copy_resource(source, staging.get()));
    } else {
        // A recoloured document tile may keep referring to the drawing's
        // own paints and clips. Only the tile itself needs a new identity.
        auto node = source->getRepr()->duplicate(staging->getReprDoc());
        staging->getDefs()->getRepr()->appendChild(node);
        GC::release(node);
        copy = cast<SPPattern>(staging->getObjectByRepr(node));
    }
    if (!copy) return nullptr;
    copy->setAttribute("inkscape:collect", "always");
    if (settings.color) sp_pattern_set_color(copy, *settings.color);
    if (!source->getAttribute("inkscape:label") || settings.label.raw() != sp_get_pattern_label(source)) {
        copy->setAttributeOrRemoveIfEmpty("inkscape:label", settings.label.raw());
    }
    // A stock label may contain spaces, unsuitable in a CSS paint URL.
    copy->setAttribute("id", doc->generate_unique_id("pattern"));
    doc->importDefs(staging.get());
    return cast<SPPattern>(doc->getObjectById(copy->getId()));
}

} // namespace

CreationPattern::CreationPattern(SPPattern *root, bool stock, PatternSettings settings)
    : _source(root)
    , _stock(stock)
    , _settings(std::move(settings))
{
    // Decide when the tile is picked. A later rename of the document
    // source does not mean the user requested a separate copy.
    if (!_stock && !_settings.color && _settings.label.raw() == sp_get_pattern_label(root)) _placed = root;
}

std::optional<CreationPattern> CreationPattern::capture(SPDocument *doc, PatternChoice const &choice)
{
    if (!doc || !choice.pattern || doc == choice.library) return {};
    auto owner = choice.library ? choice.library : doc;
    if (choice.pattern->document != owner) return {};
    auto root = choice.pattern->rootPattern();
    if (!owns(owner, root) || !(root->width() > 0 && root->height() > 0) ||
        !std::isfinite(root->width()) || !std::isfinite(root->height())) return {};
    auto const &s = choice.settings;
    if (!s.offset.isFinite() || !s.transform.translation().isFinite() ||
        !s.transform.xAxis().isFinite() || !s.transform.yAxis().isFinite() ||
        !std::isfinite(s.transform.det()) || s.transform.det() == 0) return {};
    for (auto axis : {Geom::X, Geom::Y}) {
        if (!std::isfinite(s.gap[axis]) || s.gap[axis] <= -100) return {};
    }
    auto settings = s;
    if (settings.color && root->style && root->style->fill.isColor() &&
        root->style->fill.getColor() == *settings.color) {
        settings.color.reset();
    }
    return CreationPattern(root, choice.library != nullptr, std::move(settings));
}

SPPattern *CreationPattern::current(SPDocument *doc) const
{
    if (_placed) return owns(doc, _placed.get()) ? _placed.get() : nullptr;
    if (!_source) return nullptr;
    return owns(_stock ? _source->document : doc, _source.get()) ? _source.get() : nullptr;
}

Cairo::RefPtr<Cairo::ImageSurface> CreationPattern::preview(SPPattern *root, int size, int scale) const
{
    // Until the first shape exists, show the requested colour on the
    // preview copy only. Later edits to the actual tile take precedence.
    auto color = !_placed && _settings.color ? &*_settings.color : nullptr;
    return PatternManager::get().get_image(root, size, size, scale, color);
}

void CreationPattern::apply(SPItem *item, bool fill)
{
    auto doc = item->document;
    auto root = current(doc);
    if (!root) return;
    if (!_placed) {
        root = copy_root(doc, root, _settings);
        if (!root) return;
        _placed = root;
    }

    // Always create a private placement. Changing the repeat spacing or
    // offset must never move a previous shape or the original pattern.
    auto defs = doc->getDefs()->getRepr();
    auto node = doc->getReprDoc()->createElement("svg:pattern");
    node->setAttribute("inkscape:collect", "always");
    setHrefAttribute(*node, std::string("#") + root->getId());
    defs->appendChild(node);
    GC::release(node);
    auto link = cast<SPPattern>(doc->getObjectByRepr(node));
    if (!link || link->rootPattern() != root) {
        defs->removeChild(node);
        return;
    }
    sp_pattern_set_transform(link, _settings.transform);
    sp_pattern_set_offset(link, _settings.offset);
    sp_pattern_set_uniform_scale(link, _settings.uniform);
    sp_pattern_set_gap(link, _settings.gap);
    sp_style_set_property_url(item, fill ? "fill" : "stroke", link, true);
}

} // namespace Inkscape::UI::Widget

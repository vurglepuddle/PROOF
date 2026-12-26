// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * Spot (named) inks, stored in the document as PROOF swatches.
 *
 * A spot ink is an ordinary solid Inkscape swatch (a single-stop
 * linearGradient with inkscape:swatch="solid") with three extra attributes:
 *
 *   proof:ink            exact ink name, e.g. "PANTONE 185 C" or "CutContour"
 *   proof:ink-alternate  full-strength alternate colour (CMYK, Lab, RGB...)
 *   proof:ink-tint       tint from 0 to 1; absent means 1
 *
 * The stop colour is the tinted alternate, so anything that does not know
 * about spot inks (stock Inkscape, browsers) still shows the right colour.
 * Objects reference the swatch with fill/stroke url(#id), so redefining the
 * ink updates every user. Each tint is its own self-contained swatch, so
 * copying objects between documents cannot orphan a tint.
 */
#ifndef SEEN_INKSCAPE_SPOT_INK_H
#define SEEN_INKSCAPE_SPOT_INK_H

#include <optional>
#include <string>

#include "colors/color.h"

class SPDocument;

namespace Inkscape::XML {
class Document;
class Node;
} // namespace Inkscape::XML

namespace Inkscape::SpotInk {

struct Ink
{
    std::string name;
    Colors::Color alternate; ///< Full-strength appearance, in the space the source used.
    double tint = 1.0;       ///< 0 = paper, 1 = full ink.
};

/// The colour a tint of this alternate shows on screen and in non-spot output.
/// CMYK scales the inks; Lab and RGB-like spaces blend towards paper white,
/// matching the PDF Separation convention of white at tint 0.
Colors::Color display_color(Colors::Color const &alternate, double tint);

/// Read the ink stored on an element, if it is in one: a PROOF spot swatch, a gradient stop or a
/// picture. A stop given another colour than its ink shows prints that colour: it is in no ink.
std::optional<Ink> read(XML::Node const *element);

/// Another tint of this plate is fine. A different full-strength colour is not.
bool conflicts(SPDocument *doc, Ink const &ink);

/// Whether a colour is the one the ink shows at its tint, opacity aside.
bool shows(Ink const &ink, Colors::Color const &color);

/// Whether a gradient stop still names an ink but has been given another colour.
bool recoloured(XML::Node const *stop);

/// Keep a stop's ink true to the colour it is being given: the ink's own (its opacity may have
/// changed), or another, which takes the stop out of the ink.
void follow_colour(XML::Node *stop, Colors::Color const &color);

/// Palette lookup can group close colours. Imported and explicitly chosen
/// strengths must also distinguish e.g. 99.9999% from full ink.
enum class TintMatch { Grouped, Precise };

/// Note the ink on a swatch, gradient stop or picture. Stops and pictures always keep their own strength.
void write(XML::Node *node, Ink const &ink, TintMatch match = TintMatch::Grouped);

/// Find a swatch in defs for this ink name, alternate and tint, or create one.
/// Returns the swatch element's id.
std::string ensure(XML::Document *xml_doc, XML::Node *defs, SPDocument *doc, Ink const &ink,
                   TintMatch match = TintMatch::Grouped);
std::string ensure(SPDocument *doc, Ink const &ink, TintMatch match = TintMatch::Grouped);

/// Lower-case, hyphenated id stem for an ink name ("PANTONE 185 C" -> "pantone-185-c").
std::string id_stem(std::string const &name);

/// Swatch label for an ink at a tint: "PANTONE 185 C", "PANTONE 185 C 30%" or "PANTONE 185 C 62.5%",
/// with up to four decimals. PDF's registration ink "All" shows as Illustrator's "[Registration]".
std::string label_for(std::string const &name, double tint);

/// The ink name in a new label for this swatch, without the tint that ends the label. It is empty
/// if the label has nothing else.
std::string name_from_label(XML::Node const *swatch, std::string const &label);

/// The full-strength alternate that shows `shown` at `tint` (inverse of display_color),
/// clamped to the colour space. Used when a tint swatch's colour is edited.
Colors::Color alternate_for(Colors::Color const &shown, double tint);

// Editing an ink. An ink is everything with the same name and definition: its full-strength swatch
// and its tint swatches, stops of gradients, and pictures. Each returns the number of elements
// changed; callers record undo.

/// Give the ink a new definition; everything in it recomputes its shown colour for its tint.
int redefine(SPDocument *doc, Ink const &ink, Colors::Color const &new_alternate);

/// Rename the ink wherever it is used; tint swatches keep their "NN%" label suffix, also one that
/// was rounded to a whole percentage.
int rename(SPDocument *doc, Ink const &ink, std::string const &new_name);

/// Release every member of the ink into process colour. Returns zero without changing the
/// document if a picture cannot be converted from its original samples.
int make_process(SPDocument *doc, Ink const &ink);

/// Turn a solid swatch into a full-strength spot ink named `name`, defined by its current colour.
bool make_spot(SPDocument *doc, XML::Node *swatch, std::string const &name);

/// Clear only this node's ink attributes, e.g. when editing a single gradient stop.
void make_process(XML::Node *node);

} // namespace Inkscape::SpotInk

#endif // SEEN_INKSCAPE_SPOT_INK_H

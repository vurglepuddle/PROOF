# PROOF type controls

## Font size units

In the text toolbar or the font panel, type a size in the selected unit
or enter a length such as `2 mm`. Calculations can mix units. For example,
`1/8 in + 3 pt` sets the type to 12 points. You can also use `12 / 2`,
`12:2` or `2^3` in the selected unit.

An unfinished calculation, incompatible unit or size outside the allowed
range leaves the previous font size and line spacing intact. The entry
shows a warning with the current limits. Correct it or press Escape.

Switching between points, millimetres and other length units changes
the numbers in the size controls without applying an edit to selected
text. If you then type a different size, the toolbar compares sizes in
the same unit when scaling absolute line spacing.

## Line height and spacing

For line height, use the unit selected in the toolbar. For example,
`3 lines / 2` with **lines** selected and `100% + 50` with **%**
selected both give one and a half lines. A relative value stays
relative to the text. With points selected, `1/4 in + 3` gives 21 pt.

Letter and word spacing use pixels for bare numbers. A negative
length brings letters or words closer together. For example, `-3 pt / 2`
tightens the spacing by 2 px. A length in millimetres or points
converts to pixels before it reaches the text.

## Character shifts and rotation

Select characters with the Text tool to move or rotate them. Horizontal
and vertical kerning use the text object's own pixels, from -1000 to
1000. For example, `-3 pt / 2` gives -2 px. On text stretched to twice
its width, that horizontal shift appears twice as wide on the page.
The next character after the selection keeps its position.

Character rotation accepts -180° to 180°. A bare number uses degrees.
You can also enter `90° / 2`, `45deg`, `0.125 turn`, `50 grad` or a
value in radians such as `1.5 rad`. The first selected character takes
the requested angle. The others turn by the same amount, preserving
differences in rotation. An incomplete calculation, incompatible unit
or result outside the field's range leaves the text unchanged and
shows a warning in the status bar.

## Stretching letters with a stroke

Stretch the letters and the stroke stays even around them. This also works
if you add the stroke after stretching. With **Scale stroke width** off,
a 10 mm stroke stays 10 mm. With it on, making the text four times as wide
and leaving its height alone makes the stroke 20 mm all the way round.
Moving or turning type leaves the pen alone.

Keep an Inkscape SVG for editing. It stores the stretch and the instruction
`proof:even-stroke="true"` on the text. You can still change the words,
font and size. Plain SVG turns the stroked text into paths on the copy.

In a modern Illustrator copy, letters stretched along their own axes stay
editable. You can turn or mirror them afterwards. Illustrator shows the
height in the type size and the relative width in **Horizontal Scale**.
For example, 60 pt letters stretched to three times their height become
180 pt at 33⅓% horizontal scale. A 4 pt stroke still reads 4 pt with
**Scale stroke width** off.

If you turn the letters first and then stretch them across the page, you
can introduce a skew. Illustrator would skew the stroke as well. PROOF
warns you and saves the affected letters as paths with an editable stroke
in the Illustrator copy. The original text stays live. To keep the words
editable there too, stretch first and then turn. If PROOF cannot keep the
appearance it stops the save and tells you why.

For stretched area type PROOF checks the letters against the saved frame.
Stretched type on a path needs a single straight horizontal segment in
the text's own coordinates. On a curve Illustrator stretches each letter
along a different direction. Use **Object to Path** on a copy for shapes,
or keep the Inkscape SVG and send a PDF.

In PDF, PROOF keeps the fill as text and strokes the letter shapes with
the same pen as on the page. You can select the words if they have a fill.
**Letters with only a stroke have no searchable text in the PDF.** PROOF
does not add an invisible copy. If you choose LaTeX, these stroked letters
stay in the graphic as paths.

Area imports retain paragraph margins as `proof:paragraph-indents`: first-line,
start and end lengths in the text's local coordinates. Positioned lines already
include these margins; native AI output uses them when Illustrator flows the
story back into its frame. There is no paragraph-indent editing UI in this
change. Native roundtrips/scaling and Illustrator 29.2.1 controls cover fractional
and hanging margins, centred/right trailing spaces, wraps and forced breaks.

Automatic area-wrap hyphens use generated spans (`proof:automatic-hyphen`):
they draw in SVG/PDF and are excluded from the native editable story. Native
saves preserve their insertion cache and explicit empty leading/trailing lines.
When a whole text object is hidden with `display:none`, the Illustrator writer
lays it out in a temporary document and keeps the hidden state and contents.
It stops if a span inside the story uses `display:none`, if any letters are
hidden by `visibility`, or if only part of the story has its own opacity.
Save an editable SVG in those cases. A child marked `visibility:visible`
can restore visibility inside a hidden parent.

## Hidden letters and overflowing frames

Letters with `visibility:hidden` or zero opacity still take up space.
Letters inside `display:none` take up none. In a clipping path an
invisible letter leaves no cutout, while a transparent letter still
contributes its outline.

For solid lettering, applying opacity to a span fades the letters,
their strokes and their decorations together. A second span inside
the first fades within that group. The same grouping is used when
converting the text to paths. For other paints and effects see
[Export PDF](PROOF-export-pdf.md) and check Print Preflight before
sending the file to print.

When PROOF adds positioned lines for older SVG readers it marks any
overflow it has hidden. Enlarging the frame in PROOF can bring back
those lines without revealing letters the author hid. An older file
can have a hidden line with no marker. PROOF preserves that visibility
until you change it.

For a story with a span excluded from layout or nested visibility or
opacity that could be lost in conversion, SVG export keeps the original
flowing text. An older reader without SVG 2 text layout may wrap this
story differently. Use PDF to share the printed layout.

## Frames in older SVG drawings

Flowed text in a `flowRoot` can use a clone of a shape as its frame
or to exclude an area. PROOF applies the source shape's transform
and the clone's position and transform together. Resizing the source
can change the line breaks. This covers a single reference to a
shape or text. Nested references and editable Illustrator export
have their existing limits.

## Fonts and character settings

Fonts that aren't installed, and Illustrator's four Character options: all
caps, small caps, superscript and subscript. First slice: 2026-10-11.

Reading these from `.ai` files is described in
[PROOF-ai-native-records.md](PROOF-ai-native-records.md); native saving writes
point type with them since 2026-10-23
([AI interchange](PROOF-ai-interchange.md#point-type-written-2026-10-23)), and
area type, an import's or type flowed into a shape, since the same day
([area type](PROOF-ai-interchange.md#area-type-written-2026-10-23)). This
document is about the editor.

## What works now

**Letter spacing in PDF.** The laid-out glyph advances already include
tracking. The writer now uses those advances once, including for text
clips and for the fill of an outlined run. `pdf-type-spacing-smoke.py`
compares positive, negative and mixed spacing against the drawing.

**Selectable translucent strokes in PDF.** Ordinary horizontal, left-to-right
type drawn with a plain translucent stroke and no fill stays selectable.
PROOF paints the run opaquely in its own group, then applies opacity to
the group once. Letters in the same run can overlap without darkening.
Separate runs can still show through each other. A filled letter already
has one text record. Its outline adds no second copy to extracted text.
Dashed, stretched, even and gradient strokes and fonts that cannot be
embedded keep the previous outline route. `pdf-type-stroke-smoke.py`
checks extraction, clipping, overlap, process plates and those fallbacks.

**Document Properties > Type.** Set the size and vertical offset for
superscripts and subscripts and the size of small capitals. All five
values are percentages of the original font size. You can enter a
percentage such as `58.3` or `58.3%`, or calculate one with `50% + 8.3`
or `100 / 3`. Press **Enter** to see a result rounded to two decimal
places. Sizes range from 0.01% to 400%. Offsets can also be zero.

**Apply** checks all five entries before updating matching text throughout
the document in one undo step. An invalid entry stays selected for
correction and leaves the document unchanged. Editing one percentage
preserves the full precision of the other imported settings.
**Use Defaults** replaces pending edits with the usual values for review.
Switching documents discards unapplied edits.

**Underline and strikethrough.** The type toolbar has an underlined U
and a struck S. A small minus beside either letter marks a mixed
selection. Click to apply the line throughout the selection. Clicking
again removes just that line. With no selected object the buttons set
the default for new type. Each change to selected type is one undo step.

Solid lines also follow regular open text paths, including smoothly
joined lines and cubics and parts of circular and elliptical arcs. The
visible run determines the ends. This works on screen, after conversion
to outlines, and in PDF and PostScript. `path-decoration-smoke.py` checks
these routes including reversed paths, cropped letters and spaces.
On open paths the visible curve must progress along one common axis.
On a circle, ellipse or smooth convex cubic loop, a line can cross the
seam in either direction. The path must turn once and leave enough room
for both edges of the line. Each decorated span must be shorter than a
full turn.

One numeric baseline shift can raise or lower a whole run on a
smooth path. Both edges of the line follow the letters. On an open
path of up to 32 straight segments, an unshifted solid line can cross
several bends. Each turn must be at most 90°. The occupied parts must
progress in one direction with enough room for the edges to meet at
each corner. Extra bends outside the lettering do not interrupt the line.
You can change the colour of the letters at successive corners and keep
a single inherited, opaque line continuous. The lettering must be plain
and upright with matching metrics across all the changes. Separately
styled lines keep their own ends. On the outside of a bend they can leave a gap while
both sides print. To keep a line continuous, set the decoration once
on the parent and change only the colour of the letters on each side.
Inspect offsets and hidden letters at the join.

Disconnected paths, tighter bends, automatic spacing and individual
character offsets or rotations remain outside these cases. [Print
Preflight](PROOF-preflight.md) and PDF export warn for missing solid
lines on visible type. Native Illustrator export refuses decorated
path type with an explanation.

- **Missing Fonts.** When a document opens with text whose font isn't
  installed, a window lists those fonts, each with the number of text objects
  that use it. Text > Missing Fonts… shows the same window at any time. On
  closing it can select the text still set in another font. The one that comes
  with a document can be told not to come again (Preferences > Text brings it
  back).
- **Replace.** Pick a missing font in the list, choose a family and a style
  under it, and press Replace. Every text and span that used the missing font
  is set in the chosen one, across the document, as one step that Undo takes
  back. The list then shows what is still missing.
- **A font that gets installed comes back by itself** the next time the
  document opens (since 2026-10-10).
- **Pink highlight.** Text that is set in another font because its own isn't
  installed has Illustrator's pink behind it on the canvas, line by line. It
  goes when the font is replaced, installed, or chosen by hand. It is drawn
  over the canvas only, so exports, prints and saved files never have it.
  Preferences > Text switches it off. What stands in for a linked picture that
  can't be found has the same highlight
  ([PROOF-links.md](PROOF-links.md)).
- **A missing character.** A letter or symbol can turn pink on its own
  when its font cannot draw it. Type a replacement or choose a font that
  covers it to clear the mark. Undo restores it. The view checks the
  current layout, even in a document that came from SVG. The original
  `proof:glyphs-missing` import note stays as a record of the import.
  PROOF checks missing glyphs and unexpected fallback from one named,
  installed font. It leaves deliberate fallback lists and generic families
  alone when they supply a working glyph. It skips invisible characters
  and avoids marking part of a combined character or ligature.
- **Four Character buttons in the text toolbar:** All Caps, Small Caps,
  Superscript, Subscript. Each shows whether the selected text is that. All
  caps and small caps are one or neither, as are superscript and subscript.
  At a blinking caret these buttons change the next letters you type.
  Existing letters stay as they were. Move the caret to pick up the style
  at its new position. Select a range to style it, or press Ctrl+A while
  editing a story to style all its letters. One Undo restores the range.
- **Keyboard.** In the Illustrator keymap use Ctrl+Shift+= for Superscript
  and Ctrl+Alt+Shift+= for Subscript. The keypad plus also works with those
  modifiers. Assign All Caps and Small Caps in Preferences > Interface >
  Keyboard if you want keys for them. The Windows Illustrator defaults
  supply no keys for those two actions. All four follow the active text
  tool. Plain plus and equals remain text, and Ctrl+= still zooms.
- **The text keeps what was typed and its size.** All caps and small caps
  don't change the characters, and superscript and subscript don't change the
  font size: the size field goes on showing the type's own size, as in
  Illustrator.
- **Superscript, subscript and small caps follow the document's settings**
  (Illustrator's Document Setup > Type): how much smaller, and how far off the
  baseline. A document from Illustrator brings its own.
- **A line that ends with a typed line feed is aligned like any other** in type
  flowed into a shape (since 2026-10-23). The layout measured the line feed
  with the font's width for it and drew it with none, so a centred line before
  one sat half that width to the left (3.2 pt at 14 pt Arial), where
  Illustrator centres it.
- **Justified area type from Illustrator** (since 2026-10-24): each line Illustrator
  stretched reaches across the frame, its word spaces widened alike as Illustrator
  widens them, and it is saved back justified
  ([records](PROOF-ai-native-records.md#justified-area-type-2026-10-24)).
- **Type prints where the layout sets it** (since 2026-10-24). PDF output cut each
  glyph's width and place to whole thousandths of an em, so a long line ended a
  fraction of a point short.

Not yet:

- **Justifying type in the editor.** Inkscape's own justification of type in a
  shape isn't Illustrator's and isn't saved natively, and an imported justified
  line keeps its spacing when edited.
- **Other software.** A browser draws `font-variant-position` at full size
  unless the font has superiors of its own, so superscripts and subscripts
  saved as plain SVG look different there. PDF and PNG output come from the
  layout and are right.

## How it is stored

All of it is ordinary style, so it survives editing, copying and pasting:

| Option | Style | Drawn by |
|---|---|---|
| All caps | `text-transform:uppercase` | the layout, one character for one |
| Small caps | `font-variant-caps:small-caps` | the font's own small capitals; else its capitals, smaller |
| Superscript | `font-variant-position:super` | the font's ordinary characters, smaller and raised |
| Subscript | `font-variant-position:sub` | the same, lowered |

Stock Inkscape asks the font for its superior and inferior figures
(`sups`, `subs`) for `font-variant-position`, and draws nothing different when
the font has none. PROOF always makes them from the ordinary characters, which
is what Illustrator's buttons do. A font's own superiors are still available as
`font-feature-settings:'sups'`.

Inkscape's earlier superscript button wrote `baseline-shift:super` and
`font-size:65%`. Text like that still draws as before, and the buttons show it
as down. Pressing a button puts such text back on its line at its size first.
A baseline shift given as a length is the type's own and is left alone: it adds
to the superscript's.

The sizes are on the document's root element. What is Illustrator's own isn't
written:

```xml
<svg proof:superscript="0.5 0.4" proof:subscript="0.6 0.2" proof:small-caps="0.65">
```

| Attribute | Values | When absent |
|---|---|---|
| `proof:superscript` | size, distance above the baseline | 0.583, 0.333 |
| `proof:subscript` | size, distance below the baseline | 0.583, 0.333 |
| `proof:small-caps` | size | 0.7 |

Each is a share of the type's size. Changing an attribute lays the document's
text out again.

`unicode-bidi:bidi-override` (and `isolate-override`) is known to the text
layout since 2026-10-11: every character of the element is then set the way
its `direction` says, whatever way its script reads. Hebrew that Illustrator
set from the left as typed comes in with it, and shows as it does there. The
property isn't inherited; it holds for what an element contains, down to one
inside that says otherwise. The other values are read and change nothing.

To set an imported Hebrew story in reading order, put the caret in it or
select the whole story and use **Right to left text**. The button announces
“restore Hebrew reading order” when this applies. It clears the forced
order, sets the Middle Eastern composer for native saves and exchanges
relative start and end anchors so the text stays in place. The letters stay
in their original sequence. Undo restores all the changes in one step.

This applies only to horizontal Hebrew text marked as Latin composer with
a forced left-to-right order. A partial range, mixed scripts, a nested
direction override or several selected objects use the ordinary control.
Opening a document never changes the order by itself.

Text whose font isn't installed carries the font's PostScript name in
`proof:font-missing` on the text or span whose style sets the font, and its
style names no `-inkscape-font-specification`. Choosing a font, with Replace or
with the font controls, writes one; from then on the text is simply in that
font.

## Where the code is

| Part | File |
|---|---|
| The document's settings | `src/type-settings.h` |
| Layout: sizes and shifts | `src/libnrtype/Layout-TNG-Input.cpp` (`appendText`), `Layout-TNG-Compute.cpp` |
| Missing fonts: find, restore, replace, which characters | `src/extension/internal/ai/ai-native-fonts.h` |
| The Missing Fonts window | `src/ui/dialog/font-substitution.cpp` |
| The highlight | `src/display/control/font-highlight.h` |
| The buttons | `src/ui/toolbar/text-toolbar.cpp` (`caps_changed`, `script_changed`) |
| Character actions | `src/actions/actions-edit-window.cpp`, `src/ui/tools/text-tool.cpp`, `share/keys/adobe-illustrator-cc2024.xml` |
| What the buttons read | `src/desktop-style.cpp` (`objects_query_fontvariants`) |

## Checks

A live check in the workspace repository, `tools\type-controls-check.py`, 25
checks on `tests\type-controls.svg` with the real mouse and keyboard: the
window at opening and from the menu, the highlight on stand-in type and on no
other, Replace with its highlight and its saved style, Undo, and each of the
four buttons with what it writes, how the text then measures on the canvas,
and whether the button shows down.

In `test_type-selection-cues`, `CharacterShortcutsRespectTheActiveKeymap`
checks the two shipped maps. `CharacterActionsAtCaretAndAcrossMixedRuns`
activates each action at the caret and on a backwards selection, checks
Undo against the saved XML and verifies ordinary punctuation.

Unit tests, in `test_ai-native-import`:

- `SuperscriptAndSubscriptAreMadeByTheLayout`: sizes and places against type
  set at plain sizes and shifts, the document's settings, and a change of them.
- `SmallCapitalsAreMadeOfCapitalsForAFontWithoutThem`: the document's size, and
  small caps above the line.
- `AFontThatIsNotInstalledIsReplacedAcrossTheDocument`: Replace, and which
  characters a font stands in for.
- `TheHighlightLiesOnTheTypeAFontStandsInFor`: where the highlight goes.
- `TheCharacterButtonsReadWhatTheTextIs`: what the buttons show for text that
  agrees and text that differs.

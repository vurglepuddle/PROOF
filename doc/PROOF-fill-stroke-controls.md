# Fill and stroke controls in the tools sidebar

The tools sidebar contains two overlapping squares: a solid fill target
and a hollow stroke target. A red diagonal marks None. The active target appears
in front; click either exposed square to activate it, or double-click to open
the existing native paint editor. Mixed paints have an indicator rather than
an averaged colour. Gradients retain their paint when the editor is opened.

The mixed-paint indicator compares mesh patch arrays, including
placements that reference the same mesh. Text spans count their
inherited gradients in both fill and stroke. Reversing the order of
the selected objects leaves the result unchanged.

The shared Fill and Stroke pickers follow the window and panel that
opened them. Two drawings may reuse the same SVG swatch ID. Loading
the other drawing's Properties panel in the background leaves the
open picker on its own swatch. Changing the target cancels pending
popup edits and releases the previous gradient handles. An edit to a
swatch belongs to its own document's Undo history. Stock patterns and
arrowhead markers are imported directly into the drawing that owns the
picker. The active window can be showing a different drawing.

The eyedropper closes the popup so you can click the canvas. The sampled
colour applies once, with one Undo. Switching the popup to another object
or drawing cancels the pending sample.

Each square is 20 px, about as large as a tool's icon, and the stroke's lies
10 px down and right of the fill's: 30 px for the pair. Illustrator's are 18,
10 and 28 beside tools of that size. (They were 32, 14 and 46 until 2026-10-11.)

The picker sits immediately below the last visible tool, as requested, with
unused sidebar space below it. The tool scroller propagates its natural height
and does not expand; shorter windows retain scrolling for the tools. At the
tested 1080-pixel desktop, the fill target centre moved from y989 to y625.

## Commands and paint application

The small buttons above and below the tiles work on the active paint.
With the Illustrator keymap, focus the canvas and use these shortcuts.

| Key | What it does |
| --- | --- |
| `X` | Switch between Fill and Stroke |
| `Shift+X` | Swap the two paints |
| `D` | Apply white fill and black stroke |
| `,` | Color restores the last solid paint for this target |
| `.` | Fit the last gradient to the selection or use it on new shapes |
| `/` | None clears the active paint |

For example, select a shape with a gradient fill, then a plain rectangle.
With Fill in front, press period to apply the gradient to the rectangle.
Press comma to restore its solid colour. The outline and separate opacity
settings stay in place. Each change takes one Undo.

These shortcuts are disabled while the Text tool is active or an entry
has focus. The shifted `<` and `>` commands still resize. Existing custom
keymaps keep their bindings until updated.

### What the controls remember

The two targets keep separate histories for this document and view.
Mixed selections and None leave the saved paints in place. Changing only
a drawing default stroke leaves the fill history alone. A solid swatch
keeps its identity. Deleting the swatch and reusing its name or ID
cannot redirect Color to a different ink.

A gradient keeps the stop sequence, opacities, midpoints, spread and
named tints. Each selected object gets its own placement even when the
original gradient disappeared after its last use was removed. A swatch
needs a selection. Color can also set a plain drawing default.
Changing documents clears the histories. The two commands leave selected
letters, selected gradient or mesh stops, locked objects and mesh paint
alone. Use the paint editor for those edits.

The `StrokeStyleTest.PaintControls*` cases in `test_stroke-style`
exercise these commands with synthetic documents and no desktop input.
The live sidebar check separately covers clicking the buttons and using the
current Illustrator keymap.

### Defaults and swap

In a CMYK document, D uses zero-ink white and K-only black. Default stroke width
is 1 pt, whatever the document's unit, and default paint opacity is 100%.
Shift+X belongs to this swap alone: with nothing selected it swaps the drawing
defaults, which the older `app.swap-fill-and-stroke` (still an action, without
a key) does not.

Selected objects, group children and text use the same application functions
as Fill and Stroke. Numeric colour edits preserve the other paint, geometry
and stroke width. A popup editing session has its own Undo tag. Native CMYK/ICC
colours retain their colour space and channels when loaded into the editor;
opening, closing or reopening it does not repaint the selection.

In the status bar, **Last Set Color** on the stroke restores the stroke
colour and leaves the fill alone. The fill menu restores the fill.
Both keep the stroke width and the separate opacity settings. One Undo
restores the previous paint.

With no selection, solid and None choices update the creation tools' current
style caches. Newly drawn shapes use that paint without changing existing
artwork. Tools configured to use a fixed style retain their existing preference.

### A gradient for new shapes

Select a shape with a gradient, deselect it, put Fill in front and press
period. Draw a rectangle and then an ellipse. They share the new gradient's
colours and each has handles fitted to its own size. Stars and spirals work
the same way. Use X to set the outline separately. Slash clears that target,
Shift+X exchanges the paints and D resets both.

You can also double-click a tile with nothing selected and pick a gradient
from the document. This links the new shapes to those stops. Choosing Gradient
without picking a source starts with two stops in the current colour. Edit
either stop after drawing. Choosing a paint writes nothing to the artwork.
Undo removes a new shape and its placement together. The saved shapes keep
their paints on reopening. The drawing defaults last only in this view of
this document. Text and fixed-style tools keep their usual settings.

### Drawing with the Pen or Pencil

Plain new Pen and Pencil paths also use the drawing paints. Adding a
subpath or extending a selected path keeps its original paint. Horizontal
and vertical lines can take a gradient outline without acquiring a fill.
Brush shapes, pressure and live path effects keep their usual paint handling.

### A mesh for new shapes

Double-click the fill or stroke tile with nothing selected and choose **Mesh**.
The grid in the tile means each new shape gets a fresh mesh. Pick an existing
mesh instead to see its colours in the tile and start each shape with a fitted
copy. The new meshes are independent. Moving a corner or changing a colour
on one leaves the other shapes and the original mesh alone. Deleting the
source cancels that choice, even if a replacement has the same name.

### A pattern for new shapes

Double-click a tile with nothing selected. Choose **Pattern**, then choose a
tile from the document or the library. Set its scale, spacing and offset.
The pattern enters the drawing when you finish the first shape. The next
shape shares its tile with a separate placement. Moving or scaling one
placement leaves the other alone.

An unchanged document pattern keeps its original artwork. Giving the tile
a new colour or name before drawing makes a separate pattern for the new
shapes, so existing work keeps its previous appearance. Stock patterns with
clips or gradients keep their own resources. Hatches still need a selection.

## Transform in Properties

Enter a length in X, Y, Width or Height. A bare number uses the displayed
unit. For instance, entering `1/2 in + 3pt` in Width gives 39 points.
Positions can also be negative, as in `-1/8 in`. The reference point and
aspect ratio lock keep their usual meaning.

Rotation accepts degrees, radians, gradians and turns. Try `90° / 2` for
45 degrees or `0.25 turn` for a quarter turn. Incomplete calculations
such as `6*`, units of the wrong kind and values outside the control's
range leave the artwork and its undo history alone.

## Opacity in Properties

Type a percentage or a calculation in the compact fill, stroke or object
opacity field. For example, `50% / 2` and `100:4` both set 25% opacity.
The field accepts values from 0 to 100. A deliberate zero makes that
paint or object transparent. Unfinished calculations such as `6*`, lengths
and values outside the range leave the artwork and Undo history alone.
Leaving a field untouched keeps its full precision even when the display
shows a whole percentage.

With several objects selected, the **Opacity (%)** field in Properties
shows **Mixed** if the values differ. Enter `50`, `50%` or `100 / 2`
to give every selected object 50% opacity in one edit. A group's
children keep their own opacity. Leaving the field blank preserves
the mix. Pressing Enter on the original number keeps its full precision.

## Stroke width units

Choose a unit next to **Width** to read the same stroke in points,
millimetres or another length. Changing this display leaves the document,
dash pattern, non-scaling strokes and Undo history alone. A selection of
different widths temporarily shows **%**. Going back to an ordinary stroke
restores your chosen unit. The compact paint controls also keep the
chosen length unit across a visit to a hairline stroke.

In **Stroke Style** and the compact paint controls, type a width or a
calculation such as `1/8 in + 3 pt`. Bare numbers use the selected unit.
Ratios such as `6:2` and powers such as `2^3` still work. In **%** mode,
`100% / 2` halves each ordinary stroke. A length of `0` deliberately sets
the width to zero. An unfinished calculation such as `6*` or `6/` leaves
the artwork, dash pattern and Undo history alone.

The compact controls and the status bar follow the Stroke preference,
or the document ruler when no unit is set. A unit you choose locally
stays in that control for the drawing, including when the panel is
temporarily hidden. Replacing the drawing in the same tab picks up the
new drawing's units. Toggling guides leaves a width you are typing alone.

The status bar clears the old width on deselection and shows **Hairline**
for a hairline stroke. Scrolling or finishing an old drag there cannot
apply the previous object's width. You can still click for the controls
or use the preset menu.

**Hairline** changes the stroke itself. Leaving that mode for a length
unit removes the hairline setting and can be undone.

## Stroke width on tiled clones

**Create Tiled Clones** follows **Scale stroke width** when it
stretches ordinary tiles. With scaling off, a six-pixel stroke stays
six pixels wide. With scaling on, stretching four times horizontally
and leaving the height alone gives an even twelve-pixel stroke.
The tiles still follow the original, and **Remove** can identify them.

Flattening a tile to a line, putting the array in a group used by
another clone, or applying a mask or paint server directly to a tile
keeps the earlier transform behaviour. Check pen widths in these cases.

## Dash lengths when editing the width of a clone

With **Scale dashes with stroke** off, a clone can change width
while retaining the dash lengths and offset when the original shape
inherits its stroke width from the clone, or the clone supplies the
whole pattern and its offset. Both numerical and percentage changes
can use this setting. The source shape and sibling clones keep their
styles.

Check the pattern after changing the width if the original sets both
the width and the dashes explicitly. The clone's pen can still scale
the whole pattern. Groups, nested instances, protected styles and
non-scaling strokes also keep their earlier behaviour.

If a width change scales a clone's dashes while the setting is off,
look for a message in the status bar. Use **Undo** to get the old
spacing back. During a drag of the status bar width, the message waits
for you to release the button. The check looks at the strokes in the
clone, including groups. It does not test coverage through a clip or
a mask.

For fixed patterns supplied by a simple clone, the Stroke panel and
compact controls include the pen scale in the displayed lengths.
A negative dash offset stays negative. Editing the pattern again
keeps the clone's compensation separate from the default style used
for new shapes. As on ordinary shapes, the fields use local units.

## A text shows its characters' paint (2026-10-26)

A `<text>` element can say fill and stroke none while its spans hold the paint:
the Text tool paints the selected characters' spans (Default fill and stroke
with characters selected, for one), and imported type keeps its paint on spans.
The panels read the text element alone, so the owner saw none/none on text that
was visibly white and black. Now a selected text stands for the spans holding
its visible characters (white space alone left out), as Illustrator's panels
show a type object's character fill and stroke. This holds for the fill,
stroke, stroke width, join, cap, miter and paint order queries: these controls,
the Fill and Stroke dialog (its colour from the first character's span, or from
the Text tool's first selected character), the stroke style's dashes, the
status bar and the Swatches. Spans of different paints read as mixed. Applying
paint with the Selection tool already reached the spans.
`sp_desktop_paint_sources` in `desktop-style.cpp`; tested in
`object-style-test` (`TextPaintSources`).

## Every commit redraws: no counter as the modified tag (2026-10-27)

The popover passed a counter (one more each time it opened) where `selection-paint`
hands the document a modified tag. That parameter takes `SP_OBJECT_USER_MODIFIED_TAG_n`
bits or 0. A count of 1, 2 or 3 carries modified-state bits: the root refused the
notification (GLib: "assertion '!(flags & ~SP_OBJECT_MODIFIED_CASCADE)' failed",
then 32 update passes), and whatever waits for it waited for the next change made
elsewhere. A mesh point's colour reached its stop, but the canvas kept the old
patches. The owner: "it DOES set colors. You need to do about 3 other things to the
mesh for colors to propagate"; another point broke it again (the next popover's
count). The legacy panels only seemed to work because their dash controls wrote the
object's `stroke-dasharray` as they refreshed, which carried the pending
notification through (a fault of its own, in the todo). The popover passes 0 now (it
never read its tag back), the parameter is called `modified_tag`, and
`SPDocument::_emitModified` drops bits that aren't user tags, with a warning, so a
wrong tag can't stall the document again. Tested in `sp-gradient-test`
(`EveryPointColourSetReachesWhatTheCanvasDraws`, which failed for tags 1, 2 and 3
before).

## Showing a selection writes nothing (2026-10-27)

While the owner picked mesh point colours, the docked Stroke style tab and the
sidebar's paint attributes wrote `stroke-dasharray` to the object, each with an
undo step nobody made (a gdb watch of their session). Two causes: a numeric entry
committed its own rounded display text when it lost focus, and the dash selector
announced the values it was given as if the user had edited them. A spin entry
now commits only text that differs from what it showed, and the dash selector
blocks its own updates. Found with them: the sidebar's stroke options connected
another paint-order handler on every refresh (one click, several writes) and
passed on miter changes made while refreshing; the docked paint order used the
desktop it was built with. `test_stroke-style` (ten widget cases, run with
`INKSCAPE_TEST_GUI=1`) checks that refreshing changes neither the document nor
the undo history and that real edits still apply.

## Implementation and lifetime

`FillStrokeControls` renders the previews and binds to selection/document changes.
`selection-paint` shares the dialog's native paint operations. The controls reuse
`PaintPopoverManager` rather than constructing a second set of colour resources.
Context guards invalidate pending commits when the selection, document or
desktop changes. Reordering a target keeps its parent so a double-click on an
inactive target is not cancelled.

The window owns its paint actions. Toolbar destruction must disconnect child
callbacks and disable retained actions without accessing the parent action map:
GTK disposes that map before destroying the toolbar. Shared paint popup
registrations detach callbacks and desktop/document bindings on teardown.

The user's crash when closing without saving was reproduced during this round.
Executable offsets e93b22/e93e4e resolved to ToolToolbar's destructor removing
actions through the disposed parent. Explicit activation-connection ownership
and popup unregister cleanup cover this teardown path. Ordinary WM_CLOSE,
unsaved discard and open-editor close now finish with exit code zero.

## Validation, 2026-10-11

The installed Windows 11 build passes the real mouse/keyboard checks:

- `paint-controls-check.py`: 22/22, including fill/stroke cyan-only edits,
  exact CMYK channel retention, None, swap, defaults, Undo, read-only gradient
  and mixed-paint opening, and three minimize/restore cycles without stale paint.
- `paint-selection-check.py`: 13/13, applying colours to mixed objects, a group
  and text, retaining geometry/font/content, one Undo, and numeric creation defaults.
- `paint-layout-check.py`: 7/7 at Windows 100% scale, maximized and 1100 by 760.
- Normal close, unsaved discard and open fill/stroke popup close: 8/8 across
  the four dedicated close runs. The stroke/discard case is repeated after
  changing the sidebar position.
- The existing GUI colour suite passes 20/20 with its six GUI cases enabled
  (one pre-existing disabled test). The existing UI-fixes check passes its
  Pattern/Flat application and stale-popup assertions.

Evidence stays local under `../../artifacts/paint-controls/run-003919`,
`../../artifacts/paint-selection/run-005625`,
`../../artifacts/paint-layout/run-004938` and `../../artifacts/window-close/`.
Higher Windows display scaling remains unqualified: requesting GDK_SCALE=2
did not change the native Win32 UI scale on this machine. Dedicated cross-document
switching, spot/pattern/gradient editing through the new sidebar, and stroke
editing on mixed text/groups need broader acceptance runs.

Reference: [Adobe fill/stroke controls](https://helpx.adobe.com/illustrator/desktop/paint-and-fill/learn-painting-basics/fill-and-stroke-controls.html).

## A compact pass: the commands round the tiles (2026-10-20)

The owner: "The bottom part of it extends the menu, cause it's 3 buttons in a
row." The row of three 16 px buttons under the tiles needed 54 px with its
margins, wider than the 42 px tools column, so it widened it. The commands now
sit round the tiles, drawn with Cairo like them, after Illustrator
(`Illustrator_reference/size_reference.png`) and, for the swap, another
application the owner chose (`Illustrator_reference/color_flip.png`):

- **Over the tiles**, 12 px: the default paints at the left (a white square in
  front of a black ring, as the tiles show fill and stroke) and swap at the
  right, two curved arrows chasing each other.
- **Under the tiles**, Illustrator's three 8 px squares, 2 px apart:
  **Color** (white), **Gradient** (a white-to-black ramp) and **None** (white
  crossed out in red). None does what `/` does. Color and Gradient were
  placeholders in this October build. They now recall paints as described
  under [Commands and paint application](#commands-and-paint-application).

The whole control is 30 px wide, the tile pair's width, and 58 px high; the
tiles are unchanged. Tooltips, accessible names and the actions (D, Shift+X,
/, X) are as before.

Checked on the installed build at 1920 x 1080, 100%: the tools column stays
42 px wide, the control lies within x 6 to 34. The paint live checks pass:
layout 7/7, defaults 7/7, selection 13/13 and controls 27/27; the controls check
now also clicks None, swap and the default paints and compares each with its
key. At the time, clicking Color and Gradient left the object unchanged.

**Square tiles** (2026-10-20, the same day). The tiles had 3 px rounded
corners. The owner: "yes, let's make them square, rounded corners look weird,
after all." They are square now, as in Illustrator, and the small buttons'
hover backgrounds too (`border-radius: 0`).

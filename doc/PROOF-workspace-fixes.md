# Workspace fixes (2026-10-03)

## Measurement defaults

Open **Preferences > Interface > Units** to choose points, picas,
millimetres, centimetres, inches or pixels.

- **General** supplies the ruler unit when you open a scalable SVG with
  a viewBox and no fixed page dimensions or saved ruler unit. Automatic
  uses pixels. A saved ruler unit or an absolute page dimension still
  takes precedence. Changing this default does not resize artwork.
- **Stroke** follows the document by default. Pick a length unit here
  to read stroke widths in that unit across drawings. A unit you choose
  directly on a stroke control takes priority while that control is
  attached to the drawing.
- **Type** shares its setting with the font size controls. Change it in
  either place without changing the size of the type.

## Selection toolbar units

Pick a unit in the Selection toolbar to measure your selection. Showing or
hiding guides keeps that choice. Changing the ruler unit updates the toolbar.
Switching tools or documents starts with the active document’s ruler unit.

## Rearrange the toolbox

Open **Preferences → Interface → Toolbars → Arrange tools…**.
Drag a tool above or below another row. You can also select a tool and
press **Alt+Up** or **Alt+Down**, or use the move buttons. The position
label follows the selected tool.

**Apply** updates open windows and remembers the order in your profile.
**Cancel** keeps the previous order. To get back to the original layout,
choose **Reset order** and **Apply**. Hidden tools have a label and keep
their position until shown again. Use the visibility controls in Toolbars
to show or hide them. The toolbox width and icon size stay the same.

The order uses tool IDs from the current toolbar layout. When a custom
layout contains a different set of tools, PROOF uses its original order
and leaves the saved one alone.

## Transform box trial

Fixes from the user's trial of the transform box build. The transform box
changes (inert corner clicks, geometric bounds) are in
[transform box](PROOF-transform-box.md).

## Stray "Abstract 1" pattern

**Report:** clicking PROOF's taskbar button, usually after leaving with
Alt+Tab, turned the fill or stroke last edited into a wavy black-and-white
pattern. The pattern editor had not been used before.

**What it was:** "Abstract 1" is the first stock pattern. When nothing is
picked in the pattern list, `PatternEditor::get_selected_stock_pattern()`
returns that first pattern, so that switching to pattern mode has something to
apply. Three faults let it reach an object without a click on the Pattern
page:

- The fill and stroke popovers of the Properties panel share one
  `PaintSwitch` each (`PaintPopoverManager`). It stayed connected to the last
  object after the popover closed, so anything it emitted later changed that
  object.
- The hidden pattern, gradient, mesh, swatch and flat-colour editors still
  emitted changes. Several pattern-editor fields (scale, offset, name) emit
  on any value change, with no sensitivity check.
- `PaintSwitchImpl::_set_mode()` updates the mode buttons. That counted as a
  click, so the matching paint was applied again.

**Fixes:**
- The popover disconnects from the object when it closes. This happens on
  idle, so an entry that commits as focus leaves still applies.
- Each editor changes the paint only while its page is showing.
- `_set_mode()` updates the buttons under the update blocker. A mode button
  acts only while it is on screen.

The exact signal that fired on window activation was not reproduced. Each
fault on its own was enough to apply the pattern, and all three are closed.

## Floating dialogs opened tiny and lost their size on restart

**Report:** floating panels opened very small, and a size set by the user was
gone after closing PROOF.

**Cause:** building a floating `DialogWindow` adds the dialog to its notebook.
That ran `DialogBase::focus_dialog()`, which presented the window before its
size was set. GTK 4 ignores a default size once a window is visible, so:
- New floating dialogs opened at their minimum size (Preferences at 280 x 349).
- At startup, a dialog left open at quit came back at the initial 360 x 520.
  The next quit saved that, so the size stayed lost.

A dialog closed before quitting kept its size. Its reopening path applies the
saved size first.

**Fixes:**
- `focus_dialog()` raises only a window that is already showing. Every place
  that creates a `DialogWindow` shows it once it is sized.
- `load_container_state()` applies a saved size right after creating the
  window, before adding dialogs, as `recreate_dialogs_from_state()` does.
- A new floating window stays within three quarters of the main window, so
  Preferences no longer opens taller than the screen.

On Windows, floating panels now remember their position at close and on
restart. PROOF saves the visible normal window’s offset from the monitor
work area and its DPI. It restores the position once, adjusts for a change
of scale and keeps the title bar in reach. Hiding the panel with F12 and
showing it again uses the position just before hiding.

Older settings contain a placeholder position. Those windows keep their
size and use the position supplied by Windows until a real position is
saved. If a saved monitor is absent, Windows chooses the position.

## Panel dividers ignored straight drags

`DialogMultipaned::on_drag_update()` ignored any update unless the pointer had
moved at least 1 px along both axes. A perfectly vertical or horizontal drag
(a steady hand, a tablet or a script) did nothing. Only the axis the divider
moves along is tested now.

The docked layout itself (divider positions, column width) was saved and
restored correctly across minimise and restart in every test.

## Swatch import folder

**Load color palette** opens in the folder last loaded from, which is
remembered across sessions (`/dialogs/swatches/import-folder`). With no
remembered folder, or one that no longer exists, it opens in the profile's
palette folder, the one PROOF reads palettes from. It used to open in the home
folder each session.

## Square corners

`share/ui/proof-square.css` sets `border-radius: 0` on every widget. Radio
buttons stay round, since the circle tells them apart from check boxes. It
loads at `GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 10` (`ThemeContext::add_gtk_css`):
- above the GTK theme and `style.css`, so it wins whatever their selectors
- below `user.css`, which can still override it

The rounded rules in `workspace.css` were removed. Windows' own Open, Save and
Import dialogs are native and already square on Windows 10.

## Verification

- `tools/ui-fixes-check.py`: 9 of 9 pass (`artifacts/ui-fixes/run-*`):
  - geometric bounds
  - an inert corner click
  - opposite-corner scaling
  - the Fill popover applying a pattern and a flat colour
  - the fill surviving three real minimise/restore cycles after the popover
    closed
  - both swatch-folder cases
  - a straight divider drag
- `tools/dialog-restore-check.py`: 3 of 3 pass, over three launches on one
  profile (`artifacts/floating-dialogs/check-*`).
- `tools/transform-box-check.py` 28/28 and `tools/direct-selection-check.py`
  11/11 still pass.
- Unit suites: `test_sp-document` 84/84, `test_cmyk-picker` 20/20 (with
  `INKSCAPE_TEST_GUI=1`), `test_spot-ink` 17/17, `test_extensions-pdfoutput`
  5/5.

Earlier minimise tests in this session sent `WM_SYSCOMMAND` to a stale window
handle and did nothing. Only the runs above, which confirm `IsIconic`, count.

## The transform box disappeared from a selected object (2026-10-04)

**Report:** in a new document a selected rectangle showed no box, handles or
centre dot. The user could not reproduce it.

**Found by reading the code** (not reproduced): Fill and Stroke > Advanced has
a Recolor section, and Recolor Art hides selection boxes while it is open
(`SPDesktop::setHideSelectionBoxes`). It shows them again when it is hidden.
Fill and Stroke reattaches Recolor to each new desktop when the section is
left expanded, even with the dialog out of sight. The boxes were then hidden
with nothing on screen to show them again. Opening a new document is one way
to get a new desktop, which fits the report.

**Fix:** Recolor Art hides the boxes only while it is on screen (`map`), and
the Advanced tab loads it only when it is mapped.

Also checked: a handle drag that misses its button release cannot leave the
transform box stuck mid-drag. The handle holds the pointer from press to
release, and the canvas does not send it enter or leave events meanwhile.
If the box disappears again, note which panels and dialogs were open.

## The tools in the owner's order (2026-10-26)

The owner: "Let's do Select/direct select/Pen ... The shapes! / Type / Then I
guess shapebuilder / Gradient and meshes / Eyedropper, my beloved / ... the
rest of tools I honestly don't care about, other users can adjust for
themselves". The sidebar (`share/ui/toolbar-tool.ui`) now runs Select, Direct
Selection | Pen, Rectangle, Ellipse, Star, Type | Shape Builder, Gradient,
Mesh, Eyedropper | Pencil, Calligraphy, Paint Bucket, Spiral, 3D Box | Tweak,
Spray, Eraser, Connector, LPE | Measure, Zoom, Pages, grouped as Illustrator's
toolbar is. Each tool can still be hidden in Preferences; reordering by drag
and drop, and a Width tool, are in the workspace todo.

## Alt+drag duplicates (2026-10-27, decided at the release 2026-10-28)

The owner: "make it duplicate objects to follow basically every single editor
on the planet. Shift + alt + drag obviously drags by an axis", "We should just
use industry standards", and the next day: "So you start dragging, realise you
want another one, tap and hold alt?" As in Illustrator, Alt at the mouse
release decides: down, and the original goes back to its start while a copy
lands at the drop and becomes the selection; up, and it is a plain move,
whenever Alt was pressed or let go during the drag. While the drop would copy,
the pointer carries a cyan two-squares badge (`select-copy.svg`) and each
original's start is marked by a cyan rectangle, one device pixel with a black
outline, labelled "Copy" on black; letting go of Alt removes them at once. The
drag itself moves the originals in memory only (`SelectionDrag`, used by
`SelTrans` for object moves); the copy is made at the release by Edit >
Duplicate's code (`ObjectSet::duplicate`), so ids, stacking, groups, layers and
clones behave the same. The copy and its move, with any Space stamps made on
the way, are one undo step; Escape and right-click cancel all of it. Shift
constrains as a plain Shift+drag does (see "Shift moves along 45 degrees too"). Alt+drag on empty canvas is still
touch-select. The binding (`select-duplicate` on Alt) is in the Illustrator
keymap, PROOF's default; the Inkscape keymap keeps Alt as "move the selection
whatever is under the pointer". On Windows GDK reports a released Alt as
already up, so the Selection tool sets or clears a modifier key's bit rather
than toggling it. `test_select-duplicate`.

## Even strokes while stretching (2026-12-24)

The drag preview uses the same stroke plan as the finished edit. It writes
nothing to the document. Escape cancels it. Releasing makes one undo step.

For dashed type, **Scale stroke width** controls the lengths of the dashes,
the gaps and the dash offset together with the pen width. PROOF reads these
values from SVG attributes as well as CSS, including a value inherited by
an inner span. Preview, release and PDF output use the same lengths.

An ordinary group stays together. Its shapes take the stretch into their
points where they can. Type stays editable. When a shape needs its transform
for an effect, or **Preserve transforms** is on, PROOF records how to draw
the even stroke in the working SVG. See [type and PDF](PROOF-type.md).

**Scale stroke width** off keeps the page width. On, the pen scales by the
square root of the change in area. The Stroke panel shows the page width,
or **Mixed** for different widths. **Uneven** gives the widest and narrowest
measurements when the pen still stretches. Look for that inside patterns and
in older artwork. PDF export also names uneven strokes. Opening,
moving or turning old artwork leaves its pen alone. Hairlines and non-scaling
strokes keep their own rules.

### Clones

Stretch a clone, its original, both together or a group with either in it, and
every stroke stays even. **Scale stroke width** works as it does on a shape. A
clone still follows its original's points, colours and stroke. The original
never changes for a clone's sake. When you scale only the original's group, a
clone outside it stays exactly as it was, stroke included.

The width typed for a clone is now the width it gets, also when its original has
a width of its own. Until now PROOF accepted the number and nothing changed. A
clone that shows strokes of several widths can't take one width, since only its
original can make them the same. A percentage does work: it changes every stroke
by its own width. That goes for groups too, where a percentage used to be taken
of the group's own unused width.

Unlink Clone leaves the art looking as it did. Before, a scaled clone's stroke
changed width when it was unlinked with **Scale stroke width** off.

**Hairline** on a clone replaces the pen in that copy, even when the original has
an explicit width. The original and its other copies keep their own pens.
The canvas uses one device pixel. PDF uses the same fallback width as an
ordinary Hairline. Native Illustrator export refuses cloned type with a
non-scaling stroke. See `clone-hairline-smoke.py`.

While you drag one object inside a group, clones of that group now follow at
once. They used to catch up only at the release. During any drag the canvas also
repaints the whole new area; it could leave out the part beyond the old one.

Selecting by element, class or CSS selector no longer picks up the copies inside
clones. Unlinking such a selection crashed when it held a clone of a clone.

The working SVG keeps `proof:even-stroke="true"` on the clone and, when its
strokes aren't as wide as its size alone would make them,
`proof:stroke-scale`: how many times as wide. Factors of clones inside clones
multiply. A shape that other objects are made from (clones, type on a path, a
frame of text, a path effect) keeps its points and its type, so a stretch stays
on it as a matrix with the same instruction. Plain SVG has no room for that, so a
clone that needs it becomes a separate object in that copy and the export report
names it. An `.ai` file holds clones as copies, as before, now with even strokes.
`testfiles/cli_tests/clone-pen-smoke.py` compares all of this with drawings
worked out by hand; `test_transform-stroke` covers dragging, undo and typed widths.

### Masks, arrowheads and patterns

A mask can hold strokes: a ring that shows a picture, say. Stretch the picture and the ring
stays even, at its own width or scaled with **Scale stroke width**, like any other stroke. Its points
move with the picture. That goes for groups, type, clones and pictures with a mask, for type and
clones inside the mask, and for a mask in a mask. If another object shows the same mask, the stretched one
gets a copy, so the other stays as it was. A mask without strokes, a gradient for example, is handled as
before. An `.ai` file could not be saved after such a stretch; now it can.

When only a clone stretches, a mask on its original can keep an even pen too.
The working SVG records `proof:mask-stroke-scale` on that clone. The mask
stays shared, and a width typed for the clone has no effect on the mask.
This covers a direct clone of a shape or group with ordinary shapes in a
user-space mask. Grouped mask art, nested masks, masks sized to the object's
box and chains of clones can still show **Uneven**. See `clone-mask-smoke.py`.

Arrowheads and other markers were even already. Two routes drew them wrong: plain SVG after a stretch that
stays on the object, and Outline Stroke with **Scale stroke width** off, which made their outlines too thin.

Lines inside a **pattern** stretch along with the pattern. Illustrator 29.2.1 does the same (measured
2026-12-25: a 4 pt line became 12 by 4 pt), also inside its symbols. The Stroke panel shows **Uneven**. An
`.ai` file now keeps a tile that has an even stroke in it; Illustrator draws it as PROOF does.

A symbol or marker that stands outside `<defs>`, as other programs can write it, was printed at the corner of
the page in PDF, and drawn in `.ai`. Only what uses it shows it now.

`testfiles/cli_tests/resource-pen-smoke.py` compares all of this with drawings worked out by hand.

## Stroke to Path on circles

A solid circular stroke now becomes two concentric paths of four SVG arcs
each. When the pen reaches the centre there is just one disk. The hole in
a small ring survives enlargement, including a reflection. This works for
circle objects and closed paths made of circular arcs that go once around
the same centre in one direction. The command keeps the original fill,
paint and object transform.

Other curves, partial arcs, multiple subpaths, live effects, hairlines,
dashes and strokes made even across a stretch still use the general route.
A drawing made from cubic curves stays a drawing made from cubic curves
even if it looks circular. See the `TransformStrokeTest.CircularStroke*`
checks for radii, winding, a forty-piece ring, reopening, Undo and Redo.

For dashed paths, conversion measures the pattern in the same coordinates
as the path. A scale on the object no longer scales the pattern twice.
Negative offsets wrap around the entire pattern, including a second copy
of an odd-length dash list. Tiny local paths and pens are scaled together
while computing the outline to reduce rounding on the polygon grid. The
general outline is still an approximation.

At high enlargement, a gap can be very small in a path's own coordinates
and several pixels wide on the page. If Cairo drops those gaps, the canvas
and ink preview retry with different units for the pen and dash pattern.
This leaves the path and paint in place. The same stroke appears in
`TransformStrokeTest.EnlargedDashesKeepTheirVisibleGaps` and
`PlateSceneTest.EnlargedCyanDashesKeepTheirVisibleGaps`.

## Shift moves along 45 degrees too (2026-12-24)

Shift+drag with the Selection tool keeps to the nearest of eight directions,
as in Illustrator: horizontal, vertical and the two diagonals. The direction
depends only on where the pointer is. Snapping stays on: on a diagonal, a
corner snaps where its own diagonal meets the guide, grid line or path.
Alt+Shift+drag copies along the same directions. `test_select-duplicate`.

## Print closed the program on Windows (owner, 2026-12-28)

File > Print ended PROOF before the system dialog appeared. Inkscape adds a
"Rendering" tab to that dialog (vectors or a bitmap), and on Windows GTK 4
builds the page for such a tab from an abstract type, which GLib treats as a
fatal error. It is still so in GTK 4.24. On Windows PROOF no longer adds the
tab and always prints vectors, whatever an older profile holds. Effects are
still placed as pictures at 300 ppi.

The crash window didn't open either. An error raised by GLib leaves its log
call unfinished, and the next line logged from there, here about the window's
own resource file, was fatal too. The crash handler allows such lines now.

`test_print-dialog` opens and cancels the real dialog and shows the crash
window. Both need `PROOF_SHOW_WINDOWS=1` and an isolated desktop.

# Blend modes reach what lies under a group

2026-10-13. Two faults with one cause, on the canvas and in the exported PDF.

- Code: `src/display/drawing-item.cpp` (`DrawingItem::render`) and
  `src/extension/internal/pdfoutput/build-drawing.cpp` (`is_isolated`).
- Checks: `testfiles/src/clip-blend-test.cpp` (`test_clip-blend`) and
  `testfiles/cli_tests/blend-export-smoke.py`.

## What was wrong

A shape set to Multiply, Overlay or another blend mode is meant to blend with
whatever lies under it. A shadow in Multiply darkens the art below. That is how
Illustrator draws it and how a PDF page draws it, and illustration files are
full of it: shading clipped to a body, a texture in Overlay over a poster.

In two places PROOF drew such a shape on a surface of its own first, where it
met nothing, and it came out as its own flat colour.

| Where the shape lies | Canvas before | Exported PDF before | Both now |
|---|---|---|---|
| Straight on the page | Right | Right | Right |
| In a plain group | Right | **Flat: no darkening** | Right |
| In a layer | Right | **Flat** | Right |
| In a clipped group | **Flat** | **Flat** | Right |
| In a group with a blend mode of its own | Right | Right | Right |

"Flat" on the PDF side is the serious one: a document with its shadows in a
layer showed correctly and printed without them.

## Isolate Blending in Layers and Objects

Select one group or clone and open **Layers and Objects**. Turn on
**Isolate Blending** below the object list to keep blends inside the
selection. The group's own blend still applies to what is behind it.
For example, a Multiply object inside a group set to Screen blends with
the other objects inside that group. PROOF then applies Screen once to
the combined group.

The checkbox changes only the selected container and you can undo the
change in one step. A clone keeps its own setting. To change a group
inside the original, select that group instead. Unlock and show the
selection and its parents to edit the setting. Layers and the document
root have separate restrictions on editable Illustrator output.

Clearing the box sets isolation to Auto. Other properties such as
opacity can still isolate the contents in PROOF. Check the overlap
before deciding which appearance to keep.

## What isolates a group, and still does

A group is drawn on its own, and what is in it blends only inside it, when it
has any of these. Nothing changed for them, on the canvas or in the PDF.

- Opacity below 1.
- A mask or a filter.
- A blend mode of its own.
- `isolation:isolate`.

A plain group, a layer and a group that only has a clipping path are not
isolated. A clipping path says where the art shows, and nothing more.

## The canvas

Inkscape's own bookkeeping already agreed. A group is told whether it holds a
blend that isn't isolated (`_contains_unisolated_blend`), a clipping path was
never counted as isolating there, and such a group is never cached. Only the
drawing itself put the clipped group on an empty surface.

For a group that has a clipping path, holds a blend that isn't isolated, and
has none of the things in the list above:

1. The clipping path is drawn to a surface of its own: where it lets through.
2. A second surface starts as a copy of what is already drawn under the group.
3. The group is drawn onto that copy, so what is in it blends with the copy.
4. The result goes back through the clipping path: what was there, less the
   path's share, plus the result's share.

Every other group takes the path it always took. The cost is one more surface
for the groups it applies to.

## The exported PDF

The modern PDF writer checks `is_isolated` for groups and clones. Plain
groups, clones and their contents can draw in the enclosing PDF stream.
This also helps readers that start a non-isolated Form on blank paper.
A nested layer still has its own Form for its marked content.

An unused gradient on a clone once isolated a group whose children all
had their own colours. Conversely, a clone with `isolation:isolate` and
a flat fill could let its children blend with the backdrop. The clone
now keeps its own clipping and position, passes its context colours to
the original's contents, and isolates those contents when requested.
The Cairo writer also respects explicit isolation on the clone.

## Opening a PDF again

When an isolated PDF transparency group uses a blend mode, PROOF keeps
it on the group. Multiply at 50% applies once to the combined paints,
including overlapping shapes and text. The same applies when importing
by layers or by PDF objects. A single painted shape can still need a
wrapper to keep its own blend separate from the group's.

This covers isolated groups outside masks with knockout turned off.
A subsequent isolated group with Normal blend at full opacity also
keeps its boundary over preceding artwork. The outer wrapper of the
page needs no isolation from the blank page underneath.

## Knockout groups

When two half-black squares overlap, their shared area normally prints
at 75% black. Illustrator's Knockout Group option keeps it at 50%.
Inside the overlap only the top square contributes ink over the original
background. The opacity of the group then applies once.

PROOF reads that setting from editable Illustrator groups. For two to
32 simple solid fills, the canvas removes each upper silhouette before
adding its paint. The PDF draws fills of equal opacity together and
applies their opacity once. For mixed opacities it cuts later translucent
shapes out of earlier paint with vector clips. Both work in readers
that ignore the PDF knockout flag. Opaque fills cover earlier paint
directly. The editable copy keeps the original objects, order
and group setting. In an ordinary SVG viewer this setting has no effect.

The supported shapes have positive opacity and closed outlines, with at
most 256 segments in the group. An even-odd fill can have holes. A nonzero
fill needs a single contour whose control polygon rises and falls just
once along at least one axis. This keeps the inverse clip unambiguous.
Ordinary translations, rotations and scales are fine.

Strokes, markers, masks, clips within the group, nested groups, paint
servers, overprint, non-Normal blends and opacity used as shape need
separate handling. The group draws normally in those cases. Check
**Print Preflight** for affected placements and review the exported
overlaps. The ink sampler leaves unsupported regions unassessed.

## What to know

- **An SVG from PROOF can look different in a browser.** Browsers draw a
  clipped group on its own. A document with a blend inside a clipped group
  shows and prints from PROOF as in Illustrator, and shows in a browser as
  PROOF showed it before.
- **A group with opacity below 1 that isn't isolated in Illustrator** is
  isolated here. In Illustrator a blend inside such a group reaches what is
  under it unless Isolate Blending is on. **Print Preflight** warns once
  per affected page and placement (`group-blend-isolation`). It follows
  a blend through plain and clipped groups to the nearest group isolated
  by opacity alone. A mask, filter, explicit isolation or another blend
  stops that search. A group's own blend can still reach its parent.
  The warning leaves both the drawing and the saved isolation setting
  alone. Compare the overlap in Illustrator with the exported PDF.

## Checks

`knockout-output-smoke.py` checks the canvas, a reopened editable copy,
and three renderings each of a standalone PDF and the editable copy's
PDF page. Its samples cover transparent colours on yellow, overlapping
cuts, group opacity, an opaque diagonal and a stroke that needs review.
On red, four grey Multiply patches distinguish automatic isolation at
half opacity, explicit isolation, a group set to Screen, and a direct
blend with the backdrop. The check reads the group and child blend
modes after reopening. The Layers and Objects test checks edits, locks,
Undo, Redo and the warnings on two independent placements.
The `ClipBlendTest.Knockout*` cases check edits, Undo, tiles, edges,
winding and holes.

`test_clip-blend`, five cases on the canvas: a shade in a clipped group darkens
the backdrop and nothing outside the path; drawn in parts it is the same
picture as drawn whole (the canvas draws in tiles); one clipped group in
another; a shape under the shade in the same group counts; groups with opacity
or isolation, and clipped groups with no blend, are as before.

`blend-export-smoke.py`, eight drawings, each exported as a picture and as a
PDF and read at its middle and at a corner: 32 checks. On the build before this
change 8 of them fail: the cases the table above marks flat.
`tools\run-focused-suites.ps1` in the workspace runs both.

`blend-export-smoke.py --clones` adds a separate sheet for clones. It
checks the PDF isolation flags and Multiply operations, then samples
the canvas, PostScript and three PDF renderers. The sheet covers a
visible source, clones of clones, an inherited colour, a redundant
gradient, clipping, opacity and explicit isolation.

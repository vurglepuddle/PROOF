# Live Corners in Direct Selection

The A tool shows a circular corner widget just inside a corner anchor. Selecting
an entire supported path shows all its widgets. Selecting anchors shows
their own widgets. Smooth joins and open endpoints have none. Click a
widget to choose a corner. A dot appears inside the circle. Click it
again to remove it. Shift-click adds or removes individual corners.
The hit area reaches two screen pixels beyond the circle. A nearby
anchor still takes priority where the two targets overlap.

Drag a chosen widget to give the group a common radius. Without a
widget selection the drag edits the visible corners together.
Cyan squares with a dark edge track the proposed endpoints as you drag.
They accept no clicks. Escape cancels the edit. Releasing the button
creates the new anchors without selecting them or exposing their
handles. A second drag keeps the chosen corners together.

A selected anchor belongs to one outline. If two shapes or two parts
of a compound path meet at that point, only the chosen corner rounds.
An independently editable handle elsewhere on the path stays free.
A loop that closes back on itself keeps its curve when you round
another corner.
On a rectangle whose ends meet along a side, the curves can share
one anchor. Select one of the two widgets to adjust just that corner.

The starting widget is 21 screen pixels from its anchor along the inward
bisector (about 15 pixels inside each edge at a right angle), following the
owner's Illustrator references. Geometry edits refresh its position and
topology synchronously; unchanged widget sets retain their controls. Moving or
deleting an anchor therefore updates its corner widgets in the same edit.

Alt-click cycles Round, Inverted Round and Chamfer. Double-click opens Corners,
with a numeric radius in the document's display units, corner type, and Absolute
or Relative rounding. Absolute specifies a circular radius on straight sides
and on supported curves. Relative specifies the distance along each side.
For the radius, type a number, a length such as `1/8 in`, or a calculation
such as `3 mm + 2 pt`. Bare numbers use the unit shown beside Radius.
Enter accepts the popup and Escape cancels it. If the requested radius is too large, the
status bar shows the largest value that fits. The affected widgets
and curves turn red. The popup also says **Radius limit reached**
and shows the applied value in the drawing's units. Changing style or
clicking outside applies a valid pending value.

An unfinished calculation, incompatible unit or negative result shows
**Invalid radius**. Enter keeps the popup open for correction. The style
and rounding menus keep their previous choices until the radius is valid.
Clicking outside with an invalid radius cancels the entire group preview
and displays a warning in the status bar.
Opening and closing the popup keeps the full radius even though only
two decimals are shown. A completed drag, style change or popup edit
makes one Undo step. A cancelled edit makes none.

## Editable geometry and persistence

The visible SVG `d` contains the expanded outline, including actual split
anchors and cubic round geometry. There is no Live Path Effect hiding a sharp
outline. Ordinary node and handle editing continues to work on those anchors.

On a path with a matching live record, select one end of a round
beside a straight segment. You can pull its Bézier handle away from
the tangent. The straight side stays in place. The round becomes
ordinary editable geometry, with both ends independently adjustable when
both sides are straight. Other intact rounds remain live. Drag a handle
back onto its anchor to retract it. The handle stays retracted after
saving and reopening the SVG. Use Escape during the drag or Undo after
release. Ordinary smooth curves,
outdated records, shapes with markers or live path effects, and native
rectangles without a live record keep their existing constraints.

Auxiliary `inkscape:live-corners` data stores the source outline, each corner's
radius/type/rounding, and an affine frame. The version 1 format is
`1|source SVG path|path,node,radius,type,rounding[,handle-factor];…|a,b,c,d,e,f`.
The optional factor retains a native rectangle's original cubic approximation.

When you set an Absolute radius on a supported curve, the auxiliary
record for that path uses version 2. It stores the source at full precision and uses
rounding value 2 for the new contact calculation. Values 0 and 1 still
mean the original Absolute and Relative calculations. Opening an old
drawing or changing just the corner type preserves the original split
points. Older builds that only read version 1 can edit the expanded SVG
outline but cannot adjust the live parameters on a version 2 path.
Plain SVG viewers use the expanded `d`. Removing the auxiliary data leaves
the artwork intact.
Save/reopen and Undo/Redo preserve the live parameters. A whole-object affine
change preserves corners even when a rotation, scale, reflection or skew is
baked into `d`. Nonuniform transforms retain the transformed round geometry.

An ordinary geometry edit reconciles the visible outline with the stored data.
Damaged rounds become ordinary curves; intact corners remain live. Insertion of
an anchor on an unchanged side and edits to unrelated subpaths retain the
matching corners. Recovery requires agreement with the stored round and its
adjoining source portions; unmatched geometry is never replaced by stale data.

Native rectangles expose the same widgets, including existing equal or unequal
`rx`/`ry`. Rounding converts a native rectangle to an ordinary path on commit.
Its ID, parent, transform and paint are retained. Unequal native radii use an
affine frame so their original elliptical outline survives. A normal anchor
edit also captures the native rounds before conversion and retains unaffected
ones; their original `.554` cubic coefficient is preserved.

## Scope

This first implementation uses the ordinary path/shape support of
`PathManipulator`. Shapes with Live Path Effects or markers retain their
existing editors. Stars, spirals and geometry animations also retain their
existing editors. More than 100 visible corners on one object suppresses the
widgets to avoid crowding; selecting fewer anchors reveals their widgets.
[Selected widget groups](PROOF-corner-groups.md) now work across objects, with
one displayed amount, a shared geometric limit and one Undo step.

For an Absolute round on a line and a cubic or on two cubics, PROOF
looks for a centre one radius from both sides, perpendicular to each
tangent. The two cuts can be different distances from the original
anchor. A neighbouring round remains in place. Each round still uses
the same cubic approximation to a circular arc as a straight-sided
corner. Inverted Round reflects that arc and Chamfer joins its endpoints.

The fit requires control points that progress along each side's chord
and a regular contact on each side. PROOF limits the amount if it
cannot find a safe fit. A doubling-back curve or an older saved round
can keep the original equal cuts. The popup and drag tip say
**Approximate radius** in that case. Relative rounding continues to
measure equal distances along the two sides.
[Ellipse arc handles](PROOF-ellipse-arcs.md), [explicit segment selection](PROOF-segment-selection.md),
[anchor Align](PROOF-anchor-alignment.md) and [widget visibility/angle limits](PROOF-corner-display.md)
are implemented as separate features from the owner's brief.

## Implementation and checks

- `src/ui/tool/live-corners.*`: geometry, parameter serialization and recovery.
- `src/ui/tool/live-corner-controller.*`: widgets, preview, popup and Undo.
- `PathManipulator`: preview/commit, deferred shape conversion and release guards.
- `NodeTool`: the corner cursor.
- `testfiles/src/live-corners-test.cpp`: headless geometry regressions.
- `testfiles/src/type-selection-cues-test.cpp` exercises grouped popup edits,
  mixed-unit calculations, invalid input, cancellation and Undo.
- Workspace `tools/live-corners-check.py`: disposable SVG live acceptance cases.

The geometry suite covers subsets, shared radius limits, all three styles,
Absolute/Relative rounding, curved sides, smooth/end anchors, serialization,
affine edits, local damage and side insertion with unrelated subpaths.
The workspace handoff records the installed build and live results.

On 2026-10-12 the Windows 11 build succeeds and the built geometry suite passes
14/14. The installed live suite passes 34/34, including repeated subset edits,
type/rounding dropdowns with pending radius text, native equal/unequal rectangle
radii, ordinary native-anchor editing, and teardown with Corners open.
Local reports are `artifacts/live-corners/run-201859/result.json` and
`artifacts/live-corners-reopen/run-202131/result.json` in the workspace.
The related [grab ownership fix](PROOF-control-point-grabs.md) keeps widget
refreshes from cancelling an ordinary anchor drag. The full installed
corner/selection/colour/closing run passes 142/142 across 12 suites.

Reference: [Adobe Live Corners tutorial](https://www.adobe.com/learn/illustrator/web/live-corners-in-illustrator)
and the owner's workspace `brief/direct-selection-brief.md`.

## A stale record no longer crashes a handle drag (2026-10-18)

Dragging a Bezier handle of a rounded path whose stored record had drifted
from the path (rounding noise in the record's frame, about 1e-10, after the
anchors moved) crashed PROOF. `Model::reconcileTopology` accepted a join
between two rebuilt pieces within 1e-5 and then appended the second piece, and
`Geom::Path::append` throws on any gap at all ("Non-contiguous path"). The
exception left a GTK signal handler, and glibmm aborted. The owner met it on a
mesh object (see [Mesh objects](PROOF-mesh-objects.md), same date), but any
rounded path in that state could reach it.

The piece is now snapped onto the end of the path before it is appended, as
`Model::reconcile` already did, and both rebuilds close a path whose end lies
within the same tolerance of its start exactly. Otherwise a hair-width closing
segment would be written out as an extra anchor on top of the first.

`LiveCorners.DraggingAHandleUnderAStaleNoisyRecordNeverThrows` uses the
owner's record and path, drags each handle by three amounts through the
canvas transform's round trip, and requires no exception and an exact rebuild.
It threw on every handle before the change; the suite now passes 19/19.

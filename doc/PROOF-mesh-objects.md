# Mesh objects

Implemented and checked on `collaborator/editing-ui`, 2026-10-17, based on
shared source `40ef374612`. The owner's mesh-object brief is the scope of
this round; importer integration remains on the owner's side.

## Copy a mesh fill

Select one or more ordinary shapes. In the Eyedropper toolbar, turn on
**Copy mesh fills** and click inside the coloured area of a mesh. Each
shape gets an independent copy fitted to its own bounds. The outlines,
strokes and source mesh stay in place. One Undo removes all the copies.
You can edit the new fills separately with the Mesh tool.

Use visible, unlocked shapes. Leave the source out of the selection.
If a target already has a mesh, the whole selection stays unchanged.
Use the Mesh list for a deliberate replacement. Mesh objects with
outlines tied to their mesh points cannot receive this Eyedropper copy.
Transparent areas, outlines alone, masked or filtered sources and
outline display are unsuitable for picking a mesh.

Some SVG meshes use `currentColor` at a corner. The corner inherits
the nearest `color` value from the stop, patch, row or gradient that
owns the rows. Changing that value updates the original and its linked
uses. A copy keeps the colour and opacity it had when you picked it,
even if the source rows belong to a different gradient.

**Copy mesh fills** starts off. Turn it off to pick a single colour.
Dragging to average colours and using modifiers to sample the stroke,
invert a colour or apply colour in reverse still work in either mode.

Both Mesh lists show the full patch grid over a transparency checker.
The thumbnail keeps the mesh orientation and fits the control points
inside its frame. It does not show the shape clipping the fill. A very
dense grid uses its corner colours without extra CMYK subdivision.
An incomplete grid shows the checker and cannot be copied.

## The behaviour

A mesh object owns its outline. Move an outer mesh point or its handles and
the outline follows, including the part outside the object's original bounds.
Move an inner point or change a point's colour and the outer outline stays.
The mesh and the outline change in the same undo operation.

The owner's specification is `brief/mesh-object-brief.md` in the private
workspace. Adobe's references, read on 2026-10-17:

- [Mesh objects overview](https://helpx.adobe.com/illustrator/desktop/paint-and-fill/create-and-edit-meshes/mesh-objects-overview.html)
- [Create mesh objects](https://helpx.adobe.com/illustrator/desktop/paint-and-fill/create-and-edit-meshes/create-mesh-objects.html)
- [Edit mesh objects](https://helpx.adobe.com/illustrator/desktop/paint-and-fill/create-and-edit-meshes/edit-mesh-objects.html)

Adobe describes points and lines as controls for the object's shape and its
colour transitions. The specification makes the boundary rule explicit for
PROOF. This round implements that rule; it does not claim the whole of
Illustrator's mesh editing interface.

## Creating one

The Mesh tool constructs its normal fill mesh on the original shape first,
then turns the shape into a path and marks it as a mesh object. Its identity,
position in the layer, transformation, style, clip and mask are preserved by
the existing Object to Path conversion. Selection follows the new path.

Rectangles, complete ellipses and ordinary stars keep the tool's existing
specialized mesh layout. A generic single closed contour is fitted to its
actual boundary instead of its bounding box. Four-sided contours use a
four-sided patch with the requested subdivisions; other contours use a radial
layout like the existing star mesh. Straight/cubic segments keep their
geometry; other curve types use the existing cubic conversion. Rounded and
randomized shapes use their actual generated outline.

The coincident radial seams of a star/radial layout are omitted from the
object's outline, so a stroke does not acquire a line through its middle.
These objects also store `proof:mesh-boundary="outer-ring"`: moving inner
points or handles cannot change which ring supplies their outline. This
choice survives saving and reopening.

Open paths and compound paths, groups and text, stroke mesh fills and the
conical creation mode retain their existing behaviour. They are not silently
converted into mesh objects by this round.

These changes are driven by Mesh tool edits. Direct Selection still exposes
ordinary path nodes; routing it to mesh points and providing Illustrator's
mesh-specific point controls remain separate work.

## Saved representation and importer handoff

The object is an SVG path with a mesh fill and:

```xml
<path xmlns:proof="urn:x-proof:document:1"
      proof:mesh-object="true" fill="url(#mesh)" d="..."/>
```

The `d` attribute is the current outer mesh boundary in item coordinates.
The fill gradient uses `gradientUnits="userSpaceOnUse"`; its
`gradientTransform` is applied to the boundary, and the path's own transform
remains separate. The stored path makes the result visible in SVG/PDF
without requiring an editor to understand the marker. An unmarked SVG path
continues to clip its mesh fill as before.

`object/mesh-object.h` exposes creation and outline synchronization. Array
writes synchronize marked users, including referenced mesh gradients. Knot
previews update the in-memory curve, and the committed edit writes `d` in the
same transaction as the mesh. Identical boundaries are not rewritten for
inner/colour edits. Stroke-only users and clones are excluded.

Mesh origins, stop paths and tensors are serialized with double round-trip
precision through the locale-independent SVG stream. The former six-digit
mesh path stream could round the mesh independently of the saved outline;
an inner edit after reopening would then rewrite that outline slightly.
The saved radial-object regression covers this case.

For the owner's importer: create one marked path per complete Illustrator
mesh, with a user-space mesh fill and matching initial outer boundary. The
default boundary is the rectangular array perimeter. Use the optional
`proof:mesh-boundary="outer-ring"` only for a radial layout whose top row
is its closed outer contour; the remaining rows are interior geometry. The
present patch-per-object importer is unchanged. No `.ai` reader/writer code
is modified here, and the native `.ai` writer's supported subset is unchanged.

## Qualification, 2026-10-17

- `test_sp-gradient`: **16/16 pass**, including 12 mesh cases. Outer/inner changes, handle and subdivision geometry,
  preview/commit, transformations, legacy fill/stroke isolation, shared mesh
  references, stars and generic contour creation, undo/redo, SVG copy, and
  interior edits of a reopened radial object.
- Private workspace `tools/mesh-object-check.py`: **11/11 pass**. Creation, an outward drag,
  visible fill beyond the old bounds, an inner drag, one-step undo/redo,
  clean closing, saved SVG reopening and a subsequent boundary edit.
- `testfiles/cli_tests/mesh-object-export-smoke.py`: **5/5 pass**. The real UI-edited saved
  SVG, rendered natively and exported to PDF; both must fill beyond the old
  rectangle and agree on coverage. It receives a copied synthetic input.
  At 720 x 500 pixels, unmatched ink after the one-pixel edge tolerance is
  zero; the sampled expanded fill differs by one RGB channel value.
- The synchronized workspace's 13 focused unit suites and 11 existing export
  smokes pass. GUI-only/opt-in unit cases remain skipped as reported by those
  suites; this is not a production AI-corpus rerun.

Desktop checks send real input only to their disposable editor instance and
require an announced idle keyboard/mouse. No production artwork is needed.

Windows PDF qualification used an ASCII output folder. A separate local
failure with Cyrillic export paths was isolated using the same binary and
recorded for the owner; Unicode output paths are not fixed by this round.

## Direct Selection edits the mesh, not the outline (owner's side, 2026-10-18)

The owner's first trial pulled a mesh object's outline off its mesh twice.
In Direct Selection, a drag starting inside a corner caught the Live Corners
widget and rounded all four corners of the path, and a drag of all eight
anchors moved the path alone. The mesh stayed where it was each time, so the
fill showed only where the two overlapped. Touching an anchor handle of that
path then crashed PROOF (see [Live Corners](PROOF-live-corners.md), same date).

Direct Selection now builds no path editor for a marked mesh object, so it
shows no path anchors, handles or corner widgets on it. Its mesh points, which
the gradient dragger shows in Direct Selection (`/tools/nodes/gradientdrag`, on
by default), move the outline through the same synchronisation as the Mesh
tool. This is Illustrator's behaviour: its Direct Selection edits mesh points,
and a mesh object has no Live Corners. Clip and mask paths of a mesh object
remain editable. `MeshObject::is_mesh_object()` tells the two kinds of path apart.

A file saved before this change can hold an outline that is no longer the
mesh's, with a Live Corners record and anchor types for it. The next mesh edit
writes the mesh's outline and drops both attributes in the same undo step;
nothing is changed on opening.

Checks: `test_sp-gradient` 17/17, with
`AMeshEditRepairsAnOutlineRoundedOrMovedAwayFromItsMesh`. The private live
check `tools/mesh-object-check.py` adds three Direct Selection steps: a drag
from inside a corner leaves the outline and adds no Live Corners record; a
mesh corner drag moves the outline; one Undo restores it.

### Editable mesh patches written (2026-10-22)

Native Illustrator import now marks each reconstructed mesh path as a mesh
object. Compatible grids stay one grid on their outside boundary, so Mesh and
Direct Selection edits synchronize that boundary through the existing mesh
object behaviour. Uniform patches imported as ordinary outlines stay ordinary
paths. This changes the importer, not the collaborator's editing code.

The modern writer exports each SVG patch as a separate editable Illustrator
mesh, grouped with the object's transparency and mask. Illustrator interpolates
across a connected grid differently from SVG; keeping the patches independent
preserves RGB appearance. The working SVG retains its connected grid. CMYK
corner channels are retained. Since the later CMYK canvas round on the same day,
CMYK documents draw mesh colours blended in CMYK through their document profile;
RGB documents keep their RGB interpolation. The temporary drawing patches do
not change the editable grid or its saved channels.
[Canvas interpolation](PROOF-document-colors.md#a-cmyk-documents-gradients-and-meshes-blended-in-cmyk-on-the-screen-2026-10-22).
[Writer qualification and refusals](PROOF-ai-interchange.md#editable-mesh-patches-written-2026-10-22).

## A point's colour in a CMYK document (2026-10-26)

The owner: a mesh point picked with the Mesh tool "insists it's color X, and
won't let you change it". In a CMYK document a picked colour arrives as
`#hex icc-color(profile, c, m, y, k)`; the corner code parsed it without the
document's profiles, got nothing and kept the old colour (linear and radial
stops take the string as it is, so only meshes were hit). It now parses with
the document's colour management (`DocumentCMS::parse`), as the stop itself
does. The Fill and Stroke dialog, which shows the object's own paint since its
1.5 rework, now shows the selected points' colour while the Mesh tool has
points selected, so a colour can be set there too, as in the sidebar's paint
popover. Test: `sp-gradient-test` (`ACmykColourInTheDocumentProfileReachesAMeshPoint`).

## PDF patches in the internal importer and exporter

A single, non-folding DeviceCMYK or DeviceRGB patch can be edited after
opening a PDF. The direct shading operator creates a mesh object with its
own outline. A shading pattern keeps the painted shape, including its holes,
stroke width, dash pattern and separate outline. A pattern matrix belongs
to the content stream's original coordinate system.

Coons patches keep their twelve boundary points. Tensor patches also keep
their four interior controls. SVG stores each control relative to its
corner. PROOF's bundled PDF backend writes those controls as absolute
coordinates in a Type 7 shading. If one patch in a grid needs Type 7,
its neighbors use their equivalent Coons controls. The decoding bounds
include controls outside the painted outline. A backend without tensor
support reports an export error for explicit controls.

Some imports still use separate vector pieces. These include overprint,
a color function, multiple patches, a shading bounding box, a pattern
background and ambiguous or folded geometry. Changes along just one axis
use strips. A function receives the interpolated parameter before color
conversion. For overprinting DeviceCMYK the pieces address all four
process plates, including zero components, while preserving spot inks
underneath. The normal overprint mode resumes on the next object. The
pieces approximate continuous shading and can show seams.

Illustrator's native foreign-object reader still declines an embedded
PDF that uses a patch mesh or enables overprint. The PDF page can be
opened separately. Native Illustrator writing has the same limits as before.

`testfiles/cli_tests/pdf-patch-mesh-smoke.py` builds its own PDF, opens
and saves it through SVG, decodes the resulting PDF controls and compares
individual ink samples with Ghostscript. RGB uses a matching solid in
each output so a change of output profile is separate from mesh behavior.

# The Pathfinder commands

**Path › Pathfinder** holds nine commands, named and ordered as in Illustrator:

| Command | What you get |
|---|---|
| [Unite](#union) | One shape. The front paint wins. Also **Path › Union** |
| [Minus Front](#difference) | The back shape, less everything in front. Also **Path › Difference** |
| [Intersect](#intersection) | The area that all the shapes share. Also **Path › Intersection** |
| [Exclude](#exclusion) | A hole wherever two shapes overlap. Also **Path › Exclusion** |
| [Divide](#divide) | One path for each area you can see |
| [Trim](#trim) | What is hidden behind other shapes is gone, and so are strokes |
| [Merge](#merge) | As Trim, and neighbours that print alike become one shape |
| [Crop](#crop) | What lies inside the front shape, without strokes |
| [Minus Back](#minus-back) | The front shape, less everything behind it |

They keep the original curves, check the outline they save and undo in one step.
What they have in common is in
[What goes into the outline?](#what-goes-into-the-outline) Illustrator's tenth
command, Outline, is left out: it makes lines with no width, which PROOF would
not show. To turn a stroke into a shape, use **Path › Stroke to Path**.

## Union

Select the shapes and choose **Path › Union** (Ctrl++). Shapes that overlap
or share a side become one path, and the inside edge disappears. You can undo
the whole change in one step.

Two shapes that overlap by a hair, less than a thousandth of a millimetre, do
overlap: Divide gives you the thin piece between them. Nothing is widened or
closed to hide it.

Shapes that don't touch, or touch only at a point, stay separate paths. They
come back as one group. To join them later, add the shape that connects them
to the selection and choose Union again. There is no need to ungroup first,
and groups don't pile up inside each other. If you select one path that is
made of separate parts, Union takes it apart in the same way.

To turn the group back into one path, choose **Path › Combine**.

### Which colour wins?

The front shape wins, whichever one you selected first. Its fill, stroke,
opacity, blend mode, inks and overprint apply to the whole result. If the
front shape has no fill, the result has no fill either. The result takes
its place in the stack.

The path that holds the front shape keeps its name, and clones of that shape
follow it. In a group it is the path in front.

A gradient or pattern placed on the page stays put. A gradient or pattern
sized to the shape fits the bounding box of each new path.

## Difference

Choose **Path › Difference** to cut everything in front out of the shape at
the back. It is Illustrator's Minus Front. Select as many shapes as you
like: the one furthest back is cut and all the others go.

The shape at the back keeps its paint, stroke, opacity, name and place in the
stack. The look of the shapes in front doesn't matter, only their outlines. If a
cut leaves separate parts, they come back as one group, and the largest part
keeps the name.

A shape in front that only touches the back one, or doesn't reach it, takes
nothing away but still goes. An open line without a fill does the same. If the
shapes in front cover all of the back one, nothing would be left. Then PROOF
says so and leaves the artwork as it was.

## Intersection

Choose **Path › Intersection** to keep only the area that **all** the
selected shapes share. The front shape's paint, name and place win, as in Union.
Separate areas come back as one group. If there is no such area, PROOF says so
and leaves the artwork as it was. With three shapes that means a place where all
three overlap, not just two of them.

## Exclusion

Choose **Path › Exclusion** to cut a hole wherever two shapes overlap. With more
shapes, an area stays if an odd number of them covers it. The front shape's
paint, name and place win. Separate parts come back as one group.

## Minus Back

Choose **Path › Pathfinder › Minus Back** to cut everything behind out of the
shape in front. It is Difference seen from the other side: the front shape keeps
its paint, stroke, opacity, name and place, and the others go.

## Divide

Choose **Path › Pathfinder › Divide** to cut the shapes along each other's edges.
Every area becomes a path of its own, with the paint you see there, and strokes
stay. The picture doesn't change apart from hairline seams and the strokes that
now run along the new edges.

An open line without a fill cuts the areas it crosses, then goes. Where the shape
in front has no fill, the area keeps the fill and stroke of the shape behind.

## Trim

Choose **Path › Pathfinder › Trim** to remove whatever is hidden behind another
shape. All strokes go, as in Illustrator, and so do shapes without a fill.

## Merge

Merge does what Trim does, then joins neighbours that print alike into one shape.
They need the same fill colour, opacity, blend mode and overprint; `red` and
`#ff0000` count as the same. Gradients and patterns are never joined.

## Crop

Choose **Path › Pathfinder › Crop** to keep only what lies inside the shape in
front. That shape goes, and so do all strokes.

## What the last four have in common

The new paths come back as one group, in the front shape's place and layer. If
there is only one, it stays by itself. The largest piece of each shape keeps that
shape's name, and its clones follow that piece.

**Shapes you can see through** need one more piece. If the shape in front has
opacity, a blend mode, overprint, a pattern or a gradient that fades, the area
where it covers another shape comes back twice: once in each paint, one above the
other. This keeps the colours as they were, on screen and in print.

A gradient stays where it was on the page. It doesn't start again in every piece.

PROOF differs from Illustrator in three ways here. It leaves no paths without
paint behind (Illustrator does for holes and after Crop), type takes part as
outlines, and a gradient without transparency counts as solid.

## Groups

A selected group is taken apart, as in Illustrator, and each shape in it counts
by itself. So a group at the back is not cut as a whole: the shape furthest back
is cut, also by the others of its own group. Use Union on the group first to
cut it as one shape.

## What goes into the outline?

- A closed path counts even without a fill. A filled open path is closed
  with a straight line. An unfilled open line contributes no area,
  but can still set the paint of a Union or Exclusion if it is in front.
- Live shapes, rounded corners and path effects become ordinary paths
  using their visible outlines. Keep a copy if you want to adjust them later.
- A plain group contributes its shapes. The frontmost shape inside it
  supplies its paint if the group is in front. Text contributes outlines,
  so letters in front can be cut out of a shape directly.
  If a group includes a picture, select just the paths you want.
- The shapes themselves are used. If you want the outside of a thick
  stroke to become part of the shape, use **Stroke to Path** first.

A clone that gives the paint keeps its stroke at the width it shows, even after a
stretch.

## The other path commands

Division, Cut, Fracture, Flatten and the Shape Builder tool still use the older
method. They keep print colours, overprint and stroke widths too. Two faults are
gone: a shape in a scaled group, or a scaled clone, came out of Fracture, Flatten
and Shape Builder with the wrong stroke width, and type whose colour was set on
its letters could turn black. Each path takes one paint, so type in several
colours takes the first.

## When you see a message

Each command tries to keep the original curves and checks the saved outline.
For type in more than one colour or stroke, nested clones, clips, masks, filters and groups with their own
appearance, it can use the older method. This also happens if the checks
fail or take more than about four seconds. The message names the object
and explains why. The older method can move curves slightly. It uses the
underlying paths, so check clipped and filtered artwork before printing.

Divide, Trim, Merge and Crop have no older method behind them. They stop and say
why when a shape or its group has a clip, a mask or a filter, when a group has an
opacity or blend mode of its own, for pictures and for type in several colours,
and for a pattern or mesh that is sized to its shape, because it would shrink to
each piece. Shapes from different layers also stop them if one of those layers has
an opacity or blend mode of its own. For Divide and Trim the message suggests
Fracture or Flatten where those can still help.

If a command can't finish, the selection and drawing stay as they were.

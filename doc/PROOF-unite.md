# Union, Difference, Intersection and Exclusion

These four commands keep the original curves, check the outline they save and
undo in one step. Union comes first. [Difference](#difference),
[Intersection](#intersection) and [Exclusion](#exclusion) follow, and what they
have in common is in
[What goes into the outline?](#what-goes-into-the-outline)

## Union

Select the shapes and choose **Path › Union** (Ctrl++). Shapes that overlap
or share a side become one path, and the inside edge disappears. You can undo
the whole change in one step.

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

If neither method can finish, the selection and drawing stay as they were.

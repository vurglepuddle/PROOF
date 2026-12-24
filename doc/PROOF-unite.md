# Union

Select the shapes and choose **Path › Union** (Ctrl++). Shapes that overlap
or share a side become one path, and the inside edge disappears. You can undo
the whole change in one step.

Shapes that don't touch, or touch only at a point, stay separate paths. They
come back as one group. To join them later, add the shape that connects them
to the selection and choose Union again. There is no need to ungroup first,
and groups don't pile up inside each other. If you select one path that is
made of separate parts, Union takes it apart in the same way.

To turn the group back into one path, choose **Path › Combine**.

## Which colour wins?

The front shape wins, whichever one you selected first. Its fill, stroke,
opacity, blend mode, inks and overprint apply to the whole result. If the
front shape has no fill, the result has no fill either. The result takes
its place in the stack.

The path that holds the front shape keeps its name, and clones of that shape
follow it. In a group it is the path in front.

A gradient or pattern placed on the page stays put. A gradient or pattern
sized to the shape fits the bounding box of each new path.

## What goes into the outline?

- A closed path counts even without a fill. Union closes a filled open
  path with a straight line. An unfilled open line contributes no area,
  but can still set the paint if it is in front.
- Live shapes, rounded corners and path effects become ordinary paths
  using their visible outlines. Keep a copy if you want to adjust them later.
- A plain group contributes its shapes. The frontmost shape inside it
  supplies its paint if the group is in front. Text contributes outlines.
  If a group includes a picture, select just the paths you want to unite.
- Union uses the shapes themselves. If you want the outside of a thick
  stroke to become part of the shape, use **Stroke to Path** first.

## When you see a message

Union tries to keep the original curves and checks the saved outline.
For text with separate runs, nested clones, clips, masks, filters and groups with their own
appearance, it can use the older method. This also happens if the checks
fail or take more than about four seconds. The message names the object
and explains why. The older method can move curves slightly. It uses the
underlying paths, so check clipped and filtered artwork before printing.

If neither method can finish, the selection and drawing stay as they were.

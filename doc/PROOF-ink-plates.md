# Measuring process and spot plates

The ink compositor works in the document's CMYK numbers, with a separate
plane for each requested spot. The result is an estimate of the digital
ink values at the sampled pixels. It cannot predict the appearance of
white ink, varnish or another physical ink on a particular stock.

## What the numbers mean

An ordinary opaque spot fill clears the process plates underneath it.
With Overprint Fill, the same spot changes just its own plate. A 0% tint
still names the spot, so it can clear earlier paint on that plate.
For flat DeviceCMYK paint in overprint mode 1, a zero process component
leaves the plate alone. Mode 0 replaces all four process components.
Registration paints every plate. None adds neither ink nor shape.

Group opacity and a soft mask's value scale the amount of a group's paint.
A knockout uses the shape of the incoming object to remove earlier siblings
even at low opacity. Each sibling sees the group's initial backdrop. In
an isolated group this backdrop is empty. Non-isolated groups remove the
initial backdrop's contribution before applying their opacity in the parent.

`src/display/ink/ink-compositor.cpp` implements those rules for flat paint
in Normal blend mode. Callers supply the coverage of a shape after clipping
and, where available, the values of a group mask. The calculations use
premultiplied tints. `painted_colourants()` selects the channels replaced
by each operation.

## Reading a result

Read tints only where the unknown plane is zero. A profile conversion,
an absent spot plate or an unsupported paint must leave a mark there.
The mark stays even if another object later covers the same pixel. An
invalid scene or an exceeded memory, spot or depth limit returns no tile.
The default limits are 28 spots, 64 nested groups and 256 MiB of plane data.
The result does not certify coverage or enable canvas Overprint Preview.

## Checking the arithmetic

`test_ink-compositor` checks the plate values of known examples. Its
`IndependentStraightColourReference` case reads a file made with
`python testfiles/cli_tests/ink-reference.py --output FILE`. Set
`PROOF_INK_REFERENCE` to the absolute path of that file for the comparison.
Each line describes one pixel, its paints and groups and its expected six
tints. The reference keeps straight colours and alpha separately. The
Windows inks job compares 10,000 generated examples within 0.00001 per
plate. Output from a PDF interpreter needs a separate comparison.

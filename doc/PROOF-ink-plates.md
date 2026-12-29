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

## Sampling one page

In a command line, give `export-ink-plates` the name of a new folder in an
existing directory. This example selects page two at 192 pixels per inch.

```
inkscape drawing.svg --actions="export-page:2;export-dpi:192;export-ink-plates:sample"
```

The defaults are page one and 96 pixels per inch. A range, an RGB document,
an invalid CMYK setup and a folder that already exists are refused. The
action ignores `export-overwrite`. For a second run, choose a different folder.

Read `plates.xml` first. It lists the size, resolution, plate numbers and
ink names. Each numbered TIFF is an eight-bit tint plane. It looks black
at full ink and white at zero ink. File names do not depend on ink names.
A failed write can leave files without a manifest. Discard those results.

* `complete` means every sampled pixel on that page was assessed by this
  model. Thin marks can fall between samples.
* `partial` means some pixels could not be assessed. The command exits
  with status 1. Display `unknown.tif` over the result and exclude every
  white pixel from measurements. This mask has the opposite polarity from
  an ink plane.

The scene copies paint and geometry on the document thread. The renderer
can work from that copy after the document closes. It draws clipped
coverage into 256-pixel tiles, including strokes and dashes, then combines
the tints with the same plate rules as the single-pixel tests. Page output
also counts against the memory limit. Each side is limited to 16,384 pixels.

The first supported cases are ordinary paths with solid CMYK, qualified
spot inks and Registration. They include group opacity, clips, instances,
and flat overprint that the modern PDF writer can preserve. A `None`
swatch or malformed Registration can fall back to its preview colour in
PDF, so the sampler excludes these areas. It also excludes conversions,
blends other than Normal, authored knockout groups, masks, patterns,
images and text. Some exclusions use a conservative bounding box or the
whole page where reliable bounds are missing.

Classic linear and radial gradients can be sampled when all stops are
opaque process CMYK and their printed numbers agree. Each use of a
gradient has its own placement, even when it shares stops with other
objects. The sampler includes the flat ends and the curve on each side of
a gradient midpoint. It excludes hard stops, overprinting gradients,
repeating or reflected ramps, perceptual mixing and radial gradients with
a focal radius or a focus that needs moving.

`pdf-overprint-smoke.py --only samples` compares these TIFFs with the
separations Ghostscript produces from PROOF's PDF. The comparisons include
the two spot plates, a translucent group, an object-relative clip, a
second page, transformed clones, and areas that must remain unassessed.
For straight strokes in the first chart the two rasterizers can place a
boundary one pixel apart. That comparison checks the neighbourhood in
both directions. Elsewhere the assessed samples must agree within one
eight-bit step.

`ink-gradient-plates-smoke.py` compares object-relative and transformed
gradients, a dashed stroke, opacity and an off-centre focus. It probes
both sides of a tile boundary. All expected tints are checked within half
an eight-bit step plus float noise. Two points inside curved intervals
differ by four steps in Ghostscript. For these intervals the test also
evaluates the PDF functions directly, to a tolerance of 0.000001.

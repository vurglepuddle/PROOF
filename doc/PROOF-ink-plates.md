# Measuring process and spot plates

The ink compositor works in the document's CMYK numbers, with a separate
plane for each requested spot. The result is an estimate of the digital
ink values at the sampled pixels. It cannot predict the appearance of
white ink, varnish or another physical ink on a particular stock.

## Ink Coverage in the editor

In a CMYK drawing, choose **View > Ink Coverage**. PROOF starts on the
current page at 96 pixels per inch. To carry over a printer's limit, choose
**Measure coverage** in **File > Print Preflight**. The limit applies to
the four process inks together. Spot and finishing inks stay separate.

1. Enter the page number, a resolution from 1 to 1200 ppi and your
   printer's whole percentage from 1 to 400. Use 0 to skip the limit.
   All three fields take calculations such as `2 + 1`, `150ppi * 2` and
   `320% - 20`. The result must be a whole number. The percentage
   field uses percentage points, so `320% - 20` gives 300.
2. Choose **Measure** or press **Enter** in a field. Only samples strictly
   above the limit count. Increasing the resolution can reveal thin marks
   and requires more memory. **Stop** cancels the measurement.
3. Check how many pixels were left unassessed. Those areas can hide a
   higher total. **Show peak** zooms to the first measured maximum and
   briefly marks it with an outlined cyan box. The drawing, object
   selection and undo history stay intact.
4. After an edit, measure again. The window clears stale results and
   discards pending work. You can change the limit here without changing
   Preflight's check of individual colours.

The sample uses the page at its original size, without export scaling or
bleed. Check the actual PDF and the press requirements before printing.

### Reading the map

**Combined CMYK** shows the process sum. Choose a process or numbered
spot plate in **View plate** to see that ink on its own. A darker shade
means more ink. Full black on the map represents 400% for the combined
view or 100% on an individual plate. These maps show ink density. A separate
view below uses the document profile for a color comparison.

At reduced size each area shows its highest sampled value. On the
combined map red stripes flag a reading over your limit. Yellow hatching
on any plate means at least one sample could not be assessed. Red and
yellow checks mean the area includes both. The pixel readout always
refers to a single sample, so a lower number beside a warning is possible.

- Click the map to read a pixel or use the arrow keys to move one pixel.
  Hold **Shift** for ten pixels. Coordinates start at zero at the page's
  top left. Switching plates keeps the same point for comparison.
- **Home** moves the cyan box to this plate's first measured peak.
  **Enter** or a double-click zooms to the current point on the canvas.
  **Show peak** moves both the map cursor and the canvas to the peak.
- The CMYK limit and count above it always apply to the process sum.
  A spot reading appears separately when that plate is selected.

### Previewing process colors

If the drawing has an assigned CMYK profile, choose **Process colors
only** in **View plate**. This shows the four process plates together
in color. At each sample, the ink amounts are combined on the page
first. PROOF then uses the document's profile and rendering intent to
convert that CMYK result to sRGB. For instance, half-opaque black over
solid yellow, with overprint off, gives 50% yellow and 50% black.
You may see a difference from the canvas where transparency blends in RGB.

Spot inks are hidden. An overprinting spot leaves the process color
beneath it visible. A spot that knocks out all process inks shows the
profile's paper color. To inspect the spot, choose its own plate.
Yellow hatching still marks unassessed areas. Switch to **Combined
CMYK** for the red limit stripes. Both views keep the same cursor,
process peak and exact reading at the selected pixel.

The reduced color preview takes a real CMYK sample near the middle of
each cell. A small mark can disappear at this size. The density maps
retain peaks and warnings for the whole cell. For an unprofiled document
the numeric readings remain available. See [Document Properties >
Color](PROOF-document-colors.md) to check the profile assignment.
This comparison does not change the artwork, export or normal canvas.

### Gradient steps

Expand **Gradient steps** below the map to inspect up to 12 simple
gradient fills on the measured page. Each entry names the gradient and
gives its stop count and length in millimeters, measured across the bands.
Reusing one gradient at two sizes gives two entries. For each changing
ink, compare the number of bands and the widest band. Its position is the
center of the first widest band, measured from the first stop (0%) to the
last (100%). A small tint change over a large
distance or a midpoint close to one end can leave long stretches of
nearly the same color.

This is an uncalibrated estimate from the source stops at 8 bits per
ink. It counts intervals between successive interior multiples of 1/255
and includes the intervals at both ends. A stop inside a band does not
split it. A ramp can cross a threshold, touch it and turn back, or hold
one tint over a stretch. A crossing starts a new band. Touching a value
at a single point has no width. A flat stretch at a threshold counts at
the higher level. Intentional holds can therefore be the widest band.
The estimate covers the full gradient before the shape,
page edges or overlapping objects hide any part of it. Changing the
sampling resolution has no effect on these numbers.

Only opaque Classic linear fills in process CMYK qualify. Stops must
run from 0% to 100% in strictly increasing order. The estimate skips
hard edges, clipped fills, overprints, transparency groups,
strokes, repeating gradients and spot colors. The section
stays hidden when no fill qualifies. Check a print sample to judge
visible banding. The estimate does not change any color or add noise.

## Measuring a print strip

`testfiles/cli_tests/pdf-gradient-bands-smoke.py` accepts `--inkscape`, `--data-dir`,
`--dll-dir`, `--gs` and a new `--output` directory. It exports eleven opaque
100 mm strips. It reads the actual DeviceCMYK functions and their
directions from the PDF, including the pieces of a Perceptual ramp.
`bands.json` separates crossings of an assumed 8-bit ink scale at
multiples of 1/255 from jumps at the written knots. It also records the
runs on the four Ghostscript separations at 150, 300 and 600 dpi.

For example, a straight ramp from paper to 10% cyan crosses 25 interior
thresholds. Its widest interval is about 3.92 mm. With the midpoint at
70%, it crosses the same thresholds but has a first interval of about
18.89 mm. One 600 dpi run measured 3.94 and 17.91 mm respectively. The
two renderings of a 0.01 mm transition and a hard stop looked alike
at 300 dpi. Only one of the two PDF functions had a jump.

The three additional strips cross a middle stop, reverse at a threshold
and hold a constant tint. On a 100 mm ramp from paper to 20% yellow
and back, the middle band spans 1.96 mm in the model. Ghostscript
gave 1.02 mm at all three resolutions in one check. A deliberate
50 mm hold at 100% magenta measured 50.21 mm at 600 dpi.

These comparisons exercise the simple, unclipped strips at their
declared length. A renderer may sample the function differently.
The results cannot predict the screening or visible contrast of a
particular print job.

## What the numbers mean

An ordinary opaque spot fill clears the process plates underneath it.
With Overprint Fill, the same spot changes just its own plate. A 0% tint
still names the spot, so it can clear earlier paint on that plate.
For flat DeviceCMYK paint in overprint mode 1, a zero process component
leaves the plate alone. Ink Coverage uses the zeroes written by the PDF
exporter. For example, a cyan amount of 0.0000001 becomes 0.000000 in
the PDF, so the cyan underneath stays visible. The source color keeps
its original precision. Mode 0 replaces all four process components.

A nonzero PDF amount below half an 8-bit step (about 0.1961%) can give
different results depending on whether the output device rounds before
checking for zero. For mode 1, the map marks that fill or stroke as
unknown. The PDF keeps the nonzero amount. Check the separation on the
intended output device before relying on such a pale overprint.
Registration paints every plate. None adds neither ink nor shape.

Group opacity and a soft mask's value scale the amount of a group's paint.
A knockout uses the shape of the incoming object to remove earlier siblings
even at low opacity. Each sibling sees the group's initial backdrop. In
an isolated group this backdrop is empty. Non-isolated groups remove the
initial backdrop's contribution before applying their opacity in the parent.

`src/display/ink/ink-compositor.cpp` implements those rules in Normal blend
mode for flat paint and varying tints. Callers supply the coverage of a shape after clipping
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

### How much CMYK is on the page

The command reports the highest combined CMYK percentage it could
measure. It adds cyan, magenta, yellow and black at each sampled pixel
after compositing. A patch with 100% cyan, 80% magenta, 70% yellow and
50% black reads 300%. A spot overprinting that patch still leaves 300%
process ink. A spot that knocks it out leaves 0%. Check spot and finishing
plates separately. Registration at full strength marks all four process
plates and therefore reaches 400%.

In `plates.xml`, `process-coverage` gives `assessed-pixels` and
`unknown-pixels`. The first measured maximum from left to right, top to
bottom has `peak-percent`, `peak-x` and `peak-y`. Coordinates start at
(0, 0) at the upper left of the selected page, in pixels at the chosen
sample resolution. The sum is rounded once to 0.001 percentage points
before writing eight-bit TIFFs. Adding their rounded values can give a
slightly different total.

A blank measured page has a peak of zero. An entirely unassessed page
has no peak or coordinates. If only part of a page could be measured,
the unknown area might contain a higher total. A maximum is a diagnostic
reading. Check the printer's limit for the actual paper, process and job.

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
blends other than Normal, unsupported knockout groups, masks, patterns,
unsupported pictures and complex text. Some exclusions use a conservative
bounding box or the whole page where reliable bounds are missing.

The map includes simple horizontal text with opaque CMYK and spot fills.
Different words can have different inks and Overprint Fill settings.
Positioned lines, ordinary paragraph breaks and empty lines can share a
label. Each painted run needs a single solid fill.
A 0% overprinting tint can clear its own spot plate without removing the
background CMYK. A reserved process name, conflicting ink definitions
or an invalid swatch leave the text unassessed. The sampler copies the letter
outlines from the layout without converting the editable text. Letters
that overlap are painted separately. Holes remain transparent, and
a glyph edge can fall on a different pixel in a PDF viewer because of
font hinting.

Use static outline fonts with one character per glyph in order. Missing
or substituted faces, variable and colour fonts, underlines, strokes,
type on a path, flowed type and clones stay unassessed. A single
unsupported run excludes the whole text object, including any otherwise
readable spot names. The sampler allows 4,096 glyphs in up to 32 groups
of disjoint letters per object. Changing the painted run starts a new
group. The page shares a budget of 200,000 contours and segments.

For [simple knockout groups](PROOF-clip-blending.md#knockout-groups),
the top fill replaces earlier paint within its outline. The sampler
keeps the background visible through that fill and applies any group
opacity once. Adding a stroke makes the group unassessed.

Classic linear and radial gradients can mix process CMYK, spot inks and
paper when the printed values agree with the original stops. Each use
has its own placement, even when it shares stops with other objects.
The sampler matches inks by name. It interpolates the straight tints and
stop opacity separately before applying fill or stroke opacity. It
includes the flat ends and the curve on each side of a gradient midpoint.

Where stops share a position inside the ramp, the map shows the inks
on both sides. A pixel that straddles the sharp change stays unassessed.
The renderer checks the footprint of the whole pixel in gradient space,
including on a transformed ellipse. This can leave a narrow conservative
margin around the edge. A plate export with these pixels is partial.
At either end of the ramp the PDF may insert a short constant interval,
so a jump at 0% or 100% still leaves the whole paint unassessed.
**Gradient steps** continues to omit gradients with jumps.

Conflicting definitions, spot names reserved for process plates, a mix
with RGB and a process component too small to be emitted in a DeviceN
shading leave the area unknown. So do overprinting gradients,
repeating or reflected ramps, perceptual mixing and radial gradients with
a focal radius or a focus that needs moving.

For embedded pictures, the sampler reads CMYK TIFFs directly. A preview
can also carry verified CMYK, plain grey or spot samples in a separate
TIFF. PROOF checks that TIFF's binding to the preview before taking the
print values. A grey spot sample controls the amount of the named ink,
with black at the picture's assigned tint. Colour and transparency keep
their 8-bit or 16-bit precision until the final measurement.

Picture placement follows the PDF crop and fitting rules. At automatic
quality, use a resolution that puts one image pixel on one output pixel
with their edges aligned. Right-angle rotation and reflection are fine.
Explicit nearest-neighbour sampling also allows scaling. A smooth
resample, an unverified link or a conversion such as calibrated grey
leaves a gap in the readings. The checker limits each embedded source
to 16 MiB, each retained TIFF's data URI to 24 MiB and additional
decoded colour and alpha to 128 MiB per scene. It checks the budget
before decoding, allowing for ten bytes per pixel.

`ink-picture-plates-smoke.py` compares a synthetic sheet to the original
samples and the PDF, including two forms of cropping, a rotated copy
and an image spanning a tile boundary. A second sheet checks exclusions.

`pdf-overprint-smoke.py --only samples` compares these TIFFs with the
separations Ghostscript produces from PROOF's PDF. The comparisons include
the two spot plates, a translucent group, an object-relative clip, a
second page, transformed clones, and areas that must remain unassessed.
For straight strokes in the first chart the two rasterizers can place a
boundary one pixel apart. That comparison checks the neighbourhood in
both directions. Elsewhere the assessed samples must agree within one
eight-bit step.

`ink-gradient-plates-smoke.py` compares object-relative and transformed
gradients, a dashed stroke, opacity and an off-centre focus. A second
chart puts two spots in reverse plate order and checks their transitions
to paper, other inks and CMYK over a black tint. The test probes
both sides of a tile boundary. All expected tints are checked within half
an eight-bit step plus float noise. Two points inside curved intervals
differ by four steps in Ghostscript. For these intervals the test also
evaluates the PDF functions directly, to a tolerance of 0.000001.

Run `pdf-overprint-smoke.py --only letter-plates` with the same executable
and output arguments to check live letters over a coloured background.
The chart samples the centre of each pixel from a PDF rendered at three
times the resolution. It compares ink amounts and allows a one-pixel
difference in either direction at a glyph edge. A separate row checks
the unassessed regions for unsupported text, including two conflicting
swatches and an ink named Cyan. The spot chart checks 60% knockout, 20%
overprint and a 0% overprint on top of 60% of the same spot ink. The
mixed text chart checks the three paints within one label, a nested
span and a second line inheriting overprint.

A separate chart tests sharp transitions along an axis, on a diagonal,
in reverse with two spots and variable opacity, and on centred and
off-centre ellipses. It checks every pixel of each middle row against
the expected boundary mask. The 52 ink samples outside those boundaries
must agree with the PDF separations within one eight-bit step. The
refusal sheet includes jumps at both ends.

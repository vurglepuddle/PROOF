# CMYK and cut-out TIFFs, and Photoshop files

A placed TIFF is what a print shop sends when a picture will be looked at from
close up: CMYK, at full resolution, often cut out with transparency. PROOF
reads such a TIFF's pixels itself, for the screen and for print
(`src/display/tiff-pixels.h`), since 2026-10-16. Since 2026-10-17 it reads a
placed Photoshop file's merged image the same way (`src/display/psd-pixels.h`;
below, "Photoshop files"). Both land in one form, shown and printed from it
(`src/display/raster-pixels.h`).

The owner, on why it matters: "my vendors do not take TIFF, and their vendors
take TIFFs, so therefore their files have this issue. This is huge, and
important to add." And on colour: "90% of the time we want preserve numbers
(ignore linked profiles). TIFF is used when you want really juicy raster images
in an enormous resolution to be printed somewhere people will stare at them
from 10-20 cm (so we cannot cheat and use JPG). So we want to preserve as much
as possible. Most of the TIFF created were created with the same exact profile
that's used int he .AI file, but sometimes they might differ (subcontractor
brought crusty RGB TIFF we converted to the best of our ability, for example)".

## Separate inks in a PDF picture

Some PDF pictures use **DeviceN** for several inks in the same pixel.
PROOF can show their RGB preview without retaining the separate channels.
Keep the source PDF for separations. A replacement PDF made from the
preview cannot restore the original plates.

The internal reader warns once when it detects a top-level picture
with at least two distinct colourants, including a named ink outside
CMYK. It also checks indexed pictures. It ignores mask-only data,
registration and unused channels named `None`. Print Preflight can
identify the loss on the embedded PNG while the stored preview bytes
still match. A replacement image, an external link or a picture inside
a pattern does not have this guarantee.

## Grey pictures on a CMYK page

In a CMYK document a grey ramp goes from full black ink to paper. A bare
RGB ramp on the monitor can look considerably darker. PROOF previews
upright, untagged 8-bit grey TIFFs and valid retained grey samples through
the black plate. The displayed copy leaves the original pixels available
for embedding and export. A tint in a spot ink still uses that ink.
An opacity mask needs the grey values themselves. Untagged neutral RGB,
unbound preview pixels and grey TIFFs carrying their own ICC profile are
outside this conversion.

For a directly embedded TIFF or PSD with a valid grey ICC profile, the
printed page keeps the profile and levels. The editable Illustrator
picture stores just the levels. Both Illustrator writers warn once for
the affected pictures. Linked and untagged pictures are excluded.
`pdf-calibrated-grey-smoke.py --embedded-illustrator` checks the profile
bytes, the reopened levels and the grouped warning.

Directly embedded grey, RGB and CMYK TIFF or Photoshop pictures can
also lose precision. Editable Illustrator image records use eight bits
per channel. When a 16-bit source is reduced, the writer lists the
affected pictures once per colour model. Dropping an embedded RGB or
grey profile gets a separate warning. A clone and its source share
one entry. Links keep their original file. These warnings concern the
editable records, independent of the pixels in the printed PDF.
`ai-picture-loss-smoke.py` checks the sample planes and warning lists.

For a PDF picture in CalGray or a valid one-channel ICCBased space,
Poppler has already applied the calibration to its display PNG. This
includes a picture whose indexed palette uses one of these spaces.
PROOF keeps that appearance in SVG. Its private `proof:calibrated-gray`
marker is bound to the same PNG bytes as the retained samples. Replacing
the picture or retaining fresh samples clears the marker. DeviceGray,
a broken ICC fallback and a Black separation still use K paint.

**Keep an SVG working copy.** When the source supplies a valid one-channel
ICC profile, PROOF also stores its original bytes in the ICCProfile tag of
the retained TIFF. The PNG already shows the result of that profile, so the
editor applies it only once. A CalGray picture has no ICC profile to copy.
PROOF copies up to 1 MiB for one profile and up to 16 MiB across placements
in one import, including indexed palettes. A profile with inconsistent length, a different colour model
or a size outside these limits is left out. The preview and original grey
levels are still kept.

**By default, PDF and Illustrator copies** keep the grey levels for the
black plate. They omit the calibration. PROOF lists the affected pictures together in
one export warning. Reopening such a copy can change its appearance.
The six-row check in `pdf-calibrated-grey-smoke.py` measures the
change against a rendering of the input, checks the ICC bytes in the
working copy and checks every printed placement. Add
`--illustrator-copies` for the Illustrator 7 and modern warnings,
the PDF page of the modern copy and the grey samples on native reopen.

**Keep grayscale ICC profiles from PDF pictures** in Export PDF → Output
is an optional alternative for standalone PDFs. A print system can convert
profiled grey to several inks. Leave the option off for DeviceGray.
On opening a PDF, PROOF associates the preview with the complete retained
TIFF in `proof:gray-icc-for`. This detects accidental changes to the grey
levels, coverage or profile. The writer checks both parts before including
the original one-channel profile with the original 8-bit or 16-bit levels.
Only ordinary page pictures qualify. Coverage still uses DeviceGray.

The profile must have the declared size, a supported grey class and a
usable input transform. The same per-profile and total limits apply on
export. For a calibrated picture with no matching profile, including a
CalGray picture or an older working SVG without the extra record, expect
the usual DeviceGray result and grouped warning. Keep the original PDF
if you might want to import its profiles later.
`pdf-calibrated-grey-smoke.py --reprint-icc` covers a second print,
a swapped valid profile, changed samples, old records, malformed profiles,
indexed grey, straight alpha, Illustrator copies and LaTeX overlays.

For an opaque 16-bit CalGray or one-channel ICCBased picture, a raw or
plain Flate stream with normal or reversed grey levels keeps both bytes
per sample. The same profile limits apply. Scaled endpoints use the
high byte of each word with the eight-bit decoding range. Otherwise a
correct preview could hide a print ramp reduced to just 0 and 1.
`pdf-calibrated-grey-smoke.py --only-wide` checks five pairs at the two
depths, including adjacent low bits and a broken profile, through PDF
and the PDF page of an Illustrator copy.

On native Illustrator opening, the temporary view used to compare against
Poppler renders grey pictures as PDF DeviceGray. This keeps both sides of
the page check in the same space. The working canvas and PNG export use
the black-ink preview. The lightness and colour limits are unchanged.

The edges of an enlarged picture used to fade over half a source pixel.
On a grey ramp four pixels high that could make an Illustrator copy fail
its page check even with identical grey levels. Smooth drawing now samples
the outermost pixels at the edges, including their own transparency. The
visible area stays within both the fitted picture and its viewport.
`picture-edges-smoke.py` checks opaque and translucent pictures, empty
margins, cropping and nearest-neighbour sampling on one page.

The PDF writer also reads opaque grey TIFFs using the standard defaults
for SamplesPerPixel and PlanarConfiguration. A file can omit both tags.
The CLI checks in `ai-legacy-representative-smoke.py` compare the canvas
with K paint. `pdf-picture-profiles-smoke.py` checks the one-channel
samples of linked and embedded copies.

## Preserve Numbers

A CMYK picture's numbers are the document's own, as Illustrator's default CMYK
policy "Preserve Numbers (Ignore Linked Profiles)" has it:

| Where | What |
|---|---|
| Screen | Through the document's CMYK profile into sRGB, with its transparency. Without an assigned CMYK profile PROOF uses the working CMYK profile. This also applies to CMYK JPEG and Photoshop pictures. |
| PDF | Its numbers unchanged, as `DeviceCMYK` under the document's output profile, at their own depth (8 or 16 bits), Flate-compressed (lossless). Not tagged with the picture's own profile, which a RIP would convert from |
| Transparency | Straight in the image's SMask. Photoshop keeps CMYK transparency premultiplied (`ExtraSamples` 1): the inks are divided back out, so a soft edge keeps its full ink and fades by its mask |
| `.ai` import | A linked CMYK TIFF whose own profile differs from the document's is named in the notes: "1 linked CMYK picture carries a profile other than the document's (name: profile); its numbers are kept, and shown through the document's profile" |
| Pictures of an opened PDF (since 2026-12-24) | CMYK and grey samples stay beside the RGB preview and go to print. Supported pictures retain eight or sixteen bits per channel, including the soft masks described below. Duotones (`/DeviceN`) remain outside this route. Turning on "Convert Colors to sRGB" or turning off "Embed Images" disables sample retention. |
| Pictures in a spot ink (since 2026-12-25) | Opened from a PDF's `/Separation` or an `.ai`'s coloured picture, shown in the ink, printed on its plate: "Pictures in an ink" in [PROOF-spot-inks.md](PROOF-spot-inks.md) |
| `.ai` embedded CMYK pictures | Their CMYK samples, kept in `proof:samples` beside the RGB they show with, go to the PDF (while the picture is still theirs: the same size). Before, they printed as their RGB |

## Sixteen-bit grey and CMYK from PDF

For opaque embedded `/DeviceGray` and `/DeviceCMYK` pictures, PROOF can keep
all 65,536 levels of each ink. The working SVG carries a losslessly compressed
16-bit TIFF bound to the picture's display PNG. The screen uses the high
byte of each sample. A PDF export writes both bytes in PDF order, including
when two levels look identical on screen.

This applies to a separate image XObject of up to 64 MiB of decoded
samples (33,554,432 grey or 8,388,608 CMYK pixels), uncompressed or using
a single `/FlateDecode` filter without decode parameters. Each channel must
have exactly two bytes per pixel. The default Decode pair `[0 1]` keeps
the values unchanged. For each channel marked `[1 0]` PROOF subtracts
each value from 65,535 once. Zero means black for DeviceGray and no ink
for a CMYK channel. Simple matching soft masks are covered below.
Other encodings, unsupported masks, patterns and indexed colours
continue through the existing eight-bit import path. The separate
rules for calibrated greys are above.
An embedded grey picture with valid retained samples can take a named spot
at either depth. A 16-bit picture with straight alpha needs a CMYK definition.

When a 16-bit DeviceGray or DeviceCMYK image with ordinary unit-range
Decode endpoints takes the eight-bit route, its high bytes are decoded
on the eight-bit scale. Previously, solid ink could become just 1/255.
`pdf-device16-fallback-smoke.py` compares six pairs of images, including
scaled ranges and independently reversed CMYK channels.

**Keep the working SVG for further editing.** The PDF page in a modern
Illustrator copy retains the sixteen bits. The editable picture records
in both modern and Illustrator 7 copies round each level to eight bits.
Reopening the native records therefore gives an eight-bit picture.
PROOF groups the affected pictures by colour model in the export warnings.

`pdf-gray16-smoke.py --illustrator-copies` checks both byte orders,
inversion, near-black differences, the black-plate preview and the
warning. It reads the actual image streams painted in the PDF, opens
the modern copy in PROOF and checks the Illustrator 7 raster records.
`pdf-cmyk16-smoke.py --illustrator-copies` also checks independent cyan and
yellow inversion, black alone, the four ink samples on PDF reopen, the
interpolation flag and both kinds of editable picture record.

A direct ICCBased picture with a valid four-channel CMYK profile can
keep its 16-bit samples under the same stream, size and decoding limits.
The press policy stays the same. PROOF sends the resulting numbers to
DeviceCMYK without a second conversion from the picture profile. Other
unit-range endpoints and broken profiles take the corrected eight-bit
route. `pdf-cmyk16-smoke.py --only-icc` checks six pairs including a
black-only ramp, reversed components, scaled endpoints and a damaged
profile. It verifies the sample streams in both PDF and Illustrator.

An opaque 16-bit Separation picture can also name a process plate directly.
PROOF keeps Cyan, Magenta or Yellow in that channel of a CMYK picture and
Black as grey. This requires a straight Type 2 function from paper to that
plate alone in DeviceCMYK, with a unit domain, exponent one and no Range.
Normal and reversed unit endpoints work. The 64 MiB bound includes the
expanded CMYK samples. Masks, colour keys, scaled endpoints and more
complex functions keep the existing eight-bit path.
`pdf-process16-smoke.py` checks all four plates through SVG, PDF reopen,
reprint and the two parts of a modern Illustrator copy. Pass `--gs` and
the Ghostscript executable to check the actual separations too.

PROOF's editable picture record lacks an interpolation flag. When reopening
one of its own intact single-page files, PROOF can recover nearest-neighbour
sampling from the PDF. This requires one simple transparency group with
all pictures in DeviceCMYK or all in DeviceGray. Each 8-bit or 16-bit
picture may have its own straight DeviceGray soft mask with the same
dimensions and depth. Every picture and mask must use plain Flate
compression and explicitly specify `/Interpolate false`.

PROOF matches each placement to one editable picture by dimensions,
colour and coverage together, including the colour of transparent pixels.
It rounds 16-bit samples to eight bits for this check. A missing hint,
an unmatched copy or a changed pairing rules out recovery for the whole
page. The limit is 64 pictures and 16 MiB of decoded samples including
coverage on each side. The independent visual comparison still checks
the result against the PDF page, including where each picture appears.
`pdf-mask16-smoke.py --only calibrated-comparison` checks a matching
copy and eight changes, including a swap under zero coverage and a
moved placement with identical samples.

There is a separate check for 16-bit pictures in a single named spot ink
with straight 16-bit coverage. Each picture and its soft mask must specify
nearest sampling. The spot name, CMYK tint function, tint, dimensions,
rounded grey and coverage must match together, once per placement. A
missing hint or a changed plate rules out recovery for the whole page.
PROOF still compares the artwork against the PDF, including placement.
See `pdf-spot16-mask-smoke.py --only native --interpolation-controls`.

After a second native save the editable samples have eight bits. The
picture and coverage in the printed page can now use PNG prediction.
PROOF checks these bytes against the editable picture as well, including
ink hidden by zero coverage. A changed ink, tint or mask rules out the
sampling hint. Use `pdf-spot16-mask-smoke.py --only resave` to follow
both saves.

Opening the printed PDF itself also retains a partial or zero spot
tint on this predicted eight-bit pair. The reader checks for a straight
`/Decode [0 t]` on the ink, with 0 ≤ t < 1. Unscaled ink samples, tint
and coverage stay separate through the next print. Full tint needs the
usual implicit range. A reversed or offset range or any explicit mask
range disqualifies the pair. See `--only tinted-reprint` and
`spot-pictures-smoke.py --only '^spot-mask-reprint$'`.

`pdf-cmyk16-smoke.py --interpolation-controls` checks native reopening at
both depths and verifies fallback for absent, malformed or conflicting
hints, another creator, different samples, an extra off-page copy and a
moved native picture with identical samples.
Use `--no-press` as well to exercise a computer without a working CMYK
profile. For PROOF's own intact CMYK documents without a press, the
temporary comparison draws unprofiled eight-bit CMYK pictures through
Poppler's DeviceCMYK conversion using the editable picture's own samples.
It processes up to 64 MiB of CMYK. No picture is copied from the PDF
page. The working preview, retained ink levels and comparison thresholds
stay the same.
`pdf-gray16-smoke.py --interpolation-controls` checks the same reopen path
for grey, including inverted inputs, a black-only image and an ambiguous
PDF decode instruction.

## A grey, spot or CMYK picture with its own soft mask

When a PDF image and its `/SMask` have identical pixel grids, the
picture can carry its own opacity. This works for DeviceGray and for
one named ink with a straight tint from paper to a DeviceCMYK alternate.
Calibrated grey has extra checks below.
For the eight-bit route, both must have eight-bit samples, identity decoding,
no interpolation and no matte. The mask must be DeviceGray. PROOF
checks the decoded length of each plane before combining them. An
accepted pair is decoded once each. The retained TIFF keeps the grey
ink samples and straight alpha separately, including under transparent
pixels. A DeviceGray sample is already black at zero. Only a separation
tint needs to be inverted for the TIFF. The native Illustrator picture
writer can save both as editable pictures with their own transparency.

A direct DeviceCMYK picture can also carry its own straight alpha under
the same grid, sample, decoding and opacity restrictions. For CMYK, both
streams must be raw or single Flate without parameters. Their decoded
samples together must fit in 64 MiB. The retained TIFF stores all four
components, even where alpha is zero. A black-only pixel stays black-only.
`pdf-cmyk-mask-smoke.py` checks the editable records, PDF, native reopen
and reprint, plus the Illustrator 7 refusal and sixteen unsupported pairs.

A 16-bit DeviceGray or DeviceCMYK image and an aligned 16-bit DeviceGray
soft mask can use the same approach. Both must be plain image XObjects
with identity decoding, no interpolation, no matte and the same stream
and combined size restrictions as for CMYK. The SVG retains all bits of
the colour and opacity samples, including colour under fully transparent
pixels. PDF and the PDF page in an Illustrator file keep both bytes.
The editable native record is eight bits per channel and gets a depth
warning. `pdf-mask16-smoke.py` checks each plane, native reopen and the
fallback for unsupported pairs.

A CMYK ICCBased image with matching 8-bit or 16-bit coverage follows
the same rule. It needs a valid four-channel CMYK profile with unit
input ranges and either a DeviceCMYK alternate or no explicit alternate.
Colour and coverage must both use identity decoding. The press policy
for opaque pictures applies. `pdf-mask16-smoke.py --only icc` checks
the working picture, the printed values, editable Illustrator rounding
and the refusal for an Illustrator 7 copy with transparency.

**Calibrated grey** can also carry straight DeviceGray coverage at
8 or 16 bits. Both streams must be ordinary image XObjects, raw or
plain Flate without parameters, with identity decoding, matching pixel
grids, no interpolation and no matte. The decoded samples together must
fit in 64 MiB. Both must declare their colour spaces directly.

- ICCBased requires a valid one-channel grey profile, a unit input range
  and either DeviceGray or no explicit alternate.
- CalGray requires a positive white point with Y equal to one. Gamma must
  be positive if supplied. The black point must be absent or all zero.

At matching depths the SVG keeps one picture with straight alpha.
Calibration is applied to the grey preview. The retained TIFF keeps
both planes and, for ICCBased, the original profile within the limits
above. By default PDF and the PDF page of a modern Illustrator copy keep the full
DeviceGray levels and coverage. Each export lists the pictures that
lose calibration in one warning. For 16-bit sources the Illustrator
writer rounds both planes to eight bits in the editable records
and issues a separate depth warning.
Illustrator 7 export still refuses picture transparency.
`pdf-mask16-smoke.py --only calibrated` checks both depths, preview
parity, ICC bytes, printed and reopened samples, warnings and ten
pairs that must stay separate.

For a 16-bit spot with a matched soft mask, only a straight CMYK tint
from zero is eligible. See [Spot inks](PROOF-spot-inks.md) for the two
accepted functions and the checks on the five printed plates.

When only the depths differ, the SVG keeps the mask separate for plain
or calibrated grey and plain or profiled CMYK. Either the colour image
or the coverage can be the 16-bit plane. A 16-bit mask has its
own retained grey TIFF and uses the high byte for the screen preview.
The printed PDF uses the original colour samples and the original
coverage in a luminosity mask. Editable Illustrator export still refuses
the separate mask. Use `pdf-mask16-smoke.py --only mixed` for 16-bit
colour or `--only coverage` for a 16-bit mask. Both check the association
between image and mask and compare interior pixels.

On reopening that PDF, PROOF keeps the visible picture’s own print
samples even inside a masked group. It can also recover the low byte of
16-bit coverage from a separate plain DeviceGray image in an isolated
luminosity group. This requires identity decoding, no interpolation
or transfer function, and a non-knockout group in DeviceGray or
DeviceRGB. Other mask artwork keeps its preview. A spot used only
to make a mask stays out of the preflight list of source spot inks.
Use `pdf-mask16-smoke.py --only mask-reprint` to compare the original
and second PDF and `--only mask-guards` to check the exclusions.
Explicit conversion to sRGB still discards retained ink samples.

`--only icc-mixed` checks both combinations with a CMYK profile against
the same ink amounts in DeviceCMYK.
`--only calibrated-mixed` checks both combinations for ICCBased grey
and CalGray against the original levels in DeviceGray. The calibration
warning names only the pictures. The masks remain neutral coverage.

A separate case is using a calibrated picture as the artwork inside an
SVG luminosity mask. PDF uses the displayed colour and alpha to calculate
visibility, as the canvas does. Only visible art prints with the original
grey ink levels and the warning about omitted calibration.
`pdf-mask16-smoke.py --only calibrated-luminosity` with `--pdftocairo`
checks both uses and samples 192 points across four masks.

A retained picture in a spot ink also uses its displayed colour inside
a luminosity mask. The mask controls visibility without adding a
named plate. The same picture in visible artwork keeps its ink,
tint and 16-bit samples. `pdf-spot16-mask-smoke.py --only luminosity`
with `--pdftocairo` compares the rendered lightness and checks the
PDF colour spaces. Add `--gs` to check the spot plate itself.

A CMYK picture inside a luminosity mask uses its colours through the
current press. A lone picture in a mask uses the same brightness weights
as the canvas. When several objects can blend, the PDF retains their
display colours for compositing. Visible copies keep the original
printing samples and their separate alpha. `pdf-mask16-smoke.py --only
cmyk-luminosity` with `--pdftocairo` checks the levels and coverage for
DeviceCMYK and ICCBased CMYK at 8 and 16 bits.

The PDF nonstroking opacity (`/ca`) stays on the picture as object
opacity. It scales the result even when the image has no mask. A
half-opaque image behind a 50% mask prints at 25% coverage. The stored
samples and mask still have their original levels. A transparency
group's own opacity applies once to the group.

Unsupported pairs keep the separate SVG mask and the existing native
writer limits. These include different grids, nonlinear tints, explicit
function ranges, nested masks, process and registration plates and
short or overlong streams. Indexed grey, broken ICC profiles and calibrated
grey with reversed or scaled decoding also keep a separate mask.
Exact retention requires embedded images with conversion to sRGB
turned off. It stays out of patterns and mask groups.
`spot-pictures-smoke.py --only '^soft-mask' --jobs 1` runs just the
masked cases serially, with the same path arguments as the other cases.
The `soft-mask-gray` control checks all 20,000 grey levels and alpha
values after import, in the PDF, on the Illustrator page, after native
reopen and in a second PDF. It also compares the four process plates.
`--only '^picture-opacity'` checks ordinary and masked images, including
a picture inside a transparency group.

## Colour keys

A picture cut out by a **colour key** in a PDF now opens as the PDF means it. Before 2026-12-24 the wrong
pixels were transparent, often all of them.

Each component has an inclusive range in the original samples, before
`Decode`. The image reader now compares all 16 bits before reducing a
sample for display. Two neighbouring levels can therefore have the same
display colour and different transparency. An invalid key gives a syntax
warning and leaves the image visible. `pdf-colour-key-smoke.py` checks
grey, RGB and CMYK, both ends of a range, other depths and malformed
arrays against the actual pixels in the preview and the printed PDF.

## What it was before (measured 2026-10-16)

- **Screen**: gdk-pixbuf's TIFF loader turned CMYK into RGB by plain
  arithmetic, without the profile, and dropped the transparency: cut-outs
  stood on opaque white boxes, paler than the page.
- **PDF**: CapyPDF's own TIFF reader gave every pixel the first pixel's alpha
  (`separate_tif_alpha` in `src/3rdparty/capypdf/src/imagefileops.cpp`, line
  260: `image.pixels[num_color_channels]` where `image.pixels[i +
  num_color_channels]` is meant). A cut-out's corner is transparent, so its
  whole SMask was zero and **the picture vanished from the PDF**, RGB cut-outs
  too. The premultiplied inks went out as they were, and the TIFF's own
  profile was attached (`ICCBased`). PROOF now hands CapyPDF the pixels itself
  (`Document::add_tiff` in `pdfoutput/build-document.cpp`); the submodule is
  unchanged. The fault is recorded here and not reported upstream: CapyPDF
  doesn't accept contributions made with an AI's help (the owner checked,
  2026-10-16).
- **`.ai` import**: a file with such links was compared with its page through
  the screen's loader, so it fell back. One of the collaborator's files,
  seven Photoshop 26.5 CMYK TIFFs with premultiplied transparency and an
  embedded profile, went from 33.4% different to 0.00%.

## CapyPDF's alpha fault, for whoever updates the submodule

As of CapyPDF `master` at `5504541` (2026-10-12), `separate_tif_alpha` in
`src/imagefileops.cpp` (line 260) takes every pixel's alpha from the first
pixel:

```cpp
image.alpha.push_back(image.pixels[num_color_channels]);       // as it is
image.alpha.push_back(image.pixels[i + num_color_channels]);   // as meant
```

Gray, RGB and CMYK TIFFs with alpha all go through it. It also passes
associated alpha (`ExtraSamples` 1, which Photoshop writes for CMYK cut-outs)
on with its colour premultiplied, where a PDF wants straight colour beside its
SMask. `Document::add_tiff` avoids both by reading the TIFF itself
(`display/tiff-pixels.*`) and handing CapyPDF the pixels. After an update of
the submodule, keep that path until both are fixed there: the TIFF export
smoke (`tiff-export-smoke.py`) fails if a cut-out TIFF vanishes or its edges
lighten.

## Photoshop files (2026-10-17)

The owner, on linked Photoshop files: "yes, they use photoshop more than me,
unsurprising." Nothing in PROOF read them before: the picture loader has no
Photoshop reader, so an `.ai` that linked one fell back to its page ("a linked
file is of a kind PROOF can't show yet"), and an SVG showed a broken picture.

Illustrator shows and prints the merged image Photoshop saves beside the
layers ("Maximize Compatibility", on by default). PROOF reads that image:

- Gray, RGB and CMYK, 8 or 16 bits a channel, `.psd` and `.psb`, uncompressed or
  RLE (PackBits), as Photoshop writes the merged image.
- CMYK is kept inverted in the file (255 is no ink) and read as inks, which
  then follow Preserve Numbers like a TIFF's.
- The transparency is the first extra channel when the file says so: a
  negative layer count (in the layer information, or in its `Lr16`/`Lr32`
  block at 16 and 32 bits). Other extra channels are left out.
- Photoshop mattes the merged image against white where it isn't opaque. In
  CMYK that is the ink scaled by the transparency, as in a premultiplied TIFF;
  in RGB and gray, the distance from white. Divided back out, straight.
- Its own profile (image resource 1039) for the note at `.ai` import.

Measured on the collaborator's five linked Photoshop files (2026-10-17, copies):
all CMYK, 8 bits, a transparency channel ("Transparency", "Trasparenza"),
merged image saved, RLE; two with an embedded profile, three without. Where a
pixel is clear, every channel holds 255; on soft edges the ink divided by the
transparency matches the solid ink beside it. An `.ai` exported to PDF holds
each at full size as `DeviceCMYK` with its SMask; against a decoder written
apart from PROOF's, every opaque pixel's inks equal the file's (5.7 million
pixels in the three of one file), the SMask equals its transparency, and the
edges unmatted match.

Not read, and said so when an `.ai` links one: a file saved without its merged
image ("it was saved without its merged image (Photoshop's Maximize
Compatibility)"), bitmap, indexed, duotone, Lab and multichannel files, 32-bit
channels, a merged image compressed with ZIP.

## What is read

Gray, RGB and CMYK (`Photometric` 1, 2, 5 with the CMYK ink set), 8 or 16 bits
a sample, unsigned, in strips or tiles, with any compression libtiff reads.
PROOF reads interleaved pixels and upright pictures stored one plane per
channel (Photoshop's “Per Channel”). The first extra sample marked as
alpha supplies the transparency. Other extra channels such as spot
channels and saved selections are counted and left out.

For upright pictures, display and print use the same straight samples,
including the edges of untagged RGB and gray cutouts. Each strip or tile
is decoded into the output colours or alpha without a second whole
interleaved image. An incomplete plane, unsupported separate-plane layout
or BigTIFF is an export error. A link to an unreadable file also raises
an error. The existing missing-link policy still applies to absent files.

### Extra channels in placed TIFF and Photoshop pictures

Print Preflight identifies pictures with extra channels, including repeated
placements. Check the source before printing. Extra channels can store spot
inks or saved selections. PROOF cannot determine their purpose from the
channel count. It never assigns an unmarked channel to transparency.

Where the main colours and marked transparency can be read, a partial PDF
can keep those and reports the omitted channels as an error. A TIFF with
an explicitly different ink set cannot be represented as CMYK. It is left
off the page with an error. A rejected editable Illustrator save leaves
the previous file intact. Retained print samples with extra planes are
invalid, even when the thumbnail and dimensions still match.

`pdf-picture-channels-smoke.py` builds marked cutouts, unnamed extra
channels and a five-ink TIFF with a zero coating. It checks linked and
embedded pictures, the PDF masks, both report locations, repeated links
and an existing destination on a failed save.

For an upright RGB TIFF with 16 bits per channel and no extra samples,
PROOF supplies the full pixel data to both the PDF writer and the PDF
page of a native Illustrator save. This works for links and embedded
pictures, with or without an RGB profile. For 8-bit RGB in separate
planes the writer also uses the assembled samples directly.
`pdf-rgb16-tiff-smoke.py` checks the words, profile and straight alpha
against the input and checks refusals for unsupported files. Run it and
`pdf-picture-channels-smoke.py` with `--separate` to check the planar
versions, including the PDF page in an editable Illustrator file.

For linked and embedded 16-bit PNGs, the print PDF and the PDF page in
an Illustrator save keep the full gray or RGB samples and the picture’s
profile. Straight alpha stays in a separate 16-bit mask. A transparency
key must match every bit of the pixel to make it transparent.
Gray PNGs at 1, 2 or 4 bits expand across the full range from black to
white. The same mask rule applies to those grays and to 8-bit gray or RGB.
An untagged black and white palette prints at one bit per pixel, whichever
entry comes first. A two-colour palette keeps its colours. Entries past the
end of the transparency table are opaque. `pdf-png-depth-smoke.py`
compares the colour and mask bytes with the input, including widths that
end partway through a byte.

Repeated links to the same picture can use different sampling. In PDF,
nearest neighbour, smooth and automatic each need a distinct image.
Matching placements still share one. `pdf-png-depth-smoke.py --only-interpolation`
checks a linked PNG with transparency and a CMYK TIFF, including the
samples under transparent pixels.

## Limits

- A Photoshop file shows its merged image only: not its layers, so not a layer
  comp or layer visibility chosen in Illustrator's placement options.
- Tagged RGB and gray Photoshop pictures keep their profiles in PDF and use
  them for display. This also applies to TIFF with transparency.
- At `.ai` import a linked Photoshop file is read whole to check that its
  merged image can be read, then again to show it.
- Extra TIFF or Photoshop channels cannot make spot plates. Preflight and export report them.
- Separate planes requiring an orientation transform, 32-bit or
  floating-point samples and BigTIFF aren't read here.
- PDF and native Illustrator export also report pictures made for another
  press, once per different profile. A CMYK JPEG keeps its compressed data
  and prints in DeviceCMYK.

## Checks

- `testfiles/src/tiff-pixels-test.cpp` (`test_tiff-pixels`, 11): premultiplied
  CMYK read straight, 16-bit tiled CMYK exact, extra channels left out, RGB and
  gray with transparency, other kinds refused, the screen through the given
  profile and not the picture's own, and a pixbuf with its transparency.
  Separate planes match interleaved samples across partial tiles and strips.
  The cutout checks cover 8- and 16-bit alpha in both layouts.
  With Coated GRACoL 2006 and Coated FOGRA39 installed, the placement
  check keeps a drawing open through a change of press, Undo and Redo.
  The linked and embedded cutouts must match the assigned profile at
  every pixel, with their original references and bytes unchanged.
- `testfiles/cli_tests/tiff-export-smoke.py` (60 checks, in
  `tools\run-focused-suites.ps1`): linked, as data and as kept samples, 8 and
  16 bits, with and without a profile, an RGB cut-out; `DeviceCMYK`, the
  numbers, an edge's full ink, the SMask, and the printed page and the canvas
  where the picture is and where it isn't.
- `AiNativeImportTest.ALinkedCmykTiffWithAnotherProfileIsNamedAndKeepsItsNumbers`.
- `testfiles/src/psd-pixels-test.cpp` (`test_psd-pixels`, 6; files built by
  `testfiles/src/psd-fixture.h`): CMYK with transparency unmatted, raw and RLE;
  a 16-bit RGB `.psb` with its layers in `Lr16`; its profile kept and extra
  channels left out, and no transparency without the mark; the kinds not read
  say why; a pixbuf through the document's profile with its transparency; RGB
  and gray as their values.
- The TIFF export smoke's Photoshop cases (31 of its 91 checks): CMYK matted
  (RLE), 16-bit CMYK with its layers in `Lr16`, an RGB cut-out.
- `AiNativeImportTest.ALinkedPhotoshopFileShowsItsMergedImage`: shown, and one
  saved without its merged image refused with the reason.

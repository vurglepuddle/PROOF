# PROOF spot inks

Spot inks (Pantone, RAL, Oracal, CutContour and the like) are named inks in a
PROOF document, not flattened colours. First slice: 2026-10-02.

## What works now

- **Opening `.ai` and PDF files keeps spot inks.** Each ink becomes a document
  swatch with its exact name. Objects link to it, so they stay linked. Tints keep
  their percentage, so "PANTONE 185 C 30%" is its own swatch. Previously every
  spot ink became a plain RGB colour.
- **The definition matches the source.** Illustrator defines Pantone inks in Lab,
  and PROOF keeps that Lab value. Inks from RGB libraries (RAL) keep their RGB
  values, and inks defined in CMYK stay CMYK. Unusual definitions fall back to
  CMYK.
- **`.ase` swatch libraries keep the spot flag.** Pantone, RAL and Oracal entries
  saved as spot swatches stay spot. Clicking one applies it as a linked spot ink
  and adds it to the document's swatches on first use.
- **`.acb` colour books** (Photoshop's Pantone books) are spot books when the book
  says so (`spflspot`). Every colour in them is then a spot ink.
- Spot swatches show **Illustrator's spot marker**, a white corner triangle with
  a dot, in the palette bar and the Swatches panel.
- **`.ai` swatch libraries open as palettes** (2026-10-03). Put them in the
  palettes folder, or use the Swatches panel's open button. You get Illustrator's
  swatch order and groups, global colours as plain colours, and spot inks with
  their Lab or RGB definitions. Tint swatches ("PANTONE 2004 CP 50%") apply at
  their tint. Registration, gradient and pattern swatches are skipped.
- **Editing a spot swatch edits its ink** (2026-10-03). Change its colour in Fill
  & Stroke or the Properties panel, and the ink's definition changes; all its
  tint swatches follow. Editing a tint swatch works out the full-strength ink
  for you. The definition keeps its colour space, so a Lab Pantone nudged in an
  RGB picker stays Lab. Renaming renames the ink on all its swatches, keeping
  "NN%" on tints.
- **The swatch editor has a "Spot ink" switch**, Illustrator's Colour Type:
  Spot/Process. Turn it on to make your own inks (CutContour, white, varnish),
  or off to make an ink an ordinary colour. A short line says which ink, tint
  and colour space you are editing.

- **PDF output prints each ink on its own plate** (2026-10-24). Every spot ink
  is a PDF `/Separation` with the ink's name, painted at its tint: fills, strokes,
  type, patterns, translucent groups, and the page of a native `.ai`. Its
  alternate, what a proof without the ink shows, is the ink as the document prints
  colour: in a CMYK document its CMYK in the document's own ICC profile (a CMYK
  ink's numbers times the tint; a Lab or RGB ink converted as the canvas converts
  it), so pages look as they did; in an RGB document a CMYK ink keeps its numbers
  and the others are RGB. See "PDF plates" below.
- **A picture in a spot ink stays in it** (2026-12-25): a grey picture coloured
  with a Pantone in Illustrator, or a picture in a PDF's `/Separation`. It shows in
  the ink, goes to its plate, and is saved in it in `.ai`. See "Pictures in an ink".

Not yet:
- **Gradients with ink stops in PDF** still blend as process colour (a shading
  with a Separation or DeviceN space is later work). An ink whose name isn't ASCII,
  or is `None`, is drawn in its display colour without a plate, with a warning.
- **Choosing a new tint of a spot ink from a slider.**

## How a spot ink is stored

A spot ink is an ordinary solid Inkscape swatch, a single-stop `linearGradient`
with `inkscape:swatch="solid"`, with three attributes in the PROOF namespace
(`xmlns:proof="urn:x-proof:document:1"`, provisional):

This is a real one, imported from `Giant File.ai`:

```xml
<linearGradient id="ink-pantone-475-c-t35" inkscape:swatch="solid"
                inkscape:label="PANTONE 475 C 35%"
                proof:ink="PANTONE 475 C"
                proof:ink-alternate="lab(85.882 10 19)"
                proof:ink-tint="0.35">
  <stop offset="0" style="stop-color:lab(95.059 3.5 6.65);stop-opacity:1"/>
</linearGradient>
```

| Attribute | Meaning |
|---|---|
| `proof:ink` | The exact ink name. Separations and the native `.ai` `x`/`Xx` operators use this string. |
| `proof:ink-alternate` | The full-strength appearance, in the space the source used. |
| `proof:ink-tint` | 0–1; absent means 1. Each tint is its own self-contained swatch, so copy-paste between documents cannot orphan it. |
| stop colour | The tinted alternate. Stock Inkscape and browsers render it correctly without knowing about spot inks. |

**Tint display.** CMYK inks scale with the tint. Lab, RGB and Gray blend toward
paper white, which is the PDF Separation convention: tint 0 is
`lab(100 0 0)`, as Illustrator writes it. Code: `src/spot-ink.{h,cpp}`.

Objects use `fill:url(#ink-…)`. Two sources may define the same name
differently. Each definition then gets its own swatch with a numbered id. Both
share `proof:ink`, so they print on one plate. Reconciling the two definitions
is a future UI step.

## Where it happens

| Source | Code | Behaviour |
|---|---|---|
| PDF / PDF-based `.ai` | `extension/internal/pdfinput/svg-builder.cpp`, `_convertSeparation` | Separation colours: ink name, alternate from the PDF tint function evaluated at 1, and tint rounded to 4 decimals (Poppler gives 16-bit fractions). It looks through `ICCBased` alternates to the profile's data space, because Illustrator wraps every ink definition in an ICC profile: Lab for Pantone, the document RGB profile for RGB libraries such as RAL. Lab, RGB, CMYK and Gray values are kept as the library defined them. `/None` paints nothing. Fill and stroke link the swatch; gradient stops get the tinted colour. The import option "convert colours" still converts everything as before. |
| `.ase` | `ui/dialog/global-palettes.cpp` | Type 1 (spot) becomes `PaletteFileData::SpotColor`. Types 0 (global) and 2 (normal) stay plain colours. Lab entries store L as 0–1 but a/b as real values. Inkscape passed a/b through unscaled, which scrambled every Lab `.ase` (ORACAL white showed as cyan). Fixed 2026-10-02. |
| `.acb` | same | A trailing `spflspot` marks the whole book as spot. |
| `.ai` swatch library | `extension/internal/pdfinput/ai-private-data.cpp`, `ui/dialog/ai-palette.cpp` | Poppler finds page 1's `PieceInfo/Illustrator/Private` streams, which are decompressed (AI24 Zstandard or AI12 zlib, bounded) only as far as `%AI5_EndPalette`. Illustrator 8 PostScript files are read directly. The palette section is tokenised, never executed: `k`/`g`/`Xa` process colours, `Xk` global colours, `Xx` spot inks (type 0 CMYK, 1 RGB, 2 Lab; the tint operand is inverted), `Pg` groups. For `%AI17` versioned blocks only the current branch is used. Names may be UTF-16, UTF-8 or Windows-1252. |
| Palette click | `ui/dialog/color-item.cpp` | Spot entries call `SpotInk::ensure()` and apply `url(#id)`. A spot marker is drawn for palette spot entries and for document swatches carrying `proof:ink`. |

## Evidence

- `test_spot-ink`: 17/17 tests (2026-10-03). The first eight cover id stems, CMYK and Lab tint maths, swatch reuse
  and tint separation, same-name conflicts, a save-and-reload round trip with
  the namespace, and hand-built `.ase` and `.acb` files. Later tests add the
  ORACAL Lab `.ase` case, `.ai` swatch libraries, inverse tint maths,
  editing a tint redefining the whole ink (other inks untouched),
  definition-space preservation, rename with tint labels, and the Spot/Process
  switch. The editing tests drive the same functions the editors call.
- Real files imported with the built PROOF (`tools/check-spot-import.py`;
  workspace `artifacts/spot-import-check-2.txt`):
  - **Spike file:** `CutContour` plus `PROOF Spot Red` at 100% and 30%.
  - **Pantone.ai:** 4 Pantone inks with Illustrator's Lab values, exactly
    (`PANTONE 2004 CP` = `lab(87.843 0 59)`).
  - **Giant File:** 18 inks, 3,198 linked paints, real tints (`PANTONE 1915 C`
    20%, `PANTONE 475 C` 35%), and `PANTONE 367 CVC` correctly kept as its CMYK
    definition.
  - **Typical.ai:** no spot inks, so nothing was created.
- Screen colours of the imported Pantone squares match Poppler's rendering of
  the original to within 1/255 per channel.
- The spot marker was checked in a screenshot of the running build. The
  palette-click path is covered by the swatch-module tests but **has not yet
  been clicked through in the GUI**.

**`.ai` swatch libraries:** `AiPaletteTest` (3 tests) uses records modelled
on Illustrator 29 output and generated Zstandard and zlib fixtures
(`tools/make-ai-swatch-fixtures.py`). Against Illustrator 29.2.1's own Swatches
panel, read through COM (`tools/illustrator-swatch-list.ps1`):

| File | Swatches | Order | Spot flags | Groups | CMYK values |
|---|---|---|---|---|---|
| `KZ_Colors.ai` | 11/11 | same | same | same | identical |
| `Difficult_Spot.ai` | 104/104 | same | 31/31 | same | identical, up to 3-decimal rounding |

The only swatches PROOF leaves out are gradients and patterns. Illustrator does
not open the generated fixtures, because they hold only a palette. Writing `.ai`
swatch files that Illustrator opens is future writer work.

## Known gaps, in suggested order

1. Editing is now ink-aware through the swatch functions every editor calls
   (`sp_change_swatch_color`, `sp_rename_swatch`). It is still possible to
   change a swatch's stop directly with the Gradient tool, which bypasses this,
   so the export should treat `proof:ink-alternate` as authoritative. The
   Swatches panel's right-click "Edit…" still opens Fill & Stroke or the
   Gradient tool rather than a dedicated ink dialog.
2. **Export.** CapyPDF PDF output writes Separation colour spaces from these
   swatches since 2026-10-24 (below), except in gradient stops. The native `.ai`
   writer writes them too (`x`/`Xx`, the tint taken from 1; Lab and RGB
   definitions in its modern form since 2026-10-21). Cairo output can only use
   the display colour.
3. **DeviceN** (several inks mixed in one colour, e.g. in Giant File) still
   falls back to CMYK, with the importer warning. The registration ink `/All` is
   currently just a spot named "All".
4. **Overprint** from PDF graphics states is not imported. SVG has no property
   for it yet. The CutContour workflow needs it.
5. Tint picking in the UI, and Illustrator-style global process swatches (ASE
   type 0) as linked swatches.

## Pictures in an ink (2026-12-25)

An `<image>` can be printed in an ink. It carries the three attributes of an ink's
swatch (`proof:ink`, `proof:ink-alternate`, `proof:ink-tint`), and beside the RGB
PNG it shows with it keeps a grey TIFF of what prints (`proof:samples`): black is
the ink at the tint, white is paper, the way Illustrator keeps one. The checksum
that ties the samples to the PNG ends in `-ink` then, so a version of PROOF that
knows no ink takes them for another picture's instead of printing them black.

| Where | What happens |
|---|---|
| PDF `/Separation` picture | Kept, also through a palette, a `Decode` array, 1 to 8 bits, a soft mask or a colour key. The ink gets its swatch. `/Black` is an ordinary grey picture, `/Cyan`, `/Magenta` and `/Yellow` a CMYK one with that one channel |
| `.ai`, a grey picture coloured with a paint (`XC`) | An ink: as above. A process colour: a CMYK (RGB) picture of that colour's numbers, scaled by how dark the picture is. `[Registration]` isn't read, and the file opens from its PDF page: Illustrator prints such a picture on the black plate only |
| Screen | Every grey as a swatch of that tint shows (a Lab ink in a CMYK document through the press profile), drawn anew when the ink or the profile changes |
| PDF output | One `/Separation` image on the ink's own plate, with its soft mask. CapyPDF knows only grey, RGB and CMYK pictures, so an empty form stands in for it until the file is written and is replaced in the same update as placed PDF pages (`pdfoutput/placed-pages.cpp`) |
| `.ai` | A grey picture coloured with the ink, as Illustrator 29.2.1 writes it. Not in Registration, in an opacity mask, or in version 7's format: those are refused by name |
| Renaming or redefining the ink | Pictures and gradient stops in it follow (stops didn't before) |
| In an opacity mask | By its lightness on the screen, as any paint there |

Not yet: colouring a grey picture by applying a swatch, a picture in several inks,
and showing which ink a selected picture is in.

Checks: `testfiles/cli_tests/spot-pictures-smoke.py`, 14 controls. Beside each picture are
squares painted with the same amounts of the ink; the two must look the same on the screen and lie
on the same plates in the same amounts (`tiffsep`, within one level of 255), from the PDF
PROOF writes and from the one it writes of the `.ai` saved in between. Illustrator 29.2.1 opened
one `.ai` with seven of them (CMYK, Lab and RGB inks, tints, transparency, a turned one, an
accented name) as pictures in those inks, and the plates of the PDF it saved were PROOF's within
one level of 255. Two of the owner's files with pictures in a Lab-defined ink, which had opened from
their PDF page for this reason, now open from their own art, the pictures on the plate as in
Illustrator's page.

## PDF plates (2026-10-24)

`Document::get_paint` (`pdfoutput/build-styles.cpp`) gives a spot swatch, outside
an opacity mask's rendering pass, a Separation from `Document::spot_plate`: one per
ink name, made when the ink is first used, painted at the swatch's tint. A second
definition under one name warns and uses the first plate (a name is a plate).
Registration keeps its own `/All` plate as before.

The tint transform is a calculator (Type 4) function, the only kind CapyPDF takes
for a Separation. It runs from paper at 0 to the ink at 1 through the colour the
ink shows at each tint (`SpotInk::display_color`), as the document prints colour:

| Document | Ink | Alternate |
|---|---|---|
| CMYK with its own profile | any | The profile's ICC space: a CMYK ink's numbers times the tint; a Lab or RGB ink converted into the document's CMYK as the canvas converts paint (`DocumentColors::interpret`, then the profile) |
| CMYK without one | any | DeviceCMYK, the same numbers (through the working CMYK) |
| RGB | CMYK | DeviceCMYK, the ink's numbers times the tint |
| RGB | Lab, RGB | DeviceRGB, from paper white to the ink |

A straight scale is one line; a converted ink is 33 samples joined by straight
pieces, found by halving the range, so the deepest procedure is five tests down.
CapyPDF's C API takes only device alternates; PROOF's overlay
(`3rdparty/capypdf-compat.cmake`) adds `PdfDocument::create_icc_separation`, and
`capypdf::proof::add_icc_separation` calls it. The ICC alternate draws as the
document's process CMYK does (`get_color` paints that in the same space), so a page
looks as it did when inks were painted as their display colour. CapyPDF's text
object aborted on a Separation set inside a text block (a later run in an ink, or
an ink stroke); the overlay sets it there as the draw context does on a path.

Checks (`testfiles/cli_tests/pdf-spot-plates-smoke.py`, 21): plates and Registration,
alternates and functions in both modes, every tint used, type on its plate and a
later run's ink and stroke inside one text block, the page within one level of the
output before plates at 14 probes, a mask's luminosity, the native `.ai` page with
the same plates reopening natively, and Ghostscript's `tiffsep` putting each ink on
its own plate at its tint and none of it on the process plates. Illustrator 29.2.1
opens the `.ai` page of that control (as PDF 1.7, its private data removed) with
the three inks and Registration as spot swatches, CMYK-defined, every object at its
tint. Thirty-two copied documents with CMYK, Lab and RGB inks, tints and
transparency keep their import, writer, complete-save page counts and both gate
measures from the v1 qualification; 31 of their saved pages carry ink plates, and
the other's inks are all in a hidden layer.

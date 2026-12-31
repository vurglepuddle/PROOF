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
- **Assign a spot to one stop.** Pick a Classic gradient stop with the
  Gradient tool or in **Fill and Stroke**, then click a spot swatch.
  Shift-click still sets the object's stroke.
- **Read the ink and its tint** in the gradient editor for the focused stop
  and in Object Attributes for a selected picture. The label is selectable
  text and clears when the selection has no ink or the picture data is stale.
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
  colour. In a CMYK document the alternate uses the press numbers (a CMYK
  ink's numbers times the tint, a Lab or RGB ink converted to CMYK).
  In an RGB document a CMYK ink keeps its numbers
  and the others are RGB. See "PDF plates" below.
- **Classic gradients can print in spot inks.** One ink can fade to paper or
  another tint of itself. In CMYK it can also blend into a different ink or
  a process colour. In RGB a linear or radial fill with opaque stops
  can mix one ink with process colour. Other mixed RGB gradients print in
  process colour and the export report names the inks that lost their
  plates. This fallback also applies above 32 channels in one ramp,
  counting the process plates it uses, or if a spot bears a process
  plate name (Cyan, Magenta, Yellow or Black). If one stop has an
  unreadable ink definition and the others can still print on their
  plates, the warning names only the affected ink. A deliberate change
  to process colour does not trigger it. Neither do invisible shape
  fills and strokes. A zero-width hairline can still print.
- **A picture in a spot ink stays in it** (2026-12-25): a grey picture coloured
  with a Pantone in Illustrator, or a picture in a PDF's `/Separation`. It shows in
  the ink, goes to its plate, and is saved in it in `.ai`. See "Pictures in an ink".

An ink named `None` cannot have a plate. Accents and non-Latin names are supported.

## Compare a solid spot with process CMYK

Choose **View > Solid Spot Color Preview**. The choice belongs to one
view of the drawing. The window title identifies either comparison.
Use **Normal** to go back to the usual canvas.

- **Ink Definition** shows the Lab or RGB colour of the ink at the
  chosen tint.
- **Process CMYK** converts the full ink to CMYK, then scales all four
  channels by the tint. A half tint uses half the solid's cyan, magenta,
  yellow and black. This can look different from converting the Lab
  colour of the half tint.

Use **View > Duplicate Window** to see the same drawing twice. Choose
**Ink Definition** in one view and **Process CMYK** in the other. A saturated
colour that the process inks can't reproduce may look duller in the
second view. Normal artwork in a CMYK document can already look close
to that view.

The comparison uses the document's CMYK profile when assigned, otherwise
the working CMYK setup. With no press profile the device conversion is an
approximation. The result is a simulation. The ink supplier may recommend
a different process recipe.

This option applies to solid Lab and RGB spot swatches on fills and
strokes, including copies and type. CMYK definitions already have process
values. Gradients, patterns, pictures, masks and Registration keep their
usual rendering. The swatches, Undo history and exported plates stay
unchanged. Converting an ink in the swatch editor is a separate edit.

The `SolidSpotViewsCompareDefinitionAndPressWithoutEditing` case in
`test_spot-ink` renders two views and another document. For the PDF
comparison, build that target beside the editor and run
`testfiles/cli_tests/spot-swatch-view-smoke.py` with `--inkscape`,
`--dll-dir`, `--data-dir`, `--gs` and a fresh `--output` directory.
It compares every pixel on all five separations in the three modes.

## Names an ink can be given

An ink's plate goes by its exact name, and the name field renames the ink with
each key. Some names would move artwork to another plate, so the ink doesn't
take them. The field keeps what you typed, and a note below it gives the reason
and the ink's current name. You can type on: "Black" is refused on the way to
"Blackcurrant", and the rest of the word is accepted. If you leave the field at
a refused name, it shows the ink's current name again.

| Name typed | What happens |
|---|---|
| Only spaces or invisible characters | Refused |
| Invalid UTF-8 or ASCII control characters | Refused |
| `All`, `[Registration]` | Refused. `All` prints on every plate, and an ink called `[Registration]` would only look as if it did |
| `None` | Refused |
| `Cyan`, `Magenta`, `Yellow`, `Black` | Refused. These are process plates |
| Another ink's name, with a different definition | Refused |
| Another ink's name, with the same definition | **Combine inks** below the note makes them one ink in one undo step when their print settings permit it |

Combining checks the full range of colours on both plates, using the same
tolerance as PDF export. When one name covers two conflicting definitions,
give one of them an unused name before combining the matching inks.
If an ink has a separate plate record, renaming
the entire ink to an unused name carries its role, laydown and density with
it. The editor refuses to combine or split that record, or to move duplicate
or conflicting records.

Changing the colour of a tint also updates its plate's full-strength
colour. For example, setting a 50% tint to 50% cyan makes the full ink
100% cyan. Its finishing role, laydown and density stay the same.
One Undo restores both colours. Duplicate or conflicting plate records
block the change before any swatches or linked stops are altered.
The Swatches panel explains the conflict beside the picker. Check
the plate settings in XML Editor and select the swatch again after
fixing the record. Only the colour picker is locked by this warning.

Only exact names count. `black`, `Black ` with a space and `BLACK` are names
like any other. **Spot ink** checks a swatch's name in the same way before it
turns the swatch into an ink, except that a swatch with the name and
definition of an existing ink joins it at once when neither has a separate
plate record.

Registration keeps its name. Any other name would take its artwork off all
plates but one.

Opening a file changes no names. An imported ink with one of these names keeps
it until you type another, and so does each of two inks with one name and
different definitions.

A half-typed name that was accepted stays if you stop there. Use **Undo** to
get the earlier name back.

## Change the full spot ink

In **Swatches**, right-click a document spot or focus it and press
**Shift+F10**. Choose **Edit...**. The ink name and colour space appear
above the preview. A 37.5% swatch opens the 100% recipe. For example,
if the full ink contains 80% cyan, the cyan control starts at 80%.

**Apply** changes the full recipe for the ink across the document,
including its tints, eligible stops and pictures. The tint percentages
stay put. One **Undo** restores the previous definition. **Cancel**
discards the draft. If a swatch has changed while the window is open,
cancel and open it again. Resolve conflicting definitions or a shared
preview that belongs to a different ink before editing.

For CMYK and RGB use the original channels. Where the dialog offers
RGB controls for another space, it converts the result back to the
original space. Check the preview before applying.

## Change one tint

Select one shape whose fill or stroke uses a solid spot swatch.
In **Fill and Stroke**, open the tab for the paint you want. Choose
**Tint…** under **Spot ink**. The dialog names the paint it will change.
For a Classic gradient, select one stop in the gradient editor and
choose **Tint…** under the ink label. Pressing Enter on the focused
stop also opens it. For an embedded greyscale picture already coloured
with an ink, look in **Object Attributes**.

Use the slider for whole percentages or type a value between 0 and
100 with up to four decimal places. At 0% the ink contributes no colour.
At 100% it prints at full strength. A 50% tint on an object at 25%
opacity still has that same 25% opacity. Apply makes one undoable edit.
Cancel leaves the drawing alone. If the target changes while the
dialog is open, close it and select the intended paint again.

Searching the swatches or resizing their tiles keeps the active paint.
If a search hides that swatch, the list shows no selection. The name,
colour and **Spot ink** controls still refer to the current paint. Pick
another visible swatch to assign it. A new tint label can show up to four
decimal places. Renaming an ink keeps each swatch's own tint suffix,
including an older rounded suffix already in use.

Editable native Illustrator records for solid spot paints and named
Classic stops keep four decimal places in the percentage. This includes
strengths very close to paper or full ink. When reopening a PDF, PROOF
keeps the original tint values on supported solid paints and gradient
stops. Derived colours can still be rounded. Keep the working SVG for
editing, particularly when the PDF flattens a complex paint.

Other users keep their own tints. A solid fill or stroke links to a
matching tint swatch. A shared gradient can split so only the chosen
paint changes. A picture keeps its original grey samples. Editing the
definition of the ink itself still updates all linked users.

Choose an individual, unlocked shape with a direct solid swatch for
a flat tint. Text ranges, inherited paint, groups and extra Appearance
paints are outside that control. Registration has no separate tint.
A conflicting ink definition, an unsupported stop or a picture with
changed sample data can prevent an edit.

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
| PDF / PDF-based `.ai` | `extension/internal/pdfinput/svg-builder.cpp`, `_convertSeparation` and `_addGradientStops` | PROOF reads the name and full colour from the PDF. When the original tint operand is available, a solid fill or stroke keeps it. Derived solids use a tint rounded to four decimals. Lab, RGB, CMYK and grey alternates can include ICC profiles. `/None` paints nothing, including images in this separation. Fills and strokes link to the swatch. Supported gradient stops keep the ink, tint and display colour. The import option "convert colours" converts them to process colours. |
| `.ase` | `ui/dialog/global-palettes.cpp` | Type 1 (spot) becomes `PaletteFileData::SpotColor`. Types 0 (global) and 2 (normal) stay plain colours. Lab entries store L as 0–1 but a/b as real values. Inkscape passed a/b through unscaled, which scrambled every Lab `.ase` (ORACAL white showed as cyan). Fixed 2026-10-02. |
| `.acb` | same | A trailing `spflspot` marks the whole book as spot. |
| `.ai` swatch library | `extension/internal/pdfinput/ai-private-data.cpp`, `ui/dialog/ai-palette.cpp` | Poppler finds page 1's `PieceInfo/Illustrator/Private` streams, which are decompressed (AI24 Zstandard or AI12 zlib, bounded) only as far as `%AI5_EndPalette`. Illustrator 8 PostScript files are read directly. The palette section is tokenised, never executed: `k`/`g`/`Xa` process colours, `Xk` global colours, `Xx` spot inks (type 0 CMYK, 1 RGB, 2 Lab; the tint operand is inverted), `Pg` groups. For `%AI17` versioned blocks only the current branch is used. Names may be UTF-16, UTF-8 or Windows-1252. |
| Palette click | `ui/dialog/color-item.cpp` | A spot click checks for a selected gradient stop, then a picture. For an ordinary fill or stroke a library spot calls `SpotInk::ensure()` and applies `url(#id)`. Palette spots and document swatches carrying `proof:ink` show a spot marker. |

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
  [Swatches test](#swatches-and-a-selected-gradient-stop) calls the click
  handler in a GTK window without moving the mouse.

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

1. The full-ink dialog is for consistent, editable document spots.
   Library colours, Registration and ordinary gradients retain their
   existing controls.
2. **Export.** CapyPDF PDF output writes Separation colour spaces from these
   swatches and can also use them in gradients (below). The native `.ai`
   writer writes them too (`x`/`Xx`, the tint taken from 1; Lab and RGB
   definitions in its modern form since 2026-10-21). Cairo output can only use
   the display colour.
3. **DeviceN** with several inks mixed in one flat colour or in a single
   stop can fall back to process colour. Registration uses `/All` on its own.
   PROOF cannot use it as one plate among others in a gradient.
4. **Overprint** can be imported from PDF on paths and text. Keeping a
   gradient on its plates does not by itself turn on overprint.
5. Illustrator-style global process swatches (ASE type 0) as linked swatches.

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

Each picture can use one spot ink. See
[Assigning an ink to a picture](#assigning-an-ink-to-a-picture) to change it
or check the current ink and tint.

A simple opaque 8-bit picture in one spot ink can also keep the original
grey samples separate from its strength when you reopen a PDF. This
requires the straight CMYK alternate and PNG predictor used by PROOF,
with a `Decode` range from zero to the tint. A colour key or a different
range still takes the existing decoded path. The `spot-opaque-tint-reprint`
check compares the samples, two nearly full tints, half strength and paper
before and after a second print.

A 16-bit picture with a single named spot plate can keep every level
in SVG, PDF and the PDF page of an Illustrator save. The PDF input must
be a separate image stream with the exact sample count, raw or plain
Flate, up to 64 MiB decoded. A missing `Decode` means `[0 1]`. With
`[0 t]` or `[t 0]` the picture stores the tint `t` separately and the
grey plane records the direction. The PDF uses 16-bit big-endian plate
amounts. The editable Illustrator picture rounds to eight bits, keeps
the tint separately and reports the loss once for all affected pictures.

For a 16-bit picture with a soft mask, both planes must be 16-bit, the same size,
with no interpolation or matte. Together they must fit in 64 MiB. The
coverage plane must be plain DeviceGray with identity decoding. The ink
must use a straight CMYK tint function and start at zero. A Type 2 linear
function and the straight Type 4 calculator written by PROOF are accepted.
PROOF keeps the opacity samples and the ink under completely transparent
pixels. Other masks stay separate and still prevent an editable AI save.
Other supported 16-bit spot pictures take the reduced path. It applies
the endpoints to the high byte on a scale of 0 to 255.

`pdf-spot16-smoke.py` checks both directions, zero, very light, half
and nearly full tints, a reduced range, and the reopened PDF and native
records. Give it `--gs` to measure the five plates independently.
`pdf-spot16-mask-smoke.py` checks full and half tints with straight alpha,
eight unsupported pairs and the same five plates with `--gs`. Add
`--interpolation-controls` for matching and conflicting sampling evidence.

An eight-bit spot picture with matching eight-bit coverage can also
survive reopening PROOF's own PDF before saving editable artwork.
The reader checks both image dictionaries, the straight CMYK calculator
and the exact length and prediction method of each row. Different
dimensions, a matte, interpolation or an unsupported tint curve still
leave a separate mask. Run `spot-pictures-smoke.py --only '^spot-mask-reprint$'`
to check the reprint, nine altered inputs and the final Illustrator copy.

In `testfiles/cli_tests/spot-pictures-smoke.py`, beside each picture are
squares painted with the same amounts of the ink; the two must look the same on the screen and lie
on the same plates in the same amounts (`tiffsep`, within one level of 255), from the PDF
PROOF writes and from the one it writes of the `.ai` saved in between. Illustrator 29.2.1 opened
one `.ai` with seven of them (CMYK, Lab and RGB inks, tints, transparency, a turned one, an
accented name) as pictures in those inks, and the plates of the PDF it saved were PROOF's within
one level of 255. Two of the owner's files with pictures in a Lab-defined ink, which had opened from
their PDF page for this reason, now open from their own art, the pictures on the plate as in
Illustrator's page.

## Swatches and a selected gradient stop

Pick one stop of a Classic gradient, then click a spot in the document
swatches or a palette.

- **On the canvas**, select a handle with the Gradient tool. A selected
  canvas handle takes priority. The two radius handles of a radial gradient
  can represent one stop. Handles spanning more than one stop, object or
  paint give a notice and make no edit.
- **In Fill and Stroke**, start with no canvas handle selected. Select one
  object and open **Fill** or **Stroke paint**. Click a stop under the
  gradient strip, or use **Tab** or **Shift+Tab** to reach it and press
  **Space**. Keep focus on the strip while you click the swatch.

Hover over the spot swatch to check its action. If the tooltip says
**Set fill to this spot ink**, clicking will replace the whole fill.
Opening the panel or tabbing through stops alone does not target a panel
stop. Changing the selection, tool or canvas handle, moving focus to
another control in the same window, switching tabs or hiding the panel
clears the panel target. Pick the stop again to resume. **Shift-click**
keeps the usual stroke action.

Only the chosen paint changes, even when fill and stroke shared the same
gradient. The stop keeps its opacity, offset and midpoint. A 50% ink at
a stop with 25% opacity still shows a 50% tint.

When another paint shares the stops, PROOF copies the ramp for the edited
paint. The copy keeps the colours and opacities of stops styled by ID, even
though it needs new IDs. Undo restores the shared ramp and removes any tint
swatch created by the edit. A conflicting definition for the same ink name
or a stylesheet rule that prevents the edit leaves the document unchanged.
Registration, opacity masks, perceptual gradients and chains of indirect
gradient references are outside this command.

Use `GradientRenderingTest.AssignStopInk*` in `test_sp-gradient` and
`SpotInkTest.Inspector*` in `test_spot-ink` for these controls.
`INKSCAPE_TEST_GUI=1` enables the widget case without showing a window.
`PaintTabPictures.SpotSwatchTargets` in `test_export-window-show` opens a
window with `PROOF_SHOW_WINDOWS=1`. It checks the panel gesture, keyboard
focus, canvas selection signals, tooltips, swatch clicks on a stop and
a picture, and undo.

## PDF plates (2026-10-24)

On PDF import, grouping by layer keeps the shared opacity of an
isolated group of overlapping pictures and paths with normal blending.
A picture can also have opacity of its own. The picture and path tints
stay independent of both opacity settings. A PDF object with its own
layer inside another group stays there. The `layer-opacity` and
`nested-layers` checks in `pdf-spot-precision-smoke.py` cover both
grouping modes, including a hidden layer and following artwork.

`Document::get_paint` (`pdfoutput/build-styles.cpp`) gives a spot swatch, outside
an opacity mask's rendering pass, a Separation from `Document::spot_plate`: one per
ink name, made when the ink is first used, painted at the swatch's tint. A second
definition under one name warns and uses the first plate (a name is a plate).
Registration keeps its own `/All` plate as before.

An ink stop carries the ink name, its full colour and its tint. Changing the
ink definition updates its stops. Changing just a stop to a different colour
releases it from the ink. Changing its opacity keeps the ink. A stop added
between two tints of the same ink gets the intermediate tint. Elsewhere the
new stop is a colour.

For a Classic linear or radial gradient, tints of one ink and paper use
`/Separation`. In a CMYK document a blend with other inks or process colour
uses `/DeviceN`. Its `/NChannel` information names the plates and gives each
spot's own definition. The same rules apply to the PDF page in a native
`.ai`. A reader without those plates uses the alternate colours. Reopening
that PDF can therefore give a Lab ink a CMYK alternate. The modern native
records keep the Lab definition.

In an RGB document, a plain shape filled with a Classic linear or radial
gradient with opaque stops can have one named ink beside process colour.
The radial gradient needs a positive radius. Its point focus can move
up to 99.9% of the radius from the centre, measured before any gradient
transform. This includes gradients stretched into ellipses. Beyond that
limit the regular PDF writer would move the focus on reprinting.
The PDF and the PDF page of a native `.ai` put two shadings inside the
shape’s fill outline. The `/Separation` shading carries the ink tints. The
`/DeviceRGB` shading starts from white at each ink stop and overprints
the first shading. Both use the same geometry, transform, stop positions
and midpoint curves. This follows Illustrator's `/MultiChannelPaint` order.
PROOF also uses Multiply for the second pass so a viewer that ignores
overprint can show both ramps. The shape has its own isolated group.
Artwork below it does not take part in that multiplication.

When you open several PDF pages together, PROOF can keep the document
in RGB if it recognizes this pair on every selected page. The ink’s
CMYK alternate alone need not change the blend space on reprint.
A separate CMYK picture, paint or stop still counts. If a selected page
lacks the pair or the PDF declares an output intent on the document or
a selected page, PROOF uses the usual colour and profile checks.

The shape can have partial object opacity, including with a geometric
clip and a solid RGB outline. The PDF applies object opacity once to the completed
result. The underlying artwork shows through on process and spot plates.

For PDF export, an unclipped shape with an opaque, undashed RGB outline
can also have a uniform fill opacity. At 50% fill opacity and 75% object
opacity, the gradient prints at 37.5% coverage and the outline at 75%.
With a single geometric clip in user space, keep object opacity at
100% to use separate fill opacity. The clip cuts the fill and the
outline together. A dashed or translucent stroke still falls outside
this combination.
The editable `.ai` writer still refuses separate fill and stroke transparency.

A fill without a stroke can also use a uniform fill opacity, including
a value inherited from a plain parent. PROOF applies that opacity once
to the completed pair of shadings. An unclipped shape can use object
opacity at the same time. A shape with a single geometric clip in user
space can use one of the two settings. The gradient stops must remain
opaque. On the canvas, radial and linear gradients both multiply each
stop's own opacity by the fill or stroke opacity.

A shape can also inherit the gradient itself from a plain group. This
includes an explicit `fill="inherit"`. For an unclipped fill alone at
full object opacity, PROOF isolates the two shadings in the shape's own
coordinates. An inherited fill opacity still applies once. The checks in
`ink-gradients-smoke.py --only '^rgb-document-inherited-'` use transformed
shapes, a radial fill over other artwork and examples that must warn.

To fade a mixed gradient as a group, put one shape in an ordinary group
and set opacity on the group. Give the shape its own gradient and keep
the shape and its fill fully opaque. You can add a solid, opaque RGB
outline directly to the shape. PROOF paints the two shadings and then
the outline, and applies the group's opacity once. The spot plate
survives PDF and native Illustrator reopen. A second child, even a hidden
one, a dashed or inherited outline, an inherited gradient, a second opacity
or a translucent layer still uses the process fallback with a warning.

On reopening a native Illustrator copy, a single path can carry the
fill and outline inside a clipping group that carries the opacity.
PROOF accepts this arrangement for a single geometric clip in user space
and one opaque child. Multiple children, blends and masks still take the
ordinary output path. `ink-gradients-smoke.py --only '^rgb-document-opacity-'`
checks both kinds of gradient, clips and outlines in combination, and the
warnings for unsupported combinations.

Extend the end colours and use ordinary paths or shapes in plain groups
or layers. The fill can have a solid, opaque RGB outline painted after
it. An assigned document RGB profile stays attached to that outline.
Geometric clips can cut both the fill and its outline. A clip applied
to another clip intersects their paths, each with its own winding rule.
The outer half of the stroke stays visible wherever the clip allows it.
The plate checks in `ink-gradient-clip-smoke.py` cover a transformed
rectangle, a box-relative clip on a radial fill, even-odd holes, a
quarter-turn and up to three intersecting clips. The checks compare
plates after reopening the PDF as well. An editable Illustrator save still requires a supported
native clip and a supported stroke transform.
An ordinary dashed RGB outline can also keep the gradient's plates.
Use up to 64 positive entries, an angle-preserving transform and
lengths, gaps and an offset that fit the editable file's 0.0001 pt
precision. The PDF writes even very small offsets in decimal notation.
The `rgb-document-dashed-` cases check both sides of the line and the
gaps after saving, opening and printing again.

Other strokes, including even strokes, hairlines, markers,
clones, masks, a live text clip anywhere in the intersection, fades,
explicit overprint, a focal circle,
reflecting and repeating gradients, and blends of several spot inks
remain outside this RGB case. Opening the PDF gives separate paints for
the two shadings. The native records keep one editable mixed gradient.

When PROOF opens a single PDF page with this marked pair, the spot's
CMYK alternate alone does not switch the document to CMYK. The RGB ramp
then keeps its original appearance. A declared press, a CMYK page group,
a CMYK picture, process CMYK paint or an unrelated CMYK ink still takes
the ordinary mode detection path. Only the specific gradient in each
marked pair qualifies. A separate tint gradient using the same ink name
still counts towards mode detection. A viewer's conversion of a DeviceCMYK
alternate for display can differ from PROOF's own working profile.

PDF import can recover named stops when each stop uses one ink or process
colour, and the PDF supplies the ink definitions. Turning on colour conversion
or opening a gradient with several inks mixed in a single stop can lose the
plates. The editable SVG keeps the ink information on the stops.

The tint transform is a calculator (Type 4) function, the only kind CapyPDF takes
for a Separation. It runs from paper at 0 to the ink at 1 through the colour the
ink shows at each tint (`SpotInk::display_color`), as the document prints colour:

| Document | Ink | Alternate |
|---|---|---|
| CMYK with its own profile | any | DeviceCMYK, the press numbers. The output intent identifies the press. |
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

The gradient checks are `ink-gradients-smoke.py` and `ink-gradient-functions-smoke.py`
in `testfiles/cli_tests`. They check the plates on export and reopen, and PDF
functions including reflections, held colours and sampled peaks.
In `ink-gradients-smoke.py`, `--only '^rgb-document-radial'` checks
circles and ellipses with both centred and offset foci. Three scanlines
compare the spot plate with the calculated tints and the process plates
with a separate RGB gradient. Another page checks the warning and the
process plates for unsupported geometry.
The two `-outline` cases check both sides of the stroke, including on
the final print of a reopened native document. The script uses Pillow,
pypdf and Ghostscript.

Checks (`testfiles/cli_tests/pdf-spot-plates-smoke.py`): plates and Registration,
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

## Turning a spot ink into process colour

Switch **Spot ink** off on any tint to convert every swatch, gradient stop
and picture with that ink's name and definition in this document. A different
definition under the same name stays separate. The swatches keep their links
to objects, their labels and their individual colours. Stops keep their
opacity and midpoint. A gradient now blends its process colours, which can
change how the middle looks where two inks used to overprint.

A picture's 8-bit grey samples become CMYK when the document or the ink is
CMYK. Each grey takes the press numbers of that tint. A black-only ink stays
on K, and the picture keeps its transparency. In RGB, pictures in other inks
become ordinary RGB pictures of their current colours. If any ink picture is
linked, unreadable, no longer matches its samples or cannot be converted,
the switch stays on and nothing changes.

A retained 16-bit picture can also become process when its ink has
a direct CMYK definition. PROOF scales each component by the picture
tint and the full grey value, then rounds once to 16 bits. This works
in either document mode. Coverage keeps all its bits. The combined
CMYK and coverage planes must fit in 64 MiB. A 16-bit picture in an RGB
or Lab ink keeps the whole family from converting.

**Undo** restores the whole ink in one step. Turning the switch on again
creates a full-strength ink from the selected swatch alone. Editing the
colour of a single gradient stop still releases just that stop.

If the swatch still has a name an ink can't be given, such as `[Registration]`,
the switch stays off until you rename it.

The `test_spot-ink` cases cover the whole edit, undo and redo, saving and
reopening, the picture samples and the result when a picture cannot be used.

When a picture or a gradient stop still uses an ink, cleaning the document
keeps an editable swatch for it. If several tints are available, cleanup
keeps the strongest one. The last editable swatch for that ink is protected
from deletion while it is in use.

## Solid swatches in native Illustrator records

On shapes and live type, a CMYK process swatch now writes the four numbers
of its single stop. This includes a swatch converted from a spot ink. The
old writer averaged the screen preview in RGB, so a black-only swatch could
return on four plates.

On a shape, the opacity of a spot swatch multiplies the fill or stroke
opacity. The ink tint stays separate. For example, a 50% tint at 50%
swatch opacity and 50% fill opacity writes the ink at 50% and the object
at 25% when it has only a fill. Separate fill and stroke transparency,
translucent paints on live type and transparency in Illustrator 7 retain
their existing refusals.

`test_ai-native-import` checks the path operators and the fill and stroke
read back from live type, and checks the opacity and tint independently.

## Assigning an ink to a picture

Select one embedded picture with its original 8-bit or 16-bit grey
samples and click a spot swatch. This works for grey pictures opened from PDF or AI
and for pictures already in a spot ink. Object Attributes shows the ink
and tint. The darkest sample uses the chosen tint. White stays paper.
Both pixel transparency and the opacity of the object stay as they were.

The edit replaces the display PNG and binds the original TIFF to it.
It does not edit the old swatch or other pictures using that ink. Undo
restores the previous preview, sample binding and swatches in one step.
Choosing the same ink and tint again leaves the undo history alone.

Object Attributes reuses the canvas's check of the print samples. Moving
or reselecting a large picture does not require a second TIFF decode for
the ink label. After a replacement the name stays hidden until the new
picture passes the check. For images with both kinds of link, `href`
takes precedence. Removing it restores the `xlink:href` fallback.

Linked files, a preview without matching grey samples, pictures inside a
mask and mixed selections are left alone. A process plate, registration
or a conflicting definition of an existing ink cannot be assigned this way.
A 16-bit grey picture with pixel transparency needs a spot defined in CMYK.
Shift-click keeps the usual stroke action.

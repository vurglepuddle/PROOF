# Export PDF window

PROOF writes PDF through its own **Export PDF** window, laid out as Illustrator's Save Adobe PDF
dialog and filled one option family at a time. The owner, 2026-10-24: "Maybe with a specific
export window for pdf, similar to adobe pdf export (but obviously, for PROOF)". Owner's verdict on
the first version, 2026-10-25: "We want a clean, robust menu doing it's own thing, this looks like
one."

## The window (2026-10-25)

`src/ui/dialog/export-pdf-dialog.{h,cpp}`. Saving or saving a copy as PDF opens it in place of the
generated options dialog; its buttons are **Save PDF** and **Cancel**. In the Export panel (and
its batch rows) the PDF format's gear holds one button, **PDF Options…**, which opens the same
window with **OK**; the panel's export then uses the stored values without a window each time.
The command line never opens it.

- Top: "PDF Preset:" (`[PROOF Default]`, a placeholder), "Standard:" (None, a placeholder) and
  **Compatibility**: "Acrobat 8 (PDF 1.7)" or "PDF 2.0".
- Sections, as Illustrator lists them: General (a description of the compatibility), Compression,
  Marks and Bleeds, Output (each says what will come there; the bleed is each page's own, set with
  the Page tool), Advanced, Security (passwords and permissions aren't offered: a note only, by the
  owner's choice), Summary ("Summary!" when there are warnings).
- Advanced holds what the writer could already do: Fonts, Text: Embed fonts, Convert to outlines,
  or Omit text and write a LaTeX file (`textToPath`); Effects: Rasterize filter effects at N ppi
  (`blurToBitmap`, `resolution`).
- Values are staged in `PdfExportSettings` and written to the extension's parameters only when the
  window is accepted; Cancel writes nothing and cancels the save.

The hook: `Output::prefs()` overrides `Extension::prefs()`. Without a GUI, or with the extension's
GUI flag off (command line, scripted export), it opens nothing; otherwise it asks the
implementation's `output_prefs()` (`nullopt` keeps the generated dialog). Only the CapyPDF writer
(`PdfOutput`) answers it, and the writer itself never opens a window: native `.ai` saving calls it
with its own hidden options.

## Versions

PDF 1.7 is the default (owner, 2026-10-25: "PDF 1.7 (Recommended)"): Illustrator 29.2.1 opens it,
and refuses the PDF 2.0 PROOF wrote before. PDF 2.0 stays a choice. 1.7 is offered only with PROOF's
CapyPDF overlay (`PdfOutput::supports_pdf17()`), which sets the engine's version before writing.
At startup `PdfOutput::init()` turns a saved `PDF-2.0` into `PDF-1.7` once (the old dialog offered
nothing else), marked by `/dialogs/export/pdf/compatibility_migrated`, so a later choice of 2.0
stays.

The command line stays as it was unless asked: CapyPDF 2.0, Cairo 1.4, the older `.ai`
interchange 1.5. `--export-pdf-version=1.7` now writes 1.7 (the option check used to refuse it and
fall back to 1.4 silently); a version the chosen writer can't write fails before writing, the
destination untouched.

CapyPDF writes nothing at 1.7 that 1.7 lacks (a static audit of the pinned source with PROOF's
overlay: UTF-8 strings, associated files, `/UseBlackPtComp`, 2.0 structure types and PRC are
there but unreachable from PROOF's output). The pages of placed PDFs are copied in as they are,
so at 1.7 their objects are checked first (`placed_pages_pdf17_compatible`): `/UseBlackPtComp`,
`/AF` or `/AFRelationship` refuse the export by name, before anything is written ("a placed PDF
uses PDF 2.0 features"). A UTF-8 string is fine: Poppler writes it as UTF-16BE. A refused export
no longer deletes a file of that name it never wrote.

## Checks

- `test_pdf-export-settings` (8): staging, apply, cancel, the startup migration, no window
  without a GUI or with the extension's GUI off. `test_extensions-pdfoutput` 5/5; native `.ai`
  option isolation still passes.
- `testfiles/cli_tests/pdf-version-smoke.py` (54): default 2.0, explicit 1.7, the two drawn alike,
  strict parsing, an unsupported version refused with the destination untouched, Cairo's versions,
  placed pages carrying each 2.0 construct refused at 1.7 and taken at 2.0, a UTF-8 string written
  as UTF-16BE, a placed 1.x page taken at 1.7. `placed-page-export-smoke.py` 69,
  `ai-native-output-smoke.py` 38.
- Illustrator 29.2.1 opens PROOF's PDF 1.7: a CMYK control with three spot inks (kept as spots),
  an RGB control with pictures, a placed page, and a drawing of the owner's saved from the window
  ("It opens directly in Illustrator!").

## Outlines, cut layers, raster effects and the save folder (2026-10-25)

The owner's requests after trying the window.

**Convert strokes to outlines** (Advanced, Outlines group, beside the text choice; parameter
`strokesToPath`, off): "Maybe we can put Outline all fonts (already present!) and turn all lines
into paths into there too, right? ... Usually you don't want in PDF, but sometimes you do." It
works on the copy being exported (`outline_for_export`, `export-outlines.cpp`), with Inkscape's
own Stroke to Path: a stroke becomes a filled outline in its paint and opacity; clones are
unlinked first; text with a stroke goes to curves so its stroke can follow. Strokes inside a clip
path are left alone (a clip ignores strokes, so an outline would widen it); masks, patterns and
markers are outlined (it looks the same there). What can't be converted stays a stroke, with a
warning in the log. Summary warns of it.

**Cutting is never converted**, by either outlining: "Cut layer should be exempt always (a layer
named cut/etc/all the common vendor names)". A layer counts, with everything in it, when one of
its words (split on spaces, punctuation and camelCase, any case) is cut, cuts, cutline(s),
cutcontour, cutter, cutting, thrucut, kisscut, die(s), dieline(s), diecut, perf(s), perforation,
crease(s), score, scoreline, fold or foldline (`is_cut_name`): "Cut", "CUT_LINES", "CutContour",
"Thru-cut", "Kiss cut", "Die line" do, "Cutout art" doesn't. So does any object stroked in a
spot ink so named, wherever it is: print-and-cut RIPs find the cut line by the ink's name
("CutContour"), not the layer's. The window says so under the options.

**Raster effects** as Illustrator's Document Raster Effects Settings, which the owner finds "so
annoying to set there before saving to PDF": Rasterize filter effects at Screen (72 ppi), Medium
(150), High (300) or Other. A fresh profile starts at High, Illustrator's print default (it was
96, Inkscape's screen default); a value saved before stays.

**The save dialog's folder**: "it doesn't remember your last opened folder, so you keep being
dumped to Home". Save As and Save a Copy kept separate histories, neither knowing where files were
opened, and an empty one fell back to Home. Opening, Save As and Save a Copy now share one history
(`/dialogs/file/last_path`); the dialogs start in the document's own folder, then that history,
then Home. Preferences' "Use current directory for Save As" (on) still chooses the order: off
starts in the last folder used.

Checks: `test_pdf-outline` (7: the cutting names both ways, exempt layers and inks, a clip path's
wide stroke kept, clip text still converted, masks outlined, clones), `test_file-save-path` (5:
both orders of the preference), `test_pdf-export-settings` (9), `pdf-outline-smoke.py` (42: a
stroke filled and drawn alike, a "CutContour" layer's and ink's strokes kept, text outlined but on
a "Die line" layer).

## Sharp corners (2026-12-24)

A corner sharper than the miter limit is cut off, a gentler one runs to a point. SVG's limit is 4 when
an object doesn't say, PDF's is 10. The PDF used to leave it out, so such an object could print long
spikes where the canvas shows a flat corner. Now every stroke states the limit the canvas uses.

Stroked letters had the opposite fault: the box around a text allowed half a stroke's width, so the
point of a V or a W could be cut off at the edge of that box. The box now allows for the corners.
`testfiles/cli_tests/pdf-miter-limit-smoke.py`.

## Round circles (2026-12-24)

A PDF has no circles, only Bézier curves. PROOF now draws each circle, ellipse and rounded corner in pieces of at most an
eighth of a turn. That is true to 0.0005% of the radius at any unit or scale: 0.6 µm on a circle 280 mm wide. Before, the
tolerance was a tenth of the drawing's own unit. A circle made of two half arcs in an enlarged drawing printed up to 1.8 mm
out of round, and an ordinary one was off by 14 µm for every 50 mm of radius.

`.ai` files get four points per circle, as Illustrator draws its own (up to 0.027% of the radius), and large circles no longer get
seven uneven ones. The same goes for circles turned into paths, except that very large ones are divided further.

## Symbols and placed clones (2026-12-24)

A symbol with a viewBox is fitted to the size it is shown at. The canvas did that and the PDF didn't: a symbol shown at
twice its size printed at half of it, in the wrong place. An `.ai` file had the same fault in its own records, and there a
clone also lost the x and y that place it. Clones made in PROOF are placed by a transform and were right; the fault was
in symbols and in clones from other programs. `testfiles/cli_tests/clone-place-smoke.py`.

## Clips and masks print as they show (2026-12-25)

What shows through a clip or a mask is now the same on screen, in a PDF, in EPS and PostScript, and from
Print. Until then a clip made of anything but one plain shape could print differently, without a warning:

- **A clone as the clip** printed in the wrong place when it was placed by its x and y. A clone of a
  clone, a clone in a group and a symbol clipped wrongly or not at all.
- **Type as the clip** ignored its own move, turn or scale. In a group, or beside another shape, it didn't
  clip at all.
- **Overlapping shapes in one clip** left a hole where they overlap if their outlines ran in opposite
  directions.
- **A clip that has a clip of its own** let everything through.
- **An empty clip, or one with only hidden shapes,** hides the artwork on screen but printed all of it. So
  did an empty mask on a shape.
- **A clip or mask sized to the object** (`objectBoundingBox`) hid the artwork.
- In EPS and from Print, a clip with a hole printed without the hole.

`SPClipPath::getParts` works out what a clip lets through, by the canvas's rules. PDF, EPS, Print and the
Shape Builder all ask it. Overlapping shapes are joined into one outline, so a clip stays a clip in the file
and needs no transparency.

Two things SVG allows are ignored on screen and in print alike: a `transform` on the `clipPath` itself,
and a `clip-path` on the `clipPath` itself.

In EPS and from Print, masks were drawn at 72 ppi. They take the resolution of filter effects now, and that is
300 ppi for Print (it was 72) and the default for EPS and PostScript (it was 96), as for PDF.

**Blurs, shadows and other effects on something turned** printed turned twice and squashed in a PDF. An effect is
exported as a picture of the object as it stands on the page, and that picture was then turned with the object
once more. It goes where it stands now, at its true size; it was up to a pixel too small, in EPS and Print
too. A clip on such an object was in the wrong place as well.

Checks: `SPItemTest.ClipLetsThroughWhatShows`; `pdf-clip-smoke.py`, 48 clips, masks and effects, each on a shape
and on a group, screen against PDF and PostScript at three times the size.

## Found, open: type comes into Illustrator as outlines

Illustrator opens a CapyPDF PDF's text as paths, not type; the same drawing from the Cairo writer
opens with its text editable. Ruled out one at a time, each variant drawing identically: the font
in `/FontFile3 /OpenType` rather than `/FontFile2` (moved: still paths), the page's isolated
transparency group (removed: still paths), the form holding the page (drawn on the page itself:
still paths). Left: the font as CapyPDF writes it, a CID font by glyph ids whose subset keeps only
`cmap`, `glyf`, `head`, `hhea`, `hmtx`, `loca` and `maxp`. Native `.ai` saving isn't affected:
Illustrator reads its records.

Poppler also warns "Mismatch between font type and embedded font file" for every TrueType font
CapyPDF embeds (`/FontFile3 /OpenType`, valid from PDF 1.6); PDF 1.3 to 1.5 and PDF/X-1a/-3 will
need `/FontFile2`.

## Next

The owner's list for this window and the order: workspace `brief/export-pdf-window.md`.

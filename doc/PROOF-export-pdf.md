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

- **PDF Preset** offers `[PROOF Default]`, saved settings by name
  and two built-in choices when supported by the writer.
  - **[Print with trim marks]** starts from the default settings,
    adds trim marks and uses each page's document bleed. If the
    page has no bleed, this choice adds none.
  - **[Small preview]** reduces eligible RGB and grayscale PNGs
    above 225 ppi to 150 ppi. The exported pictures lose detail.
    The preset leaves JPEG and Fast Web View off.

  The General tab describes the choice. You can change any setting
  and save a copy under your own name. An existing saved preset
  keeps its name even if it matches a built-in choice.
  Use **Save Preset** to keep the current options. Type up to 60 characters.
  A name that differs only in case or spacing needs an explicit **Replace**.
  New and replaced presets are available immediately in the list. They reach
  preferences when you accept the main dialog with **Save PDF** or **OK**.
  **Cancel** discards all changes made since the dialog opened.
- Use **Manage…** next to the PDF preset list to rename a saved
  preset or remove it with confirmation. The manager has its own
  list. Selecting a name there leaves the current PDF settings in
  place. The factory default is always available. Renames and
  removals wait for **Save PDF** or **OK** in the main window.
  If another window has edited the same preset or taken a name,
  PROOF keeps your current PDF options and tells you the preset
  changes could not be saved. Reopen PDF options to see the new list.
- Choosing a preset restores every field, including hidden mark sizes.
  The default includes hyperlinks, page bleed and raster effects at 300 ppi.
  Changing an effective option adds `(Modified)` to the label. An offset
  with all printer’s marks off has no effect. When opened again the dialog shows
  the first matching preset, starting with the default. Hover over a
  shortened name to read it in full.
- When LaTeX text is selected, the inactive printer’s marks and their
  dimensions stay in the preset. They affect the **Modified** label once
  standalone PDF output is selected again.
- Compatibility defaults to Acrobat 8 (PDF 1.7) on builds that support
  it and PDF 2.0 otherwise. Standard is currently fixed at None. These
  are PROOF preferences. Use **Copy from File…** to review and apply supported
  settings from an Adobe `.joboptions` file.
- The sections are General, Compression, Marks and Bleeds, Output, Advanced,
  Security and Summary. General describes compatibility and offers choices
  for hyperlinks, visible layers, page thumbnails and optional Fast Web
  View. Compression controls how the writer packs drawing commands and
  pictures. Choose resolution and JPEG quality separately for eligible
  RGB and grayscale PNGs when making a smaller preview copy.
  Security explains the absence of passwords and permissions. Summary
  opens at the top, with warnings first. **Changes from Preset** shows
  each effective change with the current value and the preset’s value.
  It disappears when the settings match. Use Tab to reach the warnings,
  changes or settings, then select and copy any of the text.
  Comparing a LaTeX overlay with a standalone PDF leaves out the options
  the overlay cannot use.
- **Output** and **Summary** describe the current document’s PDF output
  intent. A CMYK document with an assigned, usable CMYK print profile
  includes that profile so the recipient knows the intended press
  conditions. Without a usable assignment the dialog flags the omission.
  RGB documents have no CMYK output intent. Changing a preset leaves the
  document profile in place. The output intent alone neither converts
  all artwork to CMYK nor establishes PDF/X compliance.
- **Marks and Bleeds** includes document bleed by default. Set each page's
  amounts with the Page tool. Clear **Use document bleed** to enter
  amounts for this PDF. With all four sides at zero the PDF stops
  at trim. General then offers **Include bleed** to restore the document
  setting before saving.
- In **Save As** or **Save a Copy** for a local PDF, choose **View PDF
  after Saving** in General to open the finished file in the system
  viewer. The choice starts off each time and stays out of presets.
  It clears when choosing a LaTeX overlay. If saving fails, the viewer
  stays closed. A viewer error leaves the saved PDF in place.
- The page boxes, art and links all use the same choice, including links
  between pages with different amounts of bleed. A native Illustrator
  file's PDF page and the LaTeX text overlay always use document bleed.
- Advanced holds what the writer could already do: Fonts, Text: Embed fonts, Convert to outlines,
  or Omit text and write a LaTeX file (`textToPath`); Effects: Rasterize filter effects at N ppi
  (`blurToBitmap`, `resolution`).
- Save PDF, OK and Save Preset accept numbers typed without pressing
  Enter. If an active size or resolution is empty or out of range, the
  dialog selects the field and explains the range. Switching off that
  option keeps its previous value. Resolution uses whole ppi.
- Custom bleed, mark offset and line weight take lengths such as `3 mm`,
  `1/8 in` or `20mm + 3pt`. Plain numbers are points. PROOF converts
  lengths to hundredths of a point. Enter an explicit zero for no bleed
  or offset. Custom resolution accepts expressions like `150ppi * 2`.
- The dialog stages values in `PdfExportSettings`. Accepting it writes
  them to the extension. Cancel discards the changes and stops the save.

The hook: `Output::prefs()` overrides `Extension::prefs()`. Without a GUI, or with the extension's
GUI flag off (command line, scripted export), it opens nothing; otherwise it asks the
implementation's `output_prefs()` (`nullopt` keeps the generated dialog). Only the CapyPDF writer
(`PdfOutput`) answers it, and the writer itself never opens a window: native `.ai` saving calls it
with its own hidden options.

## Set margins and bleed with the Page tool

Enter **Margins** on the Page toolbar, or use the button inside the
field to open the four individual margins and **Page Bleed**. Press
Enter after typing a measurement.

- `3 mm`, `1/8 in` or `2 mm + 2 pt` sets all four sides.
- For different sides, keep each number and unit together. `3mm 2mm`
  gives 3 mm at the top and bottom and 2 mm on the left and right.
  A third length replaces the bottom. A fourth sets the left.
  A percentage remains relative to the page.
- In a list, a signed number starts a side. `6px -2px` gives two
  values. To subtract and use the result everywhere, type `6px - 2px`.
- Use `0` to clear the measurement. An unfinished edit leaves the
  drawing unchanged. Reopening a rounded measurement keeps its precision.

For the page size itself, choose a preset or enter width and height.
`15x10cm` uses centimetres for both. Separate calculated dimensions
with `x` or `×`, as in `(210mm + 6mm) x 297mm`. In calculations,
plain numbers use the document display unit.

## Copy settings from a .joboptions file

Choose **Copy from File…** beside the PDF preset list and select one local
`.joboptions` file. You can also drop the file onto that button. Both
routes open **Review PDF Settings**. Choose **Apply** to edit the
current options. Cancel leaves them as they were. To reuse the
result under a name, choose **Save Preset** and accept the main PDF window.
The source file, drawing and existing presets are left alone.

PROOF copies only the choices it lists. It keeps the current output
profile, colour handling, JPEG quality, fonts and PDF standard. A
PDF/X or PDF/A creation setting cannot make this a conforming file.
An unavailable compatibility version leaves the selected version in
place. Check the review before using the result for press work.

The review warns once per group about these direct Adobe Common settings.
They are left out, and the warning does not repeat what the file says.

| Left out with a warning | When |
| --- | --- |
| `PDFX1aCheck`, `PDFX3Check` | `true` when `CheckCompliance` is absent |
| `CheckCompliance` | The list has a name other than `/None` |
| `ColorConversionStrategy` | A name other than `/LeaveColorUnchanged` or `/None` |
| `ColorSettingsFile`, `PDFXOutputIntentProfile`, `PDFXOutputConditionIdentifier` | Literal text other than `()` or `(None)` |
| `EmbedAllFonts`, `SubsetFonts`, `MaxSubsetPct` | `true` or `false`, or a number for the percentage |
| `AlwaysEmbed`, `NeverEmbed` | The list names a font |

The same keys in a description or another namespace do not count.
The review warns if the requested bleed marks would disappear because
custom bleed is zero on all sides. It also reminds you that Fast Web View
does not apply to a LaTeX overlay.

| Settings in the file | Choices in PROOF |
| --- | --- |
| `CompatibilityLevel` | PDF 1.7 when available or PDF 2.0 |
| `DownsampleColorImages`, `ColorImageDownsampleType`, `ColorImageResolution`, `ColorImageDownsampleThreshold` | Turn off RGB reduction or copy a matching bicubic choice |
| `DownsampleGrayImages`, `GrayImageDownsampleType`, `GrayImageResolution`, `GrayImageDownsampleThreshold` | Turn off grayscale reduction or copy a matching bicubic choice |
| `CompressPages`, `DoThumbnails`, `Optimize` | Text and line art compression, thumbnails, Fast Web View |
| `IncludeHyperlinks`, `IncludeLayers` | Links and visible layers |
| `AddCropMarks`, `AddBleedMarks`, `AddRegMarks`, `AddColorBars`, `AddPageInfo` | Trim and bleed marks, registration marks, the CMYK bar and page information |
| `MarksWeight`, `MarksOffset` | Trim and bleed mark weight and the offset shared by the marks |
| `UseDocumentBleed`, `BleedOffset` | Document bleed or the four amounts in points |

Choosing a lower resolution loses detail in the exported copy. PROOF
reads the RGB and grayscale choices separately. For each kind, an
explicit `false` or `/None` turns reduction off. Turning it on requires
all four settings for that kind together, including `true`, `/Bicubic`, one of 96,
150 or 300 ppi, and a threshold ratio of 1.5. The review shows the
resolution above which the choice applies and warns that only
[eligible PNGs](#reduce-picture-resolution) will change. Other
methods, sizes, ratios and incomplete requests keep your current
choice. If that choice would still reduce pictures, the review
shows the retained resolution even if the file says nothing about it.
LaTeX keeps its own picture rules.

Document bleed takes precedence. For custom bleed, the reader accepts
0 to 432 pt per side from the file and puts the top, left, bottom and
right amounts in the correct fields. The review shows where
distances were rounded to hundredths of a point. Turning on bleed marks
does not add any bleed to a page.

The reader accepts a literal settings dictionary with the
[Adobe Common settings](https://opensource.adobe.com/dc-acrobat-sdk-docs/library/pdfcreation/PDF_Create_CommonSettings.html)
and the [CreativeSuite 2.0 namespace](https://opensource.adobe.com/dc-acrobat-sdk-docs/library/pdfcreation/PDF_Create_NewNamespaces.html).
The [file structure](https://opensource.adobe.com/dc-acrobat-sdk-docs/library/pdfcreation/index.html)
allows a separate page device dictionary. PROOF leaves it out. It
does not run PostScript. Duplicate keys, executable instructions,
ambiguous values and files over 1 MiB are refused. Other namespaces
are skipped. `PdfJobOptions` tests use generated examples.

## LaTeX text overlays

In **Advanced**, choose the LaTeX text option to put graphics in the PDF
and text in a companion file. Keep the two files together. Use
[Export](PROOF-export-window.md) for a separate pair per artboard.
Saving multiple artboards as one PDF with a LaTeX overlay stops before
opening either output file. Use embedded text to keep one PDF.

On the command line, `--export-latex --export-page=1,2` makes two
pairs. The LaTeX request lasts for that command, including when a save
fails. A selected sheet includes artwork in its document bleed even
where that bleed overlaps the next artboard. `pdf-latex-page-smoke.py`
checks graphics, text positions and file preservation without running
TeX.

The overlay for one artboard uses the PDF sheet size, including any
document bleed. It places the graphics page once. When graphics occur
both before and after text, the single page cannot preserve every
stacking relationship. PROOF flags this in the export report. Use
embedded text or outlines when the original stacking is essential.

## Hyperlinks

**Preserve hyperlinks** in General starts on. Clear it to omit the link
annotations from this PDF, leaving the artwork as drawn. Summary shows
the choice. Save PDF or OK accepts it, Cancel discards it. Each PDF row
in Export can have its own setting.

An SVG anchor can name an object or artboard in the document, a web
address (`http` or `https`), a mail link (`mailto`) or a telephone number
(`tel`). With both SVG attributes present, `href` wins over `xlink:href`.
PROOF writes borderless, nonprinting links within the exported bleed or
trim. Printer's marks are outside the clickable area. Export does not open
the links. The export report groups missing destinations and unsupported
links, including file paths, without copying their addresses into the report.

This option applies to the PDF writer, including the PDF for a LaTeX
overlay. It does not change the hidden annotations in an Illustrator copy.
`pdf-page-bleed-smoke.py --only links` checks the targets and areas on two
pages. It also compares the rendered sheets with and without hyperlinks.
A link or its destination can lie wholly in an exported bleed. If more
than one page contains the destination, a page containing it inside trim
takes precedence. Just touching a trim edge does not count. A link to an
object that extends into the marks lands at the top of the printed part.
Choosing trim alone leaves off those edges and warns
about any visible links to omitted destinations. Use `--only bleed-links`
to check this with printer’s marks and a colour bar.

## Layers

**Preserve visible layers** in General starts on. Visible named layers
are then optional content groups in the PDF. A PDF viewer can offer
them as switches. Turn the option off to omit these switches. The
artwork, clipping and blending stay the same. Hidden artwork stays out.
Ordinary groups and unnamed layers have no switches. A [linked PDF](PROOF-placed-pages.md#layers-in-a-linked-pdf)
keeps the layers its placed pages need for visibility and printing,
even when switches are off. Turning switches off does not strip hidden
content from linked files.

The choice belongs to the PDF preset and to each PDF row in Export.
Presets saved before the option was added keep the previous default.
The PDF page in a native Illustrator copy keeps its layers independently.
`pdf-page-bleed-smoke.py --only layers` reads the marked content around
each painted shape, checks the catalogue and compares two rendered pages.

## Compress text and line art

On builds using the bundled PDF writer, **Compress text and line art**
is on by default. The setting belongs to the PDF preset and each Export
row. Old presets and rows keep compression on. Uncheck it to leave the
drawing commands readable in the file. The PDF may grow, with no change
to print quality.

This controls the drawing commands PROOF writes for pages, Forms, tiling
patterns and the outer Form of a placed PDF. Resources copied from a
placed PDF keep their own filters. Image data, embedded fonts, thumbnails
and the PDF’s internal object streams keep their own compression. Native
Illustrator pages and LaTeX overlays keep compressed commands.

`pdf-content-compression-smoke.py` compares decoded drawing commands,
searchable text, embedded fonts, image samples and rendered pages for
PDF 1.7 and 2.0. It also checks the two kinds of copied Form, a blank
page, page thumbnails and the Illustrator and LaTeX exports.

## Lossless RGB pictures

In **Compression**, **Optimize RGB pictures without losing detail**
tries another way of storing a picture’s existing pixels. The bundled
writer compares ordinary Deflate with Deflate after TIFF horizontal
prediction. It uses the second stream only if that saves at least 128
bytes to cover the extra PDF dictionary. Resolution stays the same.

This applies to opaque 8-bit DeviceRGB pictures without a profile,
up to 16 MiB of raw samples. JPEGs, grey, CMYK, masks, transparency,
16-bit samples and images supplied as compressed streams keep their
usual encoding. The choice is off by default and independent of text
compression. Presets and Export rows remember it. It has no effect
on native Illustrator saves or LaTeX overlays.

`pdf-rgb-prediction-smoke.py` checks PDF 1.7 and 2.0. It reconstructs
the original samples, compares unchanged streams for excluded pictures
and compares both page renders at the same size. It also reopens the
PDF in PROOF and verifies the colours, opacity and row order of the
linked and embedded test pictures.

## Monochrome PNGs

Turn on **Keep monochrome PNGs at 1 bit** in **Compression** for
scanned line art saved as black and white. Each pixel stays black
or white and the original dimensions stay the same. The PDF uses
one bit per sample and lossless Flate compression. The final file
size depends on the image.

This option works on directly placed, linked or embedded, opaque
1-bit grayscale PNGs. It excludes palette images, profiles, colour
tags, masks, spot inks, retained samples, interlaced files and
pixelated rendering. A grayscale photo or a colour picture is never
converted to black and white. Grayscale JPEG and resolution settings
do not apply to these 1-bit pixels.

The option starts off. It is stored in presets and Export rows.
Illustrator copies and LaTeX overlays keep their own handling.

## Reduce picture resolution

Under **Compression**, **Downsample RGB PNGs** and **Downsample
grayscale PNGs** both start at **Off**. Choose a target for each
kind separately. For example, you can shrink color photographs while
keeping the original resolution of grayscale scans. Reducing resolution
discards detail in the exported PDF. It leaves the source drawing and
linked files alone. Keep both options off when the printer wants the
original pixels.

| Target | Reduce only above |
| --- | --- |
| 300 ppi | 450 ppi |
| 150 ppi | 225 ppi |
| 96 ppi | 144 ppi |

A 300 × 150 pixel picture placed half an inch wide is 600 ppi.
At the 300 ppi setting it becomes 150 × 75 pixels. The same picture
placed an inch wide stays at 300 × 150. A cropped picture uses its
size before cropping. Like Print Preflight, the writer measures the
lowest resolution across all directions, including after a shear.
It keeps the placement and clip, never enlarges the pixels and rounds
fractional dimensions up. Each reduced size of a linked picture can
be reused separately.

The bundled writer applies a bicubic filter to ordinary, opaque
8-bit RGB and grayscale PNGs without a profile or other colour tags.
Reduced grayscale pictures keep a single gray channel. The options
exclude interlaced PNGs, other file types, retained print
samples, pixelated rendering, masks, markers, patterns and clones.
It leaves a picture alone if eligibility is uncertain. Limits include
16,777,216 pixels per source, 65,536 pixels on either
axis, 64 MiB of encoded PNG and a 12 MiB working row buffer. A single
export processes up to 67,108,864 source pixels across reductions.
Lossless RGB optimization applies only to RGB pictures.

A preset or an Export format row remembers both choices. Older rows
keep any saved RGB setting and leave grayscale reduction off.
Native Illustrator output and LaTeX overlays
always skip this step. The choice does not change the resolution of
rasterized effects. Use `pdf-rgb-downsample-smoke.py` to check sizes,
image reuse, excluded pictures and the two other writers.

## JPEG quality for RGB PNGs

Use **Compression > JPEG quality for RGB PNGs** for a preview copy
where smaller photographs matter more than fine detail. It starts
at **Off**. Even **High (95)** can blur small lettering and sharp edges.
**Medium (80)** and **Low (60)** trade more detail for compression.
For flat colours or line art, lossless compression can also produce a
smaller file. Check the result before sending it to print.

This choice keeps the picture dimensions unless you also choose
[downsampling](#reduce-picture-resolution). The writer resizes first,
then encodes the result once, with full colour resolution (4:4:4).
The same eligibility and work limits apply as for downsampling.
A JPEG side cannot exceed 65,500 pixels. An encoding failure leaves
the pixels at the selected size with lossless compression and adds a
warning. Existing JPEGs keep their compressed bytes. The source
drawing and linked pictures are never rewritten.

The bundled writer offers these choices when built with JPEG support.
Saved presets and Export rows remember the quality. Older presets and
rows with saved settings start with this option off. The Adobe settings
review warns when an existing JPEG choice will remain active. Native
Illustrator saves and LaTeX overlays ignore it.

`pdf-rgb-jpeg-smoke.py` checks the actual compression and dimensions
in the PDF, including repeated placements and retained CMYK samples.

## JPEG quality for grayscale PNGs

Use **Compression > JPEG quality for grayscale PNGs** to make a smaller
copy of a grayscale photograph. It starts at **Off**. Choose **High
(95)**, **Medium (80)** or **Low (60)** separately from the RGB choice.
Grayscale JPEGs keep one channel. Use **Off** for scanned type and
fine lines where sharp edges matter.

Only opaque, untagged 8-bit grayscale PNGs qualify. A profile on the
placement, retained print samples and even partial print metadata
protect both RGB and grayscale pictures from resizing and JPEG encoding.
The writer applies any selected grayscale reduction first. The same
limits, preset rules and exclusions as for RGB apply. The review of a
local Adobe settings file lists any JPEG qualities it leaves active.
It does not infer a quality from the file's compression method.

The `gray-choices`, `gray-placements`, `gray-exclusions` and
`gray-bypass` groups in `pdf-rgb-jpeg-smoke.py` check the single
channel in both the PDF and the compressed stream, quality, dimensions,
protected pictures and unchanged Illustrator and LaTeX output.

## Keep grayscale ICC profiles from PDF pictures

This **Output** option starts off. Leave it off when retained grey
pictures should print as DeviceGray. Turn it on when the printer wants
the original grey ICC profiles. Colour management can then use more
than one ink for a grey picture. Summary reminds you of this choice.

PROOF checks the original levels, preview and profile together.
Eligible pictures keep their grey samples and profile bytes. The
picture’s alpha remains separate. A CalGray picture has no ICC profile,
and a working SVG made before this check may lack the association.
These pictures keep their levels and appear together in the warning.
See [grey pictures](PROOF-cmyk-pictures.md#grey-pictures-on-a-cmyk-page).

PDF presets and individual Export rows remember this choice. Older
presets start with it off. Copying Adobe settings leaves it alone.
Illustrator copies and LaTeX overlays do not use it.

## Fast Web View

Choose **Optimize for Fast Web View** in General for a standalone PDF
that a web viewer can start displaying before it downloads every page.
The web server and viewer must support this. The option starts off.
Presets and Export rows remember it. It stays off in older rows and
presets. A LaTeX overlay or the PDF page inside a native Illustrator
file never uses this option.

PROOF finishes the drawing, placed pages, spot images and optional
thumbnails first. It then runs [qpdf](https://qpdf.readthedocs.io/en/stable/cli.html)
on that draft with `--linearize --stream-data=preserve`. This preserves
the PDF version and the compression choice for drawing commands.
The file layout and object numbers can change. PROOF checks the version,
linearization dictionary, length and hint tables before replacing the
destination. Each helper call has a two-minute limit. A timeout, warning
from qpdf or export error leaves the destination alone.

### Optional Windows x64 helper

This build checks for a local helper. It does not download or install
one. If it is absent or fails verification, General explains why the
option is unavailable. Clear an existing request to save an ordinary
PDF. An explicit request in a noninteractive export fails in this case.

1. Use the portable `qpdf-12.4.4-msvc64.zip` from
   [the qpdf 12.4.4 release](https://github.com/qpdf/qpdf/releases/tag/v12.4.4).
   Verify its SHA-256 against the signed release checksums. This build
   expects `1923ff288877af3ed67dcf3cfa2ef17eebb7e7b230f6775beeb2aa85dbd6cdad`.
2. Create a folder named `qpdf` beside the editor executable in a trusted
   installation. From the archive’s `bin` folder copy only `qpdf.exe`,
   `qpdf30.dll`, `msvcp140.dll`, `vcruntime140.dll` and `vcruntime140_1.dll`
   into it. Keep this folder dedicated to those five files.
3. Reopen PDF options. PROOF checks all five files before use. Another
   copy of qpdf on the system search path has no effect.

The focused check is `pdf-fast-web-view-smoke.py`. Use `--only unavailable`
without the helper. With it, `--only enabled` compares PDF 1.7 and 2.0,
including artwork, output profile, layers, links, printer’s marks and
thumbnails. `--only ink` checks 16-bit spot samples, tint, coverage and
the two excluded formats. `--only failure` checks new, existing and open
destinations and an incomplete drawing. Give each run its own folder.

## Page thumbnails

Choose **Embed page thumbnails** in General to add a small picture of each
exported page. Some PDF viewers use these pictures. Others draw their own.
They take extra time to generate. The factory setting is off, as it is for
older named presets and Export rows. The option requires Poppler with Cairo.
A native Illustrator copy and a PDF under a LaTeX overlay omit thumbnails.

PROOF draws each finished page after adding placed PDF pages and spot
pictures. Each preview has an opaque white background and measures 128
pixels on the longer side. It shows the bleed and marks on that sheet.
Use the full PDF for inspecting print colour, separations and overprint.

For this option PROOF writes a temporary file beside the destination.
It replaces the destination only after adding every preview. The previews
and the PDF update are each limited to 64 MiB. If the limit is reached,
choose fewer pages or turn off the option. On failure the old file stays
in place. The checks in `pdf-thumbnails-smoke.py` compare the previews
against rendered pages and verify links, page objects, content, file
replacement and error handling for generated documents.

When exporting only some artboards with bleed, a pattern tile or marker
can use a clone whose original sits on an omitted artboard. PROOF keeps
the required shape as a definition in the export copy. It stays in
the pattern or marker without adding a separate copy of the original to
the sheet. The `--only range` check compares two such pages and their
thumbnails, including the marks and the exported layer list.

## Per-side bleed

In Marks and Bleeds, turn off **Use document bleed** to set the top,
right, bottom and left independently in points, from 0 to 1440 pt per
side. These physical amounts apply to every exported artboard. **Link
sides** applies your next valid edit to all four sides. Turning the link
on or typing a value that is rejected leaves the other amounts alone.
Loading a preset unlinks the fields. Applying a `.joboptions` file keeps
**Link sides** as it is unless the bleed mode or amounts change. In that
case the fields become independent, so you can adjust one side without
overwriting the others.

Each named preset and Export row keeps its own amounts. Older settings
with document bleed off keep zero on every side. An export that drops any
of the document's bleed warns for the affected page. A wider boundary
can include artwork or hyperlinks that were outside the saved bleed.
PROOF leaves the artwork and document settings unchanged. Extra space
is blank wherever the artwork ends.

An export fitted to an area omits the override. The PDF inside a native
Illustrator file and the PDF used with a LaTeX overlay keep the document
bleed. The tests in `pdf-custom-bleed-smoke.py` compare the page boxes,
art, links, printer’s marks and thumbnails. Its `--only selected` case
checks a band that also lies inside an omitted artboard. With
`--only shifted` it also checks single and combined PDF exports from
scaled drawings with a nonzero SVG origin. Explicit views locate each
artboard in SVG coordinates. Without them the original viewport still
frames the drawing.

## Printer’s marks

**All printer’s marks** selects the available marks together. A dash
means that only some are selected. Click once to select the rest or
click the checked box to turn them all off. Each individual choice,
the offset and the trim weight stay with the preset and Export row.

**Trim marks** in Marks and Bleeds is off by default. It adds two Roman marks at each corner of every
page, in line with the trim. Each mark is 18 pt long. **Offset** sets the distance from the trim
(0 to 144 pt, initially 6 pt). A wider bleed on any side moves that side's marks out to the edge of
the bleed. **Mark weight** sets the thickness (0.1 to 2 pt, initially 0.25 pt). Both accept
hundredths of a point. Summary shows the chosen sizes. Each PDF row in Export keeps its own sizes,
including when the marks are turned off.

**Bleed marks** adds 18 pt lines aligned with the outside of the included
bleed. It starts off. The lines use the same weight as trim marks and
print on every plate. Choose document bleed or enter your own amounts.
A page without bleed gets no extra lines or space. If a trim line
would overlap a bleed line, one line marks both edges. With bleed marks
alone you see the four sides of the bleed box, including any sides
that meet the trim.

If you set all four bleed amounts to zero, both **Marks and Bleeds** and
**Summary** explain why the bleed marks will be omitted. The checkbox
stays on. Enter a positive amount on any side to include them again.
Other marks still print as selected.

The offset stays a minimum measured from the trim. Where the page has
bleed marks, all the marks also clear the bleed by at least 2 pt.
Check the sheet size if the printer has a tight paper limit.
`pdf-bleed-marks-smoke.py` checks five artboards, including uneven
bleed, combinations of marks, the artwork clip and link destinations.

**Registration marks** is independent and also starts off. A circle with a cross through it sits at
the middle of each side of the trim. The radius is 5 pt, the cross is 14 pt across and the stroke is
0.25 pt. Both kinds of marks share the same minimum offset. A registration target normally fits in
the same 18 pt strip as the trim marks. On a short side it can move out one strip to clear them.
The sheet grows only where needed. The trim lines stay at their original distance and the link
rectangles and destinations follow the page.

The marks are in Registration (`/Separation /All`), so they print on every plate. The page grows to hold
them. TrimBox is still the page and BleedBox the bleed that is included. The artwork is clipped to the
bleed, so nothing beyond it shows beside the marks. With the option off the PDF is written as before.

**CMYK colour bar** adds eight 14 pt squares below the page. Cyan, magenta,
yellow and black each have a solid patch followed by a half-strength patch.
The patches use DeviceCMYK even in an RGB document. Each prints on its own
process plate and leaves spot plates clear. The bar alone uses no Registration
ink. Use it to inspect separate inks at a glance. Calibration requires a
dedicated target.

The bar sits in its own 18 pt strip, centred below the trim and clear of
the bleed, offset and other marks. A very narrow sheet widens to fit it.
The option starts off, including for presets and Export rows saved before
the option was available. It can be selected independently of the other marks.

**Page information** prints the sheet number and total, then the trim size
in points. For example, `2/3  144.00 x 72.00 pt` identifies the second of
three sheets. Exporting that sheet alone produces `1/1`. The label uses
only these numbers, without the file name or the artboard name.

The label prints on all plates in Registration. It uses vector strokes
and needs no font. An 18 pt strip above the other marks keeps it clear of
the artwork. The label shares Offset and can widen a narrow sheet. Page
information is off by default, including on older rows and presets.

Only pages of the document are marked. An export of a selection, a layer, the drawing or a custom area
has no printer’s marks, and neither has a native Illustrator file or a PDF with a LaTeX overlay.
For a drawing without named artboards, choose **Artboards** in Export to mark the root page.
The default page export on the command line also uses the saved option. Area exports report
when they leave out requested marks. They keep the saved choice for the next page export.
For a standalone PDF of a drawing with several artboards, `--export-id`, `--export-area`
and `--export-area-drawing` fit one page to the requested extent. Use `--export-id-only`
to hide other artwork within the rectangle. Use `--export-page` to select artboards.

`pdf-page-bleed-smoke.py` covers the page boxes, the marks and their ink, hidden artwork around the bleed
and exports without a page. `test_pdf-export-settings` covers the setting and where the marks go.
`pdf-trim-plates-smoke.py` measures all eight trim marks and four registration targets on
four process plates and a named spot plate. It checks both options separately and together.
It also checks that the same drawing saved as a native Illustrator file has no marks.
`pdf-colour-bars-smoke.py` checks the eight patches on the separated plates,
the alignment of the links, tiny pages and exports that omit the bar.
`pdf-page-information-smoke.py` checks the label on each plate, page
numbering after selection and the positions of artwork and other marks.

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

Unlinking a clone preserves `display="none"` on its source, placement
or an intermediate copy. This also applies when converting text or strokes
to paths for PDF. On older builds a hidden clone could print after unlinking.
Check the finished PDF before sending it to print.
The `--clone-display-only` case in `pdf-outline-smoke.py` renders
three PDFs with live text, outlined text and outlined strokes. It
checks both empty and painted areas.

## Lines through the gaps in dashed strokes

A PDF viewer can draw a device hairline for a filled path with no area.
For a dashed stroke that line could print in the gap between two dashes.
PROOF omits single straight segments and horizontal or vertical subpaths
from the fill. It still draws their strokes. A shared path can contain a
line as well as an open curve or a closed shape. The other parts retain
their fills, including both lobes of a figure eight. Preflight applies the
same test. `pdf-line-fill-smoke.py` checks the path operators and all four
process plates in PDF and in the PDF page of an Illustrator copy.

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

A small hole can become visible when the clipped object is stretched. To preserve
those holes, PROOF first tries the same geometry engine used for Unite when it
joins overlapping children, combines different fill rules or intersects
clip outlines. It keeps the curves and
the direction of the holes in the clip's own coordinates. A pair with more than
128 segments, an unsupported curve or an inconclusive calculation uses the
older polygon operation. That fallback can still lose very fine detail.

An SVG `transform` on a `clipPath` applies to all its children, after their own transforms.
With `objectBoundingBox` the result is then sized to the clipped object. The canvas, bounding
box and printed outline use that same order. The native writer also applies the definition's
transform to the supported single user-space path. It still refuses box-relative clips.
`clip-definition-transform-smoke.py` compares both coordinate systems with hand-placed rectangles.

A `clip-path` on a `clipPath` intersects the combined outlines of its children.
This follows the [SVG clipping rules](https://www.w3.org/TR/css-masking-1/#elementdef-clippath).
For a box-relative second clip its reference box encloses the children in the
first definition's own coordinates. A child excluded by `display:none`
does not enlarge this box, even if it is a group. A transparent shape
still contributes geometry. Moving a clipped object carries both clips
with it. The native writer refuses this combination. The 25 cases in
`clip-definition-intersection-smoke.py` compare canvas, SVG reload, PDF and
PostScript with exact rectangles, including an empty result, a pair of
siblings, a CSS reference, invalid references and a narrow hole stretched
4096 times. At a scale of 1,048,576, even rounding a path or matrix to
six decimal places moves a visible edge. PROOF writes both as fixed
decimals with enough digits to recover the original values.

A nested SVG has its own viewport. A picture larger than that rectangle
is clipped on screen, in PDF and in PostScript. Following the
[SVG overflow rules](https://www.w3.org/TR/SVG2/render.html#OverflowProperty),
an explicit `overflow="visible"` or `auto` can let it extend outside.
Zero width or height hides the contents. The viewport and an authored
clip apply together. Authoring remains possible beyond the edge.
The Illustrator writers use an editable rectangular clip for supported
viewports and refuse a zero dimension. `nested-svg-viewport-smoke.py`
compares nested drawings against explicit clips, including rotation,
shear, a sliced view box, clones and a second clip.

In EPS and from Print, masks were drawn at 72 ppi. They take the resolution of filter effects now, and that is
300 ppi for Print (it was 72) and the default for EPS and PostScript (it was 96), as for PDF.

**Blurs, shadows and other effects on something turned** printed turned twice and squashed in a PDF. An effect is
exported as a picture of the object as it stands on the page, and that picture was then turned with the object
once more. It goes where it stands now, at its true size; it was up to a pixel too small, in EPS and Print
too. A clip on such an object was in the wrong place as well.

Checks: `SPItemTest.ClipLetsThroughWhatShows`; `pdf-clip-smoke.py`, 48 clips, masks and effects, each on a shape
and on a group, screen against PDF and PostScript at three times the size.

## Underlines on text paths (2026-12-27)

A single numeric shift on a regular curve and an unshifted run on
a [simple bend](PROOF-type.md) can retain their solid underline and
strikethrough. The PDF writer warns if a requested solid line is
missing on visible path lettering, with live text or text converted
to paths. A common solid line can continue across a change of letter
colour at a bend. A separate warning identifies a gap between two
independent solid lines at a simple bend, even when both sides print.
Both checks allow extra bends beyond the ends of the lettering.
The check uses the same [limits as Print Preflight](PROOF-preflight.md).
PROOF leaves the two styles intact. Check the named objects before
printing.

## Paint, underlines and effects print as they show (2026-12-25)

A sheet with every kind of paint, stroke, marker, effect, line under type and blend was drawn on screen, as a PDF and as
PostScript, which EPS files and Print share. What differed is fixed. All of it came with Inkscape.

Lost or wrong in every file:

- **Underlines, strikethroughs and overlines were not printed at all**, and Object to Path left them out too. They print
  now, in all their styles and colours, and become shapes of their own when type is turned into outlines. Type
  imported from an `.ai` file has them as well.
- **A gradient with no colours in it** (one whose stops are gone, or linked to one that isn't there) crashed the export. It
  paints nothing, as on screen.

In a PDF:

- **A half-transparent object with a shadow or a blur** printed too pale: its opacity was applied twice, and so was
  that of the groups around it. Such an object also took a mask of the group it is in twice.
- **A hatch** (Fill and Stroke, "Pattern and hatch fill") printed solid black. It prints as its lines.
- **A gradient on type** was fitted to everything else that uses the same gradient. It is fitted to the type, all of it,
  as on screen. A word with a paint or an opacity of its own follows the same rule. Where one
  line or word had a gradient or pattern of its own, it wasn't printed at all.
- **A repeating or mirrored gradient** used by more than one object was placed by the box around all of them.
- **A line set to be solid inside a dashed group** printed dashed. Type with a single dash length printed solid.
- **A dash could print where the gap belonged** when a pattern had an odd number of lengths.
  PROOF writes both halves of the repeat so PDF readers can place the starting point correctly.
  This applies to shape strokes, text and strokes in pattern tiles.
- **Sharp corners of stroked type** got PDF's miter limit of 10 where nothing sets one, as shapes did before.
- **A drawing inside the drawing** (an `<svg>` in another, from other programs) ignored its place, size and view box.
- **A pattern on an object with a fading gradient stroke** let the pattern's colours decide how opaque it was.
- **An object with both a fill and a stroke, one of them fading out:** the fading one made holes in the other. Each has its own
  opacity now.
- **Clones of a masked object, and masked art in a pattern,** printed without the mask.
- **A half-transparent fill set on a group or a clone** made the pictures, markers and hatches in it half-transparent as well, or
  counted twice.
- **Markers that take their colour from the line** (`context-fill`, `context-stroke`) printed black or in another object's
  colours on clones and in groups.
- **Markers on a line with neither fill nor stroke** weren't printed.
- **See-through type:** where runs of it touch, or it has both a fill and a stroke, PDF's own rule for text (text knockout) let one wipe
  out the other. PROOF paints each run separately. With a fill it can keep selectable text for the fill and outline
  the stroke, so a word extracts only once. A plain translucent stroke by itself can stay selectable too.
  Its opacity applies to the whole run so overlapping letters in that run have the same ink density.
  This route requires left-to-right horizontal type, a solid colour and an ordinary pen. Dashes, even strokes,
  complex glyph order and unsupported transforms use the outline route. With embedded fonts the glyph
  positions already include tracking. Adding PDF character spacing again would move the letters twice.
- **A smooth mesh** (type `bicubic`) printed as an ordinary one. It is smoothed as on screen, but in its own inks, so a mesh in CMYK stays in them.
- Pen settings that come from a group are now written again inside every see-through object. Some viewers and Poppler, which Inkscape
  opens PDFs with, don't carry them in.
- A gradient or pattern that can't be made for the PDF is left out and named in the export report. It was solid black.

In EPS and from Print:

- **A gradient on type** came out as its last colour alone, and half-transparent type was applied its opacity twice.
- **Blend modes** did nothing for objects in a clipped group, for clones, and for objects with a shadow or an opacity below 100%.
- **The opacity of a pattern or a hatch,** and see-through art in one, was ignored: it printed at full strength.
- **Letters that touch or overlap** showed the overlap when their fill or stroke is see-through. Each was painted alone; a run of
  type is painted at once now, as on screen.
- **Shadows and blurs in a pattern** were lost, and a marker with one was drawn on the first point only.
- **A hatch measured by its object's box** was drawn many times over.
- **A gradient turned within its object's box** was turned about the wrong point.
- **An object with both an effect and a mask** was drawn small, in a corner.
- `isolation`, a mesh's fill opacity and a pattern's own fitting (`preserveAspectRatio`) were ignored.

On screen as well, two rules of SVG: a pattern placed by its object's box starts at the box's corner, not at the page's, and a
gradient with no length is its last colour. The opacity set for an underline's own colour shows, and a styled underline without a
colour of its own, which drew nothing, is drawn in the type's colour. **A shadow or blur on type was drawn twice**, so shadows
looked darker than set. They look lighter now, and print as they look.

Type inside a marker, or in an object whose clone recolours it, can take its colour from the line or the clone (`context-fill`,
`context-stroke`). The canvas, EPS, Print and PDF draw it. Object to Path keeps the context
keyword when outlining the source text. When it unlinks a clone, the new paths take their
colours from that instance. The source and the other instances keep their own paints.
Outlining the shared text also keeps explicit paint choices on each run.
For example, a letter with no stroke keeps that choice when its clone
supplies a coloured pen. An unspecified fill still follows the instance.

With **Convert text to paths**, check the export report for missing
characters even when most of a word looks right. If the layout reports
a missing glyph in visible text, the warning lists the affected objects
together. The PDF can still be written. Choose a font that covers those
characters and check the result again. Print Preflight can also flag
them before export.

An SVG text span with zero opacity or hidden visibility leaves space in
the line without printing. A child can restore visibility, but cannot
undo zero opacity on an enclosing span. The same rules apply to
the span's underline and strikethrough. For text used to clip other
artwork, a transparent glyph still contributes its silhouette.

For ordinary solid text, partial opacity on a span applies once to
the letters, strokes and decorations inside it. Two overlapping
letters in a single 50% span share that opacity. Put the letters in
separate 50% spans and the overlap is darker. A 50% span inside
another 50% span prints at 25% on an otherwise empty background.
This works with live type and **Convert text to paths**.

Check the export warnings for stories that combine partial span
opacity with other effects, overprint, masks, gradients or patterns.
Where the span opacity cannot be kept, the letters can print too
dark. Whole-text opacity still applies to the entire object.
Separate fill and stroke opacity remain available. A warning can also
apply to a painted underline across blank spaces. A plain space on
its own draws no ink. When outlining clones, check the placement
named by the warning. Unused text templates inside definitions
and fully hidden placements are excluded.

Object to Path keeps gradients and patterns where they were, and leaves underlines undashed when the type has a dash.

**How it works.** The canvas, the PDF and Cairo's outputs now ask the same code for the same thing. `Layout::decoration`
gives the lines of a span of type, `create_drawing_paintserver` a gradient's stops and place, `sp_generate_item_bitmap`
the picture of one object by itself, without what the things around it do to it. In the PDF a paint gets a `PaintFrame`: the
object's box, all it must cover, and where it stands in the content stream, because a PDF pattern doesn't
follow the transforms before it. Each fill and stroke is a layer with its own opacity or soft mask (`DrawContext::begin_layer`).

Two pens look different on screen at every zoom and are left alone: `vector-effect: non-scaling-stroke` and
`-inkscape-stroke: hairline`. An enlarged low-resolution picture is smoothed on screen and shows its pixels in print.

A fading gradient can be reused with several fill or stroke opacities.
The PDF keeps a distinct mask for each amount, even when two values
differ by less than a percentage point. `pdf-gradient-opacity-smoke.py`
compares both paint orders on the spot plate.

A marker can take a patterned fill or stroke from its line. Each display of the marker
uses its own tiles, including for text inside the marker. A second line using the same
marker can still have its own solid colour. Use `--only marker-context-pattern
marker-context-pattern-text` for the two comparisons.

When a pattern uses the bounds of the shape, each marker child sizes
the tile to its own bounds. Mirroring one child also mirrors its stripes.
`pdf-paint-smoke.py --only marker-context-pattern-box
marker-context-pattern-transform` compares both cases on the canvas,
in PDF and PostScript and after reopening the PDF. The independent
`pdf-tiling-pattern-smoke.py` checks the position of tiled paint on
a rotated PDF page, inside nested Forms and back on the page.

A marker may contain several objects directly or in a group. Its bounds,
PostScript and the print path now include the siblings. A marker sized in
user units still has its own size when the line width is zero. The sheet
for `--only marker-split marker-grouped marker-absolute` compares these
cases in the canvas, PDF and PostScript readers.

`pdf-paint-smoke.py` checks the screen against PDF and PostScript, and type against its
own outlines. Use `--only context-text context-runs` for a clone with swapped fill and
stroke and two differently coloured instances of nested text. The pages of
Inkscape's own PDF test drawings (`testfiles/cli_tests/testcases/pdfoutput`) were compared with the screen as well.
Large picture enlargements can still differ. Poppler rounds the tiles of turned patterns.
Ghostscript places them correctly.

## Opening a PDF again

The internal importer uses the same page transform for artwork and
page boxes. A shifted CropBox or negative media origin, rotated pages
and an asymmetric TrimBox keep their placement. Multiple pages use
their own clipping choices. The `pdf-page-origin-smoke.py` controls
check both rendered bounds and SVG page data. For an independent
rendering comparison, use `ai-hard-stop-output-smoke.py --only page-origins`.

Consecutive outlines and fills may describe one path. They stay
separate across changes in placement, clipping and blending. Supported
direct shadings retain the nonstroking opacity and the overprint flag
on press colours. A transparency group applies its opacity once.
Exporting a gradient with explicit overprint still gives a warning.

Inside an isolated PDF transparency group, a blending object sees
its siblings within the group. It should not pick up colour from
the page behind it. The importer preserves this boundary for simple
isolated groups in both grouping modes. A first opaque Normal group
with no earlier page paint needs no extra boundary. That keeps
ordinary overprint on the page available when printing again.
Knockout groups, mask contents and overprinting inside an isolated
group remain outside this support.

An image and its coverage mask can request different smoothing.
The importer writes `image-rendering:optimizeQuality` for explicit
PDF interpolation and `optimizeSpeed` for nearest sampling. A second
PDF can then carry the same choice for each supported image and
mask. The setting leaves the source pixels and bit depth intact.

Supported spot fills and Classic stops retain fine tints through
PDF reopen. Two Forms using the same local resource name may refer
to different inks. A stencil uses the current fill, and a coloured
pattern tile can have its own named fill or stroke. An opacity mask
supplies coverage and contributes no named plate. Grey shading
functions used for that coverage retain small changes next to
transparent and opaque stops. The `fine-coverage` controls read the
function endpoints as well as the reopened stops, since these
differences can be invisible in an eight-bit preview.

## Which artwork paints

A shape or image with computed `visibility:hidden` or `collapse` contributes
no paint to the page. A hidden shape in a clip contributes no clipping
area. A group or clone can still contain a child with `visibility:visible`.
The editor keeps hidden geometry for sizing, including the coordinate
system of a clip on a group. `display:none` still excludes the whole tree.

Flat fill and stroke colours can have their own alpha channel. The modern
writer multiplies that alpha by the corresponding fill or stroke opacity.
For example, black at 40% alpha and 50% fill opacity covers 20% of white
paper. A second, independent stroke can still cover the fill. Group opacity
applies to the result. A transparent operation leaves the other paint and
the markers alone. The same rule applies to live text.

`paint-visibility-smoke.py` checks the canvas rendering, PDF and PostScript.
`NativeSaveKeepsIndividuallyHiddenArtworkOutOfItsPdf` checks that the private
Illustrator records keep hidden images and paths editable on reopen.

## Found, open: type comes into Illustrator as outlines

Illustrator opens a CapyPDF PDF's text as paths, not type; the same drawing from the Cairo writer
opens with its text editable. Ruled out one at a time, each variant drawing identically: the font
in `/FontFile3 /OpenType` rather than `/FontFile2` (moved: still paths), the page's isolated
transparency group (removed: still paths), the form holding the page (drawn on the page itself:
still paths). Left: the font as CapyPDF writes it, a CID font by glyph ids whose subset keeps only
`cmap`, `glyf`, `head`, `hhea`, `hmtx`, `loca` and `maxp`. Native `.ai` saving isn't affected:
Illustrator reads its records.

PROOF now embeds the TrueType subset under `/FontFile2`, with its decoded
length and a format 6 `cmap` carrying the actual subset glyph numbers. This
removes Poppler’s font-type warning. CFF subsets still use `/FontFile3`
with `/CIDFontType0C`. The synthetic checks in `variable-font-export-smoke.py`
verify the embedded fonts on the PDF and native Illustrator pages. Editable
text on opening a standalone PDF in Illustrator remains a separate issue.

### Windows font folders

The Windows editor and console launcher request UTF-8 for their own process.
On Windows versions that honour this setting, Fontconfig and FreeType can
open a font even if its filename or folder uses characters outside the
system code page. This includes folders added in Preferences. No Windows
settings are changed. Inkview retains its existing manifest. On systems
that ignore this setting a font can still be missed. Check for missing
fonts in Print Preflight before sending a file out.

For older Illustrator picture links the importer tries the UTF-8 name first
and still checks the system's legacy encoding if needed.

`testfiles/cli_tests/unicode-font-export-smoke.py` takes `--inkscape`,
`--dll-dir`, `--data-dir`, `--pdftoppm` and a fresh `--output` directory.
It uses fontTools, Pillow and pypdf to compare generated TrueType and CFF
fonts in plain and non-Latin paths. It checks the actual matched files,
searchable text, embedded font subsets, rendered pages and editable text
on reopening a native Illustrator file. On a Windows-1252 system it also
checks the choice between two possible picture filenames.

## Next

The owner's list for this window and the order: workspace `brief/export-pdf-window.md`.

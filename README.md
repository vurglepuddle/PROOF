# PROOF

Vector & Print Editor with ICC Color Management and Illustrator Interchange

**We have our own Professional Industry Standard at home.**

PROOF is a heavily modified [Inkscape](https://inkscape.org/) fork focused on
professional vector, print, and production workflows. We're proud of those roots
and grateful to the Inkscape community. PROOF is developed independently, with a
cleaner workspace and a focus on precise color, practical editing, and dependable
file exchange.

![PROOF with its editable launcher artwork open on the canvas, tools on the left and Properties, Stroke and Layers panels on the right](doc/screenshots/proof-workspace.png)

## From artwork to press

The features below describe the source on this branch. An earlier build
may offer fewer controls.

1. **Set the document color.** Use **File > Document Color Mode** to
   convert between RGB and CMYK. To assign a profile while keeping the
   channel values, use [Document Properties > Color](doc/PROOF-document-colors.md).
   PROOF SVG stores the profile and process channels. To preview an
   output profile, [set up the simulation](doc/PROOF-document-colors.md#preview-an-output-profile)
   and toggle **View > Color Management**. This affects only the display.
2. **Choose the inks.** Use [Swatches](doc/PROOF-spot-inks.md) to assign
   a spot to a fill, stroke, Classic gradient stop or eligible embedded
   grayscale picture. Select a stop on the canvas or in **Fill and
   Stroke**. Choose [Tint…](doc/PROOF-spot-inks.md#change-one-tint) to
   change one use of a spot ink. Editing the ink definition updates all
   its linked tints. Searching the list keeps the current paint active.
   To join compatible inks under one name, use **Combine inks**.
   Typing a name alone keeps the inks separate.
   To compare a Lab or RGB spot with its CMYK simulation, use
   **View > [Solid Spot Color Preview](doc/PROOF-spot-inks.md#compare-a-solid-spot-with-process-cmyk)**.
   The choice affects this view only.
   For [mesh fills](doc/PROOF-mesh-objects.md#copy-a-mesh-fill), select
   shapes without meshes, turn on **Copy mesh fills** in the Eyedropper
   toolbar and click inside a mesh. Each shape gets an editable copy.
   Use **File > [Links](doc/PROOF-links.md)** to find a placed picture,
   filter for missing files or replace just one placement.
3. **Check the drawing at print size.** Open **File > [Print Preflight](doc/PROOF-preflight.md)**.
   Review missing or changed links, effective picture resolution, small
   type, thin lines, RGB paint, conflicting ink names and exposed trim
   edges. Filter by page or severity, or press **Ctrl+F** to find an object.
   Open **Report** to copy matching findings and the limits you used.
   Expand the spot ink list
   to see which pages use each ink.
   Set an optional **text margin** to flag live text near a trim edge
   at the final print size. If the printer gives you a **CMYK limit**,
   check individual color mixes against it before export. Choose
   **[Measure coverage](doc/PROOF-ink-plates.md#ink-coverage-in-the-editor)**
   to sample overlapping artwork on a CMYK page. Check the peak, the
   count above the limit and any areas PROOF could not measure.
   Pick a point on the map and switch plates to compare process and spot inks.
   Simple horizontal labels can use different inks on different words.
   If one run is unsupported, the map leaves the whole label unmeasured.
   In **View > Ink Coverage**, expand
   **[Gradient steps](doc/PROOF-ink-plates.md#gradient-steps)** to estimate
   the widest band in each changing ink of an opaque Classic linear CMYK
   fill. Gradients can have several stops, including tints that rise and
   fall. Hard edges are excluded from this estimate. Use it to choose
   where to check a printed sample.
   In Preflight, press **Enter** on a finding to locate the object.
   Edit the drawing and choose **Recheck**.
4. **Plan the files.** In **File > [Export](doc/PROOF-export-window.md)**,
   choose artboards, layers or selected objects. Set raster sizes and
   filename suffixes by format. Review the filenames and replacements.
   For PDF, combine artboards or make a file for each one. Check rows
   marked **Lossy PDF** for picture settings inherited from earlier jobs.
5. **Review the [PDF settings](doc/PROOF-export-pdf.md).** Use the document
   bleed or set each side separately. Add trim, bleed and registration marks,
   a CMYK color bar or page information as needed. **Output** and
   **Summary** show whether the PDF will identify the intended press.
   Summary opens at any warnings. You can copy both warnings and settings.
   Choose [Copy from File…](doc/PROOF-export-pdf.md#copy-settings-from-a-joboptions-file)
   to review supported settings from a local `.joboptions` file. Check
   the picture settings and any skipped press, profile or font
   requests before applying it. Save a preset for the next job.
   Use **Manage…** to rename or remove a saved preset.
   **[Print with trim marks]** includes the document bleed if set.
   **[Small preview]** reduces eligible RGB and grayscale PNGs
   above 225 ppi to 150 ppi. For black-and-white line art,
   [keep a monochrome PNG at 1 bit](doc/PROOF-export-pdf.md#monochrome-pngs)
   without changing its pixel dimensions.
   For online copies, try
   [lossless RGB compression](doc/PROOF-export-pdf.md#lossless-rgb-pictures)
   or [Fast Web View](doc/PROOF-export-pdf.md#fast-web-view). Fast Web View
   requires the optional Windows x64 helper. To discard excess pixels in
   eligible PNGs, [reduce picture resolution](doc/PROOF-export-pdf.md#reduce-picture-resolution)
   separately for RGB and grayscale in the exported copy. For a smaller preview, choose a
   JPEG quality for eligible opaque
   [RGB](doc/PROOF-export-pdf.md#jpeg-quality-for-rgb-pngs) or
   [grayscale](doc/PROOF-export-pdf.md#jpeg-quality-for-grayscale-pngs)
   PNGs. These choices start off and leave the
   original pictures alone.

Print Preflight checks the source drawing. Inspect the finished PDF and
its separations against the printer’s requirements before production.

## Editing and output

- **Calculate in a field.** Type `1/8 in` for a [bleed](doc/PROOF-export-pdf.md#set-margins-and-bleed-with-the-page-tool)
  or corner radius, `2 mm + 3 pt` for a stroke width or `9 pt + 3 pt`
  for [type](doc/PROOF-type.md#font-size-units). Bare numbers use the unit
  shown. For [raster export](doc/PROOF-export-window.md), try `1920px / 2`.
- **Workspace.** Edit anchors with [Direct Selection](doc/PROOF-direct-selection.md)
  and adjust [Live Corners](doc/PROOF-live-corners.md) on the canvas.
  A dot marks each chosen corner. Drag to see the two new anchors
  move, or double-click to enter a radius for the group.
  With **Absolute** rounding on a curve, watch for **Approximate radius**.
  Older builds can display the new fitted outline but cannot adjust its
  live settings.
  With a clipped object selected, use **Object > Clip > Edit Mask**
  to adjust its outline or **Edit Contents** to work on the artwork.
  Properties follows the selection. Stroke and Layers can dock alongside it.
- **Blending.** Select one group or clone in **Layers and Objects**. Turn on
  **[Isolate Blending](doc/PROOF-clip-blending.md#isolate-blending-in-layers-and-objects)**
  to keep the blends inside it. The group's own blend mode still applies to
  the background. Print Preflight flags blends in partly transparent groups
  that may look different in Illustrator.
- **Color.** Keep CMYK numbers through editing and copy/paste. Set the
  rendering intent and black-point compensation. Load `.ase`, `.acb` and
  `.ai` palettes. With the [Illustrator keymap](doc/PROOF-fill-stroke-controls.md),
  press `X` to switch between Fill and Stroke. Press `,` to restore that
  target's last solid color or `.` to fit its last gradient to a selection.
- **Spot plates.** Supported Classic gradients keep their spot plates in
  PDF and on the PDF page of a native Illustrator file, including some
  linear and radial fills mixing one spot with RGB under a solid or
  dashed outline. Reopening a supported PDF preserves fine spot tints
  in solid paints and gradients, including very close stops. See the
  [plate rules and limits](doc/PROOF-spot-inks.md#pdf-plates-2026-10-24).
- **Pictures.** Supported [grayscale, CMYK and single-spot pictures](doc/PROOF-cmyk-pictures.md)
  retain 16-bit samples through PDF output, including matching soft masks.
  Plain embedded grayscale PNGs can stay on one channel in an editable
  Illustrator file. Those records use 8-bit samples. Read the export
  report for reductions and profile changes.
  Open **[File > Links](doc/PROOF-links.md)** to check placed pictures.
  An Illustrator file can supply a sharp preview from its PDF even when
  the original is missing. Relink before printing.
  [Linked PDF layers](doc/PROOF-placed-pages.md#layers-in-a-linked-pdf)
  can stay hidden and still be recoverable in an exported PDF. Remove
  confidential material from the source before sharing.
- **Type.** Edit point, area and ordinary path type, with support for
  selected Arabic and Hebrew layouts and variable-font instances.
  Pink behind one character can mean the chosen font lacks that glyph.
  Select a font that covers it to check again. PDF text can stay
  searchable and selectable, including supported CFF and
  variable fonts. See [Type and fonts](doc/PROOF-type.md).

## Illustrator file exchange

PROOF reads and writes supported native `.ai` artwork without Illustrator
installed. It can preserve editable layers, paths, inks, gradients,
transparency, patterns, meshes, masks, pictures and type.

| Route | What to expect |
|---|---|
| **Open a native `.ai`** | PROOF compares each reconstructed artboard with its PDF page. Unsupported records or a visible mismatch lead to PDF import when artwork is available. |
| **Save As → Adobe Illustrator (native)** | Fresh editable native records together with PDF 1.7 pages. |
| **Save a Copy → Adobe Illustrator 7** | A limited opaque subset on one artboard, without a PDF preview or retained document ICC profile. |
| **Save a Copy → Illustrator interchange (PDF-based)** | A broader RGB artwork copy. Native layers and print-ink identity are lost. |

If **Create PDF Compatible File** was off, PROOF recognizes Illustrator’s
English placeholder on a single artboard. With complete supported records
it opens the native drawing and warns that it could not compare the page.
Check that artwork before printing. Other placeholders and multiple
artboards without PDF artwork remain outside this support.

Keep an SVG working master. If PROOF refuses a native save, it names
the unsupported feature and preserves the previous file. The
[interchange reference](doc/PROOF-ai-interchange.md) lists supported
combinations, conversion warnings, command-line options and known limits.

## V1 interchange milestone

These figures are from the **24 October 2026** qualification on copied
artwork. Subsequent changes use focused checks for the affected features.

| Copied artwork qualification | Result |
|---|---|
| Native imports | **862 of 871 documents** |
| Complete modern `.ai` saves and native reopening | **862 of 862 documents**, covering **1,330 PDF pages** |
| Existing PDF fallbacks | **9 documents**, unchanged |

All copied input hashes remained unchanged. Separate Illustrator controls
checked editability. See the [qualification and limits](doc/PROOF-ai-interchange.md#qualification-and-next-work).

## Still in progress

Advanced type, gradients and meshes, richer masks and patterns, symbols,
link packaging and overprint still have limits. PDF/X conformance, full
press soft proofing and physical print matching remain separate work.

## More information

- [Placed PDF and Illustrator pages](doc/PROOF-placed-pages.md)
- [Native records and import performance](doc/PROOF-ai-native-records.md)
- [Focused Windows checks](doc/PROOF-ci.md)
- [Building from source](doc/building/readme.md) — inherited Inkscape
  guides. Local build scripts and dependencies may differ.
- [Inkscape](https://inkscape.org/) · [Upstream source](https://gitlab.com/inkscape/inkscape)

PROOF is free and open source. Thanks to Inkscape and the many projects
behind our tools and format research. See [Credits](CREDITS.md) and the
inherited [AUTHORS](AUTHORS) list. Licensing is documented in
[COPYING](COPYING).

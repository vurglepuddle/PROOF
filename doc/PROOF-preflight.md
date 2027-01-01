# Print preflight

Open **File > Print Preflight** to check the current drawing. The window
lists problems first, then warnings and anything the inspection could
not check. Pick a row and press Enter or use the button to find that
object on the canvas. A placement of a clone selects the clone. The
report also records the source inside it.

For a tiny mark or a line with no visible width or height, the view
leaves room around the target and briefly outlines it in cyan with a
dark edge. The outline disappears when you zoom, edit the drawing,
change the selection or close the window. It never prints. For an
empty story with a retained text frame, the view still fits the frame.

Select a finding and open **Details** to read the full object and
source names, their IDs, the page and the reason for the finding.
You can select and copy the text. Press Escape to return to the list.
If a measurement spans a range, the details show both ends.

Use **Report** beside the counts for a selectable text version of
the results. Press Ctrl+A and Ctrl+C in the report to copy it. The
text includes the output scale, limits and bleed choice. Overall
counts come first, followed by the findings that match your page,
category and search across the full list, including those beyond
the first 50. Object and source labels are included. Check those
names before sharing a copy.

If the check stopped early, the text says so. If the matching
details exceed 2 MiB, the report shows how many fit. Narrow the
filter to read the rest. Closing the report or editing the document
clears the text in the window. The clipboard keeps anything you
copied yourself.

For a long report, use **Show** above the list to focus on **Problems**,
**Warnings** or **Not checked**. With several artboards, choose a
**Page** to narrow that list. **No page** covers document-wide
findings and objects whose page is unknown. **All pages** includes
both. Each page shows its total across all categories. The counts
under **Show** follow the chosen page.

**Previous** and **Next** move through matching findings in groups
of 50. Switching filters starts at the first match. An empty list
still tells you how many findings the full report has. The drawing
totals and source ink list always cover the full check.

Choose **Find…** or press **Ctrl+F** in the report. Type part of a
description, object label or ID. A clone also matches the label and
ID of its source. Find ignores case, treats punctuation literally and
does not search the words in your artwork. It works within the chosen
page and category. Their counts still describe the full report.

If your selected finding still matches, it stays selected. Press Enter
in Find to move to that row or the first match. Press Enter on a row
to locate the artwork. In Find, Escape clears the text and a second
Escape closes the field. Closing Find keeps the other filters. A new
check or an edit to the drawing clears the search.

The inspection is read-only. Editing the document, changing the scale
or changing a limit clears the old results. Choose **Recheck** to take
another reading. A new check starts with **All findings** and **All pages**.
If a report control you were using disappears or becomes unavailable,
keyboard focus moves to **Recheck**. Editing a limit keeps focus in that
field. Recheck after replacing a linked file on disk, too.
An external change may leave the drawing itself unchanged.

## Reuse limits for another job

Enter the minimum resolution, minimum type size, minimum line width,
text margin and CMYK limit. Open **Saved limits** beside **Recheck**,
enter a new name and choose **Save limits**. The set is available in
your other documents. Output scale and bleed stay specific to the job.
Choose the values with your printer.

Choosing a name shows the five values. **Apply** puts them into the
window, including any disabled limits. Choose **Recheck** to inspect
the current drawing at those values. Nothing is applied automatically
when you open a drawing. A set cannot alter the drawing or its PDF settings.

You can keep up to 64 sets with names of up to 60 characters.
Saving under a new name keeps previous versions. **Delete** asks for
confirmation and leaves the five values already in the window intact.

## Set the final size first

Use 100% when the document already has its print dimensions. For a
drawing made at half the intended width and height, use 200%. That
halves the effective picture resolution and doubles type and stroke
sizes. The starting values below are advisory. Enter your printer's
limits if you have them. If a limit is empty or out of range, Recheck
selects the field and explains the allowed range. The previous valid
setting remains available while you correct it. Resolution is a whole
number. A type size exactly at the minimum passes, including after
converting layout pixels back to points.

In the Print Preflight window, all six fields accept arithmetic. A bare
number uses the unit on the label. Try `50% * 3` for 150% output scale,
`600 ppi / 2` for 300 ppi, or `20mm + 3pt` for a 59.69 pt minimum type
size. A text margin of `1/8 in` becomes 3.18 mm. Resolution and the CMYK
limit must work out to whole numbers. For the other fields, enter up to
two decimal places or let the window round a calculation or conversion
to two places. Recheck and Save limits use the displayed result.
A positive result below the minimum cannot round down to zero and turn
a check off. If a calculation is unfinished or uses the wrong unit, the
field keeps the text for correction.

| Setting | Starting value | What it checks |
| --- | ---: | --- |
| Output scale | 100% | Final physical size relative to the document |
| Minimum resolution | 150 ppi | The least detailed direction after fitting, placement and scaling |
| Minimum type | 6 pt | The smallest transformed em in the laid-out text |
| Minimum line | 0.25 pt | Regular stroke width in the printed direction |
| Text margin | 0 mm (off) | Gap between live text bounds and the nearest trim edge at final size |
| CMYK limit | 0% (off) | Highest sum of the four process percentages in a source colour or supported picture pixel |

If a print provider specifies a limit, enter it as a whole percentage
from 1 to 400 in **CMYK limit**. For instance, cyan 90%, magenta 80%,
yellow 70% and black 75% add up to 315%. A limit of 300 flags that
colour. A mix of exactly 300% passes this particular check.

For the effect of overlapping artwork in a CMYK drawing, choose
**Measure coverage**. It passes the current CMYK limit to
[Ink Coverage](PROOF-ink-plates.md#ink-coverage-in-the-editor), where you
can sample one page after overprint, knockout and opacity. Sampling has
its own resolution at the drawing's original size. It leaves Preflight's
output scale, findings and report alone. Verify the final PDF separately.

PROOF checks the original process values, including CMYK colours with
a profile. A gradient uses the strongest CMYK recipe that contributes
to a visible interval or an end colour. A transparent endpoint can
still supply colour to a visible fade. The check skips wholly transparent
intervals and stops hidden between others at the same position.
A collapsed ramp uses the last stop. For a mesh the check uses
the original corners, counting each shared corner once. It skips
extra points created for smoothing. A mixed or unresolved mesh can
show both an identified high mix and **Not checked** for the rest.
RGB previews, spot ink alternates and Registration do not contribute
to a process percentage. Object opacity does not reduce the sum.

For an eligible CMYK picture PROOF adds the four inks at each pixel
and reports the highest sum in the **original picture**. The strongest
pixel can fall outside a cropped area or past the trim. Repeated uses
share one scan per check. The scan reads verified, opaque 8-bit and
16-bit CMYK samples that PROOF retained alongside a preview. It leaves
the original picture and its profile alone.

Other known CMYK pictures, clips, masks, effects and scans beyond the
limits show **Not checked** for this rule. The scan accepts up to
32,768 pixels per side, 16,777,216 pixels and 16 MiB of retained TIFF
data per picture. One check allows 33,554,432 pixels and 64 MiB of
encoded sample text in total. These limits also apply to failed
attempts. With the CMYK limit off, the report skips this scan.

The final total on the printed sheet can be different. Colour
conversion, overlapping objects, blending and overprint can all
change it. Check the final separations with your print provider.

If the printer asks for 3 mm of clear space inside the cut line, enter
**3** in **Text margin**. A placement with less room gets a warning on
each page it reaches. Text crossing the trim gets a separate message
about possible cut-off letters. Including bleed does not move the cut
line. A text box entirely in the bleed is outside this check.

Use the warning to find the text and inspect it. PROOF measures a box
around the live layout, which can include whitespace. It does not
trace the visible edge of each glyph. Clipping, strokes, decorations
and other artwork can affect what is visible. Outlined lettering,
masks and filtered text are outside the check. An unflagged text
object can still need the printer's attention.

A thin-stroke warning needs an upper bound on the minimum width below
the chosen limit. A lower bound alone leaves the result uncertain. A
tangent on a gap in a dash or under a clip cannot establish that a
visible line is thin. Hairlines depend on the output device. Caps,
joins, narrow filled shapes and registration have separate concerns.

## Reading the report

Expand **Source spot inks** to see which pages use each named ink.
For example, if a two-ink design lists a third name, check the pages
beside it. The names and page numbers are selectable. Quotation marks
make spaces at the start and end of an ink name visible. Similar
names stay separate. The list hides when there are no named inks to
show and clears when the check becomes stale.

The list covers resolved source paints, including Classic gradient
stops and verified spot pictures. It excludes unused definitions,
process channels and Registration. An object in the bleed can count
when that bleed is included. A placement without a reliable page
is marked separately. Overlaps, transparency, the contents of
patterns and the export settings can change which plates actually
receive ink. Inspect a finished PDF before approving its separations.

- **Problems** include missing pictures, stale or unreadable retained
  samples, broken clones, confirmed missing fonts, missing glyphs,
  overset text and invalid page sizes.
- **Linked pictures** can change after opening. A changed timestamp
  prompts a link warning. If the linked file's bytes have changed,
  previously verified print samples are also reported as stale, even
  when the replacement has the same dimensions. The comparison reads
  up to 16 MiB per linked source. Refresh the link and check again.
- **Overset text** can include hidden text after the visible lines of
  an imported frame.
  The check looks for that text even in a completely empty frame.
  A frame with no visible bounds can still be found by object. For
  a directly selected imported frame, **Go to object** can zoom to
  the frame outline even if every character is hidden. A clone is
  still selected by its own ID. PROOF does not zoom to the original
  frame in its place. Selection and the Type tool also show
  **[truncated]** when a frame has retained text.
  A suffix containing only paragraph returns is ignored. If PROOF
  cannot check the stored frame, it flags the layout as unchecked.
  The report does not include the hidden text.
- **Hidden letters** keep their place in the story. Runs hidden by
  visibility or zero opacity are excluded from font, source colour
  and live text margin checks. Ordinary solid text can use partial
  opacity on a span. Combinations the writer cannot preserve, such
  as partial span opacity with a gradient, are **Not checked**
  (`text-span-opacity`). The letters may print too dark. Whole-text
  opacity and separate fill and stroke opacity do not trigger this
  warning on their own. A line drawn under a blank field can still
  carry partial opacity. A space without any visible mark is skipped.
- **Missing lines on path text** (`text-path-decoration`). A warning
  names the text object and source run if an underline or strike with
  solid paint has no geometry along a curved or multi-segment path.
  Check for rotated characters, a discontinuity or a very tight bend.
  The check skips wholly cropped runs, clipping silhouettes, masks
  and lines whose visibility depends on a gradient or pattern.
- **Gap at a bend** (`text-path-decoration-gap`). Two independently
  styled underlines or strikethroughs can stop short of one another.
  The warning names the incoming run when both solid shapes lie clear
  of the join. It checks matching opaque lines on upright left-to-right
  text that changes style at a bend up to a right angle. Either run
  can cross other bends on an open path of up to 32 straight segments.
  The two line shapes must be visibly separated at the join.
  Overlapping ends do not trigger this warning.
  Check other joins, shifted letters, effects, clips and masks separately.
- **Group blending** (`group-blend-isolation`). PROOF blends the contents
  of a partly transparent group on their own. In an editable Illustrator
  file a blend inside it may reach the background. To keep PROOF's
  appearance, select the group and enable [Isolate Blending](PROOF-clip-blending.md#isolate-blending-in-layers-and-objects)
  in **Layers and Objects**. If the group is inside a clone, edit that
  group in the original. Compare the overlap with the exported PDF.
  The warning names the group or placed copy once on each page the
  blend reaches. It checks painted bounds, without testing the colours
  behind them.
- **Knockout group** (`knockout-group`). Two or more children of a
  [group PROOF cannot knock out](PROOF-clip-blending.md#knockout-groups)
  paint on this page. Their overlaps can darken in the PDF. Check the
  named group or copy against the intended result. Each affected page
  gets one warning per placement. This checks which objects reach the
  page, without calculating whether their painted outlines intersect.
- **Warnings** include RGB paint or pictures, white overprint, a font
  substitution, a changed link and sizes below the chosen limits. A
  spot ink's RGB alternate alone does not make the ink process RGB.
  A source in RGB can be intentional. Check how it will be converted.
  A **DeviceN** warning means a picture from the PDF is now only an
  RGB preview. Keep the original PDF to print its separate inks.
  The picture adds no guessed channels to the spot ink list.
- **Ink definitions** are checked across the document, including unused
  swatches and gradient stops. Two definitions of the same ink can
  disagree on the solid colour or printing properties. Similar names
  can also create distinct plates. The comparison accounts for case,
  Unicode variants and spacing. PROOF keeps the original names and
  never merges them here. These are warnings in the source check.
  An invalid or incomplete definition is listed as unchecked. A
  recoloured stop no longer claiming its old ink is excluded.
- For a known raster picture, check the fitted pixels when deciding
  which pages the picture reaches. Empty margins inside the frame do
  not put a warning on a neighboring page. For a rotated or sheared
  picture, the check can exclude a page entirely inside an empty
  corner of the bounding box. It includes even a thin overlap with
  the fitted picture. Cropping changes the visible area while the
  original pixel spacing still determines resolution. A small allowance
  for rounding saved dimensions prevents a picture placed exactly at the
  minimum from being flagged just after reopening. The measured resolution
  and any PDF downsampling decisions stay unchanged.
  Effects, unknown contents and stale samples keep the wider bounds.
- The same corner check applies to the nearest rotated or sheared frame
  of a nested SVG when it clips its contents. It keeps even a narrow
  overlap with a page. Outer frames still use their bounding boxes.
  Effects and visible overflow can extend beyond the frame.
- **Bleed** starts with the saved PDF choice. **Include document
  bleed in this check** uses the amounts set with the Page tool.
  Clear it to compare with trim-only output. When custom PDF bleed is
  active, the window shows all four amounts in points and lets you
  compare that plan with document bleed or trim only. LaTeX uses
  document bleed. Recheck keeps your choice. The check leaves artwork
  and export settings alone. To change the PDF, use **Marks and Bleeds**
  in the PDF options.
- For an SVG with artboards, the check uses each artboard’s position in
  the drawing, even when the root viewBox starts away from zero. An SVG
  without artboards uses its visible viewport as the single page.
- If artwork bounds extend past trim without bleed, the report asks
  once for that page. A bounding box can contain empty space. An
  unobstructed opaque rectangle can establish that fill really crosses
  an edge. The check requires a point strictly inside the transformed
  fill and on the open trim edge. Touching the edge is insufficient.
  A later plain rectangle can be ruled out if its entire transformed
  bounds miss the crossing point. The check considers up to 64 later
  shapes, including siblings of parent groups. Touching bounds,
  unverified artwork above the fill, clipping or special inks leave a
  question. Neither finding measures how far the bleed extends.
- With different bleed amounts on different sides, the check still
  looks for artwork crossing a side with zero bleed. It names the
  affected edge once per page. For example, a fill crossing the top
  edge with bleed cannot prove that it also crosses the left edge
  without bleed. The JSON rules `check-unbled-edge` and
  `fill-crosses-unbled-edge` include an `edge` value of `top`, `right`,
  `bottom` or `left`. Trim-only output keeps the page-level omission
  warning.
- **Not checked** covers uncertainty about source colours, placement
  or layout and the contents of patterns, markers and effects. A
  blocked link is distinct from a missing file. An unresolved paint
  reference without a fallback can leave a shape unpainted. Check its
  fill or stroke, including paint inherited from a group or clone.
  An explicit empty paint needs no source. A zero-length linear ramp
  or zero-radius radial ramp paints only its final stop.
- A placement spanning pages can have a finding on each one. The
  placement count includes it once. Hidden content and objects entirely
  outside all page and bleed rectangles are skipped. Bounding boxes
  cannot determine exact visibility in overlapping or clipped artwork.

This is a check of the document at the proposed size. A particular
export can select different pages, remove objects, apply conversions
or rasterize effects. Total ink coverage, final artwork safety, confirmed
bleed depth and the actual separations in a finished PDF are outside
these checks. An empty list does not certify a file for production.

## Command line

Run the command without actions or export options, for example

```sh
inkscape --preflight=print --preflight-scale=2 --preflight-ppi=200 drawing.svg
inkscape --preflight=print --preflight-trim-only drawing.svg
inkscape --preflight=print --preflight-text-margin=3 drawing.svg
inkscape --preflight=print --preflight-cmyk-limit=300 drawing.svg
inkscape --preflight=print --preflight-type=7 --preflight-line=0.3 --preflight-strict first.svg second.svg
```

Print preflight and automatic command-line export require a well-formed
SVG input, including SVGZ and SVG supplied on standard input. If a file is
truncated, the command fails before generating a report or replacing an
output for that file. Other inputs in the same batch can still finish.
Use File > Open to try recovering a damaged drawing and inspect it before
saving a copy.

The command assumes document bleed unless given `--preflight-trim-only`.
It does not read the PDF dialog for this choice. In report data,
`include_page_bleed` selects the document values. Each page records
whether the document has bleed (`bleed`) and whether the plan includes
any bleed (`bleed_included`). A custom plan also records `custom_bleed_pt`
with `top`, `right`, `bottom` and `left` in points.
The command-line scale is a factor, so 2 means 200%. The optional
`--preflight-text-margin` takes 0 to switch off or 0.01 to 100000 mm.
The report includes `advisory.text_margin_mm`. For a `text-near-trim`
warning, `edge` names the closest side, and `measurement.low` and
`measurement.high` both give the gap in millimetres. A negative gap
means the box extends beyond trim.

`--preflight-cmyk-limit` accepts a whole percentage from 0 to 400.
The report records `advisory.maximum_cmyk_percent`. At zero the check
is off. A `high-cmyk-fill`, `high-cmyk-stroke` or `high-cmyk-image` warning gives the
highest source percentage in `measurement.high` and the selected limit
in `measurement.limit`. A warning alone keeps the strict exit status
successful. A known CMYK picture that cannot be measured gets
`picture-cmyk-unknown` with severity **Not checked**.

For the other limits use positive
numbers with a decimal point where needed. The same input and output
rules apply to SVG piped to `--pipe`. The command writes one UTF-8 JSON
object per successfully inspected drawing to standard output in input
order. It does not create report files. Check the process exit status
before matching results to inputs.

Version 1 uses `scope: document-source` and always sets `clean` to
false. Scripts should use `counts`, `truncated`, `rule` and `severity`.
The human-readable `message` can be translated. Pages start at one.
Page zero means placement is unknown or the finding applies to the
whole document. The `ink-conflict` and `similar-ink-names` rows list the
original `inks`. An `ink-conflict` or `ink-definition` row includes the
affected `definitions` by ID or source label. They have no object to
select, and do not add to the count of painted inks. The `spot_paints`
count includes a picture painted in a named spot ink. Registration
pictures mark all plates and add no named spot. Pictures used only as
mask artwork can still contribute to a definition warning without adding
to the paint count. This inventory cannot establish the plate count in
an exported file or a placed page.

The `spot_inks` array lists the exact `name`, distinct one-based
`pages` and an `unplaced` flag for each named source ink. The list
is limited to 256 names, 64 KiB of names and 5,000 ink and page
pairs. `spot_inks_truncated` indicates a partial list. The other
checks can continue even when this list reaches its limit.
Measurements use `low`, `high`
and `limit` in the units of the corresponding setting. A missing object
ID means the result has no directly selectable target. Reports may
include document IDs, font names and ink names. Treat them as private.

A malformed option, failed input or failed inspection returns an error.
Normally findings are advisory. With `--preflight-strict`, a `problem`
in any input also produces a nonzero exit status. Later inputs still
run. Warnings and unchecked rules alone do not change the exit status.
A script that requires full coverage must also inspect `truncated` and
`counts.not_checked`.

## Focused checks

The `test_preflight-report`, `test_preflight-paint`, `test_preflight-picture`,
`test_preflight-stroke`, `test_preflight-bleed` and `test_preflight-text` targets check synthetic
documents. `testfiles/cli_tests/print-preflight-smoke.py` checks JSON
lines, exit codes and preservation of input bytes. The separate
`test_preflight-window` check requires a graphical test environment and
`PROOF_SHOW_WINDOWS=1`. It uses GTK signals and sends no pointer input.

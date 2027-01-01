# Export sizes and background

Use **File > Export** to prepare one or more files. Each format row has its
own size. For a fresh drawing, **1x** gives one pixel per pixel in a pixel
document or one pixel per point in a point document.

The same window opens from **Export…** in Properties while nothing is
selected. The button's tooltip names the shortcut your keymap gives it.

After exporting a single local PDF, choose **Open PDF** to see it in
the system viewer. Several artboards combined into one PDF qualify.
The button appears only after a successful standalone PDF export.
For multiple files, use **Open folder**. Changing the export plan
or starting a new export clears the previous PDF button.

When you choose LaTeX text in PDF, EPS or PostScript options, Export
lists the graphic and its text file together. Each artboard gets a
separate pair. For example, `diagram.pdf_tex` refers to `diagram.pdf`.
Keep them in the same folder.

Review both names in the replacement prompt. If either file changes
during export, check the destination before retrying. Cancellation
before publication leaves the originals in place. A failure while
publishing the second file rolls back the pair. If another change
prevents recovery, the error names the folder holding the previous
files. On Unix, this operation requires a filesystem with hard links.

A PDF row saved by an earlier version keeps its choices. For example,
if the row predates printer’s marks, reopening it after a different job
with marks leaves the marks off. A row with no settings of its own uses
the writer’s current choices.

**Lossy PDF** appears beside a format row when its PDF settings allow
JPEG compression or reduced resolution. Hover over the label or
**Format settings** to see the quality and resolution for eligible
RGB and grayscale pictures. The label describes the settings, even if
the current drawing has no eligible pictures. To keep all the original
samples, turn off those choices under **Compression**. The label hides
while a LaTeX overlay makes the choices inactive.

Printer’s marks and custom bleed need **Artboards**. When you export
the drawing, a selection, layers or a custom area, a PDF row tells you
which active settings will be omitted. The format settings button
also explains the omission. Switch to Artboards to include them.

Scrolling over a closed format or size list scrolls the surrounding
window. To change the row, open the list or use the keyboard.

For raster output, the window uses the first applicable size in this order.

1. A row size the user entered or saved.
2. A resolution stored on the single object or page being exported.
3. A resolution stored on the drawing.
4. **Default export resolution** in Preferences. Enter 0 to use **1x**.

For an exact pixel width or height, try `1920px / 2`. The result must be
a whole number of pixels. For a resolution, try `300dpi / 4`. The unit
is optional in each case. DPI can include decimals. The window saves
the result, so reopening a row does not repeat the calculation.

Width, height and DPI keep their precision when you reopen the window.
A value just below a half pixel should produce the same pixel count
again. A resolution stored on the drawing, page or object becomes a scale
preset only at an exact match. For example, 95.999999 DPI in a pixel
document stays at that resolution when **1x** would add a pixel.
A number too large to read leaves that row invalid until corrected.
Other rows keep their sizes, suffixes and format settings.

Switching between objects without editing the rows picks up the new target’s
size. A stored resolution works without a stored filename. Opening a document
with a size hint and closing Export does not change the next drawing’s defaults.
In a drawing with several artboards, tick just one to use its own saved
resolution. With several ticked the shared row uses the drawing default.
Ticking an artboard keeps a manual size, the filename and the destination.

If a page or object was last exported as `panel.png` and `panel@2x.png`,
reopening Export uses `panel` and its saved folder. The rows supply their
suffixes again. PROOF only recovers the saved batch name if the current
rows reproduce the hinted file in that folder. A different name such as
`logo@2x` keeps its literal ending. Returning to the drawing, a batch
or a target without its own filename brings back the drawing name and
folder. An edit to either field keeps that field under your control.

When you select just one item from a batch, Export also checks its
label against the remembered filename and the current size rows.
For example, reopening `icons-Arrow@2x.png` with a matching Arrow
label and an **@2x** row gives `icons-Arrow`. This keeps the 1x row
away from the 2x file. Items with the same label keep their numbers.
Review the proposed files when names, labels or rows have changed.

In **Custom area**, enter a length or a calculation in any of the four
fields. For example, use `-1 in / 8` for **X**, `20 mm + 3 pt` for **Y**
or `1/2 in` for **W**. Numbers without a unit use the selected unit.
Positions can be negative. Width and height must be at least 0.01 in
the selected unit.

Press **Enter** or leave the field to apply the result. Invalid text
stays in the field for correction. **Export** and **Ctrl+Enter** check all
four fields, including any value you are still typing, and select the
first invalid entry. Changing units preserves the full size even when
the field displays a rounded value. If the area does not fit the new
unit’s range, all four values stay in the previous unit.

After the suggested scales have all been used, adding another PNG row
starts at 1x with an empty suffix. Matching filenames still receive
distinct numbers.

If Export keeps opening with a saved size such as PNG **1x**, choose
**Use drawing defaults**. This starts a single PNG row at the applicable
resolution, leaving the name, destination and background alone. Choose
**Restore rows** to bring the previous list back before editing a row or
closing Export. Closing with the defaults clears the saved list. Editing
the new list saves it on close instead.

The background starts with the drawing’s saved export colour, including its
opacity. Without a saved colour it starts transparent. A deliberate change
is written back with the other export options when a file is successfully
written. One Undo restores those options. It leaves exported files on disk.

The tiles show the raster background inside the export area, with a
checkerboard where it is transparent. Changing the colour repaints the
backdrop without rendering the artwork again. If a write failed, changing
the background clears the old retry so the next write uses the new choice.

The open document is protected even when replacement is allowed. If an
output or its LaTeX companion names that document, choose another name
or folder. Export checks the plan before starting and each file before
publishing, including after **Save As** or **Retry failed**. Existing
aliases are recognised when the filesystem provides a file ID. Other
existing outputs can still be replaced after confirmation.

**Retry failed** reuses the copy of the drawing made for that export.
If you edit the artwork during a batch, the files in that batch stay
consistent with one another. Use **Export** again to include the edit.
Retry is withdrawn when the drawing changes. A change of selection
during the write alone leaves failed files eligible for retry.
The drawing remembers the first successful file in the original order,
including successes from before a retry. For example, if 1× succeeds
and 2× needs a retry, reopening Export still offers 1× for the base name.

Selected-only previews follow the current selection. A page with none of
those objects appears blank. In Selection mode each tile identifies a
candidate, even when several ticked objects will share one file. With
**Show only the ticked objects** off, overlapping art appears too.
The selection filter stays in place when the canvas selection changes.
With no objects selected it is disabled unless it is already on, so you
can still turn it off. The tiles keep their positions.

When exporting a clone alone to SVG or PDF, the source still supplies its
shape and paint. Its original placement appears only if selected too.
Clone chains stay linked in SVG. When the selection includes just part
of a group and a clone of the whole group, the export copy keeps a full
definition for the clone, including nested placements in either file
order. The copy preserves colours set by ID in a stylesheet and shapes
used by a clip, mask, pattern or marker. A motif in the drawing can
supply a pattern or marker without appearing separately. The original drawing stays unchanged.
When exporting an artboard, its pattern or marker can also refer to a
shape on an omitted artboard. Both SVG formats keep those references
and their required definitions. `ExportWindow.CloneSelection*` and
`ExportWindow.ArtboardPaintDependencies` check the prepared artwork,
both SVG formats and a rendered PDF.

The isolated widget controls in `test_export-window-show` are
`ExportWindowPictures.StableTileGeometry`,
`ExportWindowPictures.TargetFilenames`,
`ExportWindowPictures.CustomAreaShortcut`,
`ExportWindowPictures.CustomAreaLengthExpressions`,
`ExportWindowPictures.CustomAreaPrecisionAndClick`,
`ExportWindowPictures.ExhaustedPresets`,
`ExportWindowPictures.ReopenNamedRows`,
`ExportWindowPictures.ReopenLabelledObjects`,
`ExportWindowPictures.TickedPageResolution`,
`ExportWindowPictures.DefaultsAndDocumentHints`,
`ExportWindowPictures.UseDrawingDefaults`,
`ExportWindowPictures.BackgroundWriteAndUndo` and
`ExportWindowPictures.PreviewFiltersAndBackground`. They check a PNG pixel,
a cancelled export, a write failure, document Undo and previews on 20 pages.

## Command-line destinations

To export several objects in one command, give them distinct IDs and
let PROOF add each ID to the drawing name. A shared output name or a
request to overwrite one file with several objects stops that export
before the first write. On Windows this check ignores case. If an ID
would become a path, export that object separately with an explicit
`--export-filename`.

For PNG, `--export-use-hints` takes saved destinations from the drawing.
Use it only with drawings you trust. Relative names start in the
drawing’s folder. PROOF checks for duplicate names and names pointing
back to the SVG input, including ordinary `.` and `..` components.
On filesystems that supply file IDs, this check also catches hard
links to the drawing and two outputs linked to each other. It checks
the paths before the first write. An existing file at another saved
destination can still be replaced.

If a page cannot be written, PROOF continues with the remaining PNG
pages and returns a failure status. Each object's saved resolution
applies only to that object. Explicit size options take precedence.

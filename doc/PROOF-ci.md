# Running focused PROOF checks on GitHub

These workflows use GitHub-hosted machines. Choose one check for the
change in hand. An ordinary push to a development branch runs none of
them. Only committed code in the public PROOF repository is tested.
The [Windows check script](../buildtools/proof-ci-editor.sh) lists
the exact unit names and command-line cases selected by each branch.

| Branch to update | What runs |
| --- | --- |
| `ci/proof-tiff` | Ubuntu compiles the production TIFF reader and writer. It checks grey and CMYK samples with and without transparency, and rejects short input. |
| `ci/proof-configure` | Windows installs MSYS2 UCRT64, configures the project, generates the CapyPDF header and compiles one C++ test file. It stops before linking the editor. |
| `ci/proof-inks` | Gradient stop and paint opacity, single-paint tints, swatch names and undo, explicit ink combinations, finishing plate records, picture inks, tint entry and labels. Includes opaque 16-bit grey and a three-megapixel picture in Object Attributes. |
| `ci/proof-clones` | Six checks for Hairline and masks on the source of a clone, three shared clip checks, four marker checks, one nested viewport, four colour checks when unlinking, five for stroke widths and dashes, and two for tiled arrays. |
| `ci/proof-pictures` | Native records for precise ink strengths, dash limits, spot pictures, calibrated grey previews, export warnings, retained samples, Lab paints and area text. Includes empty lines, overset text and consecutive saves. A generated colour check compares flat Lab values on the PDF page with the warnings on editable paths and type. Generated pictures check 16-bit device and calibrated grey, plain and ICCBased CMYK, individual process plates, spot ink, nearest sampling without a working press, colour keys, matched and separate soft masks including calibrated grey, profiled CMYK and masked spot plates through a second native save, partial spot tint after PDF reopening, visible ink and neutral coverage after a second print, per-placement sampling of linked pictures, luminosity masks with CMYK, calibrated grey or spot artwork, RGB TIFFs, PNG depth and reduced samples. Embedded grey PNGs also go through native save and reopen, including fully opaque alpha, sampling on the second save, profiles, colour keys and links. |
| `ci/proof-plates` | Mixed RGB and spot gradient cases cover dashed outlines and their exact offsets, inactive shapes, unreadable and recoloured stops, inherited fills with and without zero-width strokes, fill and object opacity, one-child group opacity, clips, named and numeric outlines, linear ramps, circles, ellipses, offset foci, fallback warnings and unrelated ramps sharing an ink name. PDF import checks preserve precise spot tints, nested layers, isolated group opacity, separate paint states, shifted page origins and rotation. Ghostscript also checks sub-percent opacity differences, opaque and masked eight-bit spot pictures saved after reopening a PDF, clipped gradients before and after reopening, nested clips, Forms and masks, plus trim and registration marks, page numbers, trim sizes and the CMYK colour bar on five plates. A [pinned PDF reader](https://pypi.org/project/pypdf/7.4.2/#files) checks profile bytes and colour values. |
| `ci/proof-preflight` | Source checks cover fitted pictures, bleed, live text margins, hidden overflow, strokes, source inks and object selection. The settings and export checks cover local Adobe settings files, presets, lossless compression, independent RGB and grayscale resolution and JPEG quality, saved sizes, legacy format rows, viewer eligibility, LaTeX pairs, clones, patterns, markers and page selection. Generated files check document and custom bleed, neighboring and shifted artboards, printer’s marks, layers, hyperlinks, thumbnails, output intents, the missing Fast Web View helper, overlays, tiled paint, fonts, compression and placed pages. The window and physical input stay out of this job. |
| `ci/proof-suites` | Every case of the suites no other branch builds: the geometry kernel, Path > Union and the Pathfinder commands, the AI bridge, the `.ai` record reader and gradient writer, the PDF writer, TIFF and PSD pictures, the ink model, print settings on paths and duplicating a selection. Skipped cases are named in the log. |

The Windows scopes also check how hidden letters behave. **Preflight**
uses a generated SVG to check retained content, reflow, trim margins
and visibility after reopening. **Pictures** checks editable Illustrator
save refusals. **Plates** compares live and outlined text with the
canvas in Poppler and Ghostscript, including transparent clipping text,
overlapping letters, underlines and cloned text. It checks PDF blend
modes after reopening by layer and by PDF object. **Pictures** also
compares the decoded bits of eligible monochrome PNGs. **Preflight**
checks the corresponding picture settings and distinguishes ordinary
partial text opacity from an unsupported combination.

**Inks** checks fitted mesh copies, whole-mesh previews, Eyedropper
gestures, protected styles, changes through linked meshes and the
line-length handle on positioned text. It tests all four Character actions
at the caret and across runs, including Undo and switching keymaps.
Direct Selection checks cover
foreground picks, transformed clipping paths, shared placements,
document replacement and Undo in the mask and its contents. Separate
examples check release positions and legacy text frames made with a
clone. Live Corners checks include the selected dot, hit area, grouped
adjustments, preview anchors, manual handle edits and Undo. The widget
cases dispatch events directly, with no pointer or keyboard input.
Additional cases cover overlapping anchors, selected segments, a loop
at the closing anchor, a rectangle with two fully rounded sides and SVG
after retracting a handle. The grouped
popup checks open a local window on an isolated desktop. They cover
numeric entry and cancelling a preview if either shape goes away
or its outline changes.
**Pictures** checks independent smoothing on pictures and masks. It also
extends a path in an imported opacity mask and checks Undo, the editable
copy and both PDF pages against the visible stroke and gap. Its native
save checks include four-decimal CMYK channels through SVG and two native
saves, with profile, preview and rendering intent controls. The Links panel
checks use a simulated file chooser to cover selection, relinking, Undo
and switching documents without desktop input. Four Windows progress
checks cover quick opens, delayed feedback, cancellation before fallback
and independent startup. They send messages only to their own windows.
**Preflight** includes source CMYK limits on mesh corners and opaque
retained picture samples. **Plates** checks both PDF grouping modes
with isolated blends and a separate overprinting fill on a second print.
It also compares both pixels of spot stencils and picture masks with
integer and decimal inversion values. One-pixel controls include compressed
and inline stencils with both possible coverage values.
**Pictures** checks optional grayscale profiles through a second print,
including a swapped profile and changed levels. **Preflight** checks
compatibility with older PDF presets and export rows.
**Plates** also checks page images exported into a folder containing
a dot. The filename keeps its revision number and a file outside that
folder must stay untouched.
The same scope checks repeated export actions, literal suffixes and
implicit SVG output when Windows treats extension case as equivalent.
**Preflight** verifies that named sets contain only the five limits,
retain unreadable records and reject stale updates from other windows.
**Inks** checks the order and visibility of the toolbox in two windows
without presenting either one. The interactive order editor has separate
local widget checks.

## Starting a check

From the PROOF checkout, use a commit that includes the workflow and
the tests it names. For example, to check ink edits on Windows, run

```sh
git push origin HEAD:refs/heads/ci/proof-inks
```

This publishes the commit and its history to the selected branch.
Keep private files, artwork and local reports out of that history.
Use a normal fast-forward push. If the branch has moved independently,
check its history before integrating it. Never force a CI branch past
someone else's work.

Look up the commit under [Actions](https://github.com/vurglepuddle/PROOF/actions).
Development can continue while it runs. For a retry on the same commit,
open the run and select **Re-run jobs**. Pushing the identical commit
again produces no push event. A newer push to the same check cancels
its previous unfinished run.

Once a workflow is on the default branch, **Run workflow** in Actions
can also start it. Select the revision to test and, for Windows, the
scope. The default Windows choice is the compiler check.

## What to expect

The first Windows test run builds the shared editor code behind the
selected test binaries. The plate check builds the command-line editor
and runs the selected cases serially with temporary profiles. A compiler cache
can reuse objects on later runs on the same branch with matching
packages. The configure check skips this cache. The script checks the
actual test names in the result XML or the plate check log and fails for
skipped or missing cases, even if the test program exits successfully.

Windows checks use temporary profiles. They never install the editor,
drive an interactive desktop, start Illustrator or fetch an artwork
collection. No test reports or image files are published as artifacts.
Keep live interaction and appearance checks separate from these jobs.

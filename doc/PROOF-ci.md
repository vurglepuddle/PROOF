# Running focused PROOF checks on GitHub

These workflows use GitHub-hosted machines. Choose one check for the
change in hand. An ordinary push to a development branch runs none of
them. Only committed code in the public PROOF repository is tested.

| Branch to update | What runs |
| --- | --- |
| `ci/proof-tiff` | Ubuntu compiles the production TIFF reader and writer. It checks grey and CMYK samples with and without transparency, and rejects short input. |
| `ci/proof-configure` | Windows installs MSYS2 UCRT64, configures the project, generates the CapyPDF header and compiles one C++ test file. It stops before linking the editor. |
| `ci/proof-inks` | Six gradient stop and paint opacity checks, four single-paint tint checks and thirteen picture, tint entry and ink label checks, including opaque 16-bit grey and a three-megapixel picture in Object Attributes. |
| `ci/proof-clones` | Six checks for Hairline and masks on the source of a clone, three shared clip checks, four marker checks, one nested viewport and four checks for colours when unlinking. |
| `ci/proof-pictures` | Thirteen unit checks for precise ink strengths, dash limits, spot pictures, calibrated grey previews, export warnings, retained samples and native Lab paints. A generated colour check compares flat Lab values on the PDF page with the warnings on editable paths and type. Twenty-eight picture groups check 16-bit device and calibrated grey, plain and ICCBased CMYK, individual process plates, spot ink, nearest sampling without a working press, colour keys, matched and separate soft masks including calibrated grey, profiled CMYK and masked spot plates through a second native save, partial spot tint after PDF reopening, per-placement sampling of linked pictures, luminosity masks with CMYK, calibrated grey or spot artwork, RGB TIFFs, PNG depth and reduced samples. Embedded grey PNGs also go through native save and reopen, including fully opaque alpha, sampling on the second save, profiles, colour keys and links. |
| `ci/proof-plates` | Thirty-six mixed RGB and spot gradient cases cover dashed outlines and their exact offsets, inactive shapes, unreadable and recoloured stops, inherited fills with and without zero-width strokes, fill and object opacity, clips, named and numeric outlines, linear ramps, circles, ellipses, offset foci, fallback warnings and unrelated ramps sharing an ink name. Ghostscript also checks sub-percent opacity differences, opaque and masked eight-bit spot pictures saved after reopening a PDF, clipped gradients before and after reopening, nested clips, Forms and masks, plus trim and registration marks, page numbers, trim sizes and the CMYK colour bar on five plates. A [pinned PDF reader](https://pypi.org/project/pypdf/7.4.2/#files) checks profile bytes and colour values. |
| `ci/proof-preflight` | Fifty-two source checks including fitted picture bounds, twenty Adobe settings reader and local file checks including RGB resolution choices, eight RGB sampling checks, sixty-four PDF preset, option, saved size, legacy format row, viewer eligibility, LaTeX pair, clone, pattern, marker and page selection checks, nine command-line groups including shifted page origins and the ink inventory, thirty-three checks of document and custom bleed, adjacent and shifted artboards, printer’s marks, page geometry, layers and hyperlinks, seventeen thumbnail checks, three checks with the Fast Web View helper absent, nine output intent checks, five LaTeX overlay checks, three lossless RGB picture checks, five groups for reduced picture resolution, one rotated page with tiled paint and five checks of PDF drawing compression, fonts and placed pages. The window and physical input stay out of this job. |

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

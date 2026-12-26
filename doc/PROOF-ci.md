# Running focused PROOF checks on GitHub

These workflows use GitHub-hosted machines. Choose one check for the
change in hand. An ordinary push to a development branch runs none of
them. Only committed code in the public PROOF repository is tested.

| Branch to update | What runs |
| --- | --- |
| `ci/proof-tiff` | Ubuntu compiles the production TIFF reader and writer. It checks grey and CMYK samples with and without transparency, and rejects short input. |
| `ci/proof-configure` | Windows installs MSYS2 UCRT64, configures the project, generates the CapyPDF header and compiles one C++ test file. It stops before linking the editor. |
| `ci/proof-inks` | Five gradient stop checks and seven picture and ink label checks, including a three-megapixel picture in Object Attributes. |
| `ci/proof-clones` | Six checks for Hairline and masks on the source of a clone, three shared clip checks, four marker checks, one nested viewport and four checks for colours when unlinking. |
| `ci/proof-pictures` | Four unit checks for spot pictures, calibrated grey previews, export warnings and edits to retained samples. Four synthetic PDF groups check 16-bit grey and CMYK, nearest sampling, colour keys and matching CMYK soft masks. |
| `ci/proof-plates` | Thirteen mixed RGB and spot gradient cases cover plain RGB outlines, linear ramps, circles, ellipses, offset foci, fallback warnings and unrelated ramps sharing an ink name. Ghostscript measures the amounts on each plate. A [pinned PDF reader](https://pypi.org/project/pypdf/7.4.2/#files) checks profile bytes and colour values. |
| `ci/proof-preflight` | Thirty-three source checks, four PDF option and page selection checks, six command-line groups and three rendered bleed choices. The window and physical input stay out of this job. |
| `ci/proof-baselines` | Seven layout and native type checks. Compare vertical offsets on eleven synthetic lines of type in the drawing and PDF, then check the nine numeric examples in the native story and after reopening. |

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

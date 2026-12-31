# PROOF AI interchange

Current contract, 2026-10-23. PROOF reads supported editable Illustrator artwork
and writes a bounded native subset without Illustrator installed. Keep SVG as
the working master when using features the native writer cannot yet represent.
The [dated implementation history](PROOF-ai-interchange-history.md) contains
format recipes, Illustrator checks and earlier coverage snapshots.

## Choosing an output

| Format | Use | Limits |
|---|---|---|
| **Save As: Adobe Illustrator (native)** | Fresh editable Illustrator records plus matching PDF 1.7 pages, generated from the current document | Requires PROOF's bundled PDF backend; unsupported features refuse the save by name |
| **Save a Copy: Adobe Illustrator 7** | Standalone editable records for the qualified legacy subset | One artboard, Windows-1252 names, opaque artwork; no PDF preview or retained document ICC profile |
| **Save a Copy: Illustrator interchange (PDF-based)** | Broader RGB PDF artwork that Illustrator can open | Loses native layers, CMYK separations and spot identity; filters rasterize; not a print-production preset |

Native saving regenerates both representations. It never attaches stale
Illustrator records from an earlier version of the document. A refused or
failed native save leaves the previous destination intact. Copy-only formats
are excluded from ordinary Save; a deliberate overwrite through Save a Copy
still uses the usual overwrite prompt. Keep original artwork separately.

CLI native output must select the extension explicitly; a `.ai` suffix alone
selects the older PDF-based RGB interchange route:

```text
inkscape working.svg --export-extension=org.inkscape.output.ai.native --export-filename=native.ai
inkscape working.svg --export-extension=org.inkscape.output.ai.legacy7 --export-filename=legacy.ai
inkscape working.svg --export-filename=rgb-interchange.ai
```

## Reading and acceptance

On Windows, opening an Illustrator document in an existing editor window
shows a small progress window after 400 milliseconds. It names the current
step and the artboard being checked. **Cancel** stops at the next safe
point and keeps the previous tab active. PROOF checks for cancellation
while reading and decompressing the file. Building the drawing or rendering
a complex page can still take time. The window closes before the PDF import
dialog. Startup keeps its own splash. Command-line actions, file imports
into an existing drawing and `--no-splash` skip the extra window.

If the editable records fail and PROOF cannot read a PDF page, File > Open
keeps the current tab and shows the reason for the failure. A command-line
export returns a failure status when the source could not be opened.
Run `ai-interchange-smoke.py --open-only` to check a real PDF fallback,
a file without one and the previous output after an unsuccessful export.

The native reader reconstructs supported layers, paths, compound clips,
gradients, patterns, meshes, masks, process/spot colours, document profiles,
pictures and editable type. Some live Illustrator objects retain their drawn
result with explicit import notes. A native import is not a claim that every
Illustrator editing control survives.

If a native file has a populated Illustrator variable library, PROOF
reports the omitted variables and data sets when it opens the drawing.
Empty libraries stay quiet. A damaged collection may give a warning
without counts. The drawing shows the current artwork. PROOF does not
retain the bindings or sample values for later editing. **Save a copy**
to preserve the original file and its data.

Where the file includes the artwork as PDF, every artboard is checked against
its page. Unsupported or incomplete records,
mismatched page counts or differences above the existing 1% lightness / 2%
colour limits use PDF import. The limits are not relaxed to accept a feature.

With **Create PDF Compatible File** off, Illustrator can fill the page with a
repeated warning instead of artwork. PROOF recognizes the English warning
on a single artboard and opens the native drawing if its records are supported.
It warns that no page was available for comparison. Check the result before
printing. Other placeholder formats and multiple artboards remain unqualified.
The [native-record reference](PROOF-ai-native-records.md) documents the bounded
reader, type semantics, import notes and comparison algorithm.

PDF fallback can change layers, text layout and live appearances; text already
outlined in the PDF cannot become editable type. Embedded foreign PDFs have a
bounded editable vector importer; unsupported forms, including overprint and
mesh shading, still refuse native reconstruction.

While opening an Illustrator document, PROOF decodes repeated embedded
pictures once when their native samples, alpha and ink settings agree.
The same pixels can appear at different positions and object opacities.
Each placement keeps its own transform and can still be edited independently.
This sharing ends at the document boundary. It excludes links and opacity
masks, and reopening or replacing a picture reads the new data.

Slow PDF reference drawings are cached with source-hash verification. If the
first drawing runs beyond 3 s, a finer drawing starts in its own Poppler document
alongside it. The qualified heavy case improved from 232 s to 137 s on first
opening and takes 33.5 s subsequently. This is a measured case, not a general
opening-time guarantee. [Cache and comparison rules](PROOF-ai-native-records.md#pages-slow-to-draw-weighed-once-and-kept-2026-10-22).

## Modern native writing

Bounded horizontal Arabic/Hebrew point and area type is also writable, including
uniform paragraph direction, mixed Latin/digits, Arabic vowel marks and lam–alef
ligatures. Direction and paragraph composer are independent and retained. The
qualified Latin-composer LTR typed-order override remains editable. See
[bidi qualification](#bounded-arabichebrew-type-written-2026-10-23).

| Artwork | Supported form |
|---|---|
| Structure | Named/multiple artboards, layers, groups, supported clones, smooth paths, compound paths and clips with holes/winding rules; the names of objects, clipping paths and layers ([object names](#object-names-2026-10-25)) |
| Solid paint | RGB, CMYK and grey process colour; named CMYK-, Lab- and RGB-defined inks with tints; canonical Registration definitions |
| Gradients | Non-repeating linear/radial fills and strokes, separately or together; midpoints, interior hard stops, stop opacity, mixed colour models, supported spot/ICC stops, and the qualified Oklab method |
| Patterns | User-space tiles on fills/strokes, containing supported vector art |
| Meshes | Supported RGB/CMYK Coons patches, with editable corners, handles and opacity; multiple patches written as independent meshes in a group |
| Masks | Linked, non-inverted greyscale vector opacity masks; Clip on/off, fills/strokes, linear/radial gradients and nested masks; Normal/Multiply blending |
| Transparency | Object/group opacity, sixteen blend modes, isolated blending, knockout records, overprint and supported stroke styles |
| Pictures | Supported embedded pictures and local PNG/JPEG/classic TIFF/PSD links; original process channels retained where supported |
| Type | Point type as Illustrator's own stories: each line a paragraph about one anchor, with its leading; runs of installed fonts (or a missing font's own name), sizes, process or spot-ink fill and stroke ([type in spot inks](#type-in-spot-inks-2026-10-24)), tracking, baseline shift, kerning on/off, standard/contextual ligatures, all caps, small caps, superscript, subscript, underline, strikethrough; turns, mirrors and [stretches along the letters’ own axes](#stretched-letters-and-their-strokes). [Point type written](#point-type-written-2026-10-23). Area type in its frame (an import's, or the one shape Inkscape flows type into): paragraphs joined where the frame wrapped them, typed line breaks, alignment, hyphenation, the first-baseline rule, what the frame doesn't show; turned and stretched frames. [Area type written](#area-type-written-2026-10-23). Ordinary type on one open or closed path, including wrapped intervals. [Path type written](#path-type-written-2026-10-23). Tabs on an import's left-aligned rulers; centred and right-aligned lines aligned as Illustrator aligns them, with the spaces at their ends and without their last tracking. [Tabs and line alignment written](#tabs-and-line-alignment-written-2026-10-23) |

An embedded, non-interlaced 8-bit or 16-bit grey PNG can stay on one grey
channel, including its straight alpha. The PDF page keeps the full samples.
The editable picture keeps 8-bit samples unchanged. For a 16-bit source
it rounds once to 8 bits and the save message names the reduction.
Keep the SVG for full precision.
An explicit alpha plane stays present even when it rounds to fully opaque.
This lets PROOF match the picture and its nearest-neighbour setting on a
second native save.

This path accepts plain grey PNGs up to 16 megapixels and 64 MiB, with
each side at most 65,536 pixels. Profiles, gamma, transparency keys,
animation and orientation metadata keep their previous handling.
Linked pictures remain links.

Supported does not mean arbitrary combinations of these forms. Important
explicit refusals include:

- Vertical type, bidi type on a path, nested direction/override changes,
  explicit Unicode bidi controls and isolates, bidi tracking/trailing spaces/tabs,
  mixed-direction LTR type flowed into a shape, Arabic forced into typed order,
  tabs without PROOF's stops (Inkscape's own), in a shape or on a path,
  centred or right-aligned lines Illustrator would align apart, justified type Inkscape flows into a shape or that
  reads from the right, auto-wrapped type (`inline-size`), type
  flowed into several shapes, around others or with padding, or past its shape's
  end, skewed live area type, characters moved or turned one by one,
  gradients or patterns on type, translucent character paint,
  unknown axis settings, fonts that aren't installed under the style's own name, and the
  remaining OpenType and decoration settings (the writer names each); type in
  patterns, opacity masks or the Illustrator 7 copy.
- A visible stroke with more than 64 dash entries, or one where an active offset,
  positive dash or gap would round away at the saved scale. Deliberate zero
  lengths for dotted lines still work.
- Unsupported appearances or filters, separate fill and stroke opacity
  when both paint, and transparency on layers or the whole document.
  This includes isolation, knockout settings and knockout shape. The
  modern writer keeps these settings on ordinary groups. An isolated
  group can be the last object in a layer and still reopen independently
  of the next layer. Illustrator 7 cannot keep these settings anywhere.
  If the modern save report names a layer, work in a copy. Put its
  artwork in a group and move the transparency settings to that group.
  Reset those settings on the layer. Check the overlaps before saving.
  Giving each object 50% opacity can darken an overlap that stayed
  uniform at 50% opacity on the group.
- Patterns sized to their object, view-box patterns, and gradients, pictures or
  nested patterns inside a tile.
- Coloured, inverted, unlinked, picture or type masks; masks on layers, clones,
  the root, inside patterns or with object-sized units.
- Grey-defined spot inks, conflicting definitions for one ink name and
  unsupported ICC spaces. Supported sRGB-tagged stops keep their RGB numbers;
  this is not arbitrary ICC-gradient support.
- Repeating gradients, unsupported radial-stroke geometry, reversed paint order,
  conflicting stops at 100% and unknown extended gradient settings.
  Illustrator extends a gradient beyond its end with the first stop at 100%.
  SVG uses the last. When opening native artwork PROOF keeps repeats that
  match the first in colour, ink, tint and opacity. It reports and skips
  differing repeats. The opening notice counts a skipped stop only once
  if the same gradient appears both in ordinary artwork and in a mask.
  Check the named gradient before saving a copy. The notice can also
  report editable paths whose links to named appearance styles were
  lost. On native save even a small channel change at the
  last stop can round to a different printed value, so only matching
  paint and opacity qualify. Equal positions inside the ramp still
  make hard edges.
- Bicubic or otherwise unsupported meshes, moved tensor points, mixed
  corner models, mesh strokes and mesh paint inside patterns or mask art.
  With translucent corners, folded, degenerate or unproved non-overlapping
  geometry refuses before saving; the conservative whole-grid check can also
  refuse some valid bent meshes. Opaque writing retains its prior bounds;
  opaque folded surfaces have no new qualification.
  [Mesh geometry bounds](PROOF-ai-interchange-history.md#non-overlapping-mesh-writing-2026-10-23).
- Missing/unreadable links, linked PDF/AI pages in native output, unsupported
  picture formats, native cached link previews and packaging.

The writer reports the actual refusal rather than silently dropping the object.
Read the relevant [historical qualification](PROOF-ai-interchange-history.md)
for exact geometric/format bounds; source checks remain authoritative.

## Colour and rendering contracts

Document ICC profiles are saved byte for byte. CMYK process numbers, spot
definitions and tints remain editable. The owner deferred qualification
of Illustrator's profile assignment. The profile bytes alone cannot show
which profile Illustrator applies in every route.

**Process Lab fills and strokes.** Keep an SVG copy to preserve Lab values.
The editable Illustrator records use RGB for these paints on paths and
type. Saving a copy groups the affected objects in a warning, including
when the colour comes from a solid swatch or the current colour. A named
spot ink with a Lab definition keeps that definition. The PDF page can
also retain Lab on ordinary flat process fills and strokes.

If a flat colour uses an embedded Lab profile, PDF export uses the
profile to convert it to D50 Lab. The report names this conversion.
This applies to ordinary fills and strokes, type, the current colour and
single-colour process swatches. The editable records in the same file
still store RGB. Keep the original SVG for the profile and values.

Run `pdf-prepress-colors-smoke.py --only profile-lab` with the usual
paths to check the PDF, the page in the Illustrator copy and its native
reopen. The control uses the same paint through all five routes.
For Lab profile colours in gradients, meshes and rasterized filters,
`--only profile-effects` checks the conversion notices. These paints
can become RGB even when a flat swatch stays Lab on the PDF page.

The flat colour case in `pdf-prepress-colors-smoke.py` checks the paint
used to draw a path and two text runs. All five Lab colours reach both
the direct PDF and the PDF page in the Illustrator file. Opening the
editable records gives a path and live text with the five corresponding
sRGB colours. Printing that copy uses profiled RGB. An unchanged first
PDF page alone cannot establish an editable Lab round trip.

Classic gradients blend in the document's mode; a CMYK document's canvas uses
profile-converted CMYK samples. CMYK meshes similarly blend their channels
before display conversion. The native records keep supported stops in their
own colour models, with their midpoints, tints and opacity. In the PDF page
a single ink's tints print on its plate. In CMYK, blends with other inks or
process colour print on the plates they use. In RGB, supported [Classic
gradients with one spot ink](PROOF-spot-inks.md) print with a separate
spot plate. The export warns about inks lost to process colour in other
combinations. The canvas has limited support for CMYK transparency and
[knockout](PROOF-clip-blending.md#knockout-groups) even when the
editable file retains the settings.

### Black in an opacity mask

A process colour with zero cyan, magenta and yellow in a vector
opacity mask supplies one minus its black fraction as coverage.
Half black reveals half of the artwork. Full black hides it. A
separate 50% opacity on the half-black paint brings coverage to 25%.
Ordinary black paint outside the mask keeps its press appearance,
even if the same linear or radial gradient serves both roles.

The canvas and PDF use neutral values for these Classic ramps, with
the original midpoints. The modern editable writer stores greys in
the supported masks. Reopening the AI and exporting it again keeps
that coverage. Coloured mask art remains outside the editable subset.
The synthetic `ai-mask-output-smoke.py --black-only` check compares
canvas alpha, the PDF page, native records, the reopened drawing and
the four process plates.

<a id="native-oklab-gradients-2026-10-22"></a>
### Oklab / Perceptual gradients

The qualified `1 0 Bd` setting imports as editable Oklab. SVG retains
`proof:gradient-method="oklab"` and original stops/midpoints; rendering samples
do not become extra editable stops. Linear/radial canvas drawing and vector
PDF output share those samples.

**Owner's CMYK policy:** match Illustrator's intended appearance. Convert CMYK
stops through RGB, blend in Oklab, then separate through the document profile,
including rendered endpoints and its black generation. Editable/native stop
values remain original; printed separations can change. There is no forced
K-free rule.

Modern AI writes the newer method plus a Classic alternate. Illustrator 29.2.1
opens that alternate as editable Classic gradients; saving there loses Oklab.
Illustrator 30.6.0 qualification (2026-10-23, two synthetic controls from
`209a170c14`) retains one Classic and three Perceptual methods per document,
original (2,3,2) editable Perceptual stops, channels, midpoints, radial alpha and
stroke geometry. Both saved returns reopen natively; the CMYK ICC stays
byte-identical. The returned PNGs confirmed that midpoints below 50% need a
mirrored power curve. With that correction, linear interiors differ by at most
1 RGB / 8 CMYK display levels on the native canvas, and 3 / 6 in independently
rendered vector PDF. Radial colour/opacity fields also qualify at the saved
cache's sample coordinates: canvas maximum 6 RGB / 4 CMYK display levels,
opacity within one 8-bit level. Independent PDF-function evaluation agrees
within 6 RGB levels / 1.3 CMYK ink percentage points. The larger radial-stop
PNG discrepancy comes from sampling the 150-by-67 raster preview; page PNG
pixel identity is not asserted. See the
[cache-grid qualification and remaining limits](PROOF-document-colors.md#radial-cache-sampling-qualification-2026-10-23).
Unknown extra settings, Perceptual spot-ink gradients and Perceptual output
inside opacity masks refuse safely; the extra setting is not labelled Dither
without a confirming control.
[Format and measured comparisons](PROOF-ai-interchange-history.md#native-oklab-gradients-2026-10-22).

### RGB PDF overprint

The page comparison and default editable PDF importer now simulate the bounded
`/MultiChannelPaint` pairs Illustrator writes: a Separation axial/radial shading
followed by an overprinted DeviceRGB shading on an explicitly RGB transparency
page. A disposable PDF preview gives that second shading Multiply appearance;
the original file and its separations are untouched. Resource/state dictionaries
are copied per page, leaving soft-mask Forms and other pages unchanged. SVG
import retains both editable ramps and their compositing. Ordinary image XObjects
elsewhere on the page are supported. Forms beside the pair can contain
paths, process colours, shadings, ordinary images and nested Forms. A state also used to paint
an image/Form, or looked up by a Form through inherited resources, stays
unchanged. Adjacent Forms keep their own states, even when they share an
indirect object with the page. DeviceGray soft-mask paint stays numeric.

With Poppler 26.08 or later, the pair can also be inside an ordinary Form
placed directly on the page. It must have its own shadings and complete
graphics states. Each placement needs a neutral parent state. PROOF gives
just that page a copy of the decoded Form with the corrected state.
A transparency group, mask, inherited resource or nested placement in the
marked Form keeps it outside this correction. The additional copies across
the document may contain up to 32 MiB of decoded content.

The limits are 100 MB of input, 256 pages, 8 MB of content per page,
complete known graphics states and exactly two shadings per marked pair.
Forms can nest eight levels deep. All placements on the page share a limit
of 64 Form calls, 8 MB of additional decoded content and one million tokens.
A parent must name its child in its own resources. Nested Forms must resolve
graphics states and XObjects locally. Form calls and their known Normal
states must have no active soft mask. A cycle, an ambiguous lookup or a
limit stops the correction for that page.

Text and patterns inside Forms, inline images, marked pairs in nested Forms,
nested marked paints, shared states, other blend and overprint modes and
other colour spaces retain existing handling. The optional Cairo-to-SVG
importer still needs separate work on compositing-filter bounds. Embedded
foreign PDF overprint remains outside that importer's bounded subset.

The Illustrator-saved RGB mixed-gradient control now opens natively; canvas
samples differ from Illustrator by at most 13 display levels and the default
PDF import by 11. The visual gate is unchanged. Both concurrent comparison
drawings use the same preview bytes; only corrected documents get a new cache
identity, preserving unrelated heavy-page cache entries.
[Implementation and controls](PROOF-ai-interchange-history.md#rgb-pdf-overprint-2026-10-22).
[Colour contract](PROOF-document-colors.md#an-ink-beside-process-colour-2026-10-22).

<a id="point-type-written-2026-10-23"></a>
### Point type written (2026-10-23)

Native saving writes point type as Illustrator keeps it: the stories in the
records' text documents (`%AI11_BeginTextDocument`, before `%%EndSetup`) and an
`/AI11Text` object naming its story where the text object is. Each line of a
text object is a paragraph; the lines share one anchor, each below the one
before by its leading (automatic where it is Illustrator's 120%). Runs carry the
font by PostScript name, the size, process fill and stroke and the other
features in the table above. The frame's matrix places the story; a uniform
scale goes into the sizes, so 16 px type reads as 12 pt in Illustrator. Type set
in a font standing in for one that isn't installed is written in that font's
name. Lines are the layout's chunks, so an import's lines (each placed by its
own x and y) and PROOF's own lines both write; an import's empty lines stay
empty paragraphs.

Illustrator 29.2.1 lays a story out again from its text, paragraphs and runs
when it opens a file, whatever layout the story keeps: a deliberately wrong
layout changes nothing (type spike, 2026-10-23). PROOF writes the layout for its
own reader only, each line where PROOF sets it, so its own files reopen natively
with every character in place. Illustrator 29.2.1 opened a synthetic control
(fonts, RGB/CMYK, tracking, leading, centring, a turned frame, superscript,
small caps, underline, a stroke without a fill) within anti-aliasing of PROOF's
drawing (a turned line within 0.13 pt); its re-save reopens natively in PROOF
within 12 levels of the original. An owner document with Illustrator type
(`2c7be7744c`, five stories in a font that isn't installed), imported and
written by PROOF, draws in Illustrator within 15 levels of the original file.
(Recorded as Illustrator 30.6 until 2026-10-23: the spike and these checks ran
in this machine's 29.2.1. The normal styles written are 30.6's, from a 30.6
file; 30.6 itself hasn't opened PROOF's type yet.)
[Records and keys](PROOF-ai-native-records.md#point-type-written-2026-10-23).

### Stretched letters and their strokes

Illustrator applies character scale to the letters. Only the frame matrix
acts on the stroke. When PROOF opens a story with a common character scale,
it keeps each run's weight separate from that scale. A turned or mirrored
frame with equal, perpendicular axes gives an even pen. A skew alone still
gives a skewed pen. When the frame already distorts the stroke and the
characters have different horizontal and vertical scales, PROOF keeps the
geometric mean of the two widths and names the approximation in the import
notes. The usual check against the PDF page still applies.

When saving live type, PROOF puts height into the size and relative width
into Illustrator's Horizontal Scale. It keeps the turn or reflection in
the frame and the page weight on each run. The same stretch applies to
the frame, tab stops and paragraph margins. For point type without a
stroke, a size or scale outside the supported range can stay in the
matrix as before. A skew with an even stroke
needs letter outlines instead. The copy keeps the stroke editable and
the export report names the text. A visibly uneven stroke on stretched
live type needs conversion before saving. The PDF page still follows
[PROOF's type rules](PROOF-type.md#stretching-letters-with-a-stroke).

Illustrator 29.2.1 opened ten saved controls with the size, scale, turn, stroke weight and number of
lines PROOF meant, and its own PDFs of them match PROOF's pages (2026-12-24). In the other direction,
twelve stretched stories made in Illustrator open as they look there. A skewed one among them opens but
can't be saved as live type again: the save names it and gives the reason.

<a id="area-type-written-2026-10-23"></a>
### Area type written (2026-10-23)

Native saving writes area type as Illustrator's area type: the story in its
frame, which the text object also carries as its `/Art` path, and Illustrator
lays it out again in the frame. Two sources:

- **An import's area type** (`proof:text-frame`, each visible line a positioned
  span). The import now keeps how each line ended (`proof:line-end`: `wrap`
  where the frame broke it, `break` at a line break typed inside the paragraph,
  Illustrator's U+0003; none at a paragraph's end), the paragraph's alignment in
  `text-align` (which the positioned lines don't follow; until now a centred
  paragraph whose lines kept a space at their ends came in as left-aligned), its
  hyphenation (`proof:hyphenate`) and the frame's first-baseline rule
  (`proof:first-baseline`). The writer joins wrapped lines back into their
  paragraphs and writes what the frame was too small to show
  (`proof:text-overflow`) after them. If a frame contains only hidden
  text and has no laid-out line, editable save stops. Restore a line
  in the frame or save as SVG to keep the text. A positioned line
  can be empty. A missing line would make the whole document reopen
  from its PDF preview, losing the hidden text in other frames too.
  A forced break on the last line stays a forced break even when
  the line has no characters. An empty wrapped line before more
  text would split its paragraph on reopening. Save as SVG, or
  restore the missing text or remove the empty line before saving.
  Positioned empty lines retain their paragraph's hyphenation setting.
  Paragraph indents are retained as `proof:paragraph-indents` on the positioned
  lines (first-line, start and end, in local text units), then written back to
  paragraph features 1–3. They scale with the text. Each hidden paragraph
  repeats the last visible line’s indents, including when the visible text
  ends mid-paragraph. Different margins in the hidden text, conflicting
  margins within a paragraph and malformed indents remain unsupported.
- **Type Inkscape flows into one shape** (`shape-inside`): the shape's outline is
  the frame, the layout's paragraphs and its typed line feeds end paragraphs,
  and the lines Inkscape wrapped are joined. Its first baseline is written fixed
  where Inkscape set it below the frame's top, since Illustrator's default puts
  it one ascent below (2.2 pt higher for 12 pt Arial).

The lines of point type an import kept with a typed line break are written with
one too. Refused by name: auto-wrapped type (`inline-size`; Illustrator has no
frame that grows yet in what PROOF writes), several shapes, `shape-subtract`,
`shape-padding`, type that overflows its shape (the layout keeps nothing of
it), justified paragraphs Inkscape flows into a shape, and a frame that is
skewed or not one outline. Stretched frames are checked by reopening their
records in memory and comparing the visible glyph outlines in points. An
import's justified paragraphs are written
with their alignment since 2026-10-24, in a rectangular frame
([records](PROOF-ai-native-records.md#justified-area-type-2026-10-24)).

**Checks** (Illustrator 29.2.1). Its own control (three frames: left with a
wrap, centred, right-aligned and turned with fixed leading), imported and
written by PROOF: Illustrator draws the write exactly as its own (no pixel
differs in the two upright frames) and its re-save puts every line where it
laid out the original. Inkscape's type in a rectangle, a centred one with an
empty paragraph, a circle and a turned rectangle with 20 pt leading: Illustrator
breaks every line where Inkscape did, and its re-save puts every line exactly
where Inkscape set it; the drawings differ only at glyph edges. The owner
document `15cad93e92` (four frames, typed line breaks) draws in Illustrator
within 59 levels of the original file, no block moved. Of the 11 documents that
area type held, the 4 it held alone now write; the rest wait on right-to-left
type, tabs, variable fonts and missing links.
[Records and keys](PROOF-ai-native-records.md#area-type-written-2026-10-23).

**Correctness control, 2026-10-23:** Illustrator 29.2.1 generated 15 frames:
left/centre/right alignment, unequal fractional margins and hanging first
lines, end spaces before paragraph/forced breaks and wrapping, and mixed line
ends. Imports, PROOF's complete native save in Illustrator, and Illustrator's
returned save in PROOF agree within the existing 99% ink/two-pixel tolerance
at 144 dpi. Every editable story and the indent settings return unchanged.
This confirms that the positioned-line representation already handles these
area end spaces; no change to shared text layout was needed. Permanent units
cover native margins/scaling, invalid settings, wrap/break distinctions and
each character's retained position.

**Further correctness cleanup, 2026-10-24:** automatic wrap hyphens are displayed
as generated spans (`proof:automatic-hyphen`), excluded from the editable story
and retained in the native line cache. Use Illustrator's terminal insertion map;
ligatures can cancel the extra glyph in a simple glyph/character count. Seven
hyphens in two copied documents (`5165c2ff0d`, `873a9cec8e`) now survive complete
saves and native reopening. Leading/trailing empty positioned lines are kept too:
six final forced breaks had otherwise vanished from the first document. Its
editable stories now compare exactly with the imported originals.

Illustrator 29.2.1 generated nine hyphenated lines across left/centre/right
frames. PROOF's drawings and Illustrator's native Save As return meet the same
144 dpi ink tolerance; the return retains all nine hyphens and exact editable
stories. Whole hidden text is laid out on a temporary document and retained
in the native records, preserving the original visibility and XML. Per-span
hiding or nonempty text without a writable layout is refused instead of dropped.
The PDF renderer now skips individually hidden items on its direct painting
path as it already did for transparency groups. All five appearance mismatches
found by the completed-family pass now save/reopen natively (six pages).

### Path type written (2026-10-23)

Modern native output writes one line of type on one open or closed path as
Illustrator's editable path type. It retains imported brackets or derives them
from SVG's start offset/alignment, reverses the path for `side="right"`, and
allows a closed path's interval to run past its start once. The reader, glyph
bounds and cursor follow those wrapped intervals too. Unsupported shifts,
decorations, character placement and multi-path forms refuse by name.
Rounding the SVG path and its end distance separately can leave the end
just past the last point. On an open path, an overrun within the 0.01
layout tolerance stops at the endpoint. Larger overruns and intervals
starting at or beyond the end are refused. Only closed paths can wrap.
On a closed path a tolerated overrun stops after one full turn. A tiny
interval across the seam stays short. The turn is identified from the
cubic positions before calculating their distances.

Each bracket is stored as a segment number and a position on that cubic
with nine decimal places. This keeps the placement of type on a long
reversed line and preserves narrow editable intervals, even when all
their letters are currently clipped. The writer measures the saved
cubics and bracket positions with the same rules as the reader. It
refuses a span that would collapse or reopen shorter than one millionth
of a point. The controls
`AiNativeImportTest.PathBrackets*` check reopening and editing.

With character scale, the supported path is a single straight horizontal
segment in the story's own coordinates. Its brackets move with the line.
The handles of a cubic can be anywhere in order along the segment, in
either direction. PROOF evaluates the bracket parameters on that cubic
before deriving the distances. For example, on a line with control
coordinates 0, 40, 160 and 200 pt, the quarter and three-quarter parameters
are at 42.5 and 157.5 pt. Saving checks the original SVG handles after
the path transform, before simplification can hide a bend or a reversal.
A straight quadratic qualifies when its handle lies on the segment.
For other paths the reader uses the PDF page and the writer refuses a
live stretched story.

Illustrator 29.2.1 retains all eight synthetic control stories and their exact
brackets on re-save. PROOF's master, native write and Illustrator return agree
in drawn placement: no dark ink beyond two pixels of the other drawing at
144 dpi. Pixel identity is not asserted; maximum edge differences reach 179
levels. The returned file opens natively. Illustrator 30.6 remains untested.

Source `/11` options are retained as `proof:ai-path-options` metadata in SVG.
Finite numeric cache values and validated scalar flags no longer force fallback
solely for differing from the original 12 pt control. Flip, effects and
non-baseline alignment still refuse. New native imports retain automatic curve
spacing as `proof:path-spacing="auto"`: smooth paths use a bounded font-metric
approximation, shared by glyphs, selection, hit testing and cursors. Native
saving emits `/11 << /6 false >>`; Illustrator recalculates its font caches.
Very tight inward bends, sharp corners and collapsed offsets remain explicit
refusals/fallbacks. Older SVGs that hold only source-option provenance retain
their existing arc-length layout.

Illustrator brackets now require whole letters and wrap overflowing words at
a break where possible. Alignment follows the fitted prefix, keeping the full
story editable; this applies to imported classic and automatic path type.
Ordinary SVG paths keep their SVG clipping semantics. A wholly clipped native
story stays live even when Illustrator omitted its cached layout frame.
[Records, limits and qualification](PROOF-ai-native-records.md#path-type-written-2026-10-23).

<a id="tabs-and-line-alignment-written-2026-10-23"></a>
### Tabs and line alignment written (2026-10-23)

Native saving writes the tabs of an import's left-aligned paragraph rulers as
Illustrator's own paragraph tab settings, in point and area type. Inkscape's
own tabs (which PROOF lays out without stops), tabs in a shape or on a path,
tabs in lines that aren't left-aligned and a ruler not measured from the type's
anchor or frame are refused by name.

Scaling a story can bring two tab stops very close together. Native
save keeps their separate positions and checks the resulting interval
and ruler as the reader will see them. A ruler or paragraph indent
outside the supported range after scaling stops the save. This also
applies to an indent on an empty line. Adjust the ruler, indent or text
scale before saving again.

Wrapped lines share a paragraph ruler. A justified paragraph cannot have
tabs, even when its final line starts at the left edge. On a line that
stretches to the frame, a nonbreaking space between words prevents native
saving. Trailing nonbreaking spaces and those on a natural-width final
line can stay in the editable story.

Illustrator aligns a centred or right-aligned line by its width with the spaces
at its end and without the tracking after its last letter, on every line.
Inkscape's layout leaves both out only at the end of a text's last line. An
import's point type is now laid out Illustrator's way
(`proof:line-alignment="illustrator"`): a centred story whose line ends in a
space keeps its alignment (it came in left-aligned until now, and was written
so), and tracked lines sit where Illustrator sets them. Inkscape's own type is
written with the anchors Illustrator needs to set its lines where Inkscape did;
lines that can't share one are refused. **Shared text layout (collaborator take
note):** `libnrtype/Layout-TNG-Compute.cpp` and `Layout-TNG-Input.cpp` read the
attribute; ordinary SVG text is laid out as before.

Illustrator 29.2.1 lays out both of PROOF's synthetic controls with every anchor
and line offset PROOF wrote (to five decimals) and both rulers as written; no
dark ink of either drawing is more than a pixel from the other's at 144 dpi.
The owner's tabbed document and one with a centred line ending in a space now
write. [Records, rules and checks](PROOF-ai-native-records.md#tabs-and-line-alignment-written-2026-10-23).

**New point type** (owner's decision, 2026-10-23: "otherwise the center
aligned text would be broken forever - terrible!"). Point type made with the
Text tool (a click) is laid out Illustrator's way from the start
(`proof:line-alignment="illustrator"`), so its centred and right-aligned lines,
tracked or ending in spaces, save where they are set instead of being refused.
Type set right to left or vertically keeps Inkscape's layout, as do area type
and type on a path, where Illustrator's rule for spaces at line ends isn't
measured. Text that already exists in an SVG is laid out as before.

## CFF fonts in PDF output (2026-10-23)

Ordinary OpenType fonts with CFF outlines stay live, embedded subset fonts in
PDF output, including the PDF pages of native `.ai` saves. PROOF's local
CapyPDF overlay fixes the pinned 0.21 subsetter's assumption that optional
Top DICT metadata is always present. It records each output table offset as
it writes it, accepts defaulted CID version/count metadata, and propagates a
required-entry error instead of continuing with a partial dictionary. Source
fonts are not repaired or installed again; glyph programs and private hint
data are retained in the subset. This adds no automatic outlining fallback.

[CapyPDF issue 105](https://github.com/jpakkane/capypdf/issues/105) was the
original CFF-in-OTF support, already included in the pinned version. Newer
[upstream code](https://github.com/jpakkane/capypdf/blob/9a8a8b53f55debbfd97835aca2827b74c324608c/src/cffsubsetter.cpp)
also tracks actual dictionary positions instead of hard-coded entry numbers.
PROOF retains its pinned dependency and applies the correction through its
existing exact-match overlay; review this overlay when updating that pin.

Checks: three focused units cover all 32 combinations of the five metadata
entries in ordinary and CID fonts (64 configurations), glyph removal/reordering,
private-dictionary retention and a missing-required-entry error. Seven generated
fonts pass 105 PDF/native-save checks: embedded CFF parsed independently with
fontTools, text extraction, native text reopen and identical raster output
between metadata variants. The failing installed-font reproducer and the
two-page copied document `873a9cec8e` now save complete native files with live
CFF text. The document reopens and its first-page 36 dpi comparison differs by
at most 19 channel levels; this is not pixel identity or a full-document
appearance qualification. No full census or whole lite set was run.

## Linked PDF/AI pages

Native reading retains the one-based `AI11 PlacedPDFPageIndex` in
`proof:pdf-page` (default 1). Screen/SVG reopen and ordinary PDF output use the
selected page, retaining its vectors, fonts and inks in PDF. Shared resources
are copied once; different pages remain distinct. Missing/invalid pages,
rotated pages and crop choices other than the PDF crop box fail closed.
This does not add linked PDF/AI pages to native AI writing.
[Placed-page contract and checks](PROOF-placed-pages.md).

The damaged 33-placement case `e1143523ac` still has an expected fallback: its
supplied companion lacks requested pages. The related 30-page production PDF
omits covers; correspondence with the older placements has not been mapped.
There is no automatic relinking or inferred difference in interior artwork.

<a id="the-illustrator-7-copy-what-it-keeps-and-refuses-2026-10-21"></a>
## Illustrator 7 copy

The qualified subset keeps editable paths, compound clips, groups/layers,
CMYK-defined inks and tints, supported classic gradients and opaque 8-bit
greyscale/RGB/CMYK embedded pictures. It uses one unnamed artboard and
Windows-1252 names. It does not need the bundled PDF backend.

It refuses transparency, opacity masks, patterns, meshes, type (named "type (Illustrator 7)"), picture links,
Registration, Lab/RGB-defined inks, mixed gradient models, hard stops and
Perceptual gradients, plus unsupported geometry/names. It does not retain the
document ICC profile or an artboard name. The combined subset was checked in
Illustrator 29.2.1 and back into PROOF; actual Illustrator 7 is untested.
[Full legacy subset and qualifications](PROOF-ai-interchange-history.md#the-illustrator-7-copy-what-it-keeps-and-refuses-2026-10-21).

### Older pictures without a data length

PROOF can read an opaque 8-bit gray, RGB or CMYK picture in a legacy
`FileFormat` 1–3 drawing when its `XI` record omits the byte-count
brackets. It requires the original matrix and twelve operands, a complete
pair of hexadecimal digits for each sample on lines beginning with `%`,
and a separate `%AI5_EndRaster` line. A truncated picture or ambiguous
boundary prevents opening the visible artwork from those records.
Modern records, binary samples and transparency still need their usual
headers and counts. PROOF continues to write counted records.

The check removed the brackets from copies of two generated version 7
drawings. Both kept all seven images in place and rendered identically
in PROOF, including the art after the images. The modified copies have
not been tested in Illustrator.

## Qualification and next work

**V1 checkpoint, 2026-10-24:** 871 hash-verified historical copies, 862 native
imports and 862 complete modern saves/native reopens, covering 1,330 PDF pages.
The same nine source inputs retain their PDF fallback; no reader regression
against `fb17863507`. Modern writing rises from that baseline's 802/862 to
862/862; legacy remains 100 records acceptances. All 60 formerly type-refused
cases are included in the complete-save qualification.

One full pass at `4a2fe20bbf` found five saved-page mismatches, all caused by
hidden artwork painted into PDF. Exact repeats at `bea629e857` pass on all six
affected pages. The 134/135-page stress cases exceeded the broad pass's 600 s
limit during reopening, then passed with 1,800 s limits and serial refinement
(778/970 s). Their gate/thresholds are unchanged. There was no second full pass.
All copied input hashes remain unchanged. Ordinary editor cold-open timings
were not measured by these serial stress qualifications.

Checks: importer 229 (227 pass, two opt-in skips), native output smoke 38/38,
phase-accounting units 4/4; Illustrator 29.2.1 area/indent controls 15 and
automatic-hyphen controls 9, native Save As and exact story returns. Drawings
meet the documented 99%-ink/two-pixel tolerance at 144 dpi. Existing missing
font/link regions retain the import gate's exclusions; resource checks guard
the reopen. These results do not certify arbitrary Illustrator editability
or press output. Evidence is local: `artifacts/v1-cleanup-20261023/`.
Future edits use affected units/controls/copies; another broad run needs a new
agreed completed-family milestone or evidenced broad regression.

The owner's v1 scope (2026-10-23) is the qualified interchange subset plus
bounded editable type writing. That implementation and its correctness cleanup
are now qualified. Extended
Oklab settings/freeform/named-ink controls, connected/folded mesh export,
richer masks/patterns, symbols, packaging and general overprint are later
extensions, tackled separately with their present refusals retained.
Spot inks can print on their own plates in PDF, including in supported
[Classic gradients](PROOF-spot-inks.md#pdf-plates-2026-10-24). PDF/X,
full press soft proofing and physical print matching are unfinished or unqualified;
this v1 plan does not certify press output.

For detailed evidence, use the feature references and dated history:

<a id="writer-recipe-named-and-multiple-artboards-verified-2026-10-02"></a>

- [Native container and artboard recipe](PROOF-ai-interchange-history.md#writer-recipe-named-and-multiple-artboards-verified-2026-10-02).

<a id="patterns-written-2026-10-21-after-srgb-gradients"></a>

- [Pattern format and qualification](PROOF-ai-interchange-history.md#patterns-written-2026-10-21-after-srgb-gradients).

<a id="opacity-masks-written-2026-10-22-after-patterns"></a>

- [Opacity-mask format and qualification](PROOF-ai-interchange-history.md#opacity-masks-written-2026-10-22-after-patterns).

<a id="transparency-and-blend-modes-in-the-modern-form-2026-10-21"></a>

- [Transparency records and remaining rendering limits](PROOF-ai-interchange-history.md#transparency-and-blend-modes-in-the-modern-form-2026-10-21).

<a id="editable-mesh-patches-written-2026-10-22"></a>

- [Mesh format, bounds and Illustrator qualification](PROOF-ai-interchange-history.md#editable-mesh-patches-written-2026-10-22).
- [Document colours](PROOF-document-colors.md), [spot inks](PROOF-spot-inks.md)
  and [native records](PROOF-ai-native-records.md).

Evidence under `artifacts/` is local to the machine that produced it and is not
part of the public repository. Artwork checks use copies; public reports refer
to artwork by a short content hash or generic description.

## Bounded Arabic/Hebrew type written (2026-10-23)

Horizontal point and bounded area type retain their complete editable stories,
uniform direction and Latin/Middle Eastern composer independently. Mixed Latin,
digits and punctuation, Arabic joining, vowel marks and lam–alef ligatures have
synthetic controls. The classic LTR Hebrew typed-order override is retained.
Unsupported combinations listed above still refuse by name.

The reader's former composer/direction mix-up is corrected. Shared text layout
also uses full bidi embedding levels for nested unwrapped LTR runs; ordinary
Latin layout is unchanged. RTL point type uses its physical editable anchor,
excluding an invisible return advance regenerated by Illustrator.

Illustrator 29.2.1 draws 22 point stories and two area stories within the
144 dpi ink-neighbourhood tolerance (99% within two pixels, no registration or
rescaling). Save As retains the complete editable stories and modes, and the
returned drawings are checked in PROOF too. This is a tolerance qualification,
not pixel identity or a qualification of every font/language combination.
The standalone bidi export smoke has 23 checks; importer and shared layout
regressions accompany it. No full artwork corpus was run.

Five exact copied documents were checked: four previously refused only for the
Middle Eastern composer now write and read back; the fifth retains its variable
font refusals. The four were also saved as complete native files and reopened
with editable text and matching PDF page counts. Three first-page 36 dpi renders
are pixel-identical before/after; the fourth differs by at most four channel
levels. Other pages were not appearance-qualified in this targeted round.
The historical type subset advances from 51/60 to **55/60 records acceptances**,
not a fresh whole-corpus or 55-file complete-save qualification. The five left
are variable-font cases. [Record details](PROOF-ai-native-records.md#direction-composer-and-bounded-bidi-output-2026-10-23).

## Variable fonts written (2026-10-23)

Installed TrueType and CFF2 variable-font instances retain editable axes in
native Illustrator stories: defaults, named styles, arbitrary coordinates and
custom axes. The working document remains variable. PDF embeds and subsets a
static instance at the loaded axes, retaining live text and Unicode; it does
not outline the text. This avoids CapyPDF's integer-axis truncation and CFF2
source limitations. Building the PDF backend requires HarfBuzz Subset >=13.0.
Unknown axes, axis declarations on static fonts and other unsupported type
features still refuse by name. [Implementation and checks](PROOF-ai-native-records.md#variable-font-instances-written-and-printed-2026-10-23).

Generated TrueType/CFF2/custom-only fonts pass 81 checks (54 plus the targeted
27 custom-only follow-up). Eleven Illustrator 29.2.1 controls retain all stories
and axes after native Save As. Source, PDF and returned drawings meet the 144 dpi
99%-ink/two-pixel tolerance without image registration or scaling. A provably
blank extra edge row from Illustrator's size rounding is excluded.

The five remaining copied cases `531c38e241`, `96dedd9f17`, `afb1bd2f13`,
`4263c1ce8a`, `5165c2ff0d` now pass the records writer and complete native saves.
They reopen natively with editable type and matching PDF page counts: 13/2/2/8/8.
First-page 36 dpi before/after comparisons have equal dimensions and maximum
channel differences 2, 7, 7, 2 and 2 respectively; other pages were not appearance
qualified in this targeted round. All copied input hashes are unchanged.
The historical 60-case type subset is now **60/60 records accepted**, not a fresh
whole-corpus or 60-file complete-save qualification. Remaining bounded type
correctness work and the planned v1 qualification remain separate.

<a id="type-in-spot-inks-2026-10-24"></a>
## Type in spot inks (2026-10-24)

Type in a spot ink now keeps the ink both ways. Illustrator names an ink on type
by an art style: each character's paint is a `/CAITextPaint` whose `/5` is the
name of a `/KnownStyle` among the records, and that style's line is the ink's,
as a path filled with it has (`c m y k (name) tint x`, `... type Xx`). The reader
used to take the colour kept beside the name, so a Pantone on type came in as its
process stand-in, and a Lab ink at a tint as its full strength (Illustrator keeps
a Lab ink's untinted RGB there). It now reads the style: the characters get the
ink's swatch at its tint, the same swatch a path in that ink has; a global process
colour (`Xk`) gets its named process swatch. Registration (`Xs`, `Xz`) is read the
same way.

Native saving writes such type as Illustrator does: one `(Anon PROOF n)` style for
each ink and tint, with the line the path writer writes for that ink (a stroke's
style fills with it, as Illustrator's do), before the text documents; the
characters name it. Inks are declared as for paths. A character still has no
opacity of its own, so an ink at an opacity stays refused, as do gradients and
patterns on type.

**Illustrator 29.2.1.** Its own control (CMYK, Lab and RGB inks, a tint, a stroke,
a global process colour, mixed runs) reads back into PROOF with every character in
its ink and tint. PROOF's control (point type in a CMYK ink, a Lab ink at 40% with
a word stroked in an RGB ink at 60%, process type with a word in an ink, area type
in a Lab ink) opens in Illustrator with every character's spot, kind, tint and
stroke weight as written; Illustrator's Save As reopens natively in PROOF with
all of them again. With alerts off, Illustrator tagged its copy with its working
profile, so two saturated inks display up to 26 levels apart; the definitions are
the same.

**Checks.** Importer 231 (229 pass, two opt-in skips), two of them new: the
reader and import with Illustrator's own lines for six inks and colours, fill and
stroke, and the writer's round trip. Reader 79. The new export smoke
`ai-spot-type-output-smoke.py`: 16 checks. The 12 of the 871 copied inputs whose
type names an ink style (6 inks, 6 global process colours) were rerun through the
writer census with complete saves: all 12 keep their import result, writer
acceptance, saved and returned page counts and gate measures from the v1
qualification, the 134-page stress case with its v1 serial retry (763 s). No
broad run.

PDF output prints type in an ink on the ink's plate, as it does a path in one
(since 2026-10-24, [PDF plates](PROOF-spot-inks.md#pdf-plates-2026-10-24)).
[Record details](PROOF-ai-native-records.md#type-in-spot-inks-2026-10-24).

## Object names (2026-10-25)

Native saving now keeps the names of objects, clipping paths and layers, written
as Illustrator writes them: an XML id in the dictionary after each, unique in the
document as Illustrator makes it. A clone's copy takes the clone's name, else the
name of what it shows. Reading now takes names with characters past U+FFFF (an
emoji), which came in broken. Illustrator 29.2.1 opens PROOF's save of its own
36-name control with the same names, kinds and order. The Illustrator 7 copy
names only layers, as before.
[Record details](PROOF-ai-native-records.md#object-names-2026-10-25).

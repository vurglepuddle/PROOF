"""PDF outlines and cutting exemptions; synthetic fixtures, no desktop input."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image, ImageChops, ImageFilter, ImageStat
from pypdf import PdfReader
from pypdf.generic import ContentStream


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--inkscape', required=True, type=Path)
    ap.add_argument('--dll-dir', type=Path)
    ap.add_argument('--data-dir', type=Path)
    ap.add_argument('--pdftoppm', required=True, type=Path)
    ap.add_argument('--output', required=True, type=Path)
    only = ap.add_mutually_exclusive_group()
    only.add_argument('--missing-glyph-only', action='store_true')
    only.add_argument('--clone-display-only', action='store_true')
    only.add_argument('--path-decoration-only', action='store_true')
    args = ap.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C')
    if args.dll_dir:
        env['PATH'] = str(args.dll_dir.resolve()) + os.pathsep + env['PATH']
    if args.data_dir:
        env['INKSCAPE_DATADIR'] = str(args.data_dir.resolve())
    checks = []

    def check(name, condition, detail=''):
        checks.append(dict(name=name, passed=bool(condition), detail=detail))
        print(('PASS ' if condition else 'FAIL ') + name + (' ' + detail if detail else ''), flush=True)

    def finish():
        (out / 'report.json').write_text(json.dumps(checks, indent=2), encoding='utf-8')
        print(f'{sum(c["passed"] for c in checks)}/{len(checks)} checks passed. {out / "report.json"}', flush=True)
        raise SystemExit(0 if all(c['passed'] for c in checks) else 1)

    def run(label, command, environment):
        result = subprocess.run([str(c) for c in command], env=environment, capture_output=True, timeout=240)
        (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
        return result

    def export_environment(label, outlined):
        profile = out / (label + '-profile')
        profile.mkdir()
        environment = env.copy()
        for name in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            folder = profile / name.lower()
            folder.mkdir()
            environment[name] = str(folder)
        preferences = ET.Element('inkscape')
        extensions = ET.SubElement(preferences, 'group', id='extensions')
        extensions.set('org.inkscape.output.pdf.capypdf.strokesToPath', str(outlined).lower())
        ET.ElementTree(preferences).write(Path(environment['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        return environment

    def export(label, source, outlined, text=False, preflight=False):
        environment = export_environment(label, outlined)
        if preflight:
            result = run(label + '-preflight', [args.inkscape.resolve(), '--preflight=print', source], environment)
            findings = json.loads(result.stdout)['findings']
            check(label + ': preflight confirms the unsupported character', result.returncode == 0 and any(
                f['object'] == 'mixed' and f['rule'] == 'missing-glyph' and f['severity'] == 'problem' for f in findings))
        target = out / (label + '.pdf')
        command = [args.inkscape.resolve(), source, f'--export-filename={target}', '--export-pdf-version=1.7']
        if text:
            command.append('--export-text-to-path')
        result = run(label, command, environment)
        check(label + ': exported', result.returncode == 0 and target.is_file())
        return target

    def operators(reader):
        found = []

        def walk(content, resources):
            for values, op in ContentStream(content, reader).operations:
                found.append(op)
                if op == b'Do':
                    obj = resources['/XObject'][values[0]].get_object()
                    if obj.get('/Subtype') == '/Form':
                        walk(obj, obj.get('/Resources', resources))

        page = reader.pages[0]
        walk(page.get_contents(), page['/Resources'])
        return found

    def render(label, pdf):
        prefix = out / label
        result = run(label, [args.pdftoppm.resolve(), '-r', '144', '-singlefile', '-png', pdf, prefix], env)
        check(label + ': independent render', result.returncode == 0)
        with Image.open(prefix.with_suffix('.png')) as image:
            return image.convert('RGB')

    if args.path_decoration_only:
        # The first underline crosses a corner. The second story shifts
        # its struck letters and also uses the grouped span paint path.
        source = out / 'path-decoration.svg'
        source.write_text('''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
          xmlns:proof="urn:x-proof:document:1" width="320" height="2100" font-size="24" font-family="sans-serif">
          <defs>
            <path id="bend" d="M20 76 L160 25 L300 76"/>
            <!-- A fractional leg length must not shorten either strike at the join. -->
            <path id="fractional" d="M-42 104 L160 25 L362 104"/>
            <!-- The two occupied legs have another bend beyond each end of the text. -->
            <path id="poly" d="M40 85 L80 85 L160 25 L240 85 L280 85"/>
            <!-- The float span starts are less precise far down a long path. -->
            <path id="long" d="M10 77 L5054 66 L5160 25 L5266 66 L10310 77"/>
            <!-- Each half of the lettering crosses a bend before reaching a horizontal leg. -->
            <path id="three" d="M20 62 H136 L160 44 L184 62 H300"/>
            <path id="reverse" d="M300 62 H184 L160 44 L136 62 H20"/>
            <path id="hairpin" d="M20 50 H170 L150 40 H300"/>
            <path id="break" d="M20 76 L150 25 M170 25 L300 76"/>
            <path id="smooth" d="M20 76 C100 8 220 8 300 76"/>
            <clipPath id="clip"><text id="silhouette" text-anchor="middle" text-decoration="underline"><textPath
              xlink:href="#break" startOffset="50%">HHHHHH</textPath></text></clipPath>
          </defs>
          <text id="corner" text-anchor="middle" style="text-decoration:underline #f00"><textPath
            id="under" xlink:href="#bend" startOffset="50%">HHHHHH</textPath></text>
          <text id="raised" text-anchor="middle" transform="translate(0 100)"><textPath
            xlink:href="#smooth" startOffset="50%"><tspan id="strike" opacity=".5" baseline-shift="2px"
            style="text-decoration:line-through #f00">HHHHHH</tspan></textPath></text>
          <text id="regular" text-anchor="middle" transform="translate(0 200)" style="text-decoration:underline #f00"><textPath
            xlink:href="#smooth" startOffset="50%">HHHHHH</textPath></text>
          <text id="broken" text-anchor="middle" transform="translate(0 300)" style="text-decoration:underline #f00"><textPath
            id="broken-underline" xlink:href="#break" startOffset="50%">HHHHHH</textPath></text>
          <text id="tilted" text-anchor="middle" transform="translate(0 400)" rotate="20"><textPath
            xlink:href="#smooth" startOffset="50%"><tspan id="tilted-strike" opacity=".5"
            style="text-decoration:line-through #f00">HHHHHH</tspan></textPath></text>
          <text id="excluded" transform="translate(0 500)" rotate="20"><textPath xlink:href="#smooth">H<tspan
            visibility="hidden" text-decoration="underline">HH</tspan><tspan opacity="0" text-decoration="line-through">HH</tspan><tspan
            style="text-decoration-line:underline;text-decoration-fill:none">HH</tspan></textPath></text>
          <text id="cropped" transform="translate(0 600)"><textPath xlink:href="#smooth" proof:path-start="0"
            proof:path-end="24">H<tspan baseline-shift="2px" text-decoration="underline">HHHH</tspan></textPath></text>
          <rect transform="translate(0 700)" width="320" height="100" clip-path="url(#clip)"/>
          <text id="gap" text-anchor="middle" transform="translate(0 800)"><textPath xlink:href="#fractional"
            startOffset="50%"><tspan id="gap-start" style="text-decoration:line-through #f00">HHH</tspan><tspan
            style="text-decoration:line-through #00f">HHH</tspan></textPath></text>
          <text id="inside" text-anchor="middle" transform="translate(0 900)"><textPath xlink:href="#bend"
            startOffset="50%"><tspan style="text-decoration:underline #f00">HHH</tspan><tspan
            style="text-decoration:underline #00f">HHH</tspan></textPath></text>
          <text id="poly-gap" text-anchor="middle" transform="translate(0 1000)"><textPath xlink:href="#poly"
            startOffset="50%"><tspan id="poly-start" style="text-decoration:line-through #f00">HHH</tspan><tspan
            style="text-decoration:line-through #00f">HHH</tspan></textPath></text>
          <text id="poly-whole" text-anchor="middle" transform="translate(0 1100)" style="text-decoration:line-through #f00">
            <textPath xlink:href="#poly" startOffset="50%">HHHHHH</textPath></text>
          <text id="poly-shared" text-anchor="middle" transform="translate(0 1200)" style="text-decoration:line-through #f00">
            <textPath xlink:href="#poly" startOffset="50%">HHH<tspan fill="#333">HHH</tspan></textPath></text>
          <text id="three-whole" text-anchor="middle" transform="translate(0 1300)" style="text-decoration:line-through #f00">
            <textPath xlink:href="#three" startOffset="50%">HHHHHH</textPath></text>
          <text id="three-gap" text-anchor="middle" transform="translate(0 1400)"><textPath xlink:href="#three"
            startOffset="50%"><tspan id="three-start" style="text-decoration:line-through #f00">HHH</tspan><tspan
            style="text-decoration:line-through #00f">HHH</tspan></textPath></text>
          <text id="three-shared" text-anchor="middle" transform="translate(0 1500)" style="text-decoration:line-through #f00">
            <textPath xlink:href="#three" startOffset="50%">HHH<tspan fill="#333">HHH</tspan></textPath></text>
          <text id="three-back" text-anchor="middle" transform="translate(0 1600)" style="text-decoration:line-through #f00">
            <textPath xlink:href="#reverse" startOffset="50%">HHHHHH</textPath></text>
          <text id="three-inside" text-anchor="middle" transform="translate(0 1700)"><textPath xlink:href="#reverse"
            startOffset="50%"><tspan style="text-decoration:line-through #f00">HHH</tspan><tspan
            style="text-decoration:line-through #00f">HHH</tspan></textPath></text>
          <text id="folded" text-anchor="middle" transform="translate(0 1800)" style="text-decoration:line-through #f00">
            <textPath id="folded-strike" xlink:href="#hairpin" startOffset="50%">HHHHHH</textPath></text>
          <text id="long-gap" text-anchor="middle" font-size="24.001" transform="translate(-5000 1900)">
            <textPath xlink:href="#long" startOffset="50%"><tspan id="long-start" style="text-decoration:line-through #f00">HHH</tspan><tspan
            style="text-decoration:line-through #00f">HHH</tspan></textPath></text>
          <text id="long-shared" text-anchor="middle" font-size="24.001" transform="translate(-5000 2000)"
            style="text-decoration:line-through #f00"><textPath
            xlink:href="#long" startOffset="50%">HHH<tspan fill="#333">HHH</tspan></textPath></text>
        </svg>''', encoding='utf-8')
        digest = hashlib.sha256(source.read_bytes()).digest()
        result = run('path-preflight', [args.inkscape.resolve(), '--preflight=print', source],
                     export_environment('path-preflight', False))
        rows = sorted((f['object'], f['source'], f['severity'], f['page'])
                      for f in json.loads(result.stdout)['findings'] if f['rule'] == 'text-path-decoration')
        check('path-decoration: only the missing lines in preflight', result.returncode == 0 and rows == [
            ('broken', 'broken-underline', 'warning', 1), ('folded', 'folded-strike', 'warning', 1),
            ('tilted', 'tilted-strike', 'warning', 1)], str(rows))
        gaps = [(f['object'], f['source'], f['severity'], f['page'])
                for f in json.loads(result.stdout)['findings'] if f['rule'] == 'text-path-decoration-gap']
        check('path-decoration: only the outside joins have a gap',
              sorted(gaps) == [('gap', 'gap-start', 'warning', 1), ('long-gap', 'long-start', 'warning', 1),
                               ('poly-gap', 'poly-start', 'warning', 1), ('three-gap', 'three-start', 'warning', 1)], str(gaps))
        def warns_once(lines, expected):
            if len(lines) != 1:
                return False
            names, sep, _ = lines[0].partition(']:')
            return sep and names.startswith('Warning [') and sorted(names.removeprefix('Warning [').split(', ')) == expected

        for label, paths in (('path-live', False), ('path-outlined', True)):
            pdf = export(label, source, False, text=paths)
            log = (out / (label + '.log')).read_text(encoding='utf-8', errors='replace')
            warnings = [line for line in log.splitlines() if 'An underline or strikethrough on a path' in line]
            check(label + ': one warning for the missing lines',
                  warns_once(warnings, ['broken', 'folded', 'tilted']), str(warnings))
            joins = [line for line in log.splitlines() if 'Check the gap at the bend' in line]
            check(label + ': one warning names all outside joins',
                  warns_once(joins, ['gap', 'long-gap', 'poly-gap', 'three-gap']), str(joins))
            ops = operators(PdfReader(pdf, strict=True))
            check(label + ': expected text mode', (b'BT' in ops) != paths)
            # Keep the warning tied to what this writer actually left off the page.
            # Once the missing lines are supported the findings must change too.
            image = render(label + '-render', pdf)

            def stripe(row):
                top, bottom = [round(image.height * i / 21) for i in (row, row + 1)]
                return image.crop((0, top, image.width, bottom))

            for row, story in ((0, 'corner'), (1, 'raised'), (2, 'regular'), (3, 'broken'), (4, 'tilted'), (18, 'folded')):
                region = stripe(row)
                colors = region.getcolors(region.width * region.height)
                letters = sum(n for n, rgb in colors if max(rgb) < 205)
                red = sum(n for n, (r, g, b) in colors if r > max(g, b) + 60)
                check(f'{label}: visible letters and expected decoration on {story}',
                      letters > 200 and (red > 60 if row < 3 else red == 0),
                      f'letters={letters}, red={red}')
            for row, story in ((8, 'gap'), (10, 'poly-gap'), (11, 'poly-whole'), (12, 'poly-shared'),
                               (13, 'three-whole'), (14, 'three-gap'), (15, 'three-shared'),
                               (16, 'three-back'), (17, 'three-inside'), (19, 'long-gap'),
                               (20, 'long-shared')):
                region = stripe(row)
                red_x, blue_x = set(), set()
                for i, (r, g, b) in enumerate(region.getdata()):
                    if r > max(g, b) + 60:
                        red_x.add(i % region.width)
                    if b > max(r, g) + 60:
                        blue_x.add(i % region.width)
                if story.endswith('gap'):
                    check(f'{label}: a visible gap separates both colours on {story}',
                          bool(red_x and blue_x and max(red_x) + 1 < min(blue_x)),
                          f'last red={max(red_x, default=None)}, first blue={min(blue_x, default=None)}')
                elif story == 'three-inside':
                    check(f'{label}: reversed independent strikes touch on the inside',
                          bool(red_x and blue_x and min(red_x) <= max(blue_x) + 1))
                else:
                    middle = region.width // 2
                    reach = 45 if story.startswith('three-') else 12  # cover the two outer joints too
                    missing = sorted(set(range(middle - reach, middle + reach)) - red_x)
                    check(f'{label}: continuous strike across {story}', not missing, f'missing columns={missing}')
        check('path-decoration: source unchanged', hashlib.sha256(source.read_bytes()).digest() == digest)
        finish()

    if args.clone_display_only:
        # Each cell is 56 px wide. Place the chain before its hidden middle
        # link so the outline pass must detach the entire chain in one go.
        source = out / 'clone-display.svg'
        source.write_text('''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
          width="448" height="64" viewBox="0 0 448 64" font-family="sans-serif" font-size="36" font-weight="bold">
          <defs>
            <text id="letter" x="10" y="46">H</text>
            <text id="explicit" x="10" y="46" style="display:inline;visibility:visible">H</text>
            <rect id="off" x="10" y="14" width="28" height="32" display="none"/>
          </defs>
          <use id="control" xlink:href="#letter"/>
          <!-- A stroke inside the visible control verifies that outlining really ran. -->
          <path d="M21 30h2" stroke="black" fill="none"/>
          <use id="attribute" xlink:href="#letter" x="56" display="none"/>
          <use id="css" xlink:href="#explicit" x="112" style="display:none"/>
          <use id="chain" xlink:href="#middle" x="56"/>
          <use id="middle" xlink:href="#letter" x="168" display="none"/>
          <use id="source-off" xlink:href="#off" x="280" display="inline"/>
          <use id="override" xlink:href="#letter" x="336" display="none" style="display:inline"/>
          <use id="visible" xlink:href="#explicit" x="392" visibility="hidden"/>
        </svg>''', encoding='utf-8')
        digest = hashlib.sha256(source.read_bytes()).digest()
        cells = ('control', 'attribute', 'css', 'middle', 'chain', 'source-off', 'override', 'visible')
        shown = ('control', 'override', 'visible')
        boxes = []
        for label, paths, strokes in (('clone-live', False, False), ('clone-outlined', True, False),
                                      ('clone-strokes', False, True)):
            pdf = export(label, source, strokes, text=paths)
            ops = operators(PdfReader(pdf, strict=True))
            check(label + ': expected text mode',
                  (b'BT' not in ops and any(op in (b'f', b'f*') for op in ops)) if paths else b'BT' in ops)
            check(label + ': expected stroke mode', any(op in (b'S', b's', b'B', b'B*', b'b', b'b*')
                                                        for op in ops) != strokes)
            ink = render(label + '-render', pdf).convert('L').point(lambda v: 255 if v < 224 else 0)
            edges = [round(i * ink.width / len(cells)) for i in range(len(cells) + 1)]
            row = {name: ink.crop((edges[i], 0, edges[i + 1], ink.height)).getbbox()
                   for i, name in enumerate(cells)}
            boxes.append(row)
            leaked = {name: box for name, box in row.items() if name not in shown and box}
            check(label + ': hidden cells blank', not leaked, str(leaked))
            check(label + ': control and visible overrides painted', all(row[name] for name in shown),
                  str({name: row[name] for name in shown}))
        # Leave room for font hinting in the live PDF at 144 dpi.
        check('clone-display: same visible ink positions', all(
            boxes[0][name] and other[name] and
            all(abs(a - b) <= 2 for a, b in zip(boxes[0][name], other[name]))
            for name in shown for other in boxes[1:]))
        check('clone-display: source unchanged', hashlib.sha256(source.read_bytes()).digest() == digest)
        finish()

    fixtures = {
        'ordinary': '''<path d="M20 25 C60 5 110 55 180 25 L180 65 L20 65Z"
          style="fill:#ffb040;stroke:#2060c0;stroke-width:5;stroke-opacity:0.6;opacity:0.8;
          stroke-linejoin:round;stroke-dasharray:13 5"/>''',
        'cut-layer': '''<g inkscape:groupmode="layer" inkscape:label="CutContour"><g
          inkscape:groupmode="layer" inkscape:label="Nested"><path d="M20 30H180"
          style="fill:none;stroke:#d02040;stroke-width:3"/></g></g>''',
        'cut-ink': '''<defs><linearGradient id="cut" inkscape:swatch="solid" proof:ink="CutContour"
          proof:ink-alternate="device-cmyk(0 1 0 0)"><stop stop-color="device-cmyk(0 1 0 0)"/></linearGradient></defs>
          <path d="M20 30H180" style="fill:none;stroke:url(#cut);stroke-width:3"/>''',
        'text': '''<text x="10" y="30" style="font-family:Arial;font-size:20px">OUTLINEME</text>
          <g inkscape:groupmode="layer" inkscape:label="Die line"><g><text x="10" y="65"
          style="font-family:Arial;font-size:20px">KEEPCUT</text></g></g>''',
        'clones-masks-markers': '''<defs>
          <marker id="arrow" orient="auto" markerWidth="4" markerHeight="4" refX="3" refY="2">
            <path d="M0 0L4 2L0 4Z" fill="context-stroke"/></marker>
          <clipPath id="clip"><rect x="10" y="5" width="180" height="80"/></clipPath>
          <mask id="mask"><rect width="220" height="100" fill="white"/></mask></defs>
          <g clip-path="url(#clip)" mask="url(#mask)"><path id="source" d="M20 15H150"
          style="fill:none;stroke:#2060c0;stroke-width:3;marker-end:url(#arrow)"/>
          <use xlink:href="#source" y="25"/><g inkscape:groupmode="layer" inkscape:label="Thru-cut">
          <use xlink:href="#source" y="50"/></g></g>''',
    }
    # U+0378 is unassigned. Valid neighbours still produce a usable outline,
    # so an all-or-nothing conversion check cannot catch the missing glyph.
    source = out / 'missing-glyph.svg'
    source.write_text('''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
      width="220" height="110" style="font-family:sans-serif;font-size:20px">
      <defs><text id="template" x="10" y="25">A&#x378;B</text></defs>
      <text id="mixed" x="10" y="25">A<tspan fill="blue">&#x378;B&#x378;</tspan>C</text>
      <use id="placed" xlink:href="#template" y="35"/>
      <text id="ordinary" x="10" y="95">X Y<tspan visibility="hidden">&#x378;</tspan><tspan
        opacity="0"><tspan>&#x378;</tspan></tspan><tspan fill="none">&#x378;</tspan>Z</text>
      <g display="none"><text id="unused">H&#x378;</text></g>
    </svg>''', encoding='utf-8')
    digest = hashlib.sha256(source.read_bytes()).digest()
    pdf = export('missing-glyph', source, False, text=True, preflight=True)
    log = (out / 'missing-glyph.log').read_text(encoding='utf-8', errors='replace')
    warnings = [line for line in log.splitlines() if 'Some characters have no matching glyph' in line]
    check('missing-glyph: one warning for the visible text and detached copy only',
          len(warnings) == 1 and warnings[0].startswith(('Warning [mixed, placed]:', 'Warning [placed, mixed]:')),
          str(warnings))
    ops = operators(PdfReader(pdf, strict=True))
    check('missing-glyph: output is outlined', b'BT' not in ops and any(op in (b'f', b'f*') for op in ops))
    image = render('missing-glyph-render', pdf).convert('L')
    scale = image.height / 110
    check('missing-glyph: all three rows retain their ordinary letters', all(
        image.crop((0, round(y * scale), image.width, round((y + 30) * scale))).getextrema()[0] < 128
        for y in (0, 35, 70)))
    check('missing-glyph: source unchanged', hashlib.sha256(source.read_bytes()).digest() == digest)

    stroke_ops = {b'S', b's', b'B', b'B*', b'b', b'b*'}
    if args.missing_glyph_only:
        fixtures = {}
    for name, body in fixtures.items():
        source = out / (name + '.svg')
        source.write_text('''<svg xmlns="http://www.w3.org/2000/svg"
          xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1"
          xmlns:xlink="http://www.w3.org/1999/xlink" width="220" height="100" viewBox="0 0 220 100">'''
          + body + '</svg>', encoding='utf-8')
        digest = hashlib.sha256(source.read_bytes()).digest()
        before = export(name + '-before', source, False)
        after = export(name + '-after', source, True, text=name == 'text')
        a, b = PdfReader(before, strict=True), PdfReader(after, strict=True)
        before_ops, after_ops = operators(a), operators(b)
        check(name + ': strict PDF 1.7', a.pdf_header == b.pdf_header == '%PDF-1.7')
        count = sum(op in stroke_ops for op in after_ops)
        if name == 'ordinary':
            check(name + ': reference strokes', any(op in stroke_ops for op in before_ops))
            check(name + ': outlined output has fills and no stroke operators', count == 0 and any(op in {b'f', b'f*'} for op in after_ops))
        elif name.startswith('cut-'):
            check(name + ': cutting stroke retained', count == 1)
        elif name == 'text':
            check(name + ': ordinary text outlined', 'OUTLINEME' not in b.pages[0].extract_text())
            check(name + ': cutting text retained', 'KEEPCUT' in b.pages[0].extract_text())
        else:
            check(name + ': only cutting clone stays stroked', count == 1)
        left, right = render(name + '-before-render', before), render(name + '-after-render', after)
        diff = ImageChops.difference(left, right)
        mean = sum(ImageStat.Stat(diff).mean) / 3
        changed = sum(max(pixel) > 16 for pixel in diff.getdata()) / (diff.width * diff.height)
        if name == 'text':
            # Live fonts are hinted; glyph outlines may move an edge by one pixel at 144 dpi.
            a_ink, b_ink = [im.convert('L').point(lambda v: 255 if v < 224 else 0) for im in (left, right)]
            outside = (ImageChops.subtract(a_ink, b_ink.filter(ImageFilter.MaxFilter(3))).getbbox() or
                       ImageChops.subtract(b_ink, a_ink.filter(ImageFilter.MaxFilter(3))).getbbox())
            check(name + ': appearance retained within one pixel', mean <= 0.5 and outside is None, f'mean={mean:.4f}')
        else:
            check(name + ': appearance retained', mean <= 0.5 and changed <= 0.005, f'mean={mean:.4f}, changed={changed:.5f}')
        check(name + ': source unchanged', hashlib.sha256(source.read_bytes()).digest() == digest)

    finish()


if __name__ == '__main__':
    main()

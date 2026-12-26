# SPDX-License-Identifier: GPL-2.0-or-later
"""A gradient with spot inks prints on their plates, and stays in them through a PDF and an .ai.

The controls use small SVGs. Sample 40 positions along a ramp and three rows for the mixed radial
fills. The expected amounts come from the stops and their midpoints. Ghostscript must
find that much on each plate in the PDF, on reopening it, and where supported on the native
.ai page and after opening that .ai. Compare opaque single-ink ramps to their tint swatches.
No desktop input.
"""
import argparse
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from math import hypot, log, sqrt
from pathlib import Path
from xml.etree import ElementTree
from urllib.parse import quote
from xml.sax.saxutils import quoteattr

from PIL import Image

PROCESS = ('Cyan', 'Magenta', 'Yellow', 'Black')
NATIVE = '--export-extension=org.inkscape.output.ai.native'
RED, LEAF, VIOLET = 'PROOF Red', 'PROOF Leaf', 'PROOF Violet'
SUMMER = 'PROOF Encre \u00e9t\u00e9'
INKS = {RED: 'device-cmyk(0 0.9 0.7 0.05)', LEAF: 'device-cmyk(0.306 0 0.6 0)', VIOLET: 'lab(45 55 -30)',
        SUMMER: 'device-cmyk(0.5 0 0 0.2)', 'All': 'device-cmyk(1 1 1 1)'}
X0, LENGTH, SAMPLES = 20, 200, 40


def shown(ink, tint):
    """The colour a swatch of that tint has (SpotInk::display_color)."""
    space, numbers = re.fullmatch(r'([\w-]+)\((.*)\)', INKS[ink]).groups()
    v = [float(n) for n in numbers.split()]
    v = [100 - tint * (100 - v[0]), tint * v[1], tint * v[2]] if space == 'lab' else [tint * n for n in v]
    return f"{space}({' '.join(f'{n:.6g}' for n in v)})"


def stop(offset, colour, midpoint=None, opacity=1):
    """`colour`: (ink, tint), four CMYK amounts, or an RGB colour as text."""
    ink = isinstance(colour, tuple) and len(colour) == 2
    css = shown(*colour) if ink else colour if isinstance(colour, str) else f"device-cmyk({' '.join(map(str, colour))})"
    text = f'<stop offset="{offset}" style="stop-color:{css};stop-opacity:{opacity}"'
    if ink:
        text += f' proof:ink={quoteattr(colour[0])} proof:ink-alternate="{INKS[colour[0]]}" proof:ink-tint="{colour[1]}"'
    if midpoint:
        text += f' proof:gradient-midpoint="{midpoint}"'
    return text + '/>'


def ramp(stops, t):
    """The amount on each plate at `t`: straight between the stops, or along the midpoint's curve."""
    full = []
    for s in stops:
        offset, colour, midpoint, opacity = (*s, None, 1)[:4] if len(s) == 2 else (*s, 1)[:4]
        # RGB process amounts are measured against an independent RGB ramp below.
        if isinstance(colour, str):
            amounts = {}
        elif len(colour) == 2:
            amounts = {colour[0]: colour[1]}
        else:
            amounts = dict(zip(PROCESS, colour))
        full.append((offset, {k: v for k, v in amounts.items()}, midpoint or 0.5, opacity))
    if t <= full[0][0]:
        return {k: v * full[0][3] for k, v in full[0][1].items()}
    for (o0, a, midpoint, p), (o1, b, _, q) in zip(full, full[1:]):
        if o0 <= t < o1:
            # Illustrator 29.2 PDF runs an interval below 50% backwards with
            # the endpoints swapped. At 20%, for example, N is 3.10628.
            u = (t - o0) / (o1 - o0)
            v = (1 - (1 - u) ** (log(.5) / log(1 - midpoint)) if midpoint < .5
                 else u ** (log(.5) / log(midpoint)))
            return {k: (a.get(k, 0) * (1 - v) + b.get(k, 0) * v) * (p * (1 - v) + q * v) for k in {**a, **b}}
    return {k: v * full[-1][3] for k, v in full[-1][1].items()}


CYAN, TAN, PAPER = (1, 0, 0, 0), (0, 0.2, 0.55, 0.1), (0, 0, 0, 0)
# name: (stops, options). With no `spread` the gradient goes once from X0 to X0 + LENGTH.
CASES = {
    'tints': ([(0, (RED, 1)), (1, (RED, 0.2))], {}),
    'tints-midpoint': ([(0, (RED, 1), 0.25), (0.6, (RED, 0.2), 0.8), (1, (RED, 0.9))], {}),
    'paper': ([(0, (RED, 1)), (1, PAPER)], {}),
    'process': ([(0, (LEAF, 1)), (1, TAN)], {}),
    'process-midpoint': ([(0, CYAN, 0.7), (0.5, (LEAF, 0.8), 0.2), (1, TAN)], {}),
    'midpoint-limits': ([(0, (RED, .9), .13), (.5, (RED, .1), .87), (1, (RED, .8))], {}),
    'two-inks': ([(0, (RED, 1), 0.7), (1, (LEAF, 1))], {}),
    'two-inks-and-process': ([(0, (RED, 1)), (0.4, TAN), (1, (LEAF, 0.5))], {}),
    'lab': ([(0, (VIOLET, 1), 0.35), (1, (VIOLET, 0))], {}),
    'lab-process': ([(0, (VIOLET, 1)), (1, CYAN)], {}),
    'name-not-ascii': ([(0, (SUMMER, 1)), (1, TAN)], {}),
    'inside': ([(0.2, (LEAF, 1)), (0.8, CYAN)], {}),
    'hard-edge': ([(0, (LEAF, 1)), (0.5, (LEAF, 0.4)), (0.5, CYAN), (1, TAN)], {}),
    'fading': ([(0, (RED, 1), 0.3, 1), (1, (RED, 1), None, 0)], {}),
    'fading-process': ([(0, (LEAF, 1), 0.65, 1), (1, CYAN, None, 0.3)], {}),
    'radial': ([(0, (LEAF, 1), 0.3), (1, TAN)], dict(radial=True)),
    'reflected': ([(0, (LEAF, 1)), (1, TAN)], dict(spread='reflect')),
    'reflected-midpoint': ([(0, (LEAF, 1), .25), (.5, CYAN, .7), (1, TAN)], dict(spread='reflect')),
    'radial-reflected': ([(0, (LEAF, 1), .35), (1, CYAN)], dict(radial=True, spread='reflect')),
    'repeated': ([(0, (RED, 1)), (1, (RED, 0.2))], dict(spread='repeat')),
    'stroke': ([(0, (LEAF, 1), 0.3), (1, TAN)], dict(stroke=True)),
    'text': ([(0, (RED, 1)), (1, (RED, 0.2))], dict(text=True)),
    'registration': ([(0, ('All', 1)), (1, ('All', 0.2))], {}),
    'rgb-document': ([(0, (VIOLET, 1), 0.35), (1, (VIOLET, 0.1))], dict(mode='RGB')),
    'rgb-document-mixed': ([(0, (RED, 1)), (1, '#3366cc')], dict(mode='RGB', paired=True)),
    'rgb-document-mixed-reverse': ([(0, '#996633'), (1, (LEAF, .65))], dict(mode='RGB', paired=True, backdrop=.25)),
    'rgb-document-mixed-fading': ([(0, (RED, 1)), (1, '#3366cc', None, .4)], dict(mode='RGB', converted=True)),
    'rgb-document-radial': ([(0, (RED, 1)), (1, '#3366cc')], dict(mode='RGB', paired=True, radial=True)),
    'rgb-document-radial-ellipse': ([(0, '#996633'), (1, (LEAF, .65))],
                                    dict(mode='RGB', paired=True, radial=True, aspect=.25, backdrop=.25)),
    'rgb-document-radial-offset': ([(0, (RED, 1)), (1, '#3366cc')],
                                   dict(mode='RGB', paired=True, radial=True, focus=(30, 0))),
    'rgb-document-radial-offset-ellipse': ([(0, '#996633'), (1, (LEAF, .65))],
                                           dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                aspect=.25, backdrop=.25)),
    'rgb-document-radial-limits': ([], dict(boundaries=True, radial=True)),
    'rgb-document-boundaries': ([], dict(boundaries=True)),
    'rgb-document-pair-shared': ([], dict(pair_mode='RGB')),
    'rgb-document-pair-unrelated': ([], dict(pair_mode='CMYK')),
}


def position(i):
    return X0 + LENGTH * (i + 0.5) / SAMPLES


def svg(stops, options):
    length = LENGTH / 4 if 'spread' in options else LENGTH
    kind = 'radialGradient' if options.get('radial') else 'linearGradient'

    def placement(y):
        if not options.get('radial'):
            return f'x1="{X0}" x2="{X0 + length}" y1="0" y2="0"'
        place = f'cx="{X0}" cy="{y}" r="{length}"'
        if 'focus' in options:
            fx, fy = options['focus']
            place += f' fx="{X0 + fx}" fy="{y + fy}"'
        if 'aspect' in options:
            aspect = options['aspect']
            place += f' gradientTransform="translate(0 {y * (1 - aspect)}) scale(1 {aspect})"'
        return place

    spread = f' spreadMethod="{options["spread"]}"' if 'spread' in options else ''
    gradient = f'<{kind} id="g" gradientUnits="userSpaceOnUse" {placement(60)}{spread}>' + ''.join(stop(*s) for s in stops) + f'</{kind}>'
    swatches = squares = ''
    if swatch_control(stops, options):
        # Under the gradient, swatches of the tints it goes through.
        for i in range(SAMPLES):
            tint = round(ramp(stops, (i + 0.5) / SAMPLES).get(stops[0][1][0], 0), 4)
            ink = stops[0][1][0]
            swatches += (f'<linearGradient id="s{i}" inkscape:swatch="solid" proof:ink={quoteattr(ink)} proof:ink-alternate="{INKS[ink]}" '
                         f'proof:ink-tint="{tint}"><stop offset="0" style="stop-color:{shown(ink, tint)}"/></linearGradient>')
            squares += f'<rect x="{X0 + i * LENGTH / SAMPLES}" y="100" width="{LENGTH / SAMPLES}" height="20" fill="url(#s{i})"/>'
    if options.get('stroke'):
        art = f'<path d="M {X0} 60 h {LENGTH}" fill="none" stroke="url(#g)" stroke-width="40"/>'
    elif options.get('text'):
        art = f'<text x="{X0}" y="76" style="font-family:sans-serif;font-size:48px" fill="url(#g)">HMMMH</text>'
    else:
        art = f'<rect x="{X0}" y="40" width="{LENGTH}" height="40" fill="url(#g)"/>'
    if options.get('paired'):
        # A process-only reference from exactly the same RGB colour to white.
        # Keep it on the same page so the RIP uses identical colour management.
        rgb = ''.join(stop(s[0], s[1] if isinstance(s[1], str) else '#ffffff', *s[2:]) for s in stops)
        gradient += f'<{kind} id="rgb" gradientUnits="userSpaceOnUse" {placement(110)}>{rgb}</{kind}>'
        art = (f'<rect width="240" height="90" fill="#804020" opacity="{options.get("backdrop", 1)}"/>' + art +
               f'<rect x="{X0}" y="100" width="{LENGTH}" height="20" fill="url(#rgb)"/>')
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="240pt" height="140pt" viewBox="0 0 240 140" '
            f'proof:color-mode="{options.get("mode", "CMYK")}"><defs>{gradient}{swatches}</defs>{art}{squares}</svg>')


def one_ink(stops):
    return len({s[1][0] if len(s[1]) == 2 else 'paper' if s[1] == PAPER else s[1] for s in stops} - {'paper'}) == 1 and len(stops[0][1]) == 2


def swatch_control(stops, options):
    # Transparency over white and a pale tint can give different screen colours.
    return not options and one_ink(stops) and all(len(s) < 4 or s[3] == 1 for s in stops)


def boundaries():
    """One page of mixed RGB fills that must keep the ordinary fallback and warning."""
    cases = {
        'explicit': ('proof:overprint="fill" proof:overprint-mode="1"', ''),
        'stroke': ('stroke="#000000"', ''),
        'clip': ('clip-path="url(#clip)"', ''),
        'fade': ('fill-opacity=".5"', ''),
        'group': ('', 'opacity=".5"'),
        'isolate': ('', 'style="isolation:isolate"'),
    }
    defs = '<clipPath id="clip"><rect width="10" height="10"/></clipPath>'
    art = ''
    for i, (name, (attrs, group)) in enumerate(cases.items()):
        ink = stop(0, (RED, 1)).replace(RED, 'Edge ' + name)
        defs += f'<linearGradient id="g{i}">{ink}{stop(1, "#3366cc")}</linearGradient>'
        art += (f'<g transform="translate({i * 20},0)" {group}>'
                f'<rect width="14" height="14" fill="url(#g{i})" {attrs}/></g>')
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            f'width="125" height="20" proof:color-mode="RGB"><defs>{defs}</defs>{art}</svg>'), cases


def radial_limits():
    """These foci would need a clamp or an inner circle. Also reject a missing radius or axis."""
    cases = {
        'circle': 'fr=".1"',
        'rim': 'fx="1"',
        'outside': 'fx="1.1"',
        'near': 'fx=".9999"',
        'zero': 'r="0"',
        'flat': 'gradientTransform="scale(1 0)"',
    }
    defs = art = ''
    for i, (name, params) in enumerate(cases.items()):
        ink = stop(0, (RED, 1)).replace(RED, 'Edge ' + name)
        defs += f'<radialGradient id="g{i}" {params}>{ink}{stop(1, "#3366cc")}</radialGradient>'
        art += f'<rect x="{i * 20}" width="14" height="14" fill="url(#g{i})"/>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            f'width="125" height="20" proof:color-mode="RGB"><defs>{defs}</defs>{art}</svg>'), cases


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', help='a regular expression: the controls to run')
    parser.add_argument('--jobs', type=int, default=1, help='number of controls to run at once')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    selected = [name for name in CASES if not args.only or re.search(args.only, name)]
    if not selected:
        parser.error('no matching controls')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)

    def check(name):
        stops, options = CASES[name]
        home = out / name
        home.mkdir()
        env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(home / 'profile'),
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
        wrong = []

        def run(label, *command):
            r = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            (home / (label + '.log')).write_bytes(r.stdout + r.stderr)
            if r.returncode:
                raise AssertionError(label + ': ' + r.stderr.decode('utf-8', 'replace')[-500:])
            return r.stdout + r.stderr

        def expect(ok, what, *detail):
            if not ok:
                wrong.append(' '.join(map(str, (what, *detail))))

        def process_only(pdf, label):
            run(label, args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiffsep',
                '-r72', f"-sOutputFile={home / (label + '.tif')}", pdf)
            found = {p.stem for p in home.glob(label + '(*).tif')}
            expect(found == {f'{label}({plate})' for plate in PROCESS}, 'unexpected plates on fallback page', found)

        if mode := options.get('pair_mode'):
            # The second gradient uses the same CMYK-defined ink. Only a second
            # marked pair should allow all the CMYK alternates to be discounted.
            end = '#996633' if mode == 'RGB' else (RED, .65)
            original = home / 'same-ink.svg'
            original.write_text(
                '<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                'width="100" height="80" proof:color-mode="RGB"><defs>'
                f'<radialGradient id="a">{stop(0, (RED, 1))}{stop(1, "#3366cc")}</radialGradient>'
                f'<linearGradient id="b">{stop(0, (RED, .2))}{stop(1, end)}</linearGradient></defs>'
                '<rect width="100" height="40" fill="url(#a)"/>'
                '<rect width="100" height="40" y="40" fill="url(#b)"/></svg>', encoding='utf-8')
            pdf = home / 'same-ink.pdf'
            opened = home / 'opened.svg'
            log = run('print', args.inkscape, original, f'--export-filename={pdf}')
            expect(b'lost their plates' not in log, 'lost ink plate')
            run('open', args.inkscape, pdf, f'--export-filename={opened}')
            root = ElementTree.parse(opened).getroot()
            proof = '{urn:x-proof:document:1}'
            gradients = [g for g in root.iter() if g.tag.endswith('Gradient') and len(g) > 1]
            inks = [g for g in gradients if all(s.get(proof + 'ink') == RED for s in g)]
            expect(len(inks) == 2 and len(gradients) == (4 if mode == 'RGB' else 3),
                   'wrong number of ink and total gradients', len(inks), len(gradients))
            expect(root.get(proof + 'color-mode') == mode, 'expected', mode, 'got', root.get(proof + 'color-mode'))
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return

        if options.get('boundaries'):
            source, cases = radial_limits() if options.get('radial') else boundaries()
            original = home / 'boundaries.svg'
            original.write_text(source, encoding='utf-8')
            pdf = home / 'boundaries.pdf'
            log = run('print', args.inkscape, original, f'--export-filename={pdf}')
            warnings = [line for line in log.splitlines() if b'lost their plates' in line]
            for case in cases:
                expect(any(('Edge ' + case).encode() in line for line in warnings), 'missing fallback for', case)
            process_only(pdf, 'separate')
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return

        inks = [s[1][0] for s in stops if len(s[1]) == 2]
        spots = [ink for ink in dict.fromkeys(inks) if ink != 'All']
        spread = options.get('spread')
        # The centreline alone cannot distinguish a circle from an ellipse or an axial ramp.
        radial_pair = options.get('radial') and options.get('paired')
        rows = (-8, 0, 8) if radial_pair else (0,)
        samples = [(i, dy) for dy in rows for i in range(SAMPLES)]

        def place(i, dy):
            """Where along the stops that sample is, or None too near where they start again."""
            x, y = position(i) - X0, dy / options.get('aspect', 1)
            if 'focus' in options:
                # In gradient space the centre moves from F to (0, 0) as the radius
                # grows from zero to R. Solve |P - F + tF| = tR for its positive root.
                fx, fy = options['focus']
                x, y = x - fx, y - fy
                a = LENGTH ** 2 - fx ** 2 - fy ** 2
                b = x * fx + y * fy
                return (b + sqrt(b * b + a * (x * x + y * y))) / a
            distance = hypot(x, y)
            t = distance / (LENGTH / 4 if spread else LENGTH)
            if spread:
                turn, t = divmod(t, 1)
                if min(t, 1 - t) < 0.03:
                    return None
                return 1 - t if spread == 'reflect' and turn % 2 else t
            return t

        def plates(pdf, label, near=2):
            folder = home / (label + '-plates')
            folder.mkdir()
            # Ghostscript approximates a curved shading in device space. At 144 dpi even a
            # single exact Type 2 can miss by five levels. Render just the scanline band at
            # high resolution, keeping the same 40 positions and two-level tolerance.
            curved = any(len(s) > 2 and s[2] for s in stops)
            resolution = 320 if curved else 8 if radial_pair else 2
            crop = ['-g76800x8', '-dFIXEDMEDIA', '-c', '<</PageOffset [0 79.9875]>> setpagedevice', '-f'] if curved else []
            run(label + '-separate', args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiffsep',
                f'-r{resolution * 72}', f"-sOutputFile={folder / 'p.tif'}", *crop, pdf)
            for plate in (*PROCESS, *spots):
                path = next((p for p in (folder / f'p({plate}).tif', folder / f"p({quote(plate, safe=' ')}).tif") if p.exists()), None)
                if not path:
                    expect(False, label, 'has no plate', plate)
                    continue
                with Image.open(path) as im:
                    im = im.convert('L')
                    if options.get('text'):
                        darkest = 255 - im.getextrema()[0]
                        expect((darkest > 200) == (plate in spots), label, 'type on the plate', plate, darkest)
                        continue
                    def amounts(y):
                        return [255 - im.getpixel((round(position(i) * resolution), 4 if curved else (y + dy) * resolution))
                                for i, dy in samples]

                    found = amounts(60)
                    if options.get('paired'):
                        reference = amounts(110)
                        if plate in PROCESS:
                            far = max(abs(a - b) for a, b in zip(found, reference))
                            expect(far <= near, label, plate, 'unlike the process-only ramp by', far)
                            continue
                        expect(max(reference) == 0, label, 'spot ink on the process-only ramp', plate)
                worst = (0, None)
                for (i, dy), amount in zip(samples, found):
                    if (t := place(i, dy)) is None or any(abs(t - s[0]) < 0.02 for s in stops if name == 'hard-edge'):
                        continue
                    here = ramp(stops, t)
                    want = 255 * (here.get('All', 0) if 'All' in inks else here.get(plate, 0))
                    worst = max(worst, (abs(amount - want), (i, dy, amount, round(want))), key=lambda w: w[0])
                expect(worst[0] <= near, label, 'plate', plate, 'off by', round(worst[0], 1), worst[1])

        def looks(source, label, ghostscript=False):
            png = home / (label + '.png')
            if ghostscript:
                run(label, args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m',
                    '-r144', f'-sOutputFile={png}', source)
            else:
                run(label, args.inkscape, source, '--export-background=white', '--export-dpi=192', f'--export-filename={png}')
            with Image.open(png) as im:
                im = im.convert('RGB')
                scale = im.width / 240
                row = [im.getpixel((round(position(i) * scale), round((60 + dy) * scale))) for i, dy in samples]
                if swatch_control(stops, options):
                    under = [im.getpixel((round(position(i) * scale), round(110 * scale))) for i in range(SAMPLES)]
                    far = max(max(abs(a - b) for a, b in zip(p, q)) for p, q in zip(row, under))
                    expect(far <= 3, 'unlike the swatches of its tints by', far)
            return row

        def alike(row, first, label):
            if not options.get('text') and not spread:
                far = max(max(abs(a - b) for a, b in zip(p, q)) for p, q in zip(row, first))
                expect(far <= 4, label, 'looks different by', far)

        def kept(path):
            """The stops of the gradient as (ink, tint, midpoint) with their offsets."""
            # A separate opacity mask can come first in defs.
            proof = '{urn:x-proof:document:1}'
            vectors = (v.findall('{http://www.w3.org/2000/svg}stop') for v in ElementTree.parse(path).iter())
            tags = next((v for v in vectors if len(v) > 1 and any(proof + 'ink' in s.attrib for s in v)), [])
            best = [{k.replace(proof, 'proof:'): v for k, v in tag.attrib.items()} for tag in tags]
            return [(round(float(s.get('offset', 0)), 3), s.get('proof:ink'), round(float(s.get('proof:ink-tint', 1)), 3) if 'proof:ink' in s else None,
                     round(float(s.get('proof:gradient-midpoint', 0.5)), 3)) for s in best]

        original = home / 'original.svg'
        original.write_text(svg(stops, options), encoding='utf-8')
        first = looks(original, 'screen')
        pdf = home / 'first.pdf'
        said = run('print', args.inkscape, original, f'--export-filename={pdf}')
        lost = b'lost their plates' in said
        expect(lost == bool(options.get('converted')), 'said' if lost else 'did not say', 'that the inks lost their plates')
        if options.get('converted'):
            process_only(pdf, 'separate')
        else:
            plates(pdf, 'first')
        want = [(round(s[0], 3), s[1][0] if len(s[1]) == 2 else None, round(s[1][1], 3) if len(s[1]) == 2 else None,
                 round((s[2] if len(s) > 2 else None) or 0.5, 3)) for s in stops] if not options.get('converted') else None

        # The PDF opened again. A fading gradient's opacity comes back as a mask.
        if not options.get('converted'):
            opened = home / 'opened.svg'
            run('open', args.inkscape, pdf, f'--export-filename={opened}')
            if options.get('paired'):
                # The two PDF shadings open as two paints. Native records below
                # must still have the single editable gradient with mixed stops.
                mode = ElementTree.parse(opened).getroot().get('{urn:x-proof:document:1}color-mode')
                expect(mode == 'RGB', 'CMYK spot alternate changed the document mode to', mode)
                expect([s[1] for s in kept(opened) if s[1]] == spots * len(stops),
                       'missing separation ramp in the opened PDF', kept(opened))
            elif name not in ('hard-edge', 'inside', 'paper') and not spread:
                expect(kept(opened) == want, 'stops from the PDF', kept(opened), 'not', want)
            if name != 'text':
                row = looks(opened, 'opened')
                # The CMYK PDF carries a converted alternate for a Lab spot. Compare the
                # reopened ramp with its own reopened swatches above, and its plate below.
                if name != 'lab':
                    alike(row, first, 'the opened PDF')
            again = home / 'again.pdf'
            run('print-again', args.inkscape, opened, f'--export-filename={again}')
            plates(again, 'again')

        ai = home / 'saved.ai'
        if spread or 'All' in inks or options.get('text'):
            r = subprocess.run([str(args.inkscape), str(original), NATIVE, f'--export-filename={ai}'], env=env, capture_output=True,
                               timeout=120, stdin=subprocess.DEVNULL)
            reason = b'Registration in gradients' if 'All' in inks else b'repeating or reflected gradients'
            if options.get('text'):
                reason = b'gradients on type'
            expect(reason in r.stdout + r.stderr and not ai.exists(), 'expected refusal', reason.decode())
        else:
            saved = run('save', args.inkscape, original, NATIVE, f'--export-filename={ai}')
            expect((b'lost their plates' in saved) == bool(options.get('converted')), 'wrong .ai plate warning')
            if options.get('converted'):
                process_only(ai, 'native-page')
            back = home / 'reopened.svg'
            text = run('reopen', args.inkscape, ai, f'--export-filename={back}')
            expect(b'PDF page' not in text, 'the .ai opened as its PDF page')
            if want and name != 'inside':
                expect(kept(back) == want, 'stops from the .ai', kept(back), 'not', want)
            alike(looks(back, 'reopened'), first, 'the .ai')
            last = home / 'last.pdf'
            run('print-ai', args.inkscape, back, f'--export-filename={last}')
            if want:
                plates(ai, 'native-page')
                plates(last, 'last')
                if radial_pair:
                    # Compare each reader with itself. Ghostscript and the editor
                    # can use different profiles for the same CMYK ink alternate.
                    proof = looks(pdf, 'proof-first', ghostscript=True)
                    for page, label in ((again, 'again'), (ai, 'native-page'), (last, 'last')):
                        alike(looks(page, 'proof-' + label, ghostscript=True), proof, 'Ghostscript ' + label)
        if wrong:
            raise AssertionError(' | '.join(wrong))

    failed = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        jobs = {name: pool.submit(check, name) for name in selected}
        for name, job in jobs.items():
            try:
                job.result()
                print('PASS', name, flush=True)
            except Exception as error:
                failed += 1
                print('FAIL', name, type(error).__name__, str(error)[:1500], flush=True)
    print(f'{len(jobs) - failed}/{len(jobs)} pass')
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()

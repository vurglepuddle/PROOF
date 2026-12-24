"""Headless plate tests: small pages with the ink every plate must carry at given points.

The pages and expected values are adapted from the scenes of craft-plate-test in
https://github.com/storytold/craft-libs (fd92ef2184), redrawn as PROOF documents. Its scene numbers
are kept. Pages marked "ours" are additions. Used under its MIT licence:
Copyright (c) 2026 ArtCraft Team and the craft-libs contributors.
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
associated documentation files (the "Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the
following conditions: The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY
KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Not adapted, because PROOF cannot draw them: N1 (one object in several inks), S09 (knockout group),
S16 (DeviceGray), S17 (mesh with spot corners); M2 (mask transfer curve) and
S15 (placed PDF pages) need other means.
"""
import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import io
import os
from pathlib import Path
import statistics
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image

PROCESS = ('Cyan', 'Magenta', 'Yellow', 'Black')
INKS = {'Gold': '0 .2 .6 .2', 'Teal': '.8 0 .4 0', 'All': '1 1 1 1'}  # All is Registration
WAITING = {'S14': 'gradients in inks'}  # take a page out when it passes
TEAL_BOX = dict(Cyan=100, Magenta=6, Yellow=41, Black=3)


def cmyk(c, m, y, k):
    return f'device-cmyk({c / 100:g} {m / 100:g} {y / 100:g} {k / 100:g})'


def ink(name, tint=100):
    return f'url(#{name}{tint})'


def rect(x, y, w, h, fill, attrs=''):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="{fill}" {attrs}/>'


def text(x, y, size, value, fill, attrs=''):
    return f'<text x="{x}" y="{y}" fill="{fill}" style="font-family:Arial;font-size:{size}px" {attrs}>{value}</text>'


def picture(x, y, w, h, pixels):
    data = io.BytesIO()
    pixels.save(data, 'PNG')
    link = 'data:image/png;base64,' + base64.b64encode(data.getvalue()).decode()
    return f'<image x="{x}" y="{y}" width="{w}" height="{h}" preserveAspectRatio="none" xlink:href="{link}"/>'


def frame(x, y, w, h, paint, width):
    return rect(x, y, w, h, 'none', f'stroke="{paint}" stroke-width="{width}" proof:overprint="stroke"')


def feather(name, x, y, w, h, edge):
    """A mask fading from nothing at the left and right sides to full, `edge` inside them."""
    stops = [(0, 100), (edge / w, 0), (1 - edge / w, 0), (1, 100)]
    ramp = ''.join(f'<stop offset="{at:g}" stop-color="{cmyk(0, 0, 0, k)}"/>' for at, k in stops)
    return (f'<linearGradient id="{name}-ramp" gradientUnits="userSpaceOnUse" x1="{x}" y1="0" x2="{x + w}" y2="0">{ramp}'
            f'</linearGradient><mask id="{name}" maskUnits="userSpaceOnUse" x="{x}" y="{y}" width="{w}" height="{h}">'
            f'{rect(x, y, w, h, f"url(#{name}-ramp)")}</mask>')


def half_clear_picture():
    """290 by 120: magenta and black halves, 60% opaque in the middle and clear elsewhere."""
    image = Image.new('RGBA', (290, 120), (236, 0, 140, 0))
    image.paste((0, 0, 0, 0), (145, 0, 290, 120))
    image.paste((236, 0, 140, 153), (40, 30, 145, 90))
    image.paste((0, 0, 0, 153), (145, 30, 200, 90))
    return image


C, M, Y, K = cmyk(100, 0, 0, 0), cmyk(0, 100, 0, 0), cmyk(0, 0, 100, 0), cmyk(0, 0, 0, 100)
WHITE, BOX = cmyk(0, 0, 0, 0), cmyk(100, 6, 41, 3)
OVER, OVER_0 = 'proof:overprint="fill"', 'proof:overprint="fill" proof:overprint-mode="0"'
MULTIPLY = 'style="mix-blend-mode:multiply"'


def scenes():
    """(id, what it tests, definitions, drawing, points). A point is (x, y, inks, tolerance[, text box])."""
    press = (Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc').as_uri()
    tagged = '#000000 icc-color(Press, 0, 0, 0, 1)'
    yield ('P01', 'assigned press, black type and overprinted yellow',
           f'<color-profile name="Press" xlink:href="{press}"/>',
           rect(0, 0, 360, 216, cmyk(20, 60, 0, 0)) + rect(10, 10, 70, 80, tagged)
           + rect(100, 10, 70, 80, Y) + rect(200, 10, 90, 80, '#ffff00 icc-color(Press, 0, 0, 1, 0)', OVER)
           + text(15, 180, 64, 'HHH', tagged) + text(185, 180, 64, 'HHH', tagged, OVER),
           [(340, 50, dict(Cyan=20, Magenta=60), .5), (40, 50, dict(Black=100), .5),
            (130, 50, dict(Yellow=100), .5), (240, 50, dict(Cyan=20, Magenta=60, Yellow=100), .5),
            (60, 158, dict(Black=100), .5, (15, 135, 155, 179)),
            (210, 158, dict(Cyan=20, Magenta=60, Black=100), .5, (185, 135, 325, 179))])
    data = io.BytesIO()
    Image.new('CMYK', (12, 12), (0, 0, 0, 255)).save(data, 'TIFF')
    link = 'data:image/tiff;base64,' + base64.b64encode(data.getvalue()).decode()
    tile = '<pattern id="tile" patternUnits="userSpaceOnUse" width="20" height="20">'
    ramp = f'<linearGradient id="black"><stop stop-color="{K}"/><stop offset=".6" stop-color="{K}"/>'
    yield ('P02', 'press K100 as flat, gradient, stroke, type, picture and pattern',
           f'<color-profile name="Press" xlink:href="{press}"/>' + tile + rect(0, 0, 20, 20, K) + '</pattern>'
           + ramp + f'<stop offset="1" stop-color="{Y}"/></linearGradient>',
           rect(10, 10, 95, 80, K) + rect(120, 10, 95, 80, 'url(#black)')
           + rect(240, 20, 90, 60, 'none', f'stroke="{K}" stroke-width="12"')
           + text(14, 175, 56, 'HH', K)
           + f'<image x="120" y="110" width="80" height="80" xlink:href="{link}"/>'
           + rect(240, 110, 90, 80, 'url(#tile)'),
           [(x, y, dict(Black=100), .5) for x, y in [(50, 50), (130, 50), (240, 50), (160, 150), (270, 150)]]
           + [(30, 150, dict(Black=100), .5, (15, 135, 100, 175))])
    yield ('P03', 'press K100 behind a mask, isolated and at half opacity',
           f'<color-profile name="Press" xlink:href="{press}"/>'
           '<mask id="window" maskUnits="userSpaceOnUse" x="0" y="0" width="120" height="216">'
           + rect(0, 0, 120, 216, WHITE) + rect(65, 60, 35, 90, K) + '</mask>',
           rect(10, 20, 100, 170, tagged, 'mask="url(#window)"')
           + '<g style="isolation:isolate">' + rect(130, 20, 100, 170, tagged) + '</g>'
           + rect(250, 20, 100, 170, tagged, 'fill-opacity=".5"'),
           [(35, 100, dict(Black=100), .5), (80, 100, {}, .5),
            (180, 100, dict(Black=100), .5), (300, 100, dict(Black=50), .5)])
    yield ('D01', 'a spot alone', '', rect(36, 36, 180, 144, ink('Gold')),
           [(100, 108, dict(Gold=100), 2), (300, 108, {}, 2)])
    yield ('D04', 'a spot at 50% opacity over cyan', '',
           rect(36, 36, 180, 144, C) + rect(144, 36, 180, 144, ink('Gold'), 'opacity=".5"'),
           [(90, 108, dict(Cyan=100), 2), (180, 108, dict(Cyan=50, Gold=50), 6), (290, 108, dict(Gold=50), 6)])
    yield ('D06', 'overprinting strokes and fills, process and spot', '',
           rect(20, 20, 150, 100, C) + frame(40, 40, 110, 60, ink('Gold'), 10)
           + rect(190, 20, 150, 100, Y) + frame(210, 40, 110, 60, M, 10) + rect(20, 130, 320, 70, C)
           + rect(40, 140, 120, 50, M, OVER) + rect(200, 140, 120, 50, ink('Gold'), OVER),
           [(40, 70, dict(Gold=100, Cyan=100), 2), (95, 70, dict(Cyan=100), 2),
            (210, 70, dict(Magenta=100, Yellow=100), 2), (265, 70, dict(Yellow=100), 2),
            (100, 165, dict(Cyan=100, Magenta=100), 2), (260, 165, dict(Cyan=100, Gold=100), 2)])
    yield ('D08', 'a spot with faded edges, alone and in a group',
           feather('left', 36, 36, 120, 144, 10) + feather('right', 204, 36, 120, 144, 10),
           rect(36, 36, 120, 144, ink('Gold'), 'mask="url(#left)"')
           + '<g>' + rect(204, 36, 120, 144, ink('Gold'), 'mask="url(#right)"') + rect(300, 170, 40, 36, C) + '</g>',
           [(96, 108, dict(Gold=100), 2), (39, 108, dict(Gold=(3, 70)), 10), (264, 108, dict(Gold=100), 2),
            (207, 108, dict(Gold=(3, 70)), 10), (330, 195, dict(Cyan=100), 2)])
    yield ('D10', 'black overprinting text on a page with transparency', '',
           rect(20, 20, 320, 80, C) + rect(300, 160, 40, 40, M, 'opacity=".5"')
           + text(40, 80, 60, 'HHH', K, OVER) + text(40, 180, 60, 'HHH', K, OVER),
           [(110, 60, dict(Cyan=100, Black=100), 2, (40, 36, 134, 81)),
            (110, 160, dict(Black=100), 2, (40, 136, 134, 181))])
    yield ('F01', 'a picture that is clear in places leaves the fill below alone', '',
           rect(20, 20, 320, 176, BOX) + picture(60, 48, 290, 120, half_clear_picture()),
           [(40, 108, TEAL_BOX, .5), (80, 108, TEAL_BOX, .5), (180, 60, TEAL_BOX, .5), (300, 150, TEAL_BOX, .5),
            (345, 108, {}, .5)])
    yield ('F02', 'art hidden under opaque fills leaves no trace', '',
           '<g>' + rect(190, 30, 140, 156, cmyk(0, 30, 0, 0)) + text(200, 80, 40, 'HHH', K) + rect(200, 100, 120, 6, K)
           + rect(200, 115, 120, .5, K) + text(30, 80, 40, 'HHH', K) + rect(30, 100, 120, 6, K) + '</g>'
           + rect(20, 20, 150, 176, WHITE) + rect(180, 20, 160, 176, BOX) + rect(100, 160, 200, 20, K, 'opacity=".3"'),
           [(230, 103, TEAL_BOX, .5), (215, 70, TEAL_BOX, .5), (335, 25, TEAL_BOX, .5), (60, 103, {}, .5),
            (45, 70, {}, .5), (175, 108, {}, .5), (220, 170, dict(Cyan=70, Magenta=4.2, Yellow=28.7, Black=32.1), 2),
            (130, 170, dict(Black=30), 2)])
    yield ('M1', 'a mask that is white with a black hole',
           '<mask id="hole" maskUnits="userSpaceOnUse" x="0" y="0" width="360" height="216">'
           + rect(0, 0, 360, 216, WHITE) + rect(140, 70, 80, 76, K) + '</mask>',
           rect(20, 20, 320, 176, C) + rect(60, 40, 240, 136, M, 'mask="url(#hole)"'),
           [(80, 60, dict(Magenta=100), 2), (180, 108, dict(Cyan=100), 2), (30, 30, dict(Cyan=100), 2)])
    for number, over, below in (('S01', OVER, dict(Cyan=100, Black=100)), ('S02', '', dict(Black=100))):
        yield (number, 'black over cyan, overprint ' + ('on' if over else 'off'), '',
               rect(20, 20, 300, 176, C) + rect(40, 40, 100, 60, K, over) + text(40, 160, 60, 'HHH', K, over),
               [(90, 70, below, 2), (110, 140, below, 2, (40, 116, 134, 161)), (250, 70, dict(Cyan=100), 2),
                (340, 108, {}, 2)])
    yield ('S03', 'magenta over cyan and yellow, overprint modes 1 and 0', '',
           rect(20, 20, 150, 176, cmyk(50, 0, 50, 0)) + rect(40, 60, 110, 96, M, OVER)
           + rect(190, 20, 150, 176, cmyk(50, 0, 50, 0)) + rect(210, 60, 110, 96, M, OVER_0),
           [(95, 108, dict(Cyan=50, Magenta=100, Yellow=50), 2), (265, 108, dict(Magenta=100), 2),
            (30, 30, dict(Cyan=50, Yellow=50), 2)])
    for number, over, below in (('S04', OVER, dict(Cyan=100, Gold=50)), ('S05', '', dict(Gold=50))):
        yield (number, 'a 50% spot over cyan, overprint ' + ('on' if over else 'off'), '',
               rect(20, 20, 320, 176, C) + rect(100, 60, 160, 96, ink('Gold', 50), over),
               [(180, 108, below, 2), (40, 108, dict(Cyan=100), 2)])
    yield ('S06', 'black at 50% opacity over cyan', '',
           rect(20, 20, 200, 176, C) + rect(120, 60, 200, 96, K, 'opacity=".5"'),
           [(60, 108, dict(Cyan=100), 2), (170, 108, dict(Cyan=50, Black=50), 6), (280, 108, dict(Black=50), 6)])
    yield ('S07', 'a multiplied spot over another spot and over cyan', '',
           rect(20, 20, 150, 176, ink('Teal')) + rect(190, 20, 150, 176, C)
           + rect(60, 60, 240, 96, ink('Gold'), MULTIPLY),
           [(40, 108, dict(Teal=100), 2), (100, 108, dict(Teal=100, Gold=100), 6), (180, 108, dict(Gold=100), 6),
            (260, 108, dict(Cyan=100, Gold=100), 6), (330, 108, dict(Cyan=100), 2)])
    yield ('S08', 'the Color blend mode over a spot', '',
           rect(36, 36, 180, 144, ink('Gold')) + rect(216, 36, 124, 144, cmyk(50, 0, 0, 0))
           + rect(144, 72, 156, 72, M, 'style="mix-blend-mode:color"'),
           [(60, 108, dict(Gold=100), 2), (180, 108, {}, 6), (320, 160, dict(Cyan=50), 2)])
    for number, isolated, cyan in (('S10', 'style="isolation:isolate"', 0), ('S10 open (ours)', '', 100)):
        yield (number, 'multiply inside ' + ('an isolated' if isolated else 'a plain') + ' group', '',
               rect(20, 20, 320, 176, C) + f'<g {isolated}>' + rect(60, 50, 120, 116, Y)
               + rect(120, 50, 160, 116, M, MULTIPLY) + '</g>',
               [(90, 108, dict(Yellow=100), 2), (150, 108, dict(Yellow=100, Magenta=100), 6),
                (250, 108, dict(Magenta=100, Cyan=cyan), 6), (320, 108, dict(Cyan=100), 2)])
    shadow = 'opacity=".75" style="mix-blend-mode:multiply" mask="url(#{})"'
    yield ('S11', 'soft black shadows over a spot and over process colour',
           feather('one', 50, 66, 80, 80, 10) + feather('two', 230, 66, 80, 80, 10),
           rect(20, 36, 140, 144, ink('Gold')) + rect(30, 46, 120, 120, K, shadow.format('one'))
           + rect(190, 36, 70, 144, C) + rect(260, 36, 70, 144, cmyk(0, 0, 0, 50))
           + rect(210, 46, 120, 120, K, shadow.format('two')),
           [(30, 50, dict(Gold=100), 2), (90, 106, dict(Gold=100, Black=75), 10), (35, 52, dict(Gold=100), 10),
            (245, 106, dict(Cyan=100, Black=75), 10), (290, 106, dict(Black=88), 10), (205, 42, dict(Cyan=100), 2),
            (320, 172, dict(Black=50), 2)])
    yield ('S12', 'overprinting white, modes 1 and 0', '',
           rect(20, 20, 320, 176, C) + rect(60, 60, 100, 96, WHITE, OVER) + rect(200, 60, 100, 96, WHITE, OVER_0),
           [(110, 108, dict(Cyan=100), 2), (250, 108, {}, 2), (40, 108, dict(Cyan=100), 2)])

    every = {name: 100 for name in PROCESS + ('Gold',)}
    yield ('S13', 'registration marks print on every plate, spots included', '',
           rect(40, 40, 80, 80, ink('All')) + '<circle cx="240" cy="80" r="40" fill="none" stroke-width="6" '
           f'stroke="{ink("All")}"/>' + rect(160, 140, 60, 40, ink('Gold')),
           [(80, 80, every, 2), (240, 40, every, 2), (240, 80, {}, 2), (190, 160, dict(Gold=100), 2)])

    gold = 'proof:ink="Gold" proof:ink-alternate="device-cmyk(0 .2 .6 .2)"'
    first = f'<stop offset="0" stop-color="device-cmyk(0 .2 .6 .2)" {gold}/>'
    last = (f'<stop offset="1" stop-color="{WHITE}" {gold} proof:ink-tint="0"/>', f'<stop offset="1" stop-color="{C}"/>')
    ramps = ''.join(f'<linearGradient id="ramp{i}" gradientUnits="userSpaceOnUse" x1="{x}" y1="0" x2="{x + 150}" y2="0">'
                    f'{first}{end}</linearGradient>' for i, (x, end) in enumerate(zip((20, 190), last)))
    yield ('S14', 'gradients from a spot to paper and to cyan', ramps,
           rect(20, 120, 150, 76, 'url(#ramp0)') + rect(190, 120, 150, 76, 'url(#ramp1)'),
           [(57, 158, dict(Gold=75), 10), (95, 158, dict(Gold=50), 10), (132, 158, dict(Gold=25), 10),
            (227, 158, dict(Gold=75, Cyan=25), 10), (265, 158, dict(Gold=50, Cyan=50), 10)])


def document(defs, body):
    swatches = ''.join(
        f'<linearGradient id="{name}{tint}" inkscape:swatch="solid" proof:ink="{name}" proof:ink-tint="{tint / 100:g}" '
        f'proof:ink-alternate="device-cmyk({alternate})"><stop stop-color="device-cmyk('
        + ' '.join(f'{float(v) * tint / 100:g}' for v in alternate.split()) + ')"/></linearGradient>'
        for name, alternate in INKS.items() for tint in (50, 100) if f'#{name}{tint})' in body)
    source = ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
              'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1" '
              'width="360" height="216" viewBox="0 0 360 216" proof:color-mode="CMYK">'
              f'<defs>{swatches}{defs}</defs>{body}</svg>')
    ET.fromstring(source)
    return source


def amount(plates, point):
    """Percent of ink per plate: the median of 5 by 5 pixels, or of a text box's darkest pixels."""
    x, y, *_ = point
    if len(point) < 5:
        places = [(i, j) for i in range(x - 2, x + 3) for j in range(y - 2, y + 3)]
    else:
        left, top, right, bottom = point[4]
        black = plates['Black']
        places = [(i, j) for i in range(left, right) for j in range(top, bottom)]
        limit = (255 + min(map(black.getpixel, places))) / 2
        places = [p for p in places if black.getpixel(p) < limit] or [(x, y)]
    return {name: 100 * (1 - statistics.median(map(im.getpixel, places)) / 255) for name, im in plates.items()}


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'gs', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', nargs='*', help='scene numbers')
    parser.add_argument('--jobs', type=int, default=3)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)

    def job(number, defs, body, points, kind):
        folder = out / f'{number.split()[0]}{"-open" if "open" in number else ""}-{kind}'
        folder.mkdir()
        env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(folder / 'profile'),
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
        for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            env[key] = str(folder / key.lower())
            Path(env[key]).mkdir()

        def run(*cmd):
            result = subprocess.run(cmd, env=env, capture_output=True, timeout=90)
            log = (result.stdout + result.stderr).decode('utf-8', 'replace')
            (folder / 'log.txt').open('a', encoding='utf-8').write(log)
            if result.returncode:
                raise RuntimeError(' '.join(log.split())[-300:])
            return log

        svg, target = folder / 'page.svg', folder / ('page.' + kind)
        source = document(defs, body)
        if number in ('P01', 'P02', 'P03'):
            source = source.replace('proof:color-mode="CMYK"', 'proof:color-mode="CMYK" proof:color-profile="Press"')
        svg.write_text(source, encoding='utf-8')
        extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
        log = run(args.inkscape.resolve(), svg, f'--export-filename={target}', *extra)
        run(args.gs.resolve(), '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep', '-r96',
            f'-sOutputFile={folder / "p.tif"}', target)
        plates = {}
        for path in folder.glob('p(*).tif'):
            with Image.open(path) as im:
                plates[path.stem[2:-1]] = im.convert('L')
        spots = {name for name in INKS if name != 'All' and (f'#{name}' in body or f'"{name}"' in defs)}
        faults = []
        if set(plates) != spots | set(PROCESS):
            faults.append(f'plates {sorted(plates)}')
        for point in points:
            got, want, tolerance = amount(plates, point), point[2], point[3]
            for name, value in got.items():
                low, high = want[name] if isinstance(want.get(name), tuple) else (want.get(name, 0) - tolerance,
                                                                                 want.get(name, 0) + tolerance)
                if not low - .25 <= value <= high + .25:  # one step of an 8-bit plate is 0.4%
                    faults.append(f'at {point[0]},{point[1]} {name} is {value:.1f}, should be {want.get(name, 0)}')
        # Only what the export says about the drawing; a fault it names is not a silent one.
        said = [line.strip() for line in log.splitlines() if 'left off' in line or 'changed' in line]
        return faults, said

    chosen = [s for s in scenes() if not args.only or s[0].split()[0] in args.only]
    bad = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        waiting = [(number, title, kind, pool.submit(job, number, defs, body, points, kind))
                   for number, title, defs, body, points in chosen for kind in ('pdf', 'ai')]
        for number, title, kind, future in waiting:
            try:
                faults, said = future.result()
            except RuntimeError as error:
                faults, said = [f'refused: {error}'], []
            waits = WAITING.get(number)
            bad += bool(faults) != bool(waits)
            verdict = ('WAITS for ' + waits if faults else 'PASSES NOW, no longer waiting:') if waits else 'FAIL' if faults else 'PASS'
            print(verdict, number, kind, '-', title, flush=True)
            for line in faults:
                print('      ', line)
            for line in said:
                print('       export says:', line[:220])
    print(f'{len(waiting) - bad}/{len(waiting)} pages as expected.')
    raise SystemExit(bool(bad))


if __name__ == '__main__':
    main()

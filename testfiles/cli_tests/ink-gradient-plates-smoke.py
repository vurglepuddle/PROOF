# SPDX-License-Identifier: GPL-2.0-or-later
"""Sample synthetic CMYK gradients and compare the supported marks with PDF separations.

Every paint on the first sheet must be sampled. Its inks are worked out by hand
from the SVG geometry, then compared with Ghostscript's plates of the exported
PDF. Every gradient on the second sheet must be left unknown, and nothing else.
"""
import argparse
from bisect import bisect_right
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image
from pypdf import PdfReader


INKS = ('Cyan', 'Magenta', 'Yellow', 'Black')
ROUNDING = .51  # Half a level for an 8-bit plate, and float noise.
PDF_SCALE = 3  # Compare at each original pixel centre, including near a radial focus.
MIDPOINT_ROW = 'stops, caps and midpoints'


def svg(width, height, defs, body):
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            'xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK" '
            f'width="{width}" height="{height}" viewBox="0 0 {width} {height}"><defs>{defs}</defs>{body}</svg>')


RAMP = """<linearGradient id="ramp">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 .8 0 .4)"/>
  </linearGradient>"""


def ramp(t):
    return 1 - t, .8 * t, 0, .4 * t


# The half-pixel shift puts the centre of pixel (x, y) at the point (x, y) inside the group.
CHART_SIZE = (480, 240)
CHART = svg(*CHART_SIZE, RAMP + """
  <linearGradient id="diagonal" xlink:href="#ramp" x1="0" y1="0" x2="1" y2="1"/>
  <linearGradient id="turned" xlink:href="#ramp" gradientUnits="userSpaceOnUse"
    x1="0" y1="0" x2="80" y2="0" gradientTransform="matrix(1 1 -1 1 0 0)"/>
  <radialGradient id="focus" xlink:href="#ramp" cx=".5" cy=".5" r=".5" fx=".2" fy=".5" fr="0"/>
  <linearGradient id="stops" gradientUnits="userSpaceOnUse" x1="40" y1="0" x2="360" y2="0">
    <stop offset=".25" stop-color="device-cmyk(1 0 0 0)" proof:gradient-midpoint=".25"/>
    <stop offset=".5" stop-color="device-cmyk(0 1 0 0)" proof:gradient-midpoint=".75"/>
    <stop offset=".75" stop-color="device-cmyk(0 0 .6 .2)"/>
  </linearGradient>""", """
  <g transform="translate(.5 .5)">
    <rect x="8" y="8" width="160" height="80" fill="url(#diagonal)"/>
    <rect x="184" y="8" width="40" height="80" fill="url(#diagonal)"/>
    <rect width="80" height="80" transform="matrix(1 0 .5 1 240 8)" fill="url(#turned)"/>
    <rect x="376" y="4" width="96" height="88" fill="device-cmyk(0 0 .4 0)"/>
    <g opacity=".5">
      <rect x="384" y="8" width="80" height="80" fill="device-cmyk(0 0 0 1)"/>
      <rect x="384" y="8" width="80" height="64" fill="url(#diagonal)"/>
    </g>
    <path d="M24 112H152V176H24Z" fill="none" stroke="url(#diagonal)" stroke-width="16" stroke-dasharray="40 24"/>
    <rect x="176" y="104" width="160" height="80" fill="url(#focus)"/>
    <rect x="8" y="200" width="384" height="32" fill="url(#stops)"/>
  </g>""")

PAPER = (0, 0, 0, 0)
CASES = {
    # The diagonal is the mean of the distances across and down the box, as fractions of it.
    'wide box': {(48, 28): ramp(.25), (128, 28): ramp(.5), (88, 48): ramp(.5),
                 (48, 68): ramp(.5), (128, 68): ramp(.75)},
    'tall box, same gradient': {(194, 28): ramp(.25), (214, 28): ramp(.5),
                                (194, 68): ramp(.5), (214, 68): ramp(.75)},
    # In the skewed square's own coordinates t = (x + y) / 160.
    'user units, two transforms': {(255, 18): ramp(20 / 160), (256, 18): ramp(21 / 160), (270, 28): ramp(.25),
                                   (310, 28): ramp(.5), (290, 68): ramp(.5), (330, 68): ramp(.75)},
    # Half of the group over .4 yellow. The gradient hides the group's black.
    'half-opaque group': {(404, 24): (.375, .1, .2, .05), (444, 24): (.25, .2, .2, .1),
                          (404, 56): (.25, .2, .2, .1), (444, 56): (.125, .3, .2, .15),
                          (424, 80): (0, 0, .2, .5), (380, 48): (0, 0, .4, 0)},
    # The box leaves out the pen, which therefore reaches past both ends of the diagonal.
    'dashed stroke': {(28, 107): ramp(0), (40, 112): ramp(1 / 16), (104, 112): ramp(5 / 16),
                      (152, 128): ramp(.625), (156, 128): ramp(41 / 64), (136, 176): ramp(15 / 16),
                      (72, 176): ramp(11 / 16), (24, 152): ramp(5 / 16),
                      (76, 112): PAPER, (152, 164): PAPER, (24, 124): PAPER, (88, 144): PAPER},
    # From the focus at (208, 144) the rim is 128 right, 32 left and, by a 3-4-5 triangle, 32 up and down.
    'off-centre radial': {(240, 144): ramp(.25), (255, 144): ramp(47 / 128), (256, 144): ramp(48 / 128),
                          (272, 144): ramp(.5), (304, 144): ramp(.75), (192, 144): ramp(.5),
                          (208, 136): ramp(.25), (208, 128): ramp(.5), (208, 168): ramp(.75), (328, 108): ramp(1)},
    # A midpoint of .75 is a power curve: one half at .75, so one quarter at .75 squared.
    # A midpoint of .25 is the same curve from the other end.
    MIDPOINT_ROW: {(20, 216): (1, 0, 0, 0), (60, 216): (1, 0, 0, 0), (110, 216): (1, 0, 0, 0),
                                  (140, 216): (.5, .5, 0, 0), (155, 216): (.25, .75, 0, 0), (200, 216): (0, 1, 0, 0),
                                  (245, 216): (0, .75, .15, .05), (260, 216): (0, .5, .3, .1),
                                  (300, 216): (0, 0, .6, .2), (380, 216): (0, 0, .6, .2)},
    'paper': {(172, 48): PAPER, (440, 216): PAPER},
}

EXCLUDED = {
    'reflect through href': 'fill="url(#reflect)"',
    'stop opacity': 'fill="url(#fade)"',
    'RGB stops': 'fill="url(#rgb)"',
    'overprint': 'fill="url(#ramp)" proof:overprint="fill"',
    'focal radius': 'fill="url(#ring)"',
    'perceptual': 'fill="url(#oklab)"',
}
REFUSED_SIZE = (370, 80)
REFUSED = svg(*REFUSED_SIZE, RAMP + """
  <linearGradient id="mirror" xlink:href="#ramp" spreadMethod="reflect"/>
  <linearGradient id="reflect" xlink:href="#mirror" x2=".25"/>
  <linearGradient id="fade">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 .8 0 .4)" stop-opacity=".5"/>
  </linearGradient>
  <linearGradient id="rgb"><stop offset="0" stop-color="#ff0000"/><stop offset="1" stop-color="#0000ff"/></linearGradient>
  <radialGradient id="ring" xlink:href="#ramp" fr=".1"/>
  <linearGradient id="oklab" proof:gradient-method="oklab">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 .8 0 .4)"/>
  </linearGradient>""",
              ''.join(f'<rect x="{60*i + 10}" y="10" width="40" height="30" {paint}/>'
                      for i, paint in enumerate(EXCLUDED.values()))
              + '<rect y="48" width="370" height="20" fill="device-cmyk(.2 .6 0 0)"/>')


def read_planes(folder, size):
    path = folder / 'plates.xml'
    if not path.is_file():
        raise SystemExit(f'FAIL no {path}. See the logs in {folder.parent}')
    root = ET.parse(path).getroot()
    files = {plate.get('name'): plate.get('file') for plate in root.findall('plate')}
    assert tuple(files) == INKS, files

    def plane(name):
        with Image.open(folder / name) as image:
            assert image.size == size, (name, image.size)
            return image.convert('L')

    return [plane(name) for name in files.values()], plane(root.find('unknown').get('file')), root.get('status')


def amounts(planes, point):
    return [255 - plane.getpixel(point) for plane in planes]


def check_midpoints(pdf):
    """Evaluate the PDF's stitching and power functions independently of Ghostscript."""
    def shadings(form):
        resources = form['/Resources']
        for ref in resources.get('/Pattern', {}).values():
            yield ref.get_object()['/Shading']
        for ref in resources.get('/XObject', {}).values():
            child = ref.get_object()
            if child.get('/Subtype') == '/Form':
                yield from shadings(child)

    reader = PdfReader(pdf, strict=True)
    shading, = (s for s in shadings(reader.pages[0]) if s['/Coords'] == [40, 0, 360, 0])
    assert shading['/ShadingType'] == 2 and shading['/ColorSpace'] == '/DeviceCMYK'
    assert shading['/Domain'] == [0, 1] and all(x.value for x in shading['/Extend'])
    stitch = shading['/Function']
    assert stitch['/FunctionType'] == 3 and stitch['/Domain'] == [0, 1]
    bounds = [0., *map(float, stitch['/Bounds']), 1.]
    assert bounds == [0, .25, .5, .75, 1]
    for (x, _), expected in CASES[MIDPOINT_ROW].items():
        t = min(1., max(0., (x - 40) / 320))
        i = bisect_right(bounds[1:-1], t)
        u = (t - bounds[i]) / (bounds[i + 1] - bounds[i])
        start, end = stitch['/Encode'][2*i:2*i+2]
        power = stitch['/Functions'][i].get_object()
        assert power['/FunctionType'] == 2 and power['/Domain'] == [0, 1]
        blend = (start + u * (end - start)) ** float(power['/N'])
        actual = [a + blend * (b - a) for a, b in zip(power['/C0'], power['/C1'])]
        assert len(actual) == 4 and max(abs(a - b) for a, b in zip(actual, expected)) < 1e-6, (x, actual, expected)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(name, *cmd):
        result = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
        (out / (name + '.log')).write_bytes(result.stdout + result.stderr)
        return result.returncode

    failed = []

    def check(label, problems, note=''):
        print('FAIL' if problems else 'PASS', label, note, flush=True)
        for problem in problems:
            print('    ', problem, flush=True)
        if problems:
            failed.append(label)

    # Partial plates are still read below, to name the paints that were not sampled.
    source, pdf, folder = out / 'chart.svg', out / 'chart.pdf', out / 'chart-plates'
    source.write_text(CHART, encoding='utf-8')
    code = run('chart', args.inkscape, source,
               f'--actions=export-dpi:96;export-ink-plates:{folder};export-filename:{pdf};export-do')
    planes, unknown, status = read_planes(folder, CHART_SIZE)
    got = (code, status, unknown.getbbox())
    check('chart sampled in full', [] if got == (0, 'complete', None) else [f'exit, status, unknown area: {got}'])

    check_midpoints(pdf)
    if run('chart-pdf', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep', f'-r{96*PDF_SCALE}',
           f'-sOutputFile={out / "chart.tif"}', pdf):
        raise SystemExit(f'FAIL Ghostscript. See {out / "chart-pdf.log"}')
    separations = []
    for ink in INKS:
        with Image.open(out / f'chart({ink}).tif') as image:
            assert image.size == tuple(n * PDF_SCALE for n in CHART_SIZE), (ink, image.size)
            separations.append(image.convert('L'))

    for label, probes in CASES.items():
        problems, furthest = [], 0
        for point, inks in probes.items():
            centre = tuple(n * PDF_SCALE + PDF_SCALE // 2 for n in point)
            sampled, printed = amounts(planes, point), amounts(separations, centre)
            gap = max(abs(a - b) for a, b in zip(sampled, printed))
            furthest = max(furthest, gap)
            hidden = unknown.getpixel(point) != 0
            # On the two curved intervals tiffsep differs from the PDF power
            # function by up to 4.25 levels at 1x, 3x and 5x. Check that
            # function above as well as the sampler's half-step limit here.
            pdf_levels = 5 if label == MIDPOINT_ROW and point[0] in (155, 245) else 1
            if hidden or gap > pdf_levels or any(abs(a - 255 * v) > ROUNDING for a, v in zip(sampled, inks)):
                problems.append(f'{point} expected {[round(255 * v, 1) for v in inks]}, '
                                f'sampled {"unknown" if hidden else sampled}, PDF {printed}')
        check(label, problems, f'({len(probes)} points, at most {furthest} levels from the PDF)')

    source, folder = out / 'refused.svg', out / 'refused-plates'
    source.write_text(REFUSED, encoding='utf-8')
    code = run('refused', args.inkscape, source, f'--actions=export-dpi:96;export-ink-plates:{folder}')
    planes, unknown, status = read_planes(folder, REFUSED_SIZE)
    check('refused sheet is partial', [] if (code, status) == (1, 'partial') else [f'exit {code}, status {status}'])

    rest = unknown.copy()
    for i, label in enumerate(EXCLUDED):
        x = 60 * i + 10
        problems = []
        if unknown.crop((x + 2, 12, x + 38, 38)).getextrema() != (255, 255):
            problems.append('part of it was sampled')
        for name, point, expected in (('flat neighbour', (x + 20, 58), [51, 153, 0, 0]),
                                      ('paper', (x + 50, 25), [0, 0, 0, 0])):
            if amounts(planes, point) != expected:
                problems.append(f'{name} {point} expected {expected}, sampled {amounts(planes, point)}')
        check('unknown: ' + label, problems)
        rest.paste(0, (x - 2, 8, x + 42, 42))
    check('paper and flat paint are known', [f'unknown area {rest.getbbox()}'] if rest.getbbox() else [])

    if failed:
        raise SystemExit(f'FAIL {len(failed)}: ' + ', '.join(failed))
    print('PASS CMYK gradient plates')


if __name__ == '__main__':
    main()

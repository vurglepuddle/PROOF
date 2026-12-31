# SPDX-License-Identifier: GPL-2.0-or-later
"""Sample synthetic CMYK gradients and compare the supported marks with PDF separations.

Derive expected ink levels from the chart geometry and check the sampled
plates and Ghostscript's separations from the PDF. Only pixels crossing
a jump and the unsupported gradients on the refusal sheet are unknown.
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

# First paint Orchid, then Aqua. Their appearance order on the page is
# deliberately the reverse of the scene's plate order. Tints interpolate
# before the opacity mask reveals any of the 20% black underneath.
SPOT_INKS = INKS + ('Aqua', 'Orchid')
ORCHID = 'proof:ink="Orchid" proof:ink-alternate="device-cmyk(0 1 0 0)"'
AQUA = 'proof:ink="Aqua" proof:ink-alternate="device-cmyk(1 0 0 0)" proof:ink-tint=".8"'
LEFT = f'<stop offset="0" stop-color="device-cmyk(0 1 0 0)" {ORCHID}/>'
RIGHT = f'<stop offset="1" stop-color="device-cmyk(.8 0 0 0)" {AQUA}/>'
START = '<stop offset="0" stop-color="device-cmyk(0 0 0 0)"/>'
END = '<stop offset="1" stop-color="device-cmyk(0 0 0 0)"/>'
MIX = 'stop-color="device-cmyk(.2 0 .6 .4)"'
SPOT_DEFS = f"""
  <linearGradient id="single">{LEFT}<stop offset="1" stop-color="device-cmyk(0 0 0 0)"
      {ORCHID} proof:ink-tint="0"/></linearGradient>
  <linearGradient id="pair">{LEFT}{RIGHT}</linearGradient>
  <linearGradient id="mixed"><stop offset="0" stop-color="device-cmyk(.8 0 0 0)" {AQUA}/>
    <stop offset="1" {MIX}/></linearGradient>
  <linearGradient id="paper"><stop offset="0" stop-color="device-cmyk(0 .4 0 0)"
      {ORCHID} proof:ink-tint=".4"/>{END}</linearGradient>
  <linearGradient id="from-paper">{START}{RIGHT}</linearGradient>
  <linearGradient id="fading"><stop offset="0" stop-color="device-cmyk(0 1 0 0)"
      {ORCHID} stop-opacity=".2"/>{RIGHT}</linearGradient>
  <linearGradient id="fade"><stop offset="0" {MIX}/>
    <stop offset="1" stop-color="device-cmyk(0 0 0 0)" stop-opacity=".2"/></linearGradient>
  <linearGradient id="process-alpha">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 .8 0 .4)" stop-opacity=".5"/>
  </linearGradient>
  <radialGradient id="radial" xlink:href="#pair"/>
  <linearGradient id="cut">
    <stop offset=".5" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset=".5" stop-color="device-cmyk(0 .8 0 .4)"/>
  </linearGradient>
  <radialGradient id="ring-cut" xlink:href="#cut"/>
  <linearGradient id="slant-cut" xlink:href="#cut" x2="1" y2="1"/>
  <radialGradient id="rings" fx=".25" fy=".5">
    <stop offset=".375" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset=".375" stop-color="device-cmyk(0 0 1 0)"/>
    <stop offset=".375" stop-color="device-cmyk(0 .8 0 .4)"/>
    <stop offset=".75" stop-color="device-cmyk(0 .8 0 .4)"/>
    <stop offset=".75" stop-color="device-cmyk(1 0 0 0)"/>
  </radialGradient>
  <linearGradient id="reverse-cut" x1="1" x2="0">
    {START}
    <stop offset=".5" {MIX}/>
    <stop offset=".5" stop-color="device-cmyk(0 1 0 0)" {ORCHID} stop-opacity=".5"/>
    {RIGHT}
  </linearGradient>
  <linearGradient id="capped">
    <stop offset=".25" {MIX}/>
    <stop offset=".50" stop-color="device-cmyk(0 1 0 0)" {ORCHID}/>
    <stop offset=".75" stop-color="device-cmyk(.8 0 0 0)" {AQUA}/>
  </linearGradient>"""


def pair(t, alpha=1):
    return 0, 0, 0, .2 * (1 - alpha), .8 * t * alpha, (1 - t) * alpha


def capped(t):
    p, a = max(0, min(1, 2 - 4*t)), max(0, min(1, 4*t - 2))
    return .2*p, 0, .6*p, .4*p, .8*a, 1 - p - a


def cut(t):
    return (1, 0, 0, 0, 0, 0) if t < .5 else (0, .8, 0, .4, 0, 0)


def rings(t):
    # From the focus at x=96 to the rim is 80 left and 240 right.
    radius = (t - .25) / .75 if t > .25 else (.25 - t) / .25
    return cut(1 if .375 < radius < .75 else 0)


def reverse_cut(t):
    u = 1 - t
    if u < .5:
        return .4*u, 0, 1.2*u, .8*u, 0, 0
    return pair(2*u - 1, u)


def process_alpha(t):
    alpha = 1 - .5 * t
    return (1 - t)*alpha, .8*t*alpha, 0, .4*t*alpha + .2*(1 - alpha), 0, 0


def fading_process(t):
    alpha = 1 - .8 * t
    p = (1 - t) * alpha
    return .2*p, 0, .6*p, .4*p + .2*(1 - alpha), 0, 0


SPOT_ROWS = (
    ('single', '', lambda t: (0, 0, 0, 0, 0, 1 - t)),
    ('pair', '', pair),
    ('mixed', '', lambda t: (.2*t, 0, .6*t, .4*t, .8*(1 - t), 0)),
    ('paper', '', lambda t: (0, 0, 0, 0, 0, .4*(1 - t))),
    ('from-paper', '', lambda t: (0, 0, 0, 0, .8*t, 0)),
    ('fading', '', lambda t: pair(t, .2 + .8*t)),
    ('fade', '', fading_process),
    ('radial', '', lambda t: pair(abs(2*t - 1))),
    ('fading', 'fill-opacity=".5"', lambda t: pair(t, .5*(.2 + .8*t))),
    ('capped', '', capped),
    ('process-alpha', '', process_alpha),
)

CUT_ROWS = (
    ('cut', cut, {176}),
    ('ring-cut', lambda t: cut(abs(2*t - 1)), {96, 256}),
    ('reverse-cut', reverse_cut, {176}),
    ('rings', rings, {36, 66, 186, 276}),
    # The sides of the pixel project to (1 + 320/24)/2 pixels along this row.
    ('slant-cut', cut, set(range(169, 184))),
)


def spot_chart(rows):
    size = 352, 32 * len(rows)
    drawing = svg(*size, SPOT_DEFS,
                  f'<rect width="352" height="{size[1]}" fill="device-cmyk(0 0 0 .2)"/>'
                  + ''.join(f'<rect x="16.5" y="{32*i+4}.5" width="320" height="24" fill="url(#{gid})" {attr}/>'
                            for i, (gid, attr, _) in enumerate(rows)))
    return drawing, size


SPOT_CASES = {f'{gid} {attr}'.strip(): {(x, 32*i + 16): fn((x-16)/320)
                                         for x in (48, 96, 136, 176, 216, 255, 256, 304)}
              for i, (gid, attr, fn) in enumerate(SPOT_ROWS)}
CUT_CASES = {gid: {(x, 32*i + 16): fn((x-16)/320)
                   for x in sorted({48, 96, 136, 176, 216, 255, 256, 304}
                                   | {e + step for e in edge for step in (-1, 1)}) if x not in edge}
             for i, (gid, fn, edge) in enumerate(CUT_ROWS)}


EXCLUDED = {
    'reflect through href': 'fill="url(#reflect)"',
    'hard start': 'fill="url(#hard-start)"',
    'hard end': 'fill="url(#hard-end)"',
    'process name': 'fill="url(#reserved)"',
    'negative tint': 'fill="url(#negative)"',
    'conflicting definitions': 'fill="url(#conflict)"',
    'omitted process channel': 'fill="url(#tiny)"',
    'mixed with RGB': 'fill="url(#rgb-pair)"',
    'spot overprint': 'fill="url(#pair)" proof:overprint="fill"',
    'RGB stops': 'fill="url(#rgb)"',
    'overprint': 'fill="url(#ramp)" proof:overprint="fill"',
    'focal radius': 'fill="url(#ring)"',
    'perceptual': 'fill="url(#oklab)"',
}
REFUSED_SIZE = (60 * len(EXCLUDED) + 10, 80)
REFUSED = svg(*REFUSED_SIZE, RAMP + f"""
  <linearGradient id="mirror" xlink:href="#ramp" spreadMethod="reflect"/>
  <linearGradient id="reflect" xlink:href="#mirror" x2=".25"/>
  <linearGradient id="hard-start">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="0" stop-color="device-cmyk(0 .8 0 .4)"/>
    {END}
  </linearGradient>
  <linearGradient id="hard-end">
    {START}
    <stop offset="1" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 .8 0 .4)"/>
  </linearGradient>
  <linearGradient id="reserved"><stop offset="0" stop-color="device-cmyk(1 0 0 0)"
      proof:ink="Cyan" proof:ink-alternate="device-cmyk(1 0 0 0)"/>{RIGHT}</linearGradient>
  <linearGradient id="negative"><stop offset="0" stop-color="device-cmyk(0 0 0 0)"
      {ORCHID} proof:ink-tint="-.2"/>{RIGHT}</linearGradient>
  <linearGradient id="conflict">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)" proof:ink="Amber" proof:ink-alternate="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 1 0 0)" proof:ink="Amber" proof:ink-alternate="device-cmyk(0 1 0 0)"/>
  </linearGradient>
  <linearGradient id="tiny">{LEFT}<stop offset="1" stop-color="device-cmyk(0 0 .0000005 0)"/></linearGradient>
  <linearGradient id="rgb-pair">{LEFT}<stop offset="1" stop-color="#0044ff"/></linearGradient>
  <linearGradient id="pair">{LEFT}{RIGHT}</linearGradient>
  <linearGradient id="rgb"><stop offset="0" stop-color="#ff0000"/><stop offset="1" stop-color="#0000ff"/></linearGradient>
  <radialGradient id="ring" xlink:href="#ramp" fr=".1"/>
  <linearGradient id="oklab" proof:gradient-method="oklab">
    <stop offset="0" stop-color="device-cmyk(1 0 0 0)"/>
    <stop offset="1" stop-color="device-cmyk(0 .8 0 .4)"/>
  </linearGradient>""",
              ''.join(f'<rect x="{60*i + 10}" y="10" width="40" height="30" {paint}/>'
                      for i, paint in enumerate(EXCLUDED.values()))
              + f'<rect y="48" width="{REFUSED_SIZE[0]}" height="20" fill="device-cmyk(.2 .6 0 0)"/>')


def read_planes(folder, size, names=INKS):
    path = folder / 'plates.xml'
    if not path.is_file():
        raise SystemExit(f'FAIL no {path}. See the logs in {folder.parent}')
    root = ET.parse(path).getroot()
    files = {plate.get('name'): plate.get('file') for plate in root.findall('plate')}
    assert tuple(files) == names and len(root.findall('plate')) == len(names), files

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

    def compare(tag, drawing, size, names, cases):
        # Partial plates are still read below, to name the paints that were not sampled.
        source, pdf, folder = out / f'{tag}.svg', out / f'{tag}.pdf', out / f'{tag}-plates'
        source.write_text(drawing, encoding='utf-8')
        code = run(tag, args.inkscape, source,
                   f'--actions=export-dpi:96;export-ink-plates:{folder};export-filename:{pdf};export-do')
        planes, unknown, status = read_planes(folder, size, names)
        got = (code, status, unknown.getbbox())
        if tag == 'cuts':
            check('hard edges give partial plates', [] if (code, status) == (1, 'partial') else [str(got)])
            for i, (gid, _, edge) in enumerate(CUT_ROWS):
                y = 32*i + 16
                hidden = {x for x in range(size[0]) if unknown.getpixel((x, y))}
                check(gid + ' boundary', [] if hidden == edge else [f'unexpected pixels {hidden ^ edge}'])
        else:
            check(f'{tag} sampled in full', [] if got == (0, 'complete', None) else [f'exit, status, unknown area: {got}'])

        if tag == 'chart':
            check_midpoints(pdf)
        if run(tag + '-pdf', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep', f'-r{96*PDF_SCALE}',
               f'-sOutputFile={out / (tag + ".tif")}', pdf):
            raise SystemExit(f'FAIL Ghostscript. See {out / (tag + "-pdf.log")}')
        separations = []
        for ink in names:
            with Image.open(out / f'{tag}({ink}).tif') as image:
                assert image.size == tuple(n * PDF_SCALE for n in size), (ink, image.size)
                separations.append(image.convert('L'))

        for label, probes in cases.items():
            problems, furthest = [], 0
            for point, inks in probes.items():
                centre = tuple(n * PDF_SCALE + PDF_SCALE // 2 for n in point)
                sampled, printed = amounts(planes, point), amounts(separations, centre)
                gap = max(abs(a - b) for a, b in zip(sampled, printed))
                furthest = max(furthest, gap)
                hidden = unknown.getpixel(point) != 0
                assert len(sampled) == len(printed) == len(inks), (label, point)
                # On the two curved intervals tiffsep differs from the PDF power
                # function by up to 4.25 levels at 1x, 3x and 5x. Check that
                # function above as well as the sampler's half-step limit here.
                pdf_levels = 5 if label == MIDPOINT_ROW and point[0] in (155, 245) else 1
                if hidden or gap > pdf_levels or any(abs(a - 255 * v) > ROUNDING for a, v in zip(sampled, inks)):
                    problems.append(f'{point} expected {[round(255 * v, 1) for v in inks]}, '
                                    f'sampled {"unknown" if hidden else sampled}, PDF {printed}')
            check(label, problems, f'({len(probes)} points, largest gap from the PDF {furthest}/255)')

    compare('chart', CHART, CHART_SIZE, INKS, CASES)
    compare('spots', *spot_chart(SPOT_ROWS), SPOT_INKS, SPOT_CASES)
    compare('cuts', *spot_chart([(gid, '', fn) for gid, fn, _ in CUT_ROWS]), SPOT_INKS, CUT_CASES)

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
    print('PASS spot gradient plates and changing opacity')
    print('PASS interior jumps and their pixel boundaries')


if __name__ == '__main__':
    main()

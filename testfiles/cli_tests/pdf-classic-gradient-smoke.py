"""Decode Classic DeviceCMYK ramps in the actual PDF. Synthetic, headless.

Check the full pad ramp, both one-sided ends and unchanged repeat/reflect
seams. This compares samples, with no claim about intermediate errors.
"""
import argparse
from bisect import bisect_right
from ctypes import c_float
from decimal import Decimal as D, localcontext
from io import BytesIO
import math
import os
from pathlib import Path
import re
import subprocess
from xml.etree import ElementTree

from pypdf import PdfReader
from pypdf.generic import ContentStream


SVG = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
  xmlns:xlink="http://www.w3.org/1999/xlink" width="200pt" height="310pt" viewBox="0 0 200 310"
  proof:color-mode="CMYK">
  <defs>
    <linearGradient id="pad" gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="20" y2="20">
      <stop offset="0" style="stop-color:device-cmyk(0 0 0 1)"/>
      <stop offset="0" style="stop-color:device-cmyk(1 0 0 0)" proof:gradient-midpoint=".35"/>
      <stop offset=".5" style="stop-color:device-cmyk(0 1 0 0)"/>
      <stop offset=".5" style="stop-color:device-cmyk(0 0 1 0)" proof:gradient-midpoint=".87"/>
      <stop offset="1" style="stop-color:device-cmyk(0 0 0 1)"/>
      <stop offset="1" style="stop-color:device-cmyk(0 0 0 0)"/>
    </linearGradient>
    <linearGradient id="repeat" xlink:href="#pad" spreadMethod="repeat"
      gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="50" y2="50"/>
    <linearGradient id="reflect" xlink:href="#pad" spreadMethod="reflect"
      gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="80" y2="80"/>
    <linearGradient id="left" gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="110" y2="110">
      <stop offset="0" style="stop-color:device-cmyk(0 0 0 1)"/>
      <stop offset="0" style="stop-color:device-cmyk(1 0 0 0)"/>
      <stop offset="1" style="stop-color:device-cmyk(0 1 0 0)"/>
    </linearGradient>
    <linearGradient id="right" gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="140" y2="140">
      <stop offset="0" style="stop-color:device-cmyk(1 0 0 0)"/>
      <stop offset="1" style="stop-color:device-cmyk(0 1 0 0)"/>
      <stop offset="1" style="stop-color:device-cmyk(0 0 0 1)"/>
    </linearGradient>
    <linearGradient id="close" gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="170" y2="170">
      <stop offset="0" style="stop-color:device-cmyk(0 0 0 1)"/>
      <stop offset="0" style="stop-color:device-cmyk(1 0 0 0)"/>
      <stop offset=".000000000001" style="stop-color:device-cmyk(0 1 0 0)"/>
      <stop offset="1" style="stop-color:device-cmyk(0 0 1 0)"/>
    </linearGradient>
    <linearGradient id="tie" xlink:href="#left" gradientUnits="userSpaceOnUse"
      x1="70" x2="130" y1="200.0234375" y2="200.0390625"/>
    <linearGradient id="alpha" gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="230" y2="230">
      <stop offset="0" style="stop-color:device-cmyk(0 0 0 1)"/>
      <stop offset="0" style="stop-color:device-cmyk(1 0 0 0);stop-opacity:.5"/>
      <stop offset="1" style="stop-color:device-cmyk(0 1 0 0)"/>
    </linearGradient>
    <linearGradient id="narrow" gradientUnits="userSpaceOnUse" x1="70" x2="130" y1="260" y2="260">
      <stop offset="0" style="stop-color:device-cmyk(0 0 0 1)"/>
      <stop offset="0" style="stop-color:device-cmyk(1 0 0 0)" proof:gradient-midpoint=".35"/>
      <stop offset=".00000006" style="stop-color:device-cmyk(0 1 0 0)"/>
      <stop offset="1" style="stop-color:device-cmyk(0 0 1 0)"/>
    </linearGradient>
    <linearGradient id="short" xlink:href="#right" gradientUnits="userSpaceOnUse"
      gradientTransform="translate(-9900 0)" x1="9999.999999" x2="10000" y1="290" y2="290"/>
  </defs>
  <rect x="20" y="10" width="160" height="20" fill="url(#pad)"/>
  <rect x="20" y="40" width="160" height="20" fill="url(#repeat)"/>
  <rect x="20" y="70" width="160" height="20" fill="url(#reflect)"/>
  <rect x="20" y="100" width="160" height="20" fill="url(#left)"/>
  <rect x="20" y="130" width="160" height="20" fill="url(#right)"/>
  <rect x="20" y="160" width="160" height="20" fill="url(#close)"/>
  <rect x="20" y="190" width="160" height="20" fill="url(#tie)"/>
  <rect x="20" y="220" width="160" height="20" fill="url(#alpha)"/>
  <rect x="20" y="250" width="160" height="20" fill="url(#narrow)"/>
  <rect x="20" y="280" width="160" height="20" fill="url(#short)"/>
</svg>"""
EDGE, HALF = D('.00001'), D('.5')


def shadings(reader, contents, resources):
    for args, op in ContentStream(contents, reader).operations:
        if op == b'scn' and '/Pattern' in resources and args[-1] in resources['/Pattern']:
            yield resources['/Pattern'][args[-1]]['/Shading']
        elif op == b'Do':
            obj = resources['/XObject'][args[0]]
            if obj['/Subtype'] == '/Form':
                yield from shadings(reader, obj, obj.get('/Resources', resources).get_object())


def numbers(obj):
    """Keep the actual decimal tokens. pypdf resolves references but rounds real numbers."""
    ref = obj.indirect_reference
    reader, n = ref.pdf, ref.idnum
    if n in reader.xref_objStm:
        stream, index = reader.xref_objStm[n]
        container = reader.get_object(stream)
        data, first = container.get_data(), container['/First']
        header = list(map(int, data[:first].split()))
        assert header[2 * index] == n
        offsets = header[1::2] + [len(data) - first]
        raw = data[first + offsets[index]:first + offsets[index + 1]]
    else:
        offset = reader.xref[ref.generation][n]
        raw = reader.stream.getvalue()[offset:].split(b'endobj', 1)[0]
    result = {}
    for key, values in re.findall(rb'/(Domain|Coords|Bounds|Encode|C0|C1|N)\s+(\[[^]]*\]|\S+)', raw):
        tokens = values.strip(b'[]').split()
        assert all(re.fullmatch(rb'[+-]?(?:\d+\.?\d*|\.\d+)', t) for t in tokens), tokens
        result[key.decode()] = [D(t.decode()) for t in tokens]
    return result


def exponential(fn, expected_n):
    vals = numbers(fn)
    assert fn['/FunctionType'] == 2 and '/Range' not in fn and vals['Domain'] == [0, 1], fn
    n, = vals['N']
    assert n == round(expected_n, 6), (n, expected_n)
    a, b = vals['C0'], vals['C1']
    assert len(a) == len(b) == 4 and all(0 <= v <= 1 for v in a + b), vals

    def sample(x):
        weight = x ** n
        return tuple(c + weight * (d - c) for c, d in zip(a, b))

    return sample


def stitch(fn, spread, powers):
    vals = numbers(fn)
    assert fn['/FunctionType'] == 3 and '/Range' not in fn, fn
    low, high = vals['Domain']
    bounds, encode = vals['Bounds'], vals['Encode']
    children = [f.get_object() for f in fn['/Functions']]
    assert len(children) == len(bounds) + 1, vals
    if spread in ('pad', 'period'):
        if spread == 'pad':
            assert (low, high) == (-1, 2) and bounds == [0, HALF, 1], vals
        else:
            assert (low, high) == (0, 1) and bounds == [EDGE, HALF, 1 - EDGE], vals
        assert encode == [0, 1, 1, 0, 0, 1, 0, 1], vals
        pieces = [exponential(f, n) for f, n in zip(children, [D(1), *powers, D(1)])]
    else:
        assert (low, high) == (-1, 2) and bounds == [0, 1], vals
        assert encode == ([0, 1] * 3 if spread == 'repeat' else [1, 0, 0, 1, 1, 0]), vals
        pieces = [stitch(f, 'period', powers) for f in children]
    knots = [low, *bounds, high]

    def sample(s):
        i = bisect_right(bounds, s)  # At an interior bound PDF uses the later piece.
        u = (s - knots[i]) / (knots[i + 1] - knots[i])
        a, b = encode[2 * i:2 * i + 2]
        return pieces[i](a + u * (b - a))

    return sample


def reference(t, powers, edge):
    if t < edge:
        return 0, 0, 0, 1
    if t < HALF:
        cyan = ((HALF - t) / (HALF - edge)) ** powers[0]
        return cyan, 1 - cyan, 0, 0
    if t < 1 - edge:
        black = ((t - HALF) / (HALF - edge)) ** powers[1]
        return 0, 0, 1 - black, black
    return 0, 0, 0, 0


def geometry(shading, y, lo, hi):
    assert shading['/ShadingType'] == 2 and shading['/ColorSpace'] == '/DeviceCMYK', shading
    assert [flag.value for flag in shading['/Extend']] == [True, True]
    vals = numbers(shading)
    assert vals['Domain'] == [lo, hi] and vals['Coords'] == [70 + 60 * lo, y, 70 + 60 * hi, y], vals


def check(shading, spread, y):
    lo, hi = -1, 2
    geometry(shading, y, lo, hi)
    powers = [HALF.ln() / m.ln() for m in (D('.65'), D('.87'))]
    sample = stitch(shading['/Function'], spread, powers)
    # Both midpoints, the hard edges, additional interior samples and
    # the adjacent binary64 numbers on both sides of every boundary.
    edge = D(0) if spread == 'pad' else EDGE
    probes = [D(0), EDGE / 2, EDGE, edge + (HALF - edge) * D('.35'), D('.3'), HALF,
              D('.7'), HALF + (HALF - edge) * D('.87'), 1 - EDGE, 1 - EDGE / 2, D(1)]
    points = set()
    for i in range(lo, hi):
        for t in probes:
            s = i + (1 - t if spread == 'reflect' and i % 2 else t)
            points.add(s)
            points.update(D.from_float(math.nextafter(float(s), d)) for d in (-math.inf, math.inf))
    worst = D(0)
    for s in sorted(points):
        x = min(D(hi), max(D(lo), s))  # Both ends extend.
        period = 0 if spread == 'pad' else min(hi - 1, math.floor(x))
        t = x - period
        if spread == 'reflect' and period % 2:
            t = 1 - t
        actual, expected = sample(x), reference(t, powers, edge)
        error = max(abs(a - b) for a, b in zip(actual, expected))
        # With N >= 1, rounding N to six places moves u**N by at most 0.5e-6 / e.
        assert error <= D('2e-7'), (spread, s, actual, expected)
        worst = max(worst, error)
    print(f'PASS {spread}: domain [{lo}, {hi}], {len(points)} samples, largest CMYK difference {worst:.3g}')


def one_end(shading, end, y):
    geometry(shading, y, end - 1, end + 1)
    fn = shading['/Function']
    data = numbers(fn)
    assert fn['/FunctionType'] == 3 and data['Domain'] == [end - 1, end + 1], data
    assert data['Bounds'] == [end] and data['Encode'] == [0, 1, 0, 1], data
    pieces = [exponential(f.get_object(), D(1)) for f in fn['/Functions']]
    assert len(pieces) == 2
    for u in (D(0), HALF, D(1)):
        assert pieces[end](u) == (0, 0, 0, 1)
        assert pieces[1 - end](u) == (1 - u, u, 0, 0)
    print(f'PASS pad with hard stop only at {end}')


def unchanged(close, tie, alpha):
    # Stretching [0,1] onto half the line would collapse the first two
    # distinct knots into .5 when reopened as float SVG stop offsets.
    geometry(close, 170, 0, 1)
    data = numbers(close['/Function'])
    assert data['Domain'] == [0, 1], data
    a, b = map(float, data['Bounds'])
    assert b == c_float(1e-12).value and a == b / 3, data
    # At a six-place tie an extended axis could move an oblique line.
    # A half-opaque stop must keep the colour registered to its mask.
    assert numbers(tie)['Coords'] == [70, D('200.023438'), 130, D('200.039062')]
    geometry(alpha, 230, 0, 1)
    for shading in (tie, alpha):
        data = numbers(shading['/Function'])
        assert data['Domain'] == [0, 1] and data['Bounds'] == [EDGE], data
    print('PASS distinct knots close to zero, coordinate rounding and stop opacity')


def precision_limits(narrow, short):
    # The two floats remain distinct after extension, but the first interval
    # would grow from 6e-8 to almost twice its width on reopening.
    geometry(narrow, 260, 0, 1)
    fn = narrow['/Function']
    data = numbers(fn)
    assert data['Domain'] == [0, 1] and data['Encode'] == [0, 1, 1, 0, 0, 1], data
    a, b = map(float, data['Bounds'])
    assert b == c_float(6e-8).value and a == b / 3, data
    sample = exponential(fn['/Functions'][1].get_object(), HALF.ln() / D('.65').ln())
    cyan, magenta, yellow, black = sample(D('.65'))  # Reversed at the .35 midpoint.
    assert abs(cyan - HALF) < D('2e-7') and cyan + magenta == 1 and yellow == black == 0

    # Extending x2 to 10000.000001 survives the PDF's six places, but
    # the default ten significant digits on SVG import would drop the 1.
    vals = numbers(short)
    assert vals['Domain'] == [0, 1] and vals['Coords'] == [D('9999.999999'), 290, 10000, 290], vals
    data = numbers(short['/Function'])
    assert data['Domain'] == [0, 1] and data['Bounds'] == [1 - EDGE], data
    print('PASS close but distinct stops and a short translated axis')


def reopened(path):
    # The imported SVG normalizes the longer line back to [0,1]. Check where
    # each stop lands in the original axis, including the editor's float offsets.
    gradients = ElementTree.parse(path).findall('.//{*}linearGradient')

    def row(y):
        gradient, = [g for g in gradients if float(g.get('y1', 0)) == y and len(g)]
        return gradient

    ramp = row(20)
    start, end = float(ramp.get('x1')), float(ramp.get('x2'))
    stops = ramp.findall('{*}stop')
    positions = [start + (end - start) * c_float(float(s.get('offset', 0))).value for s in stops]
    assert len(stops) == 8 and all(abs(a - b) < .00001 for a, b in
                                   zip(positions, [10, 70, 70, 100, 100, 130, 130, 190])), positions

    def channels(stop):
        css = stop.get('style', '')
        match = re.search(r'(?:device-cmyk|icc-color)\(([^)]*)\)', css)
        assert match, css
        return tuple(float(v) for v in match[1].replace(',', ' ').split()[-4:])

    k, c, m, y, paper = (0, 0, 0, 1), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 0)
    colors = [channels(stop) for stop in stops]
    assert colors == [k, k, c, m, y, k, paper, paper], colors
    for i, expected in ((2, .35), (4, .87)):
        midpoint = float(stops[i].attrib['{urn:x-proof:document:1}gradient-midpoint'])
        assert abs(midpoint - expected) < 1e-6, (i, midpoint)
    print('PASS reopened pad positions, inks and midpoints')

    def knot(y, index):
        g = row(y)
        a, b = float(g.get('x1')), float(g.get('x2'))
        t = c_float(float(g.findall('{*}stop')[index].get('offset', 0))).value
        return a + (b - a) * t

    assert abs(knot(260, 3) - (70 + 60 * 6e-8)) < 1e-10, knot(260, 3)
    assert abs(knot(290, 1) - 10000) < 1e-10, knot(290, 1)
    print('PASS reopened narrow interval and short axis')


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--reopen', action='store_true', help='also read the PDF back into SVG')
    args = parser.parse_args()
    if not (args.data_dir / 'inkscape' / 'ui' / 'units.xml').is_file():
        parser.error('--data-dir must be the installed share directory')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    svg, pdf = out / 'classic.svg', out / 'classic.pdf'
    svg.write_text(SVG, encoding='utf-8')
    for name in ('profile', 'config', 'cache', 'data'):
        (out / name).mkdir()
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               XDG_CONFIG_HOME=str(out / 'config'), XDG_CACHE_HOME=str(out / 'cache'), XDG_DATA_HOME=str(out / 'data'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    def export(label, source, target):
        result = subprocess.run([str(args.inkscape), str(source), f'--export-filename={target}'], env=env,
                                stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        (out / f'{label}.log').write_bytes(result.stdout + result.stderr)
        result.check_returncode()

    export('print', svg, pdf)
    reader = PdfReader(BytesIO(pdf.read_bytes()), strict=True)
    page, = reader.pages
    rows = shadings(reader, page['/Contents'], page['/Resources'])
    pad, repeat, reflect, left, right, close, tie, alpha, narrow, short = rows
    with localcontext() as ctx:
        ctx.prec = 50
        check(pad, 'pad', 20)
        check(repeat, 'repeat', 50)
        check(reflect, 'reflect', 80)
        one_end(left, 0, 110)
        one_end(right, 1, 140)
        unchanged(close, tie, alpha)
        precision_limits(narrow, short)
    if args.reopen:
        opened = out / 'opened.svg'
        export('reopen', pdf, opened)
        reopened(opened)


if __name__ == '__main__':
    main()

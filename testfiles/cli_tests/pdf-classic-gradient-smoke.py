"""Decode one Classic DeviceCMYK ramp in the actual PDF. Synthetic, headless.

The two end slivers are today's compromise for hard stops with pad. Measure
them explicitly. This compares samples, with no claim about intermediate errors.
"""
import argparse
from bisect import bisect_right
from decimal import Decimal as D, localcontext
from io import BytesIO
import math
import os
from pathlib import Path
import re
import subprocess

from pypdf import PdfReader
from pypdf.generic import ContentStream


SVG = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
  xmlns:xlink="http://www.w3.org/1999/xlink" width="200pt" height="100pt" viewBox="0 0 200 100"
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
  </defs>
  <rect x="20" y="10" width="160" height="20" fill="url(#pad)"/>
  <rect x="20" y="40" width="160" height="20" fill="url(#repeat)"/>
  <rect x="20" y="70" width="160" height="20" fill="url(#reflect)"/>
</svg>"""
EDGE, HALF = D('.00001'), D('.5')
WIDTH = HALF - EDGE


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
    if spread == 'pad':
        assert (low, high) == (0, 1) and bounds == [EDGE, HALF, 1 - EDGE], vals
        assert encode == [0, 1, 1, 0, 0, 1, 0, 1], vals
        pieces = [exponential(f, n) for f, n in zip(children, [D(1), *powers, D(1)])]
    else:
        assert (low, high) == (-1, 2) and bounds == [0, 1], vals
        assert encode == ([0, 1] * 3 if spread == 'repeat' else [1, 0, 0, 1, 1, 0]), vals
        pieces = [stitch(f, 'pad', powers) for f in children]
    knots = [low, *bounds, high]

    def sample(s):
        i = bisect_right(bounds, s)  # At an interior bound PDF uses the later piece.
        u = (s - knots[i]) / (knots[i + 1] - knots[i])
        a, b = encode[2 * i:2 * i + 2]
        return pieces[i](a + u * (b - a))

    return sample


def reference(t, powers):
    if t < EDGE:
        return 0, 0, 0, 1
    if t < HALF:
        cyan = ((HALF - t) / WIDTH) ** powers[0]
        return cyan, 1 - cyan, 0, 0
    if t < 1 - EDGE:
        black = ((t - HALF) / WIDTH) ** powers[1]
        return 0, 0, 1 - black, black
    return 0, 0, 0, 0


def check(shading, spread, y):
    assert shading['/ShadingType'] == 2 and shading['/ColorSpace'] == '/DeviceCMYK', shading
    assert [flag.value for flag in shading['/Extend']] == [True, True]
    vals = numbers(shading)
    lo, hi = (0, 1) if spread == 'pad' else (-1, 2)
    assert vals['Domain'] == [lo, hi] and vals['Coords'] == [70 + 60 * lo, y, 70 + 60 * hi, y], vals
    powers = [HALF.ln() / m.ln() for m in (D('.65'), D('.87'))]
    sample = stitch(shading['/Function'], spread, powers)
    # Both midpoints, the hard edges, additional interior samples and
    # the adjacent binary64 numbers on both sides of every boundary.
    probes = [D(0), EDGE, EDGE + WIDTH * D('.35'), D('.3'), HALF,
              D('.7'), HALF + WIDTH * D('.87'), 1 - EDGE, D(1)]
    points = set()
    for i in range(lo, hi):
        for t in probes:
            s = i + (1 - t if spread == 'reflect' and i % 2 else t)
            points.add(s)
            points.update(D.from_float(math.nextafter(float(s), d)) for d in (-math.inf, math.inf))
    worst = D(0)
    for s in sorted(points):
        x = min(D(hi), max(D(lo), s))  # Both ends extend.
        period = min(hi - 1, math.floor(x))
        t = x - period
        if spread == 'reflect' and period % 2:
            t = 1 - t
        actual, expected = sample(x), reference(t, powers)
        error = max(abs(a - b) for a, b in zip(actual, expected))
        # With N >= 1, rounding N to six places moves u**N by at most 0.5e-6 / e.
        assert error <= D('2e-7'), (spread, s, actual, expected)
        worst = max(worst, error)
    print(f'PASS {spread}: domain [{lo}, {hi}], {len(points)} samples, largest CMYK difference {worst:.3g}')


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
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
    result = subprocess.run([str(args.inkscape), str(svg), f'--export-filename={pdf}'], env=env,
                            stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
    (out / 'print.log').write_bytes(result.stdout + result.stderr)
    result.check_returncode()
    reader = PdfReader(BytesIO(pdf.read_bytes()), strict=True)
    page, = reader.pages
    pad, repeat, reflect = shadings(reader, page['/Contents'], page['/Resources'])
    with localcontext() as ctx:
        ctx.prec = 50
        check(pad, 'pad', 20)
        check(repeat, 'repeat', 50)
        check(reflect, 'reflect', 80)
    print(f'Hard stops at the ends use constant intervals {EDGE} wide ({60 * EDGE} pt on this ramp).')


if __name__ == '__main__':
    main()

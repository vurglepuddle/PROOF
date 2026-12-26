# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the curved decoration itself as well as agreement across the four renderers."""
import argparse
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

W, H, SCALE = 320, 100, 4
CURVE = 'M20 76 C100 8 220 8 300 76'
LETTERS = 'H' * 15
PATHS = {
    'p': CURVE,
    'reverse': 'M300 76 C220 8 100 8 20 76',
    'ring': CURVE + ' Z',
    'turn': 'M20 76 C310 8 10 8 300 76',
    # The same cubic subdivided at its midpoint.
    'pieces': 'M20 76 C60 42 110 25 160 25 C210 25 260 42 300 76',
    'pieces-reverse': 'M300 76 C260 42 210 25 160 25 C110 25 60 42 20 76',
    'flat-middle': 'M10 76 C50 42 100 25 150 25 H170 C220 25 270 42 310 76',
    'circle': 'M20 76 A221 221 0 0 1 300 76',
    'ellipse': 'M20 76 A175 127.5 0 0 1 300 76',
    'ellipse-reverse': 'M300 76 A175 127.5 0 0 0 20 76',
    'corner': 'M20 76 L160 25 L300 76',
    'cusp': 'M20 76 C60 42 110 25 160 25 C110 25 260 42 300 76',
    'separate': 'M20 76 C60 42 110 25 150 25 M170 25 C220 25 270 42 310 76',
}


def run_text(content=LETTERS, path='p', line='underline', start='50%', attrs='', extra=''):
    decoration = f'style="text-decoration:{line} #f00"' if line else ''
    anchor = 'middle' if start == '50%' else 'start'
    return (f'<text text-anchor="{anchor}" {decoration} {attrs}>'
            f'<textPath xlink:href="#{path}" startOffset="{start}" {extra}>{content}</textPath></text>')


# Expected sides of the baseline in screen coordinates. A zero denotes an
# unsupported case or fully hidden run. A rendered chord must fail the test.
CASES = {
    'ordinary': ('<text x="25" y="70" style="text-decoration:underline #f00">HHHHHHHH</text>', 1),
    'underline': (run_text(), 1),
    'selection': (run_text('HHHH<tspan style="text-decoration:underline #f00">HHHHHHH</tspan>HHHH', line=''), 1),
    'spaces': (run_text('HHHHH HHHHH HHHHH'), 1),
    'strike': (run_text(line='line-through'), -1),
    'reverse': (run_text(path='reverse'), -1),
    'offset': (run_text('HHHHHH', start='80'), 1),
    'cropped': (run_text(start='0', extra='proof:path-start="0" proof:path-end="104"'), 1),
    'hidden': (run_text(start='0', extra='proof:path-start="0" proof:path-end="4"'), 0),
    'raised': (run_text(attrs='baseline-shift="2px"'), 0),
    'rotated': (run_text(attrs='rotate="20"'), 0),
    'closed': (run_text(path='ring'), 0),
    'reversal': (run_text(path='turn'), 0),
    'dashed': (run_text(line='underline dashed'), 0),
    'pieces': (run_text(path='pieces'), 1),
    'pieces-reverse': (run_text(path='pieces-reverse'), -1),
    'flat-middle': (run_text(path='flat-middle'), 1),
    'circle': (run_text(path='circle'), 1),
    'ellipse': (run_text(path='ellipse'), 1),
    'ellipse-reverse': (run_text(path='ellipse-reverse'), -1),
    'ellipse-cropped': (run_text(path='ellipse', start='0', extra='proof:path-start="0" proof:path-end="104"'), 1),
    'ellipse-hidden': (run_text(path='ellipse', start='0', extra='proof:path-start="0" proof:path-end="4"'), 0),
    'corner': (run_text(path='corner'), 0),
    'cusp': (run_text(path='cusp'), 0),
    'separate': (run_text(path='separate'), 0),
    'auto': (run_text(path='ellipse', extra='proof:path-spacing="auto"'), 0),
}


def sheet(names):
    rows = ''.join(f'<g id="row-{name}" transform="translate(0 {i * H})">{CASES[name][0]}</g>'
                   for i, name in enumerate(names))
    paths = ''.join(f'<path id="{name}" d="{d}"/>' for name, d in PATHS.items())
    return (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'xmlns:proof="urn:x-proof:document:1" width="{W}" height="{len(names) * H}">'
            f'<defs>{paths}</defs>'
            '<rect width="100%" height="100%" fill="white"/>'
            f'<g font-family="Arial" font-size="24" fill="#111">{rows}</g></svg>')


def baseline(x, name):
    if name == 'circle':
        return 247 - np.sqrt(221 ** 2 - (x - 160) ** 2)
    if name.startswith('ellipse'):
        return 152.5 - 127.5 * np.sqrt(1 - ((x - 160) / 175) ** 2)
    # The cubic is monotone in x. Recover the parameter independently of
    # the editor. A 20px line at its apex shifts the halves apart by 10.
    if name == 'flat-middle':
        x = np.clip(160, x - 10, x + 10)
    lo, hi = np.zeros_like(x), np.ones_like(x)
    for _ in range(22):
        t = (lo + hi) / 2
        before = 20 + 240 * t + 120 * t ** 2 - 80 * t ** 3 < x
        lo, hi = np.where(before, t, lo), np.where(before, hi, t)
    return 76 - 204 * t + 204 * t ** 2


def check(row, name):
    rgb = np.asarray(row.convert('RGB'), dtype=np.int16)
    y, x = np.nonzero(rgb[:, :, 0] - rgb[:, :, 1] > 100)
    black = (rgb[:, :, 0] < 120).sum()
    assert (black > 0) == (not name.endswith('hidden')), f'{black} text pixels'
    side = CASES[name][1]
    if not side:
        assert not len(x), f'{len(x)} unexpected decoration pixels'
        return None
    assert len(x) > 200, f'{len(x)} decoration pixels'
    assert len(np.unique(x)) >= .98 * (x.max() - x.min() + 1), 'gaps in the line'
    x, y = (x + .5) / SCALE, (y + .5) / SCALE
    if name == 'ordinary':
        assert y.min() > 70 and y.max() < 78
    else:
        distance = side * (y - baseline(x, name))
        assert distance.min() > .4 and distance.max() < 13, (distance.min(), distance.max())
        assert y.max() - y.min() > 3, 'expected a curve'
        if name == 'selection':
            assert 78 < x.min() < 125 and 195 < x.max() < 242, (x.min(), x.max())
        elif name == 'offset':
            assert 75 < x.min() < 120 and 165 < x.max() < 230, (x.min(), x.max())
        elif name.endswith('cropped'):
            assert x.min() < 30 and 80 < x.max() < 128, (x.min(), x.max())
        else:
            assert x.min() < 65 and x.max() > 255, (x.min(), x.max())
    return np.array([x.min(), x.max(), y.min(), y.max()])


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'pdftoppm', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=list(CASES), nargs='+')
    args = parser.parse_args()
    names = args.only or list(CASES)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        env[key] = str(out / key.lower())
        Path(env[key]).mkdir()

    def run(label, *cmd):
        result = subprocess.run([str(c) for c in cmd], env=env, capture_output=True, timeout=120,
                                stdin=subprocess.DEVNULL)
        (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
        assert not result.returncode, (label, result.returncode, result.stderr[-500:])
        return result.stdout.decode('utf-8', 'replace')

    svg = out / 'screen.svg'
    svg.write_text(sheet(names), encoding='utf-8')
    run('screen', args.inkscape, svg, '--export-area-page', f'--export-dpi={96 * SCALE}', '--export-type=png,pdf,ps')
    run('outlines', args.inkscape, svg, '--actions=select-all:all;object-to-path;export-area-page;'
        f'export-dpi:{96 * SCALE};export-filename:{(out / "outlines.png").as_posix()};export-do')
    run('pdf', args.pdftoppm, '-singlefile', '-png', '-r', 96 * SCALE, out / 'screen.pdf', out / 'pdf')
    run('ps', args.gs, '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m', f'-r{96 * SCALE}',
        f'-g{W * SCALE}x{H * SCALE * len(names)}', '-dGraphicsAlphaBits=4', '-dTextAlphaBits=4',
        '-o', out / 'ps.png', out / 'screen.ps')
    rows = run('bounds', args.inkscape, svg, '--query-all').splitlines()
    boxes = {key: tuple(map(float, values)) for key, *values in (line.split(',') for line in rows)
             if key.startswith('row-')}

    failures = []
    first = {}
    for kind in ('screen', 'outlines', 'pdf', 'ps'):
        with Image.open(out / (kind + '.png')) as image:
            for i, name in enumerate(names):
                try:
                    bounds = check(image.crop((0, i * H * SCALE, W * SCALE, (i + 1) * H * SCALE)), name)
                    if bounds is not None:
                        reference = first.setdefault(name, bounds)
                        assert np.max(abs(reference - bounds)) <= 1, (reference, bounds)
                        if kind == 'screen':
                            x, y, w, h = boxes['row-' + name]
                            y -= i * H
                            # Include the whole line in the visual bounds, allowing one sampled pixel.
                            assert (x - 1 / SCALE <= bounds[0] and bounds[1] <= x + w + 1 / SCALE and
                                    y - 1 / SCALE <= bounds[2] and bounds[3] <= y + h + 1 / SCALE), bounds
                except AssertionError as error:
                    failures.append(f'{kind} {name}: {error}')
    if failures:
        raise SystemExit('\n'.join(failures))
    print(f'PASS {len(names)} path decoration controls on screen, in outlines, PDF and PS')


if __name__ == '__main__':
    main()

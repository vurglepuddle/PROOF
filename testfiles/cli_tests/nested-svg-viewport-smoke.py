# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure nested viewport edges independently in canvas, reload, PDF, PS and AI."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops, ImageOps

WIDTH, HEIGHT = 160, 112
BOX = (44, 36, 108, 68)
OVER = (32, 28, 120, 76)
RECT = '<rect x="-12" y="-8" width="88" height="48"/>'
XMLNS = 'xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"'


def viewport(extra='', content=RECT, size='width="64" height="32"'):
    return f'<svg x="44" y="36" {size} {extra}>{content}</svg>'


CASES = {
    'default': (viewport(), BOX),
    'visible': (viewport('overflow="visible"'), OVER),
    'explicit': (viewport('style="overflow:hidden"'), BOX),
    'auto': (viewport('overflow="auto"'), OVER),
    'scroll': (viewport('overflow="scroll"'), BOX),
    'stylesheet': (viewport('class="show"'), OVER),
    'override': (viewport('overflow="visible" style="overflow:hidden"'), BOX),
    'meet': (viewport('viewBox="0 0 32 32"', '<rect x="-28" y="-8" width="88" height="48"/>'), BOX),
    'slice': (viewport('viewBox="0 0 32 32" preserveAspectRatio="xMidYMid slice"',
                       '<rect width="32" height="32"/>'), BOX),
    'none': (viewport('viewBox="10 10 32 32" preserveAspectRatio="none"',
                      '<rect x="6" y="14" width="40" height="36"/>'), (44, 40, 108, 68)),
    'translate': ('<g transform="translate(8 -12)">' + viewport() + '</g>', (52, 24, 116, 56)),
    'turn': ('<g transform="matrix(0 1 -1 0 128 -20)">' + viewport() + '</g>', (60, 24, 92, 88)),
    'shear': ('<g transform="matrix(1 0 .5 1 -24 0)">' + viewport() + '</g>', 'shear'),
    'opacity': (viewport('opacity=".8"'), BOX),
    'clip': (viewport('clip-path="url(#strip)"'), (52, 36, 100, 56)),
    'clip-fit': (viewport('clip-path="url(#strip)" viewBox="0 0 32 16"'), (52, 36, 100, 56)),
    'mask': (viewport('mask="url(#cut)"'), (52, 36, 100, 56)),
    'percentage': (viewport(size='width="40%" height="32"'), BOX),
    'zero-fit': (viewport('viewBox="0 0 32 16"', size='width="64" height="0"'), None),
    'inherited': ('<g overflow="visible">' + viewport('overflow="inherit"') + '</g>', OVER),
    'use': ('<use xlink:href="#tile" x="4" y="8"/>', (48, 44, 112, 76)),
    'nested': (viewport('', '<svg x="24" y="8" width="52" height="32">' + RECT + '</svg>'),
               (68, 44, 108, 68)),
    'zero-width': (viewport('overflow="visible"', size='width="0" height="32"'), None),
    'zero-height': (viewport(size='width="64" height="0"'), None),
    'sibling': (viewport('', '<rect x="72" y="4" width="8" height="8"/>') +
                '<rect x="126" y="20" width="12" height="52"/>', (126, 20, 138, 72)),
}


def svg(names):
    extra = ('<style>.show{overflow:visible}</style><defs>'
             '<clipPath id="strip"><rect x="52" y="24" width="48" height="32"/></clipPath>'
             '<mask id="cut" maskUnits="userSpaceOnUse" x="0" y="0" width="160" height="112">'
             '<rect x="52" y="24" width="48" height="32" fill="white"/></mask>'
             + viewport('id="tile"') + '</defs>')
    rows = ''.join(f'<g transform="translate(0 {row * HEIGHT})">{CASES[name][0]}</g>'
                   for row, name in enumerate(names))
    return f'<svg {XMLNS} width="{WIDTH}" height="{len(names) * HEIGHT}">{extra}{rows}</svg>'


def check(root, label, names, failures):
    with Image.open(root / (label + '.png')) as image:
        assert image.size == (WIDTH, len(names) * HEIGHT), (label, image.size)
        if label in ('canvas', 'reload', 'native', 'legacy7'):
            ink = image.convert('RGBA').getchannel('A')
        else:
            ink = ImageOps.invert(image.convert('L'))
    ink = ink.point(lambda x: 255 if x >= 128 else 0)
    for row, name in enumerate(names):
        bounds = CASES[name][1]
        actual = ink.crop((0, row * HEIGHT, WIDTH, (row + 1) * HEIGHT))
        expected = Image.new('L', (WIDTH, HEIGHT))
        if bounds == 'shear':
            for y in range(36, 68):
                left = 20 + y // 2
                expected.paste(255, (left, y, left + 64, y + 1))
            # Permit different edge coverage along a slant, excluding only
            # the two pixels adjacent to the exact cut on each scanline.
            for y in range(36, 68):
                for x in (20 + y // 2, 84 + y // 2):
                    actual.paste(0, (x - 1, y, x + 1, y + 1))
                    expected.paste(0, (x - 1, y, x + 1, y + 1))
        elif bounds:
            expected.paste(255, bounds)
        diff = ImageChops.difference(actual, expected)
        if diff.getbbox():
            failures.append((label, name, actual.getbbox(), expected.getbbox(), diff.histogram()[255]))


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', nargs='+', choices=CASES, default=list(CASES))
    parser.add_argument('--native', action='store_true')
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    data = args.data_dir.resolve()
    assert (data / 'inkscape/ui/units.xml').is_file(), data
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(data),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = root / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def run(label, *command):
        result = subprocess.run(command, env=env, cwd=root, capture_output=True, stdin=subprocess.DEVNULL, timeout=65)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert not result.returncode, (label, result.returncode, log[-380:])
        return log

    exe = args.inkscape.resolve()
    names = args.only
    (root / 'input.svg').write_text(svg(names), encoding='ascii')
    run('export', exe, 'input.svg', '--actions=export-area-page;export-filename:canvas.png;export-do;'
        'export-filename:print.pdf;export-do;export-filename:print.ps;export-do;'
        'export-plain-svg;export-filename:plain.svg;export-do')
    run('reload', exe, 'plain.svg', '--export-area-page', '--export-filename=reload.png')
    run('pdf', args.pdftocairo.resolve(), '-r', '96', '-singlefile', '-png', 'print.pdf', 'pdf')
    run('ps', args.gs.resolve(), '-q', '-dSAFER', '-dNOPAUSE', '-dBATCH', '-sDEVICE=png16m',
        f'-g{WIDTH}x{len(names) * HEIGHT}', '-r96', '-o', 'ps.png', 'print.ps')
    failures = []
    for label in ('canvas', 'reload', 'pdf', 'ps'):
        check(root, label, names, failures)
    if args.native:
        selected = ['default', 'visible', 'slice', 'none', 'turn', 'nested', 'clip', 'clip-fit']
        (root / 'drawing.svg').write_text(svg(selected), encoding='ascii')
        for route in ('native', 'legacy7'):
            run('write-' + route, exe, 'drawing.svg', '--export-extension=org.inkscape.output.ai.' + route,
                f'--export-filename={route}.ai')
            if route == 'native':
                run('art', args.pdftocairo.resolve(), '-r', '96', '-singlefile', '-png', 'native.ai', 'art')
                check(root, 'art', selected, failures)
            log = run('import-' + route, exe, route + '.ai',
                      f'--actions=export-area-page;export-filename:{route}.png;export-do;'
                      f'export-filename:reopened-{route}.svg;export-do')
            clips = ET.parse(root / f'reopened-{route}.svg').findall('.//{*}clipPath')
            if b'opens from its PDF page' in log or not clips:
                failures.append((route, 'no editable clip'))
            check(root, route, selected, failures)
    if failures:
        raise AssertionError(failures)
    print(f'PASS {len(names)} nested viewports on canvas, SVG reload, PDF and PostScript')
    if args.native:
        print(f'PASS {len(selected)} viewport groups on the PDF page and both editable reopens')


if __name__ == '__main__':
    main()

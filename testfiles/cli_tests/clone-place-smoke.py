# SPDX-License-Identifier: GPL-2.0-or-later
"""What a clone shows must stand where the canvas shows it, at that size, in PDF and .ai files.

A clone can be placed by its x and y, and a symbol is fitted to the size it is shown at. Each case
is written twice: with the clone, and by hand without one. The canvas judges both, Poppler the PDF,
and PROOF itself the .ai file, which has to open from its own records and not from its page.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

BOX = '<path d="M20 20 H60 V60 H20 Z" style="fill:#fc0;stroke:#000;stroke-width:4"/>'
TYPE = '<text x="10" y="50" style="font-family:Arial;font-size:30px;fill:#036">Ab</text>'
FADE = ('<defs><linearGradient id="f" gradientUnits="userSpaceOnUse" x1="20" y1="0" x2="60" y2="0">'
        '<stop offset="0" stop-color="#fff"/><stop offset="1" stop-color="#c00"/></linearGradient></defs>')
BLUR = '<defs><filter id="b"><feGaussianBlur stdDeviation="2"/></filter></defs>'


def use(target, more):
    return f'<use xlink:href="#{target}" {more}/>'


def symbol(body, more='viewBox="0 0 80 80"'):
    return f'<defs><symbol id="s" {more}>{body}</symbol></defs>'


def g(transform, body):
    return f'<g transform="{transform}">{body}</g>'


# name: (with the clone, by hand, whether the .ai records can hold it)
CASES = {
    'xy': (f'<g id="o">{BOX}</g>' + use('o', 'x="150" y="100"'), BOX + g('translate(150 100)', BOX), True),
    'xy-scaled': (f'<g id="o">{BOX}</g>' + use('o', 'x="50" y="30" transform="scale(2)"'),
                  BOX + g('matrix(2 0 0 2 100 60)', BOX), True),
    'xy-of-xy': (f'<g id="o">{BOX}</g><use id="u" xlink:href="#o" x="90" y="10"/>' + use('u', 'x="60" y="120"'),
                 BOX + g('translate(90 10)', BOX) + g('translate(150 130)', BOX), True),
    'xy-type': (f'<g id="o">{TYPE}</g>' + use('o', 'x="150" y="100"'), TYPE + g('translate(150 100)', TYPE), True),
    'xy-gradient': (FADE + f'<g id="o">{BOX.replace("#fc0", "url(#f)")}</g>' + use('o', 'x="150" y="100"'),
                    FADE + BOX.replace('#fc0', 'url(#f)') + g('translate(150 100)', BOX.replace('#fc0', 'url(#f)')), True),
    'xy-clip': ('<defs><clipPath id="c"><path d="M30 0 H80 V50 H30 Z"/></clipPath></defs>'
                f'<g id="o" clip-path="url(#c)">{BOX}</g>' + use('o', 'x="150" y="100"'),
                '<defs><clipPath id="c"><path d="M30 0 H80 V50 H30 Z"/></clipPath></defs>'
                f'<g clip-path="url(#c)">{BOX}</g>' + g('translate(150 100)', f'<g clip-path="url(#c)">{BOX}</g>'), True),
    'symbol': (symbol(BOX) + use('s', 'x="150" y="100" width="160" height="160"'),
               g('matrix(2 0 0 2 150 100)', BOX), True),
    'symbol-small': (symbol(BOX, 'viewBox="0 0 80 80" preserveAspectRatio="xMinYMax meet"') +
                     use('s', 'x="40" y="20" width="40" height="120" transform="rotate(20)"'),
                     g('rotate(20)', g('matrix(.5 0 0 .5 40 100)', BOX)), True),
    'symbol-ref': (symbol(BOX, 'viewBox="0 0 80 80" refX="40" refY="40"') +
                   use('s', 'x="200" y="150" width="160" height="160"'), g('matrix(2 0 0 2 120 70)', BOX), True),
    'symbol-type': (symbol(TYPE) + use('s', 'x="150" y="100" width="160" height="160"'),
                    g('matrix(2 0 0 2 150 100)', TYPE), True),
    'symbol-in-group': (symbol(BOX) + '<g opacity=".5" transform="translate(20 10)">' +
                        use('s', 'x="150" y="100" width="160" height="160"') + '</g>',
                        '<g opacity=".5" transform="translate(20 10)">' + g('matrix(2 0 0 2 150 100)', BOX) + '</g>', True),
    'symbol-blur': (BLUR + symbol(f'<g filter="url(#b)">{BOX}</g>') + use('s', 'x="150" y="100" width="160" height="160"'),
                    BLUR + g('matrix(2 0 0 2 150 100)', f'<g filter="url(#b)">{BOX}</g>'), False),
}


def main():
    parser = argparse.ArgumentParser()
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + arg, required=True, type=Path)
    parser.add_argument('--pdftoppm', required=True, type=Path)
    parser.add_argument('--only', nargs='*', choices=list(CASES))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def run(name, *command):
        mine = dict(env)
        for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME', 'INKSCAPE_PROFILE_DIR'):
            mine[key] = str(out / ('profile-' + name) / key)
            Path(mine[key]).mkdir(parents=True, exist_ok=True)
        done = subprocess.run([str(c) for c in command], env=mine, capture_output=True, text=True, errors='replace',
                              timeout=90)
        assert done.returncode == 0, (name, command, done.stderr[-600:])
        return done.stdout + done.stderr

    def picture(name, source, target):
        return run(name, args.inkscape, source, f'--export-filename={target}', '--export-area-page',
                   '--export-background=white')

    def pixels(path, size=None):
        image = Image.open(path).convert('RGB')
        if size and image.size != size:
            assert abs(image.width - size[0]) <= 2 and abs(image.height - size[1]) <= 2, (path, image.size, size)
            image = image.resize(size)
        return np.asarray(image).astype(int)

    def apart(a, b):
        """Pixels that differ clearly, leaving out a one pixel fringe."""
        far = abs(a - b).max(-1) > 60
        core = far.copy()
        for axis in (0, 1):
            for step in (1, -1):
                core &= np.roll(far, step, axis)
        return int(core.sum())

    def case(name):
        clone, hand, records = CASES[name]
        svg = ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="400" '
               'height="300" viewBox="0 0 400 300">{}</svg>')
        source, judge = out / f'{name}.svg', out / f'{name}-hand.svg'
        source.write_text(svg.format(clone), encoding='utf-8')
        judge.write_text(svg.format(hand), encoding='utf-8')
        shown, wanted = out / f'{name}.png', out / f'{name}-hand.png'
        picture(name, source, shown)
        picture(name, judge, wanted)
        want = pixels(wanted)
        size = (want.shape[1], want.shape[0])
        assert (want.min(-1) < 200).sum() > 300, (name, 'the hand drawing is blank')
        found = {'canvas': apart(pixels(shown), want)}
        pdf = out / f'{name}.pdf'
        run(name, args.inkscape, source, f'--export-filename={pdf}',
            '--export-extension=org.inkscape.output.pdf.capypdf')
        run(name, args.pdftoppm, '-png', '-r', '96', '-singlefile', pdf, out / f'{name}-pdf')
        found['pdf'] = apart(pixels(out / f'{name}-pdf.png', size), want)
        if records:
            ai = out / f'{name}.ai'
            run(name, args.inkscape, source, f'--export-filename={ai}', '--export-extension=org.inkscape.output.ai.native')
            log = picture(name, ai, out / f'{name}-ai.png')
            assert 'opens from its PDF page' not in log, (name, log[-400:])
            found['ai'] = apart(pixels(out / f'{name}-ai.png', size), want)
        return name, found

    failed = []
    with ThreadPoolExecutor(4) as pool:
        for name, found in pool.map(case, args.only or CASES):
            good = not any(found.values())
            print('PASS' if good else 'FAIL', name, found, flush=True)
            if not good:
                failed.append(name)
    assert not failed, failed


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure actual tracking in the PDF relative to the canvas at every letter."""
import argparse
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image


W, H, Z = 420, 104, 4
LETTERS = 'IIIIIIII'


def line(extra='', text=LETTERS):
    return f'<text x="24" y="80" font-size="80" font-family="Arial" {extra}>{text}</text>'


CASES = {
    'positive': line('letter-spacing="8"'),
    'negative': line('letter-spacing="-6"'),
    'plain': line(),
    'inherited': '<g letter-spacing="8">' + line() + '</g>',
    'reset': line(text='II<tspan letter-spacing="8">III</tspan>III'),
    'words': line('letter-spacing="5" word-spacing="10"', 'IIII IIII'),
    'split': line('letter-spacing="8" stroke="black" stroke-width="2" stroke-opacity=".5"'),
    'clip': ('<defs><clipPath id="letters">' + line('letter-spacing="8"') + '</clipPath></defs>'
             f'<rect width="{W}" height="{H}" clip-path="url(#letters)"/>'),
}


def centres(file, names):
    # At mid-height every I has one stem. Measure both edges to avoid confusing
    # slight differences in the weight or hinting of a font with a misplaced glyph.
    ink = np.asarray(Image.open(file).convert('L')) < 128
    result = {}
    for i, name in enumerate(names):
        row = ink[(i * H + 52) * Z]
        edges = np.flatnonzero(np.diff(np.r_[0, row, 0]))
        assert len(edges) == 2 * len(LETTERS), (file.name, name, 'edges', edges)
        result[name] = edges.reshape(-1, 2).mean(axis=1) / Z
    return result


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=list(CASES), nargs='+')
    args = parser.parse_args()
    names = list(dict.fromkeys(args.only or CASES))
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    assert (args.data_dir / 'inkscape/ui/units.xml').is_file(), 'missing Inkscape units.xml'
    env = dict(os.environ, OMP_NUM_THREADS='1', LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir(exist_ok=True)
        env[key] = str(folder)

    def run(*command):
        done = subprocess.run(command, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=90)
        assert not done.returncode, (done.returncode, done.stderr[-600:])

    svg, pdf = out / 'spacing.svg', out / 'spacing.pdf'
    height = H * len(names)
    body = ''.join(f'<g transform="translate(0 {H*i})">{CASES[name]}</g>' for i, name in enumerate(names))
    svg.write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{height}" viewBox="0 0 {W} {height}">
      <rect width="{W}" height="{height}" fill="white"/>{body}</svg>''', encoding='utf-8')
    run(args.inkscape.resolve(), svg, '--export-area-page', f'--export-dpi={96*Z}', '--export-type=png,pdf')
    run(args.pdftoppm.resolve(), '-singlefile', '-png', '-r', str(96*Z), pdf, out / 'poppler')
    run(args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m', f'-r{96*Z}',
        '-dGridFitTT=0', '-dGraphicsAlphaBits=4', '-dTextAlphaBits=4', '-o', out / 'gs.png', pdf)
    screen = centres(out / 'spacing.png', names)
    if {'positive', 'plain', 'negative'}.issubset(names):
        for name, spacing in (('positive', 8), ('negative', -6)):
            gaps = screen[name] - screen['plain']
            assert np.abs(gaps - np.arange(len(LETTERS)) * spacing).max() <= .25, (name, 'canvas', gaps)
    errors = []
    for renderer in ('poppler', 'gs'):
        actual = centres(out / (renderer + '.png'), names)
        for name in names:
            delta = actual[name] - screen[name]
            if np.abs(delta).max() > .5:
                errors.append((renderer, name, delta.tolist()))
    assert not errors, errors
    print(f'PASS {len(names)} tracking controls in Poppler and Ghostscript')


if __name__ == '__main__':
    main()

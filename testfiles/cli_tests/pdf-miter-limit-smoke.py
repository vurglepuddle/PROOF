# SPDX-License-Identifier: GPL-2.0-or-later
"""Sharp corners in a PDF are cut where the canvas cuts them: SVG's miter limit is 4 unless said, PDF's is 10.

A shape alone on the page hides the fault: the form's box, measured with the canvas's limit, clips the long
point off. So every drawing here lies on a pale sheet, except the letters, which test that box."""
import argparse
import os
from pathlib import Path
import re
import subprocess

import numpy as np
from PIL import Image
from pypdf import PdfReader

W, H = 900, 520
V = 'M40 {0} L200 {1} L40 {2}'


def shape(row, extra='', style='', fill='none', close=''):
    y = 60 + 75 * row
    return (f'<path d="{V.format(y + 20, y, y - 20)}{close}" {extra} '
            f'style="fill:{fill};stroke:#000;stroke-width:12;{style}"/>')


# name: (drawing, the limits its strokes must state)
CASES = {
    'unset': (shape(0), [4]),
    'own': (shape(0, style='stroke-miterlimit:10'), [10]),
    'group': ('<g style="stroke-miterlimit:10">' + shape(0) + '</g>' + shape(1), [10, 4]),
    'after': (shape(0, style='stroke-miterlimit:10') + shape(1), [10, 4]),
    'filled': (shape(0, fill='#fc0', close=' Z'), [4]),
    'under': (shape(0, fill='#fc0', close=' Z', style='paint-order:stroke fill'), [4]),
    'half': ('<g style="opacity:0.5;stroke-miterlimit:10">' + shape(0, style='opacity:0.5') + '</g>', [10]),
    'clone': ('<g style="display:none"><path id="s" d="' + V.format(80, 60, 40) + '" '
              'style="fill:none;stroke:#000;stroke-width:12"/></g>'
              '<use href="#s" style="display:inline"/>', [4]),
    'pattern': ('<defs><pattern id="t" patternUnits="userSpaceOnUse" width="300" height="140">' + shape(0) +
                '</pattern></defs><rect width="600" height="280" fill="url(#t)"/>', [4]),
    'marker': ('<defs><marker id="m" markerUnits="userSpaceOnUse" orient="0" overflow="visible">' + shape(0) +
               '</marker></defs><path d="M20 40 H300" style="fill:none;stroke:#000;marker-start:url(#m)"/>', [4]),
    # Without a sheet: the box around type must leave room for the point of a V.
    'letters': ('<text x="150" y="300" style="font-family:Arial;font-weight:bold;font-size:150px;fill:#000;'
                'stroke:#000;stroke-width:30;stroke-miterlimit:10">VMW</text>', [10]),
    'even': (shape(0, extra='transform="matrix(3,0,0,1,0,0)" proof:even-stroke="true"'), [4]),
}


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def run(*command):
        done = subprocess.run(command, env=env, capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
        assert not done.returncode, done.stderr.decode('utf-8', 'replace')[-600:]

    def picture(path):
        return np.asarray(Image.open(path).convert('RGB').resize((W, H))).astype(int)

    failed = []
    for name, (body, limits) in CASES.items():
        svg, pdf, png = (out / (name + end) for end in ('.svg', '.pdf', '.png'))
        sheet = '' if name == 'letters' else f'<rect width="{W}" height="{H}" style="fill:#eef"/>'
        svg.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                       f'width="{W}" height="{H}" viewBox="0 0 {W} {H}">'
                       f'{sheet}{body}</svg>', encoding='utf-8')
        run(args.inkscape, svg, f'--export-filename={png}', '--export-area-page', '--export-background=white')
        run(args.inkscape, svg, f'--export-filename={pdf}', '--export-area-page')
        run(args.pdftoppm, '-png', '-r', '96', '-singlefile', pdf, out / (name + '-poppler'))
        run(args.gs, '-q', '-dNOPAUSE', '-dBATCH', '-sDEVICE=png16m', '-r96', '-dGridFitTT=0', '-dTextAlphaBits=4',
            '-dGraphicsAlphaBits=4', f'-sOutputFile={out / (name + "-gs.png")}', pdf)
        stated = [float(value) for item in PdfReader(pdf).pages
                  for value in walk(item)]
        # A group and the shape inside it may both state the same limit.
        stated = [value for i, value in enumerate(stated) if not i or value != stated[i - 1]]
        cores = []
        for reader in ('gs', 'poppler'):
            off = abs(picture(png) - picture(out / f'{name}-{reader}.png')).max(-1) > 60
            # Pixels off with all four neighbours off too: more than an edge.
            cores.append(int((off & np.roll(off, 1, 0) & np.roll(off, -1, 0) &
                              np.roll(off, 1, 1) & np.roll(off, -1, 1)).sum()))
        good = max(cores) <= 1 and stated == limits
        print('PASS' if good else 'FAIL', name, 'limits', stated, 'core pixels off in Ghostscript and Poppler', cores)
        if not good:
            failed.append(name)
    assert not failed, failed


def walk(item, seen=None):
    """The miter limits written, in order, following forms and tiling patterns where the content uses them."""
    seen = set() if seen is None else seen
    data = (item.get_contents() if hasattr(item, 'get_contents') else item).get_data().decode('latin1')
    resources = item.get('/Resources', {})
    found = []
    for word in re.finditer(r'([\d.]+) M\b|/(\S+) (?:Do|scn)\b', data):
        if word[1]:
            found.append(word[1])
            continue
        for kind in ('/XObject', '/Pattern'):
            part = (resources.get(kind) or {}).get('/' + word[2])
            if part is not None and word[2] not in seen:
                part = part.get_object()
                if hasattr(part, 'get_data'):
                    found += walk(part, seen | {word[2]})
    return found


if __name__ == '__main__':
    main()

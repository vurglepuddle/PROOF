# SPDX-License-Identifier: GPL-2.0-or-later
"""Reopen a rotated PDF page with a shared coloured tile in page and nested Form space."""
import argparse
import os
from pathlib import Path
import runpy
import subprocess

from PIL import Image


def drawing():
    helpers = runpy.run_path(str(Path(__file__).with_name('placed-page-export-smoke.py')))
    stream = helpers['stream']
    return helpers['pdf']({
        1: b'<< /Type /Catalog /Pages 2 0 R >>',
        2: b'<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
        3: b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 144 72] /Rotate 90 /Contents 4 0 R '
           b'/Resources << /Pattern << /Tile 5 0 R >> /XObject << /Outer 6 0 R >> >> >>',
        # A reflected rectangle, a nested Form, then an untransformed reference.
        4: stream(b'q -1 0 0 1 54 0 cm /Pattern cs /Tile scn 0 6 54 18 re f Q\n'
                  b'q /Outer Do Q\n'
                  b'q /Pattern cs /Tile scn 0 42 54 18 re f Q'),
        5: stream(b'.8 .2 0 rg 0 0 6 12 re f 0 .4 .8 rg 6 0 6 12 re f',
                  b' /Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /Resources << >> '
                  b'/BBox [0 0 12 12] /XStep 12 /YStep 12 /Matrix [1 0 0 1 3 0]'),
        6: stream(b'q 1 0 0 1 6 6 cm /Inner Do Q',
                  b' /Type /XObject /Subtype /Form /BBox [0 0 84 36] /Matrix [1 0 0 1 54 30] '
                  b'/Resources << /XObject << /Inner 7 0 R >> >>'),
        # Shift only the path half a period. The tile stays in the Form's initial space.
        7: stream(b'q 1 0 0 1 6 0 cm /Pattern cs /Tile scn -6 0 36 12 re f Q',
                  b' /Type /XObject /Subtype /Form /BBox [0 0 36 12] /Matrix [2 0 0 1.5 0 0] '
                  b'/Resources << /Pattern << /Tile 5 0 R >> >>'),
    })


def check(png):
    with Image.open(png) as image:
        assert image.size == (144, 288), (png, image.size)
        picture = image.convert('RGB')
    # The tile starts at x=3. Stripe centres alternate every six points from x=6.
    # In the inner Form local (x,y) maps to page (60 + 2x, 36 + 1.5y).
    wrong = []
    for name, y, centres in [('reflected', 15, range(6, 54, 6)),
                             ('nested', 45, range(72, 132, 12)),
                             ('restored', 51, range(6, 54, 6))]:
        for i, x in enumerate(centres):
            expected = (0, 102, 204) if i % 2 else (204, 51, 0)
            # Rotate 90 maps page (x,y) to screen (y,x). At 144 dpi each point spans two pixels.
            pixel = picture.getpixel((2 * y, 2 * x))
            if max(abs(a - b) for a, b in zip(pixel, expected)) > 12:
                wrong.append(f'{name} at {x},{y}: {pixel} expected {expected}')
    if wrong:
        raise AssertionError(f'{png.name}\n' + '\n'.join(wrong))


def main():
    parser = argparse.ArgumentParser()
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + arg, type=Path, required=True)
    parser.add_argument('--pdftocairo', type=Path, help='Also check the analytic samples with Poppler')
    args = parser.parse_args()
    units = args.data_dir / 'inkscape' / 'ui' / 'units.xml'
    if not units.is_file():
        parser.error(f'--data-dir must be the installed share directory. Missing {units}')
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_DATA_HOME', 'XDG_CONFIG_HOME', 'XDG_CACHE_HOME', 'INKSCAPE_PROFILE_DIR'):
        (out / key).mkdir()
        env[key] = str(out / key)
    pdf, png = out / 'tiles.pdf', out / 'reopened.png'
    pdf.write_bytes(drawing())
    if args.pdftocairo:
        subprocess.run([args.pdftocairo.resolve(), '-singlefile', '-png', '-r', '144', pdf, out / 'reference'],
                       env=env, stdin=subprocess.DEVNULL, check=True, timeout=30)
        check(out / 'reference.png')
    subprocess.run([args.inkscape.resolve(), pdf, '--export-area-page', '--export-dpi=144', f'--export-filename={png}'],
                   env=env, stdin=subprocess.DEVNULL, check=True, timeout=90)
    check(png)
    print('PASS rotated page and nested Form tile placement')


if __name__ == '__main__':
    main()

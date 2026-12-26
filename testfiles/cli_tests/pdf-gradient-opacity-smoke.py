# SPDX-License-Identifier: GPL-2.0-or-later
"""A fading spot gradient must print the requested fill opacity in either paint order."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image


def drawing():
    # Each gradient is used twice at exactly the same local bounds. Both
    # opacities fall in the same whole-percent bucket. The first use of
    # each gradient is an independent reference for the other one's reuse.
    alternate = 'device-cmyk(0 0.9 0.7 0.05)'
    stops = ''.join(
        f'<stop offset="{offset}" style="stop-color:{alternate};stop-opacity:{alpha}" '
        f'proof:ink="Probe" proof:ink-alternate="{alternate}" proof:ink-tint="1"/>'
        for offset, alpha in ((0, 1), (1, .5)))
    ramps = ''.join(f'<linearGradient id="{name}">{stops}</linearGradient>' for name in ('a', 'b'))
    parts = ['<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
             'width="120pt" height="64pt" viewBox="0 0 120 64" proof:color-mode="CMYK">',
             f'<defs>{ramps}</defs>']
    for i, (name, opacity) in enumerate((('a', .0101), ('a', .0199), ('b', .0199), ('b', .0101))):
        # Stack identical swatches to amplify a sub-percent difference on an 8-bit plate.
        parts.append(f'<g transform="translate(10 {3 + 16 * i})">')
        parts.append(f'<rect width="100" height="10" fill="url(#{name})" fill-opacity="{opacity}"/>' * 16)
        parts.append('</g>')
    return ''.join(parts) + '</svg>'


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    units = args.data_dir / 'inkscape' / 'ui' / 'units.xml'
    if not units.is_file():
        parser.error(f'--data-dir must be the installed share directory. Missing {units}')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_DATA_HOME', 'XDG_CONFIG_HOME', 'XDG_CACHE_HOME', 'INKSCAPE_PROFILE_DIR'):
        (out / key).mkdir()
        env[key] = str(out / key)
    svg, pdf = out / 'opacity.svg', out / 'opacity.pdf'
    svg.write_text(drawing(), encoding='utf-8')
    subprocess.run([args.inkscape.resolve(), svg, f'--export-filename={pdf}'],
                   env=env, stdin=subprocess.DEVNULL, timeout=90, check=True)
    subprocess.run([args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiffsep',
                    '-r72', f"-sOutputFile={out / 'plate.tif'}", pdf],
                   env=env, stdin=subprocess.DEVNULL, timeout=90, check=True)
    with Image.open(out / 'plate(Probe).tif') as image:
        plate = image.convert('L')
        rows = [[255 - plate.getpixel((x, y)) for x in (15, 35, 55, 75, 95)] for y in (8, 24, 40, 56)]
    low, reused_high, high, reused_low = rows
    if not (0 < low[0] < high[0] - 8 and high[0] > high[-1]):
        raise AssertionError(f'Expected distinct fading spot references, got {low} and {high}')
    for expected, actual in ((high, reused_high), (low, reused_low)):
        if any(abs(a - b) > 1 for a, b in zip(expected, actual)):
            raise AssertionError(f'Reusing a gradient changed spot coverage. Reference {expected}, reused {actual}')
    print('PASS gradient-opacity')


if __name__ == '__main__':
    main()

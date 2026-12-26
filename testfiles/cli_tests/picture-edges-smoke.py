# SPDX-License-Identifier: GPL-2.0-or-later
"""One synthetic page of enlarged bitmaps, including opacity and aspect-ratio fitting."""
import argparse
import base64
import io
import os
from pathlib import Path
import subprocess

from PIL import Image


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    red, green, blue, yellow = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255)
    clear, half = (0, 0, 0, 0), (0, 0, 255, 128)
    stripes = [red, green, blue, yellow]
    cases = [
        ('opaque', [red] * 4, 2, 'none', 'auto'),
        ('alpha', [half, half, clear, clear], 2, 'none', 'optimizeQuality'),
        ('meet', [blue], 2, 'xMidYMid meet', 'auto'),
        ('slice', stripes, 1, 'xMidYMid slice', 'optimizeSpeed'),
        ('nearest', stripes, 1, 'none', 'optimizeSpeed'),
        ('cropped', [half] * 2, 6, 'xMidYMid slice', 'auto'),
    ]
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="336" height="160">']
    for i, (name, row, height, aspect, rendering) in enumerate(cases):
        im = Image.new('RGBA', (len(row), height))
        im.putdata(row * height)
        data = io.BytesIO()
        im.save(data, format='PNG')
        uri = 'data:image/png;base64,' + base64.b64encode(data.getvalue()).decode('ascii')
        svg.append(f'<image id="{name}" x="{8 + (i % 3) * 112}" y="{8 + (i // 3) * 80}" width="96" height="64" '
                   f'preserveAspectRatio="{aspect}" style="image-rendering:{rendering}" href="{uri}"/>')
    source = out / 'edges.svg'
    source.write_text(''.join(svg + ['</svg>']), encoding='ascii')
    result = out / 'canvas.png'
    subprocess.run([args.inkscape.resolve(), source, '--export-background-opacity=0', f'--export-filename={result}'],
                   env=env, cwd=out, check=True, timeout=60, stdin=subprocess.DEVNULL)
    with Image.open(result) as img:
        canvas = img.convert('RGBA')
    assert canvas.size == (336, 160), canvas.size

    # Probe every row, both sides of each clipped edge and the transparent
    # margins. Leave smooth interpolation between different colours unconstrained.
    failures = []
    for i, (name, *_) in enumerate(cases):
        x0, y0 = 8 + (i % 3) * 112, 8 + (i // 3) * 80
        for y in range(-8, 72):
            for x in range(-8, 104):
                if not (0 <= x < 96 and 0 <= y < 64):
                    want = clear
                elif name == 'opaque':
                    want = red
                elif name == 'alpha':
                    if 32 <= x < 64:
                        continue
                    want = half if x < 32 else clear
                elif name == 'meet':
                    want = blue if 32 <= x < 64 else clear
                elif name == 'slice':
                    want = green if x < 48 else blue
                elif name == 'nearest':
                    want = stripes[x // 24]
                else:
                    want = half
                got = canvas.getpixel((x0 + x, y0 + y))
                if got[3] != want[3] or (want[3] and got != want):
                    failures.append((name, x, y, got, want))
                    break
            else:
                continue
            break
    assert not failures, failures
    print('PASS opaque, straight alpha, meet, slice, nearest and cropped alpha')


if __name__ == '__main__':
    main()

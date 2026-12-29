# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare per-pixel ink readings with synthetic picture samples and PDF plates."""
import argparse
import base64
import hashlib
import io
import os
from pathlib import Path
import struct
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image

INKS = ('Cyan', 'Magenta', 'Yellow', 'Black', 'Rose')
BASE = (0, 0, 0, .4, 0)
W, H = 8, 4
SCALE = 3
# Interleaved CMYK samples. Adjacent rows run in opposite directions.
PROCESS = ((255, 0, 0, 0), (0, 210, 0, 0), (0, 0, 165, 0), (0, 0, 0, 120),
           (23, 57, 91, 128), (0, 0, 0, 0), (69, 2, 10, 42), (5, 110, 73, 1))
GREY16 = (0, 129, 10570, 17175, 32512, 48220, 65280, 65535)
ALPHA16 = (65535, 32768, 43776, 19734, 58432, 478, 0, 65100)


def pixels(row):
    return (row + row[::-1]) * (H // 2)


def tiff(row, bits=8, alpha=False):
    """One uncompressed little-endian strip, straight alpha if requested."""
    n = len(row[0])
    cmyk = n - int(alpha) == 4
    raw = b''.join(struct.pack('<' + ('H' if bits == 16 else 'B') * n, *values)
                   for values in pixels(row))
    count = 10 + int(alpha)
    start = 8 + 2 + 12 * count + 4
    depths = struct.pack('<' + 'H' * n, *([bits] * n))
    start_of_pixels = start + len(depths) if n > 2 else start
    tags = [(256, 4, 1, W), (257, 4, 1, H),
            (258, 3, n, start if n > 2 else int.from_bytes(depths, 'little')),
            (259, 3, 1, 1), (262, 3, 1, 5 if cmyk else 1), (273, 4, 1, start_of_pixels),
            (277, 3, 1, n), (278, 4, 1, H), (279, 4, 1, len(raw)), (284, 3, 1, 1)]
    if alpha:
        tags.append((338, 3, 1, 2))
    directory = b''.join(struct.pack('<HHII', *tag) for tag in tags)
    return (struct.pack('<2sHIH', b'II', 42, 8, len(tags)) + directory + bytes(4)
            + (depths if n > 2 else b'') + raw)


def preview(colour):
    stream = io.BytesIO()
    Image.new('RGB', (W, H), colour).save(stream, format='PNG')
    return stream.getvalue()


def uri(fmt, data):
    return f'data:image/{fmt};base64,' + base64.b64encode(data).decode('ascii')


PNG = preview('green')
DIRECT = tiff(PROCESS)
FULL = tuple(tuple(min(65535, v * 257 + 135) for v in p) + (a,) for p, a in zip(PROCESS, ALPHA16))
CMYK16 = tiff(FULL, 16, True)
GRAY16 = tiff(tuple((v,) for v in GREY16), 16)
SPOT16 = tiff(tuple(zip(GREY16, ALPHA16)), 16, True)


def retained(data, spot=False, display=PNG, name='Rose'):
    key = hashlib.sha256(PNG).hexdigest()[:16] + ('-ink' if spot else '')
    ink = f' proof:ink="{name}" proof:ink-alternate="device-cmyk(0 1 0 0)" proof:ink-tint=".6"' if spot else ''
    return (f'xlink:href="{uri("png", display)}" proof:samples="{uri("tiff", data)}" '
            f'proof:samples-for="{key}"' + ink)


def sheet(width, height, body, defs=''):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK" width="{width}" height="{height}">'
            f'<defs>{defs}</defs><rect width="{width}" height="{height}" fill="device-cmyk(0 0 0 .4)"/>'
            + body + '</svg>')


RAW = f'xlink:href="{uri("tiff", DIRECT)}"'
CMYK = retained(CMYK16)
GRAY = retained(GRAY16)
SPOT = retained(SPOT16, True)
NEAREST = 'style="image-rendering:pixelated"'
CHART = sheet(288, 96, f"""
  <image id="raw" x="252" y="4" width="8" height="4" {RAW}/>
  <image x="252" y="12" width="8" height="4" {CMYK}/>
  <image x="252" y="20" width="8" height="4" {GRAY}/>
  <image x="252" y="28" width="8" height="4" {SPOT}/>
  <image x="8" y="8" width="80" height="60" {CMYK} {NEAREST}/>
  <image x="96" y="8" width="64" height="48" preserveAspectRatio="xMidYMid slice" {RAW} {NEAREST}/>
  <g opacity=".5" clip-path="url(#crop)">
    <image x="168" y="8" width="80" height="40" {SPOT} {NEAREST}/>
  </g>
  <use xlink:href="#raw" transform="translate(272 -188) rotate(90)"/>
  <image x="8" y="72" width="64" height="16" preserveAspectRatio="none" {RAW} {NEAREST}/>""",
              '<clipPath id="crop"><rect x="178" y="6" width="60" height="48"/></clipPath>')


# No fallback to a suspect TIFF, a calibrated grey, a display PNG or an
# interpolated picture. Keep a known paper gap between every placement.
CONFLICT = retained(SPOT16, True, name='Amber')
REFUSALS = {
    'stale ink': (retained(SPOT16, True, preview('blue')), NEAREST),
    'stale CMYK': (retained(CMYK16, False, preview('blue')), NEAREST),
    'no binding': (CMYK.replace('proof:samples-for', 'data-old-for'), NEAREST),
    'unreadable': (retained(b'bad'), NEAREST),
    'unverified spot': (retained(CMYK16, True), NEAREST),
    'reserved process': (retained(SPOT16, True, name='Black'), NEAREST),
    'conflict A': (CONFLICT, NEAREST),
    'conflict B': (CONFLICT.replace('device-cmyk(0 1 0 0)', 'device-cmyk(1 0 0 0)'), NEAREST),
    'RGB': (f'xlink:href="{uri("png", PNG)}"', NEAREST),
    'smooth': (RAW, 'style="image-rendering:optimizeQuality"'),
    'rescaled auto': (RAW, ''),
    'overprint': (RAW, 'proof:overprint="fill" ' + NEAREST),
    'calibrated grey': (GRAY, f'proof:calibrated-gray="{hashlib.sha256(PNG).hexdigest()[:16]}" {NEAREST}'),
}
REFUSED = sheet(48 * len(REFUSALS), 40,
                ''.join(f'<image x="{48*i+8}" y="8" width="32" height="16" {href} {attr}/>'
                        for i, (href, attr) in enumerate(REFUSALS.values())))


def pixel(kind, col, row, opacity=1):
    if row % 2:
        col = W - col - 1
    if kind == 'direct':
        return tuple(v / 255 for v in PROCESS[col]) + (0,)
    if kind == 'grey':
        return 0, 0, 0, 1 - GREY16[col] / 65535, 0
    if kind == 'spot':
        source = (0, 0, 0, 0, .6 * (1 - GREY16[col] / 65535))
    else:
        source = tuple(v / 65535 for v in FULL[col][:4]) + (0,)
    alpha = opacity * ALPHA16[col] / 65535
    return tuple(a * alpha + b * (1 - alpha) for a, b in zip(source, BASE))


def expected(x, y):
    if 252 <= x < 260:
        for i, kind in enumerate(('direct', 'process', 'grey', 'spot')):
            top = 4 + 8 * i
            if top <= y < top + 4:
                return pixel(kind, x - 252, y - top)
    if 8 <= x < 88 and 18 <= y < 58:
        return pixel('process', (x - 8) // 10, (y - 18) // 10)
    if 96 <= x < 160 and 8 <= y < 56:
        return pixel('direct', (x - 80) // 12, (y - 8) // 12)
    if 178 <= x < 238 and 8 <= y < 48:
        return pixel('spot', (x - 168) // 10, (y - 8) // 10, .5)
    if 264 <= x < 268 and 64 <= y < 72:
        return pixel('direct', y - 64, 267 - x)
    if 8 <= x < 72 and 72 <= y < 88:
        return pixel('direct', (x - 8) // 8, (y - 72) // 4)
    return BASE


def image(path):
    with Image.open(path) as im:
        return im.convert('L')


def plates(folder, names, status):
    manifest = ET.parse(folder / 'plates.xml').getroot()
    assert manifest.get('status') == status, manifest.attrib
    assert tuple(p.get('name') for p in manifest.findall('plate')) == names
    return ([image(folder / p.get('file')) for p in manifest.findall('plate')],
            image(folder / manifest.find('unknown').get('file')))


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(tag, code, *command):
        result = subprocess.run(command, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
        log = result.stdout + result.stderr
        (out / f'{tag}.log').write_bytes(log)
        if result.returncode != code:
            raise SystemExit(f'FAIL {tag} exited {result.returncode}: {log[-1000:]!r}')

    page, pdf, folder = out / 'pictures.svg', out / 'pictures.pdf', out / 'samples'
    page.write_text(CHART, encoding='utf-8')
    run('pictures', 0, args.inkscape, page,
        f'--actions=export-dpi:96;export-ink-plates:{folder};export-filename:{pdf};export-do')
    planes, unknown = plates(folder, INKS, 'complete')
    assert unknown.size == (288, 96) and unknown.getbbox() is None
    run('pdf', 0, args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep', f'-r{96*SCALE}',
        f'-sOutputFile={out / "page.tif"}', pdf)
    printed = [image(out / f'page({name}).tif') for name in INKS]
    assert all(p.size == (288*SCALE, 96*SCALE) for p in printed)
    failures = []
    for y in range(96):
        for x in range(288):
            reading = [255 - p.getpixel((x, y)) for p in planes]
            target = [255 * v for v in expected(x, y)]
            proof = [255 - p.getpixel((x*SCALE + SCALE//2, y*SCALE + SCALE//2)) for p in printed]
            if any(abs(a - b) > .51 or abs(a - c) > 1 for a, b, c in zip(reading, target, proof)):
                failures.append(((x, y), reading, [round(v, 2) for v in target], proof))
    assert not failures, (len(failures), 'position, sampled, expected, PDF', failures[:5])
    print('PASS picture plates, crop, rotation, 16-bit colour and alpha against PDF')

    source, folder = out / 'refused.svg', out / 'refused'
    source.write_text(REFUSED, encoding='utf-8')
    run('refused', 1, args.inkscape, source, f'--actions=export-ink-plates:{folder}')
    planes, unknown = plates(folder, INKS[:4], 'partial')
    for i, label in enumerate(REFUSALS):
        x = 48*i + 8
        assert unknown.crop((x + 1, 9, x + 31, 23)).getextrema() == (255, 255), label
        assert [255 - p.getpixel((x + 4, 32)) for p in planes] == [0, 0, 0, 102], label
        unknown.paste(0, (x - 2, 6, x + 34, 26))
    assert not unknown.getbbox(), unknown.getbbox()
    print('PASS unsupported pictures exclude only their own regions')


if __name__ == '__main__':
    main()

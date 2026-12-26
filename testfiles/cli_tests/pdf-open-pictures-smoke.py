# SPDX-License-Identifier: GPL-2.0-or-later
"""Pictures of an opened PDF go back to print with the ink amounts they came with."""
import argparse
import base64
import io
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject, ByteStringObject, DecodedStreamObject, DictionaryObject, NameObject,
                           NumberObject, StreamObject)

DATA = Path(__file__).resolve().parents[1] / 'data/colors'
W, H = 8, 4
# Every ink on its own, mixes, paper and rich black: 32 pixels, no two alike.
INKS = bytes(v for i in range(W * H) for v in ((i * 8) % 256, (255 - i * 7) % 256, (i * 29) % 256, (i * 53) % 256))
GREY = bytes(i * 8 for i in range(W * H))


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', help='a regular expression selecting picture controls')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    press = (DATA / 'default_cmyk.icc').read_bytes()

    def make(name, data, space, bits=8, decode=None, filters=None, profile=None, palette=None, mask=False, key=None):
        w = PdfWriter()
        page = w.add_blank_page(200, 100)

        def stream(content, raw=False, **keys):
            s = StreamObject() if raw else DecodedStreamObject()
            if raw:
                s._data = content
            else:
                s.set_data(content)
            for key, value in keys.items():
                s[NameObject('/' + key)] = value
            return w._add_object(s)

        colour = NameObject(space)
        if profile:
            colour = ArrayObject([NameObject('/ICCBased'), stream(profile, N=NumberObject(4))])
        if palette:
            colour = ArrayObject([NameObject('/Indexed'), colour, NumberObject(len(palette) // 4 - 1),
                                  ByteStringObject(palette)])
        keys = dict(Type=NameObject('/XObject'), Subtype=NameObject('/Image'), Width=NumberObject(W),
                    Height=NumberObject(H), BitsPerComponent=NumberObject(bits), ColorSpace=colour)
        if decode:
            keys['Decode'] = ArrayObject(NumberObject(v) for v in decode)
        if key:
            keys['Mask'] = ArrayObject(NumberObject(v) for v in key)
        if filters:
            keys['Filter'] = NameObject(filters)
        if mask:
            keys['SMask'] = stream(bytes([0, 255] * (W * H // 2)), Type=NameObject('/XObject'), Subtype=NameObject('/Image'),
                                   Width=NumberObject(W), Height=NumberObject(H), BitsPerComponent=NumberObject(8),
                                   ColorSpace=NameObject('/DeviceGray'))
        page[NameObject('/Resources')] = DictionaryObject({NameObject('/XObject'): DictionaryObject(
            {NameObject('/Im0'): stream(data, raw=bool(filters), **keys)})})
        page[NameObject('/Contents')] = stream(b'160 0 0 80 20 10 cm /Im0 Do')
        w.write(out / (name + '.pdf'))

    jpeg = io.BytesIO()
    flat = Image.frombytes('CMYK', (W, H), bytes([40, 180, 90, 20]) * (W * H))
    flat.save(jpeg, 'JPEG', quality=100)
    flipped = bytes(255 - v for v in INKS)
    palette = INKS[:64]
    nibbles = bytes((i % 16) << 4 | (i + 5) % 16 for i in range(0, W * H, 2))
    looked_up = b''.join(palette[4 * n:4 * n + 4] for b in nibbles for n in (b >> 4, b & 15))
    bitmap = bytes(i * 37 % 256 for i in range(W * H // 8))
    # name: (make()'s arguments, the samples to find in the end, their space)
    cases = {
        'cmyk': (dict(data=INKS, space='/DeviceCMYK'), INKS, '/DeviceCMYK'),
        'cmyk-of-a-press': (dict(data=INKS, space='', profile=press), INKS, '/DeviceCMYK'),
        'cmyk-inverted': (dict(data=flipped, space='/DeviceCMYK', decode=[1, 0] * 4), INKS, '/DeviceCMYK'),
        'cmyk-palette': (dict(data=nibbles, space='/DeviceCMYK', bits=4, palette=palette), looked_up, '/DeviceCMYK'),
        'cmyk-jpeg': (dict(data=jpeg.getvalue(), space='/DeviceCMYK', filters='/DCTDecode', decode=[1, 0] * 4), None, '/DeviceCMYK'),
        'cmyk-soft-mask': (dict(data=INKS, space='/DeviceCMYK', mask=True), INKS, '/DeviceCMYK'),
        # Cut out: the pixels with 0 to 20 of cyan, the first three of 32.
        'cmyk-colour-key': (dict(data=INKS, space='/DeviceCMYK', key=[0, 20, 0, 255, 0, 255, 0, 255]), INKS, '/DeviceCMYK'),
        'grey-colour-key': (dict(data=GREY, space='/DeviceGray', key=[0, 20]), GREY, '/DeviceGray'),
        # The key is of the numbers in the file, before a palette or a Decode array.
        'bitmap-colour-key': (dict(data=bitmap, space='/DeviceGray', bits=1, key=[1, 1]), bytes(255 * (v >> s & 1) for v in bitmap for s in range(7, -1, -1)), '/DeviceGray'),
        'palette-colour-key': (dict(data=nibbles, space='/DeviceCMYK', bits=4, palette=palette, key=[3, 5]), looked_up, '/DeviceCMYK'),
        'inverted-colour-key': (dict(data=flipped, space='/DeviceCMYK', decode=[1, 0] * 4, key=[0, 20, 0, 255, 0, 255, 0, 255]), INKS, '/DeviceCMYK'),
        'rgb-colour-key': (dict(data=INKS[:W * H * 3], space='/DeviceRGB', key=[0, 20, 200, 255, 0, 255]), None, None),
        'grey': (dict(data=GREY, space='/DeviceGray'), GREY, '/DeviceGray'),
        'rgb': (dict(data=INKS[:W * H * 3], space='/DeviceRGB'), INKS[:W * H * 3], None),
        'cmyk-converted': (dict(data=INKS, space='/DeviceCMYK'), None, None),
    }

    def pictures(node, seen):
        for item in node.get('/Resources', {}).get('/XObject', {}).values():
            item = item.get_object()
            if item.get('/Subtype') == '/Image':
                seen.append(item)
            else:
                pictures(item, seen)
        return seen

    def check(item):
        name, (spec, expected, space) = item
        make(name, **spec)
        env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / ('profile-' + name)),
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

        def run(*command):
            r = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            if r.returncode:
                raise AssertionError(r.stderr.decode('utf-8', 'replace')[-600:])

        svg, again = out / (name + '.svg'), out / (name + '-again.pdf')
        options = ['--pdf-convert-colors'] if name.endswith('converted') else []
        run(args.inkscape, out / (name + '.pdf'), *options, f'--export-filename={svg}')
        run(args.inkscape, svg, f'--export-filename={again}')
        text = svg.read_text(encoding='utf-8')
        assert ('proof:samples=' in text) == bool(space), 'kept samples in the SVG'
        assert len(re.findall('<image', text)) == 1
        if spec.get('mask'):
            assert '<mask' not in text
            png = base64.b64decode(re.search(r'xlink:href="data:image/png;base64,([^"]*)"', text)[1])
            alpha = Image.open(io.BytesIO(png)).convert('RGBA').getchannel('A').tobytes()
            assert alpha == bytes([0, 255] * (W * H // 2)), 'straight coverage on screen'
        if spec.get('key'):
            n = 1 if spec.get('palette') else {'/DeviceCMYK': 4, '/DeviceGray': 1, '/DeviceRGB': 3}[spec['space']]
            bits = spec.get('bits', 8)
            numbers = [v >> s & (1 << bits) - 1 for v in spec['data'] for s in range(8 - bits, -1, -bits)]
            ranges = list(zip(spec['key'][::2], spec['key'][1::2]))
            inside = [all(a <= v <= b for v, (a, b) in zip(numbers[i * n:i * n + n], ranges)) for i in range(W * H)]
            png = base64.b64decode(re.search(r'xlink:href="data:image/png;base64,([^"]*)"', text)[1])
            alpha = Image.open(io.BytesIO(png)).convert('RGBA').getchannel('A').tobytes()
            assert alpha == bytes(0 if x else 255 for x in inside) and 0 < sum(inside) < W * H, ('cut out on screen', alpha.hex())
        found = pictures(PdfReader(again).pages[0], [])
        if (spec.get('key') or spec.get('mask')) and space:
            masks = [p['/SMask'].get_object().get_data() for p in found if '/SMask' in p]
            assert alpha in masks, 'cut out in print'
        if space:
            found = [p for p in found if p['/ColorSpace'] == space]
            assert found, 'the picture has another colour space'
            data = [p.get_data() for p in found]
            if expected:
                assert expected in data, ('other numbers', data[0][:24].hex(), expected[:24].hex())
            else: # a JPEG's flat colour, within its rounding
                assert all(abs(a - b) <= 2 for a, b in zip(data[0], bytes([40, 180, 90, 20]) * (W * H))), data[0][:8].hex()
        else:
            assert all(p['/ColorSpace'] != '/DeviceCMYK' for p in found)
        return name

    if args.only:
        cases = {name: spec for name, spec in cases.items() if re.search(args.only, name)}
        if not cases:
            parser.error('--only did not match any picture controls')
    failed = 0
    with ThreadPoolExecutor(4) as pool:
        jobs = {name: pool.submit(check, (name, case)) for name, case in cases.items()}
        for name, job in jobs.items():
            try:
                job.result()
                print('PASS', name)
            except Exception as error:
                failed += 1
                print('FAIL', name, type(error).__name__, str(error)[:500])
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()

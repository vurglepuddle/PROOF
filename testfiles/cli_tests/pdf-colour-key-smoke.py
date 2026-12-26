# SPDX-License-Identifier: GPL-2.0-or-later
"""Check colour-key transparency before Decode in the screen PNG and the painted PDF."""
import argparse
import base64
import io
import os
from pathlib import Path
import runpy
import struct
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject as A, DecodedStreamObject, DictionaryObject as D,
                           FloatObject as F, NameObject as N, NumberObject as I)

W, H = 8, 2


def generate(path):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    images, expected = D(), []

    def add(name, space, bits, samples, limits, *, invert=False, compressed=False, invalid=False):
        channels = {'/DeviceGray': 1, '/DeviceRGB': 3, '/DeviceCMYK': 4}[space]
        assert len(samples) == W * H * channels
        if bits == 16:
            raw = struct.pack(f'>{len(samples)}H', *samples)
        else:
            raw = bytes(int(''.join(f'{v:0{bits}b}' for v in samples[i:i + 8 // bits]), 2)
                        for i in range(0, len(samples), 8 // bits))
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): N(space),
                    N('/Width'): I(W), N('/Height'): I(H), N('/BitsPerComponent'): I(bits),
                    N('/Mask'): A([I(v) if isinstance(v, int) else F(v) for v in limits])})
        if invert:
            obj[N('/Decode')] = A([I(v) for v in [1, 0] * channels])
        obj.set_data(raw)
        images[N(f'/P{len(expected)}')] = writer._add_object(obj.flate_encode() if compressed else obj)

        def transparent(start):
            return not invalid and all(limits[2 * c] <= samples[start + c] <= limits[2 * c + 1]
                                       for c in range(channels))

        alpha = bytes(0 if transparent(i) else 255 for i in range(0, len(samples), channels))
        assert invalid or 0 < sum(alpha) < 255 * W * H
        # Keyed images keep the existing eight-bit colour path, including
        # the original straight ink under the pixels hidden by the key.
        colour = raw[::2] if bits == 16 else bytes(v * 255 // ((1 << bits) - 1) for v in samples)
        if invert:
            colour = bytes(255 - v for v in colour)
        expected.append((name, space, alpha, colour))

    words = (0x7fff, 0x8000, 0x8001, 0x8002, 0x8003, 0x80ff, 0x8100, 0x8002,
             0, 1, 0xfffe, 0xffff, 0x8002, 0x8001, 0x8000, 0x7fff)
    for model, n in (('Gray', 1), ('CMYK', 4), ('RGB', 3)):
        # The eighth pixel fails only on the low byte of a later component.
        values = [word if c == 0 else 0x22fe + int(i == 7 and c == n - 1)
                  for i, word in enumerate(words) for c in range(n)]
        add(model, '/Device' + model, 16, values, [0x8001, 0x8002] + [0x22fe, 0x22fe] * (n - 1),
            invert=True, compressed=n != 1)
    for value in (0, 65535):
        add(f'endpoint-{value}', '/DeviceGray', 16, words, [value, value], compressed=True)
    for bits in (1, 2, 4, 8):
        top = (1 << bits) - 1
        add(f'grey-{bits}', '/DeviceGray', bits, [0, top, top // 2, 1] * 4, [top, top])
    for name, bad in (('empty', []), ('short', [0]), ('extra', [0, 255, 0, 255]), ('real', [0, 254.5]),
                      ('negative', [-1, 255]), ('oversize', [0, 256]), ('reversed', [200, 4])):
        add(name, '/DeviceGray', 8, list(range(W * H)), bad, invalid=True)

    height = len(expected) * 20
    page = writer.add_blank_page(160, height)
    page[N('/Resources')] = D({N('/XObject'): images})
    content = DecodedStreamObject()
    content.set_data(''.join(f'q 160 0 0 20 0 {height - 20 * (i + 1)} cm /P{i} Do Q\n'
                             for i in range(len(expected))).encode('ascii'))
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)
    return expected


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir()
        env[key] = str(path)

    def export(src, dst):
        cmd = [args.inkscape.resolve(), out / src, '--export-filename=' + str(out / dst)]
        run = subprocess.run(cmd, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        run.check_returncode()

    expected = generate(out / 'keys.pdf')
    export('keys.pdf', 'working.svg')
    assert (out / 'working.svg.log').read_bytes().count(b'Ignoring invalid image color key') == 7
    nodes = ET.parse(out / 'working.svg').findall('.//{http://www.w3.org/2000/svg}image')
    assert len(nodes) == len(expected), len(nodes)
    for (name, _, alpha, _), node in zip(expected, nodes):
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
            seen = png.convert('RGBA').getchannel('A').tobytes()
        assert seen == alpha, (name, list(seen), list(alpha))
    print('PASS pre-Decode PNG masks at 1, 2, 4, 8 and 16 bits and seven invalid keys', flush=True)
    export('working.svg', 'print.pdf')
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(out / 'print.pdf')
    page = reader.pages[0]
    printed = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(printed) == len(expected), len(printed)
    for (name, space, alpha, colour), obj in zip(expected, printed):
        assert obj['/ColorSpace'] == space and obj['/BitsPerComponent'] == 8, name
        assert obj.get_data() == colour, (name, list(obj.get_data()), list(colour))
        seen = obj['/SMask'].get_data() if '/SMask' in obj else bytes([255] * W * H)
        assert seen == alpha, (name, list(seen), list(alpha))
    print('PASS all painted PDF colour planes and masks')


if __name__ == '__main__':
    main()

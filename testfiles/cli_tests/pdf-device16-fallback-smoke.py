# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare equivalent DeviceGray and DeviceCMYK rows on the eight-bit import fallback."""
import argparse
import base64
import io
import os
from pathlib import Path
import runpy
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject as A, DecodedStreamObject, DictionaryObject as D,
                           FloatObject as F, NameObject as N, NumberObject as I)

SAMPLES = '{urn:x-proof:document:1}samples'
CASES = [(channels, decode) for channels in (1, 4) for decode in ('plain', 'invert', 'scaled')]
W, H = 16, 4


def generate(path):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    height = 40 * len(CASES)
    page = writer.add_blank_page(160, height)
    objects, commands, references = D(), [], []
    for channels, kind in CASES:
        space = '/DeviceGray' if channels == 1 else '/DeviceCMYK'
        pairs = [(0, 1)] * channels
        if kind == 'invert':
            pairs = [(1, 0) if c % 2 == 0 else (0, 1) for c in range(channels)]
        if kind == 'scaled':
            pairs = [(.25, .75), (.75, .25), (.125, .875), (.625, .125)][:channels]
        raw = bytes((17 * x + 7 * y + 53 * c) % 256 for y in range(H) for x in range(W) for c in range(channels))
        references.append(bytes(round(255 * lo + v * (hi - lo))
                                for i, v in enumerate(raw) for lo, hi in [pairs[i % channels]]))
        for depth in (8, 16):
            row = len(commands)
            obj = DecodedStreamObject()
            obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): N(space),
                        N('/Width'): I(W), N('/Height'): I(H), N('/BitsPerComponent'): I(depth)})
            # Repeating each byte makes a word with exactly the same normalized value.
            obj.set_data(raw if depth == 8 else b''.join(bytes([v, v]) for v in raw))
            if kind != 'plain':
                obj[N('/Decode')] = A([F(v) for pair in pairs for v in pair])
            if kind != 'scaled':
                # A valid filter array stays outside the exact direct-Flate route.
                obj = obj.flate_encode()
                obj[N('/Filter')] = A([N('/FlateDecode')])
            objects[N(f'/P{row}')] = writer._add_object(obj)
            commands.append(f'q 160 0 0 20 0 {height - 20 * (row + 1)} cm /P{row} Do Q')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): objects})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)
    return references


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
        command = [args.inkscape.resolve(), out / src, '--export-filename=' + str(out / dst)]
        run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        run.check_returncode()

    refs = generate(out / 'pairs.pdf')
    export('pairs.pdf', 'working.svg')
    nodes = ET.parse(out / 'working.svg').findall('.//{http://www.w3.org/2000/svg}image')
    assert len(nodes) == 2 * len(CASES)
    retained, errors = [], []
    for i, ((channels, kind), expected) in enumerate(zip(CASES, refs)):
        previews = []
        for node in nodes[2 * i:2 * i + 2]:
            href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
            with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
                previews.append(png.convert('RGBA').tobytes())
            data = base64.b64decode(node.attrib[SAMPLES].split(',', 1)[1])
            with Image.open(io.BytesIO(data)) as im:
                assert im.tag_v2[258] == (8,) * channels and im.size == (W, H)
                retained.append(im.tobytes())
        assert previews[0] == previews[1], (channels, kind)
        reference, actual = retained[-2:]
        assert len(reference) == len(actual) == len(expected)
        assert max(abs(a - b) for a, b in zip(reference, expected)) <= 1
        errors.append(max(abs(a - b) for a, b in zip(reference, actual)))
        print('grey' if channels == 1 else 'CMYK', kind, 'maximum difference', errors[-1], flush=True)
    assert max(errors) == 0, errors

    export('working.svg', 'print.pdf')
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(out / 'print.pdf')
    page = reader.pages[0]
    printed = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(printed) == len(retained)
    for i, obj in enumerate(printed):
        assert obj['/ColorSpace'] == ('/DeviceGray' if CASES[i // 2][0] == 1 else '/DeviceCMYK')
        assert obj['/BitsPerComponent'] == 8 and obj.get_data() == retained[i]
    print('PASS all six equivalent eight-bit pairs in SVG and PDF')


if __name__ == '__main__':
    main()

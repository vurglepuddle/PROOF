# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify exact gray and CMYK samples with matching 16-bit PDF soft masks."""
import argparse
import base64
import io
import os
from pathlib import Path
import re
import runpy
import struct
import subprocess
from xml.etree import ElementTree as ET
import zlib

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject as A, BooleanObject as B, DecodedStreamObject,
                           DictionaryObject as D, NameObject as N, NumberObject as I)

W, H = 128, 24
LEVELS = (0, 1, 128, 129, 255, 256, 257, 0x1234, 0x7fff, 0x8000, 0x8080, 0x8081, 0xabcd, 0xfeff, 65534, 65535)
ROWS = ('gray', 'gray-flate', 'process', 'black-flate')
KEEP = ('gray-8-mask', 'gray-8-colour', 'gray-matte', 'gray-inverted', 'gray-nested', 'gray-size',
        'process-8-mask', 'process-8-colour', 'process-colour-smooth', 'process-mask-smooth', 'process-params',
        'gray-short', 'gray-extra', 'process-mask-short', 'process-mask-extra')
PROOF = '{urn:x-proof:document:1}'
NATIVE = '--export-extension=org.inkscape.output.ai.native'


def planes(name, editable=False):
    # Colour varies independently of coverage, including white, black and
    # adjacent values that differ only in the discarded low byte.
    indices = [(x // 8 + 3 * (y // 8)) % 16 for y in range(H) for x in range(W)]
    alpha = [LEVELS[i] for i in indices]
    gray = name.startswith('gray')
    black = name.startswith('black')
    n = 1 if gray else 4
    ink = [0 if black and c < 3 else LEVELS[(i + 5 * c + 7) % 16] for i in indices for c in range(n)]

    def plane(samples):
        if editable:
            return bytes((v + 128) // 257 for v in samples)
        return struct.pack(f'>{len(samples)}H', *samples)

    return n, plane(ink), plane(alpha)


def generate(path, rows):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W, H * len(rows))
    images = D()

    def stream(data, channels, depth=16, width=W):
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/Width'): I(width),
                    N('/Height'): I(H), N('/BitsPerComponent'): I(depth),
                    N('/ColorSpace'): N('/DeviceGray' if channels == 1 else '/DeviceCMYK')})
        obj.set_data(data if depth == 16 else data[::2])
        return obj

    for i, name in enumerate(rows):
        n, colour, alpha = planes(name)
        if name == 'gray-short':
            colour = colour[:-1]
        if name == 'gray-extra':
            colour += b'x'
        if name == 'process-mask-short':
            alpha = alpha[:-1]
        if name == 'process-mask-extra':
            alpha += b'x'
        obj = stream(colour, n, 8 if name.endswith('-8-colour') else 16)
        mask = stream(alpha, 1, 8 if name.endswith('-8-mask') else 16)
        if name.endswith('-flate'):
            obj[N('/Decode')] = A([I(0), I(1)] * n)
            mask[N('/Decode')] = A([I(0), I(1)])
            mask = mask.flate_encode()
        elif name == 'gray-matte':
            mask[N('/Matte')] = A([I(0)])
        elif name == 'gray-inverted':
            obj[N('/Decode')] = A([I(1), I(0)])
        elif name == 'gray-nested':
            mask[N('/SMask')] = writer._add_object(stream(alpha, 1))
        elif name == 'gray-size':
            mask = stream(alpha[:len(alpha) // 2], 1, width=W // 2)
        elif name.endswith('-smooth'):
            (mask if name.endswith('mask-smooth') else obj)[N('/Interpolate')] = B(True)
        elif name == 'process-params':
            mask = mask.flate_encode()
            mask[N('/DecodeParms')] = D({N('/Predictor'): I(1)})
        obj[N('/SMask')] = writer._add_object(mask)
        images[N(f'/P{i}')] = writer._add_object(obj.flate_encode() if name.endswith('-flate') else obj)
    content = DecodedStreamObject()
    content.set_data(''.join(f'q {W} 0 0 {H} 0 {H * (len(rows) - i - 1)} cm /P{i} Do Q\n'
                             for i in range(len(rows))).encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): images})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)


def check_svg(path):
    tree = ET.parse(path)
    nodes = tree.findall('.//{http://www.w3.org/2000/svg}image')
    assert len(nodes) == len(ROWS) and not tree.findall('.//{http://www.w3.org/2000/svg}mask')
    groups = {1: set(), 4: set()}
    for name, node in zip(ROWS, nodes):
        n, colour, alpha = planes(name)
        groups[n].add(node.attrib['id'])
        assert 'mask' not in node.attrib and node.attrib[PROOF + 'samples-for']
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
            assert png.convert('RGBA').getchannel('A').tobytes() == alpha[::2], name
        # Read both retained TIFF layouts independently of the editor.
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        assert data[:4] == b'II*\0'
        offset, = struct.unpack_from('<I', data, 4)
        count, = struct.unpack_from('<H', data, offset)
        tags = {tag: value for tag, _, _, value in
                (struct.unpack_from('<HHII', data, offset + 2 + 12 * j) for j in range(count))}
        assert (tags[256], tags[257], tags[262], tags[277], tags[338]) == (W, H, 1 if n == 1 else 5, n + 1, 2)
        assert tags[258] == 16 | (16 << 16) if n == 1 else struct.unpack_from('<5H', data, tags[258]) == (16,) * 5
        raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
        words = struct.unpack(f'<{W * H * (n + 1)}H', raw)
        assert words[n::n + 1] == struct.unpack(f'>{W * H}H', alpha), name
        assert tuple(v for k, v in enumerate(words) if k % (n + 1) != n) == struct.unpack(f'>{W * H * n}H', colour), name
    return groups


def check_pdf(path, editable=False):
    images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page = reader.pages[0]
    found = list(images(reader, page['/Contents'], page['/Resources']))
    assert len(found) == len(ROWS)
    for name, obj in zip(ROWS, found):
        n, colour, alpha = planes(name, editable)
        assert obj['/ColorSpace'] == ('/DeviceGray' if n == 1 else '/DeviceCMYK'), name
        mask = obj['/SMask']
        assert mask['/ColorSpace'] == '/DeviceGray'
        for image, data in ((obj, colour), (mask, alpha)):
            assert (image['/Width'], image['/Height'], image['/BitsPerComponent']) == (W, H, 8 if editable else 16)
            assert image.get_data() == data, (name, path)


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

    def export(src, dst, *options, refusal=None):
        cmd = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(cmd, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        log = (run.stdout + run.stderr).decode(errors='replace')
        if refusal:
            assert run.returncode and not (out / dst).exists() and refusal in log, log[-800:]
        else:
            run.check_returncode()
        return log

    generate(out / 'source.pdf', ROWS)
    export('source.pdf', 'working.svg')
    groups = check_svg(out / 'working.svg')
    export('working.svg', 'print.pdf')
    check_pdf(out / 'print.pdf')
    log = export('working.svg', 'native.ai', NATIVE)
    check_pdf(out / 'native.ai')
    for n, text in ((1, '16-bit to 8-bit grey'), (4, '16 to 8 bits per CMYK channel')):
        hits = re.findall(r'Warning \[([^\]]*)\]: Editable Illustrator pictures were reduced from ' + text, log)
        assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(groups[n]), log[-1000:]
    print('PASS exact 16-bit gray, CMYK, K-only and straight mask bytes in SVG and both PDF pages', flush=True)
    log = export('native.ai', 'reopened.svg')
    assert 'opens from its PDF page' not in log, log[-1000:]
    export('reopened.svg', 'reopened.pdf')
    check_pdf(out / 'reopened.pdf', editable=True)
    export('working.svg', 'old.ai', '--export-extension=org.inkscape.output.ai.legacy7',
           refusal='picture transparency (Illustrator 7)')
    print('PASS grouped warnings, native rounded colour and coverage, Illustrator 7 refusal', flush=True)
    generate(out / 'limits.pdf', KEEP)
    export('limits.pdf', 'separate.svg')
    nodes = ET.parse(out / 'separate.svg').findall('.//{http://www.w3.org/2000/svg}image')
    assert len([node for node in nodes if node.get('mask', '').startswith('url(#')]) == len(KEEP)
    export('separate.svg', 'limits.ai', NATIVE, refusal='pictures in opacity masks')
    print('PASS', len(KEEP), 'unsupported or malformed pairs stay separate and refuse native output')


if __name__ == '__main__':
    main()

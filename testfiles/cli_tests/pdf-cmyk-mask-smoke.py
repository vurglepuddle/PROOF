# SPDX-License-Identifier: GPL-2.0-or-later
"""Check straight DeviceCMYK plus matching grey coverage in SVG, PDF and native AI."""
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

W, H = 128, 32
PROOF = '{urn:x-proof:document:1}'
NATIVE = '--export-extension=org.inkscape.output.ai.native'
ROWS = ('process', 'black', 'wide1', 'wide2')
KEEP = ('size', 'matte', 'mask-decode', 'colour-decode', 'mask-smooth', 'colour-smooth',
        'colour-short', 'mask-extra', 'wide-mask', 'wide-colour', 'nested',
        'second-mask', 'decode-params', 'colour-extra', 'mask-short', 'invalid-interpolate')


def planes(name, editable=False):
    if name in ('wide1', 'wide2'):
        words = (258, 0x8081, 0, 0x4321) if name == 'wide1' else (0, 0, 0, 0xbabe)
        pixel = bytes((v + 128) // 257 for v in words) if editable else struct.pack('>4H', *words)
        return pixel * (W * H), b''
    # Retain the inks even where alpha is zero. The second picture has K alone.
    blocks = [x // 16 + 8 * (y // 16) for y in range(H) for x in range(W)]
    alpha = bytes((0, 1, 64, 127, 128, 200, 254, 255)[(b + b // 8) % 8] for b in blocks)
    ink = bytes(0 if name == 'black' and c < 3 else (41 + b * 13 + c * 59) % 256
                for b in blocks for c in range(4))
    return ink, alpha


def generate(path, rows):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W, H * len(rows))
    images = D()

    def stream(plane, space, depth, width=W):
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): N(space),
                    N('/Width'): I(width), N('/Height'): I(H), N('/BitsPerComponent'): I(depth)})
        obj.set_data(plane)
        return obj

    for i, name in enumerate(rows):
        colour, alpha = planes(name)
        if name == 'colour-short':
            colour = colour[:-1]
        elif name == 'colour-extra':
            colour += b'x'
        if name == 'wide-colour':
            colour = bytes(v for c in colour for v in (c, c))
        obj = stream(colour, '/DeviceCMYK', 16 if name in ('wide1', 'wide2', 'wide-colour') else 8)
        if alpha:
            if name == 'wide-mask':
                alpha = bytes(v for c in alpha for v in (c, c))
            elif name == 'mask-extra':
                alpha += b'x'
            elif name == 'mask-short':
                alpha = alpha[:-1]
            elif name == 'size':
                alpha = alpha[::2]
            mask = stream(alpha, '/DeviceGray', 16 if name == 'wide-mask' else 8, W // 2 if name == 'size' else W)
            if name == 'matte':
                mask[N('/Matte')] = A([I(0)] * 4)
            elif name == 'nested':
                mask[N('/SMask')] = writer._add_object(stream(alpha, '/DeviceGray', 8))
            elif name == 'second-mask':
                obj[N('/Mask')] = A([I(0), I(255)] * 4)
            elif name == 'decode-params':
                mask = mask.flate_encode()
                mask[N('/DecodeParms')] = D({N('/Predictor'): I(1)})
            elif name == 'invalid-interpolate':
                mask[N('/Interpolate')] = I(0)
            elif name in ('colour-smooth', 'mask-smooth'):
                (obj if name == 'colour-smooth' else mask)[N('/Interpolate')] = B(True)
            elif name == 'mask-decode':
                mask[N('/Decode')] = A([I(1), I(0)])
            elif name == 'colour-decode':
                obj[N('/Decode')] = A([I(v) for v in [0, 1] * 3 + [1, 0]])
            elif name == 'black':
                mask[N('/Decode')] = A([I(0), I(1)])
                obj[N('/Decode')] = A([I(0), I(1)] * 4)
            obj[N('/SMask')] = writer._add_object(mask.flate_encode() if name == 'black' else mask)
        images[N(f'/P{i}')] = writer._add_object(obj.flate_encode() if name == 'black' else obj)
    content = DecodedStreamObject()
    content.set_data(''.join(f'q {W} 0 0 {H} 0 {H * (len(rows) - i - 1)} cm /P{i} Do Q\n'
                             for i in range(len(rows))).encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): images})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)


def check_svg(path):
    tree = ET.parse(path)
    assert not tree.findall('.//{http://www.w3.org/2000/svg}mask')
    nodes = tree.findall('.//{http://www.w3.org/2000/svg}image')
    assert len(nodes) == len(ROWS)
    for name, node in zip(ROWS[:2], nodes):
        assert 'mask' not in node.attrib and node.attrib[PROOF + 'samples-for']
        colour, alpha = planes(name)
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
            assert png.convert('RGBA').getchannel('A').tobytes() == alpha, name
        # CMYK plus unassociated alpha is a five-sample TIFF.
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        assert data[:4] == b'II*\0'
        offset, = struct.unpack_from('<I', data, 4)
        count, = struct.unpack_from('<H', data, offset)
        tags = {tag: value for tag, _, _, value in
                (struct.unpack_from('<HHII', data, offset + 2 + 12 * j) for j in range(count))}
        assert (tags[256], tags[257], tags[262], tags[277], tags[332], tags[338]) == (W, H, 5, 5, 1, 2)
        assert struct.unpack_from('<5H', data, tags[258]) == (8,) * 5
        raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
        assert raw[4::5] == alpha and bytes(v for i, v in enumerate(raw) if i % 5 != 4) == colour, name
    return {node.attrib['id'] for node in nodes[2:]}


def check_pdf(path, editable=False):
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page = reader.pages[0]
    images = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(images) == len(ROWS)
    for name, obj in zip(ROWS, images):
        colour, alpha = planes(name, editable)
        assert obj['/ColorSpace'] == '/DeviceCMYK' and obj.get_data() == colour, (path, name)
        if alpha:
            mask = obj['/SMask']
            assert mask['/ColorSpace'] == '/DeviceGray' and mask.get_data() == alpha, (path, name)
        else:
            assert '/SMask' not in obj


def check_records(path, dll):
    private = PdfReader(path).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    data = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    header = b'%AI24_ZStandard_Data'
    assert data.startswith(header)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    records = subprocess.run([zstd, '-dc'], input=data[len(header):], timeout=30, capture_output=True, check=True).stdout
    assert records.count(b'/DeviceCMYK XN\n') == len(ROWS)
    found = list(re.finditer(rb' 8 4 ([01]) (18|2) 1 0 4 4 0 0\n%%BeginData: (\d+)\nXI\n', records))
    assert len(found) == len(ROWS)
    for name, item in zip(ROWS, found):
        colour, alpha = planes(name, editable=True)
        assert (int(item[1]), int(item[2])) == ((1, 18) if alpha else (0, 2))
        assert int(item[3]) == 3 + len(colour)
        assert records[item.end():].startswith(colour + alpha + b'\n%%EndData'), name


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
    affected = check_svg(out / 'working.svg')
    export('working.svg', 'print.pdf')
    check_pdf(out / 'print.pdf')
    print('PASS straight CMYK and K-only with zero and partial alpha in working SVG and PDF', flush=True)
    log = export('working.svg', 'native.ai', NATIVE)
    warnings = re.findall(r'Warning \[([^\]]*)\]: Editable Illustrator pictures were reduced from 16 to 8 bits', log)
    assert len(warnings) == 1 and set(warnings[0].split(', ')) == affected, log[-800:]
    check_pdf(out / 'native.ai')
    check_records(out / 'native.ai', args.dll_dir.resolve())
    log = export('native.ai', 'reopened.svg')
    assert 'opens from its PDF page' not in log, log[-800:]
    check_svg(out / 'reopened.svg')
    export('reopened.svg', 'reopened.pdf')
    check_pdf(out / 'reopened.pdf', editable=True)
    print('PASS separate XI ink and alpha, grouped warning only on wide pictures, native reopen and reprint', flush=True)
    export('working.svg', 'old.ai', '--export-extension=org.inkscape.output.ai.legacy7',
           refusal='picture transparency (Illustrator 7)')

    generate(out / 'unsupported.pdf', KEEP)
    export('unsupported.pdf', 'separate.svg')
    nodes = ET.parse(out / 'separate.svg').findall('.//{http://www.w3.org/2000/svg}image')
    masked = [node for node in nodes if node.get('mask', '').startswith('url(#')]
    assert len(masked) == len(KEEP), (len(masked), len(KEEP))
    export('separate.svg', 'unsupported.ai', NATIVE, refusal='pictures in opacity masks')
    print('PASS Illustrator 7 refusal and', len(KEEP), 'unsupported cases kept as masks with native refusal')


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Retain exact PDF DeviceGray words, and distinguish a native AI copy's eight-bit records."""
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

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject as A, DecodedStreamObject, DictionaryObject as D,
                           FloatObject as F, NameObject as N, NumberObject as I)

PROOF = '{urn:x-proof:document:1}'
LEVELS = (0, 1, 128, 129, 255, 256, 257, 0x3f80, 0x3f81, 0x7fff, 0x8000, 0x80ff, 0xabcd, 0xfeff, 65534, 65535)
W, H = 64, 4
RAMP = tuple(value for value in LEVELS for _ in range(4)) * H
# Shift each scanline so that smoothing the enlarged picture changes visible edges.
STEPPED = tuple(LEVELS[(x // 4 + 3 * y) % len(LEVELS)] for y in range(H) for x in range(W))
ROWS = ('raw', 'inverted-flate', 'black', 'eight')
HEIGHT = 20 * (len(ROWS) + 1)
WARNING = 'Editable Illustrator pictures were reduced from 16-bit to 8-bit grey.'


def expected(name, editable=False, ramp=RAMP):
    values = (0,) * (W * H) if name == 'black' else ramp
    if name == 'eight':
        return 8, bytes(v >> 8 for v in values)
    if editable:
        return 8, bytes((v + 128) // 257 for v in values)
    return 16, struct.pack(f'>{W * H}H', *values)


def generate(path, controls=False, pictures_only=False):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(320, HEIGHT)
    objects = D()
    commands = []
    for i, name in enumerate(('short', 'overlong', 'scaled') if controls else ROWS):
        depth, data = expected(name, ramp=STEPPED if pictures_only else RAMP)
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): N('/DeviceGray'),
                    N('/Width'): I(W), N('/Height'): I(H), N('/BitsPerComponent'): I(depth)})
        if name == 'inverted-flate':
            data = bytes(b ^ 255 for b in data)
            obj[N('/Decode')] = A([I(1), I(0)])
        elif name == 'short':
            data = data[:-1]
        elif name == 'overlong':
            data += b'x'
        elif name == 'scaled':
            obj[N('/Decode')] = A([F(.25), F(.75)])
        obj.set_data(data)
        if name == 'inverted-flate':
            obj = obj.flate_encode()
        objects[N(f'/P{i}')] = writer._add_object(obj)
        commands.append(f'q 320 0 0 20 0 {HEIGHT - 20 * (i + 1)} cm /P{i} Do Q')
    if not pictures_only:
        for i, v in enumerate(LEVELS):
            commands.append(f'0 0 0 {1 - (v >> 8) / 255:.8f} k {20 * i} 0 20 20 re f')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): objects})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)


def retained(node):
    assert node.get(PROOF + 'samples-for') and PROOF + 'calibrated-gray' not in node.attrib
    data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
    with Image.open(io.BytesIO(data)) as image:
        assert image.size == (W, H) and image.tag_v2[262] == 1
        depth, = image.tag_v2[258]
        assert image.mode in ('I;16', 'L')
        return depth, image.tobytes('raw', 'I;16B') if depth == 16 else image.tobytes()


def check_print(path, ramp=RAMP, editable=False, smooth=False):
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page = reader.pages[0]
    painted = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(painted) == len(ROWS), (path, len(painted))
    for name, image in zip(ROWS, painted):
        assert image['/ColorSpace'] == '/DeviceGray' and '/SMask' not in image
        assert image['/Interpolate'] == smooth
        assert list(image.get('/Decode', [0, 1])) == [0, 1]
        assert (image['/BitsPerComponent'], image.get_data()) == expected(name, editable, ramp), (path, name)


def interpolation_controls(out, export, images):
    generate(out / 'stepped.pdf', pictures_only=True)
    export('stepped.pdf', 'stepped.svg')
    xml = (out / 'stepped.svg').read_text(encoding='utf-8')
    assert xml.count('image-rendering:optimizeSpeed') == len(ROWS)
    (out / 'smooth.svg').write_text(xml.replace('image-rendering:optimizeSpeed', 'image-rendering:optimizeQuality'),
                                    encoding='utf-8')
    wanted = [expected(name, editable=True, ramp=STEPPED) for name in ROWS]
    for kind, src in (('nearest', 'stepped.svg'), ('eight', 'nearest-open.svg'), ('smooth', 'smooth.svg')):
        ai, dst = kind + '.ai', kind + '-open.svg'
        log = export(src, ai, '--export-extension=org.inkscape.output.ai.native')
        assert log.count(WARNING) == (0 if kind == 'eight' else 1), log[-1000:]
        check_print(out / ai, ramp=STEPPED, editable=kind == 'eight', smooth=kind == 'smooth')
        log = export(ai, dst)
        assert 'opens from its PDF page' not in log, log[-1000:]
        nodes = images(dst)
        assert [retained(node) for node in nodes] == wanted
        for node in nodes:
            assert PROOF + 'ink' not in node.attrib
            assert ('image-rendering:optimizeSpeed' in node.get('style', '')) == (kind != 'smooth')
        print('PASS enlarged unpainted DeviceGray native reopen', kind, flush=True)

    # Even an identity Decode is outside the exact writer layout. The page
    # draws as before but cannot supply a hint to the editable pictures.
    writer = PdfWriter(clone_from=out / 'nearest.ai')
    group, = writer.pages[0]['/Resources']['/XObject'].values()
    picture = next(iter(group.get_object()['/Resources']['/XObject'].values())).get_object()
    picture[N('/Decode')] = A([I(0), I(1)])
    writer.write(out / 'extra-decode.ai')
    log = export('extra-decode.ai', 'extra-decode.svg')
    assert 'opens from its PDF page: its own art draws differently' in log, log[-1000:]
    print('PASS explicit Decode leaves ordinary native comparison in force')


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--illustrator-copies', action='store_true')
    parser.add_argument('--interpolation-controls', action='store_true')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir()
        env[key] = str(path)

    def export(src, dst, *options):
        command = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        run.check_returncode()
        return (run.stdout + run.stderr).decode(errors='replace')

    def images(path):
        return ET.parse(out / path).findall('.//{http://www.w3.org/2000/svg}image')

    if args.interpolation_controls:
        interpolation_controls(out, export, images)
        if not args.illustrator_copies:
            return

    generate(out / 'source.pdf')
    export('source.pdf', 'working.svg')
    nodes = images('working.svg')
    assert len(nodes) == len(ROWS), len(nodes)
    planes = [retained(node) for node in nodes]
    print('Working SVG bits per sample', [depth for depth, _ in planes], flush=True)
    for name, plane in zip(ROWS, planes):
        assert plane == expected(name), name
    assert WARNING not in export('working.svg', 'print.pdf')
    check_print(out / 'print.pdf')
    export('print.pdf', 'roundtrip.svg')
    assert [retained(node) for node in images('roundtrip.svg')] == planes
    print('PASS exact low bits, invert, black-only and 8-bit control in working SVG and reopened PDF')

    export('working.svg', 'preview.png', '--export-dpi=144', '--export-background=white')
    with Image.open(out / 'preview.png') as preview:
        rgb = preview.convert('RGB')
    assert rgb.size == (640, 2 * HEIGHT)
    for row, name in enumerate(ROWS):
        for i in range(16):
            reference = rgb.getpixel((20 if name == 'black' else 20 + 40 * i, 2 * HEIGHT - 20))
            actual = rgb.getpixel((20 + 40 * i, 20 + 40 * row))
            assert max(abs(a - b) for a, b in zip(reference, actual)) <= 1, (name, i, actual, reference)
    print('PASS CMYK preview against process black')

    generate(out / 'controls.pdf', controls=True)
    export('controls.pdf', 'controls.svg')
    controls = images('controls.svg')
    assert len(controls) == 3 and all(retained(node)[0] == 8 for node in controls)
    print('PASS short, overlong and scaled Decode remain on the ordinary import path')

    if args.illustrator_copies:
        affected = {node.attrib['id'] for node, (depth, _) in zip(nodes, planes) if depth == 16}
        for route in ('native', 'legacy7'):
            ai = route + '.ai'
            log = export('working.svg', ai, '--export-extension=org.inkscape.output.ai.' + route)
            hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(WARNING), log)
            assert len(hits) == 1 and set(hits[0].split(', ')) == affected, log[-1000:]
            if route == 'native':
                check_print(out / ai)
                log = export(ai, 'reopened.svg')
                assert 'opens from its PDF page' not in log, log[-1000:]
                records = [retained(node) for node in images('reopened.svg')]
            else:
                data = (out / ai).read_bytes().replace(b'\r\n', b'\n')
                records = [(8, bytes.fromhex(block.replace(b'%', b'').decode('ascii')))
                           for block in re.findall(rb'\nXI\n((?:%[0-9A-F]+\n)+)%%EndData', data)]
            assert records == [expected(name, editable=True) for name in ROWS], route
            print('PASS', route, 'one warning for three pictures and exact rounded editable samples')


if __name__ == '__main__':
    main()

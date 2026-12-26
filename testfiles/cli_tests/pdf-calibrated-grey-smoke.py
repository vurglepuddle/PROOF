# SPDX-License-Identifier: GPL-2.0-or-later
"""Check calibration in a working SVG and the exact levels and warnings of print copies."""
import argparse
import base64
import io
import os
from pathlib import Path
import re
import runpy
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject as A, ByteStringObject, ContentStream, DecodedStreamObject, DictionaryObject as D,
                           FloatObject as F, NameObject as N, NumberObject as I)

PROOF = '{urn:x-proof:document:1}'
ROWS = ('device', 'icc', 'cal', 'index-icc', 'index-cal', 'broken-icc')
CALIBRATED = {'icc', 'cal', 'index-icc', 'index-cal'}
GREYS = bytes(i * 17 for i in range(16))
HEIGHT = (len(ROWS) + 1) * 20


def pixels(values):
    return b''.join(bytes([v]) * 4 for v in values) * 4


def generate(path, profile):
    writer = PdfWriter()
    page = writer.add_blank_page(320, HEIGHT)

    def stream(data, **attributes):
        obj = DecodedStreamObject()
        obj.set_data(data)
        for key, value in attributes.items():
            obj[N('/' + key)] = value
        return writer._add_object(obj)

    def icc(data):
        return A([N('/ICCBased'), stream(data, N=I(1), Alternate=N('/DeviceGray'))])

    def indexed(space):
        return A([N('/Indexed'), space, I(15), ByteStringObject(GREYS)])

    gray = N('/DeviceGray')
    managed = icc(profile)
    calibrated = A([N('/CalGray'), D({N('/WhitePoint'): A([F(.9642), F(1), F(.8249)]), N('/Gamma'): F(1)})])
    # A malformed one-component profile must not turn an uncalibrated fallback into a calibrated preview.
    spaces = [gray, managed, calibrated, indexed(managed), indexed(calibrated), icc(b'no profile')]
    objects = D()
    commands = []
    for row, (label, space) in enumerate(zip(ROWS, spaces)):
        data = pixels(range(16) if label.startswith('index-') else GREYS)
        objects[N(f'/P{row}')] = stream(data, Type=N('/XObject'), Subtype=N('/Image'),
                                       ColorSpace=space, Width=I(64), Height=I(4), BitsPerComponent=I(8))
        commands.append(f'q 320 0 0 20 0 {HEIGHT - 20 * (row + 1)} cm /P{row} Do Q')
    # These CMYK squares both select a document press and provide the expected K appearance.
    for x, value in enumerate(GREYS):
        commands.append(f'0 0 0 {1 - value / 255:.8f} k {20 * x} 0 20 20 re f')
    page[N('/Resources')] = D({N('/XObject'): objects})
    page[N('/Contents')] = stream(('\n'.join(commands) + '\n').encode('ascii'))
    writer.write(path)


def read_page(png):
    with Image.open(png) as im:
        rgb = im.convert('RGB')
    assert rgb.size == (640, 2 * HEIGHT), rgb.size
    return [[rgb.getpixel((20 + 40 * x, 20 + 40 * y)) for x in range(16)] for y in range(len(ROWS) + 1)]


def maximum(a, b):
    return max(abs(x - y) for left, right in zip(a, b) for x, y in zip(left, right))


def pdf_images(reader, contents, resources):
    # Count placements. A writer may reuse one object for several identical
    # images, and an unused entry in Resources does not prove it was painted.
    for operands, operation in ContentStream(contents, reader).operations:
        if operation != b'Do':
            continue
        obj = resources['/XObject'][operands[0]]
        if obj['/Subtype'] == '/Image':
            yield obj
        elif obj['/Subtype'] == '/Form':
            yield from pdf_images(reader, obj, obj.get('/Resources', resources).get_object())


def check_print(path):
    reader = PdfReader(path)
    page = reader.pages[0]
    printed = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(printed) == len(ROWS), (path, len(printed))
    assert all(z['/ColorSpace'] == '/DeviceGray' and z.get_data() == pixels(GREYS) for z in printed), path


def check_warning(log, expected):
    hits = re.findall(r'Warning \[([^\]]*)\]: Grey levels were kept without their calibration\.', log)
    assert len(hits) == 1, log[-1000:]
    assert set(hits[0].split(', ')) == expected, (hits, expected)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'pdftoppm', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--profile-helper', type=Path,
                        default=Path(__file__).with_name('pdf-picture-profiles-smoke.py'))
    parser.add_argument('--illustrator-copies', action='store_true',
                        help='also check native and Illustrator 7 output and a native reopen')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    dll = args.dll_dir.resolve()
    exe = args.inkscape.resolve()
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(dll) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir()
        env[key] = str(path)

    def run(name, *command):
        result = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
        (out / (name + '.log')).write_bytes(result.stdout + result.stderr)
        result.check_returncode()
        return (result.stdout + result.stderr).decode(errors='replace')

    profile = runpy.run_path(str(args.profile_helper.resolve()))['profiles'](dll / 'liblcms2-2.dll')[1]
    source = out / 'source.pdf'
    svg = out / 'imported.svg'
    generate(source, profile)
    run('reference', args.pdftoppm.resolve(), '-singlefile', '-r', '144', '-png', source, out / 'target')
    run('open', exe, source, '--export-filename=' + str(svg))
    root = ET.parse(svg).getroot()
    assert root.get(PROOF + 'color-mode') == 'CMYK'
    images = root.findall('.//{http://www.w3.org/2000/svg}image')
    assert len(images) == len(ROWS), len(images)
    run('canvas', exe, svg, '--export-dpi=144', '--export-background=white', '--export-filename=' + str(out / 'page.png'))
    affected = {node.attrib['id'] for name, node in zip(ROWS, images) if name in CALIBRATED}
    pdf = out / 'printed.pdf'
    check_warning(run('publish', exe, svg, '--export-filename=' + str(pdf)), affected)
    target = read_page(out / 'target.png')
    canvas = read_page(out / 'page.png')
    for index, (name, node) in enumerate(zip(ROWS, images)):
        marker = node.get(PROOF + 'calibrated-gray')
        binding = node.get(PROOF + 'samples-for')
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        with Image.open(io.BytesIO(data)) as retained:
            assert retained.mode == 'L' and retained.tobytes() == pixels(GREYS), name
            embedded = retained.info.get('icc_profile')
            assert embedded == (profile if name in ('icc', 'index-icc') else None), name
        expected = target[index] if name in CALIBRATED else canvas[-1]
        error = maximum(canvas[index], expected)
        print(name, 'marker', bool(marker), 'maximum error', error, flush=True)
        assert binding and marker == (binding if name in CALIBRATED else None), name
        assert error <= 1, (name, error)
        if name in CALIBRATED:
            assert maximum(target[index], canvas[-1]) > 8, 'control does not distinguish preview paths'
    check_print(pdf)
    run('printed-preview', args.pdftoppm.resolve(), '-singlefile', '-scale-to-x', '640',
        '-scale-to-y', str(2 * HEIGHT), '-png', pdf, out / 'printed')
    printed = read_page(out / 'printed.png')
    # Prove this fixture can distinguish losing calibration from losing image data.
    assert all(maximum(row, printed[0]) <= 1 for row in printed[1:-1])
    difference = max(maximum(target[i], printed[i]) for i, name in enumerate(ROWS) if name in CALIBRATED)
    assert difference > 8, difference
    print('PASS original ICC bytes, calibrated previews, exact grey levels, one warning. Maximum change', difference)
    if args.illustrator_copies:
        for route in ('native', 'legacy7'):
            ai = out / f'{route}.ai'
            check_warning(run(route, exe, svg, '--export-extension=org.inkscape.output.ai.' + route,
                              '--export-filename=' + str(ai)), affected)
            if route == 'native':
                check_print(ai)
                reopened = out / 'reopened.svg'
                log = run('reopen', exe, ai, '--export-filename=' + str(reopened))
                assert 'opens from its PDF page' not in log, log[-1000:]
                saved = ET.parse(reopened).findall('.//{http://www.w3.org/2000/svg}image')
                assert len(saved) == len(ROWS), len(saved)
                for node in saved:
                    assert PROOF + 'calibrated-gray' not in node.attrib
                    data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
                    with Image.open(io.BytesIO(data)) as retained:
                        assert retained.mode == 'L' and retained.tobytes() == pixels(GREYS)
                        assert not retained.info.get('icc_profile')
            print('PASS', route, 'one grouped warning for the four calibrated pictures')


if __name__ == '__main__':
    main()

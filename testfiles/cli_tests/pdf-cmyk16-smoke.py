# SPDX-License-Identifier: GPL-2.0-or-later
"""Check all four 16-bit process plates from PDF through SVG and print copies."""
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
from pypdf.generic import (ArrayObject as A, BooleanObject, DecodedStreamObject, DictionaryObject as D, FloatObject as F,
                           NameObject as N, NumberObject as I)

PROOF = '{urn:x-proof:document:1}'
LEVELS = (0, 1, 127, 128, 129, 255, 256, 257, 0x3f80, 0x3f81, 0x7fff, 0x8000, 0x8123, 0xabcd, 65534, 65535)
W, H = 16, 4
ROWS = ('raw', 'invert-cy', 'black', 'eight')
WARNING = 'Editable Illustrator pictures were reduced from 16 to 8 bits per CMYK channel.'


def samples(name, editable=False, invert=False):
    # A different pattern on every channel and scanline exposes row strides
    # and channel swaps. The black-only row must never pick up CMY.
    words = tuple(LEVELS[(x + 3 * c + y) % len(LEVELS)] if name != 'black' or c == 3 else 0
                  for y in range(H) for x in range(W) for c in range(4))
    if name == 'eight':
        return 8, bytes(v >> 8 for v in words)
    if editable:
        return 8, bytes((v + 128) // 257 for v in words)
    if invert:
        words = tuple(v ^ 65535 if i % 2 == 0 else v for i, v in enumerate(words))
    return 16, struct.pack(f'>{len(words)}H', *words)


def generate(path):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(160, 20 * len(ROWS))
    images, commands = D(), []
    for row, name in enumerate(ROWS):
        depth, data = samples(name, invert=name == 'invert-cy')
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): N('/DeviceCMYK'),
                    N('/Width'): I(W), N('/Height'): I(H), N('/BitsPerComponent'): I(depth)})
        obj.set_data(data)
        if name == 'invert-cy':
            obj[N('/Decode')] = A([I(v) for v in (1, 0, 0, 1, 1, 0, 0, 1)])
            obj = obj.flate_encode()
        images[N(f'/P{row}')] = writer._add_object(obj)
        commands.append(f'q 160 0 0 20 0 {20 * (len(ROWS) - row - 1)} cm /P{row} Do Q')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): images})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)


def retained(node):
    # Pillow presents CMYK TIFFs as eight bits. Read the generated strip
    # directly so that a truncated low byte cannot pass unnoticed.
    assert node.get(PROOF + 'samples-for') and PROOF + 'ink' not in node.attrib
    data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
    assert data[:4] == b'II*\0'
    offset, = struct.unpack_from('<I', data, 4)
    count, = struct.unpack_from('<H', data, offset)
    tags = {tag: value for tag, _, _, value in
            (struct.unpack_from('<HHII', data, offset + 2 + 12 * j) for j in range(count))}
    assert (tags[256], tags[257], tags[259], tags[262], tags[277], tags[332]) == (W, H, 8, 5, 4, 1)
    bits = struct.unpack_from('<4H', data, tags[258])
    assert len(set(bits)) == 1 and bits[0] in (8, 16)
    raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
    if bits[0] == 16:
        words = struct.unpack(f'<{W * H * 4}H', raw)
        raw = struct.pack(f'>{len(words)}H', *words)
    return bits[0], raw


def check_pdf(path, smooth=False, editable=False, expected=None):
    if expected is None:
        expected = [(name, samples(name, editable=editable)) for name in ROWS]
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page = reader.pages[0]
    printed = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(printed) == len(expected), (path, len(printed))
    for (name, wanted), obj in zip(expected, printed):
        assert obj['/ColorSpace'] == '/DeviceCMYK' and '/SMask' not in obj
        assert obj['/Interpolate'] == smooth
        assert list(obj.get('/Decode', [0, 1] * 4)) == [0, 1] * 4
        assert (obj['/BitsPerComponent'], obj.get_data()) == wanted, (path, name)


def icc_pictures(out, export, images):
    # The same bundled press used by pdf-open-pictures-smoke.py. Neither
    # the installed editor nor CI needs a machine-wide CMYK profile.
    press = (Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc').read_bytes()
    assert press[12:20] == b'prtrCMYK' and press[36:40] == b'acsp' and int.from_bytes(press[:4], 'big') == len(press)
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'

    def space(profile):
        stream = DecodedStreamObject()
        stream.update({N('/N'): I(4), N('/Alternate'): N('/DeviceCMYK')})
        stream.set_data(profile)
        return A([N('/ICCBased'), writer._add_object(stream)])

    managed, broken = space(press), space(b'not a profile')
    cases = ('raw', 'invert-cy', 'invert-mk', 'black', 'scaled', 'broken')
    height = 40 * len(cases)
    page = writer.add_blank_page(160, height)
    objects, commands, references = D(), [], []
    for name in cases:
        # Encode inverted components backwards so the press amounts should
        # agree exactly across all three versions of the coloured ramp.
        invert = {'invert-cy': (0, 2), 'invert-mk': (1, 3)}.get(name, ())
        decode = [(1, 0) if c in invert else (0, 1) for c in range(4)]
        if name == 'scaled':
            decode = [(.25, .75), (.75, .25), (.125, .875), (.625, .125)]
        raw = samples(name)[1]
        encoded = bytes(v ^ 255 if i // 2 % 4 in invert else v for i, v in enumerate(raw))
        references.append(bytes(round(255 * low + v * (high - low))
                                for i, v in enumerate(encoded[::2]) for low, high in [decode[i % 4]]))
        for bits in (8, 16):
            row = len(commands)
            obj = DecodedStreamObject()
            obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/Width'): I(W),
                        N('/Height'): I(H), N('/BitsPerComponent'): I(bits),
                        N('/ColorSpace'): broken if name == 'broken' else managed})
            obj.set_data(encoded if bits == 16 else encoded[::2])
            if invert or name == 'scaled':
                obj[N('/Decode')] = A(F(v) for pair in decode for v in pair)
            if invert or name == 'broken':
                obj = obj.flate_encode()
            if name == 'broken':
                # A filter array keeps this on the reduced path even if
                # Poppler substitutes DeviceCMYK for the broken ICC space.
                obj[N('/Filter')] = A([N('/FlateDecode')])
            objects[N(f'/P{row}')] = writer._add_object(obj)
            commands.append(f'q 160 0 0 20 0 {height - 20 * (row + 1)} cm /P{row} Do Q')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): objects})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(out / 'source.pdf')
    export('source.pdf', 'working.svg')
    nodes = images('working.svg')
    assert len(nodes) == 2 * len(cases), len(nodes)
    expected, affected, errors = [], [], []
    for i, name in enumerate(cases):
        reference, high = nodes[2 * i:2 * i + 2]
        control = retained(reference)
        assert control[0] == 8 and len(control[1]) == W * H * 4
        assert max(abs(x - y) for x, y in zip(control[1], references[i])) <= (1 if name == 'scaled' else 0)
        actual = retained(high)
        wanted = control if name in ('scaled', 'broken') else samples(name)
        if wanted[0] == 16:
            affected.append(high.attrib['id'])
        expected.extend([(name + '-8', control), (name + '-16', wanted)])
        levels = actual[1][::actual[0] // 8]
        difference = max(abs(x - y) for x, y in zip(control[1], levels))
        print(name, 'retained bits', actual[0], 'maximum high-byte error', difference, flush=True)
        if actual != wanted:
            errors.append((name, actual[0], actual[1][:16].hex(), wanted[0], wanted[1][:16].hex()))
    assert not errors, errors

    assert WARNING not in export('working.svg', 'print.pdf')
    check_pdf(out / 'print.pdf', expected=expected)
    log = export('working.svg', 'native.ai', '--export-extension=org.inkscape.output.ai.native')
    hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(WARNING), log)
    assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(affected), log[-1000:]
    check_pdf(out / 'native.ai', expected=expected)
    print('PASS ICCBased CMYK to DeviceCMYK in PDF and AI, both directions, K only and paired 8-bit fallbacks')


def private_records(path, dll):
    # Inspect the editable rasters independently of the reader's page comparison.
    private = PdfReader(path).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    header = b'%AI24_ZStandard_Data'
    assert packed.startswith(header)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    data = subprocess.run([zstd, '-d', '-c'], input=packed[len(header):], timeout=30,
                          capture_output=True, check=True).stdout
    assert data.count(b'/DeviceCMYK XN\n') == len(ROWS)
    record = rb' 8 4 0 2 1 0 4 4 0 0\n%%BeginData: (\d+)\nXI\n'
    return [(8, data[m.end():m.end() + int(m[1]) - 3]) for m in re.finditer(record, data)]


def interpolation_controls(out, dll, export):
    # Every case starts with the same enlarged picture. Without a complete
    # uniform match the smoother native drawing still fails the page check.
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')

    def codec(data, *options):
        return subprocess.run([zstd, '-c', *options], input=data, timeout=30, capture_output=True, check=True).stdout

    for case in ('mixed', 'missing', 'malformed', 'external', 'offboard', 'sample', 'moved'):
        writer = PdfWriter(clone_from=out / 'native.ai')
        page = writer.pages[0]
        group, = page['/Resources']['/XObject'].values()
        images = group.get_object()['/Resources']['/XObject']
        first, second, *_ = (images[k] for k in sorted(images, key=lambda k: int(k[6:])))
        assert first.get_data() == second.get_data()
        if case == 'mixed':
            second[N('/Interpolate')] = BooleanObject(True)
        elif case == 'missing':
            del second['/Interpolate']
        elif case == 'malformed':
            second[N('/Interpolate')] = I(0)
        else:
            private = page['/PieceInfo']['/Illustrator']['/Private']
            assert private['/NumBlock'] == 1
            block = private['/AIPrivateData1']
            header = b'%AI24_ZStandard_Data'
            assert block.get_data().startswith(header)
            records = codec(block.get_data()[len(header):], '-d')
            if case == 'external':
                changed = records.replace(b'%%Creator: PROOF\n', b'%%Creator: OTHER\n', 1)
            elif case == 'sample':
                pos = records.index(b'\nXI\n') + 4
                changed = records[:pos] + bytes([records[pos] ^ 1]) + records[pos + 1:]
            else:
                raster = re.search(rb'%AI5_File:\n%AI5_BeginRaster\n.*?%AI5_EndRaster\nN\n', records, re.S)[0]
                moved = raster.replace(b' 0 0 ]', b' 800 0 ]', 2)
                assert moved != raster
                # An extra, identical off-board placement must prevent matching.
                # Moving the first instead preserves all matched samples. The
                # normal page comparison must still reject the missing row.
                changed = records.replace(raster, raster + moved if case == 'offboard' else moved, 1)
            assert changed != records
            block.set_data(header + codec(changed))
        writer.write(out / (case + '.ai'))
        log = export(case + '.ai', case + '.svg')
        assert 'opens from its PDF page: its own art draws differently' in log, (case, log[-1000:])
        print('PASS comparison fallback', case, flush=True)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--illustrator-copies', action='store_true')
    parser.add_argument('--interpolation-controls', action='store_true')
    parser.add_argument('--no-press', action='store_true', help='test DeviceCMYK without an installed working press')
    parser.add_argument('--only-icc', action='store_true', help='only paired 8/16-bit ICCBased CMYK import and reprint')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir()
        env[key] = str(path)
    if args.no_press:
        # Suppress discovery of a machine-wide press only in this test's
        # fresh profile, so this is reproducible on a prepress workstation.
        (Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml').write_text(
            '<inkscape><group id="options"><group id="workingcolors" cmyk="proof-test-no-press.icc"/>'
            '</group></inkscape>', encoding='utf-8')

    def export(src, dst, *options):
        command = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        run.check_returncode()
        return (run.stdout + run.stderr).decode(errors='replace')

    def images(src):
        tree = ET.parse(out / src)
        if args.no_press:
            assert not tree.findall('.//{http://www.w3.org/2000/svg}color-profile'), src
        return tree.findall('.//{http://www.w3.org/2000/svg}image')

    if args.only_icc:
        icc_pictures(out, export, images)
        return

    generate(out / 'source.pdf')
    export('source.pdf', 'working.svg')
    nodes = images('working.svg')
    assert len(nodes) == len(ROWS), len(nodes)
    previews = []
    for name, node in zip(ROWS, nodes):
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
            previews.append(png.convert('RGB').tobytes())
        plane = retained(node)
        print(name, 'bits per channel', plane[0], flush=True)
        assert plane == samples(name), name
    assert previews[0] == previews[1] == previews[3] and len(set(previews[0])) > 12
    assert WARNING not in export('working.svg', 'print.pdf')
    check_pdf(out / 'print.pdf')
    export('print.pdf', 'roundtrip.svg')
    assert [retained(node) for node in images('roundtrip.svg')] == [samples(name) for name in ROWS]
    print('PASS exact 16-bit CMYK, independent C/Y inversion, black-only and 8-bit control in SVG, PDF and reopen')

    if args.illustrator_copies or args.interpolation_controls:
        affected = {node.attrib['id'] for name, node in zip(ROWS, nodes) if name != 'eight'}
        wanted = [samples(name, editable=True) for name in ROWS]

        def check_working_preview(ai, nodes):
            # The temporary comparison uses Poppler, but the editable
            # picture must still have the unprofiled XI preview.
            if not args.no_press:
                return
            assert not PdfReader(out / ai).trailer['/Root'].get('/OutputIntents'), ai
            for node, (_, data) in zip(nodes, wanted):
                href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
                expected = bytes(round((255 - value) * (255 - data[i | 3]) / 255)
                                 for i, value in enumerate(data) if i % 4 != 3)
                with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
                    assert png.convert('RGB').tobytes() == expected, (ai, node.attrib['id'])
                    assert png.convert('RGBA').getchannel('A').getextrema() == (255, 255)

        for route in ('native', 'legacy7'):
            ai = route + '.ai'
            log = export('working.svg', ai, '--export-extension=org.inkscape.output.ai.' + route)
            hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(WARNING), log)
            assert len(hits) == 1 and set(hits[0].split(', ')) == affected, log[-1000:]
            if route == 'native':
                check_pdf(out / ai)
                records = private_records(out / ai, args.dll_dir.resolve())
            else:
                data = (out / ai).read_bytes().replace(b'\r\n', b'\n')
                records = [(8, bytes.fromhex(block.replace(b'%', b'').decode('ascii')))
                           for block in re.findall(rb'\nXI\n((?:%[0-9A-F]+\n)+)%%EndData', data)]
            assert records == wanted, route
            print('PASS', route, 'one grouped warning and exact rounded CMYK samples')

        # Native XI records are eight bits and have no interpolation hint.
        # The nearest-neighbour PDF page must match every enlarged placement,
        # both before and after saving the editable eight-bit records again.
        for name in ('native', 'native8'):
            if name == 'native8':
                export('native.svg', 'native8.ai', '--export-extension=org.inkscape.output.ai.native')
                check_pdf(out / 'native8.ai', editable=True)
            log = export(name + '.ai', name + '.svg')
            assert 'opens from its PDF page' not in log, log[-1000:]
            reopened = images(name + '.svg')
            assert [retained(node) for node in reopened] == wanted
            check_working_preview(name + '.ai', reopened)
            assert all('image-rendering:optimizeSpeed' in node.get('style', '') for node in reopened)
            print('PASS nearest-neighbour native reopen', name, flush=True)

        xml = (out / 'working.svg').read_text(encoding='utf-8')
        assert xml.count('image-rendering:optimizeSpeed') == len(ROWS)
        (out / 'smooth.svg').write_text(xml.replace('image-rendering:optimizeSpeed', 'image-rendering:optimizeQuality'),
                                        encoding='utf-8')
        export('smooth.svg', 'smooth.ai', '--export-extension=org.inkscape.output.ai.native')
        check_pdf(out / 'smooth.ai', smooth=True)
        assert private_records(out / 'smooth.ai', args.dll_dir.resolve()) == wanted
        log = export('smooth.ai', 'reopened.svg')
        assert 'opens from its PDF page' not in log, log[-1000:]
        assert [retained(node) for node in images('reopened.svg')] == wanted
        check_working_preview('smooth.ai', images('reopened.svg'))
        assert all('optimizeSpeed' not in node.get('style', '') for node in images('reopened.svg'))
        print('PASS native reopen of smooth CMYK copy and exact rounded channels')
        if args.interpolation_controls:
            interpolation_controls(out, args.dll_dir.resolve(), export)


if __name__ == '__main__':
    main()

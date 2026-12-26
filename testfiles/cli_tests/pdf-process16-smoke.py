# SPDX-License-Identifier: GPL-2.0-or-later
"""One process ink in a 16-bit PDF Separation must retain its own levels, not become a spot."""
import argparse
import base64
import hashlib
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
from pypdf.generic import (ArrayObject as A, DecodedStreamObject, DictionaryObject as D,
                           FloatObject as F, NameObject as N, NumberObject as I)

SPOT = runpy.run_path(str(Path(__file__).with_name('pdf-spot16-smoke.py')))
WORDS, PROOF = SPOT['WORDS'], SPOT['PROOF']
W = len(WORDS)
PLATES = ('Cyan', 'Magenta', 'Yellow', 'Black')
ROWS = [(p, mode, bits) for p in range(4) for mode in ('normal', 'reverse') for bits in (16, 8)]
FUNCTIONS = ('power', 'range', 'offset', 'wrong-target')
LIMITS = [(p, mode, 16) for p in (0, 3) for mode in ('key', 'scaled')]
LIMITS += [(p, mode, 16) for p, mode in enumerate(FUNCTIONS)]
WARNINGS = {1: 'Editable Illustrator pictures were reduced from 16-bit to 8-bit grey.',
            4: 'Editable Illustrator pictures were reduced from 16 to 8 bits per CMYK channel.'}


def generate(path, rows):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W * 12, 12 * len(rows))

    def space(p, mode='normal'):
        function = D({N('/FunctionType'): I(2), N('/N'): I(1), N('/Domain'): A([I(0), I(1)]),
                      N('/C0'): A(I(0) for _ in range(4)), N('/C1'): A(I(int(c == p)) for c in range(4))})
        if mode == 'power':
            function[N('/N')] = I(2)
        elif mode == 'range':
            function[N('/Range')] = A([I(0), I(1)] * 4)
        elif mode == 'offset':
            function['/C0'][p] = F(.25)
        elif mode == 'wrong-target':
            function[N('/C1')] = A(I(int(c == (p + 1) % 4)) for c in range(4))
        return writer._add_object(A([N('/Separation'), N('/' + PLATES[p]), N('/DeviceCMYK'), function]))

    spaces = [space(p) for p in range(4)]
    images, commands = D(), []
    for i, (plate, mode, bits) in enumerate(rows):
        obj = DecodedStreamObject()
        colour = space(plate, mode) if mode in FUNCTIONS else spaces[plate]
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): colour,
                    N('/Width'): I(W), N('/Height'): I(1), N('/BitsPerComponent'): I(bits)})
        if mode in ('reverse', 'key'):
            obj[N('/Decode')] = A([I(1), I(0)])
        elif mode == 'scaled':
            obj[N('/Decode')] = A([F(.25), F(.75)])
        elif plate % 2:
            obj[N('/Decode')] = A([I(0), I(1)])
        if mode == 'key':
            obj[N('/Mask')] = A([I(0x7f01), I(0x7f01)])
        raw = struct.pack(f'>{W}H', *WORDS)
        obj.set_data(raw if bits == 16 else raw[::2])
        images[N(f'/P{i}')] = writer._add_object(obj.flate_encode() if mode == 'reverse' else obj)
        commands.append(f'q {12 * W} 0 0 12 0 {12 * (len(rows) - i - 1)} cm /P{i} Do Q')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Contents')] = writer._add_object(content)
    page[N('/Resources')] = D({N('/XObject'): images})
    writer.write(path)


def expected(plate, mode, bits):
    # The ordinary path retains the high-byte amount on the named process
    # plate. The tint function describes its alternate, not its ink amount.
    depth = bits if mode in ('normal', 'reverse') else 8
    top = (1 << depth) - 1
    ink = WORDS if depth == 16 else [v >> 8 for v in WORDS]
    if mode in ('reverse', 'key'):
        ink = [top - v for v in ink]
    elif mode == 'scaled':
        ink = [round(.25 * 255 + .5 * v) for v in ink]
    if plate == 3:
        # Black prints as DeviceGray, with paper at the high end.
        values = [top - v for v in ink]
    else:
        values = [v if c == plate else 0 for v in ink for c in range(4)]
    alpha = bytes(0 if v == 0x7f01 else 255 for v in WORDS) if mode == 'key' else b''
    return depth, 1 if plate == 3 else 4, values, alpha


def check_svg(path, rows, preview=False):
    tree = ET.parse(path)
    nodes = tree.findall('.//{http://www.w3.org/2000/svg}image')
    assert len(nodes) == len(rows), (path, len(nodes))
    assert not any(PROOF + 'ink' in node.attrib for node in tree.iter()), path
    groups = {1: [], 4: []}
    previews = {}
    for row, node in zip(rows, nodes):
        depth, n, values, alpha = expected(*row)
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        png = base64.b64decode(href.split(',', 1)[1])
        assert node.get(PROOF + 'samples-for') == hashlib.sha256(png).hexdigest()[:16], (path, row, 'binding')
        assert PROOF + 'calibrated-gray' not in node.attrib and 'mask' not in node.attrib
        with Image.open(io.BytesIO(png)) as image:
            rgba = image.convert('RGBA')
            assert rgba.size == (W, 1) and rgba.getchannel('A').tobytes() == (alpha or b'\xff' * W), (path, row)
            previews[row] = rgba.tobytes()
        # Pillow reduces CMYK to eight bits. Inspect the retained TIFF strip directly.
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        assert data[:4] == b'II*\0'
        offset, = struct.unpack_from('<I', data, 4)
        count, = struct.unpack_from('<H', data, offset)
        tags = {tag: value for tag, _, _, value in
                (struct.unpack_from('<HHII', data, offset + 2 + 12 * j) for j in range(count))}
        spp = n + bool(alpha)
        assert (tags[256], tags[257], tags[262], tags[277]) == (W, 1, 1 if n == 1 else 5, spp), (path, row)
        assert tags.get(338) == (2 if alpha else None), (path, row)
        if spp > 2:
            bits = struct.unpack_from(f'<{spp}H', data, tags[258])
        else:
            # One or two SHORTs fit inside the TIFF directory entry.
            bits = struct.unpack('<2H', struct.pack('<I', tags[258]))[:spp]
        assert bits == (depth,) * spp, (path, row, bits)
        raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
        if alpha:
            values = [v for i, a in enumerate(alpha) for v in values[i * n:(i + 1) * n] + [a]]
        wanted = struct.pack(f'<{len(values)}H', *values) if depth == 16 else bytes(values)
        assert raw == wanted, (path, row, raw.hex(), wanted.hex())
        if depth == 16:
            groups[n].append(node.attrib['id'])
    if preview:
        for p, mode, bits in rows:
            if bits == 16:
                actual = previews[p, mode, 16]
                assert actual == previews[p, mode, 8] and actual[:3] != actual[-4:-1], (path, p, mode, 'preview')
    return groups


def check_pdf(path, rows):
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page, = reader.pages
    images = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(images) == len(rows), (path, len(images))
    for row, image in zip(rows, images):
        depth, n, values, alpha = expected(*row)
        assert image['/ColorSpace'] == ('/DeviceGray' if n == 1 else '/DeviceCMYK'), (path, row)
        assert (image['/Width'], image['/Height'], image['/BitsPerComponent']) == (W, 1, depth), (path, row)
        assert list(image.get('/Decode', [0, 1] * n)) == [0, 1] * n
        wanted = struct.pack(f'>{len(values)}H', *values) if depth == 16 else bytes(values)
        assert image.get_data() == wanted, (path, row, image.get_data().hex(), wanted.hex())
        mask = image['/SMask'].get_data() if '/SMask' in image else b''
        assert mask == alpha and '/Mask' not in image, (path, row, mask.hex())


def check_plates(path, gs, env, directory):
    directory.mkdir()
    subprocess.run([gs, '-q', '-dSAFER', '-dNOPAUSE', '-dBATCH', '-dNumRenderingThreads=1',
                    '-sDEVICE=tiffsep', '-r144', '-sOutputFile=plate.tif', path.resolve()],
                   cwd=directory, env=env, check=True, timeout=40, stdin=subprocess.DEVNULL)
    for channel, name in enumerate(PLATES):
        with Image.open(directory / f'plate({name}).tif') as plate:
            assert plate.size == (W * 24, len(ROWS) * 24), (path, name, plate.size)
            for y, (p, mode, bits) in enumerate(ROWS):
                for x, word in enumerate(WORDS):
                    # A 12-point sample is 24 pixels at 144 dpi. Check all
                    # pixels in its central 8x8, clear of any cell boundaries.
                    left, top = 24 * x + 8, 24 * y + 8
                    light = plate.crop((left, top, left + 8, top + 8)).getextrema()
                    amounts = tuple(255 - v for v in light)
                    ink = word / 65535 if bits == 16 else (word >> 8) / 255
                    if mode == 'reverse':
                        ink = 1 - ink
                    wanted = round(255 * ink) if channel == p else 0
                    # Only a wide intermediate amount can differ by one
                    # quantization level. An unused plate must be blank.
                    tolerance = int(channel == p and bits == 16 and 0 < ink < 1)
                    assert max(abs(v - wanted) for v in amounts) <= tolerance, (path, name, x, y, wanted, amounts)
    print('PASS independent process plates', path.name, flush=True)


def check_records(path, dll):
    private = PdfReader(path).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    marker = b'%AI24_ZStandard_Data'
    assert packed.startswith(marker)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    data = subprocess.run([zstd, '-d', '-c'], input=packed[len(marker):], capture_output=True,
                          check=True, timeout=30).stdout
    records = list(re.finditer(rb' 8 ([14]) 0 [02] 1 0 4 4 0 0\n%%BeginData: (\d+)\nXI\n', data))
    assert len(records) == len(ROWS), len(records)
    for row, record in zip(ROWS, records):
        depth, n, values, _ = expected(*row)
        wanted = bytes((v + 128) // 257 for v in values) if depth == 16 else bytes(values)
        assert int(record[1]) == n and int(record[2]) == len(wanted) + 3, row
        assert data[record.end():record.end() + len(wanted)] == wanted, row


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=('import', 'print', 'roundtrip', 'native', 'limits'))
    parser.add_argument('--gs', type=Path, help='also separate positive PDF controls with Ghostscript')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def export(src, dst, *options):
        command = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        run.check_returncode()
        return (run.stdout + run.stderr).decode(errors='replace')

    if args.only != 'limits':
        generate(out / 'source.pdf', ROWS)
        export('source.pdf', 'working.svg')
        groups = check_svg(out / 'working.svg', ROWS, preview=True)
        print('PASS exact process plate TIFFs and equivalent 8-bit previews', flush=True)
    if args.only in (None, 'print', 'roundtrip'):
        log = export('working.svg', 'print.pdf')
        assert not any(text in log for text in WARNINGS.values())
        check_pdf(out / 'print.pdf', ROWS)
        print('PASS printed CMYK and gray process samples', flush=True)
    if args.only in (None, 'roundtrip'):
        export('print.pdf', 'roundtrip.svg')
        check_svg(out / 'roundtrip.svg', ROWS)
        export('roundtrip.svg', 'reprint.pdf')
        check_pdf(out / 'reprint.pdf', ROWS)
        print('PASS exact process plate reopen and reprint', flush=True)
    if args.only in (None, 'native'):
        log = export('working.svg', 'native.ai', '--export-extension=org.inkscape.output.ai.native')
        for n, text in WARNINGS.items():
            hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(text), log)
            assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(groups[n]), log[-1000:]
        check_pdf(out / 'native.ai', ROWS)
        check_records(out / 'native.ai', args.dll_dir.resolve())
        print('PASS AI page, grouped diagnostics and exact rounded XI records', flush=True)
    if args.only in (None, 'limits'):
        generate(out / 'limits.pdf', LIMITS)
        export('limits.pdf', 'limits.svg')
        check_svg(out / 'limits.svg', LIMITS)
        export('limits.svg', 'limits-print.pdf')
        check_pdf(out / 'limits-print.pdf', LIMITS)
        print('PASS scaled and keyed 8-bit controls, exact pre-Decode coverage, hidden samples and Type 2 limits')
    if args.gs:
        for name in ('source.pdf', 'print.pdf', 'reprint.pdf'):
            if (out / name).exists():
                check_plates(out / name, args.gs.resolve(), env, out / (name + '-plates'))


if __name__ == '__main__':
    main()

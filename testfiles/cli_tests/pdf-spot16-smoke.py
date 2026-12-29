# SPDX-License-Identifier: GPL-2.0-or-later
"""Check one opaque PDF spot plate through retained grey, print and editable AI pictures."""
import argparse
import base64
import hashlib
import io
import math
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
INK = 'ProofSpot16'
# Adjacent low bits, both extremes, and values where rounding differs from truncation.
WORDS = (0, 1, 0x0081, 0x7f00, 0x7f01, 0x8000, 0xab00, 65534, 65535)
W = len(WORDS)
ROWS = {'normal': (0, 1), 'reverse': (1, 0), 'half': (0, .5), 'half-reverse': (.5, 0),
        'scaled': (.25, .75)}
NEAR = {'near-full': (0, .99995), 'very-light': (0, .000001), 'zero': (0, 0)}
WARNING = ('Editable Illustrator spot pictures were reduced from 16-bit to 8-bit tint. '
           'Keep an SVG copy to preserve all ink levels.')


def generate(path, rows):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W * 12, len(rows) * 12)

    def numbers(values):
        return A(F(v) for v in values)

    function = D({N('/FunctionType'): I(2), N('/N'): I(1), N('/Domain'): numbers((0, 1)),
                  N('/C0'): numbers((0, 0, 0, 0)), N('/C1'): numbers((0, .75, .5, 0))})
    ink = writer._add_object(A([N('/Separation'), N('/' + INK), N('/DeviceCMYK'), function]))
    pictures, commands = D(), []
    for i, (name, decode) in enumerate(rows.items()):
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): ink,
                    N('/BitsPerComponent'): I(16), N('/Width'): I(W), N('/Height'): I(1),
                    N('/Decode'): numbers(decode)})
        obj.set_data(struct.pack(f'>{W}H', *WORDS))
        pictures[N(f'/P{i}')] = writer._add_object(obj.flate_encode() if 'reverse' in name else obj)
        commands.append(f'q {W * 12} 0 0 12 0 {(len(rows) - i - 1) * 12} cm /P{i} Do Q')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Contents')] = writer._add_object(content)
    page[N('/Resources')] = D({N('/XObject'): pictures})
    writer.write(path)


def expected(decode, editable=False):
    low, high = decode
    if low and high:
        # [0.25 0.75] is outside the lossless subset. Apply Decode to the
        # high byte in 0..255. Treating it as a word makes the row nearly flat.
        amounts = bytes(round(255 * low + (high - low) * (v >> 8)) for v in WORDS)
        return 8, 1, bytes(255 - v for v in amounts)
    gray = WORDS if low else tuple(65535 - v for v in WORDS)
    if editable:
        return 8, max(decode), bytes((v + 128) // 257 for v in gray)
    return 16, max(decode), struct.pack(f'>{W}H', *gray)


def check_svg(path, rows, editable=False):
    images = ET.parse(path).findall('.//{http://www.w3.org/2000/svg}image')
    assert len(images) == len(rows), (path, len(images))
    wide = set()
    for (name, decode), node in zip(rows.items(), images):
        bits, tint, gray = expected(decode, editable)
        assert node.get(PROOF + 'ink') == INK and node.get(PROOF + 'ink-alternate'), (path, name)
        # Poppler's decimal parser can differ in the last bit. A zero must stay exactly zero.
        value = float(node.get(PROOF + 'ink-tint', 1))
        assert math.isclose(value, tint, rel_tol=1e-12), (path, name, value, tint)
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        preview = base64.b64decode(href.split(',', 1)[1])
        binding = hashlib.sha256(preview).hexdigest()[:16] + '-ink'
        assert node.get(PROOF + 'samples-for') == binding, (path, name, 'binding')
        assert 'mask' not in node.attrib and PROOF + 'calibrated-gray' not in node.attrib
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        with Image.open(io.BytesIO(data)) as image:
            assert image.size == (W, 1) and image.tag_v2[262] == 1 and 338 not in image.tag_v2
            assert image.tag_v2[258] == (bits,), (path, name, 'depth', image.tag_v2[258])
            samples = image.tobytes('raw', 'I;16B') if bits == 16 else image.tobytes()
            assert samples == gray, (path, name, samples.hex(), gray.hex())
        if bits == 16:
            wide.add(node.attrib['id'])
    return wide


def check_pdf(path, rows):
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page, = reader.pages
    images = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(images) == len(rows), (path, len(images))
    for (name, decode), image in zip(rows.items(), images):
        bits, tint, gray = expected(decode)
        space = image['/ColorSpace']
        assert space[:3] == ['/Separation', '/' + INK, '/DeviceCMYK'], (path, name, space[:3])
        assert '/Mask' not in image and '/SMask' not in image
        assert (image['/Width'], image['/Height'], image['/BitsPerComponent']) == (W, 1, bits), (path, name)
        if tint == 1:
            assert '/Decode' not in image, (path, name, image.get('/Decode'))
        else:
            assert list(map(float, image['/Decode'])) == [0, tint], (path, name, image['/Decode'])
        # PDF stores plate amounts, the complement of the retained grey.
        wanted = bytes(255 - v for v in gray)
        actual = image.get_data()
        assert actual == wanted, (path, name, actual.hex(), wanted.hex())


def check_plates(path, gs, env):
    # Independently image the named plate, including the scaled 8-bit fallback.
    stem = path.name.replace('.', '-')
    subprocess.run([gs, '-q', '-dSAFER', '-dNOPAUSE', '-dBATCH', '-sDEVICE=tiffsep', '-r144',
                    '-sOutputFile=' + stem + '.tif', path], cwd=path.parent, env=env, check=True,
                   timeout=40, stdin=subprocess.DEVNULL)
    for name in ('Cyan', 'Magenta', 'Yellow', 'Black'):
        with Image.open(path.parent / f'{stem}({name}).tif') as process:
            assert process.getextrema() == (255, 255), (path, name, process.getextrema())
    with Image.open(path.parent / f'{stem}({INK}).tif') as plate:
        assert plate.size == (24 * W, 24 * len(ROWS)), (path, plate.size)
        for i, (name, (low, high)) in enumerate(ROWS.items()):
            for x, word in enumerate(WORDS):
                expected = round(255 * (low + (high - low) * word / 65535))
                actual = 255 - plate.getpixel((x * 24 + 12, i * 24 + 12))
                assert abs(actual - expected) <= 1, (path, name, x, expected, actual)


def check_records(path, dll):
    private = PdfReader(path).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    marker = b'%AI24_ZStandard_Data'
    assert packed.startswith(marker)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    data = subprocess.run([zstd, '-d', '-c'], input=packed[len(marker):], capture_output=True,
                          check=True, timeout=30).stdout
    # XC carries the ink and tint. The coloured XI record carries straight grey.
    xc = re.findall(rb'\n([^ \n]+) \[[^\n]+ /DeviceCMYK \(([^)]+)\) /Separation\] XC\n', data)
    xi = list(re.finditer(rb' 8 1 0 0 1 2 4 4 0 0\n%%BeginData: (\d+)\nXI\n', data))
    assert len(xc) == len(xi) == len(ROWS), (len(xc), len(xi))
    for (name, decode), (strength, ink), record in zip(ROWS.items(), xc, xi):
        _, tint, gray = expected(decode, editable=True)
        assert float(strength) == tint and ink == INK.encode(), (name, strength, ink)
        assert int(record[1]) == W + 3 and data[record.end():record.end() + W] == gray, name


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--gs', type=Path, help='also check the five separated plates with Ghostscript')
    parser.add_argument('--only', choices=('import', 'print', 'roundtrip', 'native', 'near-full', 'mixed'))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def export(src, dst, *options):
        command = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        log = (run.stdout + run.stderr).decode(errors='replace')
        if run.returncode:
            raise RuntimeError(f'{src} to {dst} exited with {run.returncode}: {log[-1600:]}')
        return log

    if args.only != 'near-full':
        generate(out / 'source.pdf', ROWS)
        export('source.pdf', 'working.svg')
        wide = check_svg(out / 'working.svg', ROWS)
        print('PASS bound spot TIFFs, straight grey, reversed, half tint and scaled 8-bit fallback', flush=True)
    if args.only in (None, 'print', 'roundtrip'):
        assert WARNING not in export('working.svg', 'print.pdf')
        check_pdf(out / 'print.pdf', ROWS)
        print('PASS exact Separation samples and Decode', flush=True)
    if args.only in (None, 'roundtrip'):
        export('print.pdf', 'roundtrip.svg')
        check_svg(out / 'roundtrip.svg', ROWS)
        export('roundtrip.svg', 'reprint.pdf')
        check_pdf(out / 'reprint.pdf', ROWS)
        print('PASS exact PDF reopen and reprint', flush=True)
    if args.only in (None, 'native'):
        log = export('working.svg', 'native.ai', '--export-extension=org.inkscape.output.ai.native')
        hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(WARNING), log)
        assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(wide), log[-1000:]
        check_pdf(out / 'native.ai', ROWS)
        check_records(out / 'native.ai', args.dll_dir.resolve())
        log = export('native.ai', 'native.svg')
        assert 'opens from its PDF page' not in log, log[-1000:]
        check_svg(out / 'native.svg', ROWS, editable=True)
        print('PASS full-depth AI page, one grouped warning and rounded editable spot samples', flush=True)
    if args.only in (None, 'mixed'):
        # The same document uses placeholders for 16-bit spot pictures
        # and for a placed vector PDF. The references must stay distinct.
        placed = runpy.run_path(str(Path(__file__).with_name('placed-page-export-smoke.py')))
        (out / 'vector.pdf').write_bytes(placed['spot_pdf']())
        body, end, rest = (out / 'working.svg').read_text(encoding='utf-8').rpartition('</svg>')
        assert end
        link = ('<image xmlns:xlink="http://www.w3.org/1999/xlink" width="40" height="20" '
                'xlink:href="vector.pdf" preserveAspectRatio="none"/>')
        (out / 'mixed.svg').write_text(body + link + end + rest, encoding='utf-8')
        export('mixed.svg', 'mixed.pdf')
        check_pdf(out / 'mixed.pdf', ROWS)
        forms = placed['forms'](PdfReader(out / 'mixed.pdf', strict=True))
        assert sum(placed['SPOT_CONTENT'] in form.get_data() for form in forms) == 1
        assert all(b'/PROOFStandIn' not in form.get_data() for form in forms)
        print('PASS placed vector page and spot pictures have distinct references', flush=True)
    if args.only in (None, 'near-full'):
        generate(out / 'near.pdf', NEAR)
        export('near.pdf', 'near.svg')
        check_svg(out / 'near.svg', NEAR)
        export('near.svg', 'near-print.pdf')
        check_pdf(out / 'near-print.pdf', NEAR)
        print('PASS near-full, very light and zero picture tints survive SVG and PDF', flush=True)
    if args.gs and args.only != 'near-full':
        for filename in ('source.pdf', 'print.pdf', 'reprint.pdf', 'native.ai'):
            if (out / filename).exists():
                check_plates(out / filename, args.gs.resolve(), env)
        print('PASS all spot samples within one level on their own plate, four blank process plates')


if __name__ == '__main__':
    main()

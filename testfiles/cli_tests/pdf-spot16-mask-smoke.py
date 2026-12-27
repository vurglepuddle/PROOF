# SPDX-License-Identifier: GPL-2.0-or-later
"""Matched 16-bit Separation and DeviceGray coverage through SVG, PDF and native AI."""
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
from pypdf.generic import (ArrayObject as A, BooleanObject as B, ContentStream, DecodedStreamObject,
                           DictionaryObject as D, FloatObject as F, NameObject as N, NumberObject as I)

SPOT = runpy.run_path(str(Path(__file__).with_name('pdf-spot16-smoke.py')))
PROOF, INK, WARNING = SPOT['PROOF'], SPOT['INK'], SPOT['WARNING']
SVG = '{http://www.w3.org/2000/svg}'
NATIVE = '--export-extension=org.inkscape.output.ai.native'
# Full ink under zero coverage, paper, adjacent low bits and full visible ink.
WORDS = (65535,) + SPOT['WORDS']
W = len(WORDS)
ALPHA = (0, 65535, 0xab00, 0x7f00, 0x7f01, 0x0081, 0x8000, 1, 65534, 65535)
ROWS = {'full': (1, ALPHA), 'half-flate': (.5, ALPHA[:2] + ALPHA[2:-1][::-1] + ALPHA[-1:])}
LIMITS = ('curve', 'offset', 'reverse', 'grid', 'matte', 'smooth', 'smooth-mask', 'short')


def numbers(values):
    return A(F(v) for v in values)


def generate(path, limits=False, rows=ROWS):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    names = LIMITS if limits else rows
    page = writer.add_blank_page(12 * W, 12 * len(names))
    function = D({N('/FunctionType'): I(2), N('/N'): I(1), N('/Domain'): numbers((0, 1)),
                  N('/C0'): numbers((0, 0, 0, 0)), N('/C1'): numbers((0, .75, .5, 0))})
    ink = writer._add_object(A([N('/Separation'), N('/' + INK), N('/DeviceCMYK'), function]))

    def image(space, words, short=False):
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): space,
                    N('/BitsPerComponent'): I(16), N('/Width'): I(len(words)), N('/Height'): I(1)})
        raw = struct.pack(f'>{len(words)}H', *words)
        obj.set_data(raw[:-1] if short else raw)
        return obj

    pictures, commands = D(), []
    for i, name in enumerate(names):
        tint, alpha = rows.get(name, (1, ALPHA))
        obj = image(ink, WORDS)
        mask = image(N('/DeviceGray'), alpha[:-1] if name == 'grid' else alpha, name == 'short')
        obj[N('/Decode')] = numbers((0, tint))
        if name == 'curve':
            # Same endpoints as the supported plate, but quadratic inside.
            curve = DecodedStreamObject()
            curve.update({N('/FunctionType'): I(4), N('/Domain'): numbers((0, 1)), N('/Range'): numbers((0, 1) * 4)})
            curve.set_data(b'{ dup mul 0 exch dup 0.75 mul exch 0.5 mul 0 }')
            obj[N('/ColorSpace')] = A([N('/Separation'), N('/Curve'), N('/DeviceCMYK'), writer._add_object(curve)])
        elif name == 'offset':
            obj[N('/Decode')] = numbers((.25, .75))
        elif name == 'reverse':
            obj[N('/Decode')] = numbers((1, 0))
        elif name == 'matte':
            mask[N('/Matte')] = numbers((0,))
        elif name == 'smooth':
            obj[N('/Interpolate')] = B(True)
        elif name == 'smooth-mask':
            mask[N('/Interpolate')] = B(True)
        flate = name.endswith('-flate')
        obj[N('/SMask')] = writer._add_object(mask.flate_encode() if flate else mask)
        pictures[N(f'/P{i}')] = writer._add_object(obj.flate_encode() if flate else obj)
        commands.append(f'q {12 * W} 0 0 12 0 {12 * (len(names) - i - 1)} cm /P{i} Do Q')
    content = DecodedStreamObject()
    content.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Contents')] = writer._add_object(content)
    page[N('/Resources')] = D({N('/XObject'): pictures})
    writer.write(path)


def rounded(words):
    return bytes((v + 128) // 257 for v in words)


def check_svg(path, editable=False, rows=ROWS):
    tree = ET.parse(path)
    images = tree.findall('.//' + SVG + 'image')
    assert len(images) == len(rows) and not tree.findall('.//' + SVG + 'mask'), (path, len(images))
    greens = []
    for (name, (tint, alpha)), node in zip(rows.items(), images):
        assert 'mask' not in node.attrib and node.get(PROOF + 'ink') == INK, (path, name)
        assert float(node.get(PROOF + 'ink-tint', 1)) == tint, (path, name, node.get(PROOF + 'ink-tint'))
        href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
        preview = base64.b64decode(href.split(',', 1)[1])
        assert node.get(PROOF + 'samples-for') == hashlib.sha256(preview).hexdigest()[:16] + '-ink', (path, name)
        with Image.open(io.BytesIO(preview)) as png:
            rgba = png.convert('RGBA')
            assert rgba.size == (W, 1)
            expected = rounded(alpha) if editable else bytes(a >> 8 for a in alpha)
            assert rgba.getchannel('A').tobytes() == expected, (path, name, 'preview alpha')
            assert min(rgba.getpixel((1, 0))[:3]) >= 240, (path, name, 'paper')
            greens.append(rgba.getpixel((W - 1, 0))[1])

        # Read the unassociated samples directly, including invisible colour.
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        assert data[:4] == b'II*\0'
        offset, = struct.unpack_from('<I', data, 4)
        count, = struct.unpack_from('<H', data, offset)
        tags = {tag: value for tag, _, _, value in
                (struct.unpack_from('<HHII', data, offset + 2 + 12 * j) for j in range(count))}
        bits = 8 if editable else 16
        assert (tags[256], tags[257], tags[262], tags[277], tags[338]) == (W, 1, 1, 2, 2), (path, name)
        assert tags[258] == bits | (bits << 16), (path, name, 'depth', tags[258])
        raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
        values = tuple(v for ink, a in zip(WORDS, alpha) for v in (65535 - ink, a))
        wanted = rounded(values) if editable else struct.pack(f'<{2 * W}H', *values)
        assert raw == wanted, (path, name, raw.hex(), wanted.hex())
    # The opaque end of the half-tint row should be visibly lighter than
    # full ink and still distinctly coloured, independent of the RGB profile.
    assert greens[0] + 15 < greens[1], (path, 'preview tints', greens)
    if rows is ROWS:
        assert greens[1] < 235, (path, 'half ink', greens)
    else:
        assert greens[1] >= 240, (path, 'almost paper', greens)
    return sorted(node.attrib['id'] for node in images)


def check_pdf(path, editable=False, rows=ROWS):
    pdf_images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    reader = PdfReader(path)
    page, = reader.pages
    images = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(images) == len(rows), (path, len(images))
    for (name, (tint, alpha)), obj in zip(rows.items(), images):
        space = obj['/ColorSpace']
        assert space[:3] == ['/Separation', '/' + INK, '/DeviceCMYK'], (path, name, space[:3])
        assert space[3].get_object()['/FunctionType'] == 4
        if tint == 1:
            assert '/Decode' not in obj
        else:
            assert list(map(float, obj['/Decode'])) == [0, tint]
        mask = obj['/SMask']
        assert mask['/ColorSpace'] == '/DeviceGray' and '/Matte' not in mask and '/SMask' not in mask
        assert list(mask.get('/Decode', [0, 1])) == [0, 1]
        for image, words in ((obj, WORDS), (mask, alpha)):
            bits = 8 if editable else 16
            assert (image['/Width'], image['/Height'], image['/BitsPerComponent']) == (W, 1, bits), (path, name)
            assert '/Mask' not in image
            if editable:
                assert image['/DecodeParms']['/Predictor'] == 15 and not image['/Interpolate'].value
            else:
                assert '/DecodeParms' not in image
            expected = rounded(words) if editable else struct.pack(f'>{W}H', *words)
            assert image.get_data() == expected, (path, name, image.get_data().hex())


def draw_plates(path, gs, env, directory):
    directory.mkdir()
    subprocess.run([gs, '-q', '-dSAFER', '-dNOPAUSE', '-dBATCH', '-dNumRenderingThreads=1',
                    '-sDEVICE=tiffsep', '-r144', '-sOutputFile=plate.tif', path.resolve()],
                   cwd=directory, env=env, check=True, timeout=40, stdin=subprocess.DEVNULL)


def check_plates(path, gs, env, directory):
    draw_plates(path, gs, env, directory)
    size = (24 * W, 24 * len(ROWS))
    for name in ('Cyan', 'Magenta', 'Yellow', 'Black'):
        with Image.open(directory / f'plate({name}).tif') as process:
            assert process.size == size and process.getextrema() == (255, 255), (path, name, process.getextrema())
    with Image.open(directory / f'plate({INK}).tif') as plate:
        assert plate.size == size, (path, plate.size)
        for row, (name, (tint, alpha)) in enumerate(ROWS.items()):
            for col, (ink, coverage) in enumerate(zip(WORDS, alpha)):
                # Each 12-point sample covers 24 pixels at 144 dpi. Check the
                # inner 8x8, clear of any rasterizer's edge antialiasing.
                x, y = 24 * col + 8, 24 * row + 8
                light = plate.crop((x, y, x + 8, y + 8)).getextrema()
                amounts = tuple(255 - level for level in light)
                expected = round(255 * tint * ink * coverage / (65535 * 65535))
                # Ghostscript quantizes both tint and coverage to screen bytes.
                # Allow one plate level, but no ink at zero amount or alpha.
                tolerance = 1 if ink and coverage else 0
                assert max(abs(v - expected) for v in amounts) <= tolerance, (path, name, col, expected, amounts)
    print('PASS masked spot and four blank process plates', path.name, flush=True)


def mask_pictures(path):
    """Follow the painted mask groups, including those inside forms."""
    reader = PdfReader(path)
    page, = reader.pages

    def painted(contents, resources, masked=False):
        for args, op in ContentStream(contents, reader).operations:
            if op == b'gs':
                state = resources['/ExtGState'][args[0]]
                if '/SMask' in state and state['/SMask'] != '/None':
                    mask = state['/SMask']
                    assert mask['/S'] == '/Luminosity'
                    group = mask['/G']
                    yield from painted(group, group['/Resources'], True)
            if op == b'Do':
                obj = resources['/XObject'][args[0]]
                if obj['/Subtype'] == '/Form':
                    yield from painted(obj, obj['/Resources'], masked)
                elif masked:
                    yield obj

    return list(painted(page['/Contents'], page['/Resources']))


def check_luminosity(out, export, cairo, gs, env):
    # Paint white through the two pictures over black. In the second file
    # also place the exact same spot pictures as ordinary art below them.
    nodes = ET.parse(out / 'working.svg').findall('.//' + SVG + 'image')
    ET.register_namespace('', SVG[1:-1])
    ET.register_namespace('proof', PROOF[1:-1])
    ET.register_namespace('xlink', 'http://www.w3.org/1999/xlink')
    width, height = 16 * W, 16 * len(ROWS)
    root = ET.Element(SVG + 'svg', width=str(width), height=str(height))
    defs = ET.SubElement(root, SVG + 'defs')
    ET.SubElement(root, SVG + 'rect', fill='black', width=str(width), height=str(height))
    for i, node in enumerate(nodes):
        box = dict(x='0', y=str(16 * i), width=str(width), height='16')
        mask = ET.SubElement(defs, SVG + 'mask', id=f'm{i}', maskUnits='userSpaceOnUse', **box)
        node.attrib.pop('transform', None)
        node.attrib.update(box)
        mask.append(node)
        ET.SubElement(root, SVG + 'rect', fill='white', mask=f'url(#m{i})', **box)
    ET.ElementTree(root).write(out / 'masks.svg', encoding='utf-8')
    root.set('height', str(2 * height))
    for i, node in enumerate(nodes):
        ET.SubElement(root, SVG + 'image', dict(node.attrib, id=f'visible{i}', y=str(height + 16 * i)))
    ET.ElementTree(root).write(out / 'both.svg', encoding='utf-8')
    export('masks.svg', 'canvas.png', f'--export-width={2 * width}')
    export('masks.svg', 'masks.pdf')
    export('both.svg', 'both.pdf')
    check_pdf(out / 'both.pdf')  # Only the two visible placements use the named ink and all 16 bits.

    subprocess.run([cairo, '-scale-to-x', str(2 * width), '-scale-to-y', str(2 * height), '-png', '-singlefile',
                    out / 'masks.pdf', out / 'page'], env=env, check=True, timeout=30, stdin=subprocess.DEVNULL)
    levels = []
    for file in ('canvas.png', 'page.png'):
        with Image.open(out / file) as picture:
            assert picture.size == (2 * width, 2 * height)
            light = picture.convert('L')
            # Sample only centres. Fully transparent ink hides the white,
            # paper reveals it, and the half tint admits more than full ink.
            values = [[light.getpixel((32 * x + 16, 32 * y + 16)) for x in range(W)] for y in range(len(ROWS))]
            assert all(row[0] <= 2 and row[1] >= 250 for row in values), (file, values)
            assert 20 < values[0][-1] < values[1][-1] - 15 < 230, (file, values)
            levels.append(values)
    # PDF and SVG use different RGB weights for luminosity, especially
    # for saturated red. Compare the actual lightness and the plates.
    delta = max(abs(a - b) for left, right in zip(*levels) for a, b in zip(left, right))
    print('Mask lightness maximum difference', delta, flush=True)
    for stem in ('masks', 'both'):
        pdf = out / (stem + '.pdf')
        pictures = mask_pictures(pdf)
        spaces = [obj['/ColorSpace'] for obj in pictures]
        assert len(spaces) == len(ROWS) and all(space in ('/DeviceRGB', '/DeviceGray') for space in spaces), (stem, spaces)
        if gs:
            directory = out / (stem + '-plates')
            draw_plates(pdf, gs.resolve(), env, directory)
            plate = directory / f'plate({INK}).tif'
            if stem == 'masks':
                assert not plate.exists(), plate
            else:
                with Image.open(plate) as ink:
                    assert ink.size == (24 * W, 48 * len(ROWS))
                    assert ink.crop((0, 0, ink.width, ink.height // 2)).getextrema() == (255, 255)
                    for i, (tint, _) in enumerate(ROWS.values()):
                        sample = ink.getpixel((ink.width - 12, ink.height // 2 + 24 * i + 12))
                        assert abs(255 - sample - 255 * tint) <= 1, (i, sample)
    assert delta <= 2, levels
    print('PASS spot luminosity and coverage with the named plate confined to visible artwork', flush=True)


def check_records(path, dll, rows=ROWS):
    private = PdfReader(path).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    marker = b'%AI24_ZStandard_Data'
    assert packed.startswith(marker)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    data = subprocess.run([zstd, '-d', '-c'], input=packed[len(marker):], capture_output=True,
                          check=True, timeout=30).stdout
    xc = re.findall(rb'\n([^ \n]+) \[[^\n]+ /DeviceCMYK \(([^)]+)\) /Separation\] XC\n', data)
    xi = list(re.finditer(rb' 8 1 1 16 1 2 4 4 0 0\n%%BeginData: (\d+)\nXI\n', data))
    assert len(xc) == len(xi) == len(rows), (len(xc), len(xi))
    for (name, (tint, alpha)), (strength, ink), record in zip(rows.items(), xc, xi):
        assert float(strength) == tint and ink == INK.encode(), (name, strength, ink)
        # XI's data count includes its operator and colour. Coverage follows separately.
        assert int(record[1]) == W + 3
        expected = rounded(65535 - v for v in WORDS) + rounded(alpha)
        assert data.startswith(expected + b'\n%%EndData', record.end()), name


def check_limits(out, export):
    generate(out / 'limits.pdf', limits=True)
    export('limits.pdf', 'limits.svg')
    tree = ET.parse(out / 'limits.svg')
    images = [node for node in tree.iter(SVG + 'image') if node.get('mask', '').startswith('url(#')]
    assert len(images) == len(LIMITS), (len(images), LIMITS)
    for name, node in zip(LIMITS, images):
        ref = re.fullmatch(r'url\(#([^)]+)\)', node.attrib['mask'])[1]
        mask = tree.find(f".//{SVG}mask[@id='{ref}']/{SVG}image")
        assert mask is not None and PROOF + 'ink' not in mask.attrib, name
    export('limits.svg', 'refused.ai', NATIVE, refusal='pictures in opacity masks')
    print('PASS separate mask controls and native refusal:', ', '.join(LIMITS), flush=True)


INTERPOLATION = ('hidden-ink', 'coverage', 'missing-picture', 'missing-mask', 'smooth-mask',
                 'unused', 'tint', 'plate', 'moved')


def nearest(path):
    images = ET.parse(path).findall('.//' + SVG + 'image')
    assert len(images) == len(ROWS)
    return [node.get('image-rendering') == 'optimizeSpeed' or
            bool(re.search(r'image-rendering\s*:\s*optimizeSpeed\b', node.get('style', ''))) for node in images]


def interpolation_controls(out, export, cases, source='native'):
    def pair(page):
        group, = page['/Resources']['/XObject'].values()
        group = group.get_object()
        pictures = group['/Resources']['/XObject']
        images = [obj.get_object() for obj in pictures.values()]
        full, = [obj for obj in images if '/Decode' not in obj]
        half, = [obj for obj in images if '/Decode' in obj]
        return group, pictures, full, half

    assert all(nearest(out / f'{source}.svg'))
    # The unchanged clone is a positive control for pypdf's rewrite itself.
    for case in ('clone', *cases):
        writer = PdfWriter(clone_from=out / f'{source}.ai')
        group, pictures, full, half = pair(writer.pages[0])
        mask = full['/SMask']
        for obj in (full, half, mask, half['/SMask']):
            assert isinstance(obj['/Interpolate'], B) and not obj['/Interpolate'].value
        if case in ('hidden-ink', 'coverage'):
            # A full 8-bit step under zero coverage or over paper leaves
            # the displayed page unchanged but breaks the match with XI.
            unit = full['/BitsPerComponent'] // 8
            assert mask.get_data()[:unit] == full.get_data()[unit:2 * unit] == bytes(unit)
            obj, pos = (full, 0) if case == 'hidden-ink' else (mask, unit)
            data = obj.get_data()
            assert data[pos:pos + unit] == b'\xff' * unit
            changed = data[:pos] + b'\xfe' * unit + data[pos + unit:]
            # The single predicted row uses Up against an all-zero row.
            obj.set_data(b'\x02' + changed if unit == 1 else changed)
        elif case == 'missing-picture':
            del full['/Interpolate']
        elif case == 'missing-mask':
            del mask['/Interpolate']
        elif case == 'smooth-mask':
            mask[N('/Interpolate')] = B(True)
        elif case == 'unused':
            extra = DecodedStreamObject()
            extra.update({k: v for k, v in full.items() if k not in ('/Length', '/Filter')})
            extra.set_data((b'\x02' if '/DecodeParms' in full else b'') + full.get_data())
            pictures[N('/Unused')] = writer._add_object(extra.flate_encode())
        elif case == 'tint':
            half[N('/Decode')] = numbers((0, .49))
        elif case == 'plate':
            full['/ColorSpace'][1] = N('/OtherSpot16')
        elif case == 'moved':
            # All picture evidence still matches. A valid cm changes only
            # placement and must still fail independent page comparison.
            group.set_data(b'1 0 0 1 48 0 cm\n' + group.get_data())
        src, dst = case + '.ai', case + '.svg'
        writer.write(out / src)
        if case in ('hidden-ink', 'coverage'):
            _, _, full, _ = pair(PdfReader(out / src).pages[0])
            assert (full if case == 'hidden-ink' else full['/SMask']).get_data() == changed
        log = export(src, dst)
        compared = 'opens from its PDF page: its own art draws differently' in log
        if case == 'moved':
            assert compared, (case, log[-1000:])
        if not compared or case == 'clone':
            assert 'opens from its PDF page' not in log, (case, log[-1000:])
            check_svg(out / dst, editable=True)
            assert nearest(out / dst) == [case == 'clone'] * len(ROWS), (case, 'unexpected native hint')
        print('PASS', case, 'PDF comparison fallback' if compared else 'native', flush=True)


def precise_resave(out, dll, export):
    rows = {'near-full': (.999999, ALPHA), 'near-paper-flate': (.000001, ROWS['half-flate'][1])}
    generate(out / 'source.pdf', rows=rows)
    export('source.pdf', 'working.svg')
    for src, label in (('working.svg', 'first'), ('first.svg', 'second')):
        log = export(src, label + '.ai', NATIVE)
        assert (WARNING in log) == (label == 'first'), log[-1000:]
        check_pdf(out / (label + '.ai'), editable=label == 'second', rows=rows)
        check_records(out / (label + '.ai'), dll, rows)
        log = export(label + '.ai', label + '.svg')
        assert 'opens from its PDF page' not in log, log[-1000:]
        check_svg(out / (label + '.svg'), editable=True, rows=rows)
        assert all(nearest(out / (label + '.svg'))), (label, 'lost nearest sampling on a fine tint')
    print('PASS fine spot tints and nearest sampling through 16-bit and predicted 8-bit saves', flush=True)

    # A change too small to see on screen must still break the exact match.
    # Removing both nearest hints also rules out recovery from native records.
    for case in ('unchanged', 'other-tint', 'no-hints'):
        writer = PdfWriter(clone_from=out / 'second.ai')
        group, = writer.pages[0]['/Resources']['/XObject'].values()
        pictures = group.get_object()['/Resources']['/XObject']
        image, = [p.get_object() for p in pictures.values() if p.get_object()['/Decode'][1] > .5]
        if case == 'other-tint':
            image[N('/Decode')] = numbers((0, .999998))
        elif case == 'no-hints':
            del image['/Interpolate']
            del image['/SMask']['/Interpolate']
        writer.write(out / (case + '.ai'))
        log = export(case + '.ai', case + '.svg')
        if case != 'unchanged' and 'opens from its PDF page: its own art draws differently' in log:
            continue
        assert 'opens from its PDF page' not in log, log[-1000:]
        check_svg(out / (case + '.svg'), editable=True, rows=rows)
        assert nearest(out / (case + '.svg')) == [case == 'unchanged'] * len(rows), case
    print('PASS native picture matching rejects a changed fine tint and missing hints', flush=True)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--gs', type=Path, help='also check the masked spot and process plates with Ghostscript')
    parser.add_argument('--pdftocairo', type=Path, help='PDF renderer for --only luminosity')
    parser.add_argument('--only', choices=('import', 'print', 'roundtrip', 'native', 'resave', 'tinted-reprint',
                                           'limits', 'luminosity', 'precise-resave'))
    parser.add_argument('--interpolation-controls', nargs='?', const='all', action='append',
                        choices=('all', *INTERPOLATION), help='run all or a named native interpolation control, repeatable')
    args = parser.parse_args()
    if args.only == 'luminosity' and not args.pdftocairo:
        parser.error('--only luminosity requires --pdftocairo')
    if args.interpolation_controls and args.only not in (None, 'native', 'resave'):
        parser.error('--interpolation-controls requires the native stage')
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def export(src, dst, *options, refusal=None):
        command = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        log = (run.stdout + run.stderr).decode(errors='replace')
        if refusal:
            assert run.returncode and not (out / dst).exists() and refusal in log, log[-800:]
        else:
            run.check_returncode()
        return log

    if args.only == 'limits':
        check_limits(out, export)
        return
    if args.only == 'precise-resave':
        precise_resave(out, args.dll_dir.resolve(), export)
        return
    generate(out / 'source.pdf')
    export('source.pdf', 'working.svg')
    ids = check_svg(out / 'working.svg')
    print('PASS straight spot and alpha TIFF words, bound PNG coverage and visible tints', flush=True)
    if args.only == 'luminosity':
        check_luminosity(out, export, args.pdftocairo.resolve(), args.gs, env)
        return
    if args.only in (None, 'print', 'roundtrip'):
        assert WARNING not in export('working.svg', 'print.pdf')
        check_pdf(out / 'print.pdf')
        print('PASS 16-bit Separation and straight soft mask', flush=True)
    if args.only in (None, 'roundtrip'):
        export('print.pdf', 'roundtrip.svg')
        check_svg(out / 'roundtrip.svg')
        export('roundtrip.svg', 'reprint.pdf')
        check_pdf(out / 'reprint.pdf')
        print('PASS Type 4 spot reopen and reprint', flush=True)
    if args.only in (None, 'native', 'resave', 'tinted-reprint'):
        log = export('working.svg', 'native.ai', NATIVE)
        hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(WARNING), log)
        assert len(hits) == 1 and sorted(hits[0].split(', ')) == ids, log[-1000:]
        check_pdf(out / 'native.ai')
        check_records(out / 'native.ai', args.dll_dir.resolve())
        log = export('native.ai', 'native.svg')
        assert 'opens from its PDF page' not in log, log[-1000:]
        check_svg(out / 'native.svg', editable=True)
        print('PASS full-depth AI page, grouped warning and editable XC, XI and alpha', flush=True)
        if args.only == 'tinted-reprint':
            # Print the editable eight-bit pictures without any native records.
            # Both rows have the same plate samples. Only the second has a
            # half tint, which must stay independent of the straight coverage.
            assert WARNING not in export('native.svg', 'print.pdf')
            check_pdf(out / 'print.pdf', editable=True)
            export('print.pdf', 'roundtrip.svg')
            check_svg(out / 'roundtrip.svg', editable=True)
            assert WARNING not in export('roundtrip.svg', 'reprint.pdf')
            check_pdf(out / 'reprint.pdf', editable=True)
            print('PASS eight-bit predicted spot, separate tint and straight coverage after PDF reprint', flush=True)
        if args.only == 'resave':
            # Reopening the first editable XI records reduced both planes to
            # eight bits. The next AI's PDF uses predicted rows for those bytes.
            assert all(nearest(out / 'native.svg'))
            assert WARNING not in export('native.svg', 'second.ai', NATIVE)
            check_pdf(out / 'second.ai', editable=True)
            check_records(out / 'second.ai', args.dll_dir.resolve())
            log = export('second.ai', 'second.svg')
            assert 'opens from its PDF page' not in log, log[-1000:]
            check_svg(out / 'second.svg', editable=True)
            assert all(nearest(out / 'second.svg')), 'nearest sampling lost after a second native save'
            print('PASS nearest sampling, spot tints and coverage after a second native save', flush=True)
        if args.interpolation_controls or args.only == 'resave':
            controls = args.interpolation_controls or ['hidden-ink']
            cases = INTERPOLATION if 'all' in controls else dict.fromkeys(controls)
            interpolation_controls(out, export, cases, 'second' if args.only == 'resave' else 'native')
    if args.only is None:
        check_limits(out, export)
    if args.gs:
        for name in ('source.pdf', 'print.pdf', 'reprint.pdf', 'native.ai', 'second.ai'):
            if (out / name).exists():
                check_plates(out / name, args.gs.resolve(), env, out / (name + '-plates'))


if __name__ == '__main__':
    main()

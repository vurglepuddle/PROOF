# SPDX-License-Identifier: GPL-2.0-or-later
"""Check linked and embedded PNG samples and profiles in print and Illustrator PDF pages."""
import argparse
import base64
import ctypes.util
import os
from pathlib import Path
import re
import runpy
import struct
import subprocess
import xml.etree.ElementTree as ET
import zlib

from pypdf import PdfReader

W, H = 16, 3
LEVELS = (0, 1, 128, 129, 255, 256, 257, 0x1234, 0x7fff, 0x8000, 0x8080, 0x8081, 0xabcd, 0xfeff, 65534, 65535)


def chunk(tag, data):
    return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))


def png(code, depth, profile, keyed=False):
    # Build scanlines ourselves so a library cannot reduce the sample depth.
    header = struct.pack('>IIBBBBB', W, H, depth, code, 0, 0, 0)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header)
    if profile:
        data += chunk(b'iCCP', b'Synthetic\0\0' + zlib.compress(profile))
    n = 1 if code in (0, 4) else 3
    raw, colour, alpha = bytearray(), bytearray(), bytearray()
    if keyed:
        values = (1,) if depth < 8 else (128, 32, 64)[:n] if depth == 8 else (0,) * n
        key = struct.pack(f'>{n}H', *values)
        data += chunk(b'tRNS', key)
        if depth == 8:
            key = bytes(values)
    if code == 3:
        # Both tagged palettes must still use the palette reader.
        entries = (b'\x32\xb0\x18', b'\xfe\x05\x68')
        data += chunk(b'PLTE', b''.join(entries))
        if depth == 1:
            data += chunk(b'tRNS', b'\x80\xff')
    for y in range(H):
        raw.append(0)
        if depth < 8:
            top = 1 if code == 3 else (1 << depth) - 1
            values = [(x + y) & top for x in range(W)]
            step = 8 // depth
            for i in range(0, W, step):
                raw.append(sum(values[i + j] << (8 - depth * (j + 1)) for j in range(step)))
            if code == 3:
                colour.extend(b''.join(entries[v] for v in values))
                if depth == 1:
                    alpha.extend((128, 255)[v] for v in values)
            else:
                colour.extend(v * 255 // top for v in values)
                if keyed:
                    alpha.extend(0 if v == 1 else 255 for v in values)
            continue
        for x in range(W):
            def sample(offset):
                v = LEVELS[(x + y + offset) % len(LEVELS)]
                return struct.pack('>H', v)[:depth // 8]

            # Transparent black and its immediate neighbour differ by one
            # low bit in the first channel. A high-byte key would hide both.
            pixel = sample(0) + (key[depth // 8:] if keyed else b''.join(sample(k * 3) for k in range(1, n)))
            raw.extend(pixel)
            colour.extend(pixel)
            if code in (4, 6):
                raw.extend(sample(8))
                alpha.extend(sample(8))
            if keyed:
                alpha.extend((b'\0' if pixel == key else b'\xff') * (depth // 8))
    data += chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
    return data, (n, max(8, depth), profile, bytes(colour), bytes(alpha))


def palette(width, depth, entries, transparency=b''):
    header = struct.pack('>IIBBBBB', width, H, depth, 3, 0, 0, 0)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'PLTE', b''.join(entries))
    if transparency:
        data += chunk(b'tRNS', transparency)
    mono = set(entries) == {bytes(3), b'\xff' * 3}
    raw, colour, alpha = bytearray(), bytearray(), bytearray()
    for y in range(H):
        indices = [(x + x // 3 + y) % len(entries) for x in range(width)]
        if width == 16 and depth == 1:
            value = (0x8921, 0xfe00, 0x137b)[y]
            indices = [(value >> (15 - k)) & 1 for k in range(width)]
        bits = ''.join(f'{i:0{depth}b}' for i in indices)
        raw.append(0)
        raw.extend(int(bits.ljust((len(bits) + 7) // 8 * 8, '0'), 2).to_bytes((len(bits) + 7) // 8, 'big'))
        if mono:
            row = bytearray((width + 7) // 8)
            for x, index in enumerate(indices):
                if entries[index][0]:
                    row[x // 8] |= 128 >> (x % 8)
            colour.extend(row)
        else:
            colour.extend(b''.join(entries[i] for i in indices))
        if transparency:
            alpha.extend(transparency[i] if i < len(transparency) else 255 for i in indices)
    data += chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
    return data, (1 if mono else 3, 1 if mono else 8, b'', bytes(colour), bytes(alpha))


def painted_images(path):
    images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    pdf = PdfReader(path)
    page = pdf.pages[0]
    return list(images(pdf, page['/Contents'], page['/Resources']))


def check_page(path, expected, *, nearest=False):
    found = painted_images(path)
    assert len(found) == len(expected), (path, len(found), len(expected))
    for obj, (name, width, (n, bits, profile, colour, alpha)) in zip(found, expected):
        space = obj['/ColorSpace']
        if profile:
            assert space[0] == '/ICCBased' and space[1].get_object()['/N'] == n, name
            assert space[1].get_object().get_data() == profile, name
        else:
            assert space == ('/DeviceGray' if n == 1 else '/DeviceRGB'), name
        assert (obj['/Width'], obj['/Height'], obj['/BitsPerComponent']) == (width, H, bits), name
        if bits == 1:
            assert not obj.get('/ImageMask') and '/Mask' not in obj and '/Decode' not in obj, name
        assert obj.get_data() == colour, name
        if alpha:
            mask = obj['/SMask']
            assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == max(bits, 8), name
            assert mask.get_data() == alpha, name
        else:
            assert '/SMask' not in obj, name
        if nearest:
            for plane in (obj, obj['/SMask']) if alpha else (obj,):
                assert plane['/Interpolate'].value is False, (path, name, 'lost nearest sampling')
    return found


def bitonal(width):
    # Fill any PNG padding with ones. The PDF must start a fresh byte for
    # each row, with white as one and the unused low bits cleared.
    header = struct.pack('>IIBBBBB', width, H, 1, 0, 0, 0, 0)
    stride, padding = (width + 7) // 8, -width % 8
    raw, packed, expanded = bytearray(), bytearray(), bytearray()
    for bits in (0x8921, 0x7e02, 0xf013):
        value = (bits >> (16 - width)) << padding
        raw.append(0)
        raw.extend((value | ((1 << padding) - 1)).to_bytes(stride, 'big'))
        packed.extend(value.to_bytes(stride, 'big'))
        expanded.extend(255 if bits & (0x8000 >> x) else 0 for x in range(width))
    data = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(raw)) +
            chunk(b'IEND', b''))
    return data, (1, 8, b'', bytes(expanded), b''), (1, 1, b'', bytes(packed), b'')


def check_mono(out, dll, export, bypass):
    def embedded(data):
        return 'data:image/png;base64,' + base64.b64encode(data).decode('ascii')

    rows, ordinary, packed = [], [], []

    def place(label, width, href, before, after=None, extra='', scale=1):
        rows.append(f'<g transform="translate(0 {H * len(rows)})"><image id="{label}" href="{href}" '
                    f'width="{width * scale}" height="{H * scale}" {extra}/></g>')
        ordinary.append((label, width, before))
        packed.append((label, width, after or before))

    data, before, after = bitonal(W)
    link = out / 'mono.png'
    link.write_bytes(data)
    uri = link.as_uri()
    place('linked', W, uri, before, after)
    place('embedded', W, embedded(data), before, after)
    if not bypass:
        for width in (1, 7, 8, 9, 13):
            payload, full, small = bitonal(width)
            place(f'width-{width}', width, embedded(payload), full, small)
        # The same file can need an untouched version and a packed version.
        place('masked', W, uri, before, extra='mask="url(#fade)"')
        place('assigned', W, uri, before, extra='color-profile="Press"')
        place('marked', W, embedded(data), before, extra='proof:ink-tint="0.25"')
        place('nearest', W, uri, before, extra='style="image-rendering:pixelated"')
        place('smooth', W, uri, before, after, 'style="image-rendering:optimizeQuality"')
        place('smaller', W, uri, before, after, scale=.25)
        _, profile = picture_profiles(dll)
        for label, (payload, expected) in {
                'tagged': png(0, 1, profile), 'keyed': png(0, 1, b'', keyed=True),
                'gamma': (data[:33] + chunk(b'gAMA', struct.pack('>I', 100000)) + data[33:], before),
                'two-bit': png(0, 2, b''), 'four-bit': png(0, 4, b''), 'deep': png(0, 16, b''),
                'alpha': png(4, 8, b''), 'reversed': palette(W, 1, (b'\xff' * 3, bytes(3))),
                'two-colours': palette(W, 1, (b'\x30\x80\x10', b'\xff\x11\x08'))}.items():
            place(label, W, embedded(payload), expected)

    source = out / 'mono.svg'
    mask = '' if bypass else '<defs><mask id="fade"><rect width="16" height="3" fill="#888"/></mask></defs>'
    source.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                      f'width="{W}" height="{H * len(rows)}">{mask}' + ''.join(rows) + '</svg>', encoding='utf-8')
    if bypass:
        check_page(export(source, 'mono.ai', 'ai.native', monoPng1Bit=True), ordinary)
        check_page(export(source, 'latex.pdf', 'pdf.capypdf', '--export-latex', monoPng1Bit=True), ordinary)
        result = 'native AI and LaTeX leave one-bit PNG processing off'
    else:
        check_page(export(source, 'ordinary.pdf', 'pdf.capypdf'), ordinary)
        for name, settings in [('mono', {}), ('combined', dict(jpegGray=80, downsampleGray=96, predictRgbImages=True))]:
            target = export(source, name + '.pdf', 'pdf.capypdf', monoPng1Bit=True, **settings)
            images = check_page(target, packed)
            ids = {}
            for (label, _, _), obj in zip(packed, images):
                if obj['/BitsPerComponent'] == 1:
                    assert obj['/Filter'] == '/FlateDecode' and '/DecodeParms' not in obj, (name, label)
                hint = obj['/Interpolate'].value if '/Interpolate' in obj else None
                assert hint is {'nearest': False, 'smooth': True}.get(label), (name, label, hint)
                ids[label] = obj.indirect_reference.idnum
            assert ids['linked'] == ids['smaller'] != ids['masked'] == ids['assigned'], ids
            assert ids['smooth'] != ids['linked'], ids
        result = 'one-bit gray PNG rows, sampling, placement reuse and exclusions'
    assert link.read_bytes() == data
    print('PASS', result, flush=True)


def check_interpolation(out, export):
    from PIL import Image

    # The same linked file can be printed sharply in one place and smoothly
    # in another. Exercise both the PNG decoder and the CMYK TIFF reader.
    rows, expected = [], []
    for i, (name, mode, pixels, space, hints) in enumerate((
            ('cells.png', 'RGBA', bytes.fromhex('ff000000 00ff0055 0000ffaa ffffffff'), '/DeviceRGB',
             (False, True, None, False)),
            ('plates.tif', 'CMYK', bytes.fromhex('ff000000 00ff0000 0000ff00 000000ff'), '/DeviceCMYK',
             (True, None, False, True)))):
        path = out / name
        picture = Image.frombytes(mode, (2, 2), pixels)
        picture.save(path)
        colour = picture.convert('RGB').tobytes() if mode == 'RGBA' else pixels
        alpha = picture.getchannel('A').tobytes() if mode == 'RGBA' else None
        for j, hint in enumerate(hints):
            style = {False: 'optimizeSpeed', True: 'optimizeQuality', None: 'auto'}[hint]
            rows.append(f'<image x="{j * 80}" y="{i * 80}" width="80" height="80" '
                        f'style="image-rendering:{style}" href="{path.as_uri()}"/>')
            expected.append((name, hint, space, colour, alpha))
    source = out / 'placed.svg'
    source.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="320" height="160">'
                      + ''.join(rows) + '</svg>', encoding='utf-8')
    found = painted_images(export(source, 'print.pdf', 'pdf.capypdf'))
    assert len(found) == len(expected), len(found)
    ids = {}
    for image, (name, hint, space, colour, alpha) in zip(found, expected):
        assert image['/ColorSpace'] == space and image.get_data() == colour, name
        assert ('/SMask' in image) == bool(alpha), name
        if alpha:
            assert image['/SMask'].get_data() == alpha, name
        for plane in (image, image['/SMask']) if alpha else (image,):
            actual = plane['/Interpolate'].value if '/Interpolate' in plane else None
            assert actual is hint, (name, 'expected', hint, 'found', actual)
        obj = image.indirect_reference.idnum
        assert ids.setdefault((name, hint), obj) == obj, (name, hint, 'duplicate image')
    assert len(set(ids.values())) == 6, ids
    print('PASS eight linked PNG and TIFF placements with independent sampling and shared matching images', flush=True)


def private_records(native, dll):
    # Check the editable records independently of the PDF page and the importer's fallback.
    private = PdfReader(native).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    header = b'%AI24_ZStandard_Data'
    assert packed.startswith(header)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    return subprocess.run([zstd, '-dc'], input=packed[len(header):], capture_output=True,
                          check=True, timeout=30).stdout


def check_gray_records(native, dll, editable):
    data = private_records(native, dll)
    assert data.count(b'/DeviceGray XN\n') == len(editable), 'the editable rasters must remain single-channel grey'
    records = list(re.finditer(rb' 8 1 ([01]) (0|16) 1 0 4 4 0 0\n%%BeginData: (\d+)\nXI\n', data))
    assert len(records) == len(editable), len(records)
    for (name, _, (_, _, _, colour, alpha)), record in zip(editable, records):
        assert tuple(map(int, record.groups())) == (int(bool(alpha)), 16 if alpha else 0, W * H + 3), name
        assert data.startswith(colour + alpha + b'\n%%EndData', record.end()), name


def check_depth_warning(out, ids):
    log = (out / 'native.ai.log').read_text(encoding='utf-8', errors='replace')
    hits = re.findall(r'Warning \[([^\]]*)\]: Editable Illustrator pictures were reduced from 16-bit to 8-bit grey', log)
    assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(ids), log[-1000:]


def gray_stripes(alpha, bits=16):
    # The enlarged stripes make a lost nearest hint visible. 65407 is the
    # first coverage value that rounds to 255 when XI stores it in eight bits.
    header = struct.pack('>IIBBBBB', W, H, bits, 4, 0, 0, 0)
    a = alpha.to_bytes(bits // 8, 'big')
    black, white = b'\0' * len(a), b'\xff' * len(a)
    row = b'\0' + (black + a + white + a) * (W // 2)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(row * H)) + chunk(b'IEND', b'')
    return data, (1, bits, b'', (black + white) * (W * H // 2), a * (W * H))


def check_native_gray(out, dll, export, mode):
    def rounded(data):
        return bytes((word + 128) // 257 for word, in struct.iter_unpack('>H', data))

    eight = mode == 'native-gray8'
    opaque = mode == 'native-gray16-opaque'
    if eight:
        cases = {'gray8': png(0, 8, b''), 'gray8alpha': png(4, 8, b''), 'opaque': gray_stripes(255, 8)}
        colour, alpha = cases['gray8alpha'][1][-2:]
        assert colour[8] == 127 and alpha[8] == 0  # Keep grey even at zero coverage.
    elif opaque:
        cases = {f'alpha{v}': gray_stripes(v) for v in (65535, 65407, 65406)}
    else:
        cases = {'gray16': png(0, 16, b''), 'gray16alpha': png(4, 16, b'')}
    rows, full, editable = [], [], []
    for name, (data, expected) in cases.items():
        uri = 'data:image/png;base64,' + base64.b64encode(data).decode('ascii')
        rows.append(f'<image id="{name}" y="{H * 8 * len(rows)}" width="{W * 8}" height="{H * 8}" '
                    f'style="image-rendering:optimizeSpeed" href="{uri}"/>')
        full.append((name, W, expected))
        colour, alpha = expected[-2:]
        editable.append((name, W, expected if eight else (1, 8, b'', rounded(colour), rounded(alpha))))
    source = out / 'placed.svg'
    source.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W * 8}" height="{H * 8 * len(rows)}">'
                      + ''.join(rows) + '</svg>', encoding='utf-8')
    if not opaque:
        check_page(export(source, 'print.pdf', 'pdf.capypdf'), full, nearest=eight)
    native = export(source, 'native.ai', 'ai.native')
    check_page(native, full, nearest=opaque or eight)
    if eight:
        log = (out / 'native.ai.log').read_bytes()
        assert b'Editable Illustrator pictures were reduced' not in log, log[-1000:]
    else:
        check_depth_warning(out, cases)
    if opaque:
        second = export(native, 'second.ai', 'ai.native')
        log = (out / 'second.ai.log').read_bytes()
        assert b'opens from its PDF page' not in log, log[-1000:]
        check_gray_records(native, dll, editable)
        check_page(second, editable, nearest=True)
        native = second
    check_gray_records(native, dll, editable)
    reopened = export(native, 'reopened.pdf', 'pdf.capypdf')
    log = (out / 'reopened.pdf.log').read_bytes()
    assert b'opens from its PDF page' not in log, log[-1000:]
    check_page(reopened, editable, nearest=opaque or eight)
    if eight:
        print('PASS exact grey and straight coverage for G8 and GA8 in PDF, XI and native reprint', flush=True)
    elif opaque:
        print('PASS nearest GA16 masks at 65535, 65407 and 65406 through two native saves', flush=True)
    else:
        print('PASS exact 16-bit grey PNG and alpha in PDF pages, rounded grey XI and native reprint', flush=True)


def picture_profiles(dll):
    helpers = runpy.run_path(str(Path(__file__).with_name('pdf-picture-profiles-smoke.py')))
    library = dll / 'liblcms2-2.dll' if os.name == 'nt' else ctypes.util.find_library('lcms2')
    return helpers['profiles'](library)


def check_native_exclusions(out, dll, export):
    plain, expected = png(0, 16, b'')
    _, gray = picture_profiles(dll)

    def tagged(tag, value):
        return plain[:33] + chunk(tag, value) + plain[33:], expected

    # One eligible picture plus cases which must keep their existing route.
    # An RGB XI on the same sheet intentionally precludes the grey-only hint.
    cases = {'plain': (plain, expected), 'gamma': tagged(b'gAMA', struct.pack('>I', 100000)),
             'srgb': tagged(b'sRGB', b'\0'), 'keyed': png(0, 16, b'', keyed=True),
             'profiled': png(4, 8, gray), 'linked': png(4, 16, b'')}
    rows, full = [], []
    link = out / 'linked-gray16.png'
    for name, (data, wanted) in cases.items():
        if name == 'linked':
            link.write_bytes(data)
            href = link.as_uri()
        else:
            href = 'data:image/png;base64,' + base64.b64encode(data).decode('ascii')
        rows.append(f'<image id="{name}" y="{H * len(rows)}" width="{W}" height="{H}" href="{href}"/>')
        full.append((name, W, wanted))
    source = out / 'placed.svg'
    source.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H * len(rows)}">'
                      + ''.join(rows) + '</svg>', encoding='utf-8')
    native = export(source, 'native.ai', 'ai.native')
    check_page(native, full)
    check_depth_warning(out, ['plain'])
    data = private_records(native, dll)
    assert data.count(b'%AI5_BeginPlace\n') == 1 and link.name.encode() in data
    assert link.read_bytes() == cases['linked'][0]
    assert data.count(b'/DeviceGray XN\n') == 1 and data.count(b'\nXI\n') == 5
    records = list(re.finditer(rb' 8 3 ([01]) (1|17) 1 0 4 4 0 0\n%%BeginData: (\d+)\nXI\n', data))
    assert len(records) == 4, len(records)
    for name, record in zip(('gamma', 'srgb', 'keyed', 'profiled'), records):
        alpha = cases[name][1][-1]
        if name == 'keyed':
            # The transparent key is zero. Its neighbour one must stay opaque.
            alpha = alpha[::2]
        assert tuple(map(int, record.groups())) == (int(bool(alpha)), 17 if alpha else 1, 3 * W * H + 3), name
        assert data.startswith(alpha + b'\n%%EndData', record.end() + 3 * W * H), name
    print('PASS native grey PNG eligibility, gAMA, sRGB, tRNS, iCCP and linked picture', flush=True)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument('--only-interpolation', action='store_true', help='check repeated links in one PDF')
    selection.add_argument('--only', choices=('native-gray8', 'native-gray16', 'native-gray16-opaque',
                                             'native-gray16-exclusions', 'mono', 'mono-bypass'))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    dll = args.dll_dir.resolve()
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(dll) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def export(source, name, extension, *options, **settings):
        dest = out / name
        if settings:
            prefs = ET.Element('inkscape')
            group = ET.SubElement(prefs, 'group', id='extensions')
            for key, value in settings.items():
                group.set('org.inkscape.output.pdf.capypdf.' + key, str(value).lower())
            ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        command = [args.inkscape.resolve(), source, '--export-extension=org.inkscape.output.' + extension,
                   *options, '--export-filename=' + str(dest)]
        p = subprocess.run(command, cwd=out, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        (out / (name + '.log')).write_bytes(p.stdout + p.stderr)
        p.check_returncode()
        assert b'Error [' not in p.stdout + p.stderr, p.stderr[-800:]
        return dest

    if args.only_interpolation:
        check_interpolation(out, export)
        return
    if args.only in ('mono', 'mono-bypass'):
        check_mono(out, dll, export, args.only == 'mono-bypass')
        return
    if args.only == 'native-gray16-exclusions':
        check_native_exclusions(out, dll, export)
        return
    if args.only:
        check_native_gray(out, dll, export, args.only)
        return

    rgb, gray = picture_profiles(dll)
    rows, expected = [], []

    def place(name, width, data, wanted):
        path = out / (name + '.png')
        path.write_bytes(data)
        uri = 'data:image/png;base64,' + base64.b64encode(data).decode('ascii')
        for kind, href in (('link', path.as_uri()), ('embed', uri)):
            oid = name + '-' + kind
            rows.append(f'<image id="{oid}" y="{H * len(rows)}" width="{width}" height="{H}" href="{href}"/>')
            expected.append((oid, width, wanted))

    def add(code, depth, tagged=True, keyed=False):
        profile = (gray if code in (0, 4) else rgb) if tagged else b''
        name = f'png-{code}-{depth}' + ('-icc' if tagged else '') + ('-key' if keyed else '')
        place(name, W, *png(code, depth, profile, keyed))

    for code in (0, 4, 2, 6):
        add(code, 16)
        add(code, 16, tagged=False)
        add(code, 8)
    for code in (0, 2):
        add(code, 16, keyed=True)
        add(code, 8, keyed=True)
    for depth in (1, 2, 4):
        add(0, depth)
        add(0, depth, keyed=True)
        add(0, depth, tagged=False)
    add(3, 1)
    add(3, 2)
    bw = (bytes(3), b'\xff' * 3)
    colors = (b'\x32\xb0\x18', b'\xfe\x05\x68', b'\x80\x80\x80', b'\x1e\x48\xfc')
    for width in (1, 7, 8, 9, 13, 16):
        place(f'mono-{width}', width, *palette(width, 1, bw))
        place(f'negative-{width}', width, *palette(width, 1, bw[::-1]))
    place('bw-partial', 9, *palette(9, 1, bw, b'\x40'))
    place('color', 16, *palette(16, 1, colors[:2]))
    place('color-partial', 13, *palette(13, 1, colors[:2], b'\x00'))
    place('color-three', 13, *palette(13, 2, colors[:3], b'\x31'))
    place('color-four', 13, *palette(13, 8, colors, b'\xff\x40\x80\0'))
    source = out / 'placed.svg'
    source.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H * len(rows)}">'
                      + ''.join(rows) + '</svg>', encoding='utf-8')
    for name, extension in (('print.pdf', 'pdf.capypdf'), ('native.ai', 'ai.native')):
        check_page(export(source, name, extension), expected)
        print('PASS', name, len(rows), 'PNG placements with exact samples, coverage and profiles', flush=True)


if __name__ == '__main__':
    main()

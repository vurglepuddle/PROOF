# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify exact gray and CMYK samples with matching and mixed-depth PDF soft masks."""
import argparse
import base64
import hashlib
import io
import json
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
from pypdf.generic import (ArrayObject as A, BooleanObject as B, ByteStringObject, ContentStream, DecodedStreamObject,
                           DictionaryObject as D, FloatObject as F, NameObject as N, NumberObject as I)

W, H = 128, 24
LEVELS = (0, 1, 128, 129, 255, 256, 257, 0x1234, 0x7fff, 0x8000, 0x8080, 0x8081, 0xabcd, 0xfeff, 65534, 65535)
ROWS = ('gray', 'gray-flate', 'process', 'black-flate')
ICC = ('process-icc-8bit', 'black-icc-8bit-flate', 'process-icc-flate', 'black-icc')
ICC_MIXED = ('process-icc-8-mask', 'black-icc-flate-8-mask')
ICC_COVERAGE = ('process-icc-8-colour', 'black-icc-flate-8-colour')
ICC_KEEP = ('process-icc-range', 'process-icc-broken', 'process-icc-8bit-broken', 'process-icc-8-mask',
            'process-icc-8-colour', 'process-icc-inverted', 'process-icc-matte', 'process-icc-mask-smooth')
CAL = ('gray-icc-8bit', 'gray-icc-flate', 'gray-cal-flate-8bit', 'gray-cal')
CAL_KEEP = ('gray-icc-broken', 'gray-icc-8bit-broken', 'gray-icc-range', 'gray-icc-alternate', 'gray-cal-8bit-indexed',
            'gray-cal-gamma', 'gray-cal-inverted', 'gray-cal-8bit-matte', 'gray-icc-size', 'gray-icc-8bit-mask-smooth')
MIXED = ('gray-8-mask', 'gray-flate-8-mask', 'process-8-mask', 'black-flate-8-mask')
COVERAGE = ('gray-8-colour', 'gray-flate-8-colour', 'process-8-colour', 'black-flate-8-colour')
KEEP = ('gray-8-mask', 'gray-8-colour', 'gray-matte', 'gray-inverted', 'gray-nested', 'gray-size',
        'process-8-mask', 'process-8-colour', 'process-colour-smooth', 'process-mask-smooth', 'process-params',
        'gray-short', 'gray-extra', 'process-mask-short', 'process-mask-extra',
        'gray-short-8-colour', 'gray-matte-8-colour', 'process-mask-short-8-colour', 'process-params-8-colour')
PROOF = '{urn:x-proof:document:1}'
NATIVE = '--export-extension=org.inkscape.output.ai.native'
GRAY_HELPERS = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))


def planes(name, editable=False):
    # Colour varies independently of coverage, including white, black and
    # adjacent values that differ only in the discarded low byte.
    indices = [(x // 8 + 3 * (y // 8)) % 16 for y in range(H) for x in range(W)]
    # Distinct masks catch a correct coverage plane applied to the wrong picture.
    shift = next((3 * group.index(name) for group in (ICC, ICC_MIXED, ICC_COVERAGE, MIXED, COVERAGE)
                  if name in group), 0)
    if name.startswith('gray-cal'):
        shift = 3  # Same alpha for both depths, distinct from the ICC pair.
    alpha = [LEVELS[(i + shift) % 16] for i in indices]
    gray = name.startswith('gray')
    black = name.startswith('black')
    n = 1 if gray else 4
    ink = [0 if black and c < 3 else LEVELS[(i + 5 * c + 7) % 16] for i in indices for c in range(n)]
    if name.endswith('-luminosity'):
        # Sixteen flat tones at full, half and zero coverage.
        if gray:
            ink = [4369 * (x // 8) for x in range(W)] * H
        else:
            patches = [(0, 0, 0, k) for k in (0, 32, 64, 96, 128, 160, 192, 255)]
            patches += [(255, 0, 0, 0), (0, 255, 0, 0), (0, 0, 255, 0), (0, 255, 255, 0),
                        (255, 0, 255, 0), (255, 255, 0, 0), (128, 128, 128, 0), (160, 120, 80, 192)]
            ink = [257 * c for x in range(W) for c in patches[x // 8]] * H
        alpha = [(65535, 0x8001, 0)[y // 8] for y in range(H) for x in range(W)]
    if name.endswith('-distinct'):
        ink[0] = 0x3434  # Only the comparison pair differs under zero coverage.
    if name in ICC + ICC_MIXED + ICC_COVERAGE and not black:
        # Full red under zero coverage and green under partial coverage.
        ink[:8] = [0, 65535, 65535, 0, 65535, 0, 65535, 0]
        alpha[:2] = [0, 0x8001]

    def plane(samples):
        if editable:
            return bytes((v + 128) // 257 for v in samples)
        return struct.pack(f'>{len(samples)}H', *samples)

    return n, plane(ink), plane(alpha)


def generate(path, rows, *, device_reference=False, gray_profile=None):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W, H * len(rows))
    images = D()
    profiles = {}

    def cal_gray(gamma=1):
        return A([N('/CalGray'), D({N('/WhitePoint'): A([F(.9642), I(1), F(.8249)]), N('/Gamma'): I(gamma)})])

    def icc_space(name, channels):
        kind = name.rsplit('-', 1)[1] if name.endswith(('-broken', '-range', '-alternate')) else 'valid'
        if (channels, kind) not in profiles:
            press = Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc'
            profile = DecodedStreamObject()
            alternate = N('/DeviceGray' if channels == 1 else '/DeviceCMYK')
            profile.update({N('/N'): I(channels), N('/Alternate'): cal_gray() if kind == 'alternate' else alternate})
            data = gray_profile if channels == 1 else press.read_bytes()
            profile.set_data(b'not an ICC profile' if kind == 'broken' else data)
            if kind == 'range':
                profile[N('/Range')] = A([I(0), I(1)] * (channels - 1) + [I(0), I(2)])
            profiles[channels, kind] = A([N('/ICCBased'), writer._add_object(profile)])
        return profiles[channels, kind]

    def stream(data, channels, depth=16, width=W):
        obj = DecodedStreamObject()
        obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/Width'): I(width),
                    N('/Height'): I(H), N('/BitsPerComponent'): I(depth),
                    N('/ColorSpace'): N('/DeviceGray' if channels == 1 else '/DeviceCMYK')})
        obj.set_data(data if depth == 16 else data[::2])
        return obj

    for i, name in enumerate(rows):
        n, colour, alpha = planes(name)
        variant = name.removesuffix('-8-colour')
        if variant == 'gray-short':
            colour = colour[:-2] if name.endswith('-8-colour') else colour[:-1]
        if name == 'gray-extra':
            colour += b'x'
        if variant == 'process-mask-short':
            alpha = alpha[:-1]
        if name == 'process-mask-extra':
            alpha += b'x'
        depth = 8 if '-8bit' in name else 16
        obj = stream(colour, n, 8 if name.endswith('-8-colour') else depth)
        mask = stream(alpha, 1, 8 if name.endswith('-8-mask') else depth)
        if '-icc' in name and not device_reference:
            obj[N('/ColorSpace')] = icc_space(name, n)
        elif '-cal' in name and not device_reference:
            space = cal_gray(0 if name.endswith('-gamma') else 1)
            if name.endswith('-indexed'):
                space = A([N('/Indexed'), space, I(255), ByteStringObject(bytes(range(256)))])
            obj[N('/ColorSpace')] = space
        if '-flate' in name:
            obj[N('/Decode')] = A([I(0), I(1)] * n)
            mask[N('/Decode')] = A([I(0), I(1)])
            mask = mask.flate_encode()
        elif variant.endswith('-matte'):
            mask[N('/Matte')] = A([I(0)] * n)
        elif name.endswith('-inverted'):
            obj[N('/Decode')] = A([I(1), I(0)] * n)
        elif name == 'gray-nested':
            mask[N('/SMask')] = writer._add_object(stream(alpha, 1))
        elif name.endswith('-size'):
            mask = stream(alpha[:len(alpha) // 2], 1, width=W // 2)
        elif name.endswith('-smooth'):
            (mask if name.endswith('mask-smooth') else obj)[N('/Interpolate')] = B(True)
        elif variant == 'process-params':
            mask = mask.flate_encode()
            mask[N('/DecodeParms')] = D({N('/Predictor'): I(1)})
        obj[N('/SMask')] = writer._add_object(mask)
        images[N(f'/P{i}')] = writer._add_object(obj.flate_encode() if '-flate' in name else obj)
    content = DecodedStreamObject()
    content.set_data(''.join(f'q {W} 0 0 {H} 0 {H * (len(rows) - i - 1)} cm /P{i} Do Q\n'
                             for i in range(len(rows))).encode('ascii'))
    page[N('/Resources')] = D({N('/XObject'): images})
    page[N('/Contents')] = writer._add_object(content)
    writer.write(path)


def retained(node, expected_profile=None):
    # Read the strip ourselves. Pillow can reduce a grey+alpha TIFF to eight bits.
    assert node.attrib[PROOF + 'samples-for']
    data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
    assert data[:4] == b'II*\0'
    offset, = struct.unpack_from('<I', data, 4)
    count, = struct.unpack_from('<H', data, offset)
    tags, profile = {}, None
    for j in range(count):
        tag, kind, length, value = struct.unpack_from('<HHII', data, offset + 2 + 12 * j)
        tags[tag] = value
        if tag == 258:
            assert kind == 3 and 1 <= length <= 5
            bits = offset + 2 + 12 * j + 8 if length <= 2 else value
            tags[tag] = struct.unpack_from(f'<{length}H', data, bits)
        if tag == 34675:
            assert kind == 7 and value + length <= len(data)
            profile = data[value:value + length]
    assert profile == expected_profile, node.attrib['id']
    return tags, zlib.decompress(data[tags[273]:tags[273] + tags[279]])


def preview(node, calibrated=False):
    href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
    data = base64.b64decode(href.split(',', 1)[1])
    if calibrated:
        binding = hashlib.sha256(data).hexdigest()[:16]
        assert node.attrib[PROOF + 'samples-for'] == node.attrib[PROOF + 'calibrated-gray'] == binding
        assert PROOF + 'ink' not in node.attrib
    else:
        assert PROOF + 'calibrated-gray' not in node.attrib
    with Image.open(io.BytesIO(data)) as png:
        return png.convert('RGBA')


def check_svg(path, rows=ROWS, gray_profile=None):
    tree = ET.parse(path)
    nodes = tree.findall('.//{http://www.w3.org/2000/svg}image')
    masks = tree.findall('.//{http://www.w3.org/2000/svg}mask')
    assert len(nodes) == len(rows) and not masks, (len(nodes), 'pictures', len(masks), 'separate masks')
    groups = {1: set(), 4: set()}
    previews = []
    for name, node in zip(rows, nodes):
        n, colour, alpha = planes(name)
        assert 'mask' not in node.attrib and node.attrib[PROOF + 'samples-for']
        png = preview(node, gray_profile is not None)
        assert png.getchannel('A').tobytes() == alpha[::2], name
        if gray_profile:
            previews.append(png.tobytes())
        tags, raw = retained(node, gray_profile if '-icc' in name else None)
        assert (tags[256], tags[257], tags[262], tags[277], tags[338]) == (W, H, 1 if n == 1 else 5, n + 1, 2)
        if '-8bit' in name:
            assert tags[258] == (8,) * (n + 1)
            assert raw[n::n + 1] == alpha[::2], name
            assert bytes(v for k, v in enumerate(raw) if k % (n + 1) != n) == colour[::2], name
            continue
        groups[n].add(node.attrib['id'])
        assert tags[258] == (16,) * (n + 1)
        words = struct.unpack(f'<{W * H * (n + 1)}H', raw)
        assert words[n::n + 1] == struct.unpack(f'>{W * H}H', alpha), name
        assert tuple(v for k, v in enumerate(words) if k % (n + 1) != n) == struct.unpack(f'>{W * H * n}H', colour), name
    if gray_profile:
        assert previews[::2] == previews[1::2], 'calibrated 16-bit preview differs from its high-byte control'
    return groups, {node.attrib['id'] for node in nodes}


def check_pdf(path, editable=False, rows=ROWS):
    images = GRAY_HELPERS['pdf_images']
    reader = PdfReader(path)
    page = reader.pages[0]
    found = list(images(reader, page['/Contents'], page['/Resources']))
    assert len(found) == len(rows)
    for name, obj in zip(rows, found):
        n, colour, alpha = planes(name, editable and '-8bit' not in name)
        if '-8bit' in name:
            colour, alpha = colour[::2], alpha[::2]
        assert obj['/ColorSpace'] == ('/DeviceGray' if n == 1 else '/DeviceCMYK'), name
        mask = obj['/SMask']
        assert mask['/ColorSpace'] == '/DeviceGray'
        for image, data, components in ((obj, colour, n), (mask, alpha, 1)):
            bits = 8 if editable or '-8bit' in name else 16
            assert (image['/Width'], image['/Height'], image['/BitsPerComponent']) == (W, H, bits)
            assert image.get('/Decode', [0, 1] * components) == [0, 1] * components
            assert image.get_data() == data, (name, path)


def check_plane(node, n, depth, expected, profile=None):
    tags, raw = retained(node, profile)
    assert tags[277] == n and 338 not in tags
    assert tags[258] == (depth,) * n
    if depth == 16:
        assert struct.unpack(f'<{W * H * n}H', raw) == struct.unpack(f'>{W * H * n}H', expected)
    else:
        assert raw == expected[::2]


def centres(dll, path, rows):
    tool = dll / ('pdftoppm.exe' if os.name == 'nt' else 'pdftoppm')
    p = subprocess.run([tool, '-png', '-singlefile', '-r', '288', path], capture_output=True,
                       timeout=30, check=True, stdin=subprocess.DEVNULL)
    with Image.open(io.BytesIO(p.stdout)) as result:
        assert result.size == (W * 4, H * len(rows) * 4)
        return [result.getpixel((4 * x + 2, 4 * y + 2)) for y in range(H * len(rows)) for x in range(W)]


def placed_picture_pairs(path):
    reader = PdfReader(path)
    page = reader.pages[0]
    images = GRAY_HELPERS['pdf_images']

    def placed(contents, resources, mask=None):
        # Follow the painted form and the active graphics state at that
        # invocation. Merely finding both planes in Resources is insufficient.
        saved = []
        for args, op in ContentStream(contents, reader).operations:
            if op == b'q':
                saved.append(mask)
            elif op == b'Q':
                mask = saved.pop()
            elif op == b'gs':
                state = resources['/ExtGState'][args[0]]
                if '/SMask' in state:
                    soft = state['/SMask']
                    assert soft['/S'] == '/Luminosity'
                    group = soft['/G']
                    mask, = images(reader, group, group['/Resources'])
            elif op == b'Do':
                obj = resources['/XObject'][args[0]]
                if obj['/Subtype'] == '/Image':
                    yield obj, mask
                else:
                    yield from placed(obj, obj['/Resources'], mask)

    return list(placed(page['/Contents'], page['/Resources']))


def check_separate_pdf(path, rows):
    found = placed_picture_pairs(path)
    assert len(found) == len(rows)
    for name, (obj, mask) in zip(rows, found):
        n, colour, alpha = planes(name)
        wide_mask = name.endswith('-8-colour')
        assert mask is not None, (path, name)
        assert obj['/ColorSpace'] == ('/DeviceGray' if n == 1 else '/DeviceCMYK')
        assert obj['/BitsPerComponent'] == (8 if wide_mask else 16)
        assert obj.get_data() == (colour[::2] if wide_mask else colour), name
        assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == (16 if wide_mask else 8)
        assert mask.get_data() == (alpha if wide_mask else alpha[::2]), name


def check_mixed(out, dll, export, wide_mask, *, icc=False, gray_profile=None):
    """Keep both planes of different depths editable separately."""
    prefix = 'coverage' if wide_mask else 'mixed'
    rows = COVERAGE if wide_mask else MIXED
    if icc:
        prefix = 'icc-' + prefix
        rows = ICC_COVERAGE if wide_mask else ICC_MIXED
    elif gray_profile:
        prefix = 'calibrated-' + prefix
        rows = tuple(name + ('-8-colour' if wide_mask else '-8-mask') for name in ('gray-icc-flate', 'gray-cal'))
    source, svg, printed = prefix + '.pdf', prefix + '.svg', prefix + '-print.pdf'
    generate(out / source, rows, gray_profile=gray_profile)
    export(source, svg)
    tree = ET.parse(out / svg)
    ns = '{http://www.w3.org/2000/svg}'
    nodes = [node for node in tree.iter(ns + 'image') if 'mask' in node.attrib]
    assert len(nodes) == len(rows)

    for name, node in zip(rows, nodes):
        n, colour, alpha = planes(name)
        check_plane(node, n, 8 if wide_mask else 16, colour, gray_profile if '-icc' in name else None)
        if gray_profile:
            assert preview(node, True).getchannel('A').getextrema() == (255, 255)
        ref = re.fullmatch(r'url\(#([^)]+)\)', node.attrib['mask'])[1]
        cover = tree.find(f".//{ns}mask[@id='{ref}']/{ns}image")
        assert PROOF + 'calibrated-gray' not in cover.attrib
        if wide_mask:
            check_plane(cover, 1, 16, alpha)
        else:
            assert PROOF + 'samples' not in cover.attrib
        href = cover.get('href') or cover.attrib['{http://www.w3.org/1999/xlink}href']
        with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
            assert png.mode == 'L' and png.tobytes() == alpha[::2], name

    if wide_mask:
        # A mask is neutral coverage even in a CMYK document. A retained
        # gray picture outside a mask may instead preview as black ink.
        export(svg, prefix + '.png', f'--export-width={4 * W}', '--export-background-opacity=0')
        with Image.open(out / (prefix + '.png')) as picture:
            assert picture.size == (4 * W, 4 * H * len(rows))
            shown = picture.getchannel('A')
            target = b''.join(planes(name)[2][::2] for name in rows)
            assert bytes(shown.getpixel((4 * x + 2, 4 * y + 2))
                         for y in range(H * len(rows)) for x in range(W)) == target

    log = export(svg, printed)
    if gray_profile:
        GRAY_HELPERS['check_warning'](log, {node.attrib['id'] for node in nodes})
    check_separate_pdf(out / printed, rows)

    reference = source
    if icc or gray_profile:
        # Print keeps the original ink amounts. Render those exact samples as
        # device values so the viewer does not apply the calibration first.
        reference = prefix + '-device.pdf'
        generate(out / reference, rows, device_reference=True)
    assert centres(dll, out / reference, rows) == centres(dll, out / printed, rows)
    export(svg, prefix + '.ai', NATIVE, refusal='pictures in opacity masks')
    label = ' ICCBased CMYK' if icc else ' calibrated gray' if gray_profile else ''
    print('PASS' + label, 'separate 16-bit', 'coverage' if wide_mask else 'inks',
          'with exact printed sample centres and native refusal', flush=True)


def interpolation(out, export):
    # Picture and coverage each have their own /Interpolate. Keep smooth
    # masks separate and let the exact nearest pair fold into straight alpha.
    cases = (('gray-cal', True, None), ('gray', False, None), ('gray-8bit', False, False),
             ('gray-cal-8bit', True, False), ('process-8bit', False, True), ('gray-8bit', True, True))
    generate(out / 'planes.pdf', [name for name, _, _ in cases])
    writer = PdfWriter(clone_from=out / 'planes.pdf')
    objects = writer.pages[0]['/Resources']['/XObject']
    for i, (_, smooth, coverage) in enumerate(cases):
        image = objects[f'/P{i}']
        image[N('/Interpolate')] = B(smooth)
        if coverage is None:
            del image['/SMask']
        else:
            image['/SMask'][N('/Interpolate')] = B(coverage)
    writer.write(out / 'hints.pdf')

    export('hints.pdf', 'working.svg')
    tree = ET.parse(out / 'working.svg')
    ns = '{http://www.w3.org/2000/svg}'
    masks = {mask.attrib['id']: mask.find('.//' + ns + 'image') for mask in tree.iter(ns + 'mask')}
    artwork = [node for node in tree.iter(ns + 'image') if node not in masks.values()]
    assert len(artwork) == len(cases), len(artwork)
    mismatches = []

    def check_svg(node, smooth, label):
        want = 'optimizeQuality' if smooth else 'optimizeSpeed'
        if 'image-rendering:' + want not in node.get('style', ''):
            mismatches.append((label, 'SVG', want, node.get('style')))

    for node, (name, smooth, coverage) in zip(artwork, cases):
        check_svg(node, smooth, name)
        if coverage is not None and (smooth or coverage):
            ref = re.fullmatch(r'url\(#([^)]+)\)', node.attrib['mask'])[1]
            check_svg(masks[ref], coverage, name + ' mask')
        else:
            assert 'mask' not in node.attrib, name

    log = export('working.svg', 'printed.pdf')
    GRAY_HELPERS['check_warning'](log, {node.attrib['id'] for node, (name, _, _) in zip(artwork, cases)
                                       if '-cal' in name})
    found = placed_picture_pairs(out / 'printed.pdf')
    assert len(found) == len(cases), len(found)

    def check_pdf_hint(obj, smooth, label):
        flag = obj.get('/Interpolate')
        if not isinstance(flag, B) or flag.value != smooth:
            mismatches.append((label, 'PDF', smooth, flag))

    for (picture, mask), (name, smooth, coverage) in zip(found, cases):
        n, colour, alpha = planes(name)
        depth = 8 if '-8bit' in name else 16
        assert picture['/ColorSpace'] == ('/DeviceGray' if n == 1 else '/DeviceCMYK'), name
        assert picture['/BitsPerComponent'] == depth and picture.get_data() == (colour[::2] if depth == 8 else colour)
        check_pdf_hint(picture, smooth, name)
        if coverage is not None and not smooth and not coverage:
            assert mask is None
            mask = picture['/SMask']
        else:
            assert '/SMask' not in picture, name
        if coverage is None:
            assert mask is None
        else:
            assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == 8, name
            assert mask.get_data() == alpha[::2], name
            check_pdf_hint(mask, coverage, name + ' mask')
    assert not mismatches, mismatches
    print('PASS explicit nearest and smooth hints on six pictures and four coverage planes through SVG and PDF')


def mask_reprint(out, dll, export):
    # Different depths force the first export to put the coverage in a
    # separate luminosity Form. Reopen that PDF, not the original pair.
    rows = (MIXED[0], MIXED[3], COVERAGE[1], COVERAGE[2])
    generate(out / 'mixed.pdf', rows)
    export('mixed.pdf', 'working.svg')
    export('working.svg', 'first.pdf')
    check_separate_pdf(out / 'first.pdf', rows)
    export('first.pdf', 'reopened.svg')
    tree = ET.parse(out / 'reopened.svg')
    ns = '{http://www.w3.org/2000/svg}'
    targets = [node for node in tree.iter() if node.get('mask', '').startswith('url(#')]
    assert len(targets) == len(rows), len(targets)
    for name, target in zip(rows, targets):
        n, colour, alpha = planes(name)
        wide_mask = name in COVERAGE
        picture, = target.iter(ns + 'image')
        assert PROOF + 'samples' in picture.attrib, (name, 'lost visible samples')
        check_plane(picture, n, 8 if wide_mask else 16, colour)
        ref = re.fullmatch(r'url\(#([^)]+)\)', target.attrib['mask'])[1]
        mask, = tree.findall(f".//{ns}mask[@id='{ref}']//{ns}image")
        assert PROOF + 'ink' not in mask.attrib and PROOF + 'calibrated-gray' not in mask.attrib
        if wide_mask:
            check_plane(mask, 1, 16, alpha)
        else:
            assert PROOF + 'samples' not in mask.attrib
        href = mask.get('href') or mask.attrib['{http://www.w3.org/1999/xlink}href']
        with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as png:
            assert png.mode == 'L' and png.tobytes() == alpha[::2], name
    assert tree.getroot().get(PROOF + 'color-mode') == 'CMYK'
    export('reopened.svg', 'second.pdf')
    check_separate_pdf(out / 'second.pdf', rows)
    assert centres(dll, out / 'first.pdf', rows) == centres(dll, out / 'second.pdf', rows)
    print('PASS separate gray coverage and visible gray and CMYK samples after PDF reopen and reprint', flush=True)


def mask_guards(out, export, exe, env):
    # A visible spot picture with its own soft mask, followed by mask
    # artwork that must never register an ink or retain print colours.
    cases = ('pair', 'spot', 'process', 'calibrated', 'reversed', 'smooth', 'short', 'alpha', 'transfer')
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W, H * len(cases))
    states, pictures, commands = D(), D(), []
    gray = N('/DeviceGray')
    _, levels, alpha = planes('gray')

    def picture(space, samples):
        image = DecodedStreamObject()
        image.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/Width'): I(W),
                      N('/Height'): I(H), N('/BitsPerComponent'): I(16), N('/ColorSpace'): space})
        image.set_data(samples)
        return image

    def spot(name):
        curve = D({N('/FunctionType'): I(2), N('/Domain'): A([I(0), I(1)]), N('/N'): I(1),
                   N('/C0'): A([I(0)] * 4), N('/C1'): A([I(1), I(0), I(0), I(0)])})
        return A([N('/Separation'), N(name), N('/DeviceCMYK'), curve])

    for i, case in enumerate(cases):
        subject = picture(gray, levels)
        artwork = picture(gray, alpha)
        if case == 'pair':
            subject = picture(spot('/Printed'), levels)
            subject[N('/SMask')] = writer._add_object(picture(gray, alpha))
            artwork[N('/Decode')] = A([I(0), I(1)])
        elif case == 'spot':
            artwork[N('/ColorSpace')] = spot('/Hidden')
        elif case == 'process':
            artwork = picture(N('/DeviceCMYK'), planes('process')[1])
        elif case == 'calibrated':
            artwork[N('/ColorSpace')] = A([N('/CalGray'), D({N('/WhitePoint'): A([I(1)] * 3)})])
        elif case == 'reversed':
            artwork[N('/Decode')] = A([I(1), I(0)])
        elif case == 'smooth':
            artwork[N('/Interpolate')] = B(True)
        elif case == 'short':
            artwork.set_data(alpha[:-1])
        group = DecodedStreamObject()
        group.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Form'), N('/BBox'): A([I(0)] * 2 + [I(1)] * 2),
                      N('/Group'): D({N('/S'): N('/Transparency'), N('/I'): B(True), N('/CS'): N('/DeviceRGB')}),
                      N('/Resources'): D({N('/XObject'): D({N('/Art'): writer._add_object(artwork)})})})
        group.set_data(b'/Art Do\n')
        soft = D({N('/S'): N('/Alpha' if case == 'alpha' else '/Luminosity'), N('/G'): writer._add_object(group)})
        if case == 'transfer':
            soft[N('/TR')] = D({N('/FunctionType'): I(2), N('/Domain'): A([I(0), I(1)]), N('/N'): I(2)})
        states[N(f'/G{i}')] = D({N('/SMask'): soft})
        pictures[N(f'/P{i}')] = writer._add_object(subject)
        commands.append(f'q {W} 0 0 {H} 0 {H * (len(cases) - i - 1)} cm /G{i} gs /P{i} Do Q')
    contents = DecodedStreamObject()
    contents.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Contents')] = writer._add_object(contents)
    page[N('/Resources')] = D({N('/ExtGState'): states, N('/XObject'): pictures})
    writer.write(out / 'guards.pdf')
    export('guards.pdf', 'guards.svg')
    tree = ET.parse(out / 'guards.svg')
    ns = '{http://www.w3.org/2000/svg}'
    masks = list(tree.iter(ns + 'mask'))
    assert len(masks) == len(cases), len(masks)
    for case, mask in zip(cases, masks):
        art, = mask.iter(ns + 'image')
        assert PROOF + 'ink' not in art.attrib and PROOF + 'calibrated-gray' not in art.attrib, case
        if case == 'pair':
            check_plane(art, 1, 16, alpha)
        else:
            assert PROOF + 'samples' not in art.attrib, case
    printed, = [n for n in tree.iter(ns + 'image') if PROOF + 'ink' in n.attrib]
    assert printed.attrib[PROOF + 'ink'] == 'Printed'
    tags, _ = retained(printed)
    assert tags[258] == (16, 16) and tags[338] == 2
    result = subprocess.run([exe, '--preflight=print', out / 'guards.svg'], cwd=out, env=env, capture_output=True,
                            timeout=60, check=True, stdin=subprocess.DEVNULL)
    report = json.loads(result.stdout)
    assert report['spot_inks'] == [{'name': 'Printed', 'pages': [1], 'unplaced': False}], report
    assert not report['spot_inks_truncated']
    export('guards.pdf', 'converted.svg', '--pdf-convert-colors')
    converted = list(ET.parse(out / 'converted.svg').iter(ns + 'image'))
    assert converted and all(PROOF + 'samples' not in n.attrib and PROOF + 'ink' not in n.attrib for n in converted)
    print('PASS visible masked spot only in preflight, mask artwork exclusions and explicit conversion', flush=True)


def luminosity_masks(out, export, gray_profile, pdftocairo):
    rows = ('gray-cal-8bit-luminosity', 'gray-icc-luminosity', 'gray-8bit-luminosity', 'gray-luminosity')
    generate(out / 'source.pdf', rows, gray_profile=gray_profile)
    export('source.pdf', 'pictures.svg')
    ns = '{http://www.w3.org/2000/svg}'
    nodes = ET.parse(out / 'pictures.svg').findall('.//' + ns + 'image')
    assert len(nodes) == len(rows)
    # As ordinary artwork the same images must print their original levels.
    log = export('pictures.svg', 'pictures.pdf')
    check_pdf(out / 'pictures.pdf', rows=rows)
    GRAY_HELPERS['check_warning'](log, {node.attrib['id'] for node in nodes[:2]})
    print('PASS visible artwork keeps DeviceGray and warns only for calibrated pictures', flush=True)

    # Use each picture, including its own straight alpha, as the artwork of
    # an SVG luminosity mask. Keep the PNG and its sample binding unchanged.
    ET.register_namespace('', ns[1:-1])
    ET.register_namespace('proof', PROOF[1:-1])
    ET.register_namespace('xlink', 'http://www.w3.org/1999/xlink')
    height = H * len(rows)
    root = ET.Element(ns + 'svg', width=str(W), height=str(height))
    defs = ET.SubElement(root, ns + 'defs')
    expected = []
    for i, node in enumerate(nodes):
        png = preview(node, i < 2)
        box = dict(x='0', y=str(i * H), width=str(W), height=str(H))
        mask = ET.SubElement(defs, ns + 'mask', id=f'm{i}', maskUnits='userSpaceOnUse', **box)
        node.attrib.pop('transform', None)
        node.attrib.update(box)
        mask.append(node)
        ET.SubElement(root, ns + 'rect', fill='black', mask=f'url(#m{i})', **box)
        # Centres of 8x8 blocks avoid the antialiasing at their edges.
        # Black on white should darken by the preview luminance times alpha.
        for y in range(4, H, 8):
            for x in range(4, W, 8):
                r, g, b, a = png.getpixel((x, y))
                luma = (109 * r + 366 * g + 37 * b) / 512
                expected.append((i, x, y, 255 - round(luma * a / 255)))
    ET.ElementTree(root).write(out / 'masks.svg', encoding='utf-8')
    export('masks.svg', 'canvas.png', '--export-background=white', f'--export-width={4 * W}')
    log = export('masks.svg', 'masks.pdf')
    subprocess.run([pdftocairo, '-scale-to-x', str(4 * W), '-scale-to-y', str(4 * height), '-png', '-singlefile',
                    out / 'masks.pdf', out / 'page'], check=True, timeout=30, stdin=subprocess.DEVNULL)
    with Image.open(out / 'canvas.png') as canvas, Image.open(out / 'page.png') as page:
        assert canvas.size == page.size == (4 * W, 4 * height)
        canvas, page = canvas.convert('RGB'), page.convert('RGB')
        differences = []
        for i, x, y, target in expected:
            point = (4 * x + 2, 4 * (i * H + y) + 2)
            shown, printed = canvas.getpixel(point), page.getpixel(point)
            if any(max(a, b, target) - min(a, b, target) > 2 for a, b in zip(shown, printed)):
                differences.append((rows[i], x, y, target, shown, printed))
        assert not differences, (len(differences), differences[:4])
    assert 'Grey levels were kept without their calibration' not in log, log[-1000:]
    print('PASS calibrated and DeviceGray luminosity masks agree at', len(expected), 'block centres', flush=True)


def cmyk_luminosity_masks(out, export, pdftocairo):
    rows = ('process-8bit-luminosity', 'process-icc-8bit-luminosity',
            'process-luminosity', 'process-icc-flate-luminosity')
    generate(out / 'source.pdf', rows)
    export('source.pdf', 'pictures.svg')
    check_svg(out / 'pictures.svg', rows)
    ns = '{http://www.w3.org/2000/svg}'
    xlink = 'http://www.w3.org/1999/xlink'
    ET.register_namespace('', ns[1:-1])
    ET.register_namespace('proof', PROOF[1:-1])
    ET.register_namespace('xlink', xlink)
    nodes = ET.parse(out / 'pictures.svg').findall('.//' + ns + 'image')
    height = H * len(rows)
    root = ET.Element(ns + 'svg', width=str(W), height=str(2 * height))
    root.set(PROOF + 'color-mode', 'CMYK')
    root.set(PROOF + 'color-profile', 'Press')
    defs = ET.SubElement(root, ns + 'defs')
    press = Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc'
    ET.SubElement(defs, ns + 'color-profile', name='Press').set(f'{{{xlink}}}href', press.as_uri())
    for i, node in enumerate(nodes):
        box = dict(x='0', y=str(i * H), width=str(W), height=str(H))
        mask = ET.SubElement(defs, ns + 'mask', id=f'm{i}', maskUnits='userSpaceOnUse', **box)
        node.attrib.pop('transform', None)
        node.attrib.update(box)
        mask.append(node)
        ET.SubElement(root, ns + 'rect', fill='white', mask=f'url(#m{i})', **box)
        ET.SubElement(root, ns + 'image', dict(node.attrib, id=f'visible{i}', y=str(height + i * H)))
    ET.ElementTree(root).write(out / 'masks.svg', encoding='utf-8')
    export('masks.svg', 'canvas.png', '--export-background-opacity=0', f'--export-width={4 * W}')
    export('masks.svg', 'masks.pdf')
    check_pdf(out / 'masks.pdf', rows=rows)
    print('PASS visible CMYK and straight alpha keep every sample at both depths', flush=True)
    subprocess.run([pdftocairo, '-transp', '-png', '-singlefile', '-r', '384', out / 'masks.pdf', out / 'page'],
                   check=True, timeout=30, stdin=subprocess.DEVNULL)
    with Image.open(out / 'canvas.png') as canvas, Image.open(out / 'page.png') as page:
        assert canvas.size == page.size == (4 * W, 8 * height)
        canvas, page = canvas.convert('RGBA'), page.getchannel('A')
        differences = []
        for i, name in enumerate(rows):
            for y in range(4, H, 8):
                for x in range(4, W, 8):
                    px, py = 4 * x + 2, 4 * (i * H + y) + 2
                    shown, printed = canvas.getpixel((px, py))[3], page.getpixel((px, py))
                    # The lower copy shows these numbers through the current
                    # press. Check mask coverage against that lightness.
                    r, g, b, a = canvas.getpixel((px, py + 4 * height))
                    assert a == (255, 128, 0)[y // 8], (name, x, y, a)
                    svg = round((109 * r + 366 * g + 37 * b) * a / (512 * 255))
                    assert abs(shown - svg) <= 2, (name, x, y, shown, svg)
                    if abs(printed - shown) > 2:
                        differences.append((abs(printed - shown), name, x, y, shown, printed))
        assert not differences, (len(differences), sorted(differences, reverse=True)[:5])
    print('PASS DeviceCMYK and ICCBased masks follow press lightness and alpha at 192 block centres', flush=True)


def comparison_cases(out, export, gray_profile):
    # The two eight-bit pictures differ in just one fully transparent pixel.
    rows = (CAL[0], CAL[1], CAL[2] + '-distinct', CAL[3])
    generate(out / 'source.pdf', rows, gray_profile=gray_profile)
    export('source.pdf', 'working.svg')
    export('working.svg', 'native.ai', NATIVE)
    check_pdf(out / 'native.ai', rows=rows)
    # Change only the PDF view of the file. The unchanged clone first proves
    # that rewriting the container still permits the original XI hint.
    for case in ('clone', 'hidden-gray', 'coverage', 'unpaired', 'smooth-picture', 'smooth-mask',
                 'missing-hint', 'missing-mask', 'moved'):
        writer = PdfWriter(clone_from=out / 'native.ai')
        page = writer.pages[0]
        group, = page['/Resources']['/XObject'].values()
        group = group.get_object()
        first, wide, second, last = GRAY_HELPERS['pdf_images'](writer, group, group['/Resources'])
        for image in (first, wide, second, last):
            for obj in (image, image['/SMask']):
                assert isinstance(obj['/Interpolate'], B) and not obj['/Interpolate'].value
        mask = wide['/SMask']
        if case == 'hidden-gray':
            assert mask.get_data()[:2] == b'\0\0' and wide.get_data()[:2] == b'\x12\x34'
            wide.set_data(b'\x13\x35' + wide.get_data()[2:])
        elif case == 'coverage':
            # One rounded step on a white pixel leaves its appearance unchanged.
            pos = 2 * (W // 2)
            alpha = mask.get_data()
            assert wide.get_data()[pos:pos + 2] == b'\xff\xff' and alpha[pos:pos + 2] == b'\x7f\xff'
            mask.set_data(alpha[:pos] + b'\x7e\xfe' + alpha[pos + 2:])
        elif case == 'unpaired':
            # Both plane multisets still match XI. Only their pairing is wrong.
            a, b = first.get_data(), second.get_data()
            left, right = first['/SMask'].get_data(), second['/SMask'].get_data()
            assert left != right and left[0] == right[0] == 0 and a[0] != b[0] and a[1:] == b[1:]
            first.set_data(b)
            second.set_data(a)
        elif case == 'smooth-picture':
            wide[N('/Interpolate')] = B(True)
        elif case == 'smooth-mask':
            mask[N('/Interpolate')] = B(True)
        elif case == 'missing-hint':
            del mask['/Interpolate']
        elif case == 'missing-mask':
            del wide['/SMask']
        elif case == 'moved':
            # Matched samples must never bypass the independent appearance test.
            group.set_data(b'1 0 0 1 32 0 cm\n' + group.get_data())
        src, dst = case + '.ai', case + '.svg'
        writer.write(out / src)
        log = export(src, dst)
        if case == 'clone':
            assert 'opens from its PDF page' not in log, log[-1000:]
            nodes = ET.parse(out / dst).findall('.//{http://www.w3.org/2000/svg}image')
            assert len(nodes) == len(rows) and all(node.get('image-rendering') == 'optimizeSpeed' or
                re.search(r'image-rendering\s*:\s*optimizeSpeed\b', node.get('style', '')) for node in nodes)
        else:
            assert 'opens from its PDF page: its own art draws differently' in log, (case, log[-1000:])
        print('PASS', case, 'native nearest' if case == 'clone' else 'PDF comparison fallback', flush=True)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=('matched', 'mixed', 'coverage', 'interpolation', 'mask-reprint', 'mask-guards', 'icc', 'icc-mixed',
                                           'calibrated', 'calibrated-mixed', 'calibrated-comparison',
                                           'calibrated-luminosity', 'cmyk-luminosity'))
    parser.add_argument('--pdftocairo', type=Path, help='PDF renderer for the luminosity checks')
    args = parser.parse_args()
    if args.only in ('calibrated-luminosity', 'cmyk-luminosity') and not args.pdftocairo:
        parser.error(f'--only {args.only} requires --pdftocairo')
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

    gray_profile = None
    dll = args.dll_dir.resolve()
    if args.only == 'interpolation':
        interpolation(out, export)
        return
    if args.only == 'mask-reprint':
        mask_reprint(out, dll, export)
        return
    if args.only == 'mask-guards':
        mask_guards(out, export, args.inkscape.resolve(), env)
        return
    if args.only and args.only.startswith('calibrated'):
        helper = runpy.run_path(str(Path(__file__).with_name('pdf-picture-profiles-smoke.py')))
        gray_profile = helper['profiles'](dll / 'liblcms2-2.dll' if os.name == 'nt' else 'liblcms2.so.2')[1]
    if args.only == 'calibrated-luminosity':
        luminosity_masks(out, export, gray_profile, args.pdftocairo.resolve())
        return
    if args.only == 'cmyk-luminosity':
        cmyk_luminosity_masks(out, export, args.pdftocairo.resolve())
        return
    if args.only == 'calibrated-comparison':
        comparison_cases(out, export, gray_profile)
        return
    for group in ('mixed', 'coverage'):
        if args.only in (None, group, 'icc-mixed', 'calibrated-mixed'):
            check_mixed(out, dll, export, group == 'coverage', icc=args.only == 'icc-mixed', gray_profile=gray_profile)
    if args.only not in (None, 'matched', 'icc', 'calibrated'):
        return
    icc = args.only == 'icc'
    rows, keep = (ICC, ICC_KEEP) if icc else (ROWS, KEEP)
    if gray_profile:
        rows, keep = CAL, CAL_KEEP
    generate(out / 'source.pdf', rows, gray_profile=gray_profile)
    export('source.pdf', 'working.svg')
    groups, ids = check_svg(out / 'working.svg', rows, gray_profile)
    pdf_log = export('working.svg', 'print.pdf')
    check_pdf(out / 'print.pdf', rows=rows)
    log = export('working.svg', 'native.ai', NATIVE)
    check_pdf(out / 'native.ai', rows=rows)
    if gray_profile:
        for report in (pdf_log, log):
            GRAY_HELPERS['check_warning'](report, ids)
            assert 'omit their embedded grey ICC profiles' not in report, report[-1000:]
    for n, text in ((1, '16-bit to 8-bit grey'), (4, '16 to 8 bits per CMYK channel')):
        hits = re.findall(r'Warning \[([^\]]*)\]: Editable Illustrator pictures were reduced from ' + text, log)
        if groups[n]:
            assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(groups[n]), log[-1000:]
        else:
            assert not hits, hits
    if icc:
        print('PASS ICCBased CMYK and K-only with exact straight 8/16-bit coverage in SVG and both PDF pages', flush=True)
    elif gray_profile:
        print('PASS ICCBased and CalGray previews, exact 8/16-bit gray and alpha, grouped calibration warnings', flush=True)
    else:
        print('PASS exact 16-bit gray, CMYK, K-only and straight mask bytes in SVG and both PDF pages', flush=True)
    log = export('native.ai', 'reopened.svg')
    assert 'opens from its PDF page' not in log, log[-1000:]
    export('reopened.svg', 'reopened.pdf')
    check_pdf(out / 'reopened.pdf', editable=True, rows=rows)
    export('working.svg', 'old.ai', '--export-extension=org.inkscape.output.ai.legacy7',
           refusal='picture transparency (Illustrator 7)')
    print('PASS grouped warnings, native rounded colour and coverage, Illustrator 7 refusal', flush=True)
    generate(out / 'limits.pdf', keep, gray_profile=gray_profile)
    export('limits.pdf', 'separate.svg')
    tree = ET.parse(out / 'separate.svg')
    ns = '{http://www.w3.org/2000/svg}'
    nodes = [node for node in tree.iter(ns + 'image') if node.get('mask', '').startswith('url(#')]
    assert len(nodes) == len(keep), (len(nodes), 'separate masks', len(keep), 'expected')
    for name, node in zip(keep, nodes):
        ref = re.fullmatch(r'url\(#([^)]+)\)', node.attrib['mask'])[1]
        cover = tree.find(f".//{ns}mask[@id='{ref}']/{ns}image")
        assert (PROOF + 'samples' in cover.attrib) == (name in COVERAGE + ICC_COVERAGE), name
    export('separate.svg', 'limits.ai', NATIVE, refusal='pictures in opacity masks')
    print('PASS', len(keep), 'unsupported or malformed pairs stay separate and refuse native output')


if __name__ == '__main__':
    main()

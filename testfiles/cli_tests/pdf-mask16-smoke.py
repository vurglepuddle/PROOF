# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify exact gray and CMYK samples with matching and mixed-depth PDF soft masks."""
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
from pypdf.generic import (ArrayObject as A, BooleanObject as B, ContentStream, DecodedStreamObject,
                           DictionaryObject as D, NameObject as N, NumberObject as I)

W, H = 128, 24
LEVELS = (0, 1, 128, 129, 255, 256, 257, 0x1234, 0x7fff, 0x8000, 0x8080, 0x8081, 0xabcd, 0xfeff, 65534, 65535)
ROWS = ('gray', 'gray-flate', 'process', 'black-flate')
ICC = ('process-icc-8bit', 'black-icc-8bit-flate', 'process-icc-flate', 'black-icc')
ICC_MIXED = ('process-icc-8-mask', 'black-icc-flate-8-mask')
ICC_COVERAGE = ('process-icc-8-colour', 'black-icc-flate-8-colour')
ICC_KEEP = ('process-icc-range', 'process-icc-broken', 'process-icc-8bit-broken', 'process-icc-8-mask',
            'process-icc-8-colour', 'process-icc-inverted', 'process-icc-matte', 'process-icc-mask-smooth')
MIXED = ('gray-8-mask', 'gray-flate-8-mask', 'process-8-mask', 'black-flate-8-mask')
COVERAGE = ('gray-8-colour', 'gray-flate-8-colour', 'process-8-colour', 'black-flate-8-colour')
KEEP = ('gray-8-mask', 'gray-8-colour', 'gray-matte', 'gray-inverted', 'gray-nested', 'gray-size',
        'process-8-mask', 'process-8-colour', 'process-colour-smooth', 'process-mask-smooth', 'process-params',
        'gray-short', 'gray-extra', 'process-mask-short', 'process-mask-extra',
        'gray-short-8-colour', 'gray-matte-8-colour', 'process-mask-short-8-colour', 'process-params-8-colour')
PROOF = '{urn:x-proof:document:1}'
NATIVE = '--export-extension=org.inkscape.output.ai.native'


def planes(name, editable=False):
    # Colour varies independently of coverage, including white, black and
    # adjacent values that differ only in the discarded low byte.
    indices = [(x // 8 + 3 * (y // 8)) % 16 for y in range(H) for x in range(W)]
    # Distinct masks catch a correct coverage plane applied to the wrong picture.
    shift = next((3 * group.index(name) for group in (ICC, ICC_MIXED, ICC_COVERAGE, MIXED, COVERAGE)
                  if name in group), 0)
    alpha = [LEVELS[(i + shift) % 16] for i in indices]
    gray = name.startswith('gray')
    black = name.startswith('black')
    n = 1 if gray else 4
    ink = [0 if black and c < 3 else LEVELS[(i + 5 * c + 7) % 16] for i in indices for c in range(n)]
    if name in ICC + ICC_MIXED + ICC_COVERAGE and not black:
        # Full red under zero coverage and green under partial coverage.
        ink[:8] = [0, 65535, 65535, 0, 65535, 0, 65535, 0]
        alpha[:2] = [0, 0x8001]

    def plane(samples):
        if editable:
            return bytes((v + 128) // 257 for v in samples)
        return struct.pack(f'>{len(samples)}H', *samples)

    return n, plane(ink), plane(alpha)


def generate(path, rows, *, device_reference=False):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(W, H * len(rows))
    images = D()
    profiles = {}

    def icc_space(name):
        kind = 'broken' if name.endswith('-broken') else 'range' if name.endswith('-range') else 'valid'
        if kind not in profiles:
            press = Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc'
            profile = DecodedStreamObject()
            profile.update({N('/N'): I(4), N('/Alternate'): N('/DeviceCMYK')})
            profile.set_data(b'not an ICC profile' if kind == 'broken' else press.read_bytes())
            if kind == 'range':
                profile[N('/Range')] = A([I(0), I(1)] * 3 + [I(0), I(2)])
            profiles[kind] = A([N('/ICCBased'), writer._add_object(profile)])
        return profiles[kind]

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
            obj[N('/ColorSpace')] = icc_space(name)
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
        elif name == 'gray-size':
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


def check_svg(path, rows=ROWS):
    tree = ET.parse(path)
    nodes = tree.findall('.//{http://www.w3.org/2000/svg}image')
    masks = tree.findall('.//{http://www.w3.org/2000/svg}mask')
    assert len(nodes) == len(rows) and not masks, (len(nodes), 'pictures', len(masks), 'separate masks')
    groups = {1: set(), 4: set()}
    for name, node in zip(rows, nodes):
        n, colour, alpha = planes(name)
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
        raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
        if '-8bit' in name:
            assert n == 4 and struct.unpack_from('<5H', data, tags[258]) == (8,) * 5
            assert raw[4::5] == alpha[::2] and bytes(v for k, v in enumerate(raw) if k % 5 != 4) == colour[::2], name
            continue
        groups[n].add(node.attrib['id'])
        assert tags[258] == 16 | (16 << 16) if n == 1 else struct.unpack_from('<5H', data, tags[258]) == (16,) * 5
        words = struct.unpack(f'<{W * H * (n + 1)}H', raw)
        assert words[n::n + 1] == struct.unpack(f'>{W * H}H', alpha), name
        assert tuple(v for k, v in enumerate(words) if k % (n + 1) != n) == struct.unpack(f'>{W * H * n}H', colour), name
    return groups


def check_pdf(path, editable=False, rows=ROWS):
    images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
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


def check_mixed(out, dll, export, wide_mask, *, icc=False):
    """Keep both planes of different depths editable separately."""
    prefix = 'coverage' if wide_mask else 'mixed'
    rows = COVERAGE if wide_mask else MIXED
    if icc:
        prefix = 'icc-' + prefix
        rows = ICC_COVERAGE if wide_mask else ICC_MIXED
    source, svg, printed = prefix + '.pdf', prefix + '.svg', prefix + '-print.pdf'
    generate(out / source, rows)
    export(source, svg)
    tree = ET.parse(out / svg)
    ns = '{http://www.w3.org/2000/svg}'
    nodes = [node for node in tree.iter(ns + 'image') if 'mask' in node.attrib]
    assert len(nodes) == len(rows)

    def check_tiff(node, n, depth, expected):
        assert node.attrib[PROOF + 'samples-for']
        data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        assert data[:4] == b'II*\0'
        offset, = struct.unpack_from('<I', data, 4)
        count, = struct.unpack_from('<H', data, offset)
        tags = {tag: value for tag, _, _, value in
                (struct.unpack_from('<HHII', data, offset + 2 + 12 * j) for j in range(count))}
        assert tags[277] == n and 338 not in tags
        bits = (tags[258],) if n == 1 else struct.unpack_from('<4H', data, tags[258])
        assert bits == (depth,) * n
        raw = zlib.decompress(data[tags[273]:tags[273] + tags[279]])
        if depth == 16:
            assert struct.unpack(f'<{W * H * n}H', raw) == struct.unpack(f'>{W * H * n}H', expected)
        else:
            assert raw == expected[::2]

    for name, node in zip(rows, nodes):
        n, colour, alpha = planes(name)
        check_tiff(node, n, 8 if wide_mask else 16, colour)
        ref = re.fullmatch(r'url\(#([^)]+)\)', node.attrib['mask'])[1]
        cover = tree.find(f".//{ns}mask[@id='{ref}']/{ns}image")
        if wide_mask:
            check_tiff(cover, 1, 16, alpha)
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

    export(svg, printed)
    reader = PdfReader(out / printed)
    page = reader.pages[0]
    images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']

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

    found = list(placed(page['/Contents'], page['/Resources']))
    assert len(found) == len(rows)
    for name, (obj, mask) in zip(rows, found):
        n, colour, alpha = planes(name)
        assert obj['/ColorSpace'] == ('/DeviceGray' if n == 1 else '/DeviceCMYK')
        assert obj['/BitsPerComponent'] == (8 if wide_mask else 16)
        assert obj.get_data() == (colour[::2] if wide_mask else colour), name
        assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == (16 if wide_mask else 8)
        assert mask.get_data() == (alpha if wide_mask else alpha[::2]), name

    def centres(file):
        tool = dll / ('pdftoppm.exe' if os.name == 'nt' else 'pdftoppm')
        p = subprocess.run([tool, '-png', '-singlefile', '-r', '288', out / file], capture_output=True,
                           timeout=30, check=True, stdin=subprocess.DEVNULL)
        with Image.open(io.BytesIO(p.stdout)) as result:
            assert result.size == (W * 4, H * len(rows) * 4)
            return [result.getpixel((4 * x + 2, 4 * y + 2)) for y in range(H * len(rows)) for x in range(W)]

    reference = source
    if icc:
        # Print keeps the original ink amounts. Render those exact samples as
        # DeviceCMYK so the viewer does not convert the source profile first.
        reference = prefix + '-device.pdf'
        generate(out / reference, rows, device_reference=True)
    assert centres(reference) == centres(printed)
    export(svg, prefix + '.ai', NATIVE, refusal='pictures in opacity masks')
    print('PASS' + (' ICCBased CMYK' if icc else ''), 'separate 16-bit', 'coverage' if wide_mask else 'inks',
          'with exact printed sample centres and native refusal', flush=True)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=('matched', 'mixed', 'coverage', 'icc', 'icc-mixed'))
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

    for group in ('mixed', 'coverage'):
        if args.only in (None, group, 'icc-mixed'):
            check_mixed(out, args.dll_dir.resolve(), export, group == 'coverage', icc=args.only == 'icc-mixed')
    if args.only not in (None, 'matched', 'icc'):
        return
    icc = args.only == 'icc'
    rows, keep = (ICC, ICC_KEEP) if icc else (ROWS, KEEP)
    generate(out / 'source.pdf', rows)
    export('source.pdf', 'working.svg')
    groups = check_svg(out / 'working.svg', rows)
    export('working.svg', 'print.pdf')
    check_pdf(out / 'print.pdf', rows=rows)
    log = export('working.svg', 'native.ai', NATIVE)
    check_pdf(out / 'native.ai', rows=rows)
    for n, text in ((1, '16-bit to 8-bit grey'), (4, '16 to 8 bits per CMYK channel')):
        hits = re.findall(r'Warning \[([^\]]*)\]: Editable Illustrator pictures were reduced from ' + text, log)
        if groups[n]:
            assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(groups[n]), log[-1000:]
        else:
            assert not hits, hits
    if icc:
        print('PASS ICCBased CMYK and K-only with exact straight 8/16-bit coverage in SVG and both PDF pages', flush=True)
    else:
        print('PASS exact 16-bit gray, CMYK, K-only and straight mask bytes in SVG and both PDF pages', flush=True)
    log = export('native.ai', 'reopened.svg')
    assert 'opens from its PDF page' not in log, log[-1000:]
    export('reopened.svg', 'reopened.pdf')
    check_pdf(out / 'reopened.pdf', editable=True, rows=rows)
    export('working.svg', 'old.ai', '--export-extension=org.inkscape.output.ai.legacy7',
           refusal='picture transparency (Illustrator 7)')
    print('PASS grouped warnings, native rounded colour and coverage, Illustrator 7 refusal', flush=True)
    generate(out / 'limits.pdf', keep)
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

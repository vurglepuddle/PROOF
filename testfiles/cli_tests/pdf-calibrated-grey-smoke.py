# SPDX-License-Identifier: GPL-2.0-or-later
"""Check calibration in a working SVG and the exact levels and warnings of print copies."""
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


def wide_calibration(out, exe, profile, run):
    # Pair each wide row with the same high bytes through the ordinary
    # 8-bit reader. Adjacent low bits must survive print even when invisible.
    words = (0, 1, 0x0081, 0x3f00, 0x7f00, 0x7f01, 0x8000, 0xab00, 65534, 65535)
    width = len(words)
    raw = struct.pack(f'>{width}H', *words)
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'

    def icc(data):
        obj = DecodedStreamObject()
        obj.update({N('/N'): I(1), N('/Alternate'): N('/DeviceGray')})
        obj.set_data(data)
        return A([N('/ICCBased'), writer._add_object(obj)])

    managed = icc(profile)
    cal = A([N('/CalGray'), D({N('/WhitePoint'): A([F(.9642), F(1), F(.8249)]), N('/Gamma'): F(1)})])
    # A scaled range must take the high-byte fallback. Broken ICC data
    # must never opt into a calibrated preview or a profile-loss warning.
    pairs = [('icc', managed, (0, 1)), ('cal-reverse', cal, (1, 0)),
             ('icc-scaled', managed, (.25, .75)), ('cal-scaled', cal, (.75, .25)),
             ('broken', icc(b'no profile'), (.25, .75))]
    height = 12 * (2 * len(pairs) + 1)
    page = writer.add_blank_page(12 * width, height)
    images, commands = D(), []
    for name, space, decode in pairs:
        for bits in (8, 16):
            obj = DecodedStreamObject()
            obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): space,
                        N('/Width'): I(width), N('/Height'): I(1), N('/BitsPerComponent'): I(bits)})
            if decode != (0, 1):
                obj[N('/Decode')] = A(F(v) for v in decode)
            obj.set_data(raw if bits == 16 else raw[::2])
            index = len(commands)
            images[N(f'/P{index}')] = writer._add_object(obj.flate_encode() if space is cal else obj)
            commands.append(f'q {12 * width} 0 0 12 0 {height - 12 * (index + 1)} cm /P{index} Do Q')
    commands.append('0 0 0 1 k 0 0 12 12 re f')  # select a CMYK document press
    contents = DecodedStreamObject()
    contents.set_data(('\n'.join(commands) + '\n').encode('ascii'))
    page[N('/Contents')] = writer._add_object(contents)
    page[N('/Resources')] = D({N('/XObject'): images})
    source, svg = out / 'source.pdf', out / 'working.svg'
    writer.write(source)
    run('import', exe, source, '--export-filename=' + str(svg))

    root = ET.parse(svg).getroot()
    assert root.get(PROOF + 'color-mode') == 'CMYK'
    nodes = root.findall('.//{http://www.w3.org/2000/svg}image')
    assert len(nodes) == 2 * len(pairs), len(nodes)
    affected, wide, expected, errors = set(), set(), [], []
    for i, (name, space, (low, high)) in enumerate(pairs):
        previews = []
        for j, node in enumerate(nodes[2 * i:2 * i + 2]):
            oid = node.attrib['id']
            if name != 'broken':
                affected.add(oid)
            href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
            png = base64.b64decode(href.split(',', 1)[1])
            binding = hashlib.sha256(png).hexdigest()[:16]
            assert node.get(PROOF + 'samples-for') == binding, (name, j)
            assert node.get(PROOF + 'calibrated-gray') == (None if name == 'broken' else binding), (name, j)
            with Image.open(io.BytesIO(png)) as preview:
                assert preview.size == (width, 1)
                previews.append(preview.convert('RGBA').tobytes())
            data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
            with Image.open(io.BytesIO(data)) as retained:
                assert retained.size == (width, 1) and retained.tag_v2[262] == 1 and 338 not in retained.tag_v2
                assert retained.info.get('icc_profile') == (profile if space is managed else None), (name, j)
                bits, = retained.tag_v2[258]
                actual = retained.tobytes('raw', 'I;16B') if bits == 16 else retained.tobytes()
            if j == 0:
                assert bits == 8 and len(actual) == width
                assert max(abs(value - (255 * low + v * (high - low))) for value, v in zip(actual, raw[::2])) <= 1
                expected.append((8, actual))
            else:
                if (low, high) in ((0, 1), (1, 0)):
                    wide.add(oid)
                    expected.append((16, raw if low == 0 else bytes(255 - v for v in raw)))
                else:
                    expected.append(expected[-1])
                print(name, 'retained bits', bits, 'samples', actual.hex(), flush=True)
                if (bits, actual) != expected[-1]:
                    errors.append((name, bits, actual.hex(), expected[-1][0], expected[-1][1].hex()))
        assert previews[0] == previews[1], (name, 'preview differs from high-byte control')
    assert not errors, errors

    depth_warning = r'Warning \[([^\]]*)\]: Editable Illustrator pictures were reduced from 16-bit to 8-bit grey\.'
    for dest, options in (('print.pdf', ()), ('native.ai', ('--export-extension=org.inkscape.output.ai.native',))):
        path = out / dest
        log = run(dest, exe, svg, *options, '--export-filename=' + str(path))
        check_warning(log, affected)
        hits = re.findall(depth_warning, log)
        if options:
            assert len(hits) == 1 and sorted(hits[0].split(', ')) == sorted(wide), log[-1000:]
        else:
            assert not hits, log[-1000:]
        assert 'omit their embedded grey ICC profiles' not in log, log[-1000:]
        reader = PdfReader(path)
        page, = reader.pages
        painted = list(pdf_images(reader, page['/Contents'], page['/Resources']))
        assert len(painted) == len(expected), (dest, len(painted))
        for i, (obj, (bits, samples)) in enumerate(zip(painted, expected)):
            assert obj['/ColorSpace'] == '/DeviceGray' and obj.get('/Decode', [0, 1]) == [0, 1], (dest, i)
            assert (obj['/Width'], obj['/Height'], obj['/BitsPerComponent']) == (width, 1, bits), (dest, i)
            assert obj.get_data() == samples and '/SMask' not in obj and '/Mask' not in obj, (dest, i)
        print('PASS', dest, 'calibrated previews, exact grey words, high-byte fallbacks and grouped warnings')


def embedded_illustrator(out, exe, profile, psd, run):
    # Directly placed originals differ from a calibrated PDF import. The PDF
    # page keeps the profile even when an editable XI raster loses it.
    ramp = Image.frombytes('L', (64, 4), pixels(GREYS))
    tagged = out / 'linked.tif'
    ramp.save(tagged, icc_profile=profile)
    plain = io.BytesIO()
    ramp.save(plain, format='TIFF')

    def uri(data, mime='image/tiff'):
        return 'data:' + mime + ';base64,' + base64.b64encode(data).decode('ascii')

    rows = [('tagged', uri(tagged.read_bytes())), ('merged', uri(psd(ramp, profile), 'image/vnd.adobe.photoshop')),
            ('plain', uri(plain.getvalue())), ('linked', tagged.as_uri())]

    def source(name, placements):
        path = out / (name + '.svg')
        images = ''.join(f'<image id="{oid}" width="320" height="20" y="{20 * i}" href="{href}"/>'
                         for i, (oid, href) in enumerate(placements))
        path.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                        f'proof:color-mode="CMYK" width="320" height="{20 * len(placements)}">{images}</svg>',
                        encoding='utf-8')
        return path

    def page(path):
        reader = PdfReader(path)
        first = reader.pages[0]
        painted = list(pdf_images(reader, first['/Contents'], first['/Resources']))
        assert len(painted) == len(rows)
        for (oid, _), obj in zip(rows, painted):
            assert obj.get_data() == ramp.tobytes(), oid
            space = obj['/ColorSpace']
            if oid == 'plain':
                assert space == '/DeviceGray'
            else:
                assert space[0] == '/ICCBased' and space[1].get_object()['/N'] == 1, oid
                assert space[1].get_object().get_data() == profile, oid

    placed = source('placed', rows)
    pdf = out / 'placed.pdf'
    warning = 'Editable Illustrator pictures omit their embedded grey ICC profiles.'
    assert warning not in run('placed-pdf', exe, placed, '--export-filename=' + str(pdf))
    page(pdf)
    for route, src in (('native', placed), ('legacy7', source('embedded', rows[:-1]))):
        ai = out / (route + '.ai')
        log = run(route, exe, src, '--export-extension=org.inkscape.output.ai.' + route, '--export-filename=' + str(ai))
        hits = re.findall(r'Warning \[([^\]]*)\]: ' + re.escape(warning), log)
        assert len(hits) == 1 and set(hits[0].split(', ')) == {'tagged', 'merged'}, log[-1000:]
        if route == 'native':
            page(ai)
            reopened = out / 'reopened.svg'
            log = run('reopen', exe, ai, '--export-filename=' + str(reopened))
            assert 'opens from its PDF page' not in log, log[-1000:]
            nodes = ET.parse(reopened).findall('.//{http://www.w3.org/2000/svg}image')
            assert len(nodes) == len(rows)
            for node in nodes[:-1]:
                data = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
                with Image.open(io.BytesIO(data)) as retained:
                    assert retained.mode == 'L' and retained.tobytes() == ramp.tobytes()
                    assert not retained.info.get('icc_profile')
            linked = nodes[-1].get('href') or nodes[-1].attrib['{http://www.w3.org/1999/xlink}href']
            assert linked.endswith(tagged.name)
        else:
            data = ai.read_bytes().replace(b'\r\n', b'\n')
            records = [bytes.fromhex(block.replace(b'%', b'').decode('ascii'))
                       for block in re.findall(rb'\nXI\n((?:%[0-9A-F]+\n)+)%%EndData', data)]
            assert records == [ramp.tobytes()] * 3
        print('PASS', route, 'one warning for embedded grey TIFF and PSD, original levels and profiles on PDF pages')


def reprint_icc(out, exe, profiles, alternate, run, preferences):
    """Only current, usable one-channel profiles may follow a picture into another PDF."""
    rgb, gray = profiles
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    rows = ('plain', 'direct', 'indexed', 'alpha16', 'cal', 'wrong-size', 'rgb', 'empty', 'old-marker',
            'alternate', 'swapped', 'stale-token', 'missing-token', 'changed-levels')
    eligible = {'direct', 'indexed', 'alpha16', 'alternate'}
    page = writer.add_blank_page(160, 20 * len(rows))

    def stream(data, **entries):
        obj = DecodedStreamObject()
        obj.set_data(data)
        obj.update({N('/' + key): value for key, value in entries.items()})
        return writer._add_object(obj)

    device = N('/DeviceGray')
    icc = A([N('/ICCBased'), stream(gray, N=I(1), Alternate=device)])
    other = A([N('/ICCBased'), stream(alternate, N=I(1), Alternate=device)])
    cal = A([N('/CalGray'), D({N('/WhitePoint'): A([F(.9642), I(1), F(.8249)]), N('/Gamma'): I(1)})])
    indexed = A([N('/Indexed'), icc, I(15), ByteStringObject(GREYS)])
    objects, commands, expected = D(), [], {}
    for i, name in enumerate(rows):
        width, depth, levels, alpha = 16, 8, GREYS, None
        space = {'plain': device, 'cal': cal, 'indexed': indexed, 'alternate': other}.get(name, icc)
        if name == 'alpha16':
            width, depth = 7, 16
            levels = struct.pack('>7H', 0, 1, 0x1234, 0x7f00, 0x7f01, 65534, 65535)
            alpha = struct.pack('>7H', 65535, 0x8001, 0, 1, 0x7fff, 65534, 32768)
        expected[name] = width, depth, levels, alpha
        spec = dict(Type=N('/XObject'), Subtype=N('/Image'), Width=I(width), Height=I(1), BitsPerComponent=I(depth))
        if alpha is not None:
            spec['SMask'] = stream(alpha, ColorSpace=device, **spec)
        data = bytes(range(16)) if name == 'indexed' else levels
        objects[N(f'/P{i}')] = stream(data, ColorSpace=space, **spec)
        commands.append(f'q 160 0 0 20 0 {20 * (len(rows) - i - 1)} cm /P{i} Do Q')
    page[N('/Resources')] = D({N('/XObject'): objects})
    page[N('/Contents')] = stream(('\n'.join(commands) + '\n').encode('ascii'))
    writer.write(out / 'original.pdf')
    working = out / 'working.svg'
    run('open', exe, out / 'original.pdf', '--export-filename=' + str(working))
    tree = ET.parse(working)
    images = tree.findall('.//{http://www.w3.org/2000/svg}image')
    assert len(images) == len(rows), len(images)
    nodes = dict(zip(rows, images))
    token = PROOF + 'gray-icc-for'

    def binding(node, tiff):
        return node.attrib[PROOF + 'samples-for'] + '-' + hashlib.sha256(tiff).hexdigest()[:16]

    for name, node in nodes.items():
        assert node.get(PROOF + 'samples-for'), name
        marked = node.get(PROOF + 'calibrated-gray') == node.get(PROOF + 'samples-for')
        assert marked == (name != 'plain'), name
        tiff = base64.b64decode(node.attrib[PROOF + 'samples'].split(',', 1)[1])
        assert node.get(token) == (None if name in ('plain', 'cal') else binding(node, tiff)), name

    # Refresh the token for malformed data so these still exercise ICC validation.
    empty = struct.pack('>I', 132) + gray[4:128] + bytes(4)
    for name, bad in (('wrong-size', struct.pack('>I', len(gray) - 4) + gray[4:]), ('rgb', rgb), ('empty', empty)):
        buf = io.BytesIO()
        Image.frombytes('L', (16, 1), GREYS).save(buf, 'TIFF', icc_profile=bad)
        nodes[name].set(PROOF + 'samples', 'data:image/tiff;base64,' + base64.b64encode(buf.getvalue()).decode('ascii'))
        nodes[name].set(token, binding(nodes[name], buf.getvalue()))
    nodes['old-marker'].set(PROOF + 'calibrated-gray', 'old')

    # Both profiles work on their own. Transplanting another gamma into
    # identical levels must leave the original PNG and warning in force.
    assert gray != alternate and nodes['swapped'].get(token) != nodes['alternate'].get(token)
    nodes['swapped'].set(PROOF + 'samples', nodes['alternate'].attrib[PROOF + 'samples'])
    stale = nodes['stale-token'].attrib[token]
    # Correct TIFF digest but the wrong preview fingerprint.
    nodes['stale-token'].set(token, ('0' if stale[0] != '0' else '1') + stale[1:])
    del nodes['missing-token'].attrib[token]  # SVG saved before the extra check
    levels = GREYS[::-1]
    buf = io.BytesIO()
    Image.frombytes('L', (16, 1), levels).save(buf, 'TIFF', icc_profile=gray)
    nodes['changed-levels'].set(PROOF + 'samples', 'data:image/tiff;base64,' + base64.b64encode(buf.getvalue()).decode('ascii'))
    expected['changed-levels'] = 16, 8, levels, None
    ET.register_namespace('', 'http://www.w3.org/2000/svg')
    ET.register_namespace('proof', 'urn:x-proof:document:1')
    ET.register_namespace('xlink', 'http://www.w3.org/1999/xlink')
    tree.write(working, encoding='utf-8')

    def verify(path, tagged):
        reader = PdfReader(path)
        sheet, = reader.pages
        pictures = list(pdf_images(reader, sheet['/Contents'], sheet['/Resources']))
        assert len(pictures) == len(rows), (path, len(pictures))
        for name, image in zip(rows, pictures):
            width, bits, levels, alpha = expected[name]
            assert (image['/Width'], image['/Height'], image['/BitsPerComponent']) == (width, 1, bits), (path, name)
            assert image.get_data() == levels, (path, name)
            space = image['/ColorSpace']
            if tagged and name in eligible:
                assert space[0] == '/ICCBased', (path, name, space)
                kept = space[1].get_object()
                assert kept['/N'] == 1 and kept.get_data() == (alternate if name == 'alternate' else gray), (path, name)
            else:
                assert space == '/DeviceGray', (path, name, space)
            if alpha is None:
                assert '/SMask' not in image
            else:
                mask = image['/SMask']
                assert mask['/ColorSpace'] == '/DeviceGray' and mask.get_data() == alpha
                assert (mask['/Width'], mask['/Height'], mask['/BitsPerComponent']) == (width, 1, bits)

    def save(name, tagged, *extra):
        destination = out / name
        log = run(name, exe, working, *extra, '--export-filename=' + str(destination))
        affected = set(rows) - {'plain', 'old-marker'} - (eligible if tagged else set())
        check_warning(log, {nodes[key].attrib['id'] for key in affected})
        verify(destination, tagged)

    save('default.pdf', False)
    prefs = ET.Element('inkscape')
    ET.SubElement(prefs, 'group', id='extensions').set('org.inkscape.output.pdf.capypdf.keepRetainedGrayIcc', 'true')
    ET.ElementTree(prefs).write(preferences, encoding='utf-8')
    save('tagged.pdf', True)
    log = run('reprint', exe, out / 'tagged.pdf', '--export-filename=' + str(out / 'again.pdf'))
    assert 'Grey levels were kept without their calibration' not in log, log[-1000:]
    verify(out / 'again.pdf', True)
    save('native.ai', False, '--export-extension=org.inkscape.output.ai.native')
    save('latex.pdf', False, '--export-latex')
    print('PASS retained gray ICC reprint, exact 8/16-bit levels and coverage, declines and PDF-only selection')


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--pdftoppm', type=Path)
    parser.add_argument('--profile-helper', type=Path,
                        default=Path(__file__).with_name('pdf-picture-profiles-smoke.py'))
    parser.add_argument('--illustrator-copies', action='store_true',
                        help='also check native and Illustrator 7 output and a native reopen')
    subset = parser.add_mutually_exclusive_group()
    subset.add_argument('--embedded-illustrator', action='store_true',
                        help='check only direct embedded grey TIFF/PSD profiles and linked controls')
    subset.add_argument('--only-wide', action='store_true',
                        help='check only paired 8- and 16-bit calibrated pictures through SVG, PDF and the AI page')
    subset.add_argument('--reprint-icc', action='store_true',
                        help='check only opt-in retained gray ICC inclusion and reprint')
    args = parser.parse_args()
    if not args.embedded_illustrator and not args.only_wide and not args.reprint_icc and not args.pdftoppm:
        parser.error('--pdftoppm is required for the PDF import controls')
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

    helper = runpy.run_path(str(args.profile_helper.resolve()))
    library = dll / 'liblcms2-2.dll' if os.name == 'nt' else 'liblcms2.so.2'
    profiles = helper['profiles'](library)
    if args.reprint_icc:
        alternate = helper['profiles'](library, gamma_value=1.6)[1]
        reprint_icc(out, exe, profiles, alternate, run, Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml')
        return
    profile = profiles[1]
    if args.only_wide:
        wide_calibration(out, exe, profile, run)
        return
    if args.embedded_illustrator:
        embedded_illustrator(out, exe, profile, helper['psd'], run)
        return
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

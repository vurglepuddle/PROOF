# SPDX-License-Identifier: GPL-2.0-or-later
"""A picture in a spot ink stays in it: opened from a PDF, shown, saved as SVG and .ai, printed again.

Every control is a PDF page with a picture of 8 by 4 cells in a /Separation or /DeviceGray space and, below it,
the same 32 amounts of the ink as painted squares. The squares are PROOF's ordinary spot inks
(pdf-spot-plates-smoke.py), so the picture must look as they do on the screen, and Ghostscript
must find the same amounts of both on the ink's plate and nothing on the others, from the PDF
that PROOF writes of the SVG, and from the one it writes of the .ai saved in between.
No desktop input.
"""
import argparse
import base64
import io
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from math import ulp
from pathlib import Path
from urllib.parse import quote

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject, BooleanObject, ByteStringObject, DecodedStreamObject, DictionaryObject, FloatObject,
                           NameObject, NumberObject)

W, H, CELL = 8, 4, 20
BLOCK = 8  # pixels along a cell, a whole byte of a bitmap
AMOUNTS = bytes((i * 61 + 3) % 256 for i in range(W * H - 2)) + bytes([0, 255])
CMYK = ('/DeviceCMYK', (0, 0, 0, 0), (0, 0.9, 0.7, 0.05))
LAB = ('/Lab', (100, 0, 0), (45, 55, -30))
RGB = ('/DeviceRGB', (1, 1, 1), (0.1, 0.6, 0.3))
NATIVE = '--export-extension=org.inkscape.output.ai.native'


def numbers(values):
    return ArrayObject(FloatObject(v) for v in values)


def make(path, ink, data, alternate=CMYK, bits=8, decode=None, palette=None, mask=None, key=None, squares=AMOUNTS,
         mask_variant=None, block=BLOCK, device_gray=False, opacity=1, group=False):
    w = PdfWriter()
    page = w.add_blank_page(200, 220)

    def stream(content, **keys):
        s = DecodedStreamObject()
        s.set_data(content)
        for k, value in keys.items():
            s[NameObject('/' + k)] = value
        return w._add_object(s.flate_encode() if mask_variant == 'flate' and 'Width' in keys else s)

    space, paper, full = alternate
    base = NameObject(space)
    if space == '/Lab':
        base = ArrayObject([base, DictionaryObject({NameObject('/WhitePoint'): numbers((0.9642, 1, 0.8249)),
                                                   NameObject('/Range'): numbers((-128, 127, -128, 127))})])
    tint = DictionaryObject({NameObject('/FunctionType'): NumberObject(2), NameObject('/N'): NumberObject(1),
                             NameObject('/Domain'): numbers((0, 1)), NameObject('/C0'): numbers(paper), NameObject('/C1'): numbers(full)})
    if mask_variant == 'nonlinear':
        tint[NameObject('/N')] = NumberObject(2)
    elif mask_variant == 'paper':
        tint[NameObject('/C0')] = numbers((0, 0.1, 0, 0))
    elif mask_variant == 'range':
        tint[NameObject('/Range')] = numbers((0, 1) * 4)
    if device_gray:
        plate = NameObject('/DeviceGray')
    else:
        plate = w._add_object(ArrayObject([NameObject('/Separation'), NameObject('/' + ink), base, tint]))
    colour = plate
    if palette:
        colour = ArrayObject([NameObject('/Indexed'), plate, NumberObject(len(palette) - 1), ByteStringObject(palette)])
    image = dict(Type=NameObject('/XObject'), Subtype=NameObject('/Image'), Width=NumberObject(W * block), Height=NumberObject(H * block))
    keys = dict(image, BitsPerComponent=NumberObject(bits), ColorSpace=colour)
    if decode:
        keys['Decode'] = numbers(decode)
    if key:
        keys['Mask'] = ArrayObject(NumberObject(v) for v in key)
    pixels = blocks(data, bits, block)
    if mask:
        grey = dict(image, BitsPerComponent=NumberObject(8), ColorSpace=NameObject('/DeviceGray'))
        plane = blocks(mask, block=block)
        if mask_variant == 'size':
            grey['Width'] = NumberObject(W * block // 2)
            plane = plane[::2]
        elif mask_variant == 'bitmap':
            grey['BitsPerComponent'] = NumberObject(1)
            plane = blocks(bytes(v // 255 for v in mask), 1, block)
        elif mask_variant == 'decode':
            grey['Decode'] = numbers((1, 0))
        elif mask_variant == 'matte':
            grey['Matte'] = numbers((0,))
        elif mask_variant == 'interpolate':
            grey['Interpolate'] = BooleanObject(True)
        elif mask_variant == 'image-interpolate':
            keys['Interpolate'] = BooleanObject(True)
        elif mask_variant == 'nested':
            grey['SMask'] = stream(plane, **grey)
        elif mask_variant == 'image-short':
            pixels = pixels[:-1]
        elif mask_variant == 'image-extra':
            pixels += b'\0'
        elif mask_variant == 'short':
            plane = plane[:-1]
        elif mask_variant == 'extra':
            plane += b'\0'
        keys['SMask'] = stream(plane, **grey)
    picture = stream(pixels, **keys)
    if group:
        # The outer /ca belongs to the transparency group. Inside it /ca starts at one.
        resources = DictionaryObject({NameObject('/XObject'): DictionaryObject({NameObject('/Pic'): picture})})
        transparency = DictionaryObject({NameObject('/S'): NameObject('/Transparency'), NameObject('/I'): BooleanObject(True),
                                         NameObject('/CS'): NameObject('/DeviceCMYK')})
        picture = stream(b'/Pic Do\n', Type=NameObject('/XObject'), Subtype=NameObject('/Form'),
                         BBox=numbers((0, 0, 1, 1)), Resources=resources, Group=transparency)
    page[NameObject('/Resources')] = DictionaryObject({
        NameObject('/XObject'): DictionaryObject({NameObject('/Im0'): picture})})
    state = ''
    if opacity != 1:
        # Only the image has a nonstroking alpha. The comparison squares stay opaque.
        page['/Resources'][NameObject('/ExtGState')] = DictionaryObject({
            NameObject('/Alpha'): DictionaryObject({NameObject('/ca'): FloatObject(opacity)})})
        state = '/Alpha gs '
    content = f'q {state}{W * CELL} 0 0 {H * CELL} 20 120 cm /Im0 Do Q\n'
    if not device_gray:
        page['/Resources'][NameObject('/ColorSpace')] = DictionaryObject({NameObject('/Ink'): plate})
        content += '/Ink cs\n'
    for i, amount in enumerate(squares):
        paint = f'0 0 0 {amount / 255:.6f} k' if device_gray else f'{amount / 255:.6f} scn'
        content += f'{paint} {20 + i % W * CELL} {20 + (H - 1 - i // W) * CELL} {CELL} {CELL} re f\n'
    page[NameObject('/Contents')] = stream(content.encode())
    w.write(path)


def blocks(cells, bits=8, block=BLOCK):
    """The cells' samples, one a byte, as rows of a picture with block by block pixels a cell."""
    out = bytearray()
    for y in range(H):
        row = [v for v in cells[y * W:y * W + W] for _ in range(block)]
        per = 8 // bits
        out += bytes(sum(v << (per - 1 - k) * bits for k, v in enumerate(row[i:i + per])) for i in range(0, len(row), per)) * block
    return bytes(out)


def middles(im, scale, top):
    """The 32 pixels in the middles of the cells of the picture (top) or of the squares."""
    y0 = 20 if top else 120
    return [im.getpixel((round((20 + (i % W + 0.5) * CELL) * scale), round((y0 + (i // W + 0.5) * CELL) * scale)))
            for i in range(W * H)]


def middle_samples(im):
    block = im.width // W
    return bytes(im.getpixel(((i % W) * block + block // 2, i // W * block + block // 2)) for i in range(W * H))


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', help='a regular expression, including the opt-in spot-*-reprint controls')
    parser.add_argument('--jobs', type=int, default=6, help='number of concurrent cases (use 1 for a serial run)')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)

    flipped = bytes(255 - v for v in AMOUNTS)
    palette = bytes((i * 17 * 7 + 5) % 256 for i in range(16))
    entries = bytes((i * 3 + i // 16 * 5) % 16 for i in range(W * H))
    looked_up = bytes(palette[n] for n in entries)
    bits = bytes(v >> s & 1 for v in (0b10110010, 0b01011100, 0b11110000, 0b00110101) for s in range(7, -1, -1))
    bitmap = bytes(255 * v for v in bits)
    half = bytes(round(v * 0.4) for v in AMOUNTS)
    mask = bytes([255, 255, 255, 255, 0, 0, 0, 0] * H)
    partial = bytes([0, 16, 48, 84, 128, 164, 224, 255] * H)
    # A 200 x 100 plane crosses the 16 KiB read boundary partway through a row.
    asymmetric = bytes((37 * i + 11) % 256 for i in range(W * H))
    # name: (the plate's name, make()'s arguments)
    cases = {
        'cmyk': ('PROOF Red', dict(data=AMOUNTS)),
        'lab': ('PROOF Violet', dict(data=AMOUNTS, alternate=LAB)),
        'rgb': ('PROOF Green', dict(data=AMOUNTS, alternate=RGB)),
        'name-not-ascii': ('PROOF Encre \u00e9t\u00e9', dict(data=AMOUNTS)),
        'inverted': ('PROOF Red', dict(data=flipped, decode=(1, 0))),
        'weakened': ('PROOF Red', dict(data=AMOUNTS, decode=(0, 0.4), squares=half)),
        'palette': ('PROOF Red', dict(data=entries, bits=4, palette=palette, squares=looked_up)),
        'bitmap': ('PROOF Red', dict(data=bits, bits=1, squares=bitmap)),
        'soft-mask': ('PROOF Red', dict(data=AMOUNTS, mask=mask)),
        'soft-mask-partial': ('PROOF Red', dict(data=AMOUNTS, mask=partial)),
        'soft-mask-flate': ('PROOF Red', dict(data=AMOUNTS, mask=asymmetric, mask_variant='flate', block=25)),
        'soft-mask-gray': ('Black', dict(data=flipped, device_gray=True, mask=partial, mask_variant='flate', block=25)),
        'picture-opacity': ('Black', dict(data=flipped, device_gray=True, opacity=.5)),
        'picture-opacity-group': ('Black', dict(data=flipped, device_gray=True, opacity=.5, group=True)),
        'picture-opacity-gray': ('Black', dict(data=flipped, device_gray=True, mask=bytes([128] * W * H), opacity=.5)),
        'picture-opacity-spot': ('PROOF Red', dict(data=AMOUNTS, mask=partial, opacity=.5)),
        'colour-key': ('PROOF Red', dict(data=AMOUNTS, key=(100, 255))),
        'registration': ('All', dict(data=AMOUNTS, alternate=('/DeviceCMYK', (0,) * 4, (1,) * 4))),
        'black': ('Black', dict(data=AMOUNTS, alternate=('/DeviceCMYK', (0,) * 4, (0, 0, 0, 1)))),
        'cyan': ('Cyan', dict(data=AMOUNTS, alternate=('/DeviceCMYK', (0,) * 4, (1, 0, 0, 0)))),
        'yellow': ('Yellow', dict(data=AMOUNTS, alternate=('/DeviceCMYK', (0,) * 4, (0, 0, 1, 0)))),
    }
    # Each of these keeps a real SVG mask, so native writing must still refuse.
    for variant in ('size', 'bitmap', 'decode', 'matte', 'interpolate', 'image-interpolate', 'nested',
                    'short', 'extra', 'image-short', 'image-extra', 'nonlinear', 'paper', 'range'):
        cases['soft-mask-keep-' + variant] = ('PROOF Red', dict(data=AMOUNTS, mask=mask, mask_variant=variant))
    for variant in ('registration', 'cyan', 'palette', 'lab', 'bitmap', 'inverted', 'colour-key'):
        ink, spec = cases[variant]
        cases['soft-mask-keep-image-' + variant] = (ink, dict(spec, mask=mask))
    for variant in ('matte', 'image-short'):
        cases['soft-mask-keep-gray-' + variant] = ('Black', dict(data=flipped, device_gray=True, mask=partial,
                                                                 mask_variant=variant))
    cases['soft-mask-keep-size'][1]['opacity'] = .5
    if args.only and re.search(args.only, 'spot-mask-reprint'):
        cases['spot-mask-reprint'] = ('PROOF Red', dict(data=AMOUNTS, mask=partial, mask_variant='flate', block=25))
    if args.only and re.search(args.only, 'spot-opaque-tint-reprint'):
        cases['spot-opaque-tint-reprint'] = ('PROOF Red', dict(data=AMOUNTS))
    if args.only and re.search(args.only, 'spot-mask-tint-reprint'):
        cases['spot-mask-tint-reprint'] = ('PROOF Red', dict(data=AMOUNTS, mask=partial))
    process = ('Cyan', 'Magenta', 'Yellow', 'Black')

    def check(name):
        ink, spec = cases[name]
        home = out / name
        home.mkdir()
        env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(home / 'profile'),
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
        for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            folder = home / key.lower()
            folder.mkdir()
            env[key] = str(folder)
        wrong = []

        def run(label, *command):
            r = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            (home / (label + '.log')).write_bytes(r.stdout + r.stderr)
            if r.returncode:
                raise AssertionError(label + ': ' + r.stderr.decode('utf-8', 'replace')[-500:])
            return r.stdout + r.stderr

        def expect(ok, what, *detail):
            if not ok:
                wrong.append(' '.join(map(str, (what, *detail))))

        amounts = spec.get('squares', AMOUNTS)
        block = spec.get('block', BLOCK)
        opacity = spec.get('opacity', 1)
        coverage = spec.get('mask', bytes([255]) * (W * H))
        if spec.get('key'):
            a, b = spec['key']
            coverage = bytes(0 if a <= v <= b else 255 for v in spec['data'])
        separate_mask = name.startswith('soft-mask-keep-')
        folded = bool(spec.get('mask')) and not separate_mask
        spot = ink not in process
        # Grey pictures in this CMYK document should look like K paint both before
        # saving and after opening the native records. Keep the native-open check too.
        near = 2 if spot or ink == 'Black' else 12

        def plates(pdf, label):
            if spec.get('device_gray'):
                images = list(walk(PdfReader(pdf).pages[0]))
                expect(len(images) == 1, label, 'expected one grey picture', len(images))
                if len(images) == 1:
                    image = images[0]
                    expect(image['/ColorSpace'] == '/DeviceGray' and image.get_data() == blocks(flipped, block=block),
                           label, 'straight grey levels changed')
                    if folded:
                        smask = image['/SMask']
                        expect(smask['/ColorSpace'] == '/DeviceGray' and smask.get_data() == blocks(coverage, block=block),
                               label, 'soft mask levels changed')
                    else:
                        expect('/SMask' not in image, label, 'opacity baked into the image')
            folder = home / (label + '-plates')
            folder.mkdir()
            run(label + '-separate', args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiffsep', '-r72',
                f"-sOutputFile={folder / 'p.tif'}", pdf)
            found = {}
            for plate in process if ink == 'All' else dict.fromkeys(process + (ink,)):
                path = next((p for p in (folder / f'p({plate}).tif', folder / f"p({quote(plate, safe=' ')}).tif") if p.exists()), None)
                if not path:
                    expect(False, label, 'has no plate', plate)
                    continue
                with Image.open(path) as im:
                    im = im.convert('L')
                    found[plate] = [[255 - v for v in middles(im, 1, top)] for top in (True, False)]
            for plate, (picture, squares) in found.items():
                want = amounts if plate == ink or ink == 'All' else bytes(W * H)
                painted = [round(v * a * opacity / 255) for v, a in zip(want, coverage)]
                expect(all(abs(p - v) <= 1 for p, v in zip(picture, painted)),
                       label, 'picture on the plate', plate, picture[:8], painted[:8])
                expect(all(abs(p - v) <= 1 for p, v in zip(squares, want)), label, 'squares on the plate', plate, squares[:8])

        def looks(source, label):
            png = home / (label + '.png')
            run(label, args.inkscape, source, '--export-background=white', '--export-dpi=192', f'--export-filename={png}')
            with Image.open(png) as im:
                im = im.convert('RGB')
                scale = im.width / 200
                picture, squares = middles(im, scale, True), middles(im, scale, False)
            apart = [max(abs(x - round(255 - (255 - y) * a * opacity / 255)) for x, y in zip(p, q))
                     for p, q, a in zip(picture, squares, coverage)]
            expect(max(apart) <= near, label, 'picture unlike the squares by', max(apart), picture[:3], squares[:3])
            return picture

        def kept(svg):
            text = svg.read_text(encoding='utf-8')
            tags = [t for t in re.findall(r'<image[^>]*>', text) if 'proof:samples=' in t]
            expect(len(tags) == 1, svg.name, 'has', len(tags), 'pictures with samples')
            if not tags:
                return None, {}
            attrs = dict(re.findall(r'([\w:-]+)="([^"]*)"', tags[0]))
            with Image.open(io.BytesIO(base64.b64decode(attrs['proof:samples'].split(',', 1)[1]))) as im:
                samples = im.mode, middle_samples(im.getchannel(process.index(ink) if im.mode == 'CMYK' else 0))
                if folded:
                    # Every pixel, even where it is invisible. Ink is never premultiplied by coverage.
                    expect(im.mode == 'LA' and im.getchannel('A').tobytes() == blocks(coverage, block=block), svg.name, 'TIFF alpha')
                    expect(im.getchannel(0).tobytes() == blocks(flipped, block=block), svg.name, 'straight ink samples')
            if folded:
                expect('mask' not in attrs and '<mask' not in text, svg.name, 'applies opacity twice')
                href = attrs.get('xlink:href') or attrs['href']
                with Image.open(io.BytesIO(base64.b64decode(href.split(',', 1)[1]))) as im:
                    expect(im.convert('RGBA').getchannel('A').tobytes() == blocks(coverage, block=block), svg.name, 'PNG alpha')
            return samples, attrs

        def reprint_guards(pdf):
            # Reuse the actual compressed planes. Give each variant its own
            # independent references and put them all on one diagnostic page.
            tints = {'unchanged': 1, 'half': .5, 'zero': 0}
            decodes = {'half': (0, .5), 'zero': (0, 0), 'offset': (.25, .75), 'reverse': (1, 0),
                       'unit': (0, 1), 'outside': (0, 1.25), 'type2': (0, .5), 'mask-decode': (0, .5)}
            cases = ('unchanged', *decodes, 'curve', 'predictor', 'columns', 'interpolate', 'matte',
                     'filter', 'short', 'extra')
            writer = PdfWriter()
            page = writer.add_blank_page(100, len(cases) * 50)
            objects = DictionaryObject()
            page[NameObject('/Resources')] = DictionaryObject({NameObject('/XObject'): objects})
            commands = DecodedStreamObject()
            readers = [PdfReader(pdf) for _ in cases]
            for i, (variant, reader) in enumerate(zip(cases, readers)):
                source, = walk(reader.pages[0])
                ref = source.indirect_reference.clone(writer)
                image = ref.get_object()
                smask = image['/SMask']
                if variant in decodes:
                    image[NameObject('/Decode')] = numbers(decodes[variant])
                if variant == 'type2':
                    # Preserve the predicted planes but restore the original Type 2 space.
                    original_image, = walk(PdfReader(original).pages[0])
                    image[NameObject('/ColorSpace')] = original_image['/ColorSpace'].clone(writer)
                elif variant == 'mask-decode':
                    smask[NameObject('/Decode')] = numbers((0, .5))
                elif variant == 'curve':
                    fn = image['/ColorSpace'][3].get_object()
                    code = fn.get_data()
                    assert code.startswith(b'{ dup ')
                    fn.set_data(b'{ dup mul ' + code[2:])  # Same endpoints, nonlinear.
                elif variant == 'predictor':
                    image['/DecodeParms'][NameObject('/Predictor')] = NumberObject(12)
                elif variant == 'columns':
                    smask['/DecodeParms'][NameObject('/Columns')] = NumberObject(W * block - 1)
                elif variant == 'interpolate':
                    del smask['/Interpolate']
                elif variant == 'matte':
                    smask[NameObject('/Matte')] = numbers((0,))
                elif variant in ('filter', 'short', 'extra'):
                    # Read before replacing a compressed stream. Check the
                    # original plane before perturbing its predictor bytes.
                    assert len(smask.get_data()) == W * H * block * block
                    rows = (b'\x02' + bytes(W * block)) * (H * block)
                    if variant == 'filter':
                        smask.set_data(b'\x03' + rows[1:])  # PNG Average, never written here.
                    else:
                        smask.set_data(rows[:-1] if variant == 'short' else rows + b'\x02')
                objects[NameObject(f'/Pic{i}')] = ref
            commands.set_data(''.join(f'q 100 0 0 50 0 {50 * i} cm /Pic{i} Do Q\n' for i in range(len(cases))).encode())
            page[NameObject('/Contents')] = writer._add_object(commands)
            src, dest = home / 'guards.pdf', home / 'guards.svg'
            writer.write(src)
            run('guard-open', args.inkscape, src, f'--export-filename={dest}')
            tags = [tag for tag in re.findall(r'<image[^>]*>', dest.read_text(encoding='utf-8')) if 'proof:ink=' in tag]
            assert len(tags) == len(cases), ('missing guard pictures', len(tags))
            for tag, variant in zip(tags, cases):
                expect(('mask="url(#' in tag) == (variant not in tints), 'wrong mask decision for', variant)
                if variant in tints:
                    tint = re.search(r'proof:ink-tint="([^"]+)"', tag)
                    expect((float(tint[1]) if tint else 1) == tints[variant], 'wrong picture tint for', variant)
            target = home / 'guards.ai'
            failed = subprocess.run([str(args.inkscape), str(dest), NATIVE, f'--export-filename={target}'],
                                    env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=120)
            expect(failed.returncode != 0 and not target.exists() and b'pictures in opacity masks' in failed.stderr,
                   'separate masks must still prevent native saving')

        def picture_tints(attrs):
            # Reuse exactly the same linked preview and grey samples. The
            # first two tints cannot be distinguished by an 8-bit rendering.
            tints = (.999998, .999999, .000001, .5, 0) if folded else (.999998, .999999, .5, 0)
            href = attrs.get('xlink:href') or attrs['href']
            shared = ' '.join(f'{key}="{attrs[key]}"' for key in
                              ('proof:samples', 'proof:samples-for', 'proof:ink', 'proof:ink-alternate'))
            # Automatic image rendering omits both sampling hints. The
            # default in PDF is nearest, so straight samples can stay paired.
            style = '' if folded else ' style="image-rendering:optimizeSpeed"'
            pictures = ''.join(f'<image y="{40 * i}" width="64" height="32" xlink:href="{href}" {shared} '
                               f'proof:ink-tint="{tint}"{style}/>'
                               for i, tint in enumerate(tints))
            source = home / 'tints.svg'
            source.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
                              f'xmlns:proof="urn:x-proof:document:1" width="64" height="{40 * len(tints)}" proof:color-mode="CMYK">'
                              f'{pictures}</svg>', encoding='utf-8')

            def printed(path):
                images = list(walk(PdfReader(path).pages[0]))
                assert len(images) == len(tints), (path, 'distinct spot pictures', len(images))
                printed_tints = sorted(float(im.get('/Decode', [0, 1])[1]) for im in images)
                assert printed_tints == sorted(tints), (path, 'printed tints', printed_tints)
                for im in images:
                    assert im['/Decode'][0] == 0 and ('/SMask' in im) == folded and '/Mask' not in im
                    assert im['/ColorSpace'][:3] == ['/Separation', '/' + ink, '/DeviceCMYK']
                    assert im['/DecodeParms']['/Predictor'] == 15 and im.get_data() == blocks(AMOUNTS)
                    if folded:
                        alpha = im['/SMask']
                        assert alpha['/ColorSpace'] == '/DeviceGray' and alpha.get_data() == blocks(coverage)
                        if path == first:
                            assert '/Interpolate' not in im and '/Interpolate' not in alpha

            first = home / 'tints.pdf'
            run('print', args.inkscape, source, f'--export-filename={first}')
            printed(first)
            if not folded:
                ai = home / 'tints.ai'
                run('save', args.inkscape, source, NATIVE, f'--export-filename={ai}')
                printed(ai)
            reopened = home / 'reopened.svg'
            run('read-print', args.inkscape, first, f'--export-filename={reopened}')
            text = reopened.read_text(encoding='utf-8')
            tags = [tag for tag in re.findall(r'<image[^>]*>', text) if 'proof:ink=' in tag]
            assert len(tags) == len(tints), ('reopened pictures', len(tags))
            swatches = [dict(re.findall(r'([\w:-]+)="([^"]*)"', g))
                        for g in re.findall(r'<linearGradient[^>]*>', text) if 'proof:ink=' in g]
            expect(len(swatches) == len(tints), 'incorrect number of tint swatches', len(swatches))
            for tag, tint in zip(tags, tints):
                attr = dict(re.findall(r'([\w:-]+)="([^"]*)"', tag))
                # Poppler and Python can differ in the last bits of the parsed decimal.
                # The /Decode numbers on both printed pages must still agree exactly.
                tolerance = ulp(tint) * (2 if tint == .000001 else 1)
                expect(abs(float(attr.get('proof:ink-tint', 1)) - tint) <= tolerance,
                       'reopened tint', tint, attr.get('proof:ink-tint'))
                expect(any(s['proof:ink'] == ink and abs(float(s.get('proof:ink-tint', 1)) - tint) <= tolerance
                           for s in swatches), 'missing matching tint swatch', tint)
                with Image.open(io.BytesIO(base64.b64decode(attr['proof:samples'].split(',', 1)[1]))) as im:
                    expect(im.mode == ('LA' if folded else 'L') and im.getchannel(0).tobytes() == blocks(flipped),
                           'reopened straight samples at', tint)
                    if folded:
                        expect('mask' not in attr and im.mode == 'LA' and im.getchannel('A').tobytes() == blocks(coverage),
                               'reopened straight coverage at', tint)
            again = home / 'again.pdf'
            run('reprint', args.inkscape, reopened, f'--export-filename={again}')
            printed(again)
            if folded:
                return

            # No promotion for a nonzero Decode floor, a colour key or
            # another prediction scheme, even on an otherwise matching page.
            writer = PdfWriter()
            page = writer.add_page(PdfReader(first).pages[0])
            images = {float(im['/Decode'][1]): im for im in walk(page)}
            images[.999998][NameObject('/Decode')] = numbers((.25, .75))
            images[.999999][NameObject('/Mask')] = ArrayObject([NumberObject(0), NumberObject(1)])
            images[.5]['/DecodeParms'][NameObject('/Predictor')] = NumberObject(12)
            src, dest = home / 'guards.pdf', home / 'guards.svg'
            writer.write(src)
            run('guard-open', args.inkscape, src, f'--export-filename={dest}')
            tags = [tag for tag in re.findall(r'<image[^>]*>', dest.read_text(encoding='utf-8')) if 'proof:ink=' in tag]
            expect(len(tags) == 4 and all('proof:ink-tint=' not in tag for tag in tags[:3]) and
                   'proof:ink-tint="0"' in tags[3], 'unsupported picture promoted or unaffected neighbour lost')

        original = home / 'original.pdf'
        make(original, ink, **spec)
        if name in ('spot-opaque-tint-reprint', 'spot-mask-tint-reprint'):
            base = home / 'base.svg'
            run('open', args.inkscape, original, f'--export-filename={base}')
            picture_tints(kept(base)[1])
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return
        if not separate_mask:
            plates(original, 'original')
        svg = home / 'opened.svg'
        run('open', args.inkscape, original, f'--export-filename={svg}')
        samples, attrs = kept(svg)
        if opacity != 1 and not spec.get('group'):
            expect(float(attrs.get('opacity', 1)) == opacity, 'lost image opacity', attrs.get('opacity'))
        if samples:
            grey = bytes(255 - v for v in amounts)
            want = ('CMYK', bytes(amounts)) if ink in process[:3] else ('L', grey)
            mode = 'LA' if folded or (spec.get('key') and not separate_mask) else want[0]
            expect(samples[0] == mode and all(abs(a - b) <= 1 for a, b in zip(samples[1], want[1])),
                   'samples', samples[0], samples[1][:8].hex(), want[1][:8].hex())
        expect(attrs.get('proof:ink') == (ink if spot else None), 'the ink of the picture', attrs.get('proof:ink'))
        expect(not spot or attrs.get('proof:samples-for', '').endswith('-ink'), 'a program that knows no ink prints it black')
        if separate_mask:
            expect(attrs.get('mask', '').startswith('url(#'), name, 'lost the separate mask')
        else:
            shown = looks(svg, 'screen')
            again = home / 'again.pdf'
            run('print', args.inkscape, svg, f'--export-filename={again}')
            plates(again, 'again')
            if name == 'spot-mask-reprint':
                picture, = walk(PdfReader(again).pages[0])
                assert picture['/ColorSpace'][3].get_object()['/FunctionType'] == 4
                for plane, data in ((picture, AMOUNTS), (picture['/SMask'], coverage)):
                    assert plane['/DecodeParms']['/Predictor'] == 15 and not plane['/Interpolate'].value
                    assert plane.get_data() == blocks(data, block=block)
                svg = home / 'from-print.svg'
                run('read-print', args.inkscape, again, f'--export-filename={svg}')
                reread, attr = kept(svg)
                expect(reread == samples and attr.get('proof:ink') == ink, 'lost the printed spot picture')
                reprint_guards(again)
                # The normal native save and reopen below now start from our printed page.
        refused = b'pictures in opacity masks' if separate_mask else {'registration': b'pictures in Registration'}.get(name)
        if refused:
            # Not written yet: the .ai writer says so.
            r = subprocess.run([str(args.inkscape), str(svg), NATIVE, f"--export-filename={home / 'saved.ai'}"], env=env,
                               capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            (home / 'refusal.log').write_bytes(r.stdout + r.stderr)
            expect(r.returncode != 0, 'native export unexpectedly succeeded')
            expect(not (home / 'saved.ai').exists(), 'native refusal created a file')
            expect(refused in r.stdout + r.stderr, 'no word about', refused.decode())
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return
        ai = home / 'saved.ai'
        run('save', args.inkscape, svg, NATIVE, f'--export-filename={ai}')
        if folded or opacity != 1:
            plates(ai, 'native-page')
        back = home / 'reopened.svg'
        text = run('reopen', args.inkscape, ai, f'--export-filename={back}')
        expect(b'PDF page' not in text, 'the .ai opened as its PDF page')
        same, more = kept(back)
        expect(same == samples, 'samples after the .ai', same and same[1][:8].hex(), samples and samples[1][:8].hex())
        expect(more.get('proof:ink') == attrs.get('proof:ink'), 'ink after the .ai', more.get('proof:ink'))
        after = looks(back, 'reopened')
        expect(max(abs(x - y) for p, q in zip(after, shown) for x, y in zip(p, q)) <= near,
               'the .ai looks different', after[:4], shown[:4])
        last = home / 'last.pdf'
        run('print-ai', args.inkscape, back, f'--export-filename={last}')
        plates(last, 'last')
        images = [x.get_object() for x in walk(PdfReader(last).pages[0])]
        expect(len([i for i in images if i['/Width'] == W * block]) == 1, 'pictures in the PDF:', len(images))
        if wrong:
            raise AssertionError(' | '.join(wrong))

    def walk(node):
        for item in node.get('/Resources', {}).get('/XObject', {}).values():
            item = item.get_object()
            if item.get('/Subtype') == '/Image':
                yield item
            else:
                yield from walk(item)

    failed = 0
    selected = [name for name in cases if not args.only or re.search(args.only, name)]
    if not selected:
        parser.error('--only did not match any picture controls')
    with ThreadPoolExecutor(args.jobs) as pool:
        jobs = {name: pool.submit(check, name) for name in selected}
        for name, job in jobs.items():
            try:
                job.result()
                print('PASS', name, flush=True)
            except Exception as error:
                failed += 1
                print('FAIL', name, type(error).__name__, str(error)[:1500], flush=True)
    print(f'{len(jobs) - failed}/{len(jobs)} pass')
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()

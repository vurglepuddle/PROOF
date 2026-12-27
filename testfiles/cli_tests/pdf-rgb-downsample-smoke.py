# SPDX-License-Identifier: GPL-2.0-or-later
"""Check optional PDF RGB and gray downsampling at the fitted resolution of each placement."""
import argparse
from base64 import b64encode
from hashlib import sha256
from io import BytesIO
import os
from pathlib import Path
import runpy
import struct
import subprocess
import xml.etree.ElementTree as ET
import zlib

from PIL import Image, ImageCms
from pypdf import PdfReader


PNG = runpy.run_path(str(Path(__file__).with_name('pdf-png-depth-smoke.py')))
CASES = ('placements', 'exclusions', 'choices', 'bypass', 'marker', 'gray', 'gray-choices', 'gray-bypass')
SIZE = (300, 150)
HALF = (150, 75)
COLOURS = ((207, 34, 59), (21, 156, 90), (48, 63, 193))


def rgb_png(raw, bits):
    # No sRGB, iCCP, gAMA or cHRM. The low bytes of the 16-bit control matter too.
    w, h = SIZE
    stride = w * 3 * (bits // 8)
    rows = b''.join(b'\0' + raw[i:i + stride] for i in range(0, len(raw), stride))
    chunk = PNG['chunk']
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, bits, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def fixtures(out):
    top = b''.join(bytes(colour) * 100 for colour in COLOURS)
    raw = top * 75 + (b'\0\0\0\xff\xff\xff' * 150) * 75
    (out / 'rgb.png').write_bytes(rgb_png(raw, 8))
    image = Image.frombytes('RGB', SIZE, raw)
    image.save(out / 'jpeg.jpg', quality=90)
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile('sRGB')).tobytes()
    image.save(out / 'tagged.png', icc_profile=profile)
    gray = image.getchannel('G')
    gray.save(out / 'gray.png')
    image.putalpha(131)
    image.save(out / 'alpha.png')
    deep = bytes(b for c in raw for b in (c, c ^ 0x5a))
    (out / 'deep.png').write_bytes(rgb_png(deep, 16))
    return raw, profile, gray.tobytes(), deep


def picture(href, w=48, h=24, **attrs):
    return ET.Element('image', href=href, width=str(w), height=str(h), **attrs)


def protected_placements(link, png):
    # A second use of the ordinary link has a profile on the SVG image.
    # Embedded previews may have just one tag left from their print samples.
    cases = {'assigned': picture(link, **{'color-profile': 'Press'})}
    embedded = 'data:image/png;base64,' + b64encode(png).decode('ascii')
    binding = sha256(png).hexdigest()[:16]
    for key, value in [('samples-for', binding), ('calibrated-gray', binding),
                       ('ink-alternate', 'device-cmyk(0 1 1 0)'), ('ink-tint', '0.25')]:
        cases[key] = picture(embedded, **{'proof:' + key: value})
    return cases


def check_rgb(obj, label, size, raw):
    actual = (obj['/Width'], obj['/Height'])
    assert actual == size, (label, 'expected', size, 'got', actual)
    assert obj['/ColorSpace'] == '/DeviceRGB' and obj['/BitsPerComponent'] == 8, label
    assert '/SMask' not in obj and '/Mask' not in obj and '/Decode' not in obj, label
    data = obj.get_data()
    if size == SIZE:
        assert data == raw, (label, 'original samples changed')
    else:
        w, h = size
        assert len(data) == w * h * 3, label
        resized = Image.frombytes('RGB', size, data)
        for i, expected in enumerate(COLOURS):
            pixel = resized.getpixel(((2 * i + 1) * w // 6, h // 4))
            assert max(abs(a - b) for a, b in zip(pixel, expected)) <= 1, (label, pixel, expected)
        # A nearest sample of the one-pixel stripes would be black or white.
        for low, high in resized.crop((w // 4, 2 * h // 3, 3 * w // 4, 5 * h // 6)).getextrema():
            assert 32 < low <= high < 224, (label, 'aliased stripes', low, high)
    return data


def check_gray(obj, name, size, expected, *, bits=8, profile=None, alpha=None, smooth=None):
    actual = (obj['/Width'], obj['/Height'])
    assert actual == size, (name, 'expected', size, 'got', actual)
    assert obj['/BitsPerComponent'] == bits and obj['/Filter'] == '/FlateDecode', name
    space = obj['/ColorSpace']
    if profile:
        assert space[0] == '/ICCBased' and space[1].get_object()['/N'] == 1, name
        assert space[1].get_object().get_data() == profile, name
    else:
        assert space == '/DeviceGray', (name, space)
    hint = obj['/Interpolate'].value if '/Interpolate' in obj else None
    assert hint is smooth, (name, 'interpolation', hint)
    assert '/Decode' not in obj and '/Mask' not in obj, name
    assert (obj['/SMask'].get_data() if '/SMask' in obj else None) == alpha, (name, 'coverage')
    data = obj.get_data()
    assert len(data) == size[0] * size[1] * bits // 8, name
    assert data == expected, (name, 'gray samples')


def gray_page(export, dll, link, png, gray):
    def embed(data):
        return picture('data:image/png;base64,' + b64encode(data).decode('ascii'))

    # All three RGB channels carry exactly the same bytes as the gray PNG.
    image = Image.frombytes('L', SIZE, gray)
    rgb = rgb_png(image.convert('RGB').tobytes(), 8)
    third = (100, 50)
    cases = {
        '600ppi': (picture(link), HALF), '300ppi': (picture(link, 96, 48), SIZE),
        '450ppi': (picture(link, 64, 32), SIZE), '900ppi': (picture(link, 32, 16), third),
        'slice': (picture(link, 24, 24, preserveAspectRatio='xMidYMid slice'), HALF),
        'scaled': (picture(link, transform='scale(2)'), SIZE), 'embedded': (embed(png), HALF),
        'smooth': (picture(link, style='image-rendering:optimizeQuality'), HALF),
        'masked': (picture(link, mask='url(#fade)'), SIZE),
        'pixelated': (picture(link, style='image-rendering:pixelated'), SIZE),
    }
    cases.update({key: (node, SIZE) for key, node in protected_placements(link, png).items()})
    # Otherwise identical PNGs with calibration, transparency, deeper samples or Adam7.
    chunk = PNG['chunk']
    _, profile = PNG['picture_profiles'](dll)
    for name, tag, value in [('icc', b'iCCP', b'Gray\0\0' + zlib.compress(profile)),
                             ('gamma', b'gAMA', struct.pack('>I', 100000)), ('key', b'tRNS', b'\0\x22')]:
        cases[name] = (embed(png[:33] + chunk(tag, value) + png[33:]), SIZE)
    alpha = BytesIO()
    image.putalpha(131)
    image.save(alpha, format='PNG')
    cases['alpha'] = (embed(alpha.getvalue()), SIZE)
    deep = bytes(v for b in gray for v in (b, b ^ 0x5a))
    w, h = SIZE
    passes = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
              (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
    adam = b''.join(b'\0' + gray[y*w+x:(y+1)*w:dx] for x, y0, dx, dy in passes for y in range(y0, h, dy))
    rows = b''.join(b'\0' + deep[i:i+2*w] for i in range(0, len(deep), 2*w))
    for name, bits, interlace, data in [('deep', 16, 0, rows), ('adam7', 8, 1, adam)]:
        header = struct.pack('>IIBBBBB', w, h, bits, 0, 0, 0, interlace)
        cases[name] = (embed(png[:8] + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(data)) +
                             chunk(b'IEND', b'')), SIZE)
    kept = embed(png)
    samples = Image.new('L', SIZE, 79)
    tiff = BytesIO()
    samples.save(tiff, format='TIFF')
    kept.set('proof:samples', 'data:image/tiff;base64,' + b64encode(tiff.getvalue()).decode('ascii'))
    kept.set('proof:samples-for', sha256(png).hexdigest()[:16])
    cases['retained'] = (kept, SIZE)

    small = embed(rgb)
    small.attrib.update(width='32', height='16')
    refs = [embed(rgb), small]
    images = export('gray', refs + [p for p, _ in cases.values()], gray_setting='300')
    expected = {SIZE: gray}
    for size, obj in zip((HALF, third), images):
        assert obj['/ColorSpace'] == '/DeviceRGB' and (obj['/Width'], obj['/Height']) == size, size
        data = obj.get_data()
        assert data[::3] == data[1::3] == data[2::3], size
        expected[size] = data[::3]
    originals = {'deep': deep, 'retained': samples.tobytes()}
    masks = {'alpha': bytes([131]) * len(gray), 'key': bytes(0 if b == 34 else 255 for b in gray)}
    cache = {}
    for (name, (node, size)), obj in zip(cases.items(), images[len(refs):]):
        data = originals.get(name, expected[size])
        hint = {'smooth': True, 'pixelated': False}.get(name)
        check_gray(obj, name, size, data, bits=16 if name == 'deep' else 8, profile=profile if name == 'icc' else None,
                   alpha=masks.get(name), smooth=hint)
        if node.get('href') == link:
            ref = obj.indirect_reference.idnum
            assert cache.setdefault((size, hint), ref) == ref, (name, cache, ref)
    assert len(set(cache.values())) == len(cache) == 5, cache
    print('PASS gray', len(cases), 'placements and two RGB reference sizes', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', nargs='+', choices=CASES, default=CASES)
    args = parser.parse_args()
    units = args.data_dir / 'inkscape' / 'ui' / 'units.xml'
    if not units.is_file():
        parser.error(f'--data-dir must be the installed share directory. Missing {units}')
    out = args.output.resolve()
    out.mkdir(parents=True)
    raw, profile, gray, deep = fixtures(out)
    # Use the same six input paths for the snapshots and the later byte checks.
    # On the Windows runner a key from iterdir() did not match the joined path.
    names = ('rgb.png', 'jpeg.jpg', 'tagged.png', 'gray.png', 'alpha.png', 'deep.png')
    sources = {out / name: (out / name).read_bytes() for name in names}
    link = (out / 'rgb.png').as_uri()
    embedded = 'data:image/png;base64,' + b64encode(sources[out / 'rgb.png']).decode('ascii')

    def export(label, images, setting='300', *switches, gray_setting=None):
        env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
        env.pop('CAPY_DEBUG_PDF', None)
        env.pop('PROOF_TEST_PDF_FAILURE', None)
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = out / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        if setting is not None:
            group.set('org.inkscape.output.pdf.capypdf.downsampleRgb', setting)
        if gray_setting is not None:
            group.set('org.inkscape.output.pdf.capypdf.downsampleGray', gray_setting)
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        svg = ET.Element('svg', xmlns='http://www.w3.org/2000/svg', width='120', height=str(60 * len(images)))
        svg.set('xmlns:proof', 'urn:x-proof:document:1')
        if any('mask' in image.attrib for image in images):
            mask = ET.SubElement(ET.SubElement(svg, 'defs'), 'mask', id='fade')
            ET.SubElement(mask, 'rect', width='48', height='24', fill='#888')
        for i, image in enumerate(images):
            ET.SubElement(svg, 'g', transform=f'translate(0 {i * 60})').append(image)
        source = out / (label + '.svg')
        ET.ElementTree(svg).write(source, encoding='utf-8')
        sources[source] = source.read_bytes()
        target = out / (label + ('.ai' if label.endswith('native') else '.pdf'))
        command = [args.inkscape.resolve(), source, *switches, f'--export-filename={target}']
        result = subprocess.run(command, cwd=out, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        assert all(p.read_bytes() == data for p, data in sources.items()), (label, 'source changed')
        assert result.returncode == 0 and b'Error [' not in log, (label, result.returncode, log[-600:])
        if label.endswith('native'):
            assert '/Illustrator' in PdfReader(target).pages[0]['/PieceInfo'], label
        if label.endswith('latex'):
            assert target.with_suffix('.pdf_tex').is_file(), label
        found = PNG['painted_images'](target)
        assert len(found) == len(images), (label, 'expected', len(images), 'found', len(found))
        return found

    gray_link = (out / 'gray.png').as_uri()
    gray_png = sources[out / 'gray.png']
    if 'gray' in args.only:
        gray_page(export, args.dll_dir.resolve(), gray_link, gray_png, gray)

    if 'gray-choices' in args.only:
        # The original gray fixture is the green channel of rgb.png. Capture
        # both smaller sizes before turning RGB reduction off for the 150 case.
        expected = {SIZE: gray}
        for level, size, rgb in [(None, SIZE, '300'), ('off', SIZE, '300'), ('150', (100, 50), 'off'),
                                 ('96', (50, 25), '300')]:
            label = 'gray-' + (level or 'default')
            rows = [picture(gray_link, 50, 25) if level == '96' else picture(gray_link, 64, 32), picture(link)]
            if level is None:
                rows.extend([picture(link, 32, 16), picture(link, 16, 8)])
            mono, colour, *refs = export(label, rows, rgb, gray_setting=level)
            for obj, target in zip(refs, [(100, 50), (50, 25)]):
                expected[target] = check_rgb(obj, label, target, raw)[1::3]
            check_gray(mono, label, size, expected[size])
            check_rgb(colour, label, SIZE if rgb == 'off' else HALF, raw)
        print('PASS gray-choices default, off, 150 and 96 independent of RGB', flush=True)

    if 'gray-bypass' in args.only:
        for label, switch in (('gray-native', '--export-extension=org.inkscape.output.ai.native'),
                              ('gray-latex', '--export-latex')):
            node = picture('data:image/png;base64,' + b64encode(gray_png).decode('ascii'))
            obj, = export(label, [node], 'off', switch, gray_setting='300')
            check_gray(obj, label, SIZE, gray)
        print('PASS gray-bypass native AI and LaTeX', flush=True)

    if 'placements' in args.only:
        # The same file needs three cached image sizes. A slice clips a 48x24
        # fitted picture to a square and retains its sample spacing.
        cases = [
            ('600ppi', picture(link), HALF),
            ('300ppi', picture(link, 96, 48), SIZE),
            ('450ppi', picture(link, 64, 32), SIZE),
            ('rotated', picture(link, transform='matrix(0 1 -1 0 24 0)'), HALF),
            ('mirrored', picture(link, transform='matrix(-1 0 0 1 48 0)'), HALF),
            ('scaled', picture(link, transform='scale(2)'), SIZE),
            ('sheared', picture(link, transform='matrix(1 0 1 1 0 0)'), SIZE),
            # Both sample axes exceed 450 ppi, but the weakest direction is only 416.
            ('oblique', picture(link, transform='matrix(1 0 .75 1 0 0)'), SIZE),
            ('slice', picture(link, 24, 24, preserveAspectRatio='xMidYMid slice'), HALF),
            ('900ppi', picture(link, 32, 16), (100, 50)),
            ('embedded', picture(embedded), HALF),
        ]
        images = export('placements', [image for _, image, _ in cases])
        cache, samples = {}, {}
        for (name, _, size), obj in zip(cases, images):
            data = check_rgb(obj, name, size, raw)
            assert samples.setdefault(size, data) == data, (name, 'inconsistent resampling')
            if name != 'embedded':
                ref = obj.indirect_reference.idnum
                assert cache.setdefault(size, ref) == ref, (name, 'duplicate linked image', cache, ref)
        assert len(set(cache.values())) == 3, cache
        print('PASS placements', len(images), 'uses, three linked sizes', flush=True)

    if 'exclusions' in args.only:
        cases = {'ordinary': picture(link), 'pixelated': picture(link, style='image-rendering:pixelated'),
                 'masked': picture(link, mask='url(#fade)')}
        cases.update(protected_placements(link, sources[out / 'rgb.png']))
        for name in ('alpha', 'tagged', 'deep', 'gray', 'jpeg'):
            cases[name] = picture((out / (name + ('.jpg' if name == 'jpeg' else '.png'))).as_uri())
        images = export('exclusions', list(cases.values()))
        for name, obj in zip(cases, images):
            if name == 'ordinary':
                check_rgb(obj, name, HALF, raw)
                continue
            assert (obj['/Width'], obj['/Height']) == SIZE, name
            assert obj['/BitsPerComponent'] == (16 if name == 'deep' else 8), name
            if name == 'tagged':
                space = obj['/ColorSpace']
                assert space[0] == '/ICCBased' and space[1].get_object().get_data() == profile, name
            else:
                assert obj['/ColorSpace'] == ('/DeviceGray' if name == 'gray' else '/DeviceRGB'), name
            if name == 'jpeg':
                assert obj['/Filter'] == '/DCTDecode' and obj._data == sources[out / 'jpeg.jpg'], name
                continue
            assert obj.get_data() == {'gray': gray, 'deep': deep}.get(name, raw), name
            if name == 'alpha':
                assert obj['/SMask'].get_data() == bytes([131]) * (SIZE[0] * SIZE[1]), name
            if name == 'pixelated':
                assert obj['/Interpolate'].value is False, name
        print('PASS exclusions', len(images) - 1, 'preserved images and one reduced control', flush=True)

    if 'choices' in args.only:
        for setting, size in ((None, SIZE), ('off', SIZE), ('96', (64, 32)), ('150', (100, 50))):
            label = setting or 'default'
            obj, = export(label, [picture(link, 64, 32)], setting)
            check_rgb(obj, label, size, raw)
        print('PASS choices default, off, 96 and 150', flush=True)

    if 'bypass' in args.only:
        for label, switch in (('native', '--export-extension=org.inkscape.output.ai.native'), ('latex', '--export-latex')):
            obj, = export(label, [picture(embedded)], '300', switch)
            check_rgb(obj, label, SIZE, raw)
        print('PASS bypass native AI and LaTeX', flush=True)

    if 'marker' in args.only:
        # The 48 by 24 picture is 600 ppi alone. A two-pixel stroke paints
        # its marker at 96 by 48, so the same source has only 300 ppi there.
        rows = [picture(link)]
        for name in ('inline', 'defined'):
            row = ET.Element('g')
            parent = ET.SubElement(row, 'defs') if name == 'defined' else row
            marker = ET.SubElement(parent, 'marker', id=name, markerUnits='strokeWidth',
                                   markerWidth='48', markerHeight='24', refX='24', refY='12', viewBox='0 0 48 24')
            marker.append(picture(link))
            ET.SubElement(row, 'path', d='M2 30H64', stroke='black',
                          **{'stroke-width': '2', 'marker-end': f'url(#{name})'})
            rows.append(row)
        direct, inline, defined = export('marker', rows)
        check_rgb(direct, 'ordinary placement', HALF, raw)
        check_rgb(inline, 'marker outside defs', SIZE, raw)
        check_rgb(defined, 'marker inside defs', SIZE, raw)
        assert inline.indirect_reference.idnum == defined.indirect_reference.idnum
        print('PASS marker keeps full samples inside and outside defs', flush=True)


if __name__ == '__main__':
    main()

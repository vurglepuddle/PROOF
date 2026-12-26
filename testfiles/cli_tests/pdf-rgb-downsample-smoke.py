# SPDX-License-Identifier: GPL-2.0-or-later
"""Check optional PDF RGB downsampling at the fitted resolution of each placement."""
import argparse
from base64 import b64encode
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
CASES = ('placements', 'exclusions', 'choices', 'bypass', 'marker')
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

    def export(label, images, setting='300', *switches):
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
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        svg = ET.Element('svg', xmlns='http://www.w3.org/2000/svg', width='120', height=str(60 * len(images)))
        if any('mask' in image.attrib for image in images):
            mask = ET.SubElement(ET.SubElement(svg, 'defs'), 'mask', id='fade')
            ET.SubElement(mask, 'rect', width='48', height='24', fill='#888')
        for i, image in enumerate(images):
            ET.SubElement(svg, 'g', transform=f'translate(0 {i * 60})').append(image)
        source = out / (label + '.svg')
        ET.ElementTree(svg).write(source, encoding='utf-8')
        sources[source] = source.read_bytes()
        target = out / (label + ('.ai' if label == 'native' else '.pdf'))
        command = [args.inkscape.resolve(), source, *switches, f'--export-filename={target}']
        result = subprocess.run(command, cwd=out, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        assert all(p.read_bytes() == data for p, data in sources.items()), (label, 'source changed')
        assert result.returncode == 0 and b'Error [' not in log, (label, result.returncode, log[-600:])
        if label == 'native':
            assert '/Illustrator' in PdfReader(target).pages[0]['/PieceInfo'], label
        if label == 'latex':
            assert target.with_suffix('.pdf_tex').is_file(), label
        found = PNG['painted_images'](target)
        assert len(found) == len(images), (label, 'expected', len(images), 'found', len(found))
        return found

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

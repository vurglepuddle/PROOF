# SPDX-License-Identifier: GPL-2.0-or-later
"""Check optional RGB JPEG compression in exported PDFs using generated pictures."""
import argparse
from base64 import b64encode
from hashlib import sha256
from io import BytesIO
import os
from pathlib import Path
import runpy
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, JpegImagePlugin
from pypdf import PdfReader


RGB = runpy.run_path(str(Path(__file__).with_name('pdf-rgb-downsample-smoke.py')))
SIZE, HALF, picture = RGB['SIZE'], RGB['HALF'], RGB['picture']
CASES = ('choices', 'placements', 'exclusions', 'bypass')


def check_jpeg(obj, label, size, quality):
    assert (obj['/Width'], obj['/Height']) == size, label
    assert obj['/ColorSpace'] == '/DeviceRGB' and obj['/BitsPerComponent'] == 8, label
    assert obj['/Filter'] == '/DCTDecode', label
    assert not {'/Decode', '/Mask', '/SMask', '/DecodeParms'}.intersection(obj), label
    with Image.open(BytesIO(obj._data)) as image:
        assert image.format == 'JPEG' and image.mode == 'RGB' and image.size == size, label
        assert JpegImagePlugin.get_sampling(image) == 0, (label, 'expected 4:4:4')
        # libjpeg's first luminance coefficient is 16 before quality scaling.
        dc = image.quantization[0][0]
        assert dc == {60: 13, 80: 6, 95: 2}[quality], (label, quality, dc)
        w, h = size
        for i, expected in enumerate(RGB['COLOURS']):
            pixel = image.getpixel(((2 * i + 1) * w // 6, h // 4))
            assert max(abs(a - b) for a, b in zip(pixel, expected)) <= 6, (label, pixel, expected)
        # The lower half alternates black and white columns. Only a reduced
        # placement should blend those stripes to grey before compression.
        for x in range(30, 46):
            pixel = image.getpixel((x, 3 * h // 4))
            expected = (x % 2) * 255 if size == SIZE else 128
            assert max(abs(v - expected) for v in pixel) <= 16, (label, x, pixel, expected)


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
    raw, profile, gray, deep = RGB['fixtures'](out)
    names = ('rgb.png', 'jpeg.jpg', 'tagged.png', 'gray.png', 'alpha.png', 'deep.png')
    sources = {out / name: (out / name).read_bytes() for name in names}
    link = (out / 'rgb.png').as_uri()
    embedded = 'data:image/png;base64,' + b64encode(sources[out / 'rgb.png']).decode('ascii')

    def export(label, images, *switches, **settings):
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
        for key, value in settings.items():
            group.set('org.inkscape.output.pdf.capypdf.' + key, str(value))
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
        found = RGB['PNG']['painted_images'](target)
        assert len(found) == len(images), (label, 'expected', len(images), 'found', len(found))
        return found

    if 'choices' in args.only:
        obj, = export('default', [picture(link)])
        RGB['check_rgb'](obj, 'default', SIZE, raw)
        obj, = export('low', [picture(embedded)], jpegRgb=60, predictRgbImages='true')
        check_jpeg(obj, 'embedded with prediction enabled', SIZE, 60)
        print('PASS choices default lossless and low JPEG with prediction enabled', flush=True)

    if 'placements' in args.only:
        cases = [picture(link), picture(link, 96, 48), picture(link), picture(embedded)]
        first, full, again, inline = export('placements', cases, jpegRgb=95, downsampleRgb=300)
        check_jpeg(first, '600 ppi', HALF, 95)
        check_jpeg(full, '300 ppi', SIZE, 95)
        check_jpeg(inline, 'embedded 600 ppi', HALF, 95)
        assert first.indirect_reference.idnum == again.indirect_reference.idnum, 'duplicate reduced image'
        assert first.indirect_reference.idnum != full.indirect_reference.idnum, 'reused at the wrong size'
        print('PASS placements JPEG after reduction and at full size, linked and embedded', flush=True)

    if 'exclusions' in args.only:
        # No resize. The same link and interpolation need different cached
        # streams for a masked and an ordinary use, despite identical sizes.
        cases = {'masked': picture(link, mask='url(#fade)'), 'ordinary': picture(link),
                 'pixelated': picture(link, style='image-rendering:pixelated')}
        cases.update(RGB['protected_placements'](link, sources[out / 'rgb.png']))
        for name in names[1:]:
            cases[Path(name).stem] = picture((out / name).as_uri())
        # This otherwise eligible embedded PNG is only a preview. The bound
        # CMYK samples must reach the PDF untouched.
        samples = Image.new('CMYK', SIZE, (23, 57, 133, 209))
        tiff = BytesIO()
        samples.save(tiff, format='TIFF')
        kept = picture(embedded)
        kept.set('proof:samples', 'data:image/tiff;base64,' + b64encode(tiff.getvalue()).decode('ascii'))
        kept.set('proof:samples-for', sha256(sources[out / 'rgb.png']).hexdigest()[:16])
        cases['retained'] = kept
        images = export('exclusions', list(cases.values()), jpegRgb=80)
        for name, obj in zip(cases, images):
            if name == 'ordinary':
                check_jpeg(obj, name, SIZE, 80)
                continue
            assert (obj['/Width'], obj['/Height']) == SIZE, name
            assert obj['/BitsPerComponent'] == (16 if name == 'deep' else 8), name
            if name == 'retained':
                assert obj['/ColorSpace'] == '/DeviceCMYK' and obj.get_data() == samples.tobytes(), name
                continue
            if name == 'tagged':
                space = obj['/ColorSpace']
                assert space[0] == '/ICCBased' and space[1].get_object().get_data() == profile, name
            else:
                assert obj['/ColorSpace'] == ('/DeviceGray' if name == 'gray' else '/DeviceRGB'), name
            if name == 'jpeg':
                assert obj['/Filter'] == '/DCTDecode' and obj._data == sources[out / 'jpeg.jpg'], name
                continue
            assert obj['/Filter'] == '/FlateDecode', name
            assert obj.get_data() == {'gray': gray, 'deep': deep}.get(name, raw), name
            if name == 'alpha':
                assert obj['/SMask'].get_data() == bytes([131]) * (SIZE[0] * SIZE[1]), name
            if name == 'pixelated':
                assert obj['/Interpolate'].value is False, name
        print('PASS exclusions preserved CMYK, JPEG, alpha, profile, depth, grey, pixelated and mask', flush=True)

    if 'bypass' in args.only:
        for label, switch in (('native', '--export-extension=org.inkscape.output.ai.native'), ('latex', '--export-latex')):
            obj, = export(label, [picture(embedded)], switch, jpegRgb=60, downsampleRgb=300)
            RGB['check_rgb'](obj, label, SIZE, raw)
        print('PASS bypass native AI and LaTeX', flush=True)


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic Illustrator type fixture and press-number controls for the PDF writer."""
import argparse
import base64
import io
from collections import Counter
import hashlib
import os
from pathlib import Path
import subprocess
import struct

from PIL import Image, ImageCms
from pypdf import PdfReader
from pypdf.generic import IndirectObject


def profiles(out, run, program, gs):
    # Change only the device manufacturer. Description and ICC header ID
    # remain identical. A name or header-based comparison would collapse them.
    press = (Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc').read_bytes()
    foreign = press[:48] + b'ZZZZ' + press[52:]
    assert press != foreign
    for name, data in [('Press', press), ('Foreign', foreign)]:
        (out / (name + '.icc')).write_bytes(data)
    other = '#000000 icc-color(Foreign, 0, 0, 0, 1)'
    def document(body, defs=''):
        return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
                'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
                'xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK" proof:color-profile="Press" '
                'width="360" height="120"><defs>'
                f'<color-profile name="Press" xlink:href="{(out / "Press.icc").as_uri()}"/>'
                f'<color-profile name="Foreign" xlink:href="{(out / "Foreign.icc").as_uri()}"/>'
                f'{defs}</defs>{body}</svg>')

    def write(tag, source, kind):
        svg = out / (tag + '.svg')
        svg.write_text(source, encoding='utf-8')
        target = out / (tag + '.' + kind)
        extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
        log = run(program, svg, f'--export-filename={target}', *extra)
        (out / (tag + '-' + kind + '.log')).write_text(log, encoding='utf-8')
        reader = PdfReader(target)
        ids = set(reader.xref[0]) | set(reader.xref_objStm)
        return [reader.get_object(IndirectObject(n, 0, reader)) for n in ids if n], log

    def profile(cs):
        if isinstance(cs, list) and cs[0] == '/ICCBased':
            return cs[1].get_object().get_data()
        return cs

    body = (f'<rect id="flat" width="40" height="40" fill="{other}" proof:overprint="fill"/>'
            f'<path id="line" d="M50 50H90" stroke="{other}" stroke-width="10" fill="none"/>'
            '<rect id="ramp" x="100" width="80" height="80" fill="url(#fade)"/>')
    defs = f'<linearGradient id="fade"><stop stop-color="{other}"/><stop offset="1" stop-color="{other}"/></linearGradient>'
    for kind in ('pdf', 'ai'):
        objects, log = write('foreign', document(body, defs), kind)
        assert all(name in log for name in ('flat', 'line', 'ramp', 'different CMYK profile', 'left off')), log[-800:]
        warnings = [line for line in log.splitlines() if 'different CMYK profile' in line]
        assert len(warnings) == 1 and all(name in warnings[0] for name in ('flat', 'line', 'ramp')), warnings
        assert any(isinstance(o, list) and profile(o) == foreign for o in objects)
        assert any(isinstance(o, dict) and o.get('/ShadingType') == 2 and
                   profile(o['/ColorSpace']) == foreign for o in objects)
        print('PASS foreign paint and gradient', kind)
    inks = ''.join(f'<linearGradient id="{name}" inkscape:swatch="solid" proof:ink="{name}" '
                   f'proof:ink-alternate="#000000 icc-color({space}, 0, 0, 0, 1)">'
                   '<stop stop-color="device-cmyk(0 0 0 1)"/></linearGradient>'
                   for name, space in [('LocalInk', 'Press'), ('OtherInk', 'Foreign')])
    shapes = ('<rect width="50" height="50" fill="url(#LocalInk)"/>'
              '<rect x="60" width="50" height="50" fill="url(#OtherInk)"/>')
    objects, log = write('alternates', document(shapes, inks), 'pdf')
    alts = {str(o[1]): profile(o[2].get_object()) for o in objects if isinstance(o, list) and o[0] == '/Separation'}
    assert alts.get('/LocalInk') == '/DeviceCMYK' and alts.get('/OtherInk') == foreign, log[-600:]
    print('PASS press and foreign ink alternates')
    images = []
    for fmt in ('JPEG', 'TIFF'):
        for data in (None, press, foreign):
            buf = io.BytesIO()
            Image.new('CMYK', (8, 8), (0, 0, 0, 255)).save(buf, fmt, icc_profile=data)
            link = f'data:image/{fmt.lower()};base64,' + base64.b64encode(buf.getvalue()).decode()
            images.append(f'<image x="{50 * len(images)}" width="40" height="40" xlink:href="{link}"/>')
    objects, log = write('pictures', document(''.join(images)), 'pdf')
    spaces = [profile(o['/ColorSpace']) for o in objects if isinstance(o, dict) and o.get('/Subtype') == '/Image']
    assert spaces == ['/DeviceCMYK'] * 6, log[-600:]
    assert log.count('CMYK ink amounts kept') == 1, log[-600:]
    print('PASS press, foreign and untagged JPEG and TIFF')

    ink = (51, 153, 0, 0)
    original = Image.new('CMYK', (8, 8), ink)
    # Keep the description identical, but give the foreign press a different
    # cyan curve. This fixture's three A2B intents share the same lut16.
    start = struct.unpack_from('>I', foreign, foreign.index(b'A2B1', 132) + 4)[0]
    assert foreign[start:start+4] == b'mft2' and foreign[start+48:start+50] == bytes([1, 0])
    curve = struct.pack('>256H', *(round((i/255)**2 * 65535) for i in range(256)))
    foreign = foreign[:start+52] + curve + foreign[start+52+len(curve):]
    resource = (b'8BIM' + struct.pack('>H2xI', 1039, len(foreign)) + foreign +
                b'\0' * (len(foreign) % 2))
    psd = (b'8BPS' + struct.pack('>H6xHIIHHII', 1, 4, 8, 8, 8, 4, 0, len(resource)) +
           resource + bytes(6) + b''.join(bytes([255 - v]) * 64 for v in ink))
    images = []
    names = []
    for fmt in ('jpeg', 'tiff', 'psd'):
        path = out / ('placed.' + fmt)
        if fmt == 'psd':
            path.write_bytes(psd)
        else:
            original.save(path, icc_profile=foreign)
        mime = 'vnd.adobe.photoshop' if fmt == 'psd' else fmt
        embedded = f'data:image/{mime};base64,' + base64.b64encode(path.read_bytes()).decode()
        for index, href in enumerate((embedded, path.as_uri(), path.as_uri())):
            names.append(fmt + str(index))
            images.append(f'<image id="{names[-1]}" x="{40 * len(images)}" width="40" height="40" xlink:href="{href}"/>')
    for kind in ('pdf', 'ai'):
        objects, log = write('placements', document(''.join(images)), kind)
        warning = [line for line in log.splitlines() if 'CMYK ink amounts kept' in line]
        assert len(warning) == 1 and all(n in warning[0] for n in names), log[-900:]
        spaces = [o['/ColorSpace'] for o in objects if isinstance(o, dict) and o.get('/Subtype') == '/Image']
        assert spaces and set(spaces) == {'/DeviceCMYK'}, spaces
        run(gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep', '-r96',
            f'-sOutputFile={out / kind}-ink.tif', out / ('placements.' + kind))
        for plate, value in zip(('Cyan', 'Magenta', 'Yellow', 'Black'), ink):
            with Image.open(out / f'{kind}-ink({plate}).tif') as im:
                values = [255 - im.getpixel((20 + 40*i, 20)) for i in range(len(names))]
                assert max(abs(x - value) for x in values) <= 1, (kind, plate, values)
        print('PASS nine placements, four plates and one named warning', kind)
    expected = ImageCms.profileToProfile(original, ImageCms.ImageCmsProfile(io.BytesIO(press)),
                                         ImageCms.createProfile('sRGB'), outputMode='RGB',
                                         renderingIntent=1, flags=0x2000).getpixel((0, 0))  # black point compensation
    wrong = ImageCms.profileToProfile(original, ImageCms.ImageCmsProfile(io.BytesIO(foreign)),
                                      ImageCms.createProfile('sRGB'), outputMode='RGB',
                                      renderingIntent=1, flags=0x2000).getpixel((0, 0))
    assert max(abs(x-y) for x, y in zip(wrong, expected)) > 10, (wrong, expected)
    run(program, out / 'placements.svg', f'--export-filename={out / "placements.png"}')
    with Image.open(out / 'placements.png') as im:
        for i, name in enumerate(names):
            actual = im.convert('RGB').getpixel((20 + 40*i, 20))
            assert max(abs(x-y) for x, y in zip(actual, expected)) <= 2, (name, actual, expected)
    print('PASS nine press previews', expected)
    # Old screen bytes must not decide the press preview of valid retained CMYK.
    preview = io.BytesIO()
    Image.new('RGB', (8, 8), 'red').save(preview, 'PNG')
    display = preview.getvalue()
    digest = hashlib.sha256(display).hexdigest()[:16]
    kept = base64.b64encode((out / 'placed.tiff').read_bytes()).decode()
    screen = base64.b64encode(display).decode()
    body = (f'<image width="40" height="40" proof:samples-for="{digest}" '
            f'proof:samples="data:image/tiff;base64,{kept}" xlink:href="data:image/png;base64,{screen}"/>')
    (out / 'kept.svg').write_text(document(body), encoding='utf-8')
    run(program, out / 'kept.svg', f'--export-filename={out / "kept.png"}')
    with Image.open(out / 'kept.png') as im:
        actual = im.convert('RGB').getpixel((20, 20))
        assert max(abs(x-y) for x, y in zip(actual, expected)) <= 2, (actual, expected)
    print('PASS bound CMYK samples use the assigned press')

    # A filter takes the RGB raster path, even for a solid K-only fill.
    blur = '<filter id="blur"><feGaussianBlur stdDeviation="2"/></filter>'
    item = ('<rect id="filtered" width="100" height="80" filter="url(#blur)" '
            'fill="#000000 icc-color(Press, 0, 0, 0, 1)"/>')
    objects, log = write('effect', document(item, blur), 'pdf')
    assert 'filtered' in log and 'CMYK ink amounts may change' in log, log[-600:]
    assert any(isinstance(o, dict) and o.get('/Subtype') == '/Image' and
               o.get('/ColorSpace') == '/DeviceRGB' for o in objects)
    print('PASS RGB filter rasterization reported')


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'gs', 'dll-dir', 'data-dir', 'output', 'sample'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(*cmd):
        r = subprocess.run(cmd, env=env, capture_output=True, timeout=45)
        if r.returncode:
            raise RuntimeError(r.stderr.decode('utf-8', 'replace'))
        return (r.stdout + r.stderr).decode('utf-8', 'replace')

    def plates(path, tag):
        run(args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            '-r288', f'-sOutputFile={out / tag}.tif', path)
        channels = []
        for ink in ('Cyan', 'Magenta', 'Yellow', 'Black'):
            with Image.open(out / f'{tag}({ink}).tif') as im:
                channels.append(im.convert('L'))
        # Count actual solid plate combinations, independently of text hinting and positioning.
        counts = Image.merge('CMYK', channels).getcolors(65536)
        values = Counter()
        for count, pixel in counts:
            values[tuple(round((255 - x) * 100 / 255) for x in pixel)] += count
        return {p for p, n in values.items() if n >= 40}

    sample = args.sample.resolve()
    assert hashlib.sha256(sample.read_bytes()).hexdigest().startswith('9de9abca23')
    expected = {(20, 60, 0, 0), (0, 0, 0, 100), (0, 0, 100, 0), (20, 60, 100, 0), (20, 60, 0, 100),
                (0, 0, 100, 100), (20, 60, 100, 100)}
    failed = 0
    for kind in ('reference', 'pdf', 'ai'):
        target = sample
        log = ''
        if kind != 'reference':
            target = out / ('reexport.' + kind)
            extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
            log = run(args.inkscape, sample, f'--export-filename={target}', *extra)
            (out / (kind + '.log')).write_text(log, encoding='utf-8')
        got = plates(target, kind)
        ok = expected == got - {(0, 0, 0, 0)} and 'left off' not in log and 'opens from its PDF page' not in log
        failed += not ok
        print('PASS' if ok else 'FAIL', kind, sorted(got)[:15], flush=True)
    profiles(out, run, args.inkscape, args.gs)
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()

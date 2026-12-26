# SPDX-License-Identifier: GPL-2.0-or-later
"""Check lossless TIFF prediction on eligible RGB images in standalone PDFs."""
import argparse
from base64 import b64decode, b64encode
from io import BytesIO
import os
from pathlib import Path
import random
import runpy
import struct
import subprocess
import xml.etree.ElementTree as ET
import zlib

from PIL import Image, ImageCms
from pypdf import PdfReader


PNG = runpy.run_path(str(Path(__file__).with_name('pdf-png-depth-smoke.py')))
W, H = 131, 24
PREDICTED = ('ramp', 'embedded')


def fixtures(out):
    # Unequal first pixels on every row, descending channels and byte wraparound.
    rgb = bytes(v % 256 for y in range(H) for x in range(W)
                for v in (3 * x + 7 * y, 245 - 2 * x - 9 * y, x + 11 * y))
    image = Image.frombytes('RGB', (W, H), rgb)
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile('sRGB')).tobytes()
    svg = ET.Element('svg', xmlns='http://www.w3.org/2000/svg', width=str(W + 1))
    expected = {}

    def add(name, picture, *, data=None, raw=None, bits=8, icc=None):
        if data is None:
            buffer = BytesIO()
            picture.save(buffer, 'JPEG' if name == 'jpeg' else 'PNG', icc_profile=icc)
            data = buffer.getvalue()
        if name == 'embedded':
            href = 'data:image/png;base64,' + b64encode(data).decode('ascii')
        else:
            source = out / (name + ('.jpg' if name == 'jpeg' else '.png'))
            source.write_bytes(data)
            href = source.as_uri()
        hint = 'optimizeQuality' if name == 'embedded' else 'optimizeSpeed'
        ET.SubElement(svg, 'image', href=href, width=str(picture.width), height=str(picture.height),
                      y=str(len(expected) * H), style='image-rendering:' + hint)
        alpha = picture.getchannel('A').tobytes() if picture.mode == 'RGBA' else None
        if alpha:
            picture = picture.convert('RGB')
        expected[name] = (picture.size, bits, icc, alpha, data if name == 'jpeg' else raw or picture.tobytes())

    # Distinguish the two placements and catch swapped or inverted rows on reopen.
    add('ramp', image)
    add('embedded', Image.frombytes('RGB', image.size, bytes(255 - v for v in rgb)))
    add('noise', Image.frombytes('RGB', image.size, random.Random(907).randbytes(len(rgb))))
    add('solid', Image.new('RGB', image.size, (24, 177, 203)))
    add('tiny', image.crop((0, 0, 3, 2)))
    # More than 128 bytes of pixels. Differencing saves something, but too little.
    add('small-saving', Image.frombytes('RGB', (27, 2), rgb[:81] * 2))
    add('jpeg', image)
    add('tagged', image, icc=profile)
    add('gray', image.getchannel('G'))
    rgba = image.copy()
    rgba.putalpha(image.getchannel('R'))
    add('alpha', rgba)
    # Hand-build a true 16-bit PNG so the low bytes are independent of the preview.
    raw = bytes(v for c in rgb for v in (c, c ^ 0x5a))
    rows = b''.join(b'\0' + raw[y * W * 6:(y + 1) * W * 6] for y in range(H))
    chunk = PNG['chunk']
    add('deep', image, bits=16, raw=raw, data=b'\x89PNG\r\n\x1a\n' +
        chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 16, 2, 0, 0, 0)) +
        chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
    svg.set('height', str(H * len(expected)))
    source = out / 'sheet.svg'
    ET.ElementTree(svg).write(source, encoding='utf-8')
    return source, expected


def inspect(path, expected, enabled):
    images = PNG['painted_images'](path)
    assert len(images) == len(expected), (path, len(images))
    streams = {}
    for obj, (name, (size, bits, profile, alpha, raw)) in zip(images, expected.items()):
        label = path.name, name
        assert (obj['/Width'], obj['/Height']) == size and obj['/BitsPerComponent'] == bits, label
        assert obj['/Interpolate'].value is (name == 'embedded'), label
        assert '/Mask' not in obj and '/Decode' not in obj and ('/SMask' in obj) == bool(alpha), label
        if alpha:
            mask = obj['/SMask']
            assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == 8, label
            assert '/DecodeParms' not in mask and zlib.decompress(mask._data) == alpha, label
        space = obj['/ColorSpace']
        if profile:
            assert space[0] == '/ICCBased' and space[1].get_object().get_data() == profile, label
        else:
            assert space == ('/DeviceGray' if name == 'gray' else '/DeviceRGB'), label
        streams[name] = obj._data
        if name == 'jpeg':
            assert obj['/Filter'] == '/DCTDecode' and obj._data == raw, label
            continue
        assert obj['/Filter'] == '/FlateDecode', label
        decoded = bytearray(zlib.decompress(obj._data))
        assert len(decoded) == len(raw), label
        if enabled and name in PREDICTED:
            assert '/DecodeParms' in obj, (label, 'missing TIFF predictor')
            params = obj['/DecodeParms']
            assert (params['/Predictor'], params['/Columns'], params['/Colors'],
                    params.get('/BitsPerComponent', 8)) == (2, W, 3, 8), (label, params)
            # Undo the horizontal differences ourselves. Each scanline resets all channels.
            for row in range(0, len(decoded), W * 3):
                for i in range(row + 3, row + W * 3):
                    decoded[i] = (decoded[i] + decoded[i - 3]) & 255
        else:
            assert '/DecodeParms' not in obj, (label, 'unexpected predictor')
        assert decoded == raw, (label, 'sample bytes changed')
    return streams


def check_reopened(path, expected):
    # The alpha control's separate mask can precede all artwork in defs.
    # Follow the drawing groups in paint order, excluding definition trees.
    def painted(parent):
        for child in parent:
            if child.tag == '{http://www.w3.org/2000/svg}image':
                yield child
            elif child.tag == '{http://www.w3.org/2000/svg}g':
                yield from painted(child)

    images = list(painted(ET.parse(path).getroot()))
    assert len(images) == len(expected), (path, 'painted image count', len(images), len(expected))
    for name, node in zip(PREDICTED, images):
        href = node.get('href') or node.get('{http://www.w3.org/1999/xlink}href', '')
        assert href.startswith('data:image/png;base64,'), (name, 'missing embedded PNG')
        with Image.open(BytesIO(b64decode(href.split(',', 1)[1]))) as png:
            assert png.format == 'PNG' and png.size == (W, H), (name, png.format, png.size)
            rgba = png.convert('RGBA')
            assert rgba.getchannel('A').getextrema() == (255, 255), (name, 'unexpected transparency')
            # The PDF coordinate flip belongs to the placement, never the sample rows.
            assert rgba.convert('RGB').tobytes() == expected[name][-1], (name, 'reopened RGB samples changed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    env.pop('CAPY_DEBUG_PDF', None)
    env.pop('PROOF_TEST_PDF_FAILURE', None)
    source, expected = fixtures(out)

    def run(label, *command):
        result = subprocess.run(command, cwd=out, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        assert result.returncode == 0 and b'Error [' not in log, (label, result.returncode, log[-600:])

    def export(version, setting):
        label = version + {None: '-default', False: '-off', True: '-on'}[setting]
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            folder = out / (label + '-profile') / key.lower()
            folder.mkdir(parents=True)
            env[key] = str(folder)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        if setting is not None:
            group.set('org.inkscape.output.pdf.capypdf.predictRgbImages', str(setting).lower())
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        pdf = out / (label + '.pdf')
        run(label, args.inkscape.resolve(), source, f'--export-filename={pdf}', '--export-pdf-version=' + version)
        assert PdfReader(pdf).pdf_header == '%PDF-' + version, label
        streams = inspect(pdf, expected, setting)
        run(label + '-draw', args.pdftocairo.resolve(), '-png', '-singlefile', '-r', '96', pdf, out / label)
        with Image.open(out / (label + '.png')) as drawn:
            assert drawn.size == (W + 1, H * len(expected)), (label, drawn.size)
            pixels = drawn.convert('RGB').tobytes()
        return streams, pixels, pdf.stat().st_size

    for version, setting in (('1.7', None), ('2.0', False)):
        plain, before, size = export(version, setting)
        packed, after, smaller = export(version, True)
        assert before == after, (version, 'render changed')
        assert smaller < size, (version, size, smaller)
        for name in expected:
            if name in PREDICTED:
                assert len(plain[name]) - len(packed[name]) >= 128, (version, name)
            else:
                assert plain[name] == packed[name], (version, name, 'stream changed')
        print('PASS', version, len(expected), 'placements, exact samples and render, bytes', size, 'to', smaller, flush=True)

    reopened = out / 'reopened.svg'
    run('reopen', args.inkscape.resolve(), out / '2.0-on.pdf', f'--export-filename={reopened}')
    check_reopened(reopened, expected)
    print('PASS linked and embedded RGB ramps reopen as exact opaque PNGs in PROOF', flush=True)


if __name__ == '__main__':
    main()

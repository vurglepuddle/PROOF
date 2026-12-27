# SPDX-License-Identifier: GPL-2.0-or-later
"""A PDF picture reduced to its RGB preview must not look like an ordinary RGB original."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from pypdf import PdfWriter
from pypdf.generic import (ArrayObject as A, BooleanObject as B, ByteStringObject as Bytes,
                           DecodedStreamObject, DictionaryObject as D, NameObject as N, NumberObject as I)

SVG = '{http://www.w3.org/2000/svg}'
PROOF = '{urn:x-proof:document:1}'
MARK = PROOF + 'pdf-devicen-preview'
HREF = '{http://www.w3.org/1999/xlink}href'


def make_pdf(path, controls):
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(80, 20)
    images, states = D(), D()
    commands = []

    def stream(data, **fields):
        obj = DecodedStreamObject()
        obj.update({N('/' + key): value for key, value in fields.items()})
        obj.set_data(data)
        return writer._add_object(obj)

    # Two independent tints map to C and M only in the alternate preview.
    unit = [I(0), I(1)]
    alternate = stream(b'{ 0 0 }', FunctionType=I(4), Domain=A(unit * 2), Range=A(unit * 4))

    def inks(one, two):
        return A([N('/DeviceN'), A([N('/' + one), N('/' + two)]), N('/DeviceCMYK'), alternate])

    def picture(space, data, **fields):
        return stream(data, Type=N('/XObject'), Subtype=N('/Image'), ColorSpace=space,
                      Width=I(2), Height=I(2), BitsPerComponent=I(8), **fields)

    def paint(ref, state=''):
        i = len(images)
        images[N(f'/I{i}')] = ref
        commands.append(f'q 14 0 0 14 {20*i + 3} 3 cm {state} /I{i} Do Q\n')

    channels = inks('Sky', 'Rose')
    pixels = bytes([0, 0, 255, 0, 0, 255, 255, 255])
    rgb = picture(N('/DeviceRGB'), bytes([255, 0, 0] * 4))
    if controls:
        paint(picture(inks('Cyan', 'Magenta'), pixels))
        paint(picture(inks('Sky', 'None'), pixels))
        paint(picture(N('/DeviceCMYK'), bytes([0, 0, 0, 100] * 4)))
        # DeviceN inside a luminosity mask contributes coverage, not a printed ink.
        group = stream(b'/Art Do', Type=N('/XObject'), Subtype=N('/Form'), BBox=A([I(0), I(0), I(1), I(1)]),
                       Group=D({N('/S'): N('/Transparency'), N('/I'): B(True), N('/CS'): N('/DeviceRGB')}),
                       Resources=D({N('/XObject'): D({N('/Art'): picture(channels, pixels)})}))
        states[N('/UseMask')] = D({N('/SMask'): D({N('/S'): N('/Luminosity'), N('/G'): group})})
        paint(rgb, '/UseMask gs')
    else:
        paint(picture(channels, pixels))
        palette = A([N('/Indexed'), inks('Black', 'Sky'), I(3), Bytes(pixels)])
        paint(picture(palette, bytes(range(4))))
        # The visible picture needs the warning. Its alpha image does not.
        alpha = picture(N('/DeviceGray'), bytes([0, 125, 190, 255]))
        paint(picture(channels, pixels, SMask=alpha))
        paint(rgb)
    page[N('/Resources')] = D({N('/XObject'): images, N('/ExtGState'): states})
    page[N('/Contents')] = stream(''.join(commands).encode('ascii'))
    writer.write(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    for variable in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / variable.lower()
        folder.mkdir()
        env[variable] = str(folder)

    def run(label, *options):
        result = subprocess.run([args.inkscape.resolve(), *options], cwd=out, env=env, capture_output=True,
                                timeout=90, stdin=subprocess.DEVNULL)
        (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
        assert result.returncode == 0, (label, result.stderr[-700:])
        return result

    for name in ('art', 'controls'):
        make_pdf(out / (name + '.pdf'), name == 'controls')
        result = run(name, name + '.pdf', '--export-filename=' + str(out / (name + '.svg')))
        assert result.stderr.count(b'DeviceN pictures opened as RGB previews') == (name == 'art'), name
        tree = ET.parse(out / (name + '.svg'))
        masks = tree.findall(f'.//{SVG}mask//{SVG}image')
        assert masks and all(MARK not in image.attrib for image in masks), name
        images = [image for image in tree.iter(SVG + 'image') if image not in masks]
        assert len(images) == 4, name
        if name == 'controls':
            assert not any(MARK in image.attrib for image in images)
            assert sum(PROOF + 'samples' in image.attrib for image in images) == 1
            continue

        marked = [image for image in images if MARK in image.attrib]
        assert len(marked) == 3
        ids = {image.attrib['id'] for image in marked}
        for image in marked:
            assert PROOF + 'samples' not in image.attrib and PROOF + 'ink' not in image.attrib
            data = base64.b64decode(image.attrib[HREF].split(',', 1)[1])
            assert image.attrib[MARK] == hashlib.sha256(data).hexdigest()[:16]
        # Keep the old marker and replace only the PNG with another 2 x 2 picture.
        donor, = [image for image in images if MARK not in image.attrib]
        stale = marked[0].attrib['id']
        text = (out / 'art.svg').read_bytes()
        before, after = marked[0].attrib[HREF].encode(), donor.attrib[HREF].encode()
        assert before != after and before in text
        (out / 'replaced.svg').write_bytes(text.replace(before, after, 1))

    result = run('preflight', '--preflight=print', 'art.svg', 'replaced.svg', 'controls.svg')
    reports = [json.loads(line) for line in result.stdout.splitlines()]
    assert len(reports) == 3
    for report, expected in zip(reports, (ids, ids - {stale}, set())):
        assert not report['spot_inks'] and report['counts']['spot_paints'] == 0
        rows = [row for row in report['findings'] if row['rule'] == 'devicen-preview']
        assert sorted(row['object'] for row in rows) == sorted(expected), rows
        assert all(row['severity'] == 'warning' and row['page'] == 1 and row['object'] == row['source']
                   and 'DeviceN' in row['message'] and 'original PDF' in row['message'] for row in rows)
        regular = {row['object'] for row in report['findings'] if row['rule'] == 'rgb-image'}
        assert regular.isdisjoint(expected)
        if expected:
            assert regular == {donor.attrib['id']} | (ids - expected)
    print('PASS DeviceN preview warning, masks, process channels and replacement PNG')


if __name__ == '__main__':
    main()

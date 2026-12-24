# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic Illustrator stories. Read both the private text and the PDF pen."""
import argparse
import base64
import ctypes
import math
import os
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET

import numpy as np
from pypdf import PdfReader
from pypdf.generic import ContentStream
from PIL import Image


def records(pdf, lib):
    private = pdf.pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    packed = packed.removeprefix(b'%AI24_ZStandard_Data')
    lib.ZSTD_decompress.restype = ctypes.c_size_t
    buf = ctypes.create_string_buffer(2 ** 20)
    n = lib.ZSTD_decompress(buf, len(buf), packed, len(packed))
    assert n <= len(buf)
    return buf.raw[:n]


def text_data(data):
    encoded = data.split(b'/AI11TextDocument : /ASCII85Decode ,', 1)[1].split(b'~>', 1)[0]
    return base64.a85decode(b''.join(line.removeprefix(b'%') for line in encoded.splitlines()))


def pens(pdf, stream, resources, basis, width=1):
    stack = []
    for operands, op in ContentStream(stream, pdf).operations:
        if op == b'q':
            stack.append((basis, width))
        elif op == b'Q':
            basis, width = stack.pop()
        elif op == b'cm':
            basis = np.asarray(operands[:4], float).reshape(2, 2) @ basis
        elif op == b'w':
            width = float(operands[0])
        elif op == b'Do':
            form = resources['/XObject'][operands[0]]
            assert form['/Subtype'] == '/Form'
            m = np.asarray(form.get('/Matrix', [1, 0, 0, 1])[:4], float).reshape(2, 2)
            yield from pens(pdf, form, form.get('/Resources', resources).get_object(), m @ basis, width)
        elif op in (b'S', b's', b'B', b'B*'):
            yield width * np.linalg.svd(basis, compute_uv=False)
    assert not stack


def fixture(name):
    matrix = 'translate(50 135) scale(3 1)'
    width = 4
    size = 60
    content = 'HO'
    definitions = ''
    extra = ''
    if name == 'tall':
        matrix = 'translate(50 195) scale(1 3)'
    if name == 'turned':
        matrix = 'translate(50 210) rotate(-30) scale(3 1)'
    if name == 'mirror':
        matrix = 'translate(360 135) scale(-3 1)'
    if name == 'scaled-pen':
        width *= math.sqrt(3)
    if name == 'skew':
        matrix = 'translate(120 185) scale(3 1) rotate(-30)'
    if name == 'tracked':
        extra = 'letter-spacing="3"'
        content = 'A V'
    if name == 'lines':
        size, width = 32, 2
        matrix = 'translate(225 60) scale(3 1)'
        extra = 'text-anchor="middle"'
        content = ''.join(f'<tspan x="0" y="{i * 55}">{s}</tspan>' for i, s in enumerate(['Wide', 'Hi', 'Type']))
    if name == 'area':
        size, width = 24, 2
        matrix = 'translate(40 25) scale(3 1)'
        definitions = '<rect id="box" x="0" y="0" width="125" height="180"/>'
        extra = 'style="shape-inside:url(#box);white-space:pre"'
        content = 'Wide area type with three lines'
    if name == 'baseline':
        size, width = 40, 3
        definitions = '<path id="base" d="M0 0H130"/>'
        content = '<textPath href="#base" startOffset="10">HO</textPath>'
    source = f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
        xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="460pt" height="240pt"
        viewBox="0 0 460 240" proof:color-mode="CMYK"><defs>{definitions}</defs>
        <text id="type" inkscape:label="{name}" proof:even-stroke="true" transform="{matrix}"
           font-family="Arial" font-size="{size}" fill="device-cmyk(0 .2 1 0)"
           stroke="device-cmyk(0 0 0 1)" stroke-width="{width / math.sqrt(3):.12f}"
           xml:space="preserve" {extra}>{content}</text></svg>'''
    return source, width, size


def main():
    parser = argparse.ArgumentParser()
    for key in ['inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm']:
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--part', type=int, choices=range(4))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               INKSCAPE_PROFILE_DIR=str(out / 'profile'), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    lib = ctypes.CDLL(str(args.dll_dir.resolve() / 'libzstd.dll'))

    def export(src, dst, *options):
        cmd = [args.inkscape, src, f'--export-filename={dst}', *options]
        if dst.suffix == '.ai':
            cmd.append('--export-extension=org.inkscape.output.ai.native')
        r = subprocess.run(cmd, capture_output=True, env=env, timeout=40)
        assert r.returncode == 0 and dst.exists(), (dst.stem, r.stderr[-800:])
        return r.stderr

    def raster(file):
        prefix = out / file.stem
        subprocess.run([args.pdftoppm, '-r', '144', '-singlefile', '-png', file, prefix],
                       env=env, capture_output=True, check=True, timeout=20)
        with Image.open(prefix.with_suffix('.png')) as im:
            return np.asarray(im.convert('RGB'), dtype=int)

    if args.part in (None, 3):
        # A landscape board and a portrait board with a quarter-turned story.
        path = out / 'boards.svg'
        source, _, _ = fixture('wide')
        source = source.replace('<defs>', '<defs><view id="a" viewBox="0 0 460 240"/>'
                                '<view id="b" viewBox="480 0 240 460"/>')
        source = source.replace('</svg>', '<text id="next" proof:even-stroke="true" '
                                'font-family="Arial" font-size="45" fill="device-cmyk(0 .2 1 0)" '
                                'stroke="device-cmyk(0 0 0 1)" stroke-width="1.5" '
                                'transform="translate(580 50) rotate(90) scale(4 1)">HO</text></svg>')
        path.write_text(source, encoding='utf8')
        for i in range(2):
            native = out / f'boards{i}.ai'
            export(path, native, '--pages=all')
            pdf = PdfReader(native)
            assert len(pdf.pages) == 2
            for page, box in zip(pdf.pages, [(460, 240), (240, 460)]):
                assert (page.mediabox.width, page.mediabox.height) == box
                # Both pages place one shared form. The page box crops it.
                found = list(pens(pdf, page.get_contents(), page['/Resources'], np.eye(2)))
                assert len(found) == 2 and np.allclose(found, [[4, 4], [3, 3]], atol=.0001), found
            subprocess.run([args.pdftoppm, '-r', '144', '-png', native, out / native.stem], env=env,
                           capture_output=True, check=True, timeout=20)
            for page in (1, 2):
                with Image.open(out / f'{native.stem}-{page}.png') as im:
                    bounds = (255 - np.asarray(im.convert('L')) > 100).nonzero()
                    y, x = map(np.ptp, bounds)
                    assert (x > 3 * y if page == 1 else y > 3 * x), (page, x, y)
            path = out / f'boards{i}.svg'
            export(native, path, '--pages=all')
            assert len(ET.parse(path).findall('.//{*}text')) == 2
        assert text_data(records(PdfReader(out / 'boards0.ai'), lib)) == text_data(records(pdf, lib))
        print('PASS two boards and a quarter turn')
        if args.part == 3:
            return

    cases = ['wide', 'tall', 'turned', 'mirror', 'scaled-pen', 'skew', 'tracked', 'lines', 'area', 'baseline']
    for name in cases if args.part is None else cases[args.part::3]:
        src, width, size = fixture(name)
        path = out / (name + '.svg')
        path.write_text(src, encoding='utf8')
        a, b = out / (name + '.ai'), out / (name + '-again.ai')
        log = export(path, a)
        assert (b'Skewed text was converted' in log) == (name == 'skew'), (name, log[-500:])
        svg = out / (name + '-back.svg')
        export(a, svg)
        root = ET.parse(svg).getroot()
        texts = root.findall('.//{*}text')
        if name == 'skew':
            assert not texts and root.findall('.//{*}path')
        else:
            assert len(texts) == 1 and texts[0].get('{urn:x-proof:document:1}even-stroke') == 'true', name
            assert texts[0].get('{urn:x-proof:document:1}ai-story') == '0', name
            if name == 'area':
                assert [run.text for run in texts[0].findall('{*}tspan')] == [
                    'Wide area ', 'type with ', 'three lines']
            if name == 'baseline':
                offset = float(texts[0].find('{*}textPath').get('startOffset'))
                assert abs(offset - 10) < .000001, offset
        export(svg, b)
        stories, art = [], []
        for file in (a, b):
            pdf = PdfReader(file)
            page = pdf.pages[0]
            found = list(pens(pdf, page.get_contents(), page['/Resources'], np.eye(2)))
            assert found and np.allclose(found, width, atol=.0001), (file.stem, found)
            private = records(pdf, lib)
            # Save As changes the source title and generates fresh board IDs.
            art.append([line for line in private.splitlines()
                        if not line.startswith(b'%%Title:') and b'(ArtboardUUID) ,' not in line])
            if name == 'skew':
                assert b'/AI11Text :' not in private and b'(skew)' in private
                assert any(abs(float(v) - width) < .0001 for v in re.findall(rb'([0-9.]+) w ', private))
                continue
            data = text_data(private)
            stories.append(data)
            styles = re.findall(rb'/5 0 /6 << /0 \d+ /1 ([0-9.]+) /4 .*?/6 ([0-9.]+) .*?/63 ([0-9.]+)', data)
            assert styles, file.stem
            expected = size * (3 if name == 'tall' else 1)
            for run in styles:
                assert np.allclose(list(map(float, run)), [expected, 1/3 if name == 'tall' else 3, width],
                                   rtol=0, atol=.00001), (file.stem, run)
            frame = data.split(b'/8 << /0 [', 1)[1].split(b'>> >> >> ]', 1)[0]
            axes = list(map(float, re.search(rb'/2 \[ ([-.0-9 ]+)\]', frame)[1].split()))[:4]
            want = {'turned': [math.sqrt(.75), -.5, .5, math.sqrt(.75)],
                    'mirror': [-1, 0, 0, 1]}.get(name, [1, 0, 0, 1])
            assert np.allclose(axes, want, rtol=0, atol=.000001), (file.stem, axes)
        if stories:
            assert stories[0] == stories[1], name + ' story changed on its second save'
        assert art[0] == art[1], name + ' private drawing changed on its second save'
        # Hinting can change boundary pixels when live letters become paths.
        # Count pixels that also differ at all four direct neighbours.
        diff = np.abs(raster(a) - raster(b)).max(axis=2) > 60
        core = (diff[1:-1, 1:-1] & diff[2:, 1:-1] & diff[:-2, 1:-1] &
                diff[1:-1, 2:] & diff[1:-1, :-2])
        assert not core.any(), (name, core.sum())
        print('PASS', name, int(diff.sum()), 'edge differences, 0 core', flush=True)


if __name__ == '__main__':
    main()

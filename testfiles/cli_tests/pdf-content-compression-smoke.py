# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare compressed and plain PDF drawing commands, their resources and the pages they draw."""
import argparse
import base64
import io
import os
from pathlib import Path
import struct
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import DecodedStreamObject, DictionaryObject, NameObject as N, RectangleObject


DRAWING = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 width="192" height="96" viewBox="0 0 192 96">
 <defs>
  <view id="art" viewBox="0 0 192 96"/>
  <view id="blank" viewBox="240 0 192 96"/>
  <pattern id="tile" patternUnits="userSpaceOnUse" width="12" height="12">
   <rect width="8" height="8" fill="#2590ae"/>
  </pattern>
 </defs>
 <rect x="6" y="6" width="84" height="48" fill="url(#tile)"/>
 <path fill="#d63621" d="M10 48 C10 4 58 4 84 48 Z" opacity=".65"/>
 <text x="8" y="80" font-family="sans-serif" font-size="16">Proof 42</text>
 <image x="102" y="8" width="36" height="36" xlink:href="data:image/png;base64,{png}"/>
 <image x="148" y="8" width="36" height="36" xlink:href="placed.pdf"/>
</svg>"""
SIMPLE = """<svg xmlns="http://www.w3.org/2000/svg" width="96" height="64" viewBox="0 0 96 64">
 <rect fill="#d63621" x="8" y="8" width="32" height="32"/>
</svg>"""
ALPHA = bytes([255, 0, 64, 192])
PLACED = b'/Plain Do /Packed Do'
NESTED = {'/Plain': b'1 0.8 0 rg 0 0 12 24 re f', '/Packed': b'0 0.5 0 rg 12 0 12 24 re f'}


def fixtures(root):
    """The placed page becomes a Form. The two Forms inside it are copied from the source."""
    writer = PdfWriter()
    writer.pdf_header = '%PDF-1.7'
    page = writer.add_blank_page(width=24, height=24)
    forms = DictionaryObject()
    for name, data in NESTED.items():
        form = DecodedStreamObject()
        form.set_data(data)
        form[N('/Type')] = N('/XObject')
        form[N('/Subtype')] = N('/Form')
        form[N('/BBox')] = RectangleObject([0, 0, 24, 24])
        form[N('/Resources')] = DictionaryObject()
        forms[N(name)] = writer._add_object(form.flate_encode() if name == '/Packed' else form)
    page[N('/Resources')] = DictionaryObject({N('/XObject'): forms})
    content = DecodedStreamObject()
    content.set_data(PLACED)
    page[N('/Contents')] = writer._add_object(content.flate_encode())
    with (root / 'placed.pdf').open('wb') as file:
        writer.write(file)

    png = io.BytesIO()
    image = Image.new('RGB', (2, 2), (12, 70, 220))
    image.putalpha(Image.frombytes('L', image.size, ALPHA))
    image.save(png, 'PNG')
    text = DRAWING.format(png=base64.b64encode(png.getvalue()).decode('ascii'))
    (root / 'drawing.svg').write_text(text, encoding='utf-8')
    (root / 'simple.svg').write_text(SIMPLE, encoding='utf-8')
    (root / 'empty.svg').write_text('<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24"/>',
                                    encoding='utf-8')


def check_truetype(data):
    """The subset's format 6 cmap must hold the glyph ids it declares."""
    def table(tag):
        count = struct.unpack_from('>H', data, 4)[0]
        for index in range(count):
            name, _, start, size = struct.unpack_from('>4sIII', data, 12 + 16 * index)
            if tag == name:
                assert start + size <= len(data)
                return data[start:start + size]
        raise AssertionError(('missing font table', tag))

    glyphs = struct.unpack_from('>H', table(b'maxp'), 4)[0]
    cmap = table(b'cmap')
    offset = struct.unpack_from('>I', cmap, 8)[0]
    form, length, _, first, count = struct.unpack_from('>5H', cmap, offset)
    assert (form, first, count) == (6, 0, glyphs)
    assert length == 10 + 2 * count and offset + length == len(cmap), 'invalid glyph map length'
    assert struct.unpack_from(f'>{count}H', cmap, offset + 10) == tuple(range(count)), 'invalid glyph map'


def inspect(path, compressed, simple=False, thumbs=False, version='1.7'):
    """Follow the active page resources, including the latest version of the placed page."""
    reader = PdfReader(path)
    label = path.stem
    assert reader.pdf_header == '%PDF-' + version, (label, reader.pdf_header)
    streams = {}
    kinds = set()

    def check(key, kind, obj, packed):
        if packed:
            assert obj.get('/Filter') in ('/FlateDecode', ['/FlateDecode']), (label, key, kind, obj.get('/Filter'))
        else:
            assert '/Filter' not in obj, (label, key, kind, obj.get('/Filter'))
        data = obj.get_data()
        assert data, (label, key, 'empty', kind)
        kinds.add(kind)
        if kind != 'thumbnail':
            streams[key] = data
        return data

    def resources(key, parent):
        if '/Resources' not in parent:
            return
        res = parent['/Resources']
        for group in ('/XObject', '/Pattern', '/Font'):
            if group not in res:
                continue
            for name, ref in res[group].items():
                where, obj = key + group + name, ref.get_object()
                if group == '/Font':
                    if '/DescendantFonts' in obj:
                        obj = obj['/DescendantFonts'][0].get_object()
                    desc = obj['/FontDescriptor']
                    font, = [desc[k] for k in ('/FontFile', '/FontFile2', '/FontFile3') if k in desc]
                    data = check(where, 'font', font, True)
                    if data.startswith(b'\x00\x01\x00\x00'):
                        assert '/FontFile2' in desc and '/Subtype' not in font
                        assert font['/Length1'] == len(data)
                        check_truetype(data)
                elif obj.get('/Subtype') == '/Image':
                    assert (obj['/Width'], obj['/Height'], obj['/BitsPerComponent']) == (2, 2, 8)
                    assert len(check(where, 'image', obj, True)) == 12
                    assert check(where + '/SMask', 'alpha', obj['/SMask'], True) == ALPHA
                elif name in NESTED:
                    assert obj['/Subtype'] == '/Form'
                    assert check(where, name, obj, name == '/Packed') == NESTED[name]
                else:
                    if group == '/Pattern':
                        assert obj['/PatternType'] == 1
                        kind = 'tile'
                    else:
                        assert obj['/Subtype'] == '/Form'
                        kind = 'placed' if obj.get_data() == PLACED else 'form'
                    check(where, kind, obj, compressed)
                    resources(where, obj)

    assert len(reader.pages) == (1 if simple else 2), label
    if not simple:
        assert 'Proof42' in ''.join(reader.pages[0].extract_text().split()), label
    pictures = []
    for i, page in enumerate(reader.pages):
        key = f'page{i + 1}'
        if path.suffix == '.ai':
            assert '/Illustrator' in page['/PieceInfo'], label
        assert ('/Thumb' in page) == thumbs, (label, key)
        if thumbs:
            pictures.append(check(key + '/Thumb', 'thumbnail', page['/Thumb'], True))
        content = page['/Contents']
        for j, part in enumerate(content if isinstance(content, list) else [content]):
            check(f'{key}/Contents/{j}', 'page', part.get_object(), compressed)
        resources(key, page)
    required = {'page', 'form'}
    if not simple:
        required.update({'tile', 'font', 'image', 'alpha', 'placed', *NESTED})
    assert required <= kinds, (label, 'missing', required - kinds)
    return streams, pictures


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    env.pop('CAPY_DEBUG_PDF', None)
    fixtures(root)
    sources = {p: p.read_bytes() for p in root.iterdir()}

    def run(label, *command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=90)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert result.returncode == 0, (label, result.returncode, log[-500:])

    def export(label, enabled, *switches, thumbs=False, suffix='.pdf', version='1.7', empty=False):
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        if enabled is not None:
            group.set('org.inkscape.output.pdf.capypdf.compressContent', str(enabled).lower())
        if thumbs:
            group.set('org.inkscape.output.pdf.capypdf.embedThumbnails', 'true')
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = root / (label + suffix)
        source = root / ('simple.svg' if switches else 'drawing.svg')
        if empty:
            source = root / 'empty.svg'
        run(label, args.inkscape.resolve(), source, f'--export-pdf-version={version}', *switches,
            f'--export-filename={target}')
        assert all(path.read_bytes() == original for path, original in sources.items()), (label, 'source changed')
        return target

    def render(target):
        label = target.stem + '-drawn'
        run(label, args.pdftocairo.resolve(), '-png', '-r', '96', target, root / label)
        pages = []
        for path in sorted(root.glob(label + '-*.png')):
            with Image.open(path) as image:
                assert image.size == (192, 96), (label, image.size)
                pages.append(image.convert('RGB'))
        art, blank = pages
        assert blank.getextrema() == ((255, 255),) * 3, (label, 'ink on blank page')
        # Sample the inside of each of the two Forms on the placed page.
        yellow, green = art.getpixel((157, 26)), art.getpixel((175, 26))
        assert yellow[0] > yellow[2] and green[1] > green[0], (label, yellow, green)
        return [page.tobytes() for page in pages]

    default = export('default', None)
    before, _ = inspect(default, True)
    appearance = render(default)
    for label, enabled in (('on', True), ('off', False)):
        target = export(label, enabled, thumbs=True)
        streams, thumbs = inspect(target, enabled, thumbs=True)
        assert streams.keys() == before.keys(), (label, streams.keys() ^ before.keys())
        for key in before:
            assert streams[key] == before[key], (label, key, 'decoded bytes changed')
        if enabled:
            thumbnails = thumbs
        else:
            assert thumbs == thumbnails, 'thumbnails changed'
        assert render(target) == appearance, (label, 'page appearance changed')
        print('PASS', label, 'drawing commands, placed page, pictures, font, thumbnails and both pages', flush=True)

    for enabled in (True, False):
        label = 'v20-on' if enabled else 'v20-off'
        target = export(label, enabled, version='2.0')
        streams, _ = inspect(target, enabled, version='2.0')
        if enabled:
            packed = streams
        else:
            assert streams == packed, 'decoded PDF 2.0 content changed'
        assert render(target) == appearance, (label, 'page appearance changed')
    print('PASS PDF 2.0 drawing commands and rendered pages', flush=True)

    empty = export('empty', False, version='2.0', empty=True)
    page, = PdfReader(empty).pages
    assert '/Filter' not in page['/Contents']
    page['/Contents'].get_data()
    run('empty-drawn', args.pdftocairo.resolve(), '-png', '-singlefile', '-r', '96', empty, root / 'empty-drawn')
    with Image.open(root / 'empty-drawn.png') as image:
        assert image.size == (24, 24)
        assert image.convert('RGB').getextrema() == ((255, 255),) * 3
    print('PASS blank PDF 2.0 page without compression', flush=True)

    native = export('native', False, '--export-extension=org.inkscape.output.ai.native', suffix='.ai')
    inspect(native, True, simple=True)
    latex = export('latex', False, '--export-latex')
    assert latex.with_suffix('.pdf_tex').is_file()
    inspect(latex, True, simple=True)
    print('PASS native AI and LaTeX keep compressed commands', flush=True)


if __name__ == '__main__':
    main()

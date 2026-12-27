# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the small pictures of its pages that a PDF can carry (/Thumb).

They are compared with the pages as pdftocairo draws them at the same size, and the rest of the file
with what it was before they were added. A PDF has none unless asked, and a native .ai or the PDF under
LaTeX text never has. When they can't be added, an older file of the same name must survive.
"""
import argparse
import io
import math
import os
from pathlib import Path
import runpy
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops, ImageStat
from pypdf import PdfReader, PdfWriter
from pypdf.generic import DecodedStreamObject, IndirectObject, NameObject


LONGEST = 128  # Pixels on the longer side of a thumbnail.
# A wide artboard and a tall one, with a different bleed on each side. Black is only used for what is
# hidden. The purple shape goes on past the bleed, where only marks may show.
DRAWING = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="192" height="96" viewBox="0 0 192 96">
 <defs>
  <view id="front" viewBox="0 0 192 96" inkscape:bleed="4 8 12 16"/>
  <view id="back" viewBox="240 0 64 120" inkscape:bleed="8 4 4 8"/>
 </defs>
 <g inkscape:groupmode="layer" inkscape:label="Art">
  <rect fill="#d63621" x="-16" y="16" width="40" height="48"/>
  <a xlink:href="#target"><rect fill="#008800" x="110" y="20" width="24" height="24"/></a>
  <rect fill="#7733aa" x="100" y="88" width="40" height="60"/>
  <rect fill="#2255cc" x="160" y="8" width="24" height="28" style="opacity:0.5"/>
  <image xlink:href="placed.pdf" x="150" y="50" width="32" height="32" preserveAspectRatio="none"/>
  <rect id="target" fill="#2255cc" x="248" y="24" width="48" height="48"/>
 </g>
 <g inkscape:groupmode="layer" inkscape:label="Hidden" style="display:none">
  <rect fill="#000000" x="40" y="8" width="56" height="72"/>
  <rect fill="#000000" x="248" y="84" width="48" height="28"/>
 </g>
</svg>'''
WHITE = (255, 255, 255)
# Where each artboard starts and the colours at some places of the drawing, well inside their shapes.
PIXELS = [
    (0, {(-8, 40): (214, 54, 33), (12, 40): (214, 54, 33), (122, 32): (0, 136, 0), (120, 98): (119, 51, 170),
         (120, 121): WHITE, (172, 22): (144, 170, 230), (166, 66): (255, 204, 0), (68, 44): WHITE}),
    (240, {(272, 48): (34, 85, 204), (272, 98): WHITE})]
# More than a hundred times as wide as it is high, and as wide as a PDF 1.7 page can be.
BANNER = '''<svg xmlns="http://www.w3.org/2000/svg" width="19200" height="96" viewBox="0 0 19200 96">
 <rect fill="#d63621" width="19200" height="96"/>
</svg>'''
# Plain enough for a native Illustrator file.
NATIVE = '''<svg xmlns="http://www.w3.org/2000/svg" width="96" height="64" viewBox="0 0 96 64">
 <rect fill="#d63621" x="8" y="8" width="32" height="32"/>
</svg>'''
# The middle page has two links. Only the red one still has a destination when exported alone.
LINKED = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 width="96" height="96" viewBox="0 0 96 96">
 <defs>
  <view id="first" viewBox="0 0 96 96"/>
  <view id="middle" viewBox="144 0 192 96"/>
  <view id="last" viewBox="384 0 64 128"/>
 </defs>
 <rect width="96" height="96"/>
 <a id="local-link" xlink:href="#here"><rect x="160" y="16" width="32" height="32" fill="#d63621"/></a>
 <a id="omitted-link" xlink:href="#away"><rect x="208" y="16" width="32" height="32" fill="#008800"/></a>
 <rect id="here" x="272" y="24" width="40" height="56" fill="#2255cc"/>
 <rect id="away" x="400" y="16" width="32" height="32"/>
</svg>'''
# The first board supplies two shapes used by the others. The blue controls
# below them draw directly in their pattern and marker, without clones.
RANGE_ART = '''   <rect x="32" width="64" height="32" fill="url(#paint)"/>
   <path d="M112 16H144" stroke="black" stroke-width="4" fill="none" marker-end="url(#tip)"/>
   <rect x="32" y="64" width="64" height="32" fill="url(#plain)"/>
   <path d="M112 80H144" stroke="black" stroke-width="4" fill="none" marker-end="url(#end)"/>'''
RANGE = f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="192" height="96" viewBox="-16 -8 192 96">
 <defs>
  <view id="omit" viewBox="-16 -8 192 96"/>
  <view id="front" viewBox="224 -16 192 96"/>
  <view id="back" viewBox="464 24 96 192"/>
  <pattern id="base" patternUnits="userSpaceOnUse" width="32" height="32"><use xlink:href="#tile"/></pattern>
  <pattern id="paint" xlink:href="#base"/>
  <pattern id="plain" patternUnits="userSpaceOnUse" width="32" height="32">
   <rect x="4" y="4" width="24" height="24" fill="#2255cc"/>
  </pattern>
  <marker id="tip" markerUnits="userSpaceOnUse" refY="16" markerWidth="32" markerHeight="32"
          viewBox="0 0 32 32" orient="0"><use xlink:href="#stamp"/></marker>
  <marker id="end" markerUnits="userSpaceOnUse" refY="16" markerWidth="32" markerHeight="32"
          viewBox="0 0 32 32" orient="0"><rect x="4" y="4" width="24" height="24" fill="#2255cc"/></marker>
 </defs>
 <g inkscape:groupmode="layer" inkscape:label="Sources">
  <rect id="tile" x="4" y="4" width="24" height="24" fill="#d63621"/>
  <rect id="stamp" x="4" y="4" width="24" height="24" fill="#008800"/>
 </g>
 <g inkscape:groupmode="layer" inkscape:label="Printed">
  <g transform="translate(224 -16)">
   <rect x="-16" y="8" width="16" height="32" fill="#e6b800"/>
{RANGE_ART}
  </g>
  <g transform="translate(560 24) rotate(90)">
   <rect x="64" y="96" width="32" height="16" fill="#e6b800"/>
{RANGE_ART}
  </g>
 </g>
</svg>'''


def write_placed(path):
    """A PDF of one yellow page."""
    writer = PdfWriter()
    page = writer.add_blank_page(width=24, height=24)
    content = DecodedStreamObject()
    content.set_data(b'1 0.8 0 rg 0 0 24 24 re f')
    page[NameObject('/Contents')] = writer._add_object(content)
    with open(path, 'wb') as file:
        writer.write(file)


def near(found, expected, slack=4):
    return all(abs(a - b) <= slack for a, b in zip(found, expected))


def raw(value):
    """A PDF value to compare, with references as the numbers of their objects."""
    if isinstance(value, IndirectObject):
        return 'object', value.idnum, value.generation
    if isinstance(value, dict):
        return {str(key): raw(dict.__getitem__(value, key)) for key in value}
    if isinstance(value, list):
        return [raw(item) for item in list.__iter__(value)]
    return round(float(value), 4) if isinstance(value, (int, float)) else str(value)


def places(reader):
    """Where the file has each object, by number and generation."""
    found = {(number, generation): at for generation, table in reader.xref.items() for number, at in table.items()}
    found.update({(number, 0): tuple(at) for number, at in reader.xref_objStm.items()})
    return found


def number(reference):
    return reference.idnum, reference.generation


def picture(label, page):
    """The thumbnail of a page, which must be one that every reader can show."""
    thumb = page['/Thumb']
    assert thumb['/Subtype'] == '/Image' and thumb['/ColorSpace'] == '/DeviceRGB', (label, thumb)
    assert thumb['/BitsPerComponent'] == 8 and '/SMask' not in thumb and '/Mask' not in thumb, (label, thumb)
    size = int(thumb['/Width']), int(thumb['/Height'])
    width, height = float(page.mediabox.width), float(page.mediabox.height)
    scale = LONGEST / max(width, height)
    assert size == tuple(max(1, math.floor(x * scale + .5)) for x in (width, height)), (label, size, width, height)
    data = thumb.get_data()
    assert len(data) == size[0] * size[1] * 3, (label, size, len(data))
    return Image.frombytes('RGB', size, data)


def check_pixels(label, page, thumb, start, pixels):
    """Look up places of the drawing in a thumbnail, by where the trim is on the sheet."""
    scale = LONGEST / max(float(page.mediabox.width), float(page.mediabox.height))
    left = float(page.trimbox.left) - float(page.mediabox.left)
    top = float(page.mediabox.top) - float(page.trimbox.top)
    for (x, y), colour in pixels.items():
        at = int((left + .75 * (x - start)) * scale), int((top + .75 * y) * scale)
        assert near(thumb.getpixel(at), colour), (label, (x, y), at, thumb.getpixel(at), colour)
    # The trim mark over the left edge of the trim. It starts at the edge of the sheet and is 18 pt long.
    x, end = left * scale, 18 * scale
    dark, _ = thumb.convert('L').crop((int(x) - 2, 2, int(x) + 3, int(end) - 1)).getextrema()
    assert dark < 200, (label, 'no trim mark', dark)


def check_update(label, data):
    """The thumbnails must be all that the last update adds. Returns the PDF as it was before it."""
    last = data.rindex(b'%%EOF')
    before = data[:data.rindex(b'%%EOF', 0, last) + 5] + b'\n'
    update = data[len(before) - 1:]
    old, new = PdfReader(io.BytesIO(before)), PdfReader(io.BytesIO(data))
    assert not any('/Thumb' in page for page in old.pages), (label, 'thumbnails before the last update')
    pages = [number(page.indirect_reference) for page in old.pages]
    assert pages == [number(page.indirect_reference) for page in new.pages], (label, 'page numbers')
    for i, (a, b) in enumerate(zip(old.pages, new.pages)):
        entries = raw(b)
        assert entries.pop('/Thumb')[0] == 'object' and entries == raw(a), (label, i, raw(a), entries)

    # Only pages have a newer version. All other objects are still found where they were.
    was, now = places(old), places(new)
    assert {key for key in was if now.get(key) != was[key]} == set(pages), (label, 'other objects changed')
    thumbs = {number(page.raw_get('/Thumb')) for page in new.pages}
    added = set(now) - set(was)
    # Cross-references that are a stream are an object too.
    assert len(thumbs) == len(pages) and thumbs <= added and len(added - thumbs) <= 1, (label, thumbs, added)

    # The reader fills in what a trailer lacks from older ones, so look for the names in this one.
    assert b'/Prev ' in update and '/Root' in old.trailer, (label, 'trailer')
    for key in ('/Root', '/Info', '/ID'):
        if key in old.trailer:
            assert key.encode() + b' ' in update, (label, key, 'not in the update')
            assert raw(new.trailer.raw_get(key)) == raw(old.trailer.raw_get(key)), (label, key)
    return before


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=('page', 'linked-page', 'range'),
                        help='check one artboard, a linked page with a colour bar or two sheets using omitted artwork')
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    env.pop('PROOF_TEST_PDF_FAILURE', None)
    if args.only == 'linked-page':
        drawings = (('linked', LINKED),)
    elif args.only == 'range':
        drawings = (('range', RANGE),)
    else:
        write_placed(root / 'placed.pdf')
        drawings = (('pages', DRAWING), ('banner', BANNER), ('native', NATIVE))
    for name, text in drawings:
        (root / (name + '.svg')).write_text(text, encoding='utf-8')
    sources = {path: (path.read_bytes(), path.stat().st_mtime_ns) for path in root.iterdir()}

    def run(label, *command, inject=None, fails=False):
        """`inject` names a fault for the step that adds thumbnails, which only matters if it is reached."""
        extra = {'PROOF_TEST_PDF_FAILURE': inject + ':(document)'} if inject else {}
        result = subprocess.run(command, cwd=root, env=dict(env, **extra), capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=80)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert bool(result.returncode) == fails, (label, result.returncode, log[-500:])
        return log

    def export(label, name, saved, *options, version='1.7', suffix='.pdf', target=None, **expected):
        """Export with the saved PDF settings of a profile of its own. Returns the file and the log."""
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        for key, value in saved.items():
            group.set('org.inkscape.output.pdf.capypdf.' + key, str(value).lower())
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = target or root / (label + suffix)
        log = run(label, args.inkscape.resolve(), root / (name + '.svg'), f'--export-pdf-version={version}',
                  *options, f'--export-filename={target}', **expected)
        for path, original in sources.items():
            assert (path.read_bytes(), path.stat().st_mtime_ns) == original, (label, path.name, 'changed')
        return target, log

    def draw(label, document, *options):
        """The pages of a PDF as pdftocairo shows them."""
        run(label, args.pdftocairo.resolve(), '-png', *options, document, root / label)
        images = []
        for path in sorted(root.glob(label + '-*.png')):
            with Image.open(path) as image:
                images.append(image.convert('RGB'))
        return images

    def compare_render(label, target, thumb, page_number):
        only = str(page_number)
        drawn, = draw(label + '-same', target, '-f', only, '-l', only,
                      '-scale-to-x', str(thumb.width), '-scale-to-y', str(thumb.height))
        # The tool can round a sheet up by a pixel.
        assert all(0 <= a - b <= 1 for a, b in zip(drawn.size, thumb.size)), (label, drawn.size, thumb.size)
        drawn = drawn.crop((0, 0, *thumb.size))
        off = ImageStat.Stat(ImageChops.difference(drawn, thumb)).mean
        assert max(off) < 3, (label, 'not like the page', off)
        return drawn

    if args.only == 'range':
        saved = dict(usePageBleed=False, bleedTop=3, bleedRight=6, bleedBottom=9, bleedLeft=12,
                     trimMarks=True, registrationMarks=True, colourBars=True, pageInformation=True,
                     embedThumbnails=True, preserveLayers=True)
        export('range', 'range', saved, '--export-page=2-3')
        sheets = [(2, (0, 0, 198, 159), (30, 45, 174, 117), (18, 36, 180, 120), (-8, 24)),
                  (3, (0, 0, 136, 231), (32, 45, 104, 189), (20, 36, 110, 192), (80, 104))]
        for index, media, trim, bleed, gold in sheets:
            label = f'range_p{index}'
            target = root / (label + '.pdf')
            check_update(label, target.read_bytes())
            reader = PdfReader(target)
            page, = reader.pages
            for box, expected in ((page.mediabox, media), (page.trimbox, trim), (page.bleedbox, bleed)):
                assert near(box, expected, .001), (label, box, expected)
            layers = [g.get_object()['/Name'] for g in reader.trailer['/Root']['/OCProperties']['/OCGs']]
            assert layers == ['Printed'], (label, layers)
            thumb = picture(label, page)
            pixels = {gold: (230, 184, 0), (48, 16): (214, 54, 33), (80, 16): (214, 54, 33),
                      (160, 16): (0, 136, 0), (48, 80): (34, 85, 204), (160, 80): (34, 85, 204)}
            for image in (thumb, compare_render(label, target, thumb, 1)):
                sx, sy = image.width / media[2], image.height / media[3]
                header = image.convert('L').crop((0, 0, image.width, int(18 * sy)))
                assert header.getextrema()[0] < 200, (label, 'missing page information')
                for (x, y), colour in pixels.items():
                    if index == 3:
                        x, y = 96 - y, x
                    at = int((trim[0] + .75 * x) * sx), int((media[3] - trim[3] + .75 * y) * sy)
                    assert near(image.getpixel(at), colour), (label, at, image.getpixel(at), colour)
        print('PASS both sheets and thumbnails keep pattern and marker clones from an omitted artboard', flush=True)
        return

    if args.only == 'linked-page':
        label = 'linked-page'
        target, log = export(label, 'linked', {'embedThumbnails': True, 'trimMarks': True, 'trimMarkWeight': 1,
                                               'colourBars': True, 'preserveHyperlinks': True}, '--export-page=2')
        assert log.count(b'Missing hyperlink destination omitted from the PDF.') == 1, log[-500:]
        assert b'omitted-link' in log and b'local-link' not in log, log[-500:]
        check_update(label, target.read_bytes())
        reader = PdfReader(target)
        page, = reader.pages
        # A 144 x 72 pt trim with 24 pt of marks and gap on each side and an extra 18 pt below.
        assert near(page.mediabox, (0, 0, 192, 138), .001), page.mediabox
        assert near(page.trimbox, (24, 42, 168, 114), .001), page.trimbox
        link, = [a.get_object() for a in page.get('/Annots', [])]
        assert link['/Subtype'] == '/Link' and '/A' not in link and not int(link.get('/F', 0)) & 39, link
        assert near(link['/Rect'], (36, 78, 60, 102), .001), link
        dest = link['/Dest']
        assert dest[0] == reader.pages[0].indirect_reference and dest[1] == '/XYZ', dest
        assert abs(float(dest[3]) - 96) < .001, dest

        bar = runpy.run_path(str(Path(__file__).with_name('pdf-colour-bars-smoke.py')))
        filled, stroked = bar['page_content'](page, reader)
        assert stroked and len(filled) == len(bar['INKS']) == 8, (stroked, filled)
        thumb = picture(label, page)
        check_pixels(label, page, thumb, 144, {(176, 32): (214, 54, 33), (224, 32): (0, 136, 0),
                                               (292, 52): (34, 85, 204)})
        for i, (ink, box) in enumerate(filled):
            x = 40 + 14 * i
            assert ink == bar['INKS'][i] and near(box, (x, 2, x + 14, 16), .001), (i, ink, box)
            # All eight patches must also show in the thumbnail's bottom strip.
            pixel = thumb.getpixel((int((x + 7) * thumb.width / 192), int(129 * thumb.height / 138)))
            assert min(pixel) < 220, (i, pixel)
        compare_render(label, target, thumb, 1)
        print('PASS the middle page keeps its local link, marks and colour bar in the final sheet and thumbnail',
              flush=True)
        return

    selected, _ = export('selected', 'pages', {'embedThumbnails': True, 'trimMarks': True}, '--export-page=2')
    back, = PdfReader(selected).pages
    preview = picture('selected', back)
    assert preview.width < preview.height, preview.size
    check_pixels('selected', back, preview, *PIXELS[1])
    print('PASS the selected second artboard has its own thumbnail', flush=True)
    if args.only == 'page':
        return

    for version, unset in (('1.7', {}), ('2.0', {'embedThumbnails': False})):
        # Without the option nothing is even tried, so the failure asked for must not come.
        plain, _ = export('off-' + version, 'pages', {'trimMarks': True, **unset}, version=version,
                          inject='thumbnails')
        target, _ = export('on-' + version, 'pages', {'trimMarks': True, 'embedThumbnails': True}, version=version)
        without, data = plain.read_bytes(), target.read_bytes()
        assert without.startswith(b'%PDF-' + version.encode()) and data[:8] == without[:8], (version, data[:8])
        assert not any('/Thumb' in page for page in PdfReader(plain).pages), (version, 'thumbnails without being asked')
        assert data.count(b'%%EOF') == without.count(b'%%EOF') + 1, (version, 'updates')
        print('PASS', version, 'has no thumbnails unless asked', flush=True)

        check_update(version, data)
        reader = PdfReader(target)
        assert len(reader.pages) == 2, (version, len(reader.pages))
        links = [note.get_object() for note in reader.pages[0].get('/Annots', [])]
        assert len(links) == 1 and links[0]['/Subtype'] == '/Link', (version, links)
        assert links[0]['/Dest'][0] == reader.pages[1].indirect_reference, (version, links)
        print('PASS', version, 'keeps every object, page entry, link and trailer entry', flush=True)

        for i, (page, (start, pixels)) in enumerate(zip(reader.pages, PIXELS)):
            label = f'{version}-page{i + 1}'
            thumb = picture(label, page)
            thumb.save(root / (label + '-thumb.png'))
            check_pixels(label, page, thumb, start, pixels)
            compare_render(label, target, thumb, i + 1)
        print('PASS', version, 'thumbnails show the art, placed page, bleed and marks, and nothing hidden', flush=True)

        pages = [draw(f'{name}-{version}-96', document, '-r', '96') for name, document in
                 (('off', plain), ('on', target))]
        assert len(pages[0]) == len(pages[1]) == 2, (version, pages)
        for i, (a, b) in enumerate(zip(*pages)):
            assert a.size == b.size and not ImageChops.difference(a, b).getbbox(), (version, i, 'pages differ')
        print('PASS', version, 'pages are drawn the same with and without thumbnails', flush=True)

    target, _ = export('banner', 'banner', {'embedThumbnails': True})
    page, = PdfReader(target).pages
    thumb = picture('banner', page)
    assert thumb.size == (LONGEST, 1), thumb.size
    assert all(near(thumb.getpixel((x, 0)), (214, 54, 33)) for x in range(LONGEST)), 'banner colour'
    print('PASS thumbnail of a very long page stays small', flush=True)

    target, _ = export('native', 'native', {'embedThumbnails': True},
                       '--export-extension=org.inkscape.output.ai.native', suffix='.ai', inject='thumbnails')
    page, = PdfReader(target).pages
    assert '/Illustrator' in page['/PieceInfo'] and '/Thumb' not in page, 'native file changed'
    print('PASS native .ai is left as it is', flush=True)

    folder = root / 'overlay'
    folder.mkdir()
    target, _ = export('latex', 'native', {'embedThumbnails': True}, '--export-latex',
                       target=folder / 'overlay.pdf', inject='thumbnails')
    names = sorted(path.name for path in folder.iterdir())
    assert names == ['overlay.pdf', 'overlay.pdf_tex'], names
    assert not any('/Thumb' in page for page in PdfReader(target).pages), 'thumbnails under LaTeX text'
    print('PASS the PDF under LaTeX text has no thumbnails', flush=True)

    # Alone in its folder, so that anything left beside it shows.
    folder = root / 'published'
    folder.mkdir()
    poster = folder / 'poster.pdf'

    def files():
        return {path.name: (path.read_bytes(), path.stat().st_mtime_ns) for path in folder.iterdir()}

    def refused(label, message, **how):
        before = files()
        _, log = export(label, 'pages', {'embedThumbnails': True}, target=poster, fails=True, **how)
        assert files() == before, (label, sorted(before), sorted(files()))
        for text in (message, b'The PDF was not saved. Any existing file was left unchanged.'):
            assert text in log, (label, text, log[-500:])

    injected = b'Page thumbnails could not be embedded (injected thumbnail failure).'
    refused('new-failed', injected, inject='thumbnails')
    assert not files(), 'a PDF was kept without its thumbnails'
    poster.write_bytes(b'An older file, not even a PDF.\n')
    refused('old-failed', injected, inject='thumbnails')
    print('PASS a failure is reported, keeps the old file and leaves nothing beside it', flush=True)
    refused('too-large', b'together they need more than the limit of', inject='thumbnail-limit')
    print('PASS too large a total is refused and keeps the old file', flush=True)
    if os.name == 'nt':
        # Windows can't replace a file that is open like this, as it may be in a PDF reader.
        with open(poster, 'rb'):
            refused('old-open', b'The new PDF could not be put in place.')
        print('PASS an old file that is open is kept', flush=True)

    export('replaced', 'pages', {'embedThumbnails': True}, target=poster)
    assert list(files()) == ['poster.pdf'], sorted(files())
    pages = PdfReader(poster).pages
    assert len(pages) == 2 and all('/Thumb' in page for page in pages), 'the old file was not replaced'
    print('PASS a finished PDF replaces the old file and leaves nothing beside it', flush=True)


if __name__ == '__main__':
    main()

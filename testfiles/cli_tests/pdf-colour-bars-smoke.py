# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure the CMYK colour bar of a PDF, as page content and as ink on each plate.

Each page is compared with the same page without the bar, so its art, marks, boxes and links must stay
as they are. The drawings are made here and have a wide artboard and one much smaller than the bar.
"""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops
from pypdf import PdfReader
from pypdf.generic import ContentStream


PT = 4  # Pixels in a point at 288 ppi.
PATCH, STRIP = 14, 18  # In points, the side of a patch and the height of the strip around the bar.
PROCESS = ('Cyan', 'Magenta', 'Yellow', 'Black')
INKS = [tuple(amount if i == ink else 0 for i in range(4)) for ink in range(4) for amount in (1, .5)]
LEFT_OUT = b"Printer's marks were left out. Choose an artboard to include them."

# The cyan goes on past both bleeds, where only the bar may show. The edges of the art are in the middle
# of pixels, so they can't be rounded to another one where the sheet is larger.
DRAWING = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 xmlns:proof="urn:x-proof:document:1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="192" height="96" viewBox="0 0 192 96" proof:color-mode="CMYK">
 <defs>
  <view id="wide" viewBox="0 0 192 96" inkscape:bleed="4 8 12 16"/>
  <view id="tiny" viewBox="240 8 24 16" inkscape:bleed="8 4 4 12"/>
  <linearGradient id="red" inkscape:swatch="solid" proof:ink="SpotRed" proof:ink-alternate="device-cmyk(0 1 1 0)">
   <stop offset="0" style="stop-color:device-cmyk(0 1 1 0);stop-opacity:1"/>
  </linearGradient>
 </defs>
 <rect style="fill:device-cmyk(0.4 0 0 0)" x="-60.5" y="-60.5" width="400" height="240"/>
 <a xlink:href="#target"><rect style="fill:url(#red)" x="60.5" y="24.5" width="72" height="48"/></a>
 <rect id="target" style="fill:device-cmyk(0 0 1 0)" x="244.5" y="12.5" width="8" height="8"/>
</svg>'''
RGB = '''<svg xmlns="http://www.w3.org/2000/svg" width="192" height="96" viewBox="0 0 192 96">
 <rect fill="#d63621" x="20.5" y="16.5" width="80" height="48"/>
</svg>'''

# Worked out by hand in points from the bottom left of each sheet. The base is where the whole page is that
# has no bar, and the middle is that of the trim.
ALONE = [{'media': (0, 0, 162, 105), 'bleed': (0, 18, 162, 102), 'trim': (12, 27, 156, 99),
          'base': (0, 18, 162, 102), 'middle': 84},
         {'media': (0, 0, 116, 42), 'bleed': (40, 21, 70, 42), 'trim': (49, 24, 67, 36),
          'base': (40, 21, 70, 42), 'middle': 58}]
# With trim and registration marks, which need two strips on each side of the tiny page.
MARKED = [{'media': (0, 0, 198, 141), 'bleed': (18, 36, 180, 120), 'trim': (30, 45, 174, 117),
           'base': (0, 18, 198, 141), 'middle': 102},
          {'media': (0, 0, 116, 114), 'bleed': (40, 57, 70, 78), 'trim': (49, 60, 67, 72),
           'base': (4, 18, 109, 114), 'middle': 58}]
IN_RGB = [{'media': (0, 0, 156, 102), 'bleed': (6, 24, 150, 96), 'trim': (6, 24, 150, 96),
           'base': (6, 24, 150, 96), 'middle': 78}]


def near(found, expected, slack=.001):
    return len(found) == len(expected) and all(abs(a - b) <= slack for a, b in zip(found, expected))


def bar_box(sheet):
    half = len(INKS) * PATCH / 2
    return sheet['middle'] - half, 2, sheet['middle'] + half, 2 + PATCH


def pixels(box, height, out=0):
    """A box in points from the bottom left as pixels from the top left, larger by `out` pixels."""
    x1, y1, x2, y2 = (round(x * PT) for x in box)
    return x1 - out, height - y2 - out, x2 + out, height - y1 + out


def page_content(page, reader):
    """The rectangles the page itself fills in DeviceCMYK, and whether it strokes anything."""
    filled, colour, box, stroked = [], None, None, False
    for operands, operator in ContentStream(page['/Contents'].get_object(), reader).operations:
        if operator == b'k':
            colour = tuple(map(float, operands))
        elif operator == b'Q':
            colour = None
        elif operator == b're':
            x, y, width, height = map(float, operands)
            box = x, y, x + width, y + height
        elif operator in (b'f', b'f*') and colour:
            filled.append((colour, box))
        stroked |= operator in (b'S', b's')
    return filled, stroked


def inks(page):
    """The names of the Separations the page itself draws in."""
    resources = page['/Resources']
    spaces = resources['/ColorSpace'] if '/ColorSpace' in resources else {}
    spaces = [space.get_object() for space in spaces.values()]
    return {str(space[1]) for space in spaces if isinstance(space, list) and space[0] == '/Separation'}


def links(reader):
    """Each link and where it goes, measured from the trim of its page and of the page it leads to."""
    found = []
    pages = [page.indirect_reference for page in reader.pages]
    for i, page in enumerate(reader.pages):
        for link in (x.get_object() for x in page.get('/Annots', [])):
            left, bottom = float(page.trimbox.left), float(page.trimbox.bottom)
            x1, y1, x2, y2 = map(float, link['/Rect'])
            to = pages.index(link['/Dest'][0])
            top = float(link['/Dest'][3]) - float(reader.pages[to].trimbox.bottom)
            found.append((i, x1 - left, y1 - bottom, x2 - left, y2 - bottom, to, top))
    return found


def check_pages(label, document, plain, sheets, marked):
    reader, without = PdfReader(document), PdfReader(plain)
    assert len(reader.pages) == len(without.pages) == len(sheets), (label, len(reader.pages))
    for i, (page, before, sheet) in enumerate(zip(reader.pages, without.pages, sheets)):
        for key, box in (('media', page.mediabox), ('bleed', page.bleedbox), ('trim', page.trimbox)):
            assert near(tuple(map(float, box)), sheet[key]), (label, i, key, box, sheet[key])
        assert not page_content(before, without)[0], (label, i, 'a bar without being asked')
        filled, stroked = page_content(page, reader)
        x, y = bar_box(sheet)[:2]
        assert len(filled) == len(INKS), (label, i, filled)
        for n, (colour, box) in enumerate(filled):
            expected = x + n * PATCH, y, x + (n + 1) * PATCH, y + PATCH
            assert colour == INKS[n] and near(box, expected), (label, i, n, colour, box, expected)
        assert stroked == marked and ('/All' in inks(page)) == marked, (label, i, stroked, inks(page))
    found, expected = links(reader), links(without)
    assert len(found) == len(expected) and all(map(near, found, expected)), (label, 'links', found, expected)
    return len(found)


def check_plates(label, plates, before, sheet):
    width, height = (x * PT for x in sheet['media'][2:])
    assert set(PROCESS) <= set(plates) == set(before), (label, sorted(plates), sorted(before))
    bar, base = bar_box(sheet), pixels(sheet['base'], height)
    for name, plate in plates.items():
        assert plate.size == (width, height), (label, name, plate.size)
        for n, colour in enumerate(INKS):
            x = bar[0] + n * PATCH
            box = pixels((x, bar[1], x + PATCH, bar[3]), height, -1)
            ink = 255 * colour[PROCESS.index(name)] if name in PROCESS else 0
            low, high = plate.crop(box).getextrema()
            assert ink - 1 <= low <= high <= ink + 1, (label, name, 'patch', n, low, high, ink)
        # With the bar and the page taken out, all of the sheet is bare.
        rest = plate.copy()
        for box in (pixels(bar, height, 1), pixels(sheet['base'], height, 1)):
            rest.paste(0, box)
        assert not rest.getbbox(), (label, name, 'ink beside the bar', rest.getbbox())
        page = plate.crop(base)
        assert page.size == before[name].size, (label, name, page.size, before[name].size)
        # The curve of a target may be rounded to another pixel here and there.
        changed = sum(ImageChops.difference(page, before[name]).histogram()[2:])
        assert changed < 20, (label, name, 'the page changed', changed)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    sources = {}
    for name, text in (('cmyk', DRAWING), ('rgb', RGB)):
        path = root / (name + '.svg')
        path.write_text(text, encoding='utf-8')
        sources[path] = path.read_bytes()

    def run(label, *command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=120)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert not result.returncode, (label, result.returncode, log[-500:])
        return log

    def export(label, name, options, *switches, suffix='.pdf'):
        """Export with these PDF options on, in a profile of its own. Returns the file and the log."""
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        ET.SubElement(prefs, 'group', {'id': 'extensions', **{
            'org.inkscape.output.pdf.capypdf.' + option: 'true' for option in options}})
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = root / (label + suffix)
        log = run(label, args.inkscape.resolve(), root / (name + '.svg'), '--export-pdf-version=1.7', *switches,
                  f'--export-filename={target}')
        assert all(path.read_bytes() == data for path, data in sources.items()), (label, 'source changed')
        return target, log

    def separate(label, document, page):
        """The plates of a page by the name of their ink, 255 being full ink and 0 bare paper."""
        label = f'{label}-page{page}'
        run(label, args.gs.resolve(), '-dSAFER', '-dBATCH', '-dNOPAUSE', '-dQUIET', '-sDEVICE=tiffsep',
            f'-r{72 * PT}', f'-dFirstPage={page}', f'-dLastPage={page}', f'-sOutputFile={label}.tif', document.name)
        plates = {}
        for path in root.glob(f'{label}(*).tif'):
            with Image.open(path) as image:
                plates[path.stem[len(label) + 1:-1]] = ImageChops.invert(image.convert('L'))
        return plates

    marks = ['trimMarks', 'registrationMarks']
    for label, name, options, sheets in (('alone', 'cmyk', [], ALONE), ('marked', 'cmyk', marks, MARKED),
                                         ('rgb', 'rgb', [], IN_RGB)):
        plain, _ = export(label + '-without', name, options)
        document, log = export(label, name, [*options, 'colourBars'])
        assert b'marks were left out' not in log, (label, log[-500:])
        count = check_pages(label, document, plain, sheets, bool(options))
        assert count == (name == 'cmyk'), (label, 'links', count)
        print('PASS', label, 'eight DeviceCMYK patches, page boxes and links', flush=True)
        for i, sheet in enumerate(sheets, 1):
            plates, before = separate(label, document, i), separate(label + '-without', plain, i)
            assert ('SpotRed' in plates) == (name == 'cmyk'), (label, i, sorted(plates))
            check_plates((label, i), plates, before, sheet)
        print('PASS', label, 'each patch on its own plate, with the page as it was', flush=True)

    # An area, a LaTeX overlay and a native file keep the size of the page and get no bar.
    for label, switches, suffix in (('area', ['--export-area=0:0:192:96'], '.pdf'), ('latex', ['--export-latex'], '.pdf'),
                                    ('native', ['--export-extension=org.inkscape.output.ai.native'], '.ai')):
        document, log = export(label, 'rgb', ['colourBars'], *switches, suffix=suffix)
        reader = PdfReader(document)
        page, = reader.pages
        assert near(tuple(map(float, page.mediabox)), (0, 0, 144, 72)), (label, page.mediabox)
        assert page_content(page, reader) == ([], False), (label, 'has a bar')
        assert log.count(LEFT_OUT) == (label == 'area'), (label, log[-500:])
        print('PASS', label, 'has no bar', flush=True)


if __name__ == '__main__':
    main()

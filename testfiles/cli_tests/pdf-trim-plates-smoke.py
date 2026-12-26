# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure trim marks and registration targets on every plate of a CMYK page with a spot ink.

Ghostscript separates the page, so the marks are measured as ink on a plate. The same drawing
saved as a native .ai with the PDF's trim marks turned on must keep its page as it is.
"""
import argparse
import math
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops
from pypdf import PdfReader
from pypdf.generic import ContentStream


# In points, with the same bleed on all sides. The page is 192 by 96 CSS pixels.
WIDTH, HEIGHT, BLEED = 144, 72, 3
OFFSET, LENGTH, WEIGHT = 6, 18, .25
SHEET = OFFSET + LENGTH  # From the trim to the edge of the sheet.
PT = 8  # Pixels in a point at 576 ppi, where a mark is two pixels wide.
SPOT = (45, 18, 99, 54)  # From the top left of the trim.
TINT = 102  # 40% of 255.
PROCESS = ('Cyan', 'Magenta', 'Yellow', 'Black')

# The cyan goes on past the bleed, where it must not show beside the marks.
DRAWING = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
 xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="192" height="96" viewBox="0 0 192 96"
 proof:color-mode="CMYK">
 <defs>
  <view id="page" viewBox="0 0 192 96" inkscape:bleed="4 4 4 4"/>
  <linearGradient id="red" inkscape:swatch="solid" proof:ink="SpotRed" proof:ink-alternate="device-cmyk(0 1 1 0)">
   <stop offset="0" style="stop-color:device-cmyk(0 1 1 0);stop-opacity:1"/>
  </linearGradient>
 </defs>
 <rect style="fill:device-cmyk(0.4 0 0 0)" x="-20" y="-20" width="232" height="136"/>
 <rect style="fill:url(#red)" x="60" y="24" width="72" height="48"/>
</svg>'''


def near(found, expected, slack=1):
    return bool(found) and all(abs(a - b) <= slack for a, b in zip(found, expected))


def ink_box(plate, area):
    """The box around all the ink in an area, in pixels of the whole plate."""
    box = plate.crop(area).getbbox()
    return box and tuple(a + b for a, b in zip(box, area[:2] * 2))


def solid(plate, box):
    return plate.crop(box).getextrema()[0] >= 254


def marks(width, height):
    """Where each mark belongs and the strip from the sheet's edge to the bleed to look for it in."""
    half, length, art = round(WEIGHT * PT / 2), LENGTH * PT, (SHEET - BLEED) * PT
    for x in (SHEET * PT, width - SHEET * PT):
        yield (x - half, 0, x + half, length), (x - 16, 0, x + 16, art - 1)
        yield (x - half, height - length, x + half, height), (x - 16, height - art + 1, x + 16, height)
    for y in (SHEET * PT, height - SHEET * PT):
        yield (0, y - half, length, y + half), (0, y - 16, art - 1, y + 16)
        yield (width - length, y - half, width, y + half), (width - art + 1, y - 16, width, y + 16)


def check_targets(label, plate):
    """Require four hollow circles with crosshairs at full strength. Return just the other ink."""
    width, height = plate.size
    edge = LENGTH * PT // 2
    arm, radius = 7 * PT, 5 * PT
    cleaned = plate.copy()
    for x, y in ((width // 2, edge), (width // 2, height - edge),
                 (edge, height // 2), (width - edge, height // 2)):
        region = x - edge, y - edge, x + edge, y + edge
        bounds = ink_box(plate, region)
        assert near(bounds, (x - arm, y - arm, x + arm, y + arm)), (label, x, y, bounds)
        for line in ((x - arm + 1, y - 1, x + arm - 1, y + 1),
                     (x - 1, y - arm + 1, x + 1, y + arm - 1)):
            assert solid(plate, line), (label, 'missing crosshair', line)
        for i in range(1, 32):
            if i % 8 == 0:
                continue  # The two crosshairs.
            angle = math.pi * i / 16
            for r in (radius - PT, radius, radius + PT):
                px = round(x + r * math.cos(angle))
                py = round(y + r * math.sin(angle))
                _, high = plate.crop((px - 1, py - 1, px + 1, py + 1)).getextrema()
                assert high >= 254 if r == radius else high == 0, (label, 'ring', x, y, i, r, high)
        cleaned.paste(0, region)
    return cleaned


def check_marks(label, plate, trim=True):
    width, height = plate.size
    rest = plate.copy()
    for box, strip in marks(width, height) if trim else ():
        found = ink_box(plate, strip)
        assert near(found, box), (label, 'mark', found, box)
        assert solid(plate, found), (label, 'mark not at full strength', found)
        rest.paste(0, found)
    # With the marks and the art taken out all that is left is bare, the gap between them too.
    art = (SHEET - BLEED) * PT
    rest.paste(0, (art - 1, art - 1, width - art + 1, height - art + 1))
    assert not rest.getbbox(), (label, 'ink beside the marks', rest.getbbox())


def check_art(label, plates, inset):
    """The artwork on every plate. The bleed starts `inset` pixels from the edges of the sheet."""
    cyan = plates['Cyan']
    width, height = cyan.size
    bleed = (inset, inset, width - inset, height - inset)
    # The marks are not in line with the middle of the page.
    across = ink_box(cyan, (0, height // 2, width, height // 2 + 1))
    down = ink_box(cyan, (width // 2, 0, width // 2 + 1, height))
    assert across and down, (label, 'no cyan')
    assert near((across[0], down[1], across[2], down[3]), bleed), (label, 'cyan', across, down)

    spot = tuple(inset + (BLEED + x) * PT for x in SPOT)
    found = ink_box(plates['SpotRed'], bleed)
    assert near(found, spot) and solid(plates['SpotRed'], found), (label, 'spot', found, spot)
    # The spot ink is alone on its plate. It isn't mixed from process inks and has no cyan under it.
    inside = (spot[0] + 2, spot[1] + 2, spot[2] - 2, spot[3] - 2)
    assert not ink_box(cyan, inside), (label, 'cyan under the spot ink')
    low, high = cyan.crop((inset + 2, inset + 2, spot[0] - 2, height - inset - 2)).getextrema()
    assert TINT - 2 <= low <= high <= TINT + 2, (label, 'cyan tint', low, high)
    for name in PROCESS[1:]:
        assert not ink_box(plates[name], bleed), (label, name, 'has art')


def separations(resources):
    """The names of the inks in a page's resources and in those of its forms."""
    names = set()
    spaces = resources['/ColorSpace'] if '/ColorSpace' in resources else {}
    for space in map(lambda x: x.get_object(), spaces.values()):
        if isinstance(space, list) and space[0] == '/Separation':
            names.add(str(space[1]))
    forms = resources['/XObject'] if '/XObject' in resources else {}
    for form in map(lambda x: x.get_object(), forms.values()):
        if '/Resources' in form:
            names |= separations(form['/Resources'])
    return names


def check_page(label, document, around, inks, strokes):
    """The boxes and inks of the only page. `around` is what the sheet adds to each side of the trim."""
    reader = PdfReader(document)
    assert len(reader.pages) == 1, (label, len(reader.pages))
    page = reader.pages[0]
    for name, out in (('/MediaBox', around), ('/BleedBox', BLEED), ('/TrimBox', 0)):
        low, box = around - out, tuple(map(float, page[name]))
        expected = (low, low, around + WIDTH + out, around + HEIGHT + out)
        assert near(box, expected, .001), (label, name, box, expected)
    assert page['/Group']['/CS'] == '/DeviceCMYK', (label, 'not a CMYK page')
    assert separations(page['/Resources']) == inks, (label, separations(page['/Resources']))
    # The drawing has no strokes, so any on the page would be marks. They count off the sheet too.
    operators = [x for _, x in ContentStream(page['/Contents'].get_object(), reader).operations]
    assert (b'S' in operators) == strokes, (label, 'strokes', operators)
    return page


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    source = root / 'plates.svg'
    source.write_text(DRAWING, encoding='utf-8')
    original = source.read_bytes()
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def run(label, *command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=120)
        (root / (label + '.log')).write_bytes(result.stdout + result.stderr)
        assert not result.returncode, (label, result.returncode, result.stderr[-500:])

    def export(label, extension, *options, trim=True, registration=False):
        """Use a separate profile for each combination of printer's marks."""
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        ET.SubElement(prefs, 'group', {'id': 'extensions',
                      'org.inkscape.output.pdf.capypdf.trimMarks': str(trim).lower(),
                      'org.inkscape.output.pdf.capypdf.registrationMarks': str(registration).lower()})
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = root / (label + extension)
        run(label, args.inkscape.resolve(), source, *options, f'--export-filename={target}')
        assert source.read_bytes() == original, (label, 'source changed')
        return target

    def separate(label, document, around):
        """The page's plates by the name of their ink, 255 being full ink and 0 bare paper."""
        run(label + '-gs', args.gs.resolve(), '-dSAFER', '-dBATCH', '-dNOPAUSE', '-dQUIET', '-sDEVICE=tiffsep',
            f'-r{72 * PT}', f'-sOutputFile={label}.tif', document.name)
        plates = {}
        for path in root.glob(f'{label}(*).tif'):
            with Image.open(path) as image:
                plates[path.stem[len(label) + 1:-1]] = ImageChops.invert(image.convert('L'))
        assert set(plates) == {*PROCESS, 'SpotRed'}, (label, 'plates', sorted(plates))
        size = (WIDTH + 2 * around) * PT, (HEIGHT + 2 * around) * PT
        assert all(plate.size == size for plate in plates.values()), (label, size, plates)
        return plates

    marked = export('marked', '.pdf', '--export-pdf-version=1.7')
    check_page('marked', marked, SHEET, {'/SpotRed', '/All'}, True)
    plates = separate('marked', marked, SHEET)
    for name, plate in plates.items():
        check_marks(('marked', name), plate)
    check_art('marked', plates, (SHEET - BLEED) * PT)
    print('PASS eight marks on', ', '.join(sorted(plates)), 'clear of the art', flush=True)

    for name, trim in (('registration', False), ('combined', True)):
        document = export(name, '.pdf', '--export-pdf-version=1.7', trim=trim, registration=True)
        check_page(name, document, SHEET, {'/SpotRed', '/All'}, True)
        plates = separate(name, document, SHEET)
        for ink, plate in plates.items():
            plates[ink] = check_targets((name, ink), plate)
            check_marks((name, ink), plates[ink], trim)
        check_art(name, plates, (SHEET - BLEED) * PT)
        print('PASS', name, 'four registration targets on five plates', flush=True)

    native = export('native', '.ai', '--export-extension=org.inkscape.output.ai.native', registration=True)
    page = check_page('native', native, BLEED, {'/SpotRed'}, False)
    assert '/Illustrator' in page['/PieceInfo'], 'not a native Illustrator file'
    check_art('native', separate('native', native, BLEED), 0)
    print('PASS native .ai keeps its page and art without marks', flush=True)


if __name__ == '__main__':
    main()

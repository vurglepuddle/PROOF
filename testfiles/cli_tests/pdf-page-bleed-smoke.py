# SPDX-License-Identifier: GPL-2.0-or-later
"""Check page bleed, trim and registration marks on asymmetric artboards, their trim interiors and links.

With --only layers, check instead that PDF layers can be left out with nothing else changed."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops
from pypdf import PdfReader
from pypdf.generic import ContentStream, NameObject


# The last two shapes must stay hidden beside the marks. One crosses the front page's bleed and
# goes on past it, the other lies between the pages, near enough to be on both of their sheets.
DRAWING = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="192" height="96" viewBox="0 0 192 96">
 <defs>
  <view id="front" viewBox="0 0 192 96" inkscape:bleed="4 8 12 16"/>
  <view id="back" viewBox="240 16 80 64" inkscape:bleed="8 4 4 8"/>
 </defs>
 <rect id="edge" fill="#d63621" x="-16" y="16" width="40" height="32"/>
 <a xlink:href="#destination"><rect fill="#008800" x="80" y="40" width="12" height="12"/></a>
 <rect id="destination" fill="#2255cc" x="248" y="24" width="44" height="24"/>
 <rect fill="#2255cc" x="248" y="8" width="44" height="8"/>
 <rect fill="#111111" x="48" y="84" width="20" height="24"/>
 <rect fill="#ee8844" x="300" y="64" width="24" height="16"/>
 <rect fill="#7733aa" x="120" y="90" width="20" height="60"/>
 <rect fill="#aa2299" x="206" y="30" width="16" height="12"/>
</svg>'''
# The root viewport is itself a page, even without named artboards.
PLAIN = '''<svg xmlns="http://www.w3.org/2000/svg" width="192" height="96" viewBox="0 0 192 96">
 <rect id="mark" fill="#d63621" x="40" y="16" width="40" height="32"/>
 <rect fill="#2255cc" x="100" y="16" width="40" height="32"/>
</svg>'''
# Coordinates in CSS pixels. Top and bottom swap when a PDF page is written.
SHEETS = [(192, 96, 4, 8, 12, 16), (80, 64, 8, 4, 4, 8)]
# The marks' least distance from the trim and their length, 6 pt and 18 pt in CSS pixels.
OFFSET, LENGTH = 8, 24
LEFT_OUT = b'Trim marks were left out.'
PRINTER_LEFT_OUT = b"Printer's marks were left out. Choose an artboard to include them."
# A narrow artboard and a shallow one, each with a link to a shape on the other.
THIN = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="12" height="192" viewBox="0 0 12 192">
 <defs>
  <view id="narrow" viewBox="0 0 12 192" inkscape:bleed="4 10 12 16"/>
  <view id="shallow" viewBox="240 40 160 16" inkscape:bleed="12 4 6 20"/>
 </defs>
 <a xlink:href="#on-shallow"><rect fill="#008800" x="2" y="40" width="8" height="10"/></a>
 <rect id="on-narrow" fill="#2255cc" x="2" y="120" width="8" height="12"/>
 <a xlink:href="#on-narrow"><rect fill="#008800" x="340" y="46" width="12" height="6"/></a>
 <rect id="on-shallow" fill="#2255cc" x="300" y="44" width="20" height="8"/>
</svg>'''
# Worked out by hand from that drawing, in CSS pixels from the bottom left of each sheet. Boxes and
# trim lines have their low corner first and targets are the middles of registration marks. The
# last number is the top of the shape a page links to, on the other sheet.
# With both kinds of marks the narrow sheet goes on for 24 past its trim lines above and below, and
# the shallow one does on the left and right. That is 18 pt. On the other sides the lines reach the edge.
BOTH = [
    {'media': (0, 0, 86, 308), 'bleed': (24, 48, 62, 256), 'trim': (40, 60, 52, 252),
     'lines': [(40, 260, 40, 284), (52, 260, 52, 284), (40, 24, 40, 48), (52, 24, 52, 48),
               (0, 60, 24, 60), (0, 252, 24, 252), (62, 60, 86, 60), (62, 252, 86, 252)],
     'targets': [(46, 296), (46, 12), (12, 156), (74, 156)],
     'link': (42, 202, 50, 212), 'destination': 44},
    {'media': (0, 0, 284, 84), 'bleed': (48, 26, 232, 60), 'trim': (68, 32, 228, 48),
     'lines': [(68, 60, 68, 84), (228, 60, 228, 84), (68, 0, 68, 24), (228, 0, 228, 24),
               (24, 32, 48, 32), (24, 48, 48, 48), (236, 32, 260, 32), (236, 48, 260, 48)],
     'targets': [(148, 72), (148, 12), (12, 40), (272, 40)],
     'link': (168, 36, 180, 42), 'destination': 132}]
# Registration marks alone at 9.75 pt, or 13 pixels. Nothing is in their way, so no side is longer.
ALONE = [
    {'media': (0, 0, 89, 266), 'bleed': (24, 25, 62, 233), 'trim': (40, 37, 52, 229), 'lines': [],
     'targets': [(46, 254), (46, 12), (12, 133), (77, 133)],
     'link': (42, 179, 50, 189), 'destination': 49},
    {'media': (0, 0, 241, 90), 'bleed': (24, 31, 208, 65), 'trim': (44, 37, 204, 53), 'lines': [],
     'targets': [(124, 78), (124, 12), (12, 45), (229, 45)],
     'link': (144, 41, 156, 47), 'destination': 109}]
# Two artboards with a layer in a layer, a layer with opacity and a clip, hidden layers, a layer without
# a name and a group that has a name but is no layer. Black is only used for what is hidden.
LAYERS = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="160" height="96" viewBox="0 0 160 96">
 <defs>
  <view id="front" viewBox="0 0 160 96"/>
  <view id="back" viewBox="200 0 120 96"/>
  <clipPath id="window"><rect x="104" y="16" width="24" height="24"/></clipPath>
 </defs>
 <rect fill="#ddeecc" x="0" y="0" width="160" height="96"/>
 <g inkscape:groupmode="layer" inkscape:label="Front art">
  <rect fill="#d63621" x="8" y="16" width="48" height="32"/>
  <g inkscape:groupmode="layer" inkscape:label="Details">
   <rect fill="#2255cc" x="32" y="32" width="40" height="32" style="mix-blend-mode:multiply"/>
   <g><rect fill="#008800" x="60" y="70" width="16" height="16"/></g>
  </g>
  <g inkscape:groupmode="layer" inkscape:label="Hidden details" style="display:none">
   <rect fill="#000000" x="84" y="52" width="16" height="16"/>
  </g>
 </g>
 <g inkscape:groupmode="layer" inkscape:label="Faded" style="opacity:0.5" clip-path="url(#window)">
  <rect fill="#7733aa" x="96" y="8" width="40" height="40"/>
  <rect fill="#ee8844" x="116" y="28" width="24" height="24"/>
 </g>
 <g inkscape:groupmode="layer" inkscape:label="Hidden art" style="display:none">
  <rect fill="#000000" x="8" y="64" width="24" height="24"/>
 </g>
 <g inkscape:groupmode="layer"><rect fill="#e6b800" x="84" y="76" width="16" height="12"/></g>
 <g inkscape:label="No layer"><rect fill="#00aacc" x="136" y="64" width="16" height="16"/></g>
 <g inkscape:groupmode="layer" inkscape:label="Back art">
  <rect fill="#2255cc" x="216" y="24" width="40" height="32"/>
 </g>
</svg>'''
# The layers around each visible shape of that drawing, in the order they are drawn.
LAYERED = [(), ('Front art',), ('Front art', 'Details'), ('Front art', 'Details'), ('Faded',), ('Faded',), (), (),
           ('Back art',)]
# A pixel in each artboard and its colour. The first page shows its background where artwork is hidden or clipped.
LAYER_PIXELS = [
    [((16, 24), (214, 54, 33)), ((68, 78), (0, 136, 0)), ((92, 82), (230, 184, 0)), ((144, 72), (0, 170, 204)),
     ((92, 60), (221, 238, 204)), ((20, 76), (221, 238, 204)), ((99, 11), (221, 238, 204))],
    [((36, 40), (34, 85, 204)), ((8, 8), (255, 255, 255))]]
# Plain enough for a native Illustrator file.
LAYERS_AI = '''<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="96" height="64" viewBox="0 0 96 64">
 <g inkscape:groupmode="layer" inkscape:label="Front art">
  <rect fill="#d63621" x="8" y="8" width="32" height="32"/>
  <g inkscape:groupmode="layer" inkscape:label="Details"><rect fill="#2255cc" x="48" y="8" width="32" height="32"/></g>
 </g>
</svg>'''


def check_box(label, actual, expected):
    box = tuple(map(float, actual))
    points = tuple(x * .75 for x in expected)
    assert len(box) == 4 and all(abs(x - y) < .001 for x, y in zip(box, points)), (label, box, points)


def sides(index, bleed, marks, offset=OFFSET):
    """The bleed of a page and all that is around its trim, each as top, right, bottom and left."""
    amounts = SHEETS[index][2:] if bleed is not False else (0, 0, 0, 0)
    return amounts, tuple(max(offset, x) + LENGTH for x in amounts) if marks else amounts


def strokes(page, reader):
    """The lines stroked by the page itself, outside the form that holds the artwork."""
    state = {'moved': False, 'width': 1.0, 'cap': 0, 'space': None, 'tint': None}
    stack, path, found, last = [], [], [], None
    for operands, operator in ContentStream(page['/Contents'].get_object(), reader).operations:
        if operator == b'q':
            stack.append(dict(state))
        elif operator == b'Q':
            state = stack.pop()
        elif operator == b'cm':
            state['moved'] = True
        elif operator == b'w':
            state['width'] = float(operands[0])
        elif operator == b'J':
            state['cap'] = int(operands[0])
        elif operator == b'CS':
            state['space'] = page['/Resources']['/ColorSpace'][operands[0]].get_object()
        elif operator in (b'SC', b'SCN'):
            state['tint'] = [float(x) for x in operands]
        elif operator == b'm':
            last = tuple(map(float, operands))
        elif operator == b'l':
            point = tuple(map(float, operands))
            path.append((last, point))
            last = point
        elif operator in (b'n', b'f', b'f*'):
            path = []
        elif operator in (b'S', b's'):
            found += [(line, dict(state)) for line in path]
            path = []
    assert not stack, 'unbalanced graphics state'
    return found


def check_marks(label, page, reader, size, bleed, around, offset=OFFSET, weight=.25):
    width, height = size
    top, right, bottom, left = around
    # The trim and the box the marks start from, in CSS pixels from the bottom left of the sheet.
    x1, y1, x2, y2 = left, bottom, left + width, bottom + height
    gap = [max(offset, amount) for amount in bleed]
    expected = []
    for x in (x1, x2):
        expected += [((x, y2 + gap[0]), (x, y2 + top)), ((x, y1 - gap[2]), (x, 0))]
    for y in (y1, y2):
        expected += [((x2 + gap[1], y), (x2 + right, y)), ((x1 - gap[3], y), (0, y))]
    found = strokes(page, reader)
    assert len(found) == 8, (label, found)
    for (start, end), state in found:
        match = [line for line in expected if all(
            abs(a - .75 * b) < .001 for p, q in zip((start, end), line) for a, b in zip(p, q))]
        assert len(match) == 1, (label, start, end, expected)
        expected.remove(match[0])
        assert not state['moved'] and abs(state['width'] - weight) < .0001 and state['cap'] == 0, (label, state)
        assert state['space'][0] == '/Separation' and state['space'][1] == '/All', (label, state)
        assert state['tint'] == [1.0], (label, state)
    assert not expected, (label, expected)


def check_sheet(label, image, size, bleed, around, offset=OFFSET, weight=.25):
    """Only the marks may show outside the bleed."""
    width, height = size
    top, right, bottom, left = around
    image = image.copy()
    image.paste('white', (left - bleed[3], top - bleed[0], left + width + bleed[1], top + height + bleed[2]))
    # A thin line can be moved to the middle of a pixel, so each mark is given one more.
    margin = 1 if weight < 1 else 2
    gap = [max(offset, amount) - 1 for amount in bleed]
    for x in (left, left + width):
        image.paste('white', (x - margin, 0, x + margin, top - gap[0]))
        image.paste('white', (x - margin, top + height + gap[2], x + margin, image.height))
    for y in (top, top + height):
        image.paste('white', (0, y - margin, left - gap[3], y + margin))
        image.paste('white', (left + width + gap[1], y - margin, image.width, y + margin))
    stray = ImageChops.difference(image, Image.new('RGB', image.size, 'white')).getbbox()
    assert not stray, (label, 'art outside the bleed', stray)


def check_printer_marks(label, page, reader, lines, targets, weight):
    """Match each stroked line to a trim mark or to half of a registration mark's cross."""
    expected = [(tuple(.75 * x for x in line), weight) for line in lines]
    for x, y in targets:
        x, y = .75 * x, .75 * y
        # In points, 7 each way and always 0.25 thick.
        expected += [((x - 7, y, x + 7, y), .25), ((x, y - 7, x, y + 7), .25)]
    for (start, end), state in strokes(page, reader):
        box = tuple(pick(pair) for pick in (min, max) for pair in zip(start, end))
        match = [line for line in expected if abs(state['width'] - line[1]) < .0001 and
                 all(abs(a - b) < .001 for a, b in zip(box, line[0]))]
        assert len(match) == 1, (label, box, state['width'], expected)
        expected.remove(match[0])
        assert not state['moved'] and state['cap'] == 0, (label, state)
        assert state['space'][0] == '/Separation' and state['space'][1] == '/All', (label, state)
        assert state['tint'] == [1.0], (label, state)
    assert not expected, (label, 'missing marks', expected)


def plain(value):
    """A PDF value in a form that can be compared with one from another file."""
    value = value.get_object() if hasattr(value, 'get_object') else value
    if isinstance(value, dict):
        return {str(key): plain(item) for key, item in value.items()}
    if isinstance(value, (list, tuple)):
        return [plain(item) for item in value]
    return round(float(value), 6) if isinstance(value, (int, float)) else str(value)


def drawn(holder, reader, layers=()):
    """All that a page or form draws, and the layers around each filled shape in it.

    The marks of layers are left out of the first. Names of resources are only numbered there, since they
    come from object numbers, and those move when a PDF has layers.
    """
    resources = holder['/Resources']
    stream = holder['/Contents'].get_object() if '/Contents' in holder else holder
    marked, names, operations, shapes = [], {}, [], []
    for operands, operator in ContentStream(stream, reader).operations:
        if operator in (b'BDC', b'BMC'):
            layer = resources['/Properties'].raw_get(operands[1]) if operands[0] == '/OC' else None
            marked.append(layer)
            if layer is not None:
                assert layer.get_object()['/Type'] == '/OCG', layer.get_object()
                continue
        elif operator == b'EMC' and marked.pop() is not None:
            continue
        around = layers + tuple(layer for layer in marked if layer is not None)
        if operator == b'Do':
            form = resources['/XObject'][operands[0]]
            assert form['/Subtype'] == '/Form' and '/OC' not in form, form
            inside, more = drawn(form, reader, around)
            operations.append((operator, [plain(form.get(key)) for key in ('/BBox', '/Matrix', '/Group')], inside))
            shapes += more
        elif operator == b'gs':
            operations.append((operator, plain(resources['/ExtGState'][operands[0]])))
        else:
            operations.append((operator, [names.setdefault(str(x), f'name {len(names)}')
                                          if isinstance(x, NameObject) else plain(x) for x in operands]))
        if operator in (b'f', b'f*'):
            shapes.append(around)
    assert not marked, 'unbalanced marked content'
    return operations, shapes


def layer_names(layers):
    return tuple(str(layer.get_object()['/Name']) for layer in layers)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=['fitted', 'sizes', 'registration', 'links', 'bleed-links', 'layers'],
                        help='run one group of checks. The layers are only checked when asked for here')
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    source = root / 'pages.svg'
    source.write_text(DRAWING, encoding='utf-8')
    original = source.read_bytes(), source.stat().st_mtime_ns
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def run(label, *command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=80)
        (root / (label + '.log')).write_bytes(result.stdout + result.stderr)
        assert not result.returncode, (label, result.returncode, result.stderr[-500:])

    def export(label, drawing, saved, *options, suffix='.pdf'):
        """Export with the saved PDF settings of a profile of its own. Returns the file and the log."""
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / label / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        saved = {key: value for key, value in saved.items() if value is not None}
        if saved:
            prefs = ET.Element('inkscape')
            ext = ET.SubElement(prefs, 'group', id='extensions')
            for key, value in saved.items():
                ext.set('org.inkscape.output.pdf.capypdf.' + key, str(value).lower())
            ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = root / (label + suffix)
        run(label, args.inkscape.resolve(), drawing, '--export-pdf-version=1.7', *options,
            f'--export-filename={target}')
        return target, (root / (label + '.log')).read_bytes()

    def check_fitted():
        # The target lives on the second artboard. The first page and
        # its bleed must not replace a fitted object or custom rectangle.
        for label, options in [('id', ['--export-id=destination']),
                               ('only', ['--export-id=destination', '--export-id-only']),
                               ('box', ['--export-area=248:24:292:48']),
                               ('all-art', ['--export-area-drawing'])]:
            marked = label != 'only'
            target, log = export(label, source, {'trimMarks': marked}, *options)
            assert (LEFT_OUT in log) == marked, (label, log[-400:])
            reader = PdfReader(target)
            assert len(reader.pages) == 1, (label, len(reader.pages))
            page = reader.pages[0]
            assert not strokes(page, reader)
            w, h = (340, 142) if label == 'all-art' else (44, 24)
            check_box(label, page.mediabox, (0, 0, w, h))
            check_box(label, page.trimbox, (0, 0, w, h))
            run(label + '-render', args.pdftocairo.resolve(), '-png', '-singlefile', '-r', '96',
                target, root / (label + '-render'))
            with Image.open(root / (label + '-render.png')) as image:
                assert image.size == (w, h), (label, image.size)
                area = (266, 18, 306, 38) if label == 'all-art' else (2, 2, 42, 22)
                pixel = image.convert('RGB').crop(area)
                assert pixel.getextrema() == ((34, 34), (85, 85), (204, 204)), (label, pixel.getextrema())
            assert (source.read_bytes(), source.stat().st_mtime_ns) == original
        # A view is metadata, never an SPItem whose visible bounds can be exported.
        refused = root / 'non-item.pdf'
        bad = subprocess.run([args.inkscape.resolve(), source, '--export-id=front',
                              f'--export-filename={refused}'], cwd=root, env=env, capture_output=True,
                             stdin=subprocess.DEVNULL, timeout=80)
        assert bad.returncode and b'not a drawable item' in bad.stderr and not refused.exists(), bad.stderr[-500:]
        print('PASS fitted object, area and drawing from multiple artboards', flush=True)

    def check_registration():
        thin = root / 'thin.svg'
        thin.write_text(THIN, encoding='utf-8')
        before = thin.read_bytes(), thin.stat().st_mtime_ns
        both = {'trimMarks': True, 'registrationMarks': True, 'trimMarkWeight': .65}
        # This weight is for trim marks, so registration marks must not take it up.
        alone = {'registrationMarks': True, 'trimMarkOffset': 9.75, 'trimMarkWeight': 2}
        for label, saved, sheets in [('registration', both, BOTH), ('registration-offset', alone, ALONE)]:
            target, log = export(label, thin, saved)
            assert b'marks were left out' not in log, (label, log[-500:])
            reader = PdfReader(target)
            assert len(reader.pages) == 2, (label, len(reader.pages))
            for i, (page, sheet) in enumerate(zip(reader.pages, sheets)):
                for key, box in [('media', page.mediabox), ('bleed', page.bleedbox), ('trim', page.trimbox)]:
                    check_box((label, i, key), box, sheet[key])
                check_printer_marks((label, i), page, reader, sheet['lines'], sheet['targets'],
                                    saved['trimMarkWeight'])
                annotations = [a.get_object() for a in page.get('/Annots', [])]
                links = [a for a in annotations if a['/Subtype'] == '/Link']
                assert len(links) == 1, (label, i, annotations)
                x1, y1, x2, y2 = map(float, links[0]['/Rect'])
                check_box((label, i, 'link'), (min(x1, x2), min(y1, y2), max(x1, x2), max(y1, y2)), sheet['link'])
                dest = links[0]['/Dest']
                assert dest[0] == reader.pages[1 - i].indirect_reference and dest[1] == '/XYZ', (label, i, dest)
                assert abs(float(dest[3]) - .75 * sheet['destination']) < .001, (label, i, dest)
            print('PASS', label, 'page boxes, marks and links on thin artboards', flush=True)

        # An area stays unmarked even when it is exactly the shallow artboard.
        label = 'registration-area'
        target, log = export(label, thin, both, '--export-area=240:40:400:56')
        assert log.count(b'marks were left out') == log.count(PRINTER_LEFT_OUT) == 1, (label, log[-500:])
        reader = PdfReader(target)
        assert len(reader.pages) == 1, (label, len(reader.pages))
        page = reader.pages[0]
        assert not strokes(page, reader), (label, 'marks without a page')
        check_box(label, page.mediabox, (0, 0, 160, 16))
        check_box(label, page.trimbox, (0, 0, 160, 16))
        run(label + '-render', args.pdftocairo.resolve(), '-png', '-singlefile', '-r', '96',
            target, root / (label + '-render'))
        with Image.open(root / (label + '-render.png')) as rendered:
            assert rendered.size == (160, 16), rendered.size
            rgb = rendered.convert('RGB')
            assert rgb.getpixel((70, 8)) == (34, 85, 204), 'blue destination'
            assert rgb.getpixel((106, 9)) == (0, 136, 0), 'green source of link'
            assert rgb.getpixel((6, 8)) == (255, 255, 255), 'left edge of second artboard'
        assert (thin.read_bytes(), thin.stat().st_mtime_ns) == before
        print('PASS', label, 'has no marks and one warning', flush=True)

    def check_bleed_links():
        # The blue target touches the second trim but lies in its bleed.
        # The rotated target touches the first trim and enters the second.
        # The top target starts in the marks and only part of it prints.
        drawing = root / 'bleed-links.svg'
        drawing.write_text(DRAWING.replace('</svg>', """
 <a id="bleed-link" href="https://example.invalid/edge">
  <rect fill="red" x="-14" y="54" width="8" height="16"/>
 </a>
 <a id="outside" href="https://example.invalid/beyond">
  <rect x="-28" y="54" width="8" height="16"/>
 </a>
 <a id="go" href="#bleed-target"><rect x="144" y="40" width="16" height="12"/></a>
 <rect id="bleed-target" fill="blue" x="233" y="40" width="7" height="20"/>
 <a id="top-link" href="#top-target"><rect x="110" y="66" width="10" height="10"/></a>
 <rect id="top-target" fill="#2255cc" x="302" y="-8" width="12" height="32"/>
 <a id="side-link" href="#side-target"><rect x="134" y="66" width="10" height="10"/></a>
 <rect id="side-target" fill="#008800" width="8" height="64" transform="matrix(0 -1 1 0 192 64)"/>
</svg>"""), encoding='utf-8')
        before = drawing.read_bytes()
        for label, keep in (('bleed-links', True), ('trim-links', False)):
            target, log = export(label, drawing, {'usePageBleed': keep, 'preserveHyperlinks': True,
                                                 'trimMarks': True, 'bleedMarks': True, 'trimMarkOffset': 9.75,
                                                 'colourBars': True})
            assert log.count(b'Missing hyperlink destination') == int(not keep), (label, log[-400:])
            front, back = PdfReader(target).pages
            links = [a.get_object() for a in front.get('/Annots', [])]
            assert len(links) == (5 if keep else 3), (label, links)
            assert not back.get('/Annots'), (label, back.get('/Annots'))
            targets = [a['/Dest'] for a in links if '/Dest' in a]
            assert all(d[0] == back.indirect_reference and d[1] == '/XYZ' for d in targets), targets
            levels = sorted(round((float(back.trimbox.top) - float(d[3])) / .75, 3) for d in targets)
            assert levels == ([-8, 8, 24, 40] if keep else [0, 8, 40]), (label, levels)
            if keep:
                uri, = [a for a in links if '/A' in a]
                assert uri['/A']['/URI'] == 'https://example.invalid/edge', uri
                x, y = float(front.trimbox.left), float(front.trimbox.bottom)
                check_box(label, [float(p) - shift for p, shift in zip(uri['/Rect'], (x, y, x, y))],
                          (-14, 26, -6, 42))
            assert b'example.invalid' not in log
            print('PASS', label, 'anchors and destinations follow the exported page area', flush=True)
        assert drawing.read_bytes() == before

    def check_links():
        drawing = root / 'anchors.svg'
        # Keep one cross-page object link from DRAWING. The web rectangle
        # starts outside the bleed. No part of a printer's mark is a link.
        drawing.write_text(DRAWING.replace('</svg>', '''
 <a xlink:href="https://example.invalid/print?q=left%20right&amp;x=1#top">
  <rect x="-24" y="60" width="48" height="16" fill="#f07350"/>
 </a>
 <a href="mailto:proof@example.invalid?subject=Caf\u00e9"><rect x="106" y="6" width="16" height="16"/></a>
 <a xlink:href="#absent" href="tel:+15550001"><rect x="144" y="16" width="24" height="12"/></a>
 <a id="relative" href="relative.pdf"><rect x="100" y="48" width="12" height="12"/></a>
 <a id="missing" xlink:href="#absent"><rect x="116" y="48" width="12" height="12"/></a>
 <a id="beyond" href="#off-page"><rect x="132" y="48" width="12" height="12"/></a>
 <a id="empty" href="https://"><rect x="148" y="48" width="12" height="12"/></a>
 <rect id="off-page" x="500" y="32" width="16" height="32"/>
 <a href="#front"><rect x="248" y="53" width="16" height="12"/></a>
</svg>'''), encoding='utf-8')
        before = drawing.read_bytes(), drawing.stat().st_mtime_ns
        for label, keep, marks in [('links-default', None, False), ('links-on', True, True),
                                   ('links-off', False, True)]:
            target, log = export(label, drawing, {'preserveHyperlinks': keep, 'registrationMarks': marks})
            expected = keep is not False
            for message in (b'Unsupported hyperlink omitted from the PDF.',
                            b'Missing hyperlink destination omitted from the PDF.'):
                assert log.count(message) == int(expected), (label, message, log[-500:])
            if expected:
                for key in (b'relative', b'missing', b'beyond', b'empty'):
                    assert key in log, (label, key, log[-500:])
                assert b'example.invalid' not in log and b'relative.pdf' not in log, (label, log[-500:])
            reader = PdfReader(target)
            assert len(reader.pages) == 2, (label, len(reader.pages))
            for i, page in enumerate(reader.pages):
                links = [a.get_object() for a in page.get('/Annots', [])]
                assert len(links) == ((1 if i else 4) if expected else 0), (label, i, links)
                uris = {}
                for link in links:
                    # No Invisible, Hidden, Print or NoView flags.
                    assert link['/Subtype'] == '/Link' and not int(link.get('/F', 0)) & (1 | 2 | 4 | 32), (label, i, link)
                    assert list(link['/Border']) == [0, 0, 0], (label, i, link)
                    x1, y1, x2, y2 = map(float, link['/Rect'])
                    left, bottom, right, top = map(float, page.bleedbox)
                    assert left <= x1 < x2 <= right and bottom <= y1 < y2 <= top, (label, i, link)
                    if '/Dest' in link:
                        dest = link['/Dest']
                        assert dest[0] == reader.pages[1 - i].indirect_reference, (label, i, dest)
                        assert dest[1] == ('/Fit' if i else '/XYZ'), (label, i, dest)
                    else:
                        action = link['/A']
                        assert action['/S'] == '/URI', (label, action)
                        uris[str(action['/URI'])] = link['/Rect']
                if expected and not i:
                    web = 'https://example.invalid/print?q=left%20right&x=1#top'
                    assert set(uris) == {web, 'mailto:proof@example.invalid?subject=Caf%C3%A9', 'tel:+15550001'}, uris
                    x, y = float(page.trimbox.left), float(page.trimbox.bottom)
                    box = [float(p) - delta for p, delta in zip(uris[web], (x, y, x, y))]
                    check_box(label, box, (-16, 20, 24, 36))
                else:
                    assert not uris, (label, uris)
            if marks:
                run(label + '-render', args.pdftocairo.resolve(), '-png', '-r', '96', target, root / label)
        for i in (1, 2):
            with Image.open(root / f'links-on-{i}.png') as on, Image.open(root / f'links-off-{i}.png') as off:
                assert on.size == off.size and ImageChops.difference(on.convert('RGB'), off.convert('RGB')).getbbox() is None
        assert (drawing.read_bytes(), drawing.stat().st_mtime_ns) == before
        print('PASS hyperlinks, bounds, destinations, warnings and identical pages with links disabled', flush=True)

    def check_layers():
        drawing = root / 'layers.svg'
        drawing.write_text(LAYERS, encoding='utf-8')
        before = drawing.read_bytes(), drawing.stat().st_mtime_ns
        contents = []
        for label, keep in [('layers-default', None), ('layers-off', False)]:
            target, _ = export(label, drawing, {'preserveLayers': keep})
            reader = PdfReader(target)
            assert len(reader.pages) == 2, (label, len(reader.pages))
            catalog = reader.trailer['/Root']
            listed = []
            if keep is None:
                assert '/OCProperties' in catalog, (label, 'no layers')
                listed = list(catalog['/OCProperties']['/OCGs'])
                # Once each, although both pages show the drawing. What is hidden or has no name is no layer.
                names = sorted(layer_names(listed))
                assert names == sorted({name for names in LAYERED for name in names}), (label, names)
            else:
                assert '/OCProperties' not in catalog, (label, catalog['/OCProperties'])
            for i, page in enumerate(reader.pages):
                operations, shapes = drawn(page, reader)
                assert all(layer in listed for layers in shapes for layer in layers), (label, i, 'unlisted layer')
                found = [layer_names(layers) for layers in shapes]
                assert found == (LAYERED if keep is None else [()] * len(LAYERED)), (label, i, found)
                contents.append(operations)
            run(label + '-render', args.pdftocairo.resolve(), '-png', '-r', '96', target, root / label)
        # Forms, clips, opacity, blending, colours and coordinates are the same, not only what they look like.
        assert contents[:2] == contents[2:], 'more than the layers changed'
        print('PASS named, nested, hidden and unnamed layers, and the same drawing without them', flush=True)

        for i, size in enumerate([(160, 96), (120, 96)]):
            with Image.open(root / f'layers-default-{i + 1}.png') as on, \
                    Image.open(root / f'layers-off-{i + 1}.png') as off:
                on, off = on.convert('RGB'), off.convert('RGB')
            assert on.size == off.size == size, (i, on.size, off.size)
            assert ImageChops.difference(on, off).getbbox() is None, (i, 'rendered pages differ')
            for point, colour in LAYER_PIXELS[i]:
                assert off.getpixel(point) == colour, (i, point, off.getpixel(point), colour)
            if not i:
                # Inside the clip, and half as strong as its fill.
                assert off.getpixel((108, 20)) not in ((221, 238, 204), (119, 51, 170)), off.getpixel((108, 20))
        assert (drawing.read_bytes(), drawing.stat().st_mtime_ns) == before
        print('PASS identical pages with and without layers', flush=True)

        # The saved choice is for PDFs. The page of an Illustrator file keeps its layers.
        native = root / 'layers-ai.svg'
        native.write_text(LAYERS_AI, encoding='utf-8')
        target, _ = export('layers-native', native, {'preserveLayers': False},
                           '--export-extension=org.inkscape.output.ai.native', suffix='.ai')
        catalog = PdfReader(target).trailer['/Root']
        assert '/OCProperties' in catalog, 'no layers in the native file'
        names = sorted(layer_names(catalog['/OCProperties']['/OCGs']))
        assert names == ['Details', 'Front art'], names
        print('PASS native Illustrator file keeps its layers', flush=True)

    if args.only == 'layers':
        check_layers()
        return
    if args.only == 'bleed-links':
        check_bleed_links()
        return
    if args.only == 'links':
        check_links()
        return
    if args.only == 'registration':
        check_registration()
        return
    if args.only != 'sizes':
        check_fitted()
        if args.only == 'fitted':
            return
    interiors = []
    cases = [('default', None, None, None, None),
             ('include', True, False, None, None), ('trim', False, None, None, None),
             ('marks', None, True, None, None), ('marks-trim', False, True, None, None),
             ('custom', True, True, 9.75, .65), ('flush', True, True, 0, 2)]
    for label, setting, marks, gap, pen in cases:
        if args.only == 'sizes' and label not in ('default', 'custom', 'flush'):
            continue
        offset = OFFSET if gap is None else int(gap / .75)
        weight = .25 if pen is None else pen
        target, log = export(label, source, {'usePageBleed': setting, 'trimMarks': marks,
                                             'trimMarkOffset': gap, 'trimMarkWeight': pen})
        assert log.count(b'This PDF omits the page bleed.') == (setting is False), (label, log[-500:])
        assert LEFT_OUT not in log, (label, log[-500:])
        assert (source.read_bytes(), source.stat().st_mtime_ns) == original
        reader = PdfReader(target)
        assert len(reader.pages) == 2, len(reader.pages)
        run(label + '-render', args.pdftocairo.resolve(), '-png', '-r', '96', target, root / label)
        for i, page in enumerate(reader.pages):
            width, height = SHEETS[i][:2]
            bleed, around = sides(i, setting, marks, offset)
            top, right, bottom, left = around
            media = (0, 0, width + left + right, height + top + bottom)
            check_box((label, i, 'media'), page.mediabox, media)
            check_box((label, i, 'bleed'), page.bleedbox,
                      (left - bleed[3], bottom - bleed[2], left + width + bleed[1], bottom + height + bleed[0]))
            check_box((label, i, 'trim'), page.trimbox, (left, bottom, width + left, height + bottom))
            if marks:
                check_marks((label, i), page, reader, (width, height), bleed, around, offset, weight)
            else:
                assert not strokes(page, reader), (label, i, 'marks without being asked')
            with Image.open(root / f'{label}-{i + 1}.png') as image:
                assert image.size == media[2:], (label, image.size, media)
                page_image = image.convert('RGB')
                crop = page_image.crop((left, top, left + width, top + height))
                if label == 'default':
                    interiors.append(crop)
                else:
                    assert not ImageChops.difference(interiors[i], crop).getbbox(), (label, i, 'trim moved')
                if setting is not False:
                    x, y = (4, 28) if not i else (22, 3)
                    x, y = x + left - bleed[3], y + top - bleed[0]
                    assert min(page_image.getpixel((x, y))) < 128, (label, i, 'empty bleed')
                if marks:
                    check_sheet((label, i), page_image, (width, height), bleed, around, offset, weight)
            if i == 0:
                annotations = [a.get_object() for a in page.get('/Annots', [])]
                links = [a for a in annotations if a['/Subtype'] == '/Link']
                assert len(links) == 1, (label, annotations)
                x1, y1, x2, y2 = map(float, links[0]['/Rect'])
                check_box((label, 'link'), (min(x1, x2), min(y1, y2), max(x1, x2), max(y1, y2)),
                          (80 + left, 44 + bottom, 92 + left, 56 + bottom))
                dest = links[0]['/Dest']
                assert dest[0] == reader.pages[1].indirect_reference and dest[1] == '/XYZ', (label, dest)
                target_y = 56 + sides(1, setting, marks, offset)[1][2]
                assert abs(float(dest[3]) - .75 * target_y) < .001, (label, dest)
        print('PASS', label, 'page boxes, trim placement and marks', flush=True)

    if args.only:
        return
    plain = root / 'plain.svg'
    plain.write_text(PLAIN, encoding='utf-8')
    target, log = export('plain', plain, {'trimMarks': True})
    assert LEFT_OUT not in log
    reader = PdfReader(target)
    assert len(reader.pages) == 1
    page = reader.pages[0]
    check_box('plain media', page.mediabox, (0, 0, 256, 160))
    check_box('plain trim', page.trimbox, (32, 32, 224, 128))
    check_marks('plain', page, reader, (192, 96), (0,) * 4, (32,) * 4)
    print('PASS trim marks on a single unnamed page', flush=True)

    # A fitted area must stay unmarked even if the source has explicit
    # pages with bleed, or the user supplied the exact size of the page.
    for label, option in [('drawing', '--export-area-drawing'), ('object', '--export-id=mark'),
                          ('area', '--export-area=0:0:192:96')]:
        pages = []
        for marks in (False, True):
            target, log = export(f'{label}-{"on" if marks else "off"}', plain, {'trimMarks': marks}, option)
            assert (LEFT_OUT in log) == marks, (label, marks, log[-500:])
            reader = PdfReader(target)
            assert len(reader.pages) == 1 and not strokes(reader.pages[0], reader), (label, 'marks without a page')
            pages.append([{key: tuple(map(float, p[key])) for key in
                           ('/MediaBox', '/BleedBox', '/TrimBox') if key in p} for p in reader.pages])
        assert pages[0] == pages[1], (label, pages)
        print('PASS', label, 'has no marks without a page', flush=True)

    check_registration()
    check_links()


if __name__ == '__main__':
    main()

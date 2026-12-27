# SPDX-License-Identifier: GPL-2.0-or-later
"""Check exported bleed marks, their clearance from the drawing and the other printer's marks.

Each export contains five small artboards. Read the actual PDF operators, including the
clip and transform on the drawing, so coincident or off-sheet marks cannot go unnoticed.
"""
import argparse
import os
from pathlib import Path
import runpy
import subprocess
import xml.etree.ElementTree as ET

from pypdf import PdfReader
from pypdf.generic import ContentStream


PAGE = runpy.run_path(str(Path(__file__).with_name('pdf-page-bleed-smoke.py')))
BAR = runpy.run_path(str(Path(__file__).with_name('pdf-colour-bars-smoke.py')))
near = BAR['near']

# The cyan extends beyond all five sheets. The spot links to the second artboard.
DRAWING = b'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
 xmlns:proof="urn:x-proof:document:1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="192" height="96" viewBox="0 0 192 96" proof:color-mode="CMYK">
 <defs>
  <view id="equal" viewBox="0 0 192 96" inkscape:bleed="4 4 4 4"/>
  <view id="uneven" viewBox="240 8 192 96" inkscape:bleed="12 4 0 16"/>
  <view id="small" viewBox="480 16 24 16" inkscape:bleed="4 1 0 2"/>
  <view id="dry" viewBox="540 24 192 96"/>
  <view id="trace" viewBox="780 0 192 96" inkscape:bleed="0.004 0 0 0"/>
  <linearGradient id="red" inkscape:swatch="solid" proof:ink="SpotRed" proof:ink-alternate="device-cmyk(0 1 1 0)">
   <stop offset="0" style="stop-color:device-cmyk(0 1 1 0)"/>
  </linearGradient>
 </defs>
 <rect style="fill:device-cmyk(0.4 0 0 0)" x="-100" y="-100" width="1200" height="320"/>
 <a xlink:href="#target"><rect style="fill:url(#red)" x="60.5" y="24.5" width="72" height="48"/></a>
 <rect id="target" style="fill:device-cmyk(0 0 1 0)" x="244.5" y="12.5" width="8" height="8"/>
</svg>'''

# Document origin, trim size and bleed in points, sides in PDF order (left, bottom, right, top).
PAGES = [((0, 0), (144, 72), (3, 3, 3, 3)), ((180, 6), (144, 72), (12, 0, 3, 9)),
         ((360, 12), (18, 12), (1.5, 0, .75, 3)), ((405, 18), (144, 72), (0, 0, 0, 0)),
         ((585, 0), (144, 72), (0, 0, 0, .003))]

# Distance from the trim to each sheet edge, computed independently. The uneven
# page needs 2 pt of clearance beyond the wide bleed on the left and at the top.
# The small page needs a second strip for some or all of the registration targets.
CASES = {
    'default': ({}, [p[2] for p in PAGES]),
    'bleed': (dict(bleedMarks=True),
              [(24,) * 4, (32, 24, 24, 29), (24,) * 4, (0,) * 4, (0, 0, 0, .003)]),
    'targets': (dict(bleedMarks=True, registrationMarks=True),
                [(24,) * 4, (32, 24, 24, 29), (42, 24, 42, 24), (24,) * 4, (24,) * 4]),
    'combined': (dict(bleedMarks=True, trimMarks=True, registrationMarks=True,
                      trimMarkOffset=9.75, trimMarkWeight=.75),
                 [(27.75,) * 4, (32, 27.75, 27.75, 29), (45.75,) * 4, (27.75,) * 4, (27.75,) * 4]),
}


def corner_lines(box, sides, inner):
    """The two outward lines, each 18 pt long, for each named side of a box."""
    left, bottom, right, top = inner
    for side in sides:
        pos = box[side]
        if side in (0, 2):
            yield pos, bottom - 18, pos, bottom
            yield pos, top, pos, top + 18
        else:
            yield left - 18, pos, left, pos
            yield right, pos, right + 18, pos


def check_drawing(label, page, reader, transform, bleed, enlarged):
    """Verify the single drawing is clipped to the bleed and the marks are outside that clip."""
    stack, path, drawings = [], [], []
    matrix = clip = None
    for args, op in ContentStream(page['/Contents'], reader).operations:
        if op == b'q':
            stack.append((matrix, clip))
        elif op == b'Q':
            matrix, clip = stack.pop()
        elif op == b'cm':
            assert matrix is None, (label, 'extra drawing transform', matrix)
            matrix = tuple(map(float, args))
        elif op in (b'm', b'l'):
            path.append(tuple(map(float, args)))
        elif op in (b'W', b'W*'):
            assert matrix is None, (label, 'transformed clip', matrix)
            clip = path
        elif op == b'n':
            path = []
        elif op == b'Do':
            assert matrix and near(matrix, transform), (label, 'drawing moved', matrix, transform)
            if enlarged or clip is not None:
                x, y, r, t = bleed
                corners = [(x, y), (r, y), (r, t), (x, t), (x, y)]
                assert clip and len(clip) == 5 and all(near(a, b) for a, b in zip(clip, corners)), (label, clip, bleed)
            form = page['/Resources']['/XObject'][args[0]]
            drawings.append(PAGE['drawn'](form, reader))
        elif op in (b'S', b's'):
            assert clip is None, (label, 'marks clipped to the drawing')
    assert not stack and len(drawings) == 1 and drawings[0][1], (label, 'missing or repeated drawing')
    return drawings[0]


def check_page(name, i, page, reader):
    options, margins = CASES[name]
    (x, y), (w, h), (l, b, r, t) = PAGES[i]
    left, bottom, right, top = margins[i]
    width, height = left + w + right, bottom + h + top
    trim = (left, bottom, left + w, bottom + h)
    bleed = (left - l, bottom - b, left + w + r, bottom + h + t)
    media = (0, 0, width, height)
    label = (name, i + 1)
    for key, box, expected in (('media', page.mediabox, media), ('trim', page.trimbox, trim),
                               ('bleed', page.bleedbox, bleed)):
        assert near(tuple(map(float, box)), expected), (label, key, box, expected)

    # On the small sheet the crosses clear the bleed marks above and below,
    # but the trim marks are closer to the centre and force those crosses out.
    dx = 36 if i == 2 and name in ('targets', 'combined') else 18
    dy = 36 if i == 2 and name == 'combined' else 18
    inner = (dx, dy, width - dx, height - dy)
    lines, targets = [], []
    if options.get('trimMarks'):
        lines.extend(corner_lines(trim, range(4), inner))
        # A zero edge, or a bleed exactly as wide as the pen, shares the trim line.
        sides = (range(4), (0, 2, 3), (0, 3), (), ())[i]
    else:
        sides = range(4) if options.get('bleedMarks') and i < 3 else ()
    lines.extend(corner_lines(bleed, sides, inner))
    if options.get('registrationMarks'):
        cx, cy = left + w / 2, bottom + h / 2
        targets = [(cx, 9), (cx, height - 9), (9, cy), (width - 9, cy)]
    assert ('/All' in BAR['inks'](page)) == bool(lines or targets), (label, BAR['inks'](page))

    def pixels(items):
        return [tuple(v / .75 for v in item) for item in items]

    # The existing check matches every printed segment exactly once, including
    # weight, butt cap, untransformed position and full-strength /All ink.
    PAGE['check_printer_marks'](label, page, reader, pixels(lines), pixels(targets), options.get('trimMarkWeight', .25))
    return check_drawing(label, page, reader, (.75, 0, 0, -.75, left - x, bottom + h + y), bleed, media != bleed)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    source = root / 'bleed.svg'
    source.write_bytes(DRAWING)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for name, (options, _) in CASES.items():
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (name + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        for option, value in options.items():
            group.set('org.inkscape.output.pdf.capypdf.' + option, str(value).lower())
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        pdf = root / (name + '.pdf')
        result = subprocess.run([args.inkscape.resolve(), source, '--export-pdf-version=1.7', f'--export-filename={pdf}'],
                                cwd=root, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=90)
        log = result.stdout + result.stderr
        (root / (name + '.log')).write_bytes(log)
        assert not result.returncode and b'marks were left out' not in log, (name, result.returncode, log[-500:])
        assert source.read_bytes() == DRAWING, (name, 'source changed')
        reader = PdfReader(pdf)
        assert len(reader.pages) == len(PAGES), (name, len(reader.pages))
        drawings = [check_page(name, i, page, reader) for i, page in enumerate(reader.pages)]
        links = BAR['links'](reader)
        assert len(links) == 1 and links[0][0] == 0 and links[0][5] == 1, (name, links)
        if name == 'default':
            baseline, destination = drawings, links[0]
        else:
            assert drawings == baseline, (name, 'drawing changed')
            assert near(links[0], destination), (name, 'link moved', links, destination)
        print('PASS PDF bleed marks', name, flush=True)


if __name__ == '__main__':
    main()

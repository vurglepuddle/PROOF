# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the stroked page label and the unchanged artwork on all five plates."""
import argparse
import os
from pathlib import Path
import runpy
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops
from pypdf import PdfReader
from pypdf.generic import ContentStream


BAR = runpy.run_path(str(Path(__file__).with_name('pdf-colour-bars-smoke.py')))
PT = BAR['PT']
INKS = {*BAR['PROCESS'], 'SpotRed'}
LABELS = ('1/2  144.00 x 72.00 pt', '2/2  18.00 x 12.00 pt')
# Sheet size, trim, bleed and the origin of the old sheet in PDF points.
# The narrow page widens around trim even with two strips of printer's marks.
ALONE = (((162, 105), (12, 9, 156, 81), (0, 0, 162, 84), (0, 0)),
         ((130, 42), (56, 6, 74, 18), (47, 3, 77, 24), (47, 3)))
MARKED = (((198, 159), (30, 45, 174, 117), (18, 36, 180, 120), (0, 0)),
          ((130, 132), (56, 60, 74, 72), (47, 57, 77, 78), (7, 0)))


def strokes(reader, page):
    width, cap, join = 1, 0, 0
    stack, result = [], []
    for args, op in ContentStream(page['/Contents'], reader).operations:
        assert op not in (b'BT', b'Tj', b'TJ'), 'page information must work without a font'
        if op == b'q':
            stack.append((width, cap, join))
        elif op == b'Q':
            width, cap, join = stack.pop()
        elif op == b'w':
            width = float(args[0])
        elif op == b'J':
            cap = int(args[0])
        elif op == b'j':
            join = int(args[0])
        elif op in (b'S', b's'):
            result.append((op, width, cap, join))
    return result


def check_label(plates, middle, text, glyphs):
    # Registration must leave the same full-strength strokes on every plate.
    # Stay two points clear of the previous strip's trim marks.
    left = round((middle - 3 * len(text)) * PT)
    step = 6 * PT
    strip = None
    for name, plate in plates.items():
        row = plate.crop((0, 2 * PT, plate.width, 16 * PT))
        assert row.getextrema() == (0, 255), (text, name, row.getextrema())
        assert strip is None or not ImageChops.difference(strip, row).getbbox(), (text, name)
        strip = row
    bounds = strip.getbbox()
    assert left <= bounds[0] and bounds[2] <= left + len(text) * step, (text, bounds)
    # The nominal 8 pt height is centred on the strip. The p descends
    # another 2 pt and the round stroke extends by 0.375 pt at either end.
    assert abs(bounds[1] - 2.625 * PT) <= 2 and abs(bounds[3] - 13.375 * PT) <= 2, (text, bounds)
    # Use repeated characters across dimensions and page numbers as the
    # reference, including the selected page's new numerator and denominator.
    for i, char in enumerate(text):
        x = left + step * i
        cell = strip.crop((x, 0, x + step, strip.height))
        assert bool(cell.getbbox()) == (char != ' '), (text, i, char)
        assert glyphs.setdefault(char, cell.tobytes()) == cell.tobytes(), (text, i, char)
    assert len(set(glyphs.values())) == len(glyphs), 'two characters have identical strokes'


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('DRAWING', 'RGB'):
        (root / (key + '.svg')).write_bytes(BAR[key].encode())

    def run(label, *command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert not result.returncode, (label, result.returncode, log[-800:])
        return log

    def export(label, info, *switches, marked=False, source='DRAWING', suffix='.pdf'):
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        options = dict(trimMarks=True, registrationMarks=True, colourBars=True) if marked else {}
        if info is not None:
            options['pageInformation'] = info
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        for name, enabled in options.items():
            group.set('org.inkscape.output.pdf.capypdf.' + name, str(enabled).lower())
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        src, dst = root / (source + '.svg'), root / (label + suffix)
        log = run(label, args.inkscape.resolve(), src, '--export-pdf-version=1.7', *switches, f'--export-filename={dst}')
        assert src.read_bytes() == BAR[source].encode(), (label, 'source changed')
        assert log.count(BAR['LEFT_OUT']) == (label == 'area'), (label, log[-500:])
        return PdfReader(dst)

    def separate(label):
        run(label + '-gs', args.gs.resolve(), '-dSAFER', '-dBATCH', '-dNOPAUSE', '-dQUIET', '-dNumRenderingThreads=1',
            '-sDEVICE=tiffsep', f'-r{72 * PT}', f'-sOutputFile={label}-%d.tif', label + '.pdf')

    def plates(label, page):
        prefix = f'{label}-{page}'
        result = {}
        for path in root.glob(prefix + '(*).tif'):
            with Image.open(path) as img:
                result[path.stem[len(prefix) + 1:-1]] = ImageChops.invert(img.convert('L'))
        # The selected page alone contains no visible spot artwork.
        expected = set(BAR['PROCESS']) if label == 'selected' else INKS
        assert expected <= set(result) <= INKS, (prefix, sorted(result))
        return result

    glyphs = {}
    for label, marked, layouts in (('alone', False, ALONE), ('combined', True, MARKED)):
        old = label + '-off'
        before = export(old, False if marked else None, marked=marked)
        after = export(label, True, marked=marked)
        assert len(before.pages) == len(after.pages) == len(layouts)
        links, expected = BAR['links'](after), BAR['links'](before)
        assert len(links) == len(expected) == 1 and BAR['near'](links[0], expected[0]), (links, expected)
        separate(old)
        separate(label)
        for i, (size, trim, bleed, origin) in enumerate(layouts):
            page, original = after.pages[i], before.pages[i]
            for found, want in ((page.mediabox, (0, 0, *size)), (page.trimbox, trim), (page.bleedbox, bleed)):
                assert BAR['near'](tuple(map(float, found)), want), (label, i, found, want)
            plain = strokes(before, original)
            assert len(plain) == (2 if marked else 0) and ('/All' in BAR['inks'](original)) == marked
            assert '/All' in BAR['inks'](page)
            assert sorted(strokes(after, page)) == sorted([*plain, (b'S', .75, 1, 1)])
            assert len(BAR['page_content'](page, after)[0]) == (8 if marked else 0)
            actual, previous = plates(label, i + 1), plates(old, i + 1)
            check_label(actual, (trim[0] + trim[2]) / 2, LABELS[i], glyphs)
            for ink, plate in actual.items():
                assert plate.size == tuple(v * PT for v in size)
                baseline = previous[ink]
                x, y = (v * PT for v in origin)
                top = plate.height - y - baseline.height
                area = (x, top, x + baseline.width, top + baseline.height)
                # A round target may land one pixel differently on a larger sheet.
                delta = ImageChops.difference(plate.crop(area), baseline)
                assert sum(delta.histogram()[2:]) < 20, (label, i, ink, delta.getbbox())
                plate.paste(0, (0, 0, plate.width, 18 * PT))
                plate.paste(0, area)
                assert not plate.getbbox(), (label, i, ink, 'extra ink', plate.getbbox())
        print('PASS', label, 'page labels on all five plates with unchanged artwork, marks and links', flush=True)

    selected = export('selected', True, '--export-page=2')
    page, = selected.pages
    assert BAR['near'](tuple(map(float, page.mediabox)), (0, 0, *ALONE[1][0]))
    assert BAR['near'](tuple(map(float, page.trimbox)), ALONE[1][1])
    assert strokes(selected, page) == [(b'S', .75, 1, 1)]
    separate('selected')
    check_label(plates('selected', 1), 65, '1/1  18.00 x 12.00 pt', glyphs)
    print('PASS selected second artboard is sheet 1 of 1', flush=True)

    for label, option, suffix in (('area', '--export-area=0:0:192:96', '.pdf'),
                                  ('latex', '--export-latex', '.pdf'),
                                  ('native', '--export-extension=org.inkscape.output.ai.native', '.ai')):
        reader = export(label, True, option, source='RGB', suffix=suffix)
        page, = reader.pages
        assert BAR['near'](tuple(map(float, page.mediabox)), (0, 0, 144, 72)), (label, page.mediabox)
        assert not strokes(reader, page) and '/All' not in BAR['inks'](page), label
        if label == 'native':
            assert '/Illustrator' in page['/PieceInfo']
    print('PASS area, LaTeX and native Illustrator exports omit the label', flush=True)


if __name__ == '__main__':
    main()

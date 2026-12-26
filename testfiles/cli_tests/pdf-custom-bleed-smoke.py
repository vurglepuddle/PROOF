# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure per-side PDF bleed in points on bare and scaled artboards, with marks, links and thumbnails."""
import argparse
import os
from pathlib import Path
import runpy
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image
from pypdf import PdfReader


INFO = runpy.run_path(str(Path(__file__).with_name('pdf-page-information-smoke.py')))
BAR = INFO['BAR']
THUMB = runpy.run_path(str(Path(__file__).with_name('pdf-thumbnails-smoke.py')))
SIDES = dict(bleedTop=3, bleedRight=6, bleedBottom=9, bleedLeft=12)
CUSTOM = dict(SIDES, usePageBleed=False)
MARKS = dict(trimMarks=True, registrationMarks=True, colourBars=True, pageInformation=True, embedThumbnails=True)
RED, GREEN, BLUE, GOLD, WHITE = (214, 54, 33), (0, 136, 0), (34, 85, 204), (230, 184, 0), (255, 255, 255)

BARE = """<svg xmlns="http://www.w3.org/2000/svg" width="96" height="64" viewBox="0 0 96 64">
 <a href="https://example.invalid/edge"><rect fill="#d63621" x="-14" y="16" width="4" height="24"/></a>
 <rect fill="#008800" x="36" y="-4" width="16" height="4"/>
 <rect fill="#2255cc" x="96" y="24" width="8" height="16"/>
 <rect fill="#e6b800" x="48" y="64" width="24" height="12"/>
 <rect fill="#2255cc" x="12" y="16" width="20" height="24"/>
</svg>"""
# Each user unit is 1.5 pt. The red link and its green target are entirely in
# the extra left bleed. Gold goes past the bleed into the space for the marks.
SCALED = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="192" height="96" viewBox="0 0 96 48">
 <defs>
  <view id="front" viewBox="0 0 96 48" inkscape:bleed="2 2 4 4"/>
  <view id="back" viewBox="160 8 80 32" inkscape:bleed="0 4 2 2"/>
 </defs>
 <a href="#target"><rect fill="#d63621" x="-7.5" y="12" width="3" height="12"/></a>
 <rect id="target" fill="#008800" x="152.5" y="16" width="3" height="12"/>
 <rect fill="#2255cc" x="10" y="16" width="28" height="12"/>
 <rect fill="#d63621" x="180" y="18" width="26" height="12"/>
 <rect fill="#e6b800" x="56" y="-14" width="12" height="14"/>
 <rect fill="#e6b800" x="176" y="40" width="12" height="14"/>
</svg>"""
ADJACENT = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="96" height="64" viewBox="0 0 96 64">
 <defs>
  <view id="omitted" viewBox="0 0 96 64"/>
  <view id="kept" viewBox="96 0 96 64" inkscape:bleed="0 0 0 8"/>
 </defs>
 <a href="https://example.invalid/edge"><rect fill="#d63621" x="76" y="24" width="18" height="16"/></a>
 <rect fill="#2255cc" x="104" y="16" width="24" height="32"/>
</svg>"""
# Same page and positions in points, but with a shifted origin and two
# viewport pixels per SVG user unit. The link ends just before trim.
SHIFTED = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="96" height="64" viewBox="144 -80 48 32">
 <defs>
  <view id="omitted" viewBox="144 -80 48 32"/>
  <view id="kept" viewBox="192 -80 48 32" inkscape:bleed="0 0 0 4"/>
 </defs>
 <a href="https://example.invalid/edge"><rect fill="#d63621" x="182" y="-68" width="9" height="8"/></a>
 <rect fill="#2255cc" x="196" y="-72" width="12" height="16"/>
</svg>"""
SHIFTED_BARE = """<svg xmlns="http://www.w3.org/2000/svg" width="96" height="64" viewBox="144 -80 48 32">
 <rect fill="#2255cc" x="148" y="-72" width="12" height="16"/>
</svg>"""
SIMPLE = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="96" height="64" viewBox="0 0 96 64">
 <defs><view id="sheet" viewBox="0 0 96 64" inkscape:bleed="4 8 4 4"/></defs>
 <rect fill="#2255cc" x="12" y="16" width="20" height="24"/>
</svg>"""

# Media dimensions, trim and optional bleed (otherwise the whole sheet), in PDF points.
SAVED = [((153, 81), (6, 6, 150, 78)), ((129, 51), (3, 3, 123, 51))]
MARKED = [((198, 159), (30, 45, 174, 117), (18, 36, 180, 120)),
          ((174, 135), (30, 45, 150, 93), (18, 36, 156, 96))]
NARROW = [((162, 82.5), (12, 9, 156, 81)), ((138, 58.5), (12, 9, 132, 57))]


def boxes(label, page, size, trim, bleed=None):
    media = (0, 0, *size)
    for found, wanted in ((page.mediabox, media), (page.trimbox, trim), (page.bleedbox, bleed or media)):
        assert BAR['near'](tuple(map(float, found)), wanted), (label, found, wanted)


def samples(label, page, image, pixels):
    """Interior samples in points from the top left of trim, also on a scaled thumbnail."""
    sx, sy = image.width / float(page.mediabox.width), image.height / float(page.mediabox.height)
    for x, y, colour in pixels:
        at = int((float(page.trimbox.left) + x) * sx), int((float(page.mediabox.top - page.trimbox.top) + y) * sy)
        actual = image.getpixel(at)
        assert THUMB['near'](actual, colour), (label, at, actual, colour)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=['selected', 'shifted'])
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for name, text in (('bare', BARE), ('scaled', SCALED), ('simple', SIMPLE), ('adjacent', ADJACENT),
                       ('shifted', SHIFTED), ('shifted-bare', SHIFTED_BARE)):
        (root / (name + '.svg')).write_text(text, encoding='utf-8')
    originals = {p: (p.read_bytes(), p.stat().st_mtime_ns) for p in root.iterdir()}

    def run(label, *command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert not result.returncode, (label, result.returncode, log[-800:])
        return log

    def export(label, source, saved, *options, suffix='.pdf'):
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        for key, value in saved.items():
            group.set('org.inkscape.output.pdf.capypdf.' + key, str(value).lower())
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = root / (label + suffix)
        log = run(label, args.inkscape.resolve(), root / (source + '.svg'), '--export-pdf-version=1.7',
                  *options, f'--export-filename={target}')
        for path, before in originals.items():
            assert (path.read_bytes(), path.stat().st_mtime_ns) == before, (label, path.name, 'source changed')
        for message, expected in ((b'The custom bleed is smaller than the document bleed on at least one side.',
                                   label == 'narrow'),
                                  (b'Custom bleed was left out. Choose an artboard to include it.', label == 'area'),
                                  (b'This PDF omits the page bleed.', False),
                                  (b'Missing hyperlink destination', False)):
            assert log.count(message) == expected, (label, message, log[-800:])
        if not options or args.only:
            run(label + '-draw', args.pdftocairo.resolve(), '-png', '-r', '144', target, root / label)
        return PdfReader(target)

    if args.only:
        source = 'shifted' if args.only == 'shifted' else 'adjacent'
        cases = [('saved-band', {}, 6, -3, True), ('custom-band', CUSTOM, 12, -9, True)]
        if args.only == 'shifted':
            cases.extend([('saved-both', {}, 6, -3, False), ('custom-both', CUSTOM, 12, -9, False)])
        for name, settings, left, x, single in cases:
            options = ('--export-page=2',) if single else ()
            pages = export(name, source, settings, *options).pages
            assert len(pages) == (1 if single else 2), name
            page = pages[-1]
            bottom = settings.get('bleedBottom', 0)
            boxes(name, page, (72 + left + settings.get('bleedRight', 0), 48 + bottom + settings.get('bleedTop', 0)),
                  (left, bottom, left + 72, bottom + 48))
            with Image.open(root / f'{name}-{len(pages)}.png') as image:
                samples(name, page, image.convert('RGB'), [(x, 24, RED), (12, 24, BLUE)])
            link, = [a.get_object() for a in page['/Annots']]
            assert link['/A']['/URI'] == 'https://example.invalid/edge', link
            assert BAR['near'](tuple(map(float, link['/Rect'])), (0, bottom + 18, left - 1.5, bottom + 30)), link
            print('PASS', name, source, 'keeps art and link in the second artboard bleed', flush=True)
        if args.only == 'shifted':
            page, = export('viewport', 'shifted-bare', CUSTOM).pages
            boxes('viewport', page, (90, 60), (12, 9, 84, 57))
            with Image.open(root / 'viewport-1.png') as image:
                samples('viewport', page, image.convert('RGB'), [(12, 24, BLUE)])
            print('PASS a document with no artboards keeps its shifted viewport', flush=True)
        return

    page, = export('bare', 'bare', CUSTOM).pages
    assert '/TrimBox' in page and '/BleedBox' in page
    boxes('bare', page, (90, 60), (12, 9, 84, 57))
    link, = [a.get_object() for a in page['/Annots']]
    assert link['/A']['/URI'] == 'https://example.invalid/edge', link
    assert BAR['near'](tuple(map(float, link['/Rect'])), (1.5, 27, 4.5, 45)), link
    with Image.open(root / 'bare-1.png') as image:
        assert image.size == (180, 120), image.size
        samples('bare', page, image.convert('RGB'), [(-9, 21, RED), (33, -1.5, GREEN), (75, 24, BLUE), (45, 54, GOLD)])
    print('PASS bare page with ink on all four sides and a link outside trim', flush=True)

    interiors = []
    # Leave usePageBleed unset first. Saved custom amounts must be ignored.
    for label, settings, sheets in (('saved', SIDES, SAVED), ('marked', dict(CUSTOM, **MARKS), MARKED),
                                    ('narrow', dict(CUSTOM, bleedTop=1.5), NARROW)):
        reader = export(label, 'scaled', settings)
        assert len(reader.pages) == 2, label
        links = BAR['links'](reader)
        if label == 'saved':
            assert not links, links
        else:
            assert len(links) == 1 and BAR['near'](links[0], (0, -11.25, 36, -6.75, 54, 1, 36)), (label, links)
        for i, (page, sheet) in enumerate(zip(reader.pages, sheets)):
            key = f'{label}-{i + 1}'
            boxes(key, page, *sheet)
            size, trim = sheet[:2]
            pixels = [(42, 24, RED)] if i else [(24, 30, BLUE)]
            if label != 'saved':
                pixels.append((-9, 21, GREEN) if i else (-9, 27, RED))
            if label == 'marked':
                assert '/All' in BAR['inks'](page) and len(INFO['strokes'](reader, page)) == 3, key
                assert len(BAR['page_content'](page, reader)[0]) == 8, key
                samples(key + '-thumbnail', page, THUMB['picture'](key, page), pixels)
                pixels.extend([(33, 53, GOLD), (33, 61, WHITE)] if i else [(93, -1.5, GOLD), (93, -5, WHITE)])
            with Image.open(root / (key + '.png')) as image:
                assert image.size == tuple(int(2 * pt) for pt in size), (key, image.size)
                image = image.convert('RGB')
                samples(key, page, image, pixels)
                left, bottom, right, top = trim
                crop = image.crop((left * 2, (size[1] - top) * 2, right * 2, (size[1] - bottom) * 2))
                if label == 'saved':
                    interiors.append(crop.tobytes())
                else:
                    assert crop.tobytes() == interiors[i], (key, 'art moved inside trim')
        print('PASS', label, 'scaled artboards, boxes, links and trim appearance', flush=True)

    page, = export('area', 'bare', CUSTOM, '--export-area=0:0:96:64').pages
    boxes('area', page, (72, 48), (0, 0, 72, 48))
    assert not page.get('/Annots')
    for label, option, suffix in (('native', '--export-extension=org.inkscape.output.ai.native', '.ai'),
                                  ('latex', '--export-latex', '.pdf')):
        page, = export(label, 'simple', CUSTOM, option, suffix=suffix).pages
        boxes(label, page, (81, 54), (3, 3, 75, 51))
        if label == 'native':
            assert '/Illustrator' in page['/PieceInfo']
        else:
            assert (root / 'latex.pdf_tex').is_file()
    print('PASS fitted area excludes custom bleed, native AI and LaTeX retain document bleed', flush=True)


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Check page origins, rotation, trim, margins and clipping on internal PDF import."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image
from pypdf import PdfWriter
from pypdf.generic import DecodedStreamObject, NameObject, RectangleObject


MEDIA = (0, 0, 360, 240)
CROP = (12, 6, 348, 234)
TRIM = (21, 18, 318, 228)
ART = (39, 42, 297, 183)
# All pages paint [30 36 75 60] in PDF points. Measure the visible rectangle
# from each page's top left, in pixels at 96 dpi. Keep the two trim cases last.
# name, rotation, page size, expected bounds (left, top, right, bottom)
PAGES = (
    ('default', 0, (480, 320), (40, 240, 100, 272)),
    ('crop', 0, (448, 304), (24, 232, 84, 264)),
    ('crop-90', 90, (304, 448), (40, 24, 72, 84)),
    ('crop-180', 180, (448, 304), (364, 40, 424, 72)),
    ('crop-270', 270, (304, 448), (232, 364, 264, 424)),
    ('negative-media', 0, (480, 320), (56, 232, 116, 264)),
    ('trim', 0, (396, 280), (12, 224, 72, 256)),
    ('trim-90', 90, (280, 396), (24, 12, 56, 72)),
)


def fixture(path):
    writer = PdfWriter()
    for name, rotation, _, _ in PAGES:
        page = writer.add_blank_page(width=MEDIA[2], height=MEDIA[3])
        if name == 'negative-media':
            page.mediabox = RectangleObject((-12, -6, 348, 234))
        elif name != 'default':
            page.cropbox = RectangleObject(CROP)
        if name.startswith('trim'):
            page.trimbox = RectangleObject(TRIM)
            page.artbox = RectangleObject(ART)
        if rotation:
            page.rotate(rotation)
        contents = DecodedStreamObject()
        # Include a PDF graphics-state clip on a rotated page.
        contents.set_data(b'q 30 36 45 24 re W n 18 24 84 54 re f Q\n' if rotation == 270
                          else b'30 36 45 24 re f\n')
        page[NameObject('/Contents')] = writer._add_object(contents)
    with path.open('wb') as target:
        writer.write(target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, required=True, type=Path)
    args = parser.parse_args()
    assert (args.data_dir / 'inkscape/ui/units.xml').is_file(), 'missing Inkscape units.xml'
    root = args.output.resolve()
    root.mkdir(parents=True)
    pdf = root / 'origins.pdf'
    fixture(pdf)
    before = pdf.read_bytes()
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def export(label, pages, suffix):
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        if label == 'clip':
            (Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml').write_text(
                '<inkscape><group id="extensions" org.inkscape.input.pdf.clipTo="art-box"/></inkscape>',
                encoding='utf-8')
        target = root / (label + suffix)
        options = ['--export-page=all', '--export-dpi=96', '--export-background-opacity=0'] if suffix == '.png' else []
        command = [args.inkscape.resolve(), pdf, '--pages=' + pages, *options, f'--export-filename={target}']
        result = subprocess.run(command, cwd=root, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert not result.returncode, (label, result.returncode, log[-800:])
        assert pdf.read_bytes() == before, (label, 'source changed')
        return target

    def check_page(label, index, name, size, bounds):
        path = root / f'{label}_p{index}.png'
        assert path.is_file(), (path.name, sorted(p.name for p in root.glob('*.png')),
                                (root / (label + '.log')).read_bytes()[-500:])
        with Image.open(path) as image:
            alpha = image.convert('RGBA').getchannel('A').point(lambda value: 255 if value >= 128 else 0)
            assert image.size == size, (label, name, image.size, size)
            assert alpha.getbbox() == bounds, (label, name, alpha.getbbox(), bounds)
            area = (bounds[2] - bounds[0]) * (bounds[3] - bounds[1])
            assert alpha.histogram()[255] == area, (label, name, 'unexpected coverage')

    export('all', 'all', '.png')
    for index, (name, _, size, bounds) in enumerate(PAGES, start=1):
        check_page('all', index, name, size, bounds)

    # Import just the trim pair. The first selected page now starts at the
    # document origin. Both rectangles cross the left and bottom of the ArtBox.
    pair = f'{len(PAGES) - 1}-{len(PAGES)}'
    export('clip', pair, '.png')
    check_page('clip', 1, 'trim', (396, 280), (24, 224, 72, 248))
    check_page('clip', 2, 'trim-90', (280, 396), (32, 24, 56, 72))

    views = ET.parse(export('boxes', pair, '.svg')).findall('.//{http://www.w3.org/2000/svg}view')
    assert len(views) == 2, len(views)
    for view, margin, bleed in zip(views, [(60, 28, 32, 24), (24, 60, 28, 32)],
                                   [(16, 56, 24, 28), (28, 16, 56, 24)]):
        for key, expected in (('margin', margin), ('bleed', bleed)):
            raw = view.attrib['{http://www.inkscape.org/namespaces/inkscape}' + key]
            actual = tuple(float(value.removesuffix('px')) for value in raw.split())
            assert actual == expected, (key, actual, expected)
    print('PASS PDF page origins, rotations, trim, margin, bleed and ArtBox clipping')


if __name__ == '__main__':
    main()

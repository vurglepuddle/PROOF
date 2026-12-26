# SPDX-License-Identifier: GPL-2.0-or-later
"""Check page bleed on asymmetric artboards, their trim interiors and a link."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops
from pypdf import PdfReader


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
</svg>'''
# Coordinates in CSS pixels. Top and bottom swap when a PDF page is written.
SHEETS = [(192, 96, 4, 8, 12, 16), (80, 64, 8, 4, 4, 8)]


def check_box(label, actual, expected):
    box = tuple(map(float, actual))
    points = tuple(x * .75 for x in expected)
    assert len(box) == 4 and all(abs(x - y) < .001 for x, y in zip(box, points)), (label, box, points)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo'):
        parser.add_argument('--' + key, type=Path, required=True)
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

    interiors = []
    for label, setting in [('default', None), ('include', True), ('trim', False)]:
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / label / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        if setting is not None:
            prefs = ET.Element('inkscape')
            ext = ET.SubElement(prefs, 'group', id='extensions')
            ext.set('org.inkscape.output.pdf.capypdf.usePageBleed', str(setting).lower())
            ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        target = root / (label + '.pdf')
        run(label, args.inkscape.resolve(), source, '--export-pdf-version=1.7',
            f'--export-filename={target}')
        log = (root / (label + '.log')).read_bytes()
        assert log.count(b'This PDF omits the page bleed.') == (setting is False), (label, log[-500:])
        assert (source.read_bytes(), source.stat().st_mtime_ns) == original
        reader = PdfReader(target)
        assert len(reader.pages) == 2, len(reader.pages)
        run(label + '-render', args.pdftocairo.resolve(), '-png', '-r', '96', target, root / label)
        for i, page in enumerate(reader.pages):
            width, height, top, right, bottom, left = SHEETS[i]
            if setting is False:
                top = right = bottom = left = 0
            media = (0, 0, width + left + right, height + top + bottom)
            check_box((label, i, 'media'), page.mediabox, media)
            check_box((label, i, 'bleed'), page.bleedbox, media)
            check_box((label, i, 'trim'), page.trimbox, (left, bottom, width + left, height + bottom))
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
                    assert min(page_image.getpixel((x, y))) < 128, (label, i, 'empty bleed')
            if i == 0:
                annotations = [a.get_object() for a in page.get('/Annots', [])]
                links = [a for a in annotations if a['/Subtype'] == '/Link']
                assert len(links) == 1, (label, annotations)
                x1, y1, x2, y2 = map(float, links[0]['/Rect'])
                check_box((label, 'link'), (min(x1, x2), min(y1, y2), max(x1, x2), max(y1, y2)),
                          (80 + left, 44 + bottom, 92 + left, 56 + bottom))
                dest = links[0]['/Dest']
                assert dest[0] == reader.pages[1].indirect_reference and dest[1] == '/XYZ', (label, dest)
                target_y = 56 + (0 if setting is False else SHEETS[1][4])
                assert abs(float(dest[3]) - .75 * target_y) < .001, (label, dest)
        print('PASS', label, 'page boxes and trim placement', flush=True)


if __name__ == '__main__':
    main()

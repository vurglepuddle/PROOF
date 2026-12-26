# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare a clipped and an unclipped spot gradient at identical coordinates on every plate."""
import argparse
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image


def drawing(native):
    # The rectangle's transformed ink area is 175 x 30 pt.
    # The vertical edges of the authored clip cut both the interior and
    # the outside half of the stroke. Keep both comparisons on one page.
    rows = []
    for y, clipped, outline in [(10, False, False), (58, True, False),
                                (106, False, True), (154, True, True)]:
        clip = ' clip-path="url(#cut)"' if clipped else ''
        # Native export correctly refuses a stretched stroke. Keep the
        # vertical size and pen width with a uniform transform on that row.
        sy, h, pen = ('1.25', 24, 4.8) if native and outline else ('.75', 40, 8)
        stroke = f' stroke="#206baa" stroke-width="{pen}"' if outline else ''
        rows.append(f'<rect transform="translate(32 {y}) scale(1.25 {sy})" '
                    f'width="140" height="{h}" fill="url(#g)"{clip}{stroke}/>')
    if not native:
        # The original 14 x 14 boundary case, a box-relative radial
        # gradient, an even-odd ring, and an outlined quarter-turn.
        rows.append('''<defs>
          <clipPath id="small"><rect width="10" height="10"/></clipPath>
          <clipPath id="box" clipPathUnits="objectBoundingBox">
            <rect x=".25" y=".25" width=".5" height=".5"/>
          </clipPath>
          <clipPath id="hole"><path clip-rule="evenodd" d="M0 0H48V48H0Z M16 16H32V32H16Z"/></clipPath>
          <clipPath id="turn"><rect x="-4" y="5" width="16" height="10"/></clipPath>
          <radialGradient id="r" href="#g"/>
        </defs>
        <g transform="translate(8 210)"><rect width="14" height="14" fill="url(#g)" clip-path="url(#small)"/></g>
        <rect transform="translate(36 210)" width="56" height="48" fill="url(#r)" clip-path="url(#box)"/>
        <rect transform="translate(106 210)" width="48" height="48" fill="url(#g)" clip-path="url(#hole)"/>
        <rect transform="matrix(0 2 -2 0 220 214)" width="20" height="20" fill="url(#g)"
              stroke="#206baa" stroke-width="4" clip-path="url(#turn)"/>''')
    height = 200 if native else 270
    return f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
       width="240pt" height="{height}pt" viewBox="0 0 240 {height}" proof:color-mode="RGB">
      <defs>
        <clipPath id="cut" clipPathUnits="userSpaceOnUse">
          <rect x="16" y="-16" width="104" height="72"/>
        </clipPath>
        <linearGradient id="g">
          <stop offset="0" style="stop-color:device-cmyk(0 0.9 0.7 0.05)" proof:ink="SpotRed"
                proof:ink-alternate="device-cmyk(0 0.9 0.7 0.05)" proof:ink-tint="1"/>
          <stop offset="1" stop-color="#ec7821"/>
        </linearGradient>
      </defs>''' + ''.join(rows) + '</svg>'


def main():
    args = argparse.ArgumentParser()
    for name in ('inkscape', 'gs', 'dll-dir', 'data-dir', 'output'):
        args.add_argument('--' + name, type=Path, required=True)
    args.add_argument('--only', choices=['print', 'pdf', 'native'])
    args = args.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    assert (args.data_dir / 'inkscape/ui/units.xml').is_file()
    env = dict(os.environ, OMP_NUM_THREADS='1', LANG='C', LC_ALL='C',
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'],
               INKSCAPE_DATADIR=str(args.data_dir.resolve()))
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def run(tag, *command):
        result = subprocess.run(command, env=env, cwd=out, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=120)
        log = result.stdout + result.stderr
        (out / (tag + '.log')).write_bytes(log)
        assert not result.returncode, (tag, result.returncode, log[-450:])
        assert b'Error [' not in log, (tag, log[-450:])
        return log

    def check(filename):
        name = filename.stem
        pages = out / (name + '-plates')
        pages.mkdir()
        run(name + '-gs', args.gs.resolve(), '-dSAFER', '-dBATCH', '-dNOPAUSE', '-q',
            '-sDEVICE=tiffsep', '-r288', f'-sOutputFile={pages / "p.tif"}', filename)
        for plate in ('SpotRed', 'Cyan', 'Magenta', 'Yellow', 'Black'):
            with Image.open(pages / f'p({plate}).tif') as raw:
                image = raw.convert('L')
            assert image.size == (960, 800 if native else 1080), (name, plate, image.size)

            def amount(x, y):
                return 255 - image.getpixel((round((32 + 1.25 * x) * 4), round(y * 4)))

            error = 0
            samples = 0
            for y in (10, 106):
                if plate == 'SpotRed':
                    assert amount(24, y + 15) > 180 and amount(112, y + 15) < 65, (name, y, 'reference')
                for x in range(4, 138, 2):
                    if abs(x - 16) < 2 or abs(x - 120) < 2:
                        continue
                    inside = 16 < x < 120
                    for dy in (15, -1.5, 1.5, 28.5, 31.5):
                        expected = amount(x, y + dy) if inside else 0
                        actual = amount(x, y + 48 + dy)
                        # Ghostscript subdivides the RGB shading over the
                        # visible interval. Its process samples can differ
                        # slightly. No plate can leak outside the clip.
                        limit = (2 if plate == 'SpotRed' else 3) if inside else 0
                        diff = abs(expected - actual)
                        assert diff <= limit, (name, plate, x, y, dy, expected, actual)
                        error += diff
                        samples += 1
                if y == 106 and plate == 'Cyan':
                    # The outer half is present on both, independent of the fill clip.
                    assert amount(64, y - 1.5) > 90 and amount(64, y + 46.5) > 90
            assert error <= samples, (name, plate, error / samples)
            if not native:
                def at(x, y):
                    return 255 - image.getpixel((4 * x, 4 * y))

                for x, y in [(20, 215), (12, 222), (45, 234), (64, 218), (130, 234),
                             (185, 224), (215, 224), (200, 244), (185, 212)]:
                    assert at(x, y) == 0, (name, plate, x, y, at(x, y))
                if plate == 'SpotRed':
                    for x, y, minimum in [(11, 215, 155), (64, 234, 230), (114, 234, 175), (200, 224, 160)]:
                        assert at(x, y) > minimum, (name, plate, x, y, at(x, y))
                if plate == 'Cyan':
                    assert at(200, 212) > 90 and at(200, 216) > 90, name
        print('PASS', name, flush=True)

    exe = args.inkscape.resolve()
    for native in (False, True):
        if (args.only == 'native' and not native) or (args.only in ('print', 'pdf') and native):
            continue
        label = 'native' if native else 'print'
        source = out / (label + '-source.svg')
        source.write_text(drawing(native), encoding='utf-8')
        page = out / (label + ('.ai' if native else '.pdf'))
        options = ['--export-extension=org.inkscape.output.ai.native'] if native else []
        log = run(label, exe, source, *options, '--export-filename=' + str(page))
        check(page)
        assert b'lost their plates' not in log, log[-450:]
        if args.only == 'print':
            continue
        svg = out / (label + '-opened.svg')
        opened = run(label + '-open', exe, page, '--export-filename=' + str(svg))
        root = ET.parse(svg).getroot()
        assert root.get('{urn:x-proof:document:1}color-mode') == 'RGB', (label, opened[-600:])
        if native:
            assert b'PDF page' not in opened, opened[-600:]
            # Each native ramp must stay on one editable path. The same
            # pixels could come from the PDF page's split shadings instead.
            ink = '{urn:x-proof:document:1}ink'
            ns = '{http://www.w3.org/2000/svg}'
            ramps = [node for node in root.iter(ns + 'linearGradient')
                     if len(node) == 2 and node[0].get(ink) == 'SpotRed' and ink not in node[1].attrib]
            art = [p for p in root.iter(ns + 'path') if 'fill:url(' in p.get('style', '')]
            assert ramps and len(art) == 4 and sum('stroke:#206baa' in p.get('style') for p in art) == 2
            assert sum('clip-path' in p.attrib for p in root.iter()) == 2
        again = out / (label + '-reprint.pdf')
        printed = run(label + '-again', exe, svg, '--export-filename=' + str(again))
        assert b'lost their plates' not in printed, printed[-450:]
        check(again)


if __name__ == '__main__':
    main()

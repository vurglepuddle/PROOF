# SPDX-License-Identifier: GPL-2.0-or-later
"""A filled PDF line must not leave a hairline through the gaps of its stroke."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image
from pypdf import PdfReader
from pypdf.generic import ContentStream


SVG = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
            width="160" height="112" viewBox="0 0 160 112" proof:color-mode="CMYK">
  <path d="M12 12H144" stroke="device-cmyk(0 1 0 0)" stroke-width="4" stroke-dasharray="8 4"/>
  <path d="M12 32H68H144 M12 48H48V72Z" fill="device-cmyk(0 0 0 1)"
        stroke="device-cmyk(1 0 0 0)" stroke-width="2" stroke-dasharray="8 4"/>
  <path d="M66 72Q92 24 118 72" fill="device-cmyk(0 0 1 0)"/>
  <path d="M16 82H72L16 106H72Z" fill="device-cmyk(1 0 0 0)"/>
  <path d="M124 80L152 108 M148 20V48V72" fill="device-cmyk(0 1 0 0)"/>
</svg>"""


def check_paths(target):
    pdf = PdfReader(target, strict=True)
    page = pdf.pages[0]
    fills, strokes = [], []

    def scan(stream, resources):
        paths = []
        for args, operator in ContentStream(stream, pdf).operations:
            if operator == b'Do':
                form = resources['/XObject'][args[0]].get_object()
                assert form['/Subtype'] == '/Form'
                scan(form, form['/Resources'])
            elif operator == b'm':
                paths.append([])
            elif operator in (b'l', b'c'):
                paths[-1].append(operator)
            elif operator in (b'f', b'f*', b'S', b's', b'n'):
                if operator != b'n':
                    (fills if operator.startswith(b'f') else strokes).extend(paths)
                paths = []

    scan(page.get_contents(), page['/Resources'])
    # Triangle, open arch and figure eight. Keep both dashed lines and
    # the triangle in the strokes, even where a line shares a compound path.
    assert len(fills) == 3 and len(strokes) == 3, (fills, strokes)
    assert any(b'c' in p for p in fills)
    assert all(len(p) > 1 or b'c' in p for p in fills)
    assert any(len(p) == 1 for p in strokes)


def main():
    args = argparse.ArgumentParser()
    for name in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs'):
        args.add_argument('--' + name, type=Path, required=True)
    args = args.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(label, *cmd):
        result = subprocess.run(cmd, env=env, timeout=60, capture_output=True)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        assert result.returncode == 0, (label, log[-400:])

    source = out / 'line.svg'
    source.write_text(SVG, encoding='ascii')
    for kind in ('pdf', 'ai'):
        target = out / ('line.' + kind)
        extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
        run(kind, args.inkscape, source, *extra, f'--export-filename={target}')
        check_paths(target)
        run(kind + '-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            '-r192', f'-sOutputFile={out / kind}.tif', target)
        planes = []
        for name in ('Cyan', 'Magenta', 'Yellow', 'Black'):
            with Image.open(out / f'{kind}({name}).tif') as image:
                planes.append(image.convert('L'))

        def check(x, y, expected):
            sample = tuple(255 - im.getpixel((x * 2, y * 2)) for im in planes)
            assert sample == expected, (kind, x, y, sample, expected)

        for x in range(22, 143, 12):
            for y in (12, 32):
                check(x, y, (0, 0, 0, 0))
        check(16, 12, (0, 255, 0, 0))
        check(16, 32, (255, 0, 0, 0))
        check(42, 54, (0, 0, 0, 255))
        check(92, 60, (0, 0, 255, 0))
        check(44, 86, (255, 0, 0, 0))
        check(44, 102, (255, 0, 0, 0))
        print(f'PASS {kind} line fills, dash gaps, compound path, arch and both lobes')


if __name__ == '__main__':
    main()

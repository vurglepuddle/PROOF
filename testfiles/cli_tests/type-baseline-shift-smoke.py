# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure nested baseline shifts on the canvas, PDF page and reopened native stories."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET


WIDTH, HEIGHT, SCALE = 180, 128, 2
# Parent shift, middle letter, offsets from the preceding unshifted H in document px.
CASES = {
    'flat': ('6px', 'H', (6, 6, 6)),
    'wrapped': ('6px', '<tspan>H</tspan>', (6, 6, 6)),
    'underline': ('6px', '<tspan style="text-decoration:underline">H</tspan>', (6, 6, 6)),
    'extra': ('6px', '<tspan baseline-shift="3px">H</tspan>', (6, 9, 6)),
    'absolute': ('6px', '<tspan baseline-shift="3pt">H</tspan>', (6, 10, 6)),
    'relative': ('6px', '<tspan baseline-shift=".25em">H</tspan>', (6, 16, 6)),
    'percent': ('6px', '<tspan baseline-shift="25%">H</tspan>', (6, 16, 6)),
    'inherit': ('6px', '<tspan baseline-shift="3px"><tspan baseline-shift="inherit">H</tspan></tspan>', (6, 12, 6)),
    'baseline': ('6px', '<tspan baseline-shift="baseline">H</tspan>', (6, 6, 6)),
    'super': ('super', '<tspan>H</tspan>', (16, 16, 16)),
    'sub': ('sub', '<tspan style="text-decoration:underline">H</tspan>', (-8, -8, -8)),
}


def fixture(path, names):
    height = HEIGHT * len(names)
    body = []
    for i, name in enumerate(names):
        parent, middle, _ = CASES[name]
        body.append(f'<text x="16" y="{88 + HEIGHT * i}" font-family="Arial" font-size="40">'
                    f'H<tspan baseline-shift="{parent}">H{middle}H</tspan></text>')
    path.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{WIDTH}" height="{height}" '
                    f'viewBox="0 0 {WIDTH} {height}"><rect width="{WIDTH}" height="{height}" fill="white"/>'
                    + ''.join(body) + '</svg>', encoding='utf-8')


def measure(label, image, names):
    # Read binary PPM from png2pnm (canvas) or pdftoppm (PDF).
    header = re.match(rb'P6\s+(\d+)\s+(\d+)\s+255\r?\n', image)
    assert header, image[:20]
    width, height = map(int, header.groups())
    assert (width, height) == (WIDTH * SCALE, HEIGHT * len(names) * SCALE)
    red = image[header.end()::3]
    for i, name in enumerate(names):
        top = []
        in_letter = False
        for x in range(width):
            column = red[i * HEIGHT * SCALE * width + x:(i + 1) * HEIGHT * SCALE * width:width]
            first = next((y for y, value in enumerate(column) if value < 80), None)
            if first is None:
                in_letter = False
            elif in_letter:
                top[-1] = min(top[-1], first)
            else:
                top.append(first)
                in_letter = True
        assert len(top) == 4, (label, name, 'letter tops', top)
        shifts = [(top[0] - y) / SCALE for y in top[1:]]
        expected = CASES[name][2]
        assert all(abs(a - b) <= .5 for a, b in zip(shifts, expected)), (label, name, shifts, expected)
    print('PASS', label, len(names))


def native(svg, names):
    texts = ET.parse(svg).findall('.//{*}text')
    assert len(texts) == len(names), 'native stories missing'
    for i, (text, name) in enumerate(zip(texts, names)):
        assert text.get('{urn:x-proof:document:1}ai-story') == str(i), ('PDF fallback', name)
        shifts = []

        def visit(node, offset):
            style = dict(t.split(':', 1) for t in node.get('style', '').split(';') if ':' in t)
            offset += float(style.get('baseline-shift', 0))
            shifts.extend([offset] * (node.text or '').count('H'))
            for child in node:
                visit(child, offset)
                shifts.extend([offset] * (child.tail or '').count('H'))

        visit(text, 0)
        # The writer's input is px, its text story is in points.
        expected = [0] + [.75 * x for x in CASES[name][2]]
        assert len(shifts) == 4 and all(abs(a - b) < 1e-5 for a, b in zip(shifts, expected)), (name, shifts, expected)
    print('PASS native stories', len(names))


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', nargs='+', choices=list(CASES))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    dll = args.dll_dir.resolve()
    assert (args.data_dir / 'inkscape/ui/units.xml').is_file(), 'missing Inkscape units.xml'
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(dll) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir(exist_ok=True)
        env[key] = str(folder)

    def run(*command):
        done = subprocess.run(command, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=90)
        assert not done.returncode, (command[0], done.returncode, done.stderr[-600:])
        return done.stdout

    names = list(dict.fromkeys(args.only or CASES))
    exe = args.inkscape.resolve()
    svg = out / 'baseline.svg'
    fixture(svg, names)
    run(exe, svg, '--export-area-page', f'--export-dpi={96 * SCALE}', '--export-type=png,pdf')
    measure('canvas', run(dll / 'png2pnm.exe', '-r', svg.with_suffix('.png')), names)
    measure('PDF', run(dll / 'pdftoppm.exe', '-singlefile', '-r', str(96 * SCALE), svg.with_suffix('.pdf')), names)

    # Legacy super/sub literals are explicitly refused in native AI output.
    names = [name for name in names if name not in ('super', 'sub')]
    if names:
        source, ai, opened = out / 'numeric.svg', out / 'numeric.ai', out / 'opened.svg'
        fixture(source, names)
        run(exe, source, '--export-extension=org.inkscape.output.ai.native', f'--export-filename={ai}')
        run(exe, ai, '--export-area-page', f'--export-dpi={96 * SCALE}', '--export-type=svg,png',
            f'--export-filename={opened.with_suffix("")}')
        native(opened, names)
        measure('native reopen', run(dll / 'png2pnm.exe', '-r', opened.with_suffix('.png')), names)


if __name__ == '__main__':
    main()

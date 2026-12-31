# SPDX-License-Identifier: GPL-2.0-or-later
"""Check knockout against paper and ordinary overlap, including readers that ignore /K."""

import argparse
import json
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image
from pypdf import PdfReader

KNOCKOUT = '{urn:x-proof:document:1}knockout'
NATIVE = '--export-extension=org.inkscape.output.ai.native'


def sheet():
    pair = ('<rect x="10" y="10" width="60" height="60" opacity=".5"/>'
            '<rect x="30" y="30" width="60" height="60" opacity=".5"/>')
    stroke = pair.replace('x="30"', 'x="30" stroke="black" stroke-width="4"')
    return f"""<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
       width="800" height="100" viewBox="0 0 800 100">
      <g id="ordinary">{pair}</g>
      <g id="plain" transform="translate(100)" proof:knockout="on">{pair}</g>
      <g id="half" transform="translate(200)" proof:knockout="on" opacity=".5">{pair}</g>
      <g id="border" transform="translate(300)" proof:knockout="on">{stroke}</g>
      <rect x="400" width="100" height="100" fill="#ffff00"/>
      <g id="three" transform="translate(400)" proof:knockout="on">
        <path d="M10 10H70V70H10Z" fill="red" opacity=".5"/>
        <rect width="60" height="60" fill="blue" transform="translate(30,30)" fill-opacity=".5"/>
        <path d="M40 40H60V60H40Z" fill="#00ff00" opacity=".5"/>
      </g>
      <g id="diagonal" transform="translate(500)" proof:knockout="on">
        <rect x="5" y="5" width="90" height="90"/>
        <path d="M10 10L90 90V10Z"/>
      </g>
      <g id="faded" transform="translate(600)" proof:knockout="on">
        <rect x="5" y="5" width="90" height="90" opacity=".5"/>
        <path d="M10 10L90 90V10Z" fill-opacity=".5"/>
      </g>
      <g id="varying" transform="translate(700)" proof:knockout="on">
        <rect x="10" y="10" width="60" height="60" opacity=".25"/>
        <rect x="30" y="30" width="60" height="60" opacity=".5"/>
        <path d="M40 40H60V60H40Z" opacity=".75"/>
      </g>
    </svg>"""


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for flag in ('inkscape', 'pdftoppm', 'pdftocairo', 'gs', 'output'):
        ap.add_argument('--' + flag, type=Path, required=True)
    ap.add_argument('--dll-dir', type=Path)
    ap.add_argument('--data-dir', type=Path)
    args = ap.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'))
    for name in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / name.lower()).mkdir()
        env[name] = str(out / name.lower())
    if args.dll_dir:
        env['PATH'] = str(args.dll_dir.resolve()) + os.pathsep + env['PATH']
    if args.data_dir:
        env['INKSCAPE_DATADIR'] = str(args.data_dir.resolve())

    def run(label, *command):
        p = subprocess.run(list(map(str, command)), env=env, capture_output=True, timeout=90)
        (out / (label + '.log')).write_bytes(p.stdout + p.stderr)
        if p.returncode:
            raise RuntimeError(f'{label} exited with {p.returncode}')
        return p

    failures = []

    def check(label, ok, detail):
        if not ok:
            failures.append(label)
        print('PASS' if ok else 'FAIL', label, detail, flush=True)

    def pixels(label):
        with Image.open(out / (label + '.png')) as png:
            rgb = png.convert('RGB')
        expected = {20: (128,) * 3, 50: (64,) * 3, 120: (128,) * 3, 150: (128,) * 3,
                    180: (128,) * 3, 250: (191,) * 3, 350: (64,) * 3, 420: (255, 128, 0),
                    435: (128, 128, 128), 450: (128, 255, 0), 480: (128, 128, 128),
                    720: (191,) * 3, 735: (128,) * 3, 750: (64,) * 3, 780: (128,) * 3}
        got = {x: rgb.getpixel((x, x % 100)) for x in expected}
        bad = {x: got[x] for x, ref in expected.items() if max(abs(a - b) for a, b in zip(got[x], ref)) > 3}
        check(label + ' overlap', not bad, bad or got[150])
        brightest = max(c[1] for c in rgb.crop((520, 20, 580, 80)).getextrema())
        check(label + ' no seam at opaque edge', brightest <= 2, brightest)
        shades = rgb.crop((620, 20, 680, 80)).getextrema()
        check(label + ' no seam at half opacity', all(125 <= a <= b <= 131 for a, b in shades), shades)

    source, ai, reopened = out / 'control.svg', out / 'copy.ai', out / 'reopened.svg'
    source.write_text(sheet(), encoding='utf-8')
    exe = args.inkscape.resolve()
    report = json.loads(run('preflight', exe, '--preflight=print', source).stdout)
    issues = [(f['object'], f['page']) for f in report['findings'] if f['rule'] == 'knockout-group']
    check('only the unsupported stroke needs review', issues == [('border', 1)], issues)
    for label, filename in (('pdf', out / 'control.pdf'), ('ai', ai)):
        result = run(label, exe, source, *([NATIVE] if label == 'ai' else []), f'--export-filename={filename}')
        warnings = [line for line in (result.stdout + result.stderr).splitlines() if b'knockout group' in line]
        check(label + ' identifies only the unsupported overlap',
              len(warnings) == 1 and b'[border]' in warnings[0], warnings)
        stack = [PdfReader(filename).pages[0]]
        images = 0
        while stack:
            node = stack.pop()
            if node.get('/Subtype') == '/Image':
                images += 1
            resources = node['/Resources'] if '/Resources' in node else {}
            for child in (resources['/XObject'] if '/XObject' in resources else {}).values():
                stack.append(child.get_object())
        check(label + ' stays vector', not images, images)
        for renderer, command in [('splash', args.pdftoppm), ('cairo', args.pdftocairo), ('gs', args.gs)]:
            name = label + '-' + renderer
            if renderer == 'gs':
                run(name, command, '-dSAFER', '-dBATCH', '-dNOPAUSE', '-sDEVICE=png16m', '-r96',
                    f'-sOutputFile={out / name}.png', filename)
            else:
                run(name, command, '-singlefile', '-r', '96', '-png', filename, out / name)
            pixels(name)
    run('reopen', exe, ai, f'--export-filename={reopened}')
    flags = [v for el in ET.parse(reopened).iter() if (v := el.get(KNOCKOUT))]
    check('editable group settings', flags == ['on'] * 7, flags)
    for name, path in [('canvas', source), ('again', reopened)]:
        run(name, exe, path, '--export-background=white', f'--export-filename={out / name}.png')
        pixels(name)

    if failures:
        raise SystemExit(', '.join(failures))
    print('PASS knockout group output')


if __name__ == '__main__':
    main()

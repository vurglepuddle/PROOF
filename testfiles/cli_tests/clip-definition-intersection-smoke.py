# SPDX-License-Identifier: GPL-2.0-or-later
"""A clipPath clipped as a whole, including transforms, empty and missing references."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image, ImageChops, ImageOps


WIDTH, HEIGHT = 112, 64
SVG = '<svg xmlns="http://www.w3.org/2000/svg"'
NATIVE = '--export-extension=org.inkscape.output.ai.native'
OWNER = '<rect x="8" y="8" width="96" height="48" clip-path="url(#{})"/>'
RECT = '<rect x="8" y="8" width="72" height="48"/>'
NEAR = '<rect x="8" y="8" width="64" height="40"/>'
HIDDEN = '<rect x="104" y="8" width="64" height="40" display="none"/>'
DEFS = """
<clipPath id="right"><rect x="40" y="16" width="48" height="24"/></clipPath>
<clipPath id="lower" clip-path="url(#right)"><rect y="24" width="100" height="32"/></clipPath>
<clipPath id="moved" transform="translate(-4 2)"><rect x="40" y="16" width="48" height="24"/></clipPath>
<clipPath id="mid" clipPathUnits="objectBoundingBox"><rect x=".25" width=".5" height="1"/></clipPath>
<clipPath id="fraction"><rect x=".25" y=".25" width=".5" height=".5"/></clipPath>
<clipPath id="empty"/>
"""

# Each expected rectangle is measured independently in page coordinates.
# In particular the whole-clip intersection comes AFTER combining siblings.
CASES = (
    ('right', '', RECT, [(40, 16, 80, 40)]),
    ('moved', 'transform="translate(8 4)"', RECT, [(44, 22, 88, 46)]),
    ('lower', '', RECT, [(40, 24, 80, 40)]),
    ('right', '', '<rect x="8" y="8" width="48" height="48"/>'
                  '<rect x="64" y="8" width="40" height="48"/>', [(40, 16, 56, 40), (64, 16, 88, 40)]),
    ('mid', 'transform="translate(4 0)"', NEAR, [(28, 8, 60, 48)]),
    ('fraction', 'clipPathUnits="objectBoundingBox"', '<rect x=".125" width=".75" height="1"/>', [(32, 20, 80, 44)]),
    ('empty', '', RECT, []),
    ('missing', '', RECT, [(8, 8, 80, 56)]),
    ('self', '', RECT, [(8, 8, 80, 56)]),
    ('css', '', RECT, [(40, 16, 80, 40)]),
    ('cycle', '', RECT, [(8, 8, 80, 56)]),
    # The middle half of [8,72] must be independent of grouping. Including
    # the disabled sibling at [104,168] would move the left edge from 24 to 48.
    ('mid', '', NEAR + HIDDEN, [(24, 8, 56, 48)]),
    ('mid', '', f'<g>{NEAR}{HIDDEN}</g>', [(24, 8, 56, 48)]),
    ('mid', '', NEAR + '<g display="none"><rect x="104" y="8" width="64" height="40" display="inline"/></g>',
     [(24, 8, 56, 48)]),
    # Transparent geometry contributes to both the box and the silhouette.
    ('mid', '', NEAR + '<rect x="76" y="8" width="28" height="40" opacity="0"/>',
     [(32, 8, 72, 48), (76, 8, 80, 48)]),
    # Visibility preserves the geometric box. Only the visible child reaches the artwork.
    ('mid', '', '<g visibility="hidden"><rect x="8" y="8" width="64" height="40" visibility="visible"/></g>'
                '<rect x="104" y="8" width="64" height="40" visibility="hidden"/>', [(48, 8, 72, 48)]),
)


def scene(cases):
    definitions, items = [], []
    for row, (ref, attrs, content, _) in enumerate(cases):
        name = f"outer{row}"
        target = name if ref == 'self' else ref
        link = 'style="clip-path:url(#right)"' if ref == 'css' else f'clip-path="url(#{target})"'
        definitions.append(f'<clipPath id="{name}" {link} {attrs}>{content}</clipPath>')
        if ref == 'cycle':
            definitions.append(f'<clipPath id="cycle" clip-path="url(#{name})">{RECT}</clipPath>')
        items.append(f'<g transform="translate(0 {row * HEIGHT})">{OWNER.format(name)}</g>')
    # Forward references are deliberate.
    return (f'{SVG} width="{WIDTH}" height="{len(cases) * HEIGHT}"><defs>{"".join(definitions)}'
            f'{DEFS}</defs>{"".join(items)}</svg>')


def main():
    parser = argparse.ArgumentParser()
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftocairo', 'gs'):
        parser.add_argument('--' + arg, required=True, type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        env[key] = str(out / key.lower())
        Path(env[key]).mkdir()

    def run(label, *command, refusal=False):
        result = subprocess.run(command, env=env, cwd=out, capture_output=True, stdin=subprocess.DEVNULL, timeout=75)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        if result.returncode and not refusal:
            raise AssertionError((label, result.returncode, log[-500:]))
        return result.returncode, log

    exe = args.inkscape.resolve()
    (out / 'cases.svg').write_text(scene(CASES), encoding='ascii')
    run('export', exe, 'cases.svg', '--actions=export-area-page;export-filename:canvas.png;export-do;'
        'export-filename:print.pdf;export-do;export-filename:print.ps;export-do;'
        'export-plain-svg;export-filename:plain.svg;export-do')
    run('reload', exe, 'plain.svg', '--export-area-page', '--export-filename=reload.png')
    run('pdf', args.pdftocairo.resolve(), '-r', '96', '-singlefile', '-png', 'print.pdf', 'pdf')
    run('ps', args.gs.resolve(), '-q', '-dSAFER', '-dNOPAUSE', '-dBATCH', '-sDEVICE=png16m',
        f'-g{WIDTH}x{len(CASES) * HEIGHT}', '-r96', '-o', 'ps.png', 'print.ps')
    failures = []
    for label in ('canvas', 'reload', 'pdf', 'ps'):
        with Image.open(out / (label + '.png')) as img:
            assert img.size == (WIDTH, len(CASES) * HEIGHT)
            if label in ('canvas', 'reload'):
                ink = img.convert('RGBA').getchannel('A')
            else:
                ink = ImageOps.invert(img.convert('L'))
        ink = ink.point(lambda x: 255 if x >= 128 else 0)
        for row, (ref, _, _, boxes) in enumerate(CASES):
            expected = Image.new('L', (WIDTH, HEIGHT))
            for box in boxes:
                expected.paste(255, box)
            actual = ink.crop((0, row * HEIGHT, WIDTH, (row + 1) * HEIGHT))
            if ImageChops.difference(actual, expected).getbbox():
                failures.append((label, row, ref, actual.getbbox(), expected.getbbox()))
    # The native writer accepts one path, never silently exports an unclipped one.
    (out / 'one.svg').write_text(scene(CASES[:1]), encoding='ascii')
    code, log = run('refusal', exe, 'one.svg', NATIVE, '--export-filename=one.ai', refusal=True)
    if not code or b'clipping on a clipping path' not in log or (out / 'one.ai').exists():
        failures.append(('native refusal', code, log[-160:]))
    if failures:
        raise AssertionError(failures)
    print(f'PASS {len(CASES)} clip intersections on canvas, SVG reload, PDF and PostScript plus native refusal')


if __name__ == '__main__':
    main()

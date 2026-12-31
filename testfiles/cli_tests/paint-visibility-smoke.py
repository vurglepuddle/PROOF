# SPDX-License-Identifier: GPL-2.0-or-later
"""Hidden shapes and the alpha of a flat colour look the same on the canvas, in PDF and in PostScript."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image


SIZE = (360, 96)
SVG = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" xmlns:proof="urn:x-proof:document:1" width="360" height="96" proof:color-mode="CMYK">
<defs>
<rect id="original" width="24" height="24" fill="device-cmyk(1 0 0 0)"/>
<clipPath id="cut"><rect x="290" y="10" width="24" height="24" visibility="hidden"/><rect x="330" y="10" width="24" height="24"/></clipPath>
</defs>
<rect x="10" y="10" width="24" height="24" visibility="hidden" fill="device-cmyk(0 0 0 1)"/>
<rect x="50" y="10" width="24" height="24" fill="rgba(0,0,0,0)"/>
<rect x="90" y="10" width="24" height="24" fill="rgba(0,0,0,.4)" fill-opacity=".5"/>
<g visibility="hidden"><rect x="130" y="10" width="24" height="24" fill="device-cmyk(0 1 0 0)"/>
<rect x="170" y="10" width="24" height="24" visibility="visible" fill="device-cmyk(0 1 0 0)"/></g>
<use xlink:href="#original" x="210" y="10" visibility="hidden"/>
<use xlink:href="#original" x="250" y="10"/>
<rect x="250" y="36" width="24" height="6" fill="device-cmyk(1 0 0 0)"/>
<rect width="360" height="90" fill="device-cmyk(0 0 0 1)" clip-path="url(#cut)"/>
<path d="M10 64H50" fill="none" stroke="rgba(0,0,0,.6)" stroke-opacity=".5" stroke-width="16"/>
<rect x="70" y="50" width="40" height="28" fill="rgba(0,0,0,.4)" fill-opacity=".5"
      stroke="rgba(0,0,0,.8)" stroke-opacity=".5" stroke-width="12"/>
<rect x="130" y="50" width="40" height="28" fill="rgba(0,0,0,.4)" stroke="rgba(0,0,0,0)" stroke-width="12"/>
<g font-family="Arial" font-size="36" font-weight="bold">
  <text x="192" y="78" fill="rgba(0,0,0,.5)">H</text>
  <text x="232" y="78" fill="rgba(0,0,0,.4)" fill-opacity=".5">H</text>
  <text x="272" y="78" fill="black"><tspan fill="rgba(0,0,0,.6)">H</tspan><tspan x="312">H</tspan></text>
</g>
</svg>"""


def black(alpha):
    """The grey of black at this alpha on white. The canvas can show black slightly lighter."""
    grey = 255 * (1 - alpha)
    return grey - 14, grey + 14


BLANK, COLOUR, SOLID = (250, 255), (0, 159), (0, 64)
# Label, x, y and the range of grey levels.
PROBES = [
    ('hidden shape', 22, 22, BLANK),
    ('clear fill', 62, 22, BLANK),
    ('colour alpha times fill opacity', 102, 22, black(.4 * .5)),
    ('hidden by its group', 142, 22, BLANK),
    ('visible in a hidden group', 182, 22, COLOUR),
    ('hidden clone', 222, 22, BLANK),
    ('hidden part of a clip', 302, 22, BLANK),
    ('visible part of a clip', 342, 22, SOLID),
    ('stroke alone', 30, 64, black(.6 * .5)),
    # Half of a stroke lies over its fill, and the other half on paper.
    ('fill beside its stroke', 90, 64, black(.2)),
    ('stroke outside its fill', 67, 64, black(.4)),
    ('stroke over its fill', 73, 64, black(1 - .8 * .6)),
    ('fill with a clear stroke', 150, 64, black(.4)),
    ('clear stroke over its fill', 133, 64, black(.4)),
    ('clear stroke outside its fill', 127, 64, BLANK),
]


# The darkest interior of a bold letter avoids sampling hinted edges.
LETTERS = [('single letter', 192, black(.5)), ('letter with fill opacity', 232, black(.2)),
           ('first span', 272, black(.6)), ('opaque sibling', 312, SOLID)]


def solid_cyan_clone(clone, direct):
    """A clone and a directly painted swatch must print the same ink."""
    # Full cyan can be RGB (0,255,255) without a working press profile.
    # Its grey level is 179. Compare channels in the same rendering instead.
    r, g, b, a = direct
    return (r <= 64 and g >= 96 and b >= 160 and a == clone[3] == 255 and
            all(abs(c - d) <= 1 for c, d in zip(clone, direct)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs', 'pdftocairo'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)  # Never reuse the files of an earlier run.
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(label, program, *options):
        result = subprocess.run([program.resolve(), *options], env=env, cwd=out, timeout=60, capture_output=True,
                                stdin=subprocess.DEVNULL)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        if result.returncode:
            raise SystemExit(f'FAIL {label} exited with {result.returncode}: {log[-400:]}')

    (out / 'page.svg').write_text(SVG, encoding='ascii')
    run('export', args.inkscape, 'page.svg',
        '--actions=export-area-page;export-filename:canvas.png;export-do;'
        'export-filename:page.pdf;export-do;export-filename:page.ps;export-do')
    run('pdf', args.pdftocairo, '-r', '96', '-singlefile', '-png', 'page.pdf', 'pdf')
    run('ps', args.gs, '-q', '-dSAFER', '-dBATCH', '-dNOPAUSE', '-sDEVICE=png16m', '-r96',
        f'-g{SIZE[0]}x{SIZE[1]}', '-sOutputFile=ps.png', 'page.ps')

    failures = []
    for kind in ('canvas', 'pdf', 'ps'):
        with Image.open(out / (kind + '.png')) as image:
            pixels = image.convert('RGBA')
        if pixels.size != SIZE:
            failures.append(f'{kind}: size {pixels.size}, expected {SIZE}')
            continue
        clone = pixels.getpixel((262, 22))
        direct = pixels.getpixel((262, 39))
        if not solid_cyan_clone(clone, direct):
            failures.append(f'{kind}: visible clone at 262,22 is {clone}, direct cyan is {direct}')
        grey = Image.alpha_composite(Image.new('RGBA', SIZE, 'white'), pixels).convert('L')
        for label, x, y, (low, high) in PROBES:
            value = grey.getpixel((x, y))
            if not low <= value <= high:
                failures.append(f'{kind}: {label} at {x},{y} is {value}, expected {low:.0f} to {high:.0f}')
        for label, left, (low, high) in LETTERS:
            value = grey.crop((left, 42, left + 36, 86)).getextrema()[0]
            if not low <= value <= high:
                failures.append(f'{kind}: {label} is {value}, expected {low:.0f} to {high:.0f}')
    if failures:
        raise SystemExit('FAIL\n' + '\n'.join(failures))
    print(f'PASS {len(PROBES) + len(LETTERS) + 1} visibility and alpha probes each on canvas, PDF and PostScript')


if __name__ == '__main__':
    main()

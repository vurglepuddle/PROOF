# SPDX-License-Identifier: GPL-2.0-or-later
"""What shows through a clip or a mask must be the same on screen, in a PDF and in PostScript, which EPS
files and the Print command share. One sheet holds every kind, each on a shape and on a group."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

CW = "M10 10H60V60H10Z"
CCW = "M40 40V90H90V40Z"
RING = "M10 10H70V70H10Z M25 25H55V55H25Z"  # same direction: a hole only with evenodd
LEAF = '<path id="leaf" d="M0 0H40V30H0Z"/>'
CASES = {
    "use-xy": '<clipPath id="{i}"><use xlink:href="#leaf" x="30" y="40"/></clipPath>',
    "use-xy-scale": '<clipPath id="{i}"><use xlink:href="#leaf" x="30" y="40" transform="scale(.8)"/></clipPath>',
    "use-of-use": '<clipPath id="{i}"><use xlink:href="#leaf2" x="10" y="10"/></clipPath>',
    "use-of-group": '<clipPath id="{i}"><use xlink:href="#leafs" x="10" y="10"/></clipPath>',
    "group-of-use": '<clipPath id="{i}"><g transform="translate(20 0)"><use xlink:href="#leaf" y="40"/></g></clipPath>',
    "box-units": '<clipPath id="{i}" clipPathUnits="objectBoundingBox"><path d="M.2 .2H.8V.6H.2Z"/></clipPath>',
    "clip-transform": '<clipPath id="{i}" transform="translate(20 10)"><path d="M10 10H60V60H10Z"/></clipPath>',
    "opposite": f'<clipPath id="{{i}}"><path d="{CW}"/><path d="{CCW}"/></clipPath>',
    "same-way": f'<clipPath id="{{i}}"><path d="{CW}"/><path d="M40 40H90V90H40Z"/></clipPath>',
    "ring": f'<clipPath id="{{i}}"><path d="{RING}" clip-rule="evenodd"/></clipPath>',
    "ring-fillrule": f'<clipPath id="{{i}}"><path d="{RING}" fill-rule="evenodd"/></clipPath>',
    "ring-inherited": f'<clipPath id="{{i}}" clip-rule="evenodd"><path d="{RING}"/></clipPath>',
    "ring-in-group": f'<clipPath id="{{i}}"><g><path d="{RING}" clip-rule="evenodd"/></g></clipPath>',
    "ring-used": '<clipPath id="{i}"><use xlink:href="#ring" x="10" y="10"/></clipPath>',
    "ring-and-more": f'<clipPath id="{{i}}"><path d="{RING}" clip-rule="evenodd"/><path d="M60 60H90V90H60Z"/></clipPath>',
    "child-clipped": '<clipPath id="{i}"><path d="M10 10H90V90H10Z" clip-path="url(#half)"/></clipPath>',
    "clip-clipped": '<clipPath id="{i}" clip-path="url(#half)"><path d="M10 10H90V90H10Z"/></clipPath>',
    "group-clipped": '<clipPath id="{i}"><g clip-path="url(#half)"><path d="M10 10H90V90H10Z"/></g></clipPath>',
    "hidden": '<clipPath id="{i}"><path d="M10 10H50V50H10Z"/><path d="M50 50H90V90H50Z" style="display:none"/></clipPath>',
    "invisible": '<clipPath id="{i}"><path d="M10 10H50V50H10Z"/><path d="M50 50H90V90H50Z" visibility="hidden"/></clipPath>',
    "text": '<clipPath id="{i}"><text x="10" y="70" font-size="60" font-family="Arial" font-weight="bold">AB</text></clipPath>',
    "text-and-path": '<clipPath id="{i}"><text x="10" y="50" font-size="40" font-family="Arial">AB</text><path d="M10 60H90V90H10Z"/></clipPath>',
    "text-in-group": '<clipPath id="{i}"><g><text x="10" y="70" font-size="60" font-family="Arial">AB</text></g></clipPath>',
    "text-used": '<clipPath id="{i}"><use xlink:href="#word" x="5" y="10"/></clipPath>',
    "text-moved": '<clipPath id="{i}"><text transform="translate(10 -10)" x="10" y="70" font-size="50" font-family="Arial">AB</text></clipPath>',
    "empty": '<clipPath id="{i}"/>',
    "open-line": '<clipPath id="{i}"><path d="M10 10H90V90"/></clipPath>',
    "stroked": '<clipPath id="{i}"><path d="M30 30H70V70H30Z" stroke="#000" stroke-width="20"/></clipPath>',
    "rect": '<clipPath id="{i}"><rect x="20" y="20" width="60" height="50" rx="15"/></clipPath>',
    "symbol": '<clipPath id="{i}"><use xlink:href="#sym" x="20" y="20" width="60" height="60"/></clipPath>',
    "text-two-moved": '<clipPath id="{i}"><text transform="rotate(20)" x="20" y="50" font-size="50" font-family="Arial">A</text><text transform="scale(1.5 1)" x="30" y="70" font-size="40" font-family="Arial">B</text></clipPath>',
    "three-ways": f'<clipPath id="{{i}}"><path d="{CW}"/><path d="{CCW}"/><circle cx="50" cy="50" r="28"/></clipPath>',
    "ring-over-ring": f'<clipPath id="{{i}}" clip-rule="evenodd"><path d="{RING}"/><path d="{RING}" transform="translate(15 15)"/></clipPath>',
    "box-of-clone": '<clipPath id="{i}" clipPathUnits="objectBoundingBox"><use xlink:href="#unit" x=".1" y=".2"/></clipPath>',
    "limits-in-two": '<clipPath id="{i}"><path d="M10 10H90V90H10Z" clip-path="url(#half)"/><path d="M60 60H90V90H60Z"/></clipPath>',
    "deep-limits": '<clipPath id="{i}"><g clip-path="url(#half)"><path d="M10 10H90V90H10Z" clip-path="url(#two)"/></g></clipPath>',
    "picture": '<clipPath id="{i}"><image width="100" height="100" xlink:href="data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="/></clipPath>',
    "all-hidden": '<clipPath id="{i}"><path d="M10 10H90V90H10Z" display="none"/></clipPath>',
    "spaces": '<clipPath id="{i}"><text x="10" y="70" font-size="50" font-family="Arial" xml:space="preserve">  </text></clipPath>',
    "filtered": '<clipPath id="{i}"><path d="M20 20H70V60H20Z"/></clipPath>',
    "filtered-moved": '<clipPath id="{i}"><path d="M20 20H70V60H20Z"/></clipPath>',
    "filtered-turned": '<clipPath id="{i}"><path d="M20 20H70V60H20Z"/></clipPath>',
    "faded": '<clipPath id="{i}"><path d="M20 20H70V60H20Z"/><use xlink:href="#leaf" x="50" y="50"/></clipPath>',
    "mask-empty": '<mask id="{i}"/>',
    "mask-hidden": '<mask id="{i}"><path d="M20 20H70V60H20Z" fill="#fff" display="none"/></mask>',
    "mask-box-moved": '<mask id="{i}" maskContentUnits="objectBoundingBox"><path d="M.2 .2H.8V.6H.2Z" fill="#fff"/></mask>',
    "mask-box": '<mask id="{i}" maskContentUnits="objectBoundingBox"><path d="M.2 .2H.8V.6H.2Z" fill="#fff"/></mask>',
    "mask-use": '<mask id="{i}"><use xlink:href="#leaf" x="30" y="40" fill="#fff"/></mask>',
}
COLS = 8
defs = f'''{LEAF}<use id="leaf2" xlink:href="#leaf" x="20" y="15"/><g id="leafs"><path d="M0 0H20V30H0Z"/><use xlink:href="#leaf" x="30" y="30"/></g>
<path id="ring" d="{RING}" clip-rule="evenodd"/><clipPath id="half"><path d="M0 0H100L0 100Z"/></clipPath>
<path id="unit" d="M0 0H.5V.4H0Z"/><clipPath id="two"><rect width="50" height="50"/><use xlink:href="#leaf" x="40" y="30"/></clipPath>
<filter id="soft"><feGaussianBlur stdDeviation="2"/></filter><text id="word" x="10" y="70" font-size="50" font-family="Arial">AB</text>
<symbol id="sym" viewBox="0 0 10 10"><path d="M0 0H10L5 10Z"/></symbol>'''
MORE = {"filtered": 'filter="url(#soft)"', "filtered-moved": 'filter="url(#soft)" transform="translate(15 10) scale(.8)"',
        "filtered-turned": 'filter="url(#soft)" transform="translate(10 5) rotate(20 50 50) skewX(15) scale(.7 .9)"',
        "faded": 'opacity=".5"', "mask-box-moved": 'transform="translate(15 10) scale(.8)"'}
W, H = COLS * 200, (len(CASES) + COLS - 1) // COLS * 100
Z = 3 # Drawn this much larger, so that a coarse mask shows


def sheet():
    clips = body = ""
    for k, (name, clip) in enumerate(CASES.items()):
        clips += clip.format(i=f"c{k}")
        how = f'{MORE.get(name, "")} {"mask" if name.startswith("mask") else "clip-path"}="url(#c{k})"'
        x, y = k % COLS * 200, k // COLS * 100
        body += (f'<g transform="translate({x} {y})"><rect width="100" height="100" fill="#cc3311" {how}/></g>'
                 f'<g transform="translate({x + 100} {y})"><g {how}><rect width="100" height="100" fill="#1155cc"/>'
                 '<circle cx="50" cy="50" r="30" fill="#ffcc00"/></g></g>')
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'width="{W}" height="{H}" viewBox="0 0 {W} {H}"><defs>{defs}{clips}</defs>{body}</svg>')


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output", "pdftoppm", "gs"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    svg = out / "sheet.svg"
    svg.write_text(sheet(), encoding="utf-8")

    def picture(kind):
        env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ["PATH"])
        for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
            env[key] = str(out / ("profile-" + kind) / key.lower())
            Path(env[key]).mkdir(parents=True, exist_ok=True)

        def run(*command):
            done = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=90)
            assert not done.returncode, (kind, command, done.stderr[-600:])

        file, png = out / f"sheet.{kind}", out / f"{kind}.png"
        if kind == "screen":
            run(args.inkscape.resolve(), svg, "--export-area-page", "--export-background=#fff", f"--export-dpi={96 * Z}",
                f"--export-filename={png}")
        else:
            run(args.inkscape.resolve(), svg, "--export-area-page", "--export-dpi=300", f"--export-filename={file}")
        if kind == "pdf":
            run(args.pdftoppm.resolve(), "-singlefile", "-png", "-scale-to-x", W * Z, "-scale-to-y", H * Z, file, png.with_suffix(""))
        elif kind == "ps":
            run(args.gs.resolve(), "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", "-sDEVICE=png16m", f"-g{W * Z}x{H * Z}", f"-r{96 * Z}",
                "-dGraphicsAlphaBits=4", "-dTextAlphaBits=4", "-o", png, file)
        return np.asarray(Image.open(png).convert("RGB")).astype(np.int16)

    with ThreadPoolExecutor(3) as pool:
        screen, pdf, ps = pool.map(picture, ("screen", "pdf", "ps"))
    assert (screen < 250).any(axis=2).sum() > 100000 * Z * Z, "nothing drawn"
    wrong = []
    for kind, shot in (("pdf", pdf), ("ps", ps)):
        assert shot.shape == screen.shape, (kind, shot.shape)
        off = np.abs(screen - shot).max(axis=2) > 60
        # An edge can fall on the next pixel. What is left after taking off a pixel all round is an area.
        area = off.copy()
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                area &= np.roll(off, (dy, dx), (0, 1))
        for k, name in enumerate(CASES):
            for part, what in enumerate(("shape", "group")):
                x, y = k % COLS * 200 + part * 100, k // COLS * 100
                count = int(area[y * Z:(y + 100) * Z, x * Z:(x + 100) * Z].sum())
                # Specks at curved edges and at the pixels of an effect's picture. Real faults are in the thousands.
                if count > 20:
                    wrong.append(f"{kind} {name} on a {what}: {count} px")
    print("\n".join(wrong))
    assert not wrong, f"{len(wrong)} clips or masks differ from the screen"
    print(f"PASS {len(CASES)} clips, masks and effects, on a shape and on a group, in PDF and PostScript")


if __name__ == "__main__":
    main()

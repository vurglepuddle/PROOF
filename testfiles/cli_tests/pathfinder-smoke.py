# SPDX-License-Identifier: GPL-2.0-or-later
"""Divide, Trim, Merge and Crop leave the picture as it was.

Without strokes, cutting shapes along each other's edges must not change what is seen or printed: not a
colour, not the place of a gradient, not what shows through. Each scene is drawn before and after, on
screen, as PDF and as .ai. Only the seams along the new edges may differ, by less than a pixel. Crop is
compared with the shapes behind, clipped by the front one."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

import numpy as np
from PIL import Image

W, H = 200, 150
HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" xmlns:proof="urn:x-proof:document:1" '
        'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
        f'width="{W}" height="{H}" viewBox="0 0 {W} {H}">')
DEFS = ('<defs><linearGradient id="v"><stop stop-color="#ff0000"/><stop offset=".5" stop-color="#ffee00"/><stop offset="1" stop-color="#0044ff"/></linearGradient>'
        '<linearGradient id="fade"><stop stop-color="#0044ff"/><stop offset="1" stop-color="#0044ff" stop-opacity="0"/></linearGradient>'
        '<linearGradient id="turned" xlink:href="#v" gradientTransform="rotate(30)"/><radialGradient id="round" xlink:href="#v" cx=".4" cy=".6" r=".5"/>'
        '<radialGradient id="faded" xlink:href="#fade"/><linearGradient id="page" xlink:href="#v" gradientUnits="userSpaceOnUse" x1="20" y1="0" x2="150" y2="0"/>'
        '<pattern id="lines" patternUnits="userSpaceOnUse" width="9" height="9" patternTransform="rotate(20)"><rect width="4" height="9" fill="#117733"/></pattern>'
        '<path id="leaf" d="M10 70C20 5 110 -10 150 60S60 140 10 70Z"/></defs>')
A = '<rect id="a" x="15" y="15" width="100" height="80" {}/>'
B = '<circle id="b" cx="120" cy="85" r="50" {}/>'
C = '<path id="c" d="M60 30C90 0 170 20 160 70S80 130 70 100Z" {}/>'
# The shapes behind, the one in front, what to select, and whether the .ai route can carry the paint.
SCENES = {
    "opaque": (A.format('fill="#dd2211"') + C.format('fill="#22aa44"'), B.format('fill="#1155cc"'), "a,b,c", True),
    "see-through": (A.format('fill="#dd2211"') + C.format('fill="#22aa44" style="opacity:.6"'),
                    B.format('style="fill:#1155cc;fill-opacity:.5;mix-blend-mode:multiply"'), "a,b,c", True),
    "gradients": (A.format('fill="url(#turned)"') + C.format('fill="url(#page)"'), B.format('fill="url(#round)"'), "a,b,c", True),
    "fading": (A.format('fill="url(#lines)"') + C.format('fill="#22aa44"'), B.format('fill="url(#faded)"'), "a,b,c", False),
    "frames": ('<rect id="a" width="40" height="60" transform="matrix(2 .4 -.3 1.1 40 10)" fill="url(#turned)"/>'
               '<g transform="translate(150 20) scale(-1 1)" fill="#22aa44"><g id="g" transform="scale(1.4)"><path id="c" transform="rotate(12)" '
               'd="M10 40C30 0 70 10 60 50S20 90 10 40Z"/></g></g>', '<ellipse id="b" rx="60" ry="25" transform="translate(110 85) rotate(-35)" fill="url(#round)"/>',
               "a,b,g", True),
    "clones": (A.format('fill="#dd2211"') + '<use id="c" xlink:href="#leaf" fill="url(#turned)" transform="translate(20 5) scale(.9 1)"/>',
               '<use id="b" xlink:href="#leaf" x="60" y="60" style="fill:#1155cc;opacity:.5" transform="scale(.8)"/>', "a,b,c", True),
    "layers": ('<g inkscape:groupmode="layer" id="low" transform="translate(8 4)" fill="#dd2211"><rect id="a" x="15" y="15" width="100" height="80"/>'
               '<g id="g" fill="url(#turned)"><path id="c" d="M60 30C90 0 170 20 160 70S80 130 70 100Z"/></g></g>',
               '<g inkscape:groupmode="layer" id="hi" transform="scale(1.1)" fill="#1155cc" fill-opacity=".7"><circle id="b" cx="110" cy="75" r="45"/></g>',
               "a,b,g", True),
}


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("--scene", choices=SCENES, action="append")
    parser.add_argument("--jobs", type=int, default=3)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)

    def run(tag, *command):
        env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()))
        env["PATH"] = str(args.dll_dir.resolve()) + os.pathsep + env["PATH"]
        for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
            folder = out / ("profile-" + tag) / key.lower()
            folder.mkdir(parents=True, exist_ok=True)
            env[key] = str(folder)
        p = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=60)
        assert not p.returncode, (command, p.stderr[-600:])
        return p.stderr.decode(errors="replace")

    def picture(tag, svg, routes):
        """The drawing on screen, and from the files that go to print."""
        shots = {}
        for route in routes:
            png = out / f"{svg.stem}-{route}.png"
            if route == "screen":
                run(tag, args.inkscape.resolve(), svg, "--export-filename=" + str(png), f"--export-width={W*4}", "--export-background=white")
            else:
                file = out / f"{svg.stem}.{route}"
                run(tag, args.inkscape.resolve(), svg, "--export-filename=" + str(file),
                    "--export-extension=org.inkscape.output." + {"pdf": "pdf.capypdf", "ai": "ai.native"}[route])
                run(tag, args.dll_dir.resolve() / "pdftoppm.exe", "-singlefile", "-png", "-scale-to-x", W*4, "-scale-to-y", H*4, file, png.with_suffix(""))
            shots[route] = np.asarray(Image.open(png).convert("RGB")).astype(int)
        return shots

    def scene(job):
        name, command = job
        behind, front, ids, ai = SCENES[name]
        tag = f"{name}-{command}"
        source, result = out / f"{tag}-source.svg", out / f"{tag}.svg"
        source.write_text(HEAD + DEFS + behind + front + "</svg>", encoding="utf-8")
        said = run(tag, args.inkscape.resolve(), source, "--export-filename=" + str(result), f"--actions=select-by-id:{ids};path-{command}")
        assert "made no changes" not in said, (tag, said)
        paths = [p for p in ET.parse(result).getroot().iter("{http://www.w3.org/2000/svg}path") if p.get("id") != "leaf"]
        assert len(paths) >= (1 if command == "crop" else 3), (tag, len(paths))
        if command == "crop":
            source = out / f"{tag}-clipped.svg"
            source.write_text(f'{HEAD}{DEFS}<clipPath id="cut">{front}</clipPath><g clip-path="url(#cut)">{behind}</g></svg>', encoding="utf-8")
            ai = ai and "<use" not in front # .ai files take one path as a clip
        routes = ["screen", "pdf"] + ["ai"] * ai
        before, after = picture(tag, source, routes), picture(tag, result, routes)
        report = []
        for route in routes:
            wrong = np.abs(before[route] - after[route]).max(axis=2)
            # A seam is one or two pixels wide. What is left after taking off a pixel all round is an area.
            seen = wrong > 6
            inner = seen[1:-1, 1:-1].copy()
            for dy in (0, 1, 2):
                for dx in (0, 1, 2):
                    inner &= seen[dy:dy + inner.shape[0], dx:dx + inner.shape[1]]
            report.append(f"{route} seam_px={seen.sum()} area_px={inner.sum()}")
            assert inner.sum() == 0, (tag, route, int(inner.sum()), int(wrong.max()))
            assert (before[route] < 250).any(axis=2).sum() > 10000, (tag, route, "nothing drawn")
        return f"PASS {tag}: {len(paths)} paths, " + ", ".join(report)

    jobs = [(name, command) for name in (args.scene or SCENES) for command in ("divide", "trim", "merge", "crop")
            if command != "crop" or name != "layers"] # its front shape is in a layer
    with ThreadPoolExecutor(args.jobs) as pool:
        for line in pool.map(scene, jobs):
            print(line, flush=True)


if __name__ == "__main__":
    main()

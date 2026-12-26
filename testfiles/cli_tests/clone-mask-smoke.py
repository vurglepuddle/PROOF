# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the same source mask in normal, stretched and scaled instances on screen and on paper."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output", "pdftocairo"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ["PATH"])
    for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
        env[key] = str(out / key.lower())
        Path(env[key]).mkdir()
    (Path(env["INKSCAPE_PROFILE_DIR"]) / "preferences.xml").write_text(
        '<inkscape><group id="options"><group id="transform" stroke="0"/></group></inkscape>', encoding="ascii")
    src = out / "rings.svg"
    src.write_text("""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
        xmlns:proof="urn:x-proof:document:1" width="480" height="340">
    <defs><mask id="hole" maskUnits="userSpaceOnUse">
    <path id="ring" fill="none" stroke="white" stroke-width="6" d="M20 20H80V80H20Z"/>
    </mask></defs>
    <path id="original" fill="black" stroke="none" d="M5 5H95V95H5Z" mask="url(#hole)"/>
    <use id="item" xlink:href="#original" y="110"/>
    <use id="scaled" xlink:href="#original" y="220" transform="scale(4 1)"
         proof:even-stroke="true" proof:mask-stroke-scale="1"/>
    <use id="sibling" xlink:href="#original" x="340" y="110"/>
    </svg>""", encoding="ascii")
    steps = ["select-by-id:item", "object-set-attribute:transform,matrix(4,0,0,1,0,0)", "select-clear", "export-area-page"]
    for name in ("canvas.png", "edited.svg", "page.pdf", "plain.svg"):
        if name == "plain.svg":
            steps.append("export-plain-svg")
        steps.extend([f"export-filename:{(out / name).as_posix()}", "export-do"])
    subprocess.run([args.inkscape.resolve(), src, "--actions=" + ";".join(steps)], env=env, cwd=out,
                   check=True, timeout=60)
    subprocess.run([args.pdftocairo.resolve(), "-singlefile", "-png", "-transp", "-r", "96",
                    out / "page.pdf", out / "paper"], env=env, cwd=out, check=True, timeout=30)
    for name in ("canvas", "paper"):
        image = Image.open(out / (name + ".png")).convert("RGBA")
        pens = []
        for x, y in ((20, 20), (80, 130), (80, 240), (360, 130)):
            vertical = sum(image.getpixel((x + i, y + 30))[3] for i in range(-15, 15)) / 255
            horizontal = sum(image.getpixel((x + 30, y + i))[3] for i in range(-15, 15)) / 255
            pens.extend([vertical, horizontal])
        print(name, pens)
        assert all(abs(a - b) < .15 for a, b in zip(pens, (6, 6, 6, 6, 12, 12, 6, 6))), pens
    assert "proof:mask-stroke-scale" not in (out / "plain.svg").read_text(encoding="utf-8")


if __name__ == "__main__":
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""A clone's Hairline should match an ordinary Hairline on screen and on the PDF page."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image
from pypdf import PdfReader
from pypdf.generic import ContentStream


def widths(pdf, obj, width=1):
    stack = []
    content = obj.get_contents() if hasattr(obj, "get_contents") else ContentStream(obj, pdf)
    for args, op in content.operations:
        if op == b"q":
            stack.append(width)
        elif op == b"Q":
            width = stack.pop()
        elif op == b"w":
            width = float(args[0])
        elif op == b"Do":
            form = obj["/Resources"]["/XObject"][args[0]]
            if form["/Subtype"] == "/Form":
                yield from widths(pdf, form, width)
        elif op in (b"S", b"s", b"B"):
            yield width


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ["PATH"])
    for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
        env[key] = str(out / key.lower())
        Path(env[key]).mkdir()
    src = out / "line.svg"
    src.write_text("""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="180" height="120">
<path id="ink" d="M10,15 H170" stroke="black" stroke-width="8"/>
<use xlink:href="#ink" y="30" style="stroke-width:1;vector-effect:non-scaling-stroke;-inkscape-stroke:hairline"/>
<path d="M10,75 H170" style="stroke:black;stroke-width:1;vector-effect:non-scaling-stroke;-inkscape-stroke:hairline"/>
<use xlink:href="#ink" y="90"/>
</svg>""", encoding="ascii")
    for ext in ("png", "pdf"):
        subprocess.run([args.inkscape.resolve(), src, "--export-dpi=192", f"--export-filename={src.with_suffix('.' + ext)}"],
                       env=env, cwd=out, check=True, timeout=60)
    image = Image.open(src.with_suffix(".png")).convert("RGBA")
    pixels = [sum(image.getpixel((120, 2 * y + i))[3] for i in range(-15, 15)) / 255 for y in (15, 45, 75, 105)]
    pdf = PdfReader(src.with_suffix(".pdf"))
    # The four paths differ only by translation. PDF retains the usual SVG
    # fallback width for a Hairline, unlike the single device pixel on screen.
    pens = list(widths(pdf, pdf.pages[0]))
    assert all(abs(a - b) < .02 for a, b in zip(pixels, (16, 1, 1, 16))), pixels
    assert pens == [8, 1, 1, 8], pens
    print("PASS clone hairline on screen and in PDF")


if __name__ == "__main__":
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare a clipPath transform with the same transform on the child and with no transform."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops


# Each owner is (8, 8) to (104, 56). Its clipping rectangle has a translation
# of its own. Move the definition's transform onto the child by hand for the
# second column. The third omits it. All edges lie on whole pixels at 96 dpi.
ROWS = (
    ("userSpaceOnUse", 'x="4" y="6" width="12" height="18"',
     "matrix(2 0 0 1 34 6)", "translate(6 6)", "matrix(2 0 0 1 46 12)",
     (54, 18, 78, 36), (10, 12, 22, 30)),
    ("objectBoundingBox", 'x=".0625" y=".125" width=".125" height=".375"',
     "matrix(2 0 0 1 .25 .125)", "translate(.0625 .125)", "matrix(2 0 0 1 .375 .25)",
     (56, 26, 80, 44), (20, 20, 32, 38)),
)
WIDTH, HEIGHT = 112, 64
INKSCAPE = "http://www.inkscape.org/namespaces/inkscape"
SVG = "{http://www.w3.org/2000/svg}"
NATIVE = "--export-extension=org.inkscape.output.ai.native"


def scene(rows=ROWS):
    defs, items = [], []
    for row, (units, rect, definition, child, combined, _, _) in enumerate(rows):
        for col, (outer, inner) in enumerate(((definition, child), (None, combined), (None, child))):
            key = f"clip{row}{col}"
            transform = f' transform="{outer}"' if outer else ""
            defs.append(f'<clipPath id="{key}" clipPathUnits="{units}"{transform}>'
                        f'<rect {rect} transform="{inner}" inkscape:label="{key} geometry"/></clipPath>')
            items.append(f'<g transform="translate({col * WIDTH} {row * HEIGHT})">'
                         f'<rect x="8" y="8" width="96" height="48" clip-path="url(#{key})"/></g>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="{INKSCAPE}" '
            f'width="{3 * WIDTH}" height="{len(rows) * HEIGHT}">'
            f'<defs>{"".join(defs)}</defs>{"".join(items)}</svg>')


def native_cases(exe, env, out):
    def run(label, *command):
        result = subprocess.run([exe, *command], env=env, cwd=out, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=90)
        log = result.stdout + result.stderr
        (out / (label + ".log")).write_bytes(log)
        return result.returncode, log

    (out / "user.svg").write_text(scene(ROWS[:1]), encoding="ascii")
    code, log = run("save", "user.svg", NATIVE, "--export-filename=user.ai")
    if code or not (out / "user.ai").is_file():
        raise AssertionError(("native save", code, log[-500:]))
    code, log = run("reopen", "user.ai",
                    "--actions=export-area-page;export-filename:reopened.svg;export-do;"
                    "export-filename:native.png;export-do")
    if code or b"opens from its PDF page" in log:
        raise AssertionError(("native reopen", code, log[-500:]))
    # The Illustrator records preserve the names of the clipping paths.
    # The PDF rendering alone could give us correct pixels without those paths.
    root = ET.parse(out / "reopened.svg").getroot()
    names = {path.get(f"{{{INKSCAPE}}}label") for clip in root.iter(SVG + "clipPath")
             for path in clip.findall(SVG + "path")}
    if not {f"clip0{i} geometry" for i in range(3)} <= names:
        raise AssertionError(("missing native clipping paths", names))

    (out / "bbox.svg").write_text(scene(ROWS[1:]), encoding="ascii")
    code, log = run("refuse", "bbox.svg", NATIVE, "--export-filename=bbox.ai")
    if not code or b"clipping paths other than one path" not in log or (out / "bbox.ai").exists():
        raise AssertionError(("objectBoundingBox must still be refused", code, log[-500:]))
    print("PASS native clipping path names and objectBoundingBox refusal")


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output", "pdftocairo"):
        parser.add_argument("--" + arg, required=True, type=Path)
    parser.add_argument("--native", action="store_true", help="also check native AI reopen and refusal")
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ["PATH"])
    for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
        env[key] = str(out / key.lower())
        Path(env[key]).mkdir()
    src = out / "clips.svg"
    src.write_text(scene(), encoding="ascii")
    exe = args.inkscape.resolve()
    subprocess.run([exe, src, "--actions=export-area-page;export-filename:canvas.png;export-do;"
                    "export-filename:page.pdf;export-do;export-plain-svg;export-filename:saved.svg;export-do"],
                   env=env, cwd=out, check=True, timeout=60)
    subprocess.run([exe, "saved.svg", "--export-filename=reload.png"],
                   env=env, cwd=out, check=True, timeout=60)
    subprocess.run([args.pdftocairo.resolve(), "-singlefile", "-png", "-transp", "-r", "96", "page.pdf", "paper"],
                   env=env, cwd=out, check=True, timeout=30)
    outputs = {"canvas": ROWS, "paper": ROWS, "reload": ROWS}
    if args.native:
        native_cases(exe, env, out)
        outputs["native"] = ROWS[:1]
    failures = []
    for name, rows in outputs.items():
        with Image.open(out / (name + ".png")) as image:
            alpha = image.convert("RGBA").getchannel("A").point(lambda x: 255 if x >= 128 else 0)
        if alpha.size != (3 * WIDTH, len(rows) * HEIGHT):
            raise AssertionError((name, alpha.size))
        for row, (units, *_, transformed, omitted) in enumerate(rows):
            for col, label in enumerate(("definition", "child", "omitted")):
                x, y = col * WIDTH, row * HEIGHT
                actual = alpha.crop((x, y, x + WIDTH, y + HEIGHT))
                expected = Image.new("L", actual.size)
                expected.paste(255, transformed if col < 2 else omitted)
                print(name, units, label, actual.getbbox())
                if ImageChops.difference(actual, expected).getbbox():
                    failures.append((name, units, label, actual.getbbox(), expected.getbbox()))
    if failures:
        raise AssertionError(failures)
    print("PASS clipPath transforms:", ", ".join(outputs))


if __name__ == "__main__":
    main()

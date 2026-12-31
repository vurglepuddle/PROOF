"""Placed PDF pages (linked .pdf and .ai), on the canvas and in the exported PDF (requires Pillow
and pypdf).

Six small PDFs are written here. They include process and spot colours, text, pictures,
three turns with an offset crop and three sets of same-named layers with distinct visibility.
A drawing links to them, placing several pages twice. The built editor exports it as PDF
2.0 and PDF 1.7 (both use a cross-reference stream). The page must go into
the PDF as it is: the spot ink by its name, the numbers and the picture's samples unchanged, the
font kept and shared across the pages, one form per repeated page, and no stand-in left (see
src/extension/internal/pdfoutput/placed-pages.h). The file must read strictly and draw without
complaint, and the printed page and the canvas must show each page where it is placed.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess

from PIL import Image
from pypdf import PdfReader

SPOT_CONTENT = b"/CS0 cs 1 scn 0 0 100 100 re f 0 0 1 0 k 100 0 100 50 re f BT /F1 20 Tf 110 70 Td (PROOF) Tj ET"
LAYER_NOTICE = b"A linked PDF retains layers"
PICTURE = bytes([0, 0, 0, 255, 255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0])  # black, cyan / magenta, yellow
PAGE_TWO_CONTENT = b"q 100 0 0 100 10 20 cm /Im2 Do Q"


def pdf(objects, root=1):
    """A PDF of `objects` ({number: body}), its cross-references a table."""
    out = b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n"
    offsets = {}
    for n in sorted(objects):
        offsets[n] = len(out)
        out += f"{n} 0 obj\n".encode() + objects[n] + b"\nendobj\n"
    size = max(objects) + 1
    xref = len(out)
    out += f"xref\n0 {size}\n0000000000 65535 f \n".encode()
    for n in range(1, size):
        out += (f"{offsets[n]:010d} 00000 n \n" if n in offsets else "0000000000 65535 f \n").encode()
    out += f"trailer\n<< /Size {size} /Root {root} 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
    return out


def stream(data, extra=b""):
    return b"<< /Length " + str(len(data)).encode() + extra + b" >>\nstream\n" + data + b"\nendstream"


def spot_pdf():
    # Numbered with gaps and high, as real files are, to check the renumbering.
    return pdf({
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Resources 40 0 R /Contents 50 0 R >>",
        4: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 140] /CropBox [10 20 110 120] "
           b"/Resources 41 0 R /Contents 51 0 R /Group << /S /Transparency /CS /DeviceCMYK >> >>",
        40: b"<< /ColorSpace << /CS0 [/Separation /SpotOrange /DeviceCMYK 61 0 R] >> /Font << /F1 70 0 R >> >>",
        41: b"<< /XObject << /Im2 80 0 R >> /Font << /F1 70 0 R >> >>",
        50: stream(SPOT_CONTENT),
        51: stream(PAGE_TWO_CONTENT),
        61: b"<< /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 [0 0.6 1 0] /N 1 >>",
        70: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
        80: stream(PICTURE, b" /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceCMYK "
                           b"/BitsPerComponent 8"),
    })


# A black mark in the bottom left distinguishes rotations from reflections.
# Cyan outside the crop should never show through a letterbox.
TURNED_CONTENT = (b"1 0 0 0 k 0 0 230 140 re f /Turn cs 1 scn 10 20 100 100 re f "
                  b"0 0 1 0 k 110 20 100 100 re f 0 0 0 1 k 10 20 40 20 re f")


def turned_pdf():
    # An inherited turn and crop, a page override and a negative quarter turn.
    return pdf({
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 /MediaBox [0 0 230 140] "
           b"/CropBox [10 20 210 120] /Rotate 90 /Resources 6 0 R >>",
        3: b"<< /Type /Page /Parent 2 0 R /Contents 7 0 R >>",
        4: b"<< /Type /Page /Parent 2 0 R /Rotate 180 /Contents 7 0 R >>",
        5: b"<< /Type /Page /Parent 2 0 R /Rotate -90 /Contents 7 0 R >>",
        6: b"<< /ColorSpace << /Turn [/Separation /TurnedOrange /DeviceCMYK 8 0 R] >> >>",
        7: stream(TURNED_CONTENT),
        8: b"<< /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 [0 0.6 1 0] /N 1 >>",
    })


def layers_pdf(reverse=False, print_rule=False):
    # Groups with identical names and opposite visibility in separate files.
    # The third is listed in the source catalog, but unused on the page.
    state = b"/BaseState /ON /OFF [10 0 R]" if reverse else b"/BaseState /OFF /ON [10 0 R]"
    usage = b""
    # These are resource names, not the page-tree parent or an associated file.
    overlay = b"/AF" if reverse else b"/Parent"
    if reverse:
        state += b" /RBGroups [[10 0 R 11 0 R 12 0 R] [10 0 R 12 0 R]]"
    elif not print_rule:
        state += b" /Locked [11 0 R 12 0 R]"
    if print_rule:
        state = (b"/BaseState /ON /AS [<< /Event /Print /Category [/Print] /OCGs [11 0 R 12 0 R] >> "
                 b"<< /Event /View /Category [/View] /OCGs [12 0 R] >>]")
        usage = b" /Usage << /Print << /PrintState /OFF >> /View << /ViewState /ON >> >>"
    return pdf({
        1: b"<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [10 0 R 11 0 R 12 0 R] "
           b"/D << " + state + b" /Order [[(Inside) 10 0 R [11 0 R 12 0 R]]] >> >> >>",
        2: b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 50] /Contents 4 0 R "
           b"/Resources << /Properties 9 0 R >> >>",
        4: stream(b"/OC /Base BDC 1 0 0 0 k 0 0 100 50 re f EMC "
                  b"/OC " + overlay + b" BDC 0 0 0 1 k 0 0 100 50 re f EMC"),
        9: b"<< /Base 10 0 R " + overlay + b" 11 0 R >>",
        10: b"<< /Type /OCG /Name (Cyan base) >>",
        11: b"<< /Type /OCG /Name (Overlay)" + usage + b" >>",
        12: b"<< /Type /OCG /Name (Unused) >>",
    })


def membership_pdf(depth=1):
    # Every group starts ON. The AllOff expression still hides the overlay.
    order = b"[" * depth + b"10 0 R" + b"]" * depth
    return pdf({
        1: b"<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [10 0 R] "
           b"/D << /BaseState /ON /Order " + order + b" >> >> >>",
        2: b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 50] /Contents 4 0 R "
           b"/Resources << /Properties << /Base 10 0 R /Cover << /Type /OCMD "
           b"/OCGs [10 0 R] /P /AllOff >> >> >> >>",
        4: stream(b"/OC /Base BDC 1 0 0 0 k 0 0 100 50 re f EMC "
                  b"/OC /Cover BDC 0 0 0 1 k 0 0 100 50 re f EMC"),
        10: b"<< /Type /OCG /Name (Base) >>",
    })


def picture_pdf():
    return pdf({
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im1 8 0 R >> >> "
           b"/Contents 4 0 R >>",
        4: stream(b"q 100 0 0 100 0 0 cm /Im1 Do Q"),
        8: stream(PICTURE, b" /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceCMYK "
                           b"/BitsPerComponent 8"),
    })


def forms(reader):
    """Every form in the file's pages, once."""
    seen, out = set(), []

    def walk(res, depth=0):
        if not res:
            return
        res = res.get_object()
        for _, ref in (res.get("/XObject") or {}).items():
            o = ref.get_object()
            key = getattr(ref, "idnum", id(o))
            if key in seen:
                continue
            seen.add(key)
            if o.get("/Subtype") == "/Form" and depth < 12:
                out.append(o)
                walk(o.get("/Resources"), depth + 1)

    for page in reader.pages:
        walk(page.get("/Resources"))
    return out


def images(reader):
    found = []
    for form in forms(reader) + [p for p in reader.pages]:
        res = form.get("/Resources")
        res = res.get_object() if res else {}
        for _, ref in (res.get("/XObject") or {}).items():
            o = ref.get_object()
            if o.get("/Subtype") == "/Image":
                found.append(o)
    return found


def native_control(out, exe, check, run):
    """Independent native records and PDF reference pixels for a selected page."""
    path = str((out / 'spot.pdf').resolve()).replace('\\', '\\\\').replace('(', '\\(').replace(')', '\\)')
    native = (
        '%!PS-Adobe-3.0\n%%BoundingBox: 0 0 200 100\n%AI3_Cropmarks: 0 0 200 100\n'
        '%AI5_RulerUnits: 1\n%AI9_ColorModel: 1\n%%EndComments\n%%BeginSetup\n%%EndSetup\n'
        '%AI5_BeginLayer\n1 1 1 1 0 0 0 0 79 128 255 0 50 0 Lb\n(Artwork) Ln\n0 A 0 Xw\n'
        '%AI5_BeginPlace\n%%FileType: 1\n[1 0 0 -1 0 100] 50 0 150 100 4 4 0\n('
        + path + ')`\n%%IncludeFile:' + path + '\n~\n%AI5_EndPlace\n'
        '%_/ArtDictionary :\n%_2 /Int (AI11 PlacedPDFPageIndex) ,\n'
        '%_3 /Int (AI11 PlacedPDFCropTo) ,\n%_;\n9 () XW\nLB\n%AI5_EndLayer--\n'
        '%%PageTrailer\nshowpage\n%%EOF\n').encode('utf-8')
    source = out / 'selected-page.ai'
    source.write_bytes(pdf({
        1: b'<< /Type /Catalog /Pages 2 0 R >>',
        2: b'<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
        3: b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] '
           b'/Resources << /XObject << /Im1 80 0 R >> >> /Contents 4 0 R '
           b'/PieceInfo << /Illustrator << /Private 5 0 R >> >> >>',
        4: stream(b'q 100 0 0 100 50 0 cm /Im1 Do Q'),
        5: b'<< /AIPrivateData1 6 0 R /NumBlock 1 /ContainerVersion 11 /CreatorVersion 16 /RoundtripVersion 16 >>',
        6: stream(native),
        80: stream(PICTURE, b' /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceCMYK '
                           b'/BitsPerComponent 8'),
    }))
    svg = out / 'selected-native.svg'
    p = run('native-import', [exe, source, f'--export-filename={svg}'])
    check('native AI: page 2 passes the PDF comparison', p.returncode == 0 and svg.is_file() and
          b'opens from its PDF page' not in p.stderr)
    if not svg.is_file():
        return
    check('native AI: SVG retains selected page', 'proof:pdf-page="2"' in svg.read_text(encoding='utf-8'))
    target = out / 'selected-native.pdf'
    p = run('native-print', [exe, svg, f'--export-filename={target}'])
    check('native AI: saved SVG exports PDF', p.returncode == 0 and target.is_file() and
          LAYER_NOTICE not in p.stderr + p.stdout)
    if target.is_file():
        found = [f for f in forms(PdfReader(target, strict=True)) if f.get_data() == PAGE_TWO_CONTENT]
        check('native AI: original page 2 vectors retained', len(found) == 1 and
              [float(v) for v in found[0]['/BBox']] == [10, 20, 110, 120])
    canvas = out / 'selected-native.png'
    run('native-canvas', [exe, svg, f'--export-filename={canvas}', '--export-width=200', '--export-height=100',
                          '--export-background=white', '--export-background-opacity=1'])
    check('native AI: saved SVG draws', canvas.is_file())
    if canvas.is_file():
        shown = Image.open(canvas).convert('RGB')
        check('native AI: page 2 black in position', max(shown.getpixel((75, 25))) < 80)
        r, g, b = shown.getpixel((125, 25))
        check('native AI: page 2 cyan in position', r < 90 and g > 120 and b > 180)


def report(out, checks):
    result = dict(checks=checks, passed=all(c['passed'] for c in checks))
    (out / 'report.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(f'{sum(c["passed"] for c in checks)}/{len(checks)} checks passed. {out / "report.json"}', flush=True)
    raise SystemExit(0 if result['passed'] else 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--inkscape", required=True, type=Path)
    ap.add_argument("--dll-dir", type=Path)
    ap.add_argument("--data-dir", type=Path)
    ap.add_argument("--pdftoppm", required=True, type=Path)
    ap.add_argument("--gs", type=Path, help="Compare the layers as viewed and as printed by Ghostscript")
    ap.add_argument("--output", required=True, type=Path)
    ap.add_argument("--native-only", action="store_true", help="Only the independent native-AI page-2 control")
    args = ap.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG="C", LC_ALL="C")
    if args.dll_dir:
        env["PATH"] = str(args.dll_dir.resolve()) + os.pathsep + env["PATH"]
    if args.data_dir:
        env["INKSCAPE_DATADIR"] = str(args.data_dir.resolve())
    for var in ("INKSCAPE_PROFILE_DIR", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME"):
        p = out / var.lower()
        p.mkdir()
        env[var] = str(p)
    exe = str(args.inkscape.resolve())
    checks = []

    def check(name, condition, detail=""):
        checks.append(dict(name=name, passed=bool(condition), detail=detail))
        print(("PASS " if condition else "FAIL ") + name + ((" (" + detail + ")") if detail and not condition else ""), flush=True)

    def run(label, command):
        r = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=240)
        (out / (label + ".log")).write_bytes(r.stdout + r.stderr)
        return r

    (out / "spot.pdf").write_bytes(spot_pdf())
    (out / "picture.pdf").write_bytes(picture_pdf())
    if args.native_only:
        native_control(out, exe, check, run)
        report(out, checks)
    (out / "turned.pdf").write_bytes(turned_pdf())
    (out / "layers.pdf").write_bytes(layers_pdf())
    (out / "reverse.pdf").write_bytes(layers_pdf(reverse=True))
    (out / "screen-only.pdf").write_bytes(layers_pdf(print_rule=True))
    svg = out / "placed.svg"
    image = '<image preserveAspectRatio="none" '
    svg.write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
        'xmlns:proof="urn:x-proof:document:1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
        'width="900" height="300" viewBox="0 0 900 300">'
        + image + 'x="0" y="0" width="200" height="100" xlink:href="spot.pdf"/>'
        + image + 'x="0" y="150" width="100" height="50" xlink:href="spot.pdf"/>'
        + image + 'x="250" y="0" width="100" height="100" xlink:href="picture.pdf"/>'
        + image + 'x="250" y="150" width="100" height="100" proof:pdf-page="2" xlink:href="spot.pdf"/>'
        + image + 'x="125" y="150" width="50" height="50" proof:pdf-page="2" xlink:href="spot.pdf"/>'
        + '<image x="400" y="0" width="150" height="200" xlink:href="turned.pdf"/>'
        + image + 'x="440" y="200" width="50" height="100" xlink:href="turned.pdf"/>'
        + image + 'x="570" y="0" width="100" height="200" proof:pdf-page="3" xlink:href="turned.pdf"/>'
        + image + 'x="690" y="0" width="200" height="100" proof:pdf-page="2" xlink:href="turned.pdf"/>'
        + '<g inkscape:groupmode="layer" inkscape:label="Host">'
        + image + 'x="570" y="240" width="100" height="50" xlink:href="layers.pdf"/>'
        + image + 'x="680" y="240" width="100" height="50" xlink:href="layers.pdf"/>'
        + image + 'x="790" y="240" width="100" height="50" xlink:href="reverse.pdf"/>'
        + image + 'x="790" y="150" width="100" height="50" xlink:href="screen-only.pdf"/>'
        + "</g></svg>", encoding="utf-8")

    # Where each page shows, in the drawing's units, and what it shows there.
    spots = [("the spot ink", (50, 50), "orange"), ("the CMYK yellow", (150, 75), "yellow"),
             ("the second placement", (25, 175), "orange"), ("the picture's black", (275, 25), "black"),
             ("the picture's cyan", (325, 25), "cyan"), ("nothing placed", (375, 250), "white"),
             ("page 2 black", (275, 175), "black"), ("page 2 cyan", (325, 175), "cyan"),
             ("page 2 repeated", (137, 162), "black"),
             ("90 top", (475, 50), "orange"), ("90 bottom", (475, 150), "yellow"),
             ("90 mark", (435, 16), "black"), ("90 margin", (415, 40), "white"),
             ("90 repeat", (465, 223), "orange"), ("90 repeat bottom", (465, 276), "yellow"),
             ("270 top", (620, 50), "yellow"), ("270 bottom", (620, 150), "orange"),
             ("270 mark", (660, 180), "black"), ("180 left", (740, 50), "yellow"),
             ("180 right", (840, 50), "orange"), ("180 mark", (870, 10), "black"),
             ("hidden overlay", (620, 265), "cyan"), ("repeated hidden overlay", (730, 265), "cyan"),
             ("visible overlay", (840, 265), "black"), ("screen-only overlay", (840, 175), "black")]

    def looks(rgb, what):
        r, g, b = rgb
        return {"orange": r > 200 and 70 < g < 210 and b < 90, "yellow": r > 200 and g > 200 and b < 90,
                "black": max(rgb) < 80, "cyan": r < 90 and g > 120 and b > 180, "white": min(rgb) > 240}[what]

    for version in ("2.0", "1.7"):
        name = f"PDF {version}"
        target = out / f"placed-{version}.pdf"
        r = run(f"export-{version}", [exe, svg, f"--export-filename={target}", f"--export-pdf-version={version}"])
        check(f"{name}: exported", r.returncode == 0 and target.is_file() and target.stat().st_size > 100, f"exit {r.returncode}")
        check(f"{name}: one notice for retained conditional content", (r.stdout + r.stderr).count(LAYER_NOTICE) == 1)
        if not target.is_file():
            continue
        try:
            reader = PdfReader(str(target), strict=True)
            all_forms = forms(reader)
            check(f"{name}: reads strictly", True)
        except Exception as e:
            check(f"{name}: reads strictly", False, str(e))
            continue
        spot_forms = [f for f in all_forms if SPOT_CONTENT[:20] in f.get_data()]
        check(f"{name}: one form for the file placed twice", len(spot_forms) == 1, str(len(spot_forms)))
        if spot_forms:
            form = spot_forms[0]
            data = form.get_data()
            check(f"{name}: the page's content as it is", SPOT_CONTENT in data)
            res = form["/Resources"].get_object()
            cs = res["/ColorSpace"]["/CS0"].get_object()
            check(f"{name}: the spot ink by its name", str(cs[0]) == "/Separation" and str(cs[1]) == "/SpotOrange", str(cs))
            fn = cs[3].get_object()
            check(f"{name}: the spot ink's CMYK", [float(v) for v in fn["/C1"]] == [0, 0.6, 1, 0], str(fn.get("/C1")))
            font = res["/Font"]["/F1"].get_object()
            check(f"{name}: its font", font.get("/BaseFont") == "/Helvetica", str(font.get("/BaseFont")))
            check(f"{name}: the page's box", [float(v) for v in form["/BBox"]] == [0, 0, 200, 100], str(form["/BBox"]))
        pictures = [i for i in images(reader) if i.get("/Width") == 2 and i.get("/Height") == 2]
        check(f"{name}: the pictures' samples as they are", len(pictures) == 2 and all(i.get_data() == PICTURE
              and i.get("/ColorSpace") == "/DeviceCMYK" for i in pictures), str(len(pictures)))
        second_forms = [f for f in all_forms if PAGE_TWO_CONTENT in f.get_data()]
        check(f"{name}: one form for page 2 placed twice", len(second_forms) == 1, str(len(second_forms)))
        if second_forms:
            form = second_forms[0]
            check(f"{name}: page 2's own crop", [float(v) for v in form["/BBox"]] == [10, 20, 110, 120])
            check(f"{name}: page 2's transparency group", form["/Group"]["/CS"] == "/DeviceCMYK")
            check(f"{name}: shared font copied once", spot_forms and
                  form["/Resources"]["/Font"].raw_get("/F1") == spot_forms[0]["/Resources"]["/Font"].raw_get("/F1"))
        turned = [f for f in all_forms if TURNED_CONTENT in f.get_data()]
        check(f"{name}: three turned forms for four placements", len(turned) == 3, str(len(turned)))
        check(f"{name}: turned pages keep their crop", len(turned) == 3 and all(
              list(form["/BBox"]) == [10, 20, 210, 120] for form in turned))
        check(f"{name}: turned pages retain the named spot", len(turned) == 3 and all(
              list(form["/Resources"]["/ColorSpace"]["/Turn"][:2]) == ["/Separation", "/TurnedOrange"]
              for form in turned))
        # Resolve the Form references as well as the names. Combining the
        # two sets of switches by name would make one placement change colour.
        properties = reader.trailer["/Root"].get("/OCProperties")
        props = properties.get_object() if properties else {}
        names = {ref.idnum: str(ref.get_object()["/Name"]) for ref in props.get("/OCGs", [])}
        hidden = {ref.idnum for ref in props.get("/D", {}).get("/OFF", [])}
        check(f"{name}: host and six linked switches, no unused group", sorted(names.values()) ==
              ["Cyan base"] * 3 + ["Host"] + ["Overlay"] * 3, str(names))
        check(f"{name}: host stays on", "Host" in names.values() and all(names.get(n) != "Host" for n in hidden))
        states, screen_only, radio_pairs, locked = [], set(), [], set()
        for form in all_forms:
            if b"/OC /Base BDC" in form.get_data():
                groups = form["/Resources"]["/Properties"]
                key = "/AF" if "/AF" in groups else "/Parent"
                base, cover = groups.raw_get("/Base").idnum, groups.raw_get(key).idnum
                states.append((names.get(base), names.get(cover), base in hidden, cover in hidden))
                if cover in hidden:
                    locked.add(cover)
                if base in hidden:
                    radio_pairs.append({base, cover})
                if "/Usage" in groups[key]:
                    screen_only.add(cover)
        check(f"{name}: same-named layers stay independent across files", len(hidden) == 2 and len(states) == 3 and
              set(states) == {("Cyan base", "Overlay", False, True), ("Cyan base", "Overlay", True, False),
                              ("Cyan base", "Overlay", False, False)}, str(states))
        defaults = props.get("/D", {})
        order = [r.idnum for r in defaults.get("/Order", [])]
        check(f"{name}: host comes first, then listed groups in source order",
              len(order) == len(set(order)) == 7 and [names.get(n) for n in order] ==
              ["Host"] + ["Cyan base", "Overlay"] * 3)
        check(f"{name}: locked switch belongs to the original file",
              len(locked) == 1 and {r.idnum for r in defaults.get("/Locked", [])} == locked)
        check(f"{name}: only the surviving mutually exclusive pair",
              len(radio_pairs) == 1 and [{r.idnum for r in row} for row in defaults.get("/RBGroups", [])] == radio_pairs)
        rules = defaults.get("/AS", [])
        check(f"{name}: only the placed screen-only overlay has a print rule",
              len(rules) == 1 and rules[0]["/Event"] == "/Print" and list(rules[0]["/Category"]) == ["/Print"] and
              len(screen_only) == 1 and {r.idnum for r in rules[0]["/OCGs"]} == screen_only)
        check(f"{name}: no stand-in left", all(b"/PROOFStandIn" not in f.get_data() for f in all_forms))
        raw = target.read_bytes()
        check(f"{name}: an update appended", raw.count(b"startxref") == 2 and raw.rstrip().endswith(b"%%EOF"))
        stem = out / f"printed-{version.replace('.', '')}"
        r = run(f"printed-{version}", [args.pdftoppm.resolve(), "-r", "72", "-singlefile", "-png", target, stem])
        # Poppler says which fonts of its own it lacks on the machine, for every file: not this one's.
        complaints = " | ".join(line for line in (r.stdout + r.stderr).decode("utf-8", "replace").splitlines()
                                if line.strip() and "No display font for" not in line)
        check(f"{name}: drawn without complaint", r.returncode == 0 and not complaints, complaints[:200])
        printed = Image.open(stem.with_suffix(".png")).convert("RGB")
        for label, (x, y), what in spots:
            # 96 drawing units to the inch, 72 points.
            rgb = printed.getpixel((int(x * 0.75), int(y * 0.75)))
            check(f"{name}: printed: {label}", looks(rgb, what), str(rgb))

        if args.gs:
            for mode in ("true", "false"):
                label = f"gs-{version}-printed-{mode}"
                gs_png = out / (label + ".png")
                r = run(label, [args.gs.resolve(), "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-sDEVICE=png16m",
                                "-r96", f"-dPrinted={mode}", f"-sOutputFile={gs_png}", target])
                pixels = Image.open(gs_png).convert("RGB") if r.returncode == 0 and gs_png.is_file() else None
                wanted = "cyan" if mode == "true" else "black"
                check(f"{name}: Ghostscript printed={mode}, only the screen-only overlay changes",
                      pixels is not None and looks(pixels.getpixel((840, 175)), wanted) and
                      looks(pixels.getpixel((620, 265)), "cyan") and looks(pixels.getpixel((840, 265)), "black"))

    canvas = out / "canvas.png"
    run("canvas", [exe, svg, f"--export-filename={canvas}", "--export-background=white", "--export-background-opacity=1"])
    check("canvas: exported", canvas.is_file())
    if canvas.is_file():
        shown = Image.open(canvas).convert("RGB")
        for label, (x, y), what in spots:
            rgb = shown.getpixel((x, y))
            check(f"canvas: {label}", looks(rgb, what), str(rgb))

    # Save/reopen must retain the selected page; a missing one is named.
    saved = out / "saved.svg"
    run("save", [exe, svg, f"--export-filename={saved}"])
    reopened = out / "reopened.png"
    run("reopen", [exe, saved, f"--export-filename={reopened}", "--export-background=white",
                   "--export-background-opacity=1"])
    check("SVG reopen: same selected pages", reopened.is_file() and canvas.is_file() and
          Image.open(reopened).tobytes() == Image.open(canvas).tobytes())
    invalid = out / "invalid.svg"
    bad = svg.read_text(encoding="utf-8").replace('proof:pdf-page="2"', 'proof:pdf-page="3"', 1)
    invalid.write_text(bad.replace('proof:pdf-page="2"', 'proof:pdf-page="0"', 1), encoding="utf-8")
    failed = out / "invalid.pdf"
    r = run("invalid-page", [exe, invalid, f"--export-filename={failed}"])
    # The linked file exists. Report the unavailable page and the invalid number separately.
    said = "".join(part if isinstance(part, str) else part.decode("utf-8", "replace") for part in (r.stdout or "", r.stderr or ""))
    check("missing selected page: export names it", r.returncode == 0 and "Could not read page 3" in said, said[-300:])
    check("invalid page: export names it", "invalid page number" in said, said[-300:])
    stem = out / "omissions"
    r = run("check-omissions", [args.pdftoppm.resolve(), "-r", "96", "-singlefile", "-png", failed, stem])
    omitted = Image.open(stem.with_suffix(".png")).convert("RGB") if r.returncode == 0 else None
    check("bad selections: no substitution of page 1", omitted is not None and
          all(looks(omitted.getpixel(point), "white") for point in ((275, 175), (137, 162))))

    # Disabling layer switches must not reveal an overlay. Use a private
    # profile for this last export. The source document stays the same.
    profile = out / "without-switches-profile"
    profile.mkdir()
    env["INKSCAPE_PROFILE_DIR"] = str(profile)
    (profile / "preferences.xml").write_text(
        '<inkscape><group id="extensions" org.inkscape.output.pdf.capypdf.preserveLayers="false"/></inkscape>',
        encoding="utf-8")
    target = out / "without-switches.pdf"
    r = run("without-switches", [exe, svg, f"--export-filename={target}", "--export-pdf-version=1.7"])
    check("layer switches off: exported", r.returncode == 0 and target.is_file())
    check("layer switches off: one notice for retained content", (r.stdout + r.stderr).count(LAYER_NOTICE) == 1)
    if target.is_file():
        properties = PdfReader(str(target), strict=True).trailer["/Root"]["/OCProperties"]
        defaults = properties["/D"]
        check("layer switches off: no host layer or listed switches", len(properties["/OCGs"]) == 6 and
              "/Order" in defaults and not defaults["/Order"])
        check("layer switches off: hidden groups and print rule retained",
              len(defaults.get("/OFF", [])) == 2 and len(defaults.get("/AS", [])) == 1)
        stem = out / "without-switches"
        r = run("without-switches-view", [args.pdftoppm.resolve(), "-r", "96", "-singlefile", "-png", target, stem])
        shown = Image.open(stem.with_suffix(".png")).convert("RGB") if r.returncode == 0 else None
        check("layer switches off: no visible change", shown is not None and
              all(looks(shown.getpixel(point), colour) for _, point, colour in spots))
    env["INKSCAPE_PROFILE_DIR"] = str(out / "inkscape_profile_dir")

    def membership(label, depth):
        (out / (label + ".pdf")).write_bytes(membership_pdf(depth))
        source = out / (label + ".svg")
        source.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
                          'width="100" height="50"><image width="100" height="50" xlink:href="' + label +
                          '.pdf"/></svg>', encoding="utf-8")
        target = out / (label + "-out.pdf")
        return target, run(label, [exe, source, f"--export-filename={target}"])

    target, r = membership("membership", 1)
    check("membership: one notice even with all switches on", r.returncode == 0 and target.is_file() and
          (r.stdout + r.stderr).count(LAYER_NOTICE) == 1)
    stem = out / "membership-view"
    r = run("membership-view", [args.pdftoppm.resolve(), "-r", "96", "-singlefile", "-png", target, stem])
    check("membership: AllOff overlay stays hidden", r.returncode == 0 and
          looks(Image.open(stem.with_suffix(".png")).convert("RGB").getpixel((25, 20)), "cyan"))
    target, r = membership("deep-order", 35)
    check("excessive layer nesting: no partial PDF", r.returncode != 0 and not target.exists() and
          b"deeply nested layer settings" in r.stdout + r.stderr)

    native_control(out, exe, check, run)
    report(out, checks)


if __name__ == "__main__":
    main()

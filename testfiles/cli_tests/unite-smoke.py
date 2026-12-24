# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic CLI Union, Difference, Minus Back, Intersection and Exclusion, retained paint, PDF and editable native round trips."""
import argparse
import math
import os
from pathlib import Path
import re
import subprocess
import time
import xml.etree.ElementTree as ET

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from pypdf import PdfReader
from shapely import Polygon, STRtree, box, linestrings, union_all
from shapely.geometry import Point

W, H = 220, 160
SVG = ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
       f'width="{W}" height="{H}" viewBox="0 0 {W} {H}">')
T = np.linspace(0, 1, 1025)[1:, None]


def bezier(a, b, c, d):
    return (1-T)**3*a + 3*(1-T)**2*T*b + 3*(1-T)*T**2*c + T**3*d


def arc(a, b, arg):
    rx, ry, angle, large, sweep = arg
    q = math.radians(angle)
    x, y = math.cos(q), math.sin(q)
    axes = np.array([[x*rx, -y*ry], [y*rx, x*ry]])
    m = np.linalg.solve(axes, (a-b)/2)
    l = m @ m
    if l > 1:
        axes *= math.sqrt(l)
        m /= math.sqrt(l)
        l = 1
    off = np.array([m[1], -m[0]]) * math.sqrt((1-l)/l) * (-1 if large == sweep else 1)
    centre = (a+b)/2 + axes @ off
    alpha = math.atan2(*(m-off)[::-1])
    delta = (math.atan2(*(-m-off)[::-1]) - alpha) % (2*math.pi)
    th = alpha + T*(delta if sweep else delta-2*math.pi)
    return centre + np.hstack([np.cos(th), np.sin(th)]) @ axes.T


def sample(d):
    """Independent SVG traversal. No calls to the editor's curve evaluators."""
    toks = re.findall(r"[a-zA-Z]|[-+]?(?:\d*\.?\d+|\d+\.)(?:[eE][-+]?\d+)?", d)
    sub, nodes, last = [], [], []
    p = ctrl = np.zeros(2)
    i = 0
    while i < len(toks):
        if toks[i].isalpha():
            op = toks[i]
            i += 1
        cmd = op.upper()
        if cmd == "Z":
            p = last[0]
            last[-1] = p if np.linalg.norm(last[-1]-p) < 1e-9 else last[-1]
            if np.linalg.norm(last[-1]-p) > 0:
                last.append(p)
                nodes.append(last[-2])
            sub.append(np.array(last))
            continue
        n = dict(M=2, L=2, H=1, V=1, C=6, S=4, A=7, Q=4, T=2)[cmd]
        args = np.array(toks[i:i+n], dtype=float)
        i += n
        base = p if op.islower() else np.zeros(2)
        if cmd == "H":
            end = np.array([args[0]+base[0], p[1]])
        elif cmd == "V":
            end = np.array([p[0], args[0]+base[1]])
        else:
            end = args[-2:] + base
        if cmd == "M":
            last = [end]
            op = "l" if op.islower() else "L"
        else:
            nodes.append(p)
            if cmd == "A":
                last.extend(arc(p, end, args[:-2]))
            elif cmd in "CS":
                a = args[:2]+base if cmd == "C" else 2*p-ctrl
                ctrl = args[-4:-2]+base
                last.extend(bezier(p, a, ctrl, end))
            elif cmd in "QT":
                ctrl = args[:2]+base if cmd == "Q" else 2*p-ctrl
                last.extend((1-T)**2*p + 2*T*(1-T)*ctrl + T**2*end)
            else:
                last.append(end)
            last[-1] = end
        p = end
        if cmd not in "CSQT":
            ctrl = p
    geom = Polygon()
    for ring in sub:
        geom = geom.symmetric_difference(Polygon(ring).buffer(0))
    return geom, np.array(nodes), sub


def rings(geom):
    for p in getattr(geom, "geoms", [geom]):
        for r in (p.exterior, *p.interiors):
            yield np.asarray(r.coords)


def directed(a, b):
    # Include 33 positions along each straight side and all dense curve samples.
    segments = np.vstack([np.stack([p[:-1], p[1:]], axis=1) for p in rings(b)])
    points = []
    for p in rings(a):
        points.append(p)
        long = np.linalg.norm(np.diff(p, axis=0), axis=1) > 1
        if long.any():
            points.extend(np.linspace(p[:-1][long], p[1:][long], 33))
    from shapely import points as make_points
    return STRtree(linestrings(segments)).query_nearest(
        make_points(np.vstack(points)), return_distance=True, all_matches=False)[1].max()


def cases():
    def disk(x, y, r):
        return Point(x, y).buffer(r, quad_segs=2048)

    yield "Squares", '<rect x="10" y="20" width="90" height="90"/>', box(10,20,100,110), (
        '<rect x="100" y="20" width="90" height="90"/>'), box(100,20,190,110)
    yield "Circles", '<circle cx="80" cy="80" r="50"/>', disk(80,80,50), (
        '<circle cx="140" cy="80" r="50"/>'), disk(140,80,50)
    yield "Touch", '<circle cx="60" cy="80" r="50"/>', disk(60,80,50), (
        '<circle cx="160" cy="80" r="50"/>'), disk(160,80,50)
    yield "Hole", '<path fill-rule="evenodd" d="M10 10H130V140H10Z M40 45H85V100H40Z"/>', (
        box(10,10,130,140)-box(40,45,85,100)), '<rect x="100" y="25" width="90" height="95"/>', box(100,25,190,120)
    a = np.array([10,100])
    b = np.array([160,100])
    leaf = Polygon(np.vstack([a, bezier(a, np.array([24,-15]), np.array([135,30]), b),
                              bezier(b, np.array([120,125]), np.array([70,150]), a)]))
    yield "Cubics", '<path d="M10 100C24 -15 135 30 160 100C120 125 70 150 10 100Z"/>', leaf, (
        '<rect x="72" y="15" width="36" height="130"/>'), box(72,15,108,145)
    yield "Round", ('<path d="M40 20H120A20 20 0 0 1 140 40V110A20 20 0 0 1 120 130H40A20 20 0 0 1 20 110'
                   'V40A20 20 0 0 1 40 20Z"/>'), box(40,40,120,110).buffer(20, quad_segs=1024), (
        '<rect x="100" y="40" width="90" height="70"/>'), box(100,40,190,110)


def private_geometry(page, tools):
    # Only the native writer's synthetic single-board, untransformed
    # closed shapes below. Illustrator art coordinates are points, y up.
    data = page["/PieceInfo"]["/Illustrator"]["/Private"]
    packed = b"".join(data[f"/AIPrivateData{i}"].get_data() for i in range(1, int(data["/NumBlock"])+1))
    prefix = b"%AI24_ZStandard_Data"
    assert packed.startswith(prefix)
    records = subprocess.run([tools/"zstd.exe", "-dcq"], input=packed[len(prefix):],
                             capture_output=True, check=True, timeout=10).stdout
    d = ""
    for line in records.splitlines():
        fields = line.split()
        if not fields or fields[-1] not in (b"m",b"l",b"L",b"c",b"C"):
            continue
        op = fields[-1].decode().upper()
        if len(fields) != (7 if op == "C" else 3):
            continue
        if op == "M" and d:
            d += "Z"
        d += op + " ".join(str(float(x) / (-.75 if i % 2 else .75)) for i,x in enumerate(fields[:-1]))
    assert d
    return sample(d+"Z")[0]


def pdf_geometry(page):
    # Decode actual, rounded vector operators separately from the raster check.
    state = []
    matrix = np.array([[4/3,0,0], [0,-4/3,H], [0,0,1]])
    d = ""
    shapes = []
    from pypdf.generic import ContentStream

    def operators(owner, stream):
        for args, op in stream.operations:
            if op == b"Do":
                form = owner["/Resources"]["/XObject"][args[0]]
                assert form["/Subtype"] == "/Form"
                yield [], b"q"
                if "/Matrix" in form:
                    yield form["/Matrix"], b"cm"
                yield from operators(form, ContentStream(form, page.pdf))
                yield [], b"Q"
            else:
                yield args, op
    for args, op in operators(page, page.get_contents()):
        if op == b"q":
            state.append(matrix)
        elif op == b"Q":
            matrix = state.pop()
        elif op == b"cm":
            a,b,c,e,x,y = map(float,args)
            matrix = matrix @ np.array([[a,c,x],[b,e,y],[0,0,1]])
        elif op in (b"m",b"l",b"c"):
            d += op.decode().upper()
            for x,y in zip(args[::2],args[1::2]):
                v = matrix @ [float(x),float(y),1.]
                d += f" {v[0]} {v[1]}"
        elif op == b"h":
            d += "Z"
        elif op == b"n":
            d = ""
        elif op in (b"f",b"f*"):
            shapes.append(sample(d)[0])
            d = ""
    assert shapes, "Expected a filled boundary"
    return union_all(shapes)


# The action, the shape whose paint and name stay, and the area that is left.
COMMANDS = {
    "union": ("path-union", "b", lambda a, b: union_all([a, b])),
    "difference": ("path-difference", "a", lambda a, b: a.difference(b)),
    "minus-back": ("path-minus-back", "b", lambda a, b: b.difference(a)),
    "intersection": ("path-intersection", "b", lambda a, b: a.intersection(b)),
    "exclusion": ("path-exclusion", "b", lambda a, b: a.symmetric_difference(b)),
}


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("--part", choices=("geometry", "paint", "print", "all"), default="all")
    parser.add_argument("--case", action="append")
    parser.add_argument("--command", choices=COMMANDS, action="append", help="For the geometry and the print part")
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()))
    env["PATH"] = str(args.dll_dir.resolve()) + os.pathsep + env["PATH"]
    for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
        folder = out / (args.part + "-" + key.lower())
        folder.mkdir(exist_ok=True)
        env[key] = str(folder)

    def run(src, target, *flags):
        cmd = [args.inkscape.resolve(), src, "--export-filename="+str(target), *flags]
        before = time.monotonic()
        p = subprocess.run(cmd, env=env, capture_output=True, timeout=45)
        ms = (time.monotonic()-before)*1000
        (out / (target.name+".log")).write_bytes(p.stderr + p.stdout)
        assert not p.returncode and target.exists(), (target, p.stderr[-500:])
        return p.stderr, ms

    def unite(tag, a, b, old=False, defs="", command="union", nothing=False):
        # An oversized, inert back clip requests the normal production fallback.
        if old:
            defs += '<clipPath id="noop"><rect width="220" height="160"/></clipPath>'
            a = a.replace("/>", ' clip-path="url(#noop)"/>')
        source, result = out/(tag+"-source.svg"), out/(tag+".svg")
        source.write_text(SVG + "<defs>" + defs + "</defs>" +
                          a.replace("/>", ' id="a" fill="#174362"/>') +
                          b.replace("/>", ' id="b"/>') + "</svg>", encoding="utf-8")
        action, keeps, _ = COMMANDS[command]
        err, ms = run(source, result, "--actions=select-by-id:b,a;"+action)
        root = ET.parse(result)
        if nothing:
            assert b"made no changes" in err, (tag, err)
            assert all(root.find(f".//*[@id='{i}']") is not None for i in "ab"), tag
            return result, "", ms
        assert (b"older method" in err) == old, (tag, err)
        path = root.find(f".//*[@id='{keeps}']")
        assert path is not None and path.tag.endswith("}path")
        assert root.find(".//*[@id='"+"ab".replace(keeps, "")+"']") is None
        # Shapes that meet only at a point or not at all: a group, front shape last.
        group = next((g for g in root.iter("{http://www.w3.org/2000/svg}g") if path in list(g)), None)
        pieces = [path] if group is None else list(group)
        expected = COMMANDS[command][2](*areas[tag]) if tag in areas else None
        count = len(getattr(expected, "geoms", [expected]))
        assert pieces[-1] is path and len(pieces) == count, (tag, len(pieces), count)
        assert len({p.get("fill") for p in pieces}) == 1
        return result, [p.get("d") for p in pieces], ms

    areas = {}
    commands = args.command or list(COMMANDS)
    for command in commands if args.part in ("geometry", "all") else ():
        sheet = Image.new("RGB", (980, 6*342), "white")
        draw = ImageDraw.Draw(sheet)
        font = ImageFont.load_default(size=21)
        for row, (name, a, ga, b, gb) in enumerate(cases()):
            if args.case and name not in args.case:
                continue
            true = COMMANDS[command][2](ga, gb)
            nothing = true.area < 1e-6
            for col, old in enumerate((True, False)):
                label = "Older" if old else command.capitalize()
                tag = name+label+("" if command == "union" or not old else command.capitalize())
                areas[tag] = ga, gb
                target, data, ms = unite(tag, a, b, old, command=command, nothing=nothing)
                if nothing:
                    print(name, label, "nothing left, nothing changed", flush=True)
                    continue
                parts = [sample(d) for d in data] # each starts from the page's corner
                result = union_all([p[0] for p in parts])
                nodes = np.vstack([p[1] for p in parts])
                lines = [line for p in parts for line in p[2]]
                error = max(directed(result,true), directed(true,result))
                diff = result.symmetric_difference(true).area
                print(name, label, len(nodes), f"sampled_px={error:.9g} diff_px2={diff:.9g} ms={ms:.0f}", flush=True)
                if old:
                    assert error < .1, (name, data)
                else:
                    assert error < .0005 and diff < .05, (name, data)
                    if name == "Circles" and command == "union":
                        assert len(nodes) == 8
                x, y = 490*col + 20, 342*row
                draw.text((x,y+5), f"{name}    {label}    {len(nodes)} anchors", font=font, fill="#173955")
                xy = lambda p: tuple(p*1.87 + [x,y+36])
                for line in lines:
                    draw.line([xy(p) for p in line], fill="#16375a", width=3)
                for p in nodes:
                    u,v = xy(p)
                    draw.ellipse((u-5,v-5,u+5,v+5), fill="#15eeee", outline="#07324a", width=2)
        sheet.save(out/f"sheet-{command}.png")

    if args.part in ("print", "all"):
        for command, (name, a, ga, b, gb) in ((c, case) for c in commands for case in cases()):
            expected = COMMANDS[command][2](ga, gb)
            if (args.case and name not in args.case) or expected.area < 1e-6:
                continue
            tag = "Print"+name+command.capitalize()
            areas[tag] = ga, gb
            source, _, _ = unite(tag, a, b, command=command)
            for ext, writer in (("pdf", "pdf.capypdf"), ("ai", "ai.native")):
                target = out/(tag+"."+ext)
                run(source, target, "--export-extension=org.inkscape.output."+writer)
                reader = PdfReader(target)
                assert len(reader.pages) == 1
                page = reader.pages[0]
                checks = [(ext, pdf_geometry(page))]
                if ext == "ai":
                    checks.append(("private", private_geometry(page, args.dll_dir)))
                for route, geom in checks:
                    error = max(directed(geom, expected), directed(expected, geom))
                    print(name, route, f"sampled_px={error:.9g} diff_px2={geom.symmetric_difference(expected).area:.9g}", flush=True)
                    # A PDF arc takes an eighth of a turn a curve. An .ai file takes a
                    # quarter, as Illustrator does: up to 2.73e-4 of the radius.
                    assert error <= (.0015 if ext == "pdf" else .0145), (name, route, error)
                prefix = out/(tag+"-"+ext)
                subprocess.run([args.dll_dir/"pdftoppm.exe", "-singlefile", "-scale-to", str(W*12), "-png",
                                target, prefix], check=True, env=env, capture_output=True, timeout=30)
                im = np.asarray(Image.open(prefix.with_suffix(".png")).convert("L"))
                assert im.min() < 80, (name, ext, "no ink")
                area = (255.-im).sum()/((255.-im.min())*144) # in any one colour
                print(name, ext, f"area={area:.4f} expected={expected.area:.4f}", flush=True)
                assert abs(area-expected.area) < expected.length/10
                if ext == "ai":
                    reopened = out/(tag+"-reopened.svg")
                    run(target, reopened)
                    paths = ET.parse(reopened).findall(".//{*}path")
                    assert paths and all(p.get("d") for p in paths)
                    raster = out/(tag+"-reopened.png")
                    run(reopened, raster, "--export-width=2640")
                    alpha = np.asarray(Image.open(raster).convert("RGBA"))[:,:,3]
                    native = alpha.sum()/(255*144)
                    print(name, "reopened", f"area={native:.4f}", flush=True)
                    assert abs(native-expected.area) < expected.length/10

    if args.part in ("paint", "all"):
        for units in ("objectBoundingBox", "userSpaceOnUse"):
            box_units = units == "objectBoundingBox"
            for kind in ("gradient","pattern"):
                tag = kind+"-"+units
                if kind == "gradient":
                    length = 1 if box_units else 80
                    definition = (f'<linearGradient id="paint" gradientUnits="{units}" x2="{length}">'
                                  '<stop stop-color="red"/><stop offset="1" stop-color="blue"/></linearGradient>')
                else:
                    width, height = (.5,1) if box_units else (40,80)
                    definition = (f'<pattern id="paint" patternUnits="{units}" width="{width}" height="{height}" '
                                  'viewBox="0 0 2 2" preserveAspectRatio="none"><rect width="2" height="2" fill="blue"/>'
                                  '<rect width="1" height="2" fill="red"/></pattern>')
                source, _, _ = unite(tag, '<rect x="20" y="20" width="100" height="80"/>',
                                     '<rect width="80" height="80" transform="translate(100 20)" fill="url(#paint)"/>',
                                     defs=definition)
                image = out/(tag+".png")
                run(source, image)
                im = Image.open(image).convert("RGB")
                for x in (30,50,90,110,150,170):
                    r,g,b = im.getpixel((x,52))
                    t = (x+.5-(20 if box_units else 100))/(160 if box_units else 80)
                    expected = min(max(t,0),1) if kind == "gradient" else int((t*2)%1 >= .5)
                    assert abs(b - 255*expected) <= 5 and abs(r + b - 255) <= 5, (tag,x,r,b,expected)
                print("PASS",tag, flush=True)


if __name__ == "__main__":
    main()

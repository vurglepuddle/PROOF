#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare an independent one-page patch chart with PDF > SVG > PDF, per ink."""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image
from pypdf import PdfReader
from pypdf.generic import IndirectObject


def stream(dictionary, data):
    head = f'<< {dictionary} /Length {len(data)} >>\nstream\n'.encode()
    return head + data + b'\nendstream'


def patch(colors, *, interior='', options='', space='CMYK', sides=None, x_bounds='0 72'):
    # 0 85 170 255 decode to exact thirds along a 72 pt side.
    edge = sides or '0000 0055 00aa 00ff 55ff aaff ffff ffaa ff55 ff00 aa00 5500'
    points = bytes.fromhex('00 ' + edge + ' ' + interior)
    values = bytes(n for color in colors for n in color)
    return stream(f'/ShadingType {7 if interior else 6} /ColorSpace /Device{space} '
                  '/BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8 '
                  f'/Decode [{x_bounds} 0 72 {"0 1 " * len(colors[0])}] {options}', points + values)


def chart(path):
    left, right = (51, 0, 102, 0), (204, 0, 102, 0)
    ramp = (left, left, right, right)
    regular = '5555 55aa aaaa aa55'
    formula = '/Function << /FunctionType 2 /Domain [0 1] /C0 [0.2 0 0.4 0] /C1 [0.8 0 0.4 0] /N 2 >>'
    moved = '7555 75aa caaa ca55'
    # Just two adjacent parameter values span this step.
    step = ('/Function << /FunctionType 3 /Domain [0 1] /Bounds [0.5] /Encode [0 1 0 1] /Functions ['
            '<< /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 [0 0 0 0] /N 1 >> '
            '<< /FunctionType 2 /Domain [0 1] /C0 [1 0 0 0] /C1 [1 0 0 0] /N 1 >>] >>')
    patches = {
        'Flat': patch([(51, 102, 153, 204)] * 4),
        'Ramp': patch(ramp, interior=regular),
        'Over': patch(ramp, interior=regular),
        'Formula': patch([(0,), (0,), (255,), (255,)], options=formula, interior=regular),
        'Moved': patch(ramp, interior=moved),
        'Bowed': patch(ramp, sides='0000 1055 10aa 00ff 55ff aaff ffff efaa ef55 ff00 aa00 5500'),
        'Cut': patch(ramp, options='/BBox [16 12 56 60]'),
        'Ring': patch(ramp),
        'Pen': patch(ramp),
        'Frame': patch(ramp),
        'Dash': patch(ramp, interior=regular),
        'BentPen': patch(ramp, interior=moved, options='/BBox [2 2 70 70]'),
        'BentDash': patch(ramp, interior=moved, options='/BBox [2 2 70 70]'),
        'BentFrame': patch(ramp, interior=moved, options='/BBox [2 2 70 70]'),
        'Turn': patch(ramp),
        'Ground': patch(ramp, options='/Background [0 0 0.6 0] /BBox [4 4 66 66]', x_bounds='18 54'),
        'Step': patch([(127,), (127,), (128,), (128,)], options=step, interior=regular),
        'Both': patch([left, (51, 153, 102, 0), (204, 153, 102, 0), right], interior=moved),
        'Cross': patch([left, (51, 153, 102, 0), (204, 153, 102, 0), right], interior=moved),
        'Rose': patch([(218, 49, 98)] * 4, space='RGB'),
    }
    resources, content, patterns = [], [], []
    for i, name in enumerate(patches):
        resources.append(f'/{name} {5 + i} 0 R')
        ops = f'q 1 0 0 1 {72 * i} 0 cm 0 0.65 0 0 k 0 0 72 72 re f '
        if name == 'Over':
            ops += 'q /Plate cs 1 scn 0 12 72 18 re f Q /OP gs '
        if name == 'Cross':
            ops += '/OP gs '
        if name == 'Bowed':
            ops += '0 1 -1 0 72 0 cm '
        if name == 'BentDash':
            ops += 'q /Plate cs 1 scn 8 34 56 4 re f Q /Stroke gs '
        if name in ('Ring', 'Pen', 'Frame', 'Dash', 'BentPen', 'BentDash', 'BentFrame', 'Turn', 'Ground'):
            matrix = f'-1 0 0 1 {72 * (i + 1)} 0' if name == 'Turn' else f'1 0 0 1 {72 * i} 0'
            patterns.append(f'/P{i} << /Type /Pattern /PatternType 2 /Shading {5 + i} 0 R /Matrix [{matrix}] >>')
            if name == 'Ring':
                ops += f'/Pattern cs /P{i} scn 8 8 56 56 re 24 24 24 24 re f* '
            elif name in ('Turn', 'Ground'):
                ops += f'/Pattern cs /P{i} scn 8 8 56 56 re f '
            elif name.endswith('Pen'):
                ops += f'/Pattern CS /P{i} SCN 6 w 11 11 50 50 re S '
            elif name.endswith('Frame'):
                ops += f'/Pattern cs /P{i} scn 0 0 0 1 K 6 w 11 11 50 50 re B '
            else:
                ops += f'/Pattern CS /P{i} SCN 6 w [12 6] 0 d 2 36 m 70 36 l S '
        else:
            ops += f'/{name} sh '
        if name == 'Over':
            # A subsequent solid in OPM 1 must still preserve the magenta below it.
            ops += '0 0.65 0 0 k 0 0 72 6 re f 0.5 0 0 0 k 0 0 72 6 re f '
        if name == 'Rose':
            # Compare RGB through the same output profile as an ordinary solid.
            ops += f'{218/255:.8f} {49/255:.8f} {98/255:.8f} rg 0 0 72 6 re f '
        content.append(ops + 'Q')
    page = (f'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {72 * len(patches)} 72] '
            '/Resources << /ColorSpace << /Plate [/Separation /PatchSpot /DeviceCMYK '
            '<< /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 [1 0 0 0] /N 1 >>] >> '
            '/ExtGState << /OP << /Type /ExtGState /OP true /op true /OPM 1 >> /Stroke << /OP true /op false /OPM 1 >> >> '
            f'/Pattern << {" ".join(patterns)} >> /Shading << {" ".join(resources)} >> >> /Contents 4 0 R >>')
    objects = [b'<< /Type /Catalog /Pages 2 0 R >>', b'<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
               page.encode(), stream('', '\n'.join(content).encode()), *patches.values()]
    data, offsets = bytearray(b'%PDF-1.7\n%\xff\xff\xff\xff\n'), []
    for i, obj in enumerate(objects, 1):
        offsets.append(len(data))
        data.extend(f'{i} 0 obj\n'.encode() + obj + b'\nendobj\n')
    xref = len(data)
    data.extend(f'xref\n0 {1 + len(objects)}\n0000000000 65535 f \n'.encode())
    for offset in offsets:
        data.extend(f'{offset:010d} 00000 n \n'.encode())
    data.extend(f'trailer\n<< /Size {1 + len(objects)} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n'.encode())
    path.write_bytes(data)
    return list(patches)


def shadings(path):
    reader = PdfReader(path)
    for n in reader.xref.get(0, {}):
        if n:
            obj = reader.get_object(IndirectObject(n, 0, reader))
            if isinstance(obj, dict) and obj.get('/ShadingType') in (6, 7):
                yield obj


def interiors(obj):
    # Flag, 12 boundary points, four interior points and four CMYK colours.
    assert obj['/ShadingType'] == 7 and obj['/ColorSpace'] == '/DeviceCMYK'
    assert [obj[k] for k in ('/BitsPerFlag', '/BitsPerCoordinate', '/BitsPerComponent')] == [8, 32, 16]
    lo, hi, bottom, top = map(float, obj['/Decode'][:4])
    data = obj.get_data()
    assert len(data) and len(data) % 161 == 0
    for i in range(0, len(data), 161):
        assert data[i] == 0
        raw = struct.unpack_from('>8I', data, i + 97)
        yield [(lo + x * (hi - lo) / 0xffffffff, bottom + y * (top - bottom) / 0xffffffff)
               for x, y in zip(raw[::2], raw[1::2])]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        env[key] = str(out / key.lower())

    def run(tag, *argv):
        with (out / (tag + '.log')).open('wb') as log:
            subprocess.run(argv, env=env, timeout=90, check=True, stdin=subprocess.DEVNULL,
                           stdout=log, stderr=subprocess.STDOUT)

    original, drawing, saved = (out / file for file in ('patches.pdf', 'opened.svg', 'saved.pdf'))
    names = chart(original)
    run('open', args.inkscape.resolve(), original, '--pdf-font-strategy=keep', f'--export-filename={drawing}')
    run('save', args.inkscape.resolve(), drawing, f'--export-filename={saved}')

    # All patches of a PDF shading share one type. The first patch
    # reaches left of its boundary. The second has no explicit tensor.
    mixed = out / 'mixed.svg'
    mixed.write_text("""<svg xmlns="http://www.w3.org/2000/svg" width="144" height="72">
    <defs><meshgradient id="mesh" gradientUnits="userSpaceOnUse" x="0" y="0"><meshrow>
      <meshpatch tensor="-8,24 -24,24 -24,-24 24,-24">
        <stop path="l72,0" stop-color="device-cmyk(0 0 0 0)"/>
        <stop path="l0,72" stop-color="device-cmyk(1 0 0 0)"/>
        <stop path="l-72,0" stop-color="device-cmyk(1 1 0 0)"/>
        <stop path="l0,-72" stop-color="device-cmyk(0 1 0 0)"/>
      </meshpatch>
      <meshpatch>
        <stop path="l72,0"/>
        <stop path="l0,72" stop-color="device-cmyk(0 0 1 0)"/>
        <stop path="l-72,0" stop-color="device-cmyk(0 0 1 1)"/>
      </meshpatch>
    </meshrow></meshgradient></defs>
    <rect width="144" height="72" fill="url(#mesh)"/></svg>""", encoding='utf8')
    run('mixed', args.inkscape.resolve(), mixed, f'--export-filename={mixed.with_suffix(".pdf")}')
    meshes = list(shadings(mixed.with_suffix('.pdf')))
    assert len(meshes) == 1
    actual = list(interiors(meshes[0]))
    expected = [[(-8, 24), (48, 24), (48, 48), (24, 48)], [(96, 24), (120, 24), (120, 48), (96, 48)]]
    assert len(actual) == len(expected)
    for patch_a, patch_b in zip(actual, expected):
        assert all(abs(x - y) < 1e-5 for p, q in zip(patch_a, patch_b) for x, y in zip(p, q)), actual
    print('PASS mixed patch controls and bounds')

    def readings(file):
        run(file.stem, args.gs.resolve(), '-dSAFER', '-dBATCH', '-dNOPAUSE', '-dNumRenderingThreads=1',
            '-sDEVICE=tiffsep', '-r144', f'-sOutputFile={file.with_suffix(".tif")}', file)
        ink = {}
        for color in ('Cyan', 'Magenta', 'Yellow', 'Black'):
            with Image.open(out / f'{file.stem}({color}).tif') as plate:
                assert plate.size == (144 * len(names), 144)
                ink[color] = {name: [255 - plate.getpixel((i * 144 + x, 69)) for x in (21, 71, 123)]
                              for i, name in enumerate(names)}
                ink[color]['Solid'] = [255 - plate.getpixel((144 * names.index('Rose') + 70, 137))]
                ink[color]['After'] = [255 - plate.getpixel((144 * names.index('Over') + 70, 137))]
        with Image.open(out / f'{file.stem}(PatchSpot).tif') as spot:
            ink['Spot'] = {'Over': [255 - spot.getpixel((144 * names.index('Over') + x, 105))
                                    for x in (21, 71, 123)]}
            ink['Spot']['BentDash'] = [255 - spot.getpixel((144 * names.index('BentDash') + x, 69))
                                       for x in (21, 71, 123)]
        return ink

    source, result = readings(original), readings(saved)
    svg = ET.parse(drawing)
    ns = '{http://www.w3.org/2000/svg}'
    patches = list(svg.iter(ns + 'meshpatch'))
    paths = list(svg.iter(ns + 'path'))
    (out / 'readings.json').write_text(json.dumps({'source': source, 'result': result}, indent=2))
    assert len(patches) == 11, len(patches)
    assert sum(p.get('tensor') is not None for p in patches) == 4
    assert all(len(list(p.iter(ns + 'stop'))) == 4 for p in patches)
    assert len(paths) < 640, len(paths)
    assert not list(svg.iter(ns + 'image'))
    assert any('stop-color:#da3162' in n.get('style', '') for n in svg.iter(ns + 'stop'))
    assert any('stroke:url(' in n.get('style', '') and 'stroke-dasharray' in n.get('style', '') for n in paths)
    kept = list(shadings(saved))
    assert sum(s['/ShadingType'] == 6 for s in kept) == 7
    tensors = [patch for s in kept if s['/ShadingType'] == 7 for patch in interiors(s)]
    assert len(tensors) == 4
    assert sum(abs(p[0][0] - 117 * 72 / 255) < 1e-5 for p in tensors) == 2, tensors
    print('PASS editable Coons and tensor patches')

    # The source and editor may use different RGB output profiles.
    for inks in (source, result):
        for ink in ('Cyan', 'Magenta', 'Yellow', 'Black'):
            solid = inks[ink]['Solid'][0]
            assert all(abs(v - solid) <= 1 for v in inks[ink]['Rose']), (ink, inks[ink]['Rose'], solid)
        assert inks['Spot']['Over'] == inks['Spot']['BentDash'] == [255] * 3
        assert inks['Magenta']['Over'] == [0, 0, 0]
        assert inks['Magenta']['After'][0] >= 164
        assert inks['Black']['Frame'] == inks['Black']['BentFrame'] == [255, 0, 255]
        assert inks['Cyan']['Step'][::2] == [0, 255]
    print('PASS RGB solid comparison, fill and stroke overprint, outline and hard transition')
    exact = {'Flat', 'Ramp', 'Moved', 'Bowed', 'Ring', 'Pen', 'Frame', 'Dash', 'Turn', 'Both', 'Step', 'After'}
    for name in [*names, 'After']:
        if name == 'Rose':
            continue
        worst = max(abs(a - b) for ink in source if name in source[ink]
                    for a, b in zip(source[ink][name], result[ink][name]))
        assert worst <= (2 if name in exact else 7), (name, worst)
        print(f'PASS {name} worst difference {worst}/255')
    print('PASS PDF patch chart')


if __name__ == '__main__':
    main()

"""Measure steps in synthetic, opaque DeviceCMYK ramps at final size.

This compares decoded PDF functions, one declared 8-bit model and a particular
Ghostscript rasterizer. No judgement of visibility, a printer or a screen.
"""
import argparse
from decimal import Decimal as D, localcontext
from itertools import groupby, pairwise
import json
import os
from pathlib import Path
import runpy
import subprocess

from PIL import Image
from pypdf import PdfReader

# Use the same decimal-token reader for regular and packed PDF objects.
classic = runpy.run_path(str(Path(__file__).with_name('pdf-classic-gradient-smoke.py')))
numbers = classic['numbers']
LENGTH = D(100)  # mm, set by the page and checked in the PDF
PLATES = ('Cyan', 'Magenta', 'Yellow', 'Black')
PAPER, TINT = '0 0 0 0', '.1 0 0 0'
CASES = {
    'linear': [(0, PAPER), (1, TINT)],
    'late': [(0, PAPER, .7), (1, TINT)],
    'early': [(0, PAPER, .3), (1, TINT)],
    'narrow': [(0, PAPER), (.5, PAPER), (.5001, TINT), (1, TINT)],
    'hard': [(0, PAPER), (.5, PAPER), (.5, TINT), (1, TINT)],
    'perceptual': [(0, PAPER), (1, TINT)],
    'return': [(0, PAPER), (.5, TINT), (1, PAPER)],
    'combined': [(0, '0 0 .023 0'), (1, '.1 .07 0 .03')],
    'through': [(0, '0 1 0 0'), (.5, '.5 .5 .2 0'), (1, '1 0 0 0')],
    'exact': [(0, '0 .4 0 0'), (.5, '.2 .2 0 0'), (1, '.4 0 0 0')],
    'hold': [(0, '0 0 .4 0'), (.25, '.004 1 .4 .002'), (.75, '.004 1 .4 .002'), (1, '0 0 .4 0')],
}


def strip():
    height = len(CASES) * 5
    defs, art = [], []
    for i, (name, stops) in enumerate(CASES.items()):
        y = i * 5
        method = ' proof:gradient-method="oklab"' if name == 'perceptual' else ''
        defs.append(f'<linearGradient id="{name}" gradientUnits="userSpaceOnUse" '
                    f'x1="0" x2="100" y1="{y + 2}" y2="{y + 2}"{method}>')
        for x, ink, *midpoint in stops:
            attr = f' proof:gradient-midpoint="{midpoint[0]}"' if midpoint else ''
            defs.append(f'<stop offset="{x}" stop-color="device-cmyk({ink})"{attr}/>')
        defs.append('</linearGradient>')
        art.append(f'<rect y="{y}" width="100" height="5" fill="url(#{name})"/>')
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            f'width="100mm" height="{height}mm" viewBox="0 0 100 {height}" proof:color-mode="CMYK">'
            '<defs>' + ''.join(defs) + '</defs>' + ''.join(art) + '</svg>')


def decode(shading, index):
    """Only the unit-domain axial functions in our strip, without clipping or alpha."""
    assert shading['/ShadingType'] == 2 and shading['/ColorSpace'] == '/DeviceCMYK'
    y = 5 * index + 2
    assert numbers(shading)['Coords'] == [0, y, 100, y] and numbers(shading)['Domain'] == [0, 1]
    fn = shading['/Function']
    vals = numbers(fn)
    assert vals['Domain'] == [0, 1] and '/Range' not in fn
    if fn['/FunctionType'] == 2:
        children, knots, encode = [fn], [D(0), D(1)], [0, 1]
    else:
        assert fn['/FunctionType'] == 3
        children = [child.get_object() for child in fn['/Functions']]
        knots, encode = [D(0), *vals['Bounds'], D(1)], vals['Encode']
    assert len(children) == len(knots) - 1 and len(encode) == 2 * len(children)
    for i, (lo, hi) in enumerate(pairwise(knots)):
        part = children[i]
        assert hi > lo and part['/FunctionType'] == 2 and '/Range' not in part
        values = numbers(part)
        n, = values['N']
        a, b = values['C0'], values['C1']
        assert n > 0 and len(a) == len(b) == 4 and values['Domain'] == [0, 1]
        assert all(0 <= v <= 1 for v in a + b)
        direction = encode[2 * i:2 * i + 2]
        assert direction in ([0, 1], [1, 0])
        yield lo, hi, a, b, n, direction[0] == 1


def edges(pieces, k):
    """Every interior j/255 crossing in a monotone piece, including descending ones."""
    def adjacent(tint, towards):
        # Level just inside a piece. The isolated value at the knot has
        # no width, but a constant piece on a threshold does.
        value = tint * 255
        return int(value) - int(towards < tint and value == int(value))

    last = previous_level = None
    changes, jumps = [], []
    for lo, hi, a, b, n, reverse in pieces:
        start, end = (b[k], a[k]) if reverse else (a[k], b[k])
        if last is not None:
            if last != start:
                jumps.append(lo)
            elif previous_level != adjacent(start, end):
                changes.append(lo)
        last, previous_level = end, adjacent(end, start)
        low, high = sorted((a[k], b[k]))
        for j in range(int(low * 255) + 1, 255):
            if j >= high * 255:
                break
            t = (D(j) / 255 - a[k]) / (b[k] - a[k])
            u = t if n == 1 else t ** (1 / n)
            position = lo + (hi - lo) * (1 - u if reverse else u)
            assert lo < position < hi
            changes.append(position)
    return sorted(changes), jumps


def distances(cuts):
    cuts = sorted(set(cuts))
    widths = [LENGTH * (b - a) for a, b in pairwise([D(0), *cuts, D(1)])]
    return dict(edges_mm=[float(x * LENGTH) for x in cuts], widest_mm=float(max(widths)),
                narrowest_mm=float(min(widths)))


def written(pdf):
    reader = PdfReader(pdf, strict=True)
    page, = reader.pages
    assert abs(float(page.mediabox.width) * 25.4 / 72 - float(LENGTH)) < .001
    ramps = list(classic['shadings'](reader, page.get_contents(), page['/Resources']))
    assert len(ramps) == len(CASES)
    data = {}
    for index, (name, ramp) in enumerate(zip(CASES, ramps)):
        pieces = list(decode(ramp, index))
        row = data[name] = {'pieces': len(pieces)}
        combined = set()
        for k, plate in enumerate(PLATES):
            positions, jumps = edges(pieces, k)
            assert not jumps or (name, plate, jumps) == ('hard', 'Cyan', [D('.5')]), (name, plate, jumps)
            combined.update(positions)
            combined.update(jumps)
            row[plate] = dict(distances(positions + jumps), crossings=len(positions),
                              jumps_mm=[float(x * LENGTH) for x in jumps])
        row['combined'] = distances(combined)
    cyan = lambda name: data[name]['Cyan']
    assert cyan('linear')['crossings'] == 25
    assert abs(cyan('linear')['widest_mm'] - 100 / 25.5) < 1e-9
    assert cyan('late')['crossings'] == cyan('early')['crossings'] == 25
    assert 18 < cyan('late')['widest_mm'] < 20
    assert cyan('early')['widest_mm'] > 10
    assert cyan('return')['crossings'] == 50 and not cyan('return')['jumps_mm']
    assert cyan('hard')['jumps_mm'] == [50] and not cyan('hard')['crossings']
    assert len(cyan('narrow')['edges_mm']) == 25
    assert all(50 < x < 50.011 for x in cyan('narrow')['edges_mm'])
    assert data['perceptual']['pieces'] > 1 and not cyan('perceptual')['jumps_mm']
    assert [data['combined'][k]['crossings'] for k in PLATES] == [25, 17, 5, 7]
    # Independent of the C++ estimate. Adding an intermediate stop on a
    # straight line must preserve the same positive-width levels.
    for plate in ('Cyan', 'Magenta'):
        assert data['through'][plate]['crossings'] == 254
        assert data['exact'][plate]['crossings'] == 101
        assert abs(data['exact'][plate]['widest_mm'] - 100 / 102) < 1e-8
    turn = data['through']['Yellow']
    assert turn['crossings'] == 100 and abs(turn['widest_mm'] - 100 / 51) < 1e-8
    assert abs(sum(turn['edges_mm'][49:51]) / 2 - 50) < 1e-8
    assert cyan('hold')['crossings'] == 2 and abs(cyan('hold')['widest_mm'] - (100 - 50 / 1.02)) < 1e-8
    assert data['hold']['Magenta']['crossings'] == 510 and data['hold']['Magenta']['widest_mm'] == 50
    assert not data['hold']['Black']['crossings']
    print('PASS decoded CMYK crossings, mirrored midpoint, close stops and distinct jumps')
    return data


def raster(out, gs, env, dpi):
    target = f'strip-{dpi}'
    cmd = [gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-dNumRenderingThreads=1', '-sDEVICE=tiffsep',
           f'-r{dpi}', f'-sOutputFile={target}.tif', 'strip.pdf']
    with (out / f'{target}.log').open('wb') as log:
        subprocess.run(cmd, cwd=out, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                       timeout=90, check=True)
    rows = {name: {} for name in CASES}
    for plate in PLATES:
        with Image.open(out / f'{target}({plate}).tif') as image:
            assert image.mode == 'L' and abs(image.width - 100 * dpi / 25.4) <= 1
            for i, name in enumerate(CASES):
                y = int((i + .5) * image.height / len(CASES))
                samples = image.crop((0, y, image.width, y + 1)).tobytes()
                runs = [(255 - value, len(list(run))) for value, run in groupby(samples)]
                rows[name][plate] = dict(levels=len(set(samples)), runs=runs,
                                         widest_mm=max(size for value, size in runs) * 25.4 / dpi)
    linear = rows['linear']['Cyan']
    assert 25 <= linear['levels'] <= 27 and 3 <= linear['widest_mm'] <= 5, linear
    assert rows['hard']['Cyan']['levels'] <= 3 and rows['narrow']['Cyan']['levels'] <= 4
    for plate in PLATES[1:]:
        assert rows['linear'][plate]['levels'] == 1 and rows['linear'][plate]['runs'][0][0] == 0
    assert all(rows['combined'][p]['levels'] > 1 for p in PLATES)
    assert rows['perceptual']['Cyan']['levels'] > 5
    assert rows['through']['Cyan']['levels'] >= 245 and rows['through']['Magenta']['levels'] >= 245
    assert 49 <= rows['hold']['Magenta']['widest_mm'] <= 51
    print(f'PASS four plates at {dpi} dpi, linear cyan {linear["levels"]} levels, '
          f'widest {linear["widest_mm"]:.3f} mm')
    return rows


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
    (out / 'strip.svg').write_text(strip(), encoding='utf-8')
    with (out / 'export.log').open('wb') as log:
        subprocess.run([args.inkscape.resolve(), 'strip.svg', '--export-filename=strip.pdf'],
                       env=env, cwd=out, timeout=90, check=True, stdin=subprocess.DEVNULL, stdout=log,
                       stderr=subprocess.STDOUT)
    report = {'assumption': 'Uncalibrated thresholds at j/255. No printer or screening data.',
              'length_mm': 100, 'ghostscript': {}}
    with localcontext() as context:
        context.prec = 60
        report['written'] = written(out / 'strip.pdf')
    for dpi in (150, 300, 600):
        report['ghostscript'][dpi] = raster(out, args.gs.resolve(), env, dpi)
    (out / 'bands.json').write_text(json.dumps(report, indent=2), encoding='utf-8')


if __name__ == '__main__':
    main()

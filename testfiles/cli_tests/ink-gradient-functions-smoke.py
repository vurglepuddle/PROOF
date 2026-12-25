# SPDX-License-Identifier: GPL-2.0-or-later
"""Independent PDF functions, including a peak between every pair of a 64-step scan."""
import argparse
import os
import subprocess
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image
from pypdf import PdfWriter
from pypdf.generic import ArrayObject, DecodedStreamObject, DictionaryObject, FloatObject, NameObject, NumberObject


def obj(**values):
    return DictionaryObject({NameObject('/' + k): v for k, v in values.items()})


def numbers(*values):
    return ArrayObject(map(FloatObject, values))


def controls(path):
    writer = PdfWriter()
    page = writer.add_blank_page(200, 340)
    patterns = obj()
    page[NameObject('/Resources')] = obj(Pattern=patterns)
    content = DecodedStreamObject()
    commands = []

    def power(n=1, end=(1,)):
        return obj(FunctionType=NumberObject(2), Domain=numbers(0, 1), N=FloatObject(n),
                   C0=numbers(*([0] * len(end))), C1=numbers(*end))

    def stitched(child, *pairs):
        return obj(FunctionType=NumberObject(3), Domain=numbers(0, 1),
                   Functions=ArrayObject([writer._add_object(child)] * len(pairs)),
                   Bounds=numbers(*(i / len(pairs) for i in range(1, len(pairs)))),
                   Encode=numbers(*(x for pair in pairs for x in pair)))

    def stripe(name, function, space=None, state=''):
        if space is None:
            space = ArrayObject([NameObject('/Separation'), NameObject('/' + name), NameObject('/DeviceCMYK'),
                                 power(end=(1, 0, 0, 0))])
        shading = obj(ShadingType=NumberObject(2), ColorSpace=space, Coords=numbers(0, 0, 200, 0),
                      Function=writer._add_object(function))
        patterns[NameObject('/' + name)] = writer._add_object(obj(
            Type=NameObject('/Pattern'), PatternType=NumberObject(2), Shading=shading))
        commands.append(f'q {state} /Pattern cs /{name} scn 0 {len(commands)*20} 200 15 re f Q')

    tent = stitched(power(), (0, 1), (1, 0))
    stripe('Held', stitched(tent, (0, 1), (.25, .25), (1, 0)))
    stripe('Clipped', stitched(power(), (-.5, 1.5)))
    stripe('Restart', stitched(power(), (1, 0), (1, 0)))
    stripe('Back', stitched(power(.5), (1, 0)))
    peak = DecodedStreamObject()
    peak.update(obj(FunctionType=NumberObject(0), Size=ArrayObject([NumberObject(129)]), Domain=numbers(0, 1),
                    Range=numbers(0, 1), BitsPerSample=NumberObject(8), Encode=numbers(128, 0)))
    peak.set_data(bytes(33) + b'\xff' + bytes(95))
    stripe('Peak', peak)
    stripe('Root', power(.5))
    stripe('Low', stitched(power(4.977286), (1, 0)))
    stripe('High', power(4.977286))
    # All three functions hit the straight line at 0, 1/2 and 1, but have flat ends.
    clipped = power(end=(1.5,))
    clipped.update(obj(C0=numbers(-.5), Range=numbers(0, 1)))
    stripe('Limited', clipped)
    parent = stitched(power(), (0, 1))
    parent.update(obj(Range=numbers(.25, .75)))
    stripe('NestedRange', parent)
    decoded = DecodedStreamObject()
    decoded.update(obj(FunctionType=NumberObject(0), Size=ArrayObject([NumberObject(2)]), Domain=numbers(0, 1),
                       Range=numbers(0, 1), BitsPerSample=NumberObject(8), Decode=numbers(-.5, 1.5)))
    decoded.set_data(b'\x00\xff')
    stripe('Decoded', decoded)

    gray = NameObject('/DeviceGray')
    stripe('Gray', power(), gray)
    # A DeviceGray soft mask and its DeviceGray target are distinct. Only the former is opacity.
    states = obj()
    page['/Resources'][NameObject('/ExtGState')] = states

    def masked(name, width, space=None, clip=200):
        mask = DecodedStreamObject()
        mask.set_data(f'q /Pattern cs /Gray scn 0 {len(commands)*20} {width} 15 re f Q'.encode())
        mask.update(obj(Type=NameObject('/XObject'), Subtype=NameObject('/Form'), BBox=numbers(0, 0, clip, 320),
                        Resources=obj(Pattern=obj(Gray=patterns.raw_get('/Gray'))),
                        Group=obj(S=NameObject('/Transparency'), CS=gray)))
        fade = obj(S=NameObject('/Luminosity'), G=writer._add_object(mask))
        states[NameObject('/' + name)] = obj(SMask=fade)
        stripe(name, power(), space, f'/{name} gs')

    masked('MaskedGray', 200, gray)
    # An independent mask can have the same gradient but only cover part of its target.
    masked('Half', 100)
    masked('HalfClip', 200, clip=100)

    # Reconstruct both channels of a DeviceN ramp without using its process fallback.
    alt = DecodedStreamObject()
    alt.update(obj(FunctionType=NumberObject(4), Domain=numbers(0, 1, 0, 1), Range=numbers(0, 1, 0, 1, 0, 1, 0, 1)))
    alt.set_data(b'{ 0 0 }')
    names = ArrayObject([NameObject('/Sky'), NameObject('/Rose')])
    cmyk = NameObject('/DeviceCMYK')
    inks = obj(Sky=ArrayObject([NameObject('/Separation'), names[0], cmyk, power(end=(1, 0, 0, 0))]),
               Rose=ArrayObject([NameObject('/Separation'), names[1], cmyk, power(end=(0, 1, 0, 0))]))
    mixed = ArrayObject([NameObject('/DeviceN'), names, cmyk, writer._add_object(alt), obj(Colorants=inks)])
    fade_ink = power(3.10628, (1, 0))
    fade_ink[NameObject('/C0')] = numbers(0, 1)
    stripe('Mixed', stitched(fade_ink, (1, 0)), mixed)
    # /None makes no mark whether used in a shading pattern or painted directly.
    hidden = ArrayObject([NameObject('/Separation'), NameObject('/None'), cmyk, power(end=(1, 0, 0, 0))])
    stripe('Hidden', power(), hidden)
    page['/Resources'][NameObject('/Shading')] = obj(Hidden=patterns['/Hidden']['/Shading'])
    commands[-1] = ('q /Pattern cs /Hidden scn 0 320 100 15 re f Q\n'
                    'q 100 320 100 15 re W n /Hidden sh Q')
    content.set_data('\n'.join(commands).encode())
    page[NameObject('/Contents')] = writer._add_object(content)
    writer.write(path)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    pdf, svg = out / 'controls.pdf', out / 'opened.svg'
    controls(pdf)
    env = dict(os.environ, INKSCAPE_PROFILE_DIR=str(out / 'profile'), INKSCAPE_DATADIR=str(args.data_dir),
               PATH=str(args.dll_dir) + os.pathsep + os.environ['PATH'])
    opened = subprocess.run([args.inkscape, pdf, f'--export-filename={svg}'], env=env, timeout=60, check=True,
                            stderr=subprocess.PIPE)
    ramps = {}
    gray, mixed = [], []
    proof = '{urn:x-proof:document:1}'
    root = ElementTree.parse(svg)
    for node in root.iter():
        stops = node.findall('{http://www.w3.org/2000/svg}stop')
        if len(stops) > 1:
            if not stops[0].get(proof + 'ink') and 'stop-color:#ffffff' not in stops[0].get('style'):
                gray.append([dict(p.split(':', 1) for p in s.get('style').split(';') if p) for s in stops])
            if stops[0].get(proof + 'ink') == 'Sky':
                mixed = [s.get(proof + 'ink') for s in stops]
            ramps[stops[0].get(proof + 'ink')] = [
                (round(float(s.get('offset')), 5), float(s.get(proof + 'ink-tint', '1')),
                 float(s.get(proof + 'gradient-midpoint', '.5'))) for s in stops]
    expected = {
        'Held': [(0, 0), (.16667, 1), (.33333, 0), (.33333, .5), (.66667, .5), (.66667, 0), (.83333, 1), (1, 0)],
        'Clipped': [(0, 0), (.25, 0), (.75, 1), (1, 1)],
        'Restart': [(0, 1), (.5, 0), (.5, 1), (1, 0)],
    }
    for name, values in expected.items():
        assert [(x, y) for x, y, _ in ramps[name]] == values, (name, ramps[name])
    assert [(x, y) for x, y, _ in ramps['Peak'] if y] == [(round(95/128, 5), 1)]
    for key, midpoint in [('Low', .13), ('High', .87)]:
        assert len(ramps[key]) == 2 and abs(ramps[key][0][2] - midpoint) < 1e-6, (key, ramps[key][:3])
        assert [t for _, t, _ in ramps[key]] == ([1, 0] if key == 'Low' else [0, 1])
    for name in ['Back', 'Root']:
        for (x, a, _), (y, b, _) in zip(ramps[name], ramps[name][1:]):
            t = (x + y) / 2
            assert abs((1 - t if name == 'Back' else t)**.5 - (a+b)/2) <= .005, (name, x, y, a, b)
    for name, low, high in [('Limited', 0, 1), ('NestedRange', .25, .75), ('Decoded', 0, 1)]:
        for (x, a, _), (y, b, _) in zip(ramps[name], ramps[name][1:]):
            for t in [0, .25, .5, .75, 1]:
                u = x + t * (y - x)
                wanted = min(high, max(low, u if name == 'NestedRange' else 2 * u - .5))
                assert abs(wanted - (a + t * (b - a))) < .005, (name, u, wanted, a, b, ramps[name])
    assert len(gray) == 2, gray
    for i, stops in enumerate(gray):
        assert [s['stop-color'] for s in stops] == ['device-cmyk(0 0 0 1)', 'device-cmyk(0 0 0 0)'], stops
        assert [float(s['stop-opacity']) for s in stops] == [1 - i, 1], stops
    masks = root.findall('.//{http://www.w3.org/2000/svg}mask')
    assert len(masks) == 2, masks
    for mask in masks:
        assert any(node.get('mask') == 'url(#' + mask.get('id') + ')' for node in root.iter())
    for ink in ['Half', 'HalfClip']:
        assert [(x, y) for x, y, _ in ramps[ink]] == [(0, 0), (1, 1)]
    assert mixed == ['Sky', 'Rose'] and abs(ramps['Sky'][0][2] - .2) < 1e-6, mixed
    assert b'DeviceN color unsupported' not in opened.stderr, opened.stderr
    png = out / 'opened.png'
    subprocess.run([args.inkscape, svg, '--export-dpi=72', '--export-background-opacity=0', f'--export-filename={png}'],
                   env=env, timeout=60, check=True)
    with Image.open(png) as image:
        alpha = image.getchannel('A')
        # Ordinary grey, grey under a matching mask, then the two partial masks.
        for y, expected in [(113, (255, 255)), (93, (64, 192)), (73, (64, 0)), (53, (64, 0))]:
            actual = tuple(alpha.getpixel((x, y)) for x in (50, 150))
            assert all(abs(a - e) <= 2 for a, e in zip(actual, expected)), (y, actual, expected)
        assert alpha.getpixel((50, 13)) == 0, '/None shading pattern painted'
        assert alpha.getpixel((150, 13)) == 0, '/None direct shading painted'
    print('18/18 PDF function controls passed.')


if __name__ == '__main__':
    main()

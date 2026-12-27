# SPDX-License-Identifier: GPL-2.0-or-later
"""Reopen solid Separation operands independently of the PDF writer and the RGB preview."""
import argparse
import math
import os
from pathlib import Path
import re
import subprocess
from xml.etree import ElementTree as ET

from pypdf import PdfWriter
from pypdf.generic import (ArrayObject, DecodedStreamObject, DictionaryObject as Dict, FloatObject,
                           NameObject as N, NumberObject)


def original(path, case):
    writer = PdfWriter()
    page = writer.add_blank_page(320, 24)

    def numbers(*values):
        return ArrayObject(NumberObject(value) for value in values)

    def spot(name):
        function = Dict({N('/FunctionType'): NumberObject(2), N('/Domain'): numbers(0, 1),
                         N('/C0'): numbers(0, 0, 0, 0), N('/C1'): numbers(0, 1, 1, 0), N('/N'): NumberObject(1)})
        return ArrayObject([N('/Separation'), N('/' + name), N('/DeviceCMYK'), function])

    def stream(content):
        result = DecodedStreamObject()
        result.set_data(content.encode('ascii'))
        return result

    def form(name, content, **resources):
        result = stream(content)
        extra = {N('/' + key): value for key, value in resources.items()}
        result.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Form'), N('/BBox'): numbers(0, 0, 320, 24),
                       N('/Resources'): Dict({N('/ColorSpace'): Dict({N('/P'): spot(name)}), **extra})})
        return writer._add_object(result)

    def coloured_tile(name, content, **resources):
        tile = stream(content)
        spaces = Dict({N('/P'): spot(name), N('/Shared'): spot('Tint')})
        extra = {N('/' + key): value for key, value in resources.items()}
        tile.update({N('/Type'): N('/Pattern'), N('/PatternType'): NumberObject(1), N('/PaintType'): NumberObject(1),
                     N('/TilingType'): NumberObject(1), N('/BBox'): numbers(0, 0, 8, 8), N('/XStep'): NumberObject(8),
                     N('/YStep'): NumberObject(8), N('/Resources'): Dict({N('/ColorSpace'): spaces, **extra})})
        return writer._add_object(tile)

    if case == 'tiles':
        # /P is local to each tile. /Shared is the very same ink and tint as on the page.
        art = ('/P cs .999999 scn /P CS .999998 SCN 1 1 3 3 re B /Shared cs .300001 scn 5 1 2 2 re f '
               '0 1 0 rg 5 5 2 2 re f /P cs /P CS 1 5 2 2 re B')
        page[N('/Resources')] = Dict({N('/ColorSpace'): Dict({N('/P'): spot('Tint')}),
                                      N('/Pattern'): Dict({N('/A'): coloured_tile('First', art),
                                                           N('/B'): coloured_tile('Second', art)})})
        page[N('/Contents')] = writer._add_object(stream('/P cs .300001 scn 1 1 6 6 re f '
                                                        '/Pattern cs /A scn 12 1 32 16 re f /B scn 48 1 32 16 re f'))
        writer.write(path)
        return
    if case == 'tile-masks':
        def mask(inside):
            # A tile used to paint a mask must not introduce its own printing plate.
            # Inside the second tile, the mask also paints a direct Separation.
            background = '/P cs .5 scn 0 0 4 8 re f ' if inside else ''
            cover = coloured_tile('CoverageTile', '/P cs .6 scn 4 0 4 8 re f')
            group = form('Coverage', background + '/Pattern cs /T scn 0 0 80 24 re f', Pattern=Dict({N('/T'): cover}))
            group.get_object()[N('/Group')] = Dict({N('/S'): N('/Transparency'), N('/CS'): N('/DeviceRGB')})
            smask = Dict({N('/S'): N('/Luminosity'), N('/G'): group})
            return Dict({N('/Mask'): Dict({N('/SMask'): smask})})

        first = coloured_tile('First', '/P cs .300001 scn 1 1 6 6 re f')
        second = coloured_tile('Second', 'q /Mask gs /P cs .400001 scn 1 1 6 6 re f Q', ExtGState=mask(True))
        page[N('/Resources')] = Dict({N('/ExtGState'): mask(False), N('/Pattern'): Dict({N('/A'): first, N('/B'): second})})
        page[N('/Contents')] = writer._add_object(stream('q /Mask gs /Pattern cs /A scn 12 1 32 16 re f Q '
                                                        '/Pattern cs /B scn 48 1 32 16 re f'))
        writer.write(path)
        return
    if case == 'text':
        fonts = Dict({N('/F'): writer._add_object(Dict({N('/Type'): N('/Font'), N('/Subtype'): N('/Type1'),
                                                         N('/BaseFont'): N('/Helvetica')}))})
        tile = stream('1 1 2 2 re B')
        tile.update({N('/Type'): N('/Pattern'), N('/PatternType'): NumberObject(1), N('/PaintType'): NumberObject(2),
                     N('/TilingType'): NumberObject(1), N('/BBox'): numbers(0, 0, 4, 4), N('/XStep'): NumberObject(4),
                     N('/YStep'): NumberObject(4), N('/Resources'): Dict()})
        inner = form('Inner', 'BT /F 12 Tf 154 6 Td /P CS .000003 SCN (L) Tj ET', Font=fonts)
        outer = form('Outer', 'BT /F 12 Tf 120 6 Td (J) Tj /P cs .300001 scn (K) Tj ET /Child Do '
                     'BT /F 12 Tf 170 6 Td (M) Tj ET', Font=fonts, XObject=Dict({N('/Child'): inner}))
        alpha = Dict({N('/ca'): FloatObject(.5), N('/CA'): FloatObject(.25)})
        page[N('/Resources')] = Dict({
            N('/Font'): fonts, N('/XObject'): Dict({N('/Outer'): outer}),
            N('/ColorSpace'): Dict({N('/P'): spot('Tint'), N('/Tiles'): ArrayObject([N('/Pattern'), spot('Tint')])}),
            N('/ExtGState'): Dict({N('/Alpha'): alpha}), N('/Pattern'): Dict({N('/Tile'): writer._add_object(tile)})})
        page[N('/Contents')] = writer._add_object(stream("""
            BT /F 12 Tf 2 Tr 2 6 Td
            /P cs .999999 scn /P CS .999998 SCN (A) Tj
            .999998 scn (B) Tj .000001 SCN (C) Tj
            /Alpha gs (D) Tj 0 1 0 rg (E) Tj
            /P cs .3 scn /Tiles CS .750001 /Tile SCN (F) Tj .300001 /Tile SCN (G) Tj
            /P CS .999997 SCN /Tiles cs .750002 /Tile scn (H) Tj
            /P cs .000002 scn (I) Tj ET
            /Outer Do BT /F 12 Tf 186 6 Td (N) Tj ET
        """))
        writer.write(path)
        return
    if case == 'forms':
        # Two unrelated resource dictionaries at the same nesting depth.
        forms = Dict({N('/A'): form('First', '/P cs .25 scn 2 2 16 16 re f'),
                      N('/B'): form('Second', '/P cs .75 scn 22 2 16 16 re f')})
        content = '/A Do /B Do'
        expected = [(('First', .25), None), (('Second', .75), None)]
    else:
        # Inherit both paints into the Form. Change only the fill using its local /P.
        forms = Dict({N('/F'): form('Other', '102 2 16 16 re B /P cs .999997 scn 122 2 16 16 re B')})
        content = """
            /P cs .999999 scn /P CS .999998 SCN 2 2 16 16 re B
            q .000001 sc .000002 SC 22 2 16 16 re B
            q .300001 scn .3 SCN 42 2 16 16 re B
            Q 62 2 16 16 re B
            Q 82 2 16 16 re B
            /F Do 142 2 16 16 re B
            /P cs 162 2 16 16 re B
            /P CS 182 2 16 16 re B
            0 1 0 rg .000002 SCN 202 2 16 16 re B
            /P cs .3 sc 1 0 0 RG 222 2 16 16 re B
            /P CS .999999 SC .000001 scn 242 2 16 16 re B
            /Blank cs .999999 scn 262 2 16 16 re B
        """

        def ink(value):
            return 'Tint', value

        outer = ink(.999999), ink(.999998)
        inner = ink(.000001), ink(.000002)
        expected = [outer, inner, (ink(.300001), ink(.3)), inner, outer, outer,
                    (('Other', .999997), ink(.999998)), outer, (ink(1), ink(.999998)),
                    (ink(1), ink(1)), (None, ink(.000002)), (ink(.3), None),
                    (ink(.000001), ink(.999999)), (None, ink(.999999))]
    page[N('/Resources')] = Dict({N('/XObject'): forms,
                                 N('/ColorSpace'): Dict({N('/P'): spot('Tint'), N('/Blank'): spot('None')})})
    page[N('/Contents')] = writer._add_object(stream(content))
    writer.write(path)
    return expected


def style(node):
    return dict(item.split(':', 1) for item in node.get('style', '').split(';') if ':' in item)


def link(paint):
    match = re.fullmatch(r'url\(#([^)]+)\)', paint)
    assert match, paint
    return match[1]


def verify_tiles(path, root, svg, swatches):
    masked = path.parent.name == 'tile-masks'
    converted = path.name == 'converted.svg'
    patterns = {node.get('id'): node for node in root.iter(svg + 'pattern')}
    paints = [style(node)['fill'] for group in root if group.tag != svg + 'defs' for node in group.iter(svg + 'path')]
    if masked:
        assert len(list(root.iter(svg + 'mask'))) == 2, path
        assert len(patterns) == 4, (path, patterns)
    else:
        page = paints.pop(0)
        if not converted:
            assert swatches[link(page)][0] == 'Tint', (path, page)
    assert len(paints) == 2, (path, paints)
    assert len(swatches) == (0 if converted else 2 if masked else 7), (path, swatches)
    for paint, name in zip(paints, ('First', 'Second')):
        tile = patterns[link(paint)]
        art = [style(node) for node in tile.iter(svg + 'path')]
        if not masked and path.name != 'again.svg':
            assert any(row['fill'] == '#00ff00' for row in art), (path, art)
        if converted:
            assert all(not row.get(key, '').startswith('url(') for row in art for key in ('fill', 'stroke')), art
            continue
        if masked:
            wanted = [[(name, .300001 if name == 'First' else .400001)], []]
        else:
            assert any(row['fill'] == page for row in art), (path, page, art)
            wanted = [[(name, .999999), ('Tint', .300001), (name, 1)], [(name, .999998), (name, 1)]]
        for key, expected in zip(('fill', 'stroke'), wanted):
            observed = [swatches[link(row[key])] for row in art if row.get(key, '').startswith('url(')]
            assert [(ink, round(tint, 12)) for ink, tint in observed] == expected, (path, key, observed, expected)


def verify_text(path, root, svg, swatches):
    # Each colour or opacity change applies to the following run. J through N
    # inherit the outer paints through two Forms, shadow /P and unwind.
    spans = list(root.iter(svg + 'tspan'))
    assert [node.text for node in spans] == list('ABCDEFGHIJKLMN'), path
    runs = {node.text: style(node) for node in spans}
    patterns = {node.get('id'): node for node in root.iter(svg + 'pattern')}
    for letter, run in runs.items():
        alpha = float(run['fill-opacity']), float(run['stroke-opacity'])
        assert alpha == ((1, 1) if letter < 'D' else (.5, .25)), (letter, alpha)
    for letter, paint in [('F', 'stroke'), ('G', 'stroke'), ('H', 'fill')]:
        tile = patterns[link(runs[letter][paint])]
        child, = tile.iter(svg + 'path')
        props = style(child)
        assert props['fill'] == props['stroke'], (letter, props)
        runs[letter][paint] = props['fill']
    if path.name == 'converted.svg':
        assert not swatches, swatches
        assert runs['F']['stroke'] == runs['H']['fill'] != runs['G']['stroke'], runs
        return

    wanted = [(.999999, .999998), (.999998, .999998), (.999998, .000001), (.999998, .000001),
              ('#00ff00', .000001), (.3, .750001), (.3, .300001), (.750002, .999997),
              (.000002, .999997), (.000002, .999997), (.300001, .999997), (.300001, .000003),
              (.300001, .999997), (.000002, .999997)]
    assert len(runs) == len(wanted)
    for (letter, run), pair in zip(runs.items(), wanted):
        for paint, tint in zip(('fill', 'stroke'), pair):
            if isinstance(tint, str):
                assert run[paint] == tint, (letter, paint, run)
                continue
            ink = 'Tint'
            if letter in 'KLM' and paint == 'fill':
                ink = 'Outer'
            if letter == 'L' and paint == 'stroke':
                ink = 'Inner'
            name, value = swatches[link(run[paint])]
            assert name == ink and math.isclose(value, tint, rel_tol=0, abs_tol=1e-12), (
                path, letter, paint, (name, value), (ink, tint))


def verify(path, expected):
    svg = '{http://www.w3.org/2000/svg}'
    proof = '{urn:x-proof:document:1}'
    root = ET.parse(path).getroot()
    swatches = {node.get('id'): (node.get(proof + 'ink'), float(node.get(proof + 'ink-tint', '1')))
                for node in root.iter(svg + 'linearGradient') if node.get(proof + 'ink')}
    assert not list(root.iter(svg + 'image')), path
    if path.parent.name in ('tiles', 'tile-masks'):
        return verify_tiles(path, root, svg, swatches)
    if path.parent.name == 'text':
        return verify_text(path, root, svg, swatches)
    assert len(swatches) == len({paint for row in expected for paint in row if paint}), (path, swatches)
    # A writer may separate the fill and stroke into consecutive drawing operators.
    # Check the ordered named inks on each independently, outside the clip definitions.
    paths = [node for group in root if group.tag != svg + 'defs' for node in group.iter(svg + 'path')]
    styles = [style(node) for node in paths]
    if path.name == 'opened.svg':
        assert len(paths) == len(expected), (path, len(paths))
        if path.parent.name == 'tints':
            assert (styles[10]['fill'], styles[11]['stroke'], styles[13]['fill']) == ('#00ff00', '#ff0000', 'none')
    for index, paint in enumerate(('fill', 'stroke')):
        wanted = [row[index] for row in expected if row[index]]
        observed = []
        for row in styles:
            if row.get(paint, '').startswith('url('):
                observed.append(swatches[link(row[paint])])
        assert len(observed) == len(wanted), (path, paint, observed, wanted)
        for i, ((name, value), (ink, tint)) in enumerate(zip(observed, wanted)):
            assert name == ink and math.isclose(value, tint, rel_tol=0, abs_tol=1e-12), (
                path, paint, i, (name, value), (ink, tint))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + arg, type=Path, required=True)
    cases = ('tints', 'forms', 'text', 'tiles', 'tile-masks')
    parser.add_argument('--only', choices=cases)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    for case in ([args.only] if args.only else cases):
        cwd = out / case
        cwd.mkdir()
        expected = original(cwd / 'source.pdf', case)
        steps = [('source.pdf', 'opened.svg')]
        if case in ('text', 'tiles'):
            steps.append(('source.pdf', 'converted.svg'))
        if case in ('tints', 'forms', 'tiles'):
            steps.extend([('opened.svg', 'again.pdf'), ('again.pdf', 'again.svg')])
        for source, target in steps:
            options = ['--pdf-font-strategy=keep'] if case == 'text' else []
            if target == 'converted.svg':
                options.append('--pdf-convert-colors')
            result = subprocess.run([args.inkscape.resolve(), source, *options, '--export-filename=' + target], cwd=cwd,
                                    env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
            log = result.stdout + result.stderr
            (cwd / (target + '.log')).write_bytes(log)
            assert result.returncode == 0 and b'Error [' not in log, (case, target, log[-600:])
            if target.endswith('.svg'):
                verify(cwd / target, expected)
        print('PASS PDF solid ink', case, flush=True)


if __name__ == '__main__':
    main()

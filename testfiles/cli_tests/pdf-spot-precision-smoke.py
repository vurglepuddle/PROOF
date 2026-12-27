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
from pypdf.generic import (ArrayObject, BooleanObject, ByteStringObject, DecodedStreamObject,
                           DictionaryObject as Dict, FloatObject, NameObject as N, NumberObject, TextStringObject)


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

    if case in ('stencil', 'stencil1'):
        single = case == 'stencil1'
        # Force real endpoints on just this array. Some PDF serializers
        # otherwise write 1.0 as the integer 1, hiding a decode regression.
        class RealDecode(ArrayObject):
            def write_to_stream(self, stream, *args, **kwargs):
                stream.write(b'[1.0 0.0]')

        objects = Dict()
        commands = ['/P cs .999999 scn']
        image = {N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'),
                 N('/Width'): NumberObject(2), N('/Height'): NumberObject(1)}
        for i, decode in enumerate((None, numbers(0, 1), numbers(1, 0), RealDecode(numbers(1, 0)))):
            # Use each mask both as a spot stencil and as the explicit
            # mask of a solid blue picture. The high bit is left.
            stencil = DecodedStreamObject()
            stencil.update(image)
            stencil[N('/ImageMask')] = BooleanObject(True)
            if single:
                stencil[N('/Width')] = NumberObject(1)
            # Set all seven padding bits opposite to the single sample.
            stencil.set_data(b'\x7f' if single and i % 2 == 0 else b'\x80')
            if decode is not None:
                stencil[N('/Decode')] = decode
            mask = writer._add_object(stencil.flate_encode() if single and i >= 2 else stencil)
            picture = DecodedStreamObject()
            picture.update(image)
            picture.update({N('/ColorSpace'): N('/DeviceRGB'), N('/BitsPerComponent'): NumberObject(8),
                            N('/Mask'): mask})
            picture.set_data(b'\x00\x00\xff' * 2)
            objects[N(f'/S{i}')] = mask
            objects[N(f'/B{i}')] = writer._add_object(picture)
            commands.append(f'q 32 0 0 16 {80*i + 4} 4 cm /S{i} Do Q q 32 0 0 16 {80*i + 44} 4 cm /B{i} Do Q')
        if single:
            # The same zero bit (ASCII A) disappears with inverted Decode
            # and paints normally in the next inline image.
            commands += ['q .5 scn 8 0 0 4 4 0 cm BI /W 1 /H 1 /IM true /D [1 0] ID A EI Q',
                         'q .25 scn 8 0 0 4 16 0 cm BI /W 1 /H 1 /IM true ID A EI Q']
        page[N('/Resources')] = Dict({N('/XObject'): objects, N('/ColorSpace'): Dict({N('/P'): spot('Tint')})})
        page[N('/Contents')] = writer._add_object(stream('\n'.join(commands)))
        writer.write(path)
        assert path.read_bytes().count(b'[1.0 0.0]') == 1
        return

    if case == 'nonmarking':
        writer.pdf_header = '%PDF-1.7'

        def picture(space, samples, mask=None):
            image = DecodedStreamObject()
            image.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/ColorSpace'): space,
                          N('/BitsPerComponent'): NumberObject(8), N('/Width'): NumberObject(2),
                          N('/Height'): NumberObject(1)})
            image.set_data(bytes(samples))
            if mask:
                image[N('/SMask')] = mask
            return writer._add_object(image)

        blank = spot('None')
        indexed = ArrayObject([N('/Indexed'), blank, NumberObject(1), ByteStringObject(bytes([32, 255]))])
        cover = picture(N('/DeviceGray'), (64, 192))
        cal = ArrayObject([N('/CalGray'), Dict({N('/WhitePoint'): numbers(1, 1, 1), N('/Gamma'): FloatObject(1.2)})])
        pictures = Dict({N('/Plain'): picture(blank, (255, 32)), N('/Masked'): picture(blank, (255, 32), cover),
                         N('/Index'): picture(indexed, (1, 0)), N('/Real'): picture(spot('NoneRed'), (0, 255), cover),
                         N('/Gray'): picture(cal, (32, 224), cover)})
        page[N('/Resources')] = Dict({N('/XObject'): pictures, N('/ColorSpace'): Dict({N('/Blank'): blank})})
        # The four inline samples start with the bytes EI. The two
        # following pictures must still be read, including their coverage.
        page[N('/Contents')] = writer._add_object(stream("""
            0 0 1 rg 0 0 160 24 re f
            q 20 0 0 20 2 2 cm /Plain Do Q
            q 20 0 0 20 26 2 cm /Masked Do Q
            q 20 0 0 20 50 2 cm /Index Do Q
            q 20 0 0 20 74 2 cm BI /CS /Blank /W 4 /H 1 /BPC 8 ID EInk EI Q
            q 20 0 0 20 98 2 cm /Real Do Q
            q 20 0 0 20 122 2 cm /Gray Do Q
        """))
        writer.write(path)
        return

    if case == 'nested-layers':
        writer.pdf_header = '%PDF-1.7'
        layers = [writer._add_object(Dict({N('/Type'): N('/OCG'), N('/Name'): TextStringObject(label)}))
                  for label in ('Print', 'Details', 'Hidden')]
        config = Dict({N('/Order'): ArrayObject(layers), N('/OFF'): ArrayObject([layers[2]])})
        writer.root_object[N('/OCProperties')] = Dict({N('/OCGs'): ArrayObject(layers), N('/D'): config})

        def panel(layer, content, child=None, fade=1):
            extra = {}
            if child:
                extra['XObject'] = Dict({N('/Child'): child})
                extra['ExtGState'] = Dict({N('/Fade'): Dict({N('/ca'): FloatObject(fade)})})
            item = form('Sunset', '/P cs ' + content, **extra)
            item.get_object()[N('/OC')] = layers[layer]
            item.get_object()[N('/Group')] = Dict({N('/S'): N('/Transparency'), N('/I'): BooleanObject(True),
                                                   N('/CS'): N('/DeviceCMYK')})
            return item

        # Each child has its own /OC. A sibling after Do returns to the
        # parent layer, with the parent's opacity and visibility.
        inner = panel(2, '.4 scn 104 4 16 16 re f .5 scn 128 4 16 16 re f')
        mid = panel(1, '.3 scn 80 4 16 16 re f q /Fade gs /Child Do Q .6 scn 152 4 16 16 re f', inner, .75)
        outer = panel(1, '.2 scn 56 4 16 16 re f q /Fade gs /Child Do Q .7 scn 176 4 16 16 re f', mid, .25)
        page[N('/Resources')] = Dict({N('/ColorSpace'): Dict({N('/P'): spot('Sunset')}),
                                      N('/XObject'): Dict({N('/Outer'): outer}),
                                      N('/ExtGState'): Dict({N('/Half'): Dict({N('/ca'): FloatObject(.5)})}),
                                      N('/Properties'): Dict({N('/L'): layers[0], N('/D'): layers[1], N('/H'): layers[2]})})
        page[N('/Contents')] = writer._add_object(stream("""
            /P cs /OC /H BDC .05 scn 8 4 16 16 re f EMC
            /OC /D BDC .1 scn 32 4 16 16 re f EMC
            /OC /L BDC q /Half gs /Outer Do Q .8 scn 200 4 16 16 re f EMC
            /OC /D BDC .9 scn 224 4 16 16 re f EMC
            1 scn 248 4 16 16 re f
        """))
        appearance = form('Sunset', '/P cs .95 scn 272 4 16 16 re f')
        note = Dict({N('/Type'): N('/Annot'), N('/Subtype'): N('/Stamp'), N('/Rect'): numbers(0, 0, 320, 24),
                     N('/AP'): Dict({N('/N'): appearance})})
        page[N('/Annots')] = ArrayObject([writer._add_object(note)])
        writer.write(path)
        return

    if case == 'layer-opacity':
        # One isolated group covers two overlapping pictures and a path.
        # Its first child is an ordinary Form with its own layer.
        writer.pdf_header = '%PDF-1.7'
        layers = [writer._add_object(Dict({N('/Type'): N('/OCG'), N('/Name'): TextStringObject(label)}))
                  for label in ('Print', 'Details')]
        writer.root_object[N('/OCProperties')] = Dict({N('/OCGs'): ArrayObject(layers),
                                                       N('/D'): Dict({N('/Order'): ArrayObject(layers)})})
        image = DecodedStreamObject()
        image.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Image'), N('/Width'): NumberObject(2),
                      N('/Height'): NumberObject(1), N('/BitsPerComponent'): NumberObject(8),
                      N('/ColorSpace'): spot('Sunset')})
        image.set_data(bytes([64, 192]))
        picture = writer._add_object(image)
        inner = form('Sunset', 'q 40 0 0 16 4 4 cm /Pic Do Q', XObject=Dict({N('/Pic'): picture}))
        inner.get_object()[N('/OC')] = layers[1]
        panel = form('Sunset', '/Nested Do q /Fade gs 40 0 0 16 24 4 cm /Pic Do Q /P cs .600001 scn 48 4 40 16 re f',
                     XObject=Dict({N('/Nested'): inner, N('/Pic'): picture}),
                     ExtGState=Dict({N('/Fade'): Dict({N('/ca'): FloatObject(.8)})}))
        panel.get_object()[N('/Group')] = Dict({N('/S'): N('/Transparency'), N('/I'): BooleanObject(True),
                                               N('/CS'): N('/DeviceCMYK')})
        half = Dict({N('/ca'): FloatObject(.5), N('/CA'): FloatObject(.25)})
        page[N('/Resources')] = Dict({N('/ColorSpace'): Dict({N('/P'): spot('Sunset')}),
                                      N('/XObject'): Dict({N('/Panel'): panel}),
                                      N('/ExtGState'): Dict({N('/Half'): half}),
                                      N('/Properties'): Dict({N('/L'): layers[0], N('/D'): layers[1]})})
        page[N('/Contents')] = writer._add_object(stream(
            '/OC /L BDC q /Half gs /Panel Do Q /P cs .3 scn 96 4 24 16 re f EMC'))
        writer.write(path)
        return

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


def verify_nested_layers(path, root, svg, swatches):
    ink = '{http://www.inkscape.org/namespaces/inkscape}'
    found = {}

    def visit(node, layers=(), opacity=1, hidden=False):
        if node.tag == svg + 'defs':
            return
        css = style(node)
        if node.get(ink + 'groupmode') == 'layer':
            layers += (node.get(ink + 'label'),)
        hidden = hidden or css.get('display') == 'none'
        opacity *= float(node.get('opacity', css.get('opacity', 1)))
        if node.tag == svg + 'path':
            name, tint = swatches[link(css['fill'])]
            assert name == 'Sunset' and tint not in found, (path, name, tint)
            found[tint] = (layers, opacity * float(css['fill-opacity']), hidden)
        for child in node:
            visit(child, layers, opacity, hidden)

    visit(root)
    first = ('Print', 'Details')
    second = first + ('Details',)
    third = second + ('Hidden',)
    expected = {.05: (('Hidden',), 1, True), .1: (('Details',), 1, False), .2: (first, .5, False),
                .3: (second, .125, False), .4: (third, .09375, True), .5: (third, .09375, True),
                .6: (second, .125, False), .7: (first, .5, False), .8: (('Print',), 1, False),
                .9: (('Details',), 1, False), 1: ((), 1, False), .95: (('1 - Annotations',), 1, False)}
    # Decimal percentages can differ in the last binary digit on conversion.
    # Require every tint once and the exact layer chain, alpha and visibility.
    assert len(found) == len(expected), (path, found)
    for actual, wanted in zip(sorted(found), sorted(expected)):
        assert math.isclose(actual, wanted, rel_tol=0, abs_tol=1e-12), (path, actual, wanted)
        assert found[actual] == expected[wanted], (path, actual, found[actual], expected[wanted])
    # Both page uses of Details share a layer. Nested occurrences have
    # independent positions and can never capture the page's later paint.
    assert sum(node.get(ink + 'label') == 'Details' for node in root) == 1, path


def verify_layer_opacity(path, root, svg, proof, swatches):
    # Separate half opacities would double-paint the overlap. Require one
    # shared compositing boundary, independent child opacity, and a sibling
    # outside that boundary after Q.
    panels = [g for g in root.iter(svg + 'g') if math.isclose(float(g.get('opacity', 1)), .5, abs_tol=1e-5)]
    assert len(panels) == 1, (path, 'expected one half-opacity group', len(panels))
    panel, = panels
    parents = {child: parent for parent in root.iter() for child in parent}

    def check_opacity(node, expected):
        # The writer can place the individual .8 on an enclosing Form.
        # Require every non-unit opacity, in order, up to the SVG root.
        values = []
        while node is not None:
            opacity = float(style(node).get('opacity', node.get('opacity', 1)))
            if opacity != 1:
                values.append(opacity)
            node = parents.get(node)
        assert len(values) == len(expected), (path, values)
        for value, wanted in zip(values, expected):
            assert math.isclose(value, wanted, abs_tol=1e-5), (path, values, expected)

    pictures = list(root.iter(svg + 'image'))
    assert len(pictures) == 2 and list(panel.iter(svg + 'image')) == pictures, path
    for image, opacities in zip(pictures, ((.5,), (.8, .5))):
        assert image.get(proof + 'ink') == 'Sunset' and image.get(proof + 'samples'), path
        check_opacity(image, opacities)
    paths = [node for group in root if group.tag != svg + 'defs' for node in group.iter(svg + 'path')]
    assert len(paths) == 2 and list(panel.iter(svg + 'path')) == paths[:1], path
    check_opacity(paths[0], (.5,))
    check_opacity(paths[1], ())
    for node, tint in zip(paths, (.600001, .3)):
        css = style(node)
        assert float(node.get('opacity', 1)) == float(css.get('fill-opacity', 1)) == 1, path
        name, value = swatches[link(css['fill'])]
        assert name == 'Sunset' and math.isclose(value, tint, rel_tol=0, abs_tol=1e-12), (path, name, value)
    if path.name == 'opened.svg':
        label = '{http://www.inkscape.org/namespaces/inkscape}label'
        layers = {g.get(label): g for g in root.iter(svg + 'g') if g.get(label)}
        assert panel in layers['Print'].iter() and paths[1] in layers['Print'].iter(), path
        assert list(layers['Details'].iter(svg + 'image')) == pictures[:1], path


def verify(path, expected):
    svg = '{http://www.w3.org/2000/svg}'
    proof = '{urn:x-proof:document:1}'
    root = ET.parse(path).getroot()
    swatches = {node.get('id'): (node.get(proof + 'ink'), float(node.get(proof + 'ink-tint', '1')))
                for node in root.iter(svg + 'linearGradient') if node.get(proof + 'ink')}
    if path.parent.name in ('stencil', 'stencil1'):
        from base64 import b64decode
        from io import BytesIO
        from PIL import Image

        masks = {mask.get('id'): mask for mask in root.iter(svg + 'mask')}
        paints = [node for group in root if group.tag != svg + 'defs' for node in group.iter()
                  if node.tag in (svg + 'rect', svg + 'image')]
        single = path.parent.name == 'stencil1'
        if single:
            # Only the first and fourth stencils paint. Hard masks stay
            # attached to all four pictures, even at zero coverage.
            tags = ['rect', 'image', 'image', 'image', 'rect', 'image', 'rect']
            coverage = iter(([255], [0], [0], [255]))
        else:
            tags = ['rect', 'image'] * 4
            coverage = iter([[0, 255]] * 4 + [[255, 0]] * 4)
        assert [node.tag for node in paints] == [svg + tag for tag in tags], (path, [n.tag for n in paints])
        for i, node in enumerate(paints):
            if node.tag == svg + 'rect':
                name, tint = swatches[link(style(node)['fill'])]
                want = .25 if single and i == len(paints) - 1 else .999999
                assert name == 'Tint' and abs(tint - want) < 1e-12, (path, i, name, tint)
                if single:
                    assert 'mask' not in node.attrib, (path, i)
                    continue
            image, = masks[link(node.attrib['mask'])].iter(svg + 'image')
            href = image.get('href') or image.attrib['{http://www.w3.org/1999/xlink}href']
            with Image.open(BytesIO(b64decode(href.split(',', 1)[1]))) as png:
                want = bytes(next(coverage))
                assert png.size == (len(want), 1) and png.convert('L').tobytes() == want, (path, i, png.tobytes())
        return
    if path.parent.name == 'nonmarking':
        from base64 import b64decode
        from io import BytesIO
        from PIL import Image

        images = [image for child in root if child.tag != svg + 'defs' for image in child.iter(svg + 'image')]
        assert len(images) == 2, (path, 'expected only the real ink and calibrated gray', len(images))
        if path.name == 'converted.svg':
            assert not swatches and all(proof + 'samples' not in n.attrib for n in images), path
            return
        real, gray = images
        assert not list(root.iter(svg + 'mask')), path
        assert real.get(proof + 'ink') == 'NoneRed' and real.get(proof + 'samples'), path
        assert gray.get(proof + 'calibrated-gray') == gray.attrib[proof + 'samples-for'], path
        for node in images:
            href = node.get('href') or node.attrib['{http://www.w3.org/1999/xlink}href']
            with Image.open(BytesIO(b64decode(href.split(',', 1)[1]))) as png:
                assert png.getchannel('A').tobytes() == bytes([64, 192]), path
        return
    if path.parent.name == 'nested-layers':
        return verify_nested_layers(path, root, svg, swatches)
    if path.parent.name == 'layer-opacity':
        return verify_layer_opacity(path, root, svg, proof, swatches)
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
    cases = ('tints', 'forms', 'text', 'tiles', 'tile-masks', 'layer-opacity', 'nested-layers', 'nonmarking',
             'stencil', 'stencil1')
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
        if case == 'nested-layers':
            steps.append(('source.pdf', 'xobject.svg'))
        if case in ('text', 'tiles', 'nonmarking'):
            steps.append(('source.pdf', 'converted.svg'))
        if case in ('tints', 'forms', 'tiles', 'layer-opacity'):
            steps.extend([('opened.svg', 'again.pdf'), ('again.pdf', 'again.svg')])
        for source, target in steps:
            options = ['--pdf-font-strategy=keep'] if case == 'text' else []
            if case in ('layer-opacity', 'nested-layers') and target == 'opened.svg':
                options.append('--pdf-group-by=layer')
            if target == 'converted.svg':
                options.append('--pdf-convert-colors')
            result = subprocess.run([args.inkscape.resolve(), source, *options, '--export-filename=' + target], cwd=cwd,
                                    env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
            log = result.stdout + result.stderr
            (cwd / (target + '.log')).write_bytes(log)
            assert result.returncode == 0 and b'Error [' not in log, (case, target, log[-600:])
            if case == 'nonmarking':
                assert b"got 'EI' operator" not in log and b'Unknown operator' not in log, log[-600:]
            if target.endswith('.svg'):
                verify(cwd / target, expected)
        print('PASS PDF solid ink', case, flush=True)


if __name__ == '__main__':
    main()

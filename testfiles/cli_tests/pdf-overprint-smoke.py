"""Headless, synthetic path and text overprint tests on ordinary PDF and native Illustrator pages."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image, ImageChops, ImageFilter, ImageOps
from pypdf import PdfReader
from pypdf.generic import ContentStream


def control():
    def ink(name, tint):
        return (f'<linearGradient id="{name}{tint}" inkscape:swatch="solid" proof:ink="{name}" '
                f'proof:ink-tint="{tint}" proof:ink-alternate="device-cmyk(1 0 0 0)">'
                f'<stop stop-color="device-cmyk({tint} 0 0 0)"/></linearGradient>')

    yellow = 'device-cmyk(0 0 1 0)'
    defs = ink('SpotS', 0) + ink('SpotS', 1) + ink('SpotT', 1)
    defs += f'<rect id="original" width="44" height="44" fill="{yellow}" proof:overprint="fill"/>'
    body = '<rect id="base" width="880" height="80" fill="device-cmyk(.2 .6 0 0)"/>'
    for i, flags in enumerate(('fill', '', 'stroke', 'fill', 'fill stroke', 'fill', 'fill', 'fill', 'fill', 'fill')):
        op = f' proof:overprint="{flags}"' if flags else ''
        if i == 5:
            op += ' proof:overprint-mode="0"'
        if i in (7, 8, 9):
            body += f'<rect x="{80*i}" width="80" height="80" fill="url(#SpotS1)"/>'
        if i == 8:
            body += '<rect x="640" width="80" height="80" fill="url(#SpotT1)" proof:overprint="fill"/>'
        colour = {6: 'url(#SpotS1)', 8: 'url(#SpotS0)', 9: 'url(#SpotT1)'}.get(i, yellow)
        stroke = ' stroke="device-cmyk(0 0 0 1)" stroke-width="16"' if i in (2, 3, 4) else ''
        body += f'<rect id="r{i}" x="{80*i+18}" y="18" width="44" height="44" fill="{colour}"{stroke}{op}/>'
    body += '<use id="copy" xlink:href="#original" transform="translate(818,18)"/>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1" '
            'width="880" height="80" viewBox="0 0 880 80" proof:color-mode="CMYK">'
            f'<defs>{defs}</defs>{body}</svg>')


def states(filename, text=False):
    reader = PdfReader(filename, strict=True)
    page = reader.pages[0]
    group = page['/Group']
    assert group['/CS'] == '/DeviceCMYK' and not group['/I'].value and not group['/K'].value
    assert b'/op2' not in filename.read_bytes()

    def scan(stream, res):
        current = None
        stack = []
        for args, op in ContentStream(stream, reader).operations:
            if op == b'q':
                stack.append(current)
            elif op == b'Q':
                current = stack.pop()
            elif op == b'gs':
                gs = res['/ExtGState'][args[0]]
                if '/op' in gs or '/OP' in gs:
                    assert gs['/OP'].value == gs['/op'].value
                    current = (gs['/op'].value, int(gs['/OPM']))
            elif op == b'Do':
                form = res['/XObject'][args[0]]
                if form['/Subtype'] == '/Form':
                    yield from scan(form, form['/Resources'])
            elif op in ((b'TJ', b'Tj') if text else (b'f', b'f*', b'S', b's')):
                yield current
    return list(scan(page.get_contents(), page['/Resources']))


def nested(reverse):
    def yellow(name, i, attrs='', op=True):
        flags = 'proof:overprint="fill"' if op else ''
        return (f'<rect id="{name}" x="{80*i+20}" y="20" width="40" height="40" '
                f'fill="device-cmyk(0 0 1 0)" {flags} {attrs}/>')

    def clone(name, source, offset, attrs=''):
        return f'<use id="{name}" xlink:href="#{source}" transform="translate({offset*80},0)" {attrs}/>'

    cells = [
        ('plain', yellow('plain', 0)),
        ('group', f'<g id="g1">{yellow("ingroup", 1)}</g>'),
        ('clipgroup', f'<g id="g2" clip-path="url(#c)">{yellow("inclip", 2)}</g>'),
        ('ownclip', yellow('ownclip', 3, 'clip-path="url(#c)"')),
        ('sublayer', f'<g id="sub" inkscape:groupmode="layer" inkscape:label="Sub">{yellow("insub", 4)}</g>'),
        ('src', f'<g id="src">{yellow("insrc", 5)}</g>'),
        ('copy', clone('copy', 'src', 1)),
        ('link', f'<a id="link" xlink:href="https://example.com">{yellow("inlink", 7)}</a>'),
        ('alpha', yellow('alpha', 8, 'fill-opacity=".5"')),
        ('psrc', yellow('psrc', 9)),
        ('pcopy', clone('pcopy', 'psrc', 1)),
        ('ocopy', '<use id="ocopy" xlink:href="#ord" x="880"/>'),
        ('faded', clone('faded', 'src', 7, 'opacity=".5"')),
        ('twice', clone('twice', 'copy', 7)),
        ('wrapped', '<g opacity=".5">' + clone('wrapped', 'src', 9) + '</g>'),
        ('layercopy', clone('layercopy', 'sub', 11)),
        ('knockcopy', clone('knockcopy', 'src', 11, 'proof:overprint-fill="false"')),
        ('newcopy', '<g><g>' + clone('newcopy', 'knockcopy', 1, 'proof:overprint-fill="true"') + '</g></g>'),
    ]
    width = len(cells) * 80
    content = ''.join(s for _, s in (reversed(cells) if reverse else cells))
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
           f'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1" '
           f'width="{width}" height="80" viewBox="0 0 {width} 80" proof:color-mode="CMYK">'
           f'<defs><clipPath id="c"><rect width="{width}" height="80"/></clipPath>{yellow("ord", 0, op=False)}</defs>'
           f'<g id="L1" inkscape:groupmode="layer" inkscape:label="Base">'
           f'<rect width="{width}" height="80" fill="device-cmyk(.2 .6 0 0)"/></g>'
           f'<g id="L2" inkscape:groupmode="layer" inkscape:label="Top">{content}</g></svg>')
    return svg, [name for name, _ in cells]


def form_blend_control(out, inkscape, run, check):
    from base64 import b64encode
    from io import BytesIO
    from pypdf import PdfWriter
    from pypdf.generic import (ArrayObject, BooleanObject, DecodedStreamObject, DictionaryObject, NameObject,
                               NumberObject)

    pixels = Image.new('RGB', (32, 16), 'red')
    pixels.paste('blue', (16, 0, 32, 16))
    png = BytesIO()
    pixels.save(png, 'PNG')
    # The exporter puts the blend on the call to an isolated Form. In the
    # middle panel two overlapping paints and a letter must composite once.
    source, pdf = out / 'forms.svg', out / 'forms.pdf'
    source.write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
        'xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK" width="436" height="40">'
        '<defs><clipPath id="half"><rect x="280" width="12" height="40"/></clipPath></defs>'
        '<rect width="436" height="40" fill="#fc0"/>'
        '<rect x="4" width="24" height="32" fill="#06c" style="mix-blend-mode:screen"/>'
        '<g opacity=".5" style="mix-blend-mode:multiply">'
        '<rect x="32" width="28" height="32" fill="#0ff"/>'
        '<rect x="48" width="28" height="32" fill="#f0f"/>'
        '<text x="80" y="28" font-family="Arial" font-size="24" fill="#06c" fill-opacity=".5">A</text></g>'
        '<g style="mix-blend-mode:overlay">'
        '<rect x="104" width="24" height="32" fill="#06c" style="mix-blend-mode:darken"/></g>'
        '<rect x="136" width="24" height="32" fill="#06c" opacity=".25" style="mix-blend-mode:lighten"/>'
        '<rect x="168" width="32" height="32" fill="#06c" opacity=".5"/>'
        # Only this flat process fill overprints. It must remain outside
        # the isolated and blended groups when the page is reopened.
        '<rect x="210" width="32" height="32" fill="device-cmyk(0 0 1 0)" proof:overprint="fill"/>'
        # A single Multiply must see transparency in the first group, orange
        # through the ordinary clip, and only its sibling in the third group.
        '<g style="isolation:isolate">'
        '<rect x="248" width="24" height="32" fill="#0ff" style="mix-blend-mode:multiply"/></g>'
        '<g clip-path="url(#half)">'
        '<rect x="280" width="24" height="32" fill="#0ff" style="mix-blend-mode:multiply"/></g>'
        '<g style="isolation:isolate"><rect x="314" width="24" height="32" fill="#f0f"/>'
        '<rect x="326" width="24" height="32" fill="#0ff" style="mix-blend-mode:multiply"/></g>'
        '<g style="isolation:isolate"><image x="364" y="8" width="32" height="16" '
        f'xlink:href="data:image/png;base64,{b64encode(png.getvalue()).decode()}"/></g>'
        '<rect x="408" width="24" height="32" fill="#0ff"/></svg>', encoding='utf-8')
    run('forms', inkscape, source, f'--export-filename={pdf}')
    original = states(pdf)
    off = (False, 1)
    # states() visits path paints only. The second Form adds one ordinary fill.
    first_form = [off] * 7 + [(True, 1)] + [off] * 5

    # The first isolated Form wraps the whole page. The next one has a
    # cyan backdrop, so its magenta Multiply would turn blue without isolation.
    def obj(**pairs):
        return DictionaryObject({NameObject('/' + k): v for k, v in pairs.items()})

    writer = PdfWriter()
    page = writer.add_page(PdfReader(pdf, strict=True).pages[0])
    overlay = DecodedStreamObject()
    overlay.update(obj(Type=NameObject('/XObject'), Subtype=NameObject('/Form'),
                       BBox=ArrayObject(NumberObject(x) for x in (312, 12, 321, 24)),
                       Group=obj(S=NameObject('/Transparency'), I=BooleanObject(True)),
                       Resources=obj(ExtGState=obj(M=obj(BM=NameObject('/Multiply'))))))
    overlay.set_data(b'/M gs 1 0 1 rg 312 12 9 12 re f')
    page['/Resources']['/XObject'][NameObject('/Overlay')] = writer._add_object(overlay)
    content = DecodedStreamObject()
    content.set_data(page.get_contents().get_data() + b'\nq /Overlay Do Q\n')
    page[NameObject('/Contents')] = writer._add_object(content)
    pdf = out / 'sequential.pdf'
    writer.write(pdf)

    svg = '{http://www.w3.org/2000/svg}'
    proof = '{urn:x-proof:document:1}'
    multiply = (('multiply', .5),)
    isolated = (('isolate', 1),)
    child = (('multiply', 1),)
    expected = [('path', (), 1), ('path', (('screen', 1),), 1),
                ('path', multiply, 1), ('path', multiply, 1), ('A', multiply, .5),
                ('path', (('overlay', 1), ('darken', 1)), 1),
                ('path', (('lighten', .25),), 1), ('path', (('normal', .5),), 1), ('path', (), 1),
                ('path', isolated + child, 1), ('path', child, 1), ('path', isolated, 1),
                ('path', isolated + child, 1), ('image', isolated, 1), ('path', (), 1),
                ('path', isolated + child, 1)]
    for mode in ('xobject', 'layer'):
        saved = out / f'{mode}.svg'
        run(mode, inkscape, pdf, '--pdf-font-strategy=keep', f'--pdf-group-by={mode}', f'--export-filename={saved}')
        paints, panels, flags = [], [], []

        def visit(node, groups=()):
            if node.tag == svg + 'defs':
                return
            css = dict(part.split(':', 1) for part in node.get('style', '').split(';') if ':' in part)
            blend = css.get('mix-blend-mode', 'normal')
            alpha = round(float(css.get('opacity', node.get('opacity', 1))), 4)
            if css.get('isolation', node.get('isolation')) == 'isolate':
                assert node.tag == svg + 'g', (mode, node.attrib)
                groups += isolated
            if blend != 'normal' or alpha != 1:
                groups += ((blend, alpha),)
            if blend == 'multiply' and alpha == .5:
                panels.append(node.tag)
            if proof + 'overprint' in node.attrib:
                flags.append((len(paints), node.get(proof + 'overprint'), node.get(proof + 'overprint-mode')))
            if node.tag == svg + 'image':
                paints.append(('image', groups, 1))
            if node.tag in (svg + 'path', svg + 'tspan'):
                fill = float(css.get('fill-opacity', node.get('fill-opacity', 1)))
                paints.append(('path' if node.tag == svg + 'path' else node.text, groups, round(fill, 4)))
            for child in node:
                visit(child, groups)

        visit(ET.parse(saved).getroot())
        check(mode + ' blend, opacity, nested Form and plain siblings', paints == expected, paints)
        check(mode + ' one shared compositing group for paths and type', panels == [svg + 'g'], panels)
        preview = out / f'{mode}.png'
        log = run(mode + '-preview', inkscape, saved, '--export-dpi=96', '--export-type=png,pdf')
        reprinted = states(saved.with_suffix('.pdf'))
        # The SVG list also includes the letter before the overprinting path.
        check(mode + ' flat CMYK fill still overprints after reopening and reprinting',
              original == first_form and flags == [(8, 'fill', '1')] and reprinted == first_form + [off]
              and b'left off' not in log, (original, flags, reprinted))
        with Image.open(preview) as image:
            rgb = image.convert('RGB')
        # A CMYK document previews these RGB paints through its press profile.
        # The unblended patches define the expected colours in that preview.
        assert rgb.size == (436, 40)
        orange, cyan, magenta = (rgb.getpixel((x, 16)) for x in (361, 410, 320))
        assert orange[0] > orange[2] + 100 and cyan[2] > cyan[0] + 60 and magenta[0] > magenta[1] + 50

        def multiply(a, b):
            return tuple(round(x * y / 255) for x, y in zip(a, b))

        samples = {260: cyan, 286: multiply(orange, cyan), 298: orange, 332: multiply(magenta, cyan),
                   344: cyan, 372: (255, 0, 0), 388: (0, 0, 255), 399: orange, 420: magenta}
        observed = {x: rgb.getpixel((x, 16)) for x in samples}
        check(mode + ' isolated and clipped backdrops and picture placement',
              all(abs(a - b) <= 1 for x, target in samples.items()
                  for a, b in zip(observed[x], target)), observed)


def placement_control(filename):
    from pypdf import PdfWriter
    from pypdf.generic import ArrayObject, BooleanObject, DecodedStreamObject, DictionaryObject, NameObject, NumberObject

    def obj(**pairs):
        return DictionaryObject({NameObject('/' + k): v for k, v in pairs.items()})

    def flags(fill, stroke, mode=1):
        return obj(op=BooleanObject(fill), OP=BooleanObject(stroke), OPM=NumberObject(mode))

    writer = PdfWriter()
    page = writer.add_blank_page(width=300, height=180)
    states = obj(F=flags(True, False), S=flags(False, True), Z=flags(False, True, 0), M=obj(BM=NameObject('/Multiply')))
    font = obj(Type=NameObject('/Font'), Subtype=NameObject('/Type1'), BaseFont=NameObject('/Helvetica'))
    form = DecodedStreamObject()
    form.set_data(b'BT /Font 12 Tf 2 Tr 10 145 Td (A) Tj /Z gs 24 0 Td (B) Tj ET')
    form.update(obj(Type=NameObject('/XObject'), Subtype=NameObject('/Form'),
                    BBox=ArrayObject(NumberObject(x) for x in (0, 0, 300, 180)),
                    Resources=obj(ExtGState=states, Font=obj(Font=writer._add_object(font)))))
    page[NameObject('/Resources')] = obj(ExtGState=states, XObject=obj(Text=writer._add_object(form)))
    content = DecodedStreamObject()
    # Each pair has identical local path commands. Only matching placements,
    # clips, blend and overprint mode can share one editable object.
    content.set_data(b"""
        0 0 1 0 k 0 0 0 1 K 2 w
        q /F gs 1 0 0 1 10 20 cm 0 0 20 20 re f Q
        q /S gs 1 0 0 1 80 20 cm 0 0 20 20 re S Q
        /F gs 10 60 20 20 re f
        q 0 55 20 30 re W n /S gs 10 60 20 20 re S Q
        q 60 55 20 30 re W n /S gs 70 60 20 20 re S Q
        /F gs 70 60 20 20 re f
        q /M gs /F gs 110 60 20 20 re f Q /S gs 110 60 20 20 re S
        /F gs 160 60 20 20 re f q /M gs /S gs 160 60 20 20 re S Q
        q 1 0 0 1 10 100 cm /F gs 0 0 20 20 re f /S gs 0 0 20 20 re S Q
        q 65 95 15 30 re W n
            q /S gs 70 100 20 20 re S Q /F gs 70 100 20 20 re f
        Q
        /F gs 110 100 20 20 re f /Z gs 110 100 20 20 re S
        /F gs /Text Do 160 100 20 20 re B
    """)
    page[NameObject('/Contents')] = writer._add_object(content)
    writer.write(filename)


def shaded_control(filename):
    from pypdf import PdfWriter
    from pypdf.generic import (ArrayObject, BooleanObject, DecodedStreamObject, DictionaryObject, FloatObject,
                               NameObject, NumberObject)

    def obj(**fields):
        return DictionaryObject({NameObject('/' + k): v for k, v in fields.items()})

    def nums(*values):
        return ArrayObject(NumberObject(v) for v in values)

    def ramp(start, end):
        return obj(FunctionType=NumberObject(2), Domain=nums(0, 1), C0=nums(*start), C1=nums(*end), N=NumberObject(1))

    def shade(space, function, radial=False):
        return obj(ShadingType=NumberObject(3 if radial else 2), ColorSpace=space, Function=function,
                   Coords=nums(45, 75, 0, 45, 75, 15) if radial else nums(30, 120, 60, 120),
                   Extend=ArrayObject([BooleanObject(True), BooleanObject(True)]))

    writer = PdfWriter()
    page = writer.add_blank_page(width=300, height=180)
    cmyk = NameObject('/DeviceCMYK')
    process = ramp((0, 0, 1, 0), (0, 1, 0, 0))
    tint = ramp((0,), (1,))
    alternate = ramp((0, 0, 0, 0), (1, 0, 0, 0))
    spot = ArrayObject([NameObject('/Separation'), NameObject('/Foil'), cmyk, alternate])
    cyan = ArrayObject([NameObject('/DeviceN'), ArrayObject([NameObject('/Cyan')]), cmyk, alternate])
    shades = obj(Ax=shade(cmyk, process), Rad=shade(cmyk, process, True), Ink=shade(spot, tint),
                 Plate=shade(cyan, tint), RGB=shade(NameObject('/DeviceRGB'), ramp((1, 1, 0), (1, 0, 0))))

    def group(box, contents):
        stream = DecodedStreamObject()
        stream.set_data(contents)
        stream.update(obj(Type=NameObject('/XObject'), Subtype=NameObject('/Form'), BBox=nums(*box),
                          Group=obj(S=NameObject('/Transparency'), CS=cmyk, I=BooleanObject(True)),
                          Resources=obj(Shading=shades)))
        return writer._add_object(stream)

    panel = group((10, 10, 60, 40), b'/Ax sh')
    mask = group((90, 10, 120, 40), b'/Ax sh')
    states = obj(F=obj(op=BooleanObject(True), OPM=NumberObject(0)),
                 O=obj(op=BooleanObject(True), OPM=NumberObject(1)),
                 S=obj(OP=BooleanObject(True), op=BooleanObject(False), OPM=NumberObject(1)),
                 H=obj(ca=FloatObject(.4), CA=FloatObject(.7)), M=obj(BM=NameObject('/Multiply')),
                 Mask=obj(SMask=obj(S=NameObject('/Luminosity'), G=mask)))
    page[NameObject('/Resources')] = obj(ExtGState=states, Shading=shades, XObject=obj(Panel=panel))
    contents = DecodedStreamObject()
    contents.set_data(b"""
        4 w 0 0 0 1 K
        q /S gs 1 0 0 1 24 0 cm 40 80 40 -40 re S Q
        q /F gs 30 120 30 30 re W n /Ax sh Q
        q /S gs .75 0 0 -.75 0 180 cm 120 40 40 40 re S Q
        q /O gs /H gs 90 150 30 -30 re W n /Ax sh Q
        q /F gs /H gs /M gs 165 120 30 30 re W n /Ax sh Q
        q /F gs 30 60 30 30 re W n /Rad sh Q
        q 95 60 30 30 re W n /Ax sh Q
        q /S gs /H gs 165 60 30 30 re W n /Rad sh Q
        q /O gs 230 120 30 30 re W n /Ink sh Q
        q /F gs 230 60 30 30 re W n /Plate sh Q
        q /O gs /M gs 230 10 30 30 re W n /RGB sh Q
        q /H gs /Panel Do Q
        q /F gs /Mask gs /H gs 90 10 30 30 re W n /Ax sh Q
    """)
    page[NameObject('/Contents')] = writer._add_object(contents)
    writer.write(filename)


def path_probes():
    # Six plate amounts, in C M Y K S T order. Probe the fill and both halves of each stroke.
    return {
        'fill': (40, '261000'), 'following ordinary': (120, '001000'),
        'stroke only outside': (174, '260100'), 'stroke only inside': (182, '001100'),
        'stroke only centre': (200, '001000'), 'fill only centre': (280, '261000'),
        'fill only stroke': (262, '000100'), 'both inside': (342, '261100'),
        'mode zero': (440, '001000'), 'spot over process': (520, '260010'),
        'process over spot': (600, '001010'), 'named zero': (680, '000001'),
        'omitted spot': (760, '000011'), 'clone': (840, '261000'),
    }


def sampled_planes(out, inkscape, gs, env, run, check, only=None):
    names = ('Cyan', 'Magenta', 'Yellow', 'Black', 'SpotS', 'SpotT')

    def read_planes(folder, size, dpi, expected, status='complete'):
        root = ET.parse(folder / 'plates.xml').getroot()
        assert root.tag == 'plates' and root.get('status') == status, root.attrib
        assert (int(root.get('width')), int(root.get('height'))) == size and float(root.get('dpi')) == dpi
        records = root.findall('plate')
        assert [record.get('name') for record in records] == list(expected), root.attrib
        assert root.find('unknown').get('file') == 'unknown.tif'
        images = {}
        for i, record in enumerate(records):
            assert record.get('index') == str(i) and record.get('file') == f'plate-{i}.tif'
            with Image.open(folder / record.get('file')) as image:
                assert image.size == size and image.tag_v2[262] == 0
                assert tuple(round(x, 3) for x in image.info['dpi']) == (dpi, dpi)
                images[record.get('name')] = image.convert('L')
        with Image.open(folder / 'unknown.tif') as image:
            assert image.size == size and image.tag_v2[262] == 1
            unknown = image.convert('L')
        if status == 'complete':
            assert not unknown.getbbox(), unknown.getbbox()
        # Compare the unquantized sum with the independent 8-bit readings.
        # At most four half-steps can be lost to TIFF rounding.
        summary = root.find('process-coverage')
        assert summary is not None, folder
        missing = unknown.histogram()[255]
        count = size[0] * size[1] - missing
        assert int(summary.get('assessed-pixels')) == count
        assert int(summary.get('unknown-pixels')) == missing
        keys = ('peak-percent', 'peak-x', 'peak-y')
        if count:
            peak = float(summary.get(keys[0]))
            x, y = (int(summary.get(key)) for key in keys[1:])
            assert 0 <= peak <= 400 and 0 <= x < size[0] and 0 <= y < size[1]
            assert not unknown.getpixel((x, y))
            components = [images[name].tobytes() for name in names[:4]]
            values = [sum(255 - v for v in channels) * 100 / 255 if not mask else -1
                      for *channels, mask in zip(*components, unknown.tobytes())]
            assert abs(max(values) - peak) <= 200 / 255 + .001, (folder, max(values), peak)
            assert abs(values[y * size[0] + x] - peak) <= 200 / 255 + .001, (folder, x, y, peak)
        else:
            assert all(key not in summary.attrib for key in keys), summary.attrib
        return images, unknown

    def compare(label, svg, size, dpi, expected, page=1):
        doc = out / (label + '.svg')
        doc.write_text(svg, encoding='utf-8')
        folder = out / ('plates-' + label)
        pdf = out / (label + '.pdf')
        run(label, inkscape, doc, f'--actions=export-page:{page};export-dpi:{dpi};export-ink-plates:{folder};'
                                  f'export-filename:{pdf};export-do')
        images, _ = read_planes(folder, size, dpi, expected)
        # Sample the live font at the original pixel centres. Rendering
        # at 3x reduces the influence of grid fitting on its outline.
        scale = 3 if label in ('letters', 'ink-labels', 'text-runs') else 1
        run(label + '-pdf', gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            f'-r{dpi * scale}', f'-sOutputFile={out / label}.tif', pdf)
        for name, plane in images.items():
            with Image.open(out / f'{label}({name}).tif') as reference:
                assert reference.size == tuple(scale * n for n in size)
                other = reference.convert('L')
                if scale != 1:
                    other = other.resize(size, Image.Resampling.NEAREST)
                delta = ImageChops.difference(plane, other)
                if scale == 1 and (label != 'flat' or name.startswith('Spot')):
                    assert delta.getextrema()[1] <= 1, (name, delta.getbbox(), delta.getextrema())
                    continue
                # Ghostscript includes the far pixel on aligned stroke edges.
                # Live glyphs may also be hinted differently along their edges.
                # Require the adjacent values to agree in both directions.
                # A new line across blank paper would fail this comparison.
                for a, b in ((plane, other), (other, plane)):
                    low = ImageChops.subtract(b.filter(ImageFilter.MinFilter(3)), a)
                    high = ImageChops.subtract(a, b.filter(ImageFilter.MaxFilter(3)))
                    assert max(low.getextrema()[1], high.getextrema()[1]) <= 1, (name, delta.getbbox())
        check(label + ' plates versus PDF', True, list(images))
        return images

    def refuse(label, svg, actions):
        result = subprocess.run([inkscape, svg, '--actions=' + actions], env=env, capture_output=True, timeout=60)
        (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
        assert result.returncode == 1 and b'export-ink-plates' in result.stdout + result.stderr, result

    def scene(content, attributes=''):
        return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
                'xmlns:proof="urn:x-proof:document:1" proof:color-mode="CMYK" '
                f'width="300" height="144" viewBox="0 0 150 72" {attributes}>{content}</svg>')

    def compare_partial(label, svg, size, expected):
        doc = out / (label + '.svg')
        doc.write_text(svg, encoding='utf-8')
        folder = out / label
        pdf = out / (label + '.pdf')
        refuse(label, doc, f'export-ink-plates:{folder};export-filename:{pdf};export-do')
        planes, mask = read_planes(folder, size, 96, expected, 'partial')
        run(label + '-pdf', gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            '-r96', f'-sOutputFile={out / label}.tif', pdf)
        for name, plane in planes.items():
            with Image.open(out / f'{label}({name}).tif') as ref:
                assessed = ImageChops.subtract(ImageChops.difference(plane, ref.convert('L')), mask)
                assert assessed.getextrema()[1] <= 1, (label, name, assessed.getbbox(), assessed.getextrema())
        return planes, mask

    def peak_at(folder, expected):
        node = ET.parse(out / folder / 'plates.xml').find('process-coverage')
        actual = (float(node.get('peak-percent')), int(node.get('peak-x')), int(node.get('peak-y')))
        assert actual == expected, (folder, actual, expected)

    if only != 'coverage':
        # Compare the actual holes and stems of live text. The second H is
        # a scaled, overprinting run. The first two letters knock out cyan.
        stock = '<rect width="150" height="72" fill="device-cmyk(.8 0 .2 0)"/>'
        letters = scene(stock + """
            <text x="8" y="56" font-family="Arial" font-size="56" fill="device-cmyk(0 .6 0 .75)">HO</text>
            <text transform="translate(101 5) scale(.7 .9)" y="56" font-family="Arial" font-size="56"><tspan fill="device-cmyk(0 0 0 1)" proof:overprint="fill">H</tspan></text>
            """)
        planes = compare('letters', letters, (600, 288), 192, names[:4])

        def inks_at(planes, x, y):
            return tuple(255 - planes[n].getpixel((4*x, 4*y)) for n in names[:4])

        assert inks_at(planes, 28, 36) == (0, 153, 0, 191), inks_at(planes, 28, 36)
        assert inks_at(planes, 70, 36) == (204, 0, 51, 0), inks_at(planes, 70, 36)
        assert inks_at(planes, 115, 37) == (204, 0, 51, 255), inks_at(planes, 115, 37)

        # Same plate, three tints. The final zero-tint H clears the 60%
        # finishing ink behind it while leaving both process inks alone.
        def foil(key, tint):
            return (f'<linearGradient id="{key}" inkscape:swatch="solid" proof:ink="Foil" '
                    f'proof:ink-tint="{tint}" proof:ink-alternate="device-cmyk(0 0 1 0)">'
                    f'<stop stop-color="device-cmyk(0 0 {tint} 0)"/></linearGradient>')

        labels = scene(stock + '<defs>' + foil('base', '.6') + foil('pale', '.2') + foil('clear', '0') + """
            </defs>
            <rect x="100" width="50" height="72" fill="url(#base)" proof:overprint="fill"/>
            <g font-family="Arial" font-size="56">
              <text x="5" y="56" fill="url(#base)">H</text>
              <text x="55" y="56" fill="url(#pale)" proof:overprint="fill">H</text>
              <text x="105" y="56" fill="url(#clear)" proof:overprint="fill">H</text>
            </g>""")
        planes = compare('ink-labels', labels, (600, 288), 192, (*names[:4], 'Foil'))
        assert inks_at(planes, 25, 36) == (0, 0, 0, 0)
        assert inks_at(planes, 75, 36) == inks_at(planes, 125, 36) == (204, 0, 51, 0)
        assert [255 - planes['Foil'].getpixel((4*x, 144)) for x in (25, 75, 125, 148)] == [153, 51, 0, 153]

        # Inline paints and explicit returns. The second line inherits
        # overprint from the text. The first label mixes all three fills.
        runs = scene(stock + '<defs>' + foil('foil', '.6') + """</defs>
            <g font-family="Arial" font-size="28">
              <text x="5" y="29" fill="device-cmyk(0 .6 0 .75)"><tspan>H</tspan><tspan x="40" fill="device-cmyk(0 0 0 1)" proof:overprint="fill">H</tspan><tspan x="75" fill="url(#foil)">H</tspan></text>
              <text x="115" y="29" style="line-height:32px" fill="device-cmyk(0 0 0 1)" proof:overprint="fill"
                xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"><tspan sodipodi:role="line">H</tspan><tspan sodipodi:role="line">H</tspan></text>
              <text x="5" y="61" fill="device-cmyk(0 .6 0 .75)"><tspan><tspan>H</tspan></tspan><tspan x="40" fill="url(#foil)" proof:overprint="fill">H</tspan></text>
            </g>""")
        planes = compare('text-runs', runs, (600, 288), 192, (*names[:4], 'Foil'))
        for y in (19, 51):
            assert inks_at(planes, 15, y) == (0, 153, 0, 191), inks_at(planes, 15, y)
            assert inks_at(planes, 125, y) == (204, 0, 51, 255), inks_at(planes, 125, y)
        assert inks_at(planes, 50, 19) == (204, 0, 51, 255)
        assert inks_at(planes, 85, 19) == (0, 0, 0, 0)
        assert inks_at(planes, 50, 51) == (204, 0, 51, 0)
        assert planes['Foil'].getpixel((340, 76)) == planes['Foil'].getpixel((200, 204)) == 102

        doc, folder = out / 'unsupported-letters.svg', out / 'unsupported-letters'
        defs = (foil('valid', '.6').replace('Foil', 'Test Ink') +
                foil('process', '.6').replace('Foil', 'Cyan') + foil('ambiguous', '.6') +
                foil('conflict', '.4').replace('device-cmyk(0 0 1 0)', 'device-cmyk(0 1 0 0)'))
        doc.write_text(scene(stock + '<defs>' + defs + """</defs>
            <g font-family="Arial" font-size="28" fill="device-cmyk(0 0 0 1)">
              <text x="6" y="38" text-decoration="underline">H</text>
              <text x="36" y="38" font-family="PROOF Missing Face 729">H</text>
              <text x="66" y="38" stroke="device-cmyk(1 0 0 0)">H</text>
              <text x="96" y="38"><tspan fill="url(#valid)">H</tspan><tspan fill="#0066ff">H</tspan></text>
              <text x="6" y="64" fill="url(#process)">H</text>
              <text x="36" y="64" fill="url(#ambiguous)">H</text>
            </g>"""), encoding='utf-8')
        refuse('unsupported-letters', doc, f'export-ink-plates:{folder}')
        _, mask = read_planes(folder, (300, 144), 96, names[:4], 'partial')
        assert all(mask.getpixel((2*x, 56)) == 255 for x in (16, 46, 76, 106, 126))
        assert all(mask.getpixel((2*x, 108)) == 255 for x in (16, 46))
        assert not mask.crop((120, 112, 300, 144)).getbbox()
        check('uncertain text stays local', True, mask.getbbox())
        if only == 'letter-plates':
            return

    # The first peak is just over 300% across the tile boundary, before
    # quantizing any TIFF. The finishing ink must not raise the CMYK sum.
    coverage = scene("""
        <defs><linearGradient id="foil" inkscape:swatch="solid" proof:ink="Foil" proof:ink-tint="1"
          proof:ink-alternate="device-cmyk(1 0 0 0)"><stop stop-color="device-cmyk(1 0 0 0)"/></linearGradient></defs>
        <rect width="150" height="72" fill="device-cmyk(1 .8 .7 0)"/>
        <rect x="8" y="4" width="32" height="24" fill="url(#foil)" proof:overprint="fill"/>
        <rect x="48" y="4" width="32" height="24" fill="url(#foil)"/>
        <rect x="100" y="4" width="28" height="24" fill="device-cmyk(0 0 0 .5)" proof:overprint="fill"/>
        <rect x="128" y="4" width="16" height="24" fill="device-cmyk(0 0 0 .5001)" proof:overprint="fill"/>
        """)
    compare('coverage', coverage, (300, 144), 96, (*names[:4], 'Foil'))
    peak_at('plates-coverage', (300.01, 256, 8))
    assert b'300.01' in (out / 'coverage.log').read_bytes()
    # A process amount that becomes zero in the PDF under OPM 1
    # leaves the backdrop alone. The same zero knocks it out in mode 0.
    rounded = scene("""
        <rect width="150" height="72" fill="device-cmyk(1 0 0 0)"/>
        <rect x="12" y="8" width="40" height="32" fill="device-cmyk(.0000001 0 0 1)" proof:overprint="fill"/>
        <rect x="64" y="8" width="40" height="32" fill="device-cmyk(.0000001 0 0 1)" proof:overprint="fill" proof:overprint-mode="0"/>
        <rect x="112" y="8" width="32" height="32" fill="device-cmyk(.004 0 0 1)" proof:overprint="fill"/>
        <rect y="48" width="150" height="16" fill="device-cmyk(1 0 0 .5)"/>
        <path d="M12 56 H144" fill="none" stroke="device-cmyk(.0000001 0 0 .5)" stroke-width="8" proof:overprint="stroke"/>
        """)
    planes = compare('opm-rounding', rounded, (300, 144), 96, names[:4])
    peak_at('plates-opm-rounding', (200, 24, 16))
    assert planes['Cyan'].getpixel((50, 40)) == 0
    assert planes['Cyan'].getpixel((150, 40)) == 255
    assert planes['Cyan'].getpixel((254, 40)) == 254
    assert planes['Cyan'].getpixel((50, 112)) == 0

    # A tiny component may survive PDF serialization but round to zero
    # before a RIP decides which plates the overprint replaces.
    fine = scene("""
        <rect width="150" height="72" fill="device-cmyk(1 0 0 0)"/>
        <rect x="12" y="8" width="40" height="32" fill="device-cmyk(.0001 0 0 1)" proof:overprint="fill"/>
        <rect x="64" y="8" width="40" height="32" fill="device-cmyk(.0001 0 0 1)" proof:overprint="fill" proof:overprint-mode="0"/>
        <rect x="112" y="8" width="32" height="32" fill="device-cmyk(.001961 0 0 1)" proof:overprint="fill"/>
        <rect y="48" width="150" height="16" fill="device-cmyk(1 0 0 .5)"/>
        <path d="M12 56 H144" fill="none" stroke="device-cmyk(.00196 0 0 .5)" stroke-width="8" proof:overprint="stroke"/>
        """)
    planes, mask = compare_partial('opm-small', fine, (300, 144), names[:4])
    assert mask.getpixel((50, 40)) == mask.getpixel((50, 112)) == 255
    assert mask.histogram()[255] == 80 * 64 + 264 * 16
    assert mask.getpixel((150, 40)) == mask.getpixel((254, 40)) == 0
    assert planes['Cyan'].getpixel((150, 40)) == 255
    assert planes['Cyan'].getpixel((254, 40)) == 254
    page = PdfReader(out / 'opm-small.pdf').pages[0]
    data = b''.join(obj.get_object().get_data() for obj in page['/Resources']['/XObject'].values())
    assert b'0.000100 0.000000 0.000000 1.000000 k' in data
    check('PDF zeroes and uncertain overprint below half an 8-bit step', True, 'fill and stroke')
    for label, paint in [('paper', 'device-cmyk(0 0 0 0)'), ('unmeasured', '#0f0')]:
        doc = out / (label + '.svg')
        doc.write_text(scene(f'<rect width="150" height="72" fill="{paint}"/>'), encoding='utf-8')
        folder = out / label
        actions = f'export-ink-plates:{folder}'
        if label == 'paper':
            run(label, inkscape, doc, '--actions=' + actions)
            read_planes(folder, (300, 144), 96, names[:4])
            peak_at(label, (0, 0, 0))
        else:
            refuse(label, doc, actions)
            _, missing = read_planes(folder, (300, 144), 96, names[:4], 'partial')
            assert missing.getextrema() == (255, 255)
            assert b'No CMYK samples' in (out / 'unmeasured.log').read_bytes()
    check('known paper and fully unassessed pages are distinct', True, 'empty coverage vs no peak')
    if only == 'coverage':
        return

    planes = compare('flat', control(), (880, 80), 96, names)
    for label, (x, code) in path_probes().items():
        actual = [255 - planes[name].getpixel((x, 40)) for name in names]
        expected = [{'0': 0, '1': 255, '2': 51, '6': 153}[c] for c in code]
        assert actual == expected, (label, actual, expected)
    check('flat ink centres', True, len(path_probes()))

    clipped = scene("""
        <defs>
          <clipPath id="cut" clipPathUnits="objectBoundingBox">
            <path clip-rule="evenodd" d="M0 0H1V1H0Z M.25 .25H.75V.75H.25Z"/>
          </clipPath>
        </defs>
        <rect width="150" height="72" fill="device-cmyk(.2 .6 0 0)"/>
        <g opacity=".5" transform="translate(32 12)">
          <rect width="72" height="48" fill="device-cmyk(0 0 0 1)"/>
          <rect x="24" width="72" height="48" fill="device-cmyk(0 0 1 0)" clip-path="url(#cut)"/>
        </g>
        <path d="M12 4H144" stroke="device-cmyk(0 1 0 0)" stroke-width="4" stroke-dasharray="8 4"/>
        <rect x="120" y="52" width="20" height="16" fill="device-cmyk(1 0 0 0)"/>
        """)
    partial = scene("""
        <rect width="150" height="72" fill="device-cmyk(0 0 0 .4)"/>
        <g opacity=".5">
          <rect x="12" y="16" width="28" height="24" fill="device-cmyk(1 0 0 0)" proof:overprint="fill"/>
        </g>
        <g proof:knockout="true">
          <rect x="60" y="16" width="28" height="24" fill="device-cmyk(0 1 0 0)"/>
        </g>
        <rect x="108" y="16" width="28" height="24" fill="#00ff00"/>
        <rect display="none" width="150" height="72" fill="#ff0000"/>
        """)

    compare('clipped', clipped, (600, 288), 192, names[:4])
    doc = out / 'partial.svg'
    doc.write_text(partial, encoding='utf-8')
    folder = out / 'not-all'
    refuse('not-all', doc, f'export-ink-plates:{folder}')
    _, unknown = read_planes(folder, (300, 144), 96, names[:4], 'partial')
    on = [(44, 51), (156, 44), (240, 40), (255, 45), (256, 45)]
    off = [(6, 6), (107, 44), (199, 40), (281, 41), (280, 100)]
    assert all(unknown.getpixel(p) == 255 for p in on) and all(unknown.getpixel(p) == 0 for p in off)
    check('partial samples identify affected regions', True, unknown.getbbox())

    sheet = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:proof="urn:x-proof:document:1"
 width="128" height="72" viewBox="0 0 64 36" proof:color-mode="CMYK">
 <sodipodi:namedview>
 <inkscape:page x="0" y="0" width="64" height="36"/>
 <inkscape:page x="80" y="8" width="40" height="24"/>
 </sodipodi:namedview>
 <rect width="64" height="36" fill="device-cmyk(1 0 0 0)"/>
 <rect x="84" y="12" width="24" height="12" fill="device-cmyk(0 .2 0 .4)"/>
 </svg>"""
    page = compare('sheet', sheet, (80, 48), 96, names[:4], page=2)
    peak_at('plates-sheet', (60, 8, 8))
    assert page['Cyan'].getextrema() == (255, 255)
    assert ImageOps.invert(page['Black']).getbbox() == (8, 8, 56, 32)

    # None, a bad Registration alternate and a stop-only ink can fall back
    # to preview colour in the PDF. A valid spot inside a translucent group
    # and ordinary Registration remain measurable.
    boundaries = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
     xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1"
     width="480" height="96" proof:color-mode="CMYK">
<defs>
<rect id="original" width="30" height="30" fill="device-cmyk(1 0 0 0)"/>
<symbol id="symbol" viewBox="0 0 10 10"><rect width="8" height="8" fill="device-cmyk(0 1 0 0)"/></symbol>
<linearGradient id="none" inkscape:swatch="solid" proof:ink="None" proof:ink-tint="1"
  proof:ink-alternate="device-cmyk(0 0 0 1)">
  <stop stop-color="device-cmyk(0 0 0 1)"/></linearGradient>
<linearGradient id="all" inkscape:swatch="solid" proof:ink="All" proof:ink-tint="1"
  proof:ink-alternate="device-cmyk(0 0 0 1)">
  <stop stop-color="device-cmyk(0 0 0 1)"/></linearGradient>
<linearGradient id="stop" inkscape:swatch="solid">
  <stop stop-color="device-cmyk(0 0 0 1)" proof:ink="SpotS" proof:ink-tint="1"
  proof:ink-alternate="device-cmyk(0 0 0 1)"/></linearGradient>
<linearGradient id="valid" inkscape:swatch="solid" proof:ink="RealInk" proof:ink-tint="1"
  proof:ink-alternate="device-cmyk(1 0 0 0)">
  <stop stop-color="device-cmyk(1 0 0 0)"/>
</linearGradient>
<linearGradient id="reg" inkscape:swatch="solid" proof:ink="All" proof:ink-tint="1"
  proof:ink-alternate="device-cmyk(1 1 1 1)">
  <stop stop-color="device-cmyk(1 1 1 1)"/>
</linearGradient>
</defs>
<rect width="480" height="96" fill="device-cmyk(0 0 .2 0)"/>
<rect x="10" y="10" width="40" height="60" visibility="hidden" fill="device-cmyk(0 0 0 1)"/>
<rect x="70" y="10" width="40" height="60" fill="rgba(0,0,0,0)"/>
<rect x="130" y="10" width="40" height="60" fill="url(#none)"/>
<rect x="190" y="10" width="40" height="60" fill="url(#all)"/>
<rect x="250" y="10" width="40" height="60" fill="url(#stop)"/>
<use xlink:href="#original" x="310" y="20"/>
<use xlink:href="#symbol" x="370" y="10" width="60" height="60"/>
<g opacity=".5"><rect x="430" y="10" width="40" height="48" fill="url(#valid)"/></g>
<rect x="430" y="65" width="40" height="20" fill="url(#reg)"/>
</svg>"""
    planes, mask = compare_partial('boundaries', boundaries, (480, 96), (*names[:4], 'RealInk'))
    assert [x for x in (30, 90, 150, 210, 270, 325, 388, 450) if mask.getpixel((x, 35))] == [150, 210, 270]
    peak_at('boundaries', (400, 430, 65))
    assert mask.histogram()[255] == 3 * 40 * 60
    assert abs(planes['RealInk'].getpixel((450, 35)) - 128) <= 1
    assert all(plane.getpixel((450, 75)) == 0 for plane in planes.values())
    check('swatch qualification, visibility and clones', True, mask.getbbox())

    # The two transparent wrappers are the only operations whose overprint
    # the PDF writer reports as unsupported. Compare every other pixel.
    svg, cells = nested(False)
    _, mask = compare_partial('instances', svg, (80 * len(cells), 80), names[:4])
    assert [name for i, name in enumerate(cells) if mask.getpixel((80*i + 40, 40))] == ['faded', 'wrapped']
    assert mask.histogram()[255] == 2 * 40 * 40
    check('nested overprint and two excluded wrappers', True, len(cells))

    folder = out / 'plates-flat'
    before = {p.name: p.read_bytes() for p in folder.iterdir()}
    refuse('overwrite', out / 'flat.svg', f'export-overwrite:1;export-ink-plates:{folder}')
    assert {p.name: p.read_bytes() for p in folder.iterdir()} == before
    refuse('too-large', out / 'flat.svg', f'export-dpi:10000;export-ink-plates:{out / "huge"}')
    refuse('multi-page', out / 'flat.svg', f'export-page:1-2;export-ink-plates:{out / "range"}')
    rgb = out / 'rgb.svg'
    rgb.write_text(clipped.replace('proof:color-mode="CMYK"', 'proof:color-mode="RGB"'), encoding='utf-8')
    refuse('rgb', rgb, f'export-ink-plates:{out / "rgb"}')
    assert all(not (out / n).exists() for n in ('huge', 'range', 'rgb'))
    check('refuse overwrite, size, page ranges and RGB', True, 'no existing files changed')

    # Ink labels are data. The output paths never use these strings.
    escaped = out / 'names.svg'
    escaped.write_text(control().replace('proof:ink="SpotS"', 'proof:ink="Été &amp; A/B"'), encoding='utf-8')
    folder = out / 'étude'
    run('names', inkscape, escaped, f'--actions=export-ink-plates:{folder}')
    images, _ = read_planes(folder, (880, 80), 96, (*names[:4], 'SpotT', 'Été & A/B'))
    assert images['Été & A/B'].getpixel((520, 40)) == 0
    assert set(p.name for p in folder.iterdir()) == {'plates.xml', 'unknown.tif', *(f'plate-{i}.tif' for i in range(6))}
    check('ink names stay in the manifest', True, list(images))


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'gs', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=('paths', 'text', 'placements', 'shaded', 'independent', 'form-blend', 'samples', 'coverage', 'letter-plates'))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(name, *cmd):
        result = subprocess.run(cmd, env=env, capture_output=True, timeout=50)
        log = result.stdout + result.stderr
        (out / (name + '.log')).write_bytes(log)
        if result.returncode:
            raise RuntimeError(log.decode('utf-8', 'replace'))
        return log

    results = []

    def check(label, ok, value):
        print('PASS' if ok else 'FAIL', label, value, flush=True)
        results.append(ok)

    if args.only in (None, 'samples', 'coverage', 'letter-plates'):
        sampled_planes(out, args.inkscape, args.gs, env, run, check, args.only)

    if args.only == 'form-blend':
        form_blend_control(out, args.inkscape, run, check)

    if args.only in (None, 'shaded'):
        original, saved = out / 'shaded.pdf', out / 'shaded.svg'
        shaded_control(original)
        run('shaded', args.inkscape, original, f'--export-filename={saved}')
        root = ET.parse(saved).getroot()
        svg, proof = '{http://www.w3.org/2000/svg}', '{urn:x-proof:document:1}'
        paths = [p for group in root if group.tag != svg + 'defs' for p in group.iter(svg + 'path')]
        flags = [(p.get(proof + 'overprint'), p.get(proof + 'overprint-mode')) for p in paths]
        off, stroke, zero, one = (None, None), ('stroke', '1'), ('fill', '0'), ('fill', '1')
        check('direct shading uses nonstroking overprint only on press paints',
              flags == [stroke, zero, stroke, one, zero, zero, off, off, one, zero, off, off, zero], flags)
        masks = list(root.iter(svg + 'mask'))
        check('mask coverage has no overprint', len(masks) == 1
              and all(proof + 'overprint' not in n.attrib for n in masks[0].iter()), len(masks))
        if len(paths) == 13:
            def fill_opacity(node):
                style = dict(part.split(':', 1) for part in node.get('style', '').split(';') if ':' in part)
                return float(style.get('fill-opacity', node.get('fill-opacity', 1)))

            opacity = [fill_opacity(p) for p in paths]
            check('shading opacity is independent of pen and group opacity',
                  opacity == [1, 1, 1, .4, .4, 1, 1, .4, 1, 1, 1, 1, .4], opacity)
            check('transparency group applies its own opacity once', float(paths[11].get('opacity', 1)) == .4,
                  paths[11].attrib)
            check('only the blended shadings multiply',
                  [i for i, p in enumerate(paths) if 'multiply' in p.get('style', '')] == [4, 10], 'CMYK and RGB')
            check('adjacent pen and shaded clip retain separate placements',
                  paths[0].get('d') == paths[1].get('d') and paths[0].get('transform') != paths[1].get('transform'),
                  [p.get('transform') for p in paths[:2]])

    if args.only in (None, 'placements'):
        original, saved = out / 'placements.pdf', out / 'placements.svg'
        placement_control(original)
        # The Form uses unembedded Helvetica. These checks need its two
        # editable runs even on a machine that would outline a missing font.
        run('placements', args.inkscape, original, '--pdf-font-strategy=keep', f'--export-filename={saved}')
        root = ET.parse(saved).getroot()
        svg, proof = '{http://www.w3.org/2000/svg}', '{urn:x-proof:document:1}'
        paths = [p for group in root if group.tag != svg + 'defs' for p in group.iter(svg + 'path')]

        def ops(nodes):
            return [(p.get(proof + 'overprint'), p.get(proof + 'overprint-mode')) for p in nodes]

        fill, stroke, zero, both = ('fill', '1'), ('stroke', '1'), ('stroke', '0'), ('fill stroke', '1')
        expected = [fill, stroke, fill, stroke, stroke, fill, fill, stroke, fill, stroke,
                    both, both, fill, zero, fill]
        got = ops(paths)
        check('placed paints and compatible pairs', got == expected, got)
        if len(paths) == len(expected):
            # PDF points become SVG px at 96/72, with the y origin at the top.
            def placed(node, x):
                tr = node.get('transform', '')
                if not tr.startswith('matrix(') or not tr.endswith(')'):
                    return False
                matrix = [float(v) for v in tr[7:-1].replace(',', ' ').split()]
                want = (1, 0, 0, -1, x, 180 - 20)
                return len(matrix) == 6 and all(abs(a - b * 96 / 72) < 1e-5 for a, b in zip(matrix, want))

            check('translated stroke stays separate', paths[0].get('d') == paths[1].get('d')
                  and placed(paths[0], 10) and placed(paths[1], 80), [p.get('transform') for p in paths[:2]])
            clipped = [i for i, p in enumerate(paths) if p.get('clip-path')]
            check('separate clips and unchanged clip across q/Q', clipped == [3, 4, 11], clipped)
            blended = [i for i, p in enumerate(paths) if 'multiply' in p.get('style', '')]
            check('blend applies only to its own paint', blended == [6, 9], blended)
            check('stroke first stays first', 'paint-order:stroke' in paths[11].get('style', ''),
                  paths[11].get('style'))
        spans = ops(root.iter(svg + 'tspan'))
        check('Form inherits, changes and restores overprint', spans == [fill, zero], spans)

    if args.only in (None, 'paths'):
        svg = out / 'paths.svg'
        svg.write_text(control(), encoding='utf-8')
        on, off = (True, 1), (False, 1)
        expected = [off, on, off, off, on, on, off, on, on, (True, 0), on, off, on, off, on, on, off, on, on]
        probes = path_probes()
        for kind in ('pdf', 'ai'):
            target = out / ('paths.' + kind)
            extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
            log = run(kind, args.inkscape, svg, f'--export-filename={target}', *extra)
            check(kind + ' no unsupported operation', b'left off' not in log, log[-250:])
            actual = states(target)
            check(kind + ' states at paint operators', actual == expected, actual)
            run(kind + '-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
                '-r96', f'-sOutputFile={out / kind}.tif', target)
            plates = []
            for name in ('Cyan', 'Magenta', 'Yellow', 'Black', 'SpotS', 'SpotT'):
                with Image.open(out / f'{kind}({name}).tif') as im:
                    plates.append(im.convert('L'))
            for name, (x, code) in probes.items():
                actual = [round(1 - im.getpixel((x, 40))/255, 4) for im in plates]
                want = [{'0': 0, '1': 1, '2': .2, '6': .6}[c] for c in code]
                check(kind + ' ' + name, all(abs(a - b) <= 1/255 for a, b in zip(actual, want)), actual)

        reopened = out / 'reopened.svg'
        log = run('reopen', args.inkscape, target, f'--export-filename={reopened}')
        flags = [e.get('{urn:x-proof:document:1}overprint') for e in ET.parse(reopened).iter()]
        check('native path flags', b'opens from its PDF page' not in log and flags.count('fill') == 9
              and flags.count('stroke') == 1 and flags.count('fill stroke') == 1, [f for f in flags if f])

        # Unknown operations must reach the summary with their carrier and fallback.
        extra = out / 'unsupported.svg'
        profile = Path(__file__).resolve().parents[1] / 'data' / 'colors' / 'default_cmyk.icc'
        head = control().split('<rect id="base"')[0].replace(
            '><defs>', f' proof:color-profile="Press"><defs><color-profile name="Press" xlink:href="{profile.as_uri()}"/>')
        extra.write_text(head +
                         '<rect width="880" height="80" fill="device-cmyk(.2 .6 0 0)"/>'
                         '<rect id="rgb" width="40" height="40" fill="red" proof:overprint="fill"/>'
                         '<rect id="icc" x="40" width="40" height="40" '
                         'fill="#ffff00 icc-color(Press, 0, 0, 1, 0)" proof:overprint="fill"/>'
                         '<g opacity=".5"><rect id="isolated" x="80" width="40" height="40" '
                         'fill="device-cmyk(0 0 1 0)" proof:overprint="fill"/></g>'
                         '<text id="type" x="200" y="40" style="font-family:Arial"><tspan id="span" proof:overprint="fill">A</tspan></text>'
                         '<use id="offset" xlink:href="#original" x="818" y="18"/></svg>', encoding='utf-8')
        pdf = extra.with_suffix('.pdf')
        log = run('unsupported', args.inkscape, extra, f'--export-filename={pdf}')
        for name, reason in [('rgb', 'RGB'),
                             ('isolated', 'group'), ('type “A”', 'Use')]:
            check('reported ' + name, any(f'[{name}]' in line and reason in line and 'left off' in line
                                          for line in log.decode('utf-8', 'replace').splitlines()), reason)
        check('assigned press and fallback states', states(pdf) == [off, off, on, off, on], states(pdf))
        run('offset-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            '-r96', f'-sOutputFile={out / "offset.tif"}', pdf)
        with Image.open(out / 'offset(Yellow).tif') as yellow:
            check('clone x and y placement', yellow.convert('L').getpixel((840, 40)) == 0, (840, 40))
        with Image.open(out / 'offset(Cyan).tif') as cyan:
            channel = cyan.convert('L')
            check('device declaration through an assigned profile', channel.getpixel((840, 40)) ==
                  channel.getpixel((800, 40)) < 255, channel.getpixel((840, 40)))
        for order in ('front', 'behind'):
            source, cells = nested(order == 'behind')
            path = out / (order + '.svg')
            path.write_text(source, encoding='utf-8')
            for kind in ('pdf', 'ai'):
                prefix = order + '-' + kind
                target = out / (prefix + '.' + kind)
                extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
                log = run(prefix, args.inkscape, path, f'--export-filename={target}', *extra)
                warnings = [line for line in log.decode('utf-8', 'replace').splitlines() if 'left off' in line]
                refused = {'faded', 'wrapped'}
                check(prefix + ' exact warning set', len(warnings) == 2 and all(
                    any(f'[{name}]' in line and 'group' in line for line in warnings) for name in refused), warnings)
                run(prefix + '-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
                    '-r96', f'-sOutputFile={out / prefix}.tif', target)
                plates = []
                for ink in ('Cyan', 'Magenta', 'Yellow', 'Black'):
                    with Image.open(out / f'{prefix}({ink}).tif') as im:
                        plates.append(im.convert('L'))
                for i, name in enumerate(cells):
                    want = {'alpha': [20, 60, 50, 0], 'ocopy': [0, 0, 100, 0],
                            'knockcopy': [0, 0, 100, 0]}.get(name, [20, 60, 100, 0])
                    if name in refused:
                        want = [10, 30, 50, 0]
                    got = [round(100 * (1 - im.getpixel((80*i+40, 40))/255)) for im in plates]
                    reported = any(f'[{name}]' in line for line in warnings)
                    check(prefix + ' ' + name, got == want and reported == (name in refused), (got, reported))

    if args.only in (None, 'text'):
        def text_document(body, defs=''):
            return (control().split('<defs>')[0].replace('880', '640')
                    + f'<defs>{defs}</defs><rect width="640" height="80" fill="device-cmyk(.2 .6 0 0)"/>'
                    + body + '</svg>')

        def render(prefix, source, kind='pdf', *options):
            path = out / (prefix + '.svg')
            path.write_text(source, encoding='utf-8')
            target = path.with_suffix('.' + kind)
            extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
            # Keep the CLI's remembered outline setting out of subsequent live cases.
            old = env['INKSCAPE_PROFILE_DIR']
            if options:
                env['INKSCAPE_PROFILE_DIR'] = str(out / (prefix + '-profile'))
            log = run(prefix, args.inkscape, path, f'--export-filename={target}', *extra, *options)
            env['INKSCAPE_PROFILE_DIR'] = old
            run(prefix + '-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
                '-r96', f'-sOutputFile={out / prefix}.tif', target)
            plates = []
            for ink in ('Cyan', 'Magenta', 'Yellow', 'Black'):
                with Image.open(out / f'{prefix}({ink}).tif') as im:
                    plates.append(im.convert('L'))

            def expect(label, x, width, *colours):
                # Require solid interiors. No dependence on individual hinted edge pixels.
                pixels = zip(*(p.crop((x, 4, x + width, 75)).getdata() for p in plates))
                amounts = [tuple(round((255 - v) * 100 / 255) for v in pixel) for pixel in pixels]
                check(prefix + ' ' + label, all(amounts.count(c) >= 8 for c in colours), sorted(set(amounts))[:12])

            return target, log.decode('utf-8', 'replace'), expect

        family = 'style="font-family:Arial;font-size:64px;font-weight:bold;fill:device-cmyk(0 0 1 0)"'
        edge = 'stroke="device-cmyk(0 0 0 1)" stroke-width="3"'
        live = text_document(
            f'<text id="words" {family} {edge} x="10" y="62" proof:overprint="fill">'
            'H<tspan proof:overprint="none">H</tspan><tspan proof:overprint="stroke">H</tspan>'
            '<tspan proof:overprint="fill stroke">H</tspan>H</text>'
            f'<text {family} proof:overprint="fill"><textPath href="#baseline">H</textPath></text>'
            '<text xml:space="preserve" proof:overprint="fill" style="shape-inside:url(#area);'
            'white-space:pre;font-family:Arial;font-size:48px;fill:device-cmyk(0 0 1 0)">H</text>',
            '<path id="baseline" d="M280 62 H390"/><rect id="area" x="440" y="0" width="160" height="76"/>')
        over = (20, 60, 100, 0)
        plain = (0, 0, 100, 0)
        black = (0, 0, 0, 100)
        for name, kind, options in [('live', 'pdf', []), ('private', 'ai', []),
                                    ('outlines', 'pdf', ['--export-text-to-path'])]:
            target, log, expect = render(name, live, kind, *options)
            check(name + ' qualifies', 'left off' not in log, log[-180:])
            expect('fill only', 10, 45, over, black)
            expect('ordinary override', 57, 44, plain, black)
            expect('stroke only', 103, 44, plain, (0, 0, 100, 100))
            expect('both', 149, 44, over, (20, 60, 100, 100))
            expect('inherited again', 195, 44, over, black)
            expect('text on path', 275, 120, over)
            expect('area type', 436, 170, over)
            ops = states(target, text=True)
            if name == 'outlines':
                check(name + ' converted', not ops, ops)
            else:
                check(name + ' line order', [v for v in ops[:10]] ==
                      [(v, 1) for v in (True, False, False, True, True, False, False, True, True, False)], ops)
            if kind == 'ai':
                saved = out / 'read-back.svg'
                msg = run('read-back', args.inkscape, target, f'--export-filename={saved}')
                flags = [e.get('{urn:x-proof:document:1}overprint') for e in ET.parse(saved).iter()]
                check('native type flags', b'opens from its PDF page' not in msg and flags.count('fill') >= 4
                      and 'stroke' in flags and 'fill stroke' in flags, [v for v in flags if v])
                # The native reader assigns a profile. Its ink amounts are press numbers.
                check('reopened assigned CMYK', 'icc-color(' in saved.read_text(encoding='utf-8'), 'assigned')
                again = out / 'again.pdf'
                msg = run('again', args.inkscape, saved, f'--export-filename={again}')
                check('reopened assigned paint qualifies', b'left off' not in msg, msg[-200:])
                check('reopened flags painted', states(again, text=True)[:10] == ops[:10], states(again, text=True))

        curves = out / 'converted.svg'
        run('convert-type', args.inkscape, out / 'live.svg', '--export-text-to-path', f'--export-filename={curves}')
        native = out / 'converted.ai'
        run('converted', args.inkscape, curves, f'--export-filename={native}',
            '--export-extension=org.inkscape.output.ai.native')
        saved = out / 'converted-read.svg'
        msg = run('converted-read', args.inkscape, native, f'--export-filename={saved}')
        paths = ET.parse(saved).iter('{http://www.w3.org/2000/svg}path')
        kept = [e.get('{urn:x-proof:document:1}overprint') for e in paths]
        check('native converted paths', b'opens from its PDF page' not in msg
              and kept.count('fill') >= 4 and 'stroke' in kept and 'fill stroke' in kept, kept)

        pdf_paths = out / 'paths-editable.pdf'
        path = out / 'paths-editable-source.svg'
        path.write_text(control(), encoding='utf-8')
        run('make-editable', args.inkscape, path, f'--export-filename={pdf_paths}')
        swatch = ('<linearGradient id="foils" inkscape:swatch="solid" proof:ink="Foil" proof:ink-tint=".6" '
                  'proof:ink-alternate="device-cmyk(0 0 1 0)"><stop stop-color="device-cmyk(0 0 .6 0)"/></linearGradient>')
        variants = text_document(
            f'<text {family} id="source" x="10" y="62" proof:overprint="fill">H</text>'
            '<use xlink:href="#source" x="80"/>'
            f'<text {family} x="170" y="62" proof:overprint="fill" fill-opacity=".5">H</text>'
            f'<text {family} x="250" y="62" proof:overprint="fill" proof:overprint-mode="0">H</text>'
            f'<text {family} {edge} x="330" y="62" proof:overprint="fill" paint-order="stroke fill">H</text>'
            f'<text {family} {edge} x="410" y="62" proof:overprint="fill" paint-order="fill stroke">H</text>'
            f'<text {family} id="faint" x="490" y="62" opacity=".5"><tspan proof:overprint="fill">H</tspan></text>'
            '<text x="570" y="62" proof:overprint="fill" fill="url(#foils)" '
            'style="font-family:Arial;font-size:64px;font-weight:bold">H</text>'
            '<text x="545" y="62" style="font-family:Arial;font-size:18px;fill:device-cmyk(0 0 1 0)">H</text>', swatch)
        editable, log, expect = render('variants', variants)
        check('ordinary text resets both flags', states(editable, text=True)[-1] == (False, 1), 'off, mode 1')
        check('blocked span named', 'faint “H”' in log and 'left off' in log, log[-180:])
        expect('clone', 90, 45, over)
        expect('half fill opacity', 169, 46, (20, 60, 50, 0))
        expect('explicit zero', 249, 46, plain)
        expect('stroke first', 329, 46, (0, 0, 100, 100))
        expect('fill first', 409, 46, black, over)

        with Image.open(out / 'variants(Foil).tif') as foil, Image.open(out / 'variants(Cyan).tif') as cyan:
            pixels = zip(foil.convert('L').crop((570, 5, 630, 75)).getdata(),
                         cyan.convert('L').crop((570, 5, 630, 75)).getdata())
            check('overprint ink on type', sum(f == 102 and c == 204 for f, c in pixels) > 50, '60 Foil, 20 C')

        retained = text_document(
            f'<text id="type" {family} {edge} x="3" y="62" proof:overprint="fill stroke" '
            'transform="scale(5,1)" proof:even-stroke="true">H</text>'
            '<text id="foil" x="65" y="62" proof:overprint="stroke" fill="none" stroke="url(#foils)" '
            'style="font-family:Arial;font-size:64px;stroke-width:3" transform="scale(5,1)" '
            'proof:even-stroke="true">H</text>', swatch)
        _, log, expect = render('retained', retained)
        expect('overprinting yellow fill and black stroke', 0, 260, over, (20, 60, 0, 100))
        check('round pen diagnostics', 'Uneven:' not in log and 'left off' not in log, log[-160:])
        with Image.open(out / 'retained(Foil).tif') as foil, Image.open(out / 'retained(Cyan).tif') as cyan:
            pixels = zip(foil.convert('L').crop((320, 5, 620, 75)).getdata(),
                         cyan.convert('L').crop((320, 5, 620, 75)).getdata())
            check('overprint ink on stretched type', sum(f == 102 and c == 204 for f, c in pixels) > 50,
                  '60 Foil, 20 C')

        for source in (editable, pdf_paths):
            saved = out / ('editable-' + source.stem + '.svg')
            run(saved.stem, args.inkscape, source, f'--export-filename={saved}')
            tree = ET.parse(saved)
            if source == editable:
                check('editable text carriers', any(e.get('{urn:x-proof:document:1}overprint') == 'fill'
                      for e in tree.iter('{http://www.w3.org/2000/svg}tspan')), 'live tspan')
            pairs = [(e.get('{urn:x-proof:document:1}overprint'), e.get('{urn:x-proof:document:1}overprint-mode'))
                     for e in tree.iter()]
            check(saved.stem, ('fill', '1') in pairs and ('fill', '0') in pairs
                  and (source == editable or any(v and 'stroke' in v for v, m in pairs)), [p for p in pairs if p[0]])

    if args.only in (None, 'text', 'independent'):
        # Independent ExtGStates. OP alone sets both flags, op alone
        # changes only fill. Use default OPM 0 and change it mid-BT.
        from pypdf import PdfWriter
        from pypdf.generic import DecodedStreamObject, DictionaryObject, NameObject, NumberObject, BooleanObject

        def obj(**pairs):
            return DictionaryObject({NameObject('/' + k): v for k, v in pairs.items()})

        writer = PdfWriter()
        page = writer.add_blank_page(width=300, height=200)
        page[NameObject('/Resources')] = obj(
            Font=obj(F=obj(Type=NameObject('/Font'), Subtype=NameObject('/Type1'), BaseFont=NameObject('/Helvetica'))),
            ExtGState=obj(A=obj(OP=BooleanObject(True)), B=obj(op=BooleanObject(False), OPM=NumberObject(1)),
                          C=obj(OP=BooleanObject(False), op=BooleanObject(True)),
                          D=obj(OP=BooleanObject(False), OPM=NumberObject(0)),
                          E=obj(OP=BooleanObject(False), OPM=NumberObject(1))))
        content = DecodedStreamObject()
        content.set_data(b'0 0 1 0 k 0 0 0 1 K /A gs 10 20 30 40 re B /B gs 60 20 30 40 re B '
                         b'BT /F 28 Tf 2 Tr 12 100 Td (A) Tj /C gs 40 0 Td (B) Tj ET '
                         b'/D gs 110 20 30 40 re f /E gs 110 20 30 40 re S '
                         b'/D gs 160 20 30 40 re f /A gs 160 20 30 40 re S '
                         b'210 20 30 40 re f /B gs 210 20 30 40 re S '
                         b'/D gs BT /F 24 Tf 0 Tr 160 100 Td (Ordinary) Tj ET')
        page[NameObject('/Contents')] = writer._add_object(content)
        written = out / 'independent.pdf'
        writer.write(written)
        saved = out / 'independent.svg'
        run('independent', args.inkscape, written, '--pdf-font-strategy=keep', f'--export-filename={saved}')
        for element, want in [('path', [('fill stroke', '0'), ('stroke', '1'), (None, None),
                                        ('stroke', '0'), ('fill', '0'), ('stroke', '1')]),
                              ('tspan', [('stroke', '1'), ('fill', '1'), (None, None)])]:
            got = [(e.get('{urn:x-proof:document:1}overprint'), e.get('{urn:x-proof:document:1}overprint-mode'))
                   for e in ET.parse(saved).iter('{http://www.w3.org/2000/svg}' + element)]
            check('independent editable ' + element, got == want, got)

    if args.only in (None, 'text'):
        gold = 'proof:ink="Gold" proof:ink-alternate="device-cmyk(0 .2 .6 .2)"'
        ramp = (f'<linearGradient id="ramp"><stop offset="0" stop-color="device-cmyk(0 .2 .6 .2)" {gold}/>'
                f'<stop offset="1" stop-color="device-cmyk(0 0 0 0)" {gold} proof:ink-tint="0"/></linearGradient>')
        paint = '<rect id="panel" width="300" height="40" fill="url(#ramp)"/>'
        for kind in ('pdf', 'ai'):
            _, log, _ = render('gradient-' + kind, text_document(paint, ramp), kind)
            with Image.open(out / f'gradient-{kind}(Gold).tif') as gold_plate:
                half = 255 - gold_plate.convert('L').getpixel((150, 20))
            check('gradient ' + kind, 'lost their plates' not in log and abs(half - 127) <= 2, (half, log[-160:]))

    print(f'{sum(results)}/{len(results)} checks passed.')
    raise SystemExit(0 if all(results) else 1)


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare embedded subsets from identical fonts in plain and non-Latin paths.

Uses temporary Fontconfig configurations and synthetic fonts, with no system
font installation. Requires fontTools, pypdf, Pillow and pdftoppm.
"""

import argparse
from io import BytesIO
import os
from pathlib import Path
import runpy
import subprocess
import xml.etree.ElementTree as ET
from xml.sax.saxutils import escape

from fontTools.cffLib import CFFFontSet
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from PIL import Image, ImageChops
from pypdf import PdfReader

TT = 'ProofPathTT'
CFF = 'ProofPathCFF'


def make_truetype(path):
    builder = FontBuilder(1000, isTTF=True)
    order = ['.notdef', 'space', 'A', 'B', 'C', 'D']
    builder.setupGlyphOrder(order)
    builder.setupCharacterMap({32: 'space', 65: 'A', 66: 'B', 67: 'C', 68: 'D'})
    builder.setupHorizontalMetrics({name: (600, 40) for name in order})
    builder.setupHorizontalHeader(ascent=800, descent=-200)
    builder.setupNameTable(dict(familyName=TT, styleName='Regular', uniqueFontIdentifier=TT,
                                fullName=TT, psName=TT + '-Regular'))
    builder.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200)
    builder.setupPost()
    glyphs = {}
    for i, name in enumerate(order):
        pen = TTGlyphPen(None)
        if i > 1:
            pen.moveTo((40, 30))
            pen.lineTo((40, 660))
            pen.lineTo((160 + 60 * i, 660))
            pen.lineTo((510, 30))
            pen.closePath()
        glyphs[name] = pen.glyph()
    builder.setupGlyf(glyphs)
    builder.save(path)


def subsets(resources):
    for ref in resources.get('/Font', {}).values():
        font = ref.get_object()
        for child in font.get('/DescendantFonts', [font]):
            desc = child.get_object()['/FontDescriptor']
            if '/FontFile2' in desc:
                data = desc['/FontFile2'].get_data()
                with TTFont(BytesIO(data)) as parsed:
                    assert TT in str(desc['/FontName']) and parsed['maxp'].numGlyphs == 5
                yield TT, data
            else:
                data = desc['/FontFile3'].get_data()
                parsed = CFFFontSet()
                parsed.decompile(BytesIO(data), None)
                assert parsed.fontNames == [CFF + '-Regular']
                assert len(parsed.topDictIndex[0].CharStrings.charStrings) == 5
                yield CFF, data
    for ref in resources.get('/XObject', {}).values():
        obj = ref.get_object()
        if '/Resources' in obj:
            yield from subsets(obj['/Resources'])


def legacy_link(exe, work, env):
    # The same two bytes C3 A9 mean a single letter in UTF-8 and two
    # characters on a 1252 system. Test only that system's legacy mapping.
    if os.name != 'nt':
        return
    import ctypes
    import urllib.parse
    code = ctypes.create_string_buffer(16)
    if not ctypes.windll.kernel32.GetLocaleInfoA(0x0800, 0x1004, code, len(code)) or code.value != b'1252':
        print('SKIP ambiguous legacy name on a system without Windows-1252')
        return
    work.mkdir()
    source = work / 'link.svg'
    picture = work / 'é.png'
    alternative = work / picture.name.encode('utf-8').decode('cp1252')
    Image.new('RGB', (8, 8), 'navy').save(picture)
    source.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32">'
                      f'<image width="32" height="32" href="{picture.as_uri()}"/></svg>', encoding='utf-8')

    def run(label, *args):
        result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env, capture_output=True,
                                stdin=subprocess.DEVNULL, timeout=90)
        (work / (label + '.log')).write_bytes(result.stdout + result.stderr)
        result.check_returncode()
        assert b"Can't make the global C++ locale" not in result.stderr, result.stderr

    run('write', source, '--export-filename=link.ai', '--export-extension=org.inkscape.output.ai.native')
    picture.rename(alternative)
    for label, expected in (('legacy', alternative), ('both', picture)):
        if label == 'both':
            # Both names must match the proof page, otherwise the page
            # comparison can legitimately choose the PDF fallback.
            picture.write_bytes(alternative.read_bytes())
        dest = work / (label + '.svg')
        run(label, 'link.ai', '--export-plain-svg', '--export-filename=' + str(dest))
        image = ET.parse(dest).find('.//{http://www.w3.org/2000/svg}image')
        assert image is not None
        href = image.get('href') or image.get('{http://www.w3.org/1999/xlink}href') or ''
        assert urllib.parse.unquote(href).endswith(expected.name), (label, ascii(href))
    print('PASS older Illustrator link encoding and UTF-8 priority')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    renderer = args.pdftoppm.resolve()
    exe = args.inkscape.resolve()
    make_cff = runpy.run_path(str(Path(__file__).with_name('cff-font-export-smoke.py')))['make_font']
    make_truetype(out / 'reference.ttf')
    make_cff(out / 'reference.otf', CFF, ())
    # A real fallback lets the editor run even if discovery fails. Searchable
    # text alone would not expose that substitution.
    fallback = out / 'fallback'
    fallback.mkdir()
    make_cff(fallback / 'other.otf', 'ProofPathSubstitute', ())
    reference = {}
    for label, folder, stem in (('plain', 'fonts', 'sample'), ('unicode', 'Шрифты 漢字', 'Жизнь 字体'),
                                ('preferences', '字体 🎨', 'Шрифт ü')):
        work = out / label
        fonts = work / folder
        fonts.mkdir(parents=True)
        conf = work / 'fonts.conf'
        # In the last case neither file is listed in fonts.conf. Only the
        # application's custom font directory can make these faces available.
        dirs = '' if label == 'preferences' else '<dir>' + escape(fonts.as_posix()) + '</dir>'
        conf.write_text('<fontconfig>' + dirs + '<dir>' + escape(fallback.as_posix()) + '</dir><cachedir>' +
                        escape((work / 'cache').as_posix()) + '</cachedir></fontconfig>', encoding='utf-8')
        env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_FONTCONFIG=str(conf),
                   FONTCONFIG_FILE=str(conf), INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            env[key] = str(work / key.lower())
        if label == 'preferences':
            profile = work / 'Профиль 🖋️'
            profile.mkdir()
            env['INKSCAPE_PROFILE_DIR'] = str(profile)
            prefs = ET.Element('inkscape', version='1')
            options = ET.SubElement(prefs, 'group', id='options')
            ET.SubElement(options, 'group', id='font', custom_fontdirs=fonts.as_posix())
            ET.ElementTree(prefs).write(profile / 'preferences.xml', encoding='utf-8', xml_declaration=True)

        def run(tag, *cmd):
            # Inspect the actual match in PROOF's process. A separate fc-match
            # executable can have a different Windows filename encoding.
            settings = dict(env, FC_DEBUG='1') if tag in ('pdf', 'ai') else env
            result = subprocess.run(list(map(str, cmd)), cwd=work, env=settings, stdin=subprocess.DEVNULL,
                                    capture_output=True, timeout=90)
            (work / (tag + '.log')).write_bytes(result.stdout + result.stderr)
            result.check_returncode()
            if os.name == 'nt' and Path(cmd[0]) == exe:
                assert b"Can't make the global C++ locale" not in result.stderr, result.stderr
            return result.stdout

        for suffix in ('.ttf', '.otf'):
            (fonts / (stem + suffix)).write_bytes((out / ('reference' + suffix)).read_bytes())

        svg = work / 'type.svg'
        svg.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="250" height="160">'
                       f'<text x="10" y="60" font-size="42" font-family="{TT}">ABC BAC</text>'
                       f'<text x="10" y="135" font-size="42" font-family="{CFF}">CAB ABC</text></svg>',
                       encoding='utf-8')
        for kind, ext in (('pdf', 'pdf.capypdf'), ('ai', 'ai.native')):
            dest = work / ('type.' + kind)
            trace = run(kind, exe, svg, '--export-filename=' + str(dest), '--export-extension=org.inkscape.output.' + ext)
            matches = [line.strip().split(b'"')[1] for line in trace.splitlines() if line.strip().startswith(b'file: "')]
            for suffix in ('.ttf', '.otf'):
                expected = fonts / (stem + suffix)
                assert any(expected.samefile(os.fsdecode(path)) for path in matches), (label, kind, matches)
            page = PdfReader(dest).pages[0]
            assert ''.join(page.extract_text().split()) == 'ABCBACCABABC'
            programs = dict(subsets(page['/Resources']))
            assert set(programs) == {TT, CFF}
            run(kind + '-render', renderer, '-singlefile', '-r', '144', '-png', dest, work / kind)
            with Image.open(work / (kind + '.png')) as raster:
                rendered = raster.convert('RGB')
            for half in (0, 1):
                band = rendered.crop((0, half * rendered.height // 2, rendered.width, (half + 1) * rendered.height // 2))
                assert band.convert('L').getextrema()[0] < 80
            before, image = reference.setdefault(kind, (programs, rendered))
            assert programs == before and not ImageChops.difference(rendered, image).getbbox()
            print('PASS', label, kind, 'exact font paths, searchable text, embedded subsets and rendered outlines')

        reopened = work / 'reopened.svg'
        run('reopen', exe, work / 'type.ai', '--export-plain-svg', '--export-filename=' + str(reopened))
        nodes = ET.parse(reopened).findall('.//{http://www.w3.org/2000/svg}text')
        assert [''.join(n.itertext()) for n in nodes] == ['ABC BAC', 'CAB ABC']
        assert all(family in ET.tostring(node, encoding='unicode') for family, node in zip((TT, CFF), nodes))
        print('PASS', label, 'both families stay editable after native reopen')

    legacy_link(exe, out / 'links', env)


if __name__ == '__main__':
    main()

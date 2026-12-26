# SPDX-License-Identifier: GPL-2.0-or-later
"""Check standalone Fast Web View exports with or without the linearization helper."""
import argparse
from contextlib import nullcontext
import os
from pathlib import Path
import re
import runpy
import subprocess
import xml.etree.ElementTree as ET

from pypdf import PdfReader


HERE = Path(__file__).resolve().parent
THUMB = runpy.run_path(str(HERE / 'pdf-thumbnails-smoke.py'))
PAGE = runpy.run_path(str(HERE / 'pdf-page-bleed-smoke.py'))
PRESS = HERE.parent / 'data/colors/default_cmyk.icc'
SHEETS = [(192, 96, 4, 8, 12, 16), (64, 120, 8, 4, 4, 8)]  # size and bleed in SVG pixels


def check_header(path, reader, enabled):
    """The first object must describe this final file, including the first page and hints."""
    with path.open('rb') as stream:
        head = stream.read(1024)
    if not enabled:
        assert b'/Linearized' not in head, path
        return
    first = re.match(rb'%PDF-\d\.\d\s+(?:%[^\r\n]*\s+)*(\d+)\s+0\s+obj\s*<<', head)
    assert first and b'/Linearized' in head, (path, 'missing linearization dictionary')
    info = reader.get_object(int(first[1]))
    assert info['/Linearized'] == 1 and info['/L'] == path.stat().st_size, (path, info)
    assert info['/N'] == 2 and info['/O'] == reader.pages[0].indirect_reference.idnum, (path, info)
    start, length = info['/H'][:2]
    assert 0 < start and 0 < length and start + length <= info['/L'], (path, info)
    assert 0 < info['/E'] < info['/T'] < info['/L'], (path, info)


def commands(holder):
    """Follow the active drawing and placed page. Both must still be uncompressed."""
    if '/Contents' in holder:
        streams = holder['/Contents']
        streams = streams if isinstance(streams, list) else [streams]
    else:
        assert holder['/Subtype'] == '/Form'
        streams = [holder]
    for stream in streams:
        obj = stream.get_object()
        assert '/Filter' not in obj, ('drawing compressed', obj.get('/Filter'))
        yield obj.get_data()
    resources = holder['/Resources']
    if '/XObject' in resources:
        for ref in resources['/XObject'].values():
            yield from commands(ref.get_object())


def inspect(path, version, enabled):
    reader = PdfReader(path)
    assert reader.pdf_header == '%PDF-' + version and len(reader.pages) == 2, path
    check_header(path, reader, enabled)
    catalog = reader.trailer['/Root']
    intent, = catalog['/OutputIntents']
    intent = intent.get_object()
    assert intent['/S'] == '/GTS_PDFX' and intent['/DestOutputProfile']['/N'] == 4, path
    assert intent['/DestOutputProfile'].get_data() == PRESS.read_bytes(), path
    layers = catalog['/OCProperties']['/OCGs']
    assert PAGE['layer_names'](layers) == ('Art',), path
    link, = reader.pages[0]['/Annots']
    link = link.get_object()
    dest = link['/Dest']
    assert link['/Subtype'] == '/Link' and dest[1] == '/XYZ', link
    assert dest[0] == reader.pages[1].indirect_reference, dest
    result = [PAGE['plain'](link['/Rect']), PAGE['plain'](dest[1:]), intent['/OutputCondition']]
    for i, page in enumerate(reader.pages):
        label = path.stem, i + 1
        w, h, *bleed = SHEETS[i]
        around = tuple(max(PAGE['OFFSET'], side) + PAGE['LENGTH'] for side in bleed)
        t, r, b, l = around
        PAGE['check_box'](label, page['/MediaBox'], (0, 0, l + w + r, b + h + t))
        PAGE['check_box'](label, page['/TrimBox'], (l, b, l + w, b + h))
        PAGE['check_box'](label, page['/BleedBox'], (l - bleed[3], b - bleed[2], l + w + bleed[1], b + h + bleed[0]))
        PAGE['check_marks'](label, page, reader, (w, h), bleed, around)
        assert page['/Group']['/CS'] == '/DeviceCMYK', label
        bare = list(commands(page))
        if i == 0:
            assert b'1 0.8 0 rg 0 0 24 24 re f' in bare, (label, 'placed page missing')
        drawing, shapes = PAGE['drawn'](page, reader)
        assert any(layers[0] in stack for stack in shapes), (label, 'layer not painted')
        thumb = THUMB['picture'](label, page)
        assert thumb.convert('L').getextrema()[0] < 200, (label, 'blank thumbnail')
        result.append((drawing, [PAGE['layer_names'](s) for s in shapes], thumb.size, thumb.tobytes()))
    return result


def check_ink_and_exclusions(exe, root, env):
    """No thumbnails. Keep the original plate and never postprocess a native or LaTeX save."""
    spot = runpy.run_path(str(HERE / 'pdf-spot16-mask-smoke.py'))
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = root / key.lower()
        path.mkdir()
        env[key] = str(path)
    prefs = Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml'
    prefs.write_text('<inkscape><group id="extensions" org.inkscape.output.pdf.capypdf.fastWebView="true"/>'
                     '</inkscape>', encoding='utf-8')

    def convert(source, target, *flags):
        result = subprocess.run([exe, root / source, *flags, '--export-filename=' + str(root / target)],
                                cwd=root, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=90)
        assert not result.returncode, (target, result.stdout[-300:], result.stderr[-300:])
        return root / target

    spot['generate'](root / 'spot.pdf')
    convert('spot.pdf', 'spot.svg')
    final = convert('spot.svg', 'Ink & paper \u25cb \u00e9.pdf', '--export-pdf-version=1.7')
    spot['check_pdf'](final)
    page, = PdfReader(final).pages
    assert b'/Linearized 1 ' in final.read_bytes()[:128] and '/Thumb' not in page
    print('PASS 16-bit spot ink, tint and coverage without thumbnails on a Unicode path', flush=True)

    (root / 'type.svg').write_text(THUMB['NATIVE'], encoding='utf-8')
    env['PROOF_TEST_PDF_FAILURE'] = 'linearize:(document)'
    native = convert('type.svg', 'native.ai', spot['NATIVE'])
    latex = convert('type.svg', 'overlay.pdf', '--export-latex')
    assert '/Illustrator' in PdfReader(native).pages[0]['/PieceInfo']
    assert latex.with_suffix('.pdf_tex').is_file()
    for path in (native, latex):
        assert b'/Linearized' not in path.read_bytes()[:1024], path
    assert not list(root.glob('*.proof-*'))
    print('PASS native Illustrator and LaTeX bypass Fast Web View', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=('unavailable', 'enabled', 'failure', 'ink'), required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    env.pop('CAPY_DEBUG_PDF', None)
    env.pop('PROOF_TEST_PDF_FAILURE', None)
    if args.only == 'ink':
        check_ink_and_exclusions(args.inkscape.resolve(), root, env)
        return
    placed, source = root / 'placed.pdf', root / 'pages.svg'
    THUMB['write_placed'](placed)
    svg = THUMB['DRAWING'].replace('<svg ', '<svg xmlns:proof="urn:x-proof:document:1" '
                                   'proof:color-mode="CMYK" proof:color-profile="Press" ')
    svg = svg.replace('<image xlink:', '<image id="placed" xlink:')
    source.write_text(svg.replace('<defs>', f'<defs><color-profile name="Press" xlink:href="{PRESS.as_uri()}"/>'),
                      encoding='utf-8')
    originals = [p.read_bytes() for p in (source, placed)]

    def export(label, setting, version='1.7', refuse=False, existing=False):
        folder = root / label
        folder.mkdir()
        target = folder / 'output.pdf'
        if existing:
            target.write_bytes(b'Existing destination.\x00\xff')
        before = (target.read_bytes(), target.stat().st_mtime_ns) if existing else None
        for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            path = root / (label + '-profile') / key.lower()
            path.mkdir(parents=True)
            env[key] = str(path)
        prefs = ET.Element('inkscape')
        group = ET.SubElement(prefs, 'group', id='extensions')
        settings = dict(trimMarks=True, embedThumbnails=True, compressContent=False,
                        preserveHyperlinks=True, preserveLayers=True, fastWebView=setting)
        for key, value in settings.items():
            if value is not None:
                group.set('org.inkscape.output.pdf.capypdf.' + key, str(value).lower())
        ET.ElementTree(prefs).write(Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml', encoding='utf-8')
        env.pop('PROOF_TEST_PDF_FAILURE', None)
        if label == 'picture':
            env['PROOF_TEST_PDF_FAILURE'] = 'picture:placed'
        elif args.only == 'failure' and label != 'locked':
            env['PROOF_TEST_PDF_FAILURE'] = 'linearize:(document)'
        with target.open('rb') if label == 'locked' else nullcontext():
            result = subprocess.run([args.inkscape.resolve(), source, f'--export-pdf-version={version}',
                                     f'--export-filename={target}'], cwd=root, env=env, capture_output=True,
                                    stdin=subprocess.DEVNULL, timeout=90)
        log = result.stdout + result.stderr
        (root / (label + '.log')).write_bytes(log)
        assert [p.read_bytes() for p in (source, placed)] == originals, (label, 'source changed')
        entries = os.listdir(folder)
        expect_file = existing or not refuse
        assert entries == ([target.name] if expect_file else []), (label, entries)
        if expect_file:
            assert target.is_file(), (label, target)
        assert bool(result.returncode) == refuse, (label, result.returncode, log[-600:])
        if refuse:
            if existing:
                assert (target.read_bytes(), target.stat().st_mtime_ns) == before, (label, 'destination changed')
            if label == 'locked':
                assert b'could not be put in place' in log, log[-600:]
            elif label == 'picture':
                assert b'Could not read picture.' in log and b'complete PDF without export errors' in log, log[-600:]
            else:
                assert re.search(rb'fast web view|lineari[sz]', log, re.I), (label, log[-600:])
                assert (b'injected' in log.lower()) == (args.only == 'failure'), (label, log[-600:])
            return
        return inspect(target, version, setting)

    if args.only != 'failure':
        for version, setting in (('1.7', None), ('2.0', False)):
            original = export('plain-' + version, setting, version)
            if args.only == 'enabled':
                actual = export('fast-' + version, True, version, existing=True)
                assert actual == original, (version, 'content, layers, links, press or thumbnails changed')
            print('PASS', version, 'default' if setting is None else 'off', args.only, flush=True)
    if args.only != 'enabled':
        export('existing', True, refuse=True, existing=True)
        export('new', True, refuse=True)
        print('PASS', args.only, 'existing destination intact and no unfinished files', flush=True)
    if args.only == 'failure':
        export('picture', True, refuse=True, existing=True)
        print('PASS export error prevents publication', flush=True)
        if os.name == 'nt':
            export('locked', True, refuse=True, existing=True)
            print('PASS open file kept and both completed drafts discarded', flush=True)


if __name__ == '__main__':
    main()

"""Lab and Separation PDF bytes and findings; synthetic fixtures, no desktop input."""
import argparse
import base64
import json
import os
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET
from pypdf import PdfReader
from pypdf.generic import ContentStream, IndirectObject, StreamObject

SVG = '{http://www.w3.org/2000/svg}'
PROOF = '{urn:x-proof:document:1}'
# What the flat case paints, in the order its reopened copy is read: the shape, then type A and B.
FLAT_LAB = (('shape', 'fill', (55, 20, -30)), ('shape', 'stroke', (65, -12, 31)), ('type', 'fill', (50, 0, 0)),
            ('type', 'fill', (70, 10, 20)), ('type', 'stroke', (60, -5, 10)))
# Independent D50 Lab to sRGB transforms with Little CMS 2.16 and 2.19.1 agree to the byte.
FLAT_RGB = ((146, 121, 184), (151, 163, 101), (119, 119, 119), (199, 164, 135), (141, 147, 127))


def page_paints(pdf):
    """Collect paints used on paths and text, including the Forms the page actually invokes."""
    reader = PdfReader(pdf, strict=True)
    page, = reader.pages
    painted = set()

    def scan(content, resources, state):
        stack = []
        for args, operator in content.operations:
            op = operator.decode('ascii')
            role = 'stroke' if op.isupper() else 'fill'
            if op == 'q':
                stack.append(state.copy())
            elif op == 'Q':
                state = stack.pop()
            elif op == 'Tr':
                state['mode'] = int(args[0])
            elif op in ('cs', 'CS'):
                name, = args
                if not name.startswith('/Device'):
                    space = resources['/ColorSpace'][name]
                    name = space[0] if isinstance(space, list) else space
                    if name == '/ICCBased':
                        profile = space[1].get_object()
                        if profile.get('/N') == 3 and profile.get_data()[16:20] == b'RGB ':
                            name = '/ICCBasedRGB'
                state[role] = name[1:], ()
            elif op.lower() in ('g', 'rg', 'k', 'sc', 'scn'):
                kind = {'g': 'DeviceGray', 'rg': 'DeviceRGB', 'k': 'DeviceCMYK'}.get(op.lower(), state[role][0])
                values = tuple(round(float(v) * 255, 2) if kind in ('DeviceRGB', 'ICCBasedRGB') else
                               round(float(v), 5) for v in args)
                state[role] = kind, values
            elif op in ('Tj', 'TJ', "'", '"'):
                for part in {0: ('fill',), 1: ('stroke',), 2: ('fill', 'stroke')}.get(state['mode'] % 4, ()):
                    painted.add(('type', part) + state[part])
            elif op in ('f', 'F', 'f*', 'B', 'B*', 'b', 'b*', 'S', 's'):
                if op[0] in 'fFBb':
                    painted.add(('shape', 'fill') + state['fill'])
                if op[0] in 'SsBb':
                    painted.add(('shape', 'stroke') + state['stroke'])
            elif op == 'Do':
                form = resources['/XObject'][args[0]]
                if form['/Subtype'] == '/Form':
                    scan(ContentStream(form, reader), form.get('/Resources', resources).get_object(), state.copy())

    black = 'DeviceGray', (0.0,)
    scan(page.get_contents(), page['/Resources'], dict(fill=black, stroke=black, mode=0))
    return painted


def look(pdf):
    try:
        return page_paints(pdf)
    except Exception as error:  # A failed check with its reason, so that the rest still run.
        return f'could not be read: {error!r}'


def paint(element, inherited):
    style = dict(part.split(':', 1) for part in element.get('style', '').split(';') if ':' in part)
    own = {key: style.get(key, element.get(key)) for key in ('fill', 'stroke', 'stroke-width')}
    return {**inherited, **{key: value.strip() for key, value in own.items() if value}}


def type_runs(element, inherited):
    """The characters of a text element, piece by piece, each with the paint it is shown in."""
    own = paint(element, inherited)
    if (element.text or '').strip():
        yield element.text.strip(), own
    for child in element:
        yield from type_runs(child, own)
        if (child.tail or '').strip():
            yield child.tail.strip(), own


def levels(look, role):
    match = re.fullmatch(r'#([0-9a-fA-F]{6})', look.get(role, ''))
    width = re.match(r'[\d.]+', look.get('stroke-width', ''))
    if not match or role == 'stroke' and not (width and float(width[0]) > 0):
        return None
    return tuple(bytes.fromhex(match[1]))


def flat_round_trip(run, check, pdf, ai, out):
    """Both pages keep Lab; the native records come back as editable RGB, and print as that RGB."""
    lab = {(where, role, 'Lab', numbers) for where, role, numbers in FLAT_LAB}
    for label, path in (('PDF', pdf), ('native .ai page', ai)):
        painted = look(path)
        check(f'flat: {label} paints exactly the five Lab colours', painted == lab, painted)

    svg, again = out / 'flat-native.svg', out / 'flat-native.pdf'
    opened = run('flat-native-open', ai, svg)
    data = svg.read_bytes() if svg.is_file() else b'<svg/>'
    root = ET.fromstring(data)
    paths, types = list(root.iter(SVG + 'path')), list(root.iter(SVG + 'text'))
    # Only the native importer names the composer. The PDF page would open with neither sign.
    check('flat: .ai reopens from its own records', opened.returncode == 0 and svg.is_file() and
          b'opens from its PDF page' not in opened.stdout + opened.stderr and
          len(types) == 1 and types[0].get(PROOF + 'ai-text-composer') and not list(root.iter(SVG + 'image')))
    shapes = [paint(path, {}) for path in paths]
    runs = [run for element in types for run in type_runs(element, {})]
    shape = [levels(shapes[0], role) for role in ('fill', 'stroke')] if len(shapes) == 1 and paths[0].get('d') else [None]
    check('flat: reopened shape is one path with an RGB fill and stroke', all(shape), shapes)
    letters = ([levels(runs[0][1], 'fill'), levels(runs[1][1], 'fill'), levels(runs[1][1], 'stroke')]
               if [words for words, _ in runs] == ['A', 'B'] and runs[0][1].get('stroke', 'none') == 'none' else [None])
    check('flat: reopened type is editable runs A and B in RGB, with only B stroked', all(letters), runs)
    check('flat: reopened SVG holds no Lab', svg.is_file() and b'lab(' not in data.lower())

    rgb = shape + letters if all(shape + letters) else []
    printed = run('flat-native-print', svg, again)
    painted = look(again)
    check('flat: reopened file prints its five colours in profiled RGB', printed.returncode == 0 and rgb and painted ==
          {(where, role, 'ICCBasedRGB', numbers) for (where, role, _), numbers in zip(FLAT_LAB, rgb)}, painted)
    check('flat: editable colours match the five D50 to sRGB conversions', tuple(rgb) == FLAT_RGB, rgb)


def serialized(pdf):
    reader = PdfReader(pdf, strict=True)
    data = pdf.read_bytes()
    # Inspect original decoded bytes, including compressed object dictionaries and text commands.
    for generation, objects in reader.xref.items():
        for number in objects:
            if number:
                obj = reader.get_object(IndirectObject(number, generation, reader))
                if isinstance(obj, StreamObject):
                    data += obj.get_data()
    return data


def profiled_lab(effects=False):
    """An embedded D50 Lab profile, with a visibly different SVG fallback."""
    from PIL import ImageCms
    raw = ImageCms.ImageCmsProfile(ImageCms.createProfile('LAB')).tobytes()
    icc = base64.b64encode(raw).decode('ascii')
    color = '#9162bc icc-color(SampleLab, 0.55, 0.64, 0.38)'
    profile = ('<defs><color-profile id="profile" name="SampleLab" rendering-intent="relative-colorimetric" '
               f'xmlns:xlink="http://www.w3.org/1999/xlink" xlink:href="data:application/vnd.iccprofile;base64,{icc}"/>')
    if effects:
        patch = ''.join(f'<stop path="{path}" stop-color="{color}"/>' for path in
                        ('l35,0', 'l0,35', 'l-35,0', 'l0,-35'))
        return (profile +
                f'<linearGradient id="g"><stop stop-color="{color}"/><stop offset="1" stop-color="{color}"/></linearGradient>'
                f'<radialGradient id="r"><stop stop-color="{color}"/><stop offset="1" stop-color="red"/></radialGradient>'
                '<meshgradient id="m" x="110" y="10" gradientUnits="userSpaceOnUse"><meshrow><meshpatch>'
                f'{patch}</meshpatch></meshrow></meshgradient>'
                '<filter id="fx"><feGaussianBlur stdDeviation="1"/></filter></defs>'
                '<rect id="linear" x="10" y="10" width="35" height="35" fill="url(#g)"/>'
                '<rect id="mixed" x="60" y="10" width="35" height="35" fill="url(#r)"/>'
                '<rect id="mesh" x="110" y="10" width="35" height="35" fill="url(#m)"/>'
                f'<rect id="blur" x="160" y="10" width="35" height="35" fill="{color}" filter="url(#fx)"/>')
    return (profile +
            f'<linearGradient id="sw" inkscape:swatch="solid"><stop stop-color="{color}"/></linearGradient></defs>'
            f'<rect id="flat" x="2" y="2" width="33" height="33" fill="{color}" stroke="{color}" stroke-width="2"/>'
            f'<rect id="current" x="40" width="35" height="35" color="{color}" fill="currentColor"/>'
            f'<rect id="solid" x="80" width="35" height="35" fill="url(#sw)"/>'
            f'<text id="type" x="10" y="64" style="font-family:Arial;font-size:18px;fill:{color}">Test</text>'
            '<text id="swatchtype" x="10" y="90" style="font-family:Arial;font-size:18px;fill:url(#sw)">Test</text>')


def check_profiled_lab(run, check, source, pdf, out):
    ai = out / 'profile-lab.ai'
    saved = run('profile-lab-ai', source, ai, '--export-extension=org.inkscape.output.ai.native')
    warning = b'Editable Illustrator artwork stores process Lab fills and strokes as RGB.'
    check('profile Lab owners get one editable RGB warning',
          saved.returncode == 0 and saved.stderr.count(warning) == 1 and
          b'Warning [current, flat, solid, swatchtype, type]: ' + warning in saved.stderr)
    for path in (pdf, ai):
        painted = look(path)
        valid = isinstance(painted, set) and {(w, r, k) for w, r, k, v in painted} == {
            ('shape', 'fill', 'Lab'), ('shape', 'stroke', 'Lab'), ('type', 'fill', 'Lab')}
        expected = (55, 35.2, -31.1)
        check(f'{path.name} uses D50 Lab units for both shapes and type',
              valid and all(len(v) == 3 and all(abs(a - b) < 0.1 for a, b in zip(v, expected))
                            for w, r, k, v in painted), painted)

    if not ai.is_file():
        return
    back = out / 'profile-lab-native.svg'
    opened = run('profile-lab-open', ai, back)
    root = ET.parse(back).getroot() if back.is_file() else ET.Element('svg')
    texts = list(root.iter(SVG + 'text'))
    check('profile Lab file opens from editable records',
          opened.returncode == 0 and b'opens from its PDF page' not in opened.stdout + opened.stderr and
          len(texts) == 2 and all(t.get(PROOF + 'ai-text-composer') for t in texts))
    values = [levels(paint(p, {}), 'fill') for p in root.iter(SVG + 'path')]
    values += [levels(style, 'fill') for t in texts for _, style in type_runs(t, {})]
    check('native copy keeps the intended purple on shapes and type',
          len(values) == 5 and all(v and max(abs(a - b) for a, b in zip(v, (171, 109, 187))) <= 2 for v in values),
          values)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for option in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        ap.add_argument('--' + option, type=Path, required=True)
    ap.add_argument('--only', action='append', help='Run one named case. Repeat to include another case.')
    args = ap.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C')
    env['PATH'] = str(args.dll_dir.resolve()) + os.pathsep + env['PATH']
    env['INKSCAPE_DATADIR'] = str(args.data_dir.resolve())
    for name in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / name.lower()
        folder.mkdir()
        env[name] = str(folder)
    checks = []

    def check(name, value, evidence=None):
        checks.append(dict(name=name, passed=bool(value)))
        print(('PASS ' if value else 'FAIL ') + name, flush=True)
        if evidence is not None:
            checks[-1]['evidence'] = evidence
            if not value:
                print(f'     {evidence}', flush=True)

    def run(label, source, target, *extra):
        result = subprocess.run([str(args.inkscape.resolve()), str(source), f'--export-filename={target}', *extra],
                                env=env, capture_output=True, timeout=240)
        (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
        return result

    head = ('<svg xmlns="http://www.w3.org/2000/svg" '
            'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
            'xmlns:proof="urn:x-proof:document:1" width="200" height="100">')
    flat = ('<rect id="flat" x="10" y="10" width="80" height="70" fill="lab(55 20 -30)" '
            'stroke="lab(65 -12 31)" stroke-width="3"/>'
            '<text id="type" x="100" y="40" style="font-family:Arial;font-size:20px;fill:lab(50 0 0)">A'
            '<tspan style="fill:lab(70 10 20);stroke:lab(60 -5 10);stroke-width:0.5">B</tspan></text>')
    stops = '<stop stop-color="lab(55 20 -30)"/><stop offset="1" stop-color="red"/>'
    mesh = ('<meshgradient id="g" x="10" y="10" gradientUnits="userSpaceOnUse"><meshrow><meshpatch>' +
            ''.join(f'<stop path="{path}" stop-color="lab(55 20 -30)"/>' for path in
                    ('l80,0', 'l0,70', 'l-80,0', 'l0,-70')) + '</meshpatch></meshrow></meshgradient>')
    cases = {
        'flat': flat,
        'filtered': '<defs><filter id="f"><feGaussianBlur stdDeviation="1"/></filter></defs>'
                    '<rect id="target" width="80" height="80" fill="lab(55 20 -30)" filter="url(#f)"/>',
        'swatch': '<defs><linearGradient id="g" inkscape:swatch="solid"><stop stop-color="lab(55 20 -30)"/>'
                  '</linearGradient></defs><rect width="80" height="80" fill="url(#g)"/>',
        'gradient': f'<defs><linearGradient id="g">{stops}</linearGradient></defs>'
                    '<rect id="target" width="80" height="80" fill="url(#g)"/>',
        'radial': f'<defs><radialGradient id="g">{stops}</radialGradient></defs>'
                  '<rect id="target" width="80" height="80" fill="url(#g)"/>',
        'mesh': f'<defs>{mesh}</defs><rect id="target" width="100" height="90" fill="url(#g)"/>',
        'pattern': '<defs><pattern id="g" patternUnits="userSpaceOnUse" width="20" height="20">'
                   '<rect width="10" height="20" fill="lab(55 20 -30)"/></pattern></defs>'
                   '<rect width="100" height="90" fill="url(#g)"/>',
        'empty': '<defs><linearGradient id="g" inkscape:swatch="solid" proof:ink="" '
                 'proof:ink-alternate="device-cmyk(0 1 0 0)"><stop stop-color="red"/></linearGradient></defs>'
                 '<rect id="target" width="80" height="80" fill="url(#g)"/>',
        'name': '<defs><linearGradient id="g" inkscape:swatch="solid" proof:ink="Encre \u00e9 [%/#]()" '
                'proof:ink-alternate="device-cmyk(0 1 0 0)"><stop stop-color="red"/></linearGradient></defs>'
                '<rect id="target" width="80" height="80" fill="url(#g)"/>',
    }
    if not args.only or 'profile-lab' in args.only:
        cases['profile-lab'] = profiled_lab()
    if not args.only or 'profile-effects' in args.only:
        cases['profile-effects'] = profiled_lab(effects=True)
    if args.only and set(args.only) - cases.keys():
        ap.error('unknown case: ' + ', '.join(sorted(set(args.only) - cases.keys())))
    for label, body in cases.items():
        if args.only and label not in args.only:
            continue
        source, pdf = out / (label + '.svg'), out / (label + '.pdf')
        source.write_text(head + body + '</svg>', encoding='utf-8')
        result = run(label, source, pdf)
        text = result.stderr.decode('utf-8', 'replace')
        check(label + ': PDF written', result.returncode == 0 and pdf.is_file())
        if not pdf.is_file():
            continue
        data = serialized(pdf)
        if label == 'profile-effects':
            check('profile Lab effects identify each RGB conversion once',
                  all(text.count(f'Warning [{owner}]: Lab colour was converted to RGB.') == 1
                      for owner in ('linear', 'mixed', 'mesh', 'blur')), text)
        if label == 'profile-lab':
            check('Lab profile conversion named', 'Lab profile SampleLab was converted to D50 Lab for PDF.' in text)
            check_profiled_lab(run, check, source, pdf, out)
        if label == 'mesh':
            raw = pdf.read_bytes()
            dictionaries = re.findall(rb'<<(.*?)>>\s*stream\r?\n', raw, re.S)
            check('mesh: exactly one Length per original stream dictionary', dictionaries and all(
                len(re.findall(rb'/Length\b', dictionary)) == 1 for dictionary in dictionaries))
            correct = True
            for match in re.finditer(rb'<<(.*?)>>\s*stream\r?\n', raw, re.S):
                length = re.search(rb'/Length\s+(\d+)\s*(?:/|>>|$)', match[1])
                if length:
                    end = match.end() + int(length[1])
                    correct = correct and raw[end:].startswith((b'\nendstream', b'\r\nendstream'))
                else:
                    correct = False
            check('mesh: declared lengths match original stream bytes', correct)
        if label in ('flat', 'empty'):
            ai = out / (label + '.ai')
            previous = b'previous destination'
            if label == 'empty':
                ai.write_bytes(previous)
            saved = run(label + '-ai', source, ai, '--export-extension=org.inkscape.output.ai.native')
            if label == 'flat':
                check('native page: Lab space retained', saved.returncode == 0 and ai.is_file() and b'/Lab' in serialized(ai))
                warning = b'Editable Illustrator artwork stores process Lab fills and strokes as RGB.'
                check('native process Lab conversion reported once for the path and type',
                      saved.stderr.count(warning) == 1 and b'Warning [flat, type]: ' + warning in saved.stderr)
            else:
                check('empty name: native refusal preserves destination', saved.returncode != 0 and ai.read_bytes() == previous and
                      b'Error [target]: Spot ink name is empty.' in saved.stderr)
        if label in ('flat', 'swatch', 'pattern'):
            check(label + ': one Lab space, no conversion finding', data.count(b'/Lab') == 1 and
                  'export findings' not in text)
            match = re.search(rb'/WhitePoint\s*\[([^]]+)\]', data)
            check(label + ': D50 white point', match and [float(v) for v in match[1].split()] == [0.9642, 1, 0.8249])
            match = re.search(rb'/Range\s*\[([^]]+)\]', data)
            check(label + ': stated a/b range', match and [float(v) for v in match[1].split()] == [-128, 127, -128, 127])
        if label == 'flat':
            for values, op in (((55, 20, -30), 'scn'), ((65, -12, 31), 'SCN'),
                               ((70, 10, 20), 'scn'), ((60, -5, 10), 'SCN')):
                operands = ' '.join(f'{v:.6f}' for v in values)
                check(f'flat: {operands} {op}', (operands + ' ' + op).encode() in data)
            flat_round_trip(run, check, pdf, ai, out)
        if label in ('gradient', 'radial', 'mesh', 'filtered'):
            check(label + ': RGB fallback named on object', 'Warning [target]: Lab colour was converted to RGB.' in text)
        if label == 'empty':
            check('empty name: error finding names object', 'Error [target]: Spot ink name is empty.' in text)
        if label == 'name':
            check('name: UTF-8 and PDF delimiter bytes escaped',
                  b'/Separation /Encre#20#c3#a9#20#5b#25#2f#23#5d#28#29' in data)
    (out / 'summary.json').write_text(json.dumps(checks, indent=2, default=sorted), encoding='utf-8')
    raise SystemExit(0 if all(c['passed'] for c in checks) else 1)


if __name__ == '__main__':
    main()

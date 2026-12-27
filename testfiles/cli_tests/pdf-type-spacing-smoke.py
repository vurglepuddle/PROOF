# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure actual tracking in the PDF relative to the canvas at every letter."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import Image


W, H, Z = 420, 104, 4
LETTERS = 'IIIIIIII'


def line(extra='', text=LETTERS):
    return f'<text x="24" y="80" font-size="80" font-family="Arial" {extra}>{text}</text>'


CASES = {
    'positive': line('letter-spacing="8"'),
    'negative': line('letter-spacing="-6"'),
    'plain': line(),
    'inherited': '<g letter-spacing="8">' + line() + '</g>',
    'reset': line(text='II<tspan letter-spacing="8">III</tspan>III'),
    'words': line('letter-spacing="5" word-spacing="10"', 'IIII IIII'),
    'split': line('letter-spacing="8" stroke="black" stroke-width="2" stroke-opacity=".5"'),
    'clip': ('<defs><clipPath id="letters">' + line('letter-spacing="8"') + '</clipPath></defs>'
             f'<rect width="{W}" height="{H}" clip-path="url(#letters)"/>'),
}

# These are adjacent letters of one story, with no individual x positions.
# Only G leaves the layout. B, C, E and F still reserve their advances.
VISIBILITY = ('A<tspan visibility="hidden">B</tspan>'
              '<tspan visibility="hidden"><tspan>C</tspan><tspan visibility="visible">D</tspan></tspan>'
              '<tspan opacity="0">E</tspan><tspan opacity="0"><tspan opacity="1">F</tspan></tspan>'
              '<tspan display="none">G</tspan><tspan>H</tspan>')
REFERENCE = 'ABCDEFH'
# Opacity affects the paint of E and F, but both still contribute clip geometry.
VISIBLE = {'visibility': 'ADH', 'visibility-clip': 'ADEFH'}

# Two coincident Hs in one group, then the same pair in separate groups.
# A nested half, a stroked underlined letter and an opaque sibling follow.
OPACITY = ('<text x="7" y="76" font-size="52" font-family="Arial" font-weight="bold">H'
           '<tspan x="65" opacity=".5">H</tspan>'
           '<tspan opacity=".5"><tspan x="123">H</tspan><tspan x="123">H</tspan></tspan>'
           '<tspan x="181" opacity=".5">H</tspan><tspan x="181" opacity=".5">H</tspan>'
           '<tspan opacity=".5"><tspan x="239" opacity=".5">H</tspan></tspan>'
           '<tspan x="297" opacity=".5" stroke="black" stroke-width="4" text-decoration="underline">H</tspan>'
           '<tspan x="355">H</tspan></text>')

CLONES = ('<g font-size="52" font-family="Arial" font-weight="bold">'
          '<text id="original" x="7" y="76"><tspan opacity=".5">X</tspan></text>'
          '<use id="one-copy" xlink:href="#original" x="58"/>'
          '<use xlink:href="#one-copy" x="58"/>'
          '<use xlink:href="#original" x="174" opacity=".5"/>'
          '<use xlink:href="#original" x="232" fill="#008"/>'
          '<defs><text id="from-ink" x="297" y="76"><tspan opacity=".5" fill="context-fill">X</tspan></text>'
          '<text id="from-line" x="355" y="76"><tspan opacity=".5" fill="context-stroke">X</tspan></text></defs>'
          '<use xlink:href="#from-ink" fill="#008"/><use xlink:href="#from-line" stroke="#008"/></g>')


# Only the source, just left of the page, is selected for Object to Path.
# Each clone supplies two colours. Explicit black and no stroke look like
# the defaults on the source but must still override both clones' paints.
CONTEXT = ('<text id="shared-letters" x="-412" y="76" font-size="52" font-family="Arial" font-weight="bold">'
           '<tspan fill="context-fill" stroke="none" fill-opacity=".5"><tspan>I</tspan></tspan>'
           '<tspan x="-362" fill="context-stroke" stroke="none">I</tspan>'
           '<tspan x="-312" fill="black" stroke="none">I</tspan>'
           '<tspan x="-262" stroke="none">I</tspan></text>'
           '<use xlink:href="#shared-letters" x="420" fill="#c24" stroke="#268" stroke-width="4"/>'
           '<use xlink:href="#shared-letters" x="620" fill="#268" stroke="#c24" stroke-width="4"/>')


def context_samples(file, image, top):
    red, blue, black = (204, 34, 68), (34, 102, 136), (0, 0, 0)
    for start, fill, stroke in ((8, red, blue), (208, blue, red)):
        half = tuple((255 + c) // 2 for c in fill)
        for x, expected in zip(range(start, start + 200, 50), (half, stroke, black, fill)):
            patch = image.crop(((x - 4) * Z, top + 22 * Z, (x + 42) * Z, top + 82 * Z))
            ink = tuple(channel[0] for channel in patch.convert('RGB').getextrema())
            assert max(abs(a - b) for a, b in zip(ink, expected)) <= 2, (file.name, x, ink, expected)


def clone_samples(file, image, top):
    gray, light, blue = (127, 127, 127), (191, 191, 191), (127, 127, 195)
    for x, expected in zip(range(7, 356, 58), (gray, gray, gray, light, blue, blue, blue)):
        patch = image.crop((x * Z, top + 22 * Z, (x + 50) * Z, top + 76 * Z))
        ink = tuple(channel[0] for channel in patch.convert('RGB').getextrema())
        assert max(abs(a - b) for a, b in zip(ink, expected)) <= 2, (file.name, 'clone', x, ink, expected)


def opacity_samples(file, image, top):
    # Interior coverage, independent of hinting or subpixel edge positions.
    def darkest(x, a=22, b=76):
        rect = (x * Z, top + a * Z, (x + 50) * Z, top + b * Z)
        return image.crop(rect).convert('L').getextrema()[0]

    shades = [darkest(x) for x in range(7, 356, 58)]
    assert all(abs(v - want) <= 2 for v, want in zip(shades, (0, 127, 127, 63, 191, 127, 0))), (
        file.name, 'opacity on overlapping letters', shades)
    assert abs(darkest(297, 78, 97) - 127) <= 2, (file.name, 'opacity on underline', darkest(297, 78, 97))


def visibility_line(text):
    return f'<text x="24" y="80" font-size="56" font-family="Arial" letter-spacing="4">{text}</text>'


def centres(file, names):
    # At mid-height every I has one stem. Measure both edges to avoid confusing
    # slight differences in the weight or hinting of a font with a misplaced glyph.
    with Image.open(file) as image:
        if 'opacity' in names:
            opacity_samples(file, image, names.index('opacity') * H * Z)
        if 'opacity-clones' in names:
            clone_samples(file, image, names.index('opacity-clones') * H * Z)
        if 'context-path' in names:
            context_samples(file, image, names.index('context-path') * H * Z)
        ink = image.convert('L').point(lambda value: int(value < 128))
    result = {}
    for i, name in enumerate(names):
        if name in ('opacity', 'opacity-clones', 'context-path'):
            continue
        if name in VISIBLE or name == 'reference':
            # All columns covered by each uppercase letter, including its curved edges.
            top = i * H * Z
            row = ink.crop((0, top, ink.width, top + H * Z)).getprojection()[0]
            expected = VISIBLE.get(name, REFERENCE)
        else:
            y = (i * H + 52) * Z
            row = ink.crop((0, y, ink.width, y + 1)).getprojection()[0]
            expected = LETTERS
        edges = [j for j, (left, right) in enumerate(zip([0, *row], [*row, 0])) if left != right]
        assert len(edges) == 2 * len(expected), (file.name, name, 'edges', edges)
        result[name] = [(a + b) / (2 * Z) for a, b in zip(edges[::2], edges[1::2])]
    for name, letters in VISIBLE.items():
        if name in names:
            delta = [x - result['reference'][REFERENCE.index(c)] for x, c in zip(result[name], letters)]
            assert max(map(abs, delta)) <= .5, (file.name, name, 'hidden letter advances', delta)
    return result


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=[*CASES, *VISIBLE, 'opacity', 'opacity-clones', 'context-path'], nargs='+')
    parser.add_argument('--outline', action='store_true', help='Check the PDF after converting text to paths')
    args = parser.parse_args()
    names = list(dict.fromkeys(args.only or CASES))
    rows = dict(CASES, opacity=OPACITY)
    rows['opacity-clones'] = CLONES
    rows['context-path'] = CONTEXT
    if any(name in VISIBLE for name in names):
        names.append('reference')
        rows.update(visibility=visibility_line(VISIBILITY), reference=visibility_line(REFERENCE))
        rows['visibility-clip'] = ('<defs><clipPath id="span-clip">' + rows['visibility'] + '</clipPath></defs>'
                                   f'<rect width="{W}" height="{H}" clip-path="url(#span-clip)"/>')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    assert (args.data_dir / 'inkscape/ui/units.xml').is_file(), 'missing Inkscape units.xml'
    env = dict(os.environ, OMP_NUM_THREADS='1', LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir(exist_ok=True)
        env[key] = str(folder)

    def run(*command):
        done = subprocess.run(command, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=90)
        assert not done.returncode, (done.returncode, done.stderr[-600:])
        assert b'Partial opacity on a text span' not in done.stderr + done.stdout, done.stderr[-600:]

    svg, pdf = out / 'spacing.svg', out / 'spacing.pdf'
    height = H * len(names)
    body = ''.join(f'<g transform="translate(0 {H*i})">{rows[name]}</g>' for i, name in enumerate(names))
    svg.write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
      width="{W}" height="{height}" viewBox="0 0 {W} {height}">
      <rect width="{W}" height="{height}" fill="white"/>{body}</svg>''', encoding='utf-8')
    options = ['--export-text-to-path'] if args.outline else []
    run(args.inkscape.resolve(), svg, '--export-area-page', f'--export-dpi={96*Z}', '--export-type=png,pdf', *options)
    if {'visibility', 'opacity', 'opacity-clones'}.intersection(names) or args.outline:
        from pypdf import PdfReader
        # Tracking controls, if also requested, contain only I and spaces.
        page, = PdfReader(pdf).pages
        extracted = ''.join(page.extract_text().split())
        # A clip may be stored as live text or outlines. The painted row must still extract once.
        letters = dict(VISIBLE, reference=REFERENCE, opacity='H' * 9)
        letters['opacity-clones'] = 'X' * 7
        expected = ''.join(letters.get(name, '') for name in names)
        without_clip = ''.join(letters.get(name, '') for name in names if name != 'visibility-clip')
        if args.outline:
            assert not extracted, ('letters left in an outlined PDF', extracted)
        else:
            assert extracted.replace('I', '') in (expected, without_clip), ('extracted text', extracted)
    run(args.pdftoppm.resolve(), '-singlefile', '-png', '-r', str(96*Z), pdf, out / 'poppler')
    run(args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m', f'-r{96*Z}',
        '-dGridFitTT=0', '-dGraphicsAlphaBits=4', '-dTextAlphaBits=4', '-o', out / 'gs.png', pdf)
    screen = centres(out / 'spacing.png', names)
    if 'context-path' in names:
        from xml.etree import ElementTree as ET
        outlined = out / 'source-path.png'
        saved = out / 'source-path.svg'
        run(args.inkscape.resolve(), svg, '--actions=select-by-id:shared-letters;object-to-path;select-clear;'
            f'export-area-page;export-dpi:{96*Z};export-filename:{outlined.as_posix()};export-do;'
            f'export-filename:{saved.as_posix()};export-do')
        tree = ET.parse(saved)
        source = tree.find('.//*[@id="shared-letters"]')
        assert source is not None and len(source.findall('.//{*}path')) == 4, 'source was not outlined'
        assert sum(u.get('{http://www.w3.org/1999/xlink}href', u.get('href')) == '#shared-letters'
                   for u in tree.findall('.//{*}use')) == 2, 'clone was unlinked'
        with Image.open(outlined) as image:
            context_samples(outlined, image, names.index('context-path') * H * Z)
    if {'positive', 'plain', 'negative'}.issubset(names):
        for name, spacing in (('positive', 8), ('negative', -6)):
            gaps = [a - b for a, b in zip(screen[name], screen['plain'])]
            assert max(abs(gap - i * spacing) for i, gap in enumerate(gaps)) <= .25, (name, 'canvas', gaps)
    errors = []
    for renderer in ('poppler', 'gs'):
        actual = centres(out / (renderer + '.png'), names)
        for name in screen:
            delta = [a - b for a, b in zip(actual[name], screen[name])]
            if max(map(abs, delta)) > .5:
                errors.append((renderer, name, delta))
    assert not errors, errors
    if 'visibility' in names:
        action = 'become paths' if args.outline else 'extract'
        print(f'PASS visible letters {action} and keep their advances on canvas, in Poppler and in Ghostscript')
    if 'visibility-clip' in names:
        print('PASS transparent letters clip and later letters stay aligned on canvas, in Poppler and in Ghostscript')
    if 'opacity' in names:
        print('PASS grouped opacity on nested, overlapping, stroked and underlined letters')
    if 'opacity-clones' in names:
        print('PASS clone opacity on plain, nested and context-coloured type')
    if 'context-path' in names:
        print('PASS both clones keep context colours, explicit paint and opacity after outlining the source')
    tracking = sum(name in CASES for name in names)
    if tracking:
        print(f'PASS {tracking} tracking controls in Poppler and Ghostscript')


if __name__ == '__main__':
    main()

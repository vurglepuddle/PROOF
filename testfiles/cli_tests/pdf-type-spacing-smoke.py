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


def visibility_line(text):
    return f'<text x="24" y="80" font-size="56" font-family="Arial" letter-spacing="4">{text}</text>'


def centres(file, names):
    # At mid-height every I has one stem. Measure both edges to avoid confusing
    # slight differences in the weight or hinting of a font with a misplaced glyph.
    with Image.open(file) as image:
        ink = image.convert('L').point(lambda value: int(value < 128))
    result = {}
    for i, name in enumerate(names):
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
    parser.add_argument('--only', choices=[*CASES, *VISIBLE], nargs='+')
    parser.add_argument('--outline', action='store_true', help='Check the PDF after converting text to paths')
    args = parser.parse_args()
    names = list(dict.fromkeys(args.only or CASES))
    rows = dict(CASES)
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

    svg, pdf = out / 'spacing.svg', out / 'spacing.pdf'
    height = H * len(names)
    body = ''.join(f'<g transform="translate(0 {H*i})">{rows[name]}</g>' for i, name in enumerate(names))
    svg.write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{height}" viewBox="0 0 {W} {height}">
      <rect width="{W}" height="{height}" fill="white"/>{body}</svg>''', encoding='utf-8')
    options = ['--export-text-to-path'] if args.outline else []
    run(args.inkscape.resolve(), svg, '--export-area-page', f'--export-dpi={96*Z}', '--export-type=png,pdf', *options)
    if 'visibility' in names or args.outline:
        from pypdf import PdfReader
        # Tracking controls, if also requested, contain only I and spaces.
        page, = PdfReader(pdf).pages
        extracted = ''.join(page.extract_text().split())
        # A clip may be stored as live text or outlines. The painted row must still extract once.
        expected = ''.join(VISIBLE.get(name, '') for name in names) + REFERENCE
        if args.outline:
            assert not extracted, ('letters left in an outlined PDF', extracted)
        else:
            assert extracted.replace('I', '') in (expected, 'ADH' + REFERENCE), ('extracted text', extracted)
    run(args.pdftoppm.resolve(), '-singlefile', '-png', '-r', str(96*Z), pdf, out / 'poppler')
    run(args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m', f'-r{96*Z}',
        '-dGridFitTT=0', '-dGraphicsAlphaBits=4', '-dTextAlphaBits=4', '-o', out / 'gs.png', pdf)
    screen = centres(out / 'spacing.png', names)
    if {'positive', 'plain', 'negative'}.issubset(names):
        for name, spacing in (('positive', 8), ('negative', -6)):
            gaps = [a - b for a, b in zip(screen[name], screen['plain'])]
            assert max(abs(gap - i * spacing) for i, gap in enumerate(gaps)) <= .25, (name, 'canvas', gaps)
    errors = []
    for renderer in ('poppler', 'gs'):
        actual = centres(out / (renderer + '.png'), names)
        for name in names:
            delta = [a - b for a, b in zip(actual[name], screen[name])]
            if max(map(abs, delta)) > .5:
                errors.append((renderer, name, delta))
    assert not errors, errors
    if 'visibility' in names:
        action = 'become paths' if args.outline else 'extract'
        print(f'PASS visible letters {action} and keep their advances on canvas, in Poppler and in Ghostscript')
    if 'visibility-clip' in names:
        print('PASS transparent letters clip and later letters stay aligned on canvas, in Poppler and in Ghostscript')
    tracking = sum(name in CASES for name in names)
    if tracking:
        print(f'PASS {tracking} tracking controls in Poppler and Ghostscript')


if __name__ == '__main__':
    main()

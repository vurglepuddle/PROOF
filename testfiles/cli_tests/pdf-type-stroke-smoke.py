# SPDX-License-Identifier: GPL-2.0-or-later
"""Selectable translucent strokes on type. One synthetic sheet, no desktop."""
import argparse
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image
from pypdf import PdfReader
from pypdf.generic import ContentStream


W, H, Z = 272, 144, 4
CYAN = 'device-cmyk(1 0 0 0)'
YELLOW = 'device-cmyk(0 0 1 0)'


def row(word, extra='', x='32', y=78):
    return f'<text x="{x}" y="{y}" {extra}>{word}</text>'


# Drawing, expected extracted characters, live stroke operations, peak ink (8 bit).
# Explicit x positions create two runs. Tight tracking keeps one compound stroke.
CASES = {
    'word': (row('Café'), 'Café', 1, 128),
    'tight': (row('HH', 'letter-spacing="-40"'), 'HH', 1, 128),
    'separate': (row('OO', x='32 33'), 'OO', 2, 192),
    'joins': (row('VMW', 'font-weight="bold" stroke-width="16" stroke-miterlimit="10"', y=112), 'VMW', 1, 128),
    'nested': (f'<rect width="{W}" height="{H}" fill="{YELLOW}" stroke="none"/>'
               '<g opacity=".5">' + row('Ink') + '</g>', 'Ink', 1, 64),
    'rgb': (row('Type', 'stroke="#000"'), 'Type', 1, 128),
    # The fill alone is selectable. The stroke must not add a duplicate copy.
    'filled': (row('AB', f'fill="{YELLOW}"'), 'AB', 0, 128),
    'stretched': (row('HH', 'textLength="190" lengthAdjust="spacingAndGlyphs"'), '', 0, 128),
    'even': (row('Pen', 'proof:even-stroke="true" transform="scale(1.6 1)"'), '', 0, 128),
    'dashed': (row('HI', 'stroke-dasharray="9 6"'), '', 0, 128),
    'server': (row('Ink', 'stroke="url(#g)"'), '', 0, 128),
    'unembeddable': (row('HH', 'id="missing-font"'), '', 0, 128),
}


def structure(reader, names):
    page = reader.pages[0]
    expected = ''.join(CASES[name][1] for name in names)
    actual = ''.join(page.extract_text().split())
    assert actual == expected, ('extracted text', actual, expected)

    paths = []

    def visit(stream, resources, form=None):
        mode = 0
        for args, op in ContentStream(stream, reader).operations:
            if op == b'Do':
                child = resources['/XObject'][args[0]]
                assert child['/Subtype'] == '/Form', 'rasterized text'
                yield from visit(child, child.get('/Resources', resources).get_object(), child)
            elif op == b'Tf':
                assert '/ToUnicode' in resources['/Font'][args[0]]
            elif op == b'Tr':
                mode = int(args[0])
            elif op == b'S':
                paths.append(op)
            elif op in (b'Tj', b'TJ'):
                if mode == 1:
                    assert form['/Group']['/I'].value, 'stroke form must be isolated'
                yield mode

    modes = list(visit(page.get_contents(), page['/Resources']))
    assert modes == [mode for name in names for mode in ([0] if name == 'filled' else [1] * CASES[name][2])], modes
    assert len(paths) == sum(CASES[name][2] == 0 for name in names), ('outlined strokes', len(paths))


def compare(name, engine, reference, coverage, expected):
    # The cyan channel over paper, or the loss of red in the preview. Measure both the
    # strength and where it landed. A clipped miter can lose the tip without changing the peak.
    assert abs(int(coverage.max()) - expected) <= 2, (name, engine, coverage.max(), expected)
    assert int((coverage >= expected - 2).sum()) > 200, (name, engine, 'too little ink')
    # These two are path-fallback controls. Poppler clips the gradient's miter and dash
    # boundaries vary by renderer. Check the actual path operator, plate and strength.
    if reference is None or name in ('dashed', 'server'):
        return
    before = reference >= 40
    after = coverage >= 40
    for axis in (0, 1):
        a, b = (np.where(mask)[axis] for mask in (before, after))
        assert max(abs(a.min() - b.min()), abs(a.max() - b.max())) <= 2, (name, engine, axis)
    off = np.abs(reference - coverage) > 24
    interior = off.copy()
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            interior &= np.roll(off, (dy, dx), (0, 1))
    assert interior.sum() < 0.005 * before.sum(), (name, engine, 'geometry', interior.sum())


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', choices=list(CASES), nargs='+')
    args = parser.parse_args()
    names = list(dict.fromkeys(args.only or CASES))
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    assert (args.data_dir / 'inkscape/ui/units.xml').is_file(), 'missing Inkscape units.xml'
    env = dict(os.environ, OMP_NUM_THREADS='1', LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PROOF_TEST_PDF_FAILURE='font:missing-font', PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir(exist_ok=True)
        env[key] = str(folder)

    def run(*command):
        done = subprocess.run(command, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=90)
        assert not done.returncode, (done.returncode, done.stderr[-600:])

    svg, pdf = out / 'type.svg', out / 'type.pdf'
    height = H * len(names)
    body = ''.join(f'<g transform="translate(0 {H*i})">{CASES[name][0]}</g>' for i, name in enumerate(names))
    svg.write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
      proof:color-mode="CMYK" width="{W}" height="{height}" viewBox="0 0 {W} {height}">
      <defs><linearGradient id="g" gradientUnits="userSpaceOnUse" x2="{W}">
        <stop stop-color="{CYAN}"/><stop offset="1" stop-color="{CYAN}"/>
      </linearGradient></defs>
      <rect width="{W}" height="{height}" fill="device-cmyk(0 0 0 0)"/>
      <g font-family="Arial" font-size="64" stroke-width="6" stroke="{CYAN}" stroke-opacity=".5" fill="none">
        {body}
      </g></svg>''', encoding='utf-8')
    run(args.inkscape.resolve(), svg, '--export-area-page', f'--export-dpi={96*Z}', '--export-type=png,pdf')
    reader = PdfReader(pdf)
    structure(reader, names)
    run(args.pdftoppm.resolve(), '-singlefile', '-png', '-r', str(96*Z), pdf, out / 'poppler')
    run(args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiff32nc', f'-r{96*Z}',
        '-dGridFitTT=0', '-dGraphicsAlphaBits=4', '-dTextAlphaBits=4', '-o', out / 'plates.tif', pdf)
    screen, poppler = [255 - np.array(Image.open(out / png).convert('RGB').getchannel('R'), dtype=np.int16)
                       for png in ('type.png', 'poppler.png')]
    plates = np.array(Image.open(out / 'plates.tif'), dtype=np.int16)
    for i, name in enumerate(names):
        rows = slice(i*H*Z, (i+1)*H*Z)
        expected = CASES[name][3]
        compare(name, 'canvas', None, screen[rows], expected)
        compare(name, 'Poppler', screen[rows], poppler[rows], expected)
        if name != 'rgb':
            ink = plates[rows]
            compare(name, 'Ghostscript', screen[rows], ink[:, :, 0], expected)
            assert ink[:, :, (1, 3)].max() == 0, (name, 'unexpected magenta or black')
            if name == 'nested':
                assert np.abs(ink[:, :, 0] + ink[:, :, 2] - 255).max() <= 1, 'yellow knockout'
            elif name != 'filled':
                assert ink[:, :, 2].max() == 0, (name, 'unexpected yellow')
        print('PASS', name)


if __name__ == '__main__':
    main()

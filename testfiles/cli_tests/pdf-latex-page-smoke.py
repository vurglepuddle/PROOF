# SPDX-License-Identifier: GPL-2.0-or-later
"""Check a single PDF sheet against the LaTeX picture that includes it, without running TeX."""
import argparse
import os
from pathlib import Path
import re
import subprocess

from PIL import Image
from pypdf import PdfReader


# The center of the red square and the text baseline anchor are both at
# (40,20) from trim, even when the chosen artboard starts at (160,10).
SVG = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
 width="100" height="50" viewBox="0 0 100 50">{}</svg>"""
MARK = '<rect x="38" y="18" width="4" height="4" fill="#d63621"/>'
TEXT = '<text x="40" y="20" font-family="sans-serif" font-size="9" opacity=".5">Probe</text>'
SHEETS = """<defs>
 <view id="other" viewBox="0 0 100 50"/>
 <view id="chosen" viewBox="160 10 100 50" inkscape:bleed="4 6 8 2"/>
</defs>
<text x="10" y="20">Omitted</text>
<g transform="translate(160 10)">{}</g>"""
CASES = {
    'page': SHEETS.format(MARK + TEXT),
    'bare': TEXT + MARK,
    'stack': MARK + TEXT + '<rect x="42" y="14" width="4" height="6" fill="blue"/>',
}
ORDER_WARNING = b'Some graphics may appear behind LaTeX text'


def check(label, target, log, draw):
    page, = PdfReader(target).pages
    width, height = map(float, (page.mediabox.width, page.mediabox.height))
    with_bleed = label == 'page'
    expected = (81, 46.5) if with_bleed else (75, 37.5)
    assert abs(width - expected[0]) < .001 and abs(height - expected[1]) < .001, (label, page.mediabox)
    left, bottom = (1.5, 6) if with_bleed else (0, 0)
    assert all(abs(float(a) - b) < .001 for a, b in zip(page.trimbox, (left, bottom, left + 75, bottom + 37.5))), (
        label, page.trimbox)
    tex = target.with_suffix('.pdf_tex').read_text(encoding='utf-8')
    assert tex.rstrip().endswith('\\end{picture}%\n\\endgroup%'), (label, tex[-100:])
    unit = float(re.search(r'\\setlength\{\\unitlength\}\{([\d.]+)bp\}', tex)[1])
    picture = re.search(r'\\begin\{picture\}\(([\d.]+),([\d.]+)\)', tex)
    assert abs(unit - width) < .001, (label, 'unitlength', unit, width)
    assert float(picture[1]) == 1 and abs(float(picture[2]) * unit - height) < .001, (label, 'height', picture[2])
    lines = [line.strip() for line in tex.splitlines() if line.strip().startswith(r'\put(')]
    assert len(lines) == 2 and 'Omitted' not in tex, (label, lines)
    graphic, text = lines[::-1] if label == 'bare' else lines
    assert graphic.startswith(r'\put(0,0){\includegraphics[') and target.name in graphic, (label, graphic)
    assert re.findall(r'page=(\d+)', graphic) == ['1'], (label, graphic)
    assert 'Probe' in text and r'\transparent{' in text, (label, text)
    pos = re.match(r'\\put\(([-\d.]+),([-\d.]+)\)', text)
    x, y = float(pos[1]) * unit, float(pos[2]) * unit
    assert abs(x - (left + 30)) < .001 and abs(y - (bottom + 22.5)) < .001, (label, x, y)
    assert log.count(ORDER_WARNING) == (label == 'stack'), (label, log[-700:])
    if draw:
        image = draw(target)
        center = round(x * image.width / width), round((height - y) * image.height / height)
        rgb = image.getpixel(center)
        assert all(abs(a - b) < 5 for a, b in zip(rgb, (214, 54, 33))), (label, center, rgb)
    print('PASS', label, 'one graphics reference, matching sheet and text anchor', flush=True)


def main():
    parser = argparse.ArgumentParser()
    for name in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--pdftocairo', type=Path, help='also verify the rendered alignment mark')
    parser.add_argument('--only', choices=CASES)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1',
               INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    env.pop('PROOF_TEST_PDF_FAILURE', None)
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = root / key.lower()
        path.mkdir()
        env[key] = str(path)

    def run(*command):
        result = subprocess.run(command, cwd=root, env=env, capture_output=True, stdin=subprocess.DEVNULL, timeout=60)
        log = result.stdout + result.stderr
        assert not result.returncode, (result.returncode, log[-700:])
        return log

    def draw(target):
        run(args.pdftocairo.resolve(), '-png', '-singlefile', '-r', '192', target, target.with_suffix(''))
        with Image.open(target.with_suffix('.png')) as image:
            return image.convert('RGB')

    for label, body in CASES.items():
        if args.only and label != args.only:
            continue
        source = root / (label + '.svg')
        source.write_text(SVG.format(body), encoding='utf-8')
        original = source.read_bytes(), source.stat().st_mtime_ns
        target = root / (label + '.pdf')
        selection = ['--export-page=2'] if label == 'page' else []
        log = run(args.inkscape.resolve(), source, '--export-latex', *selection, f'--export-filename={target}')
        (root / (label + '.log')).write_bytes(log)
        assert (source.read_bytes(), source.stat().st_mtime_ns) == original
        check(label, target, log, draw if args.pdftocairo else None)


if __name__ == '__main__':
    main()

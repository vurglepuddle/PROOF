# SPDX-License-Identifier: GPL-2.0-or-later
"""A saved PDF graphics state must restore its own clip and leave siblings alone."""
import argparse
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree as ET

from PIL import Image
from pypdf import PdfWriter
from pypdf.generic import (ArrayObject, DecodedStreamObject, DictionaryObject as Dict,
                           NameObject as N, NumberObject)


def original(path):
    # Direct PDF operators, independent of the application's output writer.
    writer = PdfWriter()
    page = writer.add_blank_page(120, 288)
    box = ArrayObject(NumberObject(i) for i in (0, 0, 120, 32))

    def stream(content, form=False):
        obj = DecodedStreamObject()
        obj.set_data(content.encode('ascii'))
        if form:
            obj.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Form'), N('/BBox'): box,
                        N('/Resources'): Dict()})
        return obj

    black = '0 0 0 rg 0 0 120 32 re f'
    lower = '1 0 0 rg 0 0 120 12 re f'
    outer = '20 0 80 32 re W n'
    inner = '40 0 40 32 re W n'
    ring = '0 0 120 32 re 48 4 24 24 re W* n'
    form = stream(f'q {inner} {black} Q', True)
    # An opaque part and an empty part. A nontrivial mask catches groups
    # attached to the wrong sibling while unwinding clips in either order.
    mask = stream('1 g 0 0 64 32 re f', True)
    mask[N('/Group')] = Dict({N('/S'): N('/Transparency'), N('/CS'): N('/DeviceGray')})
    gs = Dict({N('/Type'): N('/ExtGState'),
               N('/SMask'): Dict({N('/S'): N('/Luminosity'), N('/G'): writer._add_object(mask)})})
    page[N('/Resources')] = Dict({N('/XObject'): Dict({N('/F'): writer._add_object(form)}),
                                 N('/ExtGState'): Dict({N('/M'): gs})})
    rows = [
        f'{outer} q {inner} {black} Q {lower}',
        f'{outer} {inner} {black}',
        f'{outer} q 0 0 120 32 re W n {black} Q',
        f'{outer} /F Do {lower}',
        f'{ring} q {outer} {black} Q {lower}',
        f'{outer} /M gs {black}',
        f'/M gs {outer} {black}',
        f'q {outer} q {inner} {black} Q Q {lower}',
    ]
    content = '\n'.join(f'q 1 0 0 1 0 {i * 32} cm {row} Q' for i, row in enumerate(rows))
    # The page itself is a valid scope, with no explicit q...Q wrapper.
    content += f'\n1 0 0 1 0 256 cm {outer} {inner} q {black} Q {lower}'
    page[N('/Contents')] = writer._add_object(stream(content))
    writer.write(path)


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output', 'gs'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    def run(name, *args):
        p = subprocess.run(args, cwd=out, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        log = p.stdout + p.stderr
        (out / f'{name}.log').write_bytes(log)
        assert p.returncode == 0 and b'Error [' not in log, (name, log[-600:])

    def samples(name):
        run(name, args.gs.resolve(), '-dSAFER', '-dNOPAUSE', '-dBATCH', '-q', '-sDEVICE=png16m', '-r144',
            '-sOutputFile=' + name + '.png', name + '.pdf')
        with Image.open(out / (name + '.png')) as doc:
            assert doc.size == (240, 576)
            return {(i, x, y): doc.getpixel((x * 2, doc.height - (y + 32 * i) * 2))
                    for i in range(9) for x in range(2, 120, 4) for y in (2, 8, 16, 22, 30)}

    original(out / 'source.pdf')
    exe = args.inkscape.resolve()
    run('open', exe, 'source.pdf', '--export-filename=opened.svg')
    assert not list(ET.parse(out / 'opened.svg').iter('{http://www.w3.org/2000/svg}image'))
    run('export', exe, 'opened.svg', '--export-filename=again.pdf')
    wanted, actual = samples('source'), samples('again')
    assert len(set(wanted.values())) >= 3
    wrong = {}
    for key, rgb in wanted.items():
        if max(abs(a - b) for a, b in zip(rgb, actual[key])) > 1:
            wrong.setdefault(key[0], (key, rgb, actual[key]))
    assert not wrong, wrong
    print('PASS nested PDF clips, Forms, masks and siblings', len(wanted), 'samples')


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Keep full RGB TIFF precision and ICC bytes in printed pages and modern AI previews."""
import argparse
import base64
import ctypes.util
import os
from pathlib import Path
import runpy
import struct
import subprocess

from pypdf import PdfReader

NATIVE = '--export-extension=org.inkscape.output.ai.native'
LEVELS = (0, 1, 128, 129, 0x1234, 0x8080, 0x8081, 0xabcd, 65534, 65535)
RGB = [tuple(LEVELS[(i * 3 + i // 8 + j) % len(LEVELS)] for j in range(3)) for i in range(64)]
ALPHA = [LEVELS[(i * 7) % len(LEVELS)] for i in range(64)]


def data_uri(data):
    return 'data:image/tiff;base64,' + base64.b64encode(data).decode('ascii')


def source(path, rows):
    images = ''.join(f'<image id="{oid}" x="{(i % 4) * 32}" y="{i // 4 * 32}" '
                     f'width="32" height="32" href="{href}"/>' for i, (oid, href) in enumerate(rows))
    path.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="128" '
                    f'height="{32 * ((len(rows) + 3) // 4)}">{images}</svg>', encoding='utf-8')


def check_page(path, expected, pdf_images):
    reader = PdfReader(path)
    page = reader.pages[0]
    printed = list(pdf_images(reader, page['/Contents'], page['/Resources']))
    assert len(printed) == len(expected), (path, len(printed), len(expected))
    for (name, depth, profile, alpha), image in zip(expected, printed):
        space = image['/ColorSpace']
        if profile:
            assert space[0] == '/ICCBased' and space[1].get_object()['/N'] == 3, name
            assert space[1].get_object().get_data() == profile, name
        else:
            assert space == '/DeviceRGB', name
        assert image['/Width'] == image['/Height'] == 8 and image['/BitsPerComponent'] == depth, name
        words = b''.join(struct.pack('>3H', *pixel) for pixel in RGB)
        assert image.get_data() == (words if depth == 16 else words[::2]), name
        if alpha:
            mask = image['/SMask']
            assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == 16, name
            assert mask.get_data() == struct.pack('>64H', *ALPHA), name
        else:
            assert '/SMask' not in image, name


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    dll = args.dll_dir.resolve()
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(dll) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir()
        env[key] = str(path)

    def export(src, dst, *options, refusal=None):
        cmd = [args.inkscape.resolve(), out / src, *options, '--export-filename=' + str(out / dst)]
        run = subprocess.run(cmd, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst + '.log')).write_bytes(run.stdout + run.stderr)
        log = (run.stdout + run.stderr).decode(errors='replace')
        if refusal:
            assert run.returncode and not (out / dst).exists() and refusal in log, log[-800:]
        else:
            run.check_returncode()
        return log

    def helper(script, name):
        return runpy.run_path(str(Path(__file__).with_name(script)))[name]

    tiff = helper('tiff-export-smoke.py', 'tiff')
    pdf_images = helper('pdf-calibrated-grey-smoke.py', 'pdf_images')
    library = dll / 'liblcms2-2.dll' if os.name == 'nt' else ctypes.util.find_library('lcms2')
    rgb, grey = helper('pdf-picture-profiles-smoke.py', 'profiles')(library)
    rows, expected = [], []
    for depth, alpha in ((16, False), (16, True), (8, False)):
        pixels = [p + (a,) for p, a in zip(RGB, ALPHA)] if alpha else RGB
        if depth == 8:
            pixels = [tuple(v >> 8 for v in p) for p in pixels]
        for profile in (b'', rgb):
            ident = ('rgba' if alpha else 'rgb') + str(depth) + ('-icc' if profile else '')
            data = tiff(pixels, 4 if alpha else 3, bits=depth, photometric=2, extras=(2,) if alpha else (), icc=profile)
            path = out / (ident + '.tif')
            path.write_bytes(data)
            for route, href in (('link', path.as_uri()), ('embed', data_uri(data))):
                name = ident + '-' + route
                rows.append((name, href))
                expected.append((name, depth, profile, alpha))
    source(out / 'placed.svg', rows)
    for dst, options in (('print.pdf', []), ('native.ai', [NATIVE])):
        log = export('placed.svg', dst, *options)
        assert 'Error [' not in log, log[-1200:]
        check_page(out / dst, expected, pdf_images)
        print('PASS', dst, '12 linked and embedded RGB16, RGBA16, RGB8 placements with exact colours, alpha and ICC')

    # Preserve refusals for an unhandled orientation, extra channel or wrong
    # profile. Keep one known-good placement on the partial PDF page.
    oriented = bytearray(tiff(RGB, 3, bits=16, photometric=2))
    offset, = struct.unpack_from('<I', oriented, 4)
    count, = struct.unpack_from('<H', oriented, offset)
    by_tag = {struct.unpack_from('<H', oriented, pos)[0]: pos
              for pos in range(offset + 2, offset + 2 + count * 12, 12)}
    # Replace PlanarConfiguration (default 1) with a horizontal mirror.
    oriented[by_tag[277] + 12:by_tag[284] + 12] = oriented[by_tag[277]:by_tag[284]]
    struct.pack_into('<HHII', oriented, by_tag[277], 274, 3, 1, 2)
    extra = tiff([p + (1,) for p in RGB], 4, bits=16, photometric=2, extras=(0,))
    wrong = tiff(RGB, 3, bits=16, photometric=2, icc=grey)
    source(out / 'limits.svg', [('mirror', data_uri(oriented)), ('extra', data_uri(extra)),
                                ('wrong', data_uri(wrong)), rows[-1]])
    log = export('limits.svg', 'limits.pdf')
    for oid in ('mirror', 'extra', 'wrong'):
        assert f'Error [{oid}]' in log, log[-1000:]
    check_page(out / 'limits.pdf', expected[-1:], pdf_images)
    # The editable writer can now reject the extra channel before the
    # PDF stage. Exercise both paths independently.
    export('limits.svg', 'limits.ai', NATIVE, refusal='extra channels')
    source(out / 'page-limits.svg', [('mirror', data_uri(oriented)), ('wrong', data_uri(wrong)), rows[-1]])
    export('page-limits.svg', 'page-limits.ai', NATIVE, refusal='PDF page is incomplete')
    print('PASS mirror, extra channel and mismatched ICC keep error reporting and native refusal')


if __name__ == '__main__':
    main()

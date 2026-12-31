# SPDX-License-Identifier: GPL-2.0-or-later
"""Keep full RGB TIFF precision and ICC bytes in printed pages and modern AI previews."""
import argparse
import base64
from functools import partial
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


def big_tiff(endian):
    """A tiny BigTIFF with valid 64-bit strip offsets and three separate planes."""
    tags = [(256, [8]), (257, [8]), (258, [8] * 3), (259, [1]), (262, [2]),
            (273, []), (277, [3]), (278, [8]), (279, []), (284, [2])]
    first = 16 + 8 + len(tags) * 20 + 8
    pos = first + 48
    def pack(fmt, *values):
        return struct.pack(endian + fmt, *values)

    header = (b'II' if endian == '<' else b'MM') + pack('HHHQQ', 43, 8, 0, 16, len(tags))
    for tag, values in tags:
        if values:
            header += pack('HHQ', tag, 3, len(values)) + pack('H' * len(values), *values).ljust(8, b'\0')
        else:
            header += pack('HHQQ', tag, 16, 3, first if tag == 273 else first + 24)
    header += pack('7Q', 0, pos, pos + 64, pos + 128, 64, 64, 64)
    return header + b'\x11' * 64 + b'\x82' * 64 + b'\xfe' * 64


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--separate', action='store_true', help='store TIFF samples in individual planes')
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

    tiff = partial(helper('tiff-export-smoke.py', 'tiff'), separate=args.separate)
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

    if args.separate:
        # The linked records keep links. The embedded XI records have
        # eight-bit colour followed by a separate straight alpha plane.
        records = helper('ai-picture-loss-smoke.py', 'records')(out / 'native.ai', dll, False)
        reduced = bytes((v + 128) // 257 for pixel in RGB for v in pixel)
        mask = bytes((v + 128) // 257 for v in ALPHA)
        rgb8 = bytes(v >> 8 for pixel in RGB for v in pixel)
        assert records == [reduced, reduced, reduced + mask, reduced + mask, rgb8, rgb8]
        print('PASS six embedded editable XI records, including rounded RGB and alpha')

    # Preserve refusals for an unhandled orientation, extra channel or wrong
    # profile. Keep one known-good placement on the partial PDF page.
    oriented = tiff(RGB, 3, bits=16, photometric=2, separate=False, orientation=2)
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

    if args.separate:
        rgb8 = [tuple(v >> 8 for v in p) for p in RGB]
        invalid = [('rotated-planes', data_uri(tiff(rgb8, 3, photometric=2, orientation=2))),
                   ('short-planes', data_uri(tiff(rgb8, 3, photometric=2)[:-64]))]
        for label, endian in (('le', '<'), ('be', '>')):
            data = big_tiff(endian)
            path = out / ('big-' + label + '.tif')
            path.write_bytes(data)
            invalid.extend([('big-' + label, data_uri(data)), ('linked-' + label, path.as_uri())])
        source(out / 'unsupported.svg', invalid + [rows[-1]])
        log = export('unsupported.svg', 'unsupported.pdf')
        for oid, _ in invalid:
            assert f'Error [{oid}]' in log, (oid, log[-1200:])
        assert 'Linked picture is missing' not in log, log[-1200:]
        check_page(out / 'unsupported.pdf', expected[-1:], pdf_images)
        print('PASS incomplete or rotated planes and both BigTIFF byte orders stay off the partial page')


if __name__ == '__main__':
    main()

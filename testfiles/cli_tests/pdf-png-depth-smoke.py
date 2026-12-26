# SPDX-License-Identifier: GPL-2.0-or-later
"""Check linked and embedded PNG samples and profiles in print and Illustrator PDF pages."""
import argparse
import base64
import ctypes.util
import os
from pathlib import Path
import runpy
import struct
import subprocess
import zlib

from pypdf import PdfReader

W, H = 16, 3
LEVELS = (0, 1, 128, 129, 255, 256, 257, 0x1234, 0x7fff, 0x8000, 0x8080, 0x8081, 0xabcd, 0xfeff, 65534, 65535)


def chunk(tag, data):
    return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))


def png(code, depth, profile, keyed=False):
    # Build scanlines ourselves so a library cannot reduce the sample depth.
    header = struct.pack('>IIBBBBB', W, H, depth, code, 0, 0, 0)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header)
    if profile:
        data += chunk(b'iCCP', b'Synthetic\0\0' + zlib.compress(profile))
    n = 1 if code in (0, 4) else 3
    raw, colour, alpha = bytearray(), bytearray(), bytearray()
    if keyed:
        values = (1,) if depth < 8 else (128, 32, 64)[:n] if depth == 8 else (0,) * n
        key = struct.pack(f'>{n}H', *values)
        data += chunk(b'tRNS', key)
        if depth == 8:
            key = bytes(values)
    if code == 3:
        # Both tagged palettes must still use the palette reader.
        entries = (b'\x32\xb0\x18', b'\xfe\x05\x68')
        data += chunk(b'PLTE', b''.join(entries))
        if depth == 1:
            data += chunk(b'tRNS', b'\x80\xff')
    for y in range(H):
        raw.append(0)
        if depth < 8:
            top = 1 if code == 3 else (1 << depth) - 1
            values = [(x + y) & top for x in range(W)]
            step = 8 // depth
            for i in range(0, W, step):
                raw.append(sum(values[i + j] << (8 - depth * (j + 1)) for j in range(step)))
            if code == 3:
                colour.extend(b''.join(entries[v] for v in values))
                if depth == 1:
                    alpha.extend((128, 255)[v] for v in values)
            else:
                colour.extend(v * 255 // top for v in values)
                if keyed:
                    alpha.extend(0 if v == 1 else 255 for v in values)
            continue
        for x in range(W):
            def sample(offset):
                v = LEVELS[(x + y + offset) % len(LEVELS)]
                return struct.pack('>H', v)[:depth // 8]

            # Transparent black and its immediate neighbour differ by one
            # low bit in the first channel. A high-byte key would hide both.
            pixel = sample(0) + (key[depth // 8:] if keyed else b''.join(sample(k * 3) for k in range(1, n)))
            raw.extend(pixel)
            colour.extend(pixel)
            if code in (4, 6):
                raw.extend(sample(8))
                alpha.extend(sample(8))
            if keyed:
                alpha.extend((b'\0' if pixel == key else b'\xff') * (depth // 8))
    data += chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
    return data, (n, max(8, depth), profile, bytes(colour), bytes(alpha))


def check_page(path, expected):
    images = runpy.run_path(str(Path(__file__).with_name('pdf-calibrated-grey-smoke.py')))['pdf_images']
    pdf = PdfReader(path)
    page = pdf.pages[0]
    found = list(images(pdf, page['/Contents'], page['/Resources']))
    assert len(found) == len(expected), (path, len(found), len(expected))
    for obj, (name, (n, bits, profile, colour, alpha)) in zip(found, expected):
        space = obj['/ColorSpace']
        if profile:
            assert space[0] == '/ICCBased' and space[1].get_object()['/N'] == n, name
            assert space[1].get_object().get_data() == profile, name
        else:
            assert space == ('/DeviceGray' if n == 1 else '/DeviceRGB'), name
        assert (obj['/Width'], obj['/Height'], obj['/BitsPerComponent']) == (W, H, bits), name
        assert obj.get_data() == colour, name
        if alpha:
            mask = obj['/SMask']
            assert mask['/ColorSpace'] == '/DeviceGray' and mask['/BitsPerComponent'] == bits, name
            assert mask.get_data() == alpha, name
        else:
            assert '/SMask' not in obj, name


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
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)
    helpers = runpy.run_path(str(Path(__file__).with_name('pdf-picture-profiles-smoke.py')))
    library = dll / 'liblcms2-2.dll' if os.name == 'nt' else ctypes.util.find_library('lcms2')
    rgb, gray = helpers['profiles'](library)
    rows, expected = [], []

    def add(code, depth, tagged=True, keyed=False):
        profile = (gray if code in (0, 4) else rgb) if tagged else b''
        data, wanted = png(code, depth, profile, keyed)
        name = f'png-{code}-{depth}' + ('-icc' if tagged else '') + ('-key' if keyed else '')
        path = out / (name + '.png')
        path.write_bytes(data)
        uri = 'data:image/png;base64,' + base64.b64encode(data).decode('ascii')
        for kind, href in (('link', path.as_uri()), ('embed', uri)):
            oid = name + '-' + kind
            rows.append(f'<image id="{oid}" y="{H * len(rows)}" width="{W}" height="{H}" href="{href}"/>')
            expected.append((oid, wanted))

    for code in (0, 4, 2, 6):
        add(code, 16)
        add(code, 16, tagged=False)
        add(code, 8)
    for code in (0, 2):
        add(code, 16, keyed=True)
        add(code, 8, keyed=True)
    for depth in (1, 2, 4):
        add(0, depth)
        add(0, depth, keyed=True)
        add(0, depth, tagged=False)
    add(3, 1)
    add(3, 2)
    source = out / 'placed.svg'
    source.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H * len(rows)}">'
                      + ''.join(rows) + '</svg>', encoding='utf-8')
    for name, extension in (('print.pdf', 'pdf.capypdf'), ('native.ai', 'ai.native')):
        dest = out / name
        command = [args.inkscape.resolve(), source, '--export-extension=org.inkscape.output.' + extension,
                   '--export-filename=' + str(dest)]
        p = subprocess.run(command, cwd=out, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        (out / (name + '.log')).write_bytes(p.stdout + p.stderr)
        p.check_returncode()
        assert b'Error [' not in p.stdout + p.stderr, p.stderr[-800:]
        check_page(dest, expected)
        print('PASS', name, len(rows), 'PNG placements with exact samples, coverage and profiles', flush=True)


if __name__ == '__main__':
    main()

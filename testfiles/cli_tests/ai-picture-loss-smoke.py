# SPDX-License-Identifier: GPL-2.0-or-later
"""Check Illustrator copy diagnostics against actual editable TIFF and PSD samples."""
import argparse
import base64
import ctypes.util
import os
from pathlib import Path
import re
import runpy
import subprocess

from PIL import Image
from pypdf import PdfReader


def records(path, dll, legacy):
    if legacy:
        data = path.read_bytes().replace(b'\r\n', b'\n')
        return [bytes.fromhex(block.replace(b'%', b'').decode('ascii'))
                for block in re.findall(rb'\nXI\n((?:%[0-9A-F]+\n)+)%%EndData', data)]
    private = PdfReader(path).pages[0]['/PieceInfo']['/Illustrator']['/Private']
    packed = b''.join(private[f'/AIPrivateData{i}'].get_data() for i in range(1, private['/NumBlock'] + 1))
    header = b'%AI24_ZStandard_Data'
    assert packed.startswith(header)
    zstd = dll / ('zstd.exe' if os.name == 'nt' else 'zstd')
    data = subprocess.run([zstd, '-dc'], input=packed[len(header):], timeout=30, capture_output=True, check=True).stdout
    result = []
    # XI counts colour bytes and the operator in BeginData. The separate
    # straight alpha plane, if present, follows these bytes.
    for m in re.finditer(rb'\] 0 0 8 8 8 8 8 ([134]) ([01]) [^\n]+\n%%BeginData: (\d+)\nXI\n', data):
        channels, alpha, count = map(int, m.groups())
        assert count == 3 + 64 * channels
        end = m.end() + 64 * (channels + alpha)
        assert data.startswith(b'\n%%EndData', end)
        result.append(data[m.end():end])
    return result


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

    helpers = runpy.run_path(str(Path(__file__).with_name('tiff-export-smoke.py')))
    profiles = runpy.run_path(str(Path(__file__).with_name('pdf-picture-profiles-smoke.py')))
    rgb16 = runpy.run_path(str(Path(__file__).with_name('pdf-rgb16-tiff-smoke.py')))
    lib = dll / 'liblcms2-2.dll' if os.name == 'nt' else ctypes.util.find_library('lcms2')
    rgb, grey = profiles['profiles'](lib)
    rows, expected = [], {}

    def add(name, data, pixel, high=True, psd=False):
        mime = 'image/vnd.adobe.photoshop' if psd else 'image/tiff'
        rows.append((name, 'data:' + mime + ';base64,' + base64.b64encode(data).decode('ascii')))
        expected[name] = bytes((v + 128) // 257 if high else v for v in pixel) * 64

    def tiff(name, pixel, depth=16, icc=b''):
        model = {1: 1, 3: 2, 4: 5}[len(pixel)]
        data = helpers['tiff']([pixel] * 64, len(pixel), bits=depth, photometric=model, icc=icc)
        add(name, data, pixel, high=depth == 16)
        return data

    tiff('gray', (0x9081,))
    tiff('grayProfile', (0x8000,), icc=grey)
    tiff('process', (0x1234, 0x89ab, 0x4321, 0x8888))
    process = (0, 0, 0, 0x8081)
    psd = helpers['psd']([[65535 - v] * 64 for v in process] + [[65535] * 64], 4, bits=16, rle=False, tagged=True)
    add('blackPSD', psd, process, psd=True)
    tiff('rgb', (0xffff, 0xff80, 129))
    linked = out / 'linked.tif'
    linked.write_bytes(tiff('rgbProfile', (0x1234, 0x5678, 0xabcd), icc=rgb))
    pixel = (44, 128, 199)
    add('rgbPSD', profiles['psd'](Image.new('RGB', (8, 8), pixel), rgb), pixel, high=False, psd=True)
    tiff('untagged', pixel, depth=8)

    warnings = {
        'reduced from 16-bit to 8-bit grey': {'gray', 'grayProfile'},
        'reduced from 16 to 8 bits per CMYK channel': {'process', 'blackPSD'},
        'reduced from 16 to 8 bits per RGB channel': {'rgb', 'rgbProfile'},
        'omit their embedded grey ICC profiles': {'grayProfile'},
        'omit their embedded RGB ICC profiles': {'rgbProfile', 'rgbPSD'},
    }
    for route in ('legacy7', 'native'):
        legacy = route == 'legacy7'
        src, dst = out / (route + '.svg'), out / (route + '.ai')
        placements = rows.copy()
        target = list(expected.values())
        reasons = warnings.copy()
        if not legacy:
            rgba = helpers['tiff']([(0x1234, 0x5678, 0xabcd, a) for a in rgb16['ALPHA']], 4, bits=16,
                                   photometric=2, extras=(2,), icc=rgb)
            placements.extend([('linked', linked.as_uri()), ('rgba', rgb16['data_uri'](rgba))])
            target.append(expected['rgbProfile'] + bytes((v + 128) // 257 for v in rgb16['ALPHA']))
            reasons = {reason: ids | {'rgba'} if 'rgbProfile' in ids else ids for reason, ids in warnings.items()}
        rgb16['source'](src, placements)
        # The editable clone expands to a second image, but the finding
        # belongs to its source only once. A linked file keeps its profile.
        source = src.read_text(encoding='utf-8')
        src.write_text(source.replace('</svg>', '<use id="repeat" href="#rgbProfile" x="8"/></svg>'), encoding='utf-8')
        cmd = [args.inkscape.resolve(), src, '--export-extension=org.inkscape.output.ai.' + route,
               '--export-filename=' + str(dst)]
        run = subprocess.run(cmd, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (route + '.log')).write_bytes(run.stdout + run.stderr)
        run.check_returncode()
        log = (run.stdout + run.stderr).decode(errors='replace')
        target.append(expected['rgbProfile'])
        assert records(dst, dll, legacy) == target, route
        for reason, ids in reasons.items():
            matches = re.findall(r'Warning \[([^\]]*)\]: [^\r\n]*' + re.escape(reason), log)
            assert len(matches) == 1 and sorted(matches[0].split(', ')) == sorted(ids), (reason, log[-2000:])
        assert log.count('Warning [') == len(reasons), log[-2000:]
        print('PASS', route, len(target), 'exact embedded records and five grouped findings')


if __name__ == '__main__':
    main()

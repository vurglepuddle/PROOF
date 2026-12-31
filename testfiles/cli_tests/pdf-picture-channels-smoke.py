# SPDX-License-Identifier: GPL-2.0-or-later
"""Check extra TIFF and Photoshop channels in PDF and editable Illustrator exports."""
import argparse
import base64
from functools import partial
import hashlib
import io
import json
import os
from pathlib import Path
import runpy
import subprocess

from PIL import Image
from pypdf import PdfReader


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--separate', action='store_true', help='store TIFF samples in individual planes')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir()
        env[key] = str(path)

    def fixture(name):
        return runpy.run_path(str(Path(__file__).with_name(name + '-smoke.py')))

    helpers = fixture('tiff-export')
    tiff = partial(helpers['tiff'], separate=args.separate)
    psd = helpers['psd']
    pdf_images = fixture('pdf-calibrated-grey')['pdf_images']
    words = helpers['cmyk_pixels'](False)
    marked = tiff(words, 5, extras=[2])
    merged = psd(helpers['psd_cmyk'](), 4)
    layers = helpers['psd_cmyk']() + [[(i * 61) & 255 for i in range(64)]]
    files = {
        'tiff-extra': ('tif', tiff([p[:4] + (77, p[4]) for p in words], 6, extras=[0, 2])),
        'psd-extra': ('psd', psd(layers, 4)),
        'rgb-extra': ('tif', tiff([(254, 31, 3, 0)] * 64, 4, photometric=2, extras=[0])),
        'five-inks': ('tif', tiff([(21, 15, 220, 74, 0)] * 64, 5,
                                   ink_names=('Cyan', 'Magenta', 'Yellow', 'Black', 'Varnish'))),
    }

    def uri(data, mime='image/tiff'):
        return 'data:' + mime + ';base64,' + base64.b64encode(data).decode('ascii')

    def picture(oid, href, attrs=''):
        return oid, f'href="{href}" {attrs}'

    def drawing(name, pictures):
        path = out / (name + '.svg')
        art = ''.join(f'<image id="{oid}" x="{i * 32}" width="32" height="32" {attr}/>'
                      for i, (oid, attr) in enumerate(pictures))
        path.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                        f'width="{len(pictures) * 32}" height="32">{art}</svg>', encoding='utf-8')
        return path

    def export(src, native=False, refuse=False):
        dst = src.with_suffix('.ai' if native else '.pdf')
        original = b'Keep the last approved file'
        if refuse:
            dst.write_bytes(original)
        cmd = [args.inkscape.resolve(), src, '--export-filename=' + str(dst)]
        if native:
            cmd.append('--export-extension=org.inkscape.output.ai.native')
        run = subprocess.run(cmd, cwd=out, env=env, capture_output=True, timeout=90, stdin=subprocess.DEVNULL)
        (out / (dst.name + '.log')).write_bytes(run.stdout + run.stderr)
        log = (run.stdout + run.stderr).decode(errors='replace')
        if refuse:
            assert run.returncode and dst.read_bytes() == original, (dst, log[-1000:])
        else:
            run.check_returncode()
        return dst, log

    def pictures(path):
        reader = PdfReader(path)
        page = reader.pages[0]
        return list(pdf_images(reader, page['/Contents'], page['/Resources']))

    controls = [picture('tiff-alpha', uri(marked)),
                picture('psd-alpha', uri(merged, 'image/vnd.adobe.photoshop'))]
    good = drawing('controls', controls)
    for native in (False, True):
        dst, log = export(good, native)
        assert 'Error [' not in log, log[-1000:]
        ims = pictures(dst)
        assert len(ims) == len(controls), dst
        assert ims[0]['/BitsPerComponent'] == 8
        assert ims[0].get_data() == bytes(v for p in words for v in p[:4]), dst
        for im in ims:
            assert im['/ColorSpace'] == '/DeviceCMYK'
            assert im['/SMask'].get_data() == bytes(p[4] for p in words)
    if args.separate:
        records = fixture('ai-picture-loss')['records'](out / 'controls.ai', args.dll_dir.resolve(), False)
        assert len(records) == 2
        assert records[0] == bytes(v for p in words for v in p[:4]) + bytes(p[4] for p in words)
    print('PASS marked transparency in CMYK TIFF and PSD survives PDF and AI')

    cases = []
    for name, (suffix, data) in files.items():
        path = out / (name + '.' + suffix)
        path.write_bytes(data)
        cases.append(picture(name + '-link', path.as_uri()))
        cases.append(picture(name + '-embed', uri(data, 'image/tiff' if suffix == 'tif' else 'image/vnd.adobe.photoshop')))
    # A cached image still needs a finding for each placement.
    cases.insert(1, picture('tiff-extra-repeat', (out / 'tiff-extra.tif').as_uri()))
    look = io.BytesIO()
    Image.new('RGB', (8, 8), 'teal').save(look, 'PNG')
    match = hashlib.sha256(look.getvalue()).hexdigest()[:16]
    cases.append(picture('retained', uri(look.getvalue(), 'image/png'),
                         f'proof:samples="{uri(files["tiff-extra"][1])}" proof:samples-for="{match}"'))
    src = drawing('channels', cases + controls)
    dst, log = export(src)
    errors = [line for line in log.splitlines() if 'Error [' in line]
    missing = [oid for oid, _ in cases if not any(f'Error [{oid}]' in line for line in errors)]
    assert not missing, (missing, errors, len(pictures(dst)))
    assert not any('alpha]' in line for line in errors), errors
    assert 'Linked picture is missing' not in log, log[-900:]
    def reason(name):
        if name.startswith('five-inks'):
            return 'ink set other than CMYK'
        if name == 'retained':
            return 'Retained samples are unreadable'
        return 'spot inks or saved selections'

    for name, _ in cases:
        assert any(f'Error [{name}]' in line and reason(name) in line for line in errors), errors
    # Two true five-ink pictures must never become CMYK plus transparency.
    # The supported subset still prints on the partial page, including the
    # known-good pair at the end. The rejected retained TIFF uses its preview.
    ims = pictures(dst)
    assert len(ims) == 10, len(ims)
    for im in ims[:5] + ims[-2:]:
        assert im['/ColorSpace'] == '/DeviceCMYK'
        assert im['/SMask'].get_data() == bytes(p[4] for p in words)
    for im in ims[5:7]:
        assert im['/ColorSpace'] == '/DeviceRGB' and '/SMask' not in im
        assert im.get_data() == bytes((254, 31, 3)) * 64
    assert ims[7]['/ColorSpace'] == '/DeviceRGB'
    print('PASS ordinary colors stay visible, extra channels and five-ink data are reported')

    read = subprocess.run([args.inkscape.resolve(), '--preflight=print', src], cwd=out, env=env,
                          capture_output=True, check=True, timeout=90, stdin=subprocess.DEVNULL)
    (out / 'preflight.json').write_bytes(read.stdout)
    report = json.loads(read.stdout)
    wanted = [(name, 'unsupported-picture-inks' if name.startswith('five-inks') else
               'unreadable-samples' if name == 'retained' else 'extra-picture-channels') for name, _ in cases]
    found = [(item['object'], item['rule']) for item in report['findings'] if item['severity'] == 'problem']
    assert sorted(found) == sorted(wanted), found
    print('PASS Preflight identifies the affected placements without flagging marked transparency')

    for case in cases:
        example = drawing(case[0] + '-alone', [case] + controls[:1])
        _, log = export(example, native=True, refuse=True)
        assert reason(case[0]) in log, log[-900:]
    print('PASS a rejected Illustrator save preserves an existing file')


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""The exit status of a CLI PNG export says whether every requested file was written, without GTK."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image


SVG = b'''<svg xmlns="http://www.w3.org/2000/svg" width="96" height="48" viewBox="0 0 96 48"
  xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
  xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
  <sodipodi:namedview><inkscape:page x="0" y="0" width="96" height="48"/>
  <inkscape:page x="110" y="0" width="80" height="60"/>
  <inkscape:page x="210" y="0" width="40" height="60"/></sodipodi:namedview>
  <rect id="front" width="96" height="48" fill="red" inkscape:export-filename="hints-front.png"
        inkscape:export-xdpi="192"/>
  <rect id="back" x="110" width="80" height="60" fill="lime" inkscape:export-filename="hints-back.png"/>
  <rect x="210" width="40" height="60" fill="blue"/></svg>'''
# Size at 96 DPI and the colour in the middle.
FRONT, BACK, DETAIL = ((96, 48), (255, 0, 0)), ((80, 60), (0, 255, 0)), ((40, 60), (0, 0, 255))
PAGES = ['--export-page=all', '--export-png-use-dithering=false']
# label and file stem, options, files to expect, and what the log names if the export has to fail
CASES = (
    ('pages', PAGES, {'pages_p1.png': FRONT, 'pages_p2.png': BACK, 'pages_p3.png': DETAIL}, None),
    ('stdin', ['--pipe'], {'stdin.png': FRONT}, None),
    ('separator', ['--export-id=front;'], {'separator.png': FRONT}, None),
    ('hints', ['--export-use-hints', '--export-id=front;back'],
     {'hints-front.png': ((192, 96), FRONT[1]), 'hints-back.png': BACK}, None),
    # A folder has the name of the second page. The pages around it are still written.
    ('blocked', PAGES, {'blocked_p1.png': FRONT, 'blocked_p3.png': DETAIL}, 'blocked_p2.png'),
    ('object', ['--export-id=front;missing'], {'object.png': FRONT}, 'missing'),
    ('width', ['--export-width=-5'], {}, 'width -5'),
    ('absent', ['--export-page=9'], {}, '--export-page=9'),
)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        ap.add_argument('--' + name, type=Path, required=True)
    args = ap.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C')
    env['PATH'] = str(args.dll_dir.resolve()) + os.pathsep + env['PATH']
    env['INKSCAPE_DATADIR'] = str(args.data_dir.resolve())
    for name in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / name.lower()
        folder.mkdir()
        env[name] = str(folder)
    profile = Path(env['INKSCAPE_PROFILE_DIR']) / 'preferences.xml'
    profile.write_text('<inkscape><group id="options"><group id="dithering" value="1"/></group></inkscape>',
                       encoding='utf-8')
    source = out / 'source.svg'
    source.write_bytes(SVG)
    keep = out / 'blocked_p2.png' / 'keep.txt'
    keep.parent.mkdir()
    keep.write_bytes(b'unrelated file')

    checks = []
    def check(name, passed):
        checks.append(dict(name=name, passed=bool(passed)))
        print(('PASS ' if passed else 'FAIL ') + name, flush=True)

    for label, options, files, problem in CASES:
        piped = '--pipe' in options
        command = [str(args.inkscape.resolve()), *([] if piped else [str(source)]), *options]
        if '--export-use-hints' not in options:
            command.append('--export-filename=' + str(out / (label + '.png')))
        result = subprocess.run(command, cwd=out, env=env, input=SVG if piped else b'', capture_output=True, timeout=180)
        log = result.stdout + result.stderr
        (out / (label + '.log')).write_bytes(log)
        if problem is None:
            check(label + ': export succeeds', result.returncode == 0)
        else:
            check(label + ': export reports failure', result.returncode != 0)
            check(label + ': log names the problem', problem.encode() in log)
        check(label + ': exactly the possible files are written',
              {p.name for p in out.glob(label + '*.png') if p.is_file()} == set(files))
        for name, (size, color) in files.items():
            if (out / name).is_file():
                with Image.open(out / name) as image:
                    middle = image.convert('RGB').getpixel((size[0] // 2, size[1] // 2)) if image.size == size else None
                    check(name + ': complete image of the right area', middle == color)

    check('blocking folder unchanged', [p.name for p in keep.parent.iterdir()] == ['keep.txt'] and
          keep.read_bytes() == b'unrelated file')
    check('source unchanged', source.read_bytes() == SVG)
    # Page exports used to leave the dithering of one export in the profile.
    check('dithering preference unchanged',
          [e.get('value') for e in ET.parse(profile).iter() if e.get('id') == 'dithering'] == ['1'])
    (out / 'summary.json').write_text(json.dumps(checks, indent=2), encoding='utf-8')
    raise SystemExit(0 if all(c['passed'] for c in checks) else 1)


if __name__ == '__main__':
    main()

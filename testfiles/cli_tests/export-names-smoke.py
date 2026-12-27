# SPDX-License-Identifier: GPL-2.0-or-later
"""Check CLI output names and guard unrelated files using a tiny generated drawing."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, required=True, type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C')
    env['PATH'] = str(args.dll_dir.resolve()) + os.pathsep + env['PATH']
    env['INKSCAPE_DATADIR'] = str(args.data_dir.resolve())
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        directory = root / key.lower()
        directory.mkdir()
        env[key] = str(directory)

    folder = root / 'revision.2' / 'Проект'
    folder.mkdir(parents=True)
    source = folder / ('drawing.v1.SVG' if os.name == 'nt' else 'drawing.v1.svg')
    drawing = b'''<svg xmlns="http://www.w3.org/2000/svg" width="24" height="18" viewBox="0 0 24 18"
      xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
      xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd">
      <sodipodi:namedview><inkscape:page x="0" y="0" width="24" height="18"/>
      <inkscape:page x="30" y="0" width="12" height="12"/></sodipodi:namedview>
      <rect id="left" width="24" height="18" fill="red"/>
      <rect id="right" x="30" width="12" height="12" fill="blue"/></svg>'''
    source.write_bytes(drawing)
    guards = [folder / name for name in ('proof.png', 'object.png', 'pages_p1.svg', 'pages_p2.svg')]
    guards.append(root / 'revision.png')
    for path in guards:
        path.write_bytes(b'unrelated file')

    checks = []

    def check(name, passed):
        checks.append(dict(name=name, passed=bool(passed)))
        print(('PASS ' if passed else 'FAIL ') + name, flush=True)

    def run(case, *options):
        process = subprocess.run([str(args.inkscape.resolve()), str(source), *options], cwd=folder,
                                 env=env, capture_output=True, timeout=90)
        (root / (case + '.log')).write_bytes(process.stdout + process.stderr)
        check(case + ' succeeds', process.returncode == 0)

    def output(name):
        path = folder / name
        if not path.is_file():
            return False
        if path.suffix == '.png':
            return path.read_bytes().startswith(b'\x89PNG\r\n\x1a\n')
        try:
            return ET.parse(path).getroot().tag == '{http://www.w3.org/2000/svg}svg'
        except ET.ParseError:
            return False

    # Both export-do calls use the same filename setting, even when the requested format changes.
    run('repeat', '--actions=export-type:svg;export-filename:proof.v2.svg;export-do;export-type:png;export-do')
    check('Both actions keep the revision', output('proof.v2.svg') and output('proof.v2.png'))
    run('object', '--export-id=left', '--export-id-only', '--export-filename=' + str(folder / 'object.png.png'))
    check('Object keeps a stem ending in .png', output('object.png.png'))
    run('pages', '--export-page=all', '--export-filename=' + str(folder / 'pages.svg.svg'))
    check('Vector pages keep a stem ending in .svg', output('pages.svg_p1.svg') and output('pages.svg_p2.svg'))
    run('implicit', '--export-type=svg')
    check('Implicit same-format export gets a new name', output('drawing.v1_out.svg'))
    check('Source untouched', source.read_bytes() == drawing)
    for guard in guards:
        check('Unrelated ' + guard.name + ' untouched', guard.is_file() and guard.read_bytes() == b'unrelated file')
    (root / 'summary.json').write_text(json.dumps(checks, indent=2), encoding='utf-8')
    raise SystemExit(0 if all(c['passed'] for c in checks) else 1)


if __name__ == '__main__':
    main()

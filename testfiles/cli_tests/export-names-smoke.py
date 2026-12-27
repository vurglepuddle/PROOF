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
    ids = folder / 'ids.svg'
    id_drawing = drawing.replace(b'</svg>', b'''<rect id="safe" width="8" height="8"/>
      <rect id="SAFE" width="7" height="7"/><rect id="nest/bad" width="6" height="6"/></svg>''')
    ids.write_bytes(id_drawing)
    # Two objects can remember the same output (also via a relative alias).
    # A hint on either the drawing or an object must never replace the drawing.
    hints = folder / 'hints.svg'
    hinted = (drawing.replace(b'<svg ', b'<svg inkscape:export-filename="./hints.svg" ')
              .replace(b'id="left"', b'id="left" inkscape:export-filename="hint.png"')
              .replace(b'id="right"', b'id="right" inkscape:export-filename="ids_nest/../hint.png"'))
    hints.write_bytes(hinted)
    self_hint = folder / 'again.svg'
    self_named = drawing.replace(b'id="right"', b'id="right" inkscape:export-filename="again.svg"')
    self_hint.write_bytes(self_named)
    overwrite = folder / 'overwrite.svg'
    overwrite.write_bytes(drawing)
    bare = folder / 'bare'
    bare.write_bytes(drawing)
    (folder / 'ids_nest').mkdir()
    guards = [folder / name for name in ('proof.png', 'object.png', 'pages_p1.svg', 'pages_p2.svg',
                                          'shared.png', 'shared.svg', 'bare.svg', 'ids_safe.svg',
                                          'ids_safe.png', 'ids_nest/bad.svg', 'ids_nest/bad.png', 'hint.png')]
    guards.append(root / 'revision.png')
    for path in guards:
        path.write_bytes(b'unrelated file')

    checks = []

    def check(name, passed):
        checks.append(dict(name=name, passed=bool(passed)))
        print(('PASS ' if passed else 'FAIL ') + name, flush=True)

    def run(case, *options, input_file=source, error=None):
        process = subprocess.run([str(args.inkscape.resolve()), str(input_file), *options], cwd=folder,
                                 env=env, capture_output=True, timeout=90)
        log = process.stdout + process.stderr
        (root / (case + '.log')).write_bytes(log)
        if error is None:
            check(case + ' succeeds', process.returncode == 0)
        else:
            check(case + ' reports failure', process.returncode != 0 and error.encode() in log)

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
    # A list of objects must have distinct destinations before the first write.
    pair = '--export-id=left;right'
    for extension in ('png', 'svg'):
        run('shared-' + extension, pair, '--export-filename=' + str(folder / ('shared.' + extension)),
            input_file=ids, error='same file')
        run('separator-' + extension, '--export-id=safe;nest/bad', '--export-type=' + extension,
            input_file=ids, error='nest/bad')
    if os.name == 'nt':
        run('case', '--export-id=safe;SAFE', '--export-type=svg', input_file=ids, error='same file')
    run('overwrite', pair, '--export-type=svg', '--export-overwrite', input_file=overwrite, error='same file')
    run('hints', pair, '--export-use-hints', input_file=hints, error='same file')
    run('drawing-hint', '--export-area-drawing', '--export-use-hints', input_file=hints, error='input file')
    run('object-hint', '--export-id=right', '--export-use-hints', input_file=self_hint, error='input file')
    check('Hints leave the drawing untouched', hints.read_bytes() == hinted and self_hint.read_bytes() == self_named)
    # Check actual file identity too. Only these two synthetic files are
    # involved, on systems with hard link support.
    original = folder / 'record.svg'
    linked = folder / 'linked.png'
    aliases = drawing.replace(b'id="right"', b'id="right" inkscape:export-filename="linked.png"')
    original.write_bytes(aliases)
    try:
        os.link(original, linked)
    except (AttributeError, NotImplementedError, OSError):
        print('SKIP Hard links unavailable on this filesystem', flush=True)
    else:
        run('linked-hint', '--export-id=right', '--export-use-hints', input_file=original, error='input file')
        check('Linked hint preserves its source', original.read_bytes() == aliases and linked.read_bytes() == aliases)
        twins = folder / 'twins.svg'
        twins.write_bytes(drawing.replace(b'id="left"', b'id="left" inkscape:export-filename="first.png"')
                          .replace(b'id="right"', b'id="right" inkscape:export-filename="second.png"'))
        first = folder / 'first.png'
        first.write_bytes(b'existing output')
        os.link(first, folder / 'second.png')
        run('linked-outputs', pair, '--export-use-hints', input_file=twins, error='same file')
        check('Linked outputs are left untouched', first.read_bytes() == b'existing output')
    run('bare-page', '--export-type=svg', '--export-page=1', input_file=bare, error='cannot determine input')
    run('distinct', pair, '--export-type=png,svg', input_file=ids)
    check('Distinct IDs keep both formats', all(output('ids_' + name + '.' + extension)
                                              for name in ('left', 'right') for extension in ('png', 'svg')))
    check('Object sources untouched', ids.read_bytes() == id_drawing and overwrite.read_bytes() == drawing)
    check('Extensionless source untouched', bare.read_bytes() == drawing)
    check('Source untouched', source.read_bytes() == drawing)
    for guard in guards:
        check('Unrelated ' + guard.name + ' untouched', guard.is_file() and guard.read_bytes() == b'unrelated file')
    (root / 'summary.json').write_text(json.dumps(checks, indent=2), encoding='utf-8')
    raise SystemExit(0 if all(c['passed'] for c in checks) else 1)


if __name__ == '__main__':
    main()

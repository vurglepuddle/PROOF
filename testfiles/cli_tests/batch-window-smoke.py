# SPDX-License-Identifier: GPL-2.0-or-later
"""Run on a test display. Opens and closes PROOF batch windows without keyboard or pointer input."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
from uuid import uuid4


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--inkscape', type=Path, required=True)
    parser.add_argument('--data-dir', type=Path)
    parser.add_argument('--dll-dir', type=Path)
    args = parser.parse_args()
    env = dict(os.environ, LANG='C', LC_ALL='C', GSK_RENDERER='cairo')
    if args.dll_dir:
        env['PATH'] = str(args.dll_dir.resolve()) + os.pathsep + env['PATH']
    if args.data_dir:
        env['INKSCAPE_DATADIR'] = str(args.data_dir.resolve())

    with tempfile.TemporaryDirectory(prefix='proof-batch-') as work:
        root = Path(work)
        for name in ('INKSCAPE_PROFILE_DIR', 'XDG_CACHE_HOME', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME'):
            folder = root / name
            folder.mkdir()
            env[name] = str(folder)
        (root / 'INKSCAPE_PROFILE_DIR' / 'preferences.xml').write_text(
            '<inkscape><group id="welcome" enabled="0"/>'
            '<group id="options"><group id="boot" mode="0"/></group></inkscape>', encoding='utf-8')
        files = {}
        for width in (37, 81):
            source = root / f'Input {width}.svg'
            files[source] = (f'<svg xmlns="http://www.w3.org/2000/svg" width="100" height="90">'
                             f'<rect id="box" width="{width}" height="40"/></svg>').encode()
            source.write_bytes(files[source])

        def run(actions, inputs, expected):
            cmd = [args.inkscape.resolve(), '--app-id-tag=batch' + uuid4().hex, '--batch-process',
                   '--actions=' + actions, *inputs]
            result = subprocess.run(cmd, cwd=root, env=env, capture_output=True, timeout=60)
            log = (result.stdout + result.stderr).decode('utf-8', errors='replace')
            if result.returncode or any(s in log for s in ('CRITICAL', 'No GUI available', 'could not find action')):
                raise SystemExit(f'Batch failed with exit code {result.returncode}\n{log}')
            if [line for line in log.splitlines() if line.isdigit()] != expected:
                raise SystemExit(f'Unexpected measurements\n{log}')
            if any(source.read_bytes() != content for source, content in files.items()):
                raise SystemExit('A batch edit was saved without an export request.')

        # Cover both startup paths. Deleting a selected object must neither
        # block for a save prompt nor overwrite either input.
        run('query-all', [], [])
        run('select-by-id:box;query-width;delete-selection', files, ['37', '81'])
        print('PASS empty batch and two edited documents closed cleanly. Both inputs are intact.')


if __name__ == '__main__':
    main()

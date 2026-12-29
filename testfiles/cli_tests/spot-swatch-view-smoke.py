# SPDX-License-Identifier: GPL-2.0-or-later
"""A solid spot comparison changes the canvas, while the PDF plates stay the same."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    pair = out / 'comparison'
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PROOF_SPOT_PREVIEW_OUTPUT=str(pair),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    menu = ET.parse(Path(__file__).resolve().parents[2] / 'share/ui/menus.ui')
    choices = menu.findall(".//item[attribute='win.canvas-spot-preview']")
    targets = [item.find("attribute[@name='target']") for item in choices]
    assert [(target.get('type'), target.text) for target in targets] == [('i', '0'), ('i', '1'), ('i', '2')]

    def run(tag, *command):
        result = subprocess.run(command, env=env, cwd=out, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
        log = result.stdout + result.stderr
        (out / f'{tag}.log').write_bytes(log)
        if result.returncode:
            raise SystemExit(f'FAIL {tag} exited {result.returncode}.\n{log[-1800:].decode("utf-8", "replace")}')
        return log

    suite = args.inkscape.resolve().with_name('test_spot-ink' + args.inkscape.suffix)
    case = 'SpotInkTest.SolidSpotViewsCompareDefinitionAndPressWithoutEditing'
    result = run('view', suite, '--gtest_filter=' + case, '--gtest_color=no')
    assert b'[  PASSED  ] 1 test' in result, result[-800:]
    screen, inks = {}, {}
    for name in ('normal', 'definition', 'process'):
        with Image.open(pair / f'{name}.png') as page:
            assert page.size == (160, 56)
            screen[name] = tuple(page.convert('RGB').getpixel((x, 10)) for x in (10, 30))
        run(name, args.gs.resolve(), '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            '-r96', f'-sOutputFile={out / (name + ".tif")}', pair / f'{name}.pdf')
        planes = {}
        for path in out.glob(f'{name}(*).tif'):
            with Image.open(path) as plate:
                assert plate.size == (160, 56)
                planes[path.stem[len(name)+1:-1]] = plate.convert('L').tobytes()
        assert set(planes) == {'Cyan', 'Magenta', 'Yellow', 'Black', 'Violet'}, list(planes)
        inks[name] = planes
        for x, target in ((10, 255), (30, 128), (50, 128), (70, 128), (90, 255)):
            for channel, samples in planes.items():
                amount = 255 - samples[10 * 160 + x]
                expected = target if channel == 'Violet' else 0
                assert abs(amount - expected) <= 1, (name, x, channel, amount, expected)
    assert screen['definition'] != screen['process'], screen
    print('PASS solid spot preview, full and half tint RGB', screen)
    assert inks['normal'] == inks['definition'] == inks['process'], 'the preview affected the exported separations'
    print('PASS all five PDF plates identical in three views')


if __name__ == '__main__':
    main()

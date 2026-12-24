# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure both principal widths of the PDF pen in points, including nested forms."""
import argparse
import math
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree

from pypdf import PdfReader
from pypdf.generic import ContentStream


def widths(path):
    pdf = PdfReader(path)
    page = pdf.pages[0]

    def walk(stream, resources, matrix=(1, 0, 0, 1), width=1):
        def concat(m):
            a, b, c, d = map(float, m[:4])
            e, f, g, h = matrix
            return a*e+b*g, a*f+b*h, c*e+d*g, c*f+d*h
        stack = []
        for operands, op in ContentStream(stream, pdf).operations:
            if op == b'q':
                stack.append((matrix, width))
            elif op == b'Q':
                matrix, width = stack.pop()
            elif op == b'cm':
                matrix = concat(operands)
            elif op == b'w':
                width = float(operands[0])
            elif op == b'Do':
                obj = resources['/XObject'][operands[0]]
                if obj['/Subtype'] == '/Form':
                    yield from walk(obj, obj.get('/Resources', resources).get_object(),
                                    concat(obj.get('/Matrix', (1, 0, 0, 1))), width)
            elif op in (b'S', b's', b'B', b'B*', b'b', b'b*'):
                a, b, c, d = matrix
                # Eigenvalues of M M-transpose, computed separately from the panel.
                tr = a*a+b*b+c*c+d*d
                det = a*d-b*c
                large = math.sqrt((tr + math.sqrt(max(0, tr*tr-4*det*det))) / 2)
                yield width * large, width * abs(det) / large
        assert not stack
    return list(walk(page.get_contents(), page['/Resources']))


def check_stars(program, out, env):
    # select-list must still give the same objects in the same order, even
    # when just the linked original in the middle of a run stays a star.
    for ids, linked in [(['s0'], False), (['s2', 's4', 's3', 's0', 's5', 's1'], False),
                        (['s5', 's2', 's3', 's1', 's4', 's0'], True)]:
        tag = 'stars-' + str(len(ids)) + ('-linked' if linked else '')
        src = out / (tag + '.svg')
        target = out / (tag + '-edited.svg')
        stars = ''.join(
            f'<path id="{name}" sodipodi:type="star" sodipodi:cx="{60 + 70 * i}" '
            'sodipodi:cy="60" sodipodi:sides="5" sodipodi:r1="40" sodipodi:r2="18" '
            'sodipodi:arg1="0.3" sodipodi:arg2="0.93" inkscape:rounded="0" '
            'stroke="black" stroke-width="4" d="M0 0"/>'
            for i, name in enumerate(sorted(ids)))
        if linked:
            stars += '<use id="u" xlink:href="#s2" x="25" y="140"/>'
        src.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
                       'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
                       'xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" '
                       'width="1000" height="300">' + stars + '</svg>', encoding='utf-8')
        action = ('select-by-id:' + ','.join(ids) + ';select-list;'
                  'object-set-attribute:transform,matrix(2,0,0,1,0,0);select-list')
        run = subprocess.run([program, src, '--actions=' + action, f'--export-filename={target}'],
                             env=env, capture_output=True, text=True, errors='replace', timeout=40)
        assert run.returncode == 0 and target.exists(), (tag, run.returncode, run.stderr[-500:])
        selected = [line.split()[0] for line in run.stdout.splitlines() if ' cloned:' in line]
        assert selected == ids * 2, (tag, selected, run.stdout)
        root = ElementTree.parse(target)
        for name in ids:
            path = root.find(f".//*[@id='{name}']")
            assert path is not None and path.tag.endswith('}path')
            live = linked and name == 's2'
            assert (path.get('{http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd}type') == 'star') == live
            if not live:
                assert '{http://www.inkscape.org/namespaces/inkscape}rounded' not in path.attrib
        print('PASS', tag, selected[len(ids):])
        if linked:
            # The live star has a deliberately stale d. Plain SVG must draw
            # the star and its clone even if only their parent was edited.
            grouped = out / 'linked-star-group.svg'
            plain = out / 'linked-star-plain.svg'
            grouped.write_text(src.read_text(encoding='utf-8').replace(
                stars, '<g id="group">' + stars + '</g>'), encoding='utf-8')
            command = ('select-by-id:group;object-set-attribute:transform,matrix(2,0,0,1,0,0);'
                       f'export-filename:{plain.as_posix()};export-plain-svg;export-do')
            subprocess.run([program, grouped, '--actions=' + command], env=env,
                           capture_output=True, check=True, timeout=40)
            svg = ElementTree.parse(plain)
            # Another program would stretch their strokes, so both hold a fill and an outline.
            for name in ('s2', 'u'):
                parts = svg.findall(f".//*[@id='{name}']/*")
                assert len(parts) == 2 and all(len(part.get('d')) > 40 for part in parts), name
            print('PASS linked star in plain SVG')


def main():
    parser = argparse.ArgumentParser()
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + arg, required=True, type=Path)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)
    src = out / 'scene.svg'
    for mode in ('off', 'on', 'move', 'preserve'):
        profile = out / mode
        profile.mkdir()
        env['INKSCAPE_PROFILE_DIR'] = str(profile)
        (profile / 'preferences.xml').write_text(
            '<inkscape><group id="options">'
            f'<group id="transform" stroke="{int(mode in ("on", "preserve"))}"/>'
            f'<group id="preservetransform" value="{int(mode == "preserve")}"/>'
            '</group></inkscape>', encoding='utf-8')
        old = 'scale(5,1)' if mode == 'move' else ''
        src.write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="400">
          <g id="parent" opacity=".8" transform="{old}" fill="none" stroke="black" stroke-width="10mm">
            <g opacity=".75"><path id="inside" d="M25 60 H180 V150 H25Z"/></g>
            <rect id="frame" x="25" y="220" width="120" height="70"/>
          </g></svg>''', encoding='utf-8')
        action = ('transform-translate:2,3' if mode == 'move' else
                  'object-set-attribute:transform,scale(5 1)')
        for kind in ('pdf', 'ai'):
            target = out / (mode + '.' + kind)
            extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
            cmd = [args.inkscape, src, '--actions=select-by-id:parent;' + action,
                   f'--export-filename={target}', *extra]
            result = subprocess.run(cmd, env=env, capture_output=True, timeout=40)
            log = (result.stdout + result.stderr).decode('utf-8', 'replace')
            (profile / (kind + '.log')).write_text(log, encoding='utf-8')
            if kind == 'ai' and mode == 'move':
                assert not target.exists() and 'stretched or skewed' in log, log[-500:]
                assert 'inside' in log and 'frame' in log, log[-500:]
                assert 'Uneven:' in log, log[-500:]
                print('PASS', mode, kind, 'named private refusal')
                continue
            assert not result.returncode and target.exists(), log[-500:]
            w = 10 * 72 / 25.4
            uneven = mode == 'move'
            if mode in ('on', 'preserve'):
                w *= math.sqrt(5)
            expected = (5*w, w) if uneven else (w, w)
            measured = widths(target)
            assert len(measured) == 2, (mode, kind, measured, log[-400:])
            for pen in measured:
                assert max(abs(a-b) for a, b in zip(pen, expected)) < .001, (mode, kind, pen, expected)
            assert ('Uneven:' in log) == uneven, (mode, kind, log[-500:])
            if uneven:
                assert 'inside' in log and 'frame' in log, log[-500:]
            print('PASS', mode, kind, measured)
    env['INKSCAPE_PROFILE_DIR'] = str(out / 'on')
    check_stars(args.inkscape, out, env)


if __name__ == '__main__':
    main()

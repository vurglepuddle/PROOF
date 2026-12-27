# SPDX-License-Identifier: GPL-2.0-or-later
"""Strokes of clones stay even, and as wide as they should be, whatever is stretched.

Every drawing is judged by one made here without clones, groups or matrices: the points are
multiplied out in Python and the pen is written as the width it should have on the page. PROOF only
has to draw plain paths for that. Type can't be drawn that way; it is judged by a type object of its
own, which even-type-smoke.py checks against outlines.

A clone, its original, or a group with either in it is given a matrix, with "Scale stroke width" off
and on. The result is compared on the canvas, in the PDF (Poppler, or Ghostscript with --gs), in
plain SVG as another program draws it, in an .ai file from its own records, and after Unlink Clone.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import math
import os
from pathlib import Path
import re
import subprocess
import time

import numpy as np
from PIL import Image

NS = ('xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
      'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
      'xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" '
      'xmlns:proof="urn:x-proof:document:1"')
PAGE = (600, 420)
WIDE = 6

Matrix = tuple


def mul(a, b):
    """First a, then b, as in SVG's nesting: a point p becomes p*a*b."""
    return (a[0]*b[0] + a[1]*b[2], a[0]*b[1] + a[1]*b[3], a[2]*b[0] + a[3]*b[2], a[2]*b[1] + a[3]*b[3],
            a[4]*b[0] + a[5]*b[2] + b[4], a[4]*b[1] + a[5]*b[3] + b[5])


def size(m):
    return math.sqrt(abs(m[0]*m[3] - m[1]*m[2]))


def move(x, y):
    return (1, 0, 0, 1, x, y)


def turn(degrees, x=0, y=0):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return mul(mul(move(-x, -y), (c, s, -s, c, 0, 0)), move(x, y))


def scale(x, y=None):
    return (x, 0, 0, x if y is None else y, 0, 0)


ONE = scale(1)


def attr(m):
    return 'matrix({})'.format(' '.join(repr(float(v)) for v in m))


# Each leaf: its SVG, and its corners.
def ring(n, r, x=50, y=50):
    return [(x + r*math.cos(2*math.pi*i/n), y + r*math.sin(2*math.pi*i/n)) for i in range(n)]


STAR = [(50 + r*math.cos(a), 50 + r*math.sin(a)) for i in range(5)
        for r, a in ((36, .3 + 2*math.pi*i/5), (16, .93 + 2*math.pi*i/5))]
PEN = f'fill:#fc0;stroke:#036;stroke-width:{WIDE}'
TYPE = 'font-family:Arial;font-weight:bold;font-size:60px'
LEAVES = {
    'path': (f'<path id="o" d="M20 20 L80 30 L70 80 L25 70 Z" style="{PEN}"/>', [[(20, 20), (80, 30), (70, 80), (25, 70)]]),
    'rect': (f'<rect id="o" x="20" y="25" width="60" height="50" style="{PEN}"/>', [[(20, 25), (80, 25), (80, 75), (20, 75)]]),
    'circle': (f'<circle id="o" cx="50" cy="50" r="30" style="{PEN}"/>', [ring(720, 30)]),
    'star': ('<path id="o" sodipodi:type="star" sodipodi:sides="5" sodipodi:cx="50" sodipodi:cy="50" sodipodi:r1="36" '
             'sodipodi:r2="16" sodipodi:arg1="0.3" sodipodi:arg2="0.93" inkscape:rounded="0" '
             f'style="{PEN}" d="M{" L".join(f"{x} {y}" for x, y in STAR)} Z"/>', [STAR]),
    'group': (f'<g id="o" transform="{attr(turn(20, 50, 50))}"><path d="M20 20 H55 V60 H20 Z" style="{PEN}"/>'
              f'<rect x="60" y="30" width="20" height="50" transform="{attr(turn(10, 70, 55))}" style="{PEN}"/></g>',
              [[(20, 20), (55, 20), (55, 60), (20, 60)], [(60, 30), (80, 30), (80, 80), (60, 80)]]),
    'type': (f'<text id="o" x="12" y="70" style="{TYPE};{PEN};stroke-width:{WIDE/2}">Ag</text>', None),
}
INNER = {'group': [turn(20, 50, 50), mul(turn(10, 70, 55), turn(20, 50, 50))]}

STRETCH = (3, 0, 0, 1, 0, 0)
SKEWED = mul(turn(30), mul(scale(2.2, .8), move(130, 20)))
PLACE = move(140, 90)


def scenes(leaf):
    """name: (svg, [(id, matrix)...], [(frame of the leaf, how much wider the edits make its strokes)...])

    The second number of a frame is the width with "Scale stroke width" on. Off, it is 1.
    """
    art = LEAVES[leaf][0]
    clone = f'<use id="u" xlink:href="#o" transform="{attr(PLACE)}"/>'
    out = {}
    for name, m in (('stretch', STRETCH), ('skew', SKEWED), ('twice', None), ('zoom', scale(2.5))):
        # The clone alone.
        first = mul(PLACE, m or STRETCH)
        edits = [('u', first)]
        if m is None:
            first = mul(first, mul(turn(40, 200, 200), scale(.8, 1.4)))
            edits.append(('u', first))
        by = size(first)
        out['clone-' + name] = (art + clone, edits, [(ONE, 1), (first, by)])
    tall = mul(scale(1.2, 2.4), move(10, 0))
    # A group with both, with only the original, and with only the clone.
    out['both'] = (f'<g id="g">{art}{clone}</g>', [('g', STRETCH)], [(STRETCH, size(STRETCH)), (mul(PLACE, STRETCH), size(STRETCH))])
    out['both-twice'] = (f'<g id="g">{art}{clone}</g>', [('u', mul(PLACE, tall)), ('g', STRETCH)],
                         [(STRETCH, size(STRETCH)), (mul(mul(PLACE, tall), STRETCH), size(mul(tall, STRETCH)))])
    out['original-in-group'] = (f'<g id="g">{art}</g>{clone}', [('g', STRETCH)], [(STRETCH, size(STRETCH)), (PLACE, 1)])
    out['clone-in-group'] = (f'{art}<g id="g">{clone}</g>', [('g', tall)], [(ONE, 1), (mul(PLACE, tall), size(tall))])
    out['zoom-original-group'] = (f'<g id="g">{art}</g>{clone}', [('g', scale(1.6))], [(scale(1.6), 1.6), (PLACE, 1)])
    # The original itself: its clones follow. The matrix replaces the group's own.
    if leaf != 'group':
        out['original'] = (art + clone, [('o', tall)], [(tall, size(tall)), (mul(tall, PLACE), size(tall))])
    # A clone of a clone, each with a stretch of its own.
    second = mul(scale(.7, 1.5), move(60, 40))
    out['chain'] = (art + clone + '<use id="v" xlink:href="#u"/>', [('u', mul(PLACE, STRETCH)), ('v', second)],
                    [(ONE, 1), (mul(PLACE, STRETCH), size(STRETCH)), (mul(mul(PLACE, STRETCH), second), size(mul(STRETCH, second)))])
    # Placed by x and y; and through a symbol fitted to a size of its own.
    out['xy'] = (art + '<use id="u" xlink:href="#o" x="70" y="60"/>', [('u', tall)], [(ONE, 1), (mul(move(70, 60), tall), size(tall))])
    out['symbol'] = (f'<defs><symbol id="s" viewBox="0 0 100 100">{art}</symbol></defs>'
                     '<use id="u" xlink:href="#s" x="20" y="10" width="150" height="150"/>', [('u', STRETCH)],
                     [(mul(mul(scale(1.5), move(20, 10)), STRETCH), size(STRETCH), 1.5)])
    return out


def judge(leaf, frames, on):
    out = []
    for frame, by, *own in frames:
        wide = (own[0] if own else 1) * (by if on else 1)
        if leaf == 'type':
            # Drawn in its frame, so its width is written in the frame's units.
            local = WIDE / 2 * wide / size(frame)
            out.append(f'<text x="12" y="70" transform="{attr(frame)}" proof:even-stroke="true" '
                       f'style="{TYPE};{PEN};stroke-width:{local!r}">Ag</text>')
            continue
        for i, corners in enumerate(LEAVES[leaf][1]):
            m = mul(INNER[leaf][i], frame) if leaf in INNER else frame
            points = [(x*m[0] + y*m[2] + m[4], x*m[1] + y*m[3] + m[5]) for x, y in corners]
            out.append(f'<path d="M{" L".join(f"{x!r} {y!r}" for x, y in points)} Z" style="{PEN};stroke-width:{WIDE*wide!r}"/>')
    return ''.join(out)


def main():
    parser = argparse.ArgumentParser()
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm'):
        parser.add_argument('--' + arg, required=True, type=Path)
    parser.add_argument('--gs', type=Path)
    parser.add_argument('--rsvg', type=Path)
    parser.add_argument('--dash-only', action='store_true', help='only check compensated clone dashes and signed offset')
    parser.add_argument('--leaf', nargs='*', choices=list(LEAVES), default=list(LEAVES))
    parser.add_argument('--scene', nargs='*')
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    base = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def tool(*command):
        done = subprocess.run([str(c) for c in command], env=base, capture_output=True, text=True, errors='replace', timeout=90)
        assert done.returncode == 0, (command, done.stderr[-500:])

    def proof(tag, source, actions=(), *options):
        folder = out / ('profile-' + tag)
        env = dict(base, INKSCAPE_PROFILE_DIR=str(folder))
        folder.mkdir(exist_ok=True)
        for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            env[key] = str(folder / key)
        (folder / 'preferences.xml').write_text(
            f'<inkscape><group id="options"><group id="transform" stroke="{int(tag.endswith("-on"))}"/></group></inkscape>', encoding='utf-8')
        command = [args.inkscape, source, *(['--actions=' + ';'.join(actions)] if actions else []), *options]
        done = subprocess.run([str(c) for c in command], env=env, capture_output=True, text=True, errors='replace', timeout=120)
        assert done.returncode == 0, (tag, done.returncode, done.stderr[-800:])
        return done.stdout + done.stderr

    def save(name, *more):
        return [f'export-filename:{(out / name).as_posix()}', *more, 'export-do']

    def pixels(path):
        image = Image.open(path).convert('RGB')
        assert abs(image.width - PAGE[0]) <= 2 and abs(image.height - PAGE[1]) <= 2, (path, image.size)
        if image.size != PAGE:
            whole = Image.new('RGB', PAGE, 'white')
            whole.paste(image, (0, 0))
            image = whole
        return np.asarray(image).astype(int)

    def apart(a, b):
        """Pixels that differ clearly, leaving out a one pixel fringe."""
        far = abs(a - b).max(-1) > 70
        core = far.copy()
        for axis in (0, 1):
            for step in (1, -1):
                core &= np.roll(far, step, axis)
        return int(core.sum())

    if args.dash_only:
        # The first clone supplies the compensated dash pattern, the second
        # supplies the width. The bottom half repeats both as ordinary paths.
        half = PAGE[1] // 2
        source = out / 'dash.svg'
        source.write_text(f'''<svg {NS} width="{PAGE[0]}" height="{PAGE[1]}" fill="none" stroke="black">
          <defs>
            <path id="pen" d="M24 50H568" stroke-width="4"/>
            <path id="pattern" d="M24 150H568" stroke-dasharray="12 5" stroke-dashoffset="3"/>
          </defs>
          <use xlink:href="#pen" proof:even-stroke="true" proof:stroke-scale="4"
               style="stroke-dasharray:6,2.5;stroke-dashoffset:-1.5"/>
          <use xlink:href="#pattern" proof:even-stroke="true" proof:stroke-scale="2" stroke-width="8"/>
          <path d="M24 {half + 50}H568" stroke-width="16" stroke-dasharray="24 10" stroke-dashoffset="-6"/>
          <path d="M24 {half + 150}H568" stroke-width="16" stroke-dasharray="24 10" stroke-dashoffset="6"/>
        </svg>''', encoding='utf-8')
        white = ['export-area-page', 'export-background:white']
        actions = save('dash.png', *white) + save('dash.pdf')
        actions += ['select-by-element:use', 'object-unlink-clones', 'select-clear']
        actions += save('unlinked.png', *white) + save('unlinked.svg')
        proof('dash', source, actions)
        assert '<use' not in (out / 'unlinked.svg').read_text(encoding='utf-8')
        tool(args.pdftoppm, '-png', '-r', '96', '-singlefile', out / 'dash.pdf', out / 'poppler')
        canvas = pixels(out / 'dash.png')
        want = canvas[half:]
        for y, phase in ((50, -6), (150, 6)):
            ink = (np.arange(544) + .5 + phase) % 34 < 24
            assert np.array_equal(want[y, 24:568, 0] < 128, ink), ('reference phase', phase)
            assert (want[y-12:y+12, 36, 0] < 128).sum() == 16, ('reference width', y)
        for label, image in (('canvas', canvas), ('PDF', pixels(out / 'poppler.png')),
                             ('unlinked', pixels(out / 'unlinked.png'))):
            errors = apart(image[:half], want)
            assert not errors, (label, errors)
        print('PASS compensated clone dashes on canvas, in PDF and after unlink')
        return

    def case(job):
        leaf, scene, on = job
        body, edits, frames = scenes(leaf)[scene]
        tag = f'{leaf}-{scene}-{"on" if on else "off"}'
        page = f'<svg {NS} width="{PAGE[0]}" height="{PAGE[1]}" viewBox="0 0 {PAGE[0]} {PAGE[1]}">{{}}</svg>'
        source, truth = out / f'{tag}.svg', out / f'{tag}-hand.svg'
        source.write_text(page.format(body), encoding='utf-8')
        truth.write_text(page.format(judge(leaf, frames, on)), encoding='utf-8')
        white = 'export-area-page;export-background:white'.split(';')
        actions = []
        for name, matrix in edits:
            actions += [f'select-by-id:{name}', f'object-set-attribute:transform,{attr(matrix)}', 'select-clear']
        actions += save(f'{tag}.png', *white)
        actions += save(f'{tag}-edited.svg') + save(f'{tag}-plain.svg', 'export-plain-svg')
        proof(tag, source, actions)
        edited, pdf, ai = out / f'{tag}-edited.svg', out / f'{tag}.pdf', out / f'{tag}.ai'
        proof(tag, edited, (), f'--export-filename={ai}', '--export-extension=org.inkscape.output.ai.native')
        assert ai.exists(), (tag, 'no .ai file')
        # Another start, one for all that is left, as each takes seconds: what the first one saved
        # must be enough to draw it again.
        actions = save(f'{tag}-reopened.png', *white) + save(pdf.name) + [
            'select-by-element:use', 'object-unlink-clones', 'select-clear'] + save(f'{tag}-unlinked.png', *white) + save(f'{tag}-unlinked.svg')
        for file, picture in ((truth, 'hand'), (out / f'{tag}-plain.svg', 'plain-drawn'), (ai, 'ai')):
            actions += ['file-close', f'file-open:{file.as_posix()}'] + save(f'{tag}-{picture}.png', *white)
        log = proof(tag, edited, actions)
        want = pixels(out / f'{tag}-hand.png')
        assert (want.min(-1) < 200).sum() > 300, (tag, 'the hand drawing is blank')
        found = {'canvas': apart(pixels(out / f'{tag}.png'), want), 'reopened': apart(pixels(out / f'{tag}-reopened.png'), want),
                 'unlinked': apart(pixels(out / f'{tag}-unlinked.png'), want)}
        assert '<use' not in (out / f'{tag}-unlinked.svg').read_text(encoding='utf-8'), tag

        tool(args.pdftoppm, '-png', '-r', '96', '-singlefile', pdf, out / f'{tag}-poppler')
        found['poppler'] = apart(pixels(out / f'{tag}-poppler.png'), want)
        if args.gs:
            tool(args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dGridFitTT=0', '-sDEVICE=png16m', '-r96', '-dTextAlphaBits=4',
                 '-dGraphicsAlphaBits=4', f'-sOutputFile={out / tag}-gs.png', pdf)
            found['ghostscript'] = apart(pixels(out / f'{tag}-gs.png'), want)
        plain = out / f'{tag}-plain.svg'
        assert 'proof:even-stroke' not in plain.read_text(encoding='utf-8'), tag
        if args.rsvg:
            for file in (plain, truth):
                if leaf != 'type':
                    tool(args.rsvg, '-b', 'white', '-o', f'{file}.png', file)
            if leaf != 'type':
                found['plain'] = apart(pixels(f'{plain}.png'), pixels(f'{truth}.png'))
        found['plain here'] = apart(pixels(out / f'{tag}-plain-drawn.png'), want)
        assert 'opens from its PDF page' not in log, (tag, log[-300:])
        found['ai'] = apart(pixels(out / f'{tag}-ai.png'), want)
        return tag, found

    jobs = [(leaf, scene, on) for leaf in args.leaf for scene in scenes(leaf)
            if not args.scene or scene in args.scene for on in (False, True)]
    failed, start = [], time.time()

    def guarded(job):
        try:
            return case(job)
        except (AssertionError, subprocess.TimeoutExpired, FileNotFoundError) as error:
            return '-'.join(map(str, job)), {'error': str(error)[:900]}

    with ThreadPoolExecutor(args.jobs) as pool:
        for tag, found in pool.map(guarded, jobs):
            good = not any(found.values())
            print('PASS' if good else 'FAIL', tag, '' if good else {k: v for k, v in found.items() if v}, flush=True)
            if not good:
                failed.append(tag)
    print(f'{len(jobs) - len(failed)} of {len(jobs)} in {time.time() - start:.0f} s')
    assert not failed, failed


if __name__ == '__main__':
    main()

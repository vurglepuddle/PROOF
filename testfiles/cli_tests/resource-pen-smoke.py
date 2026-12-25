# SPDX-License-Identifier: GPL-2.0-or-later
"""Strokes inside masks and markers stay even, and as wide as they should be, whatever is stretched.

An object with a mask that holds strokes, or with markers that do, is given a matrix, with "Scale
stroke width" off and on. The drawing it is compared with is made here: the points of the object and
of its mask are multiplied out, and the pen is written as the width it should have on the page. PROOF
only has to draw plain paths under a plain mask for that. Compared on the canvas, read again from the
saved SVG, in the PDF (Poppler and Ghostscript), in EPS, in plain SVG as another program draws it and
in an .ai file from its own records.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import os
from pathlib import Path
import subprocess
import time

import numpy as np
from PIL import Image

spec = importlib.util.spec_from_file_location('clone_pen', Path(__file__).with_name('clone-pen-smoke.py'))
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
from_clones = ('NS', 'PAGE', 'mul', 'size', 'move', 'turn', 'scale', 'attr', 'ONE')
NS, PAGE, mul, size, move, turn, scale, attr, ONE = (getattr(base, name) for name in from_clones)

WIDE = 7
STRETCH = (3, 0, 0, 1, 0, 0)
SKEWED = mul(turn(30), mul(scale(2.2, .8), move(130, 20)))
EDITS = {'stretch': STRETCH, 'skew': SKEWED, 'zoom': scale(2.5)}

# The art of a mask: a grey square inside a white ring, and a tilted white line.
SQUARE = [(35, 35), (65, 35), (65, 65), (35, 65)]
RING = [(20, 20), (80, 20), (80, 80), (20, 80)]
LINE = [(24, 90), (90, 24)]
HOST = [(5, 5), (110, 5), (110, 100), (5, 100)]
PEN = 'fill:none;stroke:#fff'
LETTERS = 'font-family:Arial;font-weight:bold;font-size:120px'
MARK = ('<marker id="{}" orient="auto" style="overflow:visible"{}>'
        '<path d="M-3 -4 L5 0 L-3 4 Z" style="fill:#fc0;stroke:#c00;stroke-width:1.5"/></marker>')
# What an .ai file has no room for yet, whatever the pens are.
NOT_IN_AI = {'clone': 'opacity masks on clones', 'type': 'opacity masks on type', 'blurred': 'filters',
             'type in the mask': 'type in opacity masks', 'markers': 'markers', 'markers in a group': 'markers',
             'markers on a clone': 'markers', 'markers on a kept shape': 'filters, markers'}
ARROW = [(20, 30), (90, 30), (90, 90)]


def d(points, m=ONE, closed=True):
    text = ' L'.join(f'{x*m[0] + y*m[2] + m[4]!r} {x*m[1] + y*m[3] + m[5]!r}' for x, y in points)
    return f'M{text}{" Z" if closed else ""}'


def mask(name, m=ONE, wide=WIDE, box=False):
    """The mask with its points multiplied out. As parts of the object's box, if asked."""
    left, top = HOST[0]
    fit = mul(move(-left, -top), scale(1/(HOST[2][0] - left), 1/(HOST[2][1] - top))) if box else ONE
    wide = wide * size(fit)
    m = mul(m, fit)
    return (f'<mask id="{name}" maskUnits="userSpaceOnUse"{" maskContentUnits=" + chr(34) + "objectBoundingBox" + chr(34) if box else ""}>'
            f'<path d="{d(SQUARE, m)}" style="fill:#888"/><path d="{d(RING, m)}" style="{PEN};stroke-width:{wide!r}"/>'
            f'<path d="{d(LINE, m, False)}" style="{PEN};stroke-width:{wide!r}"/></mask>')


def host(m=ONE, name='o', more='mask="url(#m)"'):
    return f'<path id="{name}" d="{d(HOST, m)}" style="fill:#036" {more}/>'


def scenes(m):
    """name: (svg, id that is stretched, the same by hand: a function of the width).

    The width is a factor: 1 where a stroke keeps its width, more with "Scale stroke width" on.
    """
    by = size(m)
    truth = lambda w: mask('m', m, WIDE * w) + host(m)
    out = {}
    out['path'] = (mask('m') + host(), 'o', truth)
    out['box units'] = (mask('m', box=True) + host(), 'o', truth)
    out['group'] = (mask('m') + f'<g id="o" mask="url(#m)">{host(more="", name="p")}</g>', 'o', truth)
    out['inside a group'] = (mask('m') + f'<g id="o">{host(name="p")}</g>', 'o', truth)
    turned = turn(25, 50, 50)
    out['turned mask art'] = (mask('m').replace('<path ', f'<path transform="{attr(turned)}" ') + host(), 'o',
                              lambda w: mask('m', mul(turned, m), WIDE * w) + host(m))
    out['grouped mask art'] = (mask('m').replace('"userSpaceOnUse">', f'"userSpaceOnUse"><g transform="{attr(turned)}">')
                               .replace('</mask>', '</g></mask>') + host(), 'o',
                               lambda w: mask('m', mul(turned, m), WIDE * w) + host(m))
    # Kept as they are, with the matrix on them.
    out['clone'] = (mask('m') + f'<defs>{host(more="")}</defs><use id="u" xlink:href="#o" mask="url(#m)"/>', 'u', truth)
    out['type'] = (mask('m') + f'<text id="o" x="5" y="95" style="{LETTERS};fill:#036" mask="url(#m)">MH</text>', 'o',
                   lambda w: mask('m', m, WIDE * w) +
                   f'<g mask="url(#m)"><text x="5" y="95" transform="{attr(m)}" style="{LETTERS};fill:#036">MH</text></g>')
    out['blurred'] = ('<filter id="f"><feOffset dx="0"/></filter>' + mask('m') + host(more='mask="url(#m)" filter="url(#f)"'), 'o', truth)
    # Only the one that is stretched may change.
    beside = f'<g transform="translate(330 230)">{host(name="other")}</g>'
    out['shared'] = (mask('m') + host() + beside, 'o',
                     lambda w: truth(w) + mask('n') + beside.replace('#m', '#n'))
    # A mask in the mask.
    out['mask in a mask'] = (mask('n') + mask('m').replace('<path ', '<path mask="url(#n)" ').replace(PEN, 'fill:#fff;stroke:#fff') + host(), 'o',
                             lambda w: mask('n', m, WIDE * w) + mask('m', m, WIDE * w).replace('<path ', '<path mask="url(#n)" ')
                             .replace(PEN, 'fill:#fff;stroke:#fff') + host(m))
    # Type, and a clone, as the art of the mask.
    words = f'<text x="8" y="92" transform="{{}}" {{}}style="{LETTERS};font-size:110px;fill:#666;stroke:#fff;stroke-width:{{}}">R</text>'
    out['type in the mask'] = (f'<mask id="m" maskUnits="userSpaceOnUse">{words.format(attr(ONE), "", WIDE/2)}</mask>' + host(), 'o',
                               lambda w: f'<mask id="m" maskUnits="userSpaceOnUse">'
                               f'{words.format(attr(m), "proof:even-stroke=" + chr(34) + "true" + chr(34) + " ", WIDE/2*w/by)}</mask>' + host(m))
    spare = f'<path id="spare" d="{d(RING)}" style="{PEN};stroke-width:{WIDE}"/>'
    out['clone in the mask'] = (f'<defs>{spare}</defs><mask id="m" maskUnits="userSpaceOnUse"><use xlink:href="#spare"/></mask>' + host(), 'o',
                                lambda w: f'<mask id="m" maskUnits="userSpaceOnUse"><path d="{d(RING, m)}" '
                                f'style="{PEN};stroke-width:{WIDE*w!r}"/></mask>' + host(m))
    # What only shows where it is used, outside <defs>.
    out['loose definitions'] = ('<symbol id="s"><rect x="300" y="200" width="99" height="99"/></symbol>'
                                '<marker id="b" style="overflow:visible"><rect x="400" y="300" width="99" height="99"/></marker>' +
                                mask('m') + host(), 'o', truth)
    # A pattern stretches as a whole, its strokes too, as in Illustrator (measured in 29.2.1). An
    # even stroke in it is even in the tile.
    tile = ('<pattern id="t" patternUnits="userSpaceOnUse" width="30" height="30"><rect width="30" height="30" style="fill:#fec"/>'
            '<path d="M3 5 H11 V25 H3 Z" transform="scale(2 1)" proof:even-stroke="true" style="fill:none;stroke:#036;stroke-width:3"/></pattern>')
    out['pattern'] = (tile + host(more='').replace('fill:#036', 'fill:url(#t)'), 'o',
                      lambda w: tile.replace('"t"', f'"t" patternTransform="{attr(m)}"') + host(m, more='').replace('fill:#036', 'fill:url(#t)'))
    # Markers follow the pen of their path.
    for name, units in (('markers', ''), ('markers of a fixed size', ' markerUnits="userSpaceOnUse"')):
        ends = 'marker-start:url(#a);marker-mid:url(#a);marker-end:url(#a)'
        line = f'fill:none;stroke:#036;{ends}'
        arrow = lambda m, w, units=units, line=line: (
            MARK.format('a', units).replace('<path ', f'<path transform="scale({w if units else 1})" ') +
            f'<path d="{d(ARROW, m, False)}" style="{line};stroke-width:{4*w!r}"/>')
        plain = MARK.format('a', units) + f'<path id="o" d="{d(ARROW, ONE, False)}" style="{line};stroke-width:4"/>'
        hand = lambda w, arrow=arrow: arrow(m, w)
        if not units:
            out[name] = (plain, 'o', hand)
            out[name + ' in a group'] = (plain.replace('<path id="o"', '<g id="o"><path').replace('/>', '/></g>', 2).replace('/></g></marker>', '/></marker>'), 'o', hand)
            out[name + ' on a clone'] = (f'<defs>{plain}</defs><use id="u" xlink:href="#o"/>', 'u', hand)
            out[name + ' on a kept shape'] = ('<filter id="f"><feOffset dx="0"/></filter>' + plain.replace('id="o"', 'id="o" filter="url(#f)"'), 'o', hand)
    return out


def main():
    parser = argparse.ArgumentParser()
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output', 'pdftoppm', 'gs', 'rsvg'):
        parser.add_argument('--' + arg, required=True, type=Path)
    parser.add_argument('--scene', nargs='*')
    parser.add_argument('--edit', nargs='*', choices=list(EDITS), default=list(EDITS))
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def tool(*command):
        done = subprocess.run([str(c) for c in command], env=env, capture_output=True, text=True, errors='replace', timeout=90)
        assert done.returncode == 0, (command, done.stderr[-500:])

    def proof(tag, source, actions=(), *options, fine=True):
        folder = out / ('profile-' + tag)
        own = dict(env, INKSCAPE_PROFILE_DIR=str(folder))
        folder.mkdir(exist_ok=True)
        for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
            own[key] = str(folder / key)
        (folder / 'preferences.xml').write_text(
            f'<inkscape><group id="options"><group id="transform" stroke="{int(tag.endswith("-on"))}"/></group></inkscape>', encoding='utf-8')
        command = [args.inkscape, source, *(['--actions=' + ';'.join(actions)] if actions else []), *options]
        done = subprocess.run([str(c) for c in command], env=own, capture_output=True, text=True, errors='replace', timeout=120)
        assert done.returncode == 0 or not fine, (tag, done.returncode, done.stderr[-800:])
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

    def apart(a, b, slack=0):
        """Pixels that differ clearly, leaving out a one pixel fringe.

        A sharp corner ends on another pixel in each program, an effect is a picture in PDF, and the
        canvas draws a skewed tile from a picture of it.
        """
        far = abs(a - b).max(-1) > 60
        core = far.copy()
        for axis in (0, 1):
            for step in (1, -1):
                core &= np.roll(far, step, axis)
        n = int(core.sum())
        return n if n > max(3, slack) else 0

    def case(job):
        scene, edit, on = job
        m = EDITS[edit]
        body, name, hand = scenes(m)[scene]
        tag = f'{scene.replace(" ", "-")}-{edit}-{"on" if on else "off"}'
        page = f'<svg {NS} width="{PAGE[0]}" height="{PAGE[1]}" viewBox="0 0 {PAGE[0]} {PAGE[1]}">{{}}</svg>'
        source, truth = out / f'{tag}.svg', out / f'{tag}-hand.svg'
        source.write_text(page.format(body), encoding='utf-8')
        truth.write_text(page.format(hand(size(m) if on else 1)), encoding='utf-8')
        white = 'export-area-page;export-background:white'.split(';')
        edited, plain = out / f'{tag}-edited.svg', out / f'{tag}-plain.svg'
        pdf, eps, ai = (out / f'{tag}.{kind}' for kind in ('pdf', 'eps', 'ai'))
        proof(tag, source, [f'select-by-id:{name}', f'object-set-attribute:transform,{attr(m)}', 'select-clear'] +
              save(f'{tag}.png', *white) + save(edited.name) + save(plain.name, 'export-plain-svg'))
        refusal = proof(tag, edited, (), f'--export-filename={ai}', '--export-extension=org.inkscape.output.ai.native', fine=False)
        # Another start, one for all that is left, as each takes seconds: what was saved must be
        # enough to draw it again.
        outline = scene.startswith('markers') and name == 'o'
        steps = save(f'{tag}-reopened.png', *white) + save(eps.name) + save(pdf.name)
        if outline:
            steps += ['select-by-id:o', 'object-stroke-to-path', 'select-clear'] + save(f'{tag}-outlined.png', *white)
        for file, picture in ((truth, 'hand'), (plain, 'plain-drawn'), (ai, 'ai')):
            if file.exists():
                steps += ['file-close', f'file-open:{file.as_posix()}'] + save(f'{tag}-{picture}.png', *white)
        log = proof(tag, edited, steps)
        want = pixels(out / f'{tag}-hand.png')
        assert (want.min(-1) < 200).sum() > 300, (tag, 'the hand drawing is blank')
        slack = {'blurred': 9, 'pattern': 60}.get(scene, 0)
        found = {}
        if outline:
            found['outlined'] = apart(pixels(out / f'{tag}-outlined.png'), want)
        found['canvas'] = apart(pixels(out / f'{tag}.png'), want)
        found['reopened'] = apart(pixels(out / f'{tag}-reopened.png'), want)
        tool(args.pdftoppm, '-png', '-r', '96', '-singlefile', pdf, out / f'{tag}-poppler')
        found['poppler'] = apart(pixels(out / f'{tag}-poppler.png'), want, slack)
        gs = [args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dGridFitTT=0', '-sDEVICE=png16m', '-r96', '-dTextAlphaBits=4', '-dGraphicsAlphaBits=4']
        tool(*gs, f'-sOutputFile={out / tag}-gs.png', pdf)
        found['ghostscript'] = apart(pixels(out / f'{tag}-gs.png'), want, slack)
        tool(*gs, f'-dDEVICEWIDTHPOINTS={PAGE[0]*.75}', f'-dDEVICEHEIGHTPOINTS={PAGE[1]*.75}', '-dFIXEDMEDIA', f'-sOutputFile={out / tag}-eps.png', eps)
        found['eps'] = apart(pixels(out / f'{tag}-eps.png'), want, slack)
        assert 'proof:even-stroke' not in plain.read_text(encoding='utf-8'), tag
        # Compared with the hand drawing as the same program draws it, but for type.
        if 'proof:' not in truth.read_text(encoding='utf-8').split('>', 1)[1]:
            for file in (plain, truth):
                tool(args.rsvg, '-b', 'white', '-o', f'{file}.png', file)
            found['plain'] = apart(pixels(f'{plain}.png'), pixels(f'{truth}.png'))
        found['plain here'] = apart(pixels(out / f'{tag}-plain-drawn.png'), want)
        if ('Uneven' in log) != (scene == 'pattern' and edit != 'zoom'):
            found['reported uneven' if 'Uneven' in log else 'not reported uneven'] = 1
        if not ai.exists():
            why = refusal.split('Illustrator file yet: ')[-1].split('. Nothing was saved')[0]
            if why != NOT_IN_AI.get(scene):
                found['ai'] = why
        else:
            if 'opens from its PDF page' in log:
                found['ai opened from its page'] = 1
            found['ai'] = apart(pixels(out / f'{tag}-ai.png'), want)
        return tag, found

    jobs = [(scene, edit, on) for scene in scenes(ONE) if not args.scene or scene in args.scene
            for edit in args.edit for on in (False, True)]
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

# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic output controls for retained transforms, without a window."""
import argparse
import math
import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree

import numpy as np
from PIL import Image
from pypdf import PdfReader
from pypdf.generic import ContentStream


def operators(path):
    doc = PdfReader(path)
    def visit(stream, res):
        for args, op in ContentStream(stream, doc).operations:
            yield op, repr(args)
            if op == b'Do':
                obj = res['/XObject'][args[0]]
                if obj['/Subtype'] == '/Form':
                    yield from visit(obj, obj.get('/Resources', res).get_object())
    page = doc.pages[0]
    return list(visit(page.get_contents(), page['/Resources']))


def pens(path):
    pdf = PdfReader(path)
    page = pdf.pages[0]

    def linear(values):
        return np.array(list(map(float, values[:4]))).reshape(2, 2)

    def walk(stream, res, m, width=1, mode=0):
        stack = []
        for args, op in ContentStream(stream, pdf).operations:
            if op == b'q':
                stack.append((m, width, mode))
            elif op == b'Q':
                m, width, mode = stack.pop()
            elif op == b'cm':
                m = linear(args) @ m
            elif op == b'Tm':
                glyph = linear(args) @ m
            elif op == b'w':
                width = float(args[0])
            elif op == b'Tr':
                mode = int(args[0])
            elif op == b'Do':
                form = res['/XObject'][args[0]]
                if form['/Subtype'] == '/Form':
                    sub = linear(form.get('/Matrix', [1, 0, 0, 1])) @ m
                    yield from walk(form, form.get('/Resources', res).get_object(), sub, width, mode)
            elif op in (b'Tj', b'TJ'):
                assert mode == 0, ('unexpected live pen or invisible text', mode)
                a, b = np.linalg.svd(glyph, compute_uv=False)
                assert abs(a / b - 5) < .0001, glyph
            elif op in (b'S', b's', b'B', b'B*'):
                yield width * np.linalg.svd(m, compute_uv=False)
        assert not stack
    return list(walk(page.get_contents(), page['/Resources'], np.eye(2)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', choices=['type', 'graphics', 'copies', 'details'], default='type')
    for key in ['inkscape', 'dll-dir', 'data-dir', 'output', 'gs', 'baseline', 'pdftoppm']:
        parser.add_argument('--' + key, type=Path, required=key not in ('gs', 'baseline', 'pdftoppm'))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

    def run(*cmd):
        result = subprocess.run(cmd, env=env, capture_output=True, timeout=45)
        assert not result.returncode, (cmd, result.stderr[-1000:])
        return result.stderr.decode('utf-8', 'replace')

    def scene(body, name):
        file = out / (name + '.svg')
        file.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                        'xmlns:xlink="http://www.w3.org/1999/xlink" '
                        'width="800" height="400" viewBox="0 0 800 400">' + body + '</svg>', encoding='utf-8')
        return file

    def pixels(file):
        return np.asarray(Image.open(file).convert('RGB'), dtype=int)

    def match(label, a, b, limit=0):
        d = np.abs(pixels(a) - pixels(b)).max(-1) > 60
        core = d.copy()
        for ax in (0, 1):
            core &= np.roll(d, 1, ax) & np.roll(d, -1, ax)
        assert core.sum() <= limit, (label, d.sum(), core.sum())
        print('PASS', label, 'differing/core', d.sum(), core.sum())

    def canvas_for(svg):
        png = svg.with_suffix('.png')
        run(args.inkscape, svg, '--export-background=white', '--export-area-page', '--export-filename=' + str(png))
        return png

    def render(pdf):
        if args.pdftoppm and pdf.suffix == '.pdf':
            base = out / (pdf.stem + '-pop')
            run(args.pdftoppm, '-r', '96', '-png', '-singlefile', pdf, base)
            yield base.with_suffix('.png')
        if args.gs:
            dest = out / (pdf.stem + '-gs.png')
            # The EPS bounding box hugs the letter. Render at the original
            # page origin so the outside edge can also be compared.
            page = ['-g800x400', '-dFIXEDMEDIA'] if pdf.suffix == '.eps' else []
            run(args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-sDEVICE=png16m', '-dTextAlphaBits=4',
                '-dGraphicsAlphaBits=4', '-r96', *page, '-sOutputFile=' + str(dest), pdf)
            yield dest

    if args.only == 'details':
        art = ('<text id="t" x="40" y="90" font-size="80" font-family="Arial" '
               'fill="#ffcc00" stroke="black" stroke-width="2.3094010768" '
               'transform="scale(1 3)" proof:even-stroke="true">Hag</text>')
        src = scene(art, 'tall')
        live = out / 'tall.pdf'
        letters = out / 'letters.pdf'
        run(args.inkscape, src, '--export-filename=' + str(live))
        run(args.inkscape, src, '--export-text-to-path', '--export-filename=' + str(letters))
        for a, b in zip(render(live), render(letters)):
            match('same miter ' + a.name, a, b, 5)
        src = scene(art.replace('stroke="black"', 'stroke="none"'), 'nostroke')
        native = out / 'nostroke.ai'
        run(args.inkscape, src, '--export-extension=org.inkscape.output.ai.native', '--export-filename=' + str(native))
        assert 'Hag' in PdfReader(native).pages[0].extract_text()
        print('PASS native save without a visible stroke')
        # The black half of the mask hides the right side of the line.
        masked = ('<defs><mask id="m" maskUnits="userSpaceOnUse" x="0" y="0" width="800" height="400">'
                  '<rect width="98" height="400" fill="white"/></mask></defs><g mask="url(#m)">' +
                  art.replace('stroke="black"', 'stroke="black" opacity=".6"') + '</g>')
        src = scene(masked, 'mask')
        png = canvas_for(src)
        pdf = out / 'mask.pdf'
        run(args.inkscape, src, '--export-filename=' + str(pdf))
        for image in [png, *render(pdf)]:
            ink = pixels(image)
            assert ink[:, 100:].min() == 255 and 95 <= ink[:, :95].min() <= 109, image
            print('PASS', image.name, 'masked translucent type')
        # Check the actual glyph positions in both PDF readers, independently
        # of their text shaping or hinting. Each row must contain painted ink.
        layout = ('<g font-size="48" font-family="Arial" stroke="black" stroke-width="4" '
                  'stroke-linejoin="round" fill="none">'
                  '<text proof:even-stroke="true" transform="scale(2 1)" x="12" y="65" '
                  'textLength="160" lengthAdjust="spacingAndGlyphs">Width</text>'
                  '<text proof:even-stroke="true" transform="scale(2 1)" x="135" y="166" '
                  'direction="rtl">&#x5e9;&#x5dc;&#x5d5;&#x5dd;</text>'
                  '<text proof:even-stroke="true" transform="scale(2 1)" x="70" y="220" '
                  'style="writing-mode:vertical-rl">Abc</text></g>')
        src = scene(layout, 'layout')
        png = canvas_for(src)
        pdf = out / 'layout.pdf'
        run(args.inkscape, src, '--export-filename=' + str(pdf))
        for top, bottom in [(0, 95), (100, 198), (200, 400)]:
            assert (pixels(png)[top:bottom, :, 1] < 128).sum() > 500
        for image in render(pdf):
            match(image.name, png, image, 8)
        return

    if args.only == 'graphics':
        for name, frame in [('turned', 'rotate(13 150 90)'), ('nested', 'translate(30 55) rotate(-8)')]:
            clip = '<path d="M20 40H120L70 130Z" transform="scale(3 1)" proof:even-stroke="true" ' \
                   'style="stroke:#000;stroke-width:12"/>'
            if name == 'nested':
                clip = '<g transform="rotate(15)"><g transform="translate(40 7)">' + clip + '</g></g>'
            clip = clip.replace('scale(3 1)', frame + ' scale(3 1)')
            src = scene('<defs><clipPath id="c">' + clip + '</clipPath></defs>'
                        '<rect width="800" height="400" fill="#d00000" clip-path="url(#c)"/>', name)
            png = canvas_for(src)
            assert (pixels(png)[:, :, 1] < 100).sum() > 10000
            pdf = src.with_suffix('.pdf')
            run(args.inkscape, src, '--export-filename=' + str(pdf))
            for image in render(pdf):
                match(image.name, png, image)

        art = '<text id="t" transform="scale(3 1)" proof:even-stroke="true" font-family="Arial" ' \
              'font-size="70" x="20" y="100" fill="#fc0" stroke="#000" stroke-width="6">Hag</text>'
        src = scene(art + '<use xlink:href="#t" y="150"/>', 'copy')
        plain = out / 'copy-plain.svg'
        run(args.inkscape, src, '--export-plain-svg', '--export-filename=' + str(plain))
        assert ElementTree.parse(plain).find('.//{http://www.w3.org/2000/svg}use') is not None
        run(args.dll_dir / 'rsvg-convert.exe', '-b', 'white', '-o', plain.with_suffix('.png'), plain)
        match('clone in plain SVG', canvas_for(src), plain.with_suffix('.png'))
        src = scene(art.replace('stroke="#000"', 'stroke="none"'), 'nostroke')
        log = run(args.inkscape, src, '--export-plain-svg', '--export-filename=' + str(plain))
        assert 'Converted' not in log and ElementTree.parse(plain).find('.//{http://www.w3.org/2000/svg}text') is not None
        print('PASS no visible stroke keeps plain type')
        for name, body in [
                ('pattern', '<defs><pattern id="p" width="9" height="8" patternUnits="userSpaceOnUse">'
                 '<rect width="9" height="8" fill="red"/></pattern></defs>' +
                 art.replace('stroke="#000"', 'stroke="url(#p)"').replace('#fc0', 'none')),
                ('overlap', art.replace('Hag', 'HH').replace('x="20"', 'x="20 21"')
                 .replace('#fc0', 'none').replace('stroke-width', 'stroke-opacity=".5" stroke-width')),
                ('one-run', art.replace('Hag', 'HH').replace('#fc0', 'none')
                 .replace('stroke-width', 'letter-spacing="-49" stroke-opacity=".5" stroke-width')),
                ('reset', art.replace('Hag', 'H<tspan stroke-opacity="1">H</tspan>').replace('#fc0', 'none')
                 .replace('stroke-width', 'stroke-opacity=".5" stroke-width'))]:
            src = scene(body, name)
            png = canvas_for(src)
            pdf = src.with_suffix('.pdf')
            run(args.inkscape, src, '--export-filename=' + str(pdf))
            for image in [png, *render(pdf)]:
                ink = pixels(image)
                assert (ink[:, :, 1] < 150).sum() > 500, image
                if name == 'pattern':
                    assert ink[:, :, 0].min() == 255, image
                elif name == 'reset':
                    assert ink[:, :195].min() >= 125 and ink[:, 220:].min() == 0, image
                else:
                    # Explicit x positions make two canvas runs. Tight
                    # tracking leaves both letters in one compound path.
                    assert abs(ink.min() - (63 if name == 'overlap' else 127)) <= 2, (image, ink.min())
                print('PASS', image.name, name)
        return

    control = scene('<g opacity=".85" transform="scale(2,1)" fill="#c50" stroke="#105780" stroke-width="3">'
                    '<text font-family="Arial" font-size="70" x="30" y="90">Ab<tspan stroke-width="5">c</tspan></text>'
                    '<rect x="30" y="140" width="120" height="90"/><path d="M30,260H150V340Z"/></g>', 'control')
    for ext in ('png', 'pdf', 'svg') if args.only == 'type' else ():
        dest = out / ('legacy.' + ext)
        run(args.inkscape, control, '--export-filename=' + str(dest), *(['--export-plain-svg'] if ext == 'svg' else []))
        if args.baseline:
            ref = args.baseline / dest.name
            if ext == 'png':
                assert np.array_equal(np.array(Image.open(dest)), np.array(Image.open(ref)))
            elif ext == 'pdf':
                # The one change since: every stroke states its miter limit (pdf-miter-limit-smoke.py).
                assert [o for o in operators(dest) if o[0] != b'M'] == [o for o in operators(ref) if o[0] != b'M']
                def content(file):
                    pdf = PdfReader(file)
                    yield pdf.pages[0].get_contents().get_data()
                    for k in range(1, pdf.trailer['/Size']):
                        obj = pdf.get_object(k)
                        if hasattr(obj, 'get') and obj.get('/Subtype') == '/Form':
                            yield b''.join(line for line in obj.get_data().splitlines(True) if not line.endswith(b' M\n'))
                assert list(content(dest)) == list(content(ref))
            else:
                assert dest.read_bytes() == ref.read_bytes()
            print('PASS unflagged', ext)

    profile = out / 'edit'
    profile.mkdir()
    env['INKSCAPE_PROFILE_DIR'] = str(profile)
    (profile / 'preferences.xml').write_text(
        '<inkscape><group id="options"><group id="transform" stroke="0"/></group></inkscape>')
    # Leave PostScript opaque to test its vector code, not a fallback raster.
    alpha = '1' if args.only == 'copies' else '.96'
    src = scene(f'<g opacity="{alpha}"><text id="words" x="14" y="185" font-family="Arial" font-size="144" '
                'fill="none" stroke="black" stroke-width="10mm" stroke-linejoin="round">I</text></g>', 'start')
    saved = out / 'saved.svg'
    run(args.inkscape, src, '--actions=select-by-id:words;object-set-attribute:transform,scale(5 1)',
        '--export-filename=' + str(saved))
    check = ElementTree.parse(saved).find(".//*[@id='words']")
    assert check is not None and check.tag.endswith('}text') and 'even-stroke' in str(check.attrib), check
    print('PASS working SVG keeps type')
    canvas = out / 'canvas.png'
    run(args.inkscape, saved, '--export-background=white', '--export-filename=' + str(canvas))
    reference = np.asarray(Image.open(canvas).convert('L'), dtype=float)

    def compare(file):
        raster = np.asarray(Image.open(file).convert('L'), dtype=float)
        # Cairo rounds the PostScript page box out to whole points.
        if file.name.startswith(('ps-', 'eps-')):
            assert all(0 <= x - y <= 2 for x, y in zip(raster.shape, reference.shape))
            raster = raster[:reference.shape[0], :reference.shape[1]]
        err = np.abs(reference - raster).sum() / (255 - reference).sum()
        assert err < .045, (file, err)
        # The vertical and horizontal bars of a hollow capital I.
        ys, xs = np.nonzero(raster < 128)
        for line in (raster[(ys.min() + ys.max()) // 2], raster[:, (xs.min() + xs.max()) // 2]):
            edges = np.where(np.diff(line < 128))[0]
            assert len(edges) == 4 and np.max(np.abs(np.diff(edges)[::2] - 960 / 25.4)) < 1.25, edges
        print('PASS', file.name, '10 mm on both axes, relative raster error', round(err, 6))

    compare(canvas)
    if args.only == 'copies':
        for ext in ['ps', 'eps', 'pdf']:
            for latex in [False, True]:
                if ext == 'pdf' and not latex:
                    continue
                file = out / (ext + ('-tex' if latex else '-base') + '.' + ext)
                log = run(args.inkscape, saved, '--export-area-page', '--export-filename=' + str(file),
                          *(['--export-latex'] if latex else []))
                if latex:
                    assert 'Converted stroked text' in log and 'words' in log, log
                for img in render(file):
                    compare(img)
        for ext in ['emf', 'wmf']:
            file = out / ('copy.' + ext)
            log = run(args.inkscape, saved, '--export-filename=' + str(file))
            assert 'Converted to paths' in log and 'words' in log and file.stat().st_size > 100, log
            print('PASS', ext, 'expanded on copy')
        return
    plain = out / 'plain.svg'
    log = run(args.inkscape, saved, '--export-plain-svg', '--export-filename=' + str(plain))
    assert 'words' in log and 'Converted to paths' in log, log
    assert 'even-stroke' not in plain.read_text(encoding='utf-8')
    assert not list(ElementTree.parse(plain).iter('{http://www.w3.org/2000/svg}text'))
    run(args.inkscape, plain, '--export-background=white', '--export-filename=' + str(out / 'plain.png'))
    compare(out / 'plain.png')
    target = out / 'protected.ai'
    target.write_bytes(b'previous')
    refusal = subprocess.run([args.inkscape, saved, '--export-extension=org.inkscape.output.ai.native',
                              '--export-filename=' + str(target)], env=env, capture_output=True, timeout=40)
    assert target.read_bytes() == b'previous' and b'words' in refusal.stderr, refusal.stderr[-800:]
    assert b'stroke caps or joins' in refusal.stderr, refusal.stderr[-800:]
    print('PASS named private refusal for round joins')
    painted = out / 'painted.svg'
    painted.write_text(saved.read_text(encoding='utf-8').replace('fill="none"', 'fill="#ffffff"'), encoding='utf-8')
    searchable = out / 'painted.pdf'
    run(args.inkscape, painted, '--export-filename=' + str(searchable))
    assert 'I' in PdfReader(searchable).pages[0].extract_text()
    assert np.allclose(pens(searchable), [[720 / 25.4] * 2], atol=.001)
    print('PASS live fill, round path stroke')
    for name in ('live', 'glyphs', 'outlined'):
        if name == 'outlined':
            (profile / 'preferences.xml').write_text('<inkscape><group id="extensions" '
                'org.inkscape.output.pdf.capypdf.strokesToPath="true"/></inkscape>')
        pdf = out / (name + '.pdf')
        run(args.inkscape, saved, '--export-filename=' + str(pdf), *(['--export-text-to-path'] if name == 'glyphs' else []))
        widths = pens(pdf)
        assert not PdfReader(pdf).pages[0].extract_text().strip(), name
        assert not any(op in (b'Tj', b'TJ') for op, _ in operators(pdf)), name
        assert bool(widths) == (name != 'outlined'), (name, widths)
        for pen in widths:
            assert max(abs(pen - 720 / 25.4)) < .001, pen
        print('PASS PDF', name, widths)
        if args.gs:
            image = pdf.with_suffix('.png')
            run(args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-sDEVICE=png16m', '-dTextAlphaBits=4',
                '-dGraphicsAlphaBits=4', '-r96', '-sOutputFile=' + str(image), pdf)
            compare(image)
        if args.pdftoppm:
            pop = out / (name + '-pop')
            run(args.pdftoppm, '-r', '96', '-png', '-singlefile', pdf, pop)
            compare(pop.with_suffix('.png'))


if __name__ == '__main__':
    main()

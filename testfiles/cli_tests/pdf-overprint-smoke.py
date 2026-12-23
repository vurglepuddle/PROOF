"""Headless, synthetic path overprint tests on ordinary PDF and native Illustrator pages."""
import argparse
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

from PIL import Image
from pypdf import PdfReader
from pypdf.generic import ContentStream


def control():
    def ink(name, tint):
        return (f'<linearGradient id="{name}{tint}" inkscape:swatch="solid" proof:ink="{name}" '
                f'proof:ink-tint="{tint}" proof:ink-alternate="device-cmyk(1 0 0 0)">'
                f'<stop stop-color="device-cmyk({tint} 0 0 0)"/></linearGradient>')

    yellow = 'device-cmyk(0 0 1 0)'
    defs = ink('SpotS', 0) + ink('SpotS', 1) + ink('SpotT', 1)
    defs += f'<rect id="original" width="44" height="44" fill="{yellow}" proof:overprint="fill"/>'
    body = '<rect id="base" width="880" height="80" fill="device-cmyk(.2 .6 0 0)"/>'
    for i, flags in enumerate(('fill', '', 'stroke', 'fill', 'fill stroke', 'fill', 'fill', 'fill', 'fill', 'fill')):
        op = f' proof:overprint="{flags}"' if flags else ''
        if i == 5:
            op += ' proof:overprint-mode="0"'
        if i in (7, 8, 9):
            body += f'<rect x="{80*i}" width="80" height="80" fill="url(#SpotS1)"/>'
        if i == 8:
            body += '<rect x="640" width="80" height="80" fill="url(#SpotT1)" proof:overprint="fill"/>'
        colour = {6: 'url(#SpotS1)', 8: 'url(#SpotS0)', 9: 'url(#SpotT1)'}.get(i, yellow)
        stroke = ' stroke="device-cmyk(0 0 0 1)" stroke-width="16"' if i in (2, 3, 4) else ''
        body += f'<rect id="r{i}" x="{80*i+18}" y="18" width="44" height="44" fill="{colour}"{stroke}{op}/>'
    body += '<use id="copy" xlink:href="#original" transform="translate(818,18)"/>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1" '
            'width="880" height="80" viewBox="0 0 880 80" proof:color-mode="CMYK">'
            f'<defs>{defs}</defs>{body}</svg>')


def states(filename):
    reader = PdfReader(filename, strict=True)
    page = reader.pages[0]
    group = page['/Group']
    assert group['/CS'] == '/DeviceCMYK' and not group['/I'].value and not group['/K'].value
    assert b'/op2' not in filename.read_bytes()

    def scan(stream, res):
        current = None
        stack = []
        for args, op in ContentStream(stream, reader).operations:
            if op == b'q':
                stack.append(current)
            elif op == b'Q':
                current = stack.pop()
            elif op == b'gs':
                gs = res['/ExtGState'][args[0]]
                if '/op' in gs or '/OP' in gs:
                    assert gs['/OP'].value == gs['/op'].value
                    current = (gs['/op'].value, int(gs['/OPM']))
            elif op == b'Do':
                form = res['/XObject'][args[0]]
                if form['/Subtype'] == '/Form':
                    yield from scan(form, form['/Resources'])
            elif op in (b'f', b'f*', b'S', b's'):
                yield current
    return list(scan(page.get_contents(), page['/Resources']))


def nested(reverse):
    def yellow(name, i, attrs='', op=True):
        flags = 'proof:overprint="fill"' if op else ''
        return (f'<rect id="{name}" x="{80*i+20}" y="20" width="40" height="40" '
                f'fill="device-cmyk(0 0 1 0)" {flags} {attrs}/>')

    def clone(name, source, offset, attrs=''):
        return f'<use id="{name}" xlink:href="#{source}" transform="translate({offset*80},0)" {attrs}/>'

    cells = [
        ('plain', yellow('plain', 0)),
        ('group', f'<g id="g1">{yellow("ingroup", 1)}</g>'),
        ('clipgroup', f'<g id="g2" clip-path="url(#c)">{yellow("inclip", 2)}</g>'),
        ('ownclip', yellow('ownclip', 3, 'clip-path="url(#c)"')),
        ('sublayer', f'<g id="sub" inkscape:groupmode="layer" inkscape:label="Sub">{yellow("insub", 4)}</g>'),
        ('src', f'<g id="src">{yellow("insrc", 5)}</g>'),
        ('copy', clone('copy', 'src', 1)),
        ('link', f'<a id="link" xlink:href="https://example.com">{yellow("inlink", 7)}</a>'),
        ('alpha', yellow('alpha', 8, 'fill-opacity=".5"')),
        ('psrc', yellow('psrc', 9)),
        ('pcopy', clone('pcopy', 'psrc', 1)),
        ('ocopy', '<use id="ocopy" xlink:href="#ord" x="880"/>'),
        ('faded', clone('faded', 'src', 7, 'opacity=".5"')),
        ('twice', clone('twice', 'copy', 7)),
        ('wrapped', '<g opacity=".5">' + clone('wrapped', 'src', 9) + '</g>'),
        ('layercopy', clone('layercopy', 'sub', 11)),
    ]
    width = len(cells) * 80
    content = ''.join(s for _, s in (reversed(cells) if reverse else cells))
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
           f'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:proof="urn:x-proof:document:1" '
           f'width="{width}" height="80" viewBox="0 0 {width} 80" proof:color-mode="CMYK">'
           f'<defs><clipPath id="c"><rect width="{width}" height="80"/></clipPath>{yellow("ord", 0, op=False)}</defs>'
           f'<g id="L1" inkscape:groupmode="layer" inkscape:label="Base">'
           f'<rect width="{width}" height="80" fill="device-cmyk(.2 .6 0 0)"/></g>'
           f'<g id="L2" inkscape:groupmode="layer" inkscape:label="Top">{content}</g></svg>')
    return svg, [name for name, _ in cells]


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'gs', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    def run(name, *cmd):
        result = subprocess.run(cmd, env=env, capture_output=True, timeout=50)
        log = result.stdout + result.stderr
        (out / (name + '.log')).write_bytes(log)
        if result.returncode:
            raise RuntimeError(log.decode('utf-8', 'replace'))
        return log

    results = []

    def check(label, ok, value):
        print('PASS' if ok else 'FAIL', label, value, flush=True)
        results.append(ok)

    svg = out / 'paths.svg'
    svg.write_text(control(), encoding='utf-8')
    on, off = (True, 1), (False, 1)
    expected = [off, on, off, off, on, on, off, on, on, (True, 0), on, off, on, off, on, on, off, on, on]
    # Six plate amounts, in C M Y K S T order. Probe the fill and both halves of each stroke.
    probes = {
        'fill': (40, '261000'), 'following ordinary': (120, '001000'),
        'stroke only outside': (174, '260100'), 'stroke only inside': (182, '001100'),
        'stroke only centre': (200, '001000'), 'fill only centre': (280, '261000'),
        'fill only stroke': (262, '000100'), 'both inside': (342, '261100'),
        'mode zero': (440, '001000'), 'spot over process': (520, '260010'),
        'process over spot': (600, '001010'), 'named zero': (680, '000001'),
        'omitted spot': (760, '000011'), 'clone': (840, '261000'),
    }
    for kind in ('pdf', 'ai'):
        target = out / ('paths.' + kind)
        extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
        log = run(kind, args.inkscape, svg, f'--export-filename={target}', *extra)
        check(kind + ' no unsupported operation', b'left off' not in log, log[-250:])
        actual = states(target)
        check(kind + ' states at paint operators', actual == expected, actual)
        run(kind + '-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
            '-r96', f'-sOutputFile={out / kind}.tif', target)
        plates = []
        for name in ('Cyan', 'Magenta', 'Yellow', 'Black', 'SpotS', 'SpotT'):
            with Image.open(out / f'{kind}({name}).tif') as im:
                plates.append(im.convert('L'))
        for name, (x, code) in probes.items():
            actual = [round(1 - im.getpixel((x, 40))/255, 4) for im in plates]
            want = [{'0': 0, '1': 1, '2': .2, '6': .6}[c] for c in code]
            check(kind + ' ' + name, all(abs(a - b) <= 1/255 for a, b in zip(actual, want)), actual)

    reopened = out / 'reopened.svg'
    log = run('reopen', args.inkscape, target, f'--export-filename={reopened}')
    flags = [e.get('{urn:x-proof:document:1}overprint') for e in ET.parse(reopened).iter()]
    check('native path flags', b'opens from its PDF page' not in log and flags.count('fill') == 9
          and flags.count('stroke') == 1 and flags.count('fill stroke') == 1, [f for f in flags if f])

    # Unknown operations must reach the summary with their carrier and fallback.
    extra = out / 'unsupported.svg'
    profile = Path(__file__).resolve().parents[1] / 'data' / 'colors' / 'default_cmyk.icc'
    head = control().split('<rect id="base"')[0].replace(
        '><defs>', f' proof:color-profile="Press"><defs><color-profile name="Press" xlink:href="{profile.as_uri()}"/>')
    extra.write_text(head +
                     '<rect width="880" height="80" fill="device-cmyk(.2 .6 0 0)"/>'
                     '<rect id="rgb" width="40" height="40" fill="red" proof:overprint="fill"/>'
                     '<rect id="icc" x="40" width="40" height="40" '
                     'fill="#ffff00 icc-color(Press, 0, 0, 1, 0)" proof:overprint="fill"/>'
                     '<g opacity=".5"><rect id="isolated" x="80" width="40" height="40" '
                     'fill="device-cmyk(0 0 1 0)" proof:overprint="fill"/></g>'
                     '<text x="200" y="40" style="font-family:Arial"><tspan id="span" proof:overprint="fill">A</tspan></text>'
                     '<use id="offset" xlink:href="#original" x="818" y="18"/></svg>', encoding='utf-8')
    pdf = extra.with_suffix('.pdf')
    log = run('unsupported', args.inkscape, extra, f'--export-filename={pdf}')
    for name, reason in [('rgb', 'direct device CMYK'), ('icc', 'direct device CMYK'),
                         ('isolated', 'group'), ('span', 'flat paths')]:
        check('reported ' + name, any(f'[{name}]' in line and reason in line and 'left off' in line
                                      for line in log.decode('utf-8', 'replace').splitlines()), reason)
    check('fallback states', states(pdf) == [off, off, off, off, on], states(pdf))
    run('offset-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
        '-r96', f'-sOutputFile={out / "offset.tif"}', pdf)
    with Image.open(out / 'offset(Yellow).tif') as yellow:
        check('clone x and y placement', yellow.convert('L').getpixel((840, 40)) == 0, (840, 40))
    with Image.open(out / 'offset(Cyan).tif') as cyan:
        channel = cyan.convert('L')
        check('device declaration through an assigned profile', channel.getpixel((840, 40)) ==
              channel.getpixel((800, 40)) < 255, channel.getpixel((840, 40)))
    for order in ('front', 'behind'):
        source, cells = nested(order == 'behind')
        path = out / (order + '.svg')
        path.write_text(source, encoding='utf-8')
        for kind in ('pdf', 'ai'):
            prefix = order + '-' + kind
            target = out / (prefix + '.' + kind)
            extra = ['--export-extension=org.inkscape.output.ai.native'] if kind == 'ai' else []
            log = run(prefix, args.inkscape, path, f'--export-filename={target}', *extra)
            warnings = [line for line in log.decode('utf-8', 'replace').splitlines() if 'left off' in line]
            refused = {'faded', 'wrapped'}
            check(prefix + ' exact warning set', len(warnings) == 2 and all(
                any(f'[{name}]' in line and 'group' in line for line in warnings) for name in refused), warnings)
            run(prefix + '-plates', args.gs, '-q', '-dBATCH', '-dNOPAUSE', '-dSAFER', '-sDEVICE=tiffsep',
                '-r96', f'-sOutputFile={out / prefix}.tif', target)
            plates = []
            for ink in ('Cyan', 'Magenta', 'Yellow', 'Black'):
                with Image.open(out / f'{prefix}({ink}).tif') as im:
                    plates.append(im.convert('L'))
            for i, name in enumerate(cells):
                want = {'alpha': [20, 60, 50, 0], 'ocopy': [0, 0, 100, 0]}.get(name, [20, 60, 100, 0])
                if name in refused:
                    want = [10, 30, 50, 0]
                got = [round(100 * (1 - im.getpixel((80*i+40, 40))/255)) for im in plates]
                reported = any(f'[{name}]' in line for line in warnings)
                check(prefix + ' ' + name, got == want and reported == (name in refused), (got, reported))
    print(f'{sum(results)}/{len(results)} checks passed.')
    raise SystemExit(0 if all(results) else 1)


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""Reopen solid Separation operands independently of the PDF writer and the RGB preview."""
import argparse
import math
import os
from pathlib import Path
import re
import subprocess
from xml.etree import ElementTree as ET

from pypdf import PdfWriter
from pypdf.generic import (ArrayObject, DecodedStreamObject, DictionaryObject as Dict,
                           NameObject as N, NumberObject)


def original(path, case):
    writer = PdfWriter()
    page = writer.add_blank_page(320, 24)

    def numbers(*values):
        return ArrayObject(NumberObject(value) for value in values)

    def spot(name):
        function = Dict({N('/FunctionType'): NumberObject(2), N('/Domain'): numbers(0, 1),
                         N('/C0'): numbers(0, 0, 0, 0), N('/C1'): numbers(0, 1, 1, 0), N('/N'): NumberObject(1)})
        return ArrayObject([N('/Separation'), N('/' + name), N('/DeviceCMYK'), function])

    def stream(content):
        result = DecodedStreamObject()
        result.set_data(content.encode('ascii'))
        return result

    def form(name, content):
        result = stream(content)
        result.update({N('/Type'): N('/XObject'), N('/Subtype'): N('/Form'), N('/BBox'): numbers(0, 0, 320, 24),
                       N('/Resources'): Dict({N('/ColorSpace'): Dict({N('/P'): spot(name)})})})
        return writer._add_object(result)

    if case == 'forms':
        # Two unrelated resource dictionaries at the same nesting depth.
        forms = Dict({N('/A'): form('First', '/P cs .25 scn 2 2 16 16 re f'),
                      N('/B'): form('Second', '/P cs .75 scn 22 2 16 16 re f')})
        content = '/A Do /B Do'
        expected = [(('First', .25), None), (('Second', .75), None)]
    else:
        # Inherit both paints into the Form. Change only the fill using its local /P.
        forms = Dict({N('/F'): form('Other', '102 2 16 16 re B /P cs .999997 scn 122 2 16 16 re B')})
        content = """
            /P cs .999999 scn /P CS .999998 SCN 2 2 16 16 re B
            q .000001 sc .000002 SC 22 2 16 16 re B
            q .300001 scn .3 SCN 42 2 16 16 re B
            Q 62 2 16 16 re B
            Q 82 2 16 16 re B
            /F Do 142 2 16 16 re B
            /P cs 162 2 16 16 re B
            /P CS 182 2 16 16 re B
            0 1 0 rg .000002 SCN 202 2 16 16 re B
            /P cs .3 sc 1 0 0 RG 222 2 16 16 re B
            /P CS .999999 SC .000001 scn 242 2 16 16 re B
            /Blank cs .999999 scn 262 2 16 16 re B
        """

        def ink(value):
            return 'Tint', value

        outer = ink(.999999), ink(.999998)
        inner = ink(.000001), ink(.000002)
        expected = [outer, inner, (ink(.300001), ink(.3)), inner, outer, outer,
                    (('Other', .999997), ink(.999998)), outer, (ink(1), ink(.999998)),
                    (ink(1), ink(1)), (None, ink(.000002)), (ink(.3), None),
                    (ink(.000001), ink(.999999)), (None, ink(.999999))]
    page[N('/Resources')] = Dict({N('/XObject'): forms,
                                 N('/ColorSpace'): Dict({N('/P'): spot('Tint'), N('/Blank'): spot('None')})})
    page[N('/Contents')] = writer._add_object(stream(content))
    writer.write(path)
    return expected


def verify(path, expected):
    svg = '{http://www.w3.org/2000/svg}'
    proof = '{urn:x-proof:document:1}'
    root = ET.parse(path).getroot()
    swatches = {node.get('id'): (node.get(proof + 'ink'), float(node.get(proof + 'ink-tint', '1')))
                for node in root.iter(svg + 'linearGradient') if node.get(proof + 'ink')}
    assert not list(root.iter(svg + 'image')), path
    assert len(swatches) == len({paint for row in expected for paint in row if paint}), (path, swatches)
    # A writer may separate the fill and stroke into consecutive drawing operators.
    # Check the ordered named inks on each independently, outside the clip definitions.
    paths = [node for group in root if group.tag != svg + 'defs' for node in group.iter(svg + 'path')]
    styles = [dict(item.split(':', 1) for item in node.get('style', '').split(';') if ':' in item)
              for node in paths]
    if path.name == 'opened.svg':
        assert len(paths) == len(expected), (path, len(paths))
        if path.parent.name == 'tints':
            assert (styles[10]['fill'], styles[11]['stroke'], styles[13]['fill']) == ('#00ff00', '#ff0000', 'none')
    for index, paint in enumerate(('fill', 'stroke')):
        wanted = [row[index] for row in expected if row[index]]
        observed = []
        for style in styles:
            link = re.fullmatch(r'url\(#([^)]+)\)', style.get(paint, ''))
            if link:
                observed.append(swatches[link[1]])
        assert len(observed) == len(wanted), (path, paint, observed, wanted)
        for i, ((name, value), (ink, tint)) in enumerate(zip(observed, wanted)):
            assert name == ink and math.isclose(value, tint, rel_tol=0, abs_tol=1e-12), (
                path, paint, i, (name, value), (ink, tint))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + arg, type=Path, required=True)
    parser.add_argument('--only', choices=('tints', 'forms'))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        folder = out / key.lower()
        folder.mkdir()
        env[key] = str(folder)

    for case in ([args.only] if args.only else ('tints', 'forms')):
        cwd = out / case
        cwd.mkdir()
        expected = original(cwd / 'source.pdf', case)
        for source, target in [('source.pdf', 'opened.svg'), ('opened.svg', 'again.pdf'), ('again.pdf', 'again.svg')]:
            result = subprocess.run([args.inkscape.resolve(), source, '--export-filename=' + target], cwd=cwd,
                                    env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
            log = result.stdout + result.stderr
            (cwd / (target + '.log')).write_bytes(log)
            assert result.returncode == 0 and b'Error [' not in log, (case, target, log[-600:])
            if target.endswith('.svg'):
                verify(cwd / target, expected)
        print('PASS PDF solid ink', case, flush=True)


if __name__ == '__main__':
    main()

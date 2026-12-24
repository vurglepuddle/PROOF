# SPDX-License-Identifier: GPL-2.0-or-later
"""An opened PDF keeps the press it was made for: its CMYK output intent becomes the document's profile."""
import argparse
import base64
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import ImageCms
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject, DecodedStreamObject, DictionaryObject, NameObject, NumberObject,
                           TextStringObject)

DATA = Path(__file__).resolve().parents[1] / 'data/colors'
BOX = b' 20 20 100 100 re f '
RED = b'0 1 1 0 k' + BOX


def renamed(data, description):
    """The same profile under another description, so that a test can tell them apart. Same length only."""
    old = ImageCms.getProfileDescription(ImageCms.getOpenProfile(str(DATA / 'default_cmyk.icc'))).strip()
    new = description.ljust(len(old))[:len(old)]
    for coding in ('ascii', 'utf-16-be'):
        data = data.replace(old.encode(coding), new.encode(coding))
    return data


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)

    press = (DATA / 'default_cmyk.icc').read_bytes()
    other = renamed(press, 'Another press')
    assert other != press
    # The same description with other contents: the profile's own creation date, bytes 24 to 35.
    twin = press[:24] + bytes([7, 208, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5]) + press[36:]
    srgb = ImageCms.ImageCmsProfile(ImageCms.createProfile('sRGB')).tobytes()
    broken = b'not a profile' * 20

    X = lambda data: ('GTS_PDFX', data, 4)
    A = lambda data: ('GTS_PDFA1', data, 3)

    def make(name, contents, intents=(), tagged=None, page_intents=None, picture=None):
        w = PdfWriter()

        def stream(data, **keys):
            s = DecodedStreamObject()
            s.set_data(data)
            for key, value in keys.items():
                s[NameObject('/' + key)] = value
            return w._add_object(s)

        def array(items):
            result = ArrayObject()
            for kind, data, n in items:
                d = DictionaryObject({NameObject('/Type'): NameObject('/OutputIntent'), NameObject('/S'): NameObject('/' + kind),
                                      NameObject('/OutputConditionIdentifier'): TextStringObject('Custom')})
                if data:
                    d[NameObject('/DestOutputProfile')] = stream(data, N=NumberObject(n))
                result.append(w._add_object(d))
            return result

        for i, content in enumerate(contents if isinstance(contents, list) else [contents]):
            page = w.add_blank_page(300, 200)
            page[NameObject('/Contents')] = stream(content)
            resources = DictionaryObject()
            if tagged:
                resources[NameObject('/ColorSpace')] = DictionaryObject({NameObject('/CS0'): ArrayObject(
                    [NameObject('/ICCBased'), stream(tagged, N=NumberObject(4))])})
            if picture:
                resources[NameObject('/XObject')] = DictionaryObject({NameObject('/Im0'): stream(
                    bytes([0, 255, 255, 0] * 4), Type=NameObject('/XObject'), Subtype=NameObject('/Image'),
                    Width=NumberObject(2), Height=NumberObject(2), BitsPerComponent=NumberObject(8),
                    ColorSpace=NameObject(picture))})
            page[NameObject('/Resources')] = resources
            if page_intents:
                page[NameObject('/OutputIntents')] = array([page_intents[i]])
        if intents:
            w._root_object[NameObject('/OutputIntents')] = array(intents)
        w.write(out / (name + '.pdf'))

    tagged_box = b'/CS0 cs 0 1 1 0 sc' + BOX + b'0 1 0 0 k 150 20 100 100 re f'
    # name: (what make() takes, the mode, the assigned profile's bytes, the first paint's numbers, options)
    cases = {
        'one': (dict(contents=RED, intents=[X(press)]), 'CMYK', press, '0, 1, 1, 0', ()),
        'black only': (dict(contents=b'0 g' + BOX, intents=[X(press)]), 'CMYK', press, None, ()),
        'after sRGB': (dict(contents=RED, intents=[A(srgb), X(press)]), 'CMYK', press, '0, 1, 1, 0', ()),
        'PDF/X first': (dict(contents=RED, intents=[('Custom', other, 4), X(press)]), 'CMYK', press, '0, 1, 1, 0', ()),
        'object of another press': (dict(contents=tagged_box, intents=[X(press)], tagged=other), 'CMYK', press, '0, 1, 1, 0', ()),
        'object with a twin': (dict(contents=tagged_box, intents=[X(press)], tagged=twin), 'CMYK', press, '0, 1, 1, 0', ()),
        'object of the same press': (dict(contents=tagged_box, intents=[X(press)], tagged=press), 'CMYK', press, '0, 1, 1, 0', ()),
        'broken, then good': (dict(contents=RED, intents=[X(broken), X(press)]), 'CMYK', press, '0, 1, 1, 0', ()),
        'only a name': (dict(contents=RED, intents=[X(None)]), 'CMYK', None, '0, 1, 1, 0', ()),
        'none': (dict(contents=RED), 'CMYK', None, '0, 1, 1, 0', ()),
        'RGB paint': (dict(contents=b'1 0 0 rg' + BOX, intents=[X(press)]), 'RGB', None, None, ()),
        'RGB intent, CMYK paint': (dict(contents=RED, intents=[A(srgb)]), 'CMYK', None, '0, 1, 1, 0', ()),
        'CMYK picture': (dict(contents=b'200 0 0 100 20 20 cm /Im0 Do', intents=[X(press)], picture='/DeviceCMYK'), 'CMYK', press, None, ()),
        'RGB picture': (dict(contents=b'200 0 0 100 20 20 cm /Im0 Do', intents=[X(press)], picture='/DeviceRGB'), 'RGB', None, None, ()),
        'page of its own': (dict(contents=[RED, RED], intents=[X(press)], page_intents=[X(other), X(press)]), 'CMYK', other, '0, 1, 1, 0',
                            ('--pages=1',)),
        'pages that disagree': (dict(contents=[RED, RED], intents=[X(press)], page_intents=[X(other), X(press)]), 'CMYK', press, '0, 1, 1, 0',
                                ('--pages=1,2',)),
        'converted to sRGB': (dict(contents=RED, intents=[X(press)]), 'RGB', None, None, ('--pdf-convert-colors',)),
    }

    def check(item):
        name, (spec, mode, profile, numbers, options) = item
        stem = re.sub('[^a-zA-Z]+', '-', name)
        make(stem, **spec)
        env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / ('profile-' + stem)),
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])

        def run(*command):
            r = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            if r.returncode:
                raise AssertionError(r.stderr.decode('utf-8', 'replace')[-600:])
            return r.stderr.decode('utf-8', 'replace')

        svg, again = out / (stem + '.svg'), out / (stem + '-again.pdf')
        said = run(args.inkscape, out / (stem + '.pdf'), *options, f'--export-filename={svg}')
        text = svg.read_text(encoding='utf-8')
        root = dict(re.findall(r'proof:color-(mode|profile)="([^"]*)"', text))
        assert root.get('mode') == mode, root
        held = {}
        for tag in re.findall(r'<color-profile[^>]*>', text):
            held[re.search(r'[ \n]name="([^"]*)"', tag)[1]] = base64.b64decode(re.search(r'base64,([^"]*)"', tag)[1])
        if profile:
            assert held[root['profile']] == profile, ('another profile', root, list(held))
            assert list(held.values()).count(profile) == 1, list(held)
        else:
            assert press not in held.values() and other not in held.values(), list(held)
        assert len(set(held.values())) == len(held), ('attached twice', list(held))
        if spec.get('tagged') and spec['tagged'] != press:
            # The object keeps its own press under a name of its own.
            assert len(held) == 2 and 'icc-color(' in text, list(held)
        assert ('different presses' in said) == (name == 'pages that disagree'), said[-300:]
        assert ("can't be read" in said) == name.startswith('broken'), said[-300:]
        run(args.inkscape, svg, f'--export-filename={again}')
        pdf = PdfReader(again)
        intents = pdf.trailer['/Root'].get('/OutputIntents', [])
        if profile:
            assert intents[0].get_object()['/DestOutputProfile'].get_object().get_data() == profile
        if numbers:
            assert numbers in text or numbers.replace(', ', ' ') in text, 'the numbers changed in the document'
            if not spec.get('tagged') or spec['tagged'] == press:
                written = b''.join(form.get_object().get_data() for form in forms(pdf.pages[0]))
                assert re.search(rb'(^|\s)0(\.0+)? 1(\.0+)? 1(\.0+)? 0(\.0+)? k\s', written), 'the numbers changed in the PDF'
        return name

    def forms(node):
        yield from [node['/Contents']] if '/Contents' in node else []
        for form in node.get('/Resources', {}).get('/XObject', {}).values():
            form = form.get_object()
            if form.get('/Subtype') == '/Form':
                yield form
                yield from forms(form)

    failed = 0
    with ThreadPoolExecutor(4) as pool:
        jobs = {name: pool.submit(check, (name, case)) for name, case in cases.items()}
        for name, job in jobs.items():
            try:
                job.result()
                print('PASS', name)
            except Exception as error:
                failed += 1
                print('FAIL', name, type(error).__name__, str(error)[:500])
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()

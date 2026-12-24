# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the final catalog, including incremental placement and native save."""
import argparse
import os
from pathlib import Path
import subprocess

from PIL import ImageCms
from pypdf import PdfReader


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(out / 'profile'),
               INKSCAPE_DATADIR=str(args.data_dir.resolve()), PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        (out / key).mkdir()
        env[key] = str(out / key)

    press = Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc'
    data = press.read_bytes()
    description = ImageCms.getProfileDescription(ImageCms.getOpenProfile(str(press))).strip()
    art = '<rect id="target" width="100" height="80" fill="device-cmyk(0 0 0 1)"/>'
    pages = ('<sodipodi:namedview><inkscape:page x="0" y="0" width="100" height="80"/>'
             '<inkscape:page x="100" y="0" width="100" height="80"/></sodipodi:namedview>')

    def export(tag, mode='CMYK', profile=press, version='1.7', body=art, count=1, refuse=False):
        native = version == 'ai'
        assign = ' proof:color-profile="Press"' if profile else ''
        defs = f'<defs><color-profile name="Press" xlink:href="{profile.as_uri()}"/></defs>' if profile else ''
        svg = out / (tag + '.svg')
        svg.write_text('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
                       'xmlns:proof="urn:x-proof:document:1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
                       'xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" '
                       f'width="100" height="80" proof:color-mode="{mode}"{assign}>{defs}'
                       f'{pages if count == 2 else ""}{body}</svg>', encoding='utf-8')
        target = svg.with_suffix('.ai' if native else '.pdf')
        option = '--export-extension=org.inkscape.output.ai.native' if native else '--export-pdf-version=' + version
        config = env.copy()
        if refuse:
            target.write_bytes(b'original file')
            config['PROOF_TEST_PDF_FAILURE'] = 'object:target'
        result = subprocess.run([args.inkscape, svg, f'--export-filename={target}', option],
                                env=config, capture_output=True, timeout=45)
        msg = (result.stdout + result.stderr).decode('utf-8', 'replace')
        (out / (tag + '.log')).write_text(msg, encoding='utf-8')
        if refuse:
            assert result.returncode and target.read_bytes() == b'original file' and 'injected' in msg, msg[-800:]
            print('PASS', tag)
            return
        assert result.returncode == 0, msg[-800:]
        pdf = PdfReader(target, strict=True)
        assert pdf.pdf_header == '%PDF-' + ('1.7' if native else version), pdf.pdf_header
        assert len(pdf.pages) == count
        catalog = pdf.trailer['/Root']
        assert '/GTS_PDFXVersion' not in (pdf.metadata or {}) and b'pdfxid:' not in target.read_bytes()
        if mode == 'CMYK' and profile == press:
            assert len(catalog['/OutputIntents']) == 1
            intent = catalog['/OutputIntents'][0].get_object()
            assert intent['/Type'] == '/OutputIntent' and intent['/S'] == '/GTS_PDFX'
            assert intent['/OutputConditionIdentifier'] == 'Custom' and '/RegistryName' not in intent
            assert intent['/Info'] == description == intent['/OutputCondition']
            dest = intent['/DestOutputProfile']
            assert dest['/N'] == 4 and dest.get_data() == data
            assert 'No press is specified' not in msg
            for page in pdf.pages:
                assert page['/Group']['/CS'] == '/DeviceCMYK'
                if native:
                    assert '/Illustrator' in page['/PieceInfo']
                    cs = page['/Resources']['/ColorSpace']['/CSDocument']
                    assert cs[0] == '/ICCBased' and cs[1].idnum == dest.indirect_reference.idnum
        else:
            assert '/OutputIntents' not in catalog
            assert msg.count('No press is specified') == int(mode == 'CMYK'), msg[-500:]
        print('PASS', tag, flush=True)
        return target

    placed = export('ordinary')
    export('modern', version='2.0')
    export('native', version='ai', count=2)
    export('untagged', profile=None)
    export('wrong-space', profile=press.with_name('display.icc'))
    export('untagged-native', profile=None, version='ai')
    export('rgb', mode='RGB', profile=None, body='<rect width="80" height="60" fill="red"/>')
    placed_out = export('placed', mode='RGB', profile=None,
                        body=f'<image width="100" height="80" xlink:href="{placed.as_uri()}"/>')
    assert placed_out.read_bytes().count(b'startxref') >= 2
    export('refusal', version='ai', refuse=True)


if __name__ == '__main__':
    main()

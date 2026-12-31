# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the read-only print inventory on small synthetic SVGs, one editor at a time."""
import argparse
import base64
from collections import Counter
import io
import json
import math
import os
from pathlib import Path
import subprocess

from PIL import Image


def document(body):
    return f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
      xmlns:proof="urn:x-proof:document:1" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
      xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
      width="200" height="100" viewBox="0 0 200 100" proof:color-mode="CMYK">
      {body}
    </svg>'''


def picture():
    data = io.BytesIO()
    Image.new('RGB', (25, 25), (17, 88, 175)).save(data, 'PNG')
    return 'data:image/png;base64,' + base64.b64encode(data.getvalue()).decode('ascii')


def validate(report):
    assert report['version'] == 1 and report['destination'] == 'print' and report['scope'] == 'document-source'
    assert report['clean'] is False and report['truncated'] is False
    counts = Counter(item['severity'] for item in report['findings'])
    for label, key in [('problem', 'problems'), ('warning', 'warnings'), ('not-checked', 'not_checked')]:
        assert report['counts'][key] == counts[label], report
    for item in report['findings']:
        assert item['severity'] in ('problem', 'warning', 'not-checked')
        assert item['message'] and 0 <= item['page'] <= len(report['pages']), item
        assert isinstance(item['object'], str) and isinstance(item['source'], str), item
        if 'measurement' in item:
            values = item['measurement']
            assert all(math.isfinite(values[k]) for k in ('low', 'high', 'limit')), item
            assert values['low'] <= values['high'], item


def findings(report, rule):
    return [item for item in report['findings'] if item['rule'] == rule]


def resolution(report, expected):
    results = findings(report, 'low-resolution')
    assert len(results) == len(expected), results
    assert {f['object'] for f in results} == set(expected), results
    for item in results:
        source, low, high = expected[item['object']]
        assert item['source'] == source and item['page'] == 1 and item['severity'] == 'warning', item
        measured = item['measurement']
        assert measured['limit'] == 150 and math.isclose(measured['low'], low) and math.isclose(measured['high'], high), item


def scale(run):
    # 25 samples over 16 CSS pixels give exactly 150 ppi. Each instance has
    # a distinct selectable ID, including the picture inside the symbol.
    png = picture()
    src = document(f'''
        <defs>
          <image id="tile" width="16" height="16" xlink:href="{png}"/>
          <symbol id="badge" viewBox="0 0 16 16">
            <image id="inside" width="16" height="16" xlink:href="{png}"/>
          </symbol>
        </defs>
        <image id="direct" x="4" y="5" width="16" height="8" preserveAspectRatio="none" xlink:href="{png}"/>
        <use id="small" xlink:href="#tile" transform="translate(26 5) scale(.5)"/>
        <use id="large" xlink:href="#tile" transform="translate(44 5) scale(2)"/>
        <use id="instance" xlink:href="#badge" x="90" y="5" width="64" height="64"/>
    ''')
    base, = run('actual', [src], '--preflight-ppi=150')
    assert base['output_scale'] == 1 and base['advisory']['minimum_ppi'] == 150
    assert base['counts']['pictures'] == 4, base
    resolution(base, {'large': ('tile', 75, 75), 'instance': ('inside', 37.5, 37.5)})
    twice, = run('twice', [src], '--preflight-scale=2', '--preflight-ppi=150')
    assert twice['output_scale'] == 2
    resolution(twice, {'direct': ('direct', 75, 150), 'large': ('tile', 37.5, 37.5),
                       'instance': ('inside', 18.75, 18.75)})


def paint(run):
    src = document('''
        <defs>
          <linearGradient id="plate" inkscape:swatch="solid" proof:ink="Bleu été"
                          proof:ink-alternate="#1158af" proof:ink-tint="1">
            <stop offset="0" stop-color="#1158af"/>
          </linearGradient>
        </defs>
        <rect id="été-цвет" x="10" y="10" width="20" height="20" fill="#1158af"/>
        <rect id="process" x="40" y="10" width="20" height="20" fill="device-cmyk(1 .1 0 0)"/>
        <rect id="ink" x="70" y="10" width="20" height="20" fill="url(#plate)"/>
        <rect id="edge" x="100" y="10" width="20" height="20" fill="none" stroke="#1158af" stroke-width="2"/>
        <text id="label" x="10" y="70" font-family="sans-serif" font-size="14"
              fill="device-cmyk(0 0 0 1)" opacity=".8" style="mix-blend-mode:multiply">A<tspan id="part" opacity=".5">B</tspan>
          <tspan fill-opacity=".5">C</tspan><tspan opacity="0">D</tspan></text>
        <text id="faded" x="100" y="70" font-family="sans-serif" font-size="14"
              fill="device-cmyk(0 0 0 1)"><tspan opacity=".5">E<tspan opacity=".5">F</tspan></tspan></text>
    ''')
    report, = run('colours', [src])
    assert [item['object'] for item in findings(report, 'rgb-fill')] == ['été-цвет'], report
    assert [item['object'] for item in findings(report, 'rgb-stroke')] == ['edge'], report
    assert report['counts']['spot_paints'] == 1 and not findings(report, 'paint-unknown'), report
    assert [(f['object'], f['source'], f['page'], f['severity']) for f in findings(report, 'text-span-opacity')] == [
        ('label', 'part', 1, 'not-checked')], report
    assert report['spot_inks'] == [{'name': 'Bleu été', 'pages': [1], 'unplaced': False}], report
    assert not report['spot_inks_truncated'], report

    # A difference to review on reopening editable artwork is advisory,
    # even under --preflight-strict. Explicit isolation agrees in both apps.
    blends = document('''
        <defs>
          <g id="faded" opacity=".5">
            <rect width="40" height="40" fill="device-cmyk(0 1 0 0)" style="mix-blend-mode:multiply"/>
          </g>
        </defs>
        <rect width="180" height="60" fill="device-cmyk(1 0 0 0)"/>
        <use id="copy" xlink:href="#faded" x="10"/>
        <g id="isolated" opacity=".5" style="isolation:isolate">
          <rect x="80" width="40" height="40" fill="device-cmyk(0 1 0 0)" style="mix-blend-mode:multiply"/>
        </g>
    ''')
    report, = run('group-blend', [blends], '--preflight-strict')
    assert [(f['object'], f['source'], f['page'], f['severity']) for f in findings(report, 'group-blend-isolation')] == [
        ('copy', 'faded', 1, 'warning')], report


def shifted(run):
    # A shifted root viewBox contributes translation as well as scale to items.
    def source(views, shapes):
        return document(f'<defs>{views}</defs>{shapes}').replace(
            'width="200" height="100" viewBox="0 0 200 100"',
            'width="96" height="64" viewBox="144 -80 48 32"')

    front = '<view id="front" viewBox="144 -80 48 32"/>'
    back = '<view id="back" viewBox="204 -80 48 32" inkscape:bleed="0 0 0 4"/>'
    edge = '<rect id="edge" x="142" y="-72" width="10" height="16" fill="#26a"/>'
    other = '''<rect id="band" x="201" y="-73" width="1" height="6" fill="#26a"/>
        <g transform="translate(204 -80)">
          <rect id="inside" x="4" y="8" width="12" height="16" fill="#26a"/>
        </g>
        <rect id="decoy" x="352" y="-155" width="8" height="5" fill="red"/>'''
    all_pages = source(front + back, edge + other)
    multi, single, bare = run('shifted', [all_pages, source(front, edge), source('', edge)])
    for report in (single, bare):
        assert [(f['page'], f['object']) for f in findings(report, 'fill-crosses-trim')] == [(1, 'edge')], report

    def fills(report):
        return sorted((f['page'], f['object']) for f in findings(report, 'rgb-fill'))

    assert fills(multi) == [(1, 'edge'), (2, 'band'), (2, 'inside')], multi
    trimmed, = run('shifted-trim', [all_pages], '--preflight-trim-only')
    assert fills(trimmed) == [(1, 'edge'), (2, 'inside')], trimmed


def pages(run):
    src = document('''
        <defs>
          <view id="front" viewBox="0 0 200 100"/>
          <view id="back" viewBox="240 0 80 100" inkscape:bleed="3"/>
        </defs>
        <rect id="front-edge" x="-2" y="10" width="16" height="20" fill="#ff0000"/>
        <rect id="back-edge" x="238" y="10" width="16" height="20" fill="#ff0000"/>
        <rect id="outside" x="330" y="10" width="20" height="20" fill="#ff0000"/>
        <g display="none"><rect id="hidden" x="-4" y="60" width="20" height="10" fill="#ff0000"/></g>
        <rect id="invisible" x="24" y="10" width="18" height="12" visibility="hidden" fill="#ff0000"/>
    ''')
    report, = run('edges', [src])
    assert [page['bleed'] for page in report['pages']] == [False, True], report
    assert [(f['page'], f['object']) for f in findings(report, 'check-bleed')] == [(1, 'front-edge')], report
    assert sorted((f['page'], f['object']) for f in findings(report, 'rgb-fill')) == [(1, 'front-edge'), (2, 'back-edge')], report
    assert all(f['object'] not in ('outside', 'hidden', 'invisible') for f in report['findings']), report
    trimmed, = run('trimmed', [src], '--preflight-trim-only')
    assert not trimmed['include_page_bleed'] and trimmed['pages'][1]['bleed']
    assert not trimmed['pages'][1]['bleed_included']
    assert [(f['page'], f['object']) for f in findings(trimmed, 'bleed-omitted')] == [(2, 'back-edge')], trimmed
    assert len(findings(trimmed, 'check-bleed')) == 1


def edge_bleed(run):
    solid = document('''
        <defs><view id="page" viewBox="0 0 200 100" inkscape:bleed="0 4 4 4"/></defs>
        <rect id="top" x="30" y="-2" width="20" height="10" fill="device-cmyk(1 0 0 0)"/>
    ''')
    # Left of x=0 the sheared fill is entirely above the page. Only the
    # protected top edge has a solid crossing, so left stays a question.
    tilted = document('''
        <defs><view id="page" viewBox="0 0 200 100" inkscape:bleed="10 4 4 0"/></defs>
        <rect id="tilted" width="16" height="16" transform="matrix(1 0 1 1 -6 -8)" fill="device-cmyk(1 0 0 0)"/>
    ''')
    # Each artboard has a different uncovered edge. A multi-page document
    # still gets bounds questions even for its topmost solid rectangle.
    pair = document('''
        <defs>
          <view id="front" viewBox="0 0 200 100" inkscape:bleed="3 3 0 3"/>
          <view id="back" viewBox="240 0 80 100" inkscape:bleed="3 0 3 3"/>
        </defs>
        <rect id="covered" x="198" y="20" width="4" height="10" fill="device-cmyk(1 0 0 0)"/>
        <rect id="front-edge" x="40" y="98" width="10" height="4" fill="device-cmyk(1 0 0 0)"/>
        <rect id="back-edge" x="318" y="20" width="4" height="10" fill="device-cmyk(1 0 0 0)"/>
    ''')
    reports = run('edge-bleed', [solid, tilted, pair])
    expected = [
        [(1, 'top', 'fill-crosses-unbled-edge', 'top')],
        [(1, 'tilted', 'check-unbled-edge', 'left')],
        [(1, 'front-edge', 'check-unbled-edge', 'bottom'), (2, 'back-edge', 'check-unbled-edge', 'right')],
    ]
    for report, rows in zip(reports, expected):
        assert len(report['pages']) == len(rows) and all(p['bleed_included'] for p in report['pages']), report
        assert sorted((f['page'], f['object'], f['rule'], f.get('edge')) for f in report['findings']) == rows, report


def links(run):
    src = document(f'''<image id="lost" xlink:href="never-created.png" x="12" y="14" width="40" height="40"
                              proof:link-preview="{picture()}"/>''')
    good = document('<rect id="safe" x="8" y="8" width="50" height="30" fill="device-cmyk(0 0 0 1)"/>')
    # More than one input in a process must still give one independent line per document.
    normal = run('advisory', [src, good])
    ok, missing = sorted(normal, key=lambda report: report['counts']['problems'])
    assert ok['counts']['problems'] == 0 and ok['counts']['pictures'] == 0, ok
    strict, after = run('strict', [src, good], '--preflight-strict', fails=True)
    assert after == ok, after
    for report in (missing, strict):
        miss, = findings(report, 'missing-link')
        assert miss['object'] == 'lost' and miss['severity'] == 'problem' and miss['page'] == 1, miss
        assert not findings(report, 'low-resolution') and not findings(report, 'rgb-image'), report


def inks(run):
    # Definitions can conflict without any placements. These diagnostics
    # belong to the source library and do not imply a printed plate count.
    source = document('''<defs>
      <linearGradient id="sun" proof:ink="Spot &quot;A&quot;" proof:ink-alternate="#ff0000"/>
      <linearGradient id="rain" proof:ink="Spot &quot;A&quot;" proof:ink-alternate="#0000ff"/>
      <linearGradient id="light" proof:ink="Spot &quot;A&quot;" proof:ink-alternate="#ff0000" proof:ink-tint=".3"/>
      <linearGradient id="other" proof:ink="spot  &quot;a&quot;" proof:ink-alternate="#ff0000"/>
      <linearGradient id="incomplete" proof:ink="Foil"/>
    </defs>''')
    safe = document('''<defs>
      <linearGradient id="one" proof:ink="Ink" proof:ink-alternate="#ff0000"/>
      <linearGradient id="pale" proof:ink="Ink" proof:ink-alternate="#ff0000" proof:ink-tint=".25"/>
    </defs>''')
    report, other = run('ink-library', [source, safe], '--preflight-strict')
    conflict, = findings(report, 'ink-conflict')
    similar, = findings(report, 'similar-ink-names')
    invalid_ink, = findings(report, 'ink-definition')
    assert conflict['inks'] == ['Spot "A"'] and conflict['definitions'] == ['sun', 'rain', 'light'], conflict
    assert similar['inks'] == ['Spot "A"', 'spot  "a"'], similar
    assert conflict['severity'] == similar['severity'] == 'warning'
    assert invalid_ink['severity'] == 'not-checked' and invalid_ink['definitions'] == ['incomplete']
    assert all(f['page'] == 0 and not f['object'] for f in (conflict, similar, invalid_ink))
    assert not other['findings'] and report['counts']['spot_paints'] == 0
    assert not report['spot_inks'] and not report['spot_inks_truncated'], report

    # The first page shares the document's 200-unit viewport. Leave a
    # gap before page two, so only the crossing rectangle reaches both.
    # Two names differ by case. An invisible use contributes no name.
    colours = document('''
        <defs>
          <view id="cover" viewBox="0 0 200 100"/>
          <view id="inside" viewBox="220 0 80 100"/>
          <linearGradient id="blue" inkscape:swatch="solid" proof:ink="Bleu &quot;A&quot; &amp; été"
                          proof:ink-alternate="#1158af"><stop offset="0" stop-color="#1158af"/></linearGradient>
          <linearGradient id="other" inkscape:swatch="solid" proof:ink="bleu &quot;A&quot; &amp; été"
                          proof:ink-alternate="#1158af"><stop offset="0" stop-color="#1158af"/></linearGradient>
          <linearGradient id="idle" inkscape:swatch="solid" proof:ink="Unused"
                          proof:ink-alternate="#1158af"><stop offset="0" stop-color="#1158af"/></linearGradient>
        </defs>
        <rect x="170" y="10" width="80" height="10" fill="url(#blue)"/>
        <rect x="10" y="30" width="10" height="10" fill="url(#blue)"/>
        <rect x="230" y="30" width="10" height="10" fill="url(#other)"/>
        <rect x="10" y="10" width="5" height="5" fill="url(#idle)" opacity="0"/>
    ''')
    used, = run('ink-pages', [colours])
    assert used['spot_inks'] == [
        {'name': 'Bleu "A" & été', 'pages': [1, 2], 'unplaced': False},
        {'name': 'bleu "A" & été', 'pages': [2], 'unplaced': False}
    ], used
    assert not used['spot_inks_truncated'] and used['counts']['spot_paints'] == 3, used


def invalid(run):
    run('invalid-scale', [document('')], '--preflight-scale=2oops', fails=True, rejected=True)
    for flag in ('--preflight-ppi=nan', '--preflight-type=0', '--preflight-line=-1',
                 '--query-all', '--export-filename=unwanted.pdf'):
        run('invalid-' + flag[2:].split('=')[0], [document('')], flag, fails=True, rejected=True)
    for label, value in [('negative', '-1'), ('small', '.009'), ('large', '100001'), ('suffix', '2mm'), ('nan', 'nan')]:
        run('invalid-margin-' + label, [document('')], '--preflight-text-margin=' + value, fails=True, rejected=True)
    run('invalid-margin-mode', [document('')], '--preflight-text-margin=2', '--query-all',
        preflight=False, fails=True, rejected=True)


def text_margin(run):
    # The same word moves exactly 14 CSS pixels across the left trim edge.
    # Its actual ink bearing depends on which sans-serif font is available.
    src = document('''
        <defs><view id="board" viewBox="0 0 200 100" inkscape:bleed="18 18 18 18"/></defs>
        <g font-family="sans-serif" font-size="12" fill="device-cmyk(0 0 0 1)">
          <text id="near" x="6" y="25">Home</text>
          <text id="across" x="-8" y="75">Home</text>
          <text id="opposite" x="194" y="50" text-anchor="end">Home</text>
          <text id="safe" x="75" y="50">Home</text>
          <text id="bleed-only" x="-2" y="50" text-anchor="end">H</text>
          <text id="hidden" x="1" y="36" display="none">H</text>
          <path id="outlined" d="M1 85h2v4h4v-4h2v12h-2v-6H3v6H1z"/>
        </g>''')
    default, = run('margin-default', [src])
    off, = run('margin-off', [src], '--preflight-text-margin=0')
    assert default == off and default['advisory']['text_margin_mm'] == 0, default
    assert not findings(default, 'text-near-trim')

    def distances(report, limit, edges):
        assert report['advisory']['text_margin_mm'] == limit, report
        rows = findings(report, 'text-near-trim')
        assert sorted((f['object'], f.get('edge')) for f in rows) == sorted(edges.items()), rows
        gaps = {}
        for item in rows:
            assert item['severity'] == 'warning' and item['page'] == 1 and item['object'] == item['source'], item
            assert item['edge'] in item['message'].lower() and 'mm' in item['message'], item
            measured = item['measurement']
            assert measured['low'] == measured['high'] < limit and measured['limit'] == limit, item
            gaps[item['object']] = measured['low']
        return gaps

    edges = {'near': 'left', 'across': 'left', 'opposite': 'right'}
    flag = '--preflight-text-margin=2.5'
    normal, = run('margin-on', [src], flag, '--preflight-strict')
    actual = distances(normal, 2.5, edges)
    assert actual['across'] < 0 < min(actual['near'], actual['opposite']), actual
    assert math.isclose(actual['near'] - actual['across'], 14 * 25.4 / 96, abs_tol=.01), actual
    trimmed, = run('margin-trimmed', [src], flag, '--preflight-trim-only')
    assert normal['pages'][0]['bleed_included'] and not trimmed['pages'][0]['bleed_included']
    assert distances(trimmed, 2.5, edges) == actual
    twice, = run('margin-twice', [src], flag, '--preflight-scale=2')
    scaled = distances(twice, 2.5, {'across': 'left'})
    assert math.isclose(scaled['across'], actual['across'] * 2, abs_tol=.001), scaled
    smallest, = run('margin-minimum', [src], '--preflight-text-margin=.01')
    assert distances(smallest, .01, {'across': 'left'})['across'] == actual['across']
    largest, = run('margin-maximum', [src], '--preflight-text-margin=100000')
    assert largest['advisory']['text_margin_mm'] == 100000
    assert sorted(f['object'] for f in findings(largest, 'text-near-trim')) == ['across', 'near', 'opposite', 'safe']


def overset(run):
    # A retained story can have hidden text when SVG laid out all visible lines.
    hidden = document('''
      <text id="whole" proof:text-frame="M5 5H185V28H5Z" proof:text-overflow="unprinted story&#10;"/>
      <text id="part" proof:text-frame="M5 35H185V65H5Z" proof:text-overflow="unprinted tail&#10;">
        <tspan x="10" y="55">Heading</tspan></text>
      <text id="empty" proof:text-frame="M5 70H185V96H5Z" proof:text-overflow="&#10;&#10;">
        <tspan x="10" y="88">End</tspan></text>''')
    orphan = document('<text id="orphan" x="10" y="40" proof:text-overflow="unprinted tail">Caption</text>')
    ordinary, = run('overset', [hidden])
    strict, after = run('overset-strict', [hidden, orphan], '--preflight-strict', fails=True)
    for report in (ordinary, strict):
        rows = findings(report, 'overset')
        assert sorted((f['object'], f['page']) for f in rows) == [('part', 1), ('whole', 0)], rows
        assert all(f['object'] == f['source'] and f['severity'] == 'problem' for f in rows), rows
        assert 'unprinted' not in json.dumps(report)
    unchecked, = run('overset-unchecked', [orphan], '--preflight-strict')
    for report in (after, unchecked):
        assert not findings(report, 'overset')
        rows = findings(report, 'text-layout')
        assert [(f['object'], f['severity']) for f in rows] == [('orphan', 'not-checked')], rows


def limits(run):
    src = document('''<path id="line" fill="none" stroke="#bc2" stroke-width="1" d="M10 10H60"/>
        <text id="word" x="10" y="60" font-family="sans-serif" font-size="12">Print</text>''')
    report, = run('limits', [src], '--preflight-line=1', '--preflight-type=10', '--preflight-strict')
    assert report['advisory']['minimum_line_pt'] == 1 and report['advisory']['minimum_em_pt'] == 10
    for rule, target, measurement in [('thin-stroke', 'line', .75), ('small-type', 'word', 9.)]:
        finding, = findings(report, rule)
        assert finding['object'] == target and finding['severity'] == 'warning', finding
        assert math.isclose(finding['measurement']['high'], measurement, abs_tol=.01), finding


def cmyk_limit(run):
    # The source sum is independent of opacity and overprint. Only the
    # highest process stop counts for a gradient. A spot alternate is exempt.
    src = document('''
      <defs>
        <linearGradient id="ramp">
          <stop stop-color="device-cmyk(1 1 1 .25)"/>
          <stop offset=".5" stop-color="device-cmyk(1 1 1 .75)" stop-opacity=".25"/>
          <stop offset="1" stop-color="device-cmyk(0 0 0 1)"/>
        </linearGradient>
        <linearGradient id="plate" inkscape:swatch="solid" proof:ink="Metal"
                        proof:ink-alternate="device-cmyk(1 1 1 1)">
          <stop stop-color="device-cmyk(1 1 1 1)"/>
        </linearGradient>
      </defs>
      <rect id="solid" x="10" y="10" width="40" height="30" opacity=".5" proof:overprint="fill"
            fill="device-cmyk(1 1 1 .5)" fill-opacity=".25" stroke="device-cmyk(1 1 1 1)" stroke-width="2"/>
      <rect id="gradient" x="60" y="10" width="40" height="30" fill="url(#ramp)"/>
      <rect id="exact" x="110" y="10" width="40" height="30" fill="device-cmyk(1 1 1 0)"/>
      <rect id="spot" x="10" y="50" width="40" height="30" fill="url(#plate)"/>
      <rect id="rgb" x="60" y="50" width="40" height="30" fill="#111"/>''')
    flag = '--preflight-cmyk-limit='
    default, = run('cmyk-default', [src])
    off, = run('cmyk-off', [src], flag + '0')
    assert default == off and default['advisory']['maximum_cmyk_percent'] == 0, default

    def check(report, limit, expected):
        assert report['advisory']['maximum_cmyk_percent'] == limit, report
        assert report['counts']['spot_paints'] == 1, report
        rows = findings(report, 'high-cmyk-fill') + findings(report, 'high-cmyk-stroke')
        assert sorted((f['rule'], f['object']) for f in rows) == sorted(expected), rows
        for row in rows:
            assert row['severity'] == 'warning' and row['page'] == 1 and row['object'] == row['source'], row
            measured = row['measurement']
            assert measured['low'] == measured['high'] > limit and measured['limit'] == limit, row
            assert math.isclose(measured['high'], expected[row['rule'], row['object']], abs_tol=1e-6), row

    check(off, 0, {})
    # Warnings alone keep a successful strict exit. Equality does not warn.
    normal, = run('cmyk-limit', [src], flag + '300', '--preflight-strict')
    expected = {('high-cmyk-fill', 'solid'): 350, ('high-cmyk-stroke', 'solid'): 400,
                ('high-cmyk-fill', 'gradient'): 375}
    check(normal, 300, expected)
    smallest, = run('cmyk-min', [src], flag + '1')
    check(smallest, 1, {**expected, ('high-cmyk-fill', 'exact'): 300})
    largest, = run('cmyk-max', [src], flag + '400')
    check(largest, 400, {})
    for label, value in [('negative', '-1'), ('fraction', '300.5'), ('large', '401'), ('suffix', '300%'), ('nan', 'nan')]:
        run('invalid-cmyk-' + label, [src], flag + value, fails=True, rejected=True)
    run('invalid-cmyk-mode', [src], flag + '300', '--query-all', preflight=False, fails=True, rejected=True)


GROUPS = {'scale': scale, 'paint': paint, 'pages': pages, 'edge-bleed': edge_bleed, 'links': links,
          'limits': limits, 'invalid': invalid, 'inks': inks, 'shifted': shifted, 'text-margin': text_margin,
          'overset': overset, 'cmyk-limit': cmyk_limit}


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', nargs='+', choices=GROUPS, default=list(GROUPS))
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    exe = args.inkscape.resolve()
    env = dict(os.environ, LANG='C', LC_ALL='C', OMP_NUM_THREADS='1', INKSCAPE_DATADIR=str(args.data_dir.resolve()),
               PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
    for key in ('INKSCAPE_PROFILE_DIR', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME'):
        path = out / key.lower()
        path.mkdir(exist_ok=True)
        env[key] = str(path)

    def run(name, documents, *options, fails=False, rejected=False, preflight=True):
        work = out / name
        work.mkdir()
        files = []
        for index, text in enumerate(documents):
            src = work / f'input-{index}.svg'
            src.write_text(text, encoding='utf-8')
            files.append(src)
        before = [(p.stat().st_mtime_ns, p.read_bytes()) for p in files]
        command = [exe, *(['--preflight=print'] if preflight else []), *options, *files]
        result = subprocess.run(command, cwd=work, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=90)
        (out / (name + '.stdout')).write_bytes(result.stdout)
        (out / (name + '.stderr')).write_bytes(result.stderr)
        # The runner's UCRT Python can give iterdir() children mixed
        # separators. Check the exact directory entries, including case.
        names = sorted(os.listdir(work))
        assert names == sorted(p.name for p in files), (name, names)
        assert [(p.stat().st_mtime_ns, p.read_bytes()) for p in files] == before, name
        assert (result.returncode != 0) == fails, (name, result.returncode, result.stderr[-800:])
        lines = result.stdout.decode('utf-8').splitlines()
        assert len(lines) == (0 if rejected else len(files)), (name, lines, result.stderr[-800:])
        reports = [json.loads(line) for line in lines]
        for report in reports:
            validate(report)
        return reports

    for group in args.only:
        GROUPS[group](run)
        print('PASS', group, flush=True)


if __name__ == '__main__':
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
"""A gradient with spot inks prints on their plates, and stays in them through a PDF and an .ai.

The controls use small SVGs. Sample 40 positions along a ramp and three rows for the mixed radial
fills. The expected amounts come from the stops and their midpoints. Ghostscript must
find that much on each plate in the PDF, on reopening it, and where supported on the native
.ai page and after opening that .ai. Compare opaque single-ink ramps to their tint swatches.
No desktop input.
"""
import argparse
import os
import re
import subprocess
from base64 import b64decode, b64encode
from concurrent.futures import ThreadPoolExecutor
from ctypes import c_float
from math import hypot, isclose, log, sqrt
from pathlib import Path
from tempfile import TemporaryFile
from xml.etree import ElementTree
from urllib.parse import quote
from xml.sax.saxutils import quoteattr

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import ArrayObject, ContentStream, DictionaryObject, NameObject, TextStringObject

PROCESS = ('Cyan', 'Magenta', 'Yellow', 'Black')
NATIVE = '--export-extension=org.inkscape.output.ai.native'
RED, LEAF, VIOLET = 'PROOF Red', 'PROOF Leaf', 'PROOF Violet'
SUMMER = 'PROOF Encre \u00e9t\u00e9'
INKS = {RED: 'device-cmyk(0 0.9 0.7 0.05)', LEAF: 'device-cmyk(0.306 0 0.6 0)', VIOLET: 'lab(45 55 -30)',
        SUMMER: 'device-cmyk(0.5 0 0 0.2)', 'All': 'device-cmyk(1 1 1 1)'}
X0, LENGTH, SAMPLES = 20, 200, 40


def shown(ink, tint):
    """The colour a swatch of that tint has (SpotInk::display_color)."""
    space, numbers = re.fullmatch(r'([\w-]+)\((.*)\)', INKS[ink]).groups()
    v = [float(n) for n in numbers.split()]
    v = [100 - tint * (100 - v[0]), tint * v[1], tint * v[2]] if space == 'lab' else [tint * n for n in v]
    return f"{space}({' '.join(f'{n:.6g}' for n in v)})"


def stop(offset, colour, midpoint=None, opacity=1):
    """`colour`: (ink, tint), four CMYK amounts, or an RGB colour as text."""
    ink = isinstance(colour, tuple) and len(colour) == 2
    css = shown(*colour) if ink else colour if isinstance(colour, str) else f"device-cmyk({' '.join(map(str, colour))})"
    text = f'<stop offset="{offset}" style="stop-color:{css};stop-opacity:{opacity}"'
    if ink:
        text += f' proof:ink={quoteattr(colour[0])} proof:ink-alternate="{INKS[colour[0]]}" proof:ink-tint="{colour[1]}"'
    if midpoint:
        text += f' proof:gradient-midpoint="{midpoint}"'
    return text + '/>'


def ramp(stops, t):
    """The amount on each plate at `t`: straight between the stops, or along the midpoint's curve."""
    full = []
    for s in stops:
        offset, colour, midpoint, opacity = (*s, None, 1)[:4] if len(s) == 2 else (*s, 1)[:4]
        # RGB process amounts are measured against an independent RGB ramp below.
        if isinstance(colour, str):
            amounts = {}
        elif len(colour) == 2:
            amounts = {colour[0]: colour[1]}
        else:
            amounts = dict(zip(PROCESS, colour))
        full.append((offset, {k: v for k, v in amounts.items()}, midpoint or 0.5, opacity))
    if t <= full[0][0]:
        return {k: v * full[0][3] for k, v in full[0][1].items()}
    for (o0, a, midpoint, p), (o1, b, _, q) in zip(full, full[1:]):
        if o0 <= t < o1:
            # Illustrator 29.2 PDF runs an interval below 50% backwards with
            # the endpoints swapped. At 20%, for example, N is 3.10628.
            u = (t - o0) / (o1 - o0)
            v = (1 - (1 - u) ** (log(.5) / log(1 - midpoint)) if midpoint < .5
                 else u ** (log(.5) / log(midpoint)))
            return {k: (a.get(k, 0) * (1 - v) + b.get(k, 0) * v) * (p * (1 - v) + q * v) for k in {**a, **b}}
    return {k: v * full[-1][3] for k, v in full[-1][1].items()}


CYAN, TAN, PAPER = (1, 0, 0, 0), (0, 0.2, 0.55, 0.1), (0, 0, 0, 0)
# name: (stops, options). With no `spread` the gradient goes once from X0 to X0 + LENGTH.
CASES = {
    'tints': ([(0, (RED, 1)), (1, (RED, 0.2))], {}),
    'tints-midpoint': ([(0, (RED, 1), 0.25), (0.6, (RED, 0.2), 0.8), (1, (RED, 0.9))], {}),
    'paper': ([(0, (RED, 1)), (1, PAPER)], {}),
    'process': ([(0, (LEAF, 1)), (1, TAN)], {}),
    'process-midpoint': ([(0, CYAN, 0.7), (0.5, (LEAF, 0.8), 0.2), (1, TAN)], {}),
    'midpoint-limits': ([(0, (RED, .9), .13), (.5, (RED, .1), .87), (1, (RED, .8))], {}),
    'two-inks': ([(0, (RED, 1), 0.7), (1, (LEAF, 1))], {}),
    'two-inks-and-process': ([(0, (RED, 1)), (0.4, TAN), (1, (LEAF, 0.5))], {}),
    'lab': ([(0, (VIOLET, 1), 0.35), (1, (VIOLET, 0))], {}),
    'lab-process': ([(0, (VIOLET, 1)), (1, CYAN)], {}),
    'name-not-ascii': ([(0, (SUMMER, 1)), (1, TAN)], {}),
    'inside': ([(0.2, (LEAF, 1)), (0.8, CYAN)], {}),
    'hard-edge': ([(0, (LEAF, 1)), (0.5, (LEAF, 0.4)), (0.5, CYAN), (1, TAN)], {}),
    'fading': ([(0, (RED, 1), 0.3, 1), (1, (RED, 1), None, 0)], {}),
    'fading-process': ([(0, (LEAF, 1), 0.65, 1), (1, CYAN, None, 0.3)], {}),
    'radial': ([(0, (LEAF, 1), 0.3), (1, TAN)], dict(radial=True)),
    'reflected': ([(0, (LEAF, 1)), (1, TAN)], dict(spread='reflect')),
    'reflected-midpoint': ([(0, (LEAF, 1), .25), (.5, CYAN, .7), (1, TAN)], dict(spread='reflect')),
    'radial-reflected': ([(0, (LEAF, 1), .35), (1, CYAN)], dict(radial=True, spread='reflect')),
    'repeated': ([(0, (RED, 1)), (1, (RED, 0.2))], dict(spread='repeat')),
    'stroke': ([(0, (LEAF, 1), 0.3), (1, TAN)], dict(stroke=True)),
    'text': ([(0, (RED, 1)), (1, (RED, 0.2))], dict(text=True)),
    'registration': ([(0, ('All', 1)), (1, ('All', 0.2))], {}),
    'rgb-document': ([(0, (VIOLET, 1), 0.35), (1, (VIOLET, 0.1))], dict(mode='RGB')),
    'rgb-document-mixed': ([(0, (RED, 1)), (1, '#3366cc')], dict(mode='RGB', paired=True)),
    'rgb-document-mixed-reverse': ([(0, '#996633'), (1, (LEAF, .65))], dict(mode='RGB', paired=True, backdrop=.25)),
    'rgb-document-mixed-outline': ([(0, (RED, 1)), (1, '#3366cc')],
                                   dict(mode='RGB', paired=True, outline='#46bfe4')),
    'rgb-document-mixed-outline-named': ([(0, (RED, 1)), (1, '#3366cc')],
                                         dict(mode='RGB', paired=True, outline='#4682b4', outline_css='steelblue')),
    'rgb-document-radial-outline': ([(0, '#996633'), (1, (LEAF, .65))],
                                    dict(mode='RGB', paired=True, radial=True, focus=(65, -40), aspect=.25,
                                         backdrop=.25, outline='#f5b756')),
    'rgb-document-mixed-fading': ([(0, (RED, 1)), (1, '#3366cc', None, .4)], dict(mode='RGB', converted=True)),
    'rgb-document-radial': ([(0, (RED, 1)), (1, '#3366cc')], dict(mode='RGB', paired=True, radial=True)),
    'rgb-document-radial-ellipse': ([(0, '#996633'), (1, (LEAF, .65))],
                                    dict(mode='RGB', paired=True, radial=True, aspect=.25, backdrop=.25)),
    'rgb-document-radial-offset': ([(0, (RED, 1)), (1, '#3366cc')],
                                   dict(mode='RGB', paired=True, radial=True, focus=(30, 0))),
    'rgb-document-radial-offset-ellipse': ([(0, '#996633'), (1, (LEAF, .65))],
                                           dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                aspect=.25, backdrop=.25)),
    'rgb-document-radial-limits': ([], dict(boundaries=True, radial=True)),
    'rgb-document-boundaries': ([], dict(boundaries=True)),
    'rgb-document-pair-shared': ([], dict(pair_mode='RGB')),
    'rgb-document-pair-unrelated': ([], dict(pair_mode='CMYK')),
    'rgb-document-pair-pages': ([], dict(pair_mode='RGB', pair_pages=True)),
}


# Exercise the shape's opacity separately from alpha on individual paints
# or stops. These additional controls run only when requested with --only.
OPACITY_CASES = {
    'rgb-document-opacity-linear': ([(0, (RED, 1)), (1, '#3366cc')], dict(mode='RGB', paired=True, opacity=.5)),
    'rgb-document-opacity-group': ([(0, (RED, 1)), (1, '#3366cc')],
                                   dict(mode='RGB', paired=True, opacity=.5, opacity_group=True, box=True)),
    'rgb-document-opacity-group-radial': ([(0, '#996633'), (1, (LEAF, .65))],
                                          dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                               aspect=.25, backdrop=.25, opacity=.5, opacity_group=True)),
    'rgb-document-opacity-group-outline': ([(0, (RED, 1)), (1, '#3366cc')],
                                           dict(mode='RGB', paired=True, opacity=.5,
                                                opacity_group=True, outline='#46bfe4')),
    'rgb-document-opacity-group-outline-radial': ([(0, '#996633'), (1, (LEAF, .65))],
                                                  dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                       aspect=.25, backdrop=.25, opacity=.75,
                                                       opacity_group=True, outline='#f5b756')),
    'rgb-document-opacity-radial': ([(0, '#996633'), (1, (LEAF, .65))],
                                    dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                         aspect=.25, backdrop=.25, opacity=.5)),
    'rgb-document-opacity-outline': ([(0, (RED, 1)), (1, '#3366cc')],
                                     dict(mode='RGB', paired=True, opacity=.5, outline='#46bfe4')),
    'rgb-document-opacity-clip': ([(0, (RED, 1)), (1, '#3366cc')],
                                  dict(mode='RGB', paired=True, opacity=.5, clip=(60, 180))),
    'rgb-document-opacity-clip-outline': ([(0, '#996633'), (1, (LEAF, .65))],
                                          dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                               aspect=.25, backdrop=.25, opacity=.5,
                                               clip=(60, 180), outline='#f5b756')),
    'rgb-document-opacity-fill': ([(0, (RED, 1)), (1, '#3366cc')],
                                  dict(mode='RGB', paired=True, fill_opacity=.5)),
    'rgb-document-opacity-fill-inherited': ([(0, '#996633'), (1, (LEAF, .65))],
                                            dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                 aspect=.25, backdrop=.25, fill_opacity=.5, inherited=True)),
    'rgb-document-opacity-fill-joint': ([(0, (RED, 1)), (1, '#3366cc')],
                                        dict(mode='RGB', paired=True, opacity=.75, fill_opacity=.5)),
    'rgb-document-opacity-fill-outline': ([(0, (RED, 1)), (1, '#3366cc')],
                                          dict(mode='RGB', paired=True, fill_opacity=.5, outline='#46bfe4')),
    'rgb-document-opacity-fill-outline-group': ([(0, (RED, 1)), (1, '#3366cc')],
                                                dict(mode='RGB', paired=True, fill_opacity=.5,
                                                     outline='#3366cc', grouped=True)),
    'rgb-document-opacity-fill-outline-joint': ([(0, '#996633'), (1, (LEAF, .65))],
                                                dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                     aspect=.25, backdrop=.25, opacity=.75, fill_opacity=.5,
                                                     outline='#f5b756')),
    'rgb-document-opacity-fill-clip': ([(0, (RED, 1)), (1, '#3366cc')],
                                       dict(mode='RGB', paired=True, fill_opacity=.5, clip=(60, 180))),
    'rgb-document-opacity-fill-clip-outline': ([(0, (RED, 1)), (1, '#3366cc')],
                                               dict(mode='RGB', paired=True, fill_opacity=.5,
                                                    clip=(60, 180), outline='#46bfe4')),
    'rgb-document-opacity-fill-clip-outline-radial': ([(0, '#996633'), (1, (LEAF, .65))],
                                                      dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                           aspect=.25, backdrop=.25, fill_opacity=.5,
                                                           clip=(60, 180), outline='#f5b756')),
    'rgb-document-opacity-boundaries': ([], dict(boundaries=True, opacity_limits=True)),
}

DASH_CASES = {
    'rgb-document-dashed-outline': ([(0, (RED, 1)), (1, '#3366cc')],
                                    dict(mode='RGB', paired=True, outline='#46bfe4', dashed=True)),
    'rgb-document-dashed-outline-opacity': ([(0, '#996633'), (1, (LEAF, .65))],
                                            dict(mode='RGB', paired=True, radial=True, focus=(65, -40),
                                                 aspect=.25, opacity=.5, backdrop=.25, outline='#f5b756', dashed=True)),
    'rgb-document-dashed-outline-scaled': ([(0, (RED, 1)), (1, '#3366cc')],
                                           dict(mode='RGB', paired=True, outline='#46bfe4', dashed=True, scaled=True)),
    'rgb-document-dashed-phase-limits': ([], dict(boundaries=True, dash_phase=True)),
}

# Inheriting the paint server itself can put the shape in its parent's
# drawing stream. These controls exercise that route independently of
# inheriting only fill-opacity above.
INHERITED_CASES = {
    'rgb-document-inactive-paints': ([], dict(boundaries=True, inactive=True)),
    'rgb-document-inherited-transform': ([(0, (RED, 1)), (1, '#3366cc')],
                                         dict(mode='RGB', paired=True, inherit_paint='implicit', box=True)),
    'rgb-document-inherited-explicit': ([(0, '#996633'), (1, (LEAF, .65))],
                                        dict(mode='RGB', paired=True, inherit_paint='explicit', radial=True,
                                             focus=(65, -40), aspect=.25, backdrop=.25)),
    'rgb-document-inherited-alpha': ([(0, (RED, 1)), (1, '#3366cc')],
                                     dict(mode='RGB', paired=True, inherit_paint='implicit', fill_opacity=.5)),
    'rgb-document-inherited-zero-width': ([(0, (RED, 1)), (1, '#3366cc')],
                                          dict(mode='RGB', paired=True, inherit_paint='implicit',
                                               fill_opacity=.5, zero_width=True)),
    'rgb-document-inherited-boundaries': ([], dict(boundaries=True, inherited_limits=True)),
}

# A valid Red plate alongside a stop printed as cyan. Only a missing definition
# needs a warning. A deliberately recoloured stop no longer claims its old ink.
STOP_CASES = {
    'missing-stop-ink': ([(0, (RED, 1)), (1, CYAN)], dict(stop_label='missing')),
    'recoloured-stop-ink': ([(0, (RED, 1)), (1, CYAN)], dict(stop_label='recoloured')),
    # The differences here are below the resolution of a rendered plate.
    'fine-tints': ([(0, (RED, .3)), (.5, (RED, .999998)), (.5, (RED, .999999)), (1, (RED, .000001))],
                   dict(precision=True)),
    'fine-tints-radial': ([(0, (LEAF, .999999)), (.5, (LEAF, .000001), .25), (1, (LEAF, .999998))],
                          dict(precision=True, radial=True)),
    'fine-tints-mixed': ([(0, (LEAF, .000001)), (.5, CYAN), (1, (LEAF, .987654))], dict(precision=True)),
    'fine-coverage': ([(0, '#000', None, .00000006), (.25, '#0f0', None, .000001),
                       (.5, '#00f', None, .5), (.5, '#fff', None, .500001),
                       (.75, '#f00', None, .999999), (1, '#808080', None, .99999994)],
                      dict(exact_coverage=True)),
    'fine-coverage-radial': ([(0, '#fff', None, 1), (.5, '#0f0', None, .99999994),
                              (1, '#000', None, .99999988)], dict(exact_coverage=True, radial=True)),
    'narrow-positions': ([(0, (RED, 1)), (0, (RED, .5)), (.000001, (RED, .1)), (.5, (RED, .8)),
                          (.50000012, (RED, .2)), (.99999988, (RED, .4)), (1, (RED, .7)), (1, (RED, .3))],
                         dict(precision=True, positions=True)),
    'narrow-reopen': ([(0, (RED, 1)), (0, (RED, .5)), (1e-12, (RED, .1)), (1.1e-12, (RED, .8)),
                       (.000001, (RED, .2)), (.5, (RED, .4)), (.5, (RED, .8)), (.50000012, (RED, .2)),
                       (.99999988, (RED, .4)), (1, (RED, .7)), (1, (RED, .3))],
                      dict(precision=True, positions=True, linked_stops=True, radial=True)),
}


def position(i):
    return X0 + LENGTH * (i + 0.5) / SAMPLES


def coverage(options):
    return options.get('opacity', 1) * options.get('fill_opacity', 1)


def svg(stops, options):
    length = LENGTH / 4 if 'spread' in options else LENGTH
    kind = 'radialGradient' if options.get('radial') else 'linearGradient'

    def placement(y):
        if not options.get('radial'):
            return f'x1="{X0}" x2="{X0 + length}" y1="0" y2="0"'
        place = f'cx="{X0}" cy="{y}" r="{length}"'
        if 'focus' in options:
            fx, fy = options['focus']
            place += f' fx="{X0 + fx}" fy="{y + fy}"'
        if 'aspect' in options:
            aspect = options['aspect']
            place += f' gradientTransform="translate(0 {y * (1 - aspect)}) scale(1 {aspect})"'
        return place

    spread = f' spreadMethod="{options["spread"]}"' if 'spread' in options else ''
    # In the linear outline control make the path's local coordinates equal
    # to the reopened PDF's page coordinates. This exercises the importer's
    # same-path fill/stroke merge without moving the sampled ramp.
    page_path = options.get('outline') and not options.get('radial')
    adjust = ' gradientTransform="scale(1.3333333333333333)"' if page_path else ''
    geometry = 'gradientUnits="objectBoundingBox" x1="0" x2="1"' if options.get('box') else (
        f'gradientUnits="userSpaceOnUse" {placement(60)}{adjust}{spread}')
    if options.get('scaled'):
        geometry = 'gradientUnits="userSpaceOnUse" x1=".02" x2=".22" y1="0" y2="0"'
    colours = [stop(*s) for s in stops]
    if label := options.get('stop_label'):
        alternate = f' proof:ink-alternate="{INKS[LEAF]}"' if label == 'recoloured' else ''
        colours[-1] = colours[-1].replace('<stop ', f'<stop proof:ink="Former Ink"{alternate} ')
    if options.get('linked_stops'):
        gradient = (f'<{kind} id="source">{"".join(colours)}</{kind}>'
                    f'<{kind} id="g" {geometry} xmlns:xlink="http://www.w3.org/1999/xlink" xlink:href="#source"/>')
    else:
        gradient = f'<{kind} id="g" {geometry}>' + ''.join(colours) + f'</{kind}>'
    swatches = squares = ''
    if swatch_control(stops, options):
        # Under the gradient, swatches of the tints it goes through.
        for i in range(SAMPLES):
            tint = round(ramp(stops, (i + 0.5) / SAMPLES).get(stops[0][1][0], 0), 4)
            ink = stops[0][1][0]
            swatches += (f'<linearGradient id="s{i}" inkscape:swatch="solid" proof:ink={quoteattr(ink)} proof:ink-alternate="{INKS[ink]}" '
                         f'proof:ink-tint="{tint}"><stop offset="0" style="stop-color:{shown(ink, tint)}"/></linearGradient>')
            squares += f'<rect x="{X0 + i * LENGTH / SAMPLES}" y="100" width="{LENGTH / SAMPLES}" height="20" fill="url(#s{i})"/>'
    alpha = f' opacity="{options["opacity"]}"' if 'opacity' in options else ''
    fill = f' fill-opacity="{options["fill_opacity"]}"' if 'fill_opacity' in options else ''
    clip = ''
    if limits := options.get('clip'):
        left, right = limits
        # The user-space clip follows the linear outline's local transform too.
        adjust_clip = ' transform="scale(1.3333333333333333)"' if page_path else ''
        gradient += f'<clipPath id="cut"><rect x="{left}" y="20" width="{right - left}" height="70"{adjust_clip}/></clipPath>'
        clip = ' clip-path="url(#cut)"'
    if options.get('stroke'):
        art = f'<path d="M {X0} 60 h {LENGTH}" fill="none" stroke="url(#g)" stroke-width="40"/>'
    elif outline := options.get('outline'):
        # The ends of the ramp still fall inside the outline. Compare the
        # stroke to a solid patch below, independent of colour management.
        top = 0 if options.get('grouped') else 52
        box = (f'x="16" y="{top}" width="288" height="56" transform="scale(.75)" stroke-width="10.666666666666666"'
               if page_path else f'x="{X0 - 8}" y="40" width="{LENGTH + 16}" height="40" stroke-width="8"')
        if options.get('scaled'):
            # Split the first point of the 12 pt dash into a .5004 pt mark
            # and a .4996 pt gap. Six decimals in local units lose both tails.
            box = ('x=".012" y=".039" width=".216" height=".042" transform="scale(1000)" stroke-width=".008"'
                   ' stroke-dasharray=".0005004 .0004996 .011 .012" stroke-dashoffset=".003"')
        elif options.get('dashed'):
            # The same 12 pt dash, 12 pt gap and 3 pt phase after the transform.
            box += (' stroke-dasharray="16 16" stroke-dashoffset="4"' if page_path else
                    ' stroke-dasharray="12 12" stroke-dashoffset="3"')
        # Use the CSS name only on the stroke. Keep the reference patch
        # and the expected native stroke channels independent of the name.
        stroke = options.get('outline_css', outline)
        # The solid reference gets the object opacity only. The fill's
        # separate opacity must never reach either half of the outline.
        object_alpha = '' if options.get('opacity_group') else alpha
        art = f'<rect {box} fill="url(#g)" stroke="{stroke}"{object_alpha}{fill}{clip}/>'
        if options.get('opacity_group'):
            art = f'<g{alpha}>{art}</g>'
        if options.get('grouped'):
            # A translated group alone must not trigger the composited group refusal.
            art = f'<g transform="translate(0 39)">{art}</g>'
        art += f'<rect y="100" width="12" height="20" fill="{outline}"{alpha}/>'
    elif options.get('text'):
        art = f'<text x="{X0}" y="76" style="font-family:sans-serif;font-size:48px" fill="url(#g)">HMMMH</text>'
    elif inherit := options.get('inherit_paint'):
        keyword = ' fill="inherit"' if inherit == 'explicit' else ''
        # With both transforms the local box still spans 20..220 by 40..80.
        move = ' transform="translate(8 10)"' if options.get('box') else ''
        box = ('x="6" y="15" width="100" height="20" transform="scale(2)"' if options.get('box') else
               f'x="{X0}" y="40" width="{LENGTH}" height="40"')
        stroke = ' stroke="#46bfe4" stroke-width="0"' if options.get('zero_width') else ''
        art = f'<g fill="url(#g)"{move}{fill}><rect {box}{keyword}{stroke}/></g>'
    elif options.get('opacity_group'):
        # Move the box gradient with its path. Keep the radial test in
        # page coordinates so its off-centre focus matches the reference.
        dx, dy = (8, 39) if options.get('box') else (0, 0)
        art = (f'<g transform="translate({dx} {dy})"{alpha}>'
               f'<path d="M{X0 - dx} {40 - dy}h{LENGTH}v40h-{LENGTH}Z" fill="url(#g)"/></g>')
    else:
        inherited = options.get('inherited')
        direct = '' if inherited else fill
        art = f'<rect x="{X0}" y="40" width="{LENGTH}" height="40" fill="url(#g)"{alpha}{clip}{direct}/>'
        if inherited:
            art = f'<g{fill}>{art}</g>'
    if options.get('paired'):
        # A process-only reference from exactly the same RGB colour to white.
        # Keep it on the same page so the RIP uses identical colour management.
        rgb = ''.join(stop(s[0], s[1] if isinstance(s[1], str) else '#ffffff', *s[2:]) for s in stops)
        gradient += f'<{kind} id="rgb" gradientUnits="userSpaceOnUse" {placement(110)}>{rgb}</{kind}>'
        # At partial coverage the backdrop contributes to the process plates.
        # Give the control the product as one object opacity, independent
        # of the mixed fill's paint opacity and where it was inherited.
        reference = f' opacity="{coverage(options)}"' if coverage(options) < 1 else ''
        height = 120 if reference else 90
        art = (f'<rect width="240" height="{height}" fill="#804020" opacity="{options.get("backdrop", 1)}"/>' + art +
               f'<rect x="{X0}" y="100" width="{LENGTH}" height="20" fill="url(#rgb)"{reference}/>')
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="240pt" height="140pt" viewBox="0 0 240 140" '
            f'proof:color-mode="{options.get("mode", "CMYK")}"><defs>{gradient}{swatches}</defs>{art}{squares}</svg>')


def one_ink(stops):
    return len({s[1][0] if len(s[1]) == 2 else 'paper' if s[1] == PAPER else s[1] for s in stops} - {'paper'}) == 1 and len(stops[0][1]) == 2


def swatch_control(stops, options):
    # Transparency over white and a pale tint can give different screen colours.
    return not options and one_ink(stops) and all(len(s) < 4 or s[3] == 1 for s in stops)


def boundaries(cases=None):
    """One page of mixed RGB fills that must keep the ordinary fallback and warning."""
    cases = cases or {
        'explicit': ('proof:overprint="fill" proof:overprint-mode="1"', ''),
        'stroke-fade': ('stroke="#000000" stroke-opacity=".6"', ''),
        'stroke-alpha': ('stroke="rgba(0, 0, 0, .6)"', ''),
        'stroke-profile': ('stroke="#00ffff icc-color(Press, 1, 0, 0, 0)"', ''),
        'stroke-first': ('stroke="#000000" style="paint-order:stroke fill markers"', ''),
        # The native reader accepts at most 64 entries.
        'stroke-dash-long': ('stroke="#000000" stroke-dasharray="' + ' '.join(['2', '1'] * 33) + '"', ''),
        'stroke-dash-stretched': ('stroke="#000000" stroke-dasharray="2 1" transform="scale(.75 1)"', ''),
        'stroke-even': ('stroke="#000000" proof:even-stroke="true"', ''),
        'stroke-over': ('stroke="#000000" proof:overprint="stroke"', ''),
        'stroke-server': ('stroke="url(#plain)"', ''),
        'clip-nested-fade': ('clip-path="url(#nested)" fill-opacity=".5"', ''),
        'clip-nested-text': ('clip-path="url(#nested-text)"', ''),
        'clip-nested-mask': ('clip-path="url(#nested)" mask="url(#partial)"', ''),
        'clip-text': ('clip-path="url(#letters)"', ''),
        'clip-faded': ('clip-path="url(#clip)" fill-opacity=".5" opacity=".5"', ''),
        'clip-nested-fill-outline': ('fill-opacity=".5" stroke="#3366cc" clip-path="url(#nested)"', ''),
        'clip-masked-outline': ('fill-opacity=".5" stroke="#3366cc" clip-path="url(#clip)" mask="url(#partial)"', ''),
        # The group's opacity alone is supported: rgb-document-opacity-group.
        'faded-group': ('fill-opacity=".5"', 'opacity=".5"'),
        'isolate': ('', 'style="isolation:isolate"'),
    }
    cmyk = Path(__file__).resolve().parents[1] / 'data/colors/default_cmyk.icc'
    defs = (f'<color-profile name="Press" xlink:href="data:application/vnd.iccprofile;base64,'
            f'{b64encode(cmyk.read_bytes()).decode()}"/>')
    defs += '<clipPath id="clip"><rect width="10" height="10"/></clipPath>'
    defs += ('<clipPath id="nested" clip-path="url(#clip)"><rect x="4" width="10" height="14"/></clipPath>'
             '<clipPath id="letters"><text x="1" y="11" font-size="12" font-family="sans-serif">T</text></clipPath>'
             '<clipPath id="nested-text" clip-path="url(#letters)"><rect width="10" height="10"/></clipPath>'
             '<mask id="partial" maskUnits="userSpaceOnUse" x="0" y="0" width="14" height="14">'
             '<rect width="8" height="14" fill="white"/></mask>')
    defs += f'<linearGradient id="plain">{stop(0, "#000000")}{stop(1, "#ffffff")}</linearGradient>'
    art = ''
    for i, (name, (attrs, group)) in enumerate(cases.items()):
        ink = stop(0, (RED, 1)).replace(RED, 'Edge ' + name)
        defs += f'<linearGradient id="g{i}">{ink}{stop(1, "#3366cc")}</linearGradient>'
        art += (f'<g transform="translate({i * 20},0)" {group}>'
                f'<rect width="14" height="14" fill="url(#g{i})" {attrs}/></g>')
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            'xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'width="{20 * len(cases)}" height="20" proof:color-mode="RGB"><defs>{defs}</defs>{art}</svg>'), cases


def opacity_limits():
    cases = {
        'stroke-fade': ('opacity=".5" stroke="#3366cc" stroke-opacity=".6"', 1, 1),
        'stroke-dash-dot': ('opacity=".5" stroke="#3366cc" stroke-linecap="round" stroke-dasharray="0 3"', 1, 1),
        'clip-fade': ('opacity=".5" clip-path="url(#cut)" fill-opacity=".5"', 1, 1),
        'clip-type': ('opacity=".5" clip-path="url(#type)"', 1, 1),
        'clip-outline-joint': ('fill-opacity=".5" stroke="#3366cc" clip-path="url(#cut)" opacity=".75"', 1, 1),
        'clip-outline-dash': ('fill-opacity=".5" stroke="#3366cc" clip-path="url(#cut)" stroke-dasharray="2 1"', 1, 1),
        'clip-outline-fade': ('fill-opacity=".5" stroke="#3366cc" clip-path="url(#cut)" stroke-opacity=".6"', 1, 1),
        'clip-outline-box': ('fill-opacity=".5" stroke="#3366cc" clip-path="url(#box)"', 1, 1),
        'fill-stroke-dash': ('fill-opacity=".5" stroke="#3366cc" stroke-dasharray="2 1"', 1, 1),
        'fill-stroke-fade': ('fill-opacity=".5" stroke="#3366cc" stroke-opacity=".6"', 1, 1),
        'fill-fade': ('fill-opacity=".5"', 1, .4),
        'fill-box': ('fill-opacity=".5" clip-path="url(#box)"', 1, 1),
        'object-fade': ('opacity=".5"', 1, .4),
        'uniform-stops': ('', .5, .5),
    }
    # Only a single opaque child in an otherwise plain clipping group
    # matches the native save/reopen of a clipped translucent object.
    groups = {
        'hidden-sibling': ('cut', '', '', '<path d="M2 2h8v8H2Z" display="none"/>'),
        'overlapping': ('cut', '', '', '<path d="M2 2h8v8H2Z"/>'),
        'box-relative': ('box', '', '', ''),
        'two-opacities': ('cut', '', 'opacity=".5"', ''),
        'group-fill': ('cut', '', 'fill-opacity=".5"', ''),
        'blended': ('cut', 'style="mix-blend-mode:multiply"', '', ''),
        'group-type': ('type', '', '', ''),
        # Without a clip only one opaque path with an optional ordinary outline qualifies.
        'open-sibling': ('', '', '', '<path d="M2 2h8v8H2Z" display="none"/>'),
        'open-two-opacities': ('', '', 'opacity=".5"', ''),
        'open-outline-alpha': ('', '', 'stroke="#3366cc" stroke-opacity=".75"', ''),
        'open-outline-dash': ('', '', 'stroke="#3366cc" stroke-dasharray="2 2"', ''),
        'open-outline-inherited': ('', 'stroke="#3366cc"', '', ''),
        'open-outline-sibling': ('', '', 'stroke="#3366cc"', '<path d="M2 2h8v8H2Z"/>'),
        'open-layer': ('', 'inkscape:groupmode="layer"', '', ''),
        'open-inherited-alpha': ('', 'fill-opacity=".5"', '', ''),
        'open-flag': ('', 'proof:overprint="fill"', '', ''),
        'open-nested': ('', '', '', ''),
    }
    defs = ('<clipPath id="cut"><rect width="10" height="14"/></clipPath>'
            '<clipPath id="box" clipPathUnits="objectBoundingBox"><rect width=".5" height="1"/></clipPath>'
            '<clipPath id="type"><text x="1" y="11" font-size="12" font-family="sans-serif">T</text></clipPath>')
    art = ''
    cases.update({name: (attrs, 1, 1) for name, (_, _, attrs, _) in groups.items()})
    for i, (name, (attrs, first, last)) in enumerate(cases.items()):
        ink = stop(0, (RED, 1), opacity=first).replace(RED, 'Edge ' + name)
        defs += f'<linearGradient id="g{i}">{ink}{stop(1, "#3366cc", opacity=last)}</linearGradient>'
        item = f'<rect width="14" height="14" fill="url(#g{i})" {attrs}/>'
        if name in groups:
            clip, effects, _, sibling = groups[name]
            clip = f'clip-path="url(#{clip})"' if clip else ''
            item = f'<g opacity=".5" {clip} {effects}>{item}{sibling}</g>'
            if name == 'open-nested':
                item = f'<g opacity=".5">{item}</g>'
        art += f'<g transform="translate({i * 20 + 2} 2)">{item}</g>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
            f'width="{20 * len(cases)}" height="20" proof:color-mode="RGB"><defs>{defs}</defs>{art}</svg>'), cases


def inactive_paints():
    # Each shape still has visible artwork. Only the two actual gradient
    # strokes should request process patterns or report their lost plates.
    defs = ''
    for name in ('zero', 'clear', 'empty', 'hairline', 'shared'):
        ink = stop(0, (RED, 1)).replace(RED, 'Edge ' + name)
        defs += f'<linearGradient id="{name}">{ink}{stop(1, "#3366cc")}</linearGradient>'
    return (f'''<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1"
        width="122" height="22" proof:color-mode="RGB"><defs>{defs}</defs>
        <g fill="#eeeeee" transform="translate(3 3)">
          <rect width="14" height="14" stroke="url(#zero)" stroke-width="0"/>
          <rect x="20" width="14" height="14" stroke="url(#clear)" stroke-opacity="0"/>
          <rect x="40" width="14" height="14" fill="url(#empty)" fill-opacity="0" stroke="#3366cc"/>
          <rect x="60" width="14" height="14" stroke="url(#hairline)" stroke-width="0"
                style="-inkscape-stroke:hairline"/>
          <g stroke="url(#shared)" stroke-width="0">
            <rect id="idle" x="80" width="14" height="14"/>
            <rect id="painted" x="100" width="14" height="14" stroke-width="2"/>
          </g>
        </g></svg>''', ('hairline', 'shared'))


def inherited_limits():
    # Each unsupported shape has its own name so no other warning can hide its loss.
    cases = {
        'fading': ('', '', .4),
        'outline': ('', 'stroke="#3366cc"', 1),
        'hairline': ('', 'stroke="#3366cc" stroke-width="0" style="-inkscape-stroke:hairline"', 1),
        'overprint': ('', 'proof:overprint="fill"', 1),
        'group-overprint': ('proof:overprint="fill"', '', 1),
        'masked': ('mask="url(#mask)"', '', 1),
        'isolated': ('style="isolation:isolate"', '', 1),
        'translucent': ('opacity=".5"', '', 1),
        'keyword-translucent': ('opacity=".5"', 'fill="inherit"', 1),
        # The hidden clone below gives this child a Form of its own.
        # Its gradient still comes from the group.
        'linked-translucent': ('opacity=".5"', 'id="linked"', 1),
        'blended': ('style="mix-blend-mode:multiply"', '', 1),
    }
    defs = '<mask id="mask"><rect width="8" height="14" fill="white"/></mask>'
    art = ''
    for i, (name, (parent, attrs, last)) in enumerate(cases.items()):
        ink = stop(0, (RED, 1)).replace(RED, 'Edge ' + name)
        defs += f'<linearGradient id="g{i}">{ink}{stop(1, "#3366cc", opacity=last)}</linearGradient>'
        art += (f'<g transform="translate({i * 20 + 2} 2)" fill="url(#g{i})" {parent}>'
                f'<rect width="14" height="14" {attrs}/></g>')
    art += '<use xlink:href="#linked" display="none"/>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            'xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'width="{20 * len(cases)}" height="20" proof:color-mode="RGB"><defs>{defs}</defs>{art}</svg>'), cases


def forms(obj):
    for ref in obj.get('/Resources', {}).get('/XObject', {}).values():
        form = ref.get_object()
        if form.get('/Subtype') == '/Form':
            yield form
            yield from forms(form)


def ink_operands(pdf):
    """Read the two endpoints of each printed interval, in paint order even for a reversed midpoint."""
    page, = PdfReader(pdf).pages
    shading, = [ref.get_object()['/Shading'] for obj in (page, *forms(page))
                for ref in obj.get('/Resources', {}).get('/Pattern', {}).values()]
    space = shading['/ColorSpace']
    names = [space[1]] if space[0] == '/Separation' else space[1]
    function = shading['/Function']
    pieces = function.get('/Functions', [function])
    encode = function.get('/Encode', [0, 1])
    intervals = []
    for i, ref in enumerate(pieces):
        piece = ref.get_object()
        if piece['/FunctionType'] != 2 or encode[2*i:2*i+2] not in ([0, 1], [1, 0]):
            raise AssertionError(f'{pdf.name}: unexpected ink function or encoding')
        ends = [list(map(float, piece[key])) for key in ('/C0', '/C1')]
        intervals.append(ends[::-1] if encode[2*i] else ends)
    return shading['/ShadingType'], space[0], names, intervals


def check_coverage(pdf, opened, stops, radial):
    """Inspect opacity functions directly. Rendered 8-bit pixels cannot distinguish these stops."""
    page, = PdfReader(pdf).pages
    masks = [s.get_object()['/SMask']['/G'] for obj in (page, *forms(page))
             for s in obj.get('/Resources', {}).get('/ExtGState', {}).values()
             if s.get_object().get('/SMask', '/None') != '/None']
    mask, = masks
    shading, = [p.get_object()['/Shading'] for obj in (mask, *forms(mask))
                for p in obj.get('/Resources', {}).get('/Pattern', {}).values()]
    assert shading['/ColorSpace'] == '/DeviceGray' and shading['/ShadingType'] == (3 if radial else 2)
    f = shading['/Function']
    pieces = [piece.get_object() for piece in f['/Functions']]
    assert f['/FunctionType'] == 3 and all(piece['/FunctionType'] == 2 for piece in pieces)
    assert f['/Encode'] == [0, 1] * len(pieces)
    # Compare at the editor's SPIScale24 precision, accounting for the
    # float used when a CSS opacity is read.
    def units(value):
        return round(c_float(float(value)).value * 0xff0000)

    expected = [(offset, units(alpha)) for offset, _, _, alpha in stops]
    wanted = [(a, b) for a, b in zip(expected, expected[1:]) if a[0] < b[0]]
    bounds = [0, *map(float, f['/Bounds']), 1]
    actual = [((bounds[i], units(piece['/C0'][0])), (bounds[i+1], units(piece['/C1'][0])))
              for i, piece in enumerate(pieces)]
    assert actual == wanted, ('printed mask', actual, wanted)
    kind = 'radialGradient' if radial else 'linearGradient'
    gradients = ElementTree.parse(opened).findall('.//{*}' + kind)
    def style(stop):
        return dict(field.split(':', 1) for field in stop.get('style', '').split(';') if ':' in field)

    white, = [group for group in gradients if len(group) and
              all(style(s).get('stop-color') == '#ffffff' for s in group)]
    # SPStop stores the offset as a float. A PDF decimal such as .75
    # may be spelled .7500000000000001 in the intermediate SVG.
    recovered = [(c_float(float(s.get('offset', 0))).value, units(style(s)['stop-opacity'])) for s in white]
    assert recovered == expected, ('reopened coverage', recovered, expected)


def check_narrow_bounds(pdf, stops):
    """Six decimal places merge the middle stops and erase both end slivers."""
    reader = PdfReader(pdf)
    streams = {stream for stream, index in reader.xref_objStm.values()}
    data = [pdf.read_bytes(), *(reader.get_object(s).get_data() for s in streams)]
    # Read actual tokens. PDF real numbers cannot use an exponent.
    tokens, = [row.split() for source in data for row in re.findall(rb'/Bounds\s*\[([^\]]*)\]', source)]
    if not all(re.fullmatch(rb'[+-]?(?:\d+\.?\d*|\.\d+)', n) for n in tokens):
        raise AssertionError(f'invalid PDF bounds {tokens}')
    bounds = list(map(float, tokens))
    # SPStop stores offsets as floats. The two endpoint slivers must
    # leave room for the nearest interior stops without moving them.
    interior = sorted({c_float(x).value for x, _ in stops if 0 < x < 1})
    if (len(bounds) != len(interior) + 2 or bounds[1:-1] != interior or
            not all(a < b for a, b in zip([0, *bounds], [*bounds, 1]))):
        raise AssertionError(f'expected distinct stops around {interior}, got {bounds}')
    return bounds


def profiled_outline(svg, pdf, outline):
    """A native RGB document reopens tagged. Check the actual stroke's channels and profile."""
    profile = ElementTree.parse(svg).find('.//{*}color-profile')
    if profile is None:
        return False
    icc = b64decode(profile.get('{http://www.w3.org/1999/xlink}href').split(',', 1)[1])
    reader = PdfReader(pdf)
    expected = bytes.fromhex(outline[1:])

    for form in forms(reader.pages[0]):
        space = None
        for values, op in ContentStream(form, reader).operations:
            if op == b'CS':
                space = form['/Resources']['/ColorSpace'][values[0]]
            if op == b'SCN' and space and space[0] == '/ICCBased':
                stream = space[1].get_object()
                return (stream['/N'] == len(values) == 3 and stream.get_data() == icc and
                        all(abs(channel / 255 - float(value)) <= 1e-6 for channel, value in zip(expected, values)))
    return False


def radial_limits():
    """These foci would need a clamp or an inner circle. Also reject a missing radius or axis."""
    cases = {
        'circle': 'fr=".1"',
        'rim': 'fx="1"',
        'outside': 'fx="1.1"',
        'near': 'fx=".9999"',
        'zero': 'r="0"',
        'flat': 'gradientTransform="scale(1 0)"',
    }
    defs = art = ''
    for i, (name, params) in enumerate(cases.items()):
        ink = stop(0, (RED, 1)).replace(RED, 'Edge ' + name)
        defs += f'<radialGradient id="g{i}" {params}>{ink}{stop(1, "#3366cc")}</radialGradient>'
        art += f'<rect x="{i * 20}" width="14" height="14" fill="url(#g{i})"/>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
            f'width="125" height="20" proof:color-mode="RGB"><defs>{defs}</defs>{art}</svg>'), cases


def capture(home, env, label, command, timeout=120):
    # A Windows helper can inherit the editor's output handles and keep
    # a pipe open after the editor exits. Wait for the command itself.
    command = [str(c) for c in command]
    with TemporaryFile(dir=home) as out, TemporaryFile(dir=home) as err:
        try:
            result = subprocess.run(command, env=env, stdout=out, stderr=err,
                                    timeout=timeout, stdin=subprocess.DEVNULL)
        except subprocess.TimeoutExpired as exc:
            out.seek(0)
            err.seek(0)
            log = out.read() + err.read()
            (home / (label + '.log')).write_bytes(log)
            target = next((Path(c.split('=', 1)[1]) for c in command
                           if c.startswith(('--export-filename=', '-sOutputFile='))), None)
            state = ''
            if target:
                size = f'{target.stat().st_size} bytes' if target.is_file() else 'absent'
                state = f', {target.name} {size}'
                if target.suffix == '.pdf' and target.is_file():
                    with target.open('rb') as stream:
                        stream.seek(max(0, target.stat().st_size - 128))
                        state += ', PDF end marker ' + ('present' if b'%%EOF' in stream.read() else 'absent')
            tail = log[-500:].decode('utf-8', 'replace')
            raise TimeoutError(f'{label} exceeded {timeout}s{state}: {tail}') from exc
        out.seek(0)
        err.seek(0)
        result.stdout, result.stderr = out.read(), err.read()
    (home / (label + '.log')).write_bytes(result.stdout + result.stderr)
    return result


def main():
    parser = argparse.ArgumentParser()
    for key in ('inkscape', 'dll-dir', 'data-dir', 'gs', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--only', help='a regular expression: the controls to run')
    parser.add_argument('--jobs', type=int, default=1, help='number of controls to run at once')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    # Without the unit table a page measured in points can become enormous.
    units = args.data_dir / 'inkscape' / 'ui' / 'units.xml'
    if not units.is_file():
        parser.error(f'--data-dir must be the installed share directory. Missing {units}')
    controls = {**CASES, **OPACITY_CASES, **DASH_CASES, **INHERITED_CASES, **STOP_CASES} if args.only else CASES
    selected = [name for name in controls if not args.only or re.search(args.only, name)]
    if not selected:
        parser.error('no matching controls')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)

    def check(name):
        stops, options = controls[name]
        home = out / name
        home.mkdir()
        # Each command opens its own document. Skip the startup probe of
        # the desktop editor's application ID, including on Windows workers.
        env = dict(os.environ, LANG='C', LC_ALL='C', INKSCAPE_PROFILE_DIR=str(home / 'profile'),
                   INKSCAPE_APP_ID_TAG=f'GradientCheck{os.getpid()}',
                   INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ['PATH'])
        wrong = []

        def run(label, *command):
            r = capture(home, env, label, command)
            if r.returncode:
                raise AssertionError(label + ': ' + r.stderr.decode('utf-8', 'replace')[-500:])
            return r.stdout + r.stderr

        def expect(ok, what, *detail):
            if not ok:
                wrong.append(' '.join(map(str, (what, *detail))))

        def check_dash_tokens(pdf, expected):
            # Check raw PDF numbers before any reader normalizes them. The
            # last value in each row is the phase, after the dash array.
            page, = PdfReader(pdf).pages
            rows = []
            for stream in [page.get_contents(), *forms(page)]:
                for lengths, phase in re.findall(rb'\[([^\[\]]*)\]\s+(\S+)\s+d\b', stream.get_data()):
                    tokens = [*lengths.split(), phase]
                    if not all(re.fullmatch(rb'[+-]?(?:\d+\.?\d*|\.\d+)', n) for n in tokens):
                        expect(False, pdf.name, 'invalid PDF dash number', tokens)
                        return
                    rows.append(tuple(map(float, tokens)))
            expect(len(rows) == len(expected) and
                   all(len(row) == len(want) and all(isclose(a, b, rel_tol=2e-15) for a, b in zip(row, want))
                       for row, want in zip(sorted(rows), sorted(expected))), pdf.name, 'PDF dashes and phase', rows)

        def process_only(pdf, label):
            run(label, args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiffsep',
                '-r72', f"-sOutputFile={home / (label + '.tif')}", pdf)
            found = {p.stem for p in home.glob(label + '(*).tif')}
            expect(found == {f'{label}({plate})' for plate in PROCESS}, 'unexpected plates on fallback page', found)

        if options.get('exact_coverage'):
            original, pdf, opened = [home / f for f in ('original.svg', 'first.pdf', 'opened.svg')]
            original.write_text(svg(stops, options), encoding='utf-8')
            run('print', args.inkscape, original, f'--export-filename={pdf}')
            run('open', args.inkscape, pdf, f'--export-filename={opened}')
            check_coverage(pdf, opened, stops, options.get('radial'))
            return

        if options.get('precision'):
            original, pdf, opened, again = [home / f for f in ('original.svg', 'first.pdf', 'opened.svg', 'again.pdf')]
            original.write_text(svg(stops, options), encoding='utf-8')
            run('print', args.inkscape, original, f'--export-filename={pdf}')
            if options.get('positions'):
                bounds = check_narrow_bounds(pdf, stops)
                if not options.get('linked_stops'):
                    return
            run('open', args.inkscape, pdf, f'--export-filename={opened}')
            run('print-again', args.inkscape, opened, f'--export-filename={again}')

            proof = '{urn:x-proof:document:1}'
            tags = ElementTree.parse(opened).findall('.//{*}stop')
            actual = [(float(s.get('offset', 0)), s.get(proof + 'ink'), float(s.get(proof + 'ink-tint', 1)))
                      for s in tags]
            if options.get('positions'):
                # The PDF gives the endpoint colours their own narrow constant intervals.
                # All the distinct knots must survive to the precision SPStop can hold.
                reprinted = check_narrow_bounds(again, stops)
                expect(reprinted == [c_float(x).value for x in bounds], 'reprinted bounds', reprinted, 'from', bounds)
                start, end = bounds[0], bounds[-1]
                stops = [stops[0], (start, stops[0][1]), (start, stops[1][1]), *stops[2:-2],
                         (end, stops[-2][1]), (end, stops[-1][1]), stops[-1]]
                stops = [(c_float(x).value, colour) for x, colour in stops]
                actual = [(c_float(x).value, ink, tint) for x, ink, tint in actual]
            want = [(offset, *(colour if colour != CYAN else (None, 1))) for offset, colour, *_ in stops]
            # Poppler can parse a decimal a few double precision steps away
            # from Python. Keep exact offsets, ink IDs and both PDF arrays.
            same = len(actual) == len(want) and all(
                a[:2] == b[:2] and isclose(a[2], b[2], rel_tol=2e-15, abs_tol=0)
                for a, b in zip(actual, want))
            expect(same, 'reopened stops', actual, 'expected', want)

            mixed = not one_ink(stops)
            names = ['/' + stops[0][1][0]] + (['/Cyan'] if mixed else [])
            values = [[0, 1] if c == CYAN else [c[1], 0] if mixed else [c[1]] for _, c, *_ in stops]
            intervals = [values[i:i+2] for i in range(len(stops) - 1) if stops[i][0] < stops[i+1][0]]
            expected = (3 if options.get('radial') else 2, '/DeviceN' if mixed else '/Separation', names, intervals)
            for path in (pdf, again):
                got = ink_operands(path)
                expect(got == expected, path.name, 'printed ink operands', got, 'expected', expected)
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return

        if mode := options.get('pair_mode'):
            # The second gradient uses the same CMYK-defined ink. Only a second
            # marked pair should allow all the CMYK alternates to be discounted.
            end = '#996633' if mode == 'RGB' else (RED, .65)
            pages = ''
            if options.get('pair_pages'):
                pages = ('<sodipodi:namedview xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" '
                         'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape">'
                         '<inkscape:page x="0" y="0" width="100" height="40"/>'
                         '<inkscape:page x="0" y="40" width="100" height="40"/></sodipodi:namedview>')
            original = home / 'same-ink.svg'
            original.write_text(
                '<svg xmlns="http://www.w3.org/2000/svg" xmlns:proof="urn:x-proof:document:1" '
                f'width="100" height="80" proof:color-mode="RGB">{pages}<defs>'
                f'<radialGradient id="a">{stop(0, (RED, 1))}{stop(1, "#3366cc")}</radialGradient>'
                f'<linearGradient id="b">{stop(0, (RED, .2))}{stop(1, end)}</linearGradient></defs>'
                '<rect width="100" height="40" fill="url(#a)"/>'
                '<rect width="100" height="40" y="40" fill="url(#b)"/></svg>', encoding='utf-8')
            pdf = home / 'same-ink.pdf'
            opened = home / 'opened.svg'
            log = run('print', args.inkscape, original, f'--export-filename={pdf}')
            expect(b'lost their plates' not in log, 'lost ink plate')
            run('open', args.inkscape, pdf, *(['--pages=all'] if pages else []), f'--export-filename={opened}')
            root = ElementTree.parse(opened).getroot()
            proof = '{urn:x-proof:document:1}'
            gradients = [g for g in root.iter() if g.tag.endswith('Gradient') and len(g) > 1]
            inks = [g for g in gradients if all(s.get(proof + 'ink') == RED for s in g)]
            # An entire drawing Form can be referenced on both PDF pages.
            count = len(inks) >= 2 and len(gradients) == 2 * len(inks) if pages else (
                len(inks) == 2 and len(gradients) == (4 if mode == 'RGB' else 3))
            expect(count,
                   'wrong number of ink and total gradients', len(inks), len(gradients))
            expect(root.get(proof + 'color-mode') == mode, 'expected', mode, 'got', root.get(proof + 'color-mode'))
            if pages:
                again = home / 'again.pdf'
                log = run('reprint', args.inkscape, opened, f'--export-filename={again}')
                expect(b'lost their plates' not in log, 'lost ink on reprint')
                for label, path in (('original', pdf), ('reprint', again)):
                    printed = PdfReader(path).pages
                    expect(len(printed) == 2 and all('/Group' not in page or
                           page['/Group'].get('/CS') != '/DeviceCMYK' for page in printed),
                           label, 'expected two pages without CMYK blending')
                    run(label + '-plates', args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER',
                        '-sDEVICE=tiffsep', '-r96', f'-sOutputFile={home / (label + "-%d.tif")}', path)
                    for number, expected in ((1, 250), (2, 25)):
                        with Image.open(home / f'{label}-{number}({RED}).tif') as image:
                            ink = 255 - image.convert('L').getpixel((50, 20))
                        expect(abs(ink - expected) < 10, label, 'spot at page centre', number, ink)

                # A second page that cannot qualify must also disqualify the
                # first. A page-specific condition need not carry an ICC blob.
                for reason in ('cmyk-group', 'page-intent', 'no-pair'):
                    other = home / f'{reason}.pdf'
                    result = home / f'{reason}.svg'
                    writer = PdfWriter()
                    reader = PdfReader(pdf)
                    writer.add_page(reader.pages[0])
                    if reason == 'no-pair':
                        writer.add_blank_page(width=75, height=30)
                    else:
                        page = writer.add_page(reader.pages[1])
                        if reason == 'cmyk-group':
                            page[NameObject('/Group')] = DictionaryObject({
                                NameObject('/S'): NameObject('/Transparency'), NameObject('/CS'): NameObject('/DeviceCMYK')})
                        else:
                            page[NameObject('/OutputIntents')] = ArrayObject([DictionaryObject({
                                NameObject('/S'): NameObject('/GTS_PDFX'),
                                NameObject('/OutputConditionIdentifier'): TextStringObject('Test Press')})])
                    writer.write(other)
                    run(reason, args.inkscape, other, '--pages=all', f'--export-filename={result}')
                    expect(ElementTree.parse(result).getroot().get(proof + 'color-mode') == 'CMYK',
                           reason, 'should keep ordinary CMYK inference')
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return

        if options.get('boundaries'):
            if options.get('dash_phase'):
                # At four native decimal places one phase disappears and
                # another moves. With exact phases a tiny gap vanishes
                # and an ordinary dash rounds on every repeat.
                source, cases = boundaries({
                    'tiny': ('stroke="#3366cc" stroke-dasharray="2 1" stroke-dashoffset=".000001"', ''),
                    'rounded': ('stroke="#3366cc" stroke-dasharray="2 1" stroke-dashoffset="1.23456"', ''),
                    'gap': ('stroke="#3366cc" stroke-dasharray="2 .0000014" stroke-dashoffset="2"', ''),
                    'length': ('stroke="#3366cc" stroke-dasharray="1.23456 1" stroke-dashoffset="2"', ''),
                })
            elif options.get('inactive'):
                source, cases = inactive_paints()
            elif options.get('inherited_limits'):
                source, cases = inherited_limits()
            elif options.get('opacity_limits'):
                source, cases = opacity_limits()
            else:
                source, cases = radial_limits() if options.get('radial') else boundaries()
            original = home / 'boundaries.svg'
            original.write_text(source, encoding='utf-8')
            pdf = home / 'boundaries.pdf'
            log = run('print', args.inkscape, original, f'--export-filename={pdf}')
            warnings = [line for line in log.splitlines() if b'lost their plates' in line]
            for case in cases:
                expect(any(('Edge ' + case).encode() in line for line in warnings), 'missing fallback for', case)
            if options.get('dash_phase'):
                check_dash_tokens(pdf, [(2, 1, .000001), (2, 1, 1.23456), (2, .0000014, 2), (1.23456, 1, 2)])
            if options.get('inactive'):
                expect(len(warnings) == 2 and any(b'[painted]' in line and b'Edge shared' in line for line in warnings),
                       'warnings for unused paints', warnings)
                reader = PdfReader(pdf)
                page, = reader.pages
                streams = [page.get_contents(), *(ContentStream(f, reader) for f in forms(page))]
                patterns = [op for stream in streams for args, op in stream.operations
                            if op in (b'SCN', b'scn') and args and isinstance(args[-1], str)]
                expect(patterns == [b'SCN', b'SCN'], 'unexpected patterns for unused paints', patterns)
            process_only(pdf, 'separate')
            if 'clip-nested-fade' in cases:
                # The intersection on the nested case is 4..10 by 0..10.
                # A refusal must leave both clips in place on the process fill.
                run('fallback', args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m',
                    '-r384', f"-sOutputFile={home / 'fallback.png'}", pdf)
                with Image.open(home / 'fallback.png') as page:
                    for case, x, y, shown in [('clip-nested-fade', 2, 6, False), ('clip-nested-fade', 7, 6, True),
                                              ('clip-nested-fade', 12, 6, False), ('clip-nested-fade', 7, 12, False),
                                              ('clip-nested-fill-outline', 0, 6, False), ('clip-nested-fill-outline', 7, 6, True),
                                              ('clip-nested-fill-outline', 14, 6, False),
                                              ('clip-nested-mask', 6, 6, True), ('clip-nested-mask', 9, 6, False),
                                              ('clip-faded', 4, 6, True), ('clip-faded', 12, 6, False)]:
                        pixel = page.getpixel(((20 * list(cases).index(case) + x) * 4, y * 4))
                        expect((min(pixel) < 245) == shown, 'fallback clip', case, x, y, pixel)
            if wrong:
                raise AssertionError(' | '.join(wrong))
            return

        inks = [s[1][0] for s in stops if len(s[1]) == 2]
        spots = [ink for ink in dict.fromkeys(inks) if ink != 'All']
        spread = options.get('spread')
        # The centreline alone cannot distinguish a circle from an ellipse or an axial ramp.
        radial_pair = options.get('radial') and options.get('paired')
        rows = (-8, 0, 8) if radial_pair else (0,)
        samples = [(i, dy) for dy in rows for i in range(SAMPLES)]

        def inside(i):
            return 'clip' not in options or options['clip'][0] < position(i) < options['clip'][1]

        def place(i, dy):
            """Where along the stops that sample is, or None too near where they start again."""
            x, y = position(i) - X0, dy / options.get('aspect', 1)
            if 'focus' in options:
                # In gradient space the centre moves from F to (0, 0) as the radius
                # grows from zero to R. Solve |P - F + tF| = tR for its positive root.
                fx, fy = options['focus']
                x, y = x - fx, y - fy
                a = LENGTH ** 2 - fx ** 2 - fy ** 2
                b = x * fx + y * fy
                return (b + sqrt(b * b + a * (x * x + y * y))) / a
            distance = hypot(x, y)
            t = distance / (LENGTH / 4 if spread else LENGTH)
            if spread:
                turn, t = divmod(t, 1)
                if min(t, 1 - t) < 0.03:
                    return None
                return 1 - t if spread == 'reflect' and turn % 2 else t
            return t

        def check_outline(im, scale, label):
            if not options.get('outline'):
                return
            # Both halves of the stroke, in and out of the gradient's clip.
            # Neither Multiply nor the spot plate should remain underneath.
            def pixel(x, y):
                p = im.getpixel((round(x * scale), round(y * scale)))
                return p if isinstance(p, tuple) else (p,)
            solid, backdrop = pixel(6, 110), pixel(6, 60)
            if options.get('dashed'):
                # Measure both directions around the rectangle. Stay 2 pt
                # clear of dash ends while still detecting a missing phase.
                height = 40 if radial_pair else 42
                for x in range(24, 216):
                    for distance, outer, inner in ((x - 12, 38, 42), (216 + height + 228 - x, 82, 78)):
                        phase = (distance + 3) % 24
                        if phase % 12 not in (2, 6, 10):
                            continue
                        on = phase < 12
                        for y, reference in ((outer, solid if on else backdrop), (inner, solid if on else pixel(x, 60))):
                            if not on and y == inner and radial_pair:
                                continue  # Only an axial ramp is constant down this column.
                            far = max(abs(a - b) for a, b in zip(reference, pixel(x, y)))
                            if far > 2:
                                expect(False, label, 'dash' if on else 'gap', x, y, 'off by', far)
                                return
                return
            far = max(abs(a - b) for i in range(SAMPLES) for y in (38, 42, 78, 82)
                      for a, b in zip(solid if inside(i) else backdrop, pixel(position(i), y)))
            expect(far <= 2, label, 'outline unlike the solid patch by', far)

        def plates(pdf, label, near=2):
            if options.get('scaled') and label in ('first', 'native-page'):
                check_dash_tokens(pdf, [(.0005004, .0004996, .011, .012, .003)])
            if options.get('zero_width'):
                # A PDF stroke at width zero prints as a device hairline.
                # The centreline colour samples below cannot detect it.
                reader = PdfReader(pdf)
                page = reader.pages[0]
                streams = [page.get_contents(), *(ContentStream(f, reader) for f in forms(page))]
                expect(not any(op in (b'S', b's', b'B', b'B*', b'b', b'b*')
                               for stream in streams for _, op in stream.operations), label, 'unexpected stroke')
            folder = home / (label + '-plates')
            folder.mkdir()
            # Ghostscript approximates a curved shading in device space. At 144 dpi even a
            # single exact Type 2 can miss by five levels. Render just the scanline band at
            # high resolution, keeping the same 40 positions and two-level tolerance.
            curved = any(len(s) > 2 and s[2] for s in stops)
            resolution = 320 if curved else 8 if radial_pair else 2
            crop = ['-g76800x8', '-dFIXEDMEDIA', '-c', '<</PageOffset [0 79.9875]>> setpagedevice', '-f'] if curved else []
            run(label + '-separate', args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=tiffsep',
                f'-r{resolution * 72}', f"-sOutputFile={folder / 'p.tif'}", *crop, pdf)
            for plate in (*PROCESS, *spots):
                path = next((p for p in (folder / f'p({plate}).tif', folder / f"p({quote(plate, safe=' ')}).tif") if p.exists()), None)
                if not path:
                    expect(False, label, 'has no plate', plate)
                    continue
                with Image.open(path) as im:
                    im = im.convert('L')
                    check_outline(im, resolution, label + ' ' + plate)
                    if options.get('text'):
                        darkest = 255 - im.getextrema()[0]
                        expect((darkest > 200) == (plate in spots), label, 'type on the plate', plate, darkest)
                        continue
                    def amounts(y):
                        return [255 - im.getpixel((round(position(i) * resolution), 4 if curved else (y + dy) * resolution))
                                for i, dy in samples]

                    found = amounts(60)
                    if options.get('paired'):
                        reference = amounts(110)
                        # The control ramp isn't clipped. Outside the vertical
                        # cuts both inks and the outline must leave the bare
                        # backdrop, also when it is partially transparent.
                        backdrop = 255 - im.getpixel((6 * resolution, 60 * resolution))
                        outside = [a for (i, _), a in zip(samples, found) if not inside(i)]
                        if outside:
                            expect(all(a == (backdrop if plate in PROCESS else 0) for a in outside),
                                   label, plate, 'paint outside clip', min(outside), max(outside), backdrop)
                        if plate in PROCESS:
                            far = max(abs(a - b) for (i, _), a, b in zip(samples, found, reference) if inside(i))
                            expect(far <= near, label, plate, 'unlike the process-only ramp by', far)
                            continue
                        expect(max(reference) == 0, label, 'spot ink on the process-only ramp', plate)
                worst = (0, None)
                for (i, dy), amount in zip(samples, found):
                    if not inside(i) or (t := place(i, dy)) is None or any(abs(t - s[0]) < 0.02 for s in stops if name == 'hard-edge'):
                        continue
                    here = ramp(stops, t)
                    want = 255 * (here.get('All', 0) if 'All' in inks else here.get(plate, 0))
                    want *= coverage(options)
                    worst = max(worst, (abs(amount - want), (i, dy, amount, round(want))), key=lambda w: w[0])
                expect(worst[0] <= near, label, 'plate', plate, 'off by', round(worst[0], 1), worst[1])

        def looks(source, label, ghostscript=False):
            png = home / (label + '.png')
            if ghostscript:
                run(label, args.gs.resolve(), '-q', '-dNOPAUSE', '-dBATCH', '-dSAFER', '-sDEVICE=png16m',
                    '-r144', f'-sOutputFile={png}', source)
            else:
                run(label, args.inkscape, source, '--export-background=white', '--export-dpi=192', f'--export-filename={png}')
            with Image.open(png) as im:
                im = im.convert('RGB')
                scale = im.width / 240
                check_outline(im, scale, label)
                row = [im.getpixel((round(position(i) * scale), round((60 + dy) * scale))) for i, dy in samples]
                if 'clip' in options:
                    backdrop = im.getpixel((round(6 * scale), round(60 * scale)))
                    expect(all(p == backdrop for (i, _), p in zip(samples, row) if not inside(i)),
                           label, 'paint outside clip')
                if swatch_control(stops, options):
                    under = [im.getpixel((round(position(i) * scale), round(110 * scale))) for i in range(SAMPLES)]
                    far = max(max(abs(a - b) for a, b in zip(p, q)) for p, q in zip(row, under))
                    expect(far <= 3, 'unlike the swatches of its tints by', far)
            return row

        def alike(row, first, label):
            if not options.get('text') and not spread:
                far = max(max(abs(a - b) for a, b in zip(p, q)) for p, q in zip(row, first))
                expect(far <= 4, label, 'looks different by', far)

        def kept(path):
            """The stops of the gradient as (ink, tint, midpoint) with their offsets."""
            # A separate opacity mask can come first in defs.
            proof = '{urn:x-proof:document:1}'
            vectors = (v.findall('{http://www.w3.org/2000/svg}stop') for v in ElementTree.parse(path).iter())
            tags = next((v for v in vectors if len(v) > 1 and any(proof + 'ink' in s.attrib for s in v)), [])
            best = [{k.replace(proof, 'proof:'): v for k, v in tag.attrib.items()} for tag in tags]
            return [(round(float(s.get('offset', 0)), 3), s.get('proof:ink'), round(float(s.get('proof:ink-tint', 1)), 3) if 'proof:ink' in s else None,
                     round(float(s.get('proof:gradient-midpoint', 0.5)), 3)) for s in best]

        def check_opacity_group(path):
            """The group alone keeps the opacity, and its only path has the mixed gradient itself."""
            ns, proof = '{http://www.w3.org/2000/svg}', '{urn:x-proof:document:1}'
            tree = ElementTree.parse(path)

            def look(node):
                css = (part.split(':', 1) for part in node.get('style', '').split(';') if ':' in part)
                return {**node.attrib, **{key.strip(): value.strip() for key, value in css}}

            # Loose artwork reopens in a layer, which is a <g> too.
            groups = [g for g in tree.iter(ns + 'g')
                      if '{http://www.inkscape.org/namespaces/inkscape}groupmode' not in g.attrib]
            found = [[child.tag for child in g] for g in groups]
            if found != [[ns + 'path']]:
                expect(False, 'native artwork is not one group with one path', found)
                return
            group, shape = look(groups[0]), look(groups[0][0])
            expect(isclose(float(group.get('opacity', 1)), options['opacity'], abs_tol=1e-4) and 'fill' not in group,
                   'native group lost its opacity or gained a fill', group)
            expect(float(shape.get('opacity', 1)) == float(shape.get('fill-opacity', 1)) ==
                   float(shape.get('stroke-opacity', 1)) == 1, 'native path also has transparency', shape)
            expect((shape.get('stroke', 'none') != 'none') == bool(options.get('outline')),
                   'native path gained or lost its outline', shape)
            plain = {'clip-path': 'none', 'mask': 'none', 'filter': 'none', 'mix-blend-mode': 'normal', 'isolation': 'auto'}
            for node in (group, shape):
                expect(all(node.get(key, value) == value for key, value in plain.items()) and
                       not any(key.startswith((proof + 'overprint', proof + 'knockout')) for key in node),
                       'native group or path gained an effect', node)
            # Follow this path's paint. kept() takes the first mixed gradient in the file.
            ids = {node.get('id'): node for node in tree.iter()}
            server = re.match(r'url\(["\']?#([^"\')]+)', shape.get('fill', ''))
            vector = ids.get(server[1]) if server else None
            if vector is not None and vector.find(ns + 'stop') is None:
                vector = ids.get(vector.get('{http://www.w3.org/1999/xlink}href', '#')[1:])
            inks = [s.get(proof + 'ink') for s in vector.findall(ns + 'stop')] if vector is not None else []
            expect(inks == [s[1] for s in want], 'native path does not have the mixed gradient', inks)

        original = home / 'original.svg'
        original.write_text(svg(stops, options), encoding='utf-8')
        first = looks(original, 'screen')
        pdf = home / 'first.pdf'
        said = run('print', args.inkscape, original, f'--export-filename={pdf}')
        lost = b'lost their plates' in said
        expect(lost == bool(options.get('converted')), 'said' if lost else 'did not say', 'that the inks lost their plates')
        missing = options.get('stop_label') == 'missing'
        if options.get('stop_label'):
            warnings = [line for line in said.splitlines() if b'unreadable ink definitions' in line]
            expect(len(warnings) == int(missing) and
                   all(b'Former Ink' in line and RED.encode() not in line for line in warnings),
                   'wrong warning for the process stop', warnings)
        if options.get('converted'):
            process_only(pdf, 'separate')
        else:
            plates(pdf, 'first')
        want = [(round(s[0], 3), s[1][0] if len(s[1]) == 2 else None, round(s[1][1], 3) if len(s[1]) == 2 else None,
                 round((s[2] if len(s) > 2 else None) or 0.5, 3)) for s in stops] if not options.get('converted') else None

        # The PDF opened again. A fading gradient's opacity comes back as a mask.
        if not options.get('converted'):
            opened = home / 'opened.svg'
            run('open', args.inkscape, pdf, f'--export-filename={opened}')
            if options.get('paired'):
                # The two PDF shadings open as two paints. Native records below
                # must still have the single editable gradient with mixed stops.
                mode = ElementTree.parse(opened).getroot().get('{urn:x-proof:document:1}color-mode')
                expect(mode == 'RGB', 'CMYK spot alternate changed the document mode to', mode)
                expect([s[1] for s in kept(opened) if s[1]] == spots * len(stops),
                       'missing separation ramp in the opened PDF', kept(opened))
            elif name not in ('hard-edge', 'inside', 'paper') and not spread:
                expect(kept(opened) == want, 'stops from the PDF', kept(opened), 'not', want)
            if name != 'text':
                row = looks(opened, 'opened')
                # The CMYK PDF carries a converted alternate for a Lab spot. Compare the
                # reopened ramp with its own reopened swatches above, and its plate below.
                if name != 'lab':
                    alike(row, first, 'the opened PDF')
            again = home / 'again.pdf'
            run('print-again', args.inkscape, opened, f'--export-filename={again}')
            plates(again, 'again')

        ai = home / 'saved.ai'
        separate_fill = options.get('outline') and options.get('fill_opacity', 1) < 1
        if spread or 'All' in inks or options.get('text') or missing or separate_fill:
            r = capture(home, env, 'refusal', (args.inkscape, original, NATIVE, f'--export-filename={ai}'))
            reason = b'Registration in gradients' if 'All' in inks else b'repeating or reflected gradients'
            if options.get('text'):
                reason = b'gradients on type'
            if missing:
                reason = b'spot ink stops without a definition'
            if separate_fill:
                # The editable writer needs an appearance for this combination.
                # Still compare the two actual PDFs in an independent viewer.
                reason = b'separate fill and stroke transparency'
                proof = looks(pdf, 'proof-first', ghostscript=True)
                alike(looks(again, 'proof-again', ghostscript=True), proof, 'Ghostscript again')
            expect(reason in r.stdout + r.stderr and not ai.exists(), 'expected refusal', reason.decode())
        else:
            saved = run('save', args.inkscape, original, NATIVE, f'--export-filename={ai}')
            expect((b'lost their plates' in saved) == bool(options.get('converted')), 'wrong .ai plate warning')
            if options.get('converted'):
                process_only(ai, 'native-page')
            back = home / 'reopened.svg'
            text = run('reopen', args.inkscape, ai, f'--export-filename={back}')
            expect(b'PDF page' not in text, 'the .ai opened as its PDF page')
            if want and name != 'inside':
                expect(kept(back) == want, 'stops from the .ai', kept(back), 'not', want)
            if 'clip' in options:
                expect(sum('clip-path' in n.attrib for n in ElementTree.parse(back).iter()) == 1,
                       'native gradient lost its editable clip')
            if options.get('opacity_group'):
                check_opacity_group(back)
            if outline := options.get('outline'):
                # A split path could print the right plates but lose the
                # editable outline on the native gradient object.
                styles = [dict(part.split(':', 1) for part in node.get('style', '').split(';') if ':' in part)
                          for node in ElementTree.parse(back).iter('{http://www.w3.org/2000/svg}path')]
                outlines = [s for s in styles if s.get('fill', '').startswith('url(') and s.get('stroke') == outline
                            and float(s.get('stroke-width', 0)) == 8]
                expect(outlines, 'native gradient path lost its outline')
                if options.get('dashed'):
                    lengths = [.5004, .4996, 11, 12] if options.get('scaled') else [12, 12]
                    expect(any([float(n) for n in re.split(r'[,\s]+', s.get('stroke-dasharray', '0'))] == lengths
                               and float(s.get('stroke-dashoffset', 0)) == 3 for s in outlines),
                           'native gradient outline lost its dashes or phase')
            alike(looks(back, 'reopened'), first, 'the .ai')
            last = home / 'last.pdf'
            printed = run('print-ai', args.inkscape, back, f'--export-filename={last}')
            if coverage(options) < 1 or options.get('inherit_paint'):
                expect(b'lost their plates' not in printed, 'reopened native gradient lost its plate')
            if options.get('outline'):
                expect(profiled_outline(back, last, options['outline']), 'native RGB stroke lost its channels or profile')
            if want:
                plates(ai, 'native-page')
                plates(last, 'last')
                if radial_pair or options.get('outline') or coverage(options) < 1 or options.get('inherit_paint'):
                    # Compare each reader with itself. Ghostscript and the editor
                    # can use different profiles for the same CMYK ink alternate.
                    proof = looks(pdf, 'proof-first', ghostscript=True)
                    for page, label in ((again, 'again'), (ai, 'native-page'), (last, 'last')):
                        alike(looks(page, 'proof-' + label, ghostscript=True), proof, 'Ghostscript ' + label)
        if wrong:
            raise AssertionError(' | '.join(wrong))

    failed = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        jobs = {name: pool.submit(check, name) for name in selected}
        for name, job in jobs.items():
            try:
                job.result()
                print('PASS', name, flush=True)
            except Exception as error:
                failed += 1
                print('FAIL', name, type(error).__name__, str(error)[:1500], flush=True)
    print(f'{len(jobs) - failed}/{len(jobs)} pass')
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()

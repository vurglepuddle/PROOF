# SPDX-License-Identifier: GPL-2.0-or-later
"""Every kind of paint, stroke, line under type, marker, shadow and blend must be the same on screen, in a PDF
and in PostScript, which EPS files and the Print command share. One sheet holds them all. Type must also look the
same once it is turned into outlines."""
import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import io
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

picture = Image.new("RGB", (4, 2))
picture.putdata([(255, 0, 0), (0, 160, 0), (0, 0, 255), (255, 220, 0), (0, 0, 0), (255, 255, 255), (200, 0, 200), (0, 200, 200)])
stream = io.BytesIO()
picture.save(stream, "PNG")
PNG = "data:image/png;base64," + base64.b64encode(stream.getvalue()).decode()
DEFS = '''
<marker id="arrow" orient="auto" markerWidth="4" markerHeight="4" refX="2" refY="2" viewBox="0 0 4 4"><path d="M0 0L4 2L0 4Z" fill="#06c"/></marker>
<marker id="arrow-rev" orient="auto-start-reverse" markerWidth="4" markerHeight="4" refX="2" refY="2" viewBox="0 0 4 4"><path d="M0 0L4 2L0 4Z" fill="#06c"/></marker>
<marker id="dot-user" markerUnits="userSpaceOnUse" markerWidth="16" markerHeight="16" refX="8" refY="8"><circle cx="8" cy="8" r="7" fill="context-stroke" stroke="context-fill" stroke-width="2"/></marker>
<marker id="big" overflow="visible" markerWidth="2" markerHeight="2"><circle r="3" fill="#c0c"/></marker>
<marker id="cut" markerWidth="2" markerHeight="2"><circle r="3" fill="#c0c"/></marker>
<marker id="angled" orient="45" markerWidth="4" markerHeight="4" refX="2" refY="2"><path d="M0 0L4 2L0 4Z" fill="#06c"/></marker>
<pattern id="p-user" patternUnits="userSpaceOnUse" width="20" height="20"><rect width="10" height="10" fill="#c30"/><circle cx="15" cy="15" r="5" fill="#06c"/></pattern>
<pattern id="p-xy" patternUnits="userSpaceOnUse" x="7" y="3" width="20" height="20" patternTransform="rotate(30) scale(.8 1.2)"><rect width="10" height="10" fill="#c30"/><circle cx="15" cy="15" r="5" fill="#06c"/></pattern>
<pattern id="p-box" width=".25" height=".5"><rect width="10" height="10" fill="#c30"/><circle cx="15" cy="15" r="5" fill="#06c"/></pattern>
<pattern id="p-boxes" width=".25" height=".5" patternContentUnits="objectBoundingBox"><rect width=".125" height=".25" fill="#c30"/></pattern>
<pattern id="mk-box-tiles" width=".5" height=".5" patternUnits="objectBoundingBox" patternContentUnits="objectBoundingBox">
  <rect width=".25" height=".5" fill="#c30"/><rect x=".25" width=".25" height=".5" fill="#06c"/>
</pattern>
<pattern id="p-view" patternUnits="userSpaceOnUse" width="30" height="20" viewBox="0 0 10 10"><rect width="10" height="10" fill="#fd6"/><circle cx="5" cy="5" r="5" fill="#06c"/></pattern>
<pattern id="p-over" patternUnits="userSpaceOnUse" width="20" height="20" overflow="visible"><circle cx="10" cy="10" r="12" fill="#06c" fill-opacity=".5"/></pattern>
<pattern id="p-ref" xlink:href="#p-user" patternTransform="scale(.5)"/>
<pattern id="p-stroke" patternUnits="userSpaceOnUse" width="15" height="15" patternTransform="scale(2 1)"><path d="M0 7H15M7 0V15" stroke="#083" stroke-width="2"/></pattern>
<pattern id="p-fade" patternUnits="userSpaceOnUse" width="20" height="20"><rect width="14" height="14" fill="#c30" opacity=".5"/></pattern>
<linearGradient id="g" ><stop stop-color="#e00"/><stop offset=".5" stop-color="#fe0"/><stop offset="1" stop-color="#04f"/></linearGradient>
<linearGradient id="g-rep" xlink:href="#g" x1=".4" x2=".6" spreadMethod="repeat"/>
<linearGradient id="g-ref" xlink:href="#g" x1=".4" x2=".6" spreadMethod="reflect"/>
<linearGradient id="g-turn" xlink:href="#g" gradientTransform="rotate(35 .5 .5)"/>
<linearGradient id="g-user" xlink:href="#g" gradientUnits="userSpaceOnUse" x1="20" y1="20" x2="70" y2="80"/>
<radialGradient id="r" xlink:href="#g"/>
<radialGradient id="r-focus" xlink:href="#g" fx=".2" fy=".3"/>
<radialGradient id="r-fr" xlink:href="#g" fr=".2"/>
<radialGradient id="r-rep" xlink:href="#g" r=".2" spreadMethod="repeat"/>
<radialGradient id="r-ref" xlink:href="#g" r=".2" spreadMethod="reflect"/>
<linearGradient id="g-fade"><stop stop-color="#e00"/><stop offset="1" stop-color="#04f" stop-opacity="0"/></linearGradient>
<linearGradient id="g-one"><stop stop-color="#2a7"/></linearGradient>
<linearGradient id="g-none"/>
<linearGradient id="g-jump"><stop offset=".5" stop-color="#e00"/><stop offset=".5" stop-color="#04f"/></linearGradient>
<linearGradient id="g-dot" xlink:href="#g" x1=".5" x2=".5"/>
<hatch id="h" hatchUnits="userSpaceOnUse" pitch="8" rotate="30"><hatchpath stroke="#083" stroke-width="3"/></hatch>
<mask id="m-lum"><rect width="100" height="100" fill="#888"/><circle cx="50" cy="50" r="30" fill="#fff"/></mask>
<mask id="m-grad"><rect width="100" height="100" fill="url(#g-white)"/></mask>
<linearGradient id="g-white"><stop stop-color="#000"/><stop offset="1" stop-color="#fff"/></linearGradient>
<symbol id="s-slice" viewBox="0 0 10 5" preserveAspectRatio="xMidYMid slice"><rect width="10" height="5" fill="#c30"/><circle cx="5" cy="2.5" r="2.5" fill="#fc0"/></symbol>
<symbol id="s-over"><rect x="-5" y="-5" width="40" height="40" fill="#c30"/></symbol>
<symbol id="s-over-v" overflow="visible" viewBox="0 0 20 20"><rect x="-5" y="-5" width="30" height="30" fill="#c30"/></symbol>
<path id="wave" d="M5 60C25 20 45 90 95 40"/>
<filter id="shade" x="-.2" y="-.2" width="1.5" height="1.5"><feGaussianBlur in="SourceAlpha" stdDeviation="2"/><feOffset dx="4" dy="4" result="o"/><feMerge><feMergeNode in="o"/><feMergeNode in="SourceGraphic"/></feMerge></filter>
<filter id="flood"><feFlood flood-color="#06c" flood-opacity=".5" result="f"/><feComposite in="f" in2="SourceAlpha" operator="in"/></filter>
<filter id="mult"><feBlend mode="multiply" in2="BackgroundImage"/></filter>
<pattern id="p-zero" patternUnits="userSpaceOnUse" width="0" height="20"><rect width="10" height="10" fill="#c30"/></pattern>
<pattern id="p-empty" patternUnits="userSpaceOnUse" width="20" height="20"/>
<pattern id="p-shadow" patternUnits="userSpaceOnUse" width="40" height="40"><rect x="8" y="8" width="20" height="20" fill="#c30" filter="url(#shade)"/></pattern>
<pattern id="p-grad" patternUnits="userSpaceOnUse" width="40" height="30"><rect width="30" height="20" fill="url(#g)"/></pattern>
<pattern id="p-hatch" patternUnits="userSpaceOnUse" width="40" height="30"><rect width="30" height="20" fill="url(#h)"/></pattern>
<linearGradient id="g-lost" xlink:href="#nowhere"/><linearGradient id="g-chain" xlink:href="#g-none"/>
<radialGradient id="r-zero" xlink:href="#g" r="0"/>
<radialGradient id="r-out" xlink:href="#g" fx="1.4" fy=".5"/>
<radialGradient id="r-far" xlink:href="#g" r=".3" fx=".4" fr=".05" spreadMethod="reflect" gradientTransform="rotate(30) scale(1 .5)"/>
<linearGradient id="g-far" xlink:href="#g" gradientUnits="userSpaceOnUse" x1="-200" y1="0" x2="-190" y2="4" spreadMethod="reflect"/>
<linearGradient id="g-rep-turn" xlink:href="#g" x1=".4" x2=".6" spreadMethod="repeat" gradientTransform="rotate(35 .5 .5)"/>
<linearGradient id="g-rep-fade" xlink:href="#g-fade" x1=".4" x2=".6" spreadMethod="repeat"/>
<hatch id="h-over" hatchUnits="userSpaceOnUse" pitch="10" rotate="60" style="overflow:visible"><hatchpath stroke="#083" stroke-width="3" d="M0 0L16 8L0 16"/><hatchpath offset="4" stroke="#d22" stroke-dasharray="4 2"/></hatch>
<hatch id="h-box" pitch=".1" hatchContentUnits="userSpaceOnUse"><hatchpath stroke="#06c" stroke-width="2" stroke-opacity=".5"/></hatch>
<mask id="m-blur"><circle cx="50" cy="50" r="28" fill="#fff" filter="url(#blur)"/></mask>
<filter id="blur" x="-.3" y="-.3" width="1.6" height="1.6"><feGaussianBlur stdDeviation="4"/></filter>
<marker id="mk-shadow" overflow="visible" markerUnits="userSpaceOnUse"><circle r="9" fill="#c0c" filter="url(#shade)"/></marker>
<marker id="mk-grad" overflow="visible" markerUnits="userSpaceOnUse" orient="auto"><rect x="-10" y="-6" width="20" height="12" fill="url(#g)"/></marker>
<pattern id="p-masked" patternUnits="userSpaceOnUse" width="50" height="40"><rect width="45" height="35" fill="#c30" mask="url(#m-tile)"/></pattern>
<mask id="m-tile"><circle cx="22" cy="18" r="15" fill="#fff"/></mask>
<pattern id="p-clear" patternUnits="userSpaceOnUse" width="30" height="20"><rect width="20" height="12" fill="#c30" fill-opacity=".5"/><circle cx="20" cy="10" r="8" fill="#06c" opacity=".5"/></pattern>
<pattern id="p-fading" patternUnits="userSpaceOnUse" width="40" height="30"><rect width="30" height="20" fill="url(#g-fade)"/></pattern>
<marker id="mk-context" overflow="visible" markerUnits="userSpaceOnUse"><circle r="9" fill="context-stroke" stroke="context-fill" stroke-width="3"/></marker>
<clipPath id="c-round"><circle cx="50" cy="50" r="35"/></clipPath>
<meshgradient id="mesh-plain" gradientUnits="userSpaceOnUse" x="10" y="10" type="coons"><meshrow><meshpatch><stop path="l 26.6667,0" stop-color="#d00"/><stop path="l 0,26.6667" stop-color="#fff"/><stop path="l -26.6667,0" stop-color="#d00"/><stop path="l 0,-26.6667" stop-color="#fc0"/></meshpatch><meshpatch><stop path="l 26.6667,0"/><stop path="l 0,26.6667" stop-color="#0a0"/><stop path="l -26.6667,0" stop-color="#fff"/></meshpatch><meshpatch><stop path="l 26.6667,0"/><stop path="l 0,26.6667" stop-color="#fff"/><stop path="l -26.6667,0" stop-color="#06c"/></meshpatch></meshrow><meshrow><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#0a0"/><stop path="l 0,-26.6667" stop-color="#fff"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#d00"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#fc0"/></meshpatch></meshrow><meshrow><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#fff"/><stop path="l 0,-26.6667" stop-color="#06c"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#fc0"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#d00"/></meshpatch></meshrow></meshgradient>
<meshgradient id="mesh-smooth" gradientUnits="userSpaceOnUse" x="10" y="10" type="bicubic"><meshrow><meshpatch><stop path="l 26.6667,0" stop-color="#d00"/><stop path="l 0,26.6667" stop-color="#fff"/><stop path="l -26.6667,0" stop-color="#d00"/><stop path="l 0,-26.6667" stop-color="#fc0"/></meshpatch><meshpatch><stop path="l 26.6667,0"/><stop path="l 0,26.6667" stop-color="#0a0"/><stop path="l -26.6667,0" stop-color="#fff"/></meshpatch><meshpatch><stop path="l 26.6667,0"/><stop path="l 0,26.6667" stop-color="#fff"/><stop path="l -26.6667,0" stop-color="#06c"/></meshpatch></meshrow><meshrow><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#0a0"/><stop path="l 0,-26.6667" stop-color="#fff"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#d00"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#fc0"/></meshpatch></meshrow><meshrow><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#fff"/><stop path="l 0,-26.6667" stop-color="#06c"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#fc0"/></meshpatch><meshpatch><stop path="l 0,26.6667"/><stop path="l -26.6667,0" stop-color="#d00"/></meshpatch></meshrow></meshgradient>
<symbol id="s-grad" viewBox="0 0 10 5"><rect width="10" height="5" fill="url(#g-rep)"/></symbol>
'''
R = '<rect x="10" y="15" width="80" height="60" {}/>'
L = '<path d="M20 75L50 25L80 75" fill="{f}" stroke="#d22" stroke-width="{w}" {m}/>'
CASES = {k: R.format(f'fill="url(#{k})"') for k in "p-user p-xy p-box p-boxes p-view p-over p-ref p-stroke p-fade g g-rep g-ref g-turn g-user r r-focus r-fr r-rep r-ref g-fade g-one g-none g-jump g-dot h".split()}
CASES.update({
    "p-turned": f'<g transform="rotate(20 50 50) scale(1 .7)">{R.format(chr(39).join(["fill=", "url(#p-user)", ""]))}</g>',
    "stroke-pattern": R.format('fill="none" stroke="url(#p-user)" stroke-width="14"'),
    "stroke-gradient": R.format('fill="none" stroke="url(#g)" stroke-width="14"'),
    "stroke-radial": R.format('fill="none" stroke="url(#r-rep)" stroke-width="14"'),
    "stroke-fade": R.format('fill="none" stroke="url(#g-fade)" stroke-width="14"'),
    "both-fade": R.format('fill="url(#g-fade)" stroke="url(#g-fade)" stroke-width="14"'),
    "stroke-half": R.format('fill="#06c" stroke="#d22" stroke-width="14" stroke-opacity=".5"'),
    "fill-half": R.format('fill="#06c" fill-opacity=".4" stroke="#d22" stroke-width="14"'),
    "all-half": R.format('fill="#06c" opacity=".5" stroke="#d22" stroke-width="14"'),
    "paint-order": R.format('fill="#06c" stroke="#d22" stroke-width="14" style="paint-order:stroke"'),
    "paint-order-half": R.format('fill="#06c" stroke="#d22" stroke-width="14" stroke-opacity=".5" style="paint-order:stroke"'),
    "dash": R.format('fill="none" stroke="#d22" stroke-width="6" stroke-dasharray="12 5 3" stroke-dashoffset="7"'),
    "dash-odd-phase": '<g stroke="#d22" stroke-width="9" stroke-dasharray="10" stroke-dashoffset="15"><path d="M10 20H90"/><path d="M10 50H90" stroke-dasharray="10 10"/><path d="M10 80H90" stroke-dashoffset="-5"/></g>',
    "dash-three-phase": '<g stroke="#06c" stroke-width="9" stroke-dasharray="6 9 4" stroke-dashoffset="25"><path d="M10 30H90"/><path d="M10 70H90" stroke-dasharray="6 9 4 6 9 4"/></g>',
    "dash-round": R.format('fill="none" stroke="#d22" stroke-width="6" stroke-dasharray="0 12" stroke-linecap="round"'),
    "dash-negative": R.format('fill="none" stroke="#d22" stroke-width="6" stroke-dasharray="12 5" stroke-dashoffset="-7"'),
    "dash-pathlength": R.format('fill="none" stroke="#d22" stroke-width="6" stroke-dasharray="10 7" pathLength="100"'),
    "caps": '<path d="M20 25H80" stroke="#d22" stroke-width="12" stroke-linecap="square"/><path d="M20 50H80" stroke="#d22" stroke-width="12" stroke-linecap="round"/><path d="M50 78H50" stroke="#06c" stroke-width="14" stroke-linecap="round"/><path d="M80 78H80" stroke="#06c" stroke-width="14" stroke-linecap="square"/>',
    "joins": '<g fill="none" stroke="#d22" stroke-width="10"><path d="M10 40L30 10L50 40" stroke-linejoin="bevel"/><path d="M50 40L70 10L90 40" stroke-linejoin="round"/><path d="M20 90L50 60L80 90" stroke-linejoin="miter-clip" stroke-miterlimit="1.2"/></g>',
    "marker-auto": L.format(f="none", w=4, m='marker-start="url(#arrow)" marker-mid="url(#arrow)" marker-end="url(#arrow)"'),
    "marker-reverse": L.format(f="none", w=4, m='marker-start="url(#arrow-rev)" marker-end="url(#arrow-rev)"'),
    "marker-user": L.format(f="#fc0", w=4, m='marker-start="url(#dot-user)" marker-mid="url(#dot-user)" marker-end="url(#dot-user)"'),
    "marker-visible": L.format(f="none", w=4, m='marker-mid="url(#big)" marker-end="url(#big)"'),
    "marker-cut": L.format(f="none", w=4, m='marker-mid="url(#cut)" marker-end="url(#cut)"'),
    "marker-angle": L.format(f="none", w=4, m='marker-mid="url(#angled)" marker-end="url(#angled)"'),
    "marker-half": L.format(f="none", w=4, m='opacity=".5" marker-mid="url(#arrow)" marker-end="url(#arrow)"'),
    "marker-turned": '<g transform="rotate(30 50 50) scale(1 .6)">' + L.format(f="none", w=4, m='marker-mid="url(#arrow)" marker-end="url(#arrow)"') + '</g>',
    "marker-cloned": '<g id="mk" transform="scale(.5)">' + L.format(f="#fc0", w=6, m='marker-mid="url(#dot-user)" marker-end="url(#arrow)"') + '</g><use xlink:href="#mk" x="45" y="45"/>',
    "marker-order": L.format(f="#fc0", w=8, m='marker-mid="url(#arrow)" style="paint-order:markers stroke fill"'),
    "image-pixels": f'<image x="10" y="10" width="80" height="40" style="image-rendering:pixelated" xlink:href="{PNG}"/>',
    "nested": '<svg x="20" y="20" width="60" height="40" viewBox="0 0 30 30"><rect x="-10" width="50" height="30" fill="#c30"/><circle cx="15" cy="15" r="20" fill="#fc0"/></svg>',
    "nested-slice": '<svg x="20" y="20" width="60" height="40" viewBox="0 0 30 30" preserveAspectRatio="xMinYMin slice"><rect width="30" height="30" fill="#c30"/><circle cx="15" cy="15" r="10" fill="#fc0"/></svg>',
    "nested-visible": '<svg x="30" y="30" width="30" height="30" overflow="visible"><rect x="-10" y="-10" width="60" height="50" fill="#c30"/></svg>',
    "symbol-slice": '<use xlink:href="#s-slice" x="20" y="20" width="60" height="60"/>',
    "symbol-cut": '<use xlink:href="#s-over" x="20" y="20" width="30" height="30"/>',
    "symbol-visible": '<use xlink:href="#s-over-v" x="30" y="30" width="40" height="40"/>',
    "switch": '<switch><rect systemLanguage="xx" width="90" height="90" fill="#c30"/><circle cx="50" cy="50" r="30" fill="#06c"/></switch>',
    "link": '<a xlink:href="http://example.com/"><rect x="20" y="20" width="50" height="40" fill="#06c"/></a>',
    "hidden": '<rect x="20" y="20" width="50" height="40" fill="#06c" visibility="hidden"/><g visibility="hidden"><circle cx="60" cy="60" r="20" fill="#c30" visibility="visible"/></g>',
    "none": '<rect x="20" y="20" width="50" height="40" fill="#06c" display="none"/><rect x="60" y="60" width="20" height="20" fill="#c30"/>',
    "even-odd": '<path d="M10 10H70V70H10ZM30 30H90V90H30Z" fill="#06c" fill-rule="evenodd" stroke="#000"/>',
    "mask-grey": R.format('fill="#c30" mask="url(#m-lum)"'),
    "mask-gradient": R.format('fill="#c30" mask="url(#m-grad)"'),
    "mask-alpha": R.format('fill="#c30" mask="url(#m-lum)" opacity=".5"'),
    "group-half": '<g opacity=".5"><circle cx="40" cy="50" r="25" fill="#c30"/><circle cx="60" cy="50" r="25" fill="#06c"/></g>',
    "group-group-half": '<g opacity=".5"><g opacity=".5"><circle cx="40" cy="50" r="25" fill="#c30"/></g><circle cx="60" cy="50" r="25" fill="#06c"/></g>',
    "shadow": R.format('fill="#c30" filter="url(#shade)"'),
    "shadow-half": R.format('fill="#c30" opacity=".5" filter="url(#shade)"'),
    "shadow-group": '<g filter="url(#shade)" opacity=".7" transform="rotate(15 50 50)"><circle cx="40" cy="50" r="25" fill="#c30"/><circle cx="60" cy="50" r="25" fill="#06c"/></g>',
    "shadow-cloned": f'<g id="shc" transform="scale(.5)">{R.format(chr(39).join(["fill=", "#c30", " filter=", "url(#shade)", ""]))}</g><use xlink:href="#shc" x="45" y="45" transform="rotate(10)"/>',
    "shadow-masked": R.format('fill="#c30" filter="url(#shade)" mask="url(#m-lum)" transform="rotate(10 50 50)"'),
    "flood": R.format('fill="#c30" filter="url(#flood)"'),
    "text": '<text x="8" y="60" font-family="Arial" font-size="40" fill="#06c" stroke="#d22" stroke-width="2">Abg</text>',
    "text-spaced": '<text x="8" y="60" font-family="Arial" font-size="24" letter-spacing="5" word-spacing="6" fill="#06c">Ab gj</text>',
    "text-gradient": '<text x="8" y="60" font-family="Arial" font-size="40" font-weight="bold" fill="url(#g)">Abg</text>',
    "text-pattern": '<text x="8" y="60" font-family="Arial" font-size="46" font-weight="bold" fill="url(#p-ref)">Abg</text>',
    "text-rotate": '<text x="8 35 60" y="60 50 70" rotate="20 -20 40" font-family="Arial" font-size="40" fill="#06c">Abg</text>',
    "text-path": '<text font-family="Arial" font-size="22" fill="#06c"><textPath xlink:href="#wave">On a path</textPath></text>',
    "text-line": '<text x="8" y="60" font-family="Arial" font-size="30" fill="#06c" text-decoration="underline line-through">Abg</text>',
    "text-anchor": '<text x="50" y="40" font-family="Arial" font-size="24" text-anchor="middle">Mid<tspan x="90" y="70" text-anchor="end">End</tspan></text>',
    "text-length": '<text x="8" y="60" font-family="Arial" font-size="24" textLength="80" lengthAdjust="spacingAndGlyphs">Abc</text>',
    "text-shift": '<text x="8" y="60" font-family="Arial" font-size="24">A<tspan baseline-shift="super" font-size="14">2</tspan>B<tspan baseline-shift="sub" font-size="14">3</tspan></text>',
    "text-vertical": '<text x="50" y="10" font-family="Arial" font-size="24" writing-mode="tb">Abc</text>',
    "text-half": '<text x="8" y="60" font-family="Arial" font-size="40" fill="#06c" stroke="#d22" stroke-width="3" opacity=".5">Abg</text>',
    "text-order": '<text x="8" y="60" font-family="Arial" font-size="40" fill="#06c" stroke="#d22" stroke-width="6" style="paint-order:stroke">Abg</text>',
    "text-turned": '<text transform="rotate(-20 50 50) skewX(20)" x="8" y="60" font-family="Arial" font-size="30" fill="#06c">Abg</text>',
})
for m in "multiply screen overlay darken lighten color-dodge color-burn hard-light soft-light difference exclusion hue saturation color luminosity".split():
    CASES["blend-" + m] = f'<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect x="35" y="25" width="55" height="50" fill="#29c" style="mix-blend-mode:{m}"/>'
CASES["blend-in-group"] = '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><g opacity=".8"><rect x="35" y="25" width="55" height="50" fill="#29c" style="mix-blend-mode:multiply"/></g>'
CASES["blend-isolated"] = '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><g style="isolation:isolate"><rect x="35" y="25" width="55" height="50" fill="#29c" style="mix-blend-mode:multiply"/></g>'
CASES["blend-turned-shadow"] = '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect x="35" y="25" width="45" height="50" fill="#29c" style="mix-blend-mode:multiply;filter:url(#shade)" transform="rotate(10 50 50)"/>'

CASES.update({k: R.format(f'fill="url(#{k})"') for k in "p-zero p-empty p-shadow p-grad p-hatch g-lost g-chain r-zero r-out r-far g-far g-rep-turn g-rep-fade h-over h-box p-masked p-clear p-fading".split()})
T = '<text x="8" y="60" font-family="Arial" font-size="34" fill="#06c" {}>{}</text>'
CASES.update({
    "stroke-empty": R.format('fill="#fc0" stroke="url(#g-none)" stroke-width="10"'),
    "stroke-hatch": R.format('fill="none" stroke="url(#h)" stroke-width="16"'),
    "hatch-half": R.format('fill="url(#h)" fill-opacity=".5"'),
    "hatch-turned": f'<g transform="rotate(20 50 50) scale(1 .7)">{R.format("fill=" + chr(39) + "url(#h)" + chr(39))}</g>',
    "pattern-half": R.format('fill="url(#p-user)" fill-opacity=".5"'),
    "pattern-and-fade": R.format('fill="url(#p-user)" fill-opacity=".5" stroke="url(#g-fade)" stroke-width="14"'),
    "line-gradient": '<path d="M10 30H90" stroke="url(#g)" stroke-width="12"/><path d="M10 60H90V85" stroke="url(#g)" stroke-width="12" fill="none"/>',
    "two-share": '<rect x="5" y="2" width="60" height="35" fill="url(#r-rep)"/><rect x="50" y="40" width="45" height="50" fill="url(#r-rep)" stroke="#000"/><rect x="5" y="50" width="30" height="40" fill="url(#g-rep)" transform="rotate(-10 20 70)"/>',
    "stroke-fade-inherited": '<g fill="none" stroke="url(#g-fade)" stroke-width="14" stroke-linejoin="round"><path d="M15 75V20H85"/></g>',
    "fade-under-stroke": R.format('fill="url(#g-fade)" stroke="#06c" stroke-width="14" stroke-opacity=".5"'),
    "image-in-half-fill": f'<g fill-opacity=".4"><image x="10" y="10" width="80" height="40" style="image-rendering:pixelated" xlink:href="{PNG}"/></g>',
    "clone-half-fill": '<defs><rect id="cf" width="60" height="40"/></defs><use xlink:href="#cf" x="20" y="20" fill="#c30" fill-opacity=".5" stroke="#06c" stroke-width="8" stroke-opacity=".5"/>',
    "marker-on-half-path": L.format(f="#fc0", w=8, m='fill-opacity=".4" stroke-opacity=".4" marker-mid="url(#arrow)" marker-end="url(#arrow)"'),
    "marker-context": L.format(f="#fc0", w=4, m='marker-mid="url(#mk-context)" marker-end="url(#mk-context)"'),
    "marker-context-pattern": (
        '<defs><marker id="mk-tile" overflow="visible" markerUnits="userSpaceOnUse">'
        '<rect x="-12" y="-12" width="24" height="24" fill="context-stroke" stroke="context-fill" stroke-width="4"/>'
        '</marker></defs>'
        '<g fill="none" stroke-width="4" marker-start="url(#mk-tile)" marker-end="url(#mk-tile)">'
        '<path d="M20 20H80" stroke="url(#p-user)"/><path d="M20 50H80" fill="url(#p-user)"/>'
        '<path d="M20 80H80" stroke="#085"/></g>'
    ),
    "marker-context-pattern-box": (
        '<defs><marker id="mk-box" overflow="visible" markerUnits="userSpaceOnUse">'
        '<rect x="-12" y="-12" width="24" height="24" fill="context-stroke"/></marker></defs>'
        '<path d="M20 50L50 10L80 50" fill="none" stroke="url(#mk-box-tiles)" stroke-width="4"'
        ' marker-start="url(#mk-box)" marker-end="url(#mk-box)"/>'
    ),
    "marker-context-pattern-transform": (
        '<defs><marker id="mk-flip" overflow="visible" markerUnits="userSpaceOnUse"><g fill="context-fill">'
        '<rect x="-12" width="24" height="12" transform="translate(0 -12)"/>'
        '<rect x="-12" width="24" height="12" transform="scale(-1 1)"/></g></marker></defs>'
        '<path d="M20 50L50 10L80 50" fill="url(#mk-box-tiles)"'
        ' marker-start="url(#mk-flip)" marker-end="url(#mk-flip)"/>'
    ),
    "marker-context-pattern-text": (
        '<defs><marker id="mk-tile-text" overflow="visible" markerUnits="userSpaceOnUse">'
        '<text x="-15" y="14" font-family="Arial" font-size="40" font-weight="bold" fill="context-stroke">H</text>'
        '</marker></defs><path d="M20 40H80" stroke="url(#p-user)" stroke-width="4"'
        ' marker-start="url(#mk-tile-text)" marker-end="url(#mk-tile-text)"/>'
    ),
    "marker-absolute": (
        '<defs><marker id="mk-fixed" overflow="visible" markerUnits="userSpaceOnUse">'
        '<rect x="-12" y="-12" width="24" height="24" fill="context-fill"/></marker></defs>'
        '<path d="M20 50H80" stroke-width="0" fill="#d32" marker-start="url(#mk-fixed)" marker-end="url(#mk-fixed)"/>'
    ),
    "group-pen": '<g stroke="#06c" stroke-width="9" stroke-dasharray="14 5" stroke-linejoin="round" fill="none"><path d="M15 20L50 45L85 20" opacity=".6"/><path d="M15 50L50 75L85 50" opacity=".6" stroke-dasharray="none"/></g>',
    "blur-text": '<text x="8" y="60" font-family="Arial" font-size="40" fill="#06c" filter="url(#shade)">Ab<tspan fill="#c30">g</tspan></text>',
    "dash-none": '<g fill="none" stroke="#d22" stroke-width="6" stroke-dasharray="6 6"><path d="M10 20H90"/><path d="M10 50H90" stroke-dasharray="none"/><g stroke-dasharray="none"><path d="M10 80H90"/></g></g>',
    "miter-inherited": '<g fill="none" stroke="#d22" stroke-width="10" stroke-miterlimit="20"><path d="M20 80L30 20L40 80"/><path d="M60 80L70 20L80 80" stroke-miterlimit="4"/></g>',
    "mask-blur": R.format('fill="#c30" mask="url(#m-blur)"'),
    "mask-blur-turned": '<g transform="rotate(20 50 50) scale(.8)" mask="url(#m-blur)" opacity=".7"><rect width="60" height="100" fill="#c30"/><rect x="50" width="50" height="100" fill="#06c"/></g>',
    "mask-cloned": R.format('id="mc" transform="scale(.5)" fill="#c30" mask="url(#m-lum)"') + '<use xlink:href="#mc" x="45" y="45"/>',
    "shadow-in-half": '<g opacity=".5"><rect x="10" y="15" width="50" height="50" fill="#c30" filter="url(#shade)"/><circle cx="65" cy="60" r="20" fill="#06c"/></g>',
    "shadow-in-masked": '<g mask="url(#m-lum)"><rect x="10" y="15" width="70" height="50" fill="#c30" filter="url(#shade)"/></g>',
    "shadow-in-turned": '<g transform="rotate(20 50 50)"><g opacity=".6" transform="scale(1 .7)"><rect x="20" y="25" width="50" height="50" fill="#c30" opacity=".8" filter="url(#shade)"/></g></g>',
    "shadow-marker": L.format(f="none", w=4, m='marker-mid="url(#mk-shadow)" marker-end="url(#mk-shadow)"'),
    "marker-gradient": L.format(f="none", w=4, m='marker-mid="url(#mk-grad)" marker-end="url(#mk-grad)"'),
    "symbol-gradient": '<use xlink:href="#s-grad" x="10" y="10" width="80" height="40"/><use xlink:href="#s-grad" x="10" y="60" width="50" height="30"/>',
    "image-half": f'<g opacity=".5"><image x="10" y="10" width="80" height="40" style="image-rendering:pixelated" opacity=".6" xlink:href="{PNG}"/></g>',
    "nested-turned": '<g transform="rotate(20 50 50)" opacity=".6"><svg x="20" y="20" width="60" height="40" viewBox="0 0 30 30"><rect width="30" height="30" fill="url(#g)"/></svg></g>',
    "nested-shadow": '<svg x="20" y="20" width="60" height="40" viewBox="0 0 30 30"><rect x="5" y="5" width="15" height="15" fill="#c30" filter="url(#shade)"/></svg>',
    "text-part-gradient": '<text transform="rotate(-15 50 50)" x="5" y="60" font-family="Arial" font-size="34" font-weight="bold">A<tspan fill="url(#g)">bg</tspan>c</text>',
    "text-part-fade": '<text x="5" y="60" font-family="Arial" font-size="34" font-weight="bold">A<tspan fill="url(#g-fade)">bg</tspan><tspan fill="#c30" fill-opacity=".5">c</tspan></text>',
    "text-part-half": '<text x="5" y="60" font-family="Arial" font-size="34" font-weight="bold" fill="#06c">A<tspan opacity=".4">bg</tspan>c</text>',
    "text-back-to-full": '<text x="5" y="60" font-family="Arial" font-size="34" font-weight="bold" fill="#06c" fill-opacity=".4">A<tspan fill-opacity="1">bg</tspan>c</text>',
    "text-fade": T.format('font-weight="bold" style="fill:url(#g-fade);fill-opacity:.7"', "Abgc"),
    "text-hatch": '<text x="5" y="70" font-family="Arial" font-size="56" font-weight="bold" fill="url(#h)" stroke="#000">AB</text>',
    "text-repeat": '<text x="5" y="70" font-family="Arial" font-size="50" font-weight="bold" fill="url(#g-ref)" stroke="url(#r-rep)" stroke-width="3">AB</text>',
    "text-stroke-fade": '<text x="5" y="70" font-family="Arial" font-size="50" font-weight="bold" fill="#fc0" stroke="url(#g-fade)" stroke-width="6">AB</text>',
    "text-hatch-half": '<text x="5" y="70" font-family="Arial" font-size="56" font-weight="bold" fill="url(#h)" fill-opacity=".5" stroke="#06c" stroke-width="4">AB</text>',
    "text-stroke-half": '<text x="5" y="70" font-family="Arial" font-size="50" font-weight="bold" fill="#fc0" stroke="#06c" stroke-opacity=".5" stroke-width="6">AB</text>',
    "text-tight-half": '<text x="5" y="70" font-family="Arial" font-size="50" font-weight="bold" fill="#06c" fill-opacity=".5" letter-spacing="-12">ABC</text>',
    "text-tight-turned": '<text x="5 25 45" y="70" rotate="0 20 -20" font-family="Arial" font-size="50" font-weight="bold" fill="#06c" fill-opacity=".5">ABC</text>',
    "text-tight-path": '<text font-family="Arial" font-size="34" font-weight="bold" fill="#fc0" stroke="#06c" stroke-opacity=".5" stroke-width="5"><textPath xlink:href="#wave">ABgc</textPath></text>',
    "text-tight-parts": '<text x="5" y="70" font-family="Arial" font-size="50" font-weight="bold" fill="#06c" fill-opacity=".5" letter-spacing="-12">A<tspan font-size="70">B</tspan>C</text>',
    "marker-no-paint": '<path d="M20 30H70" fill="none" stroke="none" stroke-width="8" marker-start="url(#arrow)" marker-end="url(#big)"/>',
    "context-text": '<g id="ct" fill="#06c"><text x="5" y="40" font-family="Arial" font-size="30" font-weight="bold" fill="context-stroke" stroke="context-fill">Ab</text></g><use xlink:href="#ct" y="45" fill="#fc0" stroke="#d22" stroke-width="2"/>',
    "mesh-smooth": R.format('fill="url(#mesh-smooth)"'),
    "mesh": R.format('fill="url(#mesh-plain)"'),
    "text-all-part-half": '<text x="5" y="60" font-family="Arial" font-size="34" font-weight="bold" fill="#06c"><tspan opacity=".4">Abgc</tspan></text>',
    "text-dash": '<text x="5" y="70" font-family="Arial" font-size="60" font-weight="bold" fill="none" stroke="#d22" stroke-width="2" stroke-dasharray="4">A<tspan stroke-dasharray="none">B</tspan></text>',
    "text-dash-in-group": '<g stroke-dasharray="4"><text x="5" y="70" font-family="Arial" font-size="60" font-weight="bold" fill="none" stroke="#d22" stroke-width="2" stroke-dasharray="none">AB</text></g>',
    "text-miter": '<text x="5" y="80" font-family="Arial" font-size="60" fill="none" stroke="#d22" stroke-width="7">MW</text>',
    "line-under": T.format('text-decoration="underline"', "Abgc"),
    "line-over": T.format('text-decoration="overline"', "Abgc"),
    "line-through": T.format('text-decoration="line-through"', "Abgc"),
    "line-double": T.format('style="text-decoration:underline double"', "Abgc"),
    "line-dotted": T.format('style="text-decoration:underline dotted"', "Abgc"),
    "line-dashed": T.format('style="text-decoration:underline dashed"', "Abgc"),
    "line-wavy": T.format('style="text-decoration:underline wavy"', "Abgc"),
    "line-coloured": T.format('style="text-decoration:underline line-through #d22"', "Abgc"),
    "line-part": T.format('text-decoration="underline"', 'A<tspan fill="#d22">b</tspan>g<tspan text-decoration="line-through">c</tspan>'),
    "line-part-half": T.format('', 'Ab<tspan text-decoration="underline" opacity=".4">gc</tspan>'),
    "line-half": T.format('text-decoration="underline" opacity=".5"', "Abgc"),
    "line-stroked": T.format('text-decoration="underline line-through" stroke="#d22" stroke-width="2" stroke-dasharray="3 2"', "Abgc"),
    "line-gradient-text": '<text x="8" y="60" font-family="Arial" font-size="34" font-weight="bold" fill="url(#g)" text-decoration="underline">Abgc</text>',
    "line-fade-text": '<text x="8" y="60" font-family="Arial" font-size="34" font-weight="bold" fill="url(#g-fade)" text-decoration="underline">Abgc</text>',
    "line-part-gradient": '<text x="5" y="60" font-family="Arial" font-size="34" font-weight="bold">A<tspan fill="url(#g)" text-decoration="underline">bg</tspan>c</text>',
    "line-spaced": T.format('text-decoration="underline" style="letter-spacing:6px" transform="scale(.8)"', "Abg"),
    "line-turned": '<g transform="rotate(20 50 50) scale(1 .7)">' + T.format('text-decoration="underline"', "Abgc") + '</g>',
    "line-cloned": T.format('id="lc" transform="scale(.5)" text-decoration="underline"', "Abgc") + '<use xlink:href="#lc" x="40" y="45"/>',
    "line-masked": '<text x="8" y="60" font-family="Arial" font-size="34" text-decoration="underline" fill="#06c" mask="url(#m-lum)">Abgc</text>',
    "line-in-shadow": T.format('text-decoration="underline" filter="url(#shade)"', "Abgc"),
    "blend-text": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><text x="8" y="60" font-family="Arial" font-size="40" fill="#29c" style="mix-blend-mode:multiply">Abg</text>',
    "blend-half": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect x="35" y="25" width="45" height="50" fill="#29c" opacity=".6" style="mix-blend-mode:multiply"/>',
    "blend-text-half": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><text x="8" y="60" font-family="Arial" font-size="40" fill="#29c" opacity=".6" style="mix-blend-mode:multiply">Abg</text>',
    "blend-image-half": f'<rect x="10" y="10" width="55" height="80" fill="#fc0"/><image x="20" y="20" width="70" height="35" opacity=".6" style="image-rendering:pixelated;mix-blend-mode:multiply" xlink:href="{PNG}"/>',
    "blend-clipped": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><g clip-path="url(#c-round)"><rect x="35" y="5" width="60" height="90" fill="#29c" style="mix-blend-mode:multiply"/></g>',
    "blend-clipped-itself": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect x="35" y="5" width="60" height="90" fill="#29c" clip-path="url(#c-round)" style="mix-blend-mode:multiply"/>',
    "blend-masked": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect x="10" y="15" width="80" height="60" fill="#29c" mask="url(#m-lum)" style="mix-blend-mode:multiply"/>',
    "blend-clone": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect id="bc" x="35" y="5" width="30" height="20" fill="#29c" style="mix-blend-mode:multiply"/><use xlink:href="#bc" x="5" y="40"/>',
    "blend-clone-own": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect id="bo" x="35" y="5" width="30" height="20" fill="#29c"/><use xlink:href="#bo" x="5" y="40" style="mix-blend-mode:multiply"/>',
    "blend-image": f'<rect x="10" y="10" width="55" height="80" fill="#fc0"/><image x="20" y="20" width="70" height="35" style="image-rendering:pixelated;mix-blend-mode:multiply" xlink:href="{PNG}"/>',
    "blend-shadow-half": '<rect x="10" y="10" width="55" height="80" fill="#fc0"/><rect x="35" y="25" width="45" height="50" fill="#29c" opacity=".6" style="mix-blend-mode:multiply;filter:url(#shade)"/>',
    "dash-offset-only": '<g fill="none" stroke="#d22" stroke-width="7" stroke-dasharray="12 8"><path d="M10 25H90"/><path d="M10 50H90" stroke-dashoffset="8"/><path d="M10 75H90" stroke-dashoffset="-8"/></g>',
    "text-dash-offset": '<g stroke-dasharray="12 8"><text x="5" y="70" font-family="Arial" font-size="60" font-weight="bold" fill="none" stroke="#d22" stroke-width="4" stroke-dashoffset="8">H<tspan stroke-dashoffset="-4">H</tspan></text></g>',
})

# See-through letters of one run that overlap: PDF paints them once, but Poppler doesn't know that rule.
KNOCKOUT = {"text-tight-half", "text-tight-turned", "text-tight-parts"}
# One outline must still take different colours from two instances, even
# when the context property belonged to a span that is being removed.
CASES["context-runs"] = (
    '<g id="ctx-runs"><text x="6" y="28" font-family="Arial" font-size="30" font-weight="bold">'
    '<tspan fill="context-fill"><tspan>H</tspan></tspan><tspan fill="context-stroke">O</tspan>'
    '<tspan fill="#087">P</tspan></text></g>'
    '<use xlink:href="#ctx-runs" y="32" fill="#e32" stroke="#268"/>'
    '<use xlink:href="#ctx-runs" y="64" fill="#268" stroke="#e32"/>'
)
# Both halves of each marker must print in the owning line's colours,
# whether they are siblings or wrapped in a single group.
HALVES = ('<rect x="-11" y="-16" width="22" height="16" fill="context-stroke"/>'
          '<path d="M-11 -16H11V0H-11Z" transform="translate(0 16)" fill="context-fill"/>')
for tip, parts in (("split", HALVES), ("grouped", "<g>" + HALVES + "</g>")):
    CASES["marker-" + tip] = (
        f'<defs><marker id="tip-{tip}" overflow="visible" markerUnits="userSpaceOnUse"><title>Arrow</title>'
        f'{parts}</marker></defs>'
        f'<g stroke-width="4" marker-start="url(#tip-{tip})" marker-end="url(#tip-{tip})">'
        '<path d="M20 25H80" stroke="#26d" fill="#d32"/><path d="M20 75H80" stroke="#085" fill="#fc0"/></g>'
    )
# Object to Path makes one shape of letters placed one by one.
OUTLINED = {"text-tight-turned"}
COLS, Z = 16, 2


def sheet(names, width, height):
    body = ""
    for k, name in enumerate(names):
        body += f'<g transform="translate({k % COLS * 100} {k // COLS * 100})" clip-path="url(#cell)">{CASES[name]}</g>'
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'width="{width}" height="{height}" viewBox="0 0 {width} {height}"><defs><clipPath id="cell"><rect width="100" height="100"/></clipPath>{DEFS}</defs>'
            f'<rect width="{width}" height="{height}" fill="#fff"/>{body}</svg>')


def main():
    parser = argparse.ArgumentParser()
    for arg in ("inkscape", "dll-dir", "data-dir", "output", "pdftoppm", "gs"):
        parser.add_argument("--" + arg, required=True, type=Path)
    parser.add_argument("--only", nargs="*", help="draw these cases only")
    parser.add_argument("--jobs", type=int, choices=range(1, 5), default=4, help="parallel output formats")
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True)
    names = list(dict.fromkeys(args.only or CASES))
    reopen = {"p-box", "p-boxes", "marker-context-pattern-box", "marker-context-pattern-transform"} & set(names)
    # In a scoped run rasterize only the rows and columns actually used.
    W, H = min(COLS, len(names)) * 100, ((len(names) + COLS - 1) // COLS) * 100
    svg = out / "sheet.svg"
    svg.write_text(sheet(names, W, H), encoding="utf-8")

    def picture(kind):
        env = dict(os.environ, LANG="C", LC_ALL="C", INKSCAPE_DATADIR=str(args.data_dir.resolve()),
                   PATH=str(args.dll_dir.resolve()) + os.pathsep + os.environ["PATH"])
        for key in ("INKSCAPE_PROFILE_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
            env[key] = str(out / ("profile-" + kind) / key.lower())
            Path(env[key]).mkdir(parents=True, exist_ok=True)

        def run(*command):
            done = subprocess.run([str(c) for c in command], env=env, capture_output=True, timeout=120)
            assert not done.returncode, (kind, done.returncode, command, done.stderr[-600:])

        file, png = out / f"sheet.{kind}", out / f"{kind}.png"
        if kind == "screen":
            run(args.inkscape.resolve(), svg, "--export-area-page", f"--export-dpi={96 * Z}", f"--export-filename={png}")
        elif kind == "outlines":
            run(args.inkscape.resolve(), svg, "--actions=select-all:all;object-to-path;export-area-page;"
                f"export-dpi:{96 * Z};export-filename:{png.as_posix()};export-do")
        else:
            run(args.inkscape.resolve(), svg, "--export-area-page", "--export-dpi=300", f"--export-filename={file}")
        if kind == "pdf":
            run(args.pdftoppm.resolve(), "-singlefile", "-png", "-scale-to-x", W * Z, "-scale-to-y", H * Z, file, png.with_suffix(""))
            if reopen:
                run(args.inkscape.resolve(), file, "--export-area-page", f"--export-dpi={96 * Z}",
                    f"--export-filename={out / 'reopened.png'}")

        def ghostscript(target, scale):
            run(args.gs.resolve(), "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", "-sDEVICE=png16m", f"-g{W * Z * scale}x{H * Z * scale}",
                f"-r{96 * Z * scale}", "-dGraphicsAlphaBits=4", "-dTextAlphaBits=4", "-o", target, file)
            return Image.open(target).convert("RGB").reduce(scale)

        # Effects are pictures of 300 ppi in PostScript, and Ghostscript doesn't smooth those.
        shot = ghostscript(png, 4) if kind == "ps" else Image.open(png).convert("RGB")
        if kind == "pdf" and KNOCKOUT & set(names):
            other = ghostscript(out / "pdf-gs.png", 2)
            for name in KNOCKOUT & set(names):
                k = names.index(name)
                box = (k % COLS * 100 * Z, k // COLS * 100 * Z, (k % COLS + 1) * 100 * Z, (k // COLS + 1) * 100 * Z)
                shot.paste(other.crop(box), box)
        return np.asarray(shot).astype(np.int16)

    kinds = ("pdf", "ps", "outlines")
    with ThreadPoolExecutor(args.jobs) as pool:
        screen, *shots = pool.map(picture, ("screen", *kinds))
    wrong = []
    # Sample away from edges. Agreement alone cannot catch a misplaced
    # tile or missing marker shared by the canvas and every output.
    samples = {
        # The box starts at (10, 15), with 20 by 30 tiles. Check the
        # first and last columns of both rows at known offsets.
        "p-box": ((-5, 20, (204, 51, 0)), (5, 20, (255, 255, 255)), (5, 30, (0, 102, 204)),
                  (-5, 50, (204, 51, 0)), (5, 50, (255, 255, 255)), (5, 60, (0, 102, 204))),
        "p-boxes": ((-5, 20, (204, 51, 0)), (5, 20, (255, 255, 255)), (-5, 34, (255, 255, 255)),
                    (-5, 50, (204, 51, 0)), (5, 50, (255, 255, 255)), (-5, 64, (255, 255, 255))),
        "marker-context-pattern": ((-5, 15, (0, 102, 204)), (5, 25, (204, 51, 0)),
                                   (5, 38, (204, 51, 0)), (5, 85, (0, 136, 85))),
        # Vertical stripes are six units wide on each 24-unit marker, fifteen on its owner.
        "marker-context-pattern-box": ((-9, 56, (204, 51, 0)), (-3, 56, (0, 102, 204)),
                                       (3, 56, (204, 51, 0)), (9, 56, (0, 102, 204))),
        # Two children with identical local bounds. Only the lower one mirrors its stripes.
        "marker-context-pattern-transform": ((-9, 44, (204, 51, 0)), (-3, 44, (0, 102, 204)),
                                             (-9, 56, (0, 102, 204)), (-3, 56, (204, 51, 0))),
        "marker-absolute": ((0, 50, (221, 51, 34)),),
        "marker-split": ((0, 17, (34, 102, 221)), (0, 33, (221, 51, 34)),
                         (0, 67, (0, 136, 85)), (0, 83, (255, 204, 0))),
    }
    observed = dict(zip(("screen", *kinds), (screen, *shots)))
    if reopen:
        observed["reopened"] = np.asarray(Image.open(out / "reopened.png").convert("RGB"), dtype=np.int16)
        assert observed["reopened"].shape == screen.shape
    for name in samples.keys() & set(names):
        k = names.index(name)
        for kind, shot in observed.items():
            if kind == "reopened" and name not in reopen:
                continue
            for x in (20, 80):
                for dx, y, expected in samples[name]:
                    pixel = shot[(k // COLS * 100 + y) * Z, (k % COLS * 100 + x + dx) * Z]
                    if np.abs(pixel - expected).max() > 12:
                        wrong.append(f"{kind} {name} at {x + dx}, {y}: {pixel} expected {expected}")
    for kind, shot in zip(kinds, shots):
        assert shot.shape == screen.shape, (kind, shot.shape)
        off = np.abs(screen - shot).max(axis=2) > 24
        # An edge can fall on the next pixel. What is left after taking off a pixel all round is an area.
        area = off.copy()
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                area &= np.roll(off, (dy, dx), (0, 1))
        for k, name in enumerate(names):
            if kind == "outlines" and ("<text" not in CASES[name] or name in OUTLINED):
                continue
            x, y = k % COLS * 100 * Z, k // COLS * 100 * Z
            count = int(area[y:y + 100 * Z, x:x + 100 * Z].sum())
            # Thin lines have no area. Drawn at half their width, they change the average colour.
            cell = np.s_[y:y + 100 * Z, x:x + 100 * Z]
            tone = np.abs(screen[cell].mean(axis=(0, 1)) - shot[cell].mean(axis=(0, 1))).max()
            if count > 60 or tone > 3:
                wrong.append(f"{kind} {name}: {count} px, average {tone:.1f} off")
    print("\n".join(wrong))
    assert not wrong, f"{len(wrong)} differ from the screen"
    print(f"PASS {len(names)} paints, lines, markers, effects and blends, in PDF and PostScript, and type as outlines")


if __name__ == "__main__":
    main()

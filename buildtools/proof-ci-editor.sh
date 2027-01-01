#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run in an MSYS2 UCRT64 login shell with the repository's pinned submodules.
set -euo pipefail

if [[ $# != 1 || ! $1 =~ ^(configure|inks|clones|pictures|plates|preflight|suites)$ ]]; then
    echo "Usage: bash buildtools/proof-ci-editor.sh {configure|inks|clones|pictures|plates|preflight|suites}" >&2
    exit 2
fi
scope=$1
if [[ ${MSYSTEM:-} != UCRT64 || ${MINGW_PREFIX:-} != /ucrt64 ]]; then
    echo "Run this script in an MSYS2 UCRT64 login shell." >&2
    exit 2
fi

cd "$(dirname "${BASH_SOURCE[0]}")/.."
if [[ $scope == plates || $scope == pictures || $scope == preflight ]]; then
    # The runner supplies just the checked wheel. Verify the two readers
    # before paying for a cold editor build. Ignore user and project paths.
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB -c 'from PIL import Image; from pypdf import PdfReader; from pypdf.generic import ContentStream'
fi
for input in src/3rdparty/{2geom,libcroco,libdepixelize,libuemf}/CMakeLists.txt \
             src/3rdparty/capypdf/include/capypdf.h.in share/themes/CMakeLists.txt share/extensions/inkex; do
    if [[ ! -e $input ]]; then
        echo "Missing $input. Check out the pinned submodules." >&2
        exit 1
    fi
done

# Prevent a fallback download of GTK bindings or a build without PDF input.
pkg-config --print-errors --exists 'gtk4 >= 4.14' 'gtkmm-4.0 >= 4.13.3' \
    'glibmm-2.68 >= 2.78.1' giomm-2.68 'harfbuzz-subset >= 13.0' poppler poppler-glib

prefix=$(cygpath -am "$MINGW_PREFIX")
if [[ $scope == pictures ]]; then
    test -f "$prefix/bin/zstd.exe" || { echo "Missing zstd for picture records." >&2; exit 1; }
    test -f "$prefix/bin/liblcms2-2.dll" || { echo "Missing LittleCMS for picture profiles." >&2; exit 1; }
fi
if [[ $scope == preflight || $scope == pictures ]]; then
    test -f "$prefix/bin/pdftocairo.exe" || { echo "Missing pdftocairo for rendering PDFs." >&2; exit 1; }
fi
build=$PWD/build/proof-ci
mkdir -p "$build/compat"
out=$(cygpath -am "$build")

# Some MSYS2 releases pair older C++ bindings with newly final GTK/GLib
# types. Use the C API's class typedef only for those exact conflicts.
# Stage include overrides under the build directory, leaving MSYS2 intact.
python -I -B - "$prefix/include" "$out/compat" <<'PY'
from pathlib import Path
import re
import sys

include, compat = map(Path, sys.argv[1:])
for cpp, c, name, umbrella in (
    ('gtkmm-4.0/gdkmm/cursor.h', 'gtk-4.0/gdk/gdkcursor.h', 'GdkCursor', 'gtk/gtk.h'),
    ('giomm-2.68/giomm/emblem.h', 'glib-2.0/gio/gemblem.h', 'GEmblem', 'gio/gio.h'),
    ('giomm-2.68/giomm/dbusactiongroup.h', 'glib-2.0/gio/gdbusactiongroup.h', 'GDBusActionGroup', 'gio/gio.h'),
):
    dest = compat / cpp.split('/', 1)[1]
    old = f'using {name}Class = struct _{name}Class;'
    text = (include / cpp).read_text(encoding='utf-8')
    header = (include / c).read_text(encoding='utf-8')
    if old not in text or not re.search(rf'G_DECLARE_FINAL_TYPE\s*\(\s*{name}\s*,', header):
        dest.unlink(missing_ok=True)
        continue
    dest.parent.mkdir(exist_ok=True)
    dest.write_text(f'#include <{umbrella}>\n' + text.replace(old, ''), encoding='utf-8')
    print(f'Using a build-local compatibility header for {cpp}')
PY

launcher=()
if command -v ccache >/dev/null; then
    if [[ -n ${CCACHE_DIR:-} ]]; then
        CCACHE_DIR=$(cygpath -am "$CCACHE_DIR")
        export CCACHE_DIR
    fi
    launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
    trap 'ccache --show-stats || true' EXIT
fi

# WITH_CROSSINK skips the Python package manifests in InstallMSYS2.cmake.
# The compiler remains native. These jobs never install or package the editor.
cmake -S "$(cygpath -am "$PWD")" -B "$out" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out/install" \
    -DPNG_LIBRARY_RELEASE="$prefix/lib/libpng16.dll.a" \
    -DBUILD_SHARED_LIBS=OFF -DWITH_INTERNAL_2GEOM=ON -DWITH_INTERNAL_CAPYPDF=ON \
    -DWITH_NLS=OFF -DWITH_GNU_READLINE=OFF -DWITH_LIBSPELLING=OFF \
    -DWITH_IMAGE_MAGICK=OFF -DWITH_GRAPHICS_MAGICK=OFF -DWITH_CROSSINK=ON \
    -DBUILD_TESTING=ON -DTESTS_WITH_ASAN=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    "-DCMAKE_CXX_FLAGS=-I\"$out/compat\"" "${launcher[@]}"

if [[ $scope == configure ]]; then
    # Ninja's test object target depends on every bundled library through
    # inkscape-version.cpp. Generate just the header and use the exact native
    # compiler command CMake emitted for one actual test translation unit.
    cmake --build "$out" --target capypdf_HEADER
    python -I -B - "$out/compile_commands.json" <<'PY'
import json
from pathlib import Path
import subprocess
import sys

commands = json.loads(Path(sys.argv[1]).read_text(encoding='utf-8'))
entry, = (c for c in commands if Path(c['file']).name == 'spot-ink-test.cpp')
obj = Path(entry['directory']) / entry['output']
obj.parent.mkdir(parents=True, exist_ok=True)
print('Compiling spot-ink-test.cpp', flush=True)
subprocess.run(entry['command'], cwd=entry['directory'], check=True)
if not obj.is_file():
    sys.exit('The compiler did not produce the expected test object.')
PY
    exit 0
fi

case "$scope" in
    inks)      targets=(test_ink-compositor test_sp-gradient test_spot-ink test_flat-ink-tint test_mesh-editor test_type-selection-cues test_live-corners
                        test_object-set test_box-frame test_text-baselines test_sp-item test_lpe test_object-style
                        test_tool-order test_stroke-style test_colors_cms-system test_cmyk-picker test_preferences) ;;
    clones)    targets=(test_transform-stroke) ;;
    pictures)  targets=(inkscape inkscape_com test_ai-native-import test_links-panel test_file-open-progress
                        colors-spaces-cmyk-test colors-spaces-cms-test test_colors_document-cms) ;;
    plates)    targets=(inkscape inkscape_com) ;;
    preflight) targets=(inkscape inkscape_com test_preflight-{report,paint,picture,stroke,text,bleed,window}
                        test_pdf-export-settings test_pdf-job-options test_pdf-rgb-downsample test_export-window
                        test_util-expression-evaluator test_page-management test_svg-box test_export-window-show
                        test_pdf-outline test_svg-extension) ;;
    # Whole-suite coverage. Preflight also checks selected page edits.
    suites)    targets=(test_geom-kernel test_path-unite test_boolop-attr test_mcp-{json,protocol,pipe,tools}
                        test_ai-native-reader test_ai-native-writer-gradient test_extensions-pdfoutput
                        test_tiff-pixels test_psd-pixels test_ink-model test_path-print-settings test_clip-blend
                        test_select-duplicate test_object-links test_style-internal test_pdf-utils
                        test_page-management test_print-dialog) ;;
esac
cmake --build "$out" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-3}" --target "${targets[@]}"

# CMake's symlink to share/ may fail when the runner lacks symlink privileges.
if [[ ! -d $build/inkscape_datadir/inkscape ]]; then
    cmake -E copy_directory share "$out/inkscape_datadir/inkscape"
fi
export INKSCAPE_DATADIR="$out/inkscape_datadir" LANG=en_US.UTF-8 LC_ALL=C.UTF-8
unset PROOF_AI_CORPUS PROOF_AI_FILE INKSCAPE_TEST_GUI GTEST_TOTAL_SHARDS GTEST_SHARD_INDEX
if [[ $scope == plates ]]; then
    # Work in a fresh directory. The script synthesizes every input and sets a
    # separate editor profile per case. No fixture checkout or desktop input.
    run=$(mktemp -d "$build/plates.XXXXXXXX")
    export XDG_CONFIG_HOME="$(cygpath -am "$run/config")"
    export XDG_DATA_HOME="$(cygpath -am "$run/data")"
    export XDG_CACHE_HOME="$(cygpath -am "$run/cache")"
    cases=(rgb-document-mixed{,-reverse,-fading,-outline,-outline-named} rgb-document-boundaries
           rgb-document-dashed-{outline,outline-opacity,outline-scaled,phase-limits}
           rgb-document-radial{,-ellipse,-offset,-offset-ellipse,-limits,-outline}
           rgb-document-pair-{shared,unrelated,pages} rgb-document-opacity-{linear,radial,group,group-radial,group-outline,group-outline-radial}
           rgb-document-opacity-{outline,clip,clip-outline,boundaries}
           rgb-document-opacity-fill{,-inherited,-joint,-clip,-outline,-outline-joint,-outline-group}
           rgb-document-opacity-fill-clip-outline{,-radial}
           rgb-document-inherited-{transform,explicit,alpha,zero-width,boundaries}
           rgb-document-inactive-paints missing-stop-ink recoloured-stop-ink
           fine-tints{,-radial,-mixed} narrow-positions narrow-reopen
           fine-coverage{,-radial})
    selection=$(IFS='|'; echo "${cases[*]}")
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/ink-gradients-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/results")" --jobs 1 \
        --only "^($selection)$" | tr -d '\r' | tee "$run/cases.log"
    for name in "${cases[@]}"; do
        grep -Fxq "PASS $name" "$run/cases.log" || { echo "Missing result for $name" >&2; exit 1; }
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-line-fill-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --gs "$prefix/bin/gswin64c.exe" --output "$(cygpath -am "$run/line-fill")" \
        | tr -d '\r' | tee "$run/line-fill.log"
    for kind in pdf ai; do
        grep -Fxq "PASS $kind line fills, dash gaps, compound path, arch and both lobes" "$run/line-fill.log"
    done
    python -sPB testfiles/cli_tests/paint-visibility-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftocairo "$prefix/bin/pdftocairo.exe" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/visibility")" | tr -d '\r' | tee "$run/visibility.log"
    grep -Fxq 'PASS 20 visibility and alpha probes each on canvas, PDF and PostScript' "$run/visibility.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/ink-gradient-plates-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --gs "$prefix/bin/gswin64c.exe" --output "$(cygpath -am "$run/process-ramps")" \
        | tr -d '\r' | tee "$run/process-ramps.log"
    grep -Fxq 'PASS CMYK gradient plates' "$run/process-ramps.log"
    grep -Fxq 'PASS spot gradient plates and changing opacity' "$run/process-ramps.log"
    grep -Fxq 'PASS interior jumps and their pixel boundaries' "$run/process-ramps.log"
    python -sPB testfiles/cli_tests/ink-picture-plates-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --gs "$prefix/bin/gswin64c.exe" --output "$(cygpath -am "$run/picture-plates")" \
        | tr -d '\r' | tee "$run/picture-plates.log"
    grep -Fxq 'PASS picture plates, crop, rotation, 16-bit colour and alpha against PDF' "$run/picture-plates.log"
    grep -Fxq 'PASS unsupported pictures exclude only their own regions' "$run/picture-plates.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/blend-export-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --pdftocairo "$prefix/bin/pdftocairo.exe" --gs "$prefix/bin/gswin64c.exe" \
        --clones --output "$(cygpath -am "$run/clone-blend")" | tr -d '\r' | tee "$run/clone-blend.log"
    grep -Fq '6/6 checks passed.' "$run/clone-blend.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/ai-mask-output-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftocairo "$prefix/bin/pdftocairo.exe" --gs "$prefix/bin/gswin64c.exe" --black-only \
        --output "$(cygpath -am "$run/mask-black")" | tr -d '\r' | tee "$run/mask-black.log"
    grep -Fxq 'PASS original black mask untouched' "$run/mask-black.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-press-numbers-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftocairo "$prefix/bin/pdftocairo.exe" --gs "$prefix/bin/gswin64c.exe" --rgb-shadings \
        --output "$(cygpath -am "$run/rgb-shadings")" | tr -d '\r' | tee "$run/rgb-shadings.log"
    test "$(grep -c '^PASS ' "$run/rgb-shadings.log")" -eq 6
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/knockout-output-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --pdftocairo "$prefix/bin/pdftocairo.exe" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/knockout")" | tr -d '\r' | tee "$run/knockout.log"
    grep -Fxq 'PASS knockout group output' "$run/knockout.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-patch-mesh-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --gs "$prefix/bin/gswin64c.exe" --output "$(cygpath -am "$run/patches")" \
        | tr -d '\r' | tee "$run/patches.log"
    grep -Fxq 'PASS PDF patch chart' "$run/patches.log"
    for name in placements shaded form-blend samples; do
        expected_checks=6
        if [[ $name == form-blend ]]; then expected_checks=8; fi
        if [[ $name == samples ]]; then expected_checks=17; fi
        PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-overprint-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --gs "$prefix/bin/gswin64c.exe" --only "$name" --output "$(cygpath -am "$run/$name")" \
            | tr -d '\r' | tee "$run/$name.log"
        grep -Fxq "$expected_checks/$expected_checks checks passed." "$run/$name.log" || { echo "Missing $name checks" >&2; exit 1; }
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-page-origin-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$run/origins")" | tr -d '\r' | tee "$run/origins.log"
    grep -Fxq 'PASS PDF page origins, rotations, trim, margin, bleed and ArtBox clipping' "$run/origins.log"
    python -sPB testfiles/cli_tests/raster-pages-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$run/raster")" | tr -d '\r' | tee "$run/raster.log"
    grep -Fxq 'PASS Dotted parent does not redirect writes' "$run/raster.log"
    grep -Fxq 'PASS revision.2/proofs/single.v2.png: correct page pixels' "$run/raster.log"
    python -sPB testfiles/cli_tests/export-names-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$run/names")" | tr -d '\r' | tee "$run/names.log"
    grep -Fxq 'PASS Source untouched' "$run/names.log"
    grep -Fxq 'PASS Both actions keep the revision' "$run/names.log"
    grep -Fxq 'PASS shared-png reports failure' "$run/names.log"
    grep -Fxq 'PASS Hints leave the drawing untouched' "$run/names.log"
    grep -Fxq 'PASS Unrelated hint.png untouched' "$run/names.log"
    grep -Fxq 'PASS case reports failure' "$run/names.log"
    grep -Fxq 'PASS Distinct IDs keep both formats' "$run/names.log"
    python -sPB testfiles/cli_tests/png-result-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$run/png-results")" | tr -d '\r' | tee "$run/results.log"
    grep -Fxq 'PASS blocked: export reports failure' "$run/results.log"
    grep -Fxq 'PASS hints-back.png: complete image of the right area' "$run/results.log"
    grep -Fxq 'PASS dithering preference unchanged' "$run/results.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-outline-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --missing-glyph-only \
        --output "$(cygpath -am "$run/missing-glyph")" | tr -d '\r' | tee "$run/missing-glyph.log"
    grep -Fq '7/7 checks passed.' "$run/missing-glyph.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-outline-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --clone-display-only \
        --output "$(cygpath -am "$run/clone-display")" | tr -d '\r' | tee "$run/clone-display.log"
    grep -Fq '20/20 checks passed.' "$run/clone-display.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-outline-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --path-decoration-only \
        --output "$(cygpath -am "$run/path-decoration")" | tr -d '\r' | tee "$run/path-decoration.log"
    grep -Fq '47/47 checks passed.' "$run/path-decoration.log"
    python -sPB testfiles/cli_tests/path-decoration-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --gs "$prefix/bin/gswin64c.exe" \
        --only corner corner-split raised lowered --output "$(cygpath -am "$run/path-bend")" \
        | tr -d '\r' | tee "$run/path-bend.log"
    grep -Fq 'PASS 4 path decoration controls on screen, in outlines, PDF and PS' "$run/path-bend.log"
    python -sPB testfiles/cli_tests/clone-pen-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftoppm "$prefix/bin/pdftoppm.exe" --dash-only --jobs 1 \
        --output "$(cygpath -am "$run/clone-dashes")" | tr -d '\r' | tee "$run/clone-dashes.log"
    grep -Fq 'PASS compensated clone dashes on canvas, in PDF and after unlink' "$run/clone-dashes.log"
    for mode in live outline; do
        options=()
        if [[ $mode == outline ]]; then options+=(--outline); fi
        PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-type-spacing-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --pdftoppm "$prefix/bin/pdftoppm.exe" --gs "$prefix/bin/gswin64c.exe" \
            --output "$(cygpath -am "$run/letters-$mode")" --only visibility visibility-clip opacity opacity-clones context-path "${options[@]}" \
            | tr -d '\r' | tee "$run/letters-$mode.log"
        grep -q '^PASS visible letters ' "$run/letters-$mode.log"
        grep -q '^PASS transparent letters clip ' "$run/letters-$mode.log"
        grep -q '^PASS grouped opacity ' "$run/letters-$mode.log"
        grep -q '^PASS clone opacity ' "$run/letters-$mode.log"
        grep -q '^PASS both clones keep context colours' "$run/letters-$mode.log"
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-spot-precision-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$run/tints")" | tr -d '\r' | tee "$run/tints.log"
    for name in tints forms text tiles tile-masks layer-opacity nested-layers nonmarking stencil stencil1; do
        grep -Fxq "PASS PDF solid ink $name" "$run/tints.log" || { echo "Missing ink result for $name" >&2; exit 1; }
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-classic-gradient-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --reopen --output "$(cygpath -am "$run/classic")" | tr -d '\r' | tee "$run/classic.log"
    for name in pad repeat reflect; do
        grep -Fq "PASS $name: domain " "$run/classic.log" || { echo "Missing Classic result for $name" >&2; exit 1; }
    done
    for check in 'pad with hard stop only at 0' 'pad with hard stop only at 1' \
                 'distinct knots close to zero, coordinate rounding and stop opacity' \
                 'close but distinct stops and a short translated axis' \
                 'reopened narrow interval and short axis' \
                 'reopened pad positions, inks and midpoints'; do
        grep -Fxq "PASS $check" "$run/classic.log" || { echo "Missing Classic result for $check" >&2; exit 1; }
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/ink-gradient-clip-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/clips")" | tr -d '\r' | tee "$run/clips.log"
    for name in print print-reprint native native-reprint; do
        grep -Fxq "PASS $name" "$run/clips.log" || { echo "Missing clipped result for $name" >&2; exit 1; }
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-clip-stack-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/stack")" | tr -d '\r' | tee "$run/stack.log"
    grep -Fxq 'PASS nested PDF clips, Forms, masks and siblings 1350 samples' "$run/stack.log"
    python -sPB testfiles/cli_tests/clip-definition-intersection-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --pdftocairo "$prefix/bin/pdftocairo.exe" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/clip-boxes")" | tr -d '\r' | tee "$run/clip-boxes.log"
    grep -Fxq 'PASS 25 clip intersections on canvas, SVG reload, PDF and PostScript plus native refusal' "$run/clip-boxes.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-trim-plates-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/trim")" | tr -d '\r' | tee "$run/trim.log"
    grep -Fq 'PASS eight marks on ' "$run/trim.log"
    grep -Fxq 'PASS registration four registration targets on five plates' "$run/trim.log"
    grep -Fxq 'PASS combined four registration targets on five plates' "$run/trim.log"
    grep -Fq 'PASS native .ai keeps its page and art without marks' "$run/trim.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-bleed-marks-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$run/bleed-marks")" | tr -d '\r' | tee "$run/bleed-marks.log"
    for name in default bleed targets combined; do
        grep -Fxq "PASS PDF bleed marks $name" "$run/bleed-marks.log" || { echo "Missing bleed marks $name" >&2; exit 1; }
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-colour-bars-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/bars")" | tr -d '\r' | tee "$run/bars.log"
    for name in alone marked rgb; do
        grep -Fxq "PASS $name eight DeviceCMYK patches, page boxes and links" "$run/bars.log"
        grep -Fxq "PASS $name each patch on its own plate, with the page as it was" "$run/bars.log"
    done
    for name in area latex native; do
        grep -Fxq "PASS $name has no bar" "$run/bars.log"
    done
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/pdf-page-information-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/page-info")" | tr -d '\r' | tee "$run/page-info.log"
    [[ $(grep -c '^PASS ' "$run/page-info.log") == 4 ]]
    python -sPB testfiles/cli_tests/pdf-gradient-opacity-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/opacity")" | tr -d '\r' | tee "$run/opacity.log"
    grep -Fxq 'PASS gradient-opacity' "$run/opacity.log"
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB testfiles/cli_tests/spot-pictures-smoke.py \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" \
        --data-dir "$INKSCAPE_DATADIR" --gs "$prefix/bin/gswin64c.exe" \
        --output "$(cygpath -am "$run/reprint")" --jobs 1 --only '^spot-(mask|mask-tint|opaque-tint)-reprint$' \
        | tr -d '\r' | tee "$run/reprint.log"
    grep -Fxq 'PASS spot-mask-reprint' "$run/reprint.log"
    grep -Fxq 'PASS spot-mask-tint-reprint' "$run/reprint.log"
    grep -Fxq 'PASS spot-opaque-tint-reprint' "$run/reprint.log"
    exit 0
fi
cd "$build"

run_pdf_check() {
    local name=$1 expected=$2 folder
    shift 2
    folder=$(mktemp -d "$build/$name.XXXXXXXX")
    # All fixtures and profiles are generated under this fresh directory.
    # These checks write Illustrator copies using PROOF's own file writers.
    PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB "../../testfiles/cli_tests/pdf-$name-smoke.py" \
        --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
        --output "$(cygpath -am "$folder/results")" "$@" | tr -d '\r' | tee "$folder/cases.log"
    if [[ $(grep -c '^PASS ' "$folder/cases.log") != "$expected" ]]; then
        echo "Expected $expected results from $name" >&2
        exit 1
    fi
}

# With no names after the suite, every case in it runs and any that skip are listed.
run_suite() {
    local suite=$1 IFS=: filter run var
    shift
    filter=${*:-*}
    run=$(mktemp -d "./$suite.XXXXXXXX")
    for var in INKSCAPE_PROFILE_DIR XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME; do
        mkdir "$run/$var"
        export "$var=$(cygpath -am "$run/$var")"
    done

    # Preserve the colon-separated filter through MSYS2 argument conversion.
    MSYS2_ARG_CONV_EXCL='--gtest_filter=;--gtest_output=' \
        "./bin/$suite.exe" "--gtest_filter=$filter" "--gtest_output=xml:$run/tests.xml" --gtest_repeat=1

    # GTest normally returns success even if a renamed filter selected no tests.
    python -I -B - "$run/tests.xml" "$@" <<'PY'
import sys
import xml.etree.ElementTree as ET

expected = set(sys.argv[2:])
passed, skipped = set(), set()
for case in ET.parse(sys.argv[1]).iter('testcase'):
    if case.get('status') == 'run' and case.get('result') == 'completed':
        passed.add(case.get('classname') + '.' + case.get('name'))
    elif case.get('result') == 'skipped':
        skipped.add(case.get('classname') + '.' + case.get('name'))
if passed and not expected:
    print(f'PASS whole suite, {len(passed)} cases. Skipped: {sorted(skipped) or "none"}')
elif not passed or passed != expected:
    sys.exit(f'Unexpected GTest results. Missing {sorted(expected - passed)}, extra {sorted(passed - expected)}')
PY
}

case "$scope" in
    suites)
        for suite in "${targets[@]}"; do run_suite "$suite"; done
        ;;
    preflight)
        run_suite test_svg-extension \
            SvgExtensionTest.AuthoredVisibilitySurvivesTextFallback \
            SvgExtensionTest.FallbackKeepsHiddenSubtreesEditable \
            SvgExtensionTest.OverflowFallbackReflowsWithoutRevealingHiddenSpan \
            SvgExtensionTest.hiddenSvg2TextIsSaved
        run_suite test_pdf-outline \
            PdfOutlineTest.TransparentLettersStillClipWhenOutlined \
            PdfOutlineTest.SpanOpacityWarnsOnlyForPaintedBlanks \
            PdfOutlineTest.SpanOpacityNamesOnlyPaintedOutlineCopies \
            PdfOutlineTest.UnlinkAndOutlineRespectDisplayOnClones \
            PdfOutlineTest.TypeOpacityAndEffectsAreAppliedOnce
        run_suite test_pdf-rgb-downsample \
            PdfRgbDownsample.StrictThresholdAndRoundedUpDimensions \
            PdfRgbDownsample.LimitsAndMismatchesKeepTheOriginal \
            PdfRgbDownsample.OnlyPlainOpaqueUntaggedPngWithMatchingDimensions \
            PdfRgbDownsample.RequiresBoundedCompletePngChunks \
            PdfRgbDownsample.ConstantChannelsAndRoundHalfUp \
            PdfRgbDownsample.RenormalizesOuterTapsAndClampsOvershoot \
            PdfRgbDownsample.AntialiasesAnOddFactorCheckerboard \
            PdfRgbDownsample.UnevenReductionIsSymmetricAcrossBothAxes \
            PdfGrayDownsample.OnlyPlainOpaqueGray8WithMatchingDimensions \
            PdfGrayDownsample.MonoRestartsEachRowAndRefusesPartialSamples \
            PdfGrayDownsample.MonoRequiresDirectOneBitGrayAtFullSize \
            PdfGrayDownsample.IndependentPlacementSizesAndJpeg \
            PdfGrayDownsample.OneChannelMatchesBicubicRgbAndRejectsWrongLayouts \
            PdfGrayJpeg.RefusesExtraChannelsInvalidSizesAndUnknownQuality \
            PdfGrayJpeg.AllQualitiesKeepOneChannelAndOddDimensions \
            PdfRgbJpeg.RejectsUnsupportedQualityDimensionsAndByteCounts \
            PdfRgbJpeg.AllQualitiesKeepOddDimensionsAndFullChromaResolution
        run_suite test_pdf-job-options \
            PdfJobOptions.ReadsCommonFieldsAndKeepsPageDeviceSeparate \
            PdfJobOptions.ReadsBothCommonVersionsAndPreservesSuiteBleedOrder \
            PdfJobOptions.SkipsUnrelatedNamespacesWithoutMergingTheirFields \
            PdfJobOptions.StringsCommentsAndNestedDictionariesCannotSupplySettings \
            PdfJobOptions.RefusesDuplicateFieldsAndSuiteContainers \
            PdfJobOptions.RefusesUnknownRootsMalformedLiteralsAndExecutableSyntax \
            PdfJobOptions.BoundsWholeInputAndNestedValues \
            PdfJobOptions.ReadsOneLocalSettingsFileAndLeavesItsBytesIntact \
            PdfJobOptions.DraftCopiesOnlyExplicitSettings \
            PdfJobOptions.ExplicitDocumentBleedWinsAndMissingSidesStayUnchanged \
            PdfJobOptions.UnsupportedValuesDoNotReconfigureTheWriter \
            PdfJobOptions.MissingOptionsHonourWhatTheWriterDoesWithoutThem \
            PdfJobOptions.RequestedBleedMarksAreReportedAsLeftOut \
            PdfJobOptions.GraySamplingNeedsADirectLiteralName \
            PdfJobOptions.GraySamplingMatchesOnlyReviewedSizes \
            PdfJobOptions.GraySamplingOffClearsASavedReduction \
            PdfJobOptions.ColorAndGraySamplingNeverShareValues \
            PdfJobOptions.GraySamplingThatStaysIsNamedInTheReview \
            PdfJobOptions.GraySamplingIgnoresStringsCommentsAndOtherPlaces \
            PdfJobOptions.InvalidGraySamplingRejectsTheEntireDraft \
            PdfJobOptions.ColorSamplingNeedsADirectLiteralName \
            PdfJobOptions.ColorSamplingMatchesOnlyReviewedRgbSizes \
            PdfJobOptions.ColorSamplingOffClearsASavedReduction \
            PdfJobOptions.UnsupportedSamplingLeavesTheDraftAlone \
            PdfJobOptions.InvalidSamplingRejectsTheEntireDraft \
            PdfJobOptions.MissingOrPartialSamplingWarnsWithTheActiveSizeAndThreshold \
            PdfJobOptions.EachActiveJpegQualityIsNamedOnceBeforeApply \
            PdfJobOptions.WarnsAboutActiveJpegWithoutCopyingQuality \
            PdfJobOptions.BleedMarksAreCopiedWhereTheWriterHasThem \
            PdfJobOptions.BleedMarksWithoutBleedAreReported \
            PdfJobOptions.FastWebViewIsReportedAsUnusedWithLatex \
            PdfJobOptions.PressRequestsWarnOncePerGroup \
            PdfJobOptions.UnusedAndLookalikePressSettingsAskForNothing \
            PdfJobOptions.PressRequestsKeepTheReadersLimits \
            PdfJobOptions.BadValueDiscardsTheWholeDraft
        run_suite test_util-expression-evaluator \
            FieldExpression.ExistingControlsKeepRatiosAndScalarPowers \
            FieldExpression.LengthsAndFractionsUseTheDisplayedUnit \
            FieldExpression.UnfinishedOrIncompatibleInputIsNeverAZero
        run_suite test_pdf-export-settings \
            PdfExportSettingsTest.StagingAndDiscardDoNotChangeParametersOrMigration \
            PdfExportSettingsTest.AcceptanceAppliesAllOptionsWithoutMigration \
            PdfExportSettingsTest.IncludeDocumentBleedByDefaultAndWarnAtTrim \
            PdfExportSettingsTest.TrimMarksAreOffByDefaultAndKeptOnceAccepted \
            PdfExportSettingsTest.TrimMarkSizesAreStagedLimitedAndKeptWithTheMarksOff \
            PdfExportSettingsTest.FreshWriterHasTrimMarksOff \
            PdfExportSettingsTest.RegistrationMarksAreOffByDefaultAndIndependentOfTrimMarks \
            PdfExportSettingsTest.BleedMarksStayWithTheirPresetAndExportRow \
            PdfExportSettingsTest.ColourBarIsOffByDefaultAndStagedUntilAccepted \
            PdfExportSettingsTest.ColourBarIsOffInPresetsFromBeforeTheOption \
            PdfExportSettingsTest.ColourBarStaysWithItsExportRow \
            PdfExportSettingsTest.PageInformationStaysWithItsPresetAndExportRow \
            PdfExportSettingsTest.ContentCompressionDefaultsOnForOlderPresetsAndRows \
            PdfExportSettingsTest.ViewerRequiresPublishedLocalPdf \
            PdfExportSettingsTest.CustomBleedKeepsOlderTrimOnlyPresetsAndRowsAtZero \
            PdfExportSettingsTest.HyperlinksArePreservedByDefaultAndStagedUntilAccepted \
            PdfExportSettingsTest.FreshWriterPreservesHyperlinksAndKeepsASavedChoice \
            PdfExportSettingsTest.PresetIgnoresStoredChoicesAndFallsBackWithoutPdf17 \
            PdfExportSettingsTest.PresetIsModifiedByEachOptionUntilItIsPutBack \
            PdfExportSettingsTest.PresetCountsMarkSizesOnlyWithTheirMarks \
            PdfExportSettingsTest.LaTeXPresetIgnoresHiddenMarksAndKeepsThem \
            PdfExportSettingsTest.PresetMatchesAFreshWriter \
            PdfExportSettingsTest.FastWebViewDefaultsOffAndFollowsPresetsAndRows \
            PdfExportSettingsTest.RgbPredictionDefaultsOffForOldRowsPresetsAndWriters \
            PdfExportSettingsTest.MonoPng1BitDefaultsOffForOldRowsPresetsAndWriters \
            PdfExportSettingsTest.MonoPng1BitIsIndependentOfAdobeImageOptions \
            PdfExportSettingsTest.RetainedGrayIccDefaultsOffForOldRowsPresetsAndWriters \
            PdfExportSettingsTest.RetainedGrayIccIsIndependentOfAdobeProfileRequests \
            PdfExportSettingsTest.RgbDownsamplingIsOptInForRowsPresetsAndWriters \
            PdfExportSettingsTest.GrayDownsamplingIsOptInForRowsPresetsAndWriters \
            PdfExportSettingsTest.GrayJpegIsOptInForRowsPresetsAndWriters \
            PdfExportSettingsTest.JobOptionsKeepColorAndGrayReductionsIndependent \
            PdfExportSettingsTest.SavedPresetsKeepEveryOptionAndTheirNames \
            PdfExportSettingsTest.SavedPresetNamesAreChecked \
            PdfExportSettingsTest.SavedPresetsAreReplacedOnlyOnPurpose \
            PdfExportSettingsTest.SavedPresetsAreStoredOnlyOnCommit \
            PdfExportSettingsTest.SavedPresetsAreRenamedInPlaceOnCommit \
            PdfExportSettingsTest.SavedPresetsAreRemovedWithoutTouchingOthers \
            PdfExportSettingsTest.SavedPresetHiddenByAnotherKeepsItsName \
            PdfExportSettingsTest.StalePresetChangesAreLeftAlone \
            PdfExportSettingsTest.PresetNamesTakenElsewhereStoreNothing \
            PdfExportSettingsTest.PresetChangesKeepGroupsNamedLikeOptions \
            PdfExportSettingsTest.SavedPresetsThatCannotBeReadAreKept \
            PdfExportSettingsTest.SavedPresetsFitTheWriterAndKeepTheirVersion \
            PdfExportSettingsTest.SavedPresetsFromBeforeTheLayersOptionKeepLayers \
            PdfExportSettingsTest.LayersArePreservedByDefaultAndStagedUntilAccepted \
            PdfExportSettingsTest.FreshWriterPreservesLayersAndKeepsASavedChoice \
            PdfExportSettingsTest.ThumbnailsAreOffByDefaultAndStagedUntilAccepted \
            PdfExportSettingsTest.ThumbnailsAreIgnoredByAWriterWithoutThem \
            PdfExportSettingsTest.ThumbnailsAreOffInPresetsFromBeforeTheOption \
            PdfExportSettingsTest.ThumbnailsStayWithTheirExportRow \
            PdfExportSettingsTest.ThumbnailsAreOffInAFreshWriterAndKeepASavedChoice \
            PdfExportSettingsTest.ExportRowsKeepTheirLayersChoice \
            PdfTrimMarksTest.RegistrationMarksMoveOutOnlyWhereTrimMarksAreInTheWay \
            PdfTrimMarksTest.RegistrationMarksClearTheArtworkTrimMarksAndEachOther \
            PdfTrimMarksTest.BleedMarksFollowUnevenAndSmallBleeds \
            PdfTrimMarksTest.BleedMarksClearTheOtherMarksAndFitTheSheet \
            PdfTrimMarksTest.StartOutsideEachSideOfTheBleedAndFitTheSheet
        INKSCAPE_TEST_GUI=1 PROOF_SHOW_WINDOWS=1 GSK_RENDERER=cairo run_suite test_pdf-export-settings \
            PdfExportSettingsTest.ZeroBleedExplainsWhySelectedMarksDoNotPrint \
            PdfExportSettingsTest.PrintFieldsAcceptLengthsFractionsAndArithmetic \
            PdfExportSettingsTest.RejectedLinkedBleedKeepsTheOtherSides \
            PdfExportSettingsTest.ReviewDroppedSettingsPreservesUnrelatedBleedEdits
        run_suite test_page-management \
            MultiPageTest.UndoRemovedInsetsRestoresGeometry \
            PageInputTest.CustomSizeKeepsShorthandAndEvaluatesBothSides \
            PageInputTest.EditingOneMarginKeepsAllUntouchedDigits \
            PageInputTest.RejectedAndZeroInputsKeepTheOriginalDrawing \
            PageInputTest.OnePhysicalBleedScalesBothAxesAndUndoesAsOneEdit \
            PageInputTest.ShorthandAndAtomicSideEditsKeepPercentagesAndPrecision
        run_suite test_svg-box \
            SvgBoxTest.ZeroSidesAndUnequalDisplayScales
        INKSCAPE_TEST_GUI=1 PROOF_SHOW_WINDOWS=1 GSK_RENDERER=cairo run_suite test_export-window-show \
            ExportWindowPictures.CustomAreaLengthExpressions \
            PageToolbarPictures.RejectsPartialEntriesAndReadsTheMarginSpin \
            PropertiesPictures.TransformFieldsKeepBadEditsOffTheCanvas \
            PropertiesPictures.SelectionOpacityAcceptsPercentAndNeverBlanksTheDrawing \
            DocumentTypePictures.PercentageCalculationsValidateBeforeApply
        run_suite test_export-window \
            ExportWindow.CloneSelectionOnlyOrBoth \
            ExportWindow.StoredHintNearAPresetKeepsItsPixels \
            ExportWindow.CloneSelectionChain \
            ExportWindow.CloneSelectionSharedTransformedSource \
            ExportWindow.CloneSelectionChildAndWholeGroupUse \
            ExportWindow.CloneSelectionNestedPartialGroups \
            ExportWindow.CloneSelectionStylesheet \
            ExportWindow.CloneSelectionClippedUse \
            ExportWindow.CloneSelectionPatternUse \
            ExportWindow.CloneSelectionStrokePatternUse \
            ExportWindow.CloneSelectionMarkerUse \
            ExportWindow.ArtboardPaintDependencies \
            ExportWindow.CloneSelectionPdf \
            ExportWindow.OpenPdfRequiresOneCompletedStandaloneFile \
            ExportWindow.LegacyPdfRowsKeepTheirPrintDefaults \
            ExportWindow.ExactSizeCalculations \
            ExportWindow.ExactSizeSurvivesReopen \
            ExportWindow.OpenDocumentIsNeverReplaced \
            ExportWindow.LabelledFilesKeepSizesApart \
            ExportWindow.InvalidExactSizeKeepsOtherRows \
            ExportWindow.LaTeXPlansBothNamesPerArtboard \
            ExportWindow.LaTeXCompanionUsesFinalGraphicName \
            ExportWindow.LaTeXPairCancellationAndReplacement \
            ExportWindow.ShiftedViewport \
            ExportWindow.SelectedPdfPageBleed \
            ExportWindow.CustomPdfPageBleed \
            ExportWindow.TrimMarksOnlyOnArtboards
        run_suite test_preflight-bleed \
            PreflightBleedTest.TextMarginUsesFinalSizeAndAllowsEquality \
            PreflightBleedTest.TextMarginMeasuresCrossingsAndSkipsBleedOnlyBounds \
            PreflightBleedTest.OpenEdgesAfterRotationReflectionAndShear \
            PreflightBleedTest.BoundingBoxesAndGrazingAreInsufficient \
            PreflightBleedTest.PaperSpecialInksAndPaintServers \
            PreflightBleedTest.DoesNotSeeThroughLaterArtwork \
            PreflightBleedTest.DisjointRectanglesAtEveryAncestor \
            PreflightBleedTest.OnlyTheExposedWitnessQualifies \
            PreflightBleedTest.TouchingOrUncertainLaterArtwork \
            PreflightBleedTest.LaterSiblingBudgetSpansGroups \
            PreflightBleedTest.ComplexGeometryAndCompositingRemainQuestions
        run_suite test_preflight-paint \
            PreflightPaintTest.SourceCmykPercentUsesTheOriginalRecipe \
            PreflightPaintTest.SourceCmykPercentUsesOnlyRelevantStops \
            PreflightPaintTest.SourceCmykPeakSkipsUnreachableAndTransparentIntervals \
            PreflightPaintTest.SourceCmykPeakKeepsBothFadesAndPadColours \
            PreflightPaintTest.SourceCmykMeshKeepsKnownRecipesWithoutCountingInkPreviews \
            PreflightPaintTest.SourceCmykMeshUsesTheTaggedCornerNumbers \
            PreflightPaintTest.SpotInventoryUsesResolvedSolidAndContextAtZeroTint \
            PreflightPaintTest.SpotInventoryKeepsPartialEvidenceAndSeparatesCollapsedRamps \
            PreflightPaintTest.SpotInventoryLimitsDistinctNamesAndRetainsSortedPrefix \
            PreflightPaintTest.FlatPaintAndInheritedText \
            PreflightPaintTest.SpotAlternateAndFallbackAreNotProcessPaint \
            PreflightPaintTest.StopsBeforeInterpolation \
            PreflightPaintTest.InvisibleRampsAndTransparentEndpoints \
            PreflightPaintTest.ZeroLengthGradientsUseOnlyTheLastStop \
            PreflightPaintTest.AssignedPressKeepsSourceModel
        run_suite test_preflight-picture \
            PreflightPicture.CmykPeakPreservesRetainedTiffBytes \
            PreflightPicture.CmykPeakUsesEachFullPrecisionPixel \
            PreflightPicture.CmykPeakDeclinesMaskedUnsupportedAndCorruptData \
            PreflightPicture.SourceCmykUsesVerifiedSamplesAtEachPlacement \
            PreflightPicture.SourceCmykDeclinesMaskedSamplesAndStaleBindings \
            PreflightPicture.SpotInventoryOnlyNamesVerifiedActivePictures \
            PreflightPicture.FittedRectanglesAndViewBox \
            PreflightPicture.EmptyMarginsDoNotPrintOnAnotherPage \
            PreflightPicture.RotatedClonesAndClipsUseFittedPictureBounds \
            PreflightPicture.RotatedCropsMissEmptyCorners \
            PreflightPicture.UncertainPicturesKeepIssuesInEmptyMargins \
            PreflightPicture.WorstDirectionAndSingular \
            PreflightPicture.SavedSizeAtTheLimitIsNotLowResolution \
            PreflightPicture.RetainedPrintModelAndEdits \
            PreflightPicture.RegistrationAndMaskArtworkDoNotCountAsNamedSpots \
            PreflightPicture.LinkedFileAndCachedPreview \
            PreflightPicture.UnreadableAndVector
        run_suite test_preflight-report \
            PreflightReportTest.NamedLimitsKeepOnlyTheFiveDisplayedLimits \
            PreflightReportTest.NamedLimitsPreserveUnreadableSetsAndRejectAmbiguity \
            PreflightReportTest.SourceCmykIsOptionalAndFlagsOnlyStrongerMixes \
            PreflightReportTest.SourceCmykMeshUsesTheStrongestAuthoredCornerOncePerPaint \
            PreflightReportTest.SourceCmykLimitIsAWholePercentage \
            PreflightReportTest.SourceCmykChecksOnlyPaintedTextSpans \
            PreflightReportTest.GroupBlendFollowsEachPlacementAndThePagesItPaints \
            PreflightReportTest.GroupBlendStopsAtIsolationAndSkipsUnpaintedArt \
            PreflightReportTest.KnockoutNamesThePlacementOncePerAffectedPage \
            PreflightReportTest.TextSpanOpacityNamesEachPaintedSourceAndItsClone \
            PreflightReportTest.TextSpanOpacityIncludesAnIndependentlyPaintedUnderline \
            PreflightReportTest.TextSpanOpacityIncludesAnUnderlinedBlank \
            PreflightReportTest.SpotInventoryFollowsPlacedPaintAndPageBleed \
            PreflightReportTest.SpotGradientCopyNeedsAreaInsideItsClip \
            PreflightReportTest.ClipEdgeKeepsEffectsAndUnresolvedCopies \
            PreflightReportTest.SpotInventoryKeepsUnplacedSourcesSeparateFromPages \
            PreflightReportTest.SpotInventoryCountsOnlyDistinctPairsAgainstTheLimit \
            PreflightReportTest.SpotInventoryLimitsNamesWithoutStoppingOtherChecks \
            PreflightReportTest.RechecksLeaveDrawingAndPagesAlone \
            PreflightReportTest.DocumentInksAreGroupedWithoutCountingUnusedPlates \
            PreflightReportTest.InvalidAndRecolouredStopsDoNotMakeAnExtraPlate \
            PreflightReportTest.PageIntersectionsAndClips \
            PreflightReportTest.InnerViewportHidesOverhangs \
            PreflightReportTest.ObliqueInnerViewportExcludesEmptyPageCorners \
            PreflightReportTest.TopmostFillUpgradesQuestionAndHonoursExportChoice \
            PreflightReportTest.AsymmetricBleedChecksOnlyUncoveredEdges \
            PreflightReportTest.CustomBleedOnBarePageIncludesThePrintedBand \
            PreflightReportTest.CustomBleedUsesPointsOnAScaledShiftedPage \
            PreflightReportTest.ShiftedViewBoxKeepsCustomBleedOnTheIntendedPage \
            PreflightReportTest.CustomBleedCanExposeOnePreviouslyCoveredEdge \
            PreflightReportTest.FinalSizeChangesAdviceWithoutChangingStyle \
            PreflightReportTest.UnpaintedLinesAndHiddenThinSegments \
            PreflightReportTest.MissingSourcesAndIncompleteChecksStayDistinct \
            PreflightReportTest.UnresolvedPaintServersAreNotNone \
            PreflightReportTest.SuppressedPaintDoesNotNeedAServer \
            PreflightReportTest.TypeAtMinimumSurvivesLayoutRounding \
            PreflightReportTest.TextMarginUsesSignedFinalDistanceAndNamesTheEdge \
            PreflightReportTest.BadPolicyAndDepthLimit
        run_suite test_preflight-stroke \
            PreflightStrokeTest.DirectionScaleShearAndClosingEdge \
            PreflightStrokeTest.PrincipalTangentInEitherDirectionAndCusp \
            PreflightStrokeTest.DashesDoNotSupplyWitnesses \
            PreflightStrokeTest.DeviceHairlineVersusAbsentAndDegenerate \
            PreflightStrokeTest.EachCloneHasItsOwnPen
        run_suite test_preflight-text \
            PreflightTextTest.RetainedOversetIsFindableEvenWithoutAVisibleLine \
            PreflightTextTest.HiddenTextRunsDoNotReportFontsOrBorrowTrimSpace \
            PreflightTextTest.RetainedOversetStaysVisibleWhileEditing \
            PreflightTextTest.RetainedFrameBoundsFollowTheTransformedOutline \
            PreflightTextTest.RetainedFrameBoundsRejectUnusableOrIndirectTargets \
            PreflightTextTest.OversetNamesEachCloneAndRechecksItsSource \
            PreflightTextTest.UnusableFrameMetadataIsUnchecked \
            PreflightTextTest.LiveTruncationAndRetainedOversetCountOnce \
            PreflightTextTest.TextMarginFollowsLiveLayoutAndReportsOncePerPlacement \
            PreflightTextTest.TextMarginFollowsReflectedCloneAndNamesItsSource \
            PreflightTextTest.TextMarginUsesClipsAndSkipsEffectsAndUnpaintedType \
            PreflightTextTest.TextMarginChecksEachShiftedTrimEvenWithBleed \
            PreflightTextTest.MeasuresRenderedSpansAtFinalSizeWithoutChangingTheSource \
            PreflightTextTest.MeasuresShapedEmIncludingLengthAdjustment \
            PreflightTextTest.DistinguishesMissingFontFromFallbackAndAnOverriddenFamily \
            PreflightTextTest.MeasuresShearAndRejectsInvalidFinalMaps \
            PreflightTextTest.IgnoresWhitespaceAndAReplacedStandIn
        INKSCAPE_TEST_GUI=1 PROOF_SHOW_WINDOWS=1 GSK_RENDERER=cairo run_suite test_preflight-window \
            PreflightWindowTest.LimitCalculationsRoundOnceForRecheckAndSave \
            PreflightWindowTest.LimitCalculationsLeaveInvalidEditsSelected \
            PreflightWindowTest.InkCoverageEstimatesSourceGradientStepsPerPage \
            PreflightWindowTest.InkCoverageSamplesOverprintsAndHonoursThePreflightLimit \
            PreflightWindowTest.InkCoverageShowsProcessColorsWithoutChangingPlates
        run=$(mktemp -d "$build/preflight.XXXXXXXX")
        groups=(scale paint pages shifted edge-bleed links limits invalid inks text-margin overset cmyk-limit)
        python -I -B ../../testfiles/cli_tests/print-preflight-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --output "$(cygpath -am "$run/results")" --only "${groups[@]}" | tr -d '\r' | tee "$run/cases.log"
        for name in "${groups[@]}"; do
            grep -Fxq "PASS $name" "$run/cases.log" || { echo "Missing result for $name" >&2; exit 1; }
        done
        run_pdf_check page-bleed 16 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check page-bleed 2 --only bleed-links --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check page-bleed 3 --only layers --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check thumbnails 16 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check thumbnails 1 --only linked-page --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check thumbnails 1 --only range --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check output-intent 9
        run_pdf_check fast-web-view 3 --only unavailable
        run_pdf_check latex-page 5 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check content-compression 5 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check rgb-prediction 3 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check rgb-downsample 8
        run_pdf_check rgb-jpeg 8
        run_pdf_check tiling-pattern 1 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check custom-bleed 5 --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check custom-bleed 2 --only selected --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check custom-bleed 5 --only shifted --pdftocairo "$prefix/bin/pdftocairo.exe"
        ;;
    inks)
        run_suite test_object-style TextPaintSources.CharactersNotTheTextElement \
            TextPaintSources.ServerIdentityIsIndependentOfSelectionOrder
        run_suite test_sp-item \
            SPItemTest.PathLinesMeetAtASingleBend \
            SPItemTest.InheritedLinesMeetAcrossAColourChangeAtABend \
            SPItemTest.FractionalBendKeepsBothIndependentLines \
            SPItemTest.DecorationsUseOnlyTheOccupiedBend \
            SPItemTest.DecorationsCrossSeveralBendsWithoutBridgingIndependentRuns \
            SPItemTest.DecorationBendsAllowLargeCoordinatesAndRedundantNodes \
            SPItemTest.IndependentLineGapsRequireTwoVisibleRuns \
            SPItemTest.CurvedLinesFollowUniformBaselineShift \
            SPItemTest.LinesOfUnderlinedType \
            SPItemTest.InheritedDecorationKeepsBothEndsOfAMiddleRun
        cases=$(mktemp "./ink-reference.XXXXXXXX")
        python -sPB ../../testfiles/cli_tests/ink-reference.py --output "$cases" --count 10000
        [[ $(wc -l < "$cases") -eq 10000 ]]
        PROOF_INK_REFERENCE="$(cygpath -am "$cases")" run_suite test_ink-compositor \
            InkCompositorTest.OverprintRespectsZerosAndMembership \
            InkCompositorTest.KnockoutUsesShapeAndTheOriginalBackdrop \
            InkCompositorTest.IsolationAndNestedKnockout \
            InkCompositorTest.PaddedCoverageAndGroupMask \
            InkCompositorTest.UnassessedPaintIsLocalAndVisible \
            InkCompositorTest.InvalidOrExcessiveWorkNeverReturnsAPartialTile \
            InkCompositorTest.ProcessCoverageMeasuresCompositedPixelsAndKeepsSpotsSeparate \
            InkCompositorTest.ProcessCoverageDistinguishesPaperFromUnassessedAndInvalidPages \
            InkCompositorTest.PlatePreviewKeepsThinPeaksLimitsAndUnknownRegionsIndependent \
            InkCompositorTest.ProcessColorUsesOneCompositeSampleAndTheSuppliedPress \
            InkCompositorTest.VaryingProcessPaintKnocksOutSpotInkAndReportsBadSamples \
            InkCompositorTest.SampledSpotTintsAndOpacityAreIndependentOfShape \
            InkCompositorTest.IndependentStraightColourReference \
            PlateSceneTest.GradientStepsMeasureAcrossTheBandsPerFill \
            PlateSceneTest.GradientStepsJoinAcrossStopsAndRespectReversalsAndHolds \
            PlateSceneTest.GradientStepsCanCancelInsideOneLongRamp \
            PlateSceneTest.GradientStepsExcludeUnsupportedAndOffPageFillsAndBoundTheList \
            PlateSceneTest.CaptureLeavesTheDocumentAndUndoAloneAndSurvivesClose \
            PlateSceneTest.InkSamplesOwnTheLettersAfterClosingTheDocument \
            PlateSceneTest.ComplexOrUncertainLettersLeaveJustTheirBoundsUnknown \
            PlateSceneTest.BlankParagraphsKeepBothColouredLinesInTheSample \
            PlateSceneTest.KnockoutKeepsOnlyTheTopTintAndItsBackdrop \
            PlateSceneTest.BoundPicturesRemainUsableAfterTheDocumentCloses
        INKSCAPE_TEST_GUI=1 GSK_RENDERER=cairo run_suite test_preferences \
            DisplayUnits.MissingAndInvalidChoicesKeepExistingDefaults \
            DisplayUnits.SavedRulersAndPageDimensionsOverrideGeneral \
            DisplayUnits.PreferencesShareTypeAndKeepStrokeIndependent
        run_suite test_preferences \
            SavedDialogs.FloatingPlacementDistinguishesLegacySizeFromRealOrigin \
            SavedDialogs.FloatingPlacementScalesOnlyMonitorRelativeOffsets \
            SavedDialogs.FloatingPlacementKeepsTitleBarInsideWorkArea
        run_suite test_colors_cms-system \
            ColorCmsSystem.ScreenProofRequiresTheChosenProfiles \
            ColorCmsSystem.ScreenProofStatusWarnsOncePerFailedChoice \
            ColorCmsSystem.ScreenProofReadsTheChosenUnicodeFileAndDropsStaleData \
            ColorCmsSystem.ScreenProofUsesChosenMonitorOnNativeArgb \
            ColorCmsSystem.ScreenProofMatchesTheChosenIntentsOnNativeArgb \
            ColorCmsSystem.ScreenProofKeepsOverlaysAlphaAndWindowState
        INKSCAPE_TEST_GUI=1 GSK_RENDERER=cairo run_suite test_cmyk-picker \
            CmykPickerTest.ProfileChoicesKeepExactFilesAndMissingPreferences
        INKSCAPE_TEST_GUI=1 PROOF_SHOW_WINDOWS=1 GSK_RENDERER=cairo run_suite test_stroke-style \
            StrokeStyleTest.StatusLastSetColorChangesOnlyItsOwnPaint \
            StrokeStyleTest.PaintControlsRestoreLastSolidColorOfEachTarget \
            StrokeStyleTest.PaintControlsFitLastGradientOfEachTargetToNewShape \
            StrokeStyleTest.PaintControlsRestoreTheSwatchButNeverReuseADeletedId \
            StrokeStyleTest.PaintControlsRecoverACollectedGradientWithItsInk \
            StrokeStyleTest.PaintControlsStartAGradientWithoutArtwork \
            StrokeStyleTest.PaintControlsDrawTwoShapesFromOneGradientDefault \
            StrokeStyleTest.PaintControlsFitWhenEachShapeToolFinishes \
            StrokeStyleTest.PaintControlsFitIndependentMeshesFromOneDefault \
            StrokeStyleTest.PaintControlsStartANewMeshOnEachOutline \
            StrokeStyleTest.PaintControlsShareTilesAndKeepEachPlacementIndependent \
            StrokeStyleTest.StockPatternPreviewsYieldWithoutChangingSelection \
            StrokeStyleTest.StockPatternRefreshKeepsTheChosenTile \
            StrokeStyleTest.PaintPopoverStaysWithTheOpeningDocument \
            StrokeStyleTest.StockPatternImportFollowsThePickerDocument \
            StrokeStyleTest.PaintPopoverPicksOnceAndCannotPaintADifferentWindow \
            StrokeStyleTest.PaintControlsDeferStockPatternsAndResolveConflictingIds \
            StrokeStyleTest.PaintControlsChooseAPatternBeforeTheFirstShape \
            StrokeStyleTest.PaintControlsCopyEmbeddedStockTileWithoutExternalLinks \
            StrokeStyleTest.PaintControlsFitNewPenAndPencilPathsOnly \
            StrokeStyleTest.PaintControlsForgetGradientsOfReplacedDocument \
            StrokeStyleTest.PaintControlsRestoreHorizontalAndVerticalGradientStrokesTogether \
            StrokeStyleTest.PaintControlsDoNotRepaintAWholeStoryThroughSelectedLetters \
            StrokeStyleTest.PaintOpacityExpressionsPreserveOtherChannelsAndUndo \
            StrokeStyleTest.WidthExpressionsProtectArtworkInBothEditors \
            StrokeStyleTest.WidthUnitsAreDisplayOnlyAndSurviveMixedWidthsAndHairlines \
            StrokeStyleTest.FixedCloneDashesRoundTripInBothEditors \
            StrokeStyleTest.WidthEditReportsChangedCloneSpacingOnItsOwnDesktop \
            StrokeStyleTest.CompactWidthUnitsLeaveDashesAndNonScalingStrokesAlone
        run_suite test_tool-order \
            ToolOrderModel.ACompleteOrderRoundTripsAndResetNotifies \
            ToolOrderModel.InvalidAndDifferentToolSetsCannotLoseButtonsOrChangeTheProfile
        INKSCAPE_TEST_GUI=1 GSK_RENDERER=cairo run_suite test_tool-order \
            ToolOrderToolbar.LiveAndNewWindowsKeepButtonsActionsAndHiddenSlots \
            ToolOrderToolbar.SelectionUnitsSurviveGuidesButFollowRulersAndDocumentChanges
        run_suite test_sp-gradient \
            MeshObjectTest.FittingAReferencedMeshKeepsTheOriginalRowsAndDropsTheLink \
            MeshObjectTest.BatchFillsAreFittedIndependentlyAcrossUndoAndReload \
            MeshObjectTest.InvalidBatchDoesNotAddDefinitionsOrChangeAnyFill \
            MeshObjectTest.MeshStopRulesSurviveNewIdsAndReload \
            MeshObjectTest.CopiedRowsKeepInheritedCurrentColorAfterReload \
            MeshObjectTest.MeshCurrentColorTracksLiveOverrides \
            MeshObjectTest.MeshImportantTargetsKeepTheirOriginalPaintOnRefusal \
            MeshObjectTest.MeshImportantCornerRuleSurvivesNewIdsOrCopyIsRefused \
            MeshObjectTest.MeshChainFollowsEditsThroughAnUnusedIntermediate \
            MeshObjectTest.MeshRowRemovalRevalidatesCachedPatches \
            MeshObjectTest.MeshRowRemovalIncludesStopsAndPatches \
            MeshObjectTest.IncompleteRowsAndInvalidSidesCannotPopulateOrCopyAMesh \
            MeshObjectTest.ClearedPathsAndTensorsInvalidateAndRecoverTheMesh \
            MeshObjectTest.ClosedSidesCanOmitTheirLastPoint
        run_suite test_mesh-editor \
            MeshPreviewDocumentTest.AllFourPatchesFitAtBothScalesWithoutMovingTheMesh \
            MeshPreviewDocumentTest.TransparentAndSingularMeshesShowTheCheckerboard
        INKSCAPE_TEST_GUI=1 GSK_RENDERER=cairo run_suite test_mesh-editor \
            MeshEditorTest.TwoListsRefreshTheirOwnChangedPreview \
            MeshEditorTest.GeometryAndRootChangesRefreshOnlyTheirPreview \
            MeshDropperTest.CopiesSelectedFillsTogetherAndUndoesOnce \
            MeshDropperTest.RejectsSelfLockedAndTransparentHits \
            MeshDropperTest.SmallMovementsKeepMeshClickProtection \
            MeshDropperTest.ColorGesturesStillSample \
            MeshDropperTest.ReverseClickKeepsTheSelectionAndDropsAColor
        run_suite test_box-frame \
            BoxFrameTest.TransformedClipOutlineUsesTheDefinitionFrame \
            BoxFrameTest.ClippingPathsArePickedByTheirOutline
        run_suite test_text-baselines \
            TextBaselines.LegacyFlowedTypeWraps \
            TextBaselines.LegacyFlowedTypeCloneFrameAndReflow \
            TextBaselines.LegacyFlowedTypeCloneExclusion
        run_suite test_object-set \
            ObjectSetTest.ReleasedClipStaysWhereItWasDrawn \
            ObjectSetTest.ReleasedClipOfAnItemWithoutAnAreaKeepsItsShape \
            ObjectSetTest.ClipCommandsClearOnlyTheGeometricCopy \
            ObjectSetTest.ClipCommandsReleaseAnImportedOutlineWithoutInheritedPaint \
            ObjectSetTest.ClipCommandsKeepInternalClipsAndGroupsPainted \
            ObjectSetTest.ClipCommandsReleaseEverySharedPlacement \
            ObjectSetTest.InternalReleaseKeepsOneSharedTemplate \
            ObjectSetTest.ReleasedMaskIgnoresTheClip \
            ObjectSetTest.ReleasedMaskUsesEachOwnersContentUnits \
            ObjectSetTest.ReleasedMaskLeavesInternalOrStrokedTemplatesAlone
        run_suite test_lpe LPETest.PowerStrokeKeepsWidthsWhenOpenedOrBroken
        run_suite test_live-corners \
            LiveCorners.AbsoluteRoundsMeetBothSidesAtTheSpecifiedRadius \
            LiveCorners.OldCurvedRoundsAndRelativeTrimsKeepTheirGeometry \
            LiveCorners.FittedContactsRespectTheirNeighboursAndTheGroupLimit \
            LiveCorners.AmbiguousSidesStayApproximateAndInvalidContactsAreRejected \
            LiveCorners.ShortFirstHandleKeepsContinuousAndSharedRadii \
            LiveCorners.ACurvingSideCanFitMoreThanTheTangentEstimate \
            LiveCorners.CurvedSeamAndShortHandlesKeepTheirVisibleSplit \
            LiveCorners.AGeometricLimitKeepsItsUnroundedSourceOnReopen \
            LiveCorners.DragPreviewTracksTheEditedSplitThroughBothTransforms \
            LiveCorners.DragPreviewMapsClosedSeamAndOpenEndsToTheSource \
            LiveCorners.DragPreviewKeepsTheFinalCubicLoopAtACoincidentSeam \
            LiveCorners.DragPreviewUsesLimitedPeerEndpointsAndClearsUnusedMarkers
        INKSCAPE_TEST_GUI=1 PROOF_SHOW_WINDOWS=1 GSK_RENDERER=cairo run_suite test_type-selection-cues \
            TypeUnits.ConvertingBothSelectorsDoesNotEditTheText \
            TypeUnits.FontSizeCalculationsRespectUnitsAndRejectPartialEdits \
            TypeSelectionCues.TextSpacingCalculationsOnlyAffectSelectedCharacters \
            TypeSelectionCues.TextSpacingCalculationsKeepTheLineHeightUnit \
            TypeSelectionCues.TextSpacingCalculationsForShiftsAndRotation \
            TypeSelectionCues.CharacterShortcutsRespectTheActiveKeymap \
            TypeSelectionCues.CharacterActionsAtCaretAndAcrossMixedRuns \
            TypeSelectionCues.MissingGlyphCueTracksTypingUndoAndPreference \
            TypeSelectionCues.FallbackGlyphFollowsTheChosenFont \
            TypeSelectionCues.GlyphCuesIgnoreStaleHintsAndInvisibleCharacters \
            TypeSelectionCues.InlineKnotTracksFirstPositionedSpan \
            TypeSelectionCues.PointKnotIncludesRelativeBaselineOffsets \
            TypeSelectionCues.DirectAnchorSnapHonoursSourceAndStationaryTargetKinds \
            TypeSelectionCues.ClipOutlineRespectsForegroundArtwork \
            TypeSelectionCues.PickingUsesReplacementDocumentBeforeAnyEdit \
            TypeSelectionCues.ClipHoverFollowsTheGrabAreaAndDocument \
            TypeSelectionCues.TransformedClipAnchorAndCentreMoveInDocumentUnits \
            TypeSelectionCues.TransformedClipGroupFollowsCentreUndo \
            TypeSelectionCues.ObjectsPanelIsolatesOnlyTheSelectedContainer \
            TypeSelectionCues.ObjectsPanelEditsTheSelectedClipPlacement \
            TypeSelectionCues.ClipCommandsSwitchControlsWithoutChangingArtwork \
            TypeSelectionCues.ClipCentrePressCannotCrossDocuments \
            TypeSelectionCues.ClipCommandsRespectLayerSharedPathsAndInvalidSelection \
            TypeSelectionCues.ClipRectangleCornerFollowsUndoAndRedo \
            TypeSelectionCues.ClipContentsFollowLocksAndUndo \
            TypeSelectionCues.ClipCentreMovesASharedPathOnce \
            TypeSelectionCues.ClipCentreLeavesALockedOrHiddenOwnerAlone \
            TypeSelectionCues.GroupedCornersPopupCalculatesRadiusOnReturn \
            TypeSelectionCues.GroupedCornersPopupInvalidRadiusCancelsPreview \
            TypeSelectionCues.LiveCornerDragPreviewsBothEndsAndEscapeRestoresThePath \
            TypeSelectionCues.LiveCornerDotAndHitAreaKeepNearbyAnchorClickable \
            TypeSelectionCues.LiveCornerClickTogglesOneMemberAcrossObjects \
            TypeSelectionCues.LiveCornerSecondDragKeepsTheSubsetWithoutSelectingSplitEnds \
            TypeSelectionCues.LiveCornerMixedPeersKeepTheirChosenCornersOnASecondDrag \
            TypeSelectionCues.LiveCornerSelectionBelongsToOnePathAtASharedPoint \
            TypeSelectionCues.LiveCornerSplitPreservesAnUnrelatedCusp \
            TypeSelectionCues.LiveCornerSplitDoesNotPromoteSegmentEndsToAnchors \
            TypeSelectionCues.LiveCornerNativeRectangleWithSharedSideEndpoints \
            TypeSelectionCues.DetachedRoundSecondHandleRetractsInSvgAndUndo \
            TypeSelectionCues.FillKeepsAnchorsSelectedButOnlyChosenAnchorsShowBezierHandles \
            TypeSelectionCues.LiveRoundHandleDragCancelsOrCommitsItsLastSample \
            TypeSelectionCues.HandleMoveLeavesTheTangentOnlyForAnIntactLiveRound \
            TypeSelectionCues.InlineKnotMatchesCornerAndKeepsShaperHitArea
        run_suite test_sp-gradient \
            GradientRenderingTest.ReferenceFieldMatchesProductionSamplesIncludingPerceptualCmykEndpoints \
            GradientRenderingTest.ReferenceFieldUsesTheCurrentMixedProcessConversion \
            GradientRenderingTest.ReferenceFieldKeepsTheClassicPowerAndAlphaTogether \
            GradientRenderingTest.ReferenceFieldUsesEffectiveRadialStopsAndBothSidesOfAJump \
            GradientRenderingTest.ReferenceFieldReportsUnsupportedOrInvalidInputsWithoutAColour \
            GradientRenderingTest.PaintOpacityScalesEachRadialAndLinearStopOnce \
            GradientRenderingTest.AssignStopInkIsolatesSharedPaintAndUndoesInOneStep \
            GradientRenderingTest.AssignStopInkMergesRadialHandlesAndSplitsSharedVector \
            GradientRenderingTest.AssignStopInkKeepsIdStyledStopsWhenForking \
            GradientRenderingTest.AssignStopInkHonoursImportantRulesWithoutWrites \
            GradientRenderingTest.AssignStopInkRefusesAmbiguityAndConflictsWithoutWrites
        # The widget case constructs Object Attributes without desktop input.
        INKSCAPE_TEST_GUI=1 GSK_RENDERER=cairo run_suite test_spot-ink \
            SpotInkTest.SolidSpotViewsCompareDefinitionAndPressWithoutEditing \
            SpotInkTest.SolidSpotViewsKeepAnRgbDefinitionInACmykDocument \
            SpotInkTest.AssignPictureInkKeepsSamplesAndUndoesOnce \
            SpotInkTest.OpaqueGray16TakesAPictureInkWithoutLosingLevels \
            SpotInkTest.AssignPictureInkRejectsInvalidInputBeforeEditing \
            SpotInkTest.InspectorOnlyNamesThePicturesOwnInk \
            SpotInkTest.InspectorUsesValidatedPictureUntilSamplesChange \
            SpotInkTest.InspectorResolvesImageHrefAfterFallbackEdits \
            SpotInkTest.InspectorWidgetsRefreshWithoutChangingArt \
            SpotInkTest.TintLabelsKeepFourDecimals \
            SpotInkTest.RenamingRenamesTheInkAndKeepsTintLabels \
            SpotInkTest.RenamingKeepsFractionalTintLabels \
            SpotInkTest.RenamingKeepsRoundedLabelsAndPercentNames \
            SpotInkTest.NameGuardRejectsInvalidBytesBeforeWriting \
            SpotInkTest.NameGuardChecksAllDefinitionsBeforeCombining \
            SpotInkTest.NameGuardRefusesToCombineOnlyPartOfTheSourcePlate \
            SpotInkTest.NameGuardKeepsSeparateColourModelsAndExistingTints \
            SpotInkTest.NameGuardMovesThePlateRecordAndUndoesItWithTheInk \
            SpotInkTest.NameGuardRefusesToCombineOrSplitPlateRecords \
            SpotInkTest.EditDefinitionKeepsPrecisePlateChannels \
            SpotInkTest.EditDefinitionKeepsRgbAndLabNumbers \
            SpotInkTest.SharedPreviewRefusesEitherInkAndRegistration \
            SpotInkTest.SharedPreviewRequiresOneTintAndCompleteMetadata \
            SpotInkTest.RecolouringATintUpdatesItsPlateRecordInOneUndoStep \
            SpotInkTest.RecolouringRefusesAmbiguousPlateRecordsBeforeEditing \
            SpotInkTest.InksOfOneDefinitionCombineOnlyOnPurpose \
            SpotInkTest.MakingASpotNeedsANameWithoutAnotherPlate \
            SpotInkTest.RegistrationKeepsItsNameAndImportedNamesCanBeRepaired \
            SpotInkTest.TypingThroughAnotherInksNameLeavesThatInkAlone \
            SpotInkTest.RenamingRefusesOnlyExactReservedAndBlankNames \
            SpotInkTest.SwatchEditorExplainsANameItRefuses \
            SpotInkTest.SwatchEditorExplainsALockedPlateColour \
            SpotInkTest.SwitchingOnAgainTakesOnlyThisSwatchAndKeepsItsOpacity \
            SpotInkTest.TintDialogSyncsSliderAndNumber \
            SpotInkTest.InspectorShowsStopTintIndependentlyOfOpacity
        run_suite test_flat-ink-tint \
            FlatInkTintTest.OnlyOnePaintAndOneUndo \
            FlatInkTintTest.ExactReuseAndReload \
            FlatInkTintTest.RefusalsLeaveTheDocumentAlone \
            FlatInkTintTest.RejectsRecolouredOrConflictingTarget
        ;;
    clones)
        run_suite test_transform-stroke \
            TransformStrokeTest.SharedClipForkAndRetainedSibling \
            TransformStrokeTest.CloneKeepsDashesWhenItSuppliesWidthOrPattern \
            TransformStrokeTest.CloneKeepsProtectedAndSourceOwnedDashDeclarations \
            TransformStrokeTest.CloneDashNoticeOnlyForChangedPatterns \
            TransformStrokeTest.CloneInReferencedGroupKeepsEachInheritedWidth \
            TransformStrokeTest.WidthsAskedForReachClones \
            TransformStrokeTest.TiledCloneRowsFollowScaleStrokeWidth \
            TransformStrokeTest.TiledCloneKeepsSingularAndReferencedArrayPlacements \
            TransformStrokeTest.SharedClipDefinitionTransformSurvivesMoveAndUndo \
            TransformStrokeTest.SharedClipIntersectionSurvivesMoveAndUndo \
            TransformStrokeTest.MarkerPatternFollowsEachOwner \
            TransformStrokeTest.SplitMarkerBounds \
            TransformStrokeTest.MarkerAttachedDuringSnapshot \
            TransformStrokeTest.PrintMarkerSiblingsWithoutNestedMarkers \
            TransformStrokeTest.NestedViewportPickingAndUpdates \
            TransformStrokeTest.UnlinkKeepsInstanceContextPaint \
            TransformStrokeTest.UnlinkKeepsGradientWithNoneFallback \
            TransformStrokeTest.UnlinkLeavesInheritedPaintOpenToDependentUses \
            TransformStrokeTest.UnlinkedGroupChildrenStillInheritContextPaint \
            TransformStrokeTest.HairlineBelongsToTheClone \
            TransformStrokeTest.ClonedSourceMaskKeepsItsOwnPen \
            TransformStrokeTest.ClonedMaskComposesAcrossEdits \
            TransformStrokeTest.ClonedMaskFollowsItsSource \
            TransformStrokeTest.ClonedMaskRefreshesWhenItsPenChanges \
            TransformStrokeTest.ClonedMaskKeepsUnsupportedResourcesUneven
        ;;
    pictures)
        PROOF_SHOW_WINDOWS=1 run_suite test_file-open-progress \
            FileOpenProgressTest.OnlyTheRequestedDocument \
            FileOpenProgressTest.FastOpenStaysHiddenAndCancelSurvivesClose \
            FileOpenProgressTest.StartupStillClosesIndependently \
            FileOpenCancelTest.CancelStopsFileOpenBeforeAnyFallback
        INKSCAPE_TEST_GUI=1 GSK_RENDERER=cairo run_suite test_links-panel \
            LinksPanelTest.ListSelectFilterCancelRelinkAndUndo \
            LinksPanelTest.SwitchingDocumentsDuringRelinkCannotRetargetIt \
            LinksPanelTest.DeletingTheChosenPictureCannotReplaceTheNextRow \
            LinksPanelTest.SelectNewPlacementBeforeTheListUpdates \
            LinksPanelTest.OriginalLocationReloadsAndFailedDecodePreservesLinkAndUndo \
            LinksPanelTest.DifferentProportionsKeepThePlacementThroughUndoRedoAndRefresh \
            LinksPanelTest.GoToSecondPictureInClonedGroupKeepsItsRow
        run_suite colors-spaces-cmyk-test ColorsSpacesCmyk.FourDecimalProcessChannels
        run_suite colors-spaces-cms-test \
            ColorsSpacesCms.FourDecimalProcessChannels ColorsSpacesCms.printColor \
            ColorsSpacesCms.realColor ColorsSpacesCms.renderingIntent
        run_suite test_colors_document-cms \
            ColorDocumentCMSObjsTest.applyConversion ColorDocumentCMSObjsTest.compactProfileComponents \
            ColorDocumentCMSDefsTest.loadDocument \
            ColorDocumentCMSDefsTest.FourDecimalCmykStopKeepsProfileOnReload
        direct_form_cases=()
        if pkg-config --atleast-version=26.8 poppler; then
            direct_form_cases=(
                AiNativeImportTest.RgbOverprintDirectFormUsesItsOwnMarkedStates
                AiNativeImportTest.RgbOverprintDirectFormKeepsSharedOriginalAndPagePaint
                AiNativeImportTest.RgbOverprintDirectFormRequiresAnUnambiguousLocalPair
            )
        fi
        run_suite test_ai-native-import \
            "${direct_form_cases[@]}" \
            AiNativeImportTest.ALinkedPdfPageShowsTheSelectedPageCroppedToItsCropBox \
            AiNativeImportTest.RgbOverprintPageChecksItsCombinedColourWithoutChangingTheSource \
            AiNativeImportTest.RgbOverprintPreviewOnlyChangesExclusivelyMarkedPairs \
            AiNativeImportTest.RgbOverprintOnAPageWithAnImageKeepsItsPixelsAndRejectsInheritedForms \
            AiNativeImportTest.RgbOverprintLeafFormsKeepTheirPaintAndLocalStates \
            AiNativeImportTest.RgbOverprintLeafFormsRejectInheritedInkAndUninspectedDrawing \
            AiNativeImportTest.RgbOverprintNestedFormsKeepIndependentPaintBesideAPair \
            AiNativeImportTest.RgbOverprintNestedFormsShareThePageBudgetAndRejectAmbiguousStates \
            AiNativeImportTest.EndpointPaddingUsesIllustratorsFirstEndStop \
            AiNativeImportTest.InteriorAndMatchingEndStopsSurviveNativeResave \
            AiNativeImportTest.FourDecimalCmykSurvivesSvgAndTwoNativeSaves \
            AiNativeImportTest.WrittenRecordsRefuseUnsupportedEffectsOnLayersAndTheRoot \
            AiNativeImportTest.FinalGroupKeepsItsOwnTransparencyAcrossTheLayerBoundary \
            AiNativeImportTest.WrittenTransparencyReadsBackOnEachObjectAndGroup \
            AiNativeImportTest.OpenProgressCanCancelEachStageAndReopenCleanly \
            AiNativeImportTest.MissingPictureComparesTheCompositeAtTheKeptResolution \
            AiNativeImportTest.MissingLinkUsesOnlyTheMatchedPagePixelsUntilRelink \
            AiNativeImportTest.MissingLinkUsesTheImageAloneAndChecksOverlaidArtwork \
            AiNativeImportTest.MissingLinkRejectsUncertainPageMatches \
            AiNativeImportTest.MissingPictureSamplingRespectsRotationAndUnavailablePreviews \
            AiNativeImportTest.ALinkedPictureThatIsGoneIsLeftOutOfTheComparison \
            AiNativeImportTest.RepeatedNativePicturesShareOnlyIdenticalDecodedSamples \
            AiNativeImportTest.RepeatedNativePicturesRespectInkAndDocumentBoundaries \
            AiNativeImportTest.AClippingPathsFillLiesUnderWhatItClipsAndItsStrokeOverIt \
            AiNativeImportTest.PaintedClipKeepsTheEditedBorderAndOrderAcrossNativeSave \
            AiNativeImportTest.UnclippedPathGrowsThroughItsMaskInOneUndo \
            AiNativeImportTest.EditedOrSharedMaskBackdropStaysFinite \
            AiNativeImportTest.UnclippedOpacityMaskBackdropIncludesOffboardArtworkAndStrokes \
            AiNativeImportTest.UnclippedOpacityMasksCompositeOnWhiteAndKeepNestedCoverage \
            AiNativeImportTest.WrittenOpacityMasksReadBackAndDrawAsTheyDid \
            AiNativeImportTest.MasksMadeInProofAreWrittenWithClipOn \
            AiNativeImportTest.MasksOutsideTheWrittenSubsetAreRefusedByName \
            AiNativeImportTest.LegacyPicturesKeepOpaquePixelsTransformsAndFitting \
            AiNativeImportTest.LegacyPicturesKeepGrayAndCmykSamples \
            AiNativeImportTest.ProcessChannelsAndBlackOnlyGray \
            AiNativeImportTest.LabSpotTintAndRegistration \
            AiNativeImportTest.WrittenBoxRotationKeepsNearMatchingGroupsOnBothSidesOfTolerance \
            AiNativeImportTest.WrittenBoxRotationKeepsResetTextAndPictureWithoutMovingEither \
            AiNativeImportTest.WrittenBoxRotationOmitsResetForStretchedOrCroppedPicturesAndLegacyRecords \
            AiNativeImportTest.MiterLimitsDistinguishStrokedTextAppearances \
            AiNativeImportTest.WrittenTypeKeepsMiterLimitsAcrossRepeatedLettersAndSpaces \
            AiNativeImportTest.WrittenNestedBaselineShiftsAreCountedOnce \
            AiNativeImportTest.WrittenTypeKeepsGapsInInheritedCharacterLines \
            AiNativeImportTest.TypeChecksVisibilityAtTheCharacters \
            AiNativeImportTest.SkewedTypeChecksHiddenSpansBeforeOutlining \
            AiNativeImportTest.TypeOutsideTheWrittenSubsetIsRefusedByName \
            AiNativeImportTest.NativeSaveKeepsIndividuallyHiddenArtworkOutOfItsPdf \
            AiNativeImportTest.OffboardNoticeOnlyForVisiblePrintableArtwork \
            AiNativeImportTest.OffboardNoticeUsesTheUnionOfArtboards \
            AiNativeImportTest.OffboardNoticeRequiresMatchingPages \
            AiNativeImportTest.EveryArtboardMustMatch \
            AiNativeImportTest.ImportedOverlappingArtboardsRemainSeparate \
            AiNativeImportTest.OversetAreaTypeNeedsALaidOutLine \
            AiNativeImportTest.ParagraphIndentLimitsApplyToWrittenValues \
            AiNativeImportTest.WrittenTabRulersKeepDistinctStopsAndValidIntervals \
            AiNativeImportTest.HiddenAreaParagraphsKeepTheLastLinesIndents \
            AiNativeImportTest.FinalAreaBreaksStayWithTheirOwnStories \
            AiNativeImportTest.EmptyAreaWrapCannotInsertAParagraph \
            AiNativeImportTest.EmptyAreaLinesKeepHyphenationAcrossForcedBreaks \
            AiNativeImportTest.JustifiedAreaTypeStillFitsEarlierRowsAfterEnter \
            AiNativeImportTest.ParagraphSpansKeepEmptyLinesAndTheirOwnSettings \
            AiNativeImportTest.EnterKeepsPositionedEmptyRowsInTheOriginalParagraphs \
            AiNativeImportTest.SolidSpotTintsKeepFourDecimalPercent \
            AiNativeImportTest.GradientSpotTintsKeepFourDecimalPercent \
            AiNativeImportTest.StrokeDashLimitRoundTripsOrRefuses \
            AiNativeImportTest.StrokeDashLimitChecksWhatRoundsToZero \
            AiNativeImportTest.StrokeDashLimitPreservesFileAndUndo \
            AiNativeImportTest.PicturesInASpotInkStayInIt \
            AiNativeImportTest.CalibratedGrayPreviewBelongsOnlyToItsRetainedSamples \
            AiNativeImportTest.GrayCalibrationWarningsFollowOnlyWrittenPictures \
            AiNativeImportTest.RetainedSamplesBindingFollowsImageByteEdits \
            AiNativeImportTest.ProcessLabWarningsFollowWrittenPaint \
            AiNativeImportTest.ProcessLabWarningsRequireAcceptedRecords \
            AiNativeImportTest.WrittenRecordsKeepInksDefinedInLabAndRgb \
            AiNativeImportTest.WrittenTypeInInksNamesTheirArtStylesAndReadsBack
        run_pdf_check devicen-preview 1
        run_pdf_check prepress-colors 50
        run_pdf_check gray16 9 --illustrator-copies --interpolation-controls
        run_pdf_check cmyk16 13 --interpolation-controls --no-press
        run_pdf_check cmyk16 1 --only-icc
        run_pdf_check process16 5
        run_pdf_check colour-key 2
        run_pdf_check cmyk-mask 3
        run_pdf_check mask16 5
        run_pdf_check mask16 1 --only mask-reprint
        run_pdf_check mask16 1 --only interpolation
        run_pdf_check mask16 1 --only mask-guards
        run_pdf_check mask16 3 --only icc
        run_pdf_check mask16 2 --only icc-mixed
        run_pdf_check mask16 3 --only calibrated
        run_pdf_check mask16 2 --only calibrated-mixed
        run_pdf_check mask16 2 --only calibrated-luminosity --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check mask16 2 --only cmyk-luminosity --pdftocairo "$prefix/bin/pdftocairo.exe"
        run_pdf_check mask16 9 --only calibrated-comparison
        run_pdf_check rgb16-tiff 3
        run_pdf_check picture-channels 4
        run_pdf_check png-depth 2
        run_pdf_check png-depth 1 --only-interpolation
        run_pdf_check png-depth 1 --only mono
        run_pdf_check png-depth 1 --only mono-bypass
        run_pdf_check png-depth 1 --only native-gray8
        run_pdf_check png-depth 1 --only native-gray16
        run_pdf_check png-depth 1 --only native-gray16-opaque
        run_pdf_check png-depth 1 --only native-gray16-exclusions
        run_pdf_check device16-fallback 1
        run_pdf_check calibrated-grey 2 --only-wide
        run_pdf_check calibrated-grey 1 --reprint-icc
        run_pdf_check spot16 6
        placed=$(mktemp -d "$build/placed.XXXXXXXX")
        python -sPB ../../testfiles/cli_tests/ai-transparency-output-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --layers-only --output "$(cygpath -am "$placed/layers")" | tr -d '\r' | tee "$placed/layers.log"
        grep -Fxq 'PASS editable layer and child settings' "$placed/layers.log"
        PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB ../../testfiles/cli_tests/ai-mask-output-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --pdftocairo "$prefix/bin/pdftocairo.exe" --growth-only --output "$(cygpath -am "$placed/growth")" \
            | tr -d '\r' | tee "$placed/growth.log"
        grep -Fq 'PASS embedded shows growth and keeps the gap' "$placed/growth.log"
        PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB ../../testfiles/cli_tests/ai-interchange-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --pdftoppm "$prefix/bin/pdftoppm.exe" --painted-clip-only --output "$(cygpath -am "$placed/painted")" \
            | tr -d '\r' | tee "$placed/painted.log"
        grep -Fxq '10/10 painted clip checks passed.' "$placed/painted.log"
        PYTHONPATH="${PROOF_PDF_READER:-}" python -sPB ../../testfiles/cli_tests/placed-page-export-smoke.py \
            --inkscape "$out/bin/inkscape.exe" --dll-dir "$prefix/bin" --data-dir "$INKSCAPE_DATADIR" \
            --pdftoppm "$prefix/bin/pdftoppm.exe" --output "$(cygpath -am "$placed/result")" \
            | tr -d '\r' | tee "$placed/cases.log"
        # The seven native controls run with the linked PDF crop, orientation and layer checks.
        test "$(grep -c '^PASS native AI:' "$placed/cases.log")" -eq 7
        grep -Fq '149/149 checks passed.' "$placed/cases.log"
        run_pdf_check spot16-mask 15 --interpolation-controls
        run_pdf_check spot16-mask 7 --only resave --interpolation-controls hidden-ink \
            --interpolation-controls tint --interpolation-controls missing-mask
        run_pdf_check spot16-mask 3 --only tinted-reprint
        run_pdf_check spot16-mask 2 --only precise-resave
        run_pdf_check spot16-mask 2 --only luminosity --pdftocairo "$prefix/bin/pdftocairo.exe"
        ;;
esac

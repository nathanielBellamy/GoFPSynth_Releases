#!/bin/sh
# run_e2e.sh - Build FM1 Open's browser engine natively with midi-ranger inside
# (a tree from stage.sh) plus fm1_e2e.c, and run it.
#
#   src/platform/fm1/e2e/run_e2e.sh <staged dir> <build dir>
#
# CI runs this (.github/workflows/fm1.yml). It compiles and runs FM1 Open's code.
set -eu
staged=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
cd "$staged"
srcs=$(find app web/engine web/synth third_party/synth -name '*.c' ! -path 'app/board/*' ! -path 'app/synth/*' | sort)
# macOS's linker refuses undefined weak symbols (FM1 Open's optional panel hook); Linux's allows them.
weak=""
[ "$(uname)" = Darwin ] && weak="-Wl,-U,_groove_midi_panel_track_reset"
# FM1 Open's browser-build flags (tools/Build-Web.ps1), natively.
${CC:-clang} $weak -std=c11 -O2 -fwrapv -fno-fast-math -ffp-contract=off -DFM1_HOST_TEST -DFM1_OPEN_WEB \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-array-parameter \
    -Iweb/engine -Iweb/synth -Ithird_party/synth -Isdk/include -Iapp/synth -Iapp \
    $srcs "$here/fm1_e2e.c" -lm -o "$out/fm1_e2e"
"$out/fm1_e2e" "$out/fm1-e2e-screen.ppm"

#!/bin/sh
# Check ORBIT's EQ presets against Rockbox's own equaliser code: builds
# Rockbox's fixed-point filter functions (lib/rbcodec/dsp/dsp_filter.c) for
# this computer, works out what each preset really does at 20 Hz - 20 kHz,
# and compares that with the curves tools/eqfit.py designed.
#   ./run.sh /path/to/rockbox-source
set -e
here=$(cd "$(dirname "$0")" && pwd)
rb=${1:?usage: $0 /path/to/rockbox-source}
out=${TMPDIR:-/tmp}/orbit-eqcheck
mkdir -p "$out"
cc -O1 -w -I"$here/shim" -I"$rb/lib/rbcodec/dsp" -I"$rb/lib/fixedpoint" -I"$rb/apps" \
   -I"$rb/firmware/include" -I"$here/../../../src" \
   "$here/eqcheck.c" "$here/rg.c" "$rb/lib/rbcodec/dsp/dsp_filter.c" "$rb/lib/fixedpoint/fixedpoint.c" \
   -lm -o "$out/eqcheck"
python3 "$here/compare.py" "$out/eqcheck"

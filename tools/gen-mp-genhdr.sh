#!/bin/bash
# gen-mp-genhdr.sh — generate MicroPython's genhdr/ (qstrs, module registry,
# root pointers, compressed-text table, mpversion.h) for a port compiled by
# this toolchain, by running upstream's own pipeline (py/mkrules.mk +
# py/py.mk: makeqstrdefs.py pp/split/cat, makeqstrdata.py, makemoduledefs.py,
# make_root_pointers.py, makecompresseddata.py, makeversionhdr.py) over
# exactly the TUs and cpp flags the caller compiles.
#
# Usage:
#   tools/gen-mp-genhdr.sh <micropython_root> <out_dir> \
#       --cppflags <flags...> --sources <files.c...>
#
# Writes <out_dir>/genhdr/*; put `-I<out_dir>` in the cppflags so the TUs (and
# this script's own preprocess) resolve `#include "genhdr/..."` against it.
# The cppflags are the compile flags WITHOUT -E/-P (line markers are needed by
# makeqstrdefs.py split); -DNO_QSTR is added here, as upstream does.
#
# Why not ports/minimal's genhdr: it holds the qstrs of minimal's config and
# sources, not of the port being built — dos8086 enables float/math/etc., and
# every upstream merge adds qstrs, so a borrowed genhdr goes stale (missing
# MP_QSTR_* -> "undefined identifier" in minic).
#
# mpversion.h's build date reaches the binary (sys.version), so unless the
# caller sets SOURCE_DATE_EPOCH it is pinned to the micropython HEAD commit
# time: the same checkout always yields the same image.
set -euo pipefail

usage() { echo "usage: $0 <micropython_root> <out_dir> --cppflags <flags...> --sources <files...>" >&2; exit 2; }
[ $# -ge 4 ] || usage
MP="$1"; OUT="$2"; shift 2
[ "$1" = --cppflags ] || usage; shift
CPPFLAGS=()
while [ $# -gt 0 ] && [ "$1" != --sources ]; do CPPFLAGS+=("$1"); shift; done
[ $# -gt 0 ] || usage; shift
SRCS=("$@")
[ ${#SRCS[@]} -gt 0 ] || usage

H="$OUT/genhdr"
rm -rf "$H"
mkdir -p "$H"

if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
	SOURCE_DATE_EPOCH=$(git -C "$MP" log -1 --format=%ct 2>/dev/null || echo 0)
fi
export SOURCE_DATE_EPOCH
python3 "$MP/py/makeversionhdr.py" "$H/mpversion.h" >/dev/null

# pp: preprocess every TU with -DNO_QSTR (line markers kept: split keys on
# them).  The NO_QSTR guards keep the not-yet-generated headers out.
: > "$H/qstr.i.last"
for f in "${SRCS[@]}"; do
	clang -E "${CPPFLAGS[@]}" -DNO_QSTR "$f" >> "$H/qstr.i.last"
done

for mode in qstr module root_pointer compress; do
	python3 "$MP/py/makeqstrdefs.py" split "$mode" "$H/qstr.i.last" "$H/$mode" _ >/dev/null
done
python3 "$MP/py/makeqstrdefs.py" cat qstr _ "$H/qstr" "$H/qstrdefs.collected.h" >/dev/null
python3 "$MP/py/makeqstrdefs.py" cat module _ "$H/module" "$H/moduledefs.collected" >/dev/null
python3 "$MP/py/makeqstrdefs.py" cat root_pointer _ "$H/root_pointer" "$H/root_pointers.collected" >/dev/null
python3 "$MP/py/makeqstrdefs.py" cat compress _ "$H/compress" "$H/compressed.collected" >/dev/null

# qstrdefs.generated.h (py/py.mk): py/qstrdefs.h + the port's qstrdefsport.h
# (if any) + the collected set, run through cpp with Q(...) lines protected.
QSTR_DEFS=("$MP/py/qstrdefs.h")
for src in "${SRCS[@]}"; do
	d=$(dirname "$src")
	if [ -f "$d/qstrdefsport.h" ]; then QSTR_DEFS+=("$d/qstrdefsport.h"); break; fi
done
cat "${QSTR_DEFS[@]}" "$H/qstrdefs.collected.h" | sed 's/^Q(.*)/"&"/' \
	| clang -E "${CPPFLAGS[@]}" -x c - | sed 's/^\"\(Q(.*)\)\"/\1/' > "$H/qstrdefs.preprocessed.h"
python3 "$MP/py/makeqstrdata.py" "$H/qstrdefs.preprocessed.h" > "$H/qstrdefs.generated.h"
python3 "$MP/py/makecompresseddata.py" "$H/compressed.collected" > "$H/compressed.data.h"
python3 "$MP/py/makemoduledefs.py" "$H/moduledefs.collected" > "$H/moduledefs.h"
python3 "$MP/py/make_root_pointers.py" "$H/root_pointers.collected" > "$H/root_pointers.h"

echo "  genhdr: $(grep -c '^QDEF' "$H/qstrdefs.generated.h") qstrs, $(grep -c '^#define MODULE_DEF_' "$H/moduledefs.h") modules -> $H"

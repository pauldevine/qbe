#!/bin/bash
# check-frontend.sh : the checks of minic that need no emulator, for CI and
# for a quick look before tools/test-dos.sh.
#   1. minic builds, and its grammar has the expected number of conflicts.
#   2. Every probe that test-dos.sh runs compiles to i8086 assembly, by minic
#      and qbe, in each of its memory models.
# Env: JOBS (default 8).
set -u
cd "$(dirname "$0")/.." || exit 2
CONFLICTS=115
OUT=build/check-frontend
mkdir -p "$OUT"; rm -f "$OUT"/*.err
fail=0

make qbe > "$OUT/qbe.log" 2>&1 || { cat "$OUT/qbe.log"; exit 1; }
# make does not see every change to minic.y
rm -f minic/minic; touch minic/minic.y
make minic/minic > "$OUT/minic.log" 2>&1 || { cat "$OUT/minic.log"; exit 1; }
# "conflicts: 115 shift/reduce" or "115 shift/reduce conflicts"
sr=$(sed -nE 's/.*[^0-9]([0-9]+) shift\/reduce.*/\1/p' "$OUT/minic.log" | head -1)
if [ "$sr" != $CONFLICTS ] || grep -q 'reduce/reduce' "$OUT/minic.log"; then
	echo "FAIL grammar: $CONFLICTS shift/reduce conflicts expected:"
	grep -i conflict "$OUT/minic.log"
	fail=1
else
	echo "ok   grammar: $sr shift/reduce conflicts"
fi

# as in build-example.sh
TYPES='
s/\bunsigned short int\b/unsigned short/g
s/\bunsigned long int\b/unsigned long/g
s/\bsigned short int\b/short/g
s/\bsigned long int\b/long/g
s/\blong long int\b/long long/g
s/\blong int\b/long/g
s/\bshort int\b/short/g
s/\bsigned char\b/char/g
s/\bsigned short\b/short/g
s/\bsigned long long\b/long long/g
s/\bsigned long\b/long/g
s/\bsigned int\b/int/g
s/\bsigned\b//g
'
one() { # one <source> <model>
	MODEL=$2; . tools/model-defs.sh
	b="$OUT/$(basename "$1" .c)-$2"
	case "$1" in
	*/ck_*) cpp="${CLANG:-clang} -E -P -undef -nostdinc -DMSDOS -D__DOS__ -D__MINIC__
			-Iminic/dos/ckermit/include" fix=tools/ckermit/fixups.pl ;;
	*)      cpp="cpp -P -nostdinc -isysroot/var/empty -DDOS -D__TURBOC__
			-Iminic/include -Iminic/dos/examples" fix=/dev/null ;;
	esac
	if $cpp $MODEL_DEFS "$1" 2> "$b.err" | perl -p $fix |
			tr -d '\r\032' | sed "$TYPES" > "$b.pp.c" &&
	   minic/minic -m "$2" < "$b.pp.c" > "$b.ssa" 2>> "$b.err" &&
	   ./qbe -t i8086 -m "$2" "$b.ssa" > "$b.asm" 2>> "$b.err"; then
		echo ok
	else
		echo "FAIL $1 ($2): $(grep -v '^$' "$b.err" | head -1)"
	fi
}
export -f one; export OUT TYPES
grep -oE '"minic/dos/examples/[^":]+\.c:[^":]+:[a-z]+"' tools/test-dos.sh | tr -d '"' |
	awk -F: '{ print $1, $3 }' | sort -u > "$OUT/probes.txt"
xargs -P "${JOBS:-8}" -L 1 bash -c 'set -o pipefail; one "$1" "$2"' _ < "$OUT/probes.txt" > "$OUT/result.txt"
n=$(wc -l < "$OUT/probes.txt" | tr -d ' ')
ok=$(grep -c '^ok$' "$OUT/result.txt")
grep -v '^ok$' "$OUT/result.txt" | sort
if [ "$ok" != "$n" ] || [ "$n" -lt 400 ]; then
	echo "FAIL probes: $ok of $n compile"
	fail=1
else
	echo "ok   probes: $n compile"
fi
exit $fail

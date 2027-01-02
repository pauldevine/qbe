#!/bin/bash
# Regression gate for the i8086 DOS pipelines.
#
# Each entry below names a source file and a size budget (in bytes).
# Each test rebuilds the program through the relevant pipeline (.COM
# for tiny model, .EXE for medium model) and fails if either the build
# fails or the resulting image exceeds its size budget.
#
# Run alongside tools/test.sh for full coverage:
#   tools/test.sh all       # QBE SSA-level tests
#   tools/test-dos.sh       # DOS pipeline + size budgets
#   tools/test-dos.sh -j 8  # the same tests, split over 8 copies of the tree

set -u

QBE_DIR="$(cd "$(dirname "$0")/.." && pwd)"
TMP="${TEST_DOS_TMP:-/tmp}"

# -j N: build once, copy the tree N times (the build scripts write to fixed
# paths under build/), and let copy I run every Nth test in its own DOSBox.
# A copy that ends without writing its counts is a failure.
if [ "${1:-}" = -j ]; then
	jobs="$2"
	make -C "$QBE_DIR" -s qbe minic/minic || exit 1
	top="$(mktemp -d -t test-dos-jobs.XXXXXX)"
	trap 'rm -rf "$top"' EXIT
	i=0
	while [ "$i" -lt "$jobs" ]; do
		mkdir -p "$top/$i/tmp"
		rsync -a --exclude /build --exclude /.git --exclude /.claude \
			"$QBE_DIR/" "$top/$i/qbe/" || exit 1
		TEST_DOS_TMP="$top/$i/tmp" TEST_DOS_SHARD="$i/$jobs" \
			"$top/$i/qbe/tools/test-dos.sh" > "$top/$i/log" 2>&1 &
		i=$((i + 1))
	done
	wait
	pass=0; fail=0; skip=0; i=0
	while [ "$i" -lt "$jobs" ]; do
		grep -v -e '\[built\]$' -e '^DOS pipeline:' "$top/$i/log"
		if read -r p f s < "$top/$i/tmp/counts"; then
			pass=$((pass + p)); fail=$((fail + f)); skip=$((skip + s))
		else
			echo "job $i ended early [FAIL]"
			fail=$((fail + 1))
		fi
		i=$((i + 1))
	done
	echo "DOS pipeline: $pass ok, $fail FAILED, $skip skipped"
	[ "$fail" -eq 0 ]
	exit
fi

# mine: is the next test this job's?  Always, without -j.
SHARD="${TEST_DOS_SHARD:-0/1}"
ntest=0
mine() {
	ntest=$((ntest + 1))
	[ $((ntest % ${SHARD#*/})) -eq "${SHARD%/*}" ]
}

# --- .COM smoke tests ------------------------------------------------------
#
# Each entry: a source file in minic/dos/tests/ + a size budget (bytes).
# Budgets are set with a small headroom over the current size so any
# real regression in libstub size or codegen bloat fails the gate.
# Bumping a limit is a code smell -- if a test needs more room on
# purpose, split the heavy bits into a separate .EXE test instead.
#
SMOKE_TESTS=(
	"com_smoke.c:4096"      # printf/sprintf, near-ptr arith, INT 21h
	"long_math.c:6144"      # Kl codegen + libstub divmod32 helpers
	"fileio.c:4096"         # fopen/fputs/fread/fclose roundtrip
)

# --- .COM runtime tests ----------------------------------------------------
#
# Each entry: `<src>:<golden>:<model>` (model is tiny or small for .COM).
# Built via tools/build-com-test.sh --model=<model>, run in the batched
# DOSBox boot alongside the .EXE runtime tests.  The .COM libstub has STUB printf/file
# I/O (the real versions live in libstub_to_exe.py and are .EXE-only), so
# .COM probes must output via inline-asm INT 21h AH=40h on top of the
# real _sprintf in libstub.asm.  See minic/dos/examples/tinyprobe.c for
# the pattern.
#
COM_RUNTIME_TESTS=(
	"minic/dos/examples/tinyprobe.c:minic/dos/tests/tinyprobe.golden.txt:tiny"
	"minic/dos/examples/huge_arith_probe.c:minic/dos/tests/huge_arith_probe.golden.txt:tiny"
	"minic/dos/examples/malloc_bx_probe.c:minic/dos/tests/malloc_bx_probe.golden.txt:tiny"
)

# --- DOS runtime tests -----------------------------------------------------
#
# Each entry: `<src>:<golden>:<model>`.  The probe is built via
# tools/build-example.sh --model=<model>; all runtime probes then execute
# together under ONE headless DOSBox boot (tools/run-dos-batch.sh, see
# "batched runtime execution" below) and each CRLF-stripped stdout is
# diff'd against its golden.  Skipped (not failed) when DOSBox is missing.
#
RUNTIME_TESTS=(
	# Small model (.EXE, near code + near data).  All code coalesces into
	# one _TEXT frame (omf_link name-coalescing); libstub keeps its native
	# near ABI and the EXE epilogue is reverse-transformed (see
	# libstub_to_exe.py near_code_model/unfar_epilogue).  cstrprobe has a
	# small-specific golden: %p prints a 16-bit near pointer (5678, the
	# C-correct truncation of (char*)0x12345678L).
	"minic/dos/examples/cprobe.c:minic/dos/tests/cprobe.golden.txt:small"
	"minic/dos/examples/cstrprobe.c:minic/dos/tests/cstrprobe.golden.small.txt:small"
	"minic/dos/examples/fnptrprobe.c:minic/dos/tests/fnptrprobe.golden.txt:small"
	"minic/dos/examples/mathprobe.c:minic/dos/tests/mathprobe.golden.txt:small"
	"minic/dos/examples/dosapi_probe.c:minic/dos/tests/dosapi_probe.golden.txt:small"
	"minic/dos/tests/fileio.c:minic/dos/tests/fileio_exe.golden.txt:small"
	"minic/dos/examples/cstrprobe.c:minic/dos/tests/cstrprobe.golden.txt:compact"
	"minic/dos/examples/compactprobe_extra.c:minic/dos/tests/compactprobe_extra.golden.txt:compact"
	"minic/dos/examples/fnptrprobe.c:minic/dos/tests/fnptrprobe.golden.txt:compact"
	"minic/dos/examples/farretprobe.c:minic/dos/tests/farretprobe.golden.txt:compact"
	"minic/dos/examples/cstrprobe.c:minic/dos/tests/cstrprobe.golden.txt:large"
	"minic/dos/examples/compactprobe_extra.c:minic/dos/tests/compactprobe_extra.golden.txt:large"
	"minic/dos/examples/fnptrprobe.c:minic/dos/tests/fnptrprobe.golden.txt:large"
	"minic/dos/examples/farretprobe.c:minic/dos/tests/farretprobe.golden.txt:large"
	"minic/dos/examples/cstrprobe.c:minic/dos/tests/cstrprobe.golden.txt:huge"
	# compactprobe_extra is intentionally a non-normalising-arith probe
	# (`(char *)0x12345000L + 7 == 12345007`).  Phase B of [[huge-mode-plan]]
	# makes huge mode normalise such CAddr arithmetic — so the same source
	# yields a DIFFERENT (correct under huge) result.  Keep the probe gated
	# on compact/large only; huge_norm_probe below pins the normalised
	# semantics under huge instead.
	"minic/dos/examples/fnptrprobe.c:minic/dos/tests/fnptrprobe.golden.txt:huge"
	"minic/dos/examples/farretprobe.c:minic/dos/tests/farretprobe.golden.txt:huge"
	"minic/dos/examples/huge_norm_probe.c:minic/dos/tests/huge_norm_probe.golden.txt:huge"
	"minic/dos/examples/huge_ptreq_probe.c:minic/dos/tests/huge_ptreq_probe.golden.txt:huge"
	"minic/dos/examples/hugeprobe.c:minic/dos/tests/hugeprobe.golden.txt:huge"
	"minic/dos/examples/mediumprobe.c:minic/dos/tests/mediumprobe.golden.txt:medium"
	"minic/dos/examples/mediumprobe.c:minic/dos/tests/mediumprobe.golden.txt:large"
	"minic/dos/examples/mediumprobe.c:minic/dos/tests/mediumprobe.golden.txt:huge"
	"minic/dos/examples/kl_ternary_mul_probe.c:minic/dos/tests/kl_ternary_mul_probe.golden.txt:medium"
	"minic/dos/examples/kl_ternary_mul_probe.c:minic/dos/tests/kl_ternary_mul_probe.golden.txt:compact"
	"minic/dos/examples/kl_ternary_mul_probe.c:minic/dos/tests/kl_ternary_mul_probe.golden.txt:large"
	# Single-precision software float (no 8087): native `float` lowers to
	# _sf_* helper calls.  Arithmetic/compare/convert are model-independent
	# (medium probes below); far-data float load/store goes through the
	# loadfs/storefs ops (float_fardata_probe, compact/large/huge).
	"minic/dos/examples/softfloat_probe.c:minic/dos/tests/softfloat_probe.golden.txt:medium"
	"minic/dos/examples/softfloat_probe.c:minic/dos/tests/softfloat_probe.golden.txt:compact"
	"minic/dos/examples/float_literal_probe.c:minic/dos/tests/float_literal_probe.golden.txt:medium"
	# `double` aliases to single-precision (Ks) on this FPU-less target
	# (sizeof==4, single-precision arithmetic), static float initializers
	# (file-scope global + struct member, incl. negative via the 0-x desugar),
	# and float->long conversion (Ostosi with a Kl result).
	"minic/dos/examples/double_float_probe.c:minic/dos/tests/double_float_probe.golden.txt:medium"
	"minic/dos/examples/double_float_probe.c:minic/dos/tests/double_float_probe.golden.txt:compact"
	# Algebraic soft-float libm (fabs/copysign/floor/ceil/round/nearbyint/fmod
	# + isnan/isinf/signbit) reached via <math.h> macro names.  Prerequisite
	# for MICROPY_FLOAT_IMPL_FLOAT.
	"minic/dos/examples/softlibm_probe.c:minic/dos/tests/softlibm_probe.golden.txt:medium"
	"minic/dos/examples/softlibm_probe.c:minic/dos/tests/softlibm_probe.golden.txt:compact"
	# Transcendental soft-float libm (exp2/log2/exp/log + powf).  powf is the
	# one of these the curated MicroPython core links (objfloat **, parsenum
	# 1eN, round(x,n)); exact integer-exponent fast path + exp2/log2 core.
	"minic/dos/examples/softtrig_probe.c:minic/dos/tests/softtrig_probe.golden.txt:medium"
	"minic/dos/examples/softtrig_probe.c:minic/dos/tests/softtrig_probe.golden.txt:compact"
	# §5b math-module soft-libm: sqrt (correctly rounded, fdlibm bitwise) +
	# sin/cos/tan (4-part 8-bit-chunk pi/4 reduction, exact to y < 2^16) +
	# asin/acos/atan/atan2 + frexp/ldexp/modf/isfinite, AND the bare-symbol
	# fn-POINTER path modmath.c uses (math_generic_1(x, sqrtf)) — which
	# found+fixed the minic fn-ptr float-return DREF/FAR collision: a
	# float-returning fn ptr decoded as int-returning (=w call + swtof).
	# Golden verified line-by-line vs host doubles by build/mathfns-verify.py.
	"minic/dos/examples/mathfns_probe.c:minic/dos/tests/mathfns_probe.golden.txt:medium"
	"minic/dos/examples/mathfns_probe.c:minic/dos/tests/mathfns_probe.golden.txt:compact"
	# Call-argument int<->float conversion (C11 6.5.2.2p7, §4x): an integer
	# argument to a prototyped float param must convert (swtof/sltof), not
	# pass its raw word as a binary32 denormal; float arg to int/long param
	# converts via stosi.  MicroPython surface: parsenum.c mp_decimal_exp's
	# powf(5, -dec_exp) was powf(eps, eps) ~= 1.0 — every float literal
	# mis-parsed (1.5 -> 7.5).
	"minic/dos/examples/float_arg_coerce_probe.c:minic/dos/tests/float_arg_coerce_probe.golden.txt:medium"
	"minic/dos/examples/float_arg_coerce_probe.c:minic/dos/tests/float_arg_coerce_probe.golden.txt:compact"
	# Kw div/rem AX/DX liveness brackets (§4y): the inline idiv/div handlers
	# clobbered AX (dividend staging, quotient) and DX (cwd/xor, remainder)
	# with NO save — a live temp parked in either was destroyed (the §1h
	# found-not-fixed two-div-one-call bug; 21 sites in the MP image via the
	# emit-bracket audit, tools/run-emit-audit.sh).  rega-dependent trigger:
	# green probe is necessary-not-sufficient, the audit is the real guard.
	"minic/dos/examples/div_live_clobber_probe.c:minic/dos/tests/div_live_clobber_probe.golden.txt:medium"
	"minic/dos/examples/div_live_clobber_probe.c:minic/dos/tests/div_live_clobber_probe.golden.txt:compact"
	# A temp live across a void call that rega's backward allocation had to
	# put in a caller-save register (the callee-saves BX/SI/DI already held
	# the later uses): the Ocall case freed AX/CX/DX with no move, so the
	# code after the call read the callee's leftovers (f=5320).  rega.c's
	# evict() now moves it to a preserved register across the call.  Found
	# by rustc_codegen_qbe (GVN shares `add %p, 2` across a call).
	"minic/dos/examples/call_live_clobber_probe.c:minic/dos/tests/call_live_clobber_probe.golden.txt:medium"
	"minic/dos/examples/call_live_clobber_probe.c:minic/dos/tests/call_live_clobber_probe.golden.txt:compact"
	"minic/dos/examples/call_live_clobber_probe.c:minic/dos/tests/call_live_clobber_probe.golden.txt:small"
	# fold.c folded an i8086 `w` op at 32 bits (amd64's word): a constant with
	# bit 15 set stayed positive through extsw, a signed compare or sar
	# (ext 64512, lt 0, sar 16383).  foldw16() folds `w` at 16 bits.  Found by
	# rustc_codegen_qbe (grisu cached_power's folded divisor -63410, not 2126).
	"minic/dos/examples/fold_w16_probe.c:minic/dos/tests/fold_w16_probe.golden.txt:medium"
	"minic/dos/examples/fold_w16_probe.c:minic/dos/tests/fold_w16_probe.golden.txt:compact"
	"minic/dos/examples/fold_w16_probe.c:minic/dos/tests/fold_w16_probe.golden.txt:small"
	# A constant cut to 16 bits kept its high half through a copy: `if ((int)
	# 65536L)` was taken and its extsw was 65536.  minic's own wide int
	# literals (0xCCCD, `float f = 40000`) no longer go through extsw, swtof.
	"minic/dos/examples/wconst_probe.c:minic/dos/tests/wconst_probe.golden.txt:small"
	"minic/dos/examples/wconst_probe.c:minic/dos/tests/wconst_probe.golden.txt:medium"
	"minic/dos/examples/wconst_probe.c:minic/dos/tests/wconst_probe.golden.txt:compact"
	"minic/dos/examples/wconst_probe.c:minic/dos/tests/wconst_probe.golden.txt:large"
	# An integer literal has a type of its own: U was dropped and everything up to
	# 0xFFFF was int, so -1 < 1U was 1, 65535 > -1 was 0 and 40000 + 1 was -25535.
	# Constant expressions follow the same rules, and an unsigned int widens to a
	# long by zero extension (`long l = u` was sign-extended).
	"minic/dos/examples/literal_type_probe.c:minic/dos/tests/literal_type_probe.golden.txt:small"
	"minic/dos/examples/literal_type_probe.c:minic/dos/tests/literal_type_probe.golden.txt:medium"
	"minic/dos/examples/literal_type_probe.c:minic/dos/tests/literal_type_probe.golden.txt:compact"
	"minic/dos/examples/literal_type_probe.c:minic/dos/tests/literal_type_probe.golden.txt:large"
	"minic/dos/examples/literal_type_probe.c:minic/dos/tests/literal_type_probe.golden.txt:huge"
	# _Bool was an unsigned char: `b = 2` was 2 and `b = 256` was 0.
	"minic/dos/examples/bool_probe.c:minic/dos/tests/bool_probe.golden.txt:small"
	"minic/dos/examples/bool_probe.c:minic/dos/tests/bool_probe.golden.txt:medium"
	"minic/dos/examples/bool_probe.c:minic/dos/tests/bool_probe.golden.txt:compact"
	"minic/dos/examples/bool_probe.c:minic/dos/tests/bool_probe.golden.txt:large"
	"minic/dos/examples/bool_probe.c:minic/dos/tests/bool_probe.golden.txt:huge"
	# sizeof is unsigned, a narrow type promotes to int, an unsigned integer
	# converts to and from float by its value, a char result has a clean high
	# byte, and a signed char in far data loads signed.
	"minic/dos/examples/conv_probe.c:minic/dos/tests/conv_probe.golden.txt:small"
	"minic/dos/examples/conv_probe.c:minic/dos/tests/conv_probe.golden.txt:medium"
	"minic/dos/examples/conv_probe.c:minic/dos/tests/conv_probe.golden.txt:compact"
	"minic/dos/examples/conv_probe.c:minic/dos/tests/conv_probe.golden.txt:large"
	"minic/dos/examples/conv_probe.c:minic/dos/tests/conv_probe.golden.txt:huge"
	# uintptr_t is as wide as a data pointer, SIZE_MAX as size_t.
	"minic/dos/examples/ptrint_probe.c:minic/dos/tests/ptrint_probe.golden.txt:small"
	"minic/dos/examples/ptrint_probe.c:minic/dos/tests/ptrint_probe.golden.txt:medium"
	"minic/dos/examples/ptrint_probe.c:minic/dos/tests/ptrint_probe.golden.txt:compact"
	"minic/dos/examples/ptrint_probe.c:minic/dos/tests/ptrint_probe.golden.txt:large"
	"minic/dos/examples/ptrint_probe.c:minic/dos/tests/ptrint_probe.golden.txt:huge"
	"minic/dos/examples/typedepth_probe.c:minic/dos/tests/typedepth_probe.golden.txt:small"
	"minic/dos/examples/typedepth_probe.c:minic/dos/tests/typedepth_probe.golden.txt:medium"
	"minic/dos/examples/typedepth_probe.c:minic/dos/tests/typedepth_probe.golden.txt:compact"
	"minic/dos/examples/typedepth_probe.c:minic/dos/tests/typedepth_probe.golden.txt:large"
	"minic/dos/examples/typedepth_probe.c:minic/dos/tests/typedepth_probe.golden.txt:huge"
	"minic/dos/examples/nearfar_probe.c:minic/dos/tests/nearfar_probe.golden.txt:small"
	"minic/dos/examples/nearfar_probe.c:minic/dos/tests/nearfar_probe.golden.txt:medium"
	"minic/dos/examples/nearfar_probe.c:minic/dos/tests/nearfar_probe.golden.txt:compact"
	"minic/dos/examples/nearfar_probe.c:minic/dos/tests/nearfar_probe.golden.txt:large"
	"minic/dos/examples/nearfar_probe.c:minic/dos/tests/nearfar_probe.golden.txt:huge"
	"minic/dos/examples/localdecl_probe.c:minic/dos/tests/localdecl_probe.golden.txt:small"
	"minic/dos/examples/localdecl_probe.c:minic/dos/tests/localdecl_probe.golden.txt:medium"
	"minic/dos/examples/localdecl_probe.c:minic/dos/tests/localdecl_probe.golden.txt:compact"
	"minic/dos/examples/localdecl_probe.c:minic/dos/tests/localdecl_probe.golden.txt:large"
	"minic/dos/examples/localdecl_probe.c:minic/dos/tests/localdecl_probe.golden.txt:huge"
	# atoi, atol, getenv, signal and raise are real in dos_libc.c.
	"minic/dos/examples/stdlib_probe.c:minic/dos/tests/stdlib_probe.golden.txt:small"
	"minic/dos/examples/stdlib_probe.c:minic/dos/tests/stdlib_probe.golden.txt:medium"
	"minic/dos/examples/stdlib_probe.c:minic/dos/tests/stdlib_probe.golden.txt:compact"
	"minic/dos/examples/stdlib_probe.c:minic/dos/tests/stdlib_probe.golden.txt:large"
	"minic/dos/examples/stdlib_probe.c:minic/dos/tests/stdlib_probe.golden.txt:huge"
	"minic/dos/examples/ck_start_probe.c:minic/dos/tests/ck_start_probe.golden.txt:compact"
	"minic/dos/examples/ck_start_probe.c:minic/dos/tests/ck_start_probe.golden.txt:large"
	"minic/dos/examples/ck_start_probe.c:minic/dos/tests/ck_start_probe.golden.txt:huge"
	"minic/dos/examples/ck_malloc_probe.c:minic/dos/tests/ck_malloc_probe.golden.txt:compact"
	"minic/dos/examples/ck_malloc_probe.c:minic/dos/tests/ck_malloc_probe.golden.txt:large"
	"minic/dos/examples/ck_malloc_probe.c:minic/dos/tests/ck_malloc_probe.golden.txt:huge"
	"minic/dos/examples/ck_libc_probe.c:minic/dos/tests/ck_libc_probe.golden.txt:small"
	"minic/dos/examples/ck_libc_probe.c:minic/dos/tests/ck_libc_probe.golden.txt:medium"
	"minic/dos/examples/ck_libc_probe.c:minic/dos/tests/ck_libc_probe.golden.txt:compact"
	"minic/dos/examples/ck_libc_probe.c:minic/dos/tests/ck_libc_probe.golden.txt:large"
	"minic/dos/examples/ck_libc_probe.c:minic/dos/tests/ck_libc_probe.golden.txt:huge"
	"minic/dos/examples/static_local_init_probe.c:minic/dos/tests/static_local_init_probe.golden.txt:small"
	"minic/dos/examples/static_local_init_probe.c:minic/dos/tests/static_local_init_probe.golden.txt:medium"
	"minic/dos/examples/static_local_init_probe.c:minic/dos/tests/static_local_init_probe.golden.txt:compact"
	"minic/dos/examples/static_local_init_probe.c:minic/dos/tests/static_local_init_probe.golden.txt:large"
	"minic/dos/examples/static_local_init_probe.c:minic/dos/tests/static_local_init_probe.golden.txt:huge"
	"minic/dos/examples/assign_value_probe.c:minic/dos/tests/assign_value_probe.golden.txt:small"
	"minic/dos/examples/assign_value_probe.c:minic/dos/tests/assign_value_probe.golden.txt:medium"
	"minic/dos/examples/assign_value_probe.c:minic/dos/tests/assign_value_probe.golden.txt:compact"
	"minic/dos/examples/assign_value_probe.c:minic/dos/tests/assign_value_probe.golden.txt:large"
	"minic/dos/examples/assign_value_probe.c:minic/dos/tests/assign_value_probe.golden.txt:huge"
	# GVN took a long that is 1 or 0 by a branch for the branch's 16-bit
	# condition (copy.c, phicopyref): its high half was garbage, `return s`
	# included.  Found by rustc_codegen_qbe (f64 as f32, inlined).
	"minic/dos/examples/phi_jnz_class_probe.c:minic/dos/tests/phi_jnz_class_probe.golden.txt:small"
	"minic/dos/examples/phi_jnz_class_probe.c:minic/dos/tests/phi_jnz_class_probe.golden.txt:medium"
	"minic/dos/examples/phi_jnz_class_probe.c:minic/dos/tests/phi_jnz_class_probe.golden.txt:compact"
	"minic/dos/examples/phi_jnz_class_probe.c:minic/dos/tests/phi_jnz_class_probe.golden.txt:large"
	# Extern/multi-decl sized-array declarators (§4z): a BARE-NUM dimension
	# (extern char a[65024];) reduces through ext_decllist as an op-B node
	# the EXTERN walkers treated as a SCALAR — references then LOADED the
	# first byte instead of decaying to the address (MicroPython gc_add got
	# seg 0:0 and zeroed the IVT).  Also pins the file-scope int a, b[10];
	# op-B gap (wrong-size scalar global) and sizeof on sized extern arrays.
	"minic/dos/examples/extern_array_decay_probe.c:minic/dos/tests/extern_array_decay_probe.golden.txt:medium"
	"minic/dos/examples/extern_array_decay_probe.c:minic/dos/tests/extern_array_decay_probe.golden.txt:compact"
	# Multi-declarator initializers (§5a): the stmt-context multi-decl rule
	# (type IDENT, ext_decllist;) emitted each declarator's init via a direct
	# expr() at parse time = function ENTRY, so `T k, nf = 0;` in a loop body
	# initialized once and accumulated across iterations (bit §4z's debug
	# counter), and `int k, *p = &g[i];` read i before its init.  Also pins
	# the previously-missing stmt rule `int a = 1, b = 2;` (was a parse
	# error) and the dcls _full path `int a[5], b = 3;` (init silently
	# DROPPED), plus side-effecting inits in never-taken branches.
	"minic/dos/examples/multi_decl_init_probe.c:minic/dos/tests/multi_decl_init_probe.golden.txt:medium"
	"minic/dos/examples/multi_decl_init_probe.c:minic/dos/tests/multi_decl_init_probe.golden.txt:compact"
	# Soft-float compare/convert result in CX (§4x): the Ocmps/Ostosi emit
	# brackets pushed/popped CX unconditionally, so a result rega placed in
	# CX was popped over with stale garbage (objfloat.c modulo sign-fix fired
	# on 7.5 % 2.0 -> 3.5; bool(0.0) -> True on Victor).  rega-dependent
	# trigger: green probe is necessary-not-sufficient, the real guard is the
	# dst_in_cx skip in i8086/emit.c.  Verified bug-loud vs the unfixed emit.
	"minic/dos/examples/float_cmp_cx_probe.c:minic/dos/tests/float_cmp_cx_probe.golden.txt:medium"
	"minic/dos/examples/float_cmp_cx_probe.c:minic/dos/tests/float_cmp_cx_probe.golden.txt:compact"
	# §5c float**/type-encoding probe: FLOAT two levels deep no longer
	# collides with FAR (24->26 move) + fnproto.rett direct-call decode.
	"minic/dos/examples/float_dblptr_probe.c:minic/dos/tests/float_dblptr_probe.golden.txt:medium"
	"minic/dos/examples/float_dblptr_probe.c:minic/dos/tests/float_dblptr_probe.golden.txt:compact"
	# §6z const/volatile-qualified FLOATING-point file-scope decls: the
	# minic `type` grammar lacked CONST/vol_qual TFLOAT|TDOUBLE productions,
	# so `const float`/`const double`/`volatile float`/`const volatile
	# double` were hard PARSE ERRORS (also blocked MICROPY_PY_MATH_CONSTANTS).
	"minic/dos/examples/const_float_init_probe.c:minic/dos/tests/const_float_init_probe.golden.txt:medium"
	"minic/dos/examples/const_float_init_probe.c:minic/dos/tests/const_float_init_probe.golden.txt:compact"
	# §6a extern pointer-returning ANSI prototype (extern char *f(int);)
	# — newlibc hits it via errno.h extern int *__errno(void).
	"minic/dos/examples/extern_ptrret_probe.c:minic/dos/tests/extern_ptrret_probe.golden.txt:small"
	"minic/dos/examples/extern_ptrret_probe.c:minic/dos/tests/extern_ptrret_probe.golden.txt:medium"
	# §6a file-scope prototype param names leaked into the global symtab
	# (bogus double definition on later reuse with a different type).
	"minic/dos/examples/proto_param_leak_probe.c:minic/dos/tests/proto_param_leak_probe.golden.txt:small"
	"minic/dos/examples/proto_param_leak_probe.c:minic/dos/tests/proto_param_leak_probe.golden.txt:medium"
	# §6a array parameter declarators (T a[], T a[11], char *const argv[])
	# decay to pointers per C; par1 had no bracket forms at all.
	"minic/dos/examples/array_param_probe.c:minic/dos/tests/array_param_probe.golden.txt:small"
	"minic/dos/examples/array_param_probe.c:minic/dos/tests/array_param_probe.golden.txt:medium"
	# §6a `void __far __attribute__((interrupt)) f(void);` PROTOTYPE parse
	# (ia16-gcc far-ISR spelling; definitions stay a designed gap).
	"minic/dos/examples/isr_far_attr_probe.c:minic/dos/tests/isr_far_attr_probe.golden.txt:small"
	"minic/dos/examples/isr_far_attr_probe.c:minic/dos/tests/isr_far_attr_probe.golden.txt:medium"
	# §6a scalar global `T *p = &x;` / `char **e = arr;` symbol-address
	# init (cival_eval path).  §7h CLOSED the §1g far static-DATA-ptr
	# reloc gap: under far-data models a static data pointer is a 4-byte
	# far pointer, but asm_to_omf emitted `dd _sym` (offset-only, segment
	# word 0) unless --far-static-data was set, so the far deref read the
	# wrong segment (this probe under compact printed raw offsets
	# 4194/4192).  Fix split_sym_long now fires for all far-data models →
	# `dw _sym / dw seg _sym`.  Now gated compact+large+huge too (bug-loud:
	# unfixed prints 4194/4192 + an Illegal-byte-sequence %s deref).
	"minic/dos/examples/static_sym_init_probe.c:minic/dos/tests/static_sym_init_probe.golden.txt:small"
	"minic/dos/examples/static_sym_init_probe.c:minic/dos/tests/static_sym_init_probe.golden.txt:medium"
	"minic/dos/examples/static_sym_init_probe.c:minic/dos/tests/static_sym_init_probe.golden.txt:compact"
	"minic/dos/examples/static_sym_init_probe.c:minic/dos/tests/static_sym_init_probe.golden.txt:large"
	"minic/dos/examples/static_sym_init_probe.c:minic/dos/tests/static_sym_init_probe.golden.txt:huge"
	# §6a locals shadow file-scope bindings (global var / function /
	# enum constant) via the extended block_scope_decl alpha-rename.
	"minic/dos/examples/local_shadow_probe.c:minic/dos/tests/local_shadow_probe.golden.txt:small"
	"minic/dos/examples/local_shadow_probe.c:minic/dos/tests/local_shadow_probe.golden.txt:medium"
	# §7b: a MULTI-declarator block-scope local (`T a, b;`, incl. the first
	# item and the `int a=1,b=2;` first-has-init form) shadowing a
	# global/function/enum/different-typed outer local is now alpha-renamed
	# too — the emit_local_multi_decl* helpers bypassed block_scope_decl.
	"minic/dos/examples/multi_decl_shadow_probe.c:minic/dos/tests/multi_decl_shadow_probe.golden.txt:small"
	"minic/dos/examples/multi_decl_shadow_probe.c:minic/dos/tests/multi_decl_shadow_probe.golden.txt:medium"
	# §7c: stmt-context multi-declarator whose FIRST declarator is a sized
	# array (`int arr[3], *p;` MID-BLOCK) — the dcls-context form already
	# parsed, but the stmt-context multi-decl rule only matched a bare
	# leading IDENT, so an array-first decl after a statement was a parse
	# error.  New stmt production mirrors the dcls array-first rule.
	"minic/dos/examples/arrayfirst_multidecl_probe.c:minic/dos/tests/arrayfirst_multidecl_probe.golden.txt:small"
	"minic/dos/examples/arrayfirst_multidecl_probe.c:minic/dos/tests/arrayfirst_multidecl_probe.golden.txt:medium"
	# §7d: function PARAMETERS and STATIC LOCALS shadowing a file-scope
	# binding (global var / function / enum / different-typed) now alpha-
	# rename too — param() and emit_static_local() called varadd directly,
	# bypassing the block_scope_decl rename (died "double definition").
	"minic/dos/examples/param_static_shadow_probe.c:minic/dos/tests/param_static_shadow_probe.golden.txt:small"
	"minic/dos/examples/param_static_shadow_probe.c:minic/dos/tests/param_static_shadow_probe.golden.txt:medium"
	"minic/dos/examples/float_fardata_probe.c:minic/dos/tests/float_fardata_probe.golden.txt:compact"
	"minic/dos/examples/float_fardata_probe.c:minic/dos/tests/float_fardata_probe.golden.txt:large"
	"minic/dos/examples/float_fardata_probe.c:minic/dos/tests/float_fardata_probe.golden.txt:huge"
	# Regression: copy.c must not fold a class-narrowing `=w copy` of an `l`
	# temp on i8086 (T.wordsz==2) — `(int)(a>>31) && ...` would invert the
	# sign decision.  Surfaced by the soft-libm floor/fmod/round helpers.
	"minic/dos/examples/kl_narrow_copy_branch_probe.c:minic/dos/tests/kl_narrow_copy_branch_probe.golden.txt:medium"
	"minic/dos/examples/struct_copy_probe.c:minic/dos/tests/struct_copy_probe.golden.txt:medium"
	"minic/dos/examples/static_lptr_return_probe.c:minic/dos/tests/static_lptr_return_probe.golden.txt:medium"
	"minic/dos/examples/lptr_range_probe.c:minic/dos/tests/lptr_range_probe.golden.txt:medium"
	"minic/dos/examples/operator_pending_probe.c:minic/dos/tests/operator_pending_probe.golden.txt:medium"
	"minic/dos/examples/divreg_probe.c:minic/dos/tests/divreg_probe.golden.txt:medium"
	"minic/dos/examples/shlconst_probe.c:minic/dos/tests/shlconst_probe.golden.txt:medium"
	"minic/dos/examples/shlconst_probe.c:minic/dos/tests/shlconst_probe.golden.txt:compact"
	"minic/dos/examples/sigencode_probe.c:minic/dos/tests/sigencode_probe.golden.txt:medium"
	"minic/dos/examples/sigencode_probe.c:minic/dos/tests/sigencode_probe.golden.txt:compact"
	"minic/dos/examples/uchar_widen_probe.c:minic/dos/tests/uchar_widen_probe.golden.txt:medium"
	"minic/dos/examples/uchar_widen_probe.c:minic/dos/tests/uchar_widen_probe.golden.txt:compact"
	"minic/dos/examples/declgram_probe.c:minic/dos/tests/declgram_probe.golden.txt:medium"
	"minic/dos/examples/ellipsis_probe.c:minic/dos/tests/ellipsis_probe.golden.txt:medium"
	"minic/dos/examples/declgram2_probe.c:minic/dos/tests/declgram2_probe.golden.txt:medium"
	"minic/dos/examples/attrargs_probe.c:minic/dos/tests/attrargs_probe.golden.txt:medium"
	"minic/dos/examples/nested_member_probe.c:minic/dos/tests/nested_member_probe.golden.txt:medium"
	"minic/dos/examples/voidfnptr_probe.c:minic/dos/tests/voidfnptr_probe.golden.txt:medium"
	"minic/dos/examples/arraytypedef_probe.c:minic/dos/tests/arraytypedef_probe.golden.txt:medium"
	"minic/dos/examples/comma_probe.c:minic/dos/tests/comma_probe.golden.txt:medium"
	"minic/dos/examples/stdint_probe.c:minic/dos/tests/stdint_probe.golden.txt:medium"
	"minic/dos/examples/aggregate_init_probe.c:minic/dos/tests/aggregate_init_probe.golden.txt:medium"
	"minic/dos/examples/sret_probe.c:minic/dos/tests/sret_probe.golden.txt:medium"
	"minic/dos/examples/sret_probe.c:minic/dos/tests/sret_probe.golden.txt:large"
	"minic/dos/examples/structarg_probe.c:minic/dos/tests/structarg_probe.golden.txt:compact"
	"minic/dos/examples/structarg_probe.c:minic/dos/tests/structarg_probe.golden.txt:large"
	"minic/dos/examples/bitfield_far_probe.c:minic/dos/tests/bitfield_far_probe.golden.txt:compact"
	"minic/dos/examples/bitfield_far_probe.c:minic/dos/tests/bitfield_far_probe.golden.txt:large"
	"minic/dos/examples/fnptr_klret_probe.c:minic/dos/tests/fnptr_klret_probe.golden.txt:compact"
	"minic/dos/examples/fnptr_klret_probe.c:minic/dos/tests/fnptr_klret_probe.golden.txt:large"
	"minic/dos/examples/argwiden_probe.c:minic/dos/tests/argwiden_probe.golden.txt:medium"
	"minic/dos/examples/argwiden_probe.c:minic/dos/tests/argwiden_probe.golden.txt:compact"
	"minic/dos/examples/argwiden_probe.c:minic/dos/tests/argwiden_probe.golden.txt:large"
	"minic/dos/examples/nullarg_probe.c:minic/dos/tests/nullarg_probe.golden.txt:medium"
	"minic/dos/examples/nullarg_probe.c:minic/dos/tests/nullarg_probe.golden.txt:compact"
	"minic/dos/examples/nullarg_probe.c:minic/dos/tests/nullarg_probe.golden.txt:large"
	"minic/dos/examples/argmix_probe.c:minic/dos/tests/argmix_probe.golden.txt:medium"
	"minic/dos/examples/argmix_probe.c:minic/dos/tests/argmix_probe.golden.txt:compact"
	"minic/dos/examples/argmix_probe.c:minic/dos/tests/argmix_probe.golden.txt:large"
	"minic/dos/examples/typedef_fnptr_probe.c:minic/dos/tests/typedef_fnptr_probe.golden.txt:medium"
	"minic/dos/examples/typedef_fnptr_probe.c:minic/dos/tests/typedef_fnptr_probe.golden.txt:compact"
	"minic/dos/examples/typedef_fnptr_probe.c:minic/dos/tests/typedef_fnptr_probe.golden.txt:large"
	"minic/dos/examples/uwiden_cast_probe.c:minic/dos/tests/uwiden_cast_probe.golden.txt:medium"
	"minic/dos/examples/uwiden_cast_probe.c:minic/dos/tests/uwiden_cast_probe.golden.txt:compact"
	"minic/dos/examples/uwiden_cast_probe.c:minic/dos/tests/uwiden_cast_probe.golden.txt:large"
	"minic/dos/examples/vararg_probe.c:minic/dos/tests/vararg_probe.golden.txt:medium"
	"minic/dos/examples/vararg_probe.c:minic/dos/tests/vararg_probe.golden.txt:compact"
	"minic/dos/examples/vararg_probe.c:minic/dos/tests/vararg_probe.golden.txt:large"
	"minic/dos/examples/local_zeroinit_probe.c:minic/dos/tests/local_zeroinit_probe.golden.txt:medium"
	"minic/dos/examples/local_zeroinit_probe.c:minic/dos/tests/local_zeroinit_probe.golden.txt:compact"
	"minic/dos/examples/local_zeroinit_probe.c:minic/dos/tests/local_zeroinit_probe.golden.txt:large"
	"minic/dos/examples/slotarray_probe.c:minic/dos/tests/slotarray_probe.golden.txt:compact"
	"minic/dos/examples/typedef_shadow_probe.c:minic/dos/tests/typedef_shadow_probe.golden.txt:medium"
	"minic/dos/examples/typedef_shadow_probe.c:minic/dos/tests/typedef_shadow_probe.golden.txt:large"
	"minic/dos/examples/scalar_array_probe.c:minic/dos/tests/scalar_array_probe.golden.txt:medium"
	"minic/dos/examples/scalar_array_probe.c:minic/dos/tests/scalar_array_probe.golden.txt:large"
	"minic/dos/examples/mp_aggregate_probe.c:minic/dos/tests/mp_aggregate_probe.golden.txt:medium"
	"minic/dos/examples/mp_grammar_probe.c:minic/dos/tests/mp_grammar_probe.golden.txt:medium"
	"minic/dos/examples/mp_grammar_probe.c:minic/dos/tests/mp_grammar_probe.golden.txt:large"
	"minic/dos/examples/mp_designated_array_probe.c:minic/dos/tests/mp_designated_array_probe.golden.txt:medium"
	"minic/dos/examples/mp_designated_array_probe.c:minic/dos/tests/mp_designated_array_probe.golden.txt:large"
	"minic/dos/examples/void_ptr_cmp_probe.c:minic/dos/tests/void_ptr_cmp_probe.golden.txt:medium"
	"minic/dos/examples/void_ptr_cmp_probe.c:minic/dos/tests/void_ptr_cmp_probe.golden.txt:large"
	"minic/dos/examples/extern_struct_probe.c:minic/dos/tests/extern_struct_probe.golden.txt:medium"
	"minic/dos/examples/extern_struct_probe.c:minic/dos/tests/extern_struct_probe.golden.txt:large"
	"minic/dos/examples/block_static_probe.c:minic/dos/tests/block_static_probe.golden.txt:medium"
	"minic/dos/examples/for_multidecl_probe.c:minic/dos/tests/for_multidecl_probe.golden.txt:medium"
	"minic/dos/examples/for_multidecl_probe.c:minic/dos/tests/for_multidecl_probe.golden.txt:large"
	"minic/dos/examples/string_array_probe.c:minic/dos/tests/string_array_probe.golden.txt:medium"
	"minic/dos/examples/string_array_probe.c:minic/dos/tests/string_array_probe.golden.txt:large"
	"minic/dos/examples/tentative_def_probe.c:minic/dos/tests/tentative_def_probe.golden.txt:medium"
	"minic/dos/examples/tentative_def_probe.c:minic/dos/tests/tentative_def_probe.golden.txt:large"
	"minic/dos/examples/const_init_probe.c:minic/dos/tests/const_init_probe.golden.txt:medium"
	"minic/dos/examples/const_init_probe.c:minic/dos/tests/const_init_probe.golden.txt:large"
	"minic/dos/examples/for_comma_inc_probe.c:minic/dos/tests/for_comma_inc_probe.golden.txt:medium"
	"minic/dos/examples/for_comma_inc_probe.c:minic/dos/tests/for_comma_inc_probe.golden.txt:large"
	"minic/dos/examples/block_scope_probe.c:minic/dos/tests/block_scope_probe.golden.txt:medium"
	"minic/dos/examples/block_scope_probe.c:minic/dos/tests/block_scope_probe.golden.txt:large"
	"minic/dos/examples/for_multiscalar_probe.c:minic/dos/tests/for_multiscalar_probe.golden.txt:medium"
	"minic/dos/examples/for_multiscalar_probe.c:minic/dos/tests/for_multiscalar_probe.golden.txt:large"
	"minic/dos/examples/for_init_scope_probe.c:minic/dos/tests/for_init_scope_probe.golden.txt:medium"
	"minic/dos/examples/for_init_scope_probe.c:minic/dos/tests/for_init_scope_probe.golden.txt:large"
	"minic/dos/examples/anon_aggr_probe.c:minic/dos/tests/anon_aggr_probe.golden.txt:medium"
	"minic/dos/examples/anon_aggr_probe.c:minic/dos/tests/anon_aggr_probe.golden.txt:large"
	"minic/dos/examples/nested_clit_probe.c:minic/dos/tests/nested_clit_probe.golden.txt:medium"
	"minic/dos/examples/nested_clit_probe.c:minic/dos/tests/nested_clit_probe.golden.txt:large"
	"minic/dos/examples/fnptr_cast_probe.c:minic/dos/tests/fnptr_cast_probe.golden.txt:medium"
	"minic/dos/examples/fnptr_cast_probe.c:minic/dos/tests/fnptr_cast_probe.golden.txt:large"
	"minic/dos/examples/extern_array_expr_probe.c:minic/dos/tests/extern_array_expr_probe.golden.txt:medium"
	"minic/dos/examples/extern_array_expr_probe.c:minic/dos/tests/extern_array_expr_probe.golden.txt:large"
	"minic/dos/examples/codegen_term_probe.c:minic/dos/tests/codegen_term_probe.golden.txt:medium"
	"minic/dos/examples/codegen_term_probe.c:minic/dos/tests/codegen_term_probe.golden.txt:large"
	"minic/dos/examples/dup_label_probe.c:minic/dos/tests/dup_label_probe.golden.txt:medium"
	"minic/dos/examples/dup_label_probe.c:minic/dos/tests/dup_label_probe.golden.txt:large"
	"minic/dos/examples/caddr_slot_probe.c:minic/dos/tests/caddr_slot_probe.golden.txt:medium"
	"minic/dos/examples/uint_widen_cmp_probe.c:minic/dos/tests/uint_widen_cmp_probe.golden.txt:compact"
	"minic/dos/examples/mp_str_int_probe.c:minic/dos/tests/mp_str_int_probe.golden.txt:compact"
	"minic/dos/examples/local_array_memcpy_probe.c:minic/dos/tests/local_array_memcpy_probe.golden.txt:compact"
	"minic/dos/examples/static_linkage_probe.c:minic/dos/tests/static_linkage_probe.golden.txt:medium"
	"minic/dos/examples/static_linkage_probe.c:minic/dos/tests/static_linkage_probe.golden.txt:large"
	"minic/dos/examples/setjmp_probe.c:minic/dos/tests/setjmp_probe.golden.txt:small"
	"minic/dos/examples/setjmp_probe.c:minic/dos/tests/setjmp_probe.golden.txt:medium"
	"minic/dos/examples/setjmp_probe.c:minic/dos/tests/setjmp_probe.golden.txt:compact"
	"minic/dos/examples/setjmp_probe.c:minic/dos/tests/setjmp_probe.golden.txt:large"
	"minic/dos/examples/arr_jmpbuf_probe.c:minic/dos/tests/arr_jmpbuf_probe.golden.txt:medium"
	"minic/dos/examples/arr_jmpbuf_probe.c:minic/dos/tests/arr_jmpbuf_probe.golden.txt:compact"
	"minic/dos/examples/arr_jmpbuf_probe.c:minic/dos/tests/arr_jmpbuf_probe.golden.txt:large"
	"minic/dos/examples/aoa_extended_probe.c:minic/dos/tests/aoa_extended_probe.golden.txt:medium"
	"minic/dos/examples/aoa_extended_probe.c:minic/dos/tests/aoa_extended_probe.golden.txt:compact"
	"minic/dos/examples/aoa_extended_probe.c:minic/dos/tests/aoa_extended_probe.golden.txt:large"
	"minic/dos/examples/aoa_instance_probe.c:minic/dos/tests/aoa_instance_probe.golden.txt:medium"
	"minic/dos/examples/aoa_instance_probe.c:minic/dos/tests/aoa_instance_probe.golden.txt:compact"
	"minic/dos/examples/aoa_instance_probe.c:minic/dos/tests/aoa_instance_probe.golden.txt:large"
	"minic/dos/examples/static_multidecl_probe.c:minic/dos/tests/static_multidecl_probe.golden.txt:medium"
	"minic/dos/examples/static_multidecl_probe.c:minic/dos/tests/static_multidecl_probe.golden.txt:compact"
	"minic/dos/examples/static_multidecl_probe.c:minic/dos/tests/static_multidecl_probe.golden.txt:large"
	"minic/dos/examples/static_multidecl_init_probe.c:minic/dos/tests/static_multidecl_init_probe.golden.txt:medium"
	"minic/dos/examples/static_multidecl_init_probe.c:minic/dos/tests/static_multidecl_init_probe.golden.txt:compact"
	"minic/dos/examples/static_multidecl_init_probe.c:minic/dos/tests/static_multidecl_init_probe.golden.txt:large"
	"minic/dos/examples/asm_clobber_probe.c:minic/dos/tests/asm_clobber_probe.golden.txt:small"
	"minic/dos/examples/asm_clobber_probe.c:minic/dos/tests/asm_clobber_probe.golden.txt:medium"
	"minic/dos/examples/asm_clobber_probe.c:minic/dos/tests/asm_clobber_probe.golden.txt:compact"
	"minic/dos/examples/asm_clobber_probe.c:minic/dos/tests/asm_clobber_probe.golden.txt:large"
	"minic/dos/examples/asm_clobber_probe.c:minic/dos/tests/asm_clobber_probe.golden.txt:huge"
	"minic/dos/examples/isr_fnptr_param_probe.c:minic/dos/tests/isr_fnptr_param_probe.golden.txt:small"
	"minic/dos/examples/isr_fnptr_param_probe.c:minic/dos/tests/isr_fnptr_param_probe.golden.txt:medium"
	"minic/dos/examples/isr_fnptr_param_probe.c:minic/dos/tests/isr_fnptr_param_probe.golden.txt:compact"
	"minic/dos/examples/isr_fnptr_param_probe.c:minic/dos/tests/isr_fnptr_param_probe.golden.txt:large"
	"minic/dos/examples/isr_fnptr_param_probe.c:minic/dos/tests/isr_fnptr_param_probe.golden.txt:huge"
	"minic/dos/examples/subword_bitfield_probe.c:minic/dos/tests/subword_bitfield_probe.golden.txt:small"
	"minic/dos/examples/subword_bitfield_probe.c:minic/dos/tests/subword_bitfield_probe.golden.txt:medium"
	"minic/dos/examples/subword_bitfield_probe.c:minic/dos/tests/subword_bitfield_probe.golden.txt:compact"
	"minic/dos/examples/subword_bitfield_probe.c:minic/dos/tests/subword_bitfield_probe.golden.txt:large"
	"minic/dos/examples/subword_bitfield_probe.c:minic/dos/tests/subword_bitfield_probe.golden.txt:huge"
	"minic/dos/examples/struct_array_init_probe.c:minic/dos/tests/struct_array_init_probe.golden.txt:small"
	"minic/dos/examples/struct_array_init_probe.c:minic/dos/tests/struct_array_init_probe.golden.txt:medium"
	"minic/dos/examples/struct_array_init_probe.c:minic/dos/tests/struct_array_init_probe.golden.txt:compact"
	"minic/dos/examples/struct_array_init_probe.c:minic/dos/tests/struct_array_init_probe.golden.txt:large"
	"minic/dos/examples/struct_array_init_probe.c:minic/dos/tests/struct_array_init_probe.golden.txt:huge"
	"minic/dos/examples/char_promote_probe.c:minic/dos/tests/char_promote_probe.golden.txt:small"
	"minic/dos/examples/char_promote_probe.c:minic/dos/tests/char_promote_probe.golden.txt:medium"
	"minic/dos/examples/char_promote_probe.c:minic/dos/tests/char_promote_probe.golden.txt:compact"
	"minic/dos/examples/char_promote_probe.c:minic/dos/tests/char_promote_probe.golden.txt:large"
	"minic/dos/examples/char_promote_probe.c:minic/dos/tests/char_promote_probe.golden.txt:huge"
	"minic/dos/examples/float_narrow_probe.c:minic/dos/tests/float_narrow_probe.golden.txt:small"
	"minic/dos/examples/float_narrow_probe.c:minic/dos/tests/float_narrow_probe.golden.txt:medium"
	"minic/dos/examples/float_narrow_probe.c:minic/dos/tests/float_narrow_probe.golden.txt:compact"
	"minic/dos/examples/float_narrow_probe.c:minic/dos/tests/float_narrow_probe.golden.txt:large"
	"minic/dos/examples/float_narrow_probe.c:minic/dos/tests/float_narrow_probe.golden.txt:huge"
	"minic/dos/examples/const_addr_probe.c:minic/dos/tests/const_addr_probe.golden.txt:small"
	"minic/dos/examples/const_addr_probe.c:minic/dos/tests/const_addr_probe.golden.txt:medium"
	"minic/dos/examples/const_addr_far_probe.c:minic/dos/tests/const_addr_far_probe.golden.txt:small"
	"minic/dos/examples/const_addr_far_probe.c:minic/dos/tests/const_addr_far_probe.golden.txt:medium"
	"minic/dos/examples/const_addr_far_probe.c:minic/dos/tests/const_addr_far_probe.golden.txt:compact"
	"minic/dos/examples/const_addr_far_probe.c:minic/dos/tests/const_addr_far_probe.golden.txt:large"
	"minic/dos/examples/const_addr_far_probe.c:minic/dos/tests/const_addr_far_probe.golden.txt:huge"
	"minic/dos/examples/sized_str_array_probe.c:minic/dos/tests/sized_str_array_probe.golden.txt:small"
	"minic/dos/examples/sized_str_array_probe.c:minic/dos/tests/sized_str_array_probe.golden.txt:medium"
	"minic/dos/examples/sized_str_array_probe.c:minic/dos/tests/sized_str_array_probe.golden.txt:compact"
	"minic/dos/examples/sized_str_array_probe.c:minic/dos/tests/sized_str_array_probe.golden.txt:large"
	"minic/dos/examples/sized_str_array_probe.c:minic/dos/tests/sized_str_array_probe.golden.txt:huge"
	"minic/dos/examples/blockscope_str_array_probe.c:minic/dos/tests/blockscope_str_array_probe.golden.txt:small"
	"minic/dos/examples/blockscope_str_array_probe.c:minic/dos/tests/blockscope_str_array_probe.golden.txt:medium"
	"minic/dos/examples/blockscope_str_array_probe.c:minic/dos/tests/blockscope_str_array_probe.golden.txt:compact"
	"minic/dos/examples/blockscope_str_array_probe.c:minic/dos/tests/blockscope_str_array_probe.golden.txt:large"
	"minic/dos/examples/blockscope_str_array_probe.c:minic/dos/tests/blockscope_str_array_probe.golden.txt:huge"
	"minic/dos/examples/ckermit_decl_probe.c:minic/dos/tests/ckermit_decl_probe.golden.txt:small"
	"minic/dos/examples/ckermit_decl_probe.c:minic/dos/tests/ckermit_decl_probe.golden.txt:medium"
	"minic/dos/examples/ckermit_decl_probe.c:minic/dos/tests/ckermit_decl_probe.golden.txt:compact"
	"minic/dos/examples/ckermit_decl_probe.c:minic/dos/tests/ckermit_decl_probe.golden.txt:large"
	"minic/dos/examples/ckermit_decl_probe.c:minic/dos/tests/ckermit_decl_probe.golden.txt:huge"
	"minic/dos/examples/near_globals_probe.c:minic/dos/tests/near_globals_probe.golden.txt:small"
	"minic/dos/examples/near_globals_probe.c:minic/dos/tests/near_globals_probe.golden.txt:medium"
	"minic/dos/examples/near_globals_probe.c:minic/dos/tests/near_globals_probe.golden.txt:compact"
	"minic/dos/examples/near_globals_probe.c:minic/dos/tests/near_globals_probe.golden.txt:large"
	"minic/dos/examples/near_globals_probe.c:minic/dos/tests/near_globals_probe.golden.txt:huge"
	"minic/dos/examples/scope_probe.c:minic/dos/tests/scope_probe.golden.txt:small"
	"minic/dos/examples/scope_probe.c:minic/dos/tests/scope_probe.golden.txt:medium"
	"minic/dos/examples/scope_probe.c:minic/dos/tests/scope_probe.golden.txt:compact"
	"minic/dos/examples/scope_probe.c:minic/dos/tests/scope_probe.golden.txt:large"
	"minic/dos/examples/scope_probe.c:minic/dos/tests/scope_probe.golden.txt:huge"
	"minic/dos/examples/tmpname_probe.c:minic/dos/tests/tmpname_probe.golden.txt:small"
	"minic/dos/examples/tmpname_probe.c:minic/dos/tests/tmpname_probe.golden.txt:medium"
	"minic/dos/examples/tmpname_probe.c:minic/dos/tests/tmpname_probe.golden.txt:compact"
	"minic/dos/examples/tmpname_probe.c:minic/dos/tests/tmpname_probe.golden.txt:large"
	"minic/dos/examples/tmpname_probe.c:minic/dos/tests/tmpname_probe.golden.txt:huge"
	"minic/dos/examples/near_object_probe.c:minic/dos/tests/near_object_probe.golden.txt:small"
	"minic/dos/examples/near_object_probe.c:minic/dos/tests/near_object_probe.golden.txt:medium"
	"minic/dos/examples/near_object_probe.c:minic/dos/tests/near_object_probe.golden.txt:compact"
	"minic/dos/examples/near_object_probe.c:minic/dos/tests/near_object_probe.golden.txt:large"
	"minic/dos/examples/near_object_probe.c:minic/dos/tests/near_object_probe.golden.txt:huge"
	"minic/dos/examples/file_fnptr_probe.c:minic/dos/tests/file_fnptr_probe.golden.txt:small"
	"minic/dos/examples/file_fnptr_probe.c:minic/dos/tests/file_fnptr_probe.golden.txt:medium"
	"minic/dos/examples/file_fnptr_probe.c:minic/dos/tests/file_fnptr_probe.golden.txt:compact"
	"minic/dos/examples/file_fnptr_probe.c:minic/dos/tests/file_fnptr_probe.golden.txt:large"
	"minic/dos/examples/file_fnptr_probe.c:minic/dos/tests/file_fnptr_probe.golden.txt:huge"
	"minic/dos/examples/fnptr_multi_probe.c:minic/dos/tests/fnptr_multi_probe.golden.txt:small"
	"minic/dos/examples/fnptr_multi_probe.c:minic/dos/tests/fnptr_multi_probe.golden.txt:medium"
	"minic/dos/examples/fnptr_multi_probe.c:minic/dos/tests/fnptr_multi_probe.golden.txt:compact"
	"minic/dos/examples/fnptr_multi_probe.c:minic/dos/tests/fnptr_multi_probe.golden.txt:large"
	"minic/dos/examples/fnptr_multi_probe.c:minic/dos/tests/fnptr_multi_probe.golden.txt:huge"
	"minic/dos/examples/fnptr_attr_probe.c:minic/dos/tests/fnptr_attr_probe.golden.txt:small"
	"minic/dos/examples/fnptr_attr_probe.c:minic/dos/tests/fnptr_attr_probe.golden.txt:medium"
	"minic/dos/examples/fnptr_attr_probe.c:minic/dos/tests/fnptr_attr_probe.golden.txt:compact"
	"minic/dos/examples/fnptr_attr_probe.c:minic/dos/tests/fnptr_attr_probe.golden.txt:large"
	"minic/dos/examples/fnptr_attr_probe.c:minic/dos/tests/fnptr_attr_probe.golden.txt:huge"
	"minic/dos/examples/bitfield_multidecl_probe.c:minic/dos/tests/bitfield_multidecl_probe.golden.txt:small"
	"minic/dos/examples/bitfield_multidecl_probe.c:minic/dos/tests/bitfield_multidecl_probe.golden.txt:medium"
	"minic/dos/examples/bitfield_multidecl_probe.c:minic/dos/tests/bitfield_multidecl_probe.golden.txt:compact"
	"minic/dos/examples/bitfield_multidecl_probe.c:minic/dos/tests/bitfield_multidecl_probe.golden.txt:large"
	"minic/dos/examples/bitfield_multidecl_probe.c:minic/dos/tests/bitfield_multidecl_probe.golden.txt:huge"
	"minic/dos/examples/ptrdecl_probe.c:minic/dos/tests/ptrdecl_probe.golden.txt:small"
	"minic/dos/examples/ptrdecl_probe.c:minic/dos/tests/ptrdecl_probe.golden.txt:medium"
	"minic/dos/examples/ptrdecl_probe.c:minic/dos/tests/ptrdecl_probe.golden.txt:compact"
	"minic/dos/examples/ptrdecl_probe.c:minic/dos/tests/ptrdecl_probe.golden.txt:large"
	"minic/dos/examples/ptrdecl_probe.c:minic/dos/tests/ptrdecl_probe.golden.txt:huge"
	"minic/dos/examples/stmtdecl_probe.c:minic/dos/tests/stmtdecl_probe.golden.txt:small"
	"minic/dos/examples/stmtdecl_probe.c:minic/dos/tests/stmtdecl_probe.golden.txt:medium"
	"minic/dos/examples/stmtdecl_probe.c:minic/dos/tests/stmtdecl_probe.golden.txt:compact"
	"minic/dos/examples/stmtdecl_probe.c:minic/dos/tests/stmtdecl_probe.golden.txt:large"
	"minic/dos/examples/stmtdecl_probe.c:minic/dos/tests/stmtdecl_probe.golden.txt:huge"
	"minic/dos/examples/initdecl_probe.c:minic/dos/tests/initdecl_probe.golden.txt:small"
	"minic/dos/examples/initdecl_probe.c:minic/dos/tests/initdecl_probe.golden.txt:medium"
	"minic/dos/examples/initdecl_probe.c:minic/dos/tests/initdecl_probe.golden.txt:compact"
	"minic/dos/examples/initdecl_probe.c:minic/dos/tests/initdecl_probe.golden.txt:large"
	"minic/dos/examples/initdecl_probe.c:minic/dos/tests/initdecl_probe.golden.txt:huge"
	"minic/dos/examples/structdecl_probe.c:minic/dos/tests/structdecl_probe.golden.txt:small"
	"minic/dos/examples/structdecl_probe.c:minic/dos/tests/structdecl_probe.golden.txt:medium"
	"minic/dos/examples/structdecl_probe.c:minic/dos/tests/structdecl_probe.golden.txt:compact"
	"minic/dos/examples/structdecl_probe.c:minic/dos/tests/structdecl_probe.golden.txt:large"
	"minic/dos/examples/structdecl_probe.c:minic/dos/tests/structdecl_probe.golden.txt:huge"
	"minic/dos/examples/paramdecl_probe.c:minic/dos/tests/paramdecl_probe.golden.txt:small"
	"minic/dos/examples/paramdecl_probe.c:minic/dos/tests/paramdecl_probe.golden.txt:medium"
	"minic/dos/examples/paramdecl_probe.c:minic/dos/tests/paramdecl_probe.golden.txt:compact"
	"minic/dos/examples/paramdecl_probe.c:minic/dos/tests/paramdecl_probe.golden.txt:large"
	"minic/dos/examples/paramdecl_probe.c:minic/dos/tests/paramdecl_probe.golden.txt:huge"
	"minic/dos/examples/twod_probe.c:minic/dos/tests/twod_probe.golden.txt:small"
	"minic/dos/examples/twod_probe.c:minic/dos/tests/twod_probe.golden.txt:medium"
	"minic/dos/examples/twod_probe.c:minic/dos/tests/twod_probe.golden.txt:compact"
	"minic/dos/examples/twod_probe.c:minic/dos/tests/twod_probe.golden.txt:large"
	"minic/dos/examples/twod_probe.c:minic/dos/tests/twod_probe.golden.txt:huge"
	"minic/dos/examples/ptrdiff_probe.c:minic/dos/tests/ptrdiff_probe.golden.txt:small"
	"minic/dos/examples/ptrdiff_probe.c:minic/dos/tests/ptrdiff_probe.golden.txt:medium"
	"minic/dos/examples/ptrdiff_probe.c:minic/dos/tests/ptrdiff_probe.golden.txt:compact"
	"minic/dos/examples/ptrdiff_probe.c:minic/dos/tests/ptrdiff_probe.golden.txt:large"
	"minic/dos/examples/fardata_probe.c:minic/dos/tests/fardata_probe.golden.txt:compact"
	"minic/dos/examples/fardata_probe.c:minic/dos/tests/fardata_probe.golden.txt:large"
	"minic/dos/examples/fardata_probe.c:minic/dos/tests/fardata_probe.golden.txt:huge"
	"minic/dos/examples/farglobal_probe.c:minic/dos/tests/farglobal_probe.golden.txt:compact"
	"minic/dos/examples/farglobal_probe.c:minic/dos/tests/farglobal_probe.golden.txt:large"
	"minic/dos/examples/farglobal_probe.c:minic/dos/tests/farglobal_probe.golden.txt:huge"
	"minic/dos/examples/farlocal_probe.c:minic/dos/tests/farlocal_probe.golden.txt:compact"
	"minic/dos/examples/farlocal_probe.c:minic/dos/tests/farlocal_probe.golden.txt:large"
	"minic/dos/examples/farlocal_probe.c:minic/dos/tests/farlocal_probe.golden.txt:huge"
	"minic/dos/examples/farstruct_ptr_probe.c:minic/dos/tests/farstruct_ptr_probe.golden.txt:compact"
	"minic/dos/examples/farstruct_ptr_probe.c:minic/dos/tests/farstruct_ptr_probe.golden.txt:large"
	"minic/dos/examples/longconst_probe.c:minic/dos/tests/longconst_probe.golden.txt:medium"
	"minic/dos/examples/longconst_probe.c:minic/dos/tests/longconst_probe.golden.txt:large"
	"minic/dos/examples/shift_fold_probe.c:minic/dos/tests/shift_fold_probe.golden.txt:medium"
	"minic/dos/examples/shift_fold_probe.c:minic/dos/tests/shift_fold_probe.golden.txt:compact"
	"minic/dos/examples/setjmp_clobber_probe.c:minic/dos/tests/setjmp_clobber_probe.golden.txt:small"
	"minic/dos/examples/setjmp_clobber_probe.c:minic/dos/tests/setjmp_clobber_probe.golden.txt:medium"
	"minic/dos/examples/setjmp_clobber_probe.c:minic/dos/tests/setjmp_clobber_probe.golden.txt:compact"
	"minic/dos/examples/local_typedef_probe.c:minic/dos/tests/local_typedef_probe.golden.txt:medium"
	"minic/dos/examples/local_typedef_probe.c:minic/dos/tests/local_typedef_probe.golden.txt:large"
	"minic/dos/examples/array_designate_probe.c:minic/dos/tests/array_designate_probe.golden.txt:medium"
	"minic/dos/examples/mathprobe.c:minic/dos/tests/mathprobe.golden.txt:medium"
	"minic/dos/examples/mathprobe.c:minic/dos/tests/mathprobe.golden.txt:large"
	"minic/dos/examples/mathprobe.c:minic/dos/tests/mathprobe.golden.txt:huge"
	"minic/dos/examples/dosapi_probe.c:minic/dos/tests/dosapi_probe.golden.txt:medium"
	"minic/dos/examples/dosapi_probe.c:minic/dos/tests/dosapi_probe.golden.txt:large"
	"minic/dos/examples/dosapi_probe.c:minic/dos/tests/dosapi_probe.golden.txt:huge"
	"minic/dos/examples/dos_far_probe.c:minic/dos/tests/dos_far_probe.golden.txt:large"
	"minic/dos/examples/dos_far_probe.c:minic/dos/tests/dos_far_probe.golden.txt:huge"
	"minic/dos/examples/stdio_far_probe.c:minic/dos/tests/stdio_far_probe.golden.txt:compact"
	"minic/dos/examples/stdio_far_probe.c:minic/dos/tests/stdio_far_probe.golden.txt:large"
	"minic/dos/examples/stdio_far_probe.c:minic/dos/tests/stdio_far_probe.golden.txt:huge"
	"minic/dos/examples/caddr_arith_probe.c:minic/dos/tests/caddr_arith_probe.golden.txt:compact"
	"minic/dos/examples/caddr_arith_probe.c:minic/dos/tests/caddr_arith_probe.golden.txt:large"
	"minic/dos/examples/caddr_arith_probe.c:minic/dos/tests/caddr_arith_probe.golden.txt:huge"
	"minic/dos/examples/caddr_logop_probe.c:minic/dos/tests/caddr_logop_probe.golden.txt:compact"
	"minic/dos/examples/caddr_logop_probe.c:minic/dos/tests/caddr_logop_probe.golden.txt:large"
	"minic/dos/examples/caddr_logop_probe.c:minic/dos/tests/caddr_logop_probe.golden.txt:huge"
	"minic/dos/examples/caddr_cmp_probe.c:minic/dos/tests/caddr_cmp_probe.golden.txt:compact"
	"minic/dos/examples/caddr_cmp_probe.c:minic/dos/tests/caddr_cmp_probe.golden.txt:large"
	"minic/dos/examples/caddr_cmp_probe.c:minic/dos/tests/caddr_cmp_probe.golden.txt:huge"
	"minic/dos/examples/caddr_store_probe.c:minic/dos/tests/caddr_store_probe.golden.txt:compact"
	"minic/dos/examples/caddr_store_probe.c:minic/dos/tests/caddr_store_probe.golden.txt:large"
	"minic/dos/examples/caddr_store_probe.c:minic/dos/tests/caddr_store_probe.golden.txt:huge"
	"minic/dos/examples/caddr_div_probe.c:minic/dos/tests/caddr_div_probe.golden.txt:compact"
	"minic/dos/examples/caddr_div_probe.c:minic/dos/tests/caddr_div_probe.golden.txt:large"
	"minic/dos/examples/caddr_div_probe.c:minic/dos/tests/caddr_div_probe.golden.txt:huge"
	"minic/dos/examples/kl_shift_probe.c:minic/dos/tests/kl_shift_probe.golden.txt:compact"
	"minic/dos/examples/phase_bprime_probe.c:minic/dos/tests/phase_bprime_probe.golden.txt:compact"
	"minic/dos/examples/phase_bprime_probe.c:minic/dos/tests/phase_bprime_probe.golden.txt:large"
	"minic/dos/examples/phase_bprime_probe.c:minic/dos/tests/phase_bprime_probe.golden.txt:huge"
	"minic/dos/examples/huge_stack_arith_probe.c:minic/dos/tests/huge_stack_arith_probe.golden.txt:compact"
	"minic/dos/examples/huge_stack_arith_probe.c:minic/dos/tests/huge_stack_arith_probe.golden.txt:large"
	"minic/dos/examples/huge_stack_arith_probe.c:minic/dos/tests/huge_stack_arith_probe.golden.txt:huge"
	"minic/dos/examples/storefl_probe.c:minic/dos/tests/storefl_probe.golden.txt:compact"
	"minic/dos/examples/storefl_probe.c:minic/dos/tests/storefl_probe.golden.txt:large"
	"minic/dos/examples/storefl_probe.c:minic/dos/tests/storefl_probe.golden.txt:huge"
	"minic/dos/examples/loadfb_alias_probe.c:minic/dos/tests/loadfb_alias_probe.golden.txt:compact"
	"minic/dos/examples/loadfb_alias_probe.c:minic/dos/tests/loadfb_alias_probe.golden.txt:large"
	"minic/dos/examples/loadfb_alias_probe.c:minic/dos/tests/loadfb_alias_probe.golden.txt:huge"
	"minic/dos/examples/storefb_cx_probe.c:minic/dos/tests/storefb_cx_probe.golden.txt:compact"
	"minic/dos/examples/storefb_cx_probe.c:minic/dos/tests/storefb_cx_probe.golden.txt:large"
	"minic/dos/examples/storefb_cx_probe.c:minic/dos/tests/storefb_cx_probe.golden.txt:huge"
	# A far access takes a free one of BX, SI, DI as its base and leaves ES
	# changed (emit.c, far_open); the second is built with --libstub, whose
	# string routines must set ES themselves.
	"minic/dos/examples/far_base_probe.c:minic/dos/tests/far_base_probe.golden.txt:compact"
	"minic/dos/examples/far_base_probe.c:minic/dos/tests/far_base_probe.golden.txt:large"
	"minic/dos/examples/far_base_probe.c:minic/dos/tests/far_base_probe.golden.txt:huge"
	# p + n goes into the access where the add cannot carry (isel.c, foldfar);
	# the probe walks a 65,536-byte block back from its end.  Not huge: its
	# pointers are normalized, and seg+1:0 is no block's end there.
	"minic/dos/examples/far_offset_probe.c:minic/dos/tests/far_offset_probe.golden.txt:compact"
	"minic/dos/examples/far_offset_probe.c:minic/dos/tests/far_offset_probe.golden.txt:large"
	# comparisons whose jump reads their flags (isel.c, seljmp; emit.c, emitcmp)
	"minic/dos/examples/cmp_flags_probe.c:minic/dos/tests/cmp_flags_probe.golden.txt:small"
	"minic/dos/examples/cmp_flags_probe.c:minic/dos/tests/cmp_flags_probe.golden.txt:medium"
	"minic/dos/examples/cmp_flags_probe.c:minic/dos/tests/cmp_flags_probe.golden.txt:compact"
	"minic/dos/examples/cmp_flags_probe.c:minic/dos/tests/cmp_flags_probe.golden.txt:large"
	"minic/dos/examples/cmp_flags_probe.c:minic/dos/tests/cmp_flags_probe.golden.txt:huge"
	# a loop that swaps variables in stack slots (emit.c, emitswap)
	"minic/dos/examples/slot_swap_probe.c:minic/dos/tests/slot_swap_probe.golden.txt:small"
	"minic/dos/examples/slot_swap_probe.c:minic/dos/tests/slot_swap_probe.golden.txt:medium"
	"minic/dos/examples/slot_swap_probe.c:minic/dos/tests/slot_swap_probe.golden.txt:compact"
	"minic/dos/examples/slot_swap_probe.c:minic/dos/tests/slot_swap_probe.golden.txt:large"
	"minic/dos/examples/slot_swap_probe.c:minic/dos/tests/slot_swap_probe.golden.txt:huge"
	# 32-bit loop variables in the slot of their next value (spill.c, mergephis)
	"minic/dos/examples/phi_slot_probe.c:minic/dos/tests/phi_slot_probe.golden.txt:small"
	"minic/dos/examples/phi_slot_probe.c:minic/dos/tests/phi_slot_probe.golden.txt:medium"
	"minic/dos/examples/phi_slot_probe.c:minic/dos/tests/phi_slot_probe.golden.txt:compact"
	"minic/dos/examples/phi_slot_probe.c:minic/dos/tests/phi_slot_probe.golden.txt:large"
	"minic/dos/examples/phi_slot_probe.c:minic/dos/tests/phi_slot_probe.golden.txt:huge"
	# 32-bit adds and subs in their operand's slot (i8086/emit.c, emitinplace)
	"minic/dos/examples/add_inplace_probe.c:minic/dos/tests/add_inplace_probe.golden.txt:small"
	"minic/dos/examples/add_inplace_probe.c:minic/dos/tests/add_inplace_probe.golden.txt:medium"
	"minic/dos/examples/add_inplace_probe.c:minic/dos/tests/add_inplace_probe.golden.txt:compact"
	"minic/dos/examples/add_inplace_probe.c:minic/dos/tests/add_inplace_probe.golden.txt:large"
	"minic/dos/examples/add_inplace_probe.c:minic/dos/tests/add_inplace_probe.golden.txt:huge"
	# 32-bit multiplies by constants, with and without a high word
	"minic/dos/examples/mul_const_probe.c:minic/dos/tests/mul_const_probe.golden.txt:small"
	"minic/dos/examples/mul_const_probe.c:minic/dos/tests/mul_const_probe.golden.txt:medium"
	"minic/dos/examples/mul_const_probe.c:minic/dos/tests/mul_const_probe.golden.txt:compact"
	"minic/dos/examples/mul_const_probe.c:minic/dos/tests/mul_const_probe.golden.txt:large"
	"minic/dos/examples/mul_const_probe.c:minic/dos/tests/mul_const_probe.golden.txt:huge"
	# 32-bit values in register pairs (i8086/pair.c)
	"minic/dos/examples/pair_probe.c:minic/dos/tests/pair_probe.golden.txt:small"
	"minic/dos/examples/pair_probe.c:minic/dos/tests/pair_probe.golden.txt:medium"
	"minic/dos/examples/pair_probe.c:minic/dos/tests/pair_probe.golden.txt:compact"
	"minic/dos/examples/pair_probe.c:minic/dos/tests/pair_probe.golden.txt:large"
	"minic/dos/examples/pair_probe.c:minic/dos/tests/pair_probe.golden.txt:huge"
	"minic/dos/examples/es_libstub_probe.c:minic/dos/tests/es_libstub_probe.golden.txt:compact"
	"minic/dos/examples/es_libstub_probe.c:minic/dos/tests/es_libstub_probe.golden.txt:large"
	"minic/dos/examples/es_libstub_probe.c:minic/dos/tests/es_libstub_probe.golden.txt:huge"
	"minic/dos/examples/far_memmove_probe.c:minic/dos/tests/far_memmove_probe.golden.txt:compact"
	"minic/dos/examples/far_memmove_probe.c:minic/dos/tests/far_memmove_probe.golden.txt:large"
	"minic/dos/examples/far_memmove_probe.c:minic/dos/tests/far_memmove_probe.golden.txt:huge"
	"minic/dos/examples/fprintf_far_probe.c:minic/dos/tests/fprintf_far_probe.golden.txt:compact"
	"minic/dos/examples/fprintf_far_probe.c:minic/dos/tests/fprintf_far_probe.golden.txt:large"
	"minic/dos/examples/fprintf_far_probe.c:minic/dos/tests/fprintf_far_probe.golden.txt:huge"
	"minic/dos/examples/getenv_null_probe.c:minic/dos/tests/getenv_null_probe.golden.txt:compact"
	"minic/dos/examples/getenv_null_probe.c:minic/dos/tests/getenv_null_probe.golden.txt:large"
	"minic/dos/examples/getenv_null_probe.c:minic/dos/tests/getenv_null_probe.golden.txt:huge"
	"minic/dos/examples/ftell_null_probe.c:minic/dos/tests/ftell_null_probe.golden.txt:compact"
	"minic/dos/examples/ftell_null_probe.c:minic/dos/tests/ftell_null_probe.golden.txt:large"
	"minic/dos/examples/ftell_null_probe.c:minic/dos/tests/ftell_null_probe.golden.txt:huge"
	"minic/dos/examples/oo_designate_probe.c:minic/dos/tests/oo_designate_probe.golden.txt:compact"
	"minic/dos/examples/oo_designate_probe.c:minic/dos/tests/oo_designate_probe.golden.txt:large"
	"minic/dos/examples/objalign_probe.c:minic/dos/tests/objalign_probe.golden.txt:medium"
	"minic/dos/examples/objalign_probe.c:minic/dos/tests/objalign_probe.golden.txt:compact"
	"minic/dos/examples/objalign_probe.c:minic/dos/tests/objalign_probe.golden.txt:large"
	"minic/dos/examples/struct_align_probe.c:minic/dos/tests/struct_align_probe.golden.txt:compact"
	"minic/dos/examples/struct_align_probe.c:minic/dos/tests/struct_align_probe.golden.txt:large"
	"minic/dos/examples/struct_align_probe.c:minic/dos/tests/struct_align_probe.golden.txt:huge"
	# §4i far-pointer offset arithmetic: `far_ptr + idx` for an in-segment
	# offset >= 0x8000 (addfo/subfo, segment-preserving 16-bit wraparound).
	# compact/large use the addfo/subfo path; huge routes the SAME indexing
	# through huge_ptr_binop/_qbe_huge_add (segment-normalising).  §7g closed
	# the huge >=0x8000 gap: the Scale path sign-extended an UNSIGNED index, so
	# a size_t byte offset >= 0x8000 reached _qbe_huge_add negative and
	# mis-addressed below the object — fixed by zero-extending unsigned indices
	# under huge (widen_int_to_long).  Bug-loud: pre-fix huge prints
	# `direct=0` for b>=2048 + FAIL.  See [[project-far-ptr-unsigned-index-bug]].
	"minic/dos/examples/gc_bigheap_probe.c:minic/dos/tests/gc_bigheap_probe.golden.txt:compact"
	"minic/dos/examples/gc_bigheap_probe.c:minic/dos/tests/gc_bigheap_probe.golden.txt:large"
	"minic/dos/examples/gc_bigheap_probe.c:minic/dos/tests/gc_bigheap_probe.golden.txt:huge"
	# §4l self-contained faithful repro of MicroPython's conservative mark/sweep
	# GC on a 49 KB far-data heap (forces ~18 collections under churn).  Guards the
	# §4i far-ptr fix + GC-core far-data correctness (multi-level marking, far-array
	# indexing, conservative dual-aligned scan).  PASSES — it proved the GC core is
	# NOT the source of the MicroPython churn(120) corruption (that's in the
	# MicroPython object/mp_state layer; see NEXT_SESSION §4l/§4m).  Layout-independent
	# output (counts derive from HEAP_BYTES), identical compact/large.
	"minic/dos/examples/gc_churn_probe.c:minic/dos/tests/gc_churn_probe.golden.txt:compact"
	"minic/dos/examples/gc_churn_probe.c:minic/dos/tests/gc_churn_probe.golden.txt:large"
	# §4m STATIC layout audit: every far-POINTER field in MicroPython's live heap
	# object types (qstr_pool/map/dict/list/code_state) must sit at a 4-mod-0
	# (sizeof(void*)) offset so the conservative GC's 4-stride scan finds it.
	# Guards §4g's far-data struct-member alignment — a regression here would
	# silently re-introduce the §4f "freed-while-live" GC bug class.  No GC at
	# runtime (just offsetof prints); layout-independent, identical compact/large.
	"minic/dos/examples/gc_offset_probe.c:minic/dos/tests/gc_offset_probe.golden.txt:compact"
	"minic/dos/examples/gc_offset_probe.c:minic/dos/tests/gc_offset_probe.golden.txt:large"
	# §4r variable-shift count pin (selshift CX pin, mirroring amd64).  The §4q
	# root cause of the churn(120) saga: emit.c read a variable shift count from
	# a register rega had spilled-and-reused (gc_mark_subtree's ATB_GET_KIND
	# computed `atb >> atb`), so a live HEAD block was never marked and the
	# "churn" qstr was freed-while-live.  Recreates the gc_mark_subtree shape
	# (packed 2-bit table, imul count, extub value, register pressure) + Kw/Kl
	# variable-shift edge cases with shift-free expectations.  NOTE: the original
	# miscompile was layout-sensitive — a green probe alone is necessary, not
	# sufficient (the real guard is the isel pin itself + the Victor scale2 run).
	"minic/dos/examples/shift_count_spill_probe.c:minic/dos/tests/shift_count_spill_probe.golden.txt:medium"
	"minic/dos/examples/shift_count_spill_probe.c:minic/dos/tests/shift_count_spill_probe.golden.txt:compact"
	# §4w Kl/Ks stack-slot coloring (spill.c::colorklslots).  i8086 forces every
	# Kl temp slot-resident; pre-§4w each owned a PRIVATE 2-word slot, making
	# frame size proportional to the Kl temp COUNT (mp_execute_bytecode: 1261
	# temps = 5464-byte frame = the ~5.6KB/level generator-resume cost measured
	# in §4v).  §4w colors the interference graph so disjoint live ranges SHARE
	# slots (same fn: 12 colors, 472B frame).  The probe is bug-loud on an
	# interference miss (two overlapping temps sharing a slot = value bleed):
	# 14 longs live across a call, short disjoint chains (these DO share), a
	# loop-carried long swap cycle (pins the phi-web no-share rule — pmgen would
	# otherwise need a slot<->slot Oswap emit doesn't implement), longs live
	# across in-loop calls, and a pointer ping-pong walk (far Kl under compact).
	"minic/dos/examples/kl_slot_color_probe.c:minic/dos/tests/kl_slot_color_probe.golden.txt:medium"
	"minic/dos/examples/kl_slot_color_probe.c:minic/dos/tests/kl_slot_color_probe.golden.txt:compact"
	# §4s pointer RELATIONAL compares are UNSIGNED (C11 6.5.8).  minic lowered
	# ptr <,<=,>,>= to signed cslt/csle (pointers never carry the UNSIGNED type
	# flag), inverting the result whenever the operands straddle the sign bit:
	# near offset >= 0x8000 vs below, or far SEGMENT word >= 0x8000 vs below.
	# Latent in the MicroPython images only because every segment there is
	# >= 0x8000.  medium pins the near Kw path (cultw), compact the far-data Kl
	# path (cultl); far-pointer cases discriminate under both.
	"minic/dos/examples/ptr_relational_probe.c:minic/dos/tests/ptr_relational_probe.golden.txt:medium"
	"minic/dos/examples/ptr_relational_probe.c:minic/dos/tests/ptr_relational_probe.golden.txt:compact"
	# §4t Osub Kw two-address rescue: when rega gives a non-commutative op's
	# result the same register as arg[1], emit.c saves arg[1] through a scratch
	# — which was HARDCODED to BX.  With to==BX the save degenerated to
	# `mov bx, bx`, the dst-mov clobbered it, and the trailing `pop bx`
	# discarded the result: `right_pad -= p` compiled to a NO-OP and
	# MicroPython's mp_print_strn right-pad loop ("%-5d" % 7) hung on Victor.
	# The scratch is now chosen distinct from both the dest and arg[0].
	# pad_out2 recreates the allocation (rega-dependent: green probe is
	# necessary-not-sufficient; the real guard is the scratch chooser itself).
	"minic/dos/examples/sub_arg1_alias_probe.c:minic/dos/tests/sub_arg1_alias_probe.golden.txt:medium"
	"minic/dos/examples/sub_arg1_alias_probe.c:minic/dos/tests/sub_arg1_alias_probe.golden.txt:compact"
	# §4v split stack (SS != DS): built with --split-stack (qbe -s ss:
	# overrides on register-indirect near derefs + omf_link --separate-stack
	# + libstub _dgroup_para DS reloads).  Exercises escaped &local writes,
	# stack struct member chains, _far_sprintf into a stack buffer, fn-ptr
	# callbacks with stack ptrs, setjmp/longjmp, and pins malloc seg ==
	# DGROUP seg != stack seg (ok8 is the discriminator: a default link
	# prints ok8 0).
	"minic/dos/examples/split_stack_probe.c:minic/dos/tests/split_stack_probe.golden.txt:compact"
	"minic/dos/examples/split_stack_probe.c:minic/dos/tests/split_stack_probe.golden.txt:large"
	# §6d __attribute__((interrupt)) — QBE `interrupt` linkage → i8086 ISR
	# prologue/epilogue (static-memory ES save, DS/ES=DGROUP from a CS-local
	# `dw DGROUP` word, all-register save, iret).  Handler on software INT
	# 0xF1: near-data + far MMIO + callee + 32-bit divide inside the ISR;
	# fired 1006 times (stack-balance hammer).  The pre-fix toolchain dies
	# at build ("last block misses jump" — asm-"iret" left the block
	# unterminated); a wrong epilogue dies at first trigger.  small pins the
	# bare-metal model (near ret → iret), medium the far-code path
	# (retf → iret + far fn-ptr IVT install).
	"minic/dos/examples/isr_probe.c:minic/dos/tests/isr_probe.golden.txt:small"
	"minic/dos/examples/isr_probe.c:minic/dos/tests/isr_probe.golden.txt:medium"

	# GCC extended-asm OUTPUT/INPUT operands ("=r"/"=m"/"r"/"m" bound to a
	# local) — the §6a triage's lone genuine codegen bug (newlibc phase3
	# drivers display/keyboard/pic/sasi failed the qbe stage on it).  minic
	# now lowers the operand to the bare temp ref `%name`; asmvol() keeps the
	# slot in memory (an asm read/write QBE can't see in the opaque string);
	# the i8086 backend resolves `%name` -> [bp±N].  Bug-loud: the unfixed
	# toolchain aborts at the QBE stage ("slot read but never stored") -> no
	# .exe -> golden diff fails.  Verified on every .EXE model.
	"minic/dos/examples/asm_output_probe.c:minic/dos/tests/asm_output_probe.golden.txt:small"
	"minic/dos/examples/asm_output_probe.c:minic/dos/tests/asm_output_probe.golden.txt:medium"
	"minic/dos/examples/asm_output_probe.c:minic/dos/tests/asm_output_probe.golden.txt:compact"
	"minic/dos/examples/asm_output_probe.c:minic/dos/tests/asm_output_probe.golden.txt:large"
	"minic/dos/examples/asm_output_probe.c:minic/dos/tests/asm_output_probe.golden.txt:huge"
)

# --- Stevie size budget ----------------------------------------------------
#
# Stevie is the integration testbed: it exercises far-data, file I/O,
# regex, BIOS keyboard, struct globals, static locals, fn-ptr tables,
# and the malloc heap end-to-end through ~10K lines of K&R-era C.
# A successful link with no codegen-bloat regression is itself a
# meaningful smoke test -- many of this project's worst codegen and
# libstub bugs first surfaced as a stevie size jump or link failure.
#
# Budget set with ~1KB headroom over current size (146992 B at
# 2026-05-23 commit 5508961).  Bumping the limit when libstub grows
# is fine; bumping it because codegen got fatter is not.
STEVIE_BUDGET=148000


pass=0
fail=0
skip=0

run() {
	desc="$1"; shift
	mine || return 0
	printf '%-44s' "$desc"
	if "$@" >$TMP/test-dos.out 2>&1; then
		echo "[ok]"
		pass=$((pass + 1))
	else
		rc=$?
		if [ "$rc" -eq 77 ]; then
			echo "[skip]"
			sed 's/^/    /' $TMP/test-dos.out
			skip=$((skip + 1))
		else
			echo "[FAIL]"
			sed 's/^/    /' $TMP/test-dos.out
			fail=$((fail + 1))
		fi
	fi
}

# --- batched runtime execution ----------------------------------------------
#
# Building a probe and RUNNING it are split into two phases so every runtime
# image executes under a single DOSBox boot (tools/run-dos-batch.sh): the
# emulator launch (~2-4 s) dominated gate wall-clock when each of ~185
# runtime tests booted its own DOSBox, while the probes themselves finish in
# milliseconds.  prep + a build command compile one image; on success
# stage_runtime_case copies it into the batch dir (a private copy — the same
# exe path is rebuilt at several models) alongside its golden.
# flush_runtime_batch then runs the whole set in one boot and prints one
# [ok]/[FAIL] line per test.  Only the run phase counts toward pass/fail
# totals (a build failure counts there instead), so the gate's test count is
# unchanged vs the per-test-launch era.
BATCH_DIR="$(mktemp -d -t test-dos-batch.XXXXXX)"
trap 'rm -rf "$BATCH_DIR"' EXIT
MANIFEST="$BATCH_DIR/manifest.tsv"
CASE_DESC=()
CASE_GOLDEN=()
CASE_OUT=()
CASE_FILTER=()
ncases=0

# prep <desc> <build-cmd...> — build-phase wrapper: [built] on success (the
# definitive [ok]/[FAIL] line for the test comes from flush_runtime_batch),
# loud [FAIL]/[skip] on failure, counted here since the run phase never
# sees the case.
prep() {
	desc="$1"; shift
	mine || return 1
	if "$@" >$TMP/test-dos.out 2>&1; then
		printf '%-44s[built]\n' "$desc"
		return 0
	else
		rc=$?
		printf '%-44s' "$desc"
		if [ "$rc" -eq 77 ]; then
			echo "[skip]"
			sed 's/^/    /' $TMP/test-dos.out
			skip=$((skip + 1))
		else
			echo "[FAIL]"
			sed 's/^/    /' $TMP/test-dos.out
			fail=$((fail + 1))
		fi
		return 1
	fi
}

stage_runtime_case() {
	desc="$1"; exe="$2"; golden="$3"; stdin="${4:-}"
	# Optional 5th arg = a filter the output goes through before the diff.
	CASE_FILTER[$ncases]="${5:-cat}"
	staged="$BATCH_DIR/c$ncases.${exe##*.}"
	cp "$exe" "$staged"
	# Optional 4th arg = host file fed as DOS stdin (3rd manifest field);
	# absent → empty field → no redirect in run-dos-batch.sh.
	# Optional 6th arg = the program's command line (4th manifest field).
	printf '%s\t%s\t%s\t%s\n' "$staged" "$BATCH_DIR/c$ncases.out" "${stdin:--}" "${6:-}" >> "$MANIFEST"
	CASE_DESC[$ncases]="$desc"
	CASE_GOLDEN[$ncases]="$golden"
	CASE_OUT[$ncases]="$BATCH_DIR/c$ncases.out"
	ncases=$((ncases + 1))
}

# test_memory_layout prints where DOS loaded it and where its stack and heap
# landed.  Those move with the size of the generated code, so the golden holds
# XXXX for an address and N for a byte count.  Only a value of the expected
# form is masked: a missing or malformed one still fails the diff.
mask_layout() {
	sed -E \
		-e 's/^(  (PSP segment|Environment seg|(Code|Data|Stack|Extra) segment ?(\([CDSE]S\))?|Stack pointer|Heap start|Heap allocation|Heap end \(approx\)): *)[0-9A-F]{4}$/\1XXXX/' \
		-e 's/^(  malloc\(100\): *0x)[0-9a-fA-F]{4} \(OK\)$/\1XXXX (OK)/' \
		-e 's/^(  (Stack used|Stack remaining|Gap): *)[0-9]+ bytes$/\1N bytes/'
}

flush_runtime_batch() {
	[ "$ncases" -gt 0 ] || return 0
	batch_rc=0
	"$QBE_DIR/tools/run-dos-batch.sh" "$MANIFEST" \
		>$TMP/test-dos-batch.log 2>&1 || batch_rc=$?
	i=0
	while [ "$i" -lt "$ncases" ]; do
		printf '%-44s' "${CASE_DESC[$i]}"
		outf="${CASE_OUT[$i]}"
		if [ "$batch_rc" -eq 77 ]; then
			echo "[skip]"
			[ "$i" -eq 0 ] && sed 's/^/    /' $TMP/test-dos-batch.log
			skip=$((skip + 1))
		elif [ ! -f "$outf" ]; then
			echo "[FAIL]"
			echo "    no output captured (an earlier hang/crash aborted the batch; see $TMP/test-dos-batch.log)"
			fail=$((fail + 1))
		elif printf '%s\n' "$(cat "$outf")" | "${CASE_FILTER[$i]}" \
				| diff -u "${CASE_GOLDEN[$i]}" - >$TMP/test-dos.out 2>&1; then
			echo "[ok]"
			pass=$((pass + 1))
		else
			echo "[FAIL]"
			sed 's/^/    /' $TMP/test-dos.out
			fail=$((fail + 1))
		fi
		i=$((i + 1))
	done
}

# Build stevie.exe via tools/build-stevie.sh --exe and fail if the
# resulting binary exceeds the size budget.  Captures the build log
# in $TMP/test-dos.out via the run() wrapper.
#
# §7w pins --libstub here: this gate is a LIBSTUB size-regression detector
# (libstub bugs first surfaced as a stevie size jump), and the budget is
# calibrated for the libstub image.  build-stevie.sh now defaults libstub-free,
# whose image is a different size and depends on the external newlibc tree, so
# the size anchor stays explicitly on libstub.  The libstub-free stevie is
# verified separately by a startup-screen byte-compare (the §7r/§7v pattern).
run_stevie_size() {
	limit="$1"
	exe="$QBE_DIR/build/stevie-orig/stevie.exe"
	"$QBE_DIR/tools/build-stevie.sh" --exe --libstub >/dev/null
	if [ ! -f "$exe" ]; then
		echo "stevie.exe not produced by build-stevie.sh --exe" >&2
		return 1
	fi
	size=$(stat -f %z "$exe" 2>/dev/null || stat -c %s "$exe")
	if [ "$size" -gt "$limit" ]; then
		echo "stevie.exe is $size bytes (over budget $limit)" >&2
		return 1
	fi
	echo "stevie.exe = $size bytes (<= $limit)" >&2
}

# Build a probe at the requested memory model (run+diff happens later via
# the batch; see flush_runtime_batch).
build_runtime_probe() {
	src="$1"
	model="$2"
	base="$(basename "$src" .c)"
	# Far-static-data probes opt into the additional-far-segment placement
	# (statics outside DGROUP).  Gated by basename so only these exercise it
	# until far-global direct access is complete (see NEXT_SESSION.md).
	farstatic=0
	case "$base" in fardata_probe|farglobal_probe|farstruct_ptr_probe|slotarray_probe|gc_bigheap_probe|gc_churn_probe) farstatic=1 ;; esac
	# Soft-float probes link the single-precision soft-float helper library.
	sfflag=""
	case "$base" in softfloat_probe|float_literal_probe|float_fardata_probe|softlibm_probe|softtrig_probe|double_float_probe|float_arg_coerce_probe|float_cmp_cx_probe|mathfns_probe|float_dblptr_probe|const_float_init_probe|float_narrow_probe|wconst_probe|bool_probe|conv_probe|static_local_init_probe|assign_value_probe|typedepth_probe) sfflag="--softfloat" ;; esac
	# Split-stack probe builds with SS in its own segment (qbe -s +
	# omf_link --separate-stack); its ok8 asserts stack seg != DGROUP seg.
	ssflag=""
	case "$base" in split_stack_probe) ssflag="--split-stack" ;; esac
	# minic -G probe: two TUs, built with --near-globals (small named
	# globals DS-relative in DGROUP, literals/big objects in <BASE>_FAR).
	ngflag=""; extra=""
	case "$base" in near_globals_probe)
		ngflag="--near-globals"
		extra="$QBE_DIR/minic/dos/examples/near_globals_probe2.c" ;;
	esac
	# `__near` objects, read through DS by an assembly file.
	case "$base" in near_object_probe)
		ngflag="--near-globals"
		extra="$QBE_DIR/minic/dos/examples/near_object_probe.asm" ;;
	esac
	# C-Kermit's libc fill, built as C-Kermit is.
	ckflag=""
	case "$base" in ck_libc_probe|ck_start_probe|ck_malloc_probe)
		ckflag="--ckermit"
		case "$model" in compact|large|huge) ngflag="--near-globals" ;; esac ;;
	esac
	# §7w: libstub-free is build-example.sh's default, so every codegen probe
	# builds through newlibc's portable stdio.  The libstub-retirement campaign
	# is complete; only es_libstub_probe and far_memmove_probe,
	# which test libstub, pin it:
	#   §7x — setjmp/longjmp got a libstub-free impl (minic/dos/setjmp_rt.asm),
	#         unpinning setjmp_probe / setjmp_clobber_probe / arr_jmpbuf_probe /
	#         aoa_extended_probe.
	#   §8a — omf_link group-frames every far reference (offset AND selector AND
	#         far ptr) to a DGROUP member, so the libstub-free BSS heap pointer's
	#         segment matches a global's, unpinning split_stack_probe.
	#   §8b — dos_printf.c (minic/dos/newlibc/, shadowing newlibc's
	#         printf_wrappers.c on the build-example.sh / build-stevie.sh path,
	#         the dos_vfs.c pattern) gives the libstub-free path a
	#         libstub-compatible %p (raw, no "0x", lowercase, zero-padded to
	#         2*sizeof(void*) hex) + %o, unpinning cstrprobe / compactprobe_extra
	#         / huge_norm_probe / mediumprobe.  newlibc stays pristine; the
	#         bare-metal (bm_stdio) and build-newlibc-test.sh paths keep
	#         newlibc's printf_wrappers.c, so their goldens are untouched.
	# To re-pin a probe to the libstub equivalence anchor, set libstubflag here.
	libstubflag=""
	case "$base" in es_libstub_probe|far_memmove_probe) libstubflag="--libstub" ;; esac
	QBE_FAR_STATIC_DATA="$farstatic" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" $sfflag $ssflag $ngflag $ckflag $libstubflag "$QBE_DIR/$src" $extra >/dev/null
}

# §6b newlibc DOS-hosted tests (Phase-6 step 2).  Each builds a newlibc
# phase3 test TU + the portable subset (libgloss/VFS/FAT/block) +
# minic/dos/newlibc/dos_shim.c via tools/build-newlibc-test.sh (small
# model, --no-stdio libstub) and diffs DOSBox stdout against a golden.
# Skipped when the newlibc tree is absent.  memory_test is intentionally
# NOT here: it scans the Victor physical memory map (hardware-flavored,
# MAME bare-metal material, not portable-subset).
NEWLIBC_TESTS=(
	snprintf_test
	fat_bpb_test
	fat_chain_test
	fat_root_test
	fat_dir_test
	fat_file_test
	fat_vfs_test
	ramfs_test
	stdio_route_test
	bss_test
	terminal_meta_test
	fat_victor_label_test
	block_test
)

build_newlibc_test() {
	name="$1"; shift
	nl="${NEWLIBC_DIR:-$HOME/projects/newlibc/phase3_newlib}"
	if [ ! -d "$nl" ]; then
		echo "newlibc tree not found: $nl"
		return 77
	fi
	# Extra args ($@) forward to build-newlibc-test.sh — e.g. the §6k
	# fat_write_test entry passes --model=medium --stack-size=5120.
	"$QBE_DIR/tools/build-newlibc-test.sh" "$name" "$@" >/dev/null
}

# Compile-time probe for C `volatile` on named locals.  volatile is a codegen
# property (not runtime-observable in a self-contained program), so this
# inspects the emitted i8086 asm: volf() must KEEP its volatile loads/stores
# and nonvolf() must fold them away.  No DOSBox needed.  Bug-loud against a
# QBE without the volatile gates (volf would fold to `mov ax, 20`).
run_volatile_asm_probe() {
	src="$QBE_DIR/minic/dos/examples/volatile_probe.c"
	ssa=$TMP/volatile_probe.ssa
	asm=$TMP/volatile_probe.asm
	"$QBE_DIR/minic/minic" -m medium < "$src" > "$ssa" 2>$TMP/volatile_probe.err \
		|| { echo "minic failed:"; cat $TMP/volatile_probe.err; return 1; }
	"$QBE_DIR/qbe" -t i8086 -m medium "$ssa" > "$asm" 2>$TMP/volatile_probe.err \
		|| { echo "qbe failed:"; cat $TMP/volatile_probe.err; return 1; }
	# Slice each function body (between its `_name:` label and the next
	# top-level label) and count word-sized memory accesses.
	voln=$(awk '/^_volf:/{p=1;next} /^_[A-Za-z]/{p=0} /^\.section/{p=0} p' "$asm" | grep -c 'word \[')
	nonvoln=$(awk '/^_nonvolf:/{p=1;next} /^_[A-Za-z]/{p=0} /^\.section/{p=0} p' "$asm" | grep -c 'word \[')
	if [ "$voln" -lt 4 ]; then
		echo "volf kept only $voln memory ops (want >=4: 2 stores + 2 loads) — volatile not honored" >&2
		return 1
	fi
	if [ "$nonvoln" -ne 0 ]; then
		echo "nonvolf kept $nonvoln memory ops (should fold to a constant)" >&2
		return 1
	fi
	echo "volf=$voln mem ops (kept), nonvolf=$nonvoln (folded)" >&2
}

# Compile-time probe for `qbe -a 2` (alloc4's alignment on i8086).  By
# default an alloc4 or alloc8 slot's address is rounded up to 4 at run time
# (`add r,3; and r,0xFFFC`; i8086/isel.c salign4), since BP is only
# 2-aligned and MicroPython's tagged pointers need 4.  `-a 2` drops the
# rounding for alloc4 only (rustc_codegen_qbe, whose data layout aligns
# nothing past 2); alloc8 keeps it.  Each function escapes one slot's
# address, so its body rounds iff that slot is flagged.
run_alloc4_align2_probe() {
	ssa=$TMP/alloc4_align2.ssa
	cat > "$ssa" <<'SSA'
export function w $a4() {
@start
	%p =w alloc4 8
	storew 1, %p
	%r =w call $g(w %p)
	ret %r
}
export function w $a8() {
@start
	%p =w alloc8 8
	storew 1, %p
	%r =w call $g(w %p)
	ret %r
}
SSA
	rounds() {	# rounds <asm> <fn>: 0xFFFC masks in the function's body
		awk -v f="_$2:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$1" | grep -c 0xFFFC
	}
	for a in "" "-a 2"; do
		"$QBE_DIR/qbe" -t i8086 -m medium $a "$ssa" > $TMP/alloc4_align2.asm \
			2>$TMP/alloc4_align2.err \
			|| { echo "qbe $a failed:"; cat $TMP/alloc4_align2.err; return 1; }
		n4=$(rounds $TMP/alloc4_align2.asm a4)
		n8=$(rounds $TMP/alloc4_align2.asm a8)
		echo "qbe ${a:-(default)}: alloc4 rounds $n4, alloc8 rounds $n8" >&2
		[ "$n8" -gt 0 ] || { echo "alloc8 lost its 4-byte rounding" >&2; return 1; }
		if [ -z "$a" ]; then
			[ "$n4" -gt 0 ] || { echo "default alloc4 lost its rounding" >&2; return 1; }
		else
			[ "$n4" -eq 0 ] || { echo "-a 2 still rounds alloc4" >&2; return 1; }
		fi
	done
}

# Compile-time probe for the emitter's register saves (i8086/emit.c,
# save_reg): a handler's scratch register is pushed when its value is read
# later, in this block or another, and not otherwise.  The small model is
# held to the first half only: a near return does not say whether it reads
# DX (emit.c, live_blkout), so there a scratch DX is still saved before one.
run_live_saves_probe() {
	ssa=$TMP/live_saves.ssa
	asm=$TMP/live_saves.asm
	cat > "$ssa" <<'SSA'
export function w $dead(w %a, w %b) {
@start
	%q =w div %a, %b
	ret %q
}
export function w $live(w %a, w %b, w %c, w %d, w %e) {
@start
	%u =w add %c, %d
	%v =w add %d, %e
	%x =w add %c, %e
	%y =w add %a, %e
	%z =w add %a, %d
	%q =w div %a, %b
	jnz %q, @l1, @l2
@l1
	%u1 =w xor %u, %v
	%u2 =w xor %u1, %x
	%u3 =w xor %u2, %y
	%u4 =w xor %u3, %z
	ret %u4
@l2
	ret %q
}
SSA
	for m in small medium large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/live_saves.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/live_saves.err; return 1; }
		pushes() {	# pushes <fn>: AX to DX pushed after the prologue
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} !p{next}
				/mov bp, sp/{p=2;next} p==2&&/push/{next} p==2{p=3} p==3' "$asm" \
				| grep -c 'push [abcd]x'
		}
		d=$(pushes dead); l=$(pushes live)
		echo "$m: dead scratch saved $d times, live $l" >&2
		[ "$m" = small ] || [ "$d" -eq 0 ] || { echo "a dead register is saved" >&2; return 1; }
		[ "$l" -gt 0 ] || { echo "a register live in the next block is not saved" >&2; return 1; }
	done
}

# Compile-time probe for the prologue (i8086/peep.c): a function saves the
# ones of BX, SI and DI that its body names, all three with inline asm and in
# an interrupt handler, and the frame's size makes up for those it does not.
run_prologue_probe() {
	ssa=$TMP/prologue.ssa
	asm=$TMP/prologue.asm
	cat > "$ssa" <<'SSA'
export function w $none(w %a) {
@start
	%b =w add %a, 1
	ret %b
}
export function w $frame(w %a) {
@start
	%b =w call $g(w %a)
	%c =w add %b, 1
	ret %c
}
export function w $one(w %a) {
@start
	%b =w call $g(w 1)
	%c =w add %a, %b
	ret %c
}
export function l $all(l %p, l %q) {
@start
	%a =l loadl %p
	%b =l loadl %q
	%c =l add %a, %b
	storel %c, %p
	%d =l xor %c, %a
	storel %d, %q
	%e =l sub %d, %b
	ret %e
}
export function w $asm(w %a) {
@start
	asm "int 0x10"
	ret %a
}
interrupt function $isr() {
@start
	call $g(w 1)
	ret
}
SSA
	# the marks of QBE_EMIT_CHK=1 name registers, and change nothing
	for chk in -uQBE_EMIT_CHK QBE_EMIT_CHK=1; do
		env $chk "$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/prologue.err \
			|| { echo "qbe failed:"; cat $TMP/prologue.err; return 1; }
		frame() {	# frame <fn> <its frame, from `mov bp, sp` to `pop bp`>
			got=$(awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} !p{next}
				/mov bp, sp/{p=2;next} p==2&&/(push|pop|sub sp|lea sp|mov sp)/{
					gsub(/[\t,]/," "); $1=$1; printf "%s; ", $0 } /pop bp/{p=0}' "$asm")
			[ "$got" = "$2" ] || { echo "$1: got  $got" >&2; echo "$1: want $2" >&2; return 1; }
		}
		frame none "pop bp; " || return 1
		frame frame "sub sp 8; mov sp bp; pop bp; " || return 1
		frame one "push bx; sub sp 6; lea sp [bp-2]; pop bx; pop bp; " || return 1
		frame asm "push bx; push si; push di; lea sp [bp-6]; pop di; pop si; pop bx; pop bp; " || return 1
		frame isr "push bx; push si; push di; sub sp 2; lea sp [bp-6]; pop di; pop si; pop bx; pop bp; " || return 1
		frame all "push bx; push si; push di; sub sp 16; lea sp [bp-6]; pop di; pop si; pop bx; pop bp; " || return 1
	done
}

# Compile-time probe for a load after inline asm (load.c): the asm may have
# written the memory, so the value from before it is not used again.
run_asm_load_probe() {
	ssa=$TMP/asm_load.ssa
	asm=$TMP/asm_load.asm
	cat > "$ssa" <<'SSA'
data $flag = { w 0 }
export function w $line() {
@start
	%a =w loadw $flag
	asm "int 0x28"
	%b =w loadw $flag
	%c =w sub %b, %a
	ret %c
}
SSA
	"$QBE_DIR/qbe" -t i8086 "$ssa" > "$asm" 2>$TMP/asm_load.err \
		|| { echo "qbe failed:"; cat $TMP/asm_load.err; return 1; }
	got=$(grep -c '\[_flag\]' "$asm")
	echo "$got loads" >&2
	[ "$got" = 2 ]
}

# Compile-time probe for a load only a rare path of a loop needs (load.c): it is
# done before the loop and at the end of that path, at its own offset, and the
# usual pass has none.  These stay: a volatile load, one that two paths need, one
# whose rare path also goes elsewhere, one past the limit, one outside a loop.
run_cold_load_probe() {
	ssa=$TMP/cold_load.ssa
	asm=$TMP/cold_load.asm
	cat > "$ssa" <<'SSA'
export function w $call(l %p, w %n) {
@start
	%q =l add %p, 8
@call_top
	%i =w phi @start 0, @call_end %j
	%s =w phi @start 0, @call_end %t
	%x =w loadw %q
	%c =w ceqw %x, 5
	jnz %c, @call_cold, @call_end
@call_cold
	call $g(l %p)
@call_end
	%y =w copy %x
	%t =w add %s, %y
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @call_top, @call_out
@call_out
	ret %t
}
export function w $byte(l %p, w %n) {
@start
	%q =l add %p, 3
@byte_top
	%i =w phi @start 0, @byte_end %j
	%s =w phi @start 0, @byte_end %t
	%x =w loadub %q
	%c =w ceqw %x, 5
	jnz %c, @byte_cold, @byte_end
@byte_cold
	call $g(l %p)
@byte_end
	%y =w copy %x
	%t =w add %s, %y
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @byte_top, @byte_out
@byte_out
	ret %t
}
export function w $long(l %p, w %n) {
@start
	%q =l add %p, 6
@long_top
	%i =w phi @start 0, @long_end %j
	%s =w phi @start 0, @long_end %t
	%x =l loadl %q
	%c =w ceql %x, 5
	jnz %c, @long_cold, @long_end
@long_cold
	call $g(l %p)
@long_end
	%y =w copy %x
	%t =w add %s, %y
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @long_top, @long_out
@long_out
	ret %t
}
export function w $store(l %p, w %n) {
@start
	%q =l add %p, 8
	%e =l extuw %n
@store_top
	%i =w phi @start 0, @store_end %j
	%s =w phi @start 0, @store_end %t
	%x =w loadw %q
	%c =w ceqw %x, 5
	jnz %c, @store_cold, @store_end
@store_cold
	%z =l add %p, %e
	storew 7, %z
	storew %i, %q
@store_end
	%y =w copy %x
	%t =w add %s, %y
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @store_top, @store_out
@store_out
	ret %t
}
export function w $vol(l %p, w %n) {
@start
	%q =l add %p, 8
@vol_top
	%i =w phi @start 0, @vol_end %j
	%s =w phi @start 0, @vol_end %t
	%x =w loadw volatile %q
	%c =w ceqw %x, 5
	jnz %c, @vol_cold, @vol_end
@vol_cold
	call $g(l %p)
@vol_end
	%y =w copy %x
	%t =w add %s, %y
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @vol_top, @vol_out
@vol_out
	ret %t
}
export function w $asm(l %p, w %n) {
@start
	%q =l add %p, 8
@asm_top
	%i =w phi @start 0, @asm_end %j
	%s =w phi @start 0, @asm_end %t
	%x =w loadw %q
	%c =w ceqw %x, 5
	jnz %c, @asm_cold, @asm_end
@asm_cold
	asm "int 0x28"
@asm_end
	%y =w copy %x
	%t =w add %s, %y
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @asm_top, @asm_out
@asm_out
	ret %t
}
export function w $two(l %p, w %n) {
@start
@two_top
	%i =w phi @start 0, @two_end %j
	%x =w loadw %p
	jnz %x, @two_a, @two_b
@two_a
	call $g(l %p)
	jmp @two_end
@two_b
	call $h(l %p)
@two_end
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @two_top, @two_out
@two_out
	ret %j
}
export function w $once(l %p, w %n) {
@start
	%x =w loadw %p
	jnz %n, @once_a, @once_b
@once_a
	call $g(l %p)
@once_b
	%y =w loadw %p
	%t =w add %x, %y
	ret %t
}
export function w $three(l %p, w %n) {
@start
@three_top
	%i =w phi @start 0, @three_end %j
	%x =w loadw %p
	jnz %x, @three_a, @three_end
@three_a
	jnz %i, @three_cold, @three_d
@three_cold
	call $g(l %p)
	jmp @three_end
@three_d
	call $h(l %p)
@three_end
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @three_top, @three_out
@three_out
	ret %j
}
export function w $edge(l %p, w %n) {
@start
@edge_top
	%i =w phi @start 0, @edge_end %j
	%x =w loadw %p
	jnz %x, @edge_cold, @edge_end
@edge_cold
	%r =w call $g(l %p)
	jnz %r, @edge_out, @edge_end
@edge_end
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @edge_top, @edge_out
@edge_out
	ret %i
}
export function w $many(l %p, w %n) {
@start
@many_top
	%i =w phi @start 0, @many_end %j
	%x =w loadw %p
	%m0 =w and %x, 1
	jnz %m0, @many_0, @many_0j
@many_0
	call $g(l %p)
@many_0j
	%m1 =w and %i, 2
	jnz %m1, @many_1, @many_1j
@many_1
	call $g(l %p)
@many_1j
	%m2 =w and %i, 4
	jnz %m2, @many_2, @many_2j
@many_2
	call $g(l %p)
@many_2j
	%m3 =w and %i, 8
	jnz %m3, @many_3, @many_3j
@many_3
	call $g(l %p)
@many_3j
@many_end
	%j =w add %i, 1
	%d =w cultw %j, %n
	jnz %d, @many_top, @many_out
@many_out
	ret %j
}
SSA
	"$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/cold_load.err \
		|| { echo "qbe failed:"; cat $TMP/cold_load.err; return 1; }
	at() {	# at <label>: the offsets its block loads, or compares in place
		awk -v l="$1:" '$0==l{p=1;next} /^[A-Za-z_].*:$/{p=0} p' "$asm" |
			sed -nE 's/.*(mov [a-z]*,|cmp) [a-z]* ptr es:\[[a-z]*[+]*([0-9]*)\].*/@\2/p' | tr -d '\n'
	}
	got=
	for f in call byte long store vol asm two three edge many; do
		got="$got $f=$(at _$f)/$(at ${f}_top)/$(at ${f}_cold)"
	done
	got="$got once=$(at _once)/$(at once_b)"
	echo "$got" >&2
	want=" call=@8//@8 byte=@3//@3 long=@6@8//@6@8 store=@8// vol=/@8/ asm=@8//@8 two=/@/ three=/@/ edge=/@/ many=/@/ once=@/@"
	[ "$got" = "$want" ] || { echo "want $want" >&2; return 1; }
}

# Compile-time probe for held values (i8086/peep.c): a pointer in the frame is
# loaded into ES:BX once for two accesses, a loop's too, and again after a
# call or a store to it.  QBE_NOPEEP=1 loads it each time.
run_held_probe() {
	ssa=$TMP/held.ssa
	asm=$TMP/held.asm
	cat > "$ssa" <<'SSA'
export function w $gchar(l %b) {
@start
	%p =l add %b, 4
	%q =l loadl %p
	%r =l add %b, 8
	%o =w loadw %r
	%c =w loadub %q
	%d =w add %c, %o
	ret %d
}
export function w $walk(l %b, w %n) {
@start
@loop
	%p =l phi @start %b, @loop %q
	%m =w phi @start %n, @loop %k
	%s =w phi @start 0, @loop %t
	%x =w loadw %p
	%a =l add %p, 2
	%y =w loadw %a
	%z =w add %x, %y
	%t =w add %s, %z
	%q =l add %p, 4
	%k =w sub %m, 1
	jnz %k, @loop, @end
@end
	ret %t
}
export function w $call(l %b) {
@start
	%x =w loadw %b
	%y =w call $g(w %x)
	%z =w loadw %b
	%t =w add %y, %z
	ret %t
}
export function w $step(l %b, w %n) {
@start
@loop
	%p =l phi @start %b, @loop %q
	%m =w phi @start %n, @loop %k
	%s =w phi @start 0, @loop %t
	%x =w loadw %p
	%e =l extuw %x
	%q =l add %p, %e
	%y =w loadw %q
	%t =w add %s, %y
	%k =w sub %m, 1
	jnz %k, @loop, @end
@end
	ret %t
}
SSA
	les() {	# les <fn>: how many far pointers it loads
		awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -c 'les '
	}
	# step's %p is in registers; with pairs off it is changed in its slot, and
	# must be loaded again.
	for off in -uQBE_NOPEEP QBE_NOPEEP=1 QBE_NOPAIR=1; do
		env $off "$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/held.err \
			|| { echo "qbe failed:"; cat $TMP/held.err; return 1; }
		got="$(les gchar) $(les walk) $(les call) $(les step)"
		want="1 1 2 0"
		[ $off = QBE_NOPEEP=1 ] && want="2 2 2 0"
		[ $off = QBE_NOPAIR=1 ] && want="2 1 2 2"
		echo "$off: $got loads" >&2
		[ "$got" = "$want" ] || { echo "want $want" >&2; return 1; }
	done
}

# Compile-time probe for halves (i8086/peep.c): a byte in memory is compared or
# tested where it stands, and nothing clears a high half that is not read.  A
# signed order and a constant past 255 compare words.  `once` clears a high half
# and masks it again: one of the two must stay.  `carry` returns a low word that
# the high word's shift gives a bit, by the carry alone.
run_halves_probe() {
	ssa=$TMP/halves.ssa
	asm=$TMP/halves.asm
	cat > "$ssa" <<'SSA'
export function w $lt(l %p) {
@start
	%c =w loadub %p
	%t =w cultw %c, 32
	jnz %t, @yes, @no
@yes
	ret 1
@no
	ret 2
}
export function w $bit(l %p) {
@start
	%c =w loadub %p
	%m =w and %c, 4
	jnz %m, @yes, @no
@yes
	ret 1
@no
	ret 2
}
export function w $kept(l %p) {
@start
	%c =w loadub %p
	%t =w cultw %c, 32
	jnz %t, @yes, @no
@yes
	ret %c
@no
	ret 2
}
export function w $two(l %p, l %q) {
@start
	%c =w loadub %p
	%d =w loadub %q
	%t =w ceqw %c, %d
	jnz %t, @yes, @no
@yes
	ret 1
@no
	ret 2
}
export function w $signed(l %p) {
@start
	%c =w loadub %p
	%t =w csltw %c, 200
	jnz %t, @yes, @no
@yes
	ret 1
@no
	ret 2
}
export function w $wide(l %p) {
@start
	%c =w loadub %p
	%t =w cultw %c, 256
	jnz %t, @yes, @no
@yes
	ret 1
@no
	ret 2
}
export function w $once(l %p) {
@start
	%c =w loadub %p
	%k =w copy 3
@loop
	%c =w extub %c
	%k =w sub %k, 1
	jnz %k, @loop, @end
@end
	ret %c
}
export function w $carry(l %x) {
@start
	%y =l shr %x, 1
	%z =w copy %y
	ret %z
}
SSA
	insns() {	# insns <fn>: its compares, masks and shifts
		awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" \
			| grep -E '^	(cmp|test|xor|and|shr|rcr) ' | tr -d '\t' | tr '\n' '/' | sed 's/ ptr//g'
	}
	for off in -uQBE_NOPEEP QBE_NOPEEP=1; do
		env $off "$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/halves.err \
			|| { echo "qbe failed:"; cat $TMP/halves.err; return 1; }
		got=
		for fn in lt bit kept two signed wide once carry; do
			got="$got $fn=$(insns $fn)"
		done
		want=" lt=cmp byte es:[bx], 32/ bit=test byte es:[bx], 4/ kept=xor ah, ah/cmp al, 32/ two=cmp al, cl/ signed=xor ah, ah/cmp ax, 200/ wide=xor ah, ah/cmp ax, 256/ once=xor ah, ah/ carry=shr cx, 1/rcr ax, 1/"
		[ $off = QBE_NOPEEP=1 ] && want=" lt=xor ah, ah/cmp ax, 32/ bit=xor ah, ah/and ax, 4/test ax, ax/ kept=xor ah, ah/cmp ax, 32/ two=xor ah, ah/xor ch, ch/cmp ax, cx/ signed=xor ah, ah/cmp ax, 200/ wide=xor ah, ah/cmp ax, 256/ once=xor ah, ah/and cx, 255/test ax, ax/ carry=shr cx, 1/rcr ax, 1/"
		echo "$off:$got" >&2
		[ "$got" = "$want" ] || { echo "want $want" >&2; return 1; }
	done
}

# Compile-time probe for the far accesses (i8086/emit.c, farload/farstore):
# with far data ES is scratch and nobody saves it, a base register is pushed
# only when BX, SI and DI are all live, and a constant is stored directly; with
# near data an explicit far access leaves ES as it was.
run_far_access_probe() {
	ssa=$TMP/far_access.ssa
	asm=$TMP/far_access.asm
	cat > "$ssa" <<'SSA'
export function w $few(l %p, l %q) {
@start
	%a =w loadfw %p
	%b =w loadfb %q
	storefw 7, %p
	%c =w add %a, %b
	storefw %c, %q
	ret %c
}
export function w $many(l %p, w %a, w %b, w %c, w %d) {
@start
	%u =w add %a, %b
	%v =w add %b, %c
	%x =w add %c, %d
	%y =w add %a, %d
	%z =w add %a, %c
	%t =w add %b, %d
	storefw %u, %p
	storefw %v, %p
	storefw %x, %p
	storefw %y, %p
	storefw %z, %p
	storefw %t, %p
	%u1 =w xor %u, %v
	%u2 =w xor %u1, %x
	%u3 =w xor %u2, %y
	%u4 =w xor %u3, %z
	%u5 =w xor %u4, %t
	ret %u5
}
SSA
	for m in small medium compact large huge; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/far_access.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/far_access.err; return 1; }
		n() {	# n <fn> <regex>: the matching lines in fn
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
		}
		es=$(($(n few 'push es') + $(n many 'push es')))
		# less the prologue's, which are as many as the epilogue pops
		saves() { awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} !p{next}
			/pop (bx|si|di)/{k++;next} /pop bp/{print k+0;exit} {k=0}' "$asm"; }
		few=$(($(n few 'push (ax|bx|cx|dx|si|di)') - $(saves few)))
		many=$(($(n many 'push (bx|si|di)') - $(saves many)))
		echo "$m: ES saved $es times, a register $few and $many" >&2
		case $m in
		small|medium) want=10 ;;
		*) want=0 ;;
		esac
		[ "$es" -eq "$want" ] || { echo "ES saved $es times, want $want" >&2; return 1; }
		[ "$few" -eq 0 ] || { echo "a register is saved with a free one at hand" >&2; return 1; }
		[ "$many" -gt 0 ] || { echo "no base saved with all three live" >&2; return 1; }
		[ "$(n few 'word ptr es:\[(bx|si|di)\], 7$')" -eq 1 ] \
			|| { echo "a constant is not stored directly" >&2; return 1; }
	done
}

# Compile-time probe for a `w` constant wider than 16 bits (Rust's `i32::MIN as
# i16 as i64`): every reader must see its low 16 bits, whether the constant is
# written, copied from an `l`, folded or a phi's; but a cast to `s` reads the 32
# bits of the float.  Each function's result is a
# constant; the last value moved into AX and into DX is compared.
run_wconst_asm_probe() {
	ssa=$TMP/wconst.ssa
	asm=$TMP/wconst.asm
	cat > "$ssa" <<'SSA'
export function l $direct(l %p) {
@s
	%r =l extsw 2147483648
	ret %r
}
export function l $copylit(l %p) {
@s
	%a =w copy 2147483648
	%r =l extsw %a
	ret %r
}
export function l $copyl(l %p) {
@s
	%b =l copy 2147483648
	%a =w copy %b
	%r =l extsw %a
	ret %r
}
export function l $found(l %p) {
@s
	%b =l add 2147483647, 1
	%a =w copy %b
	%r =l extsw %a
	ret %r
}
export function l $lit16(l %p) {
@s
	%r =l extsw 52429
	ret %r
}
export function l $copy16(l %p) {
@s
	%a =w copy 52429
	%r =l extsw %a
	ret %r
}
export function l $viaphi(l %p) {
@s
	jnz %p, @x, @y
@x
	%c =w copy 2147483648
	jmp @z
@y
	%d =w copy 2147483648
	jmp @z
@z
	%a =w phi @x %c, @y %d
	%r =l extsw %a
	ret %r
}
export function w $jnz() {
@s
	%a =w copy 65536
	jnz %a, @x, @y
@x
	ret 1
@y
	ret 2
}
export function w $jnzphi(w %p) {
@s
	jnz %p, @x, @y
@x
	jmp @z
@y
	jmp @z
@z
	%a =w phi @x 65536, @y 65536
	jnz %a, @t, @u
@t
	ret 1
@u
	ret 2
}
export function s $castlit() {
@s
	%r =s cast 1065353216
	ret %r
}
SSA
	for m in small medium compact large huge; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/wconst.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/wconst.err; return 1; }
		got=$(awk '/^_[a-z0-9]+:/{n=$1} /^\tmov (ax|dx), [0-9]+$/{r=$2; v[n r]=$3 % 65536}
			/end function/{printf "%s%s/%s ", n, v[n "ax,"], v[n "dx,"]}' "$asm")
		want="_direct:0/0 _copylit:0/0 _copyl:0/0 _found:0/0 _lit16:52429/65535 _copy16:52429/65535 _viaphi:0/0 _jnz:2/ _jnzphi:2/ _castlit:0/16256 "
		[ "$got" = "$want" ] || { echo "-m $m: got  $got"; echo "want $want"; return 1; } >&2
	done
}

# Compile-time probe for a number as the address of a plain load or store (Rust's
# `0x0040_0084 as *const u8`): in the far-data models it is a seg:off like any
# other pointer (i8086/isel.c, far_addr), in the near ones a DS offset, always
# in brackets.  minic writes the far ops itself, so its programs do not show it.
run_fixed_addr_probe() {
	ssa=$TMP/fixed_addr.ssa
	asm=$TMP/fixed_addr.asm
	cat > "$ssa" <<'SSA'
export function w $lub() {
@start
	%x =w loadub 4194436
	ret %x
}
export function w $lsb() {
@start
	%x =w loadsb 4194436
	ret %x
}
export function w $luh() {
@start
	%x =w loaduh 4194436
	ret %x
}
export function w $lw() {
@start
	%x =w loadw 4194436
	ret %x
}
export function l $ll() {
@start
	%x =l loadl 4194436
	ret %x
}
export function $stb(w %v) {
@start
	storeb %v, 4194436
	ret
}
export function $sth() {
@start
	storeh 7, 4194436
	ret
}
export function $stw(w %v) {
@start
	storew %v, 4194436
	ret
}
export function $stl(l %v) {
@start
	storel %v, 4194436
	ret
}
SSA
	for m in small medium compact large huge; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/fixed_addr.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/fixed_addr.err; return 1; }
		for fn in lub lsb luh lw ll stb sth stw stl; do
			body=$(awk -v f="_$fn:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm")
			case $m in
			small|medium)
				echo "$body" | grep -qF '[132]' ;;
			*)
				echo "$body" | grep -qE 'mov (bx|si|di), 64$' &&
				echo "$body" | grep -qE 'mov (bx|si|di), 132$' &&
				echo "$body" | grep -qE 'es:\[(bx|si|di)\]' &&
				! echo "$body" | grep -qF '[132]' ;;
			esac && ! echo "$body" | grep -qF 4194436 \
				|| { echo "-m $m: $fn does not access the fixed address:" >&2
				     echo "$body" >&2; return 1; }
		done
	done
}

# Compile-time probe for `p + n` in a far access (i8086/isel.c, foldfar): n from
# 0 to 65535 goes into the operand and the add goes; a step that could carry or
# borrow stays an add (gvn has merged keep's two into p - 8), unless a later one
# brings the sum back to 0 or more.  The huge model folds nothing.
run_far_offset_probe() {
	ssa=$TMP/far_offset.ssa
	asm=$TMP/far_offset.asm
	cat > "$ssa" <<'SSA'
export function w $fold(l %p, w %c) {
@start
	%a =l add %p, 4
	%b =l add %a, 6
	%v =w loadfw %a
	jnz %c, @l, @r
@l
	storefl 70000, %b
@r
	%d =l add %p, 65535
	storefb 1, %d
	ret %v
}
export function w $past(l %p) {
@start
	%n =l add %p, -12
	%m =l sub %n, -20
	%v =w loadfw %m
	ret %v
}
export function w $wrap(l %p) {
@start
	%n =l addfo %p, 65534
	%v =w loadfw %n
	ret %v
}
export function w $keep(l %p, l %q) {
@start
	%n =l add %p, -12
	%m =l add %n, 4
	%v =w loadfw %m
	%o =l add %q, 65536
	%w =w loadfw %o
	%x =w add %v, %w
	ret %x
}
SSA
	for m in compact large huge; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/far_offset.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/far_offset.err; return 1; }
		n() {	# n <fn> <regex>: the matching lines in fn
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
		}
		adds="$(n fold 'add [a-ds][xi], [0-9]') $(n past '(add|sub) [a-ds][xi], [0-9]') $(n wrap 'add [a-ds][xi], [0-9]') $(n keep '(add|adc|sub|sbb) [a-ds][xi], [0-9]')"
		ofs="$(n fold 'es:\[..\+(4|10|12|65535)\]') $(n past 'es:\[..\+8\]') $(n wrap 'es:\[..\+65534\]') $(n keep 'es:\[..\+4\]') $(n keep 'es:\[..\]')"
		echo "$m: adds $adds, folded $ofs" >&2
		if [ $m = huge ]; then
			[ "$(grep -c 'es:\[..+[^2]' "$asm")" -eq 0 ] \
				|| { echo "the huge model folds an offset" >&2; return 1; }
			continue
		fi
		[ "$adds" = "0 0 0 3" ] || { echo "adds left: $adds, want 0 0 0 3" >&2; return 1; }
		[ "$ofs" = "4 1 1 0 2" ] || { echo "folded: $ofs, want 4 1 1 0 2" >&2; return 1; }
	done
}

# Compile-time probe for `addfo p, i` in a far access (i8086/isel.c, foldfar): the
# index is added to the loaded base, where the access is.  late's sum is made in
# the one arm that reads it; twice's serves two accesses and loop's is made once,
# outside the loop.  end steps back from what may be the end of a 65,536-byte
# object, so the 32-bit step stays an add, with its carry.
run_far_index_probe() {
	ssa=$TMP/far_index.ssa
	asm=$TMP/far_index.asm
	cat > "$ssa" <<'SSA'
export function w $one(l %p, l %i) {
@start
	%f =l add %p, 6
	%q =l addfo %f, %i
	%r =l add %q, 4
	%v =w loadfw %r
	ret %v
}
export function w $late(l %p, l %i, w %c) {
@start
	%q =l addfo %p, %i
	jnz %c, @l, @r
@l
	%v =w loadfw %q
	ret %v
@r
	ret 9
}
export function w $twice(l %p, l %i, w %c) {
@start
	%q =l addfo %p, %i
	storefw %c, %q
	%r =l add %q, 2
	%v =w loadfw %r
	ret %v
}
export function w $loop(l %p, l %i, w %n) {
@start
	%q =l addfo %p, %i
@l
	%k =w phi @start %n, @l %k1
	%v =w loadfw %q
	%k1 =w sub %k, %v
	jnz %k1, @l, @e
@e
	ret %v
}
export function w $end(l %p, l %i) {
@start
	%f =l add %p, -12
	%q =l addfo %f, %i
	%v =w loadfw %q
	ret %v
}
SSA
	for m in compact large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/far_index.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/far_index.err; return 1; }
		n() {	# n <fn> <regex> [<regex>]: the matching lines in fn, up to the last
			awk -v f="_$1:" -v e="${3:-^$}" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p&&$0~e{exit} p' "$asm" | grep -cE "$2"
		}
		op='	(add|adc|sub|sbb) '
		got="$(n one "$op") $(n one 'es:\[..\+10\]') $(n late "$op") $(n late "$op" '^	j') $(n twice "$op") $(n loop "$op" '^l') $(n end '	(adc|sbb) ')"
		echo "$m: $got" >&2
		[ "$got" = "2 1 2 1 2 2 1" ] || { echo "want 2 1 2 1 2 2 1" >&2; return 1; }
	done
}

# Constant steps by `addfo` (fold.c, gvn.c, alias.c, isel.c) are as good as by
# `add`: a symbol's is folded (sym), two are one and go into the operand, a step
# back too (two), one below an index as well (under), and what was stored a field
# away does not hide what was stored here (known: 5 is returned, nothing loaded).
run_far_steps_probe() {
	ssa=$TMP/far_steps.ssa
	asm=$TMP/far_steps.asm
	cat > "$ssa" <<'SSA'
data $s = { z 100 }
export function w $sym() {
@start
	%q =l addfo $s, 8
	%r =l addfo %q, 6
	%v =w loadfw %r
	ret %v
}
export function w $two(l %p) {
@start
	%q =l addfo %p, 8
	%r =l addfo %q, -12
	%v =w loadfw %r
	ret %v
}
export function w $under(l %p, l %i) {
@start
	%f =l addfo %p, -12
	%q =l addfo %f, %i
	%v =w loadfw %q
	ret %v
}
export function w $known(l %p, w %c) {
@start
	%a =l addfo %p, 4
	storeh 5, %a
	%b =l addfo %p, 6
	storeh %c, %b
	%d =l addfo %b, -2
	%v =w loaduh %d
	ret %v
}
SSA
	for m in compact large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/far_steps.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/far_steps.err; return 1; }
		n() {	# n <fn> <regex>: the matching lines in fn
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
		}
		op='	(add|adc|sub|sbb) [^s]'
		got="$(n sym "$op") $(n sym '_s\+14') $(n two "$op") $(n two 'es:\[..\+65532\]') $(n under "$op") $(n under 'es:\[..\+65524\]') $(n known "$op") $(n known '(mov|les) .., .*es:\[')"
		echo "$m: $got" >&2
		[ "$got" = "0 1 0 1 1 1 0 0" ] || { echo "want 0 1 0 1 1 1 0 0" >&2; return 1; }
	done
}

# An environment (`env`) goes in DX:AX.  One read once is not stored (once); one
# a call goes through is in the frame, pushed there past the words of BX, SI and
# DI that are not saved (through: the call reads what the pushes wrote, at
# bp-10); a constant is loaded, not pushed (gives); one that is not used costs
# nothing (unused).
run_env_probe() {
	ssa=$TMP/env_regs.ssa
	asm=$TMP/env_regs.asm
	cat > "$ssa" <<'SSA'
export function w $once(env %p) {
@start
	%v =w loadfw %p
	ret %v
}
export function $through(env %f, l %b) {
@start
	call %f(env %b)
	ret
}
export function $gives() {
@start
	call $once(env 65538)
	ret
}
export function w $unused(env %p, w %v) {
@start
	ret %v
}
SSA
	for m in medium compact large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/env_regs.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/env_regs.err; return 1; }
		n() {	# n <fn> <regex>: the matching lines in fn
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
		}
		got="$(n once 'word \[bp|les') $(n gives 'push [^b]') $(n gives 'mov (ax|dx), [12]$') $(n unused '(ax|dx), (ax|dx)|push [ad]x')"
		got="$got $(awk '$0=="_through:"{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -E 'sub sp, 6$|push [ad]x|call' | sed 's/;.*//' | tr -d '\t\n')"
		echo "$m: $got" >&2
		[ "$got" = "0 0 2 0 sub sp, 6push dxpush axcall far [bp-10]" ] \
			|| { echo "want 0 0 2 0 sub sp, 6push dxpush axcall far [bp-10]" >&2; return 1; }
	done
}

# Compile-time probe for a far address with uses on several paths (gcm.c, sink):
# each access makes the sum itself, so that a loop's head does not make it for a
# path few turns take (rare: no `les` of a slot).  Nor does k + 1 live there for the
# step of such a path: it is made again on the edge, k + 1 dies at the test and
# needs no slot.  It is not where k ends at the sum (turn), or the edge is one of
# two ways out of its block (ways).  One use in a loop does not bring a sum from above the loop
# into it (once: no sum of the pointer after the loop's label).  A sum that another
# one starts from stays while a call has it (chain).
run_far_sink_probe() {
	ssa=$TMP/far_sink.ssa
	asm=$TMP/far_sink.asm
	for l in loadub loadfb; do
	cat > "$ssa" <<SSA
export function w \$rare(l %p, l %n) {
@start
@loop
	%k =l phi @start 1, @next %k2, @step %k1
	%k1 =l add %k, 1
	%c =w cultl %k1, %n
	jnz %c, @in, @out
@in
	%a =l addfo %p, %k1
	%v =w $l %a
	jnz %v, @next, @look
@next
	%k2 =l add %k, 2
	jmp @loop
@look
	%b =l addfo %p, %k
	%w =w $l %b
	jnz %w, @step, @done
@step
	jmp @loop
@out
	%d =l addfo %p, %k
	%x =w $l %d
	ret %x
@done
	ret 7
}
export function w \$once(l %p, l %i, w %n) {
@start
	%a =l addfo %p, %i
@loop
	%m =w phi @start %n, @loop %m1
	%s =w phi @start 0, @loop %s1
	%v =w loadfw %a
	%s1 =w add %s, %v
	%m1 =w sub %m, 1
	jnz %m1, @loop, @end
@end
	ret %s1
}
export function w \$chain(l %p, l %i, l %j, w %c) {
@start
	%a =l addfo %p, %i
	%b =l addfo %a, %j
	jnz %c, @l, @r
@l
	%v =w $l %b
	ret %v
@r
	%w =w $l %b
	call \$g(l %a)
	%x =w add %w, 1
	ret %x
}
export function w \$turn(l %p, l %n) {
@start
@loop
	%k =l phi @start 0, @back %k1
	%a =l addfo %p, %k
	storefb 1, %a
	%k1 =l add %k, 1
	%c =w csltl %k1, %n
	jnz %c, @back, @end
@back
	storefb 2, %p
	jmp @loop
@end
	ret 0
}
export function w \$ways(l %p, l %n) {
@start
@loop
	%k =l phi @start 0, @in %k1
	%k1 =l add %k, 1
	%c =w csltl %k1, %n
	jnz %c, @in, @end
@in
	%a =l addfo %p, %k
	%v =w $l %a
	jnz %v, @loop, @end
@end
	ret 0
}
SSA
	for m in compact large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/far_sink.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/far_sink.err; return 1; }
		n() {	# n <fn> <regex> <from>: the matching lines in fn after the first that matches from
			awk -v f="_$1:" -v s="$3" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p&&$0~s{q=1} !p{q=0} p&&q' "$asm" | grep -cE "$2"
		}
		got="$(n rare 'les bx, \[bp-' .) $(n rare 'les bx, \[bp\+' .) $(n rare 'mov word \[bp-' .) $(n once 'add si|les ' '^_*loop') $(n chain 'call' .) $(n rare 'add .., [12]$' .) $(n turn 'add .., 1$' .) $(n ways 'add .., 1$' .)"
		echo "$l $m: $got" >&2
		[ "$got" = "0 3 0 0 1 3 1 1" ] || { echo "want 0 3 0 0 1 3 1 1" >&2; return 1; }
	done
	done
}

# 32-bit lengths known to fit in 16 bits (i8086/range.c, low.c, sink.c): in $sum
# the frontend says so (`atmost`), in $mask a mask does, and the counter below
# the length is a word too.  In $far the bound is a segment's whole 65536 and in
# $any there is none: 32 bits.  In $find what each way out returns, `n - rest`, is
# worked out there and not in the loop.
run_lengths_probe() {
	ssa=$TMP/lengths.ssa
	asm=$TMP/lengths.asm
	count() {	# count <fn> <what n is>
		cat <<SSA
export function w \$$1(l %p, l %m) {
@start
	%n =l $2
@h
	%i =l phi @start 0, @b %i1
	%s =w phi @start 0, @b %s1
	%c =w cultl %i, %n
	jnz %c, @b, @x
@b
	%a =l addfo %p, %i
	%v =w loadub %a
	%s1 =w add %s, %v
	%i1 =l add %i, 1
	jmp @h
@x
	ret %s
}
SSA
	}
	{
		count sum "atmost %m, 65520"
		count mask "and %m, 4095"
		count far "atmost %m, 65536"
		count any "copy %m"
		cat <<'SSA'
export function l $find(l %p, l %m) {
@start
	%n =l atmost %m, 65520
@h
	%q =l phi @start %p, @s2 %q1
	%r =l phi @start %n, @s2 %r1
	%c =w cugel %r, 2
	jnz %c, @b, @x
@b
	%v =w loadub %q
	%d =w ceqw %v, 32
	jnz %d, @y, @s
@y
	%k =l sub %n, %r
	ret %k
@s
	%q2 =l addfo %q, 1
	%v2 =w loadub %q2
	%d2 =w ceqw %v2, 32
	jnz %d2, @z, @s2
@z
	%k2 =l sub %n, %r
	%k3 =l add %k2, 1
	ret %k3
@s2
	%q1 =l addfo %q, 2
	%r1 =l sub %r, 2
	jmp @h
@x
	ret %n
}
SSA
	} > "$ssa"
	"$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/lengths.err \
		|| { echo "qbe failed:"; cat $TMP/lengths.err; return 1; }
	got=
	for fn in sum mask far any find; do
		body=$(awk -v f="_$fn:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm")
		got="$got $fn=$(echo "$body" | grep -cE '^	(adc|sbb) ')"
	done
	# the subtractions of $find: r's step, and one at each way out, behind it
	got="$got subs=$(echo "$body" | grep -E '^	(sub|dec) ' | grep -vc 'sp,')"
	want=" sum=0 mask=0 far=1 any=1 find=0 subs=3"
	echo "carries:$got" >&2
	[ "$got" = "$want" ] || { echo "want $want" >&2; cat "$asm" >&2; return 1; }
}

# Compile-time probe for counting loops (i8086/count.c): `i < n` is `i != n`, with no
# sbb, where i begins at 0 and steps by 1 behind the test (up, down's `i >= n` and a
# constant limit).  It stays an order where i may begin past n (from), jumps over it
# (two), steps before the test (early) or n changes in the loop (moves).  A slot's
# `i + 1` (mem) is inc, with a jump past the high word's, and low words that differ jump
# straight to the body.
run_count_probe() {
	ssa=$TMP/count.ssa
	asm=$TMP/count.asm
	loop() {	# loop <fn> <first i> <test> <step> [<n in the loop>]
		cat <<SSA
export function \$$1(l %p, l %m) {
@start
	%i =l copy $2
	%n =l copy %m
@h
	%c =w $3
	jnz %c, @b, @x
@b
	call \$g(l %i)
	%i =l add %i, $4
	${5:-%z =w copy 0}
	jmp @h
@x
	ret
}
SSA
	}
	{
		loop up 0 "cultl %i, %n" 1
		loop up2 0 "cugtl %n, %i" 1
		loop con 0 "cultl %i, 70000" 1
		loop from %p "cultl %i, %n" 1
		loop two 0 "cultl %i, %n" 2
		loop moves 0 "cultl %i, %n" 1 "%n =l call \$g(l %i)"
		loop sign 0 "csltl %i, %n" 1
		cat <<'SSA'
export function $down(l %p, l %n) {
@start
@h
	%i =l phi @start 0, @b %j
	%c =w cugel %i, %n
	jnz %c, @x, @b
@b
	call $g(l %i)
	%j =l add %i, 1
	jmp @h
@x
	ret
}
export function l $mem(l %p, l %n) {
@start
@h
	%i =l phi @start 0, @b %j
	%k =l phi @start %p, @b %q
	%c =w cultl %i, %n
	jnz %c, @b, @x
@b
	call $g(l %i)
	%j =l add %i, 1
	%q =l add %k, 1
	jmp @h
@x
	ret %k
}
export function $early(l %p, l %n) {
@start
@h
	%i =l phi @start 0, @b %j
	%j =l add %i, 1
	%c =w cultl %j, %n
	jnz %c, @b, @x
@b
	call $g(l %i)
	jmp @h
@x
	ret
}
SSA
	} > "$ssa"
	for m in small large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/count.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/count.err; return 1; }
		n() {	# n <fn> <regex>: the matching lines in fn
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
		}
		got=
		for f in up up2 con down from two moves sign early; do got="$got$(n $f '	sbb ') "; done
		got="$got/ $(n mem '	inc word') $(n mem '	jnz .Lcarry') $(n mem '	(sbb|adc) .*\[') $(n mem 'Lcmp_ne')"
		echo "$m: $got" >&2
		[ "$got" = "0 0 0 0 1 1 1 1 1 / 2 1 0 0" ] || { echo "want 0 0 0 0 1 1 1 1 1 / 2 1 0 0" >&2; return 1; }
	done
}

# Compile-time probe for comparisons that jump on their own flags (i8086/isel.c,
# seljmp): no 0 or 1 is made for one that only the jump reads, a 32-bit order
# is cmp and sbb with one jump, and equality with 0 is an `or`.  In addr a phi's
# argument is a local's address, rounded with an `and`, which must come before
# the comparison.  In twice the result is read again, so it is made and tested;
# i8086/peep.c, off here, would find the flags set already.
run_cmp_flags_probe() {
	ssa=$TMP/cmp_flags.ssa
	asm=$TMP/cmp_flags.asm
	cat > "$ssa" <<'SSA'
export function w $order(l %a, l %b) {
@start
	%c =w cugtl %a, %b
	jnz %c, @l, @r
@l
	ret 7
@r
	ret 9
}
export function w $zero(l %a, w %b) {
@start
	%c =w ceql %a, 0
	%d =w xor %c, 1
	jnz %d, @l, @r
@l
	ret %b
@r
	ret 9
}
export function w $moved(w %a, w %b) {
@start
	%c =w csltw %a, %b
	%d =w mul %a, %b
	%e =w add %d, 3
	jnz %c, @l, @r
@l
	ret %e
@r
	ret %d
}
export function w $addr(l %a, l %b, w %v) {
@start
	%x =w alloc4 4
	%y =w alloc4 4
	storew %v, %x
	storew 3, %y
	%c =w cultl %a, %b
	jnz %c, @l, @r
@l
	jmp @r
@r
	%p =w phi @start %x, @l %y
	%z =w loadw %p
	ret %z
}
export function w $twice(l %a, l %b, w %v) {
@start
	%c =w cultl %a, %b
	%d =w add %c, %v
	jnz %c, @l, @r
@l
	ret %d
@r
	ret 9
}
SSA
	for m in small medium large; do
		QBE_NOPEEP=1 "$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/cmp_flags.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/cmp_flags.err; return 1; }
		n() {	# n <fn> <regex>: the matching lines in fn
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
		}
		jumps="$(n order '	j[a-z]+ ') $(n zero '	j[a-z]+ ') $(n moved '	j[a-z]+ ') $(n addr '	j[a-ln-z][a-z]* ')"
		tests="$(grep -c '	test ' "$asm")"
		ops="$(n order '	sbb ') $(n zero '	or ') $(n twice '	adc .*, 0$')"
		echo "$m: jumps $jumps, tests $tests, sbb/or/adc $ops" >&2
		[ "$tests" = 1 ] || { echo "tests of a 0 or 1: $tests, want twice's" >&2; return 1; }
		[ "$ops" = "1 1 1" ] || { echo "sbb/or/adc: $ops, want 1 1 1" >&2; return 1; }
		awk '$0=="_addr:"{p=1;next} /^_[A-Za-z]/{p=0} p&&/\tcmp /{c=1}
			p&&c==1&&/\t(and|add) /{bad=1} p&&c&&/\tj/{c=2}
			END{exit bad || c!=2}' "$asm" \
			|| { echo "a phi's address is rounded after the comparison" >&2; return 1; }
	done
}

# Compile-time probe for a phi in its argument's slot (spill.c, mergephis): a
# loop's sum and counter are updated where they are, so the edge back to the
# loop needs no block of copies.  In old the counter's last value is read after
# the new one is made, so the two are live at once and the copy stays.
run_phi_slot_probe() {
	ssa=$TMP/phi_slot.ssa
	asm=$TMP/phi_slot.asm
	cat > "$ssa" <<'SSA'
export function l $sum(l %n) {
@start
@loop
	%i =l phi @start 0, @loop %i1
	%s =l phi @start 0, @loop %s1
	%s1 =l add %s, %i
	%i1 =l sub %i, -3
	%c =w cultl %i1, %n
	jnz %c, @loop, @end
@end
	ret %s1
}
export function l $old(l %n) {
@start
@loop
	%i =l phi @start 0, @loop %i1
	%i1 =l add %i, 3
	%x =l xor %i, %i1
	%c =w cultl %x, %n
	jnz %c, @loop, @end
@end
	ret %i
}
SSA
	for m in small medium large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/phi_slot.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/phi_slot.err; return 1; }
		n() {	# n <fn>: the blocks of copies on its edge back to the loop
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE '^loop_loop(_f[0-9]+)?:'
		}
		echo "$m: edge blocks $(n sum) $(n old)" >&2
		[ "$(n sum) $(n old)" = "0 1" ] \
			|| { echo "edge blocks: $(n sum) $(n old), want 0 1" >&2; return 1; }
	done
}

# Compile-time probe for a 32-bit add or sub in its operand's slot (i8086/emit.c,
# emitinplace): a constant is added to memory, only the high word when the low
# one is 0, and only the carry when the high one is (emitstep); another slot's words go through one register; a far pointer's add
# changes its offset alone.  By default %s and %i are in registers (i8086/pair.c),
# and the rest is emitted by binpair.
run_add_inplace_probe() {
	ssa=$TMP/add_inplace.ssa
	asm=$TMP/add_inplace.asm
	cat > "$ssa" <<'SSA'
export function l $f(l %n, l %k, l %g) {
@start
@loop
	%i =l phi @start 0, @loop %i1
	%s =l phi @start 0, @loop %s1
	%t =l phi @start %k, @loop %t1
	%u =l phi @start %g, @loop %u1
	%s1 =l add %n, %s
	%i1 =l sub %i, 131072
	%t1 =l add %t, 65535
	%u1 =l addfo %u, 7
	%c =w cultl %i1, %n
	jnz %c, @loop, @end
@end
	%x =l xor %s1, %t1
	%x =l xor %x, %u1
	ret %x
}
SSA
	for m in small medium large small.nopair medium.nopair large.nopair; do
		want="add [m], 65535;inc [m];add [m], 7;"
		off=
		case $m in *.nopair)
			off=QBE_NOPAIR=1
			want="add [m], ax;adc [m], ax;sub [m], 2;$want" ;;
		esac
		env $off "$QBE_DIR/qbe" -t i8086 -m ${m%.*} "$ssa" > "$asm" 2>$TMP/add_inplace.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/add_inplace.err; return 1; }
		got=$(awk '/^loop:/{p=1;next} /^end:/{p=0} p' "$asm" \
			| sed -nE 's/^\t(add|adc|sub|sbb|inc) (word )?/\1 /p' \
			| sed -E 's/\[bp[-+][0-9]+\]/[m]/' | grep -E '^[a-z]+ \[m\]' | tr '\n' ';')
		echo "$m: $got" >&2
		[ "$got" = "$want" ] || { echo "want $want" >&2; return 1; }
	done
}

# Compile-time probe for multiplies: by a small constant, on either side, none
# but shifts and adds (i8086/low.c, emit.c's mulsteps()); in 32 bits by another
# whose high word is 0, two 16-bit ones, else three; of two values whose high
# words are 0, one ($words, $masks; not $near, whose shift leaves 17 bits).
run_mul_const_probe() {
	ssa=$TMP/mul_const.ssa
	asm=$TMP/mul_const.asm
	cat > "$ssa" <<'SSA'
export function l $small(l %a) {
@start
	%x =l mul %a, 12
	ret %x
}
export function l $left(l %a) {
@start
	%x =l mul 12, %a
	ret %x
}
export function l $many(l %a) {
@start
	%x =l mul %a, 12345
	ret %x
}
export function w $word(w %a) {
@start
	%x =w mul %a, 80
	ret %x
}
export function l $words(w %a, w %b) {
@start
	%x =l extuw %a
	%y =l extuw %b
	%z =l mul %x, %y
	ret %z
}
export function l $masks(l %a, l %b) {
@start
	%x =l and %a, 65535
	%y =l shr %b, 16
	%z =l mul %x, %y
	ret %z
}
export function l $near(l %a, l %b) {
@start
	%x =l and %a, 65535
	%y =l shr %b, 15
	%z =l mul %x, %y
	ret %z
}
export function l $big(l %a) {
@start
	%x =l mul %a, 65548
	ret %x
}
export function l $var(l %a, l %b) {
@start
	%x =l mul %a, %b
	ret %x
}
SSA
	for m in small medium large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/mul_const.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/mul_const.err; return 1; }
		n() {	# n <fn>: its multiplies
			awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE '^[[:space:]]*i?mul '
		}
		got="$(n small) $(n left) $(n many) $(n word) $(n big) $(n var) $(n words) $(n masks) $(n near)"
		echo "$m: multiplies $got" >&2
		[ "$got" = "0 0 2 0 3 3 1 1 3" ] || { echo "want 0 0 2 0 3 3 1 1 3" >&2; return 1; }
	done
}

# Compile-time probe for a 32-bit value of which only the low word is read
# (i8086/low.c): the index of a far access is worked out in 16 bits, so its
# function has no adc, sbb, rcl or mul.  $both reads all of it, and $vol's load
# is `volatile` and stays whole.
run_low_words_probe() {
	ssa=$TMP/low_words.ssa
	asm=$TMP/low_words.asm
	cat > "$ssa" <<'SSA'
export function w $index(l %p, l %i, l %q) {
@start
	%j =l loadl %q
	%s =l add %i, %j
	%t =l sub %s, 3
	%o =l mul %t, 12
	%a =l addfo %p, %o
	%v =w loadw %a
	ret %v
}
export function l $both(l %p, l %i) {
@start
	%o =l mul %i, 12
	%a =l addfo %p, %o
	%v =w loadw %a
	%x =l extuw %v
	%y =l add %x, %o
	ret %y
}
export function w $vol(l %p) {
@start
	%v =l loadl volatile %p
	%w =w copy %v
	ret %w
}
SSA
	"$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/low_words.err \
		|| { cat $TMP/low_words.err; return 1; }
	n() {	# n <fn> <pattern>: its lines that match
		awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
	}
	w='^[[:space:]]*(adc|sbb|rcl|mul) '
	got="$(n index "$w") $(n both '^[[:space:]]*rcl ') $(n vol 'es:\[')"
	echo "high words $got" >&2
	[ "$got" = "0 3 2" ] || { echo "want 0 3 2" >&2; return 1; }
}

# Compile-time probe for a call's arguments: pushed, with SP raised over them
# first, and a word of the frame that a register holds pushed from there.  One
# word alone is stored.
run_push_args_probe() {
	ssa=$TMP/push_args.ssa
	asm=$TMP/push_args.asm
	cat > "$ssa" <<'SSA'
export function $many(l %a, l %b, w %c) {
@start
	call $f(l %b, w %c, l %a, w 7)
	ret
}
export function $one(w %c) {
@start
	call $f(w %c)
	ret
}
SSA
	"$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/push_args.err \
		|| { cat $TMP/push_args.err; return 1; }
	n() {	# n <fn> <pattern>: its lines that match
		awk -v f="_$1:" '$0==f{p=1;next} /^_[A-Za-z]/{p=0} p' "$asm" | grep -cE "$2"
	}
	a='^[[:space:]]*add sp, 12$'
	p='^[[:space:]]*push ([acd]x|word)'
	m='^[[:space:]]*mov (word )?\[bp'
	got="$(n many "$a") $(n many "$p") $(n many "$m") $(n one "$p") $(n one "$m")"
	echo "argument words $got" >&2
	[ "$got" = "1 6 0 0 1" ] || { echo "want 1 6 0 0 1" >&2; return 1; }
}

# Compile-time probe for a shift by a constant 0, which `udiv %x, 1` becomes:
# no instruction (the 8086 has no `shr ax, 0`).
run_shift_zero_probe() {
	ssa=$TMP/shift_zero.ssa
	asm=$TMP/shift_zero.asm
	cat > "$ssa" <<'SSA'
export function w $f(w %a, w %b) {
@start
	%x =w add %a, %b
	%y =w udiv %x, 1
	%z =w xor %y, %b
	ret %z
}
SSA
	"$QBE_DIR/qbe" -t i8086 -m large "$ssa" > "$asm" 2>$TMP/shift_zero.err \
		|| { cat $TMP/shift_zero.err; return 1; }
	! grep -E '^[[:space:]]*(shl|shr|sar) ' "$asm" >&2
}

# Compile-time probe for a call's 32-bit result (rega.c, pmgen): the copy that
# stores it names AX and reads DX too, so no other move may write DX before it.
# With this many 16-bit values around the call, one did.
run_call_dx_asm_probe() {
	ssa=$TMP/call_dx.ssa
	asm=$TMP/call_dx.asm
	cat > "$ssa" <<'SSA'
export function l $f(w %b, l %p0, l %p1) {
@start
	%v1 =l add %p1, 1
	%q0 =w add %b, 0
	%w1 =w copy %p0
	%w2 =w copy %p0
	%w3 =w copy %p0
	%w4 =w copy %p0
	%a3 =w add %q0, 2
	%v0 =l loadl %a3
	%x5 =l and %v0, 31
	%x5_p =w copy %x5
	%a4 =w add %b, %x5_p
	%w0 =w loadw %a4
	%i6 =w copy 2
@l6
	%c8 =w culew %w1, %w0
	jnz %c8, @yes7, @no7
@yes7
	%a9 =w add %q0, 1
	%w3 =w loadw %a9
	%v1 =l call $h(l 65537, l %v1)
	%c12 =w cnew %w4, 255
	jnz %c12, @yes11, @no11
@yes11
	storel %v1, %q0
	%w2 =w shl %w2, 7
	%n14_l =l and %v0, 31
	%n14 =w copy %n14_l
	%v1 =l sar %v1, %n14
	jmp @j11
@no11
	%t15 =l copy %v1
	%v0 =l copy %t15
	%x17 =l and %v0, 31
	%x17_p =w copy %x17
	%a16 =w add %b, %x17_p
	storeh %w0, %a16
@j11
	jmp @j7
@no7
	%x20 =l and %v0, 31
	%x20_p =w copy %x20
	%a19 =w add %b, %x20_p
	%v0 =l loadl %a19
@j7
	%v1 =l xor %v1, %v1
	%i6 =w sub %i6, 1
	jnz %i6, @l6, @x6
@x6
	%x25 =l and %v0, 31
	%x25_p =w copy %x25
	%a24 =w add %b, %x25_p
	storeh %w3, %a24
	%i26 =w copy 4
@l26
	%i26 =w sub %i26, 1
	jnz %i26, @l26, @x26
@x26
	%h =l copy 1
	%h =l xor %h, %v1
	%h =l mul %h, 31
	%z =l extuw %w4
	%h =l add %h, %z
	ret %h
}
SSA
	for nopair in "" 1; do
		env ${nopair:+QBE_NOPAIR=1} "$QBE_DIR/qbe" -t i8086 -m small "$ssa" \
			> "$asm" 2>$TMP/call_dx.err \
			|| { echo "qbe failed:"; cat $TMP/call_dx.err; return 1; }
		awk '/call _h/ { p = 1; next }
			p && /mov (dx|dl|dh),|xchg.*dx/ { exit }
			p && /, dx$/ { ok = 1; exit }
			END { exit !ok }' "$asm" || {
			echo "DX is written before the result's high word is stored" >&2
			return 1; }
	done
}

# Compile-time probe for 32-bit values in register pairs (i8086/pair.c): a
# value read through a pointer that was itself read, and a sum of two, touch no
# slot below BP; QBE_NOPAIR=1 puts them back.  Nor do a mask, a shift, a
# comparison, a product and a widened value.
run_pair_asm_probe() {
	ssa=$TMP/pair_asm.ssa
	asm=$TMP/pair_asm.asm
	cat > "$ssa" <<'SSA'
export function w $at(l %self, l %i) {
@start
	%f =l add %self, 8
	%p =l loadl %f
	%q =l add %p, %i
	%c =w loadub %q
	ret %c
}
export function l $next(l %p, l %q) {
@start
	%a =l loadl %p
	%b =l add %a, 65537
	storel %b, %p
	%c =l loadl %q
	%d =l sub %c, %b
	ret %d
}
export function l $mask(l %p, l %q) {
@start
	%a =l loadl %p
	%b =l and %a, 16711935
	%c =l shl %b, 3
	%d =l xor %c, 65536
	%e =w cultl %d, 131071
	jnz %e, @one, @two
@one
	storel %d, %q
	ret %d
@two
	%f =l mul %d, 12
	ret %f
}
export function l $widen(l %p) {
@start
	%a =w loadw %p
	%b =l extsw %a
	%c =l or %b, 256
	storel %c, %p
	%d =l shr %c, 16
	ret %d
}
SSA
	for m in compact large; do
		"$QBE_DIR/qbe" -t i8086 -m $m "$ssa" > "$asm" 2>$TMP/pair_asm.err \
			|| { echo "qbe -m $m failed:"; cat $TMP/pair_asm.err; return 1; }
		if grep '\[bp-' "$asm" | grep -v 'lea sp' >&2; then
			echo "$m: a 32-bit value is in a slot" >&2
			return 1
		fi
		QBE_NOPAIR=1 "$QBE_DIR/qbe" -t i8086 -m $m "$ssa" \
			| grep '\[bp-' | grep -qv 'lea sp' || {
			echo "$m: QBE_NOPAIR=1 changes nothing" >&2; return 1; }
	done
}

# Compile-time probe for `volatile` on file-scope GLOBALS (§3j extend phase).
# A global has no alloc, so markvol can't reach it; minic emits the QBE
# `volatile` keyword directly on the global's load/store.  Checked at MEDIUM
# (near-data: globals use loadw/storew that loadopt forwards/CSEs — the
# discriminating model).  Volatile funcs must keep every access; the
# identical-bodied non-volatile funcs must optimize.
run_volatile_global_asm_probe() {
	src="$QBE_DIR/minic/dos/examples/volatile_global_probe.c"
	ssa=$TMP/volatile_global_probe.ssa
	asm=$TMP/volatile_global_probe.asm
	"$QBE_DIR/minic/minic" -m medium < "$src" > "$ssa" 2>$TMP/volatile_global_probe.err \
		|| { echo "minic failed:"; cat $TMP/volatile_global_probe.err; return 1; }
	"$QBE_DIR/qbe" -t i8086 -m medium "$ssa" > "$asm" 2>$TMP/volatile_global_probe.err \
		|| { echo "qbe failed:"; cat $TMP/volatile_global_probe.err; return 1; }
	fnops() {
		awk -v fn="^_$1:" '$0~fn{p=1;next} /^_[A-Za-z]/{p=0} /^\.section/{p=0} p' "$asm" | grep -c 'word \['
	}
	# vg_load=2 loads, vg_fwd=store+reload(2), evg_load=2 loads -> 6 word ops.
	volsum=$(( $(fnops vg_load) + $(fnops vg_fwd) + $(fnops evg_load) ))
	# each non-volatile folds (CSE'd load / forwarded store) to 1 word op -> 3.
	nonvolsum=$(( $(fnops ng_load) + $(fnops ng_fwd) + $(fnops eng_load) ))
	if [ "$volsum" -lt 6 ]; then
		echo "volatile globals kept only $volsum mem ops (want >=6) — volatile not honored" >&2
		return 1
	fi
	if [ "$nonvolsum" -ne 3 ]; then
		echo "non-volatile globals kept $nonvolsum mem ops (want 3: each should fold)" >&2
		return 1
	fi
	echo "volatile globals=$volsum mem ops (kept), non-volatile=$nonvolsum (folded)" >&2
}

# Compile-time probe for POINTER-TO-VOLATILE / MMIO (`volatile T *p`), the
# §3l extend phase.  The qualifier rides on the POINTEE (a QVOLATILE bit in
# the pointer type, recovered by DREF), so the deref `*p` gets the QBE
# `volatile` keyword while p itself stays a plain pointer.  Checked at MEDIUM
# (near deref via loadw/storew that loadopt forwards/CSEs — the discriminating
# model).  Each volatile fn must keep STRICTLY MORE memory ops than its
# identical-bodied plain twin.
run_volatile_ptr_asm_probe() {
	src="$QBE_DIR/minic/dos/examples/volatile_ptr_probe.c"
	ssa=$TMP/volatile_ptr_probe.ssa
	asm=$TMP/volatile_ptr_probe.asm
	"$QBE_DIR/minic/minic" -m medium < "$src" > "$ssa" 2>$TMP/volatile_ptr_probe.err \
		|| { echo "minic failed:"; cat $TMP/volatile_ptr_probe.err; return 1; }
	"$QBE_DIR/qbe" -t i8086 -m medium "$ssa" > "$asm" 2>$TMP/volatile_ptr_probe.err \
		|| { echo "qbe failed:"; cat $TMP/volatile_ptr_probe.err; return 1; }
	fnops() {
		awk -v fn="^_$1:" '$0~fn{p=1;next} /^_[A-Za-z]/{p=0} /^\.section/{p=0} p' "$asm" | grep -c 'word \['
	}
	vread=$(fnops vp_read); nread=$(fnops np_read)
	vfwd=$(fnops vp_fwd);   nfwd=$(fnops np_fwd)
	if [ "$vread" -le "$nread" ]; then
		echo "vp_read kept $vread mem ops, np_read $nread (want vp_read>np_read: CSE prevented) — pointee volatile not honored" >&2
		return 1
	fi
	if [ "$vfwd" -le "$nfwd" ]; then
		echo "vp_fwd kept $vfwd mem ops, np_fwd $nfwd (want vp_fwd>np_fwd: forward prevented) — pointee volatile not honored" >&2
		return 1
	fi
	echo "vp_read=$vread/np_read=$nread, vp_fwd=$vfwd/np_fwd=$nfwd (volatile deref kept, plain folded)" >&2
}

# §volatile-struct: C `volatile` on struct members + a whole volatile
# aggregate reached through a pointer (`volatile struct S *p; p->m`).  Like
# run_volatile_ptr_asm_probe, the discrimination is asm-only and MEDIUM-only
# (a near member access uses loadw/storew that loadopt forwards/CSEs; far goes
# through loadfw/storefw which loadopt leaves alone, so volatile is honored
# there regardless).  Each volatile fn MUST keep strictly more word-mem ops
# than its identical-bodied plain twin.
run_volatile_struct_asm_probe() {
	src="$QBE_DIR/minic/dos/examples/volatile_struct_probe.c"
	ssa=$TMP/volatile_struct_probe.ssa
	asm=$TMP/volatile_struct_probe.asm
	"$QBE_DIR/minic/minic" -m medium < "$src" > "$ssa" 2>$TMP/volatile_struct_probe.err \
		|| { echo "minic failed:"; cat $TMP/volatile_struct_probe.err; return 1; }
	"$QBE_DIR/qbe" -t i8086 -m medium "$ssa" > "$asm" 2>$TMP/volatile_struct_probe.err \
		|| { echo "qbe failed:"; cat $TMP/volatile_struct_probe.err; return 1; }
	fnops() {
		awk -v fn="^_$1:" '$0~fn{p=1;next} /^_[A-Za-z]/{p=0} /^\.section/{p=0} p' "$asm" | grep -c 'word \['
	}
	# Case 1: volatile member.  Case 2: whole volatile aggregate via pointer.
	for pair in vm_read:nm_read vm_fwd:nm_fwd vs_read:ns_read vs_fwd:ns_fwd; do
		v="${pair%%:*}"; n="${pair##*:}"
		vc=$(fnops "$v"); nc=$(fnops "$n")
		if [ "$vc" -le "$nc" ]; then
			echo "$v kept $vc mem ops, $n $nc (want $v>$n) — member volatile not honored" >&2
			return 1
		fi
	done
	echo "volatile struct members + aggregate-via-ptr kept; plain twins folded" >&2
}

# §volatile-direct: C `volatile` on a DIRECT (non-pointer) `volatile struct S s`
# object accessed at an OFFSET>0 member (§3m limitation (a)).  Before the fix a
# directly-declared volatile aggregate honored volatile only for its offset-0
# member; an offset>0 member became a computed `$s+off` address whose load/store
# carried no volatile keyword and was CSE'd / store-forwarded.  Same asm-only,
# MEDIUM-only discrimination as the other volatile probes.  The GLOBAL pairs
# (vg_read/vg_fwd) are the bug-loud guards (fold to match plain pre-fix); the
# local pair adds coverage of a direct volatile LOCAL struct.
run_volatile_direct_asm_probe() {
	src="$QBE_DIR/minic/dos/examples/volatile_direct_probe.c"
	ssa=$TMP/volatile_direct_probe.ssa
	asm=$TMP/volatile_direct_probe.asm
	"$QBE_DIR/minic/minic" -m medium < "$src" > "$ssa" 2>$TMP/volatile_direct_probe.err \
		|| { echo "minic failed:"; cat $TMP/volatile_direct_probe.err; return 1; }
	"$QBE_DIR/qbe" -t i8086 -m medium "$ssa" > "$asm" 2>$TMP/volatile_direct_probe.err \
		|| { echo "qbe failed:"; cat $TMP/volatile_direct_probe.err; return 1; }
	fnops() {
		awk -v fn="^_$1:" '$0~fn{p=1;next} /^_[A-Za-z]/{p=0} /^\.section/{p=0} p' "$asm" | grep -c 'word \['
	}
	for pair in vg_read:ng_read vg_fwd:ng_fwd vl_read:nl_read; do
		v="${pair%%:*}"; n="${pair##*:}"
		vc=$(fnops "$v"); nc=$(fnops "$n")
		if [ "$vc" -le "$nc" ]; then
			echo "$v kept $vc mem ops, $n $nc (want $v>$n) — direct-struct member volatile not honored" >&2
			return 1
		fi
	done
	echo "direct volatile struct offset>0 members kept; plain twins folded" >&2
}

# §volatile-copy: C `volatile` on a struct-to-struct COPY `*d = *s` / `d = s`
# (§3m limitation (b)).  Before the fix emit_struct_copy emitted plain
# loadw/storew regardless of either operand's volatility, so a volatile struct
# copy (e.g. MMIO register-block snapshot/program) was treated as ordinary
# memory.  Unlike the scalar volatile probes this checks the IR, not an asm
# op-count: QBE does not fold a multi-word aggregate copy (no CSE / dead-store
# across the copy's own stores), so there is no asm fold to prevent — the fix
# lives in minic's emit_struct_copy and is bug-loud at the .ssa level (pre-fix:
# no `volatile` keyword on the copy; post-fix: present on the right side).
# SRC volatile -> volatile LOADS; DST volatile -> volatile STORES.  Checked
# under MEDIUM (near loadw/storew); far-data rides the same keyword on
# loadfw/storefw.
run_volatile_copy_asm_probe() {
	src="$QBE_DIR/minic/dos/examples/volatile_copy_probe.c"
	ssa=$TMP/volatile_copy_probe.ssa
	asm=$TMP/volatile_copy_probe.asm
	"$QBE_DIR/minic/minic" -m medium < "$src" > "$ssa" 2>$TMP/volatile_copy_probe.err \
		|| { echo "minic failed:"; cat $TMP/volatile_copy_probe.err; return 1; }
	# qbe must still accept + lower the volatile copy (no crash, no reorder).
	"$QBE_DIR/qbe" -t i8086 -m medium "$ssa" > "$asm" 2>$TMP/volatile_copy_probe.err \
		|| { echo "qbe failed:"; cat $TMP/volatile_copy_probe.err; return 1; }
	# Extract a function body from the .ssa by name (literal "$NAME(" match).
	fnbody() {
		awk -v fn="\$$1(" 'index($0,fn){p=1} p{print} p&&/^}/{exit}' "$ssa"
	}
	# Count `volatile` keywords on load vs store lines within a function body.
	vload()  { fnbody "$1" | grep -E 'load[a-z]* volatile' | wc -l | tr -d ' '; }
	vstore() { fnbody "$1" | grep -E 'store[a-z]* volatile' | wc -l | tr -d ' '; }
	vall()   { fnbody "$1" | grep -c 'volatile'; }
	# Volatile-SOURCE copies: loads volatile, stores plain.
	for f in vcsrc vpcopy_src; do
		if [ "$(vload "$f")" -lt 1 ] || [ "$(vstore "$f")" -ne 0 ]; then
			echo "$f: want volatile LOADS only, got loads=$(vload "$f") stores=$(vstore "$f")" >&2
			return 1
		fi
	done
	# Volatile-DEST copies: stores volatile, loads plain.
	for f in vcdst vpcopy_dst; do
		if [ "$(vstore "$f")" -lt 1 ] || [ "$(vload "$f")" -ne 0 ]; then
			echo "$f: want volatile STORES only, got loads=$(vload "$f") stores=$(vstore "$f")" >&2
			return 1
		fi
	done
	# Plain twins: NO volatile keyword anywhere in the copy.
	for f in ncsrc ncdst; do
		if [ "$(vall "$f")" -ne 0 ]; then
			echo "$f: plain copy unexpectedly carries volatile ($(vall "$f"))" >&2
			return 1
		fi
	done
	echo "volatile struct copy honors src->loads / dst->stores; plain twins clean" >&2
}

# Same as build_runtime_probe but for .COM via tools/build-com-test.sh.
build_com_runtime_probe() {
	src="$1"
	model="$2"
	"$QBE_DIR/tools/build-com-test.sh" --model="$model" "$QBE_DIR/$src" >/dev/null
}

# Ensure qbe/minic are built before anything else.
run "build qbe + minic" \
	make -C "$QBE_DIR" -s qbe minic/minic

for entry in "${SMOKE_TESTS[@]}"; do
	src="${entry%%:*}"
	limit="${entry##*:}"
	run ".COM smoke ($src, <= ${limit}B)" \
		"$QBE_DIR/tools/build-com-test.sh" \
		"$QBE_DIR/minic/dos/tests/$src" \
		"$limit"
done

for entry in "${COM_RUNTIME_TESTS[@]}"; do
	src="${entry%%:*}"
	rest="${entry#*:}"
	golden="${rest%%:*}"
	model="${rest##*:}"
	base="$(basename "$src" .c)"
	if prep "$model runtime ($base)" build_com_runtime_probe "$src" "$model"; then
		stage_runtime_case "$model runtime ($base)" \
			"$QBE_DIR/build/com-test/$base/$base.com" "$QBE_DIR/$golden"
	fi
done

for entry in "${RUNTIME_TESTS[@]}"; do
	src="${entry%%:*}"
	rest="${entry#*:}"
	golden="${rest%%:*}"
	model="${rest##*:}"
	base="$(basename "$src" .c)"
	if prep "$model runtime ($base)" build_runtime_probe "$src" "$model"; then
		args=""
		case "$base" in ck_start_probe) args='--safe -l "a b" c\"d\" x""y' ;; esac
		stage_runtime_case "$model runtime ($base)" \
			"$QBE_DIR/build/examples/$base/$base.exe" "$QBE_DIR/$golden" \
			"" "" "$args"
	fi
done

# OMF target-frame fixups into grouped near data: needs two translation
# units (the referenced _BSS globals in one object, the data guard that old
# BSS-relative fixups corrupt in another) — a shape the single-source
# runtime table cannot express.
if prep "medium runtime (grouped_bss_probe)" \
	"$QBE_DIR/tools/build-example.sh" --model=medium \
	"$QBE_DIR/minic/dos/examples/grouped_bss_probe.c" \
	"$QBE_DIR/minic/dos/examples/grouped_bss_def.c"; then
	stage_runtime_case "medium runtime (grouped_bss_probe)" \
		"$QBE_DIR/build/examples/grouped_bss_probe/grouped_bss_probe.exe" \
		"$QBE_DIR/minic/dos/tests/grouped_bss_probe.golden.txt"
fi

# C internal linkage of file-scope DATA (§6b): two TUs each define
# `static int dir_table` (different values) plus a same-named block static
# behind a same-named static fn; one ordinary global crosses TUs via extern.
# Pre-fix the link died on a duplicate public (`_dir_table`) because
# asm_to_omf auto-promoted data labels.
for model in small medium; do
	if prep "$model runtime (static_data_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" \
		"$QBE_DIR/minic/dos/examples/static_data_probe.c" \
		"$QBE_DIR/minic/dos/examples/static_data_def.c"; then
		stage_runtime_case "$model runtime (static_data_probe)" \
			"$QBE_DIR/build/examples/static_data_probe/static_data_probe.exe" \
			"$QBE_DIR/minic/dos/tests/static_data_probe.golden.txt"
	fi
done

for t in "${NEWLIBC_TESTS[@]}"; do
	if prep "newlibc small ($t)" build_newlibc_test "$t"; then
		stage_runtime_case "newlibc small ($t)" \
			"$QBE_DIR/build/newlibc-tests/$t/$t.exe" \
			"$QBE_DIR/minic/dos/tests/newlibc_$t.golden.txt"
	fi
done

# §7n/§7o (Phase-6 libstub retirement): the SAME small NEWLIBC_TESTS, built
# libstub-free.  build-newlibc-test.sh --no-libstub links NO libstub at all —
# the str/mem/malloc libc fill comes from minic-compiled minic/dos/newlibc/
# dos_libc.c, the int86 DOS primitives from minic/dos/dos_syscall.asm, the
# _qbe_* compiler runtime from minic/dos/qbe_rt.asm, and (when malloc is
# reached) the BSS heap from minic/dos/heap.asm (standalone verbatim copies +
# our own libc; libstub.asm is untouched).  §7n proved the architecture on
# snprintf_test; §7o widened it to the full FAT/VFS/ramfs/stdio/block set,
# proving the 6-function dos_libc covers the whole portable subset.  Diffing
# each against the SAME golden as its libstub build proves the libstub-free
# runtime is output-equivalent.  Bug-loud: a missing runtime symbol fails the
# link; a wrong _qbe_* conversion or libc fn diffs the golden.  (Runs after the
# libstub loop above, overwriting the same .exe paths — stage_runtime_case
# copies each exe at stage time, so the overwrite is safe.)
for t in "${NEWLIBC_TESTS[@]}"; do
	if prep "newlibc libstub-free ($t)" build_newlibc_test "$t" --no-libstub; then
		stage_runtime_case "newlibc libstub-free ($t)" \
			"$QBE_DIR/build/newlibc-tests/$t/$t.exe" \
			"$QBE_DIR/minic/dos/tests/newlibc_$t.golden.txt"
	fi
done

# §7o: malloc / free + a real BSS heap, the capability newlibc itself lacks
# (phase-3 links newlib's libc.a for it).  malloc_probe (minic/dos/newlibc/,
# a qbe-local probe, not an upstream newlibc test) exercises the whole heap
# chain libstub-free: dos_libc.c malloc/free -> newlibc's _sbrk
# (libgloss/syscalls.c) -> the __heap_start/__heap_end BSS heap in
# minic/dos/heap.asm.  Bug-loud (no-clobber overlap, free-list reuse keeps
# live blocks intact, heap exhaustion returns NULL via _sbrk's __heap_end
# bound).  No libstub-linked counterpart — this is a new capability.
if prep "newlibc libstub-free (malloc_probe)" \
	build_newlibc_test malloc_probe --no-libstub; then
	stage_runtime_case "newlibc libstub-free (malloc_probe)" \
		"$QBE_DIR/build/newlibc-tests/malloc_probe/malloc_probe.exe" \
		"$QBE_DIR/minic/dos/tests/malloc_probe.golden.txt"
fi

# §8y: the phase-1 Victor DOS hardware probes (newlibc dos_tests/) — the §8w
# Watcom-_asm{} ports now made RUNNABLE.  The v9k_hardware.h #pragma aux helper
# intrinsics (register reads / set_es / far MMIO / delay) got __MINIC__ Intel
# inline-asm + MK_FP-far definitions (was extern-only, undefined at link), so
# the tests now LINK and run, not just compile.  build-newlibc-test.sh resolves
# a dos_tests/ name and passes -D__MINIC__ to the test TU.
#
# Only test_memory_layout is DOSBox-portable: it validates DOS PSP / segment
# regs / stack / heap / INT 0x12 conventional memory (all real DOS), and its
# one Victor-specific check (font RAM at 0:0C00, test 7) degrades to a WARNING
# off-Victor, never a failure — all tests PASS under DOSBox.  The six hardware
# tests (es_preservation / integration / serial / display / timer / keyboard)
# poke Victor MMIO (CRTC / 7201 / VIA) that DOSBox lacks — they hang or diverge
# there — and belong on MAME victor9k (run-victor-sasi.sh), a separate on-target
# gate.  Built --no-libstub (the §7w real-program default; supplies the
# __heap_start the test reads for heap-start).  The address/segment lines move
# with the code's size, so mask_layout masks them; the PASS verdicts and the
# other values are compared as printed.
if prep "dos_test (test_memory_layout)" \
	build_newlibc_test test_memory_layout --no-libstub; then
	stage_runtime_case "dos_test (test_memory_layout)" \
		"$QBE_DIR/build/newlibc-tests/test_memory_layout/test_memory_layout.exe" \
		"$QBE_DIR/minic/dos/tests/dos_test_memory_layout.golden.txt" \
		"" mask_layout
fi

# §6n: the keyboard-input tests — getchar/fgets (stdin_test) and scanf
# (scanf_test) read DOS handle 0 via INT 21h AH=3Fh through newlibc's
# /dev/console.  A DOS stdin redirect (`< IN.TXT`, the run-dos-batch.sh 3rd
# manifest field via stage_runtime_case's 4th arg) feeds the input
# deterministically — no echo, unlike the cooked CON device on real
# hardware.  Both build small-model (portable stdio, no fat_write bulk).
# §6t: read_test joins them — the raw read(0,&ch,1)/read(0,line,N) layer
# DIRECTLY (vs getchar/fgets/scanf), same _read(0,...)->AH=3Fh path, same
# small model.  Its input has no Backspace byte (the DOS redirect is raw,
# no rubout); the bare-metal battery run exercises the cooked-console edit.
for t in stdin_test scanf_test read_test; do
	if prep "newlibc small ($t)" build_newlibc_test "$t"; then
		stage_runtime_case "newlibc small ($t)" \
			"$QBE_DIR/build/newlibc-tests/$t/$t.exe" \
			"$QBE_DIR/minic/dos/tests/newlibc_$t.golden.txt" \
			"$QBE_DIR/minic/dos/tests/newlibc_$t.stdin.txt"
	fi
done

# §6k: the upstream FAT WRITE test runs MEDIUM, not small.  fat_write.c
# (~18KB) on top of the FAT/VFS/stdio stack overflows the small model's
# single-_TEXT 64KB code ceiling; medium splits code across far CS
# segments (near data stays in one DGROUP).  Exercises vfs_mount_fat_rw +
# create/write/append/truncate/unlink/mkdir/rmdir/rename over a RAM disk.
# Smaller stack: the test's ramdisk media[] crowds the near-data DGROUP.
if prep "newlibc medium (fat_write_test)" \
	build_newlibc_test fat_write_test --model=medium --stack-size=5120; then
	stage_runtime_case "newlibc medium (fat_write_test)" \
		"$QBE_DIR/build/newlibc-tests/fat_write_test/fat_write_test.exe" \
		"$QBE_DIR/minic/dos/tests/newlibc_fat_write_test.golden.txt"
fi

# §6m: a second medium FAT-write gate, exercising the fat_write.c primitives
# DIRECTLY (no vfs_mount) on hand-built RAM volumes: FAT16 entry write/read +
# both-FAT mirroring + cluster-chain alloc/free + create/write/truncate/
# unlink/mkdir/rename + ENOSPC, and FAT12 entries straddling a FAT sector
# boundary (both parities).  Same small-model 64KB ceiling → medium.
if prep "newlibc medium (fat_write_unit_test)" \
	build_newlibc_test fat_write_unit_test --model=medium --stack-size=5120; then
	stage_runtime_case "newlibc medium (fat_write_unit_test)" \
		"$QBE_DIR/build/newlibc-tests/fat_write_unit_test/fat_write_unit_test.exe" \
		"$QBE_DIR/minic/dos/tests/newlibc_fat_write_unit_test.golden.txt"
fi

# §7p (Phase-6 libstub retirement, MEDIUM widening): the two MEDIUM FAT-write
# tests, built libstub-free.  The small --no-libstub path (§7n/§7o) assembles
# qbe_rt.asm/dos_syscall.asm raw in near form; medium far-calls them, so
# tools/near_to_far_rt.py rewrites both to the far-call ABI (ret->retf,
# [bp+N]->[bp+N+2], unique far-code segment) before nasm.  Each diffs the SAME
# golden as its libstub build — proving the libstub-free runtime works under
# far code.  Run AFTER the libstub builds (overwrites the same .exe path; safe
# because stage_runtime_case cp's the exe at stage time).
for t in fat_write_test fat_write_unit_test; do
	if prep "newlibc medium libstub-free ($t)" \
		build_newlibc_test "$t" --model=medium --stack-size=5120 --no-libstub; then
		stage_runtime_case "newlibc medium libstub-free ($t)" \
			"$QBE_DIR/build/newlibc-tests/$t/$t.exe" \
			"$QBE_DIR/minic/dos/tests/newlibc_$t.golden.txt"
	fi
done

# §7q (Phase-6 libstub retirement, the ordinary build-example path): a NORMAL
# (non-newlibc) minic program — its own main(), compiled in the build-example
# regime against minic/include/ headers, the path stevie and plain examples
# take — built libstub-free.  §7n/§7o/§7p retired libstub for the newlibc test
# tree (built by build-newlibc-test.sh against newlibc's own shiminc headers);
# this proves a normally-built program links the same way: printf/puts/malloc
# resolve to newlibc's portable stdio (printf -> _write -> VFS -> dos_shim
# INT 21h) + the minic-compiled dos_libc.c fill + the qbe_rt/dos_syscall/heap
# runtime, NOT libstub_to_exe.py's python printf engine.  build-example.sh
# --no-libstub renames the program's main (so dos_shim's main runs vfs_init()
# first) and links the newlibc stack instead of libstub.  Each model is gated
# BOTH ways: the libstub build (libstub's python printf) is the equivalence
# anchor, the libstub-free build diffs the SAME golden — bug-loud, a divergent
# _qbe_*/printf conversion reds only the libstub-free entry, an unresolved libc
# symbol fails its link.  small (near runtime) + medium (near_to_far_rt.py far
# ABI for qbe_rt/dos_syscall, same as §7p).
nl_probe="$QBE_DIR/minic/dos/examples/printf_nolibstub_probe.c"
nl_probe_exe="$QBE_DIR/build/examples/printf_nolibstub_probe/printf_nolibstub_probe.exe"
nl_probe_golden="$QBE_DIR/minic/dos/tests/printf_nolibstub_probe.golden.txt"
# §7t widened the libstub-free path to the far-DATA models compact + large
# (far code + far data: _far_int86/intdos/segread far-pointer wrappers
# dos_syscall_far_data.asm + the _far_X stdlib name bridges far_stdlib_bridge.asm).
# §7u added huge (the MHuge _sbrk pointer relational compare now routes through
# _qbe_huge_cmp — see minic.y / build-example.sh), so the malloc round-trip in
# this probe works libstub-free under huge too.
# §7w made libstub-free build-example.sh's DEFAULT, so the unflagged build IS
# the libstub-free path; --libstub is the explicit equivalence anchor (libstub's
# python printf), kept reachable to cross-check the shared golden during the
# transition.  Both diff the SAME golden — bug-loud either way.
for model in small medium compact large huge; do
	if prep "$model libstub anchor (printf_nolibstub_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" --libstub "$nl_probe"; then
		stage_runtime_case "$model libstub anchor (printf_nolibstub_probe)" \
			"$nl_probe_exe" "$nl_probe_golden"
	fi
	if prep "$model libstub-free (printf_nolibstub_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" "$nl_probe"; then
		stage_runtime_case "$model libstub-free (printf_nolibstub_probe)" \
			"$nl_probe_exe" "$nl_probe_golden"
	fi
done

# §7r (Phase-6 libstub retirement, the stevie libc surface): the wider
# str/ctype/stdlib fill a normal minic program (stevie) needs beyond §7q's
# printf/malloc — strncmp/strchr/strrchr/strcat/strncpy, the ctype family,
# and system/exit.  dos_libc.c implements the real ones and matches libstub's
# system stub.  atoi/getenv/signal are real only there: see stdlib_probe.  Same 4-way gate as the printf probe: small + medium ×
# {libstub anchor (libstub's own str/ctype/atoi/...), libstub-free (dos_libc.c
# fill)}, all diffing ONE golden — bug-loud: a wrong range, a non-matching
# stub, or a missing libc symbol (fails the link) all diff the golden.  getc
# is deliberately NOT probed (the .EXE libstub gives it a real blocking stdin
# read; dos_libc.c matches by delegating to fgetc, gated by the FAT/VFS tests).
lc_probe="$QBE_DIR/minic/dos/examples/dos_libc_probe.c"
lc_probe_exe="$QBE_DIR/build/examples/dos_libc_probe/dos_libc_probe.exe"
lc_probe_golden="$QBE_DIR/minic/dos/tests/dos_libc_probe.golden.txt"
for model in small medium compact large huge; do  # 7t: far-DATA; 7u: +huge; 7w: --libstub anchor
	if prep "$model libstub anchor (dos_libc_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" --libstub "$lc_probe"; then
		stage_runtime_case "$model libstub anchor (dos_libc_probe)" \
			"$lc_probe_exe" "$lc_probe_golden"
	fi
	if prep "$model libstub-free (dos_libc_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" "$lc_probe"; then
		stage_runtime_case "$model libstub-free (dos_libc_probe)" \
			"$lc_probe_exe" "$lc_probe_golden"
	fi
done

# §7s (Phase-6 libstub retirement, real DOS file I/O): a normal minic program's
# fopen/getc/fputs route through newlibc stdio -> _read/_write -> vfs_*, and the
# bare-metal vfs.c (FAT-on-disk) has no backend for a plain DOS path — so
# libstub-free stevie could not load/save files (§7r left this; the user hit
# "New File" on load and "Can't open file for writing!" on save).  dos_vfs.c
# replaces vfs.c on the --no-libstub build-example/build-stevie path with a DOS
# INT 21h file backend (fd = DOS handle; 0/1/2 are CON, files get >=5).  This
# probe round-trips a real DOS file (fopen w + fputs/fputc, fclose, fopen r +
# getc to EOF, remove, reopen).  Same 4-way gate: small + medium x {libstub
# anchor (libstub's own INT 21h fopen/getc), libstub-free (dos_vfs.c)} against
# ONE golden — both do real INT 21h file I/O so the bytes match; bug-loud, a
# broken open/read/write diffs the golden, an unresolved vfs_* fails the link.
df_probe="$QBE_DIR/minic/dos/examples/dos_file_probe.c"
df_probe_exe="$QBE_DIR/build/examples/dos_file_probe/dos_file_probe.exe"
df_probe_golden="$QBE_DIR/minic/dos/tests/dos_file_probe.golden.txt"
for model in small medium compact large huge; do  # 7t: far-DATA; 7u: +huge; 7w: --libstub anchor
	if prep "$model libstub anchor (dos_file_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" --libstub "$df_probe"; then
		stage_runtime_case "$model libstub anchor (dos_file_probe)" \
			"$df_probe_exe" "$df_probe_golden"
	fi
	if prep "$model libstub-free (dos_file_probe)" \
		"$QBE_DIR/tools/build-example.sh" --model="$model" "$df_probe"; then
		stage_runtime_case "$model libstub-free (dos_file_probe)" \
			"$df_probe_exe" "$df_probe_golden"
	fi
done

# One DOSBox boot for everything staged above.
flush_runtime_batch

run "volatile asm (named local)" \
	run_volatile_asm_probe

run "volatile asm (named global)" \
	run_volatile_global_asm_probe

run "volatile asm (pointer-to-volatile)" \
	run_volatile_ptr_asm_probe

run "volatile asm (struct members + aggregate)" \
	run_volatile_struct_asm_probe

run "volatile asm (direct struct offset>0)" \
	run_volatile_direct_asm_probe

run "volatile asm (struct copy)" \
	run_volatile_copy_asm_probe

run "qbe -a 2 (alloc4 2-aligned, alloc8 rounded)" \
	run_alloc4_align2_probe

run "register saves (live ones only)" \
	run_live_saves_probe

run "prologue (saves what the body names)" \
	run_prologue_probe

run "a load after inline asm" \
	run_asm_load_probe

run "a load only a rare path needs" \
	run_cold_load_probe

run "held values (a pointer loaded once)" \
	run_held_probe

run "halves (bytes compared as bytes)" \
	run_halves_probe

run "far accesses (ES scratch, a free base)" \
	run_far_access_probe

run "loads and stores at a fixed address" \
	run_fixed_addr_probe

run "a w constant wider than 16 bits" \
	run_wconst_asm_probe

run "far accesses (p + n in the operand)" \
	run_far_offset_probe

run "far accesses (an index added to the base)" \
	run_far_index_probe

run "far accesses (constant steps by addfo)" \
	run_far_steps_probe

run "an environment in DX:AX" \
	run_env_probe

run "far accesses (the sum made at each use)" \
	run_far_sink_probe

run "lengths of 16 bits (range.c, low.c, sink.c)" \
	run_lengths_probe

run "counting loops (i < n is i != n)" \
	run_count_probe

run "comparisons (the jump reads their flags)" \
	run_cmp_flags_probe

run "phis (in their argument's slot)" \
	run_phi_slot_probe

run "32-bit adds (in their operand's slot)" \
	run_add_inplace_probe

run "32-bit multiplies (by a constant)" \
	run_mul_const_probe

run "low words (16 bits where no more is read)" \
	run_low_words_probe

run "a call's arguments (pushed)" \
	run_push_args_probe

run "shift by 0 (no instruction)" \
	run_shift_zero_probe

run "a call's 32-bit result (DX read before it is written)" \
	run_call_dx_asm_probe
run "32-bit values (in register pairs)" \
	run_pair_asm_probe

run "stevie.exe size (<= ${STEVIE_BUDGET}B)" \
	run_stevie_size "$STEVIE_BUDGET"

echo
echo "$pass $fail $skip" > "$TMP/counts"
total=$((pass + fail))
if [ "$fail" -eq 0 ]; then
	if [ "$skip" -gt 0 ]; then
		echo "DOS pipeline: $pass/$total ok ($skip skipped)"
	else
		echo "DOS pipeline: $pass/$total ok"
	fi
	exit 0
else
	echo "DOS pipeline: $fail of $total tests FAILED ($skip skipped)"
	exit 1
fi

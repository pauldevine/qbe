/*
 * fold_w16_probe.c -- QBE's constant folder must fold an i8086 `w` op at
 * 16 bits.  `w` is 16 bits on this target, but fold.c folded it at 32
 * (amd64's word), so a constant that a 16-bit register holds as a
 * negative number (0xFC00 = -1024) stayed positive when it was sign-
 * extended to `long` (extsw), compared signed, divided or shifted.  The
 * machine computes each at 16 bits, so a folded program and an unfolded
 * one disagreed.  Found by rustc_codegen_qbe: libcore's grisu
 * cached_power divided by a folded `1039 - (-1087)` that came out as
 * -63410 instead of 2126.
 *
 * Each case starts from unsigned constants converted to int, so after
 * mem2reg the folder sees `w` constants with bit 15 set.  Bug-loud: the
 * 32-bit fold printed "ext 64512 lt 0 div -1 sar 16383 ge 1" and
 * "wrap 4464 -50000 60000".
 *
 * `ext` widens a FOLDED value (0xFBFF + 1): extsw of a bare literal keeps
 * the 32-bit fold, because minic types a hex literal up to 0xFFFF as int
 * and relies on `extsw 52429` staying 52429 (see fold.c's Oextsw).
 */
#include <stdio.h>

int main(void)
{
	unsigned int u;
	unsigned int v;
	int s;
	int t;
	long l;

	u = 0xFBFF;
	s = (int)(u + 1);      /* -1024 */
	l = s;                 /* extsw: -1024 */
	v = 0xFFFE;
	t = (int)v;            /* -2 */
	printf("ext %ld lt %d div %d sar %d ge %d\n",
	       l, s < 0, t / 2, t >> 2, (u + u + 2) >= 0xF800u);
	u = 40000;
	v = 30000;
	s = (int)(u + v);      /* 70000 mod 2^16 = 4464 */
	l = (long)(int)(u - v - v - v); /* 40000 - 90000 = -50000 mod 2^16 = 15536 */
	printf("wrap %d %ld %ld\n", s, l, (long)(int)(v + v));
	return 0;
}

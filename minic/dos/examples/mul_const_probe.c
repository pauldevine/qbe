/*
 * mul_const_probe.c - 32-bit multiplies by constants (i8086/emit.c, Omul):
 * with a high word of 0, with a low word of 0, with both, on either side,
 * and with 16-bit values in registers across them.
 *
 * The golden is the host compiler's: cc -DHOST.
 */

#include <stdio.h>

#ifdef HOST
typedef unsigned int UL;
typedef short W;
#else
typedef unsigned long UL;
typedef int W;
#endif

static void
show(char *s, UL v)
{
	printf("%s %04x%04x\n", s, (unsigned)(v >> 16) & 0xffff,
		(unsigned)v & 0xffff);
}

static UL m0(UL a) { return a * 0x1; }
static UL m1(UL a) { return a * 0x3; }
static UL m2(UL a) { return a * 0xc; }
static UL m3(UL a) { return a * 0xffff; }
static UL m4(UL a) { return a * 0x10000; }
static UL m5(UL a) { return a * 0x10001; }
static UL m6(UL a) { return a * 0x1000c; }
static UL m7(UL a) { return a * 0x7fffffff; }
static UL m8(UL a) { return a * 0x80000000; }
static UL m9(UL a) { return a * 0xffffffff; }
static UL m10(UL a) { return a * 0xfffffff4; }
static UL left(UL a) { return 0xc * a; }
static UL var(UL a, UL b) { return a * b; }

/* 16-bit values in registers across the multiplies */
static UL
busy(UL a, W p, W q, W n)
{
	W r, s, t;
	r = p + 1;
	s = q + 2;
	t = p ^ q;
	while (n > 0) {
		a = a * 12 + 5;
		r = r + s;
		s = s ^ t;
		a = a * 0x10003;
		t = t + r;
		n = n - 1;
	}
	return a + (UL)((r ^ s ^ t) & 0x7fff);
}

int
main(void)
{
	static UL v[7];
	W i;
	v[0] = 0; v[1] = 1; v[2] = 0xffff; v[3] = 0x10000;
	v[4] = 0x12345678; v[5] = 0x80000001; v[6] = 0xffffffff;
	for (i = 0; i < 7; i++) {
		printf("%d\n", i);
		show("m0", m0(v[i]));
		show("m1", m1(v[i]));
		show("m2", m2(v[i]));
		show("m3", m3(v[i]));
		show("m4", m4(v[i]));
		show("m5", m5(v[i]));
		show("m6", m6(v[i]));
		show("m7", m7(v[i]));
		show("m8", m8(v[i]));
		show("m9", m9(v[i]));
		show("m10", m10(v[i]));
		show("left", left(v[i]));
		show("var", var(v[i], v[6 - i] + 3));
		show("busy", busy(v[i], i, 5 - i, i + 3));
	}
	return 0;
}

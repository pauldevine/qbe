/*
 * add_inplace_probe.c - 32-bit loop variables added to and subtracted from
 * where they are (i8086/emit.c, emitinplace).
 *
 * The carry and the borrow must cross from the low word to the high one, a
 * low word of 0 must leave the low word and still change the high one, and
 * the register another variable's words go through must be free.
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

static W buf[40];

static void
show(char *s, UL v)
{
	printf("%s %04x%04x\n", s, (unsigned)(v >> 16) & 0xffff,
		(unsigned)v & 0xffff);
}

static UL up1(UL v, W n) { while (n > 0) { v = v + 1; n = n - 1; } return v; }
static UL upl(UL v, W n) { while (n > 0) { v = v + 0xffff; n = n - 1; } return v; }
static UL uph(UL v, W n) { while (n > 0) { v = v + 0x30000; n = n - 1; } return v; }
static UL upb(UL v, W n) { while (n > 0) { v = 0x18001 + v; n = n - 1; } return v; }
static UL dn1(UL v, W n) { while (n > 0) { v = v - 1; n = n - 1; } return v; }
static UL dnl(UL v, W n) { while (n > 0) { v = v - 0xffff; n = n - 1; } return v; }
static UL dnh(UL v, W n) { while (n > 0) { v = v - 0x30000; n = n - 1; } return v; }
static UL dnb(UL v, W n) { while (n > 0) { v = v - 0x18001; n = n - 1; } return v; }

/* another variable, on either side of the add and the right of the sub */
static UL
vars(UL a, UL b, UL c, W n)
{
	while (n > 0) {
		a = a + b;
		b = c + b;
		c = c - a;
		n = n - 1;
	}
	return (a ^ b) + c;
}

/* itself: doubled, and taken from itself */
static UL
self(UL a, W n)
{
	UL z;
	z = a;
	while (n > 0) {
		a = a + a;
		z = z - z;
		z = z + 0x10000;
		n = n - 1;
	}
	return a ^ z;
}

/* 16-bit values kept in registers across the 32-bit adds */
static UL
busy(UL a, UL b, W p, W q, W n)
{
	W r, s, t;
	r = p + 1;
	s = q + 2;
	t = p ^ q;
	while (n > 0) {
		a = a + b;
		r = r + s;
		b = b - a;
		s = s ^ t;
		a = a - b;
		t = t + r;
		b = b + (UL)(r & 0x7fff);
		n = n - 1;
	}
	return a + b + (UL)((r ^ s ^ t) & 0x7fff);
}

/* a pointer's own steps, up and down */
static W
walk(W *p, W n, W d)
{
	W *q, s, k;
	q = p;
	s = 0;
	for (k = 0; k < n; k++) {
		s = s * 3 + *q;
		q++;
	}
	for (k = 0; k < n; k++) {
		q--;
		s = s * 5 + *q;
	}
	for (k = 0; k < n; k = k + d) {
		s = s * 7 + *q;
		q = q + d;
	}
	for (; k > 0; k = k - d) {
		q = q - d;
		s = s * 9 + *q;
	}
	return s;
}

int
main(void)
{
	static UL v[6];
	W i, n;
	v[0] = 0; v[1] = 0xffff; v[2] = 0x10000;
	v[3] = 0x7fffffff; v[4] = 0x80000000; v[5] = 0xffffffff;
	for (i = 0; i < 40; i++)
		buf[i] = i * 7 + 1;
	for (i = 0; i < 6; i++)
		for (n = 0; n < 3; n++) {
			printf("%d %d\n", i, n);
			show("up1", up1(v[i], n));
			show("upl", upl(v[i], n));
			show("uph", uph(v[i], n));
			show("upb", upb(v[i], n));
			show("dn1", dn1(v[i], n));
			show("dnl", dnl(v[i], n));
			show("dnh", dnh(v[i], n));
			show("dnb", dnb(v[i], n));
			show("vars", vars(v[i], v[5 - i] + 3, 0x1ffff, n + 4));
			show("self", self(v[i] + 5, n));
			show("busy", busy(v[i], 0xfffe, i, n, n + 6));
		}
	show("walk", (UL)walk(buf, 12, 3) & 0xffff);
	show("walk", (UL)walk(buf + 5, 8, 2) & 0xffff);
	return 0;
}

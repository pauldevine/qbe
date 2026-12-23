/*
 * slot_swap_probe.c - loops that swap or rotate variables that live in stack
 * slots (i8086/emit.c, emitswap).
 *
 * Every 32-bit variable lives in a slot, and so does a word when more are
 * live than there are registers.  A swap at a loop's edge was dropped, and
 * the variables kept their old values.  Each function takes its turns from
 * the caller, so none is folded.
 *
 * The golden is the host compiler's: cc -DHOST.
 */

#include <stdio.h>

#ifdef HOST
typedef int L;
typedef unsigned int UL;
typedef short W;
#else
typedef long L;
typedef unsigned long UL;
typedef int W;
#endif

static void
show(char *s, UL v)
{
	printf("%s %04x%04x\n", s, (unsigned)(v >> 16) & 0xffff,
		(unsigned)v & 0xffff);
}

static UL
swap2(UL a, UL b, W n)
{
	UL t;
	a = a + 1;
	b = b + 1;
	while (n > 0) {
		t = a; a = b; b = t;
		n = n - 1;
	}
	return a - b;
}

static UL
ring3(UL a, UL b, UL c, W n)
{
	UL t;
	a = a + 1;
	b = b + 1;
	c = c + 1;
	while (n > 0) {
		t = a; a = b; b = c; c = t;
		n = n - 1;
	}
	return (a - b) ^ c;
}

/* two swaps on one edge, and a sum that is no part of them */
static UL
twice(UL a, UL b, UL c, UL d, W n)
{
	UL t, s;
	s = 0;
	a = a + 1;
	b = b + 1;
	c = c + 1;
	d = d + 1;
	while (n > 0) {
		t = a; a = b; b = t;
		t = c; c = d; d = t;
		s = s + a;
		n = n - 1;
	}
	return ((a - b) ^ (c - d)) + s;
}

/* more words than registers: slot with slot, and register with slot */
static W
words(W a, W b, W n)
{
	W c, d, e, f, g, h, t;
	c = a + 1; d = a + 2; e = a + 3; f = a + 4; g = a + 5; h = a + 6;
	while (n > 0) {
		t = a; a = b; b = t;
		t = c; c = d; d = t;
		t = e; e = f; f = t;
		t = g; g = h; h = t;
		n = n - 1;
	}
	return (a - b) + (c - d) * 3 + (e - f) * 5 + (g - h) * 7;
}

int
main(void)
{
	W n;
	for (n = 0; n < 5; n++) {
		printf("%d\n", n);
		show("swap2", swap2(0x12345678, 0x9abcdef0, n));
		show("ring3", ring3(0x12345678, 0x9abcdef0, 0x0001ffff, n));
		show("twice", twice(0x10000, 0xffff, 0x7fffffff, 0x80000000, n));
		printf("words %d\n", words(100, 40, n));
	}
	return 0;
}

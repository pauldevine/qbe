/*
 * phi_slot_probe.c - 32-bit loop variables that share a slot with the value
 * the next turn gives them (spill.c, mergephis).
 *
 * Each function has a case where sharing would be wrong or nearly is: the old
 * value read after the new one is made, variables that swap or go round in a
 * ring, a value live past the loop it starts, nested loops, a value the
 * loop's two ways back give differently, and a sum whose operands are both
 * the variable.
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

static UL mem[4];

static void
show(char *s, UL v)
{
	printf("%s %04x%04x\n", s, (unsigned)(v >> 16) & 0xffff,
		(unsigned)v & 0xffff);
}

static UL
count(UL i, UL n)
{
	UL s;
	s = 0;
	while (i < n) {
		s = s + i;
		i = i + 0x8001;
	}
	return s ^ i;
}

/* the old i is read after the new one is made, in the loop and past it */
static UL
old(UL i, W n)
{
	UL o, s;
	s = 1;
	o = 0;
	while (n > 0) {
		o = i;
		i = i + 0xffff;
		s = s ^ (o + (i & 0xff00ff));
		mem[n & 3] = o;
		n = n - 1;
	}
	return s + o - i;
}

/* a fibonacci pair: one variable's new value is the other's old */
static UL
fib(UL a, UL b, W n)
{
	UL t;
	while (n > 0) {
		t = a + b;
		a = b;
		b = t;
		n = n - 1;
	}
	return a ^ b;
}

static UL
swap(UL a, UL b, W n)
{
	UL t;
	while (n > 0) {
		t = a - 1;
		a = b + 0x10000;
		b = t;
		n = n - 1;
	}
	return a - b;
}

static UL
ring(UL a, UL b, UL c, W n)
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

/* start is live past the loop whose variable it starts */
static UL
past(UL start, W n)
{
	UL i, base;
	base = start + 0xfffe;
	i = base;
	while (n > 0) {
		i = i + 3;
		n = n - 1;
	}
	return (i ^ base) + start;
}

static UL
nest(UL a, W n, W m)
{
	UL s, i, j;
	W k, l;
	s = 0;
	i = a;
	for (k = 0; k < n; k++) {
		j = i;
		for (l = 0; l < m; l++) {
			j = j + 0x7fff;
			s = s + j;
			if (l == 2) s = s - i;
		}
		i = i + (j - s);
	}
	return s ^ i;
}

/* two ways back to the loop's head, each with its own next value */
static UL
ways(UL i, UL n)
{
	UL s;
	W k;
	s = 0;
	for (k = 0; k < 20; k++) {
		if (i & 1) {
			i = i - 0x10001;
			continue;
		}
		if (i > n) i = i - n;
		else i = i + 0x20003;
		s = s + i;
	}
	return s;
}

/* both operands, and the right one of a subtraction, are the variable */
static UL
both(UL i, W n)
{
	while (n > 0) {
		i = i + i;
		i = 0x12345 - i;
		n = n - 1;
	}
	return i;
}

/* the other operations read a slot after they write one */
static UL
mix(UL i, W n)
{
	UL j;
	j = i;
	while (n > 0) {
		i = i * 0x10003;
		i = i ^ (i >> 7);
		j = (j << 3) | (j >> 29);
		i = i & ~j;
		j = -j;
		i = i % 0xfff1 + j / 7;
		n = n - 1;
	}
	return i ^ j;
}

int
main(void)
{
	W n;
	show("count", count(0, 0x54321));
	show("count", count(0xfffe, 0x10000));
	for (n = 0; n < 5; n++) {
		printf("%d\n", n);
		show("old", old(0xffff, n));
		show("fib", fib(0xffff, 0x10001, n * 9));
		show("swap", swap(0x10000, 0xffffffff, n));
		show("ring", ring(0x12345678, 0x9abcdef0, 0x0001ffff, n));
		show("past", past(0x20001, n * 7));
		show("nest", nest(0xfff0, n, 5));
		show("ways", ways(0x7fff0 + n, 0xffff));
		show("both", both(0x18000L + n, n + 13));
		show("mix", mix(0xdeadbeef, n));
	}
	show("mem", mem[0] ^ mem[1] + mem[2] - mem[3]);
	return 0;
}

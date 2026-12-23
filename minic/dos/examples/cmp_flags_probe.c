/*
 * cmp_flags_probe.c - integer comparisons whose jump reads their flags
 * (i8086/isel.c, seljmp; emit.c, emitcmp).
 *
 * Every 32-bit order and equality, signed and unsigned, between two
 * variables, with a constant on the right and on the left, as a jump, as a
 * negated jump and as a value, at the values where a word carries or a sign
 * turns.  A line is one hex digit string a kind: a digit an operator pair.
 * addr() has a phi argument that is a local's address, which is rounded with
 * an `and` at the end of the block the comparison jumps from.  live() keeps
 * more words alive across the comparison than there are registers.
 *
 * The golden is the host compiler's: cc -DHOST.
 */

#include <stdio.h>

#ifdef HOST
typedef int L;
typedef unsigned int UL;
typedef short W;
typedef unsigned short UW;
#else
typedef long L;
typedef unsigned long UL;
typedef int W;
typedef unsigned int UW;
#endif

static UL v[8];
static UW w[6];

/* the six operators as jumps, as jumps on the opposite, and as values */
#define SIX(a, b) \
	r = 0; \
	if (a < b) r = r + 1; \
	if (a <= b) r = r + 2; \
	if (a > b) r = r + 4; \
	if (a >= b) r = r + 8; \
	if (a == b) r = r + 16; \
	if (a != b) r = r + 32; \
	n = 0; \
	if (!(a < b)) n = n + 1; \
	if (!(a <= b)) n = n + 2; \
	if (!(a > b)) n = n + 4; \
	if (!(a >= b)) n = n + 8; \
	if (!(a == b)) n = n + 16; \
	if (!(a != b)) n = n + 32; \
	k = (a < b) + (a <= b) * 2 + (a > b) * 4 + (a >= b) * 8 \
		+ (a == b) * 16 + (a != b) * 32; \
	if (r + n != 63 || r != k) printf("BAD %d %d %d ", r, n, k); \
	printf("%02x", r);

static void
s32(L a, L b)
{
	int r, n, k;
	SIX(a, b)
}

static void
u32(UL a, UL b)
{
	int r, n, k;
	SIX(a, b)
}

static void
s16(W a, W b)
{
	int r, n, k;
	SIX(a, b)
}

static void
u16(UW a, UW b)
{
	int r, n, k;
	SIX(a, b)
}

static void
sk0(L a)
{
	int r, n, k;
	SIX(a, (L)0UL)
	SIX((L)0UL, a)
}

static void
uk0(UL a)
{
	int r, n, k;
	SIX(a, (UL)0UL)
	SIX((UL)0UL, a)
}

static void
sk1(L a)
{
	int r, n, k;
	SIX(a, (L)1UL)
	SIX((L)1UL, a)
}

static void
uk1(UL a)
{
	int r, n, k;
	SIX(a, (UL)1UL)
	SIX((UL)1UL, a)
}

static void
sk2(L a)
{
	int r, n, k;
	SIX(a, (L)0xffffUL)
	SIX((L)0xffffUL, a)
}

static void
uk2(UL a)
{
	int r, n, k;
	SIX(a, (UL)0xffffUL)
	SIX((UL)0xffffUL, a)
}

static void
sk3(L a)
{
	int r, n, k;
	SIX(a, (L)0x10000UL)
	SIX((L)0x10000UL, a)
}

static void
uk3(UL a)
{
	int r, n, k;
	SIX(a, (UL)0x10000UL)
	SIX((UL)0x10000UL, a)
}

static void
sk4(L a)
{
	int r, n, k;
	SIX(a, (L)0x10001UL)
	SIX((L)0x10001UL, a)
}

static void
uk4(UL a)
{
	int r, n, k;
	SIX(a, (UL)0x10001UL)
	SIX((UL)0x10001UL, a)
}

static void
sk5(L a)
{
	int r, n, k;
	SIX(a, (L)0x7fffffffUL)
	SIX((L)0x7fffffffUL, a)
}

static void
uk5(UL a)
{
	int r, n, k;
	SIX(a, (UL)0x7fffffffUL)
	SIX((UL)0x7fffffffUL, a)
}

static void
sk6(L a)
{
	int r, n, k;
	SIX(a, (L)0x80000000UL)
	SIX((L)0x80000000UL, a)
}

static void
uk6(UL a)
{
	int r, n, k;
	SIX(a, (UL)0x80000000UL)
	SIX((UL)0x80000000UL, a)
}

static void
sk7(L a)
{
	int r, n, k;
	SIX(a, (L)0xffffffffUL)
	SIX((L)0xffffffffUL, a)
}

static void
uk7(UL a)
{
	int r, n, k;
	SIX(a, (UL)0xffffffffUL)
	SIX((UL)0xffffffffUL, a)
}

static int
sum4(char *p)
{
	return p[0] + p[1] + p[2] + p[3];
}

static int
addr(UL a, UL b, int c)
{
	char x[4], y[4], z[6];
	char *p;
	int i;

	for (i = 0; i < 4; i++) {
		x[i] = 1;
		y[i] = 10;
		z[i] = 25;
	}
	p = x;
	if (a == b)
		p = y;
	i = sum4(p);
	p = x;
	if (a < b)
		p = z;
	i = i + sum4(p);
	p = y;
	if (c > 3)
		p = z;
	return i + sum4(p) + x[0] + y[1] + z[2];
}

static int
live(int a, int b, int c, int d, UL x, UL y)
{
	int e, g, t;

	e = a * 3;
	g = b + c;
	t = 0;
	while (x < y) {
		e = e + a;
		g = g ^ e;
		a = a + b;
		b = b + (x == 3);
		c = c - d;
		d = d + (y >= x + 2);
		t = t + (a < c);
		x = x + 1;
	}
	return a + b * 3 + c * 5 + d * 7 + e * 11 + g + t;
}

int
main(void)
{
	int i, j;

	v[0] = 0UL;
	v[1] = 1UL;
	v[2] = 0xffffUL;
	v[3] = 0x10000UL;
	v[4] = 0x10001UL;
	v[5] = 0x7fffffffUL;
	v[6] = 0x80000000UL;
	v[7] = 0xffffffffUL;
	w[0] = 0;
	w[1] = 1;
	w[2] = 0x7fff;
	w[3] = 0x8000;
	w[4] = 0x8001;
	w[5] = 0xffff;
	for (i = 0; i < 8; i++) {
		for (j = 0; j < 8; j++)
			s32(v[i], v[j]);
		printf(" ");
		for (j = 0; j < 8; j++)
			u32(v[i], v[j]);
		printf("\r\n");
	}
	for (i = 0; i < 6; i++) {
		for (j = 0; j < 6; j++)
			s16(w[i], w[j]);
		printf(" ");
		for (j = 0; j < 6; j++)
			u16(w[i], w[j]);
		printf("\r\n");
	}
	for (i = 0; i < 8; i++) {
		sk0(v[i]);
		sk1(v[i]);
		sk2(v[i]);
		sk3(v[i]);
		sk4(v[i]);
		sk5(v[i]);
		sk6(v[i]);
		sk7(v[i]);
		printf(" ");
		uk0(v[i]);
		uk1(v[i]);
		uk2(v[i]);
		uk3(v[i]);
		uk4(v[i]);
		uk5(v[i]);
		uk6(v[i]);
		uk7(v[i]);
		printf("\r\n");
	}
	printf("addr %d %d %d\r\n", addr(5UL, 5UL, 3), addr(4UL, 0x10000UL, 4),
		addr(0x20000UL, 7UL, 9));
	printf("live %d %d\r\n", live(1, 2, 3, 4, 0UL, 9UL),
		live(5, 6, 7, 8, 0xfffeUL, 0x10003UL));
	return 0;
}

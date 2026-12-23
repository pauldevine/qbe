/*
 * far_base_probe.c - an access through a far pointer takes whichever of BX,
 * SI and DI is free as its base (i8086/emit.c, far_open), and pushes one when
 * all three hold live values.  ES is scratch and is never restored.
 *
 * mix() keeps more values live across its stores than there are registers,
 * so stored values and survivors sit in BX, SI and DI in turn; walk() has a
 * load, a store and a 32-bit copy through different pointers in one loop.
 */

#include <stdio.h>

struct rec {
	int w0;
	unsigned char b0;
	unsigned char b1;
	int w1;
	long l0;
	int w2;
};

static struct rec g_r[4];
static int g_w[8];
static unsigned char g_b[8];
static long g_l[8];

static int
mix(struct rec *p, int a, int b, int c, int d)
{
	int u, v, x, y, z, t;

	u = a + b;
	v = b + c;
	x = c + d;
	y = a + d;
	z = a + c;
	t = b + d;
	p->w0 = u;
	p->b0 = v;
	p->w1 = x;
	p->b1 = y;
	p->w2 = z;
	p->l0 = 70000L;
	g_w[a & 7] = t;
	g_b[b & 7] = 7;
	return u + 2 * v + 3 * x + 4 * y + 5 * z + 6 * t + p->w1 + p->b0;
}

static int
walk(int *w, unsigned char *b, long *l, int n)
{
	int i, s, k;

	s = 0;
	k = 3;
	for (i = 0; i < n; i++) {
		w[i] = i * 5 + k;
		b[i] = w[i];
		l[i] = l[(i + 7) & 7] + b[i];
		s = s + w[i] + b[i] + k;
		k = k + 1;
	}
	return s + k;
}

/* the low byte of a symbol's address, stored through a far pointer: no byte
 * fixup exists, so it goes through a register */
static int
addr_byte(void)
{
	char *p;
	unsigned u;

	p = (char *)&g_l[2];
	u = (unsigned)p;
	g_b[0] = (unsigned char)(unsigned)&g_l[2];
	return g_b[0] == (u & 255);
}

int
main(void)
{
	int i, r;

	for (i = 0; i < 4; i++) {
		r = mix(&g_r[i], i + 1, i + 10, i + 20, i + 30);
		printf("mix %d: %d %d %d %d %d %ld %d\r\n", r, g_r[i].w0,
			g_r[i].b0, g_r[i].b1, g_r[i].w1, g_r[i].w2,
			g_r[i].l0, g_w[(i + 1) & 7]);
	}
	printf("walk %d\r\n", walk(g_w, g_b, g_l, 8));
	for (i = 0; i < 8; i++)
		printf("%d %d %ld\r\n", g_w[i], g_b[i], g_l[i]);
	printf("addr byte %d\r\n", addr_byte());
	printf("far_base_probe done\n");
	return 0;
}

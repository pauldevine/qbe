/* The value of an assignment is the left side's value after it: converted
 * to its type (C11 6.5.16).  Also bit-fields: their sign, and ++, -- and
 * compound assignment on them; and the left side of a compound assignment
 * is evaluated once. */
#include <stdio.h>

struct B {
	unsigned int u : 3;
	int i : 4;
	signed int s : 5;
	unsigned int v : 4;
};
struct L {
	long a : 12;
	unsigned long b : 20;
};
struct C {
	signed char c : 3;
	unsigned char d : 5;
};
union U {
	struct B b;
	unsigned int w;
};

struct B gb;
struct L gl;
struct C gc;
unsigned char guc;
signed char gsc;
int nfail;
int calls;
int arr[4];

void
eq(char *name, long got, long want)
{
	if (got != want) {
		printf("FAIL %s: got %ld want %ld\n", name, got, want);
		nfail++;
	}
}

int *
next(void)
{
	return &arr[calls++];
}

void
chars(void)
{
	unsigned char c;
	signed char sc;
	unsigned char *p = &c;
	int i, n;
	short h;

	c = 0;
	eq("c = 300", c = 300, 44);
	c = 100;
	eq("c += 200", c += 200, 44);
	c = 255;
	eq("++c", ++c, 0);
	c = 0;
	eq("--c", --c, 255);
	c = 255;
	eq("c++", c++, 255);
	eq("c after", c, 0);
	sc = 127;
	eq("++sc", ++sc, -128);
	eq("sc = 200", sc = 200, -56);
	eq("*p = 511", *p = 511, 255);
	eq("++*p", ++*p, 0);
	eq("guc = -1", guc = -1, 255);
	eq("++guc", ++guc, 0);
	eq("gsc = 128", gsc = 128, -128);
	i = (c = 0x1234);
	eq("i = c = 0x1234", i, 0x34);
	eq("i = 0x12345", i = 0x12345L, 0x2345);
	eq("h = 0x18000", h = 0x18000L, -32768L);
	for (n = 0, c = 250; ++c; )
		if (++n > 20)
			break;
	eq("while ++c", n, 5);
	if (c = 256)
		eq("if c = 256", 1, 0);
}

void
wide(void)
{
	long l;
	unsigned u;
	int i;
	float f;
	_Bool b;
	char *p;

	u = 65535U;
	eq("l = u", l = u, 65535L);
	eq("i = u / 2", (i = u) / 2, 0);
	eq("u = -1 / 2", (u = -1) / 2, 32767);
	eq("l = i shift", (l = (i = 1)) << 20, 1048576L);
	eq("f = 3 / 2", (long)((f = 3) / 2 * 10), 15);
	eq("i = 3.7 * 2", (long)((i = 3.7f) * 2), 6);
	eq("b = 256", b = 256, 1);
	eq("++b", ++b, 1);
	eq("sizeof c = 1", sizeof (guc = 1), 1);
	eq("sizeof l = 1", sizeof (l = 1), 4);
	eq("p = 0", (p = 0) == 0, 1);
	eq("*(p = str)", *(p = "xyz"), 'x');
}

void
bits(struct B *p)
{
	struct B b;
	struct L l;
	struct C c;
	union U u;

	b.u = 0; b.i = 0; b.s = 0; b.v = 0;
	b.i = -3;
	b.s = -16;
	b.u = 7;
	b.v = 9;
	eq("b.i", b.i, -3);
	eq("b.s", b.s, -16);
	eq("b.u", b.u, 7);
	eq("b.v", b.v, 9);
	eq("b.i < 0", b.i < 0, 1);
	eq("b.u = 9", b.u = 9, 1);
	eq("b.i = 15", b.i = 15, -1);
	eq("b.i = 7", b.i = 7, 7);
	eq("b.s = 17", b.s = 17, -15);
	eq("b.v kept", b.v, 9);

	b.u = 7;
	eq("++b.u", ++b.u, 0);
	eq("b.i kept", b.i, 7);
	eq("b.i++", b.i++, 7);
	eq("b.i wrapped", b.i, -8);
	eq("b.s kept", b.s, -15);
	eq("--b.v", --b.v, 8);
	eq("b.v--", b.v--, 8);
	eq("b.v", b.v, 7);
	eq("b.v += 12", b.v += 12, 3);
	eq("b.s <<= 1", b.s <<= 1, 2);
	eq("b.u last", b.u, 0);

	p->i = -1; p->v = 15; p->u = 5;
	eq("p->i--", p->i--, -1);
	eq("p->i", p->i, -2);
	eq("++p->v", ++p->v, 0);
	eq("p->u", p->u, 5);

	l.a = -5; l.b = 0xFFFFFL;
	eq("l.a", l.a, -5);
	eq("l.b", l.b, 0xFFFFFL);
	eq("++l.b", ++l.b, 0);
	eq("l.a kept", l.a, -5);
	eq("l.a = 4095", l.a = 4095, -1);
	gl.a = -2048;
	eq("gl.a--", gl.a--, -2048L);
	eq("gl.a", gl.a, 2047);

	c.c = 3; c.d = 31;
	eq("++c.c", ++c.c, -4);
	eq("c.d++", c.d++, 31);
	eq("c.d", c.d, 0);
	gc.c = -1;
	eq("gc.c", gc.c, -1);

	u.w = 0;
	u.b.i = -1;
	eq("u.w", u.w, 0x78);
}

void
once(void)
{
	int a[4], i, *p;
	unsigned char cb[4], *q;
	struct B bs[2];

	a[0] = 1; a[1] = 2; a[2] = 3; a[3] = 4;
	i = 0;
	a[i++] += 10;
	eq("i once", i, 1);
	eq("a[0]", a[0], 11);
	p = a;
	*p++ *= 2;
	eq("p once", p - a, 1);
	eq("a[0] * 2", a[0], 22);
	eq("a[1]", a[1], 2);
	*++p -= 1;
	eq("p twice", p - a, 2);
	eq("a[2]", a[2], 2);
	*next() += 5;
	*next() |= 3;
	eq("calls", calls, 2);
	eq("arr[0]", arr[0], 5);
	eq("arr[1]", arr[1], 3);
	cb[0] = 250; cb[1] = 1;
	q = cb;
	eq("*q++ += 10", *q++ += 10, 4);
	eq("cb[0]", cb[0], 4);
	eq("cb[1]", cb[1], 1);
	eq("q once", q - cb, 1);
	bs[0].v = 1; bs[1].v = 2;
	i = 0;
	bs[i++].v += 4;
	eq("bs i", i, 1);
	eq("bs[0].v", bs[0].v, 5);
	eq("bs[1].v", bs[1].v, 2);
	bs[--i].v++;
	eq("bs i back", i, 0);
	eq("bs[0].v++", bs[0].v, 6);
}

struct P {
	int x, y, z;
	struct P *link;
};
struct P ps[3];
struct P *cursor;

struct P
take(void)
{
	return *cursor++;
}

int
sum(struct P p)
{
	return p.x + p.y + p.z;
}

/* A struct reached through an expression with a side effect. */
void
structs(void)
{
	struct P d, e;
	int i;

	for (i = 0; i < 3; i++) {
		ps[i].x = i; ps[i].y = 10 * i; ps[i].z = 100 * i;
	}
	cursor = ps + 1;
	(cursor++)->x = 7;
	eq("cursor", cursor - ps, 2);
	eq("ps[1].x", ps[1].x, 7);
	(--cursor)->y += 5;
	eq("cursor back", cursor - ps, 1);
	eq("ps[1].y", ps[1].y, 15);
	d = *cursor++;
	eq("d = *cursor++", cursor - ps, 2);
	eq("d.y", d.y, 15);
	*--cursor = ps[0];
	eq("*--cursor =", cursor - ps, 1);
	eq("ps[1].z", ps[1].z, 0);
	d = e = ps[2];
	eq("d = e =", d.z + e.y, 220);
	cursor = ps + 2;
	d = take();
	eq("take", cursor - ps, 3);
	eq("take z", d.z, 200);
	cursor = ps + 2;
	eq("sum", sum(*cursor--), 222);
	eq("sum cursor", cursor - ps, 1);
	ps[2].link = ps;
	cursor = ps + 2;
	(cursor = cursor->link)->x++;
	eq("link", cursor - ps, 0);
	eq("link x", ps[0].x, 1);
}

enum E { E0, E1, E2, E3 };
typedef enum { F0, F1, F2, F3 } F;
typedef enum { N0 = -2, N1, N2, N3 } N;
typedef F G;
enum M { M0 = -1, M1 };
typedef enum M MT;

struct EB {
	enum E e : 2;
	F f : 2;
	N n : 2;
	G g : 2, h : 3;
	int i : 2;
	enum M m : 2;
	MT mt : 2;
};

static struct B sb = { 5, -2, 3, 11 };

/* A bit-field of an enum is unsigned unless the enum has negative values;
 * and braces initialize bit-fields one by one. */
void
enums(int two)
{
	struct EB b;
	struct B i = { 5, -2, two, 11 };
	struct L l = { -7, 0x12345L };
	struct C c;
	struct { long l; char c; int i; } w = { two, 0x141, 70000L };

	b.e = E3; b.f = F3; b.n = N0; b.g = F2; b.h = 7; b.i = 3;
	b.m = M0; b.mt = M0;
	eq("b.m", b.m, M0);
	eq("b.mt", b.mt, M0);
	eq("b.e", b.e, 3);
	eq("b.f", b.f, 3);
	eq("b.n", b.n, -2);
	eq("b.g", b.g, 2);
	eq("b.h", b.h, 7);
	eq("b.i 2", b.i, -1);
	eq("i.u", i.u, 5);
	eq("i.i", i.i, -2);
	eq("i.s", i.s, two);
	eq("i.v", i.v, 11);
	eq("sb.u", sb.u, 5);
	eq("sb.i", sb.i, -2);
	eq("sb.v", sb.v, 11);
	eq("l.a {}", l.a, -7);
	eq("l.b {}", l.b, 0x12345L);
	l.a = two; l.b = two;
	eq("l.a = two", l.a, two);
	eq("l.b = two", l.b, two);
	c = (struct C){ -4, 17 };
	eq("c.c lit", c.c, -4);
	eq("c.d lit", c.d, 17);
	eq("w.l", w.l, two);
	eq("w.c", w.c, 0x41);
	eq("w.i", w.i, 4464);
}

int
main(void)
{
	chars();
	wide();
	bits(&gb);
	once();
	structs();
	enums(2);
	printf("%d failures\n", nfail);
	printf("assign_value_probe done\n");
	return 0;
}

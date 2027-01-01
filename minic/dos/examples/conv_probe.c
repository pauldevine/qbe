/* The type an expression has after the integer promotions, and conversions
 * between unsigned integers and float (C11 6.3.1.1, 6.3.1.4, 6.5.3.4):
 *   - sizeof yields size_t, an unsigned int;
 *   - an unsigned char, and a bitfield narrower than an int, promotes to int;
 *   - an unsigned integer converts to and from float by its whole value.
 * Every line prints 1 per check that holds; 0 is a wrong conversion.  main
 * takes its values through functions and globals so nothing folds. */
#include <stdio.h>
#include <stddef.h>

struct bits {
	unsigned a : 3;
	unsigned w : 16;
	unsigned char c : 5;
	unsigned long l : 6;
};

unsigned char guc = 200;
unsigned char auc[2] = { 1, 250 };
unsigned short gus = 65535U;
unsigned int gui = 40000U;
unsigned long gul = 3000000000UL;
signed char gsc = -56;
int minus1 = -1;
struct bits gb;
_Static_assert((sizeof(int) > -1) == 0, "sizeof is unsigned");
_Static_assert(sizeof(int) - 3 > 0, "sizeof is unsigned");

unsigned char ucf(int x) { return x; }
float itof(unsigned int u) { return u; }
float ltof(unsigned long u) { return u; }
unsigned int ftoi(float f) { return f; }
unsigned long ftol(float f) { return f; }
long lpar(long x) { return x; }
long fpar(float f) { return f; }
long upar(unsigned int u) { return u; }
unsigned long ulpar(unsigned long u) { return u; }

void sizes(void)
{
	int i = -1, a[4];
	char c;

	printf("sizeof %d%d%d%d", !(sizeof(int) > -1), !(sizeof(a) > i),
		!(sizeof(a[0]) * 2 > i), !(sizeof(int[3]) > minus1));
	printf("%d%d%d\n", sizeof(int) - 3 > 0, (sizeof(c) - 2) / 2 == 32767,
		!(offsetof(struct bits, w) > -1));
}

void chars(void)
{
	unsigned char c = guc, *p = auc;
	unsigned char arr[2];
	int one = 1;
	long l, m;

	arr[1] = 7;
	printf("uchar  %d%d%d%d", c > -1, guc > minus1, p[1] > -1, arr[1] > -1);
	printf("%d%d%d%d", c - 201 < 0, (c - 201) / 2 == 0, (c - 210) / 2 == -5,
		(c - 201) >> 1 == -1);
	printf("%d%d%d", (one ? c : -1) > -1, ucf(300) == 44, ucf(300) > -1);
	printf("%d%d", ~c < 0, -c < 0);
	printf("%d%d\n", lpar(c - 201) == -1L, !(gus > minus1));
	l = ucf(300);
	m = (unsigned char)(guc + 56);
	printf("wide   %d%d%d%d\n", l == 44, m == 0, lpar(ucf(300)) == 44,
		lpar((signed char)(guc + 256)) == -56);
	c = 255;
	c++;
	printf("wrap   %d%d", c == 0, (unsigned char)(c - 1) == 255);
	printf("%d%d\n", !(unsigned char)(guc + 56), (unsigned char)(guc + 57) == 1);
	printf("byte   %d%d%d%d\n", !ucf(256), !(signed char)(guc + 56),
		(unsigned char)(guc + 56) ? 0 : 1, ucf(256) ? 0 : 1);
}

void schars(void)
{
	signed char *p = &gsc, a[2];
	long l;
	int i;

	a[1] = -3;
	i = gsc;
	l = *p;
	printf("schar  %d%d%d%d%d%d%d\n", gsc < 0, *p < 0, a[1] < 0, i == -56,
		l == -56, lpar(gsc) == -56, !(gsc + 56));
}

void fields(void)
{
	struct bits b, *p = &gb;

	b.a = 5;
	b.w = 65535U;
	b.c = 17;
	b.l = 33;
	gb = b;
	printf("bits   %d%d%d%d", b.a > -1, b.c > -1, b.l > -1, b.a - 6 < 0);
	printf("%d%d%d%d", !(b.w > minus1), p->a > minus1, p->c - 18 < 0,
		(p->a - 7) / 2 == -1);
	b.a += 4;
	printf("%d\n", b.a == 1);
}

void tofloat(void)
{
	unsigned char *p = &guc;
	float f, g;

	f = gui;
	printf("int>f  %d%d%d", f == 40000.0f, (float)gui == 40000.0f,
		gui + 0.5f == 40000.5f);
	printf("%d%d%d", itof(gui) == 40000.0f, fpar(gui) == 40000L,
		1.0f + gus == 65536.0f);
	g = *p;
	printf("%d%d%d", g == 200.0f, (float)(signed char)guc == -56.0f,
		(float)gsc == -56.0f);
	printf("%d\n", 40000U + 0.5f == 40000.5f);
	f = gul;
	printf("long>f %d%d%d", f == 3000000000.0f, (float)gul == 3000000000.0f,
		ltof(gul) == 3000000000.0f);
	printf("%d%d%d\n", gul + 0.0f == 3000000000.0f,
		(float)4294967295UL == 4294967296.0f, (float)lpar(-7L) == -7.0f);
}

void fromfloat(void)
{
	float f = 40000.0f, g = 3000000000.0f, h = 200.75f;
	unsigned int u;
	unsigned long l;
	unsigned char c;
	long s;

	u = f;
	printf("f>int  %d%d%d%d", u == 40000U, (unsigned)f == 40000U,
		ftoi(f) == 40000U, upar(f) == 40000L);
	c = h;
	printf("%d%d\n", c == 200, (unsigned char)h == 200);
	l = g;
	printf("f>long %d%d%d", l == 3000000000UL, (unsigned long)g == 3000000000UL,
		ftol(g) == 3000000000UL);
	s = -h;
	printf("%d%d%d\n", ulpar(g) == 3000000000UL, s == -200L, (long)f == 40000L);
}

int main(void)
{
	sizes();
	chars();
	schars();
	fields();
	tofloat();
	fromfloat();
	printf("conv_probe done\n");
	return 0;
}

/* _Bool holds 0 or 1: any conversion to it tests the whole value against 0
 * (C11 6.3.1.2).  minic made it an unsigned char, so `b = 2` was 2 and
 * `b = 256` was 0.  Built with --softfloat. */
#include <stdio.h>
#include <stdbool.h>

_Static_assert(sizeof(_Bool) == 1 && sizeof(bool) == 1, "size");
_Static_assert((_Bool)256 == 1 && (bool)0 == 0 && true == 1, "cast");

struct S { char c; _Bool b; int i; _Bool a[3]; };
struct F { _Bool on : 1; unsigned n : 3; _Bool off : 1; };

const _Bool g_const = 256;
static bool g_float = 0.5;
_Bool g_arr[4] = { 2, 0, 256, 1 };
struct S g_s = { 5, 512, 7, { 4, 0, 256 } };
struct F g_f = { 2, 5, 0 };
volatile _Bool g_vol;
int g_i;
_Bool g_ptr = &g_i;

int bad;

void chk(char *what, int got, int want)
{
	if (got == want)
		return;
	bad++;
	printf("BAD %s: got %d want %d\n", what, got, want);
}

int init(int x)             { _Bool b = x; return b; }
int assign(int x)           { _Bool b; b = x; return b; }
int value(int x)            { _Bool b; int i = (b = x); return i; }
int cast(int x)             { return (_Bool)x; }
int castc(int x)            { return (_Bool)(char)x; }
int froml(long x)           { _Bool b = x; return b; }
int fromp(void *p)          { _Bool b = p; return b; }
int fromf(float f)          { _Bool b = f; return b; }
_Bool ret(int x)            { return x; }
_Bool retl(long x)          { return x; }
int param(_Bool b)          { return b; }
int less(_Bool b)           { return b - 1 < 0; }
int cmp(int a, int c)       { _Bool b = a > c; return b; }
int either(int a, int c)    { _Bool b = a || c; return b; }
int locstat(void)            { static _Bool b = 256; return b; }
int isbool(void)            { _Bool b = 0; unsigned char u = 0;
	return _Generic(b, _Bool: 1, unsigned char: 2)
	    + _Generic(u, _Bool: 10, unsigned char: 20); }

int main(void)
{
	struct S s = { 1, 256, 3, { 0, 2, 0 } };
	struct S *p = &s;
	struct F f;
	_Bool b, *q = &b;
	int (*fp)(_Bool) = param;

	chk("init 2", init(2), 1);
	chk("init 256", init(256), 1);
	chk("init 0", init(0), 0);
	chk("assign 256", assign(256), 1);
	chk("value of b = 5", value(5), 1);
	chk("cast 256", cast(256), 1);
	chk("cast (char)256", castc(256), 0);
	chk("long 0x10000", froml(0x10000L), 1);
	chk("long 0", froml(0L), 0);
	chk("pointer", fromp(&s) * 10 + fromp(0), 10);
	chk("float .25", fromf(0.25f), 1);
	chk("float 0", fromf(0.0f), 0);
	printf("conversions done\n");

	chk("return 256", ret(256), 1);
	chk("return 0x20000", retl(0x20000L), 1);
	chk("param 256", param(256), 1);
	chk("fn ptr param 256", fp(256), 1);
	chk("promotes to int", less(0), 1);
	chk("a > c", cmp(2, 1) * 10 + cmp(1, 2), 10);
	chk("a || c", either(0, 256) * 10 + either(0, 0), 10);
	chk("_Generic", isbool(), 21);
	printf("calls done\n");

	chk("local struct", s.b * 100 + s.a[0] * 10 + s.a[1], 101);
	p->b = 0;
	p->a[2] = 512;
	chk("members", s.b * 10 + s.a[2], 1);
	chk("neighbours", s.c * 10 + s.i, 13);
	f.n = 6;
	f.on = 2;
	f.off = 0;
	chk("bitfields", f.on * 100 + f.n * 10 + f.off, 160);
	*q = 1024;
	chk("*q = 1024", b, 1);
	b++;
	chk("b++", b, 1);
	b--;
	chk("b-- from 1", b, 0);
	--b;
	chk("--b from 0", b, 1);
	b += 255;
	chk("b += 255", b, 1);
	b &= 2;
	chk("b &= 2", b, 0);
	printf("stores done\n");

	chk("static const", g_const, 1);
	chk("static float", g_float, 1);
	chk("static pointer", g_ptr, 1);
	chk("static local", locstat(), 1);
	chk("static array", g_arr[0] * 1000 + g_arr[1] * 100 + g_arr[2] * 10
	    + g_arr[3], 1011);
	chk("static struct", g_s.b * 1000 + g_s.a[0] * 100 + g_s.a[1] * 10
	    + g_s.a[2], 1101);
	chk("static bitfields", g_f.on * 100 + g_f.n * 10 + g_f.off, 150);
	g_vol = 256;
	chk("volatile", g_vol, 1);
	printf("statics done\n");

	printf("bool_probe: %s\n", bad ? "FAIL" : "ok");
	return 0;
}

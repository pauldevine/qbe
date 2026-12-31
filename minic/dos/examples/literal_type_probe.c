/* An integer literal's type (C11 6.4.4.1) and the conversions it takes part
 * in (6.3.1.8), at run time and in constant expressions.  int is 16 bits:
 * 40000 is a long, 40000U and 0x9C40 are unsigned ints.  minic dropped the U
 * and typed everything up to 0xFFFF int. */
#include <stdio.h>
#include <stdint.h>

_Static_assert(sizeof(32767) == 2 && sizeof(32768) == 4, "decimal");
_Static_assert(sizeof(32768U) == 2 && sizeof(65536U) == 4, "decimal U");
_Static_assert(sizeof(0x8000) == 2 && sizeof(0x10000) == 4, "hex");
_Static_assert(sizeof(0100000) == 2 && sizeof(0200000) == 4, "octal");
_Static_assert(sizeof(1L) == 4 && sizeof(1UL) == 4 && sizeof(1LU) == 4, "L");
_Static_assert((-1 < 1U) == 0 && -1 < 1 && -1L < 1U, "compare");
_Static_assert((-1L < 1UL) == 0 && 65535 > -1 && 65535U == -1, "compare 2");
_Static_assert(~0U == 65535 && 0U - 1 == 65535 && -1 / 2U == 32767, "wrap");
_Static_assert((-2 >> 1) == -1 && (-2 >> 1U) < 0, "shift");
_Static_assert((unsigned)-1 == 65535 && (unsigned char)300 == 44, "cast");
_Static_assert(INT16_MIN < 0 && sizeof(INT16_MIN) == 2, "INT16_MIN");

long g_sum = 40000 + 1;
long g_u = 40000U + 30000U;
int g_cmp = -1 < 1U;
unsigned g_hex = 0xFFFF;
long g_not = ~0U;

int bad;

void chk(char *what, long got, long want)
{
	if (got == want)
		return;
	bad++;
	printf("BAD %s: got %ld want %ld\n", what, got, want);
}

#define KIND(e) _Generic((e), int: 1, unsigned: 2, long: 3, unsigned long: 4)

int lt_u(int a)             { return a < 1U; }
int lt_uv(int a, unsigned b){ return a < b; }
int gt_dec(int a)           { return 65535 > a; }
int eq_dec(int a)           { return a == 40000; }
int eq_hex(int a)           { return a == 0x9C40; }
unsigned div_u(int a)       { return a / 2U; }
unsigned mod_u(int a)       { return a % 10U; }
int div_s(int a)            { return a / 2; }
int lt_lu(long a)           { return a < 5U; }
int lt_luv(long a, unsigned b) { return a < b; }
long div_lu(long a, unsigned b){ return a / b; }
int lt_lul(long a)          { return a < 5UL; }
int shr_s(int a, unsigned n){ return (a >> n) < 0; }
int shr_l(int a, long n)    { return a >> n; }
int shr_1u(int a)           { return (a >> 1U) < 0; }
unsigned shr_u(unsigned a)  { return a >> 1; }
long ret_u(unsigned a)      { return a; }
long add_u(int a)           { return a + 1U; }
long asg_u(unsigned a)      { long l; l = a; return l; }
long ini_s(int a)           { long l = a; return l; }
long tern_u(int c, int a)   { return c ? a : 1U; }
int tern_c(int c, char a)   { return c ? a : 300; }
long loc_sum(void)          { return 40000 + 1; }
unsigned long big(void)     { return 4294967295; }

int main(void)
{
	char buf[40];

	chk("kinds dec", KIND(1) * 1000 + KIND(40000) * 100 + KIND(1U) * 10
	    + KIND(40000U), 1322);
	chk("kinds hex", KIND(0x7FFF) * 1000 + KIND(0x8000) * 100
	    + KIND(0x10000) * 10 + KIND(0x80000000), 1234);
	chk("kinds suffix", KIND(1L) * 1000 + KIND(1UL) * 100
	    + KIND(70000U) * 10 + KIND(07), 3441);
	printf("literal types done\n");

	chk("-1 < 1U", lt_u(-1), 0);
	chk("0 < 1U", lt_u(0), 1);
	chk("-1 < b", lt_uv(-1, 1), 0);
	chk("65535 > -1", gt_dec(-1), 1);
	chk("(int)40000 == 40000", eq_dec((int)40000), 0);
	chk("(int)40000 == 0x9C40", eq_hex((int)40000), 1);
	chk("-1 / 2U", div_u(-1), 32767);
	chk("-1 % 10U", mod_u(-1), 5);
	chk("-7 / 2", div_s(-7), -3);
	chk("-1L < 5U", lt_lu(-1L), 1);
	chk("-1L < b", lt_luv(-1L, 40000U), 1);
	chk("-80000L / b", div_lu(-80000L, 40000U), -2);
	chk("-1L < 5UL", lt_lul(-1L), 0);
	printf("compare and divide done\n");

	chk("-2 >> n", shr_s(-2, 1), 1);
	chk("-256 >> 4L", shr_l(-256, 4L), -16);
	chk("-2 >> 1U", shr_1u(-2), 1);
	chk("0xFFFE >> 1", shr_u(0xFFFE), 32767);
	printf("shifts done\n");

	chk("return u", ret_u(40000U), 40000);
	chk("a + 1U", add_u(-2), 65535);
	chk("l = u", asg_u(65535U), 65535);
	chk("long l = -5", ini_s(-5), -5);
	chk("c ? -1 : 1U", tern_u(1, -1), 65535);
	chk("c ? ch : 300", tern_c(0, 1), 300);
	chk("c ? -3 : 300", tern_c(1, -3), -3);
	chk("40000 + 1", loc_sum(), 40001);
	chk("4294967295 >> 16", big() >> 16, 65535);
	printf("widening done\n");

	chk("static 40000 + 1", g_sum, 40001);
	chk("static wrap", g_u, 4464);
	chk("static -1 < 1U", g_cmp, 0);
	chk("static 0xFFFF", g_hex, 65535);
	chk("static ~0U", g_not, 65535);
	sprintf(buf, "%ld %u %d", 40000, 40000U, 7);
	printf("statics done, varargs %s\n", buf);

	printf("literal_type_probe: %s\n", bad ? "FAIL" : "ok");
	return 0;
}

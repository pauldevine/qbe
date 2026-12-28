/*
 * wconst_probe.c -- a constant widened to long or converted to float keeps
 * its whole value, while an int that holds it has 16 bits.  minic types
 * `0xCCCD` and `40000` as int; it widened them with `extsw` and `swtof`,
 * and QBE's folder kept 32 bits of a `w` constant to make that work, which
 * is a wrong value for a real cut to 16 bits (fold.c, gvn.c's usebits).
 */
#include <stdio.h>

typedef unsigned long U32;

float ret(void) { return 40000; }
long arg(float f) { return (long)f; }

int main(void)
{
	float f;
	int zero;
	long big;
	int cut;
	long l;

	zero = 0;
	f = 40000;
	printf("cast %lu tern %lu %lu\n", (U32)0xCCCD,
	       zero ? 1UL : (U32)0xCCCD, zero ? (U32)1 : 0xCCCD);
	printf("float %ld %ld %ld %ld %ld\n", (long)f, (long)(float)50000,
	       (long)(f + 40000), (long)ret(), arg(40000));
	big = 65536;
	cut = (int)big;
	l = cut;
	printf("cut %ld %s\n", l, cut ? "true" : "false");
	big = 0x12349000;
	cut = (int)big;
	l = cut;
	f = cut;
	printf("neg %ld %ld\n", l, (long)f);
	big = 16777216;
	f = big;
	f = (float)big;
	printf("long %ld\n", (long)f);
	return 0;
}

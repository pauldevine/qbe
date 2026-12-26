/*
 * phi_jnz_class_probe.c -- a long that is 1 on one side of a branch and 0
 * on the other is not a copy of the branch's condition.  GVN's
 * phicopyref() (copy.c) replaced such a phi by the jnz argument whatever
 * the phi's class.  The argument is a `w`: 16 bits here, so the long's
 * high half was whatever the next register or stack word held.  (amd64
 * took it, its registers' upper halves being clear.)  Found by
 * rustc_codegen_qbe: compiler_builtins' f64 to f32, inlined, rounded an
 * exact tie up, its sticky bit's high half not zero.
 *
 * Each function dirties the registers and the stack with `mix` first.
 */
#include <stdio.h>

long g[4];

long mix(long a, long b)
{
	return (a ^ 0x5A5A5A5AL) + (b | 0x33330000L);
}

long stored(int x, long y, long *p)
{
	long s;

	y = mix(y, y + 1);
	if (x > 3)
		s = 1;
	else
		s = 0;
	p[0] = s;
	p[1] = s | (y & 0x100L);
	p[2] = s << 4;
	return s;
}

long inverted(int x, long y, long *p)
{
	long s;

	y = mix(y, y + 1);
	if (x == 3)
		s = 0;
	else
		s = 1;
	p[3] = y;
	return s;
}

int is_one(int x, long y)
{
	long s;

	y = mix(y, y);
	g[3] = y;
	if (x > 3)
		s = 1;
	else
		s = 0;
	return (s | (y & 0L)) == 1L;
}

int main(void)
{
	int i;
	long r;

	for (i = 2; i < 6; i++) {
		r = stored(i, 0x12345678L * i, g);
		printf("%d: %lx %lx %lx %lx", i, r, g[0], g[1] & 0xFFFFFEFFL, g[2]);
		r = inverted(i, 0x12345678L * i, g);
		printf(" %lx %d\n", r, is_one(i, 0x12345678L * i));
	}
	return 0;
}

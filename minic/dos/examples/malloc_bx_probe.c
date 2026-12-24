/*
 * malloc_bx_probe.c -- libstub's malloc keeps the caller's BX.
 *
 * BX, SI and DI are callee-saved, so a value live across a call may be in
 * one.  libstub.asm's _malloc, which only the .COM pipeline links, used BX
 * without saving it: `y` below became the block's address.
 */

#include <stdio.h>
#include <string.h>

/* as tinyprobe.c's: printf is a stub in a .COM */
static int
dos_write(char *s, int len)
{
	__asm__ volatile (
		"push bx\n\tpush cx\n\tpush dx\n\tmov dx, [bp+4]\n\tmov cx, [bp+6]\n\tmov bx, 1\n\tmov ah, 0x40\n\tint 0x21\n\tpop dx\n\tpop cx\n\tpop bx"
	);
	return 0;
}

static int
f(int x)
{
	int y;
	int *p;

	y = x + 5;
	p = (int *)malloc(10);
	p[0] = y;
	return p[0] * 100 + y;
}

int
main()
{
	char buf[40];
	int i;
	int s;

	s = 0;
	for (i = 1; i < 4; i = i + 1)
		s = s + f(i);
	sprintf(buf, "sum %d\n", s);
	dos_write(buf, strlen(buf));
	return 0;
}

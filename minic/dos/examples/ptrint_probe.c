/* uintptr_t and intptr_t are as wide as a data pointer in every memory model,
 * and hold one without losing its segment.  size_t is 16 bits in all of them.
 * Every digit printed is a 1. */
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

#if SIZE_MAX != 65535U
#error SIZE_MAX
#endif

_Static_assert(sizeof(uintptr_t) == sizeof(void *), "uintptr_t");
_Static_assert(sizeof(intptr_t) == sizeof(void *), "intptr_t");

static int cells[4];
char *text = "segment";

uintptr_t pack(void *p)
{
	return (uintptr_t)p;
}

void *unpack(uintptr_t u)
{
	return (void *)u;
}

int main(void)
{
	int local = 7;
	int *p;
	char *t;
	intptr_t i;

	printf("size   %d%d\n", sizeof(uintptr_t) == sizeof(void *),
		sizeof(intptr_t) == sizeof(void *));
	printf("limits %d%d%d\n", SIZE_MAX == (size_t)-1,
		UINTPTR_MAX == (uintptr_t)-1, INTPTR_MAX > 0);

	p = (int *)unpack(pack(&cells[2]));
	*p = 1234;
	printf("static %d%d\n", p == &cells[2], cells[2] == 1234);
	p = (int *)unpack(pack(&local));
	*p += 1;
	printf("stack  %d%d\n", p == &local, local == 8);
	t = (char *)unpack(pack(text) + 3);
	printf("string %d%d\n", *t == 'm', t[3] == 't');
	i = (intptr_t)&cells[1];
	*(int *)i = 99;
	printf("signed %d\n", cells[1] == 99);
	printf("ptrint_probe done\n");
	return 0;
}

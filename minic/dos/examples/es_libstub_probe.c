/*
 * es_libstub_probe.c - built with --libstub.  In the far-data models an
 * access through a pointer leaves ES at the segment it read; the library's
 * string routines, which write through ES:DI, must not depend on it.
 * Each call here follows such an access.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static char g_a[40];
static char g_c[40];

int
main(void)
{
	char *h;

	h = malloc(40);
	h[0] = 'x';
	strcpy(g_a, "hello");
	h[1] = g_a[1];
	strcat(g_a, " world");
	h[2] = g_a[2];
	strncpy(g_c, g_a, 9);
	h[3] = g_a[3];
	memcpy(h, g_a, 12);
	h[0] = 'J';
	memmove(h + 20, h, 8);
	h[28] = 0;
	h[1] = '-';
	memset(g_c + 1, '*', 3);
	h[11] = 0;
	printf("%s|%s|%s|%s\r\n", g_a, g_c, h, h + 20);
	h[0] = 'K';
	sprintf(g_a, "%s %d %c", h, 42, 'z');
	h[1] = '+';
	printf("%s|%s|%d\r\n", g_a, h, (int)strlen(g_a));
	printf("es_libstub_probe done\n");
	return 0;
}

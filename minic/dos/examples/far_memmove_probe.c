/*
 * far_memmove_probe.c - built with --libstub.  memmove() of overlapping
 * blocks whose pointers have different segments: huge pointers are
 * normalised, and in the other far-data models a program can make such
 * pointers itself.  Each move is compared with one done byte by byte.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static char g_buf[400];
static char g_want[400];

static int
try(int dst, int src, int n, int dseg, int sseg)
{
	char *d, *s;
	int i;

	for (i = 0; i < 400; i++) {
		g_buf[i] = (char)(i * 7 + (i >> 5));
		g_want[i] = g_buf[i];
	}
	for (i = 0; i < n; i++)
		g_want[dst + i] = (char)((src + i) * 7 + ((src + i) >> 5));
	/* the same address, its segment dseg (sseg) less: a huge pointer's
	 * offset is under 16, too small to take from */
	d = (char *)((long)(g_buf + dst) + (long)dseg * 16 - ((long)dseg << 16));
	s = (char *)((long)(g_buf + src) + (long)sseg * 16 - ((long)sseg << 16));
	memmove(d, s, n);
	for (i = 0; i < 400; i++)
		if (g_buf[i] != g_want[i])
			return 1;
	return 0;
}

int
main(void)
{
	static int step[8];
	int i, j, n, bad, all;

	step[0] = 0; step[1] = 1; step[2] = 15; step[3] = 16;
	step[4] = 17; step[5] = 40; step[6] = 99; step[7] = 100;
	bad = 0;
	all = 0;
	for (i = 0; i < 8; i++)
		for (j = 0; j < 4; j++) {
			n = j == 0 ? 0 : j == 1 ? 1 : j == 2 ? 41 : 100;
			bad += try(100 + step[i], 100, n, 0, 0);
			bad += try(100, 100 + step[i], n, 0, 0);
			bad += try(100 + step[i], 100, n, 3, 0);
			bad += try(100 + step[i], 100, n, 0, 3);
			bad += try(100, 100 + step[i], n, 3, 0);
			bad += try(100, 100 + step[i], n, 0, 3);
			all += 6;
		}
	printf("%d moves, %d wrong\r\n", all, bad);
	printf("far_memmove_probe done\n");
	return 0;
}

/*
 * far_offset_probe.c - `p + n` goes into the access, es:[bx+n] (i8086/isel.c,
 * foldfar), only where the 32-bit add would not carry into the segment.
 *
 * back() walks a 65,536-byte block down from its end, which is seg+1:0: the
 * first step down borrows from the segment, so it must stay an add, and the
 * fields then fold onto its result.  fields() reads through one pointer in
 * two blocks and stores what it read through another.
 */

#include <stdio.h>
#include <dos.h>

struct rec {
	int a;
	unsigned char b;
	unsigned char c;
	long d;
	int e;
	int f;
};

static struct rec g_r[3];

static void
fill(struct rec *p, int k)
{
	p->a = k;
	p->b = k + 1;
	p->c = 200;
	p->d = 100000L + k;
	p->e = k * 3;
	p->f = 7;
}

static long
sum(struct rec *p)
{
	return p->a + p->b + p->c + p->d + p->e + p->f;
}

static long
back(struct rec *end, int n)
{
	struct rec *p;
	long s;
	int i;

	p = end;
	for (i = 0; i < n; i++) {
		p = p - 1;
		fill(p, i);
	}
	s = sum(end - 1) + (end - 1)->d + (end - 2)->e;
	p = end;
	for (i = 0; i < n; i++) {
		p--;
		s = s + sum(p);
	}
	return s;
}

static int
fields(struct rec *p, struct rec *q, int t)
{
	int s;

	s = p->e;
	if (t) {
		q->d = p->d;
		q->a = p->f;
		s = s + p->b;
	} else {
		q[1].c = p->c;
		q[1].f = s;
	}
	return s + q->a + p->f + q[1].c;
}

int
main(void)
{
	union REGS r;
	long seg;
	unsigned top;
	char *base;
	int i;

	for (i = 0; i < 3; i++)
		fill(&g_r[i], 10 * i);
	printf("fields %d %d\r\n", fields(&g_r[1], &g_r[0], 1),
		fields(&g_r[0], &g_r[1], 0));
	for (i = 0; i < 3; i++)
		printf("%d %d %d %ld %d %d\r\n", g_r[i].a, g_r[i].b,
			g_r[i].c, g_r[i].d, g_r[i].e, g_r[i].f);

	/* a program is given all of memory: its last 64 KB, from the PSP's
	 * word 2 (the segment past the end), are above the image and stack */
	r.h.ah = 0x62;
	int86(0x21, &r, &r);
	seg = (long)(unsigned)r.x.bx;
	top = *(unsigned *)((seg << 16) + 2);
	if (top < (unsigned)seg + 0x3000) {
		printf("no 64 KB block\r\n");
		return 1;
	}
	seg = (long)(top - 0x1000);
	base = (char *)(seg << 16);
	base[0] = 42;
	printf("back %ld\r\n", back((struct rec *)((seg + 1) << 16), 5000));
	/* the last record, seen from the block's start */
	printf("last %d %d first %d\r\n", *(int *)(base + 65528L),
		*(int *)(base + 65534L), base[0]);
	printf("far_offset_probe done\n");
	return 0;
}

/*
 * const_addr_far_probe.c -- a literal __far address as a memory operand
 * (`*(int __far *)0x004000F0L`), in every memory model.
 *
 * 0040:00F0 to 0040:00FF is the BIOS's area for programs.  Each store through
 * a literal is read back through a volatile pointer variable that holds the
 * same address, and the other way round.  A literal taken for a near address
 * reads or writes DS:00Fx, or reads the number itself.
 * minic writes the far ops itself (loadfb, storefb, ...); a plain load or
 * store at a number is tools/test-dos.sh's run_fixed_addr_probe, and a near
 * literal is const_addr_probe.c.
 */
#include <stdio.h>

struct S { unsigned char a; unsigned char b; int c; long d; };
struct B { unsigned int lo : 3; unsigned int mid : 7; unsigned int hi : 6; };

#define UC(a) (*(unsigned char __far *)(a))
#define IN(a) (*(int __far *)(a))
#define LO(a) (*(long __far *)(a))
#define ST ((struct S __far *)0x004000F0L)
#define BF ((struct B __far *)0x004000F8L)

volatile unsigned char __far *up;
volatile int __far *ip;
volatile long __far *lp;

int main(void)
{
	struct S s;

	up = (volatile unsigned char __far *)0x004000F0L;
	ip = (volatile int __far *)0x004000F2L;
	lp = (volatile long __far *)0x004000F4L;

	*up = 0; *ip = 0; *lp = 0;
	UC(0x004000F0L) = 165;
	IN(0x004000F2L) = 12345;
	LO(0x004000F4L) = 305419896L;
	printf("stores: %d %d %ld\n", (int)*up, *ip, *lp);

	*up = 90; *ip = -12345; *lp = -305419896L;
	printf("loads: %d %d %ld\n", (int)UC(0x004000F0L), IN(0x004000F2L),
		LO(0x004000F4L));
	printf("index: %d\n", (int)((unsigned char __far *)0x00400000L)[0xF0]);

	UC(0x004000F0L)++;
	IN(0x004000F2L) |= 4;
	printf("update: %d %d\n", (int)*up, *ip);

	ST->b = 77;
	ST->c = 4242;
	printf("fields: %d %d %d %ld\n", (int)up[1], *ip, (int)ST->a, ST->d);
	s = *ST;
	printf("copy: %d %d %d %ld\n", (int)s.a, (int)s.b, s.c, s.d);

	IN(0x004000F8L) = 0;
	BF->mid = 100;
	BF->hi = 33;
	printf("bits: %d %d %d\n", (int)BF->lo, (int)BF->mid, (int)BF->hi);
	printf("raw: %u\n", *(unsigned int __far *)0x004000F8L);
	return 0;
}

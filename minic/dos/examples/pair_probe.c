/*
 * pair_probe.c - 32-bit values in register pairs (i8086/pair.c).
 *
 * A pair must live through a call, be a far access's base and be read after
 * it, and give way when more values are live than there are registers; the
 * 16-bit values beside it must keep theirs; and the operation that ends one
 * pair may write another over its two halves, in any order.
 *
 * The golden is the host compiler's: cc -DHOST.
 */

#include <stdio.h>

#ifdef HOST
typedef unsigned int UL;
typedef unsigned short UW;
typedef short W;
#else
typedef unsigned long UL;
typedef unsigned int UW;
typedef int W;
#endif

struct node { UL key; struct node *next; W tag; unsigned char ch; };

static struct node nodes[6];
static UL cells[8];
static UL calls;

static void
show(char *s, UL v)
{
	printf("%s %04x%04x\n", s, (unsigned)(v >> 16) & 0xffff,
		(unsigned)v & 0xffff);
}

/* a call that leaves AX, CX, DX and ES with other values */
static UL
mix(UL a, UL b)
{
	calls = calls + 1;
	return (a ^ (b + 0x12345)) + calls;
}

/* one value lives through the call, then two */
static UL
across(UL *p, UL *q)
{
	UL a, r;
	a = *p + 0x18000;
	r = mix(*q, a);
	return r - a;
}

static UL
across2(UL *p, UL *q)
{
	UL a, b, r;
	a = *p + 0xffff;
	b = *q - 0x10001;
	r = mix(a, b);
	r = r + a;
	*p = b;
	return mix(r, b) - a;
}

/* the base of an access, read after it */
static UL
base(struct node *n)
{
	struct node *m;
	UL k;
	m = n->next;
	k = m->key;
	m->key = k + 1;
	m->tag = m->tag + 3;
	m->ch = (unsigned char)(m->ch + 1);
	n->next = m->next;
	m->next = n;
	return k + n->key;
}

/* three values at once, and four */
static UL
three(UL *p)
{
	UL a, b, c;
	a = p[0];
	b = p[1];
	c = p[2];
	p[0] = b + c;
	p[1] = c - a;
	p[2] = a + b;
	return a - b + c;
}

static UL
four(UL *p)
{
	UL a, b, c, d;
	a = p[0];
	b = p[1];
	c = p[2];
	d = p[3];
	p[0] = b - d;
	p[1] = c + a;
	p[2] = d - b;
	p[3] = a - c;
	return (a + d) - (b + c);
}

/* a 16-bit counter and sum beside them */
static UL
count(UL *p, W n, W step)
{
	UL s, t;
	W i, w;
	s = 0;
	w = 0;
	for (i = 0; i < n; i++) {
		t = p[i];
		s = s + t;
		w = w + step;
		p[i] = s - 1;
	}
	return s + (UW)w;
}

/* the halves change places: a value is made of another's words */
static UL
halves(UL a, UL *p)
{
	UL lo, hi, r;
	lo = (UW)a;
	hi = a >> 16;
	r = (lo << 16) + hi;
	*p = r - a;
	return r;
}

/* the subtrahend's registers become the result's */
static UL
back(UL *p, W n)
{
	UL a, b;
	a = p[0];
	b = p[1];
	while (n > 0) {
		b = a - b;
		a = a + 0x10003;
		a = b - a;
		n = n - 1;
	}
	p[1] = a;
	return b;
}

/* a string through two moving pointers */
static W
copyn(char *d, char *s, W n)
{
	W k;
	k = 0;
	while (n > 0) {
		*d = *s;
		if (*s == 0)
			break;
		d = d + 1;
		s = s + 1;
		k = k + 1;
		n = n - 1;
	}
	return k;
}

/* swapped in a loop */
static UL
fib(W n)
{
	UL a, b, t;
	a = 0;
	b = 1;
	while (n > 0) {
		t = a + b;
		a = b;
		b = t;
		n = n - 1;
	}
	return a;
}

static void
fill(void)
{
	W i;
	UL v;
	v = 0xfffe;
	for (i = 0; i < 8; i++) {
		cells[i] = v;
		v = v + 0xffff8003;
	}
}

static char text[24];

int
main(void)
{
	W i;

	fill();
	show("across", across(&cells[0], &cells[1]));
	show("across2", across2(&cells[2], &cells[3]));
	show("cells2", cells[2]);
	for (i = 0; i < 6; i++) {
		nodes[i].key = cells[i];
		nodes[i].next = &nodes[(i + 1) % 6];
		nodes[i].tag = i;
		nodes[i].ch = (unsigned char)(250 + i);
	}
	show("base", base(&nodes[0]));
	show("base", base(&nodes[1]));
	show("base", base(&nodes[4]));
	for (i = 0; i < 6; i++)
		printf("node %d %d %d %d\n", (int)i, (int)nodes[i].tag,
			(int)nodes[i].ch, (int)(nodes[i].next - nodes));
	fill();
	show("three", three(cells));
	show("four", four(&cells[1]));
	for (i = 0; i < 8; i++)
		show("cell", cells[i]);
	show("count", count(cells, 8, 0x2fff));
	for (i = 0; i < 8; i++)
		show("cell", cells[i]);
	show("halves", halves(0x1234fedc, &cells[5]));
	show("cell5", cells[5]);
	show("back", back(&cells[3], 5));
	show("cell4", cells[4]);
	printf("copyn %d", (int)copyn(text, "pairs of registers", 20));
	printf(" %s\n", text);
	show("fib", fib(40));
	return 0;
}

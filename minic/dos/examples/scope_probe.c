/* Block scope: a variable that hides another of the same name AND type is a
 * different variable, and so are two of one name in blocks that follow each
 * other when they cannot share storage.  minic kept one slot per name and
 * type.  (C-Kermit: sfile()'s parameter x, hidden by an `int k, x;`, was
 * overwritten through &x and the file went out as screen data.) */
#include <stdio.h>
#include <string.h>

static int set(int *p, int v) { *p = v; return v; }

static int hidden_param(int x) { if (x == 0) { int k, x; k = set(&x, 9); x = k; } return x; }

static int
nested(void)
{
	int x = 1, r;
	{
		int x = 2;
		{
			long x = 3L;
			{
				int x = 4;
				r = x;
			}
			r = r * 10 + (int)x;
		}
		r = r * 10 + x;
	}
	return r * 10 + x;
}

static int
for_scope(void)
{
	int i = 7, n = 50, s = 0;
	int *p = &n;

	for (int i = 0, n = i + 3; i < n; i++)
		s += i;
	for (int *p = &s, *q = p + 1; p != q; p++)
		*p += 100;
	if (s)
		for (int i = 0; i < 2; i++)
			s++;
	i = i + 1;		/* the token after that for is this i */
	for (int i = 0; i < 2; i++)
		for (int i = 0; i < 3; i++)
			s++;
	printf("for     %d %d %d %d\n", i, n, s, *p);
	return 0;
}

static int
lists(int x)
{
	int y = 5;
	{
		int y = x, x = 3, z = x + y;	/* y = the parameter */
		return y * 100 + x * 10 + z;
	}
}

struct ring { struct ring *next; int v; };

static int
self(void)
{
	struct ring h;
	h.next = 0; h.v = 1;
	{
		struct ring h = { &h, 2 };
		if (h.next != &h || h.next->v != 2)
			return 0;
	}
	return h.next == 0 && h.v == 1;
}

static int
arrays(int big)
{
	char before[4];
	int i, ok = 1;

	memset(before, 1, sizeof(before));
	if (big) {
		char a[200];
		memset(a, 2, sizeof(a));
		ok = sizeof(a) == 200 && a[199] == 2;
	} else {
		char a[10];
		memset(a, 3, sizeof(a));
		ok = sizeof(a) == 10 && a[9] == 3;
	}
	for (i = 0; i < 4; i++)
		ok = ok && before[i] == 1;
	return ok;
}

static int
statics(int w)
{
	if (w) { static int n = 5; return n++; }
	else { static int n = 9; return n++; }
}

static int one(int a) { return a + 1; }
static int two(int a) { return a + 2; }

static int
pointers(void)
{
	int (*f)(int) = one;
	int r;
	{
		int (*f)(int) = two;
		r = f(1);
	}
	return r * 10 + f(1);
}

static int
proto(int a)
{
	{
		int one(int a);
		a = one(a);
	}
	return a;
}

int
main(void)
{
	printf("param   %d %d\n", hidden_param(0), hidden_param(5));
	printf("nested  %d\n", nested());
	for_scope();
	printf("lists   %d\n", lists(4));
	printf("self    %d\n", self());
	printf("arrays  %d%d\n", arrays(1), arrays(0));
	printf("statics %d", statics(1));
	printf(" %d", statics(0));
	printf(" %d", statics(1));
	printf(" %d\n", statics(0));
	printf("fnptr   %d\n", pointers());
	printf("proto   %d\n", proto(3));
	return 0;
}

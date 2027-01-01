/* localdecl_probe.c : sizeof and its operand, statics with initializers in a
 * function, and array typedefs filled from braces.
 *
 * - `sizeof x` without parentheses, and `sizeof (x)[i]`, `sizeof (x).m`.
 * - `T *p = malloc(sizeof *p)`: p is the new p, also where an older one of
 *   another type is in scope.
 * - `static struct S s = {...};` and `static int (*f)(int) = g, (*h)();`.
 * - `row_t r = {1, 2, 3};` set one element only, and wrote past a local r.
 */
#include <stdio.h>

typedef int row_t[3];
typedef struct rec { char name[6]; int v[10]; long l; } rec_t;
struct S { int a; char *s; int c[2]; };

row_t grow = { 1, 2, (int)3L };
int after = 77;
unsigned asked;
char pool[100];

void *grab(unsigned n) { asked = n; return pool; }
int twice(int x) { return 2 * x; }
int thrice(int x) { return 3 * x; }

int counter(void)
{
	static struct S s = { 10, "ab", { 1, 2 } };
	static int (*f)(int) = twice, (*none)();
	int r;

	r = f(s.a) + s.c[1] + s.s[0] - 'a' + (none == 0);
	s.a++;
	f = thrice;
	{
		static struct S s = { .c = { 5, 6 }, .a = 100 };
		static int (*f)(int) = thrice;
		r += f(s.a) + s.c[0];
		s.a += 100;
	}
	return r;
}

int rows(int n)
{
	static row_t sr = { 7, 8, 9 };
	int before = 55;
	row_t r = { 4, 5 };
	int last = 66;

	sr[0] += n;
	r[0] += n;
	if (n) {
		row_t q = { n, [2] = n + 2 };
		r[2] += q[0] + q[1] + q[2];
	}
	return sr[0] + sr[2] + r[0] + r[1] + r[2] + before + last
		+ (int)sizeof r;
}

int main(void)
{
	char c = 1, ca[7];
	int x = 3, a[5];
	long l = 4;
	rec_t rec, *rp = &rec;
	row_t m[2];

	printf("%d %d %d %d\n", (int)sizeof c, (int)sizeof x, (int)sizeof l,
		(int)sizeof a);
	printf("%d %d %d %d\n", (int)sizeof a / (int)sizeof a[0],
		(int)sizeof *rp->v, (int)sizeof rp->v, (int)sizeof "four");
	printf("%d %d %d\n", (int)(sizeof (int) * 2), (int)(sizeof (x) - 1),
		(int)(sizeof x + 1));
	printf("%d %d %d\n", (int)sizeof (ca)[0], (int)sizeof (rec).name,
		(int)sizeof m[1]);
	x = 3; (void)sizeof x++; printf("x %d\n", x);

	{
		rec_t *p = grab(sizeof *p);
		printf("new %d %d\n", (int)(asked == sizeof(rec_t)), p == (rec_t *)pool);
	}
	{
		long *p = grab(sizeof *p);
		printf("other %u %d\n", asked, p != 0);
		{
			rec_t *p = grab(sizeof(p->v)), *q = grab(2 * sizeof *q);
			printf("inner %d %d\n", p == q, (int)(asked == 2 * sizeof rec));
			p = grab(sizeof p->name);
			printf("name %u\n", asked);
		}
	}
	{
		rec_t *x = grab(sizeof *x);
		int n = sizeof n;
		printf("hides %d %d %d\n", (int)(asked == sizeof rec), x != 0, n);
	}
	printf("static %d", counter()); printf(" %d\n", counter());
	printf("global %d %d %d %d\n", grow[0], grow[1], grow[2], after);
	printf("rows %d", rows(0)); printf(" %d\n", rows(1));
	printf("localdecl_probe done\n");
	return 0;
}

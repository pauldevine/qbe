/* nearfar_probe.c : near pointers become far ones, and live in far memory.
 *
 * In the near-data models a near pointer that is made far, by a cast or
 * without one, needs the data segment (that of the code for a near function);
 * a null pointer stays null.  `T __far **p` and `T * __far *p` differ: p
 * itself is near in the first, and what it points to in the second.  minic
 * used to sign-extend the offset, and to treat a near pointer stored in far
 * memory as a far one.
 *
 * In far data all of it is far, and the output the same.
 */
#include <stdio.h>

struct S { int a; int *q; int b; };
struct F { int a; int __far *fp; char __far *s; };

int g = 11;
int arr[4] = { 1, 2, 3, 4 };
int *nullp;
int __far *sfp = &g;			/* static initializers */
int __far *sfa = &arr[2];
char __far *sfs = "static";
int __far *stab[2] = { &arr[1], &arr[3] };
struct F sf = { 5, &arr[1], "member" };
struct S gs = { 1, &arr[0], 2 };

int get(int __far *p) { return *p; }
int isnull(int __far *p) { return p == 0; }
int __far *ret(int *p) { return p; }
int __far *pick(int c, int __far *f, int *n) { return c ? f : n; }
int __far *pick2(int c, int *n) { return c ? n : (int __far *)0; }
int same(int __far *f, int *n) { return f == n; }
int diff(int __far *f, int *n) { return (int)(f - n); }
int below(int *n, int __far *f) { return n < f; }

void setq(struct S __far *s, int *v) { s->q = v; }
int getq(struct S __far *s) { return *s->q; }
void incq(struct S __far *s) { s->q++; ++s->q; s->q += 1; s->q--; }
int popq(struct S __far *s) { return *s->q++; }
int viapp(int * __far *pp) { return **pp; }
int viafp(int __far **pp) { return **pp; }
void setpp(int * __far *pp, int *v) { *pp = v; }
int __far *memb(struct S __far *s) { return &s->b; }

int k = 0;
int *count(int *p) { k++; return p; }

int main(void)
{
	int i = 7, loc[3];
	int *p = &i;
	int __far *f = (int __far *)p;
	int __far *h;
	int __far *fa[2] = { &g, &i };
	int __far **fpp = &h;
	char __far *s;
	int *np = arr;
	struct S ls;
	struct F lf = { 3, &g, "local" };
	struct S __far *fs = &ls;

	loc[0] = 20; loc[1] = 21; loc[2] = 22;
	printf("cast %d %d\n", *f, *(int __far *)&g);
	*f = 8;
	printf("store %d\n", i);
	h = &g; printf("assign %d\n", *h);
	h = loc; printf("array %d\n", h[2]);
	printf("arg %d %d %d\n", get(p), get(&g), get(arr + 3));
	printf("ret %d\n", *ret(p));
	printf("null %d %d %d %d\n", isnull(nullp), isnull(p),
		ret(nullp) == 0, (int __far *)nullp == 0);
	h = NULL; printf("NULL %d\n", h == NULL);
	printf("cond %d %d %d %d\n", *pick(1, &g, p), *pick(0, &g, p),
		*pick2(1, p), pick2(0, p) == 0);
	printf("same %d %d\n", same(&i, p), same(&g, p));
	printf("diff %d %d\n", diff(&arr[3], arr), below(arr, &arr[1]));
	h = (int __far *)count(p); printf("once %d %d\n", *h, k);

	printf("static %d %d %d %d\n", *sfp, *sfa, *stab[0], *stab[1]);
	s = sfs; printf("chars %c%c\n", s[0], s[5]);
	printf("members %d %c %d %c\n", *sf.fp, sf.s[0], *lf.fp, lf.s[4]);
	printf("items %d %d\n", *fa[0], *fa[1]);

	printf("sizes %d %d\n", (int)(sizeof(int __far **) == sizeof(int *)),
		(int)sizeof(int * __far *));
	h = &g; printf("farpp %d %d\n", **fpp, viafp(&h));
	*fpp = &i; printf("farpp %d\n", *h);

	ls.a = 1; ls.b = 99; ls.q = 0;
	setq(fs, arr);
	printf("setq %d %d %d\n", getq(fs), ls.a, ls.b);
	incq(fs);
	printf("incq %d\n", *ls.q);
	i = popq(fs); printf("popq %d %d\n", i, *ls.q); i = 8;
	printf("memb %d\n", *memb(fs));
	setq(&gs, &i); printf("global %d %d\n", *gs.q, gs.b);
	printf("viapp %d\n", viapp(&np));
	setpp(&np, &g); printf("setpp %d\n", *np);
	printf("nearfar_probe done\n");
	return 0;
}

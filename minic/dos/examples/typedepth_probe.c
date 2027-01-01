/* A type keeps all it says at any depth of pointer.  The packed encoding had
 * 32 bits for it, so flags of the innermost type ran into those of the
 * pointer, or off the end: unsigned T *** looked far, float *** volatile,
 * and the third level of a far pointer was near.
 * Every digit printed is a 1. */
#include <stdio.h>

struct node { int a; long b; unsigned char c; };
typedef float (*ffn)(float);

unsigned int u = 40000U, *pu = &u, **ppu = &pu;
unsigned char uc = 200, *puc = &uc, **ppuc = &puc;
int i = -5, *pi = &i, **ppi = &pi, ***pppi = &ppi;
long l = 100000L, *pl = &l, **ppl = &pl, ***pppl = &ppl;
float f = 2.5f, *pf = &f, **ppf = &pf;
struct node n = { 7, 70000L, 250 }, *pn = &n, **ppn = &pn, ***pppn = &ppn;
int cells[3] = { 11, 22, 33 };

static float twice(float x) { return x + x; }
static float ***deep(float ***p) { return p; }
static unsigned ***udeep(unsigned ***p) { return p; }

/* a callback that returns unsigned char *, and the argument after it */
static unsigned char *pick(int k) { return k ? puc : 0; }
static int call(int a, unsigned char *(*cb)(int), int b)
{
	return a == 1 && b == 2 && *cb(a) == uc;
}

static void sizes(void)
{
	unsigned int ***u3; float ***f3; int ****i4; struct node ****n4;

	printf("sizes %d%d%d%d%d%d%d%d\n",
	    (int)(sizeof(u3) == sizeof(void *)), (int)(sizeof(***u3) == 2),
	    (int)(sizeof(f3) == sizeof(void *)), (int)(sizeof(***f3) == 4),
	    (int)(sizeof(**i4) == sizeof(void *)), (int)(sizeof(****i4) == 2),
	    (int)(sizeof(***n4) == sizeof(void *)),
	    (int)(sizeof(****n4) == sizeof(struct node)));
}

int main(void)
{
	unsigned int ***u3 = &ppu, ****u4 = &u3;
	unsigned char ***c3 = &ppuc, ****c4 = &c3;
	int ****i4 = &pppi, *****i5 = &i4;
	long ****l4 = &pppl;
	float ***f3 = &ppf, ****f4 = &f3;
	struct node ****n4 = &pppn;
	volatile int v = 3, *pv = &v;
	volatile int **ppv = &pv, ***pppv = &ppv;
	ffn fn = twice, *pfn = &fn, **ppfn = &pfn;
	int *row = cells, **prow = &row, ***pprow = &prow;

	sizes();
	printf("unsigned %d%d%d%d\n", ***u3 == 40000U, ****u4 / 2 == 20000U,
	    ***u3 > 1, ****c4 == 200);
	printf("signed %d%d%d\n", ****i4 == -5, *****i5 < 0, ****l4 == 100000L);
	printf("float %d%d%d%d\n", ***f3 == 2.5f, ****f4 * 2 == 5.0f,
	    ***deep(f3) == 2.5f, ***udeep(u3) == 40000U);
	printf("struct %d%d%d\n", (***n4)->a == 7, (***n4)->b == 70000L,
	    (****n4).c == 250);
	printf("volatile %d%d\n", **ppv == 3, ***pppv == 3);
	printf("function %d%d%d\n", (*pfn)(1.5f) == 3.0f,
	    (**ppfn)(2.0f) == 4.0f, call(1, pick, 2));

	****u4 = 50000U; ****c4 = 255; *****i5 -= 10; ****l4 += 1;
	****f4 = 0.5f; (***n4)->b++; ***pppv = 9;
	printf("stores %d%d%d%d%d%d%d\n", u == 50000U, uc == 255, i == -15,
	    l == 100001L, f == 0.5f, n.b == 70001L, v == 9);

	(**pprow)++;
	printf("step %d%d%d\n", ***pprow == 22, (**pprow)[1] == 33,
	    row == &cells[1]);
	printf("typedepth_probe done\n");
	return 0;
}

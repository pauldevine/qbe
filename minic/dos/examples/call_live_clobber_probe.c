#include <stdio.h>

int seen;

void g(int *q)
{
	seen = *q;
	*q = 1000;
}

int f(int *p, int *q)
{
	int x0, x1, x2, x3;
	x0 = p[0];
	x1 = p[1];
	x2 = p[2];
	x3 = p[3];
	*q = x0 + x1 + x2 + x3;
	g(q);
	return p[0] + p[1] + p[2] + p[3] + *q;
}

int main(void)
{
	int a[4];
	int q;
	a[0] = 1; a[1] = 20; a[2] = 300; a[3] = 4000;
	printf("f=%d seen=%d\n", f(a, &q), seen);
	return 0;
}

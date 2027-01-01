/* Variables named like the compiler's own temporaries (t0, t1, ...).  minic
 * called its temporaries %t0, %t1, ... too, and a parameter or a local of
 * that name was mixed up with one of them. */
#include <stdio.h>

int param(int t0) { return t0 + 1; }
int second(int a, int t0) { return a * 10 + t0; }
int swapped(int t1, int t0) { return t1 * 10 + t0; }
long since(long t0) { long now = 1000L; return now >= t0 ? now - t0 : 0L; }

int
local(int m)
{
	int t0, t2, t5;

	t0 = 5;
	t2 = m * 2;
	t5 = t0 + t2;
	return m + t0 + t5;
}

/* C-Kermit's nap(): the local t0 took the place of the parameter m */
long
nap(long m)
{
	long n, t0, at;

	at = m / 10L;
	t0 = at + 1L;
	n = m * 3L;
	return n + t0;
}

int
array(int n)
{
	int t3[4], i, t4 = 0;

	for (i = 0; i < 4; i++)
		t3[i] = n + i;
	for (i = 0; i < 4; i++)
		t4 += t3[i];
	return t4;
}

int
main(void)
{
	printf("param %d %d %d\n", param(41), second(4, 2), swapped(4, 2));
	printf("since %ld\n", since(958L));
	printf("local %d\n", local(7));
	printf("nap %ld\n", nap(500L));
	printf("array %d\n", array(10));
	return 0;
}

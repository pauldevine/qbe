/* A static local is initialized once, whatever constant expression its
 * initializer is: a cast, an address, a sum.  Only bare literals used to be;
 * the rest became an auto variable, set anew by every call.  Also: a string
 * literal is an array of char, indexed by bytes and with a size; and `arr + 1`
 * in any static initializer is the next element, not the next byte. */
#include <stdio.h>

int arr[4] = { 10, 20, 30, 40 };

struct pair { int a; long b; } pairs[3] = { { 1, 2 }, { 3, 4 }, { 5, 6 } };
long longs[3] = { 100000L, 200000L, 300000L };
long *second = longs + 1;
long *last = &longs[3] - 1;
struct pair *third = 2 + pairs;
char *bytes = (char *)(arr + 2) + 0;

int cast(void)
{
	static char *p = (char *)0;
	static long n = (long)-1;

	if (!p)
		p = "set";
	return p[0] == 's' ? (int)++n : -1;
}

int address(void)
{
	static int *p = arr + 1;

	return *p++;
}

int of_static(void)
{
	static int z = -7;
	static int *y = &z;

	(*y)++;
	return z;
}

int sums(void)
{
	static long v = 70000L + 2;
	static float f = 3;
	static unsigned char c = 250 + 4;

	v += 1;
	f = f * 2;
	c++;
	return v == 70003L && f == 6.0f && c == 255 ? 1 : v == 70004L && f == 12.0f && c == 0 ? 2 : 0;
}

int in_block(int k)
{
	if (k) {
		static int *q = &arr[0];
		static int count = 1 + 1, more = 2 * 3;

		q++;
		count++;
		more--;
		return *q + count + more;
	}
	return 0;
}

int main(void)
{
	static int size = sizeof("four\n");
	int i;

	printf("cast %d", cast());
	printf(" %d\n", cast());
	printf("address %d", address());
	printf(" %d\n", address());
	printf("static %d", of_static());
	printf(" %d\n", of_static());
	printf("sums %d", sums());
	printf(" %d\n", sums());
	printf("block %d", in_block(1));
	printf(" %d\n", in_block(1));

	for (i = 0; i < 6; i++)
		printf("%c", "abcdef"[i]);
	for (i = 0; i < 6; i += 3)
		printf(" %.3s", &"SunMon"[i]);
	i = 2;
	printf(" %s %c %c\n", "xyz" + i, *("xyz" + i), (i ? "pq" : "rs")[1]);
	printf("step %ld %ld %ld %d\n", *second, *last, third->b, bytes[0]);
	printf("size %d %d %d\n", size, (int)sizeof("abcd"), (int)sizeof("ab" "\x41\0"));
	return 0;
}

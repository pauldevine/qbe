/* C-Kermit's far heap (minic/dos/ckermit/libc/ck_malloc.c): all of the memory
 * beyond the program.  Built with build-example.sh --ckermit, far data
 * models.  Every digit is a 1. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define BIG 40000U
#define NBIG 5
#define NSMALL 400

static char guard[2000];		/* far data, in front of the heap */
static char *big[NBIG];
static char *small[NSMALL];

static int
filled(char *p, unsigned n, int c)
{
	return p[0] == c && p[n / 2] == c && p[n - 1] == c;
}

int
main(void)
{
	int i, ok, ok2, n;
	char *p, *q, *all[40];

	memset(guard, 7, sizeof(guard));
	ok = 1;
	for (i = 0; i < NBIG; i++) {	/* 200,000 bytes */
		if (!(big[i] = malloc(BIG)))
			ok = 0;
		else
			memset(big[i], 'A' + i, BIG);
	}
	printf("big     %d\n", ok);

	for (i = 0; i < NSMALL; i++) {
		n = i % 50 + 1;
		if (!(small[i] = malloc(n)))
			ok = 0;
		else
			memset(small[i], i & 127, n);
	}
	ok2 = 1;
	for (i = 0; i < NSMALL; i++)
		if (!filled(small[i], i % 50 + 1, i & 127))
			ok2 = 0;
	printf("small   %d%d\n", ok, ok2);

	for (i = 0; i < NSMALL; i += 2)	/* holes; what is left must live */
		free(small[i]);
	for (i = 0; i < NSMALL; i += 2)
		if ((small[i] = malloc(i % 50 + 1)) != NULL)
			memset(small[i], i & 127, i % 50 + 1);
	ok = 1;
	for (i = 0; i < NSMALL; i++)
		if (!small[i] || !filled(small[i], i % 50 + 1, i & 127))
			ok = 0;
	for (i = 0; i < NBIG; i++)
		if (!filled(big[i], BIG, 'A' + i))
			ok = 0;
	printf("reuse   %d\n", ok);

	for (n = 0; n < 40 && (all[n] = malloc(60000U)) != NULL; n++)
		;
	printf("full    %d", n > 0 && n < 40);
	errno = 0;
	printf("%d%d\n", malloc(60000U) == NULL, errno == ENOMEM);
	errno = 0;
	printf("toobig  %d%d\n", malloc(65530U) == NULL, errno == ENOMEM);

	while (n > 0)			/* free everything, in two orders */
		free(all[--n]);
	for (i = 0; i < NBIG; i++)
		free(big[i]);
	for (i = NSMALL - 1; i >= 0; i--)
		free(small[i]);
	free(NULL);
	p = malloc(65000U);		/* only whole again if they joined */
	q = malloc(65000U);
	printf("joined  %d%d", p != NULL, q != NULL);
	for (n = 2; malloc(50000U); n++)
		;
	printf("%d\n", n > 4);

	ok = 1;
	for (i = 0; i < (int)sizeof(guard); i++)
		if (guard[i] != 7)
			ok = 0;
	printf("guard   %d\n", ok);
	return 0;
}

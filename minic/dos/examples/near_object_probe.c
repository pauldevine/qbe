/* `T __near name`: the object stays in DGROUP whatever its size, so assembly
 * can reach it through DS.  Built with --near-globals, which sends objects of
 * 128 bytes and more to a far segment; near_object_probe.asm is the other
 * side.  This is how C-Kermit's interrupt handler shares its ring buffer. */
#include <stdio.h>

volatile unsigned char __near ring[1024];
volatile unsigned int  __near head = 0;
volatile unsigned int  __near tail = 0;
struct rec { int n; char pad[200]; } __near rec = { 1234 };
unsigned char far_big[1024];

/* near_object_probe.asm: store `c` at ring[head++]; return what was there;
 * read rec.n. */
extern int asm_put(int c);
extern int asm_rec(void);

static int
get(void)
{
	int c;

	if (head == tail)
		return -1;
	c = ring[tail];
	tail = (tail + 1) & 1023;
	return c;
}

int
main(void)
{
	static int __near kept[100];
	int i, bad = 0, n = 0;

	for (i = 0; i < 1024; i++) {
		ring[i] = (unsigned char)(i * 7);
		far_big[i] = 0x55;
	}
	for (i = 0; i < 600; i++)
		if (asm_put(i ^ 0x5A) != ((i * 7) & 0xFF))
			bad++;
	printf("asm read C's bytes: bad=%d head=%u\n", bad, head);
	bad = 0;
	while ((i = get()) >= 0) {
		if (i != ((n ^ 0x5A) & 0xFF))
			bad++;
		n++;
	}
	printf("C read asm's bytes: bad=%d n=%d tail=%u\n", bad, n, tail);
	printf("rec %d\n", asm_rec());
	rec.n = -5;
	printf("rec %d\n", asm_rec());
	bad = 0;
	for (i = 0; i < 1024; i++)
		if (far_big[i] != 0x55)
			bad++;
	for (i = 0; i < 100; i++)
		kept[i] = i;
	printf("others: bad=%d kept=%d\n", bad, kept[99]);
	return 0;
}

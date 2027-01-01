/* ck_malloc.c -- malloc for the far data models: all the memory DOS gave the
 * program beyond its own image (dos_libc.c's heap is 8 KB inside DGROUP).
 *
 * The heap is a row of blocks, each a whole number of paragraphs.  A block
 * starts with its size and whether it is in use; the next one follows it, and
 * a block of size 0 ends the row.  Free neighbours are joined when a search
 * passes over them.  A search starts where the last one ended. */
#ifdef FAR_DATA
#include <dos.h>
#include <errno.h>
#include <stddef.h>

struct block {
	unsigned size;		/* in paragraphs, with this header */
	unsigned used;
};
#define HDR sizeof(struct block)
#define BLOCK(seg) ((struct block __far *)MK_FP(seg, 0))

extern char ck_heap_base[];	/* ck_heap.asm */
static unsigned first, rover;

static void heap_init(void)
{
	union REGS r;
	unsigned top;

	r.h.ah = 0x62;			/* the PSP; its word 2 is the end */
	int86(0x21, &r, &r);		/* of the program's memory */
	top = *(unsigned __far *)MK_FP(r.x.bx, 2);
	first = rover = FP_SEG(ck_heap_base);
	BLOCK(first)->size = top - 1 - first;
	BLOCK(first)->used = 0;
	BLOCK(top - 1)->size = 0;
	BLOCK(top - 1)->used = 1;
}

/* Find `need` paragraphs in the blocks from seg up to end (0: the last). */
static unsigned search(unsigned seg, unsigned end, unsigned need)
{
	struct block __far *b;
	struct block __far *n;
	unsigned left;

	while (seg != end) {
		b = BLOCK(seg);
		if (b->size == 0)
			break;
		if (!b->used) {
			for (;;) {
				n = BLOCK(seg + b->size);
				if (n->used)
					break;
				if (rover == seg + b->size)
					rover = seg;
				if (end == seg + b->size)
					end = seg + b->size + n->size;
				b->size += n->size;
			}
			if (b->size >= need) {
				left = b->size - need;
				if (left) {
					n = BLOCK(seg + need);
					n->size = left;
					n->used = 0;
					b->size = need;
				}
				b->used = 1;
				return seg;
			}
		}
		seg += b->size;
	}
	return 0;
}

void *malloc(size_t n)
{
	unsigned need, seg;

	if (n > 0xFFFF - 15 - HDR) {
		errno = ENOMEM;
		return NULL;
	}
	if (!first)
		heap_init();
	need = (n + HDR + 15) >> 4;
	seg = search(rover, 0, need);
	if (!seg)
		seg = search(first, rover, need);
	if (!seg) {
		errno = ENOMEM;
		return NULL;
	}
	rover = seg;
	return (void *)MK_FP(seg, HDR);
}

void free(void *p)
{
	if (p)
		BLOCK(FP_SEG(p))->used = 0;
}
#endif

/* What runs before C-Kermit's main() (minic/dos/ckermit/libc/ck_main.c), and
 * the Watcom runtime calls ckvictor.c makes.  Built with build-example.sh
 * --ckermit, far data models only, with the command line in test-dos.sh; the
 * records below are written as ckvictor.c writes them, and
 * tools/ckermit/fixups.pl turns them into the table.  Every digit is a 1. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <dos.h>

extern char __far * _LpCmdLine;

struct rt_rec {
	unsigned char rtn_type;
	unsigned char priority;
	void (__far * rtn)(void);
};

char order[16];
int norder, hadtail;

static void __far late(void)  { order[norder++] = 'l'; }
static void __far third(void) { order[norder++] = 'c'; _fmode = O_BINARY; }
static void __far fourth(void) { order[norder++] = 'd'; }
static void __far second(void) { order[norder++] = 'b'; }

/* takes --safe out of the command tail, as ckvictor.c does */
static void __far
first(void)
{
	char __far *p = _LpCmdLine;
	char __far *q;
	char *lit = "--safe";

	order[norder++] = 'a';
	for (; *p; p++) {
		for (q = p; *lit && *q == *lit; q++)
			lit++;
		if (!*lit) {
			hadtail = 1;
			while (p < q)
				*p++ = ' ';
			return;
		}
		lit = "--safe";
	}
}

static struct rt_rec __based(__segname("XI")) late_rec =
    { 1, 200, late };
static struct rt_rec __based(__segname("XI")) third_rec =
    { 1, 32, third };
static struct rt_rec __based(__segname("XI")) first_rec = { 1, 0, first };
static struct rt_rec __based(__segname("XI")) fourth_rec =
    { 1, 32, fourth };
static struct rt_rec __based(__segname("XI")) second_rec =
    { 1, 0, second };

volatile unsigned hits;

void __interrupt __far
handler(void)
{
	hits++;
}

int
main(int argc, char **argv)
{
	union REGS r;
	struct SREGS s;
	struct dostime_t t;
	void __far *old;
	void __far *now;
	char buf[8];
	unsigned attr;
	FILE *f;
	long pos;
	int i;

	printf("order   %d %s\n", strcmp(order, "abcdl") == 0, order);
	printf("argv0   %d\n", strlen(argv[0]) > 4 &&
	    strcmp(argv[0] + strlen(argv[0]) - 4, ".EXE") == 0);
	printf("took    %d\n", hadtail);
	for (i = 1; i < argc; i++)
		printf("arg %d   [%s]\n", i, argv[i]);
	printf("argc    %d\n", argv[argc] == NULL);

	old = _dos_getvect(0x61);
	_dos_setvect(0x61, (void __far *)handler);
	now = _dos_getvect(0x61);
	printf("vector  %d", FP_SEG(now) == FP_SEG((void __far *)handler));
	int86(0x61, &r, &r);
	int86(0x61, &r, &r);
	printf("%d", hits == 2);
	_dos_setvect(0x61, old);
	printf("%d\n", _dos_getvect(0x61) == old);

	_disable();
	_enable();
	_dos_gettime(&t);
	printf("time    %d\n", t.hour < 24 && t.minute < 60 && t.second < 60 &&
	    t.hsecond < 100);

	f = fopen("CKSTART.TMP", "w");
	fputs("a\nb\n", f);
	fclose(f);
	attr = 0xFFFF;
	printf("attr    %d", _dos_getfileattr("CKSTART.TMP", &attr) == 0);
	printf("%d", (attr & (_A_SUBDIR | _A_RDONLY)) == 0);
	printf("%d\n", _dos_getfileattr("NOSUCH.TMP", &attr) != 0);

	segread(&s);			/* intdosx: open and read by hand */
	r.w.ax = 0x3D00;
	r.w.dx = FP_OFF("CKSTART.TMP");
	s.ds = FP_SEG("CKSTART.TMP");
	intdosx(&r, &r, &s);
	printf("intdosx %d", !r.w.cflag);
	i = r.w.ax;
	memset(buf, 0, sizeof(buf));
	printf("%d", read(i, buf, 8) == 4);	/* a file is not translated */
	printf("%d\n", strcmp(buf, "a\nb\n") == 0);
	close(i);
	unlink("CKSTART.TMP");

	pos = lseek(1, 0L, SEEK_CUR);	/* stdout is a file; \n became CR LF */
	i = write(1, "x\ny\n", 4);
	pos = lseek(1, 0L, SEEK_CUR) - pos;
	printf("write   %d%d\n", i == 4, pos == 6L);
	return 0;
}

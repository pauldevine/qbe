/* ck_main.c -- what Watcom's startup code does for C-Kermit before main().
 *
 * ckvictor.c registers functions in Watcom's XI table, and they have to run
 * in Watcom's order:
 *
 *   1. _LpCmdLine points to a copy of the DOS command tail.
 *   2. The functions of priority 0 run.  They take the port's own switches
 *      (--safe-server, --rtscts, ...) out of that copy.
 *   3. argv is built from what is left, so C-Kermit never sees them.
 *   4. The functions of lower priority run, and then main().
 *
 * dos_shim.c's main() calls newlibc_test_main(); the program's own main() is
 * compiled as ck_program_main().
 *
 * The far data models only: with near data, a near address converted to
 * __far gets segment 0, and _LpCmdLine is such a pointer. */
#include <dos.h>
#include <stddef.h>

char __far *_LpCmdLine;
int _fmode;		/* set by the program; files are always binary here */

/* ckvictor.c's struct v9k_rt_init.  tools/ckermit/fixups.pl writes the table
 * of them, in source order with a null pointer at the end. */
struct rt_init {
	unsigned char rtn_type;
	unsigned char priority;
	void (*rtn)(void);
};
extern void *ck_xi[];

extern int ck_program_main(int argc, char **argv);

#define PRI_ARGV 1	/* Watcom builds argv at this priority */
#define TAILMAX 127
#define MAXARGS 64	/* 127 characters hold no more words than this */

static char tail[TAILMAX + 1];
static char words[TAILMAX + 2];
static char progname[80];
static char *args[MAXARGS + 2];

/* Run the functions of priority lo..hi: lowest first, then table order. */
static void run_inits(int lo, int hi)
{
	struct rt_init *p;
	int pri, next, i;

	for (pri = lo; pri <= hi; pri = next) {
		next = hi + 1;
		for (i = 0; ck_xi[i]; i++) {
			p = (struct rt_init *)ck_xi[i];
			if (p->priority == pri)
				p->rtn();
			else if (p->priority > pri && p->priority < next)
				next = p->priority;
		}
	}
}

static unsigned psp(void)
{
	union REGS r;

	r.h.ah = 0x62;
	int86(0x21, &r, &r);
	return r.x.bx;
}

static void get_tail(unsigned seg)
{
	unsigned char __far *p = (unsigned char __far *)MK_FP(seg, 0x80);
	int n = p[0], i = 0, j = 0;

	if (n > TAILMAX)
		n = TAILMAX;
	while (i < n && (p[i + 1] == ' ' || p[i + 1] == '\t'))
		i++;
	while (i < n && p[i + 1] != '\r')
		tail[j++] = p[1 + i++];
	tail[j] = 0;
}

/* DOS 3 puts the program's path after the environment: an empty string ends
 * the variables, then a word, then the path. */
static void get_progname(unsigned seg)
{
	unsigned __far *envp = (unsigned __far *)MK_FP(seg, 0x2C);
	char __far *e = (char __far *)MK_FP(*envp, 0);
	int i = 0;

	while (e[0] || e[1])
		e++;
	e += 4;
	while (e[i] && i < (int)sizeof(progname) - 1) {
		progname[i] = e[i];
		i++;
	}
	progname[i] = 0;
}

/* Words are separated by blanks.  Double quotes keep blanks in a word, and
 * \" is a quote character. */
static int split(void)
{
	char *s = tail, *d = words;
	int argc = 1, quoted;

	args[0] = progname;
	for (;;) {
		while (*s == ' ' || *s == '\t')
			s++;
		if (!*s || argc > MAXARGS)
			break;
		args[argc++] = d;
		quoted = 0;
		while (*s && (quoted || (*s != ' ' && *s != '\t'))) {
			if (s[0] == '\\' && s[1] == '"') {
				*d++ = '"';
				s += 2;
			} else if (*s == '"') {
				quoted = !quoted;
				s++;
			} else
				*d++ = *s++;
		}
		*d++ = 0;
	}
	args[argc] = NULL;
	return argc;
}

int newlibc_test_main(int argc, char **argv)
{
	unsigned seg = psp();

	(void)argv;
	get_tail(seg);
	get_progname(seg);
	_LpCmdLine = (char __far *)tail;
	run_inits(0, PRI_ARGV - 1);
	argc = split();
	run_inits(PRI_ARGV, 255);
	return ck_program_main(argc, args);
}

/*
 * dos_libc.c -- the minimal libc fill for the libstub-free DOS-hosted newlibc
 * link (§7n, Phase-6 libstub retirement).
 *
 * Phase 6's end-state retires libstub: a DOS-hosted newlibc program links
 * newlibc's own stdio (printf -> _write -> VFS -> dos_shim INT 21h) plus the
 * irreducible runtime (qbe_rt.asm compiler helpers, dos_syscall.asm INT 21h
 * primitives) -- and NO libstub.  That leaves only the handful of plain libc
 * functions newlibc's portable subset calls but does not define itself
 * (phase-3 normally links newlib's libc.a for these).  THIS toolchain compiles
 * them here -- the whole point of Phase 6 is to build the libc with our own
 * compiler.
 *
 * §7n (snprintf_test + the full small FAT/VFS/ramfs/stdio/block test set):
 * the str/mem family — memcpy / memset / strlen / strcmp / strcpy / memcmp —
 * plus the std-stream FILE objects below.  §7o adds malloc / free (the
 * allocator newlibc itself lacks), backed by newlibc's _sbrk + the BSS heap
 * in minic/dos/heap.asm.  As more tests join the libstub-free path, grow this
 * file with the functions they call (more str/mem, ctype, atoi, ...).
 *
 * Compiled by tools/build-newlibc-test.sh --no-libstub via the normal
 * compile_unit path (small model, shiminc + newlibc headers).
 */

#include <stddef.h>
#include <stdio.h>

/* The std streams.  libstub used to provide _stdin/_stdout/_stderr; without it
 * we define them here.  newlibc's printf family (stream_fd in
 * printf_wrappers.c) only uses pointer identity (fp == stdout) + ->_file, so
 * three distinct one-word FILE objects carrying their fd suffice. */
static FILE shim_stdin_obj  = { 0 };
static FILE shim_stdout_obj = { 1 };
static FILE shim_stderr_obj = { 2 };
FILE *stdin  = &shim_stdin_obj;
FILE *stdout = &shim_stdout_obj;
FILE *stderr = &shim_stderr_obj;

void *memcpy(void *dest, const void *src, size_t n)
{
	char *d = (char *)dest;
	const char *s = (const char *)src;

	while (n--)
		*d++ = *s++;
	return dest;
}

void *memset(void *s, int c, size_t n)
{
	char *p = (char *)s;

	while (n--)
		*p++ = (char)c;
	return s;
}

size_t strlen(const char *s)
{
	size_t n = 0;

	while (s[n])
		n++;
	return n;
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *strcpy(char *dest, const char *src)
{
	char *d = dest;

	while ((*d++ = *src++))
		;
	return dest;
}

int memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *p = (const unsigned char *)a;
	const unsigned char *q = (const unsigned char *)b;

	while (n--) {
		if (*p != *q)
			return (int)*p - (int)*q;
		p++;
		q++;
	}
	return 0;
}

void *memchr(const void *s, int c, size_t n)
{
	const unsigned char *p = (const unsigned char *)s;

	for (; n; n--, p++)
		if (*p == (unsigned char)c)
			return (void *)p;
	return NULL;
}

/* memmove: like memcpy but copies correctly when src/dest overlap.  §7w added
 * it for the libstub-free default (mp_str_int_probe; far-DATA models mangle
 * the call to _far_memmove, bridged in far_stdlib_bridge.asm to this plain
 * _memmove). */
void *memmove(void *dest, const void *src, size_t n)
{
	unsigned char *d = (unsigned char *)dest;
	const unsigned char *s = (const unsigned char *)src;

	if (d == s || n == 0)
		return dest;
	if (d < s) {
		while (n--)
			*d++ = *s++;
	} else {
		d += n;
		s += n;
		while (n--)
			*--d = *--s;
	}
	return dest;
}

/* malloc / free (§7o, Phase-6 libstub retirement).
 *
 * newlibc's portable subset has NO allocator of its own — phase-3 links
 * newlib's libc.a for malloc/free, the same gap dos_libc fills for str/mem.
 * This is the canonical K&R free-list allocator, backed by newlibc's _sbrk
 * (libgloss/syscalls.c), which carves from the BSS heap bracketed by
 * __heap_start / __heap_end (minic/dos/heap.asm).  All near pointers in one
 * DGROUP (small model), so Header* comparisons in free() are a plain 16-bit
 * compare.  --gc-sections drops the whole chain (malloc → _sbrk → heap) from
 * any --no-libstub build that never calls malloc. */

#if !defined(CK_LIBC) || !defined(FAR_DATA)	/* ck_malloc.c has a far heap */
typedef long Align;		/* worst-case alignment for the payload */

union header {
	struct {
		union header *ptr;	/* next free block */
		size_t size;		/* size of this block, in Header units */
	} s;
	Align x;			/* force Header alignment */
};
typedef union header Header;

extern void *_sbrk(ptrdiff_t incr);

void *malloc(size_t nbytes);
void free(void *ap);

static Header base;		/* the empty list to get started */
static Header *freep = NULL;	/* start of the free list */

#define NALLOC 256		/* minimum #units to request from _sbrk */

static Header *morecore(size_t nu)
{
	char *cp;
	Header *up;

	if (nu < NALLOC)
		nu = NALLOC;
	cp = (char *)_sbrk((ptrdiff_t)(nu * sizeof(Header)));
	if (cp == (char *)-1)		/* heap exhausted */
		return NULL;
	up = (Header *)cp;
	up->s.size = nu;
	free((void *)(up + 1));		/* fold the new arena into the list */
	return freep;
}

void *malloc(size_t nbytes)
{
	Header *p, *prevp;
	size_t nunits;

	nunits = (nbytes + sizeof(Header) - 1) / sizeof(Header) + 1;
	if ((prevp = freep) == NULL) {	/* no free list yet */
		base.s.ptr = freep = prevp = &base;
		base.s.size = 0;
	}
	for (p = prevp->s.ptr; ; prevp = p, p = p->s.ptr) {
		if (p->s.size >= nunits) {		/* big enough */
			if (p->s.size == nunits)	/* exact fit */
				prevp->s.ptr = p->s.ptr;
			else {				/* carve the tail */
				p->s.size -= nunits;
				p += p->s.size;
				p->s.size = nunits;
			}
			freep = prevp;
			return (void *)(p + 1);
		}
		if (p == freep)			/* wrapped the free list */
			if ((p = morecore(nunits)) == NULL)
				return NULL;	/* none left */
	}
}

void free(void *ap)
{
	Header *bp, *p;

	if (ap == NULL)
		return;
	bp = (Header *)ap - 1;		/* the block header */
	for (p = freep; !(bp > p && bp < p->s.ptr); p = p->s.ptr)
		if (p >= p->s.ptr && (bp > p || bp < p->s.ptr))
			break;		/* freed block at the arena's start/end */

	if (bp + bp->s.size == p->s.ptr) {	/* coalesce with the upper nbr */
		bp->s.size += p->s.ptr->s.size;
		bp->s.ptr = p->s.ptr->s.ptr;
	} else
		bp->s.ptr = p->s.ptr;

	if (p + p->s.size == bp) {		/* coalesce with the lower nbr */
		p->s.size += bp->s.size;
		p->s.ptr = bp->s.ptr;
	} else
		p->s.ptr = bp;

	freep = p;
}
#else
void *malloc(size_t nbytes);
void free(void *ap);
#endif

/* ===========================================================================
 * §7r (Phase-6 libstub retirement, stevie): the wider libc surface a normal
 * minic program (stevie) calls that the §7n/§7o fill did not yet cover.
 *
 * STRATEGY = match libstub.asm EXACTLY (the equivalence anchor): the
 * libstub-free build must be behavior-identical to the interactively-verified
 * libstub stevie, and the gate diffs one golden across both runtimes.  So the
 * functions libstub implements for real (the str/ctype family, exit) are
 * implemented for real here, and the ones libstub STUBS (atoi -> 0, getc ->
 * -1, getenv -> NULL, system -> 0, signal -> NULL) are stubbed identically.
 * Real atoi/getc/getenv/system would be an IMPROVEMENT over the verified
 * baseline, hence a behavior change the libstub anchor can't validate — a
 * separate future step, NOT this one.  --gc-sections drops any of these a
 * given program never references (the newlibc tests pull none of them).
 * =========================================================================== */

/* ---- string (libstub.asm _strncmp/_strchr/_strrchr/_strcat/_strncpy) ---- */

int strncmp(const char *a, const char *b, size_t n)
{
	while (n) {
		unsigned char ca = (unsigned char)*a;
		unsigned char cb = (unsigned char)*b;
		if (ca != cb)
			return (int)ca - (int)cb;
		if (ca == 0)
			return 0;
		a++;
		b++;
		n--;
	}
	return 0;
}

char *strchr(const char *s, int c)
{
	char ch = (char)c;

	for (;; s++) {
		if (*s == ch)
			return (char *)s;
		if (*s == 0)
			return NULL;
	}
}

char *strrchr(const char *s, int c)
{
	char ch = (char)c;
	const char *last = NULL;

	for (;; s++) {
		if (*s == ch)
			last = s;
		if (*s == 0)
			return (char *)last;
	}
}

char *strcat(char *dest, const char *src)
{
	char *d = dest;

	while (*d)
		d++;
	while ((*d++ = *src++) != 0)
		;
	return dest;
}

char *strncpy(char *dest, const char *src, size_t n)
{
	char *d = dest;

	while (n && *src) {
		*d++ = *src++;
		n--;
	}
	while (n) {		/* pad the remainder with NUL */
		*d++ = 0;
		n--;
	}
	return dest;
}

/* strstr: first occurrence of needle in haystack (NULL if absent).  §7w added
 * it for the libstub-free default — cstrprobe/mediumprobe call it (under a
 * far-DATA model the call mangles to _far_strstr, bridged in
 * far_stdlib_bridge.asm to this plain _strstr).  Matches libstub semantics:
 * an empty needle returns haystack. */
char *strstr(const char *haystack, const char *needle)
{
	if (*needle == 0)
		return (char *)haystack;
	for (; *haystack; haystack++) {
		const char *h = haystack;
		const char *n = needle;
		while (*h && *n && *h == *n) {
			h++;
			n++;
		}
		if (*n == 0)
			return (char *)haystack;
	}
	return NULL;
}

/* ---- ctype (libstub.asm _isalpha/_isdigit/_isspace/_islower/_isupper/
 * _toupper/_tolower); ranges copied byte-for-byte from libstub. ---- */

int isalpha(int c)
{
	return ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) ? 1 : 0;
}

int isdigit(int c)
{
	return (c >= '0' && c <= '9') ? 1 : 0;
}

int isalnum(int c)
{
	return isalpha(c) || isdigit(c);
}

int isspace(int c)
{
	/* libstub: space, or 9..13 (TAB, LF, VT, FF, CR). */
	return (c == ' ' || (c >= 9 && c <= 13)) ? 1 : 0;
}

int islower(int c)
{
	return (c >= 'a' && c <= 'z') ? 1 : 0;
}

int isupper(int c)
{
	return (c >= 'A' && c <= 'Z') ? 1 : 0;
}

int toupper(int c)
{
	return (c >= 'a' && c <= 'z') ? c - 0x20 : c;
}

int tolower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c + 0x20 : c;
}

/* ---- termination ----
 * exit runs the atexit functions, last one first, and passes the status to
 * DOS.  (newlibc's _exit ignores it.) */

#include <dos.h>

#define NATEXIT 32
typedef void (*exit_func)(void);
static exit_func exit_funcs[NATEXIT];
static int nexit_funcs;

int atexit(exit_func func)
{
	if (nexit_funcs == NATEXIT)
		return -1;
	exit_funcs[nexit_funcs++] = func;
	return 0;
}

static void dos_exit(int status)
{
	union REGS r;

	r.h.ah = 0x4C;
	r.h.al = (unsigned char)status;
	int86(0x21, &r, &r);
}

void exit(int status)
{
	exit_func f;

	while (nexit_funcs > 0) {
		f = exit_funcs[--nexit_funcs];
		(*f)();
	}
	dos_exit(status);
	for (;;)
		;
}

/* ---- numbers.  libstub's atoi always returns 0; this one is real, as are
 * getenv and signal below, so stdlib_probe gates them and not the libstub
 * comparison in dos_libc_probe. ---- */

long atol(const char *s)
{
	unsigned long n = 0;
	int neg;

	while (isspace(*s))
		s++;
	neg = *s == '-';
	if (*s == '-' || *s == '+')
		s++;
	while (isdigit(*s))
		n = n * 10 + (*s++ - '0');
	return neg ? -n : n;
}

int atoi(const char *s)
{
	return (int)atol(s);
}

/* ---- FILE functions and stubs that match libstub ---- */


/* getc: the EXE libstub (libstub_to_exe.py) overrides libstub.asm's .COM-path
 * `mov ax,-1` stub with a REAL buffered read, so the .EXE anchor — and stevie's
 * fileio.c getc(f) file-read loop — expect a working getc.  Delegate to
 * newlibc's fgetc (read via fp->_file), which the FAT/VFS tests already gate. */
extern int fgetc(FILE *fp);

int getc(FILE *fp)
{
	return fgetc(fp);
}

/* fflush: a no-op returning 0 — newlibc's _write goes straight to INT 21h
 * (unbuffered), so there is nothing to flush.  Matches libstub's _fflush
 * (xor ax,ax / ret).  §7w added it for the libstub-free default
 * (stdio_far_probe checks `fflush(f) == 0`; far-DATA mangles the call to
 * _far_fflush, bridged in far_stdlib_bridge.asm). */
int fflush(FILE *fp)
{
	(void)fp;
	return 0;
}

#ifndef CK_LIBC		/* minic/dos/ckermit/libc has ftell, chmod, sleep */
/* ftell: returns 0L.  Matches libstub's _ftell stub (xor ax,ax / xor dx,dx /
 * ret) — the EXE anchor and ftell_null_probe both expect a full 32-bit zero
 * (both DX:AX halves cleared; the probe dirties DX via _qbe_huge_add first).
 * ftell is NOT in minic's far_stdlib[], so its name stays plain _ftell in
 * every model (no far bridge needed).  §7w. */
long ftell(FILE *fp)
{
	(void)fp;
	return 0;
}
#endif


int system(const char *cmd)
{
	(void)cmd;
	return 0;		/* libstub _system: mov ax,0 / ret */
}


/* ---- stevie-only surface (referenced by the editor, not the gate probe's
 * core, beyond strcspn).  Real strcspn; the rest match libstub's stubs. ---- */

size_t strcspn(const char *s, const char *reject)
{
	size_t n = 0;
	const char *r;

	for (; *s; s++, n++) {
		for (r = reject; *r; r++)
			if (*s == *r)
				return n;
	}
	return n;
}

#ifndef CK_LIBC
int chmod(const char *path, int mode)
{
	(void)path;
	(void)mode;
	return 0;		/* libstub _chmod: mov ax,0 / ret */
}
#endif

/* remove: the EXE libstub (libstub_to_exe.py) overrides libstub.asm's .COM
 * `mov ax,0` stub with a REAL unlink (returns -1 on a missing file), so match
 * by delegating to newlibc's unlink (libgloss/unlink.c, in the support set). */
extern int unlink(const char *path);

int remove(const char *path)
{
	return unlink(path);
}

/* rename is NOT defined here: newlibc's libgloss/rename.c already provides it
 * (and the medium fat_write tests link rename.c — a dos_libc.c copy would be a
 * duplicate public symbol).  Consumers that need it (stevie) link rename.c. */

char *mktemp(char *template)
{
	return template;	/* libstub _mktemp: returns the template unchanged */
}

/* delay/sleep: libstub stubs them to a bare `ret` (no-op).  stevie calls them
 * for screen pacing / shell-out waits; a no-op is fine on DOSBox/Victor. */
void delay(int ms)
{
	(void)ms;
}

#ifndef CK_LIBC
int sleep(int secs)
{
	(void)secs;
	return 0;
}
#endif

/* bdos(func, dx, al) — Microsoft/Turbo C INT 21h helper: AH=func, AL=al,
 * DX=dx, INT 21h, return AX.  §7w added it for the libstub-free default
 * (dosapi_probe small/medium/large/huge).  Implemented in C over int86 so a
 * single definition gets the right ABI in every model — under medium it
 * far-calls _int86, under a far-DATA model the call mangles to _far_int86 and
 * its &r far pointer is read ES:BX (dos_syscall_far_data.asm); bdos itself is
 * NOT in minic's far_stdlib[] so its name stays plain _bdos in all models.
 * Matches libstub's _bdos observably (AH/AL/DX set, BX = the al-arg word). */

int bdos(int func, int dx, int al)
{
	union REGS r;

	r.x.ax = 0;
	r.x.bx = 0;
	r.x.cx = 0;
	r.x.dx = 0;
	r.h.ah = (unsigned char)func;
	r.h.al = (unsigned char)al;
	r.x.bx = (unsigned short)al;	/* libstub leaves BX = the al-arg word */
	r.x.dx = (unsigned short)dx;
	int86(0x21, &r, &r);
	return r.x.ax;
}

/* ---- environment and signals ---- */

#include <signal.h>

/* What putenv has set, newest first.  It hides DOS's environment, which has
 * no room to grow.  An entry without '=' is a name that was removed. */
struct envvar {
	struct envvar *next;
	char s[2];
};
static struct envvar *env_set;

/* If string e, up to its '=' or end, is name (case ignored): what follows. */
static char *env_match(char *e, const char *name)
{
	while (*name && *name != '=' && toupper(*name) == toupper(*e)) {
		name++;
		e++;
	}
	if ((*name == 0 || *name == '=') && (*e == 0 || *e == '='))
		return e;
	return NULL;
}

/* As in Watcom's library: "NAME=value" sets, "NAME=" and "NAME" remove, and
 * the string is copied. */
int putenv(const char *str)
{
	struct envvar *v, **pp;
	const char *eq = strchr(str, '=');

	if (*str == 0 || eq == str)
		return -1;
	v = (struct envvar *)malloc(sizeof(*v) + strlen(str));
	if (!v)
		return -1;
	strcpy(v->s, str);
	if (eq && eq[1] == 0)
		v->s[eq - str] = 0;
	for (pp = &env_set; *pp; pp = &(*pp)->next)
		if (env_match((*pp)->s, str)) {
			struct envvar *old = *pp;

			*pp = old->next;
			free(old);
			break;
		}
	v->next = env_set;
	env_set = v;
	return 0;
}

/* The DOS environment is a run of NAME=value strings, ended by an empty one,
 * in the segment at PSP:2Ch.  As in Watcom's library, case is ignored in the
 * name.  With near data the value is copied, so the next call overwrites it. */
#define DOSENV_MAX 128

char *getenv(const char *name)
{
	union REGS r;
	char __far *e;
	const char *n;
	struct envvar *v;
	char *set;
	unsigned seg;
#ifndef FAR_DATA
	static char value[DOSENV_MAX];
	int i;
#endif

	if (*name == 0)
		return NULL;
	for (v = env_set; v; v = v->next) {
		set = env_match(v->s, name);
		if (set)
			return *set ? set + 1 : NULL;
	}
	r.h.ah = 0x62;			/* PSP segment in BX */
	int86(0x21, &r, &r);
	seg = *(unsigned __far *)MK_FP(r.x.bx, 0x2C);
	if (seg == 0)
		return NULL;
	e = (char __far *)MK_FP(seg, 0);
	while (*e) {
		n = name;
		while (*n && toupper(*n) == toupper(*e)) {
			n++;
			e++;
		}
		if (*n == 0 && *e == '=') {
			e++;
#ifdef FAR_DATA
			return (char *)e;
#else
			for (i = 0; i < DOSENV_MAX - 1 && e[i]; i++)
				value[i] = e[i];
			value[i] = 0;
			return value;
#endif
		}
		while (*e)
			e++;
		e++;
	}
	return NULL;
}

/* signal/raise, with the behaviour of Watcom's DOS library: a handler runs
 * once and must install itself again, and SIGINT takes over INT 23h (Ctrl-C)
 * while it is not SIG_DFL.  Nothing else raises a signal by itself. */
static __sig_func sig_table[NSIG];	/* 0 = never set, as SIG_DFL */
static unsigned old_int23_off, old_int23_seg;
static int int23_taken;

int raise(int sig)
{
	__sig_func f;

	if (sig < 1 || sig >= NSIG)
		return -1;
	f = sig_table[sig];
	if (f == SIG_IGN)
		return 0;
	if (f == 0 || f == SIG_DFL) {
		if (sig == SIGABRT)
			dos_exit(3);
		return 0;
	}
	signal(sig, SIG_DFL);
	(*f)(sig);
	return 0;
}

/* DOS calls INT 23h with interrupts off, and a handler may not come back
 * (longjmp), so they go on here.  Returning restarts the DOS call. */
void __far __attribute__((interrupt)) int23_isr(void)
{
	__asm__ volatile ("sti");
	raise(SIGINT);
}

typedef void (*isr_func)(void);

static void take_int23(int on)
{
	volatile unsigned __far *ivt;
	union REGS r;
	struct SREGS s;
	isr_func f;
	unsigned long a;

	if (on == int23_taken)
		return;
	segread(&s);
	if (on) {
		ivt = (volatile unsigned __far *)MK_FP(0, 0x23 * 4);
		old_int23_off = ivt[0];
		old_int23_seg = ivt[1];
		f = int23_isr;
		a = (unsigned long)f;
		r.x.dx = (unsigned)a;
		if (sizeof(f) == 4)
			s.ds = (unsigned)(a >> 16);
		else
			s.ds = s.cs;	/* near code: the one code segment */
	} else {
		r.x.dx = old_int23_off;
		s.ds = old_int23_seg;
	}
	int23_taken = on;
	r.x.ax = 0x2523;		/* set vector 23h to DS:DX */
	int86x(0x21, &r, &r, &s);
}

__sig_func signal(int sig, __sig_func func)
{
	__sig_func old;

	if (sig < 1 || sig >= NSIG)
		return SIG_ERR;
	old = sig_table[sig];
	if (old == 0)
		old = SIG_DFL;
	sig_table[sig] = func;
	if (sig == SIGINT)
		take_int23(func != SIG_DFL);
	return old;
}

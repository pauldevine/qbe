/* ck_dos.c -- DOS calls and path handling for the C-Kermit libc fill. */
#include <errno.h>
#include <string.h>
#include "cklibc.h"

static int dos_errno(int code)
{
	switch (code) {
	case 2: case 3: case 15: case 18: return ENOENT;
	case 4:  return EMFILE;
	case 5: case 16: case 19: case 32: case 33: return EACCES;
	case 6:  return EBADF;
	case 8:  return ENOMEM;
	case 17: return EXDEV;
	case 80: return EEXIST;
	}
	return EIO;
}

int ck_int21(union REGS *r, const void *p)
{
	struct SREGS s;
	unsigned long a = (unsigned long)p;

	segread(&s);
	r->x.dx = (unsigned)a;
#ifdef FAR_DATA
	s.ds = (unsigned)(a >> 16);
#endif
	int86x(0x21, r, r, &s);
	if (!r->x.cflag)
		return 0;
	errno = dos_errno(r->x.ax);
	return r->x.ax;
}

#ifdef FAR_DATA		/* dos_syscall.asm has one for near data */
int intdosx(union REGS *in, union REGS *out, struct SREGS *s)
{
	return int86x(0x21, in, out, s);
}
#endif

void _disable(void)
{
	__asm__ volatile("cli");
}

void _enable(void)
{
	__asm__ volatile("sti");
}

void _dos_gettime(struct dostime_t *t)
{
	union REGS r;

	r.h.ah = 0x2C;
	int86(0x21, &r, &r);
	t->hour = r.h.ch;
	t->minute = r.h.cl;
	t->second = r.h.dh;
	t->hsecond = r.h.dl;
}

unsigned _dos_getfileattr(const char *path, unsigned *attr)
{
	union REGS r;
	int rc;

	r.x.ax = 0x4300;
	rc = ck_int21(&r, path);
	if (rc == 0)
		*attr = r.x.cx;
	return rc;
}

void __far *_dos_getvect(unsigned intno)
{
	union REGS r;
	struct SREGS s;

	segread(&s);
	r.x.ax = 0x3500 | (intno & 0xFF);
	int86x(0x21, &r, &r, &s);
	return MK_FP(s.es, r.x.bx);
}

void _dos_setvect(unsigned intno, void __far *handler)
{
	union REGS r;
	struct SREGS s;

	segread(&s);
	r.x.ax = 0x2500 | (intno & 0xFF);
	r.x.dx = FP_OFF(handler);
	s.ds = FP_SEG(handler);
	int86x(0x21, &r, &r, &s);
}

int ck_find(struct ck_find *f, const char *pattern)
{
	union REGS r;
	struct SREGS s;
	unsigned dta, dtaseg;
	int rc;

	segread(&s);
	r.h.ah = 0x2F;			/* the DTA in use, in ES:BX */
	int86x(0x21, &r, &r, &s);
	dta = r.x.bx;
	dtaseg = s.es;

	r.h.ah = 0x1A;
	ck_int21(&r, f);
	r.h.ah = pattern ? 0x4E : 0x4F;
	r.x.cx = FIND_ATTR;
	rc = ck_int21(&r, pattern);

	segread(&s);
	s.ds = dtaseg;
	r.h.ah = 0x1A;
	r.x.dx = dta;
	int86x(0x21, &r, &r, &s);
	return rc;
}

static int slash(int c)
{
	return c == '/' || c == '\\';
}

int ck_path(char *buf, const char *path)
{
	int n;

	if (!path || !*path) {
		errno = ENOENT;
		return -1;
	}
	if (strlen(path) > CK_PATHBUF - 5) {
		errno = ENAMETOOLONG;
		return -1;
	}
	strcpy(buf, path);
	n = strlen(buf);
	while (n > 1 && slash(buf[n - 1]) && buf[n - 2] != ':')
		buf[--n] = 0;
	return n;
}

void ck_glob(char *buf)
{
	int c = buf[strlen(buf) - 1];

	if (!slash(c) && c != ':')
		strcat(buf, "\\");
	strcat(buf, "*.*");
}

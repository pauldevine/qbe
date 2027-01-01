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

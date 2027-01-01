/* ck_dir.c -- directories for C-Kermit. */
#include <dirent.h>
#include <direct.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "cklibc.h"

/* d_first: what readdir has to do next. */
#define ENTRY_READY 1		/* return the entry that is already in *d */
#define FIND_NEXT 0
#define AT_END 2

static void set_entry(DIR *d, struct ck_find *f)
{
	memcpy(d->d_dta, f->state, sizeof(d->d_dta));
	d->d_attr = f->attr;
	d->d_time = f->time;
	d->d_date = f->date;
	d->d_size = ((long)f->size_hi << 16) | f->size_lo;
	strcpy(d->d_name, f->name);
}

/* The first search is done here, so that a missing directory is an error
 * from opendir.  An empty one (a new disk's root) is not. */
DIR *opendir(const char *path)
{
	char pat[CK_PATHBUF];
	struct ck_find f;
	DIR *d;
	int rc;

	if (ck_path(pat, path) < 0)
		return NULL;
	ck_glob(pat);
	rc = ck_find(&f, pat);
	if (rc && rc != DOSERR_NOMORE)
		return NULL;
	d = malloc(sizeof(*d));
	if (!d) {
		errno = ENOMEM;
		return NULL;
	}
	memset(d, 0, sizeof(*d));
	if (rc)
		d->d_first = AT_END;
	else {
		set_entry(d, &f);
		d->d_first = ENTRY_READY;
	}
	return d;
}

struct dirent *readdir(DIR *d)
{
	struct ck_find f;

	if (d->d_first == FIND_NEXT) {
		memcpy(f.state, d->d_dta, sizeof(f.state));
		if (ck_find(&f, NULL))
			d->d_first = AT_END;
		else
			set_entry(d, &f);
	} else if (d->d_first == ENTRY_READY)
		d->d_first = FIND_NEXT;
	return d->d_first == AT_END ? NULL : d;
}

int closedir(DIR *d)
{
	free(d);
	return 0;
}

static int dir_call(int ah, const char *path)
{
	char buf[CK_PATHBUF];
	union REGS r;

	if (ck_path(buf, path) < 0)
		return -1;
	r.h.ah = ah;
	return ck_int21(&r, buf) ? -1 : 0;
}

int mkdir(const char *path)
{
	return dir_call(0x39, path);
}

int rmdir(const char *path)
{
	return dir_call(0x3A, path);
}

/* As in Watcom's library, chdir("B:\\X") does not make B: current. */
int chdir(const char *path)
{
	return dir_call(0x3B, path);
}

char *getcwd(char *buf, size_t size)
{
	char cwd[3 + 64];
	union REGS r;
	struct SREGS s;
	unsigned long a;

	r.h.ah = 0x19;			/* current drive, 0 = A */
	int86(0x21, &r, &r);
	cwd[0] = 'A' + r.h.al;
	cwd[1] = ':';
	cwd[2] = '\\';
	segread(&s);
	a = (unsigned long)(cwd + 3);
#ifdef FAR_DATA
	s.ds = (unsigned)(a >> 16);
#endif
	r.h.ah = 0x47;			/* its directory, to DS:SI */
	r.h.dl = 0;
	r.x.si = (unsigned)a;
	int86x(0x21, &r, &r, &s);
	if (r.x.cflag) {
		errno = ENOENT;
		return NULL;
	}
	if (buf == NULL) {
		if (size <= strlen(cwd))
			size = strlen(cwd) + 1;
		buf = malloc(size);
		if (!buf) {
			errno = ENOMEM;
			return NULL;
		}
	}
	if (strlen(cwd) >= size) {
		errno = ERANGE;
		return NULL;
	}
	return strcpy(buf, cwd);
}

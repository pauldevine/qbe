/* ck_file.c -- files for C-Kermit: stat, attributes, dates, and the parts of
 * stdio that dos_shim.c does not have. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>
#include "cklibc.h"

/* End-of-file and error marks per handle, kept by dos_vfs.c. */
#define NFDS 20
#define FD_EOF 1
#define FD_ERR 2
#define FD_TEXT 4
extern unsigned char dos_fdflags[NFDS];

static int ends_in(const char *s, const char *ext)
{
	int n = strlen(s);

	return n > 4 && strcmp(s + n - 4, ext) == 0;
}

int stat(const char *path, struct stat *st)
{
	char buf[CK_PATHBUF];
	struct ck_find f;
	union REGS r;
	char *base;
	int rc, mode;

	if (ck_path(buf, path) < 0)
		return -1;
	if (strchr(buf, '*') || strchr(buf, '?')) {
		errno = ENOENT;
		return -1;
	}
	base = buf + strlen(buf);
	while (base > buf && base[-1] != '/' && base[-1] != '\\' && base[-1] != ':')
		base--;
	memset(st, 0, sizeof(*st));
	if (buf[1] == ':')
		st->st_dev = (buf[0] & 31) - 1;
	else {
		r.h.ah = 0x19;
		int86(0x21, &r, &r);
		st->st_dev = r.h.al;
	}
	if (*base == 0 || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
		/* A root has no entry of its own, and "." may be one. */
		ck_glob(buf);
		rc = ck_find(&f, buf);
		if (rc && rc != DOSERR_NOMORE)
			return -1;
		memset(&f, 0, sizeof(f));
		f.attr = _A_SUBDIR;
	} else if (ck_find(&f, buf))
		return -1;

	if (f.attr & _A_SUBDIR)
		mode = S_IFDIR | S_IRUSR | S_IXUSR;
	else if (f.attr & 0x40)		/* a device, such as CON */
		mode = S_IFCHR | S_IRUSR;
	else
		mode = S_IFREG | S_IRUSR;
	if (!(f.attr & _A_RDONLY))
		mode |= S_IWUSR;
	if (ends_in(f.name, ".EXE") || ends_in(f.name, ".COM") || ends_in(f.name, ".BAT"))
		mode |= S_IXUSR;
	mode |= (mode & S_IRWXU) >> 3;
	mode |= (mode & S_IRWXG) >> 3;
	st->st_mode = mode;
	st->st_rdev = st->st_dev;
	st->st_nlink = 1;
	st->st_size = ((long)f.size_hi << 16) | f.size_lo;
	st->st_mtime = ck_dostime(f.date, f.time);
	st->st_atime = st->st_mtime;
	st->st_ctime = st->st_mtime;
	st->st_attr = f.attr;
	return 0;
}

/* DOS has one permission to change: read-only or not. */
int chmod(const char *path, mode_t mode)
{
	char buf[CK_PATHBUF];
	union REGS r;
	unsigned old, attr;

	if (ck_path(buf, path) < 0)
		return -1;
	r.x.ax = 0x4300;
	if (ck_int21(&r, buf))
		return -1;
	old = r.x.cx;
	attr = (mode & S_IWUSR) ? old & ~_A_RDONLY : old | _A_RDONLY;
	if (attr == old)
		return 0;
	r.x.ax = 0x4301;
	r.x.cx = attr & ~(_A_SUBDIR | _A_VOLID);
	return ck_int21(&r, buf) ? -1 : 0;
}

/* Remembered only: open() creates every file writable. */
mode_t umask(mode_t mask)
{
	static mode_t cur = 0;
	mode_t old = cur;

	cur = mask & 0777;
	return old;
}

int utime(const char *path, const struct utimbuf *times)
{
	union REGS r;
	unsigned date, tim;
	int fd, rc;

	r.x.ax = 0x3D00;
	if (ck_int21(&r, path))
		return -1;
	fd = r.x.ax;
	ck_todos(times ? times->modtime : time(NULL), &date, &tim);
	r.x.ax = 0x5701;
	r.x.bx = fd;
	r.x.cx = tim;
	r.x.dx = date;
	int86(0x21, &r, &r);
	rc = r.x.cflag ? -1 : 0;
	if (rc)
		errno = EACCES;
	close(fd);
	return rc;
}

int dup2(int fd, int fd2)
{
	union REGS r;

	r.h.ah = 0x46;
	r.x.bx = fd;
	r.x.cx = fd2;
	int86(0x21, &r, &r);
	if (r.x.cflag) {
		errno = EBADF;
		return -1;
	}
	if (fd2 >= 0 && fd2 < NFDS)
		dos_fdflags[fd2] = fd >= 0 && fd < NFDS ?
		    dos_fdflags[fd] & FD_TEXT : 0;
	return fd2;
}

off_t lseek(int fd, off_t off, int whence)
{
	union REGS r;

	r.h.ah = 0x42;
	r.h.al = whence;
	r.x.bx = fd;
	r.x.cx = (unsigned)((unsigned long)off >> 16);
	r.x.dx = (unsigned)off;
	int86(0x21, &r, &r);
	if (r.x.cflag) {
		errno = r.x.ax == 6 ? EBADF : EINVAL;
		return -1;
	}
	return ((long)r.x.dx << 16) | r.x.ax;
}

/* ---- stdio.  A FILE is a handle and nothing is buffered. ---- */

int fseek(FILE *fp, long off, int whence)
{
	if (lseek(fp->_file, off, whence) == -1L)
		return -1;
	if (fp->_file < NFDS)
		dos_fdflags[fp->_file] &= ~FD_EOF;
	return 0;
}

long ftell(FILE *fp)
{
	return lseek(fp->_file, 0L, SEEK_CUR);
}

int feof(FILE *fp)
{
	return fp->_file < NFDS && (dos_fdflags[fp->_file] & FD_EOF) != 0;
}

int ferror(FILE *fp)
{
	return fp->_file < NFDS && (dos_fdflags[fp->_file] & FD_ERR) != 0;
}

void clearerr(FILE *fp)
{
	if (fp->_file < NFDS)
		dos_fdflags[fp->_file] &= FD_TEXT;
}

int fileno(FILE *fp)
{
	return fp->_file;
}

void setbuf(FILE *fp, char *buf)
{
	(void)fp;
	(void)buf;
}

int putc(int c, FILE *fp)
{
	return fputc(c, fp);
}

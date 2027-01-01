/* ck_misc.c -- the rest of what C-Kermit calls. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "cklibc.h"

char *strerror(int e)
{
	switch (e) {
	case 0:       return "No error";
	case ENOENT:  return "No such file or directory";
	case EIO:     return "Input/output error";
	case EBADF:   return "Bad file number";
	case ENOMEM:  return "Not enough memory";
	case EACCES:  return "Permission denied";
	case EEXIST:  return "File exists";
	case EXDEV:   return "Cross-device link";
	case EINVAL:  return "Invalid argument";
	case EMFILE:  return "Too many open files";
	case ENOSPC:  return "No space left on device";
	case ERANGE:  return "Result too large";
	case ENOSYS:  return "Function not implemented";
	case ENAMETOOLONG: return "Filename too long";
	}
	return "Unknown error";
}

void perror(const char *s)
{
	int e = errno;

	if (s && *s)
		fprintf(stderr, "%s: ", s);
	fprintf(stderr, "%s\n", strerror(e));
}

static unsigned seconds(void)		/* within the hour */
{
	union REGS r;

	r.h.ah = 0x2C;
	int86(0x21, &r, &r);
	return r.h.cl * 60 + r.h.dh;
}

/* By the DOS clock, so up to a second short. */
unsigned sleep(unsigned secs)
{
	unsigned last = seconds(), now;

	while (secs) {
		now = seconds();
		if (now != last) {
			last = now;
			secs--;
		}
	}
	return 0;
}

/* No process is ever replaced: C-Kermit calls these only after a fork(),
 * which fails, or for its EXEC command. */
int execl(const char *path, const char *arg0, ...)
{
	(void)path;
	(void)arg0;
	errno = ENOSYS;
	return -1;
}

int execvp(const char *file, char *const argv[])
{
	(void)file;
	(void)argv;
	errno = ENOSYS;
	return -1;
}

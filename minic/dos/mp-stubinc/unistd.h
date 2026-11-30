/* spike stub unistd.h — minimal POSIX I/O surface MicroPython core touches.
 * DOS has no real unistd.h; the eventual port maps these onto INT 21h.
 * Phase 2 libc concern; this shim only needs to satisfy cpp + minic grammar. */
#ifndef _UNISTD_H
#define _UNISTD_H

#include <stddef.h>

typedef long ssize_t;

#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

/* lseek() whence values — POSIX declares these in <unistd.h> as well as
 * <stdio.h>.  py/stream.c uses the bare SEEK_* names and includes only
 * <unistd.h>, so the spike harness needs them here. */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
int close(int fd);
long lseek(int fd, long offset, int whence);
int unlink(const char *path);

#endif /* _UNISTD_H */

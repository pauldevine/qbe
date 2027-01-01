/* cklibc.h -- what the files of the C-Kermit libc fill share.
 *
 * The fill is the part of the library that C-Kermit needs beyond the
 * libstub-free runtime (minic/dos/newlibc).  It is compiled against
 * minic/dos/ckermit/include, because struct stat, struct dirent and off_t
 * differ from shiminc's.  The runtime's own files are then compiled with
 * -DCK_LIBC, which leaves out the functions defined here. */
#ifndef CKLIBC_H
#define CKLIBC_H
#include <stddef.h>
#include <sys/types.h>
#include <dos.h>

/* One directory entry, as INT 21h AH=4Eh/4Fh writes it to the DTA. */
struct ck_find {
	char state[21];
	unsigned char attr;
	unsigned short time;
	unsigned short date;
	unsigned short size_lo;
	unsigned short size_hi;
	char name[13];
	char pad;
};

#define DOSERR_NOMORE 18
#define FIND_ATTR (_A_HIDDEN | _A_SYSTEM | _A_SUBDIR)

/* INT 21h with DS:DX = p.  Returns 0, or DOS's error code with errno set. */
int ck_int21(union REGS *r, const void *p);
/* Find first (pattern given) or next (pattern NULL, f->state from before).
 * The program's own DTA is left alone.  Returns as ck_int21. */
int ck_find(struct ck_find *f, const char *pattern);
/* Copy path without trailing slashes and with room for "\*.*".  Returns its
 * length, or -1 with errno set. */
#define CK_PATHBUF (143 + 1 + 4)
int ck_path(char *buf, const char *path);
/* Append the pattern that matches everything in directory buf. */
void ck_glob(char *buf);

time_t ck_dostime(unsigned date, unsigned time);
void ck_todos(time_t t, unsigned *date, unsigned *time);
#endif

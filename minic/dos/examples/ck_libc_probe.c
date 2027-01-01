/* The libc fill for C-Kermit (minic/dos/ckermit/libc), and what it needs from
 * the DOS runtime.  Built with build-example.sh --ckermit, and with
 * --near-globals under far data, as C-Kermit is: the string literals are then
 * outside DGROUP.  Every digit printed is a 1.
 *
 * DOSBox accepts a file's attributes and date and does not keep them; the
 * probe says so there, and tools/test-victor.sh runs the rest. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <direct.h>
#include <dos.h>
#include <dirent.h>
#include <time.h>
#include <utime.h>
#include <sys/stat.h>

void put(const char *name, const char *text)
{
	FILE *f = fopen(name, "w");

	fputs(text, f);
	fclose(f);
}

int same(const char *a, const char *b)
{
	return strcmp(a, b) == 0;
}

void directories(void)
{
	char home[80], sub[80], small[4];
	struct stat st;
	struct dirent *e;
	DIR *d, *d2;
	int n, files, dirs, inner;

	printf("cwd     %d", getcwd(home, sizeof(home)) == home);
	printf("%d%d", home[1] == ':', home[2] == '\\');
	printf("%d", mkdir("CKDIR/") == 0);
	errno = 0;
	printf("%d%d", mkdir("CKDIR") == -1, errno == EACCES);
	printf("%d", chdir("ckdir\\") == 0);
	getcwd(sub, sizeof(sub));
	printf("%d", same(sub + strlen(sub) - 5, "CKDIR"));
	errno = 0;
	printf("%d%d", getcwd(small, sizeof(small)) == NULL, errno == ERANGE);
	printf("%d", chdir("..") == 0);
	getcwd(sub, sizeof(sub));
	printf("%d", same(sub, home));
	errno = 0;
	printf("%d%d\n", chdir("NOSUCH") == -1, errno == ENOENT);

	put("CKDIR/ONE.TXT", "1");
	put("CKDIR/TWO.TXT", "22");
	mkdir("CKDIR/SUB");
	put("CKDIR/SUB/DEEP.TXT", "333");
	d = opendir("CKDIR");
	printf("readdir %d", d != NULL);
	n = files = dirs = inner = 0;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		n++;
		if (e->d_attr & 0x10)
			dirs += same(e->d_name, "SUB");
		else
			files += e->d_size;
		/* a stat and another search must not disturb this one */
		stat("CKDIR/ONE.TXT", &st);
		d2 = opendir("./CKDIR/SUB/");
		while ((e = readdir(d2)) != NULL)
			inner += same(e->d_name, "DEEP.TXT");
		closedir(d2);
	}
	printf("%d%d%d%d", n == 3, files == 3, dirs == 1, inner == 3);
	printf("%d%d", readdir(d) == NULL, closedir(d) == 0);
	errno = 0;
	printf("%d%d", opendir("NOSUCH") == NULL, errno == ENOENT);
	d = opendir("/");
	printf("%d", d != NULL);
	closedir(d);
	printf("%d%d", rmdir("CKDIR") == -1, unlink("CKDIR/SUB/DEEP.TXT") == 0);
	printf("%d\n", rmdir("CKDIR/SUB/") == 0);
}

/* Does a DOS function that sets a file's attributes or date do so here? */
int keeps_attributes(void)
{
	union REGS r;
	int fd, kept;

	fd = open("CKDIR/ONE.TXT", O_RDWR);
	r.x.ax = 0x5701;
	r.x.bx = fd;
	r.x.cx = 0x1000;
	r.x.dx = 0x2A21;
	int86(0x21, &r, &r);
	r.x.ax = 0x5700;
	r.x.bx = fd;
	int86(0x21, &r, &r);
	kept = r.x.cx == 0x1000 && r.x.dx == 0x2A21;
	close(fd);
	return kept;
}

void attributes(void)
{
	struct stat st;
	struct utimbuf ut;

	ut.actime = ut.modtime = 1000000000UL;		/* 2001-09-09 01:46:40 */
	errno = 0;
	printf("chmod   %d%d", chmod("CKDIR/NO", 0666) == -1, errno == ENOENT);
	printf("%d%d", umask(022) == 0, umask(0) == 022);
	printf("%d\n", utime("CKDIR/NO", &ut) == -1);
	if (!keeps_attributes()) {
		printf("kept    not by this DOS\n");
		return;
	}
	printf("kept    %d", chmod("CKDIR/ONE.TXT", 0444) == 0);
	stat("CKDIR/ONE.TXT", &st);
	printf("%d", (st.st_mode & 0777) == 0444);
	errno = 0;
	printf("%d%d", open("CKDIR/ONE.TXT", O_WRONLY) == -1, errno == EACCES);
	printf("%d", chmod("CKDIR/ONE.TXT", 0666) == 0);
	printf("%d", utime("CKDIR/ONE.TXT", &ut) == 0);
	stat("CKDIR/ONE.TXT", &st);
	printf("%d\n", st.st_mtime == 1000000000UL);
}

void status(void)
{
	struct stat st;
	struct tm *tm;
	static char block[1000];
	FILE *f;
	int i;

	printf("stat    %d%d", stat("ckdir/two.txt", &st) == 0, st.st_size == 2);
	printf("%d%d", S_ISREG(st.st_mode), (st.st_mode & 0777) == 0666);
	tm = localtime(&st.st_mtime);
	printf("%d", tm->tm_year >= 80);
	printf("%d%d%d", stat("CKDIR/", &st) == 0, S_ISDIR(st.st_mode), (st.st_mode & 0111) != 0);
	printf("%d%d", stat(".", &st) == 0, S_ISDIR(st.st_mode));
	printf("%d%d", stat("/", &st) == 0, S_ISDIR(st.st_mode));
	printf("%d%d", stat("CKDIR/..", &st) == 0, S_ISDIR(st.st_mode));
	errno = 0;
	printf("%d%d", stat("CKDIR/NO", &st) == -1, errno == ENOENT);
	printf("%d%d\n", stat("CKDIR/*.TXT", &st) == -1, stat("", &st) == -1);

	/* a size and an offset past 64K */
	f = fopen("CKDIR/BIG.BIN", "w");
	for (i = 0; i < 70; i++) {
		block[0] = i;
		fwrite(block, 1, 1000, f);
	}
	printf("seek    %d", ftell(f) == 70000L);
	fclose(f);
	stat("CKDIR/BIG.BIN", &st);
	printf("%d", st.st_size == 70000L);
	f = fopen("CKDIR/BIG.BIN", "r");
	printf("%d%d", fseek(f, 69000L, SEEK_SET) == 0, fgetc(f) == 69);
	printf("%d%d", fseek(f, -2000L, SEEK_END) == 0, fgetc(f) == 68);
	printf("%d%d\n", lseek(fileno(f), 999L, SEEK_CUR) == 69000L, fgetc(f) == 69);
	fclose(f);
}

void clock_and_dates(void)
{
	static const time_t when[5] = {
		0UL, 951782399UL, 951782400UL, 978307199UL, 4102444799UL
	};
	static const char *const text[5] = {
		"Thu Jan  1 00:00:00 1970\n", "Mon Feb 28 23:59:59 2000\n",
		"Tue Feb 29 00:00:00 2000\n", "Sun Dec 31 23:59:59 2000\n",
		"Thu Dec 31 23:59:59 2099\n"
	};
	struct tm *tm;
	time_t a, b, t;
	int i;

	printf("time    ");
	for (i = 0; i < 5; i++)
		printf("%d", same(asctime(gmtime(&when[i])), text[i]));
	printf("%d", gmtime(&when[3])->tm_yday == 365);
	a = time(NULL);
	b = time(&t);
	printf("%d%d", b == t, b - a <= 2);
	printf("%d", gmtime(&a)->tm_year >= 80);
	sleep(2);
	t = time(NULL) - b;
	printf("%d\n", t >= 1 && t <= 4);

	putenv("TZ=PST8PDT");
	tzset();
	printf("tz      %d%d%d", timezone == 28800L, same(tzname[0], "PST"), daylight);
	tm = localtime(&when[2]);
	printf("%d%d", tm->tm_hour == 16, tm->tm_mday == 28);
	a = time(NULL);
	printf("%d", a - b >= 28800UL && a - b <= 28810UL);
	putenv("TZ=IST-5:30");
	tzset();
	printf("%d%d", timezone == -19800L, daylight == 0);
	putenv("TZ=");
	tzset();
	printf("%d\n", timezone == 0);
}

void streams(void)
{
	char b[8];
	FILE *f;
	int fd, saved;

	put("CKDIR/S.TXT", "ab");
	f = fopen("CKDIR/S.TXT", "r");
	setbuf(f, NULL);
	printf("stdio   %d", fread(b, 1, 2, f) == 2 && !feof(f));
	printf("%d%d%d", fgetc(f) == EOF, feof(f), !ferror(f));
	clearerr(f);
	printf("%d", !feof(f));
	fgetc(f);
	fseek(f, 0L, SEEK_SET);
	printf("%d%d", !feof(f), fgetc(f) == 'a');
	printf("%d%d", putc('x', f) == EOF, ferror(f));		/* read only */
	fclose(f);
	f = fopen("CKDIR/S.TXT", "r");
	printf("%d", !ferror(f) && !feof(f));
	fclose(f);

	fd = open("CKDIR/S.TXT", O_WRONLY | O_TRUNC);
	f = fdopen(fd, "w");
	printf("%d%d", fileno(f) == fd, putc('z', f) == 'z');
	fclose(f);
	f = fopen("CKDIR/S.TXT", "r");
	printf("%d%d", fgetc(f) == 'z', fgetc(f) == EOF);
	fclose(f);
	errno = 0;
	printf("%d%d", open("CKDIR/S.TXT", O_WRONLY | O_CREAT | O_EXCL) == -1, errno == EEXIST);
	printf("%d%d\n", rename("CKDIR/S.TXT", "CKDIR/R.TXT") == 0, fopen("CKDIR/S.TXT", "r") == NULL);

	/* dup2: standard error into a file, with a message from perror */
	fd = open("CKDIR/E.TXT", O_WRONLY | O_CREAT | O_TRUNC, 0666);
	printf("dup2    %d", dup2(fd, 2) == 2);
	close(fd);
	errno = ENOENT;
	perror("one");
	errno = ENOSPC;
	perror("");
	close(2);
	f = fopen("CKDIR/E.TXT", "r");
	printf("%d", fread(b, 1, 5, f) == 5 && strncmp(b, "one: ", 5) == 0);
	fseek(f, 0L, SEEK_END);
	saved = ftell(f);
	fclose(f);
	printf("%d", saved == 5 + 26 + 24);
	errno = 0;
	printf("%d%d\n", dup2(19, 18) == -1, errno == EBADF);
}

void misc(void)
{
	char *av[2];
	static char s[] = "a\0\201c";
	char v[20];
	int i, n;

	printf("putenv  %d", putenv("CKVAR=one") == 0);
	printf("%d%d", same(getenv("ckvar"), "one"), getenv("CKVA") == NULL);
	strcpy(v, "CKVAR=two");
	putenv(v);
	v[6] = 'x';
	printf("%d", same(getenv("CKVAR"), "two"));
	printf("%d", putenv("COMSPEC=mine") == 0 && same(getenv("COMSPEC"), "mine"));
	putenv("COMSPEC=");
	printf("%d", getenv("COMSPEC") == NULL);
	putenv("ckvar");
	printf("%d%d\n", getenv("CKVAR") == NULL, putenv("=x") == -1);

	printf("misc    %d%d", memchr(s, 0201, 4) == s + 2, memchr(s, 'c', 3) == NULL);
	for (i = n = 0; i < 128; i++)
		n += isalnum(i) != 0;
	printf("%d%d", n == 62, isalnum('_') == 0);
	av[0] = "X";
	av[1] = NULL;
	printf("%d%d\n", execvp("X", av) == -1, execl("X", "X", NULL) == -1);
}

void clean_up(void)
{
	unlink("CKDIR/ONE.TXT");
	unlink("CKDIR/TWO.TXT");
	unlink("CKDIR/BIG.BIN");
	unlink("CKDIR/R.TXT");
	unlink("CKDIR/E.TXT");
	printf("rmdir   %d\n", rmdir("CKDIR") == 0);
}

void first(void)
{
	printf("ck_libc_probe done\n");
}

void second(void)
{
	printf("atexit ");
}

int main(void)
{
	atexit(first);
	atexit(second);
	directories();
	status();
	attributes();
	clock_and_dates();
	streams();
	misc();
	clean_up();
	return 0;
}

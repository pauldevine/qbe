/* The parts of dos_libc.c that libstub only has stubs for: atoi, atol, getenv,
 * signal and raise.  Every digit printed is a 1. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <setjmp.h>
#include <dos.h>

jmp_buf env;
int calls, last;

void on_sig(int sig)
{
	calls++;
	last = sig;
}

void leave(int sig)
{
	longjmp(env, sig);
}

unsigned long vector(void)
{
	return *(unsigned long __far *)MK_FP(0, 0x23 * 4);
}

void numbers(void)
{
	printf("atoi   %d%d%d%d%d%d%d\n", atoi("123") == 123, atoi("  -45x9") == -45,
		atoi("+7") == 7, atoi("") == 0, atoi("-") == 0, atoi("x1") == 0,
		atoi("-32768") == -32767 - 1);
	printf("atol   %d%d%d%d\n", atol("65536") == 65536L,
		atol("\t2147483647") == 2147483647L,
		atol("-2147483648") == -2147483647L - 1, atol("-100000") == -100000L);
}

void environment(void)
{
	char *p = getenv("COMSPEC");
	char first;

	printf("getenv %d%d", p != NULL, p && strstr(p, "COMMAND.COM") != NULL);
	first = p ? *p : 0;
	p = getenv("comspec");
	printf("%d", p && *p == first);
	printf("%d%d%d\n", getenv("COMSPE") == NULL, getenv("COMSPECX") == NULL,
		getenv("") == NULL);
}

void signals(void)
{
	union REGS r;
	unsigned long v = vector();
	int i;

	printf("signal %d%d", signal(SIGUSR1, on_sig) == SIG_DFL, raise(SIGUSR1) == 0);
	printf("%d%d", calls == 1, last == SIGUSR1);
	/* one shot */
	raise(SIGUSR1);
	printf("%d%d", calls == 1, signal(SIGUSR1, SIG_IGN) == SIG_DFL);
	printf("%d", signal(SIGUSR1, on_sig) == SIG_IGN);
	printf("%d%d", signal(SIGUSR1, SIG_DFL) == on_sig, signal(99, on_sig) == SIG_ERR);
	printf("%d%d\n", raise(0) == -1, vector() == v);

	/* Ctrl-C arrives as INT 23h */
	signal(SIGINT, on_sig);
	printf("int23  %d", vector() != v);
	r.x.ax = 0;
	int86(0x23, &r, &r);
	printf("%d%d%d", calls == 2, last == SIGINT, vector() == v);
	signal(SIGINT, SIG_IGN);
	int86(0x23, &r, &r);
	printf("%d%d", calls == 2, vector() != v);
	for (i = 0; i < 3; i++) {
		signal(SIGINT, leave);
		if (setjmp(env) == 0) {
			int86(0x23, &r, &r);
			printf("0");
		} else
			printf("1");
	}
	printf("%d\n", vector() == v);
}

int main(void)
{
	numbers();
	environment();
	signals();
	printf("stdlib_probe done\n");
	return 0;
}

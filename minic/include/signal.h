#ifndef _SIGNAL_H
#define _SIGNAL_H

/* The numbers are Open Watcom's, as in minic/dos/ckermit/include/signal.h:
 * dos_libc.c has one signal() for both.  Only Ctrl-C (SIGINT) is raised by the
 * system; the rest come from raise(). */

typedef int sig_atomic_t;
typedef void (*__sig_func)();

#define SIG_IGN  ((__sig_func)1)
#define SIG_DFL  ((__sig_func)2)
#define SIG_ERR  ((__sig_func)3)

#define SIGABRT   1
#define SIGFPE    2
#define SIGILL    3
#define SIGINT    4
#define SIGSEGV   5
#define SIGTERM   6
#define SIGBREAK  7
#define SIGUSR1   8
#define SIGUSR2   9
#define SIGUSR3  10
#define SIGIDIVZ 11
#define SIGIOVFL 12
#define NSIG     13

extern __sig_func signal();
extern int raise();

#endif /* _SIGNAL_H */

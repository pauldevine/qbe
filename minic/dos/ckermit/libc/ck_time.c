/* ck_time.c -- time.h for C-Kermit, over the DOS clock.
 *
 * The DOS clock and file dates are local time.  TZ ("PST8PDT") gives the
 * distance to UTC; without it they are taken to be UTC (Watcom's library
 * assumes EST5EDT).  There are no daylight saving rules: the offset is the
 * standard one all year, so converting to a time_t and back is exact. */
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cklibc.h"

static char tz_std[4] = "UTC";
static char tz_dst[4] = "";
char *tzname[2] = { tz_std, tz_dst };
long timezone = 0;
int daylight = 0;
static int tz_known = 0;

static const int month_start[12] = {
	0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
};

static int digit(int c)
{
	return c >= '0' && c <= '9';
}

static const char *tz_name(char *to, const char *s)
{
	int n = 0;

	for (; *s && !digit(*s) && *s != '-' && *s != '+' && *s != ','; s++)
		if (n < 3)
			to[n++] = *s;
	to[n] = 0;
	return s;
}

void tzset(void)
{
	const char *s = getenv("TZ");
	long unit = 3600, v = 0;
	int neg;

	tz_known = 1;
	strcpy(tz_std, "UTC");
	tz_dst[0] = 0;
	timezone = 0;
	daylight = 0;
	if (!s || !*s)
		return;
	s = tz_name(tz_std, s);
	neg = *s == '-';
	if (*s == '-' || *s == '+')
		s++;
	while (digit(*s)) {		/* hh[:mm[:ss]] */
		v += atoi(s) * unit;
		unit /= 60;
		while (digit(*s))
			s++;
		if (*s == ':')
			s++;
	}
	timezone = neg ? -v : v;
	tz_name(tz_dst, s);
	daylight = tz_dst[0] != 0;
}

static int leap(int y)
{
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static long days_before(int y)		/* from 1970 to the start of y */
{
	return (y - 1970) * 365L + (y - 1969) / 4 - (y - 1901) / 100
		+ (y - 1601) / 400;
}

static time_t local_time(int y, int mon, int d, int h, int min, int sec)
{
	long days = days_before(y) + month_start[mon - 1] + d - 1;

	if (mon > 2 && leap(y))
		days++;
	if (!tz_known)
		tzset();
	return days * 86400UL + h * 3600UL + min * 60UL + sec + timezone;
}

time_t ck_dostime(unsigned date, unsigned time)
{
	int mon = (date >> 5) & 15;
	int d = date & 31;

	if (mon < 1 || mon > 12)	/* no date: DOS writes 0 */
		mon = 1;
	if (d == 0)
		d = 1;
	return local_time(1980 + (date >> 9), mon, d, time >> 11,
		(time >> 5) & 63, (time & 31) * 2);
}

static struct tm *split(unsigned long t)
{
	static struct tm tm;
	unsigned long days = t / 86400UL;
	unsigned long rest = t % 86400UL;
	int y, mon, yday;

	tm.tm_hour = rest / 3600;
	tm.tm_min = rest % 3600 / 60;
	tm.tm_sec = rest % 60;
	tm.tm_wday = (days + 4) % 7;	/* 1970 began on a Thursday */
	y = 1970 + days / 366;
	while (days_before(y + 1) <= (long)days)
		y++;
	yday = days - days_before(y);
	tm.tm_yday = yday;
	mon = 11;
	while (month_start[mon] + (mon > 1 && leap(y)) > yday)
		mon--;
	tm.tm_mday = yday - month_start[mon] - (mon > 1 && leap(y)) + 1;
	tm.tm_mon = mon;
	tm.tm_year = y - 1900;
	tm.tm_isdst = 0;
	return &tm;
}

struct tm *gmtime(const time_t *t)
{
	return split(*t);
}

struct tm *localtime(const time_t *t)
{
	if (!tz_known)
		tzset();
	return split(*t - timezone);
}

/* DOS dates run from 1980 to 2107, in steps of two seconds. */
void ck_todos(time_t t, unsigned *date, unsigned *time)
{
	struct tm *tm = localtime(&t);

	if (tm->tm_year < 80) {
		*date = (1 << 5) | 1;
		*time = 0;
		return;
	}
	*date = ((unsigned)(tm->tm_year - 80) << 9)
		| ((tm->tm_mon + 1) << 5) | tm->tm_mday;
	*time = ((unsigned)tm->tm_hour << 11) | (tm->tm_min << 5)
		| (tm->tm_sec / 2);
}

time_t time(time_t *tp)
{
	union REGS d, c;
	unsigned day;
	time_t t;

	d.h.ah = 0x2A;
	int86(0x21, &d, &d);
	do {				/* midnight may pass between the two */
		day = d.x.dx;
		c.h.ah = 0x2C;
		int86(0x21, &c, &c);
		d.h.ah = 0x2A;
		int86(0x21, &d, &d);
	} while (day != d.x.dx);
	t = local_time(d.x.cx, d.h.dh, d.h.dl, c.h.ch, c.h.cl, c.h.dh);
	if (tp)
		*tp = t;
	return t;
}

char *asctime(const struct tm *tm)
{
	static char buf[32];
	char day[4], mon[4];

	strncpy(day, &"SunMonTueWedThuFriSat"[tm->tm_wday * 3], 3);
	strncpy(mon, &"JanFebMarAprMayJunJulAugSepOctNovDec"[tm->tm_mon * 3], 3);
	day[3] = 0;
	mon[3] = 0;
	sprintf(buf, "%s %s %2d %02d:%02d:%02d %d\n", day, mon, tm->tm_mday,
		tm->tm_hour, tm->tm_min, tm->tm_sec, 1900 + tm->tm_year);
	return buf;
}

char *ctime(const time_t *t)
{
	return asctime(localtime(t));
}

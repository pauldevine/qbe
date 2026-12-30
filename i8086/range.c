#include "all.h"

/* The most a 32-bit value can be, taken as unsigned.
 *
 * What says so: a constant, a widened word, a mask, a shift to the right,
 * `atmost`, by which a frontend states what it knows (that a slice has no
 * more elements than fit in a segment), and the branches a block lies behind:
 * where `k < n` holds, k is less than the most n can be.  Then `k + 1` does
 * not carry, and a loop's counter is as small as its bound.
 *
 * A phi starts at 0 and grows, by steps that soon end, until every definition
 * agrees; what an unsigned sum can be is unknown as soon as it may wrap.
 *
 * A value that is made of another by taking away alone, on every way round a
 * loop, is no more than that one: `len - rest` does not borrow. */

#define ANY 0xffffffffull

enum { Climb = 3, Rounds = 60, Depth = 64 };

typedef struct Range Range;

struct Range {
	uint64_t max;
	Ref top;	/* a value it is at most, itself if none other is
			 * known; R before any definition was seen */
	Ins *def;
};

static Range *rng;
static uint nrng;

static int
value(Ref r, Fn *fn)
{
	return rtype(r) == RTmp && !isreg(r) && r.val < nrng
	    && fn->tmp[r.val].cls == Kl && fn->tmp[r.val].ndef == 1
	    && fn->tmp[r.val].slot == -1;
}

static int
isnum(Ref r, uint64_t *v, Fn *fn)
{
	if (rtype(r) != RCon || fn->con[r.val].type != CBits)
		return 0;
	*v = (uint32_t)fn->con[r.val].bits.i;
	return 1;
}

static uint64_t
most(Ref r, Fn *fn)
{
	uint64_t v;

	if (isnum(r, &v, fn))
		return v;
	return value(r, fn) ? rng[r.val].max : ANY;
}

/* What a branch says: a <= b, or a < b if strict; or that a is not 0. */
typedef struct Fact Fact;

struct Fact {
	Ref a, b;
	int strict;
	int nonzero;
};

/* What holds on the way from p to s; the number of facts. */
static int
facts(Blk *p, Blk *s, Fact f[2], Fn *fn)
{
	Ins *i;
	Ref a, b, r;
	uint64_t v;
	int k, c;

	if (p->jmp.type != Jjnz || p->s1 == p->s2 || rtype(p->jmp.arg) != RTmp
	 || isreg(p->jmp.arg) || p->jmp.arg.val >= nrng
	 || fn->tmp[p->jmp.arg.val].ndef != 1)
		return 0;
	i = rng[p->jmp.arg.val].def;
	if (!i || !iscmp(i->op, &k, &c) || k != Kl)
		return 0;
	if (s == p->s2)
		iscmp(cmpwlneg(i->op), &k, &c);
	a = i->arg[0];
	b = i->arg[1];
	switch (c) {
	case Ciugt:
	case Ciuge:
		r = a;
		a = b;
		b = r;
		c = c == Ciugt ? Ciult : Ciule;
		/* fallthrough */
	case Ciult:
	case Ciule:
		f[0] = (Fact){a, b, c == Ciult, 0};
		return 1;
	case Cieq:
		f[0] = (Fact){a, b, 0, 0};
		f[1] = (Fact){b, a, 0, 0};
		return 2;
	case Cine:
		if (isnum(a, &v, fn))
			a = b;
		else if (!isnum(b, &v, fn))
			return 0;
		if (v != 0)
			return 0;
		f[0] = (Fact){a, R, 0, 1};
		return 1;
	}
	return 0;
}

/* The most r is, given f. */
static uint64_t
bounded(Ref r, uint64_t max, Fact *f, Fn *fn)
{
	Ins *i;
	uint64_t m, d;

	if (f->nonzero)
		return max;
	m = most(f->b, fn);
	if (f->strict && m > 0)
		m--;
	d = 0;
	if (!req(f->a, r)) {
		/* r + d < n says as much of r, where the sum does not wrap */
		if (!value(f->a, fn))
			return max;
		i = rng[f->a.val].def;
		if (!i || i->op != Oadd || !req(i->arg[0], r)
		 || !isnum(i->arg[1], &d, fn) || rng[r.val].max + d > ANY)
			return max;
	}
	m = m > d ? m - d : 0;
	return m < max ? m : max;
}

/* The most r is at the end of block b, or anywhere in it if r comes before
 * it; with s, on the way from b to s. */
static uint64_t
mostat(Ref r, Blk *b, Blk *s, Fn *fn)
{
	Fact f[2];
	uint64_t max;
	int n, k;

	max = most(r, fn);
	if (!value(r, fn))
		return max;
	if (s)
		for (n = facts(b, s, f, fn); n-- > 0;)
			max = bounded(r, max, &f[n], fn);
	for (k = 0; b && k < Depth; b = b->idom, k++)
		if (b->npred == 1)
			for (n = facts(b->pred[0], b, f, fn); n-- > 0;)
				max = bounded(r, max, &f[n], fn);
	return max;
}

static Ref
topof(Ref r, Fn *fn)
{
	return value(r, fn) ? rng[r.val].top : r;
}

/* Whether a >= b in block blk. */
static int
notless(Ref a, Ref b, Blk *blk, Fn *fn)
{
	Fact f[2];
	Ref r;
	Ins *i;
	uint64_t v, w;
	int n, k;

	if (value(b, fn)) {
		for (r = a; value(r, fn); r = i->arg[0]) {
			i = rng[r.val].def;
			if (!i || (i->op != Ocopy && i->op != Oatmost))
				break;
		}
		if (req(topof(b, fn), R) || req(topof(b, fn), r))
			return 1;
	}

	for (k = 0; blk && k < Depth; blk = blk->idom, k++) {
		if (blk->npred != 1)
			continue;
		for (n = facts(blk->pred[0], blk, f, fn); n-- > 0;) {
			if (f[n].nonzero) {
				if (req(f[n].a, a) && isnum(b, &v, fn) && v <= 1)
					return 1;
				continue;
			}
			if (!req(f[n].b, a))
				continue;
			if (req(f[n].a, b))
				return 1;
			if (isnum(b, &v, fn) && isnum(f[n].a, &w, fn)
			 && v <= w + f[n].strict)
				return 1;
		}
	}
	return 0;
}

static uint64_t
result(Ins *i, Blk *b, Fn *fn)
{
	uint64_t x, y, v;

	switch (i->op) {
	case Oextub:
	case Oloadub:
		return 0xff;
	case Oextuh:
	case Oextuw:
	case Oloaduh:
		return 0xffff;
	}
	if (KBASE(i->cls) != 0)
		return ANY;
	x = mostat(i->arg[0], b, 0, fn);
	switch (i->op) {
	case Ocopy:
		return x;
	case Osub:
		if (!notless(i->arg[0], i->arg[1], b, fn))
			return ANY;
		if (isnum(i->arg[1], &v, fn))
			return x > v ? x - v : 0;
		return x;
	case Oshr:
		if (!isnum(i->arg[1], &v, fn))
			return x;
		return x >> (v & 31);
	case Oshl:
		if (!isnum(i->arg[1], &v, fn))
			return ANY;
		x <<= v & 31;
		return x < ANY ? x : ANY;
	}
	y = mostat(i->arg[1], b, 0, fn);
	switch (i->op) {
	case Oatmost:
	case Oand:
		return x < y ? x : y;
	case Oadd:
		return x + y < ANY ? x + y : ANY;
	case Omul:
		return x * y < ANY ? x * y : ANY;
	case Oudiv:
		if (isnum(i->arg[1], &v, fn) && v > 0)
			return x / v;
		return x;
	case Ourem:
		return y > 0 && y - 1 < x ? y - 1 : x;
	case Oor:
	case Oxor:
		for (x |= y; x & (x + 1);)
			x |= x >> 1;
		return x;
	}
	return ANY;
}

static uint64_t
joined(Phi *p, Fn *fn)
{
	uint64_t m, v;
	uint a;
	Blk *b;

	m = 0;
	b = fn->rpo[fn->tmp[p->to.val].bid];
	for (a = 0; a < p->narg; a++) {
		v = mostat(p->arg[a], p->blk[a], b, fn);
		if (v > m)
			m = v;
	}
	return m;
}

static Ref
joinedtop(Phi *p, Fn *fn)
{
	Ref r, t;
	uint a;

	r = R;
	for (a = 0; a < p->narg; a++) {
		t = topof(p->arg[a], fn);
		if (req(t, R) || req(t, p->to))
			continue;
		if (!req(r, R) && !req(r, t))
			return p->to;
		r = t;
	}
	if (value(r, fn) && !dom(fn->rpo[fn->tmp[r.val].bid],
	                         fn->rpo[fn->tmp[p->to.val].bid]))
		return p->to;
	return r;
}

static Ref
resulttop(Ins *i, Blk *b, Fn *fn)
{
	if (value(i->arg[0], fn)
	 && (i->op == Ocopy || i->op == Oatmost
	  || (i->op == Osub && notless(i->arg[0], i->arg[1], b, fn))))
		return topof(i->arg[0], fn);
	return i->to;
}

/* to's top is t now; whether that is news.  It is given up for to itself as
 * soon as two disagree. */
static int
settop(Ref to, Ref t)
{
	Ref *p;

	p = &rng[to.val].top;
	if (req(t, R) || req(t, *p) || req(*p, to))
		return 0;
	*p = req(*p, R) ? t : to;
	return 1;
}

/* The next step above m: a bound some `atmost` names, a word, anything. */
static uint64_t
step(uint64_t m, uint64_t named)
{
	return m <= named ? named : m <= 0xffff ? 0xffff : ANY;
}

/* Needs rpo and pred; fills idom. */
void
i8086_range(Fn *fn)
{
	Blk *b;
	Ins *i;
	Phi *p;
	Range *r;
	uint64_t m, named;
	uint n;
	int ch, round;

	nrng = fn->ntmp;
	rng = emalloc(nrng * sizeof rng[0]);
	filldom(fn);
	named = 0;
	for (b = fn->start; b; b = b->link) {
		for (p = b->phi; p; p = p->link)
			fn->tmp[p->to.val].bid = b->id;
		for (i = b->ins; i < &b->ins[b->nins]; i++) {
			if (rtype(i->to) == RTmp && !isreg(i->to)) {
				rng[i->to.val].def = i;
				fn->tmp[i->to.val].bid = b->id;
			}
			if (i->op == Oatmost && isnum(i->arg[1], &m, fn)
			 && m <= 0xffff && m > named)
				named = m;
		}
	}
	for (round = 0, ch = 1; ch && round < Rounds; round++) {
		ch = 0;
		for (n = 0; n < fn->nblk; n++) {
			b = fn->rpo[n];
			for (p = b->phi; p; p = p->link) {
				if (!value(p->to, fn))
					continue;
				r = &rng[p->to.val];
				ch |= settop(p->to, joinedtop(p, fn));
				m = joined(p, fn);
				if (m > r->max) {
					r->max = round < Climb ? m : step(m, named);
					ch = 1;
				}
			}
			for (i = b->ins; i < &b->ins[b->nins]; i++) {
				if (!value(i->to, fn))
					continue;
				r = &rng[i->to.val];
				ch |= settop(i->to, resulttop(i, b, fn));
				m = result(i, b, fn);
				if (m > r->max) {
					r->max = m;
					ch = 1;
				}
			}
		}
	}
	if (ch)
		for (n = 0; n < nrng; n++)
			rng[n].max = ANY;
}

/* The most r is where block b reads it. */
uint64_t
i8086_most(Ref r, Blk *b, Fn *fn)
{
	return mostat(r, b, 0, fn);
}

/* What defines r, if one instruction does. */
Ins *
i8086_rangedef(Ref r, Fn *fn)
{
	return value(r, fn) ? rng[r.val].def : 0;
}

/* r is no more than what bounds to, which is made of it. */
void
i8086_rangeis(Ref r, Ref to)
{
	if (rng[to.val].max < rng[r.val].max)
		rng[r.val].max = rng[to.val].max;
}

void
i8086_rangeend(void)
{
	free(rng);
	rng = 0;
	nrng = 0;
}

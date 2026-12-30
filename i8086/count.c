#include "all.h"

/* Loops that count up to a limit.
 *
 * `i < n` of 32 bits is `cmp` and `sbb`.  Where i begins at 0 and each step to
 * i + 1 lies behind the test, i never passes n, and the test is `i != n`:
 * different low words decide that alone.
 *
 * i is a phi of block h whose arguments are 0, i, and i + 1 from blocks the
 * test's true edge dominates.  n is one value from h to the test and back: it
 * is a constant, or its block dominates h strictly, so any path that makes a
 * new n enters h afresh and then passes the test again before it steps.
 * Hence i <= n (unsigned) at h, and wherever i is read. */

/* The phi of block *h that r is. */
static Phi *
phiof(Ref r, Blk **h, Fn *fn)
{
	Phi *p;

	if (rtype(r) != RTmp || r.val < Tmp0 || fn->tmp[r.val].def)
		return 0;
	*h = fn->rpo[fn->tmp[r.val].bid];
	for (p = (*h)->phi; p; p = p->link)
		if (req(p->to, r))
			return p;
	return 0;
}

static int
isbits(Ref r, uint32_t v, Fn *fn)
{
	return rtype(r) == RCon && fn->con[r.val].type == CBits
	    && (uint32_t)fn->con[r.val].bits.i == v;
}

/* Whether i, not above n where the loop is entered, stays so when only blocks
 * under s, the test's true successor, step it. */
static int
counts(Ref i, Ref n, Blk *s, Fn *fn)
{
	Blk *h;
	Phi *p;
	Ins *d;
	Ref a;
	uint k;

	p = phiof(i, &h, fn);
	if (!p || p->cls != Kl)
		return 0;
	if (rtype(n) == RCon) {
		/* a low word of 0 is not compared for an order (emitcmp()) */
		if (fn->con[n.val].type != CBits
		 || (fn->con[n.val].bits.i & 0xFFFF) == 0)
			return 0;
	} else if (rtype(n) != RTmp || n.val < Tmp0
	 || !sdom(fn->rpo[fn->tmp[n.val].bid], h))
		return 0;
	for (k = 0; k < p->narg; k++) {
		a = p->arg[k];
		if (isbits(a, 0, fn))
			continue;
		if (req(a, i) && dom(h, p->blk[k]))
			continue;
		if (rtype(a) != RTmp || !(d = fn->tmp[a.val].def)
		 || d->op != Oadd || d->cls != Kl
		 || !((req(d->arg[0], i) && isbits(d->arg[1], 1, fn))
		   || (req(d->arg[1], i) && isbits(d->arg[0], 1, fn)))
		 || !dom(s, p->blk[k]))
			return 0;
	}
	return 1;
}

/* After low.c, for which `i < n` bounds i: what is 32 bits wide there stays so.
 * Needs rpo dom pred. */
void
i8086_count(Fn *fn)
{
	Blk *b, *s;
	Ins *c;
	Phi *p;
	Ref i, n;
	int lt;

	/* not filluse(), which forgets the class of a fast local's address */
	for (b = fn->start; b; b = b->link) {
		for (p = b->phi; p; p = p->link) {
			fn->tmp[p->to.val].def = 0;
			fn->tmp[p->to.val].bid = b->id;
		}
		for (c = b->ins; c < &b->ins[b->nins]; c++)
			if (rtype(c->to) == RTmp) {
				fn->tmp[c->to.val].def = c;
				fn->tmp[c->to.val].bid = b->id;
			}
	}
	for (b = fn->start; b; b = b->link) {
		if (b->jmp.type != Jjnz || rtype(b->jmp.arg) != RTmp
		 || b->s1 == b->s2 || !(c = fn->tmp[b->jmp.arg.val].def))
			continue;
		switch (c->op) {
		case Ocultl:
		case Ocugel:
			i = c->arg[0];
			n = c->arg[1];
			break;
		case Ocugtl:
		case Oculel:
			i = c->arg[1];
			n = c->arg[0];
			break;
		default:
			continue;
		}
		lt = c->op == Ocultl || c->op == Ocugtl;
		s = lt ? b->s1 : b->s2;
		if (s->npred == 1 && counts(i, n, s, fn))
			c->op = lt ? Ocnel : Oceql;
	}
}

#include "all.h"

/* What a loop works out for its exits alone is worked out at the exits.
 *
 * gvn.c makes one of equal computations, and gcm.c puts it where all its
 * readers can see it: for `len - rest`, which each way out of a search returns,
 * in the search's loop, at every turn, with a register held for it.
 *
 * Such an instruction is copied into each block that reads it.  Its operands
 * then live as long as it did, so at most one of them is a temporary that may
 * need a register: the others are constants, or parameters, which have their
 * places in memory. */

enum { MaxCopies = 16 };

static int
cheap(Ins *i)
{
	if (i->cls != Kw && i->cls != Kl)
		return 0;
	switch (i->op) {
	case Oadd: case Osub: case Oaddfo: case Osubfo:
	case Oand: case Oor: case Oxor:
	case Oextsb: case Oextub: case Oextsh: case Oextuh:
	case Oextsw: case Oextuw: case Oatmost:
		return 1;
	}
	return 0;
}

static int
isparam(Ref r, Fn *fn)
{
	Ins *i;

	if (rtype(r) != RTmp || isreg(r) || fn->tmp[r.val].ndef != 1)
		return 0;
	i = fn->tmp[r.val].def;
	if (i && i->op == Oatmost && rtype(i->arg[0]) == RTmp
	 && !isreg(i->arg[0]))
		i = fn->tmp[i->arg[0].val].def;
	return i && i->op == Oload && rtype(i->arg[0]) == RSlot;
}

/* The blocks that read t, all less deep in loops than b, into at[]; their
 * number, or 0 if there is another reader. */
static int
readers(Tmp *t, Ref r, Blk *b, Blk *at[MaxCopies], Fn *fn)
{
	Blk *s;
	Use *u;
	Phi *p;
	uint a;
	int n, k;

	n = 0;
	for (u = t->use; u < &t->use[t->nuse]; u++) {
		p = u->type == UPhi ? u->u.phi : 0;
		for (a = 0; a < (p ? p->narg : 1); a++) {
			if (p && !req(p->arg[a], r))
				continue;
			s = p ? p->blk[a] : fn->rpo[u->bid];
			if (s->loop >= b->loop)
				return 0;
			for (k = 0; k < n && at[k] != s; k++)
				;
			if (k == n) {
				if (n == MaxCopies)
					return 0;
				at[n++] = s;
			}
		}
	}
	return n;
}

static void
rename1(Ref *r, Ref from, Ref to)
{
	if (req(*r, from))
		*r = to;
}

/* Put a copy of i, which makes r, at the start of s, for what s reads. */
static void
copyto(Blk *s, Ins i, Ref r, Fn *fn)
{
	Blk **sb;
	Phi *p;
	Ins *j;
	uint a;

	i.to = newtmp("sink", i.cls, fn);
	for (j = s->ins; j < &s->ins[s->nins]; j++) {
		rename1(&j->arg[0], r, i.to);
		rename1(&j->arg[1], r, i.to);
	}
	rename1(&s->jmp.arg, r, i.to);
	for (sb = (Blk*[3]){s->s1, s->s2, 0}; *sb; sb++)
		for (p = (*sb)->phi; p; p = p->link)
			for (a = 0; a < p->narg; a++)
				if (p->blk[a] == s)
					rename1(&p->arg[a], r, i.to);
	curi = &insb[NIns];
	for (j = &s->ins[s->nins]; j-- > s->ins;)
		emiti(*j);
	emiti(i);
	idup(s, curi, &insb[NIns]-curi);
}

/* Needs rpo and use; leaves both use and def to be filled again. */
void
i8086_sink(Fn *fn)
{
	Blk *b, *at[MaxCopies];
	Ins i, *p;
	uint n, j;
	int k, m, a, held, ch;

	fillloop(fn);
	do {
		ch = 0;
		for (n = fn->nblk; n-- > 0;) {
			b = fn->rpo[n];
			for (j = b->nins; j-- > 0;) {
				i = b->ins[j];
				if (b->loop <= 1 || !cheap(&i) || rtype(i.to) != RTmp
				 || isreg(i.to) || fn->tmp[i.to.val].ndef != 1)
					continue;
				held = 0;
				for (a = 0; a < 2; a++)
					held += rtype(i.arg[a]) == RTmp && !req(i.arg[a], R)
					     && !isparam(i.arg[a], fn);
				if (held > 1 || (!req(i.arg[0], R) && isreg(i.arg[0]))
				 || (!req(i.arg[1], R) && isreg(i.arg[1])))
					continue;
				m = readers(&fn->tmp[i.to.val], i.to, b, at, fn);
				if (m == 0)
					continue;
				p = &b->ins[j];
				*p = (Ins){.op = Onop};
				for (k = 0; k < m; k++)
					copyto(at[k], i, i.to, fn);
				ch = 1;
				break;
			}
			if (ch)
				break;
		}
		if (ch)
			filluse(fn);
	} while (ch);
}

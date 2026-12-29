#include "all.h"

/* The low words of 32-bit values.
 *
 * The low 16 bits of a sum, a difference, a product, a mask or a shift to the
 * left are made of its operands' low 16 bits alone.  Where nothing reads the
 * high word of such a value, as the index of a far access does not (foldfar()),
 * it is worked out in 16 bits, and so are the operands nothing else reads.  A
 * word of an operand that stays 32 bits wide is copied out.
 *
 * Then a multiply by a power of two is a shift, and a 16-bit one by another
 * small constant a few shifts and adds: `mul` takes 118 clocks or more.
 * emit.c's mulpair() does the same in 32 bits, in the registers it works in.
 *
 * A 32-bit product of two values whose high words are 0 takes one `mul` where
 * three make the general one: it is `mulwl` here, which reads the low words
 * (emit.c takes them from 32-bit operands too, or a constant). */

enum { High = 1, Low = 2, Cut = 4, Zero = 8 };	/* a temporary's marks: what
				 * is read, that it is 16 bits now,
				 * and that its high word is 0 */

static int
isbits(Ref r, Fn *fn)
{
	return rtype(r) == RCon && fn->con[r.val].type == CBits;
}

/* a 32-bit temporary, and no fast local's address */
static int
islong(Ref r, Fn *fn)
{
	return rtype(r) == RTmp && !isreg(r)
	    && fn->tmp[r.val].cls == Kl && fn->tmp[r.val].slot == -1;
}

/* Whether a `w` instruction reads argument n as 16 bits. */
static int
readsword(Ins *i, int n)
{
	if (argcls(i, n) != Kw)
		return 0;
	switch (i->op) {
	case Oadd: case Osub: case Omul:
	case Oand: case Oor: case Oxor: case Oshl:
	case Oextsb: case Oextub: case Oextsh: case Oextuh:
	case Oextsw: case Oextuw: case Omulwl:
	case Ostoreb: case Ostoreh: case Ostorew:
		return 1;
	case Ocopy:
		return !req(i->to, R) && !isreg(i->to);
	}
	return 0;
}

/* Make i, whose result's high word is not read, a 16-bit instruction. */
static int
narrow(Ins *i, Fn *fn)
{
	int n, op;
	uint32_t v;
	Ref r;

	op = i->op;
	switch (op) {
	case Oextsw:
	case Oextuw:
		op = Ocopy;
		break;
	case Oextsb: case Oextub: case Oextsh: case Oextuh:
	case Oloadsb: case Oloadub: case Oloadsh: case Oloaduh:
		break;
	case Oload:
		/* a parameter's slot is its temporary's (spill.c) */
		if (rtype(i->arg[0]) == RSlot)
			return 0;
		break;
	case Oshl:
		if (!isbits(i->arg[1], fn)
		 || (uint64_t)fn->con[i->arg[1].val].bits.i > 15)
			return 0;
		if (!islong(i->arg[0], fn))
			return 0;
		break;
	case Oaddfo:
	case Osubfo:
		op = op == Oaddfo ? Oadd : Osub;
		/* fallthrough */
	case Oadd: case Osub: case Omul:
	case Oand: case Oor: case Oxor:
		for (n = 0; n < 2; n++)
			if (!islong(i->arg[n], fn) && !isbits(i->arg[n], fn))
				return 0;
		for (n = 0; n < 2; n++)
			if (isbits(i->arg[n], fn)) {
				v = fn->con[i->arg[n].val].bits.i;
				if (v > 0xffff && v < 0xffff8000)
					v &= 0xffff;
				i->arg[n] = getcon(v, fn);
			}
		for (n = 0; n < 2 && op == Oand; n++)
			if (isbits(i->arg[n], fn) && !isbits(i->arg[!n], fn)
			 && (fn->con[i->arg[n].val].bits.i & 0xffff) == 0xffff) {
				/* a mask of the whole word */
				op = Ocopy;
				i->arg[0] = i->arg[!n];
				i->arg[1] = R;
			}
		break;
	case Ocopy:
		if (!islong(i->arg[0], fn))
			return 0;
		break;
	default:
		return 0;
	}
	if (i->vol)
		return 0;
	r = i->to;
	i->op = op;
	i->cls = Kw;
	fn->tmp[r.val].cls = Kw;
	return 1;
}

static void
markref(uchar *m, Ref r, int how, Fn *fn)
{
	if (rtype(r) == RTmp && !isreg(r))
		m[r.val] |= how;
	else if (rtype(r) == RMem) {
		markref(m, fn->mem[r.val].base, High, fn);
		markref(m, fn->mem[r.val].index, Low, fn);
	}
}

/* Whether the high word of r is known to be 0; m marks such temporaries. */
static int
highzero(Ref r, uchar *m, Fn *fn)
{
	if (isbits(r, fn))
		return (fn->con[r.val].bits.i >> 16 & 0xffff) == 0;
	return islong(r, fn) && m[r.val] & Zero;
}

static int
makeszero(Ins *i, uchar *m, Fn *fn)
{
	if (i->cls != Kl || !islong(i->to, fn) || fn->tmp[i->to.val].ndef != 1)
		return 0;
	switch (i->op) {
	case Oextuw:
		return 1;
	case Oand:
		return highzero(i->arg[0], m, fn) || highzero(i->arg[1], m, fn);
	case Oshr:
		return isbits(i->arg[1], fn)
		    && (fn->con[i->arg[1].val].bits.i & 31) >= 16;
	}
	return 0;
}

/* Whether i, a 32-bit multiply, is one of two words that no shifts and adds
 * make. */
static int
wordproduct(Ins *i, uchar *m, Fn *fn)
{
	uint32_t c;
	int n;

	if (i->op != Omul || i->cls != Kl)
		return 0;
	for (n = 0; n < 2; n++) {
		if (!highzero(i->arg[n], m, fn))
			return 0;
		if (isbits(i->arg[n], fn)) {
			c = fn->con[i->arg[n].val].bits.i;
			if ((c & (c-1)) == 0 || i8086_mulsteps(c, 2))
				return 0;
		}
	}
	return !isbits(i->arg[0], fn) || !isbits(i->arg[1], fn);
}

/* x * c = to, by shifts and adds */
static void
mulsteps(Ref to, Ref x, uint c, Fn *fn)
{
	int b, n;
	Ref s, t;

	for (b = 15; !(c >> b & 1); b--)
		;
	t = x;
	for (n = 0; b-- > 0;) {
		n++;
		if (!(c >> b & 1) && b > 0)
			continue;
		s = b > 0 || c & 1 ? newtmp("mul", Kw, fn) : to;
		emit(Oshl, Kw, s, t, getcon(n, fn));
		t = s;
		n = 0;
		if (c >> b & 1) {
			s = b > 0 ? newtmp("mul", Kw, fn) : to;
			emit(Oadd, Kw, s, t, x);
			t = s;
		}
	}
}

/* The steps a multiply by c takes, an add counted as `add`; 0 for more than
 * are worth it. */
int
i8086_mulsteps(uint32_t c, int add)
{
	int n;

	if (c == 0)
		return 0;
	for (n = 0; c > 1; c >>= 1)
		n += 1 + (c & 1) * add;
	return n <= 12 ? n : 0;
}

/* Put i, a multiply, and what it needs into insb, the last first. */
static int
selmul(Ins *i, Fn *fn)
{
	Ref x;
	uint32_t c;
	Ins *i0, *i1, t;
	int n;

	if (KBASE(i->cls) != 0)
		return 0;
	n = isbits(i->arg[0], fn);
	x = i->arg[n];
	if (!isbits(i->arg[!n], fn) || rtype(x) != RTmp)
		return 0;
	c = fn->con[i->arg[!n].val].bits.i;
	if (i->cls == Kw)
		c &= 0xffff;
	if (c > 1 && (c & (c-1)) == 0) {
		for (n = 0; c > 1; c >>= 1)
			n++;
		emit(Oshl, i->cls, i->to, x, getcon(n, fn));
		return 1;
	}
	if (i->cls == Kw && c <= 1) {
		emit(Ocopy, Kw, i->to, c ? x : getcon(0, fn), R);
		return 1;
	}
	if (i->cls != Kw || !i8086_mulsteps(c, 1))
		return 0;
	i1 = curi;
	mulsteps(i->to, x, c, fn);
	/* made from the first to the last */
	for (i0 = curi, i1--; i0 < i1; i0++, i1--) {
		t = *i0;
		*i0 = *i1;
		*i1 = t;
	}
	return 1;
}

/* Between foldfar() and the selection.  Needs rpo; ndef as filluse() left it. */
void
i8086_low(Fn *fn)
{
	Blk *b;
	Ins *i;
	Phi *p;
	Ref r, w[2];
	uchar *m;
	uint n, a, ntmp;
	int k;

	ntmp = fn->ntmp;
	m = emalloc(ntmp * sizeof m[0]);
	for (b = fn->start; b; b = b->link) {
		for (p = b->phi; p; p = p->link)
			for (a = 0; a < p->narg; a++)
				markref(m, p->arg[a], High, fn);
		markref(m, b->jmp.arg, High, fn);
	}

	/* a value comes before its readers, but for the phis */
	for (n = 0; n < fn->nblk; n++) {
		b = fn->rpo[n];
		for (i = b->ins; i < &b->ins[b->nins]; i++)
			if (makeszero(i, m, fn))
				m[i->to.val] |= Zero;
	}

	/* a value's readers come before it, but for the phis */
	for (n = fn->nblk; n-- > 0;) {
		b = fn->rpo[n];
		for (i = &b->ins[b->nins]; i-- > b->ins;) {
			r = i->to;
			if (i->cls == Kl && rtype(r) == RTmp && !isreg(r)
			 && (m[r.val] & (High|Low)) == Low && fn->tmp[r.val].ndef == 1
			 && fn->tmp[r.val].slot == -1)
				if (narrow(i, fn))
					m[r.val] |= Cut;
			if (wordproduct(i, m, fn))
				i->op = Omulwl;
			for (k = 0; k < 2; k++)
				markref(m, i->arg[k],
					readsword(i, k) ? Low : High, fn);
		}
	}

	for (b = fn->start; b; b = b->link) {
		curi = &insb[NIns];
		for (i = &b->ins[b->nins]; i-- > b->ins;) {
			/* the words a 16-bit instruction reads of what is not */
			w[0] = w[1] = R;
			r = i->to;
			if (rtype(r) == RTmp && r.val < ntmp && m[r.val] & Cut
			 && i->op != Ocopy)
				for (k = 0; k < 2; k++) {
					r = i->arg[k];
					if (!readsword(i, k) || !islong(r, fn))
						continue;
					w[k] = r;
					if (k == 1 && req(w[0], r)) {
						w[1] = R;
						i->arg[1] = i->arg[0];
					} else
						i->arg[k] = newtmp("low", Kw, fn);
				}
			if (i->op != Omul || !selmul(i, fn))
				emiti(*i);
			for (k = 0; k < 2; k++)
				if (!req(w[k], R))
					emit(Ocopy, Kw, i->arg[k], w[k], R);
		}
		idup(b, curi, &insb[NIns]-curi);
	}
	free(m);
}

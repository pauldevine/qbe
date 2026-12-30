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
 * (emit.c takes them from 32-bit operands too, or a constant).
 *
 * A value that is known to fit in 16 bits (range.c) is worked out in 16 bits
 * too, whoever reads it: a reader of 32 bits gets it widened, just before.  A
 * comparison of two such values is one of words, as are their quotient and their
 * remainder. */

enum {	/* a temporary's marks */
	Fits = 1,	/* it is 65535 at most */
	Can = 2,	/* a 16-bit instruction can make it */
	Zero = 4,	/* its high word is 0 */
	Long = 8,	/* it was 32 bits wide */
	Keep = 16,	/* and stays so */
};

typedef struct Reads Reads;

struct Reads {
	uint64_t low, high;	/* how often it is read, by loop depth */
};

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
	int k, c;

	if (argcls(i, n) != Kw)
		return 0;
	if (iscmp(i->op, &k, &c))
		return 1;
	switch (i->op) {
	case Oadd: case Osub: case Omul:
	case Oand: case Oor: case Oxor: case Oshl:
	case Oextsb: case Oextub: case Oextsh: case Oextuh:
	case Oextsw: case Oextuw: case Omulwl:
	case Oshr: case Oudiv: case Ourem:
	case Ostoreb: case Ostoreh: case Ostorew:
		return 1;
	case Ocopy:
		return !req(i->to, R) && !isreg(i->to);
	}
	return 0;
}

/* The 16-bit instruction that makes the low word of what i makes, or -1; fit
 * says that its operands are 65535 at most. */
static int
wordop(Ins *i, int fit, Fn *fn)
{
	int n, op;

	if (i->vol)
		return -1;
	op = i->op;
	switch (op) {
	case Oextsw:
	case Oextuw:
		return Ocopy;
	case Oextsb: case Oextub: case Oextsh: case Oextuh:
	case Oloadsb: case Oloadub: case Oloadsh: case Oloaduh:
		return op;
	case Oload:
		/* a parameter's slot is its temporary's (spill.c) */
		return rtype(i->arg[0]) == RSlot ? -1 : op;
	case Oshr:
		if (!fit)
			return -1;
		/* fallthrough */
	case Oshl:
		if (!isbits(i->arg[1], fn)
		 || (uint64_t)fn->con[i->arg[1].val].bits.i > 15)
			return -1;
		return islong(i->arg[0], fn) ? op : -1;
	case Oudiv: case Ourem:
		if (!fit)
			return -1;
		break;
	case Oaddfo:
		op = Oadd;
		break;
	case Osubfo:
		op = Osub;
		break;
	case Oadd: case Osub: case Omul:
	case Oand: case Oor: case Oxor:
		break;
	case Ocopy:
		return islong(i->arg[0], fn) || isbits(i->arg[0], fn) ? op : -1;
	default:
		return -1;
	}
	for (n = 0; n < 2; n++)
		if (!islong(i->arg[n], fn) && !isbits(i->arg[n], fn))
			return -1;
	return op;
}

/* Make i the 16-bit instruction op. */
static void
narrow(Ins *i, int op, Fn *fn)
{
	int n;
	uint32_t v;

	if (op != Ocopy && i->op != Oshl && i->op != Oshr && !isload(i->op))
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
	i->op = op;
	i->cls = Kw;
}

/* A reader of r, of its high word too or not, in a block run n times. */
static void
markread(Reads *rd, Ref r, int high, int n)
{
	if (rtype(r) != RTmp || isreg(r))
		return;
	if (high)
		rd[r.val].high += n;
	else
		rd[r.val].low += n;
}

/* Whether i, which takes one word of a 32-bit value, needs no high one: a
 * return does, but the high word of what fits is 0. */
static int
readsoff(Ins *i, uchar *m, Fn *fn)
{
	return i->op == Ofaroff
	    || (i->op == Ofarseg && islong(i->arg[0], fn)
	     && m[i->arg[0].val] & Fits);
}

/* Whether t becomes 16 bits wide. */
static int
iscut(Ref r, uchar *m, uint ntmp)
{
	return rtype(r) == RTmp && !isreg(r) && r.val < ntmp
	    && (m[r.val] & (Can|Keep)) == Can;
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

/* r, 16 bits wide now, for a reader of 32. */
static Ref
widened(Ref r, Fn *fn)
{
	Ref w;

	w = newtmp("wide", Kl, fn);
	emit(Oextuw, Kl, w, r, R);
	return w;
}

/* A comparison of 32-bit values that fit in 16 bits is one of words. */
static void
wordcmp(Ins *i, Blk *b, Fn *fn)
{
	int k, c;

	if (!iscmp(i->op, &k, &c) || k != Kl
	 || i8086_most(i->arg[0], b, fn) > 0xffff
	 || i8086_most(i->arg[1], b, fn) > 0xffff)
		return;
	switch (c) {
	case Cislt: c = Ciult; break;
	case Cisle: c = Ciule; break;
	case Cisgt: c = Ciugt; break;
	case Cisge: c = Ciuge; break;
	}
	i->op = Ocmpw + c;
}

static void
forward(Ref *r, Ref *to, uint ntmp, Fn *fn)
{
	if (rtype(*r) == RMem) {
		forward(&fn->mem[r->val].base, to, ntmp, fn);
		forward(&fn->mem[r->val].index, to, ntmp, fn);
	}
	while (rtype(*r) == RTmp && r->val < ntmp && !req(to[r->val], R))
		*r = to[r->val];
}

/* Whether t is read twice or more in the deepest loop that reads it: then a
 * register is worth more than the place a parameter has in memory. */
static int
readoften(Ref t, Fn *fn)
{
	Blk *b;
	Ins *i;
	int k, n, deep;

	n = deep = 0;
	for (b = fn->start; b; b = b->link)
		for (i = b->ins; i < &b->ins[b->nins]; i++)
			for (k = 0; k < 2; k++)
				if (req(i->arg[k], t)) {
					if (b->loop > deep) {
						deep = b->loop;
						n = 0;
					}
					n += b->loop == deep;
				}
	return deep > 1 && n >= 2;
}

/* An `atmost` of what fits without it is its argument.  So is a parameter's,
 * read where it was passed, if it is not read often. */
static void
dropbounds(Fn *fn)
{
	Blk *b;
	Ins *i, *d;
	Phi *p;
	Ref *to;
	uint a, n, ntmp;

	ntmp = fn->ntmp;
	to = emalloc(ntmp * sizeof to[0]);
	for (n = a = 0; n < fn->nblk; n++) {
		b = fn->rpo[n];
		for (i = b->ins; i < &b->ins[b->nins]; i++)
			if (i->op == Oatmost && islong(i->to, fn)
			 && islong(i->arg[0], fn)
			 && fn->tmp[i->to.val].ndef == 1
			 && fn->tmp[i->arg[0].val].ndef == 1
			 && (i8086_most(i->arg[0], 0, fn) <= 0xffff
			  || (b == fn->start && (d = i8086_rangedef(i->arg[0], fn))
			   && d->op == Oload && rtype(d->arg[0]) == RSlot
			   && !readoften(i->to, fn)))) {
				i8086_rangeis(i->arg[0], i->to);
				to[i->to.val] = i->arg[0];
				*i = (Ins){.op = Onop};
				a++;
			}
	}
	for (b = fn->start; a > 0 && b; b = b->link) {
		for (p = b->phi; p; p = p->link)
			for (n = 0; n < p->narg; n++)
				forward(&p->arg[n], to, ntmp, fn);
		for (i = b->ins; i < &b->ins[b->nins]; i++) {
			forward(&i->arg[0], to, ntmp, fn);
			forward(&i->arg[1], to, ntmp, fn);
		}
		forward(&b->jmp.arg, to, ntmp, fn);
	}
	free(to);
}

/* Between foldfar() and the selection.  Needs rpo and pred; ndef as filluse()
 * left it. */
void
i8086_low(Fn *fn)
{
	Blk *b, **sb;
	Ins *i;
	Phi *p;
	Ref r, w[2], x[2];
	uchar *m;
	Reads *rd;
	uint n, a, ntmp;
	int k, ch, op, cut, fit;

	ntmp = fn->ntmp;
	m = emalloc(ntmp * sizeof m[0]);
	i8086_range(fn);
	dropbounds(fn);

	/* what each value could be; a value comes before its readers, but for
	 * the phis */
	for (n = 0; n < fn->nblk; n++) {
		b = fn->rpo[n];
		for (p = b->phi; p; p = p->link) {
			if (!islong(p->to, fn) || fn->tmp[p->to.val].ndef != 1)
				continue;
			m[p->to.val] |= Long | Can;
			for (a = 0; a < p->narg; a++)
				if (!islong(p->arg[a], fn) && !isbits(p->arg[a], fn))
					m[p->to.val] &= ~Can;
			if (i8086_most(p->to, 0, fn) <= 0xffff)
				m[p->to.val] |= Fits | Zero;
		}
		for (i = b->ins; i < &b->ins[b->nins]; i++) {
			for (k = 0; k < 2; k++)
				if (rtype(i->arg[k]) == RMem) {
					r = fn->mem[i->arg[k].val].base;
					if (rtype(r) == RTmp && !isreg(r))
						m[r.val] |= Keep;
				}
			if (i->cls == Kl && islong(i->to, fn)
			 && fn->tmp[i->to.val].ndef == 1) {
				m[i->to.val] |= Long;
				fit = i8086_most(i->arg[0], b, fn) <= 0xffff
				   && i8086_most(i->arg[1], b, fn) <= 0xffff;
				if (i8086_most(i->to, 0, fn) <= 0xffff)
					m[i->to.val] |= Fits | Zero;
				if (i->op == Oatmost) {
					i->op = Ocopy;
					i->arg[1] = R;
				}
				if (wordop(i, fit, fn) != -1)
					m[i->to.val] |= Can;
				if (makeszero(i, m, fn))
					m[i->to.val] |= Zero;
			}
		}
	}
	for (n = 0; n < fn->nblk; n++) {
		b = fn->rpo[n];
		for (i = b->ins; i < &b->ins[b->nins]; i++)
			wordcmp(i, b, fn);
	}
	i8086_rangeend();

	/* A value's high word is read by a reader of 32 bits that stays one.
	 * One that fits is 16 bits wide where that saves more, at what makes
	 * it and at what reads it, than its widening costs. */
	fillloop(fn);
	rd = emalloc(ntmp * sizeof rd[0]);
	do {
		ch = 0;
		memset(rd, 0, ntmp * sizeof rd[0]);
		for (b = fn->start; b; b = b->link) {
			markread(rd, b->jmp.arg, 1, b->loop);
			for (i = b->ins; i < &b->ins[b->nins]; i++) {
				cut = iscut(i->to, m, ntmp);
				if (cut)
					rd[i->to.val].low += b->loop;
				cut &= !isload(i->op);
				for (k = 0; k < 2; k++)
					markread(rd, i->arg[k], !cut && !readsword(i, k)
						&& !readsoff(i, m, fn), b->loop);
			}
			for (p = b->phi; p; p = p->link) {
				cut = iscut(p->to, m, ntmp);
				for (a = 0; a < p->narg; a++)
					markread(rd, p->arg[a], !cut, p->blk[a]->loop);
			}
		}
		for (n = 0; n < ntmp; n++)
			if ((m[n] & (Can|Keep)) == Can
			 && rd[n].high > (m[n] & Fits ? rd[n].low : 0)) {
				m[n] |= Keep;
				ch = 1;
			}
	} while (ch);
	free(rd);

	for (b = fn->start; b; b = b->link) {
		curi = &insb[NIns];
		for (sb = (Blk*[3]){b->s1, b->s2, 0}; *sb; sb++)
			for (p = (*sb)->phi; p; p = p->link) {
				for (a = 0; p->blk[a] != b; a++)
					assert(a+1 < p->narg);
				r = p->arg[a];
				if (rtype(r) != RTmp || r.val >= ntmp
				 || !(m[r.val] & Long))
					continue;
				cut = iscut(p->to, m, ntmp);
				if (iscut(r, m, ntmp) && !cut)
					p->arg[a] = widened(r, fn);
				else if (cut && !iscut(r, m, ntmp)) {
					p->arg[a] = newtmp("low", Kw, fn);
					emit(Ocopy, Kw, p->arg[a], r, R);
				}
			}
		for (i = &b->ins[b->nins]; i-- > b->ins;) {
			/* the words a 16-bit instruction reads of what is not,
			 * and the long values a 32-bit one reads of what is */
			w[0] = w[1] = x[0] = x[1] = R;
			cut = iscut(i->to, m, ntmp);
			if (cut) {
				op = wordop(i, 1, fn);
				assert(op != -1);
				narrow(i, op, fn);
			} else if (wordproduct(i, m, fn))
				i->op = Omulwl;
			for (k = 0; k < 2; k++) {
				r = i->arg[k];
				if (rtype(r) != RTmp || isreg(r) || r.val >= ntmp)
					continue;
				if (iscut(r, m, ntmp)) {
					if (i->op == Ofaroff || i->op == Ofarseg) {
						if (i->op == Ofarseg)
							i->arg[0] = CON_Z;
						i->op = Ocopy;
					} else if (argcls(i, k) == Kl) {
						x[k] = r;
						i->arg[k] = newtmp("wide", Kl, fn);
					}
				} else if (cut && i->op != Ocopy && readsword(i, k)
				        && islong(r, fn)) {
					w[k] = r;
					if (k == 1 && req(w[0], r)) {
						w[1] = R;
						i->arg[1] = i->arg[0];
					} else
						i->arg[k] = newtmp("low", Kw, fn);
				}
			}
			if (i->op != Omul || !selmul(i, fn))
				emiti(*i);
			for (k = 0; k < 2; k++) {
				if (!req(w[k], R))
					emit(Ocopy, Kw, i->arg[k], w[k], R);
				if (!req(x[k], R))
					emit(Oextuw, Kl, i->arg[k], x[k], R);
			}
		}
		idup(b, curi, &insb[NIns]-curi);
	}
	for (n = 0; n < ntmp; n++)
		if (m[n] & Long && iscut(TMP(n), m, ntmp))
			fn->tmp[n].cls = Kw;
	for (b = fn->start; b; b = b->link)
		for (p = b->phi; p; p = p->link)
			p->cls = rtype(p->to) == RTmp ? fn->tmp[p->to.val].cls : p->cls;
	free(m);
}

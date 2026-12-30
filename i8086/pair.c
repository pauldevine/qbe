#include "all.h"

/* 32-bit values in register pairs.
 *
 * spill.c keeps every 32-bit temporary in a slot, since rega gives a value one
 * 16-bit register.  This pass runs after rega and gives 32-bit values the
 * registers it left over: it renames a slot operand to a PAIR().
 *
 *  - A slot holds many values (colorklslots).  Each definition and the uses it
 *    reaches are a web, and a web gets two registers, or stays in its slot.
 *  - A web's word may have a register that holds nothing wherever the word is
 *    live.  The two words are apart in this: a return reads the high word
 *    into DX and then the low one into AX.
 *  - A web touched by an operation that i8086_pairop() does not know stays in
 *    its slot.
 *  - What an emitter uses as scratch is kept from the webs live across it
 *    (scratch()).  This is about cost alone.  Registers in pairs count as live
 *    (i8086_liveins), so an emitter saves the ones it takes, and one that
 *    emits a pair copes with any registers.
 *  - A web that fits but for the calls it lives across, which write AX, CX and
 *    DX, is saved in its slot before each of them and loaded again behind it,
 *    if its uses are worth more than that (across()).  A loop with a call on
 *    one of its paths keeps its values in registers on the others.
 *
 * With some webs in registers the emitters need less scratch, so the pass is
 * repeated until it places nothing. */

typedef struct Web Web;
typedef struct Range Range;
typedef struct Hint Hint;
typedef struct Call Call;
typedef struct Insert Insert;

enum { NReg = RDI - RAX + 1 };	/* the registers, from 0: AX CX DX BX SI DI */

struct Range {
	int beg, end;	/* points, both included */
	int def;	/* begins with a definition */
	int next;
};

struct Web {
	int ban;	/* stays in its slot */
	uint64_t cost;	/* its uses and definitions, by loop depth */
	int len;
	int range[2];	/* of each word, -1 at the end */
	uint64_t pref[2][NReg];
	uint64_t base;	/* cost of a low word that is no base register */
	int hint;
	int reg[2];	/* -1, or the registers */
	int var;	/* the value's number: its slot */
	int saved;	/* around calls */
};

struct Insert {		/* an instruction to go before b's at-th */
	Blk *b;
	int at;
	uint n;
	Ins i;
};

struct Call {
	int pt;		/* the end of it */
	Blk *b;
	int ins;	/* its index there */
	uint64_t freq;
	int live;	/* words of the web at hand: 1 the low, 2 the high */
};

struct Hint {
	int web;	/* wants the registers of this one */
	uint64_t cost;
	int next;
};

static Web *web;
static int *link;	/* union-find over the webs */
static int nweb, cweb;
static Range *range;
static int nrange, crange;
static Hint *hint;
static int nhint, chint;
static Call *call;
static int ncall, ccall;

/* A point is a block's entry or the end of one of its instructions. */
static uint64_t *busy[NReg];	/* holds a value, or is written */
static uint64_t *taken[NReg];	/* is scratch */
static uint64_t *lost[NReg];	/* is written by a call, and holds nothing */
static int *through;	/* by point: the web whose slot has the address that
			 * the instruction there loads into its scratch, or -1 */

static void *
grow(void *p, int n, int *cap, size_t sz)
{
	if (n < *cap)
		return p;
	*cap = *cap ? 2 * *cap : 256;
	p = realloc(p, *cap * sz);
	if (!p)
		die("i8086: out of memory for register pairs");
	return p;
}

/* The operand of argument n that can hold a 32-bit value: itself, or a memory
 * operand's base. */
static Ref *
operand(Ins *i, int n, Fn *fn)
{
	if (rtype(i->arg[n]) == RMem)
		return &fn->mem[i->arg[n].val].base;
	return &i->arg[n];
}

/* An address emit.c's mem_open() takes, and the words it reads if it is a
 * 32-bit value; -1 if it is something else. */
static int
address(Ref r, int far, Fn *fn)
{
	Mem *m;

	switch (rtype(r)) {
	case RSlot:
		return far ? 3 : 1;
	case RMem:
		m = &fn->mem[r.val];
		if ((!req(m->index, R) && !(far && isreg(m->index)))
		 || (m->offset.type != CBits && m->offset.type != CUndef))
			return -1;
		if (far)
			return rtype(m->base) == RSlot ? 3 : -1;
		return rtype(m->base) == RTmp ? 0 : -1;
	case RCon:
		return 0;
	case RTmp:
		return 0;
	}
	return -1;
}

/* The words an operand of `and` or `or` is read of, when the other is r: a
 * constant's 0 or 0xFFFF may give the result's word alone. */
static int
maskwords(int op, Ref r, Fn *fn)
{
	Con *c;
	int v, hi, w;

	c = &fn->con[r.val];
	if (rtype(r) != RCon || c->type != CBits)
		return 3;
	w = 0;
	for (hi = 0; hi < 2; hi++) {
		v = c->bits.i >> (hi ? 16 : 0) & 0xFFFF;
		if (v != (op == Oand ? 0 : 0xFFFF))
			w |= 1 << hi;
	}
	return w;
}

/* Whether the instruction may read and write its 32-bit values in pairs, and
 * the words it reads of each argument, 1 the low one and 2 the high one. */
int
i8086_pairop(Ins *i, Fn *fn, int rd[2])
{
	Ref r0, r1;
	Con *c;
	int far, k, cc, v;

	rd[0] = rd[1] = 0;
	r0 = i->arg[0];
	r1 = i->arg[1];
	far = i8086_fardata();
	c = rtype(r1) == RCon && fn->con[r1.val].type == CBits
		? &fn->con[r1.val] : 0;
	if (iscmp(i->op, &k, &cc)) {
		if (cc >= NCmpI)
			return 0;
		rd[0] = rd[1] = k == Kl ? 3 : 1;
		if (k == Kl && cc != Cieq && cc != Cine
		 && c && (c->bits.i & 0xFFFF) == 0)
			rd[0] = 2;
		return 1;
	}
	switch (i->op) {
	case Oswap:
		rd[0] = rd[1] = 3;
		return (i->cls == Kl || i->cls == Ks)
		    && rtype(r0) == RSlot && rtype(r1) == RSlot;
	case Ocopy:
	case Ocast:
		rd[0] = 3;
		return (i->cls == Kl || i->cls == Ks)
		    && rtype(i->to) == RSlot
		    && (rtype(r0) == RSlot || rtype(r0) == RCon
		     || (rtype(r0) == RTmp && r0.val == RAX));
	case Oload:
		if ((i->cls != Kl && i->cls != Ks) || rtype(i->to) != RSlot)
			return 0;
		rd[0] = address(r0, far && rtype(r0) == RSlot, fn);
		return rd[0] >= 0;
	case Ostorel:
	case Ostores:
		if (rtype(r0) != RSlot && rtype(r0) != RCon)
			return 0;
		rd[0] = 3;
		rd[1] = address(r1, far && rtype(r1) == RSlot, fn);
		return rd[1] >= 0;
	case Oloadfl:
	case Oloadfs:
		if (rtype(i->to) != RSlot)
			return 0;
		/* fallthrough */
	case Oloadfb:
	case Oloadfh:
	case Oloadfw:
		rd[0] = address(r0, 1, fn);
		return rd[0] >= 0;
	case Ostorefl:
	case Ostorefs:
		if (rtype(r0) != RSlot && rtype(r0) != RCon)
			return 0;
		rd[0] = 3;
		rd[1] = address(r1, 1, fn);
		return rd[1] >= 0;
	case Ostorefb:
	case Ostorefh:
	case Ostorefw:
		rd[1] = address(r1, 1, fn);
		return rd[1] >= 0;
	case Oadd:
	case Osub:
	case Oaddfo:
	case Osubfo:
		rd[0] = 3;
		rd[1] = i->op == Oadd || i->op == Osub ? 3 : 1;
		if (rd[1] == 1 && rtype(r1) == RCon
		 && fn->con[r1.val].type != CBits)
			return 0;
		return i->cls == Kl && rtype(i->to) == RSlot
		    && (rtype(r0) == RSlot || rtype(r0) == RCon)
		    && (rtype(r1) == RSlot || rtype(r1) == RCon);
	case Oand:
	case Oor:
	case Oxor:
	case Omul:
		rd[0] = rd[1] = 3;
		if (i->op == Oand || i->op == Oor) {
			rd[0] = maskwords(i->op, r1, fn);
			rd[1] = maskwords(i->op, r0, fn);
		}
		if (rtype(r0) == RCon && rtype(r1) == RCon)
			return 0;
		if (i->op == Omul)
			for (k = 0; k < 2; k++)
				if (rtype(i->arg[k]) == RCon
				 && fn->con[i->arg[k].val].type != CBits)
					return 0;
		return i->cls == Kl && rtype(i->to) == RSlot
		    && (rtype(r0) == RSlot || rtype(r0) == RCon)
		    && (rtype(r1) == RSlot || rtype(r1) == RCon);
	case Oextsw:
	case Oextuw:
		rd[0] = 1;
		return i->cls == Kl && rtype(i->to) == RSlot
		    && (rtype(r0) == RSlot || rtype(r0) == RCon
		     || rtype(r0) == RTmp);
	case Omulwl:
		rd[0] = rd[1] = 1;
		return rtype(i->to) == RSlot;
	case Oshl:
	case Oshr:
	case Osar:
		if (i->cls != Kl || rtype(i->to) != RSlot
		 || (rtype(r0) != RSlot && rtype(r0) != RCon)
		 || !(c || (rtype(r1) == RTmp && r1.val == RCX)))
			return 0;
		rd[0] = 3;
		v = c ? (int)c->bits.i : 0;
		if (v >= 16)
			rd[0] = i->op == Oshl ? 1 : 2;
		return 1;
	case Oaddr:
		return i->cls == Kl && rtype(i->to) == RSlot;
	case Ofarseg:
		rd[0] = 2;
		return rtype(r0) == RSlot;
	case Ofaroff:
		rd[0] = 1;
		return rtype(r0) == RSlot;
	}
	return 0;
}

/* Whether a 16-bit instruction reads argument n as rega could have given it: a
 * register.  It may then read the low word of a pair. */
static int
readslow(Ins *i, int n)
{
	if (n != 0)
		return 0;
	switch (i->op) {
	case Ocopy:
	case Oextsb:
	case Oextub:
	case Oextsh:
	case Oextuh:
		return i->cls == Kw;
	case Ostoreb:
	case Ostoreh:
	case Ostorew:
	case Ostorefb:
	case Ostorefh:
	case Ostorefw:
		return 1;
	}
	return 0;
}

/* The words argument n reads of a 32-bit value. */
static int
words(Ins *i, int n, Fn *fn)
{
	int rd[2];

	if (readslow(i, n) && rtype(i->arg[n]) == RSlot)
		return 1;
	i8086_pairop(i, fn, rd);
	return rd[n] > 0 ? rd[n] : 3;
}

static int
wordfar(int op)
{
	return op == Oloadfb || op == Oloadfh || op == Oloadfw
	    || op == Ostorefb || op == Ostorefh || op == Ostorefw;
}

static int
isfar(int op)
{
	switch (op) {
	case Oloadfb: case Oloadfh: case Oloadfw: case Oloadfl: case Oloadfs:
	case Ostorefb: case Ostorefh: case Ostorefw: case Ostorefl:
	case Ostorefs:
		return 1;
	}
	return 0;
}

static uint
firstfree(uint among, uint used)
{
	static const int order[] = { RCX, RAX, RDX, RBX, RSI, RDI };
	int n;

	for (n = 0; n < 6; n++)
		if (among & GPRBIT(order[n]) & ~used)
			return GPRBIT(order[n]);
	return 0;
}

/* The registers the instruction's emitter would take beside its operands' and
 * its result's, with `used` holding values. */
static uint
scratch(Ins *i, Fn *fn, uint used)
{
	const uint ax = GPRBIT(RAX), cx = GPRBIT(RCX), dx = GPRBIT(RDX);
	const uint bases = GPRBIT(RBX) | GPRBIT(RSI) | GPRBIT(RDI);
	Ref p;
	uint s;
	int a, n, k, c, wide, order, lo0, rd[2];

	if (i->op == Ocopy && req(i->to, R))
		return 0;
	s = 0;
	if (isfar(i->op) || i->op == Oload || i->op == Ostorel
	 || i->op == Ostores) {
		a = isstore(i->op);
		p = *operand(i, a, fn);
		wide = !wordfar(i->op) && !(i->op == Oload && i->cls == Kw);
		if (isfar(i->op) || rtype(p) != RSlot
		 || rsval(p) >= fn->arg_slot_top)
			if ((isfar(i->op) || rtype(p) == RSlot)
			 && !(ispair(p) && bases & GPRBIT(pairreg(p, 0))
			   && !(rtype(i->arg[a]) == RMem
			    && !req(fn->mem[i->arg[a].val].index, R)
			    && used & GPRBIT(pairreg(p, 0)))))
				s |= firstfree(bases, used);
		if (wide && !ispair(a ? i->arg[0] : i->to)
		 && !(a && rtype(i->arg[0]) == RCon))
			s |= firstfree(ALLGPR, used | s);
		return s;
	}
	if (i->cls == Kw)
		switch (i->op) {
		case Oshl:
		case Oshr:
		case Osar:
			if (rtype(i->arg[1]) != RCon
			 || fn->con[i->arg[1].val].bits.i > 8)
				s |= cx;
			return s;
		case Omul:
		case Odiv:
		case Oudiv:
		case Orem:
		case Ourem:
			s |= ax | dx;
			if (rtype(i->arg[1]) == RCon)
				s |= GPRBIT(RBX);
			return s;
		case Oextsb:
		case Oloadsb:
			return ax;
		default:
			if (!iscmp(i->op, &k, &c) || k != Kl)
				return s;
		}
	if (iscmp(i->op, &k, &c) && k == Kl) {
		p = i->arg[0];
		order = c != Cieq && c != Cine;
		lo0 = rtype(i->arg[1]) == RCon
		   && fn->con[i->arg[1].val].type == CBits
		   && (fn->con[i->arg[1].val].bits.i & 0xFFFF) == 0;
		if (ispair(p) && (!order || lo0
		 || !(used & GPRBIT(pairreg(p, 1)))))
			return 0;
		if (rtype(p) == RSlot && rtype(i->arg[1]) != RSlot
		 && order && lo0)
			return 0;
		return firstfree(ALLGPR, used);
	}
	if (i->op == Omulwl)
		return ax | dx;
	if (i->op == Omul)
		return ax | dx | firstfree(cx | bases, used);
	if (i->op == Oshl || i->op == Oshr || i->op == Osar) {
		n = rtype(i->arg[1]) == RCon
			? (int)fn->con[i->arg[1].val].bits.i : 0;
		s = (n > 4 && n < 8) || (n > 12 && n < 16) ? cx : 0;
		if (!ispair(i->to) && !ispair(i->arg[0])
		 && !(n == 1 && req(i->to, i->arg[0]))) {
			s |= firstfree(ALLGPR, used | s);
			if (n < 16)
				s |= firstfree(ALLGPR, used | s | cx);
		}
		return s;
	}
	if ((i->op == Oextsw || i->op == Oextuw) && !ispair(i->to))
		return i->op == Oextsw || rtype(i->arg[0]) == RSlot
			? firstfree(ALLGPR, used) : 0;
	for (n = 0; n < 2; n++)
		if (ispair(i->arg[n]))
			break;
	if ((n < 2 || ispair(i->to)) && i8086_pairop(i, fn, rd))
		return 0;
	if ((i->op == Oadd || i->op == Osub || i->op == Oaddfo
	  || i->op == Osubfo || i->op == Oand || i->op == Oor
	  || i->op == Oxor) && req(i->to, i->arg[0]))
		return rtype(i->arg[1]) == RCon ? 0 : firstfree(ALLGPR, used);
	switch (i->op) {
	case Ofarseg:
	case Ofaroff:
	case Oalloc4:
	case Oalloc8:
	case Oalloc16:
	case Onop:
	case Osalloc:
		return 0;
	case Ocopy:
		return rtype(i->arg[0]) != RSlot ? 0 : firstfree(ALLGPR, used);
	case Oaddr:
		return firstfree(ALLGPR, used);
	case Oadd:
	case Osub:
	case Oaddfo:
	case Osubfo:
	case Oand:
	case Oor:
	case Oxor:
		return firstfree(ALLGPR, used);
	}
	return ax | cx | dx;
}

static int
newweb(void)
{
	Web *w;
	int cap;

	cap = cweb;
	web = grow(web, nweb, &cweb, sizeof web[0]);
	if (cap != cweb) {
		link = realloc(link, cweb * sizeof link[0]);
		if (!link)
			die("i8086: out of memory for register pairs");
	}
	w = &web[nweb];
	memset(w, 0, sizeof *w);
	w->range[0] = w->range[1] = w->hint = -1;
	w->reg[0] = w->reg[1] = -1;
	link[nweb] = nweb;
	return nweb++;
}

static int
find(int w)
{
	while (link[w] != w)
		w = link[w] = link[link[w]];
	return w;
}

static void
join(int a, int b)
{
	a = find(a);
	b = find(b);
	if (a < b)
		link[b] = a;
	else
		link[a] = b;
}

/* The number of the value slot r names, or -1. */
static int
var(Ref r, Fn *fn)
{
	int s;

	if (rtype(r) != RSlot || ispair(r))
		return -1;
	s = rsval(r) - fn->klslot;
	return s >= 0 && s < fn->nklslot ? s/2 : -1;
}

static void
addrange(int w, int hi, int beg, int end, int def)
{
	range = grow(range, nrange, &crange, sizeof range[0]);
	range[nrange] = (Range){beg, end, def, web[w].range[hi]};
	web[w].range[hi] = nrange++;
	web[w].len += end - beg + 1;
}

static void
addhint(int w, int to, uint64_t cost)
{
	hint = grow(hint, nhint, &chint, sizeof hint[0]);
	hint[nhint] = (Hint){to, cost, web[w].hint};
	web[w].hint = nhint++;
}

static int
anyset(uint64_t *p, int beg, int end)
{
	uint64_t m;
	int a, b;

	if (beg > end)
		return 0;
	a = beg >> 6;
	b = end >> 6;
	m = ~(uint64_t)0 << (beg & 63);
	for (; a < b; a++, m = ~(uint64_t)0)
		if (p[a] & m)
			return 1;
	return (p[a] & m & ~(uint64_t)0 >> (63 - (end & 63))) != 0;
}

static void
mark(uint64_t *v[NReg], uint regs, int pt)
{
	int r;

	for (r = 0; r < NReg; r++)
		if (regs & 1u << r)
			v[r][pt >> 6] |= (uint64_t)1 << (pt & 63);
}

/* Whether register r is scratch between two points, but for what loads w
 * from its slot: with w in registers nothing does. */
static int
scratched(Web *w, int r, int beg, int end)
{
	int n;

	if (!anyset(taken[r], beg, end))
		return 0;
	for (n = beg; n <= end; n++)
		if (taken[r][n >> 6] >> (n & 63) & 1
		 && (through[n] == -1 || &web[through[n]] != w))
			return 1;
	return 0;
}

static int
fits(Web *w, int hi, int r, int save)
{
	Range *g;
	int n;

	for (n = w->range[hi]; n != -1; n = g->next) {
		g = &range[n];
		if (anyset(busy[r], g->beg, g->end)
		 || scratched(w, r, g->beg + g->def, g->end)
		 || (!save && anyset(lost[r], g->beg, g->end)))
			return 0;
	}
	return 1;
}

/* Which web goes first: the dearest one, or the dearest for its length.  No
 * order is the best for every function, so each is tried. */
enum { ByCost, ByLen, NOrder };

static int byorder;	/* webcmp()'s */

static int
webcmp(const void *pa, const void *pb)
{
	int a, b;
	uint64_t x, y;

	a = *(int *)pa;
	b = *(int *)pb;
	x = web[a].cost < 1u << 31 ? web[a].cost : 1u << 31;
	y = web[b].cost < 1u << 31 ? web[b].cost : 1u << 31;
	if (byorder == ByLen) {
		/* cost over the square root of the length */
		x = x * x / web[a].len;
		y = y * y / web[b].len;
	}
	if (x != y)
		return y < x ? -1 : +1;
	return (a > b) - (a < b);
}

/* The first call that ends at point pt or later. */
static int
callat(int pt)
{
	int a, b, m;

	for (a = 0, b = ncall; a < b;) {
		m = (a + b) / 2;
		if (call[m].pt < pt)
			a = m + 1;
		else
			b = m;
	}
	return a;
}

/* What it costs to save the web around the calls it lives across; 0 if it may
 * not be: both its words must live there, and its uses cost more. */
static uint64_t
across(Web *w)
{
	uint64_t cost;
	int hi, n, c, ok;

	for (hi = 0; hi < 2; hi++)
		for (n = w->range[hi]; n != -1; n = range[n].next)
			for (c = callat(range[n].beg); c < ncall
			  && call[c].pt <= range[n].end; c++)
				call[c].live |= 1 << hi;
	cost = 0;
	ok = 1;
	for (hi = 0; hi < 2; hi++)
		for (n = w->range[hi]; n != -1; n = range[n].next)
			for (c = callat(range[n].beg); c < ncall
			  && call[c].pt <= range[n].end; c++) {
				if (call[c].live == 3)
					cost += 4 * call[c].freq;
				else if (call[c].live)
					ok = 0;
				call[c].live = 0;
			}
	return ok && w->cost > cost ? cost : 0;
}

/* Put the save and the load around each call that web w lives across. */
static void
savearound(Web *w, Fn *fn, Insert **pv, uint *pn)
{
	Ref s, p;
	int n, c;

	s = SLOT(fn->klslot + 2 * w->var);
	p = PAIR(RAX + w->reg[0], RAX + w->reg[1]);
	for (n = w->range[0]; n != -1; n = range[n].next)
		for (c = callat(range[n].beg); c < ncall
		  && call[c].pt <= range[n].end; c++) {
			vgrow(pv, *pn + 2);
			(*pv)[*pn] = (Insert){call[c].b, call[c].ins, *pn,
				{.op = Ocopy, .cls = Kl, .to = s, .arg = {p}}};
			++*pn;
			(*pv)[*pn] = (Insert){call[c].b, call[c].ins+1, *pn,
				{.op = Ocopy, .cls = Kl, .to = p, .arg = {s}}};
			++*pn;
		}
}

static int
insertcmp(const void *pa, const void *pb)
{
	const Insert *a, *b;

	a = pa;
	b = pb;
	if (a->b != b->b)
		return a->b->id < b->b->id ? -1 : +1;
	if (a->at != b->at)
		return a->at - b->at;
	return a->n < b->n ? -1 : a->n > b->n;
}

static void
insert(Insert *v, uint n)
{
	Insert *e, *g;
	Ins *new;
	Blk *b;
	uint k, m;

	qsort(v, n, sizeof v[0], insertcmp);
	for (e = v + n; v < e; v = g) {
		b = v->b;
		for (g = v; g < e && g->b == b; g++)
			;
		new = vnew(b->nins + (g - v), sizeof new[0], PFn);
		m = 0;
		for (k = 0; k <= b->nins; k++) {
			for (; v < g && v->at == (int)k; v++)
				new[m++] = v->i;
			if (k < b->nins)
				new[m++] = b->ins[k];
		}
		b->ins = new;
		b->nins = m;
	}
}

/* Give the web the two registers that save most. */
static void
place(Web *w, int save)
{
	static const int order[NReg] = {	/* leave the bases */
		RCX-RAX, RAX-RAX, RDX-RAX, RDI-RAX, RSI-RAX, RBX-RAX
	};
	uint64_t pref[2][NReg], c, best;
	Web *t;
	int ok[2][NReg], hi, r, a, b, l, h, n;

	memcpy(pref, w->pref, sizeof pref);
	for (n = w->hint; n != -1; n = hint[n].next) {
		t = &web[find(hint[n].web)];
		for (hi = 0; hi < 2; hi++)
			if (t->reg[hi] != -1)
				pref[hi][t->reg[hi]] += hint[n].cost;
	}
	for (r = RBX-RAX; r < NReg; r++)
		pref[0][r] += w->base;
	for (hi = 0; hi < 2; hi++)
		for (r = 0; r < NReg; r++)
			ok[hi][r] = fits(w, hi, r, save);
	best = 0;
	for (a = 0; a < NReg; a++)
		for (b = 0; b < NReg; b++) {
			/* a base: BX, SI, DI, then the rest */
			l = w->base ? (a + RBX-RAX) % NReg : order[a];
			h = order[b];
			if (l == h || !ok[0][l] || !ok[1][h])
				continue;
			c = 1 + pref[0][l] + pref[1][h];
			if (c > best) {
				best = c;
				w->reg[0] = l;
				w->reg[1] = h;
			}
		}
	if (!best)
		return;
	w->saved = save;
	for (hi = 0; hi < 2; hi++)
		for (n = w->range[hi]; n != -1; n = range[n].next)
			for (a = range[n].beg; a <= range[n].end; a++)
				busy[w->reg[hi]][a >> 6] |=
					(uint64_t)1 << (a & 63);
}

/* Give registers to the k webs of ord[]; returns the cost that saves. */
static uint64_t
placeall(int *ord, int k, int order, int saves)
{
	uint64_t won, cost;
	Web *w;
	int n;

	byorder = order;
	qsort(ord, k, sizeof ord[0], webcmp);
	for (n = 0; n < k; n++) {	/* place() looks at the others' */
		w = &web[ord[n]];
		w->reg[0] = w->reg[1] = -1;
		w->saved = 0;
	}
	won = 0;
	for (n = 0; n < k; n++) {
		w = &web[ord[n]];
		place(w, 0);
		cost = 0;
		if (w->reg[0] == -1 && saves && (cost = across(w)))
			place(w, 1);
		if (w->reg[0] != -1)
			won += w->cost - cost;
	}
	return won;
}

/* Gives the 32-bit operand k of i, 2 its result, another name. */
static void
rename32(Ins *i, int k, Ref to, Fn *fn)
{
	if (k == 2) {
		i->to = to;
		return;
	}
	if (rtype(i->arg[k]) == RMem) {
		vgrow(&fn->mem, ++fn->nmem);
		fn->mem[fn->nmem-1] = fn->mem[i->arg[k].val];
		i->arg[k] = MEM(fn->nmem-1);
	}
	*operand(i, k, fn) = to;
}

/* An environment that got no registers moves to a slot of its own, the last,
 * which is next to the registers the prologue saves: two pushes put it there
 * (i8086_emitfn).  opw[] has each operand's web, three an instruction. */
static void
envhome(Fn *fn, int *opw)
{
	Blk *b;
	Ins *i;
	int n, k, w, *op;

	i = fn->start->ins;
	if (fn->start->nins == 0 || i->op != Ocopy || i->cls != Kl
	 || !req(i->arg[0], TMP(RAX)) || var(i->to, fn) == -1)
		return;
	/* the entry is the first block of rpo[] */
	w = find(opw[2]);
	op = opw;
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		for (i = b->ins; i < &b->ins[b->nins]; i++, op += 3)
			for (k = 0; k < 3; k++)
				if (op[k] != -1 && find(op[k]) == w)
					rename32(i, k, SLOT(fn->slot), fn);
	}
	fn->slot += 2;
}

/* One round; returns how many webs got registers. */
static int
round1(Fn *fn)
{
	Blk *b, *s;
	Ins *i;
	uint64_t *in, *out, f;
	uint live, wr;
	int *entry, *exit, *cur, *opw, *op, *ord, *end;
	int nv, nw, nins, npt, pt, v, w, n, k, k0, h, changed, ok, count;
	int rd[2], *base;
	Insert *put;
	uint nput, over;
	uint64_t *was[NReg], won;
	size_t sz;
	int saves, best, far, last;

	nv = fn->nklslot / 2;
	nw = (2*nv + 63) / 64;
	nweb = nrange = nhint = ncall = 0;
	i8086_liveregs(fn);

	/* the blocks' points and instructions */
	base = emalloc((fn->nblk + 1) * sizeof base[0]);
	nins = 0;
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		base[b->id] = nins + n;
		nins += b->nins;
	}
	npt = nins + fn->nblk;
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		for (k = 0; k < (int)b->nins; k++)
			if (iscall(b->ins[k].op)) {
				call = grow(call, ncall, &ccall, sizeof call[0]);
				f = b->loop > 0 ? b->loop : 1;
				call[ncall++] = (Call){base[b->id] + k + 1, b, k,
					f > 1 << 20 ? 1 << 20 : f, 0};
			}
	}

	/* 1. which words are live at each block's entry */
	in = emalloc((size_t)fn->nblk * nw * sizeof in[0]);
	out = emalloc(nw * sizeof out[0]);
#define SET(p, x) ((p)[(x) >> 6] |= (uint64_t)1 << ((x) & 63))
#define CLR(p, x) ((p)[(x) >> 6] &= ~((uint64_t)1 << ((x) & 63)))
#define HAS(p, x) ((p)[(x) >> 6] >> ((x) & 63) & 1)
	do {
		changed = 0;
		for (n = fn->nblk; n-- > 0;) {
			b = fn->rpo[n];
			memset(out, 0, nw * sizeof out[0]);
			for (k = 0; k < 2; k++) {
				s = k ? b->s2 : b->s1;
				for (v = 0; s && v < nw; v++)
					out[v] |= in[(size_t)s->id*nw + v];
			}
			for (i = &b->ins[b->nins]; i-- != b->ins;) {
				if ((v = var(i->to, fn)) != -1) {
					CLR(out, 2*v);
					CLR(out, 2*v+1);
				}
				for (k = 0; k < 2; k++) {
					v = var(*operand(i, k, fn), fn);
					if (v == -1)
						continue;
					h = words(i, k, fn);
					if (h & 1)
						SET(out, 2*v);
					if (h & 2)
						SET(out, 2*v+1);
				}
			}
			if (memcmp(out, &in[(size_t)b->id*nw],
					nw * sizeof out[0]) != 0) {
				memcpy(&in[(size_t)b->id*nw], out,
					nw * sizeof out[0]);
				changed = 1;
			}
		}
	} while (changed);

	/* 2. the webs, and each operand's: opw[] has three an instruction */
	entry = emalloc((size_t)fn->nblk * nv * sizeof entry[0]);
	exit = emalloc((size_t)fn->nblk * nv * sizeof exit[0]);
	opw = emalloc(((size_t)nins + 1) * 3 * sizeof opw[0]);
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		cur = &exit[(size_t)b->id * nv];
		for (v = 0; v < nv; v++) {
			cur[v] = -1;
			if (HAS(&in[(size_t)b->id*nw], 2*v)
			 || HAS(&in[(size_t)b->id*nw], 2*v+1)) {
				cur[v] = newweb();
				web[cur[v]].var = v;
			}
			entry[(size_t)b->id * nv + v] = cur[v];
			if (cur[v] != -1 && b == fn->start)
				/* read and never written */
				web[cur[v]].ban = 1;
		}
		op = &opw[3 * (size_t)(base[b->id] - n)];
		f = b->loop > 0 ? b->loop : 1;
		if (f > 1 << 20)
			f = 1 << 20;
		last = -1;
		for (i = b->ins; i < &b->ins[b->nins]; i++, op += 3) {
			ok = i8086_pairop(i, fn, rd);
			for (k = 0; k < 2; k++) {
				op[k] = -1;
				v = var(*operand(i, k, fn), fn);
				if (v == -1)
					continue;
				if (cur[v] == -1)
					die("i8086: a slot is read in $%s @%s"
						" and is not live",
						fn->name, b->name);
				w = op[k] = cur[v];
				/* accesses in a row through one pointer share
				 * the load of it (peep.c), unless its register
				 * is wanted between them */
				far = isfar(i->op) && k == isstore(i->op);
				web[w].cost += far && w == last ? f : 2*f;
				if (far)
					last = w;
				if (!(ok && rd[k]) && !(readslow(i, k)
				 && rtype(i->arg[k]) == RSlot))
					web[w].ban = 1;
				if (readslow(i, k) && i->op == Ocopy
				 && isreg(i->to))
					web[w].pref[0][i->to.val-RAX] += f;
				if (rtype(i->to) == RTmp && i->op == Ofaroff)
					web[w].pref[0][i->to.val-RAX] += f;
				if (rtype(i->to) == RTmp && i->op == Ofarseg)
					web[w].pref[1][i->to.val-RAX] += f;
				if (ok && (isfar(i->op) || i->op == Oload
				  || i->op == Ostorel || i->op == Ostores)
				 && k == (rtype(i->to) == RSlot
				  || rtype(i->to) == RTmp ? 0 : 1))
					web[w].base += f;
			}
			op[2] = -1;
			if (iscall(i->op) || (isfar(i->op) && op[isstore(i->op)] == -1))
				last = -1;
			if ((v = var(i->to, fn)) == -1)
				continue;
			w = op[2] = cur[v] = newweb();
			web[w].var = v;
			web[w].cost += 2*f;
			if (!ok)
				web[w].ban = 1;
			if ((i->op == Oextsw || i->op == Oextuw)
			 && isreg(i->arg[0]))
				web[w].pref[0][i->arg[0].val-RAX] += f;
			if ((i->op == Ocopy && rtype(i->arg[0]) == RTmp)
			 || i->op == Omul || i->op == Omulwl) {
				web[w].pref[0][RAX-RAX] += f;
				web[w].pref[1][RDX-RAX] += f;
			}
			if (i->op == Ocopy || i->op == Ocast || i->op == Oadd
			 || i->op == Osub || i->op == Oaddfo
			 || i->op == Osubfo || i->op == Oand
			 || i->op == Oor || i->op == Oxor || i->op == Oshl
			 || i->op == Oshr || i->op == Osar)
				for (k = 0; k < 2; k++) {
					if (op[k] == -1 || (k == 1
					 && i->op != Oadd && i->op != Oand
					 && i->op != Oor && i->op != Oxor))
						continue;
					addhint(w, op[k], 2*f);
					addhint(op[k], w, 2*f);
				}
		}
	}
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		for (k = 0; k < 2; k++) {
			if (!(s = k ? b->s2 : b->s1))
				continue;
			for (v = 0; v < nv; v++) {
				w = entry[(size_t)s->id * nv + v];
				if (w != -1)
					join(w, exit[(size_t)b->id * nv + v]);
			}
		}
	}
	for (w = 0; w < nweb; w++) {
		k = find(w);
		if (k == w)
			continue;
		web[k].ban |= web[w].ban;
		web[k].cost += web[w].cost;
		web[k].base += web[w].base;
		for (v = 0; v < NReg; v++) {
			web[k].pref[0][v] += web[w].pref[0][v];
			web[k].pref[1][v] += web[w].pref[1][v];
		}
		if (web[w].hint != -1) {
			for (n = web[w].hint; hint[n].next != -1;)
				n = hint[n].next;
			hint[n].next = web[k].hint;
			web[k].hint = web[w].hint;
		}
	}
	/* a constant added in its slot reads and writes that once */
	op = opw;
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		f = b->loop > 0 ? b->loop : 1;
		if (f > 1 << 20)
			f = 1 << 20;
		for (i = b->ins; i < &b->ins[b->nins]; i++, op += 3)
			if ((i->op == Oadd || i->op == Osub
			  || i->op == Oaddfo || i->op == Osubfo)
			 && rtype(i->arg[1]) == RCon
			 && op[0] != -1 && op[2] != -1
			 && find(op[0]) == find(op[2]))
				web[find(op[0])].cost -= 2*f;
	}

	/* 3. where each word is live, and where each register is not free */
	for (k = 0; k < NReg; k++) {
		busy[k] = emalloc((npt/64 + 1) * sizeof(uint64_t));
		taken[k] = emalloc((npt/64 + 1) * sizeof(uint64_t));
		lost[k] = emalloc((npt/64 + 1) * sizeof(uint64_t));
	}
	through = emalloc((npt + 1) * sizeof through[0]);
	for (n = 0; n <= npt; n++)
		through[n] = -1;
	end = emalloc((2 * (size_t)nweb + 1) * sizeof end[0]);
	for (w = 0; w < 2*nweb; w++)
		end[w] = -1;
	for (n = 0; n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		pt = base[b->id] + b->nins;
		op = &opw[3 * (size_t)(base[b->id] - n + b->nins)];
		live = i8086_liveout(b);
		for (k = 0; k < 2; k++) {
			if (!(s = k ? b->s2 : b->s1))
				continue;
			for (v = 0; v < 2*nv; v++)
				if (HAS(&in[(size_t)s->id*nw], v)) {
					w = entry[(size_t)s->id*nv + v/2];
					end[2*find(w) + v%2] = pt;
				}
		}
		for (i = &b->ins[b->nins]; i-- != b->ins; pt--) {
			op -= 3;
			wr = live;
			if (rtype(i->to) == RTmp && ISGPR(i->to.val))
				wr |= GPRBIT(i->to.val);
			if (ispair(i->to))
				wr |= GPRBIT(pairreg(i->to, 0))
				    | GPRBIT(pairreg(i->to, 1));
			over = 0;
			if (iscall(i->op))
				over = (GPRBIT(RAX) | GPRBIT(RCX)
					| GPRBIT(RDX)) & ~wr;
			if (i->op == Omkfar)	/* saves nothing */
				wr |= GPRBIT(RAX) | GPRBIT(RDX);
			mark(busy, wr, pt);
			mark(lost, over, pt);
			if (!iscall(i->op))
				mark(taken, scratch(i, fn, wr), pt);
			k = isstore(i->op);
			if (wordfar(i->op) && op[k] != -1)
				through[pt] = find(op[k]);
			live = i8086_liveins(i, fn, live);
			if (op[2] != -1)
				for (h = 0; h < 2; h++) {
					w = 2*find(op[2]) + h;
					addrange(w/2, h, pt,
						end[w] == -1 ? pt : end[w], 1);
					end[w] = -1;
				}
			for (k = 0; k < 2; k++)
				for (h = 0; op[k] != -1 && h < 2; h++) {
					w = 2*find(op[k]) + h;
					if (words(i, k, fn) & 1 << h
					 && end[w] == -1)
						end[w] = pt - 1;
				}
		}
		mark(busy, live, pt);
		for (v = 0; v < 2*nv; v++) {
			if (!HAS(&in[(size_t)b->id*nw], v))
				continue;
			w = 2*find(entry[(size_t)b->id*nv + v/2]) + v%2;
			if (end[w] == -1)
				die("i8086: a web's range is lost in $%s",
					fn->name);
			addrange(w/2, v%2, pt, end[w], 0);
			end[w] = -1;
		}
	}

	/* 4. registers, in the order that saves most */
	ord = emalloc((nweb + 1) * sizeof ord[0]);
	k = 0;
	for (w = 0; w < nweb; w++)
		if (find(w) == w && !web[w].ban && web[w].cost > 0
		 && web[w].len > 0)
			ord[k++] = w;
	k0 = k;
	saves = ncall > 0 && !calls_setjmp(fn);
	sz = (npt/64 + 1) * sizeof(uint64_t);
	for (k = 0; k < NReg; k++) {
		was[k] = emalloc(sz);
		memcpy(was[k], busy[k], sz);
	}
	best = 0;
	won = 0;
	/* the last time round is the best order's again */
	for (n = 0; n <= NOrder; n++) {
		for (k = 0; n && k < NReg; k++)
			memcpy(busy[k], was[k], sz);
		f = placeall(ord, k0, n < NOrder ? n : best, saves);
		if (n < NOrder && f > won) {
			won = f;
			best = n;
		}
	}
	for (k = 0; k < NReg; k++)
		free(was[k]);
	count = 0;
	for (n = 0; n < k0; n++)
		count += web[ord[n]].reg[0] != -1;

	if (count == 0)
		envhome(fn, opw);

	/* 5. rename the operands */
	op = opw;
	for (n = 0; count && n < (int)fn->nblk; n++) {
		b = fn->rpo[n];
		for (i = b->ins; i < &b->ins[b->nins]; i++, op += 3)
			for (k = 0; k < 3; k++) {
				if (op[k] == -1)
					continue;
				w = find(op[k]);
				if (web[w].reg[0] == -1)
					continue;
				if (k < 2 && readslow(i, k)) {
					i->arg[k] = TMP(RAX + web[w].reg[0]);
					continue;
				}
				rename32(i, k, PAIR(RAX + web[w].reg[0],
					RAX + web[w].reg[1]), fn);
			}
	}

	put = vnew(0, sizeof put[0], PHeap);
	nput = 0;
	for (n = 0; n < k0; n++)
		if (web[ord[n]].saved)
			savearound(&web[ord[n]], fn, &put, &nput);
	insert(put, nput);
	vfree(put);

	for (k = 0; k < NReg; k++) {
		free(lost[k]);
		free(busy[k]);
		free(taken[k]);
	}
	free(through);
	free(base);
	free(in);
	free(out);
	free(entry);
	free(exit);
	free(opw);
	free(end);
	free(ord);
	return count;
}

/* QBE_NOPAIR=1 in the environment turns the pass and the emitters that came
 * with it off, to tell whether they are what broke a program. */
int
i8086_pairon(void)
{
	static int on = -1;

	if (on == -1)
		on = getenv("QBE_NOPAIR") == 0;
	return on;
}

void
i8086_pair(Fn *fn)
{
	Blk *b;
	Ins *i;

	if (!i8086_pairon() || fn->nklslot == 0)
		return;
	/* inline assembly can name any slot, and reads any register */
	for (b = fn->start; b; b = b->link)
		for (i = b->ins; i < &b->ins[b->nins]; i++)
			if (i->op == Oasm)
				return;
	while (round1(fn))
		;
}

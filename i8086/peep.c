#include "all.h"

/* What the emitted text of a function says.
 *
 * i8086_emitfn() writes a function's body to a buffer and reads it back here
 * before it writes the prologue.  The emitters take scratch registers as they
 * go, so only the text has every register a function uses and every write. */

static int
isname(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
	    || (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.'
	    || c == '@';
}

/* The callee-saved registers a word of the text is, or implies. */
static uint
wordregs(const char *s, size_t n)
{
	static const char *const str[] = {
		"movs", "cmps", "stos", "lods", "scas"
	};
	uint k;

	if (n == 2) {
		if (s[0] == 'b' && (s[1] == 'x' || s[1] == 'l' || s[1] == 'h'))
			return GPRBIT(RBX);
		if (s[1] == 'i' && s[0] == 's')
			return GPRBIT(RSI);
		if (s[1] == 'i' && s[0] == 'd')
			return GPRBIT(RDI);
	}
	if (n == 5 && (s[4] == 'b' || s[4] == 'w'))
		for (k = 0; k < sizeof str / sizeof str[0]; k++)
			if (memcmp(s, str[k], 4) == 0)
				return GPRBIT(RSI) | GPRBIT(RDI);
	return 0;
}

/* The registers of BX, SI and DI that the text names, comments apart.  One it
 * does not name keeps its value, since a callee preserves all three. */
uint
i8086_named(const char *s)
{
	const char *b;
	uint u;

	u = 0;
	while (*s) {
		if (*s == ';')
			while (*s && *s != '\n')
				s++;
		else if (isname(*s)) {
			for (b = s; isname(*s); s++)
				;
			u |= wordregs(b, s - b);
		} else
			s++;
	}
	return u;
}

/* Held values: a load of what its target holds already is dropped, and a word
 * of the frame that is read is read from a register that holds it, if one does.
 *
 * The facts at a point are which places hold the same word now, a place being
 * a register, ES, a word of the frame, or a constant.  A copy puts its target
 * in its source's class, any other write puts it in a class of its own, and
 * where paths meet two places are equal if they are on every path.  An
 * instruction not known here ends every fact.  The ones dropped, `mov` and
 * `les`, set no flags, and reading a register instead changes none.
 *
 * A `les` whose two words are in registers is moves between them, 2 clocks each
 * where it takes 24 and an address.
 *
 * An alloc is no place: a pointer may write it, and C may say `volatile`.  A
 * word of the frame that is none changes by a [bp+n] store, which the text
 * shows, or by a call, whose callee may write its arguments.  A function that
 * takes the address of such a word (va_start) is left as it is. */

enum {
	LES = RDI - RAX + 1,	/* ES's place, after AX to DI */
	NRegs,
	None = -1,
};

typedef struct Key Key;
typedef struct Tab Tab;
typedef struct Opd Opd;
typedef struct Lin Lin;
typedef struct Sec Sec;
typedef struct Rd Rd;

struct Key {
	const char *s;	/* a constant or a label; 0 for a word of the frame */
	int n;		/* its length, or the word's offset from BP */
	int b;		/* a label's section */
};

struct Tab {
	Key *k;
	uint nk;
	uint *h;	/* 1 + an index of k, 0 if free */
	uint nh;
};

struct Opd {
	enum { ONone, OReg, OSlot, OMem, OCon, OOther, OFrame } t;
	int wid;	/* bytes, 0 if it does not say */
	int n;		/* OReg: its place, for a half too; OSlot: from BP */
	const char *s;
	int len;
	const char *b, *e;	/* the text, its size too */
};

struct Lin {
	char *s, *e;	/* the line, and the next */
	int nc;		/* words copied, from place to place */
	int to[2], from[2];
	uint regs;	/* registers written otherwise */
	int off, wid;	/* bytes of the frame written */
	enum { FNext, FJmp, FJcc, FRet } flow;
	int targ;	/* a label's or a jump's: its Tab index */
	char lbl;
	char call;
	char env;	/* a call that reads DX:AX */
	char all;	/* may write anything */
	int rd;		/* 1 + a word of the frame it reads, */
	const char *rb, *re;	/* and where it says so */
	char seg;	/* ES would do */
	char drop;
	char les;	/* moves from lo and hi do for it */
	signed char reg;	/* to read instead, or None */
	signed char lo, hi;	/* a `les` of what registers hold: which */
	char made;	/* not the text's: op, a and b say it */
	const char *op;	/* an instruction known here: its name */
	int nop;
	Opd a, b;
};

struct Sec {		/* lines with no jump in or out between them */
	int l0, l1;
	int *in;	/* a place's class, by its first member; 0: unreached */
};

struct Rd {
	Tab p[1], lb[1];	/* the places, registers first; the labels */
	Lin *l;
	Sec *b;
	uint nl, nb;
	int args, allocs, rest;	/* offsets from BP where each begins */
	int esc;	/* takes the address of a word that is no alloc's */
	int *cur;	/* the classes at the line being read */
	int *more;	/* for meet() */
	int next;	/* a class not used yet */
};

static const char regname[NRegs][3] = {
	"ax", "cx", "dx", "bx", "si", "di", "es"
};

static uint
keyhash(const char *s, int n)
{
	uint h;
	int i;

	h = 2166136261u ^ (uint)n;
	for (i = 0; s && i < n; i++)
		h = (h ^ (uchar)s[i]) * 16777619u;
	return h * 2654435761u >> 7;
}

static int
lookup(Tab *t, const char *s, int n)
{
	uint i, j;
	Key *k;

	if (2 * (t->nk + 1) > t->nh) {
		t->nh = t->nh ? 2 * t->nh : 256;
		t->h = alloc(t->nh * sizeof t->h[0]);
		for (i = 0; i < t->nk; i++) {
			j = keyhash(t->k[i].s, t->k[i].n) & (t->nh - 1);
			while (t->h[j])
				j = (j + 1) & (t->nh - 1);
			t->h[j] = i + 1;
		}
	}
	for (j = keyhash(s, n) & (t->nh - 1); t->h[j]; j = (j + 1) & (t->nh - 1)) {
		k = &t->k[t->h[j] - 1];
		if (k->n == n && !k->s == !s && (!s || memcmp(k->s, s, n) == 0))
			return t->h[j] - 1;
	}
	if (!t->k)
		t->k = vnew(0, sizeof t->k[0], PFn);
	t->h[j] = ++t->nk;
	vgrow(&t->k, t->nk);
	t->k[t->nk-1] = (Key){s, n, None};
	return t->nk - 1;
}

static int
starts(const char *s, int n, const char *w)
{
	int k;

	k = strlen(w);
	return n >= k && memcmp(s, w, k) == 0;
}

static int
is(const char *s, int n, const char *w)
{
	return n == (int)strlen(w) && memcmp(s, w, n) == 0;
}

static Opd
operand(Rd *r, const char *s, const char *e)
{
	static const char *const size[] = { "byte ", "word ", "dword " };
	Opd o;
	const char *p;
	char *q;
	int k;

	memset(&o, 0, sizeof o);
	while (s < e && *s == ' ')
		s++;
	while (s < e && (e[-1] == ' ' || e[-1] == '\t'))
		e--;
	if (s == e)
		return o;
	o.b = s;
	o.e = e;
	for (k = 0; k < 3; k++)
		if (starts(s, e - s, size[k])) {
			o.wid = 1 << k;
			s += strlen(size[k]);
			if (starts(s, e - s, "ptr "))
				s += 4;
			break;
		}
	o.s = s;
	o.len = e - s;
	for (k = 0; k < NRegs; k++) {
		if (is(s, e - s, regname[k])) {
			o.t = OReg;
			o.n = k;
			o.wid = 2;
			return o;
		}
		if (k < 4 && e - s == 2 && s[0] == regname[k][0]
		 && (s[1] == 'l' || s[1] == 'h')) {
			o.t = OReg;
			o.n = k;
			o.wid = 1;
			return o;
		}
	}
	if (starts(s, e - s, "[bp") && (s[3] == '+' || s[3] == '-')) {
		o.n = strtol(s + 3, &q, 10);
		if (q == e - 1 && *q == ']') {
			o.t = o.n >= r->allocs && o.n < r->rest ? OMem : OSlot;
			return o;
		}
	}
	for (p = s; p < e; p++)
		if (isname(*p)) {
			for (k = 0; p + k < e && isname(p[k]); k++)
				;
			if (is(p, k, "bp")) {
				o.t = OFrame;
				return o;
			}
			p += k - 1;
		}
	if (memchr(s, '[', e - s))
		o.t = OMem;
	else if (*s == '-' || (*s >= '0' && *s <= '9') || *s == '_'
	      || starts(s, e - s, "seg ")
	      || is(s, e - s, "ss") || is(s, e - s, "cs"))
		o.t = OCon;	/* SS and CS stay as they are */
	else
		o.t = OOther;
	return o;
}

/* o is written, n bytes of it unless it says how many. */
static void
writes(Lin *l, Opd *o, int n)
{
	switch (o->t) {
	case OReg:
		l->regs |= 1u << o->n;
		break;
	case OSlot:
		l->off = o->n;
		l->wid = o->wid ? o->wid : n;
		break;
	case OMem:
	case OOther:	/* DS or SP */
		break;
	default:
		l->all = 1;
		break;
	}
}

static void
copies(Rd *r, Lin *l, Opd *to, Opd *from)
{
	int k;
	Opd *o;

	for (k = 0; k < 2; k++) {
		o = k ? from : to;
		(k ? l->from : l->to)[l->nc] = o->t == OReg ? o->n
			: o->t == OSlot ? lookup(r->p, 0, o->n)
			: lookup(r->p, o->s, o->len);
	}
	l->nc++;
}

/* The word of the frame that a 16-bit instruction only reads. */
static void
reads(Rd *r, Lin *l, const char *op, int n, Opd *a, Opd *b)
{
	static const char *const two[] = {
		"mov", "add", "adc", "sub", "sbb", "and", "or", "xor", "cmp",
		"test"
	};
	Opd *o;
	uint k;

	o = 0;
	if (is(op, n, "push") || is(op, n, "mul") || is(op, n, "imul")) {
		if (a->t == OSlot && a->wid == 2 && b->t == ONone)
			o = a;
	} else if (is(op, n, "cmp") && a->t == OSlot
	       && (b->t == OReg || b->t == OCon) && (a->wid | b->wid) == 2)
		o = a;
	else if (a->t == OReg && a->n < LES + is(op, n, "mov") && b->t == OSlot
	      && (a->wid | b->wid) == 2)
		for (k = 0; k < sizeof two / sizeof two[0]; k++)
			if (is(op, n, two[k]))
				o = b;
	if (!o)
		return;
	l->rd = 1 + lookup(r->p, 0, o->n);
	l->rb = o->b;
	l->re = o->e;
	l->seg = is(op, n, "mov");
}

/* What an instruction writes, besides a copy's target. */
static const struct {
	const char *op;
	enum { WNone, WDst, WBoth, WMul, WAx, WDx } w;
} instab[] = {
	{ "mov", WDst }, { "lea", WDst }, { "pop", WDst },
	{ "add", WDst }, { "adc", WDst }, { "sub", WDst }, { "sbb", WDst },
	{ "and", WDst }, { "or", WDst }, { "xor", WDst }, { "not", WDst },
	{ "neg", WDst }, { "inc", WDst }, { "dec", WDst },
	{ "shl", WDst }, { "shr", WDst }, { "sar", WDst },
	{ "rol", WDst }, { "ror", WDst }, { "rcl", WDst }, { "rcr", WDst },
	{ "push", WNone }, { "cmp", WNone }, { "test", WNone },
	{ "hlt", WNone },
	{ "xchg", WBoth },
	{ "mul", WMul }, { "imul", WMul }, { "div", WMul }, { "idiv", WMul },
	{ "cbw", WAx }, { "cwd", WDx },
};

static void
decode(Rd *r, Lin *l)
{
	const char *s, *e, *p, *op;
	Opd a, b;
	uint k;
	int n;

	s = l->s;
	e = l->e;
	while (e > s && e[-1] == '\n')
		e--;
	if (memchr(s, '"', e - s)) {
		l->all = 1;	/* a name of any characters */
		return;
	}
	if ((p = memchr(s, ';', e - s))) {
		l->env = starts(p - 1, e - p + 1, ENVCALL);
		e = p;
	}
	while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
		e--;
	if (e == s)
		return;
	if (*s != '\t') {
		if (e[-1] == ':') {
			l->lbl = 1;
			l->targ = lookup(r->lb, s, e - s - 1);
		} else
			l->all = 1;
		return;
	}
	op = ++s;
	while (s < e && *s != ' ')
		s++;
	n = s - op;
	p = memchr(s, ',', e - s);
	a = operand(r, s, p ? p : e);
	b = operand(r, p ? p + 1 : e, e);
	l->op = op;
	l->nop = n;
	l->a = a;
	l->b = b;
	if (*op == 'j' || is(op, n, "loop")) {
		l->flow = is(op, n, "jmp") ? FJmp : FJcc;
		l->regs = *op == 'l' ? GPRBIT(RCX) : 0;
		l->targ = lookup(r->lb, a.s, a.len);
		return;
	}
	if (is(op, n, "ret") || is(op, n, "retf") || is(op, n, "iret")) {
		l->flow = FRet;
		return;
	}
	if (is(op, n, "call")) {
		l->call = 1;
		l->regs = GPRBIT(RAX) | GPRBIT(RCX) | GPRBIT(RDX) | 1u << LES;
		return;
	}
	if (a.t == OFrame || b.t == OFrame
	 || (is(op, n, "lea") && b.t == OSlot))
		r->esc = 1;
	if (is(op, n, "les") && a.t == OReg) {
		if (b.t != OSlot) {
			l->regs = 1u << a.n | 1u << LES;
			return;
		}
		copies(r, l, &a, &b);
		a.n = LES;
		b.n += 2;
		copies(r, l, &a, &b);
		return;
	}
	reads(r, l, op, n, &a, &b);
	if (is(op, n, "mov") && (a.t == OReg || a.t == OSlot)
	 && (b.t == OReg || b.t == OSlot || b.t == OCon)
	 && (a.wid | b.wid) == 2) {
		copies(r, l, &a, &b);
		if (a.t == OSlot)
			writes(l, &a, 2);
		return;
	}
	for (k = 0; k < sizeof instab / sizeof instab[0]; k++)
		if (is(op, n, instab[k].op))
			break;
	if (k == sizeof instab / sizeof instab[0]) {
		l->all = 1;
		return;
	}
	switch (instab[k].w) {
	case WNone:
		break;
	case WBoth:
		if (a.t != OReg && b.t != OReg)
			l->all = 1;
		writes(l, &b, 2);
		/* fall through */
	case WDst:
		writes(l, &a, 2);
		break;
	case WMul:
		l->regs = GPRBIT(RAX) | GPRBIT(RDX);
		l->all = b.t != ONone;
		break;
	case WAx:
		l->regs = GPRBIT(RAX);
		break;
	case WDx:
		l->regs = GPRBIT(RDX);
		break;
	}
}

/* Whether line l may write place p, other than by its copies. */
static int
clobbers(Rd *r, Lin *l, uint p)
{
	int o;

	if (p < NRegs)
		return l->all || l->regs >> p & 1;
	if (r->p->k[p].s)
		return 0;
	o = r->p->k[p].n;
	if (l->all || (o + 2 > l->off && o < l->off + l->wid))
		return 1;
	return l->call && o < r->allocs && o + 2 > r->args;
}

static void
step(Rd *r, Lin *l)
{
	int k, v[2];
	uint p;

	for (k = 0; k < l->nc; k++)
		v[k] = r->cur[l->from[k]];
	if (l->all || l->call || l->wid)
		p = r->p->nk;
	else
		p = l->regs ? NRegs : 0;
	while (p-- > 0)
		if (clobbers(r, l, p))
			r->cur[p] = r->next++;
	for (k = 0; k < l->nc; k++)
		r->cur[l->to[k]] = v[k];
}

/* Has b, reached with the classes r->cur, keep what it had and they agree on.
 * Returns whether that changed it. */
static int
meet(Rd *r, Sec *b)
{
	int *first, *more, *in, chg, c, f;
	uint p, np;

	np = r->p->nk;
	chg = 0;
	if (!b->in) {
		b->in = alloc(np * sizeof b->in[0]);
		first = emalloc(r->next * sizeof first[0]);
		for (p = 0; p < np; p++) {
			c = r->cur[p];
			if (!first[c])
				first[c] = p + 1;
			b->in[p] = first[c] - 1;
		}
		free(first);
		return 1;
	}
	/* more[p]: the next class split from the one p was the first of */
	in = b->in;
	more = r->more;
	for (p = 0; p < np; p++) {
		more[p] = None;
		f = in[p];
		if (f == (int)p)
			continue;
		while (r->cur[f] != r->cur[p] && more[f] != None)
			f = more[f];
		if (r->cur[f] != r->cur[p]) {
			more[f] = p;
			f = p;
		}
		chg |= in[p] != f && f == (int)p;
		in[p] = f;
	}
	return chg;
}

static void
enter(Rd *r, Sec *b)
{
	memcpy(r->cur, b->in, r->p->nk * sizeof r->cur[0]);
	r->next = r->p->nk;
}

/* Cuts the lines at labels and after jumps.  Returns 0 if a jump goes to no
 * label here, or a label is there twice. */
static int
sections(Rd *r)
{
	Lin *l;
	uint n;
	int new;

	new = 1;
	for (n = 0; n < r->nl; n++) {
		l = &r->l[n];
		if (new || l->lbl) {
			vgrow(&r->b, ++r->nb);
			r->b[r->nb-1] = (Sec){n, n, 0};
		}
		r->b[r->nb-1].l1 = n + 1;
		if (l->lbl) {
			if (r->lb->k[l->targ].b != None)
				return 0;
			r->lb->k[l->targ].b = r->nb - 1;
		}
		new = l->flow != FNext;
	}
	for (l = r->l; l < &r->l[r->nl]; l++)
		if ((l->flow == FJmp || l->flow == FJcc)
		 && r->lb->k[l->targ].b == None)
			return 0;
	return 1;
}

/* A register that holds what l reads from the frame, or None. */
static int
holder(Rd *r, Lin *l)
{
	int k;

	if (l->rd)
		for (k = 0; k < LES + l->seg; k++)
			if (r->cur[k] == r->cur[l->rd-1])
				return k;
	return None;
}

/* Whether registers hold both words that l, a `les` from the frame, reads: the
 * low one goes to a register from l->lo, the high one to ES from l->hi. */
static int
regles(Rd *r, Lin *l)
{
	int k, n, *p;

	l->lo = l->hi = None;
	if (l->nc != 2 || l->drop)
		return 0;
	for (n = 0; n < 2; n++) {
		p = r->cur;
		if (p[l->to[n]] == p[l->from[n]]) {
			*(n ? &l->hi : &l->lo) = l->to[n];
			continue;
		}
		for (k = 0; k < LES; k++)
			if (p[k] == p[l->from[n]])
				break;
		if (k == LES)
			return 0;
		*(n ? &l->hi : &l->lo) = k;
	}
	return 1;
}

/* Reads the text of fn's body.  Returns 0 if its jumps cannot be followed. */
static int
readtext(Rd *r, char *text, Fn *fn)
{
	Lin *l;
	char *s;
	int k;

	memset(r, 0, sizeof *r);
	r->args = -6 - 2 * fn->slot;
	r->allocs = r->args + 2 * fn->arg_slot_top;
	r->rest = r->args + 2 * fn->klslot;
	for (k = 0; k < NRegs; k++)
		lookup(r->p, &"\0\1\2\3\4\5\6"[k], 1);
	for (s = text; *s; s++)
		r->nl += *s == '\n';
	r->l = alloc(r->nl * sizeof r->l[0]);
	for (s = text, l = r->l; l < &r->l[r->nl]; l++) {
		l->s = s;
		s = strchr(s, '\n') + 1;
		l->e = s;
		decode(r, l);
	}
	r->b = vnew(0, sizeof r->b[0], PFn);
	return r->nl > 0 && sections(r);
}

/* Drops from the text of fn's body the loads of values held already, and reads
 * from registers what they hold. */
static void
held(char *text, Fn *fn)
{
	Rd r[1];
	Lin *l;
	Sec *b;
	char *s, *t, *new;
	int chg, k, n0;
	uint n;

	if (!readtext(r, text, fn) || r->esc)
		return;
	r->cur = alloc(r->p->nk * sizeof r->cur[0]);
	r->more = alloc(r->p->nk * sizeof r->more[0]);
	for (n = 0; n < r->p->nk; n++)
		r->cur[n] = n;
	r->next = n;
	meet(r, r->b);
	do {
		chg = 0;
		for (b = r->b; b < &r->b[r->nb]; b++) {
			if (!b->in)
				continue;
			enter(r, b);
			for (l = &r->l[b->l0]; l < &r->l[b->l1]; l++)
				step(r, l);
			l--;
			if (l->flow == FJmp || l->flow == FJcc)
				chg |= meet(r, &r->b[r->lb->k[l->targ].b]);
			if ((l->flow == FNext || l->flow == FJcc)
			 && b + 1 < &r->b[r->nb])
				chg |= meet(r, b + 1);
		}
	} while (chg);

	for (b = r->b; b < &r->b[r->nb]; b++) {
		if (!b->in) {
			for (l = &r->l[b->l0]; l < &r->l[b->l1]; l++)
				l->reg = None;
			continue;
		}
		enter(r, b);
		for (l = &r->l[b->l0]; l < &r->l[b->l1]; l++) {
			l->drop = l->nc > 0;
			for (k = 0; k < l->nc; k++)
				if (r->cur[l->to[k]] != r->cur[l->from[k]])
					l->drop = 0;
			l->reg = holder(r, l);
			l->les = regles(r, l);
			step(r, l);
		}
	}
	/* two moves are longer than a `les`, so not in place */
	new = emalloc(2 * strlen(text) + 1);
	for (t = new, l = r->l; l < &r->l[r->nl]; l++)
		if (l->les) {
			/* ES first: the other may be written over it */
			if (l->hi != LES)
				t += sprintf(t, "\tmov es, %s\n",
					regname[(int)l->hi]);
			if (l->lo != l->to[0])
				t += sprintf(t, "\tmov %s, %s\n",
					regname[l->to[0]],
					regname[(int)l->lo]);
		} else if (!l->drop) {
			s = l->s;
			if (l->rd && l->reg != None) {
				/* shorter than what it replaces */
				n0 = l->rb - s;
				memcpy(t, s, n0);
				t += n0;
				memcpy(t, regname[(int)l->reg], 2);
				t += 2;
				s = l->s + (l->re - l->s);
			}
			memcpy(t, s, l->e - s);
			t += l->e - s;
		}
	*t = 0;
	strcpy(text, new);
	free(new);
}

/* Halves: what is read of a register, a byte at a time, and of the flags.
 *
 * A byte in a register is a word whose high half was cleared, and is compared
 * as one.  Where the high halves are 0 the low ones compare the same, for
 * equality and unsigned order.  Then nothing reads the high half, and the
 * instruction that cleared it can go, as can any that writes only registers
 * and flags not read again.
 *
 * A call reads no register but what its operand names, arguments being on the
 * stack, and DX and AX if it says so.  It leaves BX, SI and DI.  A function returns in AX and DX, and
 * restores what it names of the others.  ES is taken to be read by both. */

enum {
	/* 2k and 2k+1: the low and the high half of the register of place k,
	 * both for SI, DI and ES, which have none */
	HA = 3 << 2*(RAX - RAX),
	HC = 3 << 2*(RCX - RAX),
	HD = 3 << 2*(RDX - RAX),
	HES = 3 << 2*LES,
	FC = 1 << 2*NRegs,
	FZ = FC << 1,
	FO = FC << 2,		/* the other flags */
	FAll = FC | FZ | FO,
	HAll = (FC << 3) - 1,
	Lows = 0x55,		/* of AX, CX, DX and BX */
};

typedef struct Eff Eff;

struct Eff {
	uint use;	/* halves and flags it reads */
	uint def;	/* those it always writes */
	uint may;	/* those it may write */
	char pure;	/* and it does nothing else */
	char copy;	/* a register of two halves from another */
};

/* The halves an operand names, in an address too. */
static uint
names(const Opd *o)
{
	const char *p, *q;
	uint u;
	int k;

	u = 0;
	for (p = o->b; p < o->e; p = q) {
		for (q = p; q < o->e && isname(*q); q++)
			;
		if (q == p) {
			q++;
			continue;
		}
		if (q - p != 2)
			continue;
		for (k = 0; k < NRegs; k++)
			if (memcmp(p, regname[k], 2) == 0)
				u |= 3u << 2*k;
			else if (k < 4 && p[0] == regname[k][0]) {
				if (p[1] == 'l')
					u |= 1u << 2*k;
				if (p[1] == 'h')
					u |= 2u << 2*k;
			}
	}
	return u;
}

/* Whether o is a number, then *v is its 16 bits. */
static int
number(const Opd *o, uint *v)
{
	char *q;
	long n;

	if (o->t != OCon || o->len == 0)
		return 0;
	n = strtol(o->s, &q, o->len > 2 && o->s[1] == 'x' ? 16 : 10);
	*v = n & 0xffff;
	return q == o->s + o->len;
}

static int
isop(const Lin *l, const char *w)
{
	return l->op && is(l->op, l->nop, w);
}

static int
samereg(const Lin *l)
{
	return l->a.t == OReg && l->b.t == OReg && names(&l->a) == names(&l->b);
}

/* What a jump reads of the flags. */
static uint
jumpflags(const Lin *l)
{
	static const struct {
		const char *op;
		uint f;
	} tab[] = {
		{ "jmp", 0 }, { "jcxz", 0 }, { "loop", 0 },
		{ "je", FZ }, { "jz", FZ }, { "jne", FZ }, { "jnz", FZ },
		{ "jb", FC }, { "jc", FC }, { "jae", FC }, { "jnc", FC },
		{ "ja", FC|FZ }, { "jbe", FC|FZ },
	};
	uint k;

	for (k = 0; k < sizeof tab / sizeof tab[0]; k++)
		if (isop(l, tab[k].op))
			return tab[k].f;
	return FAll;
}

static Eff
effect(Lin *l)
{
	static const char *const logic[] = {
		"add", "sub", "and", "or", "xor", "neg", "adc", "sbb"
	};
	static const char *const shift[] = {
		"shl", "shr", "sar", "rol", "ror", "rcl", "rcr"
	};
	Eff e;
	uint k, v, to;
	int one;

	memset(&e, 0, sizeof e);
	if (l->all || l->flow == FRet) {
		e.use = *l->s == EPILOGUE ? HA|HD|HES : HAll;
		e.def = *l->s == EPILOGUE ? HAll : 0;
		e.may = HAll;
		return e;
	}
	if (!l->op)
		return e;	/* a label, or nothing */
	e.use = names(&l->a) | names(&l->b);
	if (l->call) {
		e.use |= l->env ? HA|HD|HES : HES;
		e.def = HA|HC|HD;
		e.may = HA|HC|HD|HES|FAll;
		return e;
	}
	if (l->flow != FNext) {
		e.use = jumpflags(l);
		if (isop(l, "jcxz") || isop(l, "loop"))
			e.use |= HC;
		if (isop(l, "loop"))
			e.may = HC;
		return e;
	}
	to = l->a.t == OReg ? names(&l->a) : 0;
	e.pure = to && l->b.t != OMem && l->b.t != OOther && l->b.t != OFrame;
	if (isop(l, "mov") || isop(l, "lea") || isop(l, "les")
	 || isop(l, "pop")) {
		if (to)
			e.use = names(&l->b);
		e.def = to;
		if (isop(l, "les"))
			e.def |= HES;
		e.may = e.def;
		e.pure = to && (isop(l, "lea")
			|| (isop(l, "mov") && e.pure));
		e.copy = isop(l, "mov") && l->a.t == OReg && l->b.t == OReg
			&& l->a.wid == 2 && l->a.n < 4 && l->b.n < 4;
		return e;
	}
	if (isop(l, "cmp") || isop(l, "test")) {
		e.def = e.may = FAll;
		e.pure = l->a.t != OMem && l->a.t != OOther && l->a.t != OFrame
			&& l->b.t != OMem && l->b.t != OOther
			&& l->b.t != OFrame;
		return e;
	}
	if (isop(l, "inc") || isop(l, "dec")) {
		e.def = to | FZ | FO;
		e.may = e.def;
		return e;
	}
	if (isop(l, "not")) {
		e.def = e.may = to;
		return e;
	}
	if (isop(l, "cbw") || isop(l, "cwd")) {
		e.use = isop(l, "cbw") ? HA & Lows : HA;
		e.def = isop(l, "cbw") ? HA & ~Lows : HD;
		e.may = e.def;
		e.pure = 1;
		return e;
	}
	for (k = 0; k < sizeof logic / sizeof logic[0]; k++)
		if (isop(l, logic[k])) {
			e.def = e.may = to | FAll;
			if (samereg(l) && (isop(l, "xor") || isop(l, "sub")
			 || isop(l, "sbb")))
				e.use = 0;
			if (isop(l, "adc") || isop(l, "sbb"))
				e.use |= FC;
			/* a half that is masked off is not read */
			if (isop(l, "and") && l->a.t == OReg && l->a.wid == 2
			 && number(&l->b, &v) && l->a.n < 4) {
				if ((v & 0xff) == 0)
					e.use &= ~(to & Lows);
				if (v >> 8 == 0)
					e.use &= ~(to & ~Lows);
			}
			return e;
		}
	for (k = 0; k < sizeof shift / sizeof shift[0]; k++)
		if (isop(l, shift[k])) {
			/* a count of 0 leaves the flags */
			one = number(&l->b, &v) && v == 1;
			if (isop(l, "rcl") || isop(l, "rcr"))
				e.use |= FC;
			e.def = to | (one ? FC : 0);
			if (one && k < 3)
				e.def |= FAll;
			e.may = to | FAll;
			return e;
		}
	/* push, xchg, mul, div and what else decode() knows */
	e.pure = 0;
	e.may = HAll;
	if (isop(l, "push"))
		e.may = 0;
	else if (!isop(l, "xchg"))
		e.use |= HA|HD;
	return e;
}

/* The halves and flags read from l on, if those of `out` are read after it. */
static uint
livein(const Lin *l, const Eff *e, uint out)
{
	if (e->copy)	/* a half for a half */
		return (out & ~e->def) | (out >> 2*l->a.n & 3) << 2*l->b.n;
	return (out & ~e->def) | e->use;
}

/* The high halves that are 0 after l, if those of z are before it. */
static uint
zerohigh(Lin *l, const Eff *e, uint z)
{
	uint hi, from, v;

	if (!l->op || l->a.t != OReg || l->a.n >= 4 || l->call
	 || l->flow != FNext || isop(l, "xchg") || isop(l, "les")
	 || isop(l, "push") || isop(l, "mul") || isop(l, "imul")
	 || isop(l, "div") || isop(l, "idiv"))
		return z & ~e->may;
	hi = names(&l->a) & ~Lows;
	if (hi == 0 || isop(l, "cmp") || isop(l, "test"))
		return z;	/* a low half's instruction leaves the high */
	if (samereg(l) && (isop(l, "xor") || isop(l, "sub")))
		return z | hi;
	if (l->a.wid == 1)
		return isop(l, "mov") && number(&l->b, &v) && v == 0
			? z | hi : z & ~hi;
	from = 0;
	if (l->b.t == OReg && l->b.n < 4 && l->b.wid == 2)
		from = z & names(&l->b) ? hi : 0;
	else if (number(&l->b, &v) && v < 256)
		from = hi;
	if (isop(l, "mov"))
		return (z & ~hi) | from;
	if (isop(l, "and"))
		return z | from;
	if (isop(l, "or") || isop(l, "xor"))
		return from ? z : z & ~hi;
	if (isop(l, "shr"))
		return z;
	return z & ~hi;
}

/* What l's flags say of a register, *f, after it: none, or its place and
 * whether they are those of `test`, or only ZF is. */
typedef struct Said Said;

struct Said {
	int reg;
	int all;
};

static void
says(Lin *l, const Eff *e, Said *f)
{
	int sets, logic;

	logic = isop(l, "and") || isop(l, "or") || isop(l, "xor");
	sets = logic || isop(l, "add") || isop(l, "sub") || isop(l, "adc")
		|| isop(l, "sbb") || isop(l, "inc") || isop(l, "dec")
		|| isop(l, "neg");
	if (isop(l, "test") && samereg(l))
		sets = logic = 1;
	if (sets && l->a.t == OReg && l->a.wid == 2) {
		f->reg = l->a.n;
		f->all = logic;
	} else if (e->may & FAll || (f->reg != None && e->may >> 2*f->reg & 3))
		f->reg = None;
}

/* Whether l only sets the flags by a register, as `test r, r` does. */
static int
istest(Lin *l)
{
	uint v;

	if (l->a.t != OReg)
		return 0;
	if (isop(l, "test") || isop(l, "or") || isop(l, "and"))
		return samereg(l);
	return isop(l, "cmp") && number(&l->b, &v) && v == 0;
}

/* Whether l, but for the flags, leaves the halves of `out` as they are, those of
 * z being 0: it clears one that is 0, or masks nothing off. */
static int
isnoop(Lin *l, uint z, uint out)
{
	uint v, lo, hi;

	if (l->a.t != OReg || l->a.n >= 4)
		return 0;
	lo = names(&l->a) & Lows & out;
	hi = names(&l->a) & ~Lows & out;
	if (isop(l, "xor") && samereg(l))
		return !lo && !(hi & ~z);
	if (isop(l, "and") && l->a.wid == 2 && number(&l->b, &v))
		return (!lo || (v & 0xff) == 0xff)
		    && (!(hi & ~z) || v >> 8 == 0xff);
	return 0;
}

/* Has the word registers of l, which compares or masks, be their low halves,
 * if that does the same where `out` is read after it. */
static int
tolow(Lin *l, uint z, uint out)
{
	uint v, hi;
	int num;

	if (l->a.t != OReg || l->a.wid != 2 || l->a.n >= 4 || out & FO)
		return 0;
	hi = names(&l->a) & ~Lows;
	num = number(&l->b, &v) && v < 256;
	if (isop(l, "and") && num) {
		if (out & hi)
			return 0;
	} else if (isop(l, "cmp") || istest(l)) {
		if (!(z & hi))
			return 0;
		if (!num && (l->b.t != OReg || l->b.wid != 2 || l->b.n >= 4
		 || !(z & names(&l->b))))
			return 0;
	} else
		return 0;
	((char *)l->a.s)[1] = 'l';
	l->a.wid = 1;
	if (l->b.t == OReg) {
		((char *)l->b.s)[1] = 'l';
		l->b.wid = 1;
	}
	return 1;
}

/* Whether m loads the register that l compares, or masks for the flags, and
 * that nothing reads after it: then l can read memory. */
static int
canfold(Lin *m, Lin *l, uint out)
{
	if (!isop(m, "mov") || m->a.t != OReg || m->a.n >= LES
	 || (m->b.t != OMem && m->b.t != OSlot) || m->b.wid != m->a.wid
	 || l->a.t != OReg || names(&l->a) != names(&m->a)
	 || out & names(&l->a))
		return 0;
	if (istest(l))
		return 1;
	return (isop(l, "cmp") || isop(l, "and") || isop(l, "test"))
	    && (l->b.t == OCon || (l->b.t == OReg && l->b.n < LES))
	    && !(names(&l->b) & names(&l->a));
}

/* Has l read what m loads into a register from memory. */
static void
fold(Lin *m, Lin *l)
{
	static const char zero[] = "0";

	if (istest(l)) {
		memset(&l->b, 0, sizeof l->b);
		l->b.t = OCon;
		l->b.s = l->b.b = zero;
		l->b.e = zero + 1;
		l->b.len = 1;
		l->op = "cmp";
	} else
		l->op = isop(l, "cmp") ? "cmp" : "test";
	l->nop = strlen(l->op);
	l->a = m->b;
	l->made = 1;
}

static void
drop(Lin *l, Eff *e)
{
	l->drop = 1;
	l->op = 0;
	memset(e, 0, sizeof *e);
}

/* What is read after b, in[] being what is read from each section on. */
static uint
liveout(Rd *r, Sec *b, uint *in)
{
	Lin *l;
	uint u;

	l = &r->l[b->l1 - 1];
	u = 0;
	if (l->flow == FJmp || l->flow == FJcc)
		u |= in[r->lb->k[l->targ].b];
	if (l->flow == FNext || l->flow == FJcc)
		u |= in[b - r->b + 1];
	return u;
}

/* Finds what is read from each section on. */
static void
live(Rd *r, Eff *e, uint *in)
{
	Sec *b;
	int chg, n;
	uint u;

	memset(in, 0, r->nb * sizeof in[0]);
	in[r->nb] = HAll;	/* past the last line: not known */
	do {
		chg = 0;
		for (b = &r->b[r->nb]; b-- > r->b;) {
			u = liveout(r, b, in);
			for (n = b->l1; n-- > b->l0;)
				u = livein(&r->l[n], &e[n], u);
			chg |= in[b - r->b] != u;
			in[b - r->b] = u;
		}
	} while (chg);
}

/* Finds the high halves that are 0 before each line. */
static void
zeros(Rd *r, Eff *e, uint *z)
{
	Lin *l;
	Sec *b;
	uint *in, u, n;
	int chg, k, to[2];

	in = alloc(r->nb * sizeof in[0]);
	/* a section that nothing here goes to is entered from outside */
	for (n = 0; n < r->nb; n++) {
		l = &r->l[r->b[n].l1 - 1];
		if (l->flow == FJmp || l->flow == FJcc)
			in[r->lb->k[l->targ].b] = HAll;
		if ((l->flow == FNext || l->flow == FJcc) && n + 1 < r->nb)
			in[n+1] = HAll;
	}
	in[0] = 0;
	do {
		chg = 0;
		for (b = r->b; b < &r->b[r->nb]; b++) {
			u = in[b - r->b] & HAll & ~(FAll | HES | Lows);
			for (n = b->l0; n < (uint)b->l1; n++) {
				z[n] = u;
				u = zerohigh(&r->l[n], &e[n], u);
			}
			l = &r->l[b->l1 - 1];
			to[0] = to[1] = None;
			if (l->flow == FJmp || l->flow == FJcc)
				to[0] = r->lb->k[l->targ].b;
			if ((l->flow == FNext || l->flow == FJcc)
			 && b + 1 < &r->b[r->nb])
				to[1] = b - r->b + 1;
			for (k = 0; k < 2; k++)
				if (to[k] != None && in[to[k]] & ~u) {
					in[to[k]] &= u;
					chg = 1;
				}
		}
	} while (chg);
}

/* Drops, narrows and folds what b's lines allow; returns whether any did.
 * None of it has a half read that was not before, so that in[] stands. */
static int
shorten(Rd *r, Sec *b, Eff *e, uint *z, uint *in, char *same)
{
	Lin *l;
	Said f;
	uint u;
	int chg, m, n;

	f.reg = None;
	f.all = 0;
	for (n = b->l0; n < b->l1; n++) {
		l = &r->l[n];
		same[n] = 0;
		if (istest(l) && l->a.wid == 2 && f.reg == l->a.n)
			same[n] = 1 + f.all;
		says(l, &e[n], &f);
	}
	chg = 0;
	u = liveout(r, b, in);
	for (n = b->l1; n-- > b->l0;) {
		l = &r->l[n];
		if (!l->op)
			goto Next;
		if ((e[n].pure && !(e[n].may & u))
		 || same[n] == 2 || (same[n] == 1 && !(u & (FC|FO)))
		 || (!(u & FAll) && isnoop(l, 0, u))) {
			drop(l, &e[n]);
			chg = 1;
			continue;
		}
		if (tolow(l, z[n], u)) {
			e[n] = effect(l);
			chg = 1;
		}
		for (m = n - 1; m >= b->l0 && r->l[m].drop; m--)
			;
		if (m >= b->l0 && canfold(&r->l[m], l, u)) {
			fold(&r->l[m], l);
			drop(&r->l[m], &e[m]);
			e[n] = effect(l);
			chg = 1;
		}
	Next:
		u = livein(l, &e[n], u);
	}
	return chg;
}

static void
halves(char *text, Fn *fn)
{
	Rd r[1];
	Lin *l;
	Sec *b;
	Eff *e;
	uint *in, *z, u;
	char *t, *same, *new;
	int chg, n;

	if (!readtext(r, text, fn))
		return;
	in = alloc((r->nb + 1) * sizeof in[0]);
	z = alloc(r->nl * sizeof z[0]);
	e = alloc(r->nl * sizeof e[0]);
	same = alloc(r->nl);
	for (n = 0; n < (int)r->nl; n++)
		e[n] = effect(&r->l[n]);
	zeros(r, e, z);
	live(r, e, in);

	/* First, and apart from the rest, what changes no register at all: z
	 * says so of the values, and they stay the same. */
	for (b = r->b; b < &r->b[r->nb]; b++) {
		u = liveout(r, b, in);
		for (n = b->l1; n-- > b->l0;) {
			l = &r->l[n];
			if (!(u & FAll) && l->op && isnoop(l, z[n], HAll))
				drop(l, &e[n]);
			u = livein(l, &e[n], u);
		}
	}
	do {
		live(r, e, in);
		chg = 0;
		for (b = r->b; b < &r->b[r->nb]; b++)
			chg |= shorten(r, b, e, z, in, same);
	} while (chg);

	/* a line made is shorter than the two it was */
	new = emalloc(strlen(text) + 1);
	t = new;
	for (l = r->l; l < &r->l[r->nl]; l++)
		if (l->made)
			t += sprintf(t, "\t%s %.*s, %.*s\n", l->op,
				(int)(l->a.e - l->a.b), l->a.b,
				(int)(l->b.e - l->b.b), l->b.b);
		else if (!l->drop) {
			memcpy(t, l->s, l->e - l->s);
			t += l->e - l->s;
		}
	*t = 0;
	strcpy(text, new);
	free(new);
}

/* The text may grow, to twice its length at most. */
void
i8086_peep(char *text, Fn *fn)
{
	static int on = -1;

	if (on == -1)
		on = getenv("QBE_NOPEEP") == 0;
	/* longjmp() returns to where the frame is not what it was */
	if (!on || calls_setjmp(fn))
		return;
	held(text, fn);
	halves(text, fn);
}

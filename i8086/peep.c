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
	char all;	/* may write anything */
	int rd;		/* 1 + a word of the frame it reads, */
	const char *rb, *re;	/* and where it says so */
	char seg;	/* ES would do */
	char drop;
	signed char reg;	/* to read instead, or None */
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
	if ((p = memchr(s, ';', e - s)))
		e = p;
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

/* Drops from the text of fn's body the loads of values held already, and reads
 * from registers what they hold. */
void
i8086_held(char *text, Fn *fn)
{
	static int on = -1;
	Rd r[1];
	Lin *l;
	Sec *b;
	char *s, *t;
	int chg, k, n0;
	uint n;

	if (on == -1)
		on = getenv("QBE_NOPEEP") == 0;
	/* longjmp() returns to where the frame is not what it was */
	if (!on || calls_setjmp(fn))
		return;
	memset(r, 0, sizeof r);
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
	if (r->nl == 0 || r->esc || !sections(r))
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
			step(r, l);
		}
	}
	for (t = text, l = r->l; l < &r->l[r->nl]; l++)
		if (!l->drop) {
			s = l->s;
			if (l->rd && l->reg != None) {
				/* shorter than what it replaces */
				n0 = l->rb - s;
				memmove(t, s, n0);
				t += n0;
				memcpy(t, regname[(int)l->reg], 2);
				t += 2;
				s = l->s + (l->re - l->s);
			}
			memmove(t, s, l->e - s);
			t += l->e - s;
		}
	*t = 0;
}

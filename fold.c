#include "all.h"

/* boring folding code */

static int
iscon(Con *c, int w, uint64_t k)
{
	if (c->type != CBits)
		return 0;
	if (w)
		return (uint64_t)c->bits.i == k;
	else
		return (uint32_t)c->bits.i == (uint32_t)k;
}

int
foldint(Con *res, int op, int w, Con *cl, Con *cr)
{
	union {
		int64_t s;
		uint64_t u;
		float fs;
		double fd;
	} l, r;
	uint64_t x;
	Sym sym;
	int typ;

	memset(&sym, 0, sizeof sym);
	typ = CBits;
	l.s = cl->bits.i;
	r.s = cr->bits.i;
	if (op == Oadd) {
		if (cl->type == CAddr) {
			if (cr->type == CAddr)
				return 1;
			typ = CAddr;
			sym = cl->sym;
		}
		else if (cr->type == CAddr) {
			typ = CAddr;
			sym = cr->sym;
		}
	}
	else if (op == Osub) {
		if (cl->type == CAddr) {
			if (cr->type != CAddr) {
				typ = CAddr;
				sym = cl->sym;
			} else if (!symeq(cl->sym, cr->sym))
				return 1;
		}
		else if (cr->type == CAddr)
			return 1;
	}
	else if (op == Oaddfo) {
		/* i8086: the segment stays, a symbol's too */
		if (cr->type == CAddr)
			return 1;
		typ = cl->type;
		sym = cl->sym;
	}
	else if (cl->type == CAddr || cr->type == CAddr)
		return 1;
	if (op == Odiv || op == Orem || op == Oudiv || op == Ourem) {
		if (iscon(cr, w, 0))
			return 1;
		if (op == Odiv || op == Orem) {
			x = w ? INT64_MIN : INT32_MIN;
			if (iscon(cr, w, -1))
			if (iscon(cl, w, x))
				return 1;
		}
	}
	switch (op) {
	case Oadd:  x = l.u + r.u; break;
	case Osub:  x = l.u - r.u; break;
	case Oaddfo:
		x = l.u + (int32_t)r.u;
		if (typ == CBits)
			x = (l.u & ~(uint64_t)0xffff) | (x & 0xffff);
		break;
	case Oneg:  x = -l.u; break;
	case Odiv:  x = w ? l.s / r.s : (int32_t)l.s / (int32_t)r.s; break;
	case Orem:  x = w ? l.s % r.s : (int32_t)l.s % (int32_t)r.s; break;
	case Oudiv: x = w ? l.u / r.u : (uint32_t)l.u / (uint32_t)r.u; break;
	case Ourem: x = w ? l.u % r.u : (uint32_t)l.u % (uint32_t)r.u; break;
	case Omul:  x = l.u * r.u; break;
	case Oand:  x = l.u & r.u; break;
	case Oor:   x = l.u | r.u; break;
	case Oxor:  x = l.u ^ r.u; break;
	case Osar:  x = (w ? l.s : (int32_t)l.s) >> (r.u & (31|w<<5)); break;
	case Oshr:  x = (w ? l.u : (uint32_t)l.u) >> (r.u & (31|w<<5)); break;
	case Oshl:  x = l.u << (r.u & (31|w<<5)); break;
	case Oextsb: x = (int8_t)l.u;   break;
	case Oextub: x = (uint8_t)l.u;  break;
	case Oextsh: x = (int16_t)l.u;  break;
	case Oextuh: x = (uint16_t)l.u; break;
	/* On i8086 (T.wordsz==2) `w` is 16 bits: extsw is cwd and
	 * extuw is xor dx, dx. */
	case Oextsw: x = T.wordsz == 2 ? (int16_t)l.u : (int32_t)l.u; break;
	case Oextuw: x = T.wordsz == 2 ? (uint16_t)l.u : (uint32_t)l.u; break;
	case Ostosi: x = w ? (int64_t)cl->bits.s : (int32_t)cl->bits.s; break;
	case Ostoui: x = w ? (uint64_t)cl->bits.s : (uint32_t)cl->bits.s; break;
	case Odtosi: x = w ? (int64_t)cl->bits.d : (int32_t)cl->bits.d; break;
	case Odtoui: x = w ? (uint64_t)cl->bits.d : (uint32_t)cl->bits.d; break;
	case Ocast:
		x = l.u;
		if (cl->type == CAddr) {
			typ = CAddr;
			sym = cl->sym;
		}
		break;
	default:
		if (Ocmpw <= op && op <= Ocmpl1) {
			/* Compare at the operands' width: sign-extending
			 * both from it keeps the unsigned order too.  On
			 * i8086 `w` is 16 bits and `l` 32. */
			if (op <= Ocmpw1) {
				if (T.wordsz == 2) {
					l.u = (int16_t)l.u;
					r.u = (int16_t)r.u;
				} else {
					l.u = (int32_t)l.u;
					r.u = (int32_t)r.u;
				}
			} else {
				if (T.wordsz == 2) {
					l.u = (int32_t)l.u;
					r.u = (int32_t)r.u;
				}
				op -= Ocmpl - Ocmpw;
			}
			switch (op - Ocmpw) {
			case Ciule: x = l.u <= r.u; break;
			case Ciult: x = l.u < r.u;  break;
			case Cisle: x = l.s <= r.s; break;
			case Cislt: x = l.s < r.s;  break;
			case Cisgt: x = l.s > r.s;  break;
			case Cisge: x = l.s >= r.s; break;
			case Ciugt: x = l.u > r.u;  break;
			case Ciuge: x = l.u >= r.u; break;
			case Cieq:  x = l.u == r.u; break;
			case Cine:  x = l.u != r.u; break;
			default: die("unreachable");
			}
		}
		else if (Ocmps <= op && op <= Ocmps1) {
			switch (op - Ocmps) {
			case Cfle: x = l.fs <= r.fs; break;
			case Cflt: x = l.fs < r.fs;  break;
			case Cfgt: x = l.fs > r.fs;  break;
			case Cfge: x = l.fs >= r.fs; break;
			case Cfne: x = l.fs != r.fs; break;
			case Cfeq: x = l.fs == r.fs; break;
			case Cfo: x = l.fs < r.fs || l.fs >= r.fs; break;
			case Cfuo: x = !(l.fs < r.fs || l.fs >= r.fs); break;
			default: die("unreachable");
			}
		}
		else if (Ocmpd <= op && op <= Ocmpd1) {
			switch (op - Ocmpd) {
			case Cfle: x = l.fd <= r.fd; break;
			case Cflt: x = l.fd < r.fd;  break;
			case Cfgt: x = l.fd > r.fd;  break;
			case Cfge: x = l.fd >= r.fd; break;
			case Cfne: x = l.fd != r.fd; break;
			case Cfeq: x = l.fd == r.fd; break;
			case Cfo: x = l.fd < r.fd || l.fd >= r.fd; break;
			case Cfuo: x = !(l.fd < r.fd || l.fd >= r.fd); break;
			default: die("unreachable");
			}
		}
		else
			die("unreachable");
	}
	*res = (Con){.type=typ, .sym=sym, .bits={.i=x}};
	return 0;
}

static void
foldflt(Con *res, int op, int w, Con *cl, Con *cr)
{
	float xs, ls, rs;
	double xd, ld, rd;

	if (cl->type != CBits || cr->type != CBits)
		err("invalid address operand for '%s'", optab[op].name);
	*res = (Con){.type = CBits};
	memset(&res->bits, 0, sizeof(res->bits));
	if (w)  {
		ld = cl->bits.d;
		rd = cr->bits.d;
		switch (op) {
		case Oadd: xd = ld + rd; break;
		case Osub: xd = ld - rd; break;
		case Oneg: xd = -ld; break;
		case Odiv: xd = ld / rd; break;
		case Omul: xd = ld * rd; break;
		case Oswtof: xd = T.wordsz == 2 ? (int16_t)cl->bits.i : (int32_t)cl->bits.i; break;
		case Ouwtof: xd = T.wordsz == 2 ? (uint16_t)cl->bits.i : (uint32_t)cl->bits.i; break;
		case Osltof: xd = (int64_t)cl->bits.i; break;
		case Oultof: xd = T.wordsz == 2 ? (uint32_t)cl->bits.i : (uint64_t)cl->bits.i; break;
		case Oexts: xd = cl->bits.s; break;
		case Ocast: xd = ld; break;
		default: die("unreachable");
		}
		res->bits.d = xd;
		res->flt = 2;
	} else {
		ls = cl->bits.s;
		rs = cr->bits.s;
		switch (op) {
		case Oadd: xs = ls + rs; break;
		case Osub: xs = ls - rs; break;
		case Oneg: xs = -ls; break;
		case Odiv: xs = ls / rs; break;
		case Omul: xs = ls * rs; break;
		case Oswtof: xs = T.wordsz == 2 ? (int16_t)cl->bits.i : (int32_t)cl->bits.i; break;
		case Ouwtof: xs = T.wordsz == 2 ? (uint16_t)cl->bits.i : (uint32_t)cl->bits.i; break;
		case Osltof: xs = (int64_t)cl->bits.i; break;
		case Oultof: xs = T.wordsz == 2 ? (uint32_t)cl->bits.i : (uint64_t)cl->bits.i; break;
		case Otruncd: xs = cl->bits.d; break;
		case Ocast: xs = ls; break;
		default: die("unreachable");
		}
		res->bits.s = xs;
		res->flt = 1;
	}
}

/* i8086 (T.wordsz==2): a `w` op is 16 bits wide.  Fold it at that
 * width: each integer operand narrowed to 16 bits (zero-extended for
 * the unsigned ops, sign-extended otherwise), the 32-bit fold run on
 * those, and the result narrowed again, sign-extended.  Folding `w` at
 * 32 bits kept the high bits a 16-bit register never has, so a folded
 * `sub 1039, 64449` was -63410 where the machine computes 2126, and an
 * `extsw` of it, a div by it or a compare with it went wrong.  An
 * address operand keeps the 32-bit fold (its offset is the linker's).
 * Returns 1 when the op is not folded. */
static int
foldw16(Con *res, int op, Con *cl, Con *cr)
{
	Con a, b;
	int uns;

	if (cl->type != CBits || cr->type != CBits)
		return foldint(res, op, 0, cl, cr);
	a = *cl;
	b = *cr;
	uns = op == Oudiv || op == Ourem || op == Oshr;
	a.bits.i = uns ? (int64_t)(uint16_t)a.bits.i : (int64_t)(int16_t)a.bits.i;
	b.bits.i = uns ? (int64_t)(uint16_t)b.bits.i : (int64_t)(int16_t)b.bits.i;
	if (op == Osar || op == Oshr || op == Oshl)
		b.bits.i &= 15;
	if ((op == Odiv || op == Orem) && a.bits.i == INT16_MIN && b.bits.i == -1)
		return 1;
	if (foldint(res, op, 0, &a, &b))
		return 1;
	if (res->type == CBits && !res->flt)
		res->bits.i = (int16_t)res->bits.i;
	return 0;
}

static Ref
opfold(int op, int cls, Con *cl, Con *cr, Fn *fn)
{
	Ref r;
	Con c;

	if (cls == Kw && T.wordsz == 2
	&& !(Ocmpw <= op && op <= Ocmpl1)
	&& !(Ocmps <= op && op <= Ocmpd1)
	&& op != Ocast && op != Ostosi && op != Ostoui
	&& op != Odtosi && op != Odtoui) {
		if (foldw16(&c, op, cl, cr))
			return R;
	} else if (cls == Kw || cls == Kl) {
		/* `w` means "fold as a 64-bit op".  On i8086 (T.wordsz==2) Kl is
		 * 32-bit (`long` / far ptr = 4 bytes), so Kl must fold with 32-bit
		 * semantics — otherwise e.g. (int32_t)0x80000000 >> 1 folds as the
		 * positive 64-bit 2147483648 (=> 0x40000000) instead of the 32-bit
		 * sign-extended 0xC0000000.  That broke MicroPython's
		 * MP_SMALL_INT_MAX (= ~((mp_int_t)MSBIT_HIGH >> 1)), making every
		 * `1 << n` falsely trip the small-int overflow check.  Gated on
		 * wordsz so non-i8086 targets are byte-identical. */
		if (foldint(&c, op, cls == Kl && T.wordsz != 2, cl, cr))
			return R;
	} else
		foldflt(&c, op, cls == Kd, cl, cr);
	if (!KWIDE(cls))
		c.bits.i &= 0xffffffff;
	r = newcon(&c, fn);
	assert(!(cls == Ks || cls == Kd) || c.flt);
	return r;
}

/* used by GVN */
Ref
foldref(Fn *fn, Ins *i)
{
	Ref rr;
	Con *cl, *cr;

	if (rtype(i->to) != RTmp)
		return R;
	if (optab[i->op].canfold) {
		if (rtype(i->arg[0]) != RCon)
			return R;
		cl = &fn->con[i->arg[0].val];
		rr = i->arg[1];
		if (req(rr, R))
		    rr = CON_Z;
		if (rtype(rr) != RCon)
			return R;
		cr = &fn->con[rr.val];

		return opfold(i->op, i->cls, cl, cr, fn);
	}
	return R;
}

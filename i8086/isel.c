#include "all.h"

/* Instruction selection for 8086/286/386 16-bit mode
 *
 * This is a minimal implementation to get started.
 * It needs significant expansion to handle all QBE IR operations.
 */

static int
is_addr_arg(Ins *i, Ref *r)
{
	/* Returns 1 if r is the pointer-position operand of a non-far
	 * load or store.  Fast-local alloc addresses used in this slot
	 * can be safely narrowed to Kw — the SS-relative offset is the
	 * direct stack location and the high half (SS segment) is
	 * implicit from [bp+X] addressing. */
	if (!i)
		return 0;
	switch (i->op) {
	case Ostoreb:
	case Ostoreh:
	case Ostorew:
	case Ostorel:
	case Ostores:
	case Ostored:
		return r == &i->arg[1];
	case Oload:
	case Oloadsb:
	case Oloadub:
	case Oloadsh:
	case Oloaduh:
	case Oloadsw:
	case Oloaduw:
		return r == &i->arg[0];
	default:
		return 0;
	}
}

static void
fixarg(Ref *r, int k, Ins *i, Fn *fn)
{
	Ref r0, r1;
	int s;

	r0 = r1 = *r;

	switch (rtype(r0)) {
	case RCon:
		/* Constants can be used directly in most x86 instructions */
		/* Only load into temp if absolutely necessary */
		break;
	case RTmp:
		/* Check if this is a stack slot */
		if (isreg(r0))
			break;
		s = fn->tmp[r0.val].slot;
		if (s != -1) {
			/* Fast local: this temp's "value" is the address of a
			 * stack slot allocated by Oalloc4/8/16.  Materialize
			 * the address into a fresh temp via Oaddr (lea bp+off)
			 * before each use — mirrors amd64/isel.c.
			 *
			 * Use the ORIGINAL temp's class for the materialized
			 * address.  alloc4 results have class Kw on i8086
			 * (medium-model near pointers are 16-bit), so this keeps
			 * the address temp register-resident — important since
			 * spill.c forces Kl temps to be slot-resident, and a Kl
			 * address temp would become an RSlot that storew/loadw
			 * would write/read directly instead of dereferencing.
			 *
			 * In compact/large/huge the original alloc tmp has class
			 * Kl (default pointers are 32-bit far) so the synthesized
			 * address is normally lowered through the Oaddr Kl→Slot
			 * handler that writes SS:off into a 4-byte spill slot.
			 * But when the address is consumed directly by a near
			 * load/store (`storew %v, %x`), narrowing back to Kw
			 * avoids that spill: the load/store dereferences the
			 * stack slot using BP-relative addressing, and SS is
			 * implicit.  Escape uses (passing &x to a function,
			 * storing &x into a pointer variable) still materialize
			 * the synthesized far pointer via the Kl path. */
			int ak = fn->tmp[r0.val].cls;
			if (ak == Kl && is_addr_arg(i, r))
				ak = Kw;
			r1 = newtmp("isel", ak, fn);
			emit(Oaddr, ak, r1, SLOT(s), R);
			break;
		}
		/* Check class compatibility */
		if (k == Kw && fn->tmp[r0.val].cls == Kl) {
			/* Need to narrow */
			/* For now, just use as-is */
		}
		break;
	}
	*r = r1;
}

/* Select a comparison, and return the one selected.  Its result may be R:
 * then the flags are, for seljmp(). */
static int
selcmp(Ins i, int k, int cmp, Fn *fn)
{
	Ins *i0;
	Con *c;
	Ref r;
	int32_t v;

	/* For x86, comparisons work as:
	 * 1. cmp arg0, arg1  (sets flags)
	 * 2. setCC dest      (sets dest based on flags)
	 *
	 * setCC needs an 8-bit-capable register (AX/BX/CX/DX low/high).
	 * The register allocator doesn't currently know about this; for
	 * non-byte-capable destinations the emit phase emits an `al`
	 * fallback (with comment).  TODO: hint or constraint mechanism.
	 */

	/* emit.c's emitcmp() takes 32-bit comparisons as Oc*l and 16-bit ones
	 * as Oc*w, any mix of slot, constant and register. */

	/* 8086 cmp requires reg/mem on the left and immediate on the right;
	 * `cmp imm, reg` is illegal.  If the operands are flipped, swap them
	 * and invert the comparison so the flag-test semantics are preserved.
	 * (Equality/inequality are swap-symmetric; ordering relations need
	 * the operator inverted: a < b ↔ b > a, etc.) */
	if (rtype(i.arg[0]) == RCon && rtype(i.arg[1]) != RCon) {
		Ref tmp = i.arg[0]; i.arg[0] = i.arg[1]; i.arg[1] = tmp;
		switch (cmp) {
		case Cislt: cmp = Cisgt; break;
		case Cisgt: cmp = Cislt; break;
		case Cisle: cmp = Cisge; break;
		case Cisge: cmp = Cisle; break;
		case Ciult: cmp = Ciugt; break;
		case Ciugt: cmp = Ciult; break;
		case Ciule: cmp = Ciuge; break;
		case Ciuge: cmp = Ciule; break;
		/* Cieq, Cine: swap-symmetric */
		}
	}
	/* A 32-bit order is a subtraction, whose flags give < and >= only:
	 * a > n is a >= n+1 where n+1 exists, or else n < a. */
	if (k == Kl && (cmp == Cisgt || cmp == Cisle
	    || cmp == Ciugt || cmp == Ciule)) {
		c = rtype(i.arg[1]) == RCon ? &fn->con[i.arg[1].val] : 0;
		v = c ? (int32_t)c->bits.i : 0;
		if (c && c->type == CBits
		 && v != (cmp == Cisgt || cmp == Cisle ? INT32_MAX : -1)) {
			i.arg[1] = getcon((int64_t)v + 1, fn);
			cmp = cmp == Cisgt ? Cisge : cmp == Cisle ? Cislt
			    : cmp == Ciugt ? Ciuge : Ciult;
		} else {
			r = i.arg[0];
			i.arg[0] = i.arg[1];
			i.arg[1] = r;
			cmp = cmp == Cisgt ? Cislt : cmp == Cisle ? Cisge
			    : cmp == Ciugt ? Ciult : Ciuge;
		}
	}
	/* Two-constant cmp (`cmp imm, imm`) is illegal in any register/memory
	 * combination 8086 supports.  Hoist arg[0] into a fresh temp so the
	 * generated form becomes `cmp reg, imm`.  The Ocopy must execute
	 * before the cmp, so emit it AFTER emiti() — QBE's instruction buffer
	 * fills backwards (last emit() runs first at runtime). */
	Ref hoist_src = R;
	Ref hoist_dst = R;
	if (rtype(i.arg[0]) == RCon && rtype(i.arg[1]) == RCon) {
		hoist_src = i.arg[0];
		hoist_dst = newtmp("isel", k, fn);
		i.arg[0] = hoist_dst;
	}

	if (k == Kl) {
		switch (cmp) {
		case Cieq:  i.op = Oceql; break;
		case Cine:  i.op = Ocnel; break;
		case Cislt: i.op = Ocsltl; break;
		case Cisgt: i.op = Ocsgtl; break;
		case Cisle: i.op = Ocslel; break;
		case Cisge: i.op = Ocsgel; break;
		case Ciult: i.op = Ocultl; break;
		case Ciugt: i.op = Ocugtl; break;
		case Ciule: i.op = Oculel; break;
		case Ciuge: i.op = Ocugel; break;
		default:
			die("unsupported comparison %d", cmp);
		}
	} else {
		switch (cmp) {
		case Cieq:  i.op = Oceqw; break;
		case Cine:  i.op = Ocnew; break;
		case Cislt: i.op = Ocsltw; break;
		case Cisgt: i.op = Ocsgtw; break;
		case Cisle: i.op = Ocslew; break;
		case Cisge: i.op = Ocsgew; break;
		case Ciult: i.op = Ocultw; break;
		case Ciugt: i.op = Ocugtw; break;
		case Ciule: i.op = Oculew; break;
		case Ciuge: i.op = Ocugew; break;
		default:
			die("unsupported comparison %d", cmp);
		}
	}

	emiti(i);
	if (!req(hoist_dst, R))
		emit(Ocopy, k, hoist_dst, hoist_src, R);
	i0 = curi;
	fixarg(&i0->arg[0], k, i0, fn);
	fixarg(&i0->arg[1], k, i0, fn);
	/* Hint the register allocator to avoid SI/DI/BP/SP/ES/DS for the
	 * result.  setCC needs an 8-bit-capable register and these have none.
	 * hint.m is consulted only under register pressure (after exhausting
	 * the per-temp hint.r preference), so this is a soft preference, not
	 * a hard constraint.  When rega ignores it the emit phase falls back
	 * to a setCC al + movzx <dst>, al sequence (correct codegen, but it
	 * clobbers AL silently). */
	if (rtype(i0->to) == RTmp && i0->to.val >= Tmp0) {
		fn->tmp[i0->to.val].hint.m
		    |= BIT(RSI) | BIT(RDI) | BIT(RBP) | BIT(RSP)
		    |  BIT(RES) | BIT(RDS);
	}
	return cmp;
}

/* The instruction of b that defines r, if only one instruction or jump
 * reads r. */
static Ins *
defonce(Ref r, Blk *b, Fn *fn)
{
	Ins *i;

	if (rtype(r) != RTmp || isreg(r) || fn->tmp[r.val].nuse != 1)
		return 0;
	for (i = &b->ins[b->nins]; i != b->ins;)
		if (req((--i)->to, r))
			return i;
	return 0;
}

/* A comparison of this block that only the jump reads, perhaps through
 * `xor 1`, moves to the block's end, where the jump reads its flags.  It is
 * the first thing selected, so that it is the last to run: the address of a
 * phi's argument, selected after it, may be rounded with an `and`. */
static void
seljmp(Blk *b, Fn *fn)
{
	Ref r;
	Ins *i, *x, cmp;
	Blk *s;
	int k, c;

	if (b->jmp.type != Jjnz)
		return;
	x = 0;
	i = defonce(b->jmp.arg, b, fn);
	if (i && i->op == Oxor && i->cls == Kw && rtype(i->arg[1]) == RCon
	 && fn->con[i->arg[1].val].type == CBits
	 && fn->con[i->arg[1].val].bits.i == 1) {
		x = i;
		i = defonce(i->arg[0], b, fn);
	}
	if (i && b->s1 != b->s2 && iscmp(i->op, &k, &c) && c < NCmpI) {
		cmp = *i;
		cmp.to = R;
		*i = (Ins){.op = Onop};
		if (x) {
			*x = (Ins){.op = Onop};
			s = b->s1;
			b->s1 = b->s2;
			b->s2 = s;
		}
		b->jmp.type = Jjf + selcmp(cmp, k, c, fn);
		b->jmp.arg = R;
		return;
	}
	/* test reg, reg; jnz label */
	r = b->jmp.arg;
	fixarg(&r, Kw, 0, fn);
	b->jmp.arg = r;
}

static void
seldiv(Ins i, Fn *fn, int issigned)
{
	Ins *i0;

	/* x86 division is special:
	 * - Dividend is in DX:AX (32-bit)
	 * - Divisor is the operand
	 * - Quotient goes to AX, remainder to DX
	 *
	 * For signed division (idiv):
	 *   mov ax, dividend
	 *   cwd              ; sign-extend AX into DX:AX
	 *   idiv divisor
	 *
	 * For unsigned division (div):
	 *   mov ax, dividend
	 *   xor dx, dx       ; zero-extend into DX:AX
	 *   div divisor
	 *
	 * The emit phase will handle this specially.
	 */

	emiti(i);
	i0 = curi;
	fixarg(&i0->arg[0], Kw, i0, fn);
	fixarg(&i0->arg[1], Kw, i0, fn);
}

static void
selshift(Ins i, Fn *fn)
{
	Ins *i0;
	Ref r1;

	/* x86 shift instructions are special:
	 * - Shift count can be immediate: shl ax, 5
	 * - Or must be in CL register: shl ax, cl
	 */

	r1 = i.arg[1];
	if (rtype(r1) == RCon) {
		/* Immediate count: emit handles it without touching CX
		 * (0/1 direct, 2-8 unrolled, >8 via CL with push/pop). */
		emiti(i);
		i0 = curi;
		fixarg(&i0->arg[0], Kw, i0, fn);
		fixarg(&i0->arg[1], Kw, i0, fn);
		return;
	}

	/* Variable count: pin it to CX here, mirroring amd64's selshift.
	 * Emit (in program order) `copy CX <- count`, the shift with
	 * arg[1]=CX, then a no-dest `copy <- CX` marker so rega knows CX
	 * is busy across the shift (keeps the dest out of CX and the
	 * count live).  Without the pin, emit.c reads the count from
	 * whatever register rega last noted, but rega may have spilled
	 * the count and reused that register for an adjacent op — the
	 * §4q gc_mark_subtree ATB_GET_KIND miscompile: an intervening
	 * extub clobbered AX and the shift computed `atb >> atb`.  The
	 * front copy is a real instruction spill/rega lower correctly
	 * (reloading from the spill slot when needed). */
	i.arg[1] = TMP(RCX);
	emit(Ocopy, Kw, R, TMP(RCX), R);
	emiti(i);
	i0 = curi;
	emit(Ocopy, Kw, TMP(RCX), r1, R);
	fixarg(&i0->arg[0], Kw, i0, fn);
	fixarg(&curi->arg[0], Kw, curi, fn);
}

static void
selfp(Ins i, Fn *fn)
{
	Ins *i0;

	/* For 8087 FPU operations, we use stack-based instructions
	 * The emit phase will handle the actual FP instruction emission
	 * We just need to ensure arguments are properly handled
	 */
	emiti(i);
	i0 = curi;
	fixarg(&i0->arg[0], argcls(&i, 0), i0, fn);
	fixarg(&i0->arg[1], argcls(&i, 1), i0, fn);
}

/* 8086 [reg] addressing is restricted to BX/BP/SI/DI.  rega doesn't
 * know that, so by default a pointer can land in AX/CX/DX and emit.c
 * pays a 2x `xchg bx, <reg>` + 1-byte clobber per load/store to work
 * around it ([[i8086-codegen-bugs]] family).  Steer near-pointer
 * address temps away from AX/CX/DX so they land in BX/SI/DI/BP
 * directly.  hint.m is a soft preference: under register pressure
 * rega still falls back to AX/CX/DX and the existing xchg-bx fixup
 * keeps codegen correct.
 *
 * Skip far-pointer ops (Oloadf[bhw], Ostoref[bhw]) -- their operand
 * is the far pointer itself, loaded into ES:BX or DX:AX explicitly,
 * so the hint would be wrong. */
static void
hint_addr_avoid_clobber(Ref r, Fn *fn)
{
	bits avoid = BIT(RAX) | BIT(RCX) | BIT(RDX);
	Mem *m;

	if (rtype(r) == RTmp && r.val >= Tmp0) {
		fn->tmp[r.val].hint.m |= avoid;
	} else if (rtype(r) == RMem) {
		m = &fn->mem[r.val];
		if (rtype(m->base) == RTmp && m->base.val >= Tmp0)
			fn->tmp[m->base.val].hint.m |= avoid;
		if (rtype(m->index) == RTmp && m->index.val >= Tmp0)
			fn->tmp[m->index.val].hint.m |= avoid;
	}
}

/* Far-data models (compact/large/huge): an address that is a pointer value
 * -- a Kl temp other than a fast local, a symbol's address, or a number
 * (0x00400084 is 0040:0084) -- is a far `seg:off`, and the plain load/store
 * emitters read it as a near or slot operand (`loadub %p` with %p spilled
 * read the spill slot's own byte).  selfar() rewrites such an access to the
 * explicit far op a far-data frontend would write (loadf[bhwls],
 * storef[bhwls]), so plain IL means the same in every model.  A fast local
 * keeps its SS-relative [bp+x] access (fixarg's Oaddr). */
static int
far_data_model(void)
{
	return T.memmodel == Mcompact || T.memmodel == Mlarge
	    || T.memmodel == Mhuge;
}

static int
far_addr(Ref r, Fn *fn)
{
	if (rtype(r) == RCon)
		return fn->con[r.val].type != CUndef;
	if (rtype(r) == RMem)
		return 1;  /* foldfar()'s, the only ones here */
	if (rtype(r) != RTmp || isreg(r) || r.val < Tmp0)
		return 0;
	return fn->tmp[r.val].slot == -1 && fn->tmp[r.val].cls == Kl;
}

/* `p + n` goes into the far access that reads or writes there: its address
 * becomes a Mem of base p and offset n, printed es:[bx+n], and an add left
 * without uses goes.
 *
 * The offset of es:[bx+n] wraps where the 32-bit add carries into the
 * segment, so p + n folds only where nothing carries.  An object lies in one
 * segment, and p and p + n are both in it, so with n from 0 to 65535 nothing
 * does.  A negative n may borrow: p can be the end of a 65,536-byte object,
 * which is seg+1:0.  Such an add stays, unless a later one brings the sum
 * back to 0 or more.  addfo and subfo wrap by definition, and fold with any
 * constant.  The huge model folds nothing.
 *
 * `addfo p, i` goes in too, as the Mem's index: only i's low word counts, and
 * sel() reads it into a 16-bit temporary just before the access.  It is done
 * where the access is all the sum is for, and in no deeper a loop: otherwise
 * one sum serves many.  Below it only steps forward fold, since the sum of
 * them no longer says that p is not the end. */
static int
faraddr_arg(Ins *i)
{
	if (isstore(i->op))
		return 1;
	if (isload(i->op) || isloadfar(i->op))
		return 0;
	return -1;
}

/* If r is `p +- constant`, give p and the constant. */
static int
faradd(Ref r, Ref *p, int64_t *n, int *wraps, Fn *fn)
{
	Ins *i;
	Con *c;

	if (rtype(r) != RTmp || !far_addr(r, fn))
		return 0;
	i = fn->tmp[r.val].def;
	if (!i || fn->tmp[r.val].ndef != 1)
		return 0;
	switch (i->op) {
	case Oadd:
	case Osub:
		*wraps = 0;
		break;
	case Oaddfo:
	case Osubfo:
		*wraps = 1;
		break;
	default:
		return 0;
	}
	if (rtype(i->arg[1]) != RCon || rtype(i->arg[0]) != RTmp
	 || !far_addr(i->arg[0], fn))
		return 0;
	c = &fn->con[i->arg[1].val];
	if (c->type != CBits)
		return 0;
	*p = i->arg[0];
	*n = (int32_t)c->bits.i;
	if (i->op == Osub || i->op == Osubfo)
		*n = -*n;
	return 1;
}

/* One use of r is gone; so is an add that has none left. */
static void
fardrop(Ref r, Fn *fn)
{
	Ref p;
	int64_t n;
	int w;

	while (--fn->tmp[r.val].nuse == 0 && faradd(r, &p, &n, &w, fn)) {
		*fn->tmp[r.val].def = (Ins){.op = Onop};
		fn->tmp[r.val].def = 0;
		r = p;
	}
}

/* If r is `addfo p, i`, with i no constant, and used once, from a block as
 * deep in loops as it is or less deep, give p and i. */
static int
farindex(Ref r, Ref *p, Ref *x, Blk *b, Fn *fn)
{
	Ins *i;
	Tmp *t;

	if (rtype(r) != RTmp || !far_addr(r, fn))
		return 0;
	t = &fn->tmp[r.val];
	i = t->def;
	if (!i || t->ndef != 1 || t->nuse != 1 || i->op != Oaddfo
	 || fn->rpo[t->bid]->loop < b->loop)
		return 0;
	if (rtype(i->arg[0]) != RTmp || !far_addr(i->arg[0], fn)
	 || rtype(i->arg[1]) != RTmp || !far_addr(i->arg[1], fn))
		return 0;
	*p = i->arg[0];
	*x = i->arg[1];
	return 1;
}

static void
foldfar(Fn *fn)
{
	Blk *b;
	Ins *i;
	Mem *m;
	Ref r, p, x, q, base, index;
	int64_t n, sum, off, foff;
	int a, w, once;

	if (T.memmodel != Mcompact && T.memmodel != Mlarge)
		return;
	fillloop(fn);
	for (b = fn->start; b; b = b->link)
		for (i = b->ins; i < &b->ins[b->nins]; i++) {
			a = faraddr_arg(i);
			if (a == -1)
				continue;
			base = index = q = R;
			sum = off = foff = 0;
			once = 1;
			for (r = i->arg[a];; r = p) {
				if (req(index, R) && once && sum >= 0
				 && sum <= 0xFFFF
				 && farindex(r, &p, &x, b, fn)) {
					q = r;
					base = p;
					index = x;
					foff = off;
					continue;
				}
				if (!faradd(r, &p, &n, &w, fn))
					break;
				if (!req(index, R) && (w || n < 0))
					break;
				once &= fn->tmp[r.val].nuse == 1;
				off += n;
				if (!w)
					sum += n;
				if (sum >= 0 && sum <= 0xFFFF) {
					base = p;
					foff = off;
				}
			}
			if (req(base, R))
				continue;
			vgrow(&fn->mem, ++fn->nmem);
			m = &fn->mem[fn->nmem-1];
			*m = (Mem){.base = base, .index = index};
			m->offset.type = CBits;
			m->offset.bits.i = foff & 0xFFFF;
			fn->tmp[base.val].nuse++;
			r = i->arg[a];
			i->arg[a] = MEM(fn->nmem-1);
			fardrop(r, fn);
			if (!req(q, R)) {
				/* the sum goes; its index's use is the Mem's */
				assert(fn->tmp[q.val].nuse == 0);
				p = fn->tmp[q.val].def->arg[0];
				*fn->tmp[q.val].def = (Ins){.op = Onop};
				fn->tmp[q.val].def = 0;
				fardrop(p, fn);
			}
		}
}

static void sel(Ins, Fn *);

static int
selfar(Ins i, Fn *fn)
{
	Ref v;
	int op, ext;

	if (!far_data_model())
		return 0;
	if (INRANGE(i.op, Ostoreb, Ostored)) {
		if (!far_addr(i.arg[1], fn))
			return 0;
		switch (i.op) {
		case Ostoreb: op = Ostorefb; break;
		case Ostoreh: op = Ostorefh; break;
		case Ostorew: op = Ostorefw; break;
		case Ostorel: op = Ostorefl; break;
		case Ostores: op = Ostorefs; break;
		default: die("i8086: a double stored through a far pointer");
		}
		i.op = op;
		sel(i, fn);
		return 1;
	}
	if (!isload(i.op) || !far_addr(i.arg[0], fn))
		return 0;
	if (i.op == Oload) {
		switch (i.cls) {
		case Kw: op = Oloadfw; break;
		case Kl: op = Oloadfl; break;
		case Ks: op = Oloadfs; break;
		default: die("i8086: a double loaded through a far pointer");
		}
		i.op = op;
		sel(i, fn);
		return 1;
	}
	/* A narrow load: the far op gives the 16-bit word (a byte
	 * zero-extended), then the sign or the high word is put back. */
	op = i.op == Oloadsb || i.op == Oloadub ? Oloadfb : Oloadfw;
	ext = i.op == Oloadsb ? Oextsb
	    : i.cls == Kl ? (i.op == Oloadsh || i.op == Oloadsw ? Oextsw : Oextuw)
	    : Onop;
	if (ext == Onop) {
		i.op = op;
		sel(i, fn);
		return 1;
	}
	v = newtmp("far", Kw, fn);
	if (ext == Oextsb && i.cls == Kl) {
		Ref b = newtmp("far", Kw, fn);
		sel((Ins){.op = Oextsw, .cls = Kl, .to = i.to, .arg = {b}}, fn);
		sel((Ins){.op = Oextsb, .cls = Kw, .to = b, .arg = {v}}, fn);
	} else
		sel((Ins){.op = ext, .cls = i.cls, .to = i.to, .arg = {v}}, fn);
	sel((Ins){.op = op, .cls = Kw, .to = v, .arg = {i.arg[0]}}, fn);
	return 1;
}

/* The index of a far access is the low word of a 32-bit value: read it into a
 * register. */
static void
farlow(Ins *i, Fn *fn)
{
	Mem *m;
	Ref x;
	int a;

	for (a = 0; a < 2; a++) {
		if (rtype(i->arg[a]) != RMem)
			continue;
		m = &fn->mem[i->arg[a].val];
		if (rtype(m->index) != RTmp
		 || fn->tmp[m->index.val].cls != Kl)
			continue;
		x = m->index;
		m->index = newtmp("farx", Kw, fn);
		emit(Ocopy, Kw, m->index, x, R);
	}
}

static void
sel(Ins i, Fn *fn)
{
	Ins *i0;
	int ck, cc;

	if (selfar(i, fn))
		return;

	/* Handle comparisons specially */
	if (iscmp(i.op, &ck, &cc)) {
		/* Float comparisons (operand class Ks/Kd) can't use the
		 * integer cmp path; route them through selfp so emit lowers
		 * them to a soft-float `call far _sf_cmp` ([[softfloat-spike]]). */
		if (ck == Ks || ck == Kd) {
			selfp(i, fn);
			return;
		}
		selcmp(i, ck, cc, fn);
		return;
	}

	/* Handle floating-point operations */
	if (i.cls == Ks || i.cls == Kd) {
		switch (i.op) {
		case Oadd:
		case Osub:
		case Omul:
		case Odiv:
		case Oneg:
		case Oload:
		case Ostores:
		case Ostored:
		case Ocopy:   /* FP copy/move */
		case Otruncd: /* Double to single conversion */
		case Oexts:   /* Single to double conversion */
		case Oswtof:  /* Signed word to float */
		case Ouwtof:  /* Unsigned word to float */
			selfp(i, fn);
			return;
		}
	}

	/* Handle float to int conversions (these produce int results but take FP inputs) */
	switch (i.op) {
	case Ostosi:  /* Float to signed int */
	case Ostoui:  /* Float to unsigned int */
	case Odtosi:  /* Double to signed int */
	case Odtoui:  /* Double to unsigned int */
		selfp(i, fn);
		return;
	}

	/* Handle division and remainder specially */
	switch (i.op) {
	case Odiv:
	case Orem:
		if (i.cls != Ks && i.cls != Kd) {
			seldiv(i, fn, 1); /* signed */
			return;
		}
		break;
	case Oudiv:
	case Ourem:
		seldiv(i, fn, 0); /* unsigned */
		return;
	/* Handle shift operations specially */
	case Oshl:
	case Oshr:
	case Osar:
		selshift(i, fn);
		return;
	}

	/* Emit the instruction first, then fix args
	 * This follows the pattern from rv64/isel.c
	 */
	if (i.op != Onop) {
		emiti(i);
		i0 = curi; /* fixarg() can change curi */
		fixarg(&i0->arg[0], argcls(&i, 0), i0, fn);
		fixarg(&i0->arg[1], argcls(&i, 1), i0, fn);
		farlow(i0, fn);

		/* Steer address temps away from AX/CX/DX for near load/store
		 * ops (see hint_addr_avoid_clobber for rationale).  Loads
		 * carry the address in arg[0]; stores carry it in arg[1]. */
		switch (i0->op) {
		case Oload:
		case Oloadsb:
		case Oloadub:
		case Oloadsh:
		case Oloaduh:
		case Oloadsw:
		case Oloaduw:
			hint_addr_avoid_clobber(i0->arg[0], fn);
			break;
		case Ostoreb:
		case Ostoreh:
		case Ostorew:
		case Ostorel:
			hint_addr_avoid_clobber(i0->arg[1], fn);
			break;
		default:
			break;
		}
	}
}

void
i8086_isel(Fn *fn)
{
	Blk *b, **sb;
	Ins *i;
	Phi *p;
	uint n;
	int al;
	int64_t sz;

	i8086_sink(fn);

	/* Assign slots to "fast" allocs — constant-size Oalloc4/8/16 in
	 * ANY block.  Mirrors amd64/isel.c, but slots are 2 bytes here
	 * (vs. 4 on amd64), so divide by 2 instead of 4.  After this pass
	 * the alloc instruction is a Onop and the result temp's `slot`
	 * field holds its slot index; fixarg() then turns each use into an
	 * explicit `lea reg, [bp+offset]` (Oaddr).  Without this,
	 * Oalloc4/8/16 with class Kl falls through to the unhandled-32-bit
	 * arm of emitins() and dies ("unsupported 32-bit op 81 (cls Kl)"),
	 * so the alloc'd region is never addressable.
	 *
	 * amd64 only fast-slots allocs in fn->start and routes the rest
	 * through salloc()/Osalloc (dynamic stack growth).  We instead
	 * slot constant allocs in every block: minic emits a fixed-size
	 * `alloc` at the C declaration point of a block-scoped local, which
	 * can be inside a loop or `if` body (e.g. py/bc.c's
	 * mp_bytecode_get_source_line allocates its lineinfo buffer inside
	 * the decode loop).  A C block-scoped local reuses one frame slot
	 * across iterations (its address must not escape the block — that
	 * would be UB), so a single fixed slot is correct.  This also dodges
	 * the far-pointer-to-SS:sp complications a dynamic Osalloc would
	 * carry under compact/large.  True variable-size alloca is routed to
	 * the GC heap by the frontend (MICROPY_NO_ALLOCA), so a non-constant
	 * size here is left in place (it would die at emit) rather than
	 * dynamically lowered. */
	/* Pre-scan: bound the final slot count so the 4-byte-align bitmap can
	 * be sized once.  Each fast alloc consumes ceil(size/align)/2 slots,
	 * plus an extra padding slot for >=4-byte allocs (see below). */
	{
		int64_t bound = fn->slot;
		for (al = Oalloc, n = 4; al <= Oalloc1; al++, n *= 2)
			for (b = fn->start; b; b = b->link)
				for (i = b->ins; i < &b->ins[b->nins]; i++)
					if (i->op == al && rtype(i->arg[0]) == RCon) {
						int64_t z = fn->con[i->arg[0].val].bits.i;
						if (z < 0)
							z = 0;
						z = (z + n-1) & -n;
						bound += z/2 + 1;
					}
		if (bound > 0 && bound < (1<<28)) {
			fn->nsalign4 = (int)bound;
			fn->salign4 = alloc(fn->nsalign4); /* calloc-backed: zeroed */
		} else {
			fn->nsalign4 = 0;
			fn->salign4 = 0;
		}
	}

	for (al = Oalloc, n = 4; al <= Oalloc1; al++, n *= 2)
		for (b = fn->start; b; b = b->link)
			for (i = b->ins; i < &b->ins[b->nins]; i++)
				if (i->op == al) {
					int needalign;

					if (rtype(i->arg[0]) != RCon)
						continue;
					sz = fn->con[i->arg[0].val].bits.i;
					if (sz < 0 || sz >= INT_MAX-15)
						err("invalid alloc size %"PRId64, sz);
					/* A >=4-byte stack object may have its address used
					 * as a tagged pointer (MicroPython mp_obj_t requires
					 * 4-byte-aligned object pointers, low 2 tag bits 0).
					 * BP is only 2-byte aligned on 8086, so flag this
					 * slot for runtime address rounding in emit.  A
					 * 2-byte object can never be a 4-byte mp_obj_t, so
					 * gate on the ORIGINAL (pre-round) size to avoid
					 * over-aligning plain 2-byte ints.  Under qbe -a 2
					 * an alloc4 needs only the 2 BP gives (all.h
					 * alloc4align2). */
					needalign = sz >= 4
					    && !(al == Oalloc && T.alloc4align2);
					sz = (sz + n-1) & -n;
					sz /= 2;  /* 2-byte slots on i8086 */
					if (needalign)
						sz += 1;  /* headroom for round-up by <=2 bytes */
					if (sz > INT_MAX - fn->slot)
						die("alloc too large");
					if (needalign && fn->salign4
					    && fn->slot < fn->nsalign4)
						fn->salign4[fn->slot] = 1;
					fn->tmp[i->to.val].slot = fn->slot;
					fn->slot += sz;
					fn->salign = 2 + al - Oalloc;
					*i = (Ins){.op = Onop};
				}

	foldfar(fn);
	i8086_low(fn);
	i8086_count(fn);

	/* Process blocks in forward order */
	for (b = fn->start; b; b = b->link) {
		/* Reset instruction buffer for this block */
		curi = &insb[NIns];

		/* Process jump instruction */
		seljmp(b, fn);

		/* Process phi nodes */
		for (sb=(Blk*[3]){b->s1, b->s2, 0}; *sb; sb++)
			for (p=(*sb)->phi; p; p=p->link) {
				for (n=0; p->blk[n] != b; n++)
					assert(n+1 < p->narg);
				fixarg(&p->arg[n], p->cls, 0, fn);
			}

		/* Process regular instructions in reverse */
		for (i = &b->ins[b->nins]; i != b->ins;)
			sel(*--i, fn);

		/* Copy instructions to block */
		idup(b, curi, &insb[NIns]-curi);
	}

	if (debug['I']) {
		fprintf(stderr, "\n> After instruction selection:\n");
		printfn(fn, stderr);
	}
}

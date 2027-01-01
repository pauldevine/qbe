#include "all.h"

/* Assembly code emission for 8086/286/386 16-bit mode */

enum {
	Ki = -1, /* matches Kw and Kl */
	Ka = -2, /* matches all classes */
};

/* Instruction format table
 * Maps QBE operations to x86 assembly mnemonics
 */
static struct {
	short op;
	short cls;
	char *fmt;
} omap[] = {
	/* Arithmetic */
	{ Oadd,    Ki, "add %=, %1" },
	{ Osub,    Ki, "sub %=, %1" },
	/* Omul handled in emitins() — `imul reg, r/m` is 286+.  The 8086
	 * form is single-operand `imul r/m` with implicit AX*r/m → DX:AX. */
	{ Odiv,    Ki, "idiv %1" },
	{ Oudiv,   Ki, "div %1" },
	{ Orem,    Ki, "idiv %1" },  /* remainder in DX */
	{ Ourem,   Ki, "div %1" },   /* remainder in DX */

	/* Bitwise */
	{ Oand,    Ki, "and %=, %1" },
	{ Oor,     Ki, "or %=, %1" },
	{ Oxor,    Ki, "xor %=, %1" },
	{ Oshl,    Ki, "shl %=, %1" },
	{ Oshr,    Ki, "shr %=, %1" },
	{ Osar,    Ki, "sar %=, %1" },

	/* Memory operations */
	{ Ostoreb, Kw, "mov byte %M1, %B0" },
	{ Ostoreh, Kw, "mov word %M1, %0" },
	{ Ostorew, Kw, "mov word %M1, %0" },
	{ Ostorel, Kw, "mov dword %M1, %0" },

	/* Oloadsb/Oloadub/Oloadsh/Oloaduh handled in emitins() — movzx/movsx
	 * are 386 instructions.  The 8086 sequence is `xor reg, reg; mov
	 * reg8, byte [mem]` for zero-extend or `mov al, byte [mem]; cbw`
	 * for sign-extend.  For half-word loads on 16-bit hardware the
	 * "extension to 32-bit" is moot — rega doesn't allocate pairs, so
	 * the high half is lost regardless. */
	{ Oloadsw, Ki, "mov %=, word %M0" },
	{ Oloaduw, Ki, "mov %=, word %M0" },
	{ Oload,   Kw, "mov %=, word %M0" },
	{ Oload,   Kl, "mov %=, dword %M0" },

	/* Extensions to word.  On 16-bit 8086 a halfword (16-bit) is already a
	 * word, so Oextsh/Oextuh Kw are just register/memory moves.  Oextub Kw
	 * masks the high byte; Oextsb Kw needs CBW and is handled in emitins()
	 * (CBW only operates on AL → AX). */
	{ Oextsh,  Kw, "mov %=, %0" },
	{ Oextuh,  Kw, "mov %=, %0" },
	{ Oextub,  Kw, "mov %=, %0\n\tand %=, 255" },

	/* Data movement */
	{ Ocopy,   Ki, "mov %=, %0" },
	{ Oswap,   Ki, "xchg %=, %0" },
	{ Oaddr,   Ki, "lea %=, %M0" },

	/* 16-bit comparisons are emitted in emitins() with an explicit
	 * 8086-compatible branchy materialize.  setcc + movzx are 386,
	 * so we don't use them. */

	/* Control flow */
	{ Ocall,   Kw, "call %0" },
	{ Osalloc, Kw, "sub sp, %0" },

	/* Stack allocation for locals - class 0 (untyped) */
	{ Oalloc4,  0, "; alloc4 (stack slot allocated in prologue)" },
	{ Oalloc8,  0, "; alloc8 (stack slot allocated in prologue)" },
	{ Oalloc16, 0, "; alloc16 (stack slot allocated in prologue)" },

	/* Single-precision soft-float (Ks) and all double (Kd) operations are
	 * lowered to _sf_* helper calls / die() in i8086_emitins below — the
	 * target has no 8087, so there are NO floating-point op-table rows.
	 * See [[softfloat-spike]]. */

	{ NOp, 0, 0 }
};

/* Register names for 16-bit x86.  Slots beyond RSP must still have valid
 * non-NULL strings: the codegen occasionally lands here for segment regs
 * (RES/RDS).  Use placeholders rather than reading garbage memory. */
static char *rname[] = {
	[RAX] = "ax",
	[RCX] = "cx",
	[RDX] = "dx",
	[RBX] = "bx",
	[RSI] = "si",
	[RDI] = "di",
	[RBP] = "bp",
	[RSP] = "sp",
	[RES] = "es",
	[RDS] = "ds",
};

/* 8-bit register names (low byte) */
static char *rname8[] = {
	[RAX] = "al",
	[RCX] = "cl",
	[RDX] = "dl",
	[RBX] = "bl",
};

/* Memory model names for comments */
static char *memmodel_name[] = {
	[Mflat]    = "flat",
	[Mtiny]    = "tiny",
	[Msmall]   = "small",
	[Mmedium]  = "medium",
	[Mcompact] = "compact",
	[Mlarge]   = "large",
	[Mhuge]    = "huge",
};

/* Emit memory model directive/comment at start of module
 * This is called once at the start of code emission
 */
static int model_header_emitted = 0;

static void
emit_model_header(FILE *f)
{
	if (model_header_emitted)
		return;
	model_header_emitted = 1;

	fprintf(f, "; Memory model: %s\n", memmodel_name[T.memmodel]);

	switch (T.memmodel) {
	case Mtiny:
		fprintf(f, "; Tiny model: .COM format, org 100h\n");
		break;
	case Msmall:
		fprintf(f, "; Small model: near code, near data\n");
		break;
	case Mmedium:
		fprintf(f, "; Medium model: far code, near data\n");
		break;
	case Mcompact:
		fprintf(f, "; Compact model: near code, far data\n");
		break;
	case Mlarge:
		fprintf(f, "; Large model: far code, far data\n");
		break;
	case Mhuge:
		fprintf(f, "; Huge model: far code, far data, large arrays\n");
		break;

	default:
		/* Flat model (non-8086) - just emit code section */
		fprintf(f, ".text\n");
		break;
	}
	fprintf(f, "\n");
}

static int64_t
slot(Ref r, Fn *fn)
{
	int s;

	s = rsval(r);
	if (ispair(r))
		die("i8086: a register pair in $%s where only a slot can be",
			fn->name);
	assert(s <= fn->slot);
	/* Stack grows down, slots are 2 bytes for 16-bit.  The prologue
	 * keeps 3 words for BX, SI and DI below BP, whether it saves them or
	 * not, so locals/slots live BELOW that 6-byte block — shift offsets by -6
	 * so slot 0 lands at [bp - 6 - 2*fn->slot] (still adjacent to SP). */
	if (s < 0)
		return 2 * -s;
	else
		return -6 - 2 * (fn->slot - s);
}

/* A character that can appear in a QBE temp name embedded in an inline-asm
 * string (`%name` operand reference resolved in the Oasm handler). */
static int
is_asm_name(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
	    || (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.';
}

static void
emitaddr(Con *c, FILE *f)
{
	const char *name;
	assert(c->sym.type == SGlo || c->sym.type == SThr);
	name = str(c->sym.id);
	/* Apply target symbol prefix (e.g. "_") so references match the
	 * function/data labels emitted with the same prefix. */
	if (name[0] != '"' && T.assym[0])
		fputs(T.assym, f);
	fputs(name, f);
	if (c->bits.i)
		fprintf(f, "+%"PRIi64, c->bits.i);
}

/* Materialize a Kw shift's VALUE operand (arg[0]) into register `reg`.
 * The shift handler operates on a single destination register, and used to
 * assume the value was already there — true only when arg[0] is an RTmp the
 * register allocator placed in the destination.  A constant or slot-resident
 * value (e.g. `1 << count`, where the count was just computed into the dest)
 * was silently never loaded, so the shift ran on the leftover dest contents
 * (typically the count itself).  Callers must emit this AFTER securing the
 * count into CL, so a count living in `reg` is read before being overwritten. */
static void
emit_shift_val(const char *reg, Ref r0, Fn *fn, FILE *f)
{
	Con *pc;
	if (rtype(r0) == RTmp) {
		if (strcmp(reg, rname[r0.val]) != 0)
			fprintf(f, "\tmov %s, %s\n", reg, rname[r0.val]);
	} else if (rtype(r0) == RCon) {
		pc = &fn->con[r0.val];
		if (pc->type == CAddr) {
			fprintf(f, "\tmov %s, ", reg);
			emitaddr(pc, f);
			fputc('\n', f);
		} else
			fprintf(f, "\tmov %s, %"PRIi64"\n", reg, pc->bits.i);
	} else if (rtype(r0) == RSlot)
		fprintf(f, "\tmov %s, word [bp%+ld]\n", reg, (long)slot(r0, fn));
}

/* Segment override for a register-indirect NEAR dereference.  Under
 * `qbe -s` (split stack; far-data models only) the C stack lives in
 * its own segment (SS != DS), and every register-held NEAR address is
 * stack-derived — under far-data, globals are far-accessed and all C
 * pointers are far Kl, so the only near addresses are isel's narrowed
 * Oaddr-of-slot values — making the deref SS-relative.  [bp±N] (RSlot)
 * is SS-relative by 8086 addressing default and [_sym] (RCon CAddr)
 * stays DS (DGROUP global); neither takes a prefix. */
static const char *
near_seg(Ref r, Fn *fn)
{
	Mem *m;

	if (!T.splitstack)
		return "";
	if (rtype(r) == RTmp)
		return "ss:";
	if (rtype(r) == RMem) {
		m = &fn->mem[r.val];
		if (m->offset.type == CAddr)
			return "";	/* symbol-based: DGROUP global, DS */
		if ((!req(m->base, R) && rtype(m->base) == RTmp)
		    || (req(m->base, R) && !req(m->index, R)
		        && rtype(m->index) == RTmp))
			return "ss:";
	}
	return "";
}

/* Render just the memory operand text (no leading tab, no instruction
 * mnemonic) so callers can compose it into custom instruction sequences.
 * Mirrors the %M handler in emitf. */
static void
emit_memref(Ref r, Fn *fn, FILE *f)
{
	Con *pc;
	if (rtype(r) == RTmp)
		fprintf(f, "[%s%s]", near_seg(r, fn), rname[r.val]);
	else if (rtype(r) == RSlot)
		fprintf(f, "[bp%+ld]", (long)slot(r, fn));
	else if (rtype(r) == RCon) {
		pc = &fn->con[r.val];
		if (pc->type == CAddr) {
			fputc('[', f);
			emitaddr(pc, f);
			fputc(']', f);
		} else  /* a literal address, bracketed as %M does */
			fprintf(f, "[%s%d]", near_seg(r, fn),
				(int)(pc->bits.i & 0xFFFF));
	} else if (rtype(r) == RMem) {
		Mem *m = &fn->mem[r.val];
		int has_offset = (m->offset.type != CUndef);
		int has_base = !req(m->base, R);
		int has_index = !req(m->index, R);
		fprintf(f, "[%s", near_seg(r, fn));
		if (has_base) {
			if (rtype(m->base) == RTmp)
				fprintf(f, "%s", rname[m->base.val]);
			else if (rtype(m->base) == RSlot)
				fprintf(f, "bp%+ld", (long)slot(m->base, fn));
		}
		if (has_index) {
			if (has_base)
				fprintf(f, " + ");
			if (rtype(m->index) == RTmp)
				fprintf(f, "%s", rname[m->index.val]);
		}
		if (has_offset) {
			if (has_base || has_index)
				fprintf(f, " + ");
			if (m->offset.type == CAddr)
				emitaddr(&m->offset, f);
			else if (m->offset.type == CBits)
				fprintf(f, "%"PRIi64, m->offset.bits.i);
		}
		fputc(']', f);
	}
}

/* Store the AX-resident result of a Kl operation to its destination.
 * Slot dests get a single mov (callers that need the high word write it
 * separately).  Tmp dests just receive the low word — rega doesn't know
 * about register pairs.  Suppresses self-moves when the destination is
 * already AX. */
static void
store_ax_to(Ref to, Fn *fn, FILE *f)
{
	if (rtype(to) == RTmp) {
		if (strcmp(rname[to.val], "ax") != 0)
			fprintf(f, "\tmov %s, ax\n", rname[to.val]);
	} else if (rtype(to) == RSlot)
		fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(to, fn));
}

/* A comparison's 0/1 result is written by each comparison's emitter as
 * one word.  When the comparison's class is Kl its destination is a
 * 4-byte slot (spill.c's force_kl_slot), and its high word must be
 * written too: copy.c deletes an `extuw` of a comparison as a copy (on
 * amd64 the 32-bit write already zero-extends), so the slot's stale high
 * word otherwise survives into the 32-bit value.  `mov` leaves the flags
 * and every register alone. */
static void cmpword(Ref, int, Fn *, FILE *);

static void
cmp_kl_high(Ins *i, Fn *fn, FILE *f)
{
	int k, c;

	if (i->cls != Kl || rtype(i->to) != RSlot || !iscmp(i->op, &k, &c))
		return;
	fprintf(f, "\tmov ");
	cmpword(i->to, 1, fn, f);
	fprintf(f, ", 0\n");
}

/* Registers live after the instruction being emitted.  The handlers use
 * AX, BX, CX and DX as scratch that rega knows nothing of, so each saves
 * those that hold a value read later, and only those: save_reg() asks
 * g_live, which i8086_emitfn sets from i8086_liveregs()'s exact liveness
 * before each emitins().
 *
 * What makes a skipped save safe is that every register read is seen by
 * i8086_liveins().  A handler that reads a register its instruction does not
 * name (DX beside a 32-bit value in AX) must be listed there. */
static uint g_live = ALLGPR;  /* live after this instruction */
static uint *live_in;         /* per-block live-in masks, by b->id */
static uint live_nblk;        /* capacity of live_in */
static uint *live_buf;        /* per-instruction live-after masks */
static uint live_cap;         /* capacity of live_buf */

/* The registers of the words of a pair that `words` names: 1 the low one, 2
 * the high one. */
static uint
pairbits(Ref r, int words)
{
	uint b;

	b = 0;
	if (ispair(r) && words & 1)
		b |= GPRBIT(pairreg(r, 0));
	if (ispair(r) && words & 2)
		b |= GPRBIT(pairreg(r, 1));
	return b;
}

static int
haspair(Ins *i, Fn *fn)
{
	int n;

	for (n = 0; n < 2; n++)
		if (ispair(i->arg[n]) || (rtype(i->arg[n]) == RMem
		 && ispair(fn->mem[i->arg[n].val].base)))
			return 1;
	return ispair(i->to);
}

static int
islive(int r)
{
	return (g_live & GPRBIT(r)) != 0;
}

/* Push a register a handler is about to use as scratch, if its value is
 * read later.  Returns whether it was pushed, for restore_reg(). */
static int
save_reg(int r, FILE *f)
{
	int live;

	live = islive(r);
	if (live)
		fprintf(f, "\tpush %s\n", rname[r]);
	return live;
}

static void
restore_reg(int r, int saved, FILE *f)
{
	if (saved)
		fprintf(f, "\tpop %s\n", rname[r]);
}

/* Exact gen/kill transfer for one instruction (backward). */
uint
i8086_liveins(Ins *i, Fn *fn, uint live)
{
	int a, rd[2];
	Ref r, bse, idx;

	/* selshift's marker: it holds CX busy in rega, and emits nothing */
	if (i->op == Ocopy && req(i->to, R))
		return live;
	/* inline asm may read what an earlier asm left in a register */
	if (i->op == Oasm)
		return ALLGPR;
	if (rtype(i->to) == RTmp && ISGPR(i->to.val))
		live &= ~GPRBIT(i->to.val);
	if (ispair(i->to))
		live &= ~pairbits(i->to, 3);
	if (iscall(i->op)) {
		live &= ~(GPRBIT(RAX) | GPRBIT(RCX) | GPRBIT(RDX));
		live |= i8086_argregs(i->arg[1], 0) >> RAX;
	}
	if (haspair(i, fn) && !i8086_pairop(i, fn, rd))
		die("i8086: a register pair in a %s of $%s",
			optab[i->op].name, fn->name);
	for (a = 0; a < 2; a++) {
		r = i->arg[a];
		if (rtype(r) == RTmp && ISGPR(r.val))
			live |= GPRBIT(r.val);
		else if (ispair(r))
			live |= pairbits(r, rd[a]);
		else if (rtype(r) == RMem) {
			bse = fn->mem[r.val].base;
			if (ispair(bse))
				live |= pairbits(bse, rd[a]);
			idx = fn->mem[r.val].index;
			if (rtype(bse) == RTmp && ISGPR(bse.val))
				live |= GPRBIT(bse.val);
			if (rtype(idx) == RTmp && ISGPR(idx.val))
				live |= GPRBIT(idx.val);
		}
	}
	/* The reads of DX that no operand shows: a 32-bit value in DX:AX is
	 * named by AX alone.  spill.c keeps every Kl and Ks temp in a slot, so
	 * the one that occurs is the copy of a call's result; the far-pointer
	 * handlers accept a pair too.  argcls() cannot tell them from a near
	 * address in AX, which has no DX half (Km == Kl). */
	a = -1;
	switch (i->op) {
	case Ocopy:
		if (i->cls == Kl || i->cls == Ks)
			a = 0;
		break;
	case Ofarseg:
	case Ofaroff:
	case Ocallfar:
	case Oloadfb:
	case Oloadfh:
	case Oloadfw:
	case Oloadfl:
	case Oloadfs:
		a = 0;
		break;
	case Ostorefb:
	case Ostorefh:
	case Ostorefw:
		a = 1;
		break;
	}
	if (a >= 0 && rtype(i->arg[a]) == RTmp
	 && (i->op != Ocopy || i->arg[a].val == RAX))
		live |= GPRBIT(RAX) | GPRBIT(RDX);
	return live;
}

/* Live-out of a block: the successors' live-ins, or the registers a
 * return passes its value in.  A near return does not say which: selret
 * makes every one a Jret0, and simpljmp then merges them into one block
 * without the CALL that told them apart. */
uint
i8086_liveout(Blk *b)
{
	uint out;

	out = 0;
	if (b->s1)
		out |= live_in[b->s1->id];
	if (b->s2)
		out |= live_in[b->s2->id];
	switch (b->jmp.type) {
	case Jret0:
	case Jretw:
	case Jretl:
	case Jretfl:
		out |= GPRBIT(RAX) | GPRBIT(RDX);
		break;
	case Jretfw:
		out |= GPRBIT(RAX);
		break;
	}
	if (b->jmp.type == Jjnz && rtype(b->jmp.arg) == RTmp
	 && ISGPR(b->jmp.arg.val))
		out |= GPRBIT(b->jmp.arg.val);
	return out;
}

void
i8086_liveregs(Fn *fn)
{
	Blk *b;
	Ins *i;
	uint n, in;
	int changed;

	if (fn->nblk > live_nblk) {
		live_nblk = fn->nblk;
		live_in = realloc(live_in, live_nblk * sizeof *live_in);
		if (!live_in)
			die("emit: out of memory for liveness");
	}
	memset(live_in, 0, fn->nblk * sizeof *live_in);
	do {
		changed = 0;
		for (n = fn->nblk; n-- > 0;) {
			b = fn->rpo[n];
			in = i8086_liveout(b);
			for (i = &b->ins[b->nins]; i != b->ins;)
				in = i8086_liveins(--i, fn, in);
			if (in != live_in[b->id]) {
				live_in[b->id] = in;
				changed = 1;
			}
		}
	} while (changed);
}

/* Fill live_buf with the registers live after each instruction of b. */
static void
live_block(Blk *b, Fn *fn)
{
	uint n, live;

	if (b->nins > live_cap) {
		live_cap = b->nins;
		live_buf = realloc(live_buf, live_cap * sizeof *live_buf);
		if (!live_buf)
			die("emit: out of memory for liveness");
	}
	live = i8086_liveout(b);
	for (n = b->nins; n-- > 0;) {
		live_buf[n] = live;
		live = i8086_liveins(&b->ins[n], fn, live);
	}
}

/* Preserve AX/DX across a Kl op that uses them as scratch.  rega doesn't
 * model the implicit clobber, so we save/restore the caller's AX/DX
 * unless the op's destination is one of them (in which case the op writes
 * it and restoring would overwrite the result).  Push/pop is cheaper than
 * the alternative — letting rega spill via memory — for typical 8086 code
 * pressure.  Skip the save when the destination is the register being
 * saved, since the result must remain there.  Also skip when the register
 * is not live across the op. */
typedef struct AxDxSave {
	int save_ax;
	int save_dx;
} AxDxSave;

static AxDxSave
kl_save_axdx(Ref to, FILE *f)
{
	AxDxSave s;
	int dst_in_ax = (rtype(to) == RTmp && to.val == RAX);
	int dst_in_dx = (rtype(to) == RTmp && to.val == RDX);
	s.save_ax = !dst_in_ax && islive(RAX);
	s.save_dx = !dst_in_dx && islive(RDX);
	if (s.save_ax) fprintf(f, "\tpush ax\n");
	if (s.save_dx) fprintf(f, "\tpush dx\n");
	return s;
}

static void
kl_restore_axdx(AxDxSave s, FILE *f)
{
	if (s.save_dx) fprintf(f, "\tpop dx\n");
	if (s.save_ax) fprintf(f, "\tpop ax\n");
}

/* --- QBE_EMIT_CHK: emit-bracket audit markers (§4y) ---------------------
 *
 * The i8086 emit handlers synthesize multi-instruction sequences that use
 * scratch registers rega knows nothing about; every one of them must either
 * bracket the scratch with push/pop or prove it dead.  Getting that wrong is
 * a recurring bug class (§2l Kl logops, §4r shift count, §4t Osub rescue,
 * §4x Ocmps CX-dest + Ocast AX).  With QBE_EMIT_CHK=1 in the environment,
 * every emitted IR instruction is preceded by a comment
 *     ; CHK <op> to=<dest> live=<regs>
 * carrying the GPRs live after the instruction (i8086_liveins(), the set the
 * saves themselves ask), and every block terminator by
 * `; CHKT <type> live=<regs>`.
 * tools/check_emit_brackets.py symbolically executes each marked region and
 * flags any live non-dest register whose value does not survive.  Output is
 * byte-identical when the variable is unset. */

static int chk_on = -1;            /* getenv("QBE_EMIT_CHK"), resolved once */

static void
chk_print_live(uint live, FILE *f)
{
	static const char *nm[] = { "ax", "cx", "dx", "bx", "si", "di" };
	int r, first = 1;

	for (r = 0; r < 6; r++)
		if (live & (1u << r)) {
			fprintf(f, "%s%s", first ? "" : ",", nm[r]);
			first = 0;
		}
	if (first)
		fputc('-', f);
}

static void
chk_mark_ins(Ins *i, FILE *f)
{
	fprintf(f, "\t; CHK %s cls=%d to=", optab[i->op].name, i->cls);
	if (rtype(i->to) == RTmp && ISGPR(i->to.val))
		fputs(rname[i->to.val], f);
	else if (ispair(i->to))
		fprintf(f, "%s,%s", rname[pairreg(i->to, 0)],
			rname[pairreg(i->to, 1)]);
	else if (rtype(i->to) == RTmp)
		fputs("R?", f);
	else if (rtype(i->to) == RSlot)
		fputs("slot", f);
	else
		fputc('-', f);
	fputs(" live=", f);
	chk_print_live(g_live, f);
	fputc('\n', f);
}

/* When a Kl op uses AX/DX as scratch (Oadd/Osub/Omul), an arg that
 * rega placed in AX or DX is silently lost: `mov ax, r0` overwrites
 * a r1-in-AX; `xor dx, dx` zeros a r1-in-DX.  Subsequent references
 * to rname[r1.val] then resolve to the clobbered reg.  Stage such
 * args into BX or CX before AX/DX are touched; callers reference
 * `stage.scratch_reg` in place of rname[r1.val]. */
typedef struct ArgStage {
	const char *scratch_reg;  /* "bx"/"cx", or NULL if no staging */
	int pushed;               /* whether we push'd to save caller's value */
} ArgStage;

static ArgStage
kl_stage_arg(Ref r1, Ref r0, Ref to, FILE *f)
{
	ArgStage s = { NULL, 0 };
	const char *cands[2] = { "bx", "cx" };
	int dst_aliases_scratch;
	int k;

	if (rtype(r1) != RTmp) return s;
	if (r1.val != RAX && r1.val != RDX) return s;

	/* Pick a scratch reg that isn't r0's reg (else `mov scratch, r1`
	 * would clobber r0 before we load it). */
	for (k = 0; k < 2; k++) {
		if (rtype(r0) == RTmp && strcmp(rname[r0.val], cands[k]) == 0)
			continue;
		s.scratch_reg = cands[k];
		break;
	}
	if (!s.scratch_reg) s.scratch_reg = "bx";

	dst_aliases_scratch = (rtype(to) == RTmp
		&& strcmp(rname[to.val], s.scratch_reg) == 0);
	if (!dst_aliases_scratch)
		s.pushed = save_reg(s.scratch_reg[0] == 'b' ? RBX : RCX, f);
	fprintf(f, "\tmov %s, %s\n", s.scratch_reg, rname[r1.val]);
	return s;
}

static void
kl_unstage_arg(ArgStage s, FILE *f)
{
	if (s.pushed) fprintf(f, "\tpop %s\n", s.scratch_reg);
}

/* Helpers for the Kl (32-bit) Omul handler's 32x32->32 multiply.
 * The 8086 only has a 16x16->32 mul, so a 32-bit product's low 32 bits
 * are formed from three 16-bit partials:
 *   result = a_lo*b_lo + ((a_lo*b_hi + a_hi*b_lo) << 16)   (mod 2^32)
 * Unsigned `mul` is used for every partial: the low 32 bits of a*b are
 * identical for signed and unsigned operands, so summing unsigned
 * partials over the FULL operand words is correct regardless of whether
 * the operands were sign- or zero-extended.  (The old handler did a
 * single 16x16 `imul` of the low words, which corrupted the high result
 * word for a zero-extended operand whose low word had bit 15 set — e.g.
 * (U32)0xCCCD * x — because imul sign-extended it.)
 * Operands are RSlot or RCon only (spill.c force_kl_slot evicts every Kl
 * temp to a slot, so an RTmp Kl operand cannot occur). */
static void
klmul_movax(Ref r, int hi, Fn *fn, FILE *f)
{
	int64_t v;
	if (rtype(r) == RSlot)
		fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r, fn) + (hi ? 2 : 0));
	else if (rtype(r) == RCon) {
		v = fn->con[r.val].bits.i;
		fprintf(f, "\tmov ax, %d\n", (int)((hi ? (v >> 16) : v) & 0xFFFF));
	} else
		die("i8086: Omul Kl operand is not slot/const");
}

/* mul by one word of a slot, or by BX, where the handler has put a
 * constant's word. */
static void
klmul_byword(Ref r, int hi, Fn *fn, FILE *f)
{
	if (rtype(r) == RSlot)
		fprintf(f, "\tmul word [bp%+ld]\n", (long)slot(r, fn) + (hi ? 2 : 0));
	else if (rtype(r) == RCon)
		fprintf(f, "\tmul bx\n");
	else
		die("i8086: Omul Kl operand is not slot/const");
}

/* Emit a Kl RCon value into AX:DX.  CBits gets the literal split into
 * low/high words.  CAddr is materialized as a far pointer: `sym+addend`
 * for the offset, `seg sym` for the segment selector — NASM emits the
 * appropriate FIXUP records so omf_link resolves both at link time.
 * Used in far-data models where minic emits `storel $glo, slot` (e.g.
 * the format-string arg of a variadic printf call). */
static void
load32_axdx_con(Con *pc, FILE *f)
{
	int64_t val;
	if (pc->type == CAddr) {
		fprintf(f, "\tmov ax, ");
		emitaddr(pc, f);
		fputc('\n', f);
		fprintf(f, "\tmov dx, seg ");
		fputs(T.assym, f);
		fputs(str(pc->sym.id), f);
		fputc('\n', f);
	} else {
		val = pc->bits.i;
		fprintf(f, "\tmov ax, %d\n", (int)(val & 0xFFFF));
		fprintf(f, "\tmov dx, %d\n", (int)((val >> 16) & 0xFFFF));
	}
}

/* --- Accesses through a far pointer --------------------------------------
 *
 * farload() and farstore() are every access through a far pointer:
 *
 *	les bx, [bp-8]
 *	mov ax, word ptr es:[bx]
 *
 * In the models whose data pointers are far (compact, large, huge) ES is
 * caller-saved and holds nothing between two instructions: any access or
 * call may change it, and nobody restores it.  Runtime assembly that needs
 * ES = DS sets it itself.  In the near-data models only an explicit `far`
 * pointer gets here, and ES is left as it was found.
 *
 * The base is whichever of BX, SI and DI holds no value needed later; when
 * all three do, one is pushed.  A Mem is isel's `p + n` (foldfar): p is
 * loaded and n goes into the operand, es:[bx+n].  A Mem's index, a 16-bit
 * register, is added to the loaded base. */

typedef struct FarBase {
	int reg;       /* the base register, loaded with the offset */
	int off;       /* what the access adds to it */
	int saved;     /* it was pushed */
	int es_saved;
} FarBase;

static int
isgpr(Ref r)
{
	return rtype(r) == RTmp && ISGPR(r.val);
}

int
i8086_fardata(void)
{
	return T.memmodel == Mcompact || T.memmodel == Mlarge
	    || T.memmodel == Mhuge;
}

/* The registers an access reads: the stored value's, and DX:AX when the
 * pointer is there. */
static uint
far_reads(Ref ptr, Ref val, Fn *fn)
{
	uint u;

	u = isgpr(val) ? GPRBIT(val.val) : 0;
	if (rtype(ptr) == RMem) {
		if (isgpr(fn->mem[ptr.val].index))
			u |= GPRBIT(fn->mem[ptr.val].index.val);
		ptr = fn->mem[ptr.val].base;
	}
	if (rtype(ptr) == RTmp)
		u |= GPRBIT(RAX) | GPRBIT(RDX);
	/* a pointer in a pair is read before the base is written */
	return u | pairbits(val, 3);
}

/* the registers that can be a memory operand's base */
static int
isbase(int r)
{
	return r == RBX || r == RSI || r == RDI;
}

/* Pick one of the n registers in v as scratch: one not in `live`, or else
 * the first not in `reads`, which is pushed. */
static int
far_scratch(const int *v, int n, uint live, uint reads, int *saved, FILE *f)
{
	int k;

	*saved = 0;
	for (k = 0; k < n; k++)
		if (!((live | reads) & GPRBIT(v[k])))
			return v[k];
	*saved = 1;
	for (k = 0; k < n; k++)
		if (!(reads & GPRBIT(v[k]))) {
			fprintf(f, "\tpush %s\n", rname[v[k]]);
			return v[k];
		}
	die("i8086: no scratch register for a far access");
}

/* Load ptr into ES and a base register.  No other register changes. */
static FarBase
far_open(Ref ptr, uint live, uint reads, Fn *fn, FILE *f)
{
	static const int bases[] = { RBX, RSI, RDI };
	FarBase b;
	Con *c;
	const char *r;
	Ref x;
	uint lo;

	b.off = 0;
	x = R;
	if (rtype(ptr) == RMem) {
		b.off = fn->mem[ptr.val].offset.bits.i;
		x = fn->mem[ptr.val].index;
		ptr = fn->mem[ptr.val].base;
	}
	b.es_saved = !i8086_fardata();
	if (b.es_saved)
		fprintf(f, "\tpush es\n");
	if (!req(x, R)) {
		if (!isgpr(x) || rtype(ptr) != RSlot)
			die("i8086: a far access's index or base is misplaced");
		reads |= GPRBIT(x.val);
		if ((reads & GPRBIT(RBX)) && (reads & GPRBIT(RSI))
		 && (reads & GPRBIT(RDI))) {
			/* no other base: the index's register, which is one
			 * (a stored value takes two at most) */
			b.reg = x.val;
			if (!isbase(b.reg))
				die("i8086: no base register for a far access");
			b.saved = (live & GPRBIT(b.reg)) != 0;
			if (b.saved)
				fprintf(f, "\tpush %s\n", rname[b.reg]);
			fprintf(f, "\tmov es, ");
			cmpword(ptr, 1, fn, f);
			fprintf(f, "\n\tadd %s, ", rname[b.reg]);
			cmpword(ptr, 0, fn, f);
			fputc('\n', f);
			return b;
		}
		lo = ispair(ptr) ? GPRBIT(pairreg(ptr, 0)) : 0;
		if (ispair(ptr) && isbase(pairreg(ptr, 0))
		 && !((live | reads) & lo)) {
			/* the pointer dies here */
			b.reg = pairreg(ptr, 0);
			b.saved = 0;
		} else
			b.reg = far_scratch(bases, 3, live, reads,
				&b.saved, f);
		r = rname[b.reg];
		if (ispair(ptr)) {
			fprintf(f, "\tmov es, %s\n", rname[pairreg(ptr, 1)]);
			if (b.reg != pairreg(ptr, 0))
				fprintf(f, "\tmov %s, %s\n", r,
					rname[pairreg(ptr, 0)]);
		} else
			fprintf(f, "\tles %s, [bp%+ld]\n", r,
				(long)slot(ptr, fn));
		fprintf(f, "\tadd %s, %s\n", r, rname[x.val]);
		return b;
	}
	if (ispair(ptr) && isbase(pairreg(ptr, 0))) {
		b.reg = pairreg(ptr, 0);
		b.saved = 0;
		fprintf(f, "\tmov es, %s\n", rname[pairreg(ptr, 1)]);
		return b;
	}
	b.reg = far_scratch(bases, 3, live, reads, &b.saved, f);
	r = rname[b.reg];
	switch (rtype(ptr)) {
	case RSlot:
		if (ispair(ptr)) {
			fprintf(f, "\tmov es, %s\n", rname[pairreg(ptr, 1)]);
			fprintf(f, "\tmov %s, %s\n", r, rname[pairreg(ptr, 0)]);
			break;
		}
		fprintf(f, "\tles %s, [bp%+ld]\n", r, (long)slot(ptr, fn));
		break;
	case RCon:
		/* the segment goes through the base register */
		c = &fn->con[ptr.val];
		if (c->type == CAddr) {
			fprintf(f, "\tmov %s, seg %s%s\n", r,
				T.assym, str(c->sym.id));
			fprintf(f, "\tmov es, %s\n", r);
			fprintf(f, "\tmov %s, ", r);
			emitaddr(c, f);
			fputc('\n', f);
		} else {
			fprintf(f, "\tmov %s, %d\n", r,
				(int)((c->bits.i >> 16) & 0xFFFF));
			fprintf(f, "\tmov es, %s\n", r);
			fprintf(f, "\tmov %s, %d\n", r,
				(int)(c->bits.i & 0xFFFF));
		}
		break;
	case RTmp:
		/* DX:AX (segment:offset) */
		fprintf(f, "\tmov %s, ax\n", r);
		fprintf(f, "\tmov es, dx\n");
		break;
	default:
		die("i8086: far pointer in an unexpected operand");
	}
	return b;
}

static void
far_close(FarBase b, FILE *f)
{
	restore_reg(b.reg, b.saved, f);
	if (b.es_saved)
		fprintf(f, "\tpop es\n");
}

/* The operand k bytes into the access.  One buffer: one use a printf. */
static const char *
far_at(FarBase b, int k)
{
	static char s[32];
	int off;

	off = (b.off + k) & 0xFFFF;
	if (off)
		snprintf(s, sizeof s, "es:[%s+%d]", rname[b.reg], off);
	else
		snprintf(s, sizeof s, "es:[%s]", rname[b.reg]);
	return s;
}

static const int far_tmps[] = { RAX, RCX, RDX };  /* they have byte halves */

/* to = the 1 (zero-extended), 2 or 4 bytes at ptr */
static void
farload(Ref to, Ref ptr, int size, Fn *fn, FILE *f)
{
	AxDxSave s;
	FarBase b;
	uint live, reads;
	int r, saved;

	/* the result's own register may be the base */
	live = g_live;
	if (isgpr(to))
		live &= ~GPRBIT(to.val);
	reads = far_reads(ptr, R, fn);
	if (size == 4) {
		s = kl_save_axdx(to, f);
		b = far_open(ptr, live, reads, fn, f);
		fprintf(f, "\tmov ax, word ptr %s\n", far_at(b, 0));
		fprintf(f, "\tmov dx, word ptr %s\n", far_at(b, 2));
		far_close(b, f);
		if (rtype(to) == RSlot) {
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(to, fn));
			fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(to, fn) + 2);
		} else if (isgpr(to) && to.val != RAX)
			/* spill.c keeps a Kl in a slot; the low word, as the
			 * Kl copy does */
			fprintf(f, "\tmov %s, ax\n", rname[to.val]);
		kl_restore_axdx(s, f);
		return;
	}
	saved = 0;
	if (isgpr(to) && (size == 2 || to.val <= RBX))
		r = to.val;
	else
		/* the pointer is read before r is written */
		r = far_scratch(far_tmps, 3, live, 0, &saved, f);
	b = far_open(ptr, live, reads, fn, f);
	if (size == 1) {
		fprintf(f, "\tmov %s, byte ptr %s\n",
			rname8[r], far_at(b, 0));
		fprintf(f, "\txor %ch, %ch\n", rname8[r][0], rname8[r][0]);
	} else
		fprintf(f, "\tmov %s, word ptr %s\n",
			rname[r], far_at(b, 0));
	far_close(b, f);
	if (rtype(to) == RSlot)
		fprintf(f, "\tmov word [bp%+ld], %s\n",
			(long)slot(to, fn), rname[r]);
	else if (isgpr(to) && to.val != r)
		fprintf(f, "\tmov %s, %s\n", rname[to.val], rname[r]);
	restore_reg(r, saved, f);
}

/* the 1, 2 or 4 bytes at ptr = val */
static void
farstore(Ref val, Ref ptr, int size, Fn *fn, FILE *f)
{
	AxDxSave s;
	FarBase b;
	Con *c;
	uint reads;
	int r, saved;

	reads = far_reads(ptr, val, fn);
	c = rtype(val) == RCon ? &fn->con[val.val] : 0;
	/* an address has no one-byte fixup: its low byte goes through a
	 * register, below */
	if (c && !(c->type == CAddr && size == 1)) {
		b = far_open(ptr, g_live, reads, fn, f);
		if (c->type == CAddr) {
			fprintf(f, "\tmov word ptr %s, ", far_at(b, 0));
			emitaddr(c, f);
			fputc('\n', f);
			if (size == 4)
				fprintf(f, "\tmov word ptr %s, seg %s%s\n",
					far_at(b, 2), T.assym, str(c->sym.id));
		} else if (size == 1)
			fprintf(f, "\tmov byte ptr %s, %d\n",
				far_at(b, 0), (int)(c->bits.i & 0xFF));
		else {
			fprintf(f, "\tmov word ptr %s, %d\n",
				far_at(b, 0), (int)(c->bits.i & 0xFFFF));
			if (size == 4)
				fprintf(f, "\tmov word ptr %s, %d\n",
					far_at(b, 2),
					(int)((c->bits.i >> 16) & 0xFFFF));
		}
		far_close(b, f);
		return;
	}
	if (size == 4) {
		if (rtype(ptr) == RTmp)
			die("i8086: 32-bit far store, value and pointer both in DX:AX");
		s = kl_save_axdx(R, f);
		b = far_open(ptr, g_live, reads, fn, f);
		if (rtype(val) == RSlot) {
			fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(val, fn));
			fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(val, fn) + 2);
		} else {
			/* spill.c keeps a Kl in a slot; as Ostorel does */
			if (val.val != RAX)
				fprintf(f, "\tmov ax, %s\n", rname[val.val]);
			fprintf(f, "\tcwd\n");
		}
		fprintf(f, "\tmov word ptr %s, ax\n", far_at(b, 0));
		fprintf(f, "\tmov word ptr %s, dx\n", far_at(b, 2));
		far_close(b, f);
		kl_restore_axdx(s, f);
		return;
	}
	saved = 0;
	if (isgpr(val) && (size == 2 || val.val <= RBX))
		r = val.val;
	else
		r = far_scratch(far_tmps, 3, g_live, reads, &saved, f);
	b = far_open(ptr, g_live, reads, fn, f);
	if (rtype(val) == RSlot) {
		if (size == 1)
			fprintf(f, "\tmov %s, byte [bp%+ld]\n",
				rname8[r], (long)slot(val, fn));
		else
			fprintf(f, "\tmov %s, word [bp%+ld]\n",
				rname[r], (long)slot(val, fn));
	} else if (c) {
		fprintf(f, "\tmov %s, ", rname[r]);
		emitaddr(c, f);
		fputc('\n', f);
	} else if (val.val != r)
		fprintf(f, "\tmov %s, %s\n", rname[r], rname[val.val]);
	if (size == 1)
		fprintf(f, "\tmov byte ptr %s, %s\n",
			far_at(b, 0), rname8[r]);
	else
		fprintf(f, "\tmov word ptr %s, %s\n",
			far_at(b, 0), rname[r]);
	far_close(b, f);
	restore_reg(r, saved, f);
}

/* Emit a 32-bit immediate bitwise op (and/or/xor) against DX:AX from
 * a Kl RCon.  Handles both CBits (split low/high 16) and CAddr (same
 * `sym+addend` / `seg sym` relocation pair the Kl Oadd/Osub handlers
 * use).  NASM accepts a relocatable immediate for any arithmetic or
 * logical op, and omf_link resolves both fixups at MZ assembly.
 * Without this, e.g. `x | (uint32_t)&g` would lose the segment word
 * because `op dx, %d` would emit `bits.i >> 16` which is 0 for CAddr
 * — CAddr carries only the addend in bits.i; the segment comes from
 * the relocation.  Same family as the Oadd/Osub Kl fix in 141f2e8. */
static void
emit32_logop_axdx_con(const char *op, Con *pc, FILE *f)
{
	int64_t val;
	if (pc->type == CAddr) {
		fprintf(f, "\t%s ax, ", op);
		emitaddr(pc, f);
		fputc('\n', f);
		fprintf(f, "\t%s dx, seg ", op);
		fputs(T.assym, f);
		fputs(str(pc->sym.id), f);
		fputc('\n', f);
	} else {
		val = pc->bits.i;
		fprintf(f, "\t%s ax, %d\n", op, (int)(val & 0xFFFF));
		fprintf(f, "\t%s dx, %d\n", op, (int)((val >> 16) & 0xFFFF));
	}
}

/* 8086-safe `shift reg, N`: the multi-bit immediate form (e.g. `shl
 * dx, 8`) was introduced on the 80186, so under `cpu 8086` NASM
 * rejects it.  Emit `shift reg, 1` for N==1 (8086-valid), else stage
 * the count into CL.  Caller must have preserved CX (the Kl shift
 * handlers already push/pop CX as part of the AX/DX/CX bracket). */
static void
emit_shift_imm(const char *op, const char *reg, int n, FILE *f)
{
	if (n <= 0) return;
	if (n == 1) {
		fprintf(f, "\t%s %s, 1\n", op, reg);
	} else {
		fprintf(f, "\tmov cl, %d\n", n);
		fprintf(f, "\t%s %s, cl\n", op, reg);
	}
}

/* Load a 32-bit operand into DX:AX.  The original 32-bit handlers only
 * handled RSlot/RCon; this also handles RTmp (treats the temp's register
 * as the low word and zero-extends DX, matching the convention in the
 * Oadd/Osub Kl handlers). */
static void
load32_dxax(Ref r, Fn *fn, FILE *f)
{
	if (rtype(r) == RSlot) {
		fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r, fn));
		fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r, fn) + 2);
	} else if (rtype(r) == RCon) {
		load32_axdx_con(&fn->con[r.val], f);
	} else if (rtype(r) == RTmp) {
		fprintf(f, "\tmov ax, %s\n", rname[r.val]);
		fprintf(f, "\txor dx, dx\n");
	}
}

/* What names word `hi` (0 the low one) of an operand: a slot, a constant, a
 * register pair or a register, whose value has no high word but 0. */
enum { WSlot, WImm, WReg };

static int
cmpkind(Ref r, int hi)
{
	switch (rtype(r)) {
	case RSlot:
		return ispair(r) ? WReg : WSlot;
	case RCon:
		return WImm;
	case RTmp:
		return hi ? WImm : WReg;
	}
	die("i8086: a comparison's operand is no slot, constant or register");
}

static void
cmpword(Ref r, int hi, Fn *fn, FILE *f)
{
	Con *c;

	switch (rtype(r)) {
	case RSlot:
		if (ispair(r))
			fprintf(f, "%s", rname[pairreg(r, hi)]);
		else
			fprintf(f, "word [bp%+ld]",
				(long)slot(r, fn) + (hi ? 2 : 0));
		break;
	case RTmp:
		fprintf(f, "%s", hi ? "0" : rname[r.val]);
		break;
	case RCon:
		c = &fn->con[r.val];
		if (c->type == CAddr) {
			if (hi) {
				fprintf(f, "seg ");
				fputs(T.assym, f);
				fputs(str(c->sym.id), f);
			} else
				emitaddr(c, f);
		} else
			fprintf(f, "%d", (int)(c->bits.i >> (hi ? 16 : 0) & 0xFFFF));
		break;
	}
}

/* 1 when `cmp a, b` is no instruction: the 8086 compares no memory with
 * memory, and nothing on the left that is a constant. */
static int
cmpstaged(Ref a, Ref b, int hi)
{
	return cmpkind(a, hi) == WImm
	    || (cmpkind(a, hi) == WSlot && cmpkind(b, hi) == WSlot);
}

/* `op a, b` on one word, a first moved to the register s unless s is -1.
 * The mov leaves the flags alone: sbb reads the carry across it. */
static void
cmpstep(const char *op, Ref a, Ref b, int hi, int s, Fn *fn, FILE *f)
{
	if (s != -1) {
		fprintf(f, "\tmov %s, ", rname[s]);
		cmpword(a, hi, fn, f);
		fprintf(f, "\n\t%s %s, ", op, rname[s]);
	} else {
		fprintf(f, "\t%s ", op);
		cmpword(a, hi, fn, f);
		fprintf(f, ", ");
	}
	cmpword(b, hi, fn, f);
	fputc('\n', f);
}

/* The conditional jump for a comparison code, enum CmpI's. */
static const char *
jccname(int c)
{
	switch (c) {
	case Cieq:  return "je";
	case Cine:  return "jne";
	case Cislt: return "jl";
	case Cisge: return "jge";
	case Cisgt: return "jg";
	case Cisle: return "jle";
	case Ciult: return "jb";
	case Ciuge: return "jae";
	case Ciugt: return "ja";
	case Ciule: return "jbe";
	}
	die("i8086: no conditional jump for comparison %d", c);
}

static int
cmpnot(int c)
{
	switch (c) {
	case Cieq:  return Cine;
	case Cine:  return Cieq;
	case Cislt: return Cisge;
	case Cisge: return Cislt;
	case Cisgt: return Cisle;
	case Cisle: return Cisgt;
	case Ciult: return Ciuge;
	case Ciuge: return Ciult;
	case Ciugt: return Ciule;
	case Ciule: return Ciugt;
	}
	die("i8086: no opposite of comparison %d", c);
}

/* An integer comparison.  With no destination (isel.c's seljmp) the flags
 * are its result, for the jump that ends the block; otherwise it writes 0
 * or 1.
 *
 * A 32-bit order is `cmp` of the low words and `sbb` of the high ones: the
 * borrow, sign and overflow are those of the whole subtraction.  The zero
 * flag is not, so selcmp() leaves only < and >= of the 32-bit orders.  A
 * low word of 0 on the right borrows nothing, and the high words alone
 * decide.  32-bit equality compares the high words only when the low ones
 * are equal, and reaches the end with the zero flag right both ways.  Low
 * words that differ go straight to ne, where the block's jump would, if the
 * comparison is the last thing before it (0 otherwise). */
static void
emitcmp(Ins *i, uint id, Blk *ne, Fn *fn, FILE *f)
{
	static const int regs[] = { RAX, RDX, RCX, RBX, RSI, RDI };
	Ref a, b;
	Con *c;
	uint reads, live;
	int k, cc, s, saved, lo0, zero, order, stlo, sthi, n, hi;

	iscmp(i->op, &k, &cc);
	a = i->arg[0];
	b = i->arg[1];
	order = cc != Cieq && cc != Cine;
	if (k == Kl && order && cc != Cislt && cc != Cisge
	 && cc != Ciult && cc != Ciuge)
		die("i8086: 32-bit comparison %d was not normalised", cc);
	c = rtype(b) == RCon ? &fn->con[b.val] : 0;
	if (c && c->type != CBits)
		c = 0;
	lo0 = k == Kl && c && (c->bits.i & 0xFFFF) == 0;
	zero = lo0 && !order && (c->bits.i >> 16 & 0xFFFF) == 0
	    && rtype(a) == RSlot;

	live = g_live & ~pairbits(i->to, 3);
	if (isgpr(i->to))
		live &= ~GPRBIT(i->to.val);
	reads = pairbits(a, 3) | pairbits(b, 3);
	for (n = 0; n < 2; n++)
		if (isgpr(i->arg[n]))
			reads |= GPRBIT(i->arg[n].val);
	hi = -1;
	if (zero && ispair(a)) {
		/* or one word into the other, if that one dies here; with no
		 * register to spare, compare each */
		for (n = 0; n < 2; n++)
			if (!(live & GPRBIT(pairreg(a, n))))
				hi = n;
		if (hi == -1 && !(ALLGPR & ~(live | reads)))
			zero = 0;
	}

	stlo = hi == -1 && !(lo0 && order) && (zero || cmpstaged(a, b, 0));
	sthi = k == Kl && !zero
	    && ((order && !lo0) || cmpstaged(a, b, 1));
	if (sthi && ispair(a) && !(live & GPRBIT(pairreg(a, 1))))
		sthi = 0;	/* sbb may write it */
	s = -1;
	saved = 0;
	if (stlo || sthi)
		s = far_scratch(regs, 6, live, reads, &saved, f);

	if (hi != -1)
		fprintf(f, "\tor %s, %s\n", rname[pairreg(a, hi)],
			rname[pairreg(a, !hi)]);
	else if (zero) {
		fprintf(f, "\tmov %s, ", rname[s]);
		cmpword(a, 0, fn, f);
		fprintf(f, "\n\tor %s, ", rname[s]);
		cmpword(a, 1, fn, f);
		fputc('\n', f);
	} else if (k == Kw)
		cmpstep("cmp", a, b, 0, stlo ? s : -1, fn, f);
	else if (order) {
		if (!lo0)
			cmpstep("cmp", a, b, 0, stlo ? s : -1, fn, f);
		cmpstep(lo0 ? "cmp" : "sbb", a, b, 1, sthi ? s : -1, fn, f);
	} else {
		cmpstep("cmp", a, b, 0, stlo ? s : -1, fn, f);
		if (saved)
			ne = 0;	/* the pop comes first */
		if (ne)
			fprintf(f, "\tjne %s\n", ne->name);
		else
			fprintf(f, "\tjne .Lcmp_ne_%u\n", id);
		cmpstep("cmp", a, b, 1, sthi ? s : -1, fn, f);
		if (!ne)
			fprintf(f, ".Lcmp_ne_%u:\n", id);
	}
	/* pop leaves the flags alone, and so does each mov below */
	if (s != -1)
		restore_reg(s, saved, f);
	if (req(i->to, R))
		return;

	fprintf(f, "\tmov ");
	cmpword(i->to, 0, fn, f);
	fprintf(f, ", %d\n", cc != Ciult);
	if (cc == Ciult || cc == Ciuge) {
		fprintf(f, "\t%s ", cc == Ciult ? "adc" : "sbb");
		cmpword(i->to, 0, fn, f);
		fprintf(f, ", 0\n");
		return;
	}
	fprintf(f, "\t%s .Lcmp_done_%u\n\tmov ", jccname(cc), id);
	cmpword(i->to, 0, fn, f);
	fprintf(f, ", 0\n.Lcmp_done_%u:\n", id);
}

/* A 32-bit value in memory plus or minus a constant below 65,536: the high
 * word takes only the carry, which is rare, and a jump passes it by.  Returns
 * 0 for anything else. */
static int
emitstep(Ins *i, uint id, Fn *fn, FILE *f)
{
	Con *c;

	if ((i->op != Oadd && i->op != Osub) || i->cls != Kl
	 || rtype(i->to) != RSlot || ispair(i->to) || !req(i->arg[0], i->to)
	 || rtype(i->arg[1]) != RCon)
		return 0;
	c = &fn->con[i->arg[1].val];
	if (c->type != CBits || c->bits.i < 1 || c->bits.i > 0xFFFF)
		return 0;
	if (i->op == Oadd && c->bits.i == 1) {
		fprintf(f, "\tinc ");
		cmpword(i->to, 0, fn, f);
		fprintf(f, "\n\tjnz .Lcarry_%u\n\tinc ", id);
	} else {
		cmpstep(i->op == Oadd ? "add" : "sub",
			i->to, i->arg[1], 0, -1, fn, f);
		fprintf(f, "\tjnc .Lcarry_%u\n\t%s ", id,
			i->op == Oadd ? "inc" : "dec");
	}
	cmpword(i->to, 1, fn, f);
	fprintf(f, "\n.Lcarry_%u:\n", id);
	return 1;
}

/* A 32-bit add or sub, or a far pointer's (addfo, subfo: the low word alone),
 * whose result has its operand's slot (spill.c, mergephis): done in memory.
 * Only another slot's words need a register, one at a time; the mov between
 * the two instructions leaves the carry alone.  A low word of 0 carries
 * nothing.  Returns 0 when the result is somewhere else. */
static int
emitinplace(Ins *i, Fn *fn, FILE *f)
{
	static const int regs[] = { RAX, RDX, RCX, RBX, RSI, RDI };
	const char *op;
	Con *c;
	Ref b;
	int sub, fo, hi, carry, s, saved;

	sub = i->op == Osub || i->op == Osubfo;
	fo = i->op == Oaddfo || i->op == Osubfo;
	if (rtype(i->to) != RSlot)
		return 0;
	if (req(i->arg[0], i->to))
		b = i->arg[1];
	else if (i->op == Oadd && req(i->arg[1], i->to))
		b = i->arg[0];
	else
		return 0;
	c = rtype(b) == RCon ? &fn->con[b.val] : 0;
	if (c && c->type == CAddr && fo)
		die("i8086: a far pointer's offset is an address");
	if (c && c->type != CBits)
		c = 0;

	s = -1;
	saved = 0;
	if (rtype(b) == RSlot)
		s = far_scratch(regs, 6, g_live, 0, &saved, f);
	op = sub ? "sub" : "add";
	carry = 0;
	for (hi = 0; hi < 2 - fo; hi++) {
		if (!carry && c && (c->bits.i >> (hi ? 16 : 0) & 0xFFFF) == 0)
			continue;
		if (s != -1) {
			fprintf(f, "\tmov %s, ", rname[s]);
			cmpword(b, hi, fn, f);
			fprintf(f, "\n\t%s ", op);
			cmpword(i->to, hi, fn, f);
			fprintf(f, ", %s\n", rname[s]);
		} else
			cmpstep(op, i->to, b, hi, -1, fn, f);
		op = sub ? "sbb" : "adc";
		carry = 1;
	}
	if (s != -1)
		restore_reg(s, saved, f);
	return 1;
}

/* The instructions after a comparison whose flags the block's jump reads:
 * spill.c and rega.c can put only 16-bit moves there, which change no flag.
 * Anything else would jump on the wrong flags, so it ends the compile. */
static void
chkflags(Blk *b, Fn *fn)
{
	Ins *i;
	int k, c;

	for (i = &b->ins[b->nins]; i != b->ins;) {
		i--;
		if (req(i->to, R) && iscmp(i->op, &k, &c))
			return;
		if (i->op == Onop)
			continue;
		if (i->op == Oswap && KBASE(i->cls) == 0
		 && rtype(i->arg[0]) == RTmp && rtype(i->arg[1]) == RTmp)
			continue;
		if (i->cls == Kw && (i->op == Ocopy
		 || (i->op == Oload && rtype(i->arg[0]) == RSlot)))
			continue;
		if (i->cls == Kw && i->op == Ostorew
		 && rtype(i->arg[1]) == RSlot)
			continue;
		die("i8086: %s between a comparison and its jump in $%s @%s",
			optab[i->op].name, fn->name, b->name);
	}
	die("i8086: no comparison before the jump of $%s @%s",
		fn->name, b->name);
}

/* Where b's jump on the flags goes when they say not equal, if it asks. */
static Blk *
nesucc(Blk *b)
{
	Blk *s;

	s = b->jmp.type == Jjf + Cine ? b->s1
	  : b->jmp.type == Jjf + Cieq ? b->s2 : 0;
	return s && s->name[0] ? s : 0;
}

/* Jump to b->s1 if the flags say c, else to b->s2. */
static void
emitjcc(int c, Blk *b, FILE *f)
{
	Blk *s1, *s2;

	s1 = b->s1;
	s2 = b->s2;
	if (s1 == b->link) {
		s1 = b->s2;
		s2 = b->s1;
		c = cmpnot(c);
	}
	if (s1->name[0])
		fprintf(f, "\t%s %s\n", jccname(c), s1->name);
	if (s2 != b->link && s2->name[0])
		fprintf(f, "\tjmp %s\n", s2->name);
}

/* Push a Kl operand as `push hi; push lo` so that after the pair the low
 * word sits on top of stack — i.e. lower address than the high word.
 * Used to set up cdecl-style 32-bit args for libstub helpers like
 * _qbe_div32u.  Uses CX as scratch (caller is expected to have already
 * saved CX along with AX/DX); deliberately avoids `mov ax, <reg>` /
 * `xor dx, dx` style staging so the source operand can safely live in
 * AX or DX without aliasing — both of which the caller has on stack and
 * may want preserved for a subsequent emit_push_long of the other arg. */
static void
emit_push_long(Ref r, Fn *fn, FILE *f)
{
	int64_t val;
	Con *pc;
	if (rtype(r) == RSlot) {
		fprintf(f, "\tpush word [bp%+ld]\n", (long)slot(r, fn) + 2);
		fprintf(f, "\tpush word [bp%+ld]\n", (long)slot(r, fn));
	} else if (rtype(r) == RCon) {
		pc = &fn->con[r.val];
		/* 8086 has no `push imm16` — route through CX. */
		if (pc->type == CAddr) {
			/* CAddr: segment lives in the relocation, not in bits.i.
			 * Push `seg sym` (high) then `sym+addend` (low); NASM emits
			 * BASE-SEGMENT and OFFSET fixups that omf_link resolves. */
			fprintf(f, "\tmov cx, seg ");
			fputs(T.assym, f);
			fputs(str(pc->sym.id), f);
			fputc('\n', f);
			fprintf(f, "\tpush cx\n");
			fprintf(f, "\tmov cx, ");
			emitaddr(pc, f);
			fputc('\n', f);
			fprintf(f, "\tpush cx\n");
		} else {
			val = pc->bits.i;
			fprintf(f, "\tmov cx, %d\n", (int)((val >> 16) & 0xFFFF));
			fprintf(f, "\tpush cx\n");
			fprintf(f, "\tmov cx, %d\n", (int)(val & 0xFFFF));
			fprintf(f, "\tpush cx\n");
		}
	} else if (rtype(r) == RTmp) {
		/* Temp's register holds the low half (rega doesn't pair Kl);
		 * high half is zero-extended.  Push 0 (via CX) for hi, then
		 * push the temp's register directly. */
		fprintf(f, "\txor cx, cx\n");
		fprintf(f, "\tpush cx\n");
		fprintf(f, "\tpush %s\n", rname[r.val]);
	}
}

/* True when this exe model uses far code (so soft-float helpers, like the
 * div32 helpers, are reached with `call far`). */
static int
sf_farcall(void)
{
	return T.memmodel == Mmedium || T.memmodel == Mcompact
	    || T.memmodel == Mlarge  || T.memmodel == Mhuge;
}

/* Soft-float (no 8087): a binary op `to = a <helper> b` where the result is
 * a 32-bit single-precision bit pattern stored to the Ks slot `to`.  Pushes
 * the two 32-bit operands cdecl (a at the lower address), far-calls the
 * libstub-style helper (result in DX:AX), and stores DX:AX to the slot.
 * AX/CX/DX are caller-save and preserved around the call (AX/DX gated on
 * liveness; the destination is always a slot so it never aliases them).
 * Mirrors the _qbe_div32* sequence ([[softfloat-spike]]). */
static void
emit_sf_binop(const char *helper, Ref r0, Ref r1, Ref to, Fn *fn, FILE *f)
{
	int save_ax = islive(RAX);
	int save_dx = islive(RDX);
	int save_cx;

	if (rtype(to) != RSlot)
		die("i8086: soft-float result must be slot-resident (op %s)", helper);

	if (save_ax) fprintf(f, "\tpush ax\n");
	save_cx = save_reg(RCX, f);
	if (save_dx) fprintf(f, "\tpush dx\n");

	emit_push_long(r1, fn, f);   /* arg b: higher address */
	emit_push_long(r0, fn, f);   /* arg a: lower address = first cdecl arg */

	fprintf(f, "\tcall%s %s\n", sf_farcall() ? " far" : "", helper);
	fprintf(f, "\tadd sp, 8\n");

	fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(to, fn));
	fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(to, fn) + 2);

	if (save_dx) fprintf(f, "\tpop dx\n");
	restore_reg(RCX, save_cx, f);
	if (save_ax) fprintf(f, "\tpop ax\n");
}

/* Detect if a Ref-as-memory-operand uses AX/CX/DX as the base register.
 * 8086 only allows BX/BP/SI/DI as memory base.  Returns the offending
 * register (RAX/RCX/RDX) or 0 if no fixup is needed.
 */
static int
addr_fixup_reg(Ref r, Fn *fn)
{
	Mem *m;
	int v = -1;

	if (rtype(r) == RTmp)
		v = r.val;
	else if (rtype(r) == RMem) {
		m = &fn->mem[r.val];
		if (!req(m->base, R) && rtype(m->base) == RTmp)
			v = m->base.val;
	}
	if (v == RAX || v == RCX || v == RDX)
		return v;
	return 0;
}

/* Swap RTmp register references between RBX and `bad` in a Ref.
 * Used to remap an instruction's operands while BX is xchg'd with
 * the bad addressing register.  Mutates Ref in place.
 */
static void
swap_bx(Ref *r, int bad, Fn *fn)
{
	Mem *m;

	if (rtype(*r) == RTmp) {
		if (r->val == RBX) r->val = bad;
		else if (r->val == bad) r->val = RBX;
	} else if (rtype(*r) == RMem) {
		m = &fn->mem[r->val];
		if (rtype(m->base) == RTmp) {
			if (m->base.val == RBX) m->base.val = bad;
			else if (m->base.val == bad) m->base.val = RBX;
		}
		if (rtype(m->index) == RTmp) {
			if (m->index.val == RBX) m->index.val = bad;
			else if (m->index.val == bad) m->index.val = RBX;
		}
	}
}

static void
emitf(char *s, Ins *i, Fn *fn, FILE *f)
{
	Ref r;
	int k, c;
	Con *pc;
	int64_t offset;

	fputc('\t', f);
	for (;;) {
		c = *s++;
		if (!c) {
			fputc('\n', f);
			break;
		}
		if (c != '%') {
			fputc(c, f);
			continue;
		}

		switch ((c = *s++)) {
		case 'B': /* 8-bit register version of next ref */
			c = *s++;
			if (c == '=')
				r = i->to;
			else if (c == '0')
				r = i->arg[0];
			else if (c == '1')
				r = i->arg[1];
			else
				die("invalid 8-bit register specifier");

			if (rtype(r) == RTmp && r.val <= RBX) {
				fprintf(f, "%s", rname8[r.val]);
			} else if (rtype(r) == RTmp) {
				/* SI/DI/BP/SP have no 8-bit form on 8086.  Emit `al`
				 * as a fallback; selstoreb in i8086/isel.c is supposed
				 * to copy through RAX, but we may end here for ops the
				 * isel doesn't yet rewrite. */
				fprintf(f, "al ; XXX wanted 8-bit form of %s",
					(r.val < (int)(sizeof rname / sizeof rname[0]) && rname[r.val])
						? rname[r.val] : "?");
			} else if (rtype(r) == RCon) {
				/* Immediate operand for a byte op — print the constant. */
				pc = &fn->con[r.val];
				if (pc->type == CBits)
					fprintf(f, "%"PRIi64, pc->bits.i);
				else
					emitaddr(pc, f);
			} else {
				die("8-bit register only available for AX-BX");
			}
			break;
		case '=': /* destination register */
			r = i->to;
			goto Ref;
		case '0': /* first argument */
			r = i->arg[0];
			goto Ref;
		case '1': /* second argument */
			r = i->arg[1];
			goto Ref;
		Ref:
			/* Handle empty reference (R) */
			if (req(r, R)) {
				/* Empty reference - don't emit anything */
				break;
			}
			switch (rtype(r)) {
			case RTmp:
				fprintf(f, "%s", rname[r.val]);
				break;
			case RCon:
				pc = &fn->con[r.val];
				switch (pc->type) {
				case CBits: {
					int64_t v = pc->bits.i;
					/* Truncate to the instruction's size class so that, e.g.,
					 * a Kw `sub 0, 1` folded to int32 -1 (= 0xFFFFFFFF =
					 * 4294967295) emits as -1 / 0xFFFF rather than blowing
					 * past NASM's word bound. */
					if (i->cls == Kw)
						v = (int64_t)(int16_t)v;
					fprintf(f, "%"PRIi64, v);
					break;
				}
				case CAddr:
					emitaddr(pc, f);
					break;
				default:
					die("invalid constant type");
				}
				break;
			case RSlot:
				offset = slot(r, fn);
				fprintf(f, "[bp%+ld]", (long)offset);
				break;
			case RMem: {
				/* Memory reference used as operand - emit as memory location */
				Mem *m = &fn->mem[r.val];
				int has_offset = (m->offset.type != CUndef);
				int has_base = !req(m->base, R);
				int has_index = !req(m->index, R);

				fprintf(f, "word [%s", near_seg(r, fn));

				/* Emit base register if present */
				if (has_base) {
					if (rtype(m->base) == RTmp)
						fprintf(f, "%s", rname[m->base.val]);
					else if (rtype(m->base) == RSlot) {
						fprintf(f, "bp%+ld", (long)slot(m->base, fn));
					}
				}

				/* Emit index register if present */
				if (has_index) {
					if (has_base)
						fprintf(f, " + ");
					if (rtype(m->index) == RTmp)
						fprintf(f, "%s", rname[m->index.val]);
					/* i8086 doesn't support scale > 1 */
					if (m->scale != 1 && m->scale != 0)
						die("i8086 only supports scale of 1");
				}

				/* Emit offset if present */
				if (has_offset) {
					if (has_base || has_index)
						fprintf(f, " + ");
					if (m->offset.type == CAddr) {
						emitaddr(&m->offset, f);
					} else if (m->offset.type == CBits) {
						fprintf(f, "%"PRIi64, m->offset.bits.i);
					}
				}

				fputc(']', f);
				break;
			}
			default:
				fprintf(stderr, "Invalid reference type: %d (RTmp=%d, RCon=%d, RSlot=%d, RMem=%d)\n",
					rtype(r), RTmp, RCon, RSlot, RMem);
				die("invalid reference type");
			}
			break;
		case 'M': /* memory operand */
			c = *s++;
			if (c == '0')
				r = i->arg[0];
			else if (c == '1')
				r = i->arg[1];
			else
				die("invalid memory operand");

			/* Handle different reference types for memory operands */
			switch (rtype(r)) {
			case RMem: {
				/* Complex addressing mode: [base + index + offset] */
				Mem *m = &fn->mem[r.val];
				int has_offset = (m->offset.type != CUndef);
				int has_base = !req(m->base, R);
				int has_index = !req(m->index, R);

				fprintf(f, "[%s", near_seg(r, fn));

				/* Emit base register if present */
				if (has_base) {
					if (rtype(m->base) == RTmp)
						fprintf(f, "%s", rname[m->base.val]);
					else if (rtype(m->base) == RSlot) {
						fprintf(f, "bp%+ld", (long)slot(m->base, fn));
					}
				}

				/* Emit index register if present */
				if (has_index) {
					if (has_base)
						fprintf(f, " + ");
					if (rtype(m->index) == RTmp)
						fprintf(f, "%s", rname[m->index.val]);
					/* i8086 doesn't support scale > 1 */
					if (m->scale != 1 && m->scale != 0)
						die("i8086 only supports scale of 1");
				}

				/* Emit offset if present */
				if (has_offset) {
					if (has_base || has_index)
						fprintf(f, " + ");
					if (m->offset.type == CAddr) {
						emitaddr(&m->offset, f);
					} else if (m->offset.type == CBits) {
						fprintf(f, "%"PRIi64, m->offset.bits.i);
					}
				}

				fputc(']', f);
				break;
			}
			case RCon:
				pc = &fn->con[r.val];
				if (pc->type == CAddr) {
					fputc('[', f);
					emitaddr(pc, f);
					fputc(']', f);
				} else {
					/* A literal integer address (`*(int *)0x10`): it
					 * is the MEMORY operand, so bracket it -- the bare
					 * number made a load read the immediate and a
					 * store assemble as `mov word 0, _e` (nasm
					 * error; gcc.dg torture/pr69117). */
					fprintf(f, "[%s%d]", near_seg(r, fn),
						(int)(pc->bits.i & 0xFFFF));
				}
				break;
			case RTmp:
				fprintf(f, "[%s%s]", near_seg(r, fn), rname[r.val]);
				break;
			case RSlot:
				offset = slot(r, fn);
				fprintf(f, "[bp%+ld]", (long)offset);
				break;
			default:
				die("invalid memory reference type");
			}
			break;
		default:
			die("invalid format specifier %%%c", c);
		}
	}
}

static void
loadaddr(Con *c, char *rn, FILE *f)
{
	fprintf(f, "\tlea %s, ", rn);
	emitaddr(c, f);
	fputc('\n', f);
}

/* Number of the instruction being emitted, used to name the local
 * `.L*` labels an instruction expands to (shift loops, 32-bit compare
 * branches, ...).  A counter instead of the Ins pointer keeps the
 * output reproducible: the address changes from run to run under ASLR,
 * so the same input produced different assembly every time.  It only
 * has to be unique within one output file, because NASM scopes a `.`
 * label to the preceding non-local label. */
static unsigned inslbl;
static Blk *g_ne;	/* emitcmp()'s ne */

/* rega's pmgen resolves a cycle of moves at a block's edge with Oswaps: `to`
 * is R and the arguments are the two places to exchange.  Each is a register
 * or a slot: a loop that swaps two 32-bit variables, or two spilled words,
 * swaps slots.  xchg takes one operand in memory, so two slots go through AX,
 * a word at a time.  None of it changes the flags. */
static void
emitswap(Ins *i, Fn *fn, FILE *f)
{
	Ref r0, r1;
	long s0, s1;
	int n, saved;

	r0 = i->arg[0];
	r1 = i->arg[1];
	if (rtype(r0) == RSlot) {
		r0 = i->arg[1];
		r1 = i->arg[0];
	}
	n = i->cls == Kw ? 1 : 2;
	if (rtype(r1) == RTmp && rtype(r0) == RTmp)
		fprintf(f, "\txchg %s, %s\n", rname[r0.val], rname[r1.val]);
	else if (rtype(r1) == RSlot && rtype(r0) == RTmp && n == 1)
		fprintf(f, "\txchg %s, word [bp%+ld]\n",
			rname[r0.val], (long)slot(r1, fn));
	else if (rtype(r1) == RSlot && rtype(r0) == RSlot) {
		s0 = slot(r0, fn);
		s1 = slot(r1, fn);
		saved = save_reg(RAX, f);
		for (; n>0; n--, s0+=2, s1+=2) {
			fprintf(f, "\tmov ax, word [bp%+ld]\n", s0);
			fprintf(f, "\txchg ax, word [bp%+ld]\n", s1);
			fprintf(f, "\tmov word [bp%+ld], ax\n", s0);
		}
		restore_reg(RAX, saved, f);
	} else
		die("i8086: cannot swap these operands in $%s", fn->name);
}

/* --- Operations on register pairs -----------------------------------------
 *
 * emitpair() emits every operation i8086_pairop() (pair.c) lets touch a pair,
 * for any registers the pairs may have: the operands' and the result's may
 * overlap.  What pair.c takes for an emitter's scratch is only its estimate
 * of the cost.  An operand that is no pair is a slot or a constant, and
 * cmpword() prints a word of any of them.  An operation that does not know
 * pairs and meets one ends the compile, in i8086_liveins(). */

static const int anyreg[] = { RCX, RAX, RDX, RBX, RSI, RDI };

/* The register of word hi of r, or -1. */
static int
wordreg(Ref r, int hi)
{
	if (rtype(r) == RTmp)
		return hi ? -1 : (int)r.val;
	return ispair(r) ? pairreg(r, hi) : -1;
}

static void
movword(Ref to, int ht, Ref from, int hf, Fn *fn, FILE *f)
{
	if (wordreg(to, ht) != -1 && wordreg(to, ht) == wordreg(from, hf))
		return;
	fprintf(f, "\tmov ");
	cmpword(to, ht, fn, f);
	fprintf(f, ", ");
	cmpword(from, hf, fn, f);
	fputc('\n', f);
}

/* `op r, w` with w word hi of b */
static void
opword(const char *op, int r, Ref b, int hi, Fn *fn, FILE *f)
{
	fprintf(f, "\t%s %s, ", op, rname[r]);
	cmpword(b, hi, fn, f);
	fputc('\n', f);
}

/* to = from */
static void
movpair(Ref to, Ref from, Fn *fn, FILE *f)
{
	int hi, s, saved;

	if (cmpkind(to, 0) == WSlot && cmpkind(from, 0) == WSlot) {
		if (req(to, from))
			return;
		s = far_scratch(anyreg, 6, g_live, 0, &saved, f);
		for (hi = 0; hi < 2; hi++) {
			opword("mov", s, from, hi, fn, f);
			fprintf(f, "\tmov ");
			cmpword(to, hi, fn, f);
			fprintf(f, ", %s\n", rname[s]);
		}
		restore_reg(s, saved, f);
		return;
	}

	/* the high word first, if the low one is written over it */
	hi = wordreg(to, 0) != -1 && wordreg(to, 0) == wordreg(from, 1);
	if (hi && wordreg(to, 1) == wordreg(from, 0)) {
		fprintf(f, "\txchg %s, %s\n",
			rname[wordreg(to, 0)], rname[wordreg(to, 1)]);
		return;
	}
	movword(to, hi, from, hi, fn, f);
	movword(to, !hi, from, !hi, fn, f);
}

/* The memory an access reads or writes: through a far pointer, or near. */
typedef struct MemAt {
	int far;
	FarBase b;     /* b.reg is -1 for a constant address */
	Con *sym;
	const char *seg;
} MemAt;

static MemAt
mem_open(Ref ptr, int far, uint live, uint reads, Fn *fn, FILE *f)
{
	static const int bases[] = { RBX, RSI, RDI };
	MemAt m;
	Con *c;
	int r;

	memset(&m, 0, sizeof m);
	m.far = far;
	if (far) {
		m.b = far_open(ptr, live, reads, fn, f);
		return m;
	}
	m.seg = near_seg(ptr, fn);
	m.b.reg = -1;
	if (rtype(ptr) == RCon) {
		c = &fn->con[ptr.val];
		if (c->type == CAddr)
			m.sym = c;
		else
			m.b.off = c->bits.i;
		return m;
	}
	if (rtype(ptr) == RMem) {
		c = &fn->mem[ptr.val].offset;
		if (c->type == CBits)
			m.b.off = c->bits.i;
		ptr = fn->mem[ptr.val].base;
	}
	r = rtype(ptr) == RTmp ? (int)ptr.val : wordreg(ptr, 0);
	if (r != -1 && isbase(r)) {
		m.b.reg = r;
		return m;
	}
	m.b.reg = far_scratch(bases, 3, live, reads, &m.b.saved, f);
	fprintf(f, "\tmov %s, ", rname[m.b.reg]);
	cmpword(ptr, 0, fn, f);
	fputc('\n', f);
	return m;
}

static void
mem_close(MemAt m, FILE *f)
{
	if (m.far)
		far_close(m.b, f);
	else if (m.b.reg != -1)
		restore_reg(m.b.reg, m.b.saved, f);
}

/* Print word hi of the access. */
static void
memword(MemAt m, int hi, FILE *f)
{
	int off;

	if (m.far) {
		fprintf(f, "word ptr %s", far_at(m.b, 2*hi));
		return;
	}
	if (m.sym) {
		fprintf(f, "word [");
		emitaddr(m.sym, f);
		fprintf(f, hi ? "+2]" : "]");
		return;
	}
	off = (m.b.off + 2*hi) & 0xFFFF;
	if (m.b.reg == -1)
		fprintf(f, "word [%s%d]", m.seg, off);
	else if (off)
		fprintf(f, "word [%s%s+%d]", m.seg, rname[m.b.reg], off);
	else
		fprintf(f, "word [%s%s]", m.seg, rname[m.b.reg]);
}

static void
loadpair(Ref to, Ref ptr, int far, Fn *fn, FILE *f)
{
	MemAt m;
	int n, hi, s, saved;

	m = mem_open(ptr, far, g_live & ~pairbits(to, 3), 0, fn, f);
	if (ispair(to)) {
		/* the base is written last */
		hi = pairreg(to, 0) == m.b.reg;
		for (n = 0; n < 2; n++, hi = !hi) {
			fprintf(f, "\tmov %s, ", rname[pairreg(to, hi)]);
			memword(m, hi, f);
			fputc('\n', f);
		}
	} else {
		s = far_scratch(anyreg, 6, g_live, GPRBIT(m.b.reg), &saved, f);
		for (hi = 0; hi < 2; hi++) {
			fprintf(f, "\tmov %s, ", rname[s]);
			memword(m, hi, f);
			fprintf(f, "\n\tmov ");
			cmpword(to, hi, fn, f);
			fprintf(f, ", %s\n", rname[s]);
		}
		restore_reg(s, saved, f);
	}
	mem_close(m, f);
}

static void
storepair(Ref val, Ref ptr, int far, Fn *fn, FILE *f)
{
	MemAt m;
	int hi, s, saved;

	m = mem_open(ptr, far, g_live, pairbits(val, 3), fn, f);
	s = -1;
	saved = 0;
	if (cmpkind(val, 0) == WSlot)
		s = far_scratch(anyreg, 6, g_live, GPRBIT(m.b.reg), &saved, f);
	for (hi = 0; hi < 2; hi++) {
		if (s != -1) {
			fprintf(f, "\tmov %s, ", rname[s]);
			cmpword(val, hi, fn, f);
			fputc('\n', f);
		}
		fprintf(f, "\tmov ");
		memword(m, hi, f);
		fprintf(f, ", ");
		if (s != -1)
			fprintf(f, "%s", rname[s]);
		else
			cmpword(val, hi, fn, f);
		fputc('\n', f);
	}
	if (s != -1)
		restore_reg(s, saved, f);
	mem_close(m, f);
}

/* An operation done a word at a time: add, sub, a far pointer's (addfo, subfo:
 * the low word alone), and, or, xor.  Each word is worked out in the result's
 * own register, unless that still holds a word to be read; then in a scratch
 * register, moved at the end.  mov, push and pop leave the carry alone. */
static void
binpair(Ins *i, Fn *fn, FILE *f)
{
	Ref to, a, b, x, y;
	Con *c;
	const char *op;
	uint busy;
	int sub, fo, hi, carries, carry, isop, d, w, n, k, v, first;
	int s[2], saved[2], late[2], clash[2], rd[2];

	i8086_pairop(i, fn, rd);
	to = i->to;
	a = i->arg[0];
	b = i->arg[1];
	sub = i->op == Osub || i->op == Osubfo;
	fo = i->op == Oaddfo || i->op == Osubfo;
	carries = sub || fo || i->op == Oadd;
	if (rtype(a) == RCon && !sub && !fo) {
		a = i->arg[1];
		b = i->arg[0];
		n = rd[0];
		rd[0] = rd[1];
		rd[1] = n;
	}
	c = rtype(b) == RCon && fn->con[b.val].type == CBits
		? &fn->con[b.val] : 0;
	busy = pairbits(to, 3) | pairbits(a, 3) | pairbits(b, 3);
	op = sub ? "sub" : carries ? "add" : optab[i->op].name;

	/* whether writing a word loses the other one of an operand */
	for (hi = 0; hi < 2; hi++) {
		d = wordreg(to, hi);
		clash[hi] = d != -1
			&& ((rd[0] & 2 >> hi && d == wordreg(a, !hi))
			 || (rd[1] & 2 >> hi && d == wordreg(b, !hi)));
	}
	first = !carries && clash[0] && !clash[1];

	carry = 0;
	n = 0;
	late[0] = late[1] = -1;
	for (k = 0; k < 2; k++) {
		hi = k ^ first;
		x = a;
		y = b;
		isop = !(hi && fo);
		v = c ? c->bits.i >> (hi ? 16 : 0) & 0xFFFF : -1;
		if (carries)
			isop &= carry || v != 0;
		else if (v == 0 || (v == 0xFFFF && i->op != Oxor)) {
			/* the operand as it is, or the constant */
			isop = 0;
			if ((v == 0) == (i->op == Oand))
				x = b;
		}
		if (isop && !sub && ((ispair(to)
		  && wordreg(to, hi) == wordreg(y, hi)
		  && wordreg(to, hi) != wordreg(x, hi))
		 || (!ispair(to) && (req(to, y) || (!req(to, x)
		  && cmpkind(x, hi) != WReg))))) {
			/* these commute: work in y's place */
			x = b;
			y = a;
		}
		d = wordreg(to, hi);
		if (d == -1 && req(to, x)
		 && (!isop || cmpkind(y, hi) != WSlot)) {
			/* in memory */
			if (isop)
				cmpstep(op, x, y, hi, -1, fn, f);
		} else if (d == -1 && !isop && cmpkind(x, hi) != WSlot)
			movword(to, hi, x, hi, fn, f);
		else {
			w = d;
			if (d == -1) {
				/* in x's register, if it dies here */
				w = wordreg(x, hi);
				if (w != -1 && islive(w))
					w = -1;
			} else if ((k == 0 && clash[hi])
			  || (isop && d == wordreg(y, hi)
			   && d != wordreg(x, hi)))
				w = -1;
			if (w == -1) {
				if (n > 0 && late[!hi] == -1)
					n--;	/* the other word's is free */
				else {
					s[n] = far_scratch(anyreg, 6, g_live,
						busy, &saved[n], f);
					busy |= GPRBIT(s[n]);
				}
				w = s[n++];
				if (d != -1)
					late[hi] = w;
			}
			if (w != wordreg(x, hi))
				opword("mov", w, x, hi, fn, f);
			if (isop)
				opword(op, w, y, hi, fn, f);
			if (d == -1) {
				fprintf(f, "\tmov ");
				cmpword(to, hi, fn, f);
				fprintf(f, ", %s\n", rname[w]);
			}
		}
		if (carries && isop) {
			op = sub ? "sbb" : "adc";
			carry = 1;
		}
	}
	for (hi = 0; hi < 2; hi++)
		if (late[hi] != -1)
			fprintf(f, "\tmov %s, %s\n",
				rname[wordreg(to, hi)], rname[late[hi]]);
	while (n-- > 0)
		restore_reg(s[n], saved[n], f);
}

static void
zeroword(Ref to, int hi, Fn *fn, FILE *f)
{
	int r;

	r = wordreg(to, hi);
	if (r != -1)
		fprintf(f, "\txor %s, %s\n", rname[r], rname[r]);
	else {
		fprintf(f, "\tmov ");
		cmpword(to, hi, fn, f);
		fprintf(f, ", 0\n");
	}
}

/* r = its sign, 0 or -1 */
static void
signreg(int r, FILE *f)
{
	fprintf(f, "\tshl %s, 1\n\tsbb %s, %s\n", rname[r], rname[r], rname[r]);
}

/* extsw, extuw: 16 bits to 32.  The high word is made of the low one, so the
 * operand's register may be the high word's. */
static void
extpair(Ins *i, Fn *fn, FILE *f)
{
	Ref to, a;
	int s, r, saved;

	to = i->to;
	a = i->arg[0];
	r = wordreg(a, 0);
	if (ispair(to)) {
		movword(to, 0, a, 0, fn, f);
		if (i->op == Oextuw)
			zeroword(to, 1, fn, f);
		else if (pairreg(to, 0) == RAX && pairreg(to, 1) == RDX)
			fprintf(f, "\tcwd\n");
		else {
			movword(to, 1, to, 0, fn, f);
			signreg(pairreg(to, 1), f);
		}
		return;
	}
	if (i->op == Oextuw && cmpkind(a, 0) != WSlot) {
		movword(to, 0, a, 0, fn, f);
		zeroword(to, 1, fn, f);
		return;
	}
	if (i->op == Oextsw && !islive(RAX) && !islive(RDX)) {
		if (r != RAX)
			opword("mov", RAX, a, 0, fn, f);
		fprintf(f, "\tcwd\n");
		movpair(to, PAIR(RAX, RDX), fn, f);
		return;
	}
	saved = 0;
	s = r;
	if (r == -1 || islive(r)) {
		s = far_scratch(anyreg, 6, g_live, r == -1 ? 0 : GPRBIT(r),
			&saved, f);
		opword("mov", s, a, 0, fn, f);
	}
	movword(to, 0, TMP(s), 0, fn, f);
	if (i->op == Oextuw)
		zeroword(to, 1, fn, f);
	else {
		signreg(s, f);
		movword(to, 1, TMP(s), 0, fn, f);
	}
	restore_reg(s, saved, f);
}

/* Registers taken as scratch, given back in the opposite order. */
typedef struct Taken {
	int n;
	int reg[6];
	int saved[6];
} Taken;

static int
take(Taken *t, const int *v, int n, uint live, uint reads, FILE *f)
{
	int r;

	r = far_scratch(v, n, live, reads, &t->saved[t->n], f);
	t->reg[t->n++] = r;
	return r;
}

static void
giveback(Taken *t, FILE *f)
{
	while (t->n-- > 0)
		restore_reg(t->reg[t->n], t->saved[t->n], f);
}

/* Two registers to work out `to` in from a, none of them in avoid: the
 * result's own, a's if they die here, or scratch. */
static Ref
workpair(Ref to, Ref a, uint avoid, Taken *t, FILE *f)
{
	uint reads;
	int hi, w[2];

	reads = pairbits(to, 3) | pairbits(a, 3) | avoid;
	for (hi = 0; hi < 2; hi++) {
		w[hi] = ispair(to) ? pairreg(to, hi) : wordreg(a, hi);
		if (w[hi] == -1 || avoid & GPRBIT(w[hi])
		 || (!ispair(to) && islive(w[hi]))) {
			w[hi] = take(t, anyreg, 6, g_live, reads, f);
			reads |= GPRBIT(w[hi]);
		}
	}
	return PAIR(w[0], w[1]);
}

static const char *const lobyte[] = { "al", "cl", "dl", "bl" };
static const char *const hibyte[] = { "ah", "ch", "dh", "bh" };

/* Shift the 16-bit register w by n, 0 to 15.  CX is saved if it is in live. */
static void
shiftword(int op, int w, int n, uint live, FILE *f)
{
	const char *l, *h;
	int cx;

	if (n >= 8 && w <= RBX && (op != Osar || w == RAX)) {
		l = lobyte[w-RAX];
		h = hibyte[w-RAX];
		if (op == Oshl)
			fprintf(f, "\tmov %s, %s\n\txor %s, %s\n", h, l, l, l);
		else if (op == Oshr)
			fprintf(f, "\tmov %s, %s\n\txor %s, %s\n", l, h, h, h);
		else
			fprintf(f, "\tmov al, ah\n\tcbw\n");
		n -= 8;
	}
	if (n <= 8 || w == RCX) {
		while (n-- > 0)
			fprintf(f, "\t%s %s, 1\n", optab[op].name, rname[w]);
		return;
	}
	cx = (live & GPRBIT(RCX)) != 0;
	if (cx)
		fprintf(f, "\tpush cx\n");
	fprintf(f, "\tmov cl, %d\n\t%s %s, cl\n", n, optab[op].name, rname[w]);
	restore_reg(RCX, cx, f);
}

/* Shift a pair, or a slot, by one. */
static void
shiftone(int op, Ref w, Fn *fn, FILE *f)
{
	int left;

	left = op == Oshl;
	fprintf(f, "\t%s ", optab[op].name);
	cmpword(w, !left, fn, f);
	fprintf(f, ", 1\n\t%s ", left ? "rcl" : "rcr");
	cmpword(w, left, fn, f);
	fprintf(f, ", 1\n");
}

/* A shift by 16 or more: one word of the operand makes one of the result, and
 * the other is 0 or the sign. */
static void
shiftfar(Ins *i, int n, Fn *fn, FILE *f)
{
	Ref to, a;
	Taken t;
	int from, w;

	to = i->to;
	a = i->arg[0];
	from = i->op != Oshl;	/* the word read; the other is written */
	n -= 16;
	if (n > 15) {
		if (i->op != Osar) {
			zeroword(to, 0, fn, f);
			zeroword(to, 1, fn, f);
			return;
		}
		n = 15;
	}
	if (n == 0 && i->op != Osar && !ispair(to)
	 && cmpkind(a, from) != WSlot) {
		movword(to, !from, a, from, fn, f);
		zeroword(to, from, fn, f);
		return;
	}
	t.n = 0;
	w = ispair(to) ? pairreg(to, !from) : wordreg(a, from);
	if (w == -1 || (!ispair(to) && islive(w)))
		w = take(&t, anyreg, 6, g_live,
			pairbits(to, 3) | pairbits(a, 3), f);
	if (w != wordreg(a, from))
		opword("mov", w, a, from, fn, f);
	shiftword(i->op, w, n, g_live & ~pairbits(to, 3), f);
	if (!ispair(to))
		movword(to, !from, TMP(w), 0, fn, f);
	if (i->op != Osar)
		zeroword(to, from, fn, f);
	else if (!ispair(to)) {
		signreg(w, f);
		movword(to, 1, TMP(w), 0, fn, f);
	} else if (w == RAX && pairreg(to, 1) == RDX)
		fprintf(f, "\tcwd\n");
	else {
		movword(to, 1, to, 0, fn, f);
		signreg(pairreg(to, 1), f);
	}
	giveback(&t, f);
}

/* w >>= 8 or w <<= 8, with every word in a register that has halves */
static void
shiftbyte(int op, Ref w, FILE *f)
{
	const char *b[4];	/* from the lowest */
	int n;

	for (n = 0; n < 2; n++) {
		b[2*n] = lobyte[pairreg(w, n) - RAX];
		b[2*n+1] = hibyte[pairreg(w, n) - RAX];
	}
	if (op == Oshl) {
		for (n = 3; n > 0; n--)
			fprintf(f, "\tmov %s, %s\n", b[n], b[n-1]);
		fprintf(f, "\txor %s, %s\n", b[0], b[0]);
		return;
	}
	for (n = 0; n < 3; n++)
		fprintf(f, "\tmov %s, %s\n", b[n], b[n+1]);
	if (op == Osar)
		fprintf(f, "\tshl %s, 1\n\tsbb %s, %s\n", b[3], b[3], b[3]);
	else
		fprintf(f, "\txor %s, %s\n", b[3], b[3]);
}

/* shl, shr, sar by a constant or by CX, a bit at a time but for whole bytes
 * and words.  More than four bits are a loop. */
static void
shiftpair(Ins *i, Fn *fn, FILE *f)
{
	Ref to, a, w;
	Taken t;
	uint live;
	int n, cx, loop;

	to = i->to;
	a = i->arg[0];
	live = g_live & ~pairbits(to, 3);
	n = -1;
	if (rtype(i->arg[1]) == RCon) {
		n = (int)fn->con[i->arg[1].val].bits.i;
		if (n <= 0) {
			movpair(to, a, fn, f);
			return;
		}
		if (n >= 16) {
			shiftfar(i, n, fn, f);
			return;
		}
		if (n == 1 && !ispair(to) && req(to, a)) {
			shiftone(i->op, to, fn, f);
			return;
		}
	}
	t.n = 0;
	loop = n == -1 || (n > 4 && n < 8) || n > 12;
	w = workpair(to, a, loop ? GPRBIT(RCX) : 0, &t, f);
	movpair(w, a, fn, f);
	if (n >= 8 && pairreg(w, 0) <= RBX && pairreg(w, 1) <= RBX) {
		shiftbyte(i->op, w, f);
		n -= 8;
	}
	loop = n == -1 || (n > 4 && !(pairbits(w, 3) & GPRBIT(RCX)));
	if (loop) {
		cx = (live & GPRBIT(RCX)) != 0;
		if (cx)
			fprintf(f, "\tpush cx\n");
		if (n == -1)
			fprintf(f, "\tjcxz .L_sh32_done_%u\n", inslbl);
		else
			fprintf(f, "\tmov cx, %d\n", n);
		fprintf(f, ".L_sh32_%u:\n", inslbl);
		shiftone(i->op, w, fn, f);
		fprintf(f, "\tloop .L_sh32_%u\n", inslbl);
		if (n == -1)
			fprintf(f, ".L_sh32_done_%u:\n", inslbl);
		restore_reg(RCX, cx, f);
	} else
		while (n-- > 0)
			shiftone(i->op, w, fn, f);
	movpair(to, w, fn, f);
	giveback(&t, f);
}

/* One word of an operand. */
typedef struct Word {
	Ref r;
	int hi;
} Word;

/* DX:AX = x * y.  Only x may be in AX or DX, and DX is free. */
static void
mulword(Word x, Word y, Fn *fn, FILE *f)
{
	Word z;

	if (cmpkind(y.r, y.hi) == WImm || wordreg(x.r, x.hi) == RAX) {
		/* mul takes no constant */
		z = x;
		x = y;
		y = z;
	}
	if (wordreg(y.r, y.hi) == RAX) {
		if (cmpkind(x.r, x.hi) == WImm) {
			opword("mov", RDX, x.r, x.hi, fn, f);
			x = (Word){TMP(RDX), 0};
		}
		y = x;
	} else
		opword("mov", RAX, x.r, x.hi, fn, f);
	fprintf(f, "\tmul ");
	cmpword(y.r, y.hi, fn, f);
	fputc('\n', f);
}

/* a * c by shifts and adds in DX:AX, which the caller has saved.  Of a word
 * there that an add reads, a copy is taken. */
static void
mulsteps(Ref to, Ref a, uint32_t c, uint live, Taken *t, FILE *f, Fn *fn)
{
	static const int regs[] = { RCX, RBX, RSI, RDI };
	Word x[2];
	uint reads;
	int b, hi, r, s;

	reads = pairbits(a, 3);
	for (hi = 0; hi < 2; hi++) {
		x[hi] = (Word){a, hi};
		r = wordreg(a, hi);
		if (r != RAX && r != RDX)
			continue;
		s = take(t, regs, 4, live, reads, f);
		reads |= GPRBIT(s);
		fprintf(f, "\tmov %s, %s\n", rname[s], rname[r]);
		x[hi] = (Word){TMP(s), 0};
	}
	for (hi = 0; hi < 2; hi++) {
		r = hi ? RDX : RAX;
		if (wordreg(a, hi) != r)
			opword("mov", r, x[hi].r, x[hi].hi, fn, f);
	}
	for (b = 31; !(c >> b & 1); b--)
		;
	while (b-- > 0) {
		shiftone(Oshl, PAIR(RAX, RDX), fn, f);
		if (c >> b & 1) {
			opword("add", RAX, x[0].r, x[0].hi, fn, f);
			opword("adc", RDX, x[1].r, x[1].hi, fn, f);
		}
	}
	movpair(to, PAIR(RAX, RDX), fn, f);
}

/* The low 32 bits of a product, of three 16-bit ones:
 *	a.lo*b.lo + ((a.hi*b.lo + a.lo*b.hi) << 16)
 * and two if b is a constant whose high word is 0 (an element's size).  mul
 * works in DX:AX, so a word there that is read after the first one moves out.
 * At most four words are read, a.hi by the first mul alone, so CX, BX, SI and
 * DI have room for the others and for the sum.  By a small constant it is
 * shifts and adds instead. */
static void
mulpair(Ins *i, Fn *fn, FILE *f)
{
	static const int regs[] = { RCX, RBX, RSI, RDI };
	Ref to, a, b;
	Word al, ah, bl, bh, *v[3];
	Taken t;
	uint live, reads;
	int n, m, r, s, two, was[3];

	to = i->to;
	a = i->arg[0];
	b = i->arg[1];
	if (rtype(a) == RCon) {
		a = i->arg[1];
		b = i->arg[0];
	}
	two = rtype(b) == RCon
	   && (fn->con[b.val].bits.i >> 16 & 0xFFFF) == 0;
	al = (Word){a, 0};
	ah = (Word){a, 1};
	bl = (Word){b, 0};
	bh = (Word){b, 1};
	live = g_live & ~pairbits(to, 3);
	reads = pairbits(a, 3) | pairbits(b, 3);
	t.n = 0;
	for (r = RAX; r <= RDX; r += RDX-RAX)
		if (live & GPRBIT(r)) {
			fprintf(f, "\tpush %s\n", rname[r]);
			t.reg[t.n] = r;
			t.saved[t.n++] = 1;
		}

	if (two && i8086_mulsteps(fn->con[b.val].bits.i, 2)) {
		mulsteps(to, a, fn->con[b.val].bits.i, live, &t, f, fn);
		giveback(&t, f);
		return;
	}
	v[0] = &al;
	v[1] = &bl;
	v[2] = &bh;
	for (n = 0; n < 3; n++) {
		was[n] = r = wordreg(v[n]->r, v[n]->hi);
		if (r != RAX && r != RDX)
			continue;
		for (m = 0; m < n; m++)
			if (was[m] == r)
				break;
		if (m < n) {
			*v[n] = *v[m];
			continue;
		}
		s = take(&t, regs, 4, live, reads, f);
		reads |= GPRBIT(s);
		fprintf(f, "\tmov %s, %s\n", rname[s], rname[r]);
		*v[n] = (Word){TMP(s), 0};
	}

	mulword(ah, bl, fn, f);
	reads = 0;
	for (n = 0; n < 3; n++)
		if ((r = wordreg(v[n]->r, v[n]->hi)) != -1)
			reads |= GPRBIT(r);
	s = take(&t, regs, 4, live, reads, f);
	fprintf(f, "\tmov %s, ax\n", rname[s]);
	if (!two) {
		mulword(al, bh, fn, f);
		fprintf(f, "\tadd %s, ax\n", rname[s]);
	}
	mulword(al, bl, fn, f);
	fprintf(f, "\tadd dx, %s\n", rname[s]);
	movpair(to, PAIR(RAX, RDX), fn, f);
	giveback(&t, f);
}

/* The 32-bit product of two words: one mul.  The result may be a slot as well
 * as a pair, and with QBE_NOPAIR is always one. */
static void
mulwords(Ins *i, Fn *fn, FILE *f)
{
	Taken t;
	uint live;
	int r;

	live = g_live & ~pairbits(i->to, 3);
	t.n = 0;
	for (r = RAX; r <= RDX; r += RDX-RAX)
		if (live & GPRBIT(r)) {
			fprintf(f, "\tpush %s\n", rname[r]);
			t.reg[t.n] = r;
			t.saved[t.n++] = 1;
		}
	mulword((Word){i->arg[0], 0}, (Word){i->arg[1], 0}, fn, f);
	movpair(i->to, PAIR(RAX, RDX), fn, f);
	giveback(&t, f);
}

/* The operations are emitted here with no pair among the operands too: a word
 * at a time through one free register, where the handlers in emitins() take
 * AX and DX and push what they hold.  Those are left with the operands
 * i8086_pairop() refuses, a 16-bit register's among them, and with
 * QBE_NOPAIR.
 *
 * Returns 0 for what other handlers emit, pairs and all: a comparison
 * (emitcmp()), and an access of 8 or 16 bits through a pointer in a pair
 * (farload() and farstore()). */
static int
emitpair(Ins *i, Fn *fn, FILE *f)
{
	Ref r0, r1;
	const char *lo;
	int hi, s, saved;

	r0 = i->arg[0];
	r1 = i->arg[1];
	switch (i->op) {
	case Oswap:
		if (!haspair(i, fn))
			return 0;
		if (!ispair(r0)) {
			r0 = i->arg[1];
			r1 = i->arg[0];
		}
		for (hi = 0; hi < 2; hi++) {
			fprintf(f, "\txchg %s, ", rname[pairreg(r0, hi)]);
			cmpword(r1, hi, fn, f);
			fputc('\n', f);
		}
		return 1;
	case Ocopy:
	case Ocast:
		if (rtype(r0) == RTmp)
			r0 = PAIR(RAX, RDX);	/* a call's result */
		movpair(i->to, r0, fn, f);
		return 1;
	case Oload:
		if (rtype(r0) == RSlot && rsval(r0) < fn->arg_slot_top)
			movpair(i->to, r0, fn, f);
		else
			loadpair(i->to, r0, rtype(r0) == RSlot
				&& i8086_fardata(), fn, f);
		return 1;
	case Ostorel:
	case Ostores:
		if (rtype(r1) == RSlot && rsval(r1) < fn->arg_slot_top)
			movpair(r1, r0, fn, f);
		else
			storepair(r0, r1, rtype(r1) == RSlot
				&& i8086_fardata(), fn, f);
		return 1;
	case Oloadfl:
	case Oloadfs:
		loadpair(i->to, r0, 1, fn, f);
		return 1;
	case Ostorefl:
	case Ostorefs:
		storepair(r0, r1, 1, fn, f);
		return 1;
	case Oadd:
	case Osub:
	case Oaddfo:
	case Osubfo:
	case Oand:
	case Oor:
	case Oxor:
		binpair(i, fn, f);
		return 1;
	case Oextsw:
	case Oextuw:
		extpair(i, fn, f);
		return 1;
	case Oshl:
	case Oshr:
	case Osar:
		shiftpair(i, fn, f);
		return 1;
	case Omul:
		mulpair(i, fn, f);
		return 1;
	case Omulwl:
		mulwords(i, fn, f);
		return 1;
	case Oaddr:
		saved = 0;
		s = wordreg(i->to, 0);
		if (s == -1)
			s = far_scratch(anyreg, 6, g_live, 0, &saved, f);
		lo = rname[s];
		fprintf(f, "\tlea %s, ", lo);
		emit_memref(r0, fn, f);
		fputc('\n', f);
		if (rtype(r0) == RSlot && rsval(r0) >= 0
		 && rsval(r0) < fn->nsalign4 && fn->salign4
		 && fn->salign4[rsval(r0)]) {
			/* A fast-alloc of 4 bytes or more: its address may
			 * be used as a tagged pointer (MicroPython's
			 * mp_obj_t), so its low 2 bits are clear.  BP is only
			 * 2-byte aligned; isel reserved 2 bytes more.  BP is
			 * fixed in the call, so every address of the slot
			 * agrees. */
			fprintf(f, "\tadd %s, 3\n", lo);
			fprintf(f, "\tand %s, 0xFFFC\n", lo);
		}
		if (!ispair(i->to)) {
			fprintf(f, "\tmov ");
			cmpword(i->to, 0, fn, f);
			fprintf(f, ", %s\n", lo);
		}
		restore_reg(s, saved, f);
		/* the address of a stack slot, which is in SS */
		fprintf(f, "\tmov ");
		cmpword(i->to, 1, fn, f);
		fprintf(f, ", %s\n", i8086_fardata() ? "ss" : "0");
		return 1;
	case Ofarseg:
	case Ofaroff:
		if (!haspair(i, fn))
			return 0;
		hi = i->op == Ofarseg;
		if (rtype(i->to) == RSlot
		 || (int)i->to.val != pairreg(r0, hi)) {
			fprintf(f, "\tmov ");
			cmpword(i->to, 0, fn, f);
			fprintf(f, ", %s\n", rname[pairreg(r0, hi)]);
		}
		return 1;
	}
	return 0;
}

static void
emitins(Ins *i, Fn *fn, FILE *f)
{
	int o, rd[2];
	char *fmt;
	Ref r0, r1;
	char *shiftop;

	inslbl++;

	if (emitstep(i, inslbl, fn, f))
		return;
	if (i8086_pairon() && i8086_pairop(i, fn, rd) && emitpair(i, fn, f))
		return;

	if (i->op == Oswap) {
		emitswap(i, fn, f);
		return;
	}

	/* Handle inline assembly */
	if (i->op == Oasm) {
		int idx = rsval(i->arg[0]);
		if (idx >= 0 && idx < fn->nasmstr && fn->asmstr[idx]) {
			/* Emit the raw assembly code */
			/* Handle escape sequences in the string */
			char *s = fn->asmstr[idx];
			while (*s) {
				if (*s == '\\' && *(s+1) == 'n') {
					fputc('\n', f);
					s += 2;
				} else if (*s == '\\' && *(s+1) == 't') {
					fputc('\t', f);
					s += 2;
				} else if (*s == '%' && *(s+1) == '%') {
					/* %% in GCC asm becomes single % */
					fputc('%', f);
					s += 2;
				} else if (*s == '%' && is_asm_name(s[1])) {
					/* `%name`: a minic extended-asm operand bound to a
					 * local (asmvol() kept its slot in memory).  Resolve
					 * to the slot's frame address [bp±N].  A name that
					 * matches no slot-resident temp (e.g. a gas `%reg`
					 * left after %% handling) is emitted verbatim. */
					char nm[128], *e = nm;
					int t, off, matched = 0;
					s++;
					while (is_asm_name(*s) && e < &nm[(int)sizeof nm - 1])
						*e++ = *s++;
					*e = 0;
					for (t=Tmp0; t<fn->ntmp; t++)
						if (fn->tmp[t].slot >= 0
						 && fn->tmp[t].name[0]
						 && strcmp(fn->tmp[t].name, nm) == 0) {
							off = (int)slot(SLOT(fn->tmp[t].slot), fn);
							fprintf(f, "[bp%+d]", off);
							matched = 1;
							break;
						}
					if (!matched)
						fprintf(f, "%%%s", nm);
				} else {
					fputc(*s, f);
					s++;
				}
			}
			fputc('\n', f);
		}
		return;
	}

	/* A copy with no destination is an isel-inserted register-liveness
	 * marker (selshift's CX clobber pin, same shape as amd64) — not a
	 * real move.  Emit nothing. */
	if (i->op == Ocopy && req(i->to, R))
		return;

	/* Special handling for shift operations.  8086 supports only
	 *   shl/shr/sar reg, 1
	 *   shl/shr/sar reg, cl
	 * The `reg, imm8` form was added on the 186.  Counts other than 1
	 * have to come through CL.  Kl (32-bit) shifts fall through to the
	 * Kl-special handler below, which emits the proper rcr/rcl pair. */
	if ((i->op == Oshl || i->op == Oshr || i->op == Osar) && i->cls != Kl) {
		int64_t imm_cnt = -1;  /* >=0 means "use this immediate" */
		shiftop = (i->op == Oshl) ? "shl" :
		          (i->op == Oshr) ? "shr" : "sar";
		r0 = i->arg[0]; /* value to shift */
		r1 = i->arg[1]; /* shift count */

		if (rtype(r1) == RCon)
			imm_cnt = fn->con[r1.val].bits.i;

		/* Move an RTmp value to destination if needed.  This must
		 * happen before any CX/CL load, because when dst==CX the
		 * dst-mov would otherwise clobber the loaded count.  A
		 * non-RTmp value (RCon / RSlot) is NOT in any register, so it
		 * is loaded into the destination later, after the count is
		 * secured (see emit_shift_val), via need_val_load. */
		if (rtype(i->to) == RTmp && r0.val != i->to.val && rtype(r0) == RTmp) {
			fprintf(f, "\tmov %s, %s\n", rname[i->to.val], rname[r0.val]);
			r0 = i->to;
		}
		/* True when the value operand still needs materializing into
		 * the destination register (it is a constant or slot, not an
		 * already-placed RTmp).  Without this the shift ran on whatever
		 * the destination happened to hold — e.g. `1 << count` shifted
		 * the count by itself, and `1 << 0` (count divisible by the ATB
		 * stride in gc_alloc) produced 0, silently dropping the mark. */
		int saved;
		int need_val_load = (rtype(r0) == RCon || rtype(r0) == RSlot);

		/* Pick the destination register name we'll print in `shl/shr/sar`. */
		const char *dstname =
		    (rtype(r0) == RTmp)        ? rname[r0.val] :
		    (rtype(i->to) == RTmp)     ? rname[i->to.val] : "?";
		int dst_is_cx = (rtype(i->to) == RTmp && i->to.val == RCX) ||
		                (rtype(r0)    == RTmp && r0.val    == RCX);

		if (imm_cnt == 1) {
			if (need_val_load) emit_shift_val(dstname, r0, fn, f);
			fprintf(f, "\t%s %s, 1\n", shiftop, dstname);
		} else if (imm_cnt == 0) {
			/* Count 0: result is the value unchanged; just ensure
			 * the value is in the destination. */
			if (need_val_load) emit_shift_val(dstname, r0, fn, f);
		} else if (imm_cnt > 1 && imm_cnt <= 8) {
			/* Small immediate count: unroll into repeated
			 * `shl dst, 1`.  This avoids touching CX/CL entirely,
			 * which is critical because the i8086 backend doesn't
			 * tell rega that shifts clobber CL — without unrolling,
			 * `mov cl, imm` would corrupt any live Kw value rega
			 * happened to keep in CX across the shift. */
			int64_t k;
			if (need_val_load) emit_shift_val(dstname, r0, fn, f);
			for (k = 0; k < imm_cnt; k++)
				fprintf(f, "\t%s %s, 1\n", shiftop, dstname);
		} else if (imm_cnt > 8) {
			/* Large immediate count: must use CL.  Save CX around
			 * the shift so any unrelated live value in CX is
			 * preserved.  When dst is CX itself, the value being
			 * shifted IS what's pushed/popped, so we need a
			 * different scratch — route via BX. */
			if (dst_is_cx) {
				saved = save_reg(RBX, f);
				if (need_val_load) emit_shift_val("bx", r0, fn, f);
				else fprintf(f, "\tmov bx, %s\n", dstname);
				fprintf(f, "\tmov cl, %"PRIi64"\n", imm_cnt);
				fprintf(f, "\t%s bx, cl\n", shiftop);
				fprintf(f, "\tmov %s, bx\n", dstname);
				restore_reg(RBX, saved, f);
			} else {
				saved = save_reg(RCX, f);
				fprintf(f, "\tmov cl, %"PRIi64"\n", imm_cnt);
				if (need_val_load) emit_shift_val(dstname, r0, fn, f);
				fprintf(f, "\t%s %s, cl\n", shiftop, dstname);
				restore_reg(RCX, saved, f);
			}
		} else {
			/* Non-immediate count: must come through CL.  Save CX
			 * around the shift to preserve any unrelated live value
			 * (and use BX as scratch when dst==CX).  The value is
			 * materialized AFTER the count is loaded into CX, so a
			 * count register that aliases the destination is read
			 * before the value overwrites it. */
			if (dst_is_cx) {
				saved = save_reg(RBX, f);
				/* When the value is an RTmp it lives in CX (the
				 * dst); save it to BX before the count overwrites
				 * CX.  When it is a constant/slot it is not in a
				 * register, so load the count into CX first, then
				 * materialize the value into BX. */
				if (!need_val_load)
					fprintf(f, "\tmov bx, %s\n", dstname);
				if (rtype(r1) == RTmp && r1.val != RCX)
					fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
				else if (rtype(r1) == RSlot)
					fprintf(f, "\tmov cx, [bp%+ld]\n",
						(long)slot(r1, fn));
				if (need_val_load) emit_shift_val("bx", r0, fn, f);
				fprintf(f, "\t%s bx, cl\n", shiftop);
				fprintf(f, "\tmov %s, bx\n", dstname);
				restore_reg(RBX, saved, f);
			} else {
				saved = save_reg(RCX, f);
				if (rtype(r1) == RTmp && r1.val != RCX)
					fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
				else if (rtype(r1) == RSlot)
					fprintf(f, "\tmov cx, [bp%+ld]\n",
						(long)slot(r1, fn));
				if (need_val_load) emit_shift_val(dstname, r0, fn, f);
				fprintf(f, "\t%s %s, cl\n", shiftop, dstname);
				restore_reg(RCX, saved, f);
			}
		}
		return;
	}

	/* Oaddr Kl with slot dest: lea computes a 16-bit offset, but the
	 * destination is a 32-bit slot.  Stage through AX, write low half
	 * into slot, and the segment into the high half:
	 *   - near-data models (tiny/small/medium): zero (DS- and SS-relative
	 *     offsets carry an implicit segment, the far value isn't really
	 *     used as a far pointer);
	 *   - far-data models (compact/large/huge): SS, because the address
	 *     is necessarily of a stack slot (which is SS-relative) and the
	 *     language-level `&local` operator now yields a far pointer that
	 *     dereferences must honour. */
	if (i->op == Oaddr && i->cls == Kl && rtype(i->to) == RSlot) {
		Ref dst = i->to;
		int save_ax;
		int dst_lo = (int)slot(dst, fn);
		int far_data = (T.memmodel == Mcompact ||
		                T.memmodel == Mlarge ||
		                T.memmodel == Mhuge);
		save_ax = save_reg(RAX, f);
		fprintf(f, "\tlea ax, ");
		emit_memref(i->arg[0], fn, f);
		fputc('\n', f);
		/* Round a >=4-byte fast-alloc address up to a 4-byte boundary so
		 * its low 2 bits are clear — required when the address is used as
		 * a tagged pointer (MicroPython mp_obj_t).  BP is only 2-byte
		 * aligned, so the bare lea offset can land at &3==2.  The slot was
		 * reserved with 2 bytes of headroom in isel.  Rounding is
		 * deterministic (BP fixed within the call), so every
		 * materialisation of this address agrees. */
		if (rtype(i->arg[0]) == RSlot) {
			int sa = rsval(i->arg[0]);
			if (sa >= 0 && sa < fn->nsalign4 && fn->salign4
			    && fn->salign4[sa]) {
				fprintf(f, "\tadd ax, 3\n");
				fprintf(f, "\tand ax, 0xFFFC\n");
			}
		}
		fprintf(f, "\tmov word [bp%+d], ax\n", dst_lo);
		if (far_data) {
			fprintf(f, "\tmov ax, ss\n");
			fprintf(f, "\tmov word [bp%+d], ax\n", dst_lo + 2);
		} else {
			fprintf(f, "\tmov word [bp%+d], 0\n", dst_lo + 2);
		}
		restore_reg(RAX, save_ax, f);
		return;
	}

	/* Oaddr of a >=4-byte fast-alloc whose address materialises into a
	 * register (near pointer: medium model, or a far address narrowed back
	 * to Kw because it feeds a near deref).  Same 4-byte rounding as the
	 * Kl->slot case above so a self-deref and an escaped tagged pointer to
	 * the SAME slot address agree.  Falls through to the generic
	 * `lea %=, %M0` template when the slot is not align-flagged. */
	if (i->op == Oaddr && rtype(i->to) == RTmp && isreg(i->to)
	    && rtype(i->arg[0]) == RSlot) {
		int sa = rsval(i->arg[0]);
		if (sa >= 0 && sa < fn->nsalign4 && fn->salign4
		    && fn->salign4[sa]) {
			const char *dr = rname[i->to.val];
			fprintf(f, "\tlea %s, ", dr);
			emit_memref(i->arg[0], fn, f);
			fputc('\n', f);
			fprintf(f, "\tadd %s, 3\n", dr);
			fprintf(f, "\tand %s, 0xFFFC\n", dr);
			return;
		}
	}

	/* Ocopy Kw with an immediate source into a memory (slot) destination.
	 * The generic `mov %=, %0` template emits `mov [bp-N], <imm>` with no
	 * size qualifier; for a relocatable address (`mov [bp-N], _sym+off`,
	 * from a `=w add $sym, off` folded to a copy) or a bare integer, NASM
	 * can't size the operand and the OBJ writer rejects the relocation
	 * ("OBJ format can only handle 16- or 32-bit relocations").  A memory
	 * destination needs an explicit `word`; a register dest does not.  No
	 * scratch register is touched, so rega's allocation is unaffected. */
	if (i->op == Ocopy && i->cls == Kw
	    && rtype(i->to) == RSlot && rtype(i->arg[0]) == RCon) {
		Con *pc = &fn->con[i->arg[0].val];
		fprintf(f, "\tmov word [bp%+ld], ", (long)slot(i->to, fn));
		if (pc->type == CAddr)
			emitaddr(pc, f);
		else
			fprintf(f, "%"PRIi64, (int64_t)(int16_t)pc->bits.i);
		fputc('\n', f);
		return;
	}

	if (INRANGE(i->op, Ocmpw, Ocmpw1) || INRANGE(i->op, Ocmpl, Ocmpl1)) {
		emitcmp(i, inslbl, g_ne, fn, f);
		return;
	}

	/* Special handling for 32-bit (Kl) operations on 16-bit hardware.
	 * Ostorel reaches here even though its result class is Kw (void) —
	 * the data IS 32-bit, so we need the multi-word path.
	 *
	 * Oaddr is excluded: the address-of (lea) of a fast-local slot is
	 * a 16-bit offset (high half is implicitly 0 for DS-relative
	 * pointers in small/medium model).  Let it fall through to the
	 * format-string `lea %=, %M0` template — rega allocates a single
	 * register and the omap entry is `Ki` (matches both Kw and Kl). */
	/* Single-precision soft-float (Ks) values are 32-bit bit patterns
	 * carried exactly like Kl (slot-resident DX:AX pairs), so their
	 * load / copy / store reuse the Kl 32-bit move handlers below
	 * (Ostores shares the Ostorel case).  Their arithmetic, comparison,
	 * and conversion are lowered to _sf_* helper calls further down
	 * ([[softfloat-spike]]). */
	if ((i->cls == Kl && i->op != Oaddr && i->op != Oloadfl
	     && i->op != Ostosi && i->op != Ostoui) || i->op == Ostorel
	    || i->op == Ovargp
	    || (i->cls == Ks && (i->op == Oload || i->op == Ocopy))
	    || i->op == Ostores) {
		/*
		 * 32-bit operations on 16-bit x86 require multi-instruction sequences.
		 * 32-bit values are stored as two consecutive 16-bit words in memory
		 * (low word first, little-endian).
		 *
		 * For operations, we use register pairs:
		 * - DX:AX for the result (high:low)
		 * - Memory operands for source/destination
		 */
		r0 = i->arg[0];
		r1 = i->arg[1];

		if ((i->op == Oadd || i->op == Osub || i->op == Oaddfo
		  || i->op == Osubfo) && emitinplace(i, fn, f))
			return;
		switch (i->op) {
		case Oadd:
			/*
			 * 32-bit addition: dest = src0 + src1
			 * add low words, then adc high words
			 *
			 * AX/DX are used as scratch unconditionally.  rega doesn't
			 * model the implicit DX:AX clobber, so preserve whichever
			 * isn't the destination — same pattern as Ostorel/Ocopy Kl.
			 */
			{
			int dst_in_ax = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx = (rtype(i->to) == RTmp && i->to.val == RDX);
			int save_ax = !dst_in_ax && islive(RAX);
			int save_dx = !dst_in_dx && islive(RDX);
			ArgStage r1s = kl_stage_arg(r1, r0, i->to, f);
			if (save_ax) fprintf(f, "\tpush ax\n");
			if (save_dx) fprintf(f, "\tpush dx\n");

			/* Load src0 low word to AX */
			if (rtype(r0) == RSlot) {
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
				fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
			} else if (rtype(r0) == RCon) {
				load32_axdx_con(&fn->con[r0.val], f);
			} else if (rtype(r0) == RTmp) {
				/* Register - assume it's actually a slot reference */
				{ if (strcmp(rname[r0.val], "ax") != 0) fprintf(f, "\tmov ax, %s\n", rname[r0.val]); }
				fprintf(f, "\txor dx, dx\n");  /* Extend to 32-bit */
			}

			/* Add src1 */
			if (rtype(r1) == RSlot) {
				fprintf(f, "\tadd ax, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tadc dx, word [bp%+ld]\n", (long)slot(r1, fn) + 2);
			} else if (rtype(r1) == RCon) {
				Con *pc = &fn->con[r1.val];
				if (pc->type == CAddr) {
					/* `add ax, sym+addend` carries an OFFSET fixup;
					 * `adc dx, seg sym` carries a BASE-SEGMENT fixup
					 * — both resolved by omf_link at MZ assembly. */
					fprintf(f, "\tadd ax, ");
					emitaddr(pc, f);
					fputc('\n', f);
					fprintf(f, "\tadc dx, seg ");
					fputs(T.assym, f);
					fputs(str(pc->sym.id), f);
					fputc('\n', f);
				} else {
					int64_t val = pc->bits.i;
					fprintf(f, "\tadd ax, %d\n", (int)(val & 0xFFFF));
					fprintf(f, "\tadc dx, %d\n", (int)((val >> 16) & 0xFFFF));
				}
			} else if (rtype(r1) == RTmp) {
				const char *r1n = r1s.scratch_reg ? r1s.scratch_reg : rname[r1.val];
				fprintf(f, "\tadd ax, %s\n", r1n);
				fprintf(f, "\tadc dx, 0\n");
			}

			/* Store result to destination */
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				/* For register destination, we can only store low word.
				 * If dst is DX, copy AX (the low word) into DX before
				 * the pop dx restores DX's prior value. */
				if (dst_in_dx) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			if (save_dx) fprintf(f, "\tpop dx\n");
			if (save_ax) fprintf(f, "\tpop ax\n");
			kl_unstage_arg(r1s, f);
			}
			return;

		case Osub:
			/*
			 * 32-bit subtraction: dest = src0 - src1
			 * sub low words, then sbb high words.
			 * Preserve AX/DX across the op (rega doesn't see the implicit
			 * scratch — same shape as Oadd Kl).
			 */
			{
			int dst_in_dx_sub = (rtype(i->to) == RTmp && i->to.val == RDX);
			ArgStage r1s = kl_stage_arg(r1, r0, i->to, f);
			AxDxSave s_sub = kl_save_axdx(i->to, f);

			/* Load src0 to DX:AX */
			if (rtype(r0) == RSlot) {
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
				fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
			} else if (rtype(r0) == RCon) {
				load32_axdx_con(&fn->con[r0.val], f);
			} else if (rtype(r0) == RTmp) {
				{ if (strcmp(rname[r0.val], "ax") != 0) fprintf(f, "\tmov ax, %s\n", rname[r0.val]); }
				fprintf(f, "\txor dx, dx\n");
			}

			/* Subtract src1 */
			if (rtype(r1) == RSlot) {
				fprintf(f, "\tsub ax, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tsbb dx, word [bp%+ld]\n", (long)slot(r1, fn) + 2);
			} else if (rtype(r1) == RCon) {
				Con *pc = &fn->con[r1.val];
				if (pc->type == CAddr) {
					fprintf(f, "\tsub ax, ");
					emitaddr(pc, f);
					fputc('\n', f);
					fprintf(f, "\tsbb dx, seg ");
					fputs(T.assym, f);
					fputs(str(pc->sym.id), f);
					fputc('\n', f);
				} else {
					int64_t val = pc->bits.i;
					fprintf(f, "\tsub ax, %d\n", (int)(val & 0xFFFF));
					fprintf(f, "\tsbb dx, %d\n", (int)((val >> 16) & 0xFFFF));
				}
			} else if (rtype(r1) == RTmp) {
				const char *r1n = r1s.scratch_reg ? r1s.scratch_reg : rname[r1.val];
				fprintf(f, "\tsub ax, %s\n", r1n);
				fprintf(f, "\tsbb dx, 0\n");
			}

			/* Store result */
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				/* dst is a register: it gets the low word (AX).  If dst
				 * is DX, the value lives in AX right now — move before
				 * the pop dx (which would otherwise clobber it).  We
				 * skipped pushing DX in that case, so this is just the
				 * final landing of the result. */
				if (dst_in_dx_sub) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_sub, f);
			kl_unstage_arg(r1s, f);
			}
			return;

		case Oaddfo:
		case Osubfo:
			/*
			 * Far-pointer OFFSET add/sub: result = far_ptr ± offset,
			 * with the 16-bit OFFSET word wrapping and the SEGMENT word
			 * preserved (NO adc/sbb into the segment).  On 8086
			 * compact/large a far pointer's segment is fixed per object
			 * (objects <= 64 KB) and arithmetic stays in-segment, so
			 * adding only arg1's low 16 bits to the offset is the correct
			 * lowering — and is correct for BOTH a true large offset
			 * (>= 0x8000, e.g. gc_alloc's start_block*16 on a >32 KB heap)
			 * AND a 16-bit-wrapped "negative" size_t delta (off + 0xFFFF
			 * -> off-1), which a flat 32-bit add of a sign- or
			 * zero-extended index gets wrong in opposite directions.
			 * See [[project-far-ptr-unsigned-index-bug]].
			 *
			 * arg1's HIGH word is deliberately ignored: that is exactly
			 * the part that would (wrongly) carry into the segment.  AX/DX
			 * are scratch (rega doesn't model the clobber, so bracket with
			 * kl_save_axdx); stage an AX/DX-resident RTmp arg1 like Osub.
			 */
			{
			const char *fopc = (i->op == Oaddfo) ? "add" : "sub";
			int dst_in_dx_fo = (rtype(i->to) == RTmp && i->to.val == RDX);
			ArgStage r1s = kl_stage_arg(r1, r0, i->to, f);
			AxDxSave s_fo = kl_save_axdx(i->to, f);

			/* Load the far pointer (arg0) into DX:AX (DX=segment, AX=offset). */
			if (rtype(r0) == RSlot) {
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
				fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
			} else if (rtype(r0) == RCon) {
				load32_axdx_con(&fn->con[r0.val], f);
			} else if (rtype(r0) == RTmp) {
				if (strcmp(rname[r0.val], "ax") != 0) fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
				fprintf(f, "\txor dx, dx\n");
			}

			/* Add/subtract ONLY arg1's low word to/from AX (the offset);
			 * leave DX (the segment) untouched — no adc/sbb. */
			if (rtype(r1) == RSlot) {
				fprintf(f, "\t%s ax, word [bp%+ld]\n", fopc, (long)slot(r1, fn));
			} else if (rtype(r1) == RCon) {
				Con *pc = &fn->con[r1.val];
				if (pc->type == CAddr)
					die("i8086: addfo/subfo offset is an address — far-pointer index must be a plain integer");
				fprintf(f, "\t%s ax, %d\n", fopc, (int)(pc->bits.i & 0xFFFF));
			} else if (rtype(r1) == RTmp) {
				const char *r1n = r1s.scratch_reg ? r1s.scratch_reg : rname[r1.val];
				fprintf(f, "\t%s ax, %s\n", fopc, r1n);
			}

			/* Store result DX:AX (segment word unchanged). */
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_fo)
					fprintf(f, "\tmov dx, ax\n");
				else if (strcmp(rname[i->to.val], "ax") != 0)
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
			}

			kl_restore_axdx(s_fo, f);
			kl_unstage_arg(r1s, f);
			}
			return;

		case Omulwl:
			mulwords(i, fn, f);
			return;

		case Omul:
			/*
			 * 32-bit multiplication: dest = src0 * src1 (low 32 bits).
			 * Proper 32x32->32 via three 16x16 unsigned partials (see
			 * klmul_movax/klmul_byword).  CAddr is rejected: multiplying
			 * a pointer is C-illegal, so it's unreachable from realistic
			 * frontend output, and bits.i for a CAddr is only the addend
			 * (segment lives in the relocation) — die() makes any such
			 * bug loud rather than silently dropping the segment word.
			 * mul writes DX:AX, and we use CX (plus BX for a const
			 * multiplier) as scratch; rega models none of these, so
			 * preserve AX/DX (kl_save_axdx) and push/pop CX (+BX).
			 * A constant whose high word is 0 (an element's size)
			 * has no a_lo*b_hi, so two multiplies do.
			 */
			{
			int dst_in_dx_mul = (rtype(i->to) == RTmp && i->to.val == RDX);
			int save_cx, save_bx;
			uint32_t k;
			AxDxSave s_mul;

			if ((rtype(r0) == RCon && fn->con[r0.val].type == CAddr)
			 || (rtype(r1) == RCon && fn->con[r1.val].type == CAddr))
				die("i8086: Omul Kl with CAddr arg — pointer multiplication is not a valid C operation");

			if (rtype(r0) == RCon) {
				r0 = i->arg[1];
				r1 = i->arg[0];
			}
			k = rtype(r1) == RCon ? fn->con[r1.val].bits.i : 0;
			s_mul = kl_save_axdx(i->to, f);
			save_cx = save_reg(RCX, f);
			save_bx = rtype(r1) == RCon && save_reg(RBX, f);

			/* cx = (a_lo*b_hi + a_hi*b_lo) low 16 — the high cross sum */
			if (rtype(r1) != RCon || k >> 16) {
				if (rtype(r1) == RCon)
					fprintf(f, "\tmov bx, %d\n", (int)(k >> 16));
				klmul_movax(r0, 0, fn, f);   /* ax = a_lo */
				klmul_byword(r1, 1, fn, f);  /* dx:ax = a_lo*b_hi */
				fprintf(f, "\tmov cx, ax\n");
			}
			if (rtype(r1) == RCon)
				fprintf(f, "\tmov bx, %d\n", (int)(k & 0xFFFF));
			klmul_movax(r0, 1, fn, f);   /* ax = a_hi */
			klmul_byword(r1, 0, fn, f);  /* dx:ax = a_hi*b_lo */
			fprintf(f, "\t%s cx, ax\n",
				rtype(r1) != RCon || k >> 16 ? "add" : "mov");
			/* dx:ax = a_lo*b_lo (full low product) */
			klmul_movax(r0, 0, fn, f);
			klmul_byword(r1, 0, fn, f);
			fprintf(f, "\tadd dx, cx\n");  /* result high word */

			restore_reg(RBX, save_bx, f);
			restore_reg(RCX, save_cx, f);

			/* Store result DX:AX */
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_mul) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_mul, f);
			}
			return;

		case Oand:
			/*
			 * 32-bit bitwise AND: dest = src0 & src1.
			 * load32_dxax + the op use AX/DX as scratch; rega doesn't
			 * model that implicit clobber, so preserve the caller's
			 * AX/DX across the op — same bracketing as Oadd/Osub Kl
			 * ([[i8086-kl-add-sub-mul-r1-alias]]).  Without this, a
			 * live value rega parked in AX/DX (e.g. a loop-carried temp
			 * live across this OR-chain) is silently corrupted.  Slot
			 * operands are bp-relative, so the push/pop of AX/DX (which
			 * move SP, not BP) leaves their offsets valid.
			 */
			{
			int dst_in_dx_and = (rtype(i->to) == RTmp && i->to.val == RDX);
			AxDxSave s_and = kl_save_axdx(i->to, f);
			load32_dxax(r0, fn, f);

			if (rtype(r1) == RSlot) {
				fprintf(f, "\tand ax, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tand dx, word [bp%+ld]\n", (long)slot(r1, fn) + 2);
			} else if (rtype(r1) == RCon) {
				emit32_logop_axdx_con("and", &fn->con[r1.val], f);
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_and) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_and, f);
			}
			return;

		case Oor:
			/*
			 * 32-bit bitwise OR: dest = src0 | src1.  AX/DX-clobber
			 * preservation, same shape as Oand Kl above.
			 */
			{
			int dst_in_dx_or = (rtype(i->to) == RTmp && i->to.val == RDX);
			AxDxSave s_or = kl_save_axdx(i->to, f);
			load32_dxax(r0, fn, f);

			if (rtype(r1) == RSlot) {
				fprintf(f, "\tor ax, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tor dx, word [bp%+ld]\n", (long)slot(r1, fn) + 2);
			} else if (rtype(r1) == RCon) {
				emit32_logop_axdx_con("or", &fn->con[r1.val], f);
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_or) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_or, f);
			}
			return;

		case Oxor:
			/*
			 * 32-bit bitwise XOR: dest = src0 ^ src1.  AX/DX-clobber
			 * preservation, same shape as Oand Kl above.
			 */
			{
			int dst_in_dx_xor = (rtype(i->to) == RTmp && i->to.val == RDX);
			AxDxSave s_xor = kl_save_axdx(i->to, f);
			load32_dxax(r0, fn, f);

			if (rtype(r1) == RSlot) {
				fprintf(f, "\txor ax, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\txor dx, word [bp%+ld]\n", (long)slot(r1, fn) + 2);
			} else if (rtype(r1) == RCon) {
				emit32_logop_axdx_con("xor", &fn->con[r1.val], f);
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_xor) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_xor, f);
			}
			return;

		case Oshl:
			/*
			 * 32-bit left shift.  load32_dxax clobbers AX/DX; the
			 * loop body clobbers CX (loop counter).  rega doesn't
			 * model any of these implicit scratch uses, so wrap
			 * with AX/DX save bracket + push/pop cx — same shape
			 * as the Oadd/Osub/Omul Kl fix
			 * ([[i8086-kl-add-sub-mul-r1-alias]]) plus a CX layer.
			 *
			 * Extra wrinkle: r1 (shift count) is Kw, not Kl.  If
			 * r1 RTmp lives in AX/DX, capture it into CX BEFORE
			 * load32_dxax clobbers AX/DX.  If r1 lives in CX, the
			 * standard "mov cx, r1" is a no-op.
			 */
			{
			int dst_in_ax_shl = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx_shl = (rtype(i->to) == RTmp && i->to.val == RDX);
			int dst_in_cx_shl = (rtype(i->to) == RTmp && i->to.val == RCX);
			int save_cx = !dst_in_cx_shl && islive(RCX);
			int r1_in_axdx = (rtype(r1) == RTmp
			    && (r1.val == RAX || r1.val == RDX));

			if (save_cx) fprintf(f, "\tpush cx\n");
			if (r1_in_axdx)
				fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
			AxDxSave s_shl = kl_save_axdx(i->to, f);
			load32_dxax(r0, fn, f);

			if (rtype(r1) == RCon) {
				int shift = (int)fn->con[r1.val].bits.i;
				if (shift >= 16) {
					/* Shift by 16+: low word becomes 0, high = low << (n-16) */
					fprintf(f, "\tmov dx, ax\n");
					fprintf(f, "\txor ax, ax\n");
					emit_shift_imm("shl", "dx", shift - 16, f);
				} else if (shift > 0) {
					/* Use loop for shift */
					fprintf(f, "\tmov cx, %d\n", shift);
					fprintf(f, ".L_shl32_%u:\n", inslbl);
					fprintf(f, "\tshl ax, 1\n");
					fprintf(f, "\trcl dx, 1\n");
					fprintf(f, "\tloop .L_shl32_%u\n", inslbl);
				}
			} else {
				/* Variable shift count - use loop */
				if (rtype(r1) == RTmp) {
					if (!r1_in_axdx
					    && strcmp(rname[r1.val], "cx") != 0)
						fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
					/* r1 in AX/DX: already captured to CX above.
					 * r1 in CX: mov cx, cx no-op, skip. */
				} else if (rtype(r1) == RSlot)
					fprintf(f, "\tmov cx, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tjcxz .L_shl32_done_%u\n", inslbl);
				fprintf(f, ".L_shl32_%u:\n", inslbl);
				fprintf(f, "\tshl ax, 1\n");
				fprintf(f, "\trcl dx, 1\n");
				fprintf(f, "\tloop .L_shl32_%u\n", inslbl);
				fprintf(f, ".L_shl32_done_%u:\n", inslbl);
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				/* Move result low (AX) to dst BEFORE the pops
				 * restore the saved registers. */
				if (dst_in_dx_shl) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (!dst_in_ax_shl) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_shl, f);
			if (save_cx) fprintf(f, "\tpop cx\n");
			}
			return;

		case Oshr:
			/*
			 * 32-bit logical right shift (unsigned).  Same
			 * AX/DX/CX-clobber bracketing as Oshl.
			 */
			{
			int dst_in_ax_shr = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx_shr = (rtype(i->to) == RTmp && i->to.val == RDX);
			int dst_in_cx_shr = (rtype(i->to) == RTmp && i->to.val == RCX);
			int save_cx = !dst_in_cx_shr && islive(RCX);
			int r1_in_axdx = (rtype(r1) == RTmp
			    && (r1.val == RAX || r1.val == RDX));

			if (save_cx) fprintf(f, "\tpush cx\n");
			if (r1_in_axdx)
				fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
			AxDxSave s_shr = kl_save_axdx(i->to, f);
			load32_dxax(r0, fn, f);

			if (rtype(r1) == RCon) {
				int shift = (int)fn->con[r1.val].bits.i;
				if (shift >= 16) {
					/* Shift by 16+: high word becomes 0, low = high >> (n-16) */
					fprintf(f, "\tmov ax, dx\n");
					fprintf(f, "\txor dx, dx\n");
					emit_shift_imm("shr", "ax", shift - 16, f);
				} else if (shift > 0) {
					fprintf(f, "\tmov cx, %d\n", shift);
					fprintf(f, ".L_shr32_%u:\n", inslbl);
					fprintf(f, "\tshr dx, 1\n");
					fprintf(f, "\trcr ax, 1\n");
					fprintf(f, "\tloop .L_shr32_%u\n", inslbl);
				}
			} else {
				if (rtype(r1) == RTmp) {
					if (!r1_in_axdx
					    && strcmp(rname[r1.val], "cx") != 0)
						fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
				} else if (rtype(r1) == RSlot)
					fprintf(f, "\tmov cx, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tjcxz .L_shr32_done_%u\n", inslbl);
				fprintf(f, ".L_shr32_%u:\n", inslbl);
				fprintf(f, "\tshr dx, 1\n");
				fprintf(f, "\trcr ax, 1\n");
				fprintf(f, "\tloop .L_shr32_%u\n", inslbl);
				fprintf(f, ".L_shr32_done_%u:\n", inslbl);
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_shr) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (!dst_in_ax_shr) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_shr, f);
			if (save_cx) fprintf(f, "\tpop cx\n");
			}
			return;

		case Osar:
			/*
			 * 32-bit arithmetic right shift (signed).  Same
			 * AX/DX/CX-clobber bracketing as Oshl.
			 */
			{
			int dst_in_ax_sar = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx_sar = (rtype(i->to) == RTmp && i->to.val == RDX);
			int dst_in_cx_sar = (rtype(i->to) == RTmp && i->to.val == RCX);
			int save_cx = !dst_in_cx_sar && islive(RCX);
			int r1_in_axdx = (rtype(r1) == RTmp
			    && (r1.val == RAX || r1.val == RDX));

			if (save_cx) fprintf(f, "\tpush cx\n");
			if (r1_in_axdx)
				fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
			AxDxSave s_sar = kl_save_axdx(i->to, f);
			load32_dxax(r0, fn, f);

			if (rtype(r1) == RCon) {
				int shift = (int)fn->con[r1.val].bits.i;
				if (shift >= 16) {
					/* Shift by 16+: low = high >> (n-16), sign-extend.
					 * `mov ax, dx; cwd` puts sign(dx) into DX:AX so DX
					 * becomes the sign mask (-1 or 0).  8086-safe — vs
					 * the prior `sar dx, 15` which is 80186+. */
					fprintf(f, "\tmov ax, dx\n");
					fprintf(f, "\tcwd\n");
					emit_shift_imm("sar", "ax", shift - 16, f);
				} else if (shift > 0) {
					fprintf(f, "\tmov cx, %d\n", shift);
					fprintf(f, ".L_sar32_%u:\n", inslbl);
					fprintf(f, "\tsar dx, 1\n");
					fprintf(f, "\trcr ax, 1\n");
					fprintf(f, "\tloop .L_sar32_%u\n", inslbl);
				}
			} else {
				if (rtype(r1) == RTmp) {
					if (!r1_in_axdx
					    && strcmp(rname[r1.val], "cx") != 0)
						fprintf(f, "\tmov cx, %s\n", rname[r1.val]);
				} else if (rtype(r1) == RSlot)
					fprintf(f, "\tmov cx, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tjcxz .L_sar32_done_%u\n", inslbl);
				fprintf(f, ".L_sar32_%u:\n", inslbl);
				fprintf(f, "\tsar dx, 1\n");
				fprintf(f, "\trcr ax, 1\n");
				fprintf(f, "\tloop .L_sar32_%u\n", inslbl);
				fprintf(f, ".L_sar32_done_%u:\n", inslbl);
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_sar) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (!dst_in_ax_sar) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_sar, f);
			if (save_cx) fprintf(f, "\tpop cx\n");
			}
			return;

		case Ocast:
			/*
			 * Bitwise reinterpret with a 32-bit (Kl) result.  On i8086
			 * both Kl (long) and Ks (float) are 32 bits, so a float<->long
			 * `cast` (e.g. produced when load-forwarding folds a union
			 * pun) is just a 32-bit move — share the Ocopy path.  (A Ks
			 * result `cast` doesn't enter this Kl block; it is handled in
			 * the conversion switch below.)
			 */
		case Ocopy:
			/*
			 * 32-bit copy.
			 *
			 * The naive AX/DX scratch sequence (load value into DX:AX,
			 * then store) clobbers AX and DX, which rega doesn't know
			 * about because Ocopy's only declared operands are r0 and
			 * i->to.  In parallel-move blocks rega frequently emits a
			 * sequence like `R1 =w copy R<x>; ...; S<y> =l copy R3`
			 * — the second copy's scratch then wipes the first's
			 * destination, corrupting whatever value rega had placed
			 * in AX or DX before this op.
			 *
			 * Fast path for Con → Slot: `mov word [mem], imm16` doesn't
			 * need any register at all.
			 */
			if (rtype(r0) == RCon && rtype(i->to) == RSlot) {
				Con *pc = &fn->con[r0.val];
				if (pc->type == CAddr) {
					/* Far-symbol value: low half = offset (sym+addend),
					 * high half = seg sym.  Both relocations resolve
					 * via NASM's symbol/seg operators. */
					fprintf(f, "\tmov word [bp%+ld], ",
						(long)slot(i->to, fn));
					emitaddr(pc, f);
					fputc('\n', f);
					fprintf(f, "\tmov word [bp%+ld], seg ",
						(long)slot(i->to, fn) + 2);
					fputs(T.assym, f);
					fputs(str(pc->sym.id), f);
					fputc('\n', f);
				} else {
					int64_t val = pc->bits.i;
					fprintf(f, "\tmov word [bp%+ld], %d\n",
						(long)slot(i->to, fn), (int)(val & 0xFFFF));
					fprintf(f, "\tmov word [bp%+ld], %d\n",
						(long)slot(i->to, fn) + 2, (int)((val >> 16) & 0xFFFF));
				}
				return;
			}

			/* For every other shape we route through AX:DX.  Preserve
			 * whichever isn't already participating in the copy. */
			{
			int src_in_ax = (rtype(r0) == RTmp && r0.val == RAX);
			int src_in_dx = (rtype(r0) == RTmp && r0.val == RDX);
			int dst_in_ax = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx = (rtype(i->to) == RTmp && i->to.val == RDX);
			int save_ax = !src_in_ax && !dst_in_ax && islive(RAX);
			int save_dx = !src_in_dx && !dst_in_dx && islive(RDX);
			if (save_ax) fprintf(f, "\tpush ax\n");
			if (save_dx) fprintf(f, "\tpush dx\n");

			if (rtype(r0) == RSlot) {
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
				fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
			} else if (rtype(r0) == RCon) {
				load32_axdx_con(&fn->con[r0.val], f);
			} else if (rtype(r0) == RTmp) {
				/* RTmp source for a Kl Ocopy: rega doesn't pair Kl
				 * temps, so only the low word lives in a register.
				 * The previous `cwd` sign-extension was wrong for
				 * the canonical use case (staging a DX:AX call
				 * return into a slot — DX already holds the high
				 * word and cwd would overwrite it).  Preserve DX as
				 * the high half; for non-call sources DX is
				 * undefined but the high word of an unpaired Kl
				 * temp is undefined anyway. */
				{ if (strcmp(rname[r0.val], "ax") != 0) fprintf(f, "\tmov ax, %s\n", rname[r0.val]); }
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				{ if (strcmp(rname[i->to.val], "ax") != 0) fprintf(f, "\tmov %s, ax\n", rname[i->to.val]); }
			}

			if (save_dx) fprintf(f, "\tpop dx\n");
			if (save_ax) fprintf(f, "\tpop ax\n");
			}
			return;

		case Oload:
			/*
			 * 32-bit load from memory.  Uses AX:DX to stage the value;
			 * preserve them across so rega-allocated live tmps in AX/DX
			 * survive (they otherwise leak silently — the canonical Kl
			 * implicit-clobber bug).
			 *
			 * Phase B' fix: when r0 is RSlot, the slot HOLDS a
			 * pointer VALUE — same invariant as the Ostorel handler.
			 * Spill.c's force_kl_slot evicts every Kl temp to a slot
			 * AND its reload pass skips Kl temps entirely (see
			 * spill.c::reloads + the force_kl_slot guard), so any
			 * Oload Kl with arg[0]=RSlot in the emit stream is from
			 * the frontend and means "load through a pointer stored
			 * in this slot," NOT "reload a value from its spill
			 * slot."  Dereference via BX (and ES under far-data).
			 */
			{
			/* Elide a no-op self-copy: an incoming-Kl-param temp that
			 * selpar aliased to its own ABI slot (see i8086/abi.c)
			 * lowers to Oload Kl SLOT(s) <- SLOT(s) with s < 0 (the
			 * param region above BP, a direct-read slot).  Reading and
			 * writing the same memory is a no-op — emit nothing.  The
			 * s < 0 gate keeps this away from the spilled-Kl-ptr deref
			 * case (slot index >= arg_slot_top), which is NOT a no-op. */
			if (rtype(i->to) == RSlot && rtype(r0) == RSlot
			 && rsval(i->to) == rsval(r0) && rsval(r0) < 0)
				return;
			}
			{
			int dst_in_dx_ld = (rtype(i->to) == RTmp && i->to.val == RDX);
			int dst_in_bx_ld = (rtype(i->to) == RTmp && i->to.val == RBX);
			int addr_in_bx_ld =
			    (rtype(r0) == RTmp && r0.val == RBX) ||
			    (rtype(r0) == RMem && !req(fn->mem[r0.val].base, R)
			     && rtype(fn->mem[r0.val].base) == RTmp
			     && fn->mem[r0.val].base.val == RBX);
			/* Phase B' deref only when the slot is a spilled-tmp slot
			 * (slot index >= arg_slot_top OR < 0).  Slot index < 0 is
			 * a selpar incoming-param slot (above BP) — those are
			 * direct memory, not pointer-bearing.  Slot indices in
			 * [0, arg_slot_top) are selcall outgoing-arg slots — also
			 * direct memory.  Everything else (alloca-via-Oaddr-spill
			 * + spill.c-evicted Kl tmps) HOLDS a pointer.  Note that
			 * the only Oload Kl with RSlot from selpar uses Kl params
			 * (caller's Kl arg sitting in the param region) — those
			 * stay direct-read by the slot_index<0 gate. */
			int slot_src_ld = (rtype(r0) == RSlot);
			int slot_src_idx_ld = slot_src_ld ? rsval(r0) : 0;
			int slot_src_deref_ld = slot_src_ld
			                && slot_src_idx_ld >= 0
			                && slot_src_idx_ld >= fn->arg_slot_top;
			if (slot_src_deref_ld && i8086_fardata()) {
				farload(i->to, r0, 4, fn, f);
				return;
			}
			int needs_bx_ld = (rtype(r0) == RTmp || rtype(r0) == RMem
			                   || slot_src_deref_ld);
			/* BX is used as the address-staging scratch.  Save/restore
			 * unless the address IS in BX (we use it directly) or the
			 * destination is BX (we'll overwrite it anyway). */
			int save_bx_ld = needs_bx_ld && !addr_in_bx_ld && !dst_in_bx_ld
			    && islive(RBX);
			AxDxSave s_ld = kl_save_axdx(i->to, f);
			if (save_bx_ld) fprintf(f, "\tpush bx\n");

			/* Memory address is in arg[0] */
			if (rtype(r0) == RSlot) {
				if (slot_src_deref_ld) {
					/* Spilled-Kl-ptr slot: slot HOLDS a near
					 * pointer (farload() did the far ones). */
					fprintf(f, "\tmov bx, word [bp%+ld]\n", (long)slot(r0, fn));
					fprintf(f, "\tmov ax, word [bx]\n");
					fprintf(f, "\tmov dx, word [bx+2]\n");
				} else {
					/* ABI-direct slot (incoming Kl param or call-
					 * arg area): slot IS the source storage.  Read
					 * its 4 bytes directly. */
					fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
					fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
				}
			} else if (rtype(r0) == RTmp) {
				/* Load from address in register (split stack:
				 * register-held near addresses are stack-derived,
				 * so the deref takes an ss: override). */
				if (strcmp(rname[r0.val], "bx") != 0)
					fprintf(f, "\tmov bx, %s\n", rname[r0.val]);
				fprintf(f, "\tmov ax, word [%sbx]\n", near_seg(r0, fn));
				fprintf(f, "\tmov dx, word [%sbx+2]\n", near_seg(r0, fn));
			} else if (rtype(r0) == RMem) {
				/* Complex addressing mode */
				Mem *m = &fn->mem[r0.val];
				if (!req(m->base, R) && rtype(m->base) == RTmp) {
					if (strcmp(rname[m->base.val], "bx") != 0)
						fprintf(f, "\tmov bx, %s\n", rname[m->base.val]);
					if (m->offset.type == CBits) {
						fprintf(f, "\tmov ax, word [%sbx+%"PRIi64"]\n", near_seg(r0, fn), m->offset.bits.i);
						fprintf(f, "\tmov dx, word [%sbx+%"PRIi64"]\n", near_seg(r0, fn), m->offset.bits.i + 2);
					} else {
						fprintf(f, "\tmov ax, word [%sbx]\n", near_seg(r0, fn));
						fprintf(f, "\tmov dx, word [%sbx+2]\n", near_seg(r0, fn));
					}
				}
			} else if (rtype(r0) == RCon) {
				/* 32-bit load from a constant address.  For a symbol
				 * (CAddr) this is the canonical `loadl $glo` shape used
				 * by minic for global `long`s — emit direct memory
				 * reads.  For a numeric constant address, treat as an
				 * absolute address in the data segment. */
				Con *pc = &fn->con[r0.val];
				if (pc->type == CAddr) {
					fprintf(f, "\tmov ax, word [");
					emitaddr(pc, f);
					fprintf(f, "]\n");
					fprintf(f, "\tmov dx, word [");
					emitaddr(pc, f);
					fprintf(f, "+2]\n");
				} else {
					fprintf(f, "\tmov ax, word [%"PRIi64"]\n",
					        pc->bits.i);
					fprintf(f, "\tmov dx, word [%"PRIi64"]\n",
					        pc->bits.i + 2);
				}
			}

			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				if (dst_in_dx_ld) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (strcmp(rname[i->to.val], "ax") != 0) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			if (save_bx_ld) fprintf(f, "\tpop bx\n");
			kl_restore_axdx(s_ld, f);
			}
			return;

		case Ostores:   /* soft-float store: 32-bit, same as Ostorel */
		case Ostorel:
			/*
			 * 32-bit store to memory
			 * arg[0] = value to store, arg[1] = destination address
			 *
			 * 32-bit stores on the 8086 unavoidably go through AX:DX
			 * (the only word-pair the architecture supports for
			 * adjacent loads/stores).  rega does not model that AX/DX
			 * are clobbered by every multi-word op, so we preserve
			 * them around the sequence — same pattern as the `imul`
			 * workaround above.  Skip the save if the source already
			 * lives in AX or DX (it's being read, not corrupted).
			 *
			 * Phase B' fix: when r1 is RSlot, the slot HOLDS a
			 * pointer VALUE — per spill.c's force_kl_slot invariant,
			 * every Kl temp the spill pass evicts to a slot stores
			 * its computed value there (a 4-byte far pointer under
			 * compact/large/huge, a 2-byte near pointer under
			 * tiny/small/medium).  Load that pointer from the slot
			 * into BX (and ES under far-data) and dereference
			 * through [ES:BX] / [BX].  Previously the handler wrote
			 * AX:DX directly to [bp+slot(r1)], which only matches
			 * "slot IS storage" — never true after isel's Oaddr
			 * rewrite of alloca tmps.  Latent because QBE constant-
			 * folded realistic `*p = q` shapes; surfaced by Phase B's
			 * opaque `_qbe_huge_add` insertions.  See [[huge-phase-b
			 * -storel-gap]] and minic/dos/examples/phase_bprime_probe.c.
			 */
			{
			int src_in_ax = (rtype(r0) == RTmp && r0.val == RAX);
			int src_in_dx = (rtype(r0) == RTmp && r0.val == RDX);
			int src_in_bx = (rtype(r0) == RTmp && r0.val == RBX);
			int addr_in_bx =
			    (rtype(r1) == RTmp && r1.val == RBX) ||
			    (rtype(r1) == RMem && !req(fn->mem[r1.val].base, R)
			     && rtype(fn->mem[r1.val].base) == RTmp
			     && fn->mem[r1.val].base.val == RBX);
			/* Phase B' deref only when the slot is a spilled-tmp slot.
			 * ABI's selcall writes call args directly into slot indices
			 * [0, fn->arg_slot_top); those slots ARE the destination
			 * memory.  Everything else with an RSlot dest is a Kl tmp
			 * that spill.c evicted to a slot — its slot HOLDS a
			 * pointer.  See arg_slot_top in all.h for the layout. */
			int slot_dest = (rtype(r1) == RSlot);
			int slot_dest_idx = slot_dest ? rsval(r1) : 0;
			int slot_dest_deref = slot_dest
			                && slot_dest_idx >= 0
			                && slot_dest_idx >= fn->arg_slot_top;
			if (slot_dest_deref && i8086_fardata()) {
				farstore(r0, r1, 4, fn, f);
				return;
			}
			int needs_bx = (rtype(r1) == RTmp || rtype(r1) == RMem
			                || slot_dest_deref);
			int save_ax = !src_in_ax && islive(RAX);
			int save_dx = !src_in_dx && islive(RDX);
			/* BX is used as the destination-address scratch register; if
			 * rega placed any live tmp in BX (and r1's reg isn't BX
			 * itself), we must save/restore it.  Skip if the source IS
			 * in BX (then it's being read, not corrupted by us). */
			int save_bx = needs_bx && !addr_in_bx && !src_in_bx
			    && islive(RBX);
			if (save_ax) fprintf(f, "\tpush ax\n");
			if (save_dx) fprintf(f, "\tpush dx\n");
			if (save_bx) fprintf(f, "\tpush bx\n");

			if (slot_dest_deref) {
				/* Spilled-Kl-ptr slot dest, a near pointer
				 * (farstore() did the far ones): load r0 → AX:DX
				 * FIRST, in case r0 RTmp aliases BX. */
				if (rtype(r0) == RSlot) {
					/* r0's slot itself: same arg_slot_top check —
					 * a value-source slot (alloca / spilled non-
					 * pointer Kl value) is direct-read; a spilled
					 * Kl ptr would need deref but storel's arg[0]
					 * is the VALUE, not a deref source, so direct
					 * read is correct here. */
					fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
					fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
				} else if (rtype(r0) == RCon) {
					load32_axdx_con(&fn->con[r0.val], f);
				} else if (rtype(r0) == RTmp) {
					if (strcmp(rname[r0.val], "ax") != 0)
						fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
					fprintf(f, "\tcwd\n");
				}
				fprintf(f, "\tmov bx, word [bp%+ld]\n", (long)slot(r1, fn));
				fprintf(f, "\tmov word [bx], ax\n");
				fprintf(f, "\tmov word [bx+2], dx\n");
			} else {
				/* RTmp/RMem/RCon dest: existing path —
				 * capture destination address into BX BEFORE
				 * the value load clobbers AX/DX (otherwise, if
				 * rega placed r1's register in AX or DX, the
				 * value mov would destroy the address and the
				 * store would land at the wrong place).  Found
				 * by Stevie's `Fileend->linep->num = 0xffff`
				 * silently writing to address 0xFFFF instead
				 * of &num, leaving every line-number field as
				 * malloc-zero. */
				if (rtype(r1) == RTmp) {
					if (strcmp(rname[r1.val], "bx") != 0)
						fprintf(f, "\tmov bx, %s\n", rname[r1.val]);
				} else if (rtype(r1) == RMem) {
					Mem *m = &fn->mem[r1.val];
					if (!req(m->base, R) && rtype(m->base) == RTmp
					    && strcmp(rname[m->base.val], "bx") != 0)
						fprintf(f, "\tmov bx, %s\n", rname[m->base.val]);
				}

				/* Load value to store */
				if (rtype(r0) == RSlot) {
					fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
					fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
				} else if (rtype(r0) == RCon) {
					load32_axdx_con(&fn->con[r0.val], f);
				} else if (rtype(r0) == RTmp) {
					if (strcmp(rname[r0.val], "ax") != 0)
						fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
					fprintf(f, "\tcwd\n");
				}

				/* Store to destination */
				if (slot_dest) {
					/* Direct slot dest (slot index in
					 * [0, arg_slot_top) — ABI's selcall write
					 * target).  The slot IS the destination
					 * memory; write 4 bytes into it. */
					fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(r1, fn));
					fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(r1, fn) + 2);
				} else if (rtype(r1) == RTmp) {
					/* Split stack: register-held near dest addresses
					 * are stack-derived — ss: override. */
					fprintf(f, "\tmov word [%sbx], ax\n", near_seg(r1, fn));
					fprintf(f, "\tmov word [%sbx+2], dx\n", near_seg(r1, fn));
				} else if (rtype(r1) == RMem) {
					Mem *m = &fn->mem[r1.val];
					if (!req(m->base, R) && rtype(m->base) == RTmp) {
						if (m->offset.type == CBits) {
							fprintf(f, "\tmov word [%sbx+%"PRIi64"], ax\n", near_seg(r1, fn), m->offset.bits.i);
							fprintf(f, "\tmov word [%sbx+%"PRIi64"], dx\n", near_seg(r1, fn), m->offset.bits.i + 2);
						} else {
							fprintf(f, "\tmov word [%sbx], ax\n", near_seg(r1, fn));
							fprintf(f, "\tmov word [%sbx+2], dx\n", near_seg(r1, fn));
						}
					}
				} else if (rtype(r1) == RCon) {
					/* 32-bit store to a constant destination address.
					 * For a symbol (CAddr) this is `storel _, $glo` —
					 * minic emits it whenever a function writes a
					 * global `long`. */
					Con *pc = &fn->con[r1.val];
					if (pc->type == CAddr) {
						fprintf(f, "\tmov word [");
						emitaddr(pc, f);
						fprintf(f, "], ax\n");
						fprintf(f, "\tmov word [");
						emitaddr(pc, f);
						fprintf(f, "+2], dx\n");
					} else {
						fprintf(f, "\tmov word [%"PRIi64"], ax\n",
						        pc->bits.i);
						fprintf(f, "\tmov word [%"PRIi64"], dx\n",
						        pc->bits.i + 2);
					}
				}
			}

			if (save_bx) fprintf(f, "\tpop bx\n");
			if (save_dx) fprintf(f, "\tpop dx\n");
			if (save_ax) fprintf(f, "\tpop ax\n");
			}
			return;

		case Omkfar:
			/*
			 * Make far pointer from segment and offset
			 * arg[0] = segment (word), arg[1] = offset (word)
			 * Result: far pointer stored as segment:offset (DX:AX)
			 */
			/* Load segment to DX */
			if (rtype(r0) == RTmp)
				fprintf(f, "\tmov dx, %s\n", rname[r0.val]);
			else if (rtype(r0) == RSlot)
				fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn));
			else if (rtype(r0) == RCon)
				fprintf(f, "\tmov dx, %d\n", (int)(fn->con[r0.val].bits.i & 0xFFFF));
			/* Load offset to AX */
			if (rtype(r1) == RTmp)
				fprintf(f, "\tmov ax, %s\n", rname[r1.val]);
			else if (rtype(r1) == RSlot)
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r1, fn));
			else if (rtype(r1) == RCon)
				fprintf(f, "\tmov ax, %d\n", (int)(fn->con[r1.val].bits.i & 0xFFFF));
			/* Store to destination if slot */
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			}
			return;

		case Ovargp: {
			/* va_start: pointer to the first variadic argument.  The
			 * caller pushed varargs just past our named params, so the
			 * first one lives at [bp+fn->vararg_off] in SS.  Far-data:
			 * the result is a far ptr SS:(bp+off) in DX:AX (seg in DX,
			 * off in AX), stored to the Kl result slot like Omkfar.
			 * Near-data (DS==SS): the result is the bare offset
			 * (bp+off) in AX.  AX/DX are scratch here; bracket with
			 * kl_save_axdx so a live caller value rega placed in AX/DX
			 * (e.g. a named param like `count') survives.  See
			 * [[project-minic-vararg-stub]]. */
			int vargp_far = (T.memmodel == Mcompact ||
			                 T.memmodel == Mlarge ||
			                 T.memmodel == Mhuge);
			AxDxSave s_va = kl_save_axdx(i->to, f);
			fprintf(f, "\tlea ax, [bp%+d]\n", fn->vararg_off);
			if (vargp_far) {
				fprintf(f, "\tmov dx, ss\n");
				if (rtype(i->to) == RSlot) {
					fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
					fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
				} else if (rtype(i->to) == RTmp && i->to.val != RAX)
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
			} else if (rtype(i->to) == RTmp) {
				if (i->to.val != RAX)
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
			} else if (rtype(i->to) == RSlot)
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
			kl_restore_axdx(s_va, f);
			return;
		}

		case Odiv:
		case Oudiv:
		case Orem:
		case Ourem:
			/* 32-bit divide/remainder via libstub soft helper.
			 * The 8086 has no 32-bit DIV/IDIV; call out to
			 * _qbe_div32u/s / _qbe_rem32u/s instead.  These follow
			 * the cdecl convention used by the rest of libstub:
			 *
			 *   push denom_hi; push denom_lo
			 *   push num_hi  ; push num_lo
			 *   call _qbe_<op>32<u|s>
			 *   add sp, 8
			 *
			 * Helpers preserve BX/SI/DI; AX/CX/DX are caller-save.
			 * Result returns in DX:AX.
			 *
			 * rega doesn't model the call's implicit clobber of
			 * CX (or AX/DX), so save/restore them around the call
			 * — same pattern as kl_save_axdx, extended to CX.
			 */
			{
			int dst_in_ax = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx = (rtype(i->to) == RTmp && i->to.val == RDX);
			int dst_in_cx = (rtype(i->to) == RTmp && i->to.val == RCX);
			/* Gate AX/DX save brackets on physical-reg liveness, same
			 * conservative over-approximation as §2w / kl_save_axdx: if
			 * AX (resp. DX) holds nothing live after this op, the
			 * push/pop pair is dead. */
			int save_ax = !dst_in_ax && islive(RAX);
			int save_cx = !dst_in_cx && islive(RCX);
			int save_dx = !dst_in_dx && islive(RDX);
			const char *helper =
			    i->op == Odiv  ? "_qbe_div32s" :
			    i->op == Oudiv ? "_qbe_div32u" :
			    i->op == Orem  ? "_qbe_rem32s" :
			                     "_qbe_rem32u";
			int farcall = (T.memmodel == Mmedium ||
			               T.memmodel == Mcompact ||
			               T.memmodel == Mlarge  ||
			               T.memmodel == Mhuge);

			/* Save caller-save GPRs that aren't the destination.
			 * Order: push later → pop first; nest CX between
			 * AX/DX so kl_save_axdx idioms still line up. */
			if (save_ax) fprintf(f, "\tpush ax\n");
			if (save_cx) fprintf(f, "\tpush cx\n");
			if (save_dx) fprintf(f, "\tpush dx\n");

			/* Push arg1 (denominator) hi then lo, then arg0 (numerator)
			 * hi then lo, so the helper sees args in cdecl order
			 * (num at lower address). */
			emit_push_long(r1, fn, f);
			emit_push_long(r0, fn, f);

			fprintf(f, "\tcall%s %s\n", farcall ? " far" : "", helper);
			fprintf(f, "\tadd sp, 8\n");

			/* Result in DX:AX.  Move into dst BEFORE restoring
			 * whichever caller-save reg overlaps the dst (its
			 * pre-call value would otherwise overwrite ours).
			 * Helpers don't return the high word for now; truncate
			 * to 16 bits for register destinations and zero the
			 * high half for slot destinations (matches the Oadd Kl
			 * shape — see [[i8086-kl-add-sub-mul-r1-alias]]). */
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n",
				    (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n",
				    (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp && !dst_in_ax) {
				if (dst_in_dx)
					fprintf(f, "\tmov dx, ax\n");
				else
					fprintf(f, "\tmov %s, ax\n",
					    rname[i->to.val]);
			}

			if (save_dx) fprintf(f, "\tpop dx\n");
			if (save_cx) fprintf(f, "\tpop cx\n");
			if (save_ax) fprintf(f, "\tpop ax\n");
			}
			return;

		case Oextsw:
		case Oextuw:
			/* Extend 16-bit (Kw) value to 32-bit (Kl) result.
			 * Oextsw: sign-extend (cwd: AX → DX:AX with sign bit).
			 * Oextuw: zero-extend (xor dx, dx).
			 * Load arg into AX first; result in DX:AX, then store.
			 * Preserve AX/DX (rega doesn't model the implicit clobber). */
			{
			int dst_in_ax_ext = (rtype(i->to) == RTmp && i->to.val == RAX);
			int dst_in_dx_ext = (rtype(i->to) == RTmp && i->to.val == RDX);
			AxDxSave s_ext = kl_save_axdx(i->to, f);

			if (rtype(r0) == RSlot) {
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
			} else if (rtype(r0) == RCon) {
				Con *c = &fn->con[r0.val];
				if (c->type == CAddr) {
					/* Address constant — emit symbolic ref so the
					 * linker resolves the offset.  bits.i is an
					 * additive offset that emitaddr already handles. */
					fprintf(f, "\tmov ax, ");
					emitaddr(c, f);
					fprintf(f, "\n");
				} else {
					int64_t val = c->bits.i;
					fprintf(f, "\tmov ax, %d\n", (int)(val & 0xFFFF));
				}
			} else if (rtype(r0) == RTmp) {
				if (strcmp(rname[r0.val], "ax") != 0)
					fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
			}
			if (i->op == Oextsw)
				fprintf(f, "\tcwd\n");
			else
				fprintf(f, "\txor dx, dx\n");
			if (rtype(i->to) == RSlot) {
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
			} else if (rtype(i->to) == RTmp) {
				/* dst is a register: take the low word (AX).
				 * If dst is DX, copy AX→DX BEFORE pop dx restores.
				 * If dst is AX, the result is already there. */
				if (dst_in_dx_ext) {
					fprintf(f, "\tmov dx, ax\n");
				} else if (!dst_in_ax_ext) {
					fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
				}
			}

			kl_restore_axdx(s_ext, f);
			}
			return;

		default:
			/* Unsupported 32-bit op.  Falling through to the generic
			 * format-string path would silently emit the 16-bit form
			 * (truncating to the low word) or, for ops without a `to`,
			 * produce malformed output like `xchg , ax` — so abort
			 * loudly instead.  No Kl op reaches this in stevie or any
			 * of the in-tree minic tests as of 2026-05-22; if you hit
			 * it, add an explicit case above (likely shapes:
			 * kl_save_axdx + kl_stage_arg + the AX/DX scratch idiom
			 * used by Oadd/Osub Kl).  See [[i8086-kl-add-sub-mul-r1-alias]]. */
			die("i8086: unsupported 32-bit op %d (cls Kl) — add a case "
			    "in i8086/emit.c's `i->cls == Kl` switch", i->op);
		}
	}

	/*
	 * ===== Single-precision software floating point (no 8087) =====
	 *
	 * The Victor 9000 / target has no 8087, so Ks (single-precision,
	 * IEEE-754 binary32) values are 32-bit bit patterns carried exactly
	 * like Kl (slot-resident DX:AX pairs).  Their load / copy / store were
	 * handled by the Kl 32-bit move handlers above; here we lower the
	 * arithmetic, comparison, and conversion ops to far calls to the
	 * libstub-style _sf_* helpers (built by minic from minic/dos/softfloat.c,
	 * linked via build-example.sh --softfloat).  Each helper takes its
	 * 32-bit arg(s) cdecl on the stack and returns a 32-bit result in DX:AX
	 * (sf_cmp returns -1/0/1, or 2 for unordered/NaN, in AX).
	 *
	 * Double precision (Kd) is NOT implemented — every double op dies loudly.
	 * See [[softfloat-spike]].
	 */

	/* (1) Float comparisons.  These carry result class Kw but compare Ks
	 * operands, so they are detected by op-range (Ocmps..Ocmps1), not cls.
	 * isel routes them here via selfp.  Lower to `call far _sf_cmp` then
	 * map the -1/0/1/2 result to the op's boolean. */
	if (INRANGE(i->op, Ocmpd, Ocmpd1))
		die("i8086: double (Kd) compare not implemented — single-precision soft-float only");
	if (INRANGE(i->op, Ocmps, Ocmps1)) {
		int dst_in_ax_c = (rtype(i->to) == RTmp && i->to.val == RAX);
		int dst_in_dx_c = (rtype(i->to) == RTmp && i->to.val == RDX);
		/* CX is this handler's mapping scratch and is normally bracketed
		 * unconditionally — but when rega assigns the compare RESULT to
		 * CX, store_ax_to writes CX and a `pop cx` would overwrite it
		 * with the stale pre-compare value (§4x: objfloat's modulo
		 * sign-fix `(lhs<0) != (rhs<0)` read garbage and fired on
		 * 7.5 % 2.0 -> 3.5; bool(0.0) -> True). */
		int dst_in_cx_c = (rtype(i->to) == RTmp && i->to.val == RCX);
		int save_ax_c = !dst_in_ax_c && islive(RAX);
		int save_dx_c = !dst_in_dx_c && islive(RDX);
		int save_cx_c = !dst_in_cx_c && islive(RCX);
		r0 = i->arg[0];
		r1 = i->arg[1];

		if (save_ax_c) fprintf(f, "\tpush ax\n");
		if (save_cx_c) fprintf(f, "\tpush cx\n");
		if (save_dx_c) fprintf(f, "\tpush dx\n");

		emit_push_long(r1, fn, f);   /* b: higher address */
		emit_push_long(r0, fn, f);   /* a: first cdecl arg */
		fprintf(f, "\tcall%s _sf_cmp\n", sf_farcall() ? " far" : "");
		fprintf(f, "\tadd sp, 8\n");

		/* AX holds sf_cmp's signed result; move to CX (scratch, saved)
		 * and build the 0/1 boolean in AX per the comparison op. */
		fprintf(f, "\tmov cx, ax\n");
		fprintf(f, "\txor ax, ax\n");
		switch (i->op) {
		case Oceqs:
			fprintf(f, "\tcmp cx, 0\n\tjne .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Ocnes:
			fprintf(f, "\tcmp cx, 0\n\tje .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Oclts:
			fprintf(f, "\tcmp cx, 0\n\tjge .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Ocles:
			fprintf(f, "\tcmp cx, 0\n\tjg .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tcmp cx, 2\n\tje .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Ocgts:
			fprintf(f, "\tcmp cx, 1\n\tjne .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Ocges:
			/* true iff cmp in {0,1} (ordered and a>=b); NaN(2) is false */
			fprintf(f, "\tcmp cx, 0\n\tje .Lsfc_true_%u\n", inslbl);
			fprintf(f, "\tcmp cx, 1\n\tjne .Lsfc_done_%u\n", inslbl);
			fprintf(f, ".Lsfc_true_%u:\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Ocos:   /* ordered: neither operand is NaN */
			fprintf(f, "\tcmp cx, 2\n\tje .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		case Ocuos:  /* unordered: some operand is NaN */
			fprintf(f, "\tcmp cx, 2\n\tjne .Lsfc_done_%u\n", inslbl);
			fprintf(f, "\tmov ax, 1\n");
			break;
		default:
			die("i8086: unexpected soft-float compare op %d", i->op);
		}
		fprintf(f, ".Lsfc_done_%u:\n", inslbl);

		store_ax_to(i->to, fn, f);
		if (save_dx_c) fprintf(f, "\tpop dx\n");
		if (save_cx_c) fprintf(f, "\tpop cx\n");
		if (save_ax_c) fprintf(f, "\tpop ax\n");
		return;
	}

	/* (2) Ks arithmetic / negation.  (Ks load/copy/store already returned
	 * via the Kl 32-bit handlers above.)  Kd value ops die.  Oloadfs (a Ks
	 * far load) is excluded: it is a 32-bit far-pointer load, handled with
	 * the other far ops in the main switch below (shares Oloadfl). */
	if ((i->cls == Ks && i->op != Oloadfs) || i->cls == Kd) {
		if (i->cls == Kd)
			die("i8086: double (Kd) soft-float not implemented — single-precision only (op %d)", i->op);
		r0 = i->arg[0];
		r1 = i->arg[1];
		switch (i->op) {
		case Oadd:
			emit_sf_binop("_sf_add", r0, r1, i->to, fn, f);
			return;
		case Osub:
			emit_sf_binop("_sf_sub", r0, r1, i->to, fn, f);
			return;
		case Omul:
			emit_sf_binop("_sf_mul", r0, r1, i->to, fn, f);
			return;
		case Odiv:
			emit_sf_binop("_sf_div", r0, r1, i->to, fn, f);
			return;
		case Oneg:
			/* Negate = flip the IEEE sign bit (bit 31 = bit 15 of the
			 * high word).  Pure memory op, no helper, no AX/DX clobber
			 * of any concern beyond the scratch we save. */
			if (rtype(r0) != RSlot || rtype(i->to) != RSlot)
				die("i8086: soft-float neg operands must be slot-resident");
			{
			int save_ax_n = islive(RAX);
			if (save_ax_n) fprintf(f, "\tpush ax\n");
			fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
			fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
			fprintf(f, "\txor ax, 0x8000\n");
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn) + 2);
			if (save_ax_n) fprintf(f, "\tpop ax\n");
			}
			return;
		case Oexts:
		case Otruncd:
			die("i8086: float<->double conversion not implemented — single-precision soft-float only");
		case Oswtof:
		case Ouwtof:
		case Osltof:
		case Oultof:
		case Ocast:
			/* int->float / bitcast: result class is Ks but the lowering
			 * lives in the conversion switch below — fall through. */
			break;
		default:
			die("i8086: unsupported soft-float (Ks) op %d", i->op);
		}
	}

	/*
	 * (3) Integer <-> floating point conversions.
	 *   int -> float   : _sf_from_int (signed 32-bit -> Ks, result DX:AX)
	 *   float -> int   : _sf_to_int   (Ks -> signed 32-bit, low word to Kw)
	 *   an unsigned 32-bit int: _sf_from_uint, _sf_to_uint
	 * Double-precision conversions die.
	 */
	switch (i->op) {
	case Oswtof:   /* signed 16-bit -> float */
	case Ouwtof:   /* unsigned 16-bit -> float */
	case Osltof:   /* signed 32-bit -> float */
	case Oultof:   /* unsigned 32-bit -> float */
		r0 = i->arg[0];
		if (i->cls == Kd)
			die("i8086: int->double not implemented — single-precision soft-float only");
		if (rtype(i->to) != RSlot)
			die("i8086: soft-float conversion result must be slot-resident");
		{
		int save_ax_f = islive(RAX);
		int save_dx_f = islive(RDX);
		int save_cx_f;
		if (save_ax_f) fprintf(f, "\tpush ax\n");
		save_cx_f = save_reg(RCX, f);
		if (save_dx_f) fprintf(f, "\tpush dx\n");

		/* Build the signed 32-bit argument in DX:AX (saved copies of the
		 * caller's AX/DX are already on the stack, so AX/DX are free). */
		if (i->op == Osltof || i->op == Oultof) {
			if (rtype(r0) == RSlot) {
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
				fprintf(f, "\tmov dx, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
			} else
				die("i8086: ltof source must be slot-resident");
		} else {
			if (rtype(r0) == RSlot)
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
			else if (rtype(r0) == RTmp) {
				if (strcmp(rname[r0.val], "ax") != 0)
					fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
			} else
				die("i8086: wtof source must be slot or reg");
			if (i->op == Oswtof)
				fprintf(f, "\tcwd\n");          /* sign-extend AX -> DX:AX */
			else
				fprintf(f, "\txor dx, dx\n");   /* zero-extend (unsigned) */
		}
		fprintf(f, "\tpush dx\n");
		fprintf(f, "\tpush ax\n");
		fprintf(f, "\tcall%s _sf_from_%sint\n", sf_farcall() ? " far" : "",
			i->op == Oultof ? "u" : "");
		fprintf(f, "\tadd sp, 4\n");
		fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);

		if (save_dx_f) fprintf(f, "\tpop dx\n");
		restore_reg(RCX, save_cx_f, f);
		if (save_ax_f) fprintf(f, "\tpop ax\n");
		}
		return;

	case Ostosi:   /* float -> signed int */
	case Ostoui:   /* float -> unsigned int; for a Kw the low word is the same */
		r0 = i->arg[0];
		{
		int dst_in_ax_t = (rtype(i->to) == RTmp && i->to.val == RAX);
		int dst_in_dx_t = (rtype(i->to) == RTmp && i->to.val == RDX);
		/* same CX-dest hazard as the Ocmps handler above (§4x): a Kw
		 * result rega placed in CX must not be popped over. */
		int dst_in_cx_t = (rtype(i->to) == RTmp && i->to.val == RCX);
		int save_ax_t = !dst_in_ax_t && islive(RAX);
		int save_dx_t = !dst_in_dx_t && islive(RDX);
		int save_cx_t = !dst_in_cx_t && islive(RCX);
		if (save_ax_t) fprintf(f, "\tpush ax\n");
		if (save_cx_t) fprintf(f, "\tpush cx\n");
		if (save_dx_t) fprintf(f, "\tpush dx\n");

		emit_push_long(r0, fn, f);   /* the Ks operand (slot) */
		fprintf(f, "\tcall%s _sf_to_%sint\n", sf_farcall() ? " far" : "",
			i->op == Ostoui && i->cls == Kl ? "u" : "");
		fprintf(f, "\tadd sp, 4\n");

		/* Result S32 in DX:AX.  A Kw destination takes the low word (AX);
		 * a Kl destination (float -> 32-bit long, e.g. mp_float_hash's
		 * (mp_int_t)val) takes the full DX:AX into its slot.  Move into dst
		 * BEFORE restoring the overlapping caller-save. */
		if (i->cls == Kl) {
			/* Kl float->long results are slot-resident (Kl invariant). */
			if (rtype(i->to) != RSlot)
				die("i8086: stosi/stoui Kl result must be slot-resident");
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
			fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn) + 2);
		} else if (rtype(i->to) == RSlot)
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		else if (rtype(i->to) == RTmp && !dst_in_ax_t) {
			if (dst_in_dx_t)
				fprintf(f, "\tmov dx, ax\n");
			else
				fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
		}

		if (save_dx_t) fprintf(f, "\tpop dx\n");
		if (save_cx_t) fprintf(f, "\tpop cx\n");
		if (save_ax_t) fprintf(f, "\tpop ax\n");
		}
		return;

	case Odtosi:
	case Odtoui:
		die("i8086: double->int not implemented — single-precision soft-float only");

	case Ocast:
		/*
		 * Bitwise reinterpret between integer and single-precision float
		 * (32-bit) — pure byte copy, no FPU.  Kd/Kl (64-bit) bitcasts are
		 * unsupported (double).
		 */
		r0 = i->arg[0];
		if (i->cls == Ks || i->cls == Kw) {
			if (rtype(r0) == RSlot && rtype(i->to) == RSlot) {
				/* AX is scratch here and rega doesn't know (§4x:
				 * dec_exp lived in AX across this cast; the clobber
				 * fed -16624 into powf and decimal_exp returned inf).
				 * Same bracket discipline as the Kl Ocopy path. */
				int save_ax_bc = islive(RAX);
				if (save_ax_bc) fprintf(f, "\tpush ax\n");
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn) + 2);
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn) + 2);
				if (save_ax_bc) fprintf(f, "\tpop ax\n");
			} else if (i->cls == Kw && rtype(r0) == RSlot && rtype(i->to) == RTmp) {
				if (strcmp(rname[i->to.val], "ax") != 0)
					fprintf(f, "\tmov %s, word [bp%+ld]\n", rname[i->to.val], (long)slot(r0, fn));
				else
					fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(r0, fn));
			} else
				die("i8086: unsupported soft-float bitcast operand shape");
		} else {
			die("i8086: double (Kd/Kl) bitcast not implemented — single-precision soft-float only");
		}
		return;
	}

	/*
	 * Far Pointer Operations (i8086 specific)
	 *
	 * Far pointers are 32-bit values stored as segment:offset pairs.
	 * In memory, they are stored as offset (low word) then segment (high word).
	 *
	 * To access memory through a far pointer:
	 * 1. Load segment into ES (or another segment register)
	 * 2. Load offset into a base register (BX, SI, DI, BP)
	 * 3. Use segment override: mov al, es:[bx]
	 *
	 * Far pointer layout in memory (little-endian):
	 *   [ptr+0]: offset low byte
	 *   [ptr+1]: offset high byte
	 *   [ptr+2]: segment low byte
	 *   [ptr+3]: segment high byte
	 */
	switch (i->op) {
	case Oloadfb:
		farload(i->to, i->arg[0], 1, fn, f);
		return;
	case Oloadfh:
	case Oloadfw:
		farload(i->to, i->arg[0], 2, fn, f);
		return;
	case Oloadfs:   /* a Ks is 32 bits, carried like a Kl */
	case Oloadfl:
		farload(i->to, i->arg[0], 4, fn, f);
		return;
	case Ostorefb:
		farstore(i->arg[0], i->arg[1], 1, fn, f);
		return;
	case Ostorefh:
	case Ostorefw:
		farstore(i->arg[0], i->arg[1], 2, fn, f);
		return;
	case Ostorefs:
	case Ostorefl:
		farstore(i->arg[0], i->arg[1], 4, fn, f);
		return;

	case Ofarseg:
		/*
		 * Extract segment from far pointer
		 * arg[0] = far pointer (32-bit)
		 * result = segment (word)
		 *
		 * Emit directly into the destination register when possible so
		 * we don't clobber AX as a scratch — selret pairs an Ofarseg
		 * RDX with an Ofaroff RAX to materialise a Kl return; if both
		 * used AX as scratch the second would overwrite the first.
		 */
		r0 = i->arg[0];
		{
		const char *dstn = NULL;
		if (rtype(i->to) == RTmp)
			dstn = rname[i->to.val];
		else
			dstn = "ax";  /* slot dest: stage through AX */

		if (rtype(r0) == RSlot) {
			fprintf(f, "\tmov %s, word [bp%+ld]\n",
			        dstn, (long)slot(r0, fn) + 2);
		} else if (rtype(r0) == RCon) {
			Con *pc = &fn->con[r0.val];
			if (pc->type == CAddr) {
				/* NASM `seg sym` emits a base-segment FIXUP
				 * that omf_link resolves at link time. */
				fprintf(f, "\tmov %s, seg ", dstn);
				fputs(T.assym, f);
				fputs(str(pc->sym.id), f);
				fputc('\n', f);
			} else {
				fprintf(f, "\tmov %s, %d\n", dstn,
				        (int)((pc->bits.i >> 16) & 0xFFFF));
			}
		} else if (rtype(r0) == RTmp) {
			/* Far pointer in DX:AX - segment is in DX */
			if (strcmp(dstn, "dx") != 0)
				fprintf(f, "\tmov %s, dx\n", dstn);
		}
		if (rtype(i->to) == RSlot)
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		}
		return;

	case Ofaroff:
		/*
		 * Extract offset from far pointer
		 * arg[0] = far pointer (32-bit)
		 * result = offset (word)
		 */
		r0 = i->arg[0];
		{
		const char *dstn = NULL;
		if (rtype(i->to) == RTmp)
			dstn = rname[i->to.val];
		else
			dstn = "ax";

		if (rtype(r0) == RSlot) {
			fprintf(f, "\tmov %s, word [bp%+ld]\n",
			        dstn, (long)slot(r0, fn));
		} else if (rtype(r0) == RCon) {
			Con *pc = &fn->con[r0.val];
			if (pc->type == CAddr) {
				fprintf(f, "\tmov %s, ", dstn);
				emitaddr(pc, f);
				fputc('\n', f);
			} else {
				fprintf(f, "\tmov %s, %d\n", dstn,
				        (int)(pc->bits.i & 0xFFFF));
			}
		} else if (rtype(r0) == RTmp) {
			/* Far pointer in DX:AX — offset is in AX.  If dst is
			 * already AX (common selret path), no move; otherwise
			 * copy to dst. */
			if (strcmp(dstn, "ax") != 0)
				fprintf(f, "\tmov %s, ax\n", dstn);
		}
		if (rtype(i->to) == RSlot)
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		}
		return;

	default:
		break;
	}

	/* Special handling for division and remainder */
	if (i->op == Odiv || i->op == Orem) {
		/* Signed division/remainder
		 * mov ax, dividend
		 * cwd              ; sign-extend AX into DX:AX
		 * idiv divisor
		 * ; quotient in AX, remainder in DX
		 *
		 * AX and DX are BOTH implicitly clobbered (dividend staging /
		 * cwd / quotient+remainder) and rega doesn't model that — a
		 * live temp parked in either was silently destroyed (the §1h
		 * found-not-fixed two-div-one-call bug; §4y checker found 21
		 * sites in the MP image, e.g. mp_format_mantissa and
		 * mp_map_lookup).  Bracket them, liveness-gated, dest-skipped
		 * — same discipline as the Kl div helper-call path above. */
		int dst_in_ax_dv = (rtype(i->to) == RTmp && i->to.val == RAX);
		int dst_in_dx_dv = (rtype(i->to) == RTmp && i->to.val == RDX);
		int save_ax_dv = !dst_in_ax_dv && islive(RAX);
		int save_bx;
		int save_dx_dv = !dst_in_dx_dv && islive(RDX);
		r0 = i->arg[0]; /* dividend */
		r1 = i->arg[1]; /* divisor */

		if (save_ax_dv) fprintf(f, "\tpush ax\n");
		if (save_dx_dv) fprintf(f, "\tpush dx\n");

		/* HAZARD: idiv/div implicitly use DX:AX as the dividend, so a divisor
		 * that rega placed in AX or DX is destroyed by the `mov ax, dividend`
		 * / `cwd` setup below (it would silently divide by 0 or by AX).  Stage
		 * such a divisor into BX (push/pop preserved) before touching AX/DX. */
		if (rtype(r1) == RTmp && (r1.val == RAX || r1.val == RDX)) {
			save_bx = save_reg(RBX, f);
			if (rtype(r0) == RTmp && r0.val == RBX) {
				/* dividend in BX, divisor in AX/DX: get both into place
				 * without clobbering either source */
				if (r1.val == RAX)
					fprintf(f, "\txchg ax, bx\n");   /* ax<-dividend, bx<-divisor */
				else {
					fprintf(f, "\tmov ax, bx\n");    /* ax<-dividend */
					fprintf(f, "\tmov bx, dx\n");    /* bx<-divisor */
				}
			} else {
				fprintf(f, "\tmov bx, %s\n", rname[r1.val]);  /* capture divisor first */
				if (!(rtype(r0) == RTmp && r0.val == RAX)) {
					if (rtype(r0) == RTmp)
						fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
					else if (rtype(r0) == RCon)
						fprintf(f, "\tmov ax, %"PRIi64"\n", fn->con[r0.val].bits.i);
				}
			}
			fprintf(f, "\tcwd\n");
			fprintf(f, "\tidiv bx\n");
			restore_reg(RBX, save_bx, f);
		} else {
			/* Move dividend to AX if not already there */
			if (rtype(r0) != RTmp || r0.val != RAX) {
				fprintf(f, "\tmov ax, ");
				if (rtype(r0) == RTmp)
					fprintf(f, "%s\n", rname[r0.val]);
				else if (rtype(r0) == RCon)
					fprintf(f, "%"PRIi64"\n", fn->con[r0.val].bits.i);
				else
					fprintf(f, "?\n");
			}

			/* Sign-extend AX into DX:AX */
			fprintf(f, "\tcwd\n");

			/* Perform signed division.  8086 idiv requires a reg/mem operand;
			 * an immediate is illegal.  Hoist constant divisors through BX. */
			if (rtype(r1) == RTmp)
				fprintf(f, "\tidiv %s\n", rname[r1.val]);
			else if (rtype(r1) == RCon) {
				save_bx = save_reg(RBX, f);
				fprintf(f, "\tmov bx, %"PRIi64"\n", fn->con[r1.val].bits.i);
				fprintf(f, "\tidiv bx\n");
				restore_reg(RBX, save_bx, f);
			} else
				fprintf(f, "\tidiv ?\n");
		}

		/* Move result to destination BEFORE the bracket pops (a dest
		 * that overlaps a saved reg has its save skipped above). */
		if (i->op == Odiv) {
			/* Quotient is in AX */
			if (rtype(i->to) == RSlot)
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
			else if (rtype(i->to) == RTmp && i->to.val != RAX)
				{ if (strcmp(rname[i->to.val], "ax") != 0) fprintf(f, "\tmov %s, ax\n", rname[i->to.val]); }
		} else {
			/* Remainder is in DX */
			if (rtype(i->to) == RSlot)
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn));
			else if (rtype(i->to) == RTmp)
				fprintf(f, "\tmov %s, dx\n", rname[i->to.val]);
		}

		if (save_dx_dv) fprintf(f, "\tpop dx\n");
		if (save_ax_dv) fprintf(f, "\tpop ax\n");
		return;
	}

	if (i->op == Oudiv || i->op == Ourem) {
		/* Unsigned division/remainder
		 * mov ax, dividend
		 * xor dx, dx       ; zero-extend into DX:AX
		 * div divisor
		 * ; quotient in AX, remainder in DX
		 *
		 * Same implicit AX/DX clobber as the signed path above —
		 * bracket them, liveness-gated, dest-skipped (§4y). */
		int dst_in_ax_du = (rtype(i->to) == RTmp && i->to.val == RAX);
		int dst_in_dx_du = (rtype(i->to) == RTmp && i->to.val == RDX);
		int save_ax_du = !dst_in_ax_du && islive(RAX);
		int save_bx;
		int save_dx_du = !dst_in_dx_du && islive(RDX);
		r0 = i->arg[0]; /* dividend */
		r1 = i->arg[1]; /* divisor */

		if (save_ax_du) fprintf(f, "\tpush ax\n");
		if (save_dx_du) fprintf(f, "\tpush dx\n");

		/* HAZARD (see signed path above): a divisor in AX/DX is destroyed by
		 * the `mov ax, dividend` / `xor dx, dx` DX:AX setup.  Stage it to BX. */
		if (rtype(r1) == RTmp && (r1.val == RAX || r1.val == RDX)) {
			save_bx = save_reg(RBX, f);
			if (rtype(r0) == RTmp && r0.val == RBX) {
				if (r1.val == RAX)
					fprintf(f, "\txchg ax, bx\n");   /* ax<-dividend, bx<-divisor */
				else {
					fprintf(f, "\tmov ax, bx\n");    /* ax<-dividend */
					fprintf(f, "\tmov bx, dx\n");    /* bx<-divisor */
				}
			} else {
				fprintf(f, "\tmov bx, %s\n", rname[r1.val]);  /* capture divisor first */
				if (!(rtype(r0) == RTmp && r0.val == RAX)) {
					if (rtype(r0) == RTmp)
						fprintf(f, "\tmov ax, %s\n", rname[r0.val]);
					else if (rtype(r0) == RCon)
						fprintf(f, "\tmov ax, %"PRIi64"\n", fn->con[r0.val].bits.i);
				}
			}
			fprintf(f, "\txor dx, dx\n");
			fprintf(f, "\tdiv bx\n");
			restore_reg(RBX, save_bx, f);
		} else {
			/* Move dividend to AX if not already there */
			if (rtype(r0) != RTmp || r0.val != RAX) {
				fprintf(f, "\tmov ax, ");
				if (rtype(r0) == RTmp)
					fprintf(f, "%s\n", rname[r0.val]);
				else if (rtype(r0) == RCon)
					fprintf(f, "%"PRIi64"\n", fn->con[r0.val].bits.i);
				else
					fprintf(f, "?\n");
			}

			/* Zero-extend into DX:AX */
			fprintf(f, "\txor dx, dx\n");

			/* Perform unsigned division.  Same constant-hoist as idiv above. */
			if (rtype(r1) == RTmp) {
				fprintf(f, "\tdiv %s\n", rname[r1.val]);
			} else if (rtype(r1) == RCon) {
				save_bx = save_reg(RBX, f);
				fprintf(f, "\tmov bx, %"PRIi64"\n", fn->con[r1.val].bits.i);
				fprintf(f, "\tdiv bx\n");
				restore_reg(RBX, save_bx, f);
			} else {
				fprintf(f, "\tdiv ?\n");
			}
		}

		/* Move result to destination BEFORE the bracket pops. */
		if (i->op == Oudiv) {
			/* Quotient is in AX */
			if (rtype(i->to) == RSlot)
				fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
			else if (rtype(i->to) == RTmp && i->to.val != RAX)
				{ if (strcmp(rname[i->to.val], "ax") != 0) fprintf(f, "\tmov %s, ax\n", rname[i->to.val]); }
		} else {
			/* Remainder is in DX */
			if (rtype(i->to) == RSlot)
				fprintf(f, "\tmov word [bp%+ld], dx\n", (long)slot(i->to, fn));
			else if (rtype(i->to) == RTmp)
				fprintf(f, "\tmov %s, dx\n", rname[i->to.val]);
		}

		if (save_dx_du) fprintf(f, "\tpop dx\n");
		if (save_ax_du) fprintf(f, "\tpop ax\n");
		return;
	}

	/* Special handling for Ocall (near function calls) */
	if (i->op == Ocall) {
		Ref target = i->arg[0];
		const char *env = i8086_argregs(i->arg[1], 0) ? ENVCALL : "";

		/* Call target must be either:
		 * 1. RTmp (register) for indirect calls
		 * 2. RCon with CAddr (function name) for direct calls
		 */
		fprintf(f, "\tcall ");

		if (rtype(target) == RTmp) {
			/* Indirect call through register */
			fprintf(f, "%s%s\n", rname[target.val], env);
		} else if (rtype(target) == RCon) {
			/* Direct call to function */
			Con *c = &fn->con[target.val];
			if (c->type == CAddr) {
				/* Function name */
				emitaddr(c, f);
				fprintf(f, "%s\n", env);
			} else {
				die("call with non-address constant");
			}
		} else {
			/* Invalid call target - must load into register first */
			die("invalid call target type (must be register or function name)");
		}

		return;
	}

	/* Special handling for Ocallfar (far function calls - inter-segment)
	 * Used in medium/large/huge memory models where code spans multiple segments.
	 * Far calls push both CS (code segment) and IP (instruction pointer) onto stack.
	 */
	if (i->op == Ocallfar) {
		Ref target = i->arg[0];
		const char *env = i8086_argregs(i->arg[1], 0) ? ENVCALL : "";

		if (rtype(target) == RTmp) {
			/* Indirect far call: target is a 32-bit (Kl) far pointer
			 * with offset in AX (low half) and segment in DX (high half).
			 * 8086 has no `call far reg:reg` form, so synthesize one
			 * with a retf trick — push a return frame plus the target,
			 * then retf jumps to dx:ax leaving cs:ret_label as the
			 * callee's saved return address:
			 *
			 *   mov cx, .Lfarcall_<n>      ; (8086: push imm16 is 186+,
			 *                              ;  so route through a reg)
			 *   push cs                    ; saved CS for callee's retf
			 *   push cx                    ; saved IP for callee's retf
			 *   push dx                    ; target segment
			 *   push ax                    ; target offset
			 *   retf                       ; jumps dx:ax
			 *  .Lfarcall_<n>:              ; resume here
			 *
			 * CX is caller-save in cdecl, so any live value the rega
			 * placed there is already dead at this call site. */
			if (*env)
				die("i8086: a call through DX:AX that passes"
					" an environment in $%s", fn->name);
			fprintf(f, "\tmov cx, .Lfarcall_%u\n", inslbl);
			fprintf(f, "\tpush cs\n");
			fprintf(f, "\tpush cx\n");
			fprintf(f, "\tpush dx\n");
			fprintf(f, "\tpush ax\n");
			fprintf(f, "\tretf\n");
			fprintf(f, ".Lfarcall_%u:\n", inslbl);
		} else if (rtype(target) == RSlot) {
			/* Kl spilled to a stack slot — call far through it directly.
			 * NASM in `cpu 8086` mode rejects the `dword` size hint;
			 * `call far` already implies a 32-bit memory operand. */
			fprintf(f, "\tcall far [bp%+ld]%s\n",
				(long)slot(target, fn), env);
		} else if (rtype(target) == RCon) {
			/* Direct far call to function */
			Con *c = &fn->con[target.val];
			if (c->type == CAddr) {
				/* Far call with segment prefix - linker resolves the segment */
				fprintf(f, "\tcall far ");
				emitaddr(c, f);
				fprintf(f, "%s\n", env);
			} else {
				die("far call with non-address constant");
			}
		} else {
			die("invalid far call target type");
		}

		return;
	}

	/* Oextsb Kw: sign-extend the low byte of arg[0] to a 16-bit word.
	 * 8086 has no `movsx` (that's a 386 instruction), so route through
	 * AL/AX with CBW.  CBW operates on AL → AX, so when dst is not AX we
	 * push/pop AX to preserve any live caller-save value the rega placed
	 * there.  Source can be a register, slot, or constant. */
	if (i->op == Oextsb && i->cls == Kw) {
		Ref a0 = i->arg[0];
		int dst_is_ax = (rtype(i->to) == RTmp && i->to.val == RAX);
		int save_ax = !dst_is_ax && save_reg(RAX, f);
		/* Load the low byte of arg into AL.  When the source is in
		 * AX/CX/DX/BX (registers with byte forms), use the 8-bit
		 * register name.  For SI/DI/BP/SP and slots, take the byte
		 * directly from memory; for constants, mask to 8 bits. */
		if (rtype(a0) == RTmp) {
			if (a0.val == RAX) {
				/* AL already has the low byte. */
			} else if (a0.val <= RBX) {
				fprintf(f, "\tmov al, %s\n", rname8[a0.val]);
			} else {
				/* SI/DI/BP/SP — no 8-bit subregister.  Move the
				 * full word into AX and let CBW look at AL. */
				fprintf(f, "\tmov ax, %s\n", rname[a0.val]);
			}
		} else if (rtype(a0) == RSlot) {
			fprintf(f, "\tmov al, byte [bp%+ld]\n", (long)slot(a0, fn));
		} else if (rtype(a0) == RCon) {
			int64_t val = fn->con[a0.val].bits.i;
			fprintf(f, "\tmov al, %d\n", (int)(val & 0xFF));
		} else {
			die("Oextsb: invalid source ref type");
		}
		fprintf(f, "\tcbw\n");
		/* Move AX to dest (slot or non-AX register). */
		if (rtype(i->to) == RSlot) {
			fprintf(f, "\tmov word [bp%+ld], ax\n",
				(long)slot(i->to, fn));
		} else if (rtype(i->to) == RTmp && i->to.val != RAX) {
			fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
		}
		restore_reg(RAX, save_ax, f);
		return;
	}

	/* Omul (16-bit multiply): 286 added `imul reg, r/m`; 8086 only has
	 * the single-operand form `imul r/m` with implicit AX*r/m → DX:AX.
	 * We take the low 16 bits (AX).  Route through AX with save/restore
	 * when neither input nor output is AX. */
	if (i->op == Omul && i->cls != Kl && i->cls != Ks && i->cls != Kd) {
		Ref a0 = i->arg[0], a1 = i->arg[1];
		int dst_is_ax = (rtype(i->to) == RTmp && i->to.val == RAX);
		int dst_is_dx = (rtype(i->to) == RTmp && i->to.val == RDX);
		int save_ax = !dst_is_ax && islive(RAX);
		/* `imul r/m` writes DX:AX — DX gets the high word, clobbering
		 * whatever rega had placed there.  rega does not know about this
		 * implicit clobber, so we must preserve DX around the imul
		 * (unless DX is the destination, in which case it's getting
		 * overwritten with the low word anyway). */
		int save_dx = !dst_is_dx && islive(RDX);
		int save_bx;
		/* If a1 is AX but a0 isn't, swap them: `mov ax, a0` would clobber
		 * a1 before `imul a1` reads it, yielding AX*AX = a0*a0 instead of
		 * a0*a1.  16-bit mul is commutative for the low-word result. */
		if (rtype(a1) == RTmp && a1.val == RAX
		    && !(rtype(a0) == RTmp && a0.val == RAX)) {
			Ref tmp = a0;
			a0 = a1;
			a1 = tmp;
		}
		if (save_ax)
			fprintf(f, "\tpush ax\n");
		if (save_dx)
			fprintf(f, "\tpush dx\n");
		/* Load multiplicand into AX (skip if it's already there). */
		if (rtype(a0) == RTmp && strcmp(rname[a0.val], "ax") == 0) {
			/* nop — AX already holds a0 */
		} else {
			fprintf(f, "\tmov ax, ");
			if (rtype(a0) == RTmp) fprintf(f, "%s\n", rname[a0.val]);
			else if (rtype(a0) == RCon) fprintf(f, "%"PRIi64"\n", fn->con[a0.val].bits.i);
			else if (rtype(a0) == RSlot) fprintf(f, "word [bp%+ld]\n", (long)slot(a0, fn));
			else fprintf(f, "?\n");
		}
		/* imul takes a register/memory operand, never an immediate.
		 * Hoist a constant multiplier through BX. */
		if (rtype(a1) == RCon) {
			save_bx = save_reg(RBX, f);
			fprintf(f, "\tmov bx, %"PRIi64"\n", fn->con[a1.val].bits.i);
			fprintf(f, "\timul bx\n");
			restore_reg(RBX, save_bx, f);
		} else if (rtype(a1) == RTmp) {
			fprintf(f, "\timul %s\n", rname[a1.val]);
		} else if (rtype(a1) == RSlot) {
			fprintf(f, "\timul word [bp%+ld]\n", (long)slot(a1, fn));
		}
		/* Result low word is in AX; copy to dst (if dst is DX, do this
		 * before restoring DX from the stack). */
		if (dst_is_dx) {
			fprintf(f, "\tmov dx, ax\n");
		} else if (rtype(i->to) == RTmp) {
			if (strcmp(rname[i->to.val], "ax") != 0)
				fprintf(f, "\tmov %s, ax\n", rname[i->to.val]);
		} else if (rtype(i->to) == RSlot) {
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		}
		if (save_dx)
			fprintf(f, "\tpop dx\n");
		if (save_ax)
			fprintf(f, "\tpop ax\n");
		return;
	}

	/* Apply the addressing fixup for our custom-emitted handlers below
	 * (Oloaduh/Oloadsh/Oloadub/Oloadsb).  Their format-string-path
	 * counterparts would have got it automatically; since these return
	 * early, do it explicitly. */
	{
		int ld_bad = 0;
		int save_ax;
		if (i->op == Oloadub || i->op == Oloadsb
		    || i->op == Oloaduh || i->op == Oloadsh) {
			ld_bad = addr_fixup_reg(i->arg[0], fn);
			if (ld_bad) {
				fprintf(f, "\txchg bx, %s\n", rname[ld_bad]);
				swap_bx(&i->to, ld_bad, fn);
				swap_bx(&i->arg[0], ld_bad, fn);
			}
		}
		/* While BX is exchanged with AX, AX holds BX's value. */
		save_ax = ld_bad || islive(RAX);
		/* Sub-word loads — 8086 form, no movzx/movsx (386 only).
	 *
	 *   Oloadub  zero-extend byte → word: `xor reg, reg; mov reg8, [mem]`
	 *   Oloadsb  sign-extend byte → word: through AX with `cbw`
	 *   Oloaduh  zero-extend half → "long": just the 16-bit load (high
	 *            half lost to rega's lack of register pairs anyway)
	 *   Oloadsh  sign-extend half → "long": same; pairs aren't allocated
	 */
	if (i->op == Oloaduh || i->op == Oloadsh) {
		fprintf(f, "\tmov ");
		if (rtype(i->to) == RTmp)
			fprintf(f, "%s", rname[i->to.val]);
		else if (rtype(i->to) == RSlot)
			fprintf(f, "word [bp%+ld]", (long)slot(i->to, fn));
		fprintf(f, ", word ");
		emit_memref(i->arg[0], fn, f);
		fputc('\n', f);
		goto unwind_load;
	}
	if (i->op == Oloadub) {
		/* If dst has an 8-bit form, clear it first then load the byte.
		 * Skip this fast path when the address operand uses the same
		 * register as the destination — the `xor dst, dst` would
		 * destroy the address before we read from it.  This happens
		 * after addr_fixup_reg / swap_bx have already routed the
		 * address through BX and rega happened to allocate the dst
		 * to BX as well. */
		if (rtype(i->to) == RTmp && i->to.val <= RBX) {
			int dst = i->to.val;
			int addr_clash = 0;
			if (rtype(i->arg[0]) == RTmp && i->arg[0].val == dst)
				addr_clash = 1;
			else if (rtype(i->arg[0]) == RMem) {
				Mem *m = &fn->mem[i->arg[0].val];
				if (rtype(m->base) == RTmp && m->base.val == dst)
					addr_clash = 1;
				if (rtype(m->index) == RTmp && m->index.val == dst)
					addr_clash = 1;
			}
			if (!addr_clash) {
				fprintf(f, "\txor %s, %s\n", rname[dst], rname[dst]);
				fprintf(f, "\tmov %s, byte ", rname8[dst]);
				emit_memref(i->arg[0], fn, f);
				fputc('\n', f);
				goto unwind_load;
			}
		}
		/* Otherwise route through AL: AH := 0, AL := byte, then mov dst, ax.
		 * Save/restore AX if dst isn't AX. */
		if (rtype(i->to) == RTmp && i->to.val == RAX) {
			fprintf(f, "\txor ax, ax\n");
			fprintf(f, "\tmov al, byte ");
			emit_memref(i->arg[0], fn, f);
			fputc('\n', f);
			goto unwind_load;
		}
		if (save_ax) fprintf(f, "\tpush ax\n");
		fprintf(f, "\txor ax, ax\n");
		fprintf(f, "\tmov al, byte ");
		emit_memref(i->arg[0], fn, f);
		fputc('\n', f);
		if (rtype(i->to) == RTmp)
			{ if (strcmp(rname[i->to.val], "ax") != 0) fprintf(f, "\tmov %s, ax\n", rname[i->to.val]); }
		else if (rtype(i->to) == RSlot)
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		if (save_ax) fprintf(f, "\tpop ax\n");
		goto unwind_load;
	}
	if (i->op == Oloadsb) {
		/* AL := byte; CBW; (mov dst, ax) — must go through AX for CBW. */
		if (rtype(i->to) == RTmp && i->to.val == RAX) {
			fprintf(f, "\tmov al, byte ");
			emit_memref(i->arg[0], fn, f);
			fputc('\n', f);
			fprintf(f, "\tcbw\n");
			goto unwind_load;
		}
		if (save_ax) fprintf(f, "\tpush ax\n");
		fprintf(f, "\tmov al, byte ");
		emit_memref(i->arg[0], fn, f);
		fputc('\n', f);
		fprintf(f, "\tcbw\n");
		if (rtype(i->to) == RTmp)
			{ if (strcmp(rname[i->to.val], "ax") != 0) fprintf(f, "\tmov %s, ax\n", rname[i->to.val]); }
		else if (rtype(i->to) == RSlot)
			fprintf(f, "\tmov word [bp%+ld], ax\n", (long)slot(i->to, fn));
		if (save_ax) fprintf(f, "\tpop ax\n");
		goto unwind_load;
	}
	goto end_load_block;
unwind_load:
	if (ld_bad) {
		swap_bx(&i->to, ld_bad, fn);
		swap_bx(&i->arg[0], ld_bad, fn);
		fprintf(f, "\txchg bx, %s\n", rname[ld_bad]);
	}
	return;
end_load_block:
	(void)0;
	}

	/* Special handling for Osalloc (stack allocation) */
	if (i->op == Osalloc) {
		Con *c;
		int64_t val;

		/* Get the allocation size from arg[0] */
		if (rtype(i->arg[0]) != RCon)
			die("Osalloc requires constant argument");

		c = &fn->con[i->arg[0].val];
		val = c->bits.i;

		if (val < 0) {
			/* Negative value = deallocate (add to sp) */
			fprintf(f, "\tadd sp, %"PRId64"\n", -val);
		} else {
			/* Positive value = allocate (sub from sp) */
			fprintf(f, "\tsub sp, %"PRId64"\n", val);
		}

		/* If destination is not R, copy SP to destination */
		if (!req(i->to, R) && rtype(i->to) == RTmp) {
			fprintf(f, "\tmov %s, sp\n", rname[i->to.val]);
		}

		return;
	}

	/* Find the appropriate format string */
	for (o = 0; omap[o].op != NOp; o++) {
		if (omap[o].op == i->op) {
			if (omap[o].cls == i->cls ||
			    omap[o].cls == Ka ||
			    (omap[o].cls == Ki && (i->cls == Kw || i->cls == Kl)))
				break;
		}
	}

	if (omap[o].op == NOp) {
		/* Instruction not in table */
		die("i8086: unsupported instruction (op %d cls %d) — no entry in omap[]", i->op, i->cls);
	}

	fmt = omap[o].fmt;

	/* Detect the three i8086 fixups that may apply to this instruction:
	 *
	 *  1. Addressing fixup (outer): if a memory operand (%M0/%M1) uses
	 *     AX/CX/DX as base, those aren't legal 8086 base regs — wrap with
	 *     `xchg bx, <reg>` and remap RBX↔bad in every Ref.
	 *  2. Byte-store fixup: Ostoreb's value (%B0) on SI/DI/BP/SP has no
	 *     8-bit form — copy through AX with push/pop.
	 *  3. setCC fixup: cmp dest (%B=) on SI/DI/BP/SP has no 8-bit form —
	 *     wrap cmp+setcc+movzx in push ax/pop ax.
	 *
	 * The addressing fixup must be the OUTERMOST wrap because it relies
	 * on the swap_bx mutation seeing the original operand registers.
	 * Byte-store fixup runs INSIDE addressing fixup (after swap_bx) so
	 * its `mov ax, <src>` doesn't fight with a swapped AX.  setCC fixup
	 * also runs inside addressing fixup (though Oc*w never have %M
	 * operands, so addressing fixup is a no-op for them in practice).
	 */
	{
		int bad = 0;
		int needs_byte_store = 0;
		int needs_setcc = 0;
		int save_ax;
		char *p;

		for (p = fmt; *p; p++)
			if (p[0] == '%' && p[1] == 'M' && (p[2] == '0' || p[2] == '1')) {
				bad = addr_fixup_reg(p[2] == '0' ? i->arg[0] : i->arg[1], fn);
				if (bad)
					break;
			}

		if (bad) {
			fprintf(f, "\txchg bx, %s\n", rname[bad]);
			swap_bx(&i->to, bad, fn);
			swap_bx(&i->arg[0], bad, fn);
			swap_bx(&i->arg[1], bad, fn);
		}

		/* While BX is exchanged with another register, the pushed one may
		 * hold the other's value: save it whatever is live. */
		save_ax = bad || islive(RAX);

		/* Two-address fixup: format strings of the form `op %=, %1`
		 * encode the constraint that the destination register must
		 * already hold arg[0]'s value (since 8086 ops like add/sub/and
		 * read-modify-write the first operand).  rega's coalescer hints
		 * but doesn't guarantee this, so when arg[0] and to ended up in
		 * different physical registers we must materialize the copy.
		 *
		 * Detect the pattern by scanning fmt for both "%=" and "%1".
		 * If matched, and arg[0] is a tmp/slot/const distinct from to,
		 * emit a `mov to, arg[0]` first.  We also rewrite arg[0] to
		 * equal to so emitf prints the expected `op to, arg1`.
		 *
		 * When the op is commutative and arg[1] is the same reg as to
		 * (but arg[0] is not), swapping arg[0] and arg[1] first avoids
		 * a clobber: the `mov to, arg[0]` would otherwise overwrite
		 * arg[1]'s live value in to.  After the swap, arg[0] is what
		 * was already in to (the mov is a no-op or skipped) and arg[1]
		 * holds the other operand for the read-modify-write.
		 */
		{
			int has_eq = 0, has_1 = 0;
			for (p = fmt; *p; p++) {
				if (p[0] == '%' && p[1] == '=') has_eq = 1;
				if (p[0] == '%' && p[1] == '1') has_1 = 1;
			}
			if (has_eq && has_1
			    && rtype(i->to) == RTmp
			    && optab[i->op].commutes
			    && !req(i->arg[1], R)
			    && req(i->arg[1], i->to)
			    && !req(i->arg[0], i->to)) {
				Ref tmp = i->arg[0];
				i->arg[0] = i->arg[1];
				i->arg[1] = tmp;
			}
			if (has_eq && has_1
			    && rtype(i->to) == RTmp
			    && !req(i->arg[0], R)
			    && !req(i->arg[0], i->to)) {
				/* For non-commutative ops (sub, sar, shr, shl)
				 * we couldn't swap operands if arg[1] aliases to;
				 * the dst-mov below would clobber arg[1]'s live
				 * value.  Save it in a scratch reg with push/pop
				 * so the op consumes the preserved copy.
				 *
				 * The scratch must be distinct from BOTH the
				 * destination (== arg[1] here) and arg[0].  It
				 * was once hardcoded to BX: with to==BX the
				 * "save" degenerated to `mov bx, bx`, the
				 * dst-mov below clobbered it, and the trailing
				 * `pop bx` discarded the op's result — so
				 * `right_pad -= p` compiled to a no-op and
				 * MicroPython's mp_print_strn right-pad loop
				 * ("%-5d" % 7) spun forever.  An arg[0] living
				 * in BX would likewise have been clobbered by
				 * the save before being read.  Pinned by
				 * sub_arg1_alias_probe.c (pad_out2). */
				int rescue_arg1 = (!optab[i->op].commutes
				    && !req(i->arg[1], R)
				    && rtype(i->arg[1]) == RTmp
				    && req(i->arg[1], i->to));
				int scr = RBX;
				int save_scr = 0;
				if (rescue_arg1) {
					int scrcand[4], k;
					scrcand[0] = RBX;
					scrcand[1] = RCX;
					scrcand[2] = RSI;
					scrcand[3] = RDI;
					for (k = 0; k < 4; k++) {
						scr = scrcand[k];
						if (i->to.val == (uint)scr)
							continue;
						if (rtype(i->arg[0]) == RTmp
						    && i->arg[0].val == (uint)scr)
							continue;
						break;
					}
					save_scr = bad || islive(scr);
					if (save_scr) fprintf(f, "\tpush %s\n", rname[scr]);
					fprintf(f, "\tmov %s, %s\n",
						rname[scr], rname[i->arg[1].val]);
					i->arg[1] = TMP(scr);
				}
				if (rtype(i->arg[0]) == RTmp
				    && i->arg[0].val != i->to.val) {
					fprintf(f, "\tmov %s, %s\n",
						rname[i->to.val], rname[i->arg[0].val]);
					i->arg[0] = i->to;
				} else if (rtype(i->arg[0]) == RCon) {
					Con *cc = &fn->con[i->arg[0].val];
					if (cc->type == CBits) {
						int64_t v = cc->bits.i;
						if (i->cls == Kw) v = (int64_t)(int16_t)v;
						fprintf(f, "\tmov %s, %"PRIi64"\n",
							rname[i->to.val], v);
					} else if (cc->type == CAddr) {
						fprintf(f, "\tmov %s, ", rname[i->to.val]);
						emitaddr(cc, f);
						fprintf(f, "\n");
					}
					i->arg[0] = i->to;
				} else if (rtype(i->arg[0]) == RSlot) {
					fprintf(f, "\tmov %s, word [bp%+ld]\n",
						rname[i->to.val],
						(long)slot(i->arg[0], fn));
					i->arg[0] = i->to;
				}
				/* If we pushed the scratch, restore it after
				 * emitf prints the op. */
				if (rescue_arg1) {
					/* emit the op now and pop the scratch after.
					 * Easiest: call emitf directly here, then pop,
					 * then `return`.  We replicate the addressing-
					 * fixup unwind that the normal code path
					 * would do. */
					emitf(fmt, i, fn, f);
					if (save_scr) fprintf(f, "\tpop %s\n", rname[scr]);
					if (bad) {
						swap_bx(&i->to, bad, fn);
						swap_bx(&i->arg[0], bad, fn);
						swap_bx(&i->arg[1], bad, fn);
						fprintf(f, "\txchg bx, %s\n",
							rname[bad]);
					}
					return;
				}
			}
		}

		needs_byte_store = (i->op == Ostoreb
		    && rtype(i->arg[0]) == RTmp
		    && (i->arg[0].val == RSI || i->arg[0].val == RDI
		        || i->arg[0].val == RBP || i->arg[0].val == RSP
		        || i->arg[0].val == RES || i->arg[0].val == RDS));

		needs_setcc = (INRANGE(i->op, Oceqw, Ocultw)
		    && rtype(i->to) == RTmp
		    && (i->to.val == RSI || i->to.val == RDI
		        || i->to.val == RBP || i->to.val == RSP
		        || i->to.val == RES || i->to.val == RDS));

		/* 8086 mem-to-mem fixup: a store/copy whose value is a stack slot
		 * (rega spilled both ends) produces `mov [dst], [src]` which is
		 * illegal — 8086 has no memory-to-memory form.  Hoist through AX.
		 * Applies to Ostore[bhw] (slot source) and to Ocopy when both
		 * arg[0] and to ended up as slots. */
		{
			int is_slot_store = (i->op == Ostoreb || i->op == Ostoreh
			    || i->op == Ostorew) && rtype(i->arg[0]) == RSlot;
			int is_slot_copy = (i->op == Ocopy && i->cls == Kw
			    && rtype(i->arg[0]) == RSlot && rtype(i->to) == RSlot);

			if (is_slot_store || is_slot_copy) {
				Ref orig = i->arg[0];
				if (save_ax) fprintf(f, "\tpush ax\n");
				fprintf(f, "\tmov ax, word [bp%+ld]\n", (long)slot(orig, fn));
				i->arg[0] = TMP(RAX);
				emitf(fmt, i, fn, f);
				i->arg[0] = orig;
				if (save_ax) fprintf(f, "\tpop ax\n");
				if (bad) {
					swap_bx(&i->to, bad, fn);
					swap_bx(&i->arg[0], bad, fn);
					swap_bx(&i->arg[1], bad, fn);
					fprintf(f, "\txchg bx, %s\n", rname[bad]);
				}
				return;
			}
		}

		if (needs_byte_store) {
			Ref orig = i->arg[0];
			if (save_ax) fprintf(f, "\tpush ax\n");
			fprintf(f, "\tmov ax, %s\n", rname[orig.val]);
			i->arg[0] = TMP(RAX);
			emitf(fmt, i, fn, f);
			i->arg[0] = orig;
			if (save_ax) fprintf(f, "\tpop ax\n");
		} else if (needs_setcc) {
			fprintf(f, "\tpush ax\n");
			emitf(fmt, i, fn, f);
			fprintf(f, "\tpop ax\n");
		} else {
			emitf(fmt, i, fn, f);
		}

		if (bad) {
			swap_bx(&i->to, bad, fn);
			swap_bx(&i->arg[0], bad, fn);
			swap_bx(&i->arg[1], bad, fn);
			fprintf(f, "\txchg bx, %s\n", rname[bad]);
		}
	}
}

/* Block labels are function-local in QBE IL, but they are printed bare
 * here, so a label an earlier function of this output printed is given
 * this function's number. minic numbers its labels per file, so its
 * output is unchanged; a front end that numbers them per function
 * (libqbellvm) would otherwise give nasm the same label twice. */
static char **lblset;
static uint lblcap, lbln, lblfn;

static uint
lblhash(char *s)
{
	uint h = 2166136261u;
	for (; *s; s++)
		h = (h ^ (uchar)*s) * 16777619u;
	return h;
}

static int
lblseen(char *s, int add)
{
	uint i, j;
	char **old;

	if (add && 2 * (lbln + 1) > lblcap) {
		old = lblset;
		j = lblcap;
		lblcap = lblcap ? 2 * lblcap : 1024;
		lblset = emalloc(lblcap * sizeof lblset[0]);
		lbln = 0;
		for (i = 0; i < j; i++)
			if (old[i])
				lblseen(old[i], 1);
		free(old);
	}
	if (!lblcap)
		return 0;
	for (i = lblhash(s) & (lblcap - 1); lblset[i]; i = (i + 1) & (lblcap - 1))
		if (strcmp(lblset[i], s) == 0)
			return 1;
	if (add) {
		lblset[i] = s;
		lbln++;
	}
	return 0;
}

static void
uniqlabels(Fn *fn)
{
	Blk *b;
	char buf[64], *n;
	uint k;

	lblfn++;
	for (b = fn->start; b; b = b->link) {
		if (!b->name[0])
			continue;
		if (lblseen(b->name, 0)) {
			for (k = 0;; k++) {
				if (k)
					snprintf(buf, sizeof buf, "%.40s_f%u_%u", b->name, lblfn, k);
				else
					snprintf(buf, sizeof buf, "%.40s_f%u", b->name, lblfn);
				if (!lblseen(buf, 0))
					break;
			}
			n = emalloc(strlen(buf) + 1);
			strcpy(n, buf);
			b->name = n;
		}
	}
	/* kept past this function, whose memory is freed after it */
	for (b = fn->start; b; b = b->link)
		if (b->name[0]) {
			n = emalloc(strlen(b->name) + 1);
			strcpy(n, b->name);
			lblseen(n, 1);
		}
}

/* The callee-saved registers, in the order they are pushed. */
static const int calleesave[] = { RBX, RSI, RDI };

/* The line that stands for an epilogue until the saves are known. */
/* BX, SI and DI must be preserved across calls: rega keeps live values in
 * them there (i8086_rclob in targ.c).  A function saves those in `save`.  The
 * word of one it does not save is part of the frame, where slot() expects it.
 * `env`: the frame's last two words are DX and AX. */
static void
prologue(uint save, int env, Fn *fn, FILE *f)
{
	int k, frame;

	fprintf(f, "\tpush bp\n");
	fprintf(f, "\tmov bp, sp\n");
	frame = 2 * fn->slot;
	for (k = 0; k < 3; k++)
		if (save & GPRBIT(calleesave[k]))
			fprintf(f, "\tpush %s\n", rname[calleesave[k]]);
		else
			frame += 2;
	if (env) {
		if (frame > 2 * fn->slot)
			fprintf(f, "\tsub sp, %d\n", frame - 2 * fn->slot);
		fprintf(f, "\tpush dx\n\tpush ax\n");
		frame = 2 * fn->slot - 4;
		if (frame > 0)
			fprintf(f, "\tsub sp, %d\n", frame);
	} else if (fn->slot > 0)
		fprintf(f, "\tsub sp, %d\n", frame);
}

/* Undo prologue().  SP is where it left it unless `moved`. */
static void
epilogue(uint save, int moved, Fn *fn, FILE *f)
{
	int k, n;

	n = 0;
	for (k = 0; k < 3; k++)
		if (save & GPRBIT(calleesave[k]))
			n += 2;
	if (fn->slot > 0 || moved) {
		if (n)
			fprintf(f, "\tlea sp, [bp-%d]\n", n);
		else
			fprintf(f, "\tmov sp, bp\n");
	}
	for (k = 2; k >= 0; k--)
		if (save & GPRBIT(calleesave[k]))
			fprintf(f, "\tpop %s\n", rname[calleesave[k]]);
	fprintf(f, "\tpop bp\n");
}

/* The text written to t, which is rewound for the next function. */
static char *
readback(FILE *t)
{
	char *s;
	long n;

	n = ftell(t);
	if (n < 0 || ferror(t))
		die("i8086: cannot write a function's text");
	s = emalloc(2*n + 1);	/* i8086_peep()'s */
	rewind(t);
	if (fread(s, 1, n, t) != (size_t)n)
		die("i8086: cannot read a function's text");
	s[n] = 0;
	rewind(t);
	return s;
}

/* The words i stores to the outgoing arguments, the first of them *s, if a push
 * can take its place; 0 if it is no such store. */
static int
argwords(Ins *i, Fn *fn, int *s)
{
	Ref r;

	r = i->arg[0];
	if (!isstore(i->op) || rtype(i->arg[1]) != RSlot || ispair(i->arg[1]))
		return 0;
	*s = rsval(i->arg[1]);
	if (*s < 0 || *s >= fn->arg_slot_top)
		return 0;
	if (i->op == Ostorew
	 && (rtype(r) == RTmp || rtype(r) == RSlot || rtype(r) == RCon))
		return 1;
	if (i->op == Ostorel && (rtype(r) == RSlot || rtype(r) == RCon))
		return 2;
	if (i->op == Ostores && rtype(r) == RSlot)
		return 2;
	return 0;
}

/* The arguments stored last before a call, from its first one up, are pushed.
 * SP stands at the first argument all through the function, so `add sp, 2n`
 * and n pushes write the same n words and leave it there.  A push is shorter
 * than a store and needs no register between two words of the frame.  selcall()
 * stores the last argument first.
 *
 * What stands between two of the stores runs with SP inside the arguments, the
 * words below it not yet written: it may push and pop.  Sets push[k] for each
 * such store of b, to n+1 for the first and to 1 for the others. */
static void
findpushes(Blk *b, Fn *fn, int *push)
{
	Ins *i;
	int k, j, n, w, s, first;

	for (k = 0; k < (int)b->nins; k++)
		push[k] = 0;
	for (k = 0; k < (int)b->nins; k++) {
		if (!iscall(b->ins[k].op))
			continue;
		n = 0;
		first = -1;
		for (j = k; j-- > 0;) {
			i = &b->ins[j];
			if (iscall(i->op) || i->op == Oasm)
				break;
			w = argwords(i, fn, &s);
			if (w == 0) {
				if (rtype(i->to) == RSlot && !ispair(i->to)
				 && rsval(i->to) >= 0
				 && rsval(i->to) < fn->arg_slot_top)
					break;
				if (isstore(i->op)
				 && rtype(i->arg[1]) == RSlot
				 && rsval(i->arg[1]) >= 0
				 && rsval(i->arg[1]) < fn->arg_slot_top)
					break;
				continue;
			}
			if (s != n)
				break;
			n += w;
			first = j;
			push[j] = 1;
		}
		if (n == 1)
			push[first] = 0;
		else if (n > 1)
			push[first] = n + 1;
	}
}

static void
emitpush(Ins *i, int n, Fn *fn, FILE *f)
{
	static const int regs[] = { RCX, RAX, RDX, RBX, RSI, RDI };
	Ref r;
	int hi, k;

	if (n > 1)
		fprintf(f, "\tadd sp, %d\n", 2 * (n - 1));
	r = i->arg[0];
	for (hi = i->op != Ostorew; hi >= 0; hi--) {
		if (rtype(r) != RCon) {
			fprintf(f, "\tpush ");
			cmpword(r, hi, fn, f);
			fputc('\n', f);
			continue;
		}
		/* no 8086 pushes a constant */
		for (k = 0; k < 6; k++)
			if (!islive(regs[k]))
				break;
		if (k < 6) {
			opword("mov", regs[k], r, hi, fn, f);
			fprintf(f, "\tpush %s\n", rname[regs[k]]);
		} else {
			fprintf(f, "\tpush ax\n\tmov ");
			cmpword(i->arg[1], hi, fn, f);
			fprintf(f, ", ");
			cmpword(r, hi, fn, f);
			fputc('\n', f);
		}
	}
}

void
i8086_emitfn(Fn *fn, FILE *out)
{
	static int *push;
	static uint npush;
	static FILE *body;
	FILE *f;
	Blk *b;
	Ins *i;
	char *text, *s, env[64];
	uint save;
	int hasasm, moved, n;

	if (chk_on == -1)
		chk_on = (getenv("QBE_EMIT_CHK") != 0);
	i8086_pair(fn);
	i8086_liveregs(fn);

	/* Emit memory model header (once per output file) */
	emit_model_header(out);
	uniqlabels(fn);

	/* Function header */
	fprintf(out, "\n");
	if (fn->lnk.isr) {
		/* Interrupt handler: emit two CS-addressable data words ahead
		 * of the entry label, inside the same `.text` region so
		 * asm_to_omf.py keeps them glued to the function when it
		 * splits oversized TUs at function boundaries.
		 *
		 *   _qbe_isr_es_<fn>:  static ES save slot.  The Victor 9000
		 *       BIOS ROM handlers clobber ES without saving it, so the
		 *       interrupted ES must live in static memory, never on
		 *       the stack (newlibc INTERRUPT_HANDLER_PATTERN.md,
		 *       hardware-validated).
		 *   _qbe_isr_dg_<fn>:  `dw DGROUP` — link-time group selector
		 *       (MZ reloc / raw-binary absolute patch, the proven
		 *       libstub `_dgroup_para` pattern).  Read with a cs:
		 *       override so the prologue can load DS=DGROUP without
		 *       trusting the interrupted DS.
		 *
		 * Both live in the code segment: real-mode RAM is writable and
		 * cs: reaches them from the handler regardless of model. */
		fprintf(out, ".text\n");
		fprintf(out, "_qbe_isr_es_%s:\n\tdw 0\n", fn->name);
		fprintf(out, "_qbe_isr_dg_%s:\n\tdw DGROUP\n", fn->name);
		if (fn->lnk.export)
			fprintf(out, ".globl %s%s\n", T.assym, fn->name);
		fprintf(out, "%s%s:\n", T.assym, fn->name);
	} else {
		emitfnlnk(fn->name, &fn->lnk, out);
	}

	/* MASM `proc far/near` directive removed.  emitfnlnk above already
	 * emitted the prefixed entry label; far calls are signaled by the
	 * `call far` instruction at the call site, not by a function-level
	 * directive.  NASM (and OMF linkers) don't need or want it.  RETF
	 * is emitted explicitly at the epilogue. */

	if (fn->lnk.isr) {
		/* Interrupt-handler prologue, wrapped OUTSIDE the standard
		 * frame, which saves BX, SI and DI:
		 *   1. ES -> static memory FIRST (never stacked — Victor BIOS
		 *      ROM handlers corrupt ES; see the header words above).
		 *   2. Save every caller-visible register the body or its
		 *      callees may touch (bx/si/di are saved by the standard
		 *      frame below).
		 *   3. DS = ES = DGROUP from the CS-local selector word; the
		 *      interrupted DS/ES are arbitrary (BIOS, DOS, far ops),
		 *      and generated code assumes both point at DGROUP. */
		fprintf(out, "\tmov [cs:_qbe_isr_es_%s], es\n", fn->name);
		fprintf(out, "\tpush ax\n");
		fprintf(out, "\tpush cx\n");
		fprintf(out, "\tpush dx\n");
		fprintf(out, "\tpush ds\n");
		fprintf(out, "\tmov ds, [cs:_qbe_isr_dg_%s]\n", fn->name);
		fprintf(out, "\tmov ax, ds\n");
		fprintf(out, "\tmov es, ax\n");
	}
	/* The body goes to a buffer: which registers to save is read from it. */
	if (!body && !(body = tmpfile()))
		die("i8086: cannot make a temporary file");
	f = body;
	hasasm = moved = 0;
	for (b = fn->start; b; b = b->link) {
		if (b->nins > npush) {
			npush = 2 * b->nins;
			free(push);
			push = emalloc(npush * sizeof push[0]);
		}
		for (i = b->ins; i < &b->ins[b->nins]; i++)
			moved |= i->op == Oasm || i->op == Osalloc;
	}

	/* Emit blocks */
	for (b = fn->start; b; b = b->link) {
		/* Skip empty-name blocks; these creep in at function epilogues
		 * and would emit a stray bare `:` line. */
		if (b != fn->start && b->name[0] != 0)
			fprintf(f, "%s:\n", b->name);

		live_block(b, fn);
		if (moved)
			memset(push, 0, b->nins * sizeof push[0]);
		else
			findpushes(b, fn, push);
		for (i = b->ins; i < &b->ins[b->nins]; i++) {
			g_live = live_buf[i - b->ins];
			g_ne = i == &b->ins[b->nins-1] ? nesucc(b) : 0;
			if (chk_on)
				chk_mark_ins(i, f);
			hasasm |= i->op == Oasm;
			if (push[i - b->ins])
				emitpush(i, push[i - b->ins], fn, f);
			else
				emitins(i, fn, f);
			cmp_kl_high(i, fn, f);
		}

		if (chk_on) {
			if (fn->lnk.isr
			    && (b->jmp.type == Jret0 || b->jmp.type == Jretw
			        || b->jmp.type == Jretl || b->jmp.type == Jretf0
			        || b->jmp.type == Jretfw || b->jmp.type == Jretfl)) {
				/* ISR ret region: the epilogue restores the
				 * INTERRUPTED context — every register (and ES/DS)
				 * legitimately ends different from region entry.
				 * The `isr` tag tells the checker to skip; the
				 * epilogue is one fixed template, not bracket
				 * logic. */
				fprintf(f, "\t; CHKT %d live=isr\n", b->jmp.type);
			} else {
				fprintf(f, "\t; CHKT %d live=", b->jmp.type);
				chk_print_live(i8086_liveout(b), f);
				fputc('\n', f);
			}
		}

		/* Emit jump */
		switch (b->jmp.type) {
		case Jhlt:
			/* Unreachable. The 8086 has no undefined-instruction
			 * trap (amd64's ud2), and hlt resumes at the next
			 * interrupt, so halt for good. */
			inslbl++;
			fprintf(f, ".L_hlt_%u:\n\thlt\n\tjmp .L_hlt_%u\n", inslbl, inslbl);
			break;
		case Jret0:
		case Jretw:
		case Jretl:
		case Jretf0:
		case Jretfw:
		case Jretfl:
			fprintf(f, "%c\n", EPILOGUE);
			if (fn->lnk.isr) {
				/* Interrupt-handler epilogue: unwind the standard
				 * frame, then the outer ISR save set, then restore
				 * ES from static memory LAST (cs: override — DS is
				 * already the interrupted value) and iret.  Both
				 * near- and far-ret IR forms end in iret. */
				fprintf(f, "\tpop ds\n");
				fprintf(f, "\tpop dx\n");
				fprintf(f, "\tpop cx\n");
				fprintf(f, "\tpop ax\n");
				fprintf(f, "\tmov es, [cs:_qbe_isr_es_%s]\n",
					fn->name);
				fprintf(f, "\tiret\n");
				break;
			}
			if (b->jmp.type == Jretf0 || b->jmp.type == Jretfw
			    || b->jmp.type == Jretfl)
				/* RETF pops both IP and CS (4 bytes total) —
				 * medium/large/huge memory models. */
				fprintf(f, "\tretf\n");
			else
				fprintf(f, "\tret\n");
			break;
		case Jjmp:
			if (b->s1 != b->link && b->s1->name[0])
				fprintf(f, "\tjmp %s\n", b->s1->name);
			break;
		case Jjnz: {
			Ref jr = b->jmp.arg;
			if (rtype(jr) == RTmp
			    && jr.val >= 0
			    && jr.val < (int)(sizeof rname / sizeof rname[0])
			    && rname[jr.val] != 0) {
				fprintf(f, "\ttest %s, %s\n",
					rname[jr.val], rname[jr.val]);
			} else if (rtype(jr) == RSlot) {
				/* rega spilled the jjnz condition.  We MUST NOT route
				 * through any GPR — rega may place a live SSA temp in
				 * any caller-save reg at block end (the phi-edge moves
				 * in the successor's edge block expect those values).
				 * Use `cmp mem, 0` which sets ZF directly without
				 * touching any register. */
				fprintf(f, "\tcmp word [bp%+ld], 0\n",
					(long)slot(jr, fn));
			} else if (rtype(jr) == RCon) {
				/* Constant jjnz — fold at emit time. */
				Con *c = &fn->con[jr.val];
				if (c->type == CBits && c->bits.i == 0) {
					/* Always-false: only the s2 branch matters. */
					if (b->s2 != b->link && b->s2->name[0])
						fprintf(f, "\tjmp %s\n",
							b->s2->name);
					break;
				}
				if (c->type == CBits) {
					/* Non-zero constant: always-true. */
					if (b->s1->name[0])
						fprintf(f, "\tjmp %s\n",
							b->s1->name);
					break;
				}
				/* Address constant — non-zero at link time. */
				if (b->s1->name[0])
					fprintf(f, "\tjmp %s\n", b->s1->name);
				break;
			} else {
				fprintf(f, "\t; XXX bad jjnz operand: rtype=%d val=%d\n",
				        rtype(jr), jr.val);
				fprintf(f, "\ttest ax, ax\n");
			}
			emitjcc(Cine, b, f);
			break;
		}
		default:
			if (INRANGE(b->jmp.type, Jjf, Jjf + NCmpI - 1)) {
				chkflags(b, fn);
				emitjcc(b->jmp.type - Jjf, b, f);
				break;
			}
			/* Unsupported jump type */
			die("i8086: unsupported jump type %d at end of @%s",
			    b->jmp.type, b->name);
		}
	}

	/* An interrupt handler interrupts code that saved nothing, and inline
	 * asm may write what it does not name (`int`). */
	text = readback(body);
	if (!hasasm)
		i8086_peep(text, fn);
	save = i8086_named(text);
	if (fn->lnk.isr || hasasm)
		save = GPRBIT(RBX) | GPRBIT(RSI) | GPRBIT(RDI);
	/* An environment stored first, in the frame's last words (pair.c), is
	 * pushed: 30 clocks where the stores take 44. */
	n = sprintf(env, "\tmov word [bp-%d], ax\n\tmov word [bp-%d], dx\n",
		10, 8);
	if (strncmp(text, env, n) != 0)
		n = 0;
	prologue(save, n != 0, fn, out);
	for (s = text + n; *s; s++)
		if (*s == EPILOGUE && s[1] == '\n') {
			epilogue(save, moved, fn, out);
			s++;
		} else
			fputc(*s, out);
	free(text);

	/* MASM `endp` directive removed (not used by NASM). */
}

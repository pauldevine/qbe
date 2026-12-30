#include "../all.h"

typedef struct I8086Op I8086Op;

/* 8086/286/386 16-bit registers */
enum I8086Reg {
	/* General purpose 16-bit registers */
	/* caller-save (by convention) */
	RAX = RXX + 1,  /* AX - accumulator */
	RCX,            /* CX - counter */
	RDX,            /* DX - data */

	/* callee-save (by convention) */
	RBX,            /* BX - base */
	RSI,            /* SI - source index */
	RDI,            /* DI - destination index */

	/* globally live */
	RBP,            /* BP - base pointer (frame pointer) */
	RSP,            /* SP - stack pointer */

	/* Segment registers (for far pointer support) */
	RES,            /* ES - Extra Segment (used for far data access) */
	RDS,            /* DS - Data Segment */
	/* Note: CS (Code Segment) is not directly accessible */
	/* Note: SS (Stack Segment) is implicitly BP/SP relative */

	/* No FPU registers initially - can add 8087 support later */

	NFPR = 0,       /* no floating point registers */
	NGPR = RSP - RAX + 1,
	NGPS = RDX - RAX + 1,  /* caller-save GPRs */
	NFPS = 0,
	NCLR = RDI - RBX + 1,  /* callee-save GPRs */
	NSEG = RDS - RES + 1,  /* segment registers */
};
MAKESURE(reg_not_tmp, RSP < (int)Tmp0);
/* minic's asm_clobber_bit() emits inline-asm clobber masks as BIT(reg)
 * using these fixed GP register numbers; pin them so a reorder of the
 * enum above breaks the build instead of silently mis-mapping clobbers. */
MAKESURE(asm_clobber_regnums,
	RAX==1 && RCX==2 && RDX==3 && RBX==4 && RSI==5 && RDI==6);

struct I8086Op {
	char nmem;  /* number of memory operands allowed */
	char zflag; /* sets zero flag */
	char wide;  /* word vs byte operation */
};

/* targ.c */
extern int i8086_rsave[];
extern int i8086_rclob[];
extern I8086Op i8086_op[];

/* count.c */
void i8086_count(Fn *);

/* abi.c */
bits i8086_retregs(Ref, int[2]);
bits i8086_argregs(Ref, int[2]);
void i8086_abi(Fn *);

/* sink.c */
void i8086_sink(Fn *);

/* range.c */
void i8086_range(Fn *);
uint64_t i8086_most(Ref, Blk *, Fn *);
Ins *i8086_rangedef(Ref, Fn *);
void i8086_rangeis(Ref, Ref);
void i8086_rangeend(void);

/* low.c */
int i8086_mulsteps(uint32_t, int);
void i8086_low(Fn *);

/* isel.c */
void i8086_isel(Fn *);

/* pair.c */
/* A 32-bit value kept in two registers.  It is named as a slot is, by a
 * number past any frame's: an emitter that does not know pairs asks slot()
 * for its offset, which ends the compile. */
enum { PairBase = 1 << 24 };
#define PAIR(lo, hi) SLOT(PairBase + 8*(lo) + (hi))

static inline int
ispair(Ref r)
{
	return rtype(r) == RSlot && rsval(r) >= PairBase;
}

/* word 0 (low) or 1 (high) of a pair */
static inline int
pairreg(Ref r, int hi)
{
	return hi ? rsval(r) & 7 : (rsval(r) - PairBase) >> 3;
}

void i8086_pair(Fn *);
int i8086_pairon(void);
int i8086_pairop(Ins *, Fn *, int[2]);

/* peep.c */
uint i8086_named(const char *);
void i8086_peep(char *, Fn *);
#define EPILOGUE '\1'	/* a line of the text: undo the prologue here */
#define ENVCALL "\t; reads dx:ax"	/* ends a call that passes an environment */

/* emit.c */
#define ISGPR(v)   ((v) >= RAX && (v) <= RDI)
#define GPRBIT(v)  (1u << ((v) - RAX))
#define ALLGPR     (GPRBIT(RDI + 1) - 1)
int i8086_fardata(void);
void i8086_liveregs(Fn *);
uint i8086_liveout(Blk *);
uint i8086_liveins(Ins *, Fn *, uint);
void i8086_emitfn(Fn *, FILE *);

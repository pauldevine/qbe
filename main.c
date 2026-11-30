#include "all.h"
#include "config.h"
#include <ctype.h>
#ifdef DOS
#include "dosgetopt.h"
#else
#include <getopt.h>
#endif

Target T;

char debug['Z'+1] = {
	['P'] = 0, /* parsing */
	['M'] = 0, /* memory optimization */
	['N'] = 0, /* ssa construction */
	['C'] = 0, /* copy elimination */
	['G'] = 0, /* gvn/gcm */
	['K'] = 0, /* if-conversion */
	['A'] = 0, /* abi lowering */
	['I'] = 0, /* instruction selection */
	['L'] = 0, /* liveness */
	['S'] = 0, /* spilling */
	['R'] = 0, /* reg. allocation */
};

extern Target T_amd64_sysv;
extern Target T_amd64_apple;
extern Target T_amd64_win;
extern Target T_arm64;
extern Target T_arm64_apple;
extern Target T_rv64;
extern Target T_i8086;

static Target *tlist[] = {
	&T_amd64_sysv,
	&T_amd64_apple,
	&T_amd64_win,
	&T_arm64,
	&T_arm64_apple,
	&T_rv64,
	&T_i8086,
	0
};
static FILE *outf;
static int dbg;

/* Memory model names for command line */
static struct {
	char *name;
	enum MemModel model;
} mmodels[] = {
	{ "tiny",    Mtiny },
	{ "small",   Msmall },
	{ "medium",  Mmedium },
	{ "compact", Mcompact },
	{ "large",   Mlarge },
	{ "huge",    Mhuge },
	{ 0, 0 }
};

static void
data(Dat *d)
{
	if (dbg)
		return;
	emitdat(d, outf);
	if (d->type == DEnd) {
		fputs("/* end data */\n\n", outf);
		freeall();
	}
}

static void
func(Fn *fn)
{
	uint n;

	if (dbg)
		fprintf(stderr, "**** Function %s ****", fn->name);
	if (debug['P']) {
		fprintf(stderr, "\n> After parsing:\n");
		printfn(fn, stderr);
	}
	T.abi0(fn);
	fillcfg(fn);
	filluse(fn);
	asmvol(fn);   /* keep inline-asm operand slots in memory (before markvol) */
	markvol(fn);  /* propagate C volatile from allocs to their loads/stores */
	promote(fn);
	filluse(fn);
	ssa(fn);
	filluse(fn);
	ssacheck(fn);
	fillalias(fn);
	loadopt(fn);
	filluse(fn);
	fillalias(fn);
	coalesce(fn);
	filluse(fn);
	filldom(fn);
	ssacheck(fn);
	gvn(fn);
	fillcfg(fn);
	simplcfg(fn);
	filluse(fn);
	filldom(fn);
	gcm(fn);
	filluse(fn);
	ssacheck(fn);
	if (T.cansel) {
		ifconvert(fn);
		fillcfg(fn);
		filluse(fn);
		filldom(fn);
		ssacheck(fn);
	}
	T.abi1(fn);
	simpl(fn);
	fillcfg(fn);
	filluse(fn);
	T.isel(fn);
	fillcfg(fn);
	filllive(fn);
	fillloop(fn);
	fillcost(fn);
	spill(fn);
	rega(fn);
	fillcfg(fn);
	simpljmp(fn);
	fillcfg(fn);
	assert(fn->rpo[0] == fn->start);
	for (n=0;; n++)
		if (n == fn->nblk-1) {
			fn->rpo[n]->link = 0;
			break;
		} else
			fn->rpo[n]->link = fn->rpo[n+1];
	if (!dbg) {
		T.emitfn(fn, outf);
		fprintf(outf, "/* end function %s */\n\n", fn->name);
	} else
		fprintf(stderr, "\n");
	freeall();
}

static void
dbgfile(char *fn)
{
	emitdbgfile(fn, outf);
}

int
main(int ac, char *av[])
{
	Target **t;
	FILE *inf, *hf;
	char *f, *sep;
	int c, m;
	enum MemModel memmodel = Mflat; /* Will be set properly after target selection */
	int splitstack = 0;
	int alloc4align = 4;

	T = Deftgt;
	outf = stdout;
	while ((c = getopt(ac, av, "a:hd:m:o:st:")) != -1)
		switch (c) {
		case 'a':
			/* alloc4's alignment (i8086): 4, the IL's, by default;
			 * 2 keeps alloc4 slots 2-aligned.  Applied after target
			 * selection, like -m. */
			if (strcmp(optarg, "2") == 0)
				alloc4align = 2;
			else if (strcmp(optarg, "4") == 0)
				alloc4align = 4;
			else {
				fprintf(stderr, "-a takes 2 or 4, not '%s'\n", optarg);
				exit(1);
			}
			break;
		case 's':
			/* Split stack (SS != DS); i8086 far-data models only.
			 * Applied after target selection, like -m. */
			splitstack = 1;
			break;
		case 'd':
			for (; *optarg; optarg++)
				if (isalpha(*optarg)) {
					debug[toupper(*optarg)] = 1;
					dbg = 1;
				}
			break;
		case 'm':
			/* Memory model selection (for 8086 target) */
			for (m=0;; m++) {
				if (!mmodels[m].name) {
					fprintf(stderr, "unknown memory model '%s'\n", optarg);
					fprintf(stderr, "valid models: tiny, small, medium, compact, large, huge\n");
					exit(1);
				}
				if (strcmp(optarg, mmodels[m].name) == 0) {
					memmodel = mmodels[m].model;
					break;
				}
			}
			break;
		case 'o':
			if (strcmp(optarg, "-") != 0) {
				outf = fopen(optarg, "w");
				if (!outf) {
					fprintf(stderr, "cannot open '%s'\n", optarg);
					exit(1);
				}
			}
			break;
		case 't':
			if (strcmp(optarg, "?") == 0) {
				puts(T.name);
				exit(0);
			}
			for (t=tlist;; t++) {
				if (!*t) {
					fprintf(stderr, "unknown target '%s'\n", optarg);
					exit(1);
				}
				if (strcmp(optarg, (*t)->name) == 0) {
					T = **t;
					break;
				}
			}
			break;
		case 'h':
		default:
			hf = c != 'h' ? stderr : stdout;
			fprintf(hf, "%s [OPTIONS] {file.ssa, -}\n", av[0]);
			fprintf(hf, "\t%-11s prints this help\n", "-h");
			fprintf(hf, "\t%-11s output to file\n", "-o file");
			fprintf(hf, "\t%-11s generate for a target among:\n", "-t <target>");
			fprintf(hf, "\t%-11s ", "");
			for (t=tlist, sep=""; *t; t++, sep=", ") {
				fprintf(hf, "%s%s", sep, (*t)->name);
				if (*t == &Deftgt)
					fputs(" (default)", hf);
			}
			fprintf(hf, "\n");
			fprintf(hf, "\t%-11s memory model for i8086:\n", "-m <model>");
			fprintf(hf, "\t%-11s tiny, small, medium, compact, large, huge\n", "");
			fprintf(hf, "\t%-11s split stack (SS != DS; i8086 far-data models)\n", "-s");
			fprintf(hf, "\t%-11s alloc4's alignment for i8086: 4 (default) or 2\n", "-a <n>");
			fprintf(hf, "\t%-11s dump debug information\n", "-d <flags>");
			exit(c != 'h');
		}

	/* Apply memory model if specified */
	if (memmodel != Mflat) {
		if (strcmp(T.name, "i8086") != 0) {
			fprintf(stderr, "warning: memory model only applies to i8086 target\n");
		}
		T.memmodel = memmodel;
	}

	if (alloc4align == 2) {
		if (strcmp(T.name, "i8086") != 0) {
			fprintf(stderr, "error: -a 2 requires -t i8086\n");
			exit(1);
		}
		T.alloc4align2 = 1;
	}

	/* Apply split-stack: only meaningful for i8086 far-data models,
	 * where every register-indirect near deref is stack-derived. */
	if (splitstack) {
		if (strcmp(T.name, "i8086") != 0
		    || (T.memmodel != Mcompact && T.memmodel != Mlarge
		        && T.memmodel != Mhuge)) {
			fprintf(stderr, "error: -s (split stack) requires "
			        "-t i8086 with -m compact/large/huge\n");
			exit(1);
		}
		T.splitstack = 1;
	}

	do {
		f = av[optind];
		if (!f || strcmp(f, "-") == 0) {
			inf = stdin;
			f = "-";
		} else {
			inf = fopen(f, "r");
			if (!inf) {
				fprintf(stderr, "cannot open '%s'\n", f);
				exit(1);
			}
		}
		parse(inf, f, dbgfile, data, func);
		fclose(inf);
	} while (++optind < ac);

	if (!dbg)
		T.emitfin(outf);

	exit(0);
}

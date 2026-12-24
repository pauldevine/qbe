#include "all.h"

/* What the emitted text of a function says.
 *
 * i8086_emitfn() writes a function's body to a buffer and reads it back here
 * before it writes the prologue.  The emitters take scratch registers as they
 * go, so only the text knows every register a function uses. */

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

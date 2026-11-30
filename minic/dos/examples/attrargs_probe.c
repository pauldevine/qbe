/*
 * attrargs_probe.c -- GNU attribute grammar gate (2026-11-30).
 *
 * Pins the attribute forms upstream MicroPython (post-v1.27 merge) needs:
 *
 *   1. Attributes WITH ARGUMENTS -- no_sanitize("float-cast-overflow")
 *      (py/obj.h), aligned(2), format(printf, 1, 2), section("..."),
 *      nested arguments.  Parsed and dropped (no codegen meaning here).
 *      A string argument must NOT leave a dead data string behind, and
 *      must not disturb the real string literals around it (the probe
 *      prints one declared right after an attribute string).
 *   2. `__attribute__((x)) static inline T f(...)` -- attribute BEFORE
 *      the storage class (py/obj.h mp_float_hash).
 *   3. `static inline __attribute__((x)) T f(...)` and the `inline static
 *      __attribute__` / `inline __attribute__` orders (py/gc.c
 *      gc_verify_ptr_get_area).
 *   4. The same prefixes on file-scope DATA (static, initialized).
 *
 * Build:  tools/build-example.sh --model=medium minic/dos/examples/attrargs_probe.c
 * Verify: tools/run-dos-exe.sh build/examples/attrargs_probe/attrargs_probe.exe \
 *             | diff - minic/dos/tests/attrargs_probe.golden.txt
 *
 * Wired into tools/test-dos.sh under the medium runtime section.
 */
#include <stdio.h>

/* Feature 1: attributes with arguments. */
__attribute__((no_sanitize("float-cast-overflow")))
static int hash_of(int v) { return v * 31; }

__attribute__((naked, no_sanitize("unreachable"), aligned(2)))
int twice(int v) { return v + v; }

int say(const char *s) __attribute__((format(printf, 1, 0)));
int say(const char *s) { return printf("%s\r\n", s); }

__attribute__((section(".text.probe"), weak, aligned(4)))
const char *after_attr_string(void) { return "literal after attribute string"; }

/* Feature 2: attribute before `static inline`. */
__attribute__((always_inline)) static inline int add3(int v) { return v + 3; }

/* Feature 3: attribute after `static inline` / `inline static` / `inline`. */
static inline __attribute__((always_inline)) int *pick(int *a, int *b, int first)
{
	return first ? a : b;
}
inline static __attribute__((noinline)) int sub1(int v) { return v - 1; }
inline __attribute__((noinline)) int neg(int v) { return -v; }

/* Feature 4: the same prefixes on static data. */
__attribute__((aligned(2))) static int tbl[3] = { 7, 8, 9 };
static inline __attribute__((aligned(2))) int tbl2[2] = { 40, 2 };

int main()
{
	int x = 1, y = 2;

	printf("hash=%d twice=%d (want 93,14)\r\n", hash_of(3), twice(7));
	say("format-attributed prototype ok");
	say(after_attr_string());
	printf("add3=%d sub1=%d neg=%d (want 8,9,-4)\r\n", add3(5), sub1(10), neg(4));
	printf("pick=%d,%d (want 1,2)\r\n", *pick(&x, &y, 1), *pick(&x, &y, 0));
	printf("tbl=%d tbl2=%d (want 24,42)\r\n", tbl[0] + tbl[1] + tbl[2], tbl2[0] + tbl2[1]);
	return 0;
}

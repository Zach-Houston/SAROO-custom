/* tools/rachk (README.md): the compact engine (Firm_MCU/RA/lean.c) against rcheevos on random
 * achievements. Each "set" is a handful of condition strings drawn from rcheevos's grammar (every
 * flag, size and operator, hits, pauses, resets, pointer chains, sums, Remember/Recall, floats,
 * BCD and inverted reads, groups repeated between achievements), activated in a stock rcheevos
 * runtime and compiled from it; then, frame by frame over a small RAM that changes at random,
 * every achievement's state and measured value must agree.
 *   lfuzz.exe <seed> <sets> <frames> [achievements a set]
 * Prints the count checked and, for any difference, the seed, the set, the frame and the
 * achievement's string. LFUZZ_BUG=1 runs the compact engine twice every 50th frame, to show the
 * check sees a difference. Exit 1 on a difference. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rc_internal.h"
#include "lean.h"

/* rcheevos is built with its allocator renamed to the module's (build.bat): the C library's here */
void *ra_malloc(size_t n) { return malloc(n); }
void *ra_calloc(size_t a, size_t b) { return calloc(a, b); }
void *ra_realloc(void *p, size_t n) { return realloc(p, n); }
void ra_free(void *p) { free(p); }
unsigned long ra_strtoul(const char *s, char **e, int b) { return strtoul(s, e, b); }

static unsigned long long rs;
static unsigned rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (unsigned)(rs >> 11); }
static unsigned rnd_n(unsigned n) { return rnd() % n; }

#define RAM_SIZE 0x10000
static unsigned char ram[RAM_SIZE];
static uint32_t peek(uint32_t a, uint32_t n, void *ud)
{
	uint32_t v = 0, i;
	(void)ud;
	for (i = 0; i < n; i++) v |= (uint32_t)((a + i < RAM_SIZE) ? ram[a + i] : 0) << (8 * i);
	return v;
}
static void ev(const rc_runtime_event_t *e) { (void)e; }
static void lev(void *ud, uint32_t id, int event) { (void)ud; (void)id; (void)event; }

static char lean_mem[4 << 20], lean_scratch[4 << 20];
static size_t lean_used;
static void *lean_alloc(void *ud, size_t n)
{
	void *p;
	(void)ud;
	n = (n + 7) & ~(size_t)7;
	if (lean_used + n > sizeof(lean_mem)) return NULL;
	p = lean_mem + lean_used;
	lean_used += n;
	return p;
}

/* the grammar */
static const char *sizes[] = { "0xH", "0x ", "0xX", "0xM", "0xN", "0xO", "0xP", "0xQ", "0xR", "0xS", "0xT", "0xL", "0xU", "0xK", "0xW",
                               "0xG", "0xI", "0xJ", "fF", "fB", "fH", "fI", "fM", "fL", "0x" };
static const char *ops[] = { "=", "!=", "<", "<=", ">", ">=", "*", "/", "&", "^", "%", "+", "-" };
static const char *flags[] = { "", "", "", "", "P:", "R:", "A:", "A:", "B:", "C:", "D:", "N:", "O:", "M:", "Q:", "I:", "I:", "T:", "K:", "Z:", "G:" };

static void gen_operand(char *o, int left)
{
	unsigned r = rnd_n(100);
	if (r < 60 || left) {                                        /* memory */
		const char *pre = "";
		switch (rnd_n(12)) { case 0: case 1: pre = "d"; break; case 2: pre = "p"; break; case 3: pre = "b"; break; case 4: pre = "~"; break; default: break; }
		sprintf(o, "%s%s%04x", pre, sizes[rnd_n(sizeof(sizes) / sizeof(sizes[0]))], rnd_n(100) < 90 ? rnd_n(0x100) : rnd_n(0x1000));
	} else if (r < 85) {                                         /* an integer */
		switch (rnd_n(5)) {
		case 0: sprintf(o, "%u", rnd_n(300)); break;
		case 1: sprintf(o, "h%x", rnd_n(0x10000)); break;
		case 2: sprintf(o, "v-%u", rnd_n(100)); break;
		case 3: sprintf(o, "%u", rnd_n(3)); break;
		default: sprintf(o, "%u", rnd()); break;
		}
	} else if (r < 95) {                                         /* a float */
		sprintf(o, "f%u.%u", rnd_n(50), rnd_n(100));
	} else {
		strcpy(o, "{recall}");
	}
}

static void gen_condition(char *c, int *had_measured)
{
	char a[64], b[64];
	const char *f = flags[rnd_n(sizeof(flags) / sizeof(flags[0]))];
	const char *op = ops[rnd_n(sizeof(ops) / sizeof(ops[0]))];
	if ((f[0] == 'M' || f[0] == 'G') && (*had_measured)++)
		f = "";
	gen_operand(a, 1);
	gen_operand(b, 0);
	if (f[0] == 'M' || f[0] == 'G') {                            /* a measured target: a hit count or a constant */
		if (rnd_n(2)) sprintf(c, "%s%s%s%s.%u.", f, a, op, b, 1 + rnd_n(20));
		else sprintf(c, "%s%s%s%u", f, a, ops[rnd_n(6)], 1 + rnd_n(50));
		return;
	}
	if (rnd_n(4) == 0)
		sprintf(c, "%s%s%s%s.%u.", f, a, op, b, 1 + rnd_n(6));
	else if (rnd_n(8) == 0)
		sprintf(c, "%s%s%s%s(%u)", f, a, op, b, 1 + rnd_n(30));
	else if ((f[0] == 'A' || f[0] == 'B' || f[0] == 'I' || f[0] == 'K') && rnd_n(2))
		sprintf(c, "%s%s", f, a);                                /* a modifying flag alone: * 1 */
	else
		sprintf(c, "%s%s%s%s", f, a, op, b);
}

static char groups_seen[64][1024];
static int ngroups_seen;

static void gen_group(char *g)
{
	int n = 1 + rnd_n(7), i, had_measured = 0;
	char c[200];
	if (ngroups_seen && rnd_n(5) == 0) {                         /* a group used before: shared storage */
		strcpy(g, groups_seen[rnd_n(ngroups_seen)]);
		return;
	}
	g[0] = 0;
	for (i = 0; i < n; i++) {
		gen_condition(c, &had_measured);
		if (i) strcat(g, "_");
		strcat(g, c);
	}
	if (ngroups_seen < 64) strcpy(groups_seen[ngroups_seen++], g);
}

static void gen_achievement(char *s)
{
	int n = 1 + (rnd_n(3) == 0 ? rnd_n(3) : 0), i;
	char g[1024];
	s[0] = 0;
	for (i = 0; i < n; i++) {
		gen_group(g);
		if (i) strcat(s, "S");
		strcat(s, g);
	}
}

int main(int argc, char **argv)
{
	unsigned long long seed = argc > 1 ? strtoull(argv[1], NULL, 10) : 1;
	int sets = argc > 2 ? atoi(argv[2]) : 100, frames = argc > 3 ? atoi(argv[3]) : 1000, per = argc > 4 ? atoi(argv[4]) : 12;
	int si, bad = 0, checked = 0, parsed = 0, tried = 0, bug = getenv("LFUZZ_BUG") != NULL;
	static char strs[64][4096];
	for (si = 0; si < sets; si++) {
		rc_runtime_t rt;
		LEAN *L = NULL;
		int i, n = 0, fr, lr, sbad = 0;
		rs = seed * 1000003ull + (unsigned long long)si * 7919ull + 1;
		rc_runtime_init(&rt);
		ngroups_seen = 0;
		for (i = 0; i < per && n < 64; i++) {
			gen_achievement(strs[n]);
			tried++;
			if (rc_runtime_activate_achievement(&rt, (uint32_t)(n + 1), strs[n], NULL, 0) == RC_OK) { n++; parsed++; }
		}
		lean_used = 0;
		lr = lean_compile(&rt, lean_alloc, NULL, lean_scratch, sizeof(lean_scratch), &L);
		if (lr != LEAN_OK) {
			printf("seed %llu set %d: lean_compile error %d\n", seed, si, lr);
			bad++;
			rc_runtime_destroy(&rt);
			continue;
		}
		memset(ram, 0, sizeof(ram));
		for (fr = 0; fr < frames; fr++) {
			int k, li;
			/* a few bytes change; now and then a byte is set small, so pointers land in the RAM */
			for (k = 0; k < 4; k++) {
				unsigned a = rnd_n(100) < 90 ? rnd_n(0x100) : rnd_n(0x1000);
				ram[a] = (unsigned char)(rnd_n(3) == 0 ? rnd_n(8) : rnd());
			}
			if (fr % 97 == 0) { unsigned a = rnd_n(0x100); ram[a] = 0; ram[a + 1] = 0; }
			rc_runtime_do_frame(&rt, ev, peek, NULL, NULL);
			lean_do_frame(L, peek, NULL, lev, NULL);
			if (bug && fr % 50 == 49)
				lean_do_frame(L, peek, NULL, lev, NULL);
			for (li = 0; li < lean_trigger_count(L); li++) {
				uint32_t id = lean_trigger_id(L, li);
				rc_trigger_t *t = rc_runtime_get_achievement(&rt, id);
				checked++;
				if (!t) { printf("seed %llu set %d: achievement %u missing in rcheevos\n", seed, si, id); sbad++; continue; }
				if (t->state != lean_trigger_state(L, li) || t->measured_value != lean_trigger_measured(L, li)) {
					if (sbad < 3)
						printf("seed %llu set %d frame %d achievement %u: state %d (compact %d), measured %u (compact %u)\n  %s\n",
						       seed, si, fr, id, t->state, lean_trigger_state(L, li), t->measured_value, lean_trigger_measured(L, li), strs[id - 1]);
					sbad++;
				}
			}
			if (sbad) break;
		}
		if (sbad) bad++;
		rc_runtime_destroy(&rt);
	}
	printf("%d sets of %d frames: %d of %d strings parsed, %d achievement-frames checked: %s\n",
	       sets, frames, parsed, tried, checked, bad ? "DIFFERENT" : "the same every frame; OK: identical");
	if (bad)
		printf("%d sets DIFFERENT\n", bad);
	return bad ? 1 : 0;
}

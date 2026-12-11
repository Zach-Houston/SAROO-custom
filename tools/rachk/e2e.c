/* tools/rachk (README.md): the whole watch path on the PC, against rcheevos reading memory
 * itself. For each set: the module's ra_load() (Firm_MCU/RA/ra.c itself, the card's file, the
 * heap as on the MCU) builds the watch list; the Saturn's hook as ra_runs.h specifies it (the
 * install and the frame, over a fake work RAM in the real byte order) reads it every frame and
 * writes the log; the module replays the log (apply(): the
 * shadow, frame_end(), rcheevos). A second rcheevos runtime, the same achievements as the module
 * activated (their condition strings rewritten as the module does), reads the fake RAM in RA's
 * byte order directly. Every frame both runtimes' achievements must agree: state and measured
 * value. The RAM changes randomly at the watched bytes, and every few frames each pointer base is
 * pointed somewhere valid for its chain (so INDIRECT and INDIRECT_PREV reads land in RAM and move).
 * With SH2_FW and SH2_SYMS set, the firmware's own frame (ra_hook_s.S's machine code) runs too, on
 * an SH-2 interpreter, and must log what the model logs (sh2run.c). A third runtime, the compact
 * engine (Firm_MCU/RA/lean.c, devdocs/15), is compiled from the module's rcheevos after its
 * load and fed the same shadow each frame: every achievement's state and measured value must be
 * the module's, every frame (LEAN=0 leaves it out).
 *   e2e.exe <frames> <set.txt>...      (the heap laid out as on the MCU: its third block 115,864 bytes, from the module's region of 2026-10-30, without rcheevos, to SRAM3's end) */
#define __attribute__(x)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include "main.h"
#include "ra.h"
#include "lean.h"

static char pc_watch[0x2000];
static char pc_words[0x6000];
static char pc_log[0x3000];
static char pc_jingle[RA_JINGLE_MAX];
static char pc_heap[1 << 23];
static char ref_heap[1 << 24];
#undef RA_WATCH_MCU
#define RA_WATCH_MCU ((char*)pc_watch)
#undef RA_WORDS_MCU
#define RA_WORDS_MCU ((char*)pc_words)
#undef RA_LOG_MCU
#define RA_LOG_MCU ((char*)pc_log)
#undef RA_JINGLE_MCU
#define RA_JINGLE_MCU pc_jingle
static u32 pc_order[2048];                /* RA_ORDER_MCU: the load's order (8 KB) */
#undef RA_ORDER_MCU
#define RA_ORDER_MCU pc_order
static char pc_arena[5 << 20], pc_scratch[2 << 20];   /* the SDRAM arena rcheevos parses into, and lean_compile()'s scratch */
#undef RA_ARENA_MCU
#define RA_ARENA_MCU pc_arena
#undef RA_ARENA_END
#define RA_ARENA_END (pc_arena + sizeof(pc_arena))
#undef RA_SCRATCH_MCU
#define RA_SCRATCH_MCU pc_scratch
#undef RA_SCRATCH_END
#define RA_SCRATCH_END (pc_scratch + sizeof(pc_scratch))
static char pc_blob[1 << 20];               /* the module's blob, packed and loaded back */
#define RA_BLOB_BUF  pc_blob
#define RA_BLOB_MAX  sizeof(pc_blob)
#undef RA_END
#define RA_END (pc_heap + sizeof(pc_heap))
char Image$$RA$$ZI$$Base[8], Image$$RA$$ZI$$Limit[8];
#define RA_PC_BOTH   /* the module runs its rcheevos beside the compact engine each frame, at the same moment, to compare */

#include "ra.c"

/* the App's services, as pcrun.c */
static char pc_game[512], pc_launch[1024];
static FRESULT pc_open(FIL *fp, const TCHAR *path, BYTE mode)
{
	char p[1024];
	if (mode & FA_WRITE) { fp->f = NULL; return FR_OK; }
	if (!strcmp(path, "/SAROO/playtime.txt")) snprintf(p, sizeof(p), "%s", pc_launch);
	else if (!strcmp(path, "/SAROO/ra/nolean")) { fp->f = NULL; return (getenv("LEAN") && !atoi(getenv("LEAN"))) ? FR_OK : FR_NO_FILE; }
	else if (!strncmp(path, "/SAROO/ra/", 10) && strstr(path, ".txt"))
		snprintf(p, sizeof(p), "%s\\%s", getenv("PC_RA_DIR") ? getenv("PC_RA_DIR") : "E:\\SAROO\\ra", path + 10);
	else return FR_NO_FILE;
	fp->f = fopen(p, "rb");
	return fp->f ? FR_OK : FR_NO_FILE;
}
static FRESULT pc_close(FIL *fp) { if (fp->f) fclose(fp->f); fp->f = NULL; return FR_OK; }
static FRESULT pc_read(FIL *fp, void *b, UINT n, UINT *got) { *got = fp->f ? (UINT)fread(b, 1, n, fp->f) : 0; return FR_OK; }
static FRESULT pc_write(FIL *fp, const void *b, UINT n, UINT *put) { (void)fp; (void)b; *put = n; return FR_OK; }
static FRESULT pc_lseek(FIL *fp, FSIZE_t o) { if (fp->f) fseek(fp->f, (long)o, SEEK_SET); return FR_OK; }
static void pc_nop(void) {}
static void pc_delay(unsigned int ms) { (void)ms; }
static unsigned int pc_ticks(void) { return (unsigned int)(clock() / (CLOCKS_PER_SEC / 100)); }
static int pc_fill(unsigned char *s) { (void)s; return 0; }
static int pc_zero(void) { return 0; }
static void pc_led(int ev) { (void)ev; }
static int pc_printk(char *fmt, ...)
{
	va_list ap;
	if (!getenv("PC_VERBOSE")) return 0;
	va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
	return 0;
}
static int (*pc_mix)(unsigned char *);
static const RA_API pc_api = { pc_open, pc_close, pc_read, pc_write, pc_lseek, pc_nop, pc_nop, pc_delay, pc_ticks,
                               pc_fill, pc_zero, pc_zero, pc_led, pc_printk, &pc_mix };

/******************************************************************************/
/* the fake work RAM: real[x] is the real byte at the real address RA address x maps to
   (0x000000-0x0FFFFF low work RAM, 0x100000-0x1FFFFF high) */
static unsigned char realm[0x200000];

/* ra_hook.c's, with the Saturn's memory as realm[] */
static u32 h_real(u32 a, u32 n)          /* 1: all in work RAM (real() != 0) */
{
	if ((a & 0xfffff) + n > 0x100000) return 0;
	return a < 0x200000;
}
static u32 h_rb(u32 x) { return h_real(x ^ 1, 1) ? realm[x ^ 1] : 0; }
static u32 h_read_size(u32 a, u32 size)
{
	static const u8 bytes[] = {1, 2, 3, 4, 2, 3, 4};
	u32 v = 0, n, i;
	if (size >= 7) return 0;
	n = bytes[size];
	if (h_real(a, n) == 0) return 0;
	if (size <= RA_SIZE_32) { for (i = 0; i < n; i++) v |= h_rb(a + i) << (8 * i); }
	else { for (i = 0; i < n; i++) v = (v << 8) | h_rb(a + i); }
	return v;
}
static u32 h_arith(u32 v, u32 op, u32 c)
{
	switch (op) {
	case RA_OP_ADD: return v + c; case RA_OP_SUB: return v - c; case RA_OP_MULT: return v * c;
	case RA_OP_DIV: return c ? v / c : 0; case RA_OP_AND: return v & c; case RA_OP_XOR: return v ^ c;
	case RA_OP_MOD: return c ? v % c : 0; case RA_OP_SUBFROM: return c - v; default: return 0;
	}
}
/* the hook's own arrays (in SDRAM on the Saturn), at ra_hook.h's offsets */
static u32 h_frame, h_first, h_count, h_words, h_runs, h_rnext;
static u32 recs[8192][2];
static int nrec;
static void h_log(u32 e, u32 v) { if (nrec < 8192) { recs[nrec][0] = (e << 16) | (h_frame & 0xffff); recs[nrec][1] = v; nrec++; } }
/* the words and the entries: the hook's own code (Firm_Saturn/ra_runs.h), its arrays here,
   the game's memory from the fake RAM; E2E_RUNS_BUG (a word) and E2E_BUG (the entries' reads)
   break it on purpose (the check must see it) */
static u32 pc_keys[1536], pc_blkh[96], pc_blks[192], pc_ent[600], pc_elast[300], pc_eprev[300], pc_eprior[300];
static u16 pc_stream[1536], pc_idx[1536];
static u32 h_word(u32 a)
{
	if (getenv("E2E_RUNS_BUG") && a == ((u32*)pc_words)[0]) return 0;
	return h_real(a, 4) ? ((u32)realm[a] << 24 | (u32)realm[a + 1] << 16 | (u32)realm[a + 2] << 8 | realm[a + 3]) : 0;
}
#define RR_KEYS         pc_keys
#define RR_RUN32        pc_keys
#define RR_RUNH         pc_keys
#define RR_STREAM       pc_stream
#define RR_BLKH         pc_blkh
#define RR_BLKS         pc_blks
#define RR_IDX          pc_idx
#define RR_WORDADDR(k)  (((u32*)pc_words)[k])
#define RR_BASE(w)      ((w) * 4)
#define RR_AT(b, p)     h_word((b) + (p) * 4)
#define RR_LOG(k, v)    (h_log((k), (v)), (void)wpos, (void)lo)
#define RE_ENT          pc_ent
#define RE_LAST         pc_elast
#define RE_PREV         pc_eprev
#define RE_PRIOR        pc_eprior
#define RE_SRC(i, k)    (((u32*)(pc_watch + RA_WATCH_ENTRIES + (i) * 16))[k])
#define RE_READ(a, s)   h_read_size((a) + (getenv("E2E_BUG") ? 1 : 0), (s))
#define RE_ARITH(v, o, c) h_arith((v), (o), (c))
#include "../../Firm_Saturn/ra_runs.h"
static void h_install(void)
{
	u32 *w = (u32*)pc_watch;
	int r;
	h_count = w[1] & 0xffff;
	h_words = w[2];
	h_frame = h_rnext = 0;
	h_first = 1;
	r = rr_build(h_words);
	if (r < 0) { printf("   rr_build: too many runs\n"); r = 0; }
	h_runs = (u32)r;
	re_build(h_count);
}
/* a frame as ra_hook_s.S does it: the words, the refresh, the entries, the end */
static void h_ra_frame(void)
{
	u32 n = h_count, nw = h_words, wp = 0;
	rr_frame(h_runs, h_first, &wp, 0);
	rr_refresh(h_rnext, nw, &wp, 0);
	h_rnext = (h_rnext + 1 >= nw + n) ? 0 : h_rnext + 1;
	re_frame(n, nw, h_first, &wp, 0);
	h_log(RA_LOG_END, h_frame);
	h_first = 0;
	h_frame++;
}
#include "sh2run.c"

/******************************************************************************/
/* the reference: rcheevos on the fake RAM in RA's order */
static uint32_t ref_peek(uint32_t a, uint32_t n, void *ud)
{
	uint32_t v = 0, i;
	(void)ud;
	for (i = 0; i < n; i++) v |= (uint32_t)((a + i < 0x200000) ? realm[(a + i) ^ 1] : 0) << (8 * i);
	return v;
}
static void ref_ev(const rc_runtime_event_t *e) { (void)e; }
static rc_runtime_t ref;

/* every memory reference rcheevos keeps, plain or modified (sums, pointer reads), named by what
   it reads, so the module's and the reference's can be paired and their values compared each
   frame: what the module's shadow gives rcheevos, read by read */
/* (named by a 64-bit hash of the whole description, which runs to many KB in a long sum) */
static unsigned long long hmix(unsigned long long h, unsigned long long v) { return (h ^ v) * 1099511628211ull; }
static unsigned long long okey(const rc_operand_t *op);
static unsigned long long mkey(const rc_memref_t *m)
{
	unsigned long long h = 14695981039346656037ull;
	if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
		const rc_modified_memref_t *mm = (const rc_modified_memref_t*)m;
		h = hmix(h, 0x4d4f44);
		h = hmix(h, okey(&mm->parent));
		h = hmix(h, mm->modifier_type);
		h = hmix(h, okey(&mm->modifier));
	} else {
		h = hmix(h, m->address);
	}
	return hmix(h, m->value.size);
}
static unsigned long long okey(const rc_operand_t *op)
{
	unsigned long long h = 1469598103934665603ull;
	h = hmix(h, op->type);
	h = hmix(h, op->memref_access_type);
	h = hmix(h, op->size);
	if (rc_operand_is_memref(op)) return hmix(h, mkey(op->value.memref));
	if (op->type == RC_OPERAND_RECALL) return h;          /* (its value: a pointer into its own runtime) */
	return hmix(h, op->value.num);
}
typedef struct { const rc_memref_t *m; unsigned long long key; } MK;
static int collect(rc_runtime_t *rt, MK *out, int max)
{
	rc_memref_list_t *ml;
	rc_modified_memref_list_t *mml;
	int n = 0, i;
	for (ml = &rt->memrefs->memrefs; ml; ml = ml->next)
		for (i = 0; i < ml->count && n < max; i++) { out[n].m = &ml->items[i]; out[n++].key = mkey(&ml->items[i]); }
	for (mml = &rt->memrefs->modified_memrefs; mml; mml = mml->next)
		for (i = 0; i < mml->count && n < max; i++) { out[n].m = &mml->items[i].memref; out[n++].key = mkey(&mml->items[i].memref); }
	return n;
}
static void describe(const rc_memref_t *m, char *out, int size)
{
	if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
		const rc_modified_memref_t *mm = (const rc_modified_memref_t*)m;
		snprintf(out, size, "modified (op %d) of %s%x, modifier %u", mm->modifier_type,
		         rc_operand_is_memref(&mm->parent) ? "the read at " : "a constant ",
		         rc_operand_is_memref(&mm->parent) ? mm->parent.value.memref->address : mm->parent.value.num, mm->modifier.value.num);
	} else {
		snprintf(out, size, "at %x size %d", m->address, m->value.size);
	}
}
static MK mk_mod[40000], mk_ref[40000];
static const rc_memref_t *pair_mod[40000], *pair_ref[40000];
static int npair;
static int watched_word(u32 a)
{
	int j;
	for (j = 0; j < word_n; j++) if (WORDS[j] == (a & ~3u)) return 1;
	return 0;
}

/* the compact engine is the module's own (ra_load() compiles it into the module's on-chip heap,
   as on the MCU; LEAN=0 in the environment puts the module's ra/nolean switch on, rcheevos
   evaluating as before); the module's unlocks are counted off its pending list */

static unsigned rng = 1;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static void put_ra(u32 a, u32 v, int n) { int k; for (k = 0; k < n; k++) if (a + k < 0x200000) realm[(a + k) ^ 1] = (v >> (8 * k)) & 0xff; }

int main(int argc, char **argv)
{
	int frames = atoi(argv[1]), fi, bad_sets = 0;
	A = &pc_api;
	no_runs = getenv("RA_NO_RUNS") && atoi(getenv("RA_NO_RUNS"));
	no_tables = getenv("RA_NO_TABLES") && atoi(getenv("RA_NO_TABLES"));   /* no index tables as words (ra.c tbl_decide()) */
	if (getenv("RA_BUDGET") && atoi(getenv("RA_BUDGET")) > 0) hook_budget = atoi(getenv("RA_BUDGET"));   /* tenths of a us; a measurement's list */   /* the lists without runs through a pointer (ra.c fold_runs()) */
	snprintf(pc_launch, sizeof(pc_launch), "%s", "e2e_playtime.txt");
	for (fi = 2; fi < argc; fi++) {
		const char *base = strrchr(argv[fi], '\\') ? strrchr(argv[fi], '\\') + 1 : argv[fi];
		FILE *lf, *sf;
		int r, fr, bad = 0, badr = 0, badl = 0, skipped = 0, missing = 0, t, nact = 0, chains = 0, prevs = 0, unlocks = 0;
		unsigned mod_peak = 0;
		LEAN *L;
		static char buf[1 << 21];
		size_t len;
		snprintf(pc_game, sizeof(pc_game), "%.*s", (int)(strlen(base) - 4), base);
		lf = fopen("e2e_playtime.txt", "wb"); fprintf(lf, "00000\t00000\t00000\t%s\n", pc_game); fclose(lf);
		/* the module, as on the MCU */
		{
			char *p0 = pc_heap;
			memset(heap_x, 0, sizeof(heap_x));
			heap_x[0][0] = p0; heap_x[0][1] = p0 + 35968; p0 += 35968 + 64;
			heap_x[1][0] = p0; heap_x[1][1] = p0 + 47616;
			heap_lo = p0 + 47616 + 64; heap_hi = heap_lo + 115864;
			heap_x[2][0] = heap_hi + 64; heap_x[2][1] = heap_hi + 64 + 65536;
		}
		memset(pc_watch, 0, sizeof(pc_watch)); memset(pc_words, 0, sizeof(pc_words));
		r = ra_load();
		if (r != 0) { printf("%-50.50s not watched (%d)\n", pc_game, r); continue; }
		mod_peak = heap_peak;                                      /* the module's on-chip pieces at most (the compact form) */
		for (t = 0; t < ent_n; t++) { if (ent[t].kind == RA_KIND_INDIRECT) chains++; if (ent[t].kind == RA_KIND_INDIRECT_PREV) prevs++; }
		/* the reference: its own heap (the module's on-chip pieces and arena left as they are, the
		   compact form and rcheevos's structures in them), the same achievements, strings as the
		   module rewrites them */
		heap_lo = ref_heap; heap_hi = ref_heap + sizeof(ref_heap); memset(heap_x, 0, sizeof(heap_x)); heap_reset_onchip();
		rc_runtime_init(&ref);
		sf = fopen(argv[fi], "rb"); len = fread(buf, 1, sizeof(buf) - 1, sf); fclose(sf); buf[len] = 0;
		{
			char *l, *next;
			/* in the module's order (its runtime's triggers, as it activated them: cheapest first
			   since 2026-10-30), since rcheevos shares memrefs by the order they come in, and in
			   another order some sums and pointer reads are built otherwise and wouldn't pair */
			static char *cond[2048];
			static unsigned cid[2048];
			unsigned nc = 0, k, q;
			for (l = buf; l && *l; l = next) {
				char *fld[8];
				next = strchr(l, '\n'); if (next) *next++ = 0;
				if (strlen(l) && l[strlen(l) - 1] == '\r') l[strlen(l) - 1] = 0;
				if (strncmp(l, "ach\t", 4) || split(l, fld, 8) < 8 || nc >= 2048) continue;
				cid[nc] = atou(fld[1]);
				cond[nc++] = fld[7];
			}
			for (k = 0; k < runtime.trigger_count; k++) {
				for (q = 0; q < nc; q++) if (cid[q] == runtime.triggers[k].id) break;
				if (q == nc) continue;
				drop_locks(cond[q]); fold_bits(cond[q]);
				if (rc_runtime_activate_achievement(&ref, cid[q], cond[q], NULL, 0) == RC_OK) nact++;
			}
		}
		/* the reads paired: each of the reference's (what the active achievements need) with the
		   module's of the same name; plain ones whose words aren't watched (rcheevos's unused
		   right sides of A:/B:, the address-0 filler) left out */
		{
			int nm = collect(&runtime, mk_mod, 40000), nr = collect(&ref, mk_ref, 40000), i, j, k2;
			npair = 0;
			skipped = missing = 0;
			for (i = 0; i < nr; i++) {
				const rc_memref_t *m = mk_ref[i].m;
				if (m->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF) {
					int nb = size_bytes(m->value.size), w = 1;
					for (k2 = 0; k2 < nb; k2++) w &= watched_word(m->address + k2);
					if (nb <= 0 || m->address >= 0x200000 || !w) { skipped++; continue; }
				}
				for (j = 0; j < nm; j++) if (mk_ref[i].key == mk_mod[j].key) break;
				if (j == nm) {
					char kk[256];
					describe(m, kk, sizeof(kk));
					if (missing < 3) printf("   unpaired: the reference's read %s (depth %d)\n", kk,
					                        m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF ? ((const rc_modified_memref_t*)m)->depth : 0);
					if (missing < 3 && m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
						const rc_modified_memref_t *x = (const rc_modified_memref_t*)m;
						int q;
						printf("     its parent: type %d size %d num %u; modifier: type %d size %d access %d\n", x->parent.type, x->parent.size,
						       x->parent.value.num, x->modifier.type, x->modifier.size, x->modifier.memref_access_type);
						for (q = 0; q < nm; q++) {
							const rc_memref_t *y = mk_mod[q].m;
							if (y->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
								const rc_modified_memref_t *z = (const rc_modified_memref_t*)y;
								if (z->modifier_type == x->modifier_type && !rc_operand_is_memref(&z->parent) && rc_operand_is_memref(&z->modifier) &&
								    rc_operand_is_memref(&x->modifier) && z->modifier.value.memref->address == x->modifier.value.memref->address)
									printf("     the module's like it: parent type %d size %d num %u; modifier type %d size %d access %d; memref size %d/%d\n",
									       z->parent.type, z->parent.size, z->parent.value.num, z->modifier.type, z->modifier.size, z->modifier.memref_access_type,
									       y->value.size, m->value.size);
							}
						}
					}
					missing++;
					continue;
				}
				pair_ref[npair] = m;
				pair_mod[npair++] = mk_mod[j].m;
			}
		}
		/* the compact engine: the module's, compiled by ra_load() */
		L = lean;
		/* the fake RAM, the hook, the frames */
		memset(realm, 0, sizeof(realm));
		rng = 777;
		h_install();
		sh_install();
		for (fr = 0; fr < frames; fr++) {
			int k;
			/* random bytes at the watched words (E2E_QUIET: none after the first frames, for the
			   SH-2's time on a frame where nothing changes) */
			if (getenv("E2E_QUIET") && fr >= 3) goto quiet;
			for (k = 0; k < 8 && word_n; k++) { u32 a = WORDS[rnd() % word_n] + (rnd() & 3); if (a < 0x200000) realm[a] = (unsigned char)rnd(); }
			/* every 7th frame: a pointer base aimed at a valid target for one of its chains, the target's bytes set */
			if (fr % 7 == 0) {
				for (t = 0; t < ent_n; t++) {
					if ((ent[t].kind == RA_KIND_INDIRECT || ent[t].kind == RA_KIND_INDIRECT_PREV || ent[t].kind == RA_KIND_INDIRECT_PRIOR) && (rnd() & 1)) {
						/* the chain back to its READ base through AND / ADD / SUB steps (Dragon Force's
						   I:0xW..&1048575): the base's raw value worked out so the pointer comes to tgt-c */
						int q = (int)ent[t].a, ok = 1, steps[16], ns = 0, s2;
						u32 tgt = (rnd() % 0x1ffff0), ptr = tgt - ent[t].c;
						while (q >= 0 && ent[q].kind == RA_KIND_ARITH && ns < 16) { steps[ns++] = q; q = (int)ent[q].a; }
						if (q < 0 || ent[q].kind != RA_KIND_READ) ok = 0;
						for (s2 = 0; ok && s2 < ns; s2++) {
							ENTRY *x = &ent[steps[s2]];
							if (x->op == RA_OP_AND) {
								if (ptr & ~x->c) { if (s2 == 0) { ptr &= x->c; tgt = ptr + ent[t].c; } else ok = 0; }
								ptr |= rnd() & ~x->c;
							}
							else if (x->op == RA_OP_ADD) ptr -= x->c;
							else if (x->op == RA_OP_SUB) ptr += x->c;
							else ok = 0;
						}
						if (ok) {
							ENTRY *b = &ent[q];
							int nb = (b->size == RA_SIZE_8) ? 1 : (b->size == RA_SIZE_16) ? 2 : (b->size == RA_SIZE_24) ? 3 : 4;
							if (b->size <= RA_SIZE_32) put_ra(b->a, ptr, nb);
							if (tgt < 0x1ffffc) put_ra(tgt, rnd(), 4);
						}
					}
				}
			}
		quiet:
			nrec = 0;
			h_ra_frame();
			sh_frame(fr);
			if (getenv("E2E_TRACE")) {
				u32 ta = (u32)strtoul(getenv("E2E_TRACE"), NULL, 16) & ~3u, q2, idxs = 0;
				for (q2 = 0; q2 < (u32)word_n; q2++) if ((((u32*)pc_words)[q2] & ~3u) == ta) { idxs++; }
				printf("   trace frame %d: word %06x = %08x (%u in the list);", fr, ta, h_word(ta), idxs);
				for (k = 0; k < nrec; k++) if ((recs[k][0] >> 16) < (u32)word_n && (((u32*)pc_words)[recs[k][0] >> 16] & ~3u) == ta) printf(" logged #%u %08x", recs[k][0] >> 16, recs[k][1]);
				printf("\n");
			}
			for (k = 0; k < nrec; k++) apply(recs[k][0], recs[k][1]);
			if (getenv("E2E_ENT") && fr >= atoi(getenv("E2E_ENT")) && fr < atoi(getenv("E2E_ENT")) + 4) {
				/* the module's entries after the frame: kind, parent/address, offset, the value logged, the frame before's */
				for (t = 0; t < ent_n; t++)
					printf("   frame %d entry %d: kind %d a %x c %x size %d val %08x PV %08x%s\n", fr, t, ent[t].kind, ent[t].a, ent[t].c, ent[t].size, val[t], PV[t],
					       (ent[t].kind == RA_KIND_INDIRECT || ent[t].kind == RA_KIND_INDIRECT_PREV) ? "" : "");
				for (k = 0; k < nrec; k++) if ((recs[k][0] >> 16) >= (u32)word_n && (recs[k][0] >> 16) != RA_LOG_END) printf("   frame %d logged entry %u = %08x\n", fr, (recs[k][0] >> 16) - word_n, recs[k][1]);
				for (t = 0; t < ent_n; t++)
					if (ent[t].kind == RA_KIND_READ)
						printf("   frame %d entry %d read now: %08x (rcheevos's 32-bit peek there %08x)\n", fr, t, h_read_size(ent[t].a, ent[t].size), ref_peek(ent[t].a, 4, NULL));
			}
			unlocks += pending_n;                                  /* (what work() would write to the user's file) */
			pending_n = 0;
			rc_runtime_do_frame(&ref, ref_ev, ref_peek, NULL, NULL);
			if (L) {
				int li, ln = lean_trigger_count(L);
				for (li = 0; li < ln; li++) {
					uint32_t id = lean_trigger_id(L, li);
					rc_trigger_t *x = NULL;
					unsigned q;
					for (q = 0; q < runtime.trigger_count; q++) if (runtime.triggers[q].id == id) { x = runtime.triggers[q].trigger; break; }
					if (!x) { if (badl < 3) printf("   frame %d, achievement %u: the compact engine has it, the module doesn't\n", fr, id); badl++; continue; }
					if (x->state != lean_trigger_state(L, li) || x->measured_value != lean_trigger_measured(L, li)) {
						if (badl < 3) printf("   frame %d, achievement %u: state %d (compact %d), measured %u (compact %u)\n", fr, id, x->state, lean_trigger_state(L, li), x->measured_value, lean_trigger_measured(L, li));
						badl++;
					}
				}
				if (ln != (int)runtime.trigger_count) { if (badl < 3) printf("   frame %d: %d achievements compiled, the module has %u\n", fr, ln, runtime.trigger_count); badl++; }
			}
			for (t = 0; t < npair; t++) {
				if (pair_mod[t]->value.value != pair_ref[t]->value.value || pair_mod[t]->value.prior != pair_ref[t]->value.prior) {
					if (badr < 3) {
						char kk[256];
						describe(pair_ref[t], kk, sizeof(kk));
						printf("   frame %d, read %s: %u/%u (prior %u/%u)\n", fr, kk, pair_mod[t]->value.value, pair_ref[t]->value.value, pair_mod[t]->value.prior, pair_ref[t]->value.prior);
						if (pair_ref[t]->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
							const rc_modified_memref_t *a1 = (const rc_modified_memref_t*)pair_mod[t], *b1 = (const rc_modified_memref_t*)pair_ref[t];
							if (rc_operand_is_memref(&a1->parent))
								printf("     the parent (operand type %d, size %d, memref size %d, %s): %u/%u, its prior %u/%u\n",
								       b1->parent.type, b1->parent.size, b1->parent.value.memref->value.size,
								       b1->parent.value.memref->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF ? "modified" : "plain",
								       a1->parent.value.memref->value.value, b1->parent.value.memref->value.value,
								       a1->parent.value.memref->value.prior, b1->parent.value.memref->value.prior);
						}
					}
					badr++;
				}
			}
			for (t = 0; t < (int)runtime.trigger_count; t++) {
				unsigned q;
				rc_trigger_t *x = runtime.triggers[t].trigger, *y = NULL;
				for (q = 0; q < ref.trigger_count; q++) if (ref.triggers[q].id == runtime.triggers[t].id) { y = ref.triggers[q].trigger; break; }
				if (!x || !y) continue;
				if (x->state != y->state || x->measured_value != y->measured_value) {
					if (bad < 3) printf("   frame %d, achievement %u: state %d/%d, measured %u/%u\n", fr, runtime.triggers[t].id, x->state, y->state, x->measured_value, y->measured_value);
					bad++;
				}
			}
		}
		printf("%-46.46s %3d achievements (%d ref.), %4d words, %3d entries (%d reads, %d last-frame); %d reads paired (%d unwatched, %d unpaired): %s\n",
		       pc_game, (int)runtime.trigger_count, nact, word_n, ent_n, chains, prevs, npair, skipped, missing,
		       (bad || badr || missing || badl) ? "DIFFERENT" : "the same every frame");
		if (L) {
			const LEAN_STATS *ls = lean_stats(L);
			printf("   compact: %u bytes in the module's heap (%u used at most; %u conditions in %u groups, %u once shared; %u reads, %u expressions, %u steps; %u counters, %u bits; %d left out), the arena %u KB at most, %u unlocks: %s\n",
			       ls->bytes, mod_peak, ls->conditions, ls->groups, ls->groups_unique, ls->nodes_plain, ls->nodes_expr, ls->steps, ls->counters, ls->bits,
			       ach_full, arena_peak / 1024, unlocks, badl ? "DIFFERENT" : "the module's states every frame");
		}
		bad_sets += (bad || badr || missing || badl) != 0;
		sh_report();
		rc_runtime_destroy(&ref);
		ra_stop();
	}
	if (sh_on) printf("SH-2: %s\n", sh_bad_sets ? "DIFFERENT" : "the same");
	printf("%s\n", (bad_sets || sh_bad_sets) ? "FAILED" : "OK: identical");
	return (bad_sets || sh_bad_sets) != 0;
}

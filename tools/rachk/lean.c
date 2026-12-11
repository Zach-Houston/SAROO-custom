/* tools/rachk (README.md): the leaner engine's sizes (devdocs/15), from rcheevos's parsed
 * structures rather than condition counts. Each set is loaded whole by the module's own code
 * (Firm_MCU/RA/ra.c, as pcrun.c does, with one heap big enough for everything), then its
 * triggers are walked as the compiler will walk them and the compact form's bytes are counted:
 *   lean.exe <set.txt>...
 * One tab-separated line per set, then totals and the sets that still wouldn't fit. Nothing is
 * evaluated here: this settles the record layouts and the numbers (phase 0 of the plan).
 *
 * The compact form counted (the layouts the plan settles on; devdocs/15 "The design"):
 *   a value node, one per entry of rcheevos's memref pool (plain reads and modified memrefs are
 *     shared across the set by rcheevos already): a plain read 12 bytes (address:24 size:5
 *     changed:1 float:1 kind:1, value, prior), an expression 16 (value, prior, two 3-byte
 *     operands, the operator, size/flags);
 *   an operand 3 bytes: a 16-bit reference (a node, or a constant) and size:5 type:3
 *     (address, delta, prior, BCD, inverted, constant, float constant). A Recall operand
 *     compiles to the remembered operand (rcheevos reads it with the remembered access and
 *     applies no BCD/invert of its own), so no Recall type is kept;
 *   a constant 4 bytes, in one table per set (floats as f32: rcheevos evaluates (float)dbl);
 *   a condition 12 bytes: two operands, type:4 oper:4, flags (the comparator, the hit slot's
 *     kind), a 16-bit hit slot, 16-bit required hits (an escape to the constants past 0xFFFE).
 *     AddSource, SubSource, AddAddress and Remember conditions are not kept: rcheevos folds them
 *     into the operands at parse time and skips them when it evaluates;
 *   a group 12 bytes (where its conditions start, the five class counts), stored once when its
 *     compiled bytes are the same as another's in the set;
 *   a trigger 8 bytes + 2 a group (the measured target, flags, its state's base, its groups);
 *   per achievement its state: 4 bytes a hit counter for each condition with a hit target or of
 *     the AddHits/SubHits kind (rcheevos tallies every condition, but for the rest only "has it
 *     been true since the reset" is ever read: a bit each), a bit a group (is_paused), and 8
 *     bytes (state, has_hits, the measured value).
 * The tight layout counted beside it (what the plan settled on, devdocs/15): a condition 8 bytes
 * (its hit slot its place among the group's, its required hits in the group's table of targets),
 * an expression node 12 bytes unless something reads its delta or prior, a group 8 bytes; and
 * with chains, an expression used once as the next one's parent (a sum's running total) is a
 * 4-byte step of that one rather than a node.
 * The arena (rcheevos's own structures while a set loads): the pool and the biggest trigger. */
#define __attribute__(x)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include "main.h"
#include "ra.h"

static char pc_watch[0x2000];
static char pc_words[0x6000];
static char pc_log[0x3000];
static char pc_jingle[RA_JINGLE_MAX];
static char pc_heap[1 << 24];
#undef RA_WATCH_MCU
#define RA_WATCH_MCU ((char*)pc_watch)
#undef RA_WORDS_MCU
#define RA_WORDS_MCU ((char*)pc_words)
#undef RA_LOG_MCU
#define RA_LOG_MCU ((char*)pc_log)
#undef RA_JINGLE_MCU
#define RA_JINGLE_MCU pc_jingle
static u32 pc_order[2048];
#undef RA_ORDER_MCU
#define RA_ORDER_MCU pc_order
static char pc_arena[5 << 20], pc_scratch[2 << 20];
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

#include "ra.c"

/* the App's services, as pcrun.c */
static char pc_game[512], pc_launch[1024];
static FRESULT pc_open(FIL *fp, const TCHAR *path, BYTE mode)
{
	char p[1024];
	if (mode & FA_WRITE) { fp->f = NULL; return FR_OK; }
	if (!strcmp(path, "/SAROO/playtime.txt")) snprintf(p, sizeof(p), "%s", pc_launch);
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
static int pc_printk(char *fmt, ...) { (void)fmt; return 0; }
static int (*pc_mix)(unsigned char *);
static const RA_API pc_api = { pc_open, pc_close, pc_read, pc_write, pc_lseek, pc_nop, pc_nop, pc_delay, pc_ticks,
                               pc_fill, pc_zero, pc_zero, pc_led, pc_printk, &pc_mix };

/******************************************************************************/
/* the layouts' sizes */
#define SZ_NODE_PLAIN  12
#define SZ_NODE_MOD    16
#define SZ_CONST       4
#define SZ_COND        12
#define SZ_GROUP       12
#define SZ_TRIGGER     8
#define SZ_TRIGGER_GRP 6             /* a trigger's entry per group: the group, its counters' and bits' base in the state */
#define SZ_STATE_TRIG  8
#define SZ_COUNTER     4
#define HEAP_TOTAL     231800            /* the module's four blocks (devdocs/15) */
#define HEAP_BIGGEST   82680             /* its biggest block: an allocation's limit */
#define CHUNK          32768             /* a table is laid out in pieces this big at most */
/* the tight layout: a condition 8 bytes (two 3-byte operands, type:4 oper:4, comparator:4 hit
   kind:2; its hit slot is its place among the group's, counted as the group is walked, and its
   required hits are in the group's own table of targets, 4 bytes a counter); an expression node
   12 bytes unless something reads its delta or prior (then 16, as the plain reads); a group 12
   bytes (u16 where its conditions start, five u16 class counts) */
#define T_COND         8
#define T_TARGET       4
#define T_NODE_MOD     12
#define T_GROUP        12            /* u16 first condition, u16 pause, reset, hit-target, measured, other counts (up to 1,125 on the card) */
#define T_STEP         4                 /* a step of an expression chain: an operand and the operator */

/* rcheevos's memrefs by pointer -> node index (open addressing) */
#define NODE_SLOTS  (1 << 17)
static void *node_key[NODE_SLOTS];
static int node_n, node_plain, node_mod, node_float;
static int node_find(const void *p, int make)
{
	unsigned h = (unsigned)((size_t)p >> 3) * 2654435761u;
	for (;;) {
		h &= NODE_SLOTS - 1;
		if (node_key[h] == (void*)p) return (int)h;
		if (node_key[h] == NULL) {
			if (!make) return -1;
			node_key[h] = (void*)p;
			return (int)h;
		}
		h++;
	}
}
/* constants: by value and float-ness */
#define CONST_MAX  65536
static unsigned const_val[CONST_MAX];
static unsigned char const_flt[CONST_MAX];
static int const_n;
static int const_find(unsigned v, int flt)
{
	int i;
	for (i = 0; i < const_n; i++) if (const_val[i] == v && const_flt[i] == flt) return i;
	if (const_n < CONST_MAX) { const_val[const_n] = v; const_flt[const_n] = (unsigned char)flt; return const_n++; }
	return CONST_MAX - 1;
}
/* node numbering: each distinct memref gets the next number (for the operand's 16-bit reference) */
static int node_no[NODE_SLOTS];
static unsigned char node_delta[NODE_SLOTS];   /* read with delta or prior somewhere: needs its prior kept */
static int node_uses[NODE_SLOTS];              /* operands referring to it */
static int node_parent_uses[NODE_SLOTS];       /* ... of which as another expression's parent */
static int ctx_parent;                         /* the operand being compiled is an expression's parent */
static int node_indirect;                      /* expression nodes that are pointer reads */
static int node_slot(const rc_memref_t *m)
{
	int s = node_find(m, 1);
	if (node_no[s] == 0) {
		node_no[s] = ++node_n;
		if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
			node_mod++;
			if (((const rc_modified_memref_t*)m)->modifier_type == RC_OPERATOR_INDIRECT_READ) node_indirect++;
		} else {
			node_plain++;
		}
		if (m->value.type == RC_VALUE_TYPE_FLOAT) node_float++;
	}
	return s;
}
static int node_of(const rc_memref_t *m) { return node_no[node_slot(m)]; }
static int node_use(const rc_memref_t *m, unsigned type)
{
	int s = node_slot(m);
	node_uses[s]++;
	if (ctx_parent) node_parent_uses[s]++;
	if (type == RC_OPERAND_DELTA || type == RC_OPERAND_PRIOR) node_delta[s] = 1;
	return node_no[s];
}

/* an operand compiled: its reference and its size/type byte */
static int recall_null;
static void comp_operand(const rc_operand_t *op, unsigned char out[3])
{
	unsigned ref = 0, type = op->type, size = op->size;
	float f;
	switch (op->type) {
	case RC_OPERAND_CONST: ref = (unsigned)const_find(op->value.num, 0); break;
	case RC_OPERAND_FP: f = (float)op->value.dbl; memcpy(&ref, &f, 4); ref = (unsigned)const_find(ref, 1); break;
	case RC_OPERAND_FUNC: ref = (unsigned)const_find(0, 0); type = RC_OPERAND_CONST; break;
	case RC_OPERAND_RECALL:
		if (!rc_operand_type_is_memref(op->memref_access_type)) {
			rc_operand_t r;
			memcpy(&r, op, sizeof(r));
			r.type = op->memref_access_type;
			comp_operand(&r, out);
			return;
		}
		if (!op->value.memref) { ref = (unsigned)const_find(0, 0); type = RC_OPERAND_CONST; recall_null++; break; }
		type = (op->memref_access_type == RC_OPERAND_DELTA || op->memref_access_type == RC_OPERAND_PRIOR) ? op->memref_access_type : RC_OPERAND_ADDRESS;
		ref = (unsigned)node_use(op->value.memref, type);
		break;
	default: ref = (unsigned)node_use(op->value.memref, type); break;
	}
	out[0] = (unsigned char)ref;
	out[1] = (unsigned char)(ref >> 8);
	out[2] = (unsigned char)((size & 31) | (type << 5));
}

/* a modified memref's own operands register their nodes and constants too (parents first, as
   rcheevos allocates them) */
static int walk_node(const rc_memref_t *m)
{
	int s = node_find(m, 0);
	if (s >= 0 && node_no[s]) return node_no[s];        /* seen: its own operands counted once */
	s = node_slot(m);
	if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
		const rc_modified_memref_t *mm = (const rc_modified_memref_t*)m;
		unsigned char tmp[3];
		if (rc_operand_is_memref(&mm->parent)) walk_node(mm->parent.value.memref);
		if (rc_operand_is_memref(&mm->modifier)) walk_node(mm->modifier.value.memref);
		ctx_parent = 1;
		comp_operand(&mm->parent, tmp);
		ctx_parent = 0;
		comp_operand(&mm->modifier, tmp);
	}
	return node_no[s];
}
static void walk_operand(const rc_operand_t *op)
{
	if (op->type == RC_OPERAND_RECALL) {
		if (rc_operand_type_is_memref(op->memref_access_type) && op->value.memref) walk_node(op->value.memref);
		return;
	}
	if (rc_operand_is_memref(op)) walk_node(op->value.memref);
}

/* groups compiled to bytes, hashed for sharing within the set */
#define GRP_MAX  65536
static unsigned long long grp_hash[GRP_MAX];
static int grp_len[GRP_MAX], grp_n;
static unsigned char grp_buf[1 << 20];
static int kept_cond(const rc_condition_t *c)
{
	switch (c->type) {
	case RC_CONDITION_ADD_SOURCE: case RC_CONDITION_SUB_SOURCE: case RC_CONDITION_ADD_ADDRESS: case RC_CONDITION_REMEMBER:
		return 0;
	default:
		return 1;
	}
}
static int counter_cond(const rc_condition_t *c)
{
	return c->required_hits != 0 || c->type == RC_CONDITION_ADD_HITS || c->type == RC_CONDITION_SUB_HITS;
}

typedef struct {
	long conds, kept, kept_unique, counters, counters_unique, bits, groups, groups_unique, triggers, measured;
	long max_req_hits, req_hits_big, biggest_group_conds, biggest_group_bytes;
	long max_class[5];                     /* a group's most pause, reset, hit-target, measured, other conditions */
	long cond_class[16];
} STATS;
static STATS st;

/* one group: compiled into grp_buf (returned length), its stats added */
static int comp_group(const rc_condset_t *cs, int *ncounters, int *nbits)
{
	const rc_condition_t *c;
	int len = 0, n = 0;
	for (c = cs->conditions; c; c = c->next) {
		unsigned char *o;
		st.conds++;
		st.cond_class[c->type & 15]++;
		if (!kept_cond(c)) continue;                /* (its reads are reached through the next kept one's operands) */
		walk_operand(&c->operand1);
		walk_operand(&c->operand2);
		st.kept++;
		n++;
		if (c->required_hits > (unsigned)st.max_req_hits) st.max_req_hits = c->required_hits;
		if (c->required_hits >= 0xFFFF) st.req_hits_big++;
		if (counter_cond(c)) (*ncounters)++; else (*nbits)++;
		o = grp_buf + len;
		comp_operand(&c->operand1, o);
		comp_operand(&c->operand2, o + 3);
		o[6] = (unsigned char)((c->type & 15) | (c->oper << 4));
		o[7] = c->optimized_comparator | (counter_cond(c) ? 0x80 : 0);
		o[8] = o[9] = 0;                       /* the slot: relative to the group, so it's the same wherever it's used */
		o[10] = (unsigned char)c->required_hits;
		o[11] = (unsigned char)(c->required_hits >> 8);
		len += SZ_COND;
	}
	return len;
}
static int group_unique(const unsigned char *b, int len)
{
	unsigned long long h = 14695981039346656037ull;
	int i;
	for (i = 0; i < len; i++) h = (h ^ b[i]) * 1099511628211ull;
	h ^= (unsigned long long)len << 56;
	for (i = 0; i < grp_n; i++) if (grp_hash[i] == h && grp_len[i] == len) return 0;
	if (grp_n < GRP_MAX) { grp_hash[grp_n] = h; grp_len[grp_n] = len; grp_n++; }
	return 1;
}

int main(int argc, char **argv)
{
	int fi;
	long tot_ach = 0, tot_compact = 0, tot_tight = 0, tot_chain = 0, tot_fit = 0, tot_fit_tight = 0, tot_fit_chain = 0, tot_sets = 0, tot_conds = 0, tot_kept = 0, tot_unique = 0;
	long tot_over = 0, tot_over_t = 0, tot_over_c = 0;
	static char over[64][80], over_t[64][80], over_c[64][80];
	static long over_bytes[64], over_t_bytes[64], over_c_bytes[64];
	A = &pc_api;
	setvbuf(stdout, NULL, _IONBF, 0);
	snprintf(pc_launch, sizeof(pc_launch), "%s", "lean_playtime.txt");
	printf("set\tachievements\tconditions\tkept\tkept_unique\tnodes_plain\tnodes_mod\tconsts\tgroups\tgroups_unique\tcounters\tbits\tmeasured\tmax_req_hits\t"
	       "biggest_group_bytes\tstatic_bytes\tstate_bytes\tcompact_total\tfits\tbiggest_alloc\ttight_total\tfits_tight\tchained\tchain_total\tfits_chain\tnodes_indirect\tnodes_mod_delta\tnodes_single_use\t"
	       "max_pause\tmax_reset\tmax_hit\tmax_measured\tmax_other\trcheevos_heap\tarena_pool\tarena_biggest_trigger\tnull_recalls\n");
	for (fi = 1; fi < argc; fi++) {
		const char *base = strrchr(argv[fi], '\\') ? strrchr(argv[fi], '\\') + 1 : argv[fi];
		FILE *lf;
		int r;
		unsigned k;
		long static_bytes, state_bytes, total, biggest_alloc, pool_plain = 0, pool_mod = 0, pool_bytes, big_trigger = 0, trig_groups = 0;
		long mod_delta = 0, single_use = 0, chained = 0, tight_static, tight_total, tight_alloc, chain_total;
		int si;
		rc_memref_list_t *ml;
		rc_modified_memref_list_t *mml;
		snprintf(pc_game, sizeof(pc_game), "%.*s", (int)(strlen(base) - 4), base);
		lf = fopen("lean_playtime.txt", "wb"); fprintf(lf, "00000\t00000\t00000\t%s\n", pc_game); fclose(lf);
		memset(heap_x, 0, sizeof(heap_x));
		heap_lo = pc_heap; heap_hi = pc_heap + sizeof(pc_heap);
		memset(pc_watch, 0, sizeof(pc_watch)); memset(pc_words, 0, sizeof(pc_words));
		r = ra_load();
		if (r != 0) { printf("%s\tnot watched (%d)\n", pc_game, r); ra_stop(); continue; }
		memset(node_key, 0, sizeof(node_key)); memset(node_no, 0, sizeof(node_no));
		memset(node_delta, 0, sizeof(node_delta)); memset(node_uses, 0, sizeof(node_uses)); memset(node_parent_uses, 0, sizeof(node_parent_uses));
		node_n = node_plain = node_mod = node_float = node_indirect = const_n = grp_n = recall_null = 0;
		memset(&st, 0, sizeof(st));
		for (k = 0; k < runtime.trigger_count; k++) {
			const rc_trigger_t *t = runtime.triggers[k].trigger;
			const rc_condset_t *cs;
			int alt, ncnt = 0, nbit = 0, ngrp = 0;
			long bsz;
			if (!t) continue;
			st.triggers++;
			if (t->measured_target) st.measured++;
			bsz = ((BLK*)((char*)runtime.triggers[k].buffer - BLK_HDR))->size;
			if (bsz > big_trigger) big_trigger = bsz;
			for (alt = 0; alt < 2; alt++) {
				for (cs = alt ? t->alternative : t->requirement; cs; cs = alt ? cs->next : NULL) {
					int gc = 0, gb = 0, len = comp_group(cs, &gc, &gb);
					ngrp++;
					st.groups++;
					ncnt += gc; nbit += gb;
					if (len / SZ_COND > st.biggest_group_conds) st.biggest_group_conds = len / SZ_COND;
					if (len > st.biggest_group_bytes) st.biggest_group_bytes = len;
					if (group_unique(grp_buf, len)) { st.groups_unique++; st.kept_unique += len / SZ_COND; st.counters_unique += gc; }
					if (cs->num_pause_conditions > st.max_class[0]) st.max_class[0] = cs->num_pause_conditions;
					if (cs->num_reset_conditions > st.max_class[1]) st.max_class[1] = cs->num_reset_conditions;
					if (cs->num_hittarget_conditions > st.max_class[2]) st.max_class[2] = cs->num_hittarget_conditions;
					if (cs->num_measured_conditions > st.max_class[3]) st.max_class[3] = cs->num_measured_conditions;
					if (cs->num_other_conditions > st.max_class[4]) st.max_class[4] = cs->num_other_conditions;
				}
			}
			st.counters += ncnt;
			st.bits += nbit;
			trig_groups += ngrp;
		}
		for (ml = &runtime.memrefs->memrefs; ml; ml = ml->next) pool_plain += ml->count;
		for (mml = &runtime.memrefs->modified_memrefs; mml; mml = mml->next) pool_mod += mml->count;
		pool_bytes = pool_plain * (long)sizeof(rc_memref_t) + pool_mod * (long)sizeof(rc_modified_memref_t);
		static_bytes = (long)node_plain * SZ_NODE_PLAIN + (long)node_mod * SZ_NODE_MOD + (long)const_n * SZ_CONST +
		               st.kept_unique * SZ_COND + st.groups_unique * SZ_GROUP + st.triggers * SZ_TRIGGER + trig_groups * SZ_TRIGGER_GRP;
		state_bytes = st.counters * SZ_COUNTER + (st.bits + 7) / 8 + (st.groups + 7) / 8 + st.triggers * SZ_STATE_TRIG;
		total = static_bytes + state_bytes;
		biggest_alloc = st.biggest_group_bytes > CHUNK ? st.biggest_group_bytes : CHUNK;
		for (si = 0; si < NODE_SLOTS; si++) {
			if (node_no[si] == 0) continue;
			if (node_delta[si] && ((const rc_memref_t*)node_key[si])->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) mod_delta++;
			if (node_uses[si] == 1) single_use++;
			/* an expression used once, as the next expression's parent, with no delta read: a step of
			   the next one's chain (4 bytes) rather than a node of its own */
			if (node_uses[si] == 1 && node_parent_uses[si] == 1 && !node_delta[si] &&
			    ((const rc_memref_t*)node_key[si])->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) chained++;
		}
		tight_static = (long)node_plain * SZ_NODE_PLAIN + mod_delta * SZ_NODE_MOD + ((long)node_mod - mod_delta) * T_NODE_MOD + (long)const_n * SZ_CONST +
		               st.kept_unique * T_COND + st.counters_unique * T_TARGET + st.groups_unique * T_GROUP + st.triggers * SZ_TRIGGER + trig_groups * SZ_TRIGGER_GRP;
		tight_total = tight_static + state_bytes;
		tight_alloc = st.biggest_group_bytes / SZ_COND * T_COND > CHUNK ? st.biggest_group_bytes / SZ_COND * T_COND : CHUNK;
		chain_total = tight_total - chained * (T_NODE_MOD - T_STEP);
		printf("%s\t%lu\t%ld\t%ld\t%ld\t%d\t%d\t%d\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%s\t%ld\t%ld\t%s\t%ld\t%ld\t%s\t%d\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%u\t%ld\t%ld\t%d\n",
		       pc_game, (unsigned long)st.triggers, st.conds, st.kept, st.kept_unique, node_plain, node_mod, const_n, st.groups, st.groups_unique,
		       st.counters, st.bits, st.measured, st.max_req_hits, st.biggest_group_bytes, static_bytes, state_bytes, total,
		       (total <= HEAP_TOTAL - 4096 && biggest_alloc <= HEAP_BIGGEST) ? "yes" : "NO", biggest_alloc,
		       tight_total, (tight_total <= HEAP_TOTAL - 4096 && tight_alloc <= HEAP_BIGGEST) ? "yes" : "NO",
		       chained, chain_total, (chain_total <= HEAP_TOTAL - 4096 && tight_alloc <= HEAP_BIGGEST) ? "yes" : "NO", node_indirect, mod_delta, single_use,
		       st.max_class[0], st.max_class[1], st.max_class[2], st.max_class[3], st.max_class[4],
		       heap_peak, pool_bytes, big_trigger, recall_null);
		tot_sets++; tot_ach += st.triggers; tot_compact += total; tot_tight += tight_total; tot_conds += st.conds; tot_kept += st.kept; tot_unique += st.kept_unique;
		if (total <= HEAP_TOTAL - 4096 && biggest_alloc <= HEAP_BIGGEST) tot_fit += st.triggers;
		else if (tot_over < 64) { snprintf(over[tot_over], 80, "%s", pc_game); over_bytes[tot_over++] = total; }
		if (tight_total <= HEAP_TOTAL - 4096 && tight_alloc <= HEAP_BIGGEST) tot_fit_tight += st.triggers;
		else if (tot_over_t < 64) { snprintf(over_t[tot_over_t], 80, "%s", pc_game); over_t_bytes[tot_over_t++] = tight_total; }
		tot_chain += chain_total;
		if (chain_total <= HEAP_TOTAL - 4096 && tight_alloc <= HEAP_BIGGEST) tot_fit_chain += st.triggers;
		else if (tot_over_c < 64) { snprintf(over_c[tot_over_c], 80, "%s", pc_game); over_c_bytes[tot_over_c++] = chain_total; }
		ra_stop();
	}
	fprintf(stderr, "%ld sets, %ld achievements watchable; %ld conditions, %ld kept (%ld once groups are shared); compact form %ld KB in all\n",
	        tot_sets, tot_ach, tot_conds, tot_kept, tot_unique, tot_compact / 1024);
	fprintf(stderr, "fit the module's heap (%d bytes, an allocation up to %d): %ld achievements; %ld sets don't:\n", HEAP_TOTAL, HEAP_BIGGEST, tot_fit, tot_over);
	{
		long i;
		for (i = 0; i < tot_over; i++) fprintf(stderr, "  %-50s %ld KB\n", over[i], over_bytes[i] / 1024);
		fprintf(stderr, "the tight layout: %ld KB in all; %ld achievements fit; %ld sets don't:\n", tot_tight / 1024, tot_fit_tight, tot_over_t);
		for (i = 0; i < tot_over_t; i++) fprintf(stderr, "  %-50s %ld KB\n", over_t[i], over_t_bytes[i] / 1024);
		fprintf(stderr, "with expression chains: %ld KB in all; %ld achievements fit; %ld sets don't:\n", tot_chain / 1024, tot_fit_chain, tot_over_c);
		for (i = 0; i < tot_over_c; i++) fprintf(stderr, "  %-50s %ld KB\n", over_c[i], over_c_bytes[i] / 1024);
	}
	return 0;
}

/*
 * The achievements module's compact engine (lean.h; devdocs/15-achievements-lean-engine.md).
 *
 * rcheevos parses a set into its own structures (~50 bytes a condition). lean_compile() walks
 * the runtime's active triggers and writes them again in about a tenth of the room, and
 * lean_do_frame() evaluates that form with a port of rcheevos v12.5's evaluation code:
 * trigger.c's rc_evaluate_trigger(), condset.c's rc_test_condset() and its rc_condset_evaluate_*,
 * condition.c's rc_test_condition() (its general path), operand.c's rc_evaluate_operand() and
 * memref.c's rc_update_memref_values() and rc_get_modified_memref_value(), in the same order
 * with the same rules; the typed arithmetic, the comparisons and the size transforms are
 * rcheevos's own functions. Where this reads differently from rcheevos it is the data layout:
 *
 *   * A value node per entry of rcheevos's memref pool that an active trigger reaches: a plain
 *     read (PLAIN, 12 bytes: value, prior, address:24 size:5 changed:1) or an expression (EXPR,
 *     16 bytes: value, prior, the parent operand, the operator and flags, the modifier operand).
 *     An expression used once, as the next expression's parent read whole (a sum's running
 *     total), is not a node: it's a STEP (4 bytes: an operand, the operator) of that next one, a
 *     "chain", evaluated in one loop. rcheevos stores every such total.
 *   * An operand in 3 bytes: a 16-bit reference (a node, or a constant in the set's table) and
 *     size:5 type:3 (address, delta, prior, BCD, inverted, constant, float constant). A Recall
 *     compiles to the remembered operand: rcheevos reads it with the remembered access and
 *     applies no BCD/invert of its own. An indirect read's offset is always a constant, whose
 *     size bits (unused for a constant) carry the read's size.
 *   * A condition in 8 bytes (COND): two operands, type:4 oper:4, and whether its hits are a
 *     counter. AddSource, SubSource, AddAddress and Remember conditions are not kept: rcheevos
 *     folds them into the next condition's operands when it parses and skips them when it
 *     evaluates. The comparator isn't kept either: rc_test_condition()'s general path gives the
 *     same answers as its optimized ones but for two, kept as flags (test_condition()).
 *   * Hits: rcheevos tallies every condition's hits, but for one with no hit target that isn't
 *     AddHits/SubHits the tally is only ever read as "non-zero" (has_hits, PauseIf's clearing,
 *     ResetNextIf's was_cond_reset), so such a condition's hits are one bit that saturates at
 *     1; the others have a 32-bit counter. A condition's slot is its place among its group's
 *     counters or bits, counted as the group is walked; a counter's required hits are in the
 *     group's table of targets.
 *   * A group (GROUP, 12 bytes + its targets): where its conditions start and how many of each
 *     class (pause, reset, hit target, measured, other: the order rcheevos sorts them into).
 *     Identical groups (the same bytes) are stored once per set; each achievement has its own
 *     state (counters, bits, a paused bit per group, its state and measured value).
 *   * A trigger (TRIG, 20 bytes + 6 a group): the measured target, the id, its groups with where
 *     each one's counters and bits start in the state.
 *
 * Tables are laid out in pieces of 4 KB (conditions and groups 8 KB, conditions 16 KB when a
 * group needs it; the MCU's heap is four blocks of on-chip RAM, LEAN_CHUNK the biggest piece), a
 * group's conditions never split across two.
 */

#include "lean.h"
#include "rc_internal.h"
#include <string.h>
#include <setjmp.h>

/* Built two ways: with LEAN_COMPILER (the PC: tools/rachk, which compiles the card's sets into
 * <game>.lean files and checks them), the compiler and everything below; without it (the MCU
 * module), lean_load() and the evaluator only: the module reads the card's blob into its heap
 * and rcheevos isn't on the MCU at all (since 2026-10-30, the leaner engine's phase 4). */

/******************************************************************************/
// The compact form

enum { LT_ADDR, LT_DELTA, LT_PRIOR, LT_BCD, LT_INV, LT_CONST, LT_FLOAT };   // an operand's type (3 bits)

typedef struct { uint32_t value, prior, hdr; } PLAIN;              // hdr: address | size<<24 | changed<<29
#define PL_ADDR(h)    ((h) & 0xffffffu)
#define PL_SIZE(h)    (((h) >> 24) & 31)
#define PL_CHANGED    (1u << 29)

typedef struct { uint32_t value, prior; uint8_t parent[3], flags, mod[3], x; } EXPR;
#define EX_OP(f)      ((f) & 31)                                   // RC_OPERATOR_*
#define EX_FLOAT      0x20                                         // its value is a float (rcheevos's memref type)
#define EX_CHAIN      0x40                                         // mod[0..1]: how many STEPs follow in the steps area
#define EX_CHANGED    0x80

typedef struct { uint8_t op[3], f; } STEP;                         // f: operator:5 | float<<5
#define ST_FLOAT      0x20

typedef struct { uint8_t a[3], b[3], tf, hits; } COND;             // tf: type | oper<<4; hits: CF_*
#define CF_COUNTER    1                                            // its hits are a counter (else a bit)
#define CF_SAMEDELTA  2                                            // rcheevos's RC_PROCESSING_COMPARE_MEMREF_TO_DELTA: both sides
                                                                   // the same plain read, one of them its delta (test_condition())
typedef struct { uint16_t loc, n_pause, n_reset, n_hit, n_meas, n_other; } GROUP;   // then uint32_t targets[]
typedef struct { uint32_t measured_target, id; uint16_t ginst, cend, bend, ngroups; uint8_t flags, pad[3]; } TRIG;  // 20 bytes, then TG[]
#define TR_PERCENT    1
#define TR_CORE       2                                            // has a requirement (a core group)
typedef struct { uint16_t g, cb, bb; } TG;                         // a trigger's group: the group, its counters' and bits' base
typedef struct { uint8_t state, has_hits, pad[2]; uint32_t measured; } TSTATE;

// an area: items of one size in pieces of (1 << shift) items
#define AREA_CHUNKS  48                                            // (Hexen's conditions: 18 pieces of 8 KB)
typedef struct {
	uint8_t *chunk[AREA_CHUNKS];
	uint32_t n;                                                    // items used (the index of the next)
	uint32_t expect;                                               // items it will hold in all (0: unknown), so the last piece is cut to size
	uint16_t stride;
	uint8_t shift, nchunks;
	uint8_t dry;                                                   // counting only: nothing allocated or written
} AREA;

struct LEAN {
	lean_alloc_t alloc;
	void *alloc_ud;
	jmp_buf fail;
	int err;
	AREA plain, expr, cond, grp, step, cst, trig;                  // trig: bytes
	uint32_t *toff;                                                // each trigger's record: a byte index in trig
	uint32_t ntrig, nginst;
	uint32_t *counters;
	uint8_t *bits, *gpaused;
	TSTATE *ts;
	LEAN_STATS st;
};

static void *lalloc(LEAN *L, size_t n)
{
	void *p = L->alloc(L->alloc_ud, n);
	if (p == NULL) {
		L->err = LEAN_E_NOMEM;
		longjmp(L->fail, 1);
	}
	memset(p, 0, n);
	L->st.bytes += (uint32_t)n;
	return p;
}

static void area_init(AREA *a, int stride, int shift)
{
	memset(a, 0, sizeof(*a));
	a->stride = (uint16_t)stride;
	a->shift = (uint8_t)shift;
}

static void *area_at(const AREA *a, uint32_t i)
{
	return a->chunk[i >> a->shift] + (i & ((1u << a->shift) - 1)) * a->stride;
}

// count items together, in one piece: the first one's index
static uint32_t area_add(LEAN *L, AREA *a, uint32_t count)
{
	uint32_t per = 1u << a->shift, i;
	if (count > per) {
		L->err = LEAN_E_TOO_BIG;
		longjmp(L->fail, 1);
	}
	if ((a->n & (per - 1)) + count > per)
		a->n = (a->n + per - 1) & ~(per - 1);                      // the rest of this piece is left
	while (!a->dry && (a->n + count - 1) >> a->shift >= a->nchunks) {
		uint32_t items = per, have = (uint32_t)a->nchunks * per;
		if (a->nchunks >= AREA_CHUNKS) {
			L->err = LEAN_E_TOO_BIG;
			longjmp(L->fail, 1);
		}
		if (a->expect > have && a->expect - have < per)
			items = a->expect - have;
		if (items < count)
			items = count;
		a->chunk[a->nchunks++] = (uint8_t*)lalloc(L, (size_t)items * a->stride);
	}
	i = a->n;
	a->n += count;
	return i;
}

static void area_restart(AREA *a)                                  // after a dry pass: what it counted is what to expect
{
	a->expect = a->n;
	a->n = 0;
	a->dry = 0;
}

// the areas in one order, for the pieces, the blob and the loader
static void areas_of(LEAN *L, AREA *as[7])
{
	as[0] = &L->cond; as[1] = &L->grp; as[2] = &L->trig; as[3] = &L->expr; as[4] = &L->step; as[5] = &L->cst; as[6] = &L->plain;
}
static const uint16_t area_stride[7] = { sizeof(COND), 4, 1, sizeof(EXPR), sizeof(STEP), 4, sizeof(PLAIN) };

// Every area's pieces at once, from what it expects to hold: the full pieces of every area
// first (the biggest areas first), then the cut last ones, so a best-fit heap packs them the
// same way whether the compiler or the loader asks (the module's four blocks are of odd sizes,
// and the biggest sets fill them to a couple of KB).
static void pieces_alloc(LEAN *L)
{
	AREA *as[7];
	int pass, i;
	areas_of(L, as);
	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < 7; i++) {
			AREA *a = as[i];
			uint32_t per = 1u << a->shift, have = (uint32_t)a->nchunks * per;
			while (have < a->expect) {
				uint32_t items = (a->expect - have >= per) ? per : (a->expect - have);
				if ((pass == 0) != (items == per))
					break;
				if (a->nchunks >= AREA_CHUNKS) {
					L->err = LEAN_E_TOO_BIG;
					longjmp(L->fail, 1);
				}
				a->chunk[a->nchunks++] = (uint8_t*)lalloc(L, (size_t)items * a->stride);
				have += items;
			}
		}
	}
}

static void state_alloc(LEAN *L)
{
	uint32_t i;
	L->counters = (uint32_t*)lalloc(L, (L->st.counters ? L->st.counters : 1) * sizeof(uint32_t));
	L->bits = (uint8_t*)lalloc(L, (L->st.bits + 7) / 8 + 1);
	L->gpaused = (uint8_t*)lalloc(L, (L->nginst + 7) / 8 + 1);
	L->ts = (TSTATE*)lalloc(L, (L->ntrig ? L->ntrig : 1) * sizeof(TSTATE));
	for (i = 0; i < L->ntrig; i++) {
		const TRIG *tr = (const TRIG*)area_at(&L->trig, L->toff[i]);
		L->ts[i].state = RC_TRIGGER_STATE_WAITING;                 // as rc_reset_trigger() leaves a new trigger
		L->ts[i].has_hits = 0;
		L->ts[i].measured = tr->measured_target ? RC_MEASURED_UNKNOWN : 0;
	}
}

#ifdef LEAN_COMPILER
/******************************************************************************/
// The compiler

typedef struct {                                                   // a pool entry, by its address
	const rc_memref_t *m;
	uint16_t idx;                                                  // its node (plain, or nplain + expression)
	uint16_t refs;                                                 // operands that read it
	uint8_t  mref;                                                 // ... of which a parent reading it whole
	uint8_t  mark;                                                 // reached from an active trigger
	uint8_t  merged;                                               // a step of its child's chain, not a node
	uint8_t  pad;
} PE;

typedef struct { uint64_t h; uint16_t unit; uint16_t len; uint8_t used; } GH;   // a group seen, by its bytes' hash

typedef struct {
	LEAN *L;
	const rc_runtime_t *rt;
	PE *pe; uint32_t pe_slots;
	GH *gh; uint32_t gh_slots;
	const rc_modified_memref_t **chain; uint32_t chain_max;
	uint8_t *tmp; uint32_t tmp_size;                               // a group's conditions as compiled, before they're stored
	uint32_t *cl; uint32_t ncl;                                    // the set's distinct constants, counted before anything is written
	uint32_t nplain;
	int dry;                                                       // the triggers' counting pass
} CC;

static int kept(const rc_condition_t *c)
{
	switch (c->type) {
	case RC_CONDITION_ADD_SOURCE: case RC_CONDITION_SUB_SOURCE: case RC_CONDITION_ADD_ADDRESS: case RC_CONDITION_REMEMBER:
		return 0;
	default:
		return 1;
	}
}

static int is_counter(const rc_condition_t *c)
{
	return c->required_hits != 0 || c->type == RC_CONDITION_ADD_HITS || c->type == RC_CONDITION_SUB_HITS;
}

// condition.c's rc_condition_determine_comparator() picks RC_PROCESSING_COMPARE_MEMREF_TO_DELTA
// or DELTA_TO_MEMREF: the same plain read on both sides, one its delta, neither a float
static int same_delta(const rc_condition_t *c)
{
	const rc_operand_t *a = &c->operand1, *b = &c->operand2;
	if (c->oper > RC_OPERATOR_NE)
		return 0;
	if (!((a->type == RC_OPERAND_ADDRESS && b->type == RC_OPERAND_DELTA) || (a->type == RC_OPERAND_DELTA && b->type == RC_OPERAND_ADDRESS)))
		return 0;
	if (a->value.memref != b->value.memref || a->value.memref->value.memref_type != RC_MEMREF_TYPE_MEMREF)
		return 0;
	if (rc_operand_is_float(a) || rc_operand_is_float(b))
		return 0;
	return 1;
}

static PE *pe_find(CC *cc, const rc_memref_t *m, int make)
{
	uint32_t h = (uint32_t)((size_t)m >> 3) * 2654435761u;
	for (;;) {
		PE *e;
		h &= cc->pe_slots - 1;
		e = &cc->pe[h];
		if (e->m == m)
			return e;
		if (e->m == NULL) {
			if (!make)
				return NULL;
			e->m = m;
			return e;
		}
		h++;
	}
}

static int node_is_float(const rc_memref_t *m)
{
	return m->value.type == RC_VALUE_TYPE_FLOAT;
}

// an operand as compiled: the memref it reads (NULL: a constant) and the type it reads it with
static const rc_memref_t *op_memref(const rc_operand_t *op, int *type)
{
	switch (op->type) {
	case RC_OPERAND_CONST: case RC_OPERAND_FP: case RC_OPERAND_FUNC:
		return NULL;
	case RC_OPERAND_RECALL:
		if (!rc_operand_type_is_memref(op->memref_access_type) || op->value.memref == NULL)
			return NULL;
		*type = (op->memref_access_type == RC_OPERAND_DELTA) ? LT_DELTA : (op->memref_access_type == RC_OPERAND_PRIOR) ? LT_PRIOR : LT_ADDR;
		return op->value.memref;
	case RC_OPERAND_DELTA: *type = LT_DELTA; break;
	case RC_OPERAND_PRIOR: *type = LT_PRIOR; break;
	case RC_OPERAND_BCD: *type = LT_BCD; break;
	case RC_OPERAND_INVERTED: *type = LT_INV; break;
	default: *type = LT_ADDR; break;
	}
	return op->value.memref;
}

// pass 1: an operand's reference counted (is_parent: it's an expression's parent)
static void ref_operand(CC *cc, const rc_operand_t *op, int is_parent)
{
	int type = LT_ADDR;
	const rc_memref_t *m = op_memref(op, &type);
	PE *e;
	if (m == NULL)
		return;
	e = pe_find(cc, m, 0);
	if (e == NULL) {
		cc->L->err = LEAN_E_UNSUPPORTED;                           // (not in the runtime's pool)
		longjmp(cc->L->fail, 1);
	}
	e->mark = 1;
	if (e->refs < 0xffff)
		e->refs++;
	// read whole by its child: a 32-bit read of an integer, a float read of a float, so
	// the parent's transform is the identity (rcheevos's data-layout, not its logic, changes)
	if (is_parent && type == LT_ADDR &&
	    ((op->size == RC_MEMSIZE_32_BITS && !node_is_float(m)) || (op->size == RC_MEMSIZE_FLOAT && node_is_float(m))))
		e->mref++;
}

// the set's constants, each once (floats by their bits: the operand's type says how to read it)
static int const_index(CC *cc, uint32_t v)
{
	AREA *a = &cc->L->cst;
	uint32_t i, n = a->n;
	if (cc->dry) {                                                 // (counting: by the list, which has every one)
		for (i = 0; i < cc->ncl; i++)
			if (cc->cl[i] == v)
				return (int)i;
		cc->L->err = LEAN_E_SCRATCH;
		longjmp(cc->L->fail, 1);
	}
	for (i = 0; i < n; i++)
		if (*(uint32_t*)area_at(a, i) == v)
			return (int)i;
	if (n >= 0xffff) {
		cc->L->err = LEAN_E_TOO_BIG;
		longjmp(cc->L->fail, 1);
	}
	i = area_add(cc->L, a, 1);
	*(uint32_t*)area_at(a, i) = v;
	cc->L->st.consts = a->n;
	return (int)i;
}

static void put_operand(uint8_t out[3], uint32_t ref, int size, int type)
{
	out[0] = (uint8_t)ref;
	out[1] = (uint8_t)(ref >> 8);
	out[2] = (uint8_t)((size & 31) | (type << 5));
}

// a constant operand's value (as rcheevos evaluates it: a float as (float)dbl); 0 for a read
static int const_of(const rc_operand_t *op, uint32_t *v, int *flt)
{
	float f;
	*v = 0;
	*flt = 0;
	switch (op->type) {
	case RC_OPERAND_CONST: *v = op->value.num; return 1;
	case RC_OPERAND_FP: f = (float)op->value.dbl; memcpy(v, &f, 4); *flt = 1; return 1;
	case RC_OPERAND_FUNC: return 1;                                // (never actualized: rcheevos reads 0)
	case RC_OPERAND_RECALL:                                        // the remembered constant, or nothing remembered: 0
		if (op->memref_access_type == RC_OPERAND_CONST) { *v = op->value.num; return 1; }
		if (op->memref_access_type == RC_OPERAND_FP) { f = (float)op->value.dbl; memcpy(v, &f, 4); *flt = 1; return 1; }
		return op->value.memref == NULL;
	default:
		return 0;
	}
}

static void comp_operand(CC *cc, const rc_operand_t *op, uint8_t out[3])
{
	int type = LT_ADDR;
	const rc_memref_t *m = op_memref(op, &type);
	if (m == NULL) {
		uint32_t v;
		int flt;
		const_of(op, &v, &flt);
		put_operand(out, (uint32_t)const_index(cc, v), RC_MEMSIZE_32_BITS, flt ? LT_FLOAT : LT_CONST);
	} else {
		PE *e = pe_find(cc, m, 0);
		if (e == NULL || !e->mark || e->merged) {
			cc->L->err = LEAN_E_UNSUPPORTED;
			longjmp(cc->L->fail, 1);
		}
		put_operand(out, e->idx, op->size, type);
	}
}

// the modifier of an expression as a step: an indirect read's offset carries the read's size
static void comp_modifier(CC *cc, const rc_modified_memref_t *mm, uint8_t out[3])
{
	comp_operand(cc, &mm->modifier, out);
	if (mm->modifier_type == RC_OPERATOR_INDIRECT_READ) {
		if ((out[2] >> 5) != LT_CONST) {
			cc->L->err = LEAN_E_UNSUPPORTED;
			longjmp(cc->L->fail, 1);
		}
		out[2] = (uint8_t)((mm->memref.value.size & 31) | (LT_CONST << 5));
	}
}

// a constant operand into the count of distinct ones (the list in the scratch)
static void count_const(CC *cc, const rc_operand_t *op, uint32_t *list, uint32_t *n, uint32_t max)
{
	uint32_t v, i;
	int flt, type;
	if (op_memref(op, &type) != NULL || !const_of(op, &v, &flt))
		return;
	for (i = 0; i < *n; i++)
		if (list[i] == v)
			return;
	if (*n >= max) {
		cc->L->err = LEAN_E_SCRATCH;
		longjmp(cc->L->fail, 1);
	}
	list[(*n)++] = v;
}

static void comp_nodes(CC *cc)
{
	LEAN *L = cc->L;
	const rc_memrefs_t *pool = cc->rt->memrefs;
	const rc_memref_list_t *ml;
	const rc_modified_memref_list_t *mml;
	uint32_t i, nmod = 0, k;
	// every pool entry into the table
	for (ml = &pool->memrefs; ml; ml = ml->next)
		for (i = 0; i < ml->count; i++)
			pe_find(cc, &ml->items[i], 1);
	for (mml = &pool->modified_memrefs; mml; mml = mml->next)
		for (i = 0; i < mml->count; i++) {
			pe_find(cc, &mml->items[i].memref, 1);
			nmod++;
		}
	// what the active triggers' kept conditions read
	for (i = 0; i < cc->rt->trigger_count; i++) {
		const rc_trigger_t *t = cc->rt->triggers[i].trigger;
		const rc_condset_t *cs;
		int alt;
		if (t == NULL)
			continue;
		for (alt = 0; alt < 2; alt++) {
			for (cs = alt ? t->alternative : t->requirement; cs; cs = alt ? cs->next : NULL) {
				const rc_condition_t *c;
				for (c = cs->conditions; c; c = c->next) {
					if (!kept(c))
						continue;
					ref_operand(cc, &c->operand1, 0);
					ref_operand(cc, &c->operand2, 0);
				}
			}
		}
	}
	// ... and what those expressions read, children before parents (a parent is earlier in the
	// pool than every expression made from it, so the expressions are walked backwards)
	{
		const rc_modified_memref_t **list = cc->chain;             // (room for every expression: the chain list is as big)
		if (nmod > cc->chain_max) {
			L->err = LEAN_E_SCRATCH;
			longjmp(L->fail, 1);
		}
		k = 0;
		for (mml = &pool->modified_memrefs; mml; mml = mml->next)
			for (i = 0; i < mml->count; i++)
				list[k++] = &mml->items[i];
		while (k--) {
			PE *e = pe_find(cc, &list[k]->memref, 0);
			if (e->mark) {
				ref_operand(cc, &list[k]->parent, 1);
				ref_operand(cc, &list[k]->modifier, 0);
			}
		}
	}
	// which expressions are steps of their child's chain
	for (mml = &pool->modified_memrefs; mml; mml = mml->next)
		for (i = 0; i < mml->count; i++) {
			PE *e = pe_find(cc, &mml->items[i].memref, 0);
			if (e->mark && e->refs == 1 && e->mref == 1)
				e->merged = 1;
		}
	// how much of each there'll be, so the tables are cut to size: the reads, the expressions
	// and their steps, the distinct constants (counted into the scratch as the tables will)
	{
		uint32_t np = 0, ne = 0, ns = 0, nc = 0, *cl = (uint32_t*)cc->tmp, cmax = cc->tmp_size / 4;
		for (ml = &pool->memrefs; ml; ml = ml->next)
			for (i = 0; i < ml->count; i++)
				if (pe_find(cc, &ml->items[i], 0)->mark)
					np++;
		for (mml = &pool->modified_memrefs; mml; mml = mml->next)
			for (i = 0; i < mml->count; i++) {
				const rc_modified_memref_t *mm = &mml->items[i], *x = mm;
				PE *e = pe_find(cc, &mm->memref, 0);
				uint32_t n = 0;
				if (!e->mark)
					continue;
				count_const(cc, &mm->parent, cl, &nc, cmax);
				count_const(cc, &mm->modifier, cl, &nc, cmax);
				if (e->merged)
					continue;
				ne++;
				for (;;) {
					int type;
					const rc_memref_t *pm = op_memref(&x->parent, &type);
					if (pm == NULL || pm->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF || !pe_find(cc, pm, 0)->merged)
						break;
					n++;
					x = (const rc_modified_memref_t*)pm;
				}
				if (n)
					ns += n + 1;
			}
		for (i = 0; i < cc->rt->trigger_count; i++) {
			const rc_trigger_t *t = cc->rt->triggers[i].trigger;
			const rc_condset_t *cs;
			int alt;
			if (t == NULL)
				continue;
			for (alt = 0; alt < 2; alt++)
				for (cs = alt ? t->alternative : t->requirement; cs; cs = alt ? cs->next : NULL) {
					const rc_condition_t *c;
					for (c = cs->conditions; c; c = c->next)
						if (kept(c)) {
							count_const(cc, &c->operand1, cl, &nc, cmax);
							count_const(cc, &c->operand2, cl, &nc, cmax);
						}
				}
		}
		L->plain.expect = np;
		L->expr.expect = ne;
		L->step.expect = ns;
		L->cst.expect = nc;
		cc->cl = cl;                                               // kept for the dry pass; the scratch after it
		cc->ncl = nc;
		cc->tmp += (nc * 4 + 7) & ~7u;
		cc->tmp_size -= (nc * 4 + 7) & ~7u;
	}
	// every node's number (written by comp_nodes_emit(), once the pieces are there)
	{
		uint32_t np = 0, ne = 0;
		for (ml = &pool->memrefs; ml; ml = ml->next)
			for (i = 0; i < ml->count; i++) {
				PE *e = pe_find(cc, &ml->items[i], 0);
				if (!e->mark)
					continue;
				if (np >= 0xffff) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
				e->idx = (uint16_t)np++;
			}
		cc->nplain = np;
		for (mml = &pool->modified_memrefs; mml; mml = mml->next)
			for (i = 0; i < mml->count; i++) {
				PE *e = pe_find(cc, &mml->items[i].memref, 0);
				if (e->mark && !e->merged) {
					if (np + ne >= 0xffff) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
					e->idx = (uint16_t)(np + ne++);
				}
			}
	}
}

// the nodes written: the plain reads, then the expressions in the pool's order (parents before
// children); a node's chain is its run of merged parents, the deepest first
static void comp_nodes_emit(CC *cc)
{
	LEAN *L = cc->L;
	const rc_memrefs_t *pool = cc->rt->memrefs;
	const rc_memref_list_t *ml;
	const rc_modified_memref_list_t *mml;
	uint32_t i;
	for (ml = &pool->memrefs; ml; ml = ml->next)
		for (i = 0; i < ml->count; i++) {
			PE *e = pe_find(cc, &ml->items[i], 0);
			const rc_memref_t *m = &ml->items[i];
			PLAIN *p;
			if (!e->mark)
				continue;
			if (area_add(L, &L->plain, 1) != e->idx) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
			p = (PLAIN*)area_at(&L->plain, e->idx);
			p->hdr = (m->address & 0xffffffu) | ((uint32_t)(m->value.size & 31) << 24);
			p->value = m->value.value;                             // (0 at activation; the same start as rcheevos's)
			p->prior = m->value.prior;
		}
	for (mml = &pool->modified_memrefs; mml; mml = mml->next)
		for (i = 0; i < mml->count; i++) {
			PE *e = pe_find(cc, &mml->items[i].memref, 0);
			if (e->mark && !e->merged)
				if (cc->nplain + area_add(L, &L->expr, 1) != e->idx) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
		}
	for (mml = &pool->modified_memrefs; mml; mml = mml->next)
		for (i = 0; i < mml->count; i++) {
			const rc_modified_memref_t *mm = &mml->items[i], *x;
			PE *e = pe_find(cc, &mm->memref, 0);
			EXPR *ex;
			uint32_t n = 0, s;
			if (!e->mark || e->merged)
				continue;
			ex = (EXPR*)area_at(&L->expr, e->idx - cc->nplain);
			ex->value = mm->memref.value.value;
			ex->prior = mm->memref.value.prior;
			ex->flags = (uint8_t)((mm->modifier_type & 31) | (node_is_float(&mm->memref) ? EX_FLOAT : 0));
			x = mm;
			for (;;) {
				int type;
				const rc_memref_t *pm = op_memref(&x->parent, &type);
				PE *pe;
				if (pm == NULL || pm->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF)
					break;
				pe = pe_find(cc, pm, 0);
				if (!pe->merged)
					break;
				if (n >= cc->chain_max) { L->err = LEAN_E_SCRATCH; longjmp(L->fail, 1); }
				cc->chain[n++] = (const rc_modified_memref_t*)pm;
				x = (const rc_modified_memref_t*)pm;
			}
			if (n == 0) {
				comp_operand(cc, &mm->parent, ex->parent);
				comp_modifier(cc, mm, ex->mod);
				continue;
			}
			// x is the deepest: its parent is the chain's base; then each merged one's modifier,
			// then this node's own
			comp_operand(cc, &x->parent, ex->parent);
			ex->flags |= EX_CHAIN;
			ex->mod[0] = (uint8_t)(n + 1);
			ex->mod[1] = (uint8_t)((n + 1) >> 8);
			ex->mod[2] = 0;
			// the steps one at a time, so a chain runs over a piece's end (the evaluator's cursor
			// goes step by step too) and a chain can be any length
			while (n--) {
				const rc_modified_memref_t *m2 = cc->chain[n];
				STEP *st;
				s = area_add(L, &L->step, 1);
				st = (STEP*)area_at(&L->step, s);
				comp_modifier(cc, m2, st->op);
				st->f = (uint8_t)((m2->modifier_type & 31) | (node_is_float(&m2->memref) ? ST_FLOAT : 0));
			}
			{
				STEP *st;
				s = area_add(L, &L->step, 1);
				st = (STEP*)area_at(&L->step, s);
				comp_modifier(cc, mm, st->op);
				st->f = (uint8_t)((mm->modifier_type & 31) | (node_is_float(&mm->memref) ? ST_FLOAT : 0));
			}
		}
	L->st.nodes_plain = L->plain.n;
	L->st.nodes_expr = L->expr.n;
	L->st.steps = L->step.n;
}

static uint64_t hash_bytes(uint64_t h, const void *p, uint32_t n)
{
	const uint8_t *b = (const uint8_t*)p;
	while (n--)
		h = (h ^ *b++) * 1099511628211ull;
	return h;
}

// one group compiled: its unit in the group area; counters and bits it takes
static uint32_t comp_group(CC *cc, const rc_condset_t *cs, uint32_t *ncounters, uint32_t *nbits)
{
	LEAN *L = cc->L;
	GROUP g;
	uint32_t ncond = 0, nc = 0, nb = 0, i, unit, cidx, bytes, h32;
	uint64_t h;
	uint32_t *targets = (uint32_t*)(cc->tmp + cc->tmp_size / 2);  // the tmp area: conditions in the first half, targets in the second
	const rc_condition_t *conds = cs->conditions ? rc_condset_get_conditions((rc_condset_t*)cs) : NULL;
	uint32_t n_in[5] = { cs->num_pause_conditions, cs->num_reset_conditions, cs->num_hittarget_conditions, cs->num_measured_conditions, cs->num_other_conditions };
	uint16_t *n_out[5];
	uint32_t seg, at = 0;
	memset(&g, 0, sizeof(g));
	n_out[0] = &g.n_pause; n_out[1] = &g.n_reset; n_out[2] = &g.n_hit; n_out[3] = &g.n_meas; n_out[4] = &g.n_other;
	for (seg = 0; seg < 5; seg++) {
		for (i = 0; i < n_in[seg]; i++, at++) {
			const rc_condition_t *c = &conds[at];
			COND *o;
			if (!kept(c))
				continue;
			if ((ncond + 1) * sizeof(COND) > cc->tmp_size / 2 || (nc + 1) * 4 > cc->tmp_size / 2) { L->err = LEAN_E_SCRATCH; longjmp(L->fail, 1); }
			o = (COND*)cc->tmp + ncond++;
			comp_operand(cc, &c->operand1, o->a);
			comp_operand(cc, &c->operand2, o->b);
			o->tf = (uint8_t)((c->type & 15) | (c->oper << 4));
			o->hits = (uint8_t)((is_counter(c) ? CF_COUNTER : 0) | (same_delta(c) ? CF_SAMEDELTA : 0));
			if (o->hits & CF_COUNTER)
				targets[nc++] = c->required_hits;
			else
				nb++;
			(*n_out[seg])++;
		}
	}
	(void)conds;
	*ncounters = nc;
	*nbits = nb;
	L->st.conditions += ncond;
	// seen before?
	h = hash_bytes(14695981039346656037ull, cc->tmp, ncond * sizeof(COND));
	h = hash_bytes(h, targets, nc * 4);
	h = hash_bytes(h, &g.n_pause, 5 * sizeof(uint16_t));
	bytes = (uint32_t)sizeof(GROUP) + nc * 4;
	h32 = (uint32_t)(h ^ (h >> 32));
	for (;;) {
		GH *s;
		h32 &= cc->gh_slots - 1;
		s = &cc->gh[h32];
		if (!s->used)
			break;
		if (s->h == h && s->len == ncond) {
			const GROUP *og;
			if (cc->dry)                                           // (counting: the hash will do; the real pass compares)
				return s->unit;
			og = (const GROUP*)area_at(&L->grp, s->unit);
			if (memcmp(&og->n_pause, &g.n_pause, 5 * sizeof(uint16_t)) == 0 &&
			    memcmp(og + 1, targets, nc * 4) == 0 &&
			    (ncond == 0 || memcmp(area_at(&L->cond, og->loc), cc->tmp, ncond * sizeof(COND)) == 0))
				return s->unit;
		}
		h32++;
	}
	// a new one: its conditions in one piece, then the record and its targets
	if (ncond) {
		if (L->cond.n + ncond > 0xffff) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
		cidx = area_add(L, &L->cond, ncond);
		if (!cc->dry)
			memcpy(area_at(&L->cond, cidx), cc->tmp, ncond * sizeof(COND));
	} else {
		cidx = 0;
	}
	g.loc = (uint16_t)cidx;
	unit = area_add(L, &L->grp, (bytes + 3) / 4);
	if (unit > 0xffff) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
	if (!cc->dry) {
		memcpy(area_at(&L->grp, unit), &g, sizeof(g));
		memcpy((GROUP*)area_at(&L->grp, unit) + 1, targets, nc * 4);
	}
	{
		GH *s = &cc->gh[h32];
		s->used = 1;
		s->h = h;
		s->unit = (uint16_t)unit;
		s->len = (uint16_t)ncond;
	}
	L->st.groups_unique++;
	return unit;
}

// the triggers, their groups and conditions; twice: counting (cc->dry: nothing allocated or
// written, the hash standing for a group), then for real with every table cut to size
static void comp_triggers(CC *cc)
{
	LEAN *L = cc->L;
	uint32_t i, n = 0, cbase = 0, bbase = 0;
	for (i = 0; i < cc->rt->trigger_count; i++)
		if (cc->rt->triggers[i].trigger)
			n++;
	L->ntrig = L->nginst = 0;
	L->st.conditions = L->st.groups = L->st.groups_unique = 0;
	if (!cc->dry)
		L->toff = (uint32_t*)lalloc(L, (n ? n : 1) * sizeof(uint32_t));
	for (i = 0; i < cc->rt->trigger_count; i++) {
		const rc_trigger_t *t = cc->rt->triggers[i].trigger;
		const rc_condset_t *cs;
		TRIG tr;
		TG tg;
		uint32_t ng = 0, off, k;
		int alt;
		if (t == NULL)
			continue;
		if (t->requirement) ng++;
		for (cs = t->alternative; cs; cs = cs->next) ng++;
		if (ng > 0xffff) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
		off = area_add(L, &L->trig, ((uint32_t)sizeof(TRIG) + ng * (uint32_t)sizeof(TG) + 3) & ~3u);   // (4-aligned, one piece: Digimon's biggest has 449 groups, 2.7 KB)
		if (!cc->dry)
			L->toff[L->ntrig] = off;
		L->ntrig++;
		memset(&tr, 0, sizeof(tr));
		tr.measured_target = t->measured_target;
		tr.id = cc->rt->triggers[i].id;
		tr.ginst = (uint16_t)L->nginst;
		tr.ngroups = (uint16_t)ng;
		tr.flags = (uint8_t)((t->measured_as_percent ? TR_PERCENT : 0) | (t->requirement ? TR_CORE : 0));
		k = 0;
		for (alt = 0; alt < 2; alt++) {
			for (cs = alt ? t->alternative : t->requirement; cs; cs = alt ? cs->next : NULL) {
				uint32_t nc, nb;
				tg.g = (uint16_t)comp_group(cc, cs, &nc, &nb);
				if (cbase + nc > 0xffff || bbase + nb > 0xffff || L->nginst >= 0xffff) { L->err = LEAN_E_TOO_BIG; longjmp(L->fail, 1); }
				tg.cb = (uint16_t)cbase;
				tg.bb = (uint16_t)bbase;
				cbase += nc;
				bbase += nb;
				if (!cc->dry)
					memcpy((uint8_t*)area_at(&L->trig, off) + sizeof(TRIG) + k * sizeof(TG), &tg, sizeof(tg));
				k++;
				L->nginst++;
				L->st.groups++;
			}
		}
		tr.cend = (uint16_t)cbase;
		tr.bend = (uint16_t)bbase;
		if (!cc->dry)
			memcpy(area_at(&L->trig, off), &tr, sizeof(tr));
	}
	L->st.triggers = L->ntrig;
	L->st.counters = cbase;
	L->st.bits = bbase;
	if (cc->dry)
		return;
	state_alloc(L);
}

int lean_compile(const rc_runtime_t *rt, lean_alloc_t alloc, void *alloc_ud, void *scratch, size_t scratch_size, LEAN **out)
{
	LEAN *L;
	CC cc;
	uint32_t npool = 0, ngroups = 0, i, slots;
	const rc_memref_list_t *ml;
	const rc_modified_memref_list_t *mml;
	uint8_t *s = (uint8_t*)scratch;
	size_t left = scratch_size;

	*out = NULL;
	L = (LEAN*)alloc(alloc_ud, sizeof(LEAN));
	if (L == NULL)
		return LEAN_E_NOMEM;
	memset(L, 0, sizeof(*L));
	L->alloc = alloc;
	L->alloc_ud = alloc_ud;
	L->st.bytes = sizeof(LEAN);
	// the pieces: small, so they pack into the MCU's four blocks of on-chip RAM (each piece has
	// the heap's 8-byte header; the module places them best-fit); a group's conditions must be in
	// one piece, so theirs are 8 KB, or 16 KB for a set with a bigger group (the card's biggest is
	// 9 KB of them, Tactics Ogre's); a group's record with its targets likewise 8 KB
	{
		uint32_t maxg = 0, maxc = 0, maxt = 0;                     // a group's most conditions and counters, a trigger's most groups
		for (i = 0; i < rt->trigger_count; i++) {
			const rc_trigger_t *t = rt->triggers[i].trigger;
			const rc_condset_t *cs;
			uint32_t ng = 0;
			int alt;
			if (!t) continue;
			for (alt = 0; alt < 2; alt++)
				for (cs = alt ? t->alternative : t->requirement; cs; cs = alt ? cs->next : NULL) {
					const rc_condition_t *c;
					uint32_t n = 0, k = 0;
					for (c = cs->conditions; c; c = c->next) {
						n += kept(c);
						k += kept(c) && is_counter(c);
					}
					if (n > maxg) maxg = n;
					if (k > maxc) maxc = k;
					ng++;
				}
			if (ng > maxt) maxt = ng;
		}
		area_init(&L->cond, sizeof(COND), maxg > 2048 ? 12 : maxg > 1024 ? 11 : 10);   // 1,024 × 8 = 8 KB, or 2,048 × 8 (4 KB pieces packed Hexen worse),
		                                                                             // or 4,096 × 8 = 32 KB (Tactics Ogre's "Let Us Cling Together": 4,038 conditions, 2026-10-30)
		area_init(&L->grp, 4, 12 + 4 * maxc > 8192 ? 12 : 12 + 4 * maxc > 4096 ? 11 : 10);   // 1,024 × 4 = 4 KB, 8 KB, or 16 KB
		area_init(&L->trig, 1, sizeof(TRIG) + 6 * maxt > 4096 ? 13 : 12);   // bytes, 4 KB, or 8 KB (Digimon's biggest trigger: 449 groups)
	}
	area_init(&L->plain, sizeof(PLAIN), 8);                        // 256 × 12 = 3 KB a piece
	area_init(&L->expr, sizeof(EXPR), 8);                          // 256 × 16 = 4 KB
	area_init(&L->step, sizeof(STEP), 10);                         // 1,024 × 4 = 4 KB
	area_init(&L->cst, 4, 10);
	if (setjmp(L->fail))
		return L->err;

	// the scratch: the pool table, the groups' hashes, the chain list, a group's conditions
	for (ml = &rt->memrefs->memrefs; ml; ml = ml->next) npool += ml->count;
	for (mml = &rt->memrefs->modified_memrefs; mml; mml = mml->next) npool += mml->count;
	for (i = 0; i < rt->trigger_count; i++) {
		const rc_trigger_t *t = rt->triggers[i].trigger;
		const rc_condset_t *cs;
		if (!t) continue;
		if (t->requirement) ngroups++;
		for (cs = t->alternative; cs; cs = cs->next) ngroups++;
	}
	memset(&cc, 0, sizeof(cc));
	cc.L = L;
	cc.rt = rt;
	for (slots = 1024; slots < npool * 2 + 16; slots <<= 1) ;
	cc.pe_slots = slots;
	if (left < slots * sizeof(PE)) return LEAN_E_SCRATCH;
	cc.pe = (PE*)s; memset(cc.pe, 0, slots * sizeof(PE)); s += slots * sizeof(PE); left -= slots * sizeof(PE);
	for (slots = 256; slots < ngroups * 2 + 16; slots <<= 1) ;
	cc.gh_slots = slots;
	if (left < slots * sizeof(GH)) return LEAN_E_SCRATCH;
	cc.gh = (GH*)s; memset(cc.gh, 0, slots * sizeof(GH)); s += slots * sizeof(GH); left -= slots * sizeof(GH);
	cc.chain_max = npool + 1;
	if (left < cc.chain_max * sizeof(void*)) return LEAN_E_SCRATCH;
	cc.chain = (const rc_modified_memref_t**)s; s += cc.chain_max * sizeof(void*); left -= cc.chain_max * sizeof(void*);
	if (left < 4096) return LEAN_E_SCRATCH;
	cc.tmp = s;
	cc.tmp_size = (uint32_t)(left & ~7u);

	// the plan (what each table holds), a counting pass over the triggers, then every piece at
	// once in the canonical order, then the writing
	comp_nodes(&cc);
	cc.dry = 1;
	L->cond.dry = L->grp.dry = L->trig.dry = 1;
	comp_triggers(&cc);
	area_restart(&L->cond);
	area_restart(&L->grp);
	area_restart(&L->trig);
	memset(cc.gh, 0, cc.gh_slots * sizeof(GH));
	cc.dry = 0;
	pieces_alloc(L);
	comp_nodes_emit(&cc);
	comp_triggers(&cc);
	L->st.nodes_plain = L->plain.n;
	L->st.nodes_expr = L->expr.n;
	L->st.steps = L->step.n;
	*out = L;
	return LEAN_OK;
}
#endif /* LEAN_COMPILER */

/******************************************************************************/
// The compact form as bytes, and back

typedef struct {
	uint32_t magic, version;
	uint32_t n[7];                                                 // items in each area (areas_of()'s order)
	uint8_t  shift[7], pad;                                        // each area's items a piece, as a power of two
	uint32_t ntrig, nginst, counters, bits, conditions, groups, groups_unique;
} LEAN_HDR;
#define LEAN_MAGIC         0x4e41454cu                             // "LEAN"
#define LEAN_BLOB_VERSION  1

int lean_write(const LEAN *L0, lean_io_t write, void *ud)
{
	LEAN *L = (LEAN*)L0;
	LEAN_HDR h;
	AREA *as[7];
	int i;
	uint32_t k;
	memset(&h, 0, sizeof(h));
	h.magic = LEAN_MAGIC;
	h.version = LEAN_BLOB_VERSION;
	areas_of(L, as);
	for (i = 0; i < 7; i++) {
		h.n[i] = as[i]->n;
		h.shift[i] = as[i]->shift;
	}
	h.ntrig = L->ntrig;
	h.nginst = L->nginst;
	h.counters = L->st.counters;
	h.bits = L->st.bits;
	h.conditions = L->st.conditions;
	h.groups = L->st.groups;
	h.groups_unique = L->st.groups_unique;
	if (write(ud, &h, sizeof(h)) != 0)
		return LEAN_E_IO;
	for (i = 0; i < 7; i++) {
		AREA *a = as[i];
		uint32_t per = 1u << a->shift, left = a->n;
		for (k = 0; left; k++) {
			uint32_t items = left < per ? left : per;
			if (write(ud, a->chunk[k], items * a->stride) != 0)
				return LEAN_E_IO;
			left -= items;
		}
	}
	if (L->ntrig && write(ud, L->toff, L->ntrig * sizeof(uint32_t)) != 0)
		return LEAN_E_IO;
	return LEAN_OK;
}

int lean_load(lean_io_t read, void *ud, lean_alloc_t alloc, void *alloc_ud, LEAN **out)
{
	LEAN *L;
	LEAN_HDR h;
	AREA *as[7];
	int i;
	uint32_t k;
	*out = NULL;
	if (read(ud, &h, sizeof(h)) != 0)
		return LEAN_E_IO;
	if (h.magic != LEAN_MAGIC || h.version != LEAN_BLOB_VERSION)
		return LEAN_E_FORMAT;
	L = (LEAN*)alloc(alloc_ud, sizeof(LEAN));
	if (L == NULL)
		return LEAN_E_NOMEM;
	memset(L, 0, sizeof(*L));
	L->alloc = alloc;
	L->alloc_ud = alloc_ud;
	L->st.bytes = sizeof(LEAN);
	if (setjmp(L->fail))
		return L->err;
	areas_of(L, as);
	for (i = 0; i < 7; i++) {
		if (h.shift[i] > 15 || h.n[i] > (0xffffu << 1)) {
			L->err = LEAN_E_FORMAT;
			longjmp(L->fail, 1);
		}
		area_init(as[i], area_stride[i], h.shift[i]);
		as[i]->expect = h.n[i];
	}
	pieces_alloc(L);
	for (i = 0; i < 7; i++) {
		AREA *a = as[i];
		uint32_t per = 1u << a->shift, left = h.n[i];
		for (k = 0; left; k++) {
			uint32_t items = left < per ? left : per;
			if (read(ud, a->chunk[k], items * a->stride) != 0) {
				L->err = LEAN_E_IO;
				longjmp(L->fail, 1);
			}
			left -= items;
		}
		a->n = h.n[i];
	}
	L->ntrig = h.ntrig;
	L->nginst = h.nginst;
	L->toff = (uint32_t*)lalloc(L, (h.ntrig ? h.ntrig : 1) * sizeof(uint32_t));
	if (h.ntrig && read(ud, L->toff, h.ntrig * sizeof(uint32_t)) != 0) {
		L->err = LEAN_E_IO;
		longjmp(L->fail, 1);
	}
	for (k = 0; k < h.ntrig; k++)
		if (L->toff[k] + sizeof(TRIG) > L->trig.n) {
			L->err = LEAN_E_FORMAT;
			longjmp(L->fail, 1);
		}
	L->st.triggers = h.ntrig;
	L->st.groups = h.groups;
	L->st.groups_unique = h.groups_unique;
	L->st.conditions = h.conditions;
	L->st.counters = h.counters;
	L->st.bits = h.bits;
	L->st.nodes_plain = L->plain.n;
	L->st.nodes_expr = L->expr.n;
	L->st.steps = L->step.n;
	L->st.consts = L->cst.n;
	state_alloc(L);
	*out = L;
	return LEAN_OK;
}

void lean_trigger_disable(LEAN *L, int i)
{
	L->ts[i].state = RC_TRIGGER_STATE_INACTIVE;
}

/******************************************************************************/
// Evaluation: rcheevos's, on the compact form

typedef struct {                                                   // rc_eval_state_t's fields that triggers use
	rc_typed_value_t measured_value;
	int32_t add_hits;
	uint8_t is_true, is_primed, is_paused, can_measure, measured_from_hits;
	uint8_t and_next, or_next, reset_next, stop_processing;
	uint8_t has_hits, was_reset, was_cond_reset;
} EVAL;

typedef struct {                                                   // the walk through a group's conditions
	const COND *c;
	const uint32_t *targets;
	uint32_t *counters;                                            // the group's first counter
	uint32_t k;                                                    // counters walked
	uint8_t *bits;
	uint32_t bit;                                                  // the next bit's index
} WALK;

typedef struct {                                                   // one condition's hits (rc_condition_t's current_hits and required_hits)
	uint32_t *counter;                                             // or NULL: a bit
	uint8_t *bits;
	uint32_t bit, required;
} HC;

static void walk_hits(WALK *w, const COND *c, HC *h)
{
	if (c->hits & CF_COUNTER) {
		h->counter = &w->counters[w->k];
		h->required = w->targets[w->k];
		w->k++;
	} else {
		h->counter = NULL;
		h->bits = w->bits;
		h->bit = w->bit++;
		h->required = 0;
	}
}

static uint32_t hits_get(const HC *h)
{
	if (h->counter)
		return *h->counter;
	return (h->bits[h->bit >> 3] >> (h->bit & 7)) & 1;
}

static void hits_set(const HC *h, uint32_t v)
{
	if (h->counter)
		*h->counter = v;
	else if (v)
		h->bits[h->bit >> 3] |= (uint8_t)(1 << (h->bit & 7));
	else
		h->bits[h->bit >> 3] &= (uint8_t)~(1 << (h->bit & 7));
}

// operand.c's rc_transform_operand_value()
static uint32_t transform_operand(uint32_t value, int type, int size)
{
	switch (type) {
	case LT_BCD:
		switch (size) {
		case RC_MEMSIZE_8_BITS:
			value = ((value >> 4) & 0x0f) * 10 + (value & 0x0f);
			break;
		case RC_MEMSIZE_16_BITS: case RC_MEMSIZE_16_BITS_BE:
			value = ((value >> 12) & 0x0f) * 1000 + ((value >> 8) & 0x0f) * 100 + ((value >> 4) & 0x0f) * 10 + (value & 0x0f);
			break;
		case RC_MEMSIZE_24_BITS: case RC_MEMSIZE_24_BITS_BE:
			value = ((value >> 20) & 0x0f) * 100000 + ((value >> 16) & 0x0f) * 10000 + ((value >> 12) & 0x0f) * 1000 +
			        ((value >> 8) & 0x0f) * 100 + ((value >> 4) & 0x0f) * 10 + (value & 0x0f);
			break;
		case RC_MEMSIZE_32_BITS: case RC_MEMSIZE_32_BITS_BE: case RC_MEMSIZE_VARIABLE:
			value = ((value >> 28) & 0x0f) * 10000000 + ((value >> 24) & 0x0f) * 1000000 + ((value >> 20) & 0x0f) * 100000 +
			        ((value >> 16) & 0x0f) * 10000 + ((value >> 12) & 0x0f) * 1000 + ((value >> 8) & 0x0f) * 100 +
			        ((value >> 4) & 0x0f) * 10 + (value & 0x0f);
			break;
		default:
			break;
		}
		break;
	case LT_INV:
		switch (size) {
		case RC_MEMSIZE_LOW: case RC_MEMSIZE_HIGH: value ^= 0x0f; break;
		case RC_MEMSIZE_8_BITS: value ^= 0xff; break;
		case RC_MEMSIZE_16_BITS: case RC_MEMSIZE_16_BITS_BE: value ^= 0xffff; break;
		case RC_MEMSIZE_24_BITS: case RC_MEMSIZE_24_BITS_BE: value ^= 0xffffff; break;
		case RC_MEMSIZE_32_BITS: case RC_MEMSIZE_32_BITS_BE: case RC_MEMSIZE_VARIABLE: value ^= 0xffffffff; break;
		default: value ^= 0x01; break;
		}
		break;
	default:
		break;
	}
	return value;
}

// operand.c's rc_evaluate_operand(): the read, then the size's transform, then BCD/invert
static void eval_operand(const LEAN *L, const uint8_t *o, rc_typed_value_t *r)
{
	uint32_t ref = o[0] | ((uint32_t)o[1] << 8), v;
	int size = o[2] & 31, type = o[2] >> 5;
	if (type == LT_CONST) {
		r->type = RC_VALUE_TYPE_UNSIGNED;
		r->value.u32 = *(const uint32_t*)area_at(&L->cst, ref);
		return;
	}
	if (type == LT_FLOAT) {
		r->type = RC_VALUE_TYPE_FLOAT;
		v = *(const uint32_t*)area_at(&L->cst, ref);
		memcpy(&r->value.f32, &v, 4);
		return;
	}
	if (ref < L->plain.n) {
		const PLAIN *p = (const PLAIN*)area_at(&L->plain, ref);
		r->type = RC_VALUE_TYPE_UNSIGNED;
		v = (type == LT_PRIOR) ? p->prior : (type == LT_DELTA && (p->hdr & PL_CHANGED)) ? p->prior : p->value;
	} else {
		const EXPR *e = (const EXPR*)area_at(&L->expr, ref - L->plain.n);
		r->type = (e->flags & EX_FLOAT) ? RC_VALUE_TYPE_FLOAT : RC_VALUE_TYPE_UNSIGNED;
		v = (type == LT_PRIOR) ? e->prior : (type == LT_DELTA && (e->flags & EX_CHANGED)) ? e->prior : e->value;
	}
	r->value.u32 = v;
	rc_transform_memref_value(r, (uint8_t)size);
	if (r->type == RC_VALUE_TYPE_UNSIGNED)
		r->value.u32 = transform_operand(r->value.u32, type, size);
}

// memref.c's rc_get_modified_memref_value(): one operator applied to value with the modifier
static void apply_step(const LEAN *L, rc_typed_value_t *value, const uint8_t *mod, int op, int flt, rc_peek_t peek, void *ud)
{
	rc_typed_value_t modifier;
	char ntype = flt ? RC_VALUE_TYPE_FLOAT : RC_VALUE_TYPE_UNSIGNED;
	eval_operand(L, mod, &modifier);
	switch (op) {
	case RC_OPERATOR_INDIRECT_READ:
		rc_typed_value_add(value, &modifier);
		rc_typed_value_convert(value, RC_VALUE_TYPE_UNSIGNED);
		value->value.u32 = rc_peek_value(value->value.u32, (uint8_t)(mod[2] & 31), peek, ud);
		value->type = ntype;
		break;
	case RC_OPERATOR_SUB_PARENT:
		rc_typed_value_negate(value);
		rc_typed_value_add(value, &modifier);
		rc_typed_value_convert(value, ntype);
		break;
	case RC_OPERATOR_SUB_ACCUMULATOR:
		rc_typed_value_negate(&modifier);
		/* fallthrough */
	case RC_OPERATOR_ADD_ACCUMULATOR:
		rc_typed_value_convert(&modifier, value->type);
		rc_typed_value_add(value, &modifier);
		rc_typed_value_convert(value, ntype);
		break;
	default:
		rc_typed_value_combine(value, &modifier, (uint8_t)op);
		rc_typed_value_convert(value, ntype);
		break;
	}
}

static uint32_t expr_value(const LEAN *L, const EXPR *e, uint32_t *step, rc_peek_t peek, void *ud)
{
	rc_typed_value_t value;
	eval_operand(L, e->parent, &value);
	if (!(e->flags & EX_CHAIN)) {
		apply_step(L, &value, e->mod, EX_OP(e->flags), e->flags & EX_FLOAT, peek, ud);
		return value.value.u32;
	}
	{
		uint32_t n = e->mod[0] | ((uint32_t)e->mod[1] << 8), k;
		int prev_float = 0;
		for (k = 0; k < n; k++) {
			const STEP *st = (const STEP*)area_at(&L->step, (*step)++);
			if (k) {
				// the total so far, as rcheevos's next expression reads its parent: a 32-bit read
				// of an integer, a float read of a float
				value.type = prev_float ? RC_VALUE_TYPE_FLOAT : RC_VALUE_TYPE_UNSIGNED;
				rc_transform_memref_value(&value, prev_float ? RC_MEMSIZE_FLOAT : RC_MEMSIZE_32_BITS);
			}
			apply_step(L, &value, st->op, st->f & 31, st->f & ST_FLOAT, peek, ud);
			prev_float = (st->f & ST_FLOAT) != 0;
		}
	}
	return value.value.u32;
}

// memref.c's rc_update_memref_values()
static void update_nodes(LEAN *L, rc_peek_t peek, void *ud)
{
	uint32_t i, step = 0;
	for (i = 0; i < L->plain.n; i++) {
		PLAIN *p = (PLAIN*)area_at(&L->plain, i);
		uint32_t v = rc_peek_value(PL_ADDR(p->hdr), (uint8_t)PL_SIZE(p->hdr), peek, ud);
		if (p->value == v) {
			p->hdr &= ~PL_CHANGED;
		} else {
			p->prior = p->value;
			p->value = v;
			p->hdr |= PL_CHANGED;
		}
	}
	for (i = 0; i < L->expr.n; i++) {
		EXPR *e = (EXPR*)area_at(&L->expr, i);
		uint32_t v = expr_value(L, e, &step, peek, ud);
		if (e->value == v) {
			e->flags &= (uint8_t)~EX_CHANGED;
		} else {
			e->prior = e->value;
			e->value = v;
			e->flags |= EX_CHANGED;
		}
	}
}

// condition.c's rc_test_condition(), its general path; its optimized comparators give the same
// answers, but one: an operator that isn't a comparison (a legacy "A:x*2" written without the
// flag) is RC_PROCESSING_COMPARE_ALWAYS_TRUE there, where rc_typed_value_compare() would say 0
// for floats
static uint8_t test_condition(const LEAN *L, const COND *c)
{
	rc_typed_value_t v1, v2;
	if ((c->tf >> 4) > RC_OPERATOR_NE)
		return 1;
	if (c->hits & CF_SAMEDELTA) {
		// rc_test_condition_compare_memref_to_delta(): a read that didn't change this frame
		// counts as equal to its delta, whatever bits each side takes of it
		const PLAIN *p = (const PLAIN*)area_at(&L->plain, c->a[0] | ((uint32_t)c->a[1] << 8));
		if (!(p->hdr & PL_CHANGED)) {
			switch (c->tf >> 4) {
			case RC_OPERATOR_EQ: case RC_OPERATOR_GE: case RC_OPERATOR_LE:
				return 1;
			default:
				return 0;
			}
		}
	}
	eval_operand(L, c->a, &v1);
	eval_operand(L, c->b, &v2);
	return (uint8_t)(rc_typed_value_compare(&v1, &v2, (char)(c->tf >> 4)) != 0);
}

// condset.c's rc_condset_evaluate_*, with the condition's hits in h
static uint8_t evaluate_condition_no_add_hits(const LEAN *L, const COND *c, const HC *h, EVAL *es)
{
	uint8_t cond_valid = test_condition(L, c);
	uint32_t hits = hits_get(h);
	if (es->reset_next) {
		es->was_cond_reset |= (hits != 0);
		hits_set(h, 0);
		cond_valid = 0;
	} else {
		cond_valid &= es->and_next;
		cond_valid |= es->or_next;
		if (cond_valid) {
			es->has_hits = 1;
			if (h->required == 0) {
				hits_set(h, hits + 1);
			} else if (hits < h->required) {
				hits_set(h, ++hits);
				cond_valid = (hits == h->required);
			}
		} else if (hits > 0) {
			es->has_hits = 1;
			cond_valid = (hits == h->required);
		}
	}
	es->and_next = 1;
	es->or_next = 0;
	return cond_valid;
}

static uint32_t evaluate_total_hits(const HC *h, EVAL *es)
{
	uint32_t total_hits = hits_get(h);
	if (h->required != 0) {
		const int32_t signed_hits = (int32_t)total_hits + es->add_hits;
		total_hits = (signed_hits >= 0) ? (uint32_t)signed_hits : 0;
	}
	es->add_hits = 0;
	return total_hits;
}

static uint8_t evaluate_condition(const LEAN *L, const COND *c, const HC *h, EVAL *es)
{
	uint8_t cond_valid = evaluate_condition_no_add_hits(L, c, h, es);
	if (es->add_hits != 0 && h->required != 0) {
		uint32_t total_hits = evaluate_total_hits(h, es);
		cond_valid = (total_hits >= h->required);
	}
	es->reset_next = 0;
	return cond_valid;
}

// condset.c's rc_test_condset_internal() over n conditions of the walk
static void test_segment(const LEAN *L, WALK *w, uint32_t n, EVAL *es, int can_short_circuit)
{
	for (; n; n--, w->c++) {
		const COND *c = w->c;
		HC h;
		uint8_t cond_valid;
		walk_hits(w, c, &h);
		switch (c->tf & 15) {
		case RC_CONDITION_STANDARD:
			cond_valid = evaluate_condition(L, c, &h, es);
			es->is_true &= cond_valid;
			es->is_primed &= cond_valid;
			if (!cond_valid && can_short_circuit)
				es->stop_processing = 1;
			break;
		case RC_CONDITION_PAUSE_IF:
			cond_valid = evaluate_condition(L, c, &h, es);
			if (cond_valid) {
				es->is_paused = 1;
				es->is_true = es->is_primed = 0;
				es->stop_processing = 1;
			} else if (h.required == 0) {
				hits_set(&h, 0);
			}
			break;
		case RC_CONDITION_RESET_IF:
			cond_valid = evaluate_condition(L, c, &h, es);
			if (cond_valid) {
				es->is_true = es->is_primed = 0;
				es->was_reset = 1;
				es->stop_processing = 1;
			}
			break;
		case RC_CONDITION_TRIGGER:
			cond_valid = evaluate_condition(L, c, &h, es);
			es->is_true &= cond_valid;
			break;
		case RC_CONDITION_MEASURED:
			if (h.required == 0) {
				cond_valid = evaluate_condition(L, c, &h, es);
				es->is_true &= cond_valid;
				es->is_primed &= cond_valid;
				if (!cond_valid && can_short_circuit)
					es->stop_processing = 1;
				eval_operand(L, c->a, &es->measured_value);
				es->measured_from_hits = 0;
			} else {
				uint32_t total_hits;
				cond_valid = evaluate_condition_no_add_hits(L, c, &h, es);
				total_hits = evaluate_total_hits(&h, es);
				cond_valid = (total_hits >= h.required);
				es->is_true &= cond_valid;
				es->is_primed &= cond_valid;
				es->measured_value.value.u32 = total_hits;
				es->measured_value.type = RC_VALUE_TYPE_UNSIGNED;
				es->measured_from_hits = 1;
				es->reset_next = 0;
			}
			break;
		case RC_CONDITION_MEASURED_IF:
			cond_valid = evaluate_condition(L, c, &h, es);
			es->is_true &= cond_valid;
			es->is_primed &= cond_valid;
			es->can_measure &= cond_valid;
			break;
		case RC_CONDITION_ADD_HITS:
			evaluate_condition_no_add_hits(L, c, &h, es);
			es->add_hits += (int32_t)hits_get(&h);
			es->reset_next = 0;
			break;
		case RC_CONDITION_SUB_HITS:
			evaluate_condition_no_add_hits(L, c, &h, es);
			es->add_hits -= (int32_t)hits_get(&h);
			es->reset_next = 0;
			break;
		case RC_CONDITION_RESET_NEXT_IF:
			es->reset_next = evaluate_condition_no_add_hits(L, c, &h, es);
			break;
		case RC_CONDITION_AND_NEXT:
			es->and_next = evaluate_condition_no_add_hits(L, c, &h, es);
			break;
		case RC_CONDITION_OR_NEXT:
			es->or_next = evaluate_condition_no_add_hits(L, c, &h, es);
			break;
		default:                                                   // (AddSource and the rest aren't kept)
			es->stop_processing = 1;
			es->is_true = es->is_primed = 0;
			break;
		}
		if (es->stop_processing && can_short_circuit) {
			w->c++;
			n--;
			break;
		}
	}
	// the walk past what wasn't evaluated, so the next segment's slots are right
	for (; n; n--, w->c++) {
		if (w->c->hits & CF_COUNTER) w->k++; else w->bit++;
	}
}

static void skip_segment(WALK *w, uint32_t n)
{
	for (; n; n--, w->c++) {
		if (w->c->hits & CF_COUNTER) w->k++; else w->bit++;
	}
}

static void walk_start(LEAN *L, WALK *w, const GROUP *g, const TG *tg)
{
	w->c = (const COND*)area_at(&L->cond, g->loc);
	w->targets = (const uint32_t*)(g + 1);
	w->counters = L->counters + tg->cb;
	w->k = 0;
	w->bits = L->bits;
	w->bit = tg->bb;
}

// condset.c's rc_test_condset()
static int test_group(LEAN *L, const TG *tg, uint32_t ginst, EVAL *es)
{
	const GROUP *g = (const GROUP*)area_at(&L->grp, tg->g);
	WALK w;
	es->measured_value.type = RC_VALUE_TYPE_NONE;
	es->add_hits = 0;
	es->is_true = 1;
	es->is_primed = 1;
	es->is_paused = 0;
	es->can_measure = 1;
	es->measured_from_hits = 0;
	es->and_next = 1;
	es->or_next = 0;
	es->reset_next = 0;
	es->stop_processing = 0;
	walk_start(L, &w, g, tg);
	if (g->n_pause) {
		test_segment(L, &w, g->n_pause, es, 1);
		if (es->is_paused)
			L->gpaused[ginst >> 3] |= (uint8_t)(1 << (ginst & 7));
		else
			L->gpaused[ginst >> 3] &= (uint8_t)~(1 << (ginst & 7));
		if (es->is_paused)
			return 0;
	}
	if (g->n_reset)
		test_segment(L, &w, g->n_reset, es, 0);                    // (rcheevos never short-circuits a trigger's groups)
	if (g->n_hit) {
		if (!es->was_reset)
			test_segment(L, &w, g->n_hit, es, 0);
		else
			skip_segment(&w, g->n_hit);                            // (their hits are about to be reset)
	}
	if (g->n_meas) {
		if (es->was_reset) {
			WALK z = w;
			uint32_t n;
			for (n = g->n_meas; n; n--, z.c++) {
				HC h;
				walk_hits(&z, z.c, &h);
				hits_set(&h, 0);
			}
		}
		test_segment(L, &w, g->n_meas, es, 0);
		if (es->measured_value.type != RC_VALUE_TYPE_NONE) {
			if (!es->can_measure || (es->measured_from_hits && es->was_reset)) {
				es->measured_value.type = RC_VALUE_TYPE_UNSIGNED;
				es->measured_value.value.u32 = 0;
			}
		}
	}
	if (g->n_other) {
		if (es->is_true)
			test_segment(L, &w, g->n_other, es, 0);
		else if (!es->was_reset)
			test_segment(L, &w, g->n_other, es, 0);
	}
	return es->is_true;
}

static void reset_range(LEAN *L, uint32_t cb, uint32_t ce, uint32_t bb, uint32_t be)
{
	uint32_t i;
	for (i = cb; i < ce; i++)
		L->counters[i] = 0;
	for (i = bb; i < be; i++)
		L->bits[i >> 3] &= (uint8_t)~(1 << (i & 7));
}

// trigger.c's rc_reset_trigger_hitcounts()
static void reset_hitcounts(LEAN *L, const TRIG *tr)
{
	const TG *tg = (const TG*)(tr + 1);
	if (tr->ngroups)
		reset_range(L, tg[0].cb, tr->cend, tg[0].bb, tr->bend);
}

// trigger.c's rc_condset_is_measured_from_hitcount()
static int measured_from_hitcount(LEAN *L, const TG *tg, uint32_t measured)
{
	const GROUP *g = (const GROUP*)area_at(&L->grp, tg->g);
	WALK w;
	uint32_t n = (uint32_t)g->n_pause + g->n_reset + g->n_hit + g->n_meas + g->n_other;
	walk_start(L, &w, g, tg);
	for (; n; n--, w.c++) {
		HC h;
		walk_hits(&w, w.c, &h);
		if ((w.c->tf & 15) == RC_CONDITION_MEASURED && h.required && hits_get(&h) == measured)
			return 1;
	}
	return 0;
}

static int group_paused(const LEAN *L, uint32_t ginst)
{
	return (L->gpaused[ginst >> 3] >> (ginst & 7)) & 1;
}

// trigger.c's rc_evaluate_trigger()
static int evaluate_trigger(LEAN *L, int ti)
{
	const TRIG *tr = (const TRIG*)area_at(&L->trig, L->toff[ti]);
	const TG *tg = (const TG*)(tr + 1);
	TSTATE *ts = &L->ts[ti];
	EVAL es;
	rc_typed_value_t measured_value;
	int measured_from_hits = 0, ret, first_alt = (tr->flags & TR_CORE) ? 1 : 0;
	uint32_t gi;
	char is_paused, is_primed;

	switch (ts->state) {
	case RC_TRIGGER_STATE_TRIGGERED:
	case RC_TRIGGER_STATE_DISABLED:
	case RC_TRIGGER_STATE_INACTIVE:
		return RC_TRIGGER_STATE_INACTIVE;                          // (the reads are updated for every trigger already)
	default:
		break;
	}
	memset(&es, 0, sizeof(es));
	measured_value.type = RC_VALUE_TYPE_NONE;
	if (tr->flags & TR_CORE) {
		ret = test_group(L, &tg[0], tr->ginst, &es);
		is_paused = (char)es.is_paused;
		is_primed = (char)es.is_primed;
		if (es.measured_value.type != RC_VALUE_TYPE_NONE) {
			memcpy(&measured_value, &es.measured_value, sizeof(measured_value));
			measured_from_hits = es.measured_from_hits;
		}
	} else {
		ret = 1;
		is_paused = 0;
		is_primed = 1;
	}
	if (tr->ngroups > (uint32_t)first_alt) {
		int sub = 0;
		char sub_paused = 1, sub_primed = 0;
		for (gi = first_alt; gi < tr->ngroups; gi++) {
			sub |= test_group(L, &tg[gi], tr->ginst + gi, &es);
			sub_paused &= es.is_paused;
			sub_primed |= es.is_primed;
			if (es.measured_value.type != RC_VALUE_TYPE_NONE) {
				if (measured_value.type == RC_VALUE_TYPE_NONE ||
				    rc_typed_value_compare(&es.measured_value, &measured_value, RC_OPERATOR_GT)) {
					memcpy(&measured_value, &es.measured_value, sizeof(measured_value));
					measured_from_hits = es.measured_from_hits;
				}
			}
		}
		ret &= sub;
		is_primed &= sub_primed;
		is_paused |= sub_paused;
	}
	if (is_paused) {
	} else if (measured_value.type == RC_VALUE_TYPE_NONE) {
	} else {
		rc_typed_value_convert(&measured_value, RC_VALUE_TYPE_UNSIGNED);
		ts->measured = measured_value.value.u32;
	}
	if (es.was_reset) {
		if (measured_from_hits) {
			ts->measured = 0;
		} else if (is_paused && ts->measured) {
			if ((tr->flags & TR_CORE) && group_paused(L, tr->ginst) && measured_from_hitcount(L, &tg[0], ts->measured)) {
				ts->measured = 0;
			} else {
				for (gi = first_alt; gi < tr->ngroups; gi++) {
					if (group_paused(L, tr->ginst + gi) && measured_from_hitcount(L, &tg[gi], ts->measured)) {
						ts->measured = 0;
						break;
					}
				}
			}
		}
		reset_hitcounts(L, tr);
		if (ts->has_hits) {
			ts->has_hits = 0;
			if (ts->state == RC_TRIGGER_STATE_PRIMED)
				ts->state = RC_TRIGGER_STATE_ACTIVE;
			return RC_TRIGGER_STATE_RESET;
		}
		es.has_hits = 0;
		is_primed = 0;
	} else if (ret) {
		if (ts->state == RC_TRIGGER_STATE_WAITING) {
			// rc_reset_trigger()
			reset_hitcounts(L, tr);
			ts->state = RC_TRIGGER_STATE_WAITING;
			if (tr->measured_target)
				ts->measured = RC_MEASURED_UNKNOWN;
			ts->has_hits = 0;
			return RC_TRIGGER_STATE_WAITING;
		}
		ts->state = RC_TRIGGER_STATE_TRIGGERED;
		return RC_TRIGGER_STATE_TRIGGERED;
	}
	ts->has_hits = es.has_hits;
	if (is_paused)
		ts->state = RC_TRIGGER_STATE_PAUSED;
	else if (is_primed)
		ts->state = RC_TRIGGER_STATE_PRIMED;
	else
		ts->state = RC_TRIGGER_STATE_ACTIVE;
	if (es.was_cond_reset)
		return RC_TRIGGER_STATE_RESET;
	return ts->state;
}

// runtime.c's rc_runtime_do_frame(), the achievements' part
void lean_do_frame(LEAN *L, rc_peek_t peek, void *peek_ud, lean_event_t ev, void *ev_ud)
{
	int i;
	update_nodes(L, peek, peek_ud);
	for (i = (int)L->ntrig - 1; i >= 0; i--) {
		int old_state = L->ts[i].state, new_state = evaluate_trigger(L, i);
		if (new_state == RC_TRIGGER_STATE_RESET)
			new_state = L->ts[i].state;
		if (new_state != old_state && new_state == RC_TRIGGER_STATE_TRIGGERED && ev)
			ev(ev_ud, ((const TRIG*)area_at(&L->trig, L->toff[i]))->id, LEAN_EV_TRIGGERED);
	}
}

/******************************************************************************/

int lean_trigger_count(const LEAN *L) { return (int)L->ntrig; }
uint32_t lean_trigger_id(const LEAN *L, int i) { return ((const TRIG*)area_at(&L->trig, L->toff[i]))->id; }
int lean_trigger_state(const LEAN *L, int i) { return L->ts[i].state; }
uint32_t lean_trigger_measured(const LEAN *L, int i) { return L->ts[i].measured; }
const LEAN_STATS *lean_stats(const LEAN *L) { return &L->st; }
int lean_read_count(const LEAN *L) { return (int)L->plain.n; }
void lean_read(const LEAN *L, int i, uint32_t *address, int *size)
{
	const PLAIN *p = (const PLAIN*)area_at(&L->plain, (uint32_t)i);
	*address = PL_ADDR(p->hdr);
	*size = (int)PL_SIZE(p->hdr);
}

/*
 * The MCU's achievements module (SAROO-custom, devdocs/12-achievements.md): /SAROO/mcura.bin, a
 * program of its own the App loads into D2 SRAM2 at SSCMD_LOADDISC (Saturn/ra_app.c, ra.h).
 *
 * load(): the launch line the menu wrote to /SAROO/playtime.txt says who's playing and which
 * game; the game's set, /SAROO/ra/<game>.txt (tools/ratool), gives each achievement's RA
 * condition string, and the user's /SAROO/achievements.txt (or /SAROO/users/<id>/) which are
 * unlocked already. The rest go into rcheevos (rcheevos/, v12.5.0, MIT: the same code every RA
 * emulator runs), whose memory references then make the watch list the Saturn's hook reads
 * each frame (RA_WATCH; Firm_Saturn/ra_hook.h): a 32-bit word of work RAM per plain reference,
 * and for a pointer chain the chain itself (a base read, arithmetic, an indirect read), which
 * the hook evaluates exactly as rcheevos would, address arithmetic included.
 *
 * work(), from main_task's loop (video.c): the hook's change log (RA_LOG) replayed a frame at
 * a time: each record puts a value into a shadow of the watched memory (a hash map of words,
 * the indirect reads' values stored at the addresses they came from), and each frame's end
 * record runs rc_runtime_do_frame() with a peek that reads the shadow. A late poll loses
 * nothing: the frames queue in the log; a ring overrun drops what it overwrote, and the hook's
 * refresh entries fill the shadow again within seconds. An unlock appends a line to the
 * user's file (under the App's file-system lock), blinks the LED and plays the jingle:
 * /SAROO/ra/unlock.pcm (16-bit stereo 44.1 kHz) through the CD-audio ring, fed a sector at a
 * time while no track plays, or summed into the track's sectors as disk_task queues them,
 * the music halved under it (the status block counts the sectors each way).
 *
 * Two builds (since 2026-10-30, devdocs/15 phase 4). The PC's (RA_COMPILER: tools/rachk's
 * leanc.exe, and the check's e2e.exe and pcrun.exe) parses a set with rcheevos (its malloc goes
 * to this module's heap, its strtoul to ra_strtoul(); the heap is then the arena, MCU-only
 * SDRAM on the MCU, with room for any set whole), makes the hook's watch list, holds it to the
 * hook's time budget, compiles the achievements with lean_compile() (lean.c) into a tenth of the
 * room, and packs the lot as the card's /SAROO/ra/<game>.lean. The MCU's build has none of that:
 * load() reads the blob into the on-chip heap (lean_load() lays it out as the compiler did) and
 * each frame runs lean_do_frame(), a port of rcheevos's own evaluation; rcheevos isn't on the
 * MCU. The PC build loads its own blob back the same way, so the check covers the loader.
 * Everything the App provides comes through RA_API.
 */

#include "main.h"
#include "ra.h"
#include "lean.h"
#include "rc_runtime.h"
#include "rc_internal.h"
#include <string.h>
#include <stddef.h>
#include <setjmp.h>

static const RA_API *A;

/******************************************************************************/
// The heap
//
// A first-fit list of free blocks in address order, merged as they're freed; each block has an
// 8-byte header (its size, the header included) and is 8-aligned. rcheevos frees as it goes:
// each achievement's parse leaves scratch behind (the preparse's memrefs and buffer chunks),
// about half of what a set took with the bump allocator this was until 2026-10-29.
//
// Four pieces of on-chip RAM, in address order (since 2026-10-29; the module's own part alone
// before): DTCM's top, above the App's data (dtcm_top()); SRAM1's end, after the App's CD-audio
// ring (uart4.c's log at 0x30000000-0x30001000, cdda_i2s.c's ring 0x30002000-0x30014600); what's
// left of SRAM2/3 after this program; D3's SRAM4, all 64 KB. Nothing else uses the first, second
// and last: the App's link map has its code in ITCM and its data in DTCM below its start-up
// stack, the video player is in AXI SRAM, and the SD card's DMA writes only AXI SRAM and SDRAM
// (sd_read_sector() copies into anything else from its own buffer). They're not contiguous, so
// no block spans two (the merge only joins free blocks that touch).

extern char Image$$RA$$ZI$$Base[], Image$$RA$$ZI$$Limit[];

typedef struct BLK {
	u32 size;                          // the block's bytes, its header included
	struct BLK *next;                  // a free block's: the next free one, by address
}BLK;
#define BLK_HDR  8

static char *heap_lo, *heap_hi;        // this program's part
static char *heap_x[3][2] = {          // the other three: DTCM's top (ra_init()), SRAM1's end,
	{0, 0},                                          // SRAM4 (the PC check points them at
	{(char*)0x30014600, (char*)0x30020000},          // buffers of its own)
	{(char*)0x38000000, (char*)0x38010000},
};
static BLK *free_list;                 // the on-chip pieces
static u32 heap_used, heap_peak;
// The arena (since 2026-10-30): rcheevos's heap while a set loads, in MCU-only SDRAM, with room
// for any set whole (5 MB; Ogre Battle parses into 2.5 MB). blk_alloc() takes from it while
// in_arena is set (the load), and gives a block back to whichever list it came from. The on-chip
// pieces then hold only the compact form (lean_compile() allocates through lean_cb()).
static char *arena_lo = (char*)RA_ARENA_MCU, *arena_hi = (char*)RA_ARENA_END;
static BLK *arena_list;
static int in_arena;
static u32 arena_used, arena_peak;
static LEAN *lean;                     // the compact form of the set, evaluated each frame; NULL: rcheevos is (ra/nolean)
static int use_lean;

#ifdef RA_COMPILER
// The pool index (since 2026-10-30, the afternoon): rcheevos looks every operand up in the
// runtime's pool of memory references, scanning it whole, twice (memref.c's rc_alloc_memref()
// and rc_alloc_modified_memref()). In on-chip RAM that was nothing; from the arena, every entry
// a bus access, Dragon Force's load took tens of seconds and Ogre Battle's minutes (the first
// hardware run of the engine, 2026-10-30 12:30: a black screen where the Sega logo should be).
// So while a set loads the module keeps a hash of the pool at the scratch area's start (the
// compile's scratch overwrites it after the parse, when it's done with) and rcheevos asks it
// first, through the hooks SAROO added to memref.c; the preparse's own temporary list isn't
// indexed and is scanned as before (it holds one achievement's new entries). A plain read hashes
// by address and size; an expression by its size, operator and its two operands, a parent that
// is an expression by its pointer (in the preparse a new chain's parents are temporaries, so a
// chain already in the pool is found only as far as it exists there; the rest become
// temporaries, as rcheevos would have made them anyway, and the real parse finds them all). The
// index full (no set comes near) switches itself off: rcheevos scans.
static rc_runtime_t runtime;           // (defined with the rest of the state below)
#define IX_PLAIN_SLOTS  4096
#define IX_MOD_SLOTS    32768
#define IX_PLAIN        ((rc_memref_t* volatile*)RA_SCRATCH_MCU)
#define IX_MOD          ((rc_modified_memref_t* volatile*)(RA_SCRATCH_MCU + IX_PLAIN_SLOTS*4))
static int ix_on, ix_plain_n, ix_mod_n;

static u32 ix_mix(u32 h, u32 v)
{
	h = (h ^ v) * 0x9e3779b1u;
	return h ^ (h >> 15);
}

// an operand's hash: over exactly what rc_operands_are_equal() compares (and nothing more: an
// AddSource of a delta makes an operand with type ADDRESS whose memref_access_type stays DELTA,
// equal to a plain one; a hash that saw the difference missed pool entries, so the real parse
// made more than the preparse had reserved room for, 2026-10-30)
static u32 ix_operand(u32 h, const rc_operand_t *op)
{
	const u32 *w = (const u32*)&op->value;

	h = ix_mix(h, op->type);
	switch(op->type){
	case RC_OPERAND_CONST:
		return ix_mix(h, op->value.num);
	case RC_OPERAND_FP:
		return ix_mix(ix_mix(h, w[0]), w[1]);
	case RC_OPERAND_RECALL:
		h = ix_mix(h, op->memref_access_type);
		if(op->memref_access_type==RC_OPERAND_CONST)
			return ix_mix(h, op->value.num);
		if(op->memref_access_type==RC_OPERAND_FP)
			return ix_mix(ix_mix(h, w[0]), w[1]);
		if(op->value.memref==NULL)
			return h;
		break;
	default:
		break;
	}
	h = ix_mix(h, op->size);
	if(op->value.memref->value.memref_type==RC_MEMREF_TYPE_MEMREF)
		return ix_mix(ix_mix(h, op->value.memref->address), op->value.memref->value.size);
	return ix_mix(h, (u32)op->value.memref);
}

static rc_memref_t *ix_find_plain(const void *pool, uint32_t address, uint8_t size, int *indexed)
{
	u32 h;
	int i;

	*indexed = (ix_on && pool==runtime.memrefs);
	if(!*indexed)
		return NULL;
	h = ix_mix(ix_mix(0x811c9dc5u, address), size);
	for(i=0; i<IX_PLAIN_SLOTS; i++){
		rc_memref_t *m = IX_PLAIN[(h+i) & (IX_PLAIN_SLOTS-1)];
		if(m==NULL)
			return NULL;
		if(m->address==address && m->value.size==size)
			return m;
	}
	return NULL;
}

static void ix_add_plain(const void *pool, rc_memref_t *m)
{
	u32 h;
	int i;

	if(!ix_on || pool!=runtime.memrefs)
		return;
	if(ix_plain_n>=IX_PLAIN_SLOTS/2){
		ix_on = 0;
		return;
	}
	h = ix_mix(ix_mix(0x811c9dc5u, m->address), m->value.size);
	for(i=0; i<IX_PLAIN_SLOTS; i++){
		int s = (h+i) & (IX_PLAIN_SLOTS-1);
		if(IX_PLAIN[s]==NULL){
			IX_PLAIN[s] = m;
			ix_plain_n += 1;
			return;
		}
	}
}

static u32 ix_mod_hash(uint8_t size, const rc_operand_t *parent, uint8_t modifier_type, const rc_operand_t *modifier)
{
	u32 h = ix_mix(0x811c9dc5u, size | (modifier_type<<8));
	h = ix_operand(h, parent);
	return ix_operand(h, modifier);
}

static rc_modified_memref_t *ix_find_mod(const void *pool, uint8_t size, const rc_operand_t *parent, uint8_t modifier_type,
                                         const rc_operand_t *modifier, int *indexed)
{
	u32 h;
	int i;

	*indexed = (ix_on && pool==runtime.memrefs);
	if(!*indexed)
		return NULL;
	h = ix_mod_hash(size, parent, modifier_type, modifier);
	for(i=0; i<IX_MOD_SLOTS; i++){
		rc_modified_memref_t *m = IX_MOD[(h+i) & (IX_MOD_SLOTS-1)];
		if(m==NULL)
			return NULL;
		if(m->memref.value.size==size && m->modifier_type==modifier_type &&
		   rc_operands_are_equal(&m->parent, parent) && rc_operands_are_equal(&m->modifier, modifier))
			return m;
	}
	return NULL;
}

static void ix_add_mod(const void *pool, rc_modified_memref_t *m)
{
	u32 h;
	int i;

	if(!ix_on || pool!=runtime.memrefs)
		return;
	if(ix_mod_n>=IX_MOD_SLOTS/2){
		ix_on = 0;
		return;
	}
	h = ix_mod_hash(m->memref.value.size, &m->parent, m->modifier_type, &m->modifier);
	for(i=0; i<IX_MOD_SLOTS; i++){
		int s = (h+i) & (IX_MOD_SLOTS-1);
		if(IX_MOD[s]==NULL){
			IX_MOD[s] = m;
			ix_mod_n += 1;
			return;
		}
	}
}

// the index made again from the pool's lists (after an activation was undone)
static void ix_rebuild(void)
{
	rc_memref_list_t *ml;
	rc_modified_memref_list_t *mml;
	int i;

	if(!ix_on)
		return;
	for(i=0; i<IX_PLAIN_SLOTS; i++)
		IX_PLAIN[i] = NULL;
	for(i=0; i<IX_MOD_SLOTS; i++)
		IX_MOD[i] = NULL;
	ix_plain_n = ix_mod_n = 0;
	for(ml=&runtime.memrefs->memrefs; ml; ml=ml->next)
		for(i=0; i<ml->count; i++)
			ix_add_plain(runtime.memrefs, &ml->items[i]);
	for(mml=&runtime.memrefs->modified_memrefs; mml; mml=mml->next)
		for(i=0; i<mml->count; i++)
			ix_add_mod(runtime.memrefs, &mml->items[i]);
}

static void ix_start(void)
{
	ix_on = 1;
	ix_rebuild();                                          // (the tables cleared; the pool is empty)
	rc_memref_lookup = ix_find_plain;
	rc_memref_added = ix_add_plain;
	rc_modified_memref_lookup = ix_find_mod;
	rc_modified_memref_added = ix_add_mod;
}

static void ix_stop(void)
{
	ix_on = 0;
	rc_memref_lookup = NULL;
	rc_memref_added = NULL;
	rc_modified_memref_lookup = NULL;
	rc_modified_memref_added = NULL;
}
#endif /* RA_COMPILER */

// DTCM above the App's data: the App's start-up stack (its vector table's first word, the
// initial SP) is the last thing the App's linker puts in DTCM (ssmaster.map: 0x20017340 on
// 2026-10-29, 35 KB below DTCM's end); interrupts run on that stack, growing down, and the
// threads' stacks are in RTX's pool below it. An App whose data ended elsewhere would get
// nothing here (checked again for every App build: devdocs/12).
#define DTCM_END  0x20020000

static void dtcm_top(void)
{
	u32 vtor = *(volatile u32*)0xE000ED08;             // SCB->VTOR: the App's vector table
	u32 sp = *(volatile u32*)vtor;

	heap_x[0][0] = heap_x[0][1] = NULL;
	if(sp>=0x20000000 && sp+4096<=DTCM_END && (sp & 7)==0){
		heap_x[0][0] = (char*)(sp + 64);
		heap_x[0][1] = (char*)DTCM_END;
	}
}

static void heap_reset_onchip(void)
{
	char *lo[4] = {heap_x[0][0], heap_x[1][0], heap_lo, heap_x[2][0]};
	char *hi[4] = {heap_x[0][1], heap_x[1][1], heap_hi, heap_x[2][1]};
	BLK **pp = &free_list;
	int i;

	for(i=0; i<4; i++){
		if(hi[i]-lo[i] < 64)
			continue;
		*pp = (BLK*)lo[i];
		(*pp)->size = hi[i] - lo[i];
		pp = &(*pp)->next;
	}
	*pp = NULL;
	heap_used = heap_peak = 0;
}

static void heap_reset(void)
{
	heap_reset_onchip();
#ifdef RA_COMPILER
	arena_list = (BLK*)arena_lo;
	arena_list->size = arena_hi - arena_lo;
	arena_list->next = NULL;
#endif
	arena_used = arena_peak = 0;
	in_arena = 0;
}

static int in_arena_block(const void *p)
{
	return (const char*)p>=arena_lo && (const char*)p<arena_hi;
}

static int best_fit;                   // blk_alloc() takes the smallest block that fits (the compact form's pieces)

static void *blk_alloc(size_t n)
{
	BLK **pp, *b;
	u32 need;

	if(n>=0x100000)
		return NULL;
	need = ((n+7) & ~7u) + BLK_HDR;
	for(pp=(in_arena)? &arena_list : &free_list; (b=*pp)!=NULL && b->size<need; pp=&b->next)
		;
	if(b!=NULL && best_fit){
		BLK **qq, *q;
		for(qq=&b->next; (q=*qq)!=NULL; qq=&q->next)
			if(q->size>=need && q->size<(*pp)->size)
				pp = qq;
		b = *pp;
	}
	if(b==NULL)
		return NULL;
	if(b->size-need>=2*BLK_HDR){                              // the front is used, the rest stays free
		BLK *r = (BLK*)((char*)b + need);
		r->size = b->size - need;
		r->next = b->next;
		*pp = r;
		b->size = need;
	}else{
		*pp = b->next;
	}
	if(in_arena){
		arena_used += b->size;
		if(arena_used>arena_peak)
			arena_peak = arena_used;
	}else{
		heap_used += b->size;
		if(heap_used>heap_peak)
			heap_peak = heap_used;
	}
	return (char*)b + BLK_HDR;
}

static void blk_free(void *p)
{
	BLK *b = (BLK*)((char*)p - BLK_HDR), **pp, *prev = NULL, *cur;
	int ar = in_arena_block(b);

	if(ar)
		arena_used -= b->size;
	else
		heap_used -= b->size;
	for(pp=(ar)? &arena_list : &free_list; (cur=*pp)!=NULL && cur<b; pp=&cur->next)
		prev = cur;
	b->next = cur;
	*pp = b;
	if(cur && (char*)b+b->size==(char*)cur){                  // merged with the next free block
		b->size += cur->size;
		b->next = cur->next;
	}
	if(prev && (char*)prev+prev->size==(char*)b){             // and with the one before
		prev->size += b->size;
		prev->next = b->next;
	}
}

#ifdef RA_COMPILER
// An achievement's activation is all or nothing. rcheevos doesn't check every allocation (a
// memref list's items, alloc.c; the preparse's memrefs, memref.c; the triggers array, runtime.c),
// and a NULL it didn't check gets written through: at address 0 here, ITCM, the App's code. So
// while activate() runs one, every block it gets is kept on a list (through the header's next,
// unused while a block is in use), and a failed allocation jumps back to it (longjmp; rcheevos
// keeps no state of its own), which frees them and puts the runtime's memref lists back as they
// were (2026-10-29: until then a set too big for the heap could do that).
static jmp_buf act_jmp;
static int act_on;
static BLK *act_blocks;

void *ra_malloc(size_t n)
{
	void *p = blk_alloc(n);

	if(act_on){
		BLK *b;
		if(p==NULL)
			longjmp(act_jmp, 1);
		b = (BLK*)((char*)p - BLK_HDR);
		b->next = act_blocks;
		act_blocks = b;
	}
	return p;
}

void ra_free(void *p)
{
	BLK *b, **pp;

	if(p==NULL)
		return;
	b = (BLK*)((char*)p - BLK_HDR);
	for(pp=&act_blocks; act_on && *pp; pp=&(*pp)->next){
		if(*pp==b){
			*pp = b->next;
			break;
		}
	}
	blk_free(p);
}

void *ra_calloc(size_t a, size_t b)
{
	void *p = ra_malloc(a*b);

	if(p)
		memset(p, 0, a*b);
	return p;
}

#endif /* RA_COMPILER */

// lean_compile()'s and lean_load()'s allocator: the on-chip pieces, whatever the load is doing, each in the
// smallest hole that takes it (the four blocks are of odd sizes; first fit left Ogre Battle's
// 208 KB short of the 220 KB there)
static void *lean_cb(void *ud, size_t n)
{
	int a = in_arena;
	void *p;

	(void)ud;
	in_arena = 0;
	best_fit = 1;
	p = blk_alloc(n);
	best_fit = 0;
	in_arena = a;
	return p;
}

#ifdef RA_COMPILER

void *ra_realloc(void *p, size_t n)
{
	void *q;
	u32 old;

	if(p==NULL)
		return ra_malloc(n);
	q = ra_malloc(n);
	if(q==NULL)
		return NULL;
	old = ((BLK*)((char*)p - BLK_HDR))->size - BLK_HDR;
	memcpy(q, p, (old<n)? old : n);
	ra_free(p);
	return q;
}


// rcheevos's strtoul (every address and number in a condition string goes through it), the
// module's own rather than microlib's: bases 10 and 16, and 0 for either by a 0x prefix, as
// rcheevos calls it. *end gets where the digits stopped (s itself when there were none).
unsigned long ra_strtoul(const char *s, char **end, int base)
{
	const char *p = s, *digits;
	unsigned long v = 0;
	int neg = 0;

	while(*p==' ' || *p=='\t')
		p++;
	if(*p=='+' || *p=='-')
		neg = (*p++=='-');
	if((base==0 || base==16) && p[0]=='0' && (p[1]=='x' || p[1]=='X') &&
			((p[2]>='0' && p[2]<='9') || (p[2]>='a' && p[2]<='f') || (p[2]>='A' && p[2]<='F'))){
		p += 2;                                            // (a 0x with no digit after it: the 0 counts, as libc)
		base = 16;
	}
	if(base==0)
		base = 10;
	digits = p;
	while(1){
		int d;
		if(*p>='0' && *p<='9')
			d = *p-'0';
		else if(*p>='a' && *p<='f')
			d = *p-'a'+10;
		else if(*p>='A' && *p<='F')
			d = *p-'A'+10;
		else
			break;
		if(d>=base)
			break;
		v = v*base + d;
		p++;
	}
	if(end)
		*end = (char*)((p==digits)? s : p);
	return (neg)? (unsigned long)(-(long)v) : v;
}

#endif /* RA_COMPILER */

/******************************************************************************/
// State

#define LINE_MAX     4096              // a set line read in place; a longer one (316 of the card's) is read
                                       // again into the heap (rd_again()). 12,288 until 2026-10-29: 8 KB
                                       // the heap lacked, and longer lines skipped (6 KB measured worse:
                                       // the heap's 2 KB counted for more than fewer lines read twice)
#define UNLOCK_MAX   512               // unlocks of one game remembered
#define ACH_TAB_MAX  512               // a set's achievements: their ids and points kept
#define NAME_MAX     224               // as the menu's key (GSTAT_KEY_MAX 222): 96 until 2026-10-29
                                       // missed Mickey & Donald's 112-byte name
#define SH_SLOTS     2048              // the shadow's words (open addressing; up to ~1500)
#define PENDING_MAX  32

static char line[LINE_MAX];
static char user_id[16], game_name[NAME_MAX], unlock_path[64], set_path[NAME_MAX+16];
static u32 unlocked[UNLOCK_MAX];
static int unlocked_n;
static u32 tab_id[ACH_TAB_MAX];        // the set's achievements: id and points, for the unlock
static u16 tab_pts[ACH_TAB_MAX];       // line's 4th field (the menu sums it; devdocs/14, 2026-10-27)
static int tab_n;
#define ORDER_MAX    1024              // a set's locked achievements, in the load's order (load_set())
#define ORDER        ((volatile u32*)RA_ORDER_MCU)
static int order_n;
static int ach_total, ach_active;      // the set's achievements; the ones watched
static int ach_slow;                   // not watched: the hook's time budget (ra_load(), 2026-10-30)
#define HOOK_US_WORD   25              // the hook's cost of a plain word a frame, in tenths of a microsecond (the MCU's print)
#define HOOK_US_RUN    40              // ... of a run of adjacent words (its stream and hash reads) and
#define RUNLEN         32              // the hook's longest run of adjacent words (ra_runs.h RR_LEN)
#define HOOK_US_ENTRY  67              // ... of an entry (a pointer read, a sum's term): 6.7 µs measured (the Y page,
                                       //     2026-10-30: Dragon Force's 12 entries 0.30 ms, Panzer Dragoon Saga's 60 0.62)
#define HOOK_US_RUNW   7               // ... of each word in it (the hash and an uncached read). Fitted to the Y page's
                                       //     words' sections of 2026-10-30: Dragon Force 318 words in 136 runs 0.81 ms
                                       //     (counts 0.77), Shining Force III 326 in 272 1.08 (1.32), Panzer Dragoon
                                       //     Saga 183 in 30 0.24 (0.25): a run 3.1-4.3 µs by them, the count errs high
#define HOOK_US_SPANW  15              // ... of a word of a RUN entry's span (Dragon Force's 400 bytes 0.15 ms)
#define HOOK_BUDGET    13800           // the list's budget by that count, 1.38 ms, 1.6 with the frame's fixed 0.22:
                                       // under the 1.9 ms of hook a frame Dragon Force's movie ran with (the spin
                                       // test of 2026-10-29; 2.5 froze it). Its list with its run counts 1.05 and
                                       // measured 1.31 (2026-10-30 16:00); the 212-entry list that froze it, ~2.4
static int hook_cost(void);
#ifdef RA_COMPILER
static int hook_budget = HOOK_BUDGET;  // (leanc, e2e: RA_BUDGET in the environment, for a measurement's list)
#endif
#ifdef RA_COMPILER
static u32 drop_ids[64], slow_ids[64], full_ids[64];   // not watched, by id: the hook can't serve, the budget,
static int drop_n, slow_n, full_n;                     // no room (leanc's report, devdocs/16)
#endif
static int ach_full, ach_dropped;      // not watched: no room in the heap; or none in the watch list,
                                       // or a pointer chain the hook can't evaluate (build_watch)
static int first_err;                  // the first rejection's rc error (0: none), for the status block
static int locks_dropped;              // pause locks taken out of the condition strings (drop_locks())
static int bits_folded;                // conditions saved by folding bit sums into bit counts (fold_bits())
static int loaded;                     // a set is being watched
static u32 load_tick;                  // the game loaded (A->ticks())

#ifdef RA_COMPILER
static rc_runtime_t runtime;
#endif

typedef struct {
	u32 a, c;
	u8  kind, size, op;
	u8  prev;                          // an INDIRECT_PREV reads through it: its value the frame before kept
}ENTRY;
static ENTRY ent[RA_WATCH_MAX];
static int ent_n;
static u32 val[RA_WATCH_MAX];          // each entry's value as last logged
static u32 PR[RA_WATCH_MAX];           // ... before its last change (the hook's RE_PRIOR; an INDIRECT_PRIOR reads through it)
static int word_n;                     // the plain words, listed in SDRAM (WORDS)
#ifndef RA_COMPILER
static int hook_cost(void)             // the MCU's print only (the PC's count, in the compiler's part, decides the list)
{
	return word_n*HOOK_US_WORD + ent_n*HOOK_US_ENTRY;
}
#endif
#define WORDS  ((volatile u32*)RA_WORDS_MCU)
#define PV     ((volatile u32*)(RA_WORDS_MCU+0x4000))    // entries' values the frame before (the module's:
                                                          // the hook's own are at +0x3000)

static u32 sh_key[SH_SLOTS];           // the word's RA address + 1 (0: empty)
static u32 sh_val[SH_SLOTS];           // the word's bytes in RA's order, the one at the address
                                       // first: RA sees each 16-bit word's bytes swapped (ra_hook.h),
                                       // so a real word b0 b1 b2 b3 is kept as b1 b0 b3 b2
static int sh_count;

static u32 read_pos;                   // log records consumed
static int skipping;                   // after an overrun: to the next frame's end
static u32 frames_done, overruns;

static u32 pending[PENDING_MAX];       // unlocks to write
static int pending_n;

static u8 *jingle = (u8*)RA_JINGLE_MCU;
static u32 jingle_len, jingle_pos;
static volatile int jingle_on;
static volatile u32 jingle_mixed, jingle_alone;   // its sectors: summed into the game's track, queued alone
static u32 jingle_peak;                           // the loudest sample as loaded (0: the file read as silence)
static int jingle_test;                           // /SAROO/ra/jingle_test on the card: it plays JINGLE_TEST_AT after load
static int test_nohook;                           // ra/nohook on the card: the hook kept out (RA_FLAG_OFF; ra_load())
static u32 play_t0;                               // ticks: the current track began feeding
static int was_playing, boost_on;                 // boost: the hook holds the SCSP's CD level up (RA_STAT +BC)
static u32 boost_end;
#define TICK_HZ        100                    // A->ticks(): RTX's tick (OS_TICK_FREQ), 10 ms
#define JINGLE_SETTLE  (1*TICK_HZ)            // a track plays this long before the jingle is summed into it
#define JINGLE_TEST_AT (20*TICK_HZ)           // the test jingle: this long after the game loaded
#define BOOST_TAIL     (1*TICK_HZ)            // the level stays up this long after the jingle's last sector queued
static u8 sector[2352] __attribute__((aligned(4)));
static u32 unlocks_done;

#define STAT  ((volatile u32*)RA_STAT_MCU)       // the status block (ra_hook.h)

static void stat_counters(void)
{
	STAT[6] = frames_done;
	STAT[7] = overruns;
	STAT[8] = unlocks_done;
	STAT[9] = read_pos;
	STAT[0xb0/4] = jingle_mixed;
	STAT[0xb4/4] = jingle_alone;
	STAT[0xb8/4] = jingle_peak;
}

static void stat_load(int result)
{
	volatile u8 *s = (volatile u8*)RA_STAT_MCU;
	int i;

	STAT[1] = (u32)result;
	STAT[2] = ach_total;
	STAT[3] = ach_active;
	STAT[4] = unlocked_n;
	STAT[5] = word_n + ent_n;
	stat_counters();
	STAT[10] = jingle_len;
	STAT[11] = (lean)? lean_stats(lean)->bytes/1024 : heap_used/1024;   // the compact form's KB (rcheevos's with ra/nolean)
	STAT[0x68/4] = (u32)first_err;
	for(i=0; i<32; i++)
		s[0x30+i] = (i<31)? game_name[i] : 0;
	for(i=0; i<16; i++)
		s[0x50+i] = (i<15)? user_id[i] : 0;
	STAT[0] = RA_STAT_MAGIC;
}

/******************************************************************************/
// Small things

static int slen(const char *s)
{
	int n = 0;

	while(s[n])
		n++;
	return n;
}

static void scopy(char *dst, const char *src, int max)
{
	int i;

	for(i=0; i<max-1 && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
}

static int streq(const char *a, const char *b)
{
	while(*a && *a==*b){
		a++;
		b++;
	}
	return *a==*b;
}

// decimal digits of v before `end`; returns where they start
static char *utoa_end(u32 v, char *end)
{
	*end = 0;
	do{
		*--end = '0' + v%10;
		v /= 10;
	}while(v);
	return end;
}

static u32 atou(const char *s)
{
	u32 v = 0;

	while(*s>='0' && *s<='9')
		v = v*10 + (*s++ - '0');
	return v;
}

// line into n fields at the tabs (the tabs become 0s); how many
static int split(char *s, char **f, int n)
{
	int nf = 1;

	f[0] = s;
	while(nf<n){
		char *t = f[nf-1];
		while(*t && *t!='\t')
			t++;
		if(*t==0)
			break;
		*t = 0;
		f[nf++] = t+1;
	}
	return nf;
}

/******************************************************************************/
// A buffered line reader

static struct {
	FIL fp;
	u8 buf[512];
	int pos, len, eof, open;
	u32 base;                          // the file offset of buf[0]
	u32 line_at, line_raw;             // the last line's offset and bytes (its CRs included)
}rd;

static int rd_open(const char *path)
{
	if(A->f_open(&rd.fp, path, FA_READ)!=FR_OK)
		return -1;
	rd.pos = rd.len = rd.eof = 0;
	rd.base = 0;
	rd.open = 1;
	return 0;
}

static void rd_close(void)
{
	if(rd.open)
		A->f_close(&rd.fp);
	rd.open = 0;
}

static int rd_byte(void)
{
	if(rd.pos>=rd.len){
		UINT n = 0;
		if(rd.eof || A->f_read(&rd.fp, rd.buf, sizeof(rd.buf), &n)!=FR_OK || n==0){
			rd.eof = 1;
			return -1;
		}
		rd.base += rd.len;
		rd.len = n;
		rd.pos = 0;
	}
	return rd.buf[rd.pos++];
}

// The next line (no CR, no LF) into out; its length, -2 if it didn't fit (its start in out, the
// rest skipped: rd_again() reads it whole), -1 at the end.
static int rd_line(char *out, int max)
{
	int n = 0, c, over = 0;

	rd.line_at = rd.base + rd.pos;
	rd.line_raw = 0;
	while(1){
		c = rd_byte();
		if(c<0)
			break;
		if(c=='\n')
			break;
		rd.line_raw += 1;
		if(c=='\r')
			continue;
		if(n<max-1)
			out[n++] = c;
		else
			over = 1;
	}
	out[n] = 0;
	if(c<0 && n==0)
		return -1;
	return (over)? -2 : n;
}

#ifdef RA_COMPILER
// The line rd_line() found too long, read again whole into a heap block, 0-ended, its CRs taken
// out (rcheevos keeps nothing of the string: the caller frees it); the reader left where it was.
// NULL without the room.
static char *rd_again(void)
{
	char *b, *s, *d;
	UINT n = 0;
	int a = in_arena;

	// on-chip, whatever the load is doing: the arena is device memory to the MPU, where the
	// unaligned word copies of drop_locks()'s and fold_bits()'s memmove() fault (the first
	// hardware run of the engine with the index, 2026-10-30 13:30: NiGHTS, Dragon Force and
	// Hexen, the sets with long lines, a black screen before the BIOS; Astal and Sonic Jam fine).
	// The on-chip pieces are free while a set is parsed: the compact form comes after.
	in_arena = 0;
	b = blk_alloc(rd.line_raw+1);
	in_arena = a;
	if(b==NULL)
		return NULL;
	if(A->f_lseek(&rd.fp, rd.line_at)!=FR_OK || A->f_read(&rd.fp, b, rd.line_raw, &n)!=FR_OK || n!=rd.line_raw){
		blk_free(b);
		b = NULL;
	}
	A->f_lseek(&rd.fp, rd.base + rd.len);              // (where the buffered reads had got to)
	if(b){
		b[n] = 0;
		for(s=d=b; *s; s++)
			if(*s!='\r')
				*d++ = *s;
		*d = 0;
	}
	return b;
}
#endif /* RA_COMPILER */

// To the line at file offset at (load_set()'s second pass)
static void rd_seek(u32 at)
{
	A->f_lseek(&rd.fp, at);
	rd.base = at;
	rd.pos = rd.len = rd.eof = 0;
}

/******************************************************************************/
// The launch line, the set file, the unlock file

// /SAROO/playtime.txt, as the menu wrote it before SSCMD_LOADDISC: "00000\t00000\t00000\t<id>\t<key>"
// (or "...\t<key>", u0's). The user and the game's name (the key's folder, cut at " (Disc ").
static int parse_launch(void)
{
	char *p, *key, *tab, *s;
	int n, i;

	if(rd_open("/SAROO/playtime.txt"))
		return -1;
	n = rd_line(line, 300);
	rd_close();
	if(n<19 || line[5]!='\t' || line[11]!='\t' || line[17]!='\t')
		return -1;
	p = line+18;
	tab = NULL;
	for(s=p; *s; s++)
		if(*s=='\t')
			tab = s;
	if(tab){
		*tab = 0;
		scopy(user_id, p, sizeof(user_id));
		key = tab+1;
	}else{
		scopy(user_id, "u0", sizeof(user_id));
		key = p;
	}
	for(s=key; *s; s++)
		if(*s=='/')
			key = s+1;
	scopy(game_name, key, sizeof(game_name));
	for(i=0; game_name[i]; i++){
		if(game_name[i]==' ' && strncmp(game_name+i, " (Disc ", 7)==0){
			game_name[i] = 0;
			break;
		}
	}
	if(game_name[0]==0)
		return -1;
	return 0;
}


// The user's unlocks of this game: "<game>\t<id>\t<minutes>" lines (a 4th field, the points,
// since 2026-10-27; older lines have three).
static void read_unlocks(void)
{
	char *f[4];

	unlocked_n = 0;
	if(rd_open(unlock_path))
		return;
	while(1){
		int n = rd_line(line, 512);
		if(n==-1)
			break;
		if(n<=0 || line[0]=='#')
			continue;
		if(split(line, f, 3)>=2 && streq(f[0], game_name) && unlocked_n<UNLOCK_MAX)
			unlocked[unlocked_n++] = atou(f[1]);
	}
	rd_close();
}


static int is_unlocked(u32 id)
{
	int i;

	for(i=0; i<unlocked_n; i++)
		if(unlocked[i]==id)
			return 1;
	return 0;
}


// An achievement's points (the set's line), for the unlock line; 0 if the set didn't list it.
static u32 points_of(u32 id)
{
	int i;

	for(i=0; i<tab_n; i++)
		if(tab_id[i]==id)
			return tab_pts[i];
	return 0;
}


#ifdef RA_COMPILER
// One achievement into rcheevos, all or nothing (the heap's notes): rcheevos's result, or
// RC_OUT_OF_MEMORY with the heap and the runtime as they were before it. What an activation
// changes in the runtime's memref lists: the counts from the first list with room on (the ones
// before it are full; rcheevos fills the first with room), and lists added at the end.
#define SNAP_LISTS  16

static u32 snap_ml[SNAP_LISTS], snap_mml[SNAP_LISTS];

static int activate(u32 id, const char *memaddr)
{
	rc_memrefs_t *mr = runtime.memrefs;
	rc_memref_list_t *ml, *ml0;
	rc_modified_memref_list_t *mml, *mml0;
	int nml = 0, nmml = 0, i, r;

	// room for it in the triggers array, made here: rcheevos's realloc could move the array
	// during an activation that is then undone
	if(runtime.trigger_count==runtime.trigger_capacity){
		rc_runtime_trigger_t *t = blk_alloc((runtime.trigger_capacity+32) * sizeof(rc_runtime_trigger_t));
		if(t==NULL)
			return RC_OUT_OF_MEMORY;
		if(runtime.triggers){
			memcpy(t, runtime.triggers, runtime.trigger_count * sizeof(rc_runtime_trigger_t));
			blk_free(runtime.triggers);
		}
		runtime.triggers = t;
		runtime.trigger_capacity += 32;
	}
	for(ml=&mr->memrefs; ml->next && ml->count>=ml->capacity; ml=ml->next)
		;
	for(ml0=ml; ml; ml=ml->next){
		if(nml>=SNAP_LISTS)
			return RC_OUT_OF_MEMORY;
		snap_ml[nml++] = ml->count;
	}
	for(mml=&mr->modified_memrefs; mml->next && mml->count>=mml->capacity; mml=mml->next)
		;
	for(mml0=mml; mml; mml=mml->next){
		if(nmml>=SNAP_LISTS)
			return RC_OUT_OF_MEMORY;
		snap_mml[nmml++] = mml->count;
	}
	act_blocks = NULL;
	act_on = 1;
	if(setjmp(act_jmp)){
		act_on = 0;
		while(act_blocks){
			BLK *b = act_blocks;
			act_blocks = b->next;
			blk_free((char*)b + BLK_HDR);
		}
		// the lists as they were: their counts, and any list added since unlinked (freed above)
		for(i=0, ml=ml0; i<nml; i++, ml=ml->next){
			ml->count = snap_ml[i];
			if(i==nml-1)
				ml->next = NULL;
		}
		for(i=0, mml=mml0; i<nmml; i++, mml=mml->next){
			mml->count = snap_mml[i];
			if(i==nmml-1)
				mml->next = NULL;
		}
		ix_rebuild();                                      // (the index without what the lists lost)
		return RC_OUT_OF_MEMORY;
	}
	r = rc_runtime_activate_achievement(&runtime, id, memaddr, NULL, 0);
	act_on = 0;
	return r;
}


// A condition string's pause locks of LOCK_MIN or more AddHits conditions taken out (in place):
// "Z:<reset>_C:<c>_..._C:<c>_P:0=1.1.", any of the C: conditions true since the reset pausing
// the group. Dragon Force has one in each of its 223 achievements, checking for the game's debug
// mode (its Rich Presence: 0xH02804e=1, "Is messing around in debug mode", and 339 values of
// 72 it leaves; the reset at 0xH02de14=6, the title screen): 342 conditions, 94% of the set's,
// and ~170 of the watch list's words. Dropped at the user's word (2026-10-29: "who cares"), so
// its achievements don't pause in debug mode; no other set on the card has such a lock. One
// that is its group's only content becomes "1=1" (a group of a pause alone is true while it
// isn't paused: "No Rest For the Weary"'s core). How many went.
#define LOCK_MIN  64

static int cond_end(const char *s, int i)          // the condition at i ends at its '_', 'S' or 0
{                                                  // (an 'S' after "0x" is bit 6's size)
	while(s[i] && s[i]!='_' && !(s[i]=='S' && i>0 && s[i-1]!='x'))
		i++;
	return i;
}

static int drop_locks(char *s)
{
	int i = 0, n = 0, len = slen(s);

	while(s[i]){
		int start = i, e = cond_end(s, i), k = e, c = 0;
		if(s[i]=='Z' && s[i+1]==':'){
			while(s[k]=='_' && s[k+1]=='C' && s[k+2]==':'){
				k = cond_end(s, k+1);
				c += 1;
			}
			if(c>=LOCK_MIN && s[k]=='_' && strncmp(s+k+1, "P:0=1.1.", 8)==0 &&
					(s[k+9]=='_' || s[k+9]=='S' || s[k+9]==0)){
				int end = k+9, from, to;
				if(s[end]=='_'){
					from = start;                  // the lock and the '_' after it
					to = end+1;
				}else if(start>0 && s[start-1]=='_'){
					from = start-1;                // the '_' before it and the lock
					to = end;
				}else{
					from = start+3;                // the group's only content: "1=1" in its place
					to = end;
					s[start] = '1';
					s[start+1] = '=';
					s[start+2] = '1';
				}
				memmove(s+from, s+to, len-to+1);
				len -= to-from;
				n += 1;
				i = from;
				if(s[i]=='_' || s[i]=='S')
					i += 1;
				continue;
			}
		}
		i = e;
		if(s[i])
			i += 1;
	}
	return n;
}


// Sums of a byte's eight bits folded into its bit count, in place: eight AddSource or SubSource
// conditions side by side, [A|B]:[d]0x{M..T}<addr> (each bit once, in any order, with or
// without a comparison, which rcheevos ignores on A:/B: (condition.c)), not after an AddAddress
// (I:, which makes the next read pointer-relative), become one [A|B]:[d]0xK<addr>: the same
// sum, a delta's too. A prior (p) isn't folded: a bit's prior isn't its byte's. Panzer Dragoon
// Saga's collection achievements add hundreds of flags this way, and each A: term costs
// rcheevos a modified memref: 1,225 of its 6,716 conditions go, 451 KB of heap to 357
// (2026-10-29). 1,477 on the card in all (Albert Odyssey, Lunar, Shining Wisdom, Legend of
// Oasis, Shining the Holy Ark, Powerslave too). How many conditions went.

static int hexval(char c)
{
	return (c>='0' && c<='9')? c-'0' : (c>='a' && c<='f')? c-'a'+10 : (c>='A' && c<='F')? c-'A'+10 : -1;
}

// The condition s[i..e) as such a bit term: its flag ('A'/'B'), delta, address, bit (0-7); the
// address's hex digits at s[*hx..*hx+*hn). 0 if it isn't one.
static int bit_term(const char *s, int i, int e, char *flag, int *delta, u32 *addr, int *bit, int *hx, int *hn)
{
	int j = i+2, k;

	if((s[i]!='A' && s[i]!='B') || s[i+1]!=':')
		return 0;
	*flag = s[i];
	*delta = (s[j]=='d');
	j += *delta;
	if(s[j]!='0' || s[j+1]!='x' || s[j+2]<'M' || s[j+2]>'T')
		return 0;
	*bit = s[j+2]-'M';
	j += 3;
	*hx = j;
	*addr = 0;
	for(k=j; k<e && hexval(s[k])>=0; k++)
		*addr = (*addr<<4) | hexval(s[k]);
	*hn = k-j;
	if(*hn==0 || *hn>8)
		return 0;
	if(k==e)
		return 1;
	// a comparison and its operand: [dp]0x[ HXIL]<hex> or a number, to the condition's end
	if(s[k]=='=' || s[k]=='<' || s[k]=='>')
		k += 1 + (s[k+1]=='=' && s[k]!='=');
	else if(s[k]=='!' && s[k+1]=='=')
		k += 2;
	else
		return 0;
	if(s[k]=='d' || s[k]=='p')
		k += 1;
	if(s[k]=='0' && s[k+1]=='x'){
		k += 2;
		if(s[k]==' ' || s[k]=='H' || s[k]=='X' || s[k]=='I' || s[k]=='L')
			k += 1;
	}
	if(k>=e || hexval(s[k])<0)
		return 0;
	while(k<e && hexval(s[k])>=0)
		k += 1;
	return k==e;
}

static int fold_bits(char *s)
{
	int i = 0, n = 0, len = slen(s), after_i = 0;

	while(s[i]){
		int e = cond_end(s, i), hx, hn, d0, b0;
		char f0;
		u32 a0;
		if(!after_i && bit_term(s, i, e, &f0, &d0, &a0, &b0, &hx, &hn)){
			int k = e, t, mask = 1<<b0, d, b, x, xn;
			char f;
			u32 a;
			for(t=1; t<8 && s[k]=='_'; t++){
				int e2 = cond_end(s, k+1);
				if(!bit_term(s, k+1, e2, &f, &d, &a, &b, &x, &xn) || f!=f0 || d!=d0 || a!=a0 || (mask & (1<<b)))
					break;
				mask |= 1<<b;
				k = e2;
			}
			if(t==8 && mask==0xff){                          // s[i..k): the eight; one in their place
				int w = i;
				s[w++] = f0;
				s[w++] = ':';
				if(d0)
					s[w++] = 'd';
				s[w++] = '0';
				s[w++] = 'x';
				s[w++] = 'K';
				memmove(s+w, s+hx, hn);                     // (hx is past w: nothing is overwritten)
				w += hn;
				memmove(s+w, s+k, len-k+1);
				len -= k-w;
				n += 7;
				e = w;
			}
		}
		after_i = (s[i]=='I' && s[i+1]==':');
		i = e;
		if(s[i]=='S')
			after_i = 0;
		if(s[i])
			i += 1;
	}
	return n;
}


// The first pass's set line: "ach\t<id>\t<points>\t<type>\t<badge>\t<title>\t<description>\t
// <conditions>", the achievement counted and its points kept, and if it's locked, its line's
// offset at into ORDER with what it will cost: the length of the condition string rcheevos will
// parse (after drop_locks() and fold_bits(); rcheevos takes ~50 bytes of heap a condition). whole:
// 0 for the start of a line there was no room to read whole (its whole length counts).
static void set_index(char *l, int whole, u32 at)
{
	char *f[8];
	u32 id, len;

	if(l[0]!='a' || l[1]!='c' || l[2]!='h' || l[3]!='\t')
		return;
	if(split(l, f, 8)<((whole)? 8 : 3))
		return;
	ach_total += 1;
	id = atou(f[1]);
	if(tab_n<ACH_TAB_MAX){
		tab_id[tab_n] = id;
		tab_pts[tab_n++] = atou(f[2]);
	}
	if(is_unlocked(id))
		return;
	if(order_n>=ORDER_MAX){
		ach_full += 1;                                 // (no set on the card comes near)
		return;
	}
	if(whole){
		drop_locks(f[7]);
		fold_bits(f[7]);
		len = slen(f[7]);
	}else
		len = rd.line_raw;
	if(len>0x3fffff)
		len = 0x3fffff;
	ORDER[2*order_n] = (len<<10) | order_n;            // (the same length: the file's order)
	ORDER[2*order_n+1] = at;
	order_n += 1;
}


// The second pass's set line, a locked achievement's, activated in rcheevos. whole: 0 for the
// start of a line there was no room to read whole (the achievement counted as no room). *big:
// the heap block l is in (rd_again()), or NULL: freed here, *big NULL then, if the conditions fit
// in line[] once they're folded, so the block isn't taking room while rcheevos parses them
// (Panzer Dragoon Saga's "Know Your Roots": 12.8 KB read, 3.4 KB folded).
static void set_line(char *l, int whole, char **big)
{
	char *f[8];
	int r;

	if(l[0]!='a' || l[1]!='c' || l[2]!='h' || l[3]!='\t')
		return;
	if(split(l, f, 8)<((whole)? 8 : 3))
		return;
	u32 id = atou(f[1]);
	if(whole){
		int n;
		locks_dropped += drop_locks(f[7]);
		bits_folded += fold_bits(f[7]);
		n = slen(f[7]);
		if(big && *big && n<LINE_MAX){
			memmove(line, f[7], n+1);
			f[7] = line;
			blk_free(*big);
			*big = NULL;
		}
	}
	r = (whole)? activate(id, f[7]) : RC_OUT_OF_MEMORY;
	if(r==RC_OUT_OF_MEMORY){
		ach_full += 1;                             // the heap is full: later, smaller ones may still fit
		if(full_n<64)
			full_ids[full_n++] = id;
	}
	if(r!=RC_OK){
		if(r!=RC_OUT_OF_MEMORY || ach_full==1)
			A->printk("ra: achievement %d: %s\n", id, rc_error_str(r));
		if(first_err==0){
			volatile u8 *s = (volatile u8*)RA_STAT_MCU;
			const char *e = rc_error_str(r);
			int k;
			first_err = r;
			for(k=0; k<32; k++)
				s[0x6c+k] = (k<31 && e[k])? e[k] : 0;
			for(k=0; k<32; k++)
				s[0x8c+k] = (k<31 && whole && f[7][k])? f[7][k] : 0;
		}
		return;
	}
	ach_active += 1;
}


// The set's lines, the locked achievements activated in rcheevos, cheapest first (since
// 2026-10-30; in the file's order until then): a set too big for the heap then watches more of
// its achievements, the ones left out its biggest instead of its last (the card's 14 short sets
// 1,258 of 1,731 in the file's order, 1,418 so: Panzer Dragoon Saga 87 of 107 to 102, Ogre Battle
// 64 of 128 to 105). A first pass counts them and indexes the locked ones by cost (set_index()),
// the second reads each again from the file in that order. 0, or <0 with no set. A line longer
// than line[] is read again into the heap for its turn (316 of the card's 2026-10-29 sets; the 30
// over 12 KB, up to 33.7 KB, were skipped until then).
static int load_set(void)
{
	int n, i, g;
	static const u16 gaps[] = {701, 301, 132, 57, 23, 10, 4, 1};    // Ciura's shell sort gaps

	ach_total = ach_active = tab_n = order_n = 0;
	if(rd_open(set_path))
		return -1;
	n = rd_line(line, 16);
	if(n<3 || line[0]!='R' || line[1]!='A' || line[2]!='1'){
		rd_close();
		return -2;
	}
	while(1){
		u32 at;
		n = rd_line(line, LINE_MAX);
		if(n==-1)
			break;
		at = rd.line_at;
		if(n==-2){
			char *big = rd_again();
			set_index((big)? big : line, big!=NULL, at);
			if(big)
				blk_free(big);
			continue;
		}
		set_index(line, 1, at);
	}
	for(g=0; g<(int)(sizeof(gaps)/sizeof(gaps[0])); g++){
		int gap = gaps[g], j;
		for(j=gap; j<order_n; j++){
			u32 k = ORDER[2*j], at = ORDER[2*j+1];
			for(i=j; i>=gap && ORDER[2*(i-gap)]>k; i-=gap){
				ORDER[2*i] = ORDER[2*(i-gap)];
				ORDER[2*i+1] = ORDER[2*(i-gap)+1];
			}
			ORDER[2*i] = k;
			ORDER[2*i+1] = at;
		}
	}
	for(i=0; i<order_n; i++){
		rd_seek(ORDER[2*i+1]);
		n = rd_line(line, LINE_MAX);
		if(n==-2){
			char *big = rd_again();
			if(big==NULL){
				A->printk("ra: no room to read a %d-byte line\n", rd.line_raw);
				set_line(line, 0, NULL);
				continue;
			}
			set_line(big, 1, &big);
			if(big)
				blk_free(big);
			continue;
		}
		if(n>=0)
			set_line(line, 1, NULL);
	}
	rd_close();
	return 0;
}

/******************************************************************************/
// The watch list, from rcheevos's memory references

// bytes a memref of this size reads (0: not memory)
static int size_bytes(u8 size)
{
	switch(size){
	case RC_MEMSIZE_8_BITS: case RC_MEMSIZE_LOW: case RC_MEMSIZE_HIGH:
	case RC_MEMSIZE_BIT_0: case RC_MEMSIZE_BIT_1: case RC_MEMSIZE_BIT_2: case RC_MEMSIZE_BIT_3:
	case RC_MEMSIZE_BIT_4: case RC_MEMSIZE_BIT_5: case RC_MEMSIZE_BIT_6: case RC_MEMSIZE_BIT_7:
	case RC_MEMSIZE_BITCOUNT:
		return 1;
	case RC_MEMSIZE_16_BITS: case RC_MEMSIZE_16_BITS_BE:
		return 2;
	case RC_MEMSIZE_24_BITS: case RC_MEMSIZE_24_BITS_BE:
		return 3;
	case RC_MEMSIZE_32_BITS: case RC_MEMSIZE_32_BITS_BE:
	case RC_MEMSIZE_FLOAT: case RC_MEMSIZE_FLOAT_BE: case RC_MEMSIZE_MBF32: case RC_MEMSIZE_MBF32_LE:
	case RC_MEMSIZE_DOUBLE32: case RC_MEMSIZE_DOUBLE32_BE:
		return 4;
	default:
		return 0;
	}
}


// the hook's size code for a chain's base read: the value rcheevos evaluates the parent to.
// Only whole integers: nibbles, bits and floats as pointers aren't served.
static int size_code_base(u8 size)
{
	switch(size){
	case RC_MEMSIZE_8_BITS:     return RA_SIZE_8;
	case RC_MEMSIZE_16_BITS:    return RA_SIZE_16;
	case RC_MEMSIZE_24_BITS:    return RA_SIZE_24;
	case RC_MEMSIZE_32_BITS:    return RA_SIZE_32;
	case RC_MEMSIZE_16_BITS_BE: return RA_SIZE_16BE;
	case RC_MEMSIZE_24_BITS_BE: return RA_SIZE_24BE;
	case RC_MEMSIZE_32_BITS_BE: return RA_SIZE_32BE;
	default:                    return -1;
	}
}


static int map_op(u8 t)
{
	switch(t){
	case RC_OPERATOR_MULT:            return RA_OP_MULT;
	case RC_OPERATOR_DIV:             return RA_OP_DIV;
	case RC_OPERATOR_AND:             return RA_OP_AND;
	case RC_OPERATOR_XOR:             return RA_OP_XOR;
	case RC_OPERATOR_MOD:             return RA_OP_MOD;
	case RC_OPERATOR_ADD:             return RA_OP_ADD;
	case RC_OPERATOR_SUB:             return RA_OP_SUB;
	case RC_OPERATOR_SUB_PARENT:      return RA_OP_SUBFROM;
	case RC_OPERATOR_ADD_ACCUMULATOR: return RA_OP_ADD;
	case RC_OPERATOR_SUB_ACCUMULATOR: return RA_OP_SUB;
	default:                          return -1;
	}
}


static int ra_size_bytes(u8 size)                          // a hook read's bytes (RA_SIZE_*)
{
	return (size<=RA_SIZE_32)? size+1 : size-2;
}


#ifdef RA_COMPILER
// The plain words' runs as the hook reads them (ra_runs.h rr_build(): adjacent words, RUNLEN at
// most, within one half of work RAM), and in *cost their time by the module's count: a run
// HOOK_US_RUN and each word HOOK_US_RUNW, the reading fitted to the three lists measured (the
// cartridge accesses a run takes are what costs; a table read whole is cheap). Until
// 2026-10-30 the count was HOOK_US_WORD a word flat, which Dragon Force's scattered words fit
// and Panzer Dragoon Saga's clustered ones didn't (twice their measured cost).
static int run_cost(int len)
{
	return HOOK_US_RUN + len*HOOK_US_RUNW;
}

static int word_runs(int *cost)
{
	static u32 a[RA_WORDS_MAX];
	static const u16 gaps[] = {701, 301, 132, 57, 23, 10, 4, 1};
	int i, j, g, r = 0, len = 0, c = 0;

	for(i=0; i<word_n; i++)
		a[i] = WORDS[i] & ~3u;
	for(g=0; g<8; g++){
		int gp = gaps[g];
		for(j=gp; j<word_n; j++){
			u32 t = a[j];
			for(i=j; i>=gp && a[i-gp]>t; i-=gp)
				a[i] = a[i-gp];
			a[i] = t;
		}
	}
	for(i=0; i<word_n; i++){
		if(a[i]>=0x200000)
			continue;
		if(i>0 && a[i]==a[i-1]+4 && len<RUNLEN && (a[i]<0x100000)==(a[i-1]<0x100000))
			len += 1;
		else{
			if(len)
				c += run_cost(len);
			r += 1;
			len = 1;
		}
	}
	if(len)
		c += run_cost(len);
	if(cost)
		*cost = c;
	return r;
}
#endif


// The hook's time a frame by the module's count, in tenths of a microsecond: the plain words by
// their runs (HOOK_US_RUN a run, HOOK_US_RUNW a word: fitted to the Y page's figures of
// 2026-10-30, Dragon Force's 318 words 0.81 ms, Panzer Dragoon Saga's 183 0.24), an entry
// HOOK_US_ENTRY, a RUN head that and HOOK_US_SPANW per 4 bytes of its span, its entries nothing
// (the hook skips them while nothing moved; the frame they move costs them all once). The MCU
// (its print only) counts a word HOOK_US_WORD flat.
static int hook_cost(void)
{
	int i, t;

	word_runs(&t);

	for(i=0; i<ent_n; i++){
		if(ent[i].kind==RA_KIND_RUN){
			t += HOOK_US_ENTRY + (ent[i].op*ra_size_bytes(ent[i].size)/4 + 2)*HOOK_US_SPANW;
			i += ent[i].op;
		}else
			t += HOOK_US_ENTRY;
	}
	return t;
}


// An entry, or the same one already there; -1 when the list is full. The achievement being
// built refers to it (mech_bits, for the report's RUN bit).
static int add_entry_raw(int kind, u32 a, u32 c, int size, int op);
static int mech_cur_note(int i);
static int add_entry(int kind, u32 a, u32 c, int size, int op)
{
	return mech_cur_note(add_entry_raw(kind, a, c, size, op));
}

static int add_entry_raw(int kind, u32 a, u32 c, int size, int op)
{
	int i;

	for(i=0; i<ent_n; i++)
		if(ent[i].kind==kind && ent[i].a==a && ent[i].c==c && ent[i].size==size && ent[i].op==op)
			return i;
	if(ent_n>=RA_WATCH_MAX)
		return -1;
	ent[ent_n].a = a;
	ent[ent_n].c = c;
	ent[ent_n].kind = kind;
	ent[ent_n].size = size;
	ent[ent_n].op = op;
	ent[ent_n].prev = 0;
	return ent_n++;
}


static int sh_find(u32 word, int make);

// A plain word (4-aligned RA address) into WORDS, unless it's there: found again through the
// shadow's hash, which the game doesn't need yet (build_watch() empties it after), sh_val 1 for
// a word listed. 0, or -1 when the list is full.
static int add_word(u32 a)
{
	int s = sh_find(a>>2, 1);

	if(s<0)
		return -1;
	if(sh_val[s])
		return 0;
	if(word_n>=RA_WORDS_MAX)
		return -1;
	WORDS[word_n++] = a;
	sh_val[s] = 1;
	return 0;
}


// The words a plain memref reads; 0, or -1 when the list is full.
static int add_words(const rc_memref_t *m)
{
	int n = size_bytes(m->value.size);
	u32 a;

	if(n<=0 || m->address>=0x200000)
		return 0;                                          // not memory, or outside RA's Saturn range: reads 0
	for(a=m->address & ~3u; a<=((m->address+n-1) & ~3u); a+=4)
		if(add_word(a)<0)
			return -1;
	return 0;
}


// A pointer chain, from its indirect read mm up to the plain memref it starts at: entries for the
// hook, the base read first (then each node's arithmetic or indirect read on the one before), and
// the base's words, which rcheevos reads itself. The last entry, or -1 when it can't be served:
// a prior as a pointer (a delta's read is INDIRECT_PREV, since 2026-10-29: NiGHTS's Gillwing;
// a delta under arithmetic isn't served), a memory operand in the chain, a bit count or float as
// a pointer (a bit or nibble is: the byte masked, then divided), a chain over CHAIN_MAX nodes (a loop: the old recursion's 8 levels refused
// Panzer Dragoon Saga's 11 and 50, and 50 levels would have been too deep for the caller's stack).
#define CHAIN_MAX  128

static rc_modified_memref_t *chain[CHAIN_MAX];

// Which special handling each active achievement needs, by its place in the runtime (the PC's
// report, tools/rachk/leanc.c RA_MECH, devdocs/16): set as the list is built, the RUN bit by
// fold_runs(). Not watched: drop_ids (the hook can't serve), slow_ids (the budget), full_ids
// (no room), for the same report.
#define MECH_CHAIN  1                // a pointer chain as entries
#define MECH_PREV   2                // a delta pointer (INDIRECT_PREV)
#define MECH_PRIOR  4                // a prior pointer (INDIRECT_PRIOR)
#define MECH_TABLE  8                // a chain served from an index table listed as words
#define MECH_RUN   16                // reads folded into a RUN
#define MECH_MAX  1024
static u8 mech[MECH_MAX];
static u32 mech_bits[MECH_MAX][(RA_WATCH_MAX+31)/32];   // the entries each refers to
static int mech_cur = -1;            // the achievement being built, or -1

static void mech_set(int m)
{
	if(mech_cur>=0 && mech_cur<MECH_MAX)
		mech[mech_cur] |= (u8)m;
}

// Index tables as plain words (2026-10-30; devdocs/12, "Tables as words"): a chain whose pointer
// is a small value (an 8-bit index times a constant, say) reaches a bounded range of addresses,
// a table. When many reads go through one table, the whole table is listed as plain words and
// no entry is made for them: the module resolves a pointer read from the shadow by its target
// (sh_byte()), the hook reads adjacent words in hashed runs cheaply, and reads the hook can't do
// as entries (a prior as a pointer, a delta under arithmetic, more than RA_WATCH_MAX of them)
// work. Ogre Battle's "Racing to Rout Rashidi" is 1,600 reads through 11 index bytes into one
// 1.3 KB table and a 256-byte one. build_watch()'s first pass counts each table's distinct reads
// (tbl_count); overlapping tables are merged; a table is chosen where its words cost less than
// its reads as entries by the module's count, or where entries can't serve them.
#define TBL_MAX        256           // tables in a set
#define TBL_BYTES_MAX  4096          // a chain's tables together
#define TBL_SEEN_MAX   4096          // distinct reads counted
typedef struct { u32 lo, hi; int n, need, use; } TBL;
static TBL tbls[TBL_MAX];
static int tbl_n, tbl_count, tbl_reads;                    // tbl_reads: the reads served by tables
static int no_tables;                                      // RA_NO_TABLES=1 (leanc): none chosen, the lists as before
static const void *tbl_seen[TBL_SEEN_MAX];
static int tbl_seen_n;

// The chain's address ranges, base first: chain[n-1] is the node on the base read (the operand
// p, a plain memref), chain[0] the read asked for. The count of ranges, or -1 when a value isn't
// bounded (a 32-bit pointer, an operation that can wrap), or the ranges are too big together.
static int chain_bound(int n, const rc_operand_t *p, u32 *lo, u32 *hi)
{
	unsigned long long vlo = 0, vhi, total = 0;
	int k, nr = 0, code = size_code_base(p->size);

	if(code>=0)
		vhi = (code==RA_SIZE_32 || code==RA_SIZE_32BE)? 0xffffffffull : (1ull<<(8*ra_size_bytes((u8)code)))-1;
	else if(p->size>=RC_MEMSIZE_BIT_0 && p->size<=RC_MEMSIZE_BIT_7)
		vhi = 1;
	else if(p->size==RC_MEMSIZE_LOW || p->size==RC_MEMSIZE_HIGH)
		vhi = 15;
	else
		return -1;
	for(k=n-1; k>=0; k--){
		const rc_modified_memref_t *mm = chain[k];
		unsigned long long c;
		if(mm->modifier.type!=RC_OPERAND_CONST)
			return -1;
		c = mm->modifier.value.num;
		if(k<n-1){                                             // the node before as this one reads it
			u8 ps = mm->parent.size, ms = chain[k+1]->memref.value.size;
			if(ps!=ms){
				int pb = size_bytes(ps);
				if(size_code_base(ps)<0 || size_code_base(ps)>RA_SIZE_32 || pb<=0 || pb>=size_bytes(ms))
					return -1;
				vlo = 0;
				if(vhi>(1ull<<(8*pb))-1)
					vhi = (1ull<<(8*pb))-1;
			}
		}
		if(mm->modifier_type==RC_OPERATOR_INDIRECT_READ){
			int b = size_bytes(mm->memref.value.size);
			if(b<=0 || nr>=8)
				return -1;
			if(vlo+c>=0x200000){                               // every target outside RAM: reads 0
				lo[nr] = hi[nr] = 0x200000;
			}else{
				lo[nr] = (u32)(vlo+c);
				hi[nr] = (vhi+c+b-1>=0x200000)? 0x1fffff : (u32)(vhi+c+b-1);
				total += hi[nr]-lo[nr]+1;
			}
			nr += 1;
			vlo = 0;
			vhi = (b>=4)? 0xffffffffull : (1ull<<(8*b))-1;
		}else{
			switch(mm->modifier_type){
			case RC_OPERATOR_ADD: case RC_OPERATOR_ADD_ACCUMULATOR:
				vlo += c;
				vhi += c;
				break;
			case RC_OPERATOR_SUB: case RC_OPERATOR_SUB_ACCUMULATOR:
				if(vlo<c)
					return -1;
				vlo -= c;
				vhi -= c;
				break;
			case RC_OPERATOR_MULT:
				vlo *= c;
				vhi *= c;
				break;
			case RC_OPERATOR_DIV:
				if(c==0)
					vlo = vhi = 0;
				else{
					vlo /= c;
					vhi /= c;
				}
				break;
			case RC_OPERATOR_AND:
				vlo = 0;
				if(vhi>c)
					vhi = c;
				break;
			case RC_OPERATOR_MOD:
				vlo = 0;
				if(c==0)
					vhi = 0;
				else if(vhi>c-1)
					vhi = c-1;
				break;
			default:
				return -1;                                     // xor, c - v: anything
			}
			if(vhi>0xffffffffull)
				return -1;                                     // wraps in rcheevos's 32 bits
		}
	}
	return (nr>0 && total<=TBL_BYTES_MAX)? nr : -1;
}


// The first pass: read mm (counted once), through these tables; need: entries can't serve it
static void tbl_note(const void *mm, int nr, const u32 *lo, const u32 *hi, int need)
{
	int i, k;

	for(i=0; i<tbl_seen_n; i++)
		if(tbl_seen[i]==mm)
			return;
	if(tbl_seen_n<TBL_SEEN_MAX)
		tbl_seen[tbl_seen_n++] = mm;
	for(k=0; k<nr; k++){
		if(lo[k]>=0x200000)
			continue;
		for(i=0; i<tbl_n; i++)
			if(tbls[i].lo==lo[k] && tbls[i].hi==hi[k])
				break;
		if(i==tbl_n){
			if(tbl_n>=TBL_MAX)
				return;
			tbls[tbl_n].lo = lo[k];
			tbls[tbl_n].hi = hi[k];
			tbls[tbl_n].n = tbls[tbl_n].need = tbls[tbl_n].use = 0;
			tbl_n += 1;
		}
		tbls[i].n += 1;
		tbls[i].need |= need;
	}
}


// After the count: overlapping tables merged; each chosen as words where its words cost less
// than its reads as entries by the module's count (hook_cost()), or where entries can't serve
static void tbl_decide(void)
{
	int i, j;

	for(i=1; i<tbl_n; i++){
		TBL t = tbls[i];
		for(j=i; j>0 && tbls[j-1].lo>t.lo; j--)
			tbls[j] = tbls[j-1];
		tbls[j] = t;
	}
	for(i=0, j=0; i<tbl_n; i++){
		if(j>0 && tbls[i].lo<=tbls[j-1].hi+1){
			if(tbls[i].hi>tbls[j-1].hi)
				tbls[j-1].hi = tbls[i].hi;
			tbls[j-1].n += tbls[i].n;
			tbls[j-1].need |= tbls[i].need;
		}else
			tbls[j++] = tbls[i];
	}
	tbl_n = j;
	for(i=0; i<tbl_n; i++){
		int words = (int)((tbls[i].hi>>2)-(tbls[i].lo>>2)+1), cost = (words/RUNLEN)*run_cost(RUNLEN) + run_cost(words%RUNLEN);
		tbls[i].use = !no_tables && (tbls[i].need || cost < tbls[i].n*HOOK_US_ENTRY);
		A->printk("ra: table %06x-%06x: %d reads, %d words%s%s\n", tbls[i].lo, tbls[i].hi, tbls[i].n, words, (tbls[i].need)? ", entries can't" : "", (tbls[i].use)? ": words" : "");
	}
}


static int tbl_used(void)                                   // the tables chosen (leanc's line)
{
	int i, n = 0;

	for(i=0; i<tbl_n; i++)
		n += tbls[i].use;
	return n;
}


static int tbl_use(int nr, const u32 *lo, const u32 *hi)   // every range of the chain in a table chosen
{
	int i, k;

	for(k=0; k<nr; k++){
		if(lo[k]>=0x200000)
			continue;
		for(i=0; i<tbl_n; i++)
			if(tbls[i].lo<=lo[k] && hi[k]<=tbls[i].hi)
				break;
		if(i==tbl_n || !tbls[i].use)
			return 0;
	}
	return 1;
}


static int add_chain(rc_modified_memref_t *mm)
{
	const rc_operand_t *p;
	rc_memref_t *m;
	rc_modified_memref_t *mm0 = mm;
	int n = 0, e, code, op, last, odd = 0, nr, k;
	u32 tlo[8], thi[8], a;

	while(1){
		if(n>=CHAIN_MAX)
			return -1;
		chain[n++] = mm;
		p = &mm->parent;
		if(!rc_operand_is_memref(p) || (p->type!=RC_OPERAND_ADDRESS && p->type!=RC_OPERAND_DELTA && p->type!=RC_OPERAND_PRIOR))
			return -1;
		m = p->value.memref;
		if(p->type!=RC_OPERAND_ADDRESS && mm->modifier_type!=RC_OPERATOR_INDIRECT_READ && m->value.memref_type==RC_MEMREF_TYPE_MODIFIED_MEMREF)
			odd = 1;                                           // a delta or prior of a chain's link under arithmetic: from a table only
		if(m->value.memref_type==RC_MEMREF_TYPE_MODIFIED_MEMREF){
			mm = (rc_modified_memref_t*)m;
			continue;
		}
		if(m->value.memref_type!=RC_MEMREF_TYPE_MEMREF)
			return -1;
		break;
	}
	// the base read at the size the condition reads it (p->size), not its memref's: rcheevos
	// shares one memref per address at the largest size read there and cuts each operand from it
	// (NiGHTS's 24-bit pointer at 0x1f309a, a 32-bit memref: the hook added the offset to all 32
	// bits and read elsewhere, until 2026-10-29)
	code = size_code_base(p->size);
	if(add_words(m)<0)
		return -1;
	// a bounded chain through tables chosen as words (tbl_decide()): their words, no entries
	nr = chain_bound(n, p, tlo, thi);
	if(tbl_count){
		if(nr>0)
			tbl_note(mm0, nr, tlo, thi, odd);
		return 0;
	}
	if(nr>0 && tbl_use(nr, tlo, thi)){
		for(k=0; k<nr; k++)
			for(a=tlo[k] & ~3u; a<=thi[k] && a<0x200000; a+=4)
				if(add_word(a)<0)
					return -1;
		tbl_reads += 1;
		mech_set(MECH_TABLE);
		return 0;
	}
	if(odd)
		return -1;
	if(code>=0){
		e = add_entry(RA_KIND_READ, m->address, 0, code, 0);
	}else{
		// a bit or a nibble of the byte: the byte, masked, then divided down (Sonic Jam's
		// I:0xP100c36*340, bit 3 picking one of two tables: the whole byte was read and
		// multiplied until 2026-10-29, the target wrong whenever another bit was set)
		u32 mask, div;
		if(p->size>=RC_MEMSIZE_BIT_0 && p->size<=RC_MEMSIZE_BIT_7){
			mask = div = 1u << (p->size - RC_MEMSIZE_BIT_0);
		}else if(p->size==RC_MEMSIZE_LOW){
			mask = 0x0f;
			div = 1;
		}else if(p->size==RC_MEMSIZE_HIGH){
			mask = 0xf0;
			div = 16;
		}else{
			return -1;                                         // (a bit count or a float as a pointer)
		}
		e = add_entry(RA_KIND_READ, m->address, 0, RA_SIZE_8, 0);
		if(e>=0)
			e = add_entry(RA_KIND_ARITH, e, mask, 0, RA_OP_AND);
		if(e>=0 && div>1)
			e = add_entry(RA_KIND_ARITH, e, div, 0, RA_OP_DIV);
	}
	if(e>=0 && p->type!=RC_OPERAND_ADDRESS && chain[n-1]->modifier_type!=RC_OPERATOR_INDIRECT_READ){
		int which = (p->type==RC_OPERAND_PRIOR);           // the base's delta or prior under arithmetic (Tactics Ogre's
		if(!which)                                         // I:d0x...*108): its past value is an entry of its own
			ent[e].prev = 1;
		mech_set((which)? MECH_PRIOR : MECH_PREV);
		e = add_entry(RA_KIND_PAST, e, (u32)which, 0, 0);
	}
	last = n-1;
	while(e>=0 && n--){
		mm = chain[n];
		if(mm->modifier.type!=RC_OPERAND_CONST)
			return -1;
		if(n<last){                                            // the node before as this one reads it
			u8 ps = mm->parent.size, ms = chain[n+1]->memref.value.size;
			if(ps!=ms){
				int pb = size_bytes(ps), mb = size_bytes(ms);
				if(size_code_base(ps)<0 || size_code_base(ps)>RA_SIZE_32 || size_code_base(ms)<0 ||
				   size_code_base(ms)>RA_SIZE_32 || pb>=mb)
					return -1;                                 // (only fewer bytes of a little-endian one)
				e = add_entry(RA_KIND_ARITH, e, (1u<<(8*pb))-1, 0, RA_OP_AND);
				if(e<0)
					return -1;
			}
		}
		if(mm->modifier_type==RC_OPERATOR_INDIRECT_READ){
			int b = size_bytes(mm->memref.value.size), d = (mm->parent.type==RC_OPERAND_DELTA), pr = (mm->parent.type==RC_OPERAND_PRIOR);
			if(b<=0)
				return -1;
			if(d)
				ent[e].prev = 1;                               // (its value the frame before is the pointer)
			mech_set((d)? MECH_PREV : (pr)? MECH_PRIOR : MECH_CHAIN);
			e = add_entry((d)? RA_KIND_INDIRECT_PREV : (pr)? RA_KIND_INDIRECT_PRIOR : RA_KIND_INDIRECT, e, mm->modifier.value.num, b-1, 0);   // RA_SIZE_8..32: bytes-1, little-endian
		}else{
			op = map_op(mm->modifier_type);
			if(op<0)
				return -1;
			e = add_entry(RA_KIND_ARITH, e, mm->modifier.value.num, 0, op);
		}
	}
	return e;
}


// What one achievement's conditions read: the words of every plain memref, through arithmetic
// (rcheevos works A+B, A-B, sums and deltas out itself, from the shadow), and the chain of every
// indirect read. 0, or -1 when it can't all be served.
#define WALK_MAX  64                   // memrefs waiting: two or three at a time, even in long sums

static rc_memref_t *walk[WALK_MAX];

static int add_operand(const rc_operand_t *op, int *top)
{
	if(!rc_operand_is_memref(op))
		return 0;                                          // a constant, float or recall
	if(*top>=WALK_MAX)
		return -1;
	walk[(*top)++] = op->value.memref;
	return 0;
}

static int add_trigger(const rc_trigger_t *t)
{
	const rc_condset_t *cs = t->requirement;
	const rc_condition_t *c;
	int top = 0, alt = 0;

	while(cs || !alt){
		if(cs==NULL){                                      // the requirement done: the alternatives
			alt = 1;
			cs = t->alternative;
			continue;
		}
		for(c=cs->conditions; c; c=c->next){
			if(add_operand(&c->operand1, &top)<0 || add_operand(&c->operand2, &top)<0)
				return -1;
			while(top){
				rc_memref_t *m = walk[--top];
				if(m->value.memref_type==RC_MEMREF_TYPE_MEMREF){
					if(add_words(m)<0)
						return -1;
				}else if(m->value.memref_type==RC_MEMREF_TYPE_MODIFIED_MEMREF){
					rc_modified_memref_t *mm = (rc_modified_memref_t*)m;
					if(mm->modifier_type==RC_OPERATOR_INDIRECT_READ){
						if(add_chain(mm)<0)
							return -1;
					}else if(add_operand(&mm->parent, &top)<0 || add_operand(&mm->modifier, &top)<0){
						return -1;
					}
				}else{
					return -1;                             // a value (leaderboards' and rich presence's)
				}
			}
		}
		cs = (alt)? cs->next : NULL;
	}
	return 0;
}


static int mech_cur_note(int i)
{
	if(i>=0 && mech_cur>=0 && mech_cur<MECH_MAX)
		mech_bits[mech_cur][i>>5] |= 1u<<(i & 31);
	return i;
}


// Runs through a pointer (2026-10-30; Firm_Saturn/ra_runs.h): INDIRECT reads of one size through
// the same parent at offsets a read apart (a table read whole), RUN_MIN or more of them, none a
// parent itself, are moved to the list's end behind a RA_KIND_RUN head (its size theirs, its op
// byte their count, RUN_MAX at most: a longer run gets several heads), so the hook hashes their
// span in one pass and skips them while nothing moved: Dragon Force's "An Eye for Treasure"
// reads 201 16-bit values through one pointer, 1.35 ms a frame as entries (6.7 µs each, the Y
// page of 2026-10-30), ~0.3 as a run. The entries keep their meaning (the module finds a
// pointer read by its target, sh_byte()); the parents are renumbered. RA_NO_RUNS=1 in leanc's
// environment leaves every list as it was (the hook then never meets a head; the budget drops
// what it dropped before).
#define RUN_MIN   16
#define RUN_MAX   255
static int no_runs, run_n, run_bytes;

static int run_next(int i, int j)                          // entry j reads right after entry i
{
	return ent[j].a==ent[i].a && ent[j].size==ent[i].size && ent[j].c==ent[i].c + (u32)ra_size_bytes(ent[i].size);
}

static void fold_runs(void)
{
	static u8 mark[RA_WATCH_MAX];
	static u16 order[RA_WATCH_MAX], newi[RA_WATCH_MAX];
	static ENTRY out[RA_WATCH_MAX];
	int i, j, k, n = 0, heads = 0;

	run_n = run_bytes = 0;
	if(no_runs)
		return;
	memset(mark, 0, sizeof(mark));
	for(i=0; i<ent_n; i++)                                 // 2: a parent (stays where it is)
		if((ent[i].kind==RA_KIND_ARITH || ent[i].kind==RA_KIND_INDIRECT || ent[i].kind==RA_KIND_INDIRECT_PREV || ent[i].kind==RA_KIND_INDIRECT_PRIOR || ent[i].kind==RA_KIND_PAST) && ent[i].a<(u32)ent_n)
			mark[ent[i].a] |= 2;
	for(i=0; i<ent_n; i++)                                 // the candidates, by parent, size, then offset
		if(ent[i].kind==RA_KIND_INDIRECT && ent[i].size<=RA_SIZE_32BE && !ent[i].prev && !(mark[i] & 2)){
			for(j=n; j>0; j--){
				const ENTRY *p = &ent[order[j-1]];
				if(p->a<ent[i].a || (p->a==ent[i].a && (p->size<ent[i].size || (p->size==ent[i].size && p->c<ent[i].c))))
					break;
				order[j] = order[j-1];
			}
			order[j] = (u16)i;
			n += 1;
		}
	for(i=0; i<n; i=j){                                    // 1: in a run
		for(j=i+1; j<n && run_next(order[j-1], order[j]); j++)
			;
		if(j-i>=RUN_MIN){
			for(k=i; k<j; k++)
				mark[order[k]] |= 1;
			heads += (j-i+RUN_MAX-1)/RUN_MAX;
		}
	}
	if(heads==0 || ent_n+heads>RA_WATCH_MAX)
		return;
	for(j=0; j<(int)runtime.trigger_count && j<MECH_MAX; j++)
		for(i=0; i<ent_n; i++)
			if((mark[i] & 1) && (mech_bits[j][i>>5] & (1u<<(i & 31)))){
				mech[j] |= MECH_RUN;
				break;
			}
	k = 0;
	for(i=0; i<ent_n; i++)
		if(!(mark[i] & 1)){
			newi[i] = (u16)k;
			out[k++] = ent[i];
		}
	for(i=0; i<n; i=j){
		for(j=i+1; j<n && run_next(order[j-1], order[j]); j++)
			;
		if(j-i>=RUN_MIN){
			int s, m;
			for(s=i; s<j; s+=RUN_MAX){
				int cnt = (j-s<RUN_MAX)? j-s : RUN_MAX;
				ENTRY *h = &out[k++];
				h->a = ent[order[s]].a;
				h->c = ent[order[s]].c;
				h->kind = RA_KIND_RUN;
				h->size = ent[order[s]].size;
				h->op = (u8)cnt;
				h->prev = 0;
				for(m=s; m<s+cnt; m++){
					newi[order[m]] = (u16)k;
					out[k++] = ent[order[m]];
				}
				run_n += 1;
				run_bytes += cnt*ra_size_bytes(h->size);
			}
		}
	}
	for(i=0; i<k; i++)
		if(out[i].kind==RA_KIND_ARITH || out[i].kind==RA_KIND_INDIRECT || out[i].kind==RA_KIND_INDIRECT_PREV || out[i].kind==RA_KIND_INDIRECT_PRIOR || out[i].kind==RA_KIND_PAST || out[i].kind==RA_KIND_RUN)
			out[i].a = newi[out[i].a];
	memcpy(ent, out, k*sizeof(ENTRY));
	ent_n = k;
}


// The list from the active achievements, one at a time in the set's order, into RA_WATCH. One
// that doesn't fit (RA_WATCH_MAX entries in all) or can't be served is deactivated (ach_dropped)
// and the rest are watched: until 2026-10-29 either refused the whole set, as did any arithmetic
// with a memory operand, which the hook never needed to evaluate. 0, or <0 with nothing to watch.
static int build_watch(void)
{
	volatile u32 *w = (volatile u32*)RA_WATCH_MCU;
	int i, k;

	ent_n = word_n = 0;
	w[0] = 0;                                              // no magic until it's complete
	memset(sh_key, 0, sizeof(sh_key));                     // (the words' hash, add_word())
	memset(sh_val, 0, sizeof(sh_val));
	sh_count = 0;
	// the first pass: each table's reads counted (nothing kept), the tables chosen
	tbl_n = tbl_seen_n = tbl_reads = 0;
	tbl_count = 1;
	for(i=0; i<(int)runtime.trigger_count; i++)
		if(runtime.triggers[i].trigger)
			add_trigger(runtime.triggers[i].trigger);
	tbl_count = 0;
	tbl_decide();
	ent_n = word_n = 0;
	memset(sh_key, 0, sizeof(sh_key));
	memset(sh_val, 0, sizeof(sh_val));
	sh_count = 0;
	memset(mech, 0, sizeof(mech));
	memset(mech_bits, 0, sizeof(mech_bits));
	for(i=0; i<(int)runtime.trigger_count; ){
		rc_runtime_trigger_t *rt = &runtime.triggers[i];
		int mark = ent_n, wmark = word_n, ok;
		mech_cur = (i<MECH_MAX)? i : -1;
		ok = (rt->trigger==NULL || add_trigger(rt->trigger)==0);
		mech_cur = -1;
		if(ok){
			i += 1;
			continue;
		}
		// not watched: out of the runtime, the rest kept in the set's order (rcheevos's own
		// deactivation moves the last one into its place); its words unlisted
		for(k=wmark; k<word_n; k++){
			int s = sh_find(WORDS[k]>>2, 0);
			if(s>=0)
				sh_val[s] = 0;
		}
		ent_n = mark;
		word_n = wmark;
		if(drop_n<64)
			drop_ids[drop_n++] = rt->id;
		if(i+1<MECH_MAX){
			memmove(&mech[i], &mech[i+1], MECH_MAX-i-1);
			memmove(mech_bits[i], mech_bits[i+1], (MECH_MAX-i-1)*sizeof(mech_bits[0]));
		}
		ra_free(rt->buffer);
		memmove(rt, rt+1, (runtime.trigger_count-i-1) * sizeof(rc_runtime_trigger_t));
		runtime.trigger_count -= 1;
		ach_active -= 1;
		ach_dropped += 1;
	}
	memset(sh_key, 0, sizeof(sh_key));                     // the shadow empty for the game
	memset(sh_val, 0, sizeof(sh_val));
	sh_count = 0;
	fold_runs();
	if(ent_n==0 && word_n==0)
		return -3;
	for(i=0; i<ent_n; i++){
		volatile u32 *e = w + (RA_WATCH_ENTRIES/4) + i*4;
		e[0] = ent[i].a;
		e[1] = ent[i].c;
		e[2] = ent[i].kind | (ent[i].size<<8) | (ent[i].op<<16);
		e[3] = 0;
		PV[i] = 0;                                         // (a pointer's delta starts at 0, as rcheevos's)
	}
	w[2] = word_n;
	w[3] = 0;
	w[1] = ent_n | ((test_nohook)? RA_FLAG_OFF<<16 : 0);  // count, flags
	w[0] = RA_WATCH_MAGIC;
	return 0;
}

#endif /* RA_COMPILER */

/******************************************************************************/
// The blob: the set as the PC compiled it (/SAROO/ra/<game>.lean, leanc.exe run by ratool)
//
// A header, the achievements' ids and points (the unlock line's), the hook's watch list (the
// plain words' RA addresses and the entries, as the module writes them to RA_WATCH), then the
// compact form (lean_write()). The PC packs it after its compile (blob_pack()) and loads it back
// exactly as the MCU does (blob_load()), so what the check runs is what the card gets.
#define RA_BLOB_MAGIC    0x4e4c4152u   // "RALN"
#define RA_BLOB_VERSION  1
typedef struct {
	u32 magic, version;
	u32 ach_total;                     // the set's achievements, all of them
	u32 ntab;                          // the ids and points: the achievements compiled, in the engine's order
	u32 words, entries;                // the watch list
	u32 left_hook, left_budget, left_room;   // left out: the hook can't serve, the hook's budget, no room
	u32 hook_us;                       // the list's cost by the module's measure (HOOK_US_*)
	u32 engine_bytes;                  // lean_write()'s part, last
	u32 reserved[5];
}RA_BLOB_HDR;                          // 64 bytes

static int blob_io_file(void *ud, void *buf, uint32_t n)
{
	UINT got = 0;

	return (A->f_read((FIL*)ud, buf, n, &got)==FR_OK && got==n)? 0 : -1;
}

// The blob read through io (the card's file, or the PC's buffer) into the module: the tables,
// the watch list written to RA_WATCH/RA_WORDS, the compact form into the on-chip heap, the
// user's unlocked achievements disabled. 0; -2 nothing in it; -3 all unlocked; -6 not a blob
// this build knows; -7 no room for it.
static int blob_load(lean_io_t io, void *ud)
{
	RA_BLOB_HDR h;
	volatile u32 *w = (volatile u32*)RA_WATCH_MCU;
	int i, r, dis = 0;

	if(io(ud, &h, sizeof(h)))
		return -6;
	if(h.magic!=RA_BLOB_MAGIC || h.version!=RA_BLOB_VERSION || h.ntab>ACH_TAB_MAX || h.words>RA_WORDS_MAX || h.entries>RA_WATCH_MAX)
		return -6;
	ach_total = h.ach_total;
	tab_n = h.ntab;
	ach_dropped = h.left_hook;
	ach_slow = h.left_budget;
	ach_full = h.left_room;
	if(h.ntab==0)
		return -2;
	if(io(ud, tab_id, h.ntab*4) || io(ud, tab_pts, h.ntab*2))
		return -6;
	if((h.ntab*2) & 3){
		u16 pad;
		if(io(ud, &pad, 2))
			return -6;
	}
	word_n = h.words;
	ent_n = h.entries;
	if(h.words && io(ud, (void*)RA_WORDS_MCU, h.words*4))
		return -6;
	if(h.entries && io(ud, (void*)(RA_WATCH_MCU+RA_WATCH_ENTRIES), h.entries*16))
		return -6;
	for(i=0; i<ent_n; i++){
		volatile u32 *e = w + (RA_WATCH_ENTRIES/4) + i*4;
		ent[i].a = e[0];
		ent[i].c = e[1];
		ent[i].kind = e[2] & 0xff;
		ent[i].size = (e[2]>>8) & 0xff;
		ent[i].op = (e[2]>>16) & 0xff;
		ent[i].prev = 0;
		PV[i] = 0;
	}
	for(i=0; i<ent_n; i++)
		if((ent[i].kind==RA_KIND_INDIRECT_PREV || (ent[i].kind==RA_KIND_PAST && ent[i].c==0)) && ent[i].a<(u32)i)
			ent[ent[i].a].prev = 1;
	r = lean_load(io, ud, lean_cb, NULL, &lean);
	if(r!=LEAN_OK){
		lean = NULL;
		return (r==LEAN_E_NOMEM)? -7 : -6;
	}
	for(i=0; i<lean_trigger_count(lean); i++){
		if(is_unlocked(lean_trigger_id(lean, i))){
			lean_trigger_disable(lean, i);
			dis += 1;
		}
	}
	ach_active = lean_trigger_count(lean) - dis;
	w[2] = word_n;
	w[3] = 0;
	w[1] = ent_n | ((test_nohook)? RA_FLAG_OFF<<16 : 0);
	w[0] = RA_WATCH_MAGIC;
	return (ach_active==0)? -3 : 0;
}

#ifdef RA_COMPILER
#ifndef RA_BLOB_BUF
#error "the PC build names the blob's buffer: RA_BLOB_BUF and RA_BLOB_MAX"
#endif
static u32 blob_len;

static int blob_put(const void *p, u32 n)
{
	if(blob_len+n>RA_BLOB_MAX)
		return -1;
	memcpy((char*)RA_BLOB_BUF+blob_len, p, n);
	blob_len += n;
	return 0;
}

static int blob_io_write(void *ud, void *buf, uint32_t n)
{
	(void)ud;
	return blob_put(buf, n);
}

typedef struct { const char *p; u32 len, at; } BLOBRD;

static int blob_io_mem(void *ud, void *buf, uint32_t n)
{
	BLOBRD *b = (BLOBRD*)ud;

	if(b->at+n>b->len)
		return -1;
	memcpy(buf, b->p+b->at, n);
	b->at += n;
	return 0;
}

// What the compile made, packed into RA_BLOB_BUF (blob_len bytes); -1 without the room
static int blob_pack(void)
{
	RA_BLOB_HDR h;
	int i, n = lean_trigger_count(lean);
	u32 at;
	u16 pad = 0;

	memset(&h, 0, sizeof(h));
	h.magic = RA_BLOB_MAGIC;
	h.version = RA_BLOB_VERSION;
	h.ach_total = ach_total;
	h.ntab = n;
	h.words = word_n;
	h.entries = ent_n;
	h.left_hook = ach_dropped;
	h.left_budget = ach_slow;
	h.left_room = ach_full;
	h.hook_us = hook_cost()/10;
	blob_len = 0;
	if(blob_put(&h, sizeof(h)))
		return -1;
	for(i=0; i<n; i++){
		u32 id = lean_trigger_id(lean, i);
		if(blob_put(&id, 4))
			return -1;
	}
	for(i=0; i<n; i++){
		u16 p = (u16)points_of(lean_trigger_id(lean, i));
		if(blob_put(&p, 2))
			return -1;
	}
	if(((n*2) & 3) && blob_put(&pad, 2))
		return -1;
	for(i=0; i<word_n; i++){
		u32 wv = WORDS[i];
		if(blob_put(&wv, 4))
			return -1;
	}
	for(i=0; i<ent_n; i++){
		u32 e[4];
		e[0] = ent[i].a;
		e[1] = ent[i].c;
		e[2] = ent[i].kind | (ent[i].size<<8) | (ent[i].op<<16);
		e[3] = 0;
		if(blob_put(e, 16))
			return -1;
	}
	at = blob_len;
	if(lean_write(lean, blob_io_write, NULL)!=LEAN_OK)
		return -1;
	h.engine_bytes = blob_len - at;
	memcpy(RA_BLOB_BUF, &h, sizeof(h));
	return 0;
}
#endif /* RA_COMPILER */

/******************************************************************************/
// The shadow of the watched memory

static int sh_find(u32 word, int make)
{
	u32 k = word+1, h = (word * 2654435761u) >> 21;
	int i;

	for(i=0; i<SH_SLOTS; i++){
		int s = (h+i) & (SH_SLOTS-1);
		if(sh_key[s]==k)
			return s;
		if(sh_key[s]==0){
			if(!make || sh_count>=SH_SLOTS-64)
				return -1;
			sh_key[s] = k;
			sh_val[s] = 0;
			sh_count += 1;
			return s;
		}
	}
	return -1;
}


// A pointer read's target: the address rcheevos works out for entry i this frame (its parent's
// value, or for INDIRECT_PREV its value the frame before, plus the offset).
static u32 target(int i)
{
	return ((ent[i].kind==RA_KIND_INDIRECT)? val[ent[i].a] : (ent[i].kind==RA_KIND_INDIRECT_PREV)? PV[ent[i].a] : PR[ent[i].a]) + ent[i].c;
}


// RA's byte at a: from the plain words' shadow, else from a pointer read whose target covers it
// (this frame's value). Pointer reads aren't put into the shadow: they were, at each target, and
// targets that moved stayed until its 2,048 slots were full; every pointer read gave 0 from then
// on (found 2026-10-29 by the PC check, pointers moving every few frames; a long session's
// objects moving between slots would have done it too).
static u8 sh_byte(u32 a)
{
	int s = sh_find(a>>2, 0), i;

	if(s>=0)
		return (sh_val[s] >> (24 - 8*(a&3))) & 0xff;
	for(i=0; i<ent_n; i++){
		if(ent[i].kind==RA_KIND_INDIRECT || ent[i].kind==RA_KIND_INDIRECT_PREV || ent[i].kind==RA_KIND_INDIRECT_PRIOR){
			u32 d = a - target(i);
			if(d<=ent[i].size && d<4)
				return (val[i] >> (8*d)) & 0xff;
		}
	}
	return 0;
}


// rcheevos's view of memory: the bytes, assembled little-endian
static uint32_t peek(uint32_t address, uint32_t n, void *ud)
{
	uint32_t v = 0, i;

	(void)ud;
	for(i=0; i<n && i<4; i++)
		v |= (uint32_t)sh_byte(address+i) << (8*i);
	return v;
}

/******************************************************************************/
// Replaying the log

#ifdef RA_COMPILER
static void on_event(const rc_runtime_event_t *e)
{
	if(e->type==RC_RUNTIME_EVENT_ACHIEVEMENT_TRIGGERED && pending_n<PENDING_MAX)
		pending[pending_n++] = e->id;
}
#endif

static void lean_event(void *ud, uint32_t id, int event)
{
	(void)ud;
	if(event==LEAN_EV_TRIGGERED && pending_n<PENDING_MAX)
		pending[pending_n++] = id;
}

#ifdef RA_PC_BOTH
static void no_event(const rc_runtime_event_t *e) { (void)e; }
#endif


// A frame's end: the frame run (pointer reads come from their entries' values at this frame's
// targets, sh_byte(): until 2026-10-29 they went into the shadow only when logged, so a pointer
// that moved to a target holding the same value left the new address empty), then the values the
// next frame's INDIRECT_PREV reads go through kept. The compact engine runs the frame (since
// 2026-10-30); rcheevos itself only with ra/nolean.
static void frame_end(void)
{
	int i;

	if(lean){
		lean_do_frame(lean, peek, NULL, lean_event, NULL);
#ifdef RA_PC_BOTH
		rc_runtime_do_frame(&runtime, no_event, peek, NULL, NULL);   // (the PC check: rcheevos too, at the same moment, to compare)
#endif
	}
#ifdef RA_COMPILER
	else
		rc_runtime_do_frame(&runtime, on_event, peek, NULL, NULL);
#endif
	for(i=0; i<ent_n; i++)
		if(ent[i].prev)
			PV[i] = val[i];
}


// A record: its value into the shadow (words 0..word_n-1, then the entries); 1 when it ended a
// frame (which was run).
static int apply(u32 head, u32 value)
{
	u32 i = head>>16;

	if(i==RA_LOG_END){
		frame_end();
		frames_done += 1;
		return 1;
	}
	if(i<(u32)word_n){
		int s = sh_find(WORDS[i]>>2, 1);
		if(s>=0)                                               // the real word, into RA's byte order
			sh_val[s] = ((value & 0x00ff00ffu) << 8) | ((value >> 8) & 0x00ff00ffu);
		return 0;
	}
	i -= word_n;
	if(i>=(u32)ent_n)
		return 0;
	if(value!=val[i])                                      // (as the hook keeps RE_PRIOR: the refresh re-logs the same)
		PR[i] = val[i];
	val[i] = value;
	return 0;
}

/******************************************************************************/
// Unlocks: the file, the LED, the jingle

// disk_task, with each sector of the game's track as it's queued: the jingle summed in, with
// clipping, the music at MUSIC_UNDER/256 under it (256: as it is, the user's choice with their
// fanfare, 2026-10-27; 128 halved it, 2026-10-26), coming back to full over the jingle's last
// tenth of a second.
#define MUSIC_UNDER  256                       // the music's gain under the jingle, in 256ths
#define JINGLE_RAMP  17640                     // 0.1 s of 16-bit stereo 44.1 kHz, in bytes

static int ra_mix(unsigned char *data)
{
	short *s = (short*)data;
	int n = 2352/2, g;
	u32 left;

	if(!jingle_on){
		*A->mix_hook = NULL;
		return 0;
	}
	left = jingle_len - jingle_pos;
	g = (left>=JINGLE_RAMP)? MUSIC_UNDER : 256 - (int)(left*(256-MUSIC_UNDER)/JINGLE_RAMP);
	while(n-- && jingle_pos+1<jingle_len){
		int v = (*s * g)/256 + *(short*)(jingle+jingle_pos);
		if(v>32767)
			v = 32767;
		else if(v<-32768)
			v = -32768;
		*s++ = v;
		jingle_pos += 2;
	}
	jingle_mixed += 1;
	if(jingle_pos+1>=jingle_len){
		jingle_on = 0;
		*A->mix_hook = NULL;
	}
	return 0;
}


static void jingle_start(void)
{
	if(jingle_len<4)
		return;
	jingle_pos = 0;
	jingle_on = 1;
}


// The jingle's turn, each work(). A track playing, it's summed into the track's sectors once
// the track has been going a second (the game sets the SCSP's CD level as a track starts, and
// has it down between tracks: Astal's stage-clear unlocks went unheard that way, 2026-10-26).
// None playing, it goes into the CD-audio ring alone at once (the ring starts by itself), and
// RA_STAT +BC asks the Saturn's hook to hold the SCSP's CD level up meanwhile (ra_hook.c).
// 1 while the jingle is pending.
static int jingle_tick(void)
{
	int n = 0, playing = A->cd_audio_playing();
	u32 now = A->ticks();

	if(playing && !was_playing)
		play_t0 = now;
	was_playing = playing;
	if(boost_on && (int)(now-boost_end)>=0){
		STAT[0xbc/4] = 0;                                  // the ring has drained: the level back
		boost_on = 0;
	}
	if(jingle_test && !jingle_on && (int)(now-load_tick)>=JINGLE_TEST_AT){
		jingle_test = 0;
		jingle_start();
	}
	if(!jingle_on)
		return 0;
	if(playing){
		if(*A->mix_hook==NULL && (jingle_pos || (int)(now-play_t0)>=JINGLE_SETTLE))
			*A->mix_hook = ra_mix;
		return 1;
	}
	*A->mix_hook = NULL;                                   // left from a track: it would sum the jingle onto itself
	if(!boost_on){
		STAT[0xbc/4] = 1;
		boost_on = 1;
	}
	boost_end = now + BOOST_TAIL;
	while(jingle_on && A->audio_queued()<28 && n<8){
		u32 left = jingle_len - jingle_pos, take = (left<2352)? left : 2352;
		memcpy(sector, jingle+jingle_pos, take);
		if(take<2352)
			memset(sector+take, 0, 2352-take);
		if(A->fill_audio_buffer(sector)<0)
			break;
		jingle_pos += take;
		n += 1;
		jingle_alone += 1;
		if(jingle_pos>=jingle_len)
			jingle_on = 0;
	}
	return jingle_on;
}


static void flush_unlocks(void)
{
	FIL fp;
	char *p = line, *e;
	int i;
	u32 min = (A->ticks() - load_tick) / (100*60);

	if(pending_n==0)
		return;
	for(i=0; i<pending_n; i++){
		int l = slen(game_name);
		memcpy(p, game_name, l);
		p += l;
		*p++ = '\t';
		e = utoa_end(pending[i], p+10);
		l = slen(e);
		memcpy(p, e, l);
		p += l;
		*p++ = '\t';
		e = utoa_end(min, p+10);
		l = slen(e);
		memcpy(p, e, l);
		p += l;
		*p++ = '\t';
		e = utoa_end(points_of(pending[i]), p+10);   // the points, for the menu's figures (2026-10-27)
		l = slen(e);
		memcpy(p, e, l);
		p += l;
		*p++ = '\n';
		A->printk("ra: unlocked %d (%d min)\n", pending[i], min);
	}
	A->fs_lock();
	if(A->f_open(&fp, unlock_path, FA_OPEN_APPEND|FA_WRITE)==FR_OK){
		UINT n;
		A->f_write(&fp, line, p-line, &n);
		A->f_close(&fp);
	}else{
		A->printk("ra: could not write %s\n", unlock_path);
	}
	A->fs_unlock();
	unlocks_done += pending_n;
	pending_n = 0;
	A->led_event(LEDEV_OK);
	jingle_start();
}

/******************************************************************************/
// The header's calls

static void ra_stop(void)
{
	loaded = 0;
	jingle_on = 0;
	boost_on = 0;
	STAT[0xbc/4] = 0;
	if(A)
		*A->mix_hook = NULL;
}


static int ra_init(const RA_API *api)
{
	memset(Image$$RA$$ZI$$Base, 0, Image$$RA$$ZI$$Limit - Image$$RA$$ZI$$Base);
	A = api;
	heap_lo = (char*)(((u32)Image$$RA$$ZI$$Limit + 7) & ~7u);
	heap_hi = (char*)RA_END;
	dtcm_top();
	heap_reset();
	return 0;
}


// SSCMD_LOADDISC: the game's set and the user's unlocks; the watch list. 0 = watching.
static int ra_load(void)
{
	FIL fp;
	int r;

	ra_stop();
	heap_reset();
	lean = NULL;
	memset(sh_key, 0, sizeof(sh_key));
	sh_count = 0;
	memset(val, 0, sizeof(val));
	pending_n = 0;
	read_pos = 0;
	skipping = 0;
	frames_done = overruns = unlocks_done = 0;
	jingle_len = 0;
	jingle_mixed = jingle_alone = jingle_peak = 0;
	jingle_test = boost_on = 0;
	STAT[0xbc/4] = STAT[0xc0/4] = STAT[0xc4/4] = 0;      // the boost: not asked; the hook's count and readings
	STAT[0xc8/4] = STAT[0xcc/4] = 0;
	ach_total = ach_active = unlocked_n = ent_n = word_n = 0;
	ach_full = ach_dropped = ach_slow = 0;
#ifdef RA_COMPILER
	drop_n = slow_n = full_n = 0;
#endif
	first_err = 0;
	locks_dropped = bits_folded = 0;
	game_name[0] = user_id[0] = 0;

	A->fs_lock();
	r = parse_launch();
	if(r){
		A->fs_unlock();
		stat_load(-1);
		return -1;                                         // not a game from the list
	}
	scopy(unlock_path, "/SAROO/", sizeof(unlock_path));
	if(!streq(user_id, "u0")){
		scopy(unlock_path+7, "users/", sizeof(unlock_path)-7);
		scopy(unlock_path+13, user_id, sizeof(unlock_path)-13);
		scopy(unlock_path+slen(unlock_path), "/", 2);
	}
	scopy(unlock_path+slen(unlock_path), "achievements.txt", sizeof(unlock_path)-slen(unlock_path));
	scopy(set_path, "/SAROO/ra/", sizeof(set_path));
	scopy(set_path+10, game_name, sizeof(set_path)-10-4);
	scopy(set_path+slen(set_path), ".txt", 5);

	// a test switch from the card, any game (devdocs/12): with ra/nohook the set loads and
	// work() runs, but the watch list says RA_FLAG_OFF, so the hook stays out; it tells the
	// hook and the module apart (Dragon Force, 2026-10-29)
	test_nohook = (A->f_open(&fp, "/SAROO/ra/nohook", FA_READ)==FR_OK);
	if(test_nohook)
		A->f_close(&fp);
#ifdef RA_COMPILER
	// rcheevos parses into the arena, where any set fits whole, and the compact form goes
	// on-chip; with an empty ra/nolean on the card, the old way: rcheevos on-chip, cheapest first
	// until it's full, and rcheevos evaluating (a test switch, devdocs/15)
	use_lean = (A->f_open(&fp, "/SAROO/ra/nolean", FA_READ)!=FR_OK);
	if(!use_lean)
		A->f_close(&fp);
	in_arena = use_lean;
	rc_runtime_init(&runtime);
	if(use_lean)
		ix_start();
	read_unlocks();
	r = load_set();
	ix_stop();
	if(r<0){
		A->fs_unlock();
		A->printk("ra: no set for %s\n", game_name);
		stat_load(-2);
		return -2;
	}
	A->printk("ra: %s, user %s: %d achievements, %d unlocked, %d activated (%d no room)\n",
	          game_name, user_id, ach_total, unlocked_n, ach_active, ach_full);
	if(ach_active==0){
		A->fs_unlock();
		stat_load((first_err)? -5 : -3);                   // every one rejected, or all unlocked
		return -3;
	}
	r = build_watch();
	if(r<0){
		A->fs_unlock();
		A->printk("ra: the set can't be served (%d; %d words, %d entries)\n", r, word_n, ent_n);
		stat_load(-4);
		return -4;
	}
	// the hook's time a frame is the game's lost, and Dragon Force's streamed movie stops past
	// about 1.5 ms of it (devdocs/12): with every achievement loaded its list grew from 12
	// pointer-read entries to 212 and the movie froze with its audio looping (2026-10-30 13:45).
	// So the list is held to a budget of the hook's variable cost, a word ~2.5 us (Dragon Force's
	// 317 words took 0.81 ms) and an entry ~5 us: the biggest achievements go, one at a time,
	// until it fits. The old list of Dragon Force, which ran, costs 0.86 ms by this measure.
	while(use_lean && runtime.trigger_count>1 && hook_cost() > hook_budget){
		if(slow_n<64)
			slow_ids[slow_n++] = runtime.triggers[runtime.trigger_count-1].id;
		rc_runtime_deactivate_achievement(&runtime, runtime.triggers[runtime.trigger_count-1].id);
		ach_active -= 1;
		ach_slow += 1;
		if(build_watch()<0){
			A->fs_unlock();
			stat_load(-4);
			return -4;
		}
	}
	// the compact form, from what rcheevos parsed (lean.c). No room for it even compact: the
	// biggest achievements go, a fiftieth at a time (Ogre Battle's 208 KB is the card's biggest,
	// in 220 KB of blocks), and the watch list is made again without them. rcheevos's structures
	// stay in the arena, unused from here (the PC check reads them).
	while(use_lean){
		int lr, k;
		heap_reset_onchip();
		lean = NULL;
		lr = lean_compile(&runtime, lean_cb, NULL, (void*)RA_SCRATCH_MCU, RA_SCRATCH_END-RA_SCRATCH_MCU, &lean);
		if(lr==LEAN_OK)
			break;
		lean = NULL;
		if(lr!=LEAN_E_NOMEM || runtime.trigger_count<2){
			A->fs_unlock();
			A->printk("ra: the set can't be compiled (%d)\n", lr);
			stat_load(-6);
			return -6;
		}
		k = (runtime.trigger_count+49)/50;
		while(k-- && runtime.trigger_count){
			rc_runtime_deactivate_achievement(&runtime, runtime.triggers[runtime.trigger_count-1].id);
			ach_active -= 1;
			ach_full += 1;
		}
		if(build_watch()<0){
			A->fs_unlock();
			stat_load(-4);
			return -4;
		}
	}
	in_arena = 0;
	// the blob as the card will carry it (leanc.exe writes it), loaded back as the MCU loads
	// it: lean_load() lays the pieces out as the compiler did, so this is what the check runs
	if(use_lean){
		BLOBRD br;
		if(blob_pack()<0){
			A->fs_unlock();
			A->printk("ra: the blob doesn't fit its buffer\n");
			stat_load(-8);
			return -8;
		}
		heap_reset_onchip();
		lean = NULL;
		br.p = (const char*)RA_BLOB_BUF;
		br.len = blob_len;
		br.at = 0;
		r = blob_load(blob_io_mem, &br);
		if(r<0){
			A->fs_unlock();
			A->printk("ra: the blob doesn't load back (%d)\n", r);
			stat_load(r);
			return r;
		}
	}
#else
	// the set as the PC compiled it: /SAROO/ra/<game>.lean, into the on-chip heap
	{
		FIL bf;
		scopy(set_path+slen(set_path)-4, ".lean", 6);
		if(A->f_open(&bf, set_path, FA_READ)!=FR_OK){
			A->fs_unlock();
			A->printk("ra: no compiled set for %s (%s)\n", game_name, set_path);
			stat_load(-2);
			return -2;
		}
		r = blob_load(blob_io_file, &bf);
		A->f_close(&bf);
		if(r<0){
			A->fs_unlock();
			A->printk("ra: %s: the compiled set %s (%d)\n", game_name, (r==-3)? "is all unlocked" : (r==-7)? "doesn't fit" : "can't be read", r);
			stat_load(r);
			return r;
		}
	}
	A->printk("ra: %s, user %s: %d achievements, %d unlocked, %d compiled\n", game_name, user_id, ach_total, unlocked_n, tab_n);
#endif
	// the log: the hook's install writes its header; until then there's nothing to read
	*(volatile u32*)(RA_LOG_MCU+4) = 0;
	*(volatile u32*)(RA_LOG_MCU+0) = 0;
	// the jingle
	if(A->f_open(&fp, "/SAROO/ra/unlock.pcm", FA_READ)==FR_OK){
		UINT n = 0;
		A->f_read(&fp, jingle, RA_JINGLE_MAX, &n);
		A->f_close(&fp);
		jingle_len = n & ~3u;
		for(n=0; n<jingle_len; n+=2){
			int v = *(short*)(jingle+n);
			if(v<0)
				v = -v;
			if((u32)v>jingle_peak)
				jingle_peak = v;
		}
	}
	// a test from the card (devdocs/12): the jingle plays JINGLE_TEST_AT after the game loads, as
	// at an unlock, so the sound path can be checked without earning one
	if(A->f_open(&fp, "/SAROO/ra/jingle_test", FA_READ)==FR_OK){
		A->f_close(&fp);
		jingle_test = 1;
	}
	A->fs_unlock();
	A->printk("ra: %d watched (%d dropped, %d over the hook's budget, %d pause locks taken out, %d bit conditions folded), %d words and %d entries watched (hook ~%d us), jingle %d bytes (peak %d%s), heap %d KB used (%d at most)\n",
	          ach_active, ach_dropped, ach_slow, locks_dropped, bits_folded, word_n, ent_n, hook_cost()/10, jingle_len, jingle_peak, (jingle_test)? ", test" : "", heap_used/1024, heap_peak/1024);
	if(lean){
		const LEAN_STATS *ls = lean_stats(lean);
#ifdef RA_COMPILER
		A->printk("ra: compact: %d bytes on-chip (%d conditions in %d groups, %d once shared; %d reads, %d expressions, %d steps; %d counters, %d bits; %d left out), the arena %d KB at most, the pool index %d+%d%s, the blob %d bytes\n",
		          ls->bytes, ls->conditions, ls->groups, ls->groups_unique, ls->nodes_plain, ls->nodes_expr, ls->steps, ls->counters, ls->bits, ach_full, arena_peak/1024,
		          ix_plain_n, ix_mod_n, (ix_plain_n>=IX_PLAIN_SLOTS/2 || ix_mod_n>=IX_MOD_SLOTS/2)? " (full: scanned)" : "", blob_len);
#else
		A->printk("ra: compact: %d bytes on-chip (%d conditions in %d groups, %d once shared; %d reads, %d expressions, %d steps; %d counters, %d bits; %d the hook can't serve, %d over its budget, %d no room)\n",
		          ls->bytes, ls->conditions, ls->groups, ls->groups_unique, ls->nodes_plain, ls->nodes_expr, ls->steps, ls->counters, ls->bits, ach_dropped, ach_slow, ach_full);
#endif
	}
	load_tick = A->ticks();
	loaded = 1;
	stat_load(0);
	return 0;
}


// main_task's loop: the log replayed; 1 when there's more at once.
static int ra_work(void)
{
	volatile u32 *log = (volatile u32*)RA_LOG_MCU;
	u32 written, w2;
	int budget = 600;

	if(!loaded)
		return 0;
	if(log[1]!=RA_LOG_MAGIC)
		return jingle_tick();
	written = log[0];
	w2 = log[0];
	if(written!=w2)
		return 1;                                          // being written: next turn
	if(written - read_pos > RA_LOG_RECORDS - 100){
		overruns += 1;
		read_pos = written - (RA_LOG_RECORDS - 100);
		skipping = 1;
		A->printk("ra: log overrun %d\n", overruns);
	}
	while(read_pos!=written && budget--){
		u32 slot = read_pos % RA_LOG_RECORDS;
		u32 head = log[RA_LOG_HDR/4 + slot*2], value = log[RA_LOG_HDR/4 + slot*2 + 1];
		read_pos += 1;
		if(skipping){
			if((head>>16)==RA_LOG_END)
				skipping = 0;
			continue;
		}
		apply(head, value);
	}
	flush_unlocks();
	jingle_tick();
	stat_counters();
	return (read_pos!=written);
}


__attribute__((section("rahead"), used))
const RA_HEAD ra_head = {RA_MAGIC, RA_VERSION, ra_init, ra_load, ra_work, ra_stop};

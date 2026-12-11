/*
 * RetroAchievements, local (devdocs/12-achievements.md): the per-frame hook.
 *
 * While a game runs, after its own VBlank handler each frame, read what the set's conditions
 * look at (the watch list the MCU left in RA_WATCH at SSCMD_LOADDISC) and log what changed
 * into RA_LOG, a ring in cartridge SDRAM the MCU's module replays into rcheevos (ra_hook.h has
 * both layouts). read_1st() (game_load.c) installs it when the block is there and the game
 * boots with the BIOS's vector table; ra_hook_s.S holds the wrappers in vectors 0x40 and 0x41
 * (V-blank-in and -out), which run the game's handler first and then the frame, also in
 * ra_hook_s.S since 2026-10-29 23:48 (it does what ra_runs.h's rr_frame(), rr_refresh() and
 * re_frame() do; the C frame's code, fetched from the cartridge every frame, took about 1 ms of
 * its 1.59 and Dragon Force's opening movie stuck). This file is the install, and the rare
 * work the frame calls: ra_boost() and ra_arith(). The BIOS's set/get system-interrupt entries
 * (0x06000310/0x314) are wrapped too, so whatever the BIOS or the game sets in those vectors
 * later goes to the end of the chain and reads back as set.
 *
 * Everything here runs in an interrupt, from cartridge SDRAM: nothing in work RAM, no mailbox,
 * no printing (only the install prints). Memory is read through the uncached mirrors
 * (0x20200000, 0x26000000): what a game DMAs into work RAM never enters the SH-2's cache.
 */

#include "main.h"
#include "ra_hook.h"

/******************************************************************************/

// the wrappers (ra_hook_s.S), and the handlers they go on to (.bss: zeroed at every start)
void ra_vbi_entry(void);
void ra_vbo_entry(void);
u32 ra_vbi_next, ra_vbo_next;

#define VEC_VBI   (*(volatile u32*)0x06000100)       // vector 0x40
#define VEC_VBO   (*(volatile u32*)0x06000104)       // vector 0x41
#define BIOS_SETSINT (*(volatile u32*)0x06000310)    // SYS_SETSINT: writes VBR + num*4
#define BIOS_GETSINT (*(volatile u32*)0x06000314)    // SYS_GETSINT

static void (*bios_setsint)(u32 num, void *func);
static void *(*bios_getsint)(u32 num);

// The hook's state (native, read uncached). ra_hook_s.S has these offsets (S_FRAME...): keep
// them the same.
typedef struct {
	u32 frame;                       // +0  frames logged
	u32 ptr;                         // +4  the next record's slot (its uncached address)
	u32 written;                     // +8  records written (the log header's copy)
	u32 count;                       // +12 entries
	u32 words;                       // +16 plain words (RA_WORDS)
	u32 runs;                        // +20 ... in runs (ra_runs.h)
	u32 rnext;                       // +24 the next number to log though unchanged (rr_refresh())
	u32 first;                       // +28 1: everything goes out (the first frame)
	u32 vbo;                         // +32 1: V-blank-out ticked since the last V-blank-in
	u32 boost_on;                    // +36 the CD level held up (ra_boost())
	u32 max_ticks;                   // +40 the longest frame, FRT ticks
}RA_STATE;

#define STATE   ((RA_STATE*)(RA_WATCH_ADDR+RA_WATCH_STATE))

// little-endian words in SDRAM (the MCU's), read and written whole
static inline __attribute__((always_inline)) u32 ld(u32 addr)
{
	return __builtin_bswap32(*(volatile u32*)addr);
}

static inline __attribute__((always_inline)) void st(u32 addr, u32 v)
{
	*(volatile u32*)addr = __builtin_bswap32(v);
}

/******************************************************************************/
// The rare work the frame (ra_hook_s.S) calls, as a C function: r0-r7, MACH, MACL and PR its to
// use, r8-r14 kept

// An ARITH entry's DIV and MOD (the frame does the other operations itself)
u32 ra_arith(u32 v, u32 op, u32 c)
{
	switch(op){
	case RA_OP_ADD:     return v + c;
	case RA_OP_SUB:     return v - c;
	case RA_OP_MULT:    return v * c;
	case RA_OP_DIV:     return (c)? v / c : 0;
	case RA_OP_AND:     return v & c;
	case RA_OP_XOR:     return v ^ c;
	case RA_OP_MOD:     return (c)? v % c : 0;
	case RA_OP_SUBFROM: return c - v;
	default:            return 0;
	}
}


// The SCSP's CD-DA input (EXTS0/1, left/right) is mixed with EFSDL16/17 and EFPAN16/17, which
// are the low byte of slot 16's and slot 17's register 0x16 (0x25B00216, 0x25B00236: EFSDL in
// bits 7-5, 7 = 0 dB; EFPAN in bits 4-0; the high byte is those slots' own DISDL/DIPAN, left
// alone): the SCSP manual's CD-DA route, and Sega's note on CD-DA level (E0H there is 0 dB, the
// sound driver's CD-DA Level command sets it; a first build wrote 0x25B00460, which isn't it).
// The game's sound driver sets them for a track and has them down between tracks, where the
// MCU's unlock jingle, played into the CD-audio path with no track going, was silent (Astal,
// 2026-10-26). While the MCU asks (RA_STAT +BC: the jingle alone), they're held at 0 dB with
// their pans kept, and put back after unless the game wrote them meanwhile (its setting then
// stands). For the Achievements app: +C0 the count, +C4 the words as found, +C8 as read back
// right after the write, +CC as found at the restore (left<<16 | right each). The frame calls
// this when what the MCU asks and boost_on differ.
#define SCSP_CD_L   REG16(0x25B00216)
#define SCSP_CD_R   REG16(0x25B00236)
#define CD_FULL(w)  (((w) & 0xff1f) | 0x00e0)
static u32 boost_count;              // (.bss)
static u16 boost_l, boost_r;         // the registers as found
void ra_boost(void)
{
	RA_STATE *s = STATE;
	u32 want = ld(RA_WATCH_ADDR+RA_STAT+0xbc);

	if(want && !s->boost_on){
		boost_l = SCSP_CD_L;
		boost_r = SCSP_CD_R;
		SCSP_CD_L = CD_FULL(boost_l);
		SCSP_CD_R = CD_FULL(boost_r);
		s->boost_on = 1;
		boost_count += 1;
		st(RA_WATCH_ADDR+RA_STAT+0xc0, boost_count);
		st(RA_WATCH_ADDR+RA_STAT+0xc4, ((u32)boost_l<<16) | boost_r);
		st(RA_WATCH_ADDR+RA_STAT+0xc8, ((u32)SCSP_CD_L<<16) | SCSP_CD_R);
	}else if(!want && s->boost_on){
		u16 l = SCSP_CD_L, r = SCSP_CD_R;

		st(RA_WATCH_ADDR+RA_STAT+0xcc, ((u32)l<<16) | r);
		if(l==CD_FULL(boost_l))
			SCSP_CD_L = boost_l;
		if(r==CD_FULL(boost_r))
			SCSP_CD_R = boost_r;
		s->boost_on = 0;
	}
}

/******************************************************************************/
// The install's half of ra_runs.h: the plain words sorted into runs and the entries packed, into
// the hook's own arrays (read uncached by the frame, as the game's memory: the cached window
// pushed the game's lines out of the 4 KB cache, Dragon Force's ~4.4 KB a frame, until 2026-10-29
// 18:05). The MCU's list and entries (little-endian) are read once, here.
#define RR_INSTALL_ONLY
#define RR_KEYS         ((u32*)(RA_WORDS_ADDR+RA_WORDS_RUNH))
#define RR_RUN32        RR_KEYS
#define RR_STREAM       ((u16*)(RA_WORDS_ADDR+RA_WORDS_STREAM))
#define RR_BLKS         ((u32*)(RA_WORDS_ADDR+RA_WORDS_BLKS))
#define RR_IDX          ((u16*)(RA_WORDS_ADDR+RA_WORDS_IDX))
#define RR_WORDADDR(k)  ld(RA_WORDS_ADDR + (k)*4)
#define RE_ENT          ((u32*)(RA_WORDS_ADDR+RA_WORDS_ENT))
#define RE_LAST         ((u32*)(RA_WORDS_ADDR+RA_WORDS_ELAST))
#define RE_PREV         ((u32*)(RA_WORDS_ADDR+RA_WORDS_EPREV))
#define RE_PRIOR        ((u32*)(RA_WORDS_ADDR+RA_WORDS_EPRIOR))
#define RE_SRC(i, k)    ld(RA_WATCH_ADDR + RA_WATCH_ENTRIES + (i)*16 + (k)*4)
#include "ra_runs.h"


/******************************************************************************/
// The BIOS's set/get system interrupt, for the two vectors of the master's table: the BIOS
// sets the vector as it would (the handler given, or for 0 its own default: the dispatcher
// that calls what SYS_SETUINT registered), the wrapper goes on to that and goes back in the
// vector, and reading it back gives what the BIOS set. Until 2026-10-29 a 0 went back to what
// the vector held at the install, the BIOS's boot-time handler (read_1st() runs inside its
// boot): Dragon Force, whose V-blank code is all SYS_SETUINT's, would never have it called,
// and it froze after the SEGA screen (it runs without the hook). A call from the slave (its
// own table, VBR 0x06000400) goes by.

static int on_master(void)
{
	u32 vbr;

	__asm__ volatile("stc vbr,%0" : "=r"(vbr));
	return vbr==0x06000000;
}


static void ra_setsint(u32 num, void *func)
{
	if(num==0x40 && VEC_VBI==(u32)ra_vbi_entry && on_master()){
		bios_setsint(num, func);
		ra_vbi_next = VEC_VBI;
		VEC_VBI = (u32)ra_vbi_entry;
		return;
	}
	if(num==0x41 && VEC_VBO==(u32)ra_vbo_entry && on_master()){
		bios_setsint(num, func);
		ra_vbo_next = VEC_VBO;
		VEC_VBO = (u32)ra_vbo_entry;
		return;
	}
	bios_setsint(num, func);
}


static void *ra_getsint(u32 num)
{
	if(num==0x40 && VEC_VBI==(u32)ra_vbi_entry && on_master())
		return (void*)ra_vbi_next;
	if(num==0x41 && VEC_VBO==(u32)ra_vbo_entry && on_master())
		return (void*)ra_vbo_next;
	return bios_getsint(num);
}

/******************************************************************************/

// read_1st(), after the patches, before the game starts: the hook, if the MCU left a watch
// list (RA_WATCH) and the game boots with the BIOS's vector table.
void ra_hook_install(void)
{
	RA_STATE *s = STATE;
	u32 vbr, count, words, flags;
	int runs;

	if(ld(RA_WATCH_ADDR)!=RA_WATCH_MAGIC){                 // (an older module's "RAWL" list too)
		st(RA_WATCH_ADDR+RA_STAT+0x60, (u32)-1);
		return;
	}
	count = ld(RA_WATCH_ADDR+4);
	flags = count >> 16;
	count &= 0xffff;
	words = ld(RA_WATCH_ADDR+8);
	if((count==0 && words==0) || count>RA_WATCH_MAX || words>RA_WORDS_MAX || (flags & RA_FLAG_OFF)){
		st(RA_WATCH_ADDR+RA_STAT+0x60, (u32)-2);
		return;
	}
	__asm__ volatile("stc vbr,%0" : "=r"(vbr));
	if(vbr!=0x06000000){
		printk("ra_hook: VBR %08x, not installed\n", vbr);
		st(RA_WATCH_ADDR+RA_STAT+0x60, (u32)-3);
		return;
	}

	runs = rr_build(words);                                // the words in runs (ra_runs.h)
	if(runs<0){
		printk("ra_hook: %d words in too many runs, not installed\n", words);
		st(RA_WATCH_ADDR+RA_STAT+0x60, (u32)-2);
		return;
	}

	re_build(count);                                       // the entries packed, their values 0

	memset(s, 0, sizeof(*s));
	s->ptr = RA_LOG_ADDR + RA_LOG_HDR;
	s->count = count;
	s->words = words;
	s->runs = runs;
	s->first = 1;
	// the log: empty, its header for the MCU
	st(RA_LOG_ADDR+0x00, 0);
	st(RA_LOG_ADDR+0x04, RA_LOG_MAGIC);
	st(RA_LOG_ADDR+0x08, 0);
	st(RA_LOG_ADDR+0x0c, 0);
	st(RA_LOG_ADDR+0x10, 0);
	st(RA_LOG_ADDR+0x14, words + count);
	st(RA_LOG_ADDR+0x1c, 0);
	st(RA_WATCH_ADDR+RA_STAT+0xd0, 0);                     // (a plain frame's parts: none yet)
	st(RA_WATCH_ADDR+RA_STAT+0xd4, 0);
	st(RA_WATCH_ADDR+RA_STAT+0xd8, 0);

	ra_vbi_next = VEC_VBI;
	ra_vbo_next = VEC_VBO;
	bios_setsint = (void*)BIOS_SETSINT;
	bios_getsint = (void*)BIOS_GETSINT;
	BIOS_SETSINT = (u32)ra_setsint;
	BIOS_GETSINT = (u32)ra_getsint;
	VEC_VBI = (u32)ra_vbi_entry;
	VEC_VBO = (u32)ra_vbo_entry;
	st(RA_LOG_ADDR+0x18, 1);
	st(RA_WATCH_ADDR+RA_STAT+0x60, 1);
	printk("ra_hook: %d words in %d runs, %d entries, vectors %08x %08x\n", words, runs, count, ra_vbi_next, ra_vbo_next);
}

/*
 * RetroAchievements, local (devdocs/12-achievements.md): the per-frame hook's two blocks in
 * cartridge SDRAM, shared with the MCU's module (Firm_MCU/RA/ra.h carries the same numbers:
 * change both) and read by the Achievements app. Words are little-endian in SDRAM (LE32), as
 * the per-game config words are.
 *
 * RA_WATCH, written by the MCU at SSCMD_LOADDISC: what to read each frame. RA_LOG, written by
 * the hook (ra_hook.c): each frame's changed values, in a ring the MCU reads.
 *
 * RA addresses are RetroAchievements' Saturn ones: 0x000000-0x0FFFFF low work RAM (the real
 * 0x00200000), 0x100000-0x1FFFFF high work RAM (0x06000000).
 */

#ifndef _RA_HOOK_H_
#define _RA_HOOK_H_

#define RA_WATCH_ADDR    0x223ea000      // 8 KB
#define RA_WATCH_MAGIC   0x32574152      // "RAW2": the block is there (the MCU clears it otherwise). "RAWL"
                                         // until 2026-10-29: one list of 300, plain words with the rest
#define RA_WATCH_MAX     300             // entries (kinds 1-7: the pointer chains' reads and sums, runs' heads)
#define RA_WATCH_ENTRIES 0x10            // +0x10: RA_WATCH_MAX entries of 16 bytes (the hook packs them, ra_runs.h)
#define RA_WATCH_STATE   0x1d00          // the hook's state (RA_STATE in ra_hook.c, native)
// (+0x1300 and +0x1800 held the hook's entry values until 2026-10-29: in RA_WORDS since)
#define RA_STAT          0x1f00          // a status block for the Achievements app's diagnostics (below)
// +0 u32 magic; +4 u16 entries; +6 u16 flags (RA_FLAG_*); +8 u32 words (RA_WORDS); +C reserved;
// then the entries
//
// RA_WORDS: the plain words, the common case, apart (2026-10-29: Dragon Force needs 530 of them;
// as entries each cost five cartridge accesses a frame). In the menu's idle SDRAM after the
// manual cover (MAN_COVER_ADDR's 72 KB end there) and below the About text.
#define RA_WORDS_ADDR    0x223e2000      // 24 KB, to 0x223e8000
#define RA_WORDS_MAX     1536
// The hook's own (ra_runs.h; native, read uncached since 2026-10-29 18:05: no lines of the game's
// cache taken):
#define RA_WORDS_RUNH    0x1800          // each run's hash (768 u32; at the install the sort's room with
                                         // RA_WORDS_STREAM's, 1,536 u32, and the runs before they're packed)
#define RA_WORDS_STREAM  0x2400          // the runs, two bytes each (or six: RR_ESC), 1,536 u16 at most
#define RA_WORDS_ELAST   0x3000          // each entry's value as last logged (300 u32)
#define RA_WORDS_BLKH    0x3500          // each block's hash (96 u32)
#define RA_WORDS_BLKS    0x44c0          // where each block starts (96 x 2 u32; past the MCU's +0x4000-+0x44B0)
#define RA_WORDS_ENT     0x3680          // the entries packed, 8 bytes each (300)
#define RA_WORDS_IDX     0x4800          // each run's words' numbers in the list (1,536 u16)
#define RA_WORDS_EPREV   0x5400          // each entry's value the frame before (300 u32; for INDIRECT_PREV)
#define RA_WORDS_EPRIOR  0x5900          // each entry's value before its last change (300 u32; for INDIRECT_PRIOR)
// +0: the words' RA addresses, u32 each (4-aligned; the MCU's); the hook reads them at its
// install, into runs of adjacent words (ra_runs.h: until 2026-10-29 it read each word's
// address and its last value every frame, and Dragon Force's opening movie starved). In the
// log, word w is record entry w and entry e is entry words+e. +0x4000-+0x44B0: the MCU's own
// (each entry's value the frame before, as it replays the log). +0x6000-+0x8000: the hook's own
// stack for V-blank-out's C code (ra_hook_s.S carries the number), growing down.
#define RA_HOOK_STACK    0x023e8000      // its top, cached (2026-10-29: Dragon Force froze on its own stack)

// The status block at RA_WATCH_ADDR+RA_STAT (little-endian), kept after the game so the app can
// show it: the MCU's module writes +0..+5F at its load() and keeps the counters up; the App
// writes +64 and clears +60 at SSCMD_LOADDISC; the hook writes +60 when read_1st() calls it.
//   +00 magic "RAST"      +04 i32 load: 0 watching, -1 no launch line, -2 no set file, -3 nothing
//   left to unlock, -4 the set can't be served   +08 achievements  +0C active  +10 unlocked at
//   load  +14 watch entries  +18 frames replayed  +1C overruns  +20 unlocks this session
//   +24 records read  +28 jingle bytes  +2C heap KB  +30 the game (32 chars)  +50 the user (16)
//   +60 i32 the hook: 1 installed, -1 no list, -2 off, -3 VBR elsewhere, 0 not reached
//   +64 i32 the App: 0 module loaded, -1 no mcura.bin, -2 another version, -3 the last game's
//            work() never returned (nothing loaded over it), -9 not attempted
//   +68 i32 the first achievement rcheevos rejected: its error (0 none; load -5: all of them);
//   +6C its error text (32 chars); +8C the start of its condition string (32 chars)
//   +B0 u32 the jingle's sectors summed into the game's track (the music halved under it);
//   +B4 u32 its sectors queued alone (no track playing); +B8 u32 its loudest sample as loaded;
//   +BC u32 1 while the hook is to hold the SCSP's CD level up (the jingle playing alone);
//   +C0 u32 times the hook did (its count since the menu started); +C4 u32 the SCSP's CD-DA
//   level words as found (slot 16's and slot 17's register 0x16, left<<16 | right: EFSDL16/17
//   in bits 7-5, EFPAN in 4-0); +C8 the same read back right after the write; +CC as found at
//   the restore; +D0 u32 the hook, a plain frame's parts in FRT ticks (2026-10-29): +D0 from the
//   start of its work to the words' end, +D4 the refresh and the entries, +D8 u32 the words'
//   records
#define RA_STAT_MAGIC    0x54534152      // "RAST"

#define RA_FLAG_OFF      0x0001          // the hook stays out (a game it upsets: ra = 0)

#define RA_LOG_ADDR      0x223ec000      // 12 KB
#define RA_LOG_MAGIC     0x474c4152      // "RALG"
#define RA_LOG_HDR       0x20            // the header, then RA_LOG_RECORDS records of 8 bytes, a ring
#define RA_LOG_RECORDS   1500
#define RA_LOG_END       0xffff          // a record's entry number for the frame's end
// The header: +0 u32 records written so far (written last each frame: what it counts is
// complete), +4 u32 magic, +8 u32 frames logged, +C u32 the last frame's reads in FRT ticks,
// +10 u32 the most, +14 u32 entries (words and entries), +18 u32 installed (1 once the hook is in
// the vectors), +1C u32 the FRT's clock divider (8, 32 or 128 of the CPU's clock; the game's
// setting), so the app can tell the ticks in time.
// A record: u32 (entry<<16)|(frame&0xffff), u32 the value; entry RA_LOG_END ends a frame, its
// value the whole frame number. Record n is at +0x20 + (n % RA_LOG_RECORDS)*8.

// RetroAchievements sees the Saturn's memory with the two bytes of every 16-bit word swapped
// (the emulator its sets are made with keeps RAM that way): RA's byte at address x is the real
// byte at x^1, so an RA 16-bit little-endian read at an even address is the real big-endian
// halfword, and a 32-bit one has the halves swapped (the real word 0603813C reads 813C0603).
// Kinds 1 and 3 read bytes in RA's order; kind 0 hands over the real word and the MCU swaps.
//
// An entry (16 bytes, little-endian): u32 a, u32 c, u8 kind, u8 size, u8 op, u8 pad, u32 reserved.
//   kind 0 (WORD):     the 32-bit word at RA address a (4-aligned), as read: big-endian, the
//                      byte at a first. The plain words (RA_WORDS) are read so; no entry has it
//                      since 2026-10-29.
//   kind 1 (READ):     the value rcheevos would read at RA address a with size (a chain's base)
//   kind 2 (ARITH):    val[a] op c, unsigned 32-bit (a: an earlier entry's number)
//   kind 3 (INDIRECT): the value read with size at RA address val[a]+c (a pointer chain); 0
//                      outside work RAM
//   kind 4 (INDIRECT_PREV): the same at prev[a]+c, entry a's value the frame before: a pointer
//                      read as a delta (I:d0x..., NiGHTS's Gillwing; 2026-10-29). 0 the first
//                      frame, as rcheevos's delta.
// Entries only refer to earlier ones, so one pass in order evaluates them all.
#define RA_KIND_WORD     0
#define RA_KIND_READ     1
#define RA_KIND_ARITH    2
#define RA_KIND_INDIRECT 3
#define RA_KIND_INDIRECT_PREV 4
#define RA_KIND_RUN      5               // a run's head (2026-10-30): the op byte's count of entries after it
                                         // are INDIRECT 8-bit reads through a at c, c+1, ...; its own value
                                         // the hash of the words covering them, never logged (ra_runs.h)
// sizes (kinds 1 and 3): the bytes at the address, assembled
#define RA_KIND_INDIRECT_PRIOR 6         // the read at the parent's prior value (2026-10-30: rcheevos's prior, the
                                         // value before its last change; Tactics Ogre's I:p0x...): kept per parent
#define RA_KIND_PAST     7               // entry a's value the frame before (c 0) or before its last change (c 1):
                                         // a delta or prior under arithmetic (Tactics Ogre's I:d0x...*108, I:p0x...*108)
#define RA_SIZE_8        0
#define RA_SIZE_16       1               // little-endian, as rcheevos reads
#define RA_SIZE_24       2
#define RA_SIZE_32       3
#define RA_SIZE_16BE     4
#define RA_SIZE_24BE     5
#define RA_SIZE_32BE     6
// ops (kind 2): val op c
#define RA_OP_ADD        0
#define RA_OP_SUB        1               // val - c
#define RA_OP_MULT       2
#define RA_OP_DIV        3               // 0 when c is 0
#define RA_OP_AND        4
#define RA_OP_XOR        5
#define RA_OP_MOD        6               // 0 when c is 0
#define RA_OP_SUBFROM    7               // c - val

#endif

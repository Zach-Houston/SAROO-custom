/*
 * The MCU's achievements module (SAROO-custom, devdocs/12-achievements.md): a program of its
 * own, /SAROO/mcura.bin, which the App (Saturn/ra_app.c) loads into D2 SRAM2 at SSCMD_LOADDISC
 * and calls through the header at its start, as it does the video player (Video/ov.h). It
 * runs rcheevos on the change log the Saturn's hook writes (Firm_Saturn/ra_hook.h: the same
 * blocks, seen from the MCU here). Both sides include this file: RA_VERSION changes whenever
 * either side changes.
 */

#ifndef RA_H
#define RA_H

#include "ff.h"

#define RA_ADDR        0x30020000    // D2 SRAM2, then SRAM3: the file, its zeroed data, its heap
#define RA_FILE_MAX    0x18000       // the file (code and data) at most: 96 KB
#define RA_END         0x30048000    // SRAM3's end: the heap's limit
#define RA_MAGIC       0x41525653    // "SVRA"
#define RA_VERSION     1

// The hook's blocks in cartridge SDRAM, as the MCU sees them (Firm_Saturn/ra_hook.h has the
// Saturn's addresses and the full description; the numbers here must match it).
#define RA_WATCH_MCU     0x613ea000
#define RA_WATCH_MAGIC   0x32574152  // "RAW2" ("RAWL" until 2026-10-29: one list, plain words in it)
#define RA_WATCH_MAX     300         // entries: the pointer chains' reads and sums
#define RA_WATCH_ENTRIES 0x10        // the entries, 16 bytes each: u32 a, u32 c, u8 kind, size, op, pad, u32 0
                                     // (header: +0 magic, +4 entries | flags<<16, +8 words, +C 0)
#define RA_WORDS_MCU     0x613e2000  // the plain words' RA addresses (u32 each), apart (2026-10-29)
#define RA_WORDS_MAX     1536        // ... then the hook's (RA_WORDS_LAST, RA_WORDS_PREV in ra_hook.h)
#define RA_FLAG_OFF      0x0001
#define RA_STAT_MCU      (RA_WATCH_MCU+0x1f00)   // the status block (ra_hook.h): +0 magic, +4 load
#define RA_STAT_MAGIC    0x54534152  // result, +8 achievements, +C active, +10 unlocked, +14 entries,
                                     // +18 frames, +1C overruns, +20 unlocks, +24 records, +28 jingle,
                                     // +2C heap KB, +30 game, +50 user, +60 the hook's, +64 the App's,
                                     // +B0 the jingle's sectors summed into the track, +B4 queued alone,
                                     // +B8 its loudest sample as loaded, +BC 1 while the hook is to hold
                                     // the SCSP's CD level up (the jingle alone), +C0..+CC the hook's
#define RA_LOG_MCU       0x613ec000
#define RA_LOG_MAGIC     0x474c4152  // "RALG"
#define RA_LOG_HDR       0x20
#define RA_LOG_RECORDS   1500
#define RA_LOG_END       0xffff
#define RA_KIND_WORD     0
#define RA_KIND_READ     1
#define RA_KIND_ARITH    2
#define RA_KIND_INDIRECT 3
#define RA_KIND_INDIRECT_PREV 4     // the read at the parent's value the frame before (a delta pointer)
#define RA_KIND_RUN      5          // a run's head (2026-10-30): the op byte's count of entries after it are
                                    // INDIRECT 8-bit reads through a at c, c+1, ... (ra.c fold_runs(); the hook
                                    // hashes the bytes and skips them unchanged, Firm_Saturn/ra_runs.h)
#define RA_KIND_INDIRECT_PRIOR 6    // the read at the parent's prior value, the one before its last change (2026-10-30)
#define RA_KIND_PAST     7          // entry a's value the frame before (c 0) or before its last change (c 1): a delta or
                                    // prior under arithmetic, the chain going on from it (2026-10-30)
#define RA_SIZE_8        0
#define RA_SIZE_16       1
#define RA_SIZE_24       2
#define RA_SIZE_32       3
#define RA_SIZE_16BE     4
#define RA_SIZE_24BE     5
#define RA_SIZE_32BE     6
#define RA_OP_ADD        0
#define RA_OP_SUB        1
#define RA_OP_MULT       2
#define RA_OP_DIV        3
#define RA_OP_AND        4
#define RA_OP_XOR        5
#define RA_OP_MOD        6
#define RA_OP_SUBFROM    7

#define RA_JINGLE_MCU  0x61a00000    // the jingle, MCU-only SDRAM (above what a RAM-cart game reaches)
#define RA_JINGLE_MAX  0xd7500       // 5 s of 16-bit stereo 44.1 kHz (2 s until 2026-10-27: the user's fanfare is 4 s)
#define RA_ORDER_MCU   0x61ae0000    // the load's order of a set's achievements (8 KB; ra.c, 2026-10-30), after the jingle
#define RA_SCRATCH_MCU 0x61800000    // lean_compile()'s scratch while a set loads (lean.c, 2026-10-30): MCU-only SDRAM
#define RA_SCRATCH_END 0x61a00000    // above the 4 MB RAM cart's window, below the jingle: 2 MB
#define RA_ARENA_MCU   0x61b00000    // rcheevos's heap while a set loads (the arena): after the order, to the SDRAM's
#define RA_ARENA_END   0x62000000    // 16 MB; 5 MB (the biggest set on the card parses into 2.5 MB)

// The App's services, handed to init().
typedef struct {
	FRESULT (*f_open)(FIL *fp, const TCHAR *path, BYTE mode);
	FRESULT (*f_close)(FIL *fp);
	FRESULT (*f_read)(FIL *fp, void *buff, UINT btr, UINT *br);
	FRESULT (*f_write)(FIL *fp, const void *buff, UINT btw, UINT *bw);
	FRESULT (*f_lseek)(FIL *fp, FSIZE_t ofs);
	void (*fs_lock)(void);               // around any file call outside SSCMD_LOADDISC
	void (*fs_unlock)(void);
	void (*delay)(unsigned int ms);
	unsigned int (*ticks)(void);         // the RTOS tick count (100 Hz)
	int  (*fill_audio_buffer)(unsigned char *sector);   // a CD sector (2352 bytes) into the ring
	int  (*audio_queued)(void);          // sectors in the ring
	int  (*cd_audio_playing)(void);      // 1: disk_task is feeding a game's CD-audio track
	void (*led_event)(int ev);
	int  (*printk)(char *fmt, ...);
	int  (**mix_hook)(unsigned char *sector);   // the App's pointer: set, it's called with each
	                                     // sector queued, from disk_task (the jingle summed in)
}RA_API;

typedef struct {
	unsigned int magic, version;
	int  (*init)(const RA_API *api);     // once after loading: its zeroed data cleared, the table kept
	int  (*load)(void);                  // SSCMD_LOADDISC, a game loaded: its set, the user's unlocks,
	                                     // the watch list written; 0 = watching, <0 = nothing to do
	int  (*work)(void);                  // a turn from main_task's loop; 1: more to do at once
	void (*stop)(void);                  // the game is over (SSCMD_STARTUP), or load() failed
}RA_HEAD;

// The App's side (Saturn/ra_app.c)
void ra_game_loaded(void);               // SSCMD_LOADDISC, after load_disc()
void ra_reset(void);                     // SSCMD_STARTUP
int  ra_tick(void);                      // main_task's loop (video.c); 1: busy

#endif

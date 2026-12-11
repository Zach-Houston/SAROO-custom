/* tools/rachk (README.md): the MCU achievements module's load (Firm_MCU/RA/ra.c itself) on the
 * PC, for how much of each set fits: its hardware addresses pointed at buffers here, the App's
 * services (RA_API) given by stdio, the same rcheevos built as build_ra.sh builds it, 32-bit.
 *   pcrun.exe <heap bytes> <frames> <set.txt>...
 * ra_load() as at SSCMD_LOADDISC (user u0, nothing unlocked), then <frames> frames of
 * rc_runtime_do_frame() on the empty shadow; one tab-separated line per set (achievements,
 * activated, no room, dropped, watched, words+entries, heap used and peak, us a frame, ...).
 * PC_X=1: the heap in the MCU's four blocks, <heap bytes> the third (115,864 since 2026-10-30, the module without rcheevos:
 * from the module's region's end to SRAM3's; the map's "Execution Region RA" size says where the
 * region ends). Without it, one block of <heap bytes> (e.g. 16 MB: what a set needs whole).
 * PC_IDS=1: each set's activated ids to stderr. PC_VERBOSE=1: the module's printk. */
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
static char pc_heap[1 << 23];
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

#include "ra.c"

/* the App's services */
static char pc_game[512], pc_launch[1024];
static int pc_miss;
static FRESULT pc_open(FIL *fp, const TCHAR *path, BYTE mode)
{
	char p[1024];
	if (mode & FA_WRITE) { fp->f = NULL; return FR_OK; }      /* unlock writes: dropped */
	if (!strcmp(path, "/SAROO/playtime.txt")) snprintf(p, sizeof(p), "%s", pc_launch);
	else if (!strcmp(path, "/SAROO/ra/nolean")) { fp->f = NULL; return getenv("PC_NOLEAN") ? FR_OK : FR_NO_FILE; }   /* PC_NOLEAN=1: rcheevos evaluates, as before 2026-10-30 */
	else if (!strncmp(path, "/SAROO/ra/", 10) && (strstr(path, ".txt") || !strcmp(path + 10, "nohook")))
		snprintf(p, sizeof(p), "%s\\%s", getenv("PC_RA_DIR") ? getenv("PC_RA_DIR") : "E:\\SAROO\\ra", path + 10);
	else return FR_NO_FILE;                                    /* achievements.txt, unlock.pcm, jingle_test */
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

/* every word of every plain memref in rcheevos's pool (what the old module watched) that the new
   list doesn't have: with nothing dropped there should be none */
static int pool_words_missing(void)
{
	rc_memref_list_t *ml;
	int miss = 0, i, j;
	for (ml = &runtime.memrefs->memrefs; ml; ml = ml->next)
		for (i = 0; i < (int)ml->count; i++) {
			rc_memref_t *m = &ml->items[i];
			int n = size_bytes(m->value.size);
			u32 a;
			if (n <= 0 || m->address >= 0x200000) continue;
			for (a = m->address & ~3u; a <= ((m->address + n - 1) & ~3u); a += 4) {
				for (j = 0; j < word_n && WORDS[j] != a; j++) ;
				if (j == word_n) {
					miss++;
					if (getenv("PC_MISS"))
						fprintf(stderr, "missing: word 0x%06x of memref 0x%06x size %d (%s)\n", a, m->address, m->value.size, pc_game);
				}
			}
		}
	return miss;
}

int main(int argc, char **argv)
{
	int heap = atoi(argv[1]), frames = atoi(argv[2]), i, f;
	FILE *lf;
	setvbuf(stdout, NULL, _IONBF, 0);
	A = &pc_api;
	snprintf(pc_launch, sizeof(pc_launch), "%s", "pc_playtime.txt");
	printf("set\tresult\tachievements\tactivated\tno_room\tdropped\twatched\tentries\theap_used\theap_peak\tframe_us\tpool_words_missing\tlocks\tfolded\n");
	for (i = 3; i < argc; i++) {
		const char *base = strrchr(argv[i], '\\') ? strrchr(argv[i], '\\') + 1 : argv[i];
		int r, act;
		clock_t t0;
		snprintf(pc_game, sizeof(pc_game), "%.*s", (int)(strlen(base) - 4), base);
		lf = fopen("pc_playtime.txt", "wb");
		fprintf(lf, "00000\t00000\t00000\t%s\n", pc_game);
		fclose(lf);
		/* the module's own part; with PC_X, DTCM's top (35,968 bytes, as dtcm_top() finds it on
		   2026-10-29), SRAM1's end and SRAM4 too, in address order around it */
		memset(heap_x, 0, sizeof(heap_x));
		if (getenv("PC_X")) {
			char *p0 = pc_heap;
			heap_x[0][0] = p0;
			heap_x[0][1] = p0 + 35968;
			p0 += 35968 + 64;
			heap_x[1][0] = p0;
			heap_x[1][1] = p0 + 47616;
			heap_lo = p0 + 47616 + 64;
			heap_hi = heap_lo + heap;
			heap_x[2][0] = heap_hi + 64;
			heap_x[2][1] = heap_hi + 64 + 65536;
		} else {
			heap_lo = pc_heap;
			heap_hi = pc_heap + heap;
		}
		memset(pc_watch, 0, sizeof(pc_watch));
		memset(pc_words, 0, sizeof(pc_words));
		r = ra_load();
		if (getenv("PC_HDR")) fprintf(stderr, "watch header: magic %08x word1 %08x (flags %04x) words %u\n", ((unsigned*)pc_watch)[0], ((unsigned*)pc_watch)[1], ((unsigned*)pc_watch)[1] >> 16, ((unsigned*)pc_watch)[2]);
		if (getenv("PC_WORDLIST") && r == 0) {
			unsigned k, nwl = ((unsigned*)pc_watch)[2];
			fprintf(stderr, "WORDS %s:", pc_game);
			for (k = 0; k < nwl; k++) fprintf(stderr, " %x", ((unsigned*)pc_words)[k]);
			fprintf(stderr, "\n");
		}
		act = ach_active + ach_dropped;
		{
			int miss = (r == 0) ? pool_words_missing() : -1;
			if (getenv("PC_IDS") && r == 0) {
				unsigned k;
				fprintf(stderr, "%s:", pc_game);
				for (k = 0; k < runtime.trigger_count; k++) fprintf(stderr, " %u", runtime.triggers[k].id);
				fprintf(stderr, "\n");
			}
			pc_miss = miss;
		}
		t0 = clock();
		for (f = 0; r == 0 && f < frames; f++)
			rc_runtime_do_frame(&runtime, on_event, peek, NULL, NULL);
		printf("%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%.1f\t%d\t%d\t%d\n", pc_game, r, ach_total, act, ach_full, ach_dropped, ach_active,
		       word_n + ent_n, heap_used, heap_peak, (r == 0 && frames) ? (clock() - t0) * 1e6 / CLOCKS_PER_SEC / frames : 0.0, pc_miss, locks_dropped, bits_folded);
		ra_stop();
	}
	return 0;
}

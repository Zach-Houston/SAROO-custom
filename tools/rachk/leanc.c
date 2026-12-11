/* tools/rachk (README.md): the compiler of achievement sets for the card. For each <game>.txt
 * (tools/ratool's set file) it runs the MCU module's own load on the PC (Firm_MCU/RA/ra.c with
 * RA_COMPILER: rcheevos parses, the watch list and the hook's budget are decided, lean_compile()
 * makes the compact form, and the module's blob is packed and loaded back as the MCU will load
 * it) with the heap laid out as the MCU's four blocks, and writes <game>.lean beside it: what
 * the MCU module loads instead of parsing (devdocs/15, phase 4).
 *   leanc.exe <set.txt>...                        one line per set
 * PC_RA_DIR must be the sets' folder (the module opens /SAROO/ra/<game>.txt there); the .lean
 * files go next to the .txt. The MCU's third heap block is taken a little smaller than it is
 * (LEANC_MARGIN), so a blob that fits here fits there. RA_NO_RUNS=1: no runs through a pointer in
 * the lists (ra.c fold_runs(), 2026-10-30): the switch to back them out with the firmware kept. */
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
static char pc_blob[1 << 20];
#define RA_BLOB_BUF  pc_blob
#define RA_BLOB_MAX  sizeof(pc_blob)
#undef RA_END
#define RA_END (pc_heap + sizeof(pc_heap))
char Image$$RA$$ZI$$Base[8], Image$$RA$$ZI$$Limit[8];

#include "ra.c"

#define RA_THIRD_BLOCK  115864             /* the MCU module's third heap block (e2e.c has the same; the Keil map says) */
#define LEANC_MARGIN    1024              /* the third block, less this: a blob that fits here fits the MCU */

static char pc_game[512], pc_launch[1024];

/* the set's achievements (ach<TAB>id<TAB>points<TAB>type<TAB>badge<TAB>title<TAB>...), for the report */
static u32 t_id[1024];
static int t_pts[1024], t_n;
static char t_title[1024][96];
static void load_titles(const char *path)
{
	static char line[65536];
	FILE *f = fopen(path, "rb");
	t_n = 0;
	if (!f) return;
	while (fgets(line, sizeof(line), f) && t_n < 1024) {
		char *fld[8];
		int k = 0;
		if (strncmp(line, "ach\t", 4)) continue;
		fld[k++] = line;
		for (char *p = line; *p && k < 8; p++) if (*p == '\t') { *p = 0; fld[k++] = p + 1; }
		if (k < 7) continue;
		t_id[t_n] = (u32)strtoul(fld[1], NULL, 10);
		t_pts[t_n] = atoi(fld[2]);
		snprintf(t_title[t_n], sizeof(t_title[0]), "%s", fld[5]);
		t_n++;
	}
	fclose(f);
}
static const char *title_of(u32 id, int *pts)
{
	for (int i = 0; i < t_n; i++) if (t_id[i] == id) { *pts = t_pts[i]; return t_title[i]; }
	*pts = 0;
	return "?";
}
/* RA_MECH=<file>: a line per achievement with special handling (ra.c mech[]) or not watched:
   set, id, points, title, what (tools/rachk/mechanisms.py gathers them into devdocs/16) */
static void report_line(FILE *f, u32 id, const char *what)
{
	int pts;
	const char *t = title_of(id, &pts);
	fprintf(f, "%s\t%u\t%d\t%s\t%s\n", pc_game, id, pts, t, what);
}
static void report(void)
{
	const char *path = getenv("RA_MECH");
	FILE *f;
	int i;
	if (!path || !*path) return;
	f = fopen(path, "ab");
	if (!f) return;
	for (i = 0; i < (int)runtime.trigger_count && i < MECH_MAX; i++) {
		char what[160] = "";
		int m = mech[i];
		if (!m) continue;
		if (m & MECH_CHAIN) strcat(what, "pointer chain; ");
		if (m & MECH_PREV) strcat(what, "delta pointer; ");
		if (m & MECH_PRIOR) strcat(what, "prior pointer; ");
		if (m & MECH_TABLE) strcat(what, "index table as words; ");
		if (m & MECH_RUN) strcat(what, "run through a pointer; ");
		what[strlen(what) - 2] = 0;
		report_line(f, runtime.triggers[i].id, what);
	}
	for (i = 0; i < drop_n; i++) report_line(f, drop_ids[i], "NOT WATCHED: the hook can't serve it");
	for (i = 0; i < slow_n; i++) report_line(f, slow_ids[i], "NOT WATCHED: over the hook's budget");
	for (i = 0; i < full_n; i++) report_line(f, full_ids[i], "NOT WATCHED: no room");
	fclose(f);
}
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

int main(int argc, char **argv)
{
	int i, bad = 0;
	setvbuf(stdout, NULL, _IONBF, 0);
	A = &pc_api;
	no_runs = getenv("RA_NO_RUNS") && atoi(getenv("RA_NO_RUNS"));
	no_tables = getenv("RA_NO_TABLES") && atoi(getenv("RA_NO_TABLES"));   /* no index tables as words (ra.c tbl_decide()) */
	if (getenv("RA_BUDGET") && atoi(getenv("RA_BUDGET")) > 0) hook_budget = atoi(getenv("RA_BUDGET"));   /* tenths of a us; a measurement's list */   /* the lists without runs through a pointer (ra.c fold_runs()) */
	snprintf(pc_launch, sizeof(pc_launch), "%s", "leanc_playtime.txt");
	for (i = 1; i < argc; i++) {
		const char *base = strrchr(argv[i], '\\') ? strrchr(argv[i], '\\') + 1 : argv[i];
		char out[1024];
		FILE *lf, *of;
		int r;
		size_t n = strlen(argv[i]);
		if (n < 5 || strcmp(argv[i] + n - 4, ".txt") != 0) { printf("%s: not a .txt set\n", argv[i]); bad++; continue; }
		snprintf(pc_game, sizeof(pc_game), "%.*s", (int)(strlen(base) - 4), base);
		lf = fopen("leanc_playtime.txt", "wb"); fprintf(lf, "00000\t00000\t00000\t%s\n", pc_game); fclose(lf);
		load_titles(argv[i]);
		/* the MCU's four blocks (ra.c's heap_x and the module's own part) */
		{
			char *p0 = pc_heap;
			memset(heap_x, 0, sizeof(heap_x));
			heap_x[0][0] = p0; heap_x[0][1] = p0 + 35968; p0 += 35968 + 64;
			heap_x[1][0] = p0; heap_x[1][1] = p0 + 47616;
			heap_lo = p0 + 47616 + 64; heap_hi = heap_lo + RA_THIRD_BLOCK - LEANC_MARGIN;
			heap_x[2][0] = heap_hi + 64; heap_x[2][1] = heap_hi + 64 + 65536;
		}
		memset(pc_watch, 0, sizeof(pc_watch)); memset(pc_words, 0, sizeof(pc_words));
		r = ra_load();
		snprintf(out, sizeof(out), "%.*s.lean", (int)(n - 4), argv[i]);
		if (r != 0) {
			remove(out);
			printf("%-50.50s no set to compile (%d)\n", pc_game, r);
			if (r != -2 && r != -3) bad++;
			ra_stop();
			continue;
		}
		of = fopen(out, "wb");
		if (!of || fwrite(RA_BLOB_BUF, 1, blob_len, of) != blob_len) { printf("%s: can't write\n", out); bad++; if (of) fclose(of); ra_stop(); continue; }
		fclose(of);
		printf("%-50.50s %3d of %3d achievements (%d the hook can't serve, %d over its budget, %d no room), %d words in %d runs, %d entries, hook ~%d us, %d RUN of %d bytes, %d reads from %d tables, %u bytes\n",
		       pc_game, ach_active, ach_total, ach_dropped, ach_slow, ach_full, word_n, word_runs(NULL), ent_n, hook_cost() / 10, run_n, run_bytes, tbl_reads, tbl_used(), (unsigned)blob_len);
		report();
		ra_stop();
	}
	return bad ? 1 : 0;
}

/* sh2run.c (included by e2e.c): ra_hook_s.S's machine code, from the built firmware, run on a
 * small SH-2 interpreter against the hook model (ra_runs.h), frame for frame. It must give the
 * same records in the same order and the same arrays, put back every register of the game's,
 * write nothing outside the hook's memory, read the game's memory only, and use no more than 44
 * bytes of the game's stack. Its counts (cache lines, cartridge accesses, instructions) give the
 * frame's time on the Saturn, roughly: a 16-bit cartridge access ~0.69 us, a 16-byte line fill 8
 * of them, an instruction ~0.072 us (2 cycles of 28.6 MHz), a work RAM read ~0.25 us: fitted to
 * the C hook of 52035e7 (SH2_OLD), whose Dragon Force frame the Y page measured at 1.18 ms of
 * words, 0.34 of entries, 1.59 in all (the fit gives 1.585).
 *   SH2_FW=<ssfirm.bin> SH2_SYMS=<nm output>   (both from Firm_Saturn; unset: not run) */

#include "../../Firm_Saturn/ra_hook.h"      /* the Saturn's addresses */
#define SH_CART 0x400000
static unsigned char sh_cart[SH_CART];
static unsigned char sh_gstk[0x1000];            /* the game's stack: 0x0C000000-0x0C000FFF here */
static u32 sR[16], sPC, sPR, sSR, sMACH, sMACL, sGBR;
static int sh_on, sh_err, sh_bad_sets;
static char sh_msg[300];
static u32 sym_vbi, sym_vbo, sym_arith, sym_boost, sym_lo, sym_hi;
static u32 c_ins, c_acc, c_wram, c_lines, c_codelines, sh_latch, gstk_low;
static unsigned char line_seen[SH_CART / 16];
static u32 seen[16384];
static int nseen;
static u32 sh_rng = 12345;
static int sh_old;                               /* SH2_OLD: the C hook of 52035e7 (counts only) */
static u32 ck[8][4];                             /* the counts at each read of the timer */
static int nck;
static u32 sh_rnd(void) { sh_rng = sh_rng * 1103515245u + 12345u; return (sh_rng >> 8) ^ (sh_rng << 20); }

static void sh_fail(const char *fmt, ...)
{
	if (!sh_err) { va_list ap; va_start(ap, fmt); vsnprintf(sh_msg, sizeof(sh_msg), fmt, ap); va_end(ap); }
	sh_err = 1;
}
static void sh_newframe(void)
{
	int i;
	for (i = 0; i < nseen; i++) line_seen[seen[i]] = 0;
	nseen = 0;
	c_ins = c_acc = c_wram = c_lines = c_codelines = 0;
	nck = 0;
}
/* a read through the cached window: the game has pushed the hook's lines out since the last
   frame, so a line's first read in the frame fills it (8 accesses) */
static void sh_cached(u32 off, int code)
{
	u32 l = off >> 4;
	if (!line_seen[l]) {
		line_seen[l] = 1;
		if (nseen < 16384) seen[nseen++] = l;
		c_lines++; c_acc += 8;
		if (code) c_codelines++;
	}
}
static unsigned char *sh_ptr(u32 a, int sz, int w)
{
	if (a & (sz - 1)) { sh_fail("a %d-byte access at %08x, misaligned (PC %08x)", sz, a, sPC); return NULL; }
	if ((a >= 0x02000000 && a < 0x02400000) || (a >= 0x22000000 && a < 0x22400000)) {
		u32 off = a & 0x3fffff;
		if (a < 0x20000000 && !w) sh_cached(off, 0);
		else c_acc += (sz == 4) ? 2 : 1;
		if (w && off < 0x3e2000) { sh_fail("a write at %08x, the firmware's (PC %08x)", a, sPC); return NULL; }
		return sh_cart + off;
	}
	if (a >= 0x20200000 && a < 0x20300000) {
		if (w) { sh_fail("a write to low work RAM at %08x (PC %08x)", a, sPC); return NULL; }
		c_wram++; return realm + (a - 0x20200000);
	}
	if (a >= 0x26000000 && a < 0x26100000) {
		if (w) { sh_fail("a write to high work RAM at %08x (PC %08x)", a, sPC); return NULL; }
		c_wram++; return realm + 0x100000 + (a - 0x26000000);
	}
	if (a >= 0x0c000000 && a < 0x0c001000) { if (w && a < gstk_low) gstk_low = a; return sh_gstk + (a - 0x0c000000); }
	sh_fail("an access at %08x (PC %08x)", a, sPC);
	return NULL;
}
static u32 sh_rd(u32 a, int sz)
{
	unsigned char *p;
	if (sz == 1 && a == 0xfffffe12) {
		if (nck < 8) { ck[nck][0] = c_ins; ck[nck][1] = c_acc; ck[nck][2] = c_lines; ck[nck][3] = c_wram; nck++; }
		sh_latch = (c_ins / 3) & 0xffff; return sh_latch >> 8;
	}
	if (sz == 1 && a == 0xfffffe13) return sh_latch & 0xff;
	if (sz == 1 && a == 0xfffffe16) return 0;
	p = sh_ptr(a, sz, 0);
	if (!p) return 0;
	if (sz == 1) return p[0];
	if (sz == 2) return (u32)p[0] << 8 | p[1];
	return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}
static void sh_wr(u32 a, int sz, u32 v)
{
	unsigned char *p = sh_ptr(a, sz, 1);
	if (!p) return;
	if (sz == 1) p[0] = (unsigned char)v;
	else if (sz == 2) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
	else { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
}
static u32 sh_fetch(u32 pc)
{
	if (pc < sym_lo || pc >= sym_hi) { sh_fail("code at %08x, outside ra_hook_s.S", pc); return 9; }
	sh_cached(pc & 0x3fffff, 1);
	return (u32)sh_cart[pc & 0x3fffff] << 8 | sh_cart[(pc & 0x3fffff) + 1];
}
static u32 sh_s8(u32 x) { return (u32)(int)(signed char)x; }
static u32 sh_s16(u32 x) { return (u32)(int)(short)x; }
#define sT (sSR & 1)
#define sSETT(c) (sSR = (sSR & ~1u) | ((c) ? 1u : 0u))

/* one instruction that isn't a branch; 0 if it isn't one it knows */
static int sh_exec(u32 op, u32 pc, int slot)
{
	u32 n = (op >> 8) & 15, m = (op >> 4) & 15, *pRn = &sR[n], vRm = sR[m];
	c_ins++;
	switch (op >> 12) {
	case 0x0:
		switch (op & 0xf) {
		case 0x2: if (m == 0) { *pRn = sSR; return 1; } if (m == 1) { *pRn = sGBR; return 1; } return 0;
		case 0x4: sh_wr(sR[0] + sR[n], 1, vRm); return 1;
		case 0x5: sh_wr(sR[0] + sR[n], 2, vRm); return 1;
		case 0x6: sh_wr(sR[0] + sR[n], 4, vRm); return 1;
		case 0x7: sMACL = sR[n] * vRm; return 1;
		case 0x8: if (op == 0x0008) { sSETT(0); return 1; } if (op == 0x0018) { sSETT(1); return 1; } return 0;
		case 0x9: if (op == 0x0009) return 1; if (m == 2) { *pRn = sT; return 1; } return 0;
		case 0xa: if (m == 0) { *pRn = sMACH; return 1; } if (m == 1) { *pRn = sMACL; return 1; } if (m == 2) { *pRn = sPR; return 1; } return 0;
		case 0xc: *pRn = sh_s8(sh_rd(sR[0] + vRm, 1)); return 1;
		case 0xd: *pRn = sh_s16(sh_rd(sR[0] + vRm, 2)); return 1;
		case 0xe: *pRn = sh_rd(sR[0] + vRm, 4); return 1;
		}
		return 0;
	case 0x1: sh_wr(sR[n] + (op & 15) * 4, 4, vRm); return 1;
	case 0x2:
		switch (op & 0xf) {
		case 0x0: sh_wr(sR[n], 1, vRm); return 1;
		case 0x1: sh_wr(sR[n], 2, vRm); return 1;
		case 0x2: sh_wr(sR[n], 4, vRm); return 1;
		case 0x4: sR[n] -= 1; sh_wr(sR[n], 1, vRm); return 1;
		case 0x5: sR[n] -= 2; sh_wr(sR[n], 2, vRm); return 1;
		case 0x6: sR[n] -= 4; sh_wr(sR[n], 4, vRm); return 1;
		case 0x8: sSETT((sR[n] & vRm) == 0); return 1;
		case 0x9: *pRn &= vRm; return 1;
		case 0xa: *pRn ^= vRm; return 1;
		case 0xb: *pRn |= vRm; return 1;
		case 0xe: sMACL = (sR[n] & 0xffff) * (vRm & 0xffff); return 1;
		}
		return 0;
	case 0x3:
		switch (op & 0xf) {
		case 0x0: sSETT(sR[n] == vRm); return 1;
		case 0x2: sSETT(sR[n] >= vRm); return 1;
		case 0x3: sSETT((int)sR[n] >= (int)vRm); return 1;
		case 0x6: sSETT(sR[n] > vRm); return 1;
		case 0x7: sSETT((int)sR[n] > (int)vRm); return 1;
		case 0x8: *pRn -= vRm; return 1;
		case 0xa: { u32 a = sR[n], t = a - vRm, r2 = t - sT; sSETT(a < vRm || t < (u32)sT); *pRn = r2; return 1; }
		case 0xc: *pRn += vRm; return 1;
		case 0xe: { u32 a = sR[n], t = a + vRm, r2 = t + sT; sSETT(t < a || r2 < t); *pRn = r2; return 1; }
		}
		return 0;
	case 0x4:
		switch (op & 0xff) {
		case 0x00: sSETT(sR[n] >> 31); *pRn <<= 1; return 1;
		case 0x01: sSETT(sR[n] & 1); *pRn >>= 1; return 1;
		case 0x08: *pRn <<= 2; return 1;
		case 0x09: *pRn >>= 2; return 1;
		case 0x18: *pRn <<= 8; return 1;
		case 0x19: *pRn >>= 8; return 1;
		case 0x28: *pRn <<= 16; return 1;
		case 0x29: *pRn >>= 16; return 1;
		case 0x10: *pRn -= 1; sSETT(sR[n] == 0); return 1;
		case 0x11: sSETT((int)sR[n] >= 0); return 1;
		case 0x15: sSETT((int)sR[n] > 0); return 1;
		case 0x02: sR[n] -= 4; sh_wr(sR[n], 4, sMACH); return 1;
		case 0x12: sR[n] -= 4; sh_wr(sR[n], 4, sMACL); return 1;
		case 0x22: sR[n] -= 4; sh_wr(sR[n], 4, sPR); return 1;
		case 0x06: sMACH = sh_rd(sR[n], 4); sR[n] += 4; return 1;
		case 0x16: sMACL = sh_rd(sR[n], 4); sR[n] += 4; return 1;
		case 0x26: sPR = sh_rd(sR[n], 4); sR[n] += 4; return 1;
		case 0x0a: sMACH = sR[n]; return 1;
		case 0x1a: sMACL = sR[n]; return 1;
		case 0x2a: sPR = sR[n]; return 1;
		}
		return 0;
	case 0x5: *pRn = sh_rd(vRm + (op & 15) * 4, 4); return 1;
	case 0x6:
		switch (op & 0xf) {
		case 0x0: *pRn = sh_s8(sh_rd(vRm, 1)); return 1;
		case 0x1: *pRn = sh_s16(sh_rd(vRm, 2)); return 1;
		case 0x2: *pRn = sh_rd(vRm, 4); return 1;
		case 0x3: *pRn = vRm; return 1;
		case 0x4: { u32 v = sh_s8(sh_rd(vRm, 1)); if (n != m) sR[m] += 1; *pRn = v; return 1; }
		case 0x5: { u32 v = sh_s16(sh_rd(vRm, 2)); if (n != m) sR[m] += 2; *pRn = v; return 1; }
		case 0x6: { u32 v = sh_rd(vRm, 4); if (n != m) sR[m] += 4; *pRn = v; return 1; }
		case 0x7: *pRn = ~vRm; return 1;
		case 0x8: *pRn = (vRm & 0xffff0000u) | ((vRm & 0xff) << 8) | ((vRm >> 8) & 0xff); return 1;
		case 0x9: *pRn = (vRm << 16) | (vRm >> 16); return 1;
		case 0xb: *pRn = 0 - vRm; return 1;
		case 0xc: *pRn = vRm & 0xff; return 1;
		case 0xd: *pRn = vRm & 0xffff; return 1;
		case 0xe: *pRn = sh_s8(vRm); return 1;
		case 0xf: *pRn = sh_s16(vRm); return 1;
		}
		return 0;
	case 0x7: *pRn += sh_s8(op & 0xff); return 1;
	case 0x8:
		switch (n) {
		case 0x0: sh_wr(sR[m] + (op & 15), 1, sR[0]); return 1;
		case 0x1: sh_wr(sR[m] + (op & 15) * 2, 2, sR[0]); return 1;
		case 0x4: sR[0] = sh_s8(sh_rd(sR[m] + (op & 15), 1)); return 1;
		case 0x5: sR[0] = sh_s16(sh_rd(sR[m] + (op & 15) * 2, 2)); return 1;
		case 0x8: sSETT(sR[0] == sh_s8(op & 0xff)); return 1;
		}
		return 0;
	case 0x9: if (slot) { sh_fail("a PC-relative load in a delay slot at %08x", pc); return 1; }
		*pRn = sh_s16(sh_rd(pc + 4 + (op & 0xff) * 2, 2)); return 1;
	case 0xc:
		switch (n) {
		case 0x8: sSETT((sR[0] & (op & 0xff)) == 0); return 1;
		case 0x9: sR[0] &= op & 0xff; return 1;
		case 0xa: sR[0] ^= op & 0xff; return 1;
		case 0xb: sR[0] |= op & 0xff; return 1;
		case 0x7: if (slot) { sh_fail("mova in a delay slot at %08x", pc); return 1; }
			sR[0] = (pc & ~3u) + 4 + (op & 0xff) * 4; return 1;
		}
		return 0;
	case 0xd: if (slot) { sh_fail("a PC-relative load in a delay slot at %08x", pc); return 1; }
		*pRn = sh_rd((pc & ~3u) + 4 + (op & 0xff) * 4, 4); return 1;
	case 0xe: *pRn = sh_s8(op & 0xff); return 1;
	}
	return 0;
}

/* the C functions the frame calls: ra_arith() (DIV, MOD), as C may, clobbering r1-r7, sMACH,
   sMACL and sT; ra_boost() mustn't be called (the MCU asks nothing here) */
static u32 get32le(u32 a);
static u32 get32(u32 a);
static void put32(u32 a, u32 v);
static int boost_calls, boost_asks;
static void sh_cfunc(void)
{
	int i;
	if (sPC == sym_arith) {
		u32 v = h_arith(sR[4], sR[5], sR[6]);
		for (i = 1; i <= 7; i++) sR[i] = sh_rnd();
		sMACH = sh_rnd(); sMACL = sh_rnd(); sSETT(sh_rnd() & 1);
		sR[0] = v; sPC = sPR;
		return;
	}
	/* ra_boost(): only when what the MCU asks (RA_STAT +BC) and S_BOOST differ; it sets S_BOOST */
	{
		u32 want = get32le(RA_WATCH_ADDR + RA_STAT + 0xbc), on = get32(RA_WATCH_ADDR + RA_WATCH_STATE + 36);
		if ((want != 0) == (on != 0)) { sh_fail("ra_boost() called with nothing to do"); return; }
		put32(RA_WATCH_ADDR + RA_WATCH_STATE + 36, want != 0);
		boost_calls++;
		for (i = 1; i <= 7; i++) sR[i] = sh_rnd();
		sMACH = sh_rnd(); sMACL = sh_rnd(); sSETT(sh_rnd() & 1);
		sR[0] = sh_rnd(); sPC = sPR;
	}
}

/* from a tail to the rte back to the game (at 0x0BADC0DE) */
static void sh_run(u32 start)
{
	u32 n = 0;
	sPC = start;
	while (!sh_err && sPC != 0x0badc0de) {
		u32 op, pc = sPC, target = 0;
		int br = 0;
		if (sPC == sym_arith || sPC == sym_boost) { sh_cfunc(); continue; }
		if (++n > 20000000) { sh_fail("no rte after 20,000,000 instructions"); break; }
		op = sh_fetch(pc);
		switch (op >> 12) {
		case 0x8:
			if (((op >> 8) & 15) == 0x9 || ((op >> 8) & 15) == 0xb) {          /* bt, bf */
				int take = (((op >> 8) & 15) == 0x9) ? sT : !sT;
				c_ins++;
				sPC = take ? pc + 4 + sh_s8(op & 0xff) * 2 : pc + 2;
				continue;
			}
			if (((op >> 8) & 15) == 0xd || ((op >> 8) & 15) == 0xf) {          /* bt/s, bf/s */
				int take = (((op >> 8) & 15) == 0xd) ? sT : !sT;
				c_ins++;
				if (!take) { sPC = pc + 2; continue; }
				br = 1; target = pc + 4 + sh_s8(op & 0xff) * 2;
			}
			break;
		case 0xa: br = 1; target = pc + 4 + ((u32)((int)(op << 20) >> 20)) * 2; c_ins++; break;
		case 0xb: br = 1; target = pc + 4 + ((u32)((int)(op << 20) >> 20)) * 2; sPR = pc + 4; c_ins++; break;
		case 0x0:
			if ((op & 0xff) == 0x23) { br = 1; target = pc + 4 + sR[(op >> 8) & 15]; c_ins++; }          /* braf */
			else if ((op & 0xff) == 0x03) { br = 1; target = pc + 4 + sR[(op >> 8) & 15]; sPR = pc + 4; c_ins++; }   /* bsrf */
			else if (op == 0x000b) { br = 1; target = sPR; c_ins++; }
			else if (op == 0x002b) { br = 1; target = sh_rd(sR[15], 4); sSR = sh_rd(sR[15] + 4, 4); sR[15] += 8; c_ins++; }
			break;
		case 0x4:
			if ((op & 0xff) == 0x0b) { br = 1; target = sR[(op >> 8) & 15]; sPR = pc + 4; c_ins++; }
			else if ((op & 0xff) == 0x2b) { br = 1; target = sR[(op >> 8) & 15]; c_ins++; }
			break;
		}
		if (br) {
			u32 sop = sh_fetch(pc + 2), hi = sop >> 12;
			if (hi == 0x8 && (((sop >> 8) & 15) & 9) == 9) { sh_fail("a branch in a delay slot at %08x", pc + 2); break; }
			if (hi == 0xa || hi == 0xb || sop == 0x000b || sop == 0x002b || (hi == 0x4 && ((sop & 0xff) == 0x0b || (sop & 0xff) == 0x2b))) {
				sh_fail("a branch in a delay slot at %08x", pc + 2); break;
			}
			sPC = pc + 2;
			if (!sh_exec(sop, pc + 2, 1)) { sh_fail("an instruction it doesn't know, %04x at %08x", sop, pc + 2); break; }
			sPC = target;
			continue;
		}
		if (!sh_exec(op, pc, 0)) { sh_fail("an instruction it doesn't know, %04x at %08x", op, pc); break; }
		sPC = pc + 2;
	}
}

/* the image as ra_hook_install() leaves it, from the model's install */
static u32 be32(const unsigned char *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void put32(u32 a, u32 v) { unsigned char *p = sh_cart + (a & 0x3fffff); p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
static void put16(u32 a, u32 v) { unsigned char *p = sh_cart + (a & 0x3fffff); p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static u32 get32(u32 a) { return be32(sh_cart + (a & 0x3fffff)); }
static u32 get32le(u32 a) { const unsigned char *p = sh_cart + (a & 0x3fffff); return (u32)p[3] << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0]; }
#define SH_STATE (RA_WATCH_ADDR + RA_WATCH_STATE)
static double est_sum, est_max;
static u32 lines_max, acc_max, ins_max;
static int est_n, sh_frames;

static void sh_init(void)
{
	static int loaded;
	FILE *f;
	if (!loaded) {
		char l[256];
		loaded = 1;
		if (!getenv("SH2_FW") || !getenv("SH2_SYMS")) return;
		f = fopen(getenv("SH2_FW"), "rb");
		if (!f) { printf("SH2_FW: can't open\n"); return; }
		fread(sh_cart, 1, 0x200000, f); fclose(f);
		f = fopen(getenv("SH2_SYMS"), "r");
		if (!f) { printf("SH2_SYMS: can't open\n"); return; }
		while (fgets(l, sizeof(l), f)) {
			u32 a; char t, nm[200];
			if (sscanf(l, "%x %c %199s", &a, &t, nm) != 3) continue;
			if (!strcmp(nm, "_ra_after_vbi")) sym_vbi = a;
			if (!strcmp(nm, "_ra_after_vbo")) sym_vbo = a;
			if (!strcmp(nm, "_ra_arith")) sym_arith = a;
			if (!strcmp(nm, "_ra_boost")) sym_boost = a;
			if (!strcmp(nm, "_ra_vbi_entry")) sym_lo = a;
			if (!strcmp(nm, "_ra_hook_s_end")) sym_hi = a;
		}
		fclose(f);
		if (getenv("SH2_OLD")) { sh_old = 1; sym_lo = 0x0201d000; sym_hi = 0x0201f000; sym_arith = sym_boost = 1; }
		if (!sym_vbi || !sym_vbo || !sym_arith || !sym_boost || !sym_lo || !sym_hi) { printf("SH2_SYMS: a symbol missing\n"); return; }
		sh_on = 1;
	}
}

/* after the model's install: the hook's arrays (big-endian, the SH-2's), the MCU's list, the state */
static void sh_install(void)
{
	u32 i;
	sh_init();
	if (!sh_on) return;
	sh_err = 0; sh_msg[0] = 0;
	memset(sh_cart + 0x3e2000, 0, 0x400000 - 0x3e2000);
	memcpy(sh_cart + 0x3e2000, pc_words, 0x1800);                         /* the MCU's list, little-endian */
	for (i = 0; i < 768; i++) put32(RA_WORDS_ADDR + RA_WORDS_RUNH + i * 4, pc_keys[i]);
	for (i = 0; i < 1536; i++) put16(RA_WORDS_ADDR + RA_WORDS_STREAM + i * 2, pc_stream[i]);
	for (i = 0; i < 96; i++) put32(RA_WORDS_ADDR + RA_WORDS_BLKH + i * 4, pc_blkh[i]);
	for (i = 0; i < 192; i++) put32(RA_WORDS_ADDR + RA_WORDS_BLKS + i * 4, pc_blks[i]);
	for (i = 0; i < 1536; i++) put16(RA_WORDS_ADDR + RA_WORDS_IDX + i * 2, pc_idx[i]);
	for (i = 0; i < 600; i++) put32(RA_WORDS_ADDR + RA_WORDS_ENT + i * 4, pc_ent[i]);
	for (i = 0; i < 300; i++) put32(RA_WORDS_ADDR + RA_WORDS_ELAST + i * 4, pc_elast[i]);
	for (i = 0; i < 300; i++) put32(RA_WORDS_ADDR + RA_WORDS_EPREV + i * 4, pc_eprev[i]);
	for (i = 0; i < 300; i++) put32(RA_WORDS_ADDR + RA_WORDS_EPRIOR + i * 4, pc_eprior[i]);
	if (sh_old) {                                   /* 52035e7's RA_STATE */
		put32(SH_STATE + 12, h_count); put32(SH_STATE + 20, 1); put32(SH_STATE + 40, h_words); put32(SH_STATE + 44, h_runs);
	} else {
		put32(SH_STATE + 4, RA_LOG_ADDR + RA_LOG_HDR);
		put32(SH_STATE + 12, h_count);
		put32(SH_STATE + 16, h_words);
		put32(SH_STATE + 20, h_runs);
		put32(SH_STATE + 28, 1);
	}
	est_sum = est_max = 0; est_n = 0; lines_max = acc_max = ins_max = 0; sh_frames = 0; boost_calls = boost_asks = 0;
}

/* one frame: through V-blank-out's tail (or every 5th, a game masking it, V-blank-in's with no
   V-blank-out since), then V-blank-in's with one since (nothing done); the records against the
   model's, recs[0..nrec) */
static void sh_tail(u32 start, u32 vbo_flag)
{
	u32 g[16], gmach = sh_rnd(), gmacl = sh_rnd(), gpr = sh_rnd(), gsr = sh_rnd() & 0x3f3, i;
	for (i = 0; i < 15; i++) g[i] = sR[i] = sh_rnd();
	sR[15] = 0x0c000800;
	sMACH = gmach; sMACL = gmacl; sPR = gpr; sSR = 0xf0 | (sh_rnd() & 1);
	sh_wr(0x0c000800, 4, g[0]); sh_wr(0x0c000804, 4, 0x0badc0de); sh_wr(0x0c000808, 4, gsr);
	gstk_low = 0x0c000800;
	put32(SH_STATE + 32, vbo_flag);
	sh_run(start);
	if (sh_err) return;
	for (i = 0; i < 15; i++) if (sR[i] != g[i]) { sh_fail("the game's r%u not put back (%08x, was %08x)", i, sR[i], g[i]); return; }
	if (sMACH != gmach || sMACL != gmacl || sPR != gpr) { sh_fail("the game's MACH, MACL or PR not put back"); return; }
	if (sR[15] != 0x0c00080c || sSR != gsr) { sh_fail("the stack (%08x) or SR (%08x) not as the CPU's frame left them", sR[15], sSR); return; }
	if (0x0c000800 - gstk_low > 40) { sh_fail("%u bytes of the game's stack used beyond the r0 kept (40 at most)", 0x0c000800 - gstk_low); return; }
}

static void sh_frame(int fr)
{
	u32 p0, p1, nr, k, writ0;
	double us;
	if (!sh_on || sh_err) return;
	p0 = get32(SH_STATE + 4);
	writ0 = get32(SH_STATE + 8);
	if (!sh_old && fr % 37 == 20) {                           /* the MCU asks for the boost, or stops */
		unsigned char *q = sh_cart + ((RA_WATCH_ADDR + RA_STAT + 0xbc) & 0x3fffff);
		q[0] = (unsigned char)(q[0] ^ 1); boost_asks++;
	}
	sh_newframe();
	if (sh_old) { u32 f = get32(SH_STATE + 24); sh_tail(sym_vbo, 0); put32(SH_STATE + 24, f + 1); put32(SH_STATE + 32, 0); }
	else if (fr % 5 == 3) sh_tail(sym_vbi, 0);                 /* V-blank-out masked: V-blank-in's frame */
	else sh_tail(sym_vbo, 0);
	if (sh_err) { printf("   SH-2, frame %d: %s\n", fr, sh_msg); return; }
	us = c_acc * 0.69 + c_ins * 0.072 + c_wram * 0.25;
	if (fr > 0) {
		est_sum += us; est_n++;
		if (us > est_max) est_max = us;
		if (c_lines > lines_max) lines_max = c_lines;
		if (c_acc > acc_max) acc_max = c_acc;
		if (c_ins > ins_max) ins_max = c_ins;
	}
	if (getenv("SH2_TRACE")) {
		int q;
		printf("   SH-2 frame %d: %u instructions, %u lines (%u code), %u accesses, %u work RAM reads: ~%.0f us\n", fr, c_ins, c_lines, c_codelines, c_acc, c_wram, us);
		for (q = 0; q < nck; q++) {
			u32 i1 = (q + 1 < nck) ? ck[q + 1][0] : c_ins, a1 = (q + 1 < nck) ? ck[q + 1][1] : c_acc, l1 = (q + 1 < nck) ? ck[q + 1][2] : c_lines, w1 = (q + 1 < nck) ? ck[q + 1][3] : c_wram;
			printf("      after timer read %d: %u instructions, %u lines, %u accesses (%u singles), %u work RAM\n", q, i1 - ck[q][0], l1 - ck[q][2], a1 - ck[q][1], (a1 - ck[q][1]) - 8 * (l1 - ck[q][2]), w1 - ck[q][3]);
		}
	}
	if (sh_old) { sh_frames++; return; }
	/* the records */
	p1 = get32(SH_STATE + 4);
	nr = get32(SH_STATE + 8) - writ0;
	if (nr != (u32)nrec) { sh_fail("frame %d: %u records, the model %d", fr, nr, nrec); }
	for (k = 0; !sh_err && k < nr && (int)k < nrec; k++) {
		u32 a = RA_LOG_ADDR + RA_LOG_HDR + 8 * (((p0 - (RA_LOG_ADDR + RA_LOG_HDR)) / 8 + k) % RA_LOG_RECORDS);
		u32 h = get32le(a), v = get32le(a + 4);
		if (h != recs[k][0] || v != recs[k][1]) sh_fail("frame %d, record %u: %08x %08x, the model %08x %08x", fr, k, h, v, recs[k][0], recs[k][1]);
	}
	if (!sh_err && !sh_old && (get32(SH_STATE + 36) != 0) != (get32le(RA_WATCH_ADDR + RA_STAT + 0xbc) != 0)) sh_fail("frame %d: the boost not as the MCU asks", fr);
	if (!sh_err && get32le(RA_LOG_ADDR) != get32(SH_STATE + 8)) sh_fail("frame %d: the log header's count %u, the state's %u", fr, get32le(RA_LOG_ADDR), get32(SH_STATE + 8));
	(void)p1;
	/* V-blank-in after a V-blank-out: nothing but the flag cleared */
	if (!sh_err && fr % 5 != 3) {
		u32 w = get32(SH_STATE + 8);
		if (get32(SH_STATE + 32) != 1) sh_fail("frame %d: V-blank-out left S_VBO %u", fr, get32(SH_STATE + 32));
		sh_newframe();
		sh_tail(sym_vbi, 1);
		if (!sh_err && (get32(SH_STATE + 32) != 0 || get32(SH_STATE + 8) != w)) sh_fail("frame %d: V-blank-in after V-blank-out did more than clear the flag", fr);
	}
	/* the arrays, every 50 frames */
	if (!sh_err && fr % 50 == 49) {
		u32 i;
		for (i = 0; i < h_runs && !sh_err; i++) if (get32(RA_WORDS_ADDR + RA_WORDS_RUNH + i * 4) != pc_keys[i]) sh_fail("frame %d: RR_RUNH[%u] differs", fr, i);
		for (i = 0; i < (h_runs + 7) / 8 && !sh_err; i++) if (get32(RA_WORDS_ADDR + RA_WORDS_BLKH + i * 4) != pc_blkh[i]) sh_fail("frame %d: RR_BLKH[%u] differs", fr, i);
		for (i = 0; i < h_count && !sh_err; i++) {
			if (get32(RA_WORDS_ADDR + RA_WORDS_ELAST + i * 4) != pc_elast[i]) sh_fail("frame %d: RE_LAST[%u] differs", fr, i);
			if (get32(RA_WORDS_ADDR + RA_WORDS_EPREV + i * 4) != pc_eprev[i]) sh_fail("frame %d: RE_PREV[%u] differs", fr, i);
			if (get32(RA_WORDS_ADDR + RA_WORDS_EPRIOR + i * 4) != pc_eprior[i]) sh_fail("frame %d: RE_PRIOR[%u] differs", fr, i);
		}
		if (!sh_err && get32(SH_STATE + 24) != h_rnext) sh_fail("frame %d: the refresh at %u, the model's %u", fr, get32(SH_STATE + 24), h_rnext);
	}
	if (sh_err) printf("   SH-2, %s\n", sh_msg);
	sh_frames++;
}

static void sh_report(void)
{
	if (!sh_on) return;
	if (sh_err) { sh_bad_sets++; printf("   SH-2: DIFFERENT (%s)\n", sh_msg); return; }
	if (boost_calls != boost_asks) { sh_bad_sets++; printf("   SH-2: DIFFERENT (the boost called %d times for %d asks)\n", boost_calls, boost_asks); return; }
	printf("   SH-2: the same for %d frames (the boost %d times); ~%.0f us a frame (most %.0f): up to %u lines, %u accesses, %u instructions\n",
	       sh_frames, boost_calls, est_n ? est_sum / est_n : 0.0, est_max, lines_max, acc_max, ins_max);
}

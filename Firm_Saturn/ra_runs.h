/*
 * The achievements hook's reads, frame by frame: the plain words as runs, and the entries
 * (ra_hook.c, devdocs/12-achievements.md). The install uses this code; the frame is ra_hook_s.S's
 * since 2026-10-29 23:48 (its code is fetched from the cartridge each frame: ~55 cache lines where
 * the C was ~100), which does what rr_frame(), rr_refresh() and re_frame() here do, in that order,
 * then logs the frame's end. The PC's end-to-end check includes this file: it checks these
 * against rcheevos reading memory itself, and runs ra_hook_s.S's machine code, instruction by
 * instruction, against them.
 *
 * Every cartridge access takes ~1.3 µs and the hook's time a frame is the game's lost: Dragon
 * Force's opening movie stops with ~2 ms of hook a frame (1.85 ms of a plain loop ran, 2.44
 * froze it, 2026-10-29). So the hook reads as little of the cartridge as it can. At the install
 * the MCU's list is sorted into runs of adjacent words (up to RR_LEN), and runs into blocks of
 * RR_BLOCK. Each frame reads, per run, its descriptor (two bytes in a stream), and per block its
 * hash as last logged; it reads the game's words themselves (work RAM, fast) to hash them, a
 * block's words in one chain (since 2026-10-29 23:48; until then the hash of its runs' hashes,
 * ~25 instructions a run more, ~0.25 ms of Dragon Force's frame). Only in a block whose hash moved does it read its runs' own
 * hashes and log the runs whose hash moved: every word of such a run, with the hash of the
 * values logged as the run's new one (so a word changing while it's read can't leave the MCU
 * behind: the next frame sees the difference). A change goes unseen only if a 32-bit hash comes
 * out the same (about 1 in 4 billion), and then only until its turn to be logged anyway (the
 * refresh, rr_refresh(): one of the MCU's numbers a frame, in turn). The entries (pointer chains, sums) are packed at
 * the install too, eight bytes each, and their values kept once (RE_LAST, and RE_PREV only for
 * a parent of an INDIRECT_PREV).
 *
 * The records are as before: the word's number in the MCU's list (entries after the words) and
 * its value, so the MCU is the same.
 *
 * The includer defines
 *   RR_KEYS      u32[RR_WORDS_MAX]: where the install sorts (RR_RUN32 at its start)
 *   RR_RUN32     u32[RR_RUNS_MAX]: the install's runs, (start word << 5) | (length - 1), the
 *                start word being its RA address / 4
 *   RR_STREAM    u16[RR_STREAM_MAX]: the runs as the frames read them (rr_build())
 *   RR_RUNH      u32[RR_RUNS_MAX]: per run, the hash of its words as last logged (may be RR_RUN32)
 *   RR_BLKH      u32[RR_RUNS_MAX/RR_BLOCK]: per block, the hash of its runs' hashes
 *   RR_BLKS      u32[2*RR_RUNS_MAX/RR_BLOCK]: per block, where it starts: its stream offset |
 *                its first word's position << 16, and the end of the run before it
 *   RR_IDX       u16[RR_WORDS_MAX]: per position, run after run, the word's number in the list
 *   RR_WORDADDR(k)            the RA address of the MCU's word k
 *   RR_BASE(w), RR_AT(b, p)   the base of a run starting at RA word w, and the word p after it
 *                             (a run never straddles low and high work RAM)
 *   RR_LOG(k, v)              log record k's value v (it may use rr_frame()'s and re_frame()'s
 *                             wpos and lo, the includer's to do with)
 *   RE_ENT       u32[2*RA_WATCH_MAX], RE_LAST, RE_PREV, RE_PRIOR u32[RA_WATCH_MAX]: the entries
 *                packed, their values as last logged, the frame before, and before the last change
 *   RE_SRC(i, k)              the MCU's entry i's word k (0: a, 1: c, 2: kind, size, op)
 *   RE_READ(a, size), RE_ARITH(v, op, c)   the game's memory read at RA address a, an operation
 */

#ifndef _RA_RUNS_H_
#define _RA_RUNS_H_

#define RR_LEN        32             // a run's most words (its length is 5 bits)
#define RR_BLOCK      8              // runs to a block hash
#define RR_RUNS_MAX   768
#define RR_WORDS_MAX  1536           // RA_WORDS_MAX
#define RR_STREAM_MAX 1536           // u16s: a run is one, three when it starts far on (RR_ESC)
#define RR_HI         0x40000        // the first word of high work RAM (RA 0x100000)
#define RR_ESC        0x7ff          // a run starting RR_ESC or more words past the last one's end

// A hash over 32-bit words: each step multiplies (changes go up) and folds the top half down
// (they come back down), so two words' changes can't cancel out unless by ~1 in 2^32 chance.
// FNV-1a alone (xor, multiply) only carries changes up: two words changed in their top byte
// only cancelled 1 time in 256, and the PC check found a NiGHTS word a frame late (2026-10-29).
static inline __attribute__((always_inline)) u32 rr_hm(u32 h, u32 v)
{
	h = (h ^ v) * 0x9e3779b1u;
	return h ^ (h >> 16);
}
#define RR_H0        0x811c9dc5u
#define RR_HM(h, v)  rr_hm((h), (v))


// The install: the runs from the MCU's nw words; their count, or -1 when they don't fit (more
// than RR_RUNS_MAX runs: over 768 words with no neighbour, which no set on the card comes near).
// Words outside work RAM are left out: they read as 0, which the MCU has from the start.
static int rr_build(u32 nw)
{
	u32 m = 0, k, j, gap, r = 0, pos = 0, sp = 0, e = 0;
	static const u16 gaps[] = {701, 301, 132, 57, 23, 10, 4, 1};    // Ciura's shell sort gaps

	if(nw>RR_WORDS_MAX)
		return -1;
	for(k=0; k<nw; k++){
		u32 a = RR_WORDADDR(k) & ~3u;
		if(a<0x200000)
			RR_KEYS[m++] = ((a>>2)<<11) | k;                   // the word, then its number (< 2048)
	}
	for(gap=0; gap<sizeof(gaps)/sizeof(gaps[0]); gap++){
		u32 g = gaps[gap];
		for(j=g; j<m; j++){
			u32 t = RR_KEYS[j];
			for(k=j; k>=g && RR_KEYS[k-g]>t; k-=g)
				RR_KEYS[k] = RR_KEYS[k-g];
			RR_KEYS[k] = t;
		}
	}
	// the runs (RR_RUN32[r] overwrites RR_KEYS[r], read already: r is never past j)
	for(j=0; j<m; j++){
		u32 key = RR_KEYS[j], w = key>>11;
		if(r>0){
			u32 d = RR_RUN32[r-1], s = d>>5, end = s + (d & 31);
			if(w==end+1 && w-s<RR_LEN && (w<RR_HI)==(s<RR_HI)){
				RR_RUN32[r-1] = (s<<5) | (w-s);
				RR_IDX[pos++] = key & 0x7ff;
				continue;
			}
		}
		if(r>=RR_RUNS_MAX)
			return -1;
		RR_RUN32[r++] = w<<5;
		RR_IDX[pos++] = key & 0x7ff;
	}
	// as the frames read them: (start - the last run's end - 1) << 5 | (length - 1), or for the
	// first, for one RR_ESC words or more on, and for one in the other work RAM (the frame goes
	// from a run's end to the next with a pointer), RR_ESC << 5 | (length - 1) and the start in
	// two; and where each block starts (pos: its first word's place in RR_IDX)
	pos = 0;
	for(j=0; j<r; j++){
		u32 d = RR_RUN32[j], s = d>>5, len1 = d & 31;
		if(sp+3>RR_STREAM_MAX)
			return -1;
		if(j%RR_BLOCK==0){
			RR_BLKS[2*(j/RR_BLOCK)] = sp | (pos<<16);
			RR_BLKS[2*(j/RR_BLOCK)+1] = e;
		}
		pos += len1 + 1;
		if(j>0 && s>e && s-e-1<RR_ESC && (s<RR_HI)==(e<RR_HI))
			RR_STREAM[sp++] = ((s-e-1)<<5) | len1;
		else{
			RR_STREAM[sp++] = (RR_ESC<<5) | len1;
			RR_STREAM[sp++] = s>>16;
			RR_STREAM[sp++] = s & 0xffff;
		}
		e = s + len1;
	}
	return r;
}


#ifndef RR_INSTALL_ONLY
// (the frame: the spec ra_hook_s.S follows, and what the PC's check runs)

// The next run in the stream: its start word; *len its length, *e its end
static inline __attribute__((always_inline)) u32 rr_next(u32 *sp, u32 *e, u32 *len)
{
	u32 x = RR_STREAM[*sp], w;

	*sp += 1;
	if((x>>5)==RR_ESC){
		w = ((u32)RR_STREAM[*sp]<<16) | RR_STREAM[*sp+1];
		*sp += 2;
	}else
		w = *e + 1 + (x>>5);
	*len = (x & 31) + 1;
	*e = w + *len - 1;
	return w;
}


// A block whose hash moved (or every block on the first frame): its runs' own hashes read, and
// each run whose hash moved logged, every word of it; the block's hash the chain of the values
// logged, or read for a run that hadn't moved; the records logged.
static __attribute__((noinline)) u32 rr_block(u32 blk, u32 rend, u32 all, u32 *wpos, u32 lo)
{
	u32 r = blk*RR_BLOCK, sp = RR_BLKS[2*blk] & 0xffff, pos = RR_BLKS[2*blk]>>16, e = RR_BLKS[2*blk+1];
	u32 hb = RR_H0, logged = 0, len, w;

	for(; r<rend; r++){
		u32 b, h = RR_H0, hb0 = hb, p;
		w = rr_next(&sp, &e, &len);
		b = RR_BASE(w);
		for(p=0; p<len; p++){
			u32 v = RR_AT(b, p);
			h = RR_HM(h, v);
			hb = RR_HM(hb, v);
		}
		if(h!=RR_RUNH[r] || all){
			h = RR_H0;
			hb = hb0;
			for(p=0; p<len; p++){
				u32 v = RR_AT(b, p);
				h = RR_HM(h, v);
				hb = RR_HM(hb, v);
				RR_LOG(RR_IDX[pos+p], v);
			}
			RR_RUNH[r] = h;
			logged += len;
		}
		pos += len;
	}
	RR_BLKH[blk] = hb;
	return logged;
}


// A frame's plain words: the records logged. all logs every run (the first frame); wpos and lo
// are RR_LOG's.
static inline __attribute__((always_inline)) u32 rr_frame(u32 runs, u32 all, u32 *wpos, u32 lo)
{
	u32 r = 0, blk = 0, sp = 0, e = 0, logged = 0;

	while(r<runs){
		u32 rend = r + RR_BLOCK, hb = RR_H0, len, w;
		if(rend>runs)
			rend = runs;
		for(; r<rend; r++){
			u32 b, p;
			w = rr_next(&sp, &e, &len);
			b = RR_BASE(w);
			for(p=0; p<len; p++)
				hb = RR_HM(hb, RR_AT(b, p));
		}
		if(hb!=RR_BLKH[blk] || all)
			logged += rr_block(blk, rend, all, wpos, lo);
		blk += 1;
	}
	return logged;
}


// The refresh, after the words: number k of the MCU's (the words' then the entries', in turn
// frame by frame: the includer's to count) logged though unchanged, for the MCU's picture after a
// lost record (a ring overrun) or a hash coincidence. A word's value now (none for a word outside
// work RAM, which isn't in the runs either), an entry's as last logged (before this frame's: if it
// moved, the entries log it again after). The records logged. One a frame since 2026-10-29 23:48;
// until then every 16th frame a run and 8 entries, and that frame was ~0.35 ms longer.
static inline __attribute__((always_inline)) u32 rr_refresh(u32 k, u32 nw, u32 *wpos, u32 lo)
{
	if(k<nw){
		u32 a = RR_WORDADDR(k) & ~3u;
		if(a>=0x200000)
			return 0;
		RR_LOG(k, RR_AT(RR_BASE(a>>2), 0));
	}else
		RR_LOG(k, RE_LAST[k-nw]);
	return 1;
}
#endif


/******************************************************************************/
// The entries

#define RE_KEEP      (1u<<30)        // its value the frame before is kept (an INDIRECT_PREV reads it)
#define RE_KEEPP     (1u<<31)        // its value before its last change is kept (an INDIRECT_PRIOR reads it)

// The install: the MCU's n entries packed, a | kind << 21 | size << 24 | op << 27 | RE_KEEP, and
// c; their values zeroed (a pointer's delta starts at 0, as rcheevos's). A read outside work RAM
// is kind 0 (reads 0). A run's head (RA_KIND_RUN, 2026-10-30): a | kind << 21 | its entries' size
// << 24, and c | its count << 24 (the MCU's op byte, 1-255).
static void re_build(u32 n)
{
	u32 i;

	for(i=0; i<n; i++){
		u32 a = RE_SRC(i, 0), kso = RE_SRC(i, 2), kind = kso & 7;
		if(kind==RA_KIND_READ && a>=0x200000)
			kind = 0;
		if(kind==RA_KIND_RUN){
			RE_ENT[2*i] = (a & 0x1fffff) | (kind<<21) | (((kso>>8) & 7)<<24);
			RE_ENT[2*i+1] = (RE_SRC(i, 1) & 0xffffff) | (((kso>>16) & 0xff)<<24);
		}else{
			RE_ENT[2*i] = (a & 0x1fffff) | (kind<<21) | (((kso>>8) & 7)<<24) | (((kso>>16) & 7)<<27);
			RE_ENT[2*i+1] = RE_SRC(i, 1);
		}
		RE_LAST[i] = RE_PREV[i] = RE_PRIOR[i] = 0;
	}
	for(i=0; i<n; i++){
		u32 a = RE_ENT[2*i] & 0x1fffff, kind = (RE_ENT[2*i]>>21) & 7;
		if(kind==RA_KIND_INDIRECT_PREV && a<i)
			RE_ENT[2*a] |= RE_KEEP;
		if(kind==RA_KIND_INDIRECT_PRIOR && a<i)
			RE_ENT[2*a] |= RE_KEEPP;
		if(kind==RA_KIND_PAST && a<i)
			RE_ENT[2*a] |= (RE_ENT[2*i+1]==0)? RE_KEEP : RE_KEEPP;
	}
}


#ifndef RR_INSTALL_ONLY
// A run's hash (RA_KIND_RUN): the aligned words covering its span bytes from RA address base,
// chained as the plain words are; 0 when they aren't all in work RAM (its entries read 0 there).
static inline __attribute__((always_inline)) u32 re_run_hash(u32 base, u32 span)
{
	u32 h = RR_H0, w, end;

	if((base & 0xfffff) + span > 0x100000 || base >= 0x200000)
		return 0;
	end = (base + span - 1) & ~3u;
	for(w = base & ~3u; w <= end; w += 4)
		h = RR_HM(h, RR_AT(RR_BASE(w>>2), 0));
	return h;
}


// A frame's entries, in order (each refers only to earlier ones), logged as record nw+i: the
// records logged. all logs every one (the first frame). A run's head (2026-10-30: Dragon Force's
// "An Eye for Treasure" reads 201 16-bit values through one pointer, 1.35 ms as entries): its
// count entries after it read, through the same pointer, one size each at offsets a read apart,
// so the words covering their span are hashed against the hash as last checked (its own RE_LAST,
// never logged), and when the same, the entries are skipped: their values are what they logged
// last, as the hash was taken when they last ran. Else the hash is kept and they run as usual,
// each logging what moved; the first frame runs them all.
static inline __attribute__((always_inline)) u32 re_frame(u32 n, u32 nw, u32 all, u32 *wpos, u32 lo)
{
	u32 i, logged = 0;

	for(i=0; i<n; i++){
		u32 e0 = RE_ENT[2*i], c = RE_ENT[2*i+1], a = e0 & 0x1fffff, kind = (e0>>21) & 7;
		u32 old = RE_LAST[i], v;

		if(kind==RA_KIND_RUN){
			u32 count = c>>24, size = (e0>>24) & 7, bytes = (size<=RA_SIZE_32)? size+1 : size-2;
			u32 h = re_run_hash(((a<i)? RE_LAST[a] : 0) + (c & 0xffffff), count*bytes);
			if(h==old && !all){
				i += count;
				continue;
			}
			RE_LAST[i] = h;
			continue;
		}
		if(kind==RA_KIND_PAST)                                 // a's value the frame before (c 0) or before its last change
			v = (a<i)? ((c==0)? RE_PREV[a] : RE_PRIOR[a]) : 0;
		else if(kind==RA_KIND_ARITH)                           // (RE_LAST[a]: this frame's, a went by)
			v = RE_ARITH((a<i)? RE_LAST[a] : 0, (e0>>27) & 7, c);
		else if(kind){                                         // a read: READ at a, the others through a pointer
			if(kind!=RA_KIND_READ)                             // (INDIRECT_PREV: the frame before's, INDIRECT_PRIOR: before its last change)
				a = ((a<i)? ((kind==RA_KIND_INDIRECT_PREV)? RE_PREV[a] : (kind==RA_KIND_INDIRECT_PRIOR)? RE_PRIOR[a] : RE_LAST[a]) : 0) + c;
			v = RE_READ(a, (e0>>24) & 7);
		}else
			v = 0;
		if(e0 & RE_KEEP)
			RE_PREV[i] = old;
		if((e0 & RE_KEEPP) && v!=old)                          // (rcheevos's prior: the value before the last change)
			RE_PRIOR[i] = old;
		if(v!=old || all){
			RE_LAST[i] = v;
			RR_LOG(nw+i, v);
			logged += 1;
		}
	}
	return logged;
}
#endif

#endif

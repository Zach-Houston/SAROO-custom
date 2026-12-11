/*
 * The video player: an app (Firm_Saturn/app_api.h), /SAROO/APPS/video.bin, run from the main
 * menu's Video Player tile. Plays videos made by tools/videotool (version 2; format in its
 * docstring): the list from /SAROO/video/index.txt, each video a folder with video.idx,
 * frames.idx (where each frame's record is) and segments 000.bin, 001.bin... of records: a key
 * frame's palette and whole 8-bit picture (up to 320x240), or the 4x4 blocks that changed since
 * the frame before; and the frame's share of the sound.
 *
 * Streaming: runs of records are read ahead into four 512 KB buffers in cartridge SDRAM with
 * non-blocking SSCMD_FILERD (one request at a time; a read never crosses a segment). Decoding:
 * the picture is kept in work RAM (PIC); a key frame's pixels go there by SCU DMA, a changed
 * block is copied in by the CPU. Every frame must be decoded in turn (each builds on the one
 * before); one that's late is decoded but not shown. Showing: PIC's rows go by SCU DMA into the
 * hidden one of two 512x256 8-bit bitmaps of VDP2 NBG1 (VRAM 0x20000 and 0x40000), then at a
 * vblank the palette (when a key frame brought a new one) goes into colour RAM 256.. and NBG1
 * switches to it (MPOFN). Colour 0 is transparent: the letterbox bars show the black
 * backdrop. Seeking lands on the key frame at or before the time asked for. Sound: IMA ADPCM
 * (4 bits a sample, each frame's with the state it starts in) or 16-bit PCM, decoded by the CPU
 * into two 64 KB rings of 16-bit PCM in sound RAM (where the menu's sound effects live: it
 * makes them again when it comes back), played in a loop by SCSP slots 28 and 29 and
 * kept up to 0.55 s (at 44.1 kHz) ahead of the playhead. The clock is the SH-2's timer from
 * the moment the sound starts: frame due = start + elapsed time x fps; a late frame is skipped
 * (counted as dropped), and if the reads fall 0.5 s behind, playback stops, refills and starts
 * again there (a stall).
 *
 * Controls: A/C pause, B back to the list, Left/Right -/+10 s, L/R -/+60 s, X the stats (the
 * read speed, dropped frames, stalls: for finding what the card can stream), Start controls.
 */

#include "main.h"
#include "vdp2.h"
#include "smpc.h"
#include "app_api.h"

static const APP_API *A;

/******************************************************************************/

#define NBG1_A        (VDP2_VRAM+0x20000)
#define NBG1_B        (VDP2_VRAM+0x40000)
#define CRAM_NBG1     ((volatile u32*)VDP2_CRAM + 256)
#define SND_RAM       0x25a00000
#define SLOT(n)       ((volatile u16*)(0x25b00000 + (n)*0x20))
#define SLOT_L        28
#define SLOT_R        29
#define RING_L        0x58000         // sound RAM byte offsets of the two rings
#define RING_R        0x68000
#define RING          32768           // samples in a ring
#define RING_KEEP     8192            // ... never written closer than this behind the playhead:
                                      // 186 ms at 44.1 kHz, more than the FRT and the SCSP's
                                      // crystals drift apart over a 24-minute episode (~50 ppm)
#define BUF_BASE      0x22440000      // read buffers (the RAM cart's area: free while an app runs)
#define BUF_SIZE      0x00080000
#define NBUF          4
#define FIDX_ADDR     0x22640000      // frames.idx: 8 bytes a frame, up to 0x22800000 (2.5 h at 24 fps)
#define FIDX_MAX      0x001c0000
#define PIC           0x26020000      // the picture being decoded: work RAM (cache-through), w*h bytes
#define IDX_ADDR      0x22430000      // video.idx
#define LIST_ADDR     0x22100000      // index.txt
#define LIST_MAX      0x00010000
#define MAX_VIDEOS    256
#define ROWS          11              // the list
#define ROW_H         18
#define LIST_Y        28
#define OSD_H         32              // the bar at the top while paused or after a seek (the
                                      // subtitles are at the bottom)
#define STATS_Y       34              // the stats line, under it
#define OSD_MS        3000
#define LATE_MS       500             // a frame this late and not read yet: stall and refill
#define LIST_HELP     "\xc2\xab \xc2\xbb\tMove\nL / R\tPage\nA / C\tPlay\nB\tBack"
#define PLAY_HELP     "A / C\tPause\n\xc2\xab \xc2\xbb\t-10 s / +10 s\nL / R\t-1 min / +1 min\nX\tStats\nB\tStop"

#define PLAYING       0
#define STOPPED       1               // B
#define ENDED         2
#define FAILED        3

/******************************************************************************/
// The list

static struct {
	char *folder, *title;             // an AVI (avi): the file's name, and it without ".avi"
	int secs;                         // (-1 not known: an AVI)
	int avi;
}vids[MAX_VIDEOS];
static char avi_titles[MAX_VIDEOS*48];
static char *list_msg;                // shown once the list is up (a toast)
static int vid_num, sel, top;

// The video playing
static struct {
	char *folder, *title;
	int w, h, fps_num, fps_den, rate, ch, frames, largest, segs;
	int adpcm;                        // the sound is IMA ADPCM, else 16-bit PCM
	int bw, bh, bits;                 // blocks across and down; the block bitmap's bytes
	int kbs;                          // the data rate it averages
}V;
static u32 *fidx = (u32*)FIDX_ADDR;   // per frame: segment<<24 | offset; bytes | key<<31

typedef struct {
	int start, count;                 // frames held
	int state;                        // 0 free, 1 reading, 2 ready
	u32 off;                          // the first one's offset in its segment
	u32 bytes;                        // the read's size
}BUF;
static BUF buf[NBUF];
static int reading = -1;              // buffer being read, -1 none
static int next_req;                  // the next frame to read
static int read_err;
static u32 rd_start;

// Playback
static int f0;                        // the frame the clock started at
static u32 t0;                        // ... and when
static int shown;                     // the frame on the screen, -1 none
static int decoded;                   // the frame PIC holds, -1 none
static u32 pal[256];                  // the palette of the last key frame decoded
static int pal_new;                   // ... not in colour RAM yet
static int show_a;                    // NBG1 shows bitmap A
static u32 pad_early;                 // a press read in show_pic(), for the loop
static int au_frame;                  // the next frame whose sound goes into the rings
static u32 au_written;                // samples written since the clock started
static u16 w0_l, w0_r;                // the slots' word 0 without the key bits

// Stats
static int stats_on, dropped, stalls;
static u32 rd_bytes, rd_ticks;        // reads since the last stats line
static u32 osd_until;

static u16 cycb0l, cycb0u;

/******************************************************************************/


static u32 be16(u8 *p) { return (p[0]<<8) | p[1]; }
static u32 be32(u8 *p) { return (p[0]<<24) | (p[1]<<16) | (p[2]<<8) | p[3]; }

static u32 ticks_ms(u32 ticks) { return (u32)((u64)ticks*1000/A->hz); }
static int frame_after(u32 ticks) { return f0 + (int)((u64)ticks*V.fps_num/((u64)A->hz*V.fps_den)); }
static u32 frame_ms(int f) { return (u32)((u64)f*1000*V.fps_den/V.fps_num); }


// The pad. The menu's pad_read() (through conio_getc()) starts a read only while the TV is in
// its vblank (~1.4 ms a field), and conio_getc() wants four reads in a row before it reports a
// press: called only now and then, a press had to be held for half a second. So the player
// calls this inside everything longer than that (the DMA waits, the vblank wait, the sound, the
// blocks): every field gets its read. A press is kept for the loop; a release doesn't replace it.
static void pad_poll(void)
{
	u32 c = A->conio_getc();

	if(c && (((c>>16)&c&0xffff) || pad_early==0))
		pad_early = c;
}


static void wait_vblank_in(void)
{
	while(TVSTAT&VBLANK)
		pad_poll();
	while((TVSTAT&VBLANK)==0)
		pad_poll();
}


static void dma_wait(void)
{
	while(SDSTAT&0x10030)
		pad_poll();
}


// SCU DMA level 0: n bytes (a multiple of 4, both ends aligned) from src to dst: VDP2 VRAM (a
// B-bus write steps 2 bytes) or work RAM (4).
static void dma_copy(u32 dst, u32 src, int n)
{
	dma_wait();
	SD0R = src;
	SD0W = dst;
	SD0C = n;
	SD0AD = ((dst&0x00f00000)==0)? 0x102 : 0x101;
	SD0MD = 0x07;
	SD0EN = 0x101;
}


static u32 rec_seg(int f)   { return fidx[f*2]>>24; }
static u32 rec_off(int f)   { return fidx[f*2]&0x00ffffff; }
static u32 rec_bytes(int f) { return fidx[f*2+1]&0x7fffffff; }
static int rec_key(int f)   { return fidx[f*2+1]>>31; }


static void put_time(char *s, int size, int secs)
{
	A->snprintf(s, size, "%d:%02d", secs/60, secs%60);
}


/******************************************************************************/
// Reading


// A frame's record in the buffers, NULL if it isn't read yet.
static u8 *frame_ptr(int f)
{
	int b;

	for(b=0; b<NBUF; b++){
		if(buf[b].state==2 && f>=buf[b].start && f<buf[b].start+buf[b].count)
			return (u8*)(BUF_BASE + b*BUF_SIZE + rec_off(f) - buf[b].off);
	}
	return NULL;
}


static void read_poll(void)
{
	if(reading<0)
		return;
	int r = A->read_file_poll();
	if(r==-2)
		return;
	BUF *b = &buf[reading];
	reading = -1;
	if(r<0){
		b->state = 0;
		read_err = r;
		return;
	}
	rd_bytes += r;
	rd_ticks += A->get_timer()-rd_start;
	if((u32)r<b->bytes){
		b->state = 0;
		read_err = -1;
		return;
	}
	b->state = 2;
}


// Start the next read if a buffer is free: the records from next_req on that fit in it, in one
// segment.
static void read_next(void)
{
	char path[160];
	int b, n;

	if(reading>=0 || next_req>=V.frames || read_err)
		return;
	for(b=0; b<NBUF && buf[b].state; b++)
		;
	if(b==NBUF)
		return;
	u32 seg = rec_seg(next_req), off = rec_off(next_req);
	for(n=1; next_req+n<V.frames && rec_seg(next_req+n)==seg &&
			rec_off(next_req+n)+rec_bytes(next_req+n)-off <= BUF_SIZE; n++)
		;
	A->snprintf(path, sizeof(path), "/SAROO/video/%s/%03d.bin", V.folder, seg);
	buf[b].start = next_req;
	buf[b].count = n;
	buf[b].off = off;
	buf[b].bytes = rec_off(next_req+n-1) + rec_bytes(next_req+n-1) - off;
	buf[b].state = 1;
	reading = b;
	rd_start = A->get_timer();
	A->read_file_start(path, off, buf[b].bytes, BUF_BASE + b*BUF_SIZE);
	next_req += n;
}


static void read_wait(void)
{
	while(reading>=0)
		read_poll();
}


// Buffers whose frames are all before `first`: free again.
static void read_free(int first)
{
	int b;

	for(b=0; b<NBUF; b++){
		if(buf[b].state==2 && buf[b].start+buf[b].count<=first)
			buf[b].state = 0;
	}
}


/******************************************************************************/
// Sound


static void sound_off(void)
{
	int i;

	SLOT(SLOT_L)[0] = w0_l;
	SLOT(SLOT_R)[0] = w0_r | 0x1000;               // KYONEX: both keyed off
	for(i=0; i<2000; i++)                          // ~1 ms: into the release state
		(void)SLOT(SLOT_L)[0];
}


// Both slots looping over their rings at the video's rate; the right one silent for mono.
static void sound_setup(void)
{
	int i, oct = 0, r = V.rate*1024/44100;

	while(r<1024){ r *= 2; oct--; }
	while(r>=2048){ r /= 2; oct++; }
	w0_l = 0x0020 | (RING_L>>16);                  // LPCTL=1 (loop), 16-bit, SA[19:16]
	w0_r = 0x0020 | (RING_R>>16);
	for(i=0; i<2; i++){
		volatile u16 *s = SLOT(i? SLOT_R : SLOT_L);
		u32 sa = i? RING_R : RING_L;
		s[0] = i? w0_r : w0_l;
		s[1] = sa;
		s[2] = 0;                                  // LSA
		s[3] = RING-1;                             // LEA
		s[4] = 0x001f;                             // AR=31, hold
		s[5] = 0x001f;                             // RR=31
		s[6] = (V.ch==1 && i)? 0x00ff : 0;         // TL: the right slot silent for mono
		s[7] = 0;
		s[8] = ((oct&15)<<11) | (r-1024);          // OCT, FNS
		s[9] = 0;
		s[10] = 0;
		s[11] = 0xe000 | ((V.ch==1)? 0 : i? 0x0f00 : 0x1f00);   // DISDL 7; pan left / right
	}
}


static void sound_on(void)
{
	SLOT(SLOT_L)[0] = w0_l | 0x0800;
	SLOT(SLOT_R)[0] = w0_r | 0x1800;               // KYONEX: both start together
}


// Copy n samples of channel ch from src into its ring at the write position.
static void ring_put(int ch, u16 *src, int n)
{
	volatile u16 *ring = (volatile u16*)(SND_RAM + (ch? RING_R : RING_L));
	u32 pos = au_written%RING;

	while(n--){
		ring[pos] = *src++;
		if(++pos==RING)
			pos = 0;
		if((n&255)==0)
			pad_poll();
	}
}


static const u16 adpcm_step[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
	88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
	598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
	3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
	12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
static const signed char adpcm_index[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

// Decode a frame's n samples of one channel (IMA ADPCM: s16 predictor, u8 step index, a pad
// byte, then 4 bits a sample, the low nibble first) into its ring at the write position.
static void adpcm_put(int ch, u8 *src, int n)
{
	volatile u16 *ring = (volatile u16*)(SND_RAM + (ch? RING_R : RING_L));
	u32 pos = au_written%RING;
	int pred = (short)be16(src);
	int idx = src[2]>88? 88 : src[2];
	int i, b = 0;

	src += 4;
	for(i=0; i<n; i++){
		int code, step = adpcm_step[idx], diff = step>>3;
		if(i&1){
			code = b>>4;
		}else{
			b = *src++;
			code = b&15;
		}
		if(code&4) diff += step;
		if(code&2) diff += step>>1;
		if(code&1) diff += step>>2;
		if(code&8){
			pred -= diff;
			if(pred<-32768) pred = -32768;
		}else{
			pred += diff;
			if(pred>32767) pred = 32767;
		}
		idx += adpcm_index[code&7];
		if(idx<0) idx = 0;
		else if(idx>88) idx = 88;
		ring[pos] = pred;
		if(++pos==RING)
			pos = 0;
		if((i&255)==255)
			pad_poll();
	}
}


// Feed the rings from the frames read, up to RING_KEEP behind the playhead.
static void sound_feed(u32 played)
{
	while(1){
		u8 *p = frame_ptr(au_frame);
		if(p==NULL)
			return;
		int n = be16(p);
		if(au_written+n > played+RING-RING_KEEP)
			return;
		u8 *s = p + be32(p+8);
		if(V.adpcm){
			adpcm_put(0, s, n);
			if(V.ch==2)
				adpcm_put(1, s+4+(n+1)/2, n);
		}else{
			ring_put(0, (u16*)s, n);
			if(V.ch==2)
				ring_put(1, (u16*)s+n, n);
		}
		au_written += n;
		au_frame += 1;
	}
}


/******************************************************************************/
// The picture


// Frame f (read) into PIC: a key frame's palette and picture, or the blocks that changed.
static void decode(int f, u8 *p)
{
	int i;

	if(be16(p+2)&2){
		u32 *src = (u32*)(p+16);
		for(i=0; i<256; i++)
			pal[i] = src[i];
		pal_new = 1;
		dma_copy(PIC, (u32)p + 16 + 1024, V.w*V.h);
		dma_wait();
	}else{
		u8 *bits = p+16;
		u32 *blk = (u32*)(p + 16 + V.bits);
		int k, nblocks = V.bw*V.bh;
		for(k=0; k<nblocks; k+=8){
			int b = bits[k>>3];
			if((k&255)==0)
				pad_poll();
			if(b==0)
				continue;
			for(i=0; i<8; i++, b<<=1){
				if((b&0x80)==0)
					continue;
				int n = k+i, bx = n%V.bw, by = n/V.bw;
				u32 *d = (u32*)(PIC + (by*4)*V.w + bx*4);
				int row = V.w/4;
				d[0] = blk[0];
				d[row] = blk[1];
				d[row*2] = blk[2];
				d[row*3] = blk[3];
				blk += 4;
			}
		}
	}
	decoded = f;
}


// PIC into the bitmap not shown, then at the next vblank the palette (if new) and the switch.
static void show_pic(void)
{
	u32 bm = show_a? NBG1_B : NBG1_A;
	int y, y0 = (240-V.h)/2, i;

	for(y=0; y<V.h; y++)
		dma_copy(bm + (y0+y)*512, PIC + y*V.w, V.w);
	dma_wait();
	wait_vblank_in();
	if(pal_new){
		for(i=1; i<256; i++)
			CRAM_NBG1[i] = pal[i];
		pal_new = 0;
	}
	show_a ^= 1;
	MPOFN = (MPOFN&~0x0070) | (show_a? 0x0010 : 0x0020);
	shown = decoded;
	pad_poll();
}


// Decode up to frame f (from the one after the last decoded; all must be read). Returns how far
// it got.
static int decode_to(int f)
{
	while(decoded<f){
		u8 *p = frame_ptr(decoded+1);
		if(p==NULL)
			break;
		decode(decoded+1, p);
	}
	return decoded;
}


// The key frame at or before f.
static int key_before(int f)
{
	while(f>0 && !rec_key(f))
		f--;
	return f;
}


/******************************************************************************/
// On-screen text (NBG0)


static void osd_clear(void)
{
	A->put_box(0, 0, 319, 239, COL_CLEAR);
}


static void osd_bar(int paused)
{
	char t[16], d[16], s[48];
	int x;

	A->put_box(0, 0, 319, OSD_H-1, COL_BAR);
	A->put_hline(OSD_H-1, 0, 319, COL_ACCENT);
	A->menu_draw_string(10, 3, BAR_COLOR(COL_TITLE), V.title, 0, 240);
	put_time(t, sizeof(t), frame_ms(shown<0? 0 : shown)/1000);
	put_time(d, sizeof(d), frame_ms(V.frames)/1000);
	A->snprintf(s, sizeof(s), "%s%s / %s", paused? "Paused  " : "", t, d);
	A->menu_draw_string(310-A->text_width(s), 3, BAR_COLOR(COL_TEXT), s, 0, 319);
	x = 10 + (u32)(shown<0? 0 : shown)*300/(V.frames? V.frames : 1);
	A->put_box(10, 22, 309, 24, COL_BAR);
	A->put_hline(23, 10, 309, COL_DIM);
	A->put_box(10, 22, x, 24, COL_ACCENT);
}


static void stats_line(void)
{
	char s[96];
	u32 kbs = rd_ticks? (u32)((u64)rd_bytes*A->hz/rd_ticks/1024) : 0;

	A->put_box(0, STATS_Y, 319, STATS_Y+17, COL_BAR);
	A->snprintf(s, sizeof(s), "Read %d KB/s  Need %d  Drop %d  Stall %d", kbs, V.kbs, dropped, stalls);
	A->menu_draw_string(6, STATS_Y+1, BAR_COLOR(COL_TEXT), s, 0, 319);
}


/******************************************************************************/
// Playing


// (Re)start the clock at frame f. fresh: f is a key frame and the picture starts there (the
// start, a seek); else f is the frame after the one decoded (after a pause, the controls, a
// stall) and the picture carries on. Keeps what's read from there on, reads ahead (until the
// buffers are full or it's all read), fills the rings, shows frame f, starts the sound. Returns
// PLAYING, ENDED (nothing left to carry on with) or FAILED (the reads failed).
static int start_at(int f, int fresh)
{
	int b;
	u32 t;

	sound_off();
	read_wait();
	if(fresh){
		decoded = f-1;                 // (f is a key frame: it needs nothing before it)
	}else{
		if(decoded>=V.frames-1)
			return ENDED;
		f = decoded+1;
	}
	if(frame_ptr(f)==NULL){
		for(b=0; b<NBUF; b++)
			buf[b].state = 0;
		next_req = f;
	}else{
		read_free(f);
	}

	// Read ahead: until the buffers are full (or it's all read)
	t = A->get_timer();
	int shown_loading = 0;
	while(1){
		read_poll();
		read_next();
		if(read_err)
			return FAILED;
		for(b=0; b<NBUF && buf[b].state; b++)
			;
		if(frame_ptr(f) && reading<0 && (b==NBUF || next_req>=V.frames))
			break;
		if(!shown_loading && ticks_ms(A->get_timer()-t)>300){
			A->put_box(120, 110, 199, 129, COL_BAR);
			A->menu_draw_string(132, 112, BAR_COLOR(COL_TEXT), "Loading", 0, 319);
			shown_loading = 1;
		}
		pad_poll();                        // (a press during a refill is kept for the loop)
	}
	if(shown_loading)
		A->put_box(120, 110, 199, 129, COL_CLEAR);

	f0 = f;
	au_frame = f;
	au_written = 0;
	sound_feed(0);
	if(decode_to(f)==f)
		show_pic();
	sound_on();
	t0 = A->get_timer();
	return PLAYING;
}


static int pause_wait(void)
{
	sound_off();
	osd_bar(1);
	while(1){
		u32 c = A->conio_getc();
		if(c==0){
			read_poll();
			read_next();
			continue;
		}
		if(BUTTON_DOWN(c, PAD_B))
			return STOPPED;
		if(BUTTON_DOWN(c, PAD_A) || BUTTON_DOWN(c, PAD_C) || BUTTON_DOWN(c, PAD_START))
			break;
	}
	osd_clear();
	if(stats_on)
		stats_line();
	return start_at(0, 0);
}


static int play_loop(void)
{
	u32 stats_t = A->get_timer();
	int r = start_at(0, 1);

	osd_until = A->get_timer() + A->hz*OSD_MS/1000;
	osd_bar(0);
	while(r==PLAYING){
		read_poll();
		read_next();
		if(read_err)
			return FAILED;

		u32 now = A->get_timer(), el = now-t0;
		int tf = frame_after(el);
		if(tf>=V.frames && shown==V.frames-1){
			if(ticks_ms(el) >= frame_ms(V.frames-f0) + 500)
				return ENDED;
		}else if(tf>shown){
			// decode what's due (each frame builds on the one before), show the last of them
			int got = decode_to((tf<V.frames)? tf : V.frames-1);
			if(got>shown){
				if(got>shown+1)
					dropped += got-shown-1;
				show_pic();
			}else if(ticks_ms(el) > frame_ms(shown+1-f0) + LATE_MS){
				// the next frame was due LATE_MS ago and still isn't read: refill, carry on
				stalls += 1;
				r = start_at(0, 0);
				continue;
			}
		}
		sound_feed((u32)((u64)(A->get_timer()-t0)*V.rate/A->hz));
		read_free((decoded+1<au_frame)? decoded+1 : au_frame);

		if(osd_until && (int)(now-osd_until)>0){
			osd_until = 0;
			A->put_box(0, 0, 319, OSD_H-1, COL_CLEAR);
		}
		if(ticks_ms(now-stats_t)>=1000){
			if(stats_on)
				stats_line();
			if(osd_until)
				osd_bar(0);                    // its time
			stats_t = now;
			rd_bytes = rd_ticks = 0;
		}

		pad_poll();
		u32 c = pad_early;
		pad_early = 0;
		if(c==0)
			continue;
		int seek = 0;
		if(BUTTON_DOWN(c, PAD_B)){
			return STOPPED;
		}else if(BUTTON_DOWN(c, PAD_A) || BUTTON_DOWN(c, PAD_C)){
			r = pause_wait();
		}else if(BUTTON_DOWN(c, PAD_START)){
			sound_off();
			A->controls_popup(PLAY_HELP, NULL);
			r = start_at(0, 0);
		}else if(BUTTON_DOWN(c, PAD_LEFT)){
			seek = -10;
		}else if(BUTTON_DOWN(c, PAD_RIGHT)){
			seek = 10;
		}else if(BUTTON_DOWN(c, PAD_LT)){
			seek = -60;
		}else if(BUTTON_DOWN(c, PAD_RT)){
			seek = 60;
		}else if(BUTTON_DOWN(c, PAD_X)){
			stats_on ^= 1;
			if(stats_on)
				stats_line();
			else
				A->put_box(0, STATS_Y, 319, STATS_Y+17, COL_CLEAR);
		}
		if(seek){
			int f = shown + seek*V.fps_num/V.fps_den;
			if(f>=V.frames)
				f = V.frames-1;
			r = start_at(key_before((f<0)? 0 : f), 1);
			osd_bar(0);
			osd_until = A->get_timer() + A->hz*OSD_MS/1000;
		}
	}
	return r;
}


// Play video k of the list. Returns a message for the list (NULL: fine).
static char *play(int k)
{
	char path[160];
	u8 *h = (u8*)IDX_ADDR;
	int i;

	A->snprintf(path, sizeof(path), "/SAROO/video/%s/video.idx", vids[k].folder);
	if(A->read_file(path, 0, 2048, h)<64 || h[0]!='S' || h[1]!='V' || h[2]!='P' || h[3]!='L')
		return "Can't read its video.idx";
	V.folder = vids[k].folder;
	V.title = vids[k].title;
	V.w = be16(h+6);
	V.h = be16(h+8);
	V.fps_num = be16(h+10);
	V.fps_den = be16(h+12);
	V.rate = be16(h+14);
	V.ch = h[16];
	V.frames = be32(h+20);
	V.largest = be32(h+24);
	V.segs = be32(h+32);
	V.adpcm = h[17]==4;
	if(be16(h+4)==1)
		return "Made by an older videotool: convert it again";
	if(be16(h+4)!=2 || be16(h+18)!=4 || V.w<8 || V.w>320 || (V.w&7) || V.h<4 || V.h>240 || (V.h&3) ||
			!V.fps_num || !V.fps_den || V.rate<8000 || V.rate>44100 || V.ch<1 || V.ch>2 || (h[17]!=16 && h[17]!=4) ||
			!V.frames || V.frames*8>FIDX_MAX || V.largest>BUF_SIZE)
		return "Not a video this player knows";
	V.bw = V.w/4;
	V.bh = V.h/4;
	V.bits = (V.bw*V.bh+31)/32*4;
	A->snprintf(path, sizeof(path), "/SAROO/video/%s/frames.idx", vids[k].folder);
	if(A->read_file(path, 0, V.frames*8, fidx)!=V.frames*8)
		return "Can't read its frames.idx";
	u64 total = 0;
	for(i=0; i<V.frames; i++)
		total += rec_bytes(i);
	V.kbs = (u32)(total*V.fps_num/V.fps_den/V.frames/1024);
	for(i=0; i<NBUF; i++)
		buf[i].state = 0;
	reading = -1;
	read_err = 0;
	next_req = 0;
	shown = -1;
	decoded = -1;
	pal_new = 0;
	dropped = stalls = 0;
	rd_bytes = rd_ticks = 0;

	// The screen: black, NBG1 the picture (colour 0 transparent), NBG0 the text over it
	A->screen_fade(1);
	osd_clear();
	for(i=0; i<0x40000; i+=4)
		*(volatile u32*)(NBG1_A+i) = 0;
	*(volatile u16*)(VDP2_VRAM+0x7fffe) = 0;
	BKTA = 0x7fffe>>1;
	cycb0l = CYCB0L;
	cycb0u = CYCB0U;
	CYCB0L = 0x1e55;                    // bank B0 (the second bitmap): NBG1's reads, as A1
	CYCB0U = 0xeeee;
	ZMXIN1 = 1;  ZMXDN1 = 0;  ZMYIN1 = 1;  ZMYDN1 = 0;
	SCXIN1 = 0;  SCXDN1 = 0;  SCYIN1 = 0;  SCYDN1 = 0;
	CCCTL = 0;
	PRINA = 0x0607;                     // NBG1 6, NBG0 7
	show_a = 1;
	MPOFN = (MPOFN&~0x0070) | 0x0010;
	BGON = 0x0003;
	sound_setup();
	A->screen_fade(0);

	int r = play_loop();

	sound_off();
	read_wait();
	A->screen_fade(1);
	BGON = 0x0001;
	PRINA = 0x0707;
	MPOFN = (MPOFN&~0x0070) | 0x0010;
	CYCB0L = cycb0l;
	CYCB0U = cycb0u;
	for(i=0; i<0x20000; i+=4)
		*(volatile u32*)(NBG1_A+i) = 0;
	A->theme_backdrop();
	A->sfx_init();                      // the rings were where the sound effects live
	osd_clear();
	return (r==FAILED)? "The video couldn't be read" : NULL;
}


/******************************************************************************/
// AVIs decoded by the MCU (devdocs/10 phase 3; Firm_MCU/Saturn/video.c). The MCU reads the
// file, decodes each motion-JPEG frame, gives it a palette of its own and leaves it in the next
// of VID_SLOTS slots in SDRAM; this shows the frame that's due (one DMA of its rows into the
// bitmap not shown, its palette into colour RAM and the switch at a vblank) and tells the MCU
// it's done with the ones before (VSH_USED). Step 4: the picture, timed by the SH-2's clock.


#define VSH(off)      (*(volatile u32*)(VID_SHARED+(off)))

// SSCMD_VIDEO: op, with path (if any) at TMPBUFF+0x10. Its result.
static int vcmd(int op, char *path)
{
	if(path)
		strcpy((char*)(TMPBUFF_ADDR+0x10), path);
	SS_ARG = op;
	SS_CMD = SSCMD_VIDEO;
	while(SS_CMD)
		pad_poll();
	return (short)SS_ARG;
}


// Slot s's frame into the bitmap not shown, then at the next vblank its palette and the switch.
// While SCU DMA reads the cartridge, the CPU leaves the A-bus alone (no pad reads: the menu's
// code is in the cartridge too); it reads the pad and the palette between the rows' copies.
static void avi_show(u32 s)
{
	u32 bm = show_a? NBG1_B : NBG1_A;
	int y, y0 = (240-V.h)/2, i;

	for(y=0; y<V.h; y++){
		while(SDSTAT&0x10030)
			;
		SD0R = s + VSLOT_PIX + y*V.w;
		SD0W = bm + (y0+y)*512;
		SD0C = V.w;
		SD0AD = 0x101;                         // read +4, write +2 (B-bus)
		SD0MD = 0x07;
		SD0EN = 0x101;
	}
	while(SDSTAT&0x10030)
		;
	pad_poll();
	for(i=1; i<256; i++)
		pal[i] = *(volatile u32*)(s + VSLOT_PAL + i*4);
	wait_vblank_in();
	for(i=1; i<256; i++)
		CRAM_NBG1[i] = pal[i];
	show_a ^= 1;
	MPOFN = (show_a)? 0x0010 : 0x0020;     // NBG0 at 0; NBG1 at 0x20000 or 0x40000
	pad_poll();
}


static void avi_stats(int made)
{
	char s[96];

	A->put_box(0, STATS_Y, 319, STATS_Y+17, COL_BAR);
	A->snprintf(s, sizeof(s), "MCU %d ms  Rdy %d  Skip %d  Snd %d (min %d) Low %d",
			VSH(VSH_MAKE_US)/1000, made-shown-1, VSH(VSH_SKIP)+dropped, VSH(VSH_AQ), VSH(VSH_AMIN),
			VSH(VSH_ALOW));
	A->menu_draw_string(6, STATS_Y+1, BAR_COLOR(COL_TEXT), s, 0, 319);
}


// A seek while paused (VOP_SEEK just sent, from frame to): the first frame made from there, on
// the screen. The MCU makes frames from to until one decodes, then pauses (the sound stays
// stopped, its ring empty); VOP_PAUSE again in case an older mcuvideo.bin played on instead.
static void avi_still(int to)
{
	u32 t = A->get_timer();
	int m;

	while(1){
		pad_poll();
		m = VSH(VSH_MADE);
		if(m>to && !(*(volatile u32*)(VID_SLOT + ((m-1)%VID_SLOTS)*VID_SLOT_SIZE + VSLOT_NUM) & VSLOT_KEEP))
			break;
		if(VSH(VSH_STATE)!=VST_PLAYING || A->get_timer()-t > (u32)(A->hz*2))
			break;
	}
	vcmd(VOP_PAUSE, NULL);
	m = VSH(VSH_MADE);
	if(m>to){
		u32 s = VID_SLOT + ((m-1)%VID_SLOTS)*VID_SLOT_SIZE;
		if(!(*(volatile u32*)(s+VSLOT_NUM) & VSLOT_KEEP))
			avi_show(s);
		shown = m-1;
		VSH(VSH_USED) = m;
	}
}


static char *avi_play(int k)
{
	char path[160];
	int i, r, made = 0;

	A->snprintf(path, sizeof(path), "/SAROO/video/%s", vids[k].folder);
	r = vcmd(VOP_OPEN, path);
	if(r==-9)
		return "Copy mcuvideo.bin to /SAROO for AVIs";
	if(r==-1)
		return "Can't open the file";
	if(r==-3)
		return "Its picture must be at most 320x240";
	if(r<0)
		return "Not an AVI of motion-JPEG frames";
	V.title = vids[k].title;
	V.w = VSH(VSH_W);
	V.h = VSH(VSH_H);
	V.fps_num = VSH(VSH_FPS_NUM);
	V.fps_den = VSH(VSH_FPS_DEN);
	V.frames = VSH(VSH_FRAMES);
	if(!V.fps_num || !V.fps_den || !V.frames){
		vcmd(VOP_STOP, NULL);
		return "Not an AVI of motion-JPEG frames";
	}
	shown = -1;
	f0 = 0;
	dropped = stalls = 0;
	pad_early = 0;

	// The screen as play() sets it: black, NBG1 the picture, NBG0 the text over it
	A->screen_fade(1);
	osd_clear();
	for(i=0; i<0x40000; i+=4)
		*(volatile u32*)(NBG1_A+i) = 0;
	*(volatile u16*)(VDP2_VRAM+0x7fffe) = 0;
	BKTA = 0x7fffe>>1;
	cycb0l = CYCB0L;
	cycb0u = CYCB0U;
	CYCB0L = 0x1e55;
	CYCB0U = 0xeeee;
	ZMXIN1 = 1;  ZMXDN1 = 0;  ZMYIN1 = 1;  ZMYDN1 = 0;
	SCXIN1 = 0;  SCXDN1 = 0;  SCYIN1 = 0;  SCYDN1 = 0;
	CCCTL = 0;
	PRINA = 0x0607;
	show_a = 1;
	MPOFN = 0x0010;
	BGON = 0x0003;
	A->screen_fade(0);

	vcmd(VOP_PLAY, NULL);
	u32 t = A->get_timer();
	while(VSH(VSH_MADE)<1 && VSH(VSH_STATE)==VST_PLAYING && A->get_timer()-t < (u32)(A->hz*5))
		pad_poll();
	r = (VSH(VSH_MADE)<1)? FAILED : PLAYING;
	osd_bar(0);
	osd_until = A->get_timer() + A->hz*OSD_MS/1000;
	u32 next_stats = 0, paused = 0;
	// The clock: with sound, what the MCU's sound has played (VSH_AUDIO, updated between its
	// other work), plus the SH-2's time since it last moved (at most 40 ms: the sound may have
	// stopped, its ring empty), plus 25 ms for the copy; without, the SH-2's timer from t0.
	int has_aud = VSH(VSH_HAS_AUD);
	u32 a_last = 0, a_last_t = A->get_timer();
	t0 = A->get_timer();
	while(r==PLAYING){
		pad_poll();
		u32 c = pad_early;
		pad_early = 0;
		if(BUTTON_DOWN(c, PAD_B)){
			r = STOPPED;
			break;
		}
		if(BUTTON_DOWN(c, PAD_X)){
			stats_on ^= 1;
			osd_clear();
			next_stats = 0;
		}
		// Start: the controls, paused while they're up
		if(BUTTON_DOWN(c, PAD_START)){
			u32 p = A->get_timer();
			if(!paused)
				vcmd(VOP_PAUSE, NULL);
			A->controls_popup(PLAY_HELP, NULL);
			osd_clear();
			next_stats = 0;
			if(paused){
				osd_bar(1);
			}else{
				vcmd(VOP_RESUME, NULL);
				t0 += A->get_timer()-p;
				a_last_t = A->get_timer();
			}
			continue;
		}
		// A/C: pause (the MCU fills the slots and stops writing); Y while paused copies the
		// frame on the screen again, from its slot (a check: a copy with the MCU idle)
		if(BUTTON_DOWN(c, PAD_A) || BUTTON_DOWN(c, PAD_C)){
			if(paused){
				vcmd(VOP_RESUME, NULL);
				t0 += A->get_timer()-paused;
				a_last_t = A->get_timer();
				paused = 0;
				osd_clear();
			}else{
				vcmd(VOP_PAUSE, NULL);
				paused = A->get_timer() | 1;
				osd_bar(1);
			}
		}
		// Left/Right -/+10 s, L/R -/+1 min: the MCU starts again from that frame (its index).
		// Paused, it makes the first frame from there and pauses again: that frame is shown
		int jump = BUTTON_DOWN(c, PAD_LEFT)? -10 : BUTTON_DOWN(c, PAD_RIGHT)? 10 :
		           BUTTON_DOWN(c, PAD_LT)? -60 : BUTTON_DOWN(c, PAD_RT)? 60 : 0;
		if(jump && VSH(VSH_CANSEEK)){
			int to = ((shown<0)? 0 : shown) + jump*V.fps_num/V.fps_den;
			if(to<0)
				to = 0;
			if(to>=V.frames)
				to = V.frames-1;
			*(volatile u32*)TMPBUFF_ADDR = to;
			if(vcmd(VOP_SEEK, NULL)==0){
				shown = to-1;
				f0 = to;
				t0 = A->get_timer();
				a_last = VSH(VSH_AUDIO);
				a_last_t = t0;
				if(paused){
					avi_still(to);
					t0 = A->get_timer();
					paused = t0 | 1;
					osd_bar(1);
				}else{
					osd_bar(0);
					osd_until = t0 + A->hz*OSD_MS/1000;
				}
			}
		}
		if(paused){
			if(BUTTON_DOWN(c, PAD_Y) && shown>=0){
				u32 s = VID_SLOT + (shown%VID_SLOTS)*VID_SLOT_SIZE;
				if(!(*(volatile u32*)(s+VSLOT_NUM) & VSLOT_KEEP))
					avi_show(s);
			}
			if(stats_on && (int)(A->get_timer()-next_stats)>=0){
				avi_stats(VSH(VSH_MADE));
				next_stats = A->get_timer() + A->hz/2;
			}
			continue;
		}

		u32 now = A->get_timer();
		int due;
		if(has_aud){
			u32 a = VSH(VSH_AUDIO), el;
			if(a!=a_last){
				a_last = a;
				a_last_t = now;
			}
			el = now-a_last_t;
			if(el > A->hz/25)
				el = A->hz/25;
			u64 smp = a + (u64)el*44100/A->hz + 44100/40;
			due = (int)(smp*V.fps_num/((u64)44100*V.fps_den));
		}else{
			due = frame_after(now-t0);
		}
		made = VSH(VSH_MADE);
		int f = (due<made-1)? due : made-1;   // the newest that's due and made
		if(f>shown){
			u32 s = VID_SLOT + (f%VID_SLOTS)*VID_SLOT_SIZE;
			if(!(*(volatile u32*)(s+VSLOT_NUM) & VSLOT_KEEP))
				avi_show(s);
			if(shown>=0)
				dropped += f-shown-1;
			shown = f;
			VSH(VSH_USED) = f+1;
		}
		int st = VSH(VSH_STATE);
		if(st==VST_ERROR)
			r = FAILED;
		else if(has_aud && st==VST_ENDED && VSH(VSH_AQ)==0)
			r = ENDED;                         // (the sound played out)
		else if(!has_aud && ((st==VST_ENDED && shown>=made-1) || shown>=V.frames-1))
			r = ENDED;

		if(osd_until && (int)(now-osd_until)>=0){
			osd_until = 0;
			osd_clear();
			next_stats = 0;
		}
		if(stats_on && (int)(now-next_stats)>=0){
			avi_stats(made);
			next_stats = now + A->hz/2;
		}
	}

	vcmd(VOP_STOP, NULL);
	A->screen_fade(1);
	BGON = 0x0001;
	PRINA = 0x0707;
	MPOFN = 0x0010;
	CYCB0L = cycb0l;
	CYCB0U = cycb0u;
	for(i=0; i<0x20000; i+=4)
		*(volatile u32*)(NBG1_A+i) = 0;
	A->theme_backdrop();
	osd_clear();
	return (r==FAILED)? "The video couldn't be played" : NULL;
}


/******************************************************************************/
// The list


static void list_load(void)
{
	char *p = (char*)LIST_ADDR;
	int n = A->read_file("/SAROO/video/index.txt", 0, LIST_MAX-1, p);

	vid_num = 0;
	if(n<=0)
		return;
	p[n] = 0;
	while(*p && vid_num<MAX_VIDEOS){
		char *line = p, *f[3];
		int k = 0;
		while(*p && *p!='\n')
			p++;
		if(*p)
			*p++ = 0;
		if(line[0]=='#')
			continue;
		f[0] = line;
		for(char *q=line; *q && k<2; q++){
			if(*q=='\t'){
				*q = 0;
				f[++k] = q+1;
			}
		}
		if(k<2)
			continue;
		char *cr = strchr(f[2], '\r');
		if(cr)
			*cr = 0;
		vids[vid_num].folder = f[0];
		vids[vid_num].title = f[1];
		vids[vid_num].secs = 0;
		vids[vid_num].avi = 0;
		for(char *q=f[2]; *q>='0' && *q<='9'; q++)
			vids[vid_num].secs = vids[vid_num].secs*10 + *q-'0';
		vid_num += 1;
	}
}


// The AVIs in /SAROO/video (decoded by the MCU), after index.txt's videos.
static void list_load_avi(void)
{
	char *name = (char*)VID_LIST, *t = avi_titles;
	int n = vcmd(VOP_LIST, "/SAROO/video");

	if(n==-9)
		list_msg = "Copy mcuvideo.bin to /SAROO for AVIs";

	while(n>0 && *name && vid_num<MAX_VIDEOS){
		int l = strlen(name);
		vids[vid_num].folder = name;
		vids[vid_num].title = t;
		vids[vid_num].secs = -1;
		vids[vid_num].avi = 1;
		// its length, from its header (the MCU reads ~10 KB; not its index)
		char path[160];
		A->snprintf(path, sizeof(path), "/SAROO/video/%s", name);
		if(vcmd(VOP_INFO, path)==0 && VSH(VSH_FPS_NUM))
			vids[vid_num].secs = (u32)((u64)VSH(VSH_FRAMES)*VSH(VSH_FPS_DEN)/VSH(VSH_FPS_NUM));
		if(l-4 > 46)
			l = 46+4;
		memcpy(t, name, l-4);
		t[l-4] = 0;
		t += l-4+1;
		name += strlen(name)+1;
		vid_num += 1;
		n -= 1;
	}
}


// Titles as people read them: runs of digits by their value ("Ep 2" before "Ep 10"), letters
// without case.
static int title_cmp(char *sa, char *sb)
{
	u8 *a = (u8*)sa, *b = (u8*)sb;

	while(*a && *b){
		if(*a>='0' && *a<='9' && *b>='0' && *b<='9'){
			int la = 0, lb = 0, d;
			while(*a=='0')
				a++;
			while(*b=='0')
				b++;
			while(a[la]>='0' && a[la]<='9')
				la++;
			while(b[lb]>='0' && b[lb]<='9')
				lb++;
			if(la!=lb)
				return la-lb;
			d = strncmp((char*)a, (char*)b, la);
			if(d)
				return d;
			a += la;
			b += lb;
			continue;
		}
		int ca = (*a>='A' && *a<='Z')? *a+32 : *a, cb = (*b>='A' && *b<='Z')? *b+32 : *b;
		if(ca!=cb)
			return ca-cb;
		a++;
		b++;
	}
	return *a - *b;
}


// The list in title order, index.txt's videos and the AVIs together (an insertion sort: 256 at
// most).
static void list_sort(void)
{
	int i, j;

	for(i=1; i<vid_num; i++){
		__typeof__(vids[0]) v = vids[i];
		for(j=i; j>0 && title_cmp(vids[j-1].title, v.title)>0; j--)
			vids[j] = vids[j-1];
		vids[j] = v;
	}
}


static void list_row(int i)
{
	char t[16];
	int k = top+i, y = LIST_Y + i*ROW_H;
	int bg = (k==sel)? COL_SELBG : COL_CLEAR;

	A->put_box(8, y, 311, y+ROW_H-1, bg);
	if(k>=vid_num)
		return;
	t[0] = 0;
	if(vids[k].secs>=0)
		put_time(t, sizeof(t), vids[k].secs);
	A->menu_draw_string(14, y+1, (COL_TEXT<<4)|bg, vids[k].title, 0, 300-A->text_width(t)-8);
	A->menu_draw_string(306-A->text_width(t), y+1, (COL_DIM<<4)|bg, t, 0, 311);
}


static void list_draw(void)
{
	char s[24], *tab = "Videos";
	int tw = 10 + A->text_width(tab) + 10, i;

	osd_clear();
	A->put_box(0, 0, tw-1, 18, COL_BAR);              // a tab, as the main menu's
	A->put_hline(19, 0, tw-1, COL_ACCENT);
	A->put_box(tw-1, 0, tw-1, 19, COL_ACCENT);
	A->menu_draw_string(10, 2, BAR_COLOR(COL_TITLE), tab, 0, tw-2);
	if(vid_num==0){
		A->menu_draw_string(16, LIST_Y+8, COL_TEXT<<4, "No videos yet.", 0, 311);
		A->menu_draw_string(16, LIST_Y+30, COL_DIM<<4, "Make them with tools/videotool and copy", 0, 311);
		A->menu_draw_string(16, LIST_Y+48, COL_DIM<<4, "them to /SAROO/video on the card.", 0, 311);
		A->menu_draw_string(16, 220, COL_DIM<<4, "B: Back", 0, 311);
		return;
	}
	A->snprintf(s, sizeof(s), "%d / %d", sel+1, vid_num);
	A->menu_draw_string(311-A->text_width(s), 2, COL_DIM<<4, s, 0, 319);
	for(i=0; i<ROWS; i++)
		list_row(i);
	A->menu_draw_string(16, 220, COL_DIM<<4, "A: Play    B: Back    START: Controls", 0, 311);
}


static void list_move(int to)
{
	int old = sel, old_top = top;

	if(to<0)
		to = 0;
	if(to>=vid_num)
		to = vid_num-1;
	if(to==sel)
		return;
	sel = to;
	if(sel<top)
		top = sel;
	if(sel>=top+ROWS)
		top = sel-ROWS+1;
	A->sfx_play(SFX_MOVE);
	if(top!=old_top){
		list_draw();
	}else{
		list_row(old-top);
		list_row(sel-top);
		char s[24];
		A->snprintf(s, sizeof(s), "%d / %d", sel+1, vid_num);
		A->put_box(200, 2, 319, 17, COL_CLEAR);
		A->menu_draw_string(311-A->text_width(s), 2, COL_DIM<<4, s, 0, 319);
	}
}


void app_main(const APP_API *api)
{
	A = api;
	if(A->version<APP_API_VERSION)
		return;

	// The MCU's background music and GIF off: the reads have it to themselves (LOADDISC with
	// an index of 0xFFFF stops both and loads nothing)
	SS_ARG = 0xffff;
	SS_CMD = SSCMD_LOADDISC;
	while(SS_CMD);

	list_load();
	list_load_avi();
	list_sort();
	list_draw();
	A->screen_fade(0);
	if(list_msg)
		A->toast_show(list_msg, 4000);
	while(1){
		u32 c = A->conio_getc();
		if(c==0){
			A->theme_tick();
			if(A->toast_tick())
				list_draw();
			continue;
		}
		if(BUTTON_DOWN(c, PAD_B)){
			A->sfx_play(SFX_BACK);
			return;                                    // app_exit(): the main menu
		}
		if(vid_num==0)
			continue;
		if(BUTTON_DOWN(c, PAD_UP))
			list_move(sel-1);
		else if(BUTTON_DOWN(c, PAD_DOWN))
			list_move(sel+1);
		else if(BUTTON_DOWN(c, PAD_LT))
			list_move(sel-ROWS);
		else if(BUTTON_DOWN(c, PAD_RT))
			list_move(sel+ROWS);
		else if(BUTTON_DOWN(c, PAD_START)){
			A->controls_popup(LIST_HELP, NULL);
			list_draw();
		}else if(BUTTON_DOWN(c, PAD_A) || BUTTON_DOWN(c, PAD_C)){
			A->sfx_play(SFX_OK);
			char *err = (vids[sel].avi)? avi_play(sel) : play(sel);
			list_draw();
			A->screen_fade(0);
			if(err)
				A->toast_show(err, 3000);
		}
	}
}

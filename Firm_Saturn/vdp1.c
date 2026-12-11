/*
 * VDP1 helpers shared by the carousel, the box view and the manual reader.
 *
 * Command lists, double-buffered. VDP1 redraws every frame (1-cycle auto mode) starting at
 * command 0, which only jumps to one of two lists. A screen writes its next list into the other
 * one and swaps it in by rewriting the jump's link (one 16-bit write), so VDP1 always draws a
 * whole list: a list rewritten just as VDP1 started on it showed half old, half new, and
 * flickered. A list can be written again once VDP1 has gone on to the other (vdp1_list_free()).
 *
 * Texture uploads. While the CPU writes VDP1 VRAM, VDP1 waits, and a frame VDP1 can't finish
 * in time shows half drawn: loading a box back, discs or a manual page mid-animation flickered.
 * So textures are made in SDRAM and queued; vdp1_pump() copies them a little at a time, only
 * while VDP1 has finished drawing its frame (EDSR.CEF), or while it's stopped (vdp1_run(0)):
 * the frame change clears CEF every vblank and nothing sets it again with no drawing, so a
 * stopped VDP1 reads "not finished" for ever. The box view's reload after the reader waited
 * its whole cap on it, got one texture in from vdp1_flush()'s forced copy, and the rest popped
 * in with the screen up (2026-10-26).
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

#define VDP1_VRAM16   ((volatile u16*)VDP1_RAM)
#define LIST_A        0x0020          // 63 commands, up to the Gouraud tables at 0x800
#define LIST_B        0x0900          // 56 commands, up to the carousel's cover slots at 0x1000
#define UP_NUM        16              // queued uploads
#define UP_CHUNK      256             // u16s copied between looks at EDSR
#define UP_CALL       4               // ... chunks a call at most (~0.5 ms): a whole idle stretch at
                                      // once made the box view's case miss frames coming out
#define STAGE_ADDR    GSTAT_FILE_ADDR // SDRAM for textures being made: idle while VDP1 screens run
#define STAGE_SIZE    0xc0000         // up to MAN_COVER_ADDR

typedef struct {
	u32 dst;            // VDP1 VRAM byte offset
	u16 *src;
	int n;              // u16s left
}UPJOB;

static UPJOB upq[UP_NUM];
static int up_num;
static int running;                    // VDP1 draws every frame (PTMR 2): uploads wait for CEF
static u32 list_back = LIST_B;         // the list written next
static u32 flipped;
static u32 stage_top;


// VDP1 drawing every frame (1-cycle auto mode), or stopped. The one place PTMR is written, so
// vdp1_pump() knows whether to wait for the end of a frame.
void vdp1_run(int on)
{
	VDP1_REG_PTMR = (on)? 2 : 0;
	running = on;
}

/******************************************************************************/
// Command lists


// A new frame since the last call: 1 the vblank seen starting, 2 a frame's time gone by since the
// last one without it (a call ran over the vblank, ~1.4 ms in 240 lines). A screen steps its
// motion and builds its next list then: VDP1 draws it from the next frame either way, so a list
// built a little late still makes it, where waiting for the next vblank showed the old one twice
// (the box view's case stuttered as its lid opened).
static int fr_vb;
static u32 fr_t;

int frame_new(void)
{
	int vb = TVSTAT&VBLANK, r = 0;
	u32 now = get_timer(), period = (TVSTAT&PAL)? HZ/50 : HZ*1001/60000;

	if(vb && !fr_vb){
		fr_t = now;
		r = 1;
	}else if(!vb && now-fr_t > period+MS2TICK(1)){
		fr_t = (now-fr_t > 3*period)? now : fr_t+period;
		r = 2;
	}
	fr_vb = vb;
	return r;
}


// Point command 0 at an empty list A; B is written next. Call with VDP1 stopped.
void vdp1_lists_init(void)
{
	volatile u16 *c = VDP1_VRAM16;

	VDP1_VRAM16[LIST_A/2] = 0x8000;
	c[0] = 0x100a;                     // set local coordinates (0,0), then jump to the link
	c[1] = LIST_A>>3;
	c[6] = 0;
	c[7] = 0;
	list_back = LIST_B;
	flipped = get_timer() - MS2TICK(100);
}


// May the next list be written? Not while VDP1 is still in it (it was being drawn until the
// last swap). Always while VDP1 is stopped (COPR stands still then: the 40 ms fallback was all
// that let a list through, at every one the box view built in the dark); after 40 ms anyway.
// VDP1 is drawing a list every frame (vdp1_run(1), not stopped since).
int vdp1_running(void)
{
	return running;
}


int vdp1_list_free(void)
{
	u32 a = VDP1_REG_COPR<<3, end = (list_back==LIST_A)? 0x800 : 0x1000;

	return !running || a<list_back || a>=end || get_timer()-flipped > (u32)MS2TICK(40);
}


// One VDP1 command, n-th in the list being written. v holds the four vertices A, B, C, D as
// x,y pairs; A..D are the texture's top-left, top-right, bottom-right and bottom-left corners.
void vdp1_quad(int n, int ctrl, int pmod, int colr, int srca, int size, int grda, int *v)
{
	volatile u16 *c = VDP1_VRAM16 + (list_back + n*32)/2;
	int i;

	c[0] = ctrl;
	c[1] = 0;
	c[2] = pmod;
	c[3] = colr;
	c[4] = srca;
	c[5] = size;
	for(i=0; i<8; i++)
		c[6+i] = v[i];
	c[14] = grda;
	c[15] = 0;
}


// End the list being written at command n and hand it to VDP1 from its next frame.
void vdp1_list_end(int n)
{
	VDP1_VRAM16[(list_back + n*32)/2] = 0x8000;
	VDP1_VRAM16[1] = list_back>>3;
	list_back = (list_back==LIST_A)? LIST_B : LIST_A;
	flipped = get_timer();
}


/******************************************************************************/
// Texture uploads


// Copy n u16s from src (SDRAM, which must stay as it is until it's done) to VDP1 VRAM at dst.
void vdp1_upload(u32 dst, void *src, int n)
{
	if(up_num==UP_NUM)
		vdp1_flush();
	upq[up_num].dst = dst;
	upq[up_num].src = (u16*)src;
	upq[up_num].n = n;
	up_num += 1;
	vdp1_pump();
}


// Copy what's queued while VDP1 isn't drawing (its frame finished, or it's stopped). Returns the
// uploads still to do.
int vdp1_pump(void)
{
	int i, budget = UP_CALL;

	while(up_num && (!running || (VDP1_REG_EDSR&0x0002)) && budget--){
		UPJOB *j = &upq[0];
		int n = (j->n<UP_CHUNK)? j->n : UP_CHUNK;
		volatile u16 *d = VDP1_VRAM16 + j->dst/2;
		if(((u32)j->src&3)==0 && (j->dst&3)==0 && (n&1)==0){
			// 32 bits at a time: half the accesses over the cartridge bus (2026-10-26)
			volatile u32 *d32 = (volatile u32*)d;
			u32 *s32 = (u32*)j->src;
			for(i=0; i<n/2; i++)
				d32[i] = s32[i];
		}else{
			for(i=0; i<n; i++)
				d[i] = j->src[i];
		}
		j->dst += n*2;
		j->src += n;
		j->n -= n;
		if(j->n==0){
			up_num -= 1;
			for(i=0; i<up_num; i++)
				upq[i] = upq[i+1];
		}
	}
	return up_num;
}


int vdp1_busy(void)
{
	return up_num;
}


// The u16s still to copy of the upload at the head of the queue (0: none): a caller that
// queued one big texture can use the part that's in (the main menu's tiles turn while their
// set is on its way).
int vdp1_left(void)
{
	return (up_num)? upq[0].n : 0;
}


// Drop every queued upload (what's done stays). The main menu, when the highlight moves on
// before the last tile's set has finished going into the one slot both want.
void vdp1_cancel(void)
{
	up_num = 0;
}


// Finish the uploads (in VDP1's idle time; after half a second, whatever it's doing).
void vdp1_flush(void)
{
	u32 start = get_timer();
	int i;

	while(vdp1_pump() && get_timer()-start < (u32)MS2TICK(500))
		;
	while(up_num){
		UPJOB *j = &upq[0];
		for(i=0; i<j->n; i++)
			VDP1_VRAM16[j->dst/2 + i] = j->src[i];
		up_num -= 1;
		for(i=0; i<up_num; i++)
			upq[i] = upq[i+1];
	}
}


// SDRAM to make a texture in, before vdp1_upload(). Reused once the uploads are done.
u16 *vdp1_stage(int bytes)
{
	if(!up_num)
		stage_top = 0;
	if(stage_top+bytes > STAGE_SIZE){
		vdp1_flush();
		stage_top = 0;
	}
	u16 *p = (u16*)(STAGE_ADDR + stage_top);
	stage_top += (bytes+15)&~15;
	return p;
}

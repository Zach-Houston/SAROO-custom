/*
 * Video snaps: after the carousel rests on a game for a moment, stream its clip from
 * /SAROO/snaps/<game folder>.vid and show it full screen behind the covers.
 *
 * .vid files come from tools/snaptool (format described there): a header with an RGB555
 * palette, then 8-bit frames. Frames are read in chunks with non-blocking SSCMD_FILERD
 * requests into spare SDRAM and copied as they are into one of two buffers in the NBG1
 * bitmap, which the carousel otherwise leaves unused. VDP2 doubles them to full screen and
 * blends them over the backdrop, so the covers keep all of VDP1's drawing time.
 *
 * Only one MCU request may be outstanding at a time: the carousel's cover loader and this
 * player take turns (video_busy(), and the mcu_free argument of video_tick()).
 *
 * The grid view shows the clip small, in its info panel: video_to_sprite() sends the frames to
 * two buffers in VDP1 VRAM instead (copied in between VDP1's frames), and the grid draws the
 * newest as an 8-bit sprite in the clip's palette (CRAM 256.., as NBG1 has it).
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

#ifndef VID_HDR_ADDR
#define VID_HDR_ADDR   0x22100000      // header and palette, 2 KB
#define VID_BUF_ADDR   0x22100800      // two chunk buffers
#endif
#define VID_BUF_SIZE   0x70000         // 23 frames of 160x120; both end at 0x221e0800 (GLIST_GROUP_ADDR)
#define NBG1_VRAM      (VDP2_VRAM+0x20000)   // 512x256 8bpp bitmap; buffers at rows 0 and 128
#define NBG1_CRAM      ((volatile u32*)VDP2_CRAM + 256)
#define VID_DWELL_MS   750             // the carousel's wait before a clip (scrolling past starts none)
#define VID_FADE_MS    500
#define VID_CC_FULL    14              // NBG1 colour-calc ratio when faded in (31 = invisible)

#define V_IDLE   0
#define V_DWELL  1
#define V_PROBE  2
#define V_PLAY   3
#define V_NONE   4

typedef struct {
	int start;      // first frame held
	int count;
	int state;      // 0 empty, 1 loading, 2 ready
}VCHUNK;

static int v_state, v_game;
static u32 v_since;                    // timer at selection / start of playback
static int v_dwell = VID_DWELL_MS;     // ms from selection to the clip's first read
static int v_wait = VID_DWELL_MS;      // ... for the next video_select() (video_wait())
static char v_name[200];               // name being probed (folder name, then shorter)
static int v_w, v_h, v_fps, v_frames, v_fbytes, v_data, v_chunk;
static u16 v_pal[256];
static VCHUNK chunks[2];
static int v_loading = -1;             // chunk being read, -1 none; -2 header probe
static int v_cur;                      // next frame to show
static u32 v_next;                     // timer value for the next frame
static int v_buf;                      // NBG1 buffer the next frame is copied into
static int v_pending = -1;             // buffer to show at the next vblank, -1 none
static int v_decoded;                  // a frame has been copied for this clip
static int v_shown;                    // NBG1 is showing the video
static int v_dirty;                    // NBG1 bitmap, palette or scaling changed for video
static int v_stale;                    // outstanding read belongs to a previous game
static u32 saved_pal[256];             // NBG1 palette of the boot menu's cover/GIF
static int v_shift;                    // bitmap rows the picture is scrolled up (the carousel's floor)
static u32 v_vram;                     // the grid's box: VDP1 VRAM of its two frames (0: NBG1)
static int v_show = -1;                // ... the one to draw, -1 none yet
static int d_y = -1;                   // NBG1: the next row of the frame being copied, -1 none
static u32 *d_src;                     // ... from (the chunk buffer)
static volatile u32 *d_dst;            // ... to
static int d_free = -1;                // ... the chunk to free once it's copied, -1 none

static int no_video[8];                // recent games known to have no clip
static int no_video_pos;

/******************************************************************************/


static void path_of(char *buf, int size)
{
	snprintf(buf, size, "/SAROO/snaps/%s.vid", v_name);
	buf[size-1] = 0;
}


// Drop the last "(...)" or "[...]" tag: "Astal (USA) (Rev A)" -> "Astal (USA)". 0 if none left.
static int strip_tag(char *name)
{
	int n = strlen(name);

	while(n>0 && name[n-1]==' ')
		n -= 1;
	if(n==0 || (name[n-1]!=')' && name[n-1]!=']'))
		return 0;
	char open = (name[n-1]==')')? '(' : '[';
	while(n>0 && name[n-1]!=open)
		n -= 1;
	if(n<=1)
		return 0;
	n -= 1;
	while(n>0 && name[n-1]==' ')
		n -= 1;
	if(n==0)
		return 0;
	name[n] = 0;
	return 1;
}


static int known_missing(int game)
{
	int i;

	for(i=0; i<8; i++){
		if(no_video[i]==game+1)
			return 1;
	}
	return 0;
}


static void issue_probe(void)
{
	char path[256];

	path_of(path, sizeof(path));
	read_file_start(path, 0, 2048, VID_HDR_ADDR);
	v_loading = -2;
}


static int parse_header(void)
{
	u8 *h = (u8*)VID_HDR_ADDR;
	int i;

	if(h[0]!='S' || h[1]!='V' || h[2]!='I' || h[3]!='D')
		return -1;
	v_w      = (h[6]<<8) | h[7];
	v_h      = (h[8]<<8) | h[9];
	v_fps    = (h[10]<<8) | h[11];
	v_frames = (h[12]<<24) | (h[13]<<16) | (h[14]<<8) | h[15];
	v_fbytes = (h[16]<<24) | (h[17]<<16) | (h[18]<<8) | h[19];
	v_data   = (h[20]<<24) | (h[21]<<16) | (h[22]<<8) | h[23];

	if(v_w<8 || v_w>160 || (v_w&7) || v_h<1 || v_h>120 || v_fps<1 || v_fps>60 ||
			v_frames<1 || v_fbytes!=v_w*v_h || v_data<32+512)
		return -1;

	for(i=0; i<256; i++){
		v_pal[i] = (h[32+i*2]<<8) | h[33+i*2];
	}
	v_chunk = VID_BUF_SIZE/v_fbytes;
	if(v_chunk>32)
		v_chunk = 32;
	return 0;
}


static void issue_chunk(int c, int start)
{
	char path[256];
	int count = v_frames-start;

	if(count>v_chunk)
		count = v_chunk;
	chunks[c].start = start;
	chunks[c].count = count;
	chunks[c].state = 1;

	path_of(path, sizeof(path));
	read_file_start(path, v_data + start*v_fbytes, count*v_fbytes, VID_BUF_ADDR + c*VID_BUF_SIZE);
	v_loading = c;
}


static int chunk_with(int frame)
{
	int c;

	for(c=0; c<2; c++){
		if(chunks[c].state==2 && frame>=chunks[c].start && frame<chunks[c].start+chunks[c].count)
			return c;
	}
	return -1;
}


#define VID_ROWS       8               // NBG1 rows copied a call


// Start a frame into the buffer not shown. NBG1's is copied VID_ROWS rows a call (decode_rows()):
// a whole frame at once, from the cartridge's slow SDRAM, took milliseconds and the screen's
// vblank went by meanwhile (the box view's case missed frames while its lid opened).
static void decode_frame(int c, int frame)
{
	u32 *src = (u32*)(VID_BUF_ADDR + c*VID_BUF_SIZE + (frame-chunks[c].start)*v_fbytes);

	if(v_vram){
		// the grid's box: into VDP1 VRAM, between its frames (shown once it's in)
		vdp1_upload(v_vram + v_buf*VBOX_BYTES, (u16*)src, v_w*v_h/2);
		v_pending = v_buf;
		v_buf ^= 1;
		v_decoded = 1;
		return;
	}
	d_src = src;
	d_dst = (volatile u32*)(NBG1_VRAM + v_buf*128*512);
	d_y = 0;
}


// Up to n more rows of the frame being copied; shown at the next vblank once it's all in.
static void decode_rows(int n)
{
	int x, w = v_w/4;

	for(; n>0 && d_y<v_h; n--, d_y++){
		for(x=0; x<w; x++)
			d_dst[x] = *d_src++;
		d_dst += 512/4;
	}
	if(d_y<v_h)
		return;
	d_y = -1;
	if(d_free>=0)
		chunks[d_free].state = 0;
	d_free = -1;
	v_pending = v_buf;
	v_buf ^= 1;
	v_decoded = 1;
}


/******************************************************************************/
// NBG1 control


// Take NBG1 over: remember its palette (the boot menu's cover/GIF), load the clip's.
static void nbg1_claim(void)
{
	int i;

	if(!v_dirty){
		for(i=0; i<256; i++){
			saved_pal[i] = NBG1_CRAM[i];
		}
		v_dirty = 1;
	}
	for(i=0; i<256; i++){
		u32 c = v_pal[i];
		NBG1_CRAM[i] = ((c&0x7c00)<<9) | ((c&0x03e0)<<6) | ((c&0x001f)<<3);
	}
}


static void nbg1_show(int buf)
{
	int zx = v_w*256/320, zy = v_h*256/240;   // 8.8 coordinate increments

	if(v_vram){
		v_show = buf;                  // the grid draws it
		return;
	}
	SCXIN1 = 0;  SCXDN1 = 0;
	SCYIN1 = buf*128 + v_shift;  SCYDN1 = 0;
	if(!v_shown){
		ZMXIN1 = zx>>8;  ZMXDN1 = (zx&0xff)<<8;
		ZMYIN1 = zy>>8;  ZMYDN1 = (zy&0xff)<<8;
		CCRNA  = 31<<8;
		PRINA  = 0x0207;            // NBG1 under the sprites (6) and the text (7)
		CCCTL  = 0x0002;            // blend NBG1 with the backdrop
		BGON   = 0x0203;            // NBG0 + NBG1, NBG1 palette index 0 opaque
		v_shown = 1;
	}
}


static void nbg1_hide(void)
{
	v_show = -1;
	if(v_shown){
		BGON  = 0x0001;
		CCCTL = 0x0000;
		v_shown = 0;
	}
	v_pending = -1;
	d_y = -1;
	d_free = -1;
}


// Give NBG1 back as it was, minus the bitmap (whoever uses it redraws that).
static void nbg1_release(void)
{
	int i;

	nbg1_hide();
	if(!v_dirty)
		return;
	ZMXIN1 = 1;  ZMXDN1 = 0;
	ZMYIN1 = 1;  ZMYDN1 = 0;
	SCYIN1 = 0;
	PRINA  = 0x0707;
	for(i=0; i<256; i++){
		NBG1_CRAM[i] = saved_pal[i];
	}
	memset((void*)NBG1_VRAM, 0, 240*512);
	v_dirty = 0;
}


/******************************************************************************/


// The grid: the clip stopped and no frame to draw (video_frame() gives 0), but NBG1's palette
// (CRAM 256..) left as the clip set it: the frame VDP1 is showing still draws the clip's sprite
// with it. Once a frame without the sprite has been shown, video_select(-1) puts the palette
// back; put back at once, the sprite flashed in the carousel's colours (2026-10-26).
void video_hide(void)
{
	v_show = -1;
	v_pending = -1;
	v_state = V_IDLE;
	if(v_loading!=-1)
		v_stale = 1;
}


// The grid's video box: frames go to VDP1 VRAM at vram (two, VBOX_BYTES apart) for the grid to
// draw (video_frame()); 0: back to NBG1, full screen. Stops the clip playing.
void video_to_sprite(u32 vram)
{
	video_select(-1);
	v_vram = vram;
	v_show = -1;
}


// The grid: the frame to draw now, its VDP1 VRAM address and size; 0 if none (yet).
u32 video_frame(int *w, int *h)
{
	if(!v_vram || v_show<0)
		return 0;
	*w = v_w;
	*h = v_h;
	return v_vram + v_show*VBOX_BYTES;
}


// Scroll the picture up by rows of the clip (the carousel: 14, so it's centred above its floor;
// the rows that come in at the bottom are under the floor).
void video_yshift(int rows)
{
	v_shift = rows;
}


// The wait before the next video_select()'s clip starts, instead of the carousel's 0.75 s: the
// grid's is short, the box view's 0 (its own reads go first: its video_tick()'s mcu_free).
void video_wait(int ms)
{
	v_wait = ms;
}


// The carousel selection changed: stop the current clip. game = -1 for none. The same game
// again (the box view's, from the carousel) plays on, with the new wait if it hasn't started.
void video_select(int game)
{
	v_dwell = v_wait;
	v_wait = VID_DWELL_MS;
	if(game==v_game && v_state!=V_IDLE)
		return;

	if(v_loading!=-1)
		v_stale = 1;           // let the outstanding read finish, then ignore it
	v_game = game;
	v_state = (game<0)? V_IDLE : V_DWELL;
	v_since = get_timer();
	if(game<0)
		nbg1_release();
	else
		nbg1_hide();
}


int video_busy(void)
{
	return v_loading!=-1;
}


// Call often. mcu_free: the cover loader has no request outstanding.
void video_tick(int mcu_free)
{
	u32 now = get_timer();

	// Flip to the newest frame during vblank (the grid's: once it's in VDP1 VRAM), fading in
	// over the first VID_FADE_MS.
	if(v_pending>=0 && (TVSTAT&VBLANK) && !(v_vram && vdp1_busy())){
		nbg1_show(v_pending);
		v_pending = -1;
	}
	if(v_shown){
		int ms = (now-v_since)/(HZ/1000);
		CCRNA = (ms>=VID_FADE_MS)? VID_CC_FULL<<8 : (31 - (31-VID_CC_FULL)*ms/VID_FADE_MS)<<8;
	}

	// Collect a finished read.
	if(v_loading!=-1){
		int retv = read_file_poll();
		if(retv==-2)
			return;

		int what = v_loading;
		v_loading = -1;
		if(v_stale){
			v_stale = 0;
			if(what>=0)
				chunks[what].state = 0;
			return;
		}

		if(what==-2){
			if(retv>=32+512 && parse_header()==0){
				chunks[0].state = 0;
				chunks[1].state = 0;
				v_cur = 0;
				v_decoded = 0;
				v_state = V_PLAY;
				nbg1_claim();
			}else if(!strip_tag(v_name)){
				no_video[no_video_pos] = v_game+1;
				no_video_pos = (no_video_pos+1)&7;
				v_state = V_NONE;
			}
			// else: probe the shorter name on a later tick
		}else if(retv>0){
			chunks[what].count = retv/v_fbytes;
			chunks[what].state = (chunks[what].count)? 2 : 0;
			if(chunks[what].count==0)
				v_state = V_NONE;
		}else{
			chunks[what].state = 0;
			v_state = V_NONE;
		}
		return;
	}
	if(!mcu_idle())
		mcu_free = 0;                      // a read someone left going (a zoom): later

	if(v_state==V_DWELL){
		if(now-v_since < (u32)MS2TICK(v_dwell) || !mcu_free)
			return;
		if(known_missing(v_game)){
			v_state = V_NONE;
			return;
		}
		strncpy(v_name, list_name(v_game), sizeof(v_name)-1);
		v_name[sizeof(v_name)-1] = 0;
		v_state = V_PROBE;
		issue_probe();
		return;
	}

	if(v_state==V_PROBE){
		if(mcu_free)
			issue_probe();
		return;
	}

	if(v_state!=V_PLAY)
		return;

	// Keep the chunk after the current one loading.
	if(mcu_free){
		int c = chunk_with(v_cur);
		if(c<0){
			if(chunks[0].state==0)
				issue_chunk(0, v_cur);
			else if(chunks[1].state==0)
				issue_chunk(1, v_cur);
		}else{
			int next = chunks[c].start+chunks[c].count;
			if(next>=v_frames)
				next = 0;
			int o = c^1;
			if(chunks[o].state==0 && chunk_with(next)<0)
				issue_chunk(o, next);
		}
	}

	// Show the next frame when it's due and loaded (the one being copied first).
	if(d_y>=0){
		decode_rows(VID_ROWS);
		return;
	}
	int ticks = HZ/v_fps;
	if(!v_decoded)
		v_next = now;
	if(v_pending<0 && (int)(now-v_next)>=0){
		int c = chunk_with(v_cur);
		if(c<0){
			v_next = now;      // not loaded yet: hold the last frame
			return;
		}
		if(!v_decoded)
			v_since = now;     // fade from the first frame
		decode_frame(c, v_cur);
		v_next += ticks;
		if((int)(now-v_next) > ticks*4)
			v_next = now;      // fell far behind (slow reads): don't race to catch up

		// Done with a chunk: free it for the next read.
		int last = chunks[c].start+chunks[c].count-1;
		v_cur += 1;
		if(v_cur>=v_frames)
			v_cur = 0;
		if(v_cur==0 || v_cur>last){
			if(d_y>=0)
				d_free = c;                // (once it's copied)
			else
				chunks[c].state = 0;
		}
	}
}


/******************************************************************************/

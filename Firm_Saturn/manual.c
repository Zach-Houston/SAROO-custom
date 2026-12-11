/*
 * The manual reader, opened from the box view's Manual stop: the game's manual, page by page,
 * from /SAROO/box/manual/<game>/us|jp/ (tools/manualtool, which also describes the files).
 *
 * A page comes at several sizes, all with the page's one palette: the overview (fitted to the
 * screen), 320 px wide (the screen's width), 512 px wide and, for Japanese manuals, 768 px
 * wide. X and Y step through them. They're read into the video
 * player's SDRAM (the video is stopped while reading) and shown on NBG1, in the menu's usual
 * 512x256 8bpp bitmap, so VRAM banks and access cycles stay as the menu always has them:
 *
 *  - Zoomed out, it's a booklet lying open, drawn by VDP1 from RGB copies of the overviews: the
 *    page being read in the middle, the facing page beside it, dimmed. Moving to the facing page
 *    slides the view over; past it, the leaf turns over on the spine (a distorted sprite,
 *    narrowing with the cosine of its angle, its free edge nearer and taller, shaded) while the
 *    view follows it to the next spread. The cover lies alone, as a closed booklet's would.
 *  - Zooming enlarges the overview with VDP2's own zoom, from the view being left to the one
 *    being zoomed to, over ZOOM_FRAMES. NBG1 has two bitmaps (banks A1 and B0): a whole new
 *    picture is written into the one not shown, and NBG1 switches to it at a vblank, with its
 *    view and palette (written into the shown one, a copy took longer than a frame and showed
 *    half done at the old picture's scale). When the sharp page has loaded it takes the overview's
 *    place (same palette, so only the detail changes): the bitmap becomes a window on the page
 *    that wraps both ways, and panning copies in the rows and columns coming into view.
 *  - Turning the page while zoomed slides it away while it fades into the backdrop (colour
 *    calculation), and brings the next one in from the other side.
 *
 * Japanese manuals read right to left: Left is the next page. B zooms right out, then closes.
 *
 * image_zoom() uses the same zoom for one picture (a box's front or back, a disc: boxtool --zoom
 * writes each as a one-page document), from where the box view draws it and back: no booklet, and VDP1 and its
 * VRAM are left as the box view has them, its scene showing under NBG1.
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

#define MAN_IDX_ADDR   0x22100800      // manual.idx: 32 bytes + 16 per page
#define MAN_IDX_MAX    0x2000
#define MAN_OV_ADDR    0x22102800      // the page's overview
#define MAN_OV_MAX     0x12000
#define MAN_Z_ADDR     0x22114800      // the page at 320, 512 or 768 px wide; ends at 0x221e0800
#define MAN_Z_MAX      0xcc000
#define PG_HDR         544             // page file: 32-byte header and the palette, then pixels

#define NBG1_A         ((volatile u32*)(VDP2_VRAM+0x20000))   // NBG1's bitmap, in its usual place
#define NBG1_B         ((volatile u32*)(VDP2_VRAM+0x40000))   // ... and a second (bank B0, else unused)
#define NBG1_CRAM      ((volatile u32*)VDP2_CRAM + 256)
#define BM_W           512             // NBG1's bitmap
#define BM_H           256
#define BM_OV          1               // in the bitmap: the overview
#define BM_Z           2               // ... a window on the zoomed page

#define ZOOM_FRAMES    12
#define TURN_FRAMES    7               // fading out; as many again fading in
#define TURN_SLIDE     40              // px the page moves while it turns
#define TURN_WAIT      120             // frames to wait for the next page before showing it anyway
#define PAN_SLOW       3               // px per frame when a direction is first held ...
#define PAN_FAST       10              // ... speeding up to this
#define IMG_DIM        112             // image_zoom(): the caller's scene darkened this much (of 255)

#define VDP1_VRAM16    ((volatile u16*)VDP1_RAM)
#define TEX_BASE       0x01000         // VDP1 VRAM the box view lends the booklet: 0x1000..0x79000,
#define TEX_END        0x79000         // bar its case front's slot (it reloads the rest afterwards)
#define TEX_MAX        0x10000         // a page, RGB555 (bigger overviews are shrunk to fit). Six
#define TEX_NUM        6               // fit, wherever the front is: the spread shown, and either side
#define GOURAUD_BOOK   0x0860          // VDP1 VRAM: the booklet's Gouraud tables, 8 bytes each
#define BOOK_H         200             // a page's height on screen, the booklet open
#define BOOK_Y         ((fbh-BOOK_H)/2)
#define FLIP_FRAMES    24
#define FOCUS_FRAMES   12
#define FOLD_W         6               // the shadow in the fold, each side of the spine
#define MAN_STAGE_ADDR MAN_COVER_ADDR   // an overview read for its texture (the box view's buffer)
#define RGB(r, g, b)   (0x8000 | ((b)<<10) | ((g)<<5) | (r))

#define IMG_HELP       "X / Y\tZoom in / out\nD-pad\tMove around\nB\tBack to the box"
#define MAN_HELP       "\xc2\xab \xc2\xbb\tTurn the page\nX / Y\tZoom in / out\nD-pad\tMove around (zoomed)\n" \
                       "L / R\tTurn the page (zoomed)\nZ\tUS / Japanese manual\nB\tZoom out / close"

static char m_dir[GSTAT_KEY_MAX+32];   // "/SAROO/box/manual/<game>/"
static char *m_sub = "us/";            // the document's folder in it: "us/", "jp/"; "" for an image
static int m_single, m_rect[4];        // image_zoom(): one picture; where it lies on screen (x y w h)
static int m_dim;                      // ... how dark its scene is: 0..IMG_DIM
static int m_langs, m_lang;            // bit 0 US, bit 1 Japanese; the one open (0 US, 1 Japanese)
static int m_pages, m_rtl, m_zw[4];    // zoomed widths, m_zw[1..3]: 320, 512, 768 (0: none)
static int m_page, m_level;            // page (from 0); 0 overview, 1.. zoomed
static int m_vx, m_vy;                 // zoomed: the view's top-left, in the level's pixels
static int ov_page = -1;               // page whose overview is at MAN_OV_ADDR
static int z_page = -1, z_level;       // page and size at MAN_Z_ADDR
static int ld, ld_page, ld_level;      // read in progress: 1 overview, 2 zoomed; 0 none
static int bad = -1;                   // page*4+level that couldn't be read: not asked for again
static int bm, bm_page, bm_level;      // in the bitmap: 0 nothing, BM_OV, BM_Z; of which page, size
static int pal_page = -1;              // page whose palette is in CRAM
static int ring_x, ring_y;             // BM_Z: the page's columns ring_x.. and rows ring_y.. held
static volatile u32 *bm_show = NBG1_A; // the bitmap on screen; a new picture goes into the other one
static volatile u32 *bm_to = NBG1_A;   // ... where ring_rows() and ring_cols() write
static int bm_flip;                    // the other one holds a new picture, to show at the next vblank
static u32 pal_next;                   // ... with the palette of this page file
static u16 cycb0l, cycb0u;             // bank B0's access cycles before the reader set them
static int anim, a_from[3], a_to[3];   // zoom: frames left, and its views (ov x, y, step; 8.8)
static int anim_hold;                  // frames the zoom waits for the booklet to leave the screen
static int turn, turn_dir, turn_to, turn_wait;

typedef struct {
	u32 addr;           // VDP1 VRAM
	int page;           // -1: none
	int w, h;
}PTEX;

static PTEX ptex[TEX_NUM];             // the booklet's page textures
static int tex_n;                      // how many fit (TEX_NUM, unless VRAM runs short)
static int tex_slot;                   // the one being read into
static int tex_up = -1, tex_up_page;   // the one going into VRAM, and its page
static int cam;                        // the booklet: x (the spine at 0) at the screen's middle
static int focus_t, focus_from;        // moving across the spread: frames left, from where
static int flip_t, flip_dir, flip_wait;// a leaf turning: frame (0 none), +1 on / -1 back; waiting
static int book_dir = 1;               // the way the reader is going, for reading ahead
static int book_dirty, book_live;      // VDP1's list wants rebuilding; it shows the booklet
static int vbn, book_built = -1;       // frames (vblanks) seen; the one the list was last built in
static int held, held_frames;
static int last_vb;
static u32 saved_pal[256];

/******************************************************************************/


static int be16(u8 *p)
{
	return (p[0]<<8) | p[1];
}


static int clamp(int v, int lo, int hi)
{
	return (v<lo)? lo : (v>hi)? hi : v;
}


static u8 *entry(int p)
{
	return (u8*)MAN_IDX_ADDR + 32 + p*16;
}


static int lv_w(int p, int level)
{
	return (level)? m_zw[level] : be16(entry(p)+4);
}


static int lv_h(int p, int level)
{
	return be16(entry(p) + 6 + 2*level);
}


static int max_level(void)
{
	int n = 3;

	while(n>0 && m_zw[n]==0)
		n -= 1;
	return n;
}


/******************************************************************************/
// Loading


// Read the document's manual.idx, m_dir + m_sub (blocking; nothing else may be reading). 0 if
// it's usable.
static int open_doc(void)
{
	char path[GSTAT_KEY_MAX+48];
	u8 *h = (u8*)MAN_IDX_ADDR;

	snprintf(path, sizeof(path), "%s%smanual.idx", m_dir, m_sub);
	int len = read_file(path, 0, MAN_IDX_MAX, h);
	if(len<32 || h[0]!='S' || h[1]!='M' || h[2]!='A' || h[3]!='N' || be16(h+4)!=2)
		return -1;
	int n = be16(h+6), i;
	if(n<1 || 32+n*16>len)
		return -1;
	m_pages = n;
	m_rtl = h[8];
	m_zw[0] = 0;
	for(i=1; i<=3; i++){
		m_zw[i] = (i<h[9])? be16(h+8+2*i) : 0;
		if((m_zw[i]&7) || m_zw[i]>1024)
			return -1;
	}
	ov_page = z_page = pal_page = bad = -1;
	return 0;
}


static int open_lang(int lang)
{
	m_sub = (lang)? "jp/" : "us/";
	if(open_doc()<0)
		return -1;
	m_lang = lang;
	return 0;
}


static int page_ok(u32 addr, int len, int w, int h)
{
	u8 *b = (u8*)addr;

	return len>=PG_HDR+w*h && b[0]=='S' && b[1]=='P' && b[2]=='A' && b[3]=='G' &&
			be16(b+6)==w && be16(b+8)==h && be16(b+10)==2;
}


static void page_path(char *path, int size, int p, int level)
{
	static char *ext[4] = {"ov", "z0", "z1", "z2"};

	snprintf(path, size, "%s%sp%03d.%s", m_dir, m_sub, p+1, ext[level]);
}


static void request(int p, int level)
{
	char path[GSTAT_KEY_MAX+48];

	page_path(path, sizeof(path), p, level);
	if(level){
		z_page = -1;
		read_file_start(path, 0, MAN_Z_MAX, MAN_Z_ADDR);
	}else{
		ov_page = -1;
		read_file_start(path, 0, MAN_OV_MAX, MAN_OV_ADDR);
	}
	ld = (level)? 2 : 1;
	ld_page = p;
	ld_level = level;
}


/******************************************************************************/
// The booklet's pages: page 0 the cover, alone; then spreads of an odd page (read first) and the
// even one after it. The first page of a spread lies on the left, on the right if Japanese.


static int side_of(int p)              // -1 left of the spine, +1 right
{
	return ((p&1)? 1 : -1) * ((m_rtl)? 1 : -1);
}


static int partner(int p)              // the facing page, or -1
{
	int q = (p&1)? p+1 : p-1;

	return (p==0 || q>=m_pages)? -1 : q;
}


static int page_sw(int p)              // width on screen
{
	return BOOK_H*lv_w(p, 0)/lv_h(p, 0);
}


static int centre_of(int p)            // the middle of page p, from the spine
{
	return side_of(p)*page_sw(p)/2;
}


static PTEX *tex_of(int p)
{
	int i;

	for(i=0; i<tex_n; i++){
		if(p>=0 && ptex[i].page==p)
			return &ptex[i];
	}
	return NULL;
}


// The pages the booklet wants, most first: the spread shown, then the two a turn the way the
// reader is going would bring (or is bringing), then the two the other way.
static int book_wanted(int *w)
{
	int s = (m_page+1)/2, pf = 2*s-1, ps = 2*s, n = 0, i, k;
	int c[6];
	int dir = (flip_t || flip_wait)? flip_dir : book_dir;

	c[0] = m_page;
	c[1] = partner(m_page);
	c[2] = (dir>0)? ps+1 : pf-1;
	c[3] = (dir>0)? ps+2 : pf-2;
	c[4] = (dir>0)? pf-1 : ps+1;
	c[5] = (dir>0)? pf-2 : ps+2;
	for(i=0; i<6; i++){
		if(c[i]<0 || c[i]>=m_pages)
			continue;
		for(k=0; k<n && w[k]!=c[i]; k++)
			;
		if(k==n)
			w[n++] = c[i];
	}
	return n;
}


// The overview just read, as an RGB texture (shrunk if it won't fit TEX_MAX).
static void tex_fill(PTEX *t, int p)
{
	u8 *h = (u8*)MAN_STAGE_ADDR;
	int w = be16(h+6), ht = be16(h+8), tw = w, th = ht, x, y;
	u16 *dst, *px;

	while(tw*th*2>TEX_MAX){
		tw -= 8;
		th = ht*tw/w;
	}
	px = dst = vdp1_stage(tw*th*2);
	for(y=0; y<th; y++){
		u8 *src = h + PG_HDR + (y*ht/th)*w;
		for(x=0; x<tw; x++){
			int c = src[x*w/tw];
			*dst++ = (c)? be16(h+32+c*2) : 0;
		}
	}
	vdp1_upload(t->addr, px, tw*th);
	t->w = tw;
	t->h = th;
	tex_up = t-ptex;
	tex_up_page = p;
}


static void tex_setup(u32 keep)
{
	u32 a = TEX_BASE;
	int n = 0;

	while(n<TEX_NUM && a+TEX_MAX<=TEX_END){
		if(a<keep+0xc000 && a+TEX_MAX>keep){
			a = keep+0xc000;
			continue;
		}
		ptex[n].addr = a;
		ptex[n++].page = -1;
		a += TEX_MAX;
	}
	tex_n = n;
}


static int booklet(void)               // the booklet is up (not zoomed or zooming)
{
	return !m_single && m_level==0 && !anim;
}


/******************************************************************************/


// Collect a finished read, or ask for what the screen needs next: the booklet's pages; zoomed,
// the page's overview (the next page's, while turning), then its zoomed size.
static void loader(void)
{
	char path[GSTAT_KEY_MAX+48];
	int w[6], n, i, k;

	if(vdp1_pump())
		return;                        // a page is still going into VRAM
	if(tex_up>=0){
		ptex[tex_up].page = tex_up_page;
		tex_up = -1;
		book_dirty = 1;
	}
	if(ld==3){
		int len = read_file_poll();
		if(len==-2)
			return;
		ld = 0;
		if(page_ok(MAN_STAGE_ADDR, len, lv_w(ld_page, 0), lv_h(ld_page, 0)))
			tex_fill(&ptex[tex_slot], ld_page);
		else
			bad = ld_page*4;
		return;
	}
	if(ld){
		int len = read_file_poll();
		if(len==-2)
			return;
		int p = ld_page, level = ld_level;
		ld = 0;
		if(page_ok((level)? MAN_Z_ADDR : MAN_OV_ADDR, len, lv_w(p, level), lv_h(p, level))){
			if(level){
				z_page = p;
				z_level = level;
			}else{
				ov_page = p;
			}
		}else{
			bad = p*4+level;
		}
		return;
	}

	if(booklet()){
		n = book_wanted(w);
		for(i=0; i<n; i++){
			if(tex_of(w[i]) || bad==w[i]*4)
				continue;
			// a texture holding none of the first tex_n wanted
			for(k=0; k<tex_n; k++){
				int j, keep = 0;
				for(j=0; j<n && j<tex_n; j++)
					keep |= (ptex[k].page==w[j]);
				if(!keep)
					break;
			}
			if(k==tex_n)
				return;
			ptex[k].page = -1;
			tex_slot = k;
			page_path(path, sizeof(path), w[i], 0);
			read_file_start(path, 0, MAN_OV_MAX, MAN_STAGE_ADDR);
			ld = 3;
			ld_page = w[i];
			return;
		}
		return;
	}

	int want = (turn)? turn_to : m_page;
	if(ov_page!=want && bad!=want*4)
		request(want, 0);
	else if(!turn && m_level && !(z_page==m_page && z_level==m_level) && bad!=m_page*4+m_level)
		request(m_page, m_level);
}


static void loader_wait(void)
{
	u32 start = get_timer();

	while((ld || vdp1_busy()) && get_timer()-start < (u32)MS2TICK(3000))
		loader();
	vdp1_flush();
	loader();                          // takes the last page
}


/******************************************************************************/
// The bitmap


static void set_palette(u32 addr)
{
	u8 *p = (u8*)addr + 32;
	int i;

	if(pal_page==m_page)
		return;
	for(i=0; i<256; i++){
		u32 c = be16(p+i*2);
		NBG1_CRAM[i] = ((c&0x7c00)<<9) | ((c&0x03e0)<<6) | ((c&0x001f)<<3);
	}
	pal_page = m_page;
}


static void nbg1_view(int x, int y, int k);


// The other bitmap: the one not on screen.
static volatile u32 *bm_other(void)
{
	return (bm_show==NBG1_A)? NBG1_B : NBG1_A;
}


// Show the other bitmap, written with a whole new picture, at view v, with its palette. At the next
// vblank, all at once: copying a picture in takes several frames' worth of time, and on screen
// it showed half copied and at the old picture's scale (a sharp page where the overview was).
static void bm_show_next(int *v)
{
	wait_vblank();
	bm_show = bm_other();
	bm_to = bm_show;
	MPOFN = (MPOFN&~0x0070) | ((bm_show==NBG1_A)? 0x0010 : 0x0020);
	nbg1_view(v[0], v[1], v[2]);
	if(pal_next)
		set_palette(pal_next);
	bm_flip = 0;
	pal_next = 0;
}


// The reader's NBG1: the second bitmap readable (bank B0 gets NBG1's access cycles, as A1 has),
// both cleared, the first shown. bm_done() puts it all back.
static void bm_setup(void)
{
	cycb0l = CYCB0L;
	cycb0u = CYCB0U;
	CYCB0L = 0x1e55;
	CYCB0U = 0xeeee;
	memset((void*)NBG1_A, 0, BM_W*BM_H);
	memset((void*)NBG1_B, 0, BM_W*BM_H);
	bm_show = bm_to = NBG1_A;
	bm_flip = 0;
	pal_next = 0;
	MPOFN = (MPOFN&~0x0070) | 0x0010;
}


static void bm_done(void)
{
	MPOFN = (MPOFN&~0x0070) | 0x0010;
	CYCB0L = cycb0l;
	CYCB0U = cycb0u;
	memset((void*)NBG1_A, 0, BM_W*BM_H);
	bm_show = bm_to = NBG1_A;
}


// The overview's size in the bitmap: as it is; but image_zoom()'s, if it's taller than the thing
// on the caller's screen (a manual's cover, fitted to the screen), shrunk to that height: NBG1's
// bitmap is 256 rows and wraps, so one shrunk on screen showed its top again below itself.
static int ov_w(void)
{
	int w = lv_w(m_page, 0), h = lv_h(m_page, 0);

	if(m_single && h>m_rect[3])
		w = (w*m_rect[3]/h)&~3;
	return w;
}


static int ov_h(void)
{
	return lv_h(m_page, 0)*ov_w()/lv_w(m_page, 0);
}


// The overview into the other bitmap's top-left corner (at ov_w() x ov_h()), the rest cleared;
// shown at the next vblank (bm_flip).
static void draw_ov(void)
{
	int sw = lv_w(m_page, 0), sh = lv_h(m_page, 0), w = ov_w(), h = ov_h(), x, y, k;
	u8 *src = (u8*)(MAN_OV_ADDR+PG_HDR);
	volatile u32 *dst = bm_other();
	u16 xs[BM_W];                      // the source column of each bitmap column

	pal_next = MAN_OV_ADDR;
	bm_flip = 1;
	// (The SH-2 divides in software: a divide a pixel here, 131k of them, took many frames at
	// every zoom from the booklet and every page turn while zoomed. 2026-10-26: one a column
	// and one a row.)
	for(x=0; x<BM_W; x++)
		xs[x] = x*sw/w;
	for(y=0; y<BM_H; y++){
		u8 *row = src + (y*sh/h)*sw;
		for(x=0; x<BM_W/4; x++){
			u32 q = 0;
			if(y<h && x*4<w){
				for(k=0; k<4; k++)
					q = (q<<8) | row[xs[x*4+k]];
			}
			dst[x] = q;
		}
		dst += BM_W/4;
	}
	bm = BM_OV;
	bm_page = m_page;
}


// Copy rows y0..y1-1 of the zoomed page (its held columns) to their places in the bitmap.
static void ring_rows(int y0, int y1)
{
	int w = m_zw[z_level], h = lv_h(m_page, z_level);
	int cw = (w<BM_W)? w : BM_W, x, y;

	for(y=y0; y<y1; y++){
		volatile u32 *row = bm_to + (y&(BM_H-1))*(BM_W/4);
		if(y<0 || y>=h){
			for(x=0; x<BM_W/4; x++)
				row[x] = 0;
			continue;
		}
		u32 *src = (u32*)(MAN_Z_ADDR+PG_HDR+y*w);
		for(x=ring_x; x<ring_x+cw; x+=4)
			row[(x&(BM_W-1))>>2] = src[x>>2];
	}
}


// Copy columns x0..x1-1 (multiples of 4) of the zoomed page's held rows.
static void ring_cols(int x0, int x1)
{
	int w = m_zw[z_level], h = lv_h(m_page, z_level), x, y;

	for(y=ring_y; y<ring_y+BM_H; y++){
		volatile u32 *row = bm_to + (y&(BM_H-1))*(BM_W/4);
		u32 *src = (u32*)(MAN_Z_ADDR+PG_HDR+y*w);
		for(x=x0; x<x1; x+=4)
			row[(x&(BM_W-1))>>2] = (y<h)? src[x>>2] : 0;
	}
}


// Keep the bitmap holding the part of the zoomed page around the view, with a margin.
static void ensure_ring(void)
{
	int w = m_zw[m_level], h = lv_h(m_page, m_level);
	int maxx = (w>BM_W)? w-BM_W : 0, maxy = (h>BM_H)? h-BM_H : 0;
	int mx = (BM_W-fbw)/2, n;

	if(bm!=BM_Z || bm_page!=m_page || bm_level!=m_level){
		// a whole new picture: into the other bitmap, shown at the next vblank
		ring_x = clamp((m_vx-mx)&~7, 0, maxx);
		ring_y = clamp(m_vy-(BM_H-fbh)/2, 0, maxy);
		bm_to = bm_other();
		if(w<BM_W)
			memset((void*)bm_to, 0, BM_W*BM_H);    // what the page doesn't cover: see-through
		ring_rows(ring_y, ring_y+BM_H);
		pal_next = MAN_Z_ADDR;
		bm_flip = 1;
		bm = BM_Z;
		bm_page = m_page;
		bm_level = m_level;
		return;
	}
	if(m_vx<ring_x){
		n = clamp((m_vx-mx)&~7, 0, maxx);
		ring_cols(n, ring_x);
		ring_x = n;
	}else if(m_vx+fbw>ring_x+BM_W){
		n = clamp((m_vx+fbw-BM_W+mx+7)&~7, 0, maxx);
		ring_cols(ring_x+BM_W, n+BM_W);
		ring_x = n;
	}
	if(m_vy<ring_y){
		n = clamp(m_vy-(BM_H-fbh)/2, 0, maxy);
		ring_rows(n, ring_y);
		ring_y = n;
	}else if(m_vy+fbh>ring_y+BM_H){
		n = clamp(m_vy+fbh-BM_H+(BM_H-fbh)/2, 0, maxy);
		ring_rows(ring_y+BM_H, n+BM_H);
		ring_y = n;
	}
}


/******************************************************************************/
// Views: what part of the overview fills the screen (x, y, step per screen pixel; 8.8)


// Where page m_page lies in the booklet, as a view of its overview (zooming starts and ends here).
static void view_book(int *v)
{
	int w = page_sw(m_page), x = fbw/2 - cam + ((side_of(m_page)<0)? -w : 0);

	v[2] = ov_w()*256/w;
	v[0] = -x*v[2];
	v[1] = -BOOK_Y*v[2];
}


// image_zoom(): where the picture lies on the caller's screen, as a view of its overview.
static void view_rect(int *v)
{
	v[2] = ov_h()*256/m_rect[3];           // its height, centred across (its shape may differ a little)
	v[0] = -(m_rect[0] + (m_rect[2] - ov_w()*256/v[2])/2)*v[2];
	v[1] = -m_rect[1]*v[2];
}


// Zoomed right out: the booklet's page, or image_zoom()'s rect.
static void view_home(int *v)
{
	if(m_single)
		view_rect(v);
	else
		view_book(v);
}


// The zoomed view at level, top-left x, y, seen on the overview.
static void view_zoom(int level, int x, int y, int *v)
{
	v[2] = ov_w()*256/m_zw[level];
	v[0] = x*v[2];
	v[1] = y*v[2];
}


static void nbg1_view(int x, int y, int k)
{
	SCXIN1 = (x>>8)&0x7ff;  SCXDN1 = (x&0xff)<<8;
	SCYIN1 = (y>>8)&0x7ff;  SCYDN1 = (y&0xff)<<8;
	ZMXIN1 = k>>8;  ZMXDN1 = (k&0xff)<<8;
	ZMYIN1 = k>>8;  ZMYDN1 = (k&0xff)<<8;
}


// Keep the view on the page; a page narrower (or shorter) than the screen sits in its middle.
static void clamp_view(void)
{
	int w = lv_w(m_page, m_level), h = lv_h(m_page, m_level);

	m_vx = (w>fbw)? clamp(m_vx, 0, w-fbw) : (w-fbw)/2;
	m_vy = (h>fbh)? clamp(m_vy, 0, h-fbh) : (h-fbh)/2;
}


// Where reading starts on a zoomed page: the top, on the left (on the right if Japanese). A
// picture: its middle.
static void view_start(void)
{
	m_vx = (m_rtl)? 4096 : 0;
	m_vy = 0;
	if(m_single){
		m_vx = (lv_w(0, m_level)-fbw)/2;
		m_vy = (lv_h(0, m_level)-fbh)/2;
	}
	clamp_view();
}


/******************************************************************************/
// Drawing the booklet


static int bcmd;
static int ease(int t);

static void bquad(int ctrl, int pmod, u16 colr, PTEX *t, int g, int *v)
{
	vdp1_quad(bcmd++, ctrl, pmod, colr, (t)? t->addr>>3 : 0, (t)? ((t->w/8)<<8) | t->h : 0, g, v);
}


// A uniform Gouraud table (n 0..7) at brightness level (16 = unchanged).
static int bgour(int n, int level)
{
	volatile u16 *g = VDP1_VRAM16 + GOURAUD_BOOK/2 + n*4;
	int i;

	level = clamp(level, 0, 31);
	for(i=0; i<4; i++)
		g[i] = (level<<10) | (level<<5) | level;
	return (GOURAUD_BOOK>>3) + n;
}


// Page p from the spine to its free edge at x e (from the spine), eh tall there, shaded to
// level with table n. A page not read yet is blank.
static void draw_page(int p, int e, int eh, int level, int n)
{
	PTEX *t = tex_of(p);
	int sx = fbw/2 - cam, ex = sx + e, st = BOOK_Y, sb = BOOK_Y+BOOK_H-1;
	int et = fbh/2 - eh/2, eb = et + eh - 1, v[8];

	v[0] = (e<0)? ex : sx;  v[1] = (e<0)? et : st;
	v[2] = (e<0)? sx : ex;  v[3] = (e<0)? st : et;
	v[4] = v[2];            v[5] = (e<0)? sb : eb;
	v[6] = v[0];            v[7] = (e<0)? eb : sb;
	if(t)
		bquad(0x0002, 0x00c0 | (5<<3) | 4, 0, t, bgour(n, level), v);
	else
		bquad(0x0004, 0x00c0 | 4, RGB(27, 27, 25), NULL, bgour(n, level), v);
}


// A page lying flat, with the booklet's other pages showing at its outer edge; dimmer the
// further it is from the middle of the screen.
static void flat_page(int p, int n)
{
	int e, d, v[8];

	if(p<0)
		return;
	e = side_of(p)*page_sw(p);
	d = clamp((centre_of(p)-cam)*256/page_sw(p), -256, 256);
	v[0] = v[6] = fbw/2 - cam + e;
	v[2] = v[4] = v[0] + ((e<0)? -3 : 3);
	v[1] = BOOK_Y + 2;  v[3] = BOOK_Y + 3;
	v[5] = BOOK_Y+BOOK_H+1;  v[7] = BOOK_Y+BOOK_H;
	bquad(0x0004, 0x00c0, RGB(19, 19, 17), NULL, 0, v);
	draw_page(p, e, BOOK_H, 16 - 6*((d<0)? -d : d)/256, n);
}


static void build_book(void)
{
	int v0[8] = {0, 0, fbw-1, 0, fbw-1, fbh-1, 0, fbh-1}, v1[8] = {0}, v[8];
	int p = m_page;

	vdp1_quad(0, 0x0009, 0, 0, 0, 0, 0, v0);       // system clipping
	vdp1_quad(1, 0x000a, 0, 0, 0, 0, 0, v1);       // local coordinates 0,0
	bcmd = 2;
	if(!flip_t){
		flat_page(p, 0);
		flat_page(partner(p), 1);
	}else{
		// The leaf (page p) turning over onto its other side, uncovering the next page under it.
		int under = p+2*flip_dir;
		if(under<1 || under>=m_pages)
			under = -1;
		flat_page(partner(p), 0);
		flat_page(under, 1);
	}

	// The fold: a little shadow each side of the spine.
	v[0] = v[6] = fbw/2 - cam - FOLD_W;
	v[2] = v[4] = fbw/2 - cam + FOLD_W;
	v[1] = v[3] = BOOK_Y;
	v[5] = v[7] = BOOK_Y+BOOK_H-1;
	if(p>0 || flip_t)
		bquad(0x0004, 0x00c0 | 3, RGB(0, 0, 0), NULL, 0, v);        // half-transparent

	if(flip_t){
		int t = ease(flip_t*256/FLIP_FRAMES), a = t*128/256;
		int c = isin(a+64), sn = isin(a), ac = (c<0)? -c : c;
		int leaf = (a<64)? p : p+flip_dir;
		draw_page(leaf, side_of(p)*page_sw(leaf)*c/32767, BOOK_H*(256 + 36*sn/32767)/256,
				8 + 8*ac/32767, 2);
	}
	vdp1_list_end(bcmd);               // VDP1 draws it from its next frame
}


/******************************************************************************/
// Motion: a frame at each vblank


static void show_page_number(void)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "%s%sPage %d / %d", (m_langs==3)? ((m_lang)? "JP" : "US") : "",
			(m_langs==3)? " · " : "", m_page+1, m_pages);
	toast_show(buf, 1500);
}


static int ease(int t)                 // 0..256, smooth at both ends
{
	return t*t*(768-2*t)/65536;
}


static void step(void)
{
	int v[3], k;

	// Panning, faster the longer it's held.
	if(m_level && !anim && !turn){
		int dx = (held&PAD_RIGHT)? 1 : (held&PAD_LEFT)? -1 : 0;
		int dy = (held&PAD_DOWN)? 1 : (held&PAD_UP)? -1 : 0;
		if(dx || dy){
			int s = PAN_SLOW + held_frames/6;
			if(s>PAN_FAST)
				s = PAN_FAST;
			m_vx += dx*s;
			m_vy += dy*s;
			clamp_view();
			held_frames += 1;
		}else{
			held_frames = 0;
		}
	}

	// The booklet: the view moving across, or a leaf turning once its pages are here.
	if(booklet()){
		if(flip_wait){
			int back = m_page+flip_dir, under = m_page+2*flip_dir;
			if((tex_of(back) && (under<1 || under>=m_pages || tex_of(under))) || --flip_wait==0){
				flip_wait = 0;
				flip_t = 1;
				sfx_play(SFX_PAGE);
			}
		}else if(flip_t && ++flip_t>FLIP_FRAMES){
			flip_t = 0;
			m_page += flip_dir;
			show_page_number();
		}
		if(focus_t)
			focus_t -= 1;
		if(flip_t){
			int t = ease(flip_t*256/FLIP_FRAMES);
			cam = centre_of(m_page) + (centre_of(m_page+flip_dir)-centre_of(m_page))*t/256;
		}else{
			cam = centre_of(m_page) + (focus_from-centre_of(m_page))*ease(focus_t*256/FOCUS_FRAMES)/256;
		}
		book_dirty = 1;
		if(book_live)
			BGON = 0x0001;             // NBG1 off: the booklet is VDP1's
		return;
	}
	// (Zooming from the booklet: VDP1's list is ended below, once the overview is in the bitmap.)

	// Turning: out, then (once the next page is here) in.
	if(turn){
		if(turn==TURN_FRAMES+1){
			if(ov_page!=turn_to && bad!=turn_to*4 && --turn_wait>0)
				goto show;
			m_page = turn_to;
			view_start();
			bm = 0;
			show_page_number();
		}
		turn -= 1;
		if(turn==0)
			CCCTL = 0x0000;
	}
	if(anim){
		if(book_live || anim_hold)     // the booklet is still on screen: the zoom waits under it
			anim_hold -= (anim_hold>0);
		else
			anim -= 1;
	}

show:
	// The picture: the overview (fitted, or enlarged while zooming or until the page is here),
	// or the zoomed page.
	if(anim || m_level==0 || z_page!=m_page || z_level!=m_level){
		int shown = (bm==BM_OV && bm_page==m_page);
		if(!shown && ov_page!=m_page){
			BGON = 0x0001;             // nothing of this page yet
			return;
		}
		if(!shown)
			draw_ov();
		if(book_live && vdp1_list_free()){
			// Zooming from the booklet: VDP1 shows nothing from here. Only now, with the
			// overview copied in and about to show (bm_flip): ended before draw_ov(), the
			// booklet was gone for the frames the copy took and the backdrop blinked through.
			// VDP1 shows the empty list two frames on; the zoom holds still under the booklet
			// until then (anim_hold), the overview exactly where its page is.
			vdp1_list_end(0);
			book_live = 0;
			anim_hold = 2;
		}
		if(anim){
			int t = ease((ZOOM_FRAMES-anim)*256/ZOOM_FRAMES);
			for(k=0; k<3; k++)
				v[k] = a_from[k] + (a_to[k]-a_from[k])*t/256;
		}else if(m_level==0){
			view_home(v);              // zoomed back out: the booklet (or the caller) takes over
		}else{
			view_zoom(m_level, m_vx, m_vy, v);
		}
	}else{
		ensure_ring();
		v[0] = m_vx<<8;
		v[1] = m_vy<<8;
		v[2] = 256;
	}

	// The turn's slide and fade.
	if(turn){
		int t = (turn>TURN_FRAMES)? 2*TURN_FRAMES+1-turn : turn;      // 1..N, then N..1
		int dir = (m_rtl)? -turn_dir : turn_dir;                        // on screen: +1 leftward
		int off = TURN_SLIDE*ease(t*256/(TURN_FRAMES+1))/256;
		v[0] += ((turn>TURN_FRAMES)? dir*off : -dir*off)*v[2];
		CCRNA = (31*t/(TURN_FRAMES+1))<<8;
		CCCTL = 0x0002;
	}
	if(bm_flip)
		bm_show_next(v);               // a new picture: shown with its view, all at once
	else
		nbg1_view(v[0], v[1], v[2]);
	BGON = 0x0003;                     // NBG0 + NBG1, colour 0 transparent

	// A picture: the caller's scene (VDP1) darkens behind it as it zooms in, and lightens as it
	// zooms back out: colour offset B on the sprites. The backdrop stays: what a disc lies on.
	if(m_single){
		int want = (m_level)? IMG_DIM : 0, d = IMG_DIM/ZOOM_FRAMES + 1;
		m_dim += clamp(want-m_dim, -d, d);
		COBR = COBG = COBB = (-m_dim)&0x1ff;
		CLOFSL = 0x0040;
		CLOFEN = 0x0040;
	}
}


static void tick(void)
{
	int vb = TVSTAT&VBLANK;

	loader();
	if(vb && !last_vb){
		vbn += 1;
		step();
	}
	last_vb = vb;
	// At most once a frame, into the list VDP1 isn't drawing (vdp1.c).
	if(book_dirty && booklet() && book_built!=vbn && vdp1_list_free()){
		build_book();
		book_dirty = 0;
		book_live = 1;
		book_built = vbn;
	}
	theme_tick();
	toast_tick();
	hint_tick();
}


/******************************************************************************/


static void zoom_to(int level)
{
	int old = m_level;

	if(level<0 || level>max_level() || level==m_level || flip_t || flip_wait)
		return;
	if(ov_page!=m_page){
		// zooming starts from the overview
		loader_wait();
		request(m_page, 0);
		loader_wait();
		if(ov_page!=m_page)
			return;
	}
	if(old==0){
		focus_t = 0;
		cam = centre_of(m_page);
		view_home(a_from);
	}else{
		view_zoom(old, m_vx, m_vy, a_from);
	}
	if(level==0){
		cam = centre_of(m_page);
		view_home(a_to);
	}else{
		if(old==0){
			m_level = level;
			view_start();
		}else{
			// keep the middle of the view where it is
			int cx = (m_vx+fbw/2)*m_zw[level]/m_zw[old], cy = (m_vy+fbh/2)*m_zw[level]/m_zw[old];
			m_level = level;
			m_vx = cx-fbw/2;
			m_vy = cy-fbh/2;
			clamp_view();
		}
		view_zoom(level, m_vx, m_vy, a_to);
	}
	m_level = level;
	anim = ZOOM_FRAMES;
	held_frames = 0;
	sfx_play(SFX_MOVE);
}


// The booklet, next (dir 1) or back: across to the facing page, or turn the leaf.
static void book_turn(int dir)
{
	int q = partner(m_page);

	if(flip_t || flip_wait || focus_t)
		return;
	book_dir = dir;
	if(q>=0 && (dir>0)==(q>m_page)){
		focus_from = cam;
		m_page = q;
		focus_t = FOCUS_FRAMES;
		sfx_play(SFX_MOVE);
		show_page_number();
	}else if(m_page+dir>=0 && m_page+dir<m_pages){
		flip_dir = dir;
		flip_wait = TURN_WAIT;
	}
}


static void turn_page(int dir)
{
	int to = m_page+dir;

	if(to<0 || to>=m_pages)
		return;
	turn = 2*TURN_FRAMES+1;
	turn_dir = dir;
	turn_to = to;
	turn_wait = TURN_WAIT;
	anim = 0;
	sfx_play(SFX_PAGE);
}


/******************************************************************************/


// Zoom into one picture: a one-page document in `dir` ("/SAROO/box/zoom/<game>/back/", front/,
// "/SAROO/box/zoom/<disc>/disc/", written by boxtool --zoom; or a manual's folder, its cover,
// "/SAROO/box/manual/<game>/us/"), from where the caller draws it
// (rect: x, y, w, h on screen) to its first size (a case: the screen's width; a disc: the
// screen's height, in the middle), at once; the caller's scene darkens behind it. X/Y zoom, the D-pad pans; B, or Y at the screen's width, zooms back into the
// rect and returns 0. Returns -1, with nothing changed, if the picture can't be read.
// The caller stops the video first (NBG1 and its SDRAM are used) and redraws its NBG0 text
// afterwards (cleared: it would lie over the picture). VDP1 keeps drawing the caller's list, so
// its scene shows around the picture while it grows, and its VRAM is untouched.
// scene(1), once the picture lies exactly over the caller's own, takes that out of the caller's
// scene (it would show through the picture's see-through parts, and under it while it grows);
// scene(0), back in its place, puts it back, before the picture goes. Each returns once VDP1
// shows it. NULL: no hand-over.
int image_zoom(char *dir, int *rect, void (*scene)(int hide))
{
	int i, prina = PRINA;

	snprintf(m_dir, sizeof(m_dir), "%s", dir);
	m_sub = "";
	if(open_doc()<0)
		return -1;
	m_single = 1;
	m_rect[0] = rect[0];  m_rect[1] = rect[1];  m_rect[2] = rect[2];  m_rect[3] = rect[3];
	ld = 0;
	turn = anim = held = held_frames = 0;
	flip_t = flip_wait = focus_t = 0;
	book_live = 0;
	m_page = m_level = m_rtl = m_dim = 0;
	bm = 0;
	request(0, 0);
	loader_wait();
	if(ov_page!=0){
		m_single = 0;
		return -1;
	}

	for(i=0; i<256; i++)
		saved_pal[i] = NBG1_CRAM[i];
	memset((void*)VDP2_VRAM, 0, 512*240);   // the caller's text
	bm_setup();
	CCCTL = 0x0000;
	PRINA = 0x0707;                         // NBG1 over the sprites (6); the text over both
	{
		int v[3];
		draw_ov();                          // the picture over the caller's, then theirs goes
		view_rect(v);
		bm_show_next(v);
		BGON = 0x0003;
		if(scene)
			scene(1);
	}
	last_vb = TVSTAT&VBLANK;
	zoom_to(1);

	while(1){
		u32 ctrl = conio_getc();
		if(ctrl)
			held = ctrl & 0xffff;
		tick();
		if(m_level==0 && !anim)
			break;                         // back in the rect: the caller's picture is the same
		if(ctrl==0)
			continue;
		if(BUTTON_DOWN(ctrl, PAD_START)){
			controls_popup(IMG_HELP, tick);
			held = 0;
		}else if(BUTTON_DOWN(ctrl, PAD_B)){
			zoom_to(0);
		}else if(BUTTON_DOWN(ctrl, PAD_X) || BUTTON_DOWN(ctrl, PAD_A)){
			zoom_to(m_level+1);
		}else if(BUTTON_DOWN(ctrl, PAD_Y)){
			zoom_to(m_level-1);
		}
	}

	// A read still going (a bigger size of the picture, asked for on zooming in; up to 836 KB)
	// isn't wanted any more: waiting for it froze the caller's screen (its text, its panel,
	// START) for up to a few seconds. The MCU finishes it alone, and the next command waits for
	// it (mcu_finish()); what it leaves at MAN_Z_ADDR isn't used.
	ld = 0;
	z_page = -1;
	vdp1_flush();
	if(scene)
		scene(0);                          // the caller's own back under the picture, then it goes
	toast_off();
	BGON = 0x0001;
	CLOFEN = 0;
	CLOFSL = 0;
	nbg1_view(0, 0, 256);
	PRINA = prina;
	for(i=0; i<256; i++)
		NBG1_CRAM[i] = saved_pal[i];
	bm_done();
	m_single = 0;
	return 0;
}


// Which manuals the game has: bit 0 US, bit 1 Japanese. Reads two small files, so call it with
// the MCU free; buf is a scratch buffer of 32 bytes the MCU can write.
int manual_langs(char *group, u32 buf)
{
	char path[GSTAT_KEY_MAX+48];
	u8 *h = (u8*)buf;
	int lang, langs = 0;

	for(lang=0; lang<2; lang++){
		snprintf(path, sizeof(path), "/SAROO/box/manual/%s/%s/manual.idx", group, (lang)? "jp" : "us");
		h[0] = 0;
		if(read_file(path, 0, 32, h)>=32 && h[0]=='S' && h[1]=='M' && h[2]=='A' && h[3]=='N' && be16(h+4)==2 && be16(h+6))
			langs |= 1<<lang;
	}
	return langs;
}


// Read the game's manual: langs from manual_langs(), US first. The screen is dark, NBG1 free (no
// video) and VDP1 stopped on entry; the booklet uses VDP1 VRAM bar the 48 KB at keep. It's dark
// again on return, with NBG1 as the menu had it and VDP1 stopped.
// The reader for `group`'s manual (langs: bit 0 US, bit 1 Japanese), keeping VDP1 VRAM `keep`
// (the box view's front). It opens at `page` (0 the cover; the box view opens it at 1, the first
// spread, after showing the booklet open).
void manual_show(char *group, int langs, u32 keep, int page)
{
	int i;

	snprintf(m_dir, sizeof(m_dir), "/SAROO/box/manual/%s/", group);
	m_langs = langs;
	ld = 0;
	turn = anim = anim_hold = held = held_frames = 0;
	flip_t = flip_wait = focus_t = 0;
	book_dir = 1;
	book_live = 0;
	tex_setup(keep);
	for(i=0; i<256; i++)
		saved_pal[i] = NBG1_CRAM[i];

	if(open_lang((langs&1)? 0 : 1)<0 && open_lang((langs&1)? 1 : 0)<0){
		toast_show("Could not read the manual!", 2500);
		screen_fade(0);
		u32 start = get_timer();
		while(get_timer()-start < (u32)MS2TICK(2500))
			toast_tick();
		screen_fade(1);
		return;
	}

	m_page = (page>0 && page<m_pages)? page : 0;
	m_level = 0;
	bm = 0;
	memset((void*)VDP2_VRAM, 0, 512*240);   // the box view's text
	bm_setup();
	PRINA = 0x0207;                         // NBG1 under the text
	CCCTL = 0x0000;
	PRISA = 0x0006;                         // the booklet (VDP1) over NBG1, under the text
	vdp1_lists_init();
	vdp1_run(1);
	last_vb = TVSTAT&VBLANK;
	cam = centre_of(m_page);

	// Fade in on the cover, or the spread, once its pages are in.
	u32 start = get_timer();
	int q = partner(m_page);
	while(((!tex_of(m_page) && bad!=m_page*4) || (q>=0 && !tex_of(q) && bad!=q*4)) &&
			get_timer()-start < (u32)MS2TICK(2000))
		loader();
	build_book();
	book_live = 1;
	screen_fade(0);
	show_page_number();
	hint_show_text("START: Help");          // ("START: Controls" ran under the page number's toast,
	                                       // 2026-10-27: this one ends clear of it)

	while(1){
		u32 ctrl = conio_getc();
		if(ctrl)
			held = ctrl & 0xffff;
		tick();
		if(ctrl==0 || turn || (flip_t && !BUTTON_DOWN(ctrl, PAD_B)))
			continue;

		int next = (m_rtl)? PAD_LEFT : PAD_RIGHT, prev = (m_rtl)? PAD_RIGHT : PAD_LEFT;
		if(BUTTON_DOWN(ctrl, PAD_START)){
			controls_popup(MAN_HELP, tick);
			held = 0;
		}else if(BUTTON_DOWN(ctrl, PAD_B)){
			if(m_level==0)
				break;
			zoom_to(0);                    // zoomed: back to the booklet first
		}else if(BUTTON_DOWN(ctrl, PAD_X) || BUTTON_DOWN(ctrl, PAD_A)){
			zoom_to(m_level+1);
		}else if(BUTTON_DOWN(ctrl, PAD_Y)){
			zoom_to(m_level-1);
		}else if(BUTTON_DOWN(ctrl, PAD_Z) && m_langs==3){
			// the other language's manual, closed, from its cover
			loader_wait();
			if(open_lang(m_lang^1)<0)
				open_lang(m_lang);
			for(i=0; i<tex_n; i++)
				ptex[i].page = -1;
			m_page = m_level = anim = turn = flip_t = flip_wait = focus_t = 0;
			bm = 0;
			cam = centre_of(0);
			sfx_play(SFX_SHELF);
			show_page_number();
		}else if(m_level==0){
			if(BUTTON_DOWN(ctrl, next) || BUTTON_DOWN(ctrl, PAD_RT))
				book_turn(1);
			else if(BUTTON_DOWN(ctrl, prev) || BUTTON_DOWN(ctrl, PAD_LT))
				book_turn(-1);
		}else if(BUTTON_DOWN(ctrl, PAD_RT)){
			turn_page(1);
		}else if(BUTTON_DOWN(ctrl, PAD_LT)){
			turn_page(-1);
		}
	}

	sfx_play(SFX_BACK);
	loader_wait();
	screen_fade(1);
	toast_off();
	hint_off();
	BGON = 0x0001;
	CCCTL = 0x0000;
	nbg1_view(0, 0, 256);
	PRINA = 0x0707;
	VDP1_VRAM16[0] = 0x8000;
	vdp1_run(0);
	PRISA = 0;
	for(i=0; i<256; i++)
		NBG1_CRAM[i] = saved_pal[i];
	bm_done();
}

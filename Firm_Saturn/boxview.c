/*
 * The open-box view: A on a carousel box. One row of positions, Left/Right to move:
 *
 *     [Front] <- [Manual] <- [Disc 1 ... Disc N] -> [Back]      ([Manual] if the game has one)
 *
 * The box slides out of the carousel to the middle, the lid swings open on its hinge (left), and
 * the game's discs rise out of the tray to float in an arc, upright and drifting slowly up and
 * down; the highlighted one is bigger. The manual lies in the open lid, showing its cover; on the
 * Manual stop it rises out of the lid instead, and A opens it in the reader (manual.c). Front
 * closes the lid; Back closes it and spins the case round. A/C plays the highlighted disc: it
 * spins up, flies at the screen, and everything flashes white into the game's boot. X is that
 * disc's Settings, Z the game's About, B puts the discs back, shuts the case and slides it back
 * into the carousel.
 *
 * Motion is per frame (vblank): a 26-frame S-curve for the lid that swings 4% past open and settles
 * back, springs for the flip and each disc's rise (they give the bounce), a 14-frame ease for the
 * slide out. The lid is a VDP1 distorted sprite hinged on
 * its left edge, narrowing with the cosine of its angle while its free edge grows for perspective,
 * Gouraud-shaded; past 90 degrees its inside (polygons) shows. Discs rotate exactly (a square's
 * four corners turned). Shadows and the glint are half-transparent, so they only land on the
 * case itself (VDP1 can't blend with the VDP2 background), clipped to it with the user clip.
 *
 * Art: the front is the carousel's cached cover; the back and each disc are read from
 * /SAROO/box/back/<game>.img and /SAROO/box/disc/<disc title>.img (tools/boxtool) into the VDP1
 * VRAM the carousel hands over (car_box_begin()); the manual's cover is its first page's overview
 * (/SAROO/box/manual/<game>/us|jp/p001.ov), halved. Anything missing is drawn here instead: a
 * generic case front, a back with the game info, a silver disc, a plain booklet. Reads take
 * turns with the video.
 */

#include "main.h"
#include "vdp2.h"
#include "profile.h"

/******************************************************************************/

#define VDP1_VRAM16   ((volatile u16*)VDP1_RAM)
#define DISC_MAX      6
#define DISC_SIZE     96
#define DISC_BYTES    (DISC_SIZE*DISC_SIZE*2)
#define HUB_SIZE      32
#define SPINE_OFF     0x1800        // the spine's place in the hub's slot, after the hub and shadow
#define RSHADOW_OFF   0x7000        // ... then the booklet's shadow (the spine is at most 64x176)
#define RSHADOW_W     32
#define RSHADOW_H     40
#define LD_SPINE      (DISC_MAX+1)  // ld_what for the spine
#define LD_BOOK       (DISC_MAX+2)  // ... for the manual's cover
#define LD_PAGE       (DISC_MAX+3)  // ... its 2nd and 3rd pages (LD_PAGE+0, +1), for its opening
#define PAGE_PX       12288         // a page texture's pixels: two share a 48 KB slot
#define SHADOW_W      32           // a floating disc's shadow, half-transparent: the down-right
#define SHADOW_H      32           // ... 32x32 texels of a 40-texel circle (its crescent is there)
#define SHADOW_CUT    12           // texels kept up and left of the circle's centre
#define LID_OPEN      26           // frames to swing open / shut
#define LID_SHUT      20
#define GOURAUD_BOX   0x0840        // VDP1 VRAM: this view's Gouraud tables (lid, flip)

#define CASE_TOP      18            // case area, above the floor (176: the art at full size)
#define CASE_BOTTOM   194
#define CASE_CY       ((CASE_TOP+CASE_BOTTOM)/2)
#define BAND_Y        196           // the carousel's floor band, moved down to here; on it
#define NAME_Y        202           // ... the game's name
#define INFO_Y        221           // ... and a line for where you are

#define STAGE_FRAMES  10            // sliding out of the carousel (14 until 2026-10-25: the opening dragged)
#define SIDE_RIGHT    312           // the Front stop: the shut case moves right to end here ...
#define PANEL_X0      8             // ... and the About panel opens left of it
#define PANEL_Y0      CASE_TOP
#define PANEL_Y1      (CASE_BOTTOM-1)
#define PANEL_ROWS    10            // 16 px lines
// The Back stop's achievements panel (devdocs/14, 2026-10-27): the shut case moves left to
// SIDE_LEFT and the panel opens right of it, in the Achievements app's list form: the
// completion bar and count, then rows of a badge, the title, the points (the mark before them)
// and the time; A a details pop-up. Its files are read by the loader after the art.
#define SIDE_LEFT     8             // the case's left edge on the Back stop
#define RA_IDX_ADDR   0x22740000    // ra/index.txt as read (64 KB)
#define RA_SET_ADDR   0x22750000    // the game's set as read (256 KB, to 0x22790000)
#define RA_UNL_ADDR   0x22790000    // the user's unlock file as read (192 KB, to 0x227C0000)
#define RA_TAB_ADDR   0x227C0000    // the table of its achievements (RA_MAX x 24 bytes)
#define RA_MAX        256
#define RA_ROWS       5             // rows on the panel (six of 26 px overran it under the two-line header) ...
#define RA_ROW_H      28            // ... of this height
#define RA_ROWS_Y     28            // ... from here below the panel's top (a two-line header above)
#define RA_KEYS       "L \xc2\xab \xc2\xbb R"   // the filter's keys, as the app's tab shows them
#define RA_BSLOTS     10            // badges held in one cover slot: 48x48 RGB555 ...
#define RA_BDG_BYTES  4608          // ... of this many bytes each
#define RA_CUP        "\xee\x80\x80"   // U+E000, the points mark (font_latin)
#define LD_RAIDX      (LD_PAGE+2)   // ld_what: ra/index.txt, the set, the unlock file, the
#define LD_RASET      (LD_PAGE+3)   // .bdg's header, then LD_BADGE + the slot's number
#define LD_RAUNL      (LD_PAGE+4)
#define LD_RABDG      (LD_PAGE+5)
#define LD_BADGE      (LD_PAGE+6)
#define RA_GRD        0x880         // VDP1 VRAM: the mastered bar's Gouraud tables, two sets of six
                                    // (8 bytes each, to 0x8E0; the lists start at 0x900)
#define SLIDE_FRAMES  8             // the manual slides out of the lid's clips ...
#define SLIDE_U       48            // ... this far toward the hinge, /256 of the lid's width
#define OPEN_FRAMES   20            // A on the manual: its cover swings open ...
#define OPEN_HOLD     8             // ... and it stays open this long before the reader
#define GLINT_EVERY   240           // frames between glints on a closed case
#define GLINT_FRAMES  30
#define SPIN_LAUNCH   7000          // disc rotation per frame at launch, /65536 of a turn
#define BOB_PX        4             // floating discs drift up and down this far
#define BOB_SPEED     5             // /4 sine steps per frame: one drift in ~3.4 s

#define BV_HELP       "\xc2\xab \xc2\xbb\tFront / manual / discs / back\nA / C\tManual / play / achievement (back)\n" \
                      "\xe2\x96\xb2\xe2\x96\xbc  L / R\tScroll About; achievements and filter\nX / Y\tZoom in / out\nZ\tSettings (this disc)\nB\tBack to the shelf"

#define POS_FRONT     0             // positions: the front, the manual (if any), the discs, the back
#define POS_MANUAL    1
#define DISC0         (1+(m_langs!=0))           // the first disc's position
#define POS_BACK      (DISC0+disc_num)
#define ON_DISC(p)    ((p)>=DISC0 && (p)<POS_BACK)

#define RGB(r, g, b)  (0x8000 | ((b)<<10) | ((g)<<5) | (r))   // 5 bits each
#define BOOK_IN       22            // the booklet's inset in the lid, /256 of the lid's size
#define HALF          3             // CMDPMOD colour calculation: half-transparency. It reads
                                    // every pixel it draws back, so it costs VDP1 about double:
                                    // the shadows leave out (transparent texels) what lies hidden
                                    // under their disc or booklet. (Mesh, every other pixel, was
                                    // cheaper but looked like a dither; 2026-10-24.)

// A spring toward a target in 0..256; x and v in 1/256 units of that.
typedef struct {
	int x, v;
}SPRING;

#define SV(s)         ((s).x>>8)

// A timed move from `from` to `to` over n frames along the lid's curve.
typedef struct {
	int from, to, t, n;
}TWEEN;

typedef struct {
	int index;          // game list entry
	VDP1_TEX tex;
	int state;          // 0 waiting, 1 art, 2 generated
	SPRING rise;        // 0 in the tray .. 256 floating in the arc
	int rise_at;        // frame it may start rising
	int focus;          // 0..256, eased: the highlighted disc's extra size
	u32 ang;            // rotation, 65536 = a turn
}DISC;

static int bv_game;                 // the representative entry (carousel's)
static char bv_group[GSTAT_KEY_MAX];
static int square;                  // a square (Japanese) case
static DISC discs[DISC_MAX];
static int disc_num;
static int pos;
static VDP1_TEX front, back, hub, shadow, spine;
static VDP1_TEX tray, lidin, rshadow;  // the open case's inside, and the booklet's soft shadow
static int spine_state;             // 0 waiting, 1 art, 2 none (a plain edge)
static int spine_asp;               // the spine's true width/height, *4096
static int back_state;              // 0 waiting, 1 art, 2 generated
static int dirty;                   // command list needs rebuilding
static int ld_what = -1;            // read in progress: -1 none, 0 back, 1+ disc

static SPRING flip;
static TWEEN lid;
static int lid_target, flip_target;
static int stage, stage_dir;        // 0..STAGE_FRAMES; +1 sliding out, -1 back in
static int car_rect[5];             // the box in the carousel (or grid): x, y, w, h; the floor's line
static int frame;
static int closing;                 // B: discs down, lid shut, flip home, slide back
static int launching, launch_t;     // A on a disc: the launch sequence
static int glint_t;
static int rise_planned;            // rise_at set for this opening
static int lid_sounded;             // 1 the opening clicked, 2 the thunk played
static int discs_up;                // some disc was rising or floating last frame
static int m_langs;                 // the game's manuals: bit 0 US, bit 1 Japanese (manual_langs())
static VDP1_TEX book;               // the manual's cover, at the size it's drawn floating
static int book_state;              // 0 waiting, 1 art, 2 none (a plain booklet)
static VDP1_TEX pages[2];           // its first spread (pages 2 and 3), for the opening; .addr 0: no room
static int pages_got;               // 0..2 read; 3 not to be had (placeholder pages instead)
static SPRING book_rise;            // 0 lying in the lid .. 256 floating on the Manual stop
static int book_at;                 // frame it started rising (its drift starts from there)
static SPRING side;                 // 0 centred .. 256 moved right for the About panel (Front)
static int panel_on, panel_top;     // the About panel is drawn; its first line shown
static int panel_lines, panel_x1;   // its wrapped lines; its right edge
static int panel_avail;             // the game has an About entry (else Front stays centred)
static int slide_t;                 // the manual sliding out of the clips: 0..SLIDE_FRAMES
static int book_open, open_t;       // A on the manual: its cover opening (frames), then the reader
static int zoom_wait;               // X on the front: waiting for it to come back to the middle
static int zoom_kind, zoom_hide;    // zoomed into: 1 the shut case, 2 the disc, 3 the manual; left out
static int focus_rect[4];           // where the highlighted disc was last drawn (x, y, size, size)
static int book_rect[4];            // ... and the floating manual (x, y, w, h)

typedef struct {                    // an achievement of the game's set (the Back stop's panel)
	u32 id;
	u16 pts;
	u8 type, unlocked;              // type: 0 none, 1 progression, 2 win condition, 3 missable
	u8 nobadge, pad[3];             // its badge couldn't be read
	char *title, *desc;             // into the set as read
	u32 min;                        // unlocked at (minutes into the launch)
}RAENT;
static RAENT *ra = (RAENT*)RA_TAB_ADDR;
static int ra_state;                // 0 nothing read; 1 the index found the set; 6 the set being parsed;
                                    // 2 the set parsed; 3 the unlocks; 4 ready (the .bdg header read too);
                                    // -1 no set for this game
static char *ra_p, *ra_end;         // the set's parse: where it is, the file's end
static int ra_slice_frame = -1;     // ... the frame its last slice ran in
static int ra_n, ra_count, ra_points;   // entries; the set's size and points (index.txt)
static int ra_unl, ra_earned, ra_tag;   // the user's unlocks and points; 0 not started, 1 in progress, 2 beaten, 3 mastered
static int ra_cur, ra_top;          // the highlighted row; the first on screen
static SPRING bside;                // 0 centred .. 256 moved left for the panel (Back)
static int rapanel_on, ra_popup;    // the panel is drawn; the details pop-up is up
static int ra_x0, ra_popup_y0, ra_popup_y1;   // the panel's left edge; the pop-up's rows
static int bdg_count, bdg_ver;      // the .bdg's header (0: none)
static int bslot_ent[RA_BSLOTS];    // the entry whose badge each slot holds (-1 none)
static int bslot_state[RA_BSLOTS];  // 0 wanted or reading, 1 in VRAM
static u32 bslot_vram;              // the slot in VDP1 VRAM (0: no room: no badges)
static int bslot_n, bslot_claimed;  // ... its place in the box's list of slots; taken from the carousel
                                    // only once the Back stop wants a badge (car_box_used()): taken at
                                    // once, a neighbour's cover had to be read again as the box closed
static char *const ra_type_name[4] = {"", "Progression", "Win condition", "Missable"};
static int ra_filter, ra_ln;        // the rows' filter (0 All .. 5 Missable, the app's game screen's), the rows
static u8 *ra_list = (u8*)(RA_TAB_ADDR + RA_MAX*sizeof(RAENT));   // ... the entries that pass it
static char *const ra_filter_name[6] = {"All", "Unlocked", "Locked", "Progression", "Win conditions", "Missable"};
static int ra_f_unl, ra_f_tot;      // the count and the bar under the filter (All: the user's and the set's)
static int ra_grd_set;              // the mastered bar's Gouraud tables: the set written last
static const u16 ra_hue[12] = {     // round the colour wheel, 5 bits a channel (b<<10 | g<<5 | r)
	0x001f, 0x021f, 0x03ff, 0x03f0, 0x03e0, 0x43e0, 0x7fe0, 0x7e00, 0x7c00, 0x7c10, 0x7c1f, 0x421f};

/******************************************************************************/
// Generated art


static int gen_in;                     // the generated parts (tray, lid, hub, shadows) are in VRAM
static u32 lid_wait;                   // timer when the lid was wanted, its inside not in yet; 0 none
static VDP1_TEX *stage_tex;            // the texture being made, in SDRAM
static u16 *stage_px;

// Start making texture t: its pixels go to SDRAM until tex_end() queues them for VRAM.
static volatile u16 *tex_begin(VDP1_TEX *t)
{
	stage_tex = t;
	stage_px = vdp1_stage(t->w*t->h*2);
	return stage_px;
}


static void tex_end(void)
{
	vdp1_upload(stage_tex->addr, stage_px, stage_tex->w*stage_tex->h);
	stage_tex = NULL;
}


// The tray's and the lid's pixels as made, per case shape (they depend on nothing else):
// [square*2] the tray, [square*2+1] the lid. Made once (~100 ms of CPU for the two), then only
// uploaded. 0x22710000-0x2273c000 is free while the menu runs (after the grid's shot);
// gen_kept is .bss, so after a game or an app (which may use it) they're made again.
#define GEN_ADDR      0x22710000
#define GEN_SIZE      0xb000        // 144x144 or 112x176 RGB555
static u8 gen_kept[4];

static int gen_cached(VDP1_TEX *t, int k)
{
	if(!gen_kept[k] || t->w*t->h*2>GEN_SIZE)
		return 0;
	vdp1_upload(t->addr, (u16*)(GEN_ADDR + k*GEN_SIZE), t->w*t->h);
	return 1;
}


// After tex_end(): keep what was just made (still at stage_px).
static void gen_keep(VDP1_TEX *t, int k)
{
	u32 *d = (u32*)(GEN_ADDR + k*GEN_SIZE), *src = (u32*)stage_px;
	int n = t->w*t->h/2;

	if(t->w*t->h*2>GEN_SIZE)
		return;
	while(n--)
		*d++ = *src++;
	gen_kept[k] = 1;
}


static volatile u16 *tex_ptr(VDP1_TEX *t)
{
	return (t==stage_tex)? stage_px : VDP1_VRAM16 + t->addr/2;
}


// Write `text` centered in lines no wider than the texture minus 2*margin, from y, breaking at
// spaces (a single word too long for a line gets the line, clipped). Returns the y after.
static int tex_wrap(VDP1_TEX *t, int y, int margin, u16 color, char *text, int max_lines)
{
	char line[96];
	char *p = text;
	int lines = 0, maxw = t->w - 2*margin;

	while(lines<max_lines){
		while(*p==' ')
			p++;
		if(*p==0)
			break;

		int fit = 0;                      // bytes of p that fit on this line
		char *e = p;
		while(*e){
			char *we = e;
			while(*we && *we!=' ')
				we++;
			int len = we-p;
			if(len>=(int)sizeof(line))
				break;
			memcpy(line, p, len);
			line[len] = 0;
			if(fit && text_width(line)>maxw)
				break;
			fit = len;
			e = we;
			while(*e==' ')
				e++;
			if(text_width(line)>maxw)
				break;
		}
		if(fit==0)
			break;

		memcpy(line, p, fit);
		line[fit] = 0;
		tex_draw_string(tex_ptr(t), t->w, t->h, (t->w-text_width(line))/2, y, color, line);
		y += 16;
		lines += 1;
		p = e;
	}
	return y;
}


// A hue from the game's name, for generated covers.
static void name_colour(int *r, int *g, int *b)
{
	u32 h = 0x811c9dc5;
	char *p;

	for(p=bv_group; *p; p++){
		h ^= (u8)*p;
		h *= 0x01000193;
	}
	*r = 6 + (h&7);
	*g = 4 + ((h>>3)&7);
	*b = 8 + ((h>>6)&7);
}


// No box art at all: a card in the game's colour with its name.
static void gen_front(VDP1_TEX *t)
{
	volatile u16 *px = tex_begin(t);
	int r, g, b, x, y;
	char name[96];

	name_colour(&r, &g, &b);
	for(y=0; y<t->h; y++){
		int k = 16 + 16*y/t->h;           // darker toward the bottom
		u16 c = RGB(r*16/k, g*16/k, b*16/k);
		for(x=0; x<t->w; x++)
			px[y*t->w+x] = (x<3 || x>=t->w-3 || y<3 || y>=t->h-3)? RGB(3, 3, 4) : c;
	}
	clean_name(bv_group, name, sizeof(name), NULL, NULL);
	tex_wrap(t, t->h/3, 8, RGB(31, 31, 31), name, 5);
	tex_end();
}


// No back scan: the game's details on a dark panel.
static void gen_back(VDP1_TEX *t)
{
	volatile u16 *px = tex_begin(t);
	int x, y, i;
	char name[96], buf[48];

	for(i=0; i<t->w*t->h; i++)
		px[i] = RGB(3, 3, 6);
	for(y=0; y<24; y++)
		for(x=0; x<t->w; x++)
			px[y*t->w+x] = RGB(6, 6, 12);

	clean_name(bv_group, name, sizeof(name), NULL, NULL);
	y = tex_wrap(t, 4, 6, RGB(31, 31, 31), name, 3) + 6;

	int players = list_players(bv_game), year = list_year(bv_game), rating = list_rating(bv_game);
	char *genre = list_genre(bv_game);
	u16 dim = RGB(20, 20, 24);
	if(players){
		snprintf(buf, sizeof(buf), (players==1)? "Players: 1" : "Players: 1-%d", players);
		tex_draw_string(px, t->w, t->h, 8, y, dim, buf);
		y += 16;
	}
	if(year){
		snprintf(buf, sizeof(buf), "Released: %d", year);
		tex_draw_string(px, t->w, t->h, 8, y, dim, buf);
		y += 16;
	}
	if(genre){
		snprintf(buf, sizeof(buf), "Genre: %s", genre);
		tex_draw_string(px, t->w, t->h, 8, y, dim, buf);
		y += 16;
	}
	if(rating){
		snprintf(buf, sizeof(buf), "Rating: %d.%d / 5", rating/10, rating%10);
		tex_draw_string(px, t->w, t->h, 8, y, dim, buf);
		y += 16;
	}
	if(disc_num>1){
		snprintf(buf, sizeof(buf), "%d discs", disc_num);
		tex_draw_string(px, t->w, t->h, 8, y, dim, buf);
	}
	tex_end();
}


// No disc scan: a silver disc with the disc number on its label.
static void gen_disc(VDP1_TEX *t, int no)
{
	volatile u16 *px = tex_begin(t);
	int x, y;
	char buf[16];

	for(y=0; y<DISC_SIZE; y++){
		for(x=0; x<DISC_SIZE; x++){
			int dx = 2*x+1-DISC_SIZE, dy = 2*y+1-DISC_SIZE;    // half-pixel units
			int r2 = dx*dx + dy*dy;
			u16 c = 0;
			if(r2 <= 94*94 && r2 > 14*14){
				if(r2 > 90*90)
					c = RGB(14, 14, 16);                     // rim
				else if(r2 <= 34*34)
					c = RGB(20, 22, 26);                     // clear hub
				else{
					int v = 22 + (dx-dy)*5/DISC_SIZE;        // diagonal sheen
					c = RGB(v, v, v+2);
				}
			}
			px[y*DISC_SIZE+x] = c;
		}
	}
	snprintf(buf, sizeof(buf), "DISC %d", no);
	tex_draw_string(px, DISC_SIZE, DISC_SIZE, (DISC_SIZE-text_width(buf))/2, 58, RGB(4, 4, 6), buf);
	char name[96];
	clean_name(bv_group, name, sizeof(name), NULL, NULL);
	VDP1_TEX top = *t;
	tex_wrap(&top, 14, 18, RGB(4, 4, 6), name, 1);
	tex_end();
}


// The tray's hub: a grey ring with a hole, transparent around it.
static void gen_hub(VDP1_TEX *t)
{
	volatile u16 *px = tex_begin(t);
	int x, y;

	for(y=0; y<HUB_SIZE; y++){
		for(x=0; x<HUB_SIZE; x++){
			int dx = 2*x+1-HUB_SIZE, dy = 2*y+1-HUB_SIZE;
			int r2 = dx*dx + dy*dy;
			u16 c = 0;
			if(r2 <= 31*31 && r2 > 12*12)
				c = (r2 > 26*26)? RGB(5, 5, 6) : RGB(9, 9, 11);
			px[y*HUB_SIZE+x] = c;
		}
	}
	tex_end();
}


// The tray, one disc's worth for every game: black plastic, the hinge strip on the left, the
// disc's well with thumb notches and, on a US long box, ribbed panels top and bottom with white
// clips; a jewel case's clear frame around it.
static void gen_tray(VDP1_TEX *t)
{
	if(gen_cached(t, square*2))
		return;
	volatile u16 *px = tex_begin(t);
	int w = t->w, h = t->h, x, y;
	int cx = 9 + (w-9)/2, cy = h/2, rr = (w-9)/2 - 6;     // the well

	for(y=0; y<h; y++){
		for(x=0; x<w; x++){
			int dx = x-cx, dy = y-cy, d2 = dx*dx + dy*dy;
			int nl = (x-(cx-rr))*(x-(cx-rr)) + dy*dy, nr = (x-(cx+rr))*(x-(cx+rr)) + dy*dy;
			u16 c = RGB(2, 2, 3);
			if(square && (x<3 || y<3 || x>=w-3 || y>=h-3))
				c = RGB(15, 16, 18);                          // the jewel case's clear frame
			else if(x<9)
				c = (x%3==0)? RGB(5, 5, 6) : RGB(3, 3, 4);    // the hinge, ridged
			else if(x==9 || x==w-1 || y==0 || y==h-1 || (square && (x==w-4 || y==3 || y==h-4)))
				c = RGB(6, 6, 7);                             // the tray's edge
			else if(!square && (y<24 || y>=h-24)){
				c = (y==10 || y==h-11)? RGB(6, 6, 7) : RGB(4, 4, 5);       // ribbed panels
				if((y>=3 && y<7) || (y>=h-7 && y<h-3))
					if((x>=15 && x<23) || (x>=w-12 && x<w-4))
						c = RGB(26, 26, 27);                  // white clips
			}else if(d2<rr*rr){
				c = (d2>=(rr-2)*(rr-2))? RGB(7, 7, 8) : RGB(1, 1, 2);      // the well
			}else if((nl<12*12 || nr<12*12) && (dy<10 && dy>-10)){
				c = RGB(5, 5, 6);                             // thumb notches
			}
			px[y*w+x] = c;
		}
	}
	tex_end();
	gen_keep(t, square*2);
}


// The lid's inside: clear plastic with a raised frame, the hinge on the right.
static void gen_lid(VDP1_TEX *t)
{
	if(gen_cached(t, square*2+1))
		return;
	volatile u16 *px = tex_begin(t);
	int w = t->w, h = t->h, x, y;

	for(y=0; y<h; y++){
		for(x=0; x<w; x++){
			int e = x; if(y<e) e = y; if(w-1-x<e) e = w-1-x; if(h-1-y<e) e = h-1-y;
			u16 c = RGB(17, 18, 21);
			if(x>=w-6)
				c = RGB(11, 11, 13);                          // the hinge
			else if(e<3)
				c = RGB(23, 24, 27);                          // the frame
			else if(e==5)
				c = RGB(13, 14, 17);                          // its inner channel
			px[y*w+x] = c;
		}
	}
	tex_end();
	gen_keep(t, square*2+1);
}


// The lifted booklet's shadow, drawn half-transparent: a rectangle stretched over the booklet,
// down-right of it. Only its right and bottom bands show (the booklet hides the rest, even at
// its narrowest and with the least offset), so the rest is left transparent: VDP1 skips it.
static void gen_rshadow(VDP1_TEX *t)
{
	volatile u16 *px = tex_begin(t);
	int x, y;

	for(y=0; y<RSHADOW_H; y++){
		for(x=0; x<RSHADOW_W; x++){
			int e = x; if(y<e) e = y; if(RSHADOW_W-1-x<e) e = RSHADOW_W-1-x; if(RSHADOW_H-1-y<e) e = RSHADOW_H-1-y;
			int shown = (x>=RSHADOW_W-6 || y>=RSHADOW_H-6);
			px[y*RSHADOW_W+x] = (e>=1 && shown)? 0x8000 : 0;
		}
	}
	tex_end();
}


/******************************************************************************/
// Loading


// The Back stop's achievements (devdocs/14): the files as the loader brings them.

static int ra_tabs(char *line, char **f, int n)   // the fields at the tabs, ended in place
{
	int nf = 1;

	f[0] = line;
	while(nf<n){
		char *t = strchr(f[nf-1], '\t');
		if(t==NULL)
			break;
		*t = 0;
		f[nf++] = t+1;
	}
	return nf;
}


static int ra_num(char *s)
{
	int v = 0;

	while(*s>='0' && *s<='9')
		v = v*10 + (*s++ - '0');
	return v;
}


// The next line of a file just read, ended in place; NULL at the end.
static char *ra_line(char **t, char *end)
{
	char *s = *t, *e;

	if(s>=end)
		return NULL;
	for(e=s; e<end && *e!='\n'; e++)
		;
	if(e>s && e[-1]=='\r')
		e[-1] = 0;
	*e = 0;
	*t = e+1;
	return s;
}


// ra/index.txt: this game's set, its count and points; none: no panel.
static void ra_take_index(int len)
{
	char *t = (char*)RA_IDX_ADDR, *end = t+len, *line, *f[5];

	ra_state = -1;
	if(len<=0)
		return;
	while((line = ra_line(&t, end))!=NULL){
		if(line[0]=='#' || ra_tabs(line, f, 5)<5 || strcmp(f[0], bv_group))
			continue;
		ra_count = ra_num(f[3]);
		ra_points = ra_num(f[4]);
		ra_state = 1;
		return;
	}
}


// The set: "ach\t<id>\t<points>\t<type>\t<badge>\t<title>\t<desc>\t<conditions>" lines.
// The set: "ach	<id>	<points>	<type>	<badge>	<title>	<desc>	<conditions>" lines, parsed
// a slice at a time (ra_parse_some()): a long set (Dragon Force's) is mostly condition strings,
// and scanning it all at once in the cartridge's SDRAM held the case still as it opened
// (2026-10-27).
static void ra_take_set(int len)
{
	ra_n = 0;
	if(len<=0){
		ra_state = -1;                     // the index names it, the file is gone
		return;
	}
	ra_p = (char*)RA_SET_ADDR;
	ra_end = ra_p + len;
	ra_state = 6;
}


// One slice of the set's parse, up to 2 ms; once a frame (loader_step()).
static void ra_parse_some(void)
{
	u32 t0 = get_timer();
	char *line, *f[8];

	while(get_timer()-t0 < (u32)MS2TICK(2)){
		line = ra_line(&ra_p, ra_end);
		if(line==NULL || ra_n>=RA_MAX){
			if(ra_count<ra_n)
				ra_count = ra_n;
			ra_state = 2;                  // parsed: the unlock file next
			return;
		}
		if(strncmp(line, "ach	", 4) || ra_tabs(line, f, 8)<7)
			continue;
		RAENT *a = &ra[ra_n++];
		a->id = ra_num(f[1]);
		a->pts = ra_num(f[2]);
		a->type = (strcmp(f[3], "progression")==0)? 1 : (strcmp(f[3], "win_condition")==0)? 2 :
		          (strcmp(f[3], "missable")==0)? 3 : 0;
		a->unlocked = a->nobadge = 0;
		a->title = f[5];
		a->desc = f[6];
		a->min = 0;
	}
}


// The rows: the entries that pass the filter (L/R), in the set's order.
static void ra_build_list(void)
{
	int e;

	ra_ln = ra_f_unl = 0;
	for(e=0; e<ra_n; e++){
		RAENT *a = &ra[e];
		if(ra_filter==0 || (ra_filter==1 && a->unlocked) || (ra_filter==2 && !a->unlocked) ||
				(ra_filter>=3 && a->type==ra_filter-2)){
			ra_list[ra_ln++] = e;
			ra_f_unl += a->unlocked;
		}
	}
	// the count and the bar follow the filter (2 of 2 missable); All keeps the set's figures
	ra_f_tot = (ra_filter==0)? ra_count : ra_ln;
	if(ra_filter==0)
		ra_f_unl = ra_unl;
}


// The user's unlocks: "<game>\t<id>\t<minutes>[\t<points>]" lines; the figures and the tag
// (mastered: every one; beaten: every progression achievement and a win condition, as the app).
static void ra_take_unlocks(int len)
{
	char *t = (char*)RA_UNL_ADDR, *end = t+len, *line, *f[4];
	int i, prog = 0, prog_done = 0, win = 0, win_done = 0;

	ra_state = 3;
	ra_unl = ra_earned = 0;
	while(len>0 && (line = ra_line(&t, end))!=NULL){
		if(line[0]=='#' || ra_tabs(line, f, 4)<3 || strcmp(f[0], bv_group))
			continue;
		u32 id = ra_num(f[1]);
		for(i=0; i<ra_n; i++){
			if(ra[i].id==id && !ra[i].unlocked){
				ra[i].unlocked = 1;
				ra[i].min = ra_num(f[2]);
				ra_unl += 1;
				ra_earned += ra[i].pts;
				break;
			}
		}
	}
	for(i=0; i<ra_n; i++){
		if(ra[i].type==1){
			prog += 1;
			prog_done += ra[i].unlocked;
		}else if(ra[i].type==2){
			win += 1;
			win_done += ra[i].unlocked;
		}
	}
	ra_tag = (ra_n && ra_unl==ra_n)? 3 : ((prog || win) && prog_done==prog && (win==0 || win_done>0))? 2 :
	         (ra_unl)? 1 : 0;
	ra_build_list();
}


// The badge the panel wants next: a slot assigned and not read yet, else a slot for the first
// row in view without one (a free slot, or one holding a row out of view); -1 none.
static int ra_in_view(int e)           // is entry e one of the rows on screen?
{
	int r, last = ra_top+RA_ROWS;

	if(last>ra_ln)
		last = ra_ln;
	for(r=ra_top; r<last; r++)
		if(ra_list[r]==e)
			return 1;
	return 0;
}


static int ra_badge_wanted(void)
{
	int r, k, last = ra_top+RA_ROWS;

	if(last>ra_ln)
		last = ra_ln;
	for(k=0; k<RA_BSLOTS; k++)
		if(bslot_ent[k]>=0 && bslot_state[k]==0)
			return k;
	for(r=ra_top; r<last; r++){
		int e = ra_list[r], have = ra[e].nobadge;
		for(k=0; k<RA_BSLOTS; k++)
			if(bslot_ent[k]==e)
				have = 1;
		if(have)
			continue;
		for(k=0; k<RA_BSLOTS && bslot_ent[k]>=0; k++)
			;
		if(k==RA_BSLOTS){
			for(k=0; k<RA_BSLOTS && ra_in_view(bslot_ent[k]); k++)
				;
		}
		if(k==RA_BSLOTS)
			return -1;
		bslot_ent[k] = e;
		bslot_state[k] = 0;
		return k;
	}
	return -1;
}


// The next read the box needs: 0 the back, 1+ a disc, LD_SPINE the spine; -1 nothing left.
static int next_wanted(void)
{
	int i;

	if(closing)
		return -1;                         // (closing: nothing more, so the last step waits on no read)
	// At the Manual stop (back from the reader: everything to read again) the booklet is what's
	// in front of the user: its cover first, or a slow card showed the paper stand-in.
	if(m_langs && pos==POS_MANUAL && book_state==0)
		return LD_BOOK;
	if(back_state==0)
		return 0;
	for(i=0; i<disc_num; i++){
		if(discs[i].state==0)
			return i+1;
	}
	if(m_langs && book_state==0)
		return LD_BOOK;
	if(spine_state==0)
		return LD_SPINE;
	if(m_langs && pages[0].addr && pages_got<2 && stage==STAGE_FRAMES && lid.t>=lid.n)
		return LD_PAGE+pages_got;          // (only once the case has arrived and the lid is still)
	// The Back stop's achievements, after the art: the index, the set, the unlock file, the
	// badges' header, then the badges of the rows in view
	if(ra_state==0 && stage==STAGE_FRAMES)
		return LD_RAIDX;          // (once the case has arrived)
	if(ra_state==1)
		return LD_RASET;
	if(ra_state==2)
		return LD_RAUNL;
	if(ra_state==3)
		return LD_RABDG;
	if(ra_state==4 && bslot_vram && bdg_count>0 && pos==POS_BACK){
		if(!bslot_claimed){
			car_box_used(bslot_n+1);       // the slot is the box's now (a neighbour's cover, if it held one, lost)
			bslot_claimed = 1;
		}
		int k = ra_badge_wanted();
		if(k>=0)
			return LD_BADGE+k;
	}
	return -1;
}


// Check the image in BOX_IMG_ADDR and copy it into t (its size must match what was reserved).
static int take_image(VDP1_TEX *t, int len, int max_bytes)
{
	u8 *h = (u8*)BOX_IMG_ADDR;
	int w, ht;

	if(len<32 || h[0]!='S' || h[1]!='I' || h[2]!='M' || h[3]!='G' || ((h[10]<<8)|h[11])!=1)
		return 0;
	w  = (h[6]<<8) | h[7];
	ht = (h[8]<<8) | h[9];
	if(w<8 || (w&7) || ht<1 || ht>255 || w*ht*2>max_bytes || len<32+w*ht*2)
		return 0;

	vdp1_upload(t->addr, (void*)(BOX_IMG_ADDR+32), w*ht);
	t->w = w;
	t->h = ht;
	return 1;
}


// A manual page's overview (8-bit, see tools/manualtool) at MAN_COVER_ADDR into texture t, th
// rows tall (as wide as its shape, a multiple of 8), but at most px pixels: each texel the
// average of the 2x2 page pixels at its place, so print stays smooth. take_ov() checks it and
// starts; take_ov_rows() converts a few rows at a time (the loader calls it until it's done).
// It runs while the case flies out and opens, so it's cheap and spread out: the palette turned
// into summable words once, the source (in the cartridge's SDRAM, slow to read) stepped in
// 16.16 fixed point, no divisions per texel (the SH-2 divides in software). Done all at once,
// with divisions, it cost several frames there.
#define OV_ROWS       6                // rows converted per loader call (8 made the case miss frames,
                                       // 2 until frame_new() caught a vblank a call ran over)
static u32 pal_sum[256];               // a palette entry as r | g<<10 | b<<20: four add up safely
static struct {
	VDP1_TEX *t;                       // the texture being made; NULL none
	int w, ht, y;                      // the page's size; the next row
	u32 sx, sy, fy;                    // steps across and down the page, and where it is (16.16)
	volatile u16 *dst;                 // the next row, in the staged texture
	int *state, val;                   // set *state = val once it's in VRAM
}ov;

// Check the page and start converting it into t. 0 if it isn't usable.
static int take_ov(VDP1_TEX *t, int len, int th, int px)
{
	u8 *h = (u8*)MAN_COVER_ADDR;
	int w, ht, i;

	if(len<544 || h[0]!='S' || h[1]!='P' || h[2]!='A' || h[3]!='G' || ((h[10]<<8)|h[11])!=2)
		return 0;
	w  = (h[6]<<8) | h[7];
	ht = (h[8]<<8) | h[9];
	if(w<16 || ht<2 || len<544+w*ht)
		return 0;
	if(th>ht)
		th = ht;
	while(((th*w/ht)&~7)*th > px)
		th -= 2;
	t->w = (th*w/ht)&~7;
	t->h = th;
	for(i=0; i<256; i++){
		int c = (h[32+i*2]<<8) | h[33+i*2];
		pal_sum[i] = (c&31) | (((c>>5)&31)<<10) | (((c>>10)&31)<<20);
	}
	ov.t = t;
	ov.w = w;
	ov.ht = ht;
	ov.y = 0;
	ov.sx = (w<<16)/t->w;
	ov.sy = (ht<<16)/t->h;
	ov.fy = 0;
	ov.dst = tex_begin(t);
	return 1;
}


// Up to n more rows of the page being converted; 1 once it's all done (and going into VRAM).
static int take_ov_rows(int n)
{
	u8 *h = (u8*)MAN_COVER_ADDR;
	VDP1_TEX *t = ov.t;
	int x;

	for(; n>0 && ov.y<t->h; n--, ov.y++, ov.fy+=ov.sy){
		int y0 = ov.fy>>16, dy = (y0+1<ov.ht)? ov.w : 0;
		u8 *src = h + 544 + y0*ov.w;
		u32 fx = 0;
		for(x=0; x<t->w; x++, fx+=ov.sx){
			int x0 = fx>>16, dx = (x0+1<ov.w)? 1 : 0;
			u32 s = pal_sum[src[x0]] + pal_sum[src[x0+dx]] + pal_sum[src[x0+dy]] + pal_sum[src[x0+dx+dy]];
			ov.dst[x] = 0x8000 | (((s>>22)&31)<<10) | (((s>>12)&31)<<5) | ((s>>2)&31);
		}
		ov.dst += t->w;
	}
	if(ov.y<t->h)
		return 0;
	tex_end();
	ov.t = NULL;
	return 1;
}


static void case_size(VDP1_TEX *t, int *w, int *h);


// Call often: collect a finished read, or start the next one when the MCU is free. A texture is
// used once it's in VRAM (vdp1_pump() copies it while VDP1 isn't drawing); till then the read
// buffer stays as it is.
static void loader_step(void)
{
	static int *up_state, up_val;          // the state to set once the upload is done
	char path[GSTAT_KEY_MAX+24];

	if(vdp1_pump())
		return;
	gen_in = 1;                            // (queued first, before anything the loader brings)
	if(up_state){
		*up_state = up_val;
		up_state = NULL;
		dirty = 1;
	}
	if(ov.t){
		// a manual page being converted (a few rows a call), the read buffer kept till it's done
		if(take_ov_rows(OV_ROWS)){
			up_state = ov.state;
			up_val = ov.val;
		}
		return;
	}

	if(ld_what>=0){
		int len = read_file_poll();
		if(len==-2)
			return;
		if(ld_what==LD_RAIDX){           // (before the manual's catch-alls: these kinds are above LD_PAGE)
			ra_take_index(len);
		}else if(ld_what==LD_RASET){
			ra_take_set(len);
		}else if(ld_what==LD_RAUNL){
			ra_take_unlocks(len);
		}else if(ld_what==LD_RABDG){
			u8 *h = (u8*)BOX_IMG_ADDR;
			bdg_count = bdg_ver = 0;
			if(len>=16 && h[0]=='S' && h[1]=='B' && h[2]=='D' && h[3]=='G'){
				bdg_ver = (h[4]<<8) | h[5];
				bdg_count = (h[6]<<8) | h[7];
			}
			ra_state = 4;
			dirty = 1;
		}else if(ld_what>=LD_BADGE){
			int k = ld_what-LD_BADGE;
			up_state = &bslot_state[k];
			up_val = 1;
			if(len>=RA_BDG_BYTES){
				vdp1_upload(bslot_vram + k*RA_BDG_BYTES, (void*)BOX_IMG_ADDR, RA_BDG_BYTES/2);
			}else{
				ra[bslot_ent[k]].nobadge = 1;      // not to be had: the row draws without it
				bslot_ent[k] = -1;
			}
		}else if(ld_what==LD_BOOK){
			int W, H;
			case_size(&front, &W, &H);
			ov.state = &book_state;            // converted over the next calls (ov), then in
			ov.val = 1;
			if(!take_ov(&book, len, H*94/100, 0xc000/2)){
				up_state = &book_state;
				up_val = 2;
			}
		}else if(ld_what>=LD_PAGE){
			int W, H, k = ld_what-LD_PAGE;
			case_size(&front, &W, &H);
			ov.state = &pages_got;
			ov.val = k+1;
			if(!take_ov(&pages[k], len, H*94/100, PAGE_PX)){
				up_state = &pages_got;
				up_val = 3;
			}
		}else if(ld_what==LD_SPINE){
			u8 *h = (u8*)BOX_IMG_ADDR;
			up_state = &spine_state;
			up_val = 2;
			if(take_image(&spine, len, 0xc000-SPINE_OFF)){
				up_val = 1;
				spine_asp = (h[20]<<8) | h[21];
				if(spine_asp==0)
					spine_asp = spine.w*4096/spine.h;
			}
		}else if(ld_what==0){
			up_state = &back_state;
			up_val = 1;
			if(!take_image(&back, len, 0xc000)){
				back.w = (square)? 168 : 120;
				back.h = (square)? 144 : 184;
				gen_back(&back);
				up_val = 2;
			}
		}else{
			DISC *d = &discs[ld_what-1];
			up_state = &d->state;
			up_val = 1;
			if(!take_image(&d->tex, len, DISC_BYTES)){
				d->tex.w = d->tex.h = DISC_SIZE;
				gen_disc(&d->tex, ld_what);
				up_val = 2;
			}
		}
		ld_what = -1;
		return;
	}

	if(ra_state==6){                       // the set's parse, a slice a frame
		if(ra_slice_frame!=frame && !closing){
			ra_slice_frame = frame;
			ra_parse_some();
		}
		return;
	}
	if(video_busy() || !mcu_idle())        // (a zoom may have left a read going)
		return;
	int what = next_wanted();
	if(what<0)
		return;

	if(what>=LD_RAIDX){                   // (before the manual's: these kinds are above LD_BOOK)
		if(what==LD_RAIDX){
			read_file_start("/SAROO/ra/index.txt", 0, 0x10000, RA_IDX_ADDR);
		}else if(what==LD_RASET){
			snprintf(path, sizeof(path), "/SAROO/ra/%s.txt", bv_group);
			read_file_start(path, 0, 0x40000, RA_SET_ADDR);
		}else if(what==LD_RAUNL){
			if(strcmp(profile_id(), "u0")==0)
				strcpy(path, "/SAROO/achievements.txt");
			else
				snprintf(path, sizeof(path), "%s/%s/achievements.txt", PROFILE_DIR, profile_id());
			read_file_start(path, 0, 0x30000, RA_UNL_ADDR);
		}else{
			snprintf(path, sizeof(path), "/SAROO/ra/%s.bdg", bv_group);
			if(what==LD_RABDG){
				read_file_start(path, 0, 16, BOX_IMG_ADDR);
			}else{
				int e = bslot_ent[what-LD_BADGE];  // the locked form after the badges (.bdg v2)
				read_file_start(path, 16 + ((!ra[e].unlocked && bdg_ver>=2)? bdg_count+e : e)*RA_BDG_BYTES,
				                RA_BDG_BYTES, BOX_IMG_ADDR);
			}
		}
		ld_what = what;
		return;
	}
	if(what>=LD_BOOK){
		snprintf(path, sizeof(path), "/SAROO/box/manual/%s/%s/p%03d.ov", bv_group, (m_langs&1)? "us" : "jp",
				(what==LD_BOOK)? 1 : 2+what-LD_PAGE);
		read_file_start(path, 0, 0x12000, MAN_COVER_ADDR);
		ld_what = what;
		return;
	}
	if(what==0 || what==LD_SPINE){
		strcpy(path, (what)? "/SAROO/box/spine/" : "/SAROO/box/back/");
		strcpy(path+strlen(path), bv_group);
	}else{
		strcpy(path, "/SAROO/box/disc/");
		strcpy(path+strlen(path), list_title(discs[what-1].index));
	}
	strcpy(path+strlen(path), ".img");
	read_file_start(path, 0, 32+0xc000, BOX_IMG_ADDR);
	ld_what = what;
}


// Load everything still missing (with the screen dark, so nothing shows as a stand-in first),
// up to `ms` milliseconds.
static void loader_finish(int ms)
{
	u32 start = get_timer();

	while((next_wanted()>=0 || ld_what>=0 || ov.t || vdp1_busy()) && get_timer()-start < (u32)MS2TICK(ms))
		loader_step();
	vdp1_flush();
	loader_step();                         // sets the last state
}


// Let a read in progress finish (before the MCU is needed for something else).
static void loader_wait(void)
{
	u32 start = get_timer();

	while((ld_what>=0 || ov.t || vdp1_busy()) && get_timer()-start < (u32)MS2TICK(1500))
		loader_step();
	vdp1_flush();
	loader_step();                         // sets the last state
}


// A round shadow, drawn half-transparent down-right of a floating disc: a circle 0.9 of its size
// (40 texels across), 3..8 px off. The disc (radius 0.49 of its size: 21.7 texels) hides all but
// a crescent on the down-right side, so only the circle's down-right 32x32 texels are drawn, and
// within them the middle is left transparent (VDP1 skips it): everything within 17 texels of a
// point 3.5 up-left of the centre, which stays under the disc at any offset. A spot under the
// disc's hole stays.
static void gen_shadow(VDP1_TEX *t)
{
	volatile u16 *px = tex_begin(t);
	int x, y;

	for(y=0; y<SHADOW_H; y++){
		for(x=0; x<SHADOW_W; x++){
			int dx = 2*(x-SHADOW_CUT)+1, dy = 2*(y-SHADOW_CUT)+1;   // half texels from the centre
			int hx = dx+7, hy = dy+7;                                  // ... from the hidden middle's
			int r2 = dx*dx + dy*dy, h2 = hx*hx + hy*hy;
			u16 c = 0;
			if(r2 < 38*38 && (h2 >= 34*34 || h2 < 18*18))
				c = 0x8000;
			px[y*SHADOW_W+x] = c;
		}
	}
	tex_end();
}


/******************************************************************************/
// Motion


static void spring(SPRING *s, int target, int k, int d)
{
	s->v += ((target<<8) - s->x)*k >> 8;
	s->v = s->v*d >> 8;
	s->x += s->v;
}


// Ease out: fast, then slowing down. t in 0..256.
static int ease_out(int t)
{
	return 256 - (256-t)*(256-t)/256;
}


static int lerp(int a, int b, int t)
{
	return a + (b-a)*t/256;
}


// The lid's swing, u 0..256: an S-curve to 266 at 80% of the time, then settling back to 256.
static int ease_lid(int u)
{
	int x;

	if(u<205){
		x = u*256/205;
		return 266*((x*x/256)*(768-2*x)/256)/256;
	}
	x = (u-205)*256/51;
	return 266 - 10*((x*x/256)*(768-2*x)/256)/256;
}


static int tw_val(TWEEN *w)
{
	int u = (w->t>=w->n)? 256 : w->t*256/w->n;
	return w->from + (w->to-w->from)*ease_lid(u)/256;
}


static void tw_go(TWEEN *w, int to, int frames)
{
	w->from = tw_val(w);
	w->to = to;
	w->t = 0;
	w->n = frames;
}

#define LID()         tw_val(&lid)
#define LID_DONE()    (lid.t>=lid.n)


static void case_size(VDP1_TEX *t, int *w, int *h);


// How far right the shut case moves on the Front stop: to end at SIDE_RIGHT.
static int side_dx(void)
{
	int W, H;

	case_size(&front, &W, &H);
	return SIDE_RIGHT - W - (160 - W/2);
}


// The About panel's text: read the game's entry and wrap it to the panel (left of the case at
// its Front-stop place). A blocking read: the MCU must be free.
static void panel_setup(void)
{
	int W, H;

	case_size(&front, &W, &H);
	panel_x1 = SIDE_RIGHT - W - 10;
	panel_avail = about_load(bv_game);
	panel_lines = about_wrap(panel_x1-6-text_width("▼") - (PANEL_X0+8));
	if(panel_top+PANEL_ROWS > panel_lines)
		panel_top = (panel_lines>PANEL_ROWS)? panel_lines-PANEL_ROWS : 0;
}


// The About panel on the Front stop: the game's details and description in a box, with ▲/▼ at
// its right edge while there's more that way (Up/Down scroll).
static void panel_draw(void)
{
	int aw = text_width("▼");

	put_box(PANEL_X0, PANEL_Y0, panel_x1, PANEL_Y1, COL_BAR);
	put_rect(PANEL_X0, PANEL_Y0, panel_x1, PANEL_Y1, COL_ACCENT);
	about_rows(PANEL_Y0+7, PANEL_ROWS, panel_top, PANEL_X0+8, panel_x1-6-aw, COL_BAR);
	if(panel_top>0)
		menu_draw_string(panel_x1-3-aw, PANEL_Y0+4, BAR_COLOR(COL_DIM), "▲", 0, fbw-1);
	if(panel_top+PANEL_ROWS<panel_lines)
		menu_draw_string(panel_x1-3-aw, PANEL_Y1-19, BAR_COLOR(COL_DIM), "▼", 0, fbw-1);
}


// The shut case's width as drawn on the Back (the back's own shape), and how far left it moves
// on the Back stop: its left edge at SIDE_LEFT.
static int ra_case_w(void)
{
	int W, H;

	case_size(&front, &W, &H);
	return (back_state && back.h)? H*back.w/back.h : W;
}


static int bside_dx(void)
{
	return 160 - (SIDE_LEFT + ra_case_w()/2);
}


static u16 ra_rgb(int col)             // a theme colour as a VDP1 colour
{
	u32 c = theme_rgb(col);
	return 0x8000 | ((c>>19)<<10) | (((c>>11)&31)<<5) | ((c>>3)&31);
}


// The achievements panel's text (NBG0; its fills, bar and badges are VDP1 quads under it,
// rapanel_quads()): the count top right, then the rows in view.
static void rapanel_rows(void)
{
	char buf[80], t[16];
	int x1 = 312, y0 = PANEL_Y0, r;

	put_box(ra_x0+1, y0+RA_ROWS_Y-1, x1-1, y0+RA_ROWS_Y+1+RA_ROWS*RA_ROW_H, COL_CLEAR);
	for(r=0; r<RA_ROWS && ra_top+r<ra_ln; r++){
		RAENT *a = &ra[ra_list[ra_top+r]];
		int y = y0+RA_ROWS_Y + r*RA_ROW_H, tx = ra_x0+34, col = (a->unlocked)? COL_DONE : COL_DIM;
		menu_draw_string(tx, y, ((a->unlocked)? COL_TEXT : COL_DIM)<<4 | COL_CLEAR, a->title, 0, x1-6);
		playtime_text(a->min, t, sizeof(t));
		if(a->unlocked && t[0])
			snprintf(buf, sizeof(buf), RA_CUP "%d points \xc2\xb7 at %s", a->pts, t);
		else if(!a->unlocked && a->type==3)
			snprintf(buf, sizeof(buf), RA_CUP "%d points \xc2\xb7 Missable", a->pts);
		else
			snprintf(buf, sizeof(buf), RA_CUP "%d points", a->pts);
		menu_draw_string(tx, y+13, (col<<4)|COL_CLEAR, buf, 0, x1-6);
	}
}


// The whole panel's text: the border, the filter's name and the count on the header line (the
// completion bar between them is a quad), then the rows. The words are only redrawn when they
// change (a scroll, a filter), at a vblank: a redraw at every move flickered (2026-10-27).
static void rapanel_draw(void)
{
	char buf[24];
	int x1 = 312, y0 = PANEL_Y0;

	ra_x0 = SIDE_LEFT + ra_case_w() + 10;
	put_box(ra_x0, y0, x1, PANEL_Y1, COL_CLEAR);
	put_rect(ra_x0, y0, x1, PANEL_Y1, COL_ACCENT);
	// two header lines (the user wanted the app's L « » R, 2026-10-27): the filter's name and
	// its keys, then the count beside the bar (a quad)
	menu_draw_string(x1-6-text_width(RA_KEYS), y0+1, (COL_DIM<<4)|COL_CLEAR, RA_KEYS, 0, x1-1);
	menu_draw_string(ra_x0+6, y0+1, (COL_DIM<<4)|COL_CLEAR, ra_filter_name[ra_filter], 0, x1-8-text_width(RA_KEYS));
	snprintf(buf, sizeof(buf), "%d / %d", ra_f_unl, ra_f_tot);
	menu_draw_string(x1-6-text_width(buf), y0+12, (COL_DIM<<4)|COL_CLEAR, buf, 0, x1-1);
	rapanel_rows();
}


static void rapanel_clear(void)
{
	put_box(ra_x0, PANEL_Y0, 312, PANEL_Y1, COL_CLEAR);
}


// One frame of motion: targets from the position, springs toward them, sounds on the way.
static void step(void)
{
	int on_disc = ON_DISC(pos) && !closing;
	int on_book = m_langs && pos==POS_MANUAL && !closing;
	int on_back = (pos==POS_BACK) && !closing;
	int staged = (stage==STAGE_FRAMES);
	int i, down = 1, any_up = 0;

	frame += 1;
	if(stage_dir>0 && stage<STAGE_FRAMES)
		stage += 1;
	if(stage_dir<0 && stage>0)
		stage -= 1;

	// Discs rise once the lid is well open, one after another; they sink before it closes.
	if(LID()>=200 && lid_target==256 && !rise_planned){
		for(i=0; i<disc_num; i++)
			discs[i].rise_at = frame + 4*i;
		rise_planned = 1;
		sfx_play(SFX_RISE);
	}
	for(i=0; i<disc_num; i++){
		DISC *d = &discs[i];
		int up = on_disc && staged && rise_planned && frame>=d->rise_at && LID()>=200;
		if(launching && i!=pos-DISC0)
			up = 0;                       // the others sink back while the chosen one spins up
		any_up |= up;
		spring(&d->rise, (up)? 256 : 0, 30, 150);     // no overshoot: settles in ~15 frames
		if(d->rise.x<0){
			d->rise.x = 0;
			d->rise.v = 0;
		}
		if(SV(d->rise)>40)
			down = 0;
		d->focus += (((i==pos-DISC0)? 256 : 0) - d->focus)/4;
		if(launching && i==pos-DISC0)
			d->ang += SPIN_LAUNCH*((launch_t<30)? launch_t : 30)/30;     // spins up only at launch
	}
	if(discs_up && !any_up && !launching)
		sfx_play(SFX_SINK);               // the discs go back into the case
	discs_up = any_up;

	// The manual, on its stop once the lid is well open, slides out of the lid's clips and then
	// rises out of it; leaving, it settles back and slides back under them.
	int book_up = on_book && staged && LID()>=200;
	if(book_up && slide_t<SLIDE_FRAMES)
		slide_t += 1;
	else if(!book_up && SV(book_rise)<=4 && slide_t>0)
		slide_t -= 1;
	int lift = book_up && slide_t==SLIDE_FRAMES;
	if(lift && SV(book_rise)<8 && book_rise.v<=0)
		book_at = frame;
	spring(&book_rise, (lift)? 256 : 0, 30, 150);
	if(book_rise.x<0){
		book_rise.x = 0;
		book_rise.v = 0;
	}
	if(SV(book_rise)>40 || slide_t>0)
		down = 0;

	// A on it: once it's up, the cover swings open, and it stays open a moment (then the reader).
	if(book_open && SV(book_rise)>=250 && open_t<OPEN_FRAMES+OPEN_HOLD){
		if(open_t==0)
			sfx_play(SFX_PAGE);
		open_t += 1;
	}

	// The Front stop: the shut case moves right and the About panel opens left of it. The lid and
	// the flip wait for the case to come back to the middle.
	int at_front = (pos==POS_FRONT) && staged && !closing && !launching && panel_avail && !zoom_wait;
	spring(&side, (at_front && LID()<=2 && lid_target==0 && SV(flip)<=4)? 256 : 0, 30, 150);
	if(side.x<0){
		side.x = 0;
		side.v = 0;
	}
	if(at_front && SV(side)>=192 && !panel_on){
		panel_on = 1;
		panel_draw();
	}else if(!at_front && panel_on){
		panel_on = 0;
		put_box(PANEL_X0, PANEL_Y0, panel_x1, PANEL_Y1, COL_CLEAR);
	}

	// The Back stop (devdocs/14): once the case has turned to it, it moves left and the
	// achievements panel opens right of it; the flip waits for it to come back.
	int at_back = on_back && staged && !launching && ra_state==4 && !zoom_wait && SV(flip)>=252;
	spring(&bside, (at_back)? 256 : 0, 30, 150);
	if(bside.x<0){
		bside.x = 0;
		bside.v = 0;
	}
	if(at_back && SV(bside)>=192 && !rapanel_on){
		rapanel_on = 1;
		rapanel_draw();
	}else if(!at_back && rapanel_on){
		rapanel_on = 0;
		rapanel_clear();
	}

	// The lid opens when a disc is wanted, the case faces front and it's out of the carousel;
	// it closes once the discs are down.
	// It waits for what's inside: the discs and the booklet's art, up to 400 ms (with no frames
	// missed it opened before the booklet's art was in, a plain booklet for a moment).
	int old = lid_target, want = (on_disc || on_book) && staged && SV(flip)<=4 && SV(side)<=4;
	int inside = gen_in && !(m_langs && book_state==0);
	for(i=0; i<disc_num; i++){
		if(discs[i].state==0)
			inside = 0;
	}
	if(!want || lid_target || inside)
		lid_wait = 0;
	else if(!lid_wait)
		lid_wait = get_timer() | 1;
	if(want && (lid_target || inside || (gen_in && lid_wait && get_timer()-lid_wait > (u32)MS2TICK(400))))
		lid_target = 256;
	else if(down)
		lid_target = 0;
	if(lid_target!=old){
		if(lid_target)
			sfx_play(SFX_CLICK);
		lid_sounded = (lid_target)? 1 : 0;
		rise_planned = 0;
		tw_go(&lid, lid_target, (lid_target)? LID_OPEN : LID_SHUT);
	}
	if(lid.t<lid.n)
		lid.t += 1;
	if(lid_sounded==1 && LID()>=250){
		sfx_play(SFX_THUNK);          // settles open
		lid_sounded = 2;
	}
	if(lid_sounded==0 && lid_target==0 && lid.from>0 && LID()<=4){
		sfx_play(SFX_THUNK);          // shut
		lid_sounded = 3;
	}

	// The case turns to the back only while it's shut.
	old = flip_target;
	int shut = (LID()<=2 && lid_target==0);
	flip_target = ((on_back && shut && SV(side)<=4) || SV(bside)>4)? 256 : (shut || flip_target==0)? 0 : flip_target;
	if(flip_target!=old)
		sfx_play(SFX_WHOOSH);
	spring(&flip, flip_target, 30, 150);

	// Closing: once everything is home, slide back into the carousel.
	if(closing && down && LID()<=1 && LID_DONE() && SV(flip)<=2 && SV(side)<=2 && SV(bside)<=2)
		stage_dir = -1;

	if(launching)
		launch_t += 1;

	glint_t = (LID()<=0 && lid_target==0 && staged && !closing && (SV(flip)<=1 || SV(flip)>=255))? glint_t+1 : 0;
	dirty = 1;
}


/******************************************************************************/
// Drawing


static int cmd_n;

static void quad(int ctrl, int pmod, int colr, VDP1_TEX *t, int grda, int *v)
{
	vdp1_quad(cmd_n++, ctrl, pmod, colr, (t)? t->addr>>3 : 0, (t)? ((t->w/8)<<8) | t->h : 0, grda, v);
}


// A uniform Gouraud table (n: 0 lid, 1 flip) at brightness level 0..31 (16 = unchanged).
static int gouraud(int n, int level)
{
	volatile u16 *g = VDP1_VRAM16 + GOURAUD_BOX/2 + n*4;
	int i;

	if(level<0)
		level = 0;
	if(level>31)
		level = 31;
	for(i=0; i<4; i++)
		g[i] = (level<<10) | (level<<5) | level;
	return (GOURAUD_BOX>>3) + n;
}


static void user_clip(int x0, int y0, int x1, int y1)
{
	int v[8] = {x0, y0, 0, 0, x1, y1, 0, 0};
	vdp1_quad(cmd_n++, 0x0008, 0, 0, 0, 0, 0, v);
}


// Case size: a US/EU long box 176 px tall; a Japanese jewel case 144x144.
static void case_size(VDP1_TEX *t, int *w, int *h)
{
	if(square){
		*w = *h = 144;
	}else{
		*h = 176;
		*w = (t && t->h)? 176*t->w/t->h : 114;
	}
}


// The glint: a light band sweeping across the closed case, clipped to it.
static void draw_glint(int x0, int y0, int w, int h)
{
	int g = glint_t%GLINT_EVERY - (GLINT_EVERY-GLINT_FRAMES);
	if(g<0)
		return;
	int bx = x0 - 30 + (w+60)*g/GLINT_FRAMES;
	int v[8] = {bx, y0, bx+12, y0, bx+12-28, y0+h-1, bx-28, y0+h-1};
	user_clip(x0, y0, x0+w-1, y0+h-1);
	quad(0x0004, 0x00c0 | 0x0400 | HALF, RGB(28, 28, 30), NULL, 0, v);
}


// The point at u, v (0..256 across and down) of quad q (top-left, top-right, bottom-right,
// bottom-left), into p[0], p[1].
static void qpt(int *q, int u, int v, int *p)
{
	p[0] = lerp(lerp(q[0], q[2], u), lerp(q[6], q[4], u), v);
	p[1] = lerp(lerp(q[1], q[3], u), lerp(q[7], q[5], u), v);
}


// A part of quad q (u0..u1 across, v0..v1 down) as a polygon of colour c in mode pmod.
static void qpart(int *q, int u0, int v0, int u1, int v1, int pmod, u16 c, int g)
{
	int r[8];

	qpt(q, u0, v0, r);
	qpt(q, u1, v0, r+2);
	qpt(q, u1, v1, r+4);
	qpt(q, u0, v1, r+6);
	quad(0x0004, 0x00c0 | pmod, c, NULL, g, r);
}


// The clips that hold the manual in the lid (quad l), over the booklet: a US long box's four
// corners, a jewel case's two tabs on its open edge. Solid (a see-through dither read badly):
// pale plastic with a darker rim about a pixel wide.
static void draw_clips(int *l)
{
	static const u8 us[4][4] = {{12, 12, 42, 30}, {214, 12, 244, 30}, {12, 226, 42, 244}, {214, 226, 244, 244}};
	static const u8 jp[2][4] = {{6, 40, 32, 66}, {6, 190, 32, 216}};
	int k, n = (square)? 2 : 4;

	for(k=0; k<n; k++){
		const u8 *c = (square)? jp[k] : us[k];
		qpart(l, c[0], c[1], c[2], c[3], 0, RGB(11, 12, 15), 0);
		qpart(l, c[0]+3, c[1]+2, c[2]-3, c[3]-2, 0, RGB(21, 23, 27), 0);
	}
}


// How far the manual has slid out of the clips, 0..256 (eased in and out).
static int book_slid(void)
{
	int s = slide_t*256/SLIDE_FRAMES;

	return (3*s*s - 2*s*s*s/256)/256;
}


// A placeholder page while the manual opens (the reader shows the real ones): paper with a few
// lines of "text" (text 1), and a heading too (2). x0..x1, y0..y1 on screen.
static void draw_paper(int x0, int y0, int x1, int y1, int text)
{
	int v[8] = {x0, y0, x1, y0, x1, y1, x0, y1}, w = x1-x0, h = y1-y0, k;

	quad(0x0004, 0x00c0, RGB(28, 28, 26), NULL, 0, v);
	if(!text || w<24)
		return;
	int m = w*14/100, t = y0 + h*12/100;
	if(text==2){
		int hd[8] = {x0+m, t, x0+w/2, t, x0+w/2, t+3, x0+m, t+3};
		quad(0x0004, 0x00c0, RGB(16, 16, 16), NULL, 0, hd);
	}
	for(k=0; k<7; k++){
		int y = t + 14 + k*h*9/100, r = (k==6)? x0+w*55/100 : x1-m;
		int ln[8] = {x0+m, y, r, y, r, y+1, x0+m, y+1};
		quad(0x0004, 0x00c0, RGB(21, 21, 20), NULL, 0, ln);
	}
}


// The floating manual (rectangle x0..x1, y0..y1) opening: the cover swings over on the spine
// (left for a US booklet, right for a Japanese one) and the spread moves to stay in the middle.
static void draw_book_open(int x0, int y0, int x1, int y1, int rtl)
{
	int t = (open_t<OPEN_FRAMES)? open_t : OPEN_FRAMES;
	int o = ease_out(t*256/OPEN_FRAMES), bw = x1-x0, bh = y1-y0, cy = (y0+y1)/2;
	int a = o*128/256, c = isin(a+64), s = isin(a);
	int ph = bh*(256 + 30*s/32767)/256;              // the free edge, nearer, looks taller
	int dir = (rtl)? -1 : 1;
	int sp = (rtl)? x1 - bw/2*o/256 : x0 + bw/2*o/256;   // the spine
	int xf = sp + dir*bw*c/32767;                    // the cover's free edge

	// The first page (the real 3rd page once it's read, else a placeholder), the cover over it,
	// and the spine's shadow line over both
	int real = (pages_got==2);
	int p0 = (rtl)? sp-bw : sp, pv[8] = {p0, y0, p0+bw, y0, p0+bw, y1, p0, y1};
	if(real)
		quad(0x0002, 0x00c0 | (5<<3), 0, &pages[1], 0, pv);
	else
		draw_paper(p0, y0, p0+bw, y1, 2);

	if((xf-sp)*dir > 1 || (xf-sp)*dir < -1){
		int v[8];
		if(c>=0){
			// the cover's front, its spine edge at sp, darker as it turns edge-on
			int a0 = (rtl)? xf : sp, a1 = (rtl)? sp : xf;
			int ta = (rtl)? cy-ph/2 : y0, tb = (rtl)? y0 : cy-ph/2;
			int ba = (rtl)? cy+ph/2 : y1, bb = (rtl)? y1 : cy+ph/2;
			int g = gouraud(3, 9 + 7*c/32767);
			v[0] = a0; v[1] = ta; v[2] = a1; v[3] = tb; v[4] = a1; v[5] = bb; v[6] = a0; v[7] = ba;
			if(book_state==1)
				quad(0x0002, 0x00c0 | (5<<3) | 4, 0, &book, g, v);
			else
				quad(0x0004, 0x00c0 | 4, RGB(26, 26, 27), NULL, g, v);
		}else{
			// past upright: the inside of the cover (the real 2nd page), lighter as it lies down
			int l0 = (rtl)? sp : xf, l1 = (rtl)? xf : sp;
			if(t>=OPEN_FRAMES){
				v[0] = v[6] = l0; v[2] = v[4] = l1; v[1] = v[3] = y0; v[5] = v[7] = y1;
			}else if(rtl){
				v[0] = l0; v[1] = y0; v[2] = l1; v[3] = cy-ph/2; v[4] = l1; v[5] = cy+ph/2; v[6] = l0; v[7] = y1;
			}else{
				v[0] = l0; v[1] = cy-ph/2; v[2] = l1; v[3] = y0; v[4] = l1; v[5] = y1; v[6] = l0; v[7] = cy+ph/2;
			}
			int g = gouraud(3, 9 + 7*(-c)/32767), gm = (t<OPEN_FRAMES)? 4 : 0;
			if(real)
				quad(0x0002, 0x00c0 | (5<<3) | gm, 0, &pages[0], (gm)? g : 0, v);
			else if(t>=OPEN_FRAMES)
				draw_paper(l0, y0, l1, y1, 1);
			else
				quad(0x0004, 0x00c0 | 4, RGB(26, 26, 25), NULL, g, v);
		}
	}
	int g[8] = {sp-1, y0, sp, y0, sp, y1, sp-1, y1};
	quad(0x0004, 0x00c0, RGB(17, 17, 16), NULL, 0, g);
}


// The manual: lying in the open lid (quad l: the lid's inside), or rising out of it to float in
// front of the case. g: the lid's Gouraud level.
static void draw_book(int *l, int W, int H, int lv)
{
	int r = SV(book_rise), k, v[8], f[8];
	if(r<0) r = 0;
	if(r>256) r = 256;
	if(zoom_hide==3)
		return;                            // zoomed into: the picture is over its place

	// In the lid: inset from its edges, and slid toward the hinge as it comes out of the clips.
	// Floating: as tall as the case, in the middle.
	int in = BOOK_IN, sl = book_slid();
	int cx = (l[0]+l[2])/2;
	for(k=0; k<4; k++){
		int lw = (k==0 || k==3)? l[2]-l[0] : l[4]-l[6];
		v[k*2]   = l[k*2] + (cx-l[k*2])*in/256 + lw*SLIDE_U/256*sl/256;
		v[k*2+1] = l[k*2+1] + (((k==0 || k==1)? 1 : -1)*(l[7]-l[1]))*in/256;
	}
	int bw = (book.w && book.h)? H*94/100*book.w/book.h : W*88/100;
	int bh = H*94/100;
	if(bw>W+40){
		bw = W+40;
		bh = bw*book.h/book.w;
	}
	int fy = CASE_CY - 6;
	if(r>128)
		fy += isin(((frame-book_at)*BOB_SPEED)>>2)*BOB_PX*(r-128)/(32767*128);
	f[0] = 160-bw/2;  f[1] = fy-bh/2;
	f[2] = 160+bw/2;  f[3] = fy-bh/2;
	f[4] = 160+bw/2;  f[5] = fy+bh/2;
	f[6] = 160-bw/2;  f[7] = fy+bh/2;
	for(k=0; k<8; k++)
		v[k] = lerp(v[k], f[k], r);
	book_rect[0] = v[0];  book_rect[1] = v[1];
	book_rect[2] = v[2]-v[0];  book_rect[3] = v[5]-v[1];

	// A soft shadow on the case under it while it's up, further away the higher it is.
	if(r>64){
		int off = 4 + 8*r/256, m = 3;
		int sv[8] = {v[0]+off-m, v[1]+off-m, v[2]+off+m, v[3]+off-m, v[4]+off+m, v[5]+off+m, v[6]+off-m, v[7]+off+m};
		user_clip(160-W, CASE_CY-H/2, 160+W-1, CASE_CY+H/2-1);
		quad(0x0002, 0x0080 | 0x0400 | (5<<3) | HALF, 0, &rshadow, 0, sv);
	}
	int level = lerp(lv, 16, r);
	int g = (level<16)? gouraud(3, level) : 0, gm = (g)? 4 : 0;     // shading only while it's dimmed

	// Its pages, showing at the open side and the bottom (thin strips along those edges): a US
	// booklet is bound on the left, a Japanese one on the right.
	int rtl = !(m_langs&1), d;
	if(open_t>0){
		draw_book_open(v[0], v[1], v[2], v[5], rtl);
		return;
	}
	int *e0 = (rtl)? v+0 : v+2, *e1 = (rtl)? v+6 : v+4;               // the open edge, top to bottom
	for(d=2; d>=1; d--){
		int o = 2*d, ox = (rtl)? -o : o;
		u16 col = (d==2)? RGB(17, 17, 16) : RGB(27, 27, 25);
		int side[8] = {e0[0], e0[1], e0[0]+ox, e0[1]+o, e1[0]+ox, e1[1]+o, e1[0], e1[1]};
		int foot[8] = {v[6], v[7], v[4], v[5], v[4]+ox, v[5]+o, v[6]+ox, v[7]+o};
		quad(0x0004, 0x00c0 | gm, col, NULL, g, side);
		quad(0x0004, 0x00c0 | gm, col, NULL, g, foot);
	}
	if(book_state==1){
		quad(0x0002, 0x00c0 | (5<<3) | gm, 0, &book, g, v);
	}else{
		quad(0x0004, 0x00c0 | gm, RGB(26, 26, 27), NULL, g, v);      // a plain booklet
		int b[8], m = 6;
		for(k=0; k<8; k++)
			b[k] = v[k];
		b[0] += m; b[1] += m; b[2] -= m; b[3] += m; b[4] -= m; b[5] -= m; b[6] += m; b[7] -= m;
		quad(0x0004, 0x00c0 | gm, RGB(20, 20, 23), NULL, g, b);
	}

	// The fold, a little darker.
	int u0 = (rtl)? 246 : 0, u1 = (rtl)? 256 : 10;
	qpart(v, u0, 0, u1, 256, HALF, RGB(0, 0, 0), 0);
}


// The closed case at x0,y0 (w x h of the front), turned by the flip. It turns about its middle
// with its left edge coming toward you, so its left side, the spine, comes round between the
// front and the back: D*sin wide, in the middle of the turn.
static void draw_closed(int x0, int y0, int w, int h)
{
	if(zoom_hide==1)
		return;                            // zoomed into: the picture is over its place
	int f = SV(flip);
	if(f<0) f = 0;
	if(f>256) f = 256;
	int a = f*128/256;                    // 0..128 = 0..180 degrees
	int c = isin(a+64), s = isin(a);      // cos, sin (Q15)
	int cw = (c<0)? -c : c;
	VDP1_TEX *t = (a<64)? &front : &back;
	int tw = w;

	if(t==&back){
		if(back_state==0 || back.h==0)
			t = NULL;
		else
			tw = h*back.w/back.h;
	}
	int dw = tw*cw/32767;
	if(dw<2)
		dw = 2;
	int cx = x0 + w/2, cy = y0 + h/2;
	int dh = h*8/100*s/32767;             // the edge turning toward you looks taller
	int hl = (a<64)? h+dh : h-dh, hr = (a<64)? h-dh : h+dh;
	int depth = (spine_state==1)? h*spine_asp/4096 : w*((disc_num>1)? 40 : 17)/256;
	int ds = depth*s/32767;               // the side's width on screen
	int xl = cx + ((a<64)? ds/2 : -ds/2) - dw/2, xr = xl + dw - 1;
	int v[8] = {xl, cy-hl/2, xr, cy-hr/2, xr, cy+hr/2, xl, cy+hl/2};

	if(ds>=1 && f>0 && f<256){
		// The side's far edge is a little shorter than the one against the face.
		int far = h*16/100*depth/w*cw/32767;
		int x0s = (a<64)? xl-ds : xr+1, x1s = x0s + ds - 1;
		int hs0 = (a<64)? hl-far : hr, hs1 = (a<64)? hl : hr-far;
		int e[8] = {x0s, cy-hs0/2, x1s, cy-hs1/2, x1s, cy+hs1/2, x0s, cy+hs0/2};
		int g = gouraud(2, 4 + 10*s/32767);
		if(spine_state==1)
			quad(0x0002, 0x00c0 | (5<<3) | 4, 0, &spine, g, e);
		else
			quad(0x0004, 0x00c0 | 4, RGB(4, 4, 5), NULL, g, e);
	}

	if(f==0 || f==256){
		if(t)
			quad(0x0002, 0x00c0 | (5<<3), 0, t, 0, v);
		if(stage==STAGE_FRAMES)
			draw_glint(xl, cy-h/2, dw, h);
	}else if(t){
		quad(0x0002, 0x00c0 | (5<<3) | 4, 0, t, gouraud(1, 6 + 10*cw/32767), v);
	}else{
		quad(0x0004, 0x00c0, RGB(4, 4, 6), NULL, 0, v);
	}
}


// A disc centred at cx,cy, size px across, turned by its angle.
static void draw_disc(DISC *d, int cx, int cy, int size, int dim)
{
	int a = d->ang>>8;
	int c = isin(a+64), s = isin(a), h = size/2;
	int v[8], k;
	static const int ux[4] = {-1, 1, 1, -1}, uy[4] = {-1, -1, 1, 1};

	for(k=0; k<4; k++){
		v[k*2]   = cx + (ux[k]*c - uy[k]*s)*h/32767;
		v[k*2+1] = cy + (ux[k]*s + uy[k]*c)*h/32767;
	}
	quad(0x0002, 0x0080 | ((size<DISC_SIZE)? 0x1000 : 0) | (5<<3) | ((dim)? 2 : 0), 0, &d->tex, 0, v);   // shrunk: high-speed shrink
}


// Where disc k is: r 0 in the tray .. 256 in the arc (springs overshoot past it), floating.
static void disc_place(int k, int r, int d, int span, int hx, int *cx, int *cy, int *size)
{
	DISC *dk = &discs[k];
	int rc = (r<0)? 0 : (r>256)? 256 : r;
	int size_up = d*(85 + 30*dk->focus/256)/100, size_rest = d*80/100;
	int tx, ty;

	if(disc_num==1){
		tx = hx;
		ty = CASE_CY - 10;
	}else{
		int t = 2*k - (disc_num-1);
		tx = 160 - span/2 + span*k/(disc_num-1);
		ty = CASE_CY - 12 + (t*t*12)/((disc_num-1)*(disc_num-1)) - 10*dk->focus/256;
	}
	*cx = lerp(hx, tx, r);
	*cy = lerp(CASE_CY, ty, r);
	*size = lerp(size_rest, size_up, rc);
	if(rc>128){
		// Floating: a slow drift that starts from where the disc arrives (sine 0), easing in;
		// neighbours drift in opposite directions.
		int amp = BOB_PX*((rc<256)? rc-128 : 128);
		int b = isin(((frame-dk->rise_at)*BOB_SPEED)>>2)*amp/(32767*128);
		*cy += (k&1)? b : -b;
	}
}


static void draw_open(void)
{
	int W, H, i;

	case_size(&front, &W, &H);
	int o = LID();
	if(o<0) o = 0;
	if(o>280) o = 280;
	int y0 = CASE_CY - H/2, y1 = y0 + H - 1;
	int hinge = 160 - W/2 + (W/2)*((o<256)? o : 256)/256;
	int a = o*128/256;                    // lid angle, 128 = 180 degrees
	int c = isin(a+64), s = isin(a);
	int fx = hinge + W*c/32767;
	int ph = H*(256 + 46*s/32767)/256;    // the free edge, nearer, looks taller
	int ft = CASE_CY - ph/2, fb = CASE_CY + ph/2;
	int tray_x = hinge, hx = tray_x + W/2;

	// Tray, and the hub in the middle of its well.
	int t1[8] = {tray_x, y0, tray_x+W-1, y0, tray_x+W-1, y1, tray_x, y1};
	quad(0x0002, 0x00c0 | (5<<3), 0, &tray, 0, t1);
	hx = tray_x + 9*W/tray.w + (W - 9*W/tray.w)/2;
	int hb[8] = {hx-HUB_SIZE/2, CASE_CY-HUB_SIZE/2, hx+HUB_SIZE/2-1, CASE_CY-HUB_SIZE/2,
			hx+HUB_SIZE/2-1, CASE_CY+HUB_SIZE/2-1, hx-HUB_SIZE/2, CASE_CY+HUB_SIZE/2-1};
	quad(0x0002, 0x0080 | (5<<3), 0, &hub, 0, hb);

	// The lid's inside, once it's past 90 degrees (on the left), with the manual lying in it under
	// its clips and the discs; once the manual is rising it's drawn over them instead, below.
	int book_over = SV(book_rise)>96;
	int l1[8] = {fx, ft, hinge-1, y0, hinge-1, y1, fx, fb};
	if(c<0){
		int lv = 8 + 8*(-c)/32767;
		int g = (lv<16)? gouraud(0, lv) : 0, gm = (g)? 4 : 0;
		if(m_langs && SV(book_rise)<=0 && slide_t==0){
			// The booklet lying in it hides the middle of the lid: just its margins, its frame and
			// the hinge, as flat shapes (the whole texture under the booklet was VDP1 time wasted).
			static const short mg[7][5] = {
				{0, 0, 256, BOOK_IN, 0}, {0, 256-BOOK_IN, 256, 256, 0}, {0, BOOK_IN, BOOK_IN, 256-BOOK_IN, 0},
				{256-BOOK_IN, BOOK_IN, 256, 256-BOOK_IN, 0},
				{0, 0, 256, 4, 1}, {0, 252, 256, 256, 1}, {0, 0, 7, 256, 1}};
			static const u16 col[2] = {RGB(17, 18, 21), RGB(23, 24, 27)};
			int k;
			for(k=0; k<7; k++)
				qpart(l1, mg[k][0], mg[k][1], mg[k][2], mg[k][3], gm, col[mg[k][4]], g);
			qpart(l1, 242, 0, 256, 256, gm, RGB(11, 11, 13), g);
		}else{
			quad(0x0002, 0x00c0 | (5<<3) | gm, 0, &lidin, g, l1);
		}
		if(m_langs && !book_over)
			draw_book(l1, W, H, lv);
		draw_clips(l1);
	}

	// Discs: in the tray at rest; rising into an arc over the open case.
	int d = (W*9/10 < 104)? W*9/10 : 104;
	int focus = pos-DISC0;
	int span = ((2*W+60 < 280)? 2*W+60 : 280) - d;
	int order[DISC_MAX+1], n = 0;
	for(i=0; i<disc_num; i++)
		if(i!=focus)
			order[n++] = i;
	if(focus>=0 && focus<disc_num)
		order[n++] = focus;                // the highlighted one on top

	// Shadows on the case, under discs well up.
	if(c<0){
		user_clip(hinge-W, y0, hinge+W-1, y1);
		for(i=0; i<n; i++){
			DISC *dk = &discs[order[i]];
			int r = SV(dk->rise);
			if(dk->state==0 || r<64 || (zoom_hide==2 && order[i]==focus))
				continue;
			int k = order[i], dx, dy, size;
			disc_place(k, r, d, span, hx, &dx, &dy, &size);
			int off = 3 + 5*((r<256)? r : 256)/256;     // higher up, further away
			int h = size*45/100, c = h*SHADOW_CUT/20;    // h: 20 texels, the circle's radius
			int sv[8] = {dx+off-c, dy+off-c, dx+off+h, dy+off-c, dx+off+h, dy+off+h, dx+off-c, dy+off+h};
			quad(0x0002, 0x0080 | 0x0400 | (5<<3) | HALF, 0, &shadow, 0, sv);
		}
	}

	for(i=0; i<n; i++){
		int k = order[i];
		DISC *dk = &discs[k];
		if(dk->state==0 || (zoom_hide==2 && k==focus))
			continue;
		int r = SV(dk->rise), cx, cy, size;
		disc_place(k, r, d, span, hx, &cx, &cy, &size);
		if(launching && k==focus && launch_t>30){
			int lt = (launch_t-30)*256/20;
			if(lt>256) lt = 256;
			lt = lt*lt/256;                            // ease in: faster and faster
			cx = lerp(cx, 160, lt);
			cy = lerp(cy, 120, lt);
			size = lerp(size, 236, lt);
		}
		draw_disc(dk, cx, cy, size, k!=focus);
		if(k==focus){
			focus_rect[0] = cx-size/2;  focus_rect[1] = cy-size/2;
			focus_rect[2] = focus_rect[3] = size;
		}
	}

	// The manual, rising out of the lid or floating over the case.
	if(c<0 && m_langs && book_over)
		draw_book(l1, W, H, 8 + 8*(-c)/32767);

	// The lid's outside, still covering the tray (under 90 degrees).
	if(c>=0){
		int g = gouraud(0, 8 + 8*c/32767);
		int l[8] = {hinge, y0, fx, ft, fx, fb, hinge, y1};
		if(fx-hinge<2){
			l[2] = l[4] = hinge+2;
		}
		quad(0x0002, 0x00c0 | (5<<3) | 4, 0, &front, g, l);
	}
}


// The achievements panel's VDP1 part: its fill, the completion bar, the highlighted row's
// bar, the badges in VRAM (a dim square for one not in yet); then the details pop-up's fill
// and its badge at full size while it's up. Under the text layer, which holds the words.
static void rapanel_quads(void)
{
	char buf[24];
	int x0 = ra_x0, x1 = 312, y0 = PANEL_Y0, y1 = PANEL_Y1, r, k;
	int v[8] = {x0, y0, x1, y0, x1, y1, x0, y1};

	quad(0x0004, 0x00c0, ra_rgb(COL_BAR), NULL, 0, v);
	// the completion bar between the filter's name and the count: an outline, a dark trough and
	// the fill, at least a sliver once anything is unlocked (1 of 32 was a green dot on a trough
	// the panel's own colour, 2026-10-27)
	snprintf(buf, sizeof(buf), "%d / %d", ra_f_unl, ra_f_tot);
	int bx0 = x0+6, bx1 = x1-6-text_width(buf)-8, by = y0+16;
	if(bx1-bx0 >= 12){
		int o[8] = {bx0-1, by-1, bx1+1, by-1, bx1+1, by+7, bx0-1, by+7};
		int b[8] = {bx0, by, bx1, by, bx1, by+6, bx0, by+6};
		quad(0x0004, 0x00c0, RGB(9, 11, 18), NULL, 0, o);
		quad(0x0004, 0x00c0, RGB(0, 0, 2), NULL, 0, b);
		if(ra_filter==0 && ra_n && ra_unl>=ra_n){
			// mastered, and only on the unfiltered bar (the user, 2026-10-27): the fill a rainbow
			// flowing along it, six Gouraud-shaded pieces between hues of the wheel, the hues
			// stepping on every few frames; two table sets, as VDP1 may be drawing with the other
			volatile u16 *gt = VDP1_VRAM16 + (RA_GRD + ra_grd_set*48)/2;
			int seg, w = bx1-bx0-2, h0 = (frame/5)%12;
			for(seg=0; seg<6; seg++){
				int xa = bx0+1 + w*seg/6, xb = bx0+1 + w*(seg+1)/6;
				int g[8] = {xa, by+1, xb, by+1, xb, by+5, xa, by+5};
				gt[seg*4+0] = gt[seg*4+3] = ra_hue[(h0+seg*2)%12];
				gt[seg*4+1] = gt[seg*4+2] = ra_hue[(h0+seg*2+2)%12];
				vdp1_quad(cmd_n++, 0x0004, 0x00c0 | 4, RGB(16, 16, 16), 0, 0, (RA_GRD + ra_grd_set*48)/8 + seg, g);
			}
			ra_grd_set ^= 1;
		}else if(ra_f_tot && ra_f_unl){
			int fx = bx0+1 + (bx1-bx0-2)*ra_f_unl/ra_f_tot;
			if(fx<bx0+3)
				fx = bx0+3;
			int g[8] = {bx0+1, by+1, fx, by+1, fx, by+5, bx0+1, by+5};
			quad(0x0004, 0x00c0, ra_rgb(COL_DONE), NULL, 0, g);
		}
	}
	for(r=0; r<RA_ROWS && ra_top+r<ra_ln; r++){
		int e = ra_list[ra_top+r], y = y0+RA_ROWS_Y + r*RA_ROW_H;
		int p[8] = {x0+6, y+2, x0+29, y+2, x0+29, y+25, x0+6, y+25};
		if(ra_top+r==ra_cur){
			int sq[8] = {x0+3, y, x1-3, y, x1-3, y+27, x0+3, y+27};
			quad(0x0004, 0x00c0, ra_rgb(COL_SELBG), NULL, 0, sq);
		}
		for(k=0; k<RA_BSLOTS && !(bslot_ent[k]==e && bslot_state[k]==1); k++)
			;
		if(k<RA_BSLOTS)
			vdp1_quad(cmd_n++, 0x0002, 0x00c0 | (5<<3), 0, (bslot_vram + k*RA_BDG_BYTES)>>3, (6<<8) | 48, 0, p);
		else
			quad(0x0004, 0x00c0, RGB(6, 7, 14), NULL, 0, p);
	}
	if(ra_popup && ra_ln){
		int e = ra_list[ra_cur];
		int q[8] = {14, ra_popup_y0, 305, ra_popup_y0, 305, ra_popup_y1, 14, ra_popup_y1};
		int w[8] = {26, ra_popup_y0+12, 73, ra_popup_y0+12, 73, ra_popup_y0+59, 26, ra_popup_y0+59};
		quad(0x0004, 0x00c0, ra_rgb(COL_BAR), NULL, 0, q);
		for(k=0; k<RA_BSLOTS && !(bslot_ent[k]==e && bslot_state[k]==1); k++)
			;
		if(k<RA_BSLOTS)
			vdp1_quad(cmd_n++, 0x0002, 0x00c0 | (5<<3), 0, (bslot_vram + k*RA_BDG_BYTES)>>3, (6<<8) | 48, 0, w);
		else
			quad(0x0004, 0x00c0, RGB(6, 7, 14), NULL, 0, w);
	}
}


static void build(void)
{
	int v0[8] = {0, 0, fbw-1, 0, fbw-1, fbh-1, 0, fbh-1}, v1[8] = {0};
	int W, H;

	vdp1_quad(0, 0x0009, 0, 0, 0, 0, 0, v0);       // system clipping
	vdp1_quad(1, 0x000a, 0, 0, 0, 0, 0, v1);       // local coordinates 0,0
	// The carousel's floor stays: it drops a little as the box steps forward off it.
	cmd_n = car_floor(2, lerp(car_rect[4], BAND_Y, ease_out(stage*256/STAGE_FRAMES)));

	case_size(&front, &W, &H);
	if(LID()>0 || lid_target>0){
		draw_open();
	}else{
		int e = ease_out(stage*256/STAGE_FRAMES);
		draw_closed(lerp(car_rect[0], 160-W/2 + side_dx()*SV(side)/256 - bside_dx()*SV(bside)/256, e),
				lerp(car_rect[1], CASE_CY-H/2, e), lerp(car_rect[2], W, e), lerp(car_rect[3], H, e));
		if(rapanel_on && !zoom_hide)
			rapanel_quads();
	}

	vdp1_list_end(cmd_n);                  // VDP1 draws it from its next frame
}


// Rewrite the command list, at most once a frame, into the list VDP1 isn't drawing (vdp1.c).
static int built = -1;

static void update(void)
{
	if(!dirty || built==frame || !vdp1_list_free())
		return;
	build();
	built = frame;
	dirty = 0;
}


// No top bar: two lines on the floor band, as on the carousel. The name; then the details on the
// front and back, the manual's languages, or the disc's status.
static void draw_text(void)
{
	char buf[96], name[96];
	static const int mark_color[GSTAT_NUM] = {COL_TEXT, COL_PLAYING, COL_DONE};

	toast_off();
	hint_off();
	put_box(0, NAME_Y, fbw-1, fbh-1, COL_CLEAR);
	clean_name(bv_group, name, sizeof(name), NULL, NULL);
	int x = fbw/2 - text_width(name)/2;
	menu_draw_string((x<8)? 8 : x, NAME_Y, TEXT_COLOR, name, 8, fbw-9);

	if(pos==POS_FRONT || pos==POS_BACK){
		// players · year · genre (draw_info_row adds the flag, the players and the disc count)
		int year = list_year(bv_game);
		char *genre = list_genre(bv_game);
		buf[0] = 0;
		if(year)
			snprintf(buf, sizeof(buf), "%d", year);
		if(genre)
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%s", (year)? " · " : "", genre);
		draw_info_row(fbw/2, INFO_Y, 1, list_title(bv_game), 4, list_players(bv_game),
				(disc_num>1)? -disc_num : 0, buf);
	}else if(!ON_DISC(pos)){
		snprintf(buf, sizeof(buf), "A: Read the manual%c  %s", COL_ESC+COL_DIM,
				(m_langs==3)? "US · Japanese" : (m_langs&1)? "US" : "Japanese");
		menu_draw_string(fbw/2-text_width(buf)/2, INFO_Y, TEXT_COLOR, buf, 0, fbw-1);
	}else{
		int m = discs[pos-DISC0].index;
		GSTAT_REC *rec = list_rec(m, 0);
		int st = list_status(m);
		snprintf(buf, sizeof(buf), "%cDisc %d / %d · ", COL_ESC+COL_DIM, pos-DISC0+1, disc_num);
		snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%c%s%s%s%c%s", COL_ESC+mark_color[st],
				(st)? gstat_mark[st] : "", (st)? " " : "", gstat_name[st], COL_ESC+COL_FAV,   // (New's mark: a blank)
				(rec && rec->fav)? "  ◆" : "");
		if(rec && rec->plays)
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%c · Played %d time%s", COL_ESC+COL_DIM, rec->plays,
					(rec->plays==1)? "" : "s");
		char t[16];
		playtime_text((rec)? rec->minutes : 0, t, sizeof(t));     // (this disc's: it was started from it)
		if(t[0])
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%c · %s", COL_ESC+COL_DIM, t);
		menu_draw_string(fbw/2-text_width(buf)/2, INFO_Y, TEXT_COLOR, buf, 0, fbw-1);
	}
	if(panel_on)
		panel_draw();                      // a pop-up or toast may have covered part of it
	if(rapanel_on && !ra_popup)
		rapanel_draw();
}


/******************************************************************************/


// Call while waiting: loads, the video, and a frame of motion at each vblank.
static void tick(void)
{
	// At a new frame the motion and the next list first, then the uploads in what VDP1 leaves
	// idle: pumped first, a big one took the time the list needed, VDP1 drew the old one again,
	// and the case stuttered coming out (it loads its parts then; going back it loads nothing).
	if(frame_new()){
		step();
		update();
	}
	loader_step();
	video_tick(ld_what<0 && next_wanted()<0);      // the clip once the box's parts are in
	theme_tick();
	if(toast_tick())
		draw_text();
	update();
}


// Make or read again everything in VDP1 VRAM but the front: the generated parts now, the
// back, discs, spine and booklet through the loader.
static void box_regen(void)
{
	int i;

	gen_hub(&hub);
	gen_shadow(&shadow);
	gen_rshadow(&rshadow);
	gen_tray(&tray);
	gen_lid(&lidin);
	back_state = spine_state = book_state = pages_got = 0;
	for(i=0; i<disc_num; i++)
		discs[i].state = 0;
	for(i=0; i<RA_BSLOTS; i++){            // the Back panel's badges, read again
		bslot_ent[i] = -1;
		bslot_state[i] = 0;
	}
	vdp1_flush();
}


// image_zoom()'s hand-over: what's zoomed into (zoom_kind) out of the scene, or back in; returns
// once VDP1 shows it (it draws a list from its next frame, shown the frame after).
static void zoom_scene(int hide)
{
	u32 t = get_timer();

	zoom_hide = (hide)? zoom_kind : 0;
	while(!vdp1_list_free() && get_timer()-t < (u32)MS2TICK(60))
		;
	build();
	built = frame;
	dirty = 0;
	wait_vblank();
	wait_vblank();
	wait_vblank();
}


// Zoom into a picture (boxtool --zoom's images, shown by image_zoom() over the box, from rect,
// where it lies on screen; kind: 1 the shut case, 2 the highlighted disc), then carry on.
static void zoom_show(char *dir, int *rect, int kind)
{
	loader_wait();                         // the MCU and SDRAM to ourselves
	video_select(-1);
	while(video_busy())
		video_tick(0);
	zoom_kind = kind;
	if(image_zoom(dir, rect, zoom_scene)<0){
		toast_show("No zoomed picture of this (boxtool --zoom)", 2500);
	}else{
		// The display as the box view has it with no video (the video sets its own when it
		// starts). On hardware (2026-10-25) the text, the About panel and pop-ups stayed
		// invisible after a zoom until the video started, so everything that decides whether
		// the text layer shows is put back here.
		BGON   = 0x0001;                   // NBG0 only
		PRINA  = 0x0207;                   // NBG0 (the text) 7, over the sprites (6)
		PRISA  = 0x0006;
		SPCTL  = SPCLMD;
		CCCTL  = 0x0000;
		CCRNA  = 0x0000;
		CLOFEN = 0;
		CLOFSL = 0;
		WCTLA  = 0;
		draw_text();                       // (and the panel, if it's open)
	}
	video_wait(0);
	video_select(bv_game);
}


// Words onto lines of 16 px between x and rb, drawn in color when draw; the lines used.
static int ra_wrap(int x, int y, int rb, int color, char *s, int draw)
{
	char line[96];
	int n = 0, rows = 0;

	while(*s){
		char *e = s;
		int l;
		while(*e && *e!=' ')
			e++;
		l = e-s;
		if(l>(int)sizeof(line)-2)
			l = sizeof(line)-2;
		if(n && n+1+l<(int)sizeof(line)){
			line[n] = ' ';
			memcpy(line+n+1, s, l);
			line[n+1+l] = 0;
			if(text_width(line) > rb-x){
				line[n] = 0;
				if(draw)
					menu_draw_string(x, y+rows*16, color, line, 0, rb);
				rows += 1;
				n = 0;
			}else{
				n += 1+l;
			}
		}else if(n){
			if(draw)
				menu_draw_string(x, y+rows*16, color, line, 0, rb);
			rows += 1;
			n = 0;
		}
		if(n==0){
			memcpy(line, s, l);
			line[l] = 0;
			n = l;
		}
		s = e;
		while(*s==' ')
			s++;
	}
	if(n){
		if(draw)
			menu_draw_string(x, y+rows*16, color, line, 0, rb);
		rows += 1;
	}
	return rows;
}


// A on a row of the Back stop's panel: the achievement in a pop-up over the box, nearly the
// screen's width and as tall as its text (the badge at full size, the title, the description,
// the type and points, the unlock); B back. The box keeps moving underneath (tick()).
static void ra_details(void)
{
	RAENT *a = &ra[ra_list[ra_cur]];
	char buf[64], t[16];
	int x0 = 14, x1 = 305, tx = x0+72, rb = x1-10;
	int body = 8 + 16*ra_wrap(tx, 0, rb, 0, a->title, 0) + 2 + 16*ra_wrap(tx, 0, rb, 0, a->desc, 0) + 8 + 16 + 16 + 6;
	int h, y0, y;

	if(body < 12+48+10)
		body = 12+48+10;
	h = body + 24;
	y0 = CASE_CY - h/2;
	ra_popup_y0 = y0;
	ra_popup_y1 = y0+h;
	ra_popup = 1;                          // build(): its fill and the badge
	dirty = 1;
	put_box(x0, y0, x1, y0+h, COL_CLEAR);  // (the panel's words under it)
	put_rect(x0, y0, x1, y0+h, COL_ACCENT);
	y = y0+8;
	y += 16*ra_wrap(tx, y, rb, (COL_TEXT<<4)|COL_CLEAR, a->title, 1) + 2;
	y += 16*ra_wrap(tx, y, rb, (COL_DIM<<4)|COL_CLEAR, a->desc, 1) + 8;
	snprintf(buf, sizeof(buf), "%s%s" RA_CUP "%d points", ra_type_name[a->type], (a->type)? " \xc2\xb7 " : "", a->pts);
	menu_draw_string(tx, y, (COL_DIM<<4)|COL_CLEAR, buf, 0, rb);
	y += 16;
	playtime_text(a->min, t, sizeof(t));
	if(a->unlocked)
		snprintf(buf, sizeof(buf), "Unlocked%s%s", (t[0])? " at " : "", t);
	else
		strcpy(buf, "Locked");
	menu_draw_string(tx, y, ((a->unlocked)? COL_DONE : COL_DIM)<<4 | COL_CLEAR, buf, 0, rb);
	menu_draw_string(x0+12, y0+h-20, (COL_DIM<<4)|COL_CLEAR, "B  Back", 0, rb);
	while(1){
		u32 ctrl = conio_getc();
		if(ctrl && (BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)))
			break;
		tick();
	}
	sfx_play(SFX_BACK);
	ra_popup = 0;
	put_box(x0, y0, x1, y0+h, COL_CLEAR);
	dirty = 1;
	draw_text();                           // (the panel's words with it)
}


// X: zoom into what's in front: the back once the case has turned to it and stopped; the front
// (the case first moves back to the middle from beside the About panel: zoom_wait, then
// zoom_front()); the highlighted disc once it floats; the manual's cover once it floats.
static void zoom_in(void)
{
	char dir[GSTAT_KEY_MAX+32];
	int W, H;

	case_size(&front, &W, &H);
	if(closing || launching || book_open)
		return;
	if(pos==POS_BACK){
		if(SV(flip)<255 || flip.v>8 || flip.v<-8 || back_state!=1)
			return;
		int tw = H*back.w/back.h;
		int rect[4] = {160-tw/2 - bside_dx()*SV(bside)/256, CASE_CY-H/2, tw, H};
		snprintf(dir, sizeof(dir), "/SAROO/box/zoom/%s/back/", bv_group);
		zoom_show(dir, rect, 1);
	}else if(pos==POS_FRONT){
		if(LID()>0 || lid_target || SV(flip)>1 || stage<STAGE_FRAMES)
			return;
		zoom_wait = 1;                     // step() brings the case back; the main loop goes on
	}else if(!ON_DISC(pos)){
		// the manual: its cover (the reader's first page, from its own files), once it floats
		if(SV(book_rise)<250 || book_rise.v>8 || book_rise.v<-8 || book_state!=1)
			return;
		snprintf(dir, sizeof(dir), "/SAROO/box/manual/%s/%s/", bv_group, (m_langs&1)? "us" : "jp");
		zoom_show(dir, book_rect, 3);
	}else{
		DISC *d = &discs[pos-DISC0];
		if(d->state!=1 || SV(d->rise)<250 || d->focus<250)
			return;
		snprintf(dir, sizeof(dir), "/SAROO/box/zoom/%s/disc/", list_title(d->index));
		zoom_show(dir, focus_rect, 2);
	}
}


// The front, once it's back in the middle.
static void zoom_front(void)
{
	char dir[GSTAT_KEY_MAX+32];
	int W, H;

	case_size(&front, &W, &H);
	int rect[4] = {160-W/2, CASE_CY-H/2, W, H};
	snprintf(dir, sizeof(dir), "/SAROO/box/zoom/%s/front/", bv_group);
	zoom_show(dir, rect, 1);
}


// Settings (Z): a pop-up over the box, which keeps moving underneath (for the highlighted disc,
// else the game). A choice is carried out with the loader and the video quiet: the save goes
// through the MCU, and its text through GSTAT_FILE, where textures are staged (loader_wait()
// flushes the uploads).
static void settings_here(void)
{
	int m = ON_DISC(pos)? discs[pos-DISC0].index : bv_game;
	int opt = game_settings(m, tick);

	draw_text();
	if(opt<0)
		return;
	loader_wait();
	video_select(-1);
	while(video_busy())
		video_tick(0);
	if(settings_apply(m, opt)<0)
		toast_show("Could not save status.txt!", 2500);
	panel_setup();                     // (its read: the MCU is free)
	draw_text();
	video_wait(0);
	video_select(bv_game);
}


// The manual (2): another screen, then back to the box. (0 was Settings, a pop-up now; 1 the
// About page, on the Front stop's panel now.)
static void leave_for(int what)
{
	loader_wait();
	video_select(-1);
	while(video_busy())
		video_tick(0);
	screen_fade(1);
	carousel_reset();
	theme_backdrop();
	manual_show(bv_group, m_langs, front.addr, 1);   // at the spread the box showed opening
	car_box_lost();                    // (the carousel's neighbours' covers with it)
	panel_setup();
	box_regen();                       // the reader used all of VDP1 VRAM bar the front
	loader_finish(3000);               // ... and the booklet's cover first (next_wanted()). (Till
	                                   // 2026-10-26 the uploads stalled here, VDP1 being stopped:
	                                   // vdp1_pump() waited for CEF; one texture made it in, the
	                                   // rest popped in with the screen up. The cap is only a cap.)

	screen_fade(1);
	memset((void*)VDP2_VRAM, 0, 512*240);
	BGON = 0x0001;
	car_vdp1_on();
	u32 t = get_timer();                   // the box's list, before the screen comes back
	while(!vdp1_list_free() && get_timer()-t < (u32)MS2TICK(60))
		;
	build();
	built = frame;
	dirty = 0;
	draw_text();
	video_wait(0);
	video_select(bv_game);
	screen_fade(0);
}


// Open game `game`'s box (its carousel entry). Returns 0 when B goes back, or the error from a
// game that didn't start (<0). A started game doesn't return.
int box_view(int game)
{
	u32 free_off[16];
	int free_num, i, slot = 0, num = list_count();
	int head = list_group(game);


	bv_game = game;
	list_group_name(game, bv_group, sizeof(bv_group));
	square = 0;
	for(i=0; bv_group[i]; i++){
		if(strncmp(bv_group+i, "(Japan", 6)==0)
			square = 1;
	}

	// The carousel's neighbours spread out of sight; then the VRAM is ours, bar the front.
	int gen_front_now = 0;
	if(!car_box_begin(game, &front, free_off, &free_num, car_rect)){
		gen_front_now = 1;
		front.addr = free_off[slot++];
		front.w = (square)? 152 : 120;
		front.h = (square)? 152 : 184;
		gen_front(&front);
	}else if(front.w*10 >= front.h*9){
		square = 1;
	}
	back.addr = free_off[slot++];
	back.w = back.h = 0;
	back_state = 0;

	// Manuals: two small reads, with the MCU to ourselves.
	while(video_busy())
		video_tick(0);
	m_langs = manual_langs(bv_group, BOX_IMG_ADDR);
	memset(&side, 0, sizeof(side));
	panel_on = panel_top = 0;
	slide_t = book_open = open_t = zoom_wait = 0;
	ov.t = NULL;
	panel_setup();                         // the About panel's text, read now while the MCU is ours
	book.addr = free_off[slot++];
	book.w = book.h = 0;
	book_state = 0;
	memset(&book_rise, 0, sizeof(book_rise));
	// The Back stop's achievements (devdocs/14): read by the loader after the art
	ra_state = 0;
	ra_n = ra_count = ra_points = ra_unl = ra_earned = ra_tag = 0;
	ra_cur = ra_top = 0;
	ra_filter = ra_ln = 0;
	bdg_count = bdg_ver = 0;
	memset(&bside, 0, sizeof(bside));
	rapanel_on = ra_popup = 0;
	bslot_vram = 0;

	// The game's discs, in list order; the most recently played one is highlighted.
	disc_num = 0;
	pos = DISC0;
	u32 best = 0;
	for(i=0; i<num && disc_num<DISC_MAX; i++){
		if(list_group(i)!=head)
			continue;
		DISC *d = &discs[disc_num];
		memset(d, 0, sizeof(DISC));
		d->index = i;
		d->tex.addr = free_off[slot] + (disc_num&1)*DISC_BYTES;
		d->tex.w = d->tex.h = DISC_SIZE;
		if(disc_num&1)
			slot += 1;
		GSTAT_REC *rec = list_rec(i, 0);
		if(rec && rec->seq>best){
			best = rec->seq;
			pos = DISC0+disc_num;
		}
		disc_num += 1;
	}
	// Discs marked Completed are done with: it opens on the one after the last of them (Disc 2
	// once Disc 1 is), or, if the last disc is Completed, the last one that isn't; unless the one
	// last played is further on and not Completed.
	int done = -1, want, k;
	for(k=0; k<disc_num; k++){
		if(list_status(discs[k].index)==GSTAT_COMPLETED)
			done = k;
	}
	if(done>=0){
		want = done+1;
		if(want>=disc_num){
			for(want=disc_num-1; want>=0 && list_status(discs[want].index)==GSTAT_COMPLETED; want--)
				;
		}
		if(want>=0 && (want>pos-DISC0 || list_status(discs[pos-DISC0].index)==GSTAT_COMPLETED))
			pos = DISC0+want;
	}
	if(disc_num&1)
		slot += 1;
	hub.addr = free_off[slot];
	hub.w = hub.h = HUB_SIZE;
	gen_hub(&hub);
	shadow.addr = hub.addr + HUB_SIZE*HUB_SIZE*2;
	shadow.w = SHADOW_W;
	shadow.h = SHADOW_H;
	spine.addr = hub.addr + SPINE_OFF;
	spine.w = spine.h = 0;
	spine_state = 0;
	gen_shadow(&shadow);
	rshadow.addr = hub.addr + RSHADOW_OFF;
	rshadow.w = RSHADOW_W;
	rshadow.h = RSHADOW_H;
	gen_rshadow(&rshadow);
	tray.addr = free_off[slot+1];
	lidin.addr = free_off[slot+2];
	pages[0].addr = (slot+3<free_num)? free_off[slot+3] : 0;      // a slot to spare (most games)
	int used = slot+3 + (pages[0].addr? 1 : 0);
	bslot_vram = (used<free_num)? free_off[used] : 0;             // the Back panel's badges: one more,
	bslot_n = used;                                                // taken when the Back wants it
	bslot_claimed = 0;
	for(i=0; i<RA_BSLOTS; i++){
		bslot_ent[i] = -1;
		bslot_state[i] = 0;
	}
	car_box_used(used);                    // the carousel's neighbours keep the rest
	pages[1].addr = pages[0].addr + PAGE_PX*2;
	pages[0].w = pages[1].w = 0;
	pages_got = 0;
	tray.w = lidin.w = (square)? 144 : 112;
	tray.h = lidin.h = (square)? 144 : 176;
	gen_tray(&tray);
	gen_lid(&lidin);
	// The generated parts go into VRAM while the case comes out (the lid waits for them: they're
	// drawn from the moment it opens); not here, which held the screen still ~100 ms. Only a
	// made-up front is drawn at once.
	if(gen_front_now)
		vdp1_flush();
	gen_in = 0;
	built = -1;

	memset(&lid, 0, sizeof(lid));
	memset(&flip, 0, sizeof(flip));
	lid_target = flip_target = 0;
	lid_wait = 0;
	stage = 0;
	stage_dir = 1;
	closing = launching = launch_t = 0;
	glint_t = 0;
	rise_planned = lid_sounded = discs_up = 0;
	frame = 0;
	ld_what = -1;
	dirty = 1;
	draw_text();
	video_wait(0);
	video_select(bv_game);                 // (from the carousel it's playing on; the grid stopped its own)

	while(1){
		u32 ctrl = conio_getc();

		if(closing && stage==0){
			loader_wait();                 // the carousel's covers go into these slots next
			mcu_finish();                  // (a zoom may have left a read going; SELECT next)
			return 0;
		}
		if(launching && launch_t>=52){
			// The disc filled the screen: flash, and boot it.
			int m = discs[pos-DISC0].index;
			loader_wait();
			video_select(-1);
			while(video_busy())
				video_tick(0);
			screen_flash_out();
			int retv = launch_game(m);
			// Only back here if the game didn't start.
			return (retv<0)? retv : -1;
		}
		if(zoom_wait && SV(side)<=0 && side.v>-8 && side.v<8){
			zoom_wait = 0;                     // the panel comes back once it's out again
			zoom_front();
			continue;
		}
		if(book_open && open_t>=OPEN_FRAMES+OPEN_HOLD){
			book_open = open_t = 0;            // closed again when the reader hands back: set first,
			leave_for(2);                      // or its first frame showed the open stand-in spread
			dirty = 1;
			continue;
		}
		if(ctrl==0 || closing || launching || book_open || zoom_wait){
			tick();
			continue;
		}

		int last = POS_BACK, old = pos;
		if(BUTTON_DOWN(ctrl, PAD_LEFT) && pos>0){
			pos -= 1;
		}else if(BUTTON_DOWN(ctrl, PAD_RIGHT) && pos<last){
			pos += 1;
		}else if(rapanel_on && (BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C))){
			if(ra_ln){                         // the Back stop's panel: the achievement's details
				sfx_play(SFX_OPEN);
				ra_details();
			}
		}else if(rapanel_on && (BUTTON_DOWN(ctrl, PAD_LT) || BUTTON_DOWN(ctrl, PAD_RT))){
			// the filter, as the app's game screen pages: the rows again from the top
			ra_filter = (ra_filter + ((BUTTON_DOWN(ctrl, PAD_RT))? 1 : 5)) % 6;
			ra_build_list();
			ra_cur = ra_top = 0;
			sfx_play(SFX_SHELF);
			wait_vblank();                     // (the words redrawn while the beam is off them)
			rapanel_draw();
			dirty = 1;
		}else if(rapanel_on && (BUTTON_DOWN(ctrl, PAD_UP) || BUTTON_DOWN(ctrl, PAD_DOWN))){
			int c = ra_cur + ((BUTTON_DOWN(ctrl, PAD_UP))? -1 : 1), top = ra_top;
			if(c>ra_ln-1)
				c = ra_ln-1;
			if(c<0)
				c = 0;
			if(c!=ra_cur){
				ra_cur = c;
				if(ra_cur<ra_top)
					ra_top = ra_cur;
				if(ra_cur>=ra_top+RA_ROWS)
					ra_top = ra_cur-RA_ROWS+1;
				sfx_play(SFX_MOVE);
				if(ra_top!=top){               // the rows change: their words again, at a vblank; a
					wait_vblank();             // move within them only moves the bar, a quad
					rapanel_rows();
				}
				dirty = 1;
			}
		}else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)){
			if(pos==POS_FRONT || pos==last){
				pos = DISC0;           // open the case
			}else if(!ON_DISC(pos)){
				if(BUTTON_DOWN(ctrl, PAD_A) && LID()>=200){
					book_open = 1;         // the cover opens first (step()), then the reader
					open_t = 0;
				}
			}else if(discs[pos-DISC0].state){
				sfx_play(SFX_LAUNCH);
				launching = 1;
				launch_t = 0;
			}
		}else if(BUTTON_DOWN(ctrl, PAD_X)){
			zoom_in();
		}else if(BUTTON_DOWN(ctrl, PAD_Z)){
			sfx_play(SFX_OPEN);
			settings_here();
		}else if(panel_on && (BUTTON_DOWN(ctrl, PAD_UP) || BUTTON_DOWN(ctrl, PAD_DOWN) ||
				BUTTON_DOWN(ctrl, PAD_LT) || BUTTON_DOWN(ctrl, PAD_RT))){
			int top = panel_top, max_top = (panel_lines>PANEL_ROWS)? panel_lines-PANEL_ROWS : 0;
			top += (BUTTON_DOWN(ctrl, PAD_UP))? -1 : (BUTTON_DOWN(ctrl, PAD_DOWN))? 1 :
					(BUTTON_DOWN(ctrl, PAD_LT))? -(PANEL_ROWS-1) : PANEL_ROWS-1;
			if(top>max_top)
				top = max_top;
			if(top<0)
				top = 0;
			if(top!=panel_top){
				panel_top = top;
				panel_draw();
			}
		}else if(BUTTON_DOWN(ctrl, PAD_START)){
			controls_popup(BV_HELP, tick);
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_B)){
			sfx_play(SFX_BACK);
			closing = 1;
		}

		if(pos!=old){
			if(old>=POS_MANUAL && old<POS_BACK && pos>=POS_MANUAL && pos<POS_BACK)
				sfx_play(SFX_MOVE);
			draw_text();
		}
	}
}


/******************************************************************************/

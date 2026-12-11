/*
 * The main menu: where B in the game screens leads, and the way to the rest of the menu. A row
 * of tiles on the theme's backdrop, "Game" first, then "Achievements" and "Users", then the
 * others (the user's order, 2026-10-27); the
 * highlighted one big and framed in the accent colour, its name and a line about it below.
 * Left/Right move (the row slides to keep the highlight in the middle), A/C open, B goes back
 * to the games. VDP1 draws the band, the tiles and their icons (a few flat quads each); NBG0
 * the text.
 *
 * The menu starts in the game screens (main.c); "Boot Menu" is upstream's menu (CD player, game
 * discs, Load Binary, the serial shell, firmware updates), which B leaves for this one again.
 * "Video Player" is an app (app_api.h): /SAROO/APPS/video.bin, run by app_run(). "CD Player"
 * is the boot menu's System CD Player (main.c system_cdplayer()); B there comes back here. Its
 * tile's disc is drawn by VDP1 (draw_cd()), the others' art comes from files (spin_load()).
 */

#include "main.h"
#include "vdp2.h"
#include "app_api.h"
#include "profile.h"

/******************************************************************************/

#define TILE          72            // a tile's side; the highlighted one's
#define BIG           96
#define STEP          112           // between the tiles' centres
#define ROW_Y         100           // the row's centre line
#define BAND_T        38            // the band behind the row
#define BAND_B        162
#define TITLE_Y       8             // "Main Menu", centred at the top
#define NAME_Y        174
#define DESC_Y        192
#define VER_Y         220
#define ICON_X        8             // the user's round icon (profiles): top-left, on the title's
#define ICON_Y        (TITLE_Y-4)   // line, 24x24 (the 32x32 picture scaled by VDP1: 32 was big,
#define ICON_S        24            // 16 too small), the user's name beside it (draw_text())
#define ICON_CRAM     32            // its 16 colours: CRAM entries 32-47 (nothing else's)
#define RGB(r, g, b)  (0x8000 | ((b)<<10) | ((g)<<5) | (r))
#define TILE_RGB      RGB(4, 5, 11) // a tile: lighter than the band (the bar colour)
#define HOME_HELP     "\xc2\xab \xc2\xbb\tMove\nL / R\tFirst / last\nA / C\tOpen\nB\tGames"
#define ACH_ITEM      1             // items[]: Achievements (its line shows the user's figures)
#define RA_CUP        "\xee\x80\x80"   // U+E000, the points mark (font_latin; devdocs/14)
#define RA_SUM_ADDR   GSTAT_FILE_ADDR  // the user's unlock file, then ra/index.txt, read at entry
#define RA_SUM_MAX    0x30000          // ... the unlock file at most (the app's cap)
#define RA_GAMES_MAX  256
// The sound as the main menu opens (2026-10-27): a recording on the card, made by
// tools/hometool/homesound.py ('SSND', u16 version, u16 rate 44100 or 22050, u32 samples,
// 4 reserved; then 16-bit mono big-endian PCM). Read after ra_summary(), into what it used;
// sfx_lend() copies it into sound RAM. None on the card: no sound.
#define HOME_SOUND    "/SAROO/home/open.pcm"
#define SND_HDR       16
#define SND_MAX       26460         // samples: the launch sweep's room (sfx.c)

// The tiles' art, frames from /SAROO/home (tools/hometool): the Game tile's is Sega's 3D
// Control Pad turning while the tile is highlighted, the Video Player's a VHS tape, the Boot
// Menu's a ROM chip, the Users tile's the 6Player multitap, the Achievements tile's the Saturn
// logo's planet as a gold trophy. Without its file, a tile has its flat icon. The files are
// kept in SDRAM while the main menu runs (SPIN_ADDR: the video snap's and the reader's buffers,
// idle here), and share the palettes (each its own colours: from the first its header names).
// VDP1 VRAM holds each tile's first picture (what a tile shows at rest) and one slot for the
// highlighted tile's whole set, copied in when the highlight moves (spin_select(), then
// spin_start(): through vdp1_pump(), a few frames; till then the first picture; the tile left
// snaps to its first). So any number of tiles fits (2026-10-26: until then every file's set was
// in VRAM, full with three).
#define SPIN_NUM      6             // items[] 0 to 5 (4, the CD Player: draw_cd(), no file)
#define SPIN_ADDR     0x22100000    // the files, one after another (to SPIN_SDRAM_END)
#define SPIN_SDRAM_END 0x221e0800   // ... GLIST_GROUP_ADDR
#define SPIN_MAX      0x00050000    // a file at most (320 KB: the pad's is 306 KB)
#define SPIN_HDR      2080          // header and two palettes, then the frames
#define SPIN_VRAM     0x1000        // VDP1 VRAM: the first pictures, the turning slot, the icon ...
#define SPIN_END      0x7ff00       // ... to CD_GRD
#define SPIN_CRAM     ((volatile u32*)VDP2_CRAM + 512)   // palettes: sprite colour banks 0x200, 0x300
#define SPIN_TICKS    3             // frames a picture, if the file doesn't say (the pad: ~3.2 s a turn)
#define FLOAT_PX      3             // ... and it floats up and down this far, twice a loop

// The CD Player tile's disc: no file (VDP1 VRAM is full), VDP1 draws it: Gouraud quads round the
// label side, glossy black with two grey sheens turning with it, then the hub's ring, the hole
// the tile showing through; tilted toward the viewer. The same turn and float as the files'.
#define CD_ITEM       4             // items[] 4
#define CD_LOOP       192           // frames a turn (3.2 s)
#define CD_SECT       16            // quads round the shiny side (the hub: half as many)
#define CD_GRD        0x7ff00       // VDP1 VRAM: their Gouraud tables, a set for each list

extern u32 mcu_ver;

// An icon: quads on a 32x32 grid, each a flag (0: the icon's colour, 1: the tile's, a cut-out)
// then its four corners; 0xff ends it.
static const u8 icon_game[] = {                 // a joypad
	0,  3,10, 29,10, 29,21,  3,21,
	0,  3,21, 12,21, 10,27,  4,27,
	0, 20,21, 29,21, 28,27, 22,27,
	1,  6,14, 13,14, 13,17,  6,17,
	1,  8,12, 11,12, 11,19,  8,19,
	1, 20,13, 23,13, 23,16, 20,16,
	1, 24,16, 27,16, 27,19, 24,19,
	0xff
};
static const u8 icon_video[] = {                // a television with a play mark
	0,  3, 5, 29, 5, 29,24,  3,24,
	1,  6, 8, 26, 8, 26,21,  6,21,
	0, 13,10, 21,14, 21,15, 13,19,
	0, 13,25, 19,25, 22,28, 10,28,
	0xff
};
static const u8 icon_list[] = {                 // a menu: three lines
	0,  4, 6,  9, 6,  9,11,  4,11,
	0, 12, 7, 28, 7, 28,10, 12,10,
	0,  4,14,  9,14,  9,19,  4,19,
	0, 12,15, 28,15, 28,18, 12,18,
	0,  4,22,  9,22,  9,27,  4,27,
	0, 12,23, 28,23, 28,26, 12,26,
	0xff
};

static const u8 icon_user[] = {                 // a person: head and shoulders
	0, 12, 3, 20, 3, 20,12, 12,12,
	0, 10,15, 22,15, 27,28,  5,28,
	0xff
};
static const u8 icon_trophy[] = {               // a cup: the bowl, two handles, stem, base
	0,  8, 3, 24, 3, 21,16, 11,16,
	0,  3, 5,  8, 5,  8,13,  3,13,
	1,  4, 7,  7, 7,  7,11,  4,11,
	0, 24, 5, 29, 5, 29,13, 24,13,
	1, 25, 7, 28, 7, 28,11, 25,11,
	0, 14,16, 18,16, 18,23, 14,23,
	0,  9,23, 23,23, 23,28,  9,28,
	0xff
};

static const struct {
	char *name, *desc;
	const u8 *icon;
	int retv;
	char *app;                      // an app to run instead of returning (app_api.h)
}items[] = {
	{"Game",         "Play your games",                          icon_game,  HOME_GAMES, NULL},
	{"Achievements", "RetroAchievements, earned on the Saturn",  icon_trophy, 0, "/SAROO/APPS/achievements.bin"},
	{"Users",        "Who's playing: switch, add, admin settings", icon_user, 0, PROFILE_APP},
	{"Video Player", "Shows and films from /SAROO/video",        icon_video, 0, "/SAROO/APPS/video.bin"},
	{"CD Player",    "Audio CDs in the drive, saves, settings",  NULL,       HOME_CDPLAYER, NULL},  // draw_cd()
	{"Boot Menu",    "CD player, game discs, homebrew, updates", icon_list,  HOME_BOOT,  NULL},
};
#define ITEM_NUM      ((int)(sizeof(items)/sizeof(items[0])))

static int sel;                     // the highlighted item
static int pos;                     // where the row is, px: eases toward sel*STEP
static u32 icon_vram;               // the user's icon in VDP1 VRAM (spin_load()); 0 none
static int ra_points = -1;          // the user's achievements (ra_summary(); -1: no sets on the card)
static int ra_unlocked, ra_mastered;
static int snd_len, snd_half;       // the opening sound read (spin_load()): its samples, 0 none
static int grow[ITEM_NUM];          // each tile's side: eases toward BIG while highlighted
static int frame, last_vb, built;
static int cd_t, cd_set;            // where the disc is in its turn, frames; the Gouraud set written
static int cmd;
static char *const spin_path[SPIN_NUM] = {"/SAROO/home/game.spin", "/SAROO/home/achievements.spin",
	"/SAROO/home/users.spin", "/SAROO/home/video.spin", NULL, "/SAROO/home/boot.spin"};
static struct spin {
	int n, w, h;                    // the pictures (0: none, the flat icon), their size
	int t, ticks;                   // where it is in its loop, in frames; frames a picture
	u32 sdram, size;                // its pictures in SDRAM, their bytes
	u32 rest, pic;                  // VDP1 VRAM of its first picture; bytes a picture
	int mode, colr;                 // VDP1 colour mode (8 or 4 bits a pixel), its colour bank
}spin[SPIN_NUM];
static u32 turn_vram;               // the turning slot (0: no room; nothing turns)
static int turn_tile = -1;          // the tile whose set is in it (or on its way); -1 none
static int turn_loading = -1;       // ... still being copied in (vdp1_pump()); -1 done
static u32 turn_total;              // ... u16s of that copy
static int turn_wait = -1;          // the tile whose set goes in next (spin_start()); -1 none
static int turn_at;                 // ... from this frame on
static int spin_in(int i);

/******************************************************************************/


static u16 rgb555(u32 bgr)             // a theme colour (0x00BBGGRR)
{
	return 0x8000 | (((bgr>>19)&31)<<10) | (((bgr>>11)&31)<<5) | ((bgr>>3)&31);
}


static void quad(int *v, int pmod, u16 col)
{
	vdp1_quad(cmd++, 0x0004, 0x00c0 | pmod, col, 0, 0, 0, v);
}


static void rect(int x0, int y0, int x1, int y1, int pmod, u16 col)
{
	int v[8] = {x0, y0, x1, y0, x1, y1, x0, y1};

	quad(v, pmod, col);
}


// A point of the disc: angle a (256 a turn), r px from its centre cx, cy; tilted, so a circle's
// height is 23/32 of its width.
static __attribute__((noinline)) void cd_pt(int *v, int cx, int cy, int a, int r)
{
	v[0] = cx + ((r*isin(a+64))>>15);
	v[1] = cy + ((r*23*isin(a))>>20);
}


// The label's colour at angle d from the sheen's (two sheens, 128 apart): glossy black, a
// little lighter inside, the sheen grey (a touch of blue in both). Dimmed toward the tile's
// colour (as the files' palettes) when not highlighted. RGB555. (Until 2026-10-26 the shiny
// side: silver with rainbow streaks, which stood out beside the dark pad, tape and chip.)
static __attribute__((noinline)) u16 cd_col(int d, int outer, int dim)
{
	int w = isin(d+64), c = 0, k;

	w = (w*w)>>15;
	for(k=0; k<3; k++){
		int base = ((outer)? 2 : 4) + (k==2);
		int v = (base*(32767-w) + (10 + 2*(k==2))*w)>>15;
		if(dim)
			v = (v*18 + ((k==0)? 4 : (k==1)? 5 : 11)*14)/32;   // TILE_RGB
		c |= v<<(k*5);
	}
	return c;
}


// The CD Player tile's disc, centred at x cx on a tile s px wide, turning with cd_t.
static void draw_cd(int cx, int s, int on)
{
	int r = s*21/48, rin = r*11/32, rh = r*5/32, rot = cd_t*256/CD_LOOP, i, k;
	int cy = ROW_Y - ((isin(cd_t*512/CD_LOOP)*FLOAT_PX)>>15);
	u32 grd = CD_GRD + cd_set*CD_SECT*8;
	volatile u16 *gt = (volatile u16*)(VDP1_RAM + grd);
	int v[8];

	for(i=0; i<CD_SECT; i++){
		// A, D on the inner edge, B, C the outer; each corner's colour in its Gouraud table, on
		// a polygon of 16,16,16 (16: unchanged)
		for(k=0; k<4; k++){
			int a = (i + (k>>1))*(256/CD_SECT), out = k==1 || k==2;
			cd_pt(v+2*k, cx, cy, a, (out)? r : rin);
			gt[i*4+k] = cd_col(a-rot, out, !on);
		}
		vdp1_quad(cmd++, 0x0004, 0x00c0 | 4, RGB(16, 16, 16), 0, 0, (grd>>3)+i, v);
	}
	for(i=0; i<CD_SECT; i+=2){
		for(k=0; k<4; k++)
			cd_pt(v+2*k, cx, cy, (i + 2*(k>>1))*(256/CD_SECT), (k==1 || k==2)? rin : rh);
		quad(v, 0, (on)? RGB(9, 10, 13) : RGB(6, 7, 12));
	}
}


// Tile i, centred at x cx: its shadow, the frame if highlighted, the tile, the icon.
static void draw_tile(int i, int cx)
{
	int s = grow[i], x = cx - s/2, y = ROW_Y - s/2, u = s*5/8, k;
	u16 fill = TILE_RGB, fg = rgb555(theme_rgb((i==sel)? COL_TITLE : COL_DIM));
	const u8 *q;

	rect(x+4, y+5, x+s+3, y+s+4, 3, RGB(0, 0, 0));           // half see-through, on the band
	if(i==sel)
		rect(x-2, y-2, x+s+1, y+s+1, 0, rgb555(theme_rgb(COL_ACCENT)));
	rect(x, y, x+s-1, y+s-1, 0, fill);
	if(i==CD_ITEM){
		draw_cd(cx, s, i==sel);
		return;
	}
	struct spin *sp = &spin[i];
	if(i<SPIN_NUM && sp->n){
		// 8- or 4-bit, colour 0 see-through, no end codes; the dimmed palette when not highlighted
		// (the float follows the loop, so it settles as the picture goes back to its first).
		// The picture from the turning slot while this tile's set is in it (as far as the copy
		// has got), else its first.
		int w = sp->w*s/BIG, h = sp->h*s/BIG, v[8];
		int y = ROW_Y - h/2 - isin(sp->t*512/(sp->n*sp->ticks))*FLOAT_PX/32767;
		int p = sp->t/sp->ticks;
		u32 src = (i==turn_tile && p<spin_in(i))? turn_vram + p*sp->pic : sp->rest;
		v[0] = v[6] = cx - w/2;
		v[2] = v[4] = cx - w/2 + w - 1;
		v[1] = v[3] = y;
		v[5] = v[7] = y + h - 1;
		vdp1_quad(cmd++, 0x0002, 0x0080 | sp->mode, ((i==sel)? 0x0200 : 0x0300) | sp->colr,
		          src>>3, ((sp->w/8)<<8) | sp->h, 0, v);
		return;
	}
	for(q=items[i].icon; *q!=0xff; q+=9){
		int v[8];
		for(k=0; k<8; k+=2){
			v[k] = cx - u/2 + q[1+k]*u/32;
			v[k+1] = ROW_Y - u/2 + q[2+k]*u/32;
		}
		quad(v, 0, (q[0])? fill : fg);
	}
}


static void build(void)
{
	int v0[8] = {0, 0, fbw-1, 0, fbw-1, fbh-1, 0, fbh-1}, v1[8] = {0};
	int i;

	vdp1_quad(0, 0x0009, 0, 0, 0, 0, 0, v0);       // system clipping
	vdp1_quad(1, 0x000a, 0, 0, 0, 0, 0, v1);       // local coordinates 0,0
	cmd = 2;
	cd_set ^= 1;                                   // (VDP1 may be drawing with the other)
	// the band: solid (VDP1's half-transparency mixes with what VDP1 drew, not the backdrop)
	u16 acc = rgb555(theme_rgb(COL_ACCENT));
	rect(0, BAND_T, fbw-1, BAND_B, 0, rgb555(theme_rgb(COL_BAR)));
	rect(0, BAND_T, fbw-1, BAND_T, 0, acc);
	rect(0, BAND_B, fbw-1, BAND_B, 0, acc);
	for(i=0; i<=ITEM_NUM; i++){
		int k = (i<ITEM_NUM)? i : sel;             // the highlighted one last, on top
		int cx = fbw/2 + k*STEP - pos;
		if((i<ITEM_NUM && k==sel) || cx < -BIG || cx > fbw+BIG)
			continue;
		draw_tile(k, cx);
	}
	if(icon_vram){
		// the user's icon: a 16-colour sprite, pixel 0 see-through (the round cut and corners)
		int v[8] = {ICON_X, ICON_Y, ICON_X+ICON_S-1, ICON_Y, ICON_X+ICON_S-1, ICON_Y+ICON_S-1, ICON_X, ICON_Y+ICON_S-1};
		vdp1_quad(cmd++, 0x0002, 0x0080 | (0<<3), ICON_CRAM, icon_vram>>3, (4<<8) | 32, 0, v);
	}else if(profile_on()){
		// no picture read for the user (profile_icon() NULL), or no room: a dim square instead
		rect(ICON_X+3, ICON_Y+3, ICON_X+ICON_S-4, ICON_Y+ICON_S-4, 0, (profile_icon())? RGB(16, 8, 8) : RGB(8, 8, 12));
	}
	vdp1_list_end(cmd);
}


static void center(int y, int color, char *s)
{
	menu_draw_string(fbw/2 - text_width(s)/2, y, color, s, 0, fbw-1);
}


// The highlighted tile's name and line, cleared and drawn again. A move redraws only these, at
// the start of a frame (tick(), item_dirty), while the beam is above them: the full redraw
// cleared the whole 120 KB text layer first, longer than the vblank, and the top line
// flickered on every Left/Right (2026-10-27).
static int item_dirty;

static void draw_item(void)
{
	char buf[96];

	put_box(0, NAME_Y-1, fbw-1, DESC_Y+16, COL_CLEAR);
	center(NAME_Y, COL_TEXT<<4, items[sel].name);
	if(sel==ACH_ITEM && ra_points>=0){             // the Achievements tile's line: the user's own figures
		if(ra_unlocked==0)
			strcpy(buf, "No achievements earned yet");
		else
			snprintf(buf, sizeof(buf), RA_CUP "%c%d%c points \xc2\xb7 %c%d%c achievements \xc2\xb7 %c%d%c mastered",
			         COL_ESC+COL_TEXT, ra_points, COL_ESC+COL_DIM, COL_ESC+COL_TEXT, ra_unlocked, COL_ESC+COL_DIM,
			         COL_ESC+COL_TEXT, ra_mastered, COL_ESC+COL_DIM);
		center(DESC_Y, COL_DIM<<4, buf);
	}else{
		center(DESC_Y, COL_DIM<<4, items[sel].desc);
	}
}


static void draw_text(void)
{
	char buf[64];

	memset((void*)VDP2_VRAM, 0, 512*240);
	center(TITLE_Y, COL_TITLE<<4, "Main Menu");   // (a tab box top-left until 2026-10-26)
	if(profile_name()[0])                          // who's playing, by the icon
		menu_draw_string(ICON_X+ICON_S+6, TITLE_Y, COL_DIM<<4, profile_name(), 0, fbw/2-40);
	if(ra_unlocked>0){                             // the user's points top-right, the mark after them
		snprintf(buf, sizeof(buf), "%d" RA_CUP, ra_points);
		menu_draw_string(fbw-8-text_width(buf), TITLE_Y, COL_DIM<<4, buf, fbw/2, fbw-1);
	}
	draw_item();
	item_dirty = 0;
	snprintf(buf, sizeof(buf), "MCU %06x  \xc2\xb7  SS %06x  \xc2\xb7  FPGA %02x",
		mcu_ver&0xffffff, get_build_date()&0xffffff, SS_VER&0xff);
	center(VER_Y, COL_DIM<<4, buf);
}


static int ease(int v, int t)          // a third of the way to t, at least 1 px
{
	int d = (t-v)/3;

	return v + ((d)? d : (t>v) - (t<v));
}


// Tile i highlighted: every tile back to its first picture, and i's set into the turning slot
// two frames on (spin_start()). A copy still going for the tile left is dropped.
static void spin_select(int i)
{
	int k;

	for(k=0; k<SPIN_NUM; k++)
		spin[k].t = 0;
	vdp1_cancel();
	turn_tile = -1;
	turn_loading = -1;
	turn_wait = -1;
	if(!turn_vram || i>=SPIN_NUM || !spin[i].n)
		return;
	turn_wait = i;
	turn_at = frame + 2;
}


// Once a frame: the set spin_select() chose into the turning slot (through vdp1_pump(), in
// picture order: the tile turns as soon as its first pictures are in, the copy well ahead of the
// turn). Not at once: VDP1 draws a list the frame after it's built, so the frame after a move
// still showed the tile left from the slot, which the copy was already writing over: noise on
// it each step while Left/Right were held, plainest on the gold trophy with the pad's 8-bit
// pictures coming in (2026-10-27). Two frames on, the list VDP1 draws takes nothing from it.
static void spin_start(void)
{
	if(turn_wait<0 || frame-turn_at<0)
		return;
	turn_total = spin[turn_wait].size/2;
	vdp1_upload(turn_vram, (void*)spin[turn_wait].sdram, turn_total);
	turn_tile = turn_loading = turn_wait;
	turn_wait = -1;
}


// How many of tile i's pictures the turning slot holds: all, or the copy's progress.
static int spin_in(int i)
{
	if(i!=turn_tile)
		return 0;
	if(turn_loading<0)
		return spin[i].n;
	return (turn_total - vdp1_left())*2 / spin[i].pic;
}


// A line's fields at the tabs (ended in place): how many.
static int tabs(char *line, char **f, int n)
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


static int num(char *s)
{
	int v = 0;

	while(*s>='0' && *s<='9')
		v = v*10 + (*s++ - '0');
	return v;
}


static u32 fnv(char *s)
{
	u32 h = 2166136261u;

	while(*s)
		h = (h ^ (u8)*s++) * 16777619u;
	return h;
}


// The user's achievements for the corner and the Achievements tile's line (devdocs/14): the
// points and unlocks summed from the user's unlock file (<game>\t<id>\t<minutes>\t<points>: the
// module writes the points since 2026-10-27; a line without them counts 0 until the app has
// rewritten it), the games mastered from ra/index.txt's counts; a non-admin's hidden games
// skipped. Read into GSTAT_FILE's idle space while the GIF decoder is off (spin_load()).
static void ra_summary(void)
{
	char *buf = (char*)RA_SUM_ADDR, *idx = buf+RA_SUM_MAX, *line, *next, *f[5];
	u32 *gh = (u32*)(idx+0x10000);             // per game with a set: the name's hash ...
	u16 *gc = (u16*)(gh+RA_GAMES_MAX), *gu = gc+RA_GAMES_MAX;   // ... its count, the user's unlocks
	char path[64];
	int len, n = 0, i;

	ra_points = -1;
	ra_unlocked = ra_mastered = 0;
	len = read_file("/SAROO/ra/index.txt", 0, 0x10000-1, idx);
	if(len<=0)
		return;                                // no sets: nothing to show
	ra_points = 0;
	idx[len] = 0;
	for(line=idx; line && *line; line=next){
		next = strchr(line, '\n');
		if(next)
			*next++ = 0;
		if(line[0]=='#' || tabs(line, f, 5)<4 || n>=RA_GAMES_MAX)
			continue;
		gh[n] = fnv(f[0]);
		gc[n] = num(f[3]);
		gu[n++] = 0;
	}
	if(strcmp(profile_id(), "u0")==0)
		strcpy(path, "/SAROO/achievements.txt");
	else
		snprintf(path, sizeof(path), "%s/%s/achievements.txt", PROFILE_DIR, profile_id());
	len = read_file(path, 0, RA_SUM_MAX-1, buf);
	if(len<=0)
		return;
	buf[len] = 0;
	for(line=buf; line && *line; line=next){
		int nf;
		u32 h;
		next = strchr(line, '\n');
		if(next)
			*next++ = 0;
		nf = tabs(line, f, 5);
		if(line[0]=='#' || nf<2 || profile_hidden_folder(f[0]))
			continue;
		h = fnv(f[0]);
		ra_unlocked += 1;
		if(nf>=4)
			ra_points += num(f[3]);
		for(i=0; i<n; i++){
			if(gh[i]==h){
				gu[i] += 1;
				break;
			}
		}
	}
	for(i=0; i<n; i++)
		if(gc[i] && gu[i]>=gc[i])
			ra_mastered += 1;
}


// The tiles' pictures: each file read into SDRAM and kept, its palettes (from its first colour)
// into CRAM, its first picture into VDP1 VRAM; then the turning slot, the highlighted tile's
// set copied in now (VDP1 stopped); then the user's icon. The MCU's background GIF is off for
// the reads (card reads into SDRAM fail while it runs: select_game()), and on again after them,
// for the boot menu.
static void spin_load(void)
{
	u32 addr = SPIN_ADDR, vram = SPIN_VRAM, turn_max = 0;
	int len, i, k;

	mcu_finish();
	vdp1_flush();                              // (an upload the carousel left queued would land
	                                           // on the pictures, or the user's icon, later)
	SS_ARG = 0xffff;
	SS_CMD = SSCMD_LOADDISC;
	while(SS_CMD);
	for(k=0; k<SPIN_NUM; k++){
		struct spin *sp = &spin[k];
		u8 *h = (u8*)addr;
		u32 room = SPIN_SDRAM_END - addr;          // a file at most SPIN_MAX, or what's left (a
		if(room>SPIN_MAX)                          // file cut short fails the size check below)
			room = SPIN_MAX;
		sp->n = 0;
		sp->t = 0;
		if(!spin_path[k] || room<SPIN_HDR)
			continue;
		read_file_start(spin_path[k], 0, room, addr);
		while((len=read_file_poll())==-2)
			;
		u16 *p = (u16*)h;                      // (big-endian, as the Saturn)
		int four = p[8]==4;                    // 4 bits a pixel: a 16-colour bank from p[6]
		int n = p[3], w = p[4], ht = p[5], pic = (w*ht)>>four, size = n*pic;
		if(len<SPIN_HDR || *(u32*)h!=0x5353504e || (w&7) || w>BIG || ht>BIG ||
				SPIN_HDR+size>len || vram+pic>SPIN_END)   // 'SSPN'
			continue;
		u32 *s = (u32*)(h+32);
		int end = (four)? p[6]+16 : (p[6]<128)? 128 : 256;
		for(i=p[6]; i<end; i++){               // the palettes, as CRAM holds them: only the file's
			SPIN_CRAM[i] = s[i];               // own colours (to 255 until 2026-10-27, which needed
			SPIN_CRAM[256+i] = s[256+i];       // the files read in their colours' order)
		}
		volatile u32 *d = (volatile u32*)(VDP1_RAM + vram);
		for(i=0; i<pic/4; i++)                 // the first picture: the tile at rest
			d[i] = s[512+i];
		sp->n = n;
		sp->w = w;
		sp->h = ht;
		sp->ticks = (p[7])? p[7] : SPIN_TICKS;
		sp->sdram = addr + SPIN_HDR;
		sp->size = size;
		sp->rest = vram;
		sp->pic = pic;
		sp->mode = (four)? 0<<3 : 4<<3;
		sp->colr = (four)? p[6] : 0;
		vram += (pic+15)&~15;
		addr += (len+15)&~15;
		if((u32)size>turn_max)
			turn_max = size;
	}
	// The turning slot: the largest set fits it; the highlighted tile's copied in now
	turn_vram = 0;
	turn_tile = turn_loading = turn_wait = -1;
	if(turn_max && vram+turn_max<=SPIN_END){
		turn_vram = vram;
		vram += (turn_max+15)&~15;
		if(sel<SPIN_NUM && spin[sel].n){
			volatile u32 *d = (volatile u32*)(VDP1_RAM + turn_vram);
			u32 *s = (u32*)spin[sel].sdram;
			for(i=0; i<(int)spin[sel].size/4; i++)
				d[i] = s[i];
			turn_tile = sel;
			turn_loading = -1;
		}
	}
	// The user's round icon (profile.c: avatartool's .ico, 32x32 at 4 bits, 512 bytes), after
	// the pictures if there's room, its 16 colours into CRAM
	icon_vram = 0;
	u8 *ico = profile_icon();
	if(ico && vram+512<=SPIN_END){
		volatile u32 *d = (volatile u32*)(VDP1_RAM + vram);
		u32 *s = (u32*)(ico+40);
		for(i=0; i<512/4; i++)
			d[i] = s[i];
		for(i=0; i<16; i++){
			u32 c = (ico[8+i*2]<<8) | ico[9+i*2];
			((volatile u32*)VDP2_CRAM)[ICON_CRAM+i] = ((c&0x7c00)<<9) | ((c&0x03e0)<<6) | ((c&0x001f)<<3);
		}
		icon_vram = vram;
	}
	ra_summary();                              // the user's points (the GIF decoder still off)
	u8 *snd = (u8*)RA_SUM_ADDR;                // then the opening sound, over what it read
	u32 *sh = (u32*)snd;
	snd_len = 0;
	len = read_file(HOME_SOUND, 0, SND_HDR+SND_MAX*2, snd);
	if(len>SND_HDR && sh[0]==0x53534e44 && sh[2]<=SND_MAX && SND_HDR+sh[2]*2<=(u32)len){
		snd_len = sh[2];                       // ('SSND'; big-endian, as the Saturn)
		snd_half = (snd[6]<<8 | snd[7])==22050;
	}
	SS_ARG = SELECT_EXIT;
	SS_CMD = SSCMD_SELECT;                     // (never cleared by the MCU: don't wait on it)
}


// A tile's pictures go round while it's highlighted (not past the `in` pictures the slot
// holds so far: it waits there for the copy); otherwise back to the first the shorter way, a
// picture a frame (the pad turns back to face you).
static void spin_step(struct spin *sp, int on, int in)
{
	int n = sp->n*sp->ticks, t = sp->ticks;

	if(on){
		int next = (sp->t+1) % n;
		if(next/t < in)
			sp->t = next;
	}else if(sp->t<t || sp->t>n-t)
		sp->t = 0;
	else
		sp->t += (sp->t*2<n)? -t : t;
}


// Once a frame (at vblank): the row's slide and the tiles' sizes; the list, into the one VDP1
// isn't drawing.
static void tick(void)
{
	int vb = TVSTAT&VBLANK, i;

	vdp1_pump();                               // (the highlighted tile's set on its way in)
	if(turn_loading>=0 && !vdp1_busy())
		turn_loading = -1;
	if(vb && !last_vb){
		frame += 1;
		spin_start();
		pos = ease(pos, sel*STEP);
		for(i=0; i<ITEM_NUM; i++)
			grow[i] = ease(grow[i], (i==sel)? BIG : TILE);
		for(i=0; i<SPIN_NUM; i++)
			if(spin[i].n)
				spin_step(&spin[i], i==sel && i==turn_tile, spin_in(i));
		// the disc turns while highlighted; otherwise back to the start the shorter way, as the
		// files' pictures
		if(sel==CD_ITEM)
			cd_t = (cd_t+1) % CD_LOOP;
		else if(cd_t<4 || cd_t>CD_LOOP-4)
			cd_t = 0;
		else
			cd_t += (cd_t*2<CD_LOOP)? -4 : 4;
		if(item_dirty){                        // a move: the tile's two lines, the beam above them
			item_dirty = 0;
			draw_item();
		}
	}
	last_vb = vb;
	if(built!=frame && vdp1_list_free()){
		build();
		built = frame;
	}
}


// The tile highlighted when the main menu next opens (back from an app: its own).
void home_select(int item)
{
	if(item>=0 && item<ITEM_NUM)
		sel = item;
}


// Run an app: read it into work RAM at APP_LOAD_ADDR and call it with the menu's services
// (app_api.h). It doesn't come back: it ends with app_exit(), which starts the menu again on
// tile `item`. Returns <0 if the file can't be read (the screen as it was). The file goes
// through read_file()'s bounce buffer: at most ~220 KB.
int app_run(char *path, int item)
{
	int len, tries;

	// (The MCU's background GIF, on again since spin_load(), makes its card reads into SDRAM
	// fail: stopped first, and the read tried again on an error. 2026-10-26.)
	mcu_finish();
	SS_ARG = 0xffff;
	SS_CMD = SSCMD_LOADDISC;
	while(SS_CMD);
	for(tries=0; tries<3; tries++){
		len = read_file(path, 0, 0, (void*)APP_LOAD_ADDR);
		if(len>0 || len==-4 || len==-5)
			break;
	}
	if(len<=0)
		return -1;
	((RETURN_REC*)RETURN_ADDR)->category = item;
	screen_fade(1);
	carousel_reset();
	memset((void*)VDP2_VRAM, 0, 512*240);
	*(volatile u8*)0xfffffe92 = 0x10;          // the cache purged: new code where old may be cached
	*(volatile u8*)0xfffffe92 = 0x01;
	((void (*)(const APP_API*))APP_LOAD_ADDR)((const APP_API*)APP_API_SLOT);
	app_exit();
	return 0;
}


// Run the main menu. Returns what was chosen: HOME_GAMES (Game, or B), HOME_BOOT, HOME_CDPLAYER
// (its tile in RETURN_REC.category). The screen is
// dark and the sprite layer off when it returns.
int home_run(void)
{
	u32 ctrl;
	int i;

	screen_fade(1);
	carousel_reset();
	spin_load();
	theme_backdrop();
	sfx_init();
	int opening = snd_len && sfx_lend((u16*)(RA_SUM_ADDR+SND_HDR), snd_len, snd_half);
	car_vdp1_on();
	PRINA = 0x0707;
	BGON = 0x0001;
	for(i=0; i<ITEM_NUM; i++)
		grow[i] = (i==sel)? BIG : TILE;
	pos = sel*STEP;
	draw_text();
	last_vb = TVSTAT&VBLANK;
	built = frame-1;
	for(i=frame+2; frame<i; )
		tick();                            // the list in, before it fades in
	if(opening)
		sfx_play(SFX_HOME);
	screen_fade(0);

	while(1){
		ctrl = conio_getc();
		if(ctrl==0){
			tick();
			if(toast_tick())
				draw_text();                   // the toast covered the version line
			continue;
		}
		if(BUTTON_DOWN(ctrl, PAD_START)){
			controls_popup(HOME_HELP, tick);
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_LEFT) && sel>0){
			sel -= 1;
			spin_select(sel);
			sfx_play(SFX_MOVE);
			item_dirty = 1;
		}else if(BUTTON_DOWN(ctrl, PAD_RIGHT) && sel<ITEM_NUM-1){
			sel += 1;
			spin_select(sel);
			sfx_play(SFX_MOVE);
			item_dirty = 1;
		}else if((BUTTON_DOWN(ctrl, PAD_LT) && sel>0) || (BUTTON_DOWN(ctrl, PAD_RT) && sel<ITEM_NUM-1)){
			sel = (BUTTON_DOWN(ctrl, PAD_LT))? 0 : ITEM_NUM-1;   // the first or the last tile
			spin_select(sel);
			sfx_play(SFX_MOVE);
			item_dirty = 1;
		}else if((BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)) && items[sel].app){
			char msg[64];
			sfx_play(SFX_OK);
			app_run(items[sel].app, sel);          // returns only if it isn't on the card
			snprintf(msg, sizeof(msg), "Not on the card: %s", items[sel].app);
			toast_show(msg, 3000);
		}else if((BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)) && items[sel].retv==HOME_BOOT &&
				profile_on() && !profile_admin() && !profile_limited()){
			toast_show("The Boot Menu is for admins", 2500);    // (its list shows every game)
		}else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C) || BUTTON_DOWN(ctrl, PAD_B)){
			int back = BUTTON_DOWN(ctrl, PAD_B);
			sfx_play((back)? SFX_BACK : SFX_OK);
			((RETURN_REC*)RETURN_ADDR)->category = sel;   // the CD player comes back to it

			screen_fade(1);
			carousel_reset();
			memset((void*)VDP2_VRAM, 0, 512*240);
			return (back)? HOME_GAMES : items[sel].retv;
		}
	}
}

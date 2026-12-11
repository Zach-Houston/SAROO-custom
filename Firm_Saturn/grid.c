/*
 * The grid view (Y in the carousel; first when there are no recent games or favorites): every
 * game as a small box, four to a row on the left, and the highlighted one's details and video
 * snap in a panel on the right. A opens its box (the box view, starting from its cell), C plays
 * it, Z its Settings, L/R the page (All Games, New, Playing, Completed, Favorites, Multiplayer),
 * X the Sort & Filter pop-up (the sort; Genre, Language and Players on top of the page), Y or B
 * back to the carousel. The page, sort and filters are kept across a game (GRID_MEM). It slides in from the right as the carousel slides out to the
 * left (car_draw() draws the carousel into the grid's VDP1 list meanwhile), and back.
 *
 * The boxes come from /SAROO/box/thumbs.bin (tools/boxtool --thumbs: each game's front at 32x50,
 * or 40x40 for a square case, behind an index sorted by the FNV-1a hash of the game's name),
 * read whole into SDRAM once. Those in sight are copied into a cache in VDP1 VRAM: two of the
 * carousel's cover slots (car_grid_vram()); a third holds the video's two frames, which the
 * player copies there (video_to_sprite()) and the grid draws as an 8-bit sprite.
 *
 * Until the video plays (it waits 1.5 s, then loads), the panel shows a gameplay screenshot:
 * /SAROO/box/shot/<game>.img (boxtool --shots: 128x96, 8-bit), read in the background as soon as
 * the highlight rests, its palette put in CRAM 512.. and its pixels in the first cover slot,
 * after that slot's boxes.
 *
 * A multi-disc game is one box: its first disc stands for it in the list; its status (for the
 * filters and the panel) is the status of the disc played last, and it's a favorite if any
 * of its discs is.
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

#define COLS          4
#define CELL_W        41
#define CELL_H        54
#define GRID_X        3
#define GRID_Y        24
#define ROWS_SHOWN    4             // rows on screen: 4 x 54 from y 24
#define PANEL_X       174           // the info panel ...
#define PANEL_R       313
#define PANEL_T       24
#define PANEL_B       235
#define VID_X         180           // ... its video: the clip's 160x120 shrunk to 128x96
#define VID_Y         29
#define VID_W         128
#define VID_H         96
#define TEXT_X        180           // ... and its text: up to TEXT_LINES lines LINE_H apart, the
#define TEXT_Y        129           // ... last ending on row 234, above the frame (PANEL_B)
#define TEXT_LINES    7
#define LINE_H        15
#define GENRE_READ    384           // bytes of the About entry read for its genres (its facts)
#define THUMB_BYTES   0xd00         // a box in VDP1 VRAM: up to 40x40 or 32x50, RGB555
#define THUMB_SLOT    11            // ... 11 to a cover slot (the first one's rest: the shot),
#define THUMB_NUM     22            // ... two slots (20 in sight at most)
#define SHOT_W        128           // the gameplay shot: 8-bit, as big as the video box
#define SHOT_H        96
#define SHOT_CRAM     ((volatile u32*)VDP2_CRAM + 512)    // its palette (sprite colour bank 0x200)
#define SLIDE_FRAMES  16
#define LEAVE_FRAMES  12            // into the box view: a zoom into the highlighted cover
#define LEAVE_H       150           // ... which ends this tall, in the middle of the screen
#define LEAVE_PUSH    7             // ... while the rest moves this many times as far: off the screen
#define PAGE_NUM      6             // L/R: All Games, New, Playing, Completed, Favorites, Multiplayer
#define PAGE_FAV      4
#define PAGE_MULTI    5
#define SORT_NUM      7             // X: none (the card's order), name, rating, recent, most played, year, players
#define GENRE_MAX     24            // the Genre filter: genres with GENRE_MIN games or more
#define GENRE_MIN     3
#define KEY_NONE      0xffffffff    // a sort key with no value (no rating, never played...): last
#define GRID_KEYS     ((u32*)GSTAT_FILE_ADDR)   // sort keys, one per game: scratch while sorting
                                                // (no file read or texture staged meanwhile)
#define RGB(r, g, b)  (0x8000 | ((b)<<10) | ((g)<<5) | (r))
#define GRID_HELP     "D-pad\tMove\nA\tOpen the box\nC\tPlay\nX\tSort & Filter\nZ\tSettings\n" \
                      "L / R\tPage\nY / B\tCarousel"

typedef struct {
	int game;           // -1: none
	u32 addr;           // VDP1 VRAM
	int w, h;
	int stamp;          // last used (for reuse: the oldest goes)
	int ready;          // copied in
}THUMB;

static u16 *items = (u16*)GLIST_VIS_ADDR;   // the games shown, in order: each one's first disc
static int item_num;
static int page, sort, genre, lang, players;   // L/R's page; X's sort and filters (0: none, any)
static char *genres[GENRE_MAX];             // the Genre filter's values (gameinfo.txt's shared strings)
static int genre_num;
static char *const page_name[PAGE_NUM] = {"All Games", "New", "Playing", "Completed", "Favorites",
                                          "Multiplayer"};
static char *const sort_name[SORT_NUM] = {"None", "Name A-Z", "Rating", "Recently Played",
                                          "Most Played", "Release Year", "Players"};
static char *const sort_short[SORT_NUM] = {"", "A-Z", "Rating", "Recent", "Most played", "Year",
                                           "Players"};
static char *const lang_name[3] = {"Any", "English", "Japanese"};
static char *const players_name[4] = {"Any", "1 player", "2+ players", "3+ players"};
static char *const players_short[4] = {"", "1P", "2P+", "3P+"};

// The page, sort and filters, and the game highlighted, kept in the cartridge's SDRAM: the
// grid comes back to them after a game (A+B+C+Start or Reset). Checked by its magic word.
typedef struct {
	u32 magic;
	u8 page, sort, genre, lang, players, pad;
	short game;                              // the highlighted game (its first disc), -1 none
}GRID_MEM;
#define GRID_MEM_MAGIC 0x47524d31            // "GRM1"
static GRID_MEM *gmem = (GRID_MEM*)GRID_MEM_ADDR;
static int sel, top;                // the highlighted game; the first row in view
static int open_req = -1;           // grid_open(): the game whose box to open on entry (-1 none)
static int scroll;                  // px the grid is scrolled: eases toward top*CELL_H
static u8 *pack = (u8*)THUMB_PACK_ADDR;
static int pack_num = -1;           // games in thumbs.bin; -1 not read yet
static THUMB thumbs[THUMB_NUM];
static int stamp;
static u32 vid_vram;                // the video's two frames
static u32 shot_vram;               // the gameplay shot's pixels
static int shot_game = -1;          // the game whose shot is at SHOT_ADDR (-1 none); shot_ok: usable
static int shot_ok;
static int shot_req = -1;           // the game whose shot is being read, -1 none
static int gen_req = -1;            // the game whose About entry is being read for its genres, -1 none
static int gen_game = -1;           // the game whose genres are in gen_text ("": none there)
static char gen_text[64];
static int popup_up;                // a pop-up is over the grid: the panel isn't drawn meanwhile
static int shot_up = -1;            // the game whose shot is in VDP1 VRAM, ready once shot_ready
static int shot_ready;
static int sel_frame;               // the frame the highlight moved
static int slide = -1, slide_dir;   // sliding: frames in (-1 none); +1 the grid comes in, -1 goes
static int leave = -1, leave_e;     // leaving for the box view: frames in (-1 none); eased 0..256
static int leave_dir;               // ... +1 into the box view, -1 back out of it
static int za_x, za_y, za_sel;      // ... the anchor of what's being drawn: its middle; the box?
static int lz_bx, lz_by, lz_end;    // ... the zoom: about the box's middle, to lz_end/256 times
static VDP1_TEX lz_front;           // ... the box's full-size front (w 0: none), drawn instead
static int lz_game = -1;            // ... the game it's of: drawn for it while it's highlighted
static int leave_rect[4];           // ... where the box ends (the box view starts there)
static int frame, built = -1;
static int cmd;
static int sel_rect[4];             // where the highlighted box is drawn (the box view starts there)
static const int mark_color[GSTAT_NUM] = {COL_TEXT, COL_PLAYING, COL_DONE};

/******************************************************************************/
// The games


// Game `head`'s launches (all its discs), and when one of them was last played (the launch
// order: 0 never).
static void game_plays(int head, int *plays, u32 *seq)
{
	int i, num = (list_discs(head)==1)? head+1 : list_count();

	*plays = 0;
	*seq = 0;
	for(i=head; i<num; i++){
		GSTAT_REC *r = list_rec(i, 0);
		if(list_group(i)==head && r){
			*plays += r->plays;
			if(r->seq>*seq)
				*seq = r->seq;
		}
	}
}


// Is the game in a language (1 English, 2 Japanese)? By the folder name's flags: a language
// list, a fan translation, else its region (USA and Europe: English).
static int game_lang(int game, int want)
{
	u8 f[8];
	int n = game_flags(list_name(game), f, 8), i;

	for(i=0; i<n; i++){
		if((want==1 && (f[i]==FLAG_US || f[i]==FLAG_UK)) || (want==2 && f[i]==FLAG_JP))
			return 1;
	}
	return 0;
}


// The name a game sorts by: the one shown, without a leading "The ".
static char *sort_title(int game)
{
	char *s = list_title(game);

	if((s[0]|0x20)=='t' && (s[1]|0x20)=='h' && (s[2]|0x20)=='e' && s[3]==' ')
		s += 4;
	return s;
}


static int name_cmp(int a, int b)
{
	char *s = sort_title(a), *t = sort_title(b);
	int c, d;

	do{
		c = *s++;
		d = *t++;
		if(c>='a' && c<='z')
			c -= 32;
		if(d>='a' && d<='z')
			d -= 32;
	}while(c && c==d);
	return c-d;
}


// A game's place in the sort: smaller first, the name deciding between equal keys.
static u32 sort_key(int game)
{
	int plays, v;
	u32 seq;

	switch(sort){
	case 0:                                    // the card's order
		return game;
	case 1:                                    // the names alone
		return 0;
	case 2:                                    // best rated first
		v = list_rating(game);
		return (v)? 255-v : KEY_NONE;
	case 3:                                    // last played first
		game_plays(game, &plays, &seq);
		return (seq)? ~seq : KEY_NONE;
	case 4:                                    // most launches first, then the last played
		game_plays(game, &plays, &seq);
		if(plays>0xffff)
			plays = 0xffff;
		return (plays)? ((u32)(0xffff-plays)<<16) | (0xffff-(seq&0xffff)) : KEY_NONE;
	case 5:                                    // oldest first
		v = list_year(game);
		return (v)? (u32)v : KEY_NONE;
	default:                                   // most players first
		v = list_players(game);
		return (v)? 255-v : KEY_NONE;
	}
}


// The games on the page that pass the filters, in the sort's order. The keys are worked out once
// (a multi-disc game's plays look at all its discs); a Shell sort then orders them.
static void build_items(void)
{
	u32 *key = GRID_KEYS, k;
	int i, j, gap, num = list_count();

	item_num = 0;
	for(i=0; i<num; i++){
		if(list_group(i)!=i)
			continue;
		int pl = list_players(i);
		if((page>=1 && page<=3 && list_status(list_rep(i))!=page-1) ||
				(page==PAGE_FAV && !list_fav(i)) || (page==PAGE_MULTI && pl<2) ||
				(genre && list_genre(i)!=genres[genre-1]) || (lang && !game_lang(i, lang)) ||
				(players==1 && pl!=1) || (players>1 && pl<players))
			continue;
		items[item_num++] = i;
	}
	if(sort==0)
		return;
	for(i=0; i<item_num; i++)
		key[i] = sort_key(items[i]);
	for(gap=item_num/2; gap>0; gap/=2){
		for(i=gap; i<item_num; i++){
			u16 g = items[i];
			k = key[i];
			for(j=i; j>=gap && (key[j-gap]>k || (key[j-gap]==k && name_cmp(items[j-gap], g)>0)); j-=gap){
				key[j] = key[j-gap];
				items[j] = items[j-gap];
			}
			key[j] = k;
			items[j] = g;
		}
	}
}


// The Genre filter's values: the genres of GENRE_MIN games or more, the biggest first.
static void build_genres(void)
{
	char *g[GENRE_MAX*2];
	int n[GENRE_MAX*2], m[GENRE_MAX], cnt = 0, i, j, num = list_count();

	for(i=0; i<num; i++){
		char *s = list_genre(i);
		if(list_group(i)!=i || s==NULL)
			continue;
		for(j=0; j<cnt && g[j]!=s; j++)
			;
		if(j==cnt){
			if(cnt==GENRE_MAX*2)
				continue;
			g[cnt] = s;
			n[cnt++] = 0;
		}
		n[j] += 1;
	}
	genre_num = 0;
	for(i=0; i<cnt && genre_num<GENRE_MAX; i++){
		if(n[i]<GENRE_MIN)
			continue;
		for(j=genre_num; j>0 && m[j-1]<n[i]; j--){   // (m[]: genres[]'s counts)
			genres[j] = genres[j-1];
			m[j] = m[j-1];
		}
		genres[j] = g[i];
		m[j] = n[i];
		genre_num += 1;
	}
}


static void mem_save(void)
{
	gmem->magic = GRID_MEM_MAGIC;
	gmem->page = page;
	gmem->sort = sort;
	gmem->genre = genre;
	gmem->lang = lang;
	gmem->players = players;
	gmem->game = (item_num && sel<item_num)? items[sel] : -1;
}


/******************************************************************************/
// The boxes


static u32 be32(u8 *p)
{
	return (p[0]<<24) | (p[1]<<16) | (p[2]<<8) | p[3];
}


static void pack_load(void)
{
	int len = read_file("/SAROO/box/thumbs.bin", 0, THUMB_PACK_MAX, pack);

	pack_num = 0;
	if(len>=16 && pack[0]=='S' && pack[1]=='T' && pack[2]=='H' && pack[3]=='M' && 16+((pack[6]<<8)|pack[7])*8<=len)
		pack_num = (pack[6]<<8) | pack[7];
}


// The game's box in the pack (u16 width, height, then the pixels), NULL if it has none.
static u8 *pack_find(int game)
{
	char name[GSTAT_KEY_MAX];
	u8 *p;
	u32 h = 0x811c9dc5;
	int lo = 0, hi = pack_num-1;

	list_group_name(game, name, sizeof(name));
	for(p=(u8*)name; *p; p++)
		h = (h ^ *p) * 0x01000193;
	while(lo<=hi){
		int m = (lo+hi)/2;
		u32 k = be32(pack+16+m*8);
		if(k==h)
			return pack + be32(pack+20+m*8);
		if(k<h)
			lo = m+1;
		else
			hi = m-1;
	}
	return NULL;
}


// The game's box in VDP1 VRAM: cached, or copied in now from the pack (drawn once it's in).
// NULL if it has none.
static THUMB *thumb_of(int game)
{
	int i, old = 0;

	for(i=0; i<THUMB_NUM; i++){
		if(thumbs[i].game==game){
			thumbs[i].stamp = ++stamp;
			return &thumbs[i];
		}
		if(thumbs[i].stamp<thumbs[old].stamp)
			old = i;
	}
	u8 *e = (pack_num>0)? pack_find(game) : NULL;
	if(e==NULL)
		return NULL;
	THUMB *t = &thumbs[old];
	t->w = (e[0]<<8) | e[1];
	t->h = (e[2]<<8) | e[3];
	if((t->w&7) || t->w*t->h*2>THUMB_BYTES)
		return NULL;
	t->game = game;
	t->stamp = ++stamp;
	t->ready = 0;
	vdp1_upload(t->addr, e+4, t->w*t->h);
	return t;
}


static void thumbs_reset(u32 *off)
{
	int i;

	for(i=0; i<THUMB_NUM; i++){
		thumbs[i].game = -1;
		thumbs[i].stamp = 0;
		thumbs[i].addr = off[i/THUMB_SLOT] + (i%THUMB_SLOT)*THUMB_BYTES;
	}
}


/******************************************************************************/
// Drawing


static u16 rgb555(u32 bgr)             // a theme colour (0x00BBGGRR)
{
	return 0x8000 | (((bgr>>19)&31)<<10) | (((bgr>>11)&31)<<5) | ((bgr>>3)&31);
}


// Leaving: the zoom, applied to n vertices of what's anchored at (za_x, za_y). The box's middle
// (lz_bx, lz_by) moves to the middle of the screen, and everything grows z times; the box sits
// at its anchor, while anything else's anchor goes LEAVE_PUSH times as far from it by the end,
// so the other boxes and the panel are off the screen when the box view takes over.
static void zoom_pts(int *v, int n)
{
	int z = 256 + (lz_end-256)*leave_e/256;
	int zp = (za_sel)? z : 256 + (LEAVE_PUSH-1)*leave_e;
	int tx = lz_bx + (fbw/2 - lz_bx)*leave_e/256, ty = lz_by + (fbh/2 - lz_by)*leave_e/256;
	int ax = tx + (za_x-lz_bx)*zp/256, ay = ty + (za_y-lz_by)*zp/256;
	int i;

	for(i=0; i<n; i++){
		v[i*2]   = ax + (v[i*2]  -za_x)*z/256;
		v[i*2+1] = ay + (v[i*2+1]-za_y)*z/256;
	}
}


static void rect(int x0, int y0, int x1, int y1, int pmod, u16 col)
{
	int v[8] = {x0, y0, x1, y0, x1, y1, x0, y1};

	if(leave_e){
		zoom_pts(v, 4);
		// a plain rectangle: cut to the screen (grown, the panel's would cost VDP1 more than a
		// frame drawing what isn't seen)
		int i;
		for(i=0; i<4; i++){
			v[i*2]   = (v[i*2]<-1)? -1 : (v[i*2]>fbw)? fbw : v[i*2];
			v[i*2+1] = (v[i*2+1]<-1)? -1 : (v[i*2+1]>fbh)? fbh : v[i*2+1];
		}
	}
	vdp1_quad(cmd++, 0x0004, 0x00c0 | pmod, col, 0, 0, 0, v);
}


// One box: game, in cell i, xoff px across; the highlighted one bigger and lifted, framed.
static void draw_box(int i, int xoff)
{
	int game = items[i], hi = (i==sel);
	int x = xoff + GRID_X + (i%COLS)*CELL_W, y = GRID_Y + (i/COLS)*CELL_H - scroll;
	THUMB *t = thumb_of(game);
	int w = (t)? t->w : 32, h = (t)? t->h : 50;

	if(hi){
		int gw = w*112/100, gh = h*112/100;
		x += (CELL_W-gw)/2;
		y += CELL_H-4-gh-3;
		w = gw;
		h = gh;
		sel_rect[0] = x;  sel_rect[1] = y;  sel_rect[2] = w;  sel_rect[3] = h;
	}else{
		x += (CELL_W-w)/2;
		y += CELL_H-4-h;
	}
	// (zoomed as its outer edges: the -1 grown with it left the box ~3 px smaller than the box
	// view's case at the hand-over, a jump)
	int v[8] = {x, y, x+w, y, x+w, y+h, x, y+h};
	za_sel = hi;
	za_x = (hi)? lz_bx : x+w/2;
	za_y = (hi)? lz_by : y+h/2;
	if(leave_e)
		zoom_pts(v, 4);
	v[2] -= 1;  v[4] -= 1;  v[5] -= 1;  v[7] -= 1;
	if(hi){
		// its shadow (3 px down and right) and frame (2 px round), thinning to nothing as it
		// zooms into the box view and back again (they popped off and on)
		int s = (3*(256-leave_e)+128)/256, d = (2*(256-leave_e)+128)/256;
		int sv[8] = {v[0]+s, v[1]+s, v[2]+s, v[3]+s, v[4]+s, v[5]+s, v[6]+s, v[7]+s};
		int fv[8] = {v[0]-d, v[1]-d, v[2]+d, v[3]-d, v[4]+d, v[5]+d, v[6]-d, v[7]+d};
		if(s)
			vdp1_quad(cmd++, 0x0004, 0x00c0 | 0x0400, RGB(0, 0, 0), 0, 0, 0, sv);
		if(d)
			vdp1_quad(cmd++, 0x0004, 0x00c0 | 0x0400, rgb555(theme_rgb(COL_ACCENT)), 0, 0, 0, fv);
	}
	if(hi && lz_front.w && lz_game==game)     // (after a box view, too: no switch back to the thumbnail)
		vdp1_quad(cmd++, 0x0002, 0x00c0 | 0x0400 | (5<<3), 0, lz_front.addr>>3,
				((lz_front.w/8)<<8) | lz_front.h, 0, v);
	else if(t && t->ready)
		vdp1_quad(cmd++, 0x0002, 0x00c0 | 0x0400 | (5<<3), 0, t->addr>>3, ((t->w/8)<<8) | t->h, 0, v);
	else
		vdp1_quad(cmd++, 0x0004, 0x00c0 | 0x0400, RGB(6, 5, 10), 0, 0, 0, v);   // none (yet): a card
}


// The VDP1 list: the carousel (while sliding), the boxes in sight, the panel and its video. The
// grid is xoff px across.
static void build(int xoff)
{
	int v0[8] = {0, 0, fbw-1, 0, fbw-1, fbh-1, 0, fbh-1}, v1[8] = {0};
	int i, w, h;

	vdp1_quad(0, 0x0009, 0, 0, 0, 0, 0, v0);       // system clipping
	vdp1_quad(1, 0x000a, 0, 0, 0, 0, 0, v1);       // local coordinates 0,0
	cmd = 2;
	if(slide>=0)
		cmd = car_draw(cmd, xoff-fbw);         // the carousel, left of the grid

	// The boxes: user-clipped to the grid's place (scrolled rows go under the filter tab)
	int uc[8] = {xoff, GRID_Y-2, xoff+PANEL_X-3, fbh-1, 0, 0, 0, 0};
	if(leave_e){
		uc[0] = 0;
		uc[1] = 0;
		uc[2] = fbw-1;
	}
	uc[4] = uc[2];  uc[5] = uc[3];  uc[2] = uc[3] = 0;
	vdp1_quad(cmd++, 0x0008, 0, 0, 0, 0, 0, uc);
	int first = (scroll>0)? scroll/CELL_H*COLS : 0;
	for(i=first; i<item_num && i<first+(ROWS_SHOWN+1)*COLS; i++){
		if(i!=sel)
			draw_box(i, xoff);
	}
	if(sel>=first && sel<item_num && sel<first+(ROWS_SHOWN+1)*COLS)
		draw_box(sel, xoff);                    // on top of its neighbours

	// The panel: a frame in the accent colour, the bar colour inside; the video, or a dark box
	u16 acc = rgb555(theme_rgb(COL_ACCENT)), bar = rgb555(theme_rgb(COL_BAR));
	int px = xoff+PANEL_X, pr = xoff+PANEL_R;
	za_sel = 0;                                // (leaving: it moves away as a whole)
	za_x = (px+pr)/2;
	za_y = (PANEL_T+PANEL_B)/2;
	rect(px, PANEL_T, pr, PANEL_T, 0, acc);
	rect(px, PANEL_B, pr, PANEL_B, 0, acc);
	rect(px, PANEL_T+1, px, PANEL_B-1, 0, acc);
	rect(pr, PANEL_T+1, pr, PANEL_B-1, 0, acc);
	if(slide<0)
		rect(px+1, PANEL_T+1, pr-1, PANEL_B-1, 0, bar);      // (not while sliding: VDP1 has the carousel too)
	u32 a = (slide<0)? video_frame(&w, &h) : 0;
	int vv[8] = {xoff+VID_X, VID_Y, xoff+VID_X+VID_W-1, VID_Y, xoff+VID_X+VID_W-1, VID_Y+VID_H-1, xoff+VID_X, VID_Y+VID_H-1};
	if(leave_e)
		zoom_pts(vv, 4);
	if(a)
		vdp1_quad(cmd++, 0x0002, 0x00c0 | (4<<3), 0x0100, a>>3, ((w/8)<<8) | h, 0, vv);   // 8-bit, CRAM 256..
	else if(slide<0 && item_num && shot_ready && shot_up==items[sel])
		vdp1_quad(cmd++, 0x0002, 0x00c0 | (4<<3), 0x0200, shot_vram>>3, ((SHOT_W/8)<<8) | SHOT_H, 0, vv);
	else
		vdp1_quad(cmd++, 0x0004, 0x00c0, RGB(1, 1, 2), 0, 0, 0, vv);

	vdp1_list_end(cmd);
}


static void draw_panel(void);


// NBG0: the filter tab, where in the list, the highlighted game's details in the panel.
static void draw_text(void)
{
	char buf[96], name[96];
	int x, y;

	memset((void*)VDP2_VRAM, 0, 512*240);
	char *tab = page_name[page], *keys = "  L \xc2\xab \xc2\xbb R";
	int tw = 10 + text_width(tab) + text_width(keys) + 10;
	put_box(0, 0, tw-1, 18, COL_BAR);
	put_hline(19, 0, tw-1, COL_ACCENT);
	put_box(tw-1, 0, tw-1, 19, COL_ACCENT);
	menu_draw_string(10, 2, BAR_COLOR(COL_TITLE), tab, 0, tw-2);
	menu_draw_string(10+text_width(tab), 2, BAR_COLOR(COL_DIM), keys, 0, tw-2);
	snprintf(buf, sizeof(buf), "%d / %d", sel+1, item_num);
	x = (item_num)? PANEL_R-text_width(buf) : PANEL_R;
	if(item_num)
		menu_draw_string(x, 2, (COL_DIM<<4), buf, 0, fbw-1);

	// After the tab, X's filters and sort in use: "Racing · English · A-Z"
	char *part[4] = {(genre)? genres[genre-1] : "", (lang)? lang_name[lang] : "",
	                 players_short[players], sort_short[sort]};
	name[0] = 0;
	for(y=0; y<4; y++){
		if(part[y][0])
			snprintf(name+strlen(name), sizeof(name)-strlen(name), "%s%s", (name[0])? " \xc2\xb7 " : "",
			         part[y]);
	}
	menu_draw_string(tw+6, 2, (COL_DIM<<4), name, 0, x-8);
	if(item_num==0)
		menu_draw_string(GRID_X+8, GRID_Y+8, (COL_DIM<<4), "No games match", 0, PANEL_X-4);
	draw_panel();
}


// Genres "A, B, C" from y on up to `lines` lines, broken after a comma; the last line (or a
// single genre too wide for one) cut with "..." when they don't all fit. Returns the lines used.
static int draw_genres(char *g, int y, int lines)
{
	char line[96];
	int used = 0, n, len, w = PANEL_R-6-TEXT_X;

	while(*g && used<lines){
		n = 0;
		while(*g){
			char *e = strchr(g, ',');
			len = (e)? e-g+1 : (int)strlen(g);     // a genre, with its comma
			if(n+len>(int)sizeof(line)-4)
				break;
			memcpy(line+n, g, len);
			line[n+len] = 0;
			if(n && text_width(line)>w)            // it starts the next line
				break;
			n += len;
			g += len;
			while(*g==' ')
				g++;
		}
		line[n] = 0;
		used += 1;
		if((*g && used==lines) || text_width(line)>w){
			while(n>0 && (line[n-1]==',' || line[n-1]==' '))
				n--;
			do{
				strcpy(line+n, "...");
			}while(text_width(line)>w && --n>0);
		}
		menu_draw_string(TEXT_X, y, (COL_DIM<<4), line, 0, PANEL_R-6);
		y += LINE_H;
	}
	return used;
}


// The panel's text, under the video (TEXT_LINES lines at most, LINE_H apart): the name on one
// or two lines; flags, year and rating; all the genres (the About entry's, once read; else
// gameinfo.txt's first), on as many lines as are left; the status, with the disc count when it
// fits, else the count on a line of its own if one is left; players, plays and the favourite mark.
static void draw_panel(void)
{
	char buf[96], name[96];
	int y = TEXT_Y, rb = PANEL_R-6, left = TEXT_LINES;

	put_box(TEXT_X, TEXT_Y, rb, PANEL_B-1, COL_CLEAR);
	if(item_num==0)
		return;
	int game = items[sel], rep = list_rep(game), st = list_status(rep), discs = list_discs(game);
	GSTAT_REC *rec = list_rec(rep, 0);

	// The name, on up to two lines (broken at a space)
	clean_name(list_title(game), name, sizeof(name), NULL, NULL);
	int n = strlen(name), cut = n;
	if(text_width(name)>rb-TEXT_X){
		for(cut=n-1; cut>0; cut--){
			if(name[cut]!=' ')
				continue;
			name[cut] = 0;
			if(text_width(name)<=rb-TEXT_X)
				break;
			name[cut] = ' ';
		}
	}
	menu_draw_string(TEXT_X, y, TEXT_COLOR, name, 0, rb);
	y += LINE_H;
	left -= 1;
	if(cut>0 && cut<n){
		menu_draw_string(TEXT_X, y, TEXT_COLOR, name+cut+1, 0, rb);
		y += LINE_H;
		left -= 1;
	}

	// Flags (two at most), year, rating
	int year = list_year(game), rating = list_rating(game);
	buf[0] = 0;
	if(year)
		snprintf(buf, sizeof(buf), "%d", year);
	if(rating)
		snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%d.%d/5", (year)? " \xc2\xb7 " : "",
		         rating/10, rating%10);
	draw_info_row(TEXT_X, y, 0, list_title(game), 2, 0, 0, buf);
	y += LINE_H;
	left -= 1;

	// The genres, keeping a line each for the status and for players and plays
	char *g = (gen_game==game && gen_text[0])? gen_text : list_genre(game);
	if(g){
		n = draw_genres(g, y, left-2);
		y += n*LINE_H;
		left -= n;
	}

	// The status, and the disc count when it fits (else on its own line, if one is left)
	if(st==GSTAT_UNPLAYED)
		snprintf(buf, sizeof(buf), "%s", gstat_name[st]);          // (its mark is a blank)
	else
		snprintf(buf, sizeof(buf), "%c%s %s", COL_ESC+mark_color[st], gstat_mark[st], gstat_name[st]);
	n = strlen(buf);
	if(discs>1){
		snprintf(buf+n, sizeof(buf)-n, "%c \xc2\xb7 %d discs", COL_ESC+COL_DIM, discs);
		if(text_width(buf)>rb-TEXT_X)
			buf[n] = 0;
		else
			discs = 0;                         // (shown)
	}
	menu_draw_string(TEXT_X, y, TEXT_COLOR, buf, 0, rb);
	y += LINE_H;
	left -= 1;
	if(discs>1 && left>1){
		snprintf(buf, sizeof(buf), "%d discs", discs);
		menu_draw_string(TEXT_X, y, (COL_DIM<<4), buf, 0, rb);
		y += LINE_H;
	}

	// Players, the time played (else the plays: both don't fit), the favourite mark
	int pl = list_players(game);
	buf[0] = 0;
	if(pl)
		snprintf(buf, sizeof(buf), (pl==1)? "1P" : "1-%dP", pl);
	playtime_text(list_minutes(game), name, sizeof(name));
	if(name[0])
		snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%s", (buf[0])? " \xc2\xb7 " : "", name);
	else if(rec && rec->plays)
		snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%d play%s", (buf[0])? " \xc2\xb7 " : "",
		         rec->plays, (rec->plays==1)? "" : "s");
	if(list_fav(game))
		snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%c%s\xe2\x97\x86", COL_ESC+COL_FAV, (buf[0])? " " : "");
	menu_draw_string(TEXT_X, y, (COL_DIM<<4), buf, 0, rb);
}


/******************************************************************************/


// The gameplay shot's read, if one is outstanding and done.
static void shot_poll(void)
{
	u8 *h = (u8*)SHOT_ADDR;

	if(shot_req<0)
		return;
	int len = read_file_poll();
	if(len==-2)
		return;
	shot_game = shot_req;
	shot_req = -1;
	shot_ok = (len>=32+512+SHOT_W*SHOT_H && h[0]=='S' && h[1]=='I' && h[2]=='M' && h[3]=='G' &&
	           ((h[6]<<8)|h[7])==SHOT_W && ((h[8]<<8)|h[9])==SHOT_H && ((h[10]<<8)|h[11])==2);
}


// The About entry's read, if one is outstanding and done: its "Genre:" line (all the game's
// genres) into gen_text, and the panel drawn again if it's still the highlighted game's (not
// under a pop-up: that redraws the text when it closes).
static void gen_poll(void)
{
	char *p = (char*)ABOUT_TEXT_ADDR;
	int len, n;

	if(gen_req<0)
		return;
	len = read_file_poll();
	if(len==-2)
		return;
	gen_game = gen_req;
	gen_req = -1;
	gen_text[0] = 0;
	if(len<=0)
		return;
	p[len] = 0;
	while(*p && *p!='\n' && *p!='\r'){         // the facts: "Key: value" lines, to a blank one
		if(strncmp(p, "Genre: ", 7)==0){
			for(p+=7, n=0; *p && *p!='\n' && *p!='\r' && n<(int)sizeof(gen_text)-1; n++)
				gen_text[n] = *p++;
			gen_text[n] = 0;
			break;
		}
		p = strchr(p, '\n');
		if(p==NULL)
			break;
		p += 1;
	}
	if(!popup_up && item_num && items[sel]==gen_game && gen_text[0])
		draw_panel();
}


// The highlighted game's genres and shot: once the highlight has rested two frames (so no list
// in flight still draws the last shot), its About entry's start (for the genres, a small read),
// then the shot, between the video's reads (one MCU request at a time); the shot's palette into
// CRAM and its pixels into VDP1 VRAM.
static void shot_tick(void)
{
	u8 *h = (u8*)SHOT_ADDR;
	int game = (item_num)? items[sel] : -1, i;

	shot_poll();
	gen_poll();
	if(shot_req>=0 || gen_req>=0 || game<0 || frame-sel_frame<2)
		return;
	if(game!=gen_game){
		u32 about = list_about(game);
		if(about && !video_busy()){
			read_file_start(ABOUT_FILE, about-1, GENRE_READ, ABOUT_TEXT_ADDR);
			gen_req = game;
		}else if(!about){
			gen_game = game;                   // (none: gameinfo.txt's first genre stays)
			gen_text[0] = 0;
		}
		return;
	}
	if(game==shot_up)
		return;
	if(game!=shot_game){
		if(!video_busy() && (shot_up<0 || shot_ready)){      // (SHOT_ADDR is free once it's in)
			char path[256], name[GSTAT_KEY_MAX];
			list_group_name(game, name, sizeof(name));
			snprintf(path, sizeof(path), "/SAROO/box/shot/%s.img", name);
			read_file_start(path, 0, SHOT_MAX, SHOT_ADDR);
			shot_req = game;
		}
		return;
	}
	if(!shot_ok)
		return;
	for(i=0; i<256; i++){
		u32 c = (h[32+i*2]<<8) | h[33+i*2];
		SHOT_CRAM[i] = ((c&0x7c00)<<9) | ((c&0x03e0)<<6) | ((c&0x001f)<<3);
	}
	vdp1_upload(shot_vram, h+544, SHOT_W*SHOT_H/2);
	shot_up = game;
	shot_ready = 0;
}


// Before anything else reads a file: let the shot's (or the genres') read finish.
static void shot_wait(void)
{
	while(shot_req>=0 || gen_req>=0){
		shot_poll();
		gen_poll();
	}
}


// The text layer (NBG0) faded: 0 as it is, 256 gone. NBG0 lies over the sprites, so it must be
// transparent, not darkened: a colour offset turned the text and the filter tab into black shapes
// over the zooming box. Colour calculation (ratio mode) gives the top layer (31-r)/32; off once
// it's gone, and at 0 (r 0 still blends 1/32).
static void text_fade(int f)
{
	if(f>=256){
		BGON &= ~0x0001;
		return;
	}
	BGON |= 0x0001;
	if(f<=0){
		CCCTL &= ~0x0001;
		CCRNA &= 0xff00;
		return;
	}
	CCRNA = (CCRNA&0xff00) | (31*f/256);
	CCCTL |= 0x0001;
}


// Once a frame (at vblank): the scroll easing, the slide; then the uploads, the video and, at most
// once a frame, the list (into the one VDP1 isn't drawing).
static void tick(void)
{
	int i, xoff = 0;

	if(frame_new()){
		frame += 1;
		int target = top*CELL_H;
		if(scroll!=target){
			int d = (target-scroll)/3;
			scroll += (d)? d : (target>scroll)? 1 : -1;
		}
		if(slide>=0)
			slide += 1;
		if(leave>=0){
			leave += leave_dir;
			if(leave<0)
				leave = 0;
			int k = leave*256/LEAVE_FRAMES;
			if(k>256)
				k = 256;
			leave_e = k*k*(768-2*k)/65536;        // eased at both ends
			// the text (NBG0) doesn't move with the panel: gone for the whole zoom (fading, it
			// stayed put while the panel slid away); leave_back() fades it in after
			text_fade(256);
		}
	}
	if(!vdp1_pump()){
		for(i=0; i<THUMB_NUM; i++)
			thumbs[i].ready = 1;
		shot_ready = (shot_up>=0);
	}
	shot_tick();
	video_tick(shot_req<0 && gen_req<0);
	if(slide>=0){
		int k = slide*256/SLIDE_FRAMES;
		if(k>256)
			k = 256;
		k = k*k*(768-2*k)/65536;               // eased at both ends
		xoff = (slide_dir>0)? fbw - fbw*k/256 : fbw*k/256;
	}
	if(built!=frame && vdp1_list_free()){
		build(xoff);
		built = frame;
	}
}


// The clip off before its palette goes. video_select(-1) puts NBG1's palette (CRAM 256..) back
// at once, and the frame VDP1 was showing still drew the clip's sprite with it: a burst of wrong
// colours as the grid left for the carousel (2026-10-26). So: no sprite from the next list,
// three frames for VDP1 to show one without it, then the clip stopped and the palette put back.
static void video_off(void)
{
	int f = frame;

	video_hide();
	while(frame<f+3)
		tick();
	video_select(-1);
	while(video_busy())
		video_tick(0);
}


// Slide the grid in (dir +1, the carousel going off to the left) or out (-1, it coming back).
static void slide_run(int dir)
{
	memset((void*)VDP2_VRAM, 0, 512*240);     // the text: the screen it belongs to draws it after
	slide_dir = dir;
	slide = 0;
	while(slide<=SLIDE_FRAMES+1)
		tick();
	slide = -1;
}


// Where the highlighted box is drawn, from the layout: x, y, w, h.
static void sel_geom(int *r)
{
	THUMB *t = thumb_of(items[sel]);
	int w = (t)? t->w : 32, h = (t)? t->h : 50;

	r[2] = w*112/100;
	r[3] = h*112/100;
	r[0] = GRID_X + (sel%COLS)*CELL_W + (CELL_W-r[2])/2;
	r[1] = GRID_Y + (sel/COLS)*CELL_H - scroll + CELL_H-4-r[3]-3;
}


// The zoom's ends: about the highlighted box (in its cell now), to LEAVE_H in the middle.
static void leave_setup(void)
{
	int r[4];

	sel_geom(r);
	lz_bx = r[0] + r[2]/2;
	lz_by = r[1] + r[3]/2;
	lz_end = (r[3]>0)? LEAVE_H*256/r[3] : 256;
	if(lz_end<256)
		lz_end = 256;
	leave_rect[2] = r[2]*lz_end/256;
	leave_rect[3] = r[3]*lz_end/256;
	leave_rect[0] = fbw/2 - leave_rect[2]/2;
	leave_rect[1] = fbh/2 - leave_rect[3]/2;
}


// Into the box view: a quick zoom into the highlighted cover, over LEAVE_FRAMES. The grid scales up
// about the box (the others and the panel, its video playing on, move off the screen) while
// the box comes to the middle, LEAVE_H tall: about where the box view's case starts, from
// leave_rect. The box is drawn with its full-size front, put into a cover slot first
// (car_grid_front(): the cover cache, else the card). The text is hidden from the first frame,
// and cleared and shown again at the end; leave_back() after the box view.
static void leave_run(void)
{
	toast_off();
	while(video_busy())
		video_tick(0);                         // its read done: the MCU free for the front
	lz_front.w = 0;
	lz_game = items[sel];
	if(!car_grid_front(items[sel], &lz_front))
		lz_front.w = 0;
	leave_setup();
	leave = 0;
	leave_e = 0;
	leave_dir = 1;
	while(leave<=LEAVE_FRAMES+1)
		tick();
	memset((void*)VDP2_VRAM, 0, 512*240);
	text_fade(0);
}


// Back from the box view: the same zoom backwards, from where its case closed (leave_rect): the
// box shrinks into its cell, the rest comes back in, the text fades in. Call it with lz_front set
// (car_grid_front(), from the box view's own slot, before grid_vram()), the grid's VRAM set up
// again and its text drawn while it's hidden (leave_dark()).
static void leave_back(void)
{
	int i, first = scroll/CELL_H*COLS;

	leave_setup();
	leave = LEAVE_FRAMES;
	leave_e = 256;
	leave_dir = -1;
	build(0);                                  // at once: only the box is on screen yet (VDP1
	built = frame;                             // restarted empty: a blank frame or more, before)
	for(i=first; i<item_num && i<first+(ROWS_SHOWN+1)*COLS; i++)
		thumb_of(items[i]);                    // the boxes in again (their VRAM was the box view's),
	vdp1_flush();                              // while they're off the screen
	for(i=0; i<THUMB_NUM; i++)
		thumbs[i].ready = 1;
	while(leave>0)
		tick();
	leave = -1;
	leave_e = 0;
	// Everything in place: the text fades in over 4 frames, 2 frames on (a VDP1 list is on the
	// screen two frames after it's built; VDP2's text at once, so it came in over the last zoom)
	int f0 = frame;
	while(frame-f0 < 6){
		tick();
		text_fade((frame-f0<2)? 256 : (6-(frame-f0))*64);
	}
	text_fade(0);
}


// The text hidden until leave_back() fades it in.
static void leave_dark(void)
{
	text_fade(256);
}


static void move_to(int i)
{
	int rows = (item_num+COLS-1)/COLS, row;

	if(i<0 || i>=item_num)
		return;
	sel = i;
	row = sel/COLS;
	if(row<top+1)
		top = row-1;
	if(row>top+ROWS_SHOWN-2)
		top = row-(ROWS_SHOWN-2);
	if(top>rows-ROWS_SHOWN)
		top = rows-ROWS_SHOWN;
	if(top<0)
		top = 0;
	sel_frame = frame;
	draw_text();
	gmem->game = items[sel];
	video_wait(400);                           // (moving on held keys starts no clip)
	video_select(list_rep(items[sel]));
}


// The grid's VDP1 VRAM and video box (again after the box view, which used it all).
static void grid_vram(void)
{
	u32 off[3];

	car_grid_vram(off, 3);
	thumbs_reset(off);
	shot_vram = off[0] + THUMB_SLOT*THUMB_BYTES;
	shot_up = -1;
	vid_vram = off[2];
	video_to_sprite(vid_vram);
}


// A new filter, or the list changed (Settings): the same game highlighted if it's still there.
static void refilter(void)
{
	int game = (item_num && sel<item_num)? items[sel] : -1, i;

	build_items();
	sel = 0;
	for(i=0; i<item_num; i++){
		if(items[i]==game)
			sel = i;
	}
	top = sel/COLS - 1;
	if(top<0)
		top = 0;                               // (with no games, row -1 drew items[-4..-1])
	move_to(sel);
	scroll = top*CELL_H;
	if(item_num==0)
		video_select(-1);                      // (move_to() didn't: the last game's clip stops)
	mem_save();
}


// X: the Sort & Filter pop-up. A row opens its values; a choice applies at once (the grid
// changes underneath) and the rows come back, until B.
static void sort_filter(void)
{
	static char *const row_name[4] = {"Sorting", "Genre", "Language", "Players"};
	char row[4][48], *rows[5], *vals[GENRE_MAX+1];
	int r = 0, n, i, *field;

	while(1){
		char *val[4] = {sort_name[sort], (genre)? genres[genre-1] : "Any", lang_name[lang],
		                players_name[players]};
		for(i=0; i<4; i++){
			snprintf(row[i], sizeof(row[i]), "%s: %s", row_name[i], val[i]);
			rows[i] = row[i];
		}
		rows[4] = "Clear all";
		r = choice_popup("Sort & Filter", rows, 5, r, tick);
		if(r<0)
			return;
		if(r==4){
			sort = genre = lang = players = 0;
		}else{
			field = (r==0)? &sort : (r==1)? &genre : (r==2)? &lang : &players;
			if(r==0){
				for(n=0; n<SORT_NUM; n++)
					vals[n] = sort_name[n];
			}else if(r==1){
				vals[0] = "Any";
				for(n=0; n<genre_num; n++)
					vals[n+1] = genres[n];
				n += 1;
			}else if(r==2){
				for(n=0; n<3; n++)
					vals[n] = lang_name[n];
			}else{
				for(n=0; n<4; n++)
					vals[n] = players_name[n];
			}
			i = choice_popup(row_name[r], vals, n, *field, tick);
			if(i<0)
				continue;                      // B: back to the rows
			*field = i;
		}
		sfx_play(SFX_SHELF);
		refilter();                            // (redraws the text: the rows come back over it)
	}
}


// select_game(): an app asked for a game's case (open_game(), devdocs/14). The grid comes up on
// All Games with the genre, language and players filters cleared, so the game is surely
// listed (the sort kept), on the game, and opens its box as A would.
void grid_open(int game)
{
	int sort_keep = (gmem->magic==GRID_MEM_MAGIC && gmem->sort<SORT_NUM)? gmem->sort : 0;

	gmem->magic = GRID_MEM_MAGIC;
	gmem->page = 0;
	gmem->sort = sort_keep;
	gmem->genre = gmem->lang = gmem->players = 0;
	gmem->game = game;
	open_req = game;
}


// Run the grid. from_carousel: the carousel is on screen, to slide away (else the screen is
// dark and nothing is set up). Returns GRID_CAROUSEL (Y/B, the carousel slid back in) or
// GRID_BACK (B with no carousel to go back to).
int grid_run(int from_carousel)
{
	u32 ctrl;
	int retv;
	char msg[40];

	lz_front.w = 0;                            // (the carousel may have had its slot since)
	while(video_busy())
		video_tick(0);
	if(pack_num<0)
		pack_load();
	if(!from_carousel){
		carousel_reset();
		theme_backdrop();
		car_vdp1_on();
	}
	grid_vram();
	PRINA = 0x0707;
	BGON = 0x0001;
	// Where it was (after a game too): the page, sort, filters and game
	build_genres();
	if(gmem->magic==GRID_MEM_MAGIC && gmem->page<PAGE_NUM && gmem->sort<SORT_NUM && gmem->lang<3 &&
			gmem->players<4){
		page = gmem->page;
		sort = gmem->sort;
		genre = (gmem->genre<=genre_num)? gmem->genre : 0;
		lang = gmem->lang;
		players = gmem->players;
	}
	build_items();
	sel = 0;
	while(sel<item_num && items[sel]!=gmem->game)
		sel += 1;
	if(sel>=item_num)
		sel = 0;
	mem_save();
	top = sel/COLS - 1;
	if(top<0)
		top = 0;
	scroll = top*CELL_H;
	if(from_carousel)
		slide_run(1);
	move_to(sel);
	if(open_req>=0 && item_num && items[sel]==open_req){
		// an app's "Navigate to this game": the panel's genres and shot in before the screen comes
		// up and the box opens (an empty panel showed for a moment, 2026-10-27)
		u32 t = get_timer();
		while(!(gen_game==open_req && shot_game==open_req && shot_req<0 &&
				((shot_up==open_req && shot_ready) || !shot_ok)) && get_timer()-t < (u32)MS2TICK(1500))
			tick();
		draw_panel();
	}
	if(!from_carousel)
		screen_fade(0);

	while(1){
		ctrl = conio_getc();
		if(open_req>=0){                       // grid_open(): as A on the game's cell
			ctrl = (item_num && items[sel]==open_req)? (PAD_A<<16)|PAD_A : 0;
			open_req = -1;
		}
		if(ctrl==0){
			tick();
			continue;
		}
		if(BUTTON_DOWN(ctrl, PAD_START)){
			popup_up = 1;
			controls_popup(GRID_HELP, tick);
			popup_up = 0;
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_LEFT) && sel%COLS){
			move_to(sel-1);
			sfx_play(SFX_MOVE);
		}else if(BUTTON_DOWN(ctrl, PAD_RIGHT) && sel%COLS<COLS-1 && sel+1<item_num){
			move_to(sel+1);
			sfx_play(SFX_MOVE);
		}else if(BUTTON_DOWN(ctrl, PAD_UP) && sel>=COLS){
			move_to(sel-COLS);
			sfx_play(SFX_MOVE);
		}else if(BUTTON_DOWN(ctrl, PAD_DOWN) && item_num){
			if(sel+COLS<item_num)
				move_to(sel+COLS);
			else if(sel/COLS < (item_num-1)/COLS)
				move_to(item_num-1);           // the last row is short: its last game
			else
				continue;
			sfx_play(SFX_MOVE);
		}else if(BUTTON_DOWN(ctrl, PAD_LT) || BUTTON_DOWN(ctrl, PAD_RT)){
			page = (page + ((BUTTON_DOWN(ctrl, PAD_RT))? 1 : PAGE_NUM-1)) % PAGE_NUM;
			sfx_play(SFX_SHELF);
			refilter();
		}else if(BUTTON_DOWN(ctrl, PAD_X)){
			sfx_play(SFX_OPEN);
			popup_up = 1;
			sort_filter();
			popup_up = 0;
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_A) && item_num){
			// The box view, its box starting from this cell; then the grid again
			sfx_play(SFX_CLICK);
			shot_wait();
			leave_run();
			video_to_sprite(0);                // the box view plays it full screen
			car_box_from(leave_rect);          // (where the zoom left the box)
			retv = box_view(items[sel]);
			if(screen_is_dark())
				screen_fade(0);
			memset((void*)VDP2_VRAM, 0, 512*240);
			while(video_busy())
				video_tick(0);
			lz_front.w = 0;                    // the front, still in the box view's slot: no read
			lz_game = items[sel];
	if(!car_grid_front(items[sel], &lz_front))
				lz_front.w = 0;
			grid_vram();
			PRINA = 0x0707;
			BGON = 0x0001;
			leave_dark();                      // (after BGON: it showed the text for a frame or two)
			refilter();
			// VDP1 on again with the grid's first frame straight after (its empty list in
			// between showed nothing for a frame or more: the case flickered off), once it has
			// drawn the box view's last frame (not writing a list it's in)
			u32 t = get_timer();
			while((VDP1_REG_EDSR&0x0002)==0 && get_timer()-t < (u32)MS2TICK(40))
				;
			car_vdp1_on();
			leave_back();
			if(retv<0){
				sprintf(msg, "Game start failed! %d", retv);
				toast_show(msg, 2500);
			}
		}else if(BUTTON_DOWN(ctrl, PAD_C) && item_num){
			sfx_play(SFX_OK);
			toast_show("Starting game...", 0);
			shot_wait();
			video_off();
			retv = launch_game(list_rep(items[sel]));
			toast_off();                       // only back here if the game didn't start
			draw_text();
			sprintf(msg, "Game start failed! %d", retv);
			toast_show(msg, 2500);
		}else if(BUTTON_DOWN(ctrl, PAD_Z) && item_num){
			// Settings: a pop-up over the grid, which keeps moving; a choice is carried out with
			// the MCU free, then the filter applied again (the game may have left it)
			int game = list_rep(items[sel]);
			sfx_play(SFX_OPEN);
			popup_up = 1;
			int opt = game_settings(game, tick);
			popup_up = 0;
			draw_text();
			if(opt>=0){
				shot_wait();
				video_off();
				retv = settings_apply(game, opt);
				refilter();
				if(retv<0)
					toast_show("Could not save status.txt!", 2500);
			}
		}else if(BUTTON_DOWN(ctrl, PAD_Y) || BUTTON_DOWN(ctrl, PAD_B)){
			sfx_play(SFX_BACK);
			shot_wait();
			video_off();
			video_to_sprite(0);
			if(from_carousel || carousel_available()){
				if(!from_carousel){
					screen_fade(1);
					return GRID_CAROUSEL;
				}
				car_grid_preload();            // its covers in first (a box view may have taken them)
				slide_run(-1);
				return GRID_CAROUSEL;
			}
			screen_fade(1);
			carousel_reset();
			return GRID_BACK;
		}
	}
}

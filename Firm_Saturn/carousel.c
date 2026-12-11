/*
 * Carousel of shelves: box art front and center, scrolling left/right; Up/Down go through the
 * shelves with games, round the ends (Recently Played, Favorites, Playing, Completed, Multiplayer
 * Classics, Try Something New: fill_shelf(); the last two are Up from Recently Played).
 *
 * One box per game: the discs of a multi-disc game share a box (list_group()). Boxes are VDP1
 * sprites cached in VDP1 VRAM, loaded one at a time: first /SAROO/box/front/<game>.img
 * (tools/boxtool, already RGB555), else the MCU's cover.bin art through the cover mailbox at
 * 0x22400000 (SSCMD_SELECT), else a plain card. Cases are drawn at a common width, so a US
 * long box stands taller than a Japanese jewel case, and turned covers show the case's edge.
 * VDP1 runs in 1-cycle mode and redraws its command list every frame, so animating only
 * means rewriting coordinates. Text stays on NBG0, above the sprites.
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

#define VDP1_VRAM16   ((volatile u16*)VDP1_RAM)
#define GOURAUD_BASE  0x0800        // byte offset in VDP1 VRAM: reflection shading tables
#define SLOT_BASE     0x1000        // byte offset in VDP1 VRAM; commands live below 0x800
#define SLOT_SIZE     0xc000        // 128x192 RGB555
#define SLOT_NUM      10            // 0x1000-0x79000
#define SPINE_BASE    0x79000       // byte offset in VDP1 VRAM: each slot's spine, reduced
#define SPINE_SIZE    0xb00         // 8 px wide, up to 176 rows; 10 of them end at 0x7fe00
#define SPINE_W       8
#define GOURAUD_EDGE  4             // Gouraud table 4 (0x820): the case edge's shading
#define VID_SHIFT     14            // the video scrolled up 14 rows (28 px): centred above the floor
#define SW_FRAMES     14            // switching shelves: each box's flight, eased ...
#define SW_STAGGER    3             // ... each place from the middle setting off this much later ...
#define SW_IN         5             // ... the new shelf's this much after the old one's
#define SW_FAR        232           // ... and this far: off the screen, above or below
#define POP_IN        8             // the shelf's name: frames sliding into the corner, held, out
#define POP_HOLD      54
#define POP_OUT       8

#define COVER_MAILBOX ((volatile u8*)0x22400000)
#define COVER_PAL     ((u8*)0x22400100)
#define COVER_PIXELS  ((u8*)0x22401000)
#define COVER_STRIDE  128

#define SHELF_RECENT  0             // the shelves, in Down's order (Up from Recently Played: the last)
#define SHELF_FAV     1
#define SHELF_PLAYING 2
#define SHELF_DONE    3             // Completed
#define SHELF_MULTI   4             // Multiplayer Classics
#define SHELF_NEW     5             // Try Something New
#define SHELF_NUM     6
#define RECENT_MAX    12            // Recently Played, Try Something New, Multiplayer Classics: at most
#define PICK_MAX      12

#define FLOOR_Y       172           // covers stand on this line, the floor band's front edge
#define CAR_HELP      "\xc2\xab \xc2\xbb  \xe2\x96\xb2\xe2\x96\xbc\tBrowse\nL / R\tJump 5\n"  \
                      "A\tOpen the box\nC\tPlay\nX\tAbout\nY\tGrid\nZ\tSettings\nB\tBack"
#define NAME_Y        187           // on the floor band: the game's name, then its details
#define INFO_Y        206
#define REFLECT       56            // reflection height, /256 of the cover height (22%)

#define BOX_DIR       "/SAROO/box/front/"
#define SPINE_DIR     "/SAROO/box/spine/"
#define BOX_W_PCT     65            // case width, % of the distance's box size (a US box is 0.65 wide)
#define BOX_W_SQUARE  85            // ... for a square (Japanese) case: 122 px in the middle

#define LD_BOX        1             // waiting for a box image read
#define LD_COVER      2             // waiting for a cover.bin cover
#define LD_SPINE      3             // waiting for the box's spine image

typedef struct {
	int game;       // IMGINFO index, -1 = free
	int state;      // 0 loading, 1 cover, 2 no cover
	int w, h;
	int stamp;      // last use, for replacement
	u32 tint_top;   // average colour of the cover's top and bottom halves, 0xRRGGBB
	u32 tint_bot;
	int spine_h;    // rows of the reduced spine at SPINE_BASE; 0 = none (a plain edge)
	int spine_asp;  // the spine's true width/height, *4096: the case's thickness
}SLOT;

static SLOT slots[SLOT_NUM];
static int slot_clock;
static int ld_slot = -1;           // slot waiting for the MCU
static int up_slot = -1, up_kind;  // slot whose cover (LD_BOX, LD_COVER) or spine is going into VRAM
static int up_rows;                // ... the spine's rows
static int ld_kind;                // LD_BOX or LD_COVER
static u32 ld_start;
static int ld_freeze;              // no new cover requests (leaving the carousel)
static int ld_timeouts;
static int covers_ok;              // 0 after repeated timeouts: no cover.bin, stop asking

static u16 *shelf = (u16*)GSHELF_ADDR;
static int shelf_num, shelf_type, cur;
static int shelf_count[SHELF_NUM];  // games on each shelf (0: Up/Down skip it)
static char *const shelf_name[SHELF_NUM] = {"Recently Played", "Favorites", "Playing", "Completed",
                                            "Multiplayer Classics", "Try Something New"};
static u16 pick[PICK_MAX];          // Try Something New's games: picked once per start of the menu
static int pick_num = -1;           // ... -1: not yet (.bss: again after a game)
static int pos256;                 // displayed position, 8.8 fixed point
static int spread;                 // 0..256: neighbours pushed out and darkened (a box opening)
static int frame, last_vb, cmd_frame;
// What the carousel last showed: its shelf, and each shelf's game. Kept in the cartridge's SDRAM,
// which a game leaves alone, so after playing (the Saturn resets into the menu) it comes back
// to the same place; checked by its magic word and the list's size.
typedef struct {
	u32 magic;
	short shelf;
	short game[SHELF_NUM];               // per shelf: list index, -1 none
}CAR_MEM;
#define CAR_MEM_MAGIC 0x434d4533       // "CME3" (six shelves in this order; "CME2" had another, "CMEM" two)
static CAR_MEM *mem = (CAR_MEM*)CAR_MEM_ADDR;
static void mem_save(void);

static int car_xoff;              // the picture moved this far across (the grid sliding in or out)
static int *box_from;              // car_box_begin(): the grid's cell to start from (else the carousel)
static u32 grid_slots;              // bit per slot lent to the grid (car_grid_vram)
static int grid_hold = -1;          // the slot of the grid's zoom front (car_grid_front): not lent
static int keep_slot[2], keep_at[2], keep_n;   // car_box_begin(): the neighbours' slots, last in
                                                // the box view's list, and their place in it
static int sw_t = -1, sw_dir;      // switching shelves: frames since it began (-1 none); +1 Down, -1 Up
static int sw_n, sw_game[7], sw_d[7];   // ... the old shelf's boxes in reach: game, place - pos256 (8.8)
static int pop_t = -1, pop_r;      // the shelf's name: frames since it started (-1 none); right edge drawn

/******************************************************************************/
// Shelves


// Does entry i stand for its game on this shelf? Recently Played: the game's most recently
// played disc. Favorites: its first favorite disc.
static int shelf_pick(int type, int i)
{
	GSTAT_REC *rec = list_rec(i, 0);
	int j, num = list_count(), g = list_group(i);

	if(rec==NULL || (type==SHELF_RECENT && rec->seq==0) || (type==SHELF_FAV && !rec->fav))
		return 0;
	if(list_discs(i)==1)
		return 1;
	for(j=0; j<num; j++){
		if(j==i || list_group(j)!=g)
			continue;
		GSTAT_REC *r = list_rec(j, 0);
		if(r==NULL)
			continue;
		if(type==SHELF_RECENT && r->seq>rec->seq)
			return 0;
		if(type==SHELF_FAV && r->fav && j<i)
			return 0;
	}
	return 1;
}


// Try Something New: PICK_MAX games never started, picked at random but leaning to the well
// rated (each one's rating, in tenths, plus a random 0-24; unrated count as 3.0; the highest
// win). Once per start of the menu: the same picks while it runs, new ones after a game.
static void make_picks(void)
{
	u32 seed = get_timer();
	int score[PICK_MAX], i, j, s, num = list_count();

	pick_num = 0;
	for(i=0; i<num; i++){
		if(list_group(i)!=i || list_status(list_rep(i))!=GSTAT_UNPLAYED)
			continue;
		seed = seed*1103515245 + 12345;
		s = list_rating(i);
		s = ((s)? s : 30) + (int)((seed>>16)%25);
		for(j=pick_num; j>0 && score[j-1]<s; j--){
			if(j<PICK_MAX){
				pick[j] = pick[j-1];
				score[j] = score[j-1];
			}
		}
		if(j<PICK_MAX){
			pick[j] = i;
			score[j] = s;
			if(pick_num<PICK_MAX)
				pick_num += 1;
		}
	}
}


// What a shelf is sorted by, the highest first: the rating, else when it was last played.
static u32 shelf_key(int type, int i)
{
	GSTAT_REC *rec = list_rec(i, 0);

	if(type==SHELF_MULTI)
		return list_rating(i);
	return (rec)? rec->seq : 0;
}


// Shelf `type`'s games into out[]; returns how many. Recently Played: each game's disc played
// last, the newest first (12 at most). Favorites: each game's first favorite disc, in list
// order. Try Something New: the picks still never started. Multiplayer Classics: rated games
// for 2+ players, the best first (12). Playing, Completed: the games of that status, each by its
// disc played last (C goes on with it), the most recent first.
static int fill_shelf(int type, u16 *out)
{
	int i, j, g, n = 0, num = list_count();
	int cap = (type==SHELF_RECENT || type==SHELF_MULTI)? RECENT_MAX : GSHELF_MAX;
	u32 k;

	if(type==SHELF_NEW){
		if(pick_num<0)
			make_picks();
		for(i=0; i<pick_num; i++){
			if(list_status(list_rep(pick[i]))==GSTAT_UNPLAYED)
				out[n++] = pick[i];
		}
		return n;
	}
	for(i=0; i<num; i++){
		g = i;
		if(type<=SHELF_FAV){
			if(!shelf_pick(type, i))
				continue;
		}else{
			if(list_group(i)!=i)
				continue;
			if(type==SHELF_MULTI){
				if(list_players(i)<2 || list_rating(i)==0)
					continue;
			}else{
				g = list_rep(i);
				if(list_status(g)!=((type==SHELF_PLAYING)? GSTAT_PLAYING : GSTAT_COMPLETED))
					continue;
			}
		}
		if(type==SHELF_FAV){
			if(n<cap)
				out[n++] = g;
			continue;
		}
		// the highest first: insertion into a list kept sorted
		k = shelf_key(type, g);
		for(j=n; j>0 && shelf_key(type, out[j-1])<k; j--){
			if(j<cap)
				out[j] = out[j-1];
		}
		if(j<cap){
			out[j] = g;
			if(n<cap)
				n += 1;
		}
	}
	return n;
}


static void build_shelf(int type)
{
	shelf_type = type;
	shelf_num = fill_shelf(type, shelf);
}


// Count every shelf (into a scratch list). Returns how many have games.
static int count_shelves(void)
{
	int t, n = 0;

	for(t=0; t<SHELF_NUM; t++){
		shelf_count[t] = fill_shelf(t, (u16*)GSHELF_TMP_ADDR);
		n += (shelf_count[t]!=0);
	}
	return n;
}


// The next shelf with games from `type`, going `dir` (+1 Down, -1 Up), round the ends; `type`
// itself if it's the only one.
static int next_shelf(int type, int dir)
{
	int k, t;

	for(k=1; k<=SHELF_NUM; k++){
		t = (type + dir*k + SHELF_NUM*2) % SHELF_NUM;
		if(shelf_count[t])
			return t;
	}
	return type;
}


/******************************************************************************/
// Cover cache


void carousel_new_list(void)
{
	int i;

	for(i=0; i<SLOT_NUM; i++){
		slots[i].game = -1;
	}
	ld_slot = -1;
	ld_timeouts = 0;
	covers_ok = 1;
	pick_num = -1;                     // Try Something New: new picks (the list may be another)
}


static int find_slot(int game)
{
	int i;

	for(i=0; i<SLOT_NUM; i++){
		if(slots[i].game==game)
			return i;
	}
	return -1;
}


static int on_screen(int game)
{
	int p;

	for(p=cur-2; p<=cur+2; p++){
		if(p>=0 && p<shelf_num && shelf[p]==game)
			return 1;
	}
	for(p=0; sw_t>=0 && p<sw_n; p++){
		if(sw_game[p]==game)
			return 1;                  // the old shelf's, still flying off
	}
	return 0;
}


static int pick_slot(void)
{
	int i, best = -1;

	for(i=0; i<SLOT_NUM; i++){
		if((grid_slots&(1<<i)) || i==grid_hold)
			continue;                      // the grid's, while it's up (car_grid_preload())
		if(slots[i].game<0)
			return i;
		if(i==ld_slot || i==up_slot || on_screen(slots[i].game))
			continue;
		if(best<0 || slots[i].stamp<slots[best].stamp)
			best = i;
	}
	return best;
}


static void convert_cover(int s)
{
	u16 pal[256];
	u8 *p = COVER_PAL;
	int i, x, y;

	// Mailbox palette entries are B, G, R, unused.
	for(i=0; i<256; i++){
		pal[i] = 0x8000 | ((p[0]>>3)<<10) | ((p[1]>>3)<<5) | (p[2]>>3);
		p += 4;
	}

	int w = LE16((u8*)COVER_MAILBOX+4) & ~7;
	int h = LE16((u8*)COVER_MAILBOX+6);
	if(w>128) w = 128;
	if(h>192) h = 192;

	u16 *dst = (u16*)BOX_IMG_ADDR;
	u32 sum[2][3] = {{0, 0, 0}, {0, 0, 0}};
	for(y=0; y<h; y++){
		u32 *src = (u32*)(COVER_PIXELS + y*COVER_STRIDE);
		int half = (y>=h/2);
		for(x=0; x<w; x+=4){
			u32 d = *src++;
			// One sample per 4 pixels, for the backdrop tint.
			u8 *c = COVER_PAL + ((d>>24)&0xff)*4;
			sum[half][0] += c[2];
			sum[half][1] += c[1];
			sum[half][2] += c[0];
			*dst++ = pal[(d>>24)&0xff];
			*dst++ = pal[(d>>16)&0xff];
			*dst++ = pal[(d>> 8)&0xff];
			*dst++ = pal[(d>> 0)&0xff];
		}
	}

	int n = (w/4)*(h/2);
	if(n<1)
		n = 1;
	slots[s].tint_top = ((sum[0][0]/n)<<16) | ((sum[0][1]/n)<<8) | (sum[0][2]/n);
	slots[s].tint_bot = ((sum[1][0]/n)<<16) | ((sum[1][1]/n)<<8) | (sum[1][2]/n);
	slots[s].w = w;
	slots[s].h = h;
	vdp1_upload(SLOT_BASE + s*SLOT_SIZE, (void*)BOX_IMG_ADDR, w*h);
}


// The last covers and spines read, kept in SDRAM: coming back from the box view (which takes
// every cover slot but its own) they go into VRAM again from here, not from the card, which
// left the boxes blank for a moment. 0x22570000-0x22600000 is free while the menu runs (the
// MCU's cover data ends at 0x570000, the grid's thumbs.bin starts at 0x600000); .bss is
// cleared at every start, so after a game or an app (which may use it) it starts empty.
#define CC_ADDR       0x22570000
#define CC_SIZE       0x14100       // a cover (32+SLOT_SIZE) and, at CC_SPINE, its spine
#define CC_SPINE      0xc100
#define CC_SPINE_MAX  0x8000        // 32 + 64x176x2 as read, rounded up
#define CC_NUM        7             // cur-3..cur+3 (the loader keeps cur-2..cur+2)

static struct {
	int game1;                      // game+1; 0 empty
	int box_len, spine_len;         // bytes kept; 0 none
	u32 stamp;
}cc[CC_NUM];
static u32 cc_clock;


static void copy32(u32 dst, u32 src, int len)
{
	u32 *d = (u32*)dst, *e = (u32*)(dst+((len+3)&~3)), *s = (u32*)src;

	while(d<e)
		*d++ = *s++;
}


// The cache entry of `game`; create: else the oldest, emptied for it. -1 none.
static int cc_entry(int game, int create)
{
	int i, old = 0;

	for(i=0; i<CC_NUM; i++){
		if(cc[i].game1==game+1){
			cc[i].stamp = ++cc_clock;
			return i;
		}
		if(cc[i].stamp<cc[old].stamp)
			old = i;
	}
	if(!create)
		return -1;
	cc[old].game1 = game+1;
	cc[old].box_len = cc[old].spine_len = 0;
	cc[old].stamp = ++cc_clock;
	return old;
}


// A good read at BOX_IMG_ADDR (len bytes) into game's entry: the cover (spine 0) or its spine.
static void cc_put(int game, int spine, int len)
{
	int e = cc_entry(game, 1);
	u32 a = CC_ADDR + e*CC_SIZE + ((spine)? CC_SPINE : 0);

	if(len>((spine)? CC_SPINE_MAX : 32+SLOT_SIZE))
		return;
	copy32(a, BOX_IMG_ADDR, len);
	if(spine)
		cc[e].spine_len = len;
	else
		cc[e].box_len = len;
}


// Back to BOX_IMG_ADDR from the cache: the bytes, or 0 if it isn't there.
static int cc_get(int game, int spine)
{
	int e = cc_entry(game, 0);

	if(e<0)
		return 0;
	int len = (spine)? cc[e].spine_len : cc[e].box_len;
	if(len)
		copy32(BOX_IMG_ADDR, CC_ADDR + e*CC_SIZE + ((spine)? CC_SPINE : 0), len);
	return len;
}


// A finished box image read: check it and copy it into slot s. 0 if it isn't usable.
static int take_box(int s, int len)
{
	u8 *h = (u8*)BOX_IMG_ADDR;
	int w, ht;

	if(len<32 || h[0]!='S' || h[1]!='I' || h[2]!='M' || h[3]!='G')
		return 0;
	w  = (h[6]<<8) | h[7];
	ht = (h[8]<<8) | h[9];
	if(w<8 || (w&7) || ht<1 || ht>255 || w*ht*2>SLOT_SIZE || len<32+w*ht*2 || ((h[10]<<8)|h[11])!=1)
		return 0;

	vdp1_upload(SLOT_BASE + s*SLOT_SIZE, (void*)(BOX_IMG_ADDR+32), w*ht);
	slots[s].w = w;
	slots[s].h = ht;
	slots[s].tint_top = (h[13]<<16) | (h[14]<<8) | h[15];
	slots[s].tint_bot = (h[17]<<16) | (h[18]<<8) | h[19];
	return 1;
}


// A finished spine read: halve it into the slot's spine area (every other row, 8 columns
// picked across). 0 if it isn't usable: boxtool's spines are 8..64 wide, so a cover that
// somehow lands here (a read out of step) is turned away rather than drawn as a box-wide edge.
static int take_spine(int s, int len)
{
	u8 *h = (u8*)BOX_IMG_ADDR;
	int w, ht, x, y;

	if(len<32 || h[0]!='S' || h[1]!='I' || h[2]!='M' || h[3]!='G' || ((h[10]<<8)|h[11])!=1)
		return 0;
	w  = (h[6]<<8) | h[7];
	ht = (h[8]<<8) | h[9];
	if(w<8 || w>64 || (w&7) || ht<2 || ht>255 || len<32+w*ht*2)
		return 0;

	int rows = ht/2;
	u16 *src = (u16*)(BOX_IMG_ADDR+32), *dst = src;       // in place: each pixel is read before it's overwritten
	for(y=0; y<rows; y++){
		for(x=0; x<SPINE_W; x++)
			*dst++ = src[(2*y)*w + (2*x+1)*w/(2*SPINE_W)];
	}
	vdp1_upload(SPINE_BASE + s*SPINE_SIZE, src, rows*SPINE_W);
	up_rows = rows;
	slots[s].spine_asp = (h[20]<<8) | h[21];
	if(slots[s].spine_asp==0)
		slots[s].spine_asp = w*4096/ht;
	return 1;
}


static void request_spine(int s)
{
	char path[GSTAT_KEY_MAX+24];
	int len = cc_get(slots[s].game, 1);

	if(len && take_spine(s, len)){
		up_slot = s;                          // (from the cache: no read)
		up_kind = LD_SPINE;
		return;
	}
	strcpy(path, SPINE_DIR);
	list_group_name(slots[s].game, path+strlen(path), GSTAT_KEY_MAX);
	strcpy(path+strlen(path), ".img");
	read_file_start(path, 0, 32+64*176*2, BOX_IMG_ADDR);
	ld_slot = s;
	ld_kind = LD_SPINE;
}


static void request_cover(int s)
{
	ld_slot = s;
	ld_kind = LD_COVER;
	COVER_MAILBOX[0] = 0;
	SS_ARG = slots[s].game | SELECT_ENTER;    // SELECT_ENTER: always resend, even the same cover
	SS_CMD = SSCMD_SELECT;
	ld_start = get_timer();
}


// Advance the cover loader: collect a finished request, or ask for the next missing cover.
// Returns 1 when something changed on screen.
static int loader_tick(void)
{
	static const int order[5] = {0, 1, -1, 2, -2};
	int k;

	// A cover or spine still going into VRAM (only while VDP1 isn't drawing): it shows once it's in.
	if(vdp1_pump())
		return 0;
	if(up_slot>=0){
		int s = up_slot;
		up_slot = -1;
		if(up_kind==LD_SPINE){
			slots[s].spine_h = up_rows;
		}else{
			slots[s].state = 1;
			if(up_kind==LD_BOX)
				request_spine(s);     // its edge when the spine comes
		}
		return 1;
	}

	if(ld_slot>=0 && ld_kind==LD_BOX){
		int len = read_file_poll();
		if(len==-2)
			return 0;
		int s = ld_slot;
		ld_slot = -1;
		if(take_box(s, len)){
			cc_put(slots[s].game, 0, len);
			up_slot = s;
			up_kind = LD_BOX;
			return 0;
		}
		// No box image: try cover.bin, unless it's known to be missing.
		if(covers_ok){
			request_cover(s);
			return 0;
		}
		slots[s].state = 2;
		return 1;
	}

	if(ld_slot>=0 && ld_kind==LD_SPINE){
		int len = read_file_poll();
		if(len==-2)
			return 0;
		int s = ld_slot;
		ld_slot = -1;
		if(take_spine(s, len)){
			cc_put(slots[s].game, 1, len);
			up_slot = s;
			up_kind = LD_SPINE;
		}
		return 0;
	}

	if(ld_slot>=0){
		int flag = COVER_MAILBOX[0];
		if(flag==3 || flag==4){
			if(flag==3){
				convert_cover(ld_slot);
				up_slot = ld_slot;
				up_kind = LD_COVER;
			}else{
				slots[ld_slot].state = 2;
			}
			COVER_MAILBOX[0] = 0;
			COVER_MAILBOX[2] = 0;
			ld_slot = -1;
			ld_timeouts = 0;
			return 1;
		}
		if(flag){
			// A stray background-animation frame; not ours.
			COVER_MAILBOX[0] = 0;
		}
		if(get_timer()-ld_start > (u32)MS2TICK(600)){
			slots[ld_slot].state = 2;
			ld_slot = -1;
			ld_timeouts += 1;
			if(ld_timeouts>=2)
				covers_ok = 0;
			return 1;
		}
		return 0;
	}

	if(ld_freeze)
		return 0;                         // leaving: the box view has the slots

	// Covers in the cache first: they need no MCU, so not even the video's reads hold them up
	// (coming back from the box view, it's reading while the neighbours come back in).
	for(k=0; k<5; k++){
		int p = cur+order[k], e;
		if(p<0 || p>=shelf_num || find_slot(shelf[p])>=0)
			continue;
		if((e = cc_entry(shelf[p], 0))<0 || cc[e].box_len==0)
			continue;
		int s = pick_slot();
		if(s<0)
			return 0;
		slots[s].game = shelf[p];
		slots[s].state = 0;
		slots[s].spine_h = 0;
		slots[s].stamp = ++slot_clock;
		if(take_box(s, cc_get(shelf[p], 0))){
			up_slot = s;
			up_kind = LD_BOX;
			return 0;
		}
		slots[s].game = -1;               // (unusable: read it from the card below)
		cc[e].box_len = 0;
	}

	// One MCU request at a time: not while the video player waits.
	if(video_busy())
		return 0;

	for(k=0; k<5; k++){
		int p = cur+order[k];
		if(p<0 || p>=shelf_num)
			continue;
		int game = shelf[p];
		int s = find_slot(game);
		if(s>=0){
			slots[s].stamp = ++slot_clock;
			continue;
		}

		s = pick_slot();
		if(s<0)
			return 0;
		slots[s].game = game;
		slots[s].state = 0;
		slots[s].spine_h = 0;
		slots[s].stamp = ++slot_clock;

		int len = cc_get(game, 0);
		if(len && take_box(s, len)){
			up_slot = s;                      // (from the cache: no read)
			up_kind = LD_BOX;
			return 0;
		}
		char path[GSTAT_KEY_MAX+24];
		strcpy(path, BOX_DIR);
		list_group_name(game, path+strlen(path), GSTAT_KEY_MAX);
		strcpy(path+strlen(path), ".img");
		read_file_start(path, 0, 32+SLOT_SIZE, BOX_IMG_ADDR);
		ld_slot = s;
		ld_kind = LD_BOX;
		return 0;
	}

	return 0;
}


/******************************************************************************/
// VDP1


// One VDP1 command. v holds the four vertices A, B, C, D as x,y pairs; A..D are the
// texture's top-left, top-right, bottom-right and bottom-left corners.
static void cmd_quad(int n, int ctrl, int pmod, int colr, int srca, int size, int grda, int *v)
{
	vdp1_quad(n, ctrl, pmod, colr, srca, size, grda, v);
}


static void cmd_set(int n, int ctrl, int xa, int ya, int xc, int yc)
{
	int v[8] = {xa, ya, xc, ya, xc, yc, xa, yc};
	cmd_quad(n, ctrl, 0, 0, 0, 0, 0, v);
}


// Reflection shading (Gouraud, per vertex A, B, C, D, 5 bits per channel, 16 = unchanged):
// dark far from the cover, brighter where it touches it. Side covers fade more.
static const u16 gouraud[2][4] = {
	{0x1084, 0x1084, 0x4210, 0x4210},    // center: 4 -> 16
	{0x0842, 0x0842, 0x318c, 0x318c},    // sides:  2 -> 12
};

// Size (px) of the square box a cover is fitted into, and its x offset from the screen
// center, at distance 0, 1, 2 and 3 from the middle.
static const int box_size[4] = {160, 94, 66, 44};
static const int box_off[4]  = {0, 110, 176, 224};

static int lerp(const int *v, int d)
{
	int i = d>>8, f = d&0xff;

	if(i>=3)
		return v[3];
	return v[i] + ((v[i+1]-v[i])*f)/256;
}


// The floor the boxes stand on: a band from the floor line to the bottom of the screen in the
// theme's bar colour, a strip a little lighter at the front, the accent colour along its edge. It
// lies under the reflections, so they land on something solid rather than on the video. Flat
// polygons (a Gouraud band cost VDP1 half as much again). top: its front edge, FLOOR_Y here (the
// box view moves it lower). Commands from n; returns the next.
int car_floor(int n, int top)
{
	u32 bar = theme_rgb(COL_BAR), acc = theme_rgb(COL_ACCENT);       // 0x00BBGGRR
	int r = (bar>>3)&31, g = (bar>>11)&31, b = (bar>>19)&31;

	if(top+8>=fbh)
		return n;
	// Edge to back, each piece below the one before (no pixel drawn twice): VDP1 time is short.
	int x0 = car_xoff, x1 = car_xoff+fbw-1;
	int v[8] = {x0, top+8, x1, top+8, x1, fbh-1, x0, fbh-1};
	cmd_quad(n++, 0x0004, 0x00c0, 0x8000 | (b<<10) | (g<<5) | r, 0, 0, 0, v);
	int f[8] = {x0, top+2, x1, top+2, x1, top+7, x0, top+7};
	r += 2; g += 2; b += 3;
	cmd_quad(n++, 0x0004, 0x00c0, 0x8000 | (((b>31)? 31 : b)<<10) | (((g>31)? 31 : g)<<5) | ((r>31)? 31 : r), 0, 0, 0, f);
	int e[8] = {x0, top, x1, top, x1, top+1, x0, top+1};
	cmd_quad(n++, 0x0004, 0x00c0, 0x8000 | (((acc>>19)&31)<<10) | (((acc>>11)&31)<<5) | ((acc>>3)&31),
			0, 0, 0, e);
	return n;
}


// The floor's colour (the bar colour), 0xRRGGBB: the hint fades into it.
static u32 car_floor_rgb(void)
{
	u32 bar = theme_rgb(COL_BAR);              // 0x00BBGGRR

	return ((bar&0xf8)<<16) | (bar&0xf800) | ((bar>>16)&0xf8);
}


static int sw_offset(int out, int d);


// One box: game `game`, d from the middle (8.8: its place*256 - pos256), moved down by yoff (while
// the shelves switch) or across by car_xoff (the grid sliding in); moving, without its reflection
// (it would leave the floor; and it saves VDP1 time while two screens are drawn). Commands from
// c; returns the next.
static int draw_box(int c, int game, int d, int yoff)
{
	int ad = (d<0)? -d : d, fy = FLOOR_Y + yoff;
	int t = (ad>256)? 256 : ad;      // tilt: 0 in the middle, full from 1 away
	int box = lerp(box_size, ad);
	int off = lerp(box_off, ad);
	int fading = (spread && ad>0);       // a neighbour of a box being opened
	if(fading)
		off += spread*120/256;
	int cx = car_xoff + fbw/2 + ((d<0)? -off : off);
	int dim = (ad>=128)? 2 : 0;          // half-luminance away from the middle
	int hss = (ad>=128)? 0x1000 : 0;     // ... and VDP1's high-speed shrink: every other texel
	int s = find_slot(game);
	int cover = (s>=0 && slots[s].state==1);
	int dw = box*3/4, dh = box;

	if(cover){
		// Tall cases (US long box, 0.65) share a width and the height follows the art. Square
		// ones (JP jewel case) are drawn wider than to scale, or they'd look small next to them.
		dw = box*((slots[s].w*10 >= slots[s].h*9)? BOX_W_SQUARE : BOX_W_PCT)/100;
		dh = dw*slots[s].h/slots[s].w;
		if(dh>box){
			dh = box;
			dw = box*slots[s].w/slots[s].h;
		}
	}
	int flat_w = dw;

	// Turned towards the middle: narrower, and the outer edge shorter than the inner one.
	dw = dw*(256 - (100*t)/256)/256;
	if(dw<2)
		dw = 2;
	int hin  = dh;
	int hout = dh*(256 - (77*t)/256)/256;
	int xl = cx - dw/2, xr = xl + dw - 1;
	int top_in  = fy - hin,  bot_in  = fy - 1;
	int top_out = fy - hin + (hin-hout)/2;
	int bot_out = fy - 1 - (hin-hout)/2;
	int left_is_inner = (d>=0);

	int lt = left_is_inner? top_in  : top_out;
	int lb = left_is_inner? bot_in  : bot_out;
	int rt = left_is_inner? top_out : top_in;
	int rb = left_is_inner? bot_out : bot_in;
	int v[8] = {xl, lt, xr, rt, xr, rb, xl, lb};

	// The case's edge, on the side turned towards the middle. With a spine scan it shows the
	// spine, as thick as the real case; without, a plain edge, thicker for multi-disc games.
	int spine = (cover && slots[s].spine_h)? slots[s].spine_h : 0;
	int thick = flat_w*((list_discs(game)>1)? 40 : 17)/256 * t/256;
	if(spine){
		thick = dh*slots[s].spine_asp/4096;
		if(thick<4)
			thick = 4;
		thick = thick*t/256;
	}
	if(cover && thick>0 && !fading){
		int xi = left_is_inner? xl : xr;
		int xo = left_is_inner? xl-thick : xr+thick;
		int ti = left_is_inner? lt : rt, bi = left_is_inner? lb : rb;
		int to = ti+thick/2, bo = bi-thick/2;
		// Screen-left side first: the spine reads the same way round on either side.
		int xa = left_is_inner? xo : xi, xb = left_is_inner? xi : xo;
		int ta = left_is_inner? to : ti, tb = left_is_inner? ti : to;
		int ba = left_is_inner? bo : bi, bb = left_is_inner? bi : bo;
		int e[8] = {xa, ta, xb, tb, xb, bb, xa, ba};
		// Its reflection, mirrored below each side's own bottom, like the cover's.
		int da = (ba-ta+1)*REFLECT/256, db = (bb-tb+1)*REFLECT/256;
		int r[8] = {xa, ba+da, xb, bb+db, xb, bb+1, xa, ba+1};
		int grd = (GOURAUD_BASE>>3) + ((dim)? 1 : 0);
		if(spine){
			int rows = spine*REFLECT/256, addr = SPINE_BASE + s*SPINE_SIZE;
			if(rows<1)
				rows = 1;
			if(!yoff && !car_xoff)
				cmd_quad(c++, 0x0002, 0x00c0 | hss | (5<<3) | 6, 0, (addr + (spine-rows)*SPINE_W*2)>>3,
						((SPINE_W/8)<<8) | rows, grd, r);
			cmd_quad(c++, 0x0002, 0x00c0 | hss | (5<<3) | ((dim)? 6 : 4), 0, addr>>3,
					((SPINE_W/8)<<8) | spine, (GOURAUD_BASE>>3) + GOURAUD_EDGE, e);
		}else{
			u16 brown = 0x8000 | (5<<10) | (4<<5) | 4;
			if(!yoff && !car_xoff)
				cmd_quad(c++, 0x0004, 0x00c0 | 6, brown, 0, 0, grd, r);
			cmd_quad(c++, 0x0004, 0x00c0 | dim, brown, 0, 0, 0, e);
		}
	}

	if(cover){
		int w = slots[s].w, h = slots[s].h;
		int addr = SLOT_BASE + s*SLOT_SIZE;

		// Reflection: the cover's bottom rows, mirrored below the floor and fading out.
		int rows = h*REFLECT/256;
		if(rows<1)
			rows = 1;
		int lh = (lb-lt+1)*rows/h, rh = (rb-rt+1)*rows/h;
		int r[8] = {xl, lb+lh, xr, rb+rh, xr, rb+1, xl, lb+1};
		if(!fading && !yoff && !car_xoff){
			// the middle one's reflection fades with the spread (table 3)
			int grd = (GOURAUD_BASE>>3) + ((spread)? 3 : (dim)? 1 : 0);
			cmd_quad(c++, 0x0002, 0x00c0 | hss | (5<<3) | 6, 0, (addr + (h-rows)*w*2)>>3,
					((w/8)<<8) | rows, grd, r);
		}

		// Fading neighbours: Gouraud toward black (table 2), plus half-luminance if dimmed.
		cmd_quad(c++, 0x0002, 0x00c0 | hss | (5<<3) | ((fading)? ((dim)? 6 : 4) : dim), 0, addr>>3,
				((w/8)<<8) | h, (fading)? (GOURAUD_BASE>>3)+2 : 0, v);
	}else{
		// No cover (yet): a plain card.
		cmd_quad(c++, 0x0004, 0x00c0 | ((fading)? 4 : dim), 0x8000 | (12<<10) | (6<<5) | 5, 0, 0,
				(fading)? (GOURAUD_BASE>>3)+2 : 0, v);
	}
	return c;
}


// The shelf's places within reach of the middle, farthest first (VDP1 draws in list order), into
// item[] (with their distances, dist[]). Returns how many (up to 7).
static int in_reach(int *item, int *dist)
{
	int i, j, n = 0;

	for(i=0; i<shelf_num; i++){
		int d = i*256 - pos256;
		int ad = (d<0)? -d : d;
		if(ad>=3*256)
			continue;
		for(j=n; j>0 && dist[j-1]<ad; j--){
			item[j] = item[j-1];
			dist[j] = dist[j-1];
		}
		item[j] = i;
		dist[j] = ad;
		n += 1;
		if(n==7)
			break;
	}
	return n;
}


static void build_commands(void)
{
	int item[7], dist[7];
	int i, j, n, c;

	if(!vdp1_list_free())
		return;                        // VDP1 is still drawing the other list: next frame

	n = in_reach(item, dist);

	cmd_set(0, 0x0009, 0, 0, fbw-1, fbh-1);    // system clipping
	cmd_set(1, 0x000a, 0, 0, 0, 0);            // local coordinates 0,0

	c = car_floor(2, FLOOR_Y);
	if(sw_t>=0){
		// switching shelves: the old one's boxes, leaving, under the new one's
		for(j=0; j<sw_n; j++){
			int y = sw_offset(1, sw_d[j]);
			if(y>-SW_FAR && y<SW_FAR)
				c = draw_box(c, sw_game[j], sw_d[j], y);
		}
	}
	for(j=0; j<n; j++){
		int d = item[j]*256 - pos256, y = (sw_t>=0)? sw_offset(0, d) : 0;
		if(y>-SW_FAR && y<SW_FAR)              // not yet on the screen: nothing to draw
			c = draw_box(c, shelf[item[j]], d, y);
	}

	vdp1_list_end(c);              // VDP1 draws it from its next frame

	// Spread shading: neighbours toward black, the middle reflection fading out.
	if(spread){
		int k = 16 - spread*16/256;
		u16 g = (k<<10) | (k<<5) | k;
		for(i=0; i<4; i++)
			VDP1_VRAM16[GOURAUD_BASE/2 + 8 + i] = g;
		u16 near = k, far = 4*k/16;           // the reflection's own 4 -> 16, scaled down
		VDP1_VRAM16[GOURAUD_BASE/2 + 12] = (far<<10) | (far<<5) | far;
		VDP1_VRAM16[GOURAUD_BASE/2 + 13] = (far<<10) | (far<<5) | far;
		VDP1_VRAM16[GOURAUD_BASE/2 + 14] = (near<<10) | (near<<5) | near;
		VDP1_VRAM16[GOURAUD_BASE/2 + 15] = (near<<10) | (near<<5) | near;
	}
}


// Rewrite the command list once per frame (into the list VDP1 isn't drawing; vdp1.c).
static void update_commands(void)
{
	if(cmd_frame==frame)
		return;
	build_commands();
	cmd_frame = frame;
}


// VDP1 on: the carousel's list (carousel 1), or an empty one for another screen to fill (else
// it showed the carousel, its neighbours given away, as grey boxes for a frame or two).
static void vdp1_start(int carousel)
{
	// Back from the box view VDP1 is still drawing the box's last list: kept going, the next list
	// handed over when it's free. Stopped, its lists emptied and started again, it showed a frame
	// with nothing on it, and the case blinked out as it closed (2026-10-27).
	int keep = vdp1_running();

	if(!keep)
		vdp1_run(0);
	VDP1_REG_TVMR = 0;
	VDP1_REG_FBCR = 0;
	VDP1_REG_EWDR = 0;
	VDP1_REG_EWLR = 0;
	VDP1_REG_EWRR = ((320/8)<<9) | (240-1);
	int i;
	for(i=0; i<8; i++){
		VDP1_VRAM16[GOURAUD_BASE/2 + i] = gouraud[i/4][i%4];
	}
	for(i=0; i<4; i++){
		VDP1_VRAM16[GOURAUD_BASE/2 + GOURAUD_EDGE*4 + i] = (12<<10) | (12<<5) | 12;   // a side face: darker
	}
	if(!keep)
		vdp1_lists_init();
	if(carousel)
		build_commands();
	vdp1_run(1);                // draw automatically every frame

	SPCTL = SPCLMD;             // sprite pixels may be RGB
	PRISA = 0x0006;             // sprites below the NBG0 text (7)
}


// Stop VDP1 and hide the sprite layer.
void carousel_reset(void)
{
	PRISA = 0;
	vdp1_run(0);
	VDP1_VRAM16[0] = 0x8000;
}


/******************************************************************************/
// Text


static void draw_center(int y, int color, char *str)
{
	int x = fbw/2 - text_width(str)/2;

	if(x<8)
		x = 8;
	menu_draw_string(x, y, color, str, 8, fbw-9);
}


static void draw_text(void)
{
	char buf[96], name[96];
	static const int mark_color[GSTAT_NUM] = {COL_TEXT, COL_PLAYING, COL_DONE};

	// No top bar (the shelf's name pops in for a moment instead) and no footer bar: two lines on
	// the floor. The hint (bottom right, from 223) stays.
	toast_off();
	mem_save();
	put_box(0, NAME_Y, fbw-1, 222, COL_CLEAR);
	if(shelf_num){
		int game = shelf[cur];
		GSTAT_REC *rec = list_rec(game, 0);
		int st = list_status(game);

		int year = list_year(game);
		char *genre = list_genre(game);
		clean_name(list_title(game), name, sizeof(name), NULL, NULL);
		draw_center(NAME_Y, TEXT_COLOR, name);

		// flag · players · year · genre · (Favorites: the status mark) · plays · favourite mark
		buf[0] = 0;
		if(year)
			snprintf(buf, sizeof(buf), "%d", year);
		if(genre)
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%s", (buf[0])? " · " : "", genre);
		if(shelf_type==SHELF_FAV && rec && rec->status)
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%c%s%c", (buf[0])? " · " : "",
					COL_ESC+mark_color[st], gstat_mark[st], COL_ESC+COL_DIM);
		if(rec && rec->plays)
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%d play%s", (buf[0])? " · " : "", rec->plays,
					(rec->plays==1)? "" : "s");
		playtime_text(list_minutes(list_group(game)), name, sizeof(name));   // (the game's: all discs)
		if(name[0])
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%s%s", (buf[0])? " · " : "", name);
		if(rec && rec->fav)
			snprintf(buf+strlen(buf), sizeof(buf)-strlen(buf), "%c  ◆", COL_ESC+COL_FAV);
		draw_info_row(fbw/2, INFO_Y, 1, list_title(game), 4, list_players(game), 0, buf);
	}
	video_select((shelf_num)? shelf[cur] : -1);

}


// The shelf's name slides in from off the left edge into the top-left corner, stays a moment
// (~1.2 s in all: a clip 0.75 s after a switch fades in under its last part) and slides back
// out. Drawn on NBG0 each frame it moves; going
// out, only the strip it uncovers is erased.
static int ease_out(int t)             // 0..256: fast, then slowing
{
	return 256 - (256-t)*(256-t)/256;
}


// Switching shelves: how far a box is moved down (negative: up). out: the old shelf's (flying
// away: up with Down, down with Up), else the new one's (coming in from the other side); d: its
// place from the middle (8.8), which staggers it.
static int sw_offset(int out, int d)
{
	int t = sw_t - ((d<0)? -d : d)*SW_STAGGER/256 - ((out)? 0 : SW_IN);

	if(t<0)
		t = 0;
	if(t>SW_FRAMES)
		t = SW_FRAMES;
	int k = t*256/SW_FRAMES;
	if(out)
		return -sw_dir*SW_FAR*k*k/65536;               // accelerating away
	return sw_dir*SW_FAR*(256-ease_out(k))/256;       // slowing into place
}


static void set_shelf(int type);


// Up/Down: the next shelf with games that way. The old one's boxes in reach are kept to fly off.
static void switch_shelf(int dir)
{
	int item[7], dist[7], j;

	sw_n = in_reach(item, dist);
	for(j=0; j<sw_n; j++){
		sw_game[j] = shelf[item[j]];
		sw_d[j] = item[j]*256 - pos256;
	}
	sw_dir = dir;
	sw_t = 0;
	set_shelf(next_shelf(shelf_type, dir));
}


static void pop_start(void)
{
	pop_t = 0;
}


static void pop_step(void)
{
	char buf[48];
	int s, k = 0, n = 0;

	if(pop_t<0)
		return;
	for(s=0; s<SHELF_NUM; s++){                // its place among the shelves with games
		if(shelf_count[s]){
			n += 1;
			if(s<=shelf_type)
				k += 1;
		}
	}
	if(n>1)
		snprintf(buf, sizeof(buf), "%s  %d/%d  ▲▼", shelf_name[shelf_type], k, n);
	else
		snprintf(buf, sizeof(buf), "%s", shelf_name[shelf_type]);
	int w = text_width(buf) + 20, t = pop_t++, r;
	if(t<POP_IN)
		r = w*ease_out((t+1)*256/POP_IN)/256;
	else if(t<POP_IN+POP_HOLD)
		r = w;
	else if(t<POP_IN+POP_HOLD+POP_OUT)
		r = w - w*(t+1-POP_IN-POP_HOLD)*(t+1-POP_IN-POP_HOLD)/(POP_OUT*POP_OUT);
	else
		r = 0;
	if(r<pop_r)
		put_box(r, 0, pop_r-1, 19, COL_CLEAR);
	if(r>0 && r!=pop_r){
		put_box(0, 0, r-1, 18, COL_BAR);
		put_hline(19, 0, r-1, COL_ACCENT);
		put_box(r-1, 0, r-1, 19, COL_ACCENT);
		menu_draw_string(r-w+10, 2, BAR_COLOR(COL_TITLE), buf, 0, r-3);
	}
	pop_r = r;
	if(r==0 && t>=POP_IN)
		pop_t = -1;
}


// A message over the bottom of the screen; ms 0 = until the screen changes.
static void car_message(char *msg, int ms)
{
	toast_show(msg, ms);
}


/******************************************************************************/
// Backdrop tinted with the selected game's cover colours


static int bd_cur[6];   // current top R,G,B and bottom R,G,B, 8-bit <<4

static void bd_unpack(int *v, u32 top, u32 bottom)
{
	v[0] = ((top>>16)&0xff)<<4;     v[1] = ((top>>8)&0xff)<<4;     v[2] = (top&0xff)<<4;
	v[3] = ((bottom>>16)&0xff)<<4;  v[4] = ((bottom>>8)&0xff)<<4;  v[5] = (bottom&0xff)<<4;
}


// a*ka/256 + b*kb/256, per channel
static u32 mix(u32 a, int ka, u32 b, int kb)
{
	u32 out = 0;
	int sh;

	for(sh=0; sh<24; sh+=8){
		int v = (((a>>sh)&0xff)*ka + ((b>>sh)&0xff)*kb)/256;
		out |= ((v>255)? 255 : v)<<sh;
	}
	return out;
}


// Move the backdrop a step towards the selected game's colours. Call once per frame.
static void backdrop_step(void)
{
	u32 top = BACKDROP_TOP, bottom = BACKDROP_BOTTOM;
	int tgt[6], k, changed = 0;

	if(shelf_num){
		int s = find_slot(shelf[cur]);
		if(s>=0 && slots[s].state==1){
			// Dark versions of the cover's colours, with a little of the theme kept in.
			top    = mix(slots[s].tint_top, 90, BACKDROP_TOP, 60);
			bottom = mix(slots[s].tint_bot, 40, BACKDROP_BOTTOM, 60);
		}
	}
	bd_unpack(tgt, top, bottom);

	for(k=0; k<6; k++){
		int diff = tgt[k]-bd_cur[k];
		if(diff){
			int step = diff/6;
			if(step==0)
				step = (diff>0)? 1 : -1;
			bd_cur[k] += step;
			changed = 1;
		}
	}
	if(changed){
		theme_backdrop_rgb(((bd_cur[0]>>4)<<16) | ((bd_cur[1]>>4)<<8) | (bd_cur[2]>>4),
				((bd_cur[3]>>4)<<16) | ((bd_cur[4]>>4)<<8) | (bd_cur[5]>>4));
	}
}


/******************************************************************************/


// Per-frame work while idle: animation, backdrop, cover loading, VDP1 command list.
static void car_tick(void)
{
	int vb = TVSTAT&VBLANK;
	int target = cur*256;

	if(vb && !last_vb){
		frame += 1;
		if(pos256!=target){
			int step = (target-pos256)/3;
			if(step==0)
				step = (target>pos256)? 1 : -1;
			pos256 += step;
			if((target-pos256)<4 && (pos256-target)<4)
				pos256 = target;
		}
		backdrop_step();
		pop_step();
		if(sw_t>=0 && ++sw_t > SW_IN + SW_FRAMES + 3*SW_STAGGER)
			sw_t = -1;                     // every box landed
	}
	last_vb = vb;

	loader_tick();
	video_tick(ld_slot<0 && up_slot<0 && !ld_freeze);   // a box going into VRAM asks for its spine next
	update_commands();
}


// car_tick() plus the hint and toasts: while the carousel itself waits for input.
static void car_idle(void)
{
	car_tick();
	hint_tick();
	if(toast_tick())
		draw_text();
}


static void loader_wait(void);


static void car_show(void)
{
	ld_freeze = 0;
	grid_slots = 0;                         // the grid's are the carousel's again
	grid_hold = -1;
	memset((void*)VDP2_VRAM, 0, 512*240);   // NBG0 text layer
	vdp2_win0(-1, 0, 0, 0, 0, 0);
	PRINA = 0x0707;
	CCCTL = 0x0000;
	BGON  = 0x0001;                         // the cover layer (NBG1) isn't used here
	bd_unpack(bd_cur, BACKDROP_TOP, BACKDROP_BOTTOM);
	theme_backdrop();
	vdp1_start(1);
	draw_text();
	pop_r = 0;                              // NBG0 was cleared
	video_yshift(VID_SHIFT);
	hint_fade_to = car_floor_rgb();
}


static void car_hide(void)
{
	hint_fade_to = BACKDROP_BOTTOM;
	loader_wait();
	carousel_reset();
	theme_backdrop();
	nbg1_on();
}


/******************************************************************************/
// For the grid view (grid.c)


// The carousel's floor and boxes, xoff px across, as VDP1 commands from c (into the grid's list
// while it slides in or out). Returns the next.
int car_draw(int c, int xoff)
{
	int item[7], dist[7], j, n = in_reach(item, dist);

	car_xoff = xoff;
	c = car_floor(c, FLOOR_Y);
	for(j=0; j<n; j++)
		c = draw_box(c, shelf[item[j]], item[j]*256 - pos256, 0);
	car_xoff = 0;
	return c;
}


// VRAM for the grid: n cover slots not on screen (their covers reload when the carousel comes
// back), their offsets into off. Returns how many (the carousel's own on-screen ones stay).
int car_grid_vram(u32 *off, int n)
{
	int i, k = 0;

	loader_wait();
	grid_slots = 0;
	for(i=0; i<SLOT_NUM && k<n; i++){
		if((slots[i].game>=0 && on_screen(slots[i].game)) || i==grid_hold)
			continue;
		slots[i].game = -1;
		grid_slots |= 1<<i;
		off[k++] = SLOT_BASE + i*SLOT_SIZE;
	}
	return k;
}


// The grid is about to slide back to the carousel: put the covers it will show (cur-2..cur+2)
// into VRAM first, while the grid stays on screen (not into the grid's slots). After a box view
// from the grid took every slot, they came in during the slide as grey boxes. From the cover
// cache this takes a frame or two each; at most 0.7 s.
void car_grid_preload(void)
{
	u32 start = get_timer();
	int p, k, done;

	ld_freeze = 0;
	while(get_timer()-start < (u32)MS2TICK(700)){
		loader_tick();
		done = (ld_slot<0 && up_slot<0);
		for(p=cur-2; p<=cur+2; p++){
			if(p<0 || p>=shelf_num)
				continue;
			k = find_slot(shelf[p]);
			if(k<0 || slots[k].state==0)
				done = 0;
		}
		if(done)
			break;
	}
	ld_freeze = 1;
}


// From the grid: game's front into a cover slot the grid didn't borrow (VDP1 is drawing the grid
// from those), from the cover cache or the card, unless it's in one already. 1 with *t (its
// VRAM, size) when it has one. Blocking: the MCU must be free (no read of the grid's going).
int car_grid_front(int game, VDP1_TEX *t)
{
	char path[GSTAT_KEY_MAX+24];
	int s = find_slot(game);

	if(s<0 || slots[s].state!=1){
		for(s=0; s<SLOT_NUM-1 && (grid_slots&(1<<s)); s++)
			;
		slots[s].game = -1;
		strcpy(path, BOX_DIR);
		list_group_name(game, path+strlen(path), GSTAT_KEY_MAX);
		strcpy(path+strlen(path), ".img");
		int len = cc_get(game, 0);             // the cache, else the card
		int got = len && take_box(s, len);
		if(!got){
			len = read_file(path, 0, 32+SLOT_SIZE, (void*)BOX_IMG_ADDR);
			got = take_box(s, len);
			if(got)
				cc_put(game, 0, len);
		}
		if(!got)
			return 0;
		vdp1_flush();
		slots[s].game = game;
		slots[s].state = 1;
		slots[s].spine_h = 0;
	}
	t->addr = SLOT_BASE + s*SLOT_SIZE;
	t->w = slots[s].w;
	t->h = slots[s].h;
	grid_hold = s;
	return 1;
}


// The next box view starts from the grid's cell rect (x, y, w, h) rather than the carousel.
void car_box_from(int *rect)
{
	box_from = rect;
}


/******************************************************************************/
// For the box view (boxview.c)


// Hand the cover cache to the box view: finish the loader's request, keep only `game`'s cover,
// and list the other slots' VRAM offsets in free_off (up to SLOT_NUM). Returns 1 with *front
// set when the game has a cover, else 0. The video keeps playing.
// Animate the neighbours' spread to `target` over `frames` frames.
static void spread_to(int target, int frames)
{
	int k, from = spread;

	for(k=1; k<=frames; k++){
		u32 start = get_timer();
		spread = from + (target-from)*k/frames;
		// to the next vblank, the loader going meanwhile (coming back from the box view, the
		// covers it took go in during the spread, not once per frame)
		while(TVSTAT&VBLANK)
			if(!ld_freeze)
				loader_tick();
		while((TVSTAT&VBLANK)==0)
			if(!ld_freeze)
				loader_tick();
		while((VDP1_REG_EDSR&0x0002)==0 && get_timer()-start < (u32)MS2TICK(40))
			;
		build_commands();
		video_tick(0);
	}
}


int car_box_begin(int game, VDP1_TEX *front, u32 *free_off, int *free_num, int *rect)
{
	u32 start = get_timer();
	int i, s;

	ld_freeze = 1;
	keep_n = 0;
	while((ld_slot>=0 || up_slot>=0) && get_timer()-start < (u32)MS2TICK(1500)){
		loader_tick();
		video_tick(0);
	}
	vdp1_flush();
	up_slot = -1;
	if(ld_slot>=0){
		slots[ld_slot].game = -1;
		ld_slot = -1;
	}
	if(box_from){
		// From the grid: its front into a slot now (the grid shows only a small one), and the box
		// starts from its cell, the floor coming up from the bottom.
		// The grid's thumbnails, shot and video are in slots it borrowed, which VDP1 is still
		// drawing from: the front goes into one it didn't (the carousel's, not on screen now),
		// and nothing else is written until VDP1 has left the grid's list (below).
		VDP1_TEX ft;
		car_grid_front(game, &ft);             // (the grid's zoom has it in already)
		for(i=0; i<5; i++)
			rect[i] = (i<4)? box_from[i] : fbh;
		box_from = NULL;

		// Hand-over: the grid's text goes, and VDP1 draws only this front in the grid's cell (or
		// nothing, without one); once VDP1 has left the grid's list, its slots may be written.
		toast_off();
		memset((void*)VDP2_VRAM, 0, 512*240);
		int v0[8] = {0, 0, fbw-1, 0, fbw-1, fbh-1, 0, fbh-1}, v1[8] = {0}, n = 2;
		u32 t = get_timer();
		while(!vdp1_list_free() && get_timer()-t < (u32)MS2TICK(60))
			;
		vdp1_quad(0, 0x0009, 0, 0, 0, 0, 0, v0);       // system clipping
		vdp1_quad(1, 0x000a, 0, 0, 0, 0, 0, v1);       // local coordinates 0,0
		s = find_slot(game);
		if(s>=0 && slots[s].state==1){
			int x = rect[0], y = rect[1], w = rect[2], h = rect[3];
			int v[8] = {x, y, x+w-1, y, x+w-1, y+h-1, x, y+h-1};
			vdp1_quad(n++, 0x0002, 0x00c0 | 0x0400 | (5<<3), 0, (SLOT_BASE + s*SLOT_SIZE)>>3,
					((slots[s].w/8)<<8) | slots[s].h, 0, v);
		}
		vdp1_list_end(n);
		t = get_timer();
		while(!vdp1_list_free() && get_timer()-t < (u32)MS2TICK(60))
			;

		*free_num = 0;
		for(i=0; i<SLOT_NUM; i++){
			if(slots[i].game==game && slots[i].state==1)
				continue;
			slots[i].game = -1;
			free_off[(*free_num)++] = SLOT_BASE + i*SLOT_SIZE;
		}
		s = find_slot(game);
		if(s>=0){
			front->addr = SLOT_BASE + s*SLOT_SIZE;
			front->w = slots[s].w;
			front->h = slots[s].h;
			return 1;
		}
		return 0;
	}
	spread_to(256, 8);                     // (12 until 2026-10-25: quicker into the box view)
	// The carousel's text goes: the box view writes its own lines lower on the band, and the
	// shelf's tab mustn't stay half-way in.
	hint_off();
	memset((void*)VDP2_VRAM, 0, 512*240);
	pop_t = -1;
	pop_r = 0;

	// Where the box stands in the middle of the carousel: the box view starts from there.
	s = find_slot(game);
	int box = box_size[0], dw = box*3/4, dh = box;
	if(s>=0 && slots[s].state==1){
		dw = box*((slots[s].w*10 >= slots[s].h*9)? BOX_W_SQUARE : BOX_W_PCT)/100;
		dh = dw*slots[s].h/slots[s].w;
		if(dh>box){
			dh = box;
			dw = box*slots[s].w/slots[s].h;
		}
	}
	rect[0] = fbw/2 - dw/2;
	rect[1] = FLOOR_Y - dh;
	rect[2] = dw;
	rect[3] = dh;
	rect[4] = FLOOR_Y;                      // where the floor starts

	// The slots for the box view; the two neighbours' last, still holding their covers: the box
	// view tells how many it took (car_box_used()), and those it left are on screen at once
	// when the carousel comes back (from the cache they'd still need an upload in VDP1's idle
	// time, a frame or more each: grey boxes while the carousel came back).
	int nb[2], k;
	nb[0] = (cur>0)? find_slot(shelf[cur-1]) : -1;
	nb[1] = (cur<shelf_num-1)? find_slot(shelf[cur+1]) : -1;
	for(k=0; k<2; k++){
		if(nb[k]==s || (nb[k]>=0 && slots[nb[k]].state!=1))
			nb[k] = -1;
	}
	*free_num = 0;
	for(i=0; i<SLOT_NUM; i++){
		if(i==s || i==nb[0] || i==nb[1])
			continue;
		slots[i].game = -1;
		free_off[(*free_num)++] = SLOT_BASE + i*SLOT_SIZE;
	}
	keep_n = 0;
	for(k=0; k<2; k++){
		if(nb[k]>=0){
			keep_slot[keep_n] = nb[k];
			keep_at[keep_n++] = *free_num;
			free_off[(*free_num)++] = SLOT_BASE + nb[k]*SLOT_SIZE;
		}
	}
	if(s>=0 && slots[s].state==1){
		front->addr = SLOT_BASE + s*SLOT_SIZE;
		front->w = slots[s].w;
		front->h = slots[s].h;
		return 1;
	}
	return 0;
}


// The box view took the first n of car_box_begin()'s slots: a neighbour's among them is gone.
void car_box_used(int n)
{
	int k;

	for(k=0; k<keep_n; k++){
		if(keep_at[k]<n)
			slots[keep_slot[k]].game = -1;
	}
}


// The box view used all of VDP1 VRAM (the manual reader): the neighbours' covers too.
void car_box_lost(void)
{
	int k;

	for(k=0; k<keep_n; k++)
		slots[keep_slot[k]].game = -1;
	keep_n = 0;
}


// Back from the box view (or its Settings/About): the carousel's sprites and text come back,
// and the covers it gave away reload.
void car_box_end(void)
{
	video_yshift(VID_SHIFT);
	ld_freeze = 0;
	memset((void*)VDP2_VRAM, 0, 512*240);   // the box view's text
	vdp1_start(1);
	draw_text();
	spread_to(0, 12);
	build_commands();
}


// VDP1 back on after a screen that turned it off (the box view's Settings and About).
void car_vdp1_on(void)
{
	vdp1_start(0);
}


// Wait (up to ~1.5 s) for the covers on screen, so they appear together.
static void preload(void)
{
	u32 start = get_timer();

	while(get_timer()-start < (u32)MS2TICK(1500)){
		loader_tick();
		if(ld_slot<0){
			int p, missing = 0;
			for(p=cur-1; p<=cur+1; p++){
				if(p>=0 && p<shelf_num && find_slot(shelf[p])<0)
					missing = 1;
			}
			if(!missing || !covers_ok)
				break;
		}
	}
}


// Shelf `type`, on the game it was last on (if it's still there).
static void set_shelf(int type)
{
	int i;

	build_shelf(type);
	cur = 0;
	if(mem->magic==CAR_MEM_MAGIC){
		for(i=0; i<shelf_num; i++){
			if(shelf[i]==mem->game[type])
				cur = i;
		}
	}
	pos256 = cur*256;
	pop_start();
}


// Remember where the carousel is (each time the selection or the shelf changes).
static void mem_save(void)
{
	int t;

	if(mem->magic!=CAR_MEM_MAGIC){
		mem->magic = CAR_MEM_MAGIC;
		for(t=0; t<SHELF_NUM; t++)
			mem->game[t] = -1;
	}
	mem->shelf = shelf_type;
	mem->game[shelf_type] = (shelf_num)? shelf[cur] : -1;
}


// Recount and rebuild the shelves after the Settings menu, keeping the cursor on `game`
// if it's still there. Moves on to the next shelf when this one emptied. Returns 0 if all are
// empty.
static int refresh_shelves(int game)
{
	int i, old = cur;

	if(count_shelves()==0)
		return 0;
	build_shelf((shelf_count[shelf_type])? shelf_type : next_shelf(shelf_type, 1));

	cur = (old<shelf_num)? old : shelf_num-1;
	for(i=0; i<shelf_num; i++){
		if(shelf[i]==game){
			cur = i;
			break;
		}
	}
	pos256 = cur*256;
	return 1;
}


int carousel_available(void)
{
	return count_shelves();
}


// Stop the video and let outstanding cover/video requests finish, before the next MCU
// command or screen change. car_show() allows new requests again.
static void loader_wait(void)
{
	u32 start = get_timer();

	ld_freeze = 1;
	video_select(-1);
	while((ld_slot>=0 || up_slot>=0 || video_busy()) && get_timer()-start < (u32)MS2TICK(1500)){
		loader_tick();
		video_tick(0);
	}
	vdp1_flush();
}


// slid: back from the grid, which slid the carousel back onto the screen (no fade).
int carousel_run(int slid)
{
	u32 ctrl;
	int retv;

	if(count_shelves()==0)
		return CAR_EMPTY;

	// The fade also gives cover requests from the boot menu time to finish; then
	// drop their answer so it can't be taken for one of ours.
	if(!slid)
		screen_fade(1);
	COVER_MAILBOX[0] = 0;
	if(ld_slot>=0)
		slots[ld_slot].game = -1;
	ld_slot = -1;
	vdp1_flush();
	up_slot = -1;
	sfx_init();
	// the shelf it was last on (also after a game), else the first with games
	if(mem->magic==CAR_MEM_MAGIC && mem->shelf>=0 && mem->shelf<SHELF_NUM && shelf_count[mem->shelf])
		set_shelf(mem->shelf);
	else
		set_shelf(next_shelf(SHELF_NUM-1, 1));
	car_show();
	preload();
	build_commands();
	if(!slid)
		screen_fade(0);
	hint_show();

	while(1){
		ctrl = conio_getc();
		if(ctrl==0){
			car_idle();
			continue;
		}

		if(BUTTON_DOWN(ctrl, PAD_START)){
			// Controls; the carousel keeps animating underneath.
			controls_popup(CAR_HELP, car_tick);
			draw_text();
			continue;
		}

		if(BUTTON_DOWN(ctrl, PAD_LEFT) && cur>0){
			cur -= 1;
			sfx_play(SFX_MOVE);
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_RIGHT) && cur<shelf_num-1){
			cur += 1;
			sfx_play(SFX_MOVE);
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_LT) && cur>0){
			cur = (cur>5)? cur-5 : 0;
			sfx_play(SFX_MOVE);
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_RT) && cur<shelf_num-1){
			cur = (cur+5<shelf_num)? cur+5 : shelf_num-1;
			sfx_play(SFX_MOVE);
			draw_text();
		}else if((BUTTON_DOWN(ctrl, PAD_UP) || BUTTON_DOWN(ctrl, PAD_DOWN))
				&& next_shelf(shelf_type, 1)!=shelf_type && sw_t<0){
			switch_shelf((BUTTON_DOWN(ctrl, PAD_DOWN))? 1 : -1);
			sfx_play(SFX_SHELF);
			draw_text();
		}else if(BUTTON_DOWN(ctrl, PAD_A)){
			// Open the box: its discs, front and back. Only back here if no game started.
			sfx_play(SFX_CLICK);
			retv = box_view(shelf[cur]);
			if(!refresh_shelves(shelf[cur])){
				car_hide();
				return CAR_EMPTY;
			}
			car_box_end();
			if(screen_is_dark())
				screen_fade(0);               // a launch that failed after the flash
			if(retv<0){
				char buf[40];
				sprintf(buf, "Game start failed! %d", retv);
				car_message(buf, 2500);
			}
		}else if(BUTTON_DOWN(ctrl, PAD_C)){
			// Quick play, without opening the box.
			int game = shelf[cur];

			sfx_play(SFX_OK);
			car_message("Starting game...", 0);
			loader_wait();
			retv = launch_game(game);

			// Only back here if the game didn't start.
			car_show();
			char buf[40];
			sprintf(buf, "Game start failed! %d", retv);
			car_message(buf, 2500);
		}else if(BUTTON_DOWN(ctrl, PAD_Z)){
			// Settings (Z, as in the grid and the box view): a pop-up over the carousel, which keeps
			// moving underneath. A choice is
			// carried out with the MCU free (loader_wait() also stops the video), then the shelves
			// are built again: the game may have left or joined one.
			sfx_play(SFX_OPEN);
			int game = shelf[cur];
			int opt = game_settings(game, car_tick);

			draw_text();
			if(opt>=0){
				loader_wait();
				retv = settings_apply(game, opt);
				screen_fade(1);
				if(!refresh_shelves(game)){
					car_hide();
					return CAR_EMPTY;
				}
				car_show();
				build_commands();
				if(retv<0)
					car_message("Could not save status.txt!", 2500);
				screen_fade(0);
			}
		}else if(BUTTON_DOWN(ctrl, PAD_X)){
			// About page (X), full width on the plain menu screen.
			int game = shelf[cur];

			sfx_play(SFX_OPEN);
			loader_wait();
			screen_fade(1);
			carousel_reset();
			theme_backdrop();
			about_show(game, 16, fbw-17, 1);

			screen_fade(1);
			car_show();
			build_commands();
			screen_fade(0);
		}else if(BUTTON_DOWN(ctrl, PAD_Y)){
			// The grid: it slides the carousel off to the left (still drawn, from car_draw()).
			sfx_play(SFX_OPEN);
			loader_wait();
			video_select(-1);
			hint_off();
			return CAR_LIST;
		}else if(BUTTON_DOWN(ctrl, PAD_B)){
			sfx_play(SFX_BACK);
			screen_fade(1);
			car_hide();
			return CAR_BACK;
		}
	}
}


/******************************************************************************/

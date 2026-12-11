/*
 * The Achievements app: /SAROO/APPS/achievements.bin (Firm_Saturn/app_api.h v2;
 * devdocs/12-achievements.md, and the design in devdocs/13-achievements-menu.md). The user's
 * RetroAchievements, earned on the Saturn by the cartridge while games ran: the games with a
 * set on the card (/SAROO/ra/index.txt, from tools/ratool), each one's achievements
 * (/SAROO/ra/<game>.txt) with their badges (<game>.bdg), which of them the user has (the MCU's
 * /SAROO/achievements.txt, or /SAROO/users/<id>/achievements.txt for a user other than u0),
 * and how the user played each game (their status.txt: plays, time, favourite).
 *
 * The grid's frame (grid.c): a tab top-left naming the page, L and R turning the pages, the
 * position dim at the top right, a list on the left, a framed panel on the right with a
 * picture and facts 15 px apart. The pages: Overview (the user's card: picture, name, points,
 * games beaten and mastered, the latest achievements), the games played and the other game
 * lists, History (every unlock, newest first). A on a game opens its achievements, paged All /
 * Unlocked / Locked / by type, with a completion bar in the top strip; A on an achievement
 * opens its details as a screen (no tab: B leaves). X is the grid's Sort & Filter pop-up, Y
 * the diagnostics of the last game, Start the controls.
 *
 * Drawing: the text layer (NBG0, above the sprites with colour calculation on, so a selection
 * bar lets a picture show through it) for words, bars and frames; VDP1 for the pictures and
 * the panel's and card's fills (under the text, as the grid does). A game's "beaten" follows
 * RA: every progression achievement and, when the set has any, one win condition; a mastered
 * game isn't counted as beaten too.
 */

#include "main.h"
#include "vdp2.h"
#include "app_api.h"
#include "profile.h"

static const APP_API *A;
static PROFILE_REC *rec = (PROFILE_REC*)PROFILE_REC_ADDR;

// the files
#define INDEX_FILE     "/SAROO/ra/index.txt"
#define SET_DIR        "/SAROO/ra"
#define ICON_FILE      "/SAROO/ra/icons.bin"
#define SHOT_DIR       "/SAROO/box/shot"
#define PROFILES_FILE  "/SAROO/users/profiles.txt"
#define HIDDEN_FILE    "/SAROO/users/hidden.txt"
#define AVATAR_DIR     "/SAROO/users/avatars"

#define GAMES_MAX      256
#define ACH_MAX        12288         // the pool: every parsed set's achievements (the card's 170
                                     // sets have 8,621: 4096 until 2026-10-29, full after ~90 games)
#define UNLOCK_MAX     4096
#define LIST_MAX       4096

// cartridge SDRAM, the app's (0x22400000-0x22800000)
#define TXT_INDEX      0x22400000    // index.txt as read (64 KB)
#define TXT_INDEX_MAX  0x10000
#define TXT_UNLOCK     0x22410000    // the user's unlock file (192 KB)
#define TXT_UNLOCK_MAX 0x30000
#define TXT_STATUS     0x22440000    // the user's status.txt (64 KB)
#define TXT_STATUS_MAX 0x10000
#define TXT_PROFILES   0x22450000    // profiles.txt (16 KB)
#define TXT_PROFILES_MAX 0x4000
#define TXT_HIDDEN     0x22458000    // hidden.txt (16 KB), for a user who isn't an admin
#define TXT_HIDDEN_MAX 0x4000
#define SET_BUF        0x2245C000    // a set file as read, SET_CHUNK at a time (to 0x2247C000)
#define SET_CHUNK      0x20000       // (the longest line on the card is 33.7 KB)
#define ARENA          0x22480000    // the parsed sets' titles and descriptions (3 MB; the card's
#define ARENA_END      0x22780000    // 142 sets of 2026-10-28 had 590 KB of them, in 4.3 MB of files)
#define SET_ROOM_ACH   1024          // what a set may need, else sets_drop() first (the
#define SET_ROOM_TEXT  0x40000       // biggest has 331 achievements, ~110 bytes of text each)
// the pictures as read: vdp1_upload() copies from them later, in chunks between VDP1's frames,
// so each has a buffer of its own (one shared buffer blended the icons, 2026-10-27)
#define PIC_SDRAM      0x22780000    // PIC_SLOTS of 4608 bytes
#define SHOT_SDRAM     0x227A0000    // 12,832 bytes
#define AVATAR_SDRAM   0x227B0000    // 18,464 bytes
// A file's header is read here, never into a buffer on the stack: the menu's stack is in the
// cartridge at a cached address, which read_file() hands to the MCU as it is, so the MCU's bytes
// land in memory while the SH-2 reads its stale cache (icons and badges came and went between
// builds, 2026-10-27). SDRAM at 0x22xxxxxx is uncached.
#define HDR_SDRAM      0x227C0000    // 512 bytes
#define TXT_REWRITE    0x227C1000    // the unlock file as rewritten with points (unlocks_upgrade())
#define TXT_REWRITE_MAX 0x3E000      // ... to 0x227FF000

// VDP1 VRAM (the menu's command lists end at 0x1000)
#define PIC_VRAM       0x1000        // PIC_SLOTS 48x48 RGB555 pictures: badges, locked badges, icons
#define PIC_SLOTS      24
#define PIC_W          48
#define PIC_PIX        (PIC_W*PIC_W)
#define PIC_BYTES      (PIC_PIX*2)
#define PIC_HDR        16
#define PIC_ICON       0
#define PIC_BADGE      1
#define PIC_LOCKED     2
#define SHOT_VRAM      0x1C000       // the gameplay shot, 128x96 8-bit
#define SHOT_W         128
#define SHOT_H         96
#define SHOT_CRAM      ((volatile u32*)VDP2_CRAM + 512)   // its palette: sprite colour bank 0x200
#define AVATAR_VRAM    0x1F000       // the user's picture, 96x96 RGB555
#define AVATAR_W       96
#define VIDEO_VRAM     0x24000       // the video snap's two frames (the player's VBOX_BYTES apart; 48 KB kept)

// the layout (grid.c's)
#define LIST_X         3
#define LIST_R         169
#define LIST_TOP       24
#define PANEL_X        174
#define PANEL_R        313
#define PANEL_T        24
#define PANEL_B        235
#define PIC_X          180
#define PIC_Y          29
#define TEXT_X         180
#define TEXT_Y         129
#define LINE_H         15
#define TEXT_RB        (PANEL_R-6)
#define TEXT_W         (TEXT_RB-TEXT_X)
#define GROW_H         42            // a game's row: the icon at 32 px, three lines; five on screen
#define GROWS          5
#define AROW_H         30            // an achievement's row: the badge at 26 px, two lines; seven
#define AROWS          7
#define OROW_H         30            // the overview's latest achievements
#define OROWS          3
#define OROW_TOP       138

#define DIM_COLOR      ((COL_DIM<<4)|COL_CLEAR)
#define TITLE_COLOR    ((COL_TITLE<<4)|COL_CLEAR)
#define ESC(c)         (COL_ESC+(c))
#define RA_CUP         "\xee\x80\x80"   // U+E000: the points mark, before every points figure (devdocs/14)

// the pages
enum {PG_OVERVIEW, PG_PLAYED, PG_ALL, PG_PROGRESS, PG_BEATEN, PG_MASTERED, PG_NEW, PG_FAV, PG_HISTORY, PG_NUM};
static char *page_name[PG_NUM] = {"Overview", "Played", "All with sets", "In progress", "Beaten", "Mastered",
                                  "Not started", "Favourites", "History"};
// the games' sorts
enum {SORT_RECENT, SORT_TITLE, SORT_COMPLETION, SORT_POINTS, SORT_TIME, SORT_NUM};
static char *sort_name[SORT_NUM] = {"Recently played", "Title", "Completion", "Points", "Time played"};
// the history's
enum {HSORT_RECENT, HSORT_POINTS, HSORT_NUM};
static char *hsort_name[HSORT_NUM] = {"Most recent", "Points, high first"};
// a game's pages and sorts
enum {GP_ALL, GP_UNLOCKED, GP_LOCKED, GP_PROG, GP_WIN, GP_MISS, GP_NUM};
static char *gpage_name[GP_NUM] = {"All", "Unlocked", "Locked", "Progression", "Win conditions", "Missable"};
enum {GSORT_SET, GSORT_UNLOCKED, GSORT_POINTS, GSORT_RECENT, GSORT_NUM};
static char *gsort_name[GSORT_NUM] = {"Set order", "Unlocked first", "Points, high first", "Most recent"};
// an achievement's type (the set file's fourth field)
enum {TYPE_NONE, TYPE_PROG, TYPE_WIN, TYPE_MISS};
static char *type_name[4] = {"", "Progression", "Win condition", "Missable"};

#define UPDOWN   "\xe2\x96\xb2\xe2\x96\xbc"
#define HELP_OVERVIEW UPDOWN "\tChoose\nA\tDetails\nL / R\tPage\nZ\tNavigate to this game\nY\tLast game\nB\tMain menu"
#define HELP_GAMES    UPDOWN "\tMove\nA\tOpen the game\nL / R\tPage\nX\tSort & Filter\nZ\tNavigate to this game\nY\tLast game\nB\tMain menu"
#define HELP_HISTORY  UPDOWN "\tMove\nA\tDetails\nL / R\tPage\nX\tSort & Filter\nZ\tNavigate to this game\nY\tLast game\nB\tMain menu"
#define HELP_GAME     UPDOWN "\tMove\nA\tDetails\nL / R\tPage\nX\tSort & Filter\nZ\tNavigate to this game\nB\tBack"
#define HELP_DETAILS  "B\tBack"

typedef struct {
	char *name, *title;              // the key (the folder cut at " (Disc "), RA's title
	int id, count, points;
	u32 hash;
	int icon;                        // its line in index.txt: its icon in icons.bin
	int unlocked, earned;            // the user's: achievements, points
	int plays, minutes, order, fav, played;   // from status.txt (order: the launch order, 0 never)
	int first, num;                  // its achievements in the pool (first -1: not parsed, -2: no file)
	int prog, prog_done, win, win_done, miss, miss_locked;
	int beaten, mastered;
	int bdg_count, bdg_ver;          // its .bdg (-1: not looked at; 0: none)
	int menu;                        // the menu's game index, for the video snap (-2 not looked up, -1 none)
	int hidden;                      // marked Admins Only, and the user isn't one: left out everywhere (devdocs/14)
}GAME;

typedef struct {
	u32 id, hash, min;
	int seq;                         // its line in the file: 0 the oldest
	int game, ach;                   // the game and the pool entry (-1: none)
	int pts;                         // the line's 4th field, its points (the module writes it since 2026-10-27); -1 none
	char *name;                      // the line's game, in the file as read
}UNLOCK;

typedef struct {
	u32 id;
	int game, points, type, badge;   // badge: its index in the game's .bdg (its order in the set)
	char *title, *desc;
	int unlocked, seq;
	u32 min;
}ACH;

static GAME games[GAMES_MAX];
static int game_num;
static UNLOCK unlocks[UNLOCK_MAX];
static int unlock_num;
static int unlock_old;               // lines without the points field (unlocks_upgrade())
static char unlock_path[80];         // the user's unlock file
static ACH pool[ACH_MAX];
static int pool_num;
static u32 arena_ptr = ARENA;
static int pin_pool = -1;            // the pool and the arena after the played games' sets (app_main()):
static u32 pin_arena;                // what sets_drop() keeps; -1 while they're parsed
static int items[LIST_MAX], item_num;
static int icon_count;
static int tot_points, tot_unlocked, tot_beaten, tot_mastered, tot_minutes, tot_played;
static char user_name[32], avatar_file[48];
static int avatar_ok;
static int shot_game = -1;           // the game whose shot is in VDP1 VRAM
static int vid_game = -1;            // the game whose clip the player has (API v3), -1 none
static int vid_hidden;               // ... but no frame drawn (stopping)
static int vid_stop_f;               // frames until a hidden clip is released (a move; video_start() cancels it)
static int pic_kind[PIC_SLOTS], pic_game[PIC_SLOTS], pic_idx[PIC_SLOTS], pic_next;
static int cmd;
// the settings, kept while the app runs
static int gsort = SORT_RECENT, hsort = HSORT_RECENT, hist_game = -1, asort = GSORT_SET;

/******************************************************************************/
// Small things

static int toast_gone;               // a toast has just erased its box (over the rows): draw them again

static void idle(void)
{
	A->theme_tick();
	if(A->toast_tick())
		toast_gone = 1;
	A->vdp1_pump();
	if(A->version>=3)
		A->video_tick(1);                  // (the app's own reads are synchronous: none is out here)
}


// A read of the card, after the video snap player's read if one is out: one MCU request at a time.
static int rd(char *path, int off, int size, void *buf)
{
	while(A->version>=3 && A->video_busy()){
		A->video_tick(0);
		A->theme_tick();
	}
	return A->read_file(path, off, size, buf);
}


static int streq(const char *a, const char *b)
{
	while(*a && *a==*b){
		a++;
		b++;
	}
	return *a==*b;
}


// The last `c` in s, or NULL.
static char *last_char(char *s, char c)
{
	char *r = NULL;

	for(; *s; s++)
		if(*s==c)
			r = s;
	return r;
}


// The first `sub` in s, or NULL.
static char *find_str(char *s, char *sub)
{
	int n = strlen(sub);

	for(; *s; s++)
		if(strncmp(s, sub, n)==0)
			return s;
	return NULL;
}


static u32 fnv(const char *s)
{
	u32 h = 2166136261u;

	while(*s){
		h ^= (u8)*s++;
		h *= 16777619u;
	}
	return h;
}


static u32 atou(const char *s)
{
	u32 v = 0;

	while(*s>='0' && *s<='9')
		v = v*10 + (*s++ - '0');
	return v;
}


// line into n fields at the tabs (the tabs become 0s); how many
static int fields(char *line, char **f, int n)
{
	int nf = 1;

	f[0] = line;
	while(nf<n){
		char *tab = f[nf-1];
		while(*tab && *tab!='\t')
			tab++;
		if(*tab==0)
			break;
		*tab = 0;
		f[nf++] = tab+1;
	}
	return nf;
}


// The next line of a text (0-ended by this), NULL at its end.
static char *next_line(char **text)
{
	char *line = *text, *p;

	if(*line==0)
		return NULL;
	for(p=line; *p && *p!='\n'; p++)
		;
	if(*p){
		*p = 0;
		p++;
	}
	*text = p;
	for(p=line; *p; p++)
		if(*p=='\r')
			*p = 0;
	return line;
}


// A file into SDRAM, 0-ended; its length, or <0.
static int read_text(char *path, u32 addr, int max)
{
	char *t = (char*)addr;
	int len = rd(path, 0, max-1, t);

	if(len<0)
		return len;
	t[len] = 0;
	return len;
}


// "45m", "4h 20m", "4h"; "" for 0
static void minutes_text(u32 min, char *buf, int size)
{
	if(min==0)
		buf[0] = 0;
	else if(min<60)
		A->snprintf(buf, size, "%dm", min);
	else if(min%60)
		A->snprintf(buf, size, "%dh %02dm", min/60, min%60);
	else
		A->snprintf(buf, size, "%dh", min/60);
}


static int fits(char *s, int width)
{
	return A->text_width(s)<=width;
}


// s wrapped at spaces into lines of at most width px (0s written into s at the breaks);
// the lines' starts into out[], at most max; how many.
static int wrap(char *s, int width, char **out, int max)
{
	int n = 0;

	while(*s && n<max){
		char *end = s, *last = NULL;
		out[n++] = s;
		while(1){
			char *p = end;
			while(*p && *p!=' ')
				p++;
			char c = *p;
			*p = 0;
			if(!fits(s, width) && last){
				*p = c;
				end = last;
				*end = 0;
				s = end+1;
				break;
			}
			if(c==0){
				s = p;
				break;
			}
			*p = c;
			last = p;
			end = p+1;
		}
	}
	return n;
}


// A name on up to two lines (broken at a space), as the grid's panel does; how many.
static int name_lines(char *name, char *buf, int size, char **out)
{
	int n = strlen(name), cut;

	if(n>=size)
		n = size-1;
	memcpy(buf, name, n);
	buf[n] = 0;
	out[0] = buf;
	if(fits(buf, TEXT_W))
		return 1;
	for(cut=n-1; cut>0; cut--){
		if(buf[cut]!=' ')
			continue;
		buf[cut] = 0;
		if(fits(buf, TEXT_W)){
			out[1] = buf+cut+1;
			return 2;
		}
		buf[cut] = ' ';
	}
	return 1;
}

/******************************************************************************/
// Drawing: the text layer; VDP1 for the pictures and the fills under the text

static void clear_screen(void)
{
	A->put_box(0, 0, 319, 239, COL_CLEAR);
	A->theme_backdrop();
}


static void line_at(int y, int color, char *s)
{
	A->menu_draw_string((320-A->text_width(s))/2, y, color, s, 0, 319);
}


static void right_at(int right, int y, int color, char *s)
{
	A->menu_draw_string(right-A->text_width(s), y, color, s, 0, 319);
}


static void hint(char *s)
{
	A->put_box(0, 220, 319, 239, COL_CLEAR);
	A->menu_draw_string((320-A->text_width(s))/2, 222, DIM_COLOR, s, 0, 319);
}


// The tab top-left: the page's name, and "L « » R" when the pages turn. Its width.
static int draw_tab(char *name, int keys)
{
	char *k = (keys)? "  L \xc2\xab \xc2\xbb R" : "";
	int tw = 10 + A->text_width(name) + A->text_width(k) + 10;

	A->put_box(0, 0, tw-1, 18, COL_BAR);
	A->put_hline(19, 0, tw-1, COL_ACCENT);
	A->put_box(tw-1, 0, tw-1, 19, COL_ACCENT);
	A->menu_draw_string(10, 2, BAR_COLOR(COL_TITLE), name, 0, tw-2);
	A->menu_draw_string(10+A->text_width(name), 2, BAR_COLOR(COL_DIM), k, 0, tw-2);
	return tw;
}


static void draw_position(int cur, int num)
{
	char s[24];

	if(num<=0)
		return;
	A->snprintf(s, sizeof(s), "%d / %d", cur+1, num);
	right_at(PANEL_R, 2, DIM_COLOR, s);
}


static void quad(int ctrl, int pmod, int colr, int srca, int size, int *v)
{
	if(cmd<60)
		A->vdp1_quad(cmd++, ctrl, pmod, colr, srca, size, 0, v);
}


static void list_begin(void)
{
	cmd = 0;
}


static void list_end(void)
{
	A->vdp1_list_end(cmd);
}


static u16 rgb555(u32 bgr)           // a theme colour (0x00BBGGRR) as a VDP1 colour
{
	return 0x8000 | (((bgr>>16)&0xf8)<<7) | (((bgr>>8)&0xf8)<<2) | ((bgr&0xf8)>>3);
}


// A filled box in a theme colour, under the text layer.
static void fill_quad(int x1, int y1, int x2, int y2, int col)
{
	int v[8] = {x1, y1, x2, y1, x2, y2, x1, y2};

	quad(0x0004, 0x00c0, rgb555(A->theme_rgb(col)), 0, 0, v);
}


// Slot `slot`'s picture, scaled into the square at x, y.
static void pic_sprite(int slot, int x, int y, int s)
{
	int v[8] = {x, y, x+s-1, y, x+s-1, y+s-1, x, y+s-1};

	quad(0x0002, 0x00c0 | (5<<3), 0, (PIC_VRAM + slot*PIC_BYTES)>>3, ((PIC_W/8)<<8) | PIC_W, v);
}


// A framed square where a picture would be.
static void pic_blank(int x, int y, int s, int col)
{
	int v[8] = {x, y, x+s-1, y, x+s-1, y+s-1, x, y+s-1};

	quad(0x0005, 0x00c0, rgb555(A->theme_rgb(col)), 0, 0, v);
}


// The panel: its frame on the text layer, its fill and a dark picture area under it.
static void panel_text_frame(void)
{
	A->put_rect(PANEL_X, PANEL_T, PANEL_R, PANEL_B, COL_ACCENT);
}

static void panel_quads(void)
{
	int v[8] = {PIC_X, PIC_Y, PIC_X+SHOT_W-1, PIC_Y, PIC_X+SHOT_W-1, PIC_Y+SHOT_H-1, PIC_X, PIC_Y+SHOT_H-1};

	fill_quad(PANEL_X+1, PANEL_T+1, PANEL_R-1, PANEL_B-1, COL_BAR);
	quad(0x0004, 0x00c0, 0x8821, 0, 0, v);                   // nearly black (RGB555 1, 1, 2)
}

/******************************************************************************/
// The files

// index.txt: the games with sets.
static int load_index(void)
{
	char *t = (char*)TXT_INDEX, *line, *f[5];
	int len = read_text(INDEX_FILE, TXT_INDEX, TXT_INDEX_MAX);

	game_num = 0;
	if(len<0)
		return len;
	while((line = next_line(&t))!=NULL && game_num<GAMES_MAX){
		if(line[0]==0 || line[0]=='#')
			continue;
		if(fields(line, f, 5)<5)
			continue;
		GAME *g = &games[game_num];
		memset(g, 0, sizeof(*g));
		g->name = f[0];
		g->id = atou(f[1]);
		g->title = f[2];
		g->count = atou(f[3]);
		g->points = atou(f[4]);
		g->hash = fnv(f[0]);
		g->icon = game_num;
		g->first = -1;
		g->bdg_count = -1;
		g->menu = -2;
		game_num += 1;
	}
	return game_num;
}


// Z: the game menu opened on this game's case (devdocs/14): asked first, since the menu starts
// again and this app is left; then open_game() (API v4), which doesn't return. The caller has
// stopped the video.
static void navigate(int gi)
{
	static char *items[2] = {"Yes, leave the Achievements menu", "No, stay"};
	GAME *g = &games[gi];

	if(A->version<4){
		A->toast_show("The menu is older than this app.", 2500);
		return;
	}
	if(g->menu==-2)
		g->menu = A->list_find_group(g->name);
	if(g->menu<0){
		A->toast_show("Not in the game list", 2500);
		return;
	}
	A->sfx_play(SFX_OPEN);
	if(A->choice_popup("Navigate to this game?", items, 2, 1, idle)!=0)
		return;
	A->mcu_finish();
	A->open_game(g->menu);
}


static int slen(const char *s)
{
	int n = 0;

	while(s[n])
		n += 1;
	return n;
}


// Unlock lines from before the module wrote each one's points (2026-10-27) get them once, the
// file written back with four fields, so the main menu can sum it (devdocs/14): a line's
// points from its achievement once its set is parsed; a line whose set is gone stays as it is.
// After the sets of the played games are parsed (app_main()); nothing to fill: nothing written.
static void unlocks_upgrade(void)
{
	char *p = (char*)TXT_REWRITE, *end = p + TXT_REWRITE_MAX;
	int i, fill = 0;

	for(i=0; i<unlock_num; i++)
		if(unlocks[i].ach>=0 && unlocks[i].pts!=pool[unlocks[i].ach].points)
			fill += 1;             // (a line without points, or with the wrong ones)
	if(fill==0)
		return;
	for(i=0; i<unlock_num; i++){
		UNLOCK *u = &unlocks[i];
		if(end-p < 200)
			return;
		if(u->pts>=0 || u->ach>=0)
			A->snprintf(p, end-p, "%s\t%d\t%d\t%d", u->name, (int)u->id, (int)u->min,
			            (u->ach>=0)? pool[u->ach].points : u->pts);
		else
			A->snprintf(p, end-p, "%s\t%d\t%d", u->name, (int)u->id, (int)u->min);
		p += slen(p);
		*p++ = '\n';
	}
	if(A->write_file(unlock_path, -1, p-(char*)TXT_REWRITE, (void*)TXT_REWRITE)<0)
		A->toast_show("Could not rewrite achievements.txt", 3000);
}


static int game_by_hash(u32 h)
{
	int i;

	for(i=0; i<game_num; i++)
		if(games[i].hash==h)
			return i;
	return -1;
}


// The user's unlocks ("<game>\t<id>\t<minutes>"), each to its game.
static void load_unlocks(void)
{
	char *t = (char*)TXT_UNLOCK, *line, *f[4];
	int i, len;

	unlock_num = unlock_old = 0;
	if(rec->magic==PROFILE_MAGIC && !streq(rec->id, "u0"))
		A->snprintf(unlock_path, sizeof(unlock_path), "%s/%s/achievements.txt", PROFILE_DIR, rec->id);
	else
		A->snprintf(unlock_path, sizeof(unlock_path), "/SAROO/achievements.txt");
	len = read_text(unlock_path, TXT_UNLOCK, TXT_UNLOCK_MAX);
	if(len<=0)
		return;
	while((line = next_line(&t))!=NULL && unlock_num<UNLOCK_MAX){
		if(line[0]==0 || line[0]=='#')
			continue;
		int nf = fields(line, f, 4);
		if(nf<2)
			continue;
		UNLOCK *u = &unlocks[unlock_num];
		u->name = f[0];
		u->hash = fnv(f[0]);
		u->id = atou(f[1]);
		u->min = (nf>=3)? atou(f[2]) : 0;
		u->pts = (nf>=4)? atou(f[3]) : -1;
		if(nf<4)
			unlock_old += 1;
		u->seq = unlock_num;
		u->game = game_by_hash(u->hash);
		u->ach = -1;
		if(u->game>=0)
			games[u->game].unlocked += 1;        // (exact once the set is parsed)
		unlock_num += 1;
	}
	for(i=0; i<game_num; i++)
		if(games[i].unlocked>games[i].count)
			games[i].unlocked = games[i].count;
}


// The user's status.txt: plays, time, favourite and recency per game, a multi-disc game's
// discs added up (its keys are "Folder" or "Category/Folder", the set's name the folder cut
// at " (Disc ").
static void load_status(void)
{
	char path[80], *t = (char*)TXT_STATUS, *line, *f[7];
	int len;

	if(rec->magic==PROFILE_MAGIC && !streq(rec->id, "u0"))
		A->snprintf(path, sizeof(path), "%s/%s/status.txt", PROFILE_DIR, rec->id);
	else
		A->snprintf(path, sizeof(path), "/SAROO/status.txt");
	len = read_text(path, TXT_STATUS, TXT_STATUS_MAX);
	if(len<=0)
		return;
	while((line = next_line(&t))!=NULL){
		if(line[0]==0 || line[0]=='#')
			continue;
		if(fields(line, f, 7)<7)
			continue;
		char *key = f[6], *p = last_char(key, '/');
		if(p)
			key = p+1;
		p = find_str(key, " (Disc ");
		if(p)
			*p = 0;
		int gi = game_by_hash(fnv(key));
		if(gi<0)
			continue;
		GAME *g = &games[gi];
		int plays = atou(f[2]), order = atou(f[3]), minutes = atou(f[5]);
		g->plays += plays;
		g->minutes += minutes;
		if(order>g->order)
			g->order = order;
		if(f[1][0]=='*')
			g->fav = 1;
	}
}


// Who: the display name and the picture of PROFILE_REC's user, from profiles.txt.
static void load_profile(void)
{
	char *t = (char*)TXT_PROFILES, *line, *f[6];

	user_name[0] = avatar_file[0] = 0;
	if(rec->magic!=PROFILE_MAGIC || !rec->on)
		return;
	if(read_text(PROFILES_FILE, TXT_PROFILES, TXT_PROFILES_MAX)<=0)
		return;
	while((line = next_line(&t))!=NULL){
		if(line[0]==0 || line[0]=='#')
			continue;
		if(fields(line, f, 6)<5 || !streq(f[0], rec->id))   // (a sixth field: the non-admin passcode)
			continue;
		A->snprintf(user_name, sizeof(user_name), "%s", f[4]);
		if(f[3][0] && !streq(f[3], "-"))
			A->snprintf(avatar_file, sizeof(avatar_file), "%s/%s.img", AVATAR_DIR, f[3]);
		return;
	}
}


// A game's .bdg header: how many badges, which version (2: locked forms too).
static void bdg_info(GAME *g)
{
	char path[160];
	volatile u8 *hdr = (volatile u8*)HDR_SDRAM;

	if(g->bdg_count>=0)
		return;
	g->bdg_count = g->bdg_ver = 0;
	A->snprintf(path, sizeof(path), "%s/%s.bdg", SET_DIR, g->name);
	if(rd(path, 0, PIC_HDR, (void*)hdr)==PIC_HDR && hdr[0]=='S' && hdr[1]=='B' && hdr[2]=='D' && hdr[3]=='G'
			&& ((hdr[8]<<8)|hdr[9])==PIC_W && ((hdr[10]<<8)|hdr[11])==PIC_W){
		g->bdg_ver = (hdr[4]<<8) | hdr[5];
		g->bdg_count = (hdr[6]<<8) | hdr[7];
	}
}


// A string into the arena; "" once it's full.
static char *keep(char *s)
{
	char *d = (char*)arena_ptr;
	int n = slen(s) + 1;

	if(arena_ptr+n>ARENA_END)
		return "";
	memcpy(d, s, n);
	arena_ptr += n;
	return d;
}


// The first '\n' from p, or end: a word at a time where it can, since most of a set's bytes are
// conditions scanned past (uncached SDRAM: a bus access a byte otherwise).
static char *find_nl(char *p, char *end)
{
	while(p<end && ((u32)p&3)){
		if(*p=='\n')
			return p;
		p++;
	}
	while(p+4<=end){
		u32 w = *(volatile u32*)p ^ 0x0a0a0a0a;
		if((w-0x01010101) & ~w & 0x80808080)
			break;
		p += 4;
	}
	while(p<end && *p!='\n')
		p++;
	return p;
}


// A set's line "ach <id> <points> <type> <badge> <title> <description> <conditions>" (tabs)
// into the pool, the k-th of its set: the title and description kept in the arena (the line's
// buffer is the next chunk's), which the user has, the counts by type.
static void ach_line(int gi, char *line, int *k)
{
	GAME *g = &games[gi];
	char *f[8];
	int i;

	if(line[0]!='a' || line[1]!='c' || line[2]!='h' || line[3]!='\t' || pool_num>=ACH_MAX)
		return;
	if(fields(line, f, 8)<7)
		return;
	ACH *a = &pool[pool_num];
	a->id = atou(f[1]);
	a->game = gi;
	a->points = atou(f[2]);
	a->type = streq(f[3], "progression")? TYPE_PROG : streq(f[3], "win_condition")? TYPE_WIN :
	          streq(f[3], "missable")? TYPE_MISS : TYPE_NONE;
	a->badge = (*k)++;
	a->title = keep(f[5]);
	a->desc = keep(f[6]);
	a->unlocked = 0;
	a->seq = -1;
	a->min = 0;
	for(i=0; i<unlock_num; i++){
		if(unlocks[i].hash==g->hash && unlocks[i].id==a->id){
			a->unlocked = 1;
			a->seq = unlocks[i].seq;
			a->min = unlocks[i].min;
			unlocks[i].ach = pool_num;
			break;
		}
	}
	if(a->type==TYPE_PROG){
		g->prog += 1;
		g->prog_done += a->unlocked;
	}else if(a->type==TYPE_WIN){
		g->win += 1;
		g->win_done += a->unlocked;
	}else if(a->type==TYPE_MISS){
		g->miss += 1;
		g->miss_locked += !a->unlocked;
	}
	g->unlocked += a->unlocked;
	g->earned += (a->unlocked)? a->points : 0;
	pool_num += 1;
}


// The pool or the arena too full for another set: the sets parsed since the played games' (which
// the history, the overview and the figures use) dropped, read again when next wanted. Nothing
// holds their entries then: set_parse() runs for the games pages' panel and as a game's screen
// opens, before its list is built.
static void sets_drop(void)
{
	int i;

	for(i=0; i<game_num; i++){
		if(games[i].first>=pin_pool){
			games[i].first = -1;
			games[i].num = 0;
		}
	}
	pool_num = pin_pool;
	arena_ptr = pin_arena;
}


// A game's set into the pool (once): its achievements, which the user has, the counts by
// type, beaten and mastered. 1 when it's there. The file is read SET_CHUNK at a time and only
// what the screens show is kept: until 2026-10-29 the whole file stayed in the arena, read up
// to 256 KB, so a big set lost its last achievements (Dragon Force's is 1.2 MB, conditions
// mostly) and ~90 sets filled the pool.
static int set_parse(int gi)
{
	GAME *g = &games[gi];
	char path[160], *buf = (char*)SET_BUF;
	int len, k = 0, skip = 0;
	u32 off = 0;

	if(g->first>=0)
		return 1;
	if(g->first==-2)
		return 0;
	if(pin_pool>=0 && (pool_num+SET_ROOM_ACH>ACH_MAX || arena_ptr+SET_ROOM_TEXT>ARENA_END))
		sets_drop();
	if(pool_num>=ACH_MAX || arena_ptr+SET_ROOM_TEXT>ARENA_END){
		g->first = -2;                     // (the played games' sets fill everything)
		return 0;
	}
	A->snprintf(path, sizeof(path), "%s/%s.txt", SET_DIR, g->name);
	len = rd(path, 0, SET_CHUNK-1, buf);
	if(len<0){
		g->first = -2;
		return 0;
	}
	g->first = pool_num;
	g->unlocked = g->earned = 0;
	g->prog = g->prog_done = g->win = g->win_done = g->miss = g->miss_locked = 0;
	while(1){
		char *p = buf, *end = buf+len;
		int full = (len==SET_CHUNK-1);
		buf[len] = 0;
		if(skip){                                    // the rest of a line longer than a chunk
			p = find_nl(p, end);
			if(p<end){
				p += 1;
				skip = 0;
			}
		}
		while(p<end){
			char *nl = find_nl(p, end);
			if(nl==end && full){                     // the line goes on past the chunk: read
				if(p==buf){                          // again from its start; longer than a
					ach_line(gi, p, &k);             // chunk, its start has the fields wanted
					skip = 1;
					p = end;
				}
				break;
			}
			*nl = 0;
			if(nl>p && nl[-1]=='\r')
				nl[-1] = 0;
			ach_line(gi, p, &k);
			p = nl+1;
		}
		if(!full || pool_num>=ACH_MAX)
			break;
		off += p-buf;
		len = rd(path, off, SET_CHUNK-1, buf);
		if(len<=0)
			break;
	}
	g->num = pool_num - g->first;
	g->mastered = (g->num>0 && g->unlocked==g->num);
	g->beaten = (!g->mastered && (g->prog>0 || g->win>0) && g->prog_done==g->prog && (g->win==0 || g->win_done>0));
	bdg_info(g);
	return 1;
}


// hidden.txt (the games marked Admins Only) for a user who isn't an admin, the non-admin
// passcode's sessions included (devdocs/14): such games are left out of every page, the
// history and the figures. A key is Category/Folder or Folder: the part after its last '/'.
static void load_hidden(void)
{
	char *t = (char*)TXT_HIDDEN, *line;
	int i, len;

	for(i=0; i<game_num; i++)
		games[i].hidden = 0;
	if(rec->magic!=PROFILE_MAGIC || !rec->on || rec->admin)
		return;
	len = read_text(HIDDEN_FILE, TXT_HIDDEN, TXT_HIDDEN_MAX);
	if(len<=0)
		return;
	while((line = next_line(&t))!=NULL){
		char *s = last_char(line, '/');
		s = (s)? s+1 : line;
		if(line[0]==0 || line[0]=='#')
			continue;
		for(i=0; i<game_num; i++)
			if(streq(games[i].name, s))
				games[i].hidden = 1;
	}
}


static void totals(void)
{
	int i;

	tot_points = tot_unlocked = tot_beaten = tot_mastered = tot_minutes = tot_played = 0;
	for(i=0; i<game_num; i++){
		GAME *g = &games[i];
		g->played = (g->plays>0 || g->unlocked>0);
		if(g->hidden)
			continue;
		tot_points += g->earned;
		tot_unlocked += g->unlocked;
		tot_beaten += g->beaten;
		tot_mastered += g->mastered;
		if(g->played){
			tot_minutes += g->minutes;
			tot_played += 1;
		}
	}
}


// icons.bin: the games' icons, one per index.txt line (so only when the counts agree).
static void load_icons(void)
{
	volatile u8 *hdr = (volatile u8*)HDR_SDRAM;
	int i;

	icon_count = 0;
	for(i=0; i<PIC_SLOTS; i++)
		pic_kind[i] = -1;
	if(rd(ICON_FILE, 0, PIC_HDR, (void*)hdr)==PIC_HDR && hdr[0]=='S' && hdr[1]=='I' && hdr[2]=='C' && hdr[3]=='N'
			&& ((hdr[8]<<8)|hdr[9])==PIC_W && ((hdr[10]<<8)|hdr[11])==PIC_W && ((hdr[6]<<8)|hdr[7])==game_num)
		icon_count = game_num;
}


// A picture in VDP1 VRAM: game gi's icon, or its achievement's badge (idx: its index in the
// .bdg) in its unlocked or locked form (the badge itself from a version-1 file): its slot
// (loaded if it wasn't), or -1.
static int pic_budget = 99;          // pic_slot(): reads allowed this redraw (one while the highlight moves)

static int pic_slot(int kind, int gi, int idx)
{
	char path[160];
	int i, slot;
	u32 off;
	GAME *g = &games[gi];

	if(kind==PIC_ICON){
		if(idx>=icon_count)
			return -1;
		A->snprintf(path, sizeof(path), "%s", ICON_FILE);
		off = PIC_HDR + idx*PIC_BYTES;
	}else{
		bdg_info(g);
		if(idx>=g->bdg_count)
			return -1;
		if(kind==PIC_LOCKED && g->bdg_ver<2)
			kind = PIC_BADGE;
		A->snprintf(path, sizeof(path), "%s/%s.bdg", SET_DIR, g->name);
		off = PIC_HDR + ((kind==PIC_LOCKED)? g->bdg_count+idx : idx)*PIC_BYTES;
	}
	for(i=0; i<PIC_SLOTS; i++)
		if(pic_kind[i]==kind && pic_game[i]==gi && pic_idx[i]==idx)
			return i;
	if(pic_budget<=0 || (pic_budget<99 && A->version>=3 && A->video_busy()))
		return -1;                         // left blank for now (main_draw_pics()): while the
	pic_budget -= 1;                       // highlight moves, no waiting on the player's read
	slot = pic_next;
	pic_next = (pic_next+1)%PIC_SLOTS;
	pic_kind[slot] = -1;
	A->vdp1_flush();                                         // (an upload from this slot's buffer may be pending)
	if(rd(path, off, PIC_BYTES, (void*)(PIC_SDRAM + slot*PIC_BYTES))!=PIC_BYTES)
		return -1;
	A->vdp1_upload(PIC_VRAM + slot*PIC_BYTES, (void*)(PIC_SDRAM + slot*PIC_BYTES), PIC_PIX);
	pic_kind[slot] = kind;
	pic_game[slot] = gi;
	pic_idx[slot] = idx;
	return slot;
}


// The game's gameplay shot (the grid's picture, /SAROO/box/shot/<group>.img: 128x96 8-bit, its
// palette first) into VDP1 VRAM and CRAM; 1 when it's there.
static int shot_load(int gi)
{
	char path[256];
	u8 *h = (u8*)SHOT_SDRAM;
	int i, len;

	if(gi==shot_game)
		return 1;
	shot_game = -1;
	A->vdp1_flush();
	A->snprintf(path, sizeof(path), "%s/%s.img", SHOT_DIR, games[gi].name);
	len = rd(path, 0, 32+512+SHOT_W*SHOT_H, h);
	if(len<32+512+SHOT_W*SHOT_H || h[0]!='S' || h[1]!='I' || h[2]!='M' || h[3]!='G' ||
	   ((h[6]<<8)|h[7])!=SHOT_W || ((h[8]<<8)|h[9])!=SHOT_H || ((h[10]<<8)|h[11])!=2)
		return 0;
	for(i=0; i<256; i++){
		u32 c = (h[32+i*2]<<8) | h[33+i*2];
		SHOT_CRAM[i] = ((c&0x7c00)<<9) | ((c&0x03e0)<<6) | ((c&0x001f)<<3);
	}
	A->vdp1_upload(SHOT_VRAM, h+544, SHOT_W*SHOT_H/2);
	shot_game = gi;
	return 1;
}


static void shot_sprite(void)
{
	int v[8] = {PIC_X, PIC_Y, PIC_X+SHOT_W-1, PIC_Y, PIC_X+SHOT_W-1, PIC_Y+SHOT_H-1, PIC_X, PIC_Y+SHOT_H-1};

	quad(0x0002, 0x00c0 | (4<<3), 0x0200, SHOT_VRAM>>3, ((SHOT_W/8)<<8) | SHOT_H, v);
}


// The user's picture (96x96 RGB555 .img) into VDP1 VRAM.
static void avatar_load(void)
{
	u8 *h = (u8*)AVATAR_SDRAM;
	int len;

	avatar_ok = 0;
	if(avatar_file[0]==0)
		return;
	len = rd(avatar_file, 0, 32+AVATAR_W*AVATAR_W*2, h);
	if(len<32+AVATAR_W*AVATAR_W*2 || h[0]!='S' || h[1]!='I' || h[2]!='M' || h[3]!='G' ||
	   ((h[6]<<8)|h[7])!=AVATAR_W || ((h[8]<<8)|h[9])!=AVATAR_W || ((h[10]<<8)|h[11])!=1)
		return;
	A->vdp1_upload(AVATAR_VRAM, h+32, AVATAR_W*AVATAR_W);
	avatar_ok = 1;
}


static void avatar_sprite(int x, int y, int s)
{
	int v[8] = {x, y, x+s-1, y, x+s-1, y+s-1, x, y+s-1};

	quad(0x0002, 0x00c0 | (5<<3), 0, AVATAR_VRAM>>3, ((AVATAR_W/8)<<8) | AVATAR_W, v);
}


// The video snap (API v3): the game's clip in the panel after a dwell, as the grid plays it.
static void video_start(int gi)
{
	GAME *g = &games[gi];

	if(A->version<3)
		return;
	if(g->menu==-2)
		g->menu = A->list_find_group(g->name);
	if(g->menu<0)
		return;
	A->video_select(g->menu);
	vid_game = gi;
	vid_hidden = 0;
	vid_stop_f = 0;
}


// The clip's frame as a sprite in the panel's picture area, if one is showing; 1 if drawn.
static int video_sprite(void)
{
	int w, h;
	int v[8] = {PIC_X, PIC_Y, PIC_X+SHOT_W-1, PIC_Y, PIC_X+SHOT_W-1, PIC_Y+SHOT_H-1, PIC_X, PIC_Y+SHOT_H-1};
	u32 a = (A->version>=3 && vid_game>=0 && !vid_hidden)? A->video_frame(&w, &h) : 0;

	if(!a)
		return 0;
	quad(0x0002, 0x00c0 | (4<<3), 0x0100, a>>3, ((w/8)<<8) | h, v);   // 8-bit, its palette at CRAM 256..
	return 1;
}

/******************************************************************************/
// The lists

static int (*less_fn)(int a, int b);

static void sort_items(void)
{
	int i, j;

	for(i=1; i<item_num; i++){
		int v = items[i];
		for(j=i; j>0 && less_fn(v, items[j-1]); j--)
			items[j] = items[j-1];
		items[j] = v;
	}
}


static int less_games(int a, int b)
{
	GAME *x = &games[a], *y = &games[b];

	switch(gsort){
	case SORT_RECENT:
		if(x->order!=y->order)
			return x->order>y->order;
		break;
	case SORT_COMPLETION: {
		int cx = (x->count)? x->unlocked*1000/x->count : 0, cy = (y->count)? y->unlocked*1000/y->count : 0;
		if(cx!=cy)
			return cx>cy;
		break;
	}
	case SORT_POINTS:
		if(x->earned!=y->earned)
			return x->earned>y->earned;
		break;
	case SORT_TIME:
		if(x->minutes!=y->minutes)
			return x->minutes>y->minutes;
		break;
	default:
		break;
	}
	return strcmp(x->title, y->title)<0;
}


static int game_on_page(GAME *g, int pg)
{
	switch(pg){
	case PG_PLAYED:   return g->played;
	case PG_ALL:      return 1;
	case PG_PROGRESS: return g->unlocked>0 && !g->mastered;
	case PG_BEATEN:   return g->beaten;
	case PG_MASTERED: return g->mastered;
	case PG_NEW:      return g->unlocked==0;
	case PG_FAV:      return g->fav;
	default:          return 0;
	}
}


static void build_games(int pg)
{
	int i;

	item_num = 0;
	for(i=0; i<game_num; i++)
		if(!games[i].hidden && game_on_page(&games[i], pg))
			items[item_num++] = i;
	less_fn = less_games;
	sort_items();
}


static int less_history(int a, int b)
{
	UNLOCK *x = &unlocks[a], *y = &unlocks[b];

	if(hsort==HSORT_POINTS && pool[x->ach].points!=pool[y->ach].points)
		return pool[x->ach].points>pool[y->ach].points;
	return x->seq>y->seq;
}


static void build_history(void)
{
	int i;

	item_num = 0;
	for(i=0; i<unlock_num; i++)
		if(unlocks[i].ach>=0 && !games[unlocks[i].game].hidden && (hist_game<0 || unlocks[i].game==hist_game))
			items[item_num++] = i;
	less_fn = less_history;
	sort_items();
}


static int less_achs(int a, int b)
{
	ACH *x = &pool[a], *y = &pool[b];

	switch(asort){
	case GSORT_UNLOCKED:
		if(x->unlocked!=y->unlocked)
			return x->unlocked>y->unlocked;
		break;
	case GSORT_POINTS:
		if(x->points!=y->points)
			return x->points>y->points;
		break;
	case GSORT_RECENT:
		if(x->unlocked!=y->unlocked)
			return x->unlocked>y->unlocked;
		if(x->unlocked && x->seq!=y->seq)
			return x->seq>y->seq;
		break;
	default:
		break;
	}
	return a<b;
}


static void build_game(int gi, int pg)
{
	GAME *g = &games[gi];
	int i;

	item_num = 0;
	for(i=g->first; i<g->first+g->num; i++){
		ACH *a = &pool[i];
		int in = (pg==GP_ALL) || (pg==GP_UNLOCKED && a->unlocked) || (pg==GP_LOCKED && !a->unlocked) ||
		         (pg==GP_PROG && a->type==TYPE_PROG) || (pg==GP_WIN && a->type==TYPE_WIN) ||
		         (pg==GP_MISS && a->type==TYPE_MISS);
		if(in)
			items[item_num++] = i;
	}
	less_fn = less_achs;
	sort_items();
}

/******************************************************************************/
// Rows and panels

// An achievement's row (the history's and a game's): the badge, the title, a line of facts.
// (The selection bar is a VDP1 quad under the text, drawn with the pictures: on the text layer
// it would hide the badge.)
static void ach_row_text(int y, ACH *a, int with_game)
{
	char s[96], m[24];
	int bg = COL_CLEAR;
	int col;

	A->menu_draw_string(LIST_X+33, y-1, (((a->unlocked)? COL_TEXT : COL_DIM)<<4) | bg, a->title, 0, LIST_R-3);
	if(a->unlocked){
		minutes_text(a->min, m, sizeof(m));
		if(with_game)
			A->snprintf(s, sizeof(s), "%s \xc2\xb7 " RA_CUP "%d points%s%s", games[a->game].title, a->points, (m[0])? " \xc2\xb7 at " : "", m);
		else
			A->snprintf(s, sizeof(s), RA_CUP "%d points%s%s", a->points, (m[0])? " \xc2\xb7 at " : "", m);
		col = COL_DONE;
	}else{
		if(a->type==TYPE_MISS || a->type==TYPE_WIN)
			A->snprintf(s, sizeof(s), RA_CUP "%d points \xc2\xb7 %s", a->points, (a->type==TYPE_MISS)? "Missable" : "Win");
		else
			A->snprintf(s, sizeof(s), RA_CUP "%d points", a->points);
		col = COL_DIM;
	}
	A->menu_draw_string(LIST_X+33, y+13, (col<<4) | bg, s, 0, LIST_R-3);
}


// The panel's lines for an achievement: the title, (the game,) the description, the type,
// the unlock line; the badge drawn by the caller.
static void ach_panel_text(ACH *a, int with_game)
{
	char buf[160], s[64], m[24], *l[4];
	int y = TEXT_Y, n, i;

	n = name_lines(a->title, buf, sizeof(buf), l);
	for(i=0; i<n; i++, y+=LINE_H)
		A->menu_draw_string(TEXT_X, y, TEXT_COLOR, l[i], 0, TEXT_RB);
	if(with_game){
		A->menu_draw_string(TEXT_X, y, DIM_COLOR, games[a->game].title, 0, TEXT_RB);
		y += LINE_H;
	}else{
		A->snprintf(buf, sizeof(buf), "%s", a->desc);
		n = wrap(buf, TEXT_W, l, (n==1)? 3 : 2);
		for(i=0; i<n; i++, y+=LINE_H)
			A->menu_draw_string(TEXT_X, y, DIM_COLOR, l[i], 0, TEXT_RB);
	}
	if(a->type!=TYPE_NONE)
		A->snprintf(s, sizeof(s), RA_CUP "%d points \xc2\xb7 %s", a->points, type_name[a->type]);
	else
		A->snprintf(s, sizeof(s), RA_CUP "%d points", a->points);
	if(!fits(s, TEXT_W))
		A->snprintf(s, sizeof(s), RA_CUP "%d points", a->points);
	A->menu_draw_string(TEXT_X, y, DIM_COLOR, s, 0, TEXT_RB);
	y += LINE_H;
	if(a->unlocked){
		minutes_text(a->min, m, sizeof(m));
		A->snprintf(s, sizeof(s), (m[0])? "Unlocked at %s" : "Unlocked", m);
		A->menu_draw_string(TEXT_X, y, (COL_DONE<<4)|COL_CLEAR, s, 0, TEXT_RB);
	}else{
		A->menu_draw_string(TEXT_X, y, DIM_COLOR, "\xe2\x97\x8b Not unlocked yet", 0, TEXT_RB);
	}
}


// The panel's lines for a game: the name, the state, plays and time, then what's left to do.
static void game_panel_text(int gi)
{
	GAME *g = &games[gi];
	char buf[160], s[64], m[24], *l[2];
	int y = TEXT_Y, n, i;

	n = name_lines(g->title, buf, sizeof(buf), l);
	for(i=0; i<n; i++, y+=LINE_H)
		A->menu_draw_string(TEXT_X, y, TEXT_COLOR, l[i], 0, TEXT_RB);
	if(g->mastered){
		A->menu_draw_string(TEXT_X, y, (COL_DONE<<4)|COL_CLEAR, "\xe2\x97\x8f Mastered", 0, TEXT_RB);
		y += LINE_H;
	}else if(g->beaten){
		A->menu_draw_string(TEXT_X, y, (COL_PLAYING<<4)|COL_CLEAR, "\xe2\x97\x8b Beaten", 0, TEXT_RB);
		y += LINE_H;
	}
	minutes_text(g->minutes, m, sizeof(m));
	if(g->plays || m[0]){
		A->snprintf(s, sizeof(s), "%d play%s%s%s", g->plays, (g->plays==1)? "" : "s", (m[0])? " \xc2\xb7 " : "", m);
		A->menu_draw_string(TEXT_X, y, DIM_COLOR, s, 0, TEXT_RB);
		y += LINE_H;
	}
	if(g->first<0 || g->mastered)
		return;
	y += LINE_H;                                            // a blank line, then the to-do figures
	if(!g->beaten && (g->prog>0 || g->win>0)){
		int left = (g->prog - g->prog_done) + ((g->win>0 && g->win_done==0)? 1 : 0);
		A->snprintf(s, sizeof(s), "%c%d%c more to beat", ESC(COL_PLAYING), left, ESC(COL_DIM));
		A->menu_draw_string(TEXT_X, y, DIM_COLOR, s, 0, TEXT_RB);
		y += LINE_H;
	}
	if(y+LINE_H<=PANEL_B){
		A->snprintf(s, sizeof(s), "%c%d%c more to master", ESC(COL_DONE), g->num-g->unlocked, ESC(COL_DIM));
		A->menu_draw_string(TEXT_X, y, DIM_COLOR, s, 0, TEXT_RB);
		y += LINE_H;
	}
	if(g->miss_locked && y+LINE_H<=PANEL_B){
		A->snprintf(s, sizeof(s), "%c%d%c missable left", ESC(COL_FAV), g->miss_locked, ESC(COL_DIM));
		A->menu_draw_string(TEXT_X, y, DIM_COLOR, s, 0, TEXT_RB);
	}
}


// A game's row: the icon, the title, unlocked and points, both in the state's colour.
static void game_row_text(int y, GAME *g)
{
	char s[48];
	int bg = COL_CLEAR;
	int col = (g->mastered)? COL_DONE : (g->beaten)? COL_PLAYING : COL_DIM;

	A->menu_draw_string(LIST_X+40, y-1, (COL_TEXT<<4) | bg, g->title, 0, LIST_R-3);
	A->snprintf(s, sizeof(s), "%d / %d unlocked", g->unlocked, g->count);
	A->menu_draw_string(LIST_X+40, y+13, (col<<4) | bg, s, 0, LIST_R-3);
	A->snprintf(s, sizeof(s), RA_CUP "%d / %d points", g->earned, g->points);
	A->menu_draw_string(LIST_X+40, y+27, (col<<4) | bg, s, 0, LIST_R-3);
}

/******************************************************************************/
// Sort & Filter (X): the grid's pop-up, a row a setting, Clear all; a row opens its values.

static int pick(char *title, char **vals, int n, int cur)
{
	int r = A->choice_popup(title, vals, n, cur, idle);

	return (r<0)? cur : r;
}


// kind: a page of the main screen, or GP_NUM for a game's achievements. 1 when something changed.
static int sort_filter(int kind)
{
	char row0[64], row1[64], *rows[3];
	int changed = 0, cur = 0, n;

	while(1){
		n = 0;
		if(kind==PG_HISTORY){
			A->snprintf(row0, sizeof(row0), "Game: %s", (hist_game<0)? "All games" : games[hist_game].title);
			A->snprintf(row1, sizeof(row1), "Sorting: %s", hsort_name[hsort]);
			rows[n++] = row0;
			rows[n++] = row1;
		}else if(kind==GP_NUM){
			A->snprintf(row0, sizeof(row0), "Sorting: %s", gsort_name[asort]);
			rows[n++] = row0;
		}else{
			A->snprintf(row0, sizeof(row0), "Sorting: %s", sort_name[gsort]);
			rows[n++] = row0;
		}
		rows[n++] = "Clear all";
		int r = A->choice_popup("Sort & Filter", rows, n, cur, idle);
		if(r<0)
			return changed;
		cur = r;
		if(r==n-1){
			if(kind==PG_HISTORY){
				hist_game = -1;
				hsort = HSORT_RECENT;
			}else if(kind==GP_NUM){
				asort = GSORT_SET;
			}else{
				gsort = SORT_RECENT;
			}
			return 1;
		}
		if(kind==PG_HISTORY && r==0){
			// the games with unlocks, in the index's order, after "All games"
			static char *vals[GAMES_MAX+1];
			static int gmap[GAMES_MAX+1];
			int i, m = 0, c = 0;
			vals[m] = "All games";
			gmap[m++] = -1;
			for(i=0; i<game_num; i++){
				if(games[i].unlocked>0 && !games[i].hidden && m<GAMES_MAX+1){
					if(i==hist_game)
						c = m;
					vals[m] = games[i].title;
					gmap[m++] = i;
				}
			}
			int v = A->choice_popup("Game", vals, m, c, idle);
			if(v>=0 && gmap[v]!=hist_game){
				hist_game = gmap[v];
				changed = 1;
			}
		}else if(kind==PG_HISTORY){
			int v = pick("Sorting", hsort_name, HSORT_NUM, hsort);
			changed |= (v!=hsort);
			hsort = v;
		}else if(kind==GP_NUM){
			int v = pick("Sorting", gsort_name, GSORT_NUM, asort);
			changed |= (v!=asort);
			asort = v;
		}else{
			int v = pick("Sorting", sort_name, SORT_NUM, gsort);
			changed |= (v!=gsort);
			gsort = v;
		}
	}
}

/******************************************************************************/
// The details screen: the badge, the title, the facts, the whole description. B leaves.

static void details_screen(int pi)
{
	ACH *a = &pool[pi];
	char buf[512], s[64], m[24], *l[8];
	int n, i, y, slot;

	A->screen_fade(1);
	clear_screen();
	A->put_rect(15, 19, 112, 116, COL_ACCENT);
	A->snprintf(buf, sizeof(buf), "%s", a->title);
	n = wrap(buf, 304-124, l, 2);
	y = 22;
	for(i=0; i<n; i++, y+=17)
		A->menu_draw_string(124, y, TITLE_COLOR, l[i], 0, 304);
	y += 2;
	A->menu_draw_string(124, y, DIM_COLOR, games[a->game].title, 0, 304);
	y += 18;
	if(a->type!=TYPE_NONE)
		A->snprintf(s, sizeof(s), "%s \xc2\xb7 " RA_CUP "%d points", type_name[a->type], a->points);
	else
		A->snprintf(s, sizeof(s), RA_CUP "%d points", a->points);
	A->menu_draw_string(124, y, DIM_COLOR, s, 0, 304);
	y += 16;
	if(a->unlocked){
		minutes_text(a->min, m, sizeof(m));
		A->snprintf(s, sizeof(s), (m[0])? "\xe2\x97\x8f Unlocked at %s" : "\xe2\x97\x8f Unlocked", m);
		A->menu_draw_string(124, y, (COL_DONE<<4)|COL_CLEAR, s, 0, 304);
	}else{
		A->menu_draw_string(124, y, DIM_COLOR, "\xe2\x97\x8b Not unlocked yet", 0, 304);
	}
	A->snprintf(buf, sizeof(buf), "%s", a->desc);
	n = wrap(buf, 304-16, l, 6);
	y = 132;
	for(i=0; i<n; i++, y+=16)
		A->menu_draw_string(16, y, TEXT_COLOR, l[i], 0, 304);
	// the badge
	slot = pic_slot((a->unlocked)? PIC_BADGE : PIC_LOCKED, a->game, a->badge);
	A->vdp1_flush();
	A->car_vdp1_on();
	list_begin();
	if(slot>=0)
		pic_sprite(slot, 16, 20, 96);
	else
		pic_blank(16, 20, 96, COL_DIM);
	list_end();
	A->screen_fade(0);
	while(1){
		u32 ctrl = A->conio_getc();
		if(ctrl && BUTTON_DOWN(ctrl, PAD_B)){
			A->sfx_play(SFX_BACK);
			break;
		}
		if(ctrl && BUTTON_DOWN(ctrl, PAD_START))
			A->controls_popup(HELP_DETAILS, idle);
		idle();
	}
	A->screen_fade(1);
	A->carousel_reset();
}

/******************************************************************************/
// Diagnostics: the status block the MCU's module, the App and the hook leave in SDRAM for the
// last game (ra_hook.h RA_STAT), and the hook's log header

#define RA_WATCH_ADDR    0x223ea000
#define RA_WATCH_MAGIC   0x32574152    // "RAW2" (ra_hook.h; "RAWL" until 2026-10-29)
#define RA_STAT          0x1f00
#define RA_STAT_MAGIC    0x54534152
#define RA_LOG_ADDR      0x223ec000
#define RA_LOG_MAGIC     0x474c4152

static u32 ld32(u32 addr)
{
	volatile u8 *p = (volatile u8*)addr;

	return p[0] | (p[1]<<8) | (p[2]<<16) | (p[3]<<24);
}


static void diag_screen(void)
{
	char s[96], game[33], user[17];
	u32 st = RA_WATCH_ADDR + RA_STAT, lg = RA_LOG_ADDR;
	int y = 36, i;                       // (15 px lines: the module's eleven at most end by y 200)
	int dim = DIM_COLOR;

	A->screen_fade(1);
	A->carousel_reset();
	clear_screen();
	line_at(12, TITLE_COLOR, "Achievements: the last game");
	int app = (int)ld32(st+0x64);
	// (fresh SDRAM reads as all ones: -1 everywhere isn't the App's word)
	if((ld32(st)!=RA_STAT_MAGIC && app!=0 && app!=-1 && app!=-2) || ld32(st+0x60)==0xffffffff){
		line_at(100, TEXT_COLOR, "No game has loaded since power-on.");
	}else{
		int load = (int)ld32(st+0x04), hook = (int)ld32(st+0x60);
		for(i=0; i<32; i++)
			game[i] = *(volatile u8*)(st+0x30+i);
		game[32] = 0;
		for(i=0; i<16; i++)
			user[i] = *(volatile u8*)(st+0x50+i);
		user[16] = 0;
		A->snprintf(s, sizeof(s), "Module: %s", (app==0)? "loaded" : (app==-1)? "mcura.bin not found" :
		            (app==-2)? "mcura.bin is another version" :
		            (app==-3)? "last work() never returned" : "not attempted");
		A->menu_draw_string(16, y, TEXT_COLOR, s, 0, 319); y += LINE_H;
		if(ld32(st)==RA_STAT_MAGIC){
			A->snprintf(s, sizeof(s), "Set: %s; %s, %s", (load==0)? "watching" : (load==-1)? "no launch line" :
			            (load==-2)? "no set file" : (load==-3)? "nothing left to unlock" :
			            (load==-4)? "can't be served" : (load==-5)? "all rejected" : "?", game, user);
			A->menu_draw_string(16, y, TEXT_COLOR, s, 0, 319); y += LINE_H;
			if((int)ld32(st+0x68)!=0){
				char e[33], c[33];
				for(i=0; i<32; i++){
					e[i] = *(volatile u8*)(st+0x6c+i);
					c[i] = *(volatile u8*)(st+0x8c+i);
				}
				e[32] = c[32] = 0;
				A->snprintf(s, sizeof(s), "First rejected: %d %s", (int)ld32(st+0x68), e);
				A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
				A->snprintf(s, sizeof(s), "  %s", c);
				A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
			}
			A->snprintf(s, sizeof(s), "%d achievements, %d watched, %d before, %d now",
			            ld32(st+8), ld32(st+0xc), ld32(st+0x10), ld32(st+0x20));
			A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
			A->snprintf(s, sizeof(s), "MCU: %d frames, %d records, %d overruns",
			            ld32(st+0x18), ld32(st+0x24), ld32(st+0x1c));
			A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
			A->snprintf(s, sizeof(s), "Jingle %d bytes, peak %d, heap %d KB",
			            ld32(st+0x28), ld32(st+0xb8), ld32(st+0x2c));
			A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
			A->snprintf(s, sizeof(s), "  mixed %d, alone %d; level %04x/%04x raised %d",
			            ld32(st+0xb0), ld32(st+0xb4), ld32(st+0xc4)>>16, ld32(st+0xc4)&0xffff, ld32(st+0xc0));
			A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
		}
		char *how = (hook==1)? "installed" : (hook==-1)? "no watch list" : (hook==-2)? "list empty or off" :
		            (hook==-3)? "VBR elsewhere" : "not reached";
		// (the frames and records on the hook's line since 2026-10-29 18:05, to leave a line for
		// the time by section: the font is wide, 303 px hold ~45 characters)
		if(ld32(lg+4)==RA_LOG_MAGIC)
			A->snprintf(s, sizeof(s), "Hook: %s; %d frames, %d records", how, ld32(lg+8), ld32(lg));
		else
			A->snprintf(s, sizeof(s), "Hook: %s%s", how, (ld32(RA_WATCH_ADDR)==RA_WATCH_MAGIC)? " (list present)" : "");
		A->menu_draw_string(16, y, TEXT_COLOR, s, 0, 319); y += LINE_H;
		if(ld32(lg+4)==RA_LOG_MAGIC){
			u32 div = ld32(lg+0x1c), last = ld32(lg+0x0c) * div / 286, most = ld32(lg+0x10) * div / 286;
			// the hook's time in the game's frame: FRT ticks at the CPU's clock (~28.6 MHz) over the
			// game's divider, in hundredths of a ms (the hook of 2026-10-29 writes the divider)
			if(div)
				A->snprintf(s, sizeof(s), "  %d.%02d ms a frame, %d.%02d at most (of 16.7)", last/100, last%100, most/100, most%100);
			else
				A->snprintf(s, sizeof(s), "  %d FRT ticks a frame, %d at most", ld32(lg+0x0c), ld32(lg+0x10));
			A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
			// that frame by section (18:05): the words (pass 1 and 2, with the records it sent)
			// and the entries; the rest is the difference
			u32 words = (ld32(st+0xd0) & 0xffff) * div / 286, ents = (ld32(st+0xd4) & 0xffff) * div / 286;
			A->snprintf(s, sizeof(s), "  words %d.%02d ms (%d sent), %d entries %d.%02d", words/100, words%100,
			            ld32(st+0xd8), ld32(lg+0x14), ents/100, ents%100);
			A->menu_draw_string(16, y, dim, s, 0, 319); y += LINE_H;
		}
	}
	// the app's own figures, above the hint (the picture reads' diagnostics of 2026-10-27, the blank
	// icons long fixed, ran into the module's lines: 2026-10-29)
	A->snprintf(s, sizeof(s), "App v%d: pool %d, arena %d KB, icons %d/%d", A->version, pool_num,
	            (arena_ptr-ARENA)/1024, icon_count, game_num);
	A->menu_draw_string(16, 204, dim, s, 0, 319);
	hint("B: Back");
	A->screen_fade(0);
	while(1){
		u32 ctrl = A->conio_getc();
		if(ctrl && BUTTON_DOWN(ctrl, PAD_B))
			break;
		idle();
	}
	A->sfx_play(SFX_BACK);
	A->screen_fade(1);
	A->carousel_reset();
}

/******************************************************************************/
// A game's achievements: the pages All / Unlocked / Locked / by type, the completion bar

static int g_page, g_top, g_cur, g_gi;

// The parts that change with the highlight: the rows, the panel's text. A cursor move redraws
// only these (a whole-screen clear and redraw was seen as a flicker).
static void clear_rows_and_panel(void)
{
	A->put_box(0, LIST_TOP-2, LIST_R+2, 239, COL_CLEAR);
	A->put_box(PANEL_X+1, TEXT_Y-2, PANEL_R-1, PANEL_B-1, COL_CLEAR);
}


static int g_rows_top = -1;          // as rows_top, for a game's achievements

static void game_draw_text(int full)
{
	GAME *g = &games[g_gi];
	char s[24], tab[96];
	int i, tw, bx0, bx1;

	if(full){
		clear_screen();
		// the tab: the game, and the page when it isn't All; the completion bar to the count
		if(g_page==GP_ALL)
			A->snprintf(tab, sizeof(tab), "%s", g->title);
		else
			A->snprintf(tab, sizeof(tab), "%s \xc2\xb7 %s", g->title, gpage_name[g_page]);
		tw = draw_tab(tab, 1);
		A->snprintf(s, sizeof(s), "%d / %d", g->unlocked, g->num);
		bx0 = tw+10;
		bx1 = PANEL_R - A->text_width(s) - 8;
		if(bx1>bx0+8){
			A->put_rect(bx0, 7, bx1, 12, COL_DIM);
			if(g->num && g->unlocked)
				A->put_box(bx0+1, 8, bx0+1+(bx1-bx0-2)*g->unlocked/g->num, 11, COL_DONE);
		}
		right_at(PANEL_R, 2, DIM_COLOR, s);
		panel_text_frame();
	}
	if(item_num==0){
		g_rows_top = -1;
		if(!full)
			clear_rows_and_panel();
		A->menu_draw_string(LIST_X+8, LIST_TOP+8, DIM_COLOR, "Nothing on this page", 0, LIST_R);
		return;
	}
	// The rows' words only when the list scrolls, row by row; then the panel's (a move cleared
	// the whole list and panel, over 50 KB, and everything flickered, 2026-10-27)
	if(full || g_top!=g_rows_top){
		for(i=0; i<AROWS && g_top+i<item_num; i++){
			int y = LIST_TOP + i*AROW_H;
			if(!full)
				A->put_box(0, y-2, LIST_R+2, y+AROW_H-3, COL_CLEAR);
			ach_row_text(y, &pool[items[g_top+i]], 0);
		}
		if(!full)
			A->put_box(0, LIST_TOP-2 + i*AROW_H, LIST_R+2, 239, COL_CLEAR);
		g_rows_top = g_top;
	}
	if(!full)
		A->put_box(PANEL_X+1, TEXT_Y-2, PANEL_R-1, PANEL_B-1, COL_CLEAR);
	ach_panel_text(&pool[items[g_cur]], 0);
}


static void game_draw_pics(void)
{
	int i, slots[AROWS], big = -1;

	for(i=0; i<AROWS && g_top+i<item_num; i++){
		ACH *a = &pool[items[g_top+i]];
		slots[i] = pic_slot((a->unlocked)? PIC_BADGE : PIC_LOCKED, a->game, a->badge);
	}
	if(item_num){
		ACH *a = &pool[items[g_cur]];
		big = pic_slot((a->unlocked)? PIC_BADGE : PIC_LOCKED, a->game, a->badge);
	}
	A->vdp1_flush();
	list_begin();
	panel_quads();
	if(item_num){
		int y = LIST_TOP + (g_cur-g_top)*AROW_H;
		fill_quad(LIST_X, y, LIST_R, y+AROW_H-2, COL_SELBG);      // the selection bar, under the badge
	}
	for(i=0; i<AROWS && g_top+i<item_num; i++){
		int y = LIST_TOP + i*AROW_H;
		if(slots[i]>=0)
			pic_sprite(slots[i], LIST_X+4, y+1, 26);
		else
			pic_blank(LIST_X+4, y+1, 26, COL_DIM);
	}
	if(big>=0)
		pic_sprite(big, PIC_X+(SHOT_W-96)/2, PIC_Y, 96);
	list_end();
}


static void game_screen(int gi)
{
	int dirty = 1, full = 1, faded = 0;

	g_gi = gi;
	g_page = GP_ALL;
	g_top = g_cur = 0;
	A->screen_fade(1);
	A->carousel_reset();
	if(!set_parse(gi)){
		clear_screen();
		draw_tab(games[gi].title, 0);
		line_at(100, TEXT_COLOR, "This game's set isn't on the card.");
		hint("B: Back");
		A->screen_fade(0);
		while(1){
			u32 ctrl = A->conio_getc();
			if(ctrl && BUTTON_DOWN(ctrl, PAD_B))
				break;
			idle();
		}
		A->screen_fade(1);
		return;
	}
	build_game(gi, g_page);
	A->vdp1_flush();
	A->car_vdp1_on();
	while(1){
		u32 ctrl = A->conio_getc();
		int old = g_cur, pg = g_page;
		if(ctrl && BUTTON_DOWN(ctrl, PAD_UP) && item_num)
			g_cur = (g_cur>0)? g_cur-1 : item_num-1;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_DOWN) && item_num)
			g_cur = (g_cur<item_num-1)? g_cur+1 : 0;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_LT))
			g_page = (g_page+GP_NUM-1)%GP_NUM;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_RT))
			g_page = (g_page+1)%GP_NUM;
		else if(ctrl && (BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)) && item_num){
			A->sfx_play(SFX_OK);
			A->carousel_reset();
			details_screen(items[g_cur]);
			A->car_vdp1_on();
			dirty = full = 1;
			faded = 0;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_X)){
			A->sfx_play(SFX_OK);
			if(sort_filter(GP_NUM)){
				build_game(gi, g_page);
				g_top = g_cur = 0;
			}
			dirty = full = 1;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_Z)){
			navigate(gi);
			dirty = full = 1;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_START)){
			A->controls_popup(HELP_GAME, idle);
			dirty = full = 1;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_B)){
			A->sfx_play(SFX_BACK);
			break;
		}
		if(g_page!=pg){
			A->sfx_play(SFX_MOVE);
			build_game(gi, g_page);
			g_top = g_cur = 0;
			dirty = full = 1;
		}
		if(g_cur<g_top)
			g_top = g_cur;
		if(g_cur>=g_top+AROWS)
			g_top = g_cur-AROWS+1;
		if(g_cur!=old){
			A->sfx_play(SFX_MOVE);
			dirty = 1;
		}
		if(toast_gone){
			toast_gone = 0;
			g_rows_top = -1;
			dirty = 1;
		}
		if(dirty && A->frame_new() && A->vdp1_list_free()){
			dirty = 0;
			game_draw_text(full);                // (the words first, then the pictures)
			game_draw_pics();
			full = 0;
			if(!faded){
				A->screen_fade(0);
				faded = 1;
			}
		}
		idle();
	}
	A->screen_fade(1);
	A->carousel_reset();
}

/******************************************************************************/
// The main screen: the pages Overview, the games lists, History

static int page, top, cur;
// A held direction repeats every 100 ms (conio.c PAD_REPEAT_RATE, six frames): what waits for
// the highlight to rest waits REST frames, clearly longer, or a repeat counted as a rest and
// every step read icons and parsed the game's set after all (2026-10-27).
#define REST     12
static int rest;                     // frames the highlight has rested (the shot and clip load at REST)
static int still;                    // frames since the highlight last moved: pictures and the panel from REST

static int rows_on_page(void)
{
	return (page==PG_OVERVIEW)? OROWS : (page==PG_HISTORY)? AROWS : GROWS;
}


static void build_page(void)
{
	if(page==PG_OVERVIEW){
		int saved = hsort, savedg = hist_game;
		hsort = HSORT_RECENT;
		hist_game = -1;
		build_history();
		hsort = saved;
		hist_game = savedg;
		if(item_num>OROWS)
			item_num = OROWS;
	}else if(page==PG_HISTORY){
		build_history();
	}else{
		build_games(page);
	}
	top = cur = 0;
}


static void overview_text(void)
{
	char s[96], buf[64], f0[16], f1[16], f2[16];
	char *fig[3], *lab[3] = {"points", "beaten", "mastered"};
	int i, x, y;

	// the card: its frame on the text layer (its fill is a quad), the picture's frame, the name
	A->put_rect(10, 28, 309, 112, COL_ACCENT);
	A->put_rect(19, 41, 76, 98, COL_ACCENT);
	A->menu_draw_string(92, 36, TITLE_COLOR, (user_name[0])? user_name : "Achievements", 0, 300);
	A->put_hline(53, 92, 301, COL_DIM);
	// three figures with their labels under them, the columns as wide as their words
	A->snprintf(f0, sizeof(f0), RA_CUP "%d", tot_points);
	A->snprintf(f1, sizeof(f1), "%d", tot_beaten);
	A->snprintf(f2, sizeof(f2), "%d", tot_mastered);
	fig[0] = f0;
	fig[1] = f1;
	fig[2] = f2;
	x = 92;
	for(i=0; i<3; i++){
		int w = A->text_width(fig[i]), wl = A->text_width(lab[i]);
		A->menu_draw_string(x, 58, TEXT_COLOR, fig[i], 0, 300);
		A->menu_draw_string(x, 73, DIM_COLOR, lab[i], 0, 300);
		x += ((w>wl)? w : wl) + 18;
	}
	minutes_text(tot_minutes, buf, sizeof(buf));
	if(buf[0])
		A->snprintf(s, sizeof(s), "%c%d%c achievement%s \xc2\xb7 %c%s%c played", ESC(COL_TEXT), tot_unlocked,
		            ESC(COL_DIM), (tot_unlocked==1)? "" : "s", ESC(COL_TEXT), buf, ESC(COL_DIM));
	else
		A->snprintf(s, sizeof(s), "%c%d%c achievement%s", ESC(COL_TEXT), tot_unlocked, ESC(COL_DIM),
		            (tot_unlocked==1)? "" : "s");
	A->menu_draw_string(92, 92, DIM_COLOR, s, 0, 300);
	// the latest achievements
	A->menu_draw_string(16, 120, DIM_COLOR, (item_num)? "Latest achievements" : "No achievements earned yet", 0, 319);
	for(i=0; i<item_num; i++){
		ACH *a = &pool[unlocks[items[i]].ach];
		char m[24];
		y = OROW_TOP + i*OROW_H;
		A->menu_draw_string(50, y-1, TEXT_COLOR, a->title, 0, 308);
		minutes_text(a->min, m, sizeof(m));
		A->snprintf(s, sizeof(s), "%s \xc2\xb7 " RA_CUP "%d points%s%s", games[a->game].title, a->points, (m[0])? " \xc2\xb7 at " : "", m);
		A->menu_draw_string(50, y+13, DIM_COLOR, s, 0, 308);
	}
}


// The rows' words change only when the list scrolls (the highlight is a VDP1 quad under them),
// so a move redraws them only then: redrawn at every move, they flickered (2026-10-27). The
// top row they were last drawn from; -1 after anything else wrote the screen.
static int rows_top = -1;

static void main_draw_text(int full)
{
	int i;

	if(page==PG_OVERVIEW){
		if(full){
			clear_screen();
			draw_tab(page_name[page], 1);
			overview_text();
		}
		return;                                           // (a move only moves the bar, a quad)
	}
	int rh = (page==PG_HISTORY)? AROW_H : GROW_H, n = (page==PG_HISTORY)? AROWS : GROWS;
	if(full){
		clear_screen();
		draw_tab(page_name[page], 1);
		panel_text_frame();
	}else{
		A->put_box(PANEL_X, 0, 319, 18, COL_CLEAR);
	}
	draw_position(cur, item_num);
	if(item_num==0){
		rows_top = -1;
		if(!full)
			clear_rows_and_panel();
		A->menu_draw_string(LIST_X+8, LIST_TOP+8, DIM_COLOR, "Nothing on this page", 0, LIST_R);
		return;
	}
	// A scroll: each row cleared and drawn in turn, top first, so a row is back before the beam
	// reaches it (one clear of the whole list took longer than the vblank). The games' panel
	// waits for the highlight to rest unless the game's set is parsed already: its to-do
	// figures need the set, a card read of the whole file (Dragon Force's a long one), which
	// made holding Down crawl.
	if(full || top!=rows_top){
		for(i=0; i<n && top+i<item_num; i++){
			int y = LIST_TOP + i*rh;
			if(!full)
				A->put_box(0, y-2, LIST_R+2, y+rh-3, COL_CLEAR);
			if(page==PG_HISTORY)
				ach_row_text(y, &pool[unlocks[items[top+i]].ach], 1);
			else
				game_row_text(y, &games[items[top+i]]);
		}
		if(!full)
			A->put_box(0, LIST_TOP-2 + i*rh, LIST_R+2, 239, COL_CLEAR);   // below the last row
		rows_top = top;
	}
	if(!full)
		A->put_box(PANEL_X+1, TEXT_Y-2, PANEL_R-1, PANEL_B-1, COL_CLEAR);
	if(page==PG_HISTORY){
		ach_panel_text(&pool[unlocks[items[cur]].ach], 1);
	}else if(full || still>=REST || games[items[cur]].first!=-1){
		set_parse(items[cur]);                            // (for the to-do figures)
		game_panel_text(items[cur]);
	}
}


static void main_draw_pics(void)
{
	int i, slots[AROWS], big = -1, n = rows_on_page();

	pic_budget = (still<REST)? 1 : 99;   // while the highlight moves, one card read a redraw (an
	                                     // icon is 4.6 KB; the rest fill in once it has rested)
	if(page==PG_OVERVIEW){
		for(i=0; i<item_num; i++){
			ACH *a = &pool[unlocks[items[i]].ach];
			slots[i] = pic_slot(PIC_BADGE, a->game, a->badge);
		}
		A->vdp1_flush();
		list_begin();
		fill_quad(11, 29, 308, 111, COL_BAR);
		if(avatar_ok)
			avatar_sprite(20, 42, 56);
		if(item_num){
			int y = OROW_TOP + cur*OROW_H;
			fill_quad(8, y-1, 311, y+OROW_H-3, COL_SELBG);      // the selection bar, under the badge
		}
		for(i=0; i<item_num; i++){
			int y = OROW_TOP + i*OROW_H;
			if(slots[i]>=0)
				pic_sprite(slots[i], 16, y, 26);
			else
				pic_blank(16, y, 26, COL_DIM);
		}
		list_end();
		return;
	}
	for(i=0; i<n && top+i<item_num; i++){
		if(page==PG_HISTORY){
			ACH *a = &pool[unlocks[items[top+i]].ach];
			slots[i] = pic_slot(PIC_BADGE, a->game, a->badge);
		}else{
			slots[i] = pic_slot(PIC_ICON, items[top+i], games[items[top+i]].icon);
		}
	}
	if(item_num && page==PG_HISTORY){
		ACH *a = &pool[unlocks[items[cur]].ach];
		big = pic_slot(PIC_BADGE, a->game, a->badge);
	}
	A->vdp1_flush();
	list_begin();
	panel_quads();
	if(item_num){
		int rh = (page==PG_HISTORY)? AROW_H : GROW_H, y = LIST_TOP + (cur-top)*rh;
		fill_quad(LIST_X, y, LIST_R, y+rh-2, COL_SELBG);          // the selection bar, under the picture
	}
	for(i=0; i<n && top+i<item_num; i++){
		int y = LIST_TOP + i*((page==PG_HISTORY)? AROW_H : GROW_H);
		if(page==PG_HISTORY){
			if(slots[i]>=0)
				pic_sprite(slots[i], LIST_X+4, y+1, 26);
			else
				pic_blank(LIST_X+4, y+1, 26, COL_DIM);
		}else{
			if(slots[i]>=0)
				pic_sprite(slots[i], LIST_X+4, y+4, 32);
			else
				pic_blank(LIST_X+4, y+4, 32, COL_DIM);
		}
	}
	if(page==PG_HISTORY){
		if(big>=0)
			pic_sprite(big, PIC_X+(SHOT_W-96)/2, PIC_Y, 96);
	}else if(item_num && !(vid_game==items[cur] && video_sprite()) && shot_game==items[cur]){
		shot_sprite();                                    // the shot until the clip plays
	}
	list_end();
}


// The clip stopped cleanly, as the grid does (video_off()): no frame drawn, three frames shown
// without its sprite, then the player released and its read, if any, drained.
static void video_stop(void)
{
	int f = 0;

	if(A->version<3 || vid_game<0)
		return;
	A->video_hide();
	vid_hidden = 1;
	if(A->vdp1_list_free())
		main_draw_pics();
	while(f<3){
		if(A->frame_new())
			f += 1;
		A->vdp1_pump();
	}
	A->video_select(-1);
	while(A->video_busy())
		A->video_tick(0);
	vid_game = -1;
}


static void main_screen(void)
{
	int dirty = 1, full = 1, faded = 0;

	page = PG_OVERVIEW;
	build_page();
	A->vdp1_flush();
	A->car_vdp1_on();
	if(A->version>=3)
		A->video_to_sprite(VIDEO_VRAM);
	while(1){
		u32 ctrl = A->conio_getc();
		int old = cur, oldpage = page, n = rows_on_page(), nf;
		if(ctrl && BUTTON_DOWN(ctrl, PAD_UP) && item_num)
			cur = (cur>0)? cur-1 : item_num-1;         // (round at the ends, 2026-10-27)
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_DOWN) && item_num)
			cur = (cur<item_num-1)? cur+1 : 0;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_LT))
			page = (page+PG_NUM-1)%PG_NUM;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_RT))
			page = (page+1)%PG_NUM;
		else if(ctrl && (BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)) && item_num){
			A->sfx_play(SFX_OK);
			video_stop();
			if(page==PG_OVERVIEW || page==PG_HISTORY){
				A->carousel_reset();
				details_screen(unlocks[items[cur]].ach);
			}else{
				int keep_cur = cur, keep_top = top;
				game_screen(items[cur]);
				totals();
				build_page();
				cur = keep_cur;
				top = keep_top;
				if(cur>=item_num)
					cur = (item_num)? item_num-1 : 0;
			}
			A->car_vdp1_on();
			dirty = full = 1;
			faded = 0;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_Z) && item_num){
			int gi = (page==PG_OVERVIEW || page==PG_HISTORY)? unlocks[items[cur]].game : items[cur];
			video_stop();
			rest = 0;
			if(gi>=0)
				navigate(gi);                  // (back here only on "No, stay")
			dirty = full = 1;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_X) && page!=PG_OVERVIEW){
			A->sfx_play(SFX_OK);
			if(sort_filter(page))
				build_page();
			dirty = full = 1;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_Y)){
			A->sfx_play(SFX_OK);
			video_stop();
			diag_screen();
			A->car_vdp1_on();
			dirty = full = 1;
			faded = 0;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_START)){
			A->controls_popup((page==PG_OVERVIEW)? HELP_OVERVIEW : (page==PG_HISTORY)? HELP_HISTORY : HELP_GAMES, idle);
			dirty = full = 1;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_B)){
			A->sfx_play(SFX_BACK);
			video_stop();
			break;
		}
		if(page!=oldpage){
			A->sfx_play(SFX_MOVE);
			video_stop();
			build_page();
			still = 0;
			dirty = full = 1;
			n = rows_on_page();
		}
		if(cur<top)
			top = cur;
		if(cur>=top+n)
			top = cur-n+1;
		if(cur!=old){
			A->sfx_play(SFX_MOVE);
			rest = still = 0;
			dirty = 1;
			if(vid_game>=0 && A->version>=3 && !vid_hidden){  // another game: its clip hidden now and
				A->video_hide();                              // released three frames on (grid.c's way).
				vid_hidden = 1;                               // Hidden only, it kept reading its chunks
				vid_stop_f = 3;                               // and every card read waited (2026-10-27)
			}
		}
		// the gameplay shot once the highlight has rested, then the clip
		if(page!=PG_OVERVIEW && page!=PG_HISTORY && item_num){
			int gi = items[cur];
			if(shot_game!=gi || vid_game!=gi){
				if(++rest==REST){
					if(shot_load(gi))
						dirty = 1;
					video_start(gi);
				}
			}
		}
		nf = A->frame_new();
		if(vid_stop_f>0 && nf && --vid_stop_f==0){
			A->video_select(-1);                              // (its last read drains in idle())
			vid_game = -1;
		}
		if(toast_gone){
			toast_gone = 0;
			rows_top = -1;
			dirty = 1;
		}
		if(nf && ++still==REST)
			dirty = 1;                                        // rested: the pictures left blank
		if(dirty && nf && A->vdp1_list_free()){
			dirty = 0;
			main_draw_text(full);                             // (the words first, the beam above them;
			main_draw_pics();                                 // then the pictures, whose reads take time)
			full = 0;
			if(!faded){
				A->screen_fade(0);
				faded = 1;
			}
		}else if(vid_game>=0 && !vid_hidden && nf && A->vdp1_list_free()){
			main_draw_pics();                                 // the clip's newest frame
		}
		idle();
	}
	if(A->version>=3)
		A->video_to_sprite(0);
}

/******************************************************************************/

void app_main(const APP_API *api)
{
	int i;

	A = api;
	if(A->version<2){
		A->toast_show("The menu is older than this app.", 3000);
		return;
	}
	A->screen_fade(1);
	A->carousel_reset();
	if(load_index()<=0){
		while(1){
			u32 ctrl;
			clear_screen();
			line_at(12, TITLE_COLOR, "Achievements");
			line_at(90, TEXT_COLOR, "No achievement sets on the card.");
			line_at(112, DIM_COLOR, "Run tools/ratool on your PC to fetch them.");
			hint("B: Main menu   Y: Last game");
			A->screen_fade(0);
			while(1){
				ctrl = A->conio_getc();
				if(ctrl && (BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_Y)))
					break;
				idle();
			}
			if(BUTTON_DOWN(ctrl, PAD_B))
				break;
			diag_screen();
		}
	}else{
		load_profile();
		load_hidden();
		load_unlocks();
		load_status();
		for(i=0; i<game_num; i++)
			if(games[i].unlocked>0)
				set_parse(i);
		pin_pool = pool_num;                 // (kept by sets_drop())
		pin_arena = arena_ptr;
		unlocks_upgrade();
		totals();
		load_icons();
		avatar_load();
		main_screen();
	}
	A->screen_fade(1);
	A->carousel_reset();
}

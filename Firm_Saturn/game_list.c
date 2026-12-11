/*
 * The game list (the MCU's IMGINFO) and what the game screens share about it: names, groups of
 * discs, status records, game info, launching, the Settings menu; the category menu; and the
 * list of homebrew files for "Load Binary". The games themselves are shown by the carousel
 * (carousel.c) and the grid (grid.c), which replaced the list view (2026-10-24).
 */

#include "main.h"
#include "smpc.h"
#include "vdp2.h"

/******************************************************************************/

#define LIST_ROWS 13      // no footer bar: one more row than other menus

// Controls pop-ups (Start)
#define BINS_HELP     "A / C\tRun\nZ\tRun with the CD drive on\nL / R\tPage\nB\tBack"

static int total_page, page;

static u16 *vis_list = (u16*)GLIST_VIS_ADDR;
static GSTAT_REC **list_recs = (GSTAT_REC**)GLIST_REC_ADDR;
static GSTAT_REC **list_info = (GSTAT_REC**)GLIST_INFO_ADDR;   // game info record per entry
static u16 *list_grp = (u16*)GLIST_GROUP_ADDR;     // first disc of each entry's group
static u8  *list_ndisc = (u8*)GLIST_DISCS_ADDR;    // discs per group, at its first disc
static int vis_num;
static int cur_category = -1;
static int open_req = -1;              // game_open_request(): the game whose case select_game() opens (-1 none)

MENU_DESC sel_menu;

/******************************************************************************/


char *list_name(int index)
{
	int *disc_path = (int *)(IMGINFO_ADDR+0x04);
	char *path_str = (char*)(IMGINFO_ADDR);

	return path_str + LE32(&disc_path[index]);
}


int list_count(void)
{
	int num = LE32((u8*)(IMGINFO_ADDR));
	return (num>GLIST_MAX)? GLIST_MAX : num;
}


// Status key of a game: its folder name, prefixed by the category when categories are used.
static void game_key(int index, char *key, int size)
{
	if(cur_category>=0){
		snprintf(key, size, "%s/%s", (char*)(SYSINFO_ADDR+0x0e80+cur_category*32), list_name(index));
	}else{
		snprintf(key, size, "%s", list_name(index));
	}
	key[size-1] = 0;
}


// Profiles: the games for admins only (hidden.txt, profile.c) taken out of the list for anyone
// else, after SSCMD_LISTDISC built it: IMGINFO's offsets compacted and its count lowered. The
// MCU reads the same table (load_disc()), so the indexes stay right. Keys as status.txt's
// (game_key()): cur_category must be set first. Harmless done twice.
void list_filter_hidden(void)
{
	int *off = (int*)(IMGINFO_ADDR+0x04);
	int i, n = 0, num = list_count();
	char key[GSTAT_KEY_MAX+1];

	if(!profile_on() || profile_admin())
		return;
	for(i=0; i<num; i++){
		game_key(i, key, sizeof(key));
		if(!profile_hidden(key))
			off[n++] = off[i];
	}
	LE32W((void*)IMGINFO_ADDR, n);
}


GSTAT_REC *list_rec(int index, int create)
{
	if(list_recs[index]==NULL && create){
		char key[GSTAT_KEY_MAX];
		game_key(index, key, sizeof(key));
		list_recs[index] = gstat_lookup(key, 1);
	}
	return list_recs[index];
}


int list_status(int index)
{
	GSTAT_REC *rec = list_recs[index];
	return (rec)? rec->status : GSTAT_UNPLAYED;
}


/******************************************************************************/
// Multi-disc groups: entries whose display names agree up to " (Disc " are one game, which
// the carousel shows as one box. tools/boxtool names box images by the same key.


// The group key of an entry: its display name cut off at " (Disc ".
void list_group_name(int index, char *out, int size)
{
	char *t = list_title(index);
	int n = 0;

	while(t[n] && n<size-1){
		if(strncmp(t+n, " (Disc ", 7)==0)
			break;
		out[n] = t[n];
		n += 1;
	}
	while(n>0 && out[n-1]==' ')
		n -= 1;
	out[n] = 0;
}


static void build_groups(void)
{
	char a[GSTAT_KEY_MAX], b[GSTAT_KEY_MAX];
	u16 *slot = (u16*)GLIST_GHASH_ADDR;     // entry+1, 0 = empty
	int i, num = list_count();

	memset(slot, 0, 8192*2);
	for(i=0; i<num; i++){
		u32 h = 0x811c9dc5;
		char *p;

		list_group_name(i, a, sizeof(a));
		for(p=a; *p; p++){
			h ^= (u8)*p;
			h *= 0x01000193;
		}

		int s = h&8191;
		list_grp[i] = i;
		list_ndisc[i] = 0;
		while(slot[s]){
			int j = slot[s]-1;
			list_group_name(j, b, sizeof(b));
			if(strcmp(a, b)==0){
				list_grp[i] = j;
				break;
			}
			s = (s+1)&8191;
		}
		if(list_grp[i]==i)
			slot[s] = i+1;
		if(list_ndisc[list_grp[i]]<255)
			list_ndisc[list_grp[i]] += 1;
	}
}


// List index of the first disc of the entry's game.
int list_group(int index)
{
	return list_grp[index];
}


// Discs in the entry's game (1 for a single-disc game).
int list_discs(int index)
{
	return list_ndisc[list_grp[index]];
}


// The disc that stands for game `head` (its first disc): the one played last, else itself.
int list_rep(int head)
{
	int i, num = list_count(), rep = head;
	u32 best = 0;

	if(list_discs(head)==1)
		return head;
	for(i=head; i<num; i++){
		GSTAT_REC *r = list_rec(i, 0);
		if(list_group(i)==head && r && r->seq>best){
			best = r->seq;
			rep = i;
		}
	}
	return rep;
}


// Game `head`'s time played, minutes: all its discs'.
int list_minutes(int head)
{
	int i, n = 0, num = (list_discs(head)==1)? head+1 : list_count();

	for(i=head; i<num; i++){
		GSTAT_REC *r = list_rec(i, 0);
		if(list_group(i)==head && r)
			n += r->minutes;
	}
	return n;
}


// Is any of game `head`'s discs a favorite?
int list_fav(int head)
{
	int i, num = list_count();

	for(i=head; i<num; i++){
		GSTAT_REC *r = list_rec(i, 0);
		if(list_group(i)==head && r && r->fav)
			return 1;
	}
	return 0;
}


static void load_list_recs(void)
{
	char key[GSTAT_KEY_MAX];
	int i, num = list_count();

	gstat_load();
	for(i=0; i<num; i++){
		game_key(i, key, sizeof(key));
		list_recs[i] = gstat_lookup(key, 0);
		list_info[i] = gstat_info(list_name(i));
	}
	build_groups();
}


// Game info from gameinfo.txt; 0 / NULL when it doesn't list the game.
int list_players(int index)
{
	return (list_info[index])? list_info[index]->players : 0;
}


int list_year(int index)
{
	return (list_info[index])? list_info[index]->year : 0;
}


char *list_genre(int index)
{
	return (list_info[index])? ginfo_genre(list_info[index]->genre) : NULL;
}


// Offset of the game's entry in gameabout.txt + 1; 0 = none.
u32 list_about(int index)
{
	return (list_info[index])? list_info[index]->about : 0;
}


// Community rating x10 (39 = 3.9 of 5); 0 = none.
int list_rating(int index)
{
	return (list_info[index])? list_info[index]->rating : 0;
}


// The name to show: the alias from gameinfo.txt, else the folder name.
char *list_title(int index)
{
	char *title = (list_info[index])? ginfo_str(list_info[index]->title) : NULL;
	return (title)? title : list_name(index);
}


static char *regions[] = {
	"USA", "Japan", "Europe", "World", "Brazil", "Korea", "Asia", "Taiwan",
	"France", "Germany", "Spain", "Italy", "UK", NULL,
};

// Folder name without "(...)" and "[...]" tags: "Astal (USA) (Disc 1) [!]" -> "Astal".
// *region gets the first known region tag ("USA", ...) or NULL, *disc the disc number or 0.
// Either pointer may be NULL. Returns the length of out.
int clean_name(char *name, char *out, int size, char **region, int *disc)
{
	char *p, *grp = NULL;
	int depth = 0, n = 0, i;

	if(region) *region = NULL;
	if(disc) *disc = 0;

	for(p=name; *p; p++){
		char c = *p;
		if(c=='(' || c=='['){
			if(depth==0)
				grp = p+1;
			depth += 1;
			continue;
		}
		if((c==')' || c==']') && depth>0){
			depth -= 1;
			if(depth==0 && grp){
				for(i=0; regions[i]; i++){
					int len = strlen(regions[i]);
					if(strncmp(grp, regions[i], len)==0 && (grp[len]==')' || grp[len]==',')){
						if(region && *region==NULL)
							*region = regions[i];
						break;
					}
				}
				if(disc && strncmp(grp, "Disc ", 5)==0){
					*disc = grp[5]-'0';
				}
			}
			continue;
		}
		if(depth>0)
			continue;
		// Collapse runs of spaces and drop leading ones.
		if(c==' ' && (n==0 || out[n-1]==' '))
			continue;
		if(n<size-1)
			out[n++] = c;
	}
	while(n>0 && out[n-1]==' ')
		n -= 1;
	out[n] = 0;

	if(n==0){
		strncpy(out, name, size-1);
		out[size-1] = 0;
		n = strlen(out);
	}
	return n;
}


/******************************************************************************/
// Launching and play data


static void note_launch(int index)
{
	GSTAT_REC *rec = list_rec(index, 1);
	u32 date;
	u16 time;

	if(rec==NULL)
		return;

	if(rec->status==GSTAT_UNPLAYED)
		rec->status = GSTAT_PLAYING;
	rec->plays += 1;
	rec->seq = gstat_next_seq();
	if(smpc_rtc(&date, &time)==0){
		rec->date = date;
		rec->time = time;
	}
	gstat_save();
}


// Load and boot game `index`. Only returns if that fails, with the error code.
int launch_game(int index)
{
	char pt[GSTAT_KEY_MAX+40];
	int retv;

	// Playtime: the file the MCU counts this game's minutes in while it runs (it looks for it
	// as the disc loads); gstat_load() adds them to its record at the next start. Whose
	// minutes: the user playing (profile.c), before the key
	strcpy(pt, "00000\t00000\t00000\t");
	strcpy(pt+18, profile_id());
	retv = strlen(pt);
	pt[retv++] = '\t';
	game_key(index, pt+retv, GSTAT_KEY_MAX);
	retv = strlen(pt);
	pt[retv++] = '\n';
	write_file(PLAYTIME_FILE, -1, retv, pt);

	mcu_finish();
	SS_ARG = index;
	SS_CMD = SSCMD_LOADDISC;
	while(SS_CMD);

	retv = (short)SS_ARG;
	if(retv)
		return retv;

	note_launch(index);
	RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;
	ret->magic = RETURN_MAGIC;             // A+B+C+Start comes back to this list (menu_return())
	ret->category = cur_category;
	ret->back = 0;
	ret->game = -1;

	screen_fade(1);
	screen_boot_reset();
	retv = bios_cd_cmd(0);
	screen_boot_restore();

	return retv;
}


/******************************************************************************/
// The list of homebrew files (Load Binary): SSCMD_LISTBINS puts them in IMGINFO.


static void build_vis_list(void)
{
	int i, num = list_count();

	vis_num = 0;
	for(i=0; i<num; i++)
		vis_list[vis_num++] = i;
	total_page = (vis_num+LIST_ROWS-1)/LIST_ROWS;
}


static void fill_selmenu(void)
{
	char tmp[128];
	int i;

	for(i=0; i<LIST_ROWS; i++){
		int pos = page*LIST_ROWS+i;
		if(pos>=vis_num)
			break;
		// xxxx@xxxx
		snprintf(tmp, 128, "%s", list_name(vis_list[pos]));
		char *p = strchr(tmp, '@');
		if(p) *p = 0;
		tmp[127] = 0;
		add_menu_item(&sel_menu, tmp);
	}
	strcpy(sel_menu.title, "Select File");
}


static int cur_index(void)
{
	return vis_list[page*LIST_ROWS + sel_menu.current];
}


// The position counter in the header.
static void list_draw_side(void)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%d / %d", (vis_num)? page*LIST_ROWS+sel_menu.current+1 : 0, vis_num);
	put_box(232, 0, fbw-1, 20, COL_BAR);
	menu_draw_string(fbw-12-text_width(buf), 3, BAR_COLOR(COL_DIM), buf, 0, fbw-1);
}


static int hint_pending;      // show "START: Controls" once the list is drawn

static void list_hook(MENU_DESC *menu)
{
	list_draw_side();
	if(hint_pending){
		hint_show();
		hint_pending = 0;
	}
}


// Exported through the function table at 0x02000f34.
void page_update(int up)
{
	MENU_DESC *menu = &sel_menu;

	menu->num = 0;
	fill_selmenu();

	menu->current = (up)? menu->num-1: 0;
	if(menu->current<0)
		menu->current = 0;
	draw_menu_frame(menu);
}


static void move_to(int current)
{
	menu_update(&sel_menu, current);
	list_draw_side();
}


int run_binary(int index, int run)
{
	char bin_name[128];
	int load_addr = 0x06004000;

	sprintf(bin_name, "/SAROO/BIN/%s", list_name(index));
	char *p = strchr(bin_name, '@');
	if(p){
		load_addr = strtoul(p+1, NULL, 16, NULL);
	}

	int retv = read_file(bin_name, 0, 0, (void*)load_addr);
	if(retv<0)
		return retv;

	int offset = 0;
	u32 *xbuf = (u32*)load_addr;
	if(xbuf[0]==0x53454741 && xbuf[1]==0x20534547)
		offset = 0x0f00;

	if(run){
		printk("Jump to %08x ...\n", load_addr);
		screen_boot_reset();
		void (*go)(void) = (void(*)(void))(load_addr+offset);
		go();
	}else{
		printk("Load to %08x ...\n", load_addr);
	}

	return 0;
}


// Per-game Settings (the carousel's X, the box view's and the grid's Z): a pop-up over the
// screen (choice_popup()), then settings_apply() once the caller has the MCU free.

#define OPT_FAVORITE   0
#define OPT_COMPLETED  1
#define OPT_NEW        2
#define OPT_PLAYING    3
#define OPT_UNRECENT   4
#define OPT_CDPLAYER   5
#define OPT_ADMIN      6               // profiles: the game for admins only, or for everyone

static char settings_text[7][64];
static int settings_opt[7];
static int settings_num;


static void settings_item(int opt, char *text, int current)
{
	snprintf(settings_text[settings_num], 64, "%s%c%s", text, COL_ESC+COL_DIM, (current)? "  (current)" : "");
	settings_opt[settings_num++] = opt;
}


// Settings for game `index`: a pop-up over the screen, which keeps moving (idle). Returns the
// option chosen, -1 for none; settings_apply() carries it out.
int game_settings(int index, void (*idle)(void))
{
	GSTAT_REC *rec = list_rec(index, 0);
	int st = list_status(index), i;
	char name[96], *items[7];

	settings_num = 0;
	snprintf(settings_text[0], 64, "%c◆ %c%s", COL_ESC+COL_FAV, COL_ESC+COL_TEXT,
			(rec && rec->fav)? "Remove from Favorites" : "Add to Favorites");
	settings_opt[settings_num++] = OPT_FAVORITE;
	settings_item(OPT_COMPLETED, "Mark as Completed", st==GSTAT_COMPLETED);
	settings_item(OPT_NEW,       "Mark as New",       st==GSTAT_UNPLAYED);
	settings_item(OPT_PLAYING,   "Mark as Playing",   st==GSTAT_PLAYING);
	if(rec && rec->seq){
		settings_item(OPT_UNRECENT, "Remove from Recently Played", 0);
	}
	settings_item(OPT_CDPLAYER, "Open in CD Player", 0);
	if(profile_on() && profile_admin()){
		game_key(index, name, sizeof(name));
		settings_item(OPT_ADMIN, (profile_hidden(name))? "Show to Everyone" : "Admins Only", 0);
	}

	for(i=0; i<settings_num; i++)
		items[i] = settings_text[i];
	clean_name(list_title(index), name, sizeof(name), NULL, NULL);
	i = choice_popup(name, items, settings_num, 0, idle);
	return (i<0)? -1 : settings_opt[i];
}


// Carry out Settings' choice for game `index`. The MCU must be free (the save goes through it):
// the caller lets its reads finish and stops the video first. Returns 1, or <0 if status.txt
// couldn't be saved. "Open in CD Player" loads the image and opens it in the BIOS CD player
// (e.g. for audio tracks): it doesn't return. B or START there comes back to the game.
int settings_apply(int index, int opt)
{
	GSTAT_REC *rec;

	if(opt==OPT_CDPLAYER){
		SS_ARG = index;
		SS_CMD = SSCMD_LOADDISC;
		while(SS_CMD);

		RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;
		ret->magic = RETURN_MAGIC;         // B or START in the player: back to this list
		ret->category = cur_category;
		ret->back = RETURN_GAME;
		ret->game = -1;
		use_sys_load = 0;
		screen_fade(1);
		screen_boot_reset();
		my_cdplayer();
		return 0;
	}
	if(opt==OPT_ADMIN){
		char key[GSTAT_KEY_MAX+1];
		game_key(index, key, sizeof(key));
		return (profile_hide(key, !profile_hidden(key))<0)? -1 : 1;
	}

	rec = list_rec(index, 1);
	if(rec==NULL)
		return -1;

	switch(opt){
	case OPT_FAVORITE:  rec->fav ^= 1;                    break;
	case OPT_COMPLETED: rec->status = GSTAT_COMPLETED;    break;
	case OPT_NEW:       rec->status = GSTAT_UNPLAYED;     break;
	case OPT_PLAYING:   rec->status = GSTAT_PLAYING;      break;
	case OPT_UNRECENT:  rec->seq = 0;                     break;
	}

	return (gstat_save()<0)? -1 : 1;
}


/******************************************************************************/


static int sel_handle(int ctrl)
{
	MENU_DESC *menu = &sel_menu;

	if(BUTTON_DOWN(ctrl, PAD_UP)){
		if(menu->current>0){
			move_to(menu->current-1);
		}else if(page>0){
			page -= 1;
			page_update(1);
		}else if(total_page>1){
			page = total_page-1;
			page_update(1);
		}
	}else if(BUTTON_DOWN(ctrl, PAD_DOWN)){
		if(menu->current<(menu->num-1)){
			move_to(menu->current+1);
		}else if((page+1)<total_page){
			page += 1;
			page_update(0);
		}else if(total_page>1){
			page = 0;
			page_update(0);
		}
	}else if(BUTTON_DOWN(ctrl, PAD_LT)){
		if(total_page>1){
			page -= 1;
			if(page<0){
				page = total_page-1;
			}
			page_update(0);
		}
	}else if(BUTTON_DOWN(ctrl, PAD_RT)){
		if(total_page>1){
			page += 1;
			if(page>=total_page){
				page = 0;
			}
			page_update(0);
		}
	}else if((BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C) || BUTTON_DOWN(ctrl, PAD_Z)) && (total_page>0)){
		// Z: with the CD drive on
		char buf[40];
		menu_status(menu, "Loading file...");
		if(BUTTON_DOWN(ctrl, PAD_Z))
			cdblock_on(0);
		int retv = run_binary(cur_index(), 1);
		if(retv){
			sprintf(buf, "File load failed! %d", retv);
			menu_status(menu, buf);
		}
	}else if(BUTTON_DOWN(ctrl, PAD_B)){
		return MENU_EXIT;
	}

	return 0;
}


// Games of the current category: the carousel first when there are recent games or favorites,
// else the grid; Y slides between them, B goes back.
void select_game(void)
{
	int grid = 0, slid = 0;

	// Stop the MCU's background-GIF decoder (the boot menu's animation; SELECT_EXIT below starts
	// it again). While it runs, the MCU's card reads into SDRAM can fail: gameinfo.txt read -1 at
	// start-up on hardware (2026-10-25), so no game had any info. The list view this replaced
	// stopped it on entry (SELECT_ENTER); the carousel only did so when it asked for a cover.
	SS_ARG = 0xffff;                          // (an index of 0xffff loads nothing)
	SS_CMD = SSCMD_LOADDISC;
	while(SS_CMD);

	load_list_recs();
	carousel_new_list();
	sfx_init();                                // (here, not only in the carousel: the grid can come
	                                           // first, and the launch sweep must be back from the
	                                           // main menu's sound, sfx_lend())
	if(open_req>=0 && open_req<list_count()){  // an app's "Navigate to this game" (open_game()):
		grid_open(open_req);                   // the grid on it, and its case out at once
		grid = 1;
	}
	open_req = -1;

	while(1){
		if(!grid){
			int retv = carousel_run(slid);
			if(retv==CAR_BACK)
				break;
			grid = 1;
			slid = (retv==CAR_LIST);           // CAR_EMPTY: nothing on screen to slide away
		}else{
			if(grid_run(slid)==GRID_BACK)
				break;
			grid = 0;                          // the carousel comes back the way the grid came
		}
	}

	SS_ARG = SELECT_EXIT;
	SS_CMD = SSCMD_SELECT;
}


void select_bins(void)
{
	SS_CMD = SSCMD_LISTBINS;
	while(SS_CMD);

	page = 0;
	build_vis_list();
	memset(&sel_menu, 0, sizeof(sel_menu));
	sel_menu.handle = sel_handle;
	sel_menu.draw_hook = list_hook;
	sel_menu.help = BINS_HELP;
	hint_pending = 1;
	fill_selmenu();
	menu_run(&sel_menu);

	SS_ARG = 0;
	SS_CMD = SSCMD_LISTDISC;
	while(SS_CMD);
	list_filter_hidden();
}


/******************************************************************************/
// Category menu


MENU_DESC category_menu;


static int category_handle(int ctrl)
{
	MENU_DESC *menu = &category_menu;

	if(menu_default(menu, ctrl))
		return 0;

	if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)){
		int index = menu->current;

		SS_ARG = index;
		SS_CMD = SSCMD_LISTDISC;
		while(SS_CMD);

		cur_category = index;
		list_filter_hidden();
		select_game();
		return MENU_RESTART;
	}else if(BUTTON_DOWN(ctrl, PAD_B)){
		return MENU_EXIT;
	}

	return 0;
}


// _main(): open_game()'s game (an app's "Navigate to this game"), for select_game() once the
// list is there.
void game_open_request(int index)
{
	open_req = index;
}


int list_category(void)
{
	return cur_category;
}


// Back from a game (A+B+C+Start): the games of its category, the carousel where it was.
void resume_games(int category)
{
	cur_category = -1;
	if(category>=0 && category<*(u8*)(SYSINFO_ADDR+0x0c)){
		SS_ARG = category;
		SS_CMD = SSCMD_LISTDISC;
		while(SS_CMD);
		cur_category = category;
	}
	list_filter_hidden();                  // (the start-up's list, or the category's)
	select_game();
}


void select_category(void)
{
	int category_num = *(u8*)(SYSINFO_ADDR+0x0c);
	if(category_num==0){
		cur_category = -1;
		list_filter_hidden();              // (the start-up's list)
		return select_game();
	}

	memset(&category_menu, 0, sizeof(category_menu));
	category_menu.handle = category_handle;

	int i;
	for(i=0; i<category_num; i++){
		char *cat_name = (char*)(SYSINFO_ADDR+0x0e80+i*32);
		add_menu_item(&category_menu, cat_name);
	}

	strcpy(category_menu.title, "Select Game Category");
	menu_run(&category_menu);
}


/******************************************************************************/

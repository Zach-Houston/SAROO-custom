/*
 * Profiles: who's playing (profile.h for the files and the SDRAM record; devdocs/menu/profiles.md).
 *
 * At power-up _main() calls profile_init(): profiles.txt read; off (or no file yet), and the
 * menu is as it always was, the admin on the root files. On, and the user chosen earlier (in
 * PROFILE_REC, across games and resets) goes on; none chosen, the profiles app runs and picks
 * one (first start: makes the file). Then profile_apply(): the MCU's save files switched to
 * the user's folder (SSCMD_PROFILE, only when they aren't there already), status.txt's path
 * set, hidden.txt read. The game list leaves the hidden games out for non-admins
 * (game_list.c list_filter_hidden()); admins hide and show a game from Settings (profile_hide()).
 */

#include "main.h"
#include "profile.h"


static PROFILE_REC *rec = (PROFILE_REC*)PROFILE_REC_ADDR;
static char *text = (char*)PROFILE_TEXT_ADDR;  // hidden.txt as read (profiles.txt before it)
static int text_len;                           // ... its length (0: none)
static char status_path[64];
static char avatar[12];                        // the user's picture's name (profiles.txt)
static char name[PROFILE_NAME_MAX+1];          // ... and their name
static int icon_ok;                            // its .ico is at PROFILE_ICON_ADDR


/******************************************************************************/
// profiles.txt


// Line by line through text (modified: lines ended). f[0..n-1] the fields; the fields found.
static int fields(char *line, char **f, int n)
{
	int nf = 1;

	f[0] = line;
	while(nf<n){
		char *tab = strchr(f[nf-1], '\t');
		if(tab==NULL)
			break;
		*tab = 0;
		f[nf++] = tab+1;
	}
	return nf;
}


// profiles.txt, read into text and ended: *on from its first line; 1 if `id` is listed, its
// admin flag in *admin.
static int parse_profiles(int len, char *id, int *on, int *admin)
{
	char *line = text, *f[6];
	int found = 0;

	*on = 0;
	text[len] = 0;
	while(*line){
		char *next = strchr(line, '\n'), *cr;
		if(next)
			*next++ = 0;
		else
			next = line+strlen(line);
		cr = strchr(line, '\r');
		if(cr)
			*cr = 0;
		if(line[0] && line[0]!='#'){
			int nf = fields(line, f, 6);       // (a sixth field: the non-admin passcode's hash)
			if(strcmp(f[0], "profiles")==0 && nf>=2)
				*on = (strcmp(f[1], "on")==0);
			else if(nf>=2 && strcmp(f[0], id)==0){
				found = 1;
				*admin = (f[1][0]=='A');
				avatar[0] = 0;
				if(nf>=4 && f[3][0]!='-'){
					strncpy(avatar, f[3], sizeof(avatar)-1);
					avatar[sizeof(avatar)-1] = 0;
				}
				name[0] = 0;
				if(nf>=5){
					strncpy(name, f[4], sizeof(name)-1);
					name[sizeof(name)-1] = 0;
				}
			}
		}
		line = next;
	}
	return found;
}


static void set_user(char *id, int admin, int on)
{
	strncpy(rec->id, id, 15);
	rec->id[15] = 0;
	rec->admin = admin;
	rec->on = on;
	if(rec->magic!=PROFILE_MAGIC){
		rec->mcu_id[0] = 0;                // (the MCU has just started too: the root files)
		rec->held = 0;
		rec->limited = 0;
		rec->magic = PROFILE_MAGIC;
	}
}


// A+B+C+Start anywhere in the menu (conio_getc() passes every pad state here): sign out. The
// user is forgotten (the MCU's save files stay switched: mcu_id is kept, so the next choice
// switches them right) and the menu starts again, as app_exit() does, which asks who's
// playing. Once per press: held across the restart, the chord is ignored until released.
// Nothing with profiles off, or no user chosen (the profiles app's own screens).
void profile_chord(int pdat)
{
	int chord = PAD_A|PAD_B|PAD_C|PAD_START;

	if((pdat&chord)!=chord){
		if(rec->magic==PROFILE_MAGIC)
			rec->held = 0;
		return;
	}
	if(!profile_on() || rec->id[0]==0 || rec->held)
		return;
	rec->held = 1;
	rec->id[0] = 0;
	rec->limited = 0;
	toast_show("Signing out", 0);
	u32 t = get_timer();
	while(get_timer()-t < (u32)MS2TICK(600)){
		theme_tick();
		toast_tick();
	}
	screen_fade(1);
	mcu_finish();
	((void (*)(void))0x02000f00)();          // start (crt0.S): .bss cleared, _main()
}


// A power-on (main.c data_restore(): the MCU has just loaded the image). The record is meant
// to go with the power, as the MCU's state does (it starts on the root files), but SDRAM
// keeps its bits for seconds after a quick flip of the switch, and the last user came back
// signed in, no passcode asked (2026-11-01). Blanked here, so every power-on asks.
void profile_power_on(void)
{
	rec->magic = 0;
}


// At power-up (and every start). 1 if the profiles app must choose the user (profiles on and
// none chosen, or no profiles.txt yet: the first start). A file that can't be read (not the
// MCU's "no such file", -4/-5) is retried, then taken as off: never as the first start, whose
// app would write a new one over it.
int profile_init(void)
{
	int len, on = 0, admin = 0, tries;

	for(tries=0; tries<3; tries++){
		len = read_file(PROFILE_FILE, 0, PROFILE_TEXT_MAX-1, text);
		if(len>=0 || len==-4 || len==-5)
			break;
	}
	if(len==-4 || len==-5)
		return 1;                          // the first start: the app asks, and makes the file
	if(len<0){
		printk("profiles.txt: read %d\n", len);
		set_user("u0", 1, 0);
		return 0;
	}
	// The file always (on or off is in it); the record's user only if there is one. (Until
	// 2026-10-26 the file was parsed only with a user in the record, so a cold power-up, or
	// a sign-out, found "off": no question, the admin on the root files.)
	int have = (rec->magic==PROFILE_MAGIC && rec->id[0]);
	int found = parse_profiles(len, (have)? rec->id : "", &on, &admin);
	if(!on){
		rec->limited = 0;
		set_user("u0", 1, 0);              // off: the admin, the root files
		return 0;
	}
	if(have && found){
		set_user(rec->id, admin && !rec->limited, 1);   // chosen before (a game, a reset); the
		return 0;                          // non-admin passcode keeps admin off (devdocs/14)
	}
	rec->limited = 0;
	set_user("", 0, 1);                    // on, nobody chosen: the app asks (the record sane)
	return 1;
}


// No app on the card to choose with: the admin, the root files, as with profiles off.
void profile_default(void)
{
	set_user("u0", 1, 0);
}


// The user is chosen: the MCU's save files from the user's folder (or the root ones), the
// status.txt path, hidden.txt. The MCU must be free (the start-up's commands answered).
void profile_apply(void)
{
	char *want = (rec->on && strcmp(rec->id, "u0")!=0)? rec->id : "";

	if(rec->magic!=PROFILE_MAGIC)
		set_user("u0", 1, 0);
	if(strcmp(rec->mcu_id, want)){
		mcu_finish();
		strcpy((char*)(TMPBUFF_ADDR+0x10), want);
		SS_ARG = 0;
		SS_CMD = SSCMD_PROFILE;
		while(SS_CMD);
		printk("profile: %s -> %d\n", want, (int)SS_ARG);
		strcpy(rec->mcu_id, want);
	}
	if(want[0])
		snprintf(status_path, sizeof(status_path), "%s/%s/status.txt", PROFILE_DIR, want);
	else
		strcpy(status_path, "/SAROO/status.txt");

	text_len = 0;
	icon_ok = 0;
	if(rec->on){
		int len = read_file(PROFILE_HIDDEN, 0, PROFILE_TEXT_MAX-1, text);
		if(len>0){
			text[len] = 0;
			text_len = len;
		}
		if(avatar[0]){
			char path[64];
			u8 *h = (u8*)PROFILE_ICON_ADDR;
			snprintf(path, sizeof(path), "%s/%s.ico", PROFILE_AVATARS, avatar);
			len = read_file(path, 0, PROFILE_ICON_SIZE, h);
			icon_ok = (len==PROFILE_ICON_SIZE && h[0]=='S' && h[1]=='I' && h[2]=='C' && h[3]=='O' &&
					h[5]==32 && h[7]==32);
		}
	}
}


// The user's round icon (avatartool's .ico, profile.h), or NULL: none, or profiles off.
u8 *profile_icon(void)
{
	return (icon_ok)? (u8*)PROFILE_ICON_ADDR : NULL;
}


// The user's name (profiles.txt), "" with profiles off.
char *profile_name(void)
{
	return (profile_on())? name : "";
}


int profile_on(void)
{
	return rec->magic==PROFILE_MAGIC && rec->on;
}


int profile_admin(void)
{
	return rec->magic!=PROFILE_MAGIC || !rec->on || rec->admin;
}


// Signed in as an admin with the non-admin passcode (the profiles app; devdocs/14): the games
// marked Admins Only are nowhere and nothing says so; the Boot Menu, refused to plain
// non-admins, stays open (its games entry is the same filtered list).
int profile_limited(void)
{
	return rec->magic==PROFILE_MAGIC && rec->on && rec->limited;
}


char *profile_id(void)
{
	return (rec->magic==PROFILE_MAGIC)? rec->id : "u0";
}


// The user's status.txt (profile_apply() first).
char *profile_status_path(void)
{
	return (status_path[0])? status_path : "/SAROO/status.txt";
}


// User `id`'s status.txt, into buf.
void profile_status_path_of(char *id, char *buf, int size)
{
	if(id[0] && strcmp(id, "u0")!=0)
		snprintf(buf, size, "%s/%s/status.txt", PROFILE_DIR, id);
	else
		snprintf(buf, size, "/SAROO/status.txt");
}


/******************************************************************************/
// hidden.txt


// The line in the hidden list that is `key`, or NULL.
static char *hidden_find(char *key)
{
	char *p = text, *end = text+text_len, *e;
	int n = strlen(key), len;

	while(p<end){
		for(e=p; e<end && *e!='\n'; e++)
			;
		len = e-p;
		if(len>0 && p[len-1]=='\r')
			len -= 1;
		if(len==n && memcmp(p, key, n)==0)
			return p;
		p = e+1;
	}
	return NULL;
}


// Is the game (its status key) for admins only?
int profile_hidden(char *key)
{
	return profile_on() && text_len>0 && hidden_find(key)!=NULL;
}


// Is a game with this folder name (no category) for admins only? For what the menu can't key
// by category (the main menu's achievement figures, devdocs/14): the part of each hidden.txt
// key after its last '/' is compared. 0 for an admin.
int profile_hidden_folder(char *name)
{
	char *p = text, *end = text+text_len, *e, *s;
	int n = strlen(name), len;

	if(!profile_on() || profile_admin() || text_len==0)
		return 0;
	while(p<end){
		for(e=p; e<end && *e!='\n'; e++)
			;
		len = e-p;
		if(len>0 && p[len-1]=='\r')
			len -= 1;
		for(s=p+len; s>p && s[-1]!='/'; s--)
			;
		if((p+len)-s==n && memcmp(s, name, n)==0)
			return 1;
		p = e+1;
	}
	return 0;
}


// Hide the game from non-admins (hide 1), or show it again (0): hidden.txt rewritten.
// Returns 0, or <0 if it couldn't be written (or the list is full).
int profile_hide(char *key, int hide)
{
	char *p = hidden_find(key);
	int n = strlen(key);

	if(hide && p==NULL){
		if(text_len+n+2 > PROFILE_TEXT_MAX-1)
			return -1;
		if(text_len==0){
			strcpy(text, "# SAROO games for admins only (status.txt's keys)\n");
			text_len = strlen(text);
		}
		memcpy(text+text_len, key, n);
		text_len += n;
		text[text_len++] = '\n';
		text[text_len] = 0;
	}else if(!hide && p){
		char *e = strchr(p, '\n'), *d = p;
		e = (e)? e+1 : text+text_len;
		while(e<text+text_len)             // the line taken out (the rest moved down)
			*d++ = *e++;
		text_len = d-text;
		text[text_len] = 0;
	}else{
		return 0;
	}
	int retv = write_file(PROFILE_HIDDEN, -1, text_len, text);
	return (retv<0)? retv : 0;
}

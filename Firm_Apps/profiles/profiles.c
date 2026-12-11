/*
 * The profiles app: /SAROO/APPS/profiles.bin (Firm_Saturn/app_api.h v2; the files and the
 * SDRAM record in Firm_Saturn/profile.h; devdocs/menu/profiles.md). Who's playing.
 *
 * The menu runs it at power-up when profiles are on and no user is chosen yet (and at the
 * first start, with no profiles.txt: it asks whether to use profiles at all), and from the main
 * menu's Users tile. It leaves the chosen user in PROFILE_REC and returns: the menu starts
 * again and applies it (the MCU's save files, status.txt, the hidden games).
 *
 * Screens: the users as a row of tiles on VDP1 (a user's avatar, /SAROO/users/avatars/<name>.img
 * made by tools/avatartool, or a plain figure), the highlighted one bigger, sliding; the
 * passcode (a sequence of 4 to 8 presses of A B C X Y Z L R and the d-pad, kept as an FNV-1a
 * hash); a name (a grid of characters); an avatar picker (the pictures avatars.txt lists);
 * the menu's pop-ups (choice_popup) for the rest.
 */

#include "main.h"
#include "vdp2.h"
#include "app_api.h"
#include "profile.h"

static const APP_API *A;
static PROFILE_REC *rec = (PROFILE_REC*)PROFILE_REC_ADDR;

#define MAX_USERS     16
#define CODE_MIN      4
#define CODE_MAX      8
#define NAME_MAX      PROFILE_NAME_MAX

typedef struct {
	char id[16];
	int admin;
	char code[12];                    // the passcode's hash, 8 hex digits; "" none
	char code2[12];                   // an admin's non-admin passcode: signs in as them without the hidden games; "" none
	char avatar[12];                  // /SAROO/users/avatars/<avatar>.img; "" none
	char name[NAME_MAX+1];
	int points;                       // achievement points, under the name (points_update())
}USER;

static USER users[MAX_USERS];
static int user_num;
static int prof_on;                   // profiles.txt's first line
static char text[PROFILE_TEXT_MAX];   // the file as read, then as written
static char *items[MAX_USERS+4];
static char labels[MAX_USERS+4][40];

// Avatars: the names avatars.txt lists; the pictures read into SDRAM and VDP1 VRAM, a slot each
#define AV_SDRAM      0x22400000      // (the RAM cart's area: the app's while it runs)
#define AV_STRIDE     0x5000
#define AV_VRAM       0x1000          // after VDP1's command lists
#define AV_BYTES      0x4800          // 96x96 RGB555
#define AV_SLOTS      24
#define AV_MAX        64
#define AV_SIZE       96
#define AV_DEFAULT    "saturn"        // every user has a picture: this one (or the first listed)
#define ICO_SDRAM     (AV_SDRAM + AV_SLOTS*AV_STRIDE)   // the pictures' round icons (.ico), a slot each
#define ICO_STRIDE    0x400
#define ICO_VRAM      (AV_VRAM + AV_SLOTS*AV_BYTES)     // ... in VDP1 VRAM, 512 bytes each
#define ICO_BYTES     0x200
#define ICO_CRAM      32              // the highlighted one's 16 colours: CRAM 32-47 (as home.c)
#define ICO_X         296             // drawn top-right on the title's line, 16 px (as home.c)
#define ICO_Y         9
#define ICO_S         16
static char av_names[AV_MAX][12];
static int av_num;
static char av_default[12];
static char av_text[1024];
static struct { int w, h; } av_tex[AV_SLOTS];   // what each slot holds (w 0: nothing)
static u8 ico_ok[AV_SLOTS];                      // slot's .ico loaded

static int cmd;                       // VDP1 commands in the list being built

/******************************************************************************/
// Small things


static void (*on_toast_end)(void);    // a screen's redraw for when its toast goes (the toast
                                      // clears its box, taking what was under it)

static void idle(void)
{
	A->theme_tick();
	if(A->toast_tick() && on_toast_end)
		on_toast_end();
}


static int streq(const char *a, const char *b)
{
	while(*a && *a==*b){
		a++;
		b++;
	}
	return *a==*b;
}


static void scopy(char *dst, const char *src, int max)   // max: the room, with the 0
{
	int i;

	for(i=0; i<max-1 && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
}


static int slen(const char *s)
{
	int n = 0;

	while(s[n])
		n++;
	return n;
}


// FNV-1a of a button sequence, as 8 hex digits.
static void code_hash(char *seq, char *out)
{
	u32 h = 2166136261u;
	int i;

	for(i=0; seq[i]; i++){
		h ^= (u8)seq[i];
		h *= 16777619u;
	}
	for(i=7; i>=0; i--){
		out[i] = "0123456789abcdef"[h&15];
		h >>= 4;
	}
	out[8] = 0;
}


static u16 rgb555(u32 bgr)            // a theme colour (0x00BBGGRR) as VDP1 has it
{
	return 0x8000 | (((bgr>>19)&31)<<10) | (((bgr>>11)&31)<<5) | ((bgr>>3)&31);
}


// The text layer: the gradient and nothing else; the title at the top.
static void screen(char *title)
{
	A->put_box(0, 0, 319, 239, COL_CLEAR);
	A->theme_backdrop();
	if(title)
		A->menu_draw_string((320-A->text_width(title))/2, 12, TEXT_COLOR, title, 0, 319);
}


static void line(int y, int color, char *s)   // a line of text, centred
{
	A->menu_draw_string((320-A->text_width(s))/2, y, color, s, 0, 319);
}


static void hint(char *s)
{
	A->put_box(0, 206, 319, 239, COL_CLEAR);
	A->menu_draw_string((320-A->text_width(s))/2, 210, (COL_DIM<<4)|COL_CLEAR, s, 0, 319);
}


/******************************************************************************/
// VDP1: a list a frame (vdp1.c through the API); the avatars as textures


static void quad(int ctrl, int pmod, int colr, int srca, int size, int *v)
{
	if(cmd<55)                         // (list B holds 56)
		A->vdp1_quad(cmd++, ctrl, pmod, colr, srca, size, 0, v);
}


static void box(int x0, int y0, int x1, int y1, u16 c)
{
	int v[8] = {x0, y0, x1, y0, x1, y1, x0, y1};

	quad(0x0004, 0x00c0, c, 0, 0, v);
}


// Slot `slot`'s picture, scaled into the rectangle.
static void sprite(int slot, int x0, int y0, int x1, int y1)
{
	int v[8] = {x0, y0, x1, y0, x1, y1, x0, y1};

	if(av_tex[slot].w==0)
		return;
	quad(0x0002, 0x00c0 | (5<<3), 0, (AV_VRAM + slot*AV_BYTES)>>3, ((av_tex[slot].w/8)<<8) | av_tex[slot].h, v);
}


// A plain figure (head and shoulders) in a square at x, y of size s.
static void figure(int x, int y, int s, u16 c)
{
	int h[8] = {x+s*12/32, y+s*4/32, x+s*20/32, y+s*4/32, x+s*20/32, y+s*13/32, x+s*12/32, y+s*13/32};
	int b[8] = {x+s*10/32, y+s*16/32, x+s*22/32, y+s*16/32, x+s*27/32, y+s*29/32, x+s*5/32, y+s*29/32};

	quad(0x0004, 0x00c0, c, 0, 0, h);
	quad(0x0004, 0x00c0, c, 0, 0, b);
}


static void list_begin(void)
{
	cmd = 0;
}


static void list_end(void)
{
	A->vdp1_list_end(cmd);
}


// avatars.txt: the names into av_names.
static void av_list(void)
{
	char path[64], *line = av_text;
	int len;

	av_num = 0;
	A->snprintf(path, sizeof(path), "%s/avatars.txt", PROFILE_AVATARS);
	len = A->read_file(path, 0, sizeof(av_text)-1, av_text);
	if(len<=0)
		return;
	av_text[len] = 0;
	while(*line && av_num<AV_MAX){
		char *next = line, *e;
		while(*next && *next!='\n')
			next++;
		if(*next)
			*next++ = 0;
		for(e=line; *e && *e!='\r' && *e!=' ' && *e!='\t'; e++)
			;
		*e = 0;
		if(line[0] && line[0]!='#')
			scopy(av_names[av_num++], line, 12);
		line = next;
	}
	av_default[0] = 0;
	if(av_num){
		int i;
		scopy(av_default, av_names[0], sizeof(av_default));
		for(i=0; i<av_num; i++)
			if(streq(av_names[i], AV_DEFAULT))
				scopy(av_default, av_names[i], sizeof(av_default));
	}
}


// /SAROO/users/avatars/<name>.ico (avatartool: 32x32 at 4 bits, 16 colours; the main menu's
// round icon) into slot `slot` (SDRAM, then VDP1 VRAM). 1 if it's usable.
static int ico_load(char *name, int slot)
{
	char path[64];
	u8 *h = (u8*)(ICO_SDRAM + slot*ICO_STRIDE);
	int len;

	ico_ok[slot] = 0;
	if(name[0]==0)
		return 0;
	A->snprintf(path, sizeof(path), "%s/%s.ico", PROFILE_AVATARS, name);
	len = A->read_file(path, 0, 552, h);
	if(len!=552 || h[0]!='S' || h[1]!='I' || h[2]!='C' || h[3]!='O' || h[5]!=32 || h[7]!=32)
		return 0;
	A->vdp1_upload(ICO_VRAM + slot*ICO_BYTES, h+40, 256);
	ico_ok[slot] = 1;
	return 1;
}


// Slot `slot`'s icon's colours into CRAM, and the icon drawn top-right (in the list being built).
static void ico_palette(int slot)
{
	u8 *h = (u8*)(ICO_SDRAM + slot*ICO_STRIDE);
	int i;

	if(!ico_ok[slot])
		return;
	for(i=0; i<16; i++){
		u32 c = (h[8+i*2]<<8) | h[9+i*2];
		((volatile u32*)VDP2_CRAM)[ICO_CRAM+i] = ((c&0x7c00)<<9) | ((c&0x03e0)<<6) | ((c&0x001f)<<3);
	}
}


static void ico_draw(int slot)
{
	int v[8] = {ICO_X, ICO_Y, ICO_X+ICO_S-1, ICO_Y, ICO_X+ICO_S-1, ICO_Y+ICO_S-1, ICO_X, ICO_Y+ICO_S-1};

	if(ico_ok[slot])
		quad(0x0002, 0x0080 | (0<<3), ICO_CRAM, (ICO_VRAM + slot*ICO_BYTES)>>3, (4<<8) | 32, v);
}


// /SAROO/users/avatars/<name>.img into slot `slot` (SDRAM, then VDP1 VRAM). 1 if it's usable.
static int av_load(char *name, int slot)
{
	char path[64];
	u8 *h = (u8*)(AV_SDRAM + slot*AV_STRIDE);
	int len, w, ht, fmt;

	av_tex[slot].w = 0;
	if(name[0]==0)
		return 0;
	A->snprintf(path, sizeof(path), "%s/%s.img", PROFILE_AVATARS, name);
	len = A->read_file(path, 0, AV_STRIDE, h);
	if(len<32 || h[0]!='S' || h[1]!='I' || h[2]!='M' || h[3]!='G')
		return 0;
	w = (h[6]<<8) | h[7];
	ht = (h[8]<<8) | h[9];
	fmt = (h[10]<<8) | h[11];
	if(fmt!=1 || w<8 || (w&7) || ht<1 || w*ht*2>AV_BYTES || len<32+w*ht*2)
		return 0;
	A->vdp1_upload(AV_VRAM + slot*AV_BYTES, h+32, w*ht);
	av_tex[slot].w = w;
	av_tex[slot].h = ht;
	return 1;
}


/******************************************************************************/
// profiles.txt


static int next_id(void)
{
	int i, n = 0;

	for(i=0; i<user_num; i++){
		int k = 0;
		char *p = users[i].id+1;
		while(*p>='0' && *p<='9')
			k = k*10 + *p++ - '0';
		if(users[i].id[0]=='u' && k>=n)
			n = k+1;
	}
	return n;
}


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


/******************************************************************************/
// Achievement points (2026-10-27): each user's, under their name on the Users screen and on
// "Who's playing?". Their unlock file's fourth fields summed (<game>\t<id>\t<minutes>\t<points>;
// a line from before the module wrote points counts 0 until the Achievements app rewrites the
// file), as the main menu's corner sums the one playing. For anyone but an admin, and on
// "Who's playing?" (no one signed in: anyone may be looking, the admin's non-admin passcode
// too), the games marked Admins Only are left out of everyone's (devdocs/14: no sign of them).

#define TXT_UNLOCK     0x22480000     // a user's unlock file as read (192 KB, the Achievements
#define TXT_UNLOCK_MAX 0x30000        // app's cap), after the avatars
#define TXT_HIDDEN     0x224b0000     // hidden.txt as read (16 KB)
#define TXT_HIDDEN_MAX 0x4000
#define HID_MAX        256

static int pts_view = -1;             // what they were summed with: 1 every game, 0 not the
                                      // hidden ones; -1 not yet


// The next line of a text, cut where it is (\r\n or \n), or NULL at its end.
static char *next_line(char **p)
{
	char *s = *p, *e;

	if(*s==0)
		return NULL;
	for(e=s; *e && *e!='\n'; e++)
		;
	*p = (*e)? e+1 : e;
	*e = 0;
	if(e>s && e[-1]=='\r')
		e[-1] = 0;
	return s;
}


// 1 if the one playing sees every game: an admin (not on the non-admin passcode), or profiles off.
static int admin_view(void)
{
	return !(rec->magic==PROFILE_MAGIC && rec->on && !rec->admin);
}


// Every user's points, with the hidden games (all) or without; read again when that changes
// (then 1).
static int points_update(int all)
{
	char path[64], *t, *line, *f[4], *hid[HID_MAX];
	int i, k, len, hid_n = 0;

	if(all==pts_view)
		return 0;
	pts_view = all;
	if(!all){                          // the hidden games' folders: the part after a key's '/'
		t = (char*)TXT_HIDDEN;
		len = A->read_file(PROFILE_HIDDEN, 0, TXT_HIDDEN_MAX-1, t);
		t[(len>0)? len : 0] = 0;
		while((line = next_line(&t))!=NULL && hid_n<HID_MAX){
			char *s = line;
			for(i=0; line[i]; i++)
				if(line[i]=='/')
					s = line+i+1;
			if(line[0] && line[0]!='#')
				hid[hid_n++] = s;
		}
	}
	for(k=0; k<user_num; k++){
		users[k].points = 0;
		if(streq(users[k].id, "u0"))
			scopy(path, "/SAROO/achievements.txt", sizeof(path));
		else
			A->snprintf(path, sizeof(path), "%s/%s/achievements.txt", PROFILE_DIR, users[k].id);
		t = (char*)TXT_UNLOCK;
		len = A->read_file(path, 0, TXT_UNLOCK_MAX-1, t);
		if(len<=0)
			continue;
		t[len] = 0;
		while((line = next_line(&t))!=NULL){
			int p = 0;
			char *d;
			if(line[0]=='#' || fields(line, f, 4)<4)
				continue;
			for(i=0; i<hid_n && !streq(hid[i], f[0]); i++)
				;
			if(i<hid_n)
				continue;
			for(d=f[3]; *d>='0' && *d<='9'; d++)
				p = p*10 + *d-'0';
			users[k].points += p;
		}
	}
	return 1;
}


// 1 if the file is there (users[] filled), 0 if there's none (the MCU's -4/-5: the first
// start), -1 if it couldn't be read (never the first start: that would write over it).
static int load(void)
{
	int len, tries;
	char *line = text, *f[6];

	user_num = 0;
	prof_on = 0;
	for(tries=0; tries<3; tries++){
		len = A->read_file(PROFILE_FILE, 0, sizeof(text)-1, text);
		if(len>=0 || len==-4 || len==-5)
			break;
	}
	if(len==-4 || len==-5)
		return 0;
	if(len<0)
		return -1;
	text[len] = 0;
	while(*line){
		char *next = line, *cr;
		while(*next && *next!='\n')
			next++;
		if(*next)
			*next++ = 0;
		for(cr=line; *cr; cr++)
			if(*cr=='\r')
				*cr = 0;
		if(line[0] && line[0]!='#'){
			int nf = fields(line, f, 6);
			if(streq(f[0], "profiles") && nf>=2){
				prof_on = streq(f[1], "on");
			}else if(nf>=5 && user_num<MAX_USERS){
				USER *u = &users[user_num++];
				scopy(u->id, f[0], sizeof(u->id));
				u->admin = (f[1][0]=='A');
				scopy(u->code, (f[2][0]=='-')? "" : f[2], sizeof(u->code));
				scopy(u->avatar, (f[3][0]=='-')? "" : f[3], sizeof(u->avatar));
				scopy(u->name, f[4], sizeof(u->name));
				scopy(u->code2, (nf>=6 && f[5][0]!='-')? f[5] : "", sizeof(u->code2));
			}
		}
		line = next;
	}
	return 1;
}


static int save(void)
{
	char *p = text;
	int i;

	// (The menu's snprintf doesn't return C's count, and turns "\n" into "\r\n": the pointer
	// goes by what's there, and the newline is put after each line by hand. The first file
	// written by its return value had a NUL after every line, which stopped both parsers.)
	A->snprintf(p, 120, "# SAROO users: profiles on/off; id, admin, passcode hash, avatar, name[, non-admin passcode hash]");
	p += slen(p);
	*p++ = '\n';
	A->snprintf(p, 40, "profiles\t%s", (prof_on)? "on" : "off");
	p += slen(p);
	*p++ = '\n';
	for(i=0; i<user_num; i++){
		USER *u = &users[i];
		A->snprintf(p, 100, "%s\t%s\t%s\t%s\t%s%s%s", u->id, (u->admin)? "A" : "-",
				(u->code[0])? u->code : "-", (u->avatar[0])? u->avatar : "-", u->name,
				(u->code2[0])? "\t" : "", (u->code2[0])? u->code2 : "");   // (the sixth field only when set)
		p += slen(p);
		*p++ = '\n';
	}
	int retv = A->write_file(PROFILE_FILE, -1, p-text, text);
	if(retv<0)
		A->toast_show("Could not write profiles.txt.", 3000);
	return retv;
}


// The user chosen: into the record the menu reads when it starts again.
static void choose(USER *u, int limited)
{
	if(rec->magic!=PROFILE_MAGIC)
		rec->mcu_id[0] = 0;                // (the MCU started with us: the root files)
	scopy(rec->id, u->id, sizeof(rec->id));
	rec->admin = u->admin && !limited;     // (the non-admin passcode: the same user, not an admin)
	rec->limited = limited;
	rec->on = prof_on;
	rec->magic = PROFILE_MAGIC;
}


static USER *current(void)
{
	int i;

	if(rec->magic!=PROFILE_MAGIC)
		return NULL;
	for(i=0; i<user_num; i++)
		if(streq(users[i].id, rec->id))
			return &users[i];
	return NULL;
}


static void new_user(USER *u, char *name)
{
	A->snprintf(u->id, sizeof(u->id), "u%d", next_id());
	u->admin = 0;
	u->code[0] = u->code2[0] = 0;
	scopy(u->avatar, av_default, sizeof(u->avatar));
	scopy(u->name, name, sizeof(u->name));
	u->points = 0;
}


// Every user has a picture: one without (older files) gets the default; the file follows.
static void default_pictures(void)
{
	int i, changed = 0;

	if(av_default[0]==0)
		return;
	for(i=0; i<user_num; i++){
		if(users[i].avatar[0]==0){
			scopy(users[i].avatar, av_default, sizeof(users[i].avatar));
			changed = 1;
		}
	}
	if(changed)
		save();
}


/******************************************************************************/
// The passcode: a sequence of 4 to 8 presses of A B C X Y Z L R and the d-pad


static const struct { u32 bit; char sym; } keys[] = {
	{PAD_A, 'A'}, {PAD_B, 'B'}, {PAD_C, 'C'}, {PAD_X, 'X'}, {PAD_Y, 'Y'}, {PAD_Z, 'Z'},
	{PAD_LT, 'L'}, {PAD_RT, 'R'}, {PAD_UP, 'U'}, {PAD_DOWN, 'D'}, {PAD_LEFT, '<'}, {PAD_RIGHT, '>'},
};


static void draw_dots(int n)
{
	int i, x0 = 160 - (CODE_MAX*22)/2;

	for(i=0; i<CODE_MAX; i++){
		int x = x0 + i*22;
		A->put_box(x, 100, x+15, 115, COL_CLEAR);
		if(i<n)
			A->put_box(x+2, 102, x+13, 113, COL_TEXT);
		else
			A->put_rect(x+2, 102, x+13, 113, COL_DIM);
	}
}


static char *rc_title, *rc_prompt;    // the passcode screen, for code_draw()
static int rc_n;

static void code_draw(void)
{
	screen(rc_title);
	line(66, TEXT_COLOR, rc_prompt);
	line(192, (COL_DIM<<4)|COL_CLEAR, "A B C X Y Z L R and the d-pad, 4 to 8 presses");
	hint("Start: Done");
	draw_dots(rc_n);
}


// Read a sequence into seq (CODE_MIN..CODE_MAX symbols). 1, or 0 if given up (Start with none).
static int read_code(char *title, char *prompt, char *seq)
{
	int n = 0;

	A->screen_fade(1);
	A->carousel_reset();
	rc_title = title;
	rc_prompt = prompt;
	rc_n = 0;
	on_toast_end = code_draw;
	code_draw();
	A->screen_fade(0);
	while(1){
		u32 ctrl = A->conio_getc();
		int k;
		if(ctrl==0){
			idle();
			continue;
		}
		if(BUTTON_DOWN(ctrl, PAD_START)){
			if(n==0)
				break;
			if(n>=CODE_MIN)
				break;
			A->toast_show("Please enter at least 4 presses.", 2000);
			continue;
		}
		for(k=0; k<12; k++){
			if(BUTTON_DOWN(ctrl, keys[k].bit) && n<CODE_MAX){
				seq[n++] = keys[k].sym;
				rc_n = n;
				A->sfx_play(SFX_MOVE);
				draw_dots(n);
				break;
			}
		}
	}
	on_toast_end = NULL;
	if(n==0)
		return 0;
	seq[n] = 0;
	A->sfx_play(SFX_OK);
	return 1;
}


// A new passcode, entered twice; its hash into code. 1, or 0 if given up. code_kind names it
// in the title ("non-admin passcode" while an admin's second one is set).
static char *code_kind = "passcode";

static int set_code(char *name, char *code)
{
	char seq1[CODE_MAX+1], seq2[CODE_MAX+1], title[48];

	A->snprintf(title, sizeof(title), "%s's %s", name, code_kind);
	while(1){
		if(!read_code(title, "Enter a new passcode", seq1))
			return 0;
		if(!read_code(title, "Enter it again", seq2))
			return 0;
		if(streq(seq1, seq2))
			break;
		A->toast_show("The passcodes didn't match. Please try again.", 2500);
	}
	code_hash(seq1, code);
	return 1;
}


// The user's passcode asked for (none set: 1 at once). 1 if right, 2 if it was an admin's
// non-admin passcode (the same user signed in without the hidden games, devdocs/14), 0 if
// given up, -1 if wrong (the caller says so, on its own screen: WRONG_CODE).
#define WRONG_CODE    "Incorrect passcode!"

static int ask_code(USER *u)
{
	char seq[CODE_MAX+1], hash[12], title[48];

	if(u->code[0]==0)
		return 1;
	A->snprintf(title, sizeof(title), "%s", u->name);
	if(!read_code(title, "Enter the passcode", seq))
		return 0;
	code_hash(seq, hash);
	if(streq(hash, u->code))
		return 1;
	if(u->code2[0] && streq(hash, u->code2))
		return 2;
	return -1;                         // (a toast here went as the screen did, and its timer
}                                      // then cut the next screen's hint in half: 2026-10-27)


/******************************************************************************/
// A name: a grid of characters


static const char grid[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.!?";
#define GRID_COLS     13
#define GRID_X        54
#define GRID_Y        86
#define GRID_CW       16
#define GRID_RH       18

static void draw_cell(int k, int cur)
{
	int x = GRID_X + (k%GRID_COLS)*GRID_CW, y = GRID_Y + (k/GRID_COLS)*GRID_RH;
	char s[2] = {grid[k], 0};

	A->put_box(x-2, y-1, x+GRID_CW-3, y+GRID_RH-2, (cur)? COL_SELBG : COL_CLEAR);
	A->menu_draw_string(x+(GRID_CW-A->text_width(s))/2-1, y, (cur)? SEL_COLOR : TEXT_COLOR, s, 0, 319);
}


static void draw_name(char *name)
{
	char s[NAME_MAX+2];

	A->snprintf(s, sizeof(s), "%s_", name);
	A->put_box(0, 48, 319, 70, COL_CLEAR);
	A->menu_draw_string((320-A->text_width(s))/2, 50, TEXT_COLOR, s, 0, 319);
}


static char *nm_title, *nm_buf;       // the name screen, for name_draw()
static int nm_cur;

static void name_draw(void)
{
	int k, cells = slen(grid);

	screen(nm_title);
	hint("A: Add     B: Delete     Start: Done     X: Cancel");
	draw_name(nm_buf);
	for(k=0; k<cells; k++)
		draw_cell(k, k==nm_cur);
}


// Edit name (prefilled). 1 when done (Start, not empty), 0 if given up (X).
static int edit_name(char *title, char *name)
{
	int cur = 0, n = slen(name), i, cols = GRID_COLS, cells = slen(grid), r = 0;
	char buf[NAME_MAX+1];

	scopy(buf, name, sizeof(buf));
	A->screen_fade(1);
	A->carousel_reset();
	nm_title = title;
	nm_buf = buf;
	nm_cur = 0;
	on_toast_end = name_draw;
	name_draw();
	A->screen_fade(0);
	while(1){
		u32 ctrl = A->conio_getc();
		int old = cur;
		if(ctrl==0){
			idle();
			continue;
		}
		if(BUTTON_DOWN(ctrl, PAD_LEFT))
			cur = (cur%cols==0)? cur+cols-1 : cur-1;
		else if(BUTTON_DOWN(ctrl, PAD_RIGHT))
			cur = (cur%cols==cols-1 || cur+1>=cells)? cur-cur%cols : cur+1;
		else if(BUTTON_DOWN(ctrl, PAD_UP))
			cur = (cur>=cols)? cur-cols : cur;
		else if(BUTTON_DOWN(ctrl, PAD_DOWN))
			cur = (cur+cols<cells)? cur+cols : cur;
		else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)){
			if(n<NAME_MAX){
				buf[n++] = grid[cur];
				buf[n] = 0;
				A->sfx_play(SFX_MOVE);
				draw_name(buf);
			}
		}else if(BUTTON_DOWN(ctrl, PAD_B)){
			if(n>0){
				buf[--n] = 0;
				A->sfx_play(SFX_BACK);
				draw_name(buf);
			}
		}else if(BUTTON_DOWN(ctrl, PAD_X)){
			A->sfx_play(SFX_BACK);
			break;
		}else if(BUTTON_DOWN(ctrl, PAD_START)){
			while(n>0 && buf[n-1]==' ')
				buf[--n] = 0;
			if(n==0){
				A->toast_show("Please enter a name.", 2000);
				continue;
			}
			for(i=0; i<user_num; i++){
				if(streq(users[i].name, buf) && !streq(users[i].name, name))
					break;
			}
			if(i<user_num){
				A->toast_show("That name is already taken.", 2000);
				continue;
			}
			A->sfx_play(SFX_OK);
			scopy(name, buf, NAME_MAX+1);
			r = 1;
			break;
		}
		if(cur>=cells)
			cur = old;
		if(cur!=old){
			nm_cur = cur;
			draw_cell(old, 0);
			draw_cell(cur, 1);
		}
	}
	on_toast_end = NULL;
	return r;
}


/******************************************************************************/
// The avatar picker: the pictures avatars.txt lists, a page of up to 24 as tiles


#define PK_COLS       6
#define PK_ROWS       4
#define PK_CELL       44
#define PK_X          (160 - PK_COLS*PK_CELL/2)
#define PK_Y          44

// Pick a picture for u (its avatar set). Returns 1 if changed. The highlighted picture's round
// icon (the main menu's) top-right, as it will look there.
static int pick_avatar(USER *u)
{
	int page = 0, cur = 0, loaded = -1, i, changed = 0, dirty = 0;   // (dirty: a redraw owed,
	u16 fill = rgb555(A->theme_rgb(COL_BAR)), acc = rgb555(A->theme_rgb(COL_ACCENT));   // kept
	u16 fg = rgb555(A->theme_rgb(COL_DIM));                          // until a frame takes it)
	char title[48];

	if(av_num==0)
		av_list();
	if(av_num==0){
		A->toast_show("No pictures in /SAROO/users/avatars (tools/avatartool).", 3500);
		return 0;
	}
	for(i=0; i<av_num; i++)
		if(streq(av_names[i], u->avatar))
			cur = i;
	page = cur/(PK_COLS*PK_ROWS);
	A->screen_fade(1);
	A->carousel_reset();
	if(current()==u)
		A->snprintf(title, sizeof(title), "Select your user picture");
	else
		A->snprintf(title, sizeof(title), "Select %s's picture", u->name);
	screen(title);
	hint("A: Select     B: Keep");
	while(1){
		int per = PK_COLS*PK_ROWS, first = page*per, n = av_num-first;
		if(n>per)
			n = per;
		if(loaded!=page){
			for(i=0; i<per; i++){
				av_load((i<n)? av_names[first+i] : "", i);
				ico_load((i<n)? av_names[first+i] : "", i);
			}
			A->vdp1_flush();
			loaded = page;
			A->car_vdp1_on();
			dirty = 2;
		}
		u32 ctrl = A->conio_getc();
		int old = cur;
		if(ctrl && BUTTON_DOWN(ctrl, PAD_LEFT) && cur>first)
			cur -= 1;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_RIGHT) && cur<first+n-1)
			cur += 1;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_UP) && cur-first>=PK_COLS)
			cur -= PK_COLS;
		else if(ctrl && BUTTON_DOWN(ctrl, PAD_DOWN) && cur-first+PK_COLS<n)
			cur += PK_COLS;
		else if(ctrl && (BUTTON_DOWN(ctrl, PAD_RT) || BUTTON_DOWN(ctrl, PAD_LT))){
			int np = (BUTTON_DOWN(ctrl, PAD_RT))? page+1 : page-1;
			if(np>=0 && np*per<av_num){
				page = np;
				cur = page*per;
			}
		}else if(ctrl && (BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C))){
			scopy(u->avatar, av_names[cur], sizeof(u->avatar));
			A->sfx_play(SFX_OK);
			changed = 1;
			break;
		}else if(ctrl && BUTTON_DOWN(ctrl, PAD_B)){
			A->sfx_play(SFX_BACK);
			break;
		}
		if(cur!=old){
			A->sfx_play(SFX_MOVE);
			if(!dirty)
				dirty = 1;
		}
		if(A->frame_new() && dirty && A->vdp1_list_free()){
			int pages = (dirty==2);
			dirty = 0;
			ico_palette(cur-first);
			list_begin();
			ico_draw(cur-first);
			for(i=0; i<n; i++){
				int x = PK_X + (i%PK_COLS)*PK_CELL, y = PK_Y + (i/PK_COLS)*PK_CELL, k = first+i;
				if(k==cur)
					box(x, y, x+PK_CELL-1, y+PK_CELL-1, acc);
				box(x+2, y+2, x+PK_CELL-3, y+PK_CELL-3, fill);
				if(av_tex[i].w)
					sprite(i, x+4, y+4, x+PK_CELL-5, y+PK_CELL-5);
				else
					figure(x+4, y+4, PK_CELL-8, fg);
			}
			list_end();
			if(pages){
				char s[32];
				A->put_box(0, 190, 319, 205, COL_CLEAR);
				if(av_num>per){
					A->snprintf(s, sizeof(s), "L / R: page %d of %d", page+1, (av_num+per-1)/per);
					line(192, (COL_DIM<<4)|COL_CLEAR, s);
				}
			}
			A->screen_fade(0);
		}
		idle();
	}
	A->screen_fade(1);
	A->carousel_reset();
	return changed;
}


/******************************************************************************/
// The users as a row of tiles, the highlighted one bigger, sliding. Two screens on it: who's
// playing (power-up: A chooses) and the Users tile's (the one playing first and marked, the
// choices for the highlighted user under the row).


#define TILE_Y        100             // the row's middle
#define TILE_BIG      92
#define TILE_SMALL    64
#define TILE_GAP      18
#define TILE_NUM      (MAX_USERS+1)   // ... the last a "new user" tile
#define NAMES_TOP     (TILE_Y+TILE_SMALL/2+2)   // the names' band: under the small tiles too
#define NAMES_BOTTOM  (TILE_Y+TILE_BIG/2+40)
#define OPT_Y         184             // the choices under the row (the Users screen), a line each
#define OPT_H         17
#define OPT_MAX       3

static int t_cx[TILE_NUM], t_size[TILE_NUM];   // where each tile is and how big (eased)
static int t_order[TILE_NUM], t_n;             // tile -> user (user_num: the "+" tile)
static int t_me;                               // the tile of the user playing, -1 none
static int tiles_dirty;                        // the text layer to draw again (a toast went)
#define RA_CUP       "\xee\x80\x80"           // U+E000, the points mark (the menu's font)

static void tiles_mark(void)
{
	tiles_dirty = 1;
}


// The tiles' users: in the file's order, the one playing first if `me_first` (and marked),
// then "+" for a new user.
static void tiles_order(int me_first)
{
	USER *me = current();
	int i;

	t_n = 0;
	t_me = -1;
	if(me_first && !prof_on){              // profiles off: the one user there is, nothing else
		t_me = 0;
		t_order[t_n++] = (me)? me-users : 0;
		return;
	}
	if(me_first && me){
		t_me = 0;
		t_order[t_n++] = me-users;
	}
	for(i=0; i<user_num; i++){
		if(me_first && me && &users[i]==me)
			continue;
		t_order[t_n++] = i;
	}
	t_order[t_n++] = user_num;
}


// Where the tiles belong for the highlighted one `sel`.
static void tile_targets(int sel, int n, int *cx, int *size)
{
	int i, x;

	for(i=0; i<n; i++)
		size[i] = (i==sel)? TILE_BIG : TILE_SMALL;
	cx[sel] = 160;
	for(i=sel-1, x=160-TILE_BIG/2; i>=0; i--){
		x -= TILE_GAP + size[i];
		cx[i] = x + size[i]/2;
	}
	for(i=sel+1, x=160+TILE_BIG/2; i<n; i++){
		cx[i] = x + TILE_GAP + size[i]/2;
		x += TILE_GAP + size[i];
	}
}


#define LABEL_TOP     (TILE_Y-TILE_BIG/2-20)    // "playing" / "admin" above a tile, in grey
#define LABEL_BOTTOM  (TILE_Y-TILE_SMALL/2-2)   // (under the name it ran into the choices)

// The captions: each tile's name, the label above it ("playing", "admin") and the points under
// the name, as VDP1 sprites that slide with the tiles (2026-10-27: on the text layer they were
// cleared on a move and drawn again once the row settled; still so with a menu older than API
// v5, draw_names()). tex_draw_string() draws one into an RGB555 buffer, packed to 4 bits a
// pixel (1: the glyph's), shown in colour bank CAP_WHITE (the highlighted name) or CAP_GREY.
#define CAP_VRAM      0x70000                   // after the icons (ICO_VRAM + 24 x 512)
#define CAP_SDRAM     0x224b4000                // ... the same in SDRAM, for the uploads
#define CAP_H         16
#define CAP_NAME_W    192                       // a name's texture (longer: cut)
#define CAP_PTS_W     72                        // the points', and each label's
#define CAP_NAME      (CAP_NAME_W*CAP_H/2)      // bytes
#define CAP_SLOT      (CAP_NAME + CAP_PTS_W*CAP_H/2)   // a tile's: its name, then its points
#define CAP_LABELS    (CAP_SLOT*TILE_NUM)       // then "playing", "admin": to 0x790C0
#define CAP_WHITE     0x30                      // colour banks: CRAM 0x31 white ...
#define CAP_GREY      0x40                      // ... 0x41 the theme's grey (COL_DIM)

static int caps_on;                             // the captions are sprites (the menu's API v5)
static u16 cap_rgb[CAP_NAME_W*CAP_H];           // tex_draw_string()'s buffer
static short cap_nw[TILE_NUM], cap_pw[TILE_NUM], cap_lw[2];   // the text's widths (0: none)


// s into a w-wide texture at CAP_VRAM+off. Returns the text's width (at most w).
static int cap_make(char *s, int w, u32 off)
{
	u8 *p = (u8*)(CAP_SDRAM+off);
	int i, n = w*CAP_H, tw;

	for(i=0; i<n; i++)
		cap_rgb[i] = 0;
	tw = A->tex_draw_string(cap_rgb, w, CAP_H, 0, 0, 0xffff, s);
	for(i=0; i<n; i+=2)
		p[i/2] = ((cap_rgb[i])? 0x10 : 0) | ((cap_rgb[i+1])? 1 : 0);
	A->vdp1_upload(CAP_VRAM+off, p, n/4);
	return (tw<w)? tw : w;
}


// Each tile's points (the user's, after the mark).
static void caps_points(void)
{
	char pt[16];
	int i;

	for(i=0; i<t_n && caps_on; i++){
		int u = t_order[i];
		cap_pw[i] = 0;
		if(u<user_num && users[u].points>0){
			A->snprintf(pt, sizeof(pt), "%d" RA_CUP, users[u].points);
			cap_pw[i] = cap_make(pt, CAP_PTS_W, i*CAP_SLOT+CAP_NAME);
		}
	}
}


// Every caption for the row t_order holds, and the two colours.
static void caps_make(void)
{
	int i;

	if(!caps_on)
		return;
	((volatile u32*)VDP2_CRAM)[CAP_WHITE+1] = 0x00ffffff;
	((volatile u32*)VDP2_CRAM)[CAP_GREY+1] = A->theme_rgb(COL_DIM);
	cap_lw[0] = cap_make("playing", CAP_PTS_W, CAP_LABELS);
	cap_lw[1] = cap_make("admin", CAP_PTS_W, CAP_LABELS + CAP_PTS_W*CAP_H/2);
	for(i=0; i<t_n; i++){
		int u = t_order[i];
		cap_nw[i] = cap_make((u<user_num)? users[u].name : "New user", CAP_NAME_W, i*CAP_SLOT);
	}
	caps_points();
}


// A caption, centred on cx, its text tw of the texture's w.
static void cap_draw(u32 off, int w, int tw, int cx, int y, int bank)
{
	int x = cx-tw/2;
	int v[8] = {x, y, x+w-1, y, x+w-1, y+CAP_H-1, x, y+CAP_H-1};

	if(tw>0 && x<320 && x+tw>0)
		quad(0x0002, 0x0080, bank, (CAP_VRAM+off)>>3, ((w/8)<<8) | CAP_H, v);
}


// The captions in the list being built, where the tiles are this frame.
static void caps_draw(int sel)
{
	int i;

	for(i=0; i<t_n && caps_on; i++){
		int s = t_size[i], u = t_order[i], y = TILE_Y + s/2 + 6;
		cap_draw(i*CAP_SLOT, CAP_NAME_W, cap_nw[i], t_cx[i], y, (i==sel)? CAP_WHITE : CAP_GREY);
		cap_draw(i*CAP_SLOT+CAP_NAME, CAP_PTS_W, cap_pw[i], t_cx[i], y+15, CAP_GREY);
		if(u<user_num && (i==t_me || users[u].admin)){
			int l = (i==t_me)? 0 : 1;
			cap_draw(CAP_LABELS + l*CAP_PTS_W*CAP_H/2, CAP_PTS_W, cap_lw[l], t_cx[i],
					TILE_Y-s/2-19, CAP_GREY);
		}
	}
}


static void names_clear(void)
{
	if(caps_on)
		return;
	A->put_box(0, LABEL_TOP, 319, LABEL_BOTTOM, COL_CLEAR);
	A->put_box(0, NAMES_TOP, 319, NAMES_BOTTOM, COL_CLEAR);
}


// The names under the tiles and the labels above (the text layer), once the row has settled;
// nothing when they're sprites (caps_draw()).
static void draw_names(int sel)
{
	int i;

	if(caps_on)
		return;
	names_clear();
	for(i=0; i<t_n; i++){
		int u = t_order[i];
		char *s = (u<user_num)? users[u].name : "New user";
		int w = A->text_width(s), x = t_cx[i]-w/2, y = TILE_Y + t_size[i]/2 + 6;
		if(x<-20 || x>340)
			continue;
		A->menu_draw_string(x, y, (i==sel)? TEXT_COLOR : (COL_DIM<<4)|COL_CLEAR, s, 0, 319);
		if(u<user_num && users[u].points>0){               // the points under it, the mark
			char pt[16];                                     // after them (as the main menu's)
			A->snprintf(pt, sizeof(pt), "%d" RA_CUP, users[u].points);
			A->menu_draw_string(t_cx[i]-A->text_width(pt)/2, y+15, (COL_DIM<<4)|COL_CLEAR, pt, 0, 319);
		}
		if(u<user_num){
			char *a = (i==t_me)? "playing" : (users[u].admin)? "admin" : NULL;
			if(a)
				A->menu_draw_string(t_cx[i]-A->text_width(a)/2, TILE_Y - t_size[i]/2 - 19,
						(COL_DIM<<4)|COL_CLEAR, a, 0, 319);
		}
	}
}


// The tiles' VDP1 list for this frame: the highlighted one framed in the accent colour. (The
// one playing had a frame of its own too: it ran into the "playing" label, and the label says
// it.)
static void draw_tiles(int sel)
{
	u16 fill = rgb555(A->theme_rgb(COL_BAR)), acc = rgb555(A->theme_rgb(COL_ACCENT));
	u16 fg = rgb555(A->theme_rgb(COL_DIM)), fgs = rgb555(A->theme_rgb(COL_TITLE));
	int i;

	list_begin();
	for(i=0; i<t_n; i++){
		int s = t_size[i], x = t_cx[i]-s/2, y = TILE_Y-s/2, u = t_order[i];
		if(x+s<0 || x>320)
			continue;
		if(i==sel)
			box(x-3, y-3, x+s+2, y+s+2, acc);
		box(x, y, x+s-1, y+s-1, fill);
		if(u<user_num && u<AV_SLOTS && av_tex[u].w)
			sprite(u, x+4, y+4, x+s-5, y+s-5);
		else if(u<user_num)
			figure(x+4, y+4, s-8, (i==sel)? fgs : fg);
		else{
			box(x+s/2-2, y+s/4, x+s/2+1, y+s*3/4-1, (i==sel)? fgs : fg);      // a plus
			box(x+s/4, y+s/2-2, x+s*3/4-1, y+s/2+1, (i==sel)? fgs : fg);
		}
	}
	caps_draw(sel);
	list_end();
}


// A frame of the row: the tiles eased toward their places; 1 once they're all there.
static int tiles_step(int sel)
{
	int cx[TILE_NUM], size[TILE_NUM], i, settled = 1;

	tile_targets(sel, t_n, cx, size);
	for(i=0; i<t_n; i++){
		int d = cx[i]-t_cx[i], e = size[i]-t_size[i];
		t_cx[i] += (d>0)? (d+2)/3 : -((-d+2)/3);
		t_size[i] += (e>0)? (e+1)/2 : -((-e+1)/2);
		if(d || e)
			settled = 0;
	}
	return settled;
}


// The screen set up for the row: the pictures loaded, VDP1 on. The text layer: title, hint.
static void tiles_enter(char *title, char *hint_text, int sel)
{
	int i;

	A->screen_fade(1);
	A->carousel_reset();
	A->toast_off();                    // (one from the screen before: going on its timer it
	                                   // later erased its box, by then this screen's hint)
	for(i=0; i<user_num && i<AV_SLOTS; i++)
		av_load(users[i].avatar, i);
	caps_make();
	A->vdp1_flush();
	screen(title);
	if(hint_text)
		hint(hint_text);
	tile_targets(sel, t_n, t_cx, t_size);
	A->car_vdp1_on();
}


// START on a tile screen: its controls. With no one signed in (power-up, after a sign-out) the
// pop-up's "A+B+C+Start: Sign out" line is left off: it would do nothing there.
static void tiles_controls(char *help)
{
	int on = rec->on;

	if(rec->id[0]==0)
		rec->on = 0;                   // (profile_on(): the pop-up's test for that line)
	A->controls_popup(help, idle);
	rec->on = on;
	tiles_mark();                      // the text layer drawn again (the pop-up cleared its box)
}


// A note over "Who's playing?"'s hint (the wrong passcode), drawn as a toast is but higher: a
// toast's place is the hint's.
#define NOTE_Y        186
static char *note_msg;                // the note to show (choose_user()), till note_end
static u32 note_end;

static void note_draw(int on)
{
	int w = A->text_width(note_msg)+24, x0 = (320-w)/2;

	A->put_box(x0, NOTE_Y, x0+w-1, NOTE_Y+19, (on)? COL_BAR : COL_CLEAR);
	if(!on)
		return;
	A->put_rect(x0, NOTE_Y, x0+w-1, NOTE_Y+19, COL_ACCENT);
	A->menu_draw_string(x0+12, NOTE_Y+2, (COL_TEXT<<4)|COL_BAR, note_msg, 0, 319);
}


// Who's playing (power-up; and Switch user, with B allowed). The row: the users in the file's
// order, then "+". Returns the tile's user (user_num for a new one), or -1 for B.
#define SIGNIN_HELP   "\xc2\xab \xc2\xbb\tMove\nA / C\tSelect"

static int tile_screen(char *title, int sel, int cancel)
{
	int names = 0, shown = 0, r;
	char *hint_text = (cancel)? "A: Select     B: Back" : "A: Select";

	tiles_order(0);
	tiles_enter(title, hint_text, sel);
	on_toast_end = tiles_mark;
	tiles_dirty = 0;
	if(note_msg){
		note_draw(1);
		note_end = A->get_timer() + A->hz*5/2;
	}
	while(1){
		u32 ctrl = A->conio_getc();
		int old = sel;
		if(ctrl){
			if(BUTTON_DOWN(ctrl, PAD_LEFT) && sel>0)
				sel -= 1;
			else if(BUTTON_DOWN(ctrl, PAD_RIGHT) && sel<t_n-1)
				sel += 1;
			else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)){
				A->sfx_play(SFX_OK);
				r = t_order[sel];
				break;
			}else if(BUTTON_DOWN(ctrl, PAD_B) && cancel){
				A->sfx_play(SFX_BACK);
				r = -1;
				break;
			}else if(BUTTON_DOWN(ctrl, PAD_START)){
				tiles_controls((cancel)? SIGNIN_HELP "\nB\tBack" : SIGNIN_HELP);
			}
			if(sel!=old){
				A->sfx_play(SFX_MOVE);
				names = 0;
			}
		}
		if(note_msg && (int)(A->get_timer()-note_end)>=0){
			note_draw(0);
			note_msg = NULL;
		}
		if(tiles_dirty){
			tiles_dirty = 0;
			screen(title);
			hint(hint_text);
			if(note_msg)
				note_draw(1);
			names = 0;
		}
		if(A->frame_new()){
			int settled = tiles_step(sel);
			if(A->vdp1_list_free()){
				draw_tiles(sel);
				if(!names){
					if(settled || caps_on){
						draw_names(sel);
						names = 1;
					}else
						names_clear();
				}
				if(!shown){
					shown = 1;
					A->screen_fade(0);
				}
			}
		}
		idle();
	}
	on_toast_end = NULL;
	note_msg = NULL;                   // (gone with the screen)
	A->screen_fade(1);
	A->carousel_reset();
	return r;
}


// The Users screen's choices for the highlighted tile: into items (n of them), their meaning
// in opts (0 switch, 1 picture, 2 admin settings, 3 new user, 4 name, 5 profiles on). OPT_MAX
// at most.
static int user_options(int tile, int *opts)
{
	int u = t_order[tile], n = 0;

	if(u>=user_num){
		items[n] = "New user";
		opts[n++] = 3;
		return n;
	}
	if(!prof_on){                          // off: this user is everyone; turning on is the point
		items[n] = "Turn on user profiles";
		opts[n++] = 5;
		items[n] = "Change profile picture";
		opts[n++] = 1;
		items[n] = "Change name";
		opts[n++] = 4;
		return n;
	}
	if(tile!=t_me){
		items[n] = "Switch user";
		opts[n++] = 0;
	}else{
		items[n] = "Change profile picture";
		opts[n++] = 1;
		items[n] = "Change name";
		opts[n++] = 4;
	}
	if(users[u].admin){
		items[n] = "Admin settings";
		opts[n++] = 2;
	}
	return n;
}


static void draw_options(int tile, int cur)
{
	int opts[OPT_MAX], n = user_options(tile, opts), i;

	A->put_box(0, OPT_Y-2, 319, OPT_Y+OPT_MAX*OPT_H, COL_CLEAR);
	for(i=0; i<n; i++){
		int w = A->text_width(items[i]), x = 160-w/2, y = OPT_Y+i*OPT_H;
		if(i==cur)
			A->put_box(x-10, y-1, x+w+9, y+OPT_H-3, COL_SELBG);
		A->menu_draw_string(x, y, (i==cur)? SEL_COLOR : TEXT_COLOR, items[i], 0, 319);
	}
}


/******************************************************************************/
// Users


static int add_user(void)
{
	USER *u;

	if(user_num>=MAX_USERS){
		A->toast_show("There is no room for another user.", 2000);
		return 0;
	}
	u = &users[user_num];
	new_user(u, "");
	if(!edit_name("New user", u->name))
		return 0;
	user_num += 1;
	pick_avatar(u);
	return (save()>=0);
}


// The list of users to pick from (a pop-up). Returns the index, or -1 (B).
static int pick_user(char *title)
{
	int i, n = 0;

	for(i=0; i<user_num; i++){
		A->snprintf(labels[n], sizeof(labels[n]), "%s%c%s", users[i].name, COL_ESC+COL_DIM,
				(users[i].admin)? "  admin" : "");
		items[n] = labels[n];
		n += 1;
	}
	return A->choice_popup(title, items, n, 0, idle);
}


static void popup_screen(char *title)
{
	A->screen_fade(1);
	A->carousel_reset();
	screen(title);
	A->screen_fade(0);
}


static void edit_user(USER *u)
{
	char title[48];

	while(1){
		int n = 0, r, k_code, k_nocode = -1, k_admin, k_remove, k_pic, k_code2 = -1, k_nocode2 = -1;
		A->snprintf(title, sizeof(title), "%s", u->name);
		items[n++] = "Rename";
		k_pic = n;
		items[n++] = "Picture";
		k_code = n;
		items[n++] = (u->code[0])? "Change the passcode" : "Set a passcode";
		if(u->code[0]){
			k_nocode = n;
			items[n++] = "Remove the passcode";
		}
		if(u->admin && u->code[0]){
			// an admin's second passcode: signs in as them with the games marked Admins Only
			// nowhere, and nothing on screen to say so (devdocs/14); never part of the setup
			k_code2 = n;
			items[n++] = (u->code2[0])? "Change the non-admin passcode" : "Set a non-admin passcode";
			if(u->code2[0]){
				k_nocode2 = n;
				items[n++] = "Remove the non-admin passcode";
			}
		}
		k_admin = n;
		items[n++] = (u->admin)? "Not an admin" : "Make an admin";
		k_remove = n;
		items[n++] = "Remove the user";
		popup_screen("Users");
		r = A->choice_popup(title, items, n, 0, idle);
		if(r<0)
			return;
		if(r==0){
			if(edit_name("Rename", u->name))
				save();
		}else if(r==k_pic){
			if(pick_avatar(u))
				save();
		}else if(r==k_code){
			char c[12];
			if(set_code(u->name, c)){
				if(u->code2[0] && streq(c, u->code2)){
					A->toast_show("That's the non-admin passcode. Choose another.", 2500);
				}else{
					scopy(u->code, c, sizeof(u->code));
					save();
				}
			}
		}else if(r==k_nocode){
			u->code[0] = u->code2[0] = 0;
			save();
		}else if(r==k_code2){
			char c[12];
			code_kind = "non-admin passcode";
			int ok = set_code(u->name, c);
			code_kind = "passcode";
			if(ok){
				if(streq(c, u->code)){
					A->toast_show("That's the admin passcode. Choose another.", 2500);
				}else{
					scopy(u->code2, c, sizeof(u->code2));
					save();
					A->toast_show("Signs in as this admin without the games marked Admins Only.", 3500);
				}
			}
		}else if(r==k_nocode2){
			u->code2[0] = 0;
			save();
		}else if(r==k_admin){
			if(streq(u->id, "u0") && u->admin){
				A->toast_show("The first admin is always an admin.", 2000);
			}else{
				u->admin ^= 1;
				if(!u->admin)
					u->code2[0] = 0;
				save();
			}
		}else if(r==k_remove){
			if(streq(u->id, "u0")){
				A->toast_show("The first admin can't be removed.", 2000);
			}else if(current()==u){
				A->toast_show("The current user can't be removed.", 2000);
			}else{
				items[0] = "Remove";
				items[1] = "Keep";
				A->snprintf(title, sizeof(title), "Remove %s?", u->name);
				if(A->choice_popup(title, items, 2, 1, idle)==0){
					int k = u-users;
					for(; k<user_num-1; k++)
						users[k] = users[k+1];
					user_num -= 1;
					save();
					A->toast_show("User removed. Their saves stay on the card.", 2500);
					return;
				}
			}
		}
	}
}


// Profiles on: the first admin gets a passcode if they have none (given up: nothing changes),
// a Guest if they're the only user, the file rewritten, the one playing kept.
static void turn_on(void)
{
	if(users[0].code[0]==0 && !set_code(users[0].name, users[0].code))
		return;
	if(user_num==1){                       // (set up without them: a Guest too, as at the first start)
		new_user(&users[1], "Guest");
		user_num = 2;
	}
	prof_on = 1;
	save();
	choose(current()? current() : &users[0], 0);
	A->toast_show("Profiles are on.", 2000);
}


static void admin_settings(void)
{
	while(1){
		int n = 0, r;
		items[n++] = "Users: edit, pictures, passcodes, admins";
		items[n++] = (prof_on)? "Turn profiles off" : "Turn profiles on";
		popup_screen("Admin settings");
		r = A->choice_popup("Admin settings", items, n, 0, idle);
		if(r<0)
			return;
		if(r==0){
			int k = pick_user("Which user?");
			if(k>=0)
				edit_user(&users[k]);
		}else if(r==1){
			if(prof_on){
				items[0] = "Turn them off";
				items[1] = "Keep them on";
				if(A->choice_popup("Everyone plays as the first admin, no passcode", items, 2, 1, idle)==0){
					prof_on = 0;
					save();
					choose(&users[0], 0);
					A->toast_show("Profiles are off.", 2000);
				}
			}else{
				turn_on();
			}
		}
	}
}


/******************************************************************************/
// The first start, choosing at power-up, the Users tile


static void first_start(void)
{
	USER *u;

	// (The pop-up takes the middle of the screen, rows ~72-168: the words go above and below it,
	// short enough for 320 px.)
	screen("User profiles");
	line(36, TEXT_COLOR, "Each user: their own saves and play data.");
	line(52, TEXT_COLOR, "Admins can keep games to themselves.");
	line(180, (COL_DIM<<4)|COL_CLEAR, "Without them: one user, no passcode, as before.");
	line(196, (COL_DIM<<4)|COL_CLEAR, "The Users tile can change this later.");
	A->screen_fade(0);

	user_num = 1;
	u = &users[0];
	scopy(u->id, "u0", sizeof(u->id));
	u->admin = 1;
	u->code[0] = u->code2[0] = 0;
	scopy(u->avatar, av_default, sizeof(u->avatar));
	scopy(u->name, "Admin", sizeof(u->name));

	items[0] = "Yes: an admin with a passcode, and a Guest";
	items[1] = "No: one user, no passcode";
	int r;
	do{                                    // (B isn't an answer: it chose "No" once)
		r = A->choice_popup("Use user profiles?", items, 2, 0, idle);
	}while(r<0);
	if(r!=0){
		prof_on = 0;
		save();
		choose(u, 0);
		return;
	}
	edit_name("The admin's name", u->name);
	while(!set_code(u->name, u->code))
		A->toast_show("Please set a passcode for the admin.", 2000);
	pick_avatar(u);
	new_user(&users[1], "Guest");
	user_num = 2;
	prof_on = 1;
	save();
	choose(u, 0);
	popup_screen("User profiles");
	A->toast_show("Profiles are set up. Playing as the admin.", 2500);
	u32 t = A->get_timer();
	while(A->get_timer()-t < A->hz*2)
		idle();
}


// Power-up: who's playing?
static void choose_user(void)
{
	int sel = 0;

	points_update(0);                  // (no one signed in: without the hidden games)
	while(1){
		int k = tile_screen("Who's playing?", sel, 0);
		if(k==user_num){
			add_user();
			sel = user_num-1;
			continue;
		}
		sel = k;
		int r = ask_code(&users[k]);
		if(r>0){
			choose(&users[k], r==2);
			return;
		}
		if(r<0)
			note_msg = WRONG_CODE;     // (over the hint, back on this screen)
	}
}


// The Users tile: the users as tiles, the one playing first and marked, "+" last; under the
// highlighted one its choices (Up/Down, A): Switch user (a passcode for an admin), Change
// profile picture (the one playing), Admin settings (an admin's tile: the one playing, or
// that admin's passcode), New user. B goes back to the main menu.
#define USERS_HELP    "\xc2\xab \xc2\xbb\tMove\n\xe2\x96\xb2\xe2\x96\xbc\tChoose\nA / C\tSelect\nB\tMain menu"

static void users_menu(void)
{
	int sel = 0, cur = 0, names = 0, shown = 0, opts[OPT_MAX], n, keep = 0, wrong = 0;

	while(1){
		points_update(admin_view());   // (again if a switch changed whether hidden games count)
		if(keep){                      // back from a switch's passcode: the row as it was,
			USER *me = current();      // "playing" moved
			int i;
			keep = 0;
			t_me = -1;
			for(i=0; i<t_n; i++)
				if(me && t_order[i]==me-users)
					t_me = i;
		}else
			tiles_order(1);
		if(sel>=t_n)
			sel = t_n-1;
		n = user_options(sel, opts);
		if(cur>=n)
			cur = 0;
		tiles_enter("Users", NULL, sel);
		on_toast_end = tiles_mark;
		tiles_dirty = 0;
		if(wrong)                      // a passcode just given wrong (a switch, admin settings)
			A->toast_show(WRONG_CODE, 2500);
		wrong = 0;
		names = 0;
		shown = 0;
		int act = -1;
		while(act<0){
			u32 ctrl = A->conio_getc();
			int old = sel, oldc = cur;
			if(ctrl){
				if(BUTTON_DOWN(ctrl, PAD_LEFT) && sel>0)
					sel -= 1;
				else if(BUTTON_DOWN(ctrl, PAD_RIGHT) && sel<t_n-1)
					sel += 1;
				else if(BUTTON_DOWN(ctrl, PAD_UP) && cur>0)
					cur -= 1;
				else if(BUTTON_DOWN(ctrl, PAD_DOWN) && cur<n-1)
					cur += 1;
				else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)){
					A->sfx_play(SFX_OK);
					act = opts[cur];
					if(act==0 && users[t_order[sel]].code[0]==0){
						// no passcode: switched here, "playing" and the choices moved
						choose(&users[t_order[sel]], 0);
						if(points_update(admin_view())){
							caps_points();
							A->vdp1_flush();
						}
						t_me = sel;
						n = user_options(sel, opts);
						cur = 0;
						names = 0;
						act = -1;
					}
				}else if(BUTTON_DOWN(ctrl, PAD_B)){
					A->sfx_play(SFX_BACK);
					act = 9;
				}else if(BUTTON_DOWN(ctrl, PAD_START)){
					tiles_controls(USERS_HELP);
				}
				if(sel!=old){
					A->sfx_play(SFX_MOVE);
					n = user_options(sel, opts);
					cur = 0;
					names = 0;
				}else if(cur!=oldc){
					A->sfx_play(SFX_MOVE);
					draw_options(sel, cur);
				}
			}
			if(tiles_dirty){
				tiles_dirty = 0;
				screen("Users");
				names = 0;
			}
			if(A->frame_new()){
				int settled = tiles_step(sel);
				if(A->vdp1_list_free()){
					draw_tiles(sel);
					if(!names){
						if(settled || caps_on){         // (sprites: the choices at once, as
							draw_names(sel);            // the names slide)
							draw_options(sel, cur);
							names = 1;
						}else{
							names_clear();
							A->put_box(0, OPT_Y-2, 319, OPT_Y+OPT_MAX*OPT_H, COL_CLEAR);
						}
					}
					if(!shown){
						shown = 1;
						A->screen_fade(0);
					}
				}
			}
			idle();
		}
		on_toast_end = NULL;
		A->screen_fade(1);
		A->carousel_reset();

		USER *u = (t_order[sel]<user_num)? &users[t_order[sel]] : NULL;
		if(act==9)
			return;
		if(act==0 && u){
			int r = ask_code(u);       // (a passcode: asked on its screen; the row comes back
			if(r>0)
				choose(u, r==2);       // as it was, "playing" moved; the menu applies the
			wrong = (r<0);             // switch, saves, status, the icon, when B leaves)
			keep = 1;
		}else if(act==1 && u){
			if(pick_avatar(u))
				save();
		}else if(act==4 && u){
			if(edit_name("Change name", u->name))
				save();
		}else if(act==5){
			turn_on();                 // (the row again: everyone, "+")
		}else if(act==2 && u){
			int r = (sel==t_me && !rec->limited)? 1 : ask_code(u);
			if(r==1)                   // (the non-admin passcode doesn't open these)
				admin_settings();
			wrong = (r<0);
		}else if(act==3){
			add_user();
		}
	}
}


void app_main(const APP_API *api)
{
	A = api;
	if(A->version<2){
		A->toast_show("The menu is older than this app.", 3000);
		return;
	}
	A->screen_fade(1);
	A->sfx_init();                         // (at power-up the menu hasn't made them yet: "Who's
	                                       // playing?" was silent; from the tile, already made)
	caps_on = (A->version>=5);
	int have = load();
	av_list();
	if(have>0)
		default_pictures();
	if(have<0){
		popup_screen("Users");
		A->toast_show("Could not read profiles.txt.", 3000);
		u32 t = A->get_timer();
		while(A->get_timer()-t < A->hz*3)
			idle();
	}else if(have==0){
		first_start();
	}else if(!prof_on){
		users_menu();                      // (from the tile: profiles off, the admin playing)
	}else if(current()){
		users_menu();                      // from the tile
	}else{
		choose_user();                     // power-up
	}
	A->screen_fade(1);
	A->carousel_reset();
}

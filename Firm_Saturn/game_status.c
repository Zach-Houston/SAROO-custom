/*
 * Per-game play data (status, favorite, plays, last played, time played), kept in
 * /SAROO/status.txt.
 *
 * File format, one game per line, TAB-separated:
 *   <status> <fav> <plays> <order> <last played> <minutes> <key>
 *     status     : unplayed / playing / completed
 *     fav        : "*" for a favorite, else "-"
 *     plays      : number of launches from this menu
 *     order      : launch order (higher = more recent), used for "Recently Played"
 *     last played: "YYYY-MM-DD HH:MM", or "-" when the Saturn clock wasn't set
 *     minutes    : time played (2026-10-25: the MCU counts it in playtime.txt, playtime_merge())
 *     key        : the game's folder name, or "<category>/<folder>" when categories are used
 * Lines without the minutes (before 2026-10-25), and with just "<status> <key>" (the first
 * version of this file), are still read. Games with nothing to remember are not stored.
 *
 * Also loads /SAROO/gameinfo.txt (player count, year, genre, About offset, display name; see
 * parse_info_line()) into records of their own.
 *
 * The table lives in spare cartridge SDRAM (see main.h), not in the firmware image.
 */

#include "main.h"

/******************************************************************************/

#define GSTAT_REC_MAX   4096
#define GSTAT_SLOTS     8192

#define GSTAT_FILE      "/SAROO/status.txt"
#define GINFO_FILE      "/SAROO/gameinfo.txt"
#define GSTAT_HEADER    "# SAROO game status: status, favorite, plays, order, last played, minutes, game\n"

static GSTAT_REC *gstat_db = (GSTAT_REC*)GSTAT_DB_ADDR;
static u16 *gstat_slot = (u16*)GSTAT_HASH_ADDR;   // record index+1, 0 = empty
static char *gstat_text = (char*)GSTAT_FILE_ADDR;
static int gstat_num;
static int gstat_loaded;
static u32 gstat_seq;
static int gstat_save_to(char *path);

char *gstat_name[GSTAT_NUM] = {"New", "Playing", "Completed"};   // on screen; "unplayed" in the file
// List markers: ideographic space (same width as the symbols), white circle, black circle.
char *gstat_mark[GSTAT_NUM] = {"　", "○", "●"};
// Status words in status.txt.
static char *gstat_word[GSTAT_NUM] = {"unplayed", "playing", "completed"};

/******************************************************************************/

// FNV-1a
static u32 key_hash(char *key)
{
	u32 hash = 0x811c9dc5;

	while(*key){
		hash ^= (u8)*key++;
		hash *= 0x01000193;
	}

	return hash;
}


static void key_copy(char *dst, char *src)
{
	strncpy(dst, src, GSTAT_KEY_MAX-1);
	dst[GSTAT_KEY_MAX-1] = 0;
}


GSTAT_REC *gstat_lookup(char *key, int create)
{
	char kbuf[GSTAT_KEY_MAX];

	key_copy(kbuf, key);
	u32 hash = key_hash(kbuf);
	int s = hash&(GSTAT_SLOTS-1);

	while(gstat_slot[s]){
		GSTAT_REC *rec = &gstat_db[gstat_slot[s]-1];
		if(rec->hash==hash && strcmp(rec->key, kbuf)==0)
			return rec;
		s = (s+1)&(GSTAT_SLOTS-1);
	}

	if(!create || gstat_num>=GSTAT_REC_MAX)
		return NULL;

	GSTAT_REC *rec = &gstat_db[gstat_num];
	memset(rec, 0, sizeof(GSTAT_REC));
	rec->hash = hash;
	strcpy(rec->key, kbuf);

	gstat_num += 1;
	gstat_slot[s] = gstat_num;
	return rec;
}


u32 gstat_next_seq(void)
{
	gstat_seq += 1;
	return gstat_seq;
}

/******************************************************************************/


static u32 parse_num(char *s)
{
	u32 v = 0;

	while(*s>='0' && *s<='9'){
		v = v*10 + (*s-'0');
		s += 1;
	}

	return v;
}


// "YYYY-MM-DD HH:MM" -> date YYYYMMDD, time HHMM. "-" or anything malformed -> 0.
static void parse_date(char *s, u32 *date, u16 *time)
{
	*date = 0;
	*time = 0;
	if(strlen(s)<16 || s[4]!='-' || s[7]!='-' || s[13]!=':')
		return;

	*date = parse_num(s)*10000 + parse_num(s+5)*100 + parse_num(s+8);
	*time = parse_num(s+11)*100 + parse_num(s+14);
}


static void parse_line(char *line)
{
	char *field[7];
	int nf, i;

	if(line[0]=='#')
		return;

	nf = 0;
	field[nf++] = line;
	while(nf<7){
		char *tab = strchr(field[nf-1], '\t');
		if(tab==NULL)
			break;
		*tab = 0;
		field[nf++] = tab+1;
	}
	if(nf!=2 && nf!=6 && nf!=7)
		return;

	for(i=0; i<GSTAT_NUM; i++){
		if(strcmp(field[0], gstat_word[i])==0)
			break;
	}
	if(i==GSTAT_NUM)
		return;

	GSTAT_REC *rec = gstat_lookup(field[nf-1], 1);
	if(rec==NULL)
		return;

	rec->status = i;
	if(nf>=6){
		rec->fav   = (field[1][0]=='*');
		rec->plays = parse_num(field[2]);
		rec->seq   = parse_num(field[3]);
		parse_date(field[4], &rec->date, &rec->time);
		if(rec->seq>gstat_seq)
			gstat_seq = rec->seq;
	}
	if(nf==7)
		rec->minutes = parse_num(field[5]);
}


/******************************************************************************/
// Game info: gameinfo.txt, made by tools/gameinfo. TAB-separated, "-" for an empty field:
//   players  year  genre  rating  about  display name  game folder
// Older lines are read too: the same without the rating, and "players<TAB>game folder". Stored in records keyed "\1folder",
// which gstat_save() skips (none of the status fields are set in them). Genres and display
// names go in a string pool; records hold references (offset+1).


static char *ginfo_pool = (char*)GINFO_POOL_ADDR;
static int ginfo_pool_len;
static u16 genre_ref[255];     // pool reference of each distinct genre
static int ginfo_genres;


// Store a string in the pool. Returns its reference, 0 if the pool is full.
static int pool_add(char *s)
{
	int n = strlen(s)+1;

	if(ginfo_pool_len+n >= GINFO_POOL_MAX)
		return 0;
	strcpy(ginfo_pool+ginfo_pool_len, s);
	ginfo_pool_len += n;
	return ginfo_pool_len-n+1;
}


char *ginfo_str(int ref)
{
	return (ref)? ginfo_pool+ref-1 : NULL;
}


// Genre number + 1 for a genre name, adding it the first time. 0 if there's no room.
static int genre_num(char *name)
{
	int i;

	for(i=0; i<ginfo_genres; i++){
		if(strcmp(ginfo_str(genre_ref[i]), name)==0)
			return i+1;
	}
	if(ginfo_genres>=255)
		return 0;
	int ref = pool_add(name);
	if(ref==0)
		return 0;
	genre_ref[ginfo_genres++] = ref;
	return ginfo_genres;
}


// Name of genre number+1 g (as stored in a record), or NULL.
char *ginfo_genre(int g)
{
	return (g>0 && g<=ginfo_genres)? ginfo_str(genre_ref[g-1]) : NULL;
}


static int is_set(char *field)
{
	return field[0] && strcmp(field, "-");
}


// "3.9" -> 39
static int parse_rating(char *s)
{
	int r = parse_num(s)*10;
	char *dot = strchr(s, '.');

	if(dot && dot[1]>='0' && dot[1]<='9')
		r += dot[1]-'0';
	return (r>255)? 255 : r;
}


static void parse_info_line(char *line)
{
	char key[GSTAT_KEY_MAX];
	char *field[7];
	int nf;

	if(line[0]=='#')
		return;

	nf = 0;
	field[nf++] = line;
	while(nf<7){
		char *tab = strchr(field[nf-1], '\t');
		if(tab==NULL)
			break;
		*tab = 0;
		field[nf++] = tab+1;
	}
	if((nf!=2 && nf!=6 && nf!=7) || field[nf-1][0]==0)
		return;

	snprintf(key, sizeof(key), "\1%s", field[nf-1]);
	GSTAT_REC *rec = gstat_lookup(key, 1);
	if(rec==NULL)
		return;

	u32 players = parse_num(field[0]);
	rec->players = (players>255)? 255 : players;
	if(nf>=6){
		// v3 has the rating as the 4th field; v2 lacks it
		char **f = (nf==7)? field+1 : field;
		rec->year = parse_num(field[1]);
		if(is_set(field[2]))
			rec->genre = genre_num(field[2]);
		if(nf==7 && is_set(field[3]))
			rec->rating = parse_rating(field[3]);
		if(f[3][0]>='0' && f[3][0]<='9')
			rec->about = parse_num(f[3])+1;
		if(is_set(f[4]))
			rec->title = pool_add(f[4]);
	}
}


// The game info record of a game folder, or NULL.
GSTAT_REC *gstat_info(char *name)
{
	char key[GSTAT_KEY_MAX];

	snprintf(key, sizeof(key), "\1%s", name);
	return gstat_lookup(key, 0);
}


static void parse_file(char *fname, void (*parse)(char *line))
{
	int len, tries;

	for(tries=0; tries<3; tries++){             // a card read error (-1) is worth another go
		len = read_file(fname, 0, GSTAT_FILE_MAX-1, gstat_text);
		if(len!=-1)
			break;
	}
	if(len<=0)
		return;
	gstat_text[len] = 0;

	char *line = gstat_text;
	while(*line){
		char *next = strchr(line, '\n');
		if(next)
			*next++ = 0;
		else
			next = line+strlen(line);

		char *cr = strchr(line, '\r');
		if(cr)
			*cr = 0;

		parse(line);
		line = next;
	}
}


// The last game's playtime, into its record. launch_game() writes PLAYTIME_FILE before it loads
// a game, "00000\t00000\t00000\t<key>\n", and the MCU (Firm_MCU saturn_main.c) keeps its numbers
// up to date while the game runs: minutes played, its longest write (ms), the times a due write
// waited for a quiet moment (the last two only for looking at). Read once per start of the menu,
// then emptied, so it counts once.
// The file, into gstat_text: -1 if there's none (or it's empty: nothing was played since), else
// the minutes (0 if it isn't in the form above, *key NULL), *id whose they are. Since profiles
// (2026-10-26) the line is "<id>\t<key>"; one without the id is u0's.
static int playtime_read(char **id, char **key)
{
	char *t = gstat_text, *e, *tab;
	int len = read_file(PLAYTIME_FILE, 0, 511, t);

	*key = NULL;
	if(len<=0)
		return -1;
	t[len] = 0;
	if(!(len>=19 && t[5]=='\t' && t[11]=='\t' && t[17]=='\t'))
		return 0;
	for(e=t+18; *e && *e!='\n' && *e!='\r'; e++)
		;
	*e = 0;
	tab = strchr(t+18, '\t');
	if(tab){
		*tab = 0;
		*id = t+18;
		*key = tab+1;
	}else{
		*id = "u0";
		*key = t+18;
	}
	return parse_num(t);
}


// The minutes of the user playing now, into their record (the table loaded); the file emptied.
static void playtime_merge(void)
{
	char *id, *key;
	int min = playtime_read(&id, &key);

	if(min<0)
		return;
	if(min>0 && key && strcmp(id, profile_id())==0){
		GSTAT_REC *rec = gstat_lookup(key, 1);
		if(rec){
			rec->minutes += min;
			gstat_save();                      // (writes gstat_text: the file's text is done with)
		}
	}
	write_file(PLAYTIME_FILE, -1, 0, gstat_text);      // emptied
}


// Another user's minutes (they played, and someone else logged in since): into their
// status.txt through the table as scratch, before the user's own is loaded; the file emptied.
static void playtime_take(void)
{
	char *id, *key, k[GSTAT_KEY_MAX+1], path[64];
	int min = playtime_read(&id, &key);

	if(min<=0 || key==NULL || strcmp(id, profile_id())==0)
		return;                                // (none, or the user's own: playtime_merge())
	strncpy(k, key, GSTAT_KEY_MAX);
	k[GSTAT_KEY_MAX] = 0;
	profile_status_path_of(id, path, sizeof(path));
	parse_file(path, parse_line);
	GSTAT_REC *rec = gstat_lookup(k, 1);
	if(rec){
		rec->minutes += min;
		gstat_save_to(path);
	}
	gstat_num = 0;
	gstat_seq = 0;
	memset(gstat_slot, 0, GSTAT_SLOTS*2);
	write_file(PLAYTIME_FILE, -1, 0, gstat_text);      // emptied
}


// "45m", "4h 20m", "4h", or "12h" from 10 hours (the carousel's line, with four flags, a long
// genre and the plays, has no room for more); "" for none.
void playtime_text(u32 minutes, char *buf, int size)
{
	int h = minutes/60, m = minutes%60;

	if(minutes==0)
		buf[0] = 0;
	else if(h==0)
		snprintf(buf, size, "%dm", m);
	else if(m==0 || h>=10)
		snprintf(buf, size, "%dh", h);
	else
		snprintf(buf, size, "%dh %dm", h, m);
}


void gstat_load(void)
{
	if(gstat_loaded)
		return;
	gstat_loaded = 1;

	gstat_num = 0;
	gstat_seq = 0;
	ginfo_pool_len = 0;
	ginfo_genres = 0;
	memset(gstat_slot, 0, GSTAT_SLOTS*2);

	playtime_take();                           // (another user's minutes: into their status.txt)
	parse_file(profile_status_path(), parse_line);
	parse_file(GINFO_FILE, parse_info_line);
	playtime_merge();

	printk("gstat_load: %d entries\n", gstat_num);
}


// Rewrite the user's status.txt (profile.c). Returns 0, or <0 on error.
int gstat_save(void)
{
	return gstat_save_to(profile_status_path());
}

static int gstat_save_to(char *path)
{
	char *p = gstat_text;
	char *end = gstat_text+GSTAT_FILE_MAX;
	char num[32];
	int i;

	strcpy(p, GSTAT_HEADER);
	p += strlen(p);

	for(i=0; i<gstat_num; i++){
		GSTAT_REC *rec = &gstat_db[i];
		if(rec->status==GSTAT_UNPLAYED && !rec->fav && !rec->plays && !rec->seq && !rec->minutes)
			continue;

		// 64 bytes covers the status word, the numbers, the date and the separators.
		if(p+64+strlen(rec->key) > end)
			return -1;

		strcpy(p, gstat_word[rec->status]);
		p += strlen(p);
		snprintf(num, sizeof(num), "\t%c\t%d\t%d\t", rec->fav? '*' : '-', rec->plays, rec->seq);
		strcpy(p, num);
		p += strlen(p);
		if(rec->date){
			snprintf(num, sizeof(num), "%04d-%02d-%02d %02d:%02d", rec->date/10000, (rec->date/100)%100,
					rec->date%100, rec->time/100, rec->time%100);
			strcpy(p, num);
		}else{
			strcpy(p, "-");
		}
		p += strlen(p);
		snprintf(num, sizeof(num), "\t%d\t", rec->minutes);
		strcpy(p, num);
		p += strlen(p);
		strcpy(p, rec->key);
		p += strlen(p);
		*p++ = '\n';
	}

	int retv = write_file(path, -1, p-gstat_text, gstat_text);
	return (retv<0)? retv : 0;
}


/******************************************************************************/

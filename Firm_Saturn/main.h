
#ifndef _MAIN_H_
#define _MAIN_H_

/*****************************************************************************/

typedef unsigned  char u8;
typedef unsigned short u16;
typedef unsigned   int u32;
typedef unsigned long long u64;


#define REG(x)   (*(volatile unsigned   int*)(x))
#define REG32(x) (*(volatile unsigned   int*)(x))
#define REG16(x) (*(volatile unsigned short*)(x))
#define REG8(x)  (*(volatile unsigned  char*)(x))

#define NULL ((void*)0)


#define SS_ID    REG16(0x25807000)
#define SS_VER   REG16(0x25807002)
#define SS_CTRL  REG16(0x25897004)
#define SS_STAT  REG16(0x25897008)
#define SS_TIMER REG32(0x2589700c)
#define SS_CMD   REG16(0x25897010)
#define SS_ARG   REG16(0x25897014)

// SS_CTRL
#define SAROO_EN       0x8000
#define CS0_NONE       0x0000
#define CS0_DATA       0x1000
#define CS0_RAM1M      0x2000
#define CS0_RAM4M      0x3000
#define SAROO_LED      0x0100

// SS_CMD
#define SSCMD_PRINTF   0x0001
#define SSCMD_LISTDISC 0x0002
#define SSCMD_LOADDISC 0x0003
#define SSCMD_CHECK    0x0004
#define SSCMD_UPDATE   0x0005
#define SSCMD_FILERD   0x0006
#define SSCMD_FILEWR   0x0007
#define SSCMD_LISTBINS 0x0008
#define SSCMD_SSAVE    0x0009
#define SSCMD_LSAVE    0x000a
#define SSCMD_LMEMS    0x000b
#define SSCMD_SMEMS    0x000c
#define SSCMD_STARTUP  0x000d
#define SSCMD_SELECT   0x000e
#define SSCMD_VIDEO    0x000f   // video decoded by the MCU (Firm_MCU/Saturn/video.c; devdocs/10)
#define SSCMD_PROFILE  0x0010   // the MCU's save files from /SAROO/users/<id> (TMPBUFF+0x10: the id;
                                // "" the root ones); it clears SS_CMD, so wait on it (profiles)

// SSCMD_VIDEO: SS_ARG the operation, the result back in it (Firm_MCU/Saturn/cdc.h has the same)
#define VOP_LIST       1        // the .avi files in the folder at TMPBUFF+0x10: names at VID_LIST; how many
#define VOP_OPEN       2        // open the AVI at TMPBUFF+0x10: VID_SHARED's W..FRAMES; 0, or <0
#define VOP_PLAY       3        // decode from the first frame into the slots
#define VOP_STOP       4
#define VOP_PAUSE      5        // the picture and the sound stop where they are
#define VOP_RESUME     6
#define VOP_SEEK       7        // from the frame at TMPBUFF+0 (big-endian); 0, or -1 (no index)
#define VOP_INFO       8        // VOP_OPEN's header only (the list), the file not kept open
#define VID_LIST       0x22420000   // VOP_LIST's names, each ending with a 0, then an empty one
#define VID_SHARED     0x22430000   // words in the Saturn's order (the MCU swaps them)
#define VSH_STATE      0x00     // VST_*
#define VSH_W          0x04
#define VSH_H          0x08
#define VSH_FPS_NUM    0x0c     // frames a second = NUM/DEN
#define VSH_FPS_DEN    0x10
#define VSH_FRAMES     0x14
#define VSH_MADE       0x18     // the MCU: frames in the slots so far (frame n in slot n%VID_SLOTS)
#define VSH_USED       0x1c     // the Saturn: it's done with the frames before this
#define VSH_BAD        0x20     // frames that didn't decode
#define VSH_READ_US    0x24     // the last frame: reading it, making it (us); the most making took
#define VSH_MAKE_US    0x28
#define VSH_MAKE_MAX   0x2c
#define VSH_AUDIO      0x30     // samples (44.1 kHz) the sound has played: the clock
#define VSH_HAS_AUD    0x34     // 1: the AVI has sound the MCU plays
#define VSH_AQ         0x38     // CD sectors in the sound's ring (32 at most, 13.3 ms each)
#define VSH_AMIN       0x3c     // ... the fewest it had since the start or a seek
#define VSH_ALOW       0x40     // ... times it was down to its last sector (crackles)
#define VSH_CANSEEK    0x44     // 1: the AVI has an index (idx1)
#define VSH_SKIP       0x48     // frames the MCU skipped, late by the sound's clock
#define VST_IDLE       0
#define VST_PLAYING    1
#define VST_ENDED      2        // all frames made
#define VST_ERROR      3
#define VID_SLOT       0x22440000
#define VID_SLOTS      6
#define VID_SLOT_SIZE  0x13400
#define VSLOT_NUM      0x000    // the frame's number; | VSLOT_KEEP: the one before stays
#define VSLOT_PAL      0x020    // 256 x 0x00BBGGRR (VDP2 colour RAM), entry 0 unused
#define VSLOT_PIX      0x420    // W x H palette entries
#define VSLOT_KEEP     0x80000000

#define SELECT_ENTER   0x8000
#define SELECT_EXIT    0x4000


#define IMGINFO_ADDR   0x22080000
#define SYSINFO_ADDR   0x220a3000
#define SAVINFO_ADDR   0x220a4000
#define TMPBUFF_ADDR   0x220c7000


/*****************************************************************************/
// cdblock


typedef struct {
	u16 cr1;
	u16 cr2;
	u16 cr3;
	u16 cr4;
}CDCMD;

typedef struct {
	int fad;
	int size;
	u8  unit;
	u8  gap;
	u8  fn;
	u8  attr;
}CdcFile;

#define CR1     REG16(0x25890018)
#define CR2     REG16(0x2589001c)
#define CR3     REG16(0x25890020)
#define CR4     REG16(0x25890024)
#define HIRQ    REG16(0x25890008)
#define HMSK    REG16(0x2589000c)

#define HIRQ_CMOK   0x0001
#define HIRQ_DRDY   0x0002
#define HIRQ_CSCT   0x0004
#define HIRQ_BFUL   0x0008
#define HIRQ_PEND   0x0010
#define HIRQ_DCHG   0x0020
#define HIRQ_ESEL   0x0040
#define HIRQ_EHST   0x0080
#define HIRQ_ECPY   0x0100
#define HIRQ_EFLS   0x0200
#define HIRQ_SCDQ   0x0400


#define STATUS_BUSY             0x00
#define STATUS_PAUSE            0x01
#define STATUS_STANDBY          0x02
#define STATUS_PLAY             0x03
#define STATUS_SEEK             0x04
#define STATUS_SCAN             0x05
#define STATUS_OPEN             0x06
#define STATUS_NODISC           0x07
#define STATUS_RETRY            0x08
#define STATUS_ERROR            0x09
#define STATUS_FATAL            0x0a
#define STATUS_PERIODIC         0x20
#define STATUS_TRANSFER         0x40
#define STATUS_WAIT             0x80
#define STATUS_REJECT           0xff


#define INDIRECT_CALL(addr, return_type, ...) (**(return_type(**)(__VA_ARGS__)) addr)

#define bios_run_cd_player  INDIRECT_CALL(0x0600026C, void, void)
#define bios_loadcd_init1   INDIRECT_CALL(0x060002dc, int,  int)  // 00002650
#define bios_loadcd_init    INDIRECT_CALL(0x0600029c, int,  void) // 00001904
#define bios_loadcd_read    INDIRECT_CALL(0x060002cc, int,  void) // 00001912
#define bios_loadcd_boot    INDIRECT_CALL(0x06000288, int,  void) // 000018A8

//!< mode 0 -> check, 1 -> do auth
#define bios_check_cd_auth  INDIRECT_CALL(0x06000270, int,  int mode)


void clear_hirq(int mask);
int wait_hirq(int mask);
int wait_status(int wait);
int cdc_cmd(int wait, CDCMD *cmd, CDCMD *resp, char *cmdname);

int cdc_get_status(int *status);
int cdc_get_hwinfo(int *status);
int cdc_cdb_init(int standby);
int cdc_end_trans(int *cdwnum);
int cdc_get_toc(u8 *buf);

int cdc_play_fad(int mode, int start_fad, int range);

int cdc_cddev_connect(int filter);
int cdc_get_cddev(int *selnum);

int cdc_set_filter_range(int selnum, int start_fad, int num_sector);
int cdc_get_filter_range(int selnum, int *fad, int *num_sector);
int cdc_set_filter_mode(int selnum, int mode);
int cdc_get_filter_mode(int selnum, int *mode);
int cdc_set_filter_connect(int selnum, int c_true, int c_false);
int cdc_get_filter_connect(int selnum, int *c_true, int *c_false);
int cdc_reset_selector(int flag, int selnum);

int cdc_get_buffer_size(int *total, int *pnum, int *free);
int cdc_get_numsector(int selnum, int *snum);
int cdc_calc_actsize(int bufno, int spos, int snum);
int cdc_get_actsize(int *actsize);
int cdc_get_sector_info(int bufno, int secno, int *fad);

int cdc_set_size(int size);
int cdc_get_data(int bufnum, int spos, int snum);
int cdc_get_del_data(int bufnum, int spos, int snum);
void cdc_trans_data(u8 *buf, int length);

int cdc_auth_status(int *status);
int cdc_auth_device(void);
int jhl_auth_hack(int delay);

int cdc_change_dir(int selnum, int fid);
int cdc_read_dir(int selnum, int fid);
int cdc_get_file_scope(int *fid, int *fnum, int *drend);
int cdc_get_file_info(int fid, CdcFile *buf);
int cdc_read_file(int selnum, int fid, int offset);
int cdc_abort_file(void);






void cdc_dump(int count);
void show_selector(int id);
void cdblock_on(int wait);
void cdblock_off(void);
int cdblock_check(void);



int bios_cd_cmd(int type);
int cdc_read_sector(int fad, int size, u8 *buf);
void my_cdplayer(void);

void bup_init(u8 *lib_addr, u8 *work_addr, void *cfg);
void ra_hook_install(void);        // the achievements hook (ra_hook.c; its blocks in ra_hook.h)
extern void (*sys_bup_init)(u8*, u8*, void*);
extern int use_sys_bup;
extern int use_sys_load;

enum{
	BIOS_100J,
	BIOS_100V,
	BIOS_100A,
	BIOS_101A,
	BIOS_SAMS,
	BIOS_101J,
	BIOS_101V,
	BIOS_101H,
	BIOS_102H,
	BIOS_103H,
	BIOS_1003,
	BIOS_UNKNOW,
};

extern int bios_type;

/*****************************************************************************/

extern const int HZ;

#define MS2TICK(ms)  ( (ms) * HZ / 1000)
#define TICK2MS(tk)  ( (tk) * 1000 / HZ)
#define TICK2US(tk)  ( (tk) * 1000*1000 / HZ)

void reset_timer(void);
u32 get_timer(void);
void usleep(u32 us);
void msleep(u32 ms);


void cpu_dmemcpy(void *to, void *from, int size, int ch);
void scu_dmemcpy(void *dst, void *src, int size, int ch);

/*****************************************************************************/

#define PAD_RIGHT   (1<<15)
#define PAD_LEFT    (1<<14)
#define PAD_DOWN    (1<<13)
#define PAD_UP      (1<<12)
#define PAD_START   (1<<11)
#define PAD_A       (1<<10)
#define PAD_C       (1<<9)
#define PAD_B       (1<<8)
#define PAD_RT      (1<<7)
#define PAD_X       (1<<6)
#define PAD_Y       (1<<5)
#define PAD_Z       (1<<4)
#define PAD_LT      (1<<3)

int pad_read(void);

int smpc_cmd(int cmd);

/*****************************************************************************/


void conio_init(void);
int conio_put_char(int x, int y, int color, int ch);
void conio_putc(int ch);
u32 conio_getc(void);

#define BUTTON_DOWN(stat, bt)  ( (stat & ((bt<<16)|bt)) ==  ((bt<<16)|bt) )
#define BUTTON_UP  (stat, bt)  ( ((stat^(~bt)) & ((bt<<16)|bt)) == ((bt<<16)|bt) )


extern int fbw, fbh;

void put_pixel(int x, int y, int c);
void put_line (int x1, int y1, int x2, int y2, int c);
void put_hline(int y, int x1, int x2, int c);
void put_vline(int x, int y1, int y2, int c);
void put_rect (int x1, int y1, int x2, int y2, int c);
void put_box(int x1, int y1, int x2, int y2, int c);


void nbg1_on(void);
void nbg1_set_cram(int index, int r, int g, int b);
void nbg1_put_pixel(int x, int y, int color);

void vdp2_win0(int scr, int outside, int sx, int sy, int ex, int ey);

/*****************************************************************************/


void sci_init(void);
void sci_putc(int ch);
int sci_getc(int timeout);


/*****************************************************************************/

extern int to_stm32;


extern void (*printk_putc)(int ch);
int printk(char *fmt, ...);
int snprintf(char *buf, int size, char *fmt, ...);
#define sprintf(buf, fmt, ...) snprintf(buf, 1024, fmt, __VA_ARGS__)


int strlen(char *s);
int strcmp(char *s1, char *s2);
int strncmp(char *s1, char *s2, int n);
char *strcpy(char *dst, char *src);
char *strncpy(char *dst, char *src, int n);
char *strchr(char *s1, int ch);
u32 strtoul(char *str, char **endptr, int requestedbase, int *ret);

void *memset(void *s, int v, int n);
void *memcpy(void *to, void *from, int n);
int memcmp(void *dst, void *src, int n);


/*****************************************************************************/


int read_file (char *name, int offset, int size, void *buf);
void read_file_start(char *name, u32 offset, u32 size, u32 addr);
void mcu_finish(void);
int  mcu_idle(void);
int read_file_poll(void);
int write_file(char *name, int offset, int size, void *buf);

u32 BE32(void *ptr);
u32 LE32(void *ptr);

u32 get_build_date(void);

/*****************************************************************************/


#define ISR_GEN_INST    4
#define ISR_SLOT_INST   6
#define ISR_CPU_ADDR    9
#define ISR_DMA_ADDR    10
#define ISR_NMI         11
#define ISR_UBR         12

#define MASTER_CPU      0x00
#define SLAVE_CPU       0x80



typedef struct {
	u32     pr;
	u32     gbr;
	u32     vbr;
	u32     mach;
	u32     macl;
	u32     r15;
	u32     r14;
	u32     r13;
	u32     r12;
	u32     r11;
	u32     r10;
	u32     r9;
	u32     r8;
	u32     r7;
	u32     r6;
	u32     r5;
	u32     r4;
	u32     r3;
	u32     r2;
	u32     r1;
	u32     r0;
	u32     pc;
	u32     sr;
}REGS;


u32 crc32(u8 *buf, int len, u32 crc);

u32 get_sr(void);
void set_sr(u32 sr);


#define BRK_READ  0x04
#define BRK_WRITE 0x08
#define BRK_RW    0x0c


/*****************************************************************************/


#define MENU_ITEMS    12      // rows of a menu page with a footer bar
#define MENU_ROWS_MAX 13      // rows without one (game screens)

typedef struct menu_desc_t {
	int num;
	int current;
	char title[64];
	char items[MENU_ROWS_MAX][96];
	char *version;
	char *help;      // game screens: no footer bar; Start shows these controls ("button\taction\n"...),
	                 // and status messages become toasts. NULL: footer bar with `version`.
	int (*handle)(int index);
	int rb;                                   // right edge of the item column, 0 = full width
	void (*draw_hook)(struct menu_desc_t *menu); // called after draw_menu_frame()
}MENU_DESC;

#define MENU_EXIT     99
#define MENU_RESTART  98

void menu_init(void);
void add_menu_item(MENU_DESC *menu, char *item);
int menu_run(MENU_DESC *menu);

void menu_status(MENU_DESC *menu, char *string);
void draw_menu_frame(MENU_DESC *menu);
void menu_update(MENU_DESC *menu, int new);
int menu_default(MENU_DESC *menu, int ctrl);


/*****************************************************************************/
// theme (conio.c)

// NBG0 palette entries. Text colours are (fg<<4)|bg, so only entries 0-15 can be used.
// A text string may switch its fg colour with the byte COL_ESC+n (n = palette entry);
// build such strings with "%c" so a following hex digit can't extend the escape.
#define COL_ESC       0x10
#define COL_CLEAR     0    // transparent: shows the gradient backdrop
#define COL_BAR       1    // header and footer bars
#define COL_TITLE     2    // header text
#define COL_HINT      3    // footer text
#define COL_SELBG     4    // selection bar (glows)
#define COL_DIM       5    // secondary text
#define COL_PLAYING   6
#define COL_DONE      7
#define COL_FAV       8
#define COL_ACCENT    9    // thin line under the header
#define COL_FADE      14   // the fading "START: Controls" hint (overlay.c)
#define COL_TEXT      15

#define TEXT_COLOR    ((COL_TEXT<<4)|COL_CLEAR)
#define SEL_COLOR     ((COL_TEXT<<4)|COL_SELBG)
#define BAR_COLOR(fg) (((fg)<<4)|COL_BAR)

#define BACKDROP_TOP     0x101848   // default backdrop gradient, 0xRRGGBB
#define BACKDROP_BOTTOM  0x381058

int  menu_draw_string(int x, int y, int color, char *str, int lb, int rb);
int  text_width(char *str);
int  tex_draw_string(volatile u16 *tex, int tw, int th, int x, int y, u16 color, char *str);
void theme_init(void);
void theme_backdrop(void);
void theme_backdrop_rgb(u32 top, u32 bottom);
void theme_tick(void);
u32  theme_rgb(int col);
void screen_fade(int out);
int  screen_is_dark(void);
void screen_flash_out(void);
void screen_boot_reset(void);
void screen_boot_restore(void);
void wait_vblank(void);


/*****************************************************************************/
// game status (game_status.c)

#define GSTAT_UNPLAYED   0
#define GSTAT_PLAYING    1
#define GSTAT_COMPLETED  2
#define GSTAT_NUM        3
#define GSTAT_ALL        (-1)    // list filter: show every game
#define GSTAT_FAVORITES  3       // list filter: favorites only

#define GSTAT_KEY_MAX    222     // (226 until playtime took 4 bytes of the record)

// One record per game. Status records are keyed by game (status.txt); game info records
// (gameinfo.txt) by "\1" + folder name, and use only the info fields, so gstat_save() skips them.
typedef struct {
	u32  hash;
	u32  seq;       // launch order, newest is highest; 0 = never launched here
	u32  date;      // last launch, YYYYMMDD; 0 = unknown (clock not set)
	u32  minutes;   // time played, minutes (the MCU's count: playtime.txt); summed per game
	u16  time;      // last launch, HHMM
	u16  plays;
	u8   status;
	u8   fav;
	u8   players;   // info: max players; 0 = unknown
	u8   genre;     // info: genre number in the info pool + 1; 0 = none
	u32  about;     // info: offset in gameabout.txt + 1; 0 = none
	u16  year;      // info: release year; 0 = unknown
	u16  title;     // info: display name's offset in the info pool + 1; 0 = the folder name
	u8   rating;    // info: community rating x10 (39 = 3.9 of 5); 0 = none
	u8   unused;
	char key[GSTAT_KEY_MAX];
}GSTAT_REC;
typedef char gstat_rec_is_256[(sizeof(GSTAT_REC)==256)? 1 : -1];   // (GSTAT_DB holds 4096 of them)

// Menu data in spare cartridge SDRAM (unused while the menu runs; outside the 144 KB image).
#define GSTAT_DB_ADDR    0x22200000   // 4096 status records x 256 bytes
#define GSTAT_HASH_ADDR  0x22300000   // 8192 u16 hash slots
#define GLIST_REC_ADDR   0x22304000   // GSTAT_REC* per game list entry (NULL = no record)
#define GLIST_VIS_ADDR   0x22308000   // u16 game list index per visible row
#define GSHELF_ADDR      0x2230a000   // u16 game list index per carousel item
#define GSHELF_TMP_ADDR  0x2230a200   // ... the same for a shelf being counted (GSHELF_MAX entries)
#define GLIST_INFO_ADDR  0x2230c000   // GSTAT_REC* game info record per game list entry (NULL = none)
#define GLIST_MAX        4096
#define GSHELF_MAX       256
#define GSTAT_FILE_ADDR  0x22310000   // status.txt / gameinfo.txt / About text buffer
#define GSTAT_FILE_MAX   0x000e0000
#define GINFO_POOL_ADDR  0x223f0000   // genre and display-name strings from gameinfo.txt
#define GINFO_POOL_MAX   0x00010000
#define GLIST_GROUP_ADDR 0x221e0800   // u16 per game list entry: list index of its group's first disc
#define GLIST_DISCS_ADDR 0x221e2800   // u8 per entry: discs in the group (valid at the first disc)
#define GLIST_GHASH_ADDR 0x221e3800   // u16 x 8192 hash slots, only while building the groups
#define BOX_IMG_ADDR     0x221e8000   // box image read buffer: 32-byte header + up to 48 KB, to 0x221f4020
#define MAN_COVER_ADDR   0x223d0000   // box view: the manual cover's overview (72 KB), in GSTAT_FILE's idle top
#define ABOUT_FILE       "/SAROO/gameabout.txt"   // game descriptions (tools/gameinfo; about.c)
#define ABOUT_TEXT_ADDR  0x223e8000   // the About text (4 KB), after it: kept while the box view runs
#define CAR_MEM_ADDR     0x223ef040   // the carousel's shelf and its game on each, kept across a game (32 bytes;
                                      // at 0x223ef000 with two shelves until 2026-10-25)
#define RETURN_ADDR      0x223ef010   // RETURN_REC: where A+B+C+Start in a game comes back to (16 bytes, to GRID_MEM)
#define GRID_MEM_ADDR    0x223ef020   // the grid's page, sort, filters and game, kept across a game (12 bytes)
                                      // 0x223ef080: PROFILE_REC, 0x223ef100: its texts (profile.h)
#define DATA_COPY_ADDR   0x221f8000   // the firmware's .data as loaded, restored at each start (8 KB max)
#define DATA_COPY_MAX    0x00002000
#define THUMB_PACK_ADDR  0x22600000   // the grid view's boxes (box/thumbs.bin), in the RAM cart's
#define THUMB_PACK_MAX   0x00100000   // ... area, which the menu otherwise leaves free there
#define SHOT_ADDR        0x22700000   // the grid view's gameplay shot (box/shot/<game>.img, 12.8 KB),
#define SHOT_MAX         0x00004000   // ... in the same free area

extern char *gstat_name[GSTAT_NUM];
extern char *gstat_mark[GSTAT_NUM];

void gstat_load(void);
GSTAT_REC *gstat_lookup(char *key, int create);
int  gstat_save(void);
u32  gstat_next_seq(void);
GSTAT_REC *gstat_info(char *name);
char *ginfo_str(int ref);
char *ginfo_genre(int g);


/*****************************************************************************/
// game list and carousel (game_list.c, carousel.c)

#define CAR_BACK   0     // carousel_run(): leave the game screens
#define CAR_LIST   1     //   open the grid view (sliding the carousel off)
#define CAR_EMPTY  2     //   nothing to show; open the grid instead

char *list_name(int index);
int  list_count(void);
GSTAT_REC *list_rec(int index, int create);
int  list_status(int index);
int  list_players(int index);
int  list_rating(int index);
int  list_group(int index);
int  list_discs(int index);
int  list_rep(int head);
int  list_fav(int head);
int  list_minutes(int head);
#define PLAYTIME_FILE    "/SAROO/playtime.txt"   // the MCU counts a game's minutes here (game_status.c)
void playtime_text(u32 minutes, char *buf, int size);
void list_group_name(int index, char *out, int size);
int  list_year(int index);
char *list_genre(int index);
char *list_title(int index);
u32  list_about(int index);
int  clean_name(char *name, char *out, int size, char **region, int *disc);
int  launch_game(int index);
int  game_settings(int index, void (*idle)(void));
int  settings_apply(int index, int opt);
int  carousel_available(void);
void select_game(void);
void select_category(void);
void resume_games(int category);
void game_open_request(int index);
int  list_category(void);
void list_filter_hidden(void);

// The main menu (home.c)
int  home_run(void);
void home_select(int item);
int  app_run(char *path, int item);
void app_exit(void);
#define HOME_GAMES     0     // home_run(): the game screens
#define HOME_BOOT      1     //   the boot menu (upstream's menu)
#define HOME_CDPLAYER  2     //   the BIOS's CD player, on the Saturn's own drive

// A+B+C+Start in a game comes back to the menu (main.c, crt0.S)
typedef struct {
	u32 magic;          // RETURN_MAGIC: a game from the game list is running
	int category;       // ... from this category (-1 none)
	int back;           // RETURN_GAME: the menu starts again from a game (menu_return());
	                    // RETURN_HOME: from an app (app_exit()), back to the main menu
	int game;           // open_game() (an app's "Navigate to this game", 2026-10-27): the game
	                    // whose case to open, in category's list; -1 none
}RETURN_REC;
#define RETURN_GAME  1
#define RETURN_HOME  2
#define RETURN_MAGIC 0x52455452        // "RETR"
void menu_return_entry(void);
void menu_return(void);
void select_bins(void);
void page_update(int up);
int  carousel_run(int slid);
void carousel_new_list(void);
void carousel_reset(void);

void set_cover_pos(int x, int y);
void change_cover_layer(void);
int  smpc_rtc(u32 *date, u16 *time);
u32  LE16(void *ptr);
void LE32W(void *ptr, u32 val);

// VDP1 texture: byte offset in VDP1 VRAM, size
typedef struct {
	u32 addr;
	int w, h;
}VDP1_TEX;

// Carousel services for the box view (carousel.c)
// VDP1 command lists and texture uploads (vdp1.c)
int  frame_new(void);
void vdp1_run(int on);                 // PTMR: drawing every frame, or stopped (uploads go freely)
void vdp1_lists_init(void);
int  vdp1_list_free(void);
int  vdp1_running(void);
void vdp1_quad(int n, int ctrl, int pmod, int colr, int srca, int size, int grda, int *v);
void vdp1_list_end(int n);
void vdp1_upload(u32 dst, void *src, int n);
int  vdp1_pump(void);
int  vdp1_busy(void);
int  vdp1_left(void);                  // u16s left of the upload at the head of the queue
void vdp1_cancel(void);                // the queue dropped
void vdp1_flush(void);
u16 *vdp1_stage(int bytes);
// Profiles (profile.c, profile.h)
void profile_power_on(void);           // the image just loaded: the record blanked (asks again)
int  profile_init(void);
void profile_default(void);
void profile_apply(void);
int  profile_on(void);
int  profile_admin(void);
char *profile_id(void);
char *profile_status_path(void);
void profile_status_path_of(char *id, char *buf, int size);
int  profile_hidden(char *key);
int  profile_hidden_folder(char *name);
int  profile_limited(void);
int  profile_hide(char *key, int hide);
void profile_chord(int pdat);          // A+B+C+Start: signs out (doesn't return then)
u8  *profile_icon(void);               // the user's 32x32 16-colour round icon (.ico), or NULL
char *profile_name(void);              // the user's name, "" with profiles off

int  car_box_begin(int game, VDP1_TEX *front, u32 *free_off, int *free_num, int *rect);
void car_box_end(void);
void car_vdp1_on(void);
int  car_floor(int n, int top);
int  car_draw(int c, int xoff);
int  car_grid_vram(u32 *off, int n);
int  grid_run(int from_carousel);
void grid_open(int game);
#define GRID_BACK      0     // grid_run(): leave the game screens
#define GRID_CAROUSEL  1     //   back to the carousel
void car_box_from(int *rect);
int  car_grid_front(int game, VDP1_TEX *t);
void car_box_used(int n);
void car_box_lost(void);
void car_grid_preload(void);

// Open-box view (boxview.c)
int  box_view(int game);

// Video snaps behind the carousel (snapvid.c)
void video_select(int game);
void video_wait(int ms);
void video_yshift(int rows);
void video_to_sprite(u32 vram);
void video_hide(void);                 // the grid: no frame drawn, the palette left till video_select(-1)
u32  video_frame(int *w, int *h);
#define VBOX_BYTES 0x4b00              // a video frame in VDP1 VRAM (160x120, 8-bit) for the grid
void video_tick(int mcu_free);
int  video_busy(void);

// Language flags (flags.c)
enum { FLAG_JP, FLAG_US, FLAG_UK, FLAG_FR, FLAG_DE, FLAG_ES, FLAG_IT, FLAG_BR, FLAG_KR,
	FLAG_TW, FLAG_SE, FLAG_NL, FLAG_NUM };
void flags_init(void);
int  game_flags(char *name, u8 *out, int max);
void draw_info_row(int x, int y, int center, char *name, int max_flags, int players, int disc, char *extra);  // disc<0: "-disc discs"

// Controls pop-up, toasts, hint (overlay.c)
void controls_popup(char *help, void (*idle)(void));
int  choice_popup(char *title, char **items, int n, int cur, void (*idle)(void));
void toast_show(char *msg, int ms);
int  toast_active(void);
void toast_off(void);
int  toast_tick(void);
void hint_show(void);
void hint_show_text(char *text);
extern u32 hint_fade_to;
void hint_off(void);
void hint_tick(void);

// Manual reader (manual.c)
int  manual_langs(char *group, u32 buf);
void manual_show(char *group, int langs, u32 keep, int page);
int  image_zoom(char *dir, int *rect, void (*scene)(int hide));

// About page (about.c); the box view's About panel uses the pieces
void about_show(int index, int lb, int rb, int fade_in);
int  about_load(int index);
int  about_wrap(int width);
void about_rows(int y, int rows, int top, int lb, int rb, int bg);

// Menu sound effects (sfx.c)
enum { SFX_MOVE, SFX_SHELF, SFX_OK, SFX_BACK, SFX_OPEN, SFX_CLICK, SFX_THUNK, SFX_RISE, SFX_SINK,
	SFX_WHOOSH, SFX_LAUNCH, SFX_PAGE,
	SFX_HOME,       // the main menu's opening sound, from the card (sfx_lend(); 2026-10-27)
	SFX_NUM };      // (new ones go at the end: the apps have the numbers)
void sfx_init(void);
void sfx_play(int id);
int  sfx_lend(const u16 *pcm, int n, int half);
int  isin(int a);

/*****************************************************************************/
// game patch

extern int skip_patch;
extern int need_bup;

void patch_game(char *id);


/*****************************************************************************/

extern u32 debug_flag;

/*****************************************************************************/


void gif_timer(void);


/*****************************************************************************/

#endif


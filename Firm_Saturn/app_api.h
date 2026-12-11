/*
 * Apps: programs loaded from the SD card (/SAROO/APPS/<name>.bin) into work RAM at
 * APP_LOAD_ADDR and run from the main menu (home.c), for features too big for the 152 KB menu
 * image. An app is called with the menu's services, this table; the firmware also leaves its
 * address at 0x02000F40 (the function table's last slot). An app ends with app_exit(): the menu
 * starts again (its .data restored, as after a game) and opens the main menu.
 *
 * While an app runs it owns the screen (VDP1 stopped, the menu's VDP2 setup as it was: NBG0
 * the 8-bit text bitmap at VRAM 0, palette entries 0-15 the theme), the MCU (no request
 * outstanding), cartridge SDRAM 0x22100000-0x221E0000 and 0x22400000-0x22800000, and work RAM
 * from its end to 0x060F0000. Built from Firm_Apps/ (see Firm_Apps/README.md). Add new entries at
 * the end and raise APP_API_VERSION; never reorder.
 */

#ifndef _APP_API_H_
#define _APP_API_H_

#define APP_API_VERSION  5             // 5 (2026-10-27): tex_draw_string(); 4 open_game(); 3 the video snaps, for the Achievements app's panel
#define APP_LOAD_ADDR    0x06004000
#define APP_API_SLOT     (*(volatile u32*)0x02000F40)

typedef struct {
	u32  version;                      // APP_API_VERSION
	u32  hz;                           // get_timer() ticks per second
	int  (*read_file)(char *name, int offset, int size, void *buf);
	void (*read_file_start)(char *name, u32 offset, u32 size, u32 addr);
	int  (*read_file_poll)(void);
	u32  (*conio_getc)(void);
	u32  (*get_timer)(void);
	int  (*menu_draw_string)(int x, int y, int color, char *str, int lb, int rb);
	int  (*text_width)(char *str);
	void (*put_box)(int x1, int y1, int x2, int y2, int c);
	void (*put_rect)(int x1, int y1, int x2, int y2, int c);
	void (*put_hline)(int y, int x1, int x2, int c);
	u32  (*theme_rgb)(int col);
	void (*theme_backdrop)(void);
	void (*theme_tick)(void);
	void (*screen_fade)(int out);
	void (*sfx_play)(int id);
	void (*controls_popup)(char *help, void (*idle)(void));
	int  (*choice_popup)(char *title, char **items, int n, int cur, void (*idle)(void));
	void (*toast_show)(char *msg, int ms);
	int  (*toast_tick)(void);
	void (*toast_off)(void);
	int  (*snprintf)(char *buf, int size, char *fmt, ...);
	void (*app_exit)(void);            // back to the main menu; doesn't return
	void (*sfx_init)(void);            // the sound effects made again (sound RAM 0x58000-0x80000)
	// v2: write_file (offset -1: create or truncate; the buffer in cartridge SDRAM or work RAM,
	// as read_file's); VDP1 as the menu's screens use it (vdp1.c, devdocs/menu/shared-services.md):
	// car_vdp1_on() sets VDP1 up drawing an empty list every frame, carousel_reset() stops it;
	// a list is built with vdp1_quad() while vdp1_list_free(), handed over with vdp1_list_end();
	// textures go in with vdp1_upload() (vdp1_pump() each tick; vdp1_flush() waits).
	// frame_new(): a new frame since the last call. mcu_finish(): a read left going finished.
	int  (*write_file)(char *name, int offset, int size, void *buf);
	void (*car_vdp1_on)(void);
	void (*carousel_reset)(void);
	int  (*vdp1_list_free)(void);
	void (*vdp1_quad)(int n, int ctrl, int pmod, int colr, int srca, int size, int grda, int *v);
	void (*vdp1_list_end)(int n);
	void (*vdp1_upload)(u32 dst, void *src, int n);
	int  (*vdp1_pump)(void);
	void (*vdp1_flush)(void);
	int  (*frame_new)(void);
	void (*mcu_finish)(void);
	// v3: the video snaps (snapvid.c), as the grid's panel plays them. video_to_sprite(vram)
	// sends frames to VDP1 VRAM at vram (two 160x120 8-bit frames, VBOX_BYTES apart, their palette
	// at CRAM 256: sprite colour bank 0x100); video_select(game) starts a game's clip after a
	// dwell (-1 stops it; the menu's game index: list_find_group() gives it for a group name, the
	// folder cut at " (Disc "); video_tick(mcu_free) every loop, mcu_free while the app has no
	// read of its own going; the app's reads wait for !video_busy() (one MCU request at a time);
	// video_frame() the newest frame's address for a quad, 0 none; video_hide() then three frames
	// then video_select(-1) to stop cleanly (grid.c's video_off()).
	int  (*list_find_group)(char *group);
	void (*video_select)(int game);
	void (*video_tick)(int mcu_free);
	int  (*video_busy)(void);
	u32  (*video_frame)(int *w, int *h);
	void (*video_to_sprite)(u32 vram);
	void (*video_hide)(void);
	void (*video_wait)(int ms);
	// v4: open_game(index): the game screens opened on this game's case (index from
	// list_find_group()): the menu starts again as after a game, the grid comes up on the game
	// with its box out; the app is left (devdocs/14). Doesn't return: the app's reads must be
	// finished first (video_select(-1) drained, mcu_finish()).
	void (*open_game)(int index);
	// v5: tex_draw_string(): text in the menu's font drawn into an RGB555 texture (tw x th
	// pixels) in `color`, the glyphs' pixels only; returns the width drawn. Text made into VDP1
	// sprites moves with them (the profiles app's names under its tiles, 2026-10-27).
	int  (*tex_draw_string)(volatile u16 *tex, int tw, int th, int x, int y, u16 color, char *str);
}APP_API;

#endif

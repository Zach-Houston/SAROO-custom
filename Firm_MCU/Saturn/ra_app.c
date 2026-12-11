/*
 * Achievements (SAROO-custom, devdocs/12-achievements.md): the App's side. The work is in a
 * program of its own, /SAROO/mcura.bin (Firm_MCU/RA, ra.h), loaded into D2 SRAM2 whenever a
 * game loads (SSCMD_LOADDISC) and given the services below; main_task's loop (video.c) runs its
 * work() while a game runs, and SSCMD_STARTUP forgets it. It mixes its unlock jingle into the
 * CD-audio ring through audio_mix_hook (cdda_i2s.c).
 */

#include "main.h"
#include "ff.h"
#include "cdc.h"
#include "../RA/ra.h"

extern int (*audio_mix_hook)(u8 *data);     // cdda_i2s.c
int  audio_queued(void);
void fs_lock(void);
void fs_unlock(void);

static volatile int ra_ok;                   // the program is loaded, a set is watched
static volatile int ra_run;                  // main_task may call its work()
static volatile int ra_in;                   // ... and is in it
#define RA ((const RA_HEAD*)RA_ADDR)


static void ra_delay(unsigned int ms)
{
	osDelay(ms);
}

static unsigned int ra_ticks(void)
{
	return osKernelGetTickCount();
}

// disk_task is feeding a CD-audio track of the game
static int cd_audio_playing(void)
{
	return cdb.play_type!=0 && cdb.play_type!=PLAYTYPE_FILE && cdb.play_track && cdb.play_track->mode==3;
}

static const RA_API ra_api = {
	f_open, f_close, f_read, f_write, f_lseek, fs_lock, fs_unlock, ra_delay, ra_ticks,
	fill_audio_buffer, audio_queued, cd_audio_playing, led_event, printk, &audio_mix_hook,
};


// main_task stops calling work() and leaves it (at most half a second).
static void ra_halt(void)
{
	int t;

	ra_run = 0;
	for(t=0; t<500 && ra_in; t++)
		osDelay(1);
}


static int ra_load_file(void)
{
	FIL fp;
	u32 rv = 0;

	if(f_open(&fp, "/SAROO/mcura.bin", FA_READ))
		return -1;
	if(f_size(&fp) <= RA_FILE_MAX)
		f_read(&fp, (void*)RA_ADDR, f_size(&fp), &rv);
	f_close(&fp);
	if(rv<sizeof(RA_HEAD) || RA->magic!=RA_MAGIC || RA->version!=RA_VERSION)
		return -2;
	if(!(SCB->CCR & SCB_CCR_IC_Msk))        // it runs from D2 SRAM (as the video player, video.c)
		SCB_EnableICache();
	SCB_InvalidateICache();
	RA->init(&ra_api);
	return 0;
}


// SSCMD_LOADDISC, a disc loaded: the program, and the game's set if it has one. Without one
// the hook's watch list is cleared, so the Saturn installs nothing.
void ra_game_loaded(void)
{
	int r;

	ra_halt();
	*(volatile u32*)RA_WATCH_MCU = 0;
	*(volatile u32*)(RA_STAT_MCU+0x60) = 0;              // the hook's word: not reached yet
	if(ra_in){                                           // work() hasn't come back: nothing is
		*(volatile u32*)(RA_STAT_MCU+0x64) = (u32)-3;    // loaded over it
		return;
	}
	ra_ok = 0;
	audio_mix_hook = NULL;
	r = ra_load_file();
	*(volatile u32*)(RA_STAT_MCU+0x64) = (u32)r;
	if(r)
		return;
	if(RA->load()==0){
		ra_ok = 1;
		ra_run = 1;
	}else{
		RA->stop();
	}
}


// SSCMD_STARTUP: the game is over.
void ra_reset(void)
{
	ra_halt();
	if(ra_ok)
		RA->stop();
	ra_ok = 0;
	audio_mix_hook = NULL;
	*(volatile u32*)RA_WATCH_MCU = 0;
}


// main_task's loop (video.c): 1 when it has more to do at once.
int ra_tick(void)
{
	int busy = 0;

	if(ra_ok && ra_run){
		ra_in = 1;
		busy = (ra_run)? RA->work() : 0;
		ra_in = 0;
	}
	return busy;
}

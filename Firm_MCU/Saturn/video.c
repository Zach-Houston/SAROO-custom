/*
 * Video decoded by the MCU (SAROO-custom, devdocs/10 phase 3): the App's side. The player itself
 * is a program of its own (Firm_MCU/Video, ov.h; /SAROO/mcuvideo.bin): the App had no room left.
 * It's loaded into AXI SRAM whenever the video app lists or opens videos (a game may have used
 * that RAM since), given the services in the table below, and run by main_task (video_main())
 * while a video plays. SSCMD_VIDEO comes here from sirq_task (saturn_main.c).
 */

#include "main.h"
#include "ff.h"
#include "cdc.h"
#include "../Video/ov.h"

extern volatile int audio_hold, audio_low;
int  audio_queued(void);
void audio_pause(int on);
void audio_flush(void);
int  fill_audio_buffer(u8 *data);

static u8 v_lut[32768];                       // vq's table: DTCM (zero wait states)
static volatile int ov_ok;                    // the program is loaded and checked
static volatile int ov_run;                   // main_task may call its work()
static volatile int ov_in;                    // ... and is in it
#define OV ((const OV_HEAD*)OV_ADDR)


static void ov_delay(unsigned int ms)
{
	osDelay(ms);
}


static const OV_API ov_api = {
	f_open, f_close, f_read, f_lseek, f_opendir, f_closedir, f_readdir,
	fs_lock, fs_unlock, ov_delay, cd_play_stop,
	fill_audio_buffer, audio_queued, audio_pause, audio_flush,
	&audio_hold, &audio_low, &ov_run, v_lut, 0,
};
static OV_API ov_api_rw;                      // (with the core clock, set at the start)


// main_task stops calling work() and leaves it (at most half a second).
static void ov_halt(void)
{
	int t;

	ov_run = 0;
	for(t=0; t<500 && ov_in; t++)
		osDelay(1);
}


static int ov_load(void)
{
	FIL fp;
	u32 rv = 0;

	ov_ok = 0;
	if(f_open(&fp, "/SAROO/mcuvideo.bin", FA_READ))
		return -1;
	if(f_size(&fp) <= OV_MAX)
		f_read(&fp, (void*)OV_ADDR, f_size(&fp), &rv);
	f_close(&fp);
	if(rv<sizeof(OV_HEAD) || OV->magic!=OV_MAGIC || OV->version!=OV_VERSION)
		return -2;
	// It runs from AXI SRAM: without the instruction cache (off in upstream: the App runs from
	// ITCM, which it doesn't touch) every fetch waits on the SRAM, and the player fell behind:
	// Rdy 1, the sound's ring dry 80 times (2026-10-25). The cache is cleared after each load.
	if(!(SCB->CCR & SCB_CCR_IC_Msk))
		SCB_EnableICache();
	SCB_InvalidateICache();
	ov_api_rw = ov_api;
	ov_api_rw.core_hz = SystemCoreClock;
	OV->init(&ov_api_rw);
	ov_ok = 1;
	return 0;
}


// The menu starting, or a game loading: the player's RAM is the CD emulation's again. Forget the
// program (it's reloaded when next wanted: called into after a game, its RAM held CD data and the
// MCU crashed: a black screen) and stop it (a reset mid-video left it writing frames into SDRAM);
// the sound ring starts by itself again, as games expect.
void video_reset(void)
{
	ov_halt();
	ov_ok = 0;
	audio_hold = 0;
}


// main_task's loop (main.c).
void video_main(void)
{
	int ra_tick(void);                        // the achievements module's turn (ra_app.c)

	while(1){
		int busy = 0;
		if(ov_ok && ov_run){
			ov_in = 1;
			busy = (ov_run)? OV->work() : 0;
			ov_in = 0;
		}
		busy |= ra_tick();
		if(busy)
			continue;
		osDelay(2);
	}
}


// SSCMD_VIDEO (from sirq_task): SS_ARG the operation. Its result; -9 no player program
// (/SAROO/mcuvideo.bin missing, or not this App's version).
int video_cmd(int op)
{
	int r;

	if(op!=VOP_PAUSE && op!=VOP_RESUME)
		ov_halt();
	if(op==VOP_LIST || op==VOP_INFO || op==VOP_OPEN){
		if(ov_ok)
			OV->cmd(VOP_STOP);                // (closes what was open: its RAM is reloaded)
		if(ov_load())
			return -9;
	}
	if(!ov_ok)
		return -9;
	r = OV->cmd(op);
	if((op==VOP_PLAY || op==VOP_SEEK) && r==0)
		ov_run = 1;
	return r;
}

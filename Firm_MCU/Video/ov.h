/*
 * The MCU's video player as a program of its own (SAROO-custom, devdocs/10 phase 3): the App
 * (64 KB of ITCM) had no room left, so Firm_MCU/Video/video.c and tools/vidquant/vq.c are built
 * apart (Firm_MCU/build_video.sh, the same compiler and options) into /SAROO/mcuvideo.bin, which
 * the App (Saturn/video.c) loads into AXI SRAM at OV_ADDR whenever the video app lists or opens
 * videos (a game may have used that RAM since) and calls through the header at its start. It
 * reaches the App's services through the table OV_API. Both include this file: OV_VERSION
 * changes whenever either side changes.
 */

#ifndef OV_H
#define OV_H

#include "ff.h"

#define OV_ADDR      0x24078800      // AXI SRAM, up to the CD emulation's info_buf
#define OV_MAX       0x4580          // ... code, data and zeroed data together
#define OV_MAGIC     0x564f5653      // "SVOV"
#define OV_VERSION   1

typedef struct {
	FRESULT (*f_open)(FIL *fp, const TCHAR *path, BYTE mode);
	FRESULT (*f_close)(FIL *fp);
	FRESULT (*f_read)(FIL *fp, void *buff, UINT btr, UINT *br);
	FRESULT (*f_lseek)(FIL *fp, FSIZE_t ofs);
	FRESULT (*f_opendir)(DIR *dp, const TCHAR *path);
	FRESULT (*f_closedir)(DIR *dp);
	FRESULT (*f_readdir)(DIR *dp, FILINFO *fno);
	void (*fs_lock)(void);
	void (*fs_unlock)(void);
	void (*delay)(unsigned int ms);
	void (*cd_play_stop)(void);
	int  (*fill_audio_buffer)(unsigned char *data);
	int  (*audio_queued)(void);
	void (*audio_pause)(int on);
	void (*audio_flush)(void);
	volatile int *audio_hold;        // 1: the ring doesn't start playing by itself
	volatile int *audio_low;         // times the ring was down to its last sector
	volatile int *run;               // the App: the worker may go on (0: stop now)
	unsigned char *lut;              // 32 KB for vq's table (DTCM)
	unsigned int core_hz;
}OV_API;

typedef struct {
	unsigned int magic, version;
	int  (*init)(const OV_API *api); // once after loading: its zeroed data cleared, the table kept
	int  (*cmd)(int op);             // SSCMD_VIDEO (the worker stopped first, by the App)
	int  (*work)(void);              // a turn of the worker's loop; 0: nothing to do (the App waits)
}OV_HEAD;

#endif

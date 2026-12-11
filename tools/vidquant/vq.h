/*
 * vq: a palette of 255 colours per video frame, and the frame mapped to it, for video decoded by
 * the MCU (devdocs/10 phase 3). Plain C with integers only: the same file builds for a PC (to
 * compare looks, tools/vidquant/vq_test.c) and for the MCU.
 *
 * The first version's look (videotool, every frame a key frame): 247 colours by median cut and 8
 * greys from black to white (subtitles), every colour mapped to its nearest through a 32x32x32
 * table, a fixed 4x4 ordered dither of about half a 5-bit step. The nearest search for the whole
 * table (32768 x 255) is far too slow for the MCU, so here the table is painted from the median
 * cut's boxes (they tile the colour cube), and only the colours the frame has look further: at
 * the greys, and (VQ_NEAR) at the other palette colours.
 */

#ifndef VQ_H
#define VQ_H

typedef unsigned char  vq_u8;
typedef unsigned short vq_u16;
typedef unsigned int   vq_u32;

#define VQ_GREYS      8               // palette entries 1..8; 0 unused (NBG1's transparent colour)
#define VQ_BOXES      247             // 9..255

// options
#define VQ_DITHER     1               // the 4x4 ordered dither
#define VQ_NEAR       2               // the frame's colours: the nearest of all 255 (slow)
#define VQ_GREY       4               // the frame's colours: their box's colour or a grey
#define VQ_SCORE_VOL  8               // split the box with the most pixels x its longest side
                                      // (else the most pixels, as PIL's median cut)
#define VQ_RGB24      16              // the input is 8-bit R, G, B bytes (DMA2D's RGB888 with red
                                      // and blue swapped), not RGB565: the dither needs the bits
                                      // under the 5 the table uses
#define VQ_HALF       32              // count every other pixel for the palette (a checkerboard;
                                      // VQ_RGB24 only): half the first pass

#define VQ_LIST       8192            // the frame's colours a list holds (Lain: 241..1565); more
                                      // are left out of the cut, and mapped by the tiling

typedef struct {
	vq_u8  lo[3], hi[3];              // the box's part of the colour cube (5-bit r, g, b), inclusive
	vq_u8  tlo[3], thi[3];            // ... where its colours are
	vq_u16 s, e;                      // ... their list entries, s..e-1
	vq_u32 n;                         // its pixels
}VQ_BOX;

typedef struct {
	vq_u16 hist[32768];               // pixels per 5-bit colour (saturating)
	vq_u32 list[VQ_LIST];             // the frame's colours: colour<<16 | pixels
	vq_u8  *lut;                      // 32768: 5-bit colour to palette entry (the MCU: in DTCM,
	                                  // read once a pixel; uncached SRAM made vq 26 ms a frame)
	VQ_BOX box[VQ_BOXES];
	int    nbox, nlist;
	int    full;                      // the list overflowed: clear all of hist next time
}VQ_WORK;

// Once, before the first frame: the counters cleared (each frame clears only its own after),
// and the table's place.
void vq_init(VQ_WORK *wk, vq_u8 *lut);

// in: w x h pixels, RGB565 (native byte order) or with VQ_RGB24 3 bytes R, G, B; w a multiple
// of 4, in and out word-aligned. out: w x h palette entries (1..255). pal: 256 entries
// 0x00BBGGRR (VDP2 colour RAM's 24-bit format; entry 0 is 0). On a PC (2026-10-25, Lain
// episode 1) VQ_RGB24|VQ_SCORE_VOL|VQ_GREY|VQ_DITHER (29) matched the first version's look;
// RGB565 in banded (the dither needs the bits under 5).
void vq_frame(const void *in, int w, int h, vq_u8 *out, vq_u32 *pal, VQ_WORK *wk, int opt);

#endif

/*
 * vq on a PC: vq_test OPT OUTDIR frame.rgb...  Each frame is 320x240 RGB24 (as ffmpeg decodes
 * the AVI's JPEG); it's cut to RGB565 as DMA2D would give it (unless OPT has VQ_RGB24), run
 * through vq_frame() with the options OPT (vq.h), and written back as RGB24 (OUTDIR/<name>, the
 * palette applied). Prints
 * the time per frame (the mean of 20), for comparing variants: the MCU's will be measured there.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "vq.h"

#define W 320
#define H 240

int main(int argc, char **argv)
{
	static unsigned char rgb[W*H*3], idx[W*H], outrgb[W*H*3];
	static vq_u16 p565[W*H];
	static vq_u32 pal[256];
	static VQ_WORK wk;
	static vq_u8 lut[32768];
	vq_init(&wk, lut);
	int opt, f, i, rep;

	if(argc<4){
		fprintf(stderr, "vq_test OPT OUTDIR frame.rgb...\n");
		return 1;
	}
	opt = atoi(argv[1]);
	for(f=3; f<argc; f++){
		FILE *fp = fopen(argv[f], "rb");
		if(!fp || fread(rgb, 1, sizeof(rgb), fp)!=sizeof(rgb)){
			fprintf(stderr, "%s: can't read\n", argv[f]);
			return 1;
		}
		fclose(fp);
		for(i=0; i<W*H; i++)
			p565[i] = ((rgb[i*3]>>3)<<11) | ((rgb[i*3+1]>>2)<<5) | (rgb[i*3+2]>>3);

		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		for(rep=0; rep<20; rep++)
			vq_frame((opt&VQ_RGB24)? (void*)rgb : (void*)p565, W, H, idx, pal, &wk, opt);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		double ms = ((t1.tv_sec-t0.tv_sec)*1e3 + (t1.tv_nsec-t0.tv_nsec)/1e6)/20;

		for(i=0; i<W*H; i++){
			vq_u32 c = pal[idx[i]];
			outrgb[i*3] = c&0xff;
			outrgb[i*3+1] = (c>>8)&0xff;
			outrgb[i*3+2] = (c>>16)&0xff;
		}
		const char *name = strrchr(argv[f], '/');
		name = (name)? name+1 : argv[f];
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", argv[2], name);
		fp = fopen(path, "wb");
		fwrite(outrgb, 1, sizeof(outrgb), fp);
		fclose(fp);
		printf("%s: %d boxes, %.3f ms\n", name, wk.nbox, ms);
	}
	return 0;
}

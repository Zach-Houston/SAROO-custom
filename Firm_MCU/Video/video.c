/*
 * Video decoded by the MCU (SAROO-custom, devdocs/10 phase 3): AVI files with motion-JPEG frames
 * and IMA ADPCM (or PCM) sound, made by tools/videotool --avi, in /SAROO/video, for the Saturn's
 * video app. A program of its own (ov.h), loaded by the App into AXI SRAM.
 *
 * The app sends SSCMD_VIDEO with an operation (VOP_*, cdc.h): list the AVIs, read one's header
 * (its size, rate, length), open it (and its index, for seeking), play, pause, seek, stop. While
 * it plays, the App's main_task calls work(): it reads the AVI's chunks in turn; a sound chunk is
 * decoded into the CD-audio ring (cdda_i2s.c) a CD sector at a time, a video chunk decoded by
 * the JPEG codec, turned into RGB888 by DMA2D, made 8-bit with a palette of its own
 * (tools/vidquant/vq.c) and left in the next of VID_SLOTS slots in SDRAM. The Saturn shows the
 * frame that's due by what the sound has played (VSH_AUDIO), and frees the slots it's done
 * with (VSH_USED).
 *
 * Memory, while the video app runs (no disc, no GIF): AXI SRAM's CD block buffers (the menu's
 * scratch, as for the GIF decoder) for what the codec and DMA2D read and write
 * and vq's counters; this program after them, to info_buf (OV_ADDR); D2 SRAM2/3 (unused) for the
 * JPEG and a sound chunk (the SD driver copies them there through its own buffer); vq's table in
 * the App's DTCM; the slots, the shared block and the frame table in the app's SDRAM (devdocs/02).
 * Shared words are big-endian (the Saturn's order): written with __REV.
 */

#include "main.h"
#include "ff.h"
#include "cdc.h"
#include "ov.h"
#include "../../tools/vidquant/vq.h"

#define V_YCC_A    0x2400A000                 // the codec's output, 4:2:0 112.5 KB, to 0x24026200
#define V_YCC_MAX  0x1D000
#define V_RGB_A    0x24027000                 // 320x240 RGB888, 0x38400 bytes, to 0x2405F400
#define V_VQW_A    0x2405F400                 // vq's counters and list, ~0x19360, to 0x24078760
#define V_JPEG_A   V_RGB_A                    // a frame's JPEG, up to 48 KB: where its RGB888 goes
#define V_JPEG_MAX 0xC000                     // ... (DMA2D writes that once the codec is done with
                                              // it), so the SD card's DMA reads it there directly
                                              // (into D2 SRAM, through the driver's own buffer 4
                                              // KB at a time: too slow for big frames, 2026-10-25)
#define V_IDX_A    0x30020000                 // the index while it's read, 48 KB (D2 SRAM2)
#define V_AUD_A    0x3002C000                 // the header list while opening; a sound chunk, 16 KB
#define V_AUD_MAX  0x4000
#define V_FTAB     0x61500000                 // per frame: its chunk's file offset, the sound's
#define V_FTAB_MAX 0x60000                    // ... samples before it (8 bytes; SDRAM, to 0x61800000)
#define V_YCC      ((u32*)V_YCC_A)
#define V_RGB      ((u8*)V_RGB_A)
#define V_VQW      ((VQ_WORK*)V_VQW_A)
#define V_JPEG     ((u8*)V_JPEG_A)
#define V_IDX      ((u8*)V_IDX_A)
#define V_AUD      ((u8*)V_AUD_A)

// (the build stops if these overlap or overrun)
_Static_assert(V_YCC_A + V_YCC_MAX <= V_RGB_A, "V_YCC");
_Static_assert(V_RGB_A + 320*240*3 <= V_VQW_A, "V_RGB");
_Static_assert(V_VQW_A + sizeof(VQ_WORK) <= OV_ADDR, "V_VQW");
_Static_assert(V_JPEG_MAX <= 320*240*3, "V_JPEG");
_Static_assert(V_IDX_A + V_JPEG_MAX <= V_AUD_A, "V_IDX");
_Static_assert(V_AUD_A + V_AUD_MAX <= 0x30048000, "V_AUD");             // D2 SRAM3's end

#define V_SH(off)  (*(volatile u32*)(VID_SHARED_MCU+(off)))
#define V_PUT(off, v)  (V_SH(off) = __REV((u32)(v)))
#define V_GET(off)     __REV(V_SH(off))

static const OV_API *A;

static FIL v_fp;
static FIL a_fp;                              // the same file again, for the sound alone
static int a_open;                            // a_fp is open
static u32 a_pos;                             // ... its next chunk
static FILINFO v_info;
static int v_open;                            // v_fp is open
static int v_pause;                           // paused (the sound stopped too)
static int v_still;                           // a seek while paused: one frame, then paused again
static u32 v_movi, v_movi_end, v_pos;         // the movi list's data, the next chunk
static u32 v_idx1, v_idx1_size;               // the index (idx1), if there is one
static int v_stream;                          // the video stream's number ("00dc")
static int v_w, v_h, v_frames;                // v_frames: in the frame table (0: no seeking)
static u32 v_fnum, v_fden;                    // frames a second = v_fnum/v_fden

// The sound: IMA ADPCM (as ffmpeg's adpcm_ima_wav) or 16-bit PCM, 44.1 kHz, mono or stereo,
// into the CD-audio ring a CD sector (588 stereo samples) at a time. What the ring has played is
// the clock (VSH_AUDIO). It starts only once A_PREFILL sectors are in, and again so after the
// ring ran dry: with the ring down to its last sector or two, the DMA plays a sector not yet
// written (cdda_i2s.c sets the next one up a sector ahead): crackles.
#define A_PREFILL  12                         // 160 ms
static int a_stream;                          // the sound stream's number ("01wb"), -1 none
static int a_fmt, a_ch, a_align;              // 0x11 IMA ADPCM or 1 PCM; channels; block bytes
static short a_pcm[588*2] __attribute__((aligned(4)));   // the sector being filled
static int a_fill;                            // ... its samples
static u32 a_sent;                            // sectors given to the ring since the start/a seek
static u32 a_base;                            // samples before the first one (a seek)
static int a_min;                             // the fewest sectors the ring had


/******************************************************************************/
// The AVI


static u32 rd32(u8 *p)
{
	return p[0] | (p[1]<<8) | (p[2]<<16) | (p[3]<<24);
}


// A sound chunk's samples (per channel).
static u32 a_samples(u32 size)
{
	if(a_fmt==1)
		return size/(2*a_ch);
	return (size/a_align) * ((a_align-4*a_ch)*2/a_ch + 1);
}


// The hdrl list: the first video stream's size, rate and length into the shared block, and the
// first sound stream this can play. 0, or <0 not one this plays.
static int avi_hdrl(u8 *p, int len)
{
	int i = 0, strl = -1, found = 0, aud = -1;

	while(i+8<=len){
		u32 id = rd32(p+i), size = rd32(p+i+4);
		if(id==0x5453494c){                       // "LIST": strl lists are walked into
			if(i+12<=len && rd32(p+i+8)==0x6c727473)
				strl += 1;
			i += 12;
			continue;
		}
		if(id==0x68727473 && a_stream<0 && aud<0 && size>=4 && rd32(p+i+8)==0x73647561)   // "auds"
			aud = strl;
		if(id==0x66727473 && aud>=0 && aud==strl && size>=16 && i+8+16<=len){   // its "strf"
			u8 *w = p+i+8;                        // WAVEFORMATEX
			int tag = w[0] | (w[1]<<8), bits = w[14] | (w[15]<<8);
			a_ch = w[2];
			a_align = w[12] | (w[13]<<8);
			a_fmt = tag;
			if(rd32(w+4)==44100 && (a_ch==1 || a_ch==2) && a_align>=4*a_ch && a_align<=V_AUD_MAX &&
					((tag==0x11 && bits==4) || (tag==1 && bits==16)))
				a_stream = aud;
			aud = -1;
		}
		if(id==0x68727473 && !found && size>=36 && i+8+36<=len){    // "strh"
			u8 *s = p+i+8;
			if(rd32(s)==0x73646976){              // "vids"
				u32 h = rd32(s+4);
				if(h!=0x47504a4d && h!=0x67706a6d)    // "MJPG", "mjpg"
					return -2;
				v_fden = rd32(s+20);                  // dwScale
				v_fnum = rd32(s+24);                  // dwRate
				V_PUT(VSH_FPS_DEN, v_fden);
				V_PUT(VSH_FPS_NUM, v_fnum);
				V_PUT(VSH_FRAMES, rd32(s+32));        // dwLength
				v_stream = strl;
				found = 1;
			}
		}
		if(id==0x66727473 && found==1 && strl==v_stream && size>=12 && i+8+12<=len){   // "strf"
			v_w = rd32(p+i+8+4);                  // BITMAPINFOHEADER biWidth, biHeight
			v_h = rd32(p+i+8+8);
			found = 2;
		}
		i += 8 + size + (size&1);
	}
	if(found<2)
		return -2;
	if(v_w<16 || v_w>320 || (v_w&15) || v_h<16 || v_h>240 || (v_h&15))
		return -3;
	V_PUT(VSH_W, v_w);
	V_PUT(VSH_H, v_h);
	return 0;
}


// The file's header, the movi list, and the index after it (idx1).
static int avi_open(char *name)
{
	u8 b[12];
	u32 rv, pos, end;

	if(A->f_open(&v_fp, name, FA_READ))
		return -1;
	v_open = 1;
	if(A->f_read(&v_fp, b, 12, &rv) || rv<12 || rd32(b)!=0x46464952 || rd32(b+8)!=0x20495641)   // RIFF, AVI
		return -2;
	end = 8 + rd32(b+4);
	if(end>f_size(&v_fp))
		end = f_size(&v_fp);
	pos = 12;
	v_movi = v_idx1 = 0;
	while(pos+8<=end){
		A->f_lseek(&v_fp, pos);
		if(A->f_read(&v_fp, b, 12, &rv) || rv<8)
			break;
		u32 id = rd32(b), size = rd32(b+4);
		if(id==0x5453494c && rd32(b+8)==0x6c726468){          // LIST hdrl
			if(size>V_AUD_MAX)
				return -2;
			A->f_read(&v_fp, V_AUD, size-4, &rv);
			int r = avi_hdrl(V_AUD, rv);
			if(r<0)
				return r;
		}else if(id==0x5453494c && rd32(b+8)==0x69766f6d){    // LIST movi
			v_movi = pos+12;
			v_movi_end = pos+8+size;
		}else if(id==0x31786469){                             // idx1
			v_idx1 = pos+8;
			v_idx1_size = size;
		}
		pos += 8 + size + (size&1);
	}
	if(v_movi==0 || v_w==0)
		return -2;
	return 0;
}


// The frame table from the index: each video chunk's file offset, and the samples of the sound
// chunks before it (seeking starts reading there, with the clock at that). v_frames 0 without.
static void avi_index(void)
{
	u32 rv, i, n = 0, smp = 0, base = 0, first = 1;
	volatile u32 *t = (volatile u32*)V_FTAB;

	v_frames = 0;
	if(v_idx1==0)
		return;
	A->f_lseek(&v_fp, v_idx1);
	for(i=0; i<v_idx1_size; i+=rv){
		u32 want = v_idx1_size-i;
		if(want>V_JPEG_MAX)
			want = V_JPEG_MAX;
		if(A->f_read(&v_fp, V_IDX, want, &rv) || rv<16)
			return;
		rv &= ~15;
		u8 *e;
		for(e=V_IDX; e<V_IDX+rv; e+=16){
			u32 id = rd32(e), off = rd32(e+8), size = rd32(e+12);
			int sn = ((id&0xff)-'0')*10 + (((id>>8)&0xff)-'0');
			if(first){
				// offsets from the movi list's "movi" (most files), or from the file's start
				base = (off < v_movi-4)? v_movi-4 : 0;
				first = 0;
			}
			if(sn==v_stream && ((id>>16)==0x6364 || (id>>16)==0x6264)){
				if(n*8+8 > V_FTAB_MAX)
					break;
				t[n*2] = base + off;
				t[n*2+1] = smp;
				n += 1;
			}else if(sn==a_stream && (id>>16)==0x6277){
				smp += a_samples(size);
			}
		}
	}
	v_frames = n;
}


// The next video chunk into V_JPEG (the sound chunks before it into the ring): its size; 0 the
// end; VF_REPEAT an empty one (the frame before stays: AVI's way of repeating a frame at a
// constant rate); <0 an error.
#define VF_REPEAT  (-100)
static void audio_chunk(u8 *b, int len);
static int avi_next(void)
{
	u8 b[12];
	u32 rv;

	while(v_pos+8<=v_movi_end){
		A->f_lseek(&v_fp, v_pos);
		if(A->f_read(&v_fp, b, 8, &rv) || rv<8)
			return -1;
		u32 id = rd32(b), size = rd32(b+4), at = v_pos+8;          // at: the data's file offset
		if(id==0x5453494c){                       // LIST rec: into it
			v_pos += 12;
			continue;
		}
		v_pos += 8 + size + (size&1);
		int dc = ((id>>16)==0x6364 || (id>>16)==0x6264);          // "..dc", "..db"
		int sn = ((id&0xff)-'0')*10 + (((id>>8)&0xff)-'0');
		if(sn==a_stream && (id>>16)==0x6277 && size<=V_AUD_MAX && !a_open){    // "..wb"
			if(A->f_read(&v_fp, V_AUD, size, &rv)==FR_OK)
				audio_chunk(V_AUD, rv);
			continue;
		}
		if(!dc || sn!=v_stream)
			continue;                              // JUNK, an index, another stream
		if(size==0)
			return VF_REPEAT;
		if(size>V_JPEG_MAX)
			return -2;
		// Into AXI SRAM the SD card's DMA writes the whole sectors directly, and it can only
		// write to word addresses: read where the file offset's low bits match (FatFS copies the
		// partial sector before them itself), then move it down (a chunk is often 2 bytes off a
		// word: read to V_JPEG itself, the frames came out shifted, flickering colours)
		u8 *d = V_JPEG + (at&3);
		if(A->f_read(&v_fp, d, size, &rv) || rv<size)
			return -1;
		if(d!=V_JPEG)
			memmove(V_JPEG, d, size);
		return size;
	}
	return 0;
}


/******************************************************************************/
// The sound


static const u16 a_step[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
	73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
	449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
	9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
static const signed char a_idx[8] = {-1, -1, -1, -1, 2, 4, 6, 8};


// The ring starts (again) once it's A_PREFILL sectors full.
static void audio_go(void)
{
	if(*A->audio_hold && A->audio_queued()>=A_PREFILL){
		*A->audio_hold = 0;
		A->audio_pause(0);
	}
}


// A stereo sample into the sector; a full sector into the ring (waiting while it's full: it
// plays on, unless paused).
static void pcm_put(int l, int r)
{
	a_pcm[a_fill*2] = l;
	a_pcm[a_fill*2+1] = r;
	if(++a_fill<588)
		return;
	a_fill = 0;
	while(A->fill_audio_buffer((u8*)a_pcm)<0){
		if(!*A->run)
			return;
		A->delay(1);
	}
	a_sent += 1;
	audio_go();
}


static int adpcm_nib(int n, int *pred, int *idx)
{
	int step = a_step[*idx], d = step>>3, p, i;

	if(n&1) d += step>>2;
	if(n&2) d += step>>1;
	if(n&4) d += step;
	p = (n&8)? *pred-d : *pred+d;
	*pred = (p>32767)? 32767 : (p<-32768)? -32768 : p;
	i = *idx + a_idx[n&7];
	*idx = (i<0)? 0 : (i>88)? 88 : i;
	return *pred;
}


// A sound chunk: PCM as it is; IMA ADPCM in blocks of a_align bytes (per channel a 4-byte header:
// the first sample, the step index; then 4 bytes, 8 samples, of each channel in turn). Checked:
// the same samples as ffmpeg's decoder (devdocs/10).
static void audio_chunk(u8 *b, int len)
{
	int i, c, j, k;

	if(a_fmt==1){
		for(i=0; i+2*a_ch<=len; i+=2*a_ch)
			pcm_put((short)(b[i] | (b[i+1]<<8)), (short)(b[i+2*a_ch-2] | (b[i+2*a_ch-1]<<8)));
		return;
	}
	for(; len>=a_align; len-=a_align, b+=a_align){
		int pred[2], idx[2];
		short out[2][8];
		u8 *q = b + 4*a_ch;
		for(c=0; c<a_ch; c++){
			pred[c] = (short)(b[c*4] | (b[c*4+1]<<8));
			idx[c] = (b[c*4+2]>88)? 88 : b[c*4+2];
		}
		pcm_put(pred[0], pred[a_ch-1]);
		for(k=(a_align-4*a_ch)/(4*a_ch); k>0; k--){
			for(c=0; c<a_ch; c++){
				for(j=0; j<4; j++){
					int v = *q++;
					out[c][j*2] = adpcm_nib(v&15, &pred[c], &idx[c]);
					out[c][j*2+1] = adpcm_nib(v>>4, &pred[c], &idx[c]);
				}
			}
			for(j=0; j<8; j++)
				pcm_put(out[0][j], out[a_ch-1][j]);
		}
	}
}


// The clock, the ring's fill, its lowest: into the shared block. A ring run dry waits for
// A_PREFILL sectors before it plays again.
static void audio_publish(void)
{
	int q = A->audio_queued(), played = (int)a_sent - q;

	if(q<a_min)
		a_min = q;
	if(q==0 && !*A->audio_hold && !v_pause){
		*A->audio_hold = 1;
		A->audio_pause(1);
	}
	V_PUT(VSH_AQ, q);
	V_PUT(VSH_AMIN, a_min);
	V_PUT(VSH_ALOW, *A->audio_low);
	V_PUT(VSH_AUDIO, a_base + ((played>0)? played*588 : 0));
}


// The sound read on its own, ahead of the picture: the ring topped up to 28 of its 32 sectors.
// Read with the picture, it was only ever as far ahead as the picture was: a heavy scene had the
// picture just in time, and the ring ran low over and over (Low 13 at 3:49 in Lain 1).
static void audio_fill(void)
{
	u8 b[8];
	u32 rv;

	while(a_open && A->audio_queued()<28 && a_pos+8<=v_movi_end){
		A->f_lseek(&a_fp, a_pos);
		if(A->f_read(&a_fp, b, 8, &rv) || rv<8){
			a_pos = v_movi_end;
			break;
		}
		u32 id = rd32(b), size = rd32(b+4);
		if(id==0x5453494c){                       // LIST rec: into it
			a_pos += 12;
			continue;
		}
		a_pos += 8 + size + (size&1);
		int sn = ((id&0xff)-'0')*10 + (((id>>8)&0xff)-'0');
		if(sn==a_stream && (id>>16)==0x6277 && size<=V_AUD_MAX){    // "..wb"
			if(A->f_read(&a_fp, V_AUD, size, &rv)==FR_OK)
				audio_chunk(V_AUD, rv);
		}
	}
	if(a_open && a_pos+8>v_movi_end && *A->audio_hold){
		*A->audio_hold = 0;                        // (the end: what there is plays)
		A->audio_pause(0);
	}
}


static void audio_reset(void)
{
	A->audio_flush();
	*A->audio_hold = 1;
	*A->audio_low = 0;
	a_fill = 0;
	a_sent = 0;
	a_min = 32;
}


/******************************************************************************/
// A frame: the JPEG codec, DMA2D, vq


static u32 cyc(void)
{
	return DWT->CYCCNT;
}


// The subsampling from the JPEG's SOF (the codec's CONFR registers read 0 here): 2 4:2:0,
// 1 4:2:2, 0 4:4:4.
static int jpeg_css(u8 *p, int len)
{
	int i = 2;

	while(i+12<len && p[i]==0xff){
		int m = p[i+1], l = (p[i+2]<<8) | p[i+3];
		if(m==0xc0 || m==0xc1){
			int f = p[i+11];
			return (f==0x22)? 2 : (f==0x21)? 1 : 0;
		}
		i += 2+l;
	}
	return 2;
}


// The JPEG codec, the CPU feeding and draining its FIFOs (the header flag looked at only when
// they give nothing to do: handled first, the codec stopped; devdocs/10). Output bytes, or <0.
static int jpeg_decode(int len)
{
	u32 *in = (u32*)V_JPEG, *out = V_YCC, t0 = cyc();
	int i = 0, n = 0, words = (len+3)/4, max = V_YCC_MAX/4;

	JPEG->CONFR0 = 0;
	JPEG->CR = JPEG_CR_JCEN;
	JPEG->CONFR1 = JPEG_CONFR1_DE | JPEG_CONFR1_HDR;
	JPEG->CR = JPEG_CR_JCEN | JPEG_CR_IFF | JPEG_CR_OFF;
	JPEG->CFR = JPEG_CFR_CEOCF | JPEG_CFR_CHPDF;
	JPEG->CONFR0 = JPEG_CONFR0_START;
	while(1){
		u32 sr = JPEG->SR;
		if(i<words && (sr&JPEG_SR_IFNFF)){
			JPEG->DIR = in[i++];
			continue;
		}
		if(sr&JPEG_SR_OFNEF){
			if(n>=max)
				return -2;
			out[n++] = JPEG->DOR;
			continue;
		}
		if(sr&JPEG_SR_HPDF)
			JPEG->CFR = JPEG_CFR_CHPDF;
		if(sr&JPEG_SR_EOCF)
			break;
		if(cyc()-t0 > A->core_hz/50){
			JPEG->CONFR0 = 0;
			return -1;
		}
	}
	while((JPEG->SR&JPEG_SR_OFNEF) && n<max)
		out[n++] = JPEG->DOR;
	JPEG->CFR = JPEG_CFR_CEOCF;
	JPEG->CONFR0 = 0;
	return n*4;
}


// DMA2D: the codec's blocks to RGB888, as R, G, B bytes (red and blue swapped). 0, or -1.
static int jpeg_rgb(int css)
{
	u32 t0 = cyc();

	DMA2D->CR = 0;
	DMA2D->IFCR = 0x3f;
	DMA2D->FGMAR = (u32)V_YCC;
	DMA2D->FGOR = 0;
	DMA2D->FGPFCCR = 0x0b | (1<<16) | (css<<18) | (0xffu<<24);   // YCbCr, alpha 0xff
	DMA2D->OPFCCR = 1 | DMA2D_OPFCCR_RBS;                         // RGB888
	DMA2D->OMAR = (u32)V_RGB;
	DMA2D->OOR = 0;
	DMA2D->NLR = (v_w<<16) | v_h;
	DMA2D->CR = (1<<16) | DMA2D_CR_START;
	while(DMA2D->CR&DMA2D_CR_START){
		if(cyc()-t0 > A->core_hz/50){
			DMA2D->CR = DMA2D_CR_ABORT;
			return -1;
		}
	}
	return (DMA2D->ISR & 0x21)? -1 : 0;
}


// Frame n's JPEG (len bytes in V_JPEG) into slot n%VID_SLOTS. 0, or <0 (the slot not made).
static int frame_make(int n, int len)
{
	u32 slot = VID_SLOT_MCU + (n%VID_SLOTS)*VID_SLOT_SIZE;
	static vq_u32 pal[256];
	int i;

	if(jpeg_decode(len)<0)
		return -1;
	if(jpeg_rgb(jpeg_css(V_JPEG, len))<0)
		return -1;
	vq_frame(V_RGB, v_w, v_h, (vq_u8*)(slot+VSLOT_PIX), pal, V_VQW,
			VQ_RGB24|VQ_SCORE_VOL|VQ_GREY|VQ_DITHER|VQ_HALF);
	for(i=0; i<256; i++)
		*(volatile u32*)(slot+VSLOT_PAL+i*4) = __REV(pal[i]);
	*(volatile u32*)(slot+VSLOT_NUM) = __REV(n);
	return 0;
}


/******************************************************************************/


// A turn of the worker's loop (the App's main_task, while it lets it run): the sound topped up,
// then the next frame. 0 when there's nothing to do just now.
static int ov_work(void)
{
	if(a_stream>=0)
		audio_publish();
	if(!v_pause && !v_still && V_GET(VSH_STATE)!=VST_IDLE){
		A->fs_lock();
		audio_fill();
		A->fs_unlock();
	}
	if(v_pause || V_GET(VSH_STATE)!=VST_PLAYING)
		return 0;
	int made = V_GET(VSH_MADE);
	if(made - (int)V_GET(VSH_USED) >= VID_SLOTS)
		return 0;                                  // the Saturn hasn't shown the oldest yet
	u32 t0 = cyc();
	A->fs_lock();
	int len = avi_next();
	A->fs_unlock();
	u32 t1 = cyc();
	u32 slot = VID_SLOT_MCU + (made%VID_SLOTS)*VID_SLOT_SIZE;
	if(len==-2)
		V_PUT(VSH_BAD, V_GET(VSH_BAD)+1);         // too big for V_JPEG: skipped, as a repeat
	if(len==VF_REPEAT || len==-2){
		*(volatile u32*)(slot+VSLOT_NUM) = __REV(made | VSLOT_KEEP);
		V_PUT(VSH_MADE, made+1);
		return 1;
	}
	// A frame whose time is over by the sound's clock (its successor due within 50 ms) is
	// skipped, the one before staying: else a heavy scene (big frames: the title sequence at 3:49
	// in Lain 1) left the worker behind for good, and the sound's ring ran dry over and over
	if(len>0 && a_stream>=0 && !*A->audio_hold && v_fnum &&
			(u64)(made+1)*44100*v_fden/v_fnum < (u64)V_GET(VSH_AUDIO) + 2205){
		*(volatile u32*)(slot+VSLOT_NUM) = __REV(made | VSLOT_KEEP);
		V_PUT(VSH_SKIP, V_GET(VSH_SKIP)+1);
		V_PUT(VSH_MADE, made+1);
		return 1;
	}
	if(len<=0){
		V_PUT(VSH_STATE, (len==0)? VST_ENDED : VST_ERROR);
		if(*A->audio_hold){                        // (a short file: what there is)
			*A->audio_hold = 0;
			A->audio_pause(0);
		}
		return 0;
	}
	if(frame_make(made, len)<0){
		// a frame that didn't decode: the one before stays, and the count goes on
		*(volatile u32*)(slot+VSLOT_NUM) = __REV(made | VSLOT_KEEP);
		V_PUT(VSH_BAD, V_GET(VSH_BAD)+1);
	}else if(v_still){
		v_still = 0;                               // (the sound wasn't read: its ring stays empty,
		v_pause = 1;                               // held, and fills again at VOP_RESUME)
	}
	u32 us = (cyc()-t1)/(A->core_hz/1000000);
	V_PUT(VSH_READ_US, (t1-t0)/(A->core_hz/1000000));
	V_PUT(VSH_MAKE_US, us);
	if(us > V_GET(VSH_MAKE_MAX))
		V_PUT(VSH_MAKE_MAX, us);
	V_PUT(VSH_MADE, made+1);
	return 1;
}


static void v_close(void)
{
	if(v_open){
		A->f_close(&v_fp);
		v_open = 0;
	}
	if(a_open){
		A->f_close(&a_fp);
		a_open = 0;
	}
	JPEG->CR = 0;
	RCC->AHB3ENR &= ~(RCC_AHB3ENR_DMA2DEN | RCC_AHB3ENR_JPGDECEN);
	audio_reset();
	*A->audio_hold = 0;                            // (as cdda_i2s.c is for games)
}


// SSCMD_VIDEO: the operation; the path at TMPBUFF+0x10; for VOP_SEEK the frame at TMPBUFF+0
// (big-endian). Its result.
static int ov_cmd(int op)
{
	char *name = (char*)(TMPBUFF_ADDR+0x10);
	int i;

	switch(op){
	case VOP_LIST: {
		// the .avi files in the folder: their names, each ending with a 0, then an empty one
		DIR dir;
		char *out = (char*)VID_LIST_MCU;
		int n = 0, used = 0;
		if(A->f_opendir(&dir, name))
			return -1;
		while(A->f_readdir(&dir, &v_info)==FR_OK && v_info.fname[0]){
			int l = strlen(v_info.fname);
			if((v_info.fattrib&AM_DIR) || l<5 || strcasecmp(v_info.fname+l-4, ".avi"))
				continue;
			if(used+l+2 > VID_LIST_SIZE)
				break;
			strcpy(out+used, v_info.fname);
			used += l+1;
			n += 1;
		}
		out[used] = 0;
		A->f_closedir(&dir);
		return n;
	}
	case VOP_INFO:
	case VOP_OPEN:
		v_close();
		A->cd_play_stop();                        // the menu's background music, if any
		for(i=0; i<VSH_SIZE; i+=4)
			V_SH(i) = 0;
		v_w = v_h = 0;
		v_frames = 0;
		a_stream = -1;
		a_base = 0;
		i = avi_open(name);
		if(i<0){
			v_close();
			return i;
		}
		if(op==VOP_INFO){                          // (the list: the header is all it wants)
			v_close();
			return 0;
		}
		avi_index();
		v_pos = a_pos = v_movi;
		if(a_stream>=0 && A->f_open(&a_fp, name, FA_READ)==FR_OK)
			a_open = 1;
		V_PUT(VSH_HAS_AUD, a_stream>=0);
		V_PUT(VSH_CANSEEK, v_frames>0);
		return 0;
	case VOP_PLAY:
		if(!v_open)
			return -1;
		CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
		DWT->LAR = 0xC5ACCE55;
		DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
		RCC->AHB3ENR |= RCC_AHB3ENR_DMA2DEN | RCC_AHB3ENR_JPGDECEN;
		(void)RCC->AHB3ENR;
		vq_init(V_VQW, A->lut);
		audio_reset();
		V_PUT(VSH_MADE, 0);
		V_PUT(VSH_USED, 0);
		V_PUT(VSH_STATE, VST_PLAYING);
		v_pause = v_still = 0;
		return 0;
	case VOP_SEEK: {
		// from frame k: the reader at its chunk, the clock at the sound before it, the slots
		// counted from it; the sound fills the ring again first
		u32 k = __REV(*(volatile u32*)TMPBUFF_ADDR);
		volatile u32 *t = (volatile u32*)V_FTAB;
		if(!v_open || k>=(u32)v_frames)
			return -1;
		audio_reset();
		v_pos = a_pos = t[k*2];
		a_base = t[k*2+1];
		V_PUT(VSH_MADE, k);
		V_PUT(VSH_USED, k);
		V_PUT(VSH_AUDIO, a_base);
		V_PUT(VSH_STATE, VST_PLAYING);
		v_still = v_pause || v_still;              // paused: the first frame from k, then paused
		v_pause = 0;
		return 0;
	}
	case VOP_PAUSE:
		v_pause = 1;
		v_still = 0;
		A->audio_pause(1);
		return 0;
	case VOP_RESUME:
		v_pause = v_still = 0;
		if(!*A->audio_hold)
			A->audio_pause(0);
		return 0;
	case VOP_STOP:
		v_close();
		V_PUT(VSH_STATE, VST_IDLE);
		return 0;
	}
	return -1;
}


static int ov_init(const OV_API *api)
{
	extern char Image$$OV$$ZI$$Base[], Image$$OV$$ZI$$Limit[];

	memset(Image$$OV$$ZI$$Base, 0, Image$$OV$$ZI$$Limit-Image$$OV$$ZI$$Base);
	A = api;
	a_stream = -1;
	return 0;
}


__attribute__((section("ovhead"), used))
const OV_HEAD ov_head = {OV_MAGIC, OV_VERSION, ov_init, ov_cmd, ov_work};

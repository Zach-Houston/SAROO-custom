/*
 * vq: a palette per video frame and the frame mapped to it (see vq.h). Plain C, integers only.
 *
 * Speed (the MCU runs without caches: every table access waits on SRAM): a frame has only a few
 * hundred to ~1600 of the 32768 5-bit colours (Lain episode 1), so the median cut works on a list
 * of those, made while counting, and only their counters are cleared for the next frame. The
 * first version walked the whole table for every split: 43.5 ms a frame on the MCU (2026-10-25).
 * Pixels are read and written a word at a time.
 */

#include "vq.h"

#define IDX(r, g, b)  (((r)<<10) | ((g)<<5) | (b))
#define AXIS(c, a)    (((c)>>(10-5*(a)))&31)          // a 5-bit colour's r (0), g (1) or b (2)

// videotool's 4x4 ordered dither: trunc((BAYER+0.5)/16*8 - 4), the same on all three channels
static const signed char dith[16] = {
	-3,  0, -2,  1,
	 2, -1,  3,  0,
	-2,  1, -3,  0,
	 3,  0,  2, -1,
};

static const vq_u8 greys[VQ_GREYS] = {0, 36, 73, 109, 146, 182, 219, 255};


void vq_init(VQ_WORK *wk, vq_u8 *lut)
{
	int i;

	wk->lut = lut;
	for(i=0; i<32768/2; i++)
		((vq_u32*)wk->hist)[i] = 0;
	wk->nlist = 0;
	wk->full = 0;
}


// The box's pixels and where its colours are, from its list entries.
static void box_tight(const vq_u32 *list, VQ_BOX *b)
{
	int i, a, mn[3] = {31, 31, 31}, mx[3] = {0, 0, 0};
	vq_u32 n = 0;

	for(i=b->s; i<b->e; i++){
		vq_u32 c = list[i]>>16;
		n += list[i]&0xffff;
		for(a=0; a<3; a++){
			int v = AXIS(c, a);
			if(v<mn[a]) mn[a] = v;
			if(v>mx[a]) mx[a] = v;
		}
	}
	b->n = n;
	for(a=0; a<3; a++){
		b->tlo[a] = (n)? mn[a] : 1;
		b->thi[a] = (n)? mx[a] : 0;           // empty: lo > hi
	}
}


static int dist2(vq_u32 p, int r, int g, int b)
{
	int dr = (int)(p&0xff)-r, dg = (int)((p>>8)&0xff)-g, db = (int)((p>>16)&0xff)-b;
	return dr*dr + dg*dg + db*db;
}


// a pixel's 8-bit channel, dithered, to 5 bits
#define Q5(v)  (((v)<0)? 0 : ((v)>255)? 31 : (v)>>3)


void vq_frame(const void *in, int w, int h, vq_u8 *out, vq_u32 *pal, VQ_WORK *wk, int opt)
{
	vq_u16 *hist = wk->hist;
	vq_u8 *lut = wk->lut;
	vq_u32 *list = wk->list;
	VQ_BOX *box = wk->box;
	vq_u32 proj[32];
	int i, k, n = w*h, nl = 0, over = 0, r, g, b, x, y;

	// The last frame's counters back to 0 (all of them if its list overflowed)
	if(wk->full){
		for(i=0; i<32768/2; i++)
			((vq_u32*)hist)[i] = 0;
	}else{
		for(i=0; i<wk->nlist; i++)
			hist[list[i]>>16] = 0;
	}

	// The colours, 5 bits each; the list of those there are, as they're first seen
#define ADD(cc) { \
		vq_u32 c_ = (cc), h_ = hist[c_]; \
		if(h_==0){ \
			if(nl<VQ_LIST) list[nl++] = c_; \
			else over = 1; \
		} \
		if(h_!=0xffff) hist[c_] = h_+1; \
	}
	if((opt&(VQ_RGB24|VQ_HALF))==(VQ_RGB24|VQ_HALF)){
		const vq_u32 *s = in;                 // 4 pixels in 3 words: 0 and 2 on even rows, 1 and 3
		for(y=0; y<h; y++){                   // on odd ones
			for(x=0; x<w; x+=4, s+=3){
				vq_u32 w0 = s[0], w1 = s[1], w2 = s[2];
				if((y&1)==0){
					ADD((((w0>> 3)&31)<<10) | (((w0>>11)&31)<<5) | ((w0>>19)&31));
					ADD((((w1>>19)&31)<<10) | (((w1>>27)&31)<<5) | ((w2>> 3)&31));
				}else{
					ADD((((w0>>27)&31)<<10) | (((w1>> 3)&31)<<5) | ((w1>>11)&31));
					ADD((((w2>>11)&31)<<10) | (((w2>>19)&31)<<5) | ((w2>>27)&31));
				}
			}
		}
	}else if(opt&VQ_RGB24){
		const vq_u32 *s = in;                 // 4 pixels in 3 words
		for(i=0; i<n; i+=4, s+=3){
			vq_u32 w0 = s[0], w1 = s[1], w2 = s[2];
			ADD((((w0>> 3)&31)<<10) | (((w0>>11)&31)<<5) | ((w0>>19)&31));
			ADD((((w0>>27)&31)<<10) | (((w1>> 3)&31)<<5) | ((w1>>11)&31));
			ADD((((w1>>19)&31)<<10) | (((w1>>27)&31)<<5) | ((w2>> 3)&31));
			ADD((((w2>>11)&31)<<10) | (((w2>>19)&31)<<5) | ((w2>>27)&31));
		}
	}else{
		const vq_u16 *s = in;
		for(i=0; i<n; i++){
			vq_u32 p = s[i];
			ADD(((p>>11)<<10) | (((p>>6)&31)<<5) | (p&31));
		}
	}
#undef ADD
	for(i=0; i<nl; i++)
		list[i] = (list[i]<<16) | hist[list[i]];
	wk->nlist = nl;
	wk->full = over;                          // (colours past the list: left to the tiling)

	// Median cut: split the box with the most pixels (VQ_SCORE_VOL: times its longest side)
	// across its longest side, where half its pixels are on each side. The children share out
	// the parent's part of the cube (lo..hi), so the boxes always tile it; each box's colours are
	// list entries s..e-1.
	for(i=0; i<3; i++){
		box[0].lo[i] = 0;
		box[0].hi[i] = 31;
	}
	box[0].s = 0;
	box[0].e = nl;
	box_tight(list, &box[0]);
	wk->nbox = 1;
	while(wk->nbox<VQ_BOXES){
		int best = -1, axis = 0, ext;
		vq_u32 score, top = 0;
		for(k=0; k<wk->nbox; k++){
			VQ_BOX *bx = &box[k];
			int e = 0, a = 0;
			for(i=0; i<3; i++){
				if((int)bx->thi[i]-(int)bx->tlo[i] > e){
					e = bx->thi[i]-bx->tlo[i];
					a = i;
				}
			}
			if(e==0)
				continue;                        // one colour: nothing to split
			score = (opt&VQ_SCORE_VOL)? bx->n*e : bx->n;
			if(score>top){
				top = score;
				best = k;
				axis = a;
			}
		}
		if(best<0)
			break;

		VQ_BOX *bx = &box[best], *nb = &box[wk->nbox];
		for(i=0; i<32; i++)
			proj[i] = 0;
		for(i=bx->s; i<bx->e; i++)
			proj[AXIS(list[i]>>16, axis)] += list[i]&0xffff;
		vq_u32 cum = 0;
		int s = bx->tlo[axis];
		for(ext=bx->tlo[axis]; ext<bx->thi[axis]; ext++){
			cum += proj[ext];
			s = ext;
			if(cum*2 >= bx->n)
				break;
		}
		// the entries at or below s first
		int lo = bx->s, hi = bx->e-1;
		while(lo<=hi){
			if((int)AXIS(list[lo]>>16, axis) <= s){
				lo += 1;
			}else{
				vq_u32 t = list[lo];
				list[lo] = list[hi];
				list[hi] = t;
				hi -= 1;
			}
		}
		*nb = *bx;
		bx->hi[axis] = s;
		bx->e = lo;
		nb->lo[axis] = s+1;
		nb->s = lo;
		box_tight(list, bx);
		box_tight(list, nb);
		wk->nbox += 1;
	}

	// The palette: 0 unused, 1..8 the greys, then each box's mean colour
	pal[0] = 0;
	for(i=0; i<VQ_GREYS; i++)
		pal[1+i] = greys[i] | (greys[i]<<8) | (greys[i]<<16);
	for(k=0; k<VQ_BOXES; k++){
		vq_u32 sr = 0, sg = 0, sb = 0, cnt;
		if(k>=wk->nbox){
			pal[1+VQ_GREYS+k] = pal[1+VQ_GREYS+wk->nbox-1];
			continue;
		}
		VQ_BOX *bx = &box[k];
		cnt = bx->n;
		for(i=bx->s; i<bx->e; i++){
			vq_u32 c = list[i]>>16, m = list[i]&0xffff;
			sr += m*AXIS(c, 0);
			sg += m*AXIS(c, 1);
			sb += m*AXIS(c, 2);
		}
		if(cnt==0){
			r = (bx->lo[0]+bx->hi[0])*4 + 4;
			g = (bx->lo[1]+bx->hi[1])*4 + 4;
			b = (bx->lo[2]+bx->hi[2])*4 + 4;
		}else{
			r = (sr*8 + cnt/2)/cnt + 4;          // the 5-bit cells' middles: x*8+4
			g = (sg*8 + cnt/2)/cnt + 4;
			b = (sb*8 + cnt/2)/cnt + 4;
		}
		pal[1+VQ_GREYS+k] = r | (g<<8) | (b<<16);
	}

	// The table: each box's part of the cube is its colour; the frame's own colours look at the
	// greys too (VQ_GREY) or at every colour (VQ_NEAR)
	for(k=0; k<wk->nbox; k++){
		VQ_BOX *bx = &box[k];
		for(r=bx->lo[0]; r<=bx->hi[0]; r++){
			for(g=bx->lo[1]; g<=bx->hi[1]; g++){
				vq_u8 *lp = lut + IDX(r, g, 0);
				for(b=bx->lo[2]; b<=bx->hi[2]; b++)
					lp[b] = 1+VQ_GREYS+k;
			}
		}
	}
	if(opt&(VQ_GREY|VQ_NEAR)){
		int last = (opt&VQ_NEAR)? 1+VQ_GREYS+wk->nbox : 1+VQ_GREYS;
		for(i=0; i<nl; i++){
			vq_u32 c = list[i]>>16;
			r = AXIS(c, 0)*8 + 4;
			g = AXIS(c, 1)*8 + 4;
			b = AXIS(c, 2)*8 + 4;
			int bi = lut[c], bd = dist2(pal[bi], r, g, b);
			for(k=1; k<last; k++){
				int d = dist2(pal[k], r, g, b);
				if(d<bd){
					bd = d;
					bi = k;
				}
			}
			lut[c] = bi;
		}
	}

	// The pixels: 8-bit, dithered, back to 5 bits, through the table; four at a time
	vq_u32 *o = (vq_u32*)out;
	if(opt&VQ_RGB24){
		const vq_u32 *s = in;
		for(y=0; y<h; y++){
			const signed char *dr = dith + (y&3)*4;
			int d0 = 0, d1 = 0, d2 = 0, d3 = 0;
			if(opt&VQ_DITHER){
				d0 = dr[0];  d1 = dr[1];  d2 = dr[2];  d3 = dr[3];
			}
			for(x=0; x<w; x+=4, s+=3){
				vq_u32 w0 = s[0], w1 = s[1], w2 = s[2];
				int r0 = (w0&255)+d0, g0 = ((w0>>8)&255)+d0, b0 = ((w0>>16)&255)+d0;
				int r1 = (w0>>24)+d1, g1 = (w1&255)+d1, b1 = ((w1>>8)&255)+d1;
				int r2 = ((w1>>16)&255)+d2, g2 = (w1>>24)+d2, b2 = (w2&255)+d2;
				int r3 = ((w2>>8)&255)+d3, g3 = ((w2>>16)&255)+d3, b3 = (w2>>24)+d3;
				*o++ = lut[IDX(Q5(r0), Q5(g0), Q5(b0))] | (lut[IDX(Q5(r1), Q5(g1), Q5(b1))]<<8) |
				       (lut[IDX(Q5(r2), Q5(g2), Q5(b2))]<<16) | (lut[IDX(Q5(r3), Q5(g3), Q5(b3))]<<24);
			}
		}
	}else{
		const vq_u16 *s = in;
		for(y=0; y<h; y++){
			const signed char *dr = dith + (y&3)*4;
			for(x=0; x<w; x+=4){
				vq_u32 v = 0;
				for(k=0; k<4; k++){
					vq_u32 p = *s++;
					int d = (opt&VQ_DITHER)? dr[k] : 0;
					r = (p>>11)&31;     r = ((r<<3) | (r>>2)) + d;
					g = (p>>5)&63;      g = ((g<<2) | (g>>4)) + d;
					b = p&31;           b = ((b<<3) | (b>>2)) + d;
					v |= lut[IDX(Q5(r), Q5(g), Q5(b))] << (8*k);
				}
				*o++ = v;
			}
		}
	}
}

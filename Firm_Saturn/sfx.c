/*
 * Subtle menu sound effects, played on the SCSP straight from the SH-2.
 *
 * sfx_init() renders a few short sounds (sines, pitch sweeps and filtered noise, each with its
 * own fade in and decay) as 16-bit PCM into the top 160 KB of sound RAM. sfx_play() starts
 * one on the next of four slots, so quick repeats overlap instead of cutting each other off;
 * the slot plays the sample once at 44.1 kHz with a flat envelope.
 *
 * The 68000 is left alone (the BIOS CD player relies on its driver), and the slots used are
 * high ones it doesn't touch. The menu music is CD audio on the SCSP's external input, mixed
 * separately. Nothing here uses the SD card or the MCU, so it can't disturb video snaps.
 *
 * The main menu's opening sound (SFX_HOME, 2026-10-27) is a recording home.c reads from the
 * card: sfx_lend() copies it over the launch sweep, which only the box view plays (the sounds
 * fill the 160 KB), and sfx_init() renders the sweep again when the game screens open.
 */

#include "main.h"

/******************************************************************************/

#define SND_RAM      0x25a00000
#define SCSP_SLOT(n) ((volatile u16*)(0x25b00000 + (n)*0x20))
#define SCSP_MON     (*(volatile u16*)0x25b00408)   // MSLC (slot) in, its CA/SGC/EG out
#define SFX_BASE     0x58000      // sound RAM byte offset of the samples, up to SFX_END
#define SFX_END      0x80000
#define SFX_SLOT0    24           // slots 24-27
#define SFX_SLOTS    4
#define SFX_RATE     44100
#define SFX_TL       0x00         // slot attenuation; the samples are already quiet

typedef struct {
	u16 freq;       // Hz at the start; 0 = no note
	u16 freq2;      // Hz at the end (a sweep); 0 = same as freq
	u16 ms;         // length
	u8  attack;     // fade in, ms (at least 1.5 ms, so no click)
	u8  decay;      // envelope time constant: 2^decay samples (8 = 6 ms ... 11 = 46 ms ... 13 = 186 ms)
	u16 amp;        // peak, of 32767
	u8  noise;      // 0 a sine; 1..4 noise, low-passed more the higher (a click 1, a whoosh 4)
}NOTE;

// Up to two notes, the second starting when the first ends.
static const NOTE sfx_def[SFX_NUM][2] = {
	[SFX_MOVE]   = {{1320,    0,  30,   0,  8, 3200, 0}, {   0,    0,   0,   0,  0,    0, 0}},
	[SFX_SHELF]  = {{ 880,    0,  45,   0,  9, 3000, 0}, {1175,    0,  70,   0,  9, 2600, 0}},
	[SFX_OK]     = {{ 784,    0,  70,   0, 10, 3600, 0}, {1175,    0, 160,   0, 11, 3600, 0}},
	[SFX_BACK]   = {{ 988,    0,  50,   0,  9, 3000, 0}, { 659,    0,  90,   0, 10, 3000, 0}},
	[SFX_OPEN]   = {{1047,    0,  60,   0,  9, 3200, 0}, {   0,    0,   0,   0,  0,    0, 0}},
	[SFX_CLICK]  = {{   1,    0,  14,   0,  7, 3400, 1}, {2600,    0,  20,   0,  7, 1800, 0}},
	[SFX_THUNK]  = {{   1,    0,  10,   0,  7, 3600, 2}, { 240,  140,  80,   0, 10, 4600, 0}},
	[SFX_RISE]   = {{ 520, 1080, 150,   8, 11, 2000, 0}, {   0,    0,   0,   0,  0,    0, 0}},
	[SFX_SINK]   = {{1080,  480, 130,   4, 11, 1800, 0}, {   0,    0,   0,   0,  0,    0, 0}},
	[SFX_WHOOSH] = {{   1,    0, 220,  90, 11, 3400, 4}, {   0,    0,   0,   0,  0,    0, 0}},
	[SFX_LAUNCH] = {{ 300, 1500, 400,  30, 13, 3000, 0}, {1568,    0, 200,   0, 11, 3000, 0}},
	[SFX_PAGE]   = {{   1,    0,  55,  12,  9, 2600, 2}, {   0,    0,   0,   0,  0,    0, 0}},
};

// Quarter sine, 0..32767 over 64 steps (sin((i+0.5)*pi/128)).
static const u16 sine_q[64] = {
	  402,  1206,  2009,  2811,  3612,  4410,  5205,  5998,  6786,  7571,  8351,  9126,  9896, 10659, 11417, 12167,
	12910, 13645, 14372, 15090, 15800, 16499, 17189, 17869, 18537, 19195, 19841, 20475, 21096, 21705, 22301, 22884,
	23452, 24007, 24547, 25072, 25582, 26077, 26556, 27019, 27466, 27896, 28310, 28706, 29085, 29447, 29791, 30117,
	30424, 30714, 30985, 31237, 31470, 31685, 31880, 32057, 32213, 32351, 32469, 32567, 32646, 32705, 32745, 32765,
};

static u32 sfx_addr[SFX_NUM];     // byte offset in sound RAM
static u16 sfx_len[SFX_NUM];      // samples
static int sfx_ready;
static int sfx_next;
static int sfx_lent;              // the launch sweep's room holds SFX_HOME (sfx_lend())
static u16 sfx_oct;               // SFX_HOME's OCT/FNS: 0 at 44.1 kHz, OCT -1 at 22.05

/******************************************************************************/


static int sine(u32 phase)        // phase: 0..2^32 = one cycle
{
	int i = phase>>24;            // 0..255
	int q = i&63;
	int v = (i&64)? sine_q[63-q] : sine_q[q];
	return (i&128)? -v : v;
}


// Sine of a (256 steps per turn), -32767..32767. For the box view's spinning and bobbing.
int isin(int a)
{
	return sine((u32)(a&255)<<24);
}


// Render one effect at sound RAM offset addr. Returns its length in samples.
static int render(const NOTE *notes, u32 addr)
{
	volatile u16 *out = (volatile u16*)(SND_RAM+addr);
	int n = 0, k;

	for(k=0; k<2 && notes[k].freq; k++){
		const NOTE *nt = &notes[k];
		u32 phase = 0, lfsr = 0x1234567;
		int f2 = (nt->freq2)? nt->freq2 : nt->freq;
		u32 env = (u32)nt->amp<<16;
		int len = nt->ms*SFX_RATE/1000;
		int att = nt->attack*SFX_RATE/1000;
		int i, lp = 0;

		if(att<64)
			att = 64;                 // at least 1.5 ms: no click
		for(i=0; i<len; i++){
			if(addr+n*2 >= SFX_END-2)
				break;
			int a = env>>16, v;
			if(i<att)
				a = a*i/att;
			else
				env -= env>>nt->decay;    // decays once the attack is over
			if(nt->noise){
				lfsr ^= lfsr<<13;
				lfsr ^= lfsr>>17;
				lfsr ^= lfsr<<5;
				lp += (((int)(lfsr&0xffff)-32768) - lp) >> nt->noise;
				v = lp << (nt->noise/2);      // filtering lowers the level: make it up
				if(v>32767) v = 32767;
				if(v<-32767) v = -32767;
			}else{
				int f = nt->freq + (f2-nt->freq)*i/len;
				v = sine(phase);
				phase += f*97392;         // 2^32/44100 per Hz
			}
			out[n++] = (u16)((v*a)>>15);
		}
	}
	out[n++] = 0;
	return n;
}


void sfx_init(void)
{
	u32 addr = SFX_BASE;
	int i;

	if(sfx_ready){
		if(sfx_lent)              // the main menu's sound over the launch sweep: the sweep again
			render(sfx_def[SFX_LAUNCH], sfx_addr[SFX_LAUNCH]);
		sfx_lent = 0;
		return;
	}

	for(i=0; i<SFX_NUM; i++){
		sfx_addr[i] = addr;
		sfx_len[i] = render(sfx_def[i], addr);
		addr += (sfx_len[i]*2+3)&~3;
	}
	sfx_ready = 1;
}


// SFX_HOME: n samples (16-bit, at 44.1 kHz, or 22.05 if half) copied over the launch sweep, for
// the main menu, which never plays the sweep; the next sfx_init() puts the sweep back. 0 if they
// don't fit (the sweep's 26,460 samples) or the sounds aren't made yet.
int sfx_lend(const u16 *pcm, int n, int half)
{
	volatile u16 *out = (volatile u16*)(SND_RAM+sfx_addr[SFX_LAUNCH]);
	int i;

	if(!sfx_ready || n<=0 || n>=sfx_len[SFX_LAUNCH])
		return 0;
	for(i=0; i<n; i++)
		out[i] = pcm[i];
	out[n] = 0;
	sfx_addr[SFX_HOME] = sfx_addr[SFX_LAUNCH];
	sfx_len[SFX_HOME] = n+1;
	sfx_oct = (half)? 0x7800 : 0;
	sfx_lent = 1;
	return 1;
}


void sfx_play(int id)
{
	volatile u16 *s;
	u32 sa;
	int slot, i;

	if(!sfx_ready || id<0 || id>=SFX_NUM)
		return;

	slot = SFX_SLOT0+sfx_next;
	s = SCSP_SLOT(slot);
	sfx_next = (sfx_next+1)%SFX_SLOTS;
	sa = sfx_addr[id];

	// Key off first: a slot that played to its end only starts again from the release state.
	s[0] = 0x1000 | (sa>>16);             // KYONEX, KYONB=0, 16-bit, no loop
	s[1] = sa;                            // SA[15:0]
	s[2] = 0;                             // LSA
	s[3] = sfx_len[id]-1;                 // LEA
	s[4] = 0x001f;                        // AR=31 (instant), D1R=D2R=0: hold
	s[5] = 0x3c1f;                        // KRS=15 (off), DL=0, RR=31
	s[6] = SFX_TL;                        // TL
	s[7] = 0;                             // no modulation
	s[8] = (id==SFX_HOME)? sfx_oct : 0;   // OCT=0, FNS=0: 44.1 kHz
	s[9] = 0;                             // no LFO
	s[10] = 0;                            // no DSP input
	s[11] = 0xe000;                       // DISDL=7 (0 dB), centered, no effect send

	// The SCSP takes KYONEX once per sample (22.7 us), and ignores a key-on for a slot that is
	// still keyed on (a played-out sample stays on). The writes above can take less than a
	// sample, so wait for the key-off to reach the release state (SGC 3); give up after ~1 ms.
	SCSP_MON = slot<<11;
	for(i=0; i<1000 && ((SCSP_MON>>5)&3)!=3; i++)
		;
	s[0] = 0x1800 | (sa>>16);             // KYONEX, KYONB=1
}


/******************************************************************************/

/*
 * Sega Saturn cartridge flash tool
 * by Anders Montonen, 2012
 *
 * Original software by ExCyber
 * Graphics routines by Charles MacDonald
 *
 * Creative Commons Attribution-ShareAlike 3.0 Unported (CC BY-SA 3.0)
 */

#include "main.h"
#include "profile.h"
#include "smpc.h"
#include "app_api.h"
#include "vdp2.h"

/**********************************************************/

u32 mcu_ver;
u32 debug_flag;
int bios_type;

/**********************************************************/


u32 BE32(void *ptr)
{
	u8 *b = (u8*)ptr;
	return (b[0]<<24) | (b[1]<<16) | (b[2]<<8) | b[3];
}


u32 LE16(void *ptr)
{
	u8 *b = (u8*)ptr;
	return (b[1]<<8) | b[0];
}


u32 LE32(void *ptr)
{
	u8 *b = (u8*)ptr;
	return (b[3]<<24) | (b[2]<<16) | (b[1]<<8) | b[0];
}

void LE32W(void *ptr, u32 val)
{
	u8 *b = (u8*)ptr;
	b[0] = (val>> 0)&0xff;
	b[1] = (val>> 8)&0xff;
	b[2] = (val>>16)&0xff;
	b[3] = (val>>24)&0xff;
}


/**********************************************************/


static int pad_state;

// INTBACK: peripheral data on, both ports in 255-byte mode. In 15-byte mode the SMPC
// may cut a multitap's data short, which would shift where port 2's data starts.
#define PAD_IREG1  0x58

#define PAD_OREG_NUM  32

// Parse the first page of INTBACK peripheral data and OR together the buttons of
// every pad found, so any pad on either port (or on a multitap) drives the menu.
// Pads whose data falls past the first 32-byte page are ignored.
static u32 pad_parse(void)
{
	u8 od[PAD_OREG_NUM];
	u32 bits = 0;
	int i, p, port, n;

	for(i=0; i<PAD_OREG_NUM; i++){
		od[i] = REG8(0x20100021+i*2);
	}

	p = 0;
	for(port=0; port<2 && p<PAD_OREG_NUM; port++){
		// Port status: [7:4] multitap ID, [3:0] number of connectors.
		// 0xF0: nothing connected, 0xF1: direct connection, 0x16: 6Player multitap.
		int nconn = od[p++]&0x0f;

		for(n=0; n<nconn && p<PAD_OREG_NUM; n++){
			// Peripheral ID: [7:4] type, [3:0] data size. 0xFF: nothing on this connector.
			int id = od[p++];
			if(id==0xff)
				continue;

			int type = id>>4;
			int size = id&0x0f;
			if(size==0x0f){
				// Extended size in the next byte.
				if(p>=PAD_OREG_NUM)
					break;
				size = od[p++];
			}

			// Digital pads, analog pads/sticks/wheels and Mega Drive pads all start
			// with the same two active-low button bytes.
			if(type==0x0 || type==0x1 || type==0xe){
				u32 hi = (size>=1 && p  <PAD_OREG_NUM)? od[p]   : 0xff;
				u32 lo = (size>=2 && p+1<PAD_OREG_NUM)? od[p+1] : 0xff;
				bits |= ((hi<<8) | lo) ^ 0xffff;
			}

			p += size;
		}
	}

	return bits;
}

#ifdef PAD_DEBUG
// Diagnostic screen (build with FLAGS+=-DPAD_DEBUG): alternates INTBACK between 255-byte
// and 15-byte port mode and shows the raw OREG bytes, SR, SCU IST, whether SF cleared,
// and the decoded buttons. Never returns.
int menu_draw_string(int x, int y, int color, char *str, int lb, int rb);

static void pad_debug(void)
{
	static const u8 modes[2] = {0x58, 0x08};
	static const char *mname[2] = {"255B", "15B"};
	u8 od[2][PAD_OREG_NUM];
	int sr[2], ist[2], wait[2], stuck[2] = {0, 0};
	u32 bits[2];
	char line[96];
	int frame = 0;
	int i, m, t, y;

	while(1){
		for(m=0; m<2; m++){
			for(t=0; (TVSTAT&0x0008)==0 && t<2000000; t++);
			for(t=0; (SF&0x01) && t<200000; t++);

			REG32(0x25fe00a4) = ~0x80;   // clear the SCU "System Manager" interrupt status
			SF = 0x01;
			IREG0 = 0x00;
			IREG1 = modes[m];
			IREG2 = 0xf0;
			COMREG = 0x10;

			for(t=0; (SF&0x01) && t<400000; t++);
			wait[m] = t;
			if(SF&0x01)
				stuck[m] += 1;

			for(i=0; i<PAD_OREG_NUM; i++){
				od[m][i] = REG8(0x20100021+i*2);
			}
			sr[m] = SR;
			ist[m] = REG32(0x25fe00a4);
			bits[m] = pad_parse();

			IREG0 = 0x40;
			for(t=0; (SF&0x01) && t<200000; t++);
			for(t=0; (TVSTAT&0x0008) && t<2000000; t++);
		}

		frame += 1;
		y = 4;
		put_box(0, y, fbw-1, y+15, 0);
		snprintf(line, sizeof(line), "PAD DEBUG  frame %d", frame);
		menu_draw_string(8, y, 0xf0, line, 0, fbw-1);
		y += 18;

		for(m=0; m<2; m++){
			put_box(0, y, fbw-1, y+15, 0);
			snprintf(line, sizeof(line), "%s SR=%02x IST=%04x SF:%s w=%d st=%d",
					mname[m], sr[m], ist[m]&0xffff, (wait[m]>=400000)? "STUCK" : "ok", wait[m], stuck[m]);
			menu_draw_string(8, y, 0xf0, line, 0, fbw-1);
			y += 16;
			for(i=0; i<PAD_OREG_NUM; i+=8){
				put_box(0, y, fbw-1, y+15, 0);
				snprintf(line, sizeof(line), "%02d: %02x %02x %02x %02x %02x %02x %02x %02x", i,
						od[m][i+0], od[m][i+1], od[m][i+2], od[m][i+3],
						od[m][i+4], od[m][i+5], od[m][i+6], od[m][i+7]);
				menu_draw_string(8, y, 0xf0, line, 0, fbw-1);
				y += 16;
			}
			put_box(0, y, fbw-1, y+15, 0);
			snprintf(line, sizeof(line), "buttons=%04x", bits[m]);
			menu_draw_string(8, y, 0xf0, line, 0, fbw-1);
			y += 20;
		}
	}
}
#endif

int pad_read(void)
{
	u32 bits=0;

#ifdef PADMODE_DIRECT
	PDR1 = 0x60; bits |= (PDR1 & 0x8) << 0;
	PDR1 = 0x40; bits |= (PDR1 & 0xf) << 8;
	PDR1 = 0x20; bits |= (PDR1 & 0xf) << 12;
	PDR1 = 0x00; bits |= (PDR1 & 0xf) << 4;
    bits ^= 0xfFF8;
#else
	if(pad_state==0){
		if((TVSTAT&0x0008)==0)
			return -1;
		while(SF&0x01);
		SF = 0x01;
		IREG0 = 0x00;
		IREG1 = PAD_IREG1;
		IREG2 = 0xf0;
		COMREG = 0x10;
		pad_state = 1;
		return -1;
	}else if(pad_state==1){
		if(SF&1){
			return -1;
		}

		bits = pad_parse();

		// Break: don't fetch further pages of peripheral data.
		IREG0 = 0x40;
		pad_state = 2;
	}else if(pad_state==2){
		if((TVSTAT&0x0008)==0){
			pad_state = 0;
		}
		return -1;
	}
#endif

	//printk("pad_read: %04x\n", bits);
	return bits;
}


void pad_init(void)
{
	pad_state = 0;

#ifdef PADMODE_DIRECT
    PDR1 = 0;
    DDR1 = 0x60;
    IOSEL = IOSEL1;
#else
	DDR1 = 0;
	DDR2 = 0;
	EXLE = 0;
    IOSEL = 0;

	IREG0 = 0x00;
	IREG1 = PAD_IREG1;
	IREG2 = 0xf0;
#endif
}


static int bcd(int v)
{
	return (v>>4)*10 + (v&0x0f);
}


// Read the Saturn's battery clock with INTBACK (status only). Fills date = YYYYMMDD and
// time = HHMM and returns 0, or returns -1 if the clock isn't set or the SMPC doesn't answer.
int smpc_rtc(u32 *date, u16 *time)
{
	int t;

	// Finish a pending pad request first, so its data and ours don't mix.
	for(t=0; (SF&0x01) && t<400000; t++);
	if(pad_state==1){
		IREG0 = 0x40;
		pad_state = 2;
		for(t=0; (SF&0x01) && t<400000; t++);
	}
	if(SF&0x01)
		return -1;

	SF = 0x01;
	IREG0 = 0x01;
	IREG1 = 0x00;
	IREG2 = 0xf0;
	COMREG = INTBACK;
	for(t=0; (SF&0x01) && t<400000; t++);
	if(SF&0x01)
		return -1;

	// OREG0 bit7: the clock has been set (STE).
	if((OREG0&0x80)==0)
		return -1;

	int year  = bcd(OREG1)*100 + bcd(OREG2);
	int month = OREG3&0x0f;
	int day   = bcd(OREG4);
	int hour  = bcd(OREG5);
	int min   = bcd(OREG6);
	if(year<1994 || year>2099 || month<1 || month>12 || day<1 || day>31 || hour>23 || min>59)
		return -1;

	*date = year*10000 + month*100 + day;
	*time = hour*100 + min;
	return 0;
}


/**********************************************************/

int smpc_cmd(int cmd)
{
	printk("SMPC_CMD(%02x) ...\n", cmd);
	// wait busy state
	while(SF&0x01);

	SF = 0x01;
	COMREG = cmd;
	while(SF&0x01);

	printk("    done. SS=%02x\n", SR);
	return SR;
}

/**********************************************************/


void stm32_puts(char *str)
{
	u32 stm32_base = TMPBUFF_ADDR;
	int len;

	len = strlen(str);
	LE32W((void*)(stm32_base+0), len);

	memcpy((void*)stm32_base+0x10, str, len+1);

	SS_CMD = 0x0001;
	while(SS_CMD);
}


/**********************************************************/

#if 0
const int HZ = 1000000;

void reset_timer(void)
{
	SS_TIMER = 0;
}

u32 get_timer(void)
{
	return SS_TIMER;
}

#else

const int HZ = 208496; /* for NTSC: 320 lines mode */
static int timer_base;

void reset_timer(void)
{
	// The whole FRT as at power-on, then phi/128: back from a game (menu_return()) it's however
	// the game set it, e.g. cleared on compare match A, which stops the clock the menu's waits use.
	TIER = 0x01;
	FTCSR = 0x00;
	TOCR = 0xe0;                       // OCRA selected
	OCRAH = 0xff;  OCRAL = 0xff;
	TOCR = 0xf0;                       // OCRB
	OCRBH = 0xff;  OCRBL = 0xff;
	TOCR = 0xe0;
	timer_base = 0;
	TCR = 0x02;
	FRCH = 0;
	FRCL = 0;
}

u32 get_timer(void)
{
	int s1, s2, th, tl;
	while(1){
		s1 = FTCSR&0x02;
		th = FRCH;
		tl = FRCL;
		s2 = FTCSR&0x02;
		if(s1==s2)
			break;
	}

	th = (th<<8) | tl;
	if(s2&0x02){
		timer_base += 65536;
		FTCSR = 0;
	}

	return timer_base+th;
}

#endif


void usleep(u32 us)
{
	u32 now, end;

	if(us==0)
		us = 1;
	end = (us*HZ)/1000000;

	reset_timer();
	while(1){
		now = get_timer();
		if(now>=end)
			break;
	}
}

void msleep(u32 ms)
{
	u32 now, end;

	if(ms==0)
		ms = 1;
	end = (ms*HZ)/1000;

	reset_timer();
	while(1){
		now = get_timer();
		if(now>=end)
			break;
	}
}

/**********************************************************/

// clk = 26874880
// bps = ((clk/32)/n)/(BRR+1)

void sci_init(void)
{
	SCR = 0x00;     /* set TE,RE to 0 */
	SMR = 0x00;     /* set SMR to 8n1 async mode */
//	BRR = 0x15;     /* set BRR to 9600 bps */
//	BRR = 0x01;     /* set BRR to 104980 bps */
	BRR = 0x00;     /* set BRR to 209960 bps */
	SCR = 0xcd;     /* set TIE RIE MPIE TEIE CKE1 CKE0 */
	SCR = 0x31;     /* set TE RE to 1 */

	printk_putc = sci_putc;
}

void sci_putc(int ch)
{
	while((SSR&0x80)==0);
	TDR = ch;
	SSR &= 0x7f;
}

int sci_getc(int timeout)
{
	int ch;

	timeout *= 1500;
	while(timeout){
		if(SSR&0x40){
			ch = RDR;
			SSR &= 0xbf;
			return ch;
		}
		timeout -= 1;
	}

	return -1;
}


/**********************************************************/


void cpu_dmemcpy(void *dst, void *src, int size, int ch)
{
	int chcr = 0x5a11;

	if(((u32)src&0xfff8703f)==0x25800000){
		// CDBLOCK的DATA_PORT
		chcr &= 0xcfff;
	}

	while((CHCR0&0x03)==0x01);
	CHCR0 = 0;
	DMAOR = 1;

	SAR0 = (u32)src;
	DAR0 = (u32)dst;
	TCR0 = (size+3)>>2;
	CHCR0 = chcr;
}

#if 1
void scu_dmemcpy(void *dst, void *src, int size, int ch)
{
	volatile SCUDMA_REG *sdma = (SCUDMA_REG *)(SCU_DMA_BASE+ch*0x20);
	int mask  = 0x0030;
	int maskh = 0x0001;

	if(ch>0){ mask <<= 4; maskh <<= 1; }
	if(ch>1){ mask <<= 4; maskh   = 0; }
	mask |= maskh<<16;
	while(SDSTAT&mask); // 等待传输结束

	sdma->src = (u32)src;
	sdma->dst = (u32)dst;
	sdma->count = size;
	sdma->addv = (((u32)dst&0x00f00000)==0) ? 0x102 : 0x101;
	sdma->mode = 0x07;
	sdma->enable = 0x101;
}

#else

void scu_dmemcpy(void *dst, void *src, int size, int ch)
{
	while(SDSTAT&0x10030); // 等待传输结束

	SD0R = (u32)src;
	SD0W = (u32)dst;
	SD0C = size;
	SD0AD = (((u32)dst&0x00f00000)==0) ? 0x102 : 0x101;
	SD0MD = 0x07;
	SD0EN = 0x101;
}

#endif

/**********************************************************/

static int rf_async;                   // a read_file_start() read not yet seen done by read_file_poll()

// Wait for a read_file_start() read still going (its result is dropped). Its owner may have
// left it (image_zoom() when its picture's no longer wanted), and a new command written while
// the MCU is busy is lost: SS_CMD is cleared when the first one is done. Not SS_CMD itself:
// the MCU never clears it for SSCMD_STARTUP or SSCMD_SELECT.
void mcu_finish(void)
{
	if(rf_async){
		while(SS_CMD)
			;
		rf_async = 0;
	}
}


// The same without waiting: 0 while such a read is still going. For loaders that just try again
// later, so the screen keeps moving meanwhile.
int mcu_idle(void)
{
	if(rf_async && SS_CMD)
		return 0;
	rf_async = 0;
	return 1;
}


// Start an SSCMD_FILERD without waiting: `size` bytes of `name` from `offset` into cartridge
// SDRAM at `addr` (a 0x22xxxxxx address). Poll with read_file_poll(). One MCU request at a
// time: the carousel's cover loader and the video player take turns.
void read_file_start(char *name, u32 offset, u32 size, u32 addr)
{
	mcu_finish();
	LE32W((void*)(TMPBUFF_ADDR+0x00), offset);
	LE32W((void*)(TMPBUFF_ADDR+0x04), size);
	LE32W((void*)(TMPBUFF_ADDR+0x08), addr & 0x0fffffff);
	strcpy((char*)(TMPBUFF_ADDR+0x10), name);

	SS_ARG = 0;
	SS_CMD = SSCMD_FILERD;
	rf_async = 1;
}


// -2 while the MCU is still reading, else the bytes read (<0: error).
int read_file_poll(void)
{
	if(SS_CMD)
		return -2;
	rf_async = 0;

	int retv = (short)SS_ARG;
	if(retv<0)
		return retv;
	return LE32((void*)(TMPBUFF_ADDR+0x04));
}


int read_file (char *name, int offset, int size, void *buf)
{
	mcu_finish();
	LE32W((void*)(TMPBUFF_ADDR+0x00), offset);
	LE32W((void*)(TMPBUFF_ADDR+0x04), size);
	strcpy((void*)(TMPBUFF_ADDR+0x10), name);

	u32 bus_addr = (u32)buf & 0x0fffffff;
	if(bus_addr>=0x02000000 && bus_addr<0x03000000){
		// buf位于MCU和SS可以直接访问的空间内。
		LE32W((void*)(TMPBUFF_ADDR+0x08), bus_addr);
	}else{
		// buf不可直接访问，必须中转。
		LE32W((void*)(TMPBUFF_ADDR+0x08), TMPBUFF_ADDR+0x0100);
	}


	SS_ARG = 0;
	SS_CMD = SSCMD_FILERD;
	while(SS_CMD);

	int retv = (signed short)SS_ARG;
	if(retv<0)
		return retv;

	size = LE32((void*)(TMPBUFF_ADDR+0x04));
	if(bus_addr<0x02000000 || bus_addr>=0x03000000){
		memcpy(buf, (void*)(TMPBUFF_ADDR+0x0100), size);
	}

	return size;
}


int write_file(char *name, int offset, int size, void *buf)
{
	mcu_finish();
	LE32W((void*)(TMPBUFF_ADDR), offset);
	LE32W((void*)(TMPBUFF_ADDR+0x04), size);
	strcpy((void*)(TMPBUFF_ADDR+0x10), name);

	u32 bus_addr = (u32)buf & 0x0fffffff;
	if(bus_addr>=0x02000000 && bus_addr<0x03000000){
		// buf位于MCU和SS可以直接访问的空间内。
		LE32W((void*)(TMPBUFF_ADDR+0x08), bus_addr);
	}else{
		// buf不可直接访问，必须中转。
		LE32W((void*)(TMPBUFF_ADDR+0x08), TMPBUFF_ADDR+0x0100);
		memcpy((void*)(TMPBUFF_ADDR+0x0100), buf, size);
	}


	SS_ARG = 0;
	SS_CMD = SSCMD_FILEWR;
	while(SS_CMD);

	int retv = (signed short)SS_ARG;
	if(retv<0)
		return retv;

	size = LE32((void*)(TMPBUFF_ADDR+0x04));
	return size;
}


/**********************************************************/


static u16 mksum(u32 addr)
{
	return (addr>>16) + addr;
}


int mem_test(int size)
{
	u32 addr0 = 0x22400000;
	u32 addr1 = 0x22600000;
	u16 rd, sum;
	int i;
	
	for(i=0; i<size; i++){
		*(u16*)(addr0) = mksum(addr0);
		addr0 += 2;
		*(u16*)(addr1) = mksum(addr1);
		addr1 += 2;
	}

	for(i=0; i<size; i++){
		addr0 -= 2;
		sum = mksum(addr0);
		rd  = *(u16*)(addr0);
		if(sum!=rd){
			printk("Mismatch0 at %08x! read=%08x calc=%08x\n", addr0, rd, sum);
			return -1;
		}
		*(u16*)(addr0) = ~sum;

		addr1 -= 2;
		sum = mksum(addr1);
		rd  = *(u16*)(addr1);
		if(sum!=rd){
			printk("Mismatch1 at %08x! read=%08x calc=%08x\n", addr1, rd, sum);
			return -2;
		}
		*(u16*)(addr1) = ~sum;
	}

	for(i=0; i<size; i++){
		sum = ~mksum(addr0);
		rd  = *(u16*)(addr0);
		if(sum!=rd){
			printk("Mismatch2 at %08x! read=%08x calc=%08x\n", addr0, rd, sum);
			return -3;
		}
		addr0 += 2;

		sum = ~mksum(addr1);
		rd  = *(u16*)(addr1);
		if(sum!=rd){
			printk("Mismatch3 at %08x! read=%08x calc=%08x\n", addr1, rd, sum);
			return -4;
		}
		addr1 += 2;
	}

	return 0;
}


/**********************************************************/

static int last_w, last_h, last_f;
static int cover_top = 1;
static int cover_x = -1, cover_y;   // cover position set by the menu; -1 = where the MCU says

void set_cover_pos(int x, int y)
{
	cover_x = x;
	cover_y = y;
}


void gif_timer(void)
{
	if((TVSTAT&0x0008)==0)
		return;

	int gif_flag = *(u8*)0x22400000;
	if(gif_flag){
		u8 *dst = (u8*)(VDP2_VRAM+0x20000);
		u8 *src = (u8*)(0x22401000);
		int src_llen = (gif_flag>=3)? 128 : 512;

		int img_w = LE16((u8*)0x22400004);
		int img_h = LE16((u8*)0x22400006);
		int img_x = (short)LE16((u8*)0x22400008);
		int img_y = (short)LE16((u8*)0x2240000a);
		int adj_x = (short)LE16((u8*)0x2240000c);
		int adj_y = (short)LE16((u8*)0x2240000e);
		if(gif_flag>=3 && cover_x>=0){
			adj_x = cover_x;
			adj_y = cover_y;
		}
		//printk("img: (%d,%d) %dx%d\n", img_x, img_y, img_w, img_h);

		//if( (last_f!=gif_flag) ){
		//	printk("gflag: %d\n", gif_flag);
		//}
		if( (last_f!=gif_flag) || (gif_flag>=3 && (last_w>img_w || last_h>img_h)) ){
			memset(dst, 0, 240*512);
		}
		last_f = gif_flag;
		last_w = img_w;
		last_h = img_h;

		src += img_y*src_llen+img_x;

		img_x += adj_x;
		if(img_x<0){
			src -= img_x;
			img_w += img_x;
			img_x = 0;
		}
		if(img_x+img_w>fbw){
			img_w = fbw-img_x;
		}

		img_y += adj_y;
		if(img_y<0){
			src -= img_y*512;
			img_h += img_y;
			img_y = 0;
		}
		if(img_y+img_h>fbh){
			img_h = fbh-img_y;
		}

#if 1
		if(cover_top){
			if(gif_flag==3){
				PRINA = 0x0706;
				CCCTL = 0x0000;
				BGON  = 0x0203;
				vdp2_win0(1, 1, img_x, img_y, img_x+img_w-1, img_y+img_h-1);
			}else{
				vdp2_win0(-1, 0, 0, 0, 0, 0);
				PRINA = 0x0707;
				CCCTL = 0x0002;
				BGON  = 0x0003;
			}
		}
#endif

		dst += img_y*512+img_x;

		//int start = get_timer();
		for(int y=0; y<img_h; y++){
			scu_dmemcpy(dst, src, img_w, 2);
			dst += 512;
			src += src_llen;
		}
		//int end = get_timer();
		//printk("gt: %d ms\n", TICK2MS(end-start));
		*(u8*)0x22400000 = 0;
	}

	int pal_flag = *(u8*)0x22400002;
	if(pal_flag){
		int i;
		u8 *pal = (u8*)0x22400100;
		for(i=0; i<256; i++){
			nbg1_set_cram(i, pal[2], pal[1], pal[0]);
			pal += 4;
		}
		*(u8*)0x22400002 = 0;
	}
}


void change_cover_layer(void)
{
	cover_top ^= 1;

	if(cover_top==0){
		vdp2_win0(-1, 0, 0, 0, 0, 0);
		PRINA = 0x0707;
		CCCTL = 0x0002;
		BGON  = 0x0003;
	}else if(last_f==3){
		PRINA = 0x0706;
		CCCTL = 0x0000;
		BGON  = 0x0203;
		int x = (cover_x>=0)? cover_x : 176;
		int y = (cover_x>=0)? cover_y : (last_h>128)? 24 : 88;
		vdp2_win0(1, 1, x, y, x+last_w-1, y+last_h-1);
	}
}

/**********************************************************/


char *menu_str[] = {
	"Select Game",
	"System CD Player",
	"Load Game Disc",
	"Load Binary",
};
int menu_str_nr = sizeof(menu_str)/sizeof(char*);
char *update_str = "Firmware Update";
int update_index;

MENU_DESC main_menu;


// The BIOS's CD player on the Saturn's own drive (the boot menu's System CD Player, the main
// menu's CD Player), with system saves. B in it (game_load.c cdp_check()) comes back to the main
// menu, on the tile it was opened from: home_run() left it in RETURN_REC.category.
static void system_cdplayer(void)
{
	RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;

	ret->magic = 0;
	ret->back = RETURN_HOME;
	ret->game = -1;
	cdblock_on(0);
	use_sys_bup = 1;
	use_sys_load = 1;
	screen_boot_reset();
	my_cdplayer();
}


int main_handle(int ctrl)
{
	int index = main_menu.current;

	if(menu_default(&main_menu, ctrl))
		return 0;

	// B: back to the main menu (home.c)
	if(BUTTON_DOWN(ctrl, PAD_B))
		return MENU_EXIT;

	// A or C opens an item. Z on "Load Game Disc" boots it with the system saves.
	int sys_save = BUTTON_DOWN(ctrl, PAD_Z) && index==2;
	if(!BUTTON_DOWN(ctrl, PAD_A) && !BUTTON_DOWN(ctrl, PAD_C) && !sys_save)
		return 0;

	if(index==0){
		select_category();
		return MENU_RESTART;
	}else if(index==1){
		system_cdplayer();
		return MENU_RESTART;
	}else if(index==2){
		int type = 4;
		menu_status(&main_menu, "Checking disc...");
		cdblock_on(1);
		//int retv = cdblock_check();
		int retv = jhl_auth_hack(100000);
		if(retv<0){
			menu_status(&main_menu, "No disc found!");
			cdblock_off();
			return 0;
		}else if(retv==1){
			// 是Audio CD
			use_sys_bup = 1;
			use_sys_load = 1;
			screen_boot_reset();
			my_cdplayer();
		}else if(retv==2){
			type = 2;
		}else if(retv==3){
			// 是刻录游戏CD
			retv = jhl_auth_hack(100000);
			if(retv!=2){
				char buf[64];
				sprintf(buf, "Not a game disc! %d", retv);
				menu_status(&main_menu, buf);
				cdblock_off();
				return 0;
			}
			type = 2;
		}else if(retv!=4){
			// 是数据CD
			char buf[64];
			sprintf(buf, "Not a game disc! %d", retv);
			menu_status(&main_menu, buf);
			cdblock_off();
			return 0;
		}

		// 停止正在播放的背景音乐。
		SS_ARG = 0xffff;
		SS_CMD = SSCMD_LOADDISC;

		menu_status(&main_menu, "Starting game...");
		((RETURN_REC*)RETURN_ADDR)->magic = 0;     // A+B+C+Start: back to this menu
		if(sys_save){
			type |= 0x80;
		}
		screen_fade(1);
		screen_boot_reset();
		retv = bios_cd_cmd(type);
		if(retv){
			char buf[40];
			screen_boot_restore();
			draw_menu_frame(&main_menu);
			sprintf(buf, "Game start failed! %d", retv);
			menu_status(&main_menu, buf);
			cdblock_off();
		}
		return 0;
	}else if(index==3){
		select_bins();
		return MENU_RESTART;
	}else if(index==update_index){
		menu_status(&main_menu, "Updating... Do not power off!");
		SS_ARG = 0;
		SS_CMD = SSCMD_UPDATE;
		while(SS_CMD);
		if(SS_ARG){
			menu_status(&main_menu, "Update failed!");
		}else{
			menu_status(&main_menu, "Update done! Please power cycle.");
		}
		while(1);
	}

	return 0;
}



int check_update(void)
{
	SS_ARG = 0;
	SS_CMD = SSCMD_CHECK;
	while(SS_CMD);

	printk("check_update: %02x\n", SS_ARG);
	return SS_ARG;
}


static char ver_buf[64];

void menu_init(void)
{
	int i;

	nbg1_on();

	memset(&main_menu, 0, sizeof(main_menu));
	strcpy(main_menu.title, "SAROO Boot Menu");

	for(i=0; i<menu_str_nr; i++){
		add_menu_item(&main_menu, menu_str[i]);
	}
	if(check_update()){
		add_menu_item(&main_menu, update_str);
		update_index = i;
	}

	main_menu.handle = main_handle;

	sprintf(ver_buf, "MCU:%06x        SS:%06x        FPGA:%02x", mcu_ver&0xffffff, get_build_date()&0xffffff, SS_VER&0xff);
	main_menu.version = ver_buf;

	reset_timer();
	menu_run(&main_menu);
}


/**********************************************************/

// Sega Saturn 1.00J : BTR_1.00D1940921  0
// Victor Saturn 1.00: BTR_1.00DJ941018  1
//
// Sega Saturn 1.00a : BTR_1.000U941115  2  40417:f4
// Sega Saturn 1.01a : BTR_1.000U941115  3  40417:54
// Samsung Saturn    : BTR_1.000U941115  4  40417:84
//
// Sega Saturn 1.01J : BTR_1.0191941228  5
// V-Saturn    1.01J : BTR_1.019J950703  6
// HI-Saturn   1.01J : BTR_1.019H950130  7
// HI-Saturn   1.02J : BTR_1.020H950519  8
// HI-Saturn   1.03  : BTRF1.030H950720  9
//
// Sega Saturn 1.003 : BTRD1.0032941012  10
//


static char *bvstr[12] = {"0D1","0DJ","00U","00U","00U","191","19J","19H","20H","30H","032",};

void detect_bios_type(void)
{
	int i;
	char *bv = (char*)0x0807;

	for(i=0; i<11; i++){
		if(strncmp(bv, bvstr[i], 3)==0){
			bios_type = i;
			break;
		}
	}
	if(i==11){
		bios_type = BIOS_UNKNOW;
		return;
	}

	if(bios_type==BIOS_100A){
		if(*(u8*)(0x40417)==0x54){
			bios_type = BIOS_101A;
		}else if(*(u8*)(0x40417)==0x84){
			bios_type = BIOS_SAMS;
		}
	}
}


/**********************************************************/


// The menu's game index for a group name (the folder cut at " (Disc "): the Achievements app's
// key for a game, for the video snaps. -1 when no game has it. The folder names alone (IMGINFO):
// list_group_name() reads list_info[], which only the game screens fill, and since the menu
// starts on the main menu an app can run first (2026-10-29: the Played page froze after a
// power-on, its clip's lookup following SDRAM's junk); it gives gameinfo's titles too.
static int list_find_group(char *group)
{
	int i, n = list_count(), len = strlen(group);

	for(i=0; i<n; i++){
		char *f = list_name(i);
		if(strncmp(f, group, len)==0 && (f[len]==0 || strncmp(f+len, " (Disc ", 7)==0))
			return i;
	}
	return -1;
}


// An app asks for the game screens on game `index`'s case (the Achievements app's "Navigate to
// this game", API v4, devdocs/14): the return record set as a game's launch sets it, plus the
// game, and the menu started again: _main() resumes the list's category, select_game() opens
// the grid on the game and the grid opens its box (grid_open()). Doesn't return.
static void open_game(int index)
{
	RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;

	mcu_finish();
	screen_fade(1);
	ret->magic = RETURN_MAGIC;
	ret->category = list_category();
	ret->back = RETURN_GAME;
	ret->game = index;
	((void (*)(void))0x02000f00)();          // start (crt0.S): .bss cleared, _main()
}


// Apps (app_api.h): the menu's services, handed to an app when it starts (app_run(), home.c).
static const APP_API app_api = {
	APP_API_VERSION, 208496,
	read_file, read_file_start, read_file_poll, conio_getc, get_timer,
	menu_draw_string, text_width, put_box, put_rect, put_hline,
	theme_rgb, theme_backdrop, theme_tick, screen_fade, sfx_play,
	controls_popup, choice_popup, toast_show, toast_tick, toast_off,
	snprintf, app_exit, sfx_init,
	// v2 (2026-10-26, the profiles app): writing files, VDP1
	write_file, car_vdp1_on, carousel_reset, vdp1_list_free, vdp1_quad, vdp1_list_end,
	vdp1_upload, vdp1_pump, vdp1_flush, frame_new, mcu_finish,
	// v3 (2026-10-27, the Achievements app's panel): the video snaps
	list_find_group, video_select, video_tick, video_busy, video_frame, video_to_sprite,
	video_hide, video_wait,
	// v4 (2026-10-27, the Achievements app's Z): the game screens opened on a game's case
	open_game,
	// v5 (2026-10-27, the profiles app's names that slide with its tiles): text into a texture
	tex_draw_string,
};


// An app is done: start the menu again (as after a game: .data restored, the MCU's start-up
// again), on the main menu, on the app's tile (RETURN_REC.category holds it).
void app_exit(void)
{
	RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;

	screen_fade(1);
	ret->magic = 0;
	ret->back = RETURN_HOME;
	ret->game = -1;
	((void (*)(void))0x02000f00)();          // start (crt0.S): .bss cleared, _main()
}


// .data as ssfirm.bin has it. The MCU loads the image only at power-on, so after a game (or the
// Reset button) the menu would start with the values its last run left in .data: the first start
// keeps a copy (data_fresh still set), every later one puts it back.
// The first start is also the one sure sign of a power-on, and the SDRAM records meant to go
// with the power (the user signed in, where a game came from) are blanked then: SDRAM keeps its
// bits for seconds after a quick flip of the switch, and the last user came back signed in with
// no passcode asked (2026-11-01).
#define DATA_FRESH 0x46524553                // "FRES"
static u32 data_fresh = DATA_FRESH;

static void data_restore(void)
{
	extern u8 _data_start[], _data_end[];      // ldscript's __data_start, __data_end
	int len = _data_end - _data_start;
	int fresh = (data_fresh==DATA_FRESH);

	if(len<=DATA_COPY_MAX){
		if(fresh)
			memcpy((void*)DATA_COPY_ADDR, _data_start, len);
		else
			memcpy(_data_start, (void*)DATA_COPY_ADDR, len);
	}
	data_fresh = 0;
	if(fresh){
		RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;
		ret->magic = 0;                        // (a game, an app: not after a power-on)
		ret->back = 0;
		profile_power_on();
	}
}


/**********************************************************/


int _main(void)
{
	data_restore();
	reset_timer();

	// Back from a game by A+B+C+Start: its game list (resume_games()), else the menu
	RETURN_REC *ret = (RETURN_REC*)RETURN_ADDR;
	int resume = (ret->back==RETURN_GAME && ret->magic==RETURN_MAGIC)? ret->category : -2;
	int from_game = (ret->back==RETURN_GAME);                    // (a disc from the Boot Menu too)
	int to_home = (ret->back==RETURN_HOME)? ret->category+1 : 0;   // from an app: its tile, +1
	int open = (resume>=-1)? ret->game : -1;                     // open_game(): its case to open
	ret->back = 0;
	ret->magic = 0;
	ret->game = -1;

	// EFSDL/EFPAN for CDDA
	*(u8* )(0x25b00217) =  0xc0;
	*(u8* )(0x25b00237) =  0xc0;
	// Master Volume
	*(u16*)(0x25b00400) =  0x020f;

	detect_bios_type();

	// (A game's CD audio still playing after A+B+C+Start: the MCU stops it on STARTUP. LOADDISC
	// with 0xffff, sent here before, didn't: load_disc() returns before it unloads anything.)
	SS_ARG = 0;
	SS_CMD = SSCMD_STARTUP;


	conio_init();
	pad_init();

	printk("    SRAOOO start!\n");

#ifdef PAD_DEBUG
	memset((void*)VDP2_VRAM, 0, 512*240);
	pad_debug();
#endif

	mcu_ver = LE32((void*)(SYSINFO_ADDR+0x00));
	debug_flag = LE32((void*)(SYSINFO_ADDR+0x08));

	// restore bios function
	*(u32*)(0x06000288) = 0x000018a8;  // bios_loadcd_boot
	*(u32*)(0x0600028c) = 0x00001874;  // bios_loadcd_readip
	*(u32*)(0x0600029c) = 0x00001904;  // bios_loadcd_init
	*(u32*)(0x060002dc) = *(u32*)(0x2000111c);

	*(u32*)(0x02000f04) =  (u32)cdc_read_sector;
	*(u32*)(0x02000f08) =  (u32)read_file;
	*(u32*)(0x02000f0c) =  (u32)write_file;
	*(u32*)(0x02000f24) =  (u32)conio_getc;
	*(u32*)(0x02000f30) =  (u32)bios_cd_cmd;
	*(u32*)(0x02000f34) =  (u32)page_update;
	*(u32*)(0x02000f38) =  (u32)sci_init;
	*(u32*)(0x02000f3c) =  (u32)printk;
	APP_API_SLOT = (u32)&app_api;

	sys_bup_init = (void*)*(u32*)(0x20000958);

	if(debug_flag&0x0001){
		// sci_putc
		sci_init();
		printk("\n\nSAROOO Serial Monitor Start!\n");
		printk("   MCU ver: %08x\n", mcu_ver);
		printk("    SS ver: %08x\n", get_build_date());
		printk("  FPGA ver: %08x\n", SS_VER);
		printk(" bios_type: %d\n", bios_type);
	}else if(debug_flag&0x0004){
		printk_putc = conio_putc;
	}else if(debug_flag&0x0008){
		// output to mcu
		to_stm32 = 1;
	}else{
		printk_putc = NULL;
	}

	cdblock_off();

	// The main menu first (since 2026-10-27; the game screens until then), and after the
	// profiles app's choice. Back from a game by A+B+C+Start, the game screens, where they were.
	// The boot menu straight away when a firmware update waits (it's offered there); B there,
	// the main menu.
	// (Don't wait for SS_CMD to clear after SSCMD_STARTUP: the MCU never clears it for that
	// command. It handles commands in turn, so once SSCMD_CHECK is answered STARTUP is done and
	// the game list is there.)
	int boot = check_update();
	nbg1_on();
	reset_timer();
	// Profiles (profile.c): with them on, the user chosen at power-up by the profiles app (it
	// ends in app_exit(): the menu starts again here, its choice in PROFILE_REC); without the
	// app on the card, the admin. Then the MCU's save files and status.txt from the user's folder.
	// The MCU's background-GIF decoder (STARTUP starts it) makes its card reads into SDRAM
	// fail: stopped first, as select_game() and spin_load() do (2026-10-26: profiles.txt or
	// the app read -1 at a power-up, and the menu went on as if there were no profiles).
	mcu_finish();
	SS_ARG = 0xffff;
	SS_CMD = SSCMD_LOADDISC;
	while(SS_CMD);
	if(profile_init() && app_run(PROFILE_APP, -1)<0)
		profile_default();
	profile_apply();
	list_filter_hidden();                  // (the start-up's list, for a non-admin: the main menu
	                                       // and an app see it before a game screen filters it)
	if(resume>=-1){
		game_open_request(open);
		resume_games(resume);
	}
	else if(to_home)
		home_select(to_home-1);            // back from an app: the main menu, on its tile
	else if(from_game && !boot)
		select_category();                 // a game not from the game screens' list
	while(1){
		int r = (boot)? HOME_BOOT : home_run();
		if(r==HOME_GAMES){
			select_category();
			continue;
		}
		if(r==HOME_CDPLAYER)
			system_cdplayer();
		boot = 0;
		menu_init();
	}

	return 0;
}




#include "main.h"
#include "smpc.h"
#include "vdp2.h"


/**********************************************************/

static int (*cdp_boot_game)(void);
static int sk0, sk1;
static int bios_ver;
static int disc_type;


void (*sys_bup_init)(u8*, u8*, void*);
int use_sys_load = 0;

static void (*orig_func)(void);

int my_bios_loadcd_read(void);
int my_bios_loadcd_init(void);


/**********************************************************/


static int ipstat = -1;


static int cdp_auth(void)
{
	if(ipstat<0){
		ipstat = 0;
	}

	int cdstat = (CR1>>8)&0x0f;
	printk("cdp_auth: ipstat=%d  cdstat=%02x\n", ipstat, cdstat);

	if(cdstat==STATUS_OPEN || cdstat==STATUS_NODISC){
		// 开盖了
		return -2;
	}
	if(cdstat>=STATUS_RETRY){
		// 发生错误，复位重试
		ipstat = 0;
	}

	if(ipstat==0){
		// 复位cdblock
		cdblock_off();
		cdblock_on(0);
		ipstat = 1;
	}else if(ipstat==1){
		// 等待cdblock进入工作状态
		if(cdstat==STATUS_PAUSE){
			my_bios_loadcd_init();
			ipstat = 2;
		}
	}else if(ipstat==2){
		// 等待reset_selector完成
		if(cdstat==STATUS_PAUSE){
			ipstat = 3;
		}
	}else if(ipstat>=3 && ipstat<11){
		// 执行伪认证，重试8次
		int retv = jhl_auth_hack(100000);
		if(retv==2){
			ipstat = 12;
		}else{
			ipstat += 1;
		}
	}else if(ipstat==11){
		// 认证失败
		ipstat = 0;
		return -1;
	}else if(ipstat>=12 && ipstat<16){
		// 读IP，重试4次
		int retv = my_bios_loadcd_read();
		if(retv==0){
			ipstat = 0;
			return 0;
		}
		ipstat += 1;
	}else{
		// 读IP失败
		ipstat = 0;
		return -2;
	}

	return 1;
}


/**********************************************************/


// Back to the menu from the CD player (START on a disc, B anywhere): it starts again, where
// RETURN_REC says (whoever opened the player set it). An INTBACK the BIOS left waiting for its
// continue is broken off first, as pad_read() does.
static void cdp_exit(void)
{
	void (*go)(void) = (void*)(0x02000f00);

	IREG0 = 0x40;
	go();
}


static u32 *key_tbl;        // the player's table entry hooked to cdp_hook()


// The player's key handler: it runs when the player boots a disc (to see whether START, A or C
// did it), not every frame. On hardware it never ran in the player (2026-10-26, BIOS 1.01J).
static void cdp_hook(void)
{
	sk0 = *(u16*)0x06020232;
	sk1 = *(u16*)0x06020236;
	orig_func();
}


// B in the player's key words: back to the menu. Only while its table still has the hook
// (cdp_hook()): a game booted from the Saturn's drive gets here too, and its RAM is there then.
// cdp_off: a disc is booting (cdp_boot(), cdp_sysboot()): the hooks stay in the BIOS's vectors
// for the game, so from then on they only pass calls on.
static int cdp_off;

static void cdp_check(void)
{
	if(cdp_off)
		return;
	if(((*(u16*)0x06020232 | *(u16*)0x06020236) & PAD_B) && key_tbl && *key_tbl==(u32)cdp_hook)
		cdp_exit();
}


// The player's VBlank handlers (user interrupts, plain functions the BIOS calls), wrapped as it
// sets them with SYS_SETUINT (0x06000300): a check of B every frame. This is what sees B (on
// hardware, 2026-10-26: both handlers wrapped, ~120 calls a second).
static void (*orig_0300)(int, void*);
static void (*vbl_orig[2])(void);

static void vbl_in(void)
{
	cdp_check();
	vbl_orig[0]();
}

static void vbl_out(void)
{
	cdp_check();
	vbl_orig[1]();
}

static void my_0300(int num, void *func)
{
	if((num==0x40 || num==0x41) && func && !cdp_off){
		vbl_orig[num-0x40] = func;
		func = (num==0x40)? (void*)vbl_in : (void*)vbl_out;
	}
	orig_0300(num, func);
}


// The player's key handler, by BIOS: its table entry and what the BIOS has there.
static const u32 getkey_tbl[][2] = {
	{0x0604cd18, 0x0604406c},   // 1.00
	{0x0604ccf4, 0x0604406c},   // V-Saturn 1.00
	{0x0604d8e0, 0x06044204},   // 1.01
	{0x0604d8b0, 0x06044204},   // V-Saturn 1.01
	{0x0604ecec, 0x06044ae0},   // 1.00a(U)
	{0x0604ed0c, 0x06044ae0},   // 1.01a(U)
	{0x0604ed28, 0x06044ae0},   // Samsung-Saturn
};

static void hook_getkey(void)
{
	int i, n;

	if(bios_ver>1){
		printk("Unkonw BIOS ver!\n");
		return;
	}
	i = (bios_ver==0)? 0 : 2;
	n = (bios_ver==0)? 2 : 7;
	for(; i<n; i++){
		u32 *t = (u32*)getkey_tbl[i][0];
		if(*t==getkey_tbl[i][1]){
			orig_func = (void*)getkey_tbl[i][1];
			*t = (u32)cdp_hook;
			key_tbl = t;
			break;
		}
	}
}


static int cdp_boot(void)
{
	int pad = (sk0)? sk0 : sk1;
	printk("\ncdp_boot! PAD=%04x\n", pad);

	hook_getkey();

	if(pad & PAD_START){
		cdp_exit();
	}

	cdp_off = 1;
	if(pad & PAD_C){
		// SAROO启动，但用系统存档
		bios_cd_cmd(disc_type|0x80);
	}else if(pad & PAD_A){
		// SAROO启动
		bios_cd_cmd(disc_type);
	}
	cdp_off = 0;                           // (back in the player: the disc didn't start)

	return 0;
}


// The player on the Saturn's drive boots a disc itself (the BIOS's own routine, which this
// passes the call on to): the hooks go quiet first.
static int cdp_sysboot(int a, int b, int c, int d)
{
	cdp_off = 1;
	return ((int (*)(int, int, int, int))cdp_boot_game)(a, b, c, d);
}



static int cdp_read_ip(void)
{
	if(debug_flag&1)
		sci_init();
	hook_getkey();

	printk("\ncdp_read_ip!\n");

	if(disc_type==0){
		// SAROO ISO
		int (*go)(void) = (void*)0x1874;
		int status = go();
		if((status==-8)||(status==-4)){
			status = 0;
		}
		return status;
	}else{
		// 光盘
		return cdp_auth();
	}
}


static int cdp_init(void)
{
	printk("\ncdp_init! HIRQ=%04x STAT=%04x\n", HIRQ, CR1);

	if(disc_type==0){
		int (*go)() = (void*)0x1904;
		return go();
	}

	if(HIRQ&HIRQ_DCHG){
		ipstat = 0;
	}else{
		ipstat = 12;
	}

	return 0;
}


/**********************************************************/


static void (*orig_0344)(int, int);

// The BIOS's SYS_CHGSCUIM, which the player calls: the key hook put in once its code is there,
// and B checked here too (cdp_hook() may run only when it boots a disc).
static void my_0344(int and, int or)
{
	if(!cdp_off){
		cdp_check();
		hook_getkey();
	}
	orig_0344(and, or);
}


// 调用04c8的代码必须在内部RAM中运行。
static void _call_04c8(void)
{
	void (*go)(void) = (void*)(0x04c8);
	go();
	*(u32*)(0x25fe00b0) = 0x38803880;
}

void my_cdplayer(void)
{
	void (*go)(int);

	if(debug_flag&1) sci_init();
	printk("\nLoad my multiPlayer ...\n");


	*(u8*)(0xfffffe92)  =  0x10;
	*(u8*)(0xfffffe92)  =  0x1;

	*(u32*)(0xffffff40) = 0x00;
	*(u32*)(0xffffff44) = 0x00;
	*(u16*)(0xffffff48) = 0x00;
	*(u32*)(0xffffff60) = 0x00;
	*(u32*)(0xffffff64) = 0x00;
	*(u16*)(0xffffff68) = 0x00;	
	*(u32*)(0xffffff70) = 0x00;
	*(u32*)(0xffffff74) = 0x00;
	*(u16*)(0xffffff78) = 0x00;	

	*(u8*)(0xfffffe71)  =  0x0;
	*(u8*)(0xfffffe72)  =  0x0;

	*(u32*)(0xffffff80) = 0x00;	
	*(u32*)(0xffffff84) = 0x00;	
	*(u32*)(0xffffff88) = 0x01;	
	*(u32*)(0xffffff8c) = 0x00;	
	*(u32*)(0xffffff90) = 0x00;	
	*(u32*)(0xffffff94) = 0x00;	
	*(u32*)(0xffffff98) = 0x01;	
	*(u32*)(0xffffff9c) = 0x00;	

	*(u32*)(0xffffff08) = 0x00;
	*(u32*)(0xffffffb0) = 0x00;

	go = (void*)*(u32*)(0x060002dc);
	go(3);


	*(u32*)(0x06000348) = 0xffffffff;

	memcpy((u8*)0x00280000, _call_04c8, 64);
	go = (void*)0x00280000;
	go(0);

	if(debug_flag&1) sci_init();
	*(u32*)(0xffffffb0) = 0;
	*(u8 *)(0x2010001f) = 0x1a;

	memset((u8*)0x0600a000, 0, 0xf6000);
	memset((u8*)0x06000c00, 0, 0x09400);
	memset((u8*)0x06000b00, 0, 0x00100);
	memcpy((u8*)0x06000000, (u8*)0x20000600, 0x0210);
	memcpy((u8*)0x06000220, (u8*)0x20000820, 0x08e0);
	memcpy((u8*)0x06001100, (u8*)0x20001100, 0x0700);
	memcpy((u8*)0x060002c0, (u8*)0x20001100, 0x0020);

	*(u32*)(0x06000358) = (u32)bup_init;

	u32 *boot = NULL;
	if(*(u32*)(0x06001340)==0x18a8){
		// 1.00
		bios_ver = 0;
		boot = (u32*)0x06001340;
	}else if(*(u32*)(0x0600134c)==0x18a8){
		// 1.01 1.02
		bios_ver = 1;
		boot = (u32*)0x0600134c;
	}else if(*(u32*)(0x060013d8)==0x19b8){
		// 1.03
		bios_ver = 2;
		boot = (u32*)0x060013d8;
	}
	key_tbl = NULL;
	cdp_off = 0;
	int keys = use_sys_load==0 || (boot && bios_ver<2);
	if(boot){
		cdp_boot_game = (void*)boot[0];
		if(use_sys_load==0){
			boot[0] = (u32)cdp_boot;
			boot[1] = (u32)cdp_read_ip;
			boot[2] = (u32)cdp_init;
		}else if(keys){
			boot[0] = (u32)cdp_sysboot;
		}
	}

	// The player's key reads hooked (cdp_hook(): B leaves it), on the Saturn's own drive too
	// (use_sys_load) where hook_getkey() knows the BIOS.
	if(keys){
		orig_0344 = (void*)*(u32*)(0x06000344);
		*(u32*)(0x06000344) = (u32)my_0344;
		orig_0300 = (void*)*(u32*)(0x06000300);
		*(u32*)(0x06000300) = (u32)my_0300;
	}

	*(u32*)(0x06000234) = 0x02ac;
	*(u32*)(0x06000238) = 0x02bc;
	*(u32*)(0x0600023c) = 0x0350;
	*(u32*)(0x06000328) = 0x04c8;
	*(u32*)(0x0600024c) = 0x4843444d;

	go = (void*)0x06000680;
	go(0);
}


/**********************************************************/


int my_bios_loadcd_init(void)
{
	printk("\nmy_bios_loadcd_init!\n");

	*(u32*)(0x06000278) = 0;
	*(u32*)(0x0600027c) = 0;

	cdc_abort_file();
	cdc_end_trans(NULL);
	cdc_reset_selector(0xfc, 0);
	cdc_set_size(0);

	// This is needed for Yabause: Clear the diskChange flag.
	int status;
	cdc_get_hwinfo(&status);

	return 0;
}


int my_bios_loadcd_read(void)
{
	int status, tm;
	u8 *sbuf = (u8*)0x06002000;
	char ipstr[64];

	printk("\nmy_bios_loadcd_read!\n");

	cdc_reset_selector(0, 0);
	cdc_cddev_connect(0);
	cdc_play_fad(0, 150, 16);

	HIRQ = 0x0f00;
	tm = 10000000;
	while(tm){
		if(HIRQ&HIRQ_PEND)
			break;
		tm -= 1;
	}
	if(tm==0){
		printk("  PLAY timeout! HIRQ=%04x CR1=%04x\n", HIRQ, CR1);
		cdc_dump(10000000);
		return -1;
	}

	cdc_get_del_data(0, 0, 16);
	cdc_trans_data(sbuf, 2048*16);
	cdc_end_trans(&status);

	if(strncmp("SEGA SEGASATURN ", (char*)0x06002000, 16)){
		printk("Not a gamedisc!\n");
		return -2;
	}

	if(bios_type<=BIOS_100V){
		// 1.00j and V-Saturn 1.00
		*(u16*)(0x06000380) = 1;
	}else{
		*(u16*)(0x060003a0) = 1;
	}

	memcpy(ipstr, (u8*)0x06002020, 16);
	ipstr[16] = 0;
	printk("\nLoad game: %s\n", ipstr);
	memcpy(ipstr, (u8*)0x06002060, 32);
	ipstr[32] = 0;
	printk("  %s\n\n", ipstr);

	return 0;
}


static u16 code_06b8[10] = {
	0xd102, // mov.l #0x25fe00b0, r1
	0xd203, // mov.l #0x38803880, r2
	0x2122, // mov.l r2, @r1
	0xd103, // mov.l next_call, r1
	0x412b, // jmp   @r1
	0x4f26, // lds.l @r15+, pr
	0x25fe,0x00b0,
	0x3880,0x3880,
	// 060006cc: .long next_call
};


static void my_06b0(void)
{
	if(debug_flag&1) sci_init();
	printk("\nbios_set_clock_speed(%d)!\n", *(u32*)(0x06000324));

	void (*go)(void) = (void*)0x1800;
	go();

	*(u32*)(0x25fe00b0) = 0x38803880;

	SF = 1;
	COMREG = 0x19;
	while(SF&1);
}


static void read_1st(void)
{
	printk("Read main ...\n");

	void (*go)(void) = (void*) *(u32*)(0x06000284);
	go();

	// A+B+C+Start (the BIOS's "CD player" vector) goes back to the menu. Set before the patches:
	// a ROM-cartridge game's puts the BIOS's back, as its image overwrites the menu's.
	*(u32*)(0x0600026c) = (u32)menu_return_entry;
	patch_game((char*)0x06002020);
	if(need_bup){
		*(u32*)(0x06000358) = (u32)bup_init;
	}
	// The achievements hook, if the MCU left a watch list for this game (devdocs/12)
	ra_hook_install();

	// 有些游戏没有正确初始化VDP1。这里特殊处理一下。
	memset((u8*)0x25c00200, 0x00, 0x80000-0x200);
	for(int i=0; i<0x80000; i+=0x20){
		*(u16*)(0x25c00000+i) = 0x8000;
	}


	// 0x06000320: 0x060006b0  bios_set_clock_speed
	memcpy((u8*)0x060006b8, code_06b8, sizeof(code_06b8));
	*(u32*)(0x060006cc) = (u32)my_06b0;
}


/**********************************************************/
// A+B+C+Start in a game: back to the menu (crt0.S's menu_return_entry gets here, on the menu's
// stack). RETURN_REC.back has the menu open the game list where it was.
//
// It's a system reset (SMPC SYSRES), as the Reset button: the BIOS starts again (the Sega logo)
// and boots the menu from the cartridge, every chip set up as at power-on. With RETURN_FAST, it
// restarts the menu directly instead (no logo): stops what the game left running, gives the BIOS
// its work area back the way my_cdplayer() does, and jumps to start. On hardware that came back
// (after Sega Rally) with the carousel's shelf switch, the grid and the main menu not drawing:
// some state the game leaves that only the BIOS's start resets. Earlier tries also hung (_main()
// waited for SS_CMD after SSCMD_STARTUP, which the MCU never clears) and showed a white screen
// (VDP2's zoom zeroed). Kept for a debug build that finds what's left.
#define RETURN_FAST 0


// An SMPC command without printk (the game's state). The SMPC may be in the middle of the game's
// INTBACK, waiting for CONTINUE: break it if it stays busy.
static void smpc_quiet(int cmd)
{
	int t;

	for(t=0; (SF&0x01) && t<2000000; t++){
		if(t==20000)
			IREG0 = 0x40;
	}
	SF = 0x01;
	COMREG = cmd;
	for(t=0; (SF&0x01) && t<2000000; t++);
}


void menu_return(void)
{
	((RETURN_REC*)RETURN_ADDR)->back = RETURN_GAME;
#if RETURN_FAST
	void (*go)(int);
	int i;

	// the SH-2's cache purged and on; its break, DMA and division units off (as my_cdplayer())
	*(u8*)(0xfffffe92) = 0x10;
	*(u8*)(0xfffffe92) = 0x01;
	*(u32*)(0xffffff40) = 0;  *(u32*)(0xffffff44) = 0;  *(u16*)(0xffffff48) = 0;
	*(u32*)(0xffffff60) = 0;  *(u32*)(0xffffff64) = 0;  *(u16*)(0xffffff68) = 0;
	*(u32*)(0xffffff70) = 0;  *(u32*)(0xffffff74) = 0;  *(u16*)(0xffffff78) = 0;
	*(u8*)(0xfffffe71) = 0;   *(u8*)(0xfffffe72) = 0;
	*(u32*)(0xffffff80) = 0;  *(u32*)(0xffffff84) = 0;  *(u32*)(0xffffff88) = 1;  *(u32*)(0xffffff8c) = 0;
	*(u32*)(0xffffff90) = 0;  *(u32*)(0xffffff94) = 0;  *(u32*)(0xffffff98) = 1;  *(u32*)(0xffffff9c) = 0;
	*(u32*)(0xffffff08) = 0;
	*(u32*)(0xffffffb0) = 0;

	// the slave SH-2 and the sound CPU off (the menu uses neither), the reset button a reset
	smpc_quiet(SSHOFF);
	smpc_quiet(SNDOFF);
	smpc_quiet(RESDISA);

	// SCU: DMA and DSP stopped, interrupts masked and cleared
	*(u32*)(0x25fe0010) = 0;  *(u32*)(0x25fe0030) = 0;  *(u32*)(0x25fe0050) = 0;
	*(u32*)(0x25fe0080) = 0;
	*(u32*)(0x25fe00a0) = 0xbfff;
	*(u32*)(0x25fe00a4) = 0;

	// sound: every slot cleared and keyed off; VDP1 stopped; VDP2's registers cleared (display
	// off: vdp_init() sets what the menu uses), the zoom 1.0 and bank B's access cycles unused
	// as the BIOS leaves them
	for(i=0; i<0x400; i+=2)
		*(volatile u16*)(0x25b00000+i) = 0;
	*(volatile u16*)(0x25b00000) = 0x1000;
	*(volatile u16*)(0x25d00004) = 0;
	*(volatile u16*)(0x25d00000) = 0;
	for(i=0; i<0x120; i+=2)
		*(volatile u16*)(0x25f80000+i) = 0;
	ZMXIN0 = 1;  ZMYIN0 = 1;  ZMXIN1 = 1;  ZMYIN1 = 1;
	CYCB0L = 0xffff;  CYCB0U = 0xffff;  CYCB1L = 0xffff;  CYCB1U = 0xffff;

	// the BIOS: as my_cdplayer() starts the CD player, without starting it
	go = (void*)*(u32*)(0x060002dc);
	go(3);
	*(u32*)(0x06000348) = 0xffffffff;
	memcpy((u8*)0x00280000, _call_04c8, 64);
	go = (void*)0x00280000;
	go(0);
	*(u32*)(0xffffffb0) = 0;
	memset((u8*)0x0600a000, 0, 0xf6000);
	memset((u8*)0x06000c00, 0, 0x09400);
	memset((u8*)0x06000b00, 0, 0x00100);
	memcpy((u8*)0x06000000, (u8*)0x20000600, 0x0210);
	memcpy((u8*)0x06000220, (u8*)0x20000820, 0x08e0);
	memcpy((u8*)0x06001100, (u8*)0x20001100, 0x0700);
	memcpy((u8*)0x060002c0, (u8*)0x20001100, 0x0020);
	__asm__ volatile("ldc %0, vbr" : : "r"(0x06000000));

	((void (*)(void))0x02000f00)();          // start (crt0.S): .bss cleared, _main()
#else
	smpc_quiet(SYSRES);                      // the whole console reset, but the SMPC
	while(1);
#endif
}


/**********************************************************/


int bios_cd_cmd(int type)
{
	int retv, ip_size;

	use_sys_bup = (type&0x80)>>7;
	use_sys_load = 0;
	type &= 0x7f;
	disc_type = type;

	printk("bios_cd_cmd: type=%02x\n", type);

#if 0
	if(type!=2){
		// 0:ISO, 4:光盘
		bios_loadcd_init();
		while(1){
			ip_size = bios_loadcd_read();
			if(ip_size==0x8000)
				break;
		}

		char ipstr[64];

		memcpy(ipstr, (u8*)0x06002020, 16);
		ipstr[16] = 0;
		printk("\nLoad game: %s\n", ipstr);
		memcpy(ipstr, (u8*)0x06002060, 32);
		ipstr[32] = 0;
		printk("  %s\n\n", ipstr);
	}else
#endif
	{
		// 2: 刻录游戏盘
		my_bios_loadcd_init();
		retv = my_bios_loadcd_read();
		if(retv<0){
			if(retv==-2){
				use_sys_load = 1;
				my_cdplayer();
			}
			return retv;
		}

		// emulate bios_loadcd_boot
		*(u32*)(0x06000290) = 3;
		ip_size = bios_loadcd_read();//1912读取ip文件
	}

	if(type>0 && use_sys_bup==0){
		// 光盘游戏。需要通知MCU加载SAVE。
		memcpy((void*)(TMPBUFF_ADDR+0x10), (u8*)0x06002020, 16);
		*(u8*)(TMPBUFF_ADDR+0x20) = 0;

		SS_ARG = 0;
		SS_CMD = SSCMD_LSAVE;
		while(SS_CMD);
	}

	// 模拟执行1A3c()
	// 跳过各种验证
	memcpy((u8*)0x060002a0, (u8*)0x060020e0, 32);
	memcpy((u8*)0x06000c00, (u8*)0x06002000, 256);
	*(u32*)(0x06000254) = 0x6002100;

	// 模拟执行18fe()
	cdc_change_dir(0, 0xffffff);
	cdc_read_file(0, 2, 0);

	*(u32*)(0x06002270) = (u32)read_1st;
	*(u32*)(0x02000f04) = (u32)cdc_read_sector;
	*(u16*)(0x0600220c) = 9;

	int (*go)(void) = (void*)0x18d2;
	retv = go();

	printk("bios_loadcd_boot  retv=%d\n", retv);

	return retv;
}


/**********************************************************/


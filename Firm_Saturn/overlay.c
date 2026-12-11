/*
 * Overlays for the game screens, which have no footer bar: the controls pop-up (Start), the
 * choice pop-up (Settings), toasts for status messages, and the "START: Controls" hint that
 * fades out a few seconds after a screen opens.
 *
 * All of them draw on NBG0 over whatever is there. The pop-ups and toasts don't restore what they
 * covered; their callers redraw (toast_tick() says when). The hint fades by stepping palette
 * entry COL_FADE toward the backdrop, so it never has to be redrawn; it is erased at the end.
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

#define HINT_TEXT     "START: Controls"
#define HINT_Y        223
#define HINT_SHOW_MS  2500
#define HINT_FADE_MS  500

#define TOAST_Y       216
#define TOAST_H       20
#define TOAST_MS      2500

static volatile u32 *cram = (volatile u32*)VDP2_CRAM;

/******************************************************************************/
// Controls pop-up


// A button label as a rounded pill, right-aligned at x_right. Returns its left edge.
static int pill(int x_right, int y, char *label)
{
	int w = text_width(label)+8;
	if(w<15)
		w = 15;
	int x = x_right-w+1;

	put_box(x+1, y, x+w-2, y+14, COL_HINT);
	put_box(x, y+1, x+w-1, y+13, COL_HINT);
	menu_draw_string(x+(w-text_width(label))/2, y-1, (COL_BAR<<4)|COL_HINT, label, x, x+w-1);
	return x;
}


// Show the controls of a screen until Start or B. help: lines of "button<TAB>action". idle is
// called while waiting (the carousel keeps animating), may be NULL. The caller redraws after.
void controls_popup(char *help, void (*idle)(void))
{
	char line[64], text[512];
	int n = 0, lw = 0, aw = 0;
	char *p;

	hint_off();
	toast_off();
	if(profile_on()){                  // signing out works on every screen (profile_chord())
		snprintf(text, sizeof(text), "%s\nA+B+C+Start\tSign out", help);
		help = text;
	}

	// Measure: widest button label and action.
	for(p=help; *p; ){
		char *nl = strchr(p, '\n');
		int len = (nl)? nl-p : (int)strlen(p);
		if(len>(int)sizeof(line)-1)
			len = sizeof(line)-1;
		memcpy(line, p, len);
		line[len] = 0;
		char *tab = strchr(line, '\t');
		if(tab){
			*tab = 0;
			int w = text_width(line)+8;
			if(w>lw) lw = w;
			w = text_width(tab+1);
			if(w>aw) aw = w;
			n += 1;
		}
		p = (nl)? nl+1 : p+len;
	}

	int w = 12 + lw + 10 + aw + 14;
	int h = 28 + n*18 + 24;
	if(w<170)
		w = 170;
	if(w>fbw-16)
		w = fbw-16;
	int x0 = (fbw-w)/2, y0 = (fbh-h)/2;
	int col = x0+12+lw;              // right edge of the button column

	put_box(x0, y0, x0+w-1, y0+h-1, COL_BAR);
	put_rect(x0, y0, x0+w-1, y0+h-1, COL_ACCENT);
	menu_draw_string(x0+12, y0+4, BAR_COLOR(COL_TITLE), "Controls", x0, x0+w-1);
	put_hline(y0+23, x0+1, x0+w-2, COL_ACCENT);

	int y = y0+28;
	for(p=help; *p; ){
		char *nl = strchr(p, '\n');
		int len = (nl)? nl-p : (int)strlen(p);
		if(len>(int)sizeof(line)-1)
			len = sizeof(line)-1;
		memcpy(line, p, len);
		line[len] = 0;
		char *tab = strchr(line, '\t');
		if(tab){
			*tab = 0;
			pill(col, y+1, line);
			menu_draw_string(col+10, y, BAR_COLOR(COL_TEXT), tab+1, x0, x0+w-2);
			y += 18;
		}
		p = (nl)? nl+1 : p+len;
	}
	menu_draw_string(x0+12, y0+h-21, BAR_COLOR(COL_DIM), "START or B: close", x0, x0+w-2);

	while(1){
		u32 ctrl = conio_getc();
		if(ctrl==0){
			theme_tick();
			if(idle)
				idle();
			continue;
		}
		if(BUTTON_DOWN(ctrl, PAD_START) || BUTTON_DOWN(ctrl, PAD_B))
			break;
	}

	put_box(x0, y0, x0+w-1, y0+h-1, COL_CLEAR);
}


/******************************************************************************/
// Choice pop-up (Settings)


#define POP_ROW       18
#define POP_MAX       10            // rows shown at most: a longer list scrolls


static void pop_row(int x0, int x1, int y, char *s, int on)
{
	int bg = (on)? COL_SELBG : COL_BAR;

	put_box(x0, y, x1, y+POP_ROW-1, bg);
	menu_draw_string(x0+6, y+1, (COL_TEXT<<4)|bg, s, x0, x1);
}


// A choice on a panel over the screen, styled as the controls pop-up: the title, the items (the
// highlighted one on the glowing selection colour; colour escapes work), "A: Choose  B: Close".
// Up/Down move, A/C choose, B closes. idle keeps the screen moving underneath (may be NULL).
// More than POP_MAX items scroll, with ▲/▼ on the title row while there are more above/below.
// Returns the item chosen, -1 for none. The caller redraws what the panel covered.
int choice_popup(char *title, char **items, int n, int cur, void (*idle)(void))
{
	int w = text_width(title) + 24, i;
	int vis = (n<POP_MAX)? n : POP_MAX, first = (cur>=vis)? cur-vis+1 : 0;

	hint_off();
	toast_off();
	for(i=0; i<n; i++){
		int t = text_width(items[i]) + 12;
		if(t>w)
			w = t;
	}
	w += 28;
	if(w<200)
		w = 200;
	if(w>fbw-16)
		w = fbw-16;
	int h = 28 + vis*POP_ROW + 28;
	int x0 = (fbw-w)/2, y0 = (fbh-h)/2;
	int rx0 = x0+6, rx1 = x0+w-7, ry = y0+27;

	put_box(x0, y0, x0+w-1, y0+h-1, COL_BAR);
	put_rect(x0, y0, x0+w-1, y0+h-1, COL_ACCENT);
	menu_draw_string(x0+12, y0+4, BAR_COLOR(COL_TITLE), title, x0, x0+w-2);
	put_hline(y0+23, x0+1, x0+w-2, COL_ACCENT);
	menu_draw_string(x0+12, y0+h-21, BAR_COLOR(COL_DIM), "A: Choose    B: Close", x0, x0+w-2);
	int top = -1;                          // the first row drawn (-1: none yet)

	while(1){
		if(cur<first)
			first = cur;
		if(cur>=first+vis)
			first = cur-vis+1;
		if(first!=top){                    // all the rows, and the arrows
			for(i=0; i<vis; i++)
				pop_row(rx0, rx1, ry+i*POP_ROW, items[first+i], first+i==cur);
			if(vis<n){
				put_box(x0+w-30, y0+4, x0+w-6, y0+20, COL_BAR);
				menu_draw_string(x0+w-30, y0+4, BAR_COLOR(COL_DIM), (first)? "\xe2\x96\xb2" : " ", x0, x0+w-2);
				menu_draw_string(x0+w-18, y0+4, BAR_COLOR(COL_DIM), (first+vis<n)? "\xe2\x96\xbc" : " ", x0, x0+w-2);
			}
			top = first;
		}
		u32 ctrl = conio_getc();
		if(ctrl==0){
			theme_tick();
			if(idle)
				idle();
			continue;
		}
		int old = cur;
		if(BUTTON_DOWN(ctrl, PAD_UP) && cur>0){
			cur -= 1;
		}else if(BUTTON_DOWN(ctrl, PAD_DOWN) && cur<n-1){
			cur += 1;
		}else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_C)){
			sfx_play(SFX_OK);
			break;
		}else if(BUTTON_DOWN(ctrl, PAD_B)){
			sfx_play(SFX_BACK);
			cur = -1;
			break;
		}
		if(cur!=old){
			sfx_play(SFX_MOVE);
			if(cur>=first && cur<first+vis){   // (else the next pass scrolls)
				pop_row(rx0, rx1, ry+(old-first)*POP_ROW, items[old], 0);
				pop_row(rx0, rx1, ry+(cur-first)*POP_ROW, items[cur], 1);
			}
		}
	}

	put_box(x0, y0, x0+w-1, y0+h-1, COL_CLEAR);
	return cur;
}


/******************************************************************************/
// Toasts


static int toast_on, toast_x0, toast_x1;
static u32 toast_end;             // 0 = stays until toast_off()


// Show msg near the bottom for ms milliseconds (0: until toast_off()).
void toast_show(char *msg, int ms)
{
	toast_off();
	hint_off();          // a wide toast would cover part of it
	int w = text_width(msg)+24;
	toast_x0 = (fbw-w)/2;
	toast_x1 = toast_x0+w-1;
	put_box(toast_x0, TOAST_Y, toast_x1, TOAST_Y+TOAST_H-1, COL_BAR);
	put_rect(toast_x0, TOAST_Y, toast_x1, TOAST_Y+TOAST_H-1, COL_ACCENT);
	menu_draw_string(toast_x0+12, TOAST_Y+2, BAR_COLOR(COL_TEXT), msg, 0, fbw-1);
	toast_on = 1;
	toast_end = (ms)? get_timer()+MS2TICK(ms) : 0;
	if(toast_end==0 && ms)
		toast_end = 1;
}


int toast_active(void)
{
	return toast_on;
}


// Erase the toast. What was under it is the caller's to redraw.
void toast_off(void)
{
	if(!toast_on)
		return;
	put_box(toast_x0, TOAST_Y, toast_x1, TOAST_Y+TOAST_H-1, COL_CLEAR);
	toast_on = 0;
}


// Call while idle. Returns 1 once, when a timed toast has just been erased.
int toast_tick(void)
{
	if(!toast_on || toast_end==0)
		return 0;
	if((int)(get_timer()-toast_end)<0)
		return 0;
	toast_off();
	return 1;
}


/******************************************************************************/
// "START: Controls" hint, bottom right


static int hint_on;
static u32 hint_start;
static int hint_x;
u32 hint_fade_to = BACKDROP_BOTTOM;    // 0xRRGGBB under the hint (the carousel: its floor)


void hint_show(void)
{
	hint_show_text(HINT_TEXT);
}


// The hint in other words (the manual reader's shorter one fits beside its page number's toast).
void hint_show_text(char *text)
{
	hint_x = fbw-12-text_width(text);
	cram[COL_FADE] = theme_rgb(COL_HINT);
	menu_draw_string(hint_x, HINT_Y, (COL_FADE<<4)|COL_CLEAR, text, 0, fbw-1);
	hint_on = 1;
	hint_start = get_timer();
}


void hint_off(void)
{
	if(!hint_on)
		return;
	put_box(hint_x, HINT_Y, fbw-1, HINT_Y+15, COL_CLEAR);
	hint_on = 0;
}


// Call while idle: holds the hint, fades it toward the backdrop, then erases it.
void hint_tick(void)
{
	if(!hint_on)
		return;
	int ms = (get_timer()-hint_start)/(HZ/1000);
	if(ms<HINT_SHOW_MS)
		return;
	if(ms>=HINT_SHOW_MS+HINT_FADE_MS){
		hint_off();
		return;
	}

	// Blend the hint colour (0x00BBGGRR) toward what's under it (0xRRGGBB).
	u32 from = theme_rgb(COL_HINT), to = hint_fade_to;
	int t = (ms-HINT_SHOW_MS)*16/HINT_FADE_MS;
	int r = ((from&0xff)*(16-t) + ((to>>16)&0xff)*t)/16;
	int g = (((from>>8)&0xff)*(16-t) + ((to>>8)&0xff)*t)/16;
	int b = (((from>>16)&0xff)*(16-t) + (to&0xff)*t)/16;
	cram[COL_FADE] = (b<<16) | (g<<8) | r;
}


/******************************************************************************/

/*
 * The About page (Z in the carousel; the box view's Front panel uses the same text): a game's developer, publisher,
 * release date, genre, players, rating and description, from /SAROO/gameabout.txt (made by
 * tools/gameinfo).
 *
 * gameinfo.txt gives each game's byte offset in that file. Only that entry is read, into
 * ABOUT_TEXT_ADDR, when the page opens (the box view's About panel uses the same pieces), so the descriptions cost no memory. An entry is a
 * few "Key: value" lines (keys drawn dim), a blank line, then the description; it ends where
 * the next "@@ <folder>" line starts. Up/Down scroll, Left/Right or L/R page, B or X close,
 * Start shows the controls. There's no footer bar; the scroll position sits in the header.
 */

#include "main.h"

/******************************************************************************/

#define ABOUT_MAX     4095
#define ABOUT_Y       30          // first text row
#define ABOUT_ROWS    13          // 16 px rows, to the bottom of the screen
#define ABOUT_LINES   320
#define ABOUT_HELP    "\xe2\x96\xb2\xe2\x96\xbc\tScroll\n\xc2\xab \xc2\xbb  L / R\tPage\nB / X\tClose"
#define POS_W         88          // header space for the scroll position
#define LEN_MASK      0x7f
#define LEN_FACT      0x80        // a "Key: value" line

static char *about_text = (char*)ABOUT_TEXT_ADDR;
static u16 line_off[ABOUT_LINES];
static u8  line_len[ABOUT_LINES];
static int line_num;

/******************************************************************************/


static int span_width(char *s, int n)
{
	char c = s[n];
	s[n] = 0;
	int w = text_width(s);
	s[n] = c;
	return w;
}


static void add_line(char *text, char *start, int len, int fact)
{
	if(line_num>=ABOUT_LINES)
		return;
	if(len>LEN_MASK)
		len = LEN_MASK;
	line_off[line_num] = start-text;
	line_len[line_num] = len | ((fact)? LEN_FACT : 0);
	line_num += 1;
}


// Split the text into lines at most `width` pixels wide, breaking at spaces.
static void wrap(char *text, int width)
{
	char *p = text;
	int fact = 1;          // lines before the first blank one are facts

	line_num = 0;
	while(*p){
		char *end = strchr(p, '\n');
		if(end==NULL)
			end = p+strlen(p);

		if(end==p){
			add_line(text, p, 0, 0);
			fact = 0;
		}

		char *ls = p;
		while(ls<end){
			char *le = ls, *q = ls;
			int lw = 0;                    // the line so far, ls..le: each word is measured once
			while(q<end){                  // (with the spaces before it), not the line again
				char *w = q;
				while(w<end && *w!=' ')
					w += 1;
				int ww = span_width(le, w-le);
				if(lw+ww>width)
					break;
				lw += ww;
				le = w;
				q = w;
				while(q<end && *q==' ')
					q += 1;
			}
			if(le==ls){
				// One word wider than the line: cut it, but not inside a UTF-8 character.
				le = ls+1;
				while(le<end && ((*le&0xc0)==0x80 || span_width(ls, le+1-ls)<=width))
					le += 1;
			}
			add_line(text, ls, le-ls, fact);
			ls = le;
			while(ls<end && *ls==' ')
				ls += 1;
		}

		p = (*end)? end+1 : end;
	}

	while(line_num>0 && (line_len[line_num-1]&LEN_MASK)==0)
		line_num -= 1;
}


// Draw `rows` wrapped lines from line `top`, 16 px apart from y, between lb and rb, on
// background colour bg (the box view's About panel draws them on its own box).
void about_rows(int y, int rows, int top, int lb, int rb, int bg)
{
	char buf[160];
	int i;

	for(i=0; i<rows && top+i<line_num; i++){
		int n = top+i;
		int len = line_len[n]&LEN_MASK;
		char *s = about_text+line_off[n];
		char *colon = NULL;

		if(line_len[n]&LEN_FACT){
			int k;
			for(k=0; k<len; k++){
				if(s[k]==':'){
					colon = s+k;
					break;
				}
			}
		}
		// "Developer:" dim, the value in the text colour (printk has no %.*s)
		char *d = buf;
		int k;
		if(colon)
			*d++ = COL_ESC+COL_DIM;
		for(k=0; k<len; k++){
			*d++ = s[k];
			if(s+k==colon)
				*d++ = COL_ESC+COL_TEXT;
		}
		*d = 0;
		menu_draw_string(lb, y+i*16, (COL_TEXT<<4)|bg, buf, lb, rb);
	}
}


static void draw_lines(int top, int lb, int rb)
{
	char buf[32];

	put_box(0, ABOUT_Y, (rb+7<fbw)? rb+7 : fbw-1, ABOUT_Y+ABOUT_ROWS*16-1, COL_CLEAR);
	about_rows(ABOUT_Y, ABOUT_ROWS, top, lb, rb, COL_CLEAR);

	// Scroll position, at the right of the header
	put_box(fbw-POS_W, 0, fbw-1, 20, COL_BAR);
	if(line_num>ABOUT_ROWS){
		int last = (top+ABOUT_ROWS<line_num)? top+ABOUT_ROWS : line_num;
		snprintf(buf, sizeof(buf), "%d-%d/%d", top+1, last, line_num);
		menu_draw_string(fbw-12-text_width(buf), 3, BAR_COLOR(COL_DIM), buf, 0, fbw-1);
	}
}


static void draw_page(char *title, int top, int lb, int rb)
{
	put_box(0, 0, fbw-1, 20, COL_BAR);
	put_hline(21, 0, fbw-1, COL_ACCENT);
	menu_draw_string(16, 3, BAR_COLOR(COL_TITLE), title, 0, fbw-POS_W-1);
	put_box(0, 22, (rb+7<fbw)? rb+7 : fbw-1, fbh-1, COL_CLEAR);
	draw_lines(top, lb, rb);
}


// Read game `index`'s entry (a blocking MCU read: the MCU must be free), or a note saying
// there is none. about_wrap() then splits it into lines. Returns 1 if the game has an entry.
int about_load(int index)
{
	u32 about = list_about(index);
	int len = 0;

	if(about)
		len = read_file(ABOUT_FILE, about-1, ABOUT_MAX, about_text);
	if(len>0){
		char *p;
		about_text[len] = 0;
		for(p=about_text; *p; p++){        // the entry ends at the next "@@ " line
			if(p[0]=='\n' && p[1]=='@' && p[2]=='@'){
				p[1] = 0;
				break;
			}
		}
		return 1;
	}else if(about){
		strcpy(about_text, "Couldn't read /SAROO/gameabout.txt.");
	}else{
		strcpy(about_text, "No details for this game.\n\nDescriptions come from tools/gameinfo, which writes "
				"gameinfo.txt and gameabout.txt to /SAROO.");
	}
	return 0;
}


// Split the loaded text into lines at most `width` px wide. Returns how many.
int about_wrap(int width)
{
	wrap(about_text, width);
	return line_num;
}


// Show the About page of game `index`, with text between x = lb and rb. The caller redraws
// its own screen afterwards. fade_in: the screen was faded out and should come back.
void about_show(int index, int lb, int rb, int fade_in)
{
	char title[96];
	int top = 0;

	hint_off();
	toast_off();
	clean_name(list_title(index), title, sizeof(title), NULL, NULL);

	about_load(index);
	about_wrap(rb-lb);

	draw_page(title, top, lb, rb);
	if(fade_in)
		screen_fade(0);

	while(1){
		u32 ctrl = conio_getc();
		if(ctrl==0){
			theme_tick();
			continue;
		}

		int max_top = (line_num>ABOUT_ROWS)? line_num-ABOUT_ROWS : 0;
		int old = top;
		if(BUTTON_DOWN(ctrl, PAD_START)){
			controls_popup(ABOUT_HELP, NULL);
			draw_page(title, top, lb, rb);
			continue;
		}
		if(BUTTON_DOWN(ctrl, PAD_UP)){
			top -= 1;
		}else if(BUTTON_DOWN(ctrl, PAD_DOWN)){
			top += 1;
		}else if(BUTTON_DOWN(ctrl, PAD_LEFT) || BUTTON_DOWN(ctrl, PAD_LT)){
			top -= ABOUT_ROWS-1;
		}else if(BUTTON_DOWN(ctrl, PAD_RIGHT) || BUTTON_DOWN(ctrl, PAD_RT)){
			top += ABOUT_ROWS-1;
		}else if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_X)){   // (X opens it)
			break;
		}
		if(top>max_top)
			top = max_top;
		if(top<0)
			top = 0;
		if(top!=old)
			draw_lines(top, lb, rb);
	}
}


/******************************************************************************/

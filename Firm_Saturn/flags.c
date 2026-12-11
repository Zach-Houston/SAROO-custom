/*
 * Language flags for the carousel, worked out from the game's folder name and drawn as small
 * pixel flags on NBG0.
 *
 *   "(En,Fr,De)"          -> one flag per listed language
 *   "(Translated En)" / "(English v1.0)" -> the translation's language
 *   otherwise the first region: "(Japan)" -> JP, "(USA, Brazil)" -> US, "(Europe)" -> UK
 * English shows the US flag for USA releases and the UK flag otherwise.
 *
 * draw_info_row() puts them next to the player count and disc number, in the carousel, the box
 * view and the grid's panel.
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

// Extra NBG0 palette entries for the flags (bitmap pixels can use all 256 entries).
#define F_RED    16
#define F_NAVY   17
#define F_BLUE   18
#define F_YEL    19
#define F_GRN    20
#define F_BLK    21
#define F_EDGE   22
#define F_WHT    COL_TEXT

static const u32 flag_pal[7] = {   // _BGR
	0x002d00bc, 0x0061310a, 0x00a45500, 0x0000cdff, 0x00469200, 0x00101010, 0x00505050,
};

#define FLAG_W   15     // including a 1 px border
#define FLAG_H   10
#define FLAG_GAP 4
#define FLAG_TEXT_GAP 7

static const char *lang_code[FLAG_NUM] = {
	"Ja", "En", "En", "Fr", "De", "Es", "It", "Pt", "Ko", "Zh", "Sv", "Nl",
};

/******************************************************************************/


void flags_init(void)
{
	volatile u32 *cram = (volatile u32*)VDP2_CRAM;
	int i;

	for(i=0; i<7; i++){
		cram[F_RED+i] = flag_pal[i];
	}
}


static int has_usa(char *name)
{
	char *p = name;

	while((p = strchr(p, '('))){
		p += 1;
		if(strncmp(p, "USA", 3)==0)
			return 1;
	}
	return 0;
}


static int add_flag(u8 *out, int n, int max, int f)
{
	int i;

	for(i=0; i<n; i++){
		if(out[i]==f)
			return n;
	}
	if(n<max)
		out[n++] = f;
	return n;
}


static int lang_flag(char *code, int usa)
{
	int i;

	for(i=0; i<FLAG_NUM; i++){
		if(code[0]==lang_code[i][0] && code[1]==lang_code[i][1])
			return (i==FLAG_US && !usa)? FLAG_UK : (i==FLAG_UK && usa)? FLAG_US : i;
	}
	return -1;
}


static const char *region_name[] = {
	"Japan", "USA", "Europe", "UK", "France", "Germany", "Spain", "Italy", "Brazil", "Korea",
	"Taiwan", "Sweden", "Netherlands", "World", NULL,
};
static const u8 region_flag[] = {
	FLAG_JP, FLAG_US, FLAG_UK, FLAG_UK, FLAG_FR, FLAG_DE, FLAG_ES, FLAG_IT, FLAG_BR, FLAG_KR,
	FLAG_TW, FLAG_SE, FLAG_NL, FLAG_US,
};


// Flags for a folder name. Returns how many were stored in out (at most max).
int game_flags(char *name, u8 *out, int max)
{
	int usa = has_usa(name);
	int n = 0, region = -1;
	char *p = name;

	while((p = strchr(p, '('))){
		char *g = p+1;
		char *end = strchr(g, ')');
		if(end==NULL)
			break;
		int len = end-g;

		// "(En,Fr,De)": two-letter codes separated by commas
		int is_list = (len>=2 && (len+1)%3==0);
		int i;
		for(i=0; is_list && i<len; i+=3){
			if(!(g[i]>='A' && g[i]<='Z' && g[i+1]>='a' && g[i+1]<='z' && (i+2==len || g[i+2]==',')))
				is_list = 0;
		}
		if(is_list){
			for(i=0; i<len; i+=3){
				int f = lang_flag(g+i, usa);
				if(f>=0)
					n = add_flag(out, n, max, f);
			}
			return n;
		}

		// Fan translations
		if(strncmp(g, "Translated ", 11)==0 && len>=13){
			int f = lang_flag(g+11, usa);
			if(f>=0)
				return add_flag(out, 0, max, f);
		}
		if(strncmp(g, "English", 7)==0){
			return add_flag(out, 0, max, usa? FLAG_US : FLAG_UK);
		}

		// First region tag: "(USA)", "(USA, Brazil)"
		if(region<0){
			for(i=0; region_name[i]; i++){
				int rl = strlen((char*)region_name[i]);
				if(strncmp(g, (char*)region_name[i], rl)==0 && (g[rl]==')' || g[rl]==',')){
					region = region_flag[i];
					break;
				}
			}
		}
		p = end;
	}

	if(region>=0)
		n = add_flag(out, n, max, region);
	return n;
}


/******************************************************************************/


static void hbands(int x, int y, const u8 *c, const u8 *rows, int n)
{
	int i, yy = y;

	for(i=0; i<n; i++){
		put_box(x, yy, x+FLAG_W-3, yy+rows[i]-1, c[i]);
		yy += rows[i];
	}
}


static void vbands(int x, int y, const u8 *c)
{
	int w = (FLAG_W-2)/3;     // 13 px: 4 + 5 + 4

	put_box(x,       y, x+w-1,       y+FLAG_H-3, c[0]);
	put_box(x+w,     y, x+FLAG_W-3-w, y+FLAG_H-3, c[1]);
	put_box(x+FLAG_W-2-w, y, x+FLAG_W-3, y+FLAG_H-3, c[2]);
}


// Filled circle in the flag's inner area; cx2/cy2 are doubled center coordinates.
static void disc(int x, int y, int cx2, int cy2, int r2, int c, int half)
{
	int px, py;

	for(py=0; py<FLAG_H-2; py++){
		for(px=0; px<FLAG_W-2; px++){
			int dx = px*2+1-cx2, dy = py*2+1-cy2;
			if(dx*dx+dy*dy > r2*r2)
				continue;
			if(half==1 && dy>0) continue;      // top half only
			if(half==2 && dy<=0) continue;     // bottom half only
			put_pixel(x+px, y+py, c);
		}
	}
}


static void draw_flag(int x0, int y0, int f)
{
	static const u8 rows3[3] = {3, 2, 3};
	static const u8 rows_es[3] = {2, 4, 2};
	int x = x0+1, y = y0+1;              // inner area: 13 x 8
	int iw = FLAG_W-2, ih = FLAG_H-2;
	int i;

	put_rect(x0, y0, x0+FLAG_W-1, y0+FLAG_H-1, F_EDGE);

	switch(f){
	case FLAG_JP:
		put_box(x, y, x+iw-1, y+ih-1, F_WHT);
		disc(x, y, iw, ih, 6, F_RED, 0);
		break;
	case FLAG_US:
		for(i=0; i<ih; i++)
			put_hline(y+i, x, x+iw-1, (i&1)? F_WHT : F_RED);
		put_box(x, y, x+5, y+3, F_NAVY);
		break;
	case FLAG_UK:
		put_box(x, y, x+iw-1, y+ih-1, F_NAVY);
		put_line(x, y, x+iw-1, y+ih-1, F_WHT);
		put_line(x+iw-1, y, x, y+ih-1, F_WHT);
		put_box(x, y+3, x+iw-1, y+4, F_WHT);
		put_box(x+5, y, x+7, y+ih-1, F_WHT);
		put_hline(y+4, x, x+iw-1, F_RED);
		put_hline(y+3, x, x+iw-1, F_RED);
		put_box(x+6, y, x+6, y+ih-1, F_RED);
		break;
	case FLAG_FR: { static const u8 c[3] = {F_BLUE, F_WHT, F_RED}; vbands(x, y, c); break; }
	case FLAG_IT: { static const u8 c[3] = {F_GRN, F_WHT, F_RED};  vbands(x, y, c); break; }
	case FLAG_DE: { static const u8 c[3] = {F_BLK, F_RED, F_YEL};  hbands(x, y, c, rows3, 3); break; }
	case FLAG_NL: { static const u8 c[3] = {F_RED, F_WHT, F_NAVY}; hbands(x, y, c, rows3, 3); break; }
	case FLAG_ES: { static const u8 c[3] = {F_RED, F_YEL, F_RED};  hbands(x, y, c, rows_es, 3); break; }
	case FLAG_SE:
		put_box(x, y, x+iw-1, y+ih-1, F_BLUE);
		put_box(x, y+3, x+iw-1, y+4, F_YEL);
		put_box(x+4, y, x+5, y+ih-1, F_YEL);
		break;
	case FLAG_BR:
		put_box(x, y, x+iw-1, y+ih-1, F_GRN);
		for(i=0; i<ih; i++){
			int dy = (i*2+1-ih); dy = (dy<0)? -dy : dy;
			int half = (iw-1)/2 - (dy*(iw-1))/(2*ih);
			put_hline(y+i, x+iw/2-half, x+iw/2+half, F_YEL);
		}
		disc(x, y, iw, ih, 4, F_NAVY, 0);
		break;
	case FLAG_KR:
		put_box(x, y, x+iw-1, y+ih-1, F_WHT);
		disc(x, y, iw, ih, 6, F_RED, 1);
		disc(x, y, iw, ih, 6, F_NAVY, 2);
		break;
	case FLAG_TW:
		put_box(x, y, x+iw-1, y+ih-1, F_RED);
		put_box(x, y, x+5, y+3, F_NAVY);
		put_box(x+2, y+1, x+3, y+2, F_WHT);
		break;
	}
}


// The info row: language flags, then "1P"/"1-4P", "Disc N" and `extra` (e.g. "1997 · Shooter")
// in the dim colour. The text's top is at y, and the flags line up with its digits. center: x
// is the middle of the row, otherwise its left edge. players or disc 0, or extra NULL, leave
// that part out.
void draw_info_row(int x, int y, int center, char *name, int max_flags, int players, int disc, char *extra)
{
	u8 f[4];
	char buf[80];
	int n = game_flags(name, f, (max_flags<4)? max_flags : 4);
	int i, len;

	buf[0] = 0;
	if(players==1)
		strcpy(buf, "1P");
	else if(players>1)
		snprintf(buf, sizeof(buf), "1-%dP", players);
	len = strlen(buf);
	if(disc>0)
		snprintf(buf+len, sizeof(buf)-len, "%sDisc %d", (len)? " · " : "", disc);
	else if(disc<0)
		snprintf(buf+len, sizeof(buf)-len, "%s%d discs", (len)? " · " : "", -disc);
	len = strlen(buf);
	if(extra && extra[0])
		snprintf(buf+len, sizeof(buf)-len, "%s%s", (len)? " · " : "", extra);

	int fw = (n)? n*FLAG_W + (n-1)*FLAG_GAP : 0;
	int tw = (buf[0])? text_width(buf) : 0;
	if(center)
		x -= (fw + ((fw && tw)? FLAG_TEXT_GAP : 0) + tw)/2;

	for(i=0; i<n; i++){
		draw_flag(x, y+3, f[i]);
		x += FLAG_W+FLAG_GAP;
	}
	if(n)
		x += FLAG_TEXT_GAP-FLAG_GAP;
	if(tw)
		menu_draw_string(x, y, (COL_DIM<<4), buf, 0, fbw-1);
}


/******************************************************************************/

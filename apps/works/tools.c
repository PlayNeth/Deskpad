/* The toolbars, their pictures, and the palette (see tools.h). */
#include "tools.h"
#include "colorfield.h"
#include "i18n.h"
#include "toolband.h"
#include "util.h"
#include "sys.h"
#include "config.h"
#include "monitors.h"

#include <X11/cursorfont.h>
#include <langinfo.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void works_pattern(char *out, size_t n, const char *family, int bold, int italic)
{
	char *o = out;
	for (const char *s = family; *s && o < out + n - 100; s++) {   /* (fontconfig's own marks, not the name's) */
		if (strchr("-:,\\", *s))
			*o++ = '\\';
		*o++ = *s;
	}
	snprintf(o, n - (size_t)(o - out), "%sLiberation Sans%s%s", *family ? "," : "", bold ? ":bold" : "", italic ? ":italic" : "");
}

BFont *works_font(const char *family, int px, int bold, int italic)
{
	static struct { char f[64]; int px, look; BFont *font; long used; } kept[96];
	static int n;
	static long now;
	px = px < 5 ? 5 : px > 400 ? 400 : px;
	int look = bold | italic << 1, i = 0;
	while (i < n && (kept[i].px != px || kept[i].look != look || strcmp(kept[i].f, family)))
		i++;
	if (i == n) {
		if (n == 96) {   /* (the one unused longest makes room) */
			i = 0;
			for (int k = 1; k < n; k++)
				i = kept[k].used < kept[i].used ? k : i;
			font_close(kept[i].font);
		} else
			n++;
		char p[256];
		works_pattern(p, sizeof p, family, bold, italic);
		snprintf(p + strlen(p), sizeof p - strlen(p), ":pixelsize=%d", px);
		snprintf(kept[i].f, sizeof kept[i].f, "%s", family);
		kept[i].px = px, kept[i].look = look, kept[i].font = font_open(ui_display(), p);
	}
	kept[i].used = ++now;
	return kept[i].font ? kept[i].font : ui_font(bold);
}

/* ---------- the pictures ---------- */

static RGB K;   /* (what they're drawn in: greyed where they don't apply) */
static int off;

static void box(Drawable d, int x, int y, int w, int h, RGB c)
{
	fill(d, x, y, w, 1, c), fill(d, x, y + h - 1, w, 1, c), fill(d, x, y, 1, h, c), fill(d, x + w - 1, y, 1, h, c);
}
static RGB ink(int r, int g, int b) { return off ? C_GRAYTEXT : (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b}; }
static void theme_icon(Surface *s, const char *n, int x, int y) { (off ? icons_show_off : icons_show)(s, n, x + 5, y + 5, 16); }
static void letters(Surface *s, BFont *f, int x, int y, RGB c, const char *t) { font_draw(f, s, x, y, c, t, -1); }
static void down(Drawable d, int x, int y) { for (int j = 0; j < 3; j++) fill(d, x + j, y + 12 + j, 5 - 2 * j, 1, K); }

/* (in the middle of what its arrow leaves it) */
static void pic_sum(Surface *s, int x, int y)
{
	BFont *f = works_font("Liberation Sans", 15, 1, 0);
	letters(s, f, x + 13 - font_width(f, "\xce\xa3", -1) / 2, y + 18, K, "\xce\xa3");
}

static void pic_sort(Surface *s, BFont *small, int id, int x, int y)
{
	Pixmap d = s->pm;
	int k = id == W_SORT_DOWN;
	x++, y--;
	letters(s, small, x + 4, y + 12, k ? ink(160, 0, 0) : ink(0, 0, 160), k ? "Z" : "A"), letters(s, small, x + 4, y + 23, k ? ink(0, 0, 160) : ink(160, 0, 0), k ? "A" : "Z");
	fill(d, x + 16, y + 6, 1, 15, K);
	for (int j = 0; j < 4; j++)
		fill(d, x + 16 - (3 - j), y + 18 + j, 7 - 2 * j, 1, K);
}

/* bold, italic, underlined */
static void pic_letter(Surface *s, int id, int x, int y)
{
	BFont *f = works_font("Liberation Serif", 15, id != W_UNDER, id == W_ITALIC);
	const char *l = id == W_BOLD ? "B" : id == W_ITALIC ? "I" : "U";
	int tw = font_width(f, l, -1);
	letters(s, f, x + 12 - tw / 2, y + 17, K, l);
	if (id == W_UNDER)
		fill(s->pm, x + 12 - tw / 2, y + 19, tw, 1, K);
}

static void pic_align(Drawable d, int id, int x, int y)
{
	for (int r = 0; r < 5; r++) {
		int n = r & 1 ? 7 : 13;   /* (both odd: one in the middle of the other) */
		fill(d, id == W_LEFT ? x + 6 : id == W_RIGHT ? x + 19 - n : x + 6 + (13 - n) / 2, y + 6 + r * 3, n, 1, K);
	}
}

static void pic_justify(Drawable d, int x, int y)
{
	for (int r = 0; r < 5; r++)
		fill(d, x + 6, y + 6 + r * 3, 13, 1, K);
}

static void pic_list(Surface *s, int id, int x, int y)
{
	Pixmap d = s->pm;
	for (int r = 0; r < 3; r++) {
		char n[2] = {(char)('1' + r), 0};
		if (id == W_BULLETS)
			fill(d, x + 6, y + 7 + r * 6, 3, 2, ink(0, 0, 170)), fill(d, x + 7, y + 6 + r * 6, 1, 4, ink(0, 0, 170));
		else
			letters(s, works_font("Liberation Sans", 8, 1, 0), x + 4, y + 10 + r * 6, ink(0, 0, 170), n);
		fill(d, x + 11, y + 7 + r * 6, 10, 1, K);
	}
}

static void pic_indent(Drawable d, int id, int x, int y)
{
	for (int r = 0; r < 5; r++)
		fill(d, r % 4 ? x + 12 : x + 5, y + 6 + r * 3, r % 4 ? 8 : 15, 1, K);
	for (int j = 0; j < 4; j++)
		fill(d, id == W_INDENT ? x + 6 + j : x + 9 - j, y + 9 + j, 1, 7 - 2 * j, ink(0, 0, 190));
}

static void pic_table(Drawable d, int x, int y)
{
	fill(d, x + 5, y + 6, 17, 14, off ? C_FACE : C_WINDOW), fill(d, x + 5, y + 6, 17, 4, ink(10, 36, 106));
	box(d, x + 5, y + 6, 17, 14, K);
	for (int j = 1; j < 3; j++)
		fill(d, x + 5 + j * 16 / 3, y + 10, 1, 10, C_SHADOW), fill(d, x + 6, y + 10 + j * 3 + (j > 1), 15, 1, C_SHADOW);
}

static void pic_spell(Surface *s, BFont *small, int x, int y)
{
	Pixmap d = s->pm;
	letters(s, small, x + 4, y + 12, K, "ABC");
	for (int j = 0; j < 3; j++)
		fill(d, x + 9 + j, y + 16 + j, 2, 3, ink(0, 0, 190));
	for (int j = 0; j < 6; j++)
		fill(d, x + 12 + j, y + 18 - j, 2, 3, ink(0, 0, 190));
}

static void pic_marks(Surface *s, int x, int y)
{
	BFont *f = works_font("Liberation Serif", 17, 0, 0);
	letters(s, f, x + 13 - font_width(f, "\xc2\xb6", -1) / 2, y + 18, K, "\xc2\xb6");
}

static void pic_valign(Drawable d, int x, int y)
{
	x--;
	fill(d, x + 5, y + 5, 14, 1, K), fill(d, x + 5, y + 21, 14, 1, K);
	for (int r = 0; r < 3; r++)
		fill(d, x + 8, y + 10 + r * 3, 8, 1, K);
}

static void pic_wrap(Drawable d, int x, int y)
{
	x++;
	fill(d, x + 5, y + 6, 15, 1, K), fill(d, x + 5, y + 12, 13, 1, K), fill(d, x + 18, y + 12, 1, 6, K), fill(d, x + 13, y + 18, 6, 1, K), fill(d, x + 5, y + 18, 5, 1, K);
	for (int j = 0; j < 3; j++)
		fill(d, x + 13 + j, y + 18 - j, 1, 1 + 2 * j, K);
}

static void pic_merge(Surface *s, BFont *small, int x, int y)
{
	Pixmap d = s->pm;
	box(d, x + 4, y + 7, 19, 13, K), fill(d, x + 5, y + 8, 17, 11, off ? C_FACE : C_WINDOW), letters(s, small, x + 11, y + 16, ink(0, 0, 170), "a");
	for (int j = 0; j < 3; j++)
		fill(d, x + 6 + j, y + 13 - j, 1, 1 + 2 * j, K), fill(d, x + 20 - j, y + 13 - j, 1, 1 + 2 * j, K);
}

/* money, a percentage, thousands */
static void pic_format(Surface *s, BFont *bold, int id, int x, int y, const ToolHost *h)
{
	const char *l = id == W_MONEY ? h->money : id == W_PERCENT ? "%" : "000";
	letters(s, bold, x + 13 - font_width(bold, l, -1) / 2, y + 17, K, l);
}

static void pic_decimals(Surface *s, BFont *small, int id, int x, int y)
{
	Pixmap d = s->pm;
	int k = id == W_LESS_DEC, t = k ? x + 11 : x + 3;
	char a[8], b[8];
	x += !k, y--;
	snprintf(a, sizeof a, "%s0", i18n_radix()), snprintf(b, sizeof b, "%s00", i18n_radix());
	letters(s, small, x + (k ? 5 : 13), y + 12, K, k ? b : a), letters(s, small, x + (k ? 14 : 10), y + 23, K, k ? a : b);
	fill(d, k ? x + 5 : x + 2, y + 19, 7, 1, ink(0, 0, 190));
	for (int j = 0; j < 3; j++)
		fill(d, k ? t - j : t + j, y + 19 - j, 1, 1 + 2 * j, ink(0, 0, 190));
}

static void pic_borders(Drawable d, int x, int y)
{
	y--;
	for (int i = 0; i < 3; i++)
		fill(d, x + 6 + i * 6, y + 7, 1, 13, C_SHADOW), fill(d, x + 6, y + 7 + i * 6, 13, 1, C_SHADOW);
	fill(d, x + 6, y + 19, 13, 2, K);
}

static void pic_slide(Drawable d, int x, int y)
{
	fill(d, x + 4, y + 8, 16, 12, off ? C_FACE : C_WINDOW), box(d, x + 4, y + 8, 16, 12, K), fill(d, x + 7, y + 11, 8, 1, ink(0, 0, 170)), fill(d, x + 7, y + 14, 10, 1, C_SHADOW), fill(d, x + 7, y + 16, 7, 1, C_SHADOW);
	/* (a spark at its corner: a new one) */
	fill(d, x + 19, y + 3, 1, 7, ink(230, 160, 0)), fill(d, x + 16, y + 6, 7, 1, ink(230, 160, 0)), fill(d, x + 18, y + 5, 3, 3, ink(255, 210, 40));
}

static void pic_design(Drawable d, int x, int y)
{
	fill(d, x + 5, y + 6, 16, 13, ink(58, 110, 165)), fill(d, x + 5, y + 6, 16, 4, ink(10, 36, 106)), box(d, x + 5, y + 6, 16, 13, K);
	fill(d, x + 8, y + 12, 3, 4, ink(240, 180, 28)), fill(d, x + 12, y + 12, 3, 4, ink(192, 57, 43)), fill(d, x + 16, y + 12, 3, 4, ink(46, 139, 87));
}

static void pic_play(Drawable d, int x, int y)
{
	fill(d, x + 4, y + 5, 18, 12, off ? C_FACE : C_WINDOW), box(d, x + 4, y + 5, 18, 12, K), fill(d, x + 12, y + 17, 2, 3, K), fill(d, x + 9, y + 20, 8, 1, K);
	for (int j = 0; j < 4; j++)
		fill(d, x + 11 + j, y + 8 + j, 1, 7 - 2 * j, ink(0, 128, 0));
}

static void pic_pointer(Drawable d, int x, int y)
{
	static const char *const p[] = {"X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X", "X......X", "X...XXXXX", "X.XX.X", "XX X..X", "X  X..X", "    XX"};
	for (int r = 0; r < 13; r++)
		for (int c = 0; p[r][c]; c++)
			if (p[r][c] != ' ')
				fill(d, x + 8 + c, y + 6 + r, 1, 1, p[r][c] == 'X' ? K : C_WINDOW);
}

/* a line, or an arrow */
static void pic_line(Drawable d, int id, int x, int y)
{
	for (int j = 0; j < 13; j++)
		fill(d, x + 6 + j, y + 19 - j, 1, 1, K), fill(d, x + 7 + j, y + 19 - j, j < 12, 1, K);
	if (id == W_ARROW)
		fill(d, x + 13, y + 7, 6, 1, K), fill(d, x + 14, y + 8, 5, 1, K), fill(d, x + 18, y + 7, 1, 6, K), fill(d, x + 17, y + 8, 1, 5, K), fill(d, x + 15, y + 9, 3, 1, K);
}

static void pic_oval(Drawable d, int x, int y)
{
	static const signed char in[] = {5, 3, 2, 1, 0, 0, 0, 0, 1, 2, 3, 5};
	for (int r = 0; r < 12; r++)
		fill(d, x + 5 + in[r], y + 7 + r, 16 - 2 * in[r], 1, K);
	for (int r = 1; r < 11; r++) {
		int a = in[r - 1] > in[r + 1] ? in[r - 1] : in[r + 1];
		a = a > in[r] ? a : in[r] + 1;
		fill(d, x + 5 + a, y + 7 + r, 16 - 2 * a, 1, off ? C_FACE : C_WINDOW);
	}
}

static void pic_shapes(Drawable d, int x, int y)
{
	fill(d, x + 5, y + 5, 9, 9, ink(166, 202, 240)), box(d, x + 5, y + 5, 9, 9, K);
	for (int r = 0; r < 9; r++)   /* (a triangle before it) */
		fill(d, x + 15 - r * 5 / 8, y + 11 + r, 1 + 2 * (r * 5 / 8), 1, K), r && r < 8 ? fill(d, x + 16 - r * 5 / 8, y + 11 + r, 2 * (r * 5 / 8) - 1, 1, ink(240, 180, 28)) : (void)0;
}

static void pic_pen(Drawable d, int x, int y, const ToolHost *h)
{
	y--;
	for (int j = 0; j < 9; j++)
		fill(d, x + 8 + j, y + 14 - j, 3, 1, j < 2 ? K : ink(230, 160, 40));
	fill(d, x + 5, y + 18, 15, 4, off ? K : h->pen);
}

static void pic_weight(Drawable d, int x, int y)
{
	for (int r = 0, at = 6; r < 4; at += r + 3, r++)
		fill(d, x + 5, y + at, 15, r + 1, K);
}

/* the letters larger, or smaller */
static void pic_resize(Surface *s, int id, int x, int y)
{
	BFont *f = works_font("Liberation Serif", id == W_GROW ? 16 : 13, 1, 0);
	letters(s, f, x + 5, y + 19, K, "A");
	for (int j = 0; j < 3; j++)
		fill(s->pm, x + 17 + (id == W_GROW ? 2 - j : j), y + 7 + j, id == W_GROW ? 1 + 2 * j : 5 - 2 * j, 1, ink(0, 0, 190));
}

static void pic_side(Drawable d, int x, int y)
{
	fill(d, x + 4, y + 6, 18, 14, off ? C_FACE : C_WINDOW), fill(d, x + 4, y + 6, 18, 3, ink(10, 36, 106)), box(d, x + 4, y + 6, 18, 14, K), fill(d, x + 10, y + 9, 1, 11, K);
	for (int j = 0; j < 3; j++)
		fill(d, x + 6, y + 11 + j * 3, 3, 1, K);
}

/* the page before, or the next */
static void pic_page_step(Drawable d, int id, int x, int y)
{
	for (int j = 0; j < 6; j++)
		fill(d, x + 13 - j, id == W_PREV ? y + 7 + j : y + 18 - j, 1 + 2 * j, 1, ink(0, 0, 170));
	fill(d, x + 11, id == W_PREV ? y + 13 : y + 6, 5, 7, ink(0, 0, 170));
}

static void pic_zoom(Drawable d, int id, int x, int y)
{
	for (int j = 0; j < 5; j++)
		fill(d, x + 15 + j, y + 15 + j, 3, 2, K);
	darc(d, draw_gc(), x + 5, y + 5, 12, 12, 0, 360 * 64, 0), fill(d, x + 8, y + 11, 7, 1, ink(0, 0, 170));
	if (id == W_ZOOM_IN)
		fill(d, x + 11, y + 8, 1, 7, ink(0, 0, 170));
}

static void pic_fit(Drawable d, int id, int x, int y)
{
	fill(d, x + 6, y + 5, 14, 16, off ? C_FACE : C_WINDOW), box(d, x + 6, y + 5, 14, 16, K);
	for (int j = 0; j < 3; j++) {
		fill(d, x + 8 + j, y + 13 - j, 1, 1 + 2 * j, ink(0, 0, 170)), fill(d, x + 17 - j, y + 13 - j, 1, 1 + 2 * j, ink(0, 0, 170));
		if (id == W_FIT_PAGE)
			fill(d, x + 13 - j, y + 7 + j, 1 + 2 * j, 1, ink(0, 0, 170)), fill(d, x + 13 - j, y + 18 - j, 1 + 2 * j, 1, ink(0, 0, 170));
	}
	if (id == W_FIT_WIDE)
		fill(d, x + 10, y + 13, 6, 1, ink(0, 0, 170));
}

static void pic_hand(Drawable d, int x, int y)
{
	static const char *const p[] = {"     XX", "  XXX..XX", " X..X..X.X", " X..X..X.XX", "  X..X.X.X.X", "  X..X...X.X", "XX X.......X", "X..X.......X", " X.........X", "  X.......X", "   X......X", "    X....X", "    XXXXXX"};
	for (int r = 0; r < 13; r++)
		for (int c = 0; p[r][c]; c++)
			if (p[r][c] != ' ')
				fill(d, x + 6 + c, y + 6 + r, 1, 1, p[r][c] == 'X' ? K : C_WINDOW);
}

static void pic_strike(Surface *s, int x, int y)
{
	BFont *f = works_font("Liberation Serif", 15, 0, 0);
	int tw = font_width(f, "S", -1);
	letters(s, f, x + 12 - tw / 2, y + 17, K, "S"), fill(s->pm, x + 7, y + 12, 11, 1, ink(200, 0, 0));
}

static void pic_ink(Drawable d, int x, int y, const ToolHost *h)
{
	for (int j = 0; j < 9; j++)
		fill(d, x + 9 + j, y + 13 - j, 3, 3, K);
	for (int j = 0; j < 8; j++)
		fill(d, x + 10 + j, y + 13 - j, 1, 1, ink(240, 190, 60));
	fill(d, x + 7, y + 15, 2, 2, K), y--, fill(d, x + 5, y + 18, 15, 4, off ? K : h->pen);
}

static void pic_note(Drawable d, int x, int y)
{
	fill(d, x + 6, y + 6, 15, 14, K), fill(d, x + 7, y + 7, 13, 12, off ? C_FACE : (RGB){255, 216, 74}), fill(d, x + 15, y + 14, 6, 6, K), fill(d, x + 15, y + 14, 4, 4, C_WINDOW);
	fill(d, x + 9, y + 9, 9, 1, K), fill(d, x + 9, y + 12, 5, 1, K);
}

static void pic_sign(Drawable d, int x, int y)
{
	static const signed char at[][2] = {{4, 14}, {6, 9}, {8, 7}, {9, 10}, {8, 15}, {9, 17}, {11, 13}, {13, 11}, {14, 15}, {16, 12}, {18, 14}, {21, 12}};
	XPoint pt[12];
	for (int j = 0; j < 12; j++)
		pt[j].x = (short)(x + at[j][0]), pt[j].y = (short)(y + at[j][1]);
	XSetForeground(draw_display(), draw_gc(), pixel(ink(20, 40, 170))), dpoly(d, draw_gc(), pt, 12, 0);
	fill(d, x + 5, y + 20, 16, 1, K);
}

static void picture(Surface *s, int id, int x, int y, const ToolHost *h)
{
	Pixmap d = s->pm;
	BFont *small = works_font("Liberation Sans", 9, 1, 0), *bold = ui_font(1);
	switch (id) {
	case W_NEW: theme_icon(s, "document-new", x, y); break;
	case W_OPEN: theme_icon(s, "document-open", x, y); break;
	case W_SAVE: theme_icon(s, "document-save", x, y); break;
	case W_PRINT: theme_icon(s, "document-print", x, y); break;
	case W_CUT: theme_icon(s, "edit-cut", x, y); break;
	case W_COPY: theme_icon(s, "edit-copy", x, y); break;
	case W_PASTE: theme_icon(s, "edit-paste", x, y); break;
	case W_UNDO: theme_icon(s, "edit-undo", x, y); break;
	case W_REDO: theme_icon(s, "edit-redo", x, y); break;
	case W_PREVIEW: theme_icon(s, "document-print-preview", x, y); break;
	case W_FIND: theme_icon(s, "edit-find", x, y); break;
	case W_PAINTER: theme_icon(s, "deskpad-tool-painter", x, y); break;
	case W_SUM: pic_sum(s, x, y); break;
	case W_SORT_UP: case W_SORT_DOWN: pic_sort(s, small, id, x, y); break;
	case W_FILTER: theme_icon(s, "deskpad-tool-filter", x, y); break;
	case W_FREEZE: theme_icon(s, "deskpad-tool-freeze", x, y); break;
	case W_CHART: theme_icon(s, "deskpad-tool-chart", x, y); break;
	case W_BOLD: case W_ITALIC: case W_UNDER: pic_letter(s, id, x, y); break;
	case W_LEFT: case W_CENTER: case W_RIGHT: pic_align(d, id, x, y); break;
	case W_JUSTIFY: pic_justify(d, x, y); break;
	case W_BULLETS: case W_NUMBERS: pic_list(s, id, x, y); break;
	case W_OUTDENT: case W_INDENT: pic_indent(d, id, x, y); break;
	case W_TABLE: pic_table(d, x, y); break;
	case W_PICTURE: theme_icon(s, "image-x-generic", x, y); break;
	case W_LINK: theme_icon(s, "internet-web-browser", x, y); break;
	case W_MARKER: y--, letters(s, bold, x + 6, y + 15, K, "ab"), fill(d, x + 5, y + 18, 15, 4, off ? K : h->fill); break;
	case W_SPELL: pic_spell(s, small, x, y); break;
	case W_MARKS: pic_marks(s, x, y); break;
	case W_VALIGN: pic_valign(d, x, y); break;
	case W_WRAP: pic_wrap(d, x, y); break;
	case W_MERGE: pic_merge(s, small, x, y); break;
	case W_MONEY: case W_PERCENT: case W_THOUSANDS: pic_format(s, bold, id, x, y, h); break;
	case W_MORE_DEC: case W_LESS_DEC: pic_decimals(s, small, id, x, y); break;
	case W_BORDERS: pic_borders(d, x, y); break;
	case W_FILL: y--, fill(d, x + 6, y + 6, 13, 9, off ? C_FACE : C_WINDOW), box(d, x + 6, y + 6, 13, 9, K), fill(d, x + 5, y + 18, 15, 4, off ? K : h->fill); break;
	case W_SLIDE: pic_slide(d, x, y); break;
	case W_DESIGN: pic_design(d, x, y); break;
	case W_PLAY: pic_play(d, x, y); break;
	case W_POINTER: pic_pointer(d, x, y); break;
	case W_LINE: case W_ARROW: pic_line(d, id, x, y); break;
	case W_BOX: fill(d, x + 5, y + 7, 16, 12, off ? C_FACE : C_WINDOW), box(d, x + 5, y + 7, 16, 12, K); break;
	case W_OVAL: pic_oval(d, x, y); break;
	case W_TEXTBOX: fill(d, x + 5, y + 6, 16, 14, off ? C_FACE : C_WINDOW), box(d, x + 5, y + 6, 16, 14, K), letters(s, small, x + 8, y + 15, K, "A"), fill(d, x + 15, y + 9, 4, 1, C_SHADOW), fill(d, x + 15, y + 12, 4, 1, C_SHADOW), fill(d, x + 8, y + 17, 11, 1, C_SHADOW); break;
	case W_SHAPES: pic_shapes(d, x, y); break;
	case W_PEN: pic_pen(d, x, y, h); break;
	case W_WEIGHT: pic_weight(d, x, y); break;
	case W_SHADOW: fill(d, x + 9, y + 10, 12, 10, C_SHADOW), fill(d, x + 6, y + 7, 12, 10, off ? C_FACE : C_WINDOW), box(d, x + 6, y + 7, 12, 10, K); break;
	case W_GROW: case W_SHRINK: pic_resize(s, id, x, y); break;
	case W_COLOR: y--, letters(s, bold, x + 9, y + 15, K, "A"), fill(d, x + 5, y + 18, 15, 4, off ? K : h->color); break;
	case W_SIDE: pic_side(d, x, y); break;
	case W_PREV: case W_NEXT: pic_page_step(d, id, x, y); break;
	case W_ZOOM_IN: case W_ZOOM_OUT: pic_zoom(d, id, x, y); break;
	case W_FIT_WIDE: case W_FIT_PAGE: pic_fit(d, id, x, y); break;
	case W_HAND: pic_hand(d, x, y); break;
	case W_STRIKE: pic_strike(s, x, y); break;
	case W_INK: pic_ink(d, x, y, h); break;
	case W_NOTE: pic_note(d, x, y); break;
	case W_SIGN: pic_sign(d, x, y); break;
	default: break;
	}
}

/* ---------- the bar ---------- */

typedef struct { const Tool *t; int n, lit, held, arrow; ToolHost *h; Time last; int last_i; } Bar;

static int arrowed(int id)
{
	return id == W_UNDO || id == W_REDO || id == W_SUM || id == W_VALIGN || id == W_BORDERS || id == W_FILL || id == W_COLOR || id == W_PASTE || id == W_MARKER || id == W_TABLE || id == W_SLIDE || id == W_SHAPES || id == W_PEN || id == W_WEIGHT || id == W_INK;
}

static int wide(const Tool *t)
{
	return t->id == W_SEP ? 9 : t->id == W_ROOM ? t->w : ((t->id >= W_BOLD && t->id <= W_VALIGN) || (t->id >= W_JUSTIFY && t->id <= W_INDENT) || (t->id >= W_POINTER && t->id <= W_TEXTBOX) || t->id == W_GROW || t->id == W_SHRINK || t->id == W_PREV || t->id == W_NEXT || t->id == W_HAND || t->id == W_STRIKE ? 24 : 27) + (arrowed(t->id) ? 9 : 0);
}

int tools_x(const Widget *w, int i)
{
	const Bar *b = w->data;
	int x = w->x + 6;
	for (int k = 0; k < i; k++)
		x += wide(&b->t[k]);
	return x;
}

/* how many of them there's room for: the rest are in the menu of a ">>" at the end */
enum { MORE_W = 15 };
static int fitting(const Widget *w)
{
	const Bar *b = w->data;
	int x = 6, room = w->w - 2 < tools_x(w, b->n) - w->x ? w->w - MORE_W - 4 : INT_MAX, i = 0;
	while (i < b->n && (x += wide(&b->t[i])) <= room)
		i++;
	return i;
}

int tools_shown(const Widget *w, int i) { return i < fitting(w); }

static Bar *more_of;   /* (whose menu that is, and where) */
static int more_x, more_y;
static void more_chosen(UiWindow *win, int id)
{
	int t = more_of->t[id - 1].id;
	(void)win;
	more_of->h->run(t, t == W_VALIGN || t == W_BORDERS || t == W_FILL || t == W_COLOR || t == W_MARKER || t == W_TABLE || t == W_SHAPES || t == W_PEN || t == W_WEIGHT, 1, more_x, more_y);   /* (those: their own menu or colours) */
}

static void more_menu(Widget *w)
{
	UiMenuItem m[48] = {{0}};
	Bar *b = w->data;
	int n = 0;
	for (int i = fitting(w); i < b->n && n < 48; i++)
		if (b->t[i].id >= W_NEW) {
			unsigned st = b->h->state(b->t[i].id);
			m[n++] = (UiMenuItem){.label = _(b->t[i].tip), .id = i + 1, .disabled = (st & TOOL_OFF) != 0, .checked = (st & TOOL_ON) != 0};
		} else if (b->t[i].id == W_SEP && n && !m[n - 1].separator)
			m[n++].separator = 1;
	more_of = b;
	ui_root_off(w, w->w - MORE_W - 2, w->h - 2, &more_x, &more_y);
	ui_menu(w->win, m, n, more_x, more_y, more_chosen);
}

static void bar_draw(Widget *w, Surface *s)
{
	const Bar *b = w->data;
	int shown = fitting(w);
	band_draw(s, w->x, w->y, w->w, w->h);
	int x = w->x + 6, y = w->y + 2;
	if (shown < b->n) {
		int mx = w->x + w->w - MORE_W - 2;
		if (b->lit == b->n)
			band_button(s, mx, y, MORE_W, 26, 0);
		for (int k = 0; k < 2; k++)
			for (int j = 0; j < 5; j++)
				fill(s->pm, mx + 3 + k * 4 + (j < 3 ? j : 4 - j), y + 6 + j, 2, 1, C_TEXT);
	}
	for (int i = 0; i < shown; x += wide(&b->t[i++])) {
		const Tool *t = &b->t[i];
		if (t->id == W_SEP)
			band_sep(s->pm, x + 3, y + 2, 22);
		if (t->id < W_NEW)
			continue;
		unsigned st = b->h->state(t->id);
		int in = b->held == i && b->lit == i;
		if (!(st & TOOL_OFF) && (st & TOOL_ON || b->lit == i)) {
			int a = arrowed(t->id) ? 11 : 0, all = wide(t);
			if (a && b->lit == i)
				band_button(s, x, y, all - a, 26, st & TOOL_ON || (in && !b->arrow)), band_button(s, x + all - a, y, a, 26, in && b->arrow);
			else
				band_button(s, x, y, all, 26, st & TOOL_ON || in);
		}
		off = (st & TOOL_OFF) != 0, K = off ? C_GRAYTEXT : C_TEXT;
		picture(s, t->id, x, y, b->h);
		if (arrowed(t->id))
			down(s->pm, x + wide(t) - 8, y);
	}
	off = 0;
}

static int bar_event(Widget *w, XEvent *e)
{
	Bar *b = w->data;
	int ex = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, ey = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y, x = w->x + 6, hit = -1, shown = fitting(w);
	if (e->type == MotionNotify || e->type == ButtonPress || e->type == ButtonRelease)
		for (int i = 0; i < shown && ey >= w->y && ey < w->y + w->h; x += wide(&b->t[i++]))
			if (b->t[i].id >= W_NEW && ex >= x && ex < x + wide(&b->t[i])) {
				hit = i;
				break;
			}
	if (shown < b->n && b->held < 0 && ex >= w->x + w->w - MORE_W - 2 && ey >= w->y && ey < w->y + w->h && e->type != LeaveNotify) {
		if (b->lit != b->n)
			b->lit = b->n, b->h->tip(NULL), ui_damage(w);
		if (e->type == ButtonPress && e->xbutton.button == Button1)
			more_menu(w);
		return 1;
	}
	int gone = hit >= 0 && b->h->state(b->t[hit].id) & TOOL_OFF, over = hit;
	if (hit >= 0 && b->held < 0)
		b->arrow = arrowed(b->t[hit].id) && ex >= x + wide(&b->t[hit]) - 11;
	if (e->type == LeaveNotify)
		hit = over = -1;
	if (hit != b->lit) {
		b->lit = hit;
		b->h->tip(over >= 0 ? _(b->t[over].tip) : NULL);
		ui_damage(w);
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1 && hit >= 0 && !gone) {
		int rx, ry;
		b->held = hit;
		ui_damage(w);
		if (b->arrow) {   /* (its menu: as soon as it's pressed) */
			b->held = -1;
			ui_root_off(w, x - w->x, w->h - 2, &rx, &ry);
			b->h->run(b->t[hit].id, 1, 1, rx, ry);
		}
	} else if (e->type == ButtonRelease && b->held >= 0) {
		int i = b->held, times = e->xbutton.time - b->last < 400 && b->last_i == i ? 2 : 1;
		b->held = -1, b->last = e->xbutton.time, b->last_i = i;
		ui_damage(w);
		if (hit == i)
			b->h->run(b->t[i].id, 0, times, 0, 0);
	}
	return 1;
}

Widget *tools_add(UiWindow *win, int y, const Tool *t, int n, ToolHost *host)
{
	Widget *w = ui_add(win, UI_CUSTOM, 0, y, win->w, TOOLS_H, "");
	Bar *b = calloc(1, sizeof *b);
	if (!b)
		abort();
	*b = (Bar){t, n, -1, -1, 0, host, 0, -1};
	w->data = b, w->draw = bar_draw, w->event = bar_event;
	return w;
}

void works_aside(UiWindow *box, UiWindow *owner, int x, int y, int w, int h)
{
	int bx, by, x0, y0, x1, y1, head = 26, gap = 10;   /* (head: its title bar) */
	ui_root_point(box, box->buf.mirror ? box->w : 0, 0, &bx, &by);
	ui_root_point(owner, x, y, &x0, &y0), ui_root_point(owner, x + w, y + h, &x1, &y1);
	if (x1 < x0) {   /* (a mirrored window) */
		int t = x0;
		x0 = x1, x1 = t;
	}
	if (bx > x1 || bx + box->w < x0 || by - head > y1 || by + box->h < y0)
		return;
	MonRect m = mon_at(ui_display(), dpx(bx), dpx(by));
	int below = y1 + gap + head, above = y0 - gap - box->h, foot = dlx(m.y + m.h) - 30;
	if (below + box->h > foot && above < dlx(m.y) + head)
		return;
	XMoveWindow(ui_display(), box->xwin, dpx(bx), dpx(below + box->h > foot ? above : below));
}

int works_inches(void)
{
	const char *m = nl_langinfo(_NL_MEASUREMENT_MEASUREMENT);   /* (1 metric, 2 inches) */
	return m && *m == 2;
}

/* ---------- any colour ---------- */

static UiWindow *any_win, *any_owner;
static Widget *any_w, *any_e;
static RGB any;
static void (*any_chosen)(int c);

static void any_shows(void)
{
	char t[16];
	snprintf(t, sizeof t, "#%02X%02X%02X", any.r, any.g, any.b);
	ui_set_text(any_e, t);
	ui_damage(any_w), ui_damage(any_e);
}
static void any_draw(Widget *w, Surface *s) { colorfield_draw(w, s, &any); }
static int any_event(Widget *w, XEvent *e)
{
	if (colorfield_event(w, e, &any))
		any_shows();
	return 1;
}
static void any_typed(Widget *w) { if (color_parse(w->text, &any)) ui_damage(any_w); }
static void any_gone(UiWindow *w) { (void)w, any_win = NULL; }
static void any_ok(Widget *w)
{
	RGB c = any;
	void (*f)(int) = any_chosen;
	ui_close(w->win);
	f(c.r << 16 | c.g << 8 | c.b);
}

void color_dialog(UiWindow *owner, int now, void (*chosen)(int c))
{
	enum { W = 300, H = 176 };
	if (any_win)
		ui_close(any_win);
	any_owner = owner, any = now < 0 ? (RGB){255, 255, 255} : (RGB){(unsigned char)(now >> 16), (unsigned char)(now >> 8), (unsigned char)now}, any_chosen = chosen;
	if (!(any_win = ui_window(_("Colors"), W, H, 1)))
		return;
	any_win->on_destroy = any_gone;
	any_w = ui_add(any_win, UI_CUSTOM, 12, 12, W - 24, 112, "");
	any_w->draw = any_draw, any_w->event = any_event;
	any_e = ui_add(any_win, UI_EDIT, 12, H - 34, 78, 21, "");
	any_e->on_change = any_typed;
	Widget *b = ui_add(any_win, UI_BUTTON, W - 12 - 75 * 2 - 6, H - 35, 75, 23, _("OK"));
	b->on_change = any_ok, b->is_default = 1;
	b = ui_add(any_win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	b->on_change = ui_close_clicked, b->is_cancel = 1;
	any_shows();
	XSetTransientForHint(ui_display(), any_win->xwin, owner->xwin);
	ui_show(any_win);
}

/* ---------- the palette ---------- */

static const unsigned swatch[40] = {
	0x000000, 0x993300, 0x333300, 0x003300, 0x003366, 0x000080, 0x333399, 0x333333, 0x800000, 0xff6600, 0x808000, 0x008000, 0x008080, 0x0000ff, 0x666699, 0x808080,
	0xff0000, 0xff9900, 0x99cc00, 0x339966, 0x33cccc, 0x3366ff, 0x800080, 0x969696, 0xff00ff, 0xffcc00, 0xffff00, 0x00ff00, 0x00ffff, 0x00ccff, 0x993366, 0xc0c0c0,
	0xff99cc, 0xffcc99, 0xffff99, 0xccffcc, 0xccffff, 0x99ccff, 0xcc99ff, 0xffffff};
static struct { UiWindow *win; int x, y, now, lit; char usual[64]; void (*chosen)(int); } pal;
enum { PAL_W = 8 * 20 + 8, PAL_H = 5 * 20 + 34 + 24 };

void palette_open(UiWindow *win, int x, int y, const char *usual, int now, void (*chosen)(int c))
{
	pal.win = win, pal.x = x + PAL_W > win->w ? win->w - PAL_W - 2 : x, pal.y = y + PAL_H > win->h ? win->h - PAL_H - 2 : y, pal.now = now, pal.lit = -2, pal.chosen = chosen;
	setf(pal.usual, sizeof pal.usual, "%s", usual);
	ui_redraw(win);
}

static int pal_at(int x, int y)   /* (-1: the usual; -2: none) */
{
	x -= pal.x + 4, y -= pal.y + 4;
	if (x < 0 || y < 0 || x >= 160)
		return -2;
	if (y < 24)
		return -1;
	y -= 26;
	return y >= 0 && y < 100 ? y / 20 * 8 + x / 20 : y >= 102 && y < 124 ? 40 : -2;
}

int palette_event(XEvent *e)
{
	if (any_win && !ui_window_alive(any_owner))   /* (what was to have the colour is gone) */
		ui_close(any_win);
	if (!ui_window_alive(pal.win))
		pal.win = NULL;
	if (!pal.win)
		return 0;
	if (e->type == KeyPress || (e->type == ButtonPress && e->xbutton.window != pal.win->xwin) || (e->type == FocusOut && e->xfocus.mode == NotifyNormal && e->xfocus.detail != NotifyPointer)) {
		UiWindow *w = pal.win;
		pal.win = NULL;
		ui_redraw(w);
		return e->type == KeyPress;
	}
	if ((e->type != ButtonPress && e->type != MotionNotify && e->type != ButtonRelease) || e->xany.window != pal.win->xwin)
		return 0;
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y, i = pal_at(x, y);
	if (e->type == ButtonPress) {
		UiWindow *w = pal.win;
		pal.win = NULL;
		ui_redraw(w);
		if (e->xbutton.button != Button1)   /* (the wheel, the right one: only put away) */
			return 1;
		if (i == 40)
			color_dialog(w, pal.now, pal.chosen);
		else if (i > -2)
			pal.chosen(i < 0 ? -1 : (int)swatch[i]);
	} else if (e->type == MotionNotify && i != pal.lit)
		pal.lit = i, ui_redraw(pal.win);
	return 1;
}

static void swatches(Surface *s, int x, int y, int now, int lit)
{
	for (int i = 0; i < 40; i++) {
		int cx = x + i % 8 * 20, cy = y + i / 8 * 20;
		RGB c = {(unsigned char)(swatch[i] >> 16), (unsigned char)(swatch[i] >> 8), (unsigned char)swatch[i]};
		if (i == lit || now == (int)swatch[i])
			band_button(s, cx, cy, 20, 20, now == (int)swatch[i]);
		fill(s->pm, cx + 4, cy + 4, 12, 12, c), box(s->pm, cx + 4, cy + 4, 12, 12, C_SHADOW);
	}
}
void swatches_show(Surface *s, int x, int y, int now) { fill(s->pm, x, y, 160, 100, C_FACE), swatches(s, x, y, now, -1); }
int swatches_at(int x, int y) { return x >= 0 && y >= 0 && x < 160 && y < 100 ? (int)swatch[y / 20 * 8 + x / 20] : -1; }

void swatch_button(Surface *s, const Widget *w, int some, uint32_t c)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	if (some)
		fill(s->pm, w->x + 5, w->y + 5, w->w - 10, w->h - 10, C_DKSHADOW), fill(s->pm, w->x + 6, w->y + 6, w->w - 12, w->h - 12, rgb(c));
}

void palette_draw(UiWindow *win, Surface *s)
{
	if (pal.win != win)
		return;
	Pixmap d = s->pm;
	int x = pal.x, y = pal.y;
	fill(d, x, y, PAL_W, PAL_H, C_FACE), bevel(d, x, y, PAL_W, PAL_H, BEVEL_WINDOW);
	if (pal.lit == -1 || pal.now == -1)
		band_button(s, x + 4, y + 4, 160, 22, pal.now == -1);
	font_draw_fit(ui_font(0), s, x + 4 + (160 - font_width(ui_font(0), pal.usual, -1)) / 2, y + 19, 156, C_TEXT, pal.usual);
	if (pal.lit == 40)
		band_button(s, x + 4, y + 132, 160, 22, 0);
	const char *more = _("More Colors...");
	font_draw_fit(ui_font(0), s, x + 4 + (160 - font_width(ui_font(0), more, -1)) / 2, y + 147, 156, C_TEXT, more);
	swatches(s, x + 4, y + 30, pal.now, pal.lit);
}

void follow_link(const char *to)
{
	if (!*to || *to == '#' || *to == '-')
		return;
	sys_spawn((char *const[]){"xdg-open", (char *)to, NULL});
}

static char tip_text[128];
static Widget *tips_in;

void works_tips_in(Widget *status) { tips_in = status; }
const char *works_tip_now(void) { return tip_text; }
void works_tip(const char *t)
{
	setf(tip_text, sizeof tip_text, "%s", t ? t : "");
	if (tips_in)
		ui_damage(tips_in);
}

int works_zooms(UiMenuItem *m, const int *zooms, int zoom, int id, const char *fits, int fits_id)
{
	static char t[7][8];
	for (int i = 0; i < 7; i++) {
		snprintf(t[i], sizeof t[i], "%d%%", zooms[i]);
		m[i] = (UiMenuItem){.label = t[i], .id = id + i, .radio = 1, .checked = zoom == zooms[i]};
	}
	if (fits)
		m[7] = (UiMenuItem){.label = fits, .id = fits_id, .radio = 1, .checked = !zoom};
	return fits ? 8 : 7;
}

void works_menu_over(Widget *status, int x, const UiMenuItem *m, int n, void (*run)(UiWindow *uw, int id))
{
	int rx, ry;
	ui_root_off(status, x, 0, &rx, &ry);
	ui_menu(status->win, m, n, rx, ry - ui_menu_height(m, n), run);
}

void works_cursor(UiWindow *win, int shape)
{
	static Cursor made[XC_num_glyphs];
	static int now = -2;
	if (shape == now)
		return;
	now = shape;
	if (shape >= 0 && !made[shape])
		made[shape] = XCreateFontCursor(ui_display(), (unsigned)shape);
	if (shape >= 0)
		XDefineCursor(ui_display(), win->xwin, made[shape]);
	else
		XUndefineCursor(ui_display(), win->xwin);
}

void works_place(const char *path, char *dir, size_t n)
{
	if (*path)
		snprintf(dir, n, "%s", path);
	else if (!config_user_dir("DOCUMENTS", "Documents", dir, n))
		snprintf(dir, n, "%s", getenv("HOME") ? getenv("HOME") : "/");
}

/* the table's button drops a grid down: as many rows and columns as are swept over */
static struct { UiWindow *win; int x, y, r, c; void (*table)(int rows, int cols); void (*another)(void); } sweep;
enum { SW = 18, SR = 8, SC = 10 };
void sweep_open(UiWindow *win, const Widget *bar, int i, void (*table)(int rows, int cols), void (*another)(void))
{
	sweep.win = win, sweep.r = sweep.c = 0, sweep.table = table, sweep.another = another;
	sweep.x = tools_shown(bar, i) ? tools_x(bar, i) : win->w - SC * SW - 12, sweep.y = bar->y + TOOLS_H - 2;
	ui_redraw(win);
}
void sweep_close(void) { sweep.win = NULL; }

void sweep_draw(UiWindow *win, Surface *s)
{
	if (sweep.win != win)
		return;
	int w = SC * SW + 8, h = SR * SW + 26;
	char t[48];
	fill(s->pm, sweep.x, sweep.y, w, h, C_FACE), bevel(s->pm, sweep.x, sweep.y, w, h, BEVEL_RAISED);
	for (int r = 0; r < SR; r++)
		for (int c = 0; c < SC; c++) {
			int in = r < sweep.r && c < sweep.c, x = sweep.x + 5 + c * SW, y = sweep.y + 5 + r * SW;
			fill(s->pm, x, y, SW - 2, SW - 2, C_SHADOW), fill(s->pm, x + 1, y + 1, SW - 4, SW - 4, in ? C_SELECT : C_WINDOW);
		}
	if (sweep.r)
		snprintf(t, sizeof t, "%d x %d", sweep.r, sweep.c);
	else
		snprintf(t, sizeof t, "%s", _("Another size..."));
	font_draw(ui_font(0), s, sweep.x + (w - font_width(ui_font(0), t, -1)) / 2, sweep.y + h - 8, C_TEXT, t, -1);
}

int sweep_event(XEvent *e)
{
	UiWindow *win = sweep.win;
	if (!win || (e->type != MotionNotify && e->type != ButtonPress && e->type != ButtonRelease && e->type != KeyPress))
		return 0;
	if (e->type == KeyPress || e->xany.window != win->xwin) {
		if (e->type == MotionNotify)
			return 0;
		sweep_close(), ui_redraw(win);
		return e->type == KeyPress;
	}
	int x = (e->type == MotionNotify ? e->xmotion.x : e->xbutton.x) - sweep.x - 5, y = (e->type == MotionNotify ? e->xmotion.y : e->xbutton.y) - sweep.y - 5, in = x >= -5 && y >= -5 && x < SC * SW + 3 && y < SR * SW + 21;
	int c = in && y < SR * SW && y >= 0 && x >= 0 ? x / SW + 1 : 0, r = c ? y / SW + 1 : 0;
	c = c > SC ? 0 : c, r = c ? r : 0;
	if (r != sweep.r || c != sweep.c)
		sweep.r = r, sweep.c = c, ui_redraw(win);
	if (e->type == ButtonPress || (e->type == ButtonRelease && r)) {
		sweep_close(), ui_redraw(win);
		if (e->xbutton.button != Button1)   /* (the wheel, the right one: only put away) */
			;
		else if (r)
			sweep.table(r, c);
		else if (in)
			sweep.another();
	}
	return 1;
}

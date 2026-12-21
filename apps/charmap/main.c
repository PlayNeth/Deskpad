/* deskpad-charmap: Character Map, as Windows' is: a font's characters in a grid (only the ones it has), the one
 * held down shown bigger, its Unicode name below; chosen into "Characters to copy" and copied. Advanced view:
 * grouped by Unicode's blocks, or found by name. The names and blocks are Unicode's own files
 * (UnicodeData.txt, Blocks.txt: unicode-character-database); without them, the code points are shown alone. */
#define _GNU_SOURCE
#include "clip.h"
#include "i18n.h"
#include "ui.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define COLS 20
#define ROWS 10
#define CELL 22
#define GRID_W (COLS * CELL + 1)
#define GRID_H (ROWS * CELL + 1)
#define MAX_BLOCKS 400

static UiWindow *win;
static Widget *font_c, *grid, *copy_e, *adv, *group_c, *block_c, *search_e, *search_b, *status, *l_group, *l_block,
              *l_search;
static char **families;
static int nfamilies;
static uint32_t *chars;   /* (the font's characters, as shown: all of them, a block's, or what was found) */
static int nchars, sel, held = -1;
static FcCharSet *charset;   /* (what the font has) */
static BFont *cell_font, *big_font;
static UiBar bar = {.line = 1};   /* (in rows) */

/* ---------- Unicode's files ---------- */

typedef struct { const char *p; size_t len; } Map;
static Map udata;
static struct { uint32_t lo, hi; char name[64]; } blocks[MAX_BLOCKS];
static int nblocks;

static void setf(char *out, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void setf(char *out, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(out, n, fmt, ap);
	va_end(ap);
}

static FILE *ucd_open(const char *name, char *path, size_t n)
{
	const char *env = getenv("DESKPAD_UNICODE_DIR");
	const char *dirs[] = {env && *env ? env : "/usr/share/unicode", "/usr/share/unicode", "/usr/share/unicode-data",
	                      "/usr/share/unicode/ucd"};
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		setf(path, n, "%s/%s", dirs[i], name);
		FILE *f = fopen(path, "r");
		if (f)
			return f;
	}
	return NULL;
}

static void load_ucd(void)
{
	char path[512];
	FILE *f = ucd_open("UnicodeData.txt", path, sizeof path);
	if (f) {
		struct stat st;
		if (fstat(fileno(f), &st) == 0 && st.st_size > 0) {
			void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fileno(f), 0);
			if (m != MAP_FAILED)
				udata.p = m, udata.len = (size_t)st.st_size;
		}
		fclose(f);
	}
	f = ucd_open("Blocks.txt", path, sizeof path);
	char line[256];
	while (f && fgets(line, sizeof line, f) && nblocks < MAX_BLOCKS) {   /* ("0000..007F; Basic Latin") */
		unsigned lo, hi;
		char name[64];
		if (line[0] != '#' && sscanf(line, "%x..%x; %63[^\n]", &lo, &hi, name) == 3) {
			blocks[nblocks].lo = lo, blocks[nblocks].hi = hi;
			setf(blocks[nblocks++].name, sizeof blocks[0].name, "%s", name);
		}
	}
	if (f)
		fclose(f);
}

/* "LATIN SMALL LETTER E WITH ACUTE" as Windows shows it: "Latin Small Letter E With Acute" */
static void title_case(char *s)
{
	int start = 1;
	for (; *s; s++) {
		if (isalpha((unsigned char)*s))
			*s = start ? (char)toupper((unsigned char)*s) : (char)tolower((unsigned char)*s);
		start = *s == ' ' || *s == '-';
	}
}

/* a character's name, from UnicodeData.txt ("00E9;LATIN SMALL LETTER E WITH ACUTE;Ll;..."); its ranges ("<CJK
   Ideograph, First>") named as Unicode names their characters */
static int char_name(uint32_t c, char *out, size_t n)
{
	*out = 0;
	if (!udata.p)
		return 0;
	char key[16];
	int kl = snprintf(key, sizeof key, "\n%04X;", c);
	const char *end = udata.p + udata.len, *l = memmem(udata.p, udata.len, key, (size_t)kl);
	if (l)
		l += kl;
	else if (udata.len >= (size_t)kl - 1 && !memcmp(udata.p, key + 1, (size_t)kl - 1))   /* (the first line: no newline before it) */
		l = udata.p + kl - 1;
	if (l) {
		const char *semi = memchr(l, ';', (size_t)(end - l));
		if (!semi)
			return 0;
		if (*l == '<') {   /* (a control: its old name, field 10, when it has one) */
			const char *f = semi;
			for (int k = 0; k < 9 && f; k++)
				f = memchr(f + 1, ';', (size_t)(end - f - 1));
			const char *fe = f ? memchr(f + 1, ';', (size_t)(end - f - 1)) : NULL;
			if (fe && fe > f + 1)
				setf(out, n, "%.*s", (int)(fe - f - 1), f + 1);
			else
				setf(out, n, "%.*s", (int)(semi - l), l);
		} else
			setf(out, n, "%.*s", (int)(semi - l), l);
		title_case(out);
		return 1;
	}
	if ((c >= 0x4e00 && c <= 0x9fff) || (c >= 0x3400 && c <= 0x4dbf) || (c >= 0x20000 && c <= 0x323af)) {
		setf(out, n, "CJK Unified Ideograph-%04X", c);
		return 1;
	}
	if (c >= 0xac00 && c <= 0xd7a3) {
		setf(out, n, "Hangul Syllable");
		return 1;
	}
	return 0;
}

/* ---------- the font ---------- */

static void load_families(void)
{
	FcPattern *p = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, NULL);
	FcFontSet *fs = FcFontList(NULL, p, os);
	for (int i = 0; fs && i < fs->nfont; i++) {
		FcChar8 *fam;
		if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &fam) != FcResultMatch)
			continue;
		int dup = 0;
		for (int k = 0; k < nfamilies && !dup; k++)
			dup = !strcmp(families[k], (const char *)fam);
		if (dup)
			continue;
		char **nf = realloc(families, (size_t)(nfamilies + 1) * sizeof *nf);
		if (!nf)
			break;
		families = nf;
		if ((families[nfamilies] = strdup((const char *)fam)))
			nfamilies++;
	}
	if (fs)
		FcFontSetDestroy(fs);
	FcObjectSetDestroy(os);
	FcPatternDestroy(p);
	for (int i = 1; i < nfamilies; i++)   /* (alphabetical, as the user's language has it) */
		for (int k = i; k > 0 && i18n_collate(families[k - 1], families[k]) > 0; k--) {
			char *t = families[k];
			families[k] = families[k - 1], families[k - 1] = t;
		}
}

static void fill_chars(void);

static void open_font(void)
{
	const char *fam = font_c->value >= 0 && font_c->value < nfamilies ? families[font_c->value] : "sans";
	if (charset)
		FcCharSetDestroy(charset);
	charset = FcCharSetCreate();
	FcPattern *p = FcPatternCreate();   /* (what every style of the family has, together) */
	FcPatternAddString(p, FC_FAMILY, (const FcChar8 *)fam);
	FcObjectSet *os = FcObjectSetBuild(FC_CHARSET, NULL);
	FcFontSet *fs = FcFontList(NULL, p, os);
	for (int i = 0; fs && i < fs->nfont; i++) {
		FcCharSet *cs;
		if (FcPatternGetCharSet(fs->fonts[i], FC_CHARSET, 0, &cs) == FcResultMatch)
			FcCharSetMerge(charset, cs, NULL);
	}
	if (fs)
		FcFontSetDestroy(fs);
	FcObjectSetDestroy(os);
	FcPatternDestroy(p);
	char pat[512];
	if (cell_font)
		font_close(cell_font);
	if (big_font)
		font_close(big_font);
	setf(pat, sizeof pat, "%s:pixelsize=15", fam);
	cell_font = font_open(ui_display(), pat);
	setf(pat, sizeof pat, "%s:pixelsize=36", fam);
	big_font = font_open(ui_display(), pat);
	fill_chars();
}

static int wanted(uint32_t c)   /* (shown: a character the font has, that isn't a control or a space's stand-in) */
{
	return c >= 0x20 && !(c >= 0x7f && c < 0xa0) && !(c >= 0xd800 && c < 0xe000) && FcCharSetHasChar(charset, c);
}

static void add_char(uint32_t c)
{
	static int cap;
	if (nchars == cap) {
		int nc = cap ? cap * 2 : 1024;
		uint32_t *n = realloc(chars, (size_t)nc * sizeof *n);
		if (!n)
			return;
		chars = n, cap = nc;
	}
	chars[nchars++] = c;
}

/* the characters to show: the font's, within the block chosen (Advanced view), or matching what was searched */
static char found_query[128];

static void fill_chars(void)
{
	nchars = 0;
	uint32_t lo = 0, hi = 0x10ffff;
	int b = adv->value && group_c->value == 1 ? block_c->value : -1;
	if (b >= 0 && b < nblocks)
		lo = blocks[b].lo, hi = blocks[b].hi;
	if (adv->value && *found_query && udata.p) {   /* (by name: every line of UnicodeData whose name has the words) */
		char want[128], name[160], low[160];
		i18n_fold(found_query, want, sizeof want);
		for (const char *l = udata.p, *end = udata.p + udata.len; l < end;) {
			const char *e = memchr(l, '\n', (size_t)(end - l));
			if (!e)
				e = end;
			const char *semi = memchr(l, ';', (size_t)(e - l));
			if (semi) {
				uint32_t c = (uint32_t)strtoul(l, NULL, 16);
				if (c >= lo && c <= hi && wanted(c)) {
					const char *ne = memchr(semi + 1, ';', (size_t)(e - semi - 1));
					setf(name, sizeof name, "%.*s", ne ? (int)(ne - semi - 1) : 0, semi + 1);
					i18n_fold(name, low, sizeof low);
					if (strstr(low, want))
						add_char(c);
				}
			}
			l = e + 1;
		}
	} else {
		FcChar32 map[FC_CHARSET_MAP_SIZE], next, base;
		for (base = FcCharSetFirstPage(charset, map, &next); base != FC_CHARSET_DONE;
		     base = FcCharSetNextPage(charset, map, &next))
			for (int w = 0; w < FC_CHARSET_MAP_SIZE; w++)
				for (int k = 0; k < 32 && map[w] >> k; k++)
					if (map[w] >> k & 1) {
						uint32_t c = base + (uint32_t)w * 32 + (uint32_t)k;
						if (c >= lo && c <= hi && wanted(c))
							add_char(c);
					}
	}
	sel = 0;
	bar.first = 0;
	ui_redraw(win);
}

/* ---------- the grid ---------- */

static int encode(uint32_t c, char *out)
{
	if (c < 0x80) {
		out[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		out[0] = (char)(0xc0 | c >> 6), out[1] = (char)(0x80 | (c & 63));
		return 2;
	}
	if (c < 0x10000) {
		out[0] = (char)(0xe0 | c >> 12), out[1] = (char)(0x80 | (c >> 6 & 63)), out[2] = (char)(0x80 | (c & 63));
		return 3;
	}
	out[0] = (char)(0xf0 | c >> 18), out[1] = (char)(0x80 | (c >> 12 & 63)), out[2] = (char)(0x80 | (c >> 6 & 63));
	out[3] = (char)(0x80 | (c & 63));
	return 4;
}

static void glyph(BFont *f, Surface *s, uint32_t c, int x, int y, int w, int h, RGB col)
{
	char u[5];
	int n = encode(c, u);
	u[n] = 0;
	int gw = font_width(f, u, n);
	font_draw(f, s, x + (w - gw) / 2, y + (h - font_height(f)) / 2 + font_ascent(f), col, u, n);
}

static int total_rows(void)
{
	return (nchars + COLS - 1) / COLS;
}

static void draw_grid(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bar.vis = ROWS, bar.total = total_rows(), bar.owner = w;
	ui_bar_clamp(&bar);
	for (int r = 0; r <= ROWS; r++)   /* (the lines between the cells) */
		line(pm, w->x, w->y + r * CELL, w->x + GRID_W - 1, w->y + r * CELL, C_SHADOW);
	for (int c = 0; c <= COLS; c++)
		line(pm, w->x + c * CELL, w->y, w->x + c * CELL, w->y + GRID_H - 1, C_SHADOW);
	if (!cell_font)
		return;
	int sx = -1, sy = -1;
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < COLS; c++) {
			int i = (bar.first + r) * COLS + c;
			if (i >= nchars)
				break;
			int x = w->x + c * CELL + 1, y = w->y + r * CELL + 1;
			if (i == sel) {
				fill(pm, x, y, CELL - 1, CELL - 1, C_SELECT);
				sx = x, sy = y;
			}
			draw_clip(s, x, y, CELL - 1, CELL - 1);   /* (a wide one cut at its cell's edges) */
			glyph(cell_font, s, chars[i], x, y, CELL - 1, CELL - 1, i == sel ? C_SELTEXT : C_TEXT);
			draw_unclip(s);
		}
	if (held >= 0 && held == sel && sx >= 0 && big_font) {   /* (the one held: bigger, over its neighbours) */
		int bs = 52, bx = sx + (CELL - bs) / 2, by = sy + (CELL - bs) / 2;
		if (bx < w->x)
			bx = w->x;
		if (by < w->y)
			by = w->y;
		if (bx + bs > w->x + GRID_W)
			bx = w->x + GRID_W - bs;
		if (by + bs > w->y + GRID_H)
			by = w->y + GRID_H - bs;
		fill(pm, bx, by, bs, bs, C_WINDOW);
		bevel(pm, bx, by, bs, bs, BEVEL_RAISED);
		glyph(big_font, s, chars[sel], bx, by, bs, bs, C_TEXT);
	}
	if (bar.total > bar.vis)
		ui_scrollbar(pm, w->x + GRID_W + 1, w->y, GRID_H, bar.first, bar.vis, bar.total);
}

static void show_status(void)
{
	char t[300] = "", name[200];
	if (sel >= 0 && sel < nchars) {
		uint32_t c = chars[sel];
		if (char_name(c, name, sizeof name))
			setf(t, sizeof t, "U+%04X: %s", c, name);
		else
			setf(t, sizeof t, "U+%04X", c);
	}
	ui_set_text(status, t);
	ui_damage(status);
}

static void choose(int i)
{
	if (i < 0 || i >= nchars)
		return;
	sel = i;
	int row = i / COLS;
	if (row < bar.first)
		bar.first = row;
	if (row >= bar.first + ROWS)
		bar.first = row - ROWS + 1;
	ui_damage(grid);
	show_status();
}

static void add_to_copy(void)
{
	if (sel < 0 || sel >= nchars)
		return;
	char u[5];
	int n = encode(chars[sel], u);
	u[n] = 0;
	if (strlen(copy_e->text) + (size_t)n < sizeof copy_e->text - 1) {
		strcat(copy_e->text, u);
		copy_e->caret = (int)strlen(copy_e->text);
		copy_e->all_selected = 0;
		ui_damage(copy_e);
	}
}

static int grid_event(Widget *w, XEvent *e)
{
	static int on_bar;
	int x = e->xbutton.x - w->x, y = e->xbutton.y - w->y;
	if (e->type == ButtonPress) {
		int b = (int)e->xbutton.button;
		if (b == Button4 || b == Button5) {
			bar.first += b == Button4 ? -3 : 3;
			ui_bar_clamp(&bar);
			ui_damage(w);
			return 1;
		}
		if (b != Button1)
			return 0;
		if (x >= GRID_W) {
			on_bar = 1;
			ui_bar_press(&bar, y, GRID_H);
			return 1;
		}
		if (x < 0 || y < 0 || y >= GRID_H)
			return 1;
		int i = (bar.first + y / CELL) * COLS + x / CELL;
		static Time last;
		static int last_i = -1;
		if (i >= 0 && i < nchars) {
			int dbl = i == last_i && e->xbutton.time - last < 400;
			last = e->xbutton.time, last_i = i;
			held = i;
			choose(i);
			if (dbl)   /* (a double-click: into Characters to copy) */
				add_to_copy();
		}
		return 1;
	}
	if (e->type == MotionNotify) {
		if (on_bar)
			ui_bar_motion(&bar, e->xmotion.y - w->y);
		else if (held >= 0) {   /* (dragged: the one under it, bigger) */
			int mx = e->xmotion.x - w->x, my = e->xmotion.y - w->y;
			if (mx >= 0 && my >= 0 && mx < GRID_W && my < GRID_H) {
				int i = (bar.first + my / CELL) * COLS + mx / CELL;
				if (i < nchars && i != sel) {
					held = i;
					choose(i);
				}
			}
		}
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (on_bar)
			ui_bar_release(&bar);
		on_bar = 0;
		held = -1;
		ui_damage(w);
		return 1;
	}
	return 0;
}

static int grid_key(Widget *w, KeySym sym, const char *chars_, int n, unsigned state)
{
	(void)w, (void)chars_, (void)n, (void)state;
	int i = sel;
	switch (sym) {
	case XK_Left: i--; break;
	case XK_Right: i++; break;
	case XK_Up: i -= COLS; break;
	case XK_Down: i += COLS; break;
	case XK_Page_Up: i -= COLS * ROWS; break;
	case XK_Page_Down: i += COLS * ROWS; break;
	case XK_Home: i = 0; break;
	case XK_End: i = nchars - 1; break;
	case XK_space:
	case XK_Return:
	case XK_KP_Enter:
		add_to_copy();
		return 1;
	default:
		return 0;
	}
	if (i < 0)
		i = 0;
	if (i >= nchars)
		i = nchars - 1;
	choose(i);
	return 1;
}

/* ---------- the controls ---------- */

static void font_changed(Widget *w)
{
	(void)w;
	open_font();
	show_status();
}

static void select_clicked(Widget *w)
{
	(void)w;
	add_to_copy();
}

static void copy_clicked(Widget *w)
{
	(void)w;
	if (*copy_e->text)
		clip_set_text(copy_e->text);
}

static void layout(void);

static void adv_toggled(Widget *w)
{
	(void)w;
	layout();
	fill_chars();
	show_status();
}

static void group_changed(Widget *w)
{
	(void)w;
	block_c->disabled = group_c->value != 1;
	fill_chars();
	show_status();
}

static void search_clicked(Widget *w)
{
	(void)w;
	setf(found_query, sizeof found_query, "%s", search_e->text);
	fill_chars();
	show_status();
}

#define W (12 + GRID_W + UI_SCROLL_W + 2 + 12)

static void layout(void)
{
	int a = adv->value, H = a ? 430 : 360;
	l_group->hidden = group_c->hidden = l_block->hidden = block_c->hidden = l_search->hidden = search_e->hidden =
	    search_b->hidden = !a;
	status->y = H - 24;
	XSizeHints *hints = XAllocSizeHints();   /* (a dialog's size is fixed: fixed again at the new one) */
	if (hints) {
		hints->flags = PMinSize | PMaxSize;
		hints->min_width = hints->max_width = W;
		hints->min_height = hints->max_height = H;
		ui_set_size_hints(win, hints);
		XFree(hints);
	}
	XResizeWindow(ui_display(), win->xwin, (unsigned)dpx(W), (unsigned)dpx(H));
	win->w = W, win->h = H;
	ui_redraw(win);
}

static int hook(XEvent *e)
{
	return clip_event(e);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-charmap");
	if (ui_init()) {
		fprintf(stderr, "deskpad-charmap: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	load_ucd();
	load_families();
	win = ui_window(_("Character Map"), W, 430, 1);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-charmap");
	int fw = ui_text_w(_("Font:"), 0) + 4;   /* (the boxes after their labels, however long) */
	fw = fw < 40 ? 40 : fw;
	ui_add(win, UI_LABEL, 12, 15, fw, 16, _("Font:"));
	font_c = ui_add(win, UI_COMBO, 16 + fw, 12, W - 28 - fw, 21, "");
	ui_set_items(font_c, (const char *const *)families, nfamilies);
	font_c->value = 0;
	const char *want = argc > 1 ? argv[1] : "DejaVu Sans";   /* (a font asked for, else a common one with a lot) */
	for (int i = 0; i < nfamilies; i++)
		if (!strcasecmp(families[i], want))
			font_c->value = i;
	font_c->on_change = font_changed;
	grid = ui_add(win, UI_CUSTOM, 12, 44, GRID_W + UI_SCROLL_W + 1, GRID_H, "");
	grid->draw = draw_grid;
	grid->event = grid_event;
	grid->on_text = grid_key;
	grid->keep_ltr = 1;   /* (the characters in their code's order, left to right, as Windows' Character Map keeps them) */
	int y = 44 + GRID_H + 12;
	int cw = ui_text_w(_("Characters to copy:"), 0) + 4;
	cw = cw < 120 ? 120 : cw;
	ui_add(win, UI_LABEL, 12, y + 4, cw, 16, _("Characters to copy:"));
	copy_e = ui_add(win, UI_EDIT, 14 + cw, y, W - 14 - cw - 12 - 80 - 6 - 80 - 6, 21, "");
	Widget *s = ui_add(win, UI_BUTTON, W - 12 - 80 - 6 - 80, y - 1, 80, 23, _("Select"));
	s->on_change = select_clicked;
	Widget *c = ui_add(win, UI_BUTTON, W - 12 - 80, y - 1, 80, 23, _("Copy"));
	c->on_change = copy_clicked;
	y += 32;
	int aw = ui_text_w(_("Advanced view"), 0) + 19;
	adv = ui_add(win, UI_CHECK, 12, y, aw < 200 ? 200 : aw, 18, _("Advanced view"));
	adv->on_change = adv_toggled;
	y += 28;
	l_group = ui_add(win, UI_LABEL, 12, y + 4, 90, 16, _("Group by:"));
	group_c = ui_add(win, UI_COMBO, 104, y, 160, 21, "");
	const char *const groups[] = {_("All"), _("Unicode Subrange")};
	ui_set_items(group_c, groups, nblocks ? 2 : 1);
	group_c->value = 0;
	group_c->on_change = group_changed;
	l_block = ui_add(win, UI_LABEL, 276, y + 4, 50, 16, _("Range:"));
	block_c = ui_add(win, UI_COMBO, 328, y, W - 328 - 12, 21, "");
	const char **bn = calloc((size_t)nblocks + 1, sizeof *bn);
	for (int i = 0; bn && i < nblocks; i++)
		bn[i] = blocks[i].name;
	ui_set_items(block_c, bn, nblocks);
	free(bn);
	block_c->value = 0;
	block_c->disabled = 1;
	block_c->on_change = group_changed;
	y += 30;
	l_search = ui_add(win, UI_LABEL, 12, y + 4, 90, 16, _("Search for:"));
	search_e = ui_add(win, UI_EDIT, 104, y, W - 104 - 12 - 80 - 6, 21, "");
	search_e->on_activate = search_clicked;
	search_e->disabled = !udata.p;
	search_b = ui_add(win, UI_BUTTON, W - 12 - 80, y - 1, 80, 23, _("Search"));
	search_b->on_change = search_clicked;
	search_b->disabled = !udata.p;
	status = ui_add(win, UI_LABEL, 12, 0, W - 24, 16, "");
	win->focus = grid;
	open_font();
	layout();
	show_status();
	ui_show(win);
	ui_run();
	clip_keep();
	return 0;
}

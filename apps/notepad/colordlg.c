/* Color Scheme: a scheme to start from, each part's colour picked from Windows' basic colours or typed, and a sample
 * of the text in them. A colour changed makes the scheme Custom, kept beside the ready-made ones. */
#define _GNU_SOURCE
#include "notepad.h"
#include "colorfield.h"
#include "i18n.h"

#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>

static UiWindow *win, *win_owner;
static Widget *c_scheme, *c_part, *c_now, *c_hex, *c_grid, *c_sample;
static void (*applied)(void);
static RGB t[NTC];
static int scheme, offered[NTHEME], noffered;   /* (the schemes in the box: Custom only once there's one) */

/* Windows' colour dialog's 48 basic colours, its eight columns by six rows */
#define COLS 8
#define ROWS 6
#define CELL_W 27
#define CELL_H 20
static const RGB basic[COLS * ROWS] = {
    {255, 128, 128}, {255, 255, 128}, {128, 255, 128}, {0, 255, 128}, {128, 255, 255}, {0, 128, 255}, {255, 128, 192}, {255, 128, 255},
    {255, 0, 0}, {255, 255, 0}, {128, 255, 0}, {0, 255, 64}, {0, 255, 255}, {0, 128, 192}, {128, 128, 192}, {255, 0, 255},
    {128, 64, 64}, {255, 128, 64}, {0, 255, 0}, {0, 128, 128}, {0, 64, 128}, {128, 128, 255}, {128, 0, 64}, {255, 0, 128},
    {128, 0, 0}, {255, 128, 0}, {0, 128, 0}, {0, 128, 64}, {0, 0, 255}, {0, 0, 160}, {128, 0, 128}, {128, 0, 255},
    {64, 0, 0}, {128, 64, 0}, {0, 64, 0}, {0, 64, 64}, {0, 0, 128}, {0, 0, 64}, {64, 0, 64}, {64, 0, 128},
    {0, 0, 0}, {128, 128, 0}, {128, 128, 64}, {128, 128, 128}, {64, 128, 128}, {192, 192, 192}, {64, 64, 64}, {255, 255, 255}};

static int part(void) { return c_part->value >= 0 && c_part->value < NTC ? c_part->value : TC_TEXT; }
static int same(RGB a, RGB b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

static void offer(void)
{
	const char *n[NTHEME];
	noffered = 0;
	for (int i = 0; i < NTHEME; i++)
		if (theme_has(i) || i == scheme) {
			n[noffered] = theme_name(i);
			offered[noffered++] = i;
		}
	ui_set_items(c_scheme, n, noffered);
	for (int i = 0; i < noffered; i++)
		if (offered[i] == scheme)
			c_scheme->value = i;
}

static void show_hex(void)
{
	char h[8];
	RGB c = t[part()];
	snprintf(h, sizeof h, "#%02x%02x%02x", c.r, c.g, c.b);
	ui_set_text(c_hex, h);
}

static void colour_set(RGB c)
{
	if (same(t[part()], c))
		return;
	t[part()] = c;
	if (scheme != THEME_CUSTOM) {
		scheme = THEME_CUSTOM;
		offer();
	}
}

static void hex_typed(Widget *w)
{
	RGB c;
	if (color_parse(w->text, &c)) {
		colour_set(c);
		ui_redraw(win);
	}
}

static void part_chosen(Widget *w)
{
	(void)w;
	show_hex();
	ui_redraw(win);
}

static void scheme_chosen(Widget *w)
{
	if (w->value < 0 || w->value >= noffered)
		return;
	if (offered[w->value] != scheme) {   /* (Custom not applied yet, left: it goes with it) */
		scheme = offered[w->value];
		theme_get(scheme, t);
		offer();
	}
	show_hex();
	ui_redraw(win);
}

static void draw_now(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, t[part()]);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
}

static void draw_grid(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	for (int i = 0; i < COLS * ROWS; i++) {
		int x = w->x + i % COLS * CELL_W, y = w->y + i / COLS * CELL_H;
		if (same(basic[i], t[part()])) {   /* (the one it is: ringed) */
			fill(s->pm, x, y, CELL_W, CELL_H, C_TEXT);
			fill(s->pm, x + 1, y + 1, CELL_W - 2, CELL_H - 2, C_FACE);
		}
		fill(s->pm, x + 3, y + 3, CELL_W - 6, CELL_H - 6, basic[i]);
		bevel(s->pm, x + 2, y + 2, CELL_W - 4, CELL_H - 4, BEVEL_THIN_IN);
	}
}

static int grid_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 0;
	int x = (e->xbutton.x - w->x) / CELL_W, y = (e->xbutton.y - w->y) / CELL_H;
	if (e->xbutton.x < w->x || e->xbutton.y < w->y || x >= COLS || y >= ROWS)
		return 0;
	colour_set(basic[y * COLS + x]);
	show_hex();
	ui_redraw(win);
	return 1;
}

/* a few lines as the window shows them, a word of one selected */
static void draw_sample(Widget *w, Surface *s)
{
	static const struct { int lang; const char *text; } line[] = {
	    {LANG_C, "#include <stdio.h>"}, {LANG_C, "/* 1, 2, 3... */"}, {LANG_C, "static int n = 42; return \"abc\";"},
	    {LANG_INI, "[desktop]"}, {LANG_INI, "wallpaper=$HOME/a.jpg"}, {LANG_INI, "; wallpaper=none"}};
	enum { N = sizeof line / sizeof *line, LIT = 2 };
	BFont *f = ui_font(0);
	int gw = 24, x0 = w->x + 2 + gw, lh = (w->h - 4) / N, asc = (lh - font_height(f)) / 2 + font_ascent(f);
	fill(s->pm, w->x, w->y, w->w, w->h, t[TC_BACK]);
	fill(s->pm, w->x, w->y, 2 + gw - 1, w->h, t[TC_MARGIN]);
	fill(s->pm, x0 - 1, w->y, 1, w->h, theme_edge(t));
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	for (int i = 0; i < N; i++) {
		int y = w->y + 2 + i * lh, x = x0 + 4, len = (int)strlen(line[i].text), nr;
		if (i == LIT)
			fill(s->pm, x0, y, w->w - 4 - gw, lh, t[TC_CURLINE]);
		char num[12];
		snprintf(num, sizeof num, "%d", i + 1);
		font_draw(f, s, x0 - 7 - font_width(f, num, -1), y + asc, i == LIT ? t[TC_TEXT] : t[TC_LINENO], num, -1);
		SynRun r[32];
		syn_line(line[i].lang, line[i].text, len, 0, r, 32, &nr);
		for (int k = 0; k < nr; k++) {
			int a = r[k].at, b = k + 1 < nr ? r[k + 1].at : len, bold, italic;
			RGB c;
			syn_style(t, r[k].style, &c, &bold, &italic);
			BFont *g = ui_font(bold);
			font_draw(g, s, x, y + asc, c, line[i].text + a, b - a);
			x += font_width(g, line[i].text + a, b - a);
		}
		if (i == LIT) {   /* (the selection, after it) */
			const char *sel = theme_part(TC_SELECT);
			int sw = font_width(f, sel, -1);
			fill(s->pm, x + 8, y, sw + 4, lh, t[TC_SELECT]);
			font_draw(f, s, x + 10, y + asc, t[TC_SELTEXT], sel, -1);
		}
	}
	draw_unclip(s);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
}

static void apply(Widget *w)
{
	(void)w;
	if (scheme == THEME_CUSTOM)
		theme_set_custom(t);
	else
		theme_set(scheme);
	if (applied)
		applied();
}

static void ok(Widget *w)
{
	apply(w);
	ui_close(win);
}

static void cancel(Widget *w)
{
	(void)w;
	ui_close(win);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
}

void colors_dialog(UiWindow *owner, void (*cb)(void))
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	applied = cb;
	scheme = theme_current();
	theme_get(scheme, t);
	int gx = 230, gw = COLS * CELL_W, W = gx + gw + 10, sh = 6 * 16 + 4;
	int H = 42 + 18 + 21 + 8 + ROWS * CELL_H + 10 + sh + 28 + 10 + 33;
	win = ui_window(_("Color Scheme"), W, H, 1);
	if (!win)
		return;
	win->on_destroy = gone;
	const char *sl = _("Scheme:"), *cl = _("Color:");
	int lw = ui_text_w(sl, 0) + 8;
	ui_add(win, UI_LABEL, 10, 13, lw, 16, sl);
	c_scheme = ui_add(win, UI_COMBO, 10 + lw, 10, 170, 21, "");
	c_scheme->on_change = scheme_chosen;
	int y = 42;
	ui_add(win, UI_LABEL, 10, y, 210, 16, _("Item:"));
	c_part = ui_add(win, UI_LIST, 10, y + 18, 210, 21 + 8 + ROWS * CELL_H, "");
	c_part->view = UI_VIEW_PLAIN;
	const char *names[NTC];
	for (int i = 0; i < NTC; i++)
		names[i] = theme_part(i);
	ui_set_items(c_part, names, NTC);
	c_part->value = TC_BACK;
	c_part->on_change = part_chosen;
	ui_add(win, UI_LABEL, gx, y, gw, 16, cl);
	c_hex = ui_add(win, UI_EDIT, gx, y + 18, 80, 21, "");
	c_hex->on_change = hex_typed;
	c_now = ui_add(win, UI_CUSTOM, gx + 88, y + 18, gw - 88, 21, "");
	c_now->draw = draw_now;
	c_grid = ui_add(win, UI_CUSTOM, gx, y + 18 + 21 + 8, gw, ROWS * CELL_H, "");
	c_grid->draw = draw_grid;
	c_grid->event = grid_event;
	y += 18 + 21 + 8 + ROWS * CELL_H + 10;
	ui_add(win, UI_GROUP, 10, y, W - 20, sh + 28, _("Sample"));
	c_sample = ui_add(win, UI_CUSTOM, 20, y + 18, W - 40, sh, "");
	c_sample->draw = draw_sample;
	c_sample->keep_ltr = 1;
	y += sh + 28 + 10;
	Widget *b = ui_add(win, UI_BUTTON, W - 10 - 3 * 75 - 12, y, 75, 23, _("OK"));
	b->is_default = 1, b->on_change = ok;
	b = ui_add(win, UI_BUTTON, W - 10 - 2 * 75 - 6, y, 75, 23, _("Cancel"));
	b->is_cancel = 1, b->on_change = cancel;
	b = ui_add(win, UI_BUTTON, W - 10 - 75, y, 75, 23, _("Apply"));
	b->on_change = apply;
	offer();
	show_hex();
	win_owner = owner;
	if (owner)
		XSetTransientForHint(ui_display(), win->xwin, owner->xwin);
	ui_show(win);
}

/* (a window closing: the dialog over it goes too) */
void colors_forget(UiWindow *owner)
{
	if (win && win_owner == owner)
		ui_close(win);
}

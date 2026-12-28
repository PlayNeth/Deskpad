/* Format Cells: all of how cells look, in one place. Only what's changed in it is changed in them: the rest stays as
 * each of them has it. */
#include "../../common/fontpref.h"
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <ctype.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NUMBER = 1, HORIZ = 2, VERT = 4, WRAP = 8, FAMILY = 16, SIZE = 32, BOLD = 64, ITALIC = 128, UNDER = 256, STRIKE = 512, COLOR = 1024, BORDER = 2048, FILL = 4096 };
enum { E_L, E_T, E_R, E_B, E_H, E_V, EDGES };   /* (the outline's, then those between the cells, across and down) */
enum { K_GENERAL, K_NUMBER, K_MONEY, K_PERCENT, K_DATE, K_TIME, K_SCIENCE, K_FRACTION, K_TEXT, K_OWN, KINDS };

static UiSheet *set;
static unsigned touched;
static int filling;                      /* (the box being set from the cell: nothing's the user's yet) */
static Style now;                        /* (as the box has it) */
static char code[256];
static Val sample;
static int several_r, several_c;
static int edge_is[EDGES];               /* (the line there; -1: as each cell has it) */
static uint32_t edge_color[EDGES], line_color;
static int line_kind = L_THIN;
static Widget *kind_l, *dec_l, *dec_e, *thou_c, *red_c, *which_l, *which_li, *code_e, *sample_w, *hor_c, *ver_c, *wrap_c, *fam_li, *size_li, *size_e, *bold_c, *ital_c, *under_c, *strike_c, *color_b,
	*font_w, *lines_w, *edge_w, *lcolor_b, *fill_w, *fill_e, *fill_f, *fill_s;
static char **families;
static int nfamilies;

static void touch(unsigned what)
{
	if (filling)
		return;
	touched |= what;
	ui_sheet_changed(set);
}

/* ---------- numbers ---------- */

static const char *const dates[] = {"", "dd/mm/yy", "d mmm yyyy", "d mmmm yyyy", "dddd, d mmmm yyyy", "mmm yy", "mmmm yyyy", "yyyy-mm-dd", "d mmm", "", ""};   /* (the first the country's own; the last two with the time) */
static const char *const times[] = {"hh:mm", "hh:mm:ss", "h:mm AM/PM", "h:mm:ss AM/PM", "[h]:mm:ss", "mm:ss"};
static const char *const fractions[] = {"# ?/?", "# ?\?/?\?", "# ?/2", "# ?/4", "# ?/8", "# ?\?/16", "# ?/10"};
enum { NDATES = 11, NTIMES = 6, NFRACTIONS = 7 };

static const char *date_code(int i)
{
	static char b[80];
	if (i == NDATES - 2 || i == NDATES - 1)
		snprintf(b, sizeof b, i == NDATES - 2 ? "%s hh:mm" : "%s hh:mm:ss", loc_date());
	else
		snprintf(b, sizeof b, "%s", i ? dates[i] : loc_date());
	return b;
}

static int kind_of(const char *f)
{
	static const int as[FMT_KINDS] = {K_GENERAL, K_NUMBER, K_MONEY, K_PERCENT, K_DATE, K_TIME, K_DATE, K_SCIENCE, K_FRACTION, K_TEXT};
	int k = format_kind(f);
	return k < 0 ? K_OWN : as[k];
}

static int decimals_of(const char *f)
{
	const char *p = strchr(f, '.');
	int n = 0;
	for (p = p ? p + 1 : ""; *p == '0' || *p == '#'; p++)
		n++;
	return n;
}

/* the code its choices make */
static void code_made(void)
{
	int d = atoi(dec_e->text), k = kind_l->value, i = which_li->value;
	char z[20] = "", n[32];
	d = d < 0 ? 0 : d > 15 ? 15 : d;
	if (d)
		z[0] = '.', memset(z + 1, '0', (size_t)d), z[d + 1] = 0;
	snprintf(n, sizeof n, "%s%s", thou_c->value ? "#,##0" : "0", z);
	switch (k) {
	case K_GENERAL: *code = 0; break;
	case K_NUMBER: snprintf(code, sizeof code, red_c->value ? "%s;[Red]-%s" : "%s", n, n); break;
	case K_MONEY: {
		char m[64], *p;
		setf(m, sizeof m, "%s", loc_money());
		p = strstr(m, "#,##0.00");   /* (the country's own, with as many places as are asked for) */
		char tail[40];
		setf(tail, sizeof tail, "%s", p ? p + 8 : "");
		if (p) *p = 0;
		snprintf(n, sizeof n, "#,##0%s", z);
		if (red_c->value)
			setf(code, sizeof code, "%s%s%s;[Red]-%s%s%s", m, n, tail, m, n, tail);
		else
			snprintf(code, sizeof code, "%s%s%s", m, n, tail);
		break;
	}
	case K_PERCENT: snprintf(code, sizeof code, "0%s%%", z); break;
	case K_SCIENCE: snprintf(code, sizeof code, "0%sE+00", z); break;
	case K_DATE: snprintf(code, sizeof code, "%s", date_code(i < 0 ? 0 : i)); break;
	case K_TIME: snprintf(code, sizeof code, "%s", times[i < 0 ? 0 : i]); break;
	case K_FRACTION: snprintf(code, sizeof code, "%s", fractions[i < 0 ? 0 : i]); break;
	case K_TEXT: snprintf(code, sizeof code, "@"); break;
	default: break;
	}
	ui_set_text(code_e, code);
	ui_redraw(set->win);
}

static void kind_shows(void)   /* (the choices this kind has) */
{
	int k = kind_l->value, d = k == K_NUMBER || k == K_MONEY || k == K_PERCENT || k == K_SCIENCE, w = k == K_DATE || k == K_TIME || k == K_FRACTION;
	dec_l->hidden = dec_e->hidden = !d, thou_c->hidden = k != K_NUMBER, red_c->hidden = k != K_NUMBER && k != K_MONEY;
	which_l->hidden = which_li->hidden = !w;
	if (!w)
		return;
	char t[16][120];
	const char *items[16];
	int n = k == K_DATE ? NDATES : k == K_TIME ? NTIMES : NFRACTIONS, at = -1;
	double v = k == K_FRACTION ? 1.375 : date_make(2026, 3, 14) + 0.6469;
	for (int i = 0; i < n; i++) {
		const char *f = k == K_DATE ? date_code(i) : k == K_TIME ? times[i] : fractions[i];
		fmt_value(book, val_num(v), f, t[i], sizeof t[i], NULL);
		items[i] = t[i];
		at = !strcmp(f, code) ? i : at;
	}
	ui_set_items(which_li, items, n);
	which_li->value = at;
}

static void kind_chosen(Widget *w)
{
	(void)w;
	kind_shows();
	if (kind_l->value == K_OWN)
		set->win->focus = code_e;
	else {
		if (which_li->value < 0)
			which_li->value = 0;
		code_made();
	}
	ui_redraw(set->win);
	touch(NUMBER);
}
static void number_changed(Widget *w) { (void)w, code_made(), touch(NUMBER); }
static void code_typed(Widget *w)
{
	setf(code, sizeof code, "%s", w->text);
	int k = kind_of(code);
	if (kind_l->value != K_OWN && kind_l->value != k)
		kind_l->value = K_OWN, kind_shows();
	ui_redraw(set->win);
	touch(NUMBER);
}

static void sample_draw(Widget *w, Surface *s)
{
	char b[300];
	uint32_t c;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	int n = fmt_value(book, sample, code, b, sizeof b, &c);
	b[n < 299 ? n : 299] = 0;
	font_draw_fit(ui_font(0), s, w->x, w->y + 13, w->w, c ? rgb(c) : C_TEXT, b);
}

/* ---------- letters ---------- */

static void font_shows(void) { ui_damage(font_w), ui_damage(color_b); }
static void family_chosen(Widget *w)
{
	if (w->value >= 0)
		setf(now.font, sizeof now.font, "%s", strcmp(w->items[w->value], book->font) ? w->items[w->value] : "");
	font_shows(), touch(FAMILY);
}
static void size_is(double v)
{
	int h = (int)(v * 2 + 0.5);
	if (h < 2 || h > 800)
		return;
	now.size = (uint16_t)(h == book->size ? 0 : h);
	font_shows(), touch(SIZE);
}
static void size_chosen(Widget *w)
{
	if (w->value >= 0)
		ui_set_text(size_e, w->items[w->value]), ui_damage(size_e), size_is(atof(w->items[w->value]));
}
static void size_typed(Widget *w)
{
	char t[32];
	setf(t, sizeof t, "%s", w->text);
	for (char *p = t; *p; p++)
		*p = *p == ',' ? '.' : *p;
	size_is(strtod(t, NULL));
}
static void flag_changed(Widget *w)
{
	const struct { Widget *w; int f; unsigned t; } v[] = {{bold_c, S_BOLD, BOLD}, {ital_c, S_ITALIC, ITALIC}, {under_c, S_UNDER, UNDER}, {strike_c, S_STRIKE, STRIKE}, {wrap_c, S_WRAP, WRAP}};
	for (int i = 0; i < 5; i++)
		if (w == v[i].w) {
			now.flags = (uint16_t)(w->value ? now.flags | v[i].f : now.flags & ~v[i].f);
			touch(v[i].t);
		}
	font_shows();
}

static void back_draw(Widget *w, Surface *s)   /* (the fill as it'd be; in two places) */
{
	const Grad *g = style_grad(book, &now);
	if (g)
		shade_draw(s, g, w->x, w->y, w->w, w->h, w->x, w->y, w->w, w->h, (RGB){255, 255, 255});
	else
		fill(s->pm, w->x, w->y, w->w, w->h, now.flags & S_FILL ? rgb(now.fill) : C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
}

static void font_draws(Widget *w, Surface *s)
{
	back_draw(w, s);
	int px = (now.size ? now.size : book->size) * 2 / 3;
	BFont *f = works_font(*now.font ? now.font : book->font, px < 5 ? 5 : px > 60 ? 60 : px, (now.flags & S_BOLD) != 0, (now.flags & S_ITALIC) != 0);
	const char *t = _("AaBbYyZz 123");
	int tw = font_width(f, t, -1), x = w->x + (w->w - tw) / 2, y = w->y + (w->h - font_height(f)) / 2 + font_ascent(f);
	RGB c = now.flags & S_COLOR ? rgb(now.color) : (RGB){0, 0, 0};
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	font_draw(f, s, x, y, c, t, -1);
	if (now.flags & S_UNDER)
		fill(s->pm, x, y + 2, tw, 1 + px / 24, c);
	if (now.flags & S_STRIKE)
		fill(s->pm, x, y - font_ascent(f) / 3, tw, 1 + px / 24, c);
	draw_unclip(s);
}

/* a button that shows a colour, and drops the palette down */
static void swatch_draw(Widget *w, Surface *s)
{
	int line = w == lcolor_b, on = line || now.flags & S_COLOR;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	RGB c = line ? rgb(line_color) : on ? rgb(now.color) : (RGB){0, 0, 0};
	fill(s->pm, w->x + 5, w->y + 5, w->w - 24, w->h - 10, C_DKSHADOW), fill(s->pm, w->x + 6, w->y + 6, w->w - 26, w->h - 12, c);
	for (int j = 0; j < 4; j++)
		fill(s->pm, w->x + w->w - 14 + j, w->y + w->h / 2 - 2 + j, 7 - 2 * j, 1, C_TEXT);
}
static void letters_colored(int c)
{
	now.color = (uint32_t)(c < 0 ? 0 : c), now.flags = (uint16_t)(c < 0 ? now.flags & ~S_COLOR : now.flags | S_COLOR);
	font_shows(), touch(COLOR);
}
static void line_colored(int c) { line_color = (uint32_t)(c < 0 ? 0 : c), ui_damage(lcolor_b), ui_damage(lines_w); }
static int swatch_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		if (w == lcolor_b)
			palette_open(set->win, w->x, w->y + w->h, _("Automatic"), (int)line_color, line_colored);
		else
			palette_open(set->win, w->x, w->y + w->h, _("Automatic"), now.flags & S_COLOR ? (int)now.color : -1, letters_colored);
	}
	return 1;
}

/* ---------- borders ---------- */

static void lines_draw(Widget *w, Surface *s)   /* (the kinds of line) */
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	for (int i = 0; i < 7; i++) {
		int y = w->y + 2 + i * 19, on = line_kind == i;
		if (on)
			fill(s->pm, w->x + 2, y, w->w - 4, 19, C_SELECT);
		if (i)
			rule(s->pm, w->x + 10, y + 9, w->w - 20, 0, i, on ? C_SELTEXT : rgb(line_color));
		else {
			const char *t = _("None");
			font_draw(ui_font(0), s, w->x + (w->w - font_width(ui_font(0), t, -1)) / 2, y + 13, on ? C_SELTEXT : C_TEXT, t, -1);
		}
	}
}
static int lines_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int i = (e->xbutton.y - w->y - 2) / 19;
		line_kind = i < 0 ? 0 : i > 6 ? 6 : i;
		ui_damage(w);
	}
	return 1;
}

static void edges_draw(Widget *w, Surface *s)   /* (the cells, as few as show it: pointed at to put a line, or take it) */
{
	int x0 = w->x + 16, y0 = w->y + 16, W = w->w - 32, H = w->h - 32, mx = x0 + W / 2, my = y0 + H / 2;
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	for (int i = 0; i < (several_r ? 2 : 1); i++)
		for (int j = 0; j < (several_c ? 2 : 1); j++) {
			int cw = several_c ? W / 2 : W, ch = several_r ? H / 2 : H;
			for (int k = 0; k < 3; k++)
				fill(s->pm, x0 + j * cw + 14, y0 + i * ch + ch / 2 - 6 + k * 6, cw - 28 - (k == 2) * 12, 1, C_SHADOW);
		}
	const int at[EDGES][4] = {{x0, y0, H, 1}, {x0, y0, W, 0}, {x0 + W, y0, H, 1}, {x0, y0 + H, W, 0}, {x0, my, W, 0}, {mx, y0, H, 1}};
	for (int i = 0; i < EDGES; i++) {
		if ((i == E_H && !several_r) || (i == E_V && !several_c))
			continue;
		if (edge_is[i] < 0)   /* (some have it and some haven't) */
			at[i][3] ? dither(s->pm, at[i][0] - 1, at[i][1], 3, at[i][2]) : dither(s->pm, at[i][0], at[i][1] - 1, at[i][2], 3);
		else if (edge_is[i])
			rule(s->pm, at[i][0], at[i][1], at[i][2], at[i][3], edge_is[i], rgb(edge_color[i]));
		else
			at[i][3] ? (fill(s->pm, at[i][0], at[i][1] - 6, 1, 4, C_SHADOW), fill(s->pm, at[i][0], at[i][1] + at[i][2] + 3, 1, 4, C_SHADOW))
			         : (fill(s->pm, at[i][0] - 6, at[i][1], 4, 1, C_SHADOW), fill(s->pm, at[i][0] + at[i][2] + 3, at[i][1], 4, 1, C_SHADOW));
	}
}

static void edge_put(int i, int kind)
{
	edge_is[i] = kind, edge_color[i] = line_color;
	ui_damage(edge_w), touch(BORDER);
}

static int edges_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;
	int x = e->xbutton.x - w->x - 16, y = e->xbutton.y - w->y - 16, W = w->w - 32, H = w->h - 32, best = -1, far = 18;
	const int d[EDGES] = {abs(x), abs(y), abs(x - W), abs(y - H), several_r ? abs(y - H / 2) : 999, several_c ? abs(x - W / 2) : 999};
	for (int i = 0; i < EDGES; i++)
		if (d[i] < far)
			best = i, far = d[i];
	if (best >= 0)
		edge_put(best, edge_is[best] == line_kind && edge_color[best] == line_color ? L_NONE : line_kind);
	return 1;
}

static void edge_none(Widget *w) { (void)w; for (int i = 0; i < EDGES; i++) edge_put(i, L_NONE); }
static void edge_out(Widget *w) { (void)w; for (int i = 0; i < 4; i++) edge_put(i, line_kind ? line_kind : L_THIN); }
static void edge_in(Widget *w)
{
	(void)w;
	for (int i = E_H; i <= E_V; i++)
		edge_put(i, line_kind ? line_kind : L_THIN);
}

/* ---------- the fill ---------- */

/* (one that goes from one colour to another isn't any of these: it's only seen in the sample, and stays until one is chosen) */
static int plain_fill(void) { return now.flags & S_FILL && !style_grad(book, &now); }

static void fill_shows(void)
{
	char t[16] = "";
	if (plain_fill())
		snprintf(t, sizeof t, "#%06X", now.fill);
	ui_set_text(fill_e, t);
	ui_damage(fill_e), ui_damage(fill_w), ui_damage(fill_f), ui_damage(fill_s), ui_damage(font_w);
}
static void filled(int c)
{
	now.fill = (uint32_t)(c < 0 ? 0 : c), now.from.color[C_FILL] = 0, now.flags = (uint16_t)(c < 0 ? now.flags & ~S_FILL : now.flags | S_FILL);
	fill_shows(), touch(FILL);
}
static void swatches_draw(Widget *w, Surface *s) { swatches_show(s, w->x, w->y, plain_fill() ? (int)now.fill : -1); }
static int swatches_event(Widget *w, XEvent *e)
{
	int c;
	if (e->type == ButtonPress && e->xbutton.button == Button1 && (c = swatches_at(e->xbutton.x - w->x, e->xbutton.y - w->y)) >= 0)
		filled(c);
	return 1;
}
static void field_draw(Widget *w, Surface *s)
{
	RGB c = plain_fill() ? rgb(now.fill) : C_WINDOW;
	colorfield_draw(w, s, &c);
}
static int field_event(Widget *w, XEvent *e)
{
	RGB c;
	if (colorfield_event(w, e, &c))
		filled(c.r << 16 | c.g << 8 | c.b);
	return 1;
}
static void fill_typed(Widget *w)
{
	RGB c;
	if (color_parse(w->text, &c)) {
		now.fill = (uint32_t)(c.r << 16 | c.g << 8 | c.b), now.from.color[C_FILL] = 0, now.flags |= S_FILL;
		ui_damage(fill_w), ui_damage(fill_f), ui_damage(fill_s), ui_damage(font_w), touch(FILL);
	}
}
static void fill_none(Widget *w) { (void)w, filled(-1); }

/* ---------- put on the cells ---------- */

static uint16_t by_box(uint16_t st, int r, int c, const Rect *q, const void *arg)
{
	(void)arg;
	Style s = book->style[st];
	if (touched & NUMBER) s.fmt = book_fmt(book, code);
	if (touched & HORIZ) s.h = now.h;
	if (touched & VERT) s.v = now.v;
	if (touched & FAMILY) memcpy(s.font, now.font, sizeof s.font), s.from.scheme = s.from.family = 0;
	if (touched & SIZE) s.size = now.size;
	if (touched & COLOR) s.color = now.color, s.from.color[C_INK] = 0, s.flags = (uint16_t)((s.flags & ~S_COLOR) | (now.flags & S_COLOR));
	if (touched & FILL) s.fill = now.fill, s.from.color[C_FILL] = 0, s.kept.pattern = 0, s.flags = (uint16_t)((s.flags & ~S_FILL) | (now.flags & S_FILL));
	const struct { unsigned t; int f; } v[] = {{WRAP, S_WRAP}, {BOLD, S_BOLD}, {ITALIC, S_ITALIC}, {UNDER, S_UNDER}, {STRIKE, S_STRIKE}};
	for (int i = 0; i < 5; i++)
		if (touched & v[i].t)
			s.flags = (uint16_t)((s.flags & ~v[i].f) | (now.flags & v[i].f));
	if (touched & BORDER) {
		const int from[4] = {[B_LEFT] = c == q->c0 ? E_L : E_V, [B_TOP] = r == q->r0 ? E_T : E_H, [B_RIGHT] = c == q->c1 ? E_R : E_V, [B_BOTTOM] = r == q->r1 ? E_B : E_H};
		for (int i = 0; i < 4; i++)
			if (edge_is[from[i]] >= 0 && (s.border[i] != edge_is[from[i]] || s.bcolor[i] != edge_color[from[i]]))
				s.border[i] = (uint8_t)edge_is[from[i]], s.bcolor[i] = edge_color[from[i]], s.from.color[C_EDGE + i] = 0;
	}
	return book_style(book, &s);
}

static void apply(UiWindow *w)
{
	(void)w;
	static const int one = 1;
	if (!touched || !edit_commit())
		return;
	restyle(by_box, touched & BORDER ? NULL : &one, _("Format Cells"));
	touched = 0;
}

static void gone(UiWindow *w) { (void)w, set = NULL; }
static void overlay(UiWindow *w, Surface *s) { palette_draw(w, s); }
static void aligned(Widget *w)
{
	if (w == hor_c) now.h = (uint8_t)w->value, touch(HORIZ);
	else now.v = (uint8_t)w->value, touch(VERT);
}

/* the outline's lines, and those inside: -1 where they aren't all the same */
static void edges_find(void)
{
	Rect q = chosen();
	const Tab *t = cur();
	several_r = q.r1 > q.r0, several_c = q.c1 > q.c0;
	for (int i = 0; i < EDGES; i++)
		edge_is[i] = -2, edge_color[i] = 0;
	int r1 = q.r1 > t->maxrow + 1 ? t->maxrow + 1 : q.r1, c1 = q.c1 > t->maxcol + 1 ? t->maxcol + 1 : q.c1;
	r1 = r1 - q.r0 > 2000 ? q.r0 + 2000 : r1, c1 = c1 - q.c0 > 200 ? q.c0 + 200 : c1;
	for (int r = q.r0; r <= r1; r++)
		for (int c = q.c0; c <= c1; c++) {
			const Style *s = own_style(r, c);
			for (int i = 0; i < 4; i++) {
				int inside = i == B_LEFT ? c > q.c0 : i == B_TOP ? r > q.r0 : i == B_RIGHT ? c < q.c1 : r < q.r1, k = inside ? i & 1 ? E_H : E_V : i;
				if (edge_is[k] == -2)
					edge_is[k] = s->border[i], edge_color[k] = s->bcolor[i];
				else if (edge_is[k] != s->border[i])
					edge_is[k] = -1;
			}
		}
	for (int i = 0; i < EDGES; i++)
		edge_is[i] = edge_is[i] == -2 ? L_NONE : edge_is[i];
}

void format_cells(int page)
{
	if (!edit_commit())
		return;
	if (set)
		ui_close(set->win);
	const Tab *tb = cur();
	Cell at = book_get(book, gcol(tb->c), tb->r);
	const char *const tabs[] = {_("Number"), _("Alignment"), _("Font"), _("Border"), _("Fill")};
	now = book->style[at.st], sample = at.v.t ? at.v : val_num(1234.5), touched = 0, filling = 1;
	setf(code, sizeof code, "%s", book->fmt[now.fmt]);
	edges_find();
	if (!(set = ui_sheet(_("Format Cells"), tabs, 5, 440, 400, apply)))
		return;
	UiWindow *u = set->win;
	int x, y, w, h;
	u->on_destroy = gone, u->on_overlay = overlay;
	ui_window_icon_named(u, "deskpad-sheet");
	ui_sheet_page_rect(set, &x, &y, &w, &h);
#define ON(n, q) ui_on_page((q), set->tabs, n)
	/* numbers */
	const char *const kinds[KINDS] = {_("General"), _("Number"), _("Currency"), _("Percentage"), _("Date"), _("Time"), _("Scientific"), _("Fraction"), _("Text"), _("Custom")};
	int rx = x + 146, rw = w - 146;
	ON(0, ui_add(u, UI_LABEL, x, y, 130, 16, _("Category:")));
	ON(0, kind_l = ui_add(u, UI_LIST, x, y + 18, 134, 200, ""));
	kind_l->view = UI_VIEW_PLAIN, ui_set_items(kind_l, kinds, KINDS), kind_l->value = kind_of(code), kind_l->on_change = kind_chosen;
	ON(0, ui_add(u, UI_GROUP, rx, y, rw, 42, _("Sample")));
	ON(0, sample_w = ui_add(u, UI_CUSTOM, rx + 10, y + 18, rw - 20, 18, ""));
	sample_w->draw = sample_draw;
	const char *dl = _("Decimal places:");
	char t[40];
	ON(0, dec_l = ui_add(u, UI_LABEL, rx, y + 57, ui_text_w(dl, 0) + 4, 16, dl));
	snprintf(t, sizeof t, "%d", kind_of(code) == K_GENERAL ? 2 : decimals_of(code));
	ON(0, dec_e = ui_add(u, UI_EDIT, rx + ui_text_w(dl, 0) + 10, y + 54, 40, 21, t));
	ON(0, thou_c = ui_add(u, UI_CHECK, rx, y + 82, rw, 18, _("Thousands separator")));
	ON(0, red_c = ui_add(u, UI_CHECK, rx, y + 104, rw, 18, _("Negative numbers in red")));
	thou_c->value = strstr(code, "#,#") != NULL || kind_of(code) != K_NUMBER, red_c->value = strcasestr(code, "[red]") != NULL;
	ON(0, which_l = ui_add(u, UI_LABEL, rx, y + 52, rw, 16, _("Written as:")));
	ON(0, which_li = ui_add(u, UI_LIST, rx, y + 70, rw, 148, ""));
	which_li->view = UI_VIEW_PLAIN, which_li->on_change = number_changed;
	dec_e->on_change = thou_c->on_change = red_c->on_change = number_changed;
	ON(0, ui_add(u, UI_LABEL, x, y + 230, w, 16, _("Format code:")));
	ON(0, code_e = ui_add(u, UI_EDIT, x, y + 248, w, 21, code));
	code_e->on_change = code_typed;
	/* alignment */
	const char *const hor[] = {_("General"), _("Left"), _("Center"), _("Right"), _("Justified")}, *const ver[] = {_("Bottom"), _("Middle"), _("Top")};
	int lw = ui_text_w(_("Horizontal:"), 0), lv = ui_text_w(_("Vertical:"), 0);
	lw = (lv > lw ? lv : lw) + 10;
	ON(1, ui_add(u, UI_LABEL, x, y + 7, lw, 16, _("Horizontal:")));
	ON(1, hor_c = ui_add(u, UI_COMBO, x + lw, y + 4, 160, 21, ""));
	ui_set_items(hor_c, hor, 5), hor_c->value = now.h;
	ON(1, ui_add(u, UI_LABEL, x, y + 35, lw, 16, _("Vertical:")));
	ON(1, ver_c = ui_add(u, UI_COMBO, x + lw, y + 32, 160, 21, ""));
	ui_set_items(ver_c, ver, 3), ver_c->value = now.v;
	hor_c->on_change = ver_c->on_change = aligned;
	ON(1, wrap_c = ui_add(u, UI_CHECK, x, y + 66, w, 18, _("Wrap text onto more lines when the column is narrow")));
	wrap_c->value = (now.flags & S_WRAP) != 0;
	/* letters */
	static const char *const sizes[] = {"8", "9", "10", "11", "12", "14", "16", "18", "20", "22", "24", "28", "36", "48", "72"};
	if (!families)
		nfamilies = fontpref_families(&families);
	ON(2, ui_add(u, UI_LABEL, x, y, 200, 16, _("Font:")));
	ON(2, fam_li = ui_add(u, UI_LIST, x, y + 18, 214, 150, ""));
	fam_li->view = UI_VIEW_PLAIN, ui_set_items(fam_li, (const char *const *)families, nfamilies), fam_li->value = -1, fam_li->on_change = family_chosen;
	for (int i = 0; i < nfamilies; i++)
		if (!strcmp(families[i], *now.font ? now.font : book->font))
			fam_li->value = i;
	ON(2, ui_add(u, UI_LABEL, x + 224, y, 70, 16, _("Size:")));
	snprintf(t, sizeof t, "%g", (now.size ? now.size : book->size) / 2.0);
	ON(2, size_e = ui_add(u, UI_EDIT, x + 224, y + 18, 64, 21, t));
	ON(2, size_li = ui_add(u, UI_LIST, x + 224, y + 41, 64, 127, ""));
	size_li->view = UI_VIEW_PLAIN, ui_set_items(size_li, sizes, 15), size_li->value = -1, size_li->on_change = size_chosen, size_e->on_change = size_typed;
	for (int i = 0; i < 15; i++)
		size_li->value = !strcmp(sizes[i], t) ? i : size_li->value;
	const struct { Widget **w; const char *t; int f; } fl[] = {{&bold_c, _("Bold"), S_BOLD}, {&ital_c, _("Italic"), S_ITALIC}, {&under_c, _("Underline"), S_UNDER}, {&strike_c, _("Strikethrough"), S_STRIKE}};
	for (int i = 0; i < 4; i++) {
		ON(2, *fl[i].w = ui_add(u, UI_CHECK, x + 298, y + 18 + i * 22, w - 298, 18, fl[i].t));
		(*fl[i].w)->value = (now.flags & fl[i].f) != 0, (*fl[i].w)->on_change = flag_changed;
	}
	wrap_c->on_change = flag_changed;
	ON(2, ui_add(u, UI_LABEL, x + 298, y + 114, w - 298, 16, _("Color:")));
	ON(2, color_b = ui_add(u, UI_CUSTOM, x + 298, y + 132, 80, 24, ""));
	color_b->draw = swatch_draw, color_b->event = swatch_event;
	ON(2, font_w = ui_add(u, UI_CUSTOM, x, y + 180, w, 84, ""));
	font_w->draw = font_draws;
	/* borders */
	line_color = 0;
	ON(3, ui_add(u, UI_LABEL, x, y, 120, 16, _("Line:")));
	ON(3, lines_w = ui_add(u, UI_CUSTOM, x, y + 18, 124, 137, ""));
	lines_w->draw = lines_draw, lines_w->event = lines_event;
	ON(3, ui_add(u, UI_LABEL, x, y + 166, 120, 16, _("Color:")));
	ON(3, lcolor_b = ui_add(u, UI_CUSTOM, x, y + 184, 80, 24, ""));
	lcolor_b->draw = swatch_draw, lcolor_b->event = swatch_event;
	const struct { const char *t; void (*f)(Widget *); int off; } eb[] = {{_("None"), edge_none, 0}, {_("Outline"), edge_out, 0}, {_("Inside"), edge_in, !several_r && !several_c}};
	int bx = x + 140, bw = (w - 140 - 12) / 3;
	for (int i = 0; i < 3; i++) {
		Widget *b = ui_add(u, UI_BUTTON, bx + i * (bw + 6), y, bw, 23, eb[i].t);
		ON(3, b);
		b->on_change = eb[i].f, b->disabled = eb[i].off;
	}
	ON(3, edge_w = ui_add(u, UI_CUSTOM, bx, y + 32, w - 140, 176, ""));
	edge_w->draw = edges_draw, edge_w->event = edges_event;
	const char *how = _("Choose a line and its color, then click where it goes. Click again to take it away.");
	ON(3, ui_add(u, UI_LABEL, x, y + 220, w, ui_label_h(how, w), how));
	/* the fill */
	ON(4, ui_add(u, UI_LABEL, x, y, w, 16, _("Background color:")));
	ON(4, fill_w = ui_add(u, UI_CUSTOM, x, y + 20, 160, 100, ""));
	fill_w->draw = swatches_draw, fill_w->event = swatches_event;
	Widget *nb = ui_add(u, UI_BUTTON, x + 176, y + 20, ui_text_w(_("No Fill"), 0) + 30, 23, _("No Fill"));
	ON(4, nb);
	nb->on_change = fill_none;
	ON(4, ui_add(u, UI_GROUP, x + 176, y + 50, w - 176, 70, _("Sample")));
	ON(4, fill_s = ui_add(u, UI_CUSTOM, x + 186, y + 68, w - 196, 42, ""));
	fill_s->draw = back_draw;
	ON(4, ui_add(u, UI_LABEL, x, y + 134, w, 16, _("Any other:")));
	ON(4, fill_f = ui_add(u, UI_CUSTOM, x, y + 152, w, 84, ""));
	fill_f->draw = field_draw, fill_f->event = field_event;
	ON(4, fill_e = ui_add(u, UI_EDIT, x, y + 242, 78, 21, ""));
	fill_e->on_change = fill_typed;
#undef ON
	fill_shows(), kind_shows();
	filling = 0;
	set->tabs->value = page;
	ui_list_show(fam_li, fam_li->value < 0 ? 0 : fam_li->value);
	XSetTransientForHint(ui_display(), u->xwin, win->xwin);
	ui_show(u);
}

void format_closed(void)
{
	if (set)
		ui_close(set->win);
}

/* The box charts are made and changed in: what they show, typed in a small table of names and numbers, and how they look. */
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "../works/box.h"
#include "../works/plotfile.h"
#include "show.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 760, H = 480, VW = 420, VH = 214, ROW = 20, NAMES = 120, COL = 82, ROWS_MOST = 20001, COLS_MOST = 257, LOOKS = 64 };

static UiWindow *box;
static Plot now;                         /* (as it'd be) */
static ChartDoc *had;                    /* (the one that's changed; NULL: a new one) */
static int on_slide, touched;
static Widget *sample, *table, *cell_e, *kind_c, *stack_c, *title_e, *xname_e, *yname_e, *zname_e, *legend_c, *values_c, *points_c, *grid_c, *ser_c, *ser_b, *as_c, *second_c;

static void *need(void *p)
{
	if (!p)
		abort();
	return p;
}

/* ---------- its table: the names of the series on top, those of what they're of at the left ---------- */

static char **cell;                      /* (rows of cols; NULL: empty) */
static int rows, cols, cr, cc;           /* (cr, cc: the one typed in) */
static UiBar vbar = {.line = 1}, hbar = {.line = 1};
static int bar_held;                     /* (1 the one at the side, 2 the one below) */

static const char *cell_text(int r, int c) { return r < rows && c < cols && cell[r * cols + c] ? cell[r * cols + c] : ""; }

static void cell_put(int r, int c, const char *t)
{
	if (r >= ROWS_MOST || c >= COLS_MOST || (!*t && (r >= rows || c >= cols)))
		return;
	if (r >= rows || c >= cols) {
		int nr = r >= rows ? r + 1 + r / 2 : rows, nc = c >= cols ? c + 4 : cols;
		char **n = need(calloc((size_t)nr * (size_t)nc, sizeof *n));
		for (int i = 0; i < rows; i++)
			memcpy(n + i * nc, cell + i * cols, (size_t)cols * sizeof *n);
		free(cell), cell = n, rows = nr, cols = nc;
	}
	char **to = &cell[r * cols + c];
	free(*to), *to = *t ? need(strdup(t)) : NULL;
}

static void cells_gone(void)
{
	for (int i = 0; i < rows * cols; i++)
		free(cell[i]);
	free(cell), cell = NULL, rows = cols = 0;
}

static void number_put(int r, int c, double v, const char *fmt)
{
	char b[40];
	int part = fmt && strchr(fmt, '%');   /* (parts of a hundred, as it writes them) */
	if (isnan(v))
		return;
	snprintf(b, sizeof b, part ? "%.13g%%" : "%.15g", part ? v * 100 : v);
	char *p = strchr(b, '.');
	if (p)
		*p = *i18n_radix();
	cell_put(r, c, b);
}

/* a number as it's typed: with the country's marks, or parts of a hundred; NAN: it isn't one */
static double number_of_text(const char *t)
{
	char b[64], *e, radix = *i18n_radix(), mark = radix == ',' ? '.' : ',';
	const char *last = strrchr(t, mark);
	int thousands = last && *t != '0' && *t != mark && strspn(last + 1, "0123456789") == 3;   /* (1.234: not a bit over one, there) */
	size_t n = 0;
	for (; *t && n < sizeof b - 1; t++)
		if (*t == radix || (*t == mark && !thousands))
			b[n++] = '.';
		else if (*t != mark && *t != ' ' && *t != '\t')
			b[n++] = *t;
	b[n] = 0;
	double v = strtod(b, &e);
	if (e == b || (*e && strcmp(e, "%")) || !isfinite(v))
		return NAN;
	return *e ? v / 100 : v;
}

/* the chart's own numbers into it. Points with an x of their own that isn't the first series' too: each series' rows after the
 * other's */
static void table_from(const Plot *p)
{
	int xy = p->kind == CH_SCATTER, apart = 0;
	cells_gone();
	for (int i = 1; i < p->m && xy; i++)
		for (int j = 0; j < p->n && !apart; j++) {
			double a = p->s[0].x ? p->s[0].x[j] : j + 1, b = p->s[i].x ? p->s[i].x[j] : j + 1;
			apart = !(a == b || isnan(b) || isnan(p->s[i].v[j]));
		}
	cell_put(0, p->m < COLS_MOST ? p->m : COLS_MOST - 1, " "), cell_put(0, p->m, "");   /* (as wide as it takes, at once) */
	for (int i = 0, at = 1; i < p->m; i++) {
		if (p->s[i].name)
			cell_put(0, i + 1, p->s[i].name);
		for (int j = 0; j < p->n; j++) {
			int r = apart ? at : j + 1;
			if (apart && isnan(p->s[i].v[j]))
				continue;
			if (xy && (apart || !i))
				number_put(r, 0, p->s[i].x ? p->s[i].x[j] : j + 1, NULL);
			else if (!i && p->cat)
				cell_put(r, 0, p->cat[j]);
			number_put(r, i + 1, p->s[i].v[j], plot_second(p, i) ? p->zfmt : p->fmt), at++;
		}
	}
}

/* and what's typed in it into the chart, whose series look as they did */
static void table_read(void)
{
	int m = 0, n = 0, names = 0, parts[2] = {0}, xy = now.kind == CH_SCATTER;
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < cols; c++)
			if (cell[r * cols + c]) {
				if (r && c && isnan(number_of_text(cell[r * cols + c])))   /* (not a number, where one goes: nothing) */
					continue;
				m = c > m ? c : m, n = r > n ? r : n, names |= r && !c;
			}
	for (int j = 0; now.cat && j < now.n; j++)
		free(now.cat[j]);
	free(now.cat), now.cat = NULL;
	while (now.m < m)
		plot_series(&now);
	for (int i = m; i < now.m; i++) {   /* (gone from the table) */
		for (int k = 0; k < REFS; k++)
			free(now.s[i].ref[k]);
		free(now.s[i].name), free(now.s[i].v), free(now.s[i].x);
	}
	now.m = m;
	if (now.slice) {
		now.slice = need(realloc(now.slice, ((size_t)n + 1) * sizeof *now.slice));
		for (int j = now.n; j < n; j++)
			now.slice[j] = 0;
	}
	now.n = n;
	if (names && !xy)
		now.cat = need(malloc(((size_t)n + 1) * sizeof *now.cat));
	for (int j = 0; j < n && now.cat; j++)
		now.cat[j] = need(strdup(cell_text(j + 1, 0)));
	for (int i = 0; i < m; i++) {
		PlotSeries *s = &now.s[i];
		free(s->name), free(s->v), free(s->x);
		s->name = *cell_text(0, i + 1) ? need(strdup(cell_text(0, i + 1))) : NULL;
		s->v = need(malloc(((size_t)n + 1) * sizeof *s->v)), s->x = xy && names ? need(malloc(((size_t)n + 1) * sizeof *s->x)) : NULL;
		for (int j = 0; j < n; j++) {
			const char *t = cell_text(j + 1, i + 1);
			s->v[j] = number_of_text(t);
			parts[plot_second(&now, i)] |= strchr(t, '%') && !isnan(s->v[j]);
			if (s->x)
				s->x[j] = number_of_text(cell_text(j + 1, 0));
		}
	}
	for (int k = 0; k < 2; k++) {   /* (typed as parts of a hundred: the axis says them so) */
		char **fmt = k ? &now.zfmt : &now.fmt;
		if (parts[k] && !*fmt)
			*fmt = need(strdup("0%"));
	}
}

/* ---------- it on the box ---------- */

static int col_w(int c) { return c ? COL : NAMES; }
static int col_x(int c) { return !c ? 0 : NAMES + (c - 1 - hbar.first) * COL; }   /* (the names stay in sight) */
static int row_y(int r) { return !r ? 0 : (r - vbar.first) * ROW; }
static int inner_w(void) { return table->w - 4 - UI_SCROLL_W; }
static int inner_h(void) { return table->h - 4 - UI_SCROLL_W; }
static int in_sight(int r, int c) { return (!r || r > vbar.first) && (!c || c > hbar.first) && row_y(r) + ROW <= inner_h() && col_x(c) + 24 <= inner_w(); }

static void bars_set(void)
{
	vbar.owner = hbar.owner = table;
	vbar.vis = inner_h() / ROW - 1, hbar.vis = (inner_w() - NAMES) / COL;
	int r = now.n > cr ? now.n : cr, c = now.m > cc ? now.m : cc;
	vbar.total = r + 2 > vbar.vis ? r + 2 : vbar.vis, hbar.total = c + 1 > hbar.vis ? c + 1 : hbar.vis;   /* (room for more) */
	ui_bar_clamp(&vbar), ui_bar_clamp(&hbar);
}

static void cell_shows(void)   /* (the box that's typed in, over its place) */
{
	int w = col_w(cc), x = col_x(cc);
	w = x + w > inner_w() ? inner_w() - x : w;
	cell_e->hidden = !in_sight(cr, cc);
	cell_e->x = table->x + 1 + x, cell_e->y = table->y + 1 + row_y(cr), cell_e->w = w + 2, cell_e->h = ROW + 2;
}
static void moved(void) { cell_shows(); }

static void go_to(int r, int c)
{
	r = r < 0 ? 0 : r >= ROWS_MOST ? ROWS_MOST - 1 : r, c = c < 0 ? 0 : c >= COLS_MOST ? COLS_MOST - 1 : c;
	cr = r, cc = c;
	bars_set();
	if (r)
		vbar.first = r - 1 < vbar.first ? r - 1 : r > vbar.first + vbar.vis ? r - vbar.vis : vbar.first;
	if (c)
		hbar.first = c - 1 < hbar.first ? c - 1 : c > hbar.first + hbar.vis ? c - hbar.vis : hbar.first;
	ui_set_text(cell_e, cell_text(r, c)), cell_e->all_selected = 1;
	cell_shows();
	box->focus = cell_e, ui_caret_restart();
	ui_redraw(box);
}

static void table_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int x0 = w->x + 2, y0 = w->y + 2, base = (ROW - font_height(ui_font(0))) / 2 + font_ascent(ui_font(0));
	draw_clip(s, x0, y0, inner_w(), inner_h());
	fill(s->pm, x0, y0, inner_w(), inner_h(), C_WINDOW);
	for (int i = 0; row_y(i) < inner_h(); i = i ? i + 1 : vbar.first + 1)
		for (int k = 0; col_x(k) < inner_w(); k = k ? k + 1 : hbar.first + 1) {
			int x = x0 + col_x(k), y = y0 + row_y(i), cw = col_w(k);
			const char *t = cell_text(i, k);
			if (!i || !k)
				fill(s->pm, x, y, cw, ROW, C_FACE);
			fill(s->pm, x + cw - 1, y, 1, ROW, C_LIGHT), fill(s->pm, x, y + ROW - 1, cw, 1, C_LIGHT);
			if (!i || !k)
				fill(s->pm, x + cw - 1, y, 1, ROW, C_SHADOW), fill(s->pm, x, y + ROW - 1, cw, 1, C_SHADOW);
			int right = i && (k || now.kind == CH_SCATTER) && !isnan(number_of_text(t)), tw = right ? font_width(ui_font(0), t, -1) : 0;
			font_draw_fit(ui_font(0), s, right && tw < cw - 8 ? x + cw - 5 - tw : x + 4, y + base, cw - 8, C_TEXT, t);
		}
	draw_unclip(s);
	ui_scrollbar(s->pm, x0 + inner_w(), y0, inner_h(), vbar.first, vbar.vis, vbar.total);
	ui_hscrollbar(s->pm, x0, y0 + inner_h(), inner_w(), hbar.first, hbar.vis, hbar.total);
}

static int table_event(Widget *w, XEvent *e)
{
	int x = (e->type == ButtonPress || e->type == ButtonRelease ? e->xbutton.x : e->xmotion.x) - w->x - 2, y = (e->type == ButtonPress || e->type == ButtonRelease ? e->xbutton.y : e->xmotion.y) - w->y - 2;
	if (e->type == ButtonPress && e->xbutton.button >= Button4) {
		vbar.first += e->xbutton.button == Button4 ? -3 : 3;
		ui_bar_clamp(&vbar), cell_shows(), ui_redraw(box);
	} else if (e->type == ButtonPress && e->xbutton.button == Button1) {
		bar_held = x >= inner_w() && y < inner_h() ? 1 : y >= inner_h() && x < inner_w() ? 2 : 0;
		if (bar_held == 1)
			ui_bar_press(&vbar, y, inner_h());
		else if (bar_held)
			ui_bar_press(&hbar, x, inner_w());
		else if (x >= 0 && y >= 0 && x < inner_w() && y < inner_h())
			go_to(y < ROW ? 0 : vbar.first + y / ROW, x < NAMES ? 0 : hbar.first + 1 + (x - NAMES) / COL);
	} else if (bar_held && e->type == MotionNotify)
		bar_held == 1 ? ui_bar_motion(&vbar, y) : ui_bar_motion(&hbar, x), ui_redraw(box);
	else if (bar_held && e->type == ButtonRelease)
		ui_bar_release(bar_held == 1 ? &vbar : &hbar), bar_held = 0, ui_redraw(box);
	return 1;
}

/* ---------- how it looks ---------- */

static int round_one(void) { return now.kind == CH_PIE || now.kind == CH_RING; }

static void sample_draw(Widget *w, Surface *s)   /* (on what's behind it on the slide) */
{
	const Paint *f = slide()->back.kind ? &slide()->back : &deck->design[slide()->design].back;
	const Shape *of = had && nsel == 1 && shape_at(sel[0])->chart == had ? shape_at(sel[0]) : NULL;
	double cw = of ? of->w : deck->w * 0.8, ch = of ? of->h : deck->h * 0.6, k = fmin((w->w - 2) / cw, (w->h - 2) / ch);
	fill(s->pm, w->x, w->y, w->w, w->h, C_SHADOW);
	draw_clip(s, w->x + 1, w->y + 1, w->w - 2, w->h - 2);
	Paper *p = paper_screen(s, w->x + 1, w->y + 1, 1);
	paint_rect(p, deck->pool, f, 0, 0, w->w - 2, w->h - 2);
	plot_draw(p, &now, (w->w - 2 - cw * k) / 2, (w->h - 2 - ch * k) / 2, cw * k, ch * k, k);
	paper_free(p), draw_unclip(s);
}

static void shows(void)   /* (what goes with this kind, and with the one of its series that's chosen) */
{
	char t[LOOKS][100];
	const char *items[LOOKS] = {NULL};
	int k = now.kind, n = round_one() ? now.n : now.m, i = ser_c->value, mixes = k == CH_COLUMN || k == CH_LINE || k == CH_AREA, lines = k == CH_LINE || k == CH_RADAR || (k == CH_SCATTER && now.joined);
	n = n > LOOKS ? LOOKS : n;
	for (int j = 0; j < n; j++) {
		if (!round_one())
			plot_name(&now, j, t[j], sizeof t[j]);
		else if (now.cat)
			snprintf(t[j], sizeof t[j], "%s", now.cat[j]);
		else
			snprintf(t[j], sizeof t[j], "%d", j + 1);
		items[j] = t[j];
	}
	ui_set_items(ser_c, items, n);
	i = ser_c->value = i >= 0 && i < n ? i : n ? 0 : -1;
	int two = 0, one = i >= 0 && !round_one();
	for (int j = 0; j < now.m; j++)
		two |= plot_second(&now, j), lines |= plot_kind(&now, j) == CH_LINE;
	as_c->value = one && mixes && now.s[i].as ? now.s[i].as - 1 == CH_COLUMN ? 1 : now.s[i].as - 1 == CH_LINE ? 2 : 3 : 0;
	second_c->value = one && now.s[i].second && k != CH_RADAR;
	stack_c->disabled = k > CH_AREA;
	xname_e->disabled = yname_e->disabled = round_one() || k == CH_RADAR, grid_c->disabled = round_one();
	zname_e->disabled = !two;
	points_c->disabled = !lines;
	as_c->disabled = !one || !mixes, second_c->disabled = !one || k == CH_RADAR || now.m < 2;
	bars_set(), cell_shows();
	ui_redraw(box);
}

static void changed(Widget *w)
{
	char **to = w == title_e ? &now.title : w == xname_e ? &now.xname : w == yname_e ? &now.yname : w == zname_e ? &now.zname : NULL;
	if (to)
		free(*to), *to = *w->text ? need(strdup(w->text)) : NULL;
	int was = now.kind;
	now.kind = kind_c->value < 0 ? was : kind_c->value, now.stack = stack_c->value < 0 ? 0 : stack_c->value;
	now.legend = legend_c->value < 0 ? 0 : legend_c->value;   /* (in the order of CH_NO_LEGEND...) */
	now.points = points_c->value, now.grid = grid_c->value;
	if (w == values_c || (was != now.kind && now.labels))
		now.labels = !values_c->value ? 0 : round_one() ? SAY_PART : SAY_VALUE;
	if (was != now.kind && (was == CH_SCATTER || now.kind == CH_SCATTER))   /* (the names are numbers, or the other way) */
		table_read();
	if (now.kind != CH_SCATTER)
		now.fixed &= ~(7 << X_LOW);
	touched = 1;
	shows();
}

/* an axis whose ends its file set, and what's typed now is past them: as far as it takes, then */
static void ends_freed(void)
{
	for (int i = 0; i < now.m; i++)
		for (int j = 0; j < now.n; j++) {
			int low = plot_second(&now, i) ? Z_LOW : Y_LOW;
			if (now.s[i].v[j] < now.lim[low] || now.s[i].v[j] > now.lim[low + 1])   /* (neither, when it's none) */
				now.fixed &= ~(7 << low);
		}
}

static void typed(Widget *w)
{
	cell_put(cr, cc, w->text), touched = 1;
	table_read(), ends_freed(), shows();
}

static void as_chosen(Widget *w)
{
	static const int as[] = {0, CH_COLUMN + 1, CH_LINE + 1, CH_AREA + 1};
	int i = ser_c->value;
	(void)w;
	if (i < 0 || i >= now.m)
		return;
	now.s[i].as = as[as_c->value < 0 ? 0 : as_c->value], now.s[i].pile = 0, now.s[i].second = second_c->value;
	touched = 1, table_read(), shows();
}
static void series_chosen(Widget *w) { (void)w, shows(); }

static uint32_t *color_now(int make)   /* (of the one that's chosen: a series, or a slice) */
{
	int i = ser_c->value;
	if (i < 0 || i >= (round_one() ? now.n : now.m))
		return NULL;
	if (round_one() && !now.slice && make)
		now.slice = need(calloc((size_t)now.n + 1, sizeof *now.slice));
	return round_one() ? now.slice ? &now.slice[i] : NULL : &now.s[i].color;
}

static void swatch_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	const uint32_t *of = color_now(0);
	if (ser_c->value >= 0) {
		uint32_t c = of && *of ? *of & 0xffffff : plot_color(&now, ser_c->value);
		fill(s->pm, w->x + 5, w->y + 5, w->w - 10, w->h - 10, C_DKSHADOW);
		fill(s->pm, w->x + 6, w->y + 6, w->w - 12, w->h - 12, (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c});
	}
}
static void colored(int c)
{
	uint32_t *to = box ? color_now(1) : NULL;
	if (to)
		*to = c < 0 ? 0 : 0xff000000u | (uint32_t)c, touched = 1;
	if (box)
		ui_redraw(box);
}
static int swatch_event(Widget *w, XEvent *e)
{
	const uint32_t *of = color_now(0);
	if (e->type == ButtonPress && e->xbutton.button == Button1 && ser_c->value >= 0)
		palette_open(box, w->x, w->y - 160, _("Automatic"), of && *of ? (int)(*of & 0xffffff) : -1, colored);
	return 1;
}
static void overlay(UiWindow *w, Surface *s) { palette_draw(w, s); }

/* ---------- keys ---------- */

static void pasted(const char *s, size_t len)   /* (a table's cells, one beside the other as other programs copy them; or some text) */
{
	if (!box || !s || !len)
		return;
	int r = cr, c = cc, cells = 0;
	while (len && (s[len - 1] == '\n' || s[len - 1] == '\r'))
		len--;
	for (size_t i = 0; i < len; i++)
		cells |= s[i] == '\t' || s[i] == '\n';
	char *t = need(malloc(len + sizeof cell_e->text));
	if (!cells) {   /* (where it's being typed) */
		int a = cell_e->all_selected ? 0 : cell_e->sel_on && cell_e->sel_at < cell_e->caret ? cell_e->sel_at : cell_e->caret, z = cell_e->all_selected ? (int)strlen(cell_e->text) : cell_e->sel_on && cell_e->sel_at > cell_e->caret ? cell_e->sel_at : cell_e->caret;
		sprintf(t, "%.*s%.*s%s", a, cell_e->text, (int)len, s, cell_e->text + z);
		ui_set_text(cell_e, t), free(t), typed(cell_e);
		return;
	}
	for (size_t i = 0, n = 0; i <= len; i++) {
		if (i < len && s[i] != '\t' && s[i] != '\n') {
			if (s[i] != '\r')
				t[n++] = s[i];
			continue;
		}
		t[n] = 0, n = 0, cell_put(r, c, t);
		i < len && s[i] == '\t' ? c++ : (r++, c = cc);
	}
	free(t);
	touched = 1, table_read(), ends_freed(), shows(), go_to(cr, cc);
}

static int key(UiWindow *u, KeySym k, unsigned state)
{
	if (u->focus != cell_e)
		return 0;
	int ends = cell_e->all_selected || !*cell_e->text, rtl = ui_right_to_left(), by = k == XK_Left ? -1 : k == XK_Right ? 1 : 0;
	if (state & ControlMask && (k == XK_v || k == XK_V))
		return clip_paste_text(pasted) == 0;
	if (state & (ControlMask | ShiftMask | Mod1Mask))
		return 0;
	if (k == XK_Down || k == XK_Return || k == XK_KP_Enter || k == XK_Up || k == XK_Next || k == XK_Prior)
		go_to(cr + (k == XK_Up ? -1 : k == XK_Next ? vbar.vis : k == XK_Prior ? -vbar.vis : 1), cc);
	else if (by && (ends || (!cell_e->sel_on && cell_e->caret == (by < 0 ? 0 : (int)strlen(cell_e->text)))))
		go_to(cr, cc + (rtl ? -by : by));
	else
		return 0;
	return 1;
}

/* ---------- opened, and done ---------- */

static void gone(UiWindow *w) { (void)w, box = NULL, plot_free(&now), cells_gone(), chart_drop(had), had = NULL; }

static void done(Widget *w)
{
	(void)w;
	int any = 0, at_ = -1;
	for (int i = 0; i < now.m; i++)
		for (int j = 0; j < now.n; j++)
			any |= !isnan(now.s[i].v[j]);
	if (!any) {
		ui_message(had ? _("Edit Chart") : _("Insert Chart"), _("There's nothing to show in these cells."));
		return;
	}
	if (on_slide >= deck->n)
		on_slide = deck->at;
	for (int k = 0, from = on_slide; had && at_ < 0 && k < deck->n; k++) {   /* (its slide may have been moved meanwhile) */
		on_slide = (from + k) % deck->n;
		for (int i = 0; i < deck->slide[on_slide]->n; i++)
			at_ = deck->slide[on_slide]->s[i].chart == had ? i : at_;
	}
	if (had && (!touched || at_ < 0)) {   /* (nothing's another way, and it stays as its file has it; or it isn't there any more) */
		ui_close(box);
		return;
	}
	ChartDoc *c = need(calloc(1, sizeof *c));
	c->ref = 1, c->from = DECK_KINDS, now.empty = NULL, c->plot = now, now = (Plot){0};
	leave_text();
	if (deck->at != on_slide)
		slide_go(on_slide);
	deck_begin(deck, had ? _("Edit Chart") : _("Insert Chart"));
	Slide *o = own();
	if (had)
		chart_drop(o->s[at_].chart), o->s[at_].chart = c;
	else {
		Shape s = shape_new(SH_CHART, deck->w * 0.1, deck->h * 0.28, deck->w * 0.8, deck->h * 0.6);
		s.chart = c;
		for (int i = 0; i < o->n; i++)   /* (in the place of an empty one for text) */
			if (o->s[i].hold == HOLD_BODY && shape_blank(&o->s[i])) {
				s.x = o->s[i].x, s.y = o->s[i].y, s.w = o->s[i].w, s.h = o->s[i].h;
				slide_cut(o, i);
				break;
			}
		slide_add(o, s), at_ = o->n - 1;
	}
	deck_end(deck);
	picked_only(at_);
	ui_close(box);
	win->focus = view;
	refresh();
}

static void open_box(void)
{
	const char *const kinds[CH_KINDS] = {_("Column Chart"), _("Bar Chart"), _("Line Chart"), _("Areas"), _("Pie"), _("Ring"), _("Points (X and Y)"), _("Radar")}, *const stacks[] = {_("Side by side"), _("Stacked"), _("Stacked, as parts of 100%")},
		*const legs[] = {_("None"), _("On the right"), _("Below"), _("Above")}, *const as[] = {_("As the chart is"), kinds[CH_COLUMN], kinds[CH_LINE], kinds[CH_AREA]};
	if (!(box = ui_window(had ? _("Edit Chart") : _("Insert Chart"), W, H, 1)))
		return;
	box->on_destroy = gone, box->on_overlay = overlay, box->on_key = key;
	ui_window_icon_named(box, "deskpad-show");
	touched = 0, on_slide = deck->at, now.empty = _("There's nothing to show in these cells.");
	sample = ui_add(box, UI_CUSTOM, 12, 12, VW, VH, ""), sample->draw = sample_draw, sample->keep_ltr = 1;
	table = ui_add(box, UI_CUSTOM, 12, VH + 22, VW, H - VH - 22 - 46, ""), table->draw = table_draw, table->event = table_event;
	cell_e = ui_add(box, UI_EDIT, 12, VH + 22, 10, 10, ""), cell_e->on_change = typed;
	vbar.first = hbar.first = 0, vbar.moved = hbar.moved = moved;
	int x = 12 + VW + 16, w = W - x - 12, lw, y = 12;
	const char *const l[] = {_("Kind:"), _("Series:"), _("Title:"), _("Below the axis:"), _("Beside the axis:"), _("Beside the other axis:"), _("Legend:")};
	lw = widest(l, 7) + 10;
	Widget **const f[] = {&kind_c, &stack_c, &title_e, &xname_e, &yname_e, &zname_e, &legend_c};
	const char *const txt[] = {"", "", now.title, now.xname, now.yname, now.zname, ""};
	for (int i = 0; i < 7; i++, y += 27) {
		ui_add(box, UI_LABEL, x, y + 3, lw, 16, l[i]);
		*f[i] = ui_add(box, i < 2 || i == 6 ? UI_COMBO : UI_EDIT, x + lw, y, w - lw, 21, txt[i] ? txt[i] : ""), (*f[i])->on_change = changed;
	}
	ui_set_items(kind_c, kinds, CH_KINDS), kind_c->value = now.kind;
	ui_set_items(stack_c, stacks, 3), stack_c->value = now.stack;
	ui_set_items(legend_c, legs, 4), legend_c->value = now.legend;
	const struct { Widget **w; const char *t; int v; } c[] = {{&values_c, _("Write the values on it"), now.labels != 0}, {&points_c, _("Mark each point of a line"), now.points}, {&grid_c, _("Lines across, to read it by"), now.grid}};
	for (int i = 0; i < 3; i++, y += 21)
		*c[i].w = ui_add(box, UI_CHECK, x, y, w, 18, c[i].t), (*c[i].w)->value = c[i].v, (*c[i].w)->on_change = changed;
	const char *const l2[] = {_("Color of:"), _("Drawn as:")};
	const char *side = _("Measured by an axis at the other side");
	int ch = ui_check_h(side, w - 24);
	y += 6, lw = widest(l2, 2) + 10;
	ui_add(box, UI_GROUP, x, y, w, 80 + ch, _("Series")), y += 20;
	ui_add(box, UI_LABEL, x + 12, y + 3, lw, 16, l2[0]);
	ser_c = ui_add(box, UI_COMBO, x + 12 + lw, y, w - 24 - lw - 46, 21, ""), ser_c->on_change = series_chosen;
	ser_b = ui_add(box, UI_CUSTOM, x + w - 12 - 40, y - 1, 40, 23, ""), ser_b->draw = swatch_draw, ser_b->event = swatch_event;
	ui_add(box, UI_LABEL, x + 12, y + 30, lw, 16, l2[1]);
	as_c = ui_add(box, UI_COMBO, x + 12 + lw, y + 27, w - 24 - lw, 21, ""), ui_set_items(as_c, as, 4), as_c->on_change = as_chosen;
	second_c = ui_add(box, UI_CHECK, x + 12, y + 53, w - 24, ch, side), second_c->on_change = as_chosen;
	ok_cancel(box, done);
	table_from(&now);
	XSetTransientForHint(ui_display(), box->xwin, win->xwin);
	shows(), go_to(1, 1);
	ui_show(box);
}

int chart_now(void)
{
	return in_text == IN_NONE && nsel == 1 && shape_at(sel[0])->chart ? sel[0] : IN_NONE;
}

void chart_edit(void)
{
	int i = chart_now();
	if (i < 0)
		return;
	if (box)
		ui_close(box);
	had = shape_at(i)->chart, had->ref++;
	now = plot_copy(&had->plot);
	open_box();
}

void chart_insert(void)
{
	static const double v[2][4] = {{24, 38, 31, 45}, {18, 22, 35, 29}};
	const Design *g = &deck->design[slide()->design];
	char t[80];
	leave_text();
	if (box)
		ui_close(box);
	now = (Plot){.kind = CH_COLUMN, .legend = CH_BELOW, .grid = 1, .n = 4, .ink = 0xff000000u | g->words, .size = 14, .head = 20, .pen = 1, .nwheel = 12};
	snprintf(now.font, sizeof now.font, "%s", g->body);
	for (int i = 0; i < 6; i++)
		now.wheel[i] = g->color[C_ACCENT1 + i], now.wheel[6 + i] = color_lum(g->color[C_ACCENT1 + i], 1, 0.6, 0);
	now.cat = need(malloc(4 * sizeof *now.cat));
	for (int j = 0; j < 4; j++)   /* (something to type over) */
		snprintf(t, sizeof t, _("Category %d"), j + 1), now.cat[j] = need(strdup(t));
	for (int i = 0; i < 2; i++) {
		PlotSeries *s = plot_series(&now);
		snprintf(t, sizeof t, _("Series %d"), i + 1), s->name = need(strdup(t));
		s->v = memcpy(need(malloc(sizeof v[i])), v[i], sizeof v[i]);
	}
	open_box();
}

void chartbox_closed(void)
{
	if (box)
		ui_close(box);
}

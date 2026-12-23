/* Show's boxes: designs, what's behind a slide, how it comes in, tables, links, finding, the slides' size, a shape's place. */
#include "../../common/browse.h"
#include "../../common/config.h"
#include "../../common/i18n.h"
#include "../works/print.h"
#include "show.h"
#include "util.h"

#include <ctype.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int paper_kind;

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

static double num(const char *t)
{
	char b[64];
	snprintf(b, sizeof b, "%.63s", t);
	for (char *p = b; *p; p++)
		if (*p == ',')
			*p = '.';
	return strtod(b, NULL);
}

static void say(char *o, size_t n, double v)   /* (as the country writes it) */
{
	snprintf(o, n, "%.2f", v);
	size_t l = strlen(o);
	while (l && o[l - 1] == '0')
		o[--l] = 0;
	if (l && o[l - 1] == '.')
		o[--l] = 0;
	char *p = strchr(o, '.');
	if (p)
		*p = *i18n_radix();
}

static double unit(void) { return works_inches() ? 72 : 72 / 2.54; }   /* (points) */
static const char *unit_name(void) { return works_inches() ? "in" : "cm"; }

static int widest(const char *const *t, int n)
{
	int w = 0;
	for (int i = 0; i < n; i++)
		w = ui_text_w(t[i], 0) > w ? ui_text_w(t[i], 0) : w;
	return w;
}

static void shut(Widget *w) { ui_close(w->win); }

static void ok_cancel(UiWindow *u, void (*ok)(Widget *))
{
	Widget *b = ui_add(u, UI_BUTTON, u->w - 12 - 156, u->h - 35, 75, 23, _("OK"));
	b->on_change = ok, b->is_default = 1;
	b = ui_add(u, UI_BUTTON, u->w - 12 - 75, u->h - 35, 75, 23, _("Cancel"));
	b->on_change = shut, b->is_cancel = 1;
}

/* one small box at a time */
static UiWindow *small;
static void small_gone(UiWindow *u) { (void)u, small = NULL; }
static int small_open(const char *title, int w, int h)
{
	if (small)
		ui_close(small);
	if (!(small = ui_window(title, w, h, 1)))
		return 0;
	small->on_destroy = small_gone;
	XSetTransientForHint(ui_display(), small->xwin, win->xwin);
	return 1;
}

/* ---------- designs ---------- */

static UiWindow *dwin;
static Widget *grid, *all_c;
static int dpick, dnum, dmap[64];
static Surface dpic[64];
enum { DW = 150, DGAP = 12, DCOLS = 3 };
static int dh(void) { return (int)(DW * deck->h / deck->w + 0.5); }

static void d_gone(UiWindow *u)
{
	(void)u;
	dwin = NULL;
	for (int i = 0; i < 64; i++)
		surface_free(&dpic[i]), memset(&dpic[i], 0, sizeof dpic[i]);
}

static void d_draw(Widget *w, Surface *s)
{
	int H = dh();
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	fill(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 4, C_WINDOW);
	for (int i = 0; i < dnum; i++) {
		int x = w->x + DGAP + i % DCOLS * (DW + DGAP), y = w->y + DGAP + i / DCOLS * (H + 18 + DGAP);
		if (!dpic[i].pm) {   /* (a slide as it'd be with it) */
			const Design *g = &deck->design[dmap[i]];
			static const char *const t[] = {N_("Title"), N_("Text")};
			Slide *o = slide_new(deck);
			o->design = dmap[i], slide_lay(deck, o, LAY_CONTENT);
			for (int k = 0; k < o->n && k < 2; k++)
				para_add(&o->s[k].text.p[0], _(t[k]), (int)strlen(_(t[k])), o->s[k].text.p[0].look);
			for (int k = 0; k < 4; k++) {
				Shape b = shape_new(SH_SHAPE, deck->w * (0.09 + k * 0.21), deck->h * 0.62, deck->w * 0.18, deck->h * 0.2);
				b.fill = paint_solid(g->color[C_ACCENT1 + k]), slide_add(o, b);
			}
			surface_ensure(&dpic[i], DW, H);
			draw_clip_suspend(&dpic[i]);
			Paper *p = paper_screen(&dpic[i], 0, 0, DW / deck->w);
			slide_draw(p, deck, o, 0, 0);
			paper_free(p), slide_drop(o);
		}
		if (i == dpick)
			fill(s->pm, x - 4, y - 4, DW + 8, H + 24, C_SELECT);
		fill(s->pm, x - 1, y - 1, DW + 2, H + 2, C_SHADOW);
		dcopy(dpic[i].pm, s->pm, draw_gc(), 0, 0, DW, H, x, y);
		const char *n = deck->design[dmap[i]].name;
		for (int k = 0; k < deck_ndesigns(); k++)
			if (!strcmp(design_name(k), n))
				n = _(design_name(k));
		int nw = font_width(ui_font(0), n, -1);
		font_draw_fit(ui_font(0), s, x + (nw < DW ? (DW - nw) / 2 : 0), y + H + 14, DW, i == dpick ? C_SELTEXT : C_TEXT, n);
	}
}

static void d_apply(Widget *w)
{
	int every = all_c->value;
	leave_text();
	nsel = 0;
	deck_begin(deck, _("Design"));
	for (int i = 0; i < deck->n; i++)
		if (every || (chosen_slides && chosen_slides[i]) || i == deck->at)
			slide_design(deck, deck_own(deck, i), dmap[dpick]);
	deck_end(deck);
	refresh();
	ui_close(w->win);
}

static int d_event(Widget *w, XEvent *e)
{
	static Time last_t;
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 0;
	int c = (e->xbutton.x - w->x - DGAP / 2) / (DW + DGAP), r = (e->xbutton.y - w->y - DGAP / 2) / (dh() + 18 + DGAP), i = r * DCOLS + c;
	if (c < 0 || c >= DCOLS || i < 0 || i >= dnum)
		return 1;
	int dbl = i == dpick && e->xbutton.time - last_t < 400;
	dpick = i, last_t = e->xbutton.time;
	ui_damage(w);
	if (dbl)
		d_apply(w);
	return 1;
}

static int d_key(UiWindow *u, KeySym k, unsigned state)   /* (the arrows go among the designs, whatever has the focus) */
{
	(void)u, (void)state;
	int by = k == XK_Left ? -1 : k == XK_Right ? 1 : k == XK_Up ? -DCOLS : k == XK_Down ? DCOLS : 0;
	if (by && dpick + by >= 0 && dpick + by < dnum)
		dpick += by, ui_damage(grid);
	return by != 0;
}

void design_box(void)
{
	if (dwin) {
		XRaiseWindow(ui_display(), dwin->xwin);
		return;
	}
	dnum = 0;
	for (int i = 0; i < deck_ndesigns(); i++)
		dmap[dnum++] = deck_usual(deck, i);
	for (int i = 0; i < deck->n && dnum < 15; i++) {   /* (and those the slides have, from their file) */
		int k = 0;
		while (k < dnum && dmap[k] != deck->slide[i]->design)
			k++;
		if (k == dnum)
			dmap[dnum++] = deck->slide[i]->design;
	}
	for (int i = dpick = 0; i < dnum; i++)
		dpick = dmap[i] == slide()->design ? i : dpick;
	int rows = (dnum + DCOLS - 1) / DCOLS, w = DCOLS * (DW + DGAP) + DGAP, h = rows * (dh() + 18 + DGAP) + DGAP;
	if (!(dwin = ui_window(_("Design"), w + 24, h + 24 + 22 + 35, 1)))
		return;
	dwin->on_destroy = d_gone, dwin->on_key = d_key;
	XSetTransientForHint(ui_display(), dwin->xwin, win->xwin);
	grid = ui_add(dwin, UI_CUSTOM, 12, 12, w, h, ""), grid->draw = d_draw, grid->event = d_event, grid->keep_ltr = 1;
	all_c = ui_add(dwin, UI_CHECK, 12, h + 18, w, 18, _("All the slides")), all_c->value = 1;
	ok_cancel(dwin, d_apply);
	ui_show(dwin);
}

/* ---------- what's behind ---------- */

static UiWindow *bwin;
static Widget *how_r[4], *c1_b, *c2_b, *dir_c, *plain_c, *ball_c, *see;
static uint32_t c1, c2;
static int back_pic;
static const int16_t dirs[] = {90, 0, 45, 135, -1};

static Paint back_now(void)
{
	Paint p = {0};
	if (how_r[1]->value)
		p = paint_solid(c1);
	else if (how_r[2]->value) {
		int d = dirs[dir_c->value < 0 ? 0 : dir_c->value];
		p.kind = d < 0 ? PAINT_ROUND : PAINT_SHADE, p.angle = (int16_t)(d < 0 ? 0 : d), p.nstop = 2, p.c = c1, p.stop[0].c = c1, p.stop[1].c = c2, p.stop[1].at = 100;
	} else if (how_r[3]->value && back_pic)
		p.kind = PAINT_PIC, p.pic = back_pic;
	return p;
}

static void see_draw(Widget *w, Surface *s)
{
	Paint p = back_now();
	const Paint *f = p.kind ? &p : &deck->design[slide()->design].back;
	fill(s->pm, w->x, w->y, w->w, w->h, C_SHADOW);
	Paper *pp = paper_screen(s, w->x + 1, w->y + 1, 1);
	draw_clip(s, w->x + 1, w->y + 1, w->w - 2, w->h - 2);
	paint_rect(pp, deck, f, 0, 0, w->w - 2, w->h - 2);
	draw_unclip(s);
	paper_free(pp);
}

static void swatch_draw(Widget *w, Surface *s)
{
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	fill(s->pm, w->x + 5, w->y + 5, w->w - 22, w->h - 10, rgb(w == c1_b ? c1 : c2));
	for (int j = 0; j < 3; j++)
		fill(s->pm, w->x + w->w - 12 + j, w->y + 10 + j, 5 - 2 * j, 1, C_TEXT);
}

static void b_kind(int k)
{
	for (int i = 0; i < 4; i++)
		how_r[i]->value = i == k, ui_damage(how_r[i]);
	ui_damage(see);
}
static void b_pic(const char *p)
{
	size_t n;
	const char *kind;
	int w, h;
	FILE *f = p && *p ? fopen(p, "re") : NULL;
	Buf b = {0};
	char t[16384];
	while (f && (n = fread(t, 1, sizeof t, f)) > 0 && b.n < (200u << 20))
		buf_add(&b, t, n);
	if (f)
		fclose(f);
	if (!bwin)
		;
	else if (b.p && pic_kind(b.p, b.n, &kind, &w, &h))
		back_pic = doc_pic(deck->pool, b.p, b.n, kind, w, h), b_kind(3);
	else if (p && *p)
		ui_message(_("Deskpad Show"), _("That isn't a picture that can be put in a document. PNG and JPEG are."));
	free(b.p);
}
static void b_browse(Widget *w)
{
	static const char *const exts[] = {".png", ".jpg", ".jpeg", NULL};
	char dir[PATH_MAX];
	(void)w;
	if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
		snprintf(dir, sizeof dir, "/");
	file_browse(bwin, dir, exts, "image-x-generic", b_pic);
}
static void c1_set(int c) { if (c >= 0) c1 = (uint32_t)c; if (!how_r[2]->value) b_kind(1); ui_damage(c1_b), ui_damage(see); }
static void c2_set(int c) { if (c >= 0) c2 = (uint32_t)c; b_kind(2), ui_damage(c2_b); }
static int swatch_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		palette_open(bwin, w->x, w->y + w->h, _("Automatic"), (int)(w == c1_b ? c1 : c2), w == c1_b ? c1_set : c2_set);
	return 1;
}
static void b_changed(Widget *w) { if (w == dir_c) b_kind(2); else ui_damage(see); }
static void b_gone(UiWindow *u) { (void)u, bwin = NULL; }
static void b_over(UiWindow *u, Surface *s) { palette_draw(u, s); }

static void b_apply(Widget *w)
{
	Paint p = back_now();
	int every = ball_c->value, bare = plain_c->value;
	leave_text();
	deck_begin(deck, _("Background"));
	for (int i = 0; i < deck->n; i++)
		if (every || (chosen_slides && chosen_slides[i]) || i == deck->at) {
			Slide *s = deck_own(deck, i);
			s->back = p, s->plain = bare;
		}
	deck_end(deck);
	refresh();
	ui_close(w->win);
}

void back_box(void)
{
	const char *const kind[] = {_("The design's own"), _("One color"), _("Two colors, shaded"), _("A picture")}, *const dn[] = {_("From top to bottom"), _("From left to right"), _("Slanting down"), _("Slanting up"), _("From the middle")};
	if (bwin) {
		XRaiseWindow(ui_display(), bwin->xwin);
		return;
	}
	const Slide *s = slide();
	const Paint *f = s->back.kind ? &s->back : &deck->design[s->design].back;
	int lw = widest(kind, 4) + 26, dw = widest(dn, 5) + 30 > 118 ? widest(dn, 5) + 30 : 118, w = lw + dw + 124;
	if (!(bwin = ui_window(_("Background"), w, 228, 1)))
		return;
	bwin->on_destroy = b_gone, bwin->on_overlay = b_over;
	XSetTransientForHint(ui_display(), bwin->xwin, win->xwin);
	c1 = f->kind == PAINT_SOLID || f->nstop ? f->c : 0xffffff, c2 = f->nstop > 1 ? f->stop[f->nstop - 1].c : deck->design[s->design].color[C_ACCENT1], back_pic = s->back.kind == PAINT_PIC ? s->back.pic : 0;
	for (int i = 0; i < 4; i++)
		how_r[i] = ui_add(bwin, UI_RADIO, 12, 14 + i * 28, lw, 18, kind[i]), how_r[i]->group = 1, how_r[i]->on_change = b_changed;
	int k = s->back.kind;
	how_r[!k ? 0 : k == PAINT_SOLID ? 1 : k == PAINT_PIC ? 3 : 2]->value = 1;
	c1_b = ui_add(bwin, UI_CUSTOM, 12 + lw, 39, 56, 23, ""), c2_b = ui_add(bwin, UI_CUSTOM, 12 + lw + 62, 39, 56, 23, "");
	c1_b->draw = c2_b->draw = swatch_draw, c1_b->event = c2_b->event = swatch_event;
	dir_c = ui_add(bwin, UI_COMBO, 12 + lw, 68, dw, 21, "");
	ui_set_items(dir_c, dn, 5), dir_c->value = 0, dir_c->on_change = b_changed;
	for (int i = 0; i < 5; i++)
		if (k == PAINT_SHADE && dirs[i] == s->back.angle)
			dir_c->value = i;
	if (k == PAINT_ROUND)
		dir_c->value = 4;
	Widget *b = ui_add(bwin, UI_BUTTON, 12 + lw, 95, dw, 23, _("Browse..."));
	b->on_change = b_browse;
	int sw = w - lw - dw - 36;
	see = ui_add(bwin, UI_CUSTOM, w - 12 - sw, 39, sw, (int)(sw * deck->h / deck->w), ""), see->draw = see_draw;
	plain_c = ui_add(bwin, UI_CHECK, 12, 134, w - 24, 18, _("Leave out the design's own shapes")), plain_c->value = s->plain;
	ball_c = ui_add(bwin, UI_CHECK, 12, 156, w - 24, 18, _("All the slides"));
	ok_cancel(bwin, b_apply);
	ui_show(bwin);
}

/* ---------- how it comes in ---------- */

static Widget *a_e, *b_e, *a_c, *b_c, *c_c, *q_e[5];

static void turn_ok(Widget *w)
{
	int t = a_c->value < 0 ? 0 : a_c->value, every = c_c->value;
	double secs = num(a_e->text), stay = b_c->value ? num(b_e->text) : 0;
	secs = secs < 0.1 ? 0.1 : secs > 10 ? 10 : secs, stay = stay < 0 ? 0 : stay > 86400 ? 86400 : stay;
	deck_begin(deck, _("Transition"));
	for (int i = 0; i < deck->n; i++)
		if (every || (chosen_slides && chosen_slides[i]) || i == deck->at) {
			Slide *s = deck_own(deck, i);
			s->trans = t, s->secs = (float)secs, s->stay = (float)stay;
		}
	deck_end(deck);
	refresh();
	ui_close(w->win);
}

void turn_box(void)
{
	const char *const kind[TRANS_KINDS] = {_("None"), _("Fade"), _("Push"), _("Wipe"), _("Cover"), _("Split")}, *const lab[] = {_("The slide comes in:"), _("For, in seconds:")}, *go_ = _("Goes on by itself after, in seconds:");
	int lw = widest(lab, 2) + 10, gw = ui_text_w(go_, 0) + 28, w = lw + 170;
	char t[32];
	w = gw + 84 > w ? gw + 84 : w;
	if (!small_open(_("Transition"), w, 166))
		return;
	const Slide *s = slide();
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab[0]), a_c = ui_add(small, UI_COMBO, 12 + lw, 12, 140, 21, "");
	ui_set_items(a_c, kind, TRANS_KINDS), a_c->value = s->trans;
	say(t, sizeof t, s->secs), ui_add(small, UI_LABEL, 12, 42, lw, 16, lab[1]), a_e = ui_add(small, UI_EDIT, 12 + lw, 39, 54, 21, t);
	b_c = ui_add(small, UI_CHECK, 12, 70, gw - 6, 18, go_), b_c->value = s->stay > 0;
	say(t, sizeof t, s->stay > 0 ? s->stay : 5), b_e = ui_add(small, UI_EDIT, 12 + gw, 68, 54, 21, t);
	c_c = ui_add(small, UI_CHECK, 12, 96, w - 24, 18, _("All the slides"));
	ok_cancel(small, turn_ok);
	ui_show(small);
}

/* ---------- a table ---------- */

void table_in(int rows, int cols)
{
	const Design *g = &deck->design[slide()->design];
	double w = deck->w * 0.8, h = 30.0 * rows;
	Shape s = shape_new(SH_TABLE, deck->w * 0.1, deck->h * 0.28, w, h);
	leave_text();
	s.table = table_new(rows, cols, (int)(w * 20));
	Table *t = s.table;
	t->pad = 144, t->line = 8, t->color = g->color[C_LIGHT1], t->head = 1;
	Look l = deck->pool->look[plain_look(deck, g, 36)];
	Set st = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	uint32_t main_ = g->color[C_ACCENT1];
	int dark = (int)((g->words >> 16 & 255) * 3 + (g->words >> 8 & 255) * 6 + (g->words & 255)) > 1500;   /* (light words: on a dark design) */
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < cols; c++) {
			uint32_t f = 0, base = dark ? g->color[C_LIGHT1] : 0xffffff;
			for (int i = 0; i < 24; i += 8)   /* (its colour, thinned: every other row more) */
				f |= (uint32_t)lround((main_ >> i & 255) * (r & 1 ? 0.22 : 0.11) + (base >> i & 255) * (r & 1 ? 0.78 : 0.89)) << i;
			cell_of(t, r, c)->fill = r ? f : main_, cell_of(t, r, c)->valign = 1;
			t->height[r] = 600;
			Look k = l;
			k.flags = r ? 0 : L_BOLD;
			if (!r)
				k.color = (main_ >> 16 & 255) * 3 + (main_ >> 8 & 255) * 6 + (main_ & 255) < 1400 ? 0xffffff : 0x202020;
			Para *p = text_push(&s.text);
			p->look = doc_look(deck->pool, &k), p->set = doc_set(deck->pool, &st), p->table = 1, p->row = (int16_t)r, p->col = (int16_t)c;
		}
	deck_begin(deck, _("Insert Table"));
	Slide *o = own();
	for (int i = 0; i < o->n; i++)   /* (in the place of an empty one for text) */
		if (o->s[i].hold == HOLD_BODY && shape_blank(&o->s[i])) {
			s.x = o->s[i].x, s.y = o->s[i].y;
			for (int c = 0; c < cols; c++)
				t->width[c] = (int32_t)(o->s[i].w * 20 * (c + 1) / cols) - (int32_t)(o->s[i].w * 20 * c / cols);
			slide_cut(o, i);
			break;
		}
	shape_settle(deck, &s);
	slide_add(o, s);
	deck_end(deck);
	enter_text(slide()->n - 1, 0);
}

static void table_ok(Widget *w)
{
	int r = atoi(a_e->text), c = atoi(b_e->text);
	ui_close(w->win);
	if (r > 0 && c > 0)
		table_in(r > 60 ? 60 : r, c > 20 ? 20 : c);
}

void table_box(void)
{
	const char *const lab[] = {_("Rows:"), _("Columns:")};
	int lw = widest(lab, 2) + 10;
	if (!small_open(_("Insert Table"), lw + 78 > 190 ? lw + 78 : 190, 110))
		return;
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab[0]), a_e = ui_add(small, UI_EDIT, 12 + lw, 12, 54, 21, "3");
	ui_add(small, UI_LABEL, 12, 42, lw, 16, lab[1]), b_e = ui_add(small, UI_EDIT, 12 + lw, 39, 54, 21, "3");
	ok_cancel(small, table_ok);
	small->focus = a_e, a_e->all_selected = 1;
	ui_show(small);
}

/* ---------- a link ---------- */

static void link_ok(Widget *w)
{
	char to[600];
	setf(to, sizeof to, "%s", a_e->text);
	ui_close(w->win);
	if (*to && !strstr(to, "://") && strncmp(to, "mailto:", 7)) {
		char o[640];
		snprintf(o, sizeof o, "%s%s", strchr(to, '@') && !strchr(to, '/') ? "mailto:" : "https://", to);
		setf(to, sizeof to, "%.599s", o);
	}
	if (in_text != IN_NONE && !marked()) {   /* (nothing chosen: the address itself, typed) */
		if (!*to)
			return;
		words_type(to, (int)strlen(to));
		anchor = (Pos){caret.p, caret.at - (int)strlen(to)};
	}
	change_look((Change){.what = CH_LINK, .l = {.link = *to ? doc_word(deck->pool, to) : 0, .color = *to ? deck->design[slide()->design].color[C_LINK] : deck->design[slide()->design].words}}, *to ? _("Insert Link") : _("Remove Link"));
	if (in_text != IN_NONE)
		words_go(last(), 0);
}

void link_box(void)
{
	const char *lab = _("Address:");
	if (in_text == IN_NONE && nsel == 1)
		enter_text(sel[0], 1);
	if (in_text == IN_NONE)
		return;
	const Para *p = &words()->p[caret.p];
	uint32_t k = 0;
	if (p->n && !marked()) {   /* (the one it's in, whole) */
		int a = caret.at < p->n ? caret.at : p->n - 1, r = 0, from = 0;
		while (p->run[r].end <= a)
			from = p->run[r++].end;
		if ((k = deck->pool->look[p->run[r].look].link))
			anchor = (Pos){caret.p, from}, caret = (Pos){caret.p, p->run[r].end}, refresh();
	} else if (marked())
		k = deck->pool->look[para_look_at(&words()->p[first().p], first().at)].link;
	int lw = ui_text_w(lab, 0) + 10;
	if (!small_open(k ? _("Edit Link") : _("Insert Link"), 360, 84))
		return;
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab), a_e = ui_add(small, UI_EDIT, 12 + lw, 12, 336 - lw, 21, k ? deck->pool->word[k] : "");
	ok_cancel(small, link_ok);
	small->focus = a_e;
	ui_show(small);
}

/* ---------- found and replaced ---------- */

static UiWindow *fwin;
static Widget *what_e, *with_e, *case_c;
static char what_last[512], with_last[512];
static int case_last;

static void f_keep(void)
{
	setf(what_last, sizeof what_last, "%s", what_e->text), case_last = case_c->value;
	if (with_e)
		setf(with_last, sizeof with_last, "%s", with_e->text);
}
static void f_gone(UiWindow *u) { (void)u, f_keep(), fwin = NULL; }
static void f_aside(void)
{
	int x, y, h;
	if (fwin && marked() && caret_shown_at(&x, &y, &h))
		works_aside(fwin, win, x - 80, y, 80, h);
}
static void f_next(Widget *w) { (void)w, f_keep(), find_go(what_last, case_last, 0), f_aside(); }
static void f_one(Widget *w) { (void)w, f_keep(), (void)replace_one(what_last, with_last, case_last), f_aside(); }
static void f_all(Widget *w)
{
	char t[160];
	(void)w, f_keep();
	int n = replace_all(what_last, with_last, case_last);
	snprintf(t, sizeof t, ngettext("%d was replaced.", "%d were replaced.", (unsigned long)n), n);
	ui_message(_("Deskpad Show"), t);
}

void find_box(int replace)
{
	const char *const lab[] = {_("Find:"), _("Replace with:")}, *const bt[] = {_("Find Next"), _("Replace"), _("Replace All"), _("Close")};
	int lw = widest(lab, replace ? 2 : 1) + 10, bw = widest(bt, 4) + 18, w;
	bw = bw < 75 ? 75 : bw, w = 12 + lw + 184 + 12 + bw + 12;
	if (fwin)
		ui_close(fwin);
	if (!(fwin = ui_window(replace ? _("Replace") : _("Find"), w, replace ? 126 : 74, 1)))
		return;
	XSetTransientForHint(ui_display(), fwin->xwin, win->xwin);
	fwin->on_destroy = f_gone;
	ui_add(fwin, UI_LABEL, 12, 15, lw, 16, lab[0]), what_e = ui_add(fwin, UI_EDIT, 12 + lw, 12, 184, 21, what_last), with_e = NULL;
	if (replace)
		ui_add(fwin, UI_LABEL, 12, 42, lw, 16, lab[1]), with_e = ui_add(fwin, UI_EDIT, 12 + lw, 39, 184, 21, with_last);
	case_c = ui_add(fwin, UI_CHECK, 12 + lw, replace ? 68 : 42, 184, 18, _("Match case")), case_c->value = case_last;
	Widget *b = ui_add(fwin, UI_BUTTON, w - 12 - bw, 11, bw, 23, bt[0]);
	b->on_change = f_next, b->is_default = 1;
	if (replace) {
		b = ui_add(fwin, UI_BUTTON, w - 12 - bw, 38, bw, 23, bt[1]), b->on_change = f_one;
		b = ui_add(fwin, UI_BUTTON, w - 12 - bw, 65, bw, 23, bt[2]), b->on_change = f_all;
	}
	b = ui_add(fwin, UI_BUTTON, w - 12 - bw, replace ? 92 : 38, bw, 23, bt[3]), b->on_change = shut, b->is_cancel = 1;
	fwin->focus = what_e, what_e->all_selected = 1;
	ui_show(fwin);
}

/* ---------- the slides' size, and how they're printed ---------- */

static const struct { const char *name; double w, h; } sizes[] = {{N_("Wide screen (16:9)"), 960, 540}, {N_("Screen (16:10)"), 864, 540}, {N_("Screen (4:3)"), 720, 540}, {"A4", 841.9, 595.3}, {N_("Letter"), 792, 612}};
enum { NSIZES = 5 };

static void size_picked(Widget *w)
{
	char t[32];
	if (w->value < 0 || w->value >= NSIZES)
		return;
	say(t, sizeof t, sizes[w->value].w / unit()), ui_set_text(a_e, t), say(t, sizeof t, sizes[w->value].h / unit()), ui_set_text(b_e, t);
}
static void size_typed(Widget *w) { (void)w; if (a_c->value != NSIZES) a_c->value = NSIZES, ui_damage(a_c); }

static void fit(Shape *s, double fx, double fy)   /* (its place by the new size; a picture and what's turned keep their proportions) */
{
	double k = s->kind == SH_PIC || s->turn != 0 ? fmin(fx, fy) : 0, cx = (s->x + s->w / 2) * fx, cy = (s->y + s->h / 2) * fy;
	s->w *= k ? k : fx, s->h *= k ? k : fy;
	s->x = cx - s->w / 2, s->y = cy - s->h / 2;
	if (s->table) {
		for (int c = 0; c < s->table->cols; c++)
			s->table->width[c] = (int32_t)(s->table->width[c] * fx);
		for (int r = 0; r < s->table->rows; r++)
			s->table->height[r] = (int32_t)(s->table->height[r] * fy);
	}
}

static void page_ok(Widget *w)
{
	double W = num(a_e->text) * unit(), H = num(b_e->text) * unit(), fx, fy;
	paper_kind = b_c->value == 0 ? 0 : b_c->value == 1 ? 1 : b_c->value == 2 ? 2 : b_c->value == 3 ? 3 : 6;
	int size = a_c->value;
	if (size >= 0 && size < NSIZES)
		W = sizes[size].w, H = sizes[size].h;
	if (W < 72 || H < 72 || W > 4000 || H > 4000) {
		ui_message(_("Page Setup"), _("That size can't be used for slides."));
		return;
	}
	ui_close(w->win);
	if (fabs(W - deck->w) < 0.5 && fabs(H - deck->h) < 0.5)
		return;
	fx = W / deck->w, fy = H / deck->h;
	leave_text(), nsel = 0;
	deck_begin(deck, _("Page Setup"));
	int *map = calloc((size_t)deck->ndesign + 1, sizeof *map), had = deck->ndesign;
	if (!map)
		abort();
	for (int i = 0; i < deck->n; i++) {   /* (another of each design, for the new size: undone, the old ones are there still) */
		Slide *s = deck_own(deck, i);
		int d = s->design;
		if (d < had && !map[d]) {
			Design g = deck->design[d];
			g.s = calloc((size_t)g.n + 1, sizeof *g.s);
			if (!g.s)
				abort();
			for (int k = 0; k < g.n; k++)
				g.s[k] = shape_copy(&deck->design[d].s[k]), fit(&g.s[k], fx, fy);
			for (int k = 0; k < 4; k++)
				g.at[k][0] *= fx, g.at[k][1] *= fy, g.at[k][2] *= fx, g.at[k][3] *= fy;
			map[d] = deck_design(deck, &g);
		}
		s->design = map[d];
		for (int k = 0; k < s->n; k++)
			fit(&s->s[k], fx, fy);
	}
	free(map);
	deck->w = W, deck->h = H;
	for (int i = 0; i < deck->n; i++)
		for (int k = 0; k < deck->slide[i]->n; k++)
			shape_settle(deck, &deck->slide[i]->s[k]);
	deck->serial++;
	deck_end(deck);
	panel_forget();
	refresh();
}

void page_box(void)
{
	const char *names[NSIZES + 1], *const lab[] = {_("The slides are for:"), _("Width:"), _("Height:"), _("On paper:")}, *const pk[] = {_("A slide on each page"), _("Each slide with its notes"), _("2 slides on each page"), _("3 slides on each page"), _("6 slides on each page")};
	int lw = widest(lab, 4) + 10, at_ = NSIZES;
	char t[32];
	for (int i = 0; i < NSIZES; i++) {
		names[i] = strcmp(sizes[i].name, "A4") ? _(sizes[i].name) : "A4";
		if (fabs(sizes[i].w - deck->w) < 1 && fabs(sizes[i].h - deck->h) < 1)
			at_ = i;
	}
	names[NSIZES] = _("Another size");
	int cw = widest(names, NSIZES + 1) + 30;
	cw = widest(pk, 5) + 30 > cw ? widest(pk, 5) + 30 : cw;
	if (!small_open(_("Page Setup"), 24 + lw + cw, 174))
		return;
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab[0]), a_c = ui_add(small, UI_COMBO, 12 + lw, 12, cw, 21, "");
	ui_set_items(a_c, names, NSIZES + 1), a_c->value = at_, a_c->on_change = size_picked;
	say(t, sizeof t, deck->w / unit()), ui_add(small, UI_LABEL, 12, 42, lw, 16, lab[1]), a_e = ui_add(small, UI_EDIT, 12 + lw, 39, 54, 21, t);
	ui_add(small, UI_LABEL, 12 + lw + 60, 42, 24, 16, unit_name());
	say(t, sizeof t, deck->h / unit()), ui_add(small, UI_LABEL, 12, 69, lw, 16, lab[2]), b_e = ui_add(small, UI_EDIT, 12 + lw, 66, 54, 21, t);
	ui_add(small, UI_LABEL, 12 + lw + 60, 69, 24, 16, unit_name());
	a_e->on_change = b_e->on_change = size_typed;
	ui_add(small, UI_LABEL, 12, 104, lw, 16, lab[3]), b_c = ui_add(small, UI_COMBO, 12 + lw, 101, cw, 21, "");
	ui_set_items(b_c, pk, 5), b_c->value = paper_kind == 0 ? 0 : paper_kind == 1 ? 1 : paper_kind == 2 ? 2 : paper_kind == 3 ? 3 : 4;
	ok_cancel(small, page_ok);
	ui_show(small);
}

/* ---------- a shape's place ---------- */

static void placed(Shape *s, const void *arg)
{
	const double *q = arg;
	s->x = q[0], s->y = q[1], s->turn = fmod(q[4] + 3600, 360);
	if (s->table) {
		double k = q[2] / fmax(s->w, 1);
		for (int c = 0; c < s->table->cols; c++)
			s->table->width[c] = (int32_t)fmax(s->table->width[c] * k, 100);
		s->turn = 0;
	} else
		s->w = q[2], s->h = q[3];
}

static void place_ok(Widget *w)
{
	double q[5];
	for (int i = 0; i < 5; i++)
		q[i] = num(q_e[i]->text) * (i < 4 ? unit() : 1);
	ui_close(w->win);
	q[2] = q[2] < 0 ? 0 : q[2] > 10000 ? 10000 : q[2], q[3] = q[3] < 0 ? 0 : q[3] > 10000 ? 10000 : q[3];
	change_shapes(placed, q, _("Size and Place"));
}

void place_box(void)
{
	const char *const lab[] = {_("From the left:"), _("From the top:"), _("Width:"), _("Height:"), _("Turned, in degrees:")};
	int lw = widest(lab, 5) + 10;
	char t[32];
	if (nsel != 1)
		return;
	const Shape *s = shape_at(sel[0]);
	const double v[] = {s->x / unit(), s->y / unit(), s->w / unit(), s->h / unit(), s->turn};
	if (!small_open(_("Size and Place"), lw + 120 > 196 ? lw + 120 : 196, 24 + 5 * 27 + 35))
		return;
	for (int i = 0; i < 5; i++) {
		say(t, sizeof t, v[i]);
		ui_add(small, UI_LABEL, 12, 15 + i * 27, lw, 16, lab[i]), q_e[i] = ui_add(small, UI_EDIT, 12 + lw, 12 + i * 27, 60, 21, t);
		if (i < 4)
			ui_add(small, UI_LABEL, 12 + lw + 66, 15 + i * 27, 24, 16, unit_name());
	}
	ok_cancel(small, place_ok);
	ui_show(small);
}

void boxes_closed(void)
{
	if (small)
		ui_close(small);
	if (dwin)
		ui_close(dwin);
	if (bwin)
		ui_close(bwin);
}

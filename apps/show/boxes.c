/* Show's boxes: designs, what's behind a slide, how it comes in, tables, links, finding, the slides' size, a shape's place. */
#include "../../common/browse.h"
#include "../../common/config.h"
#include "../../common/i18n.h"
#include "../../common/image.h"
#include "../works/print.h"
#include "show.h"
#include "util.h"
#include "../works/box.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int paper_kind;

static double unit(void) { return works_inches() ? 72 : 72 / 2.54; }   /* (points) */
static const char *unit_name(void) { return works_inches() ? _("in") : _("cm"); }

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
			paper_free(p), draw_clip_resume(s), slide_drop(o);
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
	for (int i = -1; i < deck->n && dnum < 15; i++) {   /* (and those the slides have, from their file: this one's first) */
		int k = 0, g = deck->slide[i < 0 ? deck->at : i]->design;
		while (k < dnum && dmap[k] != g)
			k++;
		if (k == dnum)
			dmap[dnum++] = g;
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
static int back_pic, dir_had;
static Paint back_had;                   /* (the slide's own, as the box was opened) */
static const int16_t dirs[] = {90, 0, 45, 135, -1};

static Paint back_now(void)
{
	Paint p = {0};
	if (how_r[1]->value)
		p = paint_solid(c1);
	else if (how_r[2]->value) {
		int d = dirs[dir_c->value < 0 ? 0 : dir_c->value];
		if (back_had.nstop > 1 && dir_c->value == dir_had && c1 == back_had.stop[0].c && c2 == back_had.stop[back_had.nstop - 1].c)   /* (untouched: it may have more colours, or slant some other way, than can be said here) */
			return back_had;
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
	paint_rect(pp, deck->pool, f, 0, 0, w->w - 2, w->h - 2);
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
	char *d = file_whole(p, &n);
	if (!bwin)
		;
	else if (d && pic_kind(d, n, &kind, &w, &h))
		back_pic = doc_pic(deck->pool, d, n, kind, w, h), b_kind(3);
	else if (p && *p)
		ui_message(_("Deskpad Show"), _("That isn't a picture that can be put in a document. PNG, JPEG, GIF and BMP are."));
	free(d);
}
static void b_browse(Widget *w)
{
	char dir[PATH_MAX];
	(void)w;
	if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
		snprintf(dir, sizeof dir, "/");
	file_browse(bwin, dir, image_exts, "image-x-generic", b_pic);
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
	back_had = s->back;
	c1 = f->nstop ? f->stop[0].c : f->kind == PAINT_SOLID ? f->c : 0xffffff, c2 = f->nstop > 1 ? f->stop[f->nstop - 1].c : deck->design[s->design].color[C_ACCENT1], back_pic = s->back.kind == PAINT_PIC ? s->back.pic : 0;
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
	dir_had = dir_c->value;
	Widget *b = ui_add(bwin, UI_BUTTON, 12 + lw, 95, dw, 23, _("Browse..."));
	b->on_change = b_browse;
	int sw = w - lw - dw - 36;
	see = ui_add(bwin, UI_CUSTOM, w - 12 - sw, 39, sw, (int)(sw * deck->h / deck->w), ""), see->draw = see_draw, see->keep_ltr = 1;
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
	if (!small_open(win, _("Transition"), w, 166))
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
	const uint16_t plain = plain_look(deck, g, 36);   /* (first: it may make one, and move them all) */
	Look l = deck->pool->look[plain];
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
	if (!small_open(win, _("Insert Table"), lw + 78 > 190 ? lw + 78 : 190, 110))
		return;
	ui_add(small, UI_LABEL, 12, 15, lw, 16, lab[0]), a_e = ui_add(small, UI_EDIT, 12 + lw, 12, 54, 21, "3");
	ui_add(small, UI_LABEL, 12, 42, lw, 16, lab[1]), b_e = ui_add(small, UI_EDIT, 12 + lw, 39, 54, 21, "3");
	ok_cancel(small, table_ok);
	small->focus = a_e, a_e->all_selected = 1;
	ui_show(small);
}

/* ---------- a link ---------- */

static Widget *link_r[2], *slide_c;
static int *link_id, on_shapes;          /* (the slides in its list, by their own numbers; shapes are linked, not text) */

static void link_kind(int k)
{
	for (int i = 0; i < 2; i++)
		link_r[i]->value = i == k, ui_damage(link_r[i]);
}
static void link_typed(Widget *w) { (void)w, link_kind(0); }
static void link_chosen(Widget *w) { (void)w, link_kind(1); }

static void linked(Shape *s, const void *arg) { if (!s->table) s->link = *(const uint32_t *)arg; }

static void link_ok(Widget *w)
{
	char to[600] = "", says[400] = "";
	int k = slide_c->value;
	if (link_r[1]->value && k >= 0) {
		k < JUMPS ? setf(to, sizeof to, "%s", jumps[k].to) : setf(to, sizeof to, "#slide-%d", link_id[k - JUMPS]);
		int i = k < JUMPS ? -1 : link_goes(deck, to, 0);
		if (i < 0 || !*slide_title(deck->slide[i], says, sizeof says))
			link_says(to, says, sizeof says);
	} else
		setf(to, sizeof to, "%s", a_e->text);
	ui_close(w->win);
	if (*to && *to != '#' && !strstr(to, "://") && strncmp(to, "mailto:", 7)) {
		char o[640];
		snprintf(o, sizeof o, "%s%s", strchr(to, '@') && !strchr(to, '/') ? "mailto:" : "https://", to);
		setf(to, sizeof to, "%.599s", o);
	}
	uint32_t word = *to ? doc_word(deck->pool, to) : 0;
	if (on_shapes) {
		if (in_text == IN_NONE && nsel)
			change_shapes(linked, &word, *to ? _("Insert Link") : _("Remove Link"));
		return;
	}
	if (in_text != IN_NONE && !marked()) {   /* (nothing chosen: the address itself, typed; or the slide's name) */
		const char *t = *says ? says : to;
		if (!*to)
			return;
		words_type(t, (int)strlen(t));
		anchor = (Pos){caret.p, caret.at - (int)strlen(t)};
	}
	change_look((Change){.what = CH_LINK, .l = {.link = word, .color = *to ? deck->design[slide()->design].color[C_LINK] : deck->design[slide()->design].words}}, *to ? _("Insert Link") : _("Remove Link"));
	if (in_text != IN_NONE)
		words_go(last(), 0);
}

/* the slides there are to go to, after the next, the first and such; to: the one that's chosen */
static void link_slides(Widget *c, const char *to)
{
	int n = deck->n + JUMPS, now_ = 0;
	char (*t)[120] = malloc((size_t)n * sizeof *t), own_[40];
	const char **items = malloc((size_t)n * sizeof *items);
	if (!t || !items || !(link_id = realloc(link_id, (size_t)deck->n * sizeof *link_id)))
		abort();
	for (int i = 0; i < n; i++) {
		if (i >= JUMPS)
			link_to(deck->slide[i - JUMPS], own_, sizeof own_), link_id[i - JUMPS] = deck->slide[i - JUMPS]->id;
		const char *k = i < JUMPS ? jumps[i].to : own_;
		link_says(k, t[i], sizeof t[i]), items[i] = t[i];
		now_ = strcmp(k, to) ? now_ : i;
	}
	ui_set_items(c, items, n), c->value = now_;
	free(t), free(items);
}

void link_box(void)
{
	const char *const lab[] = {_("Address:"), _("Slide:")};
	if (in_text == IN_NONE && nsel == 1 && shape_at(sel[0])->table)
		enter_text(sel[0], 1);
	on_shapes = in_text == IN_NONE;
	if (on_shapes && !nsel)
		return;
	uint32_t k = 0;
	const Para *p = on_shapes ? NULL : &words()->p[caret.p];
	if (on_shapes)
		k = shape_at(sel[0])->link;
	else if (p->n && !marked()) {   /* (the one it's in, whole) */
		int a = caret.at < p->n ? caret.at : p->n - 1, r = 0, from = 0;
		while (p->run[r].end <= a)
			from = p->run[r++].end;
		if ((k = deck->pool->look[p->run[r].look].link))
			anchor = (Pos){caret.p, from}, caret = (Pos){caret.p, p->run[r].end}, refresh();
	} else if (marked())
		k = deck->pool->look[para_look_at(&words()->p[first().p], first().at)].link;
	const char *to = k ? deck->pool->word[k] : "";
	int lw = widest(lab, 2) + 28, here_ = *to == '#' && link_goes(deck, to, deck->at) >= 0;
	if (*to == '#' && !here_)   /* (to a slide that's gone) */
		to = "";
	if (!small_open(win, k ? _("Edit Link") : _("Insert Link"), 380, 111))
		return;
	for (int i = 0; i < 2; i++)
		link_r[i] = ui_add(small, UI_RADIO, 12, 14 + i * 27, lw - 6, 18, lab[i]), link_r[i]->group = 1, link_r[i]->value = i == here_;
	a_e = ui_add(small, UI_EDIT, 12 + lw, 12, 356 - lw, 21, here_ ? "" : to), a_e->on_change = link_typed;
	slide_c = ui_add(small, UI_COMBO, 12 + lw, 39, 356 - lw, 21, ""), link_slides(slide_c, to), slide_c->on_change = link_chosen;
	ok_cancel(small, link_ok);
	small->focus = here_ ? slide_c : a_e;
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

static void page_ok(Widget *w)
{
	double W = num(a_e->text) * unit(), H = num(b_e->text) * unit();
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
	leave_text(), nsel = 0;
	deck_begin(deck, _("Page Setup"));
	deck_fit(deck, W, H);
	deck_end(deck);
	panel_forget(), design_closed();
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
	if (!small_open(win, _("Page Setup"), 24 + lw + cw, 174))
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

static int placed_at, placed_is;         /* (which slide, which of its shapes it was opened for) */

static void place_ok(Widget *w)
{
	double q[5];
	for (int i = 0; i < 5; i++)
		q[i] = num(q_e[i]->text) * (i < 4 ? unit() : 1);
	ui_close(w->win);
	q[2] = q[2] < 0 ? 0 : q[2] > 10000 ? 10000 : q[2], q[3] = q[3] < 0 ? 0 : q[3] > 10000 ? 10000 : q[3];
	if (nsel == 1 && sel[0] == placed_is && deck->at == placed_at)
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
	if (!small_open(win, _("Size and Place"), lw + 120 > 196 ? lw + 120 : 196, 24 + 5 * 27 + 35))
		return;
	for (int i = 0; i < 5; i++) {
		say(t, sizeof t, v[i]);
		ui_add(small, UI_LABEL, 12, 15 + i * 27, lw, 16, lab[i]), q_e[i] = ui_add(small, UI_EDIT, 12 + lw, 12 + i * 27, 60, 21, t);
		if (i < 4)
			ui_add(small, UI_LABEL, 12 + lw + 66, 15 + i * 27, 24, 16, unit_name());
	}
	placed_at = deck->at, placed_is = sel[0];
	ok_cancel(small, place_ok);
	ui_show(small);
}

void design_closed(void)
{
	if (dwin)
		ui_close(dwin);
}

void boxes_closed(void)
{
	if (small)
		ui_close(small);
	design_closed(), chartbox_closed();
	if (bwin)
		ui_close(bwin);
}

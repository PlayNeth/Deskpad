/* Beside the slide being worked on: all of them, small, to go to, choose and put in order; and under it, its notes. */
#include "../../common/i18n.h"
#include "show.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *chosen_slides;
static int nchosen, from_;               /* (where a range begins) */
static int py;                           /* (how far it's scrolled) */
static UiBar bar, nbar;

/* ---------- their pictures, made once for each way a slide has been ---------- */

typedef struct { int serial, at, w, h, design; Surface s; long used; } Thumb;
static Thumb *thumbs;
static int nthumbs;
static long clock_;

void panel_forget(void)
{
	for (int i = 0; i < nthumbs; i++)
		surface_free(&thumbs[i].s);
	free(thumbs);
	thumbs = NULL, nthumbs = 0;
}

static Surface *thumb(Surface *out, int i, int w, int h)
{
	const Slide *o = deck->slide[i];
	int old = 0;
	clock_++;
	for (int k = 0; k < nthumbs; k++) {
		if (thumbs[k].serial == o->serial && thumbs[k].at == i && thumbs[k].w == w && thumbs[k].h == h) {
			thumbs[k].used = clock_;
			return &thumbs[k].s;
		}
		old = thumbs[k].used < thumbs[old].used ? k : old;
	}
	if (nthumbs < 60) {
		if (!(thumbs = realloc(thumbs, (size_t)(nthumbs + 1) * sizeof *thumbs)))
			abort();
		memset(&thumbs[nthumbs], 0, sizeof *thumbs), old = nthumbs++;
	}
	Thumb *t = &thumbs[old];
	surface_ensure(&t->s, w, h);
	t->serial = o->serial, t->at = i, t->w = w, t->h = h, t->used = clock_;
	draw_clip_suspend(&t->s);
	Paper *p = paper_screen(&t->s, 0, 0, w / deck->w);
	fill(t->s.pm, 0, 0, w, h, (RGB){255, 255, 255});
	slide_draw(p, deck, o, i, 0);
	paper_free(p), draw_clip_resume(out);
	return &t->s;
}

/* ---------- which are chosen ---------- */

static void room(void)
{
	if (nchosen != deck->n) {
		if (!(chosen_slides = realloc(chosen_slides, (size_t)deck->n + 1)))
			abort();
		for (int i = nchosen; i < deck->n; i++)
			chosen_slides[i] = 0;
		nchosen = deck->n;
	}
}

void panel_only(int i)
{
	room();
	memset(chosen_slides, 0, (size_t)deck->n);
	if (i >= 0 && i < deck->n)
		chosen_slides[i] = 1;
	from_ = i;
}

int panel_count(void)
{
	int n = 0;
	room();
	for (int i = 0; i < deck->n; i++)
		n += chosen_slides[i] != 0;
	return n;
}

/* ---------- drawn ---------- */

enum { NUM = 26, GAP = 12 };
static int tw(void) { int w = panel->w - NUM - UI_SCROLL_W - 12; return w < 40 ? 40 : w; }
static int th(void) { int h = (int)(tw() * deck->h / deck->w + 0.5); return h < 10 ? 10 : h; }
static int step(void) { return th() + GAP; }

static void scrolled(void) { py = bar.first; }
static void clamp(void)
{
	int all = GAP + deck->n * step();
	bar.first = py, bar.vis = panel->h - 2, bar.total = all > panel->h - 2 ? all : panel->h - 2, bar.line = step() / 2, bar.owner = panel, bar.moved = scrolled;
	ui_bar_clamp(&bar);
	py = bar.first;
}

void panel_show(int i)
{
	clamp();
	int y = i * step();
	if (y < py)
		py = y;
	else if (y + step() + GAP > py + panel->h)
		py = y + step() + GAP - panel->h;
	clamp();
}

static struct { int on, at, y, moved, to; } drag;

void panel_draw(Widget *w, Surface *s)
{
	int W = tw(), H = th();
	char t[16];
	room(), clamp();
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_THIN_IN);
	draw_clip(s, w->x + 1, w->y + 1, w->w - 2, w->h - 2);
	fill(s->pm, w->x + 1, w->y + 1, w->w - 2, w->h - 2, C_WINDOW);
	for (int i = 0; i < deck->n; i++) {
		int x = w->x + NUM, y = w->y + GAP + i * step() - py;
		if (y + H + GAP < w->y || y > w->y + w->h)
			continue;
		const Slide *o = deck->slide[i];
		Surface *p = thumb(s, i, W, H);
		if (chosen_slides[i])
			fill(s->pm, w->x + 2, y - GAP / 2, w->w - UI_SCROLL_W - 4, step(), i == deck->at || win->focus == panel ? C_SELECT : C_SHADOW);
		snprintf(t, sizeof t, "%d", i + 1);
		RGB c = chosen_slides[i] ? C_SELTEXT : C_TEXT;
		font_draw(ui_font(0), s, x - 6 - font_width(ui_font(0), t, -1), y + 12, c, t, -1);
		if (o->hidden) {   /* (its number crossed) */
			int nw = font_width(ui_font(0), t, -1);
			fill(s->pm, x - 8 - nw, y + 8, nw + 4, 1, c);
		}
		fill(s->pm, x - 1, y - 1, W + 2, H + 2, i == deck->at ? C_TEXT : C_SHADOW);
		dcopy(p->pm, s->pm, draw_gc(), 0, 0, W, H, x, y);
		if (o->hidden) {
			XRenderColor pale = {0x8000, 0x8000, 0x8000, 0x8000};
			dfillrender(s->pic, PictOpOver, &pale, x, y, W, H);
		}
		if (o->trans)   /* (a mark that it comes in some way) */
			for (int j = 0; j < 4; j++)
				fill(s->pm, x - 14 + j, y + 20 + j, 1, 7 - 2 * j, c), fill(s->pm, x - 9 + j, y + 20 + j, 1, 7 - 2 * j, c);
	}
	if (drag.on && drag.moved) {
		int y = w->y + GAP / 2 + drag.to * step() - py;
		fill(s->pm, w->x + 6, y - 1, w->w - UI_SCROLL_W - 12, 3, C_TEXT);
	}
	ui_scrollbar(s->pm, w->x + w->w - 1 - UI_SCROLL_W, w->y + 1, w->h - 2, bar.first, bar.vis, bar.total);
	draw_unclip(s);
}

/* ---------- pointed at ---------- */

static int under(int y)
{
	int i = (y - panel->y - GAP / 2 + py) / step();
	return y < panel->y ? 0 : i < 0 ? 0 : i >= deck->n ? -1 : i;
}

static void go(int i, unsigned st)
{
	if (st & ShiftMask) {
		int a = from_ < i ? from_ : i, b = from_ < i ? i : from_, f = from_;
		slide_go(i);
		for (int k = a < 0 ? 0 : a; k <= b; k++)
			chosen_slides[k] = 1;
		from_ = f;
	} else if (st & ControlMask) {
		char *was = malloc((size_t)deck->n);
		if (!was)
			abort();
		memcpy(was, chosen_slides, (size_t)deck->n);
		slide_go(i);
		memcpy(chosen_slides, was, (size_t)deck->n), free(was);
		chosen_slides[i] ^= 1;
		if (!panel_count())
			chosen_slides[i] = 1;
	} else
		slide_go(i);
	win->focus = panel;
	refresh();
}

int panel_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		py += (e->xbutton.button == Button4 ? -1 : 1) * step(), clamp(), ui_damage(w);
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1 && e->xbutton.x >= w->x + w->w - 1 - UI_SCROLL_W) {
		drag.on = 2, ui_bar_press(&bar, e->xbutton.y - w->y - 1, w->h - 2);
		return 1;
	}
	if (drag.on == 2) {
		if (e->type == MotionNotify)
			ui_bar_motion(&bar, e->xmotion.y - w->y - 1);
		else if (e->type == ButtonRelease)
			ui_bar_release(&bar), drag.on = 0;
		return 1;
	}
	if (e->type == ButtonPress && (e->xbutton.button == Button1 || e->xbutton.button == Button3)) {
		int i = under(e->xbutton.y);
		win->focus = w;
		if (i < 0) {
			ui_damage(w);
			i = deck->n - 1;
			if (e->xbutton.button == Button1)
				return 1;
		}
		if (e->xbutton.button == Button3) {
			if (!chosen_slides[i])
				go(i, 0);
			win->focus = w;
			slide_menu(e->xbutton.x_root, e->xbutton.y_root);
			return 1;
		}
		int several = panel_count() > 1 && chosen_slides[i] && !(e->xbutton.state & (ShiftMask | ControlMask));
		if (!several)
			go(i, e->xbutton.state);
		drag.on = 1, drag.at = i, drag.y = e->xbutton.y, drag.moved = 0;
		return 1;
	}
	if (e->type == MotionNotify && drag.on == 1) {
		if (!drag.moved && abs(e->xmotion.y - drag.y) < 6)
			return 1;
		drag.moved = 1;
		if (e->xmotion.y < w->y + 10)
			py -= 12;
		else if (e->xmotion.y > w->y + w->h - 10)
			py += 12;
		clamp();
		int to = (e->xmotion.y - w->y - GAP / 2 + py + step() / 2) / step();
		drag.to = to < 0 ? 0 : to > deck->n ? deck->n : to;
		ui_damage(w);
		return 1;
	}
	if (e->type == ButtonRelease && drag.on == 1) {
		drag.on = 0;
		if (drag.moved)
			slides_move(drag.to);
		else if (panel_count() > 1 && !(e->xbutton.state & (ShiftMask | ControlMask)))
			go(drag.at, 0);
		win->focus = w;
		refresh();
		return 1;
	}
	return 0;
}

int panel_key(Widget *w, KeySym k, const char *s, int n, unsigned st)
{
	(void)w, (void)s, (void)n;
	int ctrl = (st & ControlMask) != 0, i;
	if (st & Mod1Mask)
		return 0;
	room();
	switch (k) {
	case XK_Up: case XK_KP_Up: case XK_Prior: case XK_KP_Prior: case XK_Left: case XK_KP_Left:
		if (ctrl) {
			for (i = 0; i < deck->n - 1 && !chosen_slides[i]; i++)
				;
			if (i > 0)
				slides_move(i - 1);
		} else if (deck->at > 0)
			go(deck->at - 1, st & ShiftMask);
		win->focus = panel;
		return 1;
	case XK_Down: case XK_KP_Down: case XK_Next: case XK_KP_Next: case XK_Right: case XK_KP_Right:
		if (ctrl) {
			for (i = deck->n - 1; i > 0 && !chosen_slides[i]; i--)
				;
			if (i < deck->n - 1)
				slides_move(i + 2);
		} else if (deck->at < deck->n - 1)
			go(deck->at + 1, st & ShiftMask);
		win->focus = panel;
		return 1;
	case XK_Home: case XK_KP_Home: go(0, st & ShiftMask); return 1;
	case XK_End: case XK_KP_End: go(deck->n - 1, st & ShiftMask); return 1;
	case XK_Delete: case XK_KP_Delete: case XK_BackSpace: slides_delete(), win->focus = panel; return 1;
	case XK_Return: case XK_KP_Enter:
		if (!ctrl)
			slides_new(-1), win->focus = panel;
		return !ctrl;
	default: return 0;
	}
}

/* ---------- the notes ---------- */

static int ny;
static void notes_scrolled(void) { ny = nbar.first; }

void notes_draw(Widget *w, Surface *s)
{
	static TextLay t;
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_THIN_IN);
	fill(s->pm, w->x + 1, w->y + 1, w->w - 2, w->h - 2, C_WINDOW);
	int was = in_text;
	in_text = IN_NOTES, words_lay(&t), in_text = was;
	const Text *x = &slide()->notes;
	double k = 96.0 / 72;
	int all = (int)((t.h + 8) * k);
	static struct { const Slide *of; Pos at; int all, h, in; } seen;
	const Slide *of = slide();
	if (was == IN_NOTES && (!seen.in || seen.of != of || pos_cmp(seen.at, caret) || seen.all != all || seen.h != w->h)) {   /* (the caret in sight, when it's what moved) */
		double cx, cy, ch, asc;
		if (words_place(caret, at_end, &cx, &cy, &ch, &asc)) {
			int top = (int)(cy * k), bot = (int)((cy + ch) * k) + 6;
			ny = top < ny ? top : bot > ny + w->h - 4 ? bot - w->h + 4 : ny;
		}
	}
	seen.of = of, seen.at = caret, seen.all = all, seen.h = w->h, seen.in = was == IN_NOTES;
	nbar.first = ny, nbar.vis = w->h - 2, nbar.total = all > w->h - 2 ? all : w->h - 2, nbar.line = 18, nbar.owner = w, nbar.moved = notes_scrolled;
	ui_bar_clamp(&nbar), ny = nbar.first;
	draw_clip(s, w->x + 1, w->y + 1, w->w - 2, w->h - 2);
	if (was != IN_NOTES && x->n == 1 && !x->p[0].n)
		font_draw(ui_font(0), s, w->x + 8, w->y + 17, C_GRAYTEXT, _("Click to add notes"), -1);
	else {
		Paper *p = paper_screen(s, w->x + t.x * k, w->y + t.y * k - ny, k);
		for (int i = 0; i < t.n; i++)
			lay_line_draw(p, deck->pool, &x->p[t.l[i].p], x->p[t.l[i].p].laid, t.l[i].line, t.l[i].x, t.l[i].y, deck->at, 0);
		if (was == IN_NOTES)
			words_over(p, &t, x, ui_caret_shown(notes)), ui_caret_is(notes, w->x, w->y, w->w, w->h);
		paper_free(p);
	}
	ui_scrollbar(s->pm, w->x + w->w - 1 - UI_SCROLL_W, w->y + 1, w->h - 2, nbar.first, nbar.vis, nbar.total);
	draw_unclip(s);
}

int notes_event(Widget *w, XEvent *e)
{
	static int held, clicks, lx, ly;
	static Time last_t;
	static Pos a, b;
	double k = 96.0 / 72;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		ny += e->xbutton.button == Button4 ? -36 : 36, ny = ny < 0 ? 0 : ny, ui_damage(w);
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1 && e->xbutton.x >= w->x + w->w - 1 - UI_SCROLL_W) {
		held = 2, ui_bar_press(&nbar, e->xbutton.y - w->y - 1, w->h - 2);
		return 1;
	}
	if (held == 2) {
		if (e->type == MotionNotify)
			ui_bar_motion(&nbar, e->xmotion.y - w->y - 1);
		else if (e->type == ButtonRelease)
			ui_bar_release(&nbar), held = 0;
		return 1;
	}
	held = in_text == IN_NOTES ? held : 0;   /* (another slide came while it was held) */
	if (e->type != ButtonPress && !(e->type == MotionNotify && held) && !(e->type == ButtonRelease && held))
		return 0;
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y, end;
	if (e->type == ButtonRelease) {
		held = 0;
		return 1;
	}
	if (e->type == ButtonPress && in_text != IN_NOTES)
		leave_text(), nsel = 0, in_text = IN_NOTES, caret = anchor = (Pos){0, 0};
	win->focus = w;
	Pos p = words_at((x - w->x) / k - 6, (y - w->y + ny) / k - 3, &end);
	if (e->type == ButtonPress) {
		if (e->xbutton.button == Button3) {
			if (!marked() || pos_cmp(p, first()) < 0 || pos_cmp(p, last()) > 0)
				words_go(p, 0);
			context_menu(e->xbutton.x_root, e->xbutton.y_root);
			return 1;
		}
		clicks = e->xbutton.time - last_t < 400 && abs(x - lx) < 4 && abs(y - ly) < 4 ? clicks % 3 + 1 : 1;
		last_t = e->xbutton.time, lx = x, ly = y, held = 1, pen_set(0xffff);
		if (clicks > 1)
			words_choose(p, clicks == 3), a = first(), b = last();
		else {
			caret = p, at_end = end;
			if (!(e->xbutton.state & ShiftMask))
				anchor = p;
		}
		ui_caret_restart();
	} else if (clicks > 1) {
		words_choose(p, clicks == 3);
		Pos f = first(), l = last();
		anchor = pos_cmp(f, a) < 0 ? b : a, caret = pos_cmp(f, a) < 0 ? f : l;
	} else
		caret = p, at_end = end;
	refresh();
	return 1;
}

/* A page of words in a sunken box, with links in it (Add/Remove Programs' Information and Transaction): put together a piece
 * at a time, each from a stop of its own or going on from the one before, wrapped to the box and scrolled. */
#include "programs.h"

#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAD 10
#define LEAD 3   /* (between two lines) */

typedef struct {
	int x, style, link, newline;   /* (x -1: it goes on; newline: that much, and no words) */
	char *text, *arg, *icon;
} Piece;

typedef struct { int x, y, w, piece, from, len; } Run;   /* (a piece's words on one line) */

struct Doc {
	Widget *wd;
	void (*click)(int link, const char *arg);
	Piece *p;
	Run *r;
	int np, cap, nr, rcap, laid_w, h, on_bar, hover;
	UiBar bar;
};

static BFont *title;
static Cursor hand;

static BFont *font_of(int style)
{
	if (style == DOC_TITLE)
		return title;
	return ui_font(style == DOC_BOLD || style == DOC_IN || style == DOC_OUT);
}

static int line_h(void) { return font_height(ui_font(0)) + LEAD; }

static void run_add(Doc *d, int x, int y, int w, int piece, int from, int len)
{
	if (d->nr == d->rcap) {
		int c = d->rcap ? d->rcap * 2 : 64;
		Run *t = realloc(d->r, (size_t)c * sizeof *t);
		if (!t)
			return;
		d->r = t, d->rcap = c;
	}
	d->r[d->nr++] = (Run){x, y, w, piece, from, len};
}

/* where each piece's words go in a box w wide */
static void lay_out(Doc *d, int w)
{
	if (d->laid_w == w)
		return;
	d->laid_w = w, d->nr = 0;
	int x = 0, y = 0, stop = 0, tall = line_h();
	for (int i = 0; i < d->np; i++) {
		const Piece *p = &d->p[i];
		if (!p->text) {
			y += tall + p->newline, x = stop = 0, tall = line_h();
			continue;
		}
		BFont *f = font_of(p->style);
		if (p->x >= 0) {
			if (p->x < x)   /* (what came before runs past its stop: under it) */
				y += tall, tall = line_h();
			x = stop = p->x;
		}
		if (font_height(f) + LEAD > tall)
			tall = font_height(f) + LEAD;
		if (p->icon)
			run_add(d, x, y, 16, i, -1, 0), x += 21;
		int len = (int)strlen(p->text), at = 0;
		while (at < len) {
			int room = w - x, take = len - at;
			if (font_width(f, p->text + at, take) > room)
				take = room > 0 ? font_line(f, p->text + at, take, room) : 0;
			if (x > stop && at + take < len && (!take || p->text[at + take] != ' ')) {   /* (half a word: on the next line, whole) */
				y += tall, tall = line_h(), x = stop;
				continue;
			}
			if (take <= 0)
				break;
			int tw = font_width(f, p->text + at, take);
			run_add(d, x, y, tw, i, at, take);
			at += take, x += tw;
			if (at < len) {
				y += tall, tall = line_h(), x = stop;
				at += (int)strspn(p->text + at, " ");
			}
		}
	}
	d->h = y + tall;
}

static int measure(Doc *d)   /* (1: with a scroll bar) */
{
	Widget *wd = d->wd;
	int vis = wd->h - 4 - 2 * 6, w = wd->w - 4 - 2 * PAD;
	lay_out(d, w);
	int scrolls = d->h > vis;
	if (scrolls)
		lay_out(d, w - UI_SCROLL_W);
	d->bar.owner = wd, d->bar.vis = vis, d->bar.total = d->h > vis ? d->h : vis, d->bar.line = line_h();
	ui_bar_clamp(&d->bar);
	return scrolls;
}

static void draw(Widget *wd, Surface *s)
{
	Doc *d = wd->data;
	int scrolls = measure(d);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	draw_clip(s, wd->x + 2, wd->y + 2, wd->w - 4, wd->h - 4);
	for (int i = 0; i < d->nr; i++) {
		const Run *r = &d->r[i];
		const Piece *p = &d->p[r->piece];
		int x = wd->x + 2 + PAD + r->x, y = wd->y + 8 + r->y - d->bar.first;
		if (y > wd->y + wd->h || y + 30 < wd->y)
			continue;
		if (r->from < 0) {
			rows_icon(s, p->icon, x, y - 1, 16);
			continue;
		}
		BFont *f = font_of(p->style);
		RGB c = p->link ? programs_link() : p->style == DOC_DIM ? C_GRAYTEXT : p->style == DOC_IN ? programs_in() :
		        p->style == DOC_OUT ? programs_out() : C_TEXT;
		font_draw(f, s, x, y + font_ascent(f), c, p->text + r->from, r->len);
		if (p->link)
			line(s->pm, x, y + font_ascent(f) + 1, x + r->w - 1, y + font_ascent(f) + 1, c);
	}
	draw_unclip(s);
	if (scrolls)
		ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, wd->y + 2, wd->h - 4, d->bar.first, d->bar.vis, d->bar.total);
}

static int link_at(Doc *d, int x, int y)   /* (its piece, -1: none there) */
{
	x -= d->wd->x + 2 + PAD, y -= d->wd->y + 8 - d->bar.first;
	for (int i = 0; i < d->nr; i++) {
		const Run *r = &d->r[i];
		if (r->from >= 0 && d->p[r->piece].link && x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + line_h())
			return r->piece;
	}
	return -1;
}

static int event(Widget *wd, XEvent *e)
{
	Doc *d = wd->data;
	int scrolls = measure(d);
	switch (e->type) {
	case MotionNotify:
		if (d->on_bar)
			ui_bar_motion(&d->bar, e->xmotion.y - wd->y - 2);
		int over = !d->on_bar && link_at(d, e->xmotion.x, e->xmotion.y) >= 0;
		if (over != d->hover) {
			if (!hand)
				hand = XCreateFontCursor(ui_display(), XC_hand2);
			d->hover = over;
			if (over)
				XDefineCursor(ui_display(), wd->win->xwin, hand);
			else
				XUndefineCursor(ui_display(), wd->win->xwin);
		}
		return 1;
	case LeaveNotify:
		if (d->hover)
			XUndefineCursor(ui_display(), wd->win->xwin);
		d->hover = 0;
		return 1;
	case ButtonRelease:
		if (d->on_bar)
			ui_bar_release(&d->bar);
		d->on_bar = 0;
		return 1;
	case ButtonPress:
		if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {
			d->bar.first += (e->xbutton.button == Button4 ? -3 : 3) * line_h();
			ui_bar_clamp(&d->bar);
			ui_damage(wd);
		} else if (e->xbutton.button == Button1 && scrolls && e->xbutton.x >= wd->x + wd->w - 2 - UI_SCROLL_W) {
			d->on_bar = 1;
			ui_bar_press(&d->bar, e->xbutton.y - wd->y - 2, wd->h - 4);
		} else if (e->xbutton.button == Button1) {
			int i = link_at(d, e->xbutton.x, e->xbutton.y);
			if (i >= 0) {
				char arg[600];   /* (what it does may make the page anew) */
				snprintf(arg, sizeof arg, "%s", d->p[i].arg ? d->p[i].arg : "");
				d->click(d->p[i].link, arg);
			}
		}
		return 1;
	}
	return 0;
}

static int on_text(Widget *wd, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n, (void)state;
	Doc *d = wd->data;
	int by = sym == XK_Up ? -line_h() : sym == XK_Down ? line_h() : sym == XK_Page_Up ? -d->bar.vis : sym == XK_Page_Down ? d->bar.vis :
	         sym == XK_Home ? -d->h : sym == XK_End ? d->h : 0;
	if (!by)
		return 0;
	d->bar.first += by;
	ui_bar_clamp(&d->bar);
	ui_damage(wd);
	return 1;
}

Doc *doc_add(UiWindow *uw, void (*click)(int link, const char *arg))
{
	Doc *d = calloc(1, sizeof *d);
	if (!d)
		return NULL;
	if (!title)
		title = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=15:bold");
	if (!title)
		title = ui_font(1);
	d->laid_w = -1, d->click = click;
	d->wd = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	d->wd->data = d;
	d->wd->draw = draw;
	d->wd->event = event;
	d->wd->on_text = on_text;
	return d;
}

Widget *doc_widget(Doc *d) { return d->wd; }

void doc_clear(Doc *d, int top)
{
	for (int i = 0; i < d->np; i++)
		free(d->p[i].text), free(d->p[i].arg), free(d->p[i].icon);
	d->np = 0, d->laid_w = -1;
	if (top)
		d->bar.first = 0;
}

void doc_done(Doc *d) { ui_damage(d->wd); }

static Piece *piece(Doc *d)
{
	if (d->np == d->cap) {
		int c = d->cap ? d->cap * 2 : 64;
		Piece *t = realloc(d->p, (size_t)c * sizeof *t);
		if (!t)
			return NULL;
		d->p = t, d->cap = c;
	}
	d->laid_w = -1;
	d->p[d->np] = (Piece){.x = -1};
	return &d->p[d->np++];
}

void doc_put(Doc *d, int x, int style, const char *text, int link, const char *arg)
{
	Piece *p = piece(d);
	if (!p)
		return;
	p->x = x, p->style = style, p->link = link;
	p->text = strdup(text), p->arg = arg ? strdup(arg) : NULL;
	if (!p->text)
		d->np--;
}

void doc_put_icon(Doc *d, int x, const char *icon, const char *text)
{
	int n = d->np;
	doc_put(d, x, DOC_PLAIN, text, 0, NULL);
	if (d->np > n)
		d->p[n].icon = strdup(icon && *icon ? icon : "package-x-generic");
}

void doc_newline(Doc *d, int more)
{
	Piece *p = piece(d);
	if (p)
		p->newline = more;
}

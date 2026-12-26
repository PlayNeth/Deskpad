/* Developer mode's output panes (Compiler and Run): the lines a program prints, kept, shown, chosen and copied. */
#define _GNU_SOURCE
#include "dev_internal.h"
#include "i18n.h"
#include "util.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_OUT 20000           /* (lines an output pane keeps: the oldest go) */

/* ---------- output panes ---------- */

void out_clear(Out *o)
{
	for (int i = 0; i < o->n; i++)
		free(o->l[i].s);
	o->n = 0, o->sel = -1, o->open = 0, o->cr = 0, o->esc = 0;
	o->bar.first = 0;
	if (o->w)
		ui_damage(o->w);
}

int out_vis(Out *o)
{
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	int v = (o->w->h - 4) / font_height(f);
	return v > 1 ? v : 1;
}

static int out_at_end(Out *o) { return o->bar.first + out_vis(o) >= o->n - 1; }

static void out_scroll_end(Out *o)
{
	o->bar.first = o->n - out_vis(o);
	if (o->bar.first < 0)
		o->bar.first = 0;
}

static OLine *out_new_line(Out *o, int kind)
{
	if (o->n >= MAX_OUT) {   /* (the oldest thousand go) */
		for (int i = 0; i < 1000; i++)
			free(o->l[i].s);
		memmove(o->l, o->l + 1000, sizeof *o->l * (size_t)(o->n - 1000));
		o->n -= 1000;
		o->sel = o->sel >= 1000 ? o->sel - 1000 : -1;
		o->bar.first = imax(o->bar.first - 1000, 0);   /* (what's being read stays where it is) */
	}
	if (o->n == o->cap) {
		int c = o->cap ? o->cap * 2 : 256;
		OLine *l = realloc(o->l, sizeof *l * (size_t)c);
		if (!l)
			return NULL;
		o->l = l, o->cap = c;
	}
	OLine *l = &o->l[o->n++];
	l->s = strdup("");
	l->kind = (unsigned char)kind;
	l->diag = -1;
	return l->s ? l : (o->n--, NULL);
}

void out_put(Out *o, const char *s, int kind)
{
	int follow = out_at_end(o);
	OLine *l = out_new_line(o, kind);
	if (l) {
		free(l->s);
		l->s = strdup(s);
		if (!l->s)
			o->n--;
	}
	o->open = 0;
	if (follow)
		out_scroll_end(o);
	ui_damage(o->w);
}

/* what a program printed: into lines (its colour codes left out, a lone \r starting its line again); each line
   that ends looked at for a place in a file */
void out_feed(Dev *dv, int pane, const char *s, size_t n)
{
	Out *o = &dv->out[pane];
	int follow = out_at_end(o);
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (o->esc && c != '\n') {   /* (ESC [ ... a letter; ESC ] ... BEL, or ESC \: colours, titles) */
			char in = o->esc;
			if (in == '[')
				o->esc = c >= 0x40 && c <= 0x7e ? 0 : in;
			else if (in == ']')
				o->esc = c == 7 ? 0 : c == 0x1b ? 0x1b : in;
			else
				o->esc = c == '[' || c == ']' ? (char)c : 0;
			if (in != 0x1b || o->esc || c == '\\')
				continue;
		}
		o->esc = 0;
		if (c == 0x1b) {
			o->esc = 0x1b;
			continue;
		}
		if (c == '\r') {
			if (i + 1 < n && s[i + 1] == '\n')
				continue;
			o->cr = 1;
			continue;
		}
		if (c == '\n') {
			if (!o->open)
				out_new_line(o, OL_PLAIN);
			o->open = 0, o->cr = 0;
			if (o->n)
				parse_line(dv, pane, o->n - 1);
			continue;
		}
		if ((c < 0x20 && c != '\t') || c == 0x7f)
			continue;
		size_t run = i + 1;   /* (the ordinary characters from here on: added in one go) */
		while (run < n && ((unsigned char)s[run] >= 0x20 || s[run] == '\t') && s[run] != 0x7f)
			run++;
		if (!o->open) {
			if (!out_new_line(o, OL_PLAIN)) {
				i = run - 1;
				continue;
			}
			o->open = 1;
		}
		OLine *l = &o->l[o->n - 1];
		size_t len = o->cr ? 0 : strlen(l->s), add = run - i;
		o->cr = 0;
		if (len + add > 4000)   /* (a line longer than this: the rest dropped) */
			add = len < 4000 ? 4000 - len : 0;
		char *ns = add ? realloc(l->s, len + add + 1) : NULL;
		if (ns) {
			memcpy(ns + len, s + i, add);
			ns[len + add] = 0;
			l->s = ns;
		} else if (!len)
			l->s[0] = 0;
		i = run - 1;
	}
	if (follow)
		out_scroll_end(o);
	ui_damage(o->w);
}

static RGB ol_colour(int kind)
{
	switch (kind) {
	case OL_CMD: return (RGB){96, 96, 96};
	case OL_ERROR: return (RGB){160, 0, 0};
	case OL_WARNING: return (RGB){128, 88, 0};
	case OL_GOOD: return (RGB){0, 128, 0};
	case OL_BAD: return (RGB){192, 0, 0};
	case OL_INPUT: return (RGB){0, 0, 160};
	default: return C_TEXT;
	}
}

static void draw_out(Widget *w, Surface *s)
{
	Out *o = w->data;
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	int lh = font_height(f), vis = out_vis(o);
	o->bar.owner = w, o->bar.vis = vis, o->bar.total = o->n, o->bar.line = 1;
	ui_bar_clamp(&o->bar);
	int iw = w->w - 4 - UI_SCROLL_W, focused = w->win->focus == w;
	draw_clip(s, w->x + 2, w->y + 2, iw, w->h - 4);
	for (int r = 0; r <= vis; r++) {
		int i = o->bar.first + r;
		if (i >= o->n)
			break;
		int y = w->y + 2 + r * lh;
		RGB c = ol_colour(o->l[i].kind);
		if (i == o->sel) {
			fill(pm, w->x + 2, y, iw, lh, focused ? C_SELECT : C_FACE);
			if (focused)
				c = C_SELTEXT;
		}
		/* (tabs as spaces to the next of every 8) */
		char buf[4200];
		size_t k = 0;
		for (const char *p = o->l[i].s; *p && k + 9 < sizeof buf; p++)
			if (*p == '\t')
				do
					buf[k++] = ' ';
				while (k % 8);
			else
				buf[k++] = *p;
		font_draw(f, s, w->x + 5, y + font_ascent(f), c, buf, (int)k);
	}
	draw_unclip(s);
	ui_scrollbar(pm, w->x + w->w - 2 - UI_SCROLL_W, w->y + 2, w->h - 4, o->bar.first, vis, o->n);
}

static void out_copy(Out *o, int all)
{
	size_t len = 1;
	for (int i = all ? 0 : o->sel; i >= 0 && i < o->n && (all || i == o->sel); i++)
		len += strlen(o->l[i].s) + 1;
	char *t = malloc(len), *p = t;
	if (!t)
		return;
	*t = 0;
	for (int i = all ? 0 : o->sel; i >= 0 && i < o->n && (all || i == o->sel); i++)
		p += sprintf(p, "%s%s", o->l[i].s, all && i + 1 < o->n ? "\n" : "");
	ui_clip_copy_text(t);
	free(t);
}

Out *menu_out;

static void out_menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (!menu_out)
		return;
	if (id == 1)
		out_copy(menu_out, 0);
	else if (id == 2)
		out_copy(menu_out, 1);
	else if (id == 3)
		out_clear(menu_out);
}

static int out_event(Widget *w, XEvent *e)
{
	Out *o = w->data;
	Dev *dv = dev_of(w->win);
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (b->button == Button4 || b->button == Button5) {
			o->bar.first += b->button == Button4 ? -3 : 3;
			ui_bar_clamp(&o->bar);
			ui_damage(w);
			return 1;
		}
		if (b->button == Button1 && b->x >= w->x + w->w - 2 - UI_SCROLL_W) {
			ui_bar_press(&o->bar, b->y - w->y - 2, w->h - 4);
			return 1;
		}
		int i = o->bar.first + (b->y - w->y - 2) / font_height(f);
		if (i >= o->n)
			i = -1;
		if (b->button == Button3) {
			if (i >= 0)
				o->sel = i;
			ui_damage(w);
			menu_out = o;
			UiMenuItem m[] = {
			    {.label = _("Copy"), .id = 1, .disabled = o->sel < 0},
			    {.label = _("Copy All"), .id = 2, .disabled = !o->n},
			    {.separator = 1},
			    {.label = _("Clear"), .id = 3, .disabled = !o->n || (dv && dv->pid > 0)},
			};
			ui_menu(w->win, m, 4, b->x_root, b->y_root, out_menu_chosen);
			return 1;
		}
		if (b->button != Button1)
			return 1;
		int dbl = i >= 0 && i == o->sel && b->time - o->last_click < 500;
		o->last_click = b->time;
		o->sel = i;
		ui_damage(w);
		if (dbl && dv && o->l[i].diag >= 0)
			goto_diag(dv, o->l[i].diag);
		return 1;
	}
	if (e->type == MotionNotify && o->bar.held) {
		ui_bar_motion(&o->bar, e->xmotion.y - w->y - 2);
		return 1;
	}
	if (e->type == ButtonRelease && o->bar.held) {
		ui_bar_release(&o->bar);
		return 1;
	}
	return 1;
}

static int out_key(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n;
	Out *o = w->data;
	Dev *dv = dev_of(w->win);
	if ((state & ControlMask) && (sym == XK_c || sym == XK_C)) {
		out_copy(o, 0);
		return 1;
	}
	if ((state & ControlMask) && (sym == XK_a || sym == XK_A)) {
		out_copy(o, 1);
		return 1;
	}
	if (sym == XK_Up || sym == XK_Down || sym == XK_Home || sym == XK_End || sym == XK_Prior || sym == XK_Next) {
		int v = out_vis(o);
		o->sel = sym == XK_Home ? 0 : sym == XK_End ? o->n - 1 : o->sel + (sym == XK_Up ? -1 : sym == XK_Down ? 1 : sym == XK_Prior ? -v : v);
		if (o->sel >= o->n)
			o->sel = o->n - 1;
		if (o->sel < 0)
			o->sel = o->n ? 0 : -1;
		if (o->sel >= 0 && o->sel < o->bar.first)
			o->bar.first = o->sel;
		else if (o->sel >= o->bar.first + v)
			o->bar.first = o->sel - v + 1;
		ui_damage(w);
		return 1;
	}
	if ((sym == XK_Return || sym == XK_KP_Enter) && dv && o->sel >= 0 && o->l[o->sel].diag >= 0) {
		goto_diag(dv, o->l[o->sel].diag);
		return 1;
	}
	return 0;
}

void out_init(Dev *dv, Out *o, Widget *tabs, int page)
{
	o->w = ui_add(dv->uw, UI_CUSTOM, 0, 0, 10, 10, "");
	o->w->data = o;
	o->w->draw = draw_out;
	o->w->event = out_event;
	o->w->on_text = out_key;
	o->w->keep_ltr = 1;   /* (a compiler's or a program's output, as a terminal shows it) */
	o->sel = -1;
	o->bar.owner = o->w;
	ui_on_page(o->w, tabs, page);
}

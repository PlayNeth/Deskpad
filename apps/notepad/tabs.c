/* The tab strip above Notepad's text (each document's tab, its close button, + for a new one), and the status bar. */
#define _GNU_SOURCE
#include "win_internal.h"
#include "i18n.h"

#include <stdio.h>

/* ---------- the tab strip ---------- */

static int ntabs(Win *w)
{
	int n = 0;
	for (Doc *d = w->docs; d; d = d->next)
		n++;
	return n;
}

static int tab_w(Win *w)
{
	int n = ntabs(w), room = w->tabs->w - 34;
	int tw = n ? room / n : 160;
	return tw > 180 ? 180 : tw < 60 ? 60 : tw;
}

/* which tab is at x (-1: none; -2: the + button); *on_x: on its close button */
static int tab_at(Win *w, int x, int y, int *on_x)
{
	int tw = tab_w(w), i = 0, x0 = w->tabs->x + 4;
	*on_x = 0;
	for (Doc *d = w->docs; d; d = d->next, i++) {
		if (x >= x0 && x < x0 + tw) {
			*on_x = x >= x0 + tw - 20 && x < x0 + tw - 4 && y >= w->tabs->y + 7 && y < w->tabs->y + 23;
			return i;
		}
		x0 += tw;
	}
	if (x >= x0 + 4 && x < x0 + 28)
		return -2;
	return -1;
}

static Doc *doc_at(Win *w, int i)
{
	Doc *d = w->docs;
	while (d && i--)
		d = d->next;
	return d;
}

void draw_tabs(Widget *wd, Surface *s)
{
	Win *w = wd->data;
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	line(pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w, wd->y + wd->h - 1, C_HILIGHT);
	int tw = tab_w(w), i = 0, x0 = wd->x + 4;
	BFont *f = ui_font(0);
	draw_clip(s, wd->x, wd->y, wd->w, wd->h);
	for (Doc *d = w->docs; d; d = d->next, i++) {
		int on = d == w->cur, y = wd->y + (on ? 2 : 4), h = wd->h - (on ? 2 : 4);
		/* (a tab: raised edges, open at the bottom when it's the one shown) */
		fill(pm, x0, y, tw - 1, h, on ? C_FACE : (RGB){200, 196, 188});
		line(pm, x0, y + 1, x0, y + h - 1, C_HILIGHT);
		line(pm, x0 + 1, y, x0 + tw - 3, y, C_HILIGHT);
		line(pm, x0 + tw - 2, y + 1, x0 + tw - 2, y + h - 1, C_SHADOW);
		line(pm, x0 + tw - 1, y + 2, x0 + tw - 1, y + h - 1, C_DKSHADOW);
		if (on)
			line(pm, x0 + 1, wd->y + wd->h - 1, x0 + tw - 3, wd->y + wd->h - 1, C_FACE);
		char name[300], label[320];
		doc_name(d, name, sizeof name);
		snprintf(label, sizeof label, "%s%s", text_modified(d->text) ? "\xe2\x80\xa2 " : "", name);
		font_draw_fit(on ? ui_font(1) : f, s, x0 + 8, y + (h - font_height(f)) / 2 + font_ascent(f), tw - 32, C_TEXT, label);
		/* its close button: an x, raised under the pointer */
		int bx = x0 + tw - 20, by = wd->y + 7 + (on ? 0 : 1);
		if (w->tab_hover == i && w->tab_x_hover)
			bevel(pm, bx, by, 16, 16, w->tab_pressed == i ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
		for (int k = 0; k < 7; k++) {
			fill(pm, bx + 4 + k, by + 4 + k, 2, 1, C_TEXT);
			fill(pm, bx + 10 - k, by + 4 + k, 2, 1, C_TEXT);
		}
		x0 += tw;
	}
	/* + : a new tab */
	int px = x0 + 4, py = wd->y + 5;
	if (w->tab_hover == -2)
		bevel(pm, px, py, 22, 18, w->tab_pressed == -2 ? BEVEL_THIN_IN : BEVEL_THIN_OUT);
	fill(pm, px + 6, py + 8, 10, 2, C_TEXT);
	fill(pm, px + 10, py + 4, 2, 10, C_TEXT);
	draw_unclip(s);
}

int tabs_event(Widget *wd, XEvent *e)
{
	Win *w = wd->data;
	int on_x = 0;
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		int i = e->type == LeaveNotify ? -1 : tab_at(w, e->xmotion.x, e->xmotion.y, &on_x);
		if (i != w->tab_hover || on_x != w->tab_x_hover) {
			w->tab_hover = i, w->tab_x_hover = on_x;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonPress) {
		int i = tab_at(w, e->xbutton.x, e->xbutton.y, &on_x);
		if (e->xbutton.button == Button2 && i >= 0)   /* (a middle-click closes it) */
			tab_close(w, doc_at(w, i));
		else if (e->xbutton.button == Button1) {
			w->tab_pressed = i == -2 || on_x ? i : -3;
			if (i >= 0 && !on_x)
				doc_show(w, doc_at(w, i));
		} else if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {   /* (the wheel: through them) */
			Doc *d = w->docs, *prev = NULL;
			for (; d && d != w->cur; d = d->next)
				prev = d;
			if (e->xbutton.button == Button4 && prev)
				doc_show(w, prev);
			else if (e->xbutton.button == Button5 && w->cur && w->cur->next)
				doc_show(w, w->cur->next);
		}
		ui_damage(wd);
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		int i = tab_at(w, e->xbutton.x, e->xbutton.y, &on_x), p = w->tab_pressed;
		w->tab_pressed = -3;
		if (p == -2 && i == -2) {
			Doc *d = doc_untitled(w);
			if (d)
				doc_show(w, d);
		} else if (p >= 0 && i == p && on_x)
			tab_close(w, doc_at(w, i));
		ui_damage(wd);
		return 1;
	}
	return 1;
}

/* ---------- the status bar ---------- */

/* the characters in all of a document: counted again only when its text has changed */
const Doc *count_of;
static unsigned count_ver;
static long count_n;

static long count_chars(const Doc *d)
{
	if (count_of != d || count_ver != text_version(d->text)) {
		count_n = (long)text_count(d->text, 0, text_len(d->text));
		count_of = d, count_ver = text_version(d->text);
	}
	return count_n;
}

void draw_status(Widget *wd, Surface *s)
{
	Win *w = wd->data;
	Doc *d = w->cur;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	if (!d)
		return;
	char ln[64], lc[48], ch[64], zm[16];
	int nlines = text_lines(d->text);
	snprintf(ln, sizeof ln, _("Ln %d, Col %d"), text_line_of(d->text, d->caret) + 1, view_column(w->view));
	snprintf(lc, sizeof lc, P_("%d line", "%d lines", nlines), nlines);
	size_t a, b;
	doc_selected(d, &a, &b);
	if (a != b) {
		long n = (long)text_count(d->text, a, b);
		snprintf(ch, sizeof ch, P_("%ld of %ld character", "%ld of %ld characters", count_chars(d)), n, count_chars(d));
	} else {
		long n = count_chars(d);
		snprintf(ch, sizeof ch, P_("%ld character", "%ld characters", n), n);
	}
	snprintf(zm, sizeof zm, "%d%%", cfg.zoom);
	const char *parts[6] = {ln, lc, ch, zm, eol_name(d->eol), enc_name(d->enc)};
	static const int widths[6] = {0, 96, 170, 56, 120, 110};   /* (the first takes what's left) */
	static const int dev_widths[6] = {0, 120, 110, 56, 120, 150};
	if (DEV_ON())   /* (developer mode: what was built or run, then where the caret is, the language) */
		parts[0] = dev_status(w->dev), parts[1] = ln, parts[2] = lang_name(d->lang);
	const int *pw_of = DEV_ON() ? dev_widths : widths;
	BFont *f = ui_font(0);
	int x = wd->x + wd->w - 2;
	for (int i = 5; i >= 0; i--) {
		int pw = i ? pw_of[i] : x - wd->x - 2;
		if (pw < 0)
			pw = 0;
		x -= pw;
		if (pw >= 16) {
			bevel(s->pm, x, wd->y + 2, pw - 2, wd->h - 3, BEVEL_THIN_IN);
			font_draw_fit(f, s, x + 5, wd->y + 2 + (wd->h - 3 - font_height(f)) / 2 + font_ascent(f), pw - 12, C_TEXT,
			              parts[i]);
		}
	}
}

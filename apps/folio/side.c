/* Beside the pages: all of them, small; the contents; the notes on them; and what was found. */
#include "../../common/i18n.h"
#include "../../common/util.h"
#include "../../common/icons.h"
#include "folio.h"

#include <X11/keysym.h>
#include <math.h>
#include <stdlib.h>

int side_shows = SIDE_PAGES;
enum { HEAD = 28, ROW = 19, NUM = 18, GAP_ = 10 };
static int py[4];                        /* (how far each is scrolled) */
static UiBar bar;
static char *picked; static int npicked, from_;
static Entry_ *toc; static int ntoc, at_toc = -1; static char *shut_;
static Note *all; static int nall, known, at_note = -1;
static struct { int on, y, moved, to, held; } drag;

/* ---------- opened, changed ---------- */

static void notes_gone(void)
{
	notes_free(all, nall);
	all = NULL, nall = known = 0, at_note = -1;
}
static void notes_known(void)
{
	if (known || !pdf)
		return;
	known = 1;
	for (int i = 0; i < pdf_pages(pdf); i++) {
		int n;
		Note *l = notes_on(pdf, i, &n);
		if (n)
			all = grown(all, (size_t)(nall + n) * sizeof *all), memcpy(all + nall, l, (size_t)n * sizeof *all), nall += n;
		free(l);
	}
}

static void contents_got(void)
{
	char *was = shut_;
	int had = ntoc;
	contents_free(toc, ntoc), toc = NULL, ntoc = 0;
	shut_ = NULL, at_toc = -1;
	if (pdf)
		toc = contents_of(pdf, &ntoc);
	else if (src && src->kind == SRC_BOOK)
		toc = book_contents(&ntoc);
	else if (src && src->kind == SRC_DJVU)
		toc = djvu_contents(&ntoc);
	shut_ = calloc((size_t)ntoc + 1, 1);
	for (int i = 0; shut_ && ntoc > 40 && i + 1 < ntoc; i++)   /* (a long one: what's within closed, to begin with) */
		shut_[i] = toc[i + 1].level > toc[i].level && toc[i].level > 0;
	if (shut_ && was && had == ntoc)   /* (the same one, read again) */
		memcpy(shut_, was, (size_t)ntoc);
	free(was);
}

static void counted(void)
{
	npicked = src ? src->pages() : 0;
	picked = grown(picked, (size_t)npicked + 1), memset(picked, 0, (size_t)npicked + 1);
	from_ = here;
}

void side_opened(void)
{
	memset(py, 0, sizeof py), ui_bar_release(&bar), memset(&drag, 0, sizeof drag);
	free(shut_), shut_ = NULL;
	notes_gone(), counted(), contents_got();
	if (side_shows == SIDE_FOUND || (side_shows == SIDE_CONTENTS && !ntoc) || (side_shows == SIDE_NOTES && !pdf))
		side_shows = SIDE_PAGES;
	if (ntoc && src && src->kind == SRC_BOOK)
		side_shows = SIDE_CONTENTS;
	side_follow();
}
void side_changed(int pages)
{
	notes_gone();
	if (npicked != (src ? src->pages() : 0))
		counted(), ui_bar_release(&bar), memset(&drag, 0, sizeof drag);
	if (pages)
		contents_got();
	side_follow();
}

static int tw(void) { int w = panel->w - NUM - UI_SCROLL_W - 14; return w < 40 ? 40 : w; }
static void thumb_size(int i, int *w, int *h)
{
	double a = page_w(i), b = page_h(i);
	if (turn & 1) {
		double t = a;
		a = b, b = t;
	}
	double k = fmin(tw() / a, tw() * 1.42 / b);
	*w = (int)(a * k) < 8 ? 8 : (int)(a * k), *h = (int)(b * k) < 8 ? 8 : (int)(b * k);
}
static int *tops, ntops;
static int step_y(int i)   /* (where the i-th starts) */
{
	return i <= 0 ? GAP_ : i >= ntops ? (ntops ? tops[ntops - 1] : 0) : tops[i];
}
static void stepped(void)
{
	int n = src ? src->pages() : 0, y = GAP_, w, h;
	tops = grown(tops, (size_t)(n + 2) * sizeof *tops), ntops = n + 1;
	for (int i = 0; i < n; i++)
		tops[i] = y, thumb_size(i, &w, &h), y += h + GAP_ + 2;
	tops[n] = y;
}

static int hidden(int i)   /* (within one that's closed) */
{
	for (int k = i - 1, l = toc[i].level; k >= 0 && l > 0; k--)
		if (toc[k].level < l) {
			if (shut_[k])
				return 1;
			l = toc[k].level;
		}
	return 0;
}

static int total(void)
{
	int n = 0;
	switch (side_shows) {
	case SIDE_PAGES: stepped(); return step_y(ntops - 1);
	case SIDE_CONTENTS:
		for (int i = 0; i < ntoc; i++)
			n += !hidden(i);
		return n * ROW + 4;
	case SIDE_NOTES: notes_known(); return nall * (2 * ROW) + 4;
	default: return nfound * (2 * ROW) + 4 + ROW;
	}
}

static void scrolled(void) { py[side_shows] = bar.first; }
static void clamp(void)
{
	int all_ = total(), room = panel->h - HEAD - 2;
	bar.first = py[side_shows], bar.vis = room, bar.total = all_ > room ? all_ : room, bar.line = ROW * 2, bar.owner = panel, bar.moved = scrolled;
	ui_bar_clamp(&bar);
	py[side_shows] = bar.first;
}

static void in_sight(int y, int h)
{
	int room = panel->h - HEAD - 2;
	clamp();
	if (y < py[side_shows])
		py[side_shows] = y - 4;
	else if (y + h > py[side_shows] + room)
		py[side_shows] = y + h + 4 - room;
	clamp();
}

void side_follow(void)
{
	if (!src || !panel)
		return;
	int at = -1;
	for (int i = 0; i < ntoc; i++)
		if (toc[i].page >= 0 && toc[i].page <= here && (at < 0 || toc[i].page >= toc[at].page))
			at = i;
	at_toc = at;
	if (!drag.on) {
		int n = 0;
		for (int i = 0; i < npicked; i++)
			n += picked[i];
		if (n <= 1 && here < npicked)
			memset(picked, 0, (size_t)npicked), picked[here] = 1, from_ = here;
	}
	if (side_shows == SIDE_PAGES)
		stepped(), in_sight(step_y(here) - 4, step_y(here + 1) - step_y(here));
	else if (side_shows == SIDE_CONTENTS && at >= 0) {
		int r = 0;
		for (int i = 0; i < at; i++)
			r += !hidden(i);
		in_sight(r * ROW, ROW);
	} else if (side_shows == SIDE_FOUND && found_at >= 0)
		in_sight(2 + ROW + found_at * 2 * ROW, 2 * ROW);
	ui_damage(panel);
}

int *pages_chosen(int *n)
{
	int *l = grown(NULL, (size_t)(npicked + 1) * sizeof *l);
	*n = 0;
	for (int i = 0; i < npicked; i++)
		if (picked[i])
			l[(*n)++] = i;
	if (!*n && npicked)
		l[(*n)++] = here;
	return l;
}
void side_choose(int from, int n)
{
	if (npicked != (src ? src->pages() : 0))
		counted();
	memset(picked, 0, (size_t)npicked);
	for (int i = from; i < from + n && i < npicked; i++)
		if (i >= 0)
			picked[i] = 1;
	from_ = from;
}

/* ---------- drawn ---------- */

static void head_picture(Surface *s, int k, int x, int y, int off)
{
	RGB ink = off ? C_GRAYTEXT : C_TEXT, blue = off ? C_GRAYTEXT : (RGB){10, 36, 160};
	Pixmap d = s->pm;
	switch (k) {
	case SIDE_PAGES:
		for (int i = 0; i < 4; i++) {
			int a = x + 2 + (i & 1) * 8, b = y + 1 + (i >> 1) * 8;
			fill(d, a, b, 6, 7, ink), fill(d, a + 1, b + 1, 4, 5, C_WINDOW);
		}
		break;
	case SIDE_CONTENTS:
		for (int i = 0; i < 4; i++)
			fill(d, x + 1 + (i & 1) * 3, y + 2 + i * 4, 2, 2, blue), fill(d, x + 5 + (i & 1) * 3, y + 2 + i * 4, 10 - (i & 1) * 3, 1, ink);
		break;
	case SIDE_NOTES:
		fill(d, x + 1, y + 1, 14, 13, ink), fill(d, x + 2, y + 2, 12, 11, off ? C_FACE : (RGB){255, 216, 74}), fill(d, x + 10, y + 9, 5, 5, ink), fill(d, x + 10, y + 9, 3, 3, C_WINDOW);
		fill(d, x + 4, y + 4, 8, 1, ink), fill(d, x + 4, y + 7, 5, 1, ink);
		break;
	default:
		(off ? icons_show_off : icons_show)(s, "edit-find", x, y, 16);
	}
}

static const char *const heads[4] = {N_("Pages"), N_("Contents"), N_("Notes"), N_("Found")};
static int head_off(int k) { return !src || (k == SIDE_CONTENTS && !ntoc) || (k == SIDE_NOTES && !pdf) || (k == SIDE_FOUND && !src->text); }

static void one_line(Surface *s, BFont *f, int x, int y, int w, RGB c, const char *t)
{
	char q[300];
	size_t k = 0;
	for (; *t && k + 1 < sizeof q; t++)
		q[k++] = *t == '\n' || *t == '\t' || *t == '\r' ? ' ' : *t;
	while (k && ((unsigned char)q[k - 1] & 0xc0) == 0x80 && k + 2 >= sizeof q)
		k--;
	q[k] = 0;
	font_draw_fit(f, s, x, y, w, c, q);
}

void side_draw(Widget *w, Surface *s)
{
	int top = w->y + HEAD, room = w->h - HEAD - 2, in = w->w - UI_SCROLL_W - 2, x0 = w->x + 1;
	char t[80];
	fill(s->pm, w->x, w->y, w->w, HEAD, C_FACE);
	for (int k = 0; k < 4; k++) {
		int x = w->x + 3 + k * 26;
		if (k == side_shows)
			bevel(s->pm, x, w->y + 2, 24, 23, BEVEL_THIN_IN), dither(s->pm, x + 1, w->y + 3, 22, 21);
		head_picture(s, k, x + 4, w->y + 6, head_off(k));
	}
	font_draw_fit(ui_font(1), s, w->x + 112, w->y + 17, w->w - 114, C_TEXT, _(heads[side_shows]));
	bevel(s->pm, w->x, top, w->w, w->h - HEAD, BEVEL_THIN_IN);
	fill(s->pm, x0, top + 1, w->w - 2, room, C_WINDOW);
	if (!src)
		return;
	clamp();
	draw_clip(s, x0, top + 1, in, room);
	int y = top + 1 - py[side_shows];
	if (side_shows == SIDE_PAGES) {
		int n = src->pages();
		for (int i = 0; i < n; i++) {
			int a, b, ty = y + step_y(i);
			if (ty > top + room)
				break;
			thumb_size(i, &a, &b);
			if (ty + b + GAP_ < top)
				continue;
			int tx = x0 + NUM + 4 + (tw() - a) / 2;
			if (i < npicked && picked[i])
				fill(s->pm, x0, ty - GAP_ / 2 - 1, in, b + GAP_ + 2, i == here || win->focus == w ? C_SELECT : C_SHADOW);
			snprintf(t, sizeof t, "%d", i + 1);
			BFont *f = ui_font(0);
			font_draw(f, s, x0 + NUM + 2 - font_width(f, t, -1) - (n > 999 ? 0 : 2), ty + 11, i < npicked && picked[i] ? C_SELTEXT : C_TEXT, t, -1);
			fill(s->pm, tx - 1, ty - 1, a + 2, b + 2, i == here ? C_TEXT : C_SHADOW);
			view_thumb(s, i, tx, ty, a, b);
		}
		if (drag.on && drag.moved)
			fill(s->pm, x0 + 4, y + step_y(drag.to) - GAP_ / 2 - 2, in - 8, 3, C_TEXT);
	} else if (side_shows == SIDE_CONTENTS) {
		for (int i = 0, r = 0; i < ntoc; i++) {
			if (hidden(i))
				continue;
			int ty = y + 2 + r++ * ROW, x = x0 + 4 + toc[i].level * 12;
			if (ty + ROW < top || ty > top + room)
				continue;
			RGB c = C_TEXT;
			if (i == at_toc)
				fill(s->pm, x0, ty, in, ROW, C_SELECT), c = C_SELTEXT;
			if (i + 1 < ntoc && toc[i + 1].level > toc[i].level) {   /* (one with more within) */
				fill(s->pm, x, ty + 5, 9, 9, C_SHADOW), fill(s->pm, x + 1, ty + 6, 7, 7, C_WINDOW), fill(s->pm, x + 2, ty + 9, 5, 1, C_TEXT);
				if (shut_[i])
					fill(s->pm, x + 4, ty + 7, 1, 5, C_TEXT);
			}
			t[0] = 0;
			if (toc[i].page >= 0)
				snprintf(t, sizeof t, "%d", toc[i].page + 1);
			int nw = *t ? font_width(ui_font(0), t, -1) + 6 : 0;
			one_line(s, ui_font(0), x + 13, ty + 14, x0 + in - nw - x - 15, c, toc[i].title);
			font_draw(ui_font(0), s, x0 + in - nw, ty + 14, i == at_toc ? C_SELTEXT : C_GRAYTEXT, t, -1);
		}
	} else if (side_shows == SIDE_NOTES) {
		static const char *const names[N_KINDS] = {N_("Highlight"), N_("Underline"), N_("Strikethrough"), N_("Drawing"), N_("Note"), N_("Text"), N_("Picture"), N_("Mark")};
		for (int i = 0; i < nall; i++) {
			int ty = y + 2 + i * 2 * ROW, on = i == at_note || all[i].num == note_on;
			if (ty + 2 * ROW < top || ty > top + room)
				continue;
			if (on)
				fill(s->pm, x0, ty, in, 2 * ROW, C_SELECT);
			fill(s->pm, x0 + 5, ty + 5, 10, 10, C_SHADOW), fill(s->pm, x0 + 6, ty + 6, 8, 8, (RGB){(unsigned char)(all[i].color >> 16), (unsigned char)(all[i].color >> 8), (unsigned char)all[i].color});
			snprintf(t, sizeof t, _("%s, page %d"), _(names[all[i].kind]), all[i].page + 1);
			one_line(s, ui_font(1), x0 + 20, ty + 14, in - 24, on ? C_SELTEXT : C_TEXT, t);
			one_line(s, ui_font(0), x0 + 20, ty + 14 + ROW - 3, in - 24, on ? C_SELTEXT : C_TEXT, all[i].text && *all[i].text ? all[i].text : all[i].who ? all[i].who : "");
			fill(s->pm, x0, ty + 2 * ROW - 1, in, 1, C_FACE);
		}
		if (!nall)
			one_line(s, ui_font(0), x0 + 6, y + 18, in - 10, C_GRAYTEXT, _("There are no notes."));
	} else {
		snprintf(t, sizeof t, nfound || !finding ? P_("%d found", "%d found", nfound) : _("Looking..."), nfound);
		one_line(s, ui_font(0), x0 + 6, y + 15, in - 10, C_GRAYTEXT, t);
		for (int i = 0; i < nfound; i++) {
			int ty = y + 2 + ROW + i * 2 * ROW, on = i == found_at;
			if (ty + 2 * ROW < top || ty > top + room)
				continue;
			RGB c = on ? C_SELTEXT : C_TEXT;
			if (on)
				fill(s->pm, x0, ty, in, 2 * ROW, C_SELECT);
			snprintf(t, sizeof t, _("Page %d"), found[i].page + 1);
			one_line(s, ui_font(0), x0 + 6, ty + 14, in - 10, on ? C_SELTEXT : C_GRAYTEXT, t);
			/* (what's found in bold, with what's round it) */
			const char *q = found[i].around;
			int x = x0 + 6, a = found[i].at, b = a + found[i].len;
			font_draw(ui_font(0), s, x, ty + 14 + ROW - 3, c, q, a), x += font_width(ui_font(0), q, a);
			font_draw(ui_font(1), s, x, ty + 14 + ROW - 3, c, q + a, b - a), x += font_width(ui_font(1), q + a, b - a);
			if (x < x0 + in)
				font_draw(ui_font(0), s, x, ty + 14 + ROW - 3, c, q + b, -1);
			fill(s->pm, x0, ty + 2 * ROW - 1, in, 1, C_FACE);
		}
	}
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + w->w - UI_SCROLL_W - 1, top + 1, room, bar.first, bar.vis, bar.total);
}

/* ---------- the pointer and keys ---------- */

static int thumb_at(int y)
{
	int n = src->pages(), a = 0, z = n - 1;
	while (a < z) {
		int m = (a + z + 1) / 2;
		if (step_y(m) - GAP_ / 2 <= y)
			a = m;
		else
			z = m - 1;
	}
	return n && y < step_y(n) ? a : -1;
}

static void shows(int k)
{
	if (head_off(k))
		return;
	side_shows = k;
	if (k == SIDE_PAGES || k == SIDE_CONTENTS)
		side_follow();
	ui_damage(panel);
}

static void chose(UiWindow *u, int id) { (void)u, pages_do(id); }
static void menu(int x, int y)
{
	int c = may_change(), n;
	free(pages_chosen(&n));
	UiMenuItem m[] = {{.label = _("Rotate Left"), .id = P_LEFT, .disabled = !c}, {.label = _("Rotate Right"), .id = P_RIGHT, .disabled = !c}, {.separator = 1},
		{.label = _("Insert Pages from a File..."), .id = P_INSERT, .disabled = !c}, {.label = _("Insert Blank Page"), .id = P_BLANK, .disabled = !c}, {.label = _("Save Pages as a New File..."), .id = P_EXTRACT, .disabled = !pdf}, {.separator = 1},
		{.label = _("Delete\tDel"), .id = P_DELETE, .disabled = !c || n >= src->pages()}};
	ui_menu(win, m, LEN(m), x, y, chose);
}

static void row_go(int i)   /* (a row of the other three, chosen) */
{
	if (side_shows == SIDE_CONTENTS && i >= 0 && i < ntoc) {
		at_toc = i;
		if (toc[i].uri)
			go_uri(toc[i].uri);
		else if (toc[i].page >= 0) {
			view_go(toc[i].page, toc[i].y);
			at_toc = i;
		}
	} else if (side_shows == SIDE_NOTES && i >= 0 && i < nall)
		at_note = i, note_pick(all[i].page, all[i].num);
	else if (side_shows == SIDE_FOUND && i >= 0 && i < nfound)
		found_at = i, words_show(found[i].page, found[i].from, found[i].to);
	ui_damage(panel);
}

int side_event(Widget *w, XEvent *e)
{
	int top = w->y + HEAD + 1;
	if (!src)
		return 1;
	if (e->type == MotionNotify) {
		int y = e->xmotion.y;
		if (drag.held)
			ui_bar_motion(&bar, y - top);
		else if (drag.on) {
			if (abs(y - drag.y) > 5 && may_change())
				drag.moved = 1;
			if (drag.moved) {
				int q = y - top + py[side_shows], i = thumb_at(q), n = src->pages(), a, b;
				if (i < 0)
					drag.to = q < 0 ? 0 : n;
				else
					thumb_size(i, &a, &b), drag.to = q > step_y(i) + b / 2 ? i + 1 : i;
				if (y < top + 12)
					py[SIDE_PAGES] -= 14, clamp();
				else if (y > w->y + w->h - 12)
					py[SIDE_PAGES] += 14, clamp();
				ui_damage(w);
			}
		}
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (drag.held)
			ui_bar_release(&bar);
		else if (drag.on && drag.moved) {
			int to = drag.to;
			drag.on = 0, pages_moved(to);
		}
		drag.on = drag.held = drag.moved = 0;
		ui_damage(w);
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	int x = e->xbutton.x, y = e->xbutton.y, b = (int)e->xbutton.button;
	if (b == Button4 || b == Button5) {
		clamp(), py[side_shows] += b == Button4 ? -60 : 60, clamp(), ui_damage(w);
		return 1;
	}
	if ((b != Button1 && b != Button3) || (b == Button3 && (drag.on || drag.held)))
		return 1;
	if (y < top) {
		if (x < w->x + 3 + 4 * 26 && b == Button1)
			shows((x - w->x - 3) / 26);
		return 1;
	}
	clamp();
	if (x >= w->x + w->w - UI_SCROLL_W - 1) {
		if (b == Button1)
			drag.held = 1, ui_bar_press(&bar, y - top, w->h - HEAD - 2);
		return 1;
	}
	int q = y - top + py[side_shows];
	if (side_shows == SIDE_PAGES) {
		int i = thumb_at(q), st = (int)e->xbutton.state;
		if (i < 0)
			return 1;
		if (b == Button3) {
			int rx, ry;
			if (!picked[i])
				side_choose(i, 1);
			view_go(i, 0);
			ui_damage(w), ui_root_point(win, x, y, &rx, &ry), menu(rx, ry);
			return 1;
		}
		if (st & ShiftMask) {
			int a = from_ < i ? from_ : i, z = from_ < i ? i : from_, f = from_;
			side_choose(a, z - a + 1), from_ = f;
		} else if (st & ControlMask)
			picked[i] = !picked[i], from_ = i;
		else {
			if (!picked[i])
				side_choose(i, 1);
			drag.on = 1, drag.y = y, drag.moved = 0, drag.to = i;
			int n;
			free(pages_chosen(&n));
			if (n > 1 && here == i)
				side_choose(i, 1);
			if (here != i)
				view_go(i, 0);
		}
		ui_damage(w);
		return 1;
	}
	if (b != Button1)
		return 1;
	if (side_shows == SIDE_CONTENTS) {
		int r = (q - 2) / ROW, i = -1;
		for (int k = 0, n = 0; k < ntoc && i < 0; k++)
			if (!hidden(k) && n++ == r)
				i = k;
		if (i < 0)
			return 1;
		int bx = w->x + 5 + toc[i].level * 12;
		if (x >= bx - 2 && x < bx + 11 && i + 1 < ntoc && toc[i + 1].level > toc[i].level)
			shut_[i] = !shut_[i], ui_damage(w);
		else
			row_go(i);
	} else
		row_go((q - 2 - (side_shows == SIDE_FOUND ? ROW : 0)) / (2 * ROW));
	return 1;
}

int side_key(Widget *w, KeySym k, const char *c, int n, unsigned st)
{
	int by = k == XK_Down || k == XK_KP_Down ? 1 : k == XK_Up || k == XK_KP_Up ? -1 : 0;
	(void)w, (void)c, (void)n;
	if (!src || st & Mod1Mask)
		return 0;
	if (st & ControlMask) {
		if ((k == XK_a || k == XK_A) && side_shows == SIDE_PAGES) {
			side_choose(0, npicked), ui_damage(panel);
			return 1;
		}
		return 0;
	}
	if (side_shows == SIDE_PAGES) {
		int to = k == XK_Home ? 0 : k == XK_End ? npicked - 1 : k == XK_Next ? here + 5 : k == XK_Prior ? here - 5 : here + by;
		if (k == XK_Delete || k == XK_KP_Delete) {
			pages_do(P_DELETE);
			return 1;
		}
		if (!by && k != XK_Home && k != XK_End && k != XK_Next && k != XK_Prior)
			return 0;
		to = to < 0 ? 0 : to >= npicked ? npicked - 1 : to;
		int f = from_;
		if (st & ShiftMask)
			side_choose(f < to ? f : to, abs(f - to) + 1), from_ = f;
		else
			side_choose(to, 1);
		view_go(to, 0);
		return 1;
	}
	if (!by)
		return 0;
	if (side_shows == SIDE_CONTENTS) {
		int i = at_toc + by;
		while (i >= 0 && i < ntoc && hidden(i))
			i += by;
		row_go(i);
	} else
		row_go((side_shows == SIDE_NOTES ? at_note : found_at) + by);
	return 1;
}

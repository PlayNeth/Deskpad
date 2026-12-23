/* Text typed where it'll be: on a page, or in a form's box. Its lines break as edit.c will write them, so nothing moves when it's done. */
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "../write/files.h"
#include "folio.h"

#include <X11/keysym.h>
#include <math.h>
#include <stdlib.h>

#define FACE "Liberation Sans"
static struct {
	int on, page, n, cap, at, from;  /* (at: the caret; from: where what's chosen starts) */
	char *t, *was;
	Area a;
	double size, goal;
	uint32_t color;
	TypedAs as;
	void (*done)(const char *, Area);
} e;
typedef struct { int from, to; double x; } Row;
static Row *row; static int nrow;

int typed_on(void) { return e.on; }
int typed_page(void) { return e.page; }
Area typed_at(void) { return e.a; }

static Face *face(void) { return face_of(FACE, 0, 0); }
static const char *shown(int a, int b, char *t, size_t n)   /* (stars for a password) */
{
	if (!e.as.password)
		return e.t + a;
	size_t k = 0;
	for (int i = a; i < b && k + 1 < n; i++)
		if (((unsigned char)e.t[i] & 0xc0) != 0x80)
			t[k++] = '*';
	t[k] = 0;
	return t;
}
static double width(int a, int b)
{
	char t[512];
	const char *s = shown(a, b, t, sizeof t);
	return face_width(face(), e.size, s, e.as.password ? (int)strlen(s) : b - a);
}
static double step(void) { return e.size * 1.17; }
static double top(void) { return e.as.lines ? 2 : (e.a.h - face_height(face(), e.size)) / 2; }

static int next(int i) { do i++; while (i < e.n && ((unsigned char)e.t[i] & 0xc0) == 0x80); return i > e.n ? e.n : i; }
static int prev(int i) { do i--; while (i > 0 && ((unsigned char)e.t[i] & 0xc0) == 0x80); return i < 0 ? 0 : i; }

static void lines(void)
{
	nrow = 0;
	for (int i = 0;;) {
		int len = e.as.lines ? (int)strcspn(e.t + i, "\n") : e.n - i, k = e.as.lines ? face_fit(face(), e.size, e.t + i, len, e.a.w - 4) : len;
		k = k < 1 && len ? next(i) - i : k;
		if (!(nrow & 63) && !(row = realloc(row, (size_t)(nrow + 64) * sizeof *row)))
			abort();
		int to = i + k, z = to;
		while (z > i && e.t[z - 1] == ' ' && k < len)
			z--;
		double w = width(i, z);
		row[nrow++] = (Row){i, to, e.as.align == 1 ? (e.a.w - w) / 2 : e.as.align == 2 ? e.a.w - 2 - w : 2};
		i = to;
		while (e.as.lines && e.t[i] == ' ' && k < len)
			row[nrow - 1].to = ++i;
		if (e.as.lines && e.t[i] == '\n')
			i++;
		else if (i >= e.n)
			break;
	}
	if (e.as.grows)
		e.a.h = fmax(nrow * step() + 4, step() + 4);
}

static int row_of(int at)
{
	int r = 0;
	while (r + 1 < nrow && row[r + 1].from <= at)
		r++;
	return r;
}

static double place_x(int r, int at)
{
	if (e.as.comb && e.as.most > 0) {
		int k = 0;
		for (int i = 0; i < at; i = next(i))
			k++;
		return k * e.a.w / e.as.most + 1;
	}
	double x = row[r].x + width(row[r].from, at < row[r].from ? row[r].from : at);
	if (!e.as.lines && x > e.a.w - 2)   /* (longer than its box: its end in sight) */
		return x;
	return x;
}
static double slid(void)   /* (how far a line too long for its box has gone to the left) */
{
	if (e.as.lines || e.as.comb)
		return 0;
	double x = row[0].x + width(0, e.at);
	return x > e.a.w - 3 ? x - (e.a.w - 3) : 0;
}

static int at_place(double x, double y)
{
	int r = (int)floor((y - e.a.y - top()) / step());
	r = r < 0 ? 0 : r >= nrow ? nrow - 1 : r;
	int i = row[r].from;
	x -= e.a.x - slid();
	while (i < row[r].to) {
		int k = next(i);
		if (x < (place_x(r, i) + place_x(r, k)) / 2)
			break;
		i = k;
	}
	if (i == row[r].to && i > row[r].from && r + 1 < nrow && row[r + 1].from == i)
		i = prev(i);
	return i;
}

static void put(int a, int b, const char *s, int n)
{
	if (e.n - (b - a) + n + 1 > e.cap && !(e.t = realloc(e.t, (size_t)(e.cap = (e.n + n + 64) * 2))))
		abort();
	memmove(e.t + a + n, e.t + b, (size_t)(e.n - b + 1));
	memcpy(e.t + a, s, (size_t)n);
	e.n += n - (b - a), e.at = e.from = a + n, e.goal = -1;
	lines(), ui_caret_restart();
}

static void typed(const char *s, int n)
{
	int a = e.at < e.from ? e.at : e.from, b = e.at < e.from ? e.from : e.at;
	if (e.as.most > 0) {
		int had = 0;
		for (int i = 0; i < e.n; i++)
			had += ((unsigned char)e.t[i] & 0xc0) != 0x80 && (i < a || i >= b);
		int k = 0;
		while (k < n && had < e.as.most) {
			k++, had++;
			while (k < n && ((unsigned char)s[k] & 0xc0) == 0x80)
				k++;
		}
		n = k;
	}
	put(a, b, s, n);
}

void typed_begin(int page, Area at, const char *text, double size, uint32_t color, TypedAs as, void (*done)(const char *, Area))
{
	typed_end(1);
	e.page = page, e.a = at, e.size = size, e.color = color, e.as = as, e.done = done, e.goal = -1;
	e.n = (int)strlen(text), e.t = malloc((size_t)(e.cap = e.n + 256)), e.was = strdup(text);
	if (!e.t || !e.was)
		abort();
	memcpy(e.t, text, (size_t)e.n + 1);
	e.at = e.n, e.from = as.grows ? e.n : 0, e.on = 1;
	lines();
	win->focus = view, ui_caret_restart(), refresh(), ui_damage(view);
}

void typed_end(int keep)
{
	if (!e.on)
		return;
	char *t = e.t, *was = e.was;
	void (*done)(const char *, Area) = e.done;
	Area a = e.a;
	e.on = 0, e.t = e.was = NULL;
	if (!keep || !strcmp(t, was))
		done(NULL, a);
	else
		done(t, a);
	free(t), free(was);
	refresh();
}

void typed_draw(Surface *s)
{
	double x, y, k = view_scale();
	char t[512];
	to_view(e.page, e.a.x, e.a.y, &x, &y);
	int w = (int)(e.a.w * k + 0.5), h = (int)(e.a.h * k + 0.5), X = (int)x, Y = (int)y;
	RGB c = {(unsigned char)(e.color >> 16), (unsigned char)(e.color >> 8), (unsigned char)e.color};
	fill(s->pm, X - 2, Y - 2, w + 4, h + 4, C_SELECT), fill(s->pm, X - 1, Y - 1, w + 2, h + 2, e.as.note ? (RGB){255, 244, 184} : (RGB){255, 255, 255});
	draw_clip(s, X, Y, w, h);
	Paper *p = paper_screen(s, x, y, k);
	int a = e.at < e.from ? e.at : e.from, b = e.at < e.from ? e.from : e.at;
	double asc = face_ascent(face(), e.size), off = slid();
	for (int r = 0; r < nrow; r++) {
		double ty = top() + r * step();
		int f = a > row[r].from ? a : row[r].from, z = b < row[r].to ? b : row[r].to;
		if (z > f)
			paper_fill(p, place_x(r, f) - off, ty, place_x(r, z) - place_x(r, f), step(), (RGB){170, 200, 245});
		if (e.as.comb && e.as.most > 0) {
			double cell = e.a.w / e.as.most;
			int n = 0;
			for (int i = row[r].from; i < row[r].to; i = next(i), n++)
				paper_text(p, face(), e.size, n * cell + (cell - width(i, next(i))) / 2, ty + asc, c, e.t + i, next(i) - i);
		} else if (row[r].to > row[r].from) {
			const char *q = shown(row[r].from, row[r].to, t, sizeof t);
			paper_text(p, face(), e.size, row[r].x - off, ty + asc, c, q, e.as.password ? (int)strlen(q) : row[r].to - row[r].from);
		}
	}
	paper_free(p);
	if (ui_caret_shown(view)) {
		int r = row_of(e.at);
		fill(s->pm, X + (int)((place_x(r, e.at) - off) * k), Y + (int)((top() + r * step()) * k), 1, (int)(step() * k) + 1, (RGB){0, 0, 0});
	}
	draw_unclip(s);
}

void typed_press(double x, double y, int more, int times)
{
	e.at = at_place(x, y), e.goal = -1;
	if (!more)
		e.from = e.at;
	if (times == 2) {
		while (e.from > 0 && e.t[e.from - 1] != ' ' && e.t[e.from - 1] != '\n') e.from--;
		while (e.at < e.n && e.t[e.at] != ' ' && e.t[e.at] != '\n') e.at++;
	} else if (times == 3)
		e.from = 0, e.at = e.n;
	ui_caret_restart();
}

int typed_can_copy(void) { return e.on && e.at != e.from && !e.as.password; }
static void copied(void)
{
	int a = e.at < e.from ? e.at : e.from, b = e.at < e.from ? e.from : e.at;
	char *s = typed_can_copy() ? strndup(e.t + a, (size_t)(b - a)) : NULL;
	if (s)
		clip_set_text(s);
	free(s);
}
void typed_paste(const char *s, size_t n)
{
	Buf b = {0};
	if (!e.on || !s)
		return;
	for (size_t i = 0; i < n && s[i]; i++)
		if (s[i] == '\n' || s[i] == '\t')
			buf_add(&b, e.as.lines && s[i] == '\n' ? "\n" : " ", 1);
		else if ((unsigned char)s[i] >= 32)
			buf_add(&b, s + i, 1);
	if (b.n)
		typed(b.p, (int)b.n);
	free(b.p), ui_damage(view);
}

static void to(int at, int more)
{
	e.at = at;
	if (!more)
		e.from = at;
	ui_caret_restart();
}

void typed_key(KeySym k, const char *c, int n, unsigned st)
{
	int more = (st & ShiftMask) != 0, ctrl = (st & ControlMask) != 0, r = row_of(e.at), a = e.at < e.from ? e.at : e.from, b = e.at < e.from ? e.from : e.at;
	if (ctrl && k != XK_Left && k != XK_Right && k != XK_Home && k != XK_End && k != XK_Return) {
		switch (k) {
		case XK_a: case XK_A: e.from = 0, e.at = e.n; break;
		case XK_c: case XK_C: copied(); break;
		case XK_x: case XK_X: copied(); if (a != b && !e.as.password) put(a, b, "", 0); break;
		case XK_v: case XK_V: (void)clip_paste_text(typed_paste); break;
		default: break;
		}
		return;
	}
	if (k != XK_Up && k != XK_Down && k != XK_KP_Up && k != XK_KP_Down)
		e.goal = -1;
	switch (k) {
	case XK_Escape: typed_end(e.as.grows); return;   /* (a form's box as it was; a text on the page stays) */
	case XK_Tab: case XK_ISO_Left_Tab: {
		int page = e.page, g = e.as.grows;
		typed_end(1);
		if (!g)
			field_go(page, -1, k == XK_ISO_Left_Tab || more ? -1 : 1);
		return;
	}
	case XK_Return: case XK_KP_Enter:
		if (e.as.lines && !ctrl)
			typed("\n", 1);
		else
			typed_end(1);
		return;
	case XK_BackSpace: put(a == b ? prev(a) : a, b, "", 0); return;
	case XK_Delete: case XK_KP_Delete: put(a, a == b ? next(b) : b, "", 0); return;
	case XK_Left: case XK_KP_Left:
		if (a != b && !more) { to(a, 0); return; }
		a = prev(e.at);
		while (ctrl && a > 0 && (e.t[a] == ' ' || e.t[prev(a)] != ' ')) a = prev(a);
		to(a, more);
		return;
	case XK_Right: case XK_KP_Right:
		if (a != b && !more) { to(b, 0); return; }
		a = next(e.at);
		while (ctrl && a < e.n && (e.t[a] == ' ' || e.t[a - 1] != ' ')) a = next(a);
		to(a, more);
		return;
	case XK_Home: case XK_KP_Home: to(ctrl ? 0 : row[r].from, more); return;
	case XK_End: case XK_KP_End: to(ctrl || r + 1 >= nrow || row[r].to < row[r + 1].from ? (ctrl ? e.n : row[r].to) : prev(row[r].to), more); return;
	case XK_Up: case XK_KP_Up: case XK_Down: case XK_KP_Down: {
		int by = k == XK_Up || k == XK_KP_Up ? -1 : 1;
		if (e.goal < 0)
			e.goal = place_x(r, e.at);
		if (r + by < 0 || r + by >= nrow)
			to(by < 0 ? 0 : e.n, more);
		else
			to(at_place(e.a.x + e.goal, e.a.y + top() + (r + by + 0.5) * step()), more);
		return;
	}
	default:
		if (n > 0 && (unsigned char)c[0] >= 32 && c[0] != 127)
			typed(c, n);
	}
}

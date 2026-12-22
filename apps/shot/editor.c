/* The screenshot's editor, over the whole screen (as Flameshot): the screen as it was, darkened outside the part
 * chosen. Drag to choose a part, or click a window; its edges and corners resize it, and with the Select tool it
 * moves. The toolbar beside it draws on the picture (pencil, line, arrow, rectangle, ellipse, marker, text,
 * pixelate, numbered counters), in a colour (right-click: the palette) and a thickness (the wheel); then copies,
 * saves, or opens it in Paint. What's drawn is undone a step at a time: each step keeps the part it covered. */
#define _GNU_SOURCE
#include "shot.h"
#include "clip.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_SELECT, T_PENCIL, T_LINE, T_ARROW, T_RECT, T_ELLIPSE, T_MARKER, T_TEXT, T_PIXELATE, T_COUNTER, NTOOLS };
enum { A_SEP = -1, A_COLOR = 100, A_UNDO, A_REDO, A_COPY, A_SAVE, A_PAINT, A_CLOSE };

static const struct { int id; const char *name, *key; } bar[] = {
	{T_SELECT, N_("Select"), "S"}, {T_PENCIL, N_("Pencil"), "P"}, {T_LINE, N_("Line"), "L"},
	{T_ARROW, N_("Arrow"), "A"}, {T_RECT, N_("Rectangle"), "R"}, {T_ELLIPSE, N_("Ellipse"), "E"},
	{T_MARKER, N_("Marker"), "M"}, {T_TEXT, N_("Text"), "T"}, {T_PIXELATE, N_("Pixelate"), "B"},
	{T_COUNTER, N_("Counter"), "N"}, {A_SEP, NULL, NULL}, {A_COLOR, N_("Color (right-click)"), NULL},
	{A_SEP, NULL, NULL}, {A_UNDO, N_("Undo"), "Ctrl+Z"}, {A_REDO, N_("Redo"), "Ctrl+Y"}, {A_SEP, NULL, NULL},
	{A_COPY, N_("Copy to Clipboard"), "Ctrl+C"}, {A_SAVE, N_("Save"), "Ctrl+S"}, {A_PAINT, N_("Open in Paint"), NULL},
	{A_CLOSE, N_("Close"), "Esc"},
};
#define NBAR ((int)(sizeof bar / sizeof *bar))
#define BTN 28
#define SEP_W 7
#define BAR_H 34

static const uint32_t palette[16] = {0xe02020, 0xff8000, 0xffd800, 0x30c030, 0x00a0a0, 0x2070ff, 0x8040e0, 0xff40a0,
                                     0x000000, 0x404040, 0x808080, 0xc0c0c0, 0xffffff, 0x804000, 0x004080, 0x008040};

typedef struct { int x, y, w, h; } Rect;

typedef struct {
	int tool;
	uint32_t color;
	int thick;
	float x0, y0, x1, y1;
	float *pts;            /* (pencil and marker: x, y pairs) */
	int npts, cap;
	char text[1024];
	int number;
} Shape;

typedef struct {
	Patch p;
	int counter;           /* (a counter's step: undone, the next number goes back) */
} Step;

#define MAX_STEPS 100

static Display *dpy;
static Window ov;
static Pixmap base, back;
static Picture back_pic;
static GC gc;
static int SW, SH;
static Image *shot;
static Rect sel;
static int has_sel;
static int tool = T_SELECT, thick = 3, counter = 1, palette_open, palette_x, palette_y;
static uint32_t color = 0xe02020;
static Step undo[MAX_STEPS], redo[MAX_STEPS];
static int nundo, nredo;
static Rect wins[512];
static int nwins, hover_win = -1, hover_bar = -1, pressed_bar = -1;
static int drag;   /* D_* */
enum { D_NONE, D_NEWSEL, D_MOVESEL, D_HANDLE, D_DRAW };
static int drag_x, drag_y, drag_handle, moved;
static Rect drag_sel;
static Shape cur;           /* (being drawn) */
static int typing;          /* (a text being typed: cur is it) */
static int show_size, size_x, size_y;
static Time last_click;
static XIC ic;

/* (the input method's server gone, and its contexts with it: the keys as they are from then on) */
static void im_lost(XIM x, XPointer client, XPointer call)
{
	(void)x, (void)client, (void)call;
	ic = NULL;
}
static Cursor cursors[8];
static BFont *fonts[2][64];   /* (by size, in steps of two pixels; plain and bold) */

/* ---------- small things ---------- */

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static Rect norm(int x0, int y0, int x1, int y1)
{
	Rect r = {x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, abs(x1 - x0), abs(y1 - y0)};
	return r;
}

static int in_rect(Rect r, int x, int y)
{
	return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static BFont *font_px(int px, int bold)
{
	px = clampi(px, 6, 120);
	int k = px / 2, b = bold != 0;   /* (sizes in steps of two) */
	px = px / 2 * 2;
	if (!fonts[b][k]) {
		char pat[128];
		snprintf(pat, sizeof pat, "Liberation Sans,DejaVu Sans,Sans:pixelsize=%d%s", px, bold ? ":bold" : "");
		fonts[b][k] = font_open(dpy, pat);
	}
	return fonts[b][k] ? fonts[b][k] : ui_font(bold);   /* (no such font: the toolkit's) */
}

static int text_size(int t) { return 12 + t * 3; }
static int counter_r(int t) { return 9 + t * 2; }

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

/* ---------- shapes ---------- */

static void shape_free(Shape *s)
{
	free(s->pts);
	s->pts = NULL;
	s->npts = s->cap = 0;
}

static void shape_point(Shape *s, float x, float y)
{
	if (s->npts == s->cap) {
		int cap = s->cap ? s->cap * 2 : 256;
		float *p = realloc(s->pts, sizeof *p * 2 * (size_t)cap);
		if (!p)
			return;
		s->pts = p, s->cap = cap;
	}
	s->pts[2 * s->npts] = x, s->pts[2 * s->npts + 1] = y;
	s->npts++;
}

static int marker_w(int t) { return t * 3 + 10; }

/* the lines of a text, a line at a time */
static int text_lines(const char *t, const char **starts, int *lens, int max)
{
	int n = 0;
	const char *p = t;
	while (n < max) {
		const char *nl = strchr(p, '\n');
		starts[n] = p, lens[n] = nl ? (int)(nl - p) : (int)strlen(p);
		n++;
		if (!nl)
			break;
		p = nl + 1;
	}
	return n;
}

static Rect shape_box(const Shape *s)
{
	float m = s->thick * 2 + 4;
	float x0 = fminf(s->x0, s->x1), y0 = fminf(s->y0, s->y1), x1 = fmaxf(s->x0, s->x1), y1 = fmaxf(s->y0, s->y1);
	switch (s->tool) {
	case T_PENCIL: case T_MARKER:
		if (s->npts <= 0)
			return (Rect){0, 0, 0, 0};
		if (s->tool == T_MARKER)
			m = marker_w(s->thick) / 2 + 3;
		x0 = y0 = 1e9f, x1 = y1 = -1e9f;
		for (int i = 0; i < s->npts; i++) {
			x0 = fminf(x0, s->pts[2 * i]), x1 = fmaxf(x1, s->pts[2 * i]);
			y0 = fminf(y0, s->pts[2 * i + 1]), y1 = fmaxf(y1, s->pts[2 * i + 1]);
		}
		break;
	case T_ARROW:
		m = s->thick * 4 + 14;
		break;
	case T_PIXELATE:
		m = 0;
		break;
	case T_COUNTER:
		m = counter_r(s->thick) + 3;
		x1 = x0, y1 = y0;
		break;
	case T_TEXT: {
		BFont *f = font_px(text_size(s->thick), 0);
		const char *st[64];
		int ln[64], n = text_lines(s->text, st, ln, 64), w = 0;
		for (int i = 0; i < n; i++) {
			int lw = font_width(f, st[i], ln[i]);
			w = lw > w ? lw : w;
		}
		Rect r = {(int)s->x0 - 2, (int)s->y0 - 2, w + 8, n * font_height(f) + 6};
		return r;
	}
	}
	Rect r = {(int)floorf(x0 - m), (int)floorf(y0 - m), (int)ceilf(x1 - x0 + 2 * m) + 1, (int)ceilf(y1 - y0 + 2 * m) + 1};
	return r;
}

static void cover_arrow(Cover *c, const Shape *s)
{
	float dx = s->x1 - s->x0, dy = s->y1 - s->y0, len = sqrtf(dx * dx + dy * dy);
	float head = s->thick * 3 + 10, half = s->thick * 1.6f + 5;
	if (len < 1)
		return;
	if (head > len)
		head = len;
	float ux = dx / len, uy = dy / len, bx = s->x1 - ux * head, by = s->y1 - uy * head;
	cover_line(c, s->x0, s->y0, bx + ux * 2, by + uy * 2, (float)s->thick, 1);
	float tri[6] = {s->x1, s->y1, bx - uy * half, by + ux * half, bx + uy * half, by - ux * half};
	cover_polygon(c, tri, 3, 1);
}

/* the shape on the picture */
static void shape_draw(Image *im, const Shape *s)
{
	Rect b = shape_box(s);
	if (s->tool == T_PIXELATE) {
		Rect r = norm((int)s->x0, (int)s->y0, (int)s->x1, (int)s->y1);
		img_pixelate(im, r.x, r.y, r.w, r.h, 6 + s->thick * 2);
		return;
	}
	if (s->tool == T_TEXT) {
		BFont *f = font_px(text_size(s->thick), 0);
		const char *st[64];
		int ln[64], n = text_lines(s->text, st, ln, 64);
		for (int i = 0; i < n; i++) {
			char line[1024];
			snprintf(line, sizeof line, "%.*s", ln[i], st[i]);
			img_text(im, dpy, f, (int)s->x0 + 2, (int)s->y0 + 2 + i * font_height(f) + font_ascent(f), line, s->color, 1);
		}
		return;
	}
	Cover c;
	if (cover_init(&c, b.x, b.y, b.w, b.h))
		return;
	float t = (float)s->thick;
	switch (s->tool) {
	case T_PENCIL: case T_MARKER: {
		float w = s->tool == T_MARKER ? (float)marker_w(s->thick) : t;
		for (int i = 0; i < s->npts; i++) {
			int j = i ? i - 1 : 0;
			cover_line(&c, s->pts[2 * j], s->pts[2 * j + 1], s->pts[2 * i], s->pts[2 * i + 1], w, 1);
		}
		break;
	}
	case T_LINE:
		cover_line(&c, s->x0, s->y0, s->x1, s->y1, t, 1);
		break;
	case T_ARROW:
		cover_arrow(&c, s);
		break;
	case T_RECT:
		cover_rect(&c, s->x0, s->y0, s->x1, s->y1, t, 1);
		break;
	case T_ELLIPSE:
		cover_ellipse(&c, s->x0, s->y0, s->x1, s->y1, t, 1);
		break;
	case T_COUNTER: {
		float r = (float)counter_r(s->thick);
		cover_ellipse(&c, s->x0 - r, s->y0 - r, s->x0 + r, s->y0 + r, 0, 1);
		break;
	}
	}
	img_paint(im, &c, s->color, 255, s->tool == T_MARKER ? PAINT_HIGHLIGHT : PAINT_NORMAL);
	cover_free(&c);
	if (s->tool == T_COUNTER) {   /* (its number: white, or black on a light colour) */
		char n[16];
		snprintf(n, sizeof n, "%d", s->number);
		BFont *f = font_px(counter_r(s->thick) * 6 / 5, 1);
		unsigned lum = ((s->color >> 16 & 255) * 3 + (s->color >> 8 & 255) * 6 + (s->color & 255)) / 10;
		img_text(im, dpy, f, (int)s->x0 - font_width(f, n, -1) / 2,
		         (int)s->y0 - font_height(f) / 2 + font_ascent(f), n, lum > 160 ? 0x000000 : 0xffffff, 1);
	}
}

/* ---------- undo ---------- */

static void steps_clear(Step *v, int *n)
{
	for (int i = 0; i < *n; i++)
		patch_free(&v[i].p);
	*n = 0;
}

static void upload(Rect r)
{
	img_upload(shot, dpy, base, gc, r.x, r.y, r.w, r.h);
}

/* the shape drawn for good, its part kept first */
static void commit(Shape *s)
{
	Rect b = shape_box(s);
	if (nundo == MAX_STEPS) {   /* (the oldest goes) */
		patch_free(&undo[0].p);
		memmove(undo, undo + 1, sizeof *undo * (MAX_STEPS - 1));
		nundo--;
	}
	Step *st = &undo[nundo];
	if (patch_save(&st->p, shot, b.x, b.y, b.w, b.h))
		return;
	st->counter = s->tool == T_COUNTER;
	nundo++;
	steps_clear(redo, &nredo);
	shape_draw(shot, s);
	upload(b);
	if (s->tool == T_COUNTER)
		counter++;
}

static void step_back(Step *from, int *nfrom, Step *to, int *nto, int dir)
{
	if (!*nfrom)
		return;
	Step st = from[--*nfrom];
	patch_swap(&st.p, shot);
	upload((Rect){st.p.x, st.p.y, st.p.w, st.p.h});
	if (st.counter)
		counter += dir;
	if (*nto < MAX_STEPS)
		to[(*nto)++] = st;
	else
		patch_free(&st.p);
}

/* ---------- the toolbar ---------- */

static int bar_width(void)
{
	int w = 6;
	for (int i = 0; i < NBAR; i++)
		w += bar[i].id == A_SEP ? SEP_W : BTN;
	return w;
}

static Rect bar_rect(void)
{
	int w = bar_width();
	Rect r = {sel.x + sel.w / 2 - w / 2, sel.y + sel.h + 6, w, BAR_H};
	if (r.y + r.h > SH - 2)
		r.y = sel.y - 6 - BAR_H;
	if (r.y < 2)
		r.y = sel.y + sel.h - BAR_H - 6;
	r.x = clampi(r.x, 2, SW - w - 2);
	r.y = clampi(r.y, 2, SH - BAR_H - 2);
	return r;
}

static Rect button_rect(int i)
{
	Rect b = bar_rect();
	int x = b.x + 3;
	for (int k = 0; k < i; k++)
		x += bar[k].id == A_SEP ? SEP_W : BTN;
	return (Rect){x, b.y + 3, BTN, BTN};
}

static int bar_at(int x, int y)
{
	if (!has_sel || drag == D_NEWSEL)
		return -1;
	for (int i = 0; i < NBAR; i++)
		if (bar[i].id != A_SEP && in_rect(button_rect(i), x, y))
			return i;
	return in_rect(bar_rect(), x, y) ? NBAR : -1;   /* (the bar, between buttons) */
}

static void icon(Drawable d, int id, int x, int y)   /* (in a 20 x 20 box) */
{
	GC g = draw_gc();
	RGB k = C_TEXT;
	XSetForeground(dpy, g, pixel(k));
	XSetLineAttributes(dpy, g, 1, LineSolid, CapRound, JoinRound);
	switch (id) {
	case T_SELECT:
		for (int i = 0; i < 16; i += 3) {   /* (a dotted box) */
			fill(d, x + 2 + i, y + 3, 2, 1, k), fill(d, x + 2 + i, y + 16, 2, 1, k);
			fill(d, x + 2, y + 3 + i, 1, 2, k), fill(d, x + 17, y + 3 + i, 1, 2, k);
		}
		break;
	case T_PENCIL:
		XSetLineAttributes(dpy, g, 3, LineSolid, CapButt, JoinRound);
		XDrawLine(dpy, d, g, x + 15, y + 3, x + 6, y + 12);
		XSetLineAttributes(dpy, g, 1, LineSolid, CapRound, JoinRound);
		XFillPolygon(dpy, d, g, (XPoint[]){{(short)(x + 3), (short)(y + 17)}, {(short)(x + 4), (short)(y + 12)},
		                                  {(short)(x + 8), (short)(y + 16)}}, 3, Convex, CoordModeOrigin);
		break;
	case T_LINE:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapRound, JoinRound);
		XDrawLine(dpy, d, g, x + 3, y + 17, x + 17, y + 3);
		break;
	case T_ARROW:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapRound, JoinRound);
		XDrawLine(dpy, d, g, x + 3, y + 17, x + 13, y + 7);
		XFillPolygon(dpy, d, g, (XPoint[]){{(short)(x + 17), (short)(y + 3)}, {(short)(x + 8), (short)(y + 6)},
		                                  {(short)(x + 14), (short)(y + 12)}}, 3, Convex, CoordModeOrigin);
		break;
	case T_RECT:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapButt, JoinMiter);
		XDrawRectangle(dpy, d, g, x + 3, y + 5, 14, 10);
		break;
	case T_ELLIPSE:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapButt, JoinMiter);
		XDrawArc(dpy, d, g, x + 2, y + 4, 16, 12, 0, 360 * 64);
		break;
	case T_MARKER:
		XSetForeground(dpy, g, pixel((RGB){255, 230, 0}));
		XFillPolygon(dpy, d, g, (XPoint[]){{(short)(x + 2), (short)(y + 13)}, {(short)(x + 18), (short)(y + 13)},
		                                  {(short)(x + 18), (short)(y + 17)}, {(short)(x + 2), (short)(y + 17)}},
		             4, Convex, CoordModeOrigin);
		XSetForeground(dpy, g, pixel(k));
		XSetLineAttributes(dpy, g, 4, LineSolid, CapButt, JoinRound);
		XDrawLine(dpy, d, g, x + 14, y + 2, x + 8, y + 10);
		break;
	case T_PIXELATE:
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 4; c++)
				fill(d, x + 2 + c * 4, y + 2 + r * 4, 4, 4, (r + c) % 2 ? (RGB){96, 96, 96} : (RGB){200, 200, 200});
		break;
	case T_COUNTER:
		XSetForeground(dpy, g, pixel(rgb(0xe02020)));
		XFillArc(dpy, d, g, x + 2, y + 2, 16, 16, 0, 360 * 64);
		break;
	case A_UNDO: case A_REDO: {
		XSetLineAttributes(dpy, g, 2, LineSolid, CapButt, JoinRound);
		int r = id == A_REDO;
		XDrawArc(dpy, d, g, x + 4, y + 5, 12, 11, r ? 180 * 64 : 0, r ? -270 * 64 : 270 * 64);
		short tx = (short)(r ? x + 15 : x + 5);
		XFillPolygon(dpy, d, g, (XPoint[]){{(short)(tx - 4), (short)(y + 6)}, {(short)(tx + 4), (short)(y + 6)},
		                                  {tx, (short)(y + 11)}}, 3, Convex, CoordModeOrigin);
		break;
	}
	case A_COPY:
		for (int i = 0; i < 2; i++) {
			fill(d, x + 3 + i * 5, y + 2 + i * 5, 10, 12, C_WINDOW);
			XSetLineAttributes(dpy, g, 1, LineSolid, CapButt, JoinMiter);
			XDrawRectangle(dpy, d, g, x + 3 + i * 5, y + 2 + i * 5, 9, 11);
		}
		break;
	case A_SAVE:
		fill(d, x + 3, y + 3, 14, 14, (RGB){0, 0, 128});
		fill(d, x + 6, y + 3, 8, 5, C_WINDOW);
		fill(d, x + 5, y + 11, 10, 6, C_FACE);
		break;
	case A_PAINT:
		fill(d, x + 3, y + 3, 6, 6, (RGB){255, 0, 0}), fill(d, x + 9, y + 3, 6, 6, (RGB){0, 160, 0});
		fill(d, x + 3, y + 9, 6, 6, (RGB){0, 0, 255}), fill(d, x + 9, y + 9, 6, 6, (RGB){255, 220, 0});
		XSetLineAttributes(dpy, g, 3, LineSolid, CapRound, JoinRound);
		XDrawLine(dpy, d, g, x + 17, y + 6, x + 10, y + 17);
		break;
	case A_CLOSE:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapRound, JoinRound);
		XDrawLine(dpy, d, g, x + 5, y + 5, x + 15, y + 15);
		XDrawLine(dpy, d, g, x + 15, y + 5, x + 5, y + 15);
		break;
	}
	XSetLineAttributes(dpy, g, 0, LineSolid, CapButt, JoinMiter);
}

static void tooltip(Surface *s, int x, int y, const char *t, int above)
{
	BFont *f = ui_font(0);
	int w = font_width(f, t, -1) + 8, h = font_height(f) + 4;
	x = clampi(x, 2, SW - w - 2);
	y = above ? y - h - 3 : y + 3;
	y = clampi(y, 2, SH - h - 2);
	fill(s->pm, x, y, w, h, (RGB){255, 255, 225});
	XSetForeground(dpy, draw_gc(), pixel(C_TEXT));
	XDrawRectangle(dpy, s->pm, draw_gc(), x, y, (unsigned)w - 1, (unsigned)h - 1);
	font_draw(f, s, x + 4, y + 2 + font_ascent(f), C_TEXT, t, -1);
}

static void draw_bar(Surface *s)
{
	Rect b = bar_rect();
	fill(s->pm, b.x, b.y, b.w, b.h, C_FACE);
	bevel(s->pm, b.x, b.y, b.w, b.h, BEVEL_RAISED);
	for (int i = 0; i < NBAR; i++) {
		Rect r = button_rect(i);
		if (bar[i].id == A_SEP) {
			int sx = r.x + SEP_W / 2;
			line(s->pm, sx - 1, r.y + 2, sx - 1, r.y + BTN - 3, C_SHADOW);
			line(s->pm, sx, r.y + 2, sx, r.y + BTN - 3, C_HILIGHT);
			continue;
		}
		int on = bar[i].id == tool, down = (pressed_bar == i && hover_bar == i) || on;
		int dis = (bar[i].id == A_UNDO && !nundo) || (bar[i].id == A_REDO && !nredo);
		if (on)
			dither(s->pm, r.x + 1, r.y + 1, r.w - 2, r.h - 2);
		if (down)
			bevel(s->pm, r.x, r.y, r.w, r.h, BEVEL_THIN_IN);
		else if (hover_bar == i && !dis)
			bevel(s->pm, r.x, r.y, r.w, r.h, BEVEL_THIN_OUT);
		int ix = r.x + 4 + down, iy = r.y + 4 + down;
		if (bar[i].id == A_COLOR) {
			fill(s->pm, ix + 1, iy + 1, 18, 18, rgb(color));
			bevel(s->pm, ix, iy, 20, 20, BEVEL_THIN_IN);
		} else if (bar[i].id == T_TEXT) {
			BFont *f = font_px(18, 1);
			font_draw(f, s, ix + 10 - font_width(f, "A", -1) / 2, iy + 10 - font_height(f) / 2 + font_ascent(f), C_TEXT,
			          "A", -1);
		} else if (bar[i].id == T_COUNTER) {
			icon(s->pm, T_COUNTER, ix, iy);
			BFont *f = font_px(11, 1);
			font_draw(f, s, ix + 10 - font_width(f, "1", -1) / 2, iy + 10 - font_height(f) / 2 + font_ascent(f),
			          (RGB){255, 255, 255}, "1", -1);
		} else
			icon(s->pm, bar[i].id, ix, iy);
		if (dis) {   /* (greyed: the face's colour over half of it) */
			for (int yy = r.y + 3; yy < r.y + r.h - 3; yy++)
				for (int xx = r.x + 3 + (yy & 1); xx < r.x + r.w - 3; xx += 2)
					fill(s->pm, xx, yy, 1, 1, C_FACE);
		}
	}
	if (hover_bar >= 0 && hover_bar < NBAR && bar[hover_bar].id != A_SEP && !palette_open) {
		Rect r = button_rect(hover_bar);
		char t[128];
		const char *k = bar[hover_bar].key;
		if (k)
			snprintf(t, sizeof t, "%s (%s)", _(bar[hover_bar].name), k);
		else
			snprintf(t, sizeof t, "%s", _(bar[hover_bar].name));
		tooltip(s, r.x, b.y < sel.y ? b.y + b.h : b.y, t, b.y >= sel.y);
	}
}

static Rect palette_rect(void)
{
	Rect r = {palette_x, palette_y, 8 * 22 + 6, 2 * 22 + 6};
	r.x = clampi(r.x, 2, SW - r.w - 2);
	r.y = clampi(r.y, 2, SH - r.h - 2);
	return r;
}

static void draw_palette(Surface *s)
{
	Rect r = palette_rect();
	fill(s->pm, r.x, r.y, r.w, r.h, C_FACE);
	bevel(s->pm, r.x, r.y, r.w, r.h, BEVEL_RAISED);
	for (int i = 0; i < 16; i++) {
		int x = r.x + 3 + i % 8 * 22, y = r.y + 3 + i / 8 * 22;
		fill(s->pm, x + 2, y + 2, 18, 18, rgb(palette[i]));
		bevel(s->pm, x + 1, y + 1, 20, 20, palette[i] == color ? BEVEL_THIN_OUT : BEVEL_THIN_IN);
		if (palette[i] == color) {
			XSetForeground(dpy, draw_gc(), pixel(C_TEXT));
			XDrawRectangle(dpy, s->pm, draw_gc(), x, y, 21, 21);
		}
	}
}

/* ---------- drawing the screen ---------- */

static Surface buf;

static void dim(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	XRenderColor k = {0, 0, 0, 0x7800};   /* (premultiplied: black at 47%) */
	XRenderFillRectangle(dpy, PictOpOver, back_pic, &k, x, y, (unsigned)w, (unsigned)h);
}

static void handles_draw(Surface *s)
{
	int hx[3] = {sel.x, sel.x + sel.w / 2, sel.x + sel.w}, hy[3] = {sel.y, sel.y + sel.h / 2, sel.y + sel.h};
	for (int j = 0; j < 3; j++)
		for (int i = 0; i < 3; i++) {
			if (i == 1 && j == 1)
				continue;
			fill(s->pm, hx[i] - 4, hy[j] - 4, 8, 8, C_WINDOW);
			XSetForeground(dpy, draw_gc(), pixel(C_SELECT));
			XDrawRectangle(dpy, s->pm, draw_gc(), hx[i] - 4, hy[j] - 4, 7, 7);
		}
}

static void render(void)
{
	Surface *s = &buf;
	XCopyArea(dpy, base, back, gc, 0, 0, (unsigned)SW, (unsigned)SH, 0, 0);
	/* (the shape being drawn: on the picture a moment, its part put on the screen, then the picture as it was) */
	if ((drag == D_DRAW || typing) && cur.tool != T_SELECT) {
		Rect b = shape_box(&cur);
		Patch p;
		if (!patch_save(&p, shot, b.x, b.y, b.w, b.h)) {
			shape_draw(shot, &cur);
			img_upload(shot, dpy, back, gc, p.x, p.y, p.w, p.h);
			patch_swap(&p, shot);
			patch_free(&p);
		}
	}
	if (has_sel) {
		dim(0, 0, SW, sel.y);
		dim(0, sel.y + sel.h, SW, SH - sel.y - sel.h);
		dim(0, sel.y, sel.x, sel.h);
		dim(sel.x + sel.w, sel.y, SW - sel.x - sel.w, sel.h);
		XSetForeground(dpy, draw_gc(), pixel(C_SELECT));
		XDrawRectangle(dpy, s->pm, draw_gc(), sel.x - 1, sel.y - 1, (unsigned)sel.w + 1, (unsigned)sel.h + 1);
	} else {
		dim(0, 0, SW, SH);
		if (hover_win >= 0) {   /* (the window a click would choose) */
			Rect w = wins[hover_win];
			XSetForeground(dpy, draw_gc(), pixel(C_SELECT));
			XSetLineAttributes(dpy, draw_gc(), 3, LineSolid, CapButt, JoinMiter);
			XDrawRectangle(dpy, s->pm, draw_gc(), w.x + 1, w.y + 1, (unsigned)w.w - 3, (unsigned)w.h - 3);
			XSetLineAttributes(dpy, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
		}
	}
	if (typing) {   /* (the caret, after the last line) */
		BFont *f = font_px(text_size(cur.thick), 0);
		const char *st[64];
		int ln[64], n = text_lines(cur.text, st, ln, 64);
		int cx = (int)cur.x0 + 2 + font_width(f, st[n - 1], ln[n - 1]), cy = (int)cur.y0 + 2 + (n - 1) * font_height(f);
		fill(s->pm, cx + 1, cy, 2, font_height(f), rgb(cur.color));
		XSetForeground(dpy, draw_gc(), pixel(C_SHADOW));
		Rect b = shape_box(&cur);
		XDrawRectangle(dpy, s->pm, draw_gc(), b.x - 2, b.y - 2, (unsigned)b.w + 3, (unsigned)b.h + 3);
	}
	if (has_sel) {
		char t[64];
		snprintf(t, sizeof t, "%d \xc3\x97 %d", sel.w, sel.h);
		BFont *f = ui_font(0);
		int w = font_width(f, t, -1) + 10, h = font_height(f) + 6, x = sel.x, y = sel.y - h - 4;
		if (y < 2)
			y = sel.y + 4, x = sel.x + 4;
		fill(s->pm, x, y, w, h, (RGB){32, 32, 32});
		font_draw(f, s, x + 5, y + 3 + font_ascent(f), (RGB){255, 255, 255}, t, -1);
		if (drag != D_NEWSEL)
			handles_draw(s);
		if (drag != D_NEWSEL && drag != D_DRAW)
			draw_bar(s);
	} else {
		const char *t = _("Drag to choose an area, or click a window. Esc cancels.");
		BFont *f = ui_font(1);
		int w = font_width(f, t, -1) + 24, h = font_height(f) + 14, x = SW / 2 - w / 2, y = 40;
		fill(s->pm, x, y, w, h, (RGB){32, 32, 32});
		font_draw(f, s, x + 12, y + 7 + font_ascent(f), (RGB){255, 255, 255}, t, -1);
	}
	if (palette_open)
		draw_palette(s);
	if (show_size && tool != T_SELECT) {   /* (the thickness: a circle that size at the pointer) */
		int r = tool == T_MARKER ? marker_w(thick) / 2 : tool == T_TEXT ? text_size(thick) / 2
		        : tool == T_COUNTER ? counter_r(thick) : thick / 2 + 1;
		XSetForeground(dpy, draw_gc(), pixel(rgb(color)));
		XDrawArc(dpy, s->pm, draw_gc(), size_x - r, size_y - r, (unsigned)r * 2, (unsigned)r * 2, 0, 360 * 64);
		char t[32];
		snprintf(t, sizeof t, "%d", thick);
		tooltip(s, size_x + r + 4, size_y, t, 0);
	}
	XCopyArea(dpy, back, ov, gc, 0, 0, (unsigned)SW, (unsigned)SH, 0, 0);
}

/* ---------- the pointer ---------- */

static int handle_at(int x, int y)   /* 0 top-left, then clockwise: 1 top ... 7 left; -1 none */
{
	if (!has_sel)
		return -1;
	int hx[3] = {sel.x, sel.x + sel.w / 2, sel.x + sel.w}, hy[3] = {sel.y, sel.y + sel.h / 2, sel.y + sel.h};
	static const int which[3][3] = {{0, 7, 6}, {1, -1, 5}, {2, 3, 4}};
	for (int j = 0; j < 3; j++)
		for (int i = 0; i < 3; i++)
			if (which[i][j] >= 0 && abs(x - hx[i]) <= 6 && abs(y - hy[j]) <= 6)
				return which[i][j];
	/* (the edges themselves, between the handles) */
	if (y > sel.y && y < sel.y + sel.h) {
		if (abs(x - sel.x) <= 3)
			return 7;
		if (abs(x - sel.x - sel.w) <= 3)
			return 3;
	}
	if (x > sel.x && x < sel.x + sel.w) {
		if (abs(y - sel.y) <= 3)
			return 1;
		if (abs(y - sel.y - sel.h) <= 3)
			return 5;
	}
	return -1;
}

static void set_cursor(int x, int y)
{
	int k = 0;   /* 0 cross, 1 arrow, 2 move, 3 text, 4 nwse, 5 nesw, 6 ns, 7 ew */
	int h = drag == D_HANDLE ? drag_handle : drag ? -1 : handle_at(x, y);
	if (palette_open || bar_at(x, y) >= 0)
		k = 1;
	else if (h >= 0)
		k = (int[]){4, 6, 5, 7, 4, 6, 5, 7}[h];
	else if (drag == D_MOVESEL || (!drag && has_sel && tool == T_SELECT && in_rect(sel, x, y)))
		k = 2;
	else if (tool == T_TEXT && has_sel)
		k = 3;
	XDefineCursor(dpy, ov, cursors[k]);
}

static void pick_window(int x, int y)
{
	hover_win = -1;
	for (int i = 0; i < nwins; i++)
		if (in_rect(wins[i], x, y)) {
			hover_win = i;
			return;
		}
}

/* Shift: lines at 45 degrees, squares and circles */
static void constrain(Shape *s, unsigned state)
{
	if (!(state & ShiftMask))
		return;
	float dx = s->x1 - s->x0, dy = s->y1 - s->y0;
	if (s->tool == T_LINE || s->tool == T_ARROW) {
		float a = atan2f(dy, dx), len = sqrtf(dx * dx + dy * dy);
		a = roundf(a / (float)(M_PI / 4)) * (float)(M_PI / 4);
		s->x1 = s->x0 + cosf(a) * len, s->y1 = s->y0 + sinf(a) * len;
	} else if (s->tool == T_RECT || s->tool == T_ELLIPSE || s->tool == T_PIXELATE) {
		float m = fmaxf(fabsf(dx), fabsf(dy));
		s->x1 = s->x0 + (dx < 0 ? -m : m), s->y1 = s->y0 + (dy < 0 ? -m : m);
	}
}

static void text_commit(void)
{
	if (!typing)
		return;
	typing = 0;
	if (cur.text[0])
		commit(&cur);
	cur.text[0] = 0;
}

static void start_shape(int x, int y)
{
	shape_free(&cur);
	memset(&cur, 0, sizeof cur);
	cur.tool = tool, cur.color = color, cur.thick = thick;
	cur.x0 = cur.x1 = (float)x + 0.5f, cur.y0 = cur.y1 = (float)y + 0.5f;
	cur.number = counter;
	if (tool == T_PENCIL || tool == T_MARKER)
		shape_point(&cur, cur.x0, cur.y0);
}

static int act(int id);

/* what a press does; what the editor is to end with, or -1 */
static int press(XButtonEvent *e)
{
	int x = e->x, y = e->y;
	show_size = 0;
	if (e->button == Button4 || e->button == Button5) {   /* (the thickness) */
		thick = clampi(thick + (e->button == Button4 ? 1 : -1), 1, 30);
		if (typing)
			cur.thick = thick;
		show_size = 1, size_x = x, size_y = y;
		return -1;
	}
	if (palette_open) {
		Rect r = palette_rect();
		if (in_rect(r, x, y)) {
			int i = (y - r.y - 3) / 22 * 8 + (x - r.x - 3) / 22;
			if (i >= 0 && i < 16 && x >= r.x + 3 && y >= r.y + 3) {
				color = palette[i];
				if (typing)
					cur.color = color;
			}
		}
		palette_open = 0;
		return -1;
	}
	if (e->button == Button3) {   /* (the palette, where the pointer is) */
		palette_open = 1, palette_x = x - 10, palette_y = y - 10;
		return -1;
	}
	if (e->button != Button1)
		return -1;
	int b = bar_at(x, y);
	if (b >= 0) {
		pressed_bar = b < NBAR ? b : -1;
		return -1;
	}
	if (typing) {   /* (a click elsewhere: the text is done) */
		text_commit();
		if (tool == T_TEXT)
			return -1;
	}
	int h = handle_at(x, y);
	drag_x = x, drag_y = y, moved = 0, drag_sel = sel;
	if (h >= 0) {
		drag = D_HANDLE, drag_handle = h;
		return -1;
	}
	if (!has_sel || tool == T_SELECT) {
		if (has_sel && in_rect(sel, x, y)) {
			if (e->time - last_click < 400)   /* (a double-click on it: copied) */
				return act(A_COPY);
			last_click = e->time;
			drag = D_MOVESEL;
		} else
			drag = D_NEWSEL;
		return -1;
	}
	start_shape(x, y);
	if (tool == T_COUNTER) {
		commit(&cur);
		return -1;
	}
	if (tool == T_TEXT) {
		BFont *f = font_px(text_size(thick), 0);
		cur.y0 = cur.y1 = (float)(y - font_height(f) / 2 - 2);
		cur.x0 = cur.x1 = (float)x;
		typing = 1;
		return -1;
	}
	drag = D_DRAW;
	return -1;
}

static void motion(XMotionEvent *e)
{
	int x = e->x, y = e->y, dx = x - drag_x, dy = y - drag_y;
	if (abs(dx) > 2 || abs(dy) > 2)
		moved = 1;
	if (show_size && (abs(x - size_x) > 24 || abs(y - size_y) > 24))
		show_size = 0;
	switch (drag) {
	case D_NONE:
		hover_bar = bar_at(x, y);
		if (!has_sel)
			pick_window(x, y);
		break;
	case D_NEWSEL:
		if (moved) {
			sel = norm(clampi(drag_x, 0, SW), clampi(drag_y, 0, SH), clampi(x, 0, SW), clampi(y, 0, SH));
			has_sel = sel.w > 0 && sel.h > 0;
		}
		break;
	case D_MOVESEL:
		sel.x = clampi(drag_sel.x + dx, 0, SW - sel.w);
		sel.y = clampi(drag_sel.y + dy, 0, SH - sel.h);
		break;
	case D_HANDLE: {
		int l = drag_sel.x, t = drag_sel.y, r = drag_sel.x + drag_sel.w, b = drag_sel.y + drag_sel.h;
		int hx = drag_handle == 0 || drag_handle == 6 || drag_handle == 7 ? -1
		         : drag_handle == 2 || drag_handle == 3 || drag_handle == 4 ? 1 : 0;
		int hy = drag_handle <= 2 ? -1 : drag_handle >= 4 && drag_handle <= 6 ? 1 : 0;
		if (hx < 0) l += dx;
		if (hx > 0) r += dx;
		if (hy < 0) t += dy;
		if (hy > 0) b += dy;
		Rect n = norm(clampi(l, 0, SW), clampi(t, 0, SH), clampi(r, 0, SW), clampi(b, 0, SH));
		if (n.w >= 1 && n.h >= 1)
			sel = n;
		break;
	}
	case D_DRAW:
		if (cur.tool == T_PENCIL || cur.tool == T_MARKER)
			shape_point(&cur, (float)x + 0.5f, (float)y + 0.5f);
		cur.x1 = (float)x + 0.5f, cur.y1 = (float)y + 0.5f;
		constrain(&cur, e->state);
		break;
	}
	set_cursor(x, y);
}

static int release(XButtonEvent *e)
{
	if (e->button != Button1)
		return -1;
	int x = e->x, y = e->y;
	if (pressed_bar >= 0) {
		int b = pressed_bar;
		pressed_bar = -1;
		if (bar_at(x, y) == b)
			return act(bar[b].id);
		return -1;
	}
	switch (drag) {
	case D_NEWSEL:
		if (!moved) {   /* (a click: the window under it, else the whole screen) */
			pick_window(x, y);
			sel = hover_win >= 0 ? wins[hover_win] : (Rect){0, 0, SW, SH};
			has_sel = 1;
			hover_win = -1;
		}
		break;
	case D_DRAW:
		if (cur.tool == T_PIXELATE || cur.tool == T_RECT || cur.tool == T_ELLIPSE) {
			if (fabsf(cur.x1 - cur.x0) < 2 && fabsf(cur.y1 - cur.y0) < 2)
				break;   /* (nothing to speak of) */
		}
		commit(&cur);
		break;
	}
	drag = D_NONE;
	shape_free(&cur);
	set_cursor(x, y);
	return -1;
}

/* ---------- the keyboard ---------- */

static void text_key(XKeyEvent *e, KeySym sym)
{
	if (sym == XK_Escape) {
		typing = 0;
		cur.text[0] = 0;
		return;
	}
	if (sym == XK_Return || sym == XK_KP_Enter) {
		if (e->state & ShiftMask) {
			size_t n = strlen(cur.text);
			if (n + 1 < sizeof cur.text)
				cur.text[n] = '\n', cur.text[n + 1] = 0;
		} else
			text_commit();
		return;
	}
	if (sym == XK_BackSpace) {
		size_t n = strlen(cur.text);
		while (n && (cur.text[n - 1] & 0xc0) == 0x80)   /* (a whole character) */
			n--;
		if (n)
			n--;
		cur.text[n] = 0;
		return;
	}
	char t[512];
	int n;
	if (ic) {
		Status st;
		n = Xutf8LookupString(ic, e, t, sizeof t - 1, NULL, &st);
		if (st != XLookupChars && st != XLookupBoth)
			n = 0;
	} else {
		char l[16];
		int k = XLookupString(e, l, sizeof l, NULL, NULL);
		n = 0;
		for (int i = 0; i < k && n < 60; i++) {   /* (Latin-1 to UTF-8) */
			unsigned char c = (unsigned char)l[i];
			if (c < 0x80)
				t[n++] = (char)c;
			else
				t[n++] = (char)(0xc0 | c >> 6), t[n++] = (char)(0x80 | (c & 0x3f));
		}
	}
	t[n > 0 ? n : 0] = 0;
	if (n > 0 && (unsigned char)t[0] >= 0x20 && strlen(cur.text) + (size_t)n < sizeof cur.text)
		strcat(cur.text, t);
}

static int key(XKeyEvent *e)
{
	KeySym sym = XLookupKeysym(e, 0);
	if (ic && XFilterEvent((XEvent *)e, None))
		return -1;
	if (typing) {
		text_key(e, sym);
		return -1;
	}
	int ctrl = e->state & ControlMask, shift = e->state & ShiftMask;
	if (sym == XK_Escape) {
		if (palette_open) {
			palette_open = 0;
			return -1;
		}
		return DONE_CANCEL;
	}
	if (ctrl) {
		switch (sym) {
		case XK_c: case XK_Insert: return act(A_COPY);
		case XK_s: return shift ? (has_sel ? DONE_SAVE_AS : -1) : act(A_SAVE);
		case XK_z: return act(shift ? A_REDO : A_UNDO);
		case XK_y: return act(A_REDO);
		case XK_a:
			sel = (Rect){0, 0, SW, SH};
			has_sel = 1;
			return -1;
		}
		return -1;
	}
	if ((sym == XK_Return || sym == XK_KP_Enter) && has_sel)
		return act(A_COPY);
	if (has_sel && (sym == XK_Left || sym == XK_Right || sym == XK_Up || sym == XK_Down)) {   /* (Shift: its size) */
		int dx = sym == XK_Left ? -1 : sym == XK_Right ? 1 : 0, dy = sym == XK_Up ? -1 : sym == XK_Down ? 1 : 0;
		if (shift) {
			sel.w = clampi(sel.w + dx, 1, SW - sel.x);
			sel.h = clampi(sel.h + dy, 1, SH - sel.y);
		} else {
			sel.x = clampi(sel.x + dx, 0, SW - sel.w);
			sel.y = clampi(sel.y + dy, 0, SH - sel.h);
		}
		return -1;
	}
	if (!has_sel || (e->state & Mod1Mask))
		return -1;
	switch (sym) {   /* (the tools' letters) */
	case XK_s: return act(T_SELECT);
	case XK_p: return act(T_PENCIL);
	case XK_l: return act(T_LINE);
	case XK_a: return act(T_ARROW);
	case XK_r: return act(T_RECT);
	case XK_e: return act(T_ELLIPSE);
	case XK_m: return act(T_MARKER);
	case XK_t: return act(T_TEXT);
	case XK_b: return act(T_PIXELATE);
	case XK_n: return act(T_COUNTER);
	}
	return -1;
}

/* a toolbar button, or its key: a tool chosen, or what to do */
static int act(int id)
{
	if (id < NTOOLS) {
		text_commit();
		tool = id;
		return -1;
	}
	switch (id) {
	case A_COLOR: {
		Rect r = button_rect(0), b = bar_rect();
		for (int i = 0; i < NBAR; i++)
			if (bar[i].id == A_COLOR)
				r = button_rect(i);
		palette_open = 1;
		palette_x = r.x;
		palette_y = b.y > sel.y ? b.y + b.h + 2 : b.y - (2 * 22 + 6) - 2;
		return -1;
	}
	case A_UNDO:
		text_commit();
		step_back(undo, &nundo, redo, &nredo, -1);
		return -1;
	case A_REDO:
		step_back(redo, &nredo, undo, &nundo, 1);
		return -1;
	case A_COPY: text_commit(); return has_sel ? DONE_COPY : -1;
	case A_SAVE: text_commit(); return has_sel ? DONE_SAVE : -1;
	case A_PAINT: text_commit(); return has_sel ? DONE_PAINT : -1;
	case A_CLOSE: return DONE_CANCEL;
	}
	return -1;
}

/* ---------- the windows on the screen, top first (a click chooses one) ---------- */

static void list_windows(void)
{
	Window r, p, *kids = NULL;
	unsigned n = 0;
	nwins = 0;
	if (!XQueryTree(dpy, DefaultRootWindow(dpy), &r, &p, &kids, &n))
		return;
	for (int i = (int)n - 1; i >= 0 && nwins < (int)(sizeof wins / sizeof *wins); i--) {
		XWindowAttributes a;
		if (kids[i] == ov || !XGetWindowAttributes(dpy, kids[i], &a) || a.map_state != IsViewable ||
		    a.class == InputOnly || a.width < 8 || a.height < 8)
			continue;
		Rect w = {a.x, a.y, a.width + 2 * a.border_width, a.height + 2 * a.border_width};
		/* (on the screen only) */
		int x1 = w.x + w.w, y1 = w.y + w.h;
		w.x = clampi(w.x, 0, SW), w.y = clampi(w.y, 0, SH);
		w.w = clampi(x1, 0, SW) - w.x, w.h = clampi(y1, 0, SH) - w.y;
		if (w.w >= 4 && w.h >= 4)
			wins[nwins++] = w;
	}
	if (kids)
		XFree(kids);
}

/* ---------- the loop ---------- */

static int quiet_error(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;
	return 0;
}

static int grab(void)
{
	/* Take input focus first so fullscreen games (Wine, SDL2, etc.) receive FocusOut and release any pointer grab. */
	for (int i = 0; i < 60; i++) {
		if (i % 10 == 0) {
			XRaiseWindow(dpy, ov);
			XSetInputFocus(dpy, ov, RevertToPointerRoot, CurrentTime);
			XSync(dpy, False);
		}
		if (XGrabPointer(dpy, ov, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
		                 GrabModeAsync, None, None, CurrentTime) == GrabSuccess &&
		    XGrabKeyboard(dpy, ov, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess)
			return 0;
		XUngrabPointer(dpy, CurrentTime);
		XUngrabKeyboard(dpy, CurrentTime);
		struct timespec ts = {0, 10 * 1000000L};
		nanosleep(&ts, NULL);
	}
	return -1;
}

int editor_run(Image *screen, int mode, int sx, int sy, int sw, int sh, Image *out)
{
	dpy = ui_display();
	shot = screen;
	/* (each screenshot starts afresh: only the tool, the colour and the thickness are kept from the last) */
	has_sel = 0, drag = D_NONE, typing = 0, palette_open = 0, counter = 1, show_size = 0;
	hover_win = hover_bar = pressed_bar = -1;
	last_click = 0;
	SW = screen->w, SH = screen->h;
	Window prev_focus = None;
	int prev_revert = RevertToPointerRoot;
	XGetInputFocus(dpy, &prev_focus, &prev_revert);
	int scr = DefaultScreen(dpy);
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;
	ov = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, (unsigned)SW, (unsigned)SH, 0, CopyFromParent, InputOutput,
	                   CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
	XStoreName(dpy, ov, "deskpad-screenshot");
	gc = XCreateGC(dpy, ov, 0, NULL);
	unsigned depth = (unsigned)DefaultDepth(dpy, scr);
	base = XCreatePixmap(dpy, ov, (unsigned)SW, (unsigned)SH, depth);
	img_upload(shot, dpy, base, gc, 0, 0, SW, SH);
	surface_ensure(&buf, SW, SH);
	back = buf.pm, back_pic = buf.pic;
	static const unsigned shapes[8] = {XC_crosshair, XC_left_ptr, XC_fleur, XC_xterm, XC_bottom_right_corner,
	                                   XC_bottom_left_corner, XC_sb_v_double_arrow, XC_sb_h_double_arrow};
	for (int i = 0; i < 8; i++)
		cursors[i] = XCreateFontCursor(dpy, shapes[i]);
	XDefineCursor(dpy, ov, cursors[0]);
	XIM im = XOpenIM(dpy, NULL, NULL, NULL);
	XIMCallback gone = {NULL, im_lost};
	if (im)
		XSetIMValues(im, XNDestroyCallback, &gone, NULL);
	if (im)
		ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, ov, XNFocusWindow, ov,
		               NULL);
	list_windows();
	if (mode != SHOT_REGION && sw > 0 && sh > 0) {
		sel = (Rect){sx, sy, sw, sh};
		has_sel = 1;
	}
	XMapRaised(dpy, ov);
	render();
	XSync(dpy, False);
	int done = grab() ? DONE_GRAB_FAILED : -1;
	if (ic)
		XSetICFocus(ic);
	while (done < 0) {
		XEvent e;
		XNextEvent(dpy, &e);
		if (clip_event(&e))
			continue;
		if (e.type == MotionNotify)   /* (only the last of a run of them) */
			while (XCheckTypedWindowEvent(dpy, ov, MotionNotify, &e))
				;
		switch (e.type) {
		case ButtonPress: done = press(&e.xbutton); break;
		case ButtonRelease: done = release(&e.xbutton); break;
		case MotionNotify: motion(&e.xmotion); break;
		case KeyPress: done = key(&e.xkey); break;
		case Expose: break;
		default: continue;
		}
		if (done < 0 && !XPending(dpy))
			render();
	}
	text_commit();
	if (done != DONE_CANCEL && done != DONE_GRAB_FAILED && has_sel && img_crop(out, shot, sel.x, sel.y, sel.w, sel.h))
		done = DONE_CANCEL;
	XUngrabKeyboard(dpy, CurrentTime);
	XUngrabPointer(dpy, CurrentTime);
	if (ic)
		XDestroyIC(ic), ic = NULL;
	if (im)
		XCloseIM(im);
	XDestroyWindow(dpy, ov);
	if (prev_focus != None && prev_focus != PointerRoot && prev_focus != ov) {
		int (*old)(Display *, XErrorEvent *) = XSetErrorHandler(quiet_error);
		XSetInputFocus(dpy, prev_focus, prev_revert, CurrentTime);
		XSync(dpy, False);
		XSetErrorHandler(old);
	}
	XFreePixmap(dpy, base);
	XFreeGC(dpy, gc);
	surface_free(&buf);
	for (int i = 0; i < 8; i++)
		XFreeCursor(dpy, cursors[i]);
	steps_clear(undo, &nundo);
	steps_clear(redo, &nredo);
	shape_free(&cur);
	XSync(dpy, False);
	return done;
}

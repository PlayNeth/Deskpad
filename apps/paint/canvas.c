/* Paint's canvas: the picture, zoomed, on the grey of the window; and its tools, as Windows 2000's worked. The left
 * button draws in the foreground colour, the right one in the background colour. Every change is a step to undo:
 * the picture is copied as a step starts, and the part it changed is kept from that copy when it ends. A shape
 * being drawn is drawn on the picture and taken off again each time it moves (the copy's part put back). A
 * selection lifted off the picture floats over it until it's put down. */
#define _GNU_SOURCE
#include "paint.h"
#include "clip.h"
#include "i18n.h"
#include "imgio.h"
#include "util.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <emmintrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAD 3          /* (the picture's distance from the canvas's corner) */
#define SB UI_SCROLL_W
#define HANDLE 3       /* (the picture's and a selection's handles: squares this size) */
#define MAX_STEPS 50

typedef struct { int x, y, w, h; } Rect;

typedef struct {
	Patch p;               /* (a part of the picture as it was) */
	Image whole;           /* (or all of it: the size changed) */
} Step;

static Widget *cw;
static Pixmap img_pm;
static Picture img_pic;
static int pm_w, pm_h;
static UiBar vb, hb;
static int scroll_x, scroll_y, bar_held, vb_on, hb_on;
static Step undo[MAX_STEPS], redo[MAX_STEPS];
static int nundo, nredo;
static void (*on_change)(void), (*on_pick)(void);

/* the step in progress */
static int op;                 /* (one is in progress) */
static Image before;           /* (the picture as it started) */
static Image cut;              /* (a selection lifted: the picture with the hole it left) */
static Image *base;            /* (what a moving shape is taken off back to: before, or cut) */
static Rect dirty, shown;      /* (the part changed so far; the part a shape now covers) */

/* the pointer */
static int drag, btn, px0, py0, px1, py1, last_x, last_y, mouse_x = -1, mouse_y = -1, shift;
enum { D_NONE, D_TOOL, D_SEL_NEW, D_SEL_MOVE, D_SEL_SIZE, D_CANVAS, D_FREE };
static int size_handle, size_w, size_h;

/* the curve and the polygon: several presses make one */
static int stage;
static float cx[4], cy[4];
static int *poly, npoly, cpoly;
static Time last_press;

/* the selection */
static int sel_on, sel_float;
static Rect sel;
static Image sel_img, sel_orig;
static uint8_t *sel_mask;      /* (free-form: which of sel_orig's pixels are in it; NULL: all) */
static Rect drag_sel;

/* the text tool */
static int text_on;
static Rect text_box;
static char text[4096];
static BFont *text_font;

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static Rect norm(int x0, int y0, int x1, int y1)   /* (corners included: inclusive pixels) */
{
	return (Rect){imin(x0, x1), imin(y0, y1), abs(x1 - x0) + 1, abs(y1 - y0) + 1};
}

static Rect join(Rect a, Rect b)
{
	if (a.w <= 0 || a.h <= 0)
		return b;
	if (b.w <= 0 || b.h <= 0)
		return a;
	int x0 = imin(a.x, b.x), y0 = imin(a.y, b.y), x1 = imax(a.x + a.w, b.x + b.w), y1 = imax(a.y + a.h, b.y + b.h);
	return (Rect){x0, y0, x1 - x0, y1 - y0};
}

static Rect grow(Rect r, int m)
{
	return (Rect){r.x - m, r.y - m, r.w + 2 * m, r.h + 2 * m};
}

static void changed(void)
{
	if (on_change)
		on_change();
}

/* ---------- the picture on the screen ---------- */

static void pm_ensure(void)
{
	Display *d = ui_display();
	if (img_pm && pm_w == P.img.w && pm_h == P.img.h)
		return;
	if (img_pic)
		XRenderFreePicture(d, img_pic);
	if (img_pm)
		XFreePixmap(d, img_pm);
	pm_w = P.img.w, pm_h = P.img.h;
	img_pm = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)pm_w, (unsigned)pm_h, (unsigned)DefaultDepth(d, DefaultScreen(d)));
	img_pic = XRenderCreatePicture(d, img_pm, XRenderFindVisualFormat(d, DefaultVisual(d, DefaultScreen(d))), 0, NULL);
	img_upload(&P.img, d, img_pm, draw_gc(), 0, 0, pm_w, pm_h);
}

static void upload(Rect r)
{
	pm_ensure();
	draw_scratch_begin();
	img_upload(&P.img, ui_display(), img_pm, draw_gc(), r.x, r.y, r.w, r.h);
	draw_scratch_end();
	ui_damage(cw);
}

/* where the picture starts on the screen */
static void origin(int *ox, int *oy)
{
	*ox = cw->x + 2 + PAD - scroll_x;
	*oy = cw->y + 2 + PAD - scroll_y;
}

static void to_image(int sx, int sy, int *ix, int *iy)
{
	int ox, oy;
	origin(&ox, &oy);
	*ix = (int)floorf((float)(sx - ox) / (float)P.zoom);
	*iy = (int)floorf((float)(sy - oy) / (float)P.zoom);
}

/* ---------- steps ---------- */

static void step_free(Step *s)
{
	patch_free(&s->p);
	img_free(&s->whole);
}

static void steps_clear(Step *v, int *n)
{
	for (int i = 0; i < *n; i++)
		step_free(&v[i]);
	*n = 0;
}

static void push_undo(Step s)
{
	if (nundo == MAX_STEPS) {
		step_free(&undo[0]);
		memmove(undo, undo + 1, sizeof *undo * (MAX_STEPS - 1));
		nundo--;
	}
	undo[nundo++] = s;
	steps_clear(redo, &nredo);
	P.modified = 1;
}

static void op_begin(void)
{
	if (op)
		return;
	img_free(&before);
	if (img_copy(&before, &P.img))
		return;
	op = 1;
	base = &before;
	dirty = shown = (Rect){0, 0, 0, 0};
}

/* the part a shape covered put back as it was (from base) */
static void take_off(void)
{
	if (shown.w <= 0)
		return;
	Rect r = shown;
	int x0 = imax(r.x, 0), y0 = imax(r.y, 0), x1 = imin(r.x + r.w, P.img.w), y1 = imin(r.y + r.h, P.img.h);
	for (int y = y0; y < y1; y++)
		memcpy(P.img.px + (size_t)y * (size_t)P.img.w + x0, base->px + (size_t)y * (size_t)base->w + x0,
		       (size_t)(x1 - x0) * 4);
	shown = (Rect){0, 0, 0, 0};
}

static void op_commit(void)
{
	if (!op)
		return;
	op = 0;
	Rect r = grow(join(dirty, shown), 1);
	shown = (Rect){0, 0, 0, 0};
	Step s = {0};
	if (r.w > 0 && !patch_save(&s.p, &before, r.x, r.y, r.w, r.h))
		push_undo(s);
	img_free(&cut);
	if (r.w > 0)
		upload(r);   /* (what was last drawn, shown) */
	changed();
}

static void op_cancel(void)
{
	if (!op)
		return;
	op = 0;
	Rect r = join(dirty, shown);
	if (before.px && before.w == P.img.w && before.h == P.img.h)
		memcpy(P.img.px, before.px, (size_t)P.img.w * (size_t)P.img.h * 4);
	img_free(&cut);
	shown = (Rect){0, 0, 0, 0};
	upload(grow(r, 1));
}

/* a change of the whole picture (its size, or all of it): the old one kept */
static void whole_step(Image *now)
{
	canvas_finish();
	Step s = {0};
	s.whole = P.img;
	P.img = *now;
	push_undo(s);
	canvas_changed();
}

static void apply_step(Step *s)
{
	if (s->whole.px) {   /* (the pictures change places) */
		Image t = P.img;
		P.img = s->whole;
		s->whole = t;
		canvas_changed();
	} else {
		patch_swap(&s->p, &P.img);
		upload((Rect){s->p.x, s->p.y, s->p.w, s->p.h});
	}
}

void canvas_undo(void)
{
	canvas_finish();
	if (!nundo)
		return;
	Step s = undo[--nundo];
	apply_step(&s);
	redo[nredo++] = s;
	P.modified = 1;
	changed();
}

void canvas_redo(void)
{
	canvas_finish();
	if (!nredo)
		return;
	Step s = redo[--nredo];
	apply_step(&s);
	undo[nundo++] = s;
	P.modified = 1;
	changed();
}

int canvas_can_undo(void) { return nundo > 0 || op; }
int canvas_can_redo(void) { return nredo > 0; }

/* ---------- drawing tools ---------- */

static Cover cover_for(Rect r)
{
	Cover c = {0};
	/* (only the part on the picture: a shape reaching far off it needs no more than that) */
	int x0 = imax(r.x, 0), y0 = imax(r.y, 0), x1 = imin(r.x + r.w, P.img.w), y1 = imin(r.y + r.h, P.img.h);
	cover_init(&c, x0, y0, x1 - x0, y1 - y0);
	return c;
}

static void paint_cover(Cover *c, uint32_t color)
{
	img_paint(&P.img, c, color, 255, PAINT_NORMAL);
	cover_free(c);
}

static uint32_t color_of(int button) { return button == Button3 ? P.bg : P.fg; }
static uint32_t other_of(int button) { return button == Button3 ? P.fg : P.bg; }

/* a brush's mark at (x, y): round, square, / or \, in three sizes */
static void brush_at(int x, int y, uint32_t color)
{
	static const int sizes[12] = {7, 4, 1, 8, 5, 2, 8, 5, 2, 8, 5, 2};
	int shape = P.brush / 3, s = sizes[P.brush % 12];
	Rect r = {x - s, y - s, 2 * s + 1, 2 * s + 1};
	if (shape == 1)
		img_fill_rect(&P.img, x - s / 2, y - s / 2, s, s, color);
	else {
		Cover c = cover_for(r);
		if (shape == 0)
			cover_ellipse(&c, (float)x - s / 2.0f + 0.5f, (float)y - s / 2.0f + 0.5f, (float)x + s / 2.0f + 0.5f,
			              (float)y + s / 2.0f + 0.5f, 0, 0);
		else if (shape == 2)
			cover_pixel_line(&c, x - s / 2, y + s / 2, x + (s - 1) / 2, y - (s - 1) / 2);
		else
			cover_pixel_line(&c, x - s / 2, y - s / 2, x + (s - 1) / 2, y + (s - 1) / 2);
		paint_cover(&c, color);
	}
	dirty = join(dirty, r);
}

static void eraser_at(int x, int y, int button)
{
	static const int sizes[4] = {4, 6, 8, 10};
	int s = sizes[P.eraser & 3];
	Rect r = {x - s / 2, y - s / 2, s, s};
	if (button == Button3) {   /* (the colour eraser: the foreground colour made background) */
		for (int yy = imax(r.y, 0); yy < imin(r.y + r.h, P.img.h); yy++)
			for (int xx = imax(r.x, 0); xx < imin(r.x + r.w, P.img.w); xx++) {
				uint32_t *p = &P.img.px[(size_t)yy * (size_t)P.img.w + xx];
				if ((*p & 0xffffff) == (P.fg & 0xffffff))
					*p = P.bg | 0xff000000;
			}
	} else
		img_fill_rect(&P.img, r.x, r.y, r.w, r.h, P.bg | 0xff000000);
	dirty = join(dirty, r);
}

/* each step of a line: a mark (the pencil's pixels, the brush's, the eraser's square) */
static void along(int x0, int y0, int x1, int y1, void (*mark)(int x, int y))
{
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
	for (;;) {
		mark(x0, y0);
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = 2 * err;
		if (e2 >= dy)
			err += dy, x0 += sx;
		if (e2 <= dx)
			err += dx, y0 += sy;
	}
}

static void pencil_mark(int x, int y)
{
	if (x >= 0 && y >= 0 && x < P.img.w && y < P.img.h)
		P.img.px[(size_t)y * (size_t)P.img.w + x] = color_of(btn) | 0xff000000;
	dirty = join(dirty, (Rect){x, y, 1, 1});
}

static void brush_mark(int x, int y) { brush_at(x, y, color_of(btn)); }
static void eraser_mark(int x, int y) { eraser_at(x, y, btn); }

static void spray(void *arg)
{
	(void)arg;
	if (drag != D_TOOL || P.tool != T_AIRBRUSH)
		return;
	static const int radii[3] = {4, 8, 12};
	int r = radii[P.spray % 3], n = r * 2;
	uint32_t c = color_of(btn) | 0xff000000;
	for (int i = 0; i < n; i++) {
		int dx = rand() % (2 * r + 1) - r, dy = rand() % (2 * r + 1) - r;
		if (dx * dx + dy * dy > r * r)
			continue;
		int x = last_x + dx, y = last_y + dy;
		if (x >= 0 && y >= 0 && x < P.img.w && y < P.img.h)
			P.img.px[(size_t)y * (size_t)P.img.w + x] = c;
	}
	Rect b = {last_x - r, last_y - r, 2 * r + 1, 2 * r + 1};
	dirty = join(dirty, b);
	upload(b);
	ui_timer(30, spray, NULL);
}

/* a line (one pixel: exactly the pixels Bresenham's line has; wider: a round-ended stroke) */
static void line_shape(float x0, float y0, float x1, float y1, int w, uint32_t color)
{
	Rect r = grow(norm((int)x0, (int)y0, (int)x1, (int)y1), w + 1);
	Cover c = cover_for(r);
	if (w <= 1)
		cover_pixel_line(&c, (int)x0, (int)y0, (int)x1, (int)y1);
	else
		cover_line(&c, x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, (float)w, 0);
	paint_cover(&c, color);
	shown = join(shown, r);
}

/* rectangles, ellipses, rounded rectangles: the outline inside the box, then (as the option says) filled */
static void box_shape(int tool, Rect b, int button)
{
	int w = P.line_w;
	uint32_t line_c = color_of(button), fill_c = P.fill_style == 2 ? color_of(button) : other_of(button);
	float x0 = (float)b.x, y0 = (float)b.y, x1 = (float)(b.x + b.w), y1 = (float)(b.y + b.h);
	float rad = fminf(16, fminf((float)b.w, (float)b.h) / 2);
	shown = join(shown, grow(b, 1));
	if (P.fill_style > 0) {
		Cover c = cover_for(grow(b, 1));
		float in = P.fill_style == 1 ? (float)w : 0;
		if (tool == T_RECT)
			cover_rect(&c, x0 + in, y0 + in, x1 - in, y1 - in, 0, 0);
		else if (tool == T_ELLIPSE)
			cover_ellipse(&c, x0 + in, y0 + in, x1 - in, y1 - in, 0, 0);
		else
			cover_round_rect(&c, x0 + in, y0 + in, x1 - in, y1 - in, rad - in > 0 ? rad - in : 0, 0, 0);
		paint_cover(&c, fill_c);
	}
	if (P.fill_style == 2)
		return;
	Cover c = cover_for(grow(b, 1));
	float h = (float)w / 2;
	if (tool == T_RECT)
		cover_rect(&c, x0 + h, y0 + h, x1 - h, y1 - h, (float)w, 0);
	else if (tool == T_ELLIPSE)
		cover_ellipse(&c, x0 + h, y0 + h, x1 - h, y1 - h, (float)w, 0);
	else
		cover_round_rect(&c, x0 + h, y0 + h, x1 - h, y1 - h, rad - h, (float)w, 0);
	paint_cover(&c, line_c);
}

static void curve_shape(void)
{
	float px = cx[0], py = cy[0];
	for (int i = 1; i <= 64; i++) {
		float t = i / 64.0f, u = 1 - t;
		float x = u * u * u * cx[0] + 3 * u * u * t * cx[1] + 3 * u * t * t * cx[2] + t * t * t * cx[3];
		float y = u * u * u * cy[0] + 3 * u * u * t * cy[1] + 3 * u * t * t * cy[2] + t * t * t * cy[3];
		line_shape(roundf(px), roundf(py), roundf(x), roundf(y), P.line_w, color_of(btn));
		px = x, py = y;
	}
}

static void polygon_shape(int closed)
{
	uint32_t line_c = color_of(btn), fill_c = P.fill_style == 2 ? color_of(btn) : other_of(btn);
	if (closed && P.fill_style > 0 && npoly >= 3) {
		float *xy = malloc(sizeof *xy * 2 * (size_t)npoly);
		if (xy) {
			int x0 = poly[0], y0 = poly[1], x1 = x0, y1 = y0;
			for (int i = 0; i < npoly; i++) {
				xy[2 * i] = poly[2 * i] + 0.5f, xy[2 * i + 1] = poly[2 * i + 1] + 0.5f;
				x0 = imin(x0, poly[2 * i]), x1 = imax(x1, poly[2 * i]);
				y0 = imin(y0, poly[2 * i + 1]), y1 = imax(y1, poly[2 * i + 1]);
			}
			Rect r = grow(norm(x0, y0, x1, y1), 2);
			Cover c = cover_for(r);
			cover_polygon(&c, xy, npoly, 0);
			paint_cover(&c, fill_c);
			shown = join(shown, r);
			free(xy);
		}
	}
	if (closed && P.fill_style == 2)
		return;
	for (int i = 0; i + 1 < npoly + (closed ? 1 : 0); i++) {
		int j = (i + 1) % npoly;
		line_shape((float)poly[2 * i], (float)poly[2 * i + 1], (float)poly[2 * j], (float)poly[2 * j + 1], P.line_w, line_c);
	}
}

static void poly_add(int x, int y)
{
	if (npoly == cpoly) {
		int c = cpoly ? cpoly * 2 : 32;
		int *n = realloc(poly, sizeof *n * 2 * (size_t)c);
		if (!n)
			return;
		poly = n, cpoly = c;
	}
	poly[2 * npoly] = x, poly[2 * npoly + 1] = y;
	npoly++;
}

/* Shift: lines at 45 degrees, squares and circles */
static void constrain(int *x1, int *y1)
{
	if (!shift)
		return;
	int dx = *x1 - px0, dy = *y1 - py0;
	if (P.tool == T_LINE || P.tool == T_CURVE || P.tool == T_POLYGON) {
		if (abs(dx) > 2 * abs(dy))
			*y1 = py0;
		else if (abs(dy) > 2 * abs(dx))
			*x1 = px0;
		else {
			int m = imax(abs(dx), abs(dy));
			*x1 = px0 + (dx < 0 ? -m : m), *y1 = py0 + (dy < 0 ? -m : m);
		}
	} else {
		int m = imax(abs(dx), abs(dy));
		*x1 = px0 + (dx < 0 ? -m : m), *y1 = py0 + (dy < 0 ? -m : m);
	}
}

/* the shape being dragged, again where the pointer is now */
static void reshape(void)
{
	Rect old = shown;
	take_off();
	switch (P.tool) {
	case T_LINE:
		line_shape((float)px0, (float)py0, (float)px1, (float)py1, P.line_w, color_of(btn));
		break;
	case T_RECT: case T_ELLIPSE: case T_ROUNDRECT:
		box_shape(P.tool, norm(px0, py0, px1, py1), btn);
		break;
	case T_CURVE:
		curve_shape();
		break;
	case T_POLYGON:
		polygon_shape(0);
		break;
	}
	upload(grow(join(old, shown), 1));
}

/* ---------- the text tool ---------- */

static void text_font_open(void)
{
	char pat[256];
	snprintf(pat, sizeof pat, "%s:pixelsize=%d%s%s", P.font_family, P.font_size * 96 / 72, P.font_bold ? ":bold" : "",
	         P.font_italic ? ":italic" : "");
	BFont *f = font_open(ui_display(), pat);
	if (f) {
		if (text_font)
			font_close(text_font);
		text_font = f;
	}
}

/* the text in its box: each line broken at the box's edge, between words */
static void text_draw(void)
{
	Rect old = shown;
	take_off();
	if (!text_font)
		text_font_open();
	if (!text_font)
		return;
	Rect b = text_box;
	if (!P.transparent)
		img_fill_rect(&P.img, b.x, b.y, b.w, b.h, P.bg | 0xff000000);
	int lh = font_height(text_font), y = b.y + font_ascent(text_font), maxw = b.w - 2;
	const char *p = text;
	while (*p) {
		const char *nl = strchr(p, '\n'), *end = nl ? nl : p + strlen(p);
		while (p <= end) {   /* (a row: as many words as fit) */
			const char *cut = end, *sp = NULL, *ch = p;   /* (ch: where the character q is in starts) */
			for (const char *q = p; q < end; q++) {
				if (*q == ' ')
					sp = q;
				if (((unsigned char)*q & 0xc0) != 0x80)
					ch = q;
				if (((unsigned char)q[1] & 0xc0) == 0x80)
					continue;
				if (font_width(text_font, p, (int)(q - p + 1)) > maxw && ch > p) {
					cut = sp && sp > p ? sp : ch;
					break;
				}
			}
			char row[4096];
			snprintf(row, sizeof row, "%.*s", (int)(cut - p), p);
			if (y - font_ascent(text_font) + lh > b.y + b.h)   /* (the box grows to hold it) */
				text_box.h = b.h = y - font_ascent(text_font) + lh - b.y;
			img_text(&P.img, ui_display(), text_font, b.x + 1, y, row, P.fg, 1);
			y += lh;
			p = cut < end && *cut == ' ' ? cut + 1 : cut;
			if (cut == end)
				break;
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	shown = grow(text_box, 1);
	upload(grow(join(old, shown), 1));
}

void canvas_text_font_changed(void)
{
	text_font_open();
	if (text_on)
		text_draw();
}

static void text_put_down(void)
{
	if (!text_on)
		return;
	text_on = 0;
	if (*text) {
		text_draw();
		dirty = join(dirty, shown);
		op_commit();
	} else
		op_cancel();
	text[0] = 0;
	ui_damage(cw);
}

/* ---------- the selection ---------- */

/* (the floating picture as it'll be put down: on the picture, the hole under it showing through its gaps) */
static void sel_stamp(void)
{
	Rect old = shown;
	take_off();
	if (!sel_img.px)
		return;
	uint32_t key = P.bg & 0xffffff;
	if (!sel_mask) {   /* (a rectangle: whole rows at a time, the background colour left out if transparent) */
		img_blit(&P.img, &sel_img, sel.x, sel.y, P.transparent ? (long)key : -1);
		shown = grow(sel, 1);
		upload(grow(join(old, shown), 1));
		return;
	}
	for (int y = 0; y < sel_img.h; y++) {
		int iy = sel.y + y;
		if (iy < 0 || iy >= P.img.h)
			continue;
		int my = sel_orig.h ? y * sel_orig.h / sel_img.h : 0;
		for (int x = 0; x < sel_img.w; x++) {
			int ix = sel.x + x;
			if (ix < 0 || ix >= P.img.w)
				continue;
			if (sel_mask && !sel_mask[(size_t)my * (size_t)sel_orig.w + (size_t)(x * sel_orig.w / sel_img.w)])
				continue;
			uint32_t c = sel_img.px[(size_t)y * (size_t)sel_img.w + x];
			if (P.transparent && (c & 0xffffff) == key)
				continue;
			P.img.px[(size_t)iy * (size_t)P.img.w + ix] = c;
		}
	}
	shown = grow(sel, 1);
	upload(grow(join(old, shown), 1));
}

/* the selection lifted off the picture: the hole left in the background colour (copy: none) */
static int sel_lift(int copy)
{
	if (sel_float)
		return 0;
	op_begin();
	if (!op)
		return -1;
	img_free(&sel_orig);
	if (img_crop(&sel_orig, &P.img, sel.x, sel.y, sel.w, sel.h)) {
		op_cancel();
		return -1;
	}
	if (!copy) {
		if (!sel_mask) {
			img_fill_rect(&P.img, sel.x, sel.y, sel_orig.w, sel_orig.h, P.bg | 0xff000000);
		} else {
			for (int y = 0; y < sel_orig.h; y++)
				for (int x = 0; x < sel_orig.w; x++)
					if (sel_mask[(size_t)y * (size_t)sel_orig.w + (size_t)x])
						P.img.px[(size_t)(sel.y + y) * (size_t)P.img.w + sel.x + x] = P.bg | 0xff000000;
		}
		dirty = join(dirty, sel);
	}
	img_free(&cut);
	if (img_copy(&cut, &P.img)) {
		img_free(&sel_orig);
		op_cancel();
		return -1;
	}
	base = &cut;
	img_free(&sel_img);
	if (img_copy(&sel_img, &sel_orig)) {
		img_free(&sel_orig);
		op_cancel();
		return -1;
	}
	sel_float = 1;
	sel_stamp();
	return 0;
}

static void sel_drop(void)
{
	if (!sel_on)
		return;
	if (sel_float) {
		sel_stamp();
		dirty = join(dirty, shown);
		op_commit();
	}
	sel_on = sel_float = 0;
	img_free(&sel_img);
	img_free(&sel_orig);
	free(sel_mask);
	sel_mask = NULL;
	ui_damage(cw);
	changed();
}

void canvas_finish(void)
{
	text_put_down();
	sel_drop();
	if (op) {   /* (a curve or polygon half done, a stroke or a shape with the button still down: as it is) */
		if (P.tool == T_POLYGON && npoly >= 2) {
			take_off();
			polygon_shape(0);
		}
		dirty = join(dirty, shown);
		op_commit();
	}
	stage = 0, npoly = 0;
	drag = D_NONE;
}

int canvas_has_selection(void) { return sel_on; }

/* the free-form path made a selection: its box, and which of the box's pixels it encloses */
static void sel_from_path(void)
{
	if (npoly < 3)
		return;
	int x0 = poly[0], y0 = poly[1], x1 = x0, y1 = y0;
	for (int i = 0; i < npoly; i++) {
		x0 = imin(x0, poly[2 * i]), x1 = imax(x1, poly[2 * i]);
		y0 = imin(y0, poly[2 * i + 1]), y1 = imax(y1, poly[2 * i + 1]);
	}
	x0 = imax(x0, 0), y0 = imax(y0, 0), x1 = imin(x1, P.img.w - 1), y1 = imin(y1, P.img.h - 1);
	if (x1 < x0 || y1 < y0)
		return;
	sel = (Rect){x0, y0, x1 - x0 + 1, y1 - y0 + 1};
	float *xy = malloc(sizeof *xy * 2 * (size_t)npoly);
	Cover c = cover_for(sel);
	if (xy && c.a) {
		for (int i = 0; i < npoly; i++)
			xy[2 * i] = poly[2 * i] + 0.5f, xy[2 * i + 1] = poly[2 * i + 1] + 0.5f;
		cover_polygon(&c, xy, npoly, 0);
		for (int i = 0; i < npoly; i++) {   /* (the path itself is in it too) */
			int j = (i + 1) % npoly;
			cover_pixel_line(&c, poly[2 * i], poly[2 * i + 1], poly[2 * j], poly[2 * j + 1]);
		}
		free(sel_mask);
		sel_mask = c.a;
		c.a = NULL;
		sel_on = 1;
	}
	free(xy);
	cover_free(&c);
}

static int sel_handle_at(int sx, int sy)   /* 0..7 clockwise from the top left; -1 */
{
	if (!sel_on)
		return -1;
	int ox, oy;
	origin(&ox, &oy);
	int x0 = ox + sel.x * P.zoom - 1, y0 = oy + sel.y * P.zoom - 1, x1 = ox + (sel.x + sel.w) * P.zoom,
	    y1 = oy + (sel.y + sel.h) * P.zoom;
	int hx[3] = {x0, (x0 + x1) / 2, x1}, hy[3] = {y0, (y0 + y1) / 2, y1};
	static const int which[3][3] = {{0, 7, 6}, {1, -1, 5}, {2, 3, 4}};
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			if (which[i][j] >= 0 && abs(sx - hx[i]) <= 3 && abs(sy - hy[j]) <= 3)
				return which[i][j];
	return -1;
}

/* the floating picture at its new size (Paint's: each pixel repeated while dragging; FFmpeg's when let go) */
static void sel_resize(int w, int h, int smooth)
{
	if (w < 1 || h < 1 || !sel_orig.px)
		return;
	Image n;
	if (imgio_scale(&n, &sel_orig, w, h, smooth))
		return;
	img_free(&sel_img);
	sel_img = n;
}

void canvas_select_all(void)
{
	canvas_finish();
	P.tool = T_SELECT;
	sel = (Rect){0, 0, P.img.w, P.img.h};
	sel_on = 1;
	if (on_pick)
		on_pick();
	ui_damage(cw);
	changed();
}

static Image *sel_picture(Image *tmp)   /* (what's selected, as a picture of its own) */
{
	if (sel_float && !sel_mask)
		return &sel_img;
	if (sel_float ? img_copy(tmp, &sel_img) : img_crop(tmp, &P.img, sel.x, sel.y, sel.w, sel.h))
		return NULL;
	/* (outside a free-form selection: the background colour; the shape stretched with it, if it was) */
	int mw = sel_float ? sel_orig.w : sel.w, mh = sel_float ? sel_orig.h : sel.h;
	for (int y = 0; sel_mask && y < tmp->h; y++)
		for (int x = 0; x < tmp->w; x++)
			if (!sel_mask[(size_t)(y * mh / tmp->h) * (size_t)mw + (size_t)(x * mw / tmp->w)])
				tmp->px[(size_t)y * (size_t)tmp->w + (size_t)x] = P.bg | 0xff000000;
	return tmp;
}

int canvas_selection_picture(Image *out)
{
	if (!sel_on)
		return -1;
	Image tmp = {0};
	Image *im = sel_picture(&tmp);
	if (!im)
		return -1;
	if (im == &tmp) {
		*out = tmp;
		return 0;
	}
	return img_copy(out, im);
}

void canvas_copy(void)
{
	if (!sel_on)
		return;
	Image tmp = {0};
	Image *im = sel_picture(&tmp);
	unsigned char *png;
	size_t len;
	if (im && !imgio_png(im, &png, &len)) {
		clip_set_png(png, len);
		free(png);
	}
	img_free(&tmp);
}

void canvas_clear_selection(void)
{
	if (!sel_on)
		return;
	if (!sel_float && sel_lift(0))
		return;
	img_free(&sel_img);   /* (lifted and let go of: the hole stays) */
	take_off();
	dirty = join(dirty, grow(sel, 1));
	op_commit();
	sel_on = sel_float = 0;
	img_free(&sel_orig);
	free(sel_mask);
	sel_mask = NULL;
	upload(grow(sel, 1));
	changed();
}

void canvas_cut(void)
{
	canvas_copy();
	canvas_clear_selection();
}

static Image pasted_img;

static void paste_bigger(int yes, void *arg)
{
	(void)arg;
	if (!pasted_img.px)   /* (asked about twice, and put there by the first answer) */
		return;
	canvas_finish();
	if (yes) {   /* (the canvas made as big as the picture pasted) */
		int w = imax(P.img.w, pasted_img.w), h = imax(P.img.h, pasted_img.h);
		canvas_resize(w, h);
	}
	op_begin();
	if (!op) {
		img_free(&pasted_img);
		return;
	}
	img_free(&cut);
	if (img_copy(&cut, &P.img)) {
		img_free(&pasted_img);
		op_cancel();
		return;
	}
	base = &cut;
	sel = (Rect){(scroll_x + P.zoom - 1) / P.zoom, (scroll_y + P.zoom - 1) / P.zoom, pasted_img.w, pasted_img.h};
	img_free(&sel_orig);
	img_free(&sel_img);
	if (img_copy(&sel_img, &pasted_img)) {
		img_free(&pasted_img);
		op_cancel();
		return;
	}
	sel_orig = pasted_img;
	pasted_img = (Image){0};
	free(sel_mask);
	sel_mask = NULL;
	sel_on = sel_float = 1;
	P.tool = T_SELECT;
	if (on_pick)
		on_pick();
	sel_stamp();
	changed();
}

static void pasted(const char *data, size_t len)
{
	if (!data)
		return;
	img_free(&pasted_img);
	char err[256];
	if (imgio_load_mem(data, len, &pasted_img, err, sizeof err))
		return;
	canvas_finish();
	if (pasted_img.w > P.img.w || pasted_img.h > P.img.h)
		ui_confirm(_("Paint"), _("The image in the clipboard is larger than the bitmap.\nWould you like the bitmap enlarged?"),
		           "dialog-question", _("Yes"), _("No"), paste_bigger, NULL);
	else
		paste_bigger(0, NULL);
}

void canvas_paste(void)
{
	clip_paste_png(pasted);
}

/* ---------- the Image menu ---------- */

static int do_invert(Image *d, const Image *s, void *arg);

/* a free-form selection's shape, turned as the picture in it was: which of its w x h pixels are in it (NULL: no memory) */
static uint8_t *mask_transformed(int (*fn)(Image *dst, const Image *src, void *arg), void *arg, int w, int h)
{
	Image m, n;
	uint8_t *out = malloc((size_t)w * (size_t)h);
	if (!out || img_alloc(&m, sel_img.w, sel_img.h)) {
		free(out);
		return NULL;
	}
	for (int y = 0; y < m.h; y++)
		for (int x = 0; x < m.w; x++)
			m.px[(size_t)y * (size_t)m.w + (size_t)x] =
			    sel_mask[(size_t)(y * sel_orig.h / m.h) * (size_t)sel_orig.w + (size_t)(x * sel_orig.w / m.w)] ? 0xffffffff : 0xff000000;
	uint32_t bg = P.bg;
	P.bg = 0;   /* (what a skew leaves at the corners isn't in it) */
	int bad = fn != do_invert && fn(&n, &m, arg);
	P.bg = bg;
	if (fn == do_invert)
		n = m;
	else
		img_free(&m);
	if (bad || n.w != w || n.h != h) {
		free(out);
		out = NULL;
	} else
		for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
			out[i] = (n.px[i] & 0xff) >= 128 ? 255 : 0;
	if (!bad)
		img_free(&n);
	return out;
}

/* on the floating selection (lifted first) or the whole picture: done by fn, from src into a new picture */
static void transform(int (*fn)(Image *dst, const Image *src, void *arg), void *arg)
{
	if (sel_on) {
		if (sel_lift(0))
			return;
		Image n;
		if (fn(&n, &sel_img, arg))
			return;
		uint8_t *mask = NULL;
		if (sel_mask && !(mask = mask_transformed(fn, arg, n.w, n.h))) {
			img_free(&n);
			return;
		}
		img_free(&sel_img);
		sel_img = n;
		img_free(&sel_orig);
		img_copy(&sel_orig, &sel_img);
		free(sel_mask);
		sel_mask = mask;
		sel.w = sel_img.w, sel.h = sel_img.h;
		sel_stamp();
		changed();
		return;
	}
	canvas_finish();
	Image n;
	if (fn(&n, &P.img, arg))
		return;
	whole_step(&n);
}

static int do_flip(Image *d, const Image *s, void *arg)
{
	int horizontal = *(int *)arg;
	if (img_alloc(d, s->w, s->h))
		return -1;
	if (!horizontal) {
		for (int y = 0; y < s->h; y++)
			memcpy(d->px + (size_t)y * (size_t)s->w, s->px + (size_t)(s->h - 1 - y) * (size_t)s->w, (size_t)s->w * 4);
		return 0;
	}
	for (int y = 0; y < s->h; y++) {
		const uint32_t *srow = s->px + (size_t)y * (size_t)s->w;
		uint32_t *drow = d->px + (size_t)y * (size_t)s->w;
		int x = 0;
		for (; x + 4 <= s->w; x += 4) {
			__m128i v = _mm_loadu_si128((const __m128i *)(srow + s->w - 4 - x));
			_mm_storeu_si128((__m128i *)(drow + x), _mm_shuffle_epi32(v, _MM_SHUFFLE(0, 1, 2, 3)));
		}
		for (; x < s->w; x++)
			drow[x] = srow[s->w - 1 - x];
	}
	return 0;
}

static int do_rotate(Image *d, const Image *s, void *arg)
{
	int q = *(int *)arg & 3;
	int w = q % 2 ? s->h : s->w, h = q % 2 ? s->w : s->h;
	if (img_alloc(d, w, h))
		return -1;
	if (q == 0) {
		memcpy(d->px, s->px, (size_t)w * (size_t)h * 4);
	} else if (q == 2) {
		for (int y = 0; y < s->h; y++) {
			const uint32_t *srow = s->px + (size_t)y * (size_t)s->w;
			uint32_t *drow = d->px + (size_t)(s->h - 1 - y) * (size_t)w;
			int x = 0;
			for (; x + 4 <= s->w; x += 4) {
				__m128i v = _mm_loadu_si128((const __m128i *)(srow + x));
				_mm_storeu_si128((__m128i *)(drow + s->w - 4 - x), _mm_shuffle_epi32(v, _MM_SHUFFLE(0, 1, 2, 3)));
			}
			for (; x < s->w; x++)
				drow[s->w - 1 - x] = srow[x];
		}
	} else if (q == 1) {
		int y = 0;
		for (; y + 4 <= s->h; y += 4) {
			int x = 0;
			for (; x + 4 <= s->w; x += 4) {
				__m128i r0 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 3) * (size_t)s->w + x));
				__m128i r1 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 2) * (size_t)s->w + x));
				__m128i r2 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 1) * (size_t)s->w + x));
				__m128i r3 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 0) * (size_t)s->w + x));
				__m128i a0 = _mm_unpacklo_epi32(r0, r1), a1 = _mm_unpackhi_epi32(r0, r1);
				__m128i a2 = _mm_unpacklo_epi32(r2, r3), a3 = _mm_unpackhi_epi32(r2, r3);
				int dc = s->h - 4 - y;
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(x + 0) * (size_t)w + dc), _mm_unpacklo_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(x + 1) * (size_t)w + dc), _mm_unpackhi_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(x + 2) * (size_t)w + dc), _mm_unpacklo_epi64(a1, a3));
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(x + 3) * (size_t)w + dc), _mm_unpackhi_epi64(a1, a3));
			}
			for (int yy = y; yy < y + 4; yy++)
				for (int xx = x; xx < s->w; xx++)
					d->px[(size_t)xx * (size_t)w + (size_t)(s->h - 1 - yy)] = s->px[(size_t)yy * (size_t)s->w + xx];
		}
		for (; y < s->h; y++)
			for (int x = 0; x < s->w; x++)
				d->px[(size_t)x * (size_t)w + (size_t)(s->h - 1 - y)] = s->px[(size_t)y * (size_t)s->w + x];
	} else {
		int y = 0;
		for (; y + 4 <= s->h; y += 4) {
			int x = 0;
			for (; x + 4 <= s->w; x += 4) {
				__m128i r0 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 0) * (size_t)s->w + x));
				__m128i r1 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 1) * (size_t)s->w + x));
				__m128i r2 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 2) * (size_t)s->w + x));
				__m128i r3 = _mm_loadu_si128((const __m128i *)(s->px + (size_t)(y + 3) * (size_t)s->w + x));
				__m128i a0 = _mm_unpacklo_epi32(r0, r1), a1 = _mm_unpackhi_epi32(r0, r1);
				__m128i a2 = _mm_unpacklo_epi32(r2, r3), a3 = _mm_unpackhi_epi32(r2, r3);
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(s->w - 1 - x) * (size_t)w + y), _mm_unpacklo_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(s->w - 2 - x) * (size_t)w + y), _mm_unpackhi_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(s->w - 3 - x) * (size_t)w + y), _mm_unpacklo_epi64(a1, a3));
				_mm_storeu_si128((__m128i *)(d->px + (size_t)(s->w - 4 - x) * (size_t)w + y), _mm_unpackhi_epi64(a1, a3));
			}
			for (int yy = y; yy < y + 4; yy++)
				for (int xx = x; xx < s->w; xx++)
					d->px[(size_t)(s->w - 1 - xx) * (size_t)w + (size_t)yy] = s->px[(size_t)yy * (size_t)s->w + xx];
		}
		for (; y < s->h; y++)
			for (int x = 0; x < s->w; x++)
				d->px[(size_t)(s->w - 1 - x) * (size_t)w + (size_t)y] = s->px[(size_t)y * (size_t)s->w + x];
	}
	return 0;
}

typedef struct { int sx, sy, kx, ky; } Stretch;

/* stretched by FFmpeg's swscale, then skewed (each row, or column, moved along by its share of the angle's tangent) */
static int do_stretch(Image *d, const Image *s, void *arg)
{
	Stretch *st = arg;
	int w = imax(1, s->w * st->sx / 100), h = imax(1, s->h * st->sy / 100);
	Image t;
	if (w == s->w && h == s->h) {
		if (img_copy(&t, s))
			return -1;
	} else if (imgio_scale(&t, s, w, h, 1))
		return -1;
	if (!st->kx && !st->ky) {
		*d = t;
		return 0;
	}
	double tx = tan(st->kx * M_PI / 180), ty = tan(st->ky * M_PI / 180);
	int ex = (int)ceil(fabs(tx) * h), ey = (int)ceil(fabs(ty) * w);
	if (img_alloc(d, w + ex, h + ey)) {
		img_free(&t);
		return -1;
	}
	img_fill_rect(d, 0, 0, d->w, d->h, P.bg | 0xff000000);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int nx = x + (int)lround(tx >= 0 ? tx * (h - 1 - y) : -tx * y);
			int ny = y + (int)lround(ty >= 0 ? ty * (w - 1 - x) : -ty * x);
			d->px[(size_t)ny * (size_t)d->w + nx] = t.px[(size_t)y * (size_t)w + x];
		}
	img_free(&t);
	return 0;
}

static int do_invert(Image *d, const Image *s, void *arg)
{
	(void)arg;
	if (img_copy(d, s))
		return -1;
	size_t n = (size_t)d->w * (size_t)d->h, i = 0;
	__m128i k = _mm_set1_epi32(0x00ffffff);
	for (; i + 4 <= n; i += 4)
		_mm_storeu_si128((__m128i *)(d->px + i), _mm_xor_si128(_mm_loadu_si128((const __m128i *)(d->px + i)), k));
	for (; i < n; i++)
		d->px[i] ^= 0xffffff;
	return 0;
}

void canvas_flip(int horizontal) { transform(do_flip, &horizontal); }
void canvas_rotate(int quarters) { transform(do_rotate, &quarters); }
void canvas_invert(void) { transform(do_invert, NULL); }

void canvas_stretch(int sx, int sy, int kx, int ky)
{
	Stretch s = {sx, sy, kx, ky};
	transform(do_stretch, &s);
}

void canvas_clear_image(void)
{
	canvas_finish();
	op_begin();
	if (!op)
		return;
	img_fill_rect(&P.img, 0, 0, P.img.w, P.img.h, P.bg | 0xff000000);
	dirty = (Rect){0, 0, P.img.w, P.img.h};
	op_commit();
}

void canvas_resize(int w, int h)
{
	if (w == P.img.w && h == P.img.h)
		return;
	canvas_finish();
	Image n;
	if (img_alloc(&n, w, h))
		return;
	img_fill_rect(&n, 0, 0, w, h, P.bg | 0xff000000);
	img_blit(&n, &P.img, 0, 0, -1);
	whole_step(&n);
}

void canvas_load(Image *im)
{
	canvas_finish();
	steps_clear(undo, &nundo);
	steps_clear(redo, &nredo);
	img_free(&P.img);
	P.img = *im;
	*im = (Image){0};
	scroll_x = scroll_y = 0;
	canvas_changed();
}

/* ---------- zoom and scrolling ---------- */

static void bars(void)
{
	int vw = cw->w - 4, vh = cw->h - 4, cwid = P.img.w * P.zoom + 2 * PAD + 8, chei = P.img.h * P.zoom + 2 * PAD + 8;
	hb_on = cwid > vw - (chei > vh ? SB : 0);
	vb_on = chei > vh - (hb_on ? SB : 0);
	hb_on = cwid > vw - (vb_on ? SB : 0);
	vb.owner = hb.owner = cw;
	vb.total = chei, vb.vis = vh - (hb_on ? SB : 0), vb.line = 16 * (P.zoom > 1 ? P.zoom : 1);
	hb.total = cwid, hb.vis = vw - (vb_on ? SB : 0), hb.line = vb.line;
	if (!vb.held)
		vb.first = scroll_y;
	if (!hb.held)
		hb.first = scroll_x;
	ui_bar_clamp(&vb);
	ui_bar_clamp(&hb);
	scroll_y = vb_on ? vb.first : 0;
	scroll_x = hb_on ? hb.first : 0;
}

void canvas_set_zoom(int z, int cx_, int cy_)
{
	canvas_finish();
	int vw = cw->w - 4 - SB, vh = cw->h - 4 - SB;
	if (cx_ < 0)
		cx_ = (scroll_x + vw / 2) / P.zoom, cy_ = (scroll_y + vh / 2) / P.zoom;
	P.zoom = clampi(z, 1, 8);
	scroll_x = cx_ * P.zoom - vw / 2;
	scroll_y = cy_ * P.zoom - vh / 2;
	bars();
	ui_damage(cw);
	changed();
}

void canvas_changed(void)
{
	pm_ensure();
	img_upload(&P.img, ui_display(), img_pm, draw_gc(), 0, 0, P.img.w, P.img.h);
	ui_damage(cw);
	changed();
}

/* ---------- drawing the canvas ---------- */

static void dashed(Pixmap pm, int x, int y, int w, int h)
{
	GC g = draw_gc();
	Display *d = ui_display();
	XSetForeground(d, g, pixel(C_WINDOW));
	XDrawRectangle(d, pm, g, x, y, (unsigned)w, (unsigned)h);
	static char dash[2] = {4, 4};
	XSetDashes(d, g, 0, dash, 2);
	XSetLineAttributes(d, g, 1, LineOnOffDash, CapButt, JoinMiter);
	XSetForeground(d, g, pixel((RGB){0, 0, 128}));
	XDrawRectangle(d, pm, g, x, y, (unsigned)w, (unsigned)h);
	XSetLineAttributes(d, g, 0, LineSolid, CapButt, JoinMiter);
}

static void handles(Pixmap pm, int x0, int y0, int x1, int y1, int all, RGB c)
{
	int hx[3] = {x0, (x0 + x1) / 2, x1}, hy[3] = {y0, (y0 + y1) / 2, y1};
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++) {
			if (i == 1 && j == 1)
				continue;
			if (!all && !(i == 2 || j == 2))   /* (the picture's own: right, bottom, and their corner) */
				continue;
			if (!all && ((i == 0 && j == 2) || (i == 2 && j == 0)))
				continue;
			fill(pm, hx[i] - 1, hy[j] - 1, HANDLE, HANDLE, c);
		}
}

static void draw(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	bars();
	fill(pm, w->x, w->y, w->w, w->h, C_SHADOW);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int vw = w->w - 4 - (vb_on ? SB : 0), vh = w->h - 4 - (hb_on ? SB : 0);
	draw_clip(s, w->x + 2, w->y + 2, vw, vh);
	pm_ensure();
	int ox, oy;
	origin(&ox, &oy);
	/* (only the part in view: zoomed, a large picture is many times the window) */
	int ix0 = imax(0, (w->x + 2 - ox) / P.zoom), iy0 = imax(0, (w->y + 2 - oy) / P.zoom);
	int ix1 = imin(P.img.w, (w->x + 2 + vw - ox) / P.zoom + 1), iy1 = imin(P.img.h, (w->y + 2 + vh - oy) / P.zoom + 1);
	if (ix1 > ix0 && iy1 > iy0) {
		Display *d = ui_display();
		if (P.zoom == 1)
			XCopyArea(d, img_pm, pm, draw_gc(), ix0, iy0, (unsigned)(ix1 - ix0), (unsigned)(iy1 - iy0), ox + ix0, oy + iy0);
		else {
			XTransform t = {{{XDoubleToFixed(1.0 / P.zoom), 0, 0}, {0, XDoubleToFixed(1.0 / P.zoom), 0}, {0, 0, XDoubleToFixed(1)}}};
			XRenderSetPictureTransform(d, img_pic, &t);
			XRenderSetPictureFilter(d, img_pic, FilterNearest, NULL, 0);
			XRenderComposite(d, PictOpSrc, img_pic, None, s->pic, ix0 * P.zoom, iy0 * P.zoom, 0, 0, ox + ix0 * P.zoom,
			                 oy + iy0 * P.zoom, (unsigned)((ix1 - ix0) * P.zoom), (unsigned)((iy1 - iy0) * P.zoom));
			XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
			XRenderSetPictureTransform(d, img_pic, &id);
		}
		if (P.grid && P.zoom >= 4) {   /* (a line between each pixel and the next) */
			for (int x = ix0; x <= ix1; x++)
				line(pm, ox + x * P.zoom, oy + iy0 * P.zoom, ox + x * P.zoom, oy + iy1 * P.zoom - 1, (RGB){128, 128, 128});
			for (int y = iy0; y <= iy1; y++)
				line(pm, ox + ix0 * P.zoom, oy + y * P.zoom, ox + ix1 * P.zoom - 1, oy + y * P.zoom, (RGB){128, 128, 128});
		}
	}
	/* the picture's handles (dragged: its new size, dotted) */
	int ex = ox + P.img.w * P.zoom, ey = oy + P.img.h * P.zoom;
	handles(pm, ox - 1, oy - 1, ex, ey, 0, (RGB){0, 0, 128});
	if (drag == D_CANVAS)
		dashed(pm, ox - 1, oy - 1, size_w * P.zoom + 1, size_h * P.zoom + 1);
	/* a selection being made, or made */
	if (drag == D_SEL_NEW && P.tool == T_SELECT) {
		Rect r = norm(px0, py0, px1, py1);
		dashed(pm, ox + r.x * P.zoom - 1, oy + r.y * P.zoom - 1, r.w * P.zoom + 1, r.h * P.zoom + 1);
	} else if (drag == D_FREE && npoly > 1) {
		GC g = draw_gc();
		XSetForeground(ui_display(), g, pixel(C_TEXT));
		for (int i = 0; i + 1 < npoly; i++)
			XDrawLine(ui_display(), pm, g, ox + poly[2 * i] * P.zoom + P.zoom / 2, oy + poly[2 * i + 1] * P.zoom + P.zoom / 2,
			          ox + poly[2 * i + 2] * P.zoom + P.zoom / 2, oy + poly[2 * i + 3] * P.zoom + P.zoom / 2);
	}
	if (sel_on) {
		int x0 = ox + sel.x * P.zoom - 1, y0 = oy + sel.y * P.zoom - 1;
		dashed(pm, x0, y0, sel.w * P.zoom + 1, sel.h * P.zoom + 1);
		handles(pm, x0, y0, x0 + sel.w * P.zoom + 1, y0 + sel.h * P.zoom + 1, 1, (RGB){0, 0, 128});
	}
	if (text_on) {
		dashed(pm, ox + text_box.x * P.zoom - 1, oy + text_box.y * P.zoom - 1, text_box.w * P.zoom + 1,
		       text_box.h * P.zoom + 1);
		if (text_font) {   /* (the caret: after the text) */
			const char *last = strrchr(text, '\n');
			last = last ? last + 1 : text;
			int lines = 1;
			for (const char *p = text; *p; p++)
				lines += *p == '\n';
			int lh = font_height(text_font), tx = font_width(text_font, last, -1);
			int ty = imin(text_box.y + (lines - 1) * lh, text_box.y + text_box.h - lh);
			fill(pm, ox + (text_box.x + 1 + tx) * P.zoom, oy + ty * P.zoom, imax(1, P.zoom), lh * P.zoom, C_TEXT);
		}
	}
	draw_unclip(s);
	if (vb_on)
		ui_scrollbar(pm, w->x + w->w - 2 - SB, w->y + 2, w->h - 4 - (hb_on ? SB : 0), vb.first, vb.vis, vb.total);
	if (hb_on)
		ui_hscrollbar(pm, w->x + 2, w->y + w->h - 2 - SB, w->w - 4 - (vb_on ? SB : 0), hb.first, hb.vis, hb.total);
	if (vb_on && hb_on)
		fill(pm, w->x + w->w - 2 - SB, w->y + w->h - 2 - SB, SB, SB, C_FACE);
}

/* ---------- the pointer ---------- */

static int canvas_handle_at(int sx, int sy)   /* 1 right, 2 bottom, 3 the corner; 0 */
{
	int ox, oy;
	origin(&ox, &oy);
	int ex = ox + P.img.w * P.zoom, ey = oy + P.img.h * P.zoom;
	if (abs(sx - ex) <= 3 && abs(sy - ey) <= 3)
		return 3;
	if (abs(sx - ex) <= 3 && abs(sy - (oy + ey) / 2) <= 3)
		return 1;
	if (abs(sy - ey) <= 3 && abs(sx - (ox + ex) / 2) <= 3)
		return 2;
	return 0;
}

static void pick_color(int x, int y, int button)
{
	if (x < 0 || y < 0 || x >= P.img.w || y >= P.img.h)
		return;
	uint32_t c = P.img.px[(size_t)y * (size_t)P.img.w + x] & 0xffffff;
	if (button == Button3)
		P.bg = c;
	else
		P.fg = c;
	if (on_pick)
		on_pick();
}

static void press(XButtonEvent *e)
{
	int x, y;
	to_image(e->x, e->y, &x, &y);
	shift = (e->state & ShiftMask) != 0;
	static int last_px, last_py;
	int double_click = e->time - last_press < 400 && abs(e->x - last_px) < 4 && abs(e->y - last_py) < 4;
	last_press = e->time, last_px = e->x, last_py = e->y;
	if (drag) {   /* (the other button while drawing: what's being drawn is given up, as Paint did) */
		if (drag == D_TOOL) {
			op_cancel();
			stage = 0, npoly = 0;
			text_on = 0;
		}
		drag = D_NONE;
		ui_damage(cw);
		return;
	}
	btn = (int)e->button;
	int h = canvas_handle_at(e->x, e->y);
	if (h && btn == Button1) {
		canvas_finish();
		drag = D_CANVAS, size_handle = h, size_w = P.img.w, size_h = P.img.h;
		return;
	}
	px0 = px1 = last_x = x, py0 = py1 = last_y = y;
	if (P.tool == T_SELECT || P.tool == T_FREESEL) {
		int sh = sel_handle_at(e->x, e->y);
		if (sh >= 0 && btn == Button1) {
			if (sel_lift(0))
				return;
			drag = D_SEL_SIZE, size_handle = sh, drag_sel = sel;
			return;
		}
		if (sel_on && x >= sel.x && y >= sel.y && x < sel.x + sel.w && y < sel.y + sel.h) {
			if (sel_lift((e->state & ControlMask) != 0))   /* (Ctrl: a copy moves) */
				return;
			drag = D_SEL_MOVE, drag_sel = sel;
			return;
		}
		sel_drop();
		px0 = px1 = clampi(x, 0, P.img.w - 1), py0 = py1 = clampi(y, 0, P.img.h - 1);   /* (begun beside the picture: from its edge) */
		if (P.tool == T_SELECT)
			drag = D_SEL_NEW;
		else {
			npoly = 0;
			poly_add(x, y);
			drag = D_FREE;
		}
		return;
	}
	switch (P.tool) {
	case T_FILL:
		op_begin();
		if (!op)
			return;
		int box[4];
		img_flood(&P.img, x, y, color_of(btn), 0, box);
		dirty = (Rect){box[0], box[1], box[2], box[3]};   /* (only what it reached is kept to undo) */
		if (dirty.w > 0)
			op_commit();
		else
			op = 0;
		return;
	case T_PICK:
		pick_color(x, y, btn);
		drag = D_TOOL;
		return;
	case T_MAGNIFY: {
		static const int levels[4] = {1, 2, 6, 8};
		canvas_set_zoom(P.zoom > 1 || btn == Button3 ? 1 : levels[P.magnify & 3], x, y);
		return;
	}
	case T_TEXT:
		if (text_on) {
			if (x >= text_box.x && y >= text_box.y && x < text_box.x + text_box.w && y < text_box.y + text_box.h)
				return;
			text_put_down();
			return;
		}
		drag = D_TOOL;
		return;
	case T_CURVE:
		if (stage == 0) {
			op_begin();
			cx[0] = cx[1] = cx[2] = cx[3] = (float)x, cy[0] = cy[1] = cy[2] = cy[3] = (float)y;
		} else {   /* (a bend: where it's pressed, then dragged) */
			if (stage == 1)
				cx[1] = (float)x, cy[1] = (float)y;
			cx[2] = (float)x, cy[2] = (float)y;
			reshape();
		}
		drag = D_TOOL;
		return;
	case T_POLYGON:
		if (stage == 0) {
			op_begin();
			npoly = 0;
			poly_add(x, y);
			poly_add(x, y);
		} else {
			int near_start = abs(x - poly[0]) <= 2 && abs(y - poly[1]) <= 2;
			if (double_click || near_start) {   /* (closed: done) */
				take_off();
				polygon_shape(1);
				dirty = join(dirty, shown);
				op_commit();
				stage = 0, npoly = 0;
				return;
			}
			poly_add(x, y);
		}
		drag = D_TOOL;
		reshape();
		return;
	}
	op_begin();
	if (!op)
		return;
	drag = D_TOOL;
	switch (P.tool) {
	case T_PENCIL: pencil_mark(x, y); upload(dirty); break;
	case T_BRUSH: brush_mark(x, y); upload(dirty); break;
	case T_ERASER: eraser_mark(x, y); upload(dirty); break;
	case T_AIRBRUSH: spray(NULL); break;
	default: reshape();
	}
}

static void motion(int sx, int sy, unsigned state)
{
	int x, y;
	to_image(sx, sy, &x, &y);
	mouse_x = x, mouse_y = y;
	shift = (state & ShiftMask) != 0;
	switch (drag) {
	case D_NONE:
		changed();
		return;
	case D_CANVAS:
		if (size_handle & 1)
			size_w = imax(1, x);
		if (size_handle & 2)
			size_h = imax(1, y);
		ui_damage(cw);
		break;
	case D_SEL_NEW:
		px1 = clampi(x, 0, P.img.w - 1), py1 = clampi(y, 0, P.img.h - 1);
		ui_damage(cw);
		break;
	case D_FREE:
		if (x != last_x || y != last_y)
			poly_add(clampi(x, 0, P.img.w - 1), clampi(y, 0, P.img.h - 1));
		last_x = x, last_y = y;
		ui_damage(cw);
		break;
	case D_SEL_MOVE:
		sel.x = drag_sel.x + x - px0, sel.y = drag_sel.y + y - py0;
		sel_stamp();
		break;
	case D_SEL_SIZE: {
		int l = drag_sel.x, t = drag_sel.y, r = drag_sel.x + drag_sel.w, b = drag_sel.y + drag_sel.h;
		int hx = size_handle == 0 || size_handle == 6 || size_handle == 7 ? -1
		         : size_handle >= 2 && size_handle <= 4 ? 1 : 0;
		int hy = size_handle <= 2 ? -1 : size_handle >= 4 && size_handle <= 6 ? 1 : 0;
		if (hx < 0) l = imin(x, r - 1);
		if (hx > 0) r = imax(x + 1, l + 1);
		if (hy < 0) t = imin(y, b - 1);
		if (hy > 0) b = imax(y + 1, t + 1);
		sel = (Rect){l, t, r - l, b - t};
		sel_resize(sel.w, sel.h, 0);
		sel_stamp();
		break;
	}
	case D_TOOL:
		switch (P.tool) {
		case T_PENCIL: along(last_x, last_y, x, y, pencil_mark); upload(grow(norm(last_x, last_y, x, y), 1)); break;
		case T_BRUSH: along(last_x, last_y, x, y, brush_mark); upload(grow(norm(last_x, last_y, x, y), 10)); break;
		case T_ERASER: along(last_x, last_y, x, y, eraser_mark); upload(grow(norm(last_x, last_y, x, y), 8)); break;
		case T_PICK: pick_color(x, y, btn); break;
		case T_TEXT: px1 = x, py1 = y; ui_damage(cw); break;
		case T_CURVE: {
			int cx1 = x, cy1 = y;
			if (stage == 0) {
				px0 = (int)cx[0], py0 = (int)cy[0];
				constrain(&cx1, &cy1);
				cx[3] = cx[1] = cx[2] = (float)cx1, cy[3] = cy[1] = cy[2] = (float)cy1;
				cx[1] = cx[0], cy[1] = cy[0];
			} else if (stage == 1)
				cx[1] = cx[2] = (float)x, cy[1] = cy[2] = (float)y;
			else
				cx[2] = (float)x, cy[2] = (float)y;
			reshape();
			break;
		}
		case T_POLYGON: {
			if (npoly < 2)
				break;
			int px = x, py = y;
			px0 = poly[2 * (npoly - 2)], py0 = poly[2 * (npoly - 2) + 1];
			constrain(&px, &py);
			poly[2 * (npoly - 1)] = px, poly[2 * (npoly - 1) + 1] = py;
			reshape();
			break;
		}
		default:
			px1 = x, py1 = y;
			constrain(&px1, &py1);
			reshape();
		}
		last_x = x, last_y = y;
		break;
	}
	changed();
}

static void release(XButtonEvent *e)
{
	if ((int)e->button != btn || !drag)
		return;
	int x, y;
	to_image(e->x, e->y, &x, &y);
	int d = drag;
	drag = D_NONE;
	switch (d) {
	case D_CANVAS:
		canvas_resize(size_w, size_h);
		break;
	case D_SEL_NEW: {
		Rect r = norm(px0, py0, clampi(x, 0, P.img.w - 1), clampi(y, 0, P.img.h - 1));
		if (r.w > 1 || r.h > 1) {
			sel = r;
			sel_on = 1;
			sel_float = 0;
		}
		break;
	}
	case D_FREE:
		sel_from_path();
		npoly = 0;
		break;
	case D_SEL_SIZE:
		sel_resize(sel.w, sel.h, 1);   /* (now properly, by FFmpeg) */
		sel_stamp();
		break;
	case D_SEL_MOVE:
		break;
	case D_TOOL:
		switch (P.tool) {
		case T_PICK:   /* (back to the tool before) */
			P.tool = P.prev_tool != T_PICK ? P.prev_tool : T_PENCIL;
			if (on_pick)
				on_pick();
			break;
		case T_TEXT: {
			Rect r = norm(imax(px0, 0), imax(py0, 0), imax(x, 0), imax(y, 0));
			if (r.w < 8 || r.h < 8) {   /* (a click: a box as wide as a few words) */
				r.w = imax(r.w, 120), r.h = imax(r.h, P.font_size * 2);
			}
			r.w = imin(r.w, P.img.w - r.x), r.h = imin(r.h, P.img.h - r.y);
			if (r.w > 0 && r.h > 0 && r.x >= 0 && r.y >= 0) {
				op_begin();
				if (!op)
					break;
				text_box = r;
				text_on = 1;
				text[0] = 0;
				text_draw();
			}
			break;
		}
		case T_CURVE:
			if (++stage >= 3) {
				take_off();
				curve_shape();
				dirty = join(dirty, shown);
				op_commit();
				stage = 0;
			}
			break;
		case T_POLYGON:
			stage = 1;
			break;
		default:
			dirty = join(dirty, shown);
			shown = (Rect){0, 0, 0, 0};
			op_commit();
		}
		break;
	}
	ui_damage(cw);
	changed();
}

static int event(Widget *w, XEvent *e)
{
	(void)w;
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (b->button >= Button4 && b->button <= 7) {
			int dir = b->button == Button4 || b->button == 6 ? -1 : 1;
			if (b->state & ControlMask) {
				int x, y;
				to_image(b->x, b->y, &x, &y);
				static const int z[] = {1, 2, 4, 6, 8};
				int i = 0;
				while (i < 4 && z[i] < P.zoom)
					i++;
				canvas_set_zoom(z[clampi(i - dir, 0, 4)], x, y);
			} else if (b->button >= 6 || (b->state & ShiftMask))
				scroll_x += dir * 48;
			else
				scroll_y += dir * 48;
			ui_damage(cw);
			return 1;
		}
		int on_vb = vb_on && b->x >= cw->x + cw->w - 2 - SB && b->y < cw->y + cw->h - 2 - (hb_on ? SB : 0);
		int on_hb = !on_vb && hb_on && b->y >= cw->y + cw->h - 2 - SB;
		if ((on_vb || on_hb) && b->button != Button1)
			return 1;
		if (on_vb) {
			bar_held = 1;
			ui_bar_press(&vb, b->y - cw->y - 2, cw->h - 4 - (hb_on ? SB : 0));
			scroll_y = vb.first;
			return 1;
		}
		if (on_hb) {
			bar_held = 2;
			ui_bar_press(&hb, b->x - cw->x - 2, cw->w - 4 - (vb_on ? SB : 0));
			scroll_x = hb.first;
			return 1;
		}
		if (b->button == Button1 || b->button == Button3)
			press(b);
		return 1;
	}
	if (e->type == MotionNotify) {
		if (bar_held) {
			if (bar_held == 1)
				ui_bar_motion(&vb, e->xmotion.y - cw->y - 2), scroll_y = vb.first;
			else
				ui_bar_motion(&hb, e->xmotion.x - cw->x - 2), scroll_x = hb.first;
			return 1;
		}
		motion(e->xmotion.x, e->xmotion.y, e->xmotion.state);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (bar_held) {
			ui_bar_release(bar_held == 1 ? &vb : &hb);
			bar_held = 0;
			return 1;
		}
		release(&e->xbutton);
		return 1;
	}
	return 1;
}

/* typing: into the text box; the arrows nudge a selection; Escape lets go of what's in progress */
static int on_text(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)w;
	if (text_on) {
		size_t len = strlen(text);
		if (sym == XK_Escape) {
			text[0] = 0;
			text_put_down();
		} else if (sym == XK_BackSpace) {
			while (len && ((unsigned char)text[len - 1] & 0xc0) == 0x80)
				len--;
			if (len)
				text[len - 1] = 0;
			text_draw();
		} else if (sym == XK_Return || sym == XK_KP_Enter) {
			if (len + 1 < sizeof text)
				text[len] = '\n', text[len + 1] = 0;
			text_draw();
		} else if (n > 0 && (unsigned char)chars[0] >= 0x20 && !(state & (ControlMask | Mod1Mask))) {
			if (len + (size_t)n < sizeof text)
				memcpy(text + len, chars, (size_t)n), text[len + (size_t)n] = 0;
			text_draw();
		} else
			return 0;
		return 1;
	}
	if (sym == XK_Escape) {
		if (drag == D_TOOL || stage) {   /* (the shape being drawn: gone) */
			op_cancel();
			drag = D_NONE, stage = 0, npoly = 0;
		} else
			sel_drop();
		ui_damage(cw);
		return 1;
	}
	if (sel_on && (sym == XK_Delete || sym == XK_KP_Delete)) {
		canvas_clear_selection();
		return 1;
	}
	if (sel_on && (sym == XK_Left || sym == XK_Right || sym == XK_Up || sym == XK_Down) && !(state & ControlMask)) {
		if (sel_lift(0))
			return 1;
		sel.x += sym == XK_Left ? -1 : sym == XK_Right ? 1 : 0;
		sel.y += sym == XK_Up ? -1 : sym == XK_Down ? 1 : 0;
		sel_stamp();
		changed();
		return 1;
	}
	return 0;
}

/* ---------- the outside world ---------- */

void canvas_status(char *pos, size_t pn, char *size, size_t sn)
{
	*pos = *size = 0;
	if (mouse_x >= 0 && mouse_y >= 0 && mouse_x < P.img.w && mouse_y < P.img.h)
		snprintf(pos, pn, "%d,%d", mouse_x, mouse_y);
	if (drag == D_SEL_NEW || (drag == D_TOOL && P.tool >= T_LINE && P.tool != T_CURVE && P.tool != T_POLYGON) ||
	    (drag == D_TOOL && P.tool == T_TEXT))
		snprintf(size, sn, "%dx%d", abs(px1 - px0) + 1, abs(py1 - py0) + 1);
	else if (sel_on)
		snprintf(size, sn, "%dx%d", sel.w, sel.h);
	else if (drag == D_CANVAS)
		snprintf(size, sn, "%dx%d", size_w, size_h);
}

void canvas_tool_changed(void)
{
	canvas_finish();
	ui_damage(cw);
}

void canvas_on_change(void (*cb)(void)) { on_change = cb; }
void canvas_on_pick(void (*cb)(void)) { on_pick = cb; }

void canvas_layout(int x, int y, int w, int h)
{
	cw->x = x, cw->y = y, cw->w = w, cw->h = h;
}

Widget *canvas_new(UiWindow *uw)
{
	cw = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	cw->draw = draw;
	cw->event = event;
	cw->on_text = on_text;
	cw->right_drag = 1;
	cw->keep_ltr = 1;   /* (the picture, and its pixels' left and right, as they are, in a window laid out right to left) */
	return cw;
}

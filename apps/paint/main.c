/* Paint's window, as Windows 2000's: the tool box (each tool's options under it), the colour box along the bottom,
 * the canvas, the status bar; the menus and their dialogs (Flip and Rotate, Stretch and Skew, Attributes, Custom
 * Zoom, Edit Colors), and the Fonts bar of the text tool. Pictures are opened and saved through FFmpeg. */
#define _GNU_SOURCE
#include "recent.h"
#include "paint.h"
#include "adv.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "image.h"
#include "imgio.h"
#include "version.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <fontconfig/fontconfig.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define MENU_H 20
#define TOOLS_W 56
#define COLORS_H 48
#define STATUS_H 20
#define BTN 25

Paint P = {.fg = 0x000000, .bg = 0xffffff, .tool = T_PENCIL, .prev_tool = T_PENCIL, .line_w = 1, .brush = 1,
           .eraser = 1, .spray = 0, .fill_style = 0, .transparent = 0, .magnify = 2, .zoom = 1,
           .font_family = "Liberation Sans", .font_size = 12};

static UiWindow *win;
static Widget *menubar, *toolbox, *colorbox, *status, *canvas;
static int show_tools = 1, show_colors = 1, show_status = 1;
static int hover_tool = -1;

static uint32_t palette[28] = {
	0x000000, 0x808080, 0x800000, 0x808000, 0x008000, 0x008080, 0x000080, 0x800080, 0x808040, 0x004040, 0x0080ff,
	0x004080, 0x4000ff, 0x804000,
	0xffffff, 0xc0c0c0, 0xff0000, 0xffff00, 0x00ff00, 0x00ffff, 0x0000ff, 0xff00ff, 0xffff80, 0x00ff80, 0x80ffff,
	0x8080ff, 0xff0080, 0xff8040,
};

static const char *const tool_hints[NTOOLS] = {
	N_("Selects a free-form part of the picture to move, copy, or edit."),
	N_("Selects a rectangular part of the picture to move, copy, or edit."),
	N_("Erases a portion of the picture, using the selected eraser shape."),
	N_("Fills an area with the current drawing color."),
	N_("Picks up a color from the picture for drawing."),
	N_("Changes the magnification."),
	N_("Draws a free-form line one pixel wide."),
	N_("Draws using a brush with the selected shape and size."),
	N_("Draws using an airbrush of the selected size."),
	N_("Inserts text into the picture."),
	N_("Draws a straight line with the selected line width."),
	N_("Draws a curved line with the selected line width."),
	N_("Draws a rectangle with the selected fill style."),
	N_("Draws a polygon with the selected fill style."),
	N_("Draws an ellipse with the selected fill style."),
	N_("Draws a rounded rectangle with the selected fill style."),
};

static void fonts_bar(int show);
static int fonts_shown;
#define FONTS_H 30
static void ask_save_then(void (*then)(void));
static void title(void);

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

/* ---------- the tool box ---------- */

static void tool_rect(int i, int *x, int *y)
{
	*x = toolbox->x + 3 + i % 2 * BTN;
	*y = toolbox->y + 3 + i / 2 * BTN;
}

static void options_rect(int *x, int *y, int *w, int *h)
{
	*x = toolbox->x + 6, *y = toolbox->y + 3 + 8 * BTN + 6, *w = 41, *h = 66;
}

static void icon(Surface *s, int t, int x, int y)   /* (16 x 16) */
{
	Drawable d = s->pm;
	Display *dpy = ui_display();
	GC g = draw_gc();
	RGB k = C_TEXT;
	XSetForeground(dpy, g, pixel(k));
	XSetLineAttributes(dpy, g, 1, LineSolid, CapButt, JoinMiter);
	switch (t) {
	case T_FREESEL: {
		XPoint p[6] = {{(short)(x + 3), (short)(y + 2)}, {(short)(x + 13), (short)(y + 4)}, {(short)(x + 10), (short)(y + 8)},
		               {(short)(x + 14), (short)(y + 13)}, {(short)(x + 4), (short)(y + 14)}, {(short)(x + 3), (short)(y + 2)}};
		static char dash[2] = {2, 2};
		XSetDashes(dpy, g, 0, dash, 2);
		XSetLineAttributes(dpy, g, 1, LineOnOffDash, CapButt, JoinMiter);
		XDrawLines(dpy, d, g, p, 6, CoordModeOrigin);
		break;
	}
	case T_SELECT: {
		static char dash[2] = {2, 2};
		XSetDashes(dpy, g, 0, dash, 2);
		XSetLineAttributes(dpy, g, 1, LineOnOffDash, CapButt, JoinMiter);
		XDrawRectangle(dpy, d, g, x + 2, y + 3, 12, 10);
		break;
	}
	case T_ERASER:
		fill(d, x + 3, y + 5, 10, 7, (RGB){255, 200, 220});
		XDrawRectangle(dpy, d, g, x + 3, y + 5, 10, 7);
		fill(d, x + 3, y + 10, 10, 2, (RGB){128, 128, 128});
		break;
	case T_FILL:
		XFillPolygon(dpy, d, g, (XPoint[]){{(short)(x + 3), (short)(y + 8)}, {(short)(x + 8), (short)(y + 3)},
		                                  {(short)(x + 13), (short)(y + 8)}, {(short)(x + 8), (short)(y + 13)}},
		             4, Convex, CoordModeOrigin);
		fill(d, x + 6, y + 6, 4, 3, C_WINDOW);
		fill(d, x + 13, y + 9, 2, 4, (RGB){0, 0, 255});
		break;
	case T_PICK:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapButt, JoinMiter);
		XDrawLine(dpy, d, g, x + 3, y + 13, x + 10, y + 6);
		fill(d, x + 10, y + 2, 4, 4, k);
		break;
	case T_MAGNIFY:
		XSetLineAttributes(dpy, g, 2, LineSolid, CapButt, JoinMiter);
		XDrawArc(dpy, d, g, x + 2, y + 2, 8, 8, 0, 360 * 64);
		XSetLineAttributes(dpy, g, 3, LineSolid, CapButt, JoinMiter);
		XDrawLine(dpy, d, g, x + 9, y + 9, x + 14, y + 14);
		break;
	case T_PENCIL:
		XSetForeground(dpy, g, pixel((RGB){240, 200, 40}));
		XSetLineAttributes(dpy, g, 3, LineSolid, CapButt, JoinMiter);
		XDrawLine(dpy, d, g, x + 13, y + 2, x + 6, y + 9);
		XSetForeground(dpy, g, pixel(k));
		XFillPolygon(dpy, d, g, (XPoint[]){{(short)(x + 2), (short)(y + 14)}, {(short)(x + 4), (short)(y + 9)},
		                                  {(short)(x + 7), (short)(y + 12)}}, 3, Convex, CoordModeOrigin);
		break;
	case T_BRUSH:
		XSetForeground(dpy, g, pixel((RGB){128, 64, 0}));
		XSetLineAttributes(dpy, g, 2, LineSolid, CapButt, JoinMiter);
		XDrawLine(dpy, d, g, x + 14, y + 2, x + 8, y + 8);
		XSetForeground(dpy, g, pixel(k));
		XFillArc(dpy, d, g, x + 3, y + 8, 6, 6, 0, 360 * 64);
		break;
	case T_AIRBRUSH:
		fill(d, x + 9, y + 6, 5, 9, (RGB){128, 128, 128});
		fill(d, x + 10, y + 4, 3, 2, k);
		for (int i = 0; i < 6; i++)
			fill(d, x + 2 + (i * 5) % 6, y + 2 + (i * 3) % 6, 1, 1, k);
		break;
	case T_TEXT: {
		BFont *f = ui_font(1);
		font_draw(f, s, x + 4, y + 13, k, "A", 1);
		break;
	}
	case T_LINE:
		XDrawLine(dpy, d, g, x + 2, y + 14, x + 14, y + 2);
		break;
	case T_CURVE:
		XDrawArc(dpy, d, g, x + 2, y + 2, 12, 16, 90 * 64, 90 * 64);
		XDrawArc(dpy, d, g, x + 2, y - 2, 12, 16, 270 * 64, 90 * 64);
		break;
	case T_RECT:
		XDrawRectangle(dpy, d, g, x + 2, y + 4, 12, 9);
		break;
	case T_POLYGON: {
		XPoint p[6] = {{(short)(x + 2), (short)(y + 13)}, {(short)(x + 5), (short)(y + 3)}, {(short)(x + 10), (short)(y + 7)},
		               {(short)(x + 14), (short)(y + 3)}, {(short)(x + 13), (short)(y + 13)}, {(short)(x + 2), (short)(y + 13)}};
		XDrawLines(dpy, d, g, p, 6, CoordModeOrigin);
		break;
	}
	case T_ELLIPSE:
		XDrawArc(dpy, d, g, x + 1, y + 4, 14, 9, 0, 360 * 64);
		break;
	case T_ROUNDRECT:
		XDrawArc(dpy, d, g, x + 2, y + 4, 5, 5, 90 * 64, 90 * 64);
		XDrawArc(dpy, d, g, x + 9, y + 4, 5, 5, 0, 90 * 64);
		XDrawArc(dpy, d, g, x + 2, y + 8, 5, 5, 180 * 64, 90 * 64);
		XDrawArc(dpy, d, g, x + 9, y + 8, 5, 5, 270 * 64, 90 * 64);
		XDrawLine(dpy, d, g, x + 5, y + 4, x + 11, y + 4);
		XDrawLine(dpy, d, g, x + 5, y + 13, x + 11, y + 13);
		XDrawLine(dpy, d, g, x + 2, y + 7, x + 2, y + 10);
		XDrawLine(dpy, d, g, x + 14, y + 7, x + 14, y + 10);
		break;
	}
	XSetLineAttributes(dpy, g, 0, LineSolid, CapButt, JoinMiter);
}

/* the options a tool has: how many, and the one chosen */
static int options_of(int t, int **value)
{
	switch (t) {
	case T_FREESEL: case T_SELECT: case T_TEXT: *value = &P.transparent; return 2;
	case T_ERASER: *value = &P.eraser; return 4;
	case T_MAGNIFY: *value = &P.magnify; return 4;
	case T_BRUSH: *value = &P.brush; return 12;
	case T_AIRBRUSH: *value = &P.spray; return 3;
	case T_LINE: case T_CURVE: *value = &P.line_w; return 5;
	case T_RECT: case T_POLYGON: case T_ELLIPSE: case T_ROUNDRECT: *value = &P.fill_style; return 3;
	}
	*value = NULL;
	return 0;
}

/* option i's place in the box */
static void option_rect(int t, int n, int i, int *x, int *y, int *w, int *h)
{
	int bx, by, bw, bh;
	options_rect(&bx, &by, &bw, &bh);
	if (t == T_BRUSH)   /* (three across, four down) */
		*w = 13, *h = 16, *x = bx + 1 + i % 3 * 13, *y = by + 1 + i / 3 * 16;
	else
		*w = bw - 4, *h = (bh - 4) / n, *x = bx + 2, *y = by + 2 + i * *h;
}

static void draw_option(Pixmap pm, Surface *s, int t, int i, int x, int y, int w, int h, int on)
{
	RGB k = on ? C_SELTEXT : C_TEXT;
	if (on)
		fill(pm, x, y, w, h, C_SELECT);
	int cx = x + w / 2, cy = y + h / 2;
	switch (t) {
	case T_FREESEL: case T_SELECT: case T_TEXT:   /* (opaque: shapes on a box; transparent: shapes alone) */
		if (!i)
			fill(pm, cx - 13, cy - 10, 26, 20, C_WINDOW);
		fill(pm, cx - 9, cy - 6, 8, 8, (RGB){255, 0, 0});
		fill(pm, cx - 3, cy - 1, 10, 7, (RGB){0, 0, 255});
		fill(pm, cx + 2, cy - 8, 6, 6, (RGB){0, 160, 0});
		break;
	case T_ERASER: {
		int s4 = (int[]){4, 6, 8, 10}[i];
		fill(pm, cx - s4 / 2, cy - s4 / 2, s4, s4, k);
		break;
	}
	case T_MAGNIFY: {
		char t2[8];
		snprintf(t2, sizeof t2, "%dx", (int[]){1, 2, 6, 8}[i]);
		BFont *f = ui_font(0);
		font_draw(f, s, cx - font_width(f, t2, -1) / 2, cy - font_height(f) / 2 + font_ascent(f), k, t2, -1);
		break;
	}
	case T_BRUSH: {
		int shape = i / 3, sz = (int[]){7, 4, 1, 8, 5, 2, 8, 5, 2, 8, 5, 2}[i];
		if (shape == 0)
			for (int dy = -sz / 2; dy <= sz / 2; dy++)
				for (int dx = -sz / 2; dx <= sz / 2; dx++)
					if (dx * dx + dy * dy <= (sz / 2) * (sz / 2) + 1)
						fill(pm, cx + dx, cy + dy, 1, 1, k);
		if (shape == 1)
			fill(pm, cx - sz / 2, cy - sz / 2, sz, sz, k);
		if (shape == 2)
			line(pm, cx - sz / 2, cy + sz / 2, cx + sz / 2, cy - sz / 2, k);
		if (shape == 3)
			line(pm, cx - sz / 2, cy - sz / 2, cx + sz / 2, cy + sz / 2, k);
		break;
	}
	case T_AIRBRUSH: {
		int r = (int[]){4, 6, 8}[i];
		for (int k2 = 0; k2 < r * 3; k2++) {
			int dx = (k2 * 7919) % (2 * r + 1) - r, dy = (k2 * 104729) % (2 * r + 1) - r;
			if (dx * dx + dy * dy <= r * r)
				fill(pm, cx + dx, cy + dy, 1, 1, k);
		}
		break;
	}
	case T_LINE: case T_CURVE:
		fill(pm, x + 4, cy - i / 2, w - 8, i + 1, k);
		break;
	case T_RECT: case T_POLYGON: case T_ELLIPSE: case T_ROUNDRECT:
		if (i == 1)
			fill(pm, x + 5, y + 4, w - 10, h - 8, C_SHADOW);
		if (i == 2)
			fill(pm, x + 5, y + 4, w - 10, h - 8, k);
		else {
			XSetForeground(ui_display(), draw_gc(), pixel(k));
			XDrawRectangle(ui_display(), pm, draw_gc(), x + 5, y + 4, (unsigned)(w - 11), (unsigned)(h - 9));
		}
		break;
	}
}

static void draw_tools(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_FACE);
	for (int i = 0; i < NTOOLS; i++) {
		int x, y;
		tool_rect(i, &x, &y);
		int on = P.tool == i;
		if (on)
			dither(pm, x + 1, y + 1, BTN - 2, BTN - 2);
		bevel(pm, x, y, BTN, BTN, on ? BEVEL_PRESSED : BEVEL_RAISED);
		icon(s, i, x + 4 + on, y + 4 + on);
	}
	int bx, by, bw, bh;
	options_rect(&bx, &by, &bw, &bh);
	bevel(pm, bx, by, bw, bh, BEVEL_THIN_IN);
	int *val, n = options_of(P.tool, &val);
	for (int i = 0; i < n; i++) {
		int x, y, ow, oh;
		option_rect(P.tool, n, i, &x, &y, &ow, &oh);
		int v = P.tool == T_LINE || P.tool == T_CURVE ? *val - 1 : *val;
		draw_option(pm, s, P.tool, i, x, y, ow, oh, v == i);
	}
}

static void status_text(void);

static void choose_tool(int t)
{
	if (t == P.tool)
		return;
	canvas_tool_changed();
	if (P.tool != T_PICK)
		P.prev_tool = P.tool;
	P.tool = t;
	fonts_bar(t == T_TEXT);
	ui_damage(toolbox);
	status_text();
}

static int tools_event(Widget *w, XEvent *e)
{
	(void)w;
	int mx = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, my = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y;
	int over = -1;
	for (int i = 0; i < NTOOLS; i++) {
		int x, y;
		tool_rect(i, &x, &y);
		if (mx >= x && my >= y && mx < x + BTN && my < y + BTN)
			over = i;
	}
	if (e->type == MotionNotify) {
		if (over != hover_tool) {
			hover_tool = over;
			status_text();
		}
		return 1;
	}
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;
	if (over >= 0) {
		choose_tool(over);
		return 1;
	}
	int *val, n = options_of(P.tool, &val);
	for (int i = 0; i < n; i++) {
		int x, y, ow, oh;
		option_rect(P.tool, n, i, &x, &y, &ow, &oh);
		if (mx >= x && my >= y && mx < x + ow && my < y + oh) {
			*val = P.tool == T_LINE || P.tool == T_CURVE ? i + 1 : i;
			ui_damage(toolbox);
		}
	}
	return 1;
}

/* ---------- the colour box ---------- */

static void swatch_rect(int i, int *x, int *y)
{
	*x = colorbox->x + 36 + i % 14 * 16;
	*y = colorbox->y + 8 + i / 14 * 16;
}

static void draw_colors(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_FACE);
	/* the two colours: the foreground over the background */
	int x = w->x + 4, y = w->y + 8;
	fill(pm, x, y, 30, 32, C_HILIGHT);
	bevel(pm, x, y, 30, 32, BEVEL_THIN_IN);
	dither(pm, x + 1, y + 1, 28, 30);
	fill(pm, x + 12, y + 13, 13, 13, rgb(P.bg));
	bevel(pm, x + 11, y + 12, 15, 15, BEVEL_THIN_OUT);
	fill(pm, x + 5, y + 5, 13, 13, rgb(P.fg));
	bevel(pm, x + 4, y + 4, 15, 15, BEVEL_THIN_OUT);
	for (int i = 0; i < 28; i++) {
		swatch_rect(i, &x, &y);
		fill(pm, x + 2, y + 2, 12, 12, rgb(palette[i]));
		bevel(pm, x, y, 16, 16, BEVEL_SUNKEN);
	}
}

static int editing_swatch = -1;
static void edit_colors(uint32_t start);
static Time colors_last;
static int colors_last_i = -1;

static int colors_event(Widget *w, XEvent *e)
{
	(void)w;
	if (e->type != ButtonPress || (e->xbutton.button != Button1 && e->xbutton.button != Button3))
		return 1;
	for (int i = 0; i < 28; i++) {
		int x, y;
		swatch_rect(i, &x, &y);
		if (e->xbutton.x >= x && e->xbutton.y >= y && e->xbutton.x < x + 16 && e->xbutton.y < y + 16) {
			if (e->xbutton.button == Button3)
				P.bg = palette[i];
			else
				P.fg = palette[i];
			if (e->xbutton.button == Button1 && i == colors_last_i && e->xbutton.time - colors_last < 400) {
				editing_swatch = i;   /* (a double-click: that colour edited) */
				edit_colors(palette[i]);
			}
			colors_last = e->xbutton.time, colors_last_i = i;
			ui_damage(colorbox);
			canvas_text_font_changed();
			return 1;
		}
	}
	return 1;
}

/* ---------- the status bar ---------- */

static void draw_status(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	char pos[32], size[32];
	canvas_status(pos, sizeof pos, size, sizeof size);
	const char *hint = hover_tool >= 0 ? _(tool_hints[hover_tool]) : _("For Help, click Help Topics on the Help Menu.");
	BFont *f = ui_font(0);
	int pw = 110, sw = 110, hw = w->w - pw - sw - 8;
	if (hw < 0) hw = 0;
	int y = w->y + 2, h = w->h - 3, base = y + (h - font_height(f)) / 2 + font_ascent(f);
	if (hw > 2) {
		bevel(s->pm, w->x + 2, y, hw, h, BEVEL_THIN_IN);
		if (hw > 8)
			font_draw_fit(f, s, w->x + 6, base, hw - 8, C_TEXT, hint);
	}
	if (w->x + 4 + hw + pw <= w->x + w->w) {
		bevel(s->pm, w->x + 4 + hw, y, pw, h, BEVEL_THIN_IN);
		font_draw_fit(f, s, w->x + 8 + hw, base, pw - 8, C_TEXT, pos);
	}
	if (w->x + 6 + hw + pw + sw - 2 <= w->x + w->w) {
		bevel(s->pm, w->x + 6 + hw + pw, y, sw - 2, h, BEVEL_THIN_IN);
		font_draw_fit(f, s, w->x + 10 + hw + pw, base, sw - 10, C_TEXT, size);
	}
}

static void status_text(void)
{
	if (show_status)
		ui_damage(status);
}

static void canvas_changed_cb(void)
{
	status_text();
	title();
}

static void picked(void)
{
	ui_damage(colorbox);
	ui_damage(toolbox);
	fonts_bar(P.tool == T_TEXT);
}

/* ---------- layout ---------- */

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	int tw = show_tools ? TOOLS_W : 0, ch = show_colors ? COLORS_H : 0, sh = show_status ? STATUS_H : 0;
	int top = MENU_H + (fonts_shown ? FONTS_H : 0);
	int ch_rem = H - top - ch - sh;
	if (ch_rem < 1) ch_rem = 1;
	int cw_rem = W - tw;
	if (cw_rem < 1) cw_rem = 1;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	toolbox->x = 0, toolbox->y = top, toolbox->w = TOOLS_W, toolbox->h = ch_rem;
	toolbox->hidden = !show_tools;
	colorbox->x = 0, colorbox->y = H - sh - COLORS_H, colorbox->w = W, colorbox->h = COLORS_H;
	colorbox->hidden = !show_colors;
	status->x = 0, status->y = H - STATUS_H, status->w = W, status->h = STATUS_H;
	status->hidden = !show_status;
	canvas_layout(tw, top, cw_rem, ch_rem);
}

static void title(void)
{
	char t[600];
	const char *name = *P.path ? strrchr(P.path, '/') ? strrchr(P.path, '/') + 1 : P.path : _("untitled");
	snprintf(t, sizeof t, "%s%.400s - %s", P.modified ? "*" : "", name, _("Paint"));
	Display *d = ui_display();
	XStoreName(d, win->xwin, t);
	XChangeProperty(d, win->xwin, XInternAtom(d, "_NET_WM_NAME", False), XInternAtom(d, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

/* ---------- files ---------- */

static const char *const open_exts[] = {".png", ".jpg", ".jpeg", ".jpe", ".bmp", ".dib", ".gif", ".tif", ".tiff",
                                        ".webp", ".ico", ".tga", ".pcx", ".ppm", ".pgm", ".pbm", ".jxl", ".avif", NULL};
static const char *const open_exts_layered[] = {".png", ".jpg", ".jpeg", ".jpe", ".bmp", ".dib", ".gif", ".tif", ".tiff",
                                                ".webp", ".ico", ".tga", ".pcx", ".ppm", ".pgm", ".pbm", ".jxl", ".avif",
                                                ".ora", ".psd", NULL};   /* (File > Open: layered files go to advanced mode) */
static const char *const save_types[] = {"PNG (*.png)", "JPEG (*.jpg)", "24-bit Bitmap (*.bmp)", "GIF (*.gif)",
                                         "TIFF (*.tif)", "WebP (*.webp)"};
static const char *const save_exts[] = {".png", ".jpg", ".bmp", ".gif", ".tif", ".webp"};

static void error_box(const char *path, const char *why)
{
	char t[4400];
	snprintf(t, sizeof t, "%.4000s\n%.300s", path, why);
	ui_message(_("Paint"), t);
}

static void advanced_remember(int turn_on)
{
	char path[1024];
	config_path(path, sizeof path, "paint.conf");
	Config *c = config_load(path);
	config_set_bool(c, "paint", "advanced", turn_on);
	config_save(c, path);
	config_free(c);
}

static int open_file(const char *path)
{
	if (doc_layered_file(path)) {   /* (layers: advanced mode's, the only one that keeps them) */
		if (!adv_on()) {
			canvas_finish();
			fonts_bar(0);
			advanced_remember(1);
		}
		return adv_open(win, path, P.modified || *P.path);
	}
	Image im;
	char err[256] = "";
	if (imgio_load(path, &im, err, sizeof err)) {
		error_box(path, *err ? err : _("Paint cannot read this file."));
		return -1;
	}
	canvas_load(&im);
	char real[PATH_MAX];
	snprintf(P.path, sizeof P.path, "%s", realpath(path, real) ? real : path);
	P.modified = 0;
	recent_note(P.path, "Paint", "deskpad-paint %f");
	title();
	return 0;
}

static void opened(const char *path)
{
	open_file(path);
}

static void (*after_save)(void);

static int write_file(const char *path)
{
	canvas_finish();
	char err[256] = "";
	if (imgio_save(path, &P.img, 92, err, sizeof err)) {
		error_box(path, err);
		return -1;
	}
	return 0;
}

static void saved_as(const char *path, int type)
{
	(void)type;
	if (write_file(path))
		return;
	snprintf(P.path, sizeof P.path, "%s", path);
	P.modified = 0;
	recent_note(P.path, "Paint", "deskpad-paint %f");
	title();
	void (*then)(void) = after_save;
	after_save = NULL;
	if (then)
		then();
}

static void save_as(void)
{
	char dir[PATH_MAX], name[300];
	int type = 0;
	if (*P.path) {
		snprintf(dir, sizeof dir, "%s", P.path);
		const char *b = strrchr(P.path, '/');
		snprintf(name, sizeof name, "%.250s", b ? b + 1 : P.path);
		int k = imgio_kind(P.path);
		const char *dot = strrchr(name, '.');
		for (int i = 0; dot && i < 6; i++)
			if (!strcasecmp(dot, save_exts[i]) || (k >= 0 && !strcasecmp(dot, ".jpeg") && i == 1))
				type = i;
	} else {
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		snprintf(name, sizeof name, "%s.png", _("untitled"));
	}
	file_save_as(win, dir, name, save_types, save_exts, 6, type, saved_as);
}

static void save(void)
{
	if (!*P.path || imgio_kind(P.path) < 0) {   /* (a kind FFmpeg can only read: saved as another) */
		save_as();
		return;
	}
	if (write_file(P.path))
		return;
	P.modified = 0;
	title();
	void (*then)(void) = after_save;
	after_save = NULL;
	if (then)
		then();
}

static void new_picture(void)
{
	Image im;
	if (img_alloc(&im, 640, 480))
		return;
	img_fill_rect(&im, 0, 0, 640, 480, P.bg | 0xff000000);
	canvas_load(&im);
	*P.path = 0;
	P.modified = 0;
	title();
}

static void open_dialog(void)
{
	char dir[PATH_MAX];
	if (*P.path)
		snprintf(dir, sizeof dir, "%s", P.path);
	else if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	file_browse(win, dir, open_exts_layered, "image-x-generic", opened);
}

/* Set As Wallpaper: the picture saved where Deskpad keeps it, then the desktop told */
static void wallpaper(int tiled)
{
	canvas_finish();
	char dir[PATH_MAX], path[PATH_MAX + 64];
	const char *x = getenv("XDG_DATA_HOME");
	if (x && *x == '/')
		snprintf(dir, sizeof dir, "%s/deskpad", x);
	else
		snprintf(dir, sizeof dir, "%s/.local/share/deskpad", getenv("HOME") ? getenv("HOME") : "/tmp");
	char p2[PATH_MAX];
	snprintf(p2, sizeof p2, "%s", dir);
	for (char *s = p2 + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p2, 0755);
			*s = '/';
		}
	mkdir(p2, 0755);
	snprintf(path, sizeof path, "%s/Paint Wallpaper.png", dir);
	if (write_file(path))
		return;
	char conf[1024];
	config_path(conf, sizeof conf, "deskpad.conf");
	Config *c = config_load(conf);
	config_set(c, "desktop", "wallpaper", path);
	config_set(c, "desktop", "fit", image_fits[tiled ? 3 : 2]);
	config_save(c, conf);
	config_free(c);
	ui_deskpad_command("reload");
}

/* ---------- Save changes? ---------- */

static UiWindow *ask_win;
static void (*ask_then)(void);

static void ask_close(void)
{
	if (ask_win)
		ui_close(ask_win);
}

static void ask_yes(Widget *w)
{
	(void)w;
	void (*then)(void) = ask_then;
	ask_then = NULL;
	ask_close();
	after_save = then;
	save();
}

static void ask_no(Widget *w)
{
	(void)w;
	void (*then)(void) = ask_then;
	ask_then = NULL;
	ask_close();
	if (then)
		then();
}

static void ask_cancel(Widget *w)
{
	(void)w;
	ask_then = NULL;
	ask_close();
}

static void ask_gone(UiWindow *uw)
{
	(void)uw;
	ask_win = NULL;
}

static void ask_save_then(void (*then)(void))
{
	if (!P.modified) {
		then();
		return;
	}
	if (ask_win)
		return;
	char t[600];
	const char *base = strrchr(P.path, '/');   /* (its name alone, as Windows asks) */
	snprintf(t, sizeof t, _("Save changes to %.400s?"), *P.path ? (base ? base + 1 : P.path) : _("untitled"));
	ask_then = then;
	ask_win = ui_window(_("Paint"), 340, 100, 1);
	if (!ask_win)
		return;
	ask_win->on_destroy = ask_gone;
	ui_add(ask_win, UI_LABEL, 16, 18, 308, 30, t);
	Widget *y = ui_add(ask_win, UI_BUTTON, 340 - 3 * 81 - 10, 62, 75, 23, _("Yes"));
	y->is_default = 1;
	y->on_change = ask_yes;
	Widget *n = ui_add(ask_win, UI_BUTTON, 340 - 2 * 81 - 10, 62, 75, 23, _("No"));
	n->on_change = ask_no;
	Widget *c = ui_add(ask_win, UI_BUTTON, 340 - 81 - 10, 62, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = ask_cancel;
	XSetTransientForHint(ui_display(), ask_win->xwin, win->xwin);
	ui_show(ask_win);
}

static void quit_now(void)
{
	ui_quit();   /* (every window of it: a dialog left open doesn't keep it running) */
}

static void adv_close_answered(int yes, void *arg)
{
	(void)arg;
	if (yes)
		quit_now();
}

static void closed(UiWindow *uw)
{
	(void)uw;
	if (adv_on()) {   /* (advanced mode's pictures: asked about together) */
		if (adv_unsaved())
			ui_confirm(_("Paint"), _("Some pictures have changes that weren't saved. Close Paint anyway?"), "dialog-warning",
			           _("Close"), _("Cancel"), adv_close_answered, NULL);
		else
			quit_now();
		return;
	}
	ask_save_then(quit_now);
}

/* ---------- small dialogs ---------- */

static UiWindow *dlg;
static Widget *dlg_w[8];
static void (*dlg_ok_fn)(void);

static void dlg_ok(Widget *w)
{
	(void)w;
	void (*fn)(void) = dlg_ok_fn;
	if (fn)
		fn();
}

static void dlg_cancel(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static UiWindow *dlg_new(const char *t, int w, int h, void (*ok)(void))
{
	if (dlg)
		ui_close(dlg);
	dlg = ui_window(t, w, h, 1);
	if (!dlg)
		return NULL;
	dlg->on_destroy = dlg_gone;
	dlg_ok_fn = ok;
	Widget *o = ui_add(dlg, UI_BUTTON, w - 10 - 75, 10, 75, 23, _("OK"));
	o->is_default = 1;
	o->on_change = dlg_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, w - 10 - 75, 38, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = dlg_cancel;
	XSetTransientForHint(ui_display(), dlg->xwin, win->xwin);
	return dlg;
}

/* Flip and Rotate */
static void flip_ok(void)
{
	int angle = dlg_w[3]->value ? 1 : dlg_w[4]->value ? 2 : 3;
	int mode = dlg_w[0]->value ? 0 : dlg_w[1]->value ? 1 : 2;
	ui_close(dlg);
	if (mode == 0)
		canvas_flip(1);
	else if (mode == 1)
		canvas_flip(0);
	else
		canvas_rotate(angle);
}

static void radio_rotate(Widget *w)
{
	for (int i = 3; i < 6; i++)
		dlg_w[i]->disabled = !dlg_w[2]->value;
	ui_redraw(w->win);
}

static void flip_dialog(void)
{
	UiWindow *d = dlg_new(_("Flip and Rotate"), 300, 150, flip_ok);
	if (!d)
		return;
	ui_add(d, UI_GROUP, 10, 6, 196, 134, _("Flip or rotate"));
	const char *names[3] = {_("Flip horizontal"), _("Flip vertical"), _("Rotate by angle")};
	for (int i = 0; i < 3; i++) {
		dlg_w[i] = ui_add(d, UI_RADIO, 20, 26 + i * 22, 170, 18, names[i]);
		dlg_w[i]->group = 1;
		dlg_w[i]->on_change = radio_rotate;
	}
	const char *angles[3] = {"90\xc2\xb0", "180\xc2\xb0", "270\xc2\xb0"};
	for (int i = 0; i < 3; i++) {
		dlg_w[3 + i] = ui_add(d, UI_RADIO, 44, 92 + i * 16, 100, 16, angles[i]);
		dlg_w[3 + i]->group = 2;
		dlg_w[3 + i]->disabled = 1;
	}
	dlg_w[0]->value = 1;
	dlg_w[3]->value = 1;
	ui_show(d);
}

/* Stretch and Skew */
static void stretch_ok(void)
{
	int sx = atoi(dlg_w[0]->text), sy = atoi(dlg_w[1]->text), kx = atoi(dlg_w[2]->text), ky = atoi(dlg_w[3]->text);
	if (sx < 1 || sx > 500 || sy < 1 || sy > 500) {
		ui_message(_("Paint"), _("Please enter a stretch between 1 and 500."));
		return;
	}
	if (kx < -89 || kx > 89 || ky < -89 || ky > 89) {
		ui_message(_("Paint"), _("Please enter a skew between -89 and 89."));
		return;
	}
	ui_close(dlg);
	canvas_stretch(sx, sy, kx, ky);
}

static void stretch_dialog(void)
{
	UiWindow *d = dlg_new(_("Stretch and Skew"), 320, 200, stretch_ok);
	if (!d)
		return;
	ui_add(d, UI_GROUP, 10, 6, 210, 82, _("Stretch"));
	ui_add(d, UI_LABEL, 22, 30, 90, 16, _("Horizontal:"));
	dlg_w[0] = ui_add(d, UI_EDIT, 120, 26, 50, 21, "100");
	ui_add(d, UI_LABEL, 176, 30, 30, 16, "%");
	ui_add(d, UI_LABEL, 22, 58, 90, 16, _("Vertical:"));
	dlg_w[1] = ui_add(d, UI_EDIT, 120, 54, 50, 21, "100");
	ui_add(d, UI_LABEL, 176, 58, 30, 16, "%");
	ui_add(d, UI_GROUP, 10, 98, 210, 82, _("Skew"));
	ui_add(d, UI_LABEL, 22, 122, 90, 16, _("Horizontal:"));
	dlg_w[2] = ui_add(d, UI_EDIT, 120, 118, 50, 21, "0");
	ui_add(d, UI_LABEL, 176, 122, 60, 16, _("Degrees"));
	ui_add(d, UI_LABEL, 22, 150, 90, 16, _("Vertical:"));
	dlg_w[3] = ui_add(d, UI_EDIT, 120, 146, 50, 21, "0");
	ui_add(d, UI_LABEL, 176, 150, 60, 16, _("Degrees"));
	d->focus = dlg_w[0];
	dlg_w[0]->all_selected = 1;
	ui_show(d);
}

/* Attributes: the picture's size */
static void attributes_ok(void)
{
	int w = atoi(dlg_w[0]->text), h = atoi(dlg_w[1]->text);
	if (w < 1 || h < 1 || w > 16384 || h > 16384) {
		ui_message(_("Paint"), _("Please enter a width and height between 1 and 16384."));
		return;
	}
	ui_close(dlg);
	canvas_resize(w, h);
}

static void attributes_default(Widget *w)
{
	(void)w;
	int sw, sh;
	ui_screen_size(&sw, &sh);
	char t[16];
	snprintf(t, sizeof t, "%d", sw);
	ui_set_text(dlg_w[0], t);
	snprintf(t, sizeof t, "%d", sh);
	ui_set_text(dlg_w[1], t);
	ui_redraw(dlg);
}

static void attributes_dialog(void)
{
	UiWindow *d = dlg_new(_("Attributes"), 300, 130, attributes_ok);
	if (!d)
		return;
	char t[64];
	ui_add(d, UI_LABEL, 12, 14, 90, 16, _("Width:"));
	snprintf(t, sizeof t, "%d", P.img.w);
	dlg_w[0] = ui_add(d, UI_EDIT, 80, 10, 70, 21, t);
	ui_add(d, UI_LABEL, 12, 44, 90, 16, _("Height:"));
	snprintf(t, sizeof t, "%d", P.img.h);
	dlg_w[1] = ui_add(d, UI_EDIT, 80, 40, 70, 21, t);
	ui_add(d, UI_LABEL, 156, 14, 50, 16, _("pixels"));
	ui_add(d, UI_LABEL, 156, 44, 50, 16, _("pixels"));
	Widget *def = ui_add(d, UI_BUTTON, 300 - 10 - 75, 66, 75, 23, _("Default"));
	def->on_change = attributes_default;
	struct stat st;
	if (*P.path && stat(P.path, &st) == 0) {
		char s[128];
		snprintf(s, sizeof s, _("Size on disk: %lld bytes"), (long long)st.st_size);
		ui_add(d, UI_LABEL, 12, 80, 200, 16, s);
	}
	d->focus = dlg_w[0];
	dlg_w[0]->all_selected = 1;
	ui_show(d);
}

/* Custom Zoom */
static void zoom_ok(void)
{
	static const int z[5] = {1, 2, 4, 6, 8};
	for (int i = 0; i < 5; i++)
		if (dlg_w[i]->value) {
			ui_close(dlg);
			canvas_set_zoom(z[i], -1, -1);
			return;
		}
}

static void zoom_dialog(void)
{
	UiWindow *d = dlg_new(_("Custom Zoom"), 260, 150, zoom_ok);
	if (!d)
		return;
	char t[64];
	snprintf(t, sizeof t, _("Current zoom: %d%%"), P.zoom * 100);
	ui_add(d, UI_LABEL, 12, 12, 150, 16, t);
	ui_add(d, UI_GROUP, 10, 34, 160, 106, _("Zoom to"));
	static const int z[5] = {1, 2, 4, 6, 8};
	for (int i = 0; i < 5; i++) {
		snprintf(t, sizeof t, "%d%%", z[i] * 100);
		dlg_w[i] = ui_add(d, UI_RADIO, 20 + i / 3 * 70, 54 + i % 3 * 26, 64, 18, t);
		dlg_w[i]->group = 1;
		dlg_w[i]->value = z[i] == P.zoom;
	}
	ui_show(d);
}

/* ---------- Edit Colors ---------- */

static UiWindow *ec_win;
static Widget *ec_spec, *ec_lum, *ec_r, *ec_g, *ec_b, *ec_prev;
static double ec_h, ec_s, ec_l;   /* (0..1) */

static uint32_t hsl_rgb(double h, double s, double l)
{
	double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q, c[3];
	double t[3] = {h + 1.0 / 3, h, h - 1.0 / 3};
	for (int i = 0; i < 3; i++) {
		double x = t[i] < 0 ? t[i] + 1 : t[i] > 1 ? t[i] - 1 : t[i];
		c[i] = x < 1.0 / 6 ? p + (q - p) * 6 * x : x < 0.5 ? q : x < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - x) * 6 : p;
	}
	return (uint32_t)(c[0] * 255 + 0.5) << 16 | (uint32_t)(c[1] * 255 + 0.5) << 8 | (uint32_t)(c[2] * 255 + 0.5);
}

static void rgb_hsl(uint32_t c, double *h, double *s, double *l)
{
	double r = (c >> 16 & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c & 255) / 255.0;
	double mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
	*l = (mx + mn) / 2;
	if (mx == mn) {
		*h = *s = 0;
		return;
	}
	double d = mx - mn;
	*s = *l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
	*h = mx == r ? (g - b) / d + (g < b ? 6 : 0) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
	*h /= 6;
}

static uint32_t ec_color(void) { return hsl_rgb(ec_h, ec_s, ec_l); }

static void ec_fields(void)
{
	uint32_t c = ec_color();
	char t[8];
	snprintf(t, sizeof t, "%u", c >> 16 & 255);
	ui_set_text(ec_r, t);
	snprintf(t, sizeof t, "%u", c >> 8 & 255);
	ui_set_text(ec_g, t);
	snprintf(t, sizeof t, "%u", c & 255);
	ui_set_text(ec_b, t);
	ui_damage(ec_spec);
	ui_damage(ec_lum);
	ui_damage(ec_prev);
	ui_redraw(ec_win);
}

static void draw_spec(Widget *w, Surface *s)   /* (hue across, saturation up) */
{
	static Image spec;   /* (worked out once: it never changes) */
	if (!spec.px && !img_alloc(&spec, w->w - 2, w->h - 2))
		for (int y = 0; y < spec.h; y++)
			for (int x = 0; x < spec.w; x++)
				spec.px[(size_t)y * (size_t)spec.w + (size_t)x] =
				    0xff000000 | hsl_rgb((double)x / spec.w, 1 - (double)y / spec.h, 0.5);
	if (spec.px) {
		static Pixmap pm;
		Display *d = ui_display();
		if (!pm) {
			pm = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)spec.w, (unsigned)spec.h,
			                   (unsigned)DefaultDepth(d, DefaultScreen(d)));
			draw_scratch_begin();
			img_upload(&spec, d, pm, draw_gc(), 0, 0, spec.w, spec.h);
			draw_scratch_end();
		}
		XCopyArea(d, pm, s->pm, draw_gc(), 0, 0, (unsigned)spec.w, (unsigned)spec.h, w->x + 1, w->y + 1);
	}
	bevel(s->pm, w->x - 1, w->y - 1, w->w + 2, w->h + 2, BEVEL_SUNKEN);
	int cx = w->x + 1 + (int)(ec_h * (w->w - 2)), cy = w->y + 1 + (int)((1 - ec_s) * (w->h - 2));
	fill(s->pm, cx - 8, cy - 1, 6, 3, C_TEXT), fill(s->pm, cx + 3, cy - 1, 6, 3, C_TEXT);
	fill(s->pm, cx - 1, cy - 8, 3, 6, C_TEXT), fill(s->pm, cx - 1, cy + 3, 3, 6, C_TEXT);
}

static void draw_lum(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	for (int y = 0; y < w->h - 2; y++)
		fill(s->pm, w->x + 1, w->y + 1 + y, 12, 1, rgb(hsl_rgb(ec_h, ec_s, 1 - (double)y / (w->h - 3))));
	int ay = w->y + 1 + (int)((1 - ec_l) * (w->h - 3));
	for (int i = 0; i < 5; i++)
		line(s->pm, w->x + 16 + i, ay - i, w->x + 16 + i, ay + i, C_TEXT);
}

static void draw_prev(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, rgb(ec_color()));
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
}

static int spec_event(Widget *w, XEvent *e)
{
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y;
	if (e->type == MotionNotify ? !(e->xmotion.state & Button1Mask) : e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;   /* (the pointer only passing over it picks nothing) */
	if (w == ec_spec) {
		ec_h = (double)(x - w->x) / (w->w - 2), ec_s = 1 - (double)(y - w->y) / (w->h - 2);
		ec_h = ec_h < 0 ? 0 : ec_h > 1 ? 1 : ec_h;
		ec_s = ec_s < 0 ? 0 : ec_s > 1 ? 1 : ec_s;
	} else {
		ec_l = 1 - (double)(y - w->y) / (w->h - 3);
		ec_l = ec_l < 0 ? 0 : ec_l > 1 ? 1 : ec_l;
	}
	ec_fields();
	return 1;
}

static void ec_typed(Widget *w)
{
	(void)w;
	int r = atoi(ec_r->text), g = atoi(ec_g->text), b = atoi(ec_b->text);
	r = r < 0 ? 0 : r > 255 ? 255 : r, g = g < 0 ? 0 : g > 255 ? 255 : g, b = b < 0 ? 0 : b > 255 ? 255 : b;
	rgb_hsl((uint32_t)(r << 16 | g << 8 | b), &ec_h, &ec_s, &ec_l);
	ui_damage(ec_spec);
	ui_damage(ec_lum);
	ui_damage(ec_prev);
	ui_redraw(ec_win);
}

static void ec_ok(Widget *w)
{
	(void)w;
	int rgb3[3] = {atoi(ec_r->text), atoi(ec_g->text), atoi(ec_b->text)};
	for (int i = 0; i < 3; i++)
		rgb3[i] = rgb3[i] < 0 ? 0 : rgb3[i] > 255 ? 255 : rgb3[i];
	uint32_t c = (uint32_t)rgb3[0] << 16 | (uint32_t)rgb3[1] << 8 | (uint32_t)rgb3[2];
	P.fg = c;
	if (editing_swatch >= 0 && editing_swatch < 28)
		palette[editing_swatch] = c;
	ui_close(ec_win);
	ui_damage(colorbox);
}

static void ec_cancel(Widget *w)
{
	(void)w;
	ui_close(ec_win);
}

static void ec_gone(UiWindow *uw)
{
	(void)uw;
	ec_win = NULL;
	editing_swatch = -1;
}

static void edit_colors(uint32_t start)
{
	if (ec_win)
		ui_close(ec_win);
	ec_win = ui_window(_("Edit Colors"), 353, 250, 1);
	if (!ec_win)
		return;
	ec_win->on_destroy = ec_gone;
	rgb_hsl(start, &ec_h, &ec_s, &ec_l);
	ec_spec = ui_add(ec_win, UI_CUSTOM, 12, 12, 222, 170, "");
	ec_spec->draw = draw_spec;
	ec_spec->event = spec_event;
	ec_lum = ui_add(ec_win, UI_CUSTOM, 244, 10, 24, 174, "");
	ec_lum->draw = draw_lum;
	ec_lum->event = spec_event;
	ec_prev = ui_add(ec_win, UI_CUSTOM, 12, 192, 60, 42, "");
	ec_prev->draw = draw_prev;
	const char *n[3] = {_("Red:"), _("Green:"), _("Blue:")};
	Widget **f[3] = {&ec_r, &ec_g, &ec_b};
	for (int i = 0; i < 3; i++) {
		ui_add(ec_win, UI_LABEL, 84 + i * 82, 196, 80, 16, n[i]);
		*f[i] = ui_add(ec_win, UI_EDIT, 84 + i * 82, 214, 40, 21, "");
		(*f[i])->on_change = ec_typed;
	}
	Widget *ok = ui_add(ec_win, UI_BUTTON, 353 - 10 - 75, 12, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = ec_ok;
	Widget *c = ui_add(ec_win, UI_BUTTON, 353 - 10 - 75, 40, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = ec_cancel;
	ec_fields();
	XSetTransientForHint(ui_display(), ec_win->xwin, win->xwin);
	ui_show(ec_win);
}

/* ---------- the Fonts bar (the text tool's) ---------- */

static Widget *fn_family, *fn_size, *fn_bold, *fn_italic;
static char **families;
static int nfamilies;

static int by_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static void list_families(void)
{
	if (families)
		return;
	FcPattern *p = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, NULL);
	FcFontSet *fs = FcFontList(NULL, p, os);
	if (fs) {
		families = calloc((size_t)fs->nfont + 1, sizeof *families);
		for (int i = 0; families && i < fs->nfont; i++) {
			FcChar8 *f;
			if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &f) == FcResultMatch &&
			    (families[nfamilies] = strdup((const char *)f)))
				nfamilies++;
		}
		if (nfamilies)
			qsort(families, (size_t)nfamilies, sizeof *families, by_name);
		int k = 0;
		for (int i = 0; i < nfamilies; i++)
			if (!k || strcmp(families[k - 1], families[i]))
				families[k++] = families[i];
			else
				free(families[i]);
		nfamilies = k;
		FcFontSetDestroy(fs);
	}
	FcObjectSetDestroy(os);
	FcPatternDestroy(p);
}

static const int font_sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};

static void fonts_changed(Widget *w)
{
	(void)w;
	if (fn_family->value >= 0 && fn_family->value < nfamilies)
		snprintf(P.font_family, sizeof P.font_family, "%s", families[fn_family->value]);
	if (fn_size->value >= 0 && (size_t)fn_size->value < sizeof font_sizes / sizeof *font_sizes)
		P.font_size = font_sizes[fn_size->value];
	P.font_bold = fn_bold->value, P.font_italic = fn_italic->value;
	canvas_text_font_changed();
	win->focus = canvas;   /* (typing goes back to the text) */
}

/* (a bar along the top of the window while the text tool is chosen: Windows had it floating) */
static void fonts_bar(int show)
{
	if (show == fonts_shown && fn_family)
		return;
	fonts_shown = show;
	if (!fn_family) {
		list_families();
		fn_family = ui_add(win, UI_COMBO, 64, MENU_H + 4, 180, 21, "");
		ui_set_items(fn_family, (const char *const *)families, nfamilies);
		for (int i = 0; i < nfamilies; i++)
			if (!strcasecmp(families[i], P.font_family))
				fn_family->value = i;
		fn_family->on_change = fonts_changed;
		fn_size = ui_add(win, UI_COMBO, 250, MENU_H + 4, 54, 21, "");
		char sz[16][8];
		const char *szp[16];
		for (int i = 0; i < 16; i++) {
			snprintf(sz[i], sizeof sz[i], "%d", font_sizes[i]);
			szp[i] = sz[i];
			if (font_sizes[i] == P.font_size)
				fn_size->value = i;
		}
		ui_set_items(fn_size, szp, 16);
		fn_size->on_change = fonts_changed;
		fn_bold = ui_add(win, UI_CHECK, 314, MENU_H + 6, 60, 18, _("Bold"));
		fn_italic = ui_add(win, UI_CHECK, 380, MENU_H + 6, 60, 18, _("Italic"));
		fn_bold->value = P.font_bold, fn_italic->value = P.font_italic;
		fn_bold->on_change = fn_italic->on_change = fonts_changed;
	}
	fn_family->hidden = fn_size->hidden = fn_bold->hidden = fn_italic->hidden = !show;
	layout(win);
	ui_redraw(win);
}

/* ---------- menus ---------- */

enum {
	M_NEW = 1, M_OPEN, M_SAVE, M_SAVE_AS, M_WALL_TILE, M_WALL_CENTER, M_EXIT,
	M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_CLEAR_SEL, M_SELECT_ALL, M_COPY_TO, M_PASTE_FROM,
	M_TOOLS, M_COLORS, M_STATUS, M_ZOOM_1, M_ZOOM_4, M_ZOOM_CUSTOM, M_GRID,
	M_FLIP, M_STRETCH, M_INVERT, M_ATTRS, M_CLEAR_IMG, M_OPAQUE, M_EDIT_COLORS, M_ABOUT, M_ADVANCED,
};

/* Copy To: the selection as a file of its own */
static void copy_to_saved(const char *path, int type)
{
	(void)type;
	Image im = {0};
	char err[256] = "";
	if (canvas_selection_picture(&im))
		return;
	if (imgio_save(path, &im, 92, err, sizeof err))
		error_box(path, err);
	img_free(&im);
}

static void paste_from_picked(const char *path)
{
	Image im;
	char err[256] = "";
	if (imgio_load(path, &im, err, sizeof err)) {
		error_box(path, err);
		return;
	}
	unsigned char *png;
	size_t len;
	if (!imgio_png(&im, &png, &len)) {   /* (through the clipboard's door: as a paste) */
		clip_set_png(png, len);
		free(png);
		canvas_paste();
	}
	img_free(&im);
}

/* advanced mode on (the picture goes with it) or off, and remembered */
static void advanced(int turn_on)
{
	advanced_remember(turn_on);
	if (turn_on) {
		canvas_finish();
		fonts_bar(0);
		adv_enter(win, P.path);
	} else
		adv_leave();
}

void paint_classic_shown(void)
{
	menubar->hidden = 0;
	canvas->hidden = 0;
	layout(win);
	title();
	status_text();
	win->focus = canvas;
	ui_redraw(win);
	advanced_remember(0);
}

static void command(int id)
{
	switch (id) {
	case M_NEW: ask_save_then(new_picture); break;
	case M_OPEN: ask_save_then(open_dialog); break;
	case M_SAVE: save(); break;
	case M_SAVE_AS: save_as(); break;
	case M_WALL_TILE: wallpaper(1); break;
	case M_WALL_CENTER: wallpaper(0); break;
	case M_EXIT: ask_save_then(quit_now); break;
	case M_UNDO: canvas_undo(); break;
	case M_REDO: canvas_redo(); break;
	case M_CUT: canvas_cut(); break;
	case M_COPY: canvas_copy(); break;
	case M_PASTE: canvas_paste(); break;
	case M_CLEAR_SEL: canvas_clear_selection(); break;
	case M_SELECT_ALL: canvas_select_all(); break;
	case M_COPY_TO: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		file_save_as(win, dir, "", save_types, save_exts, 6, 0, copy_to_saved);
		break;
	}
	case M_PASTE_FROM: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		file_browse(win, dir, open_exts, "image-x-generic", paste_from_picked);
		break;
	}
	case M_TOOLS: show_tools = !show_tools; layout(win); ui_redraw(win); break;
	case M_COLORS: show_colors = !show_colors; layout(win); ui_redraw(win); break;
	case M_STATUS: show_status = !show_status; layout(win); ui_redraw(win); break;
	case M_ZOOM_1: canvas_set_zoom(1, -1, -1); break;
	case M_ZOOM_4: canvas_set_zoom(4, -1, -1); break;
	case M_ZOOM_CUSTOM: zoom_dialog(); break;
	case M_GRID: P.grid = !P.grid; ui_damage(canvas); break;
	case M_FLIP: flip_dialog(); break;
	case M_STRETCH: stretch_dialog(); break;
	case M_INVERT: canvas_invert(); break;
	case M_ATTRS: attributes_dialog(); break;
	case M_CLEAR_IMG: canvas_clear_image(); break;
	case M_OPAQUE: P.transparent = !P.transparent; ui_damage(toolbox); break;
	case M_EDIT_COLORS: editing_swatch = -1; edit_colors(P.fg); break;
	case M_ADVANCED: advanced(1); break;
	case M_ABOUT: {
		char t[256];
		snprintf(t, sizeof t, _("Deskpad Paint\nVersion %s\n\nPictures are read and written by FFmpeg."), DESKPAD_VERSION);
		ui_message(_("About Paint"), t);
		break;
	}
	}
	status_text();
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	command(id);
}

static void menubar_clicked(Widget *w)
{
	int sel = canvas_has_selection();
	switch (w->value) {
	case 0: {
		UiMenuItem m[] = {{.label = _("New\tCtrl+N"), .id = M_NEW}, {.label = _("Open...\tCtrl+O"), .id = M_OPEN},
		                  {.label = _("Save\tCtrl+S"), .id = M_SAVE}, {.label = _("Save As..."), .id = M_SAVE_AS},
		                  {.separator = 1}, {.label = _("Set As Wallpaper (Tiled)"), .id = M_WALL_TILE},
		                  {.label = _("Set As Wallpaper (Centered)"), .id = M_WALL_CENTER}, {.separator = 1},
		                  {.label = _("Exit\tAlt+F4"), .id = M_EXIT}};
		ui_menubar_open(w, m, 9, menu_chosen);
		break;
	}
	case 1: {
		UiMenuItem m[] = {{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !canvas_can_undo()},
		                  {.label = _("Repeat\tCtrl+Y"), .id = M_REDO, .disabled = !canvas_can_redo()},
		                  {.separator = 1},
		                  {.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !sel},
		                  {.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !sel},
		                  {.label = _("Paste\tCtrl+V"), .id = M_PASTE},
		                  {.label = _("Clear Selection\tDel"), .id = M_CLEAR_SEL, .disabled = !sel},
		                  {.label = _("Select All\tCtrl+A"), .id = M_SELECT_ALL},
		                  {.separator = 1},
		                  {.label = _("Copy To..."), .id = M_COPY_TO, .disabled = !sel},
		                  {.label = _("Paste From..."), .id = M_PASTE_FROM}};
		ui_menubar_open(w, m, 11, menu_chosen);
		break;
	}
	case 2: {
		static UiMenuItem z[3];
		z[0] = (UiMenuItem){.label = _("Normal Size\tCtrl+PgUp"), .id = M_ZOOM_1, .radio = 1, .checked = P.zoom == 1};
		z[1] = (UiMenuItem){.label = _("Large Size\tCtrl+PgDn"), .id = M_ZOOM_4, .radio = 1, .checked = P.zoom == 4};
		z[2] = (UiMenuItem){.label = _("Custom..."), .id = M_ZOOM_CUSTOM};
		UiMenuItem m[] = {{.label = _("Tool Box\tCtrl+T"), .id = M_TOOLS, .checked = show_tools},
		                  {.label = _("Color Box\tCtrl+L"), .id = M_COLORS, .checked = show_colors},
		                  {.label = _("Status Bar"), .id = M_STATUS, .checked = show_status},
		                  {.separator = 1},
		                  {.label = _("Zoom"), .sub = z, .nsub = 3},
		                  {.label = _("Show Grid\tCtrl+G"), .id = M_GRID, .checked = P.grid, .disabled = P.zoom < 4},
		                  {.separator = 1},
		                  {.label = _("Advanced Mode\tCtrl+Shift+A"), .id = M_ADVANCED}};
		ui_menubar_open(w, m, 8, menu_chosen);
		break;
	}
	case 3: {
		UiMenuItem m[] = {{.label = _("Flip/Rotate...\tCtrl+R"), .id = M_FLIP},
		                  {.label = _("Stretch/Skew...\tCtrl+W"), .id = M_STRETCH},
		                  {.label = _("Invert Colors\tCtrl+I"), .id = M_INVERT},
		                  {.label = _("Attributes...\tCtrl+E"), .id = M_ATTRS},
		                  {.label = _("Clear Image\tCtrl+Shift+N"), .id = M_CLEAR_IMG},
		                  {.label = _("Draw Opaque"), .id = M_OPAQUE, .checked = !P.transparent}};
		ui_menubar_open(w, m, 6, menu_chosen);
		break;
	}
	case 4: {
		UiMenuItem m[] = {{.label = _("Edit Colors..."), .id = M_EDIT_COLORS}};
		ui_menubar_open(w, m, 1, menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Paint"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
	}
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	int ctrl = state & ControlMask, shift = state & ShiftMask, id = 0;
	if (adv_on())
		return adv_key(uw, sym, state);
	if (ctrl && shift && (sym == XK_a || sym == XK_A)) {
		advanced(1);
		return 1;
	}
	if (ctrl) {
		switch (sym) {
		case XK_n: case XK_N: id = shift ? M_CLEAR_IMG : M_NEW; break;
		case XK_o: case XK_O: id = M_OPEN; break;
		case XK_s: case XK_S: id = M_SAVE; break;
		case XK_z: case XK_Z: id = M_UNDO; break;
		case XK_y: case XK_Y: id = M_REDO; break;
		case XK_x: case XK_X: id = M_CUT; break;
		case XK_c: case XK_C: case XK_Insert: id = M_COPY; break;
		case XK_v: case XK_V: id = M_PASTE; break;
		case XK_a: case XK_A: id = M_SELECT_ALL; break;
		case XK_t: case XK_T: id = M_TOOLS; break;
		case XK_l: case XK_L: id = M_COLORS; break;
		case XK_Prior: id = M_ZOOM_1; break;
		case XK_Next: id = M_ZOOM_4; break;
		case XK_g: case XK_G: id = P.zoom >= 4 ? M_GRID : 0; break;
		case XK_r: case XK_R: id = M_FLIP; break;
		case XK_w: case XK_W: id = M_STRETCH; break;
		case XK_i: case XK_I: id = M_INVERT; break;
		case XK_e: case XK_E: id = M_ATTRS; break;
		}
	} else if (shift && sym == XK_Insert)
		id = M_PASTE;
	if (!id)
		return 0;
	command(id);
	return 1;
}

static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	fill(d, x + 2, y + 6, 26, 20, (RGB){200, 170, 110});
	XSetForeground(ui_display(), draw_gc(), pixel((RGB){120, 80, 30}));
	XDrawArc(ui_display(), d, draw_gc(), x + 2, y + 6, 26, 20, 0, 360 * 64);
	fill(d, x + 7, y + 10, 5, 5, (RGB){255, 0, 0});
	fill(d, x + 14, y + 9, 5, 5, (RGB){0, 0, 255});
	fill(d, x + 20, y + 12, 5, 5, (RGB){0, 160, 0});
	fill(d, x + 9, y + 17, 5, 5, (RGB){255, 220, 0});
	XSetLineAttributes(ui_display(), draw_gc(), 3, LineSolid, CapRound, JoinRound);
	XDrawLine(ui_display(), d, draw_gc(), x + 29, y + 2, x + 17, y + 20);
	XSetLineAttributes(ui_display(), draw_gc(), 0, LineSolid, CapButt, JoinMiter);
}

static int hook(XEvent *e)
{
	return clip_event(e);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-paint");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-paint: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	win = ui_window(_("Paint"), 760, 560, 0);
	if (!win)
		return 1;
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Image"), _("Colors"), _("Help")};
	ui_set_items(menubar, menus, 6);
	menubar->on_change = menubar_clicked;
	toolbox = ui_add(win, UI_CUSTOM, 0, 0, TOOLS_W, 10, "");
	toolbox->draw = draw_tools;
	toolbox->event = tools_event;
	colorbox = ui_add(win, UI_CUSTOM, 0, 0, 10, COLORS_H, "");
	colorbox->draw = draw_colors;
	colorbox->event = colors_event;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, STATUS_H, "");
	status->draw = draw_status;
	canvas = canvas_new(win);
	canvas_on_change(canvas_changed_cb);
	canvas_on_pick(picked);
	layout(win);
	const char *layered = argc > 1 && doc_layered_file(argv[1]) ? argv[1] : NULL;   /* (opened once the window is up) */
	if (argc > 1 && !layered && open_file(argv[1]) == 0)
		;
	else
		new_picture();
	win->focus = canvas;
	ui_show(win);
	title();
	char conf[1024];   /* (advanced mode, when it was on last time) */
	config_path(conf, sizeof conf, "paint.conf");
	Config *pc = config_load(conf);
	int adv = config_bool(pc, "paint", "advanced", 0);
	config_free(pc);
	if (layered)
		open_file(layered);
	else if (adv)
		adv_enter(win, P.path);
	ui_run();
	clip_keep();
	return 0;
}

/* Paint's advanced mode: its window, laid out as Photoshop CS6's in Windows 2000's look. Along the top the menus
 * and the options bar (the tool's settings); down the left the tools, the colours under them; the documents as tabs
 * over the canvas; down the right the Color, Adjustments, Layers and History panels; the status bar at the foot. It
 * lives in classic Paint's window: turned on, classic Paint's widgets are hidden and these shown (and the picture
 * comes along as a document's one layer); turned off, the document goes back flattened. */
#define _GNU_SOURCE
#include "adv.h"
#include "compfx.h"
#include "paint.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "image.h"
#include "toolband.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MENU_H 20
#define OPT_H 32
#define TOOLS_W 34
#define TABS_H 24
#define PANEL_W 252
#define STATUS_H 22
#define LROW 34          /* (a row of the Layers panel) */

static UiWindow *uw;
static int on;
static Doc *docs, *cur;
static Widget *menubar, *opt, *tools, *tabs, *view, *panels, *status, *colorbox, *adjbox, *layerlist, *layerbtns;
static Widget *x_w, *x_h, *x_a, *x_ok, *x_no;   /* (Free Transform's numbers) */
static Widget *o_size, *o_hard, *o_opacity, *o_flow, *o_tol, *o_contig, *o_all, *o_linear, *o_radial, *o_auto;
static Widget *c_r, *c_g, *c_b, *l_blend, *l_opacity, *l_fill, *l_lock, *hist;
static int py_color, py_adj, py_layers, py_hist;   /* (each panel's top) */
static int layer_top;   /* (the first layer row shown) */
static Widget *all_w[64];
static int nall;

static Widget *add(Widget *w) { if (nall < 64) all_w[nall++] = w; return w; }

int adv_on(void) { return on; }

static void opt_layout(void);

static void xform_settle(int commit)   /* (whichever document's it is: ended, and its numbers off the options bar) */
{
	if (!xform_active(NULL))
		return;
	xform_end(commit);
	opt_layout();
}

int adv_unsaved(void)
{
	xform_settle(1);
	for (Doc *d = docs; d; d = d->next)
		if (d->modified)
			return 1;
	return 0;
}

/* ---------- small pictures: the tools' ---------- */

static void glyph(Surface *s, int t, int x, int y)
{
	static const char *const names[AT_COUNT] = {
	    [AT_MOVE] = "move", [AT_MARQUEE] = "select", [AT_ELLIPSE] = "select-ellipse", [AT_LASSO] = "freeselect", [AT_WAND] = "wand",
	    [AT_CROP] = "crop", [AT_PICK] = "picker", [AT_BRUSH] = "brush", [AT_PENCIL] = "pencil", [AT_ERASER] = "eraser",
	    [AT_GRADIENT] = "gradient", [AT_BUCKET] = "fill", [AT_TEXT] = "text", [AT_HAND] = "hand"};
	char name[64];
	snprintf(name, sizeof name, "deskpad-tool-%s", t == AT_ZOOM ? "" : names[t]);
	icons_show(s, t == AT_ZOOM ? "system-search" : name, x, y, 16);
}

static const int tool_order[] = {AT_MOVE, AT_MARQUEE, AT_ELLIPSE, AT_LASSO, AT_WAND, AT_CROP, AT_PICK, -1, AT_BRUSH,
                                 AT_PENCIL, AT_ERASER, AT_GRADIENT, AT_BUCKET, -1, AT_HAND, AT_ZOOM};
#define NORDER ((int)(sizeof tool_order / sizeof *tool_order))
static const char *const tool_names[AT_COUNT] = {
    N_("Move Tool (V)"), N_("Rectangular Marquee Tool (M)"), N_("Elliptical Marquee Tool (M)"), N_("Lasso Tool (L)"),
    N_("Magic Wand Tool (W)"), N_("Crop Tool (C)"), N_("Eyedropper Tool (I)"), N_("Brush Tool (B)"), N_("Pencil Tool (B)"),
    N_("Eraser Tool (E)"), N_("Gradient Tool (G)"), N_("Paint Bucket Tool (G)"), N_("Text Tool (T)"), N_("Hand Tool (H)"),
    N_("Zoom Tool (Z)")};

/* ---------- the tools ---------- */

static int tool_y(int i)
{
	int y = tools->y + 6;
	for (int k = 0; k < i; k++)
		y += tool_order[k] < 0 ? 8 : 25;
	return y;
}

static void draw_tools(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	line(s->pm, w->x + w->w - 1, w->y, w->x + w->w - 1, w->y + w->h, C_SHADOW);
	for (int i = 0; i < NORDER; i++) {
		int t = tool_order[i], y = tool_y(i);
		if (t < 0) {
			line(s->pm, w->x + 4, y + 3, w->x + w->w - 6, y + 3, C_SHADOW);
			line(s->pm, w->x + 4, y + 4, w->x + w->w - 6, y + 4, C_HILIGHT);
			continue;
		}
		int bx = w->x + 4, on_ = AT.tool == t;
		if (on_) {
			dither(s->pm, bx, y, 25, 24);
			bevel(s->pm, bx, y, 25, 24, BEVEL_THIN_IN);
		}
		glyph(s, t, bx + 4 + on_, y + 4 + on_);
	}
	/* the colours: the foreground over the background, the swap arrow, the defaults */
	int y = tool_y(NORDER) + 10, x = w->x + 4;
	fill(s->pm, x + 10, y + 10, 16, 16, (RGB){(unsigned char)(AT.bg >> 16), (unsigned char)(AT.bg >> 8), (unsigned char)AT.bg});
	bevel(s->pm, x + 9, y + 9, 18, 18, BEVEL_THIN_OUT);
	fill(s->pm, x + 1, y + 1, 16, 16, (RGB){(unsigned char)(AT.fg >> 16), (unsigned char)(AT.fg >> 8), (unsigned char)AT.fg});
	bevel(s->pm, x, y, 18, 18, BEVEL_THIN_OUT);
	line(s->pm, x + 20, y + 2, x + 24, y + 2, C_TEXT), line(s->pm, x + 24, y + 2, x + 24, y + 6, C_TEXT);
	fill(s->pm, x, y + 22, 5, 5, (RGB){0, 0, 0}), fill(s->pm, x + 3, y + 25, 5, 5, (RGB){255, 255, 255});
}

static void colors_sync(void);

static void choose_tool(int t)
{
	xform_settle(1);
	AT.tool = t;
	opt_layout();
	view_tool_changed();
	ui_redraw(uw);
}

static int tool_hover = -1;

static int tools_event(Widget *w, XEvent *e)
{
	if (e->type == MotionNotify) {   /* (the tool under the pointer: its name in the status bar) */
		int h = -1;
		for (int i = 0; i < NORDER; i++)
			if (tool_order[i] >= 0 && e->xmotion.y >= tool_y(i) && e->xmotion.y < tool_y(i) + 24)
				h = tool_order[i];
		if (h != tool_hover) {
			tool_hover = h;
			ui_damage(status);
		}
		return 1;
	}
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;
	int y = e->xbutton.y, x = e->xbutton.x - w->x;
	for (int i = 0; i < NORDER; i++)
		if (tool_order[i] >= 0 && y >= tool_y(i) && y < tool_y(i) + 24) {
			choose_tool(tool_order[i]);
			return 1;
		}
	int cy = tool_y(NORDER) + 10;
	if (y >= cy && y < cy + 30) {
		if (x >= 20 && y < cy + 8) {   /* (swap) */
			uint32_t t = AT.fg;
			AT.fg = AT.bg, AT.bg = t;
		} else if (y >= cy + 20 && x < 10)   /* (black and white) */
			AT.fg = 0, AT.bg = 0xffffff;
		colors_sync();
		ui_redraw(uw);
	}
	return 1;
}

/* ---------- the options bar ---------- */

static Widget *opt_w[16];
static int nopt;

static int is_brush(int t) { return t == AT_BRUSH || t == AT_PENCIL || t == AT_ERASER; }
static int is_sel(int t) { return t == AT_MARQUEE || t == AT_ELLIPSE || t == AT_LASSO || t == AT_WAND; }

static void opt_layout(void)
{
	for (int i = 0; i < nopt; i++)
		opt_w[i]->hidden = 1;
	if (!on)
		return;
	int t = xform_active(cur) ? AT_COUNT : AT.tool, x = opt->x + 34 + (is_sel(t) ? 4 * 24 + 12 : 0), y = opt->y + 6;
	BFont *f = ui_font(0);
#define PLACE(wd, label, ww)                                                \
	do {                                                                    \
		x += font_width(f, label, -1) + 6;                                  \
		(wd)->x = x, (wd)->y = y, (wd)->hidden = 0;                         \
		x += (ww) + 42;                                                     \
	} while (0)
	if (t == AT_COUNT) {
		PLACE(x_w, _("Width:"), 30);
		PLACE(x_h, _("Height:"), 30);
		PLACE(x_a, _("Angle:"), 30);
		x_ok->x = x, x_ok->y = y - 1, x_ok->hidden = 0;
		x_no->x = x + x_ok->w + 6, x_no->y = y - 1, x_no->hidden = 0;
	} else if (is_brush(t)) {
		PLACE(o_size, _("Size:"), 90);
		if (t != AT_PENCIL)
			PLACE(o_hard, _("Hardness:"), 70);
		PLACE(o_opacity, _("Opacity:"), 70);
		if (t != AT_PENCIL)
			PLACE(o_flow, _("Flow:"), 70);
	} else if (t == AT_WAND || t == AT_BUCKET) {
		PLACE(o_tol, _("Tolerance:"), 90);
		o_contig->x = x - 30, o_contig->y = y, o_contig->hidden = 0;
		x += o_contig->w;
		o_all->x = x - 20, o_all->y = y, o_all->hidden = 0;
		if (t == AT_BUCKET) {
			x += o_all->w;
			PLACE(o_opacity, _("Opacity:"), 70);
		}
	} else if (t == AT_GRADIENT) {
		o_linear->x = x, o_linear->y = y, o_linear->hidden = 0;
		o_radial->x = x + o_linear->w + 8, o_radial->y = y, o_radial->hidden = 0;
		x += o_linear->w + o_radial->w + 20;
		PLACE(o_opacity, _("Opacity:"), 70);
	} else if (t == AT_MOVE) {
		o_auto->x = x, o_auto->y = y, o_auto->hidden = 0;
	}
#undef PLACE
}

static void draw_opt(Widget *w, Surface *s)
{
	band_draw(s, w->x, w->y, w->w, w->h);
	glyph(s, AT.tool, w->x + 8, w->y + 8);
	band_sep(s->pm, w->x + 28, w->y + 5, w->h - 10);
	BFont *f = ui_font(0);
	int ty = w->y + (w->h - font_height(f)) / 2 + font_ascent(f);
	if (xform_active(cur)) {
		struct { Widget *wd; const char *label; } num[] = {{x_w, _("Width:")}, {x_h, _("Height:")}, {x_a, _("Angle:")}};
		for (size_t i = 0; i < 3; i++)
			font_draw(f, s, num[i].wd->x - font_width(f, num[i].label, -1) - 6, ty, C_TEXT, num[i].label, -1);
		return;
	}
	if (is_sel(AT.tool)) {   /* (new, add, subtract, intersect) */
		for (int i = 0; i < 4; i++) {
			int bx = w->x + 34 + i * 24, by = w->y + 5;
			if (AT.sel_mode == i)
				band_button(s, bx, by, 22, 22, 1);
			fill(s->pm, bx + 4, by + 5, 9, 9, i == 2 ? C_FACE : (RGB){255, 255, 255});
			bevel(s->pm, bx + 4, by + 5, 9, 9, BEVEL_THIN_IN);
			if (i)
				fill(s->pm, bx + 9, by + 9, 9, 9, i == 2 ? (RGB){255, 255, 255} : i == 3 ? (RGB){160, 180, 220} : (RGB){255, 255, 255}),
				    bevel(s->pm, bx + 9, by + 9, 9, 9, BEVEL_THIN_IN);
		}
	}
	/* (each setting's name before it, its value after it) */
	struct { Widget *wd; const char *label; int pct; } lab[] = {
	    {o_size, _("Size:"), 0}, {o_hard, _("Hardness:"), 1}, {o_opacity, _("Opacity:"), 1}, {o_flow, _("Flow:"), 1}, {o_tol, _("Tolerance:"), 0}};
	for (size_t i = 0; i < sizeof lab / sizeof *lab; i++) {
		if (lab[i].wd->hidden)
			continue;
		font_draw(f, s, lab[i].wd->x - font_width(f, lab[i].label, -1) - 6, ty, C_TEXT, lab[i].label, -1);
		char v[16];
		snprintf(v, sizeof v, lab[i].pct ? "%d%%" : lab[i].wd == o_size ? "%d px" : "%d", lab[i].wd->value);
		font_draw(f, s, lab[i].wd->x + lab[i].wd->w + 4, ty, C_TEXT, v, -1);
	}
	if (AT.tool == AT_CROP || AT.tool == AT_HAND || AT.tool == AT_ZOOM || AT.tool == AT_PICK) {
		const char *hint = AT.tool == AT_CROP ? _("Drag over the part to keep: it's cropped when you let go.") :
		                   AT.tool == AT_ZOOM ? _("Click to zoom in; Alt+click to zoom out.") :
		                   AT.tool == AT_PICK ? _("Click to pick the foreground colour; Alt+click, the background.") :
		                                        _("Drag to move around the picture.");
		font_draw(f, s, w->x + 40, ty, C_GRAYTEXT, hint, -1);
	}
}

static int opt_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1 && is_sel(AT.tool) && !xform_active(cur)) {
		int i = (e->xbutton.x - w->x - 34) / 24;
		if (i >= 0 && i < 4 && e->xbutton.x >= w->x + 34) {
			AT.sel_mode = i;
			ui_damage(w);
		}
	}
	return 1;
}

static void opt_changed(Widget *w)
{
	if (w == o_size)
		AT.size = w->value;
	else if (w == o_hard)
		AT.hardness = w->value;
	else if (w == o_opacity)
		AT.opacity = w->value;
	else if (w == o_flow)
		AT.flow = w->value;
	else if (w == o_tol)
		AT.tolerance = w->value;
	else if (w == o_contig)
		AT.contiguous = w->value;
	else if (w == o_all)
		AT.sample_all = w->value;
	else if (w == o_linear || w == o_radial)
		AT.grad_kind = o_radial->value;
	else if (w == o_auto)
		AT.auto_select = w->value;
	ui_damage(opt);
}

/* Free Transform's numbers, as it is now; and as they're typed */
static void xform_sync(void)
{
	Widget *box[3] = {x_w, x_h, x_a};
	double v[3];
	if (!xform_active(cur))
		return;
	xform_numbers(&v[0], &v[1], &v[2]);
	for (int i = 0; i < 3; i++) {
		char t[48];
		i18n_number(t, sizeof t, i < 2 ? v[i] * 100 : fabs(v[i]) < 0.005 ? 0 : v[i], 2);
		snprintf(t + strlen(t), sizeof t - strlen(t), "%s", i < 2 ? "%" : "\xc2\xb0");
		if (uw->focus != box[i] && strcmp(t, box[i]->text))
			ui_set_text(box[i], t);
	}
}

static double typed_number(const char *s)   /* (with a point or a comma; NAN: it isn't one) */
{
	char t[48], *end;
	snprintf(t, sizeof t, "%.40s", s);
	for (char *c = t; *c; c++)
		if (*c == ',' || *c == '.')
			*c = *localeconv()->decimal_point;
	double v = strtod(t, &end);
	return end == t ? NAN : v;
}

static void xform_typed(Widget *w)
{
	double v[3], n = typed_number(w->text);
	if (!xform_active(cur))
		return;
	xform_numbers(&v[0], &v[1], &v[2]);
	int i = w == x_w ? 0 : w == x_h ? 1 : 2;
	double was = i < 2 ? v[i] * 100 : v[i];
	if (isfinite(n) && fabs(n - was) > 0.005 + 1e-9) {   /* (not only what's shown, rounded) */
		v[i] = i < 2 ? n / 100 : n;
		xform_set_numbers(v[0], v[1], v[2]);
	}
	if (uw->focus != w)
		xform_sync();
}

static void xform_done(int commit)
{
	xform_end(commit);
	uw->focus = view;
	opt_layout();
	adv_changed();
	ui_redraw(uw);
}

static void xform_button(Widget *w) { xform_done(w == x_ok); }

/* ---------- the document tabs ---------- */

static int tab_w(void)
{
	int n = 0;
	for (Doc *d = docs; d; d = d->next)
		n++;
	int w = n ? (tabs->w - 8) / n : 200;
	return w > 260 ? 260 : w < 80 ? 80 : w;
}

static void draw_tabs(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	line(s->pm, w->x, w->y + w->h - 1, w->x + w->w, w->y + w->h - 1, C_HILIGHT);
	int tw = tab_w(), x = w->x + 4;
	BFont *f = ui_font(0);
	draw_clip(s, w->x, w->y, w->w, w->h);
	for (Doc *d = docs; d; d = d->next, x += tw) {
		int act = d == cur, y = w->y + (act ? 2 : 4), h = w->h - (act ? 2 : 4);
		fill(s->pm, x, y, tw - 1, h, act ? C_FACE : (RGB){200, 196, 188});
		line(s->pm, x, y + 1, x, y + h - 1, C_HILIGHT), line(s->pm, x + 1, y, x + tw - 3, y, C_HILIGHT);
		line(s->pm, x + tw - 2, y + 1, x + tw - 2, y + h - 1, C_SHADOW), line(s->pm, x + tw - 1, y + 2, x + tw - 1, y + h - 1, C_DKSHADOW);
		if (act)
			line(s->pm, x + 1, w->y + w->h - 1, x + tw - 3, w->y + w->h - 1, C_FACE);
		char t[400];
		doc_title(d, t, sizeof t);
		font_draw_fit(act ? ui_font(1) : f, s, x + 6, y + (h - font_height(f)) / 2 + font_ascent(f), tw - 26, C_TEXT, t);
		for (int k = 0; k < 2; k++)   /* (its ×) */
			line(s->pm, x + tw - 15 + k, y + 6, x + tw - 9 + k, y + 12, C_TEXT), line(s->pm, x + tw - 9 + k, y + 6, x + tw - 15 + k, y + 12, C_TEXT);
	}
	draw_unclip(s);
}

static void show_doc(Doc *d);
static void close_doc(Doc *d);
static void ask_close_doc(Doc *d);

static int tabs_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress)
		return 1;
	int tw = tab_w(), x = w->x + 4;
	for (Doc *d = docs; d; d = d->next, x += tw)
		if (e->xbutton.x >= x && e->xbutton.x < x + tw) {
			if (e->xbutton.button == Button2 || (e->xbutton.button == Button1 && e->xbutton.x >= x + tw - 18))
				ask_close_doc(d);
			else if (e->xbutton.button == Button1)
				show_doc(d);
			return 1;
		}
	return 1;
}

/* ---------- the panels ---------- */

static void panel_head(Surface *s, int y, const char *const *names, int n)
{
	int x = panels->x + 6;
	BFont *f = ui_font(0), *fb = ui_font(1);
	for (int i = 0; i < n; i++) {
		int tw = font_width(i ? f : fb, names[i], -1) + 16;
		if (!i) {
			fill(s->pm, x, y, tw, 19, C_FACE);
			line(s->pm, x, y, x + tw - 1, y, C_HILIGHT), line(s->pm, x, y, x, y + 18, C_HILIGHT);
			line(s->pm, x + tw - 1, y + 1, x + tw - 1, y + 18, C_DKSHADOW);
		} else {
			fill(s->pm, x, y + 2, tw, 17, (RGB){200, 196, 188});
			line(s->pm, x, y + 2, x + tw - 1, y + 2, C_HILIGHT), line(s->pm, x + tw - 1, y + 3, x + tw - 1, y + 18, C_SHADOW);
		}
		font_draw(i ? f : fb, s, x + 8, y + 3 + font_ascent(f), i ? C_GRAYTEXT : C_TEXT, names[i], -1);
		x += tw + 1;
	}
	line(s->pm, panels->x + 4, y + 19, panels->x + panels->w - 5, y + 19, C_HILIGHT);
}

static void draw_panels(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, (RGB){200, 196, 188});
	line(s->pm, w->x, w->y, w->x, w->y + w->h, C_HILIGHT);
	int ys[4] = {py_color, py_adj, py_layers, py_hist}, ye[4] = {py_adj - 3, py_layers - 3, py_hist - 3, w->y + w->h - 3};
	for (int i = 0; i < 4; i++) {
		fill(s->pm, w->x + 3, ys[i], w->w - 6, ye[i] - ys[i], C_FACE);
		bevel(s->pm, w->x + 3, ys[i], w->w - 6, ye[i] - ys[i], BEVEL_RAISED);
	}
	const char *c[] = {_("Color"), _("Swatches")}, *a[] = {_("Adjustments"), _("Styles")},
	           *l[] = {_("Layers"), _("Channels"), _("Paths")}, *h[] = {_("History")};
	panel_head(s, py_color + 3, c, 2);
	panel_head(s, py_adj + 3, a, 2);
	panel_head(s, py_layers + 3, l, 3);
	panel_head(s, py_hist + 3, h, 1);
	BFont *f = ui_font(0);
	font_draw(f, s, l_opacity->x - font_width(f, _("Opacity:"), -1) - 4, l_opacity->y + 4 + font_ascent(f), C_TEXT, _("Opacity:"), -1);
	font_draw(f, s, l_fill->x - font_width(f, _("Fill:"), -1) - 4, l_fill->y + 4 + font_ascent(f), C_TEXT, _("Fill:"), -1);
}

/* the Color panel's swatches and spectrum (a click picks from it) */
static void draw_colorbox(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	fill(s->pm, w->x + 12, w->y + 12, 18, 18, (RGB){(unsigned char)(AT.bg >> 16), (unsigned char)(AT.bg >> 8), (unsigned char)AT.bg});
	bevel(s->pm, w->x + 11, w->y + 11, 20, 20, BEVEL_THIN_OUT);
	fill(s->pm, w->x + 1, w->y + 1, 18, 18, (RGB){(unsigned char)(AT.fg >> 16), (unsigned char)(AT.fg >> 8), (unsigned char)AT.fg});
	bevel(s->pm, w->x, w->y, 20, 20, BEVEL_THIN_OUT);
	/* (the spectrum along the foot: hue across, white at the top to black at the bottom) */
	int sy = w->y + w->h - 22, sw = w->w;
	for (int x = 0; x < sw; x++)
		for (int y = 0; y < 20; y += 2) {
			double h = (double)x / sw * 6, l = 1 - y / 19.0, r, g, b;
			int i = (int)h;
			double f = h - i;
			double c[6][3] = {{1, f, 0}, {1 - f, 1, 0}, {0, 1, f}, {0, 1 - f, 1}, {f, 0, 1}, {1, 0, 1 - f}};
			r = c[i % 6][0], g = c[i % 6][1], b = c[i % 6][2];
			if (l > 0.5)
				r += (1 - r) * (l - 0.5) * 2, g += (1 - g) * (l - 0.5) * 2, b += (1 - b) * (l - 0.5) * 2;
			else
				r *= l * 2, g *= l * 2, b *= l * 2;
			fill(s->pm, w->x + x, sy + y, 1, 2, (RGB){(unsigned char)(r * 255), (unsigned char)(g * 255), (unsigned char)(b * 255)});
		}
	bevel(s->pm, w->x, sy - 1, sw, 22, BEVEL_THIN_IN);
	/* (the sliders' letters and values: here, as this box is under them) */
	BFont *f = ui_font(0);
	const char *rgb[3] = {"R", "G", "B"};
	Widget *tr[3] = {c_r, c_g, c_b};
	for (int i = 0; i < 3; i++) {
		font_draw(ui_font(1), s, tr[i]->x - 14, tr[i]->y + 4 + font_ascent(f), C_TEXT, rgb[i], -1);
		char v[8];
		snprintf(v, sizeof v, "%d", tr[i]->value);
		font_draw(f, s, tr[i]->x + tr[i]->w + 6, tr[i]->y + 4 + font_ascent(f), C_TEXT, v, -1);
	}
}

static void colors_sync(void)
{
	c_r->value = (int)(AT.fg >> 16 & 255), c_g->value = (int)(AT.fg >> 8 & 255), c_b->value = (int)(AT.fg & 255);
	ui_damage(colorbox);
	ui_damage(tools);
}

static int colorbox_event(Widget *w, XEvent *e)
{
	if ((e->type == ButtonPress && e->xbutton.button == Button1) || (e->type == MotionNotify && (e->xmotion.state & Button1Mask))) {
		int x = e->type == ButtonPress ? e->xbutton.x : e->xmotion.x, y = e->type == ButtonPress ? e->xbutton.y : e->xmotion.y;
		int sy = w->y + w->h - 22;
		if (y >= sy) {   /* (the colour under the pointer, from the picture's own rule above) */
			int px = x - w->x, py = y - sy;
			px = px < 0 ? 0 : px >= w->w ? w->w - 1 : px, py = py < 0 ? 0 : py > 19 ? 19 : py;
			double h = (double)px / w->w * 6, l = 1 - py / 19.0, f;
			int i = (int)h;
			f = h - i;
			double c[6][3] = {{1, f, 0}, {1 - f, 1, 0}, {0, 1, f}, {0, 1 - f, 1}, {f, 0, 1}, {1, 0, 1 - f}};
			double r = c[i % 6][0], g = c[i % 6][1], b = c[i % 6][2];
			if (l > 0.5)
				r += (1 - r) * (l - 0.5) * 2, g += (1 - g) * (l - 0.5) * 2, b += (1 - b) * (l - 0.5) * 2;
			else
				r *= l * 2, g *= l * 2, b *= l * 2;
			AT.fg = (uint32_t)(r * 255) << 16 | (uint32_t)(g * 255) << 8 | (uint32_t)(b * 255);
			colors_sync();
			ui_redraw(uw);
		} else if (e->type == ButtonPress && x >= w->x + 20 && y >= w->y + 20) {   /* (the background swatch: swapped) */
			uint32_t t = AT.fg;
			AT.fg = AT.bg, AT.bg = t;
			colors_sync();
			ui_redraw(uw);
		}
	}
	return 1;
}

static void rgb_changed(Widget *w)
{
	(void)w;
	AT.fg = (uint32_t)c_r->value << 16 | (uint32_t)c_g->value << 8 | (uint32_t)c_b->value;
	ui_damage(colorbox);
	ui_damage(tools);
	ui_damage(panels);
}

/* ---------- the Adjustments panel: a new adjustment layer each ---------- */

enum { ADJ_BRIGHTNESS, ADJ_LEVELS, ADJ_CURVES, ADJ_EXPOSURE, ADJ_INVERT, ADJ_POSTERIZE, ADJ_THRESHOLD, NADJ };
static const char *const adj_names[NADJ] = {N_("Brightness/Contrast"), N_("Levels"), N_("Curves"), N_("Exposure"),
                                            N_("Invert"), N_("Posterize"), N_("Threshold")};

static void adj_glyph(Pixmap pm, int i, int x, int y)
{
	RGB k = C_TEXT;
	switch (i) {
	case ADJ_BRIGHTNESS:
		fill(pm, x + 5, y + 5, 7, 7, k);
		for (int a = 0; a < 8; a++) {
			double t = a * M_PI / 4;
			line(pm, x + 8 + (int)(cos(t) * 6), y + 8 + (int)(sin(t) * 6), x + 8 + (int)(cos(t) * 8), y + 8 + (int)(sin(t) * 8), k);
		}
		break;
	case ADJ_LEVELS:
		for (int a = 0; a < 14; a++)
			line(pm, x + 1 + a, y + 15, x + 1 + a, y + 15 - (int)(fabs(sin(a * 0.5)) * 11) - 2, k);
		break;
	case ADJ_CURVES:
		bevel(pm, x + 1, y + 1, 15, 15, BEVEL_THIN_IN);
		for (int a = 0; a < 13; a++)
			fill(pm, x + 2 + a, y + 14 - (int)(13 * pow(a / 12.0, 0.6)), 1, 2, k);
		break;
	case ADJ_EXPOSURE:
		bevel(pm, x + 1, y + 1, 15, 15, BEVEL_THIN_IN);
		for (int a = 0; a < 13; a++)
			line(pm, x + 2 + a, y + 15 - a, x + 2 + a, y + 15, k);
		break;
	case ADJ_INVERT:
		fill(pm, x + 1, y + 1, 15, 15, k), fill(pm, x + 4, y + 4, 9, 9, (RGB){255, 255, 255}), fill(pm, x + 6, y + 6, 5, 5, k);
		break;
	case ADJ_POSTERIZE:
		for (int a = 0; a < 4; a++)
			fill(pm, x + a * 4, y + 2, 4, 13, (RGB){(unsigned char)(a * 85), (unsigned char)(a * 85), (unsigned char)(a * 85)});
		break;
	case ADJ_THRESHOLD:
		fill(pm, x + 1, y + 1, 15, 15, (RGB){255, 255, 255}), fill(pm, x + 1, y + 1, 7, 15, k);
		bevel(pm, x + 1, y + 1, 15, 15, BEVEL_THIN_IN);
		break;
	}
}

static void draw_adjbox(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	font_draw(ui_font(1), s, w->x + 2, w->y + font_ascent(ui_font(1)), C_TEXT, _("Add an adjustment"), -1);
	for (int i = 0; i < NADJ; i++)
		adj_glyph(s->pm, i, w->x + 10 + (i % 5) * 34, w->y + 22 + (i / 5) * 26);
}

static void adjust_dialog(int kind);

static int adjbox_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1 || !cur)
		return 1;
	int col = (e->xbutton.x - w->x - 6) / 34, row = (e->xbutton.y - w->y - 18) / 26;
	if (col >= 0 && col < 5 && row >= 0 && e->xbutton.y >= w->y + 18 && row * 5 + col < NADJ)
		adjust_dialog(row * 5 + col);
	return 1;
}

/* ---------- the Layers panel ---------- */

static void layers_sync(void);

/* a key for two tools that share it, as Photoshop's: the one last used, Shift for the other */
static int group_key(int g, int a, int b, int shift)
{
	static int last[3] = {-1, -1, -1};
	int now = AT.tool == a || AT.tool == b ? AT.tool : last[g] >= 0 ? last[g] : a;
	if (shift && (AT.tool == a || AT.tool == b))
		now = AT.tool == a ? b : a;
	last[g] = now;
	return now;
}

static void layer_thumb(Surface *s, CompLayer *l, int x, int y, int w, int h)
{
	fill(s->pm, x, y, w, h, (RGB){255, 255, 255});
	if (l->kind == CL_ADJUST) {
		adj_glyph(s->pm, l->user ? (int)(intptr_t)l->user - 1 : ADJ_LEVELS, x + (w - 16) / 2, y + (h - 16) / 2);
	} else {   /* (a sample of its pixels over a checkerboard: no more than a few hundred lookups) */
		int W = comp_width(cur->ci), H = comp_height(cur->ci);
		double sc = fmax((double)W / w, (double)H / h);
		int tw = (int)(W / sc), th = (int)(H / sc), ox = x + (w - tw) / 2, oy = y + (h - th) / 2;
		for (int yy = 0; yy < th; yy += 2)
			for (int xx = 0; xx < tw; xx += 2) {
				/* (a 6 by 6 grid averaged over the cell, so a thin line drawn on a big picture still shows) */
				unsigned r = 0, g = 0, b = 0, a = 0;
				for (int j = 0; j < 6; j++)
					for (int i = 0; i < 6; i++) {
						uint32_t p = comp_get(cur->ci, l, (int)((xx + i / 3.0) * sc), (int)((yy + j / 3.0) * sc));
						r += p >> 16 & 255, g += p >> 8 & 255, b += p & 255, a += p >> 24;
					}
				r /= 36, g /= 36, b /= 36, a /= 36;
				int chk = ((xx / 4 + yy / 4) & 1) ? 204 : 255;
				RGB c = {(unsigned char)(r + chk * (255 - a) / 255), (unsigned char)(g + chk * (255 - a) / 255),
				         (unsigned char)(b + chk * (255 - a) / 255)};
				fill(s->pm, ox + xx, oy + yy, 2, 2, c);
			}
	}
	XSetForeground(ui_display(), draw_gc(), pixel(C_SHADOW));
	XDrawRectangle(ui_display(), s->pm, draw_gc(), x - 1, y - 1, (unsigned)w + 1, (unsigned)h + 1);
}

static void draw_layerlist(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!cur)
		return;
	BFont *f = ui_font(0);
	int n = comp_count(cur->ci), vis = (w->h - 4) / LROW;
	if (layer_top > n - vis)
		layer_top = n - vis;
	if (layer_top < 0)
		layer_top = 0;
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	for (int r = 0; r < vis + 1; r++) {
		int i = n - 1 - (layer_top + r);   /* (the top layer first) */
		if (i < 0)
			break;
		CompLayer *l = comp_layer(cur->ci, i);
		int y = w->y + 2 + r * LROW, sel = i == cur->active;
		fill(s->pm, w->x + 2, y, 22, LROW - 1, C_WINDOW);
		line(s->pm, w->x + 24, y, w->x + 24, y + LROW - 1, C_FACE);
		if (l->visible) {   /* (the eye) */
			XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
			XDrawArc(ui_display(), s->pm, draw_gc(), w->x + 6, y + LROW / 2 - 4, 14, 8, 0, 360 * 64);
			darc(s->pm, draw_gc(), w->x + 11, y + LROW / 2 - 2, 5, 5, 0, 360 * 64, 1);
		}
		int indent = l->clip ? 12 : 0;
		fill(s->pm, w->x + 25, y, w->w - 27, LROW - 1, sel ? C_SELECT : C_WINDOW);
		if (l->clip)
			line(s->pm, w->x + 30, y + 4, w->x + 30, y + LROW - 8, sel ? C_SELTEXT : C_TEXT),
			    line(s->pm, w->x + 30, y + LROW - 8, w->x + 34, y + LROW - 8, sel ? C_SELTEXT : C_TEXT);
		layer_thumb(s, l, w->x + 30 + indent, y + 4, 36, LROW - 9);
		int tx = w->x + 72 + indent;
		if (l->mask) {
			int mx = tx, my = y + 4;
			fill(s->pm, mx, my, 24, LROW - 9, l->mask_default ? (RGB){255, 255, 255} : (RGB){0, 0, 0});
			XDrawRectangle(ui_display(), s->pm, draw_gc(), mx - 1, my - 1, 25, LROW - 8);
			tx += 30;
		}
		font_draw_fit(f, s, tx, y + (LROW - font_height(f)) / 2 + font_ascent(f), w->x + w->w - tx - 22, sel ? C_SELTEXT : C_TEXT, l->name);
		if (l->lock_alpha)
			fill(s->pm, w->x + w->w - 16, y + LROW / 2 - 4, 8, 7, (RGB){210, 160, 32});
		line(s->pm, w->x + 2, y + LROW - 1, w->x + w->w - 3, y + LROW - 1, C_FACE);
	}
	draw_unclip(s);
}

static void layer_props_dialog(void);

static Time ll_last;
static int ll_last_i = -1;

static int layerlist_event(Widget *w, XEvent *e)
{
	if (!cur || e->type != ButtonPress)
		return 1;
	if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {
		layer_top += e->xbutton.button == Button4 ? -1 : 1;
		ui_damage(w);
		return 1;
	}
	int n = comp_count(cur->ci), r = (e->xbutton.y - w->y - 2) / LROW, i = n - 1 - (layer_top + r);
	if (i < 0 || i >= n || e->xbutton.button != Button1)
		return 1;
	CompLayer *l = comp_layer(cur->ci, i);
	if (e->xbutton.x < w->x + 24) {   /* (the eye: shown or hidden, a step of its own) */
		hist_begin(cur, l->visible ? _("Hide Layer") : _("Show Layer"));
		hist_layers(cur);
		l->visible = !l->visible;
		hist_end(cur);
		view_damage(cur, 0, 0, comp_width(cur->ci), comp_height(cur->ci));
	} else {
		if (i == ll_last_i && e->xbutton.time - ll_last < 450) {
			ll_last_i = -1;
			cur->active = i;
			layer_props_dialog();
			return 1;
		}
		ll_last = e->xbutton.time, ll_last_i = i;
		cur->active = i;
	}
	adv_changed();
	return 1;
}

static void layer_cmd(int id);
enum { LC_NEW = 1, LC_DUP, LC_DELETE, LC_MASK, LC_CLIP, LC_UP, LC_DOWN, LC_MERGE, LC_FLATTEN, LC_MERGE_VIS, LC_PROPS,
       LC_MASK_DELETE, LC_MASK_APPLY, LC_LOCK };
static const struct { int id; const char *tip; } lbtns[] = {
    {LC_CLIP, N_("Create Clipping Mask")}, {LC_MASK, N_("Add Layer Mask")}, {LC_UP, N_("Bring Forward")},
    {LC_DOWN, N_("Send Backward")}, {LC_NEW, N_("New Layer")}, {LC_DUP, N_("Duplicate Layer")}, {LC_DELETE, N_("Delete Layer")}};
#define NLB ((int)(sizeof lbtns / sizeof *lbtns))

static void draw_layerbtns(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	for (int i = 0; i < NLB; i++) {
		int x = w->x + w->w - (NLB - i) * 26, y = w->y + 2;
		RGB k = C_TEXT;
		switch (lbtns[i].id) {
		case LC_CLIP: line(s->pm, x + 8, y + 4, x + 8, y + 14, k), line(s->pm, x + 8, y + 14, x + 16, y + 14, k), line(s->pm, x + 13, y + 11, x + 16, y + 14, k); break;
		case LC_MASK: fill(s->pm, x + 5, y + 4, 15, 12, (RGB){128, 128, 128}), fill(s->pm, x + 9, y + 7, 7, 6, (RGB){255, 255, 255}); break;
		case LC_UP: for (int k2 = 0; k2 < 5; k2++) line(s->pm, x + 12 - k2, y + 6 + k2, x + 12 + k2, y + 6 + k2, k); fill(s->pm, x + 11, y + 11, 3, 5, k); break;
		case LC_DOWN: for (int k2 = 0; k2 < 5; k2++) line(s->pm, x + 12 - k2, y + 14 - k2, x + 12 + k2, y + 14 - k2, k); fill(s->pm, x + 11, y + 4, 3, 6, k); break;
		case LC_NEW: fill(s->pm, x + 7, y + 3, 11, 14, (RGB){255, 255, 255}); bevel(s->pm, x + 7, y + 3, 11, 14, BEVEL_THIN_IN); break;
		case LC_DUP: fill(s->pm, x + 5, y + 3, 10, 12, (RGB){255, 255, 255}), bevel(s->pm, x + 5, y + 3, 10, 12, BEVEL_THIN_IN);
			fill(s->pm, x + 9, y + 6, 10, 12, (RGB){255, 255, 255}), bevel(s->pm, x + 9, y + 6, 10, 12, BEVEL_THIN_IN); break;
		case LC_DELETE: fill(s->pm, x + 7, y + 6, 11, 11, (RGB){192, 192, 192}), line(s->pm, x + 5, y + 5, x + 19, y + 5, k), fill(s->pm, x + 10, y + 3, 5, 2, k);
			bevel(s->pm, x + 7, y + 6, 11, 11, BEVEL_THIN_IN); break;
		}
	}
}

static int layerbtns_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonRelease || e->xbutton.button != Button1)
		return 1;
	int i = NLB - 1 - (w->x + w->w - e->xbutton.x) / 26;
	if (i >= 0 && i < NLB && e->xbutton.x < w->x + w->w)
		layer_cmd(lbtns[i].id);
	return 1;
}

static void blend_chosen(Widget *w)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!l || w->value < 0 || (int)l->blend == w->value)
		return;
	hist_begin(cur, _("Blending Change"));
	hist_layers(cur);
	l->blend = (CompBlend)w->value;
	hist_end(cur);
	view_damage(cur, 0, 0, comp_width(cur->ci), comp_height(cur->ci));
	adv_changed();
}

static void percent_typed(Widget *w)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!l)
		return;
	int v = atoi(w->text);
	v = v < 0 ? 0 : v > 100 ? 100 : v;
	int *field = w == l_opacity ? &l->opacity : &l->fill, nv = (v * 255 + 50) / 100;
	if (*field == nv)
		return;
	hist_begin(cur, w == l_opacity ? _("Opacity Change") : _("Fill Opacity Change"));
	hist_layers(cur);
	*field = nv;
	hist_end(cur);
	view_damage(cur, 0, 0, comp_width(cur->ci), comp_height(cur->ci));
	adv_changed();
}

static void lock_toggled(Widget *w)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!l)
		return;
	hist_begin(cur, _("Lock Transparent Pixels"));
	hist_layers(cur);
	l->lock_alpha = w->value;
	hist_end(cur);
	adv_changed();
}

static void layers_sync(void)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	l_blend->disabled = l_opacity->disabled = l_fill->disabled = l_lock->disabled = !l;
	if (!l)
		return;
	l_blend->value = l->blend;
	char v[16];
	snprintf(v, sizeof v, "%d%%", (l->opacity * 100 + 127) / 255);
	if (uw->focus != l_opacity)
		ui_set_text(l_opacity, v);
	snprintf(v, sizeof v, "%d%%", (l->fill * 100 + 127) / 255);
	if (uw->focus != l_fill)
		ui_set_text(l_fill, v);
	l_lock->value = l->lock_alpha;
}

static void hist_sync(void)
{
	if (!cur)
		return;
	const char *items[ADV_MAX_HIST + 1];
	char open_name[300];
	const char *base = cur->name;
	snprintf(open_name, sizeof open_name, "%s", base);
	items[0] = open_name;   /* (the first line: the picture as it was opened) */
	for (int i = 0; i < cur->nhist; i++)
		items[i + 1] = cur->hist[i].name;
	ui_set_items(hist, items, cur->nhist + 1);
	hist->value = cur->at;
	for (int i = 0; i <= cur->nhist; i++)
		ui_list_dim(hist, i, i > cur->at);   /* (the steps undone, greyed, as Photoshop shows them) */
	ui_list_show(hist, cur->at);
}

static void hist_clicked(Widget *w)
{
	if (!cur || w->value < 0)
		return;
	hist_goto(cur, w->value);
	view_damage(cur, 0, 0, comp_width(cur->ci), comp_height(cur->ci));
	adv_changed();
}

/* ---------- the layers' commands ---------- */

static void damage_all(void)
{
	if (cur)
		view_damage(cur, 0, 0, comp_width(cur->ci), comp_height(cur->ci));
}

/* a mask's painted tiles given to the step being made, the mask left with none */
static void mask_empty(CompLayer *l)
{
	if (!l->mask)
		return;
	int ntx = comp_tiles_x(cur->ci), n = ntx * comp_tiles_y(cur->ci);
	for (int t = 0; t < n; t++)
		if (l->mask[t]) {
			hist_mask_tile(cur, l, t % ntx, t / ntx);
			free(l->mask[t]);
			l->mask[t] = NULL;
		}
	comp_damage_all(cur->ci);
}

static void layer_cmd(int id)
{
	if (!cur)
		return;
	CompImage *ci = cur->ci;
	CompLayer *l = comp_layer(ci, cur->active);
	int n = comp_count(ci);
	switch (id) {
	case LC_NEW: {
		char name[64];
		int k = n + 1;
		snprintf(name, sizeof name, _("Layer %d"), k);
		hist_begin(cur, _("New Layer"));
		hist_layers(cur);
		if (comp_insert(ci, cur->active + 1, CL_PIXELS, name))
			cur->active++;
		hist_end(cur);
		break;
	}
	case LC_DUP:
		if (!l)
			return;
		hist_begin(cur, _("Duplicate Layer"));
		hist_layers(cur);
		{
			CompLayer *c = comp_layer_dup(ci, l);
			if (c) {
				char name[160];
				snprintf(name, sizeof name, _("%s copy"), l->name);
				snprintf(c->name, sizeof c->name, "%.127s", name);
				comp_attach(ci, cur->active + 1, c);
				cur->active++;
			}
		}
		hist_end(cur);
		break;
	case LC_DELETE:
		if (!l || n <= 1)
			return;
		hist_begin(cur, _("Delete Layer"));
		hist_layers(cur);
		comp_detach(ci, cur->active);   /* (kept by the step: an undo brings it back) */
		if (cur->active >= comp_count(ci))
			cur->active = comp_count(ci) - 1;
		hist_end(cur);
		break;
	case LC_MASK:
		if (!l || (l->mask && l->mask_on))
			return;
		hist_begin(cur, _("Add Layer Mask"));
		hist_layers(cur);
		mask_empty(l);   /* (one turned off before: started afresh) */
		if (comp_mask_add(ci, l, 0) < 0) {
			hist_end(cur);
			break;
		}
		if (cur->sel) {   /* (with a selection: the mask shows what's selected, as Photoshop does) */
			l->mask_default = 0;
			int W = comp_width(ci), H = comp_height(ci);
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++) {
					uint8_t v = cur->sel[(size_t)y * (size_t)W + (size_t)x];
					if (v) {
						hist_mask_tile(cur, l, x / COMP_TILE, y / COMP_TILE);   /* (once a tile: the history keeps its first) */
						uint8_t *mt = comp_mask_tile(ci, l, x / COMP_TILE, y / COMP_TILE, 1);
						if (mt)
							mt[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = v;
					}
				}
		}
		hist_end(cur);
		break;
	case LC_MASK_DELETE:
		if (!l || !l->mask || !l->mask_on)
			return;
		hist_begin(cur, _("Delete Layer Mask"));
		hist_layers(cur);
		mask_empty(l);   /* (its tiles to the history: an undo brings them back) */
		l->mask_on = 0, l->mask_default = 255;
		hist_end(cur);
		break;
	case LC_CLIP:
		if (!l || cur->active == 0)
			return;
		hist_begin(cur, l->clip ? _("Release Clipping Mask") : _("Create Clipping Mask"));
		hist_layers(cur);
		l->clip = !l->clip;
		hist_end(cur);
		break;
	case LC_UP: case LC_DOWN: {
		int to = cur->active + (id == LC_UP ? 1 : -1);
		if (!l || to < 0 || to >= n)
			return;
		hist_begin(cur, id == LC_UP ? _("Bring Forward") : _("Send Backward"));
		hist_layers(cur);
		comp_move(ci, cur->active, to);
		cur->active = to;
		hist_end(cur);
		break;
	}
	case LC_MERGE: case LC_MERGE_VIS: case LC_FLATTEN: {
		/* (the layers concerned composited into one: below and this; the visible ones; all, on white) */
		int W = comp_width(ci), H = comp_height(ci);
		if (id == LC_MERGE && (!l || cur->active == 0))
			return;
		CompImage *tmp = comp_new(W, H);
		if (!tmp)
			return;
		int lo = id == LC_MERGE ? cur->active - 1 : 0, hi = id == LC_MERGE ? cur->active : n - 1;
		for (int i = lo; i <= hi; i++) {
			CompLayer *s = comp_layer(ci, i);
			if (id != LC_MERGE && !s->visible)
				continue;
			CompLayer *c = comp_layer_dup(ci, s);
			if (c)
				comp_attach(tmp, comp_count(tmp), c);
		}
		uint32_t *px = malloc(sizeof *px * (size_t)W * (size_t)H);
		if (!px) {
			comp_free(tmp);
			return;
		}
		if (id == LC_FLATTEN)
			comp_flatten(tmp, 0, 0, W, H, px, W, 0xffffff);
		else
			comp_flatten(tmp, 0, 0, W, H, px, W, -1);
		comp_free(tmp);
		hist_begin(cur, id == LC_MERGE ? _("Merge Down") : id == LC_FLATTEN ? _("Flatten Image") : _("Merge Visible"));
		hist_layers(cur);
		const char *keep_name = comp_layer(ci, lo)->name;
		char name[128];
		snprintf(name, sizeof name, "%s", id == LC_FLATTEN ? _("Background") : keep_name);
		int at = lo;
		for (int i = hi; i >= lo; i--)
			if (id != LC_MERGE_VIS || comp_layer(ci, i)->visible)
				comp_detach(ci, i);
		CompLayer *m = comp_insert(ci, at, CL_PIXELS, name);
		if (m)
			comp_put(ci, m, px, W, H, W, 0, 0);
		free(px);
		cur->active = at;
		hist_end(cur);
		break;
	}
	case LC_PROPS: layer_props_dialog(); return;
	}
	damage_all();
	adv_changed();
}

/* ---------- dialogs: layer properties, the adjustments ---------- */

static UiWindow *dlg;
static Widget *dlg_w[12];
static CompLayer *dlg_layer;
static int dlg_kind, dlg_new;
static uint8_t dlg_lut_was[3][256];

static void dlg_cancel(Widget *w);
static int filter_cancel(void);
static int flt_from_dialog;   /* (the filter being tried has its dialog open: its sliders to read) */
static void flt_preview(void *arg);
static int dlg_div[6];         /* (a slider's value shown divided by this: decimals; 0 or 1: a whole number) */
static Doc *dlg_doc;           /* (the document the open dialog works on) */
static HStep *dlg_step;        /* (and the step it began there, if any) */
static CompLayer *dlg_props;   /* (Layer Properties: the layer it was opened for) */

static void dlg_gone(UiWindow *u)
{
	(void)u;
	dlg = NULL;
	dlg_props = NULL;
	if (flt_from_dialog)   /* (its sliders are gone with it) */
		ui_timer_cancel(flt_preview, NULL);
	if (filter_cancel())   /* (a filter being tried: put back) */
		;
	else if (dlg_layer && cur && cur->open)   /* (closed by its own button: as Cancel) */
		dlg_cancel(NULL);
	dlg_layer = NULL;
}

static void props_ok(Widget *w)
{
	(void)w;
	CompLayer *l = NULL;   /* (the layer it was opened for, if it's still there) */
	for (int i = 0; cur && i < comp_count(cur->ci); i++)
		if (comp_layer(cur->ci, i) == dlg_props)
			l = dlg_props;
	if (l && strcmp(l->name, dlg_w[0]->text)) {
		hist_begin(cur, _("Layer Properties"));
		hist_layers(cur);
		snprintf(l->name, sizeof l->name, "%.127s", dlg_w[0]->text);
		hist_end(cur);
	}
	ui_close(dlg);
	adv_changed();
}

static void dlg_cancel(Widget *w)
{
	(void)w;
	if (filter_cancel()) {
		if (dlg)
			ui_close(dlg);
		return;
	}
	if (dlg_layer && cur && cur->open && cur->open == dlg_step) {   /* (its step still open: nothing else has used it) */
		if (dlg_new) {   /* (a new adjustment layer, not wanted after all: gone, and its step with it) */
			for (int i = 0; i < comp_count(cur->ci); i++)
				if (comp_layer(cur->ci, i) == dlg_layer) {
					comp_remove(cur->ci, i);
					break;
				}
			if (cur->active >= comp_count(cur->ci))
				cur->active = comp_count(cur->ci) - 1;
		} else
			memcpy(dlg_layer->lut, dlg_lut_was, sizeof dlg_lut_was);
		hist_drop(cur);
		damage_all();
	}
	dlg_layer = NULL;
	if (dlg)
		ui_close(dlg);
	adv_changed();
}

static void layer_props_dialog(void)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!l)
		return;
	if (dlg)
		ui_close(dlg);
	dlg_doc = cur, dlg_step = NULL, dlg_props = l;
	dlg = ui_window(_("Layer Properties"), 320, 100, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 10, 14, 50, 16, _("Name:"));
	dlg_w[0] = ui_add(dlg, UI_EDIT, 64, 11, 246, 21, l->name);
	dlg_w[0]->all_selected = 1;
	dlg_w[0]->on_activate = props_ok;
	Widget *ok = ui_add(dlg, UI_BUTTON, 320 - 10 - 75 - 6 - 75, 66, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = props_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, 320 - 10 - 75, 66, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	dlg->focus = dlg_w[0];
	XSetTransientForHint(ui_display(), dlg->xwin, uw->xwin);
	ui_show(dlg);
}

/* the adjustment's tables from its dialog's settings */
static void adj_compute(void)
{
	CompLayer *l = dlg_layer;
	if (!l)
		return;
	double v[6];
	for (int i = 0; i < 6; i++)
		v[i] = dlg_w[i] ? dlg_w[i]->value : 0;
	switch (dlg_kind) {   /* (the shared builders: Photoshop's curves for these) */
	case ADJ_BRIGHTNESS: case ADJ_LEVELS: case ADJ_CURVES: case ADJ_EXPOSURE: case ADJ_POSTERIZE:
		fx_lut_identity(l->lut);
		if (dlg_kind == ADJ_BRIGHTNESS)
			fx_lut_brightness_contrast(l->lut, FX_RGB, (int)v[0], (int)v[1]);
		else if (dlg_kind == ADJ_LEVELS)
			fx_lut_levels(l->lut, FX_RGB, (int)v[0], (float)(v[2] / 100), (int)v[1], (int)v[3], (int)v[4]);
		else if (dlg_kind == ADJ_CURVES) {   /* (the midtones' point, dragged up or down) */
			int xy[6] = {0, 0, 128, 128 + (int)(v[0] * 1.27), 255, 255};
			fx_lut_curves(l->lut, FX_RGB, xy, 3);
		} else if (dlg_kind == ADJ_EXPOSURE)
			fx_lut_exposure(l->lut, FX_RGB, (float)(v[0] / 100), (float)(v[1] / 1000), (float)(v[2] / 100));
		else
			fx_lut_posterize(l->lut, FX_RGB, (int)v[0] < 2 ? 2 : (int)v[0]);
		damage_all();
		return;
	}
	for (int x = 0; x < 256; x++) {
		double t = x / 255.0, o = t;
		switch (dlg_kind) {
		case ADJ_BRIGHTNESS: {   /* (brightness -150..150, contrast -50..100: around the middle, as Photoshop's) */
			o = t + v[0] / 255.0;
			double c = v[1] / 100.0;
			o = (o - 0.5) * (c >= 0 ? 1 + c * 2 : 1 + c) + 0.5;
			break;
		}
		case ADJ_LEVELS: {   /* (in black, in white, gamma x100, out black, out white) */
			double ib = v[0] / 255, iw = v[1] / 255, g = v[2] / 100, ob = v[3] / 255, ow = v[4] / 255;
			double u = iw > ib ? (t - ib) / (iw - ib) : 0;
			u = u < 0 ? 0 : u > 1 ? 1 : u;
			o = ob + pow(u, 1 / (g > 0.01 ? g : 0.01)) * (ow - ob);
			break;
		}
		case ADJ_CURVES: {   /* (a midtone point dragged up or down: a gamma, near enough) */
			double g = pow(2, v[0] / 50.0);
			o = pow(t, 1 / g);
			break;
		}
		case ADJ_EXPOSURE: {   /* (exposure in stops x100, offset x1000, gamma x100) */
			o = t * pow(2, v[0] / 100.0) + v[1] / 1000.0;
			o = o < 0 ? 0 : pow(o, 1 / (v[2] > 1 ? v[2] / 100.0 : 0.01));
			break;
		}
		case ADJ_INVERT: o = 1 - t; break;
		case ADJ_POSTERIZE: {
			int lv = (int)v[0] < 2 ? 2 : (int)v[0];
			o = floor(t * lv * 0.9999) / (lv - 1);
			break;
		}
		case ADJ_THRESHOLD: o = x >= v[0] ? 1 : 0; break;
		}
		int iv = (int)lround(o * 255);
		iv = iv < 0 ? 0 : iv > 255 ? 255 : iv;
		l->lut[0][x] = l->lut[1][x] = l->lut[2][x] = (uint8_t)iv;
	}
	damage_all();
}

static void adj_changed(Widget *w)
{
	(void)w;
	adj_compute();
	for (int i = 0; i < 6; i++)
		if (dlg_w[i + 6])
			ui_damage(dlg_w[i + 6]);
}

static void draw_value(Widget *w, Surface *s)
{
	Widget *tr = w->data;
	char v[16];
	int i = 0, div;
	while (i < 6 && dlg_w[i] != tr)
		i++;
	div = i < 6 && dlg_div[i] > 1 ? dlg_div[i] : 1;
	if (div > 1)   /* (a decimal point, or the comma where the language has one) */
		i18n_number(v, (int)sizeof v, (tr ? tr->value : 0) / (double)div, div >= 1000 ? 3 : div >= 100 ? 2 : 1);
	else
		snprintf(v, sizeof v, "%d", tr ? tr->value : 0);
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	font_draw(ui_font(0), s, w->x, w->y + font_ascent(ui_font(0)) + 2, C_TEXT, v, -1);
}

static void adj_ok(Widget *w)
{
	(void)w;
	if (cur && cur->open)
		hist_end(cur);
	dlg_layer = NULL;
	ui_close(dlg);
	adv_changed();
}

static void adjust_dialog(int kind)
{
	if (!cur)
		return;
	if (dlg)
		ui_close(dlg);
	CompLayer *l = comp_layer(cur->ci, cur->active);
	dlg_new = !(l && l->kind == CL_ADJUST && (int)(intptr_t)l->user - 1 == kind);
	if (dlg_new) {
		hist_begin(cur, _(adj_names[kind]));
		hist_layers(cur);
		char name[128];
		snprintf(name, sizeof name, "%s 1", _(adj_names[kind]));
		l = comp_insert(cur->ci, cur->active + 1, CL_ADJUST, name);
		if (!l) {
			hist_end(cur);
			return;
		}
		l->user = (void *)(intptr_t)(kind + 1);
		cur->active++;
		if (cur->sel) {   /* (with a selection: its mask is the selection) */
			comp_mask_add(cur->ci, l, 1);
			int W = comp_width(cur->ci), H = comp_height(cur->ci);
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++)
					if (cur->sel[(size_t)y * (size_t)W + (size_t)x]) {
						uint8_t *mt = comp_mask_tile(cur->ci, l, x / COMP_TILE, y / COMP_TILE, 1);
						if (mt)
							mt[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = cur->sel[(size_t)y * (size_t)W + (size_t)x];
					}
		}
	} else {
		hist_begin(cur, _(adj_names[kind]));
		hist_layers(cur);
	}
	memcpy(dlg_lut_was, l->lut, sizeof dlg_lut_was);
	dlg_layer = l, dlg_kind = kind, dlg_doc = cur, dlg_step = cur->open;
	memset(dlg_w, 0, sizeof dlg_w);
	memset(dlg_div, 0, sizeof dlg_div);
	if (kind == ADJ_LEVELS)
		dlg_div[2] = 100;
	else if (kind == ADJ_EXPOSURE)
		dlg_div[0] = 100, dlg_div[1] = 1000, dlg_div[2] = 100;
	typedef struct { const char *label; int min, max, def; } Field;
	Field f[6] = {{0}};
	int nf = 0;
	switch (kind) {
	case ADJ_BRIGHTNESS: f[0] = (Field){N_("Brightness:"), -150, 150, 0}, f[1] = (Field){N_("Contrast:"), -50, 100, 0}, nf = 2; break;
	case ADJ_LEVELS:
		f[0] = (Field){N_("Input black:"), 0, 253, 0}, f[1] = (Field){N_("Input white:"), 2, 255, 255};
		f[2] = (Field){N_("Gamma:"), 10, 999, 100}, f[3] = (Field){N_("Output black:"), 0, 255, 0};
		f[4] = (Field){N_("Output white:"), 0, 255, 255}, nf = 5;
		break;
	case ADJ_CURVES: f[0] = (Field){N_("Midtones:"), -100, 100, 0}, nf = 1; break;
	case ADJ_EXPOSURE:
		f[0] = (Field){N_("Exposure:"), -500, 500, 0}, f[1] = (Field){N_("Offset:"), -500, 500, 0};
		f[2] = (Field){N_("Gamma:"), 10, 999, 100}, nf = 3;
		break;
	case ADJ_POSTERIZE: f[0] = (Field){N_("Levels:"), 2, 255, 4}, nf = 1; break;
	case ADJ_THRESHOLD: f[0] = (Field){N_("Threshold Level:"), 1, 255, 128}, nf = 1; break;
	}
	int H = 54 + nf * 34;
	dlg = ui_window(_(adj_names[kind]), 380, H, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	for (int i = 0; i < nf; i++) {
		ui_add(dlg, UI_LABEL, 10, 14 + i * 34, 110, 16, _(f[i].label));
		Widget *t = dlg_w[i] = ui_add(dlg, UI_TRACKBAR, 120, 8 + i * 34, 200, 28, "");
		t->min = f[i].min, t->max = f[i].max, t->value = f[i].def, t->step = 1;
		t->on_change = adj_changed;
		Widget *v = dlg_w[i + 6] = ui_add(dlg, UI_CUSTOM, 326, 14 + i * 34, 44, 18, "");
		v->draw = draw_value, v->data = t;
	}
	Widget *ok = ui_add(dlg, UI_BUTTON, 380 - 10 - 75 - 6 - 75, H - 33, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = adj_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, 380 - 10 - 75, H - 33, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	adj_compute();
	adv_changed();
	XSetTransientForHint(ui_display(), dlg->xwin, uw->xwin);
	ui_show(dlg);
}

/* ---------- filters ---------- */

static const char *const filter_names[FX_COUNT] = {
	N_("Gaussian Blur"), N_("Box Blur"), N_("Motion Blur"), N_("Radial Blur"), N_("Unsharp Mask"), N_("Sharpen"),
	N_("Sharpen More"), N_("Add Noise"), N_("Median"), N_("Mosaic"), N_("Emboss"), N_("Find Edges"), N_("Clouds")};
static CompLayer *flt_layer, *flt_backup;   /* (the layer being filtered, and its pixels as they were) */
static FxParams flt_p, flt_last;
static FxAdjust flt_a;
static int flt_adj = -1;   /* (an FxAdjustKind being tried in place of a filter, or -1) */
static int flt_have_last;
static Widget *flt_check[2];

/* the layer's pixels put back as they were before the filter was tried */
static void flt_restore(void)
{
	if (!cur || !flt_layer || !flt_backup)
		return;
	for (int ty = 0; ty < comp_tiles_y(cur->ci); ty++)
		for (int tx = 0; tx < comp_tiles_x(cur->ci); tx++) {
			uint32_t *src = comp_tile(cur->ci, flt_backup, tx, ty, 0), *dst = comp_tile(cur->ci, flt_layer, tx, ty, src != NULL);
			if (src && dst)
				memcpy(dst, src, sizeof *dst * COMP_TILE * COMP_TILE);
			else if (dst)
				memset(dst, 0, sizeof *dst * COMP_TILE * COMP_TILE);
		}
	comp_trim(cur->ci, flt_layer);
}

/* the dialog's settings into flt_p */
static void flt_read(void)
{
	FxParams *p = &flt_p;
	int v[6];
	for (int i = 0; i < 6; i++)
		v[i] = dlg_w[i] ? dlg_w[i]->value : 0;
	if (flt_adj >= 0) {
		FxAdjust *a = &flt_a;
		a->kind = (FxAdjustKind)flt_adj;
		if (flt_adj == FA_HUE_SAT)
			a->hs.hue = v[0], a->hs.sat = v[1], a->hs.light = v[2], a->hs.colorize = flt_check[0] && flt_check[0]->value;
		else if (flt_adj == FA_BLACK_WHITE)
			memcpy(a->bw.w, v, sizeof a->bw.w);
		else if (flt_adj == FA_VIBRANCE)
			a->vib.vibrance = v[0], a->vib.sat = v[1];
		return;
	}
	switch (p->kind) {
	case FX_GAUSSIAN: p->radius = v[0] / 10.0f; break;
	case FX_BOX: p->radius = (float)v[0]; break;
	case FX_MOTION: p->angle = (float)v[0], p->distance = (float)v[1]; break;
	case FX_RADIAL: p->amount = (float)v[0], p->zoom = flt_check[0] && flt_check[0]->value; break;
	case FX_UNSHARP: p->amount = (float)v[0], p->radius = v[1] / 10.0f, p->threshold = v[2]; break;
	case FX_NOISE:
		p->amount = v[0] / 10.0f, p->gaussian = flt_check[0] && flt_check[0]->value, p->mono = flt_check[1] && flt_check[1]->value;
		break;
	case FX_MEDIAN: p->radius = (float)v[0]; break;
	case FX_PIXELATE: p->cell = v[0]; break;
	case FX_EMBOSS: p->angle = (float)v[0], p->distance = (float)v[1], p->amount = (float)v[2]; break;
	default: break;
	}
}

static void flt_preview(void *arg)
{
	(void)arg;
	if (!cur || !flt_layer)
		return;
	if (flt_from_dialog)
		flt_read();
	flt_restore();
	if (flt_adj >= 0)
		fx_adjust(cur->ci, flt_layer, &flt_a, cur->sel);
	else
		fx_filter(cur->ci, flt_layer, &flt_p, cur->sel);
	damage_all();
}

static void flt_changed(Widget *w)
{
	(void)w;
	for (int i = 0; i < 6; i++)
		if (dlg_w[i + 6])
			ui_damage(dlg_w[i + 6]);
	ui_timer_cancel(flt_preview, NULL);   /* (dragging a slider: worked out once it rests) */
	ui_timer(120, flt_preview, NULL);
}

/* 1 when a filter was being tried (now put back and forgotten) */
static int filter_cancel(void)
{
	if (!flt_backup)
		return 0;
	ui_timer_cancel(flt_preview, NULL);
	flt_restore();
	comp_layer_free(cur->ci, flt_backup);
	flt_backup = flt_layer = NULL;
	flt_from_dialog = 0, flt_adj = -1;
	hist_drop(cur);
	damage_all();
	adv_changed();
	return 1;
}

static void filter_ok(Widget *w)
{
	(void)w;
	ui_timer_cancel(flt_preview, NULL);
	if (flt_from_dialog)
		flt_preview(NULL);   /* (the settings as they are now, even if the last change hadn't been worked out) */
	flt_from_dialog = 0;
	if (flt_adj < 0)   /* (Ctrl+F: filters only, as Photoshop's) */
		flt_last = flt_p, flt_have_last = 1;
	flt_adj = -1;
	comp_layer_free(cur->ci, flt_backup);
	flt_backup = flt_layer = NULL;
	hist_end(cur);
	if (dlg)
		ui_close(dlg);
	adv_changed();
}

/* the filter's step begun: every tile of the layer kept for Undo, and a copy to try the filter from */
static int filter_begin(const char *name)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!l || l->kind != CL_PIXELS)
		return -1;
	CompLayer *bk = comp_layer_dup(cur->ci, l);
	if (!bk)
		return -1;
	hist_begin(cur, name);
	for (int ty = 0; ty < comp_tiles_y(cur->ci); ty++)
		for (int tx = 0; tx < comp_tiles_x(cur->ci); tx++)
			hist_tile(cur, l, tx, ty);
	flt_layer = l, flt_backup = bk, dlg_doc = cur, dlg_step = cur->open;
	return 0;
}

/* a filter with nothing to set, or the last one again: done at once */
static void filter_now(const FxParams *p)
{
	if (filter_begin(_(filter_names[p->kind])))
		return;
	flt_p = *p, flt_adj = -1;
	fx_filter(cur->ci, flt_layer, &flt_p, cur->sel);
	damage_all();
	filter_ok(NULL);
}

static void filter_dialog(FxFilter kind)
{
	if (!cur)
		return;
	if (dlg)
		ui_close(dlg);
	int W = comp_width(cur->ci), H = comp_height(cur->ci);
	FxParams p = {.kind = kind, .cx = W / 2.0f, .cy = H / 2.0f, .fg = AT.fg, .bg = AT.bg, .seed = (uint32_t)rand()};
	if (kind == FX_SHARPEN || kind == FX_SHARPEN_MORE || kind == FX_FIND_EDGES || kind == FX_CLOUDS) {
		filter_now(&p);
		return;
	}
	typedef struct { const char *label; int min, max, def, div; } Field;
	Field f[3] = {{0}};
	const char *checks[2] = {NULL, NULL};
	int nf = 0;
	switch (kind) {
	case FX_GAUSSIAN: f[0] = (Field){N_("Radius:"), 1, 2500, 20, 10}, nf = 1; break;
	case FX_BOX: f[0] = (Field){N_("Radius:"), 1, 500, 5, 1}, nf = 1; break;
	case FX_MOTION: f[0] = (Field){N_("Angle:"), -180, 180, 0, 1}, f[1] = (Field){N_("Distance:"), 1, 2000, 10, 1}, nf = 2; break;
	case FX_RADIAL: f[0] = (Field){N_("Amount:"), 1, 100, 10, 1}, nf = 1, checks[0] = N_("Zoom (else Spin)"); break;
	case FX_UNSHARP:
		f[0] = (Field){N_("Amount:"), 1, 500, 50, 1}, f[1] = (Field){N_("Radius:"), 1, 2500, 10, 10};
		f[2] = (Field){N_("Threshold:"), 0, 255, 0, 1}, nf = 3;
		break;
	case FX_NOISE:
		f[0] = (Field){N_("Amount:"), 1, 4000, 125, 10}, nf = 1, checks[0] = N_("Gaussian"), checks[1] = N_("Monochromatic");
		break;
	case FX_MEDIAN: f[0] = (Field){N_("Radius:"), 1, 5, 1, 1}, nf = 1; break;
	case FX_PIXELATE: f[0] = (Field){N_("Cell Size:"), 2, 1000, 10, 1}, nf = 1; break;
	case FX_EMBOSS:
		f[0] = (Field){N_("Angle:"), -180, 180, 135, 1}, f[1] = (Field){N_("Height:"), 1, 100, 3, 1};
		f[2] = (Field){N_("Amount:"), 1, 500, 100, 1}, nf = 3;
		break;
	default: return;
	}
	if (filter_begin(_(filter_names[kind])))
		return;
	flt_p = p, flt_adj = -1, flt_from_dialog = 1;
	memset(dlg_w, 0, sizeof dlg_w);
	memset(dlg_div, 0, sizeof dlg_div);
	flt_check[0] = flt_check[1] = NULL;
	int nc = (checks[0] != NULL) + (checks[1] != NULL), DH = 54 + nf * 34 + nc * 24;
	dlg = ui_window(_(filter_names[kind]), 380, DH, 1);
	if (!dlg) {
		filter_cancel();
		return;
	}
	dlg->on_destroy = dlg_gone;
	for (int i = 0; i < nf; i++) {
		ui_add(dlg, UI_LABEL, 10, 14 + i * 34, 110, 16, _(f[i].label));
		Widget *t = dlg_w[i] = ui_add(dlg, UI_TRACKBAR, 120, 8 + i * 34, 200, 28, "");
		t->min = f[i].min, t->max = f[i].max, t->value = f[i].def, t->step = 1;
		t->on_change = flt_changed;
		dlg_div[i] = f[i].div;
		Widget *v = dlg_w[i + 6] = ui_add(dlg, UI_CUSTOM, 326, 14 + i * 34, 44, 18, "");
		v->draw = draw_value, v->data = t;
	}
	for (int i = 0; i < nc; i++) {
		flt_check[i] = ui_add(dlg, UI_CHECK, 120, 8 + nf * 34 + i * 24, 240, 20, _(checks[i]));
		flt_check[i]->on_change = flt_changed;
	}
	Widget *ok = ui_add(dlg, UI_BUTTON, 380 - 10 - 75 - 6 - 75, DH - 33, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = filter_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, 380 - 10 - 75, DH - 33, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	flt_preview(NULL);
	XSetTransientForHint(ui_display(), dlg->xwin, uw->xwin);
	ui_show(dlg);
}

/* the adjustments that change the layer's pixels (Image > Adjustments, under the line): tried as a filter is */
static const char *const pixadj_names[] = {N_("Hue/Saturation"), N_("Black & White"), N_("Vibrance"), N_("Desaturate")};
enum { PA_HUE_SAT, PA_BLACK_WHITE, PA_VIBRANCE, PA_DESATURATE, NPIXADJ };

static void pixadj_dialog(int which)
{
	if (!cur)
		return;
	if (dlg)
		ui_close(dlg);
	if (which == PA_DESATURATE) {   /* (at once: Hue/Saturation with no saturation) */
		if (filter_begin(_(pixadj_names[which])))
			return;
		flt_adj = FA_HUE_SAT;
		flt_a = (FxAdjust){.kind = FA_HUE_SAT, .hs = {0, -100, 0, 0}};
		fx_adjust(cur->ci, flt_layer, &flt_a, cur->sel);
		damage_all();
		filter_ok(NULL);
		return;
	}
	typedef struct { const char *label; int min, max, def; } Field;
	Field f[6] = {{0}};
	int nf = 0, check = 0;
	switch (which) {
	case PA_HUE_SAT:
		f[0] = (Field){N_("Hue:"), -180, 180, 0}, f[1] = (Field){N_("Saturation:"), -100, 100, 0};
		f[2] = (Field){N_("Lightness:"), -100, 100, 0}, nf = 3, check = 1;
		break;
	case PA_BLACK_WHITE:   /* (Photoshop's defaults) */
		f[0] = (Field){N_("Reds:"), -200, 300, 40}, f[1] = (Field){N_("Yellows:"), -200, 300, 60};
		f[2] = (Field){N_("Greens:"), -200, 300, 40}, f[3] = (Field){N_("Cyans:"), -200, 300, 60};
		f[4] = (Field){N_("Blues:"), -200, 300, 20}, f[5] = (Field){N_("Magentas:"), -200, 300, 80}, nf = 6;
		break;
	case PA_VIBRANCE: f[0] = (Field){N_("Vibrance:"), -100, 100, 0}, f[1] = (Field){N_("Saturation:"), -100, 100, 0}, nf = 2; break;
	default: return;
	}
	if (filter_begin(_(pixadj_names[which])))
		return;
	flt_adj = which == PA_HUE_SAT ? FA_HUE_SAT : which == PA_BLACK_WHITE ? FA_BLACK_WHITE : FA_VIBRANCE;
	flt_from_dialog = 1;
	memset(dlg_w, 0, sizeof dlg_w);
	memset(dlg_div, 0, sizeof dlg_div);
	flt_check[0] = flt_check[1] = NULL;
	int DH = 54 + nf * 34 + check * 24;
	dlg = ui_window(_(pixadj_names[which]), 380, DH, 1);
	if (!dlg) {
		filter_cancel();
		return;
	}
	dlg->on_destroy = dlg_gone;
	for (int i = 0; i < nf; i++) {
		ui_add(dlg, UI_LABEL, 10, 14 + i * 34, 110, 16, _(f[i].label));
		Widget *t = dlg_w[i] = ui_add(dlg, UI_TRACKBAR, 120, 8 + i * 34, 200, 28, "");
		t->min = f[i].min, t->max = f[i].max, t->value = f[i].def, t->step = 1;
		t->on_change = flt_changed;
		Widget *v = dlg_w[i + 6] = ui_add(dlg, UI_CUSTOM, 326, 14 + i * 34, 44, 18, "");
		v->draw = draw_value, v->data = t;
	}
	if (check) {
		flt_check[0] = ui_add(dlg, UI_CHECK, 120, 8 + nf * 34, 240, 20, _("Colorize"));
		flt_check[0]->on_change = flt_changed;
	}
	Widget *ok = ui_add(dlg, UI_BUTTON, 380 - 10 - 75 - 6 - 75, DH - 33, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = filter_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, 380 - 10 - 75, DH - 33, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	flt_preview(NULL);
	XSetTransientForHint(ui_display(), dlg->xwin, uw->xwin);
	ui_show(dlg);
}

/* the open dialog finished (OK) or given up (Cancel) on the document it works on, whichever is shown: for when
   that document goes away or another step is about to begin (the dialogs aren't modal) */
static void dialog_settle(int commit)
{
	if (!dlg)
		return;
	Doc *was = cur;
	if (dlg_doc)
		cur = dlg_doc;
	if (flt_backup) {
		if (commit)
			filter_ok(NULL);
		else
			dlg_cancel(NULL);
	} else if (dlg_layer) {
		if (commit)
			adj_ok(NULL);
		else
			dlg_cancel(NULL);
	}
	if (dlg)
		ui_close(dlg);
	cur = was;
	dlg_doc = NULL, dlg_step = NULL;
}

static void step_interrupted(Doc *d)
{
	if (xform_active(d)) {
		xform_settle(1);
		return;
	}
	if (dlg && d == dlg_doc && dlg_step && d->open == dlg_step)
		dialog_settle(1);
}

/* ---------- documents ---------- */

static void title(void)
{
	char t[600], d[400] = "";
	if (cur)
		doc_title(cur, d, sizeof d);
	snprintf(t, sizeof t, "%s%s%s", d, *d ? " - " : "", _("Paint"));
	Display *dp = ui_display();
	XStoreName(dp, uw->xwin, t);
	XChangeProperty(dp, uw->xwin, XInternAtom(dp, "_NET_WM_NAME", False), XInternAtom(dp, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

void adv_colors_changed(void)
{
	colors_sync();
	ui_damage(panels);
}

void adv_changed(void)
{
	if (!on)
		return;
	layers_sync();
	hist_sync();
	title();
	ui_damage(layerlist);
	ui_damage(tabs);
	ui_damage(status);
	ui_damage(panels);
}

static void show_doc(Doc *d)
{
	if (!xform_active(d))
		xform_settle(1);
	if (dlg && dlg_doc && dlg_doc != d)   /* (its document no longer shown: given up) */
		dialog_settle(0);
	cur = d;
	view_show(d);
	adv_changed();
	ui_redraw(uw);
}

static void add_doc(Doc *d)
{
	Doc **p = &docs;
	while (*p)
		p = &(*p)->next;
	*p = d;
	show_doc(d);
	view_fit();
}

static void close_doc(Doc *d)
{
	/* (changes not saved: asked about in classic Paint's way, through the same window's Save) */
	for (Doc **p = &docs; *p; p = &(*p)->next)
		if (*p == d) {
			*p = d->next;
			break;
		}
	if (dlg && dlg_doc == d)
		dialog_settle(0);
	if (xform_active(d))
		xform_settle(0);
	view_free_doc(d);
	doc_free(d);
	if (cur == d)
		cur = NULL;
	if (!docs) {
		Doc *n = doc_new_blank(640, 480, 0xffffff, _("Untitled-1"));
		if (n)
			docs = n;
	}
	show_doc(cur ? cur : docs);
}

static void close_answered(int yes, void *arg)
{
	for (Doc *d = docs; yes && d; d = d->next)   /* (still open: it may have gone while the question was up) */
		if (d == arg) {
			close_doc(d);
			break;
		}
}

/* closed, after asking if it has changes not saved */
static void ask_close_doc(Doc *d)
{
	if (!d->modified) {
		close_doc(d);
		return;
	}
	char t[600];
	snprintf(t, sizeof t, _("Close \"%.400s\" without saving its changes?"), d->name);
	ui_confirm(_("Paint"), t, "dialog-warning", _("Close"), _("Cancel"), close_answered, d);
}

/* ---------- the status bar ---------- */

static void draw_status(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	if (!cur)
		return;
	BFont *f = ui_font(0);
	char z[32], doc[96], pos[400];
	i18n_number(z, sizeof z, cur->zoom * 100, 2);
	snprintf(z + strlen(z), sizeof z - strlen(z), "%%");
	snprintf(doc, sizeof doc, "%d \xc3\x97 %d px  \xc2\xb7  %s: %d", comp_width(cur->ci), comp_height(cur->ci), _("Layers"), comp_count(cur->ci));
	view_status(pos, sizeof pos);
	if (xform_active(cur))
		snprintf(pos, sizeof pos, "%s", xform_mode() == XFORM_DISTORT ? _("Drag a corner or a side to move it by itself. Enter: apply. Esc: cancel.") :
		                                 xform_mode() == XFORM_PERSPECTIVE ? _("Drag a corner to see it at a slant: the one beside it moves the other way. Enter: apply. Esc: cancel.") :
		                                 _("Drag a handle to resize it, or outside the box to rotate. Shift: in proportion, or by 15°. Enter: apply. Esc: cancel."));
	else if (tool_hover >= 0)
		snprintf(pos, sizeof pos, "%s", _(tool_names[tool_hover]));
	const char *parts[3] = {z, doc, pos};
	int widths[3] = {70, 260, 0}, x = w->x + 2;
	for (int i = 0; i < 3; i++) {
		int pw = widths[i] ? widths[i] : w->x + w->w - x - 2;
		bevel(s->pm, x, w->y + 2, pw - 2, w->h - 3, BEVEL_THIN_IN);
		font_draw_fit(f, s, x + 5, w->y + 2 + (w->h - 3 - font_height(f)) / 2 + font_ascent(f), pw - 12, C_TEXT, parts[i]);
		x += pw;
	}
}

/* ---------- files ---------- */

static const char *const open_exts[] = {".ora", ".psd", ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp", NULL};
static const char *const save_types[] = {N_("OpenRaster, with layers (*.ora)"), N_("Photoshop (*.psd)"), "PNG (*.png)", "JPEG (*.jpg)",
                                         "WebP (*.webp)", "TIFF (*.tif)", N_("24-bit Bitmap (*.bmp)")};
static const char *const save_exts[] = {".ora", ".psd", ".png", ".jpg", ".webp", ".tif", ".bmp"};

static void opened(const char *path)
{
	char err[300];
	Doc *d = doc_open(path, err, sizeof err);
	if (!d) {
		char t[4500];
		snprintf(t, sizeof t, "%.4000s\n\n%.300s", path, err);
		ui_message(_("Paint"), t);
		return;
	}
	add_doc(d);
}

static int no_wrap;   /* (entering to open a layered file: classic Paint's blank picture stays behind) */

/* a file opened in advanced mode, entering it if need be (the only way to open a layered file) */
int adv_open(UiWindow *u, const char *path, int keep_classic)
{
	if (!on) {
		no_wrap = !keep_classic;
		adv_enter(u, NULL);
		no_wrap = 0;
	}
	int n = 0;
	for (Doc *d = docs; d; d = d->next)
		n++;
	opened(path);
	for (Doc *d = docs; d; d = d->next)
		n--;
	return n < 0 ? 0 : -1;
}

static void saved_as(const char *path, int type)
{
	(void)type;
	if (!cur)
		return;
	char err[300];
	int flat;
	if (doc_save(cur, path, &flat, err, sizeof err)) {
		char t[4500];
		snprintf(t, sizeof t, "%.4000s\n\n%.300s", path, err);
		ui_message(_("Paint"), t);
		return;
	}
	if (flat)
		ui_message(_("Paint"), _("The picture was saved flattened: this kind of file has no layers. Save it as OpenRaster (.ora) or Photoshop (.psd) to keep them."));
	adv_changed();
}

static void save_as(void)
{
	if (!cur || file_dialog_open())
		return;
	char dir[PATH_MAX], name[300];
	if (*cur->path)
		snprintf(dir, sizeof dir, "%s", cur->path);
	else if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	snprintf(name, sizeof name, "%s", cur->name);
	char *dot = strrchr(name, '.');
	if (dot && !*cur->path)
		*dot = 0;
	const char *types[7];
	for (int i = 0; i < 7; i++)
		types[i] = i < 2 || i == 6 ? _(save_types[i]) : save_types[i];
	int type = 0;
	if (comp_count(cur->ci) > 1 && !doc_layered_file(name)) {   /* (layers: OpenRaster first, as Photoshop offers PSD) */
		if ((dot = strrchr(name, '.')))
			snprintf(dot, sizeof name - (size_t)(dot - name), ".ora");
	} else if (*cur->path) {
		const char *e = strrchr(cur->path, '.');
		for (int i = 0; e && i < 7; i++)
			if (!strcasecmp(e, save_exts[i]))
				type = i;
	}
	file_save_as(uw, dir, name, types, save_exts, 7, type, saved_as);
}

static void save(void)
{
	if (!cur)
		return;
	if (!*cur->path) {
		save_as();
		return;
	}
	saved_as(cur->path, 0);
}

/* ---------- the menus ---------- */

enum { AM_NEW = 1, AM_OPEN, AM_SAVE, AM_SAVE_AS, AM_CLOSE, AM_LEAVE, AM_UNDO, AM_REDO, AM_STEP_BACK, AM_FILL_FG, AM_FILL_BG,
       AM_CUT, AM_COPY, AM_COPY_MERGED, AM_PASTE, AM_CLEAR, AM_SEL_ALL, AM_SEL_NONE, AM_SEL_INV, AM_ZOOM_IN, AM_ZOOM_OUT, AM_FIT, AM_ACTUAL, AM_ADJ0,
       AM_LAYER0 = AM_ADJ0 + NADJ, AM_FLIP_H = AM_LAYER0 + 32, AM_FLIP_V, AM_XFORM, AM_DISTORT, AM_PERSPECTIVE, AM_TURN1, AM_TURN2, AM_TURN3, AM_MIRROR_H, AM_MIRROR_V, AM_CROP_SEL, AM_ABOUT, AM_LAST_FILTER, AM_PIXADJ0,
       AM_FILTER0 = AM_PIXADJ0 + 8 };   /* (AM_FILTER0 + an FxFilter) */

static void fill_sel(uint32_t c, int clear, const char *name)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!l || l->kind != CL_PIXELS)
		return;
	int W = comp_width(cur->ci), H = comp_height(cur->ci), ntx = comp_tiles_x(cur->ci);
	hist_begin(cur, name);
	for (int ty = cur->sel_y / COMP_TILE; ty <= (cur->sel_y + cur->sel_h - 1) / COMP_TILE && ty < comp_tiles_y(cur->ci); ty++)
		for (int tx = cur->sel_x / COMP_TILE; tx <= (cur->sel_x + cur->sel_w - 1) / COMP_TILE && tx < ntx; tx++) {
			hist_tile(cur, l, tx, ty);
			uint32_t *px = comp_tile(cur->ci, l, tx, ty, !clear);
			if (!px)
				continue;
			for (int y = ty * COMP_TILE; y < (ty + 1) * COMP_TILE && y < H; y++)
				for (int x = tx * COMP_TILE; x < (tx + 1) * COMP_TILE && x < W; x++) {
					int a = sel_at(cur, x, y), k = (y % COMP_TILE) * COMP_TILE + x % COMP_TILE;
					if (!a)
						continue;
					if (clear) {
						uint32_t p = px[k], o = 0, keep = 255 - (uint32_t)a;
						for (int sh = 0; sh < 32; sh += 8)
							o |= (((p >> sh & 255) * keep + 127) / 255) << sh;
						px[k] = o;
					} else
						px[k] = comp_blend_px(px[k], 0xff000000u | c, CB_NORMAL, a);
				}
		}
	comp_trim(cur->ci, l);
	hist_end(cur);
	damage_all();
	adv_changed();
}

/* what's selected (all of it, with nothing selected) put on the clipboard: the layer's own pixels, or as the layers show
   together. 0: there's nothing there */
static int copy(int merged)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	if (!cur || (!merged && (!l || l->kind != CL_PIXELS)) || cur->sel_w < 1 || cur->sel_h < 1)
		return 0;
	int x0 = cur->sel_x, y0 = cur->sel_y, w = cur->sel_w, h = cur->sel_h;
	uint32_t *px = malloc((size_t)w * (size_t)h * 4), some = 0;
	size_t n;
	if (!px)
		return 0;
	if (merged)
		comp_render(cur->ci, x0, y0, w, h, px, w);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint32_t *p = &px[(size_t)y * (size_t)w + (size_t)x], a = (uint32_t)sel_at(cur, x0 + x, y0 + y);
			uint32_t c = comp_unpremul(merged ? *p : comp_get(cur->ci, l, x0 + x, y0 + y));
			*p = (c & 0xffffff) | ((c >> 24) * a + 127) / 255 << 24;   /* (a soft edge: as much less of it) */
			some |= *p >> 24;
		}
	uint8_t *png = some ? image_png(px, w, h, &n) : NULL;
	free(px);
	if (png)
		clip_set_png(png, n), free(png);
	else if (!some)
		ui_message(_("Paint"), _("There's nothing there on this layer to copy."));
	return png != NULL;
}

/* the clipboard's picture on a layer of its own, in the middle of what's selected, or of what's in sight. bigger: the picture
   made as large as it first */
static Image pasting;
static void paste_layer(int bigger, void *arg)
{
	(void)arg;
	if (!cur || !pasting.px)   /* (closed while it was asked) */
		return;
	int W = comp_width(cur->ci), H = comp_height(cur->ci), w = pasting.w, h = pasting.h;
	double cx = cur->sel_x + cur->sel_w / 2.0, cy = cur->sel_y + cur->sel_h / 2.0;
	char name[64];
	if (!cur->sel)
		view_middle(&cx, &cy);
	CompImage *n = bigger ? comp_reframe(cur->ci, 0, 0, W > w ? W : w, H > h ? H : h) : NULL;
	if (n)
		W = comp_width(n), H = comp_height(n);
	int x = (int)floor(cx - w / 2.0 + 0.5), y = (int)floor(cy - h / 2.0 + 0.5);
	x = x > W - w ? W - w : x, x = x < 0 ? 0 : x, y = y > H - h ? H - h : y, y = y < 0 ? 0 : y;   /* (all of it on the picture, when it fits) */
	snprintf(name, sizeof name, _("Layer %d"), comp_count(cur->ci) + 1);
	hist_begin(cur, _("Paste"));
	if (n)
		view_free_doc(cur), hist_whole(cur, n);
	else {
		hist_layers(cur);
		if (cur->sel)
			hist_selection(cur), sel_none(cur);
	}
	CompLayer *l = comp_insert(cur->ci, cur->active + 1, CL_PIXELS, name);
	if (l)
		cur->active++, comp_put(cur->ci, l, pasting.px, w, h, w, x, y), comp_damage_all(cur->ci);
	hist_end(cur);
	free(pasting.px), pasting = (Image){0};
	choose_tool(AT_MOVE);   /* (to be put where it belongs) */
	damage_all();
	adv_changed();
}
static void pasted(const char *data, size_t len)
{
	if (!on || !data || view_dragging())
		return;
	free(pasting.px), pasting = (Image){0};
	if (image_read(data, len, &pasting) != 0)
		return;
	image_straight(&pasting);
	if (!cur) {   /* (with nothing open: a picture of its own) */
		Doc *d = doc_new_blank(pasting.w, pasting.h, 0, _("Untitled"));
		CompLayer *l = d ? comp_layer(d->ci, 0) : NULL;
		if (l)
			comp_put(d->ci, l, pasting.px, pasting.w, pasting.h, pasting.w, 0, 0), comp_damage_all(d->ci);
		free(pasting.px), pasting = (Image){0};
		if (d)
			d->modified = 1, add_doc(d), adv_changed();
	} else if (pasting.w > comp_width(cur->ci) || pasting.h > comp_height(cur->ci))
		ui_confirm(_("Paint"), _("The image in the clipboard is larger than the bitmap.\nWould you like the bitmap enlarged?"), "dialog-question", _("Yes"), _("No"), paste_layer, NULL);
	else
		paste_layer(0, NULL);
}

static void flip(int horizontal)
{
	if (!cur)
		return;
	int W = comp_width(cur->ci), H = comp_height(cur->ci);
	CompImage *n = comp_reframe(cur->ci, 0, 0, W, H);
	if (!n)
		return;
	for (int i = 0; i < comp_count(n); i++) {   /* (each layer's pixels, mirrored) */
		CompLayer *src = comp_layer(cur->ci, i), *dst = comp_layer(n, i);
		for (int t = 0; t < comp_tiles_x(n) * comp_tiles_y(n); t++)
			free(dst->tiles[t]), dst->tiles[t] = NULL;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				uint32_t p = comp_get(cur->ci, src, horizontal ? W - 1 - x : x, horizontal ? y : H - 1 - y);
				if (!p)
					continue;
				uint32_t *t = comp_tile(n, dst, x / COMP_TILE, y / COMP_TILE, 1);
				if (t)
					t[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = p;
			}
		if (src->mask && dst->mask) {   /* (its mask with it) */
			int ntx = comp_tiles_x(n), nt = ntx * comp_tiles_y(n);
			for (int t = 0; t < nt; t++)
				free(dst->mask[t]), dst->mask[t] = NULL;
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++) {
					int fx = horizontal ? W - 1 - x : x, fy = horizontal ? y : H - 1 - y;
					const uint8_t *mt = src->mask[(fy / COMP_TILE) * ntx + fx / COMP_TILE];
					uint8_t v = mt ? mt[(fy % COMP_TILE) * COMP_TILE + fx % COMP_TILE] : src->mask_default;
					if (v == dst->mask_default)
						continue;
					uint8_t *m = comp_mask_tile(n, dst, x / COMP_TILE, y / COMP_TILE, 1);
					if (m)
						m[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = v;
				}
		}
	}
	view_free_doc(cur);
	hist_begin(cur, horizontal ? _("Flip Canvas Horizontal") : _("Flip Canvas Vertical"));
	hist_whole(cur, n);
	hist_end(cur);
	damage_all();
	adv_changed();
}

/* Free Transform begun, or turned and mirrored at once by the menu (in the one that's begun, when there is) */
static void transform(int id)
{
	static const char *const names[] = {N_("Free Transform"), N_("Distort"), N_("Perspective"), N_("Rotate 90° Clockwise"), N_("Rotate 180°"),
	                                    N_("Rotate 90° Counterclockwise"), N_("Flip Horizontal"), N_("Flip Vertical")};
	int was = xform_active(cur), stays = id <= AM_PERSPECTIVE;   /* (stays: left open, for the handles to be dragged) */
	if (!cur)
		return;
	if (!was && xform_begin(cur, _(names[id - AM_XFORM])) != 1) {
		ui_message(_("Paint"), _("There's nothing there on this layer to transform."));
		return;
	}
	if (id >= AM_TURN1 && id <= AM_TURN3)
		xform_turn(id - AM_TURN1 + 1);
	else if (!stays)
		xform_mirror(id == AM_MIRROR_H);
	else
		xform_set_mode(id == AM_DISTORT ? XFORM_DISTORT : id == AM_PERSPECTIVE ? XFORM_PERSPECTIVE : XFORM_FREE);
	if (!was && !stays)
		xform_end(1);
	else {
		uw->focus = view;
		opt_layout();
		xform_sync();
		ui_redraw(uw);
	}
}

static void adv_command(int id)
{
	if (!(id >= AM_XFORM && id <= AM_MIRROR_V) && !(id >= AM_ZOOM_IN && id <= AM_ACTUAL) && xform_active(NULL)) {
		if (id == AM_UNDO || id == AM_STEP_BACK) {   /* (its own last change; with none, given up) */
			if (!xform_undo())
				xform_done(0);
			xform_sync();
			adv_changed();
			return;
		}
		xform_done(1);
	}
	switch (id) {
	case AM_XFORM: case AM_DISTORT: case AM_PERSPECTIVE: case AM_TURN1: case AM_TURN2: case AM_TURN3: case AM_MIRROR_H: case AM_MIRROR_V: transform(id); break;
	case AM_NEW: {
		static int untitled = 1;
		char name[64];
		snprintf(name, sizeof name, _("Untitled-%d"), ++untitled);
		Doc *d = doc_new_blank(1280, 720, 0xffffff, name);
		if (d)
			add_doc(d);
		break;
	}
	case AM_OPEN: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		file_browse(uw, dir, open_exts, "image-x-generic", opened);
		break;
	}
	case AM_SAVE: save(); break;
	case AM_SAVE_AS: save_as(); break;
	case AM_CLOSE: if (cur) ask_close_doc(cur); break;
	case AM_LEAVE: adv_leave(); return;
	case AM_UNDO: case AM_STEP_BACK:
		if (cur && hist_undo(cur))
			damage_all();
		break;
	case AM_REDO:
		if (cur && hist_redo(cur))
			damage_all();
		break;
	case AM_FILL_FG: fill_sel(AT.fg, 0, _("Fill")); break;
	case AM_FILL_BG: fill_sel(AT.bg, 0, _("Fill")); break;
	case AM_CUT:
		if (copy(0))
			fill_sel(0, 1, _("Cut"));
		break;
	case AM_COPY: copy(0); break;
	case AM_COPY_MERGED: copy(1); break;
	case AM_PASTE: clip_paste_png(pasted); break;   /* (it comes in its own time) */
	case AM_CLEAR: fill_sel(0, 1, _("Clear")); break;
	case AM_SEL_ALL: case AM_SEL_NONE: case AM_SEL_INV:
		if (!cur)
			break;
		hist_begin(cur, id == AM_SEL_ALL ? _("Select All") : id == AM_SEL_NONE ? _("Deselect") : _("Inverse"));
		hist_selection(cur);
		if (id == AM_SEL_ALL)
			sel_all(cur);
		else if (id == AM_SEL_NONE)
			sel_none(cur);
		else
			sel_invert(cur);
		hist_end(cur);
		ui_damage(view);
		break;
	case AM_ZOOM_IN: if (cur) view_zoom(cur->zoom * 2, -1, -1); break;
	case AM_ZOOM_OUT: if (cur) view_zoom(cur->zoom / 2, -1, -1); break;
	case AM_FIT: view_fit(); break;
	case AM_ACTUAL: view_zoom(1, -1, -1); break;
	case AM_FLIP_H: flip(1); break;
	case AM_FLIP_V: flip(0); break;
	case AM_CROP_SEL:
		if (cur && cur->sel) {
			CompImage *n = comp_reframe(cur->ci, cur->sel_x, cur->sel_y, cur->sel_w, cur->sel_h);
			if (n) {
				view_free_doc(cur);
				hist_begin(cur, _("Crop"));
				hist_whole(cur, n);
				hist_end(cur);
				damage_all();
			}
		}
		break;
	case AM_LAST_FILTER:
		if (flt_have_last && !dlg) {
			flt_last.seed = (uint32_t)rand();
			filter_now(&flt_last);
		}
		break;
	case AM_ABOUT:
		ui_message(_("About Paint"), _("Deskpad Paint, advanced mode\n\nLayers are kept in OpenRaster (.ora) and Photoshop (.psd) files."));
		break;
	default:
		if (id >= AM_ADJ0 && id < AM_ADJ0 + NADJ)
			adjust_dialog(id - AM_ADJ0);
		else if (id >= AM_PIXADJ0 && id < AM_PIXADJ0 + NPIXADJ)
			pixadj_dialog(id - AM_PIXADJ0);
		else if (id >= AM_FILTER0 && id < AM_FILTER0 + FX_COUNT)
			filter_dialog((FxFilter)(id - AM_FILTER0));
		else if (id > AM_LAYER0 && id < AM_LAYER0 + 32)
			layer_cmd(id - AM_LAYER0);
	}
	adv_changed();
}

static void menu_chosen(UiWindow *u, int id)
{
	(void)u;
	adv_command(id);
}

static void menubar_clicked(Widget *w)
{
	CompLayer *l = cur ? comp_layer(cur->ci, cur->active) : NULL;
	int sel = cur && cur->sel, n = cur ? comp_count(cur->ci) : 0;
	switch (w->value) {
	case 0: {
		UiMenuItem m[] = {
		    {.label = _("New...\tCtrl+N"), .id = AM_NEW}, {.label = _("Open...\tCtrl+O"), .id = AM_OPEN},
		    {.label = _("Close\tCtrl+W"), .id = AM_CLOSE}, {.separator = 1},
		    {.label = _("Save\tCtrl+S"), .id = AM_SAVE}, {.label = _("Save As...\tCtrl+Shift+S"), .id = AM_SAVE_AS}, {.separator = 1},
		    {.label = _("Leave Advanced Mode\tCtrl+Shift+A"), .id = AM_LEAVE}};
		ui_menubar_open(w, m, 8, menu_chosen);
		break;
	}
	case 1: {
		char u[96], r[96];
		snprintf(u, sizeof u, cur && cur->at > 0 ? _("Undo %s\tCtrl+Z") : _("Undo\tCtrl+Z"), cur && cur->at > 0 ? cur->hist[cur->at - 1].name : "");
		snprintf(r, sizeof r, cur && cur->at < cur->nhist ? _("Redo %s\tCtrl+Shift+Z") : _("Redo\tCtrl+Shift+Z"),
		         cur && cur->at < cur->nhist ? cur->hist[cur->at].name : "");
		int no = !l || l->kind != CL_PIXELS, turning = xform_active(cur);
		if (turning)
			snprintf(u, sizeof u, _("Undo %s\tCtrl+Z"), _("Free Transform"));
		static UiMenuItem turns[9];   /* (kept: the menu's open after this returns) */
		static const char *const turn_names[] = {N_("Distort"), N_("Perspective"), NULL, N_("Rotate 180°"), N_("Rotate 90° Clockwise"), N_("Rotate 90° Counterclockwise"), NULL,
		                                         N_("Flip Horizontal"), N_("Flip Vertical")};
		static const int turn_ids[] = {AM_DISTORT, AM_PERSPECTIVE, 0, AM_TURN2, AM_TURN1, AM_TURN3, 0, AM_MIRROR_H, AM_MIRROR_V};
		for (int i = 0; i < 9; i++)
			turns[i] = turn_names[i] ? (UiMenuItem){.label = _(turn_names[i]), .id = turn_ids[i]} : (UiMenuItem){.separator = 1};
		UiMenuItem m[] = {
		    {.label = u, .id = AM_UNDO, .disabled = !turning && (!cur || cur->at <= 0)}, {.label = r, .id = AM_REDO, .disabled = !cur || cur->at >= cur->nhist},
		    {.label = _("Step Backward\tCtrl+Alt+Z"), .id = AM_STEP_BACK, .disabled = !cur || cur->at <= 0}, {.separator = 1},
		    {.label = _("Cut\tCtrl+X"), .id = AM_CUT, .disabled = no}, {.label = _("Copy\tCtrl+C"), .id = AM_COPY, .disabled = no},
		    {.label = _("Copy Merged\tCtrl+Shift+C"), .id = AM_COPY_MERGED, .disabled = !cur}, {.label = _("Paste\tCtrl+V"), .id = AM_PASTE}, {.separator = 1},
		    {.label = _("Free Transform\tCtrl+T"), .id = AM_XFORM, .disabled = no}, {.label = _("Transform"), .sub = turns, .nsub = 9, .disabled = no}, {.separator = 1},
		    {.label = _("Fill with Foreground\tAlt+Backspace"), .id = AM_FILL_FG, .disabled = no},
		    {.label = _("Fill with Background\tCtrl+Backspace"), .id = AM_FILL_BG, .disabled = no},
		    {.label = _("Clear\tDel"), .id = AM_CLEAR, .disabled = no}};
		ui_menubar_open(w, m, (int)(sizeof m / sizeof *m), menu_chosen);
		break;
	}
	case 2: {
		/* (the adjustment layers first; then, under a line, those that change the layer's own pixels) */
		static UiMenuItem adj[NADJ + 1 + NPIXADJ];
		static char pl[NPIXADJ][96];
		int pixels = l && l->kind == CL_PIXELS;
		for (int i = 0; i < NADJ; i++)
			adj[i] = (UiMenuItem){.label = _(adj_names[i]), .id = AM_ADJ0 + i};
		adj[NADJ] = (UiMenuItem){.separator = 1};
		for (int i = 0; i < NPIXADJ; i++) {
			snprintf(pl[i], sizeof pl[i], "%s%s", _(pixadj_names[i]), i == PA_DESATURATE ? "\tCtrl+Shift+U" : i == PA_HUE_SAT ? "...\tCtrl+U" : "...");
			adj[NADJ + 1 + i] = (UiMenuItem){.label = pl[i], .id = AM_PIXADJ0 + i, .disabled = !pixels};
		}
		UiMenuItem m[] = {
		    {.label = _("Adjustments"), .sub = adj, .nsub = NADJ + 1 + NPIXADJ}, {.separator = 1},
		    {.label = _("Crop"), .id = AM_CROP_SEL, .disabled = !sel},
		    {.label = _("Flip Canvas Horizontal"), .id = AM_FLIP_H}, {.label = _("Flip Canvas Vertical"), .id = AM_FLIP_V}};
		ui_menubar_open(w, m, 5, menu_chosen);
		break;
	}
	case 3: {
		UiMenuItem m[] = {
		    {.label = _("New Layer\tCtrl+Shift+N"), .id = AM_LAYER0 + LC_NEW},
		    {.label = _("Duplicate Layer\tCtrl+J"), .id = AM_LAYER0 + LC_DUP, .disabled = !l},
		    {.label = _("Delete Layer"), .id = AM_LAYER0 + LC_DELETE, .disabled = n <= 1},
		    {.label = _("Layer Properties..."), .id = AM_LAYER0 + LC_PROPS, .disabled = !l}, {.separator = 1},
		    {.label = _("Add Layer Mask"), .id = AM_LAYER0 + LC_MASK, .disabled = !l || (l->mask && l->mask_on)},
		    {.label = _("Delete Layer Mask"), .id = AM_LAYER0 + LC_MASK_DELETE, .disabled = !l || !l->mask || !l->mask_on},
		    {.label = l && l->clip ? _("Release Clipping Mask\tCtrl+Alt+G") : _("Create Clipping Mask\tCtrl+Alt+G"),
		     .id = AM_LAYER0 + LC_CLIP, .disabled = !l || cur->active == 0},
		    {.separator = 1},
		    {.label = _("Bring Forward\tCtrl+]"), .id = AM_LAYER0 + LC_UP, .disabled = !l || cur->active >= n - 1},
		    {.label = _("Send Backward\tCtrl+["), .id = AM_LAYER0 + LC_DOWN, .disabled = !l || cur->active <= 0}, {.separator = 1},
		    {.label = _("Merge Down\tCtrl+E"), .id = AM_LAYER0 + LC_MERGE, .disabled = !l || cur->active <= 0},
		    {.label = _("Merge Visible\tCtrl+Shift+E"), .id = AM_LAYER0 + LC_MERGE_VIS, .disabled = n <= 1},
		    {.label = _("Flatten Image"), .id = AM_LAYER0 + LC_FLATTEN}};
		ui_menubar_open(w, m, 15, menu_chosen);
		break;
	}
	case 4: {
		UiMenuItem m[] = {{.label = _("All\tCtrl+A"), .id = AM_SEL_ALL}, {.label = _("Deselect\tCtrl+D"), .id = AM_SEL_NONE, .disabled = !sel},
		                  {.label = _("Inverse\tCtrl+Shift+I"), .id = AM_SEL_INV}};
		ui_menubar_open(w, m, 3, menu_chosen);
		break;
	}
	case 5: {   /* (as Photoshop's: the kinds of filter in submenus, "..." on those that ask) */
		static UiMenuItem blur[4], sharpen[3], noise[2], pixelate[1], stylize[2], render[1];
		static char last[160], labels[FX_COUNT][96];
		for (int i = 0; i < FX_COUNT; i++) {
			int asks = i != FX_SHARPEN && i != FX_SHARPEN_MORE && i != FX_FIND_EDGES && i != FX_CLOUDS;
			snprintf(labels[i], sizeof labels[i], "%s%s", _(filter_names[i]), asks ? "..." : "");
		}
#define FI(k) (UiMenuItem){.label = labels[k], .id = AM_FILTER0 + (k), .disabled = !pixels}
		int pixels = l && l->kind == CL_PIXELS;
		blur[0] = FI(FX_BOX), blur[1] = FI(FX_GAUSSIAN), blur[2] = FI(FX_MOTION), blur[3] = FI(FX_RADIAL);
		sharpen[0] = FI(FX_SHARPEN), sharpen[1] = FI(FX_SHARPEN_MORE), sharpen[2] = FI(FX_UNSHARP);
		noise[0] = FI(FX_NOISE), noise[1] = FI(FX_MEDIAN);
		pixelate[0] = FI(FX_PIXELATE);
		stylize[0] = FI(FX_EMBOSS), stylize[1] = FI(FX_FIND_EDGES);
		render[0] = FI(FX_CLOUDS);
#undef FI
		if (flt_have_last)
			snprintf(last, sizeof last, "%s	Ctrl+F", _(filter_names[flt_last.kind]));
		else
			snprintf(last, sizeof last, "%s	Ctrl+F", _("Last Filter"));
		UiMenuItem m[] = {
		    {.label = last, .id = AM_LAST_FILTER, .disabled = !flt_have_last || !pixels}, {.separator = 1},
		    {.label = _("Blur"), .sub = blur, .nsub = 4}, {.label = _("Noise"), .sub = noise, .nsub = 2},
		    {.label = _("Pixelate"), .sub = pixelate, .nsub = 1}, {.label = _("Render"), .sub = render, .nsub = 1},
		    {.label = _("Sharpen"), .sub = sharpen, .nsub = 3}, {.label = _("Stylize"), .sub = stylize, .nsub = 2}};
		ui_menubar_open(w, m, 8, menu_chosen);
		break;
	}
	case 6: {
		UiMenuItem m[] = {{.label = _("Zoom In\tCtrl+Plus"), .id = AM_ZOOM_IN}, {.label = _("Zoom Out\tCtrl+Minus"), .id = AM_ZOOM_OUT},
		                  {.label = _("Fit on Screen\tCtrl+0"), .id = AM_FIT}, {.label = _("Actual Pixels\tCtrl+1"), .id = AM_ACTUAL},
		                  {.separator = 1}, {.label = _("Advanced Mode\tCtrl+Shift+A"), .id = AM_LEAVE, .checked = 1}};
		ui_menubar_open(w, m, 6, menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Paint"), .id = AM_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
	}
}

int adv_key(UiWindow *u, KeySym sym, unsigned state)
{
	(void)u;
	if (!on)
		return 0;
	int ctrl = state & ControlMask, shift = state & ShiftMask, alt = state & Mod1Mask;
	int typing = uw->focus && uw->focus->type == UI_EDIT, numbers = typing && (uw->focus == x_w || uw->focus == x_h || uw->focus == x_a);
	if (xform_active(cur) && (!typing || numbers) && !view_dragging() && (sym == XK_Return || sym == XK_KP_Enter || sym == XK_Escape)) {
		if (numbers && sym != XK_Escape)
			xform_typed(uw->focus);
		xform_done(sym != XK_Escape);
		return 1;
	}
	if (typing)   /* (in a box: its keys) */
		return 0;
	if (view_dragging())   /* (Undo, a crop or a new picture mid-stroke would pull the picture from under it) */
		return 1;
	int id = 0;
	if (ctrl) {
		switch (sym) {
		case XK_n: case XK_N: id = shift ? AM_LAYER0 + LC_NEW : AM_NEW; break;
		case XK_o: case XK_O: id = AM_OPEN; break;
		case XK_f: case XK_F: id = AM_LAST_FILTER; break;
		case XK_u: case XK_U: id = AM_PIXADJ0 + (shift ? PA_DESATURATE : PA_HUE_SAT); break;
		case XK_s: case XK_S: id = shift ? AM_SAVE_AS : AM_SAVE; break;
		case XK_w: case XK_W: id = AM_CLOSE; break;
		case XK_a: case XK_A: id = shift ? AM_LEAVE : AM_SEL_ALL; break;
		case XK_d: case XK_D: id = AM_SEL_NONE; break;
		case XK_i: case XK_I: id = shift ? AM_SEL_INV : AM_ADJ0 + ADJ_INVERT; break;
		case XK_x: case XK_X: id = AM_CUT; break;
		case XK_c: case XK_C: id = shift ? AM_COPY_MERGED : AM_COPY; break;
		case XK_Insert: id = AM_COPY; break;
		case XK_v: case XK_V: id = AM_PASTE; break;
		case XK_z: case XK_Z: id = shift ? AM_REDO : alt ? AM_STEP_BACK : AM_UNDO; break;
		case XK_y: case XK_Y: id = AM_REDO; break;
		case XK_j: case XK_J: id = AM_LAYER0 + LC_DUP; break;
		case XK_e: case XK_E: id = shift ? AM_LAYER0 + LC_MERGE_VIS : AM_LAYER0 + LC_MERGE; break;
		case XK_g: case XK_G: id = alt ? AM_LAYER0 + LC_CLIP : 0; break;
		case XK_l: case XK_L: id = AM_ADJ0 + ADJ_LEVELS; break;
		case XK_m: case XK_M: id = AM_ADJ0 + ADJ_CURVES; break;
		case XK_bracketright: id = AM_LAYER0 + LC_UP; break;
		case XK_bracketleft: id = AM_LAYER0 + LC_DOWN; break;
		case XK_plus: case XK_equal: case XK_KP_Add: id = AM_ZOOM_IN; break;
		case XK_minus: case XK_KP_Subtract: id = AM_ZOOM_OUT; break;
		case XK_0: id = AM_FIT; break;
		case XK_1: id = AM_ACTUAL; break;
		case XK_BackSpace: id = AM_FILL_BG; break;
		case XK_t: case XK_T: id = AM_XFORM; break;
		}
	} else if (alt && sym == XK_BackSpace)
		id = AM_FILL_FG;
	else if (shift && (sym == XK_Insert || sym == XK_Delete))
		id = sym == XK_Insert ? AM_PASTE : AM_CUT;
	else if (sym == XK_Delete)
		id = AM_CLEAR;
	else if (!alt && (sym == XK_Left || sym == XK_Right || sym == XK_Up || sym == XK_Down) && uw->focus == view && cur) {
		int n = shift ? 10 : 1, dx = sym == XK_Left ? -n : sym == XK_Right ? n : 0, dy = sym == XK_Up ? -n : sym == XK_Down ? n : 0;
		if (xform_active(cur))
			xform_nudge(dx, dy);
		else if (AT.tool == AT_MOVE)
			view_nudge(dx, dy);
		else
			return 0;
		xform_sync();
		adv_changed();
		return 1;
	} else if (!alt) {
		int t = -1;
		switch (sym) {
		case XK_v: t = AT_MOVE; break;
		case XK_m: case XK_M: t = group_key(0, AT_MARQUEE, AT_ELLIPSE, shift); break;
		case XK_l: t = AT_LASSO; break;
		case XK_w: t = AT_WAND; break;
		case XK_c: t = AT_CROP; break;
		case XK_i: t = AT_PICK; break;
		case XK_b: case XK_B: t = group_key(1, AT_BRUSH, AT_PENCIL, shift); break;
		case XK_e: t = AT_ERASER; break;
		case XK_g: case XK_G: t = group_key(2, AT_GRADIENT, AT_BUCKET, shift); break;
		case XK_h: t = AT_HAND; break;
		case XK_z: t = AT_ZOOM; break;
		case XK_x: { uint32_t s = AT.fg; AT.fg = AT.bg, AT.bg = s; colors_sync(); ui_redraw(uw); return 1; }
		case XK_d: AT.fg = 0, AT.bg = 0xffffff; colors_sync(); ui_redraw(uw); return 1;
		case XK_bracketleft: case XK_bracketright:   /* (the brush smaller, bigger) */
			AT.size += sym == XK_bracketright ? (AT.size < 10 ? 1 : AT.size / 10 + 1) : -(AT.size <= 10 ? 1 : AT.size / 10 + 1);
			AT.size = AT.size < 1 ? 1 : AT.size > 500 ? 500 : AT.size;
			o_size->value = AT.size;
			ui_redraw(uw);
			return 1;
		}
		if (t >= 0) {
			choose_tool(t);
			return 1;
		}
	}
	if (!id)
		return 0;
	adv_command(id);
	return 1;
}

/* ---------- layout ---------- */

static void layout(void)
{
	int W = uw->w, H = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	opt->x = 0, opt->y = MENU_H, opt->w = W, opt->h = OPT_H;
	int top = MENU_H + OPT_H, bottom = H - STATUS_H;
	tools->x = 0, tools->y = top, tools->w = TOOLS_W, tools->h = bottom - top;
	int px = W - PANEL_W;
	tabs->x = TOOLS_W, tabs->y = top, tabs->w = px - TOOLS_W, tabs->h = TABS_H;
	view_layout(TOOLS_W, top + TABS_H, px - TOOLS_W, bottom - top - TABS_H);
	panels->x = px, panels->y = top, panels->w = PANEL_W, panels->h = bottom - top;
	/* (the panels' heights: Color and Adjustments as they need, History a fifth, Layers the rest) */
	py_color = top + 3;
	py_adj = py_color + 140;
	py_layers = py_adj + 96;
	int hist_h = (bottom - py_layers) / 4 < 100 ? 100 : (bottom - py_layers) / 4;
	py_hist = bottom - hist_h;
	int ix = px + 10, iw = PANEL_W - 20;
	colorbox->x = ix, colorbox->y = py_color + 28, colorbox->w = iw, colorbox->h = 104;
	c_r->x = ix + 56, c_r->y = py_color + 26, c_r->w = iw - 90;
	c_g->x = ix + 56, c_g->y = py_color + 52, c_g->w = iw - 90;
	c_b->x = ix + 56, c_b->y = py_color + 78, c_b->w = iw - 90;
	adjbox->x = ix, adjbox->y = py_adj + 28, adjbox->w = iw, adjbox->h = 62;
	l_blend->x = ix, l_blend->y = py_layers + 28, l_blend->w = 110;
	l_opacity->x = ix + iw - 46, l_opacity->y = py_layers + 28;
	l_fill->x = ix + iw - 46, l_fill->y = py_layers + 54;
	l_lock->x = ix, l_lock->y = py_layers + 80, l_lock->w = iw;   /* (a row of its own: its label is long in some languages) */
	layerlist->x = ix, layerlist->y = py_layers + 104, layerlist->w = iw, layerlist->h = py_hist - 3 - 30 - (py_layers + 104);
	if (layerlist->h < LROW)   /* (a small window: one row at least) */
		layerlist->h = LROW;
	layerbtns->x = ix, layerbtns->y = py_hist - 3 - 28, layerbtns->w = iw, layerbtns->h = 24;
	hist->x = ix, hist->y = py_hist + 28, hist->w = iw, hist->h = bottom - 6 - (py_hist + 28);
	status->x = 0, status->y = bottom, status->w = W, status->h = STATUS_H;
	opt_layout();
}

static void resized(UiWindow *u)
{
	(void)u;
	if (on)
		layout();
}

/* ---------- making it, turning it on and off ---------- */

static void view_changed(void)
{
	if (cur && cur->active >= comp_count(cur->ci))
		cur->active = comp_count(cur->ci) - 1;
	ui_damage(status);
	ui_damage(tools);
	xform_sync();
	static int last_hist = -1, last_at = -1;
	static double last_zoom;   /* (the title and the tab say it) */
	static Doc *last_doc;
	if (cur && (cur->nhist != last_hist || cur->at != last_at || cur->zoom != last_zoom || cur != last_doc)) {
		last_hist = cur->nhist, last_at = cur->at, last_zoom = cur->zoom, last_doc = cur;
		adv_changed();
	}
}

static Widget *trackbar(int min, int max, int value, int w)
{
	Widget *t = add(ui_add(uw, UI_TRACKBAR, 0, 0, w, 20, ""));
	t->min = min, t->max = max, t->value = value, t->step = 1;
	t->on_change = opt_changed;
	return t;
}

static void make(void)
{
	hist_interrupt = step_interrupted;
	menubar = add(ui_add(uw, UI_MENUBAR, 0, 0, 0, 0, ""));
	const char *const menus[] = {_("File"), _("Edit"), _("Image"), _("Layer"), _("Select"), _("Filter"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 8);
	menubar->on_change = menubar_clicked;
	opt = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, OPT_H, ""));
	opt->draw = draw_opt, opt->event = opt_event;
	o_size = opt_w[nopt++] = trackbar(1, 500, AT.size, 90);
	o_hard = opt_w[nopt++] = trackbar(0, 100, AT.hardness, 70);
	o_opacity = opt_w[nopt++] = trackbar(1, 100, AT.opacity, 70);
	o_flow = opt_w[nopt++] = trackbar(1, 100, AT.flow, 70);
	o_tol = opt_w[nopt++] = trackbar(0, 255, AT.tolerance, 90);
	o_contig = opt_w[nopt++] = add(ui_add(uw, UI_CHECK, 0, 0, 90, 20, _("Contiguous")));
	o_contig->value = AT.contiguous, o_contig->on_change = opt_changed;
	o_all = opt_w[nopt++] = add(ui_add(uw, UI_CHECK, 0, 0, 140, 20, _("Sample All Layers")));
	o_all->on_change = opt_changed;
	o_linear = opt_w[nopt++] = add(ui_add(uw, UI_RADIO, 0, 0, 70, 20, _("Linear")));
	o_radial = opt_w[nopt++] = add(ui_add(uw, UI_RADIO, 0, 0, 70, 20, _("Radial")));
	o_linear->group = o_radial->group = 7, o_linear->value = 1;
	o_linear->on_change = o_radial->on_change = opt_changed;
	o_auto = opt_w[nopt++] = add(ui_add(uw, UI_CHECK, 0, 0, 160, 20, _("Auto-Select Layer")));
	o_auto->on_change = opt_changed;
	Widget **num[] = {&x_w, &x_h, &x_a};
	for (int i = 0; i < 3; i++) {
		Widget *e = *num[i] = opt_w[nopt++] = add(ui_add(uw, UI_EDIT, 0, 0, 62, 21, ""));
		e->on_activate = e->on_blur = xform_typed;
	}
	const char *ok = _("OK"), *no = _("Cancel");
	int bw = ui_text_w(ok, 0) > ui_text_w(no, 0) ? ui_text_w(ok, 0) : ui_text_w(no, 0);
	bw = bw + 16 < 70 ? 70 : bw + 16;
	x_ok = opt_w[nopt++] = add(ui_add(uw, UI_BUTTON, 0, 0, bw, 23, ok));
	x_no = opt_w[nopt++] = add(ui_add(uw, UI_BUTTON, 0, 0, bw, 23, no));
	x_ok->on_change = x_no->on_change = xform_button;
	tools = add(ui_add(uw, UI_CUSTOM, 0, 0, TOOLS_W, 10, ""));
	tools->draw = draw_tools, tools->event = tools_event;
	tabs = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, TABS_H, ""));
	tabs->draw = draw_tabs, tabs->event = tabs_event;
	view = add(view_new(uw));
	view_on_change(view_changed);
	panels = add(ui_add(uw, UI_CUSTOM, 0, 0, PANEL_W, 10, ""));
	panels->draw = draw_panels;
	colorbox = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, ""));
	colorbox->draw = draw_colorbox, colorbox->event = colorbox_event;
	c_r = add(ui_add(uw, UI_TRACKBAR, 0, 0, 120, 22, "")), c_g = add(ui_add(uw, UI_TRACKBAR, 0, 0, 120, 22, "")),
	c_b = add(ui_add(uw, UI_TRACKBAR, 0, 0, 120, 22, ""));
	Widget *tr[3] = {c_r, c_g, c_b};
	for (int i = 0; i < 3; i++)
		tr[i]->min = 0, tr[i]->max = 255, tr[i]->step = 1, tr[i]->on_change = rgb_changed;
	adjbox = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, ""));
	adjbox->draw = draw_adjbox, adjbox->event = adjbox_event;
	l_blend = add(ui_add(uw, UI_COMBO, 0, 0, 110, 21, ""));
	const char *bn[CB_COUNT];
	for (int i = 0; i < CB_COUNT; i++)
		bn[i] = _(comp_blend_name((CompBlend)i));
	ui_set_items(l_blend, bn, CB_COUNT);
	l_blend->on_change = blend_chosen;
	l_opacity = add(ui_add(uw, UI_EDIT, 0, 0, 46, 21, "100%"));
	l_opacity->on_activate = percent_typed, l_opacity->on_blur = percent_typed;
	l_fill = add(ui_add(uw, UI_EDIT, 0, 0, 46, 21, "100%"));
	l_fill->on_activate = percent_typed, l_fill->on_blur = percent_typed;
	l_lock = add(ui_add(uw, UI_CHECK, 0, 0, 130, 20, _("Lock transparency")));
	l_lock->on_change = lock_toggled;
	layerlist = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, ""));
	layerlist->draw = draw_layerlist, layerlist->event = layerlist_event;
	layerbtns = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, 24, ""));
	layerbtns->draw = draw_layerbtns, layerbtns->event = layerbtns_event;
	hist = add(ui_add(uw, UI_LIST, 0, 0, 10, 10, ""));
	hist->view = UI_VIEW_PLAIN;
	hist->on_change = hist_clicked;
	status = add(ui_add(uw, UI_CUSTOM, 0, 0, 10, STATUS_H, ""));
	status->draw = draw_status;
	colors_sync();
}

static void (*classic_resize)(UiWindow *);

void adv_enter(UiWindow *u, const char *path)
{
	uw = u;
	if (!menubar)
		make();
	/* (classic Paint's widgets out of sight, these in) */
	for (Widget *w = uw->first; w; w = w->next) {
		int mine = 0;
		for (int i = 0; i < nall; i++)
			mine |= all_w[i] == w;
		if (!mine)
			w->hidden = 1;
	}
	for (int i = 0; i < nall; i++)
		all_w[i]->hidden = 0;
	on = 1;
	ui_own_alt(uw, 1);   /* (Alt+click zooms out, picks the background, takes from the selection) */
	if (!classic_resize)
		classic_resize = uw->on_resize;
	uw->on_resize = resized;
	if (!docs && !no_wrap) {   /* (classic Paint's picture: the first document, its one layer) */
		CompImage *ci = comp_new(P.img.w, P.img.h);
		CompLayer *l = ci ? comp_insert(ci, 0, CL_PIXELS, _("Background")) : NULL;
		if (l) {
			comp_put(ci, l, P.img.px, P.img.w, P.img.h, P.img.w, 0, 0);
			const char *s = path && *path ? strrchr(path, '/') : NULL;
			docs = doc_wrap(ci, s ? s + 1 : path && *path ? path : _("Untitled-1"), path);
			if (!docs)
				comp_free(ci);
		} else if (ci)
			comp_free(ci);
	}
	layout();
	uw->focus = view;
	show_doc(cur ? cur : docs);
	view_fit();
	opt_layout();
	ui_redraw(uw);
}

void adv_leave(void)
{
	if (!on)
		return;
	xform_settle(1);
	dialog_settle(0);   /* (a filter being tried mustn't go to classic Paint) */
	/* (the document shown goes back to classic Paint, flattened on white) */
	if (cur) {
		int W = comp_width(cur->ci), H = comp_height(cur->ci);
		Image im = {0};
		if (!img_alloc(&im, W, H)) {
			comp_flatten(cur->ci, 0, 0, W, H, im.px, W, 0xffffff);
			canvas_load(&im);
			snprintf(P.path, sizeof P.path, "%s", *cur->path && !doc_layered_file(cur->path) ? cur->path : "");
			P.modified = cur->modified;
		}
	}
	on = 0;
	ui_own_alt(uw, 0);
	if (dlg)
		ui_close(dlg);
	for (int i = 0; i < nall; i++)
		all_w[i]->hidden = 1;
	uw->on_resize = classic_resize;
	paint_classic_shown();
}

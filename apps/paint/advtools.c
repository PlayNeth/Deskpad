/* Paint's advanced mode: the tools down the left (and the two colours under them) and the options bar over them: the
 * chosen tool's settings, or Free Transform's numbers while there's one. */
#define _GNU_SOURCE
#include "advwin.h"
#include "i18n.h"
#include "toolband.h"

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Widget *adv_tools;
static Widget *opt;
static Widget *x_w, *x_h, *x_a, *x_ok, *x_no;   /* (Free Transform's numbers) */
static Widget *o_size, *o_hard, *o_opacity, *o_flow, *o_tol, *o_contig, *o_all, *o_linear, *o_radial, *o_auto;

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
	int y = adv_tools->y + 6;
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

void choose_tool(int t)
{
	xform_settle(1);
	AT.tool = t;
	opt_layout();
	view_tool_changed();
	ui_redraw(adv_win);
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
			ui_damage(adv_status);
		}
		return 1;
	}
	if (e->type == LeaveNotify && tool_hover >= 0) {
		tool_hover = -1;
		ui_damage(adv_status);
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
		ui_redraw(adv_win);
	}
	return 1;
}

const char *tool_hovered(void) { return tool_hover >= 0 ? _(tool_names[tool_hover]) : NULL; }

/* ---------- the options bar ---------- */

static Widget *opt_w[16];
static int nopt;

static int is_brush(int t) { return t == AT_BRUSH || t == AT_PENCIL || t == AT_ERASER; }
static int is_sel(int t) { return t == AT_MARQUEE || t == AT_ELLIPSE || t == AT_LASSO || t == AT_WAND; }

void opt_layout(void)
{
	for (int i = 0; i < nopt; i++)
		opt_w[i]->hidden = 1;
	if (!adv_on())
		return;
	int t = xform_active(adv_doc) ? AT_COUNT : AT.tool, x = opt->x + 34 + (is_sel(t) ? 4 * 24 + 12 : 0), y = opt->y + 6;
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
	if (xform_active(adv_doc)) {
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
	if (e->type == ButtonPress && e->xbutton.button == Button1 && is_sel(AT.tool) && !xform_active(adv_doc)) {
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

/* the brush's size changed by a key: its slider follows */
void opt_size_sync(void) { o_size->value = AT.size; }

/* Free Transform's numbers, as it is now; and as they're typed */
void xform_sync(void)
{
	Widget *box[3] = {x_w, x_h, x_a};
	double v[3];
	if (!xform_active(adv_doc))
		return;
	xform_numbers(&v[0], &v[1], &v[2]);
	for (int i = 0; i < 3; i++) {
		char t[48];
		i18n_number(t, sizeof t, i < 2 ? v[i] * 100 : fabs(v[i]) < 0.005 ? 0 : v[i], 2);
		snprintf(t + strlen(t), sizeof t - strlen(t), "%s", i < 2 ? "%" : "\xc2\xb0");
		if (adv_win->focus != box[i] && strcmp(t, box[i]->text))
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

void xform_typed(Widget *w)
{
	double v[3], n = typed_number(w->text);
	if (!xform_active(adv_doc))
		return;
	xform_numbers(&v[0], &v[1], &v[2]);
	int i = w == x_w ? 0 : w == x_h ? 1 : 2;
	double was = i < 2 ? v[i] * 100 : v[i];
	if (isfinite(n) && fabs(n - was) > 0.005 + 1e-9) {   /* (not only what's shown, rounded) */
		v[i] = i < 2 ? n / 100 : n;
		xform_set_numbers(v[0], v[1], v[2]);
	}
	if (adv_win->focus != w)
		xform_sync();
}

void xform_done(int commit)
{
	xform_end(commit);
	adv_win->focus = adv_view;
	opt_layout();
	adv_changed();
	ui_redraw(adv_win);
}

static void xform_button(Widget *w) { xform_done(w == x_ok); }

void xform_settle(int commit)   /* (whichever document's it is: ended, and its numbers off the options bar) */
{
	if (!xform_active(NULL))
		return;
	xform_end(commit);
	opt_layout();
}

int xform_number_focused(void) { return adv_win->focus == x_w || adv_win->focus == x_h || adv_win->focus == x_a; }

/* ---------- making them ---------- */

static Widget *trackbar(int min, int max, int value, int w)
{
	Widget *t = adv_add(ui_add(adv_win, UI_TRACKBAR, 0, 0, w, 20, ""));
	t->min = min, t->max = max, t->value = value, t->step = 1;
	t->on_change = opt_changed;
	return t;
}

void tools_make(void)
{
	opt = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, OPT_H, ""));
	opt->draw = draw_opt, opt->event = opt_event;
	o_size = opt_w[nopt++] = trackbar(1, 500, AT.size, 90);
	o_hard = opt_w[nopt++] = trackbar(0, 100, AT.hardness, 70);
	o_opacity = opt_w[nopt++] = trackbar(1, 100, AT.opacity, 70);
	o_flow = opt_w[nopt++] = trackbar(1, 100, AT.flow, 70);
	o_tol = opt_w[nopt++] = trackbar(0, 255, AT.tolerance, 90);
	o_contig = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_CHECK, 0, 0, 90, 20, _("Contiguous")));
	o_contig->value = AT.contiguous, o_contig->on_change = opt_changed;
	o_all = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_CHECK, 0, 0, 140, 20, _("Sample All Layers")));
	o_all->on_change = opt_changed;
	o_linear = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_RADIO, 0, 0, 70, 20, _("Linear")));
	o_radial = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_RADIO, 0, 0, 70, 20, _("Radial")));
	o_linear->group = o_radial->group = 7, o_linear->value = 1;
	o_linear->on_change = o_radial->on_change = opt_changed;
	o_auto = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_CHECK, 0, 0, 160, 20, _("Auto-Select Layer")));
	o_auto->on_change = opt_changed;
	Widget **num[] = {&x_w, &x_h, &x_a};
	for (int i = 0; i < 3; i++) {
		Widget *e = *num[i] = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_EDIT, 0, 0, 62, 21, ""));
		e->on_activate = e->on_blur = xform_typed;
	}
	const char *ok = _("OK"), *no = _("Cancel");
	int bw = ui_text_w(ok, 0) > ui_text_w(no, 0) ? ui_text_w(ok, 0) : ui_text_w(no, 0);
	bw = bw + 16 < 70 ? 70 : bw + 16;
	x_ok = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_BUTTON, 0, 0, bw, 23, ok));
	x_no = opt_w[nopt++] = adv_add(ui_add(adv_win, UI_BUTTON, 0, 0, bw, 23, no));
	x_ok->on_change = x_no->on_change = xform_button;
	adv_tools = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, TOOLS_W, 10, ""));
	adv_tools->draw = draw_tools, adv_tools->event = tools_event;
}

void tools_place(int W, int top, int bottom)
{
	opt->x = 0, opt->y = MENU_H, opt->w = W, opt->h = OPT_H;
	adv_tools->x = 0, adv_tools->y = top, adv_tools->w = TOOLS_W, adv_tools->h = bottom - top;
}

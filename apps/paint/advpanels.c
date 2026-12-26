/* Paint's advanced mode: the panels down the right: Color (and its spectrum), Adjustments (a new adjustment layer at a
 * click), Layers, with the commands that act on the layers (its buttons' and the Layer menu's), and History. */
#define _GNU_SOURCE
#include "advwin.h"
#include "i18n.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define LROW 34          /* (a row of the Layers panel) */

Widget *adv_panels, *adv_layerlist;
static Widget *colorbox, *adjbox, *layerbtns;
static Widget *c_r, *c_g, *c_b, *l_blend, *l_opacity, *l_fill, *l_lock, *hist;
static int py_color, py_adj, py_layers, py_hist;   /* (each panel's top) */
static int layer_top;   /* (the first layer row shown) */

/* ---------- the panels ---------- */

static void panel_head(Surface *s, int y, const char *const *names, int n)
{
	int x = adv_panels->x + 6;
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
	line(s->pm, adv_panels->x + 4, y + 19, adv_panels->x + adv_panels->w - 5, y + 19, C_HILIGHT);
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

void colors_sync(void)
{
	c_r->value = (int)(AT.fg >> 16 & 255), c_g->value = (int)(AT.fg >> 8 & 255), c_b->value = (int)(AT.fg & 255);
	ui_damage(colorbox);
	ui_damage(adv_tools);
}

void adv_colors_changed(void)
{
	colors_sync();
	ui_damage(adv_panels);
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
			ui_redraw(adv_win);
		} else if (e->type == ButtonPress && x >= w->x + 20 && y >= w->y + 20) {   /* (the background swatch: swapped) */
			uint32_t t = AT.fg;
			AT.fg = AT.bg, AT.bg = t;
			colors_sync();
			ui_redraw(adv_win);
		}
	}
	return 1;
}

static void rgb_changed(Widget *w)
{
	(void)w;
	AT.fg = (uint32_t)c_r->value << 16 | (uint32_t)c_g->value << 8 | (uint32_t)c_b->value;
	ui_damage(colorbox);
	ui_damage(adv_tools);
	ui_damage(adv_panels);
}

/* ---------- the Adjustments panel: a new adjustment layer each ---------- */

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

static int adjbox_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1 || !adv_doc)
		return 1;
	int col = (e->xbutton.x - w->x - 6) / 34, row = (e->xbutton.y - w->y - 18) / 26;
	if (col >= 0 && col < 5 && row >= 0 && e->xbutton.y >= w->y + 18 && row * 5 + col < NADJ)
		adjust_dialog(row * 5 + col);
	return 1;
}

/* ---------- the Layers panel ---------- */

static void layer_thumb(Surface *s, CompLayer *l, int x, int y, int w, int h)
{
	fill(s->pm, x, y, w, h, (RGB){255, 255, 255});
	if (l->kind == CL_ADJUST) {
		adj_glyph(s->pm, l->user ? (int)(intptr_t)l->user - 1 : ADJ_LEVELS, x + (w - 16) / 2, y + (h - 16) / 2);
	} else {   /* (a sample of its pixels over a checkerboard: no more than a few hundred lookups) */
		int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci);
		double sc = fmax((double)W / w, (double)H / h);
		int tw = (int)(W / sc), th = (int)(H / sc), ox = x + (w - tw) / 2, oy = y + (h - th) / 2;
		for (int yy = 0; yy < th; yy += 2)
			for (int xx = 0; xx < tw; xx += 2) {
				/* (a 6 by 6 grid averaged over the cell, so a thin line drawn on a big picture still shows) */
				unsigned r = 0, g = 0, b = 0, a = 0;
				for (int j = 0; j < 6; j++)
					for (int i = 0; i < 6; i++) {
						uint32_t p = comp_get(adv_doc->ci, l, (int)((xx + i / 3.0) * sc), (int)((yy + j / 3.0) * sc));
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
	if (!adv_doc)
		return;
	BFont *f = ui_font(0);
	int n = comp_count(adv_doc->ci), vis = (w->h - 4) / LROW;
	if (layer_top > n - vis)
		layer_top = n - vis;
	if (layer_top < 0)
		layer_top = 0;
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	for (int r = 0; r < vis + 1; r++) {
		int i = n - 1 - (layer_top + r);   /* (the top layer first) */
		if (i < 0)
			break;
		CompLayer *l = comp_layer(adv_doc->ci, i);
		int y = w->y + 2 + r * LROW, sel = i == adv_doc->active;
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
		if (l->mask && l->mask_on) {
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

static Time ll_last;
static int ll_last_i = -1;

static int layerlist_event(Widget *w, XEvent *e)
{
	if (!adv_doc || e->type != ButtonPress)
		return 1;
	if (e->xbutton.button == Button4 || e->xbutton.button == Button5) {
		layer_top += e->xbutton.button == Button4 ? -1 : 1;
		ui_damage(w);
		return 1;
	}
	int n = comp_count(adv_doc->ci), r = (e->xbutton.y - w->y - 2) / LROW, i = n - 1 - (layer_top + r);
	if (i < 0 || i >= n || e->xbutton.button != Button1)
		return 1;
	CompLayer *l = comp_layer(adv_doc->ci, i);
	if (e->xbutton.x < w->x + 24) {   /* (the eye: shown or hidden, a step of its own) */
		hist_begin(adv_doc, l->visible ? _("Hide Layer") : _("Show Layer"));
		hist_layers(adv_doc);
		l->visible = !l->visible;
		hist_end(adv_doc);
		view_damage(adv_doc, 0, 0, comp_width(adv_doc->ci), comp_height(adv_doc->ci));
	} else {
		if (i == ll_last_i && e->xbutton.time - ll_last < 450) {
			ll_last_i = -1;
			adv_doc->active = i;
			layer_props_dialog();
			return 1;
		}
		ll_last = e->xbutton.time, ll_last_i = i;
		adv_doc->active = i;
	}
	adv_changed();
	return 1;
}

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
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!l || w->value < 0 || (int)l->blend == w->value)
		return;
	hist_begin(adv_doc, _("Blending Change"));
	hist_layers(adv_doc);
	l->blend = (CompBlend)w->value;
	hist_end(adv_doc);
	view_damage(adv_doc, 0, 0, comp_width(adv_doc->ci), comp_height(adv_doc->ci));
	adv_changed();
}

static void percent_typed(Widget *w)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!l)
		return;
	int v = atoi(w->text);
	v = v < 0 ? 0 : v > 100 ? 100 : v;
	int *field = w == l_opacity ? &l->opacity : &l->fill, nv = (v * 255 + 50) / 100;
	if ((*field * 100 + 127) / 255 == v)   /* (what's shown already, rounded) */
		return;
	hist_begin(adv_doc, w == l_opacity ? _("Opacity Change") : _("Fill Opacity Change"));
	hist_layers(adv_doc);
	*field = nv;
	hist_end(adv_doc);
	view_damage(adv_doc, 0, 0, comp_width(adv_doc->ci), comp_height(adv_doc->ci));
	adv_changed();
}

static void lock_toggled(Widget *w)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!l)
		return;
	hist_begin(adv_doc, _("Lock Transparent Pixels"));
	hist_layers(adv_doc);
	l->lock_alpha = w->value;
	hist_end(adv_doc);
	adv_changed();
}

void layers_sync(void)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	l_blend->disabled = l_opacity->disabled = l_fill->disabled = l_lock->disabled = !l;
	if (!l)
		return;
	l_blend->value = l->blend;
	char v[16];
	snprintf(v, sizeof v, "%d%%", (l->opacity * 100 + 127) / 255);
	if (adv_win->focus != l_opacity)
		ui_set_text(l_opacity, v);
	snprintf(v, sizeof v, "%d%%", (l->fill * 100 + 127) / 255);
	if (adv_win->focus != l_fill)
		ui_set_text(l_fill, v);
	l_lock->value = l->lock_alpha;
}

void hist_sync(void)
{
	if (!adv_doc)
		return;
	const char *items[ADV_MAX_HIST + 1];
	char open_name[300];
	const char *base = adv_doc->name;
	snprintf(open_name, sizeof open_name, "%s", base);
	items[0] = open_name;   /* (the first line: the picture as it was opened) */
	for (int i = 0; i < adv_doc->nhist; i++)
		items[i + 1] = adv_doc->hist[i].name;
	ui_set_items(hist, items, adv_doc->nhist + 1);
	hist->value = adv_doc->at;
	for (int i = 0; i <= adv_doc->nhist; i++)
		ui_list_dim(hist, i, i > adv_doc->at);   /* (the steps undone, greyed, as Photoshop shows them) */
	ui_list_show(hist, adv_doc->at);
}

static void hist_clicked(Widget *w)
{
	if (!adv_doc || w->value < 0)
		return;
	hist_goto(adv_doc, w->value);
	view_damage(adv_doc, 0, 0, comp_width(adv_doc->ci), comp_height(adv_doc->ci));
	adv_changed();
}

/* ---------- the layers' commands ---------- */

/* a mask's painted tiles given to the step being made, the mask left with none */
static void mask_empty(CompLayer *l)
{
	if (!l->mask)
		return;
	int ntx = comp_tiles_x(adv_doc->ci), n = ntx * comp_tiles_y(adv_doc->ci);
	for (int t = 0; t < n; t++)
		if (l->mask[t]) {
			hist_mask_tile(adv_doc, l, t % ntx, t / ntx);
			free(l->mask[t]);
			l->mask[t] = NULL;
		}
	comp_damage_all(adv_doc->ci);
}

int can_merge_down(void)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	return l && adv_doc->active > 0 && l->visible && comp_layer(adv_doc->ci, adv_doc->active - 1)->visible;
}

void layer_cmd(int id)
{
	if (!adv_doc)
		return;
	CompImage *ci = adv_doc->ci;
	CompLayer *l = comp_layer(ci, adv_doc->active);
	int n = comp_count(ci);
	switch (id) {
	case LC_NEW: {
		char name[64];
		int k = n + 1;
		snprintf(name, sizeof name, _("Layer %d"), k);
		hist_begin(adv_doc, _("New Layer"));
		hist_layers(adv_doc);
		if (comp_insert(ci, adv_doc->active + 1, CL_PIXELS, name))
			adv_doc->active++;
		hist_end(adv_doc);
		break;
	}
	case LC_DUP:
		if (!l)
			return;
		hist_begin(adv_doc, _("Duplicate Layer"));
		hist_layers(adv_doc);
		{
			CompLayer *c = comp_layer_dup(ci, l);
			if (c) {
				char name[160];
				snprintf(name, sizeof name, _("%s copy"), l->name);
				snprintf(c->name, sizeof c->name, "%.127s", name);
				comp_attach(ci, adv_doc->active + 1, c);
				adv_doc->active++;
			}
		}
		hist_end(adv_doc);
		break;
	case LC_DELETE:
		if (!l || n <= 1)
			return;
		hist_begin(adv_doc, _("Delete Layer"));
		hist_layers(adv_doc);
		comp_detach(ci, adv_doc->active);   /* (kept by the step: an undo brings it back) */
		if (adv_doc->active >= comp_count(ci))
			adv_doc->active = comp_count(ci) - 1;
		hist_end(adv_doc);
		break;
	case LC_MASK:
		if (!l || (l->mask && l->mask_on))
			return;
		hist_begin(adv_doc, _("Add Layer Mask"));
		hist_layers(adv_doc);
		mask_empty(l);   /* (one turned off before: started afresh) */
		if (comp_mask_add(ci, l, 0) < 0) {
			hist_end(adv_doc);
			break;
		}
		if (adv_doc->sel) {   /* (with a selection: the mask shows what's selected, as Photoshop does) */
			l->mask_default = 0;
			int W = comp_width(ci), H = comp_height(ci);
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++) {
					uint8_t v = adv_doc->sel[(size_t)y * (size_t)W + (size_t)x];
					if (v) {
						hist_mask_tile(adv_doc, l, x / COMP_TILE, y / COMP_TILE);   /* (once a tile: the history keeps its first) */
						uint8_t *mt = comp_mask_tile(ci, l, x / COMP_TILE, y / COMP_TILE, 1);
						if (mt)
							mt[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = v;
					}
				}
		}
		hist_end(adv_doc);
		break;
	case LC_MASK_DELETE:
		if (!l || !l->mask || !l->mask_on)
			return;
		hist_begin(adv_doc, _("Delete Layer Mask"));
		hist_layers(adv_doc);
		mask_empty(l);   /* (its tiles to the history: an undo brings them back) */
		l->mask_on = 0, l->mask_default = 255;
		hist_end(adv_doc);
		break;
	case LC_CLIP:
		if (!l || adv_doc->active == 0)
			return;
		hist_begin(adv_doc, l->clip ? _("Release Clipping Mask") : _("Create Clipping Mask"));
		hist_layers(adv_doc);
		l->clip = !l->clip;
		hist_end(adv_doc);
		break;
	case LC_UP: case LC_DOWN: {
		int to = adv_doc->active + (id == LC_UP ? 1 : -1);
		if (!l || to < 0 || to >= n)
			return;
		hist_begin(adv_doc, id == LC_UP ? _("Bring Forward") : _("Send Backward"));
		hist_layers(adv_doc);
		comp_move(ci, adv_doc->active, to);
		adv_doc->active = to;
		hist_end(adv_doc);
		break;
	}
	case LC_MERGE: case LC_MERGE_VIS: case LC_FLATTEN: {
		/* (the layers concerned composited into one: below and this; the visible ones; all, on white) */
		int W = comp_width(ci), H = comp_height(ci);
		if (id == LC_MERGE && !can_merge_down())   /* (a hidden one's pixels would be lost) */
			return;
		CompImage *tmp = comp_new(W, H);
		if (!tmp)
			return;
		int lo = id == LC_MERGE ? adv_doc->active - 1 : 0, hi = id == LC_MERGE ? adv_doc->active : n - 1;
		for (int i = lo; i <= hi; i++) {
			CompLayer *s = comp_layer(ci, i);
			if (id != LC_MERGE && !s->visible)
				continue;
			CompLayer *c = comp_layer_dup(ci, s);
			if (!c) {   /* (none of them merged, rather than one left out) */
				comp_free(tmp);
				return;
			}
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
		hist_begin(adv_doc, id == LC_MERGE ? _("Merge Down") : id == LC_FLATTEN ? _("Flatten Image") : _("Merge Visible"));
		hist_layers(adv_doc);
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
		adv_doc->active = at;
		hist_end(adv_doc);
		break;
	}
	case LC_PROPS: layer_props_dialog(); return;
	}
	adv_damage_all();
	adv_changed();
}

/* ---------- making them ---------- */

void panels_make(void)
{
	adv_panels = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, PANEL_W, 10, ""));
	adv_panels->draw = draw_panels;
	colorbox = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, 10, ""));
	colorbox->draw = draw_colorbox, colorbox->event = colorbox_event;
	c_r = adv_add(ui_add(adv_win, UI_TRACKBAR, 0, 0, 120, 22, "")), c_g = adv_add(ui_add(adv_win, UI_TRACKBAR, 0, 0, 120, 22, "")),
	c_b = adv_add(ui_add(adv_win, UI_TRACKBAR, 0, 0, 120, 22, ""));
	Widget *tr[3] = {c_r, c_g, c_b};
	for (int i = 0; i < 3; i++)
		tr[i]->min = 0, tr[i]->max = 255, tr[i]->step = 1, tr[i]->on_change = rgb_changed;
	adjbox = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, 10, ""));
	adjbox->draw = draw_adjbox, adjbox->event = adjbox_event;
	l_blend = adv_add(ui_add(adv_win, UI_COMBO, 0, 0, 110, 21, ""));
	const char *bn[CB_COUNT];
	for (int i = 0; i < CB_COUNT; i++)
		bn[i] = _(comp_blend_name((CompBlend)i));
	ui_set_items(l_blend, bn, CB_COUNT);
	l_blend->on_change = blend_chosen;
	l_opacity = adv_add(ui_add(adv_win, UI_EDIT, 0, 0, 46, 21, "100%"));
	l_opacity->on_activate = percent_typed, l_opacity->on_blur = percent_typed;
	l_fill = adv_add(ui_add(adv_win, UI_EDIT, 0, 0, 46, 21, "100%"));
	l_fill->on_activate = percent_typed, l_fill->on_blur = percent_typed;
	l_lock = adv_add(ui_add(adv_win, UI_CHECK, 0, 0, 130, 20, _("Lock transparency")));
	l_lock->on_change = lock_toggled;
	adv_layerlist = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, 10, ""));
	adv_layerlist->draw = draw_layerlist, adv_layerlist->event = layerlist_event;
	layerbtns = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, 24, ""));
	layerbtns->draw = draw_layerbtns, layerbtns->event = layerbtns_event;
	hist = adv_add(ui_add(adv_win, UI_LIST, 0, 0, 10, 10, ""));
	hist->view = UI_VIEW_PLAIN;
	hist->on_change = hist_clicked;
}

void panels_place(int px, int top, int bottom)
{
	adv_panels->x = px, adv_panels->y = top, adv_panels->w = PANEL_W, adv_panels->h = bottom - top;
	/* (the panels' heights: Color and Adjustments as they need, History a fifth, Layers the rest) */
	py_color = top + 3;
	py_adj = py_color + 140;
	py_layers = py_adj + 104;
	int hist_h = (bottom - py_layers) / 4 < 100 ? 100 : (bottom - py_layers) / 4;
	py_hist = bottom - hist_h;
	int ix = px + 10, iw = PANEL_W - 20;
	colorbox->x = ix, colorbox->y = py_color + 28, colorbox->w = iw, colorbox->h = 104;
	c_r->x = ix + 56, c_r->y = py_color + 26, c_r->w = iw - 90;
	c_g->x = ix + 56, c_g->y = py_color + 52, c_g->w = iw - 90;
	c_b->x = ix + 56, c_b->y = py_color + 78, c_b->w = iw - 90;
	adjbox->x = ix, adjbox->y = py_adj + 28, adjbox->w = iw, adjbox->h = 70;
	l_blend->x = ix, l_blend->y = py_layers + 28, l_blend->w = 110;
	l_opacity->x = ix + iw - 46, l_opacity->y = py_layers + 28;
	l_fill->x = ix + iw - 46, l_fill->y = py_layers + 54;
	l_lock->x = ix, l_lock->y = py_layers + 80, l_lock->w = iw;   /* (a row of its own: its label is long in some languages) */
	adv_layerlist->x = ix, adv_layerlist->y = py_layers + 104, adv_layerlist->w = iw, adv_layerlist->h = py_hist - 3 - 30 - (py_layers + 104);
	if (adv_layerlist->h < LROW)   /* (a small window: one row at least) */
		adv_layerlist->h = LROW;
	layerbtns->x = ix, layerbtns->y = py_hist - 3 - 28, layerbtns->w = iw, layerbtns->h = 24;
	hist->x = ix, hist->y = py_hist + 28, hist->w = iw, hist->h = bottom - 6 - (py_hist + 28);
}

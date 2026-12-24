/* Paint's advanced mode: its dialogs: Layer Properties, the adjustment layers' settings, and the filters and the adjustments
 * that change the layer's pixels, tried on the picture as their settings change. They aren't modal: one's open at a time, and
 * it remembers the document it works on and the step it began there. */
#define _GNU_SOURCE
#include "advwin.h"
#include "i18n.h"

#include <X11/Xutil.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const adj_names[NADJ] = {N_("Brightness/Contrast"), N_("Levels"), N_("Curves"), N_("Exposure"),
                                     N_("Invert"), N_("Posterize"), N_("Threshold")};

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
	else if (dlg_layer && adv_doc && adv_doc->open)   /* (closed by its own button: as Cancel) */
		dlg_cancel(NULL);
	dlg_layer = NULL;
}

static void props_ok(Widget *w)
{
	(void)w;
	CompLayer *l = NULL;   /* (the layer it was opened for, if it's still there) */
	for (int i = 0; adv_doc && i < comp_count(adv_doc->ci); i++)
		if (comp_layer(adv_doc->ci, i) == dlg_props)
			l = dlg_props;
	if (l && strcmp(l->name, dlg_w[0]->text)) {
		hist_begin(adv_doc, _("Layer Properties"));
		hist_layers(adv_doc);
		snprintf(l->name, sizeof l->name, "%.127s", dlg_w[0]->text);
		hist_end(adv_doc);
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
	if (dlg_layer && adv_doc && adv_doc->open && adv_doc->open == dlg_step) {   /* (its step still open: nothing else has used it) */
		if (dlg_new) {   /* (a new adjustment layer, not wanted after all: gone, and its step with it) */
			for (int i = 0; i < comp_count(adv_doc->ci); i++)
				if (comp_layer(adv_doc->ci, i) == dlg_layer) {
					comp_remove(adv_doc->ci, i);
					break;
				}
			if (adv_doc->active >= comp_count(adv_doc->ci))
				adv_doc->active = comp_count(adv_doc->ci) - 1;
		} else
			memcpy(dlg_layer->lut, dlg_lut_was, sizeof dlg_lut_was);
		hist_drop(adv_doc);
		adv_damage_all();
	}
	dlg_layer = NULL;
	if (dlg)
		ui_close(dlg);
	adv_changed();
}

void layer_props_dialog(void)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!l)
		return;
	if (dlg)
		ui_close(dlg);
	dlg_doc = adv_doc, dlg_step = NULL, dlg_props = l;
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
	XSetTransientForHint(ui_display(), dlg->xwin, adv_win->xwin);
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
		adv_damage_all();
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
	adv_damage_all();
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
	if (adv_doc && adv_doc->open)
		hist_end(adv_doc);
	dlg_layer = NULL;
	ui_close(dlg);
	adv_changed();
}

void adjust_dialog(int kind)
{
	if (!adv_doc)
		return;
	if (dlg)
		ui_close(dlg);
	CompLayer *l = comp_layer(adv_doc->ci, adv_doc->active);
	dlg_new = !(l && l->kind == CL_ADJUST && (int)(intptr_t)l->user - 1 == kind);
	if (dlg_new) {
		hist_begin(adv_doc, _(adj_names[kind]));
		hist_layers(adv_doc);
		char name[128];
		snprintf(name, sizeof name, "%s 1", _(adj_names[kind]));
		l = comp_insert(adv_doc->ci, adv_doc->active + 1, CL_ADJUST, name);
		if (!l) {
			hist_end(adv_doc);
			return;
		}
		l->user = (void *)(intptr_t)(kind + 1);
		adv_doc->active++;
		if (adv_doc->sel) {   /* (with a selection: its mask is the selection) */
			comp_mask_add(adv_doc->ci, l, 1);
			int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci);
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++)
					if (adv_doc->sel[(size_t)y * (size_t)W + (size_t)x]) {
						uint8_t *mt = comp_mask_tile(adv_doc->ci, l, x / COMP_TILE, y / COMP_TILE, 1);
						if (mt)
							mt[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = adv_doc->sel[(size_t)y * (size_t)W + (size_t)x];
					}
		}
	} else {
		hist_begin(adv_doc, _(adj_names[kind]));
		hist_layers(adv_doc);
	}
	memcpy(dlg_lut_was, l->lut, sizeof dlg_lut_was);
	dlg_layer = l, dlg_kind = kind, dlg_doc = adv_doc, dlg_step = adv_doc->open;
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
	XSetTransientForHint(ui_display(), dlg->xwin, adv_win->xwin);
	ui_show(dlg);
}

/* ---------- filters ---------- */

const char *const filter_names[FX_COUNT] = {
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
	if (!adv_doc || !flt_layer || !flt_backup)
		return;
	for (int ty = 0; ty < comp_tiles_y(adv_doc->ci); ty++)
		for (int tx = 0; tx < comp_tiles_x(adv_doc->ci); tx++) {
			uint32_t *src = comp_tile(adv_doc->ci, flt_backup, tx, ty, 0), *dst = comp_tile(adv_doc->ci, flt_layer, tx, ty, src != NULL);
			if (src && dst)
				memcpy(dst, src, sizeof *dst * COMP_TILE * COMP_TILE);
			else if (dst)
				memset(dst, 0, sizeof *dst * COMP_TILE * COMP_TILE);
		}
	comp_trim(adv_doc->ci, flt_layer);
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
	if (!adv_doc || !flt_layer)
		return;
	if (flt_from_dialog)
		flt_read();
	flt_restore();
	if (flt_adj >= 0)
		fx_adjust(adv_doc->ci, flt_layer, &flt_a, adv_doc->sel);
	else
		fx_filter(adv_doc->ci, flt_layer, &flt_p, adv_doc->sel);
	adv_damage_all();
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
	comp_layer_free(adv_doc->ci, flt_backup);
	flt_backup = flt_layer = NULL;
	flt_from_dialog = 0, flt_adj = -1;
	hist_drop(adv_doc);
	adv_damage_all();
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
	comp_layer_free(adv_doc->ci, flt_backup);
	flt_backup = flt_layer = NULL;
	hist_end(adv_doc);
	if (dlg)
		ui_close(dlg);
	adv_changed();
}

/* the filter's step begun: every tile of the layer kept for Undo, and a copy to try the filter from */
static int filter_begin(const char *name)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!l || l->kind != CL_PIXELS)
		return -1;
	CompLayer *bk = comp_layer_dup(adv_doc->ci, l);
	if (!bk)
		return -1;
	hist_begin(adv_doc, name);
	for (int ty = 0; ty < comp_tiles_y(adv_doc->ci); ty++)
		for (int tx = 0; tx < comp_tiles_x(adv_doc->ci); tx++)
			hist_tile(adv_doc, l, tx, ty);
	flt_layer = l, flt_backup = bk, dlg_doc = adv_doc, dlg_step = adv_doc->open;
	return 0;
}

/* a filter with nothing to set, or the last one again: done at once */
static void filter_now(const FxParams *p)
{
	if (filter_begin(_(filter_names[p->kind])))
		return;
	flt_p = *p, flt_adj = -1;
	fx_filter(adv_doc->ci, flt_layer, &flt_p, adv_doc->sel);
	adv_damage_all();
	filter_ok(NULL);
}

void filter_dialog(FxFilter kind)
{
	if (!adv_doc)
		return;
	if (dlg)
		ui_close(dlg);
	int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci);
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
	XSetTransientForHint(ui_display(), dlg->xwin, adv_win->xwin);
	ui_show(dlg);
}

/* Filter > Last Filter: its name (NULL: there hasn't been one), and it again, with the settings it had */
const char *filter_last(void) { return flt_have_last ? _(filter_names[flt_last.kind]) : NULL; }

void filter_again(void)
{
	if (flt_have_last && !dlg) {
		flt_last.seed = (uint32_t)rand();
		filter_now(&flt_last);
	}
}

/* the adjustments that change the layer's pixels (Image > Adjustments, under the line): tried as a filter is */
const char *const pixadj_names[NPIXADJ] = {N_("Hue/Saturation"), N_("Black & White"), N_("Vibrance"), N_("Desaturate")};

void pixadj_dialog(int which)
{
	if (!adv_doc)
		return;
	if (dlg)
		ui_close(dlg);
	if (which == PA_DESATURATE) {   /* (at once: Hue/Saturation with no saturation) */
		if (filter_begin(_(pixadj_names[which])))
			return;
		flt_adj = FA_HUE_SAT;
		flt_a = (FxAdjust){.kind = FA_HUE_SAT, .hs = {0, -100, 0, 0}};
		fx_adjust(adv_doc->ci, flt_layer, &flt_a, adv_doc->sel);
		adv_damage_all();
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
	XSetTransientForHint(ui_display(), dlg->xwin, adv_win->xwin);
	ui_show(dlg);
}

/* the open dialog finished (OK) or given up (Cancel) on the document it works on, whichever is shown: for when
   that document goes away or another step is about to begin (the dialogs aren't modal) */
void dialog_settle(int commit)
{
	if (!dlg)
		return;
	Doc *was = adv_doc;
	if (dlg_doc)
		adv_doc = dlg_doc;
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
	adv_doc = was;
	dlg_doc = NULL, dlg_step = NULL;
}

void step_interrupted(Doc *d)
{
	if (xform_active(d)) {
		xform_settle(1);
		return;
	}
	if (dlg && d == dlg_doc && dlg_step && d->open == dlg_step)
		dialog_settle(1);
}

/* the document the open dialog works on (NULL: none's open) */
Doc *dialog_doc(void) { return dlg ? dlg_doc : NULL; }

void dialog_close(void)
{
	if (dlg)
		ui_close(dlg);
}

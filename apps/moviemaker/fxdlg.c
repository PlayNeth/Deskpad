/* A video event's Pan/Crop and Video FX dialogs, as Vegas's (smaller): a picture of the event with what's being set
 * shown on it as it's changed, and OK to keep it (one step to undo). Pan/Crop zooms into a part of the picture, and
 * can move from one part at the event's start to another at its end (the slow pan and zoom over a photo). */
#define _GNU_SOURCE
#include "mm.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PV_W 320
#define PV_H 180

static UiWindow *dlg;
static Widget *pv, *w_end, *w_which[2], *w_zoom, *w_zoom_v, *w_fx[4], *w_fx_v[4], *w_sepia;
static int kind;        /* (0 Pan/Crop, 1 Video FX) */
static int ev_id;
static Event work;      /* (the event as being set: copied back on OK) */
static int editing;     /* (Pan/Crop: 0 the start, 1 the end) */

static Event *by_id(int id)
{
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].id == id)
				return &P.tr[i].ev[k];
	return NULL;
}

static void gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	free(work.path);   /* (its own copy: the event may go while the dialog's open) */
	work.path = NULL;
}

/* the picture: the event's frame at its start or end (the cache's, coming in a moment after it's asked for) */
static const MmFrame *frame_for(int end)
{
	if (!work.path)
		return NULL;
	MediaInfo *mi = media_info(work.path);
	double t = mi && mi->info.still ? 0 : work.offset + (end ? fmax(0, work.length - 0.05) : 0);
	return cache_thumb(work.path, t, PV_H);
}

static void put(Surface *s, const uint32_t *px, int w, int h, int x, int y)
{
	uint32_t *copy = malloc(sizeof *copy * (size_t)w * (size_t)h);
	if (!copy)
		return;
	memcpy(copy, px, sizeof *copy * (size_t)w * (size_t)h);
	XImage *im = XCreateImage(ui_display(), DefaultVisual(ui_display(), DefaultScreen(ui_display())), 24, ZPixmap, 0, (char *)copy,
	                          (unsigned)w, (unsigned)h, 32, w * 4);
	if (im) {
		XPutImage(ui_display(), s->pm, draw_gc(), im, 0, 0, x, y, (unsigned)w, (unsigned)h);
		im->data = NULL;
		XDestroyImage(im);
	}
	free(copy);
}

/* the part a keyframe shows, in the picture's pixels at (fx, fy) fw x fh */
static void region(int k, int fx, int fy, int fw, int fh, int *rx, int *ry, int *rw, int *rh)
{
	double z = 1 + work.zoom[k];
	*rw = (int)lround(fw / z), *rh = (int)lround(fh / z);
	*rx = (int)lround(fx + fw * (0.5 + work.pan_x[k]) - *rw / 2.0);
	*ry = (int)lround(fy + fh * (0.5 + work.pan_y[k]) - *rh / 2.0);
	*rx = *rx < fx ? fx : *rx > fx + fw - *rw ? fx + fw - *rw : *rx;
	*ry = *ry < fy ? fy : *ry > fy + fh - *rh ? fy + fh - *rh : *ry;
}

static void draw_pv(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, (RGB){0, 0, 0});
	bevel(s->pm, w->x - 2, w->y - 2, w->w + 4, w->h + 4, BEVEL_SUNKEN);
	const MmFrame *f = frame_for(kind == 0 && editing);
	if (!f) {
		BFont *fn = ui_font(0);
		const char *t = _("Loading...");
		font_draw(fn, s, w->x + (w->w - font_width(fn, t, -1)) / 2, w->y + w->h / 2, (RGB){200, 200, 200}, t, -1);
		return;
	}
	int fw = f->w > w->w ? w->w : f->w, fh = f->h > w->h ? w->h : f->h;
	int fx = w->x + (w->w - fw) / 2, fy = w->y + (w->h - fh) / 2;
	uint32_t *px = malloc(sizeof *px * (size_t)fw * (size_t)fh);
	if (!px)
		return;
	for (int y = 0; y < fh; y++)
		memcpy(px + (size_t)y * (size_t)fw, f->px + (size_t)y * (size_t)f->w, sizeof *px * (size_t)fw);
	if (kind == 1)   /* (the effects as they'll be: at this picture's size) */
		fx_apply(&work, px, fw, fh, fh / 1080.0);
	else {   /* (what's left out darkened: the part shown bright) */
		int rx, ry, rw, rh;
		region(editing, fx, fy, fw, fh, &rx, &ry, &rw, &rh);
		for (int y = 0; y < fh; y++)
			for (int x = 0; x < fw; x++)
				if (x + fx < rx || x + fx >= rx + rw || y + fy < ry || y + fy >= ry + rh) {
					uint32_t p = px[(size_t)y * (size_t)fw + x];
					px[(size_t)y * (size_t)fw + x] = (p >> 2 & 0x3f3f3f) | 0xff000000u;
				}
	}
	put(s, px, fw, fh, fx, fy);
	free(px);
	if (kind == 0) {   /* (the other keyframe's part dotted, this one's outlined) */
		XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 208, 0}));
		int rx, ry, rw, rh;
		region(editing, fx, fy, fw, fh, &rx, &ry, &rw, &rh);
		XDrawRectangle(ui_display(), s->pm, draw_gc(), rx, ry, (unsigned)(rw - 1), (unsigned)(rh - 1));
		if (work.pan_end) {
			region(!editing, fx, fy, fw, fh, &rx, &ry, &rw, &rh);
			XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 255, 255}));
			for (int x = rx; x < rx + rw; x += 4)
				XDrawLine(ui_display(), s->pm, draw_gc(), x, ry, x + 1, ry), XDrawLine(ui_display(), s->pm, draw_gc(), x, ry + rh - 1, x + 1, ry + rh - 1);
			for (int y = ry; y < ry + rh; y += 4)
				XDrawLine(ui_display(), s->pm, draw_gc(), rx, y, rx, y + 1), XDrawLine(ui_display(), s->pm, draw_gc(), rx + rw - 1, y, rx + rw - 1, y + 1);
		}
	}
}

/* (a drag on the picture moves the part shown's middle there) */
static int pv_event(Widget *w, XEvent *e)
{
	if (kind != 0 || (e->type != ButtonPress && e->type != MotionNotify))
		return 0;
	if (e->type == ButtonPress ? e->xbutton.button != Button1 : !(e->xmotion.state & Button1Mask))
		return 0;   /* (the pointer only passing over it moves nothing) */
	const MmFrame *f = frame_for(editing);
	if (!f)
		return 1;
	int fw = f->w > w->w ? w->w : f->w, fh = f->h > w->h ? w->h : f->h;
	int fx = w->x + (w->w - fw) / 2, fy = w->y + (w->h - fh) / 2;
	int x = e->type == ButtonPress ? e->xbutton.x : e->xmotion.x, y = e->type == ButtonPress ? e->xbutton.y : e->xmotion.y;
	double px = (double)(x - fx) / fw - 0.5, py = (double)(y - fy) / fh - 0.5;
	work.pan_x[editing] = px < -0.5 ? -0.5 : px > 0.5 ? 0.5 : px;
	work.pan_y[editing] = py < -0.5 ? -0.5 : py > 0.5 ? 0.5 : py;
	ui_damage(pv);
	return 1;
}

/* (the cache's picture not there yet: looked for again until it is) */
static void poll(void *arg)
{
	(void)arg;
	ui_timer_cancel(poll, NULL);   /* (one chain of them, however often a slider moves meanwhile) */
	if (!dlg)
		return;
	ui_damage(pv);
	if (!frame_for(kind == 0 && editing))
		ui_timer(150, poll, NULL);
}

static void show_values(void)
{
	char t[32];
	if (kind == 0) {
		w_zoom->value = (int)lround((1 + work.zoom[editing]) * 100);
		snprintf(t, sizeof t, "%d%%", w_zoom->value);
		ui_set_text(w_zoom_v, t);
		ui_damage(w_zoom);
		w_which[1]->disabled = !work.pan_end;
		w_which[0]->value = !editing, w_which[1]->value = editing;
		for (int i = 0; i < 2; i++)
			ui_damage(w_which[i]);
	} else {
		double v[4] = {work.fx_bright * 100, work.fx_contrast * 100, work.fx_sat * 100, work.fx_blur};
		for (int i = 0; i < 4; i++) {
			w_fx[i]->value = (int)lround(v[i]);
			snprintf(t, sizeof t, "%d", w_fx[i]->value);
			ui_set_text(w_fx_v[i], t);
			ui_damage(w_fx[i]);
		}
		w_sepia->value = work.fx_sepia;
		ui_damage(w_sepia);
	}
	ui_damage(pv);
	poll(NULL);
}

static void zoom_moved(Widget *w)
{
	work.zoom[editing] = w->value / 100.0 - 1;
	show_values();
}

static void end_toggled(Widget *w)
{
	work.pan_end = w->value;
	if (work.pan_end && work.zoom[1] == 0 && work.pan_x[1] == 0 && work.pan_y[1] == 0)   /* (the end begins as the start) */
		work.zoom[1] = work.zoom[0], work.pan_x[1] = work.pan_x[0], work.pan_y[1] = work.pan_y[0];
	if (!work.pan_end)
		editing = 0;
	show_values();
}

static void which_chosen(Widget *w)
{
	editing = w == w_which[1] && work.pan_end;
	show_values();
}

static void fx_moved(Widget *w)
{
	for (int i = 0; i < 4; i++)
		if (w == w_fx[i]) {
			double v = w->value;
			if (i == 0)
				work.fx_bright = v / 100;
			else if (i == 1)
				work.fx_contrast = v / 100;
			else if (i == 2)
				work.fx_sat = v / 100;
			else
				work.fx_blur = v;
		}
	if (w == w_sepia)
		work.fx_sepia = w->value;
	show_values();
}

static void reset(Widget *w)
{
	(void)w;
	if (kind == 0) {
		memset(work.zoom, 0, sizeof work.zoom), memset(work.pan_x, 0, sizeof work.pan_x), memset(work.pan_y, 0, sizeof work.pan_y);
		work.pan_end = 0, editing = 0;
		w_end->value = 0;
		ui_damage(w_end);
	} else
		work.fx_bright = work.fx_contrast = work.fx_sat = work.fx_blur = 0, work.fx_sepia = 0;
	show_values();
}

static void ok(Widget *w)
{
	(void)w;
	Event *e = by_id(ev_id);
	if (e) {
		const char *what = kind == 0 ? _("Pan/Crop") : _("Video FX");
		undo_push(what);
		e = by_id(ev_id);   /* (the same, but looked for again after the undo step's copy) */
		if (e) {
			memcpy(e->zoom, work.zoom, sizeof e->zoom), memcpy(e->pan_x, work.pan_x, sizeof e->pan_x);
			memcpy(e->pan_y, work.pan_y, sizeof e->pan_y);
			e->pan_end = work.pan_end;
			e->fx_bright = work.fx_bright, e->fx_contrast = work.fx_contrast, e->fx_sat = work.fx_sat;
			e->fx_blur = work.fx_blur, e->fx_sepia = work.fx_sepia;
		}
		mm_changed(what);
	}
	ui_close(dlg);
}

static void cancel(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

/* a label and a slider with its value beside it, a row */
static Widget *slider_row(int y, int lw, const char *label, int min, int max, Widget **value)
{
	ui_add(dlg, UI_LABEL, 12, y + 3, lw, 16, label);
	Widget *t = ui_add(dlg, UI_TRACKBAR, 12 + lw + 6, y, PV_W - lw - 6 - 44, 24, "");
	t->min = min, t->max = max, t->step = 1;
	*value = ui_add(dlg, UI_LABEL, 12 + PV_W - 40, y + 3, 40, 16, "");
	return t;
}

void event_fx_dialog(UiWindow *owner, int id, int which)
{
	Event *e = by_id(id);
	if (!e || e->kind != EV_MEDIA)
		return;
	if (dlg)
		ui_close(dlg);
	kind = which, ev_id = id, work = *e, editing = 0;
	work.text = NULL;   /* (only its numbers are used, and the file's name: a copy of its own) */
	if (!(work.path = strdup(e->path)))
		return;
	const char *labels[4] = {_("Brightness:"), _("Contrast:"), _("Saturation:"), _("Blur:")};
	int lw = 0;
	for (int i = 0; i < 4; i++)
		lw = ui_text_w(labels[i], 0) > lw ? ui_text_w(labels[i], 0) : lw;
	lw = ui_text_w(_("Zoom:"), 0) > lw ? ui_text_w(_("Zoom:"), 0) : lw;
	int W = PV_W + 24, H = kind == 0 ? PV_H + 24 + 104 + 47 : PV_H + 24 + 4 * 30 + 24 + 47;
	const char *base = strrchr(e->path, '/');
	char title[300];
	snprintf(title, sizeof title, "%s - %s", kind == 0 ? _("Pan/Crop") : _("Video FX"), base ? base + 1 : e->path);
	dlg = ui_window(title, W, H, 1);
	if (!dlg) {
		free(work.path);
		work.path = NULL;
		return;
	}
	dlg->on_destroy = gone;
	pv = ui_add(dlg, UI_CUSTOM, 12, 12, PV_W, PV_H, "");
	pv->draw = draw_pv, pv->event = pv_event;
	pv->keep_ltr = 1;   /* (the picture, and where on it the box is, as they are in a window laid out right to left) */
	int y = PV_H + 24;
	if (kind == 0) {
		w_end = ui_add(dlg, UI_CHECK, 12, y, PV_W, 16, _("Move to another part by the event's end"));
		w_end->value = work.pan_end, w_end->on_change = end_toggled;
		y += 24;
		ui_add(dlg, UI_LABEL, 12, y + 1, ui_text_w(_("Editing:"), 0) + 4, 16, _("Editing:"));
		int sx = 12 + ui_text_w(_("Editing:"), 0) + 10;
		/* ("At the Start": "Start" alone is the Start button's word in other languages) */
		w_which[0] = ui_add(dlg, UI_RADIO, sx, y, ui_text_w(_("At the Start"), 0) + 24, 16, _("At the Start"));
		w_which[1] = ui_add(dlg, UI_RADIO, sx + w_which[0]->w + 12, y, ui_text_w(_("At the End"), 0) + 24, 16, _("At the End"));
		for (int i = 0; i < 2; i++)
			w_which[i]->group = 1, w_which[i]->on_change = which_chosen;
		y += 26;
		w_zoom = slider_row(y, lw, _("Zoom:"), 100, 400, &w_zoom_v);
		w_zoom->on_change = zoom_moved;
		y += 30;
		ui_add(dlg, UI_LABEL, 12, y, PV_W, 16, _("Drag on the picture to choose the part shown."));
	} else {
		static const int lo[4] = {-100, -100, -100, 0}, hi[4] = {100, 100, 100, 20};
		for (int i = 0; i < 4; i++, y += 30) {
			w_fx[i] = slider_row(y, lw, labels[i], lo[i], hi[i], &w_fx_v[i]);
			w_fx[i]->on_change = fx_moved;
		}
		w_sepia = ui_add(dlg, UI_CHECK, 12, y, PV_W, 16, _("Sepia"));
		w_sepia->on_change = fx_moved;
	}
	int bw = ui_text_w(_("Reset"), 0) + 20;
	Widget *r = ui_add(dlg, UI_BUTTON, 12, H - 35, bw < 75 ? 75 : bw, 23, _("Reset"));
	r->on_change = reset;
	Widget *o = ui_add(dlg, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = ok;
	Widget *c = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = cancel;
	XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	show_values();
	ui_show(dlg);
}

/* Volume Control, as Windows 2000's sndvol32 laid it out: a column per slider, side by side. The first is
 * the default device's ("Volume Control", with Mute all), then the other devices, then each program playing
 * (with the device it plays on, which can be changed). Columns come and go as devices and programs do. */
#define _GNU_SOURCE
#include "volume.h"

#include <X11/Xutil.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAX_COLS (MAX_SINKS + MAX_INPUTS)
/* a column's width: 112, wider when Mute all needs it (its check box, 12 short of the column) */
static int col_w(void)
{
	static int w;
	if (!w) {
		int need = ui_text_w(_("Mute all"), 0) + 19 + 12;
		w = need > 112 ? need : 112;
	}
	return w;
}
#define COL_W col_w()
#define WIN_H 352
#define STEP 5

enum { K_MASTER, K_SINK, K_APP };

typedef struct {
	int kind;
	uint32_t index;
	Widget *title, *bal_label, *bal, *vol_label, *vol, *pct, *mute, *out, *sep;
} Column;

static UiWindow *win;
static Widget *menubar, *status;
static Column cols[MAX_COLS];
static int ncols, shown_cols = -1;
static Sound last;
static char status_text[192];

static Column *col_of(Widget *wd)
{
	intptr_t i = (intptr_t)wd->data;
	return i >= 0 && i < ncols ? &cols[i] : NULL;
}

static const Node *node_of(const Column *c)
{
	if (c->kind == K_APP) {
		for (int i = 0; i < last.ninputs; i++)
			if (last.inputs[i].index == c->index)
				return &last.inputs[i];
		return NULL;
	}
	for (int i = 0; i < last.nsinks; i++)
		if (last.sinks[i].index == c->index)
			return &last.sinks[i];
	return NULL;
}

/* ---------- what the sliders do ---------- */

static void vol_moved(Widget *wd)
{
	Column *c = col_of(wd);
	const Node *n = c ? node_of(c) : NULL;
	if (c)
		ui_damage(c->pct);   /* (the number follows the slider at once) */
	if (n)
		sound_set_volume(c->kind == K_APP, c->index, wd->value, c->bal->value);
	if (n && c->kind != K_APP)   /* (a device's: not a program's own, which has its own sound playing) */
		volume_ding();
}

static void bal_moved(Widget *wd)
{
	Column *c = col_of(wd);
	const Node *n = c ? node_of(c) : NULL;
	if (n)   /* (the volume as it is: the loudest side keeps it) */
		sound_set_volume(c->kind == K_APP, c->index, n->volume, wd->value);
}

static void muted(Widget *wd)
{
	Column *c = col_of(wd);
	if (c && node_of(c))
		sound_set_mute(c->kind == K_APP, c->index, wd->value);
}

static void out_chosen(Widget *wd)   /* a program to another device */
{
	Column *c = col_of(wd);
	if (c && wd->value >= 0 && wd->value < last.nsinks)
		sound_move(c->index, last.sinks[wd->value].index);
}

/* ---------- the window ---------- */

static void draw_sep(Widget *wd, Surface *s)   /* (an etched line between two columns) */
{
	line(s->pm, wd->x, wd->y, wd->x, wd->y + wd->h - 1, C_SHADOW);
	line(s->pm, wd->x + 1, wd->y, wd->x + 1, wd->y + wd->h - 1, C_HILIGHT);
}

static void draw_percent(Widget *wd, Surface *s)   /* the volume as a number, centred under its slider */
{
	Column *c = col_of(wd);
	if (!c)
		return;
	char t[16];
	snprintf(t, sizeof t, "%d%%", c->vol->value);
	BFont *f = ui_font(0);
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int tw = font_width(f, t, -1);
	font_draw(f, s, c->vol->x + 8 + 2 - tw / 2, wd->y + font_ascent(f), c->vol->disabled ? C_GRAYTEXT : C_TEXT, t, -1);
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x + 4, wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f), wd->w - 8, C_TEXT, status_text);
}

static void layout(UiWindow *uw)
{
	menubar->x = 0, menubar->y = 0, menubar->w = uw->w, menubar->h = 20;
	status->x = 0, status->y = uw->h - 20, status->w = uw->w, status->h = 20;
	for (int i = 0; i < MAX_COLS; i++) {
		Column *c = &cols[i];
		int x = 6 + i * COL_W, y = 26, hide = i >= ncols;
		c->title->x = x, c->title->y = y, c->title->w = COL_W - 12, c->title->h = 30;
		c->bal_label->x = x, c->bal_label->y = y + 36;
		c->bal->x = x + 8, c->bal->y = y + 52, c->bal->w = COL_W - 28, c->bal->h = 26;
		c->vol_label->x = x, c->vol_label->y = y + 86;
		c->vol->x = x + (COL_W - 12) / 2 - 12, c->vol->y = y + 104, c->vol->w = 30, c->vol->h = 120;
		c->pct->x = x, c->pct->y = y + 228, c->pct->w = COL_W - 12, c->pct->h = 16;
		c->mute->x = x, c->mute->y = y + 250, c->mute->w = COL_W - 12, c->mute->h = 18;
		c->out->x = x, c->out->y = y + 274, c->out->w = COL_W - 14, c->out->h = 21;
		c->sep->x = x + COL_W - 8, c->sep->y = y, c->sep->w = 2, c->sep->h = uw->h - 20 - 4 - y;
		c->title->hidden = c->bal_label->hidden = c->bal->hidden = c->vol_label->hidden = c->vol->hidden = hide;
		c->mute->hidden = c->pct->hidden = hide;
		c->out->hidden = hide || c->kind != K_APP;
		c->sep->hidden = hide || i == ncols - 1;
	}
}

/* fixed at the width its columns need (sndvol32's window was, too) */
static void fit(void)
{
	int w = ncols * COL_W + 4, h = WIN_H;
	if (w < 220)
		w = 220;
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {
		hints->flags = PMinSize | PMaxSize;
		hints->min_width = hints->max_width = w;
		hints->min_height = hints->max_height = h;
		ui_set_size_hints(win, hints);
		XFree(hints);
	}
	if (w != win->w || h != win->h) {
		XResizeWindow(ui_display(), win->xwin, (unsigned)dpx(w), (unsigned)dpx(h));
		win->w = w, win->h = h;
	}
	layout(win);
}

static int snap(int v)
{
	v = (v + STEP / 2) / STEP * STEP;
	return v > 100 ? 100 : v < 0 ? 0 : v;
}

void mixer_update(const Sound *s)
{
	if (!win)
		return;
	last = *s;
	/* the columns: the default device, the others, then the programs */
	Column want[MAX_COLS];
	int n = 0;
	const Node *def = sound_default(s);
	if (def)
		want[n++] = (Column){.kind = K_MASTER, .index = def->index};
	for (int i = 0; i < s->nsinks && n < MAX_COLS; i++)
		if (&s->sinks[i] != def)
			want[n++] = (Column){.kind = K_SINK, .index = s->sinks[i].index};
	for (int i = 0; i < s->ninputs && n < MAX_COLS; i++)
		want[n++] = (Column){.kind = K_APP, .index = s->inputs[i].index};
	int same = n == ncols;
	for (int i = 0; same && i < n; i++)
		same = want[i].kind == cols[i].kind && want[i].index == cols[i].index;
	if (!same) {
		for (int i = 0; i < n; i++)
			cols[i].kind = want[i].kind, cols[i].index = want[i].index;
		ncols = n;
	}
	const char *names[MAX_SINKS];
	for (int i = 0; i < s->nsinks; i++)
		names[i] = s->sinks[i].desc;
	for (int i = 0; i < ncols; i++) {
		Column *c = &cols[i];
		const Node *nd = node_of(c);
		if (!nd)
			continue;
		ui_set_text(c->title, c->kind == K_MASTER ? _("Volume Control") : nd->desc);
		ui_set_text(c->mute, c->kind == K_MASTER ? _("Mute all") : _("Mute"));
		int held = win->pressed == c->vol || win->pressed == c->bal;   /* (not while it's being dragged) */
		if (!held) {
			c->vol->value = snap(nd->volume);
			c->bal->value = (nd->balance + 5) / 10 * 10;
		}
		c->bal->disabled = c->bal_label->disabled = nd->channels < 2;
		c->mute->value = nd->mute;
		if (c->kind == K_APP) {
			ui_set_items(c->out, names, s->nsinks);
			c->out->value = -1;
			for (int k = 0; k < s->nsinks; k++)
				if (s->sinks[k].index == nd->sink)
					c->out->value = k;
		}
	}
	if (!s->connected)
		snprintf(status_text, sizeof status_text, "%s", _("Waiting for the sound server (PulseAudio or PipeWire)..."));
	else if (def)
		snprintf(status_text, sizeof status_text, "%s", def->desc);
	else
		snprintf(status_text, sizeof status_text, "%s", _("No sound devices were found."));
	if (ncols != shown_cols) {
		shown_cols = ncols;
		fit();
	}
	ui_redraw(win);
}

/* ---------- menus ---------- */

enum { M_EXIT = 1, M_ABOUT, M_DEVICE = 100 };

static void chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id == M_EXIT)
		ui_close(win);
	else if (id == M_ABOUT)
		ui_message(_("About Volume Control"), _("Volume Control\n\nPart of Deskpad, the Windows 2000-style desktop."));
	else if (id >= M_DEVICE && id < M_DEVICE + last.nsinks)
		sound_set_default(last.sinks[id - M_DEVICE].name);
}

static void menubar_clicked(Widget *wd)
{
	if (wd->value == 0) {
		UiMenuItem dev[MAX_SINKS];
		for (int i = 0; i < last.nsinks; i++)
			dev[i] = (UiMenuItem){.label = last.sinks[i].desc, .id = M_DEVICE + i, .radio = 1,
			                      .checked = !strcmp(last.sinks[i].name, last.default_sink)};
		UiMenuItem m[] = {{.label = _("Play On"), .sub = dev, .nsub = last.nsinks, .disabled = !last.nsinks},
		                  {.separator = 1}, {.label = _("Exit"), .id = M_EXIT}};
		ui_menubar_open(wd, m, 3, chosen);
	} else {
		UiMenuItem m[] = {{.label = _("About Volume Control"), .id = M_ABOUT}};
		ui_menubar_open(wd, m, 1, chosen);
	}
}

static void gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
	ncols = 0;
	shown_cols = -1;
}

static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	/* (a speaker, Windows' yellow one, 32x32) */
	const RGB body = {255, 255, 0};
	x -= 2, y--;   /* (in the middle, its wave counted) */
	fill(d, x + 6, y + 12, 8, 10, body);
	XPoint cone[] = {{x + 14, y + 12}, {x + 22, y + 4}, {x + 22, y + 30}, {x + 14, y + 22}};
	XSetForeground(draw_display(), draw_gc(), pixel(body));
	dpoly(d, draw_gc(), cone, 4, 1);
	XSetForeground(draw_display(), draw_gc(), pixel(C_TEXT));
	drect(d, draw_gc(), x + 6, y + 12, 8, 10);
	dpoly(d, draw_gc(), cone, 4, 0);
	darc(d, draw_gc(), x + 20, y + 10, 10, 14, -60 * 64, 120 * 64, 0);
}

void mixer_open(void)
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	win = ui_window(_("Volume Control"), 220, WIN_H, 0);
	if (!win)
		return;
	win->on_destroy = gone;
	win->on_resize = layout;
	ui_window_icon(win, draw_icon, 0);
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("Options"), _("Help")};
	ui_set_items(menubar, menus, 2);
	menubar->on_change = menubar_clicked;
	for (int i = 0; i < MAX_COLS; i++) {
		Column *c = &cols[i];
		c->title = ui_add(win, UI_LABEL, 0, 0, 0, 0, "");
		c->title->value = 1;   /* (bold) */
		c->bal_label = ui_add(win, UI_LABEL, 0, 0, COL_W - 12, 16, _("Balance:"));
		c->bal = ui_add(win, UI_TRACKBAR, 0, 0, 0, 0, "");
		c->bal->min = -100, c->bal->max = 100, c->bal->step = 20;
		c->bal->on_change = bal_moved;
		c->vol_label = ui_add(win, UI_LABEL, 0, 0, COL_W - 12, 16, _("Volume:"));
		c->vol = ui_add(win, UI_TRACKBAR, 0, 0, 0, 0, "");
		c->vol->view = 1;
		c->vol->min = 0, c->vol->max = 100, c->vol->step = STEP;
		c->vol->on_change = vol_moved;
		c->pct = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
		c->pct->draw = draw_percent;
		c->mute = ui_add(win, UI_CHECK, 0, 0, 0, 0, _("Mute"));
		c->mute->on_change = muted;
		c->out = ui_add(win, UI_COMBO, 0, 0, 0, 0, "");
		c->out->on_change = out_chosen;
		c->sep = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
		c->sep->draw = draw_sep;
		c->title->data = c->bal->data = c->vol->data = c->mute->data = c->out->data = c->pct->data = (void *)(intptr_t)i;
	}
	status = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	status->draw = draw_status;
	ncols = 0;
	layout(win);
	Sound s;
	sound_get(&s);
	mixer_update(&s);
	if (!win)
		return;
	win->focus = ncols ? cols[0].vol : NULL;
	ui_show(win);
}

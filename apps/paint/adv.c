/* Paint's advanced mode: its window, laid out as Photoshop CS6's in Windows 2000's look. Along the top the menus
 * and the options bar (the tool's settings); down the left the tools, the colours under them; the documents as tabs
 * over the canvas; down the right the Color, Adjustments, Layers and History panels; the status bar at the foot. It
 * lives in classic Paint's window: turned on, classic Paint's widgets are hidden and these shown (and the picture
 * comes along as a document's one layer); turned off, the document goes back flattened. */
#define _GNU_SOURCE
#include "advwin.h"
#include "i18n.h"
#include "paint.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TABS_H 24
#define STATUS_H 22

UiWindow *adv_win;
Doc *adv_doc;
Widget *adv_view, *adv_status;
static int on;
static Doc *docs;
static Doc *left;   /* (the one classic Paint was given, when this was last turned off) */
static Widget *menubar, *tabs;
static Widget *all_w[64];
static int nall;

Widget *adv_add(Widget *w) { if (nall < 64) all_w[nall++] = w; return w; }

int adv_on(void) { return on; }

int adv_unsaved(void)
{
	xform_settle(1);
	for (Doc *d = docs; d; d = d->next)
		if (d->modified && (on || d != left))   /* (the one classic Paint has is asked about there) */
			return 1;
	return 0;
}

int adv_has_doc(const Doc *d)
{
	for (const Doc *o = docs; o; o = o->next)
		if (o == d)
			return 1;
	return 0;
}

void adv_damage_all(void)
{
	if (adv_doc)
		view_damage(adv_doc, 0, 0, comp_width(adv_doc->ci), comp_height(adv_doc->ci));
}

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
		int act = d == adv_doc, y = w->y + (act ? 2 : 4), h = w->h - (act ? 2 : 4);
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

static int tabs_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || view_dragging())
		return 1;
	int tw = tab_w(), x = w->x + 4;
	for (Doc *d = docs; d; d = d->next, x += tw)
		if (e->xbutton.x >= x && e->xbutton.x < x + tw) {
			if (e->xbutton.button == Button2 || (e->xbutton.button == Button1 && e->xbutton.x >= x + tw - 18))
				adv_ask_close(d);
			else if (e->xbutton.button == Button1)
				show_doc(d);
			return 1;
		}
	return 1;
}

/* ---------- documents ---------- */

static void title(void)
{
	char t[600], d[400] = "";
	if (adv_doc)
		doc_title(adv_doc, d, sizeof d);
	snprintf(t, sizeof t, "%s%s%s", d, *d ? " - " : "", _("Paint"));
	Display *dp = ui_display();
	XStoreName(dp, adv_win->xwin, t);
	XChangeProperty(dp, adv_win->xwin, XInternAtom(dp, "_NET_WM_NAME", False), XInternAtom(dp, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

void adv_changed(void)
{
	if (!on)
		return;
	layers_sync();
	hist_sync();
	title();
	ui_damage(adv_layerlist);
	ui_damage(tabs);
	ui_damage(adv_status);
	ui_damage(adv_panels);
}

static void show_doc(Doc *d)
{
	if (!xform_active(d))
		xform_settle(1);
	if (dialog_doc() && dialog_doc() != d)   /* (its document no longer shown: given up) */
		dialog_settle(0);
	adv_doc = d;
	view_show(d);
	adv_changed();
	ui_redraw(adv_win);
}

void adv_add_doc(Doc *d)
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
	if (dialog_doc() == d)
		dialog_settle(0);
	if (xform_active(d))
		xform_settle(0);
	view_free_doc(d);
	doc_free(d);
	if (adv_doc == d)
		adv_doc = NULL;
	if (!docs) {
		Doc *n = doc_new_blank(640, 480, 0xffffff, _("Untitled-1"));
		if (n)
			docs = n;
	}
	show_doc(adv_doc ? adv_doc : docs);
}

static void close_answered(int yes, void *arg)
{
	if (yes && adv_has_doc(arg))   /* (it may have gone while the question was up) */
		close_doc(arg);
}

/* closed, after asking if it has changes not saved */
void adv_ask_close(Doc *d)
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
	if (!adv_doc)
		return;
	BFont *f = ui_font(0);
	char z[32], doc[96], pos[400];
	i18n_number(z, sizeof z, adv_doc->zoom * 100, 2);
	snprintf(z + strlen(z), sizeof z - strlen(z), "%%");
	snprintf(doc, sizeof doc, "%d \xc3\x97 %d px  \xc2\xb7  %s: %d", comp_width(adv_doc->ci), comp_height(adv_doc->ci), _("Layers"), comp_count(adv_doc->ci));
	view_status(pos, sizeof pos);
	if (xform_active(adv_doc))
		snprintf(pos, sizeof pos, "%s", xform_mode() == XFORM_DISTORT ? _("Drag a corner or a side to move it by itself. Enter: apply. Esc: cancel.") :
		                                 xform_mode() == XFORM_PERSPECTIVE ? _("Drag a corner to see it at a slant: the one beside it moves the other way. Enter: apply. Esc: cancel.") :
		                                 _("Drag a handle to resize it, or outside the box to rotate. Shift: in proportion, or by 15°. Enter: apply. Esc: cancel."));
	else if (tool_hovered())
		snprintf(pos, sizeof pos, "%s", tool_hovered());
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

void adv_opened(const char *path)
{
	char err[300];
	Doc *d = doc_open(path, err, sizeof err);
	if (!d) {
		char t[4500];
		snprintf(t, sizeof t, "%.4000s\n\n%.300s", path, err);
		ui_message(_("Paint"), t);
		return;
	}
	adv_add_doc(d);
}

static int no_wrap;   /* (entering to open a layered file: classic Paint's blank picture stays behind) */

/* a file opened in advanced mode, entering it if need be (the only way to open a layered file) */
int adv_open(UiWindow *u, const char *path, int keep_classic)
{
	if (!on) {
		no_wrap = !keep_classic;
		adv_enter(u);
		no_wrap = 0;
	}
	int n = 0;
	for (Doc *d = docs; d; d = d->next)
		n++;
	adv_opened(path);
	for (Doc *d = docs; d; d = d->next)
		n--;
	return n < 0 ? 0 : -1;
}

/* ---------- layout ---------- */

static void layout(void)
{
	int W = adv_win->w, H = adv_win->h;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	int top = MENU_H + OPT_H, bottom = H - STATUS_H;
	tools_place(W, top, bottom);
	int px = W - PANEL_W;
	tabs->x = TOOLS_W, tabs->y = top, tabs->w = px - TOOLS_W, tabs->h = TABS_H;
	view_layout(TOOLS_W, top + TABS_H, px - TOOLS_W, bottom - top - TABS_H);
	panels_place(px, top, bottom);
	adv_status->x = 0, adv_status->y = bottom, adv_status->w = W, adv_status->h = STATUS_H;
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
	if (adv_doc && adv_doc->active >= comp_count(adv_doc->ci))
		adv_doc->active = comp_count(adv_doc->ci) - 1;
	ui_damage(adv_status);
	ui_damage(adv_tools);
	xform_sync();
	static int last_hist = -1, last_at = -1;
	static double last_zoom;   /* (the title and the tab say it) */
	static Doc *last_doc;
	if (adv_doc && (adv_doc->nhist != last_hist || adv_doc->at != last_at || adv_doc->zoom != last_zoom || adv_doc != last_doc)) {
		last_hist = adv_doc->nhist, last_at = adv_doc->at, last_zoom = adv_doc->zoom, last_doc = adv_doc;
		adv_changed();
	}
}

static void make(void)
{
	hist_interrupt = step_interrupted;
	menubar = adv_add(ui_add(adv_win, UI_MENUBAR, 0, 0, 0, 0, ""));
	const char *const menus[] = {_("File"), _("Edit"), _("Image"), _("Layer"), _("Select"), _("Filter"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 8);
	menubar->on_change = menubar_clicked;
	tools_make();
	tabs = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, TABS_H, ""));
	tabs->draw = draw_tabs, tabs->event = tabs_event;
	adv_view = adv_add(view_new(adv_win));
	view_on_change(view_changed);
	panels_make();
	adv_status = adv_add(ui_add(adv_win, UI_CUSTOM, 0, 0, 10, STATUS_H, ""));
	adv_status->draw = draw_status;
	colors_sync();
}

static void (*classic_resize)(UiWindow *);

/* classic Paint's picture as a document of one layer, the one shown: unless it's its blank one, or still what a document
   of these gave it */
static void take_classic(void)
{
	int W = P.img.w, H = P.img.h, same = adv_has_doc(left) && comp_width(left->ci) == W && comp_height(left->ci) == H;
	uint32_t *px = same ? malloc((size_t)W * (size_t)H * 4) : NULL;
	if (px) {
		comp_flatten(left->ci, 0, 0, W, H, px, W, 0xffffff);
		for (size_t i = 0; same && i < (size_t)W * (size_t)H; i++)
			same = ((px[i] ^ P.img.px[i]) & 0xffffff) == 0;
		free(px);
	}
	if (same && comp_count(left->ci) == 1) {   /* (saved there meanwhile, perhaps) */
		left->modified = P.modified;
		if (*P.path) {
			snprintf(left->path, sizeof left->path, "%s", P.path);
			snprintf(left->name, sizeof left->name, "%.255s", strrchr(P.path, '/') ? strrchr(P.path, '/') + 1 : P.path);
		}
	}
	if (same || no_wrap || (docs && !P.modified && !*P.path))
		return;
	CompImage *ci = comp_new(W, H);
	CompLayer *l = ci ? comp_insert(ci, 0, CL_PIXELS, _("Background")) : NULL;
	const char *s = strrchr(P.path, '/');
	Doc *d = l ? doc_wrap(ci, s ? s + 1 : *P.path ? P.path : _("Untitled-1"), P.path) : NULL;
	if (!d) {
		if (ci)
			comp_free(ci);
		return;
	}
	comp_put(ci, l, P.img.px, W, H, W, 0, 0);
	d->modified = P.modified;
	Doc **p = &docs;
	while (*p)
		p = &(*p)->next;
	*p = d;
	adv_doc = d;
}

void adv_enter(UiWindow *u)
{
	adv_win = u;
	if (!menubar)
		make();
	/* (classic Paint's widgets out of sight, these in) */
	for (Widget *w = adv_win->first; w; w = w->next) {
		int mine = 0;
		for (int i = 0; i < nall; i++)
			mine |= all_w[i] == w;
		if (!mine)
			w->hidden = 1;
	}
	for (int i = 0; i < nall; i++)
		all_w[i]->hidden = 0;
	on = 1;
	ui_own_alt(adv_win, 1);   /* (Alt+click zooms out, picks the background, takes from the selection) */
	if (!classic_resize)
		classic_resize = adv_win->on_resize;
	adv_win->on_resize = resized;
	take_classic();
	layout();
	adv_win->focus = adv_view;
	show_doc(adv_doc ? adv_doc : docs);
	view_fit();
	opt_layout();
	ui_redraw(adv_win);
}

void adv_leave(void)
{
	if (!on)
		return;
	xform_settle(1);
	dialog_settle(0);   /* (a filter being tried mustn't go to classic Paint) */
	/* (the document shown goes back to classic Paint, flattened on white) */
	if (adv_doc) {
		int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci);
		Image im = {0};
		if (!img_alloc(&im, W, H)) {
			comp_flatten(adv_doc->ci, 0, 0, W, H, im.px, W, 0xffffff);
			canvas_load(&im);
			snprintf(P.path, sizeof P.path, "%s", *adv_doc->path && !doc_layered_file(adv_doc->path) ? adv_doc->path : "");
			P.modified = adv_doc->modified;
		}
	}
	on = 0, left = adv_doc;
	ui_own_alt(adv_win, 0);
	dialog_close();
	for (int i = 0; i < nall; i++)
		all_w[i]->hidden = 1;
	adv_win->on_resize = classic_resize;
	paint_classic_shown();
}

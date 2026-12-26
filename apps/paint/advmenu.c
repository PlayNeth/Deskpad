/* Paint's advanced mode: the menus, the keys, and what they do: the files saved, the clipboard, the fills, the canvas flipped and
 * cropped (the layers' commands are the Layers panel's: advpanels.c; the dialogs, advdlg.c's). */
#define _GNU_SOURCE
#include "advwin.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "image.h"

#include <X11/keysym.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- files ---------- */

static const char *const open_exts[] = {".ora", ".psd", ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp", NULL};
static const char *const save_types[] = {N_("OpenRaster, with layers (*.ora)"), N_("Photoshop (*.psd)"), "PNG (*.png)", "JPEG (*.jpg)",
                                         "WebP (*.webp)", "TIFF (*.tif)", N_("24-bit Bitmap (*.bmp)")};
static const char *const save_exts[] = {".ora", ".psd", ".png", ".jpg", ".webp", ".tif", ".bmp"};

static Doc *saving;   /* (the document Save As was opened for: another may be the one shown by the time it's answered) */

static void saved_as(const char *path, int type)
{
	(void)type;
	Doc *d = saving;
	if (!d || !adv_has_doc(d))
		return;
	char err[300];
	int flat;
	xform_settle(1), dialog_settle(1);   /* (what's being tried is what's seen, and so what's saved) */
	if (doc_save(d, path, &flat, err, sizeof err)) {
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
	if (!adv_doc || file_dialog_open())
		return;
	char dir[PATH_MAX], name[300];
	if (*adv_doc->path)
		snprintf(dir, sizeof dir, "%s", adv_doc->path);
	else if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	snprintf(name, sizeof name, "%s", adv_doc->name);
	char *dot = strrchr(name, '.');
	if (dot && !*adv_doc->path)
		*dot = 0;
	const char *types[7];
	for (int i = 0; i < 7; i++)
		types[i] = i < 2 || i == 6 ? _(save_types[i]) : save_types[i];
	int type = 0;
	if (comp_count(adv_doc->ci) > 1 && !doc_layered_file(name)) {   /* (layers: OpenRaster first, as Photoshop offers PSD) */
		if ((dot = strrchr(name, '.')))
			snprintf(dot, sizeof name - (size_t)(dot - name), ".ora");
	} else if (*adv_doc->path) {
		const char *e = strrchr(adv_doc->path, '.');
		for (int i = 0; e && i < 7; i++)
			if (!strcasecmp(e, save_exts[i]))
				type = i;
	}
	saving = adv_doc;
	file_save_as(adv_win, dir, name, types, save_exts, 7, type, saved_as);
}

static void save(void)
{
	if (!adv_doc)
		return;
	if (!*adv_doc->path) {
		save_as();
		return;
	}
	saving = adv_doc;
	saved_as(adv_doc->path, 0);
}

/* ---------- the menus ---------- */

enum { AM_NEW = 1, AM_OPEN, AM_SAVE, AM_SAVE_AS, AM_CLOSE, AM_LEAVE, AM_UNDO, AM_REDO, AM_STEP_BACK, AM_FILL_FG, AM_FILL_BG,
       AM_CUT, AM_COPY, AM_COPY_MERGED, AM_PASTE, AM_CLEAR, AM_SEL_ALL, AM_SEL_NONE, AM_SEL_INV, AM_ZOOM_IN, AM_ZOOM_OUT, AM_FIT, AM_ACTUAL, AM_ADJ0,
       AM_LAYER0 = AM_ADJ0 + NADJ, AM_FLIP_H = AM_LAYER0 + 32, AM_FLIP_V, AM_XFORM, AM_DISTORT, AM_PERSPECTIVE, AM_TURN1, AM_TURN2, AM_TURN3, AM_MIRROR_H, AM_MIRROR_V, AM_CROP_SEL, AM_ABOUT, AM_LAST_FILTER, AM_PIXADJ0,
       AM_FILTER0 = AM_PIXADJ0 + 8 };   /* (AM_FILTER0 + an FxFilter) */

static void fill_sel(uint32_t c, int clear, const char *name)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!l || l->kind != CL_PIXELS)
		return;
	int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci), ntx = comp_tiles_x(adv_doc->ci);
	hist_begin(adv_doc, name);
	for (int ty = adv_doc->sel_y / COMP_TILE; ty <= (adv_doc->sel_y + adv_doc->sel_h - 1) / COMP_TILE && ty < comp_tiles_y(adv_doc->ci); ty++)
		for (int tx = adv_doc->sel_x / COMP_TILE; tx <= (adv_doc->sel_x + adv_doc->sel_w - 1) / COMP_TILE && tx < ntx; tx++) {
			hist_tile(adv_doc, l, tx, ty);
			uint32_t *px = comp_tile(adv_doc->ci, l, tx, ty, !clear);
			if (!px)
				continue;
			for (int y = ty * COMP_TILE; y < (ty + 1) * COMP_TILE && y < H; y++)
				for (int x = tx * COMP_TILE; x < (tx + 1) * COMP_TILE && x < W; x++) {
					int a = sel_at(adv_doc, x, y), k = (y % COMP_TILE) * COMP_TILE + x % COMP_TILE;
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
	comp_trim(adv_doc->ci, l);
	hist_end(adv_doc);
	adv_damage_all();
	adv_changed();
}

/* what's selected (all of it, with nothing selected) put on the clipboard: the layer's own pixels, or as the layers show
   together. 0: there's nothing there */
static int copy(int merged)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	if (!adv_doc || (!merged && (!l || l->kind != CL_PIXELS)) || adv_doc->sel_w < 1 || adv_doc->sel_h < 1)
		return 0;
	int x0 = adv_doc->sel_x, y0 = adv_doc->sel_y, w = adv_doc->sel_w, h = adv_doc->sel_h;
	uint32_t *px = malloc((size_t)w * (size_t)h * 4), some = 0;
	size_t n;
	if (!px)
		return 0;
	if (merged)
		comp_render(adv_doc->ci, x0, y0, w, h, px, w);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint32_t *p = &px[(size_t)y * (size_t)w + (size_t)x], a = (uint32_t)sel_at(adv_doc, x0 + x, y0 + y);
			uint32_t c = comp_unpremul(merged ? *p : comp_get(adv_doc->ci, l, x0 + x, y0 + y));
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
	if (!adv_doc || !pasting.px)   /* (closed while it was asked) */
		return;
	int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci), w = pasting.w, h = pasting.h;
	double cx = adv_doc->sel_x + adv_doc->sel_w / 2.0, cy = adv_doc->sel_y + adv_doc->sel_h / 2.0;
	char name[64];
	if (!adv_doc->sel)
		view_middle(&cx, &cy);
	CompImage *n = bigger ? comp_reframe(adv_doc->ci, 0, 0, W > w ? W : w, H > h ? H : h) : NULL;
	if (n)
		W = comp_width(n), H = comp_height(n);
	int x = (int)floor(cx - w / 2.0 + 0.5), y = (int)floor(cy - h / 2.0 + 0.5);
	x = x > W - w ? W - w : x, x = x < 0 ? 0 : x, y = y > H - h ? H - h : y, y = y < 0 ? 0 : y;   /* (all of it on the picture, when it fits) */
	snprintf(name, sizeof name, _("Layer %d"), comp_count(adv_doc->ci) + 1);
	hist_begin(adv_doc, _("Paste"));
	if (n)
		view_free_doc(adv_doc), hist_whole(adv_doc, n);
	else {
		hist_layers(adv_doc);
		if (adv_doc->sel)
			hist_selection(adv_doc), sel_none(adv_doc);
	}
	CompLayer *l = comp_insert(adv_doc->ci, adv_doc->active + 1, CL_PIXELS, name);
	if (l)
		adv_doc->active++, comp_put(adv_doc->ci, l, pasting.px, w, h, w, x, y), comp_damage_all(adv_doc->ci);
	hist_end(adv_doc);
	free(pasting.px), pasting = (Image){0};
	choose_tool(AT_MOVE);   /* (to be put where it belongs) */
	adv_damage_all();
	adv_changed();
}
static void pasted(const char *data, size_t len)
{
	if (!adv_on() || !data || view_dragging())
		return;
	free(pasting.px), pasting = (Image){0};
	if (image_read(data, len, &pasting) != 0)
		return;
	image_straight(&pasting);
	if (!adv_doc) {   /* (with nothing open: a picture of its own) */
		Doc *d = doc_new_blank(pasting.w, pasting.h, 0, _("Untitled"));
		CompLayer *l = d ? comp_layer(d->ci, 0) : NULL;
		if (l)
			comp_put(d->ci, l, pasting.px, pasting.w, pasting.h, pasting.w, 0, 0), comp_damage_all(d->ci);
		free(pasting.px), pasting = (Image){0};
		if (d)
			d->modified = 1, adv_add_doc(d), adv_changed();
	} else if (pasting.w > comp_width(adv_doc->ci) || pasting.h > comp_height(adv_doc->ci))
		ui_confirm(_("Paint"), _("The image in the clipboard is larger than the bitmap.\nWould you like the bitmap enlarged?"), "dialog-question", _("Yes"), _("No"), paste_layer, NULL);
	else
		paste_layer(0, NULL);
}

static void flip(int horizontal)
{
	if (!adv_doc)
		return;
	int W = comp_width(adv_doc->ci), H = comp_height(adv_doc->ci);
	CompImage *n = comp_reframe(adv_doc->ci, 0, 0, W, H);
	if (!n)
		return;
	for (int i = 0; i < comp_count(n); i++) {   /* (each layer's pixels, mirrored) */
		CompLayer *src = comp_layer(adv_doc->ci, i), *dst = comp_layer(n, i);
		for (int t = 0; t < comp_tiles_x(n) * comp_tiles_y(n); t++)
			free(dst->tiles[t]), dst->tiles[t] = NULL;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				uint32_t p = comp_get(adv_doc->ci, src, horizontal ? W - 1 - x : x, horizontal ? y : H - 1 - y);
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
	view_free_doc(adv_doc);
	hist_begin(adv_doc, horizontal ? _("Flip Canvas Horizontal") : _("Flip Canvas Vertical"));
	hist_whole(adv_doc, n);
	hist_end(adv_doc);
	adv_damage_all();
	adv_changed();
}

/* Free Transform begun, or turned and mirrored at once by the menu (in the one that's begun, when there is) */
static void transform(int id)
{
	static const char *const names[] = {N_("Free Transform"), N_("Distort"), N_("Perspective"), N_("Rotate 90° Clockwise"), N_("Rotate 180°"),
	                                    N_("Rotate 90° Counterclockwise"), N_("Flip Horizontal"), N_("Flip Vertical")};
	int was = xform_active(adv_doc), stays = id <= AM_PERSPECTIVE;   /* (stays: left open, for the handles to be dragged) */
	if (!adv_doc)
		return;
	if (!was && xform_begin(adv_doc, _(names[id - AM_XFORM])) != 1) {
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
		adv_win->focus = adv_view;
		opt_layout();
		xform_sync();
		ui_redraw(adv_win);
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
			adv_add_doc(d);
		break;
	}
	case AM_OPEN: {
		char dir[PATH_MAX];
		if (!config_user_dir("PICTURES", "Pictures", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		file_browse(adv_win, dir, open_exts, "image-x-generic", adv_opened);
		break;
	}
	case AM_SAVE: save(); break;
	case AM_SAVE_AS: save_as(); break;
	case AM_CLOSE: if (adv_doc) adv_ask_close(adv_doc); break;
	case AM_LEAVE: adv_leave(); return;
	case AM_UNDO: case AM_STEP_BACK:
		if (adv_doc && hist_undo(adv_doc))
			adv_damage_all();
		break;
	case AM_REDO:
		if (adv_doc && hist_redo(adv_doc))
			adv_damage_all();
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
		if (!adv_doc)
			break;
		hist_begin(adv_doc, id == AM_SEL_ALL ? _("Select All") : id == AM_SEL_NONE ? _("Deselect") : _("Inverse"));
		hist_selection(adv_doc);
		if (id == AM_SEL_ALL)
			sel_all(adv_doc);
		else if (id == AM_SEL_NONE)
			sel_none(adv_doc);
		else
			sel_invert(adv_doc);
		hist_end(adv_doc);
		ui_damage(adv_view);
		break;
	case AM_ZOOM_IN: if (adv_doc) view_zoom(adv_doc->zoom * 2, -1, -1); break;
	case AM_ZOOM_OUT: if (adv_doc) view_zoom(adv_doc->zoom / 2, -1, -1); break;
	case AM_FIT: view_fit(); break;
	case AM_ACTUAL: view_zoom(1, -1, -1); break;
	case AM_FLIP_H: flip(1); break;
	case AM_FLIP_V: flip(0); break;
	case AM_CROP_SEL:
		if (adv_doc && adv_doc->sel) {
			CompImage *n = comp_reframe(adv_doc->ci, adv_doc->sel_x, adv_doc->sel_y, adv_doc->sel_w, adv_doc->sel_h);
			if (n) {
				view_free_doc(adv_doc);
				hist_begin(adv_doc, _("Crop"));
				hist_whole(adv_doc, n);
				hist_end(adv_doc);
				adv_damage_all();
			}
		}
		break;
	case AM_LAST_FILTER: filter_again(); break;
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

void menubar_clicked(Widget *w)
{
	CompLayer *l = adv_doc ? comp_layer(adv_doc->ci, adv_doc->active) : NULL;
	int sel = adv_doc && adv_doc->sel, n = adv_doc ? comp_count(adv_doc->ci) : 0;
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
		snprintf(u, sizeof u, adv_doc && adv_doc->at > 0 ? _("Undo %s\tCtrl+Z") : _("Undo\tCtrl+Z"), adv_doc && adv_doc->at > 0 ? adv_doc->hist[adv_doc->at - 1].name : "");
		snprintf(r, sizeof r, adv_doc && adv_doc->at < adv_doc->nhist ? _("Redo %s\tCtrl+Shift+Z") : _("Redo\tCtrl+Shift+Z"),
		         adv_doc && adv_doc->at < adv_doc->nhist ? adv_doc->hist[adv_doc->at].name : "");
		int no = !l || l->kind != CL_PIXELS, turning = xform_active(adv_doc);
		if (turning)
			snprintf(u, sizeof u, _("Undo %s\tCtrl+Z"), _("Free Transform"));
		static UiMenuItem turns[9];   /* (kept: the menu's open after this returns) */
		static const char *const turn_names[] = {N_("Distort"), N_("Perspective"), NULL, N_("Rotate 180°"), N_("Rotate 90° Clockwise"), N_("Rotate 90° Counterclockwise"), NULL,
		                                         N_("Flip Horizontal"), N_("Flip Vertical")};
		static const int turn_ids[] = {AM_DISTORT, AM_PERSPECTIVE, 0, AM_TURN2, AM_TURN1, AM_TURN3, 0, AM_MIRROR_H, AM_MIRROR_V};
		for (int i = 0; i < 9; i++)
			turns[i] = turn_names[i] ? (UiMenuItem){.label = _(turn_names[i]), .id = turn_ids[i]} : (UiMenuItem){.separator = 1};
		UiMenuItem m[] = {
		    {.label = u, .id = AM_UNDO, .disabled = !turning && (!adv_doc || adv_doc->at <= 0)}, {.label = r, .id = AM_REDO, .disabled = !adv_doc || adv_doc->at >= adv_doc->nhist},
		    {.label = _("Step Backward\tCtrl+Alt+Z"), .id = AM_STEP_BACK, .disabled = !adv_doc || adv_doc->at <= 0}, {.separator = 1},
		    {.label = _("Cut\tCtrl+X"), .id = AM_CUT, .disabled = no}, {.label = _("Copy\tCtrl+C"), .id = AM_COPY, .disabled = no},
		    {.label = _("Copy Merged\tCtrl+Shift+C"), .id = AM_COPY_MERGED, .disabled = !adv_doc}, {.label = _("Paste\tCtrl+V"), .id = AM_PASTE}, {.separator = 1},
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
		     .id = AM_LAYER0 + LC_CLIP, .disabled = !l || adv_doc->active == 0},
		    {.separator = 1},
		    {.label = _("Bring Forward\tCtrl+]"), .id = AM_LAYER0 + LC_UP, .disabled = !l || adv_doc->active >= n - 1},
		    {.label = _("Send Backward\tCtrl+["), .id = AM_LAYER0 + LC_DOWN, .disabled = !l || adv_doc->active <= 0}, {.separator = 1},
		    {.label = _("Merge Down\tCtrl+E"), .id = AM_LAYER0 + LC_MERGE, .disabled = !can_merge_down()},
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
		if (filter_last())
			snprintf(last, sizeof last, "%s	Ctrl+F", filter_last());
		else
			snprintf(last, sizeof last, "%s	Ctrl+F", _("Last Filter"));
		UiMenuItem m[] = {
		    {.label = last, .id = AM_LAST_FILTER, .disabled = !filter_last() || !pixels}, {.separator = 1},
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

/* ---------- the keys ---------- */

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

int adv_key(UiWindow *u, KeySym sym, unsigned state)
{
	(void)u;
	if (!adv_on())
		return 0;
	int ctrl = state & ControlMask, shift = state & ShiftMask, alt = state & Mod1Mask;
	int typing = adv_win->focus && adv_win->focus->type == UI_EDIT, numbers = typing && xform_number_focused();
	if (xform_active(adv_doc) && (!typing || numbers) && !view_dragging() && (sym == XK_Return || sym == XK_KP_Enter || sym == XK_Escape)) {
		if (numbers && sym != XK_Escape)
			xform_typed(adv_win->focus);
		xform_done(sym != XK_Escape);
		return 1;
	}
	if (typing)   /* (in a box: its keys) */
		return 0;
	if (view_dragging())   /* (Undo, a crop or a new picture mid-stroke would pull the picture from under it) */
		return 1;
	if (sym >= XK_A && sym <= XK_Z && !shift)   /* (Caps Lock: the same key) */
		sym += XK_a - XK_A;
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
	else if (!alt && (sym == XK_Left || sym == XK_Right || sym == XK_Up || sym == XK_Down) && adv_win->focus == adv_view && adv_doc) {
		int n = shift ? 10 : 1, dx = sym == XK_Left ? -n : sym == XK_Right ? n : 0, dy = sym == XK_Up ? -n : sym == XK_Down ? n : 0;
		if (xform_active(adv_doc))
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
		case XK_x: { uint32_t s = AT.fg; AT.fg = AT.bg, AT.bg = s; colors_sync(); ui_redraw(adv_win); return 1; }
		case XK_d: AT.fg = 0, AT.bg = 0xffffff; colors_sync(); ui_redraw(adv_win); return 1;
		case XK_bracketleft: case XK_bracketright:   /* (the brush smaller, bigger) */
			AT.size += sym == XK_bracketright ? (AT.size < 10 ? 1 : AT.size / 10 + 1) : -(AT.size <= 10 ? 1 : AT.size / 10 + 1);
			AT.size = AT.size < 1 ? 1 : AT.size > 500 ? 500 : AT.size;
			opt_size_sync();
			ui_redraw(adv_win);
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

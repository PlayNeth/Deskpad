/* Titles: text laid over the picture. Drawn with the toolkit's fonts on the toolkit's thread (X isn't for the
 * other threads), into a picture the size of the frame, kept here; the render threads only look them up. The
 * preview's size is drawn as it's asked for, a render's before it starts (titles_prepare). Each is the text in
 * the middle, a soft shadow under it, on its background (transparent unless chosen). */
#define _GNU_SOURCE
#include "mm.h"

#include <X11/Xutil.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TITLES_MAX 48   /* (kept, unless more are wanted at once) */

typedef struct {
	char *key;            /* (text, size, colours) */
	int w, h;
	uint32_t *px;         /* (premultiplied, w x h) */
	int refs;             /* (render threads using it) */
	unsigned long used;
} Title;

static Title *cache;
static int ncache;
static int keep_w, keep_h;   /* (a render's size: its titles are kept until it's over) */
static unsigned long tick;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static char *key_of(const Event *e)
{
	size_t n = (e->text ? strlen(e->text) : 0) + 64;
	char *k = malloc(n);
	if (k)
		snprintf(k, n, "%d|%06x|%08x|%s", e->size, e->color & 0xffffff, e->back, e->text ? e->text : "");
	return k;
}

/* ---------- drawing one ---------- */

static uint32_t *draw_title(const Event *e, int w, int h)
{
	Display *d = ui_display();
	int px = (int)lround((double)e->size * h / (P.h > 0 ? P.h : 1080));
	px = px < 6 ? 6 : px;
	char pattern[96];
	snprintf(pattern, sizeof pattern, "Sans:bold:pixelsize=%d", px);
	BFont *f = font_open(d, pattern);
	if (!f)
		return NULL;
	Surface s = {0};
	surface_ensure(&s, w, h);
	fill(s.pm, 0, 0, w, h, (RGB){0, 0, 0});
	/* (white on black: how much each pixel is covered, the text's alpha; lines centred) */
	char *text = strdup(e->text ? e->text : "");
	int nl = 1;
	for (char *p = text; p && *p; p++)
		nl += *p == '\n';
	int lh = font_line_height(f), y = (h - nl * lh) / 2;
	for (char *line = text, *next; line; line = next, y += lh) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		int tw = font_width(f, line, -1);
		font_draw(f, &s, (w - tw) / 2, y + font_ascent(f), (RGB){255, 255, 255}, line, -1);
	}
	free(text);
	font_close(f);
	XImage *im = XGetImage(d, s.pm, 0, 0, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
	surface_free(&s);
	if (!im)
		return NULL;
	uint8_t *cov = malloc((size_t)w * (size_t)h);
	uint32_t *out = malloc(sizeof *out * (size_t)w * (size_t)h);
	if (!cov || !out) {
		free(cov), free(out);
		XDestroyImage(im);
		return NULL;
	}
	for (int yy = 0; yy < h; yy++)
		for (int xx = 0; xx < w; xx++)
			cov[(size_t)yy * w + xx] = (uint8_t)((XGetPixel(im, xx, yy) >> 8) & 255);   /* (green: as good as any) */
	XDestroyImage(im);
	/* (the shadow: the coverage moved down and right, softened by a small box blur) */
	int off = px / 18 + 1, rad = px / 24 + 1;
	uint32_t ba = e->back >> 24, br = (e->back >> 16 & 255) * ba / 255, bg = (e->back >> 8 & 255) * ba / 255, bb = (e->back & 255) * ba / 255;
	uint32_t tr = e->color >> 16 & 255, tg = e->color >> 8 & 255, tb = e->color & 255;
	for (int yy = 0; yy < h; yy++)
		for (int xx = 0; xx < w; xx++) {
			unsigned sum = 0, n = 0;
			for (int dy = -rad; dy <= rad; dy += rad)
				for (int dx = -rad; dx <= rad; dx += rad) {
					int sx = xx - off + dx, sy = yy - off + dy;
					if (sx >= 0 && sy >= 0 && sx < w && sy < h)
						sum += cov[(size_t)sy * w + sx];
					n++;
				}
			uint32_t sa = sum / n * 150 / 255;   /* (the shadow's alpha: 60% at most) */
			/* (back, then shadow over it, then the text over that: premultiplied each time) */
			uint32_t a = ba, r = br, g = bg, b = bb;
			a = sa + a * (255 - sa) / 255, r = r * (255 - sa) / 255, g = g * (255 - sa) / 255, b = b * (255 - sa) / 255;
			uint32_t ta = cov[(size_t)yy * w + xx];
			a = ta + a * (255 - ta) / 255;
			r = tr * ta / 255 + r * (255 - ta) / 255, g = tg * ta / 255 + g * (255 - ta) / 255, b = tb * ta / 255 + b * (255 - ta) / 255;
			out[(size_t)yy * w + xx] = a << 24 | r << 16 | g << 8 | b;
		}
	free(cov);
	return out;
}

/* ---------- the cache ---------- */

/* (under the lock) the place for one more: while there's room, or when all are wanted (used since `since`, a render's,
   being read), a new one; else the least lately used's. NULL: no memory */
static Title *title_slot(unsigned long since)
{
	Title *slot = NULL;
	for (int c = 0; c < ncache; c++)
		if (!cache[c].refs && cache[c].used <= since && !(cache[c].w == keep_w && cache[c].h == keep_h) &&
		    (!slot || cache[c].used < slot->used))
			slot = &cache[c];
	if (ncache < TITLES_MAX || !slot) {
		Title *nc = realloc(cache, sizeof *nc * (size_t)(ncache + 1));
		if (!nc)
			return NULL;
		cache = nc;
		slot = &cache[ncache++];
		memset(slot, 0, sizeof *slot);
	}
	return slot;
}

void titles_keep(int w, int h)
{
	pthread_mutex_lock(&lock);
	keep_w = w, keep_h = h;
	while (!w && ncache > TITLES_MAX) {   /* (over: the ones there were too many of let go) */
		int old = -1;
		for (int c = 0; c < ncache; c++)
			if (!cache[c].refs && (old < 0 || cache[c].used < cache[old].used))
				old = c;
		if (old < 0)
			break;
		free(cache[old].key), free(cache[old].px);
		cache[old] = cache[--ncache];
	}
	pthread_mutex_unlock(&lock);
}

void titles_prepare(int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	pthread_mutex_lock(&lock);
	unsigned long since = tick;
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < P.ntr; i++) {
		if (P.tr[i].kind != TR_VIDEO)
			continue;
		for (int k = 0; k < P.tr[i].nev; k++) {
			const Event *e = &P.tr[i].ev[k];
			if (e->kind != EV_TITLE)
				continue;
			char *key = key_of(e);
			if (!key)
				continue;
			int have = 0;
			pthread_mutex_lock(&lock);
			for (int c = 0; c < ncache && !have; c++)
				if (cache[c].w == w && cache[c].h == h && !strcmp(cache[c].key, key)) {
					cache[c].used = ++tick;
					have = 1;
				}
			pthread_mutex_unlock(&lock);
			if (have) {
				free(key);
				continue;
			}
			uint32_t *px = draw_title(e, w, h);
			pthread_mutex_lock(&lock);
			Title *slot = px ? title_slot(since) : NULL;
			if (slot) {
				free(slot->key), free(slot->px);
				slot->key = key, slot->px = px, slot->w = w, slot->h = h, slot->refs = 0, slot->used = ++tick;
			} else
				free(key), free(px);
			pthread_mutex_unlock(&lock);
		}
	}
}

/* (render.c, on its thread) the title's picture at w x h, or NULL: let go with title_put */
const uint32_t *title_get(const Event *e, int w, int h)
{
	char *key = key_of(e);
	if (!key)
		return NULL;
	const uint32_t *px = NULL;
	pthread_mutex_lock(&lock);
	for (int c = 0; c < ncache; c++)
		if (cache[c].w == w && cache[c].h == h && !strcmp(cache[c].key, key)) {
			cache[c].refs++;
			px = cache[c].px;
			break;
		}
	pthread_mutex_unlock(&lock);
	free(key);
	return px;
}

void title_put(const uint32_t *px)
{
	pthread_mutex_lock(&lock);
	for (int c = 0; c < ncache; c++)
		if (cache[c].px == px && cache[c].refs > 0) {
			cache[c].refs--;
			break;
		}
	pthread_mutex_unlock(&lock);
}

void titles_free(void)
{
	pthread_mutex_lock(&lock);
	for (int c = 0; c < ncache; c++)
		free(cache[c].key), free(cache[c].px);
	free(cache);
	cache = NULL, ncache = 0;
	pthread_mutex_unlock(&lock);
}

/* ---------- the dialog: a new title, or one changed ---------- */

static UiWindow *dlg;
static Widget *d_line[3], *d_size, *d_color, *d_back, *d_len;
static int d_track, d_edit_id;
static double d_at;
static const int sizes[] = {48, 72, 110, 160};
static const uint32_t colors[] = {0xffffff, 0x000000, 0xffd800, 0xe02020, 0x2060e0};
static const uint32_t backs[] = {0, 0xff000000, 0xffffffff, 0xff1a2a5e};

static void dlg_gone(UiWindow *u)
{
	(void)u;
	dlg = NULL;
}

static void dlg_ok(Widget *w)
{
	(void)w;
	char text[1600] = "";
	for (int i = 0; i < 3; i++)
		if (*d_line[i]->text) {
			if (*text)
				strncat(text, "\n", sizeof text - strlen(text) - 1);
			strncat(text, d_line[i]->text, sizeof text - strlen(text) - 1);
		}
	if (!*text) {
		ui_close(dlg);
		return;
	}
	double len = atof(d_len->text);
	len = len > 0.1 && len < 3600 ? len : 5;
	Event e = {.kind = EV_TITLE, .start = frame_snap(d_at), .length = len, .level = 1, .text = text, .selected = 1,
	           .size = sizes[d_size->value >= 0 && d_size->value < 4 ? d_size->value : 1],
	           .color = colors[d_color->value >= 0 && d_color->value < 5 ? d_color->value : 0],
	           .back = backs[d_back->value >= 0 && d_back->value < 4 ? d_back->value : 0], .fade_in = 0.5, .fade_out = 0.5};
	Event *old = NULL;
	int ot = -1, oi = -1;
	for (int i = 0; i < P.ntr && d_edit_id; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].id == d_edit_id)
				old = &P.tr[i].ev[k], ot = i, oi = k;
	undo_push(old ? _("Edit Title") : _("Title"));
	if (old) {   /* (its place and timing kept: only its look changed) */
		free(old->text);
		old->text = strdup(text);
		old->size = e.size, old->color = e.color, old->back = e.back;
		(void)ot, (void)oi;
	} else {
		int t = d_track >= 0 && d_track < P.ntr ? d_track : timeline_overlay_track(e.start, e.start + e.length);
		if (t >= 0)
			event_add(t, &e);
	}
	ui_close(dlg);
	mm_changed(_("Title"));
}

static void dlg_cancel(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

int title_dialog(UiWindow *owner, int track, double at, int edit_id)
{
	if (dlg)
		ui_close(dlg);
	d_track = track, d_at = at, d_edit_id = edit_id;
	const Event *old = NULL;
	for (int i = 0; i < P.ntr && edit_id; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].id == edit_id)
				old = &P.tr[i].ev[k];
	int W = 400, H = 254;
	dlg = ui_window(old ? _("Edit Title") : _("Title"), W, H, 1);
	if (!dlg)
		return -1;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 14, 80, 16, _("Text:"));
	char lines[3][512] = {"", "", ""};
	if (old && old->text) {
		const char *p = old->text;
		for (int i = 0; i < 3 && p; i++) {
			const char *nl = strchr(p, '\n');
			snprintf(lines[i], sizeof lines[i], "%.*s", nl ? (int)(nl - p) : (int)strlen(p), p);
			p = nl ? nl + 1 : NULL;
		}
	}
	for (int i = 0; i < 3; i++)
		d_line[i] = ui_add(dlg, UI_EDIT, 100, 11 + i * 26, W - 112, 21, lines[i]);
	char szb[4][32];   /* (as heights in the project's pixels: "Medium" would be a word shared with others' other genders) */
	const char *sz[4];
	for (int i = 0; i < 4; i++)
		snprintf(szb[i], sizeof szb[i], "%d px", sizes[i]), sz[i] = szb[i];
	const char *co[5] = {_("White"), _("Black"), _("Yellow"), _("Red"), _("Blue")};
	const char *bk[4] = {_("Transparent"), _("Black"), _("White"), _("Dark Blue")};
	ui_add(dlg, UI_LABEL, 12, 96, 80, 16, _("Size:"));
	d_size = ui_add(dlg, UI_COMBO, 100, 93, 140, 21, "");
	ui_set_items(d_size, sz, 4);
	d_size->value = 1;
	ui_add(dlg, UI_LABEL, 12, 124, 80, 16, _("Color:"));
	d_color = ui_add(dlg, UI_COMBO, 100, 121, 140, 21, "");
	ui_set_items(d_color, co, 5);
	d_color->value = 0;
	ui_add(dlg, UI_LABEL, 12, 152, 80, 16, _("Background:"));
	d_back = ui_add(dlg, UI_COMBO, 100, 149, 140, 21, "");
	ui_set_items(d_back, bk, 4);
	d_back->value = 0;
	ui_add(dlg, UI_LABEL, 12, 180, 80, 16, _("Length:"));
	d_len = ui_add(dlg, UI_EDIT, 100, 177, 60, 21, "5");
	ui_add(dlg, UI_LABEL, 166, 180, 80, 16, _("seconds"));
	if (old) {
		for (int i = 0; i < 4; i++)
			if (sizes[i] == old->size)
				d_size->value = i;
		for (int i = 0; i < 5; i++)
			if (colors[i] == (old->color & 0xffffff))
				d_color->value = i;
		for (int i = 0; i < 4; i++)
			if (backs[i] == old->back)
				d_back->value = i;
		char l[32];
		snprintf(l, sizeof l, "%g", old->length);
		ui_set_text(d_len, l);
		d_len->disabled = 1;
	}
	Widget *ok = ui_add(dlg, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1, ok->on_change = dlg_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = dlg_cancel;
	dlg->focus = d_line[0];
	XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	ui_show(dlg);
	return 0;
}

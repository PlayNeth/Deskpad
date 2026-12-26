/* Display Properties > Background and Screen Saver, as Windows 2000 had them.
 *   Background:    a picture for the desktop, or a slide show of them (slideshow.c), or none (Deskpad's own, by their names in your language: its three, Geometry
 *                  (the default) first, the other pictures, the tiles; then the last ones you chose with Browse...,
 *                  deskpad.conf [desktop] browsed), how it fills the screen, and the desktop's color
 *                  (deskpad.conf [desktop]; Deskpad draws it).
 *   Screen Saver:  which one, after how long, and whether coming back asks for your password (deskpad.conf
 *                  [screensaver]; Deskpad starts deskpad-lock --saver, and the password is the lock screen's),
 *                  with a preview in the monitor (deskpad-lock --preview, in a window of ours), and what the
 *                  lock screen shows behind its box (deskpad.conf [lockscreen]: the desktop's, its colour, a picture). */
#define _GNU_SOURCE
#include "cpl.h"
#include "image.h"

#include <X11/extensions/Xrender.h>
#include <errno.h>
#include <dirent.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static UiSheet *sheet;
static int bg_tab, ss_tab;

/* the monitor both pages draw: its case and stand; the screen's rectangle comes back */
static void monitor_case(Widget *wd, Surface *s, int *sx, int *sy, int *sw, int *sh)
{
	Pixmap pm = s->pm;
	int cx = wd->x + wd->w / 2, mw = 150, mh = 112, mx = cx - mw / 2, my = wd->y;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	fill(pm, mx, my, mw, mh, (RGB){236, 228, 204});
	bevel(pm, mx, my, mw, mh, BEVEL_RAISED);
	*sx = mx + 10, *sy = my + 9, *sw = mw - 20, *sh = mh - 22;
	bevel(pm, *sx - 2, *sy - 2, *sw + 4, *sh + 4, BEVEL_SUNKEN);
	fill(pm, mx + mw - 14, my + mh - 9, 4, 3, (RGB){0, 160, 60});
	fill(pm, cx - 15, my + mh, 30, 6, (RGB){236, 228, 204});
	fill(pm, cx - 35, my + mh + 6, 70, 6, (RGB){236, 228, 204});
	bevel(pm, cx - 35, my + mh + 6, 70, 6, BEVEL_RAISED);
}

/* ======================= Background ======================= */

#define MAX_PICS 256
static char *pics[MAX_PICS];   /* (paths; [0] is None, then SHOW) */
#define SHOW "slide show"       /* (among them, for the slide show: no path) */
static Slides slides;          /* (its settings, as they're to be) */
static int slides_touched;
static int npics;
static Widget *bg_preview, *pic_list, *fit_c, *color_c, *color_e;
static int bg_changed;
static Pixmap preview_pm;      /* (the desktop drawn at the screen's size, shrunk to the preview's) */
static char preview_key[PATH_MAX + 100];

static const struct { const char *name; RGB c; } colors[] = {
    {N_("Teal (Windows 2000)"), {58, 110, 165}}, {N_("Windows 95 teal"), {0, 128, 128}}, {N_("Black"), {0, 0, 0}},
    {N_("Dark gray"), {64, 64, 64}}, {N_("Gray"), {128, 128, 128}}, {N_("Navy"), {0, 0, 128}},
    {N_("Dark green"), {0, 64, 0}}, {N_("Maroon"), {128, 0, 0}}, {N_("Purple"), {64, 0, 64}},
    {N_("Slate"), {72, 96, 120}}, {N_("Olive"), {96, 96, 48}}, {N_("Sky"), {96, 144, 200}}};
#define NCOLORS (int)(sizeof colors / sizeof *colors)

static void add_pic(const char *path)
{
	for (int i = 1; i < npics; i++)
		if (!strcmp(pics[i], path))
			return;
	if (npics < MAX_PICS) {
		char *dup = strdup(path);
		if (dup)
			pics[npics++] = dup;
	}
}

/* a KDE wallpaper package (NAME/contents/images/1920x1080.jpg, 3840x2160.png...): the one for this screen (the
   smallest at least as big, else the biggest); 1 when the folder is one */
static int scan_package(const char *dir)
{
	size_t n = strlen(dir);
	if (n < 16 || strcmp(dir + n - 16, "/contents/images"))
		return 0;
	int sw, sh;
	ui_screen_size(&sw, &sh);
	DIR *d = opendir(dir);
	struct dirent *de;
	char best[256] = "";
	long best_px = 0;
	int best_fits = 0;
	while (d && (de = readdir(d))) {
		int w, h;
		if (sscanf(de->d_name, "%dx%d.", &w, &h) != 2 || w <= 0 || h <= 0 || !file_has_ext(de->d_name, image_exts))
			continue;
		long px = (long)w * h;
		int fits = w >= sw && h >= sh;
		if (!*best || (fits && (!best_fits || px < best_px)) || (!fits && !best_fits && px > best_px))
			snprintf(best, sizeof best, "%s", de->d_name), best_px = px, best_fits = fits;
	}
	if (d)
		closedir(d);
	if (*best) {
		char p[2048];
		snprintf(p, sizeof p, "%s/%s", dir, best);
		add_pic(p);
	}
	return 1;
}

static void scan(const char *dir, int depth)
{
	if (scan_package(dir))
		return;
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d)) && npics < MAX_PICS) {
		if (de->d_name[0] == '.')
			continue;
		char p[2048];
		snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		struct stat st;
		if (stat(p, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode) && depth > 0)
			scan(p, depth - 1);
		else if (S_ISREG(st.st_mode) && file_has_ext(de->d_name, image_exts) && !image_is_variant(p))
			add_pic(p);   /* (a picture's other shapes aren't listed: the desktop picks one for each monitor) */
	}
	if (d)
		closedir(d);
}

/* Deskpad's pictures by their files' names, and what the list calls them (in your language) */
static const struct { const char *file, *label; } our_names[] = {
    {"Geometry", N_("Geometry")}, {"Ruled page", N_("Ruled page")},
    {"Notepad in soft focus", N_("Notepad in soft focus")},   /* (these three first, in this order) */
    {"Aurora", N_("Aurora")}, {"Azure", N_("Azure")}, {"Dunes", N_("Dunes")}, {"Morning Lake", N_("Morning Lake")},
    {"Nebula", N_("Nebula")}, {"Ripples", N_("Ripples")}, {"Rolling Hills", N_("Rolling Hills")}, {"Waves", N_("Waves")},
    {"Blue Weave", N_("Blue Weave")}, {"Bubbles", N_("Bubbles")}, {"Linen", N_("Linen")}, {"Marble", N_("Marble")},
    {"Parquet", N_("Parquet")}, {"Pebbles", N_("Pebbles")}, {"Sandstone", N_("Sandstone")}, {"Stucco", N_("Stucco")}};
#define OUR_FIRST 3

enum { G_SHOW, G_FIRST, G_PICTURE, G_TILE, G_BROWSED };   /* (the list's order) */
#define MAX_BROWSED 5
static char browsed[MAX_BROWSED][1024];   /* (the last pictures chosen with Browse..., the newest first) */
static int nbrowsed;

/* its name with neither folder nor extension; a wallpaper package's own name */
static void pic_stem(const char *p, char *out, size_t n)
{
	const char *c = strstr(p, "/contents/images/");
	if (c) {
		const char *s = c;
		while (s > p && s[-1] != '/')
			s--;
		snprintf(out, n, "%.*s", (int)(c - s), s);
		return;
	}
	const char *b = strrchr(p, '/');
	b = b ? b + 1 : p;
	const char *dot = strrchr(b, '.');
	snprintf(out, n, "%.*s", dot && dot > b ? (int)(dot - b) : (int)strlen(b), b);
}

static char ours[PATH_MAX];   /* (Deskpad's folder, its real path: found once, not on every comparison) */

static int in_ours(const char *p)
{
	char real[PATH_MAX];
	if (!*ours && !realpath(image_wallpaper_dir(), ours))
		*ours = 0;
	if (!*ours || !realpath(p, real))
		return 0;
	size_t n = strlen(ours);
	return !strncmp(real, ours, n) && real[n] == '/';
}

/* which of Deskpad's it is (-1: not one of its names, or not in its folder) */
static int our_index(const char *p)
{
	if (!in_ours(p))
		return -1;
	char stem[256];
	pic_stem(p, stem, sizeof stem);
	for (size_t i = 0; i < sizeof our_names / sizeof *our_names; i++)
		if (!strcmp(stem, our_names[i].file))
			return (int)i;
	return -2;   /* (in Deskpad's folder, a name it doesn't know: listed by its file's name) */
}

static int is_show(const char *p) { return p && !strcmp(p, SHOW); }

static int pic_group(const char *p)
{
	if (is_show(p))
		return G_SHOW;
	int k = our_index(p);
	if (k == -1)
		return G_BROWSED;
	if (k >= 0 && k < OUR_FIRST)
		return G_FIRST;
	return strcasestr(p, "/tiles/") ? G_TILE : G_PICTURE;
}

/* what the list calls a picture */
static const char *pic_label(const char *p)
{
	static char out[256];
	if (is_show(p))
		return C_("desktop", "Slide Show");
	int k = our_index(p);
	if (k >= 0)
		return _(our_names[k].label);
	pic_stem(p, out, sizeof out);
	return out;
}

void background_label(const char *path, char *out, size_t n) { snprintf(out, n, "%s", pic_label(path)); }

static int browsed_rank(const char *p)
{
	for (int i = 0; i < nbrowsed; i++)
		if (!strcmp(browsed[i], p))
			return i;
	return MAX_BROWSED;
}

static int by_place(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	int gx = pic_group(x), gy = pic_group(y);
	if (gx != gy)
		return gx - gy;
	if (gx == G_FIRST)
		return our_index(x) - our_index(y);
	if (gx == G_BROWSED)
		return browsed_rank(x) - browsed_rank(y);
	char lx[256];
	snprintf(lx, sizeof lx, "%s", pic_label(x));
	return strcoll(lx, pic_label(y));
}

static void fill_pics(const char *current)
{
	static char labels[MAX_PICS][256];
	const char *items[MAX_PICS], *icons[MAX_PICS];
	items[0] = _("(None)");
	icons[0] = "edit-delete";   /* (the red X: edit-clear is the plain one now) */
	int sel = 0;
	for (int i = 1; i < npics; i++) {
		snprintf(labels[i], sizeof labels[i], "%s", pic_label(pics[i]));
		items[i] = labels[i];
		int g = pic_group(pics[i]);
		icons[i] = g == G_SHOW ? "folder-pictures" : g == G_TILE ? "deskpad-wallpaper-tile" : "image-x-generic";
		if (current && !strcmp(current, pics[i]))
			sel = i;
	}
	ui_set_items(pic_list, items, npics);
	ui_set_item_icons(pic_list, icons, npics);
	pic_list->value = sel;
	ui_list_show(pic_list, sel);
}

/* the pictures chosen with Browse... before, from deskpad.conf (paths split by |) */
static void browsed_load(Config *c)
{
	nbrowsed = 0;
	char list[MAX_BROWSED * 1024];
	snprintf(list, sizeof list, "%s", config_get(c, "desktop", "browsed", ""));
	for (char *save = NULL, *t = strtok_r(list, "|", &save); t && nbrowsed < MAX_BROWSED; t = strtok_r(NULL, "|", &save))
		if (*t == '/')
			snprintf(browsed[nbrowsed++], sizeof browsed[0], "%s", t);
}

/* a picture from elsewhere used: first among them (the oldest goes past five) */
static void browsed_note(const char *p)
{
	if (!*p || p[0] != '/' || strchr(p, '|') || strlen(p) >= sizeof browsed[0] || our_index(p) != -1)
		return;
	int at = browsed_rank(p);
	if (at == MAX_BROWSED)
		at = nbrowsed < MAX_BROWSED ? nbrowsed++ : MAX_BROWSED - 1;
	memmove(browsed[1], browsed[0], sizeof browsed[0] * (size_t)at);
	snprintf(browsed[0], sizeof browsed[0], "%s", p);
}

static void load_pics(const char *current)
{
	for (int i = 1; i < npics; i++)
		free(pics[i]);
	npics = 1;
	pics[0] = NULL;
	add_pic(SHOW);
	scan(image_wallpaper_dir(), 1);   /* (Deskpad's own and its Tiles: the rest is one Browse... away) */
	for (int i = 0; i < nbrowsed; i++)
		if (access(browsed[i], R_OK) == 0)
			add_pic(browsed[i]);
	if (!is_show(current) && access(current, R_OK) == 0)   /* (the desktop's own, though none of those: what's there is what's shown) */
		add_pic(current);
	qsort(pics + 1, (size_t)npics - 1, sizeof *pics, by_place);
	fill_pics(current);
}

/* what there is to choose from for the slide show: Deskpad's pictures (all of them in it, till it's been set up once)
   and the last ones used from elsewhere; no tiles, which are made to repeat */
static void slides_offer(void)
{
	for (int i = 1; i < npics; i++) {
		int g = pic_group(pics[i]);
		if (g == G_FIRST || g == G_PICTURE || g == G_BROWSED)
			slides_add(&slides, pics[i], !slides.listed && g != G_BROWSED);
	}
}

static RGB chosen_color(void)
{
	unsigned r, g, b;
	if (sscanf(color_e->text, "#%2x%2x%2x", &r, &g, &b) == 3)
		return (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b};
	return C_DESKTOP;
}

/* a picture shrunk from sw x sh to dw x dh, by halves first: bilinear filtering of a big shrink reads only four
   pixels for each one made, and a fine pattern (Linen's weave) comes out as stripes that aren't in it; a halving
   reads exactly the four it stands for */
static Pixmap shrink(Display *dpy, Pixmap src_pm, int sw, int sh, int dw, int dh)
{
	XRenderPictFormat *fmt = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy)));
	unsigned depth = (unsigned)DefaultDepth(dpy, DefaultScreen(dpy));
	Pixmap cur = src_pm;
	int cw = sw, ch = sh;
	for (;;) {
		int half = cw >= 2 * dw && ch >= 2 * dh;
		int nw = half ? cw / 2 : dw, nh = half ? ch / 2 : dh;
		Pixmap next = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)nw, (unsigned)nh, depth);
		Picture a = XRenderCreatePicture(dpy, cur, fmt, 0, NULL), b = XRenderCreatePicture(dpy, next, fmt, 0, NULL);
		XTransform t = {{{XDoubleToFixed((double)cw / nw), 0, 0}, {0, XDoubleToFixed((double)ch / nh), 0},
		                 {0, 0, XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy, a, &t);
		XRenderSetPictureFilter(dpy, a, FilterBilinear, NULL, 0);
		XRenderComposite(dpy, PictOpSrc, a, None, b, 0, 0, 0, 0, 0, 0, (unsigned)nw, (unsigned)nh);
		XRenderFreePicture(dpy, a);
		XRenderFreePicture(dpy, b);
		if (cur != src_pm)
			XFreePixmap(dpy, cur);
		cur = next, cw = nw, ch = nh;
		if (!half)
			return cur;
	}
}

/* the slide to stand for them all: the one that's on the desktop, else the first */
static const char *slide_there(char *out, size_t n)
{
	int first = -1, is = slides_current(ui_display(), out, n);
	for (int i = 0; i < slides.n; i++)
		if (slides.in[i]) {
			if (is && !strcmp(slides.path[i], out))
				return out;
			if (first < 0 && access(slides.path[i], R_OK) == 0)
				first = i;
		}
	return first < 0 ? "" : slides.path[first];
}

static void draw_bg_preview(Widget *wd, Surface *s)
{
	int sx, sy, swid, shei;
	monitor_case(wd, s, &sx, &sy, &swid, &shei);
	int scr_w, scr_h;
	ui_screen_size(&scr_w, &scr_h);
	Display *dpy = ui_display();
	char slide[PATH_MAX];
	const char *pic = pic_list->value > 0 && pic_list->value < npics ? pics[pic_list->value] : "";
	if (is_show(pic))
		pic = slide_there(slide, sizeof slide);
	RGB c = chosen_color();
	int pw = dpw(sx, swid), ph = dpw(sy, shei);   /* (the screen's pixels, both sides) */
	char key[PATH_MAX + 100];
	snprintf(key, sizeof key, "%s|%d|%02x%02x%02x|%dx%d|%dx%d", pic, fit_c->value, c.r, c.g, c.b, scr_w, scr_h, pw, ph);
	if (!preview_pm || strcmp(key, preview_key)) {
		/* (the desktop at the screen's size, as Deskpad draws it, then shrunk: kept shrunk) */
		if (preview_pm)
			XFreePixmap(dpy, preview_pm);
		Pixmap big = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)dpx(scr_w), (unsigned)dpx(scr_h),
		                           (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
		draw_scratch_begin();   /* (the redraw's clip is in the window's coordinates, not the pixmap's) */
		fill(big, 0, 0, scr_w, scr_h, c);
		draw_scratch_end();
		if (*pic)   /* (on each monitor, in its shape, as Deskpad does) */
			image_draw_desktop(dpy, big, pic, fit_c->value, dpx(scr_w), dpx(scr_h));
		preview_pm = shrink(dpy, big, dpx(scr_w), dpx(scr_h), pw, ph);
		XFreePixmap(dpy, big);
		snprintf(preview_key, sizeof preview_key, "%s", key);
	}
	XRenderPictFormat *fmt = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy)));
	Picture src = XRenderCreatePicture(dpy, preview_pm, fmt, 0, NULL);
	if (s->mirror)   /* (a window laid out right to left: the desktop the right way round, as it will be) */
		draw_flipped(s, src, dpx(sx), dpx(sy), pw, ph);
	else
		XRenderComposite(dpy, PictOpSrc, src, None, s->pic, 0, 0, 0, 0, dpx(sx), dpx(sy), (unsigned)pw, (unsigned)ph);
	XRenderFreePicture(dpy, src);
}

static void pic_picked(Widget *w);
static void slides_set_up(void);

static void bg_touched(Widget *w)
{
	(void)w;
	bg_changed = 1;
	ui_damage(bg_preview);
	ui_sheet_changed(sheet);
}

/* the slide show's window closed with OK: it's what is chosen, when there's anything in it */
static void slides_set_up(void)
{
	if (!sheet)
		return;
	slides_touched = 1;
	int k = slides_shown(&slides) > 0, now = pic_list->value;
	for (int i = 1; i < npics; i++)
		if (k && is_show(pics[i]) && now != i) {
			pic_list->value = i;
			ui_list_show(pic_list, i);
			pic_picked(pic_list);
			return;
		}
	bg_touched(pic_list);
}

static void slideshow_clicked(Widget *w)
{
	(void)w;
	slideshow_open(sheet->win, &slides, slides_set_up);
}

/* a picture chosen: a tile (Deskpad's Tiles, or any picture in a folder called that) repeats across the screen */
static void pic_picked(Widget *w)
{
	const char *pic = w->value > 0 && w->value < npics ? pics[w->value] : "";
	if (is_show(pic) && slides_shown(&slides) < 1)   /* (nothing in it yet) */
		slideshow_open(sheet->win, &slides, slides_set_up);
	int tile = strcasestr(pic, "/tiles/") != NULL, was_tile = fit_c->value >= 0 && !strcmp(image_fits[fit_c->value], "tile");
	if (*pic && tile != was_tile) {   /* (a tile repeats; a picture after one fills the screen again) */
		for (int i = 0; i < 5; i++)
			if (!strcmp(image_fits[i], tile ? "tile" : "fill"))
				fit_c->value = i;
		ui_damage(fit_c);
	}
	bg_touched(w);
}

static void color_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < NCOLORS) {
		char t[16];
		snprintf(t, sizeof t, "#%02x%02x%02x", colors[w->value].c.r, colors[w->value].c.g, colors[w->value].c.b);
		ui_set_text(color_e, t);
		ui_damage(color_e);
	}
	bg_touched(w);
}

static int color_named(const char *t)   /* (which of the list's names a color typed has; else Other) */
{
	unsigned r, g, b;
	if (sscanf(t, "#%2x%2x%2x", &r, &g, &b) == 3)
		for (int i = 0; i < NCOLORS; i++)
			if (colors[i].c.r == r && colors[i].c.g == g && colors[i].c.b == b)
				return i;
	return NCOLORS;
}

static void color_typed(Widget *w)
{
	unsigned r, g, b;
	if (sscanf(w->text, "#%2x%2x%2x", &r, &g, &b) == 3 && strlen(w->text) == 7) {
		color_c->value = color_named(w->text);
		ui_damage(color_c);
		bg_touched(w);
	}
}

/* Browse...: a picture from anywhere */
static void browse_picked(const char *path)
{
	if (!sheet)
		return;
	int at = -1;
	for (int i = 1; i < npics; i++)
		if (!strcmp(pics[i], path))
			at = i;
	if (at < 0 && npics < MAX_PICS) {
		pics[npics] = strdup(path);
		if (pics[npics]) {
			at = npics++;
			fill_pics(pics[at]);
		}
	}
	if (at > 0) {
		pic_list->value = at;
		ui_list_show(pic_list, at);
	}
	bg_touched(pic_list);
}

static void browse_clicked(Widget *w)
{
	(void)w;
	char start[1024] = "";
	if (pic_list->value > 0 && pic_list->value < npics && !is_show(pics[pic_list->value]))
		snprintf(start, sizeof start, "%s", pics[pic_list->value]);
	else
		config_user_dir("PICTURES", "Pictures", start, sizeof start);
	file_browse(sheet->win, start, image_exts, "image-x-generic", browse_picked);
}

static Widget *on_bg(Widget *w)
{
	ui_on_page(w, sheet->tabs, bg_tab);
	return w;
}

/* Customize Desktop (Windows XP's Desktop Items): which icons the desktop has, and how they're kept; saved at
   once, and the desktop told */
static UiWindow *cust_w;
static Widget *cust_docs, *cust_comp, *cust_trash, *cust_icons, *cust_auto, *cust_grid;

static void cust_gone(UiWindow *uw)
{
	(void)uw;
	cust_w = NULL;
}

static void cust_ok(Widget *w)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set_bool(c, "desktop", "show_documents", cust_docs->value);
	config_set_bool(c, "desktop", "show_computer", cust_comp->value);
	config_set_bool(c, "desktop", "show_trash", cust_trash->value);
	config_set_bool(c, "desktop", "icons", cust_icons->value);
	config_set_bool(c, "desktop", "auto_arrange", cust_auto->value);
	config_set_bool(c, "desktop", "align_to_grid", cust_grid->value);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	Display *d = ui_display();   /* (the desktop: to look again) */
	Atom me = XInternAtom(d, "_DESKPAD_DESKTOP", False);
	Window desk = XGetSelectionOwner(d, me);
	if (desk) {
		XClientMessageEvent m = {.type = ClientMessage, .window = desk, .message_type = me, .format = 32};
		XSendEvent(d, desk, False, NoEventMask, (XEvent *)&m);
		XFlush(d);
	}
	ui_close(w->win);
}

static void cust_cancel(Widget *w)
{
	ui_close(w->win);
}

static void customize_clicked(Widget *w)
{
	(void)w;
	if (cust_w) {
		XRaiseWindow(ui_display(), cust_w->xwin);
		return;
	}
	int W = 330, H = 270;
	cust_w = ui_window(_("Desktop Items"), W, H, 1);
	if (!cust_w)
		return;
	cust_w->on_destroy = cust_gone;
	XSetTransientForHint(ui_display(), cust_w->xwin, sheet->win->xwin);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	ui_add(cust_w, UI_GROUP, 12, 8, W - 24, 100, _("Desktop icons"));
	cust_docs = ui_add(cust_w, UI_CHECK, 24, 30, W - 48, 18, _("My Documents"));
	cust_comp = ui_add(cust_w, UI_CHECK, 24, 52, W - 48, 18, _("My Computer"));
	cust_trash = ui_add(cust_w, UI_CHECK, 24, 74, W - 48, 18, _("Recycle Bin"));
	ui_add(cust_w, UI_GROUP, 12, 118, W - 24, 100, _("Arrangement"));
	cust_icons = ui_add(cust_w, UI_CHECK, 24, 140, W - 48, 18, _("Show Desktop Icons"));
	cust_auto = ui_add(cust_w, UI_CHECK, 24, 162, W - 48, 18, _("Auto Arrange"));
	cust_grid = ui_add(cust_w, UI_CHECK, 24, 184, W - 48, 18, _("Align to Grid"));
	cust_docs->value = config_bool(c, "desktop", "show_documents", 1);
	cust_comp->value = config_bool(c, "desktop", "show_computer", 1);
	cust_trash->value = config_bool(c, "desktop", "show_trash", 1);
	cust_icons->value = config_bool(c, "desktop", "icons", 1);
	cust_auto->value = config_bool(c, "desktop", "auto_arrange", 0);
	cust_grid->value = config_bool(c, "desktop", "align_to_grid", 1);
	config_free(c);
	Widget *ok = ui_add(cust_w, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = cust_ok;
	Widget *cn = ui_add(cust_w, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	cn->is_cancel = 1;
	cn->on_change = cust_cancel;
	ui_show(cust_w);
}

void background_page_add(UiSheet *s, int tab)
{
	sheet = s, bg_tab = tab;
	UiWindow *uw = sheet->win;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	bg_preview = on_bg(ui_add(uw, UI_CUSTOM, px, py + 2, pw, 126, ""));
	bg_preview->draw = draw_bg_preview;
	const char *const fits[] = {_("Fill"), _("Fit"), _("Center"), _("Tile"), _("Stretch")};
	int rc = ui_text_w(_("Browse..."), 0) + 16;   /* (the column beside the list: as wide as its words need) */
	for (int i = 0; i < 5; i++)
		rc = ui_text_w(fits[i], 0) + 24 > rc ? ui_text_w(fits[i], 0) + 24 : rc;
	rc = rc < 86 ? 86 : rc;
	on_bg(ui_add(uw, UI_LABEL, px, py + 136, pw, 16, _("Select a background picture:")));
	pic_list = on_bg(ui_add(uw, UI_LIST, px, py + 154, pw - rc - 10, ph - 154 - 62 - 32, ""));
	pic_list->view = UI_VIEW_LIST;
	pic_list->on_change = pic_picked;
	Widget *b = on_bg(ui_add(uw, UI_BUTTON, px + pw - rc, py + 154, rc, 23, _("Browse...")));
	b->on_change = browse_clicked;
	on_bg(ui_add(uw, UI_LABEL, px + pw - rc, py + 188, rc, 16, _("Picture:")));
	fit_c = on_bg(ui_add(uw, UI_COMBO, px + pw - rc, py + 206, rc, 21, ""));
	ui_set_items(fit_c, fits, 5);
	fit_c->value = 0;
	for (int i = 0; i < 5; i++)
		if (!strcmp(config_get(c, "desktop", "fit", "fill"), image_fits[i]))
			fit_c->value = i;
	fit_c->on_change = bg_touched;
	int y = py + ph - 54;
	Widget *cust = on_bg(ui_add(uw, UI_BUTTON, px, y - 32, 190, 23, _("Customize Desktop...")));
	cust->on_change = customize_clicked;
	int sw = ui_text_w(_("Slide Show..."), 0) + 20;
	Widget *show = on_bg(ui_add(uw, UI_BUTTON, px + 196, y - 32, sw < 90 ? 90 : sw > pw - 196 ? pw - 196 : sw, 23, _("Slide Show...")));
	show->on_change = slideshow_clicked;
	int lw = font_width(ui_font(0), _("Desktop color:"), -1) + 8;   /* (as long as the language makes it) */
	on_bg(ui_add(uw, UI_LABEL, px, y + 4, lw, 16, _("Desktop color:")));
	const char *names[NCOLORS + 1];
	for (int i = 0; i < NCOLORS; i++)
		names[i] = _(colors[i].name);
	names[NCOLORS] = _("Other (type it)");
	int ew = 86, cw = 0;   /* (the typed colour's box narrower where the names need the room) */
	for (int i = 0; i <= NCOLORS; i++)
		cw = ui_text_w(names[i], 0) + 24 > cw ? ui_text_w(names[i], 0) + 24 : cw;
	if (cw > pw - lw - 10 - ew)
		ew = pw - lw - 10 - cw < 60 ? 60 : pw - lw - 10 - cw;
	color_c = on_bg(ui_add(uw, UI_COMBO, px + lw, y, pw - lw - 10 - ew, 21, ""));
	ui_set_items(color_c, names, NCOLORS + 1);
	const char *col = config_get(c, "desktop", "color", "#3a6ea5");
	color_e = on_bg(ui_add(uw, UI_EDIT, px + pw - ew, y, ew, 21, col));
	color_c->value = color_named(col);
	color_c->on_change = color_chosen;
	color_e->on_change = color_typed;
	on_bg(ui_add(uw, UI_LABEL, px, y + 30, pw, 16, _("The color shows around a picture that doesn't fill the screen.")));
	browsed_load(c);
	const char *now = config_get(c, "desktop", "wallpaper", image_default_wallpaper());   /* (none set: Geometry) */
	if (access(now, R_OK) == 0)
		browsed_note(now);   /* (one from elsewhere, from before the list was kept: kept among them) */
	slides_free(&slides);
	slides_load(&slides, c);
	slides_touched = 0;
	load_pics(slides.on ? SHOW : now);
	slides_offer();
	config_free(c);
	bg_changed = 0;
}

void background_apply(void)
{
	if (!bg_changed)
		return;
	bg_changed = 0;
	char path[1024], col[16];
	RGB c = chosen_color();
	snprintf(col, sizeof col, "#%02x%02x%02x", c.r, c.g, c.b);
	Config *cf = cpl_deskpad_config(path, sizeof path);
	const char *pic = pic_list->value > 0 && pic_list->value < npics ? pics[pic_list->value] : "";
	slides.on = is_show(pic);
	slides_set(&slides, cf);
	if (!slides.on) {   /* (a slide show leaves it: it's there again once that's over) */
		config_set(cf, "desktop", "wallpaper", pic);
		browsed_note(pic);
	}
	char list[MAX_BROWSED * 1025] = "";
	for (int i = 0; i < nbrowsed; i++) {
		size_t len = strlen(list);
		snprintf(list + len, sizeof list - len, "%s%s", i ? "|" : "", browsed[i]);
	}
	config_set(cf, "desktop", "browsed", list);
	config_set(cf, "desktop", "fit", image_fits[fit_c->value >= 0 && fit_c->value < 5 ? fit_c->value : 0]);
	config_set(cf, "desktop", "color", col);
	int ok = config_save(cf, path) == 0;
	config_free(cf);
	if (slides.on || slides_touched)
		ok &= slides_save_list(&slides) == 0;
	slides_touched = 0;
	if (!ok)
		ui_message(_("Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	ui_deskpad_command("reload");
}

/* ======================= Screen Saver ======================= */

static const char *const savers[] = {"none", "blank", "starfield", "mystify", "marquee", "logo"};
static const char *const saver_names[] = {N_("(None)"), N_("Blank"), N_("Starfield"), N_("Mystify"), N_("Marquee"),
                                          N_("Deskpad Logo")};
#define NSAVERS 6
static Widget *ss_preview, *saver_c, *wait_c, *pass_c, *sleep_c, *settings_b, *preview_b, *lock_c, *lock_b;
static char lock_pic[1024];   /* (the lock screen's own picture) */
static const char *const lock_bgs[] = {"desktop", "color", "picture"};
static int ss_changed;
static Window preview_win;
static pid_t preview_pid, full_pid;   /* (the little one; Preview's, on the whole screen) */
static char marquee[256];
static const int waits[] = {1, 2, 3, 5, 10, 15, 20, 25, 30, 45, 60, 120};
#define NWAITS 12

static void stop_preview(void)
{
	if (preview_pid > 0) {
		kill(preview_pid, SIGTERM);
		while (waitpid(preview_pid, NULL, 0) < 0 && errno == EINTR)
			;
	}
	preview_pid = 0;
}

/* the screen saver running in the monitor: deskpad-lock --preview, in a window of ours over its screen */
static void start_preview(void)
{
	stop_preview();
	if (!preview_win || !sheet || sheet->tabs->value != ss_tab)
		return;
	int v = saver_c->value;
	if (v <= 0) {
		XClearWindow(ui_display(), preview_win);
		return;
	}
	char id[32];
	snprintf(id, sizeof id, "%lu", (unsigned long)preview_win);
	pid_t pid = fork();
	if (pid == 0) {
		setenv("DESKPAD_MARQUEE", marquee, 1);
		execlp("deskpad-lock", "deskpad-lock", "--preview", savers[v], id, (char *)NULL);
		_exit(127);
	}
	preview_pid = pid > 0 ? pid : 0;
}

/* the preview's window shows with its page only (it's a window: the other pages would have it on top) */
static void preview_sync(void)
{
	Display *dpy = ui_display();
	int shown = sheet && sheet->tabs->value == ss_tab;
	if (!preview_win)
		return;
	if (shown) {
		XMapWindow(dpy, preview_win);
		if (!preview_pid && !full_pid && saver_c->value > 0)
			start_preview();
	} else {
		XUnmapWindow(dpy, preview_win);
		stop_preview();
	}
}

static UiCallback tabs_was;

static void tab_changed(Widget *w)
{
	if (tabs_was)
		tabs_was(w);
	preview_sync();
}

static void draw_ss_preview(Widget *wd, Surface *s)
{
	int sx, sy, sw, sh;
	monitor_case(wd, s, &sx, &sy, &sw, &sh);
	fill(s->pm, sx, sy, sw, sh, (RGB){0, 0, 0});
	if (!preview_win) {
		Display *dpy = ui_display();
		XSetWindowAttributes a = {.background_pixel = BlackPixel(dpy, DefaultScreen(dpy))};
		int px = dpx(sx);   /* (a window laid out right to left: as far from its right) */
		if (wd->win->buf.mirror)
			px = dpx(wd->win->w) - px - dpw(sx, sw);
		preview_win = XCreateWindow(dpy, wd->win->xwin, px, dpx(sy), (unsigned)dpw(sx, sw), (unsigned)dpw(sy, sh), 0,
		                            CopyFromParent,
		                            InputOutput, CopyFromParent, CWBackPixel, &a);
	}
	preview_sync();
}

static void ss_touched(Widget *w)
{
	(void)w;
	ss_changed = 1;
	settings_b->disabled = saver_c->value != 4;   /* (the marquee's text) */
	preview_b->disabled = saver_c->value <= 0;
	if (lock_b)
		lock_b->disabled = lock_c->value != 2;
	pass_c->disabled = wait_c->disabled = saver_c->value <= 0;
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static void saver_chosen(Widget *w)
{
	ss_touched(w);
	start_preview();
}

/* Preview: the screen saver on the whole screen, until the mouse moves; then the little one again */
static void full_done(void *arg)
{
	(void)arg;
	if (full_pid > 0 && waitpid(full_pid, NULL, WNOHANG) == 0) {
		ui_timer(300, full_done, NULL);
		return;
	}
	full_pid = 0;
	preview_sync();
}

static void preview_clicked(Widget *w)
{
	(void)w;
	int v = saver_c->value;
	if (v <= 0 || full_pid)
		return;
	stop_preview();
	pid_t pid = fork();
	if (pid == 0) {
		setenv("DESKPAD_MARQUEE", marquee, 1);
		execlp("deskpad-lock", "deskpad-lock", "--saver", savers[v], "--no-password", (char *)NULL);
		_exit(127);
	}
	full_pid = pid > 0 ? pid : 0;
	ui_timer(300, full_done, NULL);
}

/* Settings...: the marquee's text */
static UiWindow *mq;
static Widget *mq_e;

static void mq_gone(UiWindow *uw)
{
	(void)uw;
	mq = NULL;
}

static void mq_ok(Widget *w)
{
	(void)w;
	snprintf(marquee, sizeof marquee, "%.255s", mq_e->text);
	ss_touched(saver_c);
	start_preview();
	ui_close(mq);
}

static void mq_cancel(Widget *w)
{
	(void)w;
	ui_close(mq);
}

static void settings_clicked(Widget *w)
{
	(void)w;
	if (mq) {
		XRaiseWindow(ui_display(), mq->xwin);
		return;
	}
	mq = ui_window(_("Marquee Setup"), 340, 110, 1);
	if (!mq)
		return;
	mq->on_destroy = mq_gone;
	ui_add(mq, UI_LABEL, 12, 16, 50, 16, _("Text:"));
	mq_e = ui_add(mq, UI_EDIT, 64, 12, 340 - 76, 21, marquee);
	Widget *ok = ui_add(mq, UI_BUTTON, 340 - 12 - 75 - 6 - 75, 110 - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = mq_ok;
	Widget *c = ui_add(mq, UI_BUTTON, 340 - 12 - 75, 110 - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = mq_cancel;
	mq->focus = mq_e;
	XSetTransientForHint(ui_display(), mq->xwin, sheet->win->xwin);
	ui_show(mq);
}

static void power_clicked(Widget *w)
{
	(void)w;
	power_applet_open();
}

/* the lock screen's background: the desktop's, its colour alone, or a picture of its own */
static void lock_picked(const char *path)
{
	if (!sheet)
		return;
	snprintf(lock_pic, sizeof lock_pic, "%s", path);
	lock_c->value = 2;
	ss_touched(lock_c);
}

static void lock_browse(Widget *w)
{
	(void)w;
	char start[1024] = "";
	if (*lock_pic)
		snprintf(start, sizeof start, "%s", lock_pic);
	else
		config_user_dir("PICTURES", "Pictures", start, sizeof start);
	file_browse(sheet->win, start, image_exts, "image-x-generic", lock_picked);
}

static void lock_chosen(Widget *w)
{
	ss_touched(w);
	if (lock_c->value == 2 && !*lock_pic)   /* (a picture: which one) */
		lock_browse(w);
}

static Widget *on_ss(Widget *w)
{
	ui_on_page(w, sheet->tabs, ss_tab);
	return w;
}

/* (what the page's wrapped lines add to its height in languages whose words need them) */
static void ss_heights(int pw, int *lock_h, int *note_h, int *power_w)
{
	*power_w = ui_text_w(_("Power..."), 0) + 16;
	*power_w = *power_w < 86 ? 86 : *power_w;
	*lock_h = ui_check_h(_("Lock the computer when it goes to stand by or hibernates"), pw - 24);
	*note_h = ui_label_h(_("To change when the monitor turns off and the computer stands by, click Power."),
	                     pw - 24 - *power_w - 8);
	*note_h = *note_h < 36 ? 36 : *note_h;
}

int screensaver_page_more(int pw)
{
	int lh, nh, bw;
	ss_heights(pw, &lh, &nh, &bw);
	return lh - 18 + nh - 36;
}

void screensaver_page_add(UiSheet *s, int tab)
{
	sheet = s, ss_tab = tab;
	UiWindow *uw = sheet->win;
	tabs_was = sheet->tabs->on_change;
	sheet->tabs->on_change = tab_changed;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	ss_preview = on_ss(ui_add(uw, UI_CUSTOM, px, py + 2, pw, 126, ""));
	ss_preview->draw = draw_ss_preview;
	int lock_h, note_h, power_w;
	ss_heights(pw, &lock_h, &note_h, &power_w);
	int dy = lock_h - 18;
	on_ss(ui_add(uw, UI_GROUP, px, py + 136, pw, 146 + dy, _("Screen Saver")));
	int sbw = ui_text_w(_("Settings..."), 0) + 16, pbw = ui_text_w(_("Preview"), 0) + 16;
	sbw = sbw < 86 ? 86 : sbw, pbw = pbw < 86 ? 86 : pbw;
	saver_c = on_ss(ui_add(uw, UI_COMBO, px + 12, py + 158, pw - 24 - pbw - 6 - sbw - 6, 21, ""));
	const char *names[NSAVERS];
	for (int i = 0; i < NSAVERS; i++)
		names[i] = _(saver_names[i]);
	ui_set_items(saver_c, names, NSAVERS);
	saver_c->value = 0;
	for (int i = 0; i < NSAVERS; i++)
		if (!strcmp(config_get(c, "screensaver", "name", "none"), savers[i]))
			saver_c->value = i;
	saver_c->on_change = saver_chosen;
	settings_b = on_ss(ui_add(uw, UI_BUTTON, px + pw - 12 - pbw - 6 - sbw, py + 157, sbw, 23, _("Settings...")));
	settings_b->on_change = settings_clicked;
	preview_b = on_ss(ui_add(uw, UI_BUTTON, px + pw - 12 - pbw, py + 157, pbw, 23, _("Preview")));
	preview_b->on_change = preview_clicked;
	int lw = font_width(ui_font(0), _("Wait:"), -1) + 8;
	on_ss(ui_add(uw, UI_LABEL, px + 12, py + 194, lw, 16, _("Wait:")));
	wait_c = on_ss(ui_add(uw, UI_COMBO, px + 12 + lw, py + 190, 120, 21, ""));
	char wn[NWAITS][32];
	const char *wl[NWAITS];
	for (int i = 0; i < NWAITS; i++) {
		snprintf(wn[i], sizeof wn[i], P_("%d minute", "%d minutes", waits[i]), waits[i]);
		wl[i] = wn[i];
	}
	ui_set_items(wait_c, wl, NWAITS);
	int wait = config_int(c, "screensaver", "wait_minutes", 10);
	wait_c->value = 4;
	for (int i = 0; i < NWAITS; i++)
		if (waits[i] == wait)
			wait_c->value = i;
	wait_c->on_change = ss_touched;
	/* (nearer the box where the words need it) */
	const char *pass_t = _("Password protected");
	int gap = 16, short_by = ui_text_w(pass_t, 0) + 19 - (pw - 24 - lw - 120 - gap);
	gap -= short_by > 0 ? (short_by < 8 ? short_by : 8) : 0;
	pass_c = on_ss(ui_add(uw, UI_CHECK, px + 12 + lw + 120 + gap, py + 192, pw - 24 - lw - 120 - gap, 18, pass_t));
	pass_c->value = config_bool(c, "screensaver", "password", 0);
	pass_c->on_change = ss_touched;
	sleep_c = on_ss(ui_add(uw, UI_CHECK, px + 12, py + 222, pw - 24, lock_h,
	                       _("Lock the computer when it goes to stand by or hibernates")));
	sleep_c->value = config_bool(c, "screensaver", "lock_on_sleep", 1);
	sleep_c->on_change = ss_touched;
	int llw = font_width(ui_font(0), _("Lock screen:"), -1) + 8, bbw = ui_text_w(_("Browse..."), 0) + 16;
	bbw = bbw < 86 ? 86 : bbw;
	const char *ln[3] = {_("Same as the desktop"), _("Background colour only"), _("A picture of its own")};
	int need = 0;   /* (Browse... narrower, down to its words, where the choices need the room) */
	for (int i = 0; i < 3; i++)
		need = ui_text_w(ln[i], 0) + 24 > need ? ui_text_w(ln[i], 0) + 24 : need;
	int lock_short = need - (pw - 24 - llw - 6 - bbw), least = ui_text_w(_("Browse..."), 0) + 16;
	if (lock_short > 0)
		bbw = bbw - lock_short > least ? bbw - lock_short : least;
	on_ss(ui_add(uw, UI_LABEL, px + 12, py + 254 + dy, llw, 16, _("Lock screen:")));
	lock_c = on_ss(ui_add(uw, UI_COMBO, px + 12 + llw, py + 250 + dy, pw - 24 - llw - 6 - bbw, 21, ""));
	ui_set_items(lock_c, ln, 3);
	lock_c->value = 0;
	for (int i = 0; i < 3; i++)
		if (!strcmp(config_get(c, "lockscreen", "background", "desktop"), lock_bgs[i]))
			lock_c->value = i;
	snprintf(lock_pic, sizeof lock_pic, "%s", config_get(c, "lockscreen", "picture", ""));
	if (lock_c->value == 2 && !*lock_pic)
		lock_c->value = 0;
	lock_c->on_change = lock_chosen;
	lock_b = on_ss(ui_add(uw, UI_BUTTON, px + pw - 12 - bbw, py + 249 + dy, bbw, 23, _("Browse...")));
	lock_b->on_change = lock_browse;
	on_ss(ui_add(uw, UI_GROUP, px, py + 292 + dy, pw, 64 + note_h - 36, _("Monitor power")));
	on_ss(ui_add(uw, UI_LABEL, px + 12, py + 312 + dy, pw - 24 - power_w - 8, note_h,
	             _("To change when the monitor turns off and the computer stands by, click Power.")));
	Widget *pb = on_ss(ui_add(uw, UI_BUTTON, px + pw - 12 - power_w, py + 317 + dy + (note_h - 36) / 2, power_w, 23,
	                          _("Power...")));
	pb->on_change = power_clicked;
	snprintf(marquee, sizeof marquee, "%s", config_get(c, "screensaver", "marquee_text", "Deskpad"));
	config_free(c);
	ss_touched(saver_c);
	ss_changed = 0;
}

void screensaver_apply(void)
{
	if (!ss_changed)
		return;
	ss_changed = 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "screensaver", "name", savers[saver_c->value >= 0 && saver_c->value < NSAVERS ? saver_c->value : 0]);
	config_set_int(c, "screensaver", "wait_minutes", waits[wait_c->value >= 0 && wait_c->value < NWAITS ? wait_c->value : 4]);
	config_set_bool(c, "screensaver", "password", pass_c->value);
	config_set_bool(c, "screensaver", "lock_on_sleep", sleep_c->value);
	config_set(c, "screensaver", "marquee_text", marquee);
	config_set(c, "lockscreen", "background", lock_bgs[lock_c->value >= 0 && lock_c->value < 3 ? lock_c->value : 0]);
	config_set(c, "lockscreen", "picture", lock_pic);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	ui_deskpad_command("reload");
}

void desktop_pages_forget(void)
{
	if (cust_w)
		ui_close(cust_w);
	slideshow_close();
	slides_free(&slides);
	stop_preview();
	ui_timer_cancel(full_done, NULL);
	if (full_pid > 0) {
		kill(full_pid, SIGTERM);
		while (waitpid(full_pid, NULL, 0) < 0 && errno == EINTR)
			;
	}
	full_pid = 0;
	file_browse_close(sheet ? sheet->win : NULL);
	if (mq)
		ui_close(mq);
	if (preview_pm)
		XFreePixmap(ui_display(), preview_pm);
	preview_pm = None;
	preview_win = None;   /* (it went with the sheet's window) */
	tabs_was = NULL;
	for (int i = 1; i < npics; i++)
		free(pics[i]);
	npics = 0;
	sheet = NULL;
}

/* ======================= Effects ======================= */

/* as Windows 2000's Effects tab: menus fading in or unrolling, and (as Windows XP added) their shadows; no
   compositor needed (common/effects.c) */
static Widget *fx_anim, *fx_kind, *fx_shadow, *fx_cues;
static int fx_changed;

static void fx_touched(Widget *w)
{
	(void)w;
	fx_kind->disabled = !fx_anim->value;
	ui_damage(fx_kind);
	fx_changed = 1;
	ui_sheet_changed(sheet);
}

void effects_page_add(UiSheet *s, int tab)
{
	sheet = s;
	UiWindow *uw = s->win;
	int px, py, pw, ph;
	ui_sheet_page_rect(s, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	char a[16];   /* (a copy: the config's strings go with it) */
	snprintf(a, sizeof a, "%s", config_get(c, "effects", "menu_animation", "fade"));
	int shadow = config_bool(c, "effects", "menu_shadow", 1), cues = config_bool(c, "effects", "hide_keyboard_cues", 1);
	config_free(c);
	/* (Windows 2000's last one: the access keys' underlines hidden until Alt's pressed; programs read it as they
	   start) */
	const char *cues_t = _("Hide keyboard navigation indicators until I use the Alt key");
	int cues_h = ui_check_h(cues_t, pw - 24);
	Widget *g = ui_add(uw, UI_GROUP, px, py, pw, 104 + 4 + cues_h, _("Visual effects"));
	fx_anim = ui_add(uw, UI_CHECK, px + 12, py + 22, pw - 24, 18, _("Use transition effects for menus"));
	fx_anim->value = strcmp(a, "none") != 0;
	fx_kind = ui_add(uw, UI_COMBO, px + 30, py + 44, 150, 21, "");
	const char *const kinds[] = {_("Fade effect"), _("Scroll effect")};
	ui_set_items(fx_kind, kinds, 2);
	fx_kind->value = !strcmp(a, "scroll") ? 1 : 0;
	fx_kind->disabled = !fx_anim->value;
	fx_shadow = ui_add(uw, UI_CHECK, px + 12, py + 74, pw - 24, 18, _("Show shadows under menus"));
	fx_shadow->value = shadow;
	fx_cues = ui_add(uw, UI_CHECK, px + 12, py + 96, pw - 24, cues_h, cues_t);
	fx_cues->value = cues;
	fx_anim->on_change = fx_kind->on_change = fx_shadow->on_change = fx_cues->on_change = fx_touched;
	Widget *note = ui_add(uw, UI_LABEL, px, py + 116 + 4 + cues_h, pw, 44,
	                      _("Deskpad draws these without a compositor, so full-screen games and videos go straight to "
	                        "the screen as before."));
	Widget *page[] = {g, fx_anim, fx_kind, fx_shadow, fx_cues, note};
	for (size_t i = 0; i < sizeof page / sizeof *page; i++)
		ui_on_page(page[i], s->tabs, tab);
	fx_changed = 0;
}

void effects_apply(void)
{
	if (!fx_changed)
		return;
	fx_changed = 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "effects", "menu_animation", !fx_anim->value ? "none" : fx_kind->value == 1 ? "scroll" : "fade");
	config_set_bool(c, "effects", "menu_shadow", fx_shadow->value);
	config_set_bool(c, "effects", "hide_keyboard_cues", fx_cues->value);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
}

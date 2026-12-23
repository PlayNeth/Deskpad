/* Picture Viewer, as Windows' picture and fax viewer: one picture, as big as fits (never bigger than it is), its
 * folder's others a click away, in the strip of thumbnails beside it too; zoom (smooth both ways: a smaller copy
 * made with swscale's area filter, so what's shrunk doesn't shimmer), turning, full screen, animations played
 * round and round. JPEGs stand as their camera says (EXIF's orientation). Drag a picture bigger than the window to
 * move it. File, View, Go and Help menus: opening, the pictures opened lately, Properties, the folder's order. */
#define _GNU_SOURCE
#include "media.h"
#include "exif.h"
#include "browse.h"
#include "config.h"
#include "icons.h"
#include "thumbs.h"
#include "version.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#include <libswscale/swscale.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define MENU_H 20
#define BAR_H 34
#define CELL 104                           /* (a thumbnail's place in the strip: 96 pixels and room round it) */
#define STRIP_W (CELL + 4 + UI_SCROLL_W)
#define RECENT 8

static UiWindow *win;
static Widget *menubar, *view, *bar, *strip;
static Media *m;
static int wake_fds[2] = {-1, -1};
typedef struct {
	char *path;
	long long size;
	time_t mtime;
} Pic;
static Pic *pics;                          /* the folder's pictures, in the order chosen */
static int npics, cur = -1;
static char error_text[300];
static int full;

/* settings: [pictures] in deskpad.conf */
enum { SORT_NAME, SORT_SIZE, SORT_TYPE, SORT_DATE, NSORTS };   /* (as Explorer's Arrange by) */
static int thumbs_on = 1, sort_by, sort_desc;
static char recent[RECENT][PATH_MAX];      /* (opened lately, newest first) */
static int nrecent;

/* the picture: the frame as decoded (w x h), and how it's shown */
static uint32_t *orig;
static int ow, oh, gen;          /* (gen: bumped for each frame) */
static int fit = 1, turns;       /* best fit, or zoom; the user's quarter turns clockwise */
static double zoom = 1;
static int pan_x, pan_y, panning, pan_from_x, pan_from_y;
static int frames_seen;          /* (this time round: one only means it's a still) */

/* what's drawn: the frame (or a smaller copy of it) on the server */
static Pixmap pm;
static Picture pic;
static int pm_w, pm_h, pm_gen = -1;
static double pm_zoom;

static const char *const exts[] = {".jpg", ".jpeg", ".jpe", ".jfif", ".png", ".gif", ".bmp", ".webp", ".tif", ".tiff",
                                   ".tga", ".ico", ".pcx", ".ppm", ".pgm", ".pbm", ".pnm", ".xbm", ".xpm", ".jxl", ".avif",
                                   ".heic", ".qoi", ".dds", ".exr", ".hdr", ".sgi", ".psd", NULL};

static int is_picture(const char *name)
{
	const char *dot = strrchr(name, '.');
	if (!dot)
		return 0;
	for (int i = 0; exts[i]; i++)
		if (!strcasecmp(dot, exts[i]))
			return 1;
	return 0;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static const char *ext_of(const char *p)
{
	const char *dot = strrchr(base_name(p), '.');
	return dot ? dot + 1 : "";
}

/* the order chosen (View > Sort By), the names' natural order breaking ties */
static int by_order(const void *a, const void *b)
{
	const Pic *x = a, *y = b;
	int r = sort_by == SORT_TYPE ? strcasecmp(ext_of(x->path), ext_of(y->path)) :
	        sort_by == SORT_SIZE ? (x->size > y->size) - (x->size < y->size) :
	        sort_by == SORT_DATE ? (x->mtime > y->mtime) - (x->mtime < y->mtime) : 0;
	if (!r)
		r = i18n_natural(base_name(x->path), base_name(y->path));
	return sort_desc ? -r : r;
}

/* in the order chosen, the one shown still the one shown */
static void sort_pics(void)
{
	char *now = cur >= 0 ? pics[cur].path : NULL;
	qsort(pics, (size_t)npics, sizeof *pics, by_order);
	for (int i = 0; i < npics; i++)
		if (pics[i].path == now)
			cur = i;
}

static void free_pics(void)
{
	for (int i = 0; i < npics; i++)
		free(pics[i].path);
	free(pics);
	pics = NULL;
	npics = 0, cur = -1;
}

static int add_pic(const char *path)
{
	struct stat st;
	Pic *np = realloc(pics, (size_t)(npics + 1) * sizeof *pics);
	if (!np)
		return -1;
	pics = np;
	int ok = stat(path, &st) == 0;
	pics[npics] = (Pic){strdup(path), ok ? (long long)st.st_size : 0, ok ? st.st_mtime : 0};
	return pics[npics].path ? npics++ : -1;
}

/* the pictures in the same folder, in the order chosen (the one opened among them) */
static void read_folder(const char *path)
{
	free_pics();
	char real[PATH_MAX];
	if (!realpath(path, real))
		snprintf(real, sizeof real, "%s", path);
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", real);
	char *slash = strrchr(dir, '/');
	if (slash)
		*slash = 0;
	DIR *d = slash ? opendir(*dir ? dir : "/") : NULL;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || !is_picture(e->d_name))
			continue;
		char *p;
		if (asprintf(&p, "%s/%s", *dir ? dir : "", e->d_name) < 0)
			break;
		int i = add_pic(p);
		if (i >= 0 && !strcmp(p, real))
			cur = i;
		free(p);
		if (i < 0)
			break;
	}
	if (d)
		closedir(d);
	if (cur < 0)   /* (not a picture by its name, or not readable as a folder: alone) */
		cur = add_pic(real);
	sort_pics();
}

/* ---------- settings, and the pictures opened lately ---------- */

static void save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "pictures", "thumbnails", thumbs_on);
	config_set_int(c, "pictures", "sort", sort_by);
	config_set_bool(c, "pictures", "sort_descending", sort_desc);
	for (int i = 0; i < RECENT; i++) {
		char key[16];
		snprintf(key, sizeof key, "recent.%d", i + 1);
		if (i < nrecent)
			config_set(c, "pictures", key, recent[i]);
		else
			config_unset(c, "pictures", key);
	}
	config_save(c, path);
	config_free(c);
}

static void load_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	thumbs_on = config_bool(c, "pictures", "thumbnails", 1);
	sort_by = config_int(c, "pictures", "sort", SORT_NAME);
	sort_by = sort_by < 0 || sort_by >= NSORTS ? SORT_NAME : sort_by;
	sort_desc = config_bool(c, "pictures", "sort_descending", 0);
	nrecent = 0;
	for (int i = 0; i < RECENT; i++) {
		char key[16];
		snprintf(key, sizeof key, "recent.%d", i + 1);
		const char *v = config_get(c, "pictures", key, "");
		if (*v == '/')
			snprintf(recent[nrecent++], PATH_MAX, "%s", v);
	}
	config_free(c);
}

/* opened: first in the list (once) */
static void recent_add(const char *path)
{
	char real[PATH_MAX];
	if (!realpath(path, real))
		return;
	load_settings();   /* (another window may have opened some since) */
	int at = nrecent < RECENT ? nrecent : RECENT - 1;
	for (int i = 0; i < nrecent; i++)
		if (!strcmp(recent[i], real))
			at = i;
	memmove(recent[1], recent[0], (size_t)at * PATH_MAX);
	snprintf(recent[0], PATH_MAX, "%s", real);
	if (at == nrecent)
		nrecent++;
	save_settings();
}

/* ---------- orientation: EXIF's and the user's turns together ---------- */

/* each orientation's linear part (a b / d e: see common.c's table) */
static const signed char lin[9][4] = {{1, 0, 0, 1}, {1, 0, 0, 1}, {-1, 0, 0, 1}, {-1, 0, 0, -1}, {1, 0, 0, -1},
                                      {0, 1, 1, 0}, {0, 1, -1, 0}, {0, -1, -1, 0}, {0, -1, 1, 0}};

static int orientation(void)
{
	int o = m ? media_info(m)->orient : 1;
	int a = lin[o][0], b = lin[o][1], d = lin[o][2], e = lin[o][3];
	for (int t = 0; t < (turns & 3); t++) {   /* (a quarter turn clockwise: (u, v) of it from (v', -u')) */
		int na = -b, nb = a, nd = -e, ne = d;
		a = na, b = nb, d = nd, e = ne;
	}
	for (int k = 1; k <= 8; k++)
		if (lin[k][0] == a && lin[k][1] == b && lin[k][2] == d && lin[k][3] == e)
			return k;
	return 1;
}

static void shown_size(int *w, int *h)   /* the picture upright, at 100% */
{
	int o = orientation();
	double aspect = m && media_info(m)->aspect > 0 ? media_info(m)->aspect : (double)ow / (oh ? oh : 1);
	int sw = (int)lround(oh * aspect), sh = oh;   /* (non-square pixels: as wide as they look) */
	*w = o >= 5 ? sh : sw, *h = o >= 5 ? sw : sh;
}

static double scale_now(void)
{
	if (!fit)
		return zoom;
	int w, h;
	shown_size(&w, &h);
	if (w <= 0 || h <= 0)
		return 1;
	int vw = view->w - 8, vh = view->h - 8;
	if (vw < 1) vw = 1;
	if (vh < 1) vh = 1;
	double k = fmin((double)vw / w, (double)vh / h);
	return k < 1 ? k : 1;   /* (best fit never enlarges) */
}

/* ---------- drawing ---------- */

static void make_pixmap(double k)
{
	if (pm_gen == gen && fabs(pm_zoom - k) < 1e-9 && pm)
		return;
	if (pic)
		XRenderFreePicture(dpy, pic);
	if (pm)
		XFreePixmap(dpy, pm);
	pm = 0, pic = 0;
	int w = ow, h = oh;
	uint32_t *src = orig, *small = NULL;
	if (k < 1) {   /* (smaller: made here with the area filter, each pixel the average of those it covers) */
		w = (int)lround(ow * k), h = (int)lround(oh * k);
		w = w < 1 ? 1 : w, h = h < 1 ? 1 : h;
		small = malloc((size_t)w * h * 4);
		struct SwsContext *s = small ? sws_getContext(ow, oh, AV_PIX_FMT_BGRA, w, h, AV_PIX_FMT_BGRA, SWS_AREA, NULL, NULL, NULL)
		                             : NULL;
		if (s) {
			const uint8_t *sp[4] = {(uint8_t *)orig};
			int ss[4] = {ow * 4}, ds[4] = {w * 4};
			uint8_t *dp[4] = {(uint8_t *)small};
			sws_scale(s, sp, ss, 0, oh, dp, ds);
			sws_freeContext(s);
			src = small;
		} else {
			free(small);
			small = NULL;
			w = ow, h = oh;
		}
	}
	int scr = DefaultScreen(dpy);
	pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)w, (unsigned)h, (unsigned)DefaultDepth(dpy, scr));
	pic = XRenderCreatePicture(dpy, pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, scr)), 0, NULL);
	XImage *im = XCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr), ZPixmap, 0, (char *)src,
	                          (unsigned)w, (unsigned)h, 32, w * 4);
	if (im) {
		im->byte_order = LSBFirst;
		XPutImage(dpy, pm, plain_gc(), im, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
		im->data = NULL;
		XDestroyImage(im);
	}
	free(small);
	pm_w = w, pm_h = h, pm_gen = gen, pm_zoom = k;
}

static void clamp_pan(int dw, int dh)
{
	int mx = dw > view->w ? (dw - view->w) / 2 : 0, my = dh > view->h ? (dh - view->h) / 2 : 0;
	pan_x = pan_x < -mx ? -mx : pan_x > mx ? mx : pan_x;
	pan_y = pan_y < -my ? -my : pan_y > my ? my : pan_y;
}

/* while the window is being resized: the copy there is, scaled by the X server as it's drawn (at once); the one
   made for the new size (the area filter's: a big photo's takes a while) once it's been still a moment */
static int resizing, last_vw, last_vh;

static void resize_settled(void *arg)
{
	(void)arg;
	resizing = 0;
	ui_damage(view);
}

static void draw_view(Widget *wd, Surface *s)
{
	RGB bg = full ? (RGB){0, 0, 0} : C_WINDOW;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, bg);
	if (!orig) {
		if (*error_text)
			font_draw_fit(ui_font(0), s, wd->x + 12, wd->y + wd->h / 2, wd->w - 24, C_TEXT, error_text);
		return;
	}
	double k = scale_now();
	if ((wd->w != last_vw || wd->h != last_vh) && last_vw && pm && pm_gen == gen) {
		resizing = 1;
		ui_timer_cancel(resize_settled, NULL);
		ui_timer(150, resize_settled, NULL);
	}
	last_vw = wd->w, last_vh = wd->h;
	if (!resizing || !pm || pm_gen != gen)
		make_pixmap(k);
	int w, h;
	shown_size(&w, &h);
	int dw = (int)lround(w * k), dh = (int)lround(h * k);
	dw = dw < 1 ? 1 : dw, dh = dh < 1 ? 1 : dh;
	clamp_pan(dw, dh);
	int dx = wd->x + (wd->w - dw) / 2 - pan_x, dy = wd->y + (wd->h - dh) / 2 - pan_y;
	/* (the copy on the server, turned and scaled to the rectangle: what video_out_draw does for films) */
	VideoOut v = {.pm = pm, .pic = pic, .w = pm_w, .h = pm_h};
	XRectangle clip = {(short)wd->x, (short)wd->y, (unsigned short)wd->w, (unsigned short)wd->h};
	video_out_draw(&v, s->pic, &clip, dx, dy, dw, dh, orientation(), k < 4);
}

/* ---------- the toolbar ---------- */

enum { T_PREV, T_NEXT, T_FIT, T_ACTUAL, T_ZIN, T_ZOUT, T_CW, T_CCW, T_FULL, NT };
static int t_pressed = -1, t_inside;

static void tool_rect(int i, int *x, int *y)
{
	static const int gap[NT] = {0, 0, 10, 0, 10, 0, 10, 0, 10};
	int total = NT * 28;
	for (int k = 0; k < NT; k++)
		total += gap[k];
	int bx = bar->x + (bar->w - total) / 2;
	for (int k = 0; k <= i; k++)
		bx += gap[k] + (k < i ? 28 : 0);
	*x = bx, *y = bar->y + 5;
}

static int tool_enabled(int i)
{
	switch (i) {
	case T_PREV: case T_NEXT: return npics > 1;
	default: return orig != NULL;
	}
}

static void arrow(Drawable d, int x, int y, int right, RGB c)
{
	for (int i = 0; i < 9; i++) {
		int len = i < 5 ? i + 1 : 9 - i;
		fill(d, right ? x + 6 : x + 5 - len + 1, y + i, len, 1, c);
	}
	fill(d, right ? x : x + 6, y + 3, 6, 3, c);
}

static void turn_glyph(Drawable d, int x, int y, int cw, RGB c)   /* (in the button: the one to the left is the other, mirrored) */
{
#define FROM(a, w) (cw ? x + (a) : x + 24 - (a) - (w))   /* (where a run w wide starts) */
	for (int a = 30; a <= 300; a += 6) {   /* (an arc, three quarters round, and its arrowhead) */
		double r = a * M_PI / 180;
		fill(d, FROM(11 + (int)lround(6 * cos(r)), 2), y + 12 - (int)lround(6 * sin(r)), 2, 2, c);
	}
	fill(d, FROM(16, 4), y + 7, 4, 1, c), fill(d, FROM(19, 1), y + 4, 1, 4, c);
#undef FROM
}

static void tool_glyph(Drawable d, int i, int x, int y, RGB c)   /* in a 24 x 24 button */
{
	switch (i) {
	case T_PREV: arrow(d, x + 6, y + 7, 0, c); break;
	case T_NEXT: arrow(d, x + 6, y + 7, 1, c); break;
	case T_FIT:
		line(d, x + 4, y + 5, x + 19, y + 5, c), line(d, x + 4, y + 18, x + 19, y + 18, c);
		line(d, x + 4, y + 5, x + 4, y + 18, c), line(d, x + 19, y + 5, x + 19, y + 18, c);
		fill(d, x + 7, y + 8, 10, 8, (RGB){80, 140, 200});
		break;
	case T_ZIN: case T_ZOUT:
		x--;
		XSetForeground(ui_display(), draw_gc(), pixel(c));
		darc(d, draw_gc(), x + 5, y + 4, 10, 10, 0, 360 * 64, 0);
		line(d, x + 14, y + 13, x + 19, y + 18, c), line(d, x + 15, y + 13, x + 20, y + 18, c);
		fill(d, x + 8, y + 9, 5, 1, c);
		if (i == T_ZIN)
			fill(d, x + 10, y + 7, 1, 5, c);
		break;
	case T_CW: turn_glyph(d, x, y, 1, c); break;
	case T_CCW: turn_glyph(d, x, y, 0, c); break;
	case T_FULL:
		line(d, x + 4, y + 6, x + 19, y + 6, c), line(d, x + 4, y + 17, x + 19, y + 17, c);
		line(d, x + 4, y + 6, x + 4, y + 17, c), line(d, x + 19, y + 6, x + 19, y + 17, c);
		fill(d, x + 6, y + 8, 12, 8, c);
		break;
	}
}

static void draw_bar(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	line(s->pm, wd->x, wd->y, wd->x + wd->w, wd->y, C_HILIGHT);
	for (int i = 0; i < NT; i++) {
		int x, y;
		tool_rect(i, &x, &y);
		int on = tool_enabled(i), down = i == t_pressed && t_inside;
		if (down)
			bevel(s->pm, x, y, 24, 24, BEVEL_THIN_IN);
		int o = down;
		if (i == T_ACTUAL) {   /* (text: drawn with the window's font) */
			BFont *f = ui_font(1);
			int tw = font_width(f, "1:1", -1);
			font_draw(f, s, x + (24 - tw) / 2 + o, y + 16 + o, on ? C_TEXT : C_SHADOW, "1:1", -1);
			continue;
		}
		RGB c = !on ? C_SHADOW : i <= T_NEXT ? (RGB){0, 70, 170} : C_TEXT;   /* (the arrows blue, as Windows' were) */
		if (!on)
			tool_glyph(s->pm, i, x + 1, y + 1, C_HILIGHT);
		tool_glyph(s->pm, i, x + o, y + o, c);
	}
}

static void tool_clicked(int i);

static int tool_at(int px, int py)
{
	for (int i = 0; i < NT; i++) {
		int x, y;
		tool_rect(i, &x, &y);
		if (px >= x && px < x + 24 && py >= y && py < y + 24)
			return i;
	}
	return -1;
}

static int bar_event(Widget *wd, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int i = tool_at(e->xbutton.x, e->xbutton.y);
		if (i < 0 || !tool_enabled(i))
			return 0;
		t_pressed = i, t_inside = 1;
		ui_damage(wd);
		return 1;
	}
	if (e->type == MotionNotify && t_pressed >= 0) {
		int in = tool_at(e->xmotion.x, e->xmotion.y) == t_pressed;
		if (in != t_inside)
			t_inside = in, ui_damage(wd);
		return 1;
	}
	if (e->type == ButtonRelease && t_pressed >= 0) {
		int i = t_pressed, go = t_inside;
		t_pressed = -1;
		ui_damage(wd);
		if (go)
			tool_clicked(i);
		return 1;
	}
	return 0;
}

/* ---------- opening ---------- */

static void set_title(void)
{
	char t[600];
	if (cur >= 0)
		snprintf(t, sizeof t, _("%s - Picture Viewer"), base_name(pics[cur].path));
	else
		snprintf(t, sizeof t, "%s", _("Picture Viewer"));
	XStoreName(dpy, win->xwin, t);
	XChangeProperty(dpy, win->xwin, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

static void frame_tick(void *arg);

static void close_picture(void)
{
	ui_timer_cancel(frame_tick, NULL);
	if (m)
		media_close(m);
	m = NULL;
	if (pic)
		XRenderFreePicture(dpy, pic);
	if (pm)
		XFreePixmap(dpy, pm);
	pic = 0, pm = 0;
	free(orig);
	orig = NULL;
	ow = oh = 0;
	gen++;
}

static void strip_center(void);

static void open_index(int i)
{
	if (i < 0 || i >= npics)
		return;
	close_picture();
	cur = i;
	fit = 1, turns = 0, pan_x = pan_y = 0, frames_seen = 0;
	char err[256] = "";
	m = media_open(pics[i].path, MEDIA_NO_AUDIO, wake_fds[1], err, sizeof err);
	if (!m || !media_info(m)->has_video) {
		snprintf(error_text, sizeof error_text, _("This picture can't be shown: %s"), *err ? err : _("it has no picture"));
		if (m)
			media_close(m), m = NULL;
	} else {
		*error_text = 0;
		media_play(m, 1);
	}
	set_title();
	strip_center();
	ui_redraw(win);
}

/* a file opened (File > Open, a recent one): its folder's pictures with it */
static void open_path(const char *path)
{
	thumbs_forget_pending();
	close_picture();
	read_folder(path);
	recent_add(path);
	if (cur >= 0)
		open_index(cur);
	else
		set_title(), ui_redraw(win);
}

/* a frame: copied out of its slot (the slot goes straight back) and shown */
static void frame_tick(void *arg)
{
	(void)arg;
	if (!m)
		return;
	MediaFrame fr[MEDIA_SLOTS];
	int n = media_frames(m, fr, MEDIA_SLOTS);
	double t = media_clock(m);
	int pick = -1;
	for (int i = 0; i < n; i++)
		if (fr[i].pts <= t + 0.003 || !orig)
			pick = i;
	if (pick >= 0) {
		media_take(m, &fr[pick]);
		const MediaSlot *s = media_slot(m, fr[pick].slot);
		size_t bytes = (size_t)s->w * s->h * 4;
		int first = !orig;
		if (s->w != ow || s->h != oh) {
			free(orig);
			orig = malloc(bytes);
			ow = orig ? s->w : 0, oh = orig ? s->h : 0;
		}
		if (orig)
			memcpy(orig, s->px, bytes);
		media_release(m, fr[pick].slot);
		gen++;
		frames_seen++;
		ui_damage(view);
		if (first)
			ui_damage(bar);   /* (its buttons come alive with the first frame) */
		if (pick + 1 < n) {
			ui_timer_cancel(frame_tick, NULL);
			ui_timer((int)fmax(1, (fr[pick + 1].pts - t) * 1000), frame_tick, NULL);
			return;
		}
	} else if (n) {
		ui_timer_cancel(frame_tick, NULL);
		ui_timer((int)fmax(1, (fr[0].pts - t) * 1000), frame_tick, NULL);
		return;
	}
	/* (none waiting: the end, or more to come, which the wake-up pipe says) */
	if (media_ended(m)) {
		if (!media_info(m)->still && frames_seen > 1) {   /* (an animation: round again) */
			frames_seen = 0;
			media_seek(m, 0);
			media_play(m, 1);
		}
		return;
	}
	if (frames_seen > 1) {   /* (an animation's last frame still showing: its time to run out) */
		ui_timer_cancel(frame_tick, NULL);
		ui_timer(20, frame_tick, NULL);
	}
}

static void woke(void *arg)
{
	(void)arg;
	wake_drain(wake_fds[0]);
	frame_tick(NULL);
}

/* ---------- the strip: the folder's pictures, small, beside the one shown ---------- */

static UiBar sbar;   /* (in pixels) */
static int on_sbar;

/* its inside, and whether the scroll bar's needed (the strip is as wide either way) */
static int strip_geometry(int *ix, int *iy, int *iw, int *ih)
{
	*ix = strip->x + 2, *iy = strip->y + 2, *ih = strip->h - 4;
	int need = npics * CELL > *ih;
	*iw = strip->w - 4 - (need ? UI_SCROLL_W : 0);
	sbar.vis = *ih, sbar.total = npics * CELL, sbar.line = CELL / 2, sbar.owner = strip;
	ui_bar_clamp(&sbar);
	return need;
}

/* the one shown in the middle, as far as it goes */
static void strip_center(void)
{
	if (!strip || strip->hidden || cur < 0)
		return;
	int ix, iy, iw, ih;
	strip_geometry(&ix, &iy, &iw, &ih);
	sbar.first = cur * CELL + CELL / 2 - ih / 2;
	ui_bar_clamp(&sbar);
	ui_damage(strip);
}

static void draw_strip(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int ix, iy, iw, ih, need = strip_geometry(&ix, &iy, &iw, &ih);
	draw_clip(s, ix, iy, iw, ih);
	int first = sbar.first / CELL, last = (sbar.first + ih) / CELL;
	for (int i = first; i <= last && i < npics; i++) {
		int y = iy + i * CELL - sbar.first, x = ix + (iw - CELL) / 2;
		if (i == cur)
			fill(s->pm, x + 2, y + 2, CELL - 4, CELL - 4, C_SELECT);
		const char *key = thumbs_get(pics[i].path);
		Picture p = key ? icons_lookup(key, 96) : 0;
		if (p)
			icons_draw(s, p, x + (CELL - 96) / 2, y + (CELL - 96) / 2, 96);
		else if ((p = icons_lookup("image-x-generic", 48)))   /* (not made yet: the kind's icon meanwhile) */
			icons_draw(s, p, x + (CELL - 48) / 2, y + (CELL - 48) / 2, 48);
	}
	draw_unclip(s);
	if (need)
		ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, iy, ih, sbar.first, sbar.vis, sbar.total);
}

static int strip_event(Widget *wd, XEvent *e)
{
	int ix, iy, iw, ih, need = strip_geometry(&ix, &iy, &iw, &ih);
	if (e->type == MotionNotify && on_sbar) {
		ui_bar_motion(&sbar, e->xmotion.y - iy);
		return 1;
	}
	if (e->type == ButtonRelease && on_sbar) {
		ui_bar_release(&sbar);
		on_sbar = 0;
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	int b = (int)e->xbutton.button;
	if (b == Button4 || b == Button5) {
		sbar.first += b == Button4 ? -CELL / 2 : CELL / 2;
		ui_bar_clamp(&sbar);
		ui_damage(wd);
		return 1;
	}
	if (b != Button1)
		return 1;
	if (need && e->xbutton.x >= ix + iw) {
		on_sbar = 1;
		ui_bar_press(&sbar, e->xbutton.y - iy, ih);
		return 1;
	}
	int i = (e->xbutton.y - iy + sbar.first) / CELL;
	if (e->xbutton.y >= iy && i >= 0 && i < npics && i != cur)
		open_index(i);
	return 1;
}

static void thumbs_arrived(void)
{
	if (strip && !strip->hidden)
		ui_damage(strip);
}

/* ---------- what's done ---------- */

static void set_zoom(double z)
{
	double k = scale_now();
	z = z < 0.02 ? 0.02 : z > 32 ? 32 : z;
	if (fit)
		k = k > 0 ? k : 1;
	fit = 0;
	pan_x = (int)(pan_x * z / k), pan_y = (int)(pan_y * z / k);
	zoom = z;
	ui_damage(view);
}

static void zoom_step(int in)
{
	static const double steps[] = {0.05, 0.1, 0.15, 0.2, 0.25, 0.33, 0.5, 0.67, 0.75, 1, 1.5, 2, 3, 4, 6, 8, 12, 16};
	double k = scale_now();
	int n = (int)(sizeof steps / sizeof *steps);
	double z = in ? steps[n - 1] : steps[0];
	for (int i = 0; i < n; i++)
		if (in ? steps[i] > k * 1.01 : steps[n - 1 - i] < k * 0.99) {
			z = in ? steps[i] : steps[n - 1 - i];
			break;
		}
	set_zoom(z);
}

static void toggle_full(void)
{
	full = !full;
	set_fullscreen(win, full);
	fit = 1, pan_x = pan_y = 0;
}

static void tool_clicked(int i)
{
	switch (i) {
	case T_PREV: if (npics) open_index((cur - 1 + npics) % npics); break;
	case T_NEXT: if (npics) open_index((cur + 1) % npics); break;
	case T_FIT: fit = 1, pan_x = pan_y = 0; break;
	case T_ACTUAL: set_zoom(1); break;
	case T_ZIN: zoom_step(1); break;
	case T_ZOUT: zoom_step(0); break;
	case T_CW: turns = (turns + 1) & 3, pan_x = pan_y = 0; break;
	case T_CCW: turns = (turns + 3) & 3, pan_x = pan_y = 0; break;
	case T_FULL: toggle_full(); break;
	}
	ui_damage(view);
	ui_damage(bar);
}

/* ---------- the menus ---------- */

enum {
	M_OPEN = 1, M_PROPS, M_EXIT, M_THUMBS, M_FIT, M_ACTUAL, M_ZIN, M_ZOUT, M_CW, M_CCW, M_FULL, M_ASC, M_DESC,
	M_PREV, M_NEXT, M_FIRST, M_LAST, M_ABOUT, M_CLEAR_RECENT,
	M_SORT = 100,                /* (+ SORT_*) */
	M_RECENT = 200               /* (+ its place in the list) */
};

static void browse_picked(const char *path)
{
	open_path(path);
}

static void browse(void)
{
	file_browse(win, cur >= 0 ? pics[cur].path : NULL, exts, "image-x-generic", browse_picked);
}

static void props_ok(Widget *w)
{
	ui_close(w->win);
}

static int props_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)state;
	if (sym != XK_Escape && sym != XK_Return && sym != XK_KP_Enter)
		return 0;
	ui_close(uw);
	return 1;
}

static void props_line(Widget *wd, Surface *s)
{
	line(s->pm, wd->x, wd->y, wd->x + wd->w - 1, wd->y, C_SHADOW);
	line(s->pm, wd->x, wd->y + 1, wd->x + wd->w - 1, wd->y + 1, C_HILIGHT);
}

/* Properties: what the file is, and under a line what its camera wrote into it (EXIF), when there's any: which
 * camera, when, the exposure, where */
static void properties(void)
{
	if (cur < 0)
		return;
	const Pic *p = &pics[cur];
	enum { LW = 150, W = 420 };
	static ExifRow rows[25];
	char dir[PATH_MAX], up[16] = "", when[64] = "";
	int n = 0;
	snprintf(dir, sizeof dir, "%s", p->path);
	char *slash = strrchr(dir, '/');
	if (slash)
		*(slash == dir ? slash + 1 : slash) = 0;
	/* (the kind by its extension, as Windows named them: "JPEG Image") */
	const char *e = ext_of(p->path);
	for (int i = 0; e[i] && i < 15; i++)
		up[i] = (char)toupper((unsigned char)e[i]), up[i + 1] = 0;
	if (!strcmp(up, "JPG") || !strcmp(up, "JPE") || !strcmp(up, "JFIF"))
		snprintf(up, sizeof up, "JPEG");
	else if (!strcmp(up, "TIF"))
		snprintf(up, sizeof up, "TIFF");
	snprintf(rows[n].label, sizeof rows[n].label, "%s", _("Type:"));
	snprintf(rows[n++].value, sizeof rows[0].value, _("%s Image"), *up ? up : "?");
	snprintf(rows[n].label, sizeof rows[n].label, "%s", _("Location:"));
	snprintf(rows[n++].value, sizeof rows[0].value, "%.255s", dir);
	snprintf(rows[n].label, sizeof rows[n].label, "%s", _("Dimensions:"));
	if (orig) {
		int w, h;
		shown_size(&w, &h);
		snprintf(rows[n++].value, sizeof rows[0].value, _("%d x %d pixels"), w, h);
	} else
		snprintf(rows[n++].value, sizeof rows[0].value, "%s", _("Unknown"));
	snprintf(rows[n].label, sizeof rows[n].label, "%s", _("Size:"));
	i18n_size(rows[n++].value, sizeof rows[0].value, (unsigned long long)p->size);
	struct tm tm;
	if (p->mtime && localtime_r(&p->mtime, &tm))
		strftime(when, sizeof when, "%x %X", &tm);
	snprintf(rows[n].label, sizeof rows[n].label, "%s", _("Modified:"));
	snprintf(rows[n++].value, sizeof rows[0].value, "%s", *when ? when : _("Unknown"));
	int own = n;
	n += exif_read(p->path, rows + n, 25 - n);
	int h = 14 + 24, lines[25];
	for (int i = 0; i < n; i++) {   /* (a long folder, or a lens's whole name: on as many lines as it takes) */
		lines[i] = ui_text_lines(rows[i].value, W - 28 - LW - 4, 0);
		h += (lines[i] > 1 ? lines[i] * 14 + 3 : 17) + (i == own ? 14 : 0);
	}
	h += 14 + 23 + 12;
	UiWindow *uw = ui_window(_("Properties"), W, h, 1);
	if (!uw)
		return;
	uw->on_key = props_key;
	ui_add(uw, UI_LABEL, 14, 14, W - 28, 16, base_name(p->path));
	int y = 14 + 24;
	for (int i = 0; i < n; i++) {
		char label[64];
		if (i == own) {
			ui_add(uw, UI_CUSTOM, 14, y + 4, W - 28, 2, "")->draw = props_line;
			y += 14;
		}
		if (i < own)
			snprintf(label, sizeof label, "%.63s", rows[i].label);
		else
			snprintf(label, sizeof label, _("%s:"), rows[i].label);
		ui_add(uw, UI_LABEL, 14, y, LW, 16, label);
		ui_add(uw, UI_LABEL, 14 + LW + 4, y, W - 28 - LW - 4, lines[i] > 1 ? lines[i] * 14 : 16, rows[i].value);
		y += lines[i] > 1 ? lines[i] * 14 + 3 : 17;
	}
	Widget *ok = ui_add(uw, UI_BUTTON, (W - 75) / 2, h - 35, 75, 23, _("OK"));
	ok->is_default = ok->is_cancel = 1;
	ok->on_change = props_ok;
	uw->focus = ok;
	ui_show(uw);
}

static void set_thumbs(int on)
{
	thumbs_on = on;
	save_settings();
	win->on_resize(win);
	strip_center();
	ui_redraw(win);
}

static void set_sort(int by, int desc)
{
	sort_by = by, sort_desc = desc;
	save_settings();
	sort_pics();
	strip_center();
	ui_redraw(win);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id >= M_SORT && id < M_SORT + NSORTS) {
		set_sort(id - M_SORT, sort_desc);
		return;
	}
	if (id >= M_RECENT && id < M_RECENT + nrecent) {
		char path[PATH_MAX];   /* (opening it moves it in the list) */
		snprintf(path, sizeof path, "%s", recent[id - M_RECENT]);
		open_path(path);
		return;
	}
	switch (id) {
	case M_OPEN: browse(); break;
	case M_PROPS: properties(); break;
	case M_EXIT: ui_close(win); break;
	case M_CLEAR_RECENT: nrecent = 0, save_settings(); break;
	case M_THUMBS: set_thumbs(!thumbs_on); break;
	case M_FIT: tool_clicked(T_FIT); break;
	case M_ACTUAL: tool_clicked(T_ACTUAL); break;
	case M_ZIN: tool_clicked(T_ZIN); break;
	case M_ZOUT: tool_clicked(T_ZOUT); break;
	case M_CW: tool_clicked(T_CW); break;
	case M_CCW: tool_clicked(T_CCW); break;
	case M_FULL: tool_clicked(T_FULL); break;
	case M_ASC: set_sort(sort_by, 0); break;
	case M_DESC: set_sort(sort_by, 1); break;
	case M_PREV: tool_clicked(T_PREV); break;
	case M_NEXT: tool_clicked(T_NEXT); break;
	case M_FIRST: open_index(0); break;
	case M_LAST: open_index(npics - 1); break;
	case M_ABOUT: {
		char t[200];
		snprintf(t, sizeof t, _("Deskpad Picture Viewer\nVersion %s"), DESKPAD_VERSION);
		ui_message(_("About Picture Viewer"), t);
		break;
	}
	}
}

static void menubar_clicked(Widget *w)
{
	UiMenuItem it[20];
	static UiMenuItem sub[RECENT + 2];
	static char labels[RECENT][NAME_MAX + 16];
	int n = 0, have = orig != NULL, many = npics > 1;
	switch (w->value) {
	case 0: {
		int ns = 0;
		for (int i = 0; i < nrecent; i++) {
			snprintf(labels[i], sizeof labels[i], "%d %.*s", i + 1, NAME_MAX, base_name(recent[i]));
			sub[ns++] = (UiMenuItem){.label = labels[i], .id = M_RECENT + i};
		}
		if (ns)
			sub[ns++] = (UiMenuItem){.separator = 1};
		sub[ns++] = (UiMenuItem){.label = _("Clear List"), .id = M_CLEAR_RECENT, .disabled = !nrecent};
		it[n++] = (UiMenuItem){.label = _("Open...\tCtrl+O"), .id = M_OPEN};
		it[n++] = (UiMenuItem){.label = _("Open Recent"), .sub = sub, .nsub = ns};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Properties\tAlt+Enter"), .id = M_PROPS, .disabled = cur < 0};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
		break;
	}
	case 1: {
		static UiMenuItem order[NSORTS + 3];
		static const char *const names[NSORTS] = {N_("Name"), N_("Size"), N_("Type"), N_("Date Modified")};
		for (int i = 0; i < NSORTS; i++)
			order[i] = (UiMenuItem){.label = _(names[i]), .id = M_SORT + i, .radio = 1, .checked = sort_by == i};
		order[NSORTS] = (UiMenuItem){.separator = 1};
		order[NSORTS + 1] = (UiMenuItem){.label = _("Ascending"), .id = M_ASC, .radio = 1, .checked = !sort_desc};
		order[NSORTS + 2] = (UiMenuItem){.label = _("Descending"), .id = M_DESC, .radio = 1, .checked = sort_desc};
		it[n++] = (UiMenuItem){.label = _("Thumbnails"), .id = M_THUMBS, .checked = thumbs_on};
		it[n++] = (UiMenuItem){.label = _("Sort By"), .sub = order, .nsub = NSORTS + 3};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Best Fit\tCtrl+B"), .id = M_FIT, .disabled = !have, .checked = have && fit};
		it[n++] = (UiMenuItem){.label = _("Actual Size\tCtrl+A"), .id = M_ACTUAL, .disabled = !have};
		it[n++] = (UiMenuItem){.label = _("Zoom In\t+"), .id = M_ZIN, .disabled = !have};
		it[n++] = (UiMenuItem){.label = _("Zoom Out\t-"), .id = M_ZOUT, .disabled = !have};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Rotate Clockwise\tCtrl+K"), .id = M_CW, .disabled = !have};
		it[n++] = (UiMenuItem){.label = _("Rotate Counterclockwise\tCtrl+L"), .id = M_CCW, .disabled = !have};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Full Screen\tF11"), .id = M_FULL, .disabled = !have};
		break;
	}
	case 2:
		it[n++] = (UiMenuItem){.label = _("Previous Picture\tLeft Arrow"), .id = M_PREV, .disabled = !many};
		it[n++] = (UiMenuItem){.label = _("Next Picture\tRight Arrow"), .id = M_NEXT, .disabled = !many};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("First Picture\tHome"), .id = M_FIRST, .disabled = !many};
		it[n++] = (UiMenuItem){.label = _("Last Picture\tEnd"), .id = M_LAST, .disabled = !many};
		break;
	default:
		it[n++] = (UiMenuItem){.label = _("About Picture Viewer"), .id = M_ABOUT};
	}
	ui_menubar_open(w, it, n, menu_chosen);
}

static int view_event(Widget *wd, XEvent *e)
{
	(void)wd;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		int up = e->xbutton.button == Button4;
		if (e->xbutton.state & ControlMask)
			zoom_step(up);
		else if (npics > 1)
			tool_clicked(up ? T_PREV : T_NEXT);
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		static Time last;
		if (e->xbutton.time - last < 400) {
			toggle_full();
			last = 0;
			return 1;
		}
		last = e->xbutton.time;
		panning = 1;
		pan_from_x = e->xbutton.x + pan_x, pan_from_y = e->xbutton.y + pan_y;
		return 1;
	}
	if (e->type == MotionNotify && panning) {
		pan_x = pan_from_x - e->xmotion.x, pan_y = pan_from_y - e->xmotion.y;
		ui_damage(view);
		return 1;
	}
	if (e->type == ButtonRelease && panning) {
		panning = 0;
		return 1;
	}
	return 0;
}

static int on_key(UiWindow *uw, KeySym k, unsigned state)
{
	(void)uw;
	KeySym lo, hi;
	XConvertCase(k, &lo, &hi);
	k = lo;
	int ctrl = state & ControlMask, alt = state & Mod1Mask;
	if (ctrl && k == XK_o)
		browse();
	else if (alt && (k == XK_Return || k == XK_KP_Enter))
		properties();
	else if (alt)
		return 0;
	else if (ctrl && k == XK_k)
		tool_clicked(T_CW);
	else if (ctrl && k == XK_l)
		tool_clicked(T_CCW);
	else if (ctrl && k == XK_b)
		tool_clicked(T_FIT);
	else if (ctrl && k == XK_a)
		tool_clicked(T_ACTUAL);
	else if (ctrl)
		return 0;
	else if (k == XK_Left || k == XK_Up || k == XK_Prior || k == XK_BackSpace)
		tool_clicked(T_PREV);
	else if (k == XK_Right || k == XK_Down || k == XK_Next || k == XK_space)
		tool_clicked(T_NEXT);
	else if (k == XK_plus || k == XK_equal || k == XK_KP_Add)
		tool_clicked(T_ZIN);
	else if (k == XK_minus || k == XK_KP_Subtract)
		tool_clicked(T_ZOUT);
	else if (k == XK_F11 || k == XK_f)
		tool_clicked(T_FULL);
	else if (k == XK_Escape) {   /* (full screen left; otherwise nothing: not the window closed by accident) */
		if (full)
			tool_clicked(T_FULL);
	}
	else if (k == XK_Home && npics)
		open_index(0);
	else if (k == XK_End && npics)
		open_index(npics - 1);
	else
		return 0;
	return 1;
}

static void layout(UiWindow *uw)
{
	int side = thumbs_on && !full;
	menubar->hidden = bar->hidden = full;
	strip->hidden = !side;
	int top = full ? 0 : MENU_H, bh = full ? 0 : BAR_H, sw = side ? STRIP_W : 0, h = uw->h - top - bh;
	if (h < 1) h = 1;
	int vw = uw->w - sw;
	if (vw < 1) vw = 1;
	menubar->x = 0, menubar->y = 0, menubar->w = uw->w, menubar->h = MENU_H;
	strip->x = 0, strip->y = top, strip->w = sw, strip->h = h;
	view->x = sw, view->y = top, view->w = vw, view->h = h;
	bar->x = 0, bar->y = uw->h - bh, bar->w = uw->w, bar->h = bh;
}

static void closed(UiWindow *uw)
{
	file_browse_close(uw);
	close_picture();
	ui_close(uw);
	ui_quit();
}

static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	fill(d, x + 3, y + 5, 26, 22, (RGB){255, 255, 255});
	bevel(d, x + 3, y + 5, 26, 22, BEVEL_SUNKEN);
	fill(d, x + 5, y + 7, 22, 18, (RGB){120, 180, 240});
	for (int k = 0; k < 2; k++)   /* (two hills, down to the picture's bottom and no further than its sides) */
		for (int i = 0; i < (k ? 10 : 8); i++) {
			int l = k ? 19 - i : 9 - i, r = l + 2 * i + 3;
			l = l < 5 ? 5 : l, r = r > 27 ? 27 : r;
			fill(d, x + l, y + (k ? 15 : 17) + i, r - l, 1, k ? (RGB){30, 110, 30} : (RGB){40, 140, 40});
		}
	fill(d, x + 20, y + 9, 4, 4, (RGB){255, 220, 0});
}

int viewer_main(int argc, char **argv)
{
	ui_set_class("deskpad-pictures");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-media: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	load_settings();
	if (argc > 0) {
		read_folder(argv[0]);
		recent_add(argv[0]);
	}
	if (wake_pipe(wake_fds) != 0)
		return 1;
	int sw, sh;
	ui_screen_size(&sw, &sh);
	win = ui_window(_("Picture Viewer"), sw * 2 / 3, sh * 2 / 3, 0);
	if (!win)
		return 1;
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("View"), _("Go"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	strip = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	strip->draw = draw_strip;
	strip->event = strip_event;
	thumbs_init(thumbs_arrived);
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = draw_view;
	view->event = view_event;
	view->keep_ltr = 1;   /* (the photo as it was taken, and dragged the way it's dragged, in a window laid out right to left) */
	bar = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	bar->draw = draw_bar;
	bar->event = bar_event;
	layout(win);
	ui_watch(wake_fds[0], woke, NULL);
	ui_show(win);
	if (cur >= 0)
		open_index(cur);
	else
		set_title();
	ui_run();
	close_picture();
	free_pics();
	return 0;
}

/* Screenshot: deskpad-screenshot [--region | --window | --full] [--save] [--copy] [--delay SECONDS]. Print Screen
 * takes a part of the screen (Alt: the window in front, Shift: all of it), straight into the editor. With --save
 * and/or --copy (Super+Print / Ctrl+Print), it captures directly without opening the overlay, so fullscreen games
 * aren't interrupted. Without a choice, a small window asks which and after how long (as Windows' Snipping Tool).
 * What's taken is copied to the clipboard, saved (Pictures/Screenshots, or Save As), or opened in Paint. */
#define _GNU_SOURCE
#include "shot.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "hotkeys.h"
#include "i18n.h"
#include "imgio.h"
#include "sdbus.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static UiWindow *win;
static Widget *mode_radio[3], *delay_combo;
static Image taken;   /* (waiting for Save As) */
static int have_taken;

/* ---------- telling ---------- */

static void notify(const char *title, const char *body)
{
	sd_bus *bus = NULL;
	if (sd_bus_open_user(&bus) < 0)
		return;
	sd_bus_set_method_call_timeout(bus, 2000000);   /* (two seconds: a notifier that doesn't answer isn't waited on) */
	sd_bus_call_method(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
	                   "org.freedesktop.Notifications", "Notify", NULL, NULL, "susssasa{sv}i", _("Screenshot"),
	                   (uint32_t)0, "camera-photo", title, body, 0, 0, 4000);
	sd_bus_flush_close_unref(bus);
}

static void error(const char *what)
{
	if (win)
		ui_message(_("Screenshot"), what);
	else
		notify(_("The screenshot wasn't saved"), what);
}

/* ---------- where it goes ---------- */

static int mkdirs(const char *path)
{
	char p[1024];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			if (mkdir(p, 0755) && errno != EEXIST)
				return -1;
			*s = '/';
		}
	return mkdir(p, 0755) && errno != EEXIST ? -1 : 0;
}

static void shots_dir(char *out, size_t n)
{
	char pics[1024];
	if (!config_user_dir("PICTURES", "Pictures", pics, sizeof pics))
		snprintf(pics, sizeof pics, "%s", getenv("HOME") ? getenv("HOME") : "/tmp");
	snprintf(out, n, "%.900s/%s", pics, _("Screenshots"));
}

/* Pictures/Screenshots/Screenshot 2026-12-06 11-30-05.png (a number added if that's there already) */
static int save_new(const Image *im, char *path, size_t n)
{
	char dir[1024], stamp[64];
	shots_dir(dir, sizeof dir);
	if (mkdirs(dir)) {
		error(_("The Screenshots folder couldn't be made."));
		return -1;
	}
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &tm);
	struct stat st;
	for (int i = 1; i < 100; i++) {
		if (i == 1)
			snprintf(path, n, "%s/%s %s.png", dir, _("Screenshot"), stamp);
		else
			snprintf(path, n, "%s/%s %s (%d).png", dir, _("Screenshot"), stamp, i);
		if (stat(path, &st) != 0)
			break;
	}
	char err[256] = "";
	if (imgio_save(path, im, 92, err, sizeof err)) {
		error(err);
		return -1;
	}
	return 0;
}

static int copy(const Image *im)
{
	unsigned char *png;
	size_t len;
	if (imgio_png(im, &png, &len) == 0) {
		clip_set_png(png, len);
		free(png);
		return 0;
	}
	return -1;
}

/* ---------- Save As ---------- */

static const char *const kinds[] = {"PNG (*.png)", "JPEG (*.jpg)", "WebP (*.webp)", "BMP (*.bmp)", "GIF (*.gif)",
                                    "TIFF (*.tif)"};
static const char *const kind_exts[] = {".png", ".jpg", ".webp", ".bmp", ".gif", ".tif"};

static void saved_as(const char *path, int type)
{
	(void)type;
	char err[256] = "";
	if (imgio_save(path, &taken, 92, err, sizeof err))
		ui_message(_("Screenshot"), err);
	img_free(&taken);
	have_taken = 0;
}

static void save_as(void)
{
	char dir[1024], name[256], stamp[64];
	shots_dir(dir, sizeof dir);
	mkdirs(dir);
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &tm);
	snprintf(name, sizeof name, "%s %s.png", _("Screenshot"), stamp);
	file_save_as(win, dir, name, kinds, kind_exts, 6, 0, saved_as);
}

/* ---------- taking it ---------- */

/* the window in front: its frame (the top-level window the window manager put it in), on the screen */
static int active_window(Display *d, int *x, int *y, int *w, int *h)
{
	Atom a = XInternAtom(d, "_NET_ACTIVE_WINDOW", False), type;
	int fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	Window root = DefaultRootWindow(d), cw = None;
	if (XGetWindowProperty(d, root, a, 0, 1, False, XA_WINDOW, &type, &fmt, &n, &after, &p) == Success && p && n && fmt == 32)
		cw = *(Window *)p;
	if (p)
		XFree(p);
	if (!cw)
		return -1;
	for (;;) {   /* (up to the root's child) */
		Window r, parent, *kids = NULL;
		unsigned nk;
		if (!XQueryTree(d, cw, &r, &parent, &kids, &nk))
			return -1;
		if (kids)
			XFree(kids);
		if (parent == root || parent == None)
			break;
		cw = parent;
	}
	XWindowAttributes wa;
	if (!XGetWindowAttributes(d, cw, &wa) || wa.map_state != IsViewable)
		return -1;
	*x = wa.x, *y = wa.y, *w = wa.width + 2 * wa.border_width, *h = wa.height + 2 * wa.border_width;
	int sw = DisplayWidth(d, DefaultScreen(d)), sh = DisplayHeight(d, DefaultScreen(d));
	if (*x < 0) *w += *x, *x = 0;
	if (*y < 0) *h += *y, *y = 0;
	if (*x + *w > sw) *w = sw - *x;
	if (*y + *h > sh) *h = sh - *y;
	return *w > 0 && *h > 0 ? 0 : -1;
}

/* the screen taken (directly if direct_save/direct_copy, else edited); what was done with it (DONE_*) */
static int take(int mode, int delay, int direct_save, int direct_copy)
{
	Display *d = ui_display();
	if (delay > 0)
		sleep((unsigned)delay);
	int sw = DisplayWidth(d, DefaultScreen(d)), sh = DisplayHeight(d, DefaultScreen(d));
	int x = 0, y = 0, w = 0, h = 0;
	if (mode == SHOT_FULL)
		w = sw, h = sh;
	else if (mode == SHOT_WINDOW && active_window(d, &x, &y, &w, &h)) {
		if (direct_save || direct_copy)
			x = 0, y = 0, w = sw, h = sh;
		else
			mode = SHOT_REGION;
	}
	Image screen;
	int failed = img_grab(&screen, d, DefaultRootWindow(d), 0, 0, sw, sh);
	long me = (long)getpid();   /* (taken, or not to be: a menu left up to be in it can close) */
	XChangeProperty(d, DefaultRootWindow(d), XInternAtom(d, SCREENSHOT_TAKEN, False), XA_CARDINAL, 32,
	                PropModeReplace, (unsigned char *)&me, 1);
	XFlush(d);
	if (failed) {
		error(_("The screen couldn't be read."));
		return DONE_CANCEL;
	}
	if (direct_save || direct_copy) {
		Image out = {0};
		const Image *src = &screen;
		if (w > 0 && h > 0 && (x != 0 || y != 0 || w != sw || h != sh)) {
			if (img_crop(&out, &screen, x, y, w, h) == 0)
				src = &out;
		}
		int copied = direct_copy ? (copy(src) == 0) : 0;
		char path[2048];
		int saved = direct_save ? (save_new(src, path, sizeof path) == 0) : 0;
		if (saved) {
			char body[2300];
			snprintf(body, sizeof body, copied ? _("Saved as %s (and copied to the clipboard)") : _("Saved as %s"),
			         path);
			notify(_("Screenshot saved"), body);
		} else if (copied && !direct_save) {
			notify(_("Screenshot copied"), _("The screenshot was copied to the clipboard."));
		}
		img_free(&out);
		img_free(&screen);
		return direct_save ? DONE_SAVE : DONE_COPY;
	}
	Image out = {0};
	int done = editor_run(&screen, mode, x, y, w, h, &out);
	img_free(&screen);
	char path[2048];
	switch (done) {
	case DONE_COPY:
		copy(&out);
		break;
	case DONE_SAVE:
		if (!save_new(&out, path, sizeof path)) {
			char body[2300];
			snprintf(body, sizeof body, _("Saved as %s"), path);
			notify(_("Screenshot saved"), body);
		}
		break;
	case DONE_PAINT:
		if (!save_new(&out, path, sizeof path)) {
			if (fork() == 0) {
				setsid();
				execlp("deskpad-paint", "deskpad-paint", path, (char *)NULL);
				_exit(127);
			}
		}
		break;
	case DONE_SAVE_AS:
		img_free(&taken);
		taken = out;
		out.px = NULL;
		have_taken = 1;
		save_as();
		break;
	case DONE_GRAB_FAILED:
		notify(_("Screenshot"),
		       _("Another application is holding the mouse or keyboard. Use Super+Print to save a screenshot directly, or Ctrl+Print to copy it."));
		break;
	}
	img_free(&out);
	return done;
}

/* ---------- the small window ---------- */

static void new_clicked(Widget *w)
{
	(void)w;
	int mode = SHOT_REGION;
	for (int i = 0; i < 3; i++)
		if (mode_radio[i]->value)
			mode = i;
	static const int delays[] = {0, 3, 5, 10};
	int delay = delays[delay_combo->value >= 0 && delay_combo->value < 4 ? delay_combo->value : 0];
	Display *d = ui_display();
	XUnmapWindow(d, win->xwin);
	XSync(d, False);
	struct timespec ts = {0, 250 * 1000000L};   /* (its place on the screen redrawn before it's taken) */
	nanosleep(&ts, NULL);
	/* (Window from here: chosen by a click, in the editor) */
	take(mode == SHOT_WINDOW ? SHOT_REGION : mode, delay, 0, 0);
	XMapRaised(d, win->xwin);
	ui_redraw(win);
}

static void close_clicked(Widget *w)
{
	(void)w;
	ui_close(win);
}

static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	fill(d, x + 2, y + 9, 28, 19, (RGB){64, 64, 64});
	fill(d, x + 10, y + 5, 10, 5, (RGB){64, 64, 64});
	fill(d, x + 9, y + 12, 14, 14, (RGB){200, 200, 200});
	fill(d, x + 11, y + 14, 10, 10, (RGB){40, 80, 160});
	fill(d, x + 24, y + 11, 4, 3, (RGB){255, 200, 0});
}

static int hook(XEvent *e)
{
	return clip_event(e);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);
	int mode = -1, delay = 0, direct_save = 0, direct_copy = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--region"))
			mode = SHOT_REGION;
		else if (!strcmp(argv[i], "--window"))
			mode = SHOT_WINDOW;
		else if (!strcmp(argv[i], "--full"))
			mode = SHOT_FULL;
		else if (!strcmp(argv[i], "--save"))
			direct_save = 1;
		else if (!strcmp(argv[i], "--copy"))
			direct_copy = 1;
		else if (!strcmp(argv[i], "--delay") && i + 1 < argc) {
			delay = atoi(argv[++i]);
			if (delay < 0) delay = 0;
		}
		else {
			fprintf(stderr, "usage: deskpad-screenshot [--region | --window | --full] [--save] [--copy] [--delay SECONDS]\n");
			return 2;
		}
	}
	if ((direct_save || direct_copy) && mode < 0)
		mode = SHOT_FULL;
	ui_set_class("deskpad-screenshot");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-screenshot: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	if (mode >= 0) {   /* (from Print Screen: straight in) */
		if (take(mode, delay, direct_save, direct_copy) == DONE_SAVE_AS && have_taken)
			ui_run();   /* (until Save As closes) */
		clip_keep();
		return 0;
	}
	win = ui_window(_("Screenshot"), 300, 150, 1);
	if (!win)
		return 1;
	ui_window_icon(win, draw_icon, 0);
	ui_add(win, UI_GROUP, 10, 6, 280, 92, _("Take"));
	static const char *const names[3] = {N_("A rectangular area"), N_("A window"), N_("The whole screen")};
	for (int i = 0; i < 3; i++) {
		mode_radio[i] = ui_add(win, UI_RADIO, 22, 24 + i * 22, 168, 18, _(names[i]));
		mode_radio[i]->group = 1;
	}
	mode_radio[0]->value = 1;
	ui_add(win, UI_LABEL, 196, 26, 80, 16, _("Delay:"));
	delay_combo = ui_add(win, UI_COMBO, 196, 44, 84, 21, "");
	const char *delays[] = {_("None"), _("3 seconds"), _("5 seconds"), _("10 seconds")};
	ui_set_items(delay_combo, delays, 4);
	delay_combo->value = 0;
	Widget *n = ui_add(win, UI_BUTTON, 300 - 10 - 75 - 6 - 75, 112, 75, 23, _("New"));
	n->is_default = 1;
	n->on_change = new_clicked;
	Widget *c = ui_add(win, UI_BUTTON, 300 - 10 - 75, 112, 75, 23, _("Close"));
	c->is_cancel = 1;
	c->on_change = close_clicked;
	ui_show(win);
	ui_run();
	clip_keep();
	return 0;
}

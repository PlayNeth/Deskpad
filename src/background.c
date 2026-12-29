/* The desktop's color and picture (Display Properties > Background: deskpad.conf [desktop] color, wallpaper, fit;
 * none set at all: Deskpad's own, Geometry), the same picture on each display (in the shape nearest each one's, when it
 * comes in more than one). Drawn as the root window's background, and published as its picture (_XROOTPMAP_ID, as
 * wallpaper setters do) so compositors such as picom draw it too, instead of black. It's the screen's size (picom doesn't
 * tile it), made again when the screen changes size. A wallpaper set by another program (feh, nitrogen...) is left as it
 * is, unless one was chosen for Deskpad itself.
 *
 * Or a slide show (slides.h): a picture after another. The next one is read and drawn beside all this, by a thread with
 * a connection of its own to the X server, and hung once it's whole: a big photo takes a while, and windows are to
 * move meanwhile. It waits while a program fills the screen (a game, a film) or a menu's open. What's on, since when, is
 * kept in ~/.local/state/deskpad/slideshow, so logging in goes on from there. */
#include "deskpad.h"
#include "image.h"
#include "slides.h"

#include <X11/Xatom.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static Pixmap hung;           /* (the desktop's, as it is) */
static RGB color;
static int fit;

static Slides show;
static struct { char path[PATH_MAX]; time_t since; unsigned seed; int read; } on;   /* (the slide that's there) */

/* the next one, on its way */
static struct { Pixmap pm; char path[PATH_MAX]; int fit, w, h, ok, stale, busy, again; atomic_int done; } job;
static int tries;             /* (how many in a row couldn't be shown) */

/* ---------- hanging it ---------- */

static void hang(Pixmap pm, const char *path)
{
	Atom xroot = XInternAtom(dpy, "_XROOTPMAP_ID", False), esetroot = XInternAtom(dpy, "ESETROOT_PMAP_ID", False);
	slides_say(dpy, path);
	XSetWindowBackgroundPixmap(dpy, root, pm);
	XChangeProperty(dpy, root, xroot, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&pm, 1);
	XChangeProperty(dpy, root, esetroot, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&pm, 1);
	XClearWindow(dpy, root);
	if (hung)
		XFreePixmap(dpy, hung);
	hung = pm;
}

/* a picture on the root that isn't ours, and is still there */
static int someone_elses(void)
{
	Atom type;
	int fmt, x, y;
	unsigned w, h, bw, depth;
	unsigned long n, after;
	unsigned char *data = NULL;
	Pixmap theirs = None;
	Window rt;
	if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_XROOTPMAP_ID", False), 0, 1, False, XA_PIXMAP, &type, &fmt, &n, &after, &data) == Success &&
	    data && fmt == 32 && n)
		theirs = (Pixmap)((unsigned long *)data)[0];
	if (data)
		XFree(data);
	return theirs && theirs != hung && XGetGeometry(dpy, theirs, &rt, &x, &y, &w, &h, &bw, &depth);
}

static Pixmap plain(void)   /* (the color alone) */
{
	Pixmap pm = XCreatePixmap(dpy, root, (unsigned)sw, (unsigned)sh, (unsigned)DefaultDepth(dpy, screen));
	fill(pm, 0, 0, sw, sh, color);
	return pm;
}

/* ---------- the slide show ---------- */

static void remember(const char *path)
{
	char file[1024], line[PATH_MAX + 64], *lines[] = {line};
	snprintf(on.path, sizeof on.path, "%s", path);
	on.since = time(NULL);
	config_state_path(file, sizeof file, "slideshow");
	snprintf(line, sizeof line, "%lld %u %s", (long long)on.since, on.seed, on.path);
	config_save_lines(file, lines, 1);
}

static void recall(void)
{
	char file[1024];
	on.read = 1;
	config_state_path(file, sizeof file, "slideshow");
	char *text = config_read_text(file, PATH_MAX + 64);
	long long since;
	int at = 0;
	if (text && sscanf(text, "%lld %u %n", &since, &on.seed, &at) == 2 && at) {
		text[strcspn(text, "\r\n")] = 0;
		snprintf(on.path, sizeof on.path, "%s", text + at);
		on.since = (time_t)since;
	}
	free(text);
	if (!on.seed)
		on.seed = (unsigned)time(NULL) * 2654435761u ^ (unsigned)getpid();
}

static long left_s(void)   /* (till the next is due; the clock set back: from now) */
{
	time_t now = time(NULL);
	if (now < on.since)
		on.since = now;
	return (long)(on.since + show.every - now);
}

/* the slide to be there now: the one there was, if it's still among them and its time isn't up */
static const char *slide_now(void)
{
	if (!on.read)
		recall();
	for (int i = 0; i < show.n; i++)
		if (show.in[i] && !strcmp(show.path[i], on.path) && access(on.path, R_OK) == 0 && (hung || left_s() > 0))
			return on.path;
	return slides_next(&show, on.path, &on.seed);
}

static void *fetch(void *display)
{
	Display *d = display;
	job.ok = image_draw_desktop(d, job.pm, job.path, job.fit, job.w, job.h) == 0;
	XCloseDisplay(d);   /* (all of it done by then) */
	atomic_store(&job.done, 1);
	return NULL;
}

/* `after`: the one it's to follow */
static void start_next(const char *after)
{
	if (job.busy)
		return;
	const char *next = slides_next(&show, after, &on.seed);
	if (next && strcmp(after, on.path) && !strcmp(next, on.path))   /* (past one that's no picture, and round to the one that's there) */
		next = slides_next(&show, next, &on.seed);
	if (!next) {   /* (no other: looked for again in a while, a disk may come back) */
		on.since = time(NULL), tries = 0;
		return;
	}
	snprintf(job.path, sizeof job.path, "%s", next);
	job.fit = fit, job.w = sw, job.h = sh, job.ok = job.stale = job.again = 0;
	job.pm = plain();
	XSync(dpy, False);   /* (there before the thread's connection draws on it) */
	atomic_store(&job.done, 0);
	pthread_t t;
	Display *d = XOpenDisplay(DisplayString(dpy));   /* (not by the thread: see typing.c's start) */
	if (!d || pthread_create(&t, NULL, fetch, d) != 0) {
		if (d)
			XCloseDisplay(d);
		XFreePixmap(dpy, job.pm);
		on.since = time(NULL);
		return;
	}
	pthread_detach(t);
	job.busy = 1;
}

static void fetched(void)
{
	job.busy = 0;
	if (job.stale || !show.on) {   /* (the settings or the screen have changed meanwhile) */
		XFreePixmap(dpy, job.pm);
		if (job.again && show.on)
			start_next(on.path);
		return;
	}
	if (job.ok) {
		tries = 0;
		remember(job.path);
		hang(job.pm, job.path);
		return;
	}
	XFreePixmap(dpy, job.pm);   /* (it isn't a picture: the one after it) */
	if (++tries < slides_shown(&show))
		start_next(job.path);
	else
		on.since = time(NULL), tries = 0;
}

int background_tick(void)
{
	if (job.busy) {
		if (!atomic_load(&job.done))
			return 15;
		fetched();
		return job.busy ? 15 : 0;
	}
	if (!show.on || slides_shown(&show) < 1)
		return -1;
	long left = left_s();
	if (left > 0)
		return left > 60 ? 60000 : (int)left * 1000;   /* (no longer: the computer may sleep meanwhile, and its clock goes on) */
	if ((active && active->fullscreen) || menu_is_open())
		return 1000;
	start_next(on.path);
	return job.busy ? 15 : 1000;
}

void background_next(void)
{
	if (job.busy)
		job.again = 1;   /* (one's coming; should it come to nothing, another) */
	else if (show.on)
		start_next(on.path);
}

/* ---------- as the settings have it ---------- */

void background_draw(void)
{
	char path[1024], wall[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	unsigned r, g, b;
	color = C_DESKTOP;
	if (sscanf(config_get(c, "desktop", "color", ""), "#%2x%2x%2x", &r, &g, &b) == 3)
		color = (RGB){(unsigned char)r, (unsigned char)g, (unsigned char)b};
	const char *set = config_get(c, "desktop", "wallpaper", NULL);   /* (empty: (None), chosen) */
	snprintf(wall, sizeof wall, "%s", set ? set : image_default_wallpaper());
	fit = FIT_FILL;
	for (int i = 0; i < 5; i++)
		if (!strcmp(config_get(c, "desktop", "fit", "fill"), image_fits[i]))
			fit = i;
	int ours = config_get(c, "desktop", "color", NULL) || (set && *set);   /* (set in Display Properties) */
	slides_free(&show);
	slides_load(&show, c);
	config_free(c);
	job.stale = 1;
	if (!ours && !show.on && someone_elses())
		return;
	Pixmap pm = plain();
	const char *slide = show.on ? slide_now() : NULL;
	for (int k = slides_shown(&show); slide && k > 0; k--) {
		snprintf(wall, sizeof wall, "%s", slide);
		if (image_draw_desktop(dpy, pm, wall, fit, sw, sh) == 0) {
			if (strcmp(wall, on.path))
				remember(wall);
			hang(pm, wall);
			return;
		}
		slide = slides_next(&show, wall, &on.seed);
	}
	if (*wall)   /* (or none of the slides could be) */
		image_draw_desktop(dpy, pm, wall, fit, sw, sh);
	hang(pm, wall);
}

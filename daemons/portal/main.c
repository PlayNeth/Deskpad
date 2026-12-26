/* xdg-desktop-portal-deskpad: native XDG Desktop Portal backend for Deskpad using sd-bus.
 * Implements FileChooser (via deskpad-explorer --pick-file/--pick-folder/--save-file),
 * Screenshot & PickColor (via X11 + libpng / deskpad-screenshot), Settings (color-scheme, accent, theme), and Inhibit
 * (the screen kept on, the computer up: deskpad-notify does the holding, daemons/notify/holds.c).
 * The pickers run as children, so other calls are answered while one is open, and Request.Close ends one. */
#define _GNU_SOURCE
#include "config.h"
#include "util.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <png.h>
#include <poll.h>
#include <systemd/sd-bus.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/pidfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void path_to_uri(const char *path, char *out, size_t n)
{
	size_t o = (size_t)snprintf(out, n, "file://");
	url_escape(path, out + o, n - o, "");
}

/* a name the app suggests for saving: a file's name alone, which shows as it is (no folders, no line breaks or other
   control characters, no marks that turn the text around) */
static int plain_name(const char *s)
{
	if (!*s || !strcmp(s, ".") || !strcmp(s, ".."))
		return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p == '/' || *p < 0x20 || *p == 0x7f)
			return 0;
		if (p[0] == 0xe2 && ((p[1] == 0x80 && p[2] >= 0xaa && p[2] <= 0xae) ||   /* (U+202A-202E, U+2066-2069) */
		                     (p[1] == 0x81 && p[2] >= 0xa6 && p[2] <= 0xa9)))
			return 0;
		if (p[0] == 0xc2 && p[1] < 0xa0)
			return 0;   /* (U+0080-009F) */
	}
	return 1;
}

/* parse optional keys from an a{sv} options dict */
static void parse_chooser_opts(sd_bus_message *m, int *is_dir, char *folder, size_t fn, char *name, size_t nn)
{
	*is_dir = 0;
	folder[0] = 0;
	name[0] = 0;
	if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
		return;
	while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
		const char *k = NULL;
		if (sd_bus_message_read(m, "s", &k) > 0 && k) {
			if (!strcmp(k, "directory")) {
				int b = 0;
				if (sd_bus_message_enter_container(m, 'v', "b") >= 0) {
					sd_bus_message_read(m, "b", &b);
					sd_bus_message_exit_container(m);
					*is_dir = b != 0;
				} else
					sd_bus_message_skip(m, "v");
			} else if (!strcmp(k, "current_name")) {
				const char *s = NULL;
				if (sd_bus_message_enter_container(m, 'v', "s") >= 0) {
					if (sd_bus_message_read(m, "s", &s) > 0 && s && plain_name(s))
						snprintf(name, nn, "%s", s);
					sd_bus_message_exit_container(m);
				} else
					sd_bus_message_skip(m, "v");
			} else if (!strcmp(k, "current_folder")) {
				const void *ptr = NULL;
				size_t len = 0;
				if (sd_bus_message_enter_container(m, 'v', "ay") >= 0) {
					if (sd_bus_message_read_array(m, 'y', &ptr, &len) >= 0 && ptr && len > 0)
						snprintf(folder, fn, "%.*s", (int)len, (const char *)ptr);
					sd_bus_message_exit_container(m);
				} else
					sd_bus_message_skip(m, "v");
			} else
				sd_bus_message_skip(m, "v");
		}
		sd_bus_message_exit_container(m);
	}
	sd_bus_message_exit_container(m);
}

static int reply_uris(sd_bus_message *m, unsigned response, const char *uri)
{
	sd_bus_message *reply = NULL;
	int r = sd_bus_message_new_method_return(m, &reply);
	if (r < 0)
		return r;
	r = sd_bus_message_append(reply, "u", response);
	if (r >= 0)
		r = sd_bus_message_open_container(reply, 'a', "{sv}");
	if (r >= 0 && response == 0 && uri && *uri) {
		r = sd_bus_message_open_container(reply, 'e', "sv");
		if (r >= 0)
			r = sd_bus_message_append(reply, "s", "uris");
		if (r >= 0)
			r = sd_bus_message_open_container(reply, 'v', "as");
		if (r >= 0)
			r = sd_bus_message_open_container(reply, 'a', "s");
		if (r >= 0)
			r = sd_bus_message_append(reply, "s", uri);
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
	}
	if (r >= 0)
		r = sd_bus_message_close_container(reply);
	if (r >= 0)
		r = sd_bus_send(sd_bus_message_get_bus(m), reply, NULL);
	sd_bus_message_unref(reply);
	return r;
}

/* The caller's window, "x11:" and its id in hexadecimal, as the picker's --parent (the dialog stays over it); 0 with
 * none given or one of another kind. */
static int parent_args(const char *parent, char **argv, char *xid, size_t n)
{
	if (!parent || strncmp(parent, "x11:", 4))
		return 0;
	const char *id = parent + 4 + (parent[4] == '0' && (parent[5] == 'x' || parent[5] == 'X') ? 2 : 0);
	if (!*id || strlen(id) >= n || strspn(id, "0123456789abcdefABCDEF") != strlen(id))
		return 0;
	snprintf(xid, n, "%s", id);
	argv[0] = "--parent";
	argv[1] = xid;
	return 2;
}

/* ---------- pickers: run as children, the bus served meanwhile ---------- */

/* a picker that's up (the file dialog, or PickColor's crosshair): the app's call is answered when it's done, or
   once the app closes its request (Request.Close, at the request's handle) */
typedef struct Job {
	sd_bus_message *call;
	sd_bus_slot *req;
	pid_t pid;
	int pidfd, out;   /* (out: -1 once it's read to its end) */
	int color, closed, over;
	size_t len;
	char buf[PATH_MAX];
} Job;

#define MAX_JOBS 8
static Job jobs[MAX_JOBS];

static int pick_color(void);

static int req_close(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	Job *j = ud;
	const char *by = sd_bus_message_get_sender(m), *asked = sd_bus_message_get_sender(j->call);
	if (!by || !asked || strcmp(by, asked))   /* (the portal that asked: no one else) */
		return sd_bus_error_set(err, SD_BUS_ERROR_ACCESS_DENIED, "Not this request's caller");
	j->closed = 1;
	kill(j->pid, SIGTERM);   /* (answered when it's gone) */
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable req_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Close", "", "", req_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

/* the picker started: argv run, or PickColor's crosshair (argv NULL); -1 when it couldn't be */
static int job_start(sd_bus_message *m, const char *handle, char *const argv[])
{
	Job *j = NULL;
	for (int i = 0; i < MAX_JOBS && !j; i++)
		if (!jobs[i].call)
			j = &jobs[i];
	int p[2];
	if (!j || pipe2(p, O_CLOEXEC) != 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 1);
		if (!argv) {
			signal(SIGTERM, SIG_DFL);   /* (ours only leave the bus's loop: it wouldn't end) */
			signal(SIGINT, SIG_DFL);
			_exit(pick_color());
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	int pidfd = pid > 0 ? pidfd_open(pid, 0) : -1;
	if (pidfd < 0) {
		if (pid > 0) {
			kill(pid, SIGKILL);
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
				;
		}
		close(p[0]);
		return -1;
	}
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	*j = (Job){.call = sd_bus_message_ref(m), .pid = pid, .pidfd = pidfd, .out = p[0], .color = !argv};
	sd_bus_add_object_vtable(sd_bus_message_get_bus(m), &j->req, handle, "org.freedesktop.impl.portal.Request",
	                         req_vtable, j);
	return 0;
}

static void job_read(Job *j)
{
	while (j->out >= 0) {
		char t[4096];
		ssize_t r = read(j->out, t, sizeof t);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && errno == EAGAIN)
			return;
		if (r <= 0) {
			close(j->out);
			j->out = -1;
			return;
		}
		size_t k = (size_t)r, room = sizeof j->buf - 1 - j->len;
		if (k > room)
			k = room, j->over = 1;   /* (longer than any path: refused, but read on, so it isn't held up writing) */
		memcpy(j->buf + j->len, t, k);
		j->len += k;
	}
}

/* the picker's gone: what it said, to the app (0: picked; 1: the user cancelled, as the picker says with its 1;
   2: it went wrong, or the app closed the request) */
static void job_done(Job *j)
{
	job_read(j);   /* (what it wrote before it went) */
	int st = 0;
	while (waitpid(j->pid, &st, 0) < 0 && errno == EINTR)
		;
	if (j->out >= 0)
		close(j->out);   /* (something it started may hold it still: not waited for) */
	close(j->pidfd);
	j->buf[j->len] = 0;
	/* (one line and its newline, nothing more: a name with a line break in it, cut at the break, would be another
	   file's, which the app would then be given) */
	int whole = !j->over && j->len > 1 && j->buf[j->len - 1] == '\n' && strcspn(j->buf, "\r\n") == j->len - 1;
	unsigned res = WIFEXITED(st) && WEXITSTATUS(st) == 1 ? 1 : 2;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && whole)
		res = 0, j->buf[j->len - 1] = 0;
	if (j->closed)
		res = 2;
	if (j->color) {
		double c[3];
		char *e = j->buf;
		for (int i = 0; i < 3 && res == 0; i++) {
			c[i] = strtod(e, &e);
			if (!(c[i] >= 0 && c[i] <= 1))
				res = 2;
		}
		if (res == 0)
			sd_bus_reply_method_return(j->call, "ua{sv}", 0u, 1, "color", "(ddd)", c[0], c[1], c[2]);
		else
			sd_bus_reply_method_return(j->call, "ua{sv}", res, 0);
	} else {
		char uri[PATH_MAX * 3];
		if (res == 0)
			path_to_uri(j->buf, uri, sizeof uri);
		reply_uris(j->call, res, res == 0 ? uri : NULL);
	}
	sd_bus_slot_unref(j->req);
	sd_bus_message_unref(j->call);
	*j = (Job){.out = -1, .pidfd = -1};
}

static int fc_open(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent, *title;
	int r = sd_bus_message_read(m, "osss", &handle, &app_id, &parent, &title);
	if (r < 0)
		return r;
	int is_dir = 0;
	char folder[PATH_MAX], name[256];
	parse_chooser_opts(m, &is_dir, folder, sizeof folder, name, sizeof name);
	char *argv[11], xid[24];
	int ac = 0;
	argv[ac++] = "deskpad-explorer";
	argv[ac++] = is_dir ? "--pick-folder" : "--pick-file";
	ac += parent_args(parent, argv + ac, xid, sizeof xid);
	if (title && *title) {
		argv[ac++] = "--title";
		argv[ac++] = (char *)title;
	}
	argv[ac++] = "--";
	if (*folder)
		argv[ac++] = folder;
	argv[ac] = NULL;
	if (job_start(m, handle, argv) < 0)
		return reply_uris(m, 2, NULL);
	return 1;   /* (answered when the dialog's done) */
}

static int fc_save(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent, *title;
	int r = sd_bus_message_read(m, "osss", &handle, &app_id, &parent, &title);
	if (r < 0)
		return r;
	int is_dir = 0;
	char folder[PATH_MAX], name[256];
	parse_chooser_opts(m, &is_dir, folder, sizeof folder, name, sizeof name);
	const char *home = getenv("HOME");
	char *argv[11], xid[24];
	int ac = 0;
	argv[ac++] = "deskpad-explorer";
	argv[ac++] = "--save-file";
	ac += parent_args(parent, argv + ac, xid, sizeof xid);
	if (title && *title) {
		argv[ac++] = "--title";
		argv[ac++] = (char *)title;
	}
	argv[ac++] = "--";
	argv[ac++] = *folder ? folder : (char *)(home ? home : "/");
	if (*name)
		argv[ac++] = name;
	argv[ac] = NULL;
	if (job_start(m, handle, argv) < 0)
		return reply_uris(m, 2, NULL);
	return 1;   /* (answered when the dialog's done) */
}

/* ---------- Screenshot & PickColor ---------- */

/* a pixel's red, green or blue as 0 to 1, by the visual's mask (16-bit and 30-bit screens as well as 24-bit) */
static double level(unsigned long px, unsigned long mask)
{
	if (!mask)
		return 0;
	int sh = __builtin_ctzl(mask);
	return (double)((px & mask) >> sh) / (double)(mask >> sh);
}

static int capture_root_png(const char *path)
{
	Display *d = XOpenDisplay(NULL);
	if (!d)
		return -1;
	int scr = DefaultScreen(d), w = DisplayWidth(d, scr), h = DisplayHeight(d, scr);
	XImage *im = XGetImage(d, RootWindow(d, scr), 0, 0, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
	if (!im) {
		XCloseDisplay(d);
		return -1;
	}
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		XDestroyImage(im);
		XCloseDisplay(d);
		return -1;
	}
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;
	int fast32 = (im->bits_per_pixel == 32 && im->byte_order == LSBFirst &&
	              im->red_mask == 0xff0000UL && im->green_mask == 0x00ff00UL && im->blue_mask == 0x0000ffUL);
	unsigned char *row = fast32 ? NULL : malloc((size_t)w * 3);
	int ok = -1;
	if (png && info && (fast32 || row) && setjmp(png_jmpbuf(png)) == 0) {
		png_init_io(png, fp);
		png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
		             PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
		png_write_info(png, info);
		if (fast32) {
			png_set_bgr(png);
			png_set_filler(png, 0, PNG_FILLER_AFTER);
			for (int y = 0; y < h; y++)
				png_write_row(png, (png_const_bytep)((const unsigned char *)im->data + (size_t)y * (size_t)im->bytes_per_line));
		} else {
			for (int y = 0; y < h; y++) {
				for (int x = 0; x < w; x++) {
					unsigned long px = XGetPixel(im, x, y);
					row[x * 3 + 0] = (unsigned char)(level(px, im->red_mask) * 255 + 0.5);
					row[x * 3 + 1] = (unsigned char)(level(px, im->green_mask) * 255 + 0.5);
					row[x * 3 + 2] = (unsigned char)(level(px, im->blue_mask) * 255 + 0.5);
				}
				png_write_row(png, row);
			}
		}
		png_write_end(png, NULL);
		ok = 0;
	}
	free(row);
	if (png)
		png_destroy_write_struct(&png, info ? &info : NULL);
	if (fclose(fp) != 0)   /* (no room for all of it) */
		ok = -1;
	XDestroyImage(im);
	XCloseDisplay(d);
	return ok;
}

static int sc_shot(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent;
	int r = sd_bus_message_read(m, "oss", &handle, &app_id, &parent);
	if (r < 0)
		return r;
	sd_bus_message_skip(m, "a{sv}");
	/* (in the session's own folder, a memory one, gone at logout: not left on the disk, a whole screen each) */
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char tmpl[PATH_MAX];
	snprintf(tmpl, sizeof tmpl, "%s/deskpad-shot-XXXXXX.png", dir && *dir == '/' ? dir : "/tmp");
	int fd = mkstemps(tmpl, 4);
	if (fd < 0)
		return sd_bus_reply_method_return(m, "ua{sv}", 2u, 0);
	close(fd);
	if (capture_root_png(tmpl) != 0) {
		unlink(tmpl);
		return sd_bus_reply_method_return(m, "ua{sv}", 2u, 0);
	}
	char uri[PATH_MAX * 3];
	path_to_uri(tmpl, uri, sizeof uri);
	return sd_bus_reply_method_return(m, "ua{sv}", 0u, 1, "uri", "s", uri);
}

/* PickColor's child: the colour under a click, on its output as "r g b" (0 to 1); 1 when Escape cancels it */
static int pick_color(void)
{
	Display *d = XOpenDisplay(NULL);
	if (!d)
		return 2;
	Window root = DefaultRootWindow(d);
	Cursor cur = XCreateFontCursor(d, XC_crosshair);
	int res = 2;
	double cr = 0, cg = 0, cb = 0;
	if (XGrabPointer(d, root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, cur, CurrentTime) == GrabSuccess) {
		XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
		res = 1;
		for (;;) {
			XEvent e;
			XNextEvent(d, &e);
			if (e.type == KeyPress && XLookupKeysym(&e.xkey, 0) == XK_Escape)
				break;
			if (e.type == ButtonPress) {
				int scr = DefaultScreen(d);
				int xr = e.xbutton.x_root, yr = e.xbutton.y_root;
				if (e.xbutton.button == Button1 && xr >= 0 && yr >= 0 && xr < DisplayWidth(d, scr) &&
				    yr < DisplayHeight(d, scr)) {
					XImage *im = XGetImage(d, root, xr, yr, 1, 1, AllPlanes, ZPixmap);
					if (im) {
						unsigned long px = XGetPixel(im, 0, 0);
						cr = level(px, im->red_mask);
						cg = level(px, im->green_mask);
						cb = level(px, im->blue_mask);
						XDestroyImage(im);
						res = 0;
					}
				}
				break;
			}
		}
		XUngrabKeyboard(d, CurrentTime);
		XUngrabPointer(d, CurrentTime);
	}
	XFreeCursor(d, cur);
	XCloseDisplay(d);
	if (res == 0 && dprintf(1, "%a %a %a\n", cr, cg, cb) < 0)
		res = 2;
	return res;
}

static int sc_pick_color(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent;
	int r = sd_bus_message_read(m, "oss", &handle, &app_id, &parent);
	if (r < 0)
		return r;
	sd_bus_message_skip(m, "a{sv}");
	if (job_start(m, handle, NULL) < 0)
		return sd_bus_reply_method_return(m, "ua{sv}", 2u, 0);
	return 1;   /* (answered when it's clicked) */
}

/* ---------- Inhibit ---------- */

enum { INHIBIT_LOGOUT = 1, INHIBIT_SWITCH = 2, INHIBIT_SUSPEND = 4, INHIBIT_IDLE = 8 };

/* a request that's held till the app closes it (the portal does it for one that ends), or the portal itself goes */
typedef struct Held {
	struct Held *next;
	sd_bus_slot *req, *left;
	uint32_t cookie;   /* deskpad-notify's (0: nothing to hold back) */
	char by[72];
} Held;
static Held *held;

static int keeper(sd_bus *bus, sd_bus_message **reply, const char *method, const char *types, ...)
{
	sd_bus_message *m = NULL;
	va_list ap;
	va_start(ap, types);
	int r = sd_bus_message_new_method_call(bus, &m, "org.deskpad.KeepAwake", "/org/deskpad/KeepAwake", "org.deskpad.KeepAwake", method);
	if (r >= 0)
		r = sd_bus_message_set_auto_start(m, 0);
	if (r >= 0)
		r = sd_bus_message_appendv(m, types, ap);
	va_end(ap);
	if (r >= 0)
		r = reply ? sd_bus_call(bus, m, 2000000, NULL, reply) : sd_bus_send(bus, m, NULL);
	sd_bus_message_unref(m);
	return r;
}

static void held_drop(sd_bus *bus, Held *h)
{
	for (Held **p = &held; *p; p = &(*p)->next)
		if (*p == h) {
			*p = h->next;
			break;
		}
	if (h->cookie)
		keeper(bus, NULL, "Release", "u", h->cookie);
	sd_bus_slot_unref(h->req);
	sd_bus_slot_unref(h->left);
	free(h);
}

static int held_close(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	Held *h = ud;
	const char *by = sd_bus_message_get_sender(m);
	if (!by || strcmp(by, h->by))   /* (the portal that asked: no one else) */
		return sd_bus_error_set(err, SD_BUS_ERROR_ACCESS_DENIED, "Not this request's caller");
	held_drop(sd_bus_message_get_bus(m), h);
	return sd_bus_reply_method_return(m, "");
}

static int held_left(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)err;
	const char *name, *old, *now;
	if (sd_bus_message_read(m, "sss", &name, &old, &now) > 0 && !*now)
		held_drop(sd_bus_message_get_bus(m), ud);
	return 0;
}

static const sd_bus_vtable held_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Close", "", "", held_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

/* the "reason" of an a{sv} (""), as the app words it */
static const char *reason_of(sd_bus_message *m)
{
	const char *why = "", *k;
	if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
		return why;
	while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
		if (sd_bus_message_read(m, "s", &k) <= 0 || strcmp(k, "reason") || sd_bus_message_read(m, "v", "s", &why) < 0)
			sd_bus_message_skip(m, "v");
		sd_bus_message_exit_container(m);
	}
	sd_bus_message_exit_container(m);
	return why;
}

static int in_inhibit(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud;
	const char *handle, *app_id, *parent, *by = sd_bus_message_get_sender(m);
	uint32_t flags;
	int r = sd_bus_message_read(m, "ossu", &handle, &app_id, &parent, &flags);
	if (r < 0)
		return r;
	const char *why = reason_of(m);
	Held *h = by && strlen(by) < sizeof h->by ? calloc(1, sizeof *h) : NULL;
	if (!h)
		return -ENOMEM;
	snprintf(h->by, sizeof h->by, "%s", by);
	h->next = held, held = h;
	sd_bus *bus = sd_bus_message_get_bus(m);
	/* (logging off and changing users aren't things that happen by themselves here: a window that's asking to save is
	   what stops those) */
	if (flags & (INHIBIT_IDLE | INHIBIT_SUSPEND)) {
		sd_bus_message *reply = NULL;
		if (keeper(bus, &reply, "Hold", "ssb", app_id, why, (flags & INHIBIT_IDLE) != 0) < 0 ||
		    sd_bus_message_read(reply, "u", &h->cookie) < 0) {
			sd_bus_message_unref(reply);
			held_drop(bus, h);
			return sd_bus_error_set(err, SD_BUS_ERROR_FAILED, "deskpad-notify isn't there to hold it");
		}
		sd_bus_message_unref(reply);
	}
	char match[300];
	snprintf(match, sizeof match, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
	         "member='NameOwnerChanged',arg0='%s'", by);
	if ((r = sd_bus_add_object_vtable(bus, &h->req, handle, "org.freedesktop.impl.portal.Request", held_vtable, h)) < 0 ||
	    (r = sd_bus_add_match(bus, &h->left, match, held_left, h)) < 0) {
		held_drop(bus, h);
		return r;
	}
	return sd_bus_reply_method_return(m, "");
}

/* telling an app of the session's state (locked, about to end): not something this has */
static int in_monitor(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	return sd_bus_reply_method_return(m, "u", 2u);
}

static int in_nothing(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	return sd_bus_reply_method_return(m, "");
}

/* ---------- Settings ---------- */

static void load_theme_strings(char *gtk, size_t gn, char *icon, size_t in, char *cursor, size_t cn,
                               char *font, size_t fn, int *prefer_dark, int *reduced_motion)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	snprintf(gtk, gn, "%s", config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	snprintf(icon, in, "%s", config_get(c, "appearance", "icon_theme", "deskpad"));
	snprintf(cursor, cn, "%s", config_get(c, "appearance", "cursor_theme", "deskpad"));
	snprintf(font, fn, "%s", config_get(c, "appearance", "font", "Tahoma 8"));
	if (prefer_dark)
		*prefer_dark = config_bool(c, "appearance", "prefer_dark", 0);
	if (reduced_motion)
		*reduced_motion = !config_bool(c, "appearance", "animations", 1);
	config_free(c);
}

static int ns_match(char **ns, const char *target)
{
	if (!ns || !ns[0])
		return 1;
	for (int i = 0; ns[i]; i++) {
		if (!ns[i][0] || !strcmp(ns[i], "*") || !strcmp(ns[i], target))
			return 1;
		size_t l = strlen(ns[i]);
		if (l > 1 && ns[i][l - 1] == '*' && !strncmp(ns[i], target, l - 1))
			return 1;
	}
	return 0;
}

static int st_read_all(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	char **ns = NULL;
	int r = sd_bus_message_read_strv(m, &ns);
	if (r < 0)
		return r;
	char gtk[64], icon[64], cursor[64], font[128];
	int dark = 0, reduced = 0;
	load_theme_strings(gtk, sizeof gtk, icon, sizeof icon, cursor, sizeof cursor, font, sizeof font, &dark, &reduced);
	uint32_t scheme = dark ? 1u : 2u;
	sd_bus_message *reply = NULL;
	r = sd_bus_message_new_method_return(m, &reply);
	if (r >= 0)
		r = sd_bus_message_open_container(reply, 'a', "{sa{sv}}");
	if (r >= 0 && ns_match(ns, "org.freedesktop.appearance")) {
		r = sd_bus_message_open_container(reply, 'e', "sa{sv}");
		if (r >= 0)
			r = sd_bus_message_append(reply, "s", "org.freedesktop.appearance");
		if (r >= 0)
			r = sd_bus_message_open_container(reply, 'a', "{sv}");
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "color-scheme", "u", scheme);
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "contrast", "u", (uint32_t)0);
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "reduced-motion", "u", (uint32_t)(reduced ? 1 : 0));
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "accent-color", "(ddd)", 0.0, 0.0, 0.502);
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
	}
	if (r >= 0 && ns_match(ns, "org.gnome.desktop.interface")) {
		r = sd_bus_message_open_container(reply, 'e', "sa{sv}");
		if (r >= 0)
			r = sd_bus_message_append(reply, "s", "org.gnome.desktop.interface");
		if (r >= 0)
			r = sd_bus_message_open_container(reply, 'a', "{sv}");
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "gtk-theme", "s", gtk);
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "icon-theme", "s", icon);
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "cursor-theme", "s", cursor);
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "font-name", "s", font);
		if (r >= 0)
			r = sd_bus_message_append(reply, "{sv}", "color-scheme", "s", dark ? "prefer-dark" : "prefer-light");
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
		if (r >= 0)
			r = sd_bus_message_close_container(reply);
	}
	if (r >= 0)
		r = sd_bus_message_close_container(reply);
	if (r >= 0)
		r = sd_bus_send(sd_bus_message_get_bus(m), reply, NULL);
	sd_bus_message_unref(reply);
	if (ns) {
		for (int i = 0; ns[i]; i++)
			free(ns[i]);
		free(ns);
	}
	return r;
}

static int st_read_one(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud;
	const char *ns, *key;
	int r = sd_bus_message_read(m, "ss", &ns, &key);
	if (r < 0)
		return r;
	char gtk[64], icon[64], cursor[64], font[128];
	int dark = 0, reduced = 0;
	load_theme_strings(gtk, sizeof gtk, icon, sizeof icon, cursor, sizeof cursor, font, sizeof font, &dark, &reduced);
	if (!strcmp(ns, "org.freedesktop.appearance")) {
		if (!strcmp(key, "color-scheme"))
			return sd_bus_reply_method_return(m, "v", "u", dark ? (uint32_t)1 : (uint32_t)2);
		if (!strcmp(key, "contrast"))
			return sd_bus_reply_method_return(m, "v", "u", (uint32_t)0);
		if (!strcmp(key, "reduced-motion"))
			return sd_bus_reply_method_return(m, "v", "u", (uint32_t)(reduced ? 1 : 0));
		if (!strcmp(key, "accent-color"))
			return sd_bus_reply_method_return(m, "v", "(ddd)", 0.0, 0.0, 0.502);
	} else if (!strcmp(ns, "org.gnome.desktop.interface")) {
		if (!strcmp(key, "gtk-theme"))
			return sd_bus_reply_method_return(m, "v", "s", gtk);
		if (!strcmp(key, "icon-theme"))
			return sd_bus_reply_method_return(m, "v", "s", icon);
		if (!strcmp(key, "cursor-theme"))
			return sd_bus_reply_method_return(m, "v", "s", cursor);
		if (!strcmp(key, "font-name"))
			return sd_bus_reply_method_return(m, "v", "s", font);
		if (!strcmp(key, "color-scheme"))
			return sd_bus_reply_method_return(m, "v", "s", dark ? "prefer-dark" : "prefer-light");
	}
	return sd_bus_error_set(err, "org.freedesktop.portal.Error.NotFound", "Requested setting not found");
}

/* the settings followed: SettingChanged for what changed, each time deskpad.conf is saved (it's written beside
   and renamed over: its folder's watched) */
typedef struct Looks {
	char gtk[64], icon[64], cursor[64], font[128];
	int dark, reduced;
} Looks;
static Looks looks;
static int conf_fd = -1;

static void looks_load(Looks *l)
{
	load_theme_strings(l->gtk, sizeof l->gtk, l->icon, sizeof l->icon, l->cursor, sizeof l->cursor, l->font,
	                   sizeof l->font, &l->dark, &l->reduced);
}

static void conf_watch(void)
{
	char dir[1024];
	config_path(dir, sizeof dir, "deskpad.conf");
	char *slash = strrchr(dir, '/');
	if (!slash)
		return;
	*slash = 0;
	mkdir(dir, 0755);   /* (a new user's isn't there yet) */
	conf_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (conf_fd >= 0 && inotify_add_watch(conf_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO) < 0) {
		close(conf_fd);
		conf_fd = -1;
	}
	looks_load(&looks);
}

static void changed(sd_bus *bus, const char *ns, const char *key, const char *type, ...)
{
	sd_bus_message *m = NULL;
	va_list ap;
	va_start(ap, type);
	if (sd_bus_message_new_signal(bus, &m, "/org/freedesktop/portal/desktop", "org.freedesktop.impl.portal.Settings",
	                              "SettingChanged") >= 0 &&
	    sd_bus_message_append(m, "ss", ns, key) >= 0 && sd_bus_message_open_container(m, 'v', type) >= 0 &&
	    sd_bus_message_appendv(m, type, ap) >= 0 && sd_bus_message_close_container(m) >= 0)
		sd_bus_send(bus, m, NULL);
	va_end(ap);
	sd_bus_message_unref(m);
}

static void conf_changed(sd_bus *bus)
{
	union {
		struct inotify_event e;
		char b[4096];
	} ev;
	ssize_t n;
	int ours = 0;
	while ((n = read(conf_fd, ev.b, sizeof ev.b)) > 0)
		for (ssize_t o = 0; o + (ssize_t)sizeof(struct inotify_event) <= n;) {
			const struct inotify_event *e = (const struct inotify_event *)(ev.b + o);
			if (e->len && !strcmp(e->name, "deskpad.conf"))
				ours = 1;
			o += (ssize_t)(sizeof *e + e->len);
		}
	if (!ours)
		return;
	Looks was = looks;
	looks_load(&looks);
	const char *gi = "org.gnome.desktop.interface";
	if (was.dark != looks.dark) {
		changed(bus, "org.freedesktop.appearance", "color-scheme", "u", looks.dark ? 1u : 2u);
		changed(bus, gi, "color-scheme", "s", looks.dark ? "prefer-dark" : "prefer-light");
	}
	if (was.reduced != looks.reduced)
		changed(bus, "org.freedesktop.appearance", "reduced-motion", "u", looks.reduced ? 1u : 0u);
	if (strcmp(was.gtk, looks.gtk))
		changed(bus, gi, "gtk-theme", "s", looks.gtk);
	if (strcmp(was.icon, looks.icon))
		changed(bus, gi, "icon-theme", "s", looks.icon);
	if (strcmp(was.cursor, looks.cursor))
		changed(bus, gi, "cursor-theme", "s", looks.cursor);
	if (strcmp(was.font, looks.font))
		changed(bus, gi, "font-name", "s", looks.font);
}

static int prop_u32(sd_bus *bus, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                    sd_bus_error *err)
{
	(void)bus, (void)path, (void)iface, (void)prop, (void)err;
	uint32_t v = (uint32_t)(uintptr_t)ud;
	return sd_bus_message_append(reply, "u", v);
}

static const sd_bus_vtable fc_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("OpenFile", "osssa{sv}", "ua{sv}", fc_open, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SaveFile", "osssa{sv}", "ua{sv}", fc_save, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("version", "u", prop_u32, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END
};

static const sd_bus_vtable sc_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Screenshot", "ossa{sv}", "ua{sv}", sc_shot, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("PickColor", "ossa{sv}", "ua{sv}", sc_pick_color, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("version", "u", prop_u32, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END
};

static const sd_bus_vtable st_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ReadAll", "as", "a{sa{sv}}", st_read_all, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Read", "ss", "v", st_read_one, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ReadOne", "ss", "v", st_read_one, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("SettingChanged", "ssv", 0),
    SD_BUS_PROPERTY("version", "u", prop_u32, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END
};

static const sd_bus_vtable in_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Inhibit", "ossua{sv}", "", in_inhibit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CreateMonitor", "ooss", "u", in_monitor, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("QueryEndResponse", "o", "", in_nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("StateChanged", "oa{sv}", 0),
    SD_BUS_VTABLE_END
};

static volatile sig_atomic_t running = 1;
static void on_sig(int s) { (void)s; running = 0; }

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	sd_bus *bus = NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0) {
		fprintf(stderr, "xdg-desktop-portal-deskpad: cannot connect to session bus: %s\n", strerror(-r));
		return 1;
	}
	sd_bus_slot *s1 = NULL, *s2 = NULL, *s3 = NULL, *s4 = NULL;
	r = sd_bus_add_object_vtable(bus, &s1, "/org/freedesktop/portal/desktop",
	                             "org.freedesktop.impl.portal.FileChooser", fc_vtable, (void *)(uintptr_t)4);
	if (r >= 0)
		r = sd_bus_add_object_vtable(bus, &s2, "/org/freedesktop/portal/desktop",
		                             "org.freedesktop.impl.portal.Screenshot", sc_vtable, (void *)(uintptr_t)2);
	if (r >= 0)
		r = sd_bus_add_object_vtable(bus, &s3, "/org/freedesktop/portal/desktop",
		                             "org.freedesktop.impl.portal.Settings", st_vtable, (void *)(uintptr_t)2);
	if (r >= 0)
		r = sd_bus_add_object_vtable(bus, &s4, "/org/freedesktop/portal/desktop",
		                             "org.freedesktop.impl.portal.Inhibit", in_vtable, NULL);
	if (r >= 0)
		r = sd_bus_request_name(bus, "org.freedesktop.impl.portal.desktop.deskpad", SD_BUS_NAME_REPLACE_EXISTING);
	if (r < 0) {
		fprintf(stderr, "xdg-desktop-portal-deskpad: setup failed: %s\n", strerror(-r));
		sd_bus_slot_unref(s1);
		sd_bus_slot_unref(s2);
		sd_bus_slot_unref(s3);
		sd_bus_slot_unref(s4);
		sd_bus_unref(bus);
		return 1;
	}
	conf_watch();
	while (running) {
		r = sd_bus_process(bus, NULL);
		if (r < 0)
			break;
		if (r > 0)
			continue;
		/* (the bus and the pickers that are up: whichever comes first) */
		struct pollfd pf[2 + 2 * MAX_JOBS];
		int np = 2;
		pf[0] = (struct pollfd){sd_bus_get_fd(bus), (short)sd_bus_get_events(bus), 0};
		pf[1] = (struct pollfd){conf_fd, POLLIN, 0};
		for (int i = 0; i < MAX_JOBS; i++)
			if (jobs[i].call) {
				pf[np++] = (struct pollfd){jobs[i].pidfd, POLLIN, 0};
				pf[np++] = (struct pollfd){jobs[i].out, POLLIN, 0};   /* (-1 once read: left out) */
			}
		struct timespec left = {0};
		uint64_t until = UINT64_MAX, now = (uint64_t)now_ms() * 1000;
		if (sd_bus_get_timeout(bus, &until) >= 0 && until != UINT64_MAX && until > now)
			left.tv_sec = (time_t)((until - now) / 1000000), left.tv_nsec = (long)((until - now) % 1000000) * 1000;
		/* (told to end, it hears of it only as it waits: not just before, to wait on) */
		sigset_t ends, was;
		sigemptyset(&ends), sigaddset(&ends, SIGINT), sigaddset(&ends, SIGTERM);
		sigprocmask(SIG_BLOCK, &ends, &was);
		int n = running ? ppoll(pf, (nfds_t)np, until == UINT64_MAX ? NULL : &left, &was) : 0, e = errno;
		sigprocmask(SIG_SETMASK, &was, NULL);
		if (n < 0 && e == EINTR)
			continue;
		if (n < 0)
			break;
		if (pf[1].revents)
			conf_changed(bus);
		for (int i = 0, k = 2; i < MAX_JOBS; i++)
			if (jobs[i].call) {
				if (pf[k + 1].revents)
					job_read(&jobs[i]);
				if (pf[k].revents)
					job_done(&jobs[i]);
				k += 2;
			}
	}
	for (int i = 0; i < MAX_JOBS; i++)   /* (no one to answer to now: the pickers go too) */
		if (jobs[i].call)
			kill(jobs[i].pid, SIGTERM);
	while (held)
		held_drop(bus, held);
	sd_bus_slot_unref(s1);
	sd_bus_slot_unref(s2);
	sd_bus_slot_unref(s3);
	sd_bus_slot_unref(s4);
	sd_bus_unref(bus);
	return 0;
}

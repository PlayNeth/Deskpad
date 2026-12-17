/* xdg-desktop-portal-deskpad: native XDG Desktop Portal backend for Deskpad using sd-bus.
 * Implements FileChooser (via deskpad-explorer --pick-file/--pick-folder/--save-file),
 * Screenshot & PickColor (via X11 + libpng / deskpad-screenshot), and Settings (color-scheme, accent, theme). */
#define _GNU_SOURCE
#include "config.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <png.h>
#include <systemd/sd-bus.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void path_to_uri(const char *path, char *out, size_t n)
{
	size_t o = (size_t)snprintf(out, n, "file://");
	for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < n; p++) {
		if (isalnum(*p) || *p == '/' || *p == '-' || *p == '_' || *p == '.' || *p == '~')
			out[o++] = (char)*p;
		else
			o += (size_t)snprintf(out + o, n - o, "%%%02X", *p);
	}
	if (o < n)
		out[o] = 0;
}

static int run_picker(char *const argv[], char *out, size_t outn)
{
	out[0] = 0;
	int p[2];
	if (pipe(p) != 0)
		return 2;
	pid_t pid = fork();
	if (pid == 0) {
		close(p[0]);
		dup2(p[1], 1);
		close(p[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return 2;
	}
	size_t len = 0;
	for (;;) {
		ssize_t r = read(p[0], out + len, outn - 1 - len);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		len += (size_t)r;
		if (len >= outn - 1)
			break;
	}
	close(p[0]);
	out[len] = 0;
	/* (one path and its newline, nothing more: a name with a line break in it, cut at the break, would be another
	   file's, which the app would then be given) */
	int whole = len > 1 && out[len - 1] == '\n' && strcspn(out, "\r\n") == len - 1;
	out[whole ? len - 1 : 0] = 0;
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	/* (0: picked; 1: the user cancelled, as the picker says with its 1; 2: it went wrong) */
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && *out)
		return 0;
	return WIFEXITED(st) && WEXITSTATUS(st) == 1 ? 1 : 2;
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
	if (!parent || strncmp(parent, "x11:", 4) || !parent[4] || strlen(parent + 4) >= n ||
	    strspn(parent + 4, "0123456789abcdefABCDEFxX") != strlen(parent + 4))
		return 0;
	snprintf(xid, n, "%s", parent + 4);
	argv[0] = "--parent";
	argv[1] = xid;
	return 2;
}

static int fc_open(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent, *title;
	int r = sd_bus_message_read(m, "osss", &handle, &app_id, &parent, &title);
	if (r < 0)
		return r;
	int is_dir = 0;
	char folder[PATH_MAX], name[256], picked[PATH_MAX], uri[PATH_MAX * 3];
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
	int res = run_picker(argv, picked, sizeof picked);
	if (res == 0)
		path_to_uri(picked, uri, sizeof uri);
	return reply_uris(m, (unsigned)res, res == 0 ? uri : NULL);
}

static int fc_save(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent, *title;
	int r = sd_bus_message_read(m, "osss", &handle, &app_id, &parent, &title);
	if (r < 0)
		return r;
	int is_dir = 0;
	char folder[PATH_MAX], name[256], picked[PATH_MAX], uri[PATH_MAX * 3];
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
	int res = run_picker(argv, picked, sizeof picked);
	if (res == 0)
		path_to_uri(picked, uri, sizeof uri);
	return reply_uris(m, (unsigned)res, res == 0 ? uri : NULL);
}

/* ---------- Screenshot & PickColor ---------- */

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
					row[x * 3 + 0] = (unsigned char)((px >> 16) & 0xff);
					row[x * 3 + 1] = (unsigned char)((px >> 8) & 0xff);
					row[x * 3 + 2] = (unsigned char)(px & 0xff);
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
	fclose(fp);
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
	char tmpl[] = "/tmp/deskpad-shot-XXXXXX.png";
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

static int sc_pick_color(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *handle, *app_id, *parent;
	int r = sd_bus_message_read(m, "oss", &handle, &app_id, &parent);
	if (r < 0)
		return r;
	sd_bus_message_skip(m, "a{sv}");
	Display *d = XOpenDisplay(NULL);
	if (!d)
		return sd_bus_reply_method_return(m, "ua{sv}", 2u, 0);
	Window root = DefaultRootWindow(d);
	Cursor cur = XCreateFontCursor(d, XC_crosshair);
	int got = 0;
	double cr = 0, cg = 0, cb = 0;
	if (XGrabPointer(d, root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, cur, CurrentTime) == GrabSuccess) {
		XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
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
						cr = (double)((px >> 16) & 0xff) / 255.0;
						cg = (double)((px >> 8) & 0xff) / 255.0;
						cb = (double)(px & 0xff) / 255.0;
						XDestroyImage(im);
						got = 1;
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
	if (!got)
		return sd_bus_reply_method_return(m, "ua{sv}", 1u, 0);
	return sd_bus_reply_method_return(m, "ua{sv}", 0u, 1, "color", "(ddd)", cr, cg, cb);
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
	sd_bus_slot *s1 = NULL, *s2 = NULL, *s3 = NULL;
	r = sd_bus_add_object_vtable(bus, &s1, "/org/freedesktop/portal/desktop",
	                             "org.freedesktop.impl.portal.FileChooser", fc_vtable, (void *)(uintptr_t)4);
	if (r >= 0)
		r = sd_bus_add_object_vtable(bus, &s2, "/org/freedesktop/portal/desktop",
		                             "org.freedesktop.impl.portal.Screenshot", sc_vtable, (void *)(uintptr_t)2);
	if (r >= 0)
		r = sd_bus_add_object_vtable(bus, &s3, "/org/freedesktop/portal/desktop",
		                             "org.freedesktop.impl.portal.Settings", st_vtable, (void *)(uintptr_t)2);
	if (r >= 0)
		r = sd_bus_request_name(bus, "org.freedesktop.impl.portal.desktop.deskpad", SD_BUS_NAME_REPLACE_EXISTING);
	if (r < 0) {
		fprintf(stderr, "xdg-desktop-portal-deskpad: setup failed: %s\n", strerror(-r));
		sd_bus_slot_unref(s1);
		sd_bus_slot_unref(s2);
		sd_bus_slot_unref(s3);
		sd_bus_unref(bus);
		return 1;
	}
	while (running) {
		r = sd_bus_process(bus, NULL);
		if (r < 0)
			break;
		if (r > 0)
			continue;
		r = sd_bus_wait(bus, 1000000);
		if (r < 0 && r != -EINTR)
			break;
	}
	sd_bus_slot_unref(s1);
	sd_bus_slot_unref(s2);
	sd_bus_slot_unref(s3);
	sd_bus_unref(bus);
	return 0;
}

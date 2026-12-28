/* Windows: taking them on (a frame around each), focus, stacking, minimize, maximize, close. */
#include "deskpad.h"
#include "util.h"

#include <X11/Xatom.h>
#include <ctype.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <X11/XKBlib.h>
#include <unistd.h>

Client *clients;
Client *active;
Client *stack[1024];
int nstack;
int cur_desktop = 0, num_desktops = 1;
/* the frames' real stacking order, bottom first (for _NET_CLIENT_LIST_STACKING) */
static Client *zorder[1024];
static int nz;

static void z_remove(Client *c)
{
	for (int i = 0; i < nz; i++)
		if (zorder[i] == c) {
			memmove(zorder + i, zorder + i + 1, (size_t)(nz - i - 1) * sizeof *zorder);
			nz--;
			return;
		}
}

static void z_top(Client *c)
{
	z_remove(c);
	if (nz < (int)(sizeof zorder / sizeof *zorder))
		zorder[nz++] = c;
}

Client *find_client(Window w)
{
	for (Client *c = clients; c; c = c->next)
		if (c->win == w || c->frame == w)
			return c;
	return NULL;
}

static void stack_remove(Client *c)
{
	for (int i = 0; i < nstack; i++)
		if (stack[i] == c) {
			memmove(stack + i, stack + i + 1, (size_t)(nstack - i - 1) * sizeof *stack);
			nstack--;
			return;
		}
}

static void stack_push_top(Client *c)
{
	stack_remove(c);
	if (nstack == (int)(sizeof stack / sizeof *stack))
		return;
	memmove(stack + 1, stack, (size_t)nstack * sizeof *stack);
	stack[0] = c;
	nstack++;
}

static int has_atom(Window w, Atom prop, Atom want)
{
	Atom real, *list = NULL;
	int fmt, found = 0;
	unsigned long n, after;
	if (XGetWindowProperty(dpy, w, prop, 0, 64, False, XA_ATOM, &real, &fmt, &n, &after,
	                       (unsigned char **)&list) == Success && list) {
		for (unsigned long i = 0; fmt == 32 && i < n; i++)
			found |= list[i] == want;
		XFree(list);
	}
	return found;
}

static void set_wm_state(Client *c, long state)
{
	long data[] = {state, None};
	XChangeProperty(dpy, c->win, atoms[WM_STATE], atoms[WM_STATE], 32, PropModeReplace, (unsigned char *)data, 2);
}

static void set_net_state(Client *c)
{
	Atom st[5];
	int n = 0;
	if (c->above)
		st[n++] = atoms[NET_WM_STATE_ABOVE];
	if (c->fullscreen)
		st[n++] = atoms[NET_WM_STATE_FULLSCREEN];
	if (c->maximized) {
		st[n++] = atoms[NET_WM_STATE_MAXIMIZED_VERT];
		st[n++] = atoms[NET_WM_STATE_MAXIMIZED_HORZ];
	}
	if (c->iconic)
		st[n++] = atoms[NET_WM_STATE_HIDDEN];
	XChangeProperty(dpy, c->win, atoms[NET_WM_STATE], XA_ATOM, 32, PropModeReplace, (unsigned char *)st, n);
}

static void send_protocol(Client *c, Atom proto)
{
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = c->win;
	e.xclient.message_type = atoms[WM_PROTOCOLS];
	e.xclient.format = 32;
	e.xclient.data.l[0] = (long)proto;
	e.xclient.data.l[1] = CurrentTime;
	XSendEvent(dpy, c->win, False, NoEventMask, &e);
}

/* ICCCM: after we move a window, tell it where it is */
static void send_configure(Client *c)
{
	XConfigureEvent ce = {0};
	ce.type = ConfigureNotify;
	ce.display = dpy;
	ce.event = c->win;
	ce.window = c->win;
	ce.x = c->x;
	ce.y = c->y;
	ce.width = c->w;
	ce.height = c->h;
	ce.border_width = 0;
	ce.above = None;
	XSendEvent(dpy, c->win, False, StructureNotifyMask, (XEvent *)&ce);
}

void client_update_title(Client *c)
{
	Atom real;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	c->title[0] = 0;
	if (XGetWindowProperty(dpy, c->win, atoms[NET_WM_NAME], 0, 256, False, atoms[UTF8_STRING], &real, &fmt, &n,
	                       &after, &data) == Success && data && n) {
		snprintf(c->title, sizeof c->title, "%s", (char *)data);
		/* a long title cut off mid-character: drop the broken piece */
		size_t len = strlen(c->title);
		if (len == sizeof c->title - 1) {
			size_t k = len;
			while (k > 0 && ((unsigned char)c->title[k - 1] & 0xc0) == 0x80)
				k--;
			if (k > 0 && ((unsigned char)c->title[k - 1] & 0xc0) == 0xc0) {
				unsigned char lead = (unsigned char)c->title[k - 1];
				size_t need = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : 2;
				if (len - (k - 1) < need)
					c->title[k - 1] = 0;
			}
		}
	} else {
		char *name = NULL;
		if (XFetchName(dpy, c->win, &name) && name) {
			/* WM_NAME is Latin-1: widen it to UTF-8 */
			size_t o = 0;
			for (unsigned char *p = (unsigned char *)name; *p && o + 3 < sizeof c->title; p++) {
				if (*p < 0x80)
					c->title[o++] = (char)*p;
				else {
					c->title[o++] = (char)(0xc0 | (*p >> 6));
					c->title[o++] = (char)(0x80 | (*p & 0x3f));
				}
			}
			c->title[o] = 0;
			XFree(name);
		}
	}
	if (data)
		XFree(data);
	if (!c->title[0])
		snprintf(c->title, sizeof c->title, _("Untitled"));
}

static void focus_next_down(const Client *but);
static void maximized_geometry(Client *c);
static void snapped_geometry(Client *c, int side, int m);

/* _MOTIF_WM_HINTS {flags, functions, decorations, input mode, status}: decorations 0 (with its
 * flag bit 2 set) means the app draws its own title bar and borders (GTK headerbars, browsers) */
static int has_no_frame(Window w)
{
	Atom real;
	int fmt, none = 0;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, w, atoms[MOTIF_WM_HINTS], 0, 5, False, AnyPropertyType, &real, &fmt, &n, &after,
	                       &data) == Success && data && fmt == 32 && n >= 3) {
		long *v = (long *)data;
		none = (v[0] & 2) && v[2] == 0;
	}
	if (data)
		XFree(data);
	return none;
}

/* a long property, or `fallback` */
static long get_cardinal(Window w, Atom prop, long fallback)
{
	Atom real;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	long v = fallback;
	if (XGetWindowProperty(dpy, w, prop, 0, 1, False, XA_CARDINAL, &real, &fmt, &n, &after, &data) == Success &&
	    data && n == 1 && fmt == 32)
		v = *(long *)data;
	if (data)
		XFree(data);
	return v;
}

int client_alive(const Client *c)
{
	for (const Client *k = clients; k; k = k->next)
		if (k == c)
			return 1;
	return 0;
}

int client_own_alt(const Client *c)
{
	return get_cardinal(c->win, atoms[DESKPAD_OWN_ALT], 0) != 0;
}

/* the process a window belongs to, when it's on this machine (_NET_WM_PID with WM_CLIENT_MACHINE ours) */
int client_pid(const Client *c, long *pid)
{
	*pid = get_cardinal(c->win, atoms[NET_WM_PID], 0);
	if (*pid <= 0)
		return 0;
	char host[256] = "";
	XTextProperty tp;
	int local = 1;
	if (gethostname(host, sizeof host) == 0 && XGetWMClientMachine(dpy, c->win, &tp)) {
		host[sizeof host - 1] = 0;
		local = tp.value && !strcmp((const char *)tp.value, host);
		XFree(tp.value);
	}
	return local;
}

/* GTK draws the window: a GtkApplication window (it names its app on the window), or a process that has
 * GTK 3 or 4 loaded. Browsers and Electron apps load GTK too; the few that draw their own buttons can
 * be listed by class in ~/.config/deskpad/no-frame to keep them unframed. */
static int is_gtk(Window w)
{
	Atom real;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, w, atoms[GTK_APPLICATION_ID], 0, 1, False, AnyPropertyType, &real, &fmt, &n, &after,
	                       &data) == Success && data) {
		XFree(data);
		return 1;
	}
	if (data)
		XFree(data);
	long pid = get_cardinal(w, atoms[NET_WM_PID], 0);
	if (pid <= 0)
		return 0;
	char path[64], line[512];
	snprintf(path, sizeof path, "/proc/%ld/maps", pid);
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;   /* (another machine's window, or gone already) */
	int gtk = 0;
	while (!gtk && fgets(line, sizeof line, f))
		gtk = strstr(line, "/libgtk-3.so") || strstr(line, "/libgtk-4.so");
	fclose(f);
	return gtk;
}

/* listed by WM_CLASS (class or instance, any case) in ~/.config/deskpad/no-frame: left unframed */
static int listed_no_frame(Window w)
{
	XClassHint ch = {0};
	if (!XGetClassHint(dpy, w, &ch))
		return 0;
	char path[1024], line[256];
	config_path(path, sizeof path, "no-frame");
	int found = 0;
	FILE *f = fopen(path, "r");
	if (f) {
		while (!found && fgets(line, sizeof line, f)) {
			char *s = line, *e;
			while (isspace((unsigned char)*s))
				s++;
			e = s + strlen(s);
			while (e > s && isspace((unsigned char)e[-1]))
				*--e = 0;
			if (*s && *s != '#')
				found = (ch.res_class && !strcasecmp(s, ch.res_class)) || (ch.res_name && !strcasecmp(s, ch.res_name));
		}
		fclose(f);
	}
	XFree(ch.res_name);
	XFree(ch.res_class);
	return found;
}

/* GTK or not, worked out the first time it matters (only windows that ask for no frame are asked):
 * a GTK app's dialogs count as GTK too */
static int client_is_gtk(Client *c)
{
	if (c->gtk < 0) {
		c->gtk = 0;   /* (for now: a window chain that loops back here stops) */
		Client *parent = c->transient_for ? find_client(c->transient_for) : NULL;
		c->gtk = (parent && parent != c && client_is_gtk(parent)) || is_gtk(c->win);
	}
	return c->gtk;
}

/* no frame when the app asks for none, except GTK windows while Deskpad is the settings manager: those
 * were told to leave out their own buttons, so the frame brings them back (the Windows 2000 caption) */
static int wants_no_frame(Client *c)
{
	int rn = rules_no_frame(c->win);
	if (rn >= 0)
		return rn;
	if (!has_no_frame(c->win))
		return 0;
	return !(xsettings_decorating() && client_is_gtk(c) && !listed_no_frame(c->win));
}

void client_update_motif(Client *c)
{
	int nf = wants_no_frame(c);
	if (nf == c->no_frame)
		return;
	c->no_frame = nf;
	if (c->fullscreen)
		return;   /* (applies when full screen ends) */
	c->decorated = !nf;
	if (c->maximized)
		maximized_geometry(c);
	client_apply(c);   /* the client stays where it is; the frame grows or shrinks around it */
}

/* The window menu's "Use the Program's Own Title Bar": for a window that asks for no frame and is given one all
 * the same (a GTK program's, while Deskpad draws those: an Electron app with buttons of its own ends up with two
 * title bars). 0: not such a window; 1: framed; 2: left without, its class being on the list. */
int client_own_title_bar(Client *c)
{
	if (rules_no_frame(c->win) >= 0 || !has_no_frame(c->win) || !xsettings_decorating() || !client_is_gtk(c))
		return 0;
	return listed_no_frame(c->win) ? 2 : 1;
}

/* its class put on the list (~/.config/deskpad/no-frame, the Control Panel's too) or taken off it, and every
 * window framed or not as the list now says */
void client_keep_own_title_bar(Client *c, int on)
{
	XClassHint ch = {0};
	if (!XGetClassHint(dpy, c->win, &ch))
		return;
	const char *cls = ch.res_class && *ch.res_class ? ch.res_class : ch.res_name;
	char path[1024], *lines[1024];
	int n = 0;
	config_path(path, sizeof path, "no-frame");
	char *text = config_read_text(path, 1 << 20), *next = text;
	for (char *line; next && *next && n < 1023;) {   /* (the others stay, and the comments) */
		char name[256];
		line = strsep(&next, "\n");
		snprintf(name, sizeof name, "%s", line);
		const char *s = trimmed(name);
		if ((ch.res_class && !strcasecmp(s, ch.res_class)) || (ch.res_name && !strcasecmp(s, ch.res_name)))
			continue;
		line[strcspn(line, "\r")] = 0;
		lines[n++] = line;
	}
	if (on && cls && *cls)
		lines[n++] = (char *)cls;
	if (cls && *cls)
		config_save_lines(path, lines, n);
	free(text);
	XFree(ch.res_name);
	XFree(ch.res_class);
	for (Client *o = clients; o; o = o->next)
		client_update_motif(o);
}

/* which program the window belongs to, for grouping and pinning on the taskbar (again when the app
 * list has been rebuilt since) */
void client_app(Client *c)
{
	if (c->group_key && c->app_gen == apps_generation())
		return;
	c->app_gen = apps_generation();
	free(c->app_id);
	free(c->group_key);
	c->app_id = c->group_key = NULL;
	XClassHint ch = {0};
	XGetClassHint(dpy, c->win, &ch);
	char gtk[256] = "", exe[256] = "", link[64];
	Atom real;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, c->win, atoms[GTK_APPLICATION_ID], 0, 64, False, AnyPropertyType, &real, &fmt, &n,
	                       &after, &data) == Success && data && fmt == 8)
		snprintf(gtk, sizeof gtk, "%.*s", (int)n, (char *)data);
	if (data)
		XFree(data);
	long pid = get_cardinal(c->win, atoms[NET_WM_PID], 0);
	if (pid > 0) {   /* (the running program's file name) */
		char target[512];
		snprintf(link, sizeof link, "/proc/%ld/exe", pid);
		ssize_t len = readlink(link, target, sizeof target - 1);
		if (len > 0) {
			target[len] = 0;
			const char *slash = strrchr(target, '/');
			snprintf(exe, sizeof exe, "%.255s", slash ? slash + 1 : target);
		}
	}
	const char *id = apps_match(ch.res_class, ch.res_name, gtk, exe);
	char key[300];
	if (id) {
		c->app_id = strdup(id);
		snprintf(key, sizeof key, "%s", id);
	} else   /* (no desktop file: its windows group by class) */
		snprintf(key, sizeof key, "class:%.250s", ch.res_class ? ch.res_class : ch.res_name ? ch.res_name : "?");
	c->group_key = strdup(key);
	XFree(ch.res_name);
	XFree(ch.res_class);
}

/* the taskbar icon: the window's own (_NET_WM_ICON), else the theme's by its class, else none */
void client_update_icon(Client *c)
{
	if (c->icon) {
		taskbar_forget_icon(c->icon);
		XRenderFreePicture(dpy, c->icon);
	}
	if (c->icon32)
		XRenderFreePicture(dpy, c->icon32);
	c->theme_icon = 0;
	c->theme_icon32 = 0;
	draw_at(0, 0, wm_pct);   /* (at the text size: they're drawn in logical pixels, as the taskbar and title bars are) */
	c->icon = icons_for_window(c->win, 16);
	c->icon32 = icons_for_window(c->win, 32);
	if (c->icon && c->icon32) {
		draw_at_end();
		return;
	}
	XClassHint ch = {0};
	if (XGetClassHint(dpy, c->win, &ch)) {
		char name[256];
		const char *tries[2] = {ch.res_name, ch.res_class};
		for (int i = 0; i < 2 && (!c->theme_icon || !c->theme_icon32); i++) {
			if (!tries[i])
				continue;
			snprintf(name, sizeof name, "%s", tries[i]);
			for (char *p = name; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			if (!c->icon && !c->theme_icon)
				c->theme_icon = icons_lookup(name, 16);   /* (the theme cache's: not ours to free) */
			if (!c->icon32 && !c->theme_icon32)
				c->theme_icon32 = icons_lookup(name, 32);
		}
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	draw_at_end();
}

void client_update_hints(Client *c)
{
	XSizeHints sh_ = {0};
	long supplied;
	c->minw = c->minh = 1;
	c->maxw = c->maxh = 0;
	c->incw = c->inch = 1;
	c->basew = c->baseh = 0;
	if (XGetWMNormalHints(dpy, c->win, &sh_, &supplied)) {
		if (sh_.flags & PMinSize)
			c->minw = sh_.min_width, c->minh = sh_.min_height;
		else if (sh_.flags & PBaseSize)
			c->minw = sh_.base_width, c->minh = sh_.base_height;
		if (sh_.flags & PMaxSize)
			c->maxw = sh_.max_width, c->maxh = sh_.max_height;
		if (sh_.flags & PResizeInc)
			c->incw = sh_.width_inc > 0 ? sh_.width_inc : 1, c->inch = sh_.height_inc > 0 ? sh_.height_inc : 1;
		if (sh_.flags & PBaseSize)
			c->basew = sh_.base_width, c->baseh = sh_.base_height;
	}
	if (c->minw < 1)
		c->minw = 1;
	if (c->minh < 1)
		c->minh = 1;
	XWMHints *wh = XGetWMHints(dpy, c->win);
	c->accepts_input = !wh || !(wh->flags & InputHint) || wh->input;
	if (wh)
		XFree(wh);
	Atom *protos = NULL;
	int n = 0;
	c->can_delete = c->can_take_focus = c->can_ping = 0;
	if (XGetWMProtocols(dpy, c->win, &protos, &n)) {
		for (int i = 0; i < n; i++) {
			c->can_delete |= protos[i] == atoms[WM_DELETE_WINDOW];
			c->can_take_focus |= protos[i] == atoms[WM_TAKE_FOCUS];
			c->can_ping |= protos[i] == atoms[NET_WM_PING];
		}
		XFree(protos);
	}
}

/* sizes the client accepts: its minimum, maximum and resize steps (terminals: whole cells); none past what X's
   coordinates reach, whatever it says its minimum is */
#define MAX_SIDE 32000
void client_constrain(Client *c, int *w, int *h)
{
	if (c->incw > 1)
		*w = c->basew + (*w - c->basew) / c->incw * c->incw;
	if (c->inch > 1)
		*h = c->baseh + (*h - c->baseh) / c->inch * c->inch;
	if (*w < c->minw)
		*w = c->minw;
	if (*h < c->minh)
		*h = c->minh;
	if (c->maxw > 0 && *w > c->maxw)
		*w = c->maxw;
	if (c->maxh > 0 && *h > c->maxh)
		*h = c->maxh;
	*w = clampi(*w, 1, MAX_SIDE), *h = clampi(*h, 1, MAX_SIDE);
}

void client_apply(Client *c)
{
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	XMoveResizeWindow(dpy, c->frame, c->x - l, c->y - t, (unsigned)(c->w + l + r), (unsigned)(c->h + t + b));
	XMoveResizeWindow(dpy, c->win, l, t, (unsigned)c->w, (unsigned)c->h);
	long ext[4] = {l, r, t, b};
	XChangeProperty(dpy, c->win, atoms[NET_FRAME_EXTENTS], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)ext, 4);
	send_configure(c);
	frame_draw(c);
	switcher_uncovered();
}

/* keeps a window's caption on screen: as much of the window as fits, never off the top or left
 * (`decorated`: measured with its frame, as it is or as it will be again) */
static void keep_within(int ax, int ay, int aw, int ah, int *x, int *y, int w, int h, int decorated)
{
	int l = decorated ? BORDER : 0, r = l, b = l, t = decorated ? BORDER + TITLE_H + TITLE_GAP : 0;
	if (*x + w + r > ax + aw)
		*x = ax + aw - w - r;
	if (*y + h + b > ay + ah)
		*y = ay + ah - h - b;
	if (*x - l < ax)
		*x = ax + l;
	if (*y - t < ay)
		*y = ay + t;
}

static void keep_on_screen(int *x, int *y, int w, int h, int decorated)
{
	int ax, ay, aw, ah;
	area_around(*x, *y, w, h, &ax, &ay, &aw, &ah);
	keep_within(ax, ay, aw, ah, x, y, w, h, decorated);
}

/* a window of one size (a splash screen, a calculator), or a dialog that's nobody's: not a program's main
 * window, whose place is remembered */
static int small_fry(const Client *c)
{
	return c->dialog || client_fixed_size(c);
}

/* a new window's place: where it asked; else, on the monitor the pointer is on (where it was started from), in the
 * middle for a dialog or a window of one size (a step down and across from another that's exactly there), and
 * cascading from the top left for the rest, made smaller when it's larger than the monitor has room for */
static void place(Client *c, const XWindowAttributes *wa, const XSizeHints *hints, long supplied)
{
	int ax, ay, aw, ah, l, r, t, b, px, py, wx, wy;
	static int cascade;
	Window rw, cw;
	unsigned mask;
	monitor_area(XQueryPointer(dpy, root, &rw, &cw, &px, &py, &wx, &wy, &mask) ? monitor_at(px, py) : 0, &ax, &ay,
	             &aw, &ah);
	frame_extents(c, &l, &r, &t, &b);
	int asked = supplied && (hints->flags & (USPosition | PPosition)) && (wa->x || wa->y);
	Client *parent = c->transient_for ? find_client(c->transient_for) : NULL;
	if (parent) {   /* dialogs: centred over their window */
		c->x = parent->x + (parent->w - c->w) / 2;
		c->y = parent->y + (parent->h - c->h) / 2;
		keep_on_screen(&c->x, &c->y, c->w, c->h, c->decorated);
		return;
	} else if (asked) {
		c->x = wa->x;
		c->y = wa->y;
		keep_on_screen(&c->x, &c->y, c->w, c->h, c->decorated);
		return;
	} else if (small_fry(c)) {
		int step = TITLE_H + BORDER + 4;
		c->x = ax + (aw - c->w - l - r) / 2 + l;
		c->y = ay + (ah - c->h - t - b) / 2 + t;
		for (int k = 0; k < 8; k++) {
			const Client *o = clients;
			while (o && !(o != c && !o->iconic && o->x == c->x && o->y == c->y))
				o = o->next;
			if (!o)
				break;
			c->x += step, c->y += step;
		}
	} else {
		int step = TITLE_H + BORDER + 4;
		if (c->w + l + r > aw && aw - l - r >= c->minw)   /* (a window that can be resized, and wouldn't fit) */
			c->w = aw - l - r;
		if (c->h + t + b > ah && ah - t - b >= c->minh)
			c->h = ah - t - b;
		c->x = ax + l + 22 + cascade * step;
		c->y = ay + t + 22 + cascade * step;
		if (c->x + c->w + r > ax + aw || c->y + c->h + b > ay + ah) {
			cascade = 0;
			c->x = ax + l + 22;
			c->y = ay + t + 22;
		}
		cascade = (cascade + 1) % 8;
	}
	keep_within(ax, ay, aw, ah, &c->x, &c->y, c->w, c->h, c->decorated);
}

/* one of our programs' windows: it's told once its place is settled, draws itself as it'll be, and says when it has, so it
   comes up whole and not at the size it was made with, or empty (the toolkit's: common/ui.c). One that's slow about it is
   shown as it is after WAIT_MS */
#define WAIT_MS 500
static int draws_first(const Client *c)
{
	return get_cardinal(c->win, atoms[DESKPAD_DRAWN], -1) >= 0;
}

Client *manage(Window w, const XWindowAttributes *wa)
{
	Client *c = calloc(1, sizeof *c);
	if (!c)
		return NULL;
	c->win = w;
	c->w = wa->width;
	c->h = wa->height;
	/* (its property changes heard before they're read: one made meanwhile, a new title say, isn't missed; its unmaps
	   and destroys come through the frame's SubstructureNotify: one notice each) */
	XSelectInput(dpy, w, PropertyChangeMask | FocusChangeMask);
	Window tf = None;
	if (XGetTransientForHint(dpy, w, &tf) && tf != None && tf != w)
		c->transient_for = tf;
	c->dialog = c->transient_for || has_atom(w, atoms[NET_WM_WINDOW_TYPE], atoms[NET_WM_WINDOW_TYPE_DIALOG]);
	client_update_hints(c);
	client_update_title(c);
	c->gtk = -1;   /* (not known yet: see client_is_gtk) */
	c->no_frame = wants_no_frame(c);
	c->on_desktop = get_cardinal(w, XInternAtom(dpy, "_DESKPAD_ON_DESKTOP", False), 0) != 0;
	c->decorated = !c->no_frame;
	client_update_icon(c);
	client_app(c);
	XSizeHints hints = {0};
	long supplied = 0;
	XGetWMNormalHints(dpy, w, &hints, &supplied);
	client_constrain(c, &c->w, &c->h);
	place(c, wa, &hints, supplied);
	int restore_max = 0;   /* (its program's last window's place, when there's one to go back to) */
	if (!small_fry(c))   /* (...which neither goes where its program's main window was, nor says where that is) */
		place_key_init(c);
	if (place_restore(c, supplied && (hints.flags & USPosition), &restore_max))
		keep_on_screen(&c->x, &c->y, c->w, c->h, c->decorated);

	if (active && !scanning)
		switcher_snap(active);   /* (before the new one comes up over it) */
	XSetWindowAttributes fa = {0};
	fa.background_pixel = pixel(C_FACE);
	fa.bit_gravity = NorthWestGravity;   /* (resized, the frame keeps its picture until it's drawn again: no blink) */
	fa.event_mask = SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask | ButtonReleaseMask |
	                PointerMotionMask | ExposureMask | LeaveWindowMask;
	fa.override_redirect = True;
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	c->frame = XCreateWindow(dpy, root, c->x - l, c->y - t, (unsigned)(c->w + l + r), (unsigned)(c->h + t + b), 0,
	                         CopyFromParent, InputOutput, CopyFromParent,
	                         CWBackPixel | CWBitGravity | CWEventMask | CWOverrideRedirect, &fa);
	z_top(c);   /* (a new window starts on top of its siblings) */
	XSetWindowBorderWidth(dpy, w, 0);
	XAddToSaveSet(dpy, w);
	XReparentWindow(dpy, w, c->frame, l, t);
	c->ignore_unmaps = 0;
	/* clicks on an unfocused window focus it first (the click still reaches the app) */
	XGrabButton(dpy, AnyButton, AnyModifier, w, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
	frame_alt_grab(c);

	if (c->app_id && !c->dialog) {   /* (a program started: its first window, for the Start menu's most used) */
		int running = 0;
		for (const Client *o = clients; o && !running; o = o->next)
			running = o->app_id && !strcmp(o->app_id, c->app_id);
		if (!running)
			frequent_count(c->app_id);
	}
	Client **tail = &clients;
	while (*tail)
		tail = &(*tail)->next;
	*tail = c;

	c->above = has_atom(w, atoms[NET_WM_STATE], atoms[NET_WM_STATE_ABOVE]);
	if (has_atom(w, atoms[NET_WM_STATE], atoms[NET_WM_STATE_FULLSCREEN]))
		client_fullscreen(c, 1);
	else if (client_covers_screen(c)) {
		client_fullscreen(c, 1);
		c->auto_fullscreen = 1;
	}
	else if ((restore_max || (has_atom(w, atoms[NET_WM_STATE], atoms[NET_WM_STATE_MAXIMIZED_VERT]) &&
	                          has_atom(w, atoms[NET_WM_STATE], atoms[NET_WM_STATE_MAXIMIZED_HORZ]))) && !c->dialog)
		client_toggle_max(c);
	c->desktop = cur_desktop;
	folders_client(c);
	if (c->folders && !scanning) {   /* (opened again as the session starts: on the desktop it was on) */
		int d = (int)get_cardinal(w, atoms[NET_WM_DESKTOP], cur_desktop);
		c->desktop = d >= -1 && d < num_desktops ? d : cur_desktop;
	}
	if (c->transient_for) {
		Client *p = find_client(c->transient_for);
		if (p)
			c->desktop = p->desktop;
	}
	rules_apply(c);
	client_apply(c);
	unsigned long dw = c->desktop < 0 ? 0xFFFFFFFFUL : (unsigned long)c->desktop;
	XChangeProperty(dpy, c->win, atoms[NET_WM_DESKTOP], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&dw, 1);

	XWMHints *wh = XGetWMHints(dpy, w);
	int start_iconic = wh && (wh->flags & StateHint) && wh->initial_state == IconicState;
	if (wh)
		XFree(wh);
	if (start_iconic) {   /* stays unmapped until its taskbar button is clicked */
		c->iconic = 1;
		if (nstack < (int)(sizeof stack / sizeof *stack))
			stack[nstack++] = c;   /* minimized: the bottom of the Alt+Tab order */
		set_wm_state(c, IconicState);
	} else if (!client_on_desktop(c, cur_desktop)) {
		if (nstack < (int)(sizeof stack / sizeof *stack))
			stack[nstack++] = c;
		set_wm_state(c, NormalState);
	} else {
		XMapWindow(dpy, w);
		set_wm_state(c, NormalState);
		if (!scanning && draws_first(c)) {   /* (its place is settled: drawn for it, then shown) */
			c->waiting = now_ms();
			stack_push_top(c);
			if (active)
				stack_push_top(active);
			XEvent m = {.xclient = {.type = ClientMessage, .window = w, .message_type = atoms[DESKPAD_DRAWN], .format = 32}};
			XSendEvent(dpy, w, False, NoEventMask, &m);
		} else
			client_appear(c);
	}
	set_net_state(c);
	clients_update_ewmh();
	taskbar_draw();
	if (!scanning && !c->dialog)
		sound_event("open");
	return c;
}

void client_appear(Client *c)
{
	c->waiting = 0;
	if (c->iconic || !client_on_desktop(c, cur_desktop))   /* (sent away meanwhile) */
		return;
	XMapWindow(dpy, c->frame);
	client_raise(c);
	if (client_would_steal(c)) {
		/* someone is typing in another program's window: this one opens under it, and its taskbar button lights up */
		client_raise(active);
		client_wants_attention(c, 1);
	} else
		client_focus(c);
}

int clients_waiting_tick(void)
{
	long now = now_ms(), next = -1;
	for (Client *c = clients; c; c = c->next) {
		long left = c->waiting ? WAIT_MS - (now - c->waiting) : -1;
		if (c->waiting && left <= 0)
			client_appear(c);
		else if (left > 0 && (next < 0 || left < next))
			next = left;
	}
	return (int)next;
}

/* (typing isn't interrupted, further down: when a key was last pressed (ms), and in which window) */
static long typed_at;
static Client *typed_in;
static int typed_ends;      /* (it was Enter or Escape: what comes next was probably asked for by it) */

void unmanage(Client *c, int how)
{
	if (typed_in == c)
		typed_in = NULL;
	if (!c->dialog && !power_ending())
		sound_event("close");
	place_save(c);
	Client **pp = &clients;
	while (*pp && *pp != c)
		pp = &(*pp)->next;
	if (*pp)
		*pp = c->next;
	stack_remove(c);
	z_remove(c);
	frame_forget(c);
	switcher_forget(c);
	switcher_drop_snap(c);
	switcher_uncovered();
	if (how != UNMANAGE_DESTROYED) {   /* (the click grab and the save set: ours to undo while the window's there) */
		XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
		XRemoveFromSaveSet(dpy, c->win);
	}
	if (how == UNMANAGE_RELEASE) {   /* (out of the frame, back where it was: the app's to show again) */
		XReparentWindow(dpy, c->win, root, c->x, c->y);
		set_wm_state(c, WithdrawnState);
	}
	XDestroyWindow(dpy, c->frame);
	surface_free(&c->buf);
	if (c->icon) {
		taskbar_forget_icon(c->icon);
		XRenderFreePicture(dpy, c->icon);
	}
	if (c->icon32)
		XRenderFreePicture(dpy, c->icon32);
	free(c->app_id);
	free(c->group_key);
	free(c->place_key);
	if (active == c) {
		active = NULL;
		focus_next_down(NULL);
	}
	free(c);
	clients_update_ewmh();
	taskbar_draw();
}

/* ---- typing isn't interrupted ---- */


/* (something was started from Deskpad itself, the Start menu or a hot key: what opens next was asked for) */
void client_typing_over(void)
{
	typed_at = 0;
}

void client_typed(int keycode)
{
	KeySym sym = XkbKeycodeToKeysym(dpy, (KeyCode)keycode, 0, 0);
	if (IsModifierKey(sym))
		return;
	XkbStateRec held;   /* (Ctrl+S, Alt+F: a command given, and what it opens was asked for) */
	if (XkbGetState(dpy, XkbUseCoreKbd, &held) == Success && (held.mods & (ControlMask | Mod1Mask | Mod4Mask))) {
		typed_at = 0;
		return;
	}
	typed_at = now_ms();
	typed_in = active;
	typed_ends = sym == XK_Return || sym == XK_KP_Enter || sym == XK_Escape;
}

/* 1 when c taking the keyboard now would take it from under someone's fingers: a key was pressed within the last
 * second in the window that's still the active one, it wasn't Enter (a command just given opens what it opens),
 * and c isn't that window's own (its dialog, or another window of the same program) */
int client_would_steal(const Client *c)
{
	if (!active || active == c || typed_in != active || typed_ends || now_ms() - typed_at > 1000)
		return 0;
	if (c->transient_for == active->win || active->transient_for == c->win)
		return 0;
	long mine = 0, theirs = 0;
	if (client_pid(c, &mine) && client_pid(active, &theirs) && mine == theirs)
		return 0;
	if (c->group_key && active->group_key && !strcmp(c->group_key, active->group_key))
		return 0;
	return 1;
}

void client_wants_attention(Client *c, int on)
{
	if (c->attention == (on != 0))
		return;
	c->attention = c->lit = on != 0, c->attention_at = now_ms();
	taskbar_draw();
}

/* its button flashes three times, as Windows' did, and stays lit */
int attention_tick(void)
{
	enum { HALF = 500, FLASHES = 3 };
	const long now = now_ms(), all = 2 * HALF * FLASHES;
	int next = -1, changed = 0;
	for (Client *c = clients; c; c = c->next) {
		if (!c->attention)
			continue;
		const long t = now - c->attention_at;
		const int lit = t < 0 || t >= all || t / HALF % 2 == 0;
		changed |= lit != c->lit, c->lit = lit;
		if (t >= 0 && t < all)
			next = next < 0 ? (int)(HALF - t % HALF) : imin(next, (int)(HALF - t % HALF));
	}
	if (changed)
		taskbar_draw();
	return next;
}

/* The window with the focus has its clicks to itself, but the middle one when it isn't to paste: Deskpad has that first,
 * with the pointer held still, and passes it on when there's nothing left to paste. What's selected in X (PRIMARY, not the
 * clipboard) is simply no one's any more by the time the program hears of the click, whatever it's made with. */
void client_middle_grab(Client *c)
{
	if (settings.middle_paste)
		XUngrabButton(dpy, Button2, AnyModifier, c->win);
	else
		XGrabButton(dpy, Button2, AnyModifier, c->win, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
}

void client_click(Client *c, const XButtonEvent *e)
{
	if (c != active) {   /* (into an unfocused window: focused first) */
		client_raise(c);
		client_focus(c);
	}
	if (e->button == Button2 && !settings.middle_paste && XGetSelectionOwner(dpy, XA_PRIMARY) != None)
		XSetSelectionOwner(dpy, XA_PRIMARY, None, CurrentTime);
	XAllowEvents(dpy, ReplayPointer, e->time);
}

void client_focus(Client *c)
{
	Client *old = active;
	if (c && (c->iconic || (!c->accepts_input && !c->can_take_focus)))
		return;   /* (a window that never takes the keyboard, an on-screen keyboard: the one typed in stays active) */
	if (old && old != c)
		switcher_snap(old);
	if (c)
		c->attention = c->lit = 0;
	active = c;
	if (old && old != c) {
		XGrabButton(dpy, AnyButton, AnyModifier, old->win, False, ButtonPressMask, GrabModeSync, GrabModeAsync,
		            None, None);
		frame_draw(old);
	}
	if (c) {
		XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
		if (!settings.middle_paste)
			client_middle_grab(c);
		if (c->accepts_input)
			XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
		if (c->can_take_focus)
			send_protocol(c, atoms[WM_TAKE_FOCUS]);
		frame_draw(c);
		stack_push_top(c);
		XChangeProperty(dpy, root, atoms[NET_ACTIVE_WINDOW], XA_WINDOW, 32, PropModeReplace,
		                (unsigned char *)&c->win, 1);
	} else {
		XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
		XDeleteProperty(dpy, root, atoms[NET_ACTIVE_WINDOW]);
	}
	taskbar_draw();
}

/* like Windows: the next window down on this desktop gets the focus, but `but` (going) and those that never take the
   keyboard; with none, no window has it */
static void focus_next_down(const Client *but)
{
	for (int i = 0; i < nstack; i++)
		if (stack[i] != but && !stack[i]->iconic && client_on_desktop(stack[i], cur_desktop) &&
		    (stack[i]->accepts_input || stack[i]->can_take_focus)) {
			client_focus(stack[i]);
			return;
		}
	client_focus(NULL);
}

/* above everything else: it, or a dialog of one that is */
static int stays_above(const Client *c)
{
	if (c->above)
		return 1;
	const Client *p = c->transient_for ? find_client(c->transient_for) : NULL;
	return p && p != c && p->above;
}

/* the lowest full-screen window on monitor m (or across them all) that's always on top too, as long as no ordinary window is
   over it (Alt+Esc sends one to the back): the taskbar there goes under it (None: over everything) */
Window client_over_taskbar(int m)
{
	Window over = None;
	for (int i = nz - 1; i >= 0; i--) {
		const Client *c = zorder[i];
		if (c->iconic || !client_on_desktop(c, cur_desktop))
			continue;
		if (!stays_above(c))
			break;
		if (c->fullscreen && (monitor_of(c) == m || (c->w >= sw && c->h >= sh)))
			over = c->frame;
	}
	return over;
}

static void raise_with_dialogs(Client *c)
{
	XRaiseWindow(dpy, c->frame);
	z_top(c);
	for (Client *d = clients; d; d = d->next)   /* (its dialogs stay above it) */
		if (d->transient_for == c->win && d != c && !d->iconic) {
			XRaiseWindow(dpy, d->frame);
			z_top(d);
		}
}

void client_raise(Client *c)
{
	if (!c)
		return;
	if (active && active != c)
		switcher_snap(active);   /* (the last moment it's surely all on show) */
	raise_with_dialogs(c);
	switcher_uncovered();
	/* the always-on-top ones stay over it, their dialogs over them */
	if (!stays_above(c))
		for (Client *a = clients; a; a = a->next)
			if (a->above && !a->iconic)
				raise_with_dialogs(a);
	if (!c->fullscreen)
		taskbar_on_top();   /* (except over a full-screen game) */
	clients_update_ewmh();
}

void client_set_above(Client *c, int on)
{
	if (!c || c->above == !!on)
		return;
	c->above = !!on;
	set_net_state(c);
	client_raise(on ? c : active ? active : c);
}

void client_activate(Client *c)
{
	if (!c)
		return;
	if (!client_on_desktop(c, cur_desktop) && c->desktop >= 0)
		desktop_switch(c->desktop);
	if (c->iconic) {
		if (active && active != c)
			switcher_snap(active);   /* (the last moment it's on show: the restored one comes up over it) */
		sound_event("restore");
		c->iconic = 0;
		XMapWindow(dpy, c->win);
		XMapWindow(dpy, c->frame);
		switcher_uncovered();
		set_wm_state(c, NormalState);
		set_net_state(c);
	}
	client_raise(c);
	client_focus(c);
}

void client_iconify(Client *c)
{
	if (!c || c->iconic)
		return;
	switcher_snap(c);
	frame_moveresize(c, 0, 0, 11);   /* (a drag of it: over, the pointer let go) */
	sound_event("minimize");
	c->iconic = 1;
	if (client_on_desktop(c, cur_desktop))   /* (on another desktop it's unmapped already: no notice comes of it) */
		c->ignore_unmaps++;
	XUnmapWindow(dpy, c->frame);
	XUnmapWindow(dpy, c->win);
	switcher_uncovered();
	set_wm_state(c, IconicState);
	set_net_state(c);
	/* minimized windows go to the end of the Alt+Tab order */
	stack_remove(c);
	if (nstack < (int)(sizeof stack / sizeof *stack))
		stack[nstack++] = c;
	if (active == c)
		focus_next_down(c);
	taskbar_draw();
}

/* like Windows 2000: the sizing border goes off screen, the caption stays; the monitor it's on, filled */
static void maximized_geometry(Client *c)
{
	int ax, ay, aw, ah;
	monitor_area(monitor_of(c), &ax, &ay, &aw, &ah);
	int cap = c->no_frame ? 0 : TITLE_H + TITLE_GAP;   /* (an app's own title bar: the whole area) */
	c->x = ax;
	c->y = ay + cap;
	c->w = aw;
	c->h = ah - cap;
}

void client_toggle_max(Client *c)
{
	if (!c || c->dialog || c->fullscreen || client_fixed_size(c))
		return;
	sound_event(c->maximized ? "restore" : "maximize");
	if (c->maximized) {
		c->maximized = 0;
		c->x = c->sx, c->y = c->sy, c->w = c->sw, c->h = c->sh;
	} else {
		if (!c->snapped)   /* (snapped: its place before that is the one to go back to) */
			c->sx = c->x, c->sy = c->y, c->sw = c->w, c->sh = c->h;
		c->snapped = SNAP_NONE;
		c->maximized = 1;
		maximized_geometry(c);
	}
	set_net_state(c);
	client_apply(c);
}

/* half or quarter of monitor m's work area, frame and all */
static void snapped_geometry(Client *c, int side, int m)
{
	int rx, ry, fw, fh, l, r, t, b;
	snap_rect(side, m, &rx, &ry, &fw, &fh);
	frame_extents(c, &l, &r, &t, &b);
	int w = fw - l - r, h = fh - t - b;
	client_constrain(c, &w, &h);
	c->x = rx + l;
	c->y = ry + t;
	c->w = w, c->h = h;
}

void client_snap(Client *c, int side, int m)
{
	if (!c || c->dialog || c->fullscreen || client_fixed_size(c))
		return;
	if (side == SNAP_NONE) {   /* back where it was */
		if (!c->snapped)
			return;
		c->snapped = SNAP_NONE;
		c->x = c->sx, c->y = c->sy, c->w = c->sw, c->h = c->sh;
	} else {
		if (!c->snapped && !c->maximized)
			c->sx = c->x, c->sy = c->y, c->sw = c->w, c->sh = c->h;
		c->maximized = 0;
		c->snapped = side;
		snapped_geometry(c, side, m);
	}
	set_net_state(c);
	client_apply(c);
}

/* to the next monitor (or the one before), as it is there: maximized or snapped filling it, else at the same
   place in it, as far as it fits */
void client_to_monitor(Client *c, int dir)
{
	int n = monitor_count();
	if (!c || c->fullscreen || n < 2)
		return;
	int from = monitor_of(c), to = ((from + dir) % n + n) % n;
	int fx, fy, fw, fh, tx, ty, tw, th;
	monitor_area(from, &fx, &fy, &fw, &fh);
	monitor_area(to, &tx, &ty, &tw, &th);
	int *gx = c->maximized || c->snapped ? &c->sx : &c->x, *gy = c->maximized || c->snapped ? &c->sy : &c->y;
	*gx = tx + (*gx - fx) * tw / (fw > 0 ? fw : 1);   /* (its normal place: moved along, in proportion) */
	*gy = ty + (*gy - fy) * th / (fh > 0 ? fh : 1);
	if (c->maximized) {
		c->x = tx + (tw - c->w) / 2, c->y = ty + (th - c->h) / 2;   /* (its middle on the new one: maximized_geometry
		                                                                goes by that) */
		maximized_geometry(c);
	} else if (c->snapped)
		snapped_geometry(c, c->snapped, to);
	else
		keep_on_screen(&c->x, &c->y, c->w, c->h, c->decorated);
	if (c->maximized || c->snapped)
		keep_on_screen(&c->sx, &c->sy, c->sw, c->sh, !c->no_frame);
	client_apply(c);
	client_activate(c);
}

/* ---- windows that stopped answering ---- */

/* _NET_WM_PING: a program that's working answers at once (its toolkit does); one that's hung doesn't */
void client_ping(Client *c)
{
	if (!c || !c->can_ping || c->ping_at)
		return;
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = c->win;
	e.xclient.message_type = atoms[WM_PROTOCOLS];
	e.xclient.format = 32;
	e.xclient.data.l[0] = (long)atoms[NET_WM_PING];
	e.xclient.data.l[1] = CurrentTime;
	e.xclient.data.l[2] = (long)c->win;
	XSendEvent(dpy, c->win, False, NoEventMask, &e);
	c->ping_at = now_ms();
	if (!c->ping_at)
		c->ping_at = 1;
}

/* the icon theme's another now: Deskpad's own windows read it again (others don't know the message) */
void client_icons_changed(Window w)
{
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = w;
	e.xclient.message_type = XInternAtom(dpy, "_DESKPAD_ICONS", False);
	e.xclient.format = 32;
	XSendEvent(dpy, w, False, NoEventMask, &e);
}

/* the answer comes to the root window: the window it was about stops waiting */
int client_pong(XClientMessageEvent *e)
{
	if (e->message_type != atoms[WM_PROTOCOLS] || (Atom)e->data.l[0] != atoms[NET_WM_PING] || e->window != root)
		return 0;
	Client *c = find_client((Window)e->data.l[2]);
	if (c)
		c->ping_at = 0;
	return 1;
}

/* closed 5 seconds ago and still not answering: as Windows did, offered to be ended (Task Manager asks).
   ms until it wants to be called again (-1: no window waited for) */
int clients_ping_tick(void)
{
	long now = now_ms();
	int next = -1;
	for (Client *c = clients; c; c = c->next) {
		if (c->ping_at && now - c->ping_at < 5000) {
			int left = (int)(5000 - (now - c->ping_at));
			if (next < 0 || left < next)
				next = left;
		}
		if (c->ping_at && now - c->ping_at >= 5000) {
			c->ping_at = 0;
			char cmd[640], title[300];
			long pid = 0;
			if (!client_pid(c, &pid))
				continue;
			shell_quote(title, sizeof title, c->title);
			snprintf(cmd, sizeof cmd, "exec deskpad-taskmgr --not-responding %ld %s", pid, title);
			spawn(cmd);
		}
	}
	return next;
}

static int covers(const Client *c, int x, int y, int w, int h)
{
	return !c->decorated && c->x <= x && c->y <= y && c->x + c->w >= x + w && c->y + c->h >= y + h;
}

/* a window without a frame that covers the whole of its monitor: a game in "borderless full screen", which never
 * says it's full screen (no _NET_WM_STATE_FULLSCREEN): made so, so the taskbar stays under it */
int client_covers_screen(const Client *c)
{
	int x, y, w, h;
	monitor_rect(monitor_of(c), &x, &y, &w, &h);
	return !c->fullscreen && covers(c, x, y, w, h);
}

/* full screen: the monitor it's on, filled; or all of them, for one that spread itself over them all */
static void full_geometry(Client *c)
{
	if (covers(c, 0, 0, sw, sh))
		c->x = 0, c->y = 0, c->w = sw, c->h = sh;
	else
		monitor_rect(monitor_of(c), &c->x, &c->y, &c->w, &c->h);
}

/* without a compositor a window's covered parts aren't kept anywhere: reading them gives what covers them. So only
 * the part of it on the screen that nothing stacked over it covers: any window over it, managed or not (a
 * notification, a tooltip, another program's popup), rules it out, except one across a whole edge of what's left
 * (a taskbar, on any monitor), which just trims that edge off */
int client_visible_part(const Client *c, int *x, int *y, int *w, int *h, Window skip)
{
	if (c->iconic || !client_on_desktop(c, cur_desktop))
		return 0;
	int x0 = c->x > 0 ? c->x : 0, y0 = c->y > 0 ? c->y : 0;
	int x1 = c->x + c->w < sw ? c->x + c->w : sw, y1 = c->y + c->h < sh ? c->y + c->h : sh;
	if (x1 <= x0 || y1 <= y0)
		return 0;
	Window r, p, *kids = NULL;
	unsigned n = 0;
	if (!XQueryTree(dpy, root, &r, &p, &kids, &n))
		return 0;
	unsigned i = 0;
	while (i < n && kids[i] != c->frame)
		i++;
	int ok = i < n;
	for (i++; ok && i < n && x1 > x0 && y1 > y0; i++) {   /* (the windows stacked over it, lowest first) */
		if (kids[i] == skip)
			continue;
		int ox0, oy0, ox1, oy1;
		Client *o = find_client(kids[i]);
		if (o && o->frame == kids[i]) {   /* (ours: known without asking the server) */
			if (o->iconic || !client_on_desktop(o, cur_desktop))
				continue;
			int l, rr, t, b;
			frame_extents(o, &l, &rr, &t, &b);
			ox0 = o->x - l, oy0 = o->y - t, ox1 = o->x + o->w + rr, oy1 = o->y + o->h + b;
		} else {
			XWindowAttributes wa;
			if (!XGetWindowAttributes(dpy, kids[i], &wa) || wa.map_state != IsViewable || wa.class == InputOnly)
				continue;
			ox0 = wa.x, oy0 = wa.y, ox1 = wa.x + wa.width + 2 * wa.border_width, oy1 = wa.y + wa.height + 2 * wa.border_width;
		}
		if (ox0 >= x1 || ox1 <= x0 || oy0 >= y1 || oy1 <= y0)
			continue;   /* (not over it) */
		if (ox0 <= x0 && ox1 >= x1 && (oy0 <= y0 || oy1 >= y1)) {   /* across it at its top or bottom: trimmed */
			if (oy0 <= y0)
				y0 = oy1 < y1 ? oy1 : y1;
			else
				y1 = oy0;
		} else if (oy0 <= y0 && oy1 >= y1 && (ox0 <= x0 || ox1 >= x1)) {   /* down a side of it */
			if (ox0 <= x0)
				x0 = ox1 < x1 ? ox1 : x1;
			else
				x1 = ox0;
		} else
			ok = 0;
	}
	if (kids)
		XFree(kids);
	if (!ok || x1 <= x0 || y1 <= y0)
		return 0;
	*x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
	return 1;
}

/* the stacking after something came up over everything (the Start menu, its taskbar): a full-screen window
 * that has the focus goes back over the taskbar, as it was */
void clients_restack(void)
{
	if (active && active->fullscreen && !active->iconic) {
		XRaiseWindow(dpy, active->frame);
		z_top(active);
		clients_update_ewmh();
	} else
		taskbar_on_top();
}

/* a place and size asked for while full screen: the ones it goes back to when that ends (a game going to a window, under
 * Wine: it asks for its size first, then to be full screen no more). Not the monitor's own asked for again, its corner or its
 * size: they may come one at a time, and what isn't asked for stays */
void client_asked_while_full(Client *c, const XConfigureRequestEvent *e)
{
	int place = (e->value_mask & (CWX | CWY)) != 0, size = (e->value_mask & (CWWidth | CWHeight)) != 0;
	int x = e->value_mask & CWX ? e->x : c->x, y = e->value_mask & CWY ? e->y : c->y;
	int w = e->value_mask & CWWidth ? e->width : size ? c->sw : c->w, h = e->value_mask & CWHeight ? e->height : size ? c->sh : c->h;
	int mx, my, mw, mh;
	monitor_rect(monitor_at(x + w / 2, y + h / 2), &mx, &my, &mw, &mh);
	if ((!place && !size) || (size ? w >= mw && h >= mh : x == mx && y == my))
		return;
	if (e->value_mask & CWX)
		c->sx = x;
	if (e->value_mask & CWY)
		c->sy = y;
	if (size)
		c->sw = w, c->sh = h;
	keep_on_screen(&c->sx, &c->sy, c->sw, c->sh, !c->no_frame);   /* (a size in the corner: its title bar too) */
}

void client_fullscreen(Client *c, int on)
{
	if (!c || !!on == c->fullscreen)
		return;
	frame_moveresize(c, 0, 0, 11);   /* (a drag of it: over, where it's got to) */
	if (on) {
		if (!c->maximized && !c->snapped)
			c->sx = c->x, c->sy = c->y, c->sw = c->w, c->sh = c->h;
		c->snapped = SNAP_NONE;
		c->fullscreen = 1;
		full_geometry(c);
		c->decorated = 0;   /* (no_frame stays: it's the app's wish, back when full screen ends) */
		XRaiseWindow(dpy, c->frame);
		z_top(c);
	} else {
		c->fullscreen = 0;
		c->auto_fullscreen = 0;
		c->decorated = !c->no_frame;
		if (c->maximized) {   /* back to maximized; sx.. still hold the size before that */
			maximized_geometry(c);
		} else {
			c->x = c->sx, c->y = c->sy, c->w = c->sw, c->h = c->sh;
			/* (its size limits may have changed meanwhile; not if they're still those of its being full screen) */
			int w = c->w, h = c->h, mx, my, mw, mh;
			client_constrain(c, &w, &h);
			monitor_rect(monitor_of(c), &mx, &my, &mw, &mh);
			if (w < mw || h < mh)
				c->w = w, c->h = h;
		}
		taskbar_on_top();
	}
	set_net_state(c);
	client_apply(c);
	taskbar_draw();
}

void clients_screen_resized(void)
{
	for (Client *c = clients; c; c = c->next) {
		if (c->fullscreen) {
			full_geometry(c);
		} else if (c->maximized) {
			maximized_geometry(c);
		} else if (c->snapped) {
			snapped_geometry(c, c->snapped, monitor_of(c));
		} else {
			keep_on_screen(&c->x, &c->y, c->w, c->h, !c->no_frame);
		}
		/* where it goes back to after maximize, snapping or full screen must be reachable too */
		if (c->maximized || c->fullscreen || c->snapped)
			keep_on_screen(&c->sx, &c->sy, c->sw, c->sh, !c->no_frame);
		client_apply(c);
	}
	taskbar_on_top();
	for (Client *c = clients; c; c = c->next)   /* (a full-screen window still covers the taskbar) */
		if (c->fullscreen && !c->iconic) {
			XRaiseWindow(dpy, c->frame);
			z_top(c);
		}
}

void client_close(Client *c)
{
	if (!c)
		return;
	if (c->can_delete) {
		send_protocol(c, atoms[WM_DELETE_WINDOW]);
		client_ping(c);   /* (still there and not answering in a while: offered to be ended) */
	} else
		XKillClient(dpy, c->win);
}

/* a menu of ours goes from over them: Deskpad's own programs' windows aren't filled there by the server meanwhile, which
   would be seen as a blink of gray before they draw there again (their own menus do the same: ui_uncovering) */
void clients_uncovering(int on)
{
	for (Client *c = clients; c; c = c->next)
		if (c->place_key && !c->iconic && !strncmp(c->place_key, "Deskpad.", 8)) {
			if (on)
				XSetWindowBackgroundPixmap(dpy, c->win, None);
			else
				XSetWindowBackground(dpy, c->win, pixel(C_FACE));
		}
}

void clients_update_ewmh(void)
{
	Window list[1024];
	int n = 0;
	for (Client *c = clients; c && n < 1024; c = c->next)
		list[n++] = c->win;
	XChangeProperty(dpy, root, atoms[NET_CLIENT_LIST], XA_WINDOW, 32, PropModeReplace, (unsigned char *)list, n);
	/* stacking: bottom to top */
	n = 0;
	for (int i = 0; i < nz; i++)
		list[n++] = zorder[i]->win;
	XChangeProperty(dpy, root, atoms[NET_CLIENT_LIST_STACKING], XA_WINDOW, 32, PropModeReplace,
	                (unsigned char *)list, n);
}

void focus_next(int dir)
{
	if (!nstack)
		return;
	/* Alt+Tab goes to the window under the active one (the top one when nothing is active);
	 * Alt+Shift+Tab to the bottom one */
	int top_active = active && stack[0] == active;
	if (top_active && nstack < 2)
		return;
	Client *c = dir > 0 ? stack[top_active ? 1 : 0] : stack[nstack - 1];
	client_activate(c);
}

static void lower_client(Client *c)
{
	if (!c || c->iconic)
		return;
	if (desktop_win) {
		XWindowChanges wc = {.sibling = desktop_win, .stack_mode = Above};
		XConfigureWindow(dpy, c->frame, CWSibling | CWStackMode, &wc);
	} else
		XLowerWindow(dpy, c->frame);
	z_remove(c);
	if (nz < (int)(sizeof zorder / sizeof *zorder)) {
		memmove(zorder + 1, zorder, (size_t)nz * sizeof *zorder);
		zorder[0] = c;
		nz++;
	}
}

void focus_cycle(int dir)
{
	if (!nstack)
		return;
	if (dir > 0) {
		Client *cur = active;
		Client *next = NULL;
		for (int i = 0; i < nstack; i++)
			if (stack[i] != cur && !stack[i]->iconic && client_on_desktop(stack[i], cur_desktop)) {
				next = stack[i];
				break;
			}
		if (!next)
			for (int i = 0; i < nstack; i++)
				if (stack[i] != cur && client_on_desktop(stack[i], cur_desktop)) {
					next = stack[i];
					break;
				}
		if (!next)
			return;
		if (cur) {
			lower_client(cur);
			stack_remove(cur);
			if (nstack < (int)(sizeof stack / sizeof *stack))
				stack[nstack++] = cur;
		}
		client_activate(next);
		return;
	}
	Client *prev = NULL;
	for (int i = nstack - 1; i >= 0; i--)
		if (stack[i] != active && !stack[i]->iconic && client_on_desktop(stack[i], cur_desktop)) {
			prev = stack[i];
			break;
		}
	if (!prev)
		for (int i = nstack - 1; i >= 0; i--)
			if (stack[i] != active && client_on_desktop(stack[i], cur_desktop)) {
				prev = stack[i];
				break;
			}
	if (prev)
		client_activate(prev);
}

/* ---------- virtual desktops ---------- */

int client_on_desktop(const Client *c, int d)
{
	return c && (c->desktop < 0 || c->desktop == d);
}

static void update_desktop_ewmh(void)
{
	long nd = num_desktops, cd = cur_desktop;
	XChangeProperty(dpy, root, atoms[NET_NUMBER_OF_DESKTOPS], XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)&nd, 1);
	XChangeProperty(dpy, root, atoms[NET_CURRENT_DESKTOP], XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)&cd, 1);
	workarea_tell();
}

void client_set_desktop(Client *c, int d)
{
	if (!c)
		return;
	if (d >= num_desktops)
		d = num_desktops - 1;
	if (d < -1)
		d = -1;
	if (c->desktop == d)
		return;
	int was_vis = !c->iconic && client_on_desktop(c, cur_desktop);
	c->desktop = d;
	unsigned long dw = d < 0 ? 0xFFFFFFFFUL : (unsigned long)d;
	XChangeProperty(dpy, c->win, atoms[NET_WM_DESKTOP], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&dw, 1);
	int now_vis = !c->iconic && client_on_desktop(c, cur_desktop);
	if (was_vis && !now_vis) {
		frame_moveresize(c, 0, 0, 11);
		c->ignore_unmaps++;
		XUnmapWindow(dpy, c->frame);
		XUnmapWindow(dpy, c->win);
		if (active == c)
			focus_next_down(c);
	} else if (!was_vis && now_vis) {
		XMapWindow(dpy, c->win);
		XMapWindow(dpy, c->frame);
	}
	taskbar_draw();
}

void desktop_switch(int d)
{
	if (d < 0 || d >= num_desktops || d == cur_desktop)
		return;
	switcher_close(0);
	menu_close();
	if (active)
		switcher_snap(active);
	switcher_uncovered();
	int old = cur_desktop;
	cur_desktop = d;
	for (Client *c = clients; c; c = c->next) {
		if (c->iconic || c->desktop < 0)
			continue;
		if (c->desktop == cur_desktop) {
			XMapWindow(dpy, c->win);
			XMapWindow(dpy, c->frame);
		} else if (c->desktop == old) {
			frame_moveresize(c, 0, 0, 11);
			c->ignore_unmaps++;
			XUnmapWindow(dpy, c->frame);
			XUnmapWindow(dpy, c->win);
		}
	}
	focus_next_down(NULL);
	update_desktop_ewmh();
	taskbar_draw();
}

void desktop_set_count(int n)
{
	if (n < 1)
		n = 1;
	if (n > 9)
		n = 9;
	if (n < num_desktops) {
		for (Client *c = clients; c; c = c->next)
			if (c->desktop >= n) {
				c->desktop = n - 1;
				unsigned long dw = (unsigned long)c->desktop;
				XChangeProperty(dpy, c->win, atoms[NET_WM_DESKTOP], XA_CARDINAL, 32, PropModeReplace,
				                (unsigned char *)&dw, 1);
			}
		if (cur_desktop >= n)
			cur_desktop = n - 1;
	}
	num_desktops = n;
	for (Client *c = clients; c; c = c->next)
		if (!c->iconic && client_on_desktop(c, cur_desktop)) {
			XMapWindow(dpy, c->win);
			XMapWindow(dpy, c->frame);
		}
	update_desktop_ewmh();
	taskbar_draw();
}

void desktop_add(void)
{
	if (num_desktops >= 9)
		return;
	desktop_set_count(num_desktops + 1);
	desktop_switch(num_desktops - 1);
}

void desktop_remove_current(void)
{
	if (num_desktops <= 1)
		return;
	int rem = cur_desktop, target = rem > 0 ? rem - 1 : 0;
	for (Client *c = clients; c; c = c->next) {
		if (c->desktop == rem)
			c->desktop = target;
		else if (c->desktop > rem)
			c->desktop--;
		unsigned long dw = c->desktop < 0 ? 0xFFFFFFFFUL : (unsigned long)c->desktop;
		XChangeProperty(dpy, c->win, atoms[NET_WM_DESKTOP], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&dw, 1);
	}
	num_desktops--;
	cur_desktop = target;
	for (Client *c = clients; c; c = c->next) {
		if (c->iconic)
			continue;
		if (client_on_desktop(c, cur_desktop)) {
			XMapWindow(dpy, c->win);
			XMapWindow(dpy, c->frame);
		}
	}
	focus_next_down(NULL);
	update_desktop_ewmh();
	taskbar_draw();
}

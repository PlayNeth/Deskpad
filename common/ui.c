#include "ui.h"
#include "clip.h"
#include "effects.h"
#include "evsound.h"
#include "i18n.h"
#include "input.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <locale.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TAB_H 18          /* a tab's header */
#define CHECK 13          /* check box square */
#define RADIO 12
#define THUMB_W 11        /* trackbar thumb */
#define COMBO_BTN 16
#define ROW_H 16          /* drop-down and list rows */
#define CELL_W 75         /* list icon view */
#define CELL_H 70
#define THUMBS_W 112      /* thumbnails view: a 96-pixel frame, its label under it */
#define THUMBS_H 136
#define THUMBS_PX 96
#define SCROLL_W 16

static Display *dpy;
static int scr;
static BFont *font, *bold;
static XIM im;
static UiWindow *windows;
static UiWindow *last_focused;   /* (the window last given the focus: message boxes go over it) */
static int quitting;
static Atom a_protocols, a_delete, a_ping, a_net_name, a_utf8, a_type, a_type_dialog, a_command, a_pid;
static char wm_class[64] = "deskpad-control";

void ui_set_class(const char *name)
{
	snprintf(wm_class, sizeof wm_class, "%s", name);
}

/* timers: one-shot, by due time */
static struct { long at; void (*fn)(void *); void *arg; } timers[32];
static int ntimers;

static long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

void ui_timer(int ms, void (*fn)(void *arg), void *arg)
{
	if (ntimers < 32)
		{ timers[ntimers].at = now_ms() + ms; timers[ntimers].fn = fn; timers[ntimers].arg = arg; ntimers++; }
}

void ui_timer_cancel(void (*fn)(void *arg), void *arg)
{
	for (int i = 0; i < ntimers; i++)
		if (timers[i].fn == fn && timers[i].arg == arg) {
			timers[i--] = timers[--ntimers];
		}
}

static int window_alive(UiWindow *uw)
{
	for (UiWindow *w = windows; w; w = w->next)
		if (w == uw)
			return 1;
	return 0;
}

/* the drop-down list of a combo box, while open */
static struct {
	Window win;
	Surface buf;
	Widget *owner;
	int x, y, w, h, hover, rows;
	int scroll;       /* how far down it's scrolled, in pixels (as the lists are: the thumb moves it smoothly) */
	int held, grab, step, page, ptr;   /* (its scroll bar held: 1 the thumb dragged, 3 an arrow or the track repeating) */
	char chars[16];   /* (a key's characters, typed to find an item) */
	int typed;
} drop;

Display *ui_display(void) { return dpy; }

void ui_screen_size(int *w, int *h)
{
	Window r;
	int x, y;
	unsigned rw, rh, bw, depth;
	if (XGetGeometry(dpy, RootWindow(dpy, scr), &r, &x, &y, &rw, &rh, &bw, &depth)) {
		*w = (int)rw;
		*h = (int)rh;
	} else {
		*w = DisplayWidth(dpy, scr);
		*h = DisplayHeight(dpy, scr);
	}
}
BFont *ui_font(int b) { return b ? bold : font; }

int ui_text_w(const char *text, int b)
{
	return font_width(b ? bold : font, text, -1);
}

/* An X error is nearly always a window of someone else's that went away between hearing of it and using it
   (a drop's target, a dialog's owner, a screenshot's windows): Xlib's own handler would end the program for it.
   Said on stderr when DESKPAD_DEBUG is set, and otherwise let pass. */
static int x_error(Display *d, XErrorEvent *e)
{
	if (getenv("DESKPAD_DEBUG")) {
		char msg[128];
		XGetErrorText(d, e->error_code, msg, sizeof msg);
		fprintf(stderr, "X error: %s (request %d.%d, resource 0x%lx)\n", msg, e->request_code, e->minor_code,
		        e->resourceid);
	}
	return 0;
}

static int ui_checking;   /* (DESKPAD_UI_CHECK: see check_widget) */

int ui_init(void)
{
	i18n_init();
	ui_checking = getenv("DESKPAD_UI_CHECK") != NULL;
	if (!(dpy = XOpenDisplay(NULL)))
		return -1;
	XSetErrorHandler(x_error);
	scr = DefaultScreen(dpy);
	draw_init(dpy, scr);
	const char *ui = getenv("DESKPAD_FONT");
	font = font_open(dpy, ui && *ui ? ui : "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=11");
	bold = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=11:bold");
	if (!font || !bold)
		return -1;
	/* the input method: dead keys and compose (´ + a = á) in text fields */
	if (XSupportsLocale())
		XSetLocaleModifiers("");
	im = XOpenIM(dpy, NULL, NULL, NULL);
	a_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
	a_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	a_ping = XInternAtom(dpy, "_NET_WM_PING", False);
	a_net_name = XInternAtom(dpy, "_NET_WM_NAME", False);
	a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	a_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	a_type_dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	a_command = XInternAtom(dpy, "_DESKPAD_COMMAND", False);
	a_pid = XInternAtom(dpy, "_NET_WM_PID", False);
	return 0;
}

/* ---------- windows and widgets ---------- */

UiWindow *ui_window(const char *title, int w, int h, int dialog)
{
	UiWindow *uw = calloc(1, sizeof *uw);
	if (!uw)
		return NULL;
	uw->w = w;
	uw->h = h;
	uw->last_item = -1;
	Window root = RootWindow(dpy, scr);
	uw->xwin = XCreateSimpleWindow(dpy, root, 0, 0, (unsigned)w, (unsigned)h, 0, 0, pixel(C_FACE));
	XSelectInput(dpy, uw->xwin, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
	                                PointerMotionMask | StructureNotifyMask | FocusChangeMask);
	XStoreName(dpy, uw->xwin, title);
	XChangeProperty(dpy, uw->xwin, a_net_name, a_utf8, 8, PropModeReplace, (const unsigned char *)title,
	                (int)strlen(title));
	XClassHint ch = {wm_class, "Deskpad"};
	XSetClassHint(dpy, uw->xwin, &ch);
	Atom protos[2] = {a_delete, a_ping};   /* (the ping: answered while it's working, so a hung one can be told) */
	XSetWMProtocols(dpy, uw->xwin, protos, 2);
	/* whose it is: Task Manager's Go To Process and End Task, and a window that stops answering (EWMH: the pid
	   with the machine's name) */
	char host[256];
	if (gethostname(host, sizeof host) == 0) {
		host[sizeof host - 1] = 0;
		char *hp = host;
		XTextProperty tp;
		if (XStringListToTextProperty(&hp, 1, &tp)) {
			XSetWMClientMachine(dpy, uw->xwin, &tp);
			XFree(tp.value);
		}
		long pid = (long)getpid();
		XChangeProperty(dpy, uw->xwin, a_pid, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
	}
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {
		hints->flags = PMinSize;
		hints->min_width = dialog ? w : 200;
		hints->min_height = dialog ? h : 150;
		if (dialog) {
			hints->flags |= PMaxSize;
			hints->max_width = w;
			hints->max_height = h;
		}
		XSetWMNormalHints(dpy, uw->xwin, hints);
		XFree(hints);
	}
	if (dialog)
		XChangeProperty(dpy, uw->xwin, a_type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&a_type_dialog, 1);
	if (im)
		uw->ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, uw->xwin,
		                   XNFocusWindow, uw->xwin, NULL);
	if (uw->ic) {   /* (the input method may need more events than ours) */
		long mask = 0;
		XGetICValues(uw->ic, XNFilterEvents, &mask, NULL);
		XSelectInput(dpy, uw->xwin, ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
		                                PointerMotionMask | StructureNotifyMask | FocusChangeMask | mask);
	}
	uw->next = windows;
	windows = uw;
	return uw;
}

Widget *ui_add(UiWindow *uw, UiType type, int x, int y, int w, int h, const char *text)
{
	Widget *wd = calloc(1, sizeof *wd);
	if (!wd) {
		perror("deskpad-control");
		exit(1);
	}
	wd->type = type;
	wd->win = uw;
	wd->x = x, wd->y = y, wd->w = w, wd->h = h;
	snprintf(wd->text, sizeof wd->text, "%s", text ? text : "");
	wd->value = type == UI_COMBO || type == UI_LIST ? -1 : 0;
	wd->max = 100;
	wd->step = 1;
	wd->icon_size = 32;
	if (type == UI_MENUBAR || type == UI_LIST)
		wd->anchor = -1;
	wd->highlight = wd->editing = -1;
	if (type == UI_EDIT)
		wd->caret = (int)strlen(wd->text);
	if (uw->last)
		uw->last->next = wd;
	else
		uw->first = wd;
	uw->last = wd;
	return wd;
}

static void free_items(Widget *wd)
{
	for (int i = 0; i < wd->nitems; i++) {
		free(wd->items[i]);
		if (wd->item_icons)
			free(wd->item_icons[i]);
	}
	free(wd->items);
	free(wd->item_icons);
	free(wd->sel);
	free(wd->sel_prev);
	free(wd->dim);
	free(wd->band_base);
	wd->items = wd->item_icons = NULL;
	wd->sel = wd->sel_prev = wd->dim = wd->band_base = NULL;
	wd->band = wd->drag_armed = wd->pending_single = 0;
	wd->nitems = 0;
}

void ui_set_items(Widget *wd, const char *const *items, int n)
{
	free_items(wd);
	wd->items = calloc((size_t)(n ? n : 1), sizeof *wd->items);
	if (!wd->items)
		return;
	for (int i = 0; i < n; i++)
		wd->items[i] = strdup(items[i] ? items[i] : "");
	wd->nitems = n;
	wd->cell_w_cache = 0;
	if (wd->type == UI_LIST) {   /* (nothing selected in a new list) */
		wd->sel = calloc((size_t)(n ? n : 1), 1);
		wd->sel_prev = calloc((size_t)(n ? n : 1), 1);
		wd->anchor = -1;
		wd->highlight = wd->editing = -1;
	}
	if (wd->value >= n)
		wd->value = n ? n - 1 : -1;
	wd->scroll = wd->hscroll = 0;
}

void ui_set_item_icons(Widget *wd, const char *const *icons, int n)
{
	if (!wd->nitems)
		return;
	if (!wd->item_icons)
		wd->item_icons = calloc((size_t)wd->nitems, sizeof *wd->item_icons);
	if (!wd->item_icons)
		return;
	for (int i = 0; i < n && i < wd->nitems; i++) {
		free(wd->item_icons[i]);
		wd->item_icons[i] = icons[i] ? strdup(icons[i]) : NULL;
	}
}

static void redraw_rects(UiWindow *uw, XRectangle *r, int n);
static int list_item_rect(Widget *wd, int i, XRectangle *r);

void ui_list_set_icon(Widget *wd, int i, const char *icon)
{
	if (i < 0 || i >= wd->nitems)
		return;
	if (!wd->item_icons && !(wd->item_icons = calloc((size_t)wd->nitems, sizeof *wd->item_icons)))
		return;
	free(wd->item_icons[i]);
	wd->item_icons[i] = icon ? strdup(icon) : NULL;
	XRectangle r;
	if (list_item_rect(wd, i, &r))
		redraw_rects(wd->win, &r, 1);
}

void ui_edit_select(Widget *wd, int from, int to)
{
	int len = (int)strlen(wd->text);
	from = from < 0 ? 0 : from > len ? len : from;
	to = to < 0 ? 0 : to > len ? len : to;
	wd->all_selected = 0;
	wd->sel_on = 1, wd->sel_at = from;
	wd->caret = to;
}

void ui_set_text(Widget *wd, const char *text)
{
	snprintf(wd->text, sizeof wd->text, "%s", text ? text : "");
	wd->wrap_ok = 0;
	if (wd->type == UI_EDIT) {
		wd->caret = (int)strlen(wd->text);
		wd->all_selected = wd->sel_on = 0;
		wd->scroll = 0;   /* (the new text from its start: as far as the caret lets it, when it's drawn) */
	}
}

void ui_on_page(Widget *wd, Widget *tabs, int page)
{
	wd->tabs = tabs;
	wd->page = page;
}

static int visible(const Widget *wd)
{
	if (wd->hidden)
		return 0;
	if (wd->tabs)
		return wd->tabs->value == wd->page && visible(wd->tabs);
	return 1;
}

static int focusable(const Widget *wd)
{
	if (!visible(wd) || wd->disabled)
		return 0;
	switch (wd->type) {
	case UI_BUTTON: case UI_CHECK: case UI_TRACKBAR: case UI_COMBO: case UI_EDIT: case UI_LIST:
		return 1;
	case UI_TABS:
		return !wd->hide_tabs;
	case UI_RADIO:
		return wd->value;   /* (a radio group is one stop: its chosen button) */
	case UI_CUSTOM:
		return wd->on_text != NULL;   /* (one that's typed in) */
	default:
		return 0;
	}
}

/* ----- DESKPAD_UI_CHECK=1: what doesn't fit, as it's drawn (each told once, on stderr): words wider than their
 * button, check box or radio button; labels whose lines run past their height (or wrap where they've room for one);
 * a combo box's choice wider than it; controls on top of each other ----- */

static void check_say(UiWindow *uw, const Widget *wd, const char *what, int have, int need)
{
	static unsigned seen[1024];
	static int nseen;
	unsigned h = 2166136261u;
	for (const char *p = what; *p; p++)
		h = (h ^ (unsigned char)*p) * 16777619u;
	for (const char *p = wd->text; *p; p++)
		h = (h ^ (unsigned char)*p) * 16777619u;
	h ^= (unsigned)have * 2654435761u;
	for (int i = 0; i < nseen; i++)
		if (seen[i] == h)
			return;
	if (nseen < 1024)
		seen[nseen++] = h;
	char *title = NULL;
	XFetchName(dpy, uw->xwin, &title);
	fprintf(stderr, "deskpad: [%s] %s (%d, needs %d): %.120s\n", title ? title : "?", what, have, need, wd->text);
	if (title)
		XFree(title);
}

static void check_widget(UiWindow *uw, const Widget *wd)
{
	int tw = font_width(font, wd->text, -1);
	switch (wd->type) {
	case UI_BUTTON:
		if (*wd->text && tw > wd->w - 8)
			check_say(uw, wd, "button too narrow", wd->w, tw + 8);
		break;
	case UI_CHECK:
	case UI_RADIO:
		if (tw + 19 > wd->w)
			check_say(uw, wd, "check box too narrow", wd->w, tw + 19);
		break;
	case UI_LABEL: {
		int lh = font_height(wd->value ? bold : font) + 1, need = wd->wrap_n * lh - 1;
		if (!wd->clip && wd->wrap_n > 1 && need > wd->h + 2)
			check_say(uw, wd, "label runs past its height", wd->h, need);
		else if (!wd->clip && wd->wrap_n > 1 && wd->h < 2 * lh - 1 && !strchr(wd->text, '\n'))
			check_say(uw, wd, "label wraps", wd->w, font_width(wd->value ? bold : font, wd->text, -1));
		break;
	}
	case UI_COMBO:
		if (wd->value >= 0 && wd->value < wd->nitems) {
			int iw = font_width(font, wd->items[wd->value], -1) + 24;
			char what[200];
			snprintf(what, sizeof what, "combo box too narrow for \"%.120s\"", wd->items[wd->value]);
			if (iw > wd->w)
				check_say(uw, wd, what, wd->w, iw);
		}
		break;
	default:
		break;
	}
}

static int check_kind(const Widget *wd)   /* (what can't share its place with another) */
{
	switch (wd->type) {
	case UI_BUTTON: case UI_CHECK: case UI_RADIO: case UI_EDIT: case UI_COMBO: case UI_LIST: case UI_TRACKBAR:
	case UI_LABEL:
		return wd->w > 0 && wd->h > 0;
	default:
		return 0;
	}
}

static void check_window(UiWindow *uw)   /* (once it's on screen: as it's put together, things move) */
{
	XWindowAttributes wa;
	if (!XGetWindowAttributes(dpy, uw->xwin, &wa) || wa.map_state != IsViewable)
		return;
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (visible(wd))
			check_widget(uw, wd);
	for (Widget *a = uw->first; a; a = a->next) {
		if (!visible(a) || !check_kind(a))
			continue;
		for (Widget *b = a->next; b; b = b->next) {
			if (!visible(b) || !check_kind(b) || (a->type == UI_LABEL && b->type == UI_LABEL && !*a->text))
				continue;
			if (a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h) {
				char what[600];
				snprintf(what, sizeof what, "%d,%d %dx%d overlaps %d,%d %dx%d \"%.80s\"", a->x, a->y, a->w, a->h, b->x, b->y,
				         b->w, b->h, b->text);
				check_say(uw, a, what, 0, 0);
			}
		}
	}
}

void ui_show(UiWindow *uw)
{
	if (!uw->focus)   /* (the first control that takes focus) */
		for (Widget *wd = uw->first; wd; wd = wd->next)
			if (focusable(wd) && wd->type != UI_TABS) {
				uw->focus = wd;
				break;
			}
	XMapRaised(dpy, uw->xwin);
	ui_redraw(uw);
}

static void drop_close(void);
static void refresh(UiWindow *uw);

/* ---------- descriptors to watch ---------- */

#define MAX_WATCH 8
struct Watch { int fd; void (*cb)(void *); void *arg; };
static struct Watch watches[MAX_WATCH];
static int nwatch;

void ui_watch(int fd, void (*cb)(void *arg), void *arg)
{
	if (fd >= 0 && nwatch < MAX_WATCH)
		watches[nwatch++] = (struct Watch){fd, cb, arg};
}

void ui_unwatch(int fd)
{
	for (int i = 0; i < nwatch; i++)
		if (watches[i].fd == fd)
			watches[i--] = watches[--nwatch];
}

/* ---------- popup menus ---------- */

#define MENU_ROW 19
#define MENU_SEP 9
#define MENU_MAX 40

typedef struct {
	Window win;
	Surface buf;
	UiMenuItem items[MENU_MAX];
	char *labels[MENU_MAX];
	UiMenuItem *subs[MENU_MAX];   /* (the submenus, copied: the caller's may be gone by the time they open) */
	int n, x, y, w, h, hover;
	int acc_x;                    /* (where the shortcuts' column starts: a label's text after a tab, "Open...\tCtrl+O") */
	Fx fx;                        /* (its fade, or unrolling, and its shadow: Display Properties > Effects) */
} Menu;

static struct {
	Menu m[2];                 /* the menu, and the submenu open beside it (m[1].win: None when there's none) */
	int sub_of;                /* (the item of m[0] whose submenu is open; -1) */
	UiWindow *owner;
	Widget *bar;               /* the menu bar it dropped from, or NULL */
	void (*cb)(UiWindow *uw, int id);
} pmenu = {.sub_of = -1};

void ui_drawn_under_menus(UiWindow *uw, Drawable src, int sx, int sy, int w, int h, int x, int y)
{
	if (!uw || (!pmenu.m[0].win && !pmenu.m[1].win))
		return;
	int rx, ry;
	Window child;
	if (!XTranslateCoordinates(dpy, uw->xwin, DefaultRootWindow(dpy), x, y, &rx, &ry, &child))
		return;
	for (int i = 0; i < 2; i++)
		if (pmenu.m[i].win)
			fx_under_changed(&pmenu.m[i].fx, src, sx, sy, w, h, rx, ry);
}

static int pmenu_row_y(const Menu *m, int i)
{
	int y = 3;
	for (int k = 0; k < i; k++)
		y += m->items[k].separator ? MENU_SEP : MENU_ROW;
	return y;
}

static int pmenu_at(const Menu *m, int x, int y)
{
	if (x < 0 || x >= m->w)
		return -1;
	for (int i = 0; i < m->n; i++) {
		int ry = pmenu_row_y(m, i), rh = m->items[i].separator ? MENU_SEP : MENU_ROW;
		if (y >= ry && y < ry + rh)
			return m->items[i].separator || m->items[i].disabled ? -1 : i;
	}
	return -1;
}

static void menu_draw(Menu *m);

static void menu_fx_tick(void *arg)   /* (a frame of its fade) */
{
	Menu *m = arg;
	if (m->win && fx_animating(&m->fx)) {
		int t = fx_present(&m->fx, m->win, m->buf.pic, draw_gc(), m->buf.pm);
		if (t >= 0)
			ui_timer(t, menu_fx_tick, m);
	}
}

static void pmenu_fx_flush(void *arg)   /* (live shadow updates for open popup menus) */
{
	(void)arg;
	ui_timer_cancel(pmenu_fx_flush, NULL);
	int t = fx_tick();
	if (t >= 0)
		ui_timer(t, pmenu_fx_flush, NULL);
}

static void menu_draw(Menu *m)
{
	surface_ensure(&m->buf, m->w, m->h);
	Pixmap pm = m->buf.pm;
	fill(pm, 0, 0, m->w, m->h, C_FACE);
	bevel(pm, 0, 0, m->w, m->h, BEVEL_WINDOW);
	for (int i = 0; i < m->n; i++) {
		const UiMenuItem *it = &m->items[i];
		int y = pmenu_row_y(m, i);
		if (it->separator) {
			line(pm, 3, y + 3, m->w - 4, y + 3, C_SHADOW);
			line(pm, 3, y + 4, m->w - 4, y + 4, C_HILIGHT);
			continue;
		}
		int hot = i == m->hover && !it->disabled;
		if (hot)
			fill(pm, 3, y, m->w - 6, MENU_ROW, C_SELECT);
		RGB c = hot ? C_SELTEXT : C_TEXT;
		if (it->checked) {   /* a check mark, or a dot for one-of-several */
			if (it->radio) {
				XSetForeground(dpy, draw_gc(), pixel(it->disabled ? C_GRAYTEXT : c));
				XFillArc(dpy, pm, draw_gc(), 8, y + MENU_ROW / 2 - 3, 6, 6, 0, 360 * 64);
			} else
				for (int k = 0; k < 3; k++) {
					line(pm, 7, y + 8 + k, 9, y + 10 + k, it->disabled ? C_GRAYTEXT : c);
					line(pm, 9, y + 10 + k, 13, y + 6 + k, it->disabled ? C_GRAYTEXT : c);
				}
		}
		if (it->sub)   /* the arrow: there's a menu beside it */
			for (int k = 0; k < 4; k++)
				line(pm, m->w - 13 + k, y + MENU_ROW / 2 - 3 + k, m->w - 13 + k, y + MENU_ROW / 2 + 3 - k,
				     it->disabled ? C_GRAYTEXT : c);
		BFont *f = it->bold ? bold : font;
		int base = y + (MENU_ROW - font_height(f)) / 2 + font_ascent(f);
		const char *tab = strchr(m->labels[i], '\t');
		int len = tab ? (int)(tab - m->labels[i]) : -1;
		for (int part = 0; part < (tab ? 2 : 1); part++) {   /* (the label, then its shortcut in their column) */
			const char *t = part ? tab + 1 : m->labels[i];
			int tx = part ? m->acc_x : 20, tl = part ? -1 : len;
			if (it->disabled) {
				font_draw(f, &m->buf, tx + 1, base + 1, C_HILIGHT, t, tl);
				font_draw(f, &m->buf, tx, base, C_GRAYTEXT, t, tl);
			} else
				font_draw(f, &m->buf, tx, base, c, t, tl);
		}
	}
	ui_timer_cancel(menu_fx_tick, m);
	int t = fx_present(&m->fx, m->win, m->buf.pic, draw_gc(), pm);
	if (t >= 0)
		ui_timer(t, menu_fx_tick, m);
}

static void menu_free(Menu *m)
{
	ui_timer_cancel(menu_fx_tick, m);
	fx_close(&m->fx);
	if (m->win)
		XDestroyWindow(dpy, m->win);
	m->win = None;
	if (!pmenu.m[0].win && !pmenu.m[1].win)
		ui_timer_cancel(pmenu_fx_flush, NULL);
	surface_free(&m->buf);
	for (int i = 0; i < m->n; i++) {
		free(m->labels[i]);
		if (m->subs[i]) {
			for (int k = 0; k < m->items[i].nsub; k++)
				free((char *)m->subs[i][k].label);
			free(m->subs[i]);
			m->subs[i] = NULL;
		}
	}
	m->n = 0;
}

/* a menu's window at (x, y) on the screen (kept on it: flipped to the other side when it would go off) */
static void menu_place(Menu *m, const UiMenuItem *items, int n, int x, int y, int flip_x)
{
	if (n > MENU_MAX)
		n = MENU_MAX;
	int w = 100, h = 6, left_w = 0, acc_w = 0;
	for (int i = 0; i < n; i++) {
		m->items[i] = items[i];
		m->labels[i] = strdup(items[i].label ? items[i].label : "");
		m->items[i].label = m->labels[i];
		m->subs[i] = NULL;
		int ns = items[i].sub && items[i].nsub > 0 ? (items[i].nsub < MENU_MAX ? items[i].nsub : MENU_MAX) : 0;
		if (ns && (m->subs[i] = calloc((size_t)ns, sizeof *m->subs[i])))
			for (int k = 0; k < ns; k++) {
				m->subs[i][k] = items[i].sub[k];
				m->subs[i][k].sub = NULL;   /* (one level deep) */
				m->subs[i][k].label = strdup(items[i].sub[k].label ? items[i].sub[k].label : "");
			}
		m->items[i].sub = m->subs[i];
		m->items[i].nsub = m->subs[i] ? ns : 0;
		if (!items[i].separator) {
			BFont *f = items[i].bold ? bold : font;
			const char *tab = strchr(m->labels[i], '\t');
			int lw = font_width(f, m->labels[i], tab ? (int)(tab - m->labels[i]) : -1);
			if (lw > left_w)
				left_w = lw;
			if (tab && font_width(f, tab + 1, -1) > acc_w)
				acc_w = font_width(f, tab + 1, -1);
			int tw = lw + 44 + (items[i].sub ? 12 : 0);
			if (tw > w)
				w = tw;
		}
		h += items[i].separator ? MENU_SEP : MENU_ROW;
	}
	if (acc_w && left_w + 44 + 24 + acc_w > w)   /* (shortcuts: a column of their own, a gap from the labels) */
		w = left_w + 44 + 24 + acc_w;
	m->acc_x = 20 + left_w + 24;
	m->n = n;
	m->hover = -1;
	m->w = w;
	m->h = h;
	int sw, sh;
	ui_screen_size(&sw, &sh);
	m->x = x + w > sw ? (flip_x ? flip_x : x) - w : x;
	m->y = y + h > sh ? (flip_x ? sh - h : y - h) : y;
	if (m->x < 0)
		m->x = 0;
	if (m->y < 0)
		m->y = 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask;
	m->win = XCreateWindow(dpy, RootWindow(dpy, scr), m->x, m->y, (unsigned)w, (unsigned)h, 0, CopyFromParent,
	                       InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
	fx_open(&m->fx, dpy, m->win, m->x, m->y, w, h, 0);   /* (the screen under it, before it's there) */
	XMapRaised(dpy, m->win);
	menu_draw(m);
}

static void pmenu_draw(Window w)   /* (an Expose) */
{
	for (int k = 0; k < 2; k++)
		if (pmenu.m[k].win && pmenu.m[k].win == w)
			menu_draw(&pmenu.m[k]);
}

static void sub_close(void)
{
	if (!pmenu.m[1].win)
		return;
	menu_free(&pmenu.m[1]);
	pmenu.sub_of = -1;
}

/* item i of the menu opens its submenu, beside it */
static void sub_open(int i)
{
	Menu *m = &pmenu.m[0];
	if (pmenu.sub_of == i)
		return;
	sub_close();
	const UiMenuItem *it = &m->items[i];
	if (!it->sub || it->disabled || it->nsub <= 0)
		return;
	menu_place(&pmenu.m[1], it->sub, it->nsub, m->x + m->w - 3, m->y + pmenu_row_y(m, i) - 3, m->x + 3);
	pmenu.sub_of = i;
}

static void pmenu_close(void)
{
	if (!pmenu.m[0].win)
		return;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	sub_close();
	menu_free(&pmenu.m[0]);
	if (pmenu.bar) {   /* (its menu bar item stops looking pressed) */
		pmenu.bar->anchor = -1;
		if (window_alive(pmenu.owner))
			refresh(pmenu.owner);
		pmenu.bar = NULL;
	}
}

static void pmenu_choose(Menu *m, int i)
{
	if (m == &pmenu.m[0] && m->items[i].sub) {   /* (a submenu's item: opens it, chooses nothing) */
		sub_open(i);
		return;
	}
	UiWindow *uw = pmenu.owner;
	void (*cb)(UiWindow *, int) = pmenu.cb;
	int id = m->items[i].id;
	pmenu_close();
	if (cb && window_alive(uw)) {
		cb(uw, id);
		if (window_alive(uw))
			refresh(uw);
	}
}

static int menu_inside(const Menu *m, int rx, int ry)
{
	return m->win && rx >= m->x && ry >= m->y && rx < m->x + m->w && ry < m->y + m->h;
}

static void pmenu_event(XEvent *e)
{
	Menu *top = &pmenu.m[0], *sub = &pmenu.m[1];
	if (e->type == KeyPress) {
		KeySym sym = XLookupKeysym(&e->xkey, 0);
		Menu *m = sub->win ? sub : top;
		if (sym == XK_Escape || (sym == XK_Left && m == sub)) {
			if (m == sub) {   /* (back to the menu it came from) */
				sub_close();
				menu_draw(top);
			} else
				pmenu_close();
		} else if ((sym == XK_Return || sym == XK_KP_Enter || (sym == XK_Right && m == top)) && m->hover >= 0) {
			if (m == top && top->items[m->hover].sub) {
				sub_open(m->hover);
				if (sub->win) {
					for (int k = 0; k < sub->n; k++)
						if (!sub->items[k].separator && !sub->items[k].disabled) {
							sub->hover = k;
							break;
						}
					menu_draw(sub);
				}
			} else if (sym != XK_Right)
				pmenu_choose(m, m->hover);
		} else if (sym == XK_Up || sym == XK_Down) {
			int d = sym == XK_Up ? -1 : 1, h = m->hover;
			for (int k = 0; k < m->n; k++) {
				h = (h + d + m->n) % m->n;
				if (!m->items[h].separator && !m->items[h].disabled)
					break;
			}
			m->hover = h;
			menu_draw(m);
		}
		return;
	}
	int rx = e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root;
	int ry = e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root;
	Menu *m = menu_inside(sub, rx, ry) ? sub : top;   /* (the submenu lies over the menu where they meet) */
	int inside = menu_inside(m, rx, ry), i = inside ? pmenu_at(m, rx - m->x, ry - m->y) : -1;
	if (e->type == MotionNotify) {
		if (!inside)   /* (off both: what's lit stays, as Windows' did, except in the submenu) */
			i = -1, m = sub->win ? sub : top;
		if (i != m->hover && (inside || m->hover >= 0)) {
			m->hover = i;
			menu_draw(m);
		}
		if (inside && m == top) {   /* over the menu: its item's submenu opens, any other one closes */
			if (i >= 0 && top->items[i].sub)
				sub_open(i);
			else if (i != pmenu.sub_of && sub->win) {
				sub_close();
				menu_draw(top);
			}
		}
	} else if (e->type == ButtonPress && !inside)
		pmenu_close();   /* (outside: just closes; the click on the menu bar item that opened it too) */
	else if (e->type == ButtonRelease && inside && i >= 0)
		pmenu_choose(m, i);
}

void ui_menu(UiWindow *uw, const UiMenuItem *items, int n, int x_root, int y_root, void (*cb)(UiWindow *uw, int id))
{
	pmenu_close();
	pmenu.owner = uw;
	pmenu.cb = cb;
	pmenu.sub_of = -1;
	menu_place(&pmenu.m[0], items, n, x_root, y_root, 0);
	XGrabPointer(dpy, pmenu.m[0].win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	XGrabKeyboard(dpy, pmenu.m[0].win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
}

void ui_root_pos(Widget *wd, int *x, int *y)
{
	Window child;
	XTranslateCoordinates(dpy, wd->win->xwin, RootWindow(dpy, scr), wd->x, wd->y, x, y, &child);
}

void ui_menubar_open(Widget *bar, const UiMenuItem *items, int n, void (*cb)(UiWindow *uw, int id))
{
	int ix = bar->x + 2;
	for (int i = 0; i < bar->value && i < bar->nitems; i++)
		ix += font_width(font, bar->items[i], -1) + 14;
	int rx, ry;
	ui_root_pos(bar, &rx, &ry);
	ui_menu(bar->win, items, n, rx + ix - bar->x, ry + bar->h, cb);
	pmenu.bar = bar;
	bar->anchor = bar->value;
	refresh(bar->win);
}

static void bar_repeat(void *arg);

void ui_close(UiWindow *uw)
{
	if (pmenu.m[0].win && pmenu.owner == uw)
		pmenu_close();
	if (drop.owner && drop.owner->win == uw)
		drop_close();
	if (uw->on_destroy)
		uw->on_destroy(uw);
	if (uw->is_main)
		quitting = 1;
	if (last_focused == uw)
		last_focused = NULL;
	UiWindow **pp = &windows;
	while (*pp && *pp != uw)
		pp = &(*pp)->next;
	if (*pp)
		*pp = uw->next;
	for (Widget *wd = uw->first, *nx; wd; wd = nx) {
		nx = wd->next;
		free_items(wd);
		for (int c = 0; c < wd->ncols; c++)   /* (a Details list's headings) */
			free(wd->cols[c]);
		ui_timer_cancel(bar_repeat, wd);   /* (a scroll bar held while the window went) */
		free(wd);
	}
	if (uw->ic)
		XDestroyIC(uw->ic);
	surface_free(&uw->buf);
	XDestroyWindow(dpy, uw->xwin);
	free(uw->sheet);
	free(uw);
}

void ui_quit(void)
{
	quitting = 1;
}

void ui_main_window(UiWindow *uw)
{
	uw->is_main = 1;
}

/* ---------- drawing ---------- */

static void text_at(Surface *s, BFont *f, int x, int y_center, RGB c, const char *t)
{
	font_draw(f, s, x, y_center - font_height(f) / 2 + font_ascent(f), c, t, -1);
}

/* disabled: the engraved look (white shadow below-right, gray on top) */
static void text_state(Surface *s, BFont *f, int x, int yc, int disabled, const char *t)
{
	if (disabled) {
		text_at(s, f, x + 1, yc + 1, C_HILIGHT, t);
		text_at(s, f, x, yc, C_GRAYTEXT, t);
	} else
		text_at(s, f, x, yc, C_TEXT, t);
}

/* the dotted focus rectangle */
static void focus_rect(Drawable d, int x, int y, int w, int h)
{
	if (w < 2 || h < 2)
		return;
	GC gc = draw_gc();
	XSetForeground(dpy, gc, pixel(C_TEXT));
	XSetLineAttributes(dpy, gc, 1, LineOnOffDash, CapButt, JoinMiter);
	static const char dash[2] = {1, 1};
	XSetDashes(dpy, gc, 0, dash, 2);
	XDrawRectangle(dpy, d, gc, x, y, (unsigned)(w - 1), (unsigned)(h - 1));
	XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
}

static void arrow_down(Drawable d, int cx, int cy, RGB c)
{
	for (int k = 0; k < 4; k++)
		line(d, cx - 3 + k, cy - 1 + k, cx + 3 - k, cy - 1 + k, c);
}

static void arrow_up(Drawable d, int cx, int cy, RGB c)
{
	for (int k = 0; k < 4; k++)
		line(d, cx - 3 + k, cy + 2 - k, cx + 3 - k, cy + 2 - k, c);
}

/* a vertical scroll bar: arrows, a dithered track, a raised thumb */
static void scrollbar(Drawable d, int x, int y, int h, int first, int visible_n, int total)
{
	fill(d, x, y, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x, y, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	arrow_up(d, x + 7, y + 6, first > 0 ? C_TEXT : C_SHADOW);
	fill(d, x, y + h - SCROLL_W, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x, y + h - SCROLL_W, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	arrow_down(d, x + 7, y + h - SCROLL_W + 7, first + visible_n < total ? C_TEXT : C_SHADOW);
	int track = h - 2 * SCROLL_W;
	dither(d, x, y + SCROLL_W, SCROLL_W, track);
	if (total > visible_n && track > 8) {
		int th = track * visible_n / total;
		if (th < 8)
			th = 8;
		int ty = y + SCROLL_W + (int)((long long)(track - th) * first / (total - visible_n));   /* (pixels: big products) */
		fill(d, x, ty, SCROLL_W, th, C_FACE);
		bevel(d, x, ty, SCROLL_W, th, BEVEL_RAISED);
	}
}

static int tab_x(const Widget *wd, int i, int *w)   /* a tab header's left and width */
{
	int x = wd->x + 2;
	for (int k = 0; k < i; k++)
		x += font_width(font, wd->items[k], -1) + 12;
	*w = font_width(font, wd->items[i], -1) + 12;
	return x;
}

static void draw_tabs(UiWindow *uw, Widget *wd, Surface *s)
{
	if (wd->hide_tabs)
		return;
	Pixmap pm = s->pm;
	int x = wd->x, y = wd->y + TAB_H, w = wd->w, h = wd->h - TAB_H;
	/* the page: raised, like a dialog's panel */
	line(pm, x, y, x + w - 2, y, C_HILIGHT);
	line(pm, x, y, x, y + h - 2, C_HILIGHT);
	line(pm, x + w - 1, y, x + w - 1, y + h - 1, C_DKSHADOW);
	line(pm, x, y + h - 1, x + w - 1, y + h - 1, C_DKSHADOW);
	line(pm, x + w - 2, y + 1, x + w - 2, y + h - 2, C_SHADOW);
	line(pm, x + 1, y + h - 2, x + w - 2, y + h - 2, C_SHADOW);
	for (int i = 0; i < wd->nitems; i++) {
		int tw, tx = tab_x(wd, i, &tw), sel = i == wd->value;
		int ty = wd->y + (sel ? 0 : 2), th = TAB_H - (sel ? 0 : 2) + (sel ? 1 : 0);
		if (sel) {   /* the chosen tab stands out and joins its page */
			tx -= 2;
			tw += 4;
			fill(pm, tx + 1, y - 1, tw - 2, 3, C_FACE);
		}
		line(pm, tx, ty + 2, tx, ty + th - (sel ? 1 : 0), C_HILIGHT);
		line(pm, tx + 1, ty + 1, tx + 1, ty + 1, C_HILIGHT);
		line(pm, tx + 2, ty, tx + tw - 3, ty, C_HILIGHT);
		line(pm, tx + tw - 2, ty + 1, tx + tw - 2, ty + 1, C_DKSHADOW);
		line(pm, tx + tw - 1, ty + 2, tx + tw - 1, ty + th - 1, C_DKSHADOW);
		line(pm, tx + tw - 2, ty + 2, tx + tw - 2, ty + th - 1, C_SHADOW);
		int lw = font_width(font, wd->items[i], -1);
		text_at(s, font, tx + (tw - lw) / 2, ty + TAB_H / 2 - (sel ? 0 : 1), C_TEXT, wd->items[i]);
		if (sel && uw->focus == wd)
			focus_rect(pm, tx + (tw - lw) / 2 - 2, ty + 3, lw + 4, TAB_H - 5);
	}
}

static int track_px(const Widget *wd, int v)   /* a trackbar value's x */
{
	int span = wd->max > wd->min ? wd->max - wd->min : 1;
	return wd->x + THUMB_W / 2 + (v - wd->min) * (wd->w - THUMB_W) / span;
}

static int track_py(const Widget *wd, int v)   /* an upright one's: the value's y (max at the top) */
{
	int span = wd->max > wd->min ? wd->max - wd->min : 1;
	return wd->y + THUMB_W / 2 + (wd->max - v) * (wd->h - THUMB_W) / span;
}

/* upright: the channel down the middle of its left part, the ticks on the right, the thumb pointing at them */
static void draw_vtrackbar(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int cx = wd->x + 8;
	bevel(pm, cx, wd->y + THUMB_W / 2 - 2, 4, wd->h - THUMB_W + 4, BEVEL_SUNKEN);
	/* (a tick every few notches when they'd crowd: Windows' volume sliders had about ten) */
	int step = wd->step > 0 ? wd->step : 1, n = (wd->max - wd->min) / step, every = 1;
	while (n / every > 0 && (wd->h - THUMB_W) * every / n < 7)
		every++;
	for (int v = wd->min; v <= wd->max; v += step) {
		if ((v - wd->min) / step % every && v != wd->max)
			continue;
		int py = track_py(wd, v), end = v == wd->min || v == wd->max;
		line(pm, wd->x + 23, py, wd->x + 24 + end, py, C_TEXT);
	}
	int tx = wd->x, ty = track_py(wd, wd->value) - THUMB_W / 2;
	fill(pm, tx, ty, 16, THUMB_W, C_FACE);
	for (int k = 0; k < 5; k++)
		line(pm, tx + 16 + k, ty + k + 1, tx + 16 + k, ty + THUMB_W - 2 - k, C_FACE);
	line(pm, tx, ty, tx + 15, ty, C_HILIGHT);
	line(pm, tx, ty, tx, ty + THUMB_W - 2, C_HILIGHT);
	line(pm, tx + 16, ty, tx + 21, ty + 5, C_HILIGHT);
	line(pm, tx, ty + THUMB_W - 1, tx + 15, ty + THUMB_W - 1, C_DKSHADOW);
	line(pm, tx + 1, ty + THUMB_W - 2, tx + 15, ty + THUMB_W - 2, C_SHADOW);
	line(pm, tx + 16, ty + THUMB_W - 1, tx + 22, ty + 5, C_DKSHADOW);
	line(pm, tx + 16, ty + THUMB_W - 2, tx + 21, ty + 5, C_SHADOW);
	if (wd->disabled)
		dither(pm, tx + 2, ty + 2, 12, THUMB_W - 4);
	if (uw->focus == wd)
		focus_rect(pm, wd->x - 2, wd->y - 2, 30, wd->h + 4);
}

static void draw_trackbar(UiWindow *uw, Widget *wd, Surface *s)
{
	if (wd->view) {
		draw_vtrackbar(uw, wd, s);
		return;
	}
	Pixmap pm = s->pm;
	int cy = wd->y + 8;
	bevel(pm, wd->x + THUMB_W / 2 - 2, cy, wd->w - THUMB_W + 4, 4, BEVEL_SUNKEN);
	/* ticks: one per step, the ends a little longer (as Windows drew them) */
	int step = wd->step > 0 ? wd->step : 1, many = (wd->max - wd->min) / step > (wd->w - THUMB_W) / 3;
	for (int v = wd->min; v <= wd->max; v += step) {
		if (many && v != wd->min && v != wd->max)
			continue;   /* (too dense to draw: only the ends) */
		int px = track_px(wd, v), end = v == wd->min || v == wd->max;
		line(pm, px, wd->y + 23, px, wd->y + 24 + end, C_TEXT);
	}
	/* the thumb: raised, pointing down at the ticks */
	int tx = track_px(wd, wd->value) - THUMB_W / 2, ty = wd->y;
	RGB face = C_FACE;
	fill(pm, tx, ty, THUMB_W, 16, face);
	for (int k = 0; k < 5; k++)
		line(pm, tx + k + 1, ty + 16 + k, tx + THUMB_W - 2 - k, ty + 16 + k, face);
	line(pm, tx, ty, tx + THUMB_W - 2, ty, C_HILIGHT);
	line(pm, tx, ty, tx, ty + 15, C_HILIGHT);
	line(pm, tx, ty + 16, tx + 5, ty + 21, C_HILIGHT);
	line(pm, tx + THUMB_W - 1, ty, tx + THUMB_W - 1, ty + 15, C_DKSHADOW);
	line(pm, tx + THUMB_W - 2, ty + 1, tx + THUMB_W - 2, ty + 15, C_SHADOW);
	line(pm, tx + THUMB_W - 1, ty + 16, tx + 5, ty + 22, C_DKSHADOW);
	line(pm, tx + THUMB_W - 2, ty + 16, tx + 5, ty + 21, C_SHADOW);
	if (wd->disabled)
		dither(pm, tx + 2, ty + 2, THUMB_W - 4, 12);
	if (uw->focus == wd)
		focus_rect(pm, wd->x - 2, wd->y - 2, wd->w + 4, 30);
}

#define SMALL_W 170        /* small icons: a cell */
#define SMALL_H 18
#define HEAD_H 18          /* Details: the headings (none when it has no columns: one name a row, the whole width) */

/* where everything in a list goes, for the view it's in */
typedef struct {
	int ix, iy, iw, ih;    /* the inside (past the border, the headings, the scroll bars) */
	int cell_w, cell_h;
	int per_row;           /* grids: items in a row */
	int rows_vis;          /* rows that fit (List view: items in a column) */
	int total;             /* rows in all (List view: columns in all) */
	int cols_vis;          /* List view: whole columns that fit */
	int vbar, hbar;
	int content_w;         /* Details: its columns' width (past the list's: it scrolls sideways) */
} Lay;

/* how wide the content is, for scrolling sideways (0: it doesn't) */
static int h_total(const Widget *wd, const Lay *L)
{
	return wd->view == UI_VIEW_LIST ? L->total * L->cell_w : wd->view == UI_VIEW_DETAILS ? L->content_w : 0;
}

static const char *item_name(const Widget *wd, int i, int *len)   /* "name\tmore": the name */
{
	const char *t = wd->items[i];
	*len = (int)strcspn(t, "\t");
	return t;
}

static int list_cell_w(Widget *wd)   /* List view: as wide as the longest name needs (within reason) */
{
	if (wd->cell_w_cache)   /* (measured once per set of items) */
		return wd->cell_w_cache;
	int w = 0;
	for (int i = 0; i < wd->nitems && i < 2000; i++) {
		int len;
		const char *t = item_name(wd, i, &len);
		int tw = font_width(font, t, len);
		if (tw > w)
			w = tw;
	}
	w += 28;
	return wd->cell_w_cache = w < 100 ? 100 : w > 260 ? 260 : w;
}

/* the large icons and the thumbnails: a picture with its label under it, rows of them */
static int big_view(const Widget *wd)
{
	return wd->view == UI_VIEW_ICONS || wd->view == UI_VIEW_THUMBS;
}

#define INDENT 19   /* (a tree's step in, a level) */
#define EXPANDER 16 /* (the room a tree's +/- box takes) */

/* what comes before an item's icon in the small views: its level's indent, the tree's box, the check box */
static int lead_w(const Widget *wd, int i)
{
	return (wd->levels ? wd->levels[i] * INDENT : 0) + (wd->expand ? EXPANDER : 0) + (wd->checks ? CHECK + 4 : 0);
}

static int big_cell_w(const Widget *wd)
{
	return wd->view == UI_VIEW_THUMBS ? THUMBS_W : CELL_W;
}

static int big_icon(const Widget *wd)   /* (the picture's box: the label starts below it) */
{
	return wd->view == UI_VIEW_THUMBS ? THUMBS_PX + 2 : 32;
}

static void list_layout(const Widget *wd, Lay *L)
{
	memset(L, 0, sizeof *L);
	L->ix = wd->x + 2, L->iy = wd->y + 2, L->iw = wd->w - 4, L->ih = wd->h - 4;
	int n = wd->nitems;
	switch (wd->view) {
	case UI_VIEW_ICONS:
	case UI_VIEW_THUMBS:
	case UI_VIEW_SMALL:
		L->cell_w = wd->view == UI_VIEW_ICONS ? CELL_W : wd->view == UI_VIEW_THUMBS ? THUMBS_W : SMALL_W;
		L->cell_h = wd->view == UI_VIEW_ICONS ? CELL_H : wd->view == UI_VIEW_THUMBS ? THUMBS_H : SMALL_H;
		for (int pass = 0; pass < 2; pass++) {   /* (again with the scroll bar's width gone, if it needs one) */
			L->per_row = L->iw / L->cell_w > 0 ? L->iw / L->cell_w : 1;
			L->rows_vis = L->ih / L->cell_h > 0 ? L->ih / L->cell_h : 1;
			L->total = (n + L->per_row - 1) / L->per_row;
			if (pass || L->total <= L->rows_vis)
				break;
			L->vbar = 1;
			L->iw -= SCROLL_W;
		}
		break;
	case UI_VIEW_LIST:
		L->cell_w = list_cell_w((Widget *)wd);
		L->cell_h = ROW_H;
		for (int pass = 0; pass < 2; pass++) {
			L->rows_vis = L->ih / ROW_H > 0 ? L->ih / ROW_H : 1;
			L->total = (n + L->rows_vis - 1) / L->rows_vis;
			L->cols_vis = L->iw / L->cell_w > 0 ? L->iw / L->cell_w : 1;
			if (pass || L->total <= L->cols_vis)
				break;
			L->hbar = 1;
			L->ih -= SCROLL_W;
		}
		break;
	case UI_VIEW_DETAILS:
	case UI_VIEW_PLAIN: {
		int cols = 0, iw = L->iw, ih;   /* (Details: its columns, side by side; wider than the list, they scroll) */
		if (wd->view == UI_VIEW_DETAILS && wd->ncols) {
			L->iy += HEAD_H, L->ih -= HEAD_H;
			for (int c = 0; c < wd->ncols; c++)
				cols += wd->col_w[c];
		}
		ih = L->ih;
		L->cell_h = ROW_H;
		L->per_row = 1;
		L->total = n;
		for (int pass = 0; pass < 2; pass++) {   /* (each bar takes room the other may then need) */
			L->rows_vis = L->ih / ROW_H > 0 ? L->ih / ROW_H : 1;
			L->vbar = n > L->rows_vis;
			L->iw = iw - (L->vbar ? SCROLL_W : 0);
			/* (columns that fit the list but for the vertical bar: the last one gives it the room, cut, as
			   before lists scrolled sideways; not a bar for a few pixels) */
			L->hbar = cols > iw;
			L->ih = ih - (L->hbar ? SCROLL_W : 0);
		}
		L->rows_vis = L->ih / ROW_H > 0 ? L->ih / ROW_H : 1;
		L->content_w = cols > iw ? cols : cols < L->iw ? cols : L->iw;
		L->cell_w = cols > L->iw ? cols : L->iw;
		break;
	}
	}
	/* (a list too small to show anything, or a view it doesn't know: nothing here divides by zero) */
	if (L->cell_w < 1)
		L->cell_w = 1;
	if (L->cell_h < 1)
		L->cell_h = 1;
	if (L->per_row < 1)
		L->per_row = 1;
	if (L->rows_vis < 1)
		L->rows_vis = 1;
}

/* item i's cell, if it's in view */
static int cell_rect(const Widget *wd, const Lay *L, int i, int *x, int *y)
{
	if (i < 0 || i >= wd->nitems)
		return 0;
	/* (scrolling is in pixels: a cell may be partly in view, and is drawn cut at the list's edge) */
	if (wd->view == UI_VIEW_LIST) {
		*x = L->ix + i / L->rows_vis * L->cell_w - wd->hscroll;
		*y = L->iy + i % L->rows_vis * L->cell_h;
		return *x + L->cell_w > L->ix && *x < L->ix + L->iw;
	}
	*x = L->ix + i % L->per_row * L->cell_w - (wd->view == UI_VIEW_DETAILS ? wd->hscroll : 0);
	*y = L->iy + i / L->per_row * L->cell_h - wd->scroll;
	return *y + L->cell_h > L->iy && *y < L->iy + L->ih;
}

/* how far it can scroll, in pixels */
static int scroll_max(const Widget *wd, const Lay *L)
{
	int m = wd->view == UI_VIEW_LIST ? L->total * L->cell_w - L->iw : L->total * L->cell_h - L->ih;
	return m > 0 ? m : 0;
}

static void clamp_scroll(Widget *wd, const Lay *L)
{
	int maxv = wd->view == UI_VIEW_LIST ? 0 : scroll_max(wd, L);
	int maxh = wd->view == UI_VIEW_LIST ? scroll_max(wd, L) : h_total(wd, L) - L->iw;
	maxh = maxh > 0 ? maxh : 0;
	if (wd->scroll > maxv)
		wd->scroll = maxv;
	if (wd->scroll < 0)
		wd->scroll = 0;
	if (wd->hscroll > maxh)
		wd->hscroll = maxh;
	if (wd->hscroll < 0)
		wd->hscroll = 0;
}

static int is_sel(const Widget *wd, int i)
{
	return wd->multi && wd->sel ? wd->sel[i] : i == wd->value;
}

void ui_scrollbar(Drawable d, int x, int y, int h, int first, int visible_n, int total)
{
	scrollbar(d, x, y, h, first, visible_n, total);
}

static void hscrollbar(Drawable d, int x, int y, int w, int first, int visible_n, int total);

void ui_hscrollbar(Drawable d, int x, int y, int w, int first, int visible_n, int total)
{
	hscrollbar(d, x, y, w, first, visible_n, total);
}

/* a horizontal scroll bar */
static void hscrollbar(Drawable d, int x, int y, int w, int first, int visible_n, int total)
{
	fill(d, x, y, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x, y, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	RGB a = first > 0 ? C_TEXT : C_SHADOW, b = first + visible_n < total ? C_TEXT : C_SHADOW;
	for (int k = 0; k < 4; k++)
		line(d, x + 5 + k, y + 8 - k, x + 5 + k, y + 8 + k, a);
	fill(d, x + w - SCROLL_W, y, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x + w - SCROLL_W, y, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	for (int k = 0; k < 4; k++)
		line(d, x + w - 6 - k, y + 8 - k, x + w - 6 - k, y + 8 + k, b);
	int track = w - 2 * SCROLL_W;
	dither(d, x + SCROLL_W, y, track, SCROLL_W);
	if (total > visible_n && track > 8) {
		int tw = track * visible_n / total;
		if (tw < 8)
			tw = 8;
		int tx = x + SCROLL_W + (int)((long long)(track - tw) * first / (total - visible_n));
		fill(d, tx, y, tw, SCROLL_W, C_FACE);
		bevel(d, tx, y, tw, SCROLL_W, BEVEL_RAISED);
	}
}

/* an item's icon: the theme's, else the owner's own drawing (draw callback: value = item, icon_size) */
static void item_icon(Widget *wd, Surface *s, int i, int x, int y, int size)
{
	const char *iname = wd->item_icons ? wd->item_icons[i] : NULL;
	Picture p = icons_lookup(iname, size);
	if (p)
		icons_draw(s, p, x, y, size);
	else if (wd->draw) {
		Widget tmp = *wd;
		tmp.x = x, tmp.y = y, tmp.value = i, tmp.icon_size = size;
		wd->draw(&tmp, s);
	}
}

/* half the selection colour over an icon's own shape (its alpha the mask), not the square around it */
static void tint_icon(Widget *wd, Surface *s, int i, int x, int y, int size)
{
	const char *iname = wd->item_icons ? wd->item_icons[i] : NULL;
	Picture p = icons_lookup(iname, size);
	if (!p || !s->pic)
		return;
	XRenderColor c = {(unsigned short)(C_SELECT.r * 257 / 2), (unsigned short)(C_SELECT.g * 257 / 2),
	                  (unsigned short)(C_SELECT.b * 257 / 2), 0x8000};   /* (premultiplied) */
	Picture veil = XRenderCreateSolidFill(dpy, &c);
	XRenderComposite(dpy, PictOpOver, veil, p, s->pic, 0, 0, 0, 0, x, y, (unsigned)size, (unsigned)size);
	XRenderFreePicture(dpy, veil);
}

/* a 50% veil of the window colour over an icon: cut items, as Windows ghosted them */
static void ghost(Pixmap pm, int x, int y, int size)
{
	static GC ghost_gc;
	if (!ghost_gc) {
		static const char bits[2] = {0x01, 0x02};
		Pixmap st = XCreateBitmapFromData(dpy, DefaultRootWindow(dpy), bits, 2, 2);
		XGCValues v = {.foreground = pixel(C_WINDOW), .fill_style = FillStippled, .stipple = st};
		ghost_gc = XCreateGC(dpy, pm, GCForeground | GCFillStyle | GCStipple, &v);
		XFreePixmap(dpy, st);
	}
	XSetTSOrigin(dpy, ghost_gc, x, y);
	XFillRectangle(dpy, pm, ghost_gc, x, y, (unsigned)size, (unsigned)size);
}

static void draw_item(UiWindow *uw, Widget *wd, Surface *s, const Lay *L, int i)
{
	Pixmap pm = s->pm;
	int x, y;
	if (!cell_rect(wd, L, i, &x, &y))
		return;
	int sel = is_sel(wd, i) || i == wd->highlight, focused = uw->focus == wd, caret = focused && i == wd->value;
	int lit = focused || i == wd->highlight;   /* (a drop target looks chosen, focused or not) */
	RGB hi = lit ? C_SELECT : C_FACE, tc = sel && lit ? C_SELTEXT : C_TEXT;
	int len;
	const char *name = item_name(wd, i, &len);
	char nm[512];
	snprintf(nm, sizeof nm, "%.*s", len, name);
	if (big_view(wd)) {
		int cy = y + 4, CW = big_cell_w(wd), box = big_icon(wd);
		if (wd->view == UI_VIEW_THUMBS) {   /* (a frame, as Windows 2000's thumbnails had; blue when chosen) */
			int fx = x + (CW - box) / 2;
			fill(pm, fx, cy, box, box, C_WINDOW);
			RGB edge = sel ? (lit ? C_SELECT : C_SHADOW) : C_LIGHT;
			for (int k = 0; k < (sel ? 2 : 1); k++) {
				fill(pm, fx - k, cy - k, box + 2 * k, 1, edge), fill(pm, fx - k, cy + box - 1 + k, box + 2 * k, 1, edge);
				fill(pm, fx - k, cy - k, 1, box + 2 * k, edge), fill(pm, fx + box - 1 + k, cy - k, 1, box + 2 * k, edge);
			}
			const char *iname = wd->item_icons ? wd->item_icons[i] : NULL;
			Picture p = iname && !strncmp(iname, "#thumb/", 7) ? icons_lookup(iname, THUMBS_PX) : 0;
			if (p)
				icons_draw(s, p, fx + 1, cy + 1, THUMBS_PX);
			else
				item_icon(wd, s, i, fx + (box - 48) / 2, cy + (box - 48) / 2, 48);
			if (wd->dim && wd->dim[i])
				ghost(pm, fx + 1, cy + 1, THUMBS_PX);
		} else {
			item_icon(wd, s, i, x + (CELL_W - 32) / 2, cy, 32);
			if (wd->dim && wd->dim[i])
				ghost(pm, x + (CELL_W - 32) / 2, cy, 32);
			if (sel)   /* the chosen icon tinted blue, as Windows did: half the selection's colour over its shape */
				tint_icon(wd, s, i, x + (CELL_W - 32) / 2, cy, 32);
		}
		if (i == wd->editing)   /* (being renamed: the box over it has the name) */
			return;
		/* the label under it, up to two lines */
		char l1[512], l2[512] = "";
		int maxw = CW - 6;
		snprintf(l1, sizeof l1, "%s", nm);
		if (font_width(font, nm, -1) > maxw) {
			int cut = 0, last_sp = -1;
			while (nm[cut] && font_width(font, nm, cut + 1) <= maxw) {
				if (nm[cut] == ' ')
					last_sp = cut;
				cut++;
			}
			if (last_sp > 0 && nm[cut])
				cut = last_sp;
			snprintf(l1, sizeof l1, "%.*s", cut, nm);
			snprintf(l2, sizeof l2, "%s", nm[cut] == ' ' ? nm + cut + 1 : nm + cut);
		}
		int ty = cy + box + 4, lh = font_height(font), widest = 0;
		if (*l2)   /* (two lines: both laid out as parts of the name) */
			font_paragraph(nm, -1);
		for (int k = 0; k < 2; k++) {
			const char *lt = k ? l2 : l1;
			if (!*lt)
				break;
			int lw = font_width(font, lt, -1);
			if (lw > maxw)
				lw = maxw;
			if (lw > widest)
				widest = lw;
			int lx = x + (CW - lw) / 2;
			if (sel)
				fill(pm, lx - 1, ty + k * lh, lw + 2, lh, hi);
			font_draw_fit(font, s, lx, ty + k * lh + font_ascent(font), maxw, tc, lt);
		}
		font_paragraph(NULL, 0);
		if (caret)
			focus_rect(pm, x + (CW - widest - 2) / 2, ty, widest + 2, (*l2 ? 2 : 1) * lh);
		return;
	}
	if (wd->view == UI_VIEW_PLAIN) {   /* (a list box: the name alone, the whole row highlighted) */
		int base = y + (L->cell_h - font_height(font)) / 2 + font_ascent(font);
		if (sel)
			fill(pm, x, y, L->cell_w, L->cell_h, hi);
		font_draw_fit(font, s, x + 3, base, L->cell_w - 6, tc, nm);
		if (caret)
			focus_rect(pm, x, y, L->cell_w, L->cell_h);
		return;
	}
	/* the small-icon views: icon, then the name (Details: then the other columns) */
	int ch = L->cell_h, name_w = wd->view == UI_VIEW_DETAILS && wd->ncols ? wd->col_w[0] : L->cell_w;
	int ox = x;   /* (a tree's indent and box, a check box, first, when it has them) */
	if (wd->levels) {
		x += wd->levels[i] * INDENT, name_w -= wd->levels[i] * INDENT;
	}
	if (wd->expand) {
		if (wd->expand[i]) {   /* (Windows' box: gray, a minus, and a plus when it's closed) */
			int bx = x + 3, by = y + (ch - 9) / 2;
			fill(pm, bx, by, 9, 9, C_WINDOW);
			XSetForeground(dpy, draw_gc(), pixel(C_SHADOW));
			XDrawRectangle(dpy, pm, draw_gc(), bx, by, 8, 8);
			line(pm, bx + 2, by + 4, bx + 6, by + 4, C_TEXT);
			if (wd->expand[i] == 1)
				line(pm, bx + 4, by + 2, bx + 4, by + 6, C_TEXT);
		}
		x += EXPANDER, name_w -= EXPANDER;
	}
	if (wd->checks) {
		int bx = x + 2, by = y + (ch - CHECK) / 2;
		fill(pm, bx, by, CHECK, CHECK, C_WINDOW);
		bevel(pm, bx, by, CHECK, CHECK, BEVEL_SUNKEN);
		if (wd->checks[i])
			for (int k = 0; k < 3; k++) {
				line(pm, bx + 3, by + 5 + k, bx + 5, by + 7 + k, C_TEXT);
				line(pm, bx + 5, by + 7 + k, bx + 9, by + 3 + k, C_TEXT);
			}
		x += CHECK + 4, name_w -= CHECK + 4;
	}
	item_icon(wd, s, i, x + 2, y + (ch - 16) / 2, 16);
	if (wd->dim && wd->dim[i])
		ghost(pm, x + 2, y + (ch - 16) / 2, 16);
	int tw = font_width(font, nm, -1), room = name_w - 24;
	if (tw > room)
		tw = room;
	int base = y + (ch - font_height(font)) / 2 + font_ascent(font);
	if (sel)
		fill(pm, x + 20, y, tw + 4, ch, hi);
	font_draw_fit(font, s, x + 22, base, room, tc, nm);
	if (caret)
		focus_rect(pm, x + 20, y, tw + 4, ch);
	if (wd->view == UI_VIEW_DETAILS) {
		const char *t = wd->items[i] + len;
		int cx = ox + wd->col_w[0];
		for (int c = 1; c < wd->ncols && *t == '\t'; c++) {
			t++;
			int fl = (int)strcspn(t, "\t"), cw = wd->col_w[c];
			char f[256];
			snprintf(f, sizeof f, "%.*s", fl, t);
			int fw = font_width(font, f, -1);
			int fx = wd->col_right[c] && fw < cw - 12 ? cx + cw - 6 - fw : cx + 6;
			/* (cut at the list's edge when it can't scroll there: nothing spills out, and "..." says there's more;
			   scrolling sideways, the column's own width, the edge clipping it) */
			int room_c = cw - 12, edge = L->ix + L->iw - 2 - fx;
			if (!L->hbar && room_c > edge)
				room_c = edge;
			int cell_w = L->ix + L->iw - cx < cw ? L->ix + L->iw - cx : cw;
			if (wd->draw_cell && cell_w > 8 && wd->draw_cell(wd, s, i, c, cx, y, cell_w, ch))
				;
			else if (room_c > 8)
				font_draw_fit(font, s, fx, base, room_c, C_TEXT, f);
			cx += cw;
			t += fl;
		}
	}
}

/* the content's coordinates (scrolling left out) to the window's, and back */
static void content_origin(const Widget *wd, const Lay *L, int *ox, int *oy)
{
	*ox = L->ix - (wd->view == UI_VIEW_LIST || wd->view == UI_VIEW_DETAILS ? wd->hscroll : 0);
	*oy = L->iy - (wd->view == UI_VIEW_LIST ? 0 : wd->scroll);
}

/* the selection rectangle: dotted, inside the list */
static void draw_band(const Widget *wd, Surface *s, const Lay *L)
{
	int ox, oy;
	content_origin(wd, L, &ox, &oy);
	int x0 = ox + (wd->band_x0 < wd->band_x1 ? wd->band_x0 : wd->band_x1);
	int y0 = oy + (wd->band_y0 < wd->band_y1 ? wd->band_y0 : wd->band_y1);
	int x1 = ox + (wd->band_x0 < wd->band_x1 ? wd->band_x1 : wd->band_x0);
	int y1 = oy + (wd->band_y0 < wd->band_y1 ? wd->band_y1 : wd->band_y0);
	if (x0 < L->ix) x0 = L->ix;
	if (y0 < L->iy) y0 = L->iy;
	if (x1 > L->ix + L->iw - 1) x1 = L->ix + L->iw - 1;
	if (y1 > L->iy + L->ih - 1) y1 = L->iy + L->ih - 1;
	if (x1 <= x0 || y1 <= y0)
		return;
	GC gc = draw_gc();
	XSetForeground(dpy, gc, pixel(C_TEXT));
	XSetLineAttributes(dpy, gc, 1, LineOnOffDash, CapButt, JoinMiter);
	XSetDashes(dpy, gc, 0, "\1\1", 2);
	XDrawRectangle(dpy, s->pm, gc, x0, y0, (unsigned)(x1 - x0), (unsigned)(y1 - y0));
	XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
}

static void draw_list(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	Lay L;
	list_layout(wd, &L);
	clamp_scroll(wd, &L);
	if (wd->view == UI_VIEW_DETAILS && wd->ncols) {   /* the headings: raised buttons, the sort column's arrow */
		int hx = wd->x + 2 - wd->hscroll, hy = wd->y + 2;   /* (scrolled sideways with the columns) */
		draw_clip(s, wd->x + 2, hy, wd->w - 4, HEAD_H);
		for (int c = 0; c < wd->ncols && hx < wd->x + wd->w - 2; c++) {
			int cw = wd->col_w[c];
			if (hx + cw <= wd->x + 2) {
				hx += cw;
				continue;
			}
			fill(pm, hx, hy, cw, HEAD_H, C_FACE);
			bevel(pm, hx, hy, cw, HEAD_H, BEVEL_RAISED);
			font_draw_fit(font, s, hx + 6, hy + (HEAD_H - font_height(font)) / 2 + font_ascent(font), cw - 22,
			              C_TEXT, wd->cols[c] ? wd->cols[c] : "");
			if (c == wd->sort_col && cw > 24) {
				int ax = hx + cw - 12, ay = hy + HEAD_H / 2;
				for (int k = 0; k < 4; k++) {
					int yy = wd->sort_desc ? ay - 2 + k : ay + 1 - k;
					line(pm, ax - 3 + k, yy, ax + 3 - k, yy, C_SHADOW);
				}
			}
			hx += wd->col_w[c];
		}
		if (hx < wd->x + wd->w - 2) {   /* (the rest of the heading row) */
			fill(pm, hx, hy, wd->x + wd->w - 2 - hx, HEAD_H, C_FACE);
			bevel(pm, hx, hy, wd->x + wd->w - 2 - hx, HEAD_H, BEVEL_RAISED);
		}
		draw_unclip(s);
	}
	/* the items in view (and the ones cut by the edges), clipped to the inside */
	int first = wd->view == UI_VIEW_LIST ? wd->hscroll / L.cell_w * L.rows_vis : wd->scroll / L.cell_h * L.per_row;
	int last = wd->view == UI_VIEW_LIST ? first + (L.cols_vis + 2) * L.rows_vis : first + (L.rows_vis + 2) * L.per_row;
	draw_clip(s, L.ix, L.iy, L.iw, L.ih);
	for (int i = first; i < last && i < wd->nitems; i++)
		draw_item(uw, wd, s, &L, i);
	if (wd->band)
		draw_band(wd, s, &L);
	draw_unclip(s);
	if (L.vbar)
		scrollbar(pm, wd->x + wd->w - 2 - SCROLL_W, L.iy, L.ih, wd->scroll, L.ih, L.total * L.cell_h);
	if (L.hbar)   /* (with a scroll bar beside it too: up to its corner, the corner itself plain) */
		hscrollbar(pm, wd->x + 2, wd->y + wd->h - 2 - SCROLL_W, wd->w - 4 - (L.vbar ? SCROLL_W : 0), wd->hscroll, L.iw,
		           h_total(wd, &L));
	if (L.hbar && L.vbar)
		fill(pm, wd->x + wd->w - 2 - SCROLL_W, wd->y + wd->h - 2 - SCROLL_W, SCROLL_W, SCROLL_W, C_FACE);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);   /* (on top: labels may spill) */
}

/* the caret blinks (Control Panel > Keyboard: [keyboard] cursor_blink, a whole blink in ms; 0: steady), while
 * a text box has the focus; it shows at once after each key */
static int caret_on = 1, blink_ms, blinking;

static void caret_tick(void *arg)
{
	(void)arg;
	blinking = 0;
	int any = 0;
	for (UiWindow *w = windows; w; w = w->next)
		if (w->focus && w->focus->type == UI_EDIT && !w->focus->disabled && visible(w->focus))
			any = 1;
	if (!any) {
		caret_on = 1;
		return;
	}
	caret_on = !caret_on;
	for (UiWindow *w = windows; w; w = w->next)
		if (w->focus && w->focus->type == UI_EDIT && !w->focus->disabled && visible(w->focus))
			ui_damage(w->focus);
	blinking = 1;
	ui_timer(blink_ms / 2, caret_tick, NULL);
}

static void caret_restart(void)   /* (a key, or the focus moved: shown, and blinking from now) */
{
	blink_ms = input_cursor_blink();
	caret_on = 1;
	if (blinking)
		ui_timer_cancel(caret_tick, NULL);
	blinking = 0;
	if (blink_ms > 0) {
		blinking = 1;
		ui_timer(blink_ms / 2, caret_tick, NULL);
	}
}

/* a password box shows a star for each character: the text drawn, and where a byte offset falls */
static const char *edit_shown(const Widget *wd, int *len)
{
	static char stars[sizeof wd->text];
	if (!wd->password) {
		*len = (int)strlen(wd->text);
		return wd->text;
	}
	int n = 0;
	for (const unsigned char *p = (const unsigned char *)wd->text; *p; p++)
		if ((*p & 0xc0) != 0x80)
			stars[n++] = '*';
	stars[n] = 0;
	*len = n;
	return stars;
}

static int edit_x(const Widget *wd, int byte)
{
	if (!wd->password)
		return font_width(font, wd->text, byte);
	int chars = 0, len;
	for (int i = 0; i < byte && wd->text[i]; i++)
		chars += ((unsigned char)wd->text[i] & 0xc0) != 0x80;
	return font_width(font, edit_shown(wd, &len), chars);
}

/* what's selected (bytes a to b): the whole when all_selected, else from sel_at to the caret; 0 when nothing is */
static int edit_sel(const Widget *wd, int *a, int *b)
{
	int len = (int)strlen(wd->text);
	if (wd->all_selected && len) {
		*a = 0, *b = len;
		return 1;
	}
	if (!wd->sel_on)
		return 0;
	int s = wd->sel_at > len ? len : wd->sel_at, c = wd->caret > len ? len : wd->caret;
	if (s == c)
		return 0;
	*a = s < c ? s : c, *b = s < c ? c : s;
	return 1;
}

/* ----- edits that wrap ----- */

static int next_char(const char *t, int i);

#define WRAP_PAD 3     /* (inside the bevel, each side) */
#define WRAP_MAX 64

static int line_width(const char *t, int a, int b)   /* (without the spaces hanging at its end) */
{
	while (b > a && t[b - 1] == ' ')
		b--;
	return font_width(font, t + a, b - a);
}


/* where each line starts, wrapping at width w: at the last space that fits (spaces hang past the edge, as in a
   word processor), else at the last character that fits. Returns how many lines (at least 1); start[n] = the end */
static int wrap_lines(const char *t, int w, int *start)
{
	int len = (int)strlen(t), n = 0, p = 0;
	start[n++] = 0;
	while (p < len && n < WRAP_MAX) {
		/* the most that fits, found by halves (a longer piece is never narrower: trailing spaces aside, which
		   line_width leaves out), then the spaces after it, which hang */
		int lo = p, hi = len;
		while (lo < hi) {
			int mid = lo + (hi - lo + 1) / 2;
			while (mid < len && ((unsigned char)t[mid] & 0xc0) == 0x80)   /* (not inside a character) */
				mid++;
			if (mid > hi || line_width(t, p, mid) > w)
				hi = mid - 1;
			else
				lo = mid;
			while (hi > lo && hi < len && ((unsigned char)t[hi] & 0xc0) == 0x80)
				hi--;
		}
		int fit = lo;
		while (fit < len && t[fit] == ' ')
			fit++;
		if (fit >= len)
			break;
		int last_space = -1;   /* (a word that doesn't fit goes to the next line whole, if a space came before it) */
		for (int k = fit; k > p && last_space < 0; k--)
			if (t[k - 1] == ' ')
				last_space = k;
		int end = last_space > p ? last_space : fit > p ? fit : next_char(t, p);
		start[n++] = p = end;
	}
	start[n] = len;
	return n;
}

static int wrap_line_of(const int *start, int n, int byte)
{
	int l = 0;
	while (l + 1 < n && byte >= start[l + 1])
		l++;
	return l;
}

void ui_edit_fit(const Widget *wd, int min_w, int max_w, int *w, int *h)
{
	int start[WRAP_MAX + 1], n = wrap_lines(wd->text, max_w - 2 * WRAP_PAD - 2, start), widest = 0;
	for (int l = 0; l < n; l++) {
		int lw = line_width(wd->text, start[l], start[l + 1]);
		widest = lw > widest ? lw : widest;
	}
	*w = widest + 2 * WRAP_PAD + 2 + 2;   /* (and room for the caret) */
	*w = *w > max_w ? max_w : *w < min_w ? min_w : *w;
	*h = n * font_height(font) + 6;
}

static void draw_edit_wrapped(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, wd->disabled ? C_FACE : C_WINDOW);
	XSetForeground(dpy, draw_gc(), pixel(C_TEXT));   /* (a thin black frame, as Windows' rename box) */
	XDrawRectangle(dpy, pm, draw_gc(), wd->x, wd->y, (unsigned)wd->w - 1, (unsigned)wd->h - 1);
	int start[WRAP_MAX + 1], n = wrap_lines(wd->text, wd->w - 2 * WRAP_PAD - 2, start), lh = font_height(font);
	int focused = uw->focus == wd && !wd->disabled, sa = 0, sb = 0, sel = focused && edit_sel(wd, &sa, &sb);
	int cl = wrap_line_of(start, n, wd->caret);
	draw_clip(s, wd->x + 1, wd->y + 1, wd->w - 2, wd->h - 2);
	for (int l = 0; l < n; l++) {
		int a = start[l], b = start[l + 1], lw = line_width(wd->text, a, b);
		int x = wd->x + (wd->w - lw) / 2, y = wd->y + 3 + l * lh;
		font_draw(font, s, x, y + font_ascent(font), wd->disabled ? C_GRAYTEXT : C_TEXT, wd->text + a, b - a);
		int ra = sa > a ? sa : a, rb = sb < b ? sb : b;
		if (sel && rb > ra) {   /* (this line's part of the selection, over it) */
			int rx = x + font_width(font, wd->text + a, ra - a), rw = font_width(font, wd->text + ra, rb - ra);
			fill(pm, rx, y, rw, lh, C_SELECT);
			font_draw(font, s, rx, y + font_ascent(font), C_SELTEXT, wd->text + ra, rb - ra);
		}
		if (l == cl && focused && !sel && caret_on) {
			int cx = x + font_width(font, wd->text + a, wd->caret - a);
			fill(pm, cx > wd->x + wd->w - 3 ? wd->x + wd->w - 3 : cx, y, 1, lh, C_TEXT);
		}
	}
	draw_unclip(s);
}

/* the byte nearest to x on line l */
static int wrap_byte_at(const Widget *wd, const int *start, int l, int x)
{
	int a = start[l], b = start[l + 1], lw = line_width(wd->text, a, b);
	if (b > a && wd->text[b - 1] == ' ' && b < (int)strlen(wd->text))   /* (a wrapped line's hanging space: not a place) */
		b--;
	int target = x - (wd->x + (wd->w - lw) / 2), best = a;
	for (int i = a; i < b;) {
		int nx = next_char(wd->text, i);
		if (target < (font_width(font, wd->text + a, i - a) + font_width(font, wd->text + a, nx - a)) / 2)
			break;
		best = i = nx;
	}
	return best;
}

static void draw_edit(UiWindow *uw, Widget *wd, Surface *s)
{
	if (wd->wrap) {
		draw_edit_wrapped(uw, wd, s);
		return;
	}
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, wd->disabled ? C_FACE : C_WINDOW);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	/* the text scrolls with the caret; drawn in a buffer of its own, so it stays inside the box */
	static Surface field;
	int fw = wd->w - 4, fh = wd->h - 4;
	surface_ensure(&field, fw, fh);
	draw_scratch_begin();
	fill(field.pm, 0, 0, fw, fh, wd->disabled ? C_FACE : C_WINDOW);
	int cx = edit_x(wd, wd->caret), len;
	const char *shown = edit_shown(wd, &len);
	if (cx - wd->scroll > fw - 4)
		wd->scroll = cx - (fw - 4);
	if (cx < wd->scroll)
		wd->scroll = cx;
	int base = (fh - font_height(font)) / 2 + font_ascent(font);
	int focused = uw->focus == wd && !wd->disabled;
	if (!len && !focused && wd->hint)
		font_draw(font, &field, 2, base, C_GRAYTEXT, wd->hint, -1);
	int sa, sb;
	font_draw(font, &field, 2 - wd->scroll, base, wd->disabled ? C_GRAYTEXT : C_TEXT, shown, len);
	if (focused && edit_sel(wd, &sa, &sb)) {   /* (the selected part over it; for a password, its stars) */
		int xa = edit_x(wd, sa), xb = edit_x(wd, sb), ca = sa, cb = sb;
		if (wd->password) {
			ca = cb = 0;
			for (int i = 0; i < sb; i++)
				if (((unsigned char)wd->text[i] & 0xc0) != 0x80)
					cb++, ca += i < sa;
		}
		fill(field.pm, 2 + xa - wd->scroll, 1, xb - xa, fh - 2, C_SELECT);
		font_draw(font, &field, 2 + xa - wd->scroll, base, C_SELTEXT, shown + ca, cb - ca);
	} else if (focused && caret_on)
		fill(field.pm, 2 + cx - wd->scroll, 1, 1, fh - 2, C_TEXT);
	draw_scratch_end();   /* (the copy into the window's buffer is clipped again) */
	XCopyArea(dpy, field.pm, pm, draw_gc(), 0, 0, (unsigned)fw, (unsigned)fh, wd->x + 2, wd->y + 2);
}

/* the message box icons when the theme has none: Windows' round white balloon with a blue letter
 * (information, question), or the red circle with a white cross (error), the yellow sign (warning) */
static void message_icon(Pixmap pm, Surface *s, int x, int y, const char *kind)
{
	GC gc = draw_gc();
	int err = !strcmp(kind, "error"), warn = !strcmp(kind, "warning");
	if (warn) {
		XPoint tri[] = {{x + 16, y + 2}, {x + 31, y + 29}, {x + 1, y + 29}};
		XSetForeground(dpy, gc, pixel((RGB){255, 220, 0}));
		XFillPolygon(dpy, pm, gc, tri, 3, Convex, CoordModeOrigin);
		XSetForeground(dpy, gc, pixel(C_TEXT));
		XDrawLines(dpy, pm, gc, (XPoint[]){{x + 16, y + 2}, {x + 31, y + 29}, {x + 1, y + 29}, {x + 16, y + 2}}, 4,
		           CoordModeOrigin);
		fill(pm, x + 15, y + 11, 3, 10, C_TEXT);
		fill(pm, x + 15, y + 23, 3, 3, C_TEXT);
		return;
	}
	XSetForeground(dpy, gc, pixel(C_SHADOW));   /* (a soft shadow, then the balloon) */
	XFillArc(dpy, pm, gc, x + 3, y + 3, 28, 28, 0, 360 * 64);
	XSetForeground(dpy, gc, pixel(err ? (RGB){220, 30, 30} : C_WINDOW));
	XFillArc(dpy, pm, gc, x + 1, y + 1, 28, 28, 0, 360 * 64);
	XSetForeground(dpy, gc, pixel(err ? (RGB){120, 0, 0} : C_TEXT));
	XDrawArc(dpy, pm, gc, x + 1, y + 1, 27, 27, 0, 360 * 64);
	if (err) {
		for (int k = -1; k <= 1; k++) {
			line(pm, x + 9 + k, y + 9, x + 20 + k, y + 20, C_WINDOW);
			line(pm, x + 20 + k, y + 9, x + 9 + k, y + 20, C_WINDOW);
		}
		return;
	}
	const char *letter = !strcmp(kind, "question") ? "?" : "i";
	static BFont *big;
	if (!big)
		big = font_open(dpy, "Times New Roman,Liberation Serif,DejaVu Serif:pixelsize=20:bold");
	BFont *f = big ? big : bold;
	font_draw(f, s, x + 15 - font_width(f, letter, -1) / 2, y + 15 - font_height(f) / 2 + font_ascent(f),
	          (RGB){0, 0, 200}, letter, -1);
}

/* a text's lines in width w: each one's bytes, its skipped break counted in (take | skip << 12); how many */
static int wrap_text(BFont *f, const char *p, int w, unsigned short *lens, int max)
{
	int n = 0;
	while (*p && n < max) {
		int take = 0, last_sp = -1;
		while (p[take] && p[take] != '\n' && font_width(f, p, take + 1) <= w) {
			if (p[take] == ' ')
				last_sp = take;
			take++;
		}
		if (p[take] && p[take] != '\n' && last_sp > 0)
			take = last_sp;
		else if (!take && p[take] && p[take] != '\n')
			take = 1;   /* (a word wider than the label: cut it rather than stall) */
		if (take > 0xfff)
			take = 0xfff;
		int skip = 0;
		if (p[take] == '\n')
			skip = 1;
		else
			while (skip < 15 && p[take + skip] == ' ')
				skip++;
		lens[n++] = (unsigned short)(take | (skip << 12));
		p += take + skip;
	}
	return n;
}

int ui_text_lines(const char *text, int w, int b)
{
	unsigned short lens[48];
	return wrap_text(b ? bold : font, text, w, lens, 48);
}

static void draw_widget(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int focused = uw->focus == wd, yc = wd->y + wd->h / 2;
	switch (wd->type) {
	case UI_LABEL: {
		/* word-wrapped to its width; '\n' breaks a line, "\n\n" leaves a blank one. The breaks are worked
		 * out once per text and width (wrap_len: each line's bytes, its skipped break counted in) */
		BFont *f = wd->value ? bold : font;
		if (!wd->wrap_ok || wd->wrap_w != wd->w) {
			wd->wrap_w = (short)wd->w;
			wd->wrap_n = wrap_text(f, wd->text, wd->w, wd->wrap_len, 48);
			wd->wrap_ok = 1;
		}
		int y = wd->y + font_ascent(f), lh = font_height(f) + 1, n = wd->wrap_n;
		int cut = wd->clip && n > (wd->h + 1) / lh;   /* (more than fits: the last line that does ends in "...") */
		if (cut)
			n = (wd->h + 1) / lh > 0 ? (wd->h + 1) / lh : 1;
		const char *p = wd->text;
		for (int k = 0; k < n; k++) {
			int take = wd->wrap_len[k] & 0xfff, skip = wd->wrap_len[k] >> 12;
			/* (each line laid out as part of its paragraph: the text from the last line break to the next) */
			if (p == wd->text || p[-1] == '\n')
				font_paragraph(p, (int)strcspn(p, "\n"));
			char line[600];
			const char *t = p;
			int len = take;
			if (cut && k == n - 1) {   /* (whole characters dropped until it fits with the dots) */
				int dots = font_width(f, "...", 3);
				if (len > 590)
					len = 590;
				while (len > 0 && font_width(f, p, len) + dots > wd->w)
					while (--len > 0 && ((unsigned char)p[len] & 0xc0) == 0x80)
						;
				while (len > 0 && p[len - 1] == ' ')
					len--;
				snprintf(line, sizeof line, "%.*s...", len, p);
				t = line, len += 3;
			}
			if (wd->disabled) {
				font_draw(f, s, wd->x + 1, y + 1, C_HILIGHT, t, len);
				font_draw(f, s, wd->x, y, C_GRAYTEXT, t, len);
			} else
				font_draw(f, s, wd->x, y, C_TEXT, t, len);
			y += lh;
			p += take + skip;
		}
		font_paragraph(NULL, 0);
		break;
	}
	case UI_BUTTON: {
		int down = uw->pressed == wd && uw->pressed_inside;
		int x = wd->x, y = wd->y, w = wd->w, h = wd->h;
		fill(pm, x, y, w, h, C_FACE);
		int outline = (wd->is_default && !(focused == 0 && uw->focus && uw->focus->type == UI_BUTTON)) || focused;
		if (outline) {   /* the default (or focused) button: a black outline round it */
			fill(pm, x, y, w, 1, C_TEXT);
			fill(pm, x, y + h - 1, w, 1, C_TEXT);
			fill(pm, x, y, 1, h, C_TEXT);
			fill(pm, x + w - 1, y, 1, h, C_TEXT);
			x++, y++, w -= 2, h -= 2;
		}
		if (down) {   /* pressed: flat, a shadow line inside */
			fill(pm, x, y, w, 1, C_SHADOW);
			fill(pm, x, y + h - 1, w, 1, C_SHADOW);
			fill(pm, x, y, 1, h, C_SHADOW);
			fill(pm, x + w - 1, y, 1, h, C_SHADOW);
		} else
			bevel(pm, x, y, w, h, BEVEL_RAISED);
		int tw = font_width(font, wd->text, -1);
		text_state(s, font, wd->x + (wd->w - tw) / 2 + down, yc + down, wd->disabled, wd->text);
		if (focused)
			focus_rect(pm, wd->x + 4, wd->y + 4, wd->w - 8, wd->h - 8);
		break;
	}
	case UI_CHECK:
	case UI_RADIO: {
		int bx = wd->x, by = yc - (wd->type == UI_CHECK ? CHECK : RADIO) / 2;
		int down = uw->pressed == wd && uw->pressed_inside;
		RGB inside = wd->disabled || down ? C_FACE : C_WINDOW, mark = wd->disabled ? C_GRAYTEXT : C_TEXT;
		if (wd->type == UI_CHECK) {
			fill(pm, bx, by, CHECK, CHECK, inside);
			bevel(pm, bx, by, CHECK, CHECK, BEVEL_SUNKEN);
			if (wd->value)
				for (int k = 0; k < 3; k++) {
					line(pm, bx + 3, by + 5 + k, bx + 5, by + 7 + k, mark);
					line(pm, bx + 5, by + 7 + k, bx + 9, by + 3 + k, mark);
				}
		} else {
			GC gc = draw_gc();
			XSetForeground(dpy, gc, pixel(inside));
			XFillArc(dpy, pm, gc, bx + 1, by + 1, RADIO - 2, RADIO - 2, 0, 360 * 64);
			XSetForeground(dpy, gc, pixel(C_SHADOW));
			XDrawArc(dpy, pm, gc, bx, by, RADIO - 1, RADIO - 1, 45 * 64, 180 * 64);
			XSetForeground(dpy, gc, pixel(C_HILIGHT));
			XDrawArc(dpy, pm, gc, bx, by, RADIO - 1, RADIO - 1, 225 * 64, 180 * 64);
			XSetForeground(dpy, gc, pixel(C_DKSHADOW));
			XDrawArc(dpy, pm, gc, bx + 1, by + 1, RADIO - 3, RADIO - 3, 45 * 64, 180 * 64);
			if (wd->value) {
				XSetForeground(dpy, gc, pixel(mark));
				XFillArc(dpy, pm, gc, bx + 4, by + 4, 4, 4, 0, 360 * 64);
			}
		}
		int tx = bx + (wd->type == UI_CHECK ? CHECK : RADIO) + 5;
		text_state(s, font, tx, yc, wd->disabled, wd->text);
		if (focused)
			focus_rect(pm, tx - 2, yc - font_height(font) / 2 - 1, font_width(font, wd->text, -1) + 4,
			           font_height(font) + 2);
		break;
	}
	case UI_PROGRESS: {   /* (Windows 2000's: blocks; going round when how much isn't known) */
		fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
		bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
		int step = 10, n = (wd->w - 4) / step;
		if (wd->max > 0) {
			int v = wd->value < 0 ? 0 : wd->value > wd->max ? wd->max : wd->value;
			for (int i = 0, lit = (int)((long long)n * v / wd->max); i < lit; i++)
				fill(pm, wd->x + 2 + i * step, wd->y + 2, 8, wd->h - 4, C_SELECT);
		} else
			for (int i = 0; i < 5 && n; i++)
				fill(pm, wd->x + 2 + (wd->value + i) % n * step, wd->y + 2, 8, wd->h - 4, C_SELECT);
		break;
	}
	case UI_GROUP: {
		int ty = wd->y + font_height(font) / 2;
		line(pm, wd->x, ty, wd->x + wd->w - 2, ty, C_SHADOW);
		line(pm, wd->x, ty, wd->x, wd->y + wd->h - 2, C_SHADOW);
		line(pm, wd->x, wd->y + wd->h - 2, wd->x + wd->w - 2, wd->y + wd->h - 2, C_SHADOW);
		line(pm, wd->x + wd->w - 2, ty, wd->x + wd->w - 2, wd->y + wd->h - 2, C_SHADOW);
		line(pm, wd->x + 1, ty + 1, wd->x + wd->w - 3, ty + 1, C_HILIGHT);
		line(pm, wd->x + 1, ty + 1, wd->x + 1, wd->y + wd->h - 3, C_HILIGHT);
		line(pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w - 1, wd->y + wd->h - 1, C_HILIGHT);
		line(pm, wd->x + wd->w - 1, ty, wd->x + wd->w - 1, wd->y + wd->h - 1, C_HILIGHT);
		if (*wd->text) {
			int tw = font_width(font, wd->text, -1);
			fill(pm, wd->x + 6, wd->y, tw + 4, font_height(font), C_FACE);
			text_state(s, font, wd->x + 8, ty, wd->disabled, wd->text);
		}
		break;
	}
	case UI_TABS:
		draw_tabs(uw, wd, s);
		break;
	case UI_TRACKBAR:
		draw_trackbar(uw, wd, s);
		break;
	case UI_COMBO: {
		fill(pm, wd->x, wd->y, wd->w, wd->h, wd->disabled ? C_FACE : C_WINDOW);
		bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
		int bx = wd->x + wd->w - 2 - COMBO_BTN, by = wd->y + 2, bh = wd->h - 4;
		int open = drop.owner == wd;
		fill(pm, bx, by, COMBO_BTN, bh, C_FACE);
		if (open) {
			fill(pm, bx, by, COMBO_BTN, 1, C_SHADOW);
			fill(pm, bx, by, 1, bh, C_SHADOW);
			fill(pm, bx + COMBO_BTN - 1, by, 1, bh, C_SHADOW);
			fill(pm, bx, by + bh - 1, COMBO_BTN, 1, C_SHADOW);
		} else
			bevel(pm, bx, by, COMBO_BTN, bh, BEVEL_RAISED);
		arrow_down(pm, bx + COMBO_BTN / 2 + open, by + bh / 2 - 1 + open, wd->disabled ? C_GRAYTEXT : C_TEXT);
		const char *t = wd->value >= 0 && wd->value < wd->nitems ? wd->items[wd->value] : "";
		int tw = wd->w - COMBO_BTN - 8;
		if (focused && !wd->disabled) {
			fill(pm, wd->x + 3, wd->y + 3, tw + 1, wd->h - 6, C_SELECT);
			font_draw_fit(font, s, wd->x + 4, yc - font_height(font) / 2 + font_ascent(font), tw - 2, C_SELTEXT, t);
			focus_rect(pm, wd->x + 3, wd->y + 3, tw + 1, wd->h - 6);
		} else
			font_draw_fit(font, s, wd->x + 4, yc - font_height(font) / 2 + font_ascent(font), tw - 2,
			              wd->disabled ? C_GRAYTEXT : C_TEXT, t);
		break;
	}
	case UI_EDIT:
		draw_edit(uw, wd, s);
		break;
	case UI_LIST:
		draw_list(uw, wd, s);
		break;
	case UI_ICON: {
		Picture p = icons_lookup(wd->icon_name, wd->icon_size);
		if (p)
			icons_draw(s, p, wd->x, wd->y, wd->icon_size);
		else if (wd->draw)
			wd->draw(wd, s);
		else if (!strncmp(wd->icon_name, "dialog-", 7))
			message_icon(pm, s, wd->x, wd->y, wd->icon_name + 7);
		break;
	}
	case UI_CUSTOM:
		if (wd->draw)
			wd->draw(wd, s);
		break;
	case UI_MENUBAR: {   /* flat names; the open one sunken */
		int x = wd->x + 2;
		for (int i = 0; i < wd->nitems; i++) {
			int tw = font_width(font, wd->items[i], -1) + 14;
			if (i == wd->anchor)
				bevel(pm, x, wd->y + 1, tw, wd->h - 2, BEVEL_THIN_IN);
			text_at(s, font, x + 7 + (i == wd->anchor), yc + (i == wd->anchor), C_TEXT, wd->items[i]);
			x += tw;
		}
		break;
	}
	}
}


static int menubar_at(const Widget *wd, int x, int *ix, int *iw)
{
	int bx = wd->x + 2;
	for (int i = 0; i < wd->nitems; i++) {
		int tw = font_width(font, wd->items[i], -1) + 14;
		if (x >= bx && x < bx + tw) {
			*ix = bx, *iw = tw;
			return i;
		}
		bx += tw;
	}
	return -1;
}

/* ---------- redrawing only what changed ---------- */

/* what a widget looks like, in one number: any change in it means a redraw. Lists leave out their
 * selection and focus (they repaint just the two items those touch) */
static unsigned widget_sig(UiWindow *uw, Widget *wd)
{
	unsigned h = 2166136261u;
#define MIX(v) (h = (h ^ (unsigned)(v)) * 16777619u)
	MIX(visible(wd));
	MIX(wd->disabled);
	MIX(wd->x), MIX(wd->y), MIX(wd->w), MIX(wd->h);
	MIX(wd->scroll), MIX(wd->nitems), MIX((uintptr_t)wd->items), MIX(wd->view);
	if (wd->type != UI_LIST) {
		MIX(wd->value);
		MIX(uw->focus == wd);
	}
	MIX(uw->pressed == wd && uw->pressed_inside);
	MIX(wd->min), MIX(wd->max), MIX(wd->caret), MIX(wd->all_selected), MIX(wd->hscroll);
	MIX(wd->sel_on), MIX(wd->sel_at);
	if (wd->type == UI_EDIT && uw->focus == wd)
		MIX(caret_on);
	if (wd->type == UI_MENUBAR)
		MIX(wd->anchor);
	if (wd->type == UI_LIST) {
		MIX(wd->dim_gen), MIX(wd->highlight), MIX(wd->editing), MIX(wd->band);
		if (wd->band)
			MIX(wd->band_x0), MIX(wd->band_y0), MIX(wd->band_x1), MIX(wd->band_y1);
	}
	for (const char *t = wd->text; *t; t++)
		MIX(*t);
#undef MIX
	return h;
}

static void snapshot(UiWindow *uw)
{
	for (Widget *wd = uw->first; wd; wd = wd->next) {
		wd->sig = widget_sig(uw, wd);
		wd->sig_value = wd->type == UI_LIST ? (wd->value + 1) | ((uw->focus == wd) << 30) : 0;
		if (wd->sel && wd->sel_prev)
			memcpy(wd->sel_prev, wd->sel, (size_t)wd->nitems);
	}
}

static int sel_changed(const Widget *wd)
{
	return wd->sel && wd->sel_prev && memcmp(wd->sel, wd->sel_prev, (size_t)wd->nitems) != 0;
}

/* redraws what's inside the rectangles (the widgets underneath, clipped) and puts them on screen */
static void redraw_rects(UiWindow *uw, XRectangle *r, int n)
{
	surface_ensure(&uw->buf, uw->w, uw->h);
	for (int k = 0; k < n; k++) {
		draw_clip(&uw->buf, r[k].x, r[k].y, r[k].width, r[k].height);
		fill(uw->buf.pm, r[k].x, r[k].y, r[k].width, r[k].height, C_FACE);
		for (Widget *wd = uw->first; wd; wd = wd->next)
			if (visible(wd) && wd->x - 3 < r[k].x + r[k].width && r[k].x < wd->x + wd->w + 3 &&
			    wd->y - 3 < r[k].y + r[k].height && r[k].y < wd->y + wd->h + 3)
				draw_widget(uw, wd, &uw->buf);
		if (uw->on_overlay)
			uw->on_overlay(uw, &uw->buf);
		draw_unclip(&uw->buf);
		XCopyArea(dpy, uw->buf.pm, uw->xwin, draw_gc(), r[k].x, r[k].y, r[k].width, r[k].height, r[k].x, r[k].y);
	}
}

static int list_item_rect(Widget *wd, int i, XRectangle *r)   /* (on screen now; 0 when scrolled out) */
{
	Lay L;
	list_layout(wd, &L);
	int x, y;
	if (!cell_rect(wd, &L, i, &x, &y))
		return 0;
	*r = (XRectangle){(short)x, (short)y, (unsigned short)L.cell_w, (unsigned short)L.cell_h};
	return 1;
}

static void refresh(UiWindow *uw)
{
	XRectangle r[32];
	int n = 0, all = 0;
	for (Widget *wd = uw->first; wd && !all; wd = wd->next) {
		unsigned sig = widget_sig(uw, wd);
		int lv = wd->type == UI_LIST ? (wd->value + 1) | ((uw->focus == wd) << 30) : 0;
		if (sig == wd->sig && lv == wd->sig_value && !sel_changed(wd))
			continue;
		if (wd->type == UI_TABS || n > 28) {
			all = 1;
			break;
		}
		if (sig == wd->sig) {   /* a list's selection or focus moved: just the items that look different */
			XRectangle a;
			int old = (wd->sig_value & ~(1 << 30)) - 1, cnt = 0;
			for (int i = 0; i < wd->nitems && n < 30; i++) {
				int differs = i == old || i == wd->value || (wd->sel && wd->sel[i] != wd->sel_prev[i]);
				if (differs && list_item_rect(wd, i, &a)) {
					if (++cnt > 24)
						break;
					r[n++] = a;
				}
			}
			if (cnt > 24) {   /* (many: the list as a whole) */
				n -= 24;
				r[n++] = (XRectangle){(short)wd->x, (short)wd->y, (unsigned short)wd->w, (unsigned short)wd->h};
			} else if (n >= 30) {   /* (no room left to list them: everything) */
				all = 1;
				break;
			}
			continue;
		}
		r[n++] = (XRectangle){(short)(wd->x - 3), (short)(wd->y - 3), (unsigned short)(wd->w + 6),
		                      (unsigned short)(wd->h + 6)};   /* (focus rectangles reach outside a little) */
	}
	if (all)
		ui_redraw(uw);
	else if (n) {
		redraw_rects(uw, r, n);
		snapshot(uw);
	}
}

void ui_damage_rect(UiWindow *uw, int x, int y, int w, int h)
{
	if (x < 0)
		w += x, x = 0;
	if (y < 0)
		h += y, y = 0;
	if (x + w > uw->w)
		w = uw->w - x;
	if (y + h > uw->h)
		h = uw->h - y;
	if (w <= 0 || h <= 0)
		return;
	XRectangle r = {(short)x, (short)y, (unsigned short)w, (unsigned short)h};
	redraw_rects(uw, &r, 1);
}

void ui_damage(Widget *wd)   /* (a custom widget whose look changed outside the toolkit's view) */
{
	if (!visible(wd) || wd->w <= 0 || wd->h <= 0)   /* (not laid out yet: nothing to show) */
		return;
	XRectangle r = {(short)(wd->x - 3), (short)(wd->y - 3), (unsigned short)(wd->w + 6), (unsigned short)(wd->h + 6)};
	redraw_rects(wd->win, &r, 1);
}

void ui_list_show(Widget *wd, int i)   /* scrolls so that item i is in view */
{
	if (i < 0 || i >= wd->nitems)
		return;
	Lay L;
	list_layout(wd, &L);
	if (wd->view == UI_VIEW_LIST) {
		int x = i / L.rows_vis * L.cell_w;
		if (x < wd->hscroll)
			wd->hscroll = x;
		else if (x + L.cell_w > wd->hscroll + L.iw)
			wd->hscroll = x + L.cell_w - L.iw;
		return;
	}
	int y = i / L.per_row * L.cell_h;
	if (y < wd->scroll)
		wd->scroll = y;
	else if (y + L.cell_h > wd->scroll + L.ih)
		wd->scroll = y + L.cell_h - L.ih;
}

int ui_list_selected(Widget *wd, int *out, int max)
{
	int n = 0;
	for (int i = 0; i < wd->nitems && n < max; i++)
		if (is_sel(wd, i))
			out[n++] = i;
	return n;
}

void ui_list_select(Widget *wd, int i, int on)
{
	if (i < 0 || i >= wd->nitems)
		return;
	if (wd->multi && wd->sel)
		wd->sel[i] = (char)on;
	else if (on)
		wd->value = i;
}

void ui_list_select_all(Widget *wd, int on)
{
	if (wd->multi && wd->sel)
		memset(wd->sel, on, (size_t)wd->nitems);
}

void ui_list_columns(Widget *wd, const char *const *names, const int *widths, const int *right, int n)
{
	if (n > 8)
		n = 8;
	for (int c = 0; c < wd->ncols; c++)
		free(wd->cols[c]);
	for (int c = 0; c < n; c++) {
		wd->cols[c] = strdup(names[c]);
		wd->col_w[c] = widths[c];
		wd->col_right[c] = right ? right[c] : 0;
	}
	wd->ncols = n;
}

int ui_list_item_rect(Widget *wd, int i, int *x, int *y, int *w, int *h)
{
	Lay L;
	list_layout(wd, &L);
	int cx, cy;
	if (!cell_rect(wd, &L, i, &cx, &cy))
		return 0;
	if (big_view(wd)) {   /* (the label under the icon) */
		*x = cx + 2, *y = cy + 4 + big_icon(wd) + 4, *w = big_cell_w(wd) - 4, *h = font_height(font) + 6;
	} else {
		int off = 18 + lead_w(wd, i);
		*x = cx + off, *y = cy, *w = (wd->view == UI_VIEW_DETAILS && wd->ncols ? wd->col_w[0] : L.cell_w) - off, *h = L.cell_h;
	}
	return 1;
}

void ui_redraw(UiWindow *uw)
{
	surface_ensure(&uw->buf, uw->w, uw->h);
	fill(uw->buf.pm, 0, 0, uw->w, uw->h, C_FACE);
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (visible(wd))
			draw_widget(uw, wd, &uw->buf);
	if (ui_checking)
		check_window(uw);
	if (uw->on_overlay)
		uw->on_overlay(uw, &uw->buf);
	XCopyArea(dpy, uw->buf.pm, uw->xwin, draw_gc(), 0, 0, (unsigned)uw->w, (unsigned)uw->h, 0, 0);
	snapshot(uw);
}

/* ---------- the drop-down list ---------- */

static void drop_draw(void)
{
	if (!drop.win)
		return;
	Widget *wd = drop.owner;
	surface_ensure(&drop.buf, drop.w, drop.h);
	Pixmap pm = drop.buf.pm;
	fill(pm, 0, 0, drop.w, drop.h, C_WINDOW);
	int bar = wd->nitems > drop.rows, iw = drop.w - 2 - (bar ? SCROLL_W : 0);
	draw_clip(&drop.buf, 1, 1, iw, drop.h - 2);   /* (a row half scrolled off shows the half that's left) */
	for (int i = drop.scroll / ROW_H; i < wd->nitems && i * ROW_H - drop.scroll < drop.h - 2; i++) {
		int y = 1 + i * ROW_H - drop.scroll, hot = i == drop.hover;
		if (hot)
			fill(pm, 1, y, iw, ROW_H, C_SELECT);
		font_draw_fit(font, &drop.buf, 3, y + (ROW_H - font_height(font)) / 2 + font_ascent(font), iw - 4,
		              hot ? C_SELTEXT : C_TEXT, wd->items[i]);
	}
	draw_unclip(&drop.buf);
	if (bar)
		scrollbar(pm, drop.w - 1 - SCROLL_W, 1, drop.h - 2, drop.scroll, drop.rows * ROW_H, wd->nitems * ROW_H);
	/* a thin dark border, as Windows drew round list drop-downs */
	fill(pm, 0, 0, drop.w, 1, C_TEXT);
	fill(pm, 0, drop.h - 1, drop.w, 1, C_TEXT);
	fill(pm, 0, 0, 1, drop.h, C_TEXT);
	fill(pm, drop.w - 1, 0, 1, drop.h, C_TEXT);
	XCopyArea(dpy, pm, drop.win, draw_gc(), 0, 0, (unsigned)drop.w, (unsigned)drop.h, 0, 0);
}

static void drop_repeat(void *arg);

static void drop_close(void)
{
	if (!drop.win)
		return;
	drop.held = 0;
	ui_timer_cancel(drop_repeat, NULL);
	XUngrabPointer(dpy, CurrentTime);
	XDestroyWindow(dpy, drop.win);
	surface_free(&drop.buf);
	UiWindow *uw = drop.owner->win;
	drop.win = None;
	drop.owner = NULL;
	ui_redraw(uw);
}

static void drop_open(Widget *wd)
{
	if (!wd->nitems)
		return;
	Window child;
	int rx, ry;
	XTranslateCoordinates(dpy, wd->win->xwin, RootWindow(dpy, scr), wd->x, wd->y + wd->h, &rx, &ry, &child);
	drop.owner = wd;
	drop.rows = wd->nitems < 12 ? wd->nitems : 12;
	drop.w = wd->w;
	drop.h = drop.rows * ROW_H + 2;
	drop.x = rx;
	drop.y = ry;
	int sw, sh;
	ui_screen_size(&sw, &sh);
	if (drop.x + drop.w > sw)   /* (past the right edge: in from it) */
		drop.x = sw - drop.w;
	if (drop.y + drop.h > sh)   /* (no room below: above it) */
		drop.y = ry - wd->h - drop.h;
	drop.hover = wd->value;
	drop.scroll = wd->value >= drop.rows ? (wd->value - drop.rows + 1) * ROW_H : 0;
	drop.held = 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask;
	drop.win = XCreateWindow(dpy, RootWindow(dpy, scr), drop.x, drop.y, (unsigned)drop.w, (unsigned)drop.h, 0,
	                         CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWEventMask,
	                         &a);
	XMapRaised(dpy, drop.win);
	XGrabPointer(dpy, drop.win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	drop_draw();
	ui_redraw(wd->win);
}

static void choose_item(Widget *wd, int i)
{
	if (i < 0 || i >= wd->nitems || i == wd->value)
		return;
	wd->value = i;
	if (wd->on_change)
		wd->on_change(wd);
}

/* typing to find an item (combos, their drop-downs, lists): the first whose text starts with what's been typed
 * in the last second; the same letter again and again goes on to the next one with it, as Windows did.
 * -1 when none matches. */
static int type_ahead(Widget *wd, const char *chars, int n, Time t, int from)
{
	static char typed[64];
	static int len;
	static Time last;
	static Widget *last_wd;
	if (n <= 0 || (unsigned char)chars[0] < ' ' || !wd->nitems)
		return -1;
	if (wd != last_wd || t - last > 1000)
		len = 0;
	last_wd = wd;
	last = t;
	if (len + n < (int)sizeof typed) {
		memcpy(typed + len, chars, (size_t)n);
		len += n;
	}
	int same = 1;   /* (one letter typed over and over: cycle through the items starting with it) */
	for (int i = n; i < len && same; i++)
		same = typed[i] == typed[i % n];
	int want = same ? n : len, start = same ? from + 1 : (from < 0 ? 0 : from);
	for (int k = 0; k < wd->nitems; k++) {
		int i = (start + k) % wd->nitems;
		if (!strncasecmp(wd->items[i], typed, (size_t)want))
			return i;
	}
	return -1;
}

static void thumb(int track, int first, int vis, int total, int *pos, int *len);

static void drop_clamp(void)
{
	int max = (drop.owner->nitems - drop.rows) * ROW_H;
	if (drop.scroll > max)
		drop.scroll = max;
	if (drop.scroll < 0)
		drop.scroll = 0;
}

/* an arrow or the track held: a step (the track's pages stop when the thumb reaches the pointer); 1 when it moved */
static int drop_step(void)
{
	int vis = drop.rows * ROW_H, total = drop.owner->nitems * ROW_H, before = drop.scroll;
	if (drop.page) {
		int pos, len;
		thumb(drop.h - 2 - 2 * SCROLL_W, drop.scroll, vis, total, &pos, &len);
		int at = drop.ptr - SCROLL_W;
		if ((drop.step < 0 && at >= pos) || (drop.step > 0 && at < pos + len))
			return 0;
	}
	drop.scroll += drop.step;
	drop_clamp();
	return drop.scroll != before;
}

static void drop_repeat(void *arg)
{
	(void)arg;
	if (!drop.win || drop.held != 3)
		return;
	if (drop_step())
		drop_draw();
	ui_timer(drop.page ? 80 : 50, drop_repeat, NULL);
}

/* pointer events while the drop-down is open (it has the grab: root positions) */
static void drop_event(XEvent *e)
{
	int x = (e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root) - drop.x;
	int y = (e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root) - drop.y;
	Widget *wd = drop.owner;
	int inside = x >= 0 && y >= 0 && x < drop.w && y < drop.h;
	int bar = wd->nitems > drop.rows, in_bar = bar && x >= drop.w - 1 - SCROLL_W;
	int item = y >= 1 ? (y - 1 + drop.scroll) / ROW_H : -1;
	int vis = drop.rows * ROW_H, total = wd->nitems * ROW_H, track = drop.h - 2 - 2 * SCROLL_W, rel = y - 1;
	if (drop.held) {   /* its scroll bar has the button: the thumb follows the pointer, until it's let go */
		drop.ptr = rel;
		if (e->type == MotionNotify && drop.held == 1) {
			int pos, len, before = drop.scroll;
			thumb(track, drop.scroll, vis, total, &pos, &len);
			if (track - len > 0)
				drop.scroll = (int)((long long)(rel - SCROLL_W - drop.grab) * (total - vis) / (track - len));
			drop_clamp();
			if (drop.scroll != before)
				drop_draw();
		} else if (e->type == ButtonRelease && e->xbutton.button == Button1) {
			drop.held = 0;
			ui_timer_cancel(drop_repeat, NULL);
		}
		return;
	}
	if (e->type == MotionNotify) {
		if (inside && !in_bar && item >= 0 && item < wd->nitems && item != drop.hover) {
			drop.hover = item;
			drop_draw();
		}
	} else if (e->type == ButtonPress) {
		if (!inside) {
			drop_close();
			return;
		}
		int b = e->xbutton.button;
		if (b == Button4 || b == Button5) {   /* the wheel: three rows */
			drop.scroll += b == Button4 ? -3 * ROW_H : 3 * ROW_H;
			drop_clamp();
			drop_draw();
		} else if (in_bar && b == Button1) {   /* the scroll bar, as the lists' works */
			drop.ptr = rel;
			drop.page = 0;
			if (rel < SCROLL_W || rel >= drop.h - 2 - SCROLL_W)
				drop.step = rel < SCROLL_W ? -ROW_H : ROW_H;
			else {
				int pos, len;
				thumb(track, drop.scroll, vis, total, &pos, &len);
				if (rel - SCROLL_W >= pos && rel - SCROLL_W < pos + len) {
					drop.held = 1;
					drop.grab = rel - SCROLL_W - pos;
					return;
				}
				drop.page = 1;
				drop.step = rel - SCROLL_W < pos ? -(vis - ROW_H) : vis - ROW_H;
			}
			drop.held = 3;
			if (drop_step())
				drop_draw();
			ui_timer_cancel(drop_repeat, NULL);
			ui_timer(350, drop_repeat, NULL);   /* (held: repeats after a moment) */
		}
	} else if (e->type == ButtonRelease && inside && !in_bar && e->xbutton.button == Button1 && item >= 0 &&
	           item < wd->nitems) {
		drop_close();
		choose_item(wd, item);
		ui_redraw(wd->win);
	}
}

/* ---------- input ---------- */

static Widget *widget_at(UiWindow *uw, int x, int y)
{
	Widget *hit = NULL;
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (visible(wd) && !(wd->type == UI_TABS && wd->hide_tabs) && x >= wd->x && y >= wd->y && x < wd->x + wd->w &&
		    y < wd->y + wd->h && wd->type != UI_LABEL && wd->type != UI_GROUP && wd->type != UI_ICON)
			hit = wd;   /* (the last added is on top) */
	return hit;
}

static void focus_to(UiWindow *uw, Widget *wd)
{
	Widget *old = uw->focus;
	uw->focus = wd;
	if (wd && wd->type == UI_EDIT)
		caret_restart();
	if (old && old != wd && old->type == UI_EDIT)
		old->sel_on = 0;   /* (a part selected goes with the focus: the text may be changed meanwhile) */
	if (old && old != wd && old->on_blur)
		old->on_blur(old);
}

static void set_focus(UiWindow *uw, Widget *wd)
{
	if (wd && !focusable(wd) && !(wd->type == UI_RADIO && visible(wd) && !wd->disabled))
		return;
	focus_to(uw, wd);
}

static void radio_set(Widget *wd)
{
	for (Widget *o = wd->win->first; o; o = o->next)
		if (o->type == UI_RADIO && o->group == wd->group && o != wd)
			o->value = 0;
	if (!wd->value) {
		wd->value = 1;
		if (wd->on_change)
			wd->on_change(wd);
	}
}

static void click(Widget *wd)   /* a button, check box or radio button let go of over itself */
{
	if (wd->type == UI_CHECK) {
		wd->value = !wd->value;
		if (wd->on_change)
			wd->on_change(wd);
	} else if (wd->type == UI_RADIO)
		radio_set(wd);
	else if (wd->on_change)
		wd->on_change(wd);
}

static void track_to(Widget *wd, int x, int y)
{
	int span = (wd->view ? wd->h : wd->w) - THUMB_W, step = wd->step > 0 ? wd->step : 1;
	if (span < 1)
		span = 1;
	/* nearest value, then the nearest tick: it never rests between two (upright: the top is max) */
	int at = wd->view ? wd->y + wd->h - THUMB_W / 2 - y : x - wd->x - THUMB_W / 2;
	if (at < 0)
		at = 0;
	int v = wd->min + (at * (wd->max - wd->min) + span / 2) / span;
	v = wd->min + ((v - wd->min + step / 2) / step) * step;
	if (v < wd->min)
		v = wd->min;
	if (v > wd->max)
		v = wd->max;
	if (v != wd->value) {
		wd->value = v;
		if (wd->on_change)
			wd->on_change(wd);
	}
}

static int list_index_at(Widget *wd, int x, int y)
{
	Lay L;
	list_layout(wd, &L);
	if (x < L.ix || y < L.iy || x >= L.ix + L.iw || y >= L.iy + L.ih)
		return -1;
	int i;
	if (wd->view == UI_VIEW_LIST) {
		int col = (x - L.ix + wd->hscroll) / L.cell_w, row = (y - L.iy) / L.cell_h;
		if (row >= L.rows_vis)
			return -1;
		i = col * L.rows_vis + row;
	} else {
		int col = (x - L.ix) / L.cell_w, row = (y - L.iy + wd->scroll) / L.cell_h;
		if (col >= L.per_row)
			return -1;
		i = row * L.per_row + col;
	}
	if (i >= wd->nitems)
		return -1;
	/* (in the small views, only on the icon and name: the rest of the row is empty space; full_row: all of it) */
	if (!big_view(wd) && !(wd->full_row && wd->view == UI_VIEW_DETAILS) && wd->view != UI_VIEW_PLAIN) {
		int len;
		const char *t = item_name(wd, i, &len);
		int cx, cy;
		if (!cell_rect(wd, &L, i, &cx, &cy) || x > cx + 26 + lead_w(wd, i) + font_width(font, t, len))
			return -1;
	}
	return i;
}

static Widget *find_button(UiWindow *uw, int cancel)
{
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (wd->type == UI_BUTTON && visible(wd) && !wd->disabled && (cancel ? wd->is_cancel : wd->is_default))
			return wd;
	return NULL;
}

static void focus_move(UiWindow *uw, int dir)   /* Tab / Shift+Tab */
{
	Widget *list[512];
	int n = 0, at = -1;
	for (Widget *wd = uw->first; wd && n < 512; wd = wd->next)
		if (focusable(wd)) {
			if (wd == uw->focus)
				at = n;
			list[n++] = wd;
		}
	if (!n)
		return;
	at = at < 0 ? 0 : (at + dir + n) % n;
	focus_to(uw, list[at]);
}

static void utf8_put(char *out, int *n, unsigned cp)
{
	if (cp < 0x80)
		out[(*n)++] = (char)cp;
	else {
		out[(*n)++] = (char)(0xc0 | (cp >> 6));
		out[(*n)++] = (char)(0x80 | (cp & 0x3f));
	}
}

static int prev_char(const char *t, int i)
{
	while (i > 0 && ((unsigned char)t[--i] & 0xc0) == 0x80)
		;
	return i;
}

static int next_char(const char *t, int i)
{
	int len = (int)strlen(t);
	if (i < len)
		i++;
	while (i < len && ((unsigned char)t[i] & 0xc0) == 0x80)
		i++;
	return i;
}

/* ----- an edit's keys: typing, moving, selecting, the clipboard ----- */

static void edit_unselect(Widget *wd)
{
	wd->all_selected = wd->sel_on = 0;
}

/* Shift held: the selection from where the caret is (all of it: from the start, the caret at the end) */
static void edit_extend(Widget *wd)
{
	if (wd->all_selected) {
		wd->all_selected = 0;
		wd->sel_on = 1, wd->sel_at = 0;
		wd->caret = (int)strlen(wd->text);
	} else if (!wd->sel_on)
		wd->sel_on = 1, wd->sel_at = wd->caret;
}

/* the selection gone from the text (the caret where it was); 0 when there was none */
static int edit_delete_sel(Widget *wd)
{
	int a, b;
	if (!edit_sel(wd, &a, &b))
		return 0;
	memmove(wd->text + a, wd->text + b, strlen(wd->text + b) + 1);
	wd->caret = a;
	edit_unselect(wd);
	return 1;
}

/* text typed or pasted at the caret, over the selection; as much of it as fits (whole characters) */
static void edit_insert(Widget *wd, const char *t, int k)
{
	edit_delete_sel(wd);
	edit_unselect(wd);
	int len = (int)strlen(wd->text), room = (int)sizeof wd->text - 1 - len;
	if (k > room) {
		k = room;
		while (k > 0 && ((unsigned char)t[k] & 0xc0) == 0x80)
			k--;
	}
	if (k <= 0)
		return;
	if (wd->caret > len)
		wd->caret = len;
	memmove(wd->text + wd->caret + k, wd->text + wd->caret, (size_t)(len - wd->caret + 1));
	memcpy(wd->text + wd->caret, t, (size_t)k);
	wd->caret += k;
}

/* words, for Ctrl with the arrows and the erasing keys: letters and digits (and anything beyond ASCII) */
static int word_char(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80;
}

static int word_left(const char *t, int i)    /* (the start of this word, or of the one before) */
{
	while (i > 0 && !word_char((unsigned char)t[i - 1]))
		i--;
	while (i > 0 && word_char((unsigned char)t[i - 1]))
		i--;
	return i;
}

static int word_right(const char *t, int i)   /* (the start of the next word, as Windows' Ctrl+Right) */
{
	int len = (int)strlen(t);
	while (i < len && word_char((unsigned char)t[i]))
		i++;
	while (i < len && !word_char((unsigned char)t[i]))
		i++;
	return i;
}

static unsigned last_context_mods;

unsigned ui_context_mods(void)
{
	return last_context_mods;
}

void ui_clip_copy_text(const char *s)
{
	if (!s || !dpy)
		return;
	static int at_exit;
	if (!at_exit && atexit(clip_keep) == 0)   /* (what's copied stays when the program closes) */
		at_exit = 1;
	clip_init(dpy);
	clip_set_text(s);
}

static void edit_copy(Widget *wd, int cut)
{
	int a, b;
	if (wd->password || !edit_sel(wd, &a, &b))   /* (a password's never copied) */
		return;
	char t[sizeof wd->text];
	memcpy(t, wd->text + a, (size_t)(b - a));
	t[b - a] = 0;
	ui_clip_copy_text(t);
	if (cut && edit_delete_sel(wd) && wd->on_change)
		wd->on_change(wd);
}

static Widget *paste_into;   /* (the clipboard's text may come later: where it goes) */

static int widget_alive(const Widget *wd)
{
	for (UiWindow *uw = windows; uw; uw = uw->next)
		for (Widget *w = uw->first; w; w = w->next)
			if (w == wd)
				return 1;
	return 0;
}

static void pasted(const char *s, size_t len)
{
	Widget *wd = paste_into;
	paste_into = NULL;
	if (!s || !wd || !widget_alive(wd) || wd->disabled)
		return;
	char t[sizeof wd->text];
	int k = 0;
	for (size_t i = 0; i < len && k < (int)sizeof t - 1; i++) {   /* (one line: line ends and tabs as spaces) */
		unsigned char c = (unsigned char)s[i];
		if (c == '\r' && i + 1 < len && s[i + 1] == '\n')
			continue;
		if (c == '\n' || c == '\r' || c == '\t')
			t[k++] = ' ';
		else if (c >= 0x20 && c != 0x7f)
			t[k++] = (char)c;
	}
	edit_insert(wd, t, k);
	caret_restart();
	if (wd->on_change)
		wd->on_change(wd);
	ui_redraw(wd->win);
}

static void edit_paste(Widget *wd)
{
	clip_init(dpy);
	paste_into = wd;
	if (clip_paste_text(pasted) < 0)
		paste_into = NULL;
}

/* a move of the caret: with Shift, the selection grows or shrinks; without, it goes (to its edge, for the arrows) */
static void edit_move(Widget *wd, int to, int shift)
{
	if (shift)
		edit_extend(wd);
	else
		edit_unselect(wd);
	wd->caret = to;
}

static void edit_key(Widget *wd, KeySym sym, const char *chars, int n, int ctrl, int shift)
{
	int len = (int)strlen(wd->text), a = 0, b = 0, sel = edit_sel(wd, &a, &b);
	if (ctrl && (sym == XK_a || sym == XK_A)) {
		wd->all_selected = 1;
		wd->sel_on = 0;
		return;
	}
	if ((ctrl && (sym == XK_c || sym == XK_C || sym == XK_Insert)) || (ctrl && (sym == XK_x || sym == XK_X)) ||
	    (shift && (sym == XK_Delete || sym == XK_KP_Delete) && sel)) {
		edit_copy(wd, sym != XK_c && sym != XK_C && sym != XK_Insert);
		return;
	}
	if ((ctrl && (sym == XK_v || sym == XK_V)) || (shift && sym == XK_Insert)) {
		edit_paste(wd);
		return;
	}
	if (sym == XK_BackSpace || sym == XK_Delete || sym == XK_KP_Delete) {
		if (sel)
			edit_delete_sel(wd);
		else {
			int c = wd->caret > len ? len : wd->caret, from, to;
			if (sym == XK_BackSpace)
				from = ctrl ? word_left(wd->text, c) : c > 0 ? prev_char(wd->text, c) : 0, to = c;
			else
				from = c, to = ctrl ? word_right(wd->text, c) : next_char(wd->text, c);
			if (from == to)
				return;
			memmove(wd->text + from, wd->text + to, (size_t)(len - to + 1));
			wd->caret = from;
			edit_unselect(wd);
		}
	} else if (sym == XK_Left || sym == XK_KP_Left || sym == XK_Right || sym == XK_KP_Right) {
		int left = sym == XK_Left || sym == XK_KP_Left, c = wd->caret > len ? len : wd->caret;
		if (sel && !shift)   /* (the selection goes; the caret to the side it was moved toward) */
			edit_move(wd, ctrl ? (left ? word_left(wd->text, a) : word_right(wd->text, b)) : left ? a : b, 0);
		else if (wd->all_selected)
			edit_move(wd, left ? prev_char(wd->text, len) : len, 1);
		else
			edit_move(wd, ctrl ? (left ? word_left(wd->text, c) : word_right(wd->text, c))
			                   : left ? prev_char(wd->text, c) : next_char(wd->text, c), shift);
		return;
	} else if (wd->wrap && (sym == XK_Up || sym == XK_KP_Up || sym == XK_Down || sym == XK_KP_Down)) {
		int start[WRAP_MAX + 1], nl = wrap_lines(wd->text, wd->w - 2 * WRAP_PAD - 2, start);
		int up = sym == XK_Up || sym == XK_KP_Up, c = wd->caret > len ? len : wd->caret;
		int l = wrap_line_of(start, nl, c), to = l + (up ? -1 : 1), at = c;
		if (to >= 0 && to < nl) {   /* (the same place across, on the line above or below) */
			int lw = line_width(wd->text, start[l], start[l + 1]);
			int x = wd->x + (wd->w - lw) / 2 + font_width(font, wd->text + start[l], c - start[l]);
			at = wrap_byte_at(wd, start, to, x);
		} else
			at = up ? 0 : len;
		if (wd->all_selected && !shift)
			at = up ? 0 : len;
		edit_move(wd, at, shift);
		return;
	} else if (sym == XK_Home || sym == XK_KP_Home || sym == XK_End || sym == XK_KP_End) {
		edit_move(wd, sym == XK_Home || sym == XK_KP_Home ? 0 : len, shift);
		return;
	} else if (n > 0 && !ctrl) {
		char clean[64];
		int k = 0;
		for (int i = 0; i < n && k < 60; i++)
			if ((unsigned char)chars[i] >= 0x20 && chars[i] != 0x7f)
				clean[k++] = chars[i];
		if (!k)
			return;
		edit_insert(wd, clean, k);
	} else
		return;
	if (wd->on_change)
		wd->on_change(wd);
}

static void key_event(UiWindow *uw, XKeyEvent *e)
{
	char chars[64];
	KeySym sym = NoSymbol;
	int n;
	if (uw->ic) {   /* through the input method: dead keys and compose give finished characters, in UTF-8 */
		Status st;
		n = Xutf8LookupString(uw->ic, e, chars, sizeof chars - 1, &sym, &st);
		if (st == XLookupNone || st == XBufferOverflow) {   /* (a dead key on its own: nothing yet) */
			n = 0;
			sym = NoSymbol;
		} else if (st == XLookupKeySym)
			n = 0;
		else if (st == XLookupChars)
			sym = NoSymbol;
	} else {
		char latin[16];
		int ln = XLookupString(e, latin, sizeof latin, &sym, NULL);
		n = 0;
		for (int i = 0; i < ln; i++)
			utf8_put(chars, &n, (unsigned char)latin[i]);
	}
	int ctrl = e->state & ControlMask, shift = e->state & ShiftMask;
	Widget *wd = uw->focus;
	if (uw->on_key && sym != NoSymbol && uw->on_key(uw, sym, e->state))
		return;   /* (the window's own shortcuts) */
	if (wd && wd->type == UI_CUSTOM && wd->on_text && visible(wd) && wd->on_text(wd, sym, chars, n, e->state))
		return;   /* (a custom widget typed in: every key it wants, Tab and Enter too) */
	if (sym == XK_Tab || sym == XK_ISO_Left_Tab) {
		if (ctrl && uw->sheet) {   /* Ctrl+Tab: the next tab page */
			Widget *t = uw->sheet->tabs;
			if (t->nitems > 0) {
				t->value = (t->value + (shift ? t->nitems - 1 : 1)) % t->nitems;
				if (t->on_change)
					t->on_change(t);
			}
		} else
			focus_move(uw, shift || sym == XK_ISO_Left_Tab ? -1 : 1);
		return;   /* (redrawn after the event: what changed) */
	}
	if (wd && wd->type == UI_EDIT && (sym == XK_Return || sym == XK_KP_Enter) && wd->on_activate) {
		wd->on_activate(wd);
		return;
	}
	if (sym == XK_Escape && wd && wd->on_escape) {
		wd->on_escape(wd);
		return;
	}
	if (sym == XK_Escape) {
		Widget *b = find_button(uw, 1);
		if (b)
			click(b);
		else if (uw->on_close)
			uw->on_close(uw);
		else
			ui_close(uw);
		return;
	}
	if (wd && wd->type == UI_EDIT && !wd->disabled && sym != XK_Return && sym != XK_KP_Enter) {
		caret_restart();
		edit_key(wd, sym, chars, n, ctrl, shift);
		return;
	}
	if (sym == XK_Return || sym == XK_KP_Enter) {
		if (wd && wd->type == UI_LIST && wd->value >= 0 && wd->on_activate) {
			wd->on_activate(wd);
			return;
		}
		Widget *b = wd && wd->type == UI_BUTTON ? wd : find_button(uw, 0);
		if (b && !b->disabled)
			click(b);
		return;
	}
	if (!wd)
		return;
	int changed = 1;
	switch (wd->type) {
	case UI_BUTTON:
	case UI_CHECK:
		if (sym == XK_space)
			click(wd);
		else
			changed = 0;
		break;
	case UI_RADIO:
		if (sym == XK_Up || sym == XK_Down || sym == XK_Left || sym == XK_Right) {   /* within its group */
			Widget *grp[64];
			int gn = 0, at = 0;
			for (Widget *o = uw->first; o && gn < 64; o = o->next)
				if (o->type == UI_RADIO && o->group == wd->group && visible(o) && !o->disabled) {
					if (o == wd)
						at = gn;
					grp[gn++] = o;
				}
			if (!gn)
				break;
			int d = sym == XK_Up || sym == XK_Left ? -1 : 1;
			Widget *to = grp[(at + d + gn) % gn];
			radio_set(to);
			uw->focus = to;
		} else
			changed = 0;
		break;
	case UI_TABS:
		if ((sym == XK_Left || sym == XK_Right) && wd->nitems > 0) {
			wd->value = (wd->value + (sym == XK_Left ? wd->nitems - 1 : 1)) % wd->nitems;
			if (wd->on_change)
				wd->on_change(wd);
		} else
			changed = 0;
		break;
	case UI_TRACKBAR: {
		int v = wd->value, step = wd->step > 0 ? wd->step : 1;
		if (sym == XK_Left || sym == XK_Down)
			v -= step;
		else if (sym == XK_Right || sym == XK_Up)
			v += step;
		else if (sym == XK_Home)
			v = wd->min;
		else if (sym == XK_End)
			v = wd->max;
		else {
			changed = 0;
			break;
		}
		if (v < wd->min)
			v = wd->min;
		if (v > wd->max)
			v = wd->max;
		if (v != wd->value) {
			wd->value = v;
			if (wd->on_change)
				wd->on_change(wd);
		}
		break;
	}
	case UI_COMBO: {
		int found;
		if ((sym == XK_Down && (e->state & Mod1Mask)) || sym == XK_F4)
			drop_open(wd);
		else if (sym == XK_Up || sym == XK_Down)
			choose_item(wd, wd->value + (sym == XK_Up ? -1 : 1));
		else if (!ctrl && (found = type_ahead(wd, chars, n, e->time, wd->value)) >= 0)
			choose_item(wd, found);
		else
			changed = 0;
		break;
	}
	case UI_LIST: {
		if ((sym == XK_Menu || (sym == XK_F10 && shift)) && wd->on_context) {
			int item = wd->value >= 0 && wd->value < wd->nitems ? wd->value : -1;
			int rx, ry;
			ui_root_pos(wd, &rx, &ry);
			int cx = wd->w / 2, cy = wd->h / 2;
			XRectangle r;
			if (item >= 0 && list_item_rect(wd, item, &r))
				cx = r.x - wd->x + r.width / 2, cy = r.y - wd->y + r.height / 2;
			last_context_mods = 0;
			wd->on_context(wd, item, rx + cx, ry + cy);
			changed = 0;
			break;
		}
		if (!wd->nitems) {
			changed = 0;
			break;
		}
		if (ctrl && (sym == XK_a || sym == XK_A) && wd->multi) {
			ui_list_select_all(wd, 1);
			if (wd->on_change)
				wd->on_change(wd);
			break;
		}
		if (sym == XK_space && wd->checks && wd->on_check && wd->value >= 0 && wd->value < wd->nitems) {
			wd->on_check(wd, wd->value);
			break;
		}
		if ((sym == XK_Left || sym == XK_Right) && wd->expand && wd->on_expand && wd->value >= 0 &&
		    wd->value < wd->nitems && wd->view == UI_VIEW_DETAILS) {   /* (a tree's: open, close, up to the parent) */
			int i = wd->value, st = wd->expand[i];
			if ((sym == XK_Right && st == 1) || (sym == XK_Left && st == 2))
				wd->on_expand(wd, i);
			else if (sym == XK_Left && wd->levels && wd->levels[i] > 0) {
				int p = i;
				while (p > 0 && wd->levels[p] >= wd->levels[i])
					p--;
				wd->value = wd->anchor = p;
				if (wd->multi && wd->sel) {
					memset(wd->sel, 0, (size_t)wd->nitems);
					wd->sel[p] = 1;
				}
				ui_list_show(wd, p);
				if (wd->on_change)
					wd->on_change(wd);
			} else
				changed = 0;
			break;
		}
		Lay L;
		list_layout(wd, &L);
		/* the step for each arrow in this view (grids: rows; List view: columns sideways) */
		int across = wd->view == UI_VIEW_LIST ? L.rows_vis : 1, down = wd->view == UI_VIEW_LIST ? 1 : L.per_row;
		int page = wd->view == UI_VIEW_LIST ? L.rows_vis * L.cols_vis : L.per_row * L.rows_vis;
		int v = wd->value < 0 ? 0 : wd->value;
		if (sym == XK_Left && wd->view != UI_VIEW_DETAILS)
			v -= across;
		else if (sym == XK_Right && wd->view != UI_VIEW_DETAILS)
			v += across;
		else if (sym == XK_Up)
			v -= down;
		else if (sym == XK_Down)
			v += down;
		else if (sym == XK_Page_Up)
			v -= page;
		else if (sym == XK_Page_Down)
			v += page;
		else if (sym == XK_Home)
			v = 0;
		else if (sym == XK_End)
			v = wd->nitems - 1;
		else if (!ctrl && (v = type_ahead(wd, chars, n, e->time, wd->value)) >= 0)
			e->state &= ~ShiftMask;   /* (found by typing: that one alone) */
		else {
			changed = 0;
			break;
		}
		if (v < 0)
			v = sym == XK_Page_Up ? 0 : wd->value < 0 ? 0 : wd->value;
		if (v >= wd->nitems)   /* (past the end: Page Down to the last; else it stays, or the first when none was) */
			v = sym == XK_Page_Down ? wd->nitems - 1 : wd->value < 0 ? 0 : wd->value;
		if (v >= wd->nitems)
			v = wd->nitems - 1;
		if (wd->anchor >= wd->nitems)
			wd->anchor = -1;
		if (wd->multi && wd->sel) {   /* Shift: from the anchor to here; else just this one */
			if (!(e->state & ShiftMask) || wd->anchor < 0)
				wd->anchor = v;
			memset(wd->sel, 0, (size_t)wd->nitems);
			int a = wd->anchor < v ? wd->anchor : v, b = wd->anchor < v ? v : wd->anchor;
			for (int k = a; k <= b; k++)
				wd->sel[k] = 1;
		}
		wd->value = v;
		ui_list_show(wd, v);
		if (wd->on_change)
			wd->on_change(wd);
		break;
	}
	default:
		changed = 0;
	}
	(void)changed;
}

/* a click in a list: its scroll bars, its headings (sort, or drag an edge to resize), or its items
 * (Ctrl: one more or one less, Shift: a range, double-click: open) */
/* the selection rectangle's far corner to (x, y) in the window: what it touches is selected (scrolling
 * when it's dragged past the edge) */
static void band_to(Widget *wd, int x, int y)
{
	Lay L;
	list_layout(wd, &L);
	if (wd->view == UI_VIEW_LIST) {   /* (past the edge: the further, the faster) */
		if (x < L.ix)
			wd->hscroll -= (L.ix - x) / 2 + 4;
		else if (x >= L.ix + L.iw)
			wd->hscroll += (x - L.ix - L.iw) / 2 + 4;
	} else {
		if (y < L.iy)
			wd->scroll -= (L.iy - y) / 2 + 4;
		else if (y >= L.iy + L.ih)
			wd->scroll += (y - L.iy - L.ih) / 2 + 4;
	}
	clamp_scroll(wd, &L);
	int ox, oy;
	content_origin(wd, &L, &ox, &oy);
	int px1 = wd->band_x1, py1 = wd->band_y1;   /* (where the corner was) */
	wd->band_x1 = x - ox;
	wd->band_y1 = y - oy;
	int bx0 = wd->band_x0 < wd->band_x1 ? wd->band_x0 : wd->band_x1, bx1 = wd->band_x0 ^ wd->band_x1 ^ bx0;
	int by0 = wd->band_y0 < wd->band_y1 ? wd->band_y0 : wd->band_y1, by1 = wd->band_y0 ^ wd->band_y1 ^ by0;
	/* only the items the rectangle covers now or covered before can change: the rows (List view: the
	 * columns) between the lowest and highest edge of the two */
	int lo, hi, first, end;
	if (wd->view == UI_VIEW_LIST) {
		lo = bx0 < px1 ? bx0 : px1, hi = bx1 > px1 ? bx1 : px1;
		first = (lo < 0 ? 0 : lo / L.cell_w) * L.rows_vis;
		end = (hi / L.cell_w + 1) * L.rows_vis;
	} else {
		lo = by0 < py1 ? by0 : py1, hi = by1 > py1 ? by1 : py1;
		first = (lo < 0 ? 0 : lo / L.cell_h) * L.per_row;
		end = (hi / L.cell_h + 1) * L.per_row;
	}
	if (end > wd->nitems)
		end = wd->nitems;
	int changed = 0, last = -1;
	for (int i = first; i < end; i++) {
		int cx, cy, cw, chh;   /* (the item's area in content coordinates: its icon and label) */
		if (wd->view == UI_VIEW_LIST) {
			cx = i / L.rows_vis * L.cell_w, cy = i % L.rows_vis * L.cell_h;
		} else {
			cx = i % L.per_row * L.cell_w, cy = i / L.per_row * L.cell_h;
		}
		cw = L.cell_w, chh = L.cell_h;
		if (big_view(wd))
			cx += 8, cw -= 16;
		else {
			int len;
			const char *t = item_name(wd, i, &len);
			int nw = 26 + font_width(font, t, len);
			cw = nw < cw ? nw : cw;
		}
		int hit = cx < bx1 && bx0 < cx + cw && cy < by1 && by0 < cy + chh;
		char want = (char)(wd->band_base ? wd->band_base[i] ^ hit : hit);
		if (wd->sel[i] != want) {
			wd->sel[i] = want;
			changed = 1;
		}
		if (hit)
			last = i;
	}
	if (last >= 0)
		wd->value = last;
	if (changed && wd->on_change)
		wd->on_change(wd);
}

void ui_list_dim(Widget *wd, int i, int on)
{
	if (i < 0 || i >= wd->nitems)
		return;
	if (!wd->dim && !(wd->dim = calloc((size_t)wd->nitems, 1)))
		return;
	if (wd->dim[i] != (char)on) {
		wd->dim[i] = (char)on;
		wd->dim_gen++;
	}
}

int ui_list_item_at(Widget *wd, int x, int y)
{
	return list_index_at(wd, x, y);
}

/* ---- a list's scroll bars: the thumb dragged (pixel by pixel), the arrows and the track held down ---- */

/* the thumb's place and length on a track of `track` pixels */
static void thumb(int track, int first, int vis, int total, int *pos, int *len)
{
	*len = total > vis ? track * vis / total : track;
	if (*len < 8)
		*len = 8;
	*pos = total > vis ? (int)((long long)(track - *len) * first / (total - vis)) : 0;
}

static int bar_where(const Widget *wd, const Lay *L, int axis, int *track, int *vis, int *total)
{
	*track = (axis ? wd->w - 4 - (L->vbar ? SCROLL_W : 0) : L->ih) - 2 * SCROLL_W;
	*vis = axis ? L->iw : L->ih;
	*total = axis ? h_total(wd, L) : L->total * L->cell_h;
	return axis ? wd->hscroll : wd->scroll;
}

static void set_scroll(Widget *wd, int axis, int v)
{
	Lay L;
	list_layout(wd, &L);
	if (axis)
		wd->hscroll = v;
	else
		wd->scroll = v;
	clamp_scroll(wd, &L);
}

/* one step of an arrow or the track held down; the track's paging stops when the thumb reaches the pointer */
static int bar_step(Widget *wd)
{
	Lay L;
	list_layout(wd, &L);
	int track, vis, total, first = bar_where(wd, &L, wd->sb_axis, &track, &vis, &total);
	if (wd->sb_page) {
		int pos, len;
		thumb(track, first, vis, total, &pos, &len);
		int at = wd->sb_ptr - SCROLL_W;
		if ((wd->sb_step < 0 && at >= pos) || (wd->sb_step > 0 && at < pos + len))
			return 0;
	}
	int before = first;
	set_scroll(wd, wd->sb_axis, first + wd->sb_step);
	return (wd->sb_axis ? wd->hscroll : wd->scroll) != before;
}

static void bar_repeat(void *arg)
{
	Widget *wd = arg;
	if (wd->sb_drag != 3)
		return;
	if (bar_step(wd))
		ui_damage(wd);
	ui_timer(wd->sb_page ? 80 : 50, bar_repeat, wd);   /* (and on, while it's held) */
}

static void bar_press(UiWindow *uw, Widget *wd, const Lay *L, int axis, int rel)
{
	int track, vis, total, first = bar_where(wd, L, axis, &track, &vis, &total), len = track + 2 * SCROLL_W;
	int line_px = axis ? L->cell_w : L->cell_h;
	wd->sb_axis = axis;
	wd->sb_ptr = rel;
	wd->sb_page = 0;
	uw->pressed = wd;
	uw->pressed_inside = 1;
	if (rel < SCROLL_W || rel >= len - SCROLL_W) {   /* an arrow: a line (an item's row) at a time */
		wd->sb_step = rel < SCROLL_W ? -line_px : line_px;
	} else {
		int pos, tl;
		thumb(track, first, vis, total, &pos, &tl);
		if (rel - SCROLL_W >= pos && rel - SCROLL_W < pos + tl) {   /* the thumb: dragged */
			wd->sb_drag = axis ? 2 : 1;
			wd->sb_grab = rel - SCROLL_W - pos;
			return;
		}
		wd->sb_page = 1;   /* the track: a page at a time, toward the pointer */
		int page = vis - line_px > line_px ? vis - line_px : line_px;
		wd->sb_step = rel - SCROLL_W < pos ? -page : page;
	}
	wd->sb_drag = 3;
	bar_step(wd);
	ui_timer_cancel(bar_repeat, wd);
	ui_timer(350, bar_repeat, wd);   /* (held: repeats after a moment, as Windows' did) */
}

/* the pointer moved with the button held on a scroll bar */
static void bar_motion(Widget *wd, int x, int y)
{
	Lay L;
	list_layout(wd, &L);
	int rel = wd->sb_axis ? x - wd->x - 2 : y - L.iy;
	wd->sb_ptr = rel;
	if (wd->sb_drag == 1 || wd->sb_drag == 2) {
		int track, vis, total, pos, len;
		int first = bar_where(wd, &L, wd->sb_axis, &track, &vis, &total);
		thumb(track, first, vis, total, &pos, &len);
		int room = track - len, want = rel - SCROLL_W - wd->sb_grab;
		if (room > 0)
			set_scroll(wd, wd->sb_axis, (int)((long long)want * (total - vis) / room));
	}
}

static void bar_release(Widget *wd)
{
	wd->sb_drag = 0;
	ui_timer_cancel(bar_repeat, wd);
}

/* ---- the same for custom widgets (UiBar) ---- */

void ui_bar_clamp(UiBar *b)
{
	if (b->first > b->total - b->vis)
		b->first = b->total - b->vis;
	if (b->first < 0)
		b->first = 0;
}

static int ubar_step(UiBar *b)
{
	if (b->page) {
		int pos, len;
		thumb(b->h - 2 * SCROLL_W, b->first, b->vis, b->total, &pos, &len);
		int at = b->ptr - SCROLL_W;
		if ((b->step < 0 && at >= pos) || (b->step > 0 && at < pos + len))
			return 0;
	}
	int before = b->first;
	b->first += b->step;
	ui_bar_clamp(b);
	return b->first != before;
}

static void ubar_repeat(void *arg)
{
	UiBar *b = arg;
	if (b->held != 3 || !window_alive(b->win))   /* (let go, or its window closed while it was held) */
		return;
	if (ubar_step(b))
		ui_damage(b->owner);
	ui_timer(b->page ? 80 : 50, ubar_repeat, b);
}

void ui_bar_press(UiBar *b, int rel, int h)
{
	b->win = b->owner->win;
	b->h = h;
	b->ptr = rel;
	b->page = 0;
	ui_bar_clamp(b);
	if (rel < SCROLL_W || rel >= h - SCROLL_W)
		b->step = rel < SCROLL_W ? -b->line : b->line;
	else {
		int pos, len;
		thumb(h - 2 * SCROLL_W, b->first, b->vis, b->total, &pos, &len);
		if (rel - SCROLL_W >= pos && rel - SCROLL_W < pos + len) {
			b->held = 1;
			b->grab = rel - SCROLL_W - pos;
			return;
		}
		b->page = 1;
		int page = b->vis - b->line > b->line ? b->vis - b->line : b->line;
		b->step = rel - SCROLL_W < pos ? -page : page;
	}
	b->held = 3;
	if (ubar_step(b))
		ui_damage(b->owner);
	ui_timer_cancel(ubar_repeat, b);
	ui_timer(350, ubar_repeat, b);
}

void ui_bar_motion(UiBar *b, int rel)
{
	b->ptr = rel;
	if (b->held != 1)
		return;
	int track = b->h - 2 * SCROLL_W, pos, len, before = b->first;
	thumb(track, b->first, b->vis, b->total, &pos, &len);
	int room = track - len;
	if (room > 0) {
		b->first = (int)((long long)(rel - SCROLL_W - b->grab) * (b->total - b->vis) / room);
		ui_bar_clamp(b);
	}
	if (b->first != before)
		ui_damage(b->owner);
}

void ui_bar_release(UiBar *b)
{
	b->held = 0;
	ui_timer_cancel(ubar_repeat, b);
}

static void list_press(UiWindow *uw, Widget *wd, XButtonEvent *e)
{
	Lay L;
	list_layout(wd, &L);
	if (L.vbar && e->x >= wd->x + wd->w - 2 - SCROLL_W && e->y >= L.iy && e->y < L.iy + L.ih) {
		if (e->button == Button1)
			bar_press(uw, wd, &L, 0, e->y - L.iy);
		return;
	}
	if (L.hbar && e->y >= wd->y + wd->h - 2 - SCROLL_W && e->x >= L.ix && e->x < L.ix + L.iw) {
		if (e->button == Button1)
			bar_press(uw, wd, &L, 1, e->x - wd->x - 2);
		return;
	}
	if (wd->view == UI_VIEW_DETAILS && wd->ncols && e->y < wd->y + 2 + HEAD_H) {
		int hx = wd->x + 2 - wd->hscroll;
		for (int c = 0; c < wd->ncols; c++) {
			hx += wd->col_w[c];
			if (e->x >= hx - 4 && e->x <= hx + 3) {   /* an edge: drag it */
				uw->pressed = wd;
				wd->resizing = c + 1;
				wd->resize_x = e->x - wd->col_w[c];
				return;
			}
			if (e->x < hx) {
				if (wd->on_header)
					wd->on_header(wd, c);
				return;
			}
		}
		return;
	}
	int i = list_index_at(wd, e->x, e->y);
	int cx, cy, at = i >= 0 && cell_rect(wd, &L, i, &cx, &cy) && !big_view(wd) ? e->x - cx : -1;
	int box = at >= 0 && wd->levels ? at - wd->levels[i] * INDENT : at;
	if (e->button == Button1 && box >= 0 && box < EXPANDER && wd->expand && wd->expand[i] && wd->on_expand) {
		wd->on_expand(wd, i);   /* (a tree's box: opened or closed) */
		return;
	}
	if (wd->expand)
		box -= EXPANDER;
	if (e->button == Button1 && wd->checks && wd->on_check && box >= 0 && box < CHECK + 4) {   /* (its check box: ticked
	                                                                                           or not, and chosen) */
		if (wd->value != i) {
			if (wd->multi && wd->sel)
				memset(wd->sel, 0, (size_t)wd->nitems);
			ui_list_select(wd, i, 1);
			wd->value = wd->anchor = i;
			if (wd->on_change)
				wd->on_change(wd);
		}
		wd->on_check(wd, i);
		ui_damage(wd);
		return;
	}
	if (e->button == Button3) {   /* right-click: on an unselected item, that one alone first */
		if (i >= 0 && !is_sel(wd, i)) {
			if (wd->multi && wd->sel)
				memset(wd->sel, 0, (size_t)wd->nitems);
			ui_list_select(wd, i, 1);
			wd->value = wd->anchor = i;
		} else if (i < 0 && wd->multi && wd->sel)
			memset(wd->sel, 0, (size_t)wd->nitems);
		if (wd->on_change)
			wd->on_change(wd);
		if (wd->on_context) {
			last_context_mods = e->state;
			wd->on_context(wd, i, e->x_root, e->y_root);
		}
		return;
	}
	if (i >= 0 && i == uw->last_item && e->time - uw->last_click < (Time)input_double_click() && !(e->state & (ShiftMask | ControlMask))) {
		uw->last_item = -1;
		if (wd->on_activate)
			wd->on_activate(wd);
		return;   /* (it may have opened a window, or closed this one) */
	}
	uw->last_item = i;
	uw->last_click = e->time;
	if (e->button == Button1 && (i >= 0 ? wd->on_drag != NULL : wd->multi && wd->sel != NULL)) {
		uw->pressed = wd;   /* (it hears the motion and the release: a drag, or a selection rectangle) */
		uw->pressed_inside = 1;
		wd->drag_x = e->x, wd->drag_y = e->y;
		if (i >= 0)
			wd->drag_armed = 1;
		else {   /* empty space: a rectangle starts here (Ctrl: added to what's selected) */
			int ox, oy;
			content_origin(wd, &L, &ox, &oy);
			wd->band = 1;
			wd->band_x0 = wd->band_x1 = e->x - ox;
			wd->band_y0 = wd->band_y1 = e->y - oy;
			free(wd->band_base);
			wd->band_base = (e->state & ControlMask) ? malloc((size_t)wd->nitems + 1) : NULL;
			if (wd->band_base)
				memcpy(wd->band_base, wd->sel, (size_t)wd->nitems);
		}
	}
	/* a plain press on an item already selected among others: it may be the start of dragging them all,
	 * so the others are let go only on the release */
	if (i >= 0 && wd->multi && wd->sel && wd->sel[i] && wd->on_drag && !(e->state & (ShiftMask | ControlMask))) {
		wd->pending_single = i + 1;
		wd->value = wd->anchor = i;
		if (wd->on_change)
			wd->on_change(wd);
		return;
	}
	if (wd->multi && wd->sel) {
		if (e->state & ControlMask) {
			if (i >= 0) {
				wd->sel[i] = !wd->sel[i];
				wd->value = wd->anchor = i;
			}
		} else if ((e->state & ShiftMask) && i >= 0 && wd->anchor >= 0) {
			memset(wd->sel, 0, (size_t)wd->nitems);
			int a = wd->anchor < i ? wd->anchor : i, b = wd->anchor < i ? i : wd->anchor;
			for (int k = a; k <= b; k++)
				wd->sel[k] = 1;
			wd->value = i;
		} else {   /* (a plain click: that one; in empty space: none) */
			memset(wd->sel, 0, (size_t)wd->nitems);
			if (i >= 0) {
				wd->sel[i] = 1;
				wd->value = wd->anchor = i;
			}
		}
	} else if (i >= 0)
		wd->value = i;
	if (wd->on_change)
		wd->on_change(wd);
}

/* the byte of an edit's text nearest to (x, y) */
static int edit_byte_at(const Widget *wd, int x, int y)
{
	if (wd->wrap) {   /* (the line, then the place on it) */
		int start[WRAP_MAX + 1], n = wrap_lines(wd->text, wd->w - 2 * WRAP_PAD - 2, start);
		int l = (y - wd->y - 3) / font_height(font);
		return wrap_byte_at(wd, start, l < 0 ? 0 : l >= n ? n - 1 : l, x);
	}
	int target = x - wd->x - 4 + wd->scroll, best = 0, i = 0, len = (int)strlen(wd->text);
	while (i < len) {
		int nx = next_char(wd->text, i);
		if (target < (edit_x(wd, i) + edit_x(wd, nx)) / 2)
			break;
		best = i = nx;
	}
	return best;
}

static void button_press(UiWindow *uw, XButtonEvent *e)
{
	Widget *wd = widget_at(uw, e->x, e->y);
	if (!wd || wd->disabled)
		return;
	/* the wheel tilted, a touchpad's sideways swipe (buttons 6, 7), or Shift and the wheel: lists that scroll
	   sideways do */
	int sideways = e->button == 6 || e->button == 7 ||
	               ((e->button == Button4 || e->button == Button5) && (e->state & ShiftMask));
	if (sideways && wd->type == UI_LIST) {
		int d = e->button == 6 || e->button == Button4 ? -1 : 1;
		Lay L;
		list_layout(wd, &L);
		if (h_total(wd, &L) > L.iw) {
			wd->hscroll += d * (wd->view == UI_VIEW_LIST ? L.cell_w : 48);
			clamp_scroll(wd, &L);
		}
		return;
	}
	if (sideways && wd->type == UI_CUSTOM && wd->event) {
		wd->event(wd, (XEvent *)e);
		return;
	}
	if (e->button == 6 || e->button == 7)
		return;
	if (e->button == Button4 || e->button == Button5) {   /* the wheel: lists scroll, sliders and combos step */
		int d = e->button == Button4 ? -1 : 1;
		if (wd->type == UI_LIST) {
			Lay L;
			list_layout(wd, &L);
			if (wd->view == UI_VIEW_LIST)
				wd->hscroll += d * L.cell_w;
			else
				wd->scroll += d * (big_view(wd) ? L.cell_h : 3 * L.cell_h);
			clamp_scroll(wd, &L);
		}
		else if (wd->type == UI_COMBO)
			choose_item(wd, wd->value + d);
		else if (wd->type == UI_CUSTOM && wd->event)
			wd->event(wd, (XEvent *)e);
		else if (wd->type == UI_TRACKBAR) {
			int v = wd->value - d * (wd->step > 0 ? wd->step : 1);
			if (v >= wd->min && v <= wd->max && v != wd->value) {
				wd->value = v;
				if (wd->on_change)
					wd->on_change(wd);
			}
		}
		return;
	}
	if (e->button == Button3 && wd->type == UI_LIST) {
		set_focus(uw, wd);
		list_press(uw, wd, e);
		return;
	}
	if (e->button == Button2 && wd->type == UI_LIST && wd->on_middle) {
		Lay L;
		list_layout(wd, &L);
		int in_bars = (L.vbar && e->x >= wd->x + wd->w - 2 - SCROLL_W) || (L.hbar && e->y >= wd->y + wd->h - 2 - SCROLL_W) ||
		              (wd->view == UI_VIEW_DETAILS && wd->ncols && e->y < wd->y + 2 + HEAD_H);
		if (!in_bars)
			wd->on_middle(wd, list_index_at(wd, e->x, e->y));
		return;
	}
	if ((e->button == Button2 || e->button == Button3) && wd->type == UI_CUSTOM && wd->event) {
		if (e->button == Button3 && wd->right_drag) {   /* (it hears this button's motion and release too) */
			set_focus(uw, wd);
			uw->pressed = wd;
			uw->pressed_inside = 1;
		}
		wd->event(wd, (XEvent *)e);
		return;
	}
	if (e->button != Button1)
		return;
	set_focus(uw, wd);
	switch (wd->type) {
	case UI_BUTTON:
	case UI_CHECK:
	case UI_RADIO:
		uw->pressed = wd;
		uw->pressed_inside = 1;
		break;
	case UI_TABS:
		for (int i = 0; i < wd->nitems; i++) {
			int tw, tx = tab_x(wd, i, &tw);
			if (e->x >= tx && e->x < tx + tw && e->y < wd->y + TAB_H && i != wd->value) {
				wd->value = i;
				if (wd->on_change)
					wd->on_change(wd);
			}
		}
		break;
	case UI_TRACKBAR:
		uw->pressed = wd;
		uw->dragging = 1;
		track_to(wd, e->x, e->y);
		break;
	case UI_COMBO:
		drop_open(wd);
		return;
	case UI_MENUBAR: {
		int ix, iw, i = menubar_at(wd, e->x, &ix, &iw);
		if (i >= 0) {
			wd->value = i;
			if (wd->on_change)
				wd->on_change(wd);
		}
		return;
	}
	case UI_EDIT: {   /* the caret to the click (with Shift: the selection to it); held and moved: selecting */
		static Time last;
		static Widget *last_wd;
		int at = edit_byte_at(wd, e->x, e->y);
		if (last_wd == wd && e->time - last < (Time)input_double_click() && !(e->state & ShiftMask) && !wd->password) {
			edit_unselect(wd);   /* (a double click: the word) */
			wd->sel_on = 1;
			wd->sel_at = at;
			while (wd->sel_at > 0 && word_char((unsigned char)wd->text[wd->sel_at - 1]))
				wd->sel_at--;
			wd->caret = at;
			while (wd->text[wd->caret] && word_char((unsigned char)wd->text[wd->caret]))
				wd->caret++;
			last_wd = NULL;
			break;
		}
		last = e->time, last_wd = wd;
		edit_move(wd, at, (e->state & ShiftMask) != 0);
		if (!wd->sel_on)
			wd->sel_on = 1, wd->sel_at = at;   /* (where a drag starts from) */
		uw->pressed = wd;
		uw->pressed_inside = 1;
		break;
	}
	case UI_LIST:
		list_press(uw, wd, e);
		return;
	case UI_CUSTOM:
		if (wd->event) {
			uw->pressed = wd;   /* (it hears the motion and the release too) */
			uw->pressed_inside = 1;
			wd->event(wd, (XEvent *)e);
		}
		break;
	default:
		break;
	}
}

static void pointer_motion(UiWindow *uw, XMotionEvent *e)
{
	Widget *wd = uw->pressed;
	if (!wd) {   /* (nothing held: custom widgets hear where the pointer is, for their hover looks) */
		Widget *h = widget_at(uw, e->x, e->y);
		if (h && h->type != UI_CUSTOM)
			h = NULL;
		if (uw->hover && uw->hover != h && uw->hover->event) {
			XEvent leave = {0};
			leave.type = LeaveNotify;
			uw->hover->event(uw->hover, &leave);
		}
		uw->hover = h;
		if (h && h->event)
			h->event(h, (XEvent *)e);
		return;
	}
	if (wd->type == UI_CUSTOM && wd->event) {
		wd->event(wd, (XEvent *)e);
		return;
	}
	if (wd->type == UI_TRACKBAR && uw->dragging) {
		track_to(wd, e->x, e->y);
		return;
	}
	if (wd->type == UI_EDIT) {   /* (selecting: the caret follows the pointer, the start stays) */
		wd->caret = edit_byte_at(wd, e->x, e->y);
		caret_restart();
		return;
	}
	if (wd->type == UI_LIST && wd->sb_drag) {
		bar_motion(wd, e->x, e->y);
		return;
	}
	if (wd->type == UI_LIST && wd->drag_armed) {   /* items pressed: a few pixels' move makes it a drag */
		if (abs(e->x - wd->drag_x) > 4 || abs(e->y - wd->drag_y) > 4) {
			wd->drag_armed = 0;
			wd->pending_single = 0;
			uw->pressed = NULL;   /* (the owner takes over: it grabs the pointer) */
			if (wd->on_drag)
				wd->on_drag(wd, e->x_root, e->y_root);
		}
		return;
	}
	if (wd->type == UI_LIST && wd->band) {
		band_to(wd, e->x, e->y);
		return;
	}
	if (wd->type == UI_LIST && wd->resizing) {   /* a heading's edge, dragged */
		int w = e->x - wd->resize_x;
		wd->col_w[wd->resizing - 1] = w < 20 ? 20 : w;
		ui_redraw(uw);
		return;
	}
	uw->pressed_inside = e->x >= wd->x && e->y >= wd->y && e->x < wd->x + wd->w && e->y < wd->y + wd->h;
}

static void button_release(UiWindow *uw, XButtonEvent *e)
{
	Widget *wd = uw->pressed;
	if (wd && e->button == Button3 && wd->type == UI_CUSTOM && wd->right_drag && wd->event) {
		uw->pressed = NULL;
		wd->event(wd, (XEvent *)e);
		return;
	}
	if (e->button != Button1 || !wd)
		return;
	int go = uw->pressed_inside && wd->type != UI_TRACKBAR && wd->type != UI_LIST && wd->type != UI_CUSTOM &&
	         wd->type != UI_EDIT;
	uw->pressed = NULL;
	uw->dragging = 0;
	wd->resizing = 0;
	if (wd->type == UI_LIST) {
		if (wd->sb_drag)
			bar_release(wd);
		wd->drag_armed = 0;
		if (wd->band) {
			wd->band = 0;
			free(wd->band_base);
			wd->band_base = NULL;
		}
		if (wd->pending_single) {   /* (pressed on a selected item, and not dragged: that one alone now) */
			int i = wd->pending_single - 1;
			wd->pending_single = 0;
			if (wd->sel && i < wd->nitems) {
				memset(wd->sel, 0, (size_t)wd->nitems);
				wd->sel[i] = 1;
				if (wd->on_change)
					wd->on_change(wd);
			}
		}
	}
	if (wd->type == UI_CUSTOM && wd->event)
		wd->event(wd, (XEvent *)e);
	if (go)
		click(wd);   /* (may close the window: the caller checks) */
}

static UiWindow *window_of(Window w)
{
	for (UiWindow *uw = windows; uw; uw = uw->next)
		if (uw->xwin == w)
			return uw;
	return NULL;
}

static int (*event_hook)(XEvent *e);

void ui_event_hook(int (*fn)(XEvent *e))
{
	event_hook = fn;
}

/* a key's characters (UTF-8), without the input method: for finding items by their first letters */
static int lookup_chars(XKeyEvent *e, char *out)
{
	char latin[8];
	int ln = XLookupString(e, latin, sizeof latin, NULL, NULL), n = 0;
	for (int i = 0; i < ln && n < 12; i++)
		utf8_put(out, &n, (unsigned char)latin[i]);
	return n;
}

void ui_run(void)
{
	while (windows && !quitting) {
		/* timers due: run them; then wait for an event or the next timer */
		long now = now_ms(), next = -1;
		for (int i = 0; i < ntimers; i++)
			if (timers[i].at <= now) {
				void (*fn)(void *) = timers[i].fn;
				void *arg = timers[i].arg;
				timers[i--] = timers[--ntimers];
				fn(arg);
				now = now_ms();
			}
		if (!windows || quitting)
			break;
		for (int i = 0; i < ntimers; i++)
			if (next < 0 || timers[i].at - now < next)
				next = timers[i].at - now;
		XFlush(dpy);
		if (!XPending(dpy)) {   /* (wait: X, the watched descriptors, or the next timer) */
			struct pollfd pfd[1 + MAX_WATCH];
			int nw = nwatch;
			pfd[0] = (struct pollfd){ConnectionNumber(dpy), POLLIN, 0};
			for (int i = 0; i < nw; i++)
				pfd[1 + i] = (struct pollfd){watches[i].fd, POLLIN, 0};
			if (poll(pfd, (nfds_t)(1 + nw), next < 0 ? -1 : (int)next) <= 0)
				continue;
			for (int i = 0; i < nw && i < nwatch; i++)
				if (pfd[1 + i].revents & (POLLIN | POLLHUP) && watches[i].fd == pfd[1 + i].fd)
					watches[i].cb(watches[i].arg);
			if (!XPending(dpy))
				continue;
		}
		XEvent e;
		XNextEvent(dpy, &e);
		if (pmenu.m[0].win) {   /* a popup menu holds the pointer and the keys */
			int consumed = fx_event(&e);
			pmenu_fx_flush(NULL);
			if (consumed)
				continue;
			if (e.type == Expose && (e.xexpose.window == pmenu.m[0].win || e.xexpose.window == pmenu.m[1].win)) {
				pmenu_draw(e.xexpose.window);
				continue;
			}
			if (e.type == ButtonPress || e.type == ButtonRelease || e.type == MotionNotify || e.type == KeyPress) {
				pmenu_event(&e);
				continue;
			}
		}
		if (XFilterEvent(&e, None))
			continue;
		if (clip_event(&e))   /* (the clipboard: the text boxes' copies asked for, their pastes arriving) */
			continue;
		if (event_hook && event_hook(&e))
			continue;
		if (drop.win) {   /* the drop-down holds the pointer */
			if (e.type == Expose && e.xexpose.window == drop.win) {
				drop_draw();
				continue;
			}
			if (e.type == ButtonPress || e.type == ButtonRelease || e.type == MotionNotify) {
				drop_event(&e);
				continue;
			}
			if (e.type == KeyPress) {
				KeySym sym = XLookupKeysym(&e.xkey, 0);
				Widget *wd = drop.owner;
				if (sym == XK_Escape)
					drop_close();
				else if (sym == XK_Return || sym == XK_KP_Enter) {
					int h = drop.hover;
					drop_close();
					choose_item(wd, h);
					ui_redraw(wd->win);
				} else if (((sym == XK_Up || sym == XK_Down) && wd->nitems) ||
				           (sym != XK_Up && sym != XK_Down && (drop.typed = lookup_chars(&e.xkey, drop.chars)) > 0)) {
					if (sym == XK_Up || sym == XK_Down)
						drop.hover += sym == XK_Up ? -1 : 1;
					else {
						int i = type_ahead(wd, drop.chars, drop.typed, e.xkey.time, drop.hover);
						if (i < 0)
							continue;
						drop.hover = i;
					}
					if (drop.hover < 0)
						drop.hover = 0;
					if (drop.hover >= wd->nitems)
						drop.hover = wd->nitems - 1;
					if (drop.hover * ROW_H < drop.scroll)
						drop.scroll = drop.hover * ROW_H;
					if ((drop.hover + 1) * ROW_H > drop.scroll + drop.rows * ROW_H)
						drop.scroll = (drop.hover + 1 - drop.rows) * ROW_H;
					drop_draw();
				}
				continue;
			}
		}
		UiWindow *uw = window_of(e.xany.window);
		if (!uw)
			continue;
		switch (e.type) {
		case Expose:
			if (!e.xexpose.count)
				XCopyArea(dpy, uw->buf.pm, uw->xwin, draw_gc(), 0, 0, (unsigned)uw->w, (unsigned)uw->h, 0, 0);
			if (!e.xexpose.count && ui_checking)
				check_window(uw);
			break;
		case ConfigureNotify:
			if (e.xconfigure.width != uw->w || e.xconfigure.height != uw->h) {
				uw->w = e.xconfigure.width;
				uw->h = e.xconfigure.height;
				if (uw->on_resize)
					uw->on_resize(uw);
				ui_redraw(uw);
			}
			break;
		case FocusIn:
			if (uw->ic)
				XSetICFocus(uw->ic);
			last_focused = uw;
			break;
		case FocusOut:
			if (uw->ic)
				XUnsetICFocus(uw->ic);
			break;
		case KeyPress:
			key_event(uw, &e.xkey);
			if (window_alive(uw))   /* (only what the event changed is redrawn) */
				refresh(uw);
			break;
		case ButtonPress:
			button_press(uw, &e.xbutton);
			if (window_alive(uw))
				refresh(uw);
			break;
		case MotionNotify:
			while (XCheckTypedWindowEvent(dpy, uw->xwin, MotionNotify, &e))
				;
			pointer_motion(uw, &e.xmotion);
			if (window_alive(uw))
				refresh(uw);
			break;
		case ButtonRelease:
			button_release(uw, &e.xbutton);
			if (window_alive(uw))
				refresh(uw);
			break;
		case ClientMessage:
			if (e.xclient.message_type == a_protocols && (Atom)e.xclient.data.l[0] == a_ping) {
				Window r = DefaultRootWindow(dpy);   /* (the answer: the same message, to the root) */
				e.xclient.window = r;
				XSendEvent(dpy, r, False, SubstructureNotifyMask | SubstructureRedirectMask, &e);
			} else if (e.xclient.message_type == a_protocols && (Atom)e.xclient.data.l[0] == a_delete) {
				if (uw->on_close)
					uw->on_close(uw);
				else
					ui_close(uw);
			}
			break;
		}
	}
}

/* ---------- property sheets ---------- */

static void sheet_ok(Widget *wd)
{
	UiSheet *s = wd->win->sheet;
	if (s->on_apply)
		s->on_apply(s->win);
	ui_close(s->win);
}

static void sheet_cancel(Widget *wd)
{
	ui_close(wd->win);
}

static void sheet_apply(Widget *wd)
{
	UiSheet *s = wd->win->sheet;
	if (s->on_apply)
		s->on_apply(s->win);
	s->apply->disabled = 1;
	if (s->win->focus == s->apply)
		s->win->focus = s->ok;
}

static void sheet_close(UiWindow *uw)
{
	ui_close(uw);   /* (the close button is Cancel) */
}

UiSheet *ui_sheet(const char *title, const char *const *tabs, int ntabs, int w, int h, void (*on_apply)(UiWindow *uw))
{
	UiSheet *s = calloc(1, sizeof *s);
	if (!s)
		return NULL;
	s->win = ui_window(title, w, h, 1);
	if (!s->win) {
		free(s);
		return NULL;
	}
	s->win->sheet = s;
	s->win->on_close = sheet_close;
	s->on_apply = on_apply;
	s->tabs = ui_add(s->win, UI_TABS, 6, 6, w - 12, h - 6 - 41, "");
	ui_set_items(s->tabs, tabs, ntabs);
	int by = h - 32;
	s->apply = ui_add(s->win, UI_BUTTON, w - 7 - 75, by, 75, 23, _("Apply"));
	s->cancel = ui_add(s->win, UI_BUTTON, w - 7 - 75 * 2 - 6, by, 75, 23, _("Cancel"));
	s->ok = ui_add(s->win, UI_BUTTON, w - 7 - 75 * 3 - 12, by, 75, 23, _("OK"));
	s->ok->is_default = 1;
	s->cancel->is_cancel = 1;
	s->apply->disabled = 1;
	s->ok->on_change = sheet_ok;
	s->cancel->on_change = sheet_cancel;
	s->apply->on_change = sheet_apply;
	return s;
}

void ui_sheet_page_rect(const UiSheet *s, int *x, int *y, int *w, int *h)
{
	*x = s->tabs->x + 9;
	*y = s->tabs->y + TAB_H + 9;
	*w = s->tabs->w - 18;
	*h = s->tabs->h - TAB_H - 18;
}

void ui_sheet_changed(UiSheet *s)
{
	if (s->apply->disabled) {
		s->apply->disabled = 0;
		ui_redraw(s->win);
	}
}

UiSheet *ui_sheet_of(UiWindow *uw)
{
	return uw->sheet;
}

/* ---------- small things ---------- */

static void message_ok(Widget *wd)
{
	ui_close(wd->win);
}

/* a message box or a question belongs to the window that was being used: the window manager puts it over
   that one (centred), as Windows did, and not where new windows go */
static void over_last_focused(UiWindow *uw)
{
	if (last_focused && last_focused != uw && window_alive(last_focused))
		XSetTransientForHint(dpy, uw->xwin, last_focused->xwin);
}

static void msg_copy_clipboard(const char *title, const char *text, const char *b1, const char *b2)
{
	const char *sep = "---------------------------";
	size_t need = strlen(sep) * 4 + (title ? strlen(title) : 0) + (text ? strlen(text) : 0) +
	              (b1 ? strlen(b1) : 0) + (b2 ? strlen(b2) : 0) + 32;
	char *buf = malloc(need);
	if (!buf)
		return;
	if (b2)
		snprintf(buf, need, "%s\n%s\n%s\n%s\n%s\n%s   %s   \n%s\n", sep, title ? title : "", sep, text ? text : "",
		         sep, b1 ? b1 : "", b2, sep);
	else
		snprintf(buf, need, "%s\n%s\n%s\n%s\n%s\n%s   \n%s\n", sep, title ? title : "", sep, text ? text : "", sep,
		         b1 ? b1 : "", sep);
	ui_clip_copy_text(buf);
	free(buf);
}

struct MsgCopy { char *title, *text, *b1, *b2; };

static void msg_copy_free(struct MsgCopy *m)
{
	if (!m)
		return;
	free(m->title);
	free(m->text);
	free(m->b1);
	free(m->b2);
}

static int msg_key(UiWindow *uw, KeySym sym, unsigned state)
{
	struct MsgCopy *m = uw->data;
	if (m && (state & ControlMask) && (sym == XK_c || sym == XK_C)) {
		msg_copy_clipboard(m->title, m->text, m->b1, m->b2);
		return 1;
	}
	return 0;
}

static void msg_destroy(UiWindow *uw)
{
	struct MsgCopy *m = uw->data;
	msg_copy_free(m);
	free(m);
	uw->data = NULL;
}

void ui_message(const char *title, const char *text)
{
	sound_event("asterisk");   /* (its icon is the information one: Windows' Asterisk) */
	int tw = 0, lines = 0;
	for (const char *l = text; l; lines++) {   /* (every line, the blank ones too) */
		const char *nl = strchr(l, '\n');
		int w = font_width(font, l, nl ? (int)(nl - l) : -1);
		if (w > tw)
			tw = w;
		l = nl ? nl + 1 : NULL;
	}
	int w = tw + 80 < 220 ? 220 : tw + 80, h = 60 + lines * (font_height(font) + 1) + 20;
	UiWindow *uw = ui_window(title, w, h, 1);
	if (!uw)
		return;
	over_last_focused(uw);
	struct MsgCopy *mc = calloc(1, sizeof *mc);
	if (mc) {
		mc->title = strdup(title ? title : "");
		mc->text = strdup(text ? text : "");
		mc->b1 = strdup(_("OK"));
		uw->data = mc;
		uw->on_key = msg_key;
		uw->on_destroy = msg_destroy;
	}
	Widget *ic = ui_add(uw, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-information");
	ui_add(uw, UI_LABEL, 58, 18, w - 70, lines * (font_height(font) + 1), text);
	Widget *ok = ui_add(uw, UI_BUTTON, (w - 75) / 2, h - 35, 75, 23, _("OK"));
	ok->is_default = ok->is_cancel = 1;
	ok->on_change = message_ok;
	uw->focus = ok;
	ui_show(uw);
}

struct Confirm { struct MsgCopy copy; void (*cb)(int yes, void *arg); void *arg; };

static void confirm_answer(UiWindow *uw, int yes)
{
	struct Confirm *c = uw->data;
	void (*cb)(int, void *) = c->cb;
	void *arg = c->arg;
	ui_close(uw);   /* (frees c: copied out first) */
	if (cb)
		cb(yes, arg);
}

static void confirm_yes(Widget *wd) { confirm_answer(wd->win, 1); }
static void confirm_no(Widget *wd) { confirm_answer(wd->win, 0); }
static void confirm_closed(UiWindow *uw) { confirm_answer(uw, 0); }

static void confirm_destroy(UiWindow *uw)
{
	struct Confirm *c = uw->data;
	if (c)
		msg_copy_free(&c->copy);
	free(c);
	uw->data = NULL;
}

void ui_confirm(const char *title, const char *text, const char *icon, const char *yes, const char *no,
                void (*cb)(int yes, void *arg), void *arg)
{
	struct Confirm *c = calloc(1, sizeof *c);
	if (!c)
		return;
	c->cb = cb;
	c->arg = arg;
	if (icon)   /* (its sound, as Windows' message boxes had: Question, Exclamation...) */
		sound_event(!strcmp(icon, "dialog-question") ? "question" : !strcmp(icon, "dialog-warning") ? "exclamation"
		            : !strcmp(icon, "dialog-error") ? "critical" : "asterisk");
	/* sized to the text: up to 360 wide, as many lines as it wraps to */
	int tw = font_width(font, text, -1), lw = tw < 300 ? tw : 300, lines = 1 + tw / 300;
	for (const char *p = text; *p; p++)
		lines += *p == '\n';
	int w = lw + 90 < 260 ? 260 : lw + 90, h = 70 + lines * (font_height(font) + 1) + 10;
	UiWindow *uw = ui_window(title, w, h, 1);
	if (!uw) {
		free(c);
		return;
	}
	over_last_focused(uw);
	const char *yl = yes ? yes : _("Yes"), *nl = no ? no : _("No");
	c->copy.title = strdup(title ? title : "");
	c->copy.text = strdup(text ? text : "");
	c->copy.b1 = strdup(yl);
	c->copy.b2 = strdup(nl);
	uw->data = c;
	uw->on_key = msg_key;
	uw->on_close = confirm_closed;
	uw->on_destroy = confirm_destroy;
	Widget *ic = ui_add(uw, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "%s", icon ? icon : "dialog-question");
	ui_add(uw, UI_LABEL, 58, 18, w - 70, lines * (font_height(font) + 1), text);
	int bw = 75;   /* (both as wide as the longer caption needs, 75 at least) */
	for (int i = 0; i < 2; i++) {
		int need = font_width(font, i ? nl : yl, -1) + 18;
		bw = need > bw ? need : bw;
	}
	Widget *y = ui_add(uw, UI_BUTTON, w / 2 - 5 - bw, h - 35, bw, 23, yl);
	Widget *n = ui_add(uw, UI_BUTTON, w / 2 + 5, h - 35, bw, 23, nl);
	y->is_default = 1;
	n->is_cancel = 1;
	y->on_change = confirm_yes;
	n->on_change = confirm_no;
	uw->focus = y;
	ui_show(uw);
}

/* draws the picture on a key colour, reads it back, and makes the key transparent: a _NET_WM_ICON */
void ui_window_icon(UiWindow *uw, void (*draw)(Drawable d, int x, int y, int arg), int arg)
{
	Display *dp = draw_display();
	const RGB key = {255, 0, 255};
	Pixmap pm = XCreatePixmap(dp, DefaultRootWindow(dp), 32, 32, (unsigned)DefaultDepth(dp, DefaultScreen(dp)));
	fill(pm, 0, 0, 32, 32, key);
	draw(pm, 0, 0, arg);
	XImage *img = XGetImage(dp, pm, 0, 0, 32, 32, AllPlanes, ZPixmap);
	XFreePixmap(dp, pm);
	if (!img)
		return;
	long *data = malloc((2 + 32 * 32) * sizeof *data);
	if (data) {
		data[0] = data[1] = 32;
		unsigned long kp = pixel(key);
		Visual *v = DefaultVisual(dp, DefaultScreen(dp));
		/* the visual's masks to 8-bit channels (TrueColor: a run of bits each) */
		int rs = __builtin_ctzl(v->red_mask), gs = __builtin_ctzl(v->green_mask), bs = __builtin_ctzl(v->blue_mask);
		int rb = __builtin_popcountl(v->red_mask), gb = __builtin_popcountl(v->green_mask),
		    bb = __builtin_popcountl(v->blue_mask);
		for (int yy = 0; yy < 32; yy++)
			for (int xx = 0; xx < 32; xx++) {
				unsigned long p = XGetPixel(img, xx, yy);
				unsigned long r8 = ((p & v->red_mask) >> rs) * 255 / ((1UL << rb) - 1);
				unsigned long g8 = ((p & v->green_mask) >> gs) * 255 / ((1UL << gb) - 1);
				unsigned long b8 = ((p & v->blue_mask) >> bs) * 255 / ((1UL << bb) - 1);
				data[2 + yy * 32 + xx] = p == kp ? 0 : (long)(0xff000000UL | r8 << 16 | g8 << 8 | b8);
			}
		XChangeProperty(dp, uw->xwin, XInternAtom(dp, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
		                (unsigned char *)data, 2 + 32 * 32);
		free(data);
	}
	XDestroyImage(img);
}

void ui_window_icon_named(UiWindow *uw, const char *name)
{
	long data[2 + 2 * 2 + 16 * 16 + 32 * 32];   /* (16 and 32: the taskbar's and Alt+Tab's) */
	uint32_t px[32 * 32];
	int k = 0;
	for (int size = 16; size <= 32; size += 16) {
		if (!icons_pixels(name, size, px))
			continue;
		data[k++] = size, data[k++] = size;
		for (int i = 0; i < size * size; i++)
			data[k++] = (long)px[i];
	}
	if (k)
		XChangeProperty(dpy, uw->xwin, XInternAtom(dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
		                (unsigned char *)data, k);
}

void ui_deskpad_command(const char *cmd)
{
	XChangeProperty(dpy, RootWindow(dpy, scr), a_command, a_utf8, 8, PropModeReplace, (const unsigned char *)cmd,
	                (int)strlen(cmd));
	XFlush(dpy);
}

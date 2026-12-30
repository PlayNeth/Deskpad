/* The toolkit's core: the display and the fonts, timers, windows and the widgets put in them, descriptors watched,
 * and the loop that hands every event out (ui.h says what each call is for). */
#include "monitors.h"
#include "ui_internal.h"
#include "clip.h"
#include "fontpref.h"
#include "i18n.h"
#include "input.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <locale.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

Display *ui_dpy;
int ui_scr;
BFont *ui_plain, *ui_bold, *ui_menu_plain, *ui_menu_bold, *ui_icon_plain;   /* (Appearance > Advanced's fonts) */
static XIM im, im_plain;   /* (im_plain: Xlib's own, for passwords, when im is an input method's server) */
UiWindow *ui_windows;
UiWindow *ui_last_focused;   /* (the window last given the focus: message boxes go over it) */
static int quitting;
static Atom a_protocols, a_delete, a_ping, a_net_name, a_utf8, a_type, a_type_dialog, a_command, a_pid, a_icons, a_drawn;
static char wm_class[64] = "deskpad-control";

void ui_set_class(const char *name)
{
	snprintf(wm_class, sizeof wm_class, "%s", name);
}

const char *ui_class(void)
{
	return wm_class;
}

/* timers: one-shot, by due time */
static struct Timer { long at; void (*fn)(void *); void *arg; } *timers;
static int ntimers, timers_room;

void ui_timer(int ms, void (*fn)(void *arg), void *arg)
{
	if (ntimers == timers_room) {
		struct Timer *t = realloc(timers, (size_t)(timers_room + 32) * sizeof *t);
		if (!t)
			return;
		timers = t, timers_room += 32;
	}
	timers[ntimers++] = (struct Timer){now_ms() + ms, fn, arg};
}

void ui_timer_cancel(void (*fn)(void *arg), void *arg)
{
	for (int i = 0; i < ntimers; i++)
		if (timers[i].fn == fn && timers[i].arg == arg) {
			timers[i--] = timers[--ntimers];
		}
}

int ui_window_alive(UiWindow *uw)
{
	for (UiWindow *w = ui_windows; w; w = w->next)
		if (w == uw)
			return 1;
	return 0;
}

Display *ui_display(void) { return ui_dpy; }

void ui_screen_size(int *w, int *h)
{
	Window r;
	int x, y;
	unsigned rw, rh, bw, depth;
	if (!XGetGeometry(ui_dpy, RootWindow(ui_dpy, ui_scr), &r, &x, &y, &rw, &rh, &bw, &depth)) {
		rw = (unsigned)DisplayWidth(ui_dpy, ui_scr);
		rh = (unsigned)DisplayHeight(ui_dpy, ui_scr);
	}
	/* (in logical pixels, rounded up: a window that big covers all of the screen) */
	*w = (int)(((long)rw * 100 + draw_pct - 1) / draw_pct);
	*h = (int)(((long)rh * 100 + draw_pct - 1) / draw_pct);
}

void ui_monitor_size(int *w, int *h)
{
	MonRect m = mon_pointer(ui_dpy);
	*w = (int)(((long)m.w * 100 + draw_pct - 1) / draw_pct);   /* (rounded up, as above) */
	*h = (int)(((long)m.h * 100 + draw_pct - 1) / draw_pct);
}
BFont *ui_font(int b) { return b ? ui_bold : ui_plain; }
BFont *ui_icon_font(void) { return ui_icon_plain; }

int ui_text_w(const char *text, int b)
{
	return font_width(b ? ui_bold : ui_plain, text, -1);
}

int ui_fit_w(const char *text, int more, int least)
{
	int w = ui_text_w(text, 0) + more;
	return w < least ? least : w;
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

int ui_checking;   /* (DESKPAD_UI_CHECK: see check_widget) */
int ui_rtl;

int ui_right_to_left(void)
{
	return ui_rtl;
}

/* the language's writing right to left (its menus' and dialogs' language, as gettext picks it) */
int ui_language_rtl(void)
{
	const char *e = getenv("DESKPAD_RTL");
	if (e && *e)
		return atoi(e) != 0;
	static const char *const rtl[] = {"ar", "he", "iw", "fa", "ur", "ps", "yi", "ckb", "ug", "sd", "dv"};
	for (size_t i = 0; i < sizeof rtl / sizeof *rtl; i++)
		if (i18n_language_is(rtl[i]))
			return 1;
	return 0;
}

/* ---------- the input method ---------- */

/* a window's context with it, and the events it needs besides ours */
static void ic_open(UiWindow *uw)
{
	if (im)
		uw->ic = im_context(im, uw->xwin);
	uw->key_ic = uw->ic;
	uw->spot[0] = uw->spot[1] = -1;
	if (uw->ic) {
		long mask = 0;
		XGetICValues(uw->ic, XNFilterEvents, &mask, NULL);
		XSelectInput(ui_dpy, uw->xwin, ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
		                                PointerMotionMask | LeaveWindowMask | StructureNotifyMask | FocusChangeMask | mask);
	}
}

static void im_again(void *arg);

/* its server went away (fcitx or ibus restarted, or crashed): Xlib has let go of it and of every context made with
   it, so nothing here may use them any more. Xlib's own takes its place until it's back */
static void im_lost(XIM x, XPointer client, XPointer call)
{
	(void)x, (void)client, (void)call;
	im = NULL;
	for (UiWindow *uw = ui_windows; uw; uw = uw->next) {
		if (uw->key_ic == uw->ic)
			uw->key_ic = NULL;
		uw->ic = NULL;
	}
	ui_timer_cancel(im_again, NULL);
	ui_timer(1, im_again, NULL);   /* (not from inside Xlib's callback) */
}

static void im_open(void)
{
	if (XSupportsLocale())
		XSetLocaleModifiers("");
	im = XOpenIM(ui_dpy, NULL, NULL, NULL);
	XIMCallback gone = {NULL, im_lost};
	if (im)
		XSetIMValues(im, XNDestroyCallback, &gone, NULL);
}

static int im_waiting;

static void im_came(Display *d, XPointer client, XPointer call)
{
	(void)d, (void)client, (void)call;
	ui_timer_cancel(im_again, NULL);
	ui_timer(1, im_again, NULL);
}

/* the server the user asked for isn't running (yet): Xlib tells when it is */
static void im_await(void)
{
	const char *mods = getenv("XMODIFIERS"), *name = mods ? strstr(mods, "@im=") : NULL;
	char atom[80];
	if (!name || !name[4] || !strncmp(name + 4, "none", 4) || im_waiting)
		return;
	snprintf(atom, sizeof atom, "@server=%.*s", (int)strcspn(name + 4, "@"), name + 4);
	if (im && XGetSelectionOwner(ui_dpy, XInternAtom(ui_dpy, atom, False)) != None)
		return;
	if (XSupportsLocale())
		XSetLocaleModifiers("");
	im_waiting = XRegisterIMInstantiateCallback(ui_dpy, NULL, NULL, NULL, im_came, NULL);
}

static void im_again(void *arg)
{
	(void)arg;
	if (im_waiting) {
		XUnregisterIMInstantiateCallback(ui_dpy, NULL, NULL, NULL, im_came, NULL);
		im_waiting = 0;
	}
	for (UiWindow *uw = ui_windows; uw; uw = uw->next) {
		if (uw->key_ic == uw->ic)
			uw->key_ic = NULL;
		if (uw->ic)
			XDestroyIC(uw->ic);
		uw->ic = NULL;
	}
	if (im)   /* (Xlib's own, which stood in for it) */
		XCloseIM(im);
	im_open();
	for (UiWindow *uw = ui_windows; uw; uw = uw->next)
		ic_open(uw);
	if (ui_last_focused && ui_last_focused->key_ic)
		XSetICFocus(ui_last_focused->key_ic);
	im_await();
}

int ui_init(void)
{
	i18n_init();
	ui_rtl = ui_language_rtl();
	ui_checking = getenv("DESKPAD_UI_CHECK") != NULL;
	ui_keys_init();
	if (!(ui_dpy = XOpenDisplay(NULL)))
		return -1;
	XSetErrorHandler(x_error);
	ui_scr = DefaultScreen(ui_dpy);
	draw_init(ui_dpy, ui_scr);
	/* (Accessibility Options' text size: before the fonts are opened; a program that covers the whole screen in its
	   own pixels, the lock screen, says DESKPAD_UNSCALED) */
	draw_set_scale(getenv("DESKPAD_UNSCALED") ? 100 : draw_scale_setting());
	/* the fonts, as Appearance > Advanced sets them (DESKPAD_FONT: the windows' text, for trying one out) */
	const char *ui = getenv("DESKPAD_FONT");
	char pat[512];
	FontPref fp;
	fontpref_get(FP_WINDOW, &fp);
	fontpref_pattern(&fp, 0, pat, sizeof pat);
	ui_plain = font_open(ui_dpy, ui && *ui ? ui : pat);
	fontpref_pattern(&fp, 1, pat, sizeof pat);
	ui_bold = font_open(ui_dpy, pat);
	fontpref_get(FP_MENU, &fp);
	fontpref_pattern(&fp, 0, pat, sizeof pat);
	ui_menu_plain = font_open(ui_dpy, pat);
	fontpref_pattern(&fp, 1, pat, sizeof pat);
	ui_menu_bold = font_open(ui_dpy, pat);
	fontpref_get(FP_ICON, &fp);
	fontpref_pattern(&fp, 0, pat, sizeof pat);
	ui_icon_plain = font_open(ui_dpy, pat);
	if (!ui_plain || !ui_bold)
		return -1;
	if (!ui_menu_plain || !ui_menu_bold)   /* (not to be had: the windows' own) */
		ui_menu_plain = ui_plain, ui_menu_bold = ui_bold;
	if (!ui_icon_plain)
		ui_icon_plain = ui_plain;
	/* the input method: dead keys and compose (´ + a = á) in text fields */
	im_open();
	/* passwords never go to an input method's server (ibus, fcitx: they may keep what's typed, to predict it);
	   Xlib's own still composes their dead keys */
	const char *mods = getenv("XMODIFIERS");
	if (im && mods && strstr(mods, "@im=") && !strstr(mods, "@im=none") && XSetLocaleModifiers("@im=none")) {
		im_plain = XOpenIM(ui_dpy, NULL, NULL, NULL);
		XSetLocaleModifiers("");   /* (the user's again, for a program that opens the input method for a window of its own) */
	}
	im_await();
	a_protocols = XInternAtom(ui_dpy, "WM_PROTOCOLS", False);
	a_delete = XInternAtom(ui_dpy, "WM_DELETE_WINDOW", False);
	a_ping = XInternAtom(ui_dpy, "_NET_WM_PING", False);
	a_net_name = XInternAtom(ui_dpy, "_NET_WM_NAME", False);
	a_utf8 = XInternAtom(ui_dpy, "UTF8_STRING", False);
	a_type = XInternAtom(ui_dpy, "_NET_WM_WINDOW_TYPE", False);
	a_type_dialog = XInternAtom(ui_dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	a_command = XInternAtom(ui_dpy, "_DESKPAD_COMMAND", False);
	a_icons = XInternAtom(ui_dpy, "_DESKPAD_ICONS", False);
	a_drawn = XInternAtom(ui_dpy, "_DESKPAD_DRAWN", False);
	a_pid = XInternAtom(ui_dpy, "_NET_WM_PID", False);
	return 0;
}

static void ground_set(UiWindow *uw, long to)
{
	if (to < 0)
		XSetWindowBackgroundPixmap(ui_dpy, uw->xwin, None);
	else
		XSetWindowBackground(ui_dpy, uw->xwin, (unsigned long)to);
}

void ui_window_ground(UiWindow *uw, long pixel)
{
	uw->ground = pixel;
	ground_set(uw, pixel);
}

void ui_uncovering(int on)   /* (the server does all of it in the order it's asked, so it needn't be waited for) */
{
	for (UiWindow *uw = ui_windows; uw; uw = uw->next)
		if (uw->ground >= 0)
			ground_set(uw, on ? -1 : uw->ground);
}

/* ---------- windows and widgets ---------- */

void ui_set_title(UiWindow *uw, const char *title)
{
	if (uw->title && !strcmp(uw->title, title))
		return;
	free(uw->title);
	uw->title = strdup(title);
	XStoreName(ui_dpy, uw->xwin, title);
	XChangeProperty(ui_dpy, uw->xwin, a_net_name, a_utf8, 8, PropModeReplace, (const unsigned char *)title,
	                (int)strlen(title));
}

UiWindow *ui_window(const char *title, int w, int h, int dialog)
{
	UiWindow *uw = calloc(1, sizeof *uw);
	if (!uw)
		return NULL;
	uw->w = w;
	uw->h = h;
	uw->dialog = dialog;
	uw->last_item = -1;
	uw->cues = ui_keys_by_key && ui_keys_alt;   /* (opened by Alt and a letter: its access keys shown while Alt's held) */
	uw->buf.mirror = ui_rtl;   /* (right to left: drawn as usual, flipped to the screen) */
	Window root = RootWindow(ui_dpy, ui_scr);
	/* (what's in the window stays where it is while it's resized, and only what's new of it is filled: without
	   that the server wipes all of it at each step, and it blinks until it's drawn again) */
	uw->ground = (long)pixel(C_FACE);
	XSetWindowAttributes wa = {.background_pixel = (unsigned long)uw->ground, .bit_gravity = ui_rtl ? NorthEastGravity : NorthWestGravity};
	uw->xwin = XCreateWindow(ui_dpy, root, 0, 0, (unsigned)dpx(w), (unsigned)dpx(h), 0, CopyFromParent, InputOutput, CopyFromParent,
	                         CWBackPixel | CWBitGravity, &wa);
	XSelectInput(ui_dpy, uw->xwin, ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
	                                PointerMotionMask | LeaveWindowMask | StructureNotifyMask | FocusChangeMask);
	ui_set_title(uw, title);
	XClassHint ch = {wm_class, "Deskpad"};
	XSetClassHint(ui_dpy, uw->xwin, &ch);
	Atom protos[2] = {a_delete, a_ping};   /* (the ping: answered while it's working, so a hung one can be told) */
	XSetWMProtocols(ui_dpy, uw->xwin, protos, 2);
	/* whose it is: Task Manager's Go To Process and End Task, and a window that stops answering (EWMH: the pid
	   with the machine's name) */
	char host[256];
	if (gethostname(host, sizeof host) == 0) {
		host[sizeof host - 1] = 0;
		char *hp = host;
		XTextProperty tp;
		if (XStringListToTextProperty(&hp, 1, &tp)) {
			XSetWMClientMachine(ui_dpy, uw->xwin, &tp);
			XFree(tp.value);
		}
		long pid = (long)getpid();
		XChangeProperty(ui_dpy, uw->xwin, a_pid, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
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
		ui_set_size_hints(uw, hints);
		XFree(hints);
	}
	if (dialog)
		XChangeProperty(ui_dpy, uw->xwin, a_type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&a_type_dialog, 1);
	ic_open(uw);
	uw->next = ui_windows;
	ui_windows = uw;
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

void ui_list_refill(Widget *list, const char *const *items, int n)
{
	int down = list->scroll, across = list->hscroll;
	ui_set_items(list, items, n);
	list->scroll = down, list->hscroll = across;   /* (no further than there is: seen to as it's drawn) */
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

Widget *ui_on_page(Widget *wd, Widget *tabs, int page)
{
	wd->tabs = tabs;
	wd->page = page;
	return wd;
}

void ui_place(Widget *wd, int x, int y, int w, int h)
{
	wd->x = x, wd->y = y, wd->w = w, wd->h = h;
}

Widget *ui_groove(UiWindow *uw, int x, int y, int w)
{
	Widget *wd = ui_add(uw, UI_CUSTOM, x, y, w, 2, "");
	wd->draw = ui_draw_etched;
	return wd;
}

void ui_close_clicked(Widget *wd)
{
	ui_close(wd->win);
}

int ui_visible(const Widget *wd)
{
	if (wd->hidden)
		return 0;
	if (wd->tabs)
		return wd->tabs->value == wd->page && ui_visible(wd->tabs);
	return 1;
}

int ui_focusable(const Widget *wd)
{
	if (!ui_visible(wd) || wd->disabled)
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
	XFetchName(ui_dpy, uw->xwin, &title);
	fprintf(stderr, "deskpad: [%s] %s (%d, needs %d): %.120s\n", title ? title : "?", what, have, need, wd->text);
	if (title)
		XFree(title);
}

static void check_widget(UiWindow *uw, Widget *wd)
{
	int tw = font_width(ui_plain, wd->text, -1);
	switch (wd->type) {
	case UI_BUTTON:
		if (*wd->text && tw > wd->w - 8)
			check_say(uw, wd, "button too narrow", wd->w, tw + 8);
		break;
	case UI_CHECK:
	case UI_RADIO: {
		int lh = font_height(ui_plain) + 1, n = ui_check_lines(wd);
		if (n > 1 && n * lh - 1 > wd->h + 2)
			check_say(uw, wd, "check box runs past its height", wd->h, n * lh - 1);
		else if (n == 1 && tw + 19 > wd->w)
			check_say(uw, wd, "check box too narrow", wd->w, tw + 19);
		break;
	}
	case UI_LABEL: {
		int lh = font_height(wd->value ? ui_bold : ui_plain) + 1, need = wd->wrap_n * lh - 1;
		if (!wd->clip && wd->wrap_n > 1 && need > wd->h + 2)
			check_say(uw, wd, "label runs past its height", wd->h, need);
		else if (!wd->clip && wd->wrap_n > 1 && wd->h < 2 * lh - 1 && !strchr(wd->text, '\n'))
			check_say(uw, wd, "label wraps", wd->w, font_width(wd->value ? ui_bold : ui_plain, wd->text, -1));
		break;
	}
	case UI_COMBO:
		if (wd->value >= 0 && wd->value < wd->nitems) {
			int iw = font_width(ui_plain, wd->items[wd->value], -1) + 24;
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

void ui_check_window(UiWindow *uw)   /* (once it's on screen: as it's put together, things move) */
{
	XWindowAttributes wa;
	if (!XGetWindowAttributes(ui_dpy, uw->xwin, &wa) || wa.map_state != IsViewable)
		return;
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (ui_visible(wd))
			check_widget(uw, wd);
	for (Widget *a = uw->first; a; a = a->next) {
		if (!ui_visible(a) || !check_kind(a))
			continue;
		for (Widget *b = a->next; b; b = b->next) {
			if (!ui_visible(b) || !check_kind(b) || (a->type == UI_LABEL && b->type == UI_LABEL && !*a->text))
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
			if (ui_focusable(wd) && wd->type != UI_TABS) {
				uw->focus = wd;
				break;
			}
	if (!uw->shown) {   /* (Deskpad says when its place is settled: see drawn_whole) */
		long one = 1;
		XChangeProperty(ui_dpy, uw->xwin, a_drawn, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&one, 1);
	}
	uw->shown = 1;
	ui_hold_yield(uw);
	XMapRaised(ui_dpy, uw->xwin);
	ui_redraw(uw);
}

/* a message about a window of this program's, to the window manager */
static void ask_wm(UiWindow *uw, const char *what, long l0, long l1, long l3)
{
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = uw->xwin;
	e.xclient.message_type = XInternAtom(ui_dpy, what, False);
	e.xclient.format = 32;
	e.xclient.data.l[0] = l0;
	e.xclient.data.l[1] = l1;
	e.xclient.data.l[3] = l3;
	XSendEvent(ui_dpy, DefaultRootWindow(ui_dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(ui_dpy);
}

void ui_fullscreen(UiWindow *uw, int on)
{
	Atom full = XInternAtom(ui_dpy, "_NET_WM_STATE_FULLSCREEN", False);
	if (uw->shown)
		ask_wm(uw, "_NET_WM_STATE", on ? 1 : 0, (long)full, 1);   /* (_NET_WM_STATE_ADD, _REMOVE; from a program) */
	else   /* (not on the screen yet: the window manager reads it as it's shown) */
		XChangeProperty(ui_dpy, uw->xwin, XInternAtom(ui_dpy, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace,
		                (unsigned char *)&full, on ? 1 : 0);
}

void ui_to_front(UiWindow *uw)
{
	XMapRaised(ui_dpy, uw->xwin);
	ask_wm(uw, "_NET_ACTIVE_WINDOW", 2, 0, 0);   /* (as a taskbar asks) */
}

/* ---------- descriptors to watch ---------- */

#define MAX_WATCH 32
struct Watch { int fd; void (*cb)(void *); void *arg; };
static struct Watch watches[MAX_WATCH];
static int nwatch;

int ui_watch(int fd, void (*cb)(void *arg), void *arg)
{
	if (fd < 0 || nwatch >= MAX_WATCH)
		return -1;
	watches[nwatch++] = (struct Watch){fd, cb, arg};
	return 0;
}

void ui_unwatch(int fd)
{
	for (int i = 0; i < nwatch; i++)
		if (watches[i].fd == fd)
			watches[i--] = watches[--nwatch];
}

/* the wait itself, done by the program (another library's loop run inside ours: the login screen's GLib) */
static int (*poll_fn)(struct pollfd *fds, int n, int timeout_ms);

void ui_poll_hook(int (*fn)(struct pollfd *fds, int n, int timeout_ms))
{
	poll_fn = fn;
}

void ui_close(UiWindow *uw)
{
	if (ui_pmenu.m[0].win && ui_pmenu.owner == uw)
		ui_pmenu_close();
	if (ui_drop.owner && ui_drop.owner->win == uw)
		ui_drop_close();
	if (uw->held)
		ui_hold(uw, 0);
	if (uw->on_destroy)
		uw->on_destroy(uw);
	if (uw->is_main)
		quitting = 1;
	if (ui_last_focused == uw)
		ui_last_focused = NULL;
	UiWindow **pp = &ui_windows;
	while (*pp && *pp != uw)
		pp = &(*pp)->next;
	if (*pp)
		*pp = uw->next;
	for (Widget *wd = uw->first, *nx; wd; wd = nx) {
		nx = wd->next;
		if (wd->on_free)
			wd->on_free(wd);
		free_items(wd);
		for (int c = 0; c < wd->ncols; c++)   /* (a Details list's headings) */
			free(wd->cols[c]);
		ui_timer_cancel(ui_list_bar_repeat, wd);   /* (a scroll bar held while the window went) */
		free(wd);
	}
	if (uw->ic)
		XDestroyIC(uw->ic);
	if (uw->ic_plain)
		XDestroyIC(uw->ic_plain);
	surface_free(&uw->buf);
	if (uw->xpic)
		XRenderFreePicture(ui_dpy, uw->xpic);
	XDestroyWindow(ui_dpy, uw->xwin);
	free(uw->sheet), free(uw->title);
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

static UiWindow *window_of(Window w)
{
	for (UiWindow *uw = ui_windows; uw; uw = uw->next)
		if (uw->xwin == w)
			return uw;
	return NULL;
}

static int (*event_hook)(XEvent *e);

void ui_event_hook(int (*fn)(XEvent *e))
{
	event_hook = fn;
}

/* the keys through the input context that fits what has the focus (a password's own: see im_plain), told it
   has the focus */
static void key_ic_for(UiWindow *uw)
{
	XIC want = uw->ic;
	if (im_plain && uw->focus && uw->focus->type == UI_EDIT && uw->focus->password) {
		if (!uw->ic_plain)
			uw->ic_plain = im_context(im_plain, uw->xwin);
		want = uw->ic_plain;   /* (none at all rather than the server's, should it fail) */
	}
	if (want == uw->key_ic)
		return;
	if (uw->key_ic)
		XUnsetICFocus(uw->key_ic);
	if (want)
		XSetICFocus(want);
	uw->key_ic = want;
}

/* Deskpad says the icon theme's another now (one of its messages to each window: only the first has work to do) */
static void icons_changed(Window w)
{
	if (icons_reload())
		for (UiWindow *uw = ui_windows; uw; uw = uw->next) {
			if (*uw->icon)
				ui_window_icon_named(uw, uw->icon);
			ui_redraw(uw);
		}
	if (!window_of(w))
		XClearArea(ui_dpy, w, 0, 0, 0, 0, True);   /* (a window of the program's own, an icon in the tray: it draws itself again) */
}

/* the timers that are due, run; the time it is after them */
static long run_timers(void)
{
	long now = now_ms();
	for (int i = 0; i < ntimers; i++)
		if (timers[i].at <= now) {
			void (*fn)(void *) = timers[i].fn;
			void *arg = timers[i].arg;
			timers[i--] = timers[--ntimers];
			fn(arg);
			now = now_ms();
		}
	return now;
}

/* how long until the next timer (ms; -1: there's none) */
static long next_timer(long now)
{
	long next = -1;
	for (int i = 0; i < ntimers; i++) {
		long left = timers[i].at > now ? timers[i].at - now : 0;   /* (0: it came due while the others ran) */
		if (next < 0 || left < next)
			next = left;
	}
	return next;
}

/* waits, nothing being there to read, for X, the watched descriptors (their callbacks called) or the next timer;
   whether there's an event now */
static int wait_event(long next)
{
	struct pollfd pfd[1 + MAX_WATCH];
	int nw = nwatch;
	pfd[0] = (struct pollfd){ConnectionNumber(ui_dpy), POLLIN, 0};
	for (int i = 0; i < nw; i++)
		pfd[1 + i] = (struct pollfd){watches[i].fd, POLLIN, 0};
	int ready = poll_fn ? poll_fn(pfd, 1 + nw, next < 0 ? -1 : (int)next)
	                    : poll(pfd, (nfds_t)(1 + nw), next < 0 ? -1 : (int)next);
	if (ready <= 0 || !ui_windows || quitting)   /* (the hook's callbacks may have ended it) */
		return 0;
	for (int i = 0; i < nw && i < nwatch; i++)
		if (pfd[1 + i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL) && watches[i].fd == pfd[1 + i].fd)
			watches[i].cb(watches[i].arg);
	return XPending(ui_dpy) > 0;
}

/* a popup menu holds the pointer and the keys: an event while one's open (1: it was the menu's) */
static int popup_event(XEvent *e)
{
	int consumed = fx_event(e);
	ui_pmenu_fx_flush(NULL);
	if (consumed)
		return 1;
	if (e->type == Expose && (e->xexpose.window == ui_pmenu.m[0].win || e->xexpose.window == ui_pmenu.m[1].win)) {
		ui_pmenu_draw(e->xexpose.window);
		return 1;
	}
	if (e->type == ButtonPress || e->type == ButtonRelease || e->type == MotionNotify || e->type == KeyPress) {
		ui_keys_by_key = e->type == KeyPress;
		ui_pmenu_event(e);
		ui_keys_by_key = 0;
		return 1;
	}
	return 0;
}

/* a key with a drop-down open: along its items, one of them chosen, or closed */
static void drop_key(XKeyEvent *e)
{
	KeySym sym = ui_key_sym(e);
	Widget *wd = ui_drop.owner;
	int page = ui_drop.rows > 1 ? ui_drop.rows - 1 : 1;
	int go = sym == XK_Up ? -1 : sym == XK_Down ? 1 : sym == XK_Page_Up ? -page : sym == XK_Page_Down ? page :
	         sym == XK_Home ? -wd->nitems : sym == XK_End ? wd->nitems : 0;
	if (sym == XK_Escape)
		ui_drop_close();
	else if (sym == XK_Return || sym == XK_KP_Enter) {
		int h = ui_drop.hover;
		ui_drop_close();
		ui_choose_item(wd, h);
		ui_redraw(wd->win);
	} else if ((go && wd->nitems) || (!go && (ui_drop.typed = ui_key_chars(e, ui_drop.chars, NULL)) > 0)) {
		if (go)
			ui_drop.hover += go;
		else {
			int i = ui_type_ahead(wd, ui_drop.chars, ui_drop.typed, e->time, ui_drop.hover);
			if (i < 0)
				return;
			ui_drop.hover = i;
		}
		if (ui_drop.hover < 0)
			ui_drop.hover = 0;
		if (ui_drop.hover >= wd->nitems)
			ui_drop.hover = wd->nitems - 1;
		if (ui_drop.hover * ROW_H < ui_drop.scroll)
			ui_drop.scroll = ui_drop.hover * ROW_H;
		if ((ui_drop.hover + 1) * ROW_H > ui_drop.scroll + ui_drop.rows * ROW_H)
			ui_drop.scroll = (ui_drop.hover + 1 - ui_drop.rows) * ROW_H;
		ui_drop_draw();
	}
}

/* a drop-down holds the pointer: an event while it's open (1: it was its) */
static int drop_event(XEvent *e)
{
	if (e->type == Expose && e->xexpose.window == ui_drop.win) {
		ui_drop_draw();
		return 1;
	}
	if (e->type == ButtonPress || e->type == ButtonRelease || e->type == MotionNotify) {
		ui_drop_event(e);
		return 1;
	}
	if (e->type == KeyPress) {
		drop_key(&e->xkey);
		return 1;
	}
	return 0;
}

/* the window's place is settled, its size what it'll be (what it was told of that has come before this), and it's drawn so:
   its picture made its background, which the server puts up with it, and Deskpad told to show it. So it comes up whole,
   maximized or not, never empty or at the size it was made with */
static void drawn_whole(UiWindow *uw)
{
	int w = dpx(uw->w), h = dpx(uw->h);
	Pixmap pm = w > 0 && h > 0 ? XCreatePixmap(ui_dpy, uw->xwin, (unsigned)w, (unsigned)h, (unsigned)DefaultDepth(ui_dpy, ui_scr)) : None;
	if (pm) {
		Window win = uw->xwin;
		Picture pic = uw->xpic;
		uw->xwin = pm, uw->xpic = 0;
		if (uw->buf.mirror)
			uw->xpic = XRenderCreatePicture(ui_dpy, pm, XRenderFindVisualFormat(ui_dpy, DefaultVisual(ui_dpy, ui_scr)), 0, NULL);
		ui_present(uw, 0, 0, uw->w, uw->h);
		if (uw->xpic)
			XRenderFreePicture(ui_dpy, uw->xpic);
		uw->xwin = win, uw->xpic = pic;
		XSetWindowBackgroundPixmap(ui_dpy, win, pm);
		XFreePixmap(ui_dpy, pm);
		uw->whole = 1;
	}
	/* (to the window manager alone, and not to be taken for what it asks: a program that hears all that's sent to the root window,
	   as Task Manager does, would answer its own answer, over and over) */
	XClientMessageEvent m = {.type = ClientMessage, .window = uw->xwin, .message_type = a_drawn, .format = 32, .data.l[0] = 1};
	XSendEvent(ui_dpy, DefaultRootWindow(ui_dpy), False, SubstructureRedirectMask, (XEvent *)&m);
}

/* the window manager's messages: is it still there (an answer), and its close button */
static void wm_message(UiWindow *uw, XEvent *e)
{
	if (e->xclient.message_type == a_drawn) {
		if (!e->xclient.data.l[0])   /* (1: an answer) */
			drawn_whole(uw);
	} else if (e->xclient.message_type == a_protocols && (Atom)e->xclient.data.l[0] == a_ping) {
		Window r = DefaultRootWindow(ui_dpy);   /* (the answer: the same message, to the root) */
		e->xclient.window = r;
		XSendEvent(ui_dpy, r, False, SubstructureNotifyMask | SubstructureRedirectMask, e);
	} else if (e->xclient.message_type == a_protocols && (Atom)e->xclient.data.l[0] == a_delete) {
		if (uw->on_close)
			uw->on_close(uw);
		else
			ui_close(uw);
	}
}

/* what comes to one of the program's windows */
static void window_event(UiWindow *uw, XEvent *e)
{
	switch (e->type) {
	case Expose: {   /* (what's come to light, and no more: another program's menu may have its shadow beside it) */
		int x = e->xexpose.x, y = e->xexpose.y, r = x + e->xexpose.width, b = y + e->xexpose.height;
		if (uw->buf.mirror) {
			int l = uw->w - r - (draw_pct != 100);
			r = uw->w - x + (draw_pct != 100), x = l;
		}
		x = x < 0 ? 0 : x, r = r > uw->w ? uw->w : r, b = b > uw->h ? uw->h : b;
		if (r > x && b > y)
			ui_present(uw, x, y, r - x, b - y);
		if (!e->xexpose.count && uw->whole)   /* (it's up: its picture isn't needed under it any more) */
			ground_set(uw, uw->ground), uw->whole = 0;
		if (!e->xexpose.count && ui_checking)
			ui_check_window(uw);
		break;
	}
	case ConfigureNotify:
		if (e->xconfigure.width != uw->w || e->xconfigure.height != uw->h) {
			uw->w = e->xconfigure.width;
			uw->h = e->xconfigure.height;
			if (uw->on_resize)
				uw->on_resize(uw);
			ui_redraw(uw);
		}
		break;
	case FocusIn:
		key_ic_for(uw);
		if (uw->key_ic)
			XSetICFocus(uw->key_ic);
		ui_last_focused = uw;
		ui_caret_focus(uw, 1);
		ui_keys_focused(uw);
		break;
	case FocusOut:
		/* (not for a grab, a menu's say, which gives it back; nor for a window inside this one) */
		if (e->xfocus.mode != NotifyGrab && e->xfocus.detail != NotifyInferior) {
			ui_caret_focus(uw, 0);
			if (ui_drop.owner && ui_drop.owner->win == uw && e->xfocus.detail != NotifyPointer)
				ui_drop_close();
		}
		if (uw->key_ic)
			XUnsetICFocus(uw->key_ic);
		if (!ui_pmenu.m[0].win)   /* (Alt+Tab: Alt's release goes elsewhere; not a menu of ours taking the keys) */
			ui_keys_unshow(uw);
		break;
	case KeyPress:
		ui_keys_by_key = 1;
		ui_key_event(uw, &e->xkey);
		ui_keys_by_key = 0;
		if (ui_window_alive(uw))   /* (only what the event changed is redrawn) */
			ui_refresh(uw);
		break;
	case ButtonPress:
		ui_button_press(uw, &e->xbutton);
		if (ui_window_alive(uw))
			ui_refresh(uw);
		break;
	case MotionNotify:
		for (XEvent n; XPending(ui_dpy) && (XPeekEvent(ui_dpy, &n), n.type == MotionNotify && n.xany.window == uw->xwin);) {
			XNextEvent(ui_dpy, e);   /* (the last of a run of them: none from after a button's gone down or up) */
			ui_event_logical(e);
		}
		ui_pointer_motion(uw, &e->xmotion);
		if (ui_window_alive(uw))
			ui_refresh(uw);
		break;
	case LeaveNotify:   /* (not for a grab, a menu's of the program's own say) */
		if (e->xcrossing.mode != NotifyGrab && e->xcrossing.detail != NotifyInferior)
			ui_pointer_left(uw);
		break;
	case ButtonRelease:
		ui_button_release(uw, &e->xbutton);
		if (ui_window_alive(uw))
			ui_refresh(uw);
		break;
	case ClientMessage: wm_message(uw, e); break;
	}
}

/* the input method told where the caret is, when it's moved: the list it opens goes under it */
static void ic_spot(void)
{
	for (UiWindow *uw = ui_windows; uw; uw = uw->next) {
		int x, y;
		if (!uw->focused || !uw->ic || uw->key_ic != uw->ic || !ui_caret_foot(uw, &x, &y) || (x == uw->spot[0] && y == uw->spot[1]))
			continue;
		uw->spot[0] = x, uw->spot[1] = y;
		im_spot(uw->ic, x, y);
	}
}

void ui_run(void)
{
	while (ui_windows && !quitting) {
		/* timers due: run them; then wait for an event or the next timer */
		long now = run_timers();
		if (!ui_windows || quitting)
			break;
		long next = next_timer(now);
		if (!XPending(ui_dpy))
			ic_spot();
		XFlush(ui_dpy);
		if (!XPending(ui_dpy) && !wait_event(next))
			continue;
		XEvent e;
		XNextEvent(ui_dpy, &e);
		ui_event_logical(&e);   /* (the screen's pixels to the program's own, from here on) */
		if (e.type == KeyPress || e.type == KeyRelease)
			ui_keys_alt_event(&e.xkey);
		if (ui_pmenu.m[0].win && popup_event(&e))
			continue;
		if (im_plain && e.type == KeyPress) {   /* (a password's keys kept from the input method's server) */
			UiWindow *kw = window_of(e.xany.window);
			if (kw)
				key_ic_for(kw);
		}
		if (XFilterEvent(&e, None))
			continue;
		if (clip_event(&e))   /* (the clipboard: the text boxes' copies asked for, their pastes arriving) */
			continue;
		if (e.type == ClientMessage && e.xclient.message_type == a_icons) {
			icons_changed(e.xclient.window);
			continue;
		}
		if (event_hook && event_hook(&e))
			continue;
		if (ui_drop.win && drop_event(&e))
			continue;
		UiWindow *uw = window_of(e.xany.window);
		if (uw)
			window_event(uw, &e);
	}
	XSync(ui_dpy, False);   /* (what was done last, as it closed, is the server's before the program ends) */
}

int ui_tray_dock(Window win)
{
	char sel[40];
	snprintf(sel, sizeof sel, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(ui_dpy));
	Window tray = win ? XGetSelectionOwner(ui_dpy, XInternAtom(ui_dpy, sel, False)) : None;
	if (!tray)
		return 0;
	XClientMessageEvent e = {.type = ClientMessage, .window = tray, .message_type = XInternAtom(ui_dpy, "_NET_SYSTEM_TRAY_OPCODE", False), .format = 32};
	e.data.l[0] = CurrentTime;
	e.data.l[1] = 0;   /* SYSTEM_TRAY_REQUEST_DOCK */
	e.data.l[2] = (long)win;
	XSendEvent(ui_dpy, tray, False, NoEventMask, (XEvent *)&e);
	XFlush(ui_dpy);
	return 1;
}

void ui_own_alt(UiWindow *uw, int on)
{
	Atom a = XInternAtom(ui_dpy, "_DESKPAD_OWN_ALT", False);
	long v = 1;
	if (on)
		XChangeProperty(ui_dpy, uw->xwin, a, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
	else
		XDeleteProperty(ui_dpy, uw->xwin, a);
}

/* size hints given in logical pixels, set in the screen's */
void ui_set_size_hints(UiWindow *uw, XSizeHints *h)
{
	XSizeHints c = *h;
	c.width = dpx(c.width), c.height = dpx(c.height);   /* (a place, x and y, is the screen's already) */
	c.min_width = dpx(c.min_width), c.min_height = dpx(c.min_height);
	c.max_width = dpx(c.max_width), c.max_height = dpx(c.max_height);
	c.width_inc = dpx(c.width_inc), c.height_inc = dpx(c.height_inc);
	c.base_width = dpx(c.base_width), c.base_height = dpx(c.base_height);
	XSetWMNormalHints(ui_dpy, uw->xwin, &c);
}

int ui_left(Window w, const XEvent *e)
{
	return e->type == FocusOut && e->xfocus.window == w && e->xfocus.mode == NotifyNormal && e->xfocus.detail != NotifyInferior &&
	       e->xfocus.detail != NotifyPointer;
}

void ui_show_by_pointer(UiWindow *uw)
{
	Window r, c;
	int rx, ry, x, y;
	unsigned mask;
	MonRect m = mon_pointer(ui_dpy);
	int left = dlx(m.x), top = dlx(m.y), right = dlx(m.x + m.w), bottom = dlx(m.y + m.h);
	XQueryPointer(ui_dpy, DefaultRootWindow(ui_dpy), &r, &c, &rx, &ry, &x, &y, &mask);
	x = dlx(rx) + 12, y = dlx(ry) + 12;
	if (x + uw->w + 8 > right)
		x = right - uw->w - 8;
	if (y + uw->h + 60 > bottom)   /* (its caption, and the taskbar) */
		y = bottom - uw->h - 60;
	x = x < left ? left : x, y = y < top ? top : y;
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {   /* (where it's asked to be: the window manager lets it) */
		hints->flags = USPosition | PPosition | PMinSize | PMaxSize;
		hints->x = dpx(x), hints->y = dpx(y);
		hints->min_width = hints->max_width = uw->w, hints->min_height = hints->max_height = uw->h;
		ui_set_size_hints(uw, hints);
		XFree(hints);
	}
	XMoveWindow(ui_dpy, uw->xwin, dpx(x), dpx(y));
	ui_show(uw);
	XRaiseWindow(ui_dpy, uw->xwin);
	ui_redraw(uw);
}

void ui_window_icon_named(UiWindow *uw, const char *name)
{
	static const int sizes[] = {16, 24, 32, 48, 64};   /* (the title bar's and Alt+Tab's, at 100, 150 and 200%) */
	static long data[5 * 2 + 16 * 16 + 24 * 24 + 32 * 32 + 48 * 48 + 64 * 64];
	uint32_t px[64 * 64];
	int k = 0;
	if (name != uw->icon)
		snprintf(uw->icon, sizeof uw->icon, "%s", name);
	for (size_t j = 0; j < sizeof sizes / sizeof *sizes; j++) {
		const int size = sizes[j];
		if (!icons_pixels(name, size, px))
			continue;
		data[k++] = size, data[k++] = size;
		for (int i = 0; i < size * size; i++)
			data[k++] = (long)px[i];
	}
	if (k)
		XChangeProperty(ui_dpy, uw->xwin, XInternAtom(ui_dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
		                (unsigned char *)data, k);
}

void ui_deskpad_command(const char *cmd)
{
	XChangeProperty(ui_dpy, RootWindow(ui_dpy, ui_scr), a_command, a_utf8, 8, PropModeReplace, (const unsigned char *)cmd,
	                (int)strlen(cmd));
	XSync(ui_dpy, False);   /* (the server forgets what a program that's gone had only sent: OK closes it straight away) */
}

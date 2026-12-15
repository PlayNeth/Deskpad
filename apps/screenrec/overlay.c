/* deskpad-screenrec: the bar. Over a game, or anything else that has the whole screen, Screen Recorder's hot key
 * shows this where its window would be in the way: how the recording is going, Record or Stop, Pause or Resume,
 * the way to the settings, and the hot keys that do the same with the bar away.
 *
 * A game keeps the pointer to itself, and gives it up only when the keyboard goes elsewhere. So the bar takes the
 * keyboard while it's shown (as Windows' Game Bar does), then the pointer as soon as the game lets go of it, and
 * hands the keyboard back when it's put away: by Escape, by the hot key again, by its X, or by a click anywhere
 * else. Should the game never let go, the bar goes by itself after a few seconds. It's put away before a recording
 * begins, not to be in it. */
#define _GNU_SOURCE
#include "config.h"
#include "draw.h"
#include "font.h"
#include "hotkeys.h"
#include "i18n.h"
#include "screenrec.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

enum { B_RECORD, B_PAUSE, B_SETTINGS, B_CLOSE, NB };
enum { EDGE = 8, ROW = 23, GAP = 6, STATUS_W = 170, LINGER = 6000 };

static Window bar;
static Surface surf;
static int bar_w, bar_h, shown, pressed = -1, inside;
static Window game;    /* the window that had the keyboard, to be given it back */
static int has_pointer;
static Cursor arrow;
static struct { int x, w; } btn[NB];
static char hint[400];

static const char *label(int b)
{
	RecState s = rec_state();
	if (b == B_RECORD)
		return s == REC_IDLE ? _("Record") : s == REC_COUNTDOWN ? _("Cancel") : _("Stop");
	if (b == B_PAUSE)
		return s == REC_PAUSED ? _("Resume") : _("Pause");
	return b == B_SETTINGS ? _("Settings...") : "";
}

static int disabled(int b)
{
	RecState s = rec_state();
	if (b == B_RECORD)
		return s == REC_FINISHING;
	if (b == B_PAUSE)
		return s != REC_RECORDING && s != REC_PAUSED;
	return b == B_SETTINGS && s != REC_IDLE;
}

/* an action's hot key as it's said ("Win+G"), the first when it has several; "": it has none */
static void key_of(Config *c, int action, char *out, size_t n)
{
	const char *k = config_get(c, "hotkeys", hotkey_ids[action], hotkey_defaults[action]);
	char one[64];
	snprintf(one, sizeof one, "%.*s", (int)strcspn(k, ","), k);
	*out = 0;
	if (!*one || !strcasecmp(one, "none"))
		return;
	size_t o = 0;
	for (const char *p = one; *p && o + 4 < n;)
		if (!strncasecmp(p, "Super", 5))
			o += (size_t)snprintf(out + o, n - o, "Win"), p += 5;
		else
			out[o++] = *p++;
	out[o] = 0;
}

/* the sizes: each button as wide as the longest thing it says, so nothing moves when what it says changes */
static void lay_out(void)
{
	const char *const says[NB][3] = {{_("Record"), _("Cancel"), _("Stop")}, {_("Pause"), _("Resume")}, {_("Settings...")}};
	int x = EDGE + STATUS_W;
	for (int b = 0; b < NB; b++) {
		int w = 22;
		for (int i = 0; i < 3 && b != B_CLOSE; i++)
			if (says[b][i] && ui_text_w(says[b][i], 0) + 24 > w)
				w = ui_text_w(says[b][i], 0) + 24;
		btn[b].x = x + GAP, btn[b].w = w;
		x += GAP + w;
	}
	char path[1024], key[64];
	const struct { int action; const char *what; } keys[] = {
		{HK_RECORD, _("%s: record or stop")}, {HK_RECORD_PAUSE, _("%s: pause or resume")}, {HK_RECORDER, _("%s: this bar")}};
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	size_t o = 0;
	*hint = 0;
	for (int i = 0; i < 3; i++) {
		key_of(c, keys[i].action, key, sizeof key);
		if (!*key || o + 100 >= sizeof hint)
			continue;
		if (o)
			o += (size_t)snprintf(hint + o, sizeof hint - o, "    ");
		o += (size_t)snprintf(hint + o, sizeof hint - o, keys[i].what, key);
	}
	config_free(c);
	bar_w = x + EDGE;
	if (ui_text_w(hint, 0) + 2 * EDGE > bar_w)
		bar_w = ui_text_w(hint, 0) + 2 * EDGE;
	bar_h = EDGE + ROW + (*hint ? 6 + font_height(ui_font(0)) : 0) + EDGE;
}

static void draw(void)
{
	if (!shown)
		return;
	Display *d = ui_display();
	BFont *f = ui_font(0), *bold = ui_font(1);
	RecState s = rec_state();
	int base = EDGE + (ROW - font_height(f)) / 2 + font_ascent(f);
	surface_ensure(&surf, bar_w, bar_h);
	fill(surf.pm, 0, 0, bar_w, bar_h, C_FACE);
	bevel(surf.pm, 0, 0, bar_w, bar_h, BEVEL_WINDOW);
	/* how it's going: the dot (two bars when paused), the time or the program's name */
	int gx = EDGE + 2, gy = EDGE + (ROW - 12) / 2;
	RGB red = {226, 40, 40}, dark = {150, 16, 16};
	if (s == REC_PAUSED || s == REC_PAUSING) {
		fill(surf.pm, gx + 2, gy + 1, 3, 10, dark);
		fill(surf.pm, gx + 7, gy + 1, 3, 10, dark);
	} else {
		XSetForeground(d, draw_gc(), pixel(s == REC_IDLE ? C_SHADOW : dark));
		XFillArc(d, surf.pm, draw_gc(), gx, gy, 12, 12, 0, 360 * 64);
		XSetForeground(d, draw_gc(), pixel(s == REC_IDLE ? C_FACE : red));
		XFillArc(d, surf.pm, draw_gc(), gx + 1, gy + 1, 10, 10, 0, 360 * 64);
	}
	char t[160];
	long secs = rec_seconds();
	if (s == REC_IDLE)
		snprintf(t, sizeof t, "%s", _("Screen Recorder"));
	else if (s == REC_RECORDING)
		snprintf(t, sizeof t, "%ld:%02ld:%02ld", secs / 3600, secs / 60 % 60, secs % 60);
	else if (s == REC_PAUSED)
		snprintf(t, sizeof t, _("Paused %ld:%02ld:%02ld"), secs / 3600, secs / 60 % 60, secs % 60);
	else
		rec_describe(t, sizeof t);
	font_draw_fit(bold, &surf, gx + 20, base, STATUS_W - 24, C_TEXT, t);
	for (int b = 0; b < NB; b++) {
		int off = pressed == b && inside;
		bevel(surf.pm, btn[b].x, EDGE, btn[b].w, ROW, off ? BEVEL_PRESSED : BEVEL_RAISED);
		if (b == B_CLOSE) {   /* (the X: two strokes two pixels wide, eight across and seven down, in the middle) */
			int x = btn[b].x + (btn[b].w - 8) / 2 + off, y = EDGE + (ROW - 7) / 2 + off;
			for (int i = 0; i < 7; i++) {
				fill(surf.pm, x + i, y + i, 2, 1, C_TEXT);
				fill(surf.pm, x + 6 - i, y + i, 2, 1, C_TEXT);
			}
			continue;
		}
		const char *text = label(b);
		int tx = btn[b].x + (btn[b].w - font_width(f, text, -1)) / 2 + off;
		if (disabled(b)) {
			font_draw(f, &surf, tx + 1, base + 1, C_HILIGHT, text, -1);
			font_draw(f, &surf, tx, base, C_SHADOW, text, -1);
		} else
			font_draw(f, &surf, tx, base + off, C_TEXT, text, -1);
	}
	if (*hint)
		font_draw(f, &surf, EDGE, EDGE + ROW + 6 + font_ascent(f), C_GRAYTEXT, hint, -1);
	XCopyArea(d, surf.pm, bar, draw_gc(), 0, 0, (unsigned)bar_w, (unsigned)bar_h, 0, 0);
}

static void linger_over(void *arg)
{
	(void)arg;
	overlay_hide();
	bar_hidden();
}

/* the pointer taken, once the game has let go of it (asked for again until then): the arrow shows over the game,
 * and a click outside the bar comes here, to put it away */
static void take_pointer(void *arg)
{
	(void)arg;
	Display *d = ui_display();
	if (!shown || has_pointer)
		return;
	if (XGrabPointer(d, bar, True, ButtonPressMask | ButtonReleaseMask | EnterWindowMask | LeaveWindowMask,
	                 GrabModeAsync, GrabModeAsync, None, arrow, CurrentTime) == GrabSuccess) {
		has_pointer = 1;
		ui_timer_cancel(linger_over, NULL);   /* (it can be used now: it stays till it's put away) */
		return;
	}
	ui_timer(100, take_pointer, NULL);
}

int overlay_shown(void)
{
	return shown;
}

void overlay_update(void)
{
	draw();
}

void overlay_show(void)
{
	Display *d = ui_display();
	int mx, my, mw, mh;
	if (shown)
		return;
	lay_out();
	pointer_monitor(&mx, &my, &mw, &mh);
	if (!bar) {
		XSetWindowAttributes a = {0};
		a.override_redirect = True;
		a.save_under = True;
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | EnterWindowMask | LeaveWindowMask |
		               KeyPressMask | FocusChangeMask;
		bar = XCreateWindow(d, DefaultRootWindow(d), 0, 0, (unsigned)bar_w, (unsigned)bar_h, 0, CopyFromParent,
		                    InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWBackPixel | CWEventMask, &a);
		XClassHint ch = {"deskpad-screenrec", "Deskpad"};
		XSetClassHint(d, bar, &ch);
		arrow = XCreateFontCursor(d, XC_left_ptr);
		XDefineCursor(d, bar, arrow);
	}
	/* (the window that's active, by the window manager's word: the one given the keyboard back) */
	Atom type;
	int format;
	unsigned long n, left;
	unsigned char *data = NULL;
	game = None;
	if (XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "_NET_ACTIVE_WINDOW", False), 0, 1, False, XA_WINDOW,
	                       &type, &format, &n, &left, &data) == Success && data) {
		if (n == 1 && format == 32)
			game = (Window) * (unsigned long *)data;
		XFree(data);
	}
	XMoveResizeWindow(d, bar, mx + (mw - bar_w) / 2, my + 32, (unsigned)bar_w, (unsigned)bar_h);
	XMapRaised(d, bar);
	shown = 1;
	pressed = -1, inside = 0;
	draw();
	XSync(d, False);   /* (on the screen before it's given the keyboard: a window not yet there can't have it) */
	XSetInputFocus(d, bar, RevertToPointerRoot, CurrentTime);
	XFlush(d);
	has_pointer = 0;
	take_pointer(NULL);
	if (!has_pointer)
		ui_timer(LINGER, linger_over, NULL);
}

void overlay_hide(void)
{
	Display *d = ui_display();
	if (!shown)
		return;
	shown = 0;
	ui_timer_cancel(linger_over, NULL);
	ui_timer_cancel(take_pointer, NULL);
	if (has_pointer)
		XUngrabPointer(d, CurrentTime);
	has_pointer = 0;
	XUnmapWindow(d, bar);
	if (game) {   /* (the window manager makes it the active one again, the keyboard with it) */
		XEvent e = {0};
		e.xclient.type = ClientMessage;
		e.xclient.window = game;
		e.xclient.message_type = XInternAtom(d, "_NET_ACTIVE_WINDOW", False);
		e.xclient.format = 32;
		e.xclient.data.l[0] = 2;
		XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
		game = None;
	}
	XSync(d, False);
}

static int button_at(int x, int y)
{
	for (int b = 0; b < NB; b++)
		if (x >= btn[b].x && x < btn[b].x + btn[b].w && y >= EDGE && y < EDGE + ROW)
			return disabled(b) ? -1 : b;
	return -1;
}

int overlay_event(XEvent *e)
{
	if (!bar || e->xany.window != bar)
		return 0;
	if (e->type == Expose && e->xexpose.count == 0)
		draw();
	else if (e->type == EnterNotify && e->xcrossing.mode == NotifyNormal)   /* (looked at: it stays) */
		ui_timer_cancel(linger_over, NULL);
	else if (e->type == LeaveNotify && e->xcrossing.mode == NotifyNormal && shown && pressed < 0 && !has_pointer) {
		ui_timer_cancel(linger_over, NULL);
		ui_timer(LINGER, linger_over, NULL);
	} else if (e->type == KeyPress && shown && XLookupKeysym(&e->xkey, 0) == XK_Escape) {
		overlay_hide();
		bar_hidden();
	} else if (e->type == FocusOut && shown && e->xfocus.mode == NotifyNormal && e->xfocus.detail != NotifyInferior) {
		game = None;   /* (the keyboard went elsewhere, another window's now: the bar is out of place) */
		overlay_hide();
		bar_hidden();
	} else if (e->type == ButtonPress && shown &&
	           (e->xbutton.x < 0 || e->xbutton.y < 0 || e->xbutton.x >= bar_w || e->xbutton.y >= bar_h)) {
		overlay_hide();   /* (a click outside it) */
		bar_hidden();
	} else if (e->type == ButtonPress && e->xbutton.button == Button1) {
		pressed = button_at(e->xbutton.x, e->xbutton.y);
		inside = 1;
		draw();
	} else if (e->type == ButtonRelease && e->xbutton.button == Button1 && pressed >= 0) {
		int b = pressed, hit = button_at(e->xbutton.x, e->xbutton.y) == pressed;
		pressed = -1;
		if (!hit) {
			draw();
			return 1;
		}
		/* (out of the picture first: a recording begun from it mustn't have it) */
		overlay_hide();
		if (b == B_RECORD && rec_state() == REC_IDLE)
			usleep(150000);
		if (b == B_RECORD)
			bar_record();
		else if (b == B_PAUSE)
			bar_pause();
		else if (b == B_SETTINGS)
			bar_settings();
		bar_hidden();
	}
	return 1;
}

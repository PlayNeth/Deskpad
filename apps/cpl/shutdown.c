/* The Shut Down dialog (Start > Shut Down...) and Log Off's question (Start > Log Off...): Deskpad's banner across
 * the top, the question, and a big button for each thing the computer can do (only what this one can): Stand By
 * (Hibernate while Shift is held), Shut Down and Restart; Switch User (when the display manager can: LightDM's and
 * SDDM's seat) and Log Off. The last of Shut Down's is the one in focus next time. */
#include "cpl.h"
#include "icons.h"

#include <X11/keysym.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BANNER_H 62
#define BIG_W 104
#define BIG_H 86

typedef struct { const char *id, *icon, *label, *shift_icon, *shift_label; } Big;

static Big bigs[3];
static Widget *big_w[3];
static int nbigs, shifted, armed = -1;
static UiWindow *dlg;
static BFont *banner_big;

/* the banner: Windows 2000 had its logo; this is Deskpad's name on the caption gradient */
static void draw_banner(Widget *wd, Surface *s)
{
	gradient(s, wd->x, wd->y, wd->w, wd->h - 4, (RGB){0, 0, 0}, C_ACTIVE1, 0);
	fill(s->pm, wd->x, wd->y + wd->h - 4, wd->w, 4, C_ACTIVE2);
	BFont *b = banner_big ? banner_big : ui_font(1);
	int base = wd->y + (wd->h - 4) / 2 + font_ascent(b) / 2;
	font_draw(b, s, wd->x + 74, base, C_CAPTEXT, "Deskpad", -1);
	/* Deskpad's mark: a little writing pad, ruled, with its rings along the top */
	int px = wd->x + 32, py = wd->y + 13;
	fill(s->pm, px + 2, py + 2, 26, 32, (RGB){0, 0, 40});   /* (its shadow) */
	fill(s->pm, px, py, 26, 32, (RGB){255, 250, 225});
	for (int k = 0; k < 5; k++)
		fill(s->pm, px + 3, py + 10 + k * 4, 20, 1, (RGB){120, 160, 220});
	fill(s->pm, px + 6, py + 4, 1, 27, (RGB){220, 80, 80});
	for (int k = 0; k < 4; k++)
		fill(s->pm, px + 3 + k * 6, py - 2, 3, 5, C_SHADOW);
}

static void draw_etched(Widget *wd, Surface *s)
{
	line(s->pm, wd->x, wd->y, wd->x + wd->w - 1, wd->y, C_SHADOW);
	line(s->pm, wd->x, wd->y + 1, wd->x + wd->w - 1, wd->y + 1, C_HILIGHT);
}

/* the focus's dotted rectangle */
static void focus_dots(Drawable d, int x, int y, int w, int h)
{
	for (int k = 0; k < w; k += 2) {
		fill(d, x + k, y, 1, 1, C_TEXT);
		fill(d, x + k, y + h - 1, 1, 1, C_TEXT);
	}
	for (int k = 0; k < h; k += 2) {
		fill(d, x, y + k, 1, 1, C_TEXT);
		fill(d, x + w - 1, y + k, 1, 1, C_TEXT);
	}
}

/* the big buttons: flat until pointed at or in focus (raised then, pressed in while held); the icon, its name under */
static int big_index(Widget *wd)
{
	for (int i = 0; i < nbigs; i++)
		if (big_w[i] == wd)
			return i;
	return -1;
}

static void draw_big(Widget *wd, Surface *s)
{
	int i = big_index(wd);
	if (i < 0)
		return;
	UiWindow *uw = wd->win;
	int focused = uw->focus == wd, down = armed == i && uw->pressed == wd && uw->pressed_inside;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	if (down)
		bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_PRESSED);
	else if (focused || uw->hover == wd)
		bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_RAISED);
	const Big *b = &bigs[i];
	int sh = shifted && b->shift_icon;
	Picture ic = icons_lookup(sh ? b->shift_icon : b->icon, 48);
	if (ic)
		icons_draw(s, ic, wd->x + (wd->w - 48) / 2 + down, wd->y + 8 + down, 48);
	BFont *f = ui_font(focused);
	const char *label = sh ? b->shift_label : b->label;
	int tw = font_width(f, label, -1);
	font_draw(f, s, wd->x + (wd->w - tw) / 2 + down, wd->y + 70 + down, C_TEXT, label, -1);
	if (focused)
		focus_dots(s->pm, wd->x + 4, wd->y + 4, wd->w - 8, wd->h - 8);
}

static void activate(int i)
{
	if (i < 0 || i >= nbigs || !dlg)
		return;
	const char *what = shifted && bigs[i].shift_icon ? "hibernate" : bigs[i].id;
	if (!strcmp(what, "switchuser")) {
		ui_close(dlg);
		/* (locked first; LightDM's and SDDM's greeter then, the session left running behind it) */
		const char *seat = getenv("XDG_SEAT_PATH");
		char cmd[600];
		snprintf(cmd, sizeof cmd, "deskpad-lock & sleep 1; exec dbus-send --system --type=method_call "
		                          "--dest=org.freedesktop.DisplayManager '%s' "
		                          "org.freedesktop.DisplayManager.Seat.SwitchToGreeter", seat ? seat : "");
		sys_shell(cmd);
		return;
	}
	if (strcmp(what, "logoff")) {   /* (Shut Down's: the one in focus next time) */
		char path[1024];
		Config *c = cpl_deskpad_config(path, sizeof path);
		config_set(c, "shutdown", "last", bigs[i].id);
		config_save(c, path);
		config_free(c);
	}
	ui_close(dlg);
	session_do(what);
}

static int big_event(Widget *wd, XEvent *e)
{
	int i = big_index(wd);
	switch (e->type) {
	case ButtonPress:
		if (e->xbutton.button != 1)
			return 0;
		armed = i;
		wd->win->focus = wd;
		ui_redraw(wd->win);
		return 1;
	case ButtonRelease:
		if (e->xbutton.button != 1)
			return 0;
		if (armed == i && e->xbutton.x >= wd->x && e->xbutton.x < wd->x + wd->w && e->xbutton.y >= wd->y &&
		    e->xbutton.y < wd->y + wd->h) {
			armed = -1;
			activate(i);
			return 1;
		}
		armed = -1;
		ui_redraw(wd->win);
		return 1;
	case MotionNotify:
	case LeaveNotify:
		ui_redraw(wd->win);
		return 1;
	}
	return 0;
}

static int big_key(Widget *wd, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)chars, (void)n, (void)state;
	int i = big_index(wd);
	if (sym == XK_Return || sym == XK_KP_Enter || sym == XK_space) {
		activate(i);
		return 1;
	}
	if ((sym == XK_Left || sym == XK_Right) && i >= 0) {
		int j = i + (sym == XK_Left ? -1 : 1);
		if (j >= 0 && j < nbigs) {
			wd->win->focus = big_w[j];
			ui_redraw(wd->win);
		}
		return 1;
	}
	return 0;
}

/* Shift held: Stand By says Hibernate (looked at a few times a second, while the dialog is up) */
static void watch_shift(void *arg)
{
	(void)arg;
	if (!dlg)
		return;
	Window r, c;
	int rx, ry, wx, wy;
	unsigned mask = 0;
	XQueryPointer(ui_display(), dlg->xwin, &r, &c, &rx, &ry, &wx, &wy, &mask);
	int now = (mask & ShiftMask) != 0;
	if (now != shifted) {
		shifted = now;
		ui_redraw(dlg);
	}
	ui_timer(150, watch_shift, NULL);
}

static void cancel(Widget *wd)
{
	ui_close(wd->win);
}

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	ui_timer_cancel(watch_shift, NULL);
}

static void fonts(void)
{
	if (!banner_big)
		banner_big = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=24:bold");
}

/* the dialog: banner, question, the big buttons (in focus: `focus`), a hint and Cancel at the bottom */
static void big_dialog(const char *title, const char *icon, const char *question, const char *hint, int focus)
{
	fonts();
	shifted = 0, armed = -1;
	int W = 420, H = BANNER_H + 38 + BIG_H + 18 + 40;
	if (dlg)
		ui_close(dlg);
	dlg = ui_window(title, W, H, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_window_icon_named(dlg, icon);
	Widget *banner = ui_add(dlg, UI_CUSTOM, 0, 0, W, BANNER_H, "");
	banner->draw = draw_banner;
	banner->keep_ltr = 1;   /* (Deskpad's mark and name, as they always are: a picture, not the dialog's layout) */
	ui_add(dlg, UI_LABEL, 18, BANNER_H + 14, W - 36, 16, question);
	int gap = 14, row = nbigs * BIG_W + (nbigs - 1) * gap, x = (W - row) / 2, y = BANNER_H + 38;
	for (int i = 0; i < nbigs; i++) {
		big_w[i] = ui_add(dlg, UI_CUSTOM, x + i * (BIG_W + gap), y, BIG_W, BIG_H, "");
		big_w[i]->draw = draw_big;
		big_w[i]->event = big_event;
		big_w[i]->on_text = big_key;
	}
	int sy = y + BIG_H + 12;
	ui_add(dlg, UI_CUSTOM, 0, sy, W, 2, "")->draw = draw_etched;
	Widget *cb = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 33, 75, 23, _("Cancel"));
	cb->is_cancel = 1;
	cb->on_change = cancel;
	if (hint)
		ui_add(dlg, UI_LABEL, 14, H - 29, W - 14 - 75 - 24, 16, hint);
	dlg->focus = nbigs ? big_w[focus >= 0 && focus < nbigs ? focus : 0] : cb;
	ui_show(dlg);
	ui_timer(150, watch_shift, NULL);
}

void shutdown_dialog_open(void)
{
	nbigs = 0;
	int stand = power_can("Suspend"), hib = power_can("Hibernate");
	if (stand)
		bigs[nbigs++] = (Big){"suspend", "system-suspend", _("Stand By"), hib ? "system-hibernate" : NULL,
		                      hib ? _("Hibernate") : NULL};
	else if (hib)
		bigs[nbigs++] = (Big){"hibernate", "system-hibernate", _("Hibernate"), NULL, NULL};
	if (power_can("PowerOff"))
		bigs[nbigs++] = (Big){"poweroff", "system-shutdown", _("Shut Down"), NULL, NULL};
	if (power_can("Reboot"))
		bigs[nbigs++] = (Big){"reboot", "system-restart", _("Restart"), NULL, NULL};
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	const char *last = config_get(c, "shutdown", "last", "poweroff");
	int focus = 0;
	for (int i = 0; i < nbigs; i++)
		if (!strcmp(bigs[i].id, last))
			focus = i;
	config_free(c);
	big_dialog(_("Shut Down Deskpad"), "system-shutdown",
	           nbigs ? _("What do you want the computer to do?") : _("This computer can't be shut down from here."),
	           stand && hib ? _("Hold Shift for Hibernate") : NULL, focus);
}

void logoff_dialog_open(void)
{
	nbigs = 0;
	const char *seat = getenv("XDG_SEAT_PATH");
	int can_switch = seat && !strncmp(seat, "/org/freedesktop/DisplayManager/", 32) && !strchr(seat, '\'') &&
	                 deskpad_running();
	if (can_switch)
		bigs[nbigs++] = (Big){"switchuser", "system-users", _("Switch User"), NULL, NULL};
	if (deskpad_running())   /* (only Deskpad's own session ends from here) */
		bigs[nbigs++] = (Big){"logoff", "system-log-out", _("Log Off"), NULL, NULL};
	big_dialog(_("Log Off Deskpad"), "system-log-out",
	           nbigs ? _("Are you sure you want to log off?") : _("Only Deskpad's own session can be ended from here."),
	           can_switch ? _("Switch User keeps your programs open") : NULL, nbigs - 1);
}

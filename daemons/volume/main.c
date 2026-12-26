/* deskpad-volume: `deskpad-volume --tray` puts the speaker in the taskbar's tray (Deskpad starts it): a click
 * shows the volume slider with its Mute box, a double-click opens Volume Control, a right-click offers it and
 * Sounds and Multimedia, and the wheel turns the volume up or down. `deskpad-volume` alone opens Volume Control. */
#define _GNU_SOURCE
#include "volume.h"
#include "sys.h"
#include "trayicon.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STEP 5   /* (the slider's notches, and the wheel's: 5%) */

static Display *dpy;
static UiWindow *owner;   /* (never shown: it keeps the loop running, and owns the menu) */
static Sound snd;
static int tray_mode;

/* ---------- the icon ---------- */

/* Windows' speaker: the box and the cone, sound coming out of it (as many waves as it's loud, as Windows 10's);
   muted, or all the way down, a red "no" over it */
static void draw_speaker(Surface *s, int x, int y, int muted, int level)
{
	muted |= level <= 0;
	const char *name = muted ? "audio-volume-muted" : level < 34 ? "audio-volume-low" : level < 67 ? "audio-volume-medium"
	                                                                                     : "audio-volume-high";
	Picture p = icons_lookup(name, TRAYICON);
	if (p) {
		icons_draw(s, p, x, y, TRAYICON);
		return;
	}
	p = icons_lookup("audio-volume-high", TRAYICON);   /* (a theme with only the one: it, with the "no" drawn over it) */
	if (p)
		icons_draw(s, p, x, y, TRAYICON);
	else {
		const RGB body = {255, 255, 0}, edge = {0, 0, 0};
		fill(s->pm, x + 2, y + 6, 4, 5, body);
		XPoint cone[] = {{x + 6, y + 6}, {x + 10, y + 2}, {x + 10, y + 14}, {x + 6, y + 10}};
		XSetForeground(dpy, draw_gc(), pixel(body));
		dpoly(s->pm, draw_gc(), cone, 4, 1);
		XSetForeground(dpy, draw_gc(), pixel(edge));
		drect(s->pm, draw_gc(), x + 2, y + 6, 4, 4);
		XPoint outline[] = {{x + 6, y + 6}, {x + 10, y + 2}, {x + 10, y + 14}, {x + 6, y + 10}};
		dpoly(s->pm, draw_gc(), outline, 4, 0);
		if (!muted)   /* (the waves: as many as it's loud) */
			for (int k = 0; k < 2 && level > k * 50; k++)
				darc(s->pm, draw_gc(), x + 7 - k * 2, y + 5 - k * 2, 6 + k * 4, 6 + k * 4, -50 * 64, 100 * 64, 0);
	}
	if (muted) {
		const RGB red = {220, 0, 0};
		XSetForeground(dpy, draw_gc(), pixel(red));
		XSetLineAttributes(dpy, draw_gc(), 2, LineSolid, CapButt, JoinMiter);
		darc(s->pm, draw_gc(), x + 7, y + 7, 8, 8, 0, 360 * 64, 0);
		dline(s->pm, draw_gc(), x + 9, y + 9, x + 13, y + 13);
		XSetLineAttributes(dpy, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
	}
}

static void icon_draw(Surface *s)
{
	const Node *d = sound_default(&snd);
	draw_speaker(s, 0, 0, !d || d->mute, d ? d->volume : 0);
}

static int tip_value = -1;   /* (the wheel's: the volume it's turning to, shown before the server says so) */

static void icon_tip(char *t, size_t n)
{
	const Node *d = sound_default(&snd);
	if (tip_value >= 0)
		snprintf(t, n, _("Volume: %d%%"), tip_value);
	else if (!snd.connected || !d)
		snprintf(t, n, "%s", _("Volume: no sound device"));
	else if (d->mute)
		snprintf(t, n, "%s", _("Volume: muted"));
	else
		snprintf(t, n, _("Volume: %d%%"), d->volume);
}

static void tip_over(void) { tip_value = -1; }

static void icon_press(XButtonEvent *b);

static TrayIcon speaker = {
	.name = "deskpad-volume", .draw = icon_draw, .tip = icon_tip, .tip_over = tip_over, .press = icon_press,
};

/* ---------- the slider that pops up ---------- */

static UiWindow *pop;
static Widget *pop_slider, *pop_mute;

static void pop_close(void)
{
	if (!pop)
		return;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	ui_close(pop);   /* (its on_destroy forgets it) */
}

static void pop_gone(UiWindow *uw)
{
	(void)uw;
	pop = NULL;
}

static void ding(void *arg)
{
	(void)arg;
	sound_event("volume");   /* (played on the device just set: the default one) */
}

void volume_ding(void)
{
	ui_timer_cancel(ding, NULL);
	ui_timer(250, ding, NULL);
}

static void pop_slid(Widget *wd)
{
	const Node *d = sound_default(&snd);
	if (d) {
		sound_set_volume(0, d->index, wd->value, d->balance);
		volume_ding();
	}
}

static void pop_muted(Widget *wd)
{
	const Node *d = sound_default(&snd);
	if (d)
		sound_set_mute(0, d->index, wd->value);
}

static int pop_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym == XK_Escape || sym == XK_Return || sym == XK_KP_Enter) {
		pop_close();
		return 1;
	}
	return 0;
}

static void draw_pop_frame(Widget *wd, Surface *s)
{
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_WINDOW);
}

static void pop_values(void)   /* (what the server says, unless the slider's being dragged right now) */
{
	if (!pop)
		return;
	const Node *d = sound_default(&snd);
	if (!pop->dragging)
		pop_slider->value = d ? (d->volume + STEP / 2) / STEP * STEP > 100 ? 100 : (d->volume + STEP / 2) / STEP * STEP : 0;
	pop_mute->value = d && d->mute;
	pop_slider->disabled = pop_mute->disabled = !d;
	ui_redraw(pop);
}

static void pop_open(void)
{
	if (pop)
		return;
	int w = 72, h = 158, x, y;
	pop = ui_window(_("Volume"), w, h, 1);
	if (!pop)
		return;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	XChangeWindowAttributes(dpy, pop->xwin, CWOverrideRedirect, &a);
	trayicon_place(&speaker, w, h, 6, &x, &y);   /* (above the icon, as from a taskbar at the bottom) */
	XMoveWindow(dpy, pop->xwin, dpx(x), dpx(y));
	pop->on_destroy = pop_gone;
	pop->on_key = pop_key;
	ui_add(pop, UI_CUSTOM, 0, 0, w, h, "")->draw = draw_pop_frame;
	Widget *l = ui_add(pop, UI_LABEL, 4, 8, w - 8, 16, _("Volume"));
	l->value = 0;
	int lw = font_width(ui_font(0), _("Volume"), -1);
	l->x = (w - lw) / 2;
	pop_slider = ui_add(pop, UI_TRACKBAR, w / 2 - 12, 30, 30, 96, "");
	pop_slider->view = 1;
	pop_slider->min = 0, pop_slider->max = 100, pop_slider->step = STEP;
	pop_slider->on_change = pop_slid;
	int mw = font_width(ui_font(0), _("Mute"), -1) + 22;
	pop_mute = ui_add(pop, UI_CHECK, (w - mw) / 2, h - 26, mw, 18, _("Mute"));
	pop_mute->on_change = pop_muted;
	pop->focus = pop_slider;
	pop_values();
	ui_show(pop);
	XGrabPointer(dpy, pop->xwin, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	XGrabKeyboard(dpy, pop->xwin, True, GrabModeAsync, GrabModeAsync, CurrentTime);
}

/* ---------- the menu ---------- */

enum { M_MIXER = 1, M_PROPS };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id == M_MIXER)
		mixer_open();
	else if (id == M_PROPS) {
		char *argv[] = {"deskpad-control", "sounds", NULL};
		sys_spawn(argv);
	}
}

/* ---------- events ---------- */

static void icon_press(XButtonEvent *b)
{
	static Time last_press;
	const Node *d = sound_default(&snd);
	if ((b->button == Button4 || b->button == Button5) && d) {
		/* (turned quickly, the next notch goes on from the last one: the server may not have answered yet) */
		static Time last_wheel;
		int base = tip_value >= 0 && b->time - last_wheel < 1500 ? tip_value : d->volume;
		int v = b->button == Button5 ? imax(base - STEP, 0) : imax(base, imin(base + STEP, 100));   /* (louder than 100%
		                                                                       already, by another program: up leaves it so) */
		last_wheel = b->time;
		sound_set_volume(0, d->index, v, d->balance);
		volume_ding();
		tip_value = v;   /* the percentage, shown while it turns */
		trayicon_say(&speaker, NULL, 1500);
	} else if (b->button == Button1) {
		int dbl = b->time - last_press < 400;
		last_press = dbl ? 0 : b->time;
		if (dbl) {   /* (double-click: Volume Control, as sndvol32 opened) */
			pop_close();
			mixer_open();
		} else if (pop)
			pop_close();
		else
			pop_open();
	} else if (b->button == Button3) {
		pop_close();
		UiMenuItem m[] = {{.label = _("Open Volume Controls"), .id = M_MIXER, .bold = 1},
		                  {.label = _("Adjust Audio Properties"), .id = M_PROPS}};   /* (the Control Panel's Sounds and Multimedia) */
		ui_menu(owner, m, 2, b->x_root, b->y_root, menu_chosen);
	}
}

static int hook(XEvent *e)
{
	if (pop && e->type == ButtonPress && e->xbutton.window != speaker.win &&
	    (e->xbutton.window != pop->xwin || e->xbutton.x < 0 || e->xbutton.y < 0 || e->xbutton.x >= pop->w ||
	     e->xbutton.y >= pop->h)) {
		pop_close();   /* (a click anywhere else closes it, and does nothing more) */
		return 1;
	}
	return trayicon_event(&speaker, e);
}

static void sound_changed(void)
{
	sound_get(&snd);
	if (tray_mode)
		trayicon_show(&speaker, 1);
	pop_values();
	mixer_update(&snd);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	tray_mode = argc > 1 && !strcmp(argv[1], "--tray");
	ui_set_class("deskpad-volume");
	if (ui_init()) {
		fprintf(stderr, "deskpad-volume: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	if (tray_mode) {
		/* (one speaker in the tray: a second --tray goes away) */
		Atom me = XInternAtom(dpy, "_DESKPAD_VOLUME_TRAY", False);
		if (XGetSelectionOwner(dpy, me) != None)
			return 0;
		owner = ui_window("deskpad-volume", 10, 10, 1);
		if (!owner)
			return 1;
		XSetSelectionOwner(dpy, me, owner->xwin, CurrentTime);
		speaker.title = _("Volume");
		trayicon_show(&speaker, 1);
	}
	ui_event_hook(hook);
	sound_start(sound_changed);
	if (!tray_mode)
		mixer_open();
	ui_run();
	return 0;
}

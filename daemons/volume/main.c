/* deskpad-volume: `deskpad-volume --tray` puts the speaker in the taskbar's tray (Deskpad starts it): a click
 * shows the volume slider with its Mute box, a double-click opens Volume Control, a right-click offers it and
 * Sounds and Multimedia, and the wheel turns the volume up or down. `deskpad-volume` alone opens Volume Control. */
#define _GNU_SOURCE
#include "volume.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define ICON 16
#define STEP 5   /* (the slider's notches, and the wheel's: 5%) */

static Display *dpy;
static Window tray_win, root;
static Surface tray_buf;
static Atom a_tray_sel, a_opcode, a_manager, a_xembed_info;
static UiWindow *owner;   /* (never shown: it keeps the loop running, and owns the menu) */
static Sound snd;
static int tray_mode;

static void spawn(char *const argv[])
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

/* ---------- the icon ---------- */

/* Windows' speaker: the box and the cone, sound coming out of it (as many waves as it's loud, as Windows 10's);
   muted, or all the way down, a red "no" over it */
static void draw_speaker(Surface *s, int x, int y, int muted, int level)
{
	muted |= level <= 0;
	const char *name = muted ? "audio-volume-muted" : level < 34 ? "audio-volume-low" : level < 67 ? "audio-volume-medium"
	                                                                                     : "audio-volume-high";
	Picture p = icons_lookup(name, ICON);
	if (p) {
		icons_draw(s, p, x, y, ICON);
		return;
	}
	p = icons_lookup("audio-volume-high", ICON);   /* (a theme with only the one: it, with the "no" drawn over it) */
	if (p)
		icons_draw(s, p, x, y, ICON);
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

static void tray_draw(void)
{
	if (!tray_win)
		return;
	surface_ensure(&tray_buf, ICON, ICON);
	fill(tray_buf.pm, 0, 0, ICON, ICON, C_FACE);
	const Node *d = sound_default(&snd);
	draw_speaker(&tray_buf, 0, 0, !d || d->mute, d ? d->volume : 0);
	dcopy(tray_buf.pm, tray_win, draw_gc(), 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, 0);
}

/* into the tray, when there's one (else when one turns up: its MANAGER message) */
static void dock(void)
{
	Window tray = XGetSelectionOwner(dpy, a_tray_sel);
	if (!tray)
		return;
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = tray;
	e.xclient.message_type = a_opcode;
	e.xclient.format = 32;
	e.xclient.data.l[0] = CurrentTime;
	e.xclient.data.l[1] = 0;   /* SYSTEM_TRAY_REQUEST_DOCK */
	e.xclient.data.l[2] = (long)tray_win;
	XSendEvent(dpy, tray, False, NoEventMask, &e);
	XFlush(dpy);
}

static void tray_create(void)
{
	char name[64];
	snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
	a_tray_sel = XInternAtom(dpy, name, False);
	a_opcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
	a_manager = XInternAtom(dpy, "MANAGER", False);
	a_xembed_info = XInternAtom(dpy, "_XEMBED_INFO", False);
	XSetWindowAttributes a = {0};
	a.background_pixel = pixel(C_FACE);
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | EnterWindowMask | LeaveWindowMask | StructureNotifyMask;
	tray_win = XCreateWindow(dpy, root, 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, CopyFromParent, InputOutput, CopyFromParent,
	                         CWBackPixel | CWEventMask, &a);
	long info[2] = {0, 1};   /* (XEmbed version 0, mapped) */
	XChangeProperty(dpy, tray_win, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
	XClassHint ch = {"deskpad-volume", "Deskpad"};
	XSetClassHint(dpy, tray_win, &ch);
	XStoreName(dpy, tray_win, _("Volume"));
	XSelectInput(dpy, root, StructureNotifyMask);   /* (a tray coming along announces itself on the root) */
	dock();
}

/* ---------- the tooltip ---------- */

static Window tip;
static Surface tip_buf;

static void tip_timeout(void *arg);
static int tip_value = -1;   /* (the wheel's: the volume it's turning to, shown before the server says so) */

static void tip_hide(void)
{
	ui_timer_cancel(tip_timeout, NULL);
	if (tip) {
		XDestroyWindow(dpy, tip);
		surface_free(&tip_buf);
		tip = None;
	}
}

static void tip_timeout(void *arg)
{
	(void)arg;
	tip_hide();
	tip_value = -1;
}

static void tip_show(void *arg)
{
	(void)arg;
	if (tip)
		return;
	const Node *d = sound_default(&snd);
	char t[64];
	if (tip_value >= 0)
		snprintf(t, sizeof t, _("Volume: %d%%"), tip_value);
	else if (!snd.connected || !d)
		snprintf(t, sizeof t, "%s", _("Volume: no sound device"));
	else if (d->mute)
		snprintf(t, sizeof t, "%s", _("Volume: muted"));
	else
		snprintf(t, sizeof t, _("Volume: %d%%"), d->volume);
	BFont *f = ui_font(0);
	int w = font_width(f, t, -1) + 8, h = font_height(f) + 4, rx, ry;
	Window child;
	XTranslateCoordinates(dpy, tray_win, root, 0, 0, &rx, &ry, &child);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical) */
	int x = rx + ICON / 2 - w / 2, y = ry - h - 4, sw, sh;
	ui_screen_size(&sw, &sh);
	if (y < 0)
		y = ry + ICON + 4;
	if (x + w > sw)
		x = sw - w;
	if (x < 0)
		x = 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	tip = XCreateWindow(dpy, root, dpx(x), dpx(y), (unsigned)dpx(w), (unsigned)dpx(h), 0, CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWSaveUnder, &a);
	XMapRaised(dpy, tip);
	surface_ensure(&tip_buf, w, h);
	fill(tip_buf.pm, 0, 0, w, h, (RGB){255, 255, 225});   /* (Windows' tooltip yellow) */
	XSetForeground(dpy, draw_gc(), pixel(C_TEXT));
	drect(tip_buf.pm, draw_gc(), 0, 0, w - 1, h - 1);
	font_draw(f, &tip_buf, 4, 2 + font_ascent(f), C_TEXT, t, -1);
	dcopy(tip_buf.pm, tip, draw_gc(), 0, 0, w, h, 0, 0);
	XFlush(dpy);
	ui_timer(tip_value >= 0 ? 1500 : 5000, tip_timeout, NULL);
}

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
	int w = 72, h = 158, rx, ry;
	Window child;
	XTranslateCoordinates(dpy, tray_win, root, 0, 0, &rx, &ry, &child);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical) */
	pop = ui_window(_("Volume"), w, h, 1);
	if (!pop)
		return;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	XChangeWindowAttributes(dpy, pop->xwin, CWOverrideRedirect, &a);
	int sw, sh;
	ui_screen_size(&sw, &sh);
	int x = rx + ICON / 2 - w / 2, y = ry - h - 6;   /* (above the icon, as from a taskbar at the bottom) */
	if (y < 0)
		y = ry + ICON + 6;
	if (x + w > sw)
		x = sw - w - 2;
	if (x < 0)
		x = 0;
	if (y + h > sh)
		y = sh - h;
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
		spawn(argv);
	}
}

/* ---------- events ---------- */

static Time last_press;

static int hook(XEvent *e)
{
	if (pop && e->type == ButtonPress && e->xbutton.window == pop->xwin &&
	    (e->xbutton.x < 0 || e->xbutton.y < 0 || e->xbutton.x >= pop->w || e->xbutton.y >= pop->h)) {
		pop_close();   /* (a click anywhere else closes it, and does nothing more) */
		return 1;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		dock();   /* (a tray came along: the taskbar started, or restarted) */
		return 1;
	}
	if (!tray_win || e->xany.window != tray_win)
		return 0;
	switch (e->type) {
	case Expose:
		if (!e->xexpose.count)
			tray_draw();
		return 1;
	case ReparentNotify:   /* (the tray went away: we're the root's again, waiting for another) */
		if (e->xreparent.parent == root)
			XUnmapWindow(dpy, tray_win);
		return 1;
	case EnterNotify:
		ui_timer_cancel(tip_show, NULL);
		ui_timer(500, tip_show, NULL);
		return 1;
	case LeaveNotify:
		ui_timer_cancel(tip_show, NULL);
		tip_hide();
		return 1;
	case ButtonPress: {
		ui_timer_cancel(tip_show, NULL);
		tip_hide();
		const Node *d = sound_default(&snd);
		XButtonEvent *b = &e->xbutton;
		if ((b->button == Button4 || b->button == Button5) && d) {
			/* (turned quickly, the next notch goes on from the last one: the server may not have answered yet) */
			static Time last_wheel;
			int base = tip_value >= 0 && b->time - last_wheel < 1500 ? tip_value : d->volume;
			int v = base + (b->button == Button4 ? STEP : -STEP);
			v = v < 0 ? 0 : v > 100 ? 100 : v;
			last_wheel = b->time;
			sound_set_volume(0, d->index, v, d->balance);
			volume_ding();
			tip_value = v;   /* the percentage, shown while it turns */
			tip_show(NULL);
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
		return 1;
	}
	}
	return 1;
}

static void sound_changed(void)
{
	sound_get(&snd);
	tray_draw();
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
	root = DefaultRootWindow(dpy);
	if (tray_mode) {
		/* (one speaker in the tray: a second --tray goes away) */
		Atom me = XInternAtom(dpy, "_DESKPAD_VOLUME_TRAY", False);
		if (XGetSelectionOwner(dpy, me) != None)
			return 0;
		owner = ui_window("deskpad-volume", 10, 10, 1);
		if (!owner)
			return 1;
		XSetSelectionOwner(dpy, me, owner->xwin, CurrentTime);
		tray_create();
	}
	ui_event_hook(hook);
	sound_start(sound_changed);
	if (!tray_mode)
		mixer_open();
	ui_run();
	return 0;
}

/* deskpad-volume: `deskpad-volume --tray` puts the speaker in the taskbar's tray (Deskpad starts it): a click shows the
 * volumes, everything's and each program's (popup.c), a right-click offers Sounds and Multimedia, and the wheel turns the
 * volume up or down. `deskpad-volume` alone shows the volumes, from the speaker if it's there. */
#define _GNU_SOURCE
#include "volume.h"
#include "sys.h"
#include "trayicon.h"
#include "util.h"

#include <X11/Xutil.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Display *dpy;
static UiWindow *owner;   /* (never shown: it keeps the loop running, and owns the menu) */
static Sound snd;
static Atom a_tray;       /* (owned by the one with the speaker: one is enough) */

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

/* ---------- the menu ---------- */

enum { M_PROPS = 1 };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id == M_PROPS) {   /* (the Control Panel's Sounds and Multimedia) */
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
		int v = b->button == Button5 ? imax(base - VOLUME_STEP, 0) : imax(base, imin(base + VOLUME_STEP, 100));
		/* (louder than 100% already, by another program: up leaves it so) */
		last_wheel = b->time;
		sound_set_volume(0, d->index, v, d->balance);
		volume_ding();
		tip_value = v;   /* the percentage, shown while it turns */
		trayicon_say(&speaker, NULL, 1500);
	} else if (b->button == Button1) {
		int again = b->time - last_press < 400;
		last_press = b->time;
		if (!popup_there())
			popup_open(&speaker, &snd);
		else if (!again)   /* (a double-click, which opened Volume Control once, leaves it there) */
			popup_close();
	} else if (b->button == Button3) {
		popup_close();
		UiMenuItem m[] = {{.label = _("Adjust Audio Properties"), .id = M_PROPS}};
		ui_menu(owner, m, 1, b->x_root, b->y_root, menu_chosen);
	}
}

static int hook(XEvent *e)
{
	if (popup_event(e, speaker.win))
		return 1;
	if (owner && e->type == ClientMessage && e->xclient.message_type == a_tray) {   /* (deskpad-volume, started again) */
		popup_open(&speaker, &snd);
		return 1;
	}
	return trayicon_event(&speaker, e);
}

static void sound_changed(void)
{
	sound_get(&snd);
	if (owner)
		trayicon_show(&speaker, 1);
	popup_update(&snd);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	int tray = argc > 1 && !strcmp(argv[1], "--tray");
	ui_set_class("deskpad-volume");
	if (ui_init()) {
		fprintf(stderr, "deskpad-volume: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	a_tray = XInternAtom(dpy, "_DESKPAD_VOLUME_TRAY", False);
	Window there = XGetSelectionOwner(dpy, a_tray);
	if (there != None) {   /* (a second --tray goes away) */
		XClientMessageEvent m = {.type = ClientMessage, .window = there, .message_type = a_tray, .format = 32};
		if (!tray)
			XSendEvent(dpy, there, False, NoEventMask, (XEvent *)&m);
		XSync(dpy, False);
		return 0;
	}
	if (tray) {
		owner = ui_window("deskpad-volume", 10, 10, 1);
		if (!owner)
			return 1;
		XSetSelectionOwner(dpy, a_tray, owner->xwin, CurrentTime);
		speaker.title = _("Volume");
		trayicon_show(&speaker, 1);
	}
	ui_event_hook(hook);
	sound_start(sound_changed);
	if (!tray)
		popup_open(NULL, &snd);   /* (closed, it ends) */
	ui_run();
	return 0;
}

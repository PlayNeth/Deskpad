/* Power: what the Control Panel's Power Options set (deskpad.conf [power]), done by Deskpad itself.
 *   The monitor turns off after a while idle (DPMS), the computer stands by or hibernates after a while
 *   idle (unless sound is playing, or a full-screen program is in front, when that's asked for), and
 *   the power button can open the Shut Down dialog ("Ask me what to do").
 *   Keep Awake (daemons/notify/keepawake.c) holds all of that back but the button, while it's on; so do programs that
 *   ask for the screen to stay on (daemons/notify/holds.c), and those that ask for the computer alone hold back its
 *   standing by and hibernating.
 * Also ending the session as Windows did: every window asked to close first; only when they've all
 * gone does Deskpad log off, shut down or restart (a window still asking to save stops it). */
#include "deskpad.h"
#include "idle.h"
#include "util.h"

#include <X11/XF86keysym.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/dpms.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int have_dpms = -1;
static long next_check, woke, sound_checked;
static int sound;

static int sound_playing(void)   /* (a sound server that's hung isn't waited for: everything on the screen would) */
{
	FILE *p = popen("LC_ALL=C timeout 3 pactl list short sinks 2>/dev/null", "r");
	if (!p)
		return 0;
	char line[512];
	int playing = 0;
	while (fgets(line, sizeof line, p))
		playing |= strstr(line, "RUNNING") != NULL;
	pclose(p);
	return playing;
}

/* ---- Keep Awake: on while someone owns its selection (which goes with whoever that is) ---- */

static int awake, awake_event = -1;   /* (-1: not asked for yet) */
static int up;                        /* (the computer alone, by another selection: the screen does as it's set) */
static long let_go;                   /* (when that was over: its time left alone counts from then) */
static Atom a_awake, a_up;

static void awake_watch(void)
{
	int ev, err;
	if (awake_event >= 0)
		return;
	awake_event = 0;
	a_awake = XInternAtom(dpy, "_DESKPAD_KEEP_AWAKE", False);
	if (!XFixesQueryExtension(dpy, &ev, &err))
		return;
	awake_event = ev + XFixesSelectionNotify;
	a_up = XInternAtom(dpy, "_DESKPAD_KEEP_RUNNING", False);
	for (int i = 0; i < 2; i++)
		XFixesSelectSelectionInput(dpy, root, i ? a_up : a_awake, XFixesSetSelectionOwnerNotifyMask |
		                           XFixesSelectionWindowDestroyNotifyMask | XFixesSelectionClientCloseNotifyMask);
	awake = XGetSelectionOwner(dpy, a_awake) != None;   /* (on already: Deskpad was started again) */
	up = XGetSelectionOwner(dpy, a_up) != None;
}

int power_handle(XEvent *e)
{
	if (awake_event <= 0 || e->type != awake_event)
		return 0;
	if (((XFixesSelectionNotifyEvent *)e)->selection == a_up) {
		int had = up;
		up = ((XFixesSelectionNotifyEvent *)e)->owner != None;
		if (had && !up)
			let_go = now_ms();
		next_check = 0;
		return 1;
	}
	if (((XFixesSelectionNotifyEvent *)e)->selection != a_awake)
		return 0;
	int was = awake;
	awake = ((XFixesSelectionNotifyEvent *)e)->owner != None;
	if (was && !awake)   /* (the time left alone counts from now: not a dark screen, or asleep, that very moment) */
		XResetScreenSaver(dpy);
	power_apply();
	next_check = 0;
	return 1;
}

void power_apply(void)
{
	awake_watch();
	/* the X server's own screen saver off: the screen saver and the monitor's turning off are Deskpad's (its blanking
	   would turn the monitor off after 10 minutes anyway, over a screen saver that's drawing, and with some drivers
	   it doesn't come back) */
	XSetScreenSaver(dpy, 0, 0, DontPreferBlanking, AllowExposures);
	if (have_dpms < 0) {
		int ev, err;
		have_dpms = DPMSQueryExtension(dpy, &ev, &err) && DPMSCapable(dpy);
	}
	if (!have_dpms)
		return;
	if (settings.monitor_minutes > 0 && !awake) {   /* (standby and suspend too: off is off) */
		CARD16 s = (CARD16)(settings.monitor_minutes * 60 > 65535 ? 65535 : settings.monitor_minutes * 60);
		DPMSSetTimeouts(dpy, s, s, s);
		DPMSEnable(dpy);
	} else
		DPMSDisable(dpy);
}

/* ---- ending the session: the windows closed first ---- */

static char ending[16];    /* what's waiting for the windows to go ("" none) */
static long ending_since;
static int ending_sound;   /* (its sound's player: the session ends when it's done, 6 s at most) */

void power_end_session(const char *what)
{
	if (strcmp(what, "logoff") && strcmp(what, "poweroff") && strcmp(what, "reboot"))
		return;
	if (!*ending)
		ending_sound = sound_event_child(!strcmp(what, "logoff") ? "logout" : "shutdown");
	snprintf(ending, sizeof ending, "%s", what);
	ending_since = now_ms();
	folders_ending(1);   /* (those open now: before they're closed) */
	for (Client *c = clients, *nx; c; c = nx) {   /* (closing may take a client away: the next one first) */
		nx = c->next;
		client_close(c);
	}
}

static void session_tick(void)
{
	if (!*ending)
		return;
	if (clients) {
		if (now_ms() - ending_since > 20000) {   /* (one's still there, asking to save, say: it's the user's call) */
			fprintf(stderr, "deskpad: a window didn't close; not ending the session\n");
			*ending = 0;
			folders_ending(0);
		}
		return;
	}
	if (ending_sound > 0 && kill(ending_sound, 0) == 0 && now_ms() - ending_since < 6000)
		return;   /* (the sound to its end, as Windows waited for its "Exit Windows") */
	ending_sound = 0;
	if (!strcmp(ending, "logoff"))
		running = 0;
	else
		spawn(!strcmp(ending, "poweroff") ? "exec " DESKPAD_LIBDIR "/deskpad-session poweroff"
		                                  : "exec " DESKPAD_LIBDIR "/deskpad-session reboot");
	*ending = 0;   /* (if logind says no, the session goes on) */
	if (running)
		folders_shutting_down();
}

int power_ending(void)
{
	return *ending != 0;
}

/* ---- the idle checks: every few seconds ---- */

/* the screen saver: deskpad-lock --saver, once each time the computer's been left alone long enough (not over a
   full-screen program: a film, a game) */
static void saver_tick(int on, long idle)
{
	static int started;
	if (!on || idle < settings.saver_minutes * 60000L) {
		started = 0;
		return;
	}
	if (started || (active && active->fullscreen) || strspn(settings.saver, "abcdefghijklmnopqrstuvwxyz") != strlen(settings.saver))
		return;
	started = 1;
	char cmd[64];
	snprintf(cmd, sizeof cmd, "exec deskpad-lock --saver %s", settings.saver);
	spawn(cmd);
}

int power_tick(void)
{
	long now = now_ms();
	if (*ending) {
		session_tick();
		return 250;
	}
	if (now < next_check)
		return (int)(next_check - now);
	next_check = now + 5000;
	int standby = settings.standby_minutes, hib = settings.hibernate_minutes;
	if (awake || up)
		standby = hib = 0;
	int saver = !awake && *settings.saver && strcmp(settings.saver, "none");
	if (!standby && !hib && !saver) {   /* (none of it's asked for: looked at again when something happens, the settings read say) */
		next_check = 0;
		return -1;
	}
	long idle = idle_ms(dpy);
	saver_tick(saver, idle);
	if (!standby && !hib)
		return 5000;
	if (let_go && now - let_go < idle)
		idle = now - let_go;
	const char *what = NULL;
	if (hib && idle >= hib * 60000L && (!standby || hib <= standby))
		what = "hibernate";
	else if (standby && idle >= standby * 60000L)
		what = "suspend";
	if (!what || now - woke < 120000)   /* (just woken up: not straight back to sleep) */
		return 5000;
	if (settings.not_while_fullscreen && active && active->fullscreen)
		return 5000;
	if (settings.not_while_sound) {
		if (now - sound_checked >= 20000) {
			sound_checked = now;
			sound = sound_playing();
		}
		if (sound)
			return 5000;
	}
	woke = now;
	char cmd[sizeof DESKPAD_LIBDIR + 64];
	snprintf(cmd, sizeof cmd, "exec %s/deskpad-session %s%s", DESKPAD_LIBDIR, what, settings.lock_on_sleep ? " --lock" : "");
	spawn(cmd);
	return 5000;
}

/* the power button, when it's to ask (logind leaves it alone then): the Shut Down dialog */
void power_grab_keys(void)
{
	KeyCode code = XKeysymToKeycode(dpy, XF86XK_PowerOff);
	if (!code)
		return;
	XUngrabKey(dpy, code, AnyModifier, root);
	if (settings.power_button_ask)
		XGrabKey(dpy, code, AnyModifier, root, True, GrabModeAsync, GrabModeAsync);
}

int power_key(KeySym k)
{
	if (k != XF86XK_PowerOff || !settings.power_button_ask)
		return 0;
	spawn("exec deskpad-control shutdown");
	return 1;
}

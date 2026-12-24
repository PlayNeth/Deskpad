/* Accessibility Options' keyboard and mouse aids, through the X server's own AccessX (XKB): StickyKeys (Shift, Ctrl,
 * Alt and the Windows key stay down after they're let go, until the next key; pressed twice, they lock), FilterKeys
 * (keys bounced or brushed are ignored: BounceKeys, or SlowKeys, a key held a moment before it counts), MouseKeys
 * (the numeric keypad moves the pointer), and ToggleKeys (a high tone when Caps, Num or Scroll Lock goes on, a low
 * one when it goes off), which X hasn't got, so Deskpad plays it. deskpad.conf [accessibility]; set at every login
 * and when the Control Panel applies. Shift pressed five times (or held for eight seconds) turns StickyKeys (or
 * SlowKeys) on or off, as Windows' shortcut did, when "use shortcut" is on (it isn't unless it's asked for: Shift is held as long
 * in Paint, or in a game); and turning one on that way is asked about first, as there, for a keyboard that no longer types
 * is hard to tell from a broken one. */
#include "deskpad.h"
#include "config.h"

#include <X11/XKBlib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int xkb_event = -1;
static int toggle_keys;
static unsigned aids;   /* (of StickyKeys and SlowKeys, those that are on) */
static unsigned last_leds;

/* the two tones, written once as WAV files in the cache */
static void tone_file(int high, char *out, size_t n)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char dir[900];
	if (cache && *cache)
		snprintf(dir, sizeof dir, "%s/deskpad", cache);
	else
		snprintf(dir, sizeof dir, "%s/.cache/deskpad", home ? home : "/tmp");
	snprintf(out, n, "%s/toggle-%s.wav", dir, high ? "on" : "off");
	struct stat st;
	if (stat(out, &st) == 0)
		return;
	config_make_dirs(dir, 0755, 0755);
	FILE *f = fopen(out, "wb");
	if (!f)
		return;
	enum { RATE = 22050, LEN = RATE * 12 / 100 };   /* (an eighth of a second, gently in and out) */
	uint32_t data = LEN * 2, riff = 36 + data, sixteen = 16, rate = RATE, bps = RATE * 2;
	uint16_t pcm = 1, mono = 1, align = 2, bits = 16;
	fwrite("RIFF", 1, 4, f), fwrite(&riff, 4, 1, f), fwrite("WAVEfmt ", 1, 8, f);
	fwrite(&sixteen, 4, 1, f), fwrite(&pcm, 2, 1, f), fwrite(&mono, 2, 1, f), fwrite(&rate, 4, 1, f);
	fwrite(&bps, 4, 1, f), fwrite(&align, 2, 1, f), fwrite(&bits, 2, 1, f), fwrite("data", 1, 4, f);
	fwrite(&data, 4, 1, f);
	double hz = high ? 1320 : 660;
	for (int i = 0; i < LEN; i++) {
		double env = i < 400 ? i / 400.0 : i > LEN - 600 ? (LEN - i) / 600.0 : 1;
		int16_t v = (int16_t)(sin(2 * M_PI * hz * i / RATE) * 9000 * env);
		fwrite(&v, 2, 1, f);
	}
	fclose(f);
}

void access_apply(void)
{
	if (xkb_event == -2)
		return;
	if (xkb_event < 0) {
		int op, err, maj = XkbMajorVersion, min = XkbMinorVersion;
		if (!XkbQueryExtension(dpy, &op, &xkb_event, &err, &maj, &min)) {
			xkb_event = -2;
			return;
		}
	}
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int sticky = config_bool(c, "accessibility", "sticky_keys", 0),
	    sticky_lock = config_bool(c, "accessibility", "sticky_lock", 1),
	    filter = config_bool(c, "accessibility", "filter_keys", 0),
	    slow = !strcmp(config_get(c, "accessibility", "filter_mode", "bounce"), "slow"),
	    filter_ms = config_int(c, "accessibility", "filter_delay", 300),
	    mouse = config_bool(c, "accessibility", "mouse_keys", 0),
	    mouse_speed = config_int(c, "accessibility", "mouse_speed", 2),   /* (1 slow - 4 fast) */
	    shortcut = config_bool(c, "accessibility", "shortcuts", 0);
	toggle_keys = config_bool(c, "accessibility", "toggle_keys", 0);
	config_free(c);
	if (filter_ms < 50 || filter_ms > 2000)
		filter_ms = 300;
	if (mouse_speed < 1 || mouse_speed > 4)
		mouse_speed = 2;

	XkbDescPtr xkb = XkbGetMap(dpy, 0, XkbUseCoreKbd);
	if (!xkb)
		return;
	if (XkbGetControls(dpy, XkbAllControlsMask, xkb) == Success && xkb->ctrls) {
		XkbControlsPtr k = xkb->ctrls;
		unsigned on = 0, all = XkbStickyKeysMask | XkbSlowKeysMask | XkbBounceKeysMask | XkbMouseKeysMask |
		                       XkbMouseKeysAccelMask | XkbAccessXKeysMask | XkbAccessXFeedbackMask |
		                       XkbAccessXTimeoutMask;   /* (the timeout left off: X turns the aids off after a while
		                                                   without the keyboard otherwise) */
		if (sticky)
			on |= XkbStickyKeysMask;
		if (filter)
			on |= slow ? XkbSlowKeysMask : XkbBounceKeysMask;
		if (mouse)
			on |= XkbMouseKeysMask | XkbMouseKeysAccelMask;
		if (shortcut)
			on |= XkbAccessXKeysMask;
		on |= XkbAccessXFeedbackMask;   /* (the server's own clicks when a feature goes on or off by its shortcut) */
		k->enabled_ctrls = (k->enabled_ctrls & ~all) | on;
		aids = on & (XkbStickyKeysMask | XkbSlowKeysMask);
		k->ax_options = (unsigned short)((k->ax_options & ~(XkbAX_LatchToLockMask | XkbAX_TwoKeysMask)) |
		                                 (sticky_lock ? XkbAX_LatchToLockMask : 0) | XkbAX_TwoKeysMask |
		                                 XkbAX_FeatureFBMask | XkbAX_StickyKeysFBMask);
		k->slow_keys_delay = (unsigned short)filter_ms;
		k->debounce_delay = (unsigned short)filter_ms;
		static const int max_speed[] = {0, 6, 12, 20, 32}, time_to_max[] = {0, 60, 40, 30, 20};
		k->mk_delay = 160, k->mk_interval = 40, k->mk_max_speed = (unsigned short)max_speed[mouse_speed];
		k->mk_time_to_max = (unsigned short)time_to_max[mouse_speed], k->mk_curve = 0;
		XkbSetControls(dpy, XkbStickyKeysMask | XkbSlowKeysMask | XkbBounceKeysMask | XkbMouseKeysMask |
		               XkbMouseKeysAccelMask | XkbAccessXKeysMask | XkbAccessXFeedbackMask | XkbControlsEnabledMask, xkb);
	}
	XkbFreeKeyboard(xkb, 0, True);
	XkbSelectEvents(dpy, XkbUseCoreKbd, XkbIndicatorStateNotifyMask, toggle_keys ? XkbIndicatorStateNotifyMask : 0);
	XkbSelectEvents(dpy, XkbUseCoreKbd, XkbControlsNotifyMask, shortcut ? XkbControlsNotifyMask : 0);
	XkbGetIndicatorState(dpy, XkbUseCoreKbd, &last_leds);
}

/* StickyKeys or SlowKeys went on or off: on, by Shift, it's off again till it's been asked about */
static void controls_changed(const XkbControlsNotifyEvent *n)
{
	unsigned now = n->enabled_ctrls & (XkbStickyKeysMask | XkbSlowKeysMask), more = now & ~aids;
	if (more && n->keycode) {
		XkbChangeEnabledControls(dpy, XkbUseCoreKbd, more, 0);
		if (active && active->fullscreen)   /* (a game, where Shift's for running: not meant, nor asked about over it) */
			return;
		spawn(more & XkbSlowKeysMask ? "exec deskpad-control access-ask slow" : "exec deskpad-control access-ask sticky");
		return;
	}
	aids = now;
}

/* ToggleKeys: a lock key's light changed */
int access_handle(XEvent *e)
{
	if (xkb_event >= 0 && e->type == xkb_event && ((XkbEvent *)e)->any.xkb_type == XkbControlsNotify) {
		controls_changed((XkbControlsNotifyEvent *)e);
		return 1;
	}
	if (xkb_event < 0 || e->type != xkb_event || ((XkbEvent *)e)->any.xkb_type != XkbIndicatorStateNotify)
		return 0;
	XkbIndicatorNotifyEvent *n = (XkbIndicatorNotifyEvent *)e;
	unsigned changed = n->state ^ last_leds;
	last_leds = n->state;
	if (toggle_keys && changed) {
		char f[1100];
		tone_file((n->state & changed) != 0, f, sizeof f);
		sound_play_file(f);
	}
	return 1;
}

/* Mice, touchpads and keyboards: see input.h */
#define _GNU_SOURCE
#include "input.h"
#include "config.h"
#include "pads.h"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

const char *const input_profiles[3] = {"adaptive", "flat", "custom"};
const char *const input_scrolls[3] = {"twofinger", "edge", "button"};
const char *const input_clicks[2] = {"buttonareas", "clickfinger"};

static int has_xi2(Display *d)
{
	int op, ev, err, major = 2, minor = 0;
	return XQueryExtension(d, "XInputExtension", &op, &ev, &err) && XIQueryVersion(d, &major, &minor) == Success;
}

int input_devices(Display *d, InputDev *out, int max)
{
	if (!has_xi2(d))
		return -1;
	int n, count = 0;
	XIDeviceInfo *info = XIQueryDevice(d, XIAllDevices, &n);
	if (!info)
		return 0;
	for (int i = 0; i < n && count < max; i++) {
		const XIDeviceInfo *x = &info[i];
		if ((x->use != XISlavePointer && x->use != XISlaveKeyboard && x->use != XIFloatingSlave) || !x->enabled ||
		    strstr(x->name, "XTEST"))
			continue;
		InputDev *o = &out[count];
		memset(o, 0, sizeof *o);
		o->id = x->deviceid;
		snprintf(o->name, sizeof o->name, "%s", x->name);
		o->keyboard = x->use == XISlaveKeyboard;
		if (x->use == XIFloatingSlave)   /* (detached: by its classes) */
			for (int k = 0; k < x->num_classes; k++)
				o->keyboard |= x->classes[k]->type == XIKeyClass;
		double v;
		o->libinput = input_prop_get(d, o->id, "libinput Send Events Mode Enabled", &v, 1) >= 0;
		o->touchpad = !o->keyboard && input_prop_get(d, o->id, "libinput Tapping Enabled", &v, 1) >= 0;
		count++;
	}
	XIFreeDeviceInfo(info);
	return count;
}

static Atom float_atom(Display *d)
{
	return XInternAtom(d, "FLOAT", False);
}

int input_prop_get(Display *d, int dev, const char *prop, double *vals, int max)
{
	Atom a = XInternAtom(d, prop, True), type;
	if (a == None)
		return -1;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XIGetProperty(d, dev, a, 0, 64, False, AnyPropertyType, &type, &fmt, &n, &after, &data) != Success)
		return -1;
	if (type == None) {
		if (data)
			XFree(data);
		return -1;
	}
	int count = 0;
	for (unsigned long i = 0; i < n && count < max; i++) {   /* (XInput 2 keeps a format's own sizes) */
		if (fmt == 8)
			vals[count++] = data[i];
		else if (fmt == 16)
			vals[count++] = ((int16_t *)data)[i];
		else if (type == float_atom(d)) {
			float f;
			memcpy(&f, data + i * 4, 4);
			vals[count++] = f;
		} else
			vals[count++] = ((int32_t *)data)[i];
	}
	XFree(data);
	return count;
}

int input_prop_set(Display *d, int dev, const char *prop, const double *vals, int n)
{
	Atom a = XInternAtom(d, prop, True), type;
	if (a == None || n <= 0 || n > 16)
		return -1;
	int fmt;
	unsigned long have, after;
	unsigned char *data = NULL;
	if (XIGetProperty(d, dev, a, 0, 0, False, AnyPropertyType, &type, &fmt, &have, &after, &data) != Success)
		return -1;
	if (data)
		XFree(data);
	if (type == None)
		return -1;
	unsigned char b8[16];
	int16_t b16[16];
	uint32_t b32[16];
	unsigned char *out = b8;
	for (int i = 0; i < n; i++) {
		if (fmt == 8)
			b8[i] = (unsigned char)vals[i];
		else if (fmt == 16)
			b16[i] = (int16_t)vals[i];
		else if (type == float_atom(d)) {
			float f = (float)vals[i];
			memcpy(&b32[i], &f, 4);
		} else
			b32[i] = (uint32_t)(int32_t)vals[i];
	}
	if (fmt == 16)
		out = (unsigned char *)b16;
	else if (fmt == 32)
		out = (unsigned char *)b32;
	XIChangeProperty(d, dev, a, type, fmt, PropModeReplace, out, n);
	return 0;
}

/* ---------- the saved settings, put back ---------- */

/* one value; set only when it differs (each change is a round of the driver's) */
static void put(Display *d, int dev, const char *prop, double v)
{
	double now;
	if (input_prop_get(d, dev, prop, &now, 1) == 1 && now != v)
		input_prop_set(d, dev, prop, &v, 1);
}

static void put_bool(Display *d, int dev, const char *prop, const Config *c, const char *sec, const char *key)
{
	if (config_get(c, sec, key, NULL))
		put(d, dev, prop, config_bool(c, sec, key, 0));
}

/* a one-hot list (libinput's choices): the named one on, if the device offers it ("none": all off) */
static void put_choice(Display *d, int dev, const char *prop, const char *avail_prop, const char *const *names, int nn,
                       const char *want)
{
	double now[8], avail[8];
	int n = input_prop_get(d, dev, prop, now, 8), na = input_prop_get(d, dev, avail_prop, avail, 8);
	if (n <= 0 || !want)
		return;
	double v[8] = {0};
	int found = !strcmp(want, "none"), same = 1;
	for (int i = 0; i < n && i < nn; i++)
		if (!strcmp(names[i], want) && (i >= na || avail[i])) {
			v[i] = 1;
			found = 1;
		}
	if (!found)   /* (a choice this device hasn't got: left as it is) */
		return;
	for (int i = 0; i < n; i++)
		same &= now[i] == v[i];
	if (!same)
		input_prop_set(d, dev, prop, v, n);
}

static void apply_pointer(Display *d, const InputDev *x, const Config *c)
{
	const char *sec = x->touchpad ? "touchpad" : "mouse", *s;
	put_bool(d, x->id, "libinput Left Handed Enabled", c, "mouse", "left_handed");   /* (the buttons: both) */
	if ((s = config_get(c, sec, "speed", NULL))) {
		double v = atof(s);
		put(d, x->id, "libinput Accel Speed", v < -1 ? -1 : v > 1 ? 1 : v);
	}
	double now;
	s = config_get(c, sec, "acceleration", NULL);
	if (!s && !x->touchpad && input_prop_get(d, x->id, "libinput Accel Profile Enabled", &now, 1) == 1 && now)
		s = "flat";   /* (libinput's own is adaptive: a mouse's is off unless it's asked for. One set up with its own curve keeps it) */
	put_choice(d, x->id, "libinput Accel Profile Enabled", "libinput Accel Profiles Available", input_profiles, 3, s);
	put_bool(d, x->id, "libinput Natural Scrolling Enabled", c, sec, "natural_scroll");
	if (!x->touchpad) {
		put_bool(d, x->id, "libinput Middle Emulation Enabled", c, sec, "middle_emulation");
		return;
	}
	put_bool(d, x->id, "libinput Tapping Enabled", c, sec, "tapping");
	put_bool(d, x->id, "libinput Tapping Drag Enabled", c, sec, "tap_drag");
	put_bool(d, x->id, "libinput Tapping Drag Lock Enabled", c, sec, "tap_drag_lock");
	put_bool(d, x->id, "libinput Disable While Typing Enabled", c, sec, "disable_while_typing");
	put_choice(d, x->id, "libinput Scroll Method Enabled", "libinput Scroll Methods Available", input_scrolls, 3,
	           config_get(c, sec, "scroll_method", NULL));
	put_choice(d, x->id, "libinput Click Method Enabled", "libinput Click Methods Available", input_clicks, 2,
	           config_get(c, sec, "click_method", NULL));
}

/* A DualShock 4's or DualSense's touchpad, which the X server takes for any touchpad: off while Deskpad looks after the
 * controllers and it isn't to move the pointer (controllers.conf [service] enabled, touchpad_mouse). The device keeps
 * a mark of that, so what someone else turned off isn't turned on. Whatever games see: they read it from the kernel. */
static void apply_pads(Display *d)
{
	char path[1024];
	config_path(path, sizeof path, "controllers.conf");
	Config *c = config_load(path);
	double off = config_bool(c, "service", "enabled", 0) && !config_bool(c, "service", "touchpad_mouse", 0), on = !off;
	config_free(c);
	Atom mark = XInternAtom(d, "Deskpad Touchpad Off", False);
	int n;
	XIDeviceInfo *all = has_xi2(d) ? XIQueryDevice(d, XIAllDevices, &n) : NULL;
	for (int i = 0; all && i < n; i++) {
		int id = all[i].deviceid;
		double made[2], v;
		if ((all[i].use != XISlavePointer && all[i].use != XIFloatingSlave) ||
		    input_prop_get(d, id, "Device Product ID", made, 2) != 2 || !pads_playstation((unsigned)made[0], (unsigned)made[1]) ||
		    input_prop_get(d, id, "libinput Tapping Enabled", &v, 1) < 1)
			continue;
		int ours = input_prop_get(d, id, "Deskpad Touchpad Off", &v, 1) == 1;
		if (off && all[i].enabled) {
			unsigned char one = 1;
			XIChangeProperty(d, id, mark, XA_INTEGER, 8, PropModeReplace, &one, 1);
			input_prop_set(d, id, "Device Enabled", &on, 1);
		} else if (!off && ours) {
			XIDeleteProperty(d, id, mark);
			input_prop_set(d, id, "Device Enabled", &on, 1);
		}
	}
	if (all)
		XIFreeDeviceInfo(all);
}

static void run_setxkbmap(const Config *c)
{
	const char *layouts = config_get(c, "keyboard", "layouts", NULL);
	if (!layouts || !*layouts)
		return;
	char opts[512], *argv[48];
	int n = 0;
	snprintf(opts, sizeof opts, "%s", config_get(c, "keyboard", "options", ""));
	argv[n++] = "setxkbmap";
	argv[n++] = "-layout";
	argv[n++] = (char *)layouts;
	argv[n++] = "-variant";
	argv[n++] = (char *)config_get(c, "keyboard", "variants", "");
	argv[n++] = "-option";   /* (an empty one first: setxkbmap adds to the options there otherwise) */
	argv[n++] = "";
	for (char *save, *o = strtok_r(opts, ",", &save); o && n < 46; o = strtok_r(NULL, ",", &save)) {
		argv[n++] = "-option";
		argv[n++] = o;
	}
	argv[n] = NULL;
	struct sigaction sa = {.sa_handler = SIG_DFL}, old;
	sigemptyset(&sa.sa_mask);
	int restored = sigaction(SIGCHLD, &sa, &old) == 0;
	pid_t p = fork();   /* (waited for: the layout is in place when this returns) */
	if (p == 0) {
		int null = open("/dev/null", O_WRONLY);
		if (null >= 0) {
			dup2(null, 1);
			dup2(null, 2);
			if (null > 2)
				close(null);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
	if (restored)
		sigaction(SIGCHLD, &old, NULL);
}

void input_apply(Display *d, int force_layouts)
{
	static char last[1024];   /* (the layouts last set: setxkbmap again only when they change) */
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	apply_pads(d);   /* (first: one turned on again gets its settings) */
	InputDev devs[INPUT_MAX];
	int n = input_devices(d, devs, INPUT_MAX);
	for (int i = 0; i < n; i++)
		if (!devs[i].keyboard && devs[i].libinput)
			apply_pointer(d, &devs[i], c);
	const char *dl = config_get(c, "keyboard", "repeat_delay", NULL), *rt = config_get(c, "keyboard", "repeat_rate", NULL);
	if (dl || rt) {
		unsigned delay = 660, interval = 40;
		XkbGetAutoRepeatRate(d, XkbUseCoreKbd, &delay, &interval);
		if (dl && atoi(dl) >= 100 && atoi(dl) <= 2000)
			delay = (unsigned)atoi(dl);
		if (rt && atoi(rt) >= 1 && atoi(rt) <= 100)
			interval = 1000u / (unsigned)atoi(rt);
		XAutoRepeatOn(d);
		XkbSetAutoRepeatRate(d, XkbUseCoreKbd, delay, interval);
	}
	char now[1024];
	snprintf(now, sizeof now, "%.300s|%.300s|%.300s", config_get(c, "keyboard", "layouts", ""),
	         config_get(c, "keyboard", "variants", ""), config_get(c, "keyboard", "options", ""));
	if (force_layouts || strcmp(now, last)) {
		XSync(d, False);
		run_setxkbmap(c);
		snprintf(last, sizeof last, "%s", now);
	}
	XFlush(d);
	config_free(c);
}

/* ---------- plugging in ---------- */

static int xi_opcode;

int input_watch(Display *d)
{
	int ev, err;
	if (!XQueryExtension(d, "XInputExtension", &xi_opcode, &ev, &err) || !has_xi2(d))
		return xi_opcode = 0;
	unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
	XISetMask(bits, XI_HierarchyChanged);
	XIEventMask m = {XIAllDevices, sizeof bits, bits};
	XISelectEvents(d, DefaultRootWindow(d), &m, 1);
	return xi_opcode;
}

/* every key pressed, whichever window it goes to (raw events, from the master keyboards): for Deskpad to know
 * that someone is typing. input_typed(): the key's code when an event is one, else 0. */
void input_watch_keys(Display *d)
{
	if (!xi_opcode)
		return;
	unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
	XISetMask(bits, XI_RawKeyPress);
	XIEventMask m = {XIAllMasterDevices, sizeof bits, bits};
	XISelectEvents(d, DefaultRootWindow(d), &m, 1);
}

int input_typed(Display *d, XEvent *e)
{
	if (!xi_opcode || e->type != GenericEvent || e->xcookie.extension != xi_opcode || e->xcookie.evtype != XI_RawKeyPress ||
	    !XGetEventData(d, &e->xcookie))
		return 0;
	int code = ((XIRawEvent *)e->xcookie.data)->detail;
	XFreeEventData(d, &e->xcookie);
	return code;
}

int input_added(Display *d, XEvent *e)
{
	if (!xi_opcode || e->type != GenericEvent || e->xcookie.extension != xi_opcode || !XGetEventData(d, &e->xcookie))
		return 0;
	int added = e->xcookie.evtype == XI_HierarchyChanged &&
	            (((XIHierarchyEvent *)e->xcookie.data)->flags & (XISlaveAdded | XISlaveAttached | XIDeviceEnabled));
	XFreeEventData(d, &e->xcookie);
	return added;
}

/* ---------- the double-click ---------- */

static int double_click = -1, cursor_blink = -1;

static void load_times(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	double_click = config_int(c, "mouse", "double_click", 500);
	if (double_click < 100 || double_click > 2000)
		double_click = 500;
	cursor_blink = config_int(c, "keyboard", "cursor_blink", 1060);   /* (Windows': half a second on, half off) */
	if (cursor_blink > 0 && cursor_blink < 200)
		cursor_blink = 200;
	if (cursor_blink < 0)
		cursor_blink = 0;
	config_free(c);
}

int input_double_click(void)
{
	if (double_click < 0)
		load_times();
	return double_click;
}

int input_cursor_blink(void)
{
	if (cursor_blink < 0)
		load_times();
	return cursor_blink;
}

int input_middle_paste(void)   /* (seldom asked: read each time, so a change is seen by what's running) */
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int on = config_bool(c, "mouse", "middle_paste", 0);
	config_free(c);
	return on;
}

void input_reload(void)
{
	double_click = cursor_blink = -1;
}

/* ---------- what's typed ---------- */

XIC im_context(XIM im, Window win)
{
	return XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, win, XNFocusWindow, win, NULL);
}

void im_spot(XIC ic, int x, int y)
{
	XPoint p = {(short)x, (short)y};
	XVaNestedList at = XVaCreateNestedList(0, XNSpotLocation, &p, NULL);
	if (!at)
		return;
	XSetICValues(ic, XNPreeditAttributes, at, NULL);
	XFree(at);
}

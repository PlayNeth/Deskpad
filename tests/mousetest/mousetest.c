/* What a mouse and a touchpad are set to: Xvfb's own mouse, given the properties libinput's driver gives them, and
 * the settings put on it (input_apply) with this and that in deskpad.conf; and whether a PlayStation controller's
 * touchpad moves the pointer, by controllers.conf. Prints problems only. */
#include "input.h"

#include <stdint.h>
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static Display *d;
static int dev = -1, problems;

static void give(const char *prop, int a, int b, int c, int n)
{
	unsigned char v[3] = {(unsigned char)a, (unsigned char)b, (unsigned char)c};
	XIChangeProperty(d, dev, XInternAtom(d, prop, False), XA_INTEGER, 8, PropModeReplace, v, n);
}

/* the acceleration it has (adaptive, flat, its own), the settings, and which it should have then */
static void is(const char *what, int had, const char *conf, int wants)
{
	char path[4096];
	double v[3] = {0};
	snprintf(path, sizeof path, "%s/deskpad/deskpad.conf", getenv("XDG_CONFIG_HOME"));
	FILE *f = fopen(path, "w");
	if (f)
		fputs(conf, f), fclose(f);
	give("libinput Accel Profile Enabled", had == 0, had == 1, had == 2, 3);
	input_apply(d, 0), XSync(d, False);
	if (input_prop_get(d, dev, "libinput Accel Profile Enabled", v, 3) != 3 || v[wants] != 1 || v[0] + v[1] + v[2] != 1)
		printf("%s: %g %g %g, not %s\n", what, v[0], v[1], v[2], input_profiles[wants]), problems++;
}

static int on(void)
{
	double v = -1;
	input_prop_get(d, dev, "Device Enabled", &v, 1);
	return v == 1;
}

/* the device's numbers, whether it's on, the controllers' settings (NULL: as they were), and whether it should be on then */
static void pad(const char *what, unsigned vendor, unsigned product, int was, const char *conf, int wants)
{
	char path[4096];
	int32_t made[2] = {(int32_t)vendor, (int32_t)product};
	double w = was;
	snprintf(path, sizeof path, "%s/deskpad/controllers.conf", getenv("XDG_CONFIG_HOME"));
	FILE *f = conf ? fopen(path, "w") : NULL;
	if (f)
		fputs(conf, f), fclose(f);
	XIChangeProperty(d, dev, XInternAtom(d, "Device Product ID", False), XA_INTEGER, 32, PropModeReplace, (unsigned char *)made, 2);
	if (was >= 0)
		input_prop_set(d, dev, "Device Enabled", &w, 1);
	input_apply(d, 0), XSync(d, False);
	if (on() != wants)
		printf("%s: it's %s\n", what, on() ? "on" : "off"), problems++;
}

int main(void)
{
	char dir[4096];
	int n;
	if (!getenv("XDG_CONFIG_HOME") || !(d = XOpenDisplay(NULL)))
		return puts("no display, or no folder for the settings"), 1;
	snprintf(dir, sizeof dir, "%s/deskpad", getenv("XDG_CONFIG_HOME")), mkdir(dir, 0700);
	XIDeviceInfo *all = XIQueryDevice(d, XIAllDevices, &n);
	for (int i = 0; i < n; i++)
		if (all[i].use == XISlavePointer && !strstr(all[i].name, "XTEST"))
			dev = all[i].deviceid;
	XIFreeDeviceInfo(all);
	if (dev < 0)
		return puts("the X server has no mouse"), 1;
	give("libinput Send Events Mode Enabled", 0, 0, 0, 2);
	give("libinput Accel Profiles Available", 1, 1, 1, 3);
	is("a mouse, nothing said", 0, "", 1);
	is("a mouse that was flat", 1, "", 1);
	is("a mouse with a curve of its own", 2, "", 2);
	is("a mouse, acceleration on", 1, "[mouse]\nacceleration = adaptive\n", 0);
	is("a mouse, acceleration off", 0, "[mouse]\nacceleration = flat\n", 1);
	is("a mouse, the touchpad's on", 0, "[touchpad]\nacceleration = adaptive\n", 1);
	give("libinput Accel Profiles Available", 1, 0, 0, 3);
	is("a mouse that can't be flat", 0, "", 0);
	give("libinput Accel Profiles Available", 1, 1, 1, 3);
	give("libinput Tapping Enabled", 0, 0, 0, 1);   /* (what only touchpads have) */
	is("a touchpad, nothing said", 0, "", 0);
	is("a touchpad, acceleration off", 0, "[touchpad]\nacceleration = flat\n", 1);
#define ON "[service]\nenabled = 1\n"
	pad("a DualShock 4's touchpad, the service off", 0x054c, 0x09cc, 1, "", 1);
	pad("the service on", 0x054c, 0x09cc, -1, ON, 0);
	pad("again, as at any change", 0x054c, 0x09cc, -1, NULL, 0);
	pad("it's to move the pointer", 0x054c, 0x09cc, -1, ON "touchpad_mouse = 1\n", 1);
	pad("games see the controller as it is", 0x054c, 0x09cc, -1, ON "emulate = off\n", 0);
	pad("the service turned off again", 0x054c, 0x09cc, -1, "", 1);
	pad("turned off by someone else, the service off", 0x054c, 0x09cc, 0, "", 0);
	pad("a DualSense's", 0x054c, 0x0ce6, 1, ON, 0);
	pad("a DualSense's, to move the pointer", 0x054c, 0x0ce6, -1, ON "touchpad_mouse = 1\n", 1);
	pad("a laptop's touchpad", 0x06cb, 0x09cc, 1, ON, 1);
	return problems != 0;
}

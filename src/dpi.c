/* Each display's DPI (deskpad.conf [display] dpi.OUTPUT, set in Display Properties > Settings): XLibre's "DPI"
 * output property (96 is 100%, 144 150%, 192 200%), set again at each login and when a display is plugged in,
 * for the programs that read it; and the main display's, for the rest: Xft/DPI in XSETTINGS (GTK) and Xft.dpi in
 * the resource database (Qt, Xft programs), which scale their text to it. Another program setting a display's
 * property (xrandr --set DPI) is followed. Without the property (X.Org), [display] dpi is the one for all. */
#include "deskpad.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int rr_event = -1;
static Atom a_dpi;
static int published;   /* (the DPI given to programs; 0: none of Deskpad's) */

/* an output's DPI property (0: it has none) */
static int output_dpi(RROutput o)
{
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	int v = 0;
	if (XRRGetOutputProperty(dpy, o, a_dpi, 0, 1, False, False, AnyPropertyType, &type, &fmt, &n, &after, &data) ==
	        Success && data && n == 1 && fmt == 32 && type == XA_INTEGER)
		v = (int)*(long *)data;
	if (data)
		XFree(data);
	return v;
}

static int saved_dpi(Config *c, const char *output)
{
	char key[96];
	snprintf(key, sizeof key, "dpi.%.80s", output);
	int v = config_int(c, "display", key, 0);
	return v >= 48 && v <= 960 ? v : 0;
}

/* a line of the resource database (what xrdb loads: "Xft.dpi", "Xcursor.theme"...): replaced, added, or (value
   NULL) taken out; the rest left as it is */
void xresource_set(const char *name, const char *value)
{
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	Atom rm = XInternAtom(dpy, "RESOURCE_MANAGER", False);
	XGetWindowProperty(dpy, root, rm, 0, 1 << 20, False, XA_STRING, &type, &fmt, &n, &after, &data);
	if (!data && !value)
		return;   /* (nothing there, nothing to give) */
	size_t len = data ? strlen((char *)data) : 0, nl = strlen(name);
	char *out = malloc(len + nl + (value ? strlen(value) : 0) + 8);
	if (!out) {
		if (data)
			XFree(data);
		return;
	}
	size_t k = 0;
	for (const char *p = data ? (char *)data : ""; *p;) {
		size_t l = strcspn(p, "\n");
		if (strncmp(p, name, nl) || p[nl] != ':') {
			memcpy(out + k, p, l);
			k += l;
			out[k++] = '\n';
		}
		p += l + (p[l] == '\n');
	}
	if (value)
		k += (size_t)sprintf(out + k, "%s:\t%s\n", name, value);
	if (data)
		XFree(data);
	XChangeProperty(dpy, root, rm, XA_STRING, 8, PropModeReplace, (unsigned char *)out, (int)k);
	free(out);
}

static void set_resource(int dpi)
{
	char v[16];
	snprintf(v, sizeof v, "%d", dpi);
	xresource_set("Xft.dpi", dpi ? v : NULL);
}

/* the main display's DPI, for the programs that scale everything to one */
static void publish(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int dpi = 0, has_property = 0;
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, root);
	RROutput primary = XRRGetOutputPrimary(dpy, root);
	for (int i = 0; res && i < res->noutput; i++) {
		int v = output_dpi(res->outputs[i]);
		has_property |= v > 0;
		if (v > 0 && (res->outputs[i] == primary || !dpi))
			dpi = v;
	}
	if (res)
		XRRFreeScreenResources(res);
	if (!has_property)   /* (X.Org: the one setting) */
		dpi = config_int(c, "display", "dpi", 0);
	if (dpi < 48 || dpi > 960)
		dpi = 0;
	int scale = config_int(c, "accessibility", "text_size", 100);   /* (Accessibility Options' text size: 100-200%) */
	config_free(c);
	if (scale > 100 && scale <= 200)
		dpi = (dpi ? dpi : 96) * scale / 100;
	/* (96 is what programs take anyway: given only when it's been changed, or something was given before) */
	if (dpi == 96 && !published)
		return;
	if (dpi == published)
		return;
	published = dpi;
	settings.xft_dpi = dpi;
	set_resource(dpi);
	if (xsettings_wanted() && !xsettings_active())
		xsettings_init();
	else if (xsettings_active())
		xsettings_update();
}

/* each display's saved DPI, set on it (its property: XLibre's) */
void dpi_restore(void)
{
	if (rr_event < 0) {
		int err;
		if (!XRRQueryExtension(dpy, &rr_event, &err)) {
			rr_event = -2;
			return;
		}
		a_dpi = XInternAtom(dpy, "DPI", False);
		XRRSelectInput(dpy, root, RROutputPropertyNotifyMask | RROutputChangeNotifyMask | RRScreenChangeNotifyMask);
	}
	if (rr_event == -2)
		return;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, root);
	for (int i = 0; res && i < res->noutput; i++) {
		XRROutputInfo *info = XRRGetOutputInfo(dpy, res, res->outputs[i]);
		if (!info)
			continue;
		int want = info->connection == RR_Connected ? saved_dpi(c, info->name) : 0;
		int cur = want ? output_dpi(res->outputs[i]) : 0;
		if (want && cur > 0 && cur != want) {
			long v = want;
			XRRChangeOutputProperty(dpy, res->outputs[i], a_dpi, XA_INTEGER, 32, PropModeReplace,
			                        (unsigned char *)&v, 1);
		}
		XRRFreeOutputInfo(info);
	}
	if (res)
		XRRFreeScreenResources(res);
	config_free(c);
	publish();
}

/* RandR's events: a DPI property changed (by anyone), a display plugged in or out, moved or made the main one */
int dpi_handle(XEvent *e)
{
	if (rr_event >= 0 && e->type == rr_event + RRScreenChangeNotify) {
		XRRUpdateConfiguration(e);
		monitors_changed();
		return 1;
	}
	if (rr_event < 0 || e->type != rr_event + RRNotify)
		return 0;
	XRRNotifyEvent *n = (XRRNotifyEvent *)e;
	if (n->subtype == RRNotify_OutputProperty && ((XRROutputPropertyNotifyEvent *)e)->property == a_dpi)
		publish();
	else if (n->subtype == RRNotify_OutputChange && ((XRROutputChangeNotifyEvent *)e)->connection == RR_Connected)
		dpi_restore();
	else
		return 0;
	return 1;
}

/* deskpad.conf changed (the Control Panel's Apply; the settings read again): the one for all, on X.Org */
void dpi_reload(void)
{
	settings.xft_dpi = published;   /* (kept through the settings being read again) */
	if (rr_event >= 0)
		publish();
	if (xsettings_active())
		xsettings_update();
}

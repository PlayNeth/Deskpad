/* XSETTINGS: the live settings channel GTK apps read on X11 (freedesktop XSETTINGS spec).
 * Deskpad serves only what the desktop itself needs, and only while it runs:
 *   Gtk/DecorationLayout ":"  - headerbars keep their tools but lose minimize/maximize/close, which
 *                               Deskpad's own frame provides (the Windows 2000 caption) [frame_gtk_apps]
 *   Gtk/DialogsUseHeader 0    - dialogs put their buttons at the bottom, as in Windows [frame_gtk_apps]
 *   Net/ThemeName, Net/IconThemeName, Gtk/CursorThemeName, Gtk/CursorThemeSize
 *                             - the look: deskpad-gtk, Deskpad's icons and pointers ([appearance];
 *                               each left out when set empty, the user's settings.ini deciding then)
 *   Gtk/FontName, Xft/Antialias, Xft/Hinting, Xft/HintStyle, Xft/RGBA, Net/EnableEventSounds,
 *   Net/EnableInputFeedbackSounds, Gtk/EnableAnimations
 *                             - Display > Appearance > Fonts and Effects ([appearance]; each left out until it's
 *                               set); the Xft ones in the resource database too, for programs that aren't GTK's
 *   Gtk/OverlayScrolling 0    - GTK 4's scroll bars beside the content, not over it, with deskpad-gtk
 *   Net/DoubleClickTime, Gtk/EnablePrimaryPaste, Net/CursorBlink, Net/CursorBlinkTime
 *                             - the Control Panel's Mouse and Keyboard ([mouse] double_click, middle_paste,
 *                               [keyboard] cursor_blink; the blink left to GTK until it's set)
 *   Xft/DPI                   - the main display's DPI (dpi.c), times 1024, when one's been set
 * Everything else still comes from the user's GTK settings.ini. If another settings daemon already
 * runs (xsettingsd, xfsettingsd...), Deskpad leaves it alone. */
#include "deskpad.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Window owner;
static Atom selection;
static uint32_t serial;

typedef struct { const char *name; int is_string; const char *s; int i; } Setting;
#define MAX_SETTINGS 32   /* (as many as current() can serve) */

static void put8(unsigned char *b, size_t *o, unsigned v) { b[(*o)++] = (unsigned char)v; }
static void put16(unsigned char *b, size_t *o, unsigned v) { uint16_t x = (uint16_t)v; memcpy(b + *o, &x, 2); *o += 2; }
static void put32(unsigned char *b, size_t *o, uint32_t v) { memcpy(b + *o, &v, 4); *o += 4; }
static void pad4(unsigned char *b, size_t *o) { while (*o % 4) b[(*o)++] = 0; }

/* what's served now, from the settings */
static int current(Setting *xs)
{
	int n = 0;
	if (settings.frame_gtk) {
		xs[n++] = (Setting){"Gtk/DecorationLayout", 1, ":", 0};
		xs[n++] = (Setting){"Gtk/DialogsUseHeader", 0, NULL, 0};
	}
	if (*settings.gtk_theme)
		xs[n++] = (Setting){"Net/ThemeName", 1, settings.gtk_theme, 0};
	if (!strcmp(settings.gtk_theme, "deskpad-gtk"))   /* (GTK 4's scroll bars always there, as Windows', not laid over) */
		xs[n++] = (Setting){"Gtk/OverlayScrolling", 0, NULL, 0};
	if (*settings.icon_theme)
		xs[n++] = (Setting){"Net/IconThemeName", 1, settings.icon_theme, 0};
	if (*settings.cursor_theme) {
		xs[n++] = (Setting){"Gtk/CursorThemeName", 1, settings.cursor_theme, 0};
		xs[n++] = (Setting){"Gtk/CursorThemeSize", 0, NULL, settings.cursor_size};
	}
	if (*settings.gtk_font)
		xs[n++] = (Setting){"Gtk/FontName", 1, settings.gtk_font, 0};
	if (settings.xft_antialias >= 0)
		xs[n++] = (Setting){"Xft/Antialias", 0, NULL, settings.xft_antialias};
	if (settings.xft_hinting >= 0)
		xs[n++] = (Setting){"Xft/Hinting", 0, NULL, settings.xft_hinting};
	if (*settings.xft_hintstyle)
		xs[n++] = (Setting){"Xft/HintStyle", 1, settings.xft_hintstyle, 0};
	if (*settings.xft_rgba)
		xs[n++] = (Setting){"Xft/RGBA", 1, settings.xft_rgba, 0};
	if (settings.event_sounds >= 0)
		xs[n++] = (Setting){"Net/EnableEventSounds", 0, NULL, settings.event_sounds};
	if (settings.input_sounds >= 0)
		xs[n++] = (Setting){"Net/EnableInputFeedbackSounds", 0, NULL, settings.input_sounds};
	if (settings.animations >= 0)
		xs[n++] = (Setting){"Gtk/EnableAnimations", 0, NULL, settings.animations};
	xs[n++] = (Setting){"Net/DoubleClickTime", 0, NULL, settings.double_click};
	xs[n++] = (Setting){"Gtk/EnablePrimaryPaste", 0, NULL, settings.middle_paste};
	if (settings.xft_dpi > 0)
		xs[n++] = (Setting){"Xft/DPI", 0, NULL, settings.xft_dpi * 1024};
	if (settings.cursor_blink >= 0) {
		xs[n++] = (Setting){"Net/CursorBlink", 0, NULL, settings.cursor_blink > 0};
		if (settings.cursor_blink > 0)
			xs[n++] = (Setting){"Net/CursorBlinkTime", 0, NULL, settings.cursor_blink};
	}
	return n;
}

int xsettings_wanted(void)
{
	Setting xs[MAX_SETTINGS];
	return current(xs) > 0;
}

/* the settings in the spec's layout, in this machine's byte order (which the first byte names); 0 if
 * they don't fit */
static size_t serialize(unsigned char *b, size_t cap)
{
	Setting xs[MAX_SETTINGS];
	int n = current(xs);
	size_t need = 12;
	for (int i = 0; i < n; i++)
		need += 8 + strlen(xs[i].name) + 3 + 4 + (xs[i].is_string ? 4 + strlen(xs[i].s) + 3 : 0);
	if (need > cap)
		return 0;
	size_t o = 0;
	uint16_t probe = 1;
	put8(b, &o, *(unsigned char *)&probe ? LSBFirst : MSBFirst);
	put8(b, &o, 0), put8(b, &o, 0), put8(b, &o, 0);
	put32(b, &o, serial);
	put32(b, &o, (uint32_t)n);
	for (int i = 0; i < n; i++) {
		const Setting *s = &xs[i];
		size_t len = strlen(s->name);
		put8(b, &o, s->is_string ? 1 : 0);   /* type: 0 integer, 1 string */
		put8(b, &o, 0);
		put16(b, &o, (unsigned)len);
		memcpy(b + o, s->name, len);
		o += len;
		pad4(b, &o);
		put32(b, &o, serial);   /* last-change serial (everything may have changed: GTK compares values anyway) */
		if (s->is_string) {
			size_t m = strlen(s->s);
			put32(b, &o, (uint32_t)m);
			memcpy(b + o, s->s, m);
			o += m;
			pad4(b, &o);
		} else
			put32(b, &o, (uint32_t)s->i);
	}
	return o;
}

static void publish(void)
{
	unsigned char buf[2048];
	size_t n = serialize(buf, sizeof buf);
	if (n)
		XChangeProperty(dpy, owner, atoms[XSETTINGS_SETTINGS], atoms[XSETTINGS_SETTINGS], 8, PropModeReplace, buf, (int)n);
}

/* the settings changed (deskpadctl reload): GTK apps watch the property, and take the new ones */
void xsettings_update(void)
{
	if (!owner)
		return;
	serial++;
	publish();
}

int xsettings_decorating(void)
{
	return owner != None && settings.frame_gtk;
}

/* takes the _XSETTINGS_Sn selection; returns 1 when Deskpad is the settings manager */
int xsettings_init(void)
{
	char name[32];
	snprintf(name, sizeof name, "_XSETTINGS_S%d", screen);
	selection = XInternAtom(dpy, name, False);
	if (XGetSelectionOwner(dpy, selection) != None) {
		fprintf(stderr, "deskpad: another settings daemon is running; GTK apps keep their own title bar buttons\n");
		return 0;
	}
	owner = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
	publish();
	XSetSelectionOwner(dpy, selection, owner, CurrentTime);
	if (XGetSelectionOwner(dpy, selection) != owner) {
		XDestroyWindow(dpy, owner);
		owner = None;
		return 0;
	}
	/* (ICCCM manager selections: tell everyone listening that a manager is here) */
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = root;
	e.xclient.message_type = atoms[MANAGER];
	e.xclient.format = 32;
	e.xclient.data.l[0] = CurrentTime;
	e.xclient.data.l[1] = (long)selection;
	e.xclient.data.l[2] = (long)owner;
	XSendEvent(dpy, root, False, StructureNotifyMask, &e);
	return 1;
}

int xsettings_active(void)
{
	return owner != None;
}

/* another settings manager took over */
int xsettings_handle(XEvent *e)
{
	if (e->type != SelectionClear || !owner || e->xselectionclear.selection != selection)
		return 0;
	XDestroyWindow(dpy, owner);
	owner = None;
	return 1;
}

void xsettings_shutdown(void)
{
	if (owner) {
		XDestroyWindow(dpy, owner);   /* (its selection goes with it) */
		owner = None;
	}
}

/* the fonts' smoothing as resources too (Xft.antialias...), for the programs that read them and not XSETTINGS
   (xterm, Tk, old Xft ones), set or not as the settings are */
void xft_resources_apply(void)
{
	if (settings.xft_antialias >= 0)
		xresource_set("Xft.antialias", settings.xft_antialias ? "1" : "0");
	if (settings.xft_hinting >= 0)
		xresource_set("Xft.hinting", settings.xft_hinting ? "1" : "0");
	if (*settings.xft_hintstyle)
		xresource_set("Xft.hintstyle", settings.xft_hintstyle);
	if (*settings.xft_rgba)
		xresource_set("Xft.rgba", settings.xft_rgba);
}

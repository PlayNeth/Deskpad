/* The mouse pointers: [appearance] cursor_theme and cursor_size (Display Properties > Appearance, Mouse >
 * Pointers), given to everything that draws a pointer, each the way it looks for it:
 *   - XCURSOR_THEME and XCURSOR_SIZE in the environment, for the programs Deskpad starts (libXcursor reads them);
 *   - Xcursor.theme and Xcursor.size in the resource database, for programs started some other way (by D-Bus, by
 *     a service) and for those that read only it;
 *   - Gtk/CursorThemeName in XSETTINGS (xsettings.c), which GTK programs follow at once, while they run;
 *   - and Deskpad's own pointers, made again in the new theme.
 * With no theme chosen ("as set in GTK's settings"), none of these is given: what the system has stays. */
#include "deskpad.h"

#include <X11/Xcursor/Xcursor.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char applied[80];   /* (theme and size as last given: nothing's redone for a reload that changed neither) */
static Cursor root_cursor;
static int given;

void pointers_apply(void)
{
	char now[80], size[16];
	snprintf(now, sizeof now, "%s/%d", settings.cursor_theme, settings.cursor_size);
	if (!strcmp(now, applied) && root_cursor)
		return;
	snprintf(applied, sizeof applied, "%s", now);
	snprintf(size, sizeof size, "%d", settings.cursor_size);
	if (*settings.cursor_theme) {
		setenv("XCURSOR_THEME", settings.cursor_theme, 1);
		setenv("XCURSOR_SIZE", size, 1);
		xresource_set("Xcursor.theme", settings.cursor_theme);
		xresource_set("Xcursor.size", size);
		XcursorSetTheme(dpy, settings.cursor_theme);
		XcursorSetDefaultSize(dpy, settings.cursor_size);
		given = 1;
	} else if (given) {   /* (back to the system's own: only what Deskpad gave is taken away) */
		unsetenv("XCURSOR_THEME");
		unsetenv("XCURSOR_SIZE");
		xresource_set("Xcursor.theme", NULL);
		xresource_set("Xcursor.size", NULL);
		XcursorSetTheme(dpy, NULL);
		given = 0;
	}
	/* Deskpad's own: the desktop's arrow (every window without a pointer of its own shows it), the frames' */
	Cursor old = root_cursor;
	root_cursor = XcursorLibraryLoadCursor(dpy, "left_ptr");
	if (!root_cursor)
		root_cursor = XCreateFontCursor(dpy, 68 /* XC_left_ptr */);
	XDefineCursor(dpy, root, root_cursor);
	if (old)
		XFreeCursor(dpy, old);
	frame_cursors_reset();
}

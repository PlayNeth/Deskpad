/* Icons: from the icon theme (PNG) or a window's _NET_WM_ICON, as ARGB XRender pictures. */
#ifndef DESKPAD_ICONS_H
#define DESKPAD_ICONS_H

#include "draw.h"

#include <stdint.h>

/* size x size (up to 96) from the icon theme, cached (the cache owns it); 0 when there is none */
Picture icons_lookup(const char *name, int size);
/* size x size from _NET_WM_ICON (the caller frees it), or 0 */
Picture icons_for_window(Window w, int size);
/* the theme to use, whatever Display has chosen (the login screen's: it has no user's settings to read); before the
   first lookup. NULL or "": Display's again */
void icons_use_theme(const char *name);
/* the theme chosen read again: 1 when it's another (every picture icons_lookup gave is freed then: looked up again) */
int icons_reload(void);
const char *icons_theme(void);   /* (its name: "deskpad", "deskpad-classic" ...) */
void icons_draw(Surface *s, Picture icon, int x, int y, int size);
int icons_show(Surface *s, const char *name, int x, int y, int size);   /* (both: looked up and drawn; 0 when there is none) */
int icons_show_off(Surface *s, const char *name, int x, int y, int size);   /* (greyed: what it stands for can't be used) */
/* the theme's picture itself: size x size straight-alpha ARGB into out (size * size words); 0 when there is none */
int icons_pixels(const char *name, int size, uint32_t *out);
/* a picture of one's own, w x h straight-alpha ARGB (0xAARRGGBB), scaled to size and kept under `name` for
   icons_lookup() (replacing what was there). Names starting with '#' are never searched for in the theme. */
void icons_register(const char *name, int size, const uint32_t *argb, int w, int h);
/* a _NET_WM_ICON's pixels as Xlib gives them (a long each) made the 32-bit words they are */
void icons_from_longs(const unsigned long *v, uint32_t *px, size_t n);
Picture icons_picture(const uint32_t *px, int size);   /* (size x size premultiplied ARGB; the caller frees it) */
void icons_forget(const char *name);   /* (one of one's own, at every size: its pictures freed) */
/* for a program that looks up names others give it (the notifications'): at most n of the theme's kept (one's own
   aside), the one unused longest going; a picture icons_lookup gives is then good until the next lookup only */
void icons_cache_limit(int n);

#endif

/* Desktop effects without a compositor (Display Properties > Effects): menus fading in or unrolling over what was
 * under them, and their shadows. Deskpad's menus and the toolkit's popups use them alike. */
#ifndef DESKPAD_EFFECTS_H
#define DESKPAD_EFFECTS_H

#include <X11/Xlib.h>
#include <X11/extensions/Xrender.h>

enum { FX_NONE, FX_FADE, FX_SCROLL };

#define FX_WATCH_MAX 16

typedef struct {
	Display *d;
	Window win;             /* the popup's own window (skipped when scanning what's under it) */
	int x, y, w, h, up, anim;
	long start;             /* (when the animation began, ms; 0: not animating) */
	long framed;            /* (when its last frame was drawn, ms; 0: none yet) */
	long opened;            /* (when it was opened, ms) */
	Pixmap under, base, frame;   /* what's under it (and its shadow: uw x uh); initial fallback; animation frame */
	int uw, uh;
	Picture under_pic, base_pic, frame_pic;
	Window shadow[2];       /* right and below */
	Pixmap shadow_pm[2];    /* (their pictures: made again when what's under them changes) */
	Picture shadow_pic[2];
	Window watch[FX_WATCH_MAX];   /* visible top-level windows under it, bottom to top */
	int nwatch;
	int live;               /* (they're redirected: what's under it is read from them as it is now) */
	long stale;             /* (when something under its shadow changed that can't be read yet, ms; 0: nothing has) */
	int changed;            /* (one of them has drawn since it was opened) */
	int dirty, rescan, fresh;
	long last_refresh;
} Fx;

int fx_animation(void);     /* [effects] menu_animation: FX_* */
int fx_shadows(void);       /* [effects] menu_shadow */
/* a popup about to be mapped at (x, y, w, h): the screen under it copied, its shadow put up (up: it opens upward,
   as the Start menu does: it unrolls from the bottom) */
void fx_open(Fx *f, Display *d, Window win, int x, int y, int w, int h, int up);
/* the popup's picture (content: w x h, its pixmap content_pm) onto its window: blended in while it animates;
   the ms until the next frame should be drawn, or -1 when it's done */
int fx_present(Fx *f, Window win, Picture content, GC gc, Drawable content_pm);
int fx_animating(const Fx *f);
/* XDamage / stacking events for live shadows: returns 1 when consumed (XDamageNotify) */
int fx_event(XEvent *e);
/* flushes pending live shadow updates (throttled to ~60 Hz): returns ms until next due, or -1 */
int fx_tick(void);
/* what's under it changed (while that isn't read from the windows themselves): w x h of src at (sx, sy), now at
   (rx, ry) on the screen, put in its copy of the screen, and its shadow made again from that */
void fx_under_changed(Fx *f, Drawable src, int sx, int sy, int w, int h, int rx, int ry);
void fx_close(Fx *f);       /* (before the popup's window goes) */

#endif

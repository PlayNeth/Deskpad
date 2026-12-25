/* Desktop effects without a compositor (Display Properties > Effects): menus fading in or unrolling over what was
 * under them, and their shadows. Deskpad's menus and the toolkit's popups use them alike. */
#ifndef DESKPAD_EFFECTS_H
#define DESKPAD_EFFECTS_H

#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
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
	Pixmap under, frame;    /* what's under it (and its shadow: uw x uh); animation frame */
	int uw, uh;
	Picture under_pic, frame_pic;
	Pixmap shadow_pm[2];    /* its shadow, right and below: their pictures, made again when what's under them changes */
	Picture shadow_pic[2];
	XserverRegion zone;     /* (where it's seen, on the screen; None: it has none) */
	unsigned long order;    /* (which of them all it was opened as: the later ones are over it) */
	Window watch[FX_WATCH_MAX];   /* visible top-level windows under it, bottom to top */
	int nwatch;
	int changed;            /* (one of them has drawn since it was opened) */
	int rescan;
	int moves, bare, away;  /* (how many changes there have been under its shadow, one soon after another; not drawn, yet or any more; put away
	                           for them, till it closes) */
	long moved;             /* (when the last was, ms) */
} Fx;

int fx_animation(void);     /* [effects] menu_animation: FX_* */
int fx_shadows(void);       /* [effects] menu_shadow */
/* a popup about to be mapped at (x, y, w, h): the screen under it copied; its shadow comes once what it lies on is still (up: it opens upward,
   as the Start menu does: it unrolls from the bottom) */
void fx_open(Fx *f, Display *d, Window win, int x, int y, int w, int h, int up);
/* the popup's picture (content: w x h, its pixmap content_pm) onto its window: blended in while it animates;
   the ms until the next frame should be drawn, or -1 when it's done */
int fx_present(Fx *f, Window win, Picture content, GC gc, Drawable content_pm);
/* the popup's window to another place or size, with other contents (the Start menu as it's typed in), and its shadow with it, in one go:
   nothing's seen to go and come back */
void fx_move(Fx *f, int x, int y, int w, int h, GC gc, Drawable content_pm);
int fx_animating(const Fx *f);
/* XDamage / stacking events for live shadows: returns 1 when consumed (XDamageNotify) */
int fx_event(XEvent *e);
/* the shadows darkened again where a window has drawn over them: returns ms until it's to be asked again, or -1 */
int fx_tick(void);
/* what's under it changed (a program's own drawing, known to it): w x h of src at (sx, sy), now at
   (rx, ry) on the screen, put in its copy of the screen */
void fx_under_changed(Fx *f, Drawable src, int sx, int sy, int w, int h, int rx, int ry);
/* a program's own drawing, under its own menus, goes between these two: their shadows are taken off, and laid over what's there
   after it, with the server held and all of it in the same breath; and it doesn't count as something moving there. begin:
   0 when there's no shadow to mind (end isn't called then) */
int fx_own_begin(Display *d);
void fx_own_end(Display *d);
void fx_close(Fx *f);       /* (before the popup's window goes) */

#endif

/* Desktop effects, without a compositor (Display Properties > Effects): menus fade in, or unroll, over what was
 * under them, and cast a soft shadow, as Windows 2000 and XP drew them. What's under a menu is copied from the
 * screen just before the menu's mapped; each frame of the fade is that copy with the menu over it, more opaque each
 * time, drawn by XRender.
 * The shadow is drawn on the windows that are there, to the right of the menu and below it: their own pixels, darkened
 * (into the root with IncludeInferiors, so whosever they are). While a menu is open, the visible windows under it are
 * watched with XDamage: where one has drawn over the shadow, what it drew is kept and darkened in its turn, a moment
 * later, so the shadow is over what's there now. Nothing's put over them, nor taken off the screen (as XComposite does
 * with a window it begins to redirect: all of it's seen being wiped, and a video in it stops). Beside something that
 * keeps moving (a video, a page with something animated) there's no shadow: a driver that shows each thing as it's drawn
 * (TearFree) would show it bare for a moment every time, and it'd flicker. So it waits, as the menu fades in, till what it
 * lies on has been still a moment; and should that begin to move, it's put away, and stays so till the menu closes. What
 * was there is put back when the menu closes.
 * A menu that's just gone leaves its picture on the screen briefly until the program under it redraws, which a menu
 * opened in the same moment (submenu switch, Start search) would copy: so what was under each, kept a brief moment after
 * it closes, is put back into the next one's copy where they overlap. */
#define _GNU_SOURCE
#include "effects.h"
#include "config.h"
#include "util.h"

#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define SHADOW 5           /* the shadow's width, in pixels */
#define FADE_MS 180
#define SCROLL_MS 140
#define FRAME_MS 15        /* from one frame of those to the next */
#define REFRESH_MS 2       /* the least from one look at what's changed under the shadows to the next */
#define STILL_MS 120       /* how long what's under a shadow is to have been still for it to be drawn */
#define MOVES 2            /* so many changes under it, the second no longer after the first than MOVES_MS: something's moving there */
#define MOVES_MS 1500      /* (and as long to be still, where something has been seen moving) */
#define STIR_MS 150        /* (what a menu that opens or closes has the windows draw again isn't their moving) */
#define RESTLESS_MS 10000  /* (one put away: the next menu's isn't shown at once and taken off again either) */
#define WATCH_MAX 64
#define ACTIVE_MAX 16

static struct { int anim, shadow; time_t mtime; int read; } cfg = {FX_FADE, 1, 0, 0};

/* XDamage + XFixes capability probe, cached per Display */
static struct {
	Display *d;
	int ok;
	int dmg_ev, dmg_err;
} ext;

/* the top-level windows watched for all the open menus together, till the last of them closes */
typedef struct {
	Display *d;
	Window win;
	Damage dmg;
	int dirty;
} Watch;

static Watch watches[WATCH_MAX];
static int nwatches;
static Fx *actives[ACTIVE_MAX];
static int nactives;

static int fx_xerr;

static int quiet_xerr(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	fx_xerr = 1;
	return 0;
}

static int ext_init(Display *d)
{
	if (ext.d == d)
		return ext.ok;
	ext.d = d;
	ext.ok = 0;
	int fe, fr;
	if (!XDamageQueryExtension(d, &ext.dmg_ev, &ext.dmg_err))
		return 0;
	if (!XFixesQueryExtension(d, &fe, &fr))
		return 0;
	ext.ok = 1;
	return 1;
}

/* [effects] in deskpad.conf: read again whenever the file changes (Display Properties saves it) */
static void settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	struct stat st;
	time_t mt = stat(path, &st) == 0 ? st.st_mtime : 0;
	if (cfg.read && mt == cfg.mtime)
		return;
	cfg.read = 1;
	cfg.mtime = mt;
	Config *c = config_load(path);
	const char *a = config_get(c, "effects", "menu_animation", "fade");
	cfg.anim = !strcmp(a, "scroll") ? FX_SCROLL : !strcmp(a, "none") ? FX_NONE : FX_FADE;
	cfg.shadow = config_bool(c, "effects", "menu_shadow", 1);
	config_free(c);
}

int fx_animation(void)
{
	settings();
	return cfg.anim;
}

int fx_shadows(void)
{
	settings();
	return cfg.shadow;
}

static XRenderPictFormat *visual_format(Display *d)
{
	return XRenderFindVisualFormat(d, DefaultVisual(d, DefaultScreen(d)));
}

static int is_own_win(Window w)
{
	for (int i = 0; i < nactives; i++)
		if (w == actives[i]->win)
			return 1;
	return 0;
}

static void active_add(Fx *f)
{
	for (int i = 0; i < nactives; i++)
		if (actives[i] == f)
			return;
	if (nactives < ACTIVE_MAX)
		actives[nactives++] = f;
}

static void active_del(Fx *f)
{
	for (int i = 0; i < nactives; i++)
		if (actives[i] == f) {
			actives[i] = actives[--nactives];
			return;
		}
}

static int watch_find(Display *d, Window w)
{
	for (int i = 0; i < nwatches; i++)
		if (watches[i].d == d && watches[i].win == w)
			return i;
	return -1;
}

static int watch_add(Display *d, Window w)
{
	if (watch_find(d, w) >= 0)
		return 1;
	if (nwatches >= WATCH_MAX)
		return 0;
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	fx_xerr = 0;
	Damage dmg = XDamageCreate(d, w, XDamageReportNonEmpty);
	unsigned long made = NextRequest(d);
	if (dmg)   /* (it begins with all of the window as changed, and says so: neither counts) */
		XDamageSubtract(d, dmg, None, None);
	XSync(d, False);
	XSetErrorHandler(prev);
	if (fx_xerr || !dmg)
		return 0;
	XEvent e;
	int drawn = XCheckTypedWindowEvent(d, w, ext.dmg_ev + XDamageNotify, &e) && e.xany.serial >= made;   /* (drawn since) */
	watches[nwatches++] = (Watch){.d = d, .win = w, .dmg = dmg, .dirty = drawn};
	return 1;
}

static void watches_free(void)
{
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	for (int i = 0; i < nwatches; i++) {
		XDamageDestroy(watches[i].d, watches[i].dmg);
		XSync(watches[i].d, False);
	}
	XSetErrorHandler(prev);
	nwatches = 0;
}

/* quadratic falloff matching 0x5000 * (1 - i / 5)^2, darkest next to the menu */
static const unsigned short shadow_alpha[SHADOW] = {0x5000, 0x3333, 0x1ccc, 0x0ccc, 0x0333};

/* a shadow strip's picture: the copy of the screen under it, darker toward the menu and its corner */
static void shadow_paint(Display *d, Picture under, int ux, int uy, Picture p, int x, int y, int w, int h, int right)
{
	XRenderComposite(d, PictOpSrc, under, None, p, x - ux, y - uy, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
	int n = right ? w : h;
	if (n > SHADOW)
		n = SHADOW;
	/* (the right strip has the corner below the menu, at its foot: there it fades both ways, else it would end
	   in a hard dark square) */
	int corner = right && h > SHADOW ? SHADOW : 0;
	for (int i = 0; i < n; i++) {
		XRenderColor black = {0, 0, 0, shadow_alpha[i]};
		if (right)
			XRenderFillRectangle(d, PictOpOver, p, &black, i, 0, 1, (unsigned)(h - corner));
		else
			XRenderFillRectangle(d, PictOpOver, p, &black, 0, i, (unsigned)w, 1);
		for (int j = 0; j < corner; j++) {
			XRenderColor c = {0, 0, 0, (unsigned short)((unsigned)shadow_alpha[i] * shadow_alpha[j] / shadow_alpha[0])};
			XRenderFillRectangle(d, PictOpOver, p, &c, i, h - corner + j, 1, 1);
		}
	}
}

/* the strips (right: 0, below: 1) */
static void shadow_rect(const Fx *f, int i, int *x, int *y, int *w, int *h)
{
	if (i == 0)
		*x = f->x + f->w, *y = f->y + SHADOW, *w = SHADOW, *h = f->h;
	else
		*x = f->x + SHADOW, *y = f->y + f->h, *w = f->w > SHADOW ? f->w - SHADOW : 1, *h = SHADOW;   /* (to the menu's edge: the corner
		                                                                           is the right strip's) */
}

/* the strips' pictures: made, from the copy of what's under them */
static void shadow_strips(Fx *f)
{
	Display *d = f->d;
	for (int i = 0; i < 2; i++) {
		int x, y, w, h;
		shadow_rect(f, i, &x, &y, &w, &h);
		if (!f->shadow_pm[i]) {
			f->shadow_pm[i] = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)w, (unsigned)h, (unsigned)DefaultDepth(d, DefaultScreen(d)));
			f->shadow_pic[i] = XRenderCreatePicture(d, f->shadow_pm[i], visual_format(d), 0, NULL);
		}
		shadow_paint(d, f->under_pic, f->x, f->y, f->shadow_pic[i], x, y, w, h, i == 0);
	}
}

/* from the windows on the screen, or onto them, whosever they are; only where the region is */
static GC screen_gc(Display *d, Drawable on, XserverRegion where, int ox, int oy)
{
	XGCValues gv = {.subwindow_mode = IncludeInferiors, .graphics_exposures = False};
	GC gc = XCreateGC(d, on, GCSubwindowMode | GCGraphicsExposures, &gv);
	if (where)
		XFixesSetGCClipRegion(d, gc, ox, oy, where);
	return gc;
}

/* the shadow drawn on the screen, where the region is (None: all of it) */
static void shadow_put(Fx *f, XserverRegion where)
{
	Display *d = f->d;
	GC gc = screen_gc(d, DefaultRootWindow(d), where, 0, 0);
	for (int i = 0; i < 2; i++) {
		int x, y, w, h;
		shadow_rect(f, i, &x, &y, &w, &h);
		XCopyArea(d, f->shadow_pm[i], DefaultRootWindow(d), gc, 0, 0, (unsigned)w, (unsigned)h, x, y);
	}
	XFreeGC(d, gc);
}

/* what was under it put back (put 1), or what's there now kept (put 0), where the region is */
static void shadow_under(Fx *f, XserverRegion where, int put)
{
	Display *d = f->d;
	Window root = DefaultRootWindow(d);
	GC gc = put ? screen_gc(d, root, where, 0, 0) : screen_gc(d, f->under, where, -f->x, -f->y);
	for (int i = 0; i < 2; i++) {
		int x, y, w, h;
		shadow_rect(f, i, &x, &y, &w, &h);
		if (put)
			XCopyArea(d, f->under, root, gc, x - f->x, y - f->y, (unsigned)w, (unsigned)h, x, y);
		else
			XCopyArea(d, root, f->under, gc, x, y, (unsigned)w, (unsigned)h, x - f->x, y - f->y);
	}
	XFreeGC(d, gc);
}

static void shadow_drop(Fx *f)
{
	for (int i = 0; i < 2; i++) {
		if (f->shadow_pic[i])
			XRenderFreePicture(f->d, f->shadow_pic[i]);
		if (f->shadow_pm[i])
			XFreePixmap(f->d, f->shadow_pm[i]);
		f->shadow_pic[i] = 0, f->shadow_pm[i] = None;
	}
	if (f->zone)
		XFixesDestroyRegion(f->d, f->zone);
	f->zone = None;
}

/* where its shadow's seen: the strips, less the menus opened from it and any other window that's over it. (above: those,
   of n, in the order they're stacked) */
static void zone_find(Fx *f, const Window *above, int n)
{
	Display *d = f->d;
	XRectangle r[2];
	if (!f->shadow_pm[0])
		return;
	for (int i = 0; i < 2; i++) {
		int x, y, w, h;
		shadow_rect(f, i, &x, &y, &w, &h);
		r[i] = (XRectangle){(short)x, (short)y, (unsigned short)w, (unsigned short)h};
	}
	if (!f->zone)
		f->zone = XFixesCreateRegion(d, r, 2);
	else
		XFixesSetRegion(d, f->zone, r, 2);
	XserverRegion one = XFixesCreateRegion(d, NULL, 0);
	for (int i = 0; i < nactives; i++) {   /* (not on the screen yet, the one that's being opened) */
		const Fx *g = actives[i];
		if (g == f || g->d != d || g->order < f->order)
			continue;
		XRectangle q = {(short)g->x, (short)g->y, (unsigned short)g->w, (unsigned short)g->h};
		XFixesSetRegion(d, one, &q, 1);
		XFixesSubtractRegion(d, f->zone, f->zone, one);
	}
	for (int i = 0; i < n; i++) {
		XWindowAttributes a;
		if (is_own_win(above[i]) || !XGetWindowAttributes(d, above[i], &a) || a.map_state != IsViewable || a.class != InputOutput ||
		    a.x >= f->x + f->uw || a.y >= f->y + f->uh || a.x + a.width + 2 * a.border_width <= f->x || a.y + a.height + 2 * a.border_width <= f->y)
			continue;
		XserverRegion w = XFixesCreateRegionFromWindow(d, above[i], WindowRegionBounding);
		XFixesTranslateRegion(d, w, a.x + a.border_width, a.y + a.border_width);
		XFixesSubtractRegion(d, f->zone, f->zone, w);
		XFixesDestroyRegion(d, w);
	}
	XFixesDestroyRegion(d, one);
}

/* find the top-level windows visible under f (top-to-bottom occlusion cull via XFixes so hidden windows behind
 * maximized ones aren't watched); stored bottom-to-top in f->watch[] */
static void watch_scan(Fx *f)
{
	if (!ext.ok || !f->d)
		return;
	Display *d = f->d;
	Window root = DefaultRootWindow(d), rt, par, *kids = NULL;
	unsigned nkids = 0;
	Window found[FX_WATCH_MAX];
	int nfound = 0, start = 0;

	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	fx_xerr = 0;
	if (XQueryTree(d, root, &rt, &par, &kids, &nkids) && kids) {
		start = (int)nkids - 1;
		if (f->win) {
			for (int i = (int)nkids - 1; i >= 0; i--)
				if (kids[i] == f->win) {
					start = i - 1;
					break;
				}
		}
		XRectangle box = {(short)f->x, (short)f->y, (unsigned short)f->uw, (unsigned short)f->uh};
		XserverRegion rem = XFixesCreateRegion(d, &box, 1);
		XserverRegion inter = XFixesCreateRegion(d, NULL, 0);
		for (int i = start; i >= 0 && nfound < FX_WATCH_MAX; i--) {
			Window w = kids[i];
			XWindowAttributes wa;
			fx_xerr = 0;
			if (!XGetWindowAttributes(d, w, &wa) || fx_xerr || wa.map_state != IsViewable || wa.class != InputOutput)
				continue;
			int wx = wa.x, wy = wa.y;
			int ww = wa.width + 2 * wa.border_width, wh = wa.height + 2 * wa.border_width;
			if (wx + ww <= f->x || wy + wh <= f->y || wx >= f->x + f->uw || wy >= f->y + f->uh)
				continue;
			XserverRegion wreg = XFixesCreateRegionFromWindow(d, w, WindowRegionBounding);
			XFixesTranslateRegion(d, wreg, wa.x + wa.border_width, wa.y + wa.border_width);
			XFixesIntersectRegion(d, inter, rem, wreg);
			int nr = 0;
			XRectangle *rects = XFixesFetchRegion(d, inter, &nr);
			if (rects)
				XFree(rects);
			if (nr > 0) {
				found[nfound++] = w;
				XFixesSubtractRegion(d, rem, rem, wreg);
				int left = 0;
				XRectangle *lrects = XFixesFetchRegion(d, rem, &left);
				if (lrects)
					XFree(lrects);
				XFixesDestroyRegion(d, wreg);
				if (left == 0)
					break;
			} else {
				XFixesDestroyRegion(d, wreg);
			}
		}
		XFixesDestroyRegion(d, inter);
		XFixesDestroyRegion(d, rem);
		zone_find(f, kids + start + 1, (int)nkids - start - 1);
		XFree(kids);
	}
	XSync(d, False);
	XSetErrorHandler(prev);

	/* reverse to bottom-to-top stacking order */
	for (int i = 0; i < nfound / 2; i++) {
		Window t = found[i];
		found[i] = found[nfound - 1 - i];
		found[nfound - 1 - i] = t;
	}

	Window next_watch[FX_WATCH_MAX];
	int nnext = 0;
	for (int i = 0; i < nfound; i++)
		if (watch_add(d, found[i]))
			next_watch[nnext++] = found[i];
	memcpy(f->watch, next_watch, (size_t)nnext * sizeof *next_watch);
	f->nwatch = nnext;
}

static long stirred, restless;   /* (when a menu last opened or closed, and when a shadow was last put away; ms) */

/* where the windows watched have drawn since the last look, on the screen; into `others`, but for the menus' own */
static XserverRegion drawn_since(Display *d, XserverRegion others)
{
	XserverRegion all = XFixesCreateRegion(d, NULL, 0), part = XFixesCreateRegion(d, NULL, 0);
	for (int i = 0; i < nwatches; i++) {
		Watch *w = &watches[i];
		int x, y;
		unsigned ww, wh, bw, dep;
		Window rt;
		if (w->d != d)
			continue;
		w->dirty = 0;
		XDamageSubtract(d, w->dmg, None, part);
		if (!XGetGeometry(d, w->win, &rt, &x, &y, &ww, &wh, &bw, &dep))
			continue;
		XFixesTranslateRegion(d, part, x + (int)bw, y + (int)bw);
		XFixesUnionRegion(d, all, all, part);
		if (!is_own_win(w->win))
			XFixesUnionRegion(d, others, others, part);
	}
	XFixesDestroyRegion(d, part);
	return all;
}

/* what's been drawn so far has been seen to, and what was drawn here isn't a window's doing (the server held till now) */
static void forget(Display *d)
{
	for (int i = 0; i < nwatches; i++)
		if (watches[i].d == d)
			XDamageSubtract(d, watches[i].dmg, None, None), watches[i].dirty = 0;
	XSync(d, False);
	for (XEvent e; XCheckTypedEvent(d, ext.dmg_ev + XDamageNotify, &e);)
		;
}

/* what's been drawn over the shadows kept, and darkened again: each menu's in the order they were opened, as they lie on one
   another. (The server's held meanwhile: nothing's drawn between looking and darkening, which would be missed; and
   what this draws is told of as well, and forgotten at the end) */
static void look_again(Display *d, Fx *closing)   /* (closing: a menu whose shadow then goes, what was under it back there) */
{
	long now = now_ms();
	XserverRegion others = XFixesCreateRegion(d, NULL, 0), drawn = drawn_since(d, others), part = XFixesCreateRegion(d, NULL, 0);
	for (unsigned long after = 0;;) {
		Fx *f = NULL;
		for (int i = 0; i < nactives; i++)
			if (actives[i]->d == d && actives[i]->order > after && (!f || actives[i]->order < f->order))
				f = actives[i];
		if (!f)
			break;
		after = f->order;
		if (!f->zone)
			continue;
		int n = 0;
		XFixesIntersectRegion(d, part, others, f->zone);
		XRectangle *q = XFixesFetchRegion(d, part, &n);
		if (q)
			XFree(q);
		if (n) {
			if (now - stirred > STIR_MS)
				f->moves = now - f->moved < MOVES_MS ? f->moves + 1 : 1;
			f->moved = now;
		}
		XFixesIntersectRegion(d, part, drawn, f->zone);
		if (!f->bare)
			shadow_under(f, part, 0);
		if (!f->bare && f->moves >= MOVES)
			shadow_under(f, f->zone, 1), f->bare = f->away = 1, restless = now;
		if (!f->bare)
			shadow_strips(f), shadow_put(f, part);
	}
	if (closing && closing->zone && !closing->bare)
		shadow_under(closing, closing->zone, 1);
	XFixesDestroyRegion(d, drawn);
	XFixesDestroyRegion(d, others);
	XFixesDestroyRegion(d, part);
	forget(d);
}

static void shadows_again(Display *d, Fx *closing)
{
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	XGrabServer(d);
	look_again(d, closing);
	XUngrabServer(d);
	XFlush(d);
	XSetErrorHandler(prev);
}

/* the shadows shown of the menus opened after this one, in that order */
static int shown_after(Display *d, unsigned long order, Fx *on[ACTIVE_MAX])
{
	int n = 0;
	for (int i = 0; i < nactives; i++)
		if (actives[i]->d == d && actives[i]->order > order && actives[i]->zone && !actives[i]->bare) {
			int k = n++;
			for (; k > 0 && on[k - 1]->order > actives[i]->order; k--)
				on[k] = on[k - 1];
			on[k] = actives[i];
		}
	return n;
}

/* a shadow laid over what's there now */
static void shadow_lay(Fx *f)
{
	shadow_under(f, f->zone, 0);
	shadow_strips(f);
	shadow_put(f, f->zone);
}

/* all of a shadow drawn, over what's there now; those of the menus opened after it, which lie on it, taken off meanwhile */
static void shadow_show(Fx *f)
{
	Fx *on[ACTIVE_MAX];
	int n = shown_after(f->d, f->order, on);
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	XGrabServer(f->d);
	for (int i = n - 1; i >= 0; i--)
		shadow_under(on[i], on[i]->zone, 1);
	shadow_lay(f);
	for (int i = 0; i < n; i++)
		shadow_lay(on[i]);
	forget(f->d);
	XUngrabServer(f->d);
	XFlush(f->d);
	XSetErrorHandler(prev);
	f->bare = 0, f->moves = 0;
}

int fx_own_begin(Display *d)
{
	Fx *on[ACTIVE_MAX];
	if (!ext.ok || !shown_after(d, 0, on))
		return 0;
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	XGrabServer(d);
	look_again(d, NULL);   /* (what others have drawn over them, first) */
	XSetErrorHandler(prev);
	XFlush(d);   /* (all of what follows goes to the server at once: nothing gets to the screen halfway) */
	for (int i = shown_after(d, 0, on) - 1; i >= 0; i--)
		shadow_under(on[i], on[i]->zone, 1);
	return 1;
}

void fx_own_end(Display *d)
{
	Fx *on[ACTIVE_MAX];
	int n = shown_after(d, 0, on);
	for (int i = 0; i < n; i++)
		shadow_lay(on[i]);
	for (int i = 0; i < nwatches; i++)   /* (the server's been held: all that was drawn is its own, and this) */
		if (watches[i].d == d)
			XDamageSubtract(d, watches[i].dmg, None, None);
	XUngrabServer(d);
	XFlush(d);
}

void fx_move(Fx *f, int x, int y, int w, int h, GC gc, Drawable content_pm)
{
	Display *d = f->d;
	Fx was = *f;
	Window root = DefaultRootWindow(d);
	f->start = f->framed = 0;   /* (as it is from here on, if it was still fading in) */
	f->frame = None, f->frame_pic = 0;
	if (was.frame_pic)
		XRenderFreePicture(d, was.frame_pic);
	if (was.frame)
		XFreePixmap(d, was.frame);
	if (!was.under || !ext.ok) {
		if (was.under)
			XRenderFreePicture(d, was.under_pic), XFreePixmap(d, was.under);
		f->under = None, f->under_pic = 0;
		f->x = x, f->y = y, f->w = w, f->h = h;
		XMoveResizeWindow(d, f->win, x, y, (unsigned)w, (unsigned)h);
		XCopyArea(d, content_pm, f->win, gc, 0, 0, (unsigned)w, (unsigned)h, 0, 0);
		return;
	}
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	XGrabServer(d);
	look_again(d, NULL);
	was = *f;
	int lit = was.zone && !was.bare, edge = was.uw - was.w;

	/* all that asks the server something first, the screen as it is: what's under the menu where it'll be, from the screen, and from what was
	   under it where it is */
	f->x = x, f->y = y, f->w = w, f->h = h, f->uw = w + edge, f->uh = h + edge;
	f->under = XCreatePixmap(d, root, (unsigned)f->uw, (unsigned)f->uh, (unsigned)DefaultDepth(d, DefaultScreen(d)));
	f->under_pic = XRenderCreatePicture(d, f->under, visual_format(d), 0, NULL);
	XRectangle r = {(short)was.x, (short)was.y, (unsigned short)was.w, (unsigned short)was.h};
	XserverRegion known = XFixesCreateRegion(d, &r, 1), bared = XFixesCreateRegion(d, &r, 1);
	if (lit)
		XFixesUnionRegion(d, known, known, was.zone);
	GC g = screen_gc(d, f->under, None, 0, 0);
	XCopyArea(d, root, f->under, g, x, y, (unsigned)f->uw, (unsigned)f->uh, 0, 0);
	XFixesSetGCClipRegion(d, g, -x, -y, known);
	XCopyArea(d, was.under, f->under, g, 0, 0, (unsigned)was.uw, (unsigned)was.uh, was.x - x, was.y - y);
	XFreeGC(d, g);
	f->shadow_pm[0] = f->shadow_pm[1] = None, f->shadow_pic[0] = f->shadow_pic[1] = 0, f->zone = None;
	if (edge)
		shadow_strips(f);
	watch_scan(f);
	XFlush(d);

	/* and then all that's seen, at once */
	if (lit)
		shadow_under(&was, was.zone, 1);
	XMoveResizeWindow(d, f->win, x, y, (unsigned)w, (unsigned)h);
	r = (XRectangle){(short)x, (short)y, (unsigned short)w, (unsigned short)h};
	XFixesSetRegion(d, known, &r, 1);
	XFixesSubtractRegion(d, bared, bared, known);
	g = screen_gc(d, root, bared, 0, 0);   /* (what comes out from under it, till its window draws it) */
	XCopyArea(d, was.under, root, g, 0, 0, (unsigned)was.w, (unsigned)was.h, was.x, was.y);
	XFreeGC(d, g);
	XCopyArea(d, content_pm, f->win, gc, 0, 0, (unsigned)w, (unsigned)h, 0, 0);
	if (lit && f->zone)
		shadow_put(f, f->zone);
	forget(d);
	XUngrabServer(d);
	XFixesDestroyRegion(d, known);
	XFixesDestroyRegion(d, bared);
	shadow_drop(&was);
	XRenderFreePicture(d, was.under_pic);
	XFreePixmap(d, was.under);
	stirred = now_ms();
	XFlush(d);
	XSetErrorHandler(prev);
}

void fx_under_changed(Fx *f, Drawable src, int sx, int sy, int w, int h, int rx, int ry)
{
	if (!f->d || !f->under)
		return;
	int x0 = rx > f->x ? rx : f->x, y0 = ry > f->y ? ry : f->y;
	int x1 = rx + w < f->x + f->uw ? rx + w : f->x + f->uw, y1 = ry + h < f->y + f->uh ? ry + h : f->y + f->uh;
	if (x1 <= x0 || y1 <= y0)
		return;
	Display *d = f->d;
	GC gc = XCreateGC(d, f->under, 0, NULL);
	XCopyArea(d, src, f->under, gc, sx + x0 - rx, sy + y0 - ry, (unsigned)(x1 - x0), (unsigned)(y1 - y0), x0 - f->x,
	          y0 - f->y);
	XFreeGC(d, gc);
}

/* the menus just closed: what was under each (and its shadow), kept briefly for instant menu switches */
#define RECENT 4
#define RECENT_MS 40
static struct { Display *d; Pixmap under; int x, y, w, h, old; long opened, closed; } recent[RECENT];   /* (old: what it's of has changed since) */

static void recent_free(int i)
{
	if (recent[i].under)
		XFreePixmap(recent[i].d, recent[i].under);
	memset(&recent[i], 0, sizeof recent[i]);
}

/* their pictures in a new copy (at x, y, w x h on the screen) where they overlap it: the latest opened first, so
   the earliest's (what was there before any of them) ends on top; returns 1 if any area was restored, 2 if any
   isn't what's there now */
static int recent_restore(Display *d, Pixmap to, int x, int y, int w, int h)
{
	long now = now_ms();
	for (int i = 0; i < RECENT; i++)
		if (recent[i].under && (recent[i].d != d || now - recent[i].closed > RECENT_MS))
			recent_free(i);
	int order[RECENT], n = 0;
	for (int i = 0; i < RECENT; i++)
		if (recent[i].under)
			order[n++] = i;
	for (int a = 1; a < n; a++)
		for (int b = a; b > 0 && recent[order[b]].opened > recent[order[b - 1]].opened; b--) {
			int t = order[b];
			order[b] = order[b - 1], order[b - 1] = t;
		}
	int restored = 0;
	GC gc = n ? XCreateGC(d, to, 0, NULL) : NULL;
	for (int k = 0; k < n; k++) {
		int i = order[k];
		int x0 = x > recent[i].x ? x : recent[i].x, y0 = y > recent[i].y ? y : recent[i].y;
		int x1 = x + w < recent[i].x + recent[i].w ? x + w : recent[i].x + recent[i].w;
		int y1 = y + h < recent[i].y + recent[i].h ? y + h : recent[i].y + recent[i].h;
		if (x1 > x0 && y1 > y0) {
			XCopyArea(d, recent[i].under, to, gc, x0 - recent[i].x, y0 - recent[i].y, (unsigned)(x1 - x0),
			          (unsigned)(y1 - y0), x0 - x, y0 - y);
			restored = recent[i].old || restored == 2 ? 2 : 1;
		}
	}
	if (gc)
		XFreeGC(d, gc);
	return restored;
}

void fx_open(Fx *f, Display *d, Window win, int x, int y, int w, int h, int up)
{
	memset(f, 0, sizeof *f);
	f->d = d;
	f->win = win;
	f->x = x, f->y = y, f->w = w, f->h = h;
	f->up = up;
	f->anim = fx_animation();
	int shadow = fx_shadows();
	if (!f->anim && !shadow)
		return;
	/* what's on the screen under it now (and under its shadow) */
	int cw = w + (shadow ? SHADOW : 0), ch = h + (shadow ? SHADOW : 0);
	int scr = DefaultScreen(d);
	unsigned depth = (unsigned)DefaultDepth(d, scr);
	f->under = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)cw, (unsigned)ch, depth);
	XGCValues gv = {.subwindow_mode = IncludeInferiors, .graphics_exposures = False};
	GC gc = XCreateGC(d, f->under, GCSubwindowMode | GCGraphicsExposures, &gv);
	XCopyArea(d, DefaultRootWindow(d), f->under, gc, x, y, (unsigned)cw, (unsigned)ch, 0, 0);
	int restored = recent_restore(d, f->under, x, y, cw, ch);
	XFreeGC(d, gc);
	f->uw = cw, f->uh = ch;
	f->opened = stirred = now_ms();
	XRenderPictFormat *fmt = visual_format(d);
	f->under_pic = XRenderCreatePicture(d, f->under, fmt, 0, NULL);
	static unsigned long orders;
	f->order = ++orders;
	active_add(f);
	int known = ext_init(d);
	if (shadow && known)
		shadow_strips(f);
	if (known) {
		for (int i = 0; i < nactives; i++)   /* (the others': it covers some of their shadows) */
			watch_scan(actives[i]);
		if (restored == 2)   /* (what it'd fade in over is long gone: shown at once) */
			f->anim = FX_NONE;
	}
	f->bare = 1, f->moved = f->opened;   /* (its shadow comes a moment later: fx_tick) */
	if (f->anim)
		f->start = now_ms();
}

int fx_event(XEvent *e)
{
	if (!nactives || !ext.ok)
		return 0;
	if (e->type == ext.dmg_ev + XDamageNotify) {
		XDamageNotifyEvent *de = (XDamageNotifyEvent *)e;
		for (int i = 0; i < nwatches; i++)
			if (watches[i].dmg == de->damage || (watches[i].d == de->display && watches[i].win == de->drawable)) {
				watches[i].dirty = 1;
				break;
			}
		return 1;
	}
	if (e->type == MapNotify || e->type == UnmapNotify || e->type == DestroyNotify || e->type == ConfigureNotify ||
	    e->type == CirculateNotify) {
		Window w = e->type == MapNotify       ? e->xmap.window
		         : e->type == UnmapNotify     ? e->xunmap.window
		         : e->type == DestroyNotify   ? e->xdestroywindow.window
		         : e->type == ConfigureNotify ? e->xconfigure.window
		                                      : e->xcirculate.window;
		if (!is_own_win(w))
			for (int i = 0; i < nactives; i++)
				if (actives[i]->d == e->xany.display)
					actives[i]->rescan = 1;
	}
	return 0;
}

int fx_tick(void)
{
	if (!nactives || !ext.ok)
		return -1;
	long now = now_ms();
	static long looked;
	for (int i = 0; i < nactives; i++) {
		Fx *f = actives[i];
		if (f->rescan) {   /* (something's come, gone or moved) */
			f->rescan = 0;
			watch_scan(f);
		}
	}
	Display *d = NULL;
	for (int i = 0; i < nwatches; i++) {
		if (!watches[i].dirty)
			continue;
		d = watches[i].d;
		for (int j = 0; j < nactives; j++)
			for (int k = 0; k < actives[j]->nwatch; k++)
				if (actives[j]->d == d && actives[j]->watch[k] == watches[i].win)
					actives[j]->changed |= !is_own_win(watches[i].win);
	}
	int next = -1;
	if (d && now - looked < REFRESH_MS)
		next = (int)(REFRESH_MS - (now - looked));
	else if (d) {
		looked = now;
		shadows_again(d, NULL);
	}
	for (int i = 0; i < nactives; i++) {   /* (still long enough: the shadow's drawn) */
		Fx *f = actives[i];
		long left = (f->moves > 1 || now - restless < RESTLESS_MS ? MOVES_MS : STILL_MS) - (now - f->moved);
		if (!f->bare || f->away || !f->zone)
			continue;
		if (left > 0) {
			next = next < 0 || left < next ? (int)left : next;
			continue;
		}
		shadows_again(f->d, NULL);   /* (the others', first: they may lie one on another) */
		if (now - f->moved >= STILL_MS)
			shadow_show(f);
	}
	return next;
}

int fx_present(Fx *f, Window win, Picture content, GC gc, Drawable content_pm)
{
	long t = f->start ? now_ms() - f->start : -1;
	int dur = f->anim == FX_SCROLL ? SCROLL_MS : FADE_MS;
	if (t < 0 || t >= dur || !f->under_pic) {   /* (done, or none: the menu as it is) */
		f->start = 0;
		XCopyArea(f->d, content_pm, win, gc, 0, 0, (unsigned)f->w, (unsigned)f->h, 0, 0);
		return -1;
	}
	/* (asked again before the next frame is due, as a program's loop does whenever anything comes from the server: not
	   drawn, or it'd be drawn thousands of times, and the server would have no time for anyone else) */
	long left = f->framed ? f->framed + FRAME_MS - now_ms() : 0;
	if (left > 0)
		return (int)left;
	f->framed = now_ms();
	double k = (double)t / dur;
	Display *d = f->d;
	if (!f->frame) {
		f->frame = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)f->w, (unsigned)f->h,
		                         (unsigned)DefaultDepth(d, DefaultScreen(d)));
		f->frame_pic = XRenderCreatePicture(d, f->frame, visual_format(d), 0, NULL);
	}
	XRenderComposite(d, PictOpSrc, f->under_pic, None, f->frame_pic, 0, 0, 0, 0, 0, 0, (unsigned)f->w, (unsigned)f->h);
	if (f->anim == FX_FADE) {
		XRenderColor a = {0, 0, 0, (unsigned short)(0xffff * k)};
		Picture mask = XRenderCreateSolidFill(d, &a);
		XRenderComposite(d, PictOpOver, content, mask, f->frame_pic, 0, 0, 0, 0, 0, 0, (unsigned)f->w, (unsigned)f->h);
		XRenderFreePicture(d, mask);
	} else {   /* (unrolling: down from the top, or up from the bottom for a menu that opens upward) */
		int show = (int)(f->h * (1 - (1 - k) * (1 - k)));
		if (show > 0) {
			if (f->up)
				XRenderComposite(d, PictOpSrc, content, None, f->frame_pic, 0, 0, 0, 0, 0, f->h - show, (unsigned)f->w,
				                 (unsigned)show);
			else
				XRenderComposite(d, PictOpSrc, content, None, f->frame_pic, 0, f->h - show, 0, 0, 0, 0, (unsigned)f->w,
				                 (unsigned)show);
		}
	}
	XCopyArea(d, f->frame, win, gc, 0, 0, (unsigned)f->w, (unsigned)f->h, 0, 0);
	return FRAME_MS;
}

int fx_animating(const Fx *f)
{
	return f->start != 0;
}

void fx_close(Fx *f)
{
	if (!f->d)
		return;
	stirred = now_ms();
	for (int i = 0; i < f->nwatch; i++) {
		int k = watch_find(f->d, f->watch[i]);
		f->changed |= k >= 0 && watches[k].dirty && !is_own_win(f->watch[i]);
	}
	if (f->zone)
		shadows_again(f->d, f);
	active_del(f);
	shadow_drop(f);
	if (!nactives)
		watches_free();
	else if (ext.ok)
		for (int i = 0; i < nactives; i++)
			actives[i]->rescan = 1;   /* (their shadows come out from under it) */
	if (f->frame_pic)
		XRenderFreePicture(f->d, f->frame_pic);
	if (f->frame)
		XFreePixmap(f->d, f->frame);
	if (f->under_pic)
		XRenderFreePicture(f->d, f->under_pic);
	if (f->under) {   /* (kept a brief moment: see the top) */
		int slot = 0;
		for (int i = 1; i < RECENT; i++)
			if (recent[i].closed < recent[slot].closed)
				slot = i;
		recent_free(slot);
		recent[slot].d = f->d, recent[slot].under = f->under;
		recent[slot].x = f->x, recent[slot].y = f->y, recent[slot].w = f->uw, recent[slot].h = f->uh;
		recent[slot].opened = f->opened, recent[slot].closed = now_ms();
		recent[slot].old = f->changed;
	}
	memset(f, 0, sizeof *f);
}

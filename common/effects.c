/* Desktop effects, without a compositor (Display Properties > Effects): menus fade in, or unroll, over what was
 * under them, and cast a soft shadow, as Windows 2000 and XP drew them. What's under a menu is copied from the
 * screen just before the menu's mapped; each frame of the fade is that copy with the menu over it, more opaque each
 * time, drawn by XRender. The shadow is two thin windows of their own, right and below, showing the copy darkened;
 * the menu itself stays as it was (where clicks go doesn't change).
 * While a menu is open, the visible top-level windows under it are watched with XDamage. One that changes behind the
 * shadow now and then is redirected with XComposite (automatically: the server still paints it normally), so what the
 * shadow covers can be read, and the strips are refreshed instead of freezing stale pixels. That isn't done before it's
 * needed, and never to a window whose picture keeps moving (a video, a game): being redirected, and being put back,
 * gives it another buffer to draw in, and its picture stops for a moment each time. A menu over one of those has no
 * shadow. What's learnt of a window, and its redirection, last until every menu is closed, not one submenu.
 * A menu that's just gone leaves its picture (and its shadow's) on the screen briefly until the program under it
 * redraws, which a menu opened in the same moment (submenu switch, Start search) would copy: so what was under
 * each, kept a brief moment after it closes, is put back into the next one's copy where they overlap. */
#define _GNU_SOURCE
#include "effects.h"
#include "config.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xcomposite.h>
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
#define REFRESH_MS 16      /* live shadow refresh cap (~60 Hz) */
#define SETTLE_MS 300      /* how long a window that has changed behind the shadow is looked at before it's redirected */
#define MOVING 4           /* changes in that time that make it a moving picture */
#define WATCH_MAX 64
#define ACTIVE_MAX 16

static struct { int anim, shadow; time_t mtime; int read; } cfg = {FX_FADE, 1, 0, 0};

/* XComposite + XDamage + XFixes capability probe, cached per Display */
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
	int redirected;
	int moving;            /* (its picture keeps changing: never redirected) */
	int beats;             /* (its changes since the first: at most one a refresh) */
	long since;            /* (when that was, ms; 0: none yet) */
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
	int ce, cr, maj = 0, min = 0, fe, fr;
	if (!XCompositeQueryExtension(d, &ce, &cr) || !XCompositeQueryVersion(d, &maj, &min) || (maj == 0 && min < 2))
		return 0;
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

static int is_shadow_win(Window w)
{
	for (int i = 0; i < nactives; i++)
		if (w == actives[i]->shadow[0] || w == actives[i]->shadow[1])
			return 1;
	return 0;
}

static int is_own_win(Window w)
{
	for (int i = 0; i < nactives; i++)
		if (w == actives[i]->win || w == actives[i]->shadow[0] || w == actives[i]->shadow[1])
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

static int watch_redirect(Watch *w)
{
	if (w->redirected)
		return 1;
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	fx_xerr = 0;
	XCompositeRedirectWindow(w->d, w->win, CompositeRedirectAutomatic);
	XSync(w->d, False);
	XSetErrorHandler(prev);
	return w->redirected = !fx_xerr;
}

static void watches_free(void)
{
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	for (int i = 0; i < nwatches; i++) {
		XDamageDestroy(watches[i].d, watches[i].dmg);
		if (watches[i].redirected)
			XCompositeUnredirectWindow(watches[i].d, watches[i].win, CompositeRedirectAutomatic);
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

/* the strips (right: 0, below: 1), shown by the server as their windows' backgrounds: nothing to redraw */
static void shadow_rect(const Fx *f, int i, int *x, int *y, int *w, int *h)
{
	if (i == 0)
		*x = f->x + f->w, *y = f->y + SHADOW, *w = SHADOW, *h = f->h;
	else
		*x = f->x + SHADOW, *y = f->y + f->h, *w = f->w > SHADOW ? f->w - SHADOW : 1, *h = SHADOW;   /* (to the menu's edge: the corner
		                                                                           is the right strip's) */
}

static void shadow_strips(Fx *f)
{
	Display *d = f->d;
	int scr = DefaultScreen(d);
	XRenderPictFormat *fmt = visual_format(d);
	for (int i = 0; i < 2; i++) {
		int x, y, w, h;
		shadow_rect(f, i, &x, &y, &w, &h);
		f->shadow_pm[i] = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)w, (unsigned)h, (unsigned)DefaultDepth(d, scr));
		f->shadow_pic[i] = XRenderCreatePicture(d, f->shadow_pm[i], fmt, 0, NULL);
		shadow_paint(d, f->under_pic, f->x, f->y, f->shadow_pic[i], x, y, w, h, i == 0);
		XSetWindowAttributes a = {0};
		a.override_redirect = True;
		a.background_pixmap = f->shadow_pm[i];
		f->shadow[i] = XCreateWindow(d, DefaultRootWindow(d), x, y, (unsigned)w, (unsigned)h, 0, CopyFromParent,
		                             InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixmap, &a);
	}
}

static void fx_repaint_shadows(Fx *f)
{
	Display *d = f->d;
	for (int i = 0; i < 2; i++) {
		if (!f->shadow[i] || !f->shadow_pic[i])
			continue;
		int sx, sy, sw, sh;
		shadow_rect(f, i, &sx, &sy, &sw, &sh);
		shadow_paint(d, f->under_pic, f->x, f->y, f->shadow_pic[i], sx, sy, sw, sh, i == 0);
		XSetWindowBackgroundPixmap(d, f->shadow[i], f->shadow_pm[i]);
		XClearWindow(d, f->shadow[i]);
	}
}

static void shadow_drop(Fx *f)
{
	for (int i = 0; i < 2; i++) {
		if (f->shadow[i])
			XDestroyWindow(f->d, f->shadow[i]);
		if (f->shadow_pic[i])
			XRenderFreePicture(f->d, f->shadow_pic[i]);
		if (f->shadow_pm[i])
			XFreePixmap(f->d, f->shadow_pm[i]);
		f->shadow[i] = None, f->shadow_pic[i] = 0, f->shadow_pm[i] = None;
	}
}

/* one of the windows under it has a moving picture */
static int over_moving(const Fx *f)
{
	for (int i = 0; i < f->nwatch; i++) {
		int k = watch_find(f->d, f->watch[i]);
		if (k >= 0 && watches[k].moving)
			return 1;
	}
	return 0;
}

/* all that's under it redirected, so that it can be read; 0 when it can't be */
static int go_live(Fx *f)
{
	if (over_moving(f))
		return f->live = 0;
	f->live = f->nwatch > 0;
	for (int i = 0; i < f->nwatch; i++) {
		int k = watch_find(f->d, f->watch[i]);
		if (k < 0 || !watch_redirect(&watches[k]))
			f->live = 0;
	}
	return f->live;
}

/* find the top-level windows visible under f (top-to-bottom occlusion cull via XFixes so hidden windows behind
 * maximized ones aren't redirected); stored bottom-to-top in f->watch[] */
static int watch_scan(Fx *f)   /* (1 when they aren't the ones there were) */
{
	if (!ext.ok || !f->d)
		return 0;
	Display *d = f->d;
	Window root = DefaultRootWindow(d), rt, par, *kids = NULL;
	unsigned nkids = 0;
	Window found[FX_WATCH_MAX];
	int nfound = 0;

	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	fx_xerr = 0;
	if (XQueryTree(d, root, &rt, &par, &kids, &nkids) && kids) {
		int start = (int)nkids - 1;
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
			if (is_shadow_win(w))
				continue;
			XWindowAttributes wa;
			fx_xerr = 0;
			if (!XGetWindowAttributes(d, w, &wa) || fx_xerr || wa.map_state != IsViewable || wa.class != InputOutput)
				continue;
			int wx = wa.x, wy = wa.y;
			int ww = wa.width + 2 * wa.border_width, wh = wa.height + 2 * wa.border_width;
			if (wx + ww <= f->x || wy + wh <= f->y || wx >= f->x + f->uw || wy >= f->y + f->uh)
				continue;
			/* (not one far larger than the screen: redirected, the server keeps a picture of all of it, and a
			   server that can't make one that large doesn't refuse, it crashes, and the whole session with it:
			   X.Org's 21.1.26 and XLibre's 25.2.4 both. What's behind the shadow over such a window just isn't
			   refreshed.) */
			if ((long)ww * wh > 4L * DisplayWidth(d, DefaultScreen(d)) * DisplayHeight(d, DefaultScreen(d)))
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
	int other = nnext != f->nwatch || memcmp(f->watch, next_watch, (size_t)nnext * sizeof *next_watch);
	memcpy(f->watch, next_watch, (size_t)nnext * sizeof *next_watch);
	f->nwatch = nnext;
	if (f->live)   /* (one that's come under it since: as the others are) */
		go_live(f);
	return other;
}

/* composite the live contents of watched windows into f->under over the rectangle (rx, ry, rw, rh) */
static void fx_composite_rect(Fx *f, int rx, int ry, int rw, int rh)
{
	if (!ext.ok || !f->d || !f->under_pic || !f->base_pic)
		return;
	int x0 = rx > f->x ? rx : f->x, y0 = ry > f->y ? ry : f->y;
	int x1 = rx + rw < f->x + f->uw ? rx + rw : f->x + f->uw;
	int y1 = ry + rh < f->y + f->uh ? ry + rh : f->y + f->uh;
	if (x1 <= x0 || y1 <= y0)
		return;
	Display *d = f->d;
	XRenderComposite(d, PictOpSrc, f->base_pic, None, f->under_pic, x0 - f->x, y0 - f->y, 0, 0, x0 - f->x, y0 - f->y,
	                 (unsigned)(x1 - x0), (unsigned)(y1 - y0));
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	for (int k = 0; k < f->nwatch; k++) {
		Window w = f->watch[k];
		XWindowAttributes wa;
		fx_xerr = 0;
		if (!XGetWindowAttributes(d, w, &wa) || fx_xerr || wa.map_state != IsViewable || wa.class != InputOutput)
			continue;
		int wx = wa.x, wy = wa.y;
		int ww = wa.width + 2 * wa.border_width, wh = wa.height + 2 * wa.border_width;
		int cx0 = wx > x0 ? wx : x0, cy0 = wy > y0 ? wy : y0;
		int cx1 = wx + ww < x1 ? wx + ww : x1, cy1 = wy + wh < y1 ? wy + wh : y1;
		if (cx1 <= cx0 || cy1 <= cy0)
			continue;
		XRenderPictFormat *fmt = XRenderFindVisualFormat(d, wa.visual);
		if (!fmt)
			continue;
		Pixmap pm = XCompositeNameWindowPixmap(d, w);
		if (!pm)
			continue;
		Picture src = XRenderCreatePicture(d, pm, fmt, 0, NULL);
		XserverRegion clip = XFixesCreateRegionFromWindow(d, w, WindowRegionBounding);
		XFixesSetPictureClipRegion(d, f->under_pic, wa.x + wa.border_width - f->x, wa.y + wa.border_width - f->y, clip);
		XRenderComposite(d, PictOpSrc, src, None, f->under_pic, cx0 - wx, cy0 - wy, 0, 0, cx0 - f->x, cy0 - f->y,
		                 (unsigned)(cx1 - cx0), (unsigned)(cy1 - cy0));
		XFixesSetPictureClipRegion(d, f->under_pic, 0, 0, None);
		XFixesDestroyRegion(d, clip);
		XRenderFreePicture(d, src);
		XFreePixmap(d, pm);
	}
	XSync(d, False);
	XSetErrorHandler(prev);
}

static void fx_composite_under(Fx *f, int full)
{
	if (full) {
		fx_composite_rect(f, f->x, f->y, f->uw, f->uh);
		return;
	}
	for (int i = 0; i < 2; i++) {
		if (!f->shadow[i])
			continue;
		int sx, sy, sw, sh;
		shadow_rect(f, i, &sx, &sy, &sw, &sh);
		fx_composite_rect(f, sx, sy, sw, sh);
	}
}

/* a window's changes taken note of: how many there have been, and 1 when one's beside a menu's shadow (what the shadow
   covers of a window that isn't redirected isn't drawn, so isn't reported) */
static int watch_beat(Watch *w, long now)
{
	Display *d = w->d;
	int near = 0, n = 0, wx, wy, own = is_own_win(w->win);   /* (a menu's own rows, lit and put out: nothing to do with it) */
	unsigned ww, wh, bw, dep;
	Window rt;
	XErrorHandler prev = XSetErrorHandler(quiet_xerr);
	fx_xerr = 0;
	XserverRegion part = XFixesCreateRegion(d, NULL, 0);
	XDamageSubtract(d, w->dmg, None, part);
	XRectangle *q = XFixesFetchRegion(d, part, &n);
	XFixesDestroyRegion(d, part);
	int there = XGetGeometry(d, w->win, &rt, &wx, &wy, &ww, &wh, &bw, &dep) && !fx_xerr;
	XSync(d, False);
	XSetErrorHandler(prev);
	for (int i = 0; there && !near && i < nactives; i++) {
		Fx *f = actives[i];
		for (int j = 0; f->d == d && !near && j < 2; j++) {
			int x, y, sw, sh;
			if (!f->shadow[j])
				continue;
			shadow_rect(f, j, &x, &y, &sw, &sh);
			x -= wx + (int)bw + SHADOW, y -= wy + (int)bw + SHADOW, sw += 2 * SHADOW, sh += 2 * SHADOW;
			for (int k = 0; q && !near && k < n; k++)
				near = q[k].x < x + sw && q[k].x + q[k].width > x && q[k].y < y + sh && q[k].y + q[k].height > y;
		}
	}
	if (q)
		XFree(q);
	w->dirty = 0;
	if (own || n <= 0)
		return 0;
	if (!w->redirected && now - w->since > SETTLE_MS)   /* (too long ago to be one movement with it) */
		w->beats = 0;
	if (!w->beats)
		w->since = now;
	if (++w->beats >= MOVING && !w->redirected)
		w->moving = 1;
	return near;
}

void fx_under_changed(Fx *f, Drawable src, int sx, int sy, int w, int h, int rx, int ry)
{
	if (!f->d || !f->under || f->live)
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
	for (int i = 0; i < 2; i++) {   /* (the strips it reaches, made again) */
		int x, y, sw, sh;
		shadow_rect(f, i, &x, &y, &sw, &sh);
		if (!f->shadow[i] || !f->shadow_pic[i] || x >= x1 || y >= y1 || x + sw <= x0 || y + sh <= y0)
			continue;
		shadow_paint(d, f->under_pic, f->x, f->y, f->shadow_pic[i], x, y, sw, sh, i == 0);
		XSetWindowBackgroundPixmap(d, f->shadow[i], f->shadow_pm[i]);
		XClearWindow(d, f->shadow[i]);
	}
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
	XGCValues gv = {.subwindow_mode = IncludeInferiors};
	GC gc = XCreateGC(d, f->under, GCSubwindowMode, &gv);
	XCopyArea(d, DefaultRootWindow(d), f->under, gc, x, y, (unsigned)cw, (unsigned)ch, 0, 0);
	int restored = recent_restore(d, f->under, x, y, cw, ch);
	f->base = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)cw, (unsigned)ch, depth);
	/* if the root wallpaper pixmap is published and covers this rect, keep it as the uncovered fallback */
	int have_base = 0;
	Atom xroot = XInternAtom(d, "_XROOTPMAP_ID", False), type;
	int pfmt;
	unsigned long nr, after;
	unsigned char *data = NULL;
	Pixmap root_pm = None;
	if (XGetWindowProperty(d, DefaultRootWindow(d), xroot, 0, 1, False, XA_PIXMAP, &type, &pfmt, &nr, &after, &data) ==
	        Success &&
	    data && pfmt == 32 && nr)
		root_pm = (Pixmap)((unsigned long *)data)[0];
	if (data)
		XFree(data);
	if (root_pm && x >= 0 && y >= 0) {
		Window rt;
		int gx, gy;
		unsigned gw, gh, gbw, gd;
		XErrorHandler prev = XSetErrorHandler(quiet_xerr);
		fx_xerr = 0;
		if (XGetGeometry(d, root_pm, &rt, &gx, &gy, &gw, &gh, &gbw, &gd) && !fx_xerr && gd == depth &&
		    (int)gw >= x + cw && (int)gh >= y + ch) {
			XCopyArea(d, root_pm, f->base, gc, x, y, (unsigned)cw, (unsigned)ch, 0, 0);
			XSync(d, False);
			if (!fx_xerr)
				have_base = 1;
		}
		XSetErrorHandler(prev);
	}
	if (!have_base)
		XCopyArea(d, f->under, f->base, gc, 0, 0, (unsigned)cw, (unsigned)ch, 0, 0);
	XFreeGC(d, gc);
	f->uw = cw, f->uh = ch;
	f->opened = now_ms();
	XRenderPictFormat *fmt = visual_format(d);
	f->under_pic = XRenderCreatePicture(d, f->under, fmt, 0, NULL);
	f->base_pic = XRenderCreatePicture(d, f->base, fmt, 0, NULL);
	active_add(f);
	f->fresh = !restored;
	if (ext_init(d)) {
		watch_scan(f);
		int all = f->nwatch > 0;   /* (redirected already, for a menu before: read as they are now) */
		for (int i = 0; i < f->nwatch; i++) {
			int k = watch_find(d, f->watch[i]);
			all = all && k >= 0 && watches[k].redirected;
		}
		if (restored == 2 && over_moving(f))   /* (what it'd fade in over is long gone: shown at once) */
			f->anim = FX_NONE;
		if ((all || restored == 2) && go_live(f) && restored != 1)
			fx_composite_under(f, 1);
	}
	if (shadow && !over_moving(f)) {
		shadow_strips(f);
		XMapRaised(d, f->shadow[0]);
		XMapRaised(d, f->shadow[1]);
	}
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
	int next = -1;
	/* what's changed under them, once a refresh */
	static long looked;
	int dirty = 0;
	for (int i = 0; i < nwatches; i++)
		dirty |= watches[i].dirty;
	if (dirty && now - looked < REFRESH_MS)
		next = (int)(REFRESH_MS - (now - looked));
	else if (dirty) {
		looked = now;
		for (int i = 0; i < nwatches; i++) {
			if (!watches[i].dirty)
				continue;
			int near = watch_beat(&watches[i], now);
			for (int j = 0; j < nactives; j++)
				for (int k = 0; k < actives[j]->nwatch; k++)
					if (actives[j]->d == watches[i].d && actives[j]->watch[k] == watches[i].win) {
						actives[j]->changed |= !actives[j]->live && watches[i].beats;
						if (actives[j]->live)
							actives[j]->dirty = 1;
						else if (near && !actives[j]->stale)
							actives[j]->stale = now;
					}
		}
	}
	for (int i = 0; i < nactives; i++) {
		Fx *f = actives[i];
		if (f->rescan && (!f->last_refresh || now - f->last_refresh >= REFRESH_MS)) {
			f->rescan = 0;
			f->last_refresh = now;
			if (watch_scan(f) && !f->live && !f->stale)   /* (something's come or gone: what's under the shadow isn't what it was) */
				f->stale = now;
		} else if (f->rescan && (next < 0 || next > REFRESH_MS))
			next = REFRESH_MS;
		if (over_moving(f)) {
			f->live = 0, f->stale = 0, f->dirty = 0;
			shadow_drop(f);
			continue;
		}
		if (f->stale && !f->live) {
			int left = (int)(SETTLE_MS - (now - f->stale));
			if (left > 0) {
				next = next < 0 || left < next ? left : next;
				continue;
			}
			f->stale = 0;
			if (f->shadow[0] && go_live(f))
				f->dirty = 1;
		}
		if (!f->dirty || !f->live)
			continue;
		fx_composite_under(f, fx_animating(f));
		fx_repaint_shadows(f);
		f->dirty = 0;
		f->fresh = 1;
		f->last_refresh = now;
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
	if (ext.ok && f->live && f->under_pic && (f->fresh || f->dirty))
		fx_composite_under(f, 1);
	for (int i = 0; i < f->nwatch; i++) {
		int k = watch_find(f->d, f->watch[i]);
		f->changed |= k >= 0 && watches[k].dirty && !is_own_win(f->watch[i]);
	}
	active_del(f);
	if (!nactives)
		watches_free();
	shadow_drop(f);
	if (f->frame_pic)
		XRenderFreePicture(f->d, f->frame_pic);
	if (f->frame)
		XFreePixmap(f->d, f->frame);
	if (f->base_pic)
		XRenderFreePicture(f->d, f->base_pic);
	if (f->base)
		XFreePixmap(f->d, f->base);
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
		recent[slot].old = f->changed && !f->live;
	}
	memset(f, 0, sizeof *f);
}

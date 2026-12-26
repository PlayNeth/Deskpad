/* The explorer's dealings with other programs through X: the clipboard (copied and cut files, the way
 * GNOME's, KDE's and Xfce's file managers read and write them) and drag and drop (XDND, version 5),
 * as a source and as a target. Files travel as text/uri-list. */
#define _GNU_SOURCE
#include "explorer.h"
#include "clip.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <ctype.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

static Display *dpy;
static Window me;
static Atom A_CLIPBOARD, A_TARGETS, A_UTF8, A_GNOME, A_URILIST, A_KDECUT, A_DATA, A_INCR;
static Atom A_MANAGER, A_SAVE;
static Atom A_AWARE, A_ENTER, A_POSITION, A_STATUS, A_LEAVE, A_DROP, A_FINISHED, A_SELECTION, A_TYPELIST;
static Atom A_COPY, A_MOVE, A_PRIVATE;

static const XselHooks *hooks;

/* (whether anyone has the clipboard: asked of the server at most once a second, the toolbar asking on
 * every redraw) */
static long owner_checked = -1;
static int owner_known;

/* ---------- uris ---------- */

/* the paths as "file:///..." lines, %-escaped; *len its length */
static char *uri_list(char **paths, int n, const char *head, const char *sep, size_t *len)
{
	size_t cap = strlen(head) + strlen(sep) + 1;
	for (int i = 0; i < n; i++)
		cap += strlen(paths[i]) * 3 + 16;
	char *out = malloc(cap), *o = out;
	if (!out)
		return NULL;
	o += sprintf(o, "%s", head);
	for (int i = 0; i < n; i++) {
		o += sprintf(o, "%sfile://", i ? sep : "");
		for (const unsigned char *p = (const unsigned char *)paths[i]; *p; p++)
			if (isalnum(*p) || strchr("/-_.~!$&'()*+,;=:@", *p))
				*o++ = (char)*p;
			else
				o += sprintf(o, "%%%02X", *p);
	}
	o += sprintf(o, "%s", sep);   /* (text/uri-list ends each line with CRLF; the last too) */
	*len = (size_t)(o - out);
	return out;
}

/* text/uri-list (or plain paths, a line each) back to paths; returns how many (only local files) */
static int parse_uris(const char *text, size_t len, char ***out)
{
	int n = 0, cap = 16;
	char **v = malloc((size_t)cap * sizeof *v);
	if (!v)
		return 0;
	const char *p = text, *end = text + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		size_t l = (size_t)((nl ? nl : end) - p);
		char line[3 * PATH_MAX + 64];   /* (%-escaped: three bytes for one) */
		if (l < sizeof line) {
			memcpy(line, p, l);
			line[l] = 0;
			line[strcspn(line, "\r")] = 0;
			const char *u = line;
			if (!strncmp(u, "file://", 7)) {
				u += 7;
				if (strncmp(u, "localhost/", 10) == 0)
					u += 9;
			}
			if (*u == '/') {
				char path[4200], *o = path;
				for (const char *q = u; *q && o < path + sizeof path - 1; q++) {
					int h1, h2;
					if (*q == '%' && (h1 = hexval((unsigned char)q[1])) >= 0 && (h2 = hexval((unsigned char)q[2])) >= 0) {
						*o++ = (char)(h1 * 16 + h2);
						q += 2;
					} else
						*o++ = *q;
				}
				*o = 0;
				while (o > path + 1 && o[-1] == '/')   /* (a folder's: its name comes before it) */
					*--o = 0;
				if (n == cap) {
					cap *= 2;
					char **nv = realloc(v, (size_t)cap * sizeof *nv);
					if (!nv)
						break;
					v = nv;
				}
				if ((v[n] = strdup(path)))
					n++;
			}
		}
		p = nl ? nl + 1 : end;
	}
	*out = v;
	return n;
}

void xsel_free_paths(char **v, int n)
{
	for (int i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

/* ---------- serving what we own: the clipboard, and the dragged files ---------- */

static char **clip_paths, **drag_paths;
static int clip_n, clip_cut, drag_n;

static void free_list(char ***v, int *n)
{
	xsel_free_paths(*v, *n);
	*v = NULL;
	*n = 0;
}

static char **copy_list(char **paths, int n)
{
	char **v = calloc((size_t)(n ? n : 1), sizeof *v);
	for (int i = 0; v && i < n; i++)
		v[i] = strdup(paths[i] ? paths[i] : "");
	return v;
}

static void (*drag_ready)(void);

/* what's dragged may not be there yet (files coming out of an archive): told when the target asks for it, to
   finish before it's answered */
void xsel_drag_ready(void (*fn)(void))
{
	drag_ready = fn;
}

static void serve(XSelectionRequestEvent *r)
{
	XSelectionEvent ev = {.type = SelectionNotify, .display = r->display, .requestor = r->requestor,
	                      .selection = r->selection, .target = r->target, .property = None, .time = r->time};
	Atom prop = r->property ? r->property : r->target;   /* (an old client: the target names the property) */
	int is_clip = r->selection == A_CLIPBOARD;
	char **paths = is_clip ? clip_paths : drag_paths;
	int n = is_clip ? clip_n : drag_n;
	if (!is_clip && drag_ready && r->target != A_TARGETS)
		drag_ready();
	if (paths && n) {
		if (r->target == A_TARGETS) {
			Atom t[] = {A_TARGETS, A_GNOME, A_URILIST, A_KDECUT, A_UTF8, XA_STRING};
			XChangeProperty(dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *)t,
			                is_clip ? 6 : 3);
			ev.property = prop;
		} else if (r->target == A_GNOME || r->target == A_URILIST) {
			size_t len;
			char *d = r->target == A_GNOME ? uri_list(paths, n, is_clip && clip_cut ? "cut\n" : "copy\n", "\n", &len)
			                               : uri_list(paths, n, "", "\r\n", &len);
			if (d) {
				if (r->target == A_GNOME && len)   /* (no newline after the last one, as Nautilus writes it) */
					len--;
				XChangeProperty(dpy, r->requestor, prop, r->target, 8, PropModeReplace, (unsigned char *)d, (int)len);
				free(d);
				ev.property = prop;
			}
		} else if (r->target == A_KDECUT && is_clip) {
			XChangeProperty(dpy, r->requestor, prop, A_KDECUT, 8, PropModeReplace,
			                (const unsigned char *)(clip_cut ? "1" : "0"), 1);
			ev.property = prop;
		} else if (r->target == A_UTF8 || r->target == XA_STRING) {   /* (text: the paths, a line each) */
			size_t total = 1;
			for (int i = 0; i < n; i++)
				total += strlen(paths[i]) + 1;
			char *d = malloc(total), *o = d;
			for (int i = 0; d && i < n; i++)
				o += sprintf(o, "%s%s", i ? "\n" : "", paths[i]);
			if (d) {
				XChangeProperty(dpy, r->requestor, prop, r->target, 8, PropModeReplace, (unsigned char *)d,
				                (int)(o - d));
				free(d);
				ev.property = prop;
			}
		}
	}
	XSendEvent(dpy, r->requestor, False, 0, (XEvent *)&ev);
}

/* ---------- the clipboard ---------- */

static unsigned long clip_sets;

unsigned long xsel_clip_mark(void)
{
	return XGetSelectionOwner(dpy, A_CLIPBOARD) ^ clip_sets << 32;
}

void xsel_clip_set(char **paths, int n, int cut)
{
	clip_sets++;
	free_list(&clip_paths, &clip_n);
	if (n) {
		clip_paths = copy_list(paths, n);
		clip_n = clip_paths ? n : 0;
		clip_cut = cut;
	}
	XSetSelectionOwner(dpy, A_CLIPBOARD, clip_n ? me : None, CurrentTime);
	owner_checked = -1;
	if (clip_n && XGetSelectionOwner(dpy, A_CLIPBOARD) != me)
		free_list(&clip_paths, &clip_n);
}

int xsel_clip_mine(char ***paths, int *cut)
{
	if (!clip_n || XGetSelectionOwner(dpy, A_CLIPBOARD) != me)
		return 0;
	*paths = clip_paths;
	*cut = clip_cut;
	return clip_n;
}


int xsel_clip_has_owner(void)
{
	long now = now_ms();
	if (owner_checked < 0 || now - owner_checked >= 1000) {
		owner_known = XGetSelectionOwner(dpy, A_CLIPBOARD) != None;
		owner_checked = now;
	}
	return owner_known;
}

/* asking another program: GNOME's form first (it says copy or cut), then a plain list */
static void (*clip_cb)(char **paths, int n, int cut);
static int clip_asking;   /* 1: GNOME's form asked for; 2: the uri list */

/* an answer too big for one property comes in pieces (INCR): each put on our window, taken, until an
 * empty one */
static struct { int on; Atom selection; char *buf; size_t len, cap; } incr;
static long clip_asked_at;

int xsel_clip_get(void (*cb)(char **paths, int n, int cut))
{
	if (clip_asking && now_ms() - clip_asked_at > 5000) {   /* (an answer that never came: given up on) */
		clip_asking = 0;
		incr.on = 0;
		free(incr.buf);
		incr.buf = NULL;
		incr.len = incr.cap = 0;
	}
	if (XGetSelectionOwner(dpy, A_CLIPBOARD) == None || clip_asking)
		return -1;
	clip_asked_at = now_ms();
	clip_cb = cb;
	clip_asking = 1;
	XConvertSelection(dpy, A_CLIPBOARD, A_GNOME, A_DATA, me, CurrentTime);
	return 0;
}

static char *read_prop(Window w, Atom prop, Atom *type, size_t *len)
{
	Atom t;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, w, prop, 0, 0x1000000, True, AnyPropertyType, &t, &fmt, &n, &after, &data) != Success)
		return NULL;
	*type = t;
	if (!data || t == A_INCR || fmt != 8) {   /* (in pieces: more than a few MB of names; not taken) */
		if (data)
			XFree(data);
		return NULL;
	}
	char *out = malloc(n + 1);
	if (out) {
		memcpy(out, data, n);
		out[n] = 0;
		*len = n;
	}
	XFree(data);
	return out;
}

static void drop_got(char *text, size_t len);
static int drop_pending(void);

/* the answer, whole: to the drop, or to the paste that asked */
static void deliver(Atom selection, char *text, size_t len)
{
	if (selection == A_SELECTION) {
		if (drop_pending())   /* (one asked for by a drop: not a stray answer, nor a second one) */
			drop_got(text, len);
		return;
	}
	if (selection != A_CLIPBOARD || !clip_asking)
		return;
	if (!text && clip_asking == 1) {   /* (no GNOME form: the plain list) */
		clip_asking = 2;
		XConvertSelection(dpy, A_CLIPBOARD, A_URILIST, A_DATA, me, CurrentTime);
		return;
	}
	int cut = 0;
	const char *body = text ? text : "";
	size_t bl = len;
	if (text && clip_asking == 1) {   /* "copy\n" or "cut\n", then the uris */
		cut = !strncmp(text, "cut\n", 4) || !strcmp(text, "cut");
		const char *nl = memchr(text, '\n', len);
		body = nl ? nl + 1 : text + len;
		bl = len - (size_t)(body - text);
	}
	clip_asking = 0;
	char **v = NULL;
	int n = text ? parse_uris(body, bl, &v) : 0;
	if (clip_cb)
		clip_cb(v, n, cut);
	xsel_free_paths(v, n);
}


static void got_selection(XSelectionEvent *e)
{
	Atom type = None;
	size_t len = 0;
	char *text = e->property ? read_prop(me, e->property, &type, &len) : NULL;
	if (type == A_INCR && !text) {
		incr.on = 1;   /* (deleting the property, just done, tells the owner to start) */
		incr.selection = e->selection;
		incr.len = 0;
		return;
	}
	deliver(e->selection, text, len);
	free(text);
}

static void incr_piece(void)
{
	Atom t;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, me, A_DATA, 0, 0x1000000, True, AnyPropertyType, &t, &fmt, &n, &after, &data) != Success) {
		free(incr.buf);
		incr.buf = NULL;
		incr.len = incr.cap = 0;
		incr.on = 0;
		deliver(incr.selection, NULL, 0);
		return;
	}
	if (n == 0 || fmt != 8) {   /* (the end) */
		if (data)
			XFree(data);
		incr.on = 0;
		char *whole = incr.buf;
		size_t len = incr.len;
		incr.buf = NULL;
		incr.len = incr.cap = 0;
		if (whole)
			whole[len] = 0;
		deliver(incr.selection, whole, len);
		free(whole);
		return;
	}
	if (incr.len + n + 1 > incr.cap) {
		size_t cap = (incr.len + n + 1) * 2;
		char *nb = cap < (size_t)64 << 20 ? realloc(incr.buf, cap) : NULL;   /* (64 MB of names: enough) */
		if (!nb) {
			free(incr.buf);
			incr.buf = NULL;
			incr.len = incr.cap = 0;
			incr.on = 0;
			XFree(data);
			deliver(incr.selection, NULL, 0);
			return;
		}
		incr.buf = nb;
		incr.cap = cap;
	}
	memcpy(incr.buf + incr.len, data, n);
	incr.len += n;
	XFree(data);
}

/* ---------- when the explorer closes: what's on the clipboard stays there ---------- */

/* a clipboard manager (if one runs) takes a copy; otherwise a little process of our own keeps
 * answering for the clipboard until something else takes it */
static int keeper_error(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;
	return 0;
}

void xsel_handoff(void)
{
	if (!clip_n || XGetSelectionOwner(dpy, A_CLIPBOARD) != me)
		return;
	if (XGetSelectionOwner(dpy, A_MANAGER) != None) {
		XConvertSelection(dpy, A_MANAGER, A_SAVE, None, me, CurrentTime);
		XFlush(dpy);
		for (int waited = 0; waited < 3000;) {   /* (it asks for our targets meanwhile: answered) */
			while (XPending(dpy)) {
				XEvent e;
				XNextEvent(dpy, &e);
				if (e.type == SelectionRequest && e.xselectionrequest.owner == me)
					serve(&e.xselectionrequest);
				else if (e.type == SelectionNotify && e.xselection.selection == A_MANAGER)
					return;   /* (saved, or refused: either way, done) */
			}
			struct timespec ts = {0, 20 * 1000000L};
			nanosleep(&ts, NULL);
			waited += 20;
		}
		return;
	}
	/* the keeper: its own connection, its own window; gone when another program takes the clipboard */
	if (!clip_detach(ConnectionNumber(dpy)))
		return;
	Display *d = XOpenDisplay(NULL);
	if (!d)
		_exit(1);
	XSetErrorHandler(keeper_error);   /* (an asker gone in the middle isn't the end of the clipboard) */
	dpy = d;
	me = XCreateSimpleWindow(d, DefaultRootWindow(d), -10, -10, 1, 1, 0, 0, 0);
	A_CLIPBOARD = XInternAtom(d, "CLIPBOARD", False);
	A_TARGETS = XInternAtom(d, "TARGETS", False);
	A_UTF8 = XInternAtom(d, "UTF8_STRING", False);
	A_GNOME = XInternAtom(d, "x-special/gnome-copied-files", False);
	A_URILIST = XInternAtom(d, "text/uri-list", False);
	A_KDECUT = XInternAtom(d, "application/x-kde-cutselection", False);
	XSetSelectionOwner(d, A_CLIPBOARD, me, CurrentTime);
	if (XGetSelectionOwner(d, A_CLIPBOARD) != me)
		_exit(0);
	for (;;) {
		XEvent e;
		XNextEvent(d, &e);
		if (e.type == SelectionRequest)
			serve(&e.xselectionrequest);
		else if (e.type == SelectionClear)
			_exit(0);
	}
}

/* ---------- drag and drop: the floating ghost preview ---------- */

#define GHOST_ICON 32
#define GHOST_CELL_W 84
#define GHOST_LABEL_W 76

static struct {
	char icon[512];
	char label[256];
	int count;
	int set;
} preview;

static struct {
	Window win;
	Surface surf;
	Pixmap snap;         /* screen snapshot captured once at drag start (for smooth XRender alpha) */
	int snap_w, snap_h;
	Picture alpha_pic;   /* ~53% alpha mask (matches Desktop's drag ghost) */
	int gx, gy, w, h;
	int visible, mapped;
	int badge;           /* 0: none (move), 1: copy (+), 2: cannot drop */
	int ix, iy;          /* icon top-left inside ghost */
	int bx, by, bw, bh;  /* label pill rect inside ghost */
	char lines[2][256];
	int nlines;
	char icon[512];
	int count;
	int cbx, cby, cbw, cbh;   /* optional multi-item count badge */
	uint8_t alpha[GHOST_ICON * GHOST_ICON];
	int has_alpha;
} ghost;

void xsel_drag_preview(const char *icon, const char *label, int count)
{
	snprintf(preview.icon, sizeof preview.icon, "%s", icon ? icon : "");
	snprintf(preview.label, sizeof preview.label, "%s", label ? label : "");
	preview.count = count > 0 ? count : 1;
	preview.set = 1;
}

static void ghost_extract_alpha(const uint32_t *px, uint8_t *out, int n)
{
	int i = 0;
#ifdef __SSE2__
	for (; i + 16 <= n; i += 16) {
		__m128i a0 = _mm_srli_epi32(_mm_loadu_si128((const __m128i *)(px + i + 0)), 24);
		__m128i a1 = _mm_srli_epi32(_mm_loadu_si128((const __m128i *)(px + i + 4)), 24);
		__m128i a2 = _mm_srli_epi32(_mm_loadu_si128((const __m128i *)(px + i + 8)), 24);
		__m128i a3 = _mm_srli_epi32(_mm_loadu_si128((const __m128i *)(px + i + 12)), 24);
		__m128i p01 = _mm_packs_epi32(a0, a1);
		__m128i p23 = _mm_packs_epi32(a2, a3);
		_mm_storeu_si128((__m128i *)(out + i), _mm_packus_epi16(p01, p23));
	}
#endif
	for (; i < n; i++)
		out[i] = (uint8_t)(px[i] >> 24);
}

static void ghost_load_alpha(const char *icon_name)
{
	ghost.has_alpha = 0;
	uint32_t px[GHOST_ICON * GHOST_ICON];
	if (icons_pixels(icon_name, GHOST_ICON, px)) {
		ghost_extract_alpha(px, ghost.alpha, GHOST_ICON * GHOST_ICON);
		ghost.has_alpha = 1;
		return;
	}
	Picture p = icons_lookup(icon_name, GHOST_ICON);
	if (!p)
		return;
	XRenderPictFormat *fmt = XRenderFindStandardFormat(dpy, PictStandardARGB32);
	if (!fmt)
		return;
	if (draw_pct != 100)   /* (scaled: the icon drawn whole, its window the cell's shape) */
		return;
	Pixmap pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), GHOST_ICON, GHOST_ICON, 32);
	Picture pic = XRenderCreatePicture(dpy, pm, fmt, 0, NULL);
	XRenderColor zero = {0, 0, 0, 0};
	XRenderFillRectangle(dpy, PictOpSrc, pic, &zero, 0, 0, GHOST_ICON, GHOST_ICON);
	dcomposite(PictOpOver, p, None, pic, 0, 0, 0, 0, 0, 0, GHOST_ICON, GHOST_ICON);
	XImage *im = XGetImage(dpy, pm, 0, 0, GHOST_ICON, GHOST_ICON, AllPlanes, ZPixmap);
	if (im) {
		if (im->bits_per_pixel == 32 && im->byte_order == LSBFirst) {
			for (int y = 0; y < GHOST_ICON; y++)
				ghost_extract_alpha((const uint32_t *)(im->data + (size_t)y * (size_t)im->bytes_per_line),
				                    ghost.alpha + y * GHOST_ICON, GHOST_ICON);
		} else {
			for (int y = 0; y < GHOST_ICON; y++)
				for (int x = 0; x < GHOST_ICON; x++)
					px[y * GHOST_ICON + x] = (uint32_t)XGetPixel(im, x, y);
			ghost_extract_alpha(px, ghost.alpha, GHOST_ICON * GHOST_ICON);
		}
		ghost.has_alpha = 1;
		XDestroyImage(im);
	}
	XRenderFreePicture(dpy, pic);
	XFreePixmap(dpy, pm);
}

/* a name's lines, maxw wide and at most max of them, the last ending in "..." when there's more; how many it took */
int xsel_wrap_label(BFont *f, const char *s, int maxw, char lines[][256], int max)
{
	int n = 0;
	while (*s && n < max) {
		int len = (int)strlen(s), take = font_line(f, s, len, maxw);
		if (n == max - 1 && take < len) {
			int k = 0, next = 0, room = maxw - font_width(f, "...", 3);
			do {   /* (whole characters) */
				k = next++;
				while (next < len && (s[next] & 0xc0) == 0x80)
					next++;
			} while (next <= len && font_width(f, s, next) <= room);
			snprintf(lines[n++], 256, "%.*s...", k, s);
			break;
		}
		snprintf(lines[n++], 256, "%.*s", take, s);
		s += take;
		while (*s == ' ' || *s == '\n')
			s++;
	}
	return n;
}

static void ghost_apply_shape(void)
{
	if (!ghost.win)
		return;
	Pixmap mask = XCreatePixmap(dpy, ghost.win, (unsigned)dpx(ghost.w), (unsigned)dpx(ghost.h), 1);
	GC mgc = XCreateGC(dpy, mask, 0, NULL);
	XSetForeground(dpy, mgc, 0);
	dfillrect(mask, mgc, 0, 0, ghost.w, ghost.h);
	XSetForeground(dpy, mgc, 1);
	XRectangle rects[GHOST_ICON * GHOST_ICON / 2];
	int nrects = 0;
	for (int y = 0; y < GHOST_ICON; y++) {
		int x = 0;
		while (x < GHOST_ICON) {
			if (ghost.has_alpha && ghost.alpha[y * GHOST_ICON + x] < 48) {
				x++;
				continue;
			}
			int x0 = x;
			while (x < GHOST_ICON && (!ghost.has_alpha || ghost.alpha[y * GHOST_ICON + x] >= 48))
				x++;
			rects[nrects++] = (XRectangle){(short)dpx(ghost.ix + x0), (short)dpx(ghost.iy + y),
			                               (unsigned short)dpw(ghost.ix + x0, x - x0), (unsigned short)dpw(ghost.iy + y, 1)};
		}
	}
	if (nrects > 0)
		XFillRectangles(dpy, mask, mgc, rects, nrects);
	if (ghost.badge == 1 || ghost.badge == 2)
		dfillrect(mask, mgc, ghost.ix + GHOST_ICON - 11, ghost.iy + GHOST_ICON - 11, 11, 11);
	if (ghost.count > 1 && ghost.cbw > 0)
		dfillrect(mask, mgc, ghost.cbx, ghost.cby, ghost.cbw, ghost.cbh);
	if (ghost.bw > 0 && ghost.bh > 0)
		dfillrect(mask, mgc, ghost.bx, ghost.by, ghost.bw, ghost.bh);
	XFreeGC(dpy, mgc);
	XShapeCombineMask(dpy, ghost.win, ShapeBounding, 0, 0, mask, ShapeSet);
	XShapeCombineRectangles(dpy, ghost.win, ShapeInput, 0, 0, NULL, 0, ShapeSet, 0);
	XFreePixmap(dpy, mask);
}

static void ghost_paint(void)
{
	if (!ghost.win)
		return;
	surface_ensure(&ghost.surf, ghost.w, ghost.h);
	if (ghost.snap) {
		int sx = ghost.gx < 0 ? 0 : ghost.gx;
		int sy = ghost.gy < 0 ? 0 : ghost.gy;
		int cw = sx + ghost.w <= ghost.snap_w ? ghost.w : ghost.snap_w - sx;
		int ch = sy + ghost.h <= ghost.snap_h ? ghost.h : ghost.snap_h - sy;
		if (cw > 0 && ch > 0)
			dcopy(ghost.snap, ghost.surf.pm, draw_gc(), sx, sy, cw, ch, 0, 0);
	} else
		fill(ghost.surf.pm, 0, 0, ghost.w, ghost.h, C_DESKTOP);

	Picture p = icons_lookup(ghost.icon, GHOST_ICON);
	if (p && ghost.alpha_pic && draw_pct == 100)
		dcomposite(PictOpOver, p, ghost.alpha_pic, ghost.surf.pic, 0, 0, 0, 0, ghost.ix, ghost.iy, GHOST_ICON, GHOST_ICON);
	else if (p)
		icons_draw(&ghost.surf, p, ghost.ix, ghost.iy, GHOST_ICON);

	/* action badge at bottom-right of the icon */
	if (ghost.badge == 1 || ghost.badge == 2) {
		int bx = ghost.ix + GHOST_ICON - 11, by = ghost.iy + GHOST_ICON - 11;
		fill(ghost.surf.pm, bx, by, 11, 11, C_WINDOW);
		XSetForeground(dpy, draw_gc(), pixel(C_TEXT));
		drect(ghost.surf.pm, draw_gc(), bx, by, 10, 10);
		if (ghost.badge == 1) {
			XSetForeground(dpy, draw_gc(), pixel((RGB){0, 112, 0}));
			dline(ghost.surf.pm, draw_gc(), bx + 5, by + 2, bx + 5, by + 8);
			dline(ghost.surf.pm, draw_gc(), bx + 2, by + 5, bx + 8, by + 5);
		} else {
			XSetForeground(dpy, draw_gc(), pixel((RGB){192, 0, 0}));
			darc(ghost.surf.pm, draw_gc(), bx + 2, by + 2, 6, 6, 0, 360 * 64, 0);
			dline(ghost.surf.pm, draw_gc(), bx + 3, by + 7, bx + 7, by + 3);
		}
	}
	/* multi-item count badge at top-right of the icon */
	if (ghost.count > 1 && ghost.cbw > 0) {
		BFont *bf = ui_font(1);
		char num[32];
		snprintf(num, sizeof num, "%d", ghost.count);
		fill(ghost.surf.pm, ghost.cbx, ghost.cby, ghost.cbw, ghost.cbh, C_SELECT);
		XSetForeground(dpy, draw_gc(), pixel(C_HILIGHT));
		drect(ghost.surf.pm, draw_gc(), ghost.cbx, ghost.cby, ghost.cbw - 1, ghost.cbh - 1);
		int ntw = font_width(bf, num, -1);
		int nty = ghost.cby + (ghost.cbh - font_height(bf)) / 2 + font_ascent(bf);
		font_draw(bf, &ghost.surf, ghost.cbx + (ghost.cbw - ntw) / 2, nty, C_SELTEXT, num, -1);
	}
	/* translucent navy label pill + soft ghost-white text (identical to Desktop) */
	BFont *f = ui_font(0);
	int lh = font_height(f);
	if (ghost.bw > 0 && ghost.bh > 0) {
		XRenderColor gpill = {0x0000, 0x0000, 0x8000 / 3, 0x5800};
		XRenderFillRectangle(dpy, PictOpOver, ghost.surf.pic, &gpill, dpx(ghost.bx), dpx(ghost.by),
		                     (unsigned)dpw(ghost.bx, ghost.bw), (unsigned)dpw(ghost.by, ghost.bh));
		for (int k = 0; k < ghost.nlines; k++) {
			int w = font_width(f, ghost.lines[k], -1);
			int tx = (ghost.w - w) / 2;
			int ty = ghost.by + 1 + k * lh + font_ascent(f);
			font_draw(f, &ghost.surf, tx, ty, (RGB){230, 236, 255}, ghost.lines[k], -1);
		}
	}
	XSetWindowBackgroundPixmap(dpy, ghost.win, ghost.surf.pm);
	XClearWindow(dpy, ghost.win);
}

static void ghost_move(int xr, int yr)
{
	if (!ghost.win)
		return;
	int sw, sh;
	ui_screen_size(&sw, &sh);
	int gx = xr + 14, gy = yr + 16;
	if (gx + ghost.w > sw)
		gx = xr - ghost.w - 10;
	if (gy + ghost.h > sh)
		gy = yr - ghost.h - 10;
	if (gx < 0)
		gx = 0;
	if (gy < 0)
		gy = 0;
	ghost.gx = gx, ghost.gy = gy;
	if (ghost.visible) {
		ghost_paint();
		ui_uncovering(1);
		XMoveWindow(dpy, ghost.win, dpx(gx), dpx(gy));
		ui_uncovering(0);
	}
}

static void ghost_set_badge(int badge)
{
	if (ghost.badge == badge)
		return;
	ghost.badge = badge;
	if (ghost.win) {
		ghost_apply_shape();
		if (ghost.visible)
			ghost_paint();
	}
}

static void ghost_hide(void)
{
	if (ghost.win) {
		ui_uncovering(1);
		XDestroyWindow(dpy, ghost.win);
		ui_uncovering(0);
		ghost.win = None;
	}
	if (ghost.snap) {
		XFreePixmap(dpy, ghost.snap);
		ghost.snap = None;
	}
	surface_free(&ghost.surf);
	ghost.mapped = 0;
	ghost.visible = 0;
}

void xsel_drag_ghost_visible(int on)
{
	if (!ghost.win || ghost.visible == (on != 0))
		return;
	ghost.visible = on != 0;
	if (ghost.visible && !ghost.mapped) {
		ghost_paint();
		XMoveWindow(dpy, ghost.win, dpx(ghost.gx), dpx(ghost.gy));
		XMapRaised(dpy, ghost.win);
		ghost.mapped = 1;
	} else if (!ghost.visible && ghost.mapped) {
		ui_uncovering(1);
		XUnmapWindow(dpy, ghost.win);
		ui_uncovering(0);
		ghost.mapped = 0;
	}
}

static void ghost_show(const char *path0, int n)
{
	ghost_hide();
	const char *ic = preview.set && *preview.icon ? preview.icon : NULL;
	const char *lb = preview.set && *preview.label ? preview.label : NULL;
	int cnt = preview.set ? preview.count : n;
	preview.set = 0;
	if (!ic) {
		struct stat st;
		ic = (path0 && stat(path0, &st) == 0 && S_ISDIR(st.st_mode)) ? "folder" : "text-x-generic";
	}
	if (!lb) {
		const char *sl = path0 ? strrchr(path0, '/') : NULL;
		lb = sl && sl[1] ? sl + 1 : (path0 ? path0 : "");
	}
	snprintf(ghost.icon, sizeof ghost.icon, "%s", ic);
	ghost.count = cnt > 0 ? cnt : 1;

	BFont *f = ui_font(0);
	ghost.nlines = xsel_wrap_label(f, lb, GHOST_LABEL_W, ghost.lines, 2);
	int lh = font_height(f), tw = 0;
	for (int k = 0; k < ghost.nlines; k++) {
		int w = font_width(f, ghost.lines[k], -1);
		if (w > tw)
			tw = w;
	}
	ghost.w = GHOST_CELL_W;
	ghost.ix = (ghost.w - GHOST_ICON) / 2;
	ghost.iy = 2;
	ghost.bw = tw > 0 ? tw + 4 : 0;
	ghost.bh = ghost.nlines > 0 ? ghost.nlines * lh + 2 : 0;
	ghost.bx = (ghost.w - ghost.bw) / 2;
	ghost.by = ghost.iy + GHOST_ICON + 3;
	ghost.h = ghost.by + ghost.bh + 2;
	ghost.cbw = 0;
	if (ghost.count > 1) {
		char num[32];
		snprintf(num, sizeof num, "%d", ghost.count);
		ghost.cbw = font_width(ui_font(1), num, -1) + 8;
		if (ghost.cbw < 16)
			ghost.cbw = 16;
		ghost.cbh = font_height(ui_font(1)) + 2;
		ghost.cbx = ghost.ix + GHOST_ICON - ghost.cbw / 2;
		if (ghost.cbx + ghost.cbw > ghost.w)
			ghost.cbx = ghost.w - ghost.cbw;
		ghost.cby = 0;
	}
	ghost.badge = 2;
	ghost_load_alpha(ghost.icon);
	if (!ghost.alpha_pic) {
		XRenderColor ga = {0x8800, 0x8800, 0x8800, 0x8800};
		ghost.alpha_pic = XRenderCreateSolidFill(dpy, &ga);
	}

	/* capture the root screen once before mapping ghost.win so translucent XRender blends seamlessly */
	int sw, sh;
	ui_screen_size(&sw, &sh);
	int scr = DefaultScreen(dpy);
	ghost.snap = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)dpx(sw), (unsigned)dpx(sh),
	                           (unsigned)DefaultDepth(dpy, scr));
	if (ghost.snap) {
		XGCValues gv = {.subwindow_mode = IncludeInferiors};
		GC sgc = XCreateGC(dpy, DefaultRootWindow(dpy), GCSubwindowMode, &gv);
		dcopy(DefaultRootWindow(dpy), ghost.snap, sgc, 0, 0, sw, sh, 0, 0);
		XFreeGC(dpy, sgc);
		ghost.snap_w = sw, ghost.snap_h = sh;
	}

	XSetWindowAttributes swa = {.override_redirect = True, .save_under = True};
	ghost.win = XCreateWindow(dpy, DefaultRootWindow(dpy), -1000, -1000, (unsigned)dpx(ghost.w), (unsigned)dpx(ghost.h), 0,
	                          CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder, &swa);
	if (!ghost.win) {
		ghost_hide();
		return;
	}
	ghost_apply_shape();
	ghost.visible = 1;
	Window rret, cret;
	int xr = 0, yr = 0, wx = 0, wy = 0;
	unsigned mask = 0;
	if (XQueryPointer(dpy, DefaultRootWindow(dpy), &rret, &cret, &xr, &yr, &wx, &wy, &mask))
		ghost_move(dlx(xr), dlx(yr));
	XMapRaised(dpy, ghost.win);
	ghost.mapped = 1;
}

/* ---------- drag and drop: the source ---------- */

static struct {
	int on;
	Window target;       /* the XDND-aware window under the pointer, or None */
	int version, accepted, waiting, again, let_go, dropped;   /* (let_go: the target's yet to say what it's over) */
	Atom action, want;
	int x, y;
	Time time;
	Cursor yes, no;
	void (*finished)(void);
} src;

/* (the last answer, by the top-level window it was under: the same window, the same answer, without
 * asking down its tree on every move) */
static Window cache_top = None, cache_aware = None;
static int cache_version;

static Window aware_at(int x, int y, int *version)
{
	Window root = DefaultRootWindow(dpy), w = root, child, top = None;
	int lx, ly;
	if (XTranslateCoordinates(dpy, root, root, x, y, &lx, &ly, &top) && top != None && top == cache_top) {
		*version = cache_version;
		return cache_aware;
	}
	cache_top = top;
	cache_aware = None;
	cache_version = 0;
	for (int depth = 0; depth < 16; depth++) {
		if (!XTranslateCoordinates(dpy, root, w, x, y, &lx, &ly, &child) || child == None)
			return None;
		w = child;
		Atom t;
		int fmt;
		unsigned long n, after;
		unsigned char *data = NULL;
		if (XGetWindowProperty(dpy, w, A_AWARE, 0, 1, False, XA_ATOM, &t, &fmt, &n, &after, &data) == Success && data &&
		    n == 1 && fmt == 32) {
			*version = (int)*(Atom *)data;
			XFree(data);
			cache_aware = *version >= 3 ? w : None;
			cache_version = *version;
			return cache_aware;
		}
		if (data)
			XFree(data);
	}
	return None;
}

static void send_msg(Window to, Atom type, long l0, long l1, long l2, long l3, long l4)
{
	XClientMessageEvent m = {.type = ClientMessage, .display = dpy, .window = to, .message_type = type, .format = 32};
	m.data.l[0] = l0, m.data.l[1] = l1, m.data.l[2] = l2, m.data.l[3] = l3, m.data.l[4] = l4;
	XSendEvent(dpy, to, False, NoEventMask, (XEvent *)&m);
}

/* one of ours under the pointer (another explorer window): it gets "private", meaning "do as Windows did:
 * move on the same disk, copy to another" */
static int is_explorer(Window w)
{
	XClassHint ch;
	int r = 0;
	if (XGetClassHint(dpy, w, &ch)) {
		r = ch.res_name && !strcmp(ch.res_name, "deskpad-explorer");   /* (res_class: "Deskpad") */
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	return r;
}

static void src_position(void)
{
	if (src.waiting) {   /* (one position at a time: the next when its status comes back) */
		src.again = 1;
		return;
	}
	send_msg(src.target, A_POSITION, (long)me, 0, (long)((src.x << 16) | (src.y & 0xffff)), (long)src.time, (long)src.want);
	src.waiting = 1;
	src.again = 0;
}

static void src_gave_up(void *arg);

static void src_end(void)
{
	ui_timer_cancel(src_gave_up, NULL);
	ghost_hide();
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	src.on = 0;
	if (src.finished)
		src.finished();
}

static void src_motion(int lx, int ly, unsigned state, Time t)   /* (logical; the protocol's in the screen's) */
{
	int x = dpx(lx), y = dpx(ly);
	src.x = x, src.y = y, src.time = t;
	ghost_move(lx, ly);
	int version = 0;
	Window w = aware_at(x, y, &version);
	if (w != src.target) {
		if (src.target)
			send_msg(src.target, A_LEAVE, (long)me, 0, 0, 0, 0);
		src.target = w;
		src.accepted = src.waiting = 0;
		src.version = version < 5 ? version : 5;
		if (w)
			send_msg(w, A_ENTER, (long)me, (long)src.version << 24, (long)A_URILIST, (long)A_GNOME, (long)A_UTF8);
		XChangeActivePointerGrab(dpy, ButtonReleaseMask | PointerMotionMask, src.no, CurrentTime);
		ghost_set_badge(2);
	}
	if (!w)
		return;
	src.want = state & ControlMask ? A_COPY : state & ShiftMask ? A_MOVE : is_explorer(w) ? A_PRIVATE : A_COPY;
	src_position();
}

static void src_gave_up(void *arg)   /* (let go, and no answer or no Finished came back: the target's gone) */
{
	(void)arg;
	if (src.on && src.let_go)
		src_end();
}

/* let go, and the target has said whether it takes them where they are now */
static void src_drop(void)
{
	if (src.target && src.accepted) {
		send_msg(src.target, A_DROP, (long)me, 0, (long)src.time, 0, 0);
		src.dropped = 1;
		return;   /* (the files are served until its Finished) */
	}
	if (src.target)
		send_msg(src.target, A_LEAVE, (long)me, 0, 0, 0, 0);
	src_end();
}

static void src_release(Time t)
{
	ghost_hide();
	src.time = t;
	src.let_go = 1;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	ui_timer(15000, src_gave_up, NULL);
	if (!src.target || !src.waiting)
		src_drop();
}

int xsel_drag(char **paths, int n, void (*finished)(void))
{
	if (src.on || !n)
		return -1;
	free_list(&drag_paths, &drag_n);
	drag_paths = copy_list(paths, n);
	if (!drag_paths)
		return -1;
	drag_n = n;
	if (!src.yes) {
		src.yes = XCreateFontCursor(dpy, XC_hand2);
		src.no = XCreateFontCursor(dpy, XC_circle);
	}
	if (XGrabPointer(dpy, me, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None,
	                 src.no, CurrentTime) != GrabSuccess) {
		free_list(&drag_paths, &drag_n);
		return -1;
	}
	XGrabKeyboard(dpy, me, False, GrabModeAsync, GrabModeAsync, CurrentTime);
	XSetSelectionOwner(dpy, A_SELECTION, me, CurrentTime);
	src.on = 1;
	src.target = None;
	cache_top = None;   /* (windows may have moved since the last drag) */
	src.dropped = src.let_go = src.accepted = src.waiting = src.again = 0;
	src.finished = finished;
	ghost_show(paths[0], n);
	Window rret, cret;
	int xr = 0, yr = 0, wx = 0, wy = 0;
	unsigned mask = 0;
	if (XQueryPointer(dpy, DefaultRootWindow(dpy), &rret, &cret, &xr, &yr, &wx, &wy, &mask))
		src_motion(dlx(xr), dlx(yr), mask, CurrentTime);
	return 0;
}

int xsel_dragging(char ***paths)
{
	if (!src.on)
		return 0;
	*paths = drag_paths;
	return drag_n;
}

int xsel_drag_is_copy(void)
{
	return src.on && src.want == A_COPY;
}

/* ---------- drag and drop: the target ---------- */

static struct {
	Window source;
	int version, ok, here;   /* (here: taken where the drag was last) */
	Atom action;      /* what we'll do (copy or move), as told in the status */
	int move, pending;   /* (pending: dropped, its names asked for and not come yet) */
	Time time;
	char dir[4200];
} tgt;

static int drop_pending(void)
{
	return tgt.pending;
}

static void tgt_status(int accept)
{
	send_msg(tgt.source, A_STATUS, (long)me, accept ? 1 : 0, 0, 0, accept ? (long)tgt.action : None);
}

static void drop_got(char *text, size_t len)
{
	tgt.pending = 0;
	char **v = NULL;
	int n = text ? parse_uris(text, len, &v) : 0;
	int ok = n && hooks && hooks->drop && hooks->drop(v, n, tgt.dir, tgt.move) == 0;
	xsel_free_paths(v, n);
	if (tgt.source) {
		if (tgt.version >= 5)
			send_msg(tgt.source, A_FINISHED, (long)me, ok ? 1 : 0, ok ? (long)tgt.action : None, 0, 0);
		else
			send_msg(tgt.source, A_FINISHED, (long)me, 0, 0, 0, 0);
	}
	tgt.source = None;
}

static void client_message(XClientMessageEvent *m)
{
	Atom t = m->message_type;
	if (t == A_ENTER) {
		tgt.source = (Window)m->data.l[0];
		tgt.version = (int)((unsigned long)m->data.l[1] >> 24);
		tgt.ok = tgt.here = tgt.pending = 0;   /* (a drop whose names never came: given up) */
		if (m->data.l[1] & 1) {   /* (more than three types: the list is on the source) */
			Atom type;
			int fmt;
			unsigned long n, after;
			unsigned char *data = NULL;
			if (XGetWindowProperty(dpy, tgt.source, A_TYPELIST, 0, 64, False, XA_ATOM, &type, &fmt, &n, &after, &data) ==
			        Success && data) {
				for (unsigned long i = 0; fmt == 32 && i < n; i++)
					tgt.ok |= ((Atom *)data)[i] == A_URILIST;
				XFree(data);
			}
		} else
			for (int i = 2; i < 5; i++)
				tgt.ok |= (Atom)m->data.l[i] == A_URILIST;
	} else if (t == A_POSITION) {
		if ((Window)m->data.l[0] != tgt.source)
			return;
		int xr = (int)((unsigned long)m->data.l[2] >> 16), yr = (int)(m->data.l[2] & 0xffff), x, y;
		Window child;
		XTranslateCoordinates(dpy, DefaultRootWindow(dpy), me, xr, yr, &x, &y, &child);
		Atom want = (Atom)m->data.l[4];
		x = ui_logical_x(me, dlx(x)), y = dlx(y);   /* (the window's own pixels) */
		int accept = tgt.here = tgt.ok && hooks && hooks->over && hooks->over(x, y, tgt.dir, sizeof tgt.dir);
		if (accept) {
			if (want == A_MOVE)
				tgt.move = 1;
			else if (want == A_PRIVATE)   /* (Windows' rule, worked out on the drop: move on the same disk) */
				tgt.move = 2;
			else
				tgt.move = 0;
			tgt.action = tgt.move ? A_MOVE : A_COPY;
		}
		tgt_status(accept);
	} else if (t == A_LEAVE) {
		if (hooks && hooks->leave)
			hooks->leave();
		tgt.source = None;
	} else if (t == A_DROP) {
		if ((Window)m->data.l[0] != tgt.source || tgt.pending)
			return;   /* (not from the drag that's over us, or a second drop of it) */
		if (hooks && hooks->leave)
			hooks->leave();
		if (!tgt.source || !tgt.here) {
			drop_got(NULL, 0);
			return;
		}
		tgt.pending = 1;
		tgt.time = (Time)m->data.l[2];
		XConvertSelection(dpy, A_SELECTION, A_URILIST, A_DATA, me, tgt.time ? tgt.time : CurrentTime);
	} else if (t == A_STATUS && src.on) {   /* (we're the source: the target's answer) */
		if ((Window)m->data.l[0] != src.target)
			return;
		src.waiting = 0;
		src.accepted = m->data.l[1] & 1;
		src.action = (Atom)m->data.l[4];
		XChangeActivePointerGrab(dpy, ButtonReleaseMask | PointerMotionMask, src.accepted ? src.yes : src.no,
		                         CurrentTime);
		ghost_set_badge(!src.accepted ? 2 : src.action == A_COPY ? 1 : 0);
		if (src.dropped)
			;
		else if (src.again)
			src_position();
		else if (src.let_go)
			src_drop();
	} else if (t == A_FINISHED && src.on && src.dropped && (Window)m->data.l[0] == src.target) {
		src_end();
	}
}

/* ---------- events ---------- */

static int (*chained)(XEvent *e);

static int on_event(XEvent *e)
{
	switch (e->type) {
	case SelectionRequest:
		if (e->xselectionrequest.owner == me) {
			serve(&e->xselectionrequest);
			return 1;
		}
		break;
	case SelectionNotify:
		if (e->xselection.requestor == me) {
			got_selection(&e->xselection);
			return 1;
		}
		break;
	case PropertyNotify:
		if (incr.on && e->xproperty.window == me && e->xproperty.atom == A_DATA && e->xproperty.state == PropertyNewValue) {
			incr_piece();
			return 1;
		}
		break;
	case SelectionClear:
		if (e->xselectionclear.window == me && e->xselectionclear.selection == A_CLIPBOARD) {
			free_list(&clip_paths, &clip_n);
			owner_checked = -1;
			if (hooks && hooks->clip_lost)
				hooks->clip_lost();
			return 1;
		}
		break;
	case ClientMessage:
		if (e->xclient.message_type == A_ENTER || e->xclient.message_type == A_POSITION ||
		    e->xclient.message_type == A_LEAVE || e->xclient.message_type == A_DROP ||
		    e->xclient.message_type == A_STATUS || e->xclient.message_type == A_FINISHED) {
			client_message(&e->xclient);
			return 1;
		}
		break;
	case MotionNotify:
		if (src.on && !src.let_go && e->xmotion.window == me) {
			while (XCheckTypedWindowEvent(dpy, me, MotionNotify, e))
				draw_event(e);
			src_motion(e->xmotion.x_root, e->xmotion.y_root, e->xmotion.state, e->xmotion.time);
			return 1;
		}
		break;
	case ButtonRelease:
		if (src.on && !src.let_go && e->xbutton.window == me) {
			if (e->xbutton.button == Button1)   /* (the wheel's "buttons" are let go too) */
				src_release(e->xbutton.time);
			return 1;
		}
		break;
	case KeyPress:
		if (src.on && !src.let_go) {
			KeySym ks = XLookupKeysym(&e->xkey, 0);
			if (ks == XK_Escape) {
				if (src.target)
					send_msg(src.target, A_LEAVE, (long)me, 0, 0, 0, 0);
				src_end();
			} else if (ks == XK_Control_L || ks == XK_Control_R || ks == XK_Shift_L || ks == XK_Shift_R) {
				unsigned st = e->xkey.state | ((ks == XK_Control_L || ks == XK_Control_R) ? ControlMask : ShiftMask);
				src_motion(dlx(src.x), dlx(src.y), st, e->xkey.time);
			}
			return 1;
		}
		break;
	case KeyRelease:
		if (src.on && !src.let_go) {
			KeySym ks = XLookupKeysym(&e->xkey, 0);
			if (ks == XK_Control_L || ks == XK_Control_R || ks == XK_Shift_L || ks == XK_Shift_R) {
				unsigned st = e->xkey.state & ~((ks == XK_Control_L || ks == XK_Control_R) ? ControlMask : ShiftMask);
				src_motion(dlx(src.x), dlx(src.y), st, e->xkey.time);
			}
			return 1;
		}
		break;
	}
	return chained ? chained(e) : 0;
}

void xsel_init(Window w, const XselHooks *h, int (*more)(XEvent *e))
{
	dpy = ui_display();
	me = w;
	hooks = h;
	chained = more;
	struct { Atom *a; const char *name; } atoms[] = {
	    {&A_CLIPBOARD, "CLIPBOARD"}, {&A_TARGETS, "TARGETS"}, {&A_UTF8, "UTF8_STRING"},
	    {&A_GNOME, "x-special/gnome-copied-files"}, {&A_URILIST, "text/uri-list"},
	    {&A_KDECUT, "application/x-kde-cutselection"}, {&A_DATA, "_DESKPAD_SEL"}, {&A_INCR, "INCR"},
	    {&A_AWARE, "XdndAware"}, {&A_ENTER, "XdndEnter"}, {&A_POSITION, "XdndPosition"}, {&A_STATUS, "XdndStatus"},
	    {&A_LEAVE, "XdndLeave"}, {&A_DROP, "XdndDrop"}, {&A_FINISHED, "XdndFinished"},
	    {&A_SELECTION, "XdndSelection"}, {&A_TYPELIST, "XdndTypeList"}, {&A_COPY, "XdndActionCopy"},
	    {&A_MOVE, "XdndActionMove"}, {&A_PRIVATE, "XdndActionPrivate"}, {&A_MANAGER, "CLIPBOARD_MANAGER"},
	    {&A_SAVE, "SAVE_TARGETS"}};
	for (size_t i = 0; i < sizeof atoms / sizeof *atoms; i++)
		*atoms[i].a = XInternAtom(dpy, atoms[i].name, False);
	Atom version = 5;
	XChangeProperty(dpy, me, A_AWARE, XA_ATOM, 32, PropModeReplace, (unsigned char *)&version, 1);
	XWindowAttributes wa;   /* (property changes too: big answers come in pieces, INCR) */
	if (XGetWindowAttributes(dpy, me, &wa))
		XSelectInput(dpy, me, wa.your_event_mask | PropertyChangeMask);
	ui_event_hook(on_event);
}

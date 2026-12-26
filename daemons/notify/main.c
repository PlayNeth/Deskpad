/* deskpad-notify: the notifications (org.freedesktop.Notifications on the session bus: what notify-send,
 * browsers, chat programs and Steam send), shown as Windows 2000's balloons pointing at the tray; and the
 * battery alarms (battery.c). Deskpad starts it with the session; it stays alone (a second one goes away).
 *
 * When another notification daemon has the bus name already (dunst, mako...), it waits in line for it, and
 * meanwhile its battery alarms go to that daemon. */
#define _GNU_SOURCE
#include "evsound.h"
#include "bus.h"
#include "i18n.h"
#include "monitors.h"
#include "notify.h"
#include "sys.h"
#include "ui.h"
#include "util.h"
#include "version.h"

#include <errno.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>
#include <ctype.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"

#define PAD 10
#define ICON 32
#define TAIL 18        /* the tail's height, and its width */
#define RADIUS 7
#define CLOSE 14       /* the close button */
#define BTN_H 23
#define WMIN 200
#define WMAX 340
#define TITLE_LINES 2
#define BODY_LINES 10
#define MAX_SHOWN 4
#define MAX_ACTIONS 4
#define MAX_NOTES 64  /* (kept, shown or waiting) */
#define TIMEOUT 10000  /* (as long as Windows keeps a balloon up at the least) */
#define QUIET_MS 250   /* (one sound for notifications this close together) */

static const RGB YELLOW = {255, 255, 225};

enum { CLOSED_EXPIRED = 1, CLOSED_DISMISSED, CLOSED_CALLED };
enum { TAIL_NONE, TAIL_DOWN, TAIL_UP };
enum { PART_NONE = -1, PART_BODY, PART_CLOSE, PART_ACTION };   /* (PART_ACTION + k: the k-th button) */

typedef struct { const char *p; int len; } Line;

/* where things go in a balloon (the tail not counted: y from the top of the body) */
typedef struct {
	int tx, cw;   /* the text's left, and its width */
	Line title[TITLE_LINES], body[BODY_LINES];
	int ntitle, nbody, title_more, body_more;
	int body_y, btn_y, btn_x[MAX_ACTIONS], btn_w[MAX_ACTIONS];
} Layout;

typedef struct Note {
	uint32_t id;
	char title[256], body[2048], icon[512], tag[128], app[64];
	char pic[32];   /* (the picture sent with it: its name in the icon cache, "" for none) */
	char act_key[MAX_ACTIONS][64], act_label[MAX_ACTIONS][64];
	int nact, has_default, urgency, timeout;
	int transient;   /* (not kept in the Action Center: the spec's "transient") */
	void (*opened)(const char *arg);   /* (one of Deskpad's own: what a click on it does) */
	char open_arg[512];
	int own;   /* (Deskpad's own, the battery alarms: no other program can change or close them) */
	/* on screen */
	Window win;
	Layout lay;   /* (worked out again whenever it changes: relayout) */
	Surface buf;
	int shown, w, h, total, tail, tail_x, x, y;
	int pressed, hover, over;
	struct Note *next;   /* (the list: oldest first) */
} Note;

static Display *dpy;
static Window root;
static Atom a_tray;
static sd_bus *bus;
static int owned;    /* the bus name is ours (else another daemon shows them) */
static Note *notes;
static uint32_t last_id;
static unsigned long long last_pic;   /* (pictures' names are never used twice: a card can't show another's) */

static int xerror(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;   /* (a window that went away under us, the tray's: nothing worth dying over) */
	return 0;
}

/* ---------- text ---------- */

#define BODY_IN (64 * 1024)   /* (what's read of a body: far more than a balloon shows, markup and all) */

/* "&#65;" or "&#x41;" at `in`: its length (0: not one), and the character */
static int char_ref(const char *in, const char *end, unsigned long *cp)
{
	const char *p = in + 2;
	int hex = p < end && (*p == 'x' || *p == 'X'), digits = 0;
	unsigned long v = 0;
	for (p += hex; p < end && digits < 8; p++, digits++) {   /* (8 digits at the most: no overflow) */
		int c = (unsigned char)*p;
		if (isdigit(c))
			v = v * (hex ? 16 : 10) + (unsigned long)(c - '0');
		else if (hex && isxdigit(c))
			v = v * 16 + (unsigned long)(tolower(c) - 'a' + 10);
		else
			break;
	}
	if (!digits || p >= end || *p != ';')
		return 0;
	*cp = v;
	return (int)(p + 1 - in);
}

/* the body's markup (<b>, <i>, <a href>, <img>...) taken out, and its entities put back; control characters
   dropped (but for line breaks), and a character that can't be (half a UTF-16 pair) shown as U+FFFD */
static void plain(const char *in, char *out, size_t n)
{
	const char *end = in + strnlen(in, BODY_IN), *gt = NULL;   /* (gt: the next '>', once looked for) */
	int no_gt = 0;   /* (none after this: not looked for again for each '<') */
	size_t o = 0;
	while (in < end && o + 5 < n) {
		if (*in == '<' && !no_gt) {
			if (!gt || gt < in)
				gt = memchr(in, '>', (size_t)(end - in));
			if (gt) {
				if (!strncasecmp(in, "<br", 3))
					out[o++] = '\n';
				in = gt + 1;
				continue;
			}
			no_gt = 1;
		}
		if (*in == '&') {
			static const struct { const char *name; char c; } ents[] = {
			    {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&nbsp;", ' '}};
			size_t k;
			for (k = 0; k < sizeof ents / sizeof *ents; k++)
				if (!strncmp(in, ents[k].name, strlen(ents[k].name)))
					break;
			if (k < sizeof ents / sizeof *ents) {
				out[o++] = ents[k].c;
				in += strlen(ents[k].name);
				continue;
			}
			unsigned long cp;
			int used = in + 1 < end && in[1] == '#' ? char_ref(in, end, &cp) : 0;
			if (used && cp && cp < 0x110000) {
				in += used;
				if (cp >= 0xd800 && cp <= 0xdfff)
					cp = 0xfffd;
				if (cp == '\t')
					cp = ' ';
				if ((cp < 0x20 && cp != '\n') || (cp >= 0x7f && cp < 0xa0))
					continue;   /* (control characters: nothing to show) */
				o += (size_t)utf8_put((uint32_t)cp, out + o);
				continue;
			}
		}
		unsigned char c = (unsigned char)*in++;
		if (c == '\t')
			out[o++] = ' ';
		else if (c == '\n' || (c >= 0x20 && c != 0x7f))
			out[o++] = (char)c;
	}
	size_t lead = o;   /* (cut short in the middle of a character: that character goes) */
	while (lead && ((unsigned char)out[lead - 1] & 0xc0) == 0x80)
		lead--;
	if (lead && (unsigned char)out[lead - 1] >= 0xc0) {
		unsigned char b = (unsigned char)out[lead - 1];
		if (o - (lead - 1) < (b >= 0xf0 ? 4u : b >= 0xe0 ? 3u : 2u))
			o = lead - 1;
	}
	while (o && (out[o - 1] == '\n' || out[o - 1] == ' '))
		o--;
	out[o] = 0;
}

/* word-wrapped to maxw: '\n' breaks a line; a word wider than the line is broken where it must be. More
   lines than `max`: *more set (the last one is drawn ending in "...") */
static int wrap(BFont *f, const char *s, int maxw, Line *out, int max, int *more)
{
	int n = 0;
	*more = 0;
	while (*s) {
		if (n == max) {
			*more = 1;
			break;
		}
		const char *nl = strchr(s, '\n');
		int seg = nl ? (int)(nl - s) : (int)strlen(s), take = seg;
		if (font_width(f, s, seg) > maxw)
			take = font_line(f, s, seg, maxw);
		out[n++] = (Line){s, take};
		s += take;
		if (take == seg && nl)
			s++;
		else
			while (*s == ' ')
				s++;
	}
	return n;
}

/* ---------- pictures ---------- */

/* a picture let go of: freed once no balloon and no card in the Action Center has it */
void notify_picture_unused(const char *name)
{
	if (*name != '#')
		return;
	for (Note *n = notes; n; n = n->next)
		if (!strcmp(n->pic, name))
			return;
	if (!center_has_picture(name))
		icons_forget(name);
}

/* the image-data hint, (iiibiiay): kept in the icon cache under a name of its own, "#notify-N" */
static void read_image(sd_bus_message *m, Note *n)
{
	int32_t w, h, stride, bits, channels;
	int alpha;
	const void *data;
	size_t size;
	if (sd_bus_message_enter_container(m, 'r', "iiibiiay") <= 0)
		return;
	int ok = sd_bus_message_read(m, "iiibii", &w, &h, &stride, &alpha, &bits, &channels) > 0 &&
	         sd_bus_message_read_array(m, 'y', &data, &size) >= 0;
	sd_bus_message_exit_container(m);
	if (!ok || w < 1 || h < 1 || w > 1024 || h > 1024 || bits != 8 || channels != (alpha ? 4 : 3) ||
	    stride < w * channels || (size_t)stride * (size_t)(h - 1) + (size_t)(w * channels) > size)
		return;
	uint32_t *px = malloc((size_t)w * (size_t)h * 4);
	if (!px)
		return;
	const unsigned char *b = data;
#ifdef __SSE2__
	__m128i m_ga = _mm_set1_epi32((int)0xff00ff00u);
	__m128i m_r = _mm_set1_epi32(0x000000ff);
	__m128i m_b = _mm_set1_epi32(0x00ff0000);
#endif
	for (int y = 0; y < h; y++) {
		const unsigned char *row = b + (size_t)y * (size_t)stride;
		uint32_t *dst = px + (size_t)y * (size_t)w;
		int x = 0;
#ifdef __SSE2__
		if (alpha) {
			for (; x + 4 <= w; x += 4) {
				__m128i v = _mm_loadu_si128((const __m128i *)(row + (size_t)x * 4));
				__m128i ga = _mm_and_si128(v, m_ga);
				__m128i r = _mm_slli_epi32(_mm_and_si128(v, m_r), 16);
				__m128i bl = _mm_srli_epi32(_mm_and_si128(v, m_b), 16);
				_mm_storeu_si128((__m128i *)(dst + x), _mm_or_si128(ga, _mm_or_si128(r, bl)));
			}
		}
#endif
		for (; x < w; x++) {
			const unsigned char *p = row + (size_t)x * (size_t)channels;
			dst[x] = (uint32_t)(alpha ? p[3] : 255) << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
		}
	}
	snprintf(n->pic, sizeof n->pic, "#notify-%llu", ++last_pic);
	icons_register(n->pic, ICON, px, w, h);
	free(px);
	snprintf(n->icon, sizeof n->icon, "%s", n->pic);
}

/* an icon: a theme name, a path, or a file:// URL (its %XX undone) */
static void set_icon(Note *n, const char *s)
{
	if (!s || !*s)
		return;
	if (!strncmp(s, "file://", 7))
		url_unescape(s + 7, n->icon, sizeof n->icon, "");
	else
		snprintf(n->icon, sizeof n->icon, "%s", s);
	if (*n->icon == '#')   /* (the names of pictures sent with notifications: not another program's to show) */
		*n->icon = 0;
}

/* ---------- the balloons ---------- */

static Note *find(uint32_t id, int own)
{
	for (Note *n = notes; n; n = n->next)
		if (n->id == id && n->own == own)
			return n;
	return NULL;
}

static Note *find_tag(const char *tag, int own)
{
	for (Note *n = notes; tag && *tag && n; n = n->next)
		if (n->own == own && !strcmp(n->tag, tag))
			return n;
	return NULL;
}

static BFont *font, *bold;

static Picture note_icon(const Note *n)
{
	Picture p = *n->icon ? icons_lookup(n->icon, ICON) : 0;
	if (!p)
		p = icons_lookup(n->urgency == URGENCY_CRITICAL ? "dialog-warning" : "dialog-information", ICON);
	return p;
}

static void layout(Note *n, Layout *l)
{
	memset(l, 0, sizeof *l);
	int lh = font_height(font);
	l->tx = PAD + (note_icon(n) ? ICON + 10 : 0);
	int want = font_width(bold, n->title, -1) + CLOSE + 8;
	for (const char *p = n->body; *p;) {   /* (the widest paragraph) */
		const char *e = strchr(p, '\n');
		int len = e ? (int)(e - p) : (int)strlen(p), w = font_width(font, p, len);
		if (w > want)
			want = w;
		p += len + (e != NULL);
	}
	int bw = 0;
	for (int k = 0; k < n->nact; k++) {
		l->btn_w[k] = font_width(font, n->act_label[k], -1) + 16;
		if (l->btn_w[k] < 64)
			l->btn_w[k] = 64;
		bw += l->btn_w[k] + (k ? 6 : 0);
	}
	if (bw > want)
		want = bw;
	int lo = WMIN - l->tx - PAD, hi = WMAX - l->tx - PAD;
	l->cw = want < lo ? lo : want > hi ? hi : want;
	n->w = l->tx + l->cw + PAD;
	l->ntitle = wrap(bold, n->title, l->cw - CLOSE - 8, l->title, TITLE_LINES, &l->title_more);
	l->body_y = PAD + l->ntitle * lh + (l->ntitle ? 4 : 0);
	l->nbody = wrap(font, n->body, l->cw, l->body, BODY_LINES, &l->body_more);
	int y = l->body_y + l->nbody * lh;
	if (n->nact) {
		l->btn_y = y + 10;
		int x = n->w - PAD;
		for (int k = n->nact - 1; k >= 0; k--) {
			x -= l->btn_w[k];
			l->btn_x[k] = x;
			x -= 6;
		}
		y = l->btn_y + BTN_H;
	}
	n->h = y + PAD;
	if (note_icon(n) && n->h < PAD + ICON + PAD)
		n->h = PAD + ICON + PAD;
}

/* the close button, and the actions' buttons (y from the top of the body) */
static int part_rect(const Note *n, const Layout *l, int part, int *x, int *y, int *w, int *h)
{
	if (part == PART_CLOSE) {
		*x = n->w - 6 - CLOSE, *y = 6, *w = CLOSE, *h = CLOSE;
		return 1;
	}
	int k = part - PART_ACTION;
	if (k < 0 || k >= n->nact)
		return 0;
	*x = l->btn_x[k], *y = l->btn_y, *w = l->btn_w[k], *h = BTN_H;
	return 1;
}

static int part_at(Note *n, int px, int py)
{
	py -= n->tail == TAIL_UP ? TAIL : 0;
	for (int part = PART_CLOSE; part < PART_ACTION + n->nact; part++) {
		int x, y, w, h;
		if (part_rect(n, &n->lay, part, &x, &y, &w, &h) && px >= x && py >= y && px < x + w && py < y + h)
			return part;
	}
	return px >= 0 && px < n->w && py >= -TAIL && py < n->h + TAIL ? PART_BODY : PART_NONE;
}

/* the balloon's outline: a rounded box, and its tail (a slanted triangle with its upright edge on the left),
   on a 1-bit mask or in the buffer; `in` 1: one pixel inside it (the yellow within the black edge) */
static void outline(Drawable d, GC gc, const Note *n, int in)
{
	int oy = n->tail == TAIL_UP ? TAIL : 0, x = in, y = oy + in, w = n->w - 2 * in, h = n->h - 2 * in, r = RADIUS - in;
	dfillrect(d, gc, x + r, y, (w - 2 * r), h);
	dfillrect(d, gc, x, y + r, w, (h - 2 * r));
	darc(d, gc, x, y, (unsigned)(2 * r), (unsigned)(2 * r), 90 * 64, 90 * 64, 1);
	darc(d, gc, x + w - 2 * r, y, (unsigned)(2 * r), (unsigned)(2 * r), 0, 90 * 64, 1);
	darc(d, gc, x, y + h - 2 * r, (unsigned)(2 * r), (unsigned)(2 * r), 180 * 64, 90 * 64, 1);
	darc(d, gc, x + w - 2 * r, y + h - 2 * r, (unsigned)(2 * r), (unsigned)(2 * r), 270 * 64, 90 * 64, 1);
	if (n->tail == TAIL_NONE)
		return;
	int bx = n->tail_x, base = n->tail == TAIL_DOWN ? n->h - 2 : TAIL + 1, dir = n->tail == TAIL_DOWN ? 1 : -1;
	XPoint pts[3] = {{(short)(bx + in), (short)(base - dir * in)},
	                 {(short)(bx + TAIL - in), (short)(base - dir * in)},
	                 {(short)(bx + in), (short)(base + dir * (TAIL + 1 - 2 * in))}};
	dpoly(d, gc, pts, 3, 1);
}

static void draw_note(Note *n)
{
	if (!n->win)
		return;
	const Layout l = n->lay;
	surface_ensure(&n->buf, n->w, n->total);
	GC gc = draw_gc();
	fill(n->buf.pm, 0, 0, n->w, n->total, C_TEXT);
	XSetForeground(dpy, gc, pixel(YELLOW));
	outline(n->buf.pm, gc, n, 1);
	int oy = n->tail == TAIL_UP ? TAIL : 0, lh = font_height(font);
	Picture icon = note_icon(n);
	if (icon)
		icons_draw(&n->buf, icon, PAD, oy + PAD, ICON);
	if (l.ntitle > 1)   /* (wrapped: each line laid out as part of the title) */
		font_paragraph(l.title[0].p, (int)strcspn(l.title[0].p, "\n"));
	for (int i = 0; i < l.ntitle; i++) {
		int y = oy + PAD + i * lh + font_ascent(bold);
		if (i == l.ntitle - 1 && l.title_more) {
			char t[256];
			snprintf(t, sizeof t, "%s", l.title[i].p);
			font_draw_fit(bold, &n->buf, l.tx, y, l.cw - CLOSE - 8, C_TEXT, t);
		} else
			font_draw(bold, &n->buf, l.tx, y, C_TEXT, l.title[i].p, l.title[i].len);
	}
	font_paragraph(NULL, 0);
	for (int i = 0; i < l.nbody; i++) {
		int y = oy + l.body_y + i * lh + font_ascent(font);
		const char *p = l.body[i].p;   /* (each line laid out as part of its paragraph) */
		if (l.nbody > 1 && (i == 0 || p[-1] == '\n'))
			font_paragraph(p, (int)strcspn(p, "\n"));
		if (i == l.nbody - 1 && l.body_more) {   /* (cut short: "..." at the end) */
			char t[512];
			snprintf(t, sizeof t, "%s", l.body[i].p);
			t[strcspn(t, "\n")] = 0;
			char *end = t + strlen(t);
			if (end - t < (int)sizeof t - 4)
				strcpy(end, " ...");   /* (wider than the line: drawn ending in "...") */
			font_draw_fit(font, &n->buf, l.tx, y, l.cw, C_TEXT, t);
		} else
			font_draw(font, &n->buf, l.tx, y, C_TEXT, l.body[i].p, l.body[i].len);
	}
	font_paragraph(NULL, 0);
	/* the close button: flat, raised under the pointer, pushed in while held */
	int x, y, w, h;
	part_rect(n, &l, PART_CLOSE, &x, &y, &w, &h);
	y += oy;
	if (n->pressed == PART_CLOSE && n->over == PART_CLOSE)
		bevel(n->buf.pm, x, y, w, h, BEVEL_THIN_IN);
	else if (n->over == PART_CLOSE)
		bevel(n->buf.pm, x, y, w, h, BEVEL_THIN_OUT);
	int d = n->pressed == PART_CLOSE && n->over == PART_CLOSE, cx = x + 4 + d, cy = y + 4 + d;
	for (int k = 0; k < 6; k++) {   /* (the X: two pixels thick, as the title bars draw it) */
		fill(n->buf.pm, cx + k, cy + k, 2, 1, C_TEXT);
		fill(n->buf.pm, cx + 5 - k, cy + k, 2, 1, C_TEXT);
	}
	for (int k = 0; k < n->nact; k++) {
		part_rect(n, &l, PART_ACTION + k, &x, &y, &w, &h);
		y += oy;
		int down = n->pressed == PART_ACTION + k && n->over == PART_ACTION + k;
		fill(n->buf.pm, x, y, w, h, C_FACE);
		bevel(n->buf.pm, x, y, w, h, down ? BEVEL_PRESSED : BEVEL_RAISED);
		int tw = font_width(font, n->act_label[k], -1);
		font_draw_fit(font, &n->buf, x + (w - tw) / 2 + down, y + (h - lh) / 2 + font_ascent(font) + down,
		              w - 8, C_TEXT, n->act_label[k]);
	}
	dcopy(n->buf.pm, n->win, gc, 0, 0, n->w, n->total, 0, 0);
}

static void shape(Note *n)
{
	Pixmap m = XCreatePixmap(dpy, n->win, (unsigned)dpx(n->w), (unsigned)dpx(n->total), 1);
	GC gc = XCreateGC(dpy, m, 0, NULL);
	XSetForeground(dpy, gc, 0);
	dfillrect(m, gc, 0, 0, n->w, n->total);
	XSetForeground(dpy, gc, 1);
	outline(m, gc, n, 0);
	XShapeCombineMask(dpy, n->win, ShapeBounding, 0, 0, m, ShapeSet);
	XFreeGC(dpy, gc);
	XFreePixmap(dpy, m);
}

static void expire(void *arg);

static void start_timer(Note *n)
{
	ui_timer_cancel(expire, n);
	if (n->timeout > 0 && !n->hover)
		ui_timer(n->timeout, expire, n);
}

void notify_monitor(int x, int y, int *left, int *top, int *right, int *bottom)
{
	int sw, sh;
	MonRect m = mon_at(dpy, x, y);
	ui_screen_size(&sw, &sh);
	*left = dlx(m.x), *top = dlx(m.y), *right = dlx(m.x + m.w), *bottom = dlx(m.y + m.h);
	if (*right == sw - 1)   /* (the screen's own edge: what's left of a logical pixel there counts) */
		*right = sw;
	if (*bottom == sh - 1)
		*bottom = sh;
}

/* where the balloons point: the tray (Deskpad's taskbar: its icons, or the clock when there are none); with no
   tray, the screen's corner, and no tail. area: the edges of the monitor that's on: left, top, right, bottom */
static int anchor(int *tip_x, int *tip_y, int *below, int area[4])
{
	int sw, sh;
	ui_screen_size(&sw, &sh);
	notify_monitor(dpx(sw) - 1, dpx(sh) - 1, &area[0], &area[1], &area[2], &area[3]);
	*tip_x = area[2] - 8, *tip_y = area[3] - 8, *below = 0;
	Window tray = XGetSelectionOwner(dpy, a_tray), parent = None, rt, *kids = NULL, child;
	unsigned nk;
	XWindowAttributes wa;
	int rx, ry, top, bottom;
	if (!tray || !XGetWindowAttributes(dpy, tray, &wa))
		return 0;
	if (wa.map_state == IsViewable && wa.width > 1) {
		XTranslateCoordinates(dpy, tray, root, 0, 0, &rx, &ry, &child);
		notify_monitor(rx + wa.width / 2, ry, &area[0], &area[1], &area[2], &area[3]);
		rx = dlx(rx), ry = dlx(ry), wa.width = dlx(wa.width), wa.height = dlx(wa.height);   /* (the screen's: logical) */
		*tip_x = rx + wa.width / 2;
	} else {   /* (no icons in it: the bar it's in) */
		if (!XQueryTree(dpy, tray, &rt, &parent, &kids, &nk))
			return 0;
		if (kids)
			XFree(kids);
		if (parent == root || !XGetWindowAttributes(dpy, parent, &wa))
			return 0;
		XTranslateCoordinates(dpy, parent, root, 0, 0, &rx, &ry, &child);
		notify_monitor(rx + wa.width - 1, ry, &area[0], &area[1], &area[2], &area[3]);
		rx = dlx(rx), ry = dlx(ry), wa.width = dlx(wa.width), wa.height = dlx(wa.height);
		*tip_x = rx + wa.width - 40;
	}
	top = ry, bottom = ry + wa.height;
	*below = top + wa.height / 2 < (area[1] + area[3]) / 2;   /* (a taskbar along the top) */
	*tip_y = *below ? bottom + 1 : top - 1;
	if (*tip_y > area[3] - 2)
		*tip_y = area[3] - 2;   /* (an auto-hidden taskbar, tucked away below the edge) */
	if (*tip_y < area[1] + 1)
		*tip_y = area[1] + 1;
	if (*tip_x > area[2] - 4)
		*tip_x = area[2] - 4;
	return 1;
}

/* the newest nearest the tray (with the tail), the older ones stacked away from it; what doesn't fit
   waits (its time not running) */
static void relayout(void)
{
	int area[4], tip_x, tip_y, below, has = anchor(&tip_x, &tip_y, &below, area);
	Note *order[MAX_NOTES];
	int n = 0;
	for (Note *x = notes; x && n < MAX_NOTES; x = x->next)
		order[n++] = x;
	int at = tip_y, right = -1, shown = 0;
	for (int i = n - 1; i >= 0; i--) {
		Note *x = order[i];
		layout(x, &x->lay);
		int first = shown == 0;
		x->tail = first && has ? (below ? TAIL_UP : TAIL_DOWN) : TAIL_NONE;
		x->total = x->h + (x->tail ? TAIL : 0);
		int y = below ? at : at - x->total, fits = shown < MAX_SHOWN && y >= area[1] && y + x->total <= area[3];
		if (!fits) {
			if (x->shown) {
				XUnmapWindow(dpy, x->win);
				x->shown = 0;
				ui_timer_cancel(expire, x);
			}
			continue;
		}
		int xx;
		if (first) {
			xx = tip_x - (x->w - 50);
			if (!has)
				xx = tip_x - x->w;
		} else
			xx = right - x->w;
		if (xx + x->w > area[2] - 4)
			xx = area[2] - 4 - x->w;
		if (xx < area[0] + 4)
			xx = area[0] + 4;
		if (first)
			right = xx + x->w;
		x->tail_x = tip_x - xx;
		if (x->tail_x < RADIUS + 4)
			x->tail_x = RADIUS + 4;
		if (x->tail_x > x->w - RADIUS - 4 - TAIL)
			x->tail_x = x->w - RADIUS - 4 - TAIL;
		x->x = xx, x->y = y;
		if (!x->win) {
			XSetWindowAttributes a = {0};
			a.override_redirect = True;
			a.save_under = True;
			a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | EnterWindowMask | LeaveWindowMask |
			               PointerMotionMask;
			x->win = XCreateWindow(dpy, root, dpx(xx), dpx(y), (unsigned)dpx(x->w), (unsigned)dpx(x->total), 0, CopyFromParent,
			                       InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
			XClassHint ch = {"deskpad-notify", "deskpad-notify"};
			XSetClassHint(dpy, x->win, &ch);
		} else
			XMoveResizeWindow(dpy, x->win, dpx(xx), dpx(y), (unsigned)dpx(x->w), (unsigned)dpx(x->total));
		shape(x);
		draw_note(x);
		XMapRaised(dpy, x->win);
		if (!x->shown) {
			x->shown = 1;
			start_timer(x);
		}
		shown++;
		at = below ? y + x->total + 4 : y - 4;
	}
	XFlush(dpy);
}

static void note_free(Note *n)
{
	ui_timer_cancel(expire, n);
	if (n->win)
		XDestroyWindow(dpy, n->win);
	surface_free(&n->buf);
	char pic[sizeof n->pic];
	snprintf(pic, sizeof pic, "%s", n->pic);
	free(n);
	notify_picture_unused(pic);
}

static void close_note(Note *n, int reason)
{
	for (Note **p = &notes; *p; p = &(*p)->next)
		if (*p == n) {
			*p = n->next;
			break;
		}
	uint32_t id = n->id;
	note_free(n);
	center_gone(id);
	if (bus) {
		sd_bus_emit_signal(bus, PATH, NAME, "NotificationClosed", "uu", id, (uint32_t)reason);
		bus_kick();
	}
	relayout();
}

static void expire(void *arg)
{
	close_note(arg, CLOSED_EXPIRED);
}

static void invoke(Note *n, const char *key)
{
	if (n->opened) {
		void (*opened)(const char *) = n->opened;
		char arg[sizeof n->open_arg];
		snprintf(arg, sizeof arg, "%s", n->open_arg);
		close_note(n, CLOSED_DISMISSED);
		opened(arg);
		return;
	}
	if (bus) {
		sd_bus_emit_signal(bus, PATH, NAME, "ActionInvoked", "us", n->id, key);
		bus_kick();
	}
	close_note(n, CLOSED_DISMISSED);
}

/* a new one, or `replaces` (its id: the same balloon, changed); own: Deskpad's */
static Note *note_new(uint32_t replaces, const char *tag, int own)
{
	Note *n = replaces ? find(replaces, own) : NULL;
	if (!n)
		n = find_tag(tag, own);
	if (n) {   /* (changed in place: what it had is dropped, but for its picture: the caller lets go of that) */
		uint32_t id = n->id;
		char pic[sizeof n->pic];
		snprintf(pic, sizeof pic, "%s", n->pic);
		memset(n, 0, offsetof(Note, win));
		n->id = id, n->own = own;
		snprintf(n->pic, sizeof n->pic, "%s", pic);
		ui_timer_cancel(expire, n);
		return n;
	}
	int count = 0;
	Note *oldest = NULL;   /* (a flood of them: the oldest go, but for Deskpad's own) */
	for (Note *x = notes; x; x = x->next) {
		count++;
		if (!oldest && !x->own)
			oldest = x;
	}
	if (count >= MAX_NOTES && oldest)
		close_note(oldest, CLOSED_EXPIRED);
	n = calloc(1, sizeof *n);
	if (!n)
		return NULL;
	if (++last_id == 0)
		last_id = 1;
	n->id = last_id;
	n->own = own;
	Note **p = &notes;
	while (*p)
		p = &(*p)->next;
	*p = n;
	return n;
}

static void note_ready(Note *n, int timeout)
{
	n->pressed = n->over = PART_NONE;
	if (!*n->title && !*n->body)
		snprintf(n->title, sizeof n->title, "%s", _("Notification"));
	if (!n->transient)   /* (kept in the Action Center) */
		center_add(n->id, n->app, n->title, n->body, n->icon);
	if (center_dnd() && n->urgency != URGENCY_CRITICAL) {   /* (Do Not Disturb: kept there, not shown) */
		close_note(n, CLOSED_EXPIRED);
		return;
	}
	/* (critical ones stay until they're closed; -1: as long as the server likes) */
	n->timeout = n->urgency == URGENCY_CRITICAL ? 0 : timeout < 0 ? TIMEOUT : timeout;
	int was = n->shown;
	relayout();
	if (was && n->shown)
		start_timer(n);   /* (replaced while showing: its time starts again) */
}

/* ---------- the bus ---------- */


static int m_notify(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *app, *icon, *summary, *body, *image_path = NULL, *tag = NULL, *snd_file = NULL, *snd_name = NULL;
	int quiet = 0, transient = 0;
	uint32_t replaces;
	int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
	if (r < 0)
		return r;
	char **actions = NULL;
	if ((r = sd_bus_message_read_strv(m, &actions)) < 0)
		return r;
	/* the hints: read into a stand-in first (the tag decides which note it is) */
	Note *h = calloc(1, sizeof *h);
	if (!h) {
		argv_free(actions);
		return -ENOMEM;
	}
	int urgency = URGENCY_NORMAL;
	if ((r = sd_bus_message_enter_container(m, 'a', "{sv}")) > 0) {
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			const char *key, *contents;
			char type;
			if (sd_bus_message_read(m, "s", &key) < 0 || sd_bus_message_peek_type(m, &type, &contents) < 0)
				break;
			if (!strcmp(key, "urgency") && !strcmp(contents, "y")) {
				uint8_t u;
				sd_bus_message_read(m, "v", "y", &u);
				urgency = u > URGENCY_CRITICAL ? URGENCY_CRITICAL : u;
			} else if ((!strcmp(key, "image-path") || !strcmp(key, "image_path")) && !strcmp(contents, "s"))
				sd_bus_message_read(m, "v", "s", &image_path);
			else if (!strcmp(key, "sound-file") && !strcmp(contents, "s"))
				sd_bus_message_read(m, "v", "s", &snd_file);
			else if (!strcmp(key, "sound-name") && !strcmp(contents, "s"))
				sd_bus_message_read(m, "v", "s", &snd_name);
			else if (!strcmp(key, "suppress-sound") && !strcmp(contents, "b"))
				sd_bus_message_read(m, "v", "b", &quiet);
			else if (!strcmp(key, "transient") && !strcmp(contents, "b"))
				sd_bus_message_read(m, "v", "b", &transient);
			else if ((!strcmp(key, "x-dunst-stack-tag") || !strcmp(key, "x-canonical-private-synchronous")) &&
			         !strcmp(contents, "s"))
				sd_bus_message_read(m, "v", "s", &tag);
			else if ((!strcmp(key, "image-data") || !strcmp(key, "image_data") || !strcmp(key, "icon_data")) &&
			         !strcmp(contents, "(iiibiiay)") && !*h->pic) {
				/* (the spec's order: image-data, then image-path, then app_icon) */
				sd_bus_message_enter_container(m, 'v', "(iiibiiay)");
				read_image(m, h);
				sd_bus_message_exit_container(m);
			} else
				sd_bus_message_skip(m, "v");
			sd_bus_message_exit_container(m);
		}
		sd_bus_message_exit_container(m);
	}
	int32_t timeout = -1;
	sd_bus_message_read(m, "i", &timeout);
	Note *n = note_new(replaces, tag, 0);
	if (!n) {
		if (*h->pic)
			icons_forget(h->pic);
		free(h);
		argv_free(actions);
		return -ENOMEM;
	}
	char old_pic[sizeof n->pic];   /* (replaced: its old picture goes, for the new one or none) */
	snprintf(old_pic, sizeof old_pic, "%s", n->pic);
	snprintf(n->pic, sizeof n->pic, "%s", h->pic);
	notify_picture_unused(old_pic);
	if (*h->pic)
		snprintf(n->icon, sizeof n->icon, "%s", h->icon);
	else
		set_icon(n, image_path && *image_path ? image_path : icon);
	free(h);
	n->urgency = urgency;
	n->transient = transient;
	snprintf(n->app, sizeof n->app, "%s", app);
	snprintf(n->tag, sizeof n->tag, "%s", tag ? tag : "");
	snprintf(n->title, sizeof n->title, "%s", *summary ? summary : app);
	for (char *c = n->title; *c; c++)
		if (*c == '\n' || *c == '\t')
			*c = ' ';
	plain(body, n->body, sizeof n->body);
	for (int i = 0; actions && actions[i] && actions[i + 1]; i += 2) {
		if (!strcmp(actions[i], "default"))
			n->has_default = 1;
		else if (n->nact < MAX_ACTIONS && *actions[i + 1]) {
			snprintf(n->act_key[n->nact], sizeof n->act_key[0], "%s", actions[i]);
			snprintf(n->act_label[n->nact], sizeof n->act_label[0], "%s", actions[i + 1]);
			n->nact++;
		}
	}
	argv_free(actions);
	uint32_t id = n->id;
	/* its sound: the one it asks for, else the Notification event's (not for one that replaces another: an
	   update of the same thing, a download's progress) */
	char file[1024];
	quiet |= center_dnd() && urgency != URGENCY_CRITICAL;   /* (Do Not Disturb: no sound either) */
	static long long last_sound;
	long long now = now_ms();
	quiet |= now - last_sound < QUIET_MS;
	int played = 1;
	if (!quiet && snd_file && *snd_file && snd_file[0] == '/')
		sound_play_file(snd_file);
	else if (!quiet && snd_name && *snd_name && !strchr(snd_name, '/') && sound_find(snd_name, file, sizeof file))
		sound_play_file(file);
	else if (!quiet && !replaces && !tag)
		sound_event("notification");
	else
		played = 0;
	if (played)
		last_sound = now;
	r = sd_bus_reply_method_return(m, "u", id);   /* (first: the program knows the id before it hears it closed) */
	note_ready(n, timeout);
	return r;
}

static int m_close(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	uint32_t id;
	int r = sd_bus_message_read(m, "u", &id);
	if (r < 0)
		return r;
	Note *n = find(id, 0);
	if (n)
		close_note(n, CLOSED_CALLED);
	return sd_bus_reply_method_return(m, "");
}

static int m_caps(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	sd_bus_message *reply;
	int r = sd_bus_message_new_method_return(m, &reply);
	if (r < 0)
		return r;
	char *caps[] = {"body", "body-markup", "actions", "icon-static", "x-canonical-private-synchronous", NULL};
	r = sd_bus_message_append_strv(reply, caps);
	if (r >= 0)
		r = sd_bus_send(NULL, reply, NULL);
	sd_bus_message_unref(reply);
	return r;
}

static int m_info(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	return sd_bus_reply_method_return(m, "ssss", "Deskpad", "Deskpad", DESKPAD_VERSION, "1.2");
}

static const sd_bus_vtable vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", m_notify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", m_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", m_caps, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", m_info, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_VTABLE_END};

static int name_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)err;
	const char *name;
	if (sd_bus_message_read(m, "s", &name) > 0 && !strcmp(name, NAME))
		owned = ud != NULL;   /* (NameAcquired: ours now; NameLost: another daemon took it over) */
	return 0;
}

static void bus_start(void)
{
	if (!(bus = bus_session()))
		return;
	if (sd_bus_add_object_vtable(bus, NULL, PATH, NAME, vtable, NULL) < 0)
		return;
	sd_bus_match_signal(bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	                    "NameAcquired", name_changed, (void *)1);
	sd_bus_match_signal(bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	                    "NameLost", name_changed, NULL);
	/* (in line behind a daemon that's there already; and one started later may take it over) */
	int r = sd_bus_request_name(bus, NAME, SD_BUS_NAME_QUEUE | SD_BUS_NAME_ALLOW_REPLACEMENT);
	owned = r > 0;
	if (r == 0)
		fprintf(stderr, "deskpad-notify: another notification daemon is running; the battery alarms go there\n");
	bus_kick();
}

/* ---------- Deskpad's own ---------- */

void notify_send(const char *title, const char *body, const char *icon, int urgency, const char *tag)
{
	notify_send_open(title, body, icon, urgency, tag, NULL, NULL);
}

void notify_send_open(const char *title, const char *body, const char *icon, int urgency, const char *tag,
                      void (*open)(const char *arg), const char *arg)
{
	if (bus && !owned) {   /* (to the daemon that has the name) */
		sd_bus_call_method_async(bus, NULL, NAME, PATH, NAME, "Notify", NULL, NULL, "susssasa{sv}i", "Deskpad",
		                         (uint32_t)0, icon ? icon : "", title, body, 0, 2, "urgency", "y", (uint8_t)urgency,
		                         "x-dunst-stack-tag", "s", tag ? tag : "", -1);
		bus_kick();
		return;
	}
	Note *n = note_new(0, tag, 1);
	if (!n)
		return;
	char old_pic[sizeof n->pic];
	snprintf(old_pic, sizeof old_pic, "%s", n->pic);
	*n->pic = 0;
	notify_picture_unused(old_pic);
	snprintf(n->title, sizeof n->title, "%s", title);
	snprintf(n->body, sizeof n->body, "%s", body);
	snprintf(n->tag, sizeof n->tag, "%s", tag ? tag : "");
	snprintf(n->app, sizeof n->app, "Deskpad");
	set_icon(n, icon);
	n->urgency = urgency;
	if (open && strlen(arg) < sizeof n->open_arg) {
		n->opened = open, n->has_default = 1;
		snprintf(n->open_arg, sizeof n->open_arg, "%s", arg);
	}
	note_ready(n, -1);
}

void notify_withdraw(const char *tag)
{
	Note *n = find_tag(tag, 1);
	if (n)
		close_note(n, CLOSED_CALLED);
}

/* ---------- events ---------- */

static Note *note_of(Window w)
{
	for (Note *n = notes; n; n = n->next)
		if (n->win == w)
			return n;
	return NULL;
}

/* the Action Center's click on a notification: its default action, while its balloon is there to answer */
static int invoke_default(uint32_t id)
{
	Note *n = find(id, 0);
	if (!n)
		n = find(id, 1);
	if (!n || !n->has_default)
		return -1;
	invoke(n, "default");
	return 0;
}

static UiWindow *owner;

UiWindow *notify_owner(void)
{
	return owner;
}

static void note_event(Note *n, XEvent *e)
{
	switch (e->type) {
	case Expose:
		if (e->xexpose.count == 0 && n->buf.pm)
			dcopy(n->buf.pm, n->win, draw_gc(), 0, 0, n->w, n->total, 0, 0);
		break;
	case EnterNotify:   /* (it stays while the pointer's on it) */
		n->hover = 1;
		ui_timer_cancel(expire, n);
		break;
	case LeaveNotify:
		n->hover = 0;
		n->over = PART_NONE;
		draw_note(n);
		start_timer(n);
		break;
	case MotionNotify: {
		int over = part_at(n, e->xmotion.x, e->xmotion.y);
		if (over != n->over) {
			n->over = over;
			draw_note(n);
		}
		break;
	}
	case ButtonPress:
		if (e->xbutton.button == 1) {
			n->pressed = n->over = part_at(n, e->xbutton.x, e->xbutton.y);
			draw_note(n);
		} else if (e->xbutton.button == 3)
			close_note(n, CLOSED_DISMISSED);
		break;
	case ButtonRelease: {
		if (e->xbutton.button != 1)
			break;
		int part = part_at(n, e->xbutton.x, e->xbutton.y), was = n->pressed;
		n->pressed = PART_NONE;
		if (part != was || part == PART_NONE) {
			draw_note(n);
			break;
		}
		if (part >= PART_ACTION || (part == PART_BODY && n->has_default))
			center_close();   /* (what it opens isn't kept from the pointer) */
		if (part >= PART_ACTION)
			invoke(n, n->act_key[part - PART_ACTION]);
		else if (part == PART_BODY && n->has_default)
			invoke(n, "default");
		else   /* (a click anywhere else on it, or its X: it goes, as Windows' balloons do) */
			close_note(n, CLOSED_DISMISSED);
		break;
	}
	}
}

int notify_over_panel(const XEvent *e)
{
	static Window under, held;   /* (the balloon the pointer's on; the one its button went down on, till it's let go) */
	int rx = e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root;
	int ry = e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root, x, y;
	Window top = None;
	XTranslateCoordinates(dpy, root, root, dpx(rx), dpx(ry), &x, &y, &top);   /* (the uppermost window there) */
	Note *n = top ? note_of(top) : NULL, *was = under ? note_of(under) : NULL;
	XEvent c = *e;
	if (was && was != n) {
		c.type = LeaveNotify;
		note_event(was, &c);
	}
	under = n ? n->win : None;
	if (n && was != n) {
		c.type = EnterNotify;
		note_event(n, &c);
	}
	if (held && e->type != ButtonPress) {   /* (as its own grab would have it) */
		n = note_of(held);
		if (e->type == ButtonRelease && e->xbutton.button == Button1)
			held = None;
		if (!n)
			return 1;
	}
	if (!n)
		return 0;
	if (e->type == ButtonPress && e->xbutton.button == Button1)
		held = n->win;
	c = *e;
	if (e->type == MotionNotify)
		c.xmotion.window = n->win, c.xmotion.x = rx - n->x, c.xmotion.y = ry - n->y;
	else
		c.xbutton.window = n->win, c.xbutton.x = rx - n->x, c.xbutton.y = ry - n->y;
	note_event(n, &c);
	return 1;
}

static int hook(XEvent *e)
{
	lowdisk_event(e);
	if (center_event(e))
		return 1;
	if (battery_tray_event(e) || keepawake_event(e))
		return 1;
	Note *n = note_of(e->xany.window);
	if (n)
		note_event(n, e);
	return n != NULL;
}

int main(int argc, char **argv)
{
	(void)argc, (void)argv;
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-notify");
	if (ui_init()) {
		fprintf(stderr, "deskpad-notify: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	root = DefaultRootWindow(dpy);
	XSetErrorHandler(xerror);
	Atom me = XInternAtom(dpy, "_DESKPAD_NOTIFY", False);
	if (XGetSelectionOwner(dpy, me) != None)
		return 0;   /* (one is running already) */
	owner = ui_window("deskpad-notify", 10, 10, 1);
	if (!owner)
		return 1;
	XSetSelectionOwner(dpy, me, owner->xwin, CurrentTime);
	char name[40];
	snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
	a_tray = XInternAtom(dpy, name, False);
	font = ui_font(0);
	bold = ui_font(1);
	icons_cache_limit(256);   /* (every program sending notifications names its own icons: not all kept for good) */
	ui_event_hook(hook);
	bus_start();
	center_start(invoke_default);
	battery_start();
	session_start();
	devices_start();
	lowdisk_start();
	ui_run();
	return 0;
}

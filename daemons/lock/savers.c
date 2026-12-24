/* The screen savers: each draws a frame at a time, into any size (the whole screen, or the little monitor in
 * Display Properties), about thirty times a second. */
#include "icons.h"
#include "image.h"
#include "lock.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const saver_ids[] = {"blank", "starfield", "mystify", "marquee", "logo"};

static int kind = -1, W, H;
static Display *dpy;

/* ---- Starfield: flying through space ---- */
#define NSTARS 320
static struct { double x, y, z; } stars[NSTARS];

static double frand(void)
{
	return (double)random() / RAND_MAX;
}

static void star_new(int i, int far)
{
	stars[i].x = frand() * 2 - 1;
	stars[i].y = frand() * 2 - 1;
	stars[i].z = far ? 1 : 0.05 + frand() * 0.95;
}

static void starfield(Surface *s)
{
	fill(s->pm, 0, 0, W, H, (RGB){0, 0, 0});
	int cx = W / 2, cy = H / 2, big = H >= 600 ? H / 400 : 1;
	for (int i = 0; i < NSTARS; i++) {
		stars[i].z -= 0.008;
		if (stars[i].z <= 0.02) {
			star_new(i, 1);
			continue;
		}
		int x = cx + (int)(stars[i].x / stars[i].z * cx), y = cy + (int)(stars[i].y / stars[i].z * cx);
		if (x < 0 || y < 0 || x >= W || y >= H) {
			star_new(i, 1);
			continue;
		}
		unsigned char v = (unsigned char)(70 + 185 * (1 - stars[i].z));   /* (nearer, brighter) */
		int sz = (stars[i].z < 0.3 ? 2 : 1) * big;
		fill(s->pm, x, y, sz, sz, (RGB){v, v, v});
	}
}

/* ---- Mystify: two shapes bouncing, leaving their trails ---- */
#define TRAIL 8
static struct {
	double x[4], y[4], dx[4], dy[4];
	int hx[TRAIL][4], hy[TRAIL][4];
	double hue;
} shapes[2];
static int trail_at, trail_n, trail_every, trail_frame;   /* (a trail every few frames: spaced as on a big screen) */

static RGB hue_rgb(double h)
{
	h = fmod(h, 6);
	double f = h - floor(h);
	unsigned char q = (unsigned char)(255 * (1 - f)), t = (unsigned char)(255 * f);
	switch ((int)h) {
	case 0: return (RGB){255, t, 0};
	case 1: return (RGB){q, 255, 0};
	case 2: return (RGB){0, 255, t};
	case 3: return (RGB){0, q, 255};
	case 4: return (RGB){t, 0, 255};
	default: return (RGB){255, 0, q};
	}
}

static void mystify_init(void)
{
	double sp = W / 160.0 < 1.5 ? 1.5 : W / 160.0;
	for (int k = 0; k < 2; k++) {
		for (int p = 0; p < 4; p++) {
			shapes[k].x[p] = frand() * W, shapes[k].y[p] = frand() * H;
			shapes[k].dx[p] = (frand() + 0.4) * sp * (random() & 1 ? 1 : -1);
			shapes[k].dy[p] = (frand() + 0.4) * sp * (random() & 1 ? 1 : -1);
		}
		shapes[k].hue = frand() * 6;
	}
	trail_at = trail_n = trail_frame = 0;
	trail_every = sp >= 6 ? 1 : (int)(6 / sp + 0.5);
}

static void mystify(Surface *s)
{
	fill(s->pm, 0, 0, W, H, (RGB){0, 0, 0});
	int keep = ++trail_frame % trail_every == 0 || !trail_n;
	int at = keep ? trail_at : (trail_at + TRAIL - 1) % TRAIL;   /* (else the newest moves along) */
	for (int k = 0; k < 2; k++) {
		for (int p = 0; p < 4; p++) {
			shapes[k].x[p] += shapes[k].dx[p], shapes[k].y[p] += shapes[k].dy[p];
			if (shapes[k].x[p] < 0 || shapes[k].x[p] >= W)
				shapes[k].dx[p] = -shapes[k].dx[p], shapes[k].x[p] += 2 * shapes[k].dx[p];
			if (shapes[k].y[p] < 0 || shapes[k].y[p] >= H)
				shapes[k].dy[p] = -shapes[k].dy[p], shapes[k].y[p] += 2 * shapes[k].dy[p];
			shapes[k].hx[at][p] = (int)shapes[k].x[p], shapes[k].hy[at][p] = (int)shapes[k].y[p];
		}
		shapes[k].hue += 0.004;
	}
	if (keep) {
		trail_at = (trail_at + 1) % TRAIL;
		if (trail_n < TRAIL)
			trail_n++;
	}
	for (int k = 0; k < 2; k++) {
		RGB c = hue_rgb(shapes[k].hue);
		for (int t = 0; t < trail_n; t++)
			for (int p = 0; p < 4; p++)
				line(s->pm, shapes[k].hx[t][p], shapes[k].hy[t][p], shapes[k].hx[t][(p + 1) % 4],
				     shapes[k].hy[t][(p + 1) % 4], c);
	}
}

/* ---- Marquee: a line of text going by ---- */
static BFont *mq_font;
static char mq_text[256];
static int mq_x, mq_y, mq_w;
static double mq_hue;

static void marquee_init(void)
{
	char pat[128];
	snprintf(pat, sizeof pat, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=%d:bold", H / 9 < 8 ? 8 : H / 9);
	mq_font = font_open(dpy, pat);
	const char *t = getenv("DESKPAD_MARQUEE");
	snprintf(mq_text, sizeof mq_text, "%s", t && *t ? t : "Deskpad");
	mq_w = mq_font ? font_width(mq_font, mq_text, -1) : 0;
	mq_x = W;
	mq_y = H / 4 + (int)(frand() * H / 2);
	mq_hue = frand() * 6;
}

static void marquee(Surface *s)
{
	fill(s->pm, 0, 0, W, H, (RGB){0, 0, 0});
	if (!mq_font)
		return;
	mq_x -= W / 240 < 1 ? 1 : W / 240;
	if (mq_x + mq_w < 0) {   /* (gone by: again, somewhere else, another color) */
		mq_x = W;
		int span = H - font_height(mq_font);
		mq_y = font_ascent(mq_font) + (span > 0 ? (int)(frand() * span) : 0);
		mq_hue += 1.3;
	}
	font_draw(mq_font, s, mq_x, mq_y, hue_rgb(mq_hue), mq_text, -1);
}

/* ---- Deskpad Logo: its mark, drifting around ---- */
static double lg_x, lg_y, lg_dx, lg_dy;
static int lg_k, lg_s, lg_tw;   /* (its size is lg_s: 16 times lg_k, or as near as the classic icon goes) */
static Pixmap lg_pm;            /* (the mark on black) */
static BFont *lg_font;

/* the mark as Deskpad's icon has it: large and smooth, or the classic one's pixels, each a square */
static void mark_made(void)
{
	enum { SMALL = 48 };
	uint32_t px[SMALL * SMALL];
	Image im = {0};
	int by = (16 * lg_k + SMALL / 2) / SMALL, classic = !strcmp(icons_theme(), "deskpad-classic") && by && icons_pixels("deskpad", SMALL, px);
	if (lg_pm)
		XFreePixmap(dpy, lg_pm);
	lg_s = classic ? SMALL * by : 16 * lg_k;
	lg_pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)lg_s, (unsigned)lg_s, (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
	fill(lg_pm, 0, 0, lg_s, lg_s, (RGB){0, 0, 0});
	if (classic) {
		for (int i = 0; i < SMALL * SMALL; i++)
			if (px[i] >> 24 > 127)
				fill(lg_pm, i % SMALL * by, i / SMALL * by, by, by, (RGB){(unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8), (unsigned char)px[i]});
	} else if (image_load(DESKPAD_DATADIR "/logo.png", &im) == 0) {
		image_draw(dpy, lg_pm, &im, FIT_STRETCH, 0, 0, lg_s, lg_s);
		free(im.px);
	}
}

static void logo_init(void)
{
	lg_k = H / 48 < 2 ? 2 : H / 48;
	char pat[128];
	snprintf(pat, sizeof pat, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=%d:bold", lg_k * 4);
	lg_font = font_open(dpy, pat);
	lg_tw = lg_font ? font_width(lg_font, "Deskpad", -1) : 0;
	mark_made();
	int sx = W - lg_s, sy = H - lg_s - 6 * lg_k;
	lg_x = sx > 0 ? frand() * sx : 0;
	lg_y = sy > 0 ? frand() * sy : 0;
	double sp = W / 400.0 < 0.6 ? 0.6 : W / 400.0;
	lg_dx = sp, lg_dy = sp * 0.75;
}

static void logo(Surface *s)
{
	fill(s->pm, 0, 0, W, H, (RGB){0, 0, 0});
	int tw = lg_tw, bw = lg_s > tw ? lg_s : tw,
	    bh = lg_s + (lg_font ? lg_k + font_height(lg_font) : 0);
	lg_x += lg_dx, lg_y += lg_dy;
	int mx = W > bw ? W - bw : 0, my = H > bh ? H - bh : 0;
	if (lg_x < 0 || lg_x > mx)
		lg_dx = -lg_dx, lg_x = lg_x < 0 ? 0 : mx;
	if (lg_y < 0 || lg_y > my)
		lg_dy = -lg_dy, lg_y = lg_y < 0 ? 0 : my;
	int x = (int)lg_x, y = (int)lg_y;
	XCopyArea(dpy, lg_pm, s->pm, draw_gc(), 0, 0, (unsigned)lg_s, (unsigned)lg_s, x + (bw - lg_s) / 2, y);
	if (lg_font)
		font_draw(lg_font, s, x + (bw - tw) / 2, y + lg_s + lg_k + font_ascent(lg_font), (RGB){255, 255, 255}, "Deskpad", -1);
}

/* ---- ---- */

int saver_find(const char *name)
{
	for (int i = 0; i < NSAVER_IDS; i++)
		if (name && !strcmp(name, saver_ids[i]))
			return i;
	return -1;
}

void saver_start(Display *d, int which, int w, int h)
{
	dpy = d, kind = which, W = w, H = h;
	srandom((unsigned)time(NULL) ^ (unsigned)getpid());
	if (mq_font)
		font_close(mq_font), mq_font = NULL;
	if (lg_font)
		font_close(lg_font), lg_font = NULL;
	if (kind == S_STARFIELD)
		for (int i = 0; i < NSTARS; i++)
			star_new(i, 0);
	else if (kind == S_MYSTIFY)
		mystify_init();
	else if (kind == S_MARQUEE)
		marquee_init();
	else if (kind == S_LOGO)
		logo_init();
}

void saver_frame(Surface *s)
{
	switch (kind) {
	case S_STARFIELD: starfield(s); break;
	case S_MYSTIFY: mystify(s); break;
	case S_MARQUEE: marquee(s); break;
	case S_LOGO: logo(s); break;
	default: fill(s->pm, 0, 0, W, H, (RGB){0, 0, 0}); break;
	}
}

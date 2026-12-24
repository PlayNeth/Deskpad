/* What conditional formats put beside a value: bars, and the sets of icons, drawn as shapes (on the screen and on paper). */
#include "sheet.h"

#include <math.h>

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

static const uint32_t RED = 0xd23b2e, AMBER = 0xf0b41e, GREEN = 0x43a046, GRAY = 0x757575, BLACK = 0x3c3c3c, WHITE = 0xffffff, BLUE = 0x3c6eb4, PALE = 0xd0d0d0, PINK = 0xf2a199, GOLD = 0xe8b021;

typedef struct { Paper *p; double x, y, s; } Icon;   /* (a square: places in it from 0 to 1) */

static void shape(const Icon *i, const double *v, int n, uint32_t c)
{
	double q[128];
	for (int k = 0; k < n; k++)
		q[2 * k] = i->x + v[2 * k] * i->s, q[2 * k + 1] = i->y + v[2 * k + 1] * i->s;
	paper_poly(i->p, q, n, rgb(c));
}

static void slice(const Icon *i, double cx, double cy, double r, double from, double to, uint32_t c)   /* (parts of a whole turn, clockwise from the top) */
{
	double v[64];
	int n = 0, whole = to - from >= 1, steps = 28;
	if (!whole)
		v[n++] = cx, v[n++] = cy;
	for (int k = 0; k <= steps - whole; k++) {
		double a = (from + (to - from) * k / steps) * 2 * M_PI;
		v[n++] = cx + r * sin(a), v[n++] = cy - r * cos(a);
	}
	shape(i, v, n / 2, c);
}
static void disc(const Icon *i, double r, uint32_t c) { slice(i, 0.5, 0.5, r, 0, 1, c); }

static void arrow(const Icon *i, int way, uint32_t c)   /* (eighths of a turn from up) */
{
	static const double up[] = {0.5, 0.06, 0.92, 0.5, 0.66, 0.5, 0.66, 0.92, 0.34, 0.92, 0.34, 0.5, 0.08, 0.5};
	double v[14], a = way * M_PI / 4;
	for (int k = 0; k < 7; k++) {
		double x = up[2 * k] - 0.5, y = up[2 * k + 1] - 0.5;
		v[2 * k] = 0.5 + x * cos(a) - y * sin(a), v[2 * k + 1] = 0.5 + x * sin(a) + y * cos(a);
	}
	shape(i, v, 7, c);
}

static void sign(const Icon *i, int which, uint32_t c)   /* (0 a cross, 1 an !, 2 a tick; c: its colour) */
{
	static const double x1[] = {0.27, 0.35, 0.35, 0.27, 0.73, 0.65, 0.65, 0.73}, x2[] = {0.65, 0.27, 0.73, 0.35, 0.35, 0.73, 0.27, 0.65}, bang[] = {0.42, 0.2, 0.58, 0.2, 0.55, 0.6, 0.45, 0.6},
		dot[] = {0.43, 0.67, 0.57, 0.67, 0.57, 0.8, 0.43, 0.8}, tick[] = {0.22, 0.52, 0.31, 0.43, 0.43, 0.56, 0.69, 0.27, 0.78, 0.35, 0.44, 0.74};
	if (which == 0)
		shape(i, x1, 4, c), shape(i, x2, 4, c);
	else if (which == 1)
		shape(i, bang, 4, c), shape(i, dot, 4, c);
	else
		shape(i, tick, 6, c);
}

static void star(const Icon *i, int half, uint32_t c)
{
	double v[22];
	int n = 0;
	for (int k = 0; k <= (half ? 5 : 9); k++) {   /* (the left half: from its foot round to the top) */
		double a = M_PI * (half ? 1 + k / 5.0 : k / 5.0), r = (k + half) & 1 ? 0.2 : 0.48;
		v[n++] = 0.5 + r * sin(a), v[n++] = 0.53 - r * cos(a);
	}
	shape(i, v, n / 2, c);
}

void icon_draw(Paper *p, double x, double y, double size, int set, int k)
{
	static const uint32_t three[] = {RED, AMBER, GREEN};
	static const int ways[3][5] = {{4, 2, 0}, {4, 3, 1, 0}, {4, 3, 2, 1, 0}};
	static const double diamond[] = {0.5, 0.04, 0.96, 0.5, 0.5, 0.96, 0.04, 0.5}, warn[] = {0.5, 0.08, 0.97, 0.92, 0.03, 0.92}, pole[] = {0.18, 0.06, 0.26, 0.06, 0.26, 0.95, 0.18, 0.95},
		flag[] = {0.28, 0.08, 0.92, 0.32, 0.28, 0.58}, frame[] = {0.02, 0.02, 0.98, 0.02, 0.98, 0.98, 0.02, 0.98}, upward[] = {0.5, 0.22, 0.92, 0.78, 0.08, 0.78}, downward[] = {0.08, 0.22, 0.92, 0.22, 0.5, 0.78},
		level[] = {0.12, 0.42, 0.88, 0.42, 0.88, 0.58, 0.12, 0.58};
	Icon i = {p, x, y, size};
	if (k < 0 || set < 0 || set >= ICON_SETS || k >= icon_sets[set].n)
		return;
	int n = icon_sets[set].n;
	uint32_t c = n == 3 ? three[k] : !k ? RED : k == n - 1 ? GREEN : AMBER;
	switch (set) {
	case 0: case 1: case 8: case 9: case 13: case 14:   /* arrows, in colours and in grey */
		arrow(&i, ways[n - 3][k], set == 1 || set == 9 || set == 14 ? GRAY : c);
		break;
	case 2: shape(&i, pole, 4, GRAY), shape(&i, flag, 3, c); break;
	case 3: disc(&i, 0.44, c); break;
	case 4: shape(&i, frame, 4, BLACK), disc(&i, 0.36, c); break;
	case 5:
		if (k == 2) disc(&i, 0.44, c);
		else shape(&i, k ? warn : diamond, k ? 3 : 4, c);
		break;
	case 6: disc(&i, 0.47, c), sign(&i, k, WHITE); break;
	case 7: sign(&i, k, c); break;
	case 10: disc(&i, 0.44, k == 0 ? BLACK : k == 1 ? GRAY : k == 2 ? PINK : RED); break;
	case 11: case 15:   /* (columns, so many of them filled) */
		for (int j = 0; j < 4; j++) {
			double l = 0.06 + j * 0.23, t = 0.72 - j * 0.2;
			const double bar[] = {l, t, l + 0.18, t, l + 0.18, 0.94, l, 0.94};
			shape(&i, bar, 4, j < k + (set == 11) ? BLUE : PALE);
		}
		break;
	case 12: disc(&i, 0.44, k ? three[k - 1] : BLACK); break;
	case 16:
		disc(&i, 0.46, GRAY), disc(&i, 0.41, k == 4 ? GRAY : WHITE);
		if (k && k < 4)
			slice(&i, 0.5, 0.5, 0.42, 0, k / 4.0, GRAY);
		break;
	case 17:
		star(&i, 0, k == 2 ? GOLD : PALE);
		if (k == 1)
			star(&i, 1, GOLD);
		break;
	case 18: shape(&i, k == 0 ? downward : k == 1 ? level : upward, k == 1 ? 4 : 3, c); break;
	default:
		for (int j = 0; j < 4; j++) {   /* (from the foot up) */
			double l = j & 1 ? 0.53 : 0.07, t = j < 2 ? 0.53 : 0.07;
			const double box[] = {l, t, l + 0.4, t, l + 0.4, t + 0.4, l, t + 0.4};
			shape(&i, box, 4, j < k ? BLUE : PALE);
		}
	}
}

double cond_icon(double h, double u)   /* (how large in a cell that high, so many of its units a point) */
{
	return fmax(fmin(12 * u, h - 2 * u), 3 * u);
}

void cond_draw(Paper *p, const CondLook *l, int h_, double x, double y, double w, double h, double u)
{
	if (l->bar) {
		const Cond *c = l->bar;
		double a = x + u + l->from * (w - 3 * u), len = (l->to - l->from) * (w - 3 * u), top = y + 0.75 * u, high = h - 2.25 * u;
		int below = l->zero >= 0 && l->to <= l->zero && l->from < l->zero;
		uint32_t k = below ? c->color[1] : c->color[0];
		if (len > 0.3 * u && high > 0) {
			if (c->smooth) {
				uint32_t px[64];
				for (int i = 0; i < 64; i++)   /* (paler, the further from where it begins) */
					px[below ? 63 - i : i] = 0xff000000u | color_tint(k, 0.85 * i / 63);
				paper_image(p, a, top, len, high, px, 64, 1);
			} else
				paper_fill(p, a, top, len, high, rgb(k));
		}
		if (l->zero > 0 && l->zero < 1)
			paper_line(p, x + u + l->zero * (w - 3 * u), y, x + u + l->zero * (w - 3 * u), y + h - u, 0.6 * u, LINE_DASHED, rgb(c->color[2]));
	}
	if (l->icons && l->icon >= 0) {
		double s = cond_icon(h, u), at = !l->hide || h_ == H_LEFT ? x + 1.5 * u : h_ == H_RIGHT ? x + w - s - 2 * u : h_ == H_CENTER ? x + (w - s) / 2 : x + 1.5 * u;
		icon_draw(p, at, y + (h - u - s) / 2, s, l->set, l->icon);
	}
}

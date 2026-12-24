/* Outlines: PowerPoint's own shapes by their names, as polygons, with what their yellow handles set (counted as it counts). */
#include "deck.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void to(Path *p, double x, double y)
{
	if (p->n == p->cap && !(p->xy = realloc(p->xy, (size_t)(p->cap = p->cap ? p->cap * 2 : 128) * 2 * sizeof *p->xy)))
		abort();
	p->xy[2 * p->n] = x, p->xy[2 * p->n++ + 1] = y;
}

void path_point(Shape *s, double x, double y, int op)
{
	if (s->npath % 64 == 0 && !(s->path = realloc(s->path, (size_t)(s->npath + 64) * sizeof *s->path)))
		abort();
	if (s->npath < 60000)
		s->path[s->npath++] = (PathPoint){(float)x, (float)y, op};
}

void path_curve(Shape *s, double x0, double y0, const double *q)
{
	for (int i = 1; i <= 12; i++) {
		double t = i / 12.0, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, e = t * t * t;
		path_point(s, a * x0 + b * q[0] + c * q[2] + e * q[4], a * y0 + b * q[1] + c * q[3] + e * q[5], P_LINE);
	}
}

static void part(Path *p, int closed)   /* (another piece from here) */
{
	if (p->nsub < 64)
		p->sub[p->nsub].from = p->n, p->sub[p->nsub++].closed = closed;
}

static void arc(Path *p, double cx, double cy, double rx, double ry, double from, double sweep)   /* (degrees; down the screen is on) */
{
	double big = fmax(rx, ry), step = big > 200 ? 3 : big > 40 ? 5 : 9;
	int n = (int)ceil(fabs(sweep) / step);
	n = n < 2 ? 2 : n;
	for (int i = 0; i <= n; i++) {
		double a = (from + sweep * i / n) * M_PI / 180;
		to(p, cx + cos(a) * rx, cy + sin(a) * ry);
	}
}

static void poly(Path *p, const double *q, int n)
{
	part(p, 1);
	for (int i = 0; i < n; i++)
		to(p, q[2 * i], q[2 * i + 1]);
}

static void star(Path *p, double w, double h, int points, double in, double fx, double fy)
{
	double rx = w / 2 * fx, ry = h / 2 * fy;
	part(p, 1);
	for (int i = 0; i < points * 2; i++) {
		double a = (-90 + i * 180.0 / points) * M_PI / 180, k = i & 1 ? in : 1;
		to(p, w / 2 + cos(a) * rx * k, h / 2 * fy + sin(a) * ry * k);
	}
}

static void round_box(Path *p, double w, double h, double a, double b, double c, double d)   /* (each corner's, from the top left round) */
{
	part(p, 1);
	a > 0 ? arc(p, a, a, a, a, 180, 90) : to(p, 0, 0);
	b > 0 ? arc(p, w - b, b, b, b, 270, 90) : to(p, w, 0);
	c > 0 ? arc(p, w - c, h - c, c, c, 0, 90) : to(p, w, h);
	d > 0 ? arc(p, d, h - d, d, d, 90, 90) : to(p, 0, h);
}

static void snip_box(Path *p, double w, double h, double a, double b, double c, double d)
{
	const double q[] = {0, a, a, 0, w - b, 0, w, b, w, h - c, w - c, h, d, h, 0, h - d};
	poly(p, q, 8);
}

/* an arrow to the right; the others are it, turned */
static int arrow(double w, double h, double a1, double a2, double *q)
{
	double dx = fmin(w, h) * a2, dy = h * a1 / 2, y = h / 2;
	dx = dx > w ? w : dx;
	const double r[] = {0, y - dy, w - dx, y - dy, w - dx, 0, w, y, w - dx, h, w - dx, y + dy, 0, y + dy};
	memcpy(q, r, sizeof r);
	return 7;
}

static const struct { const char *g; int n, a[4]; } usual[] = {
	{"roundRect", 1, {16667}}, {"triangle", 1, {50000}}, {"parallelogram", 1, {25000}}, {"trapezoid", 1, {25000}}, {"hexagon", 1, {25000}}, {"octagon", 1, {29289}}, {"star4", 1, {12500}}, {"star5", 1, {19098}}, {"star6", 1, {28868}}, {"star8", 1, {37500}},
	{"star10", 1, {42533}}, {"star12", 1, {37500}}, {"star16", 1, {37500}}, {"star24", 1, {37500}}, {"star32", 1, {37500}},
	{"rightArrow", 2, {50000, 50000}}, {"leftArrow", 2, {50000, 50000}}, {"upArrow", 2, {50000, 50000}}, {"downArrow", 2, {50000, 50000}}, {"leftRightArrow", 2, {50000, 50000}}, {"upDownArrow", 2, {50000, 50000}}, {"notchedRightArrow", 2, {50000, 50000}},
	{"chevron", 1, {50000}}, {"homePlate", 1, {50000}}, {"plus", 1, {25000}}, {"donut", 1, {25000}}, {"frame", 1, {12500}}, {"wedgeRectCallout", 2, {-20833, 62500}}, {"wedgeRoundRectCallout", 2, {-20833, 62500}}, {"wedgeEllipseCallout", 2, {-20833, 62500}},
	{"can", 1, {25000}}, {"cube", 1, {25000}}, {"round1Rect", 1, {16667}}, {"round2SameRect", 2, {16667, 0}}, {"round2DiagRect", 2, {16667, 0}}, {"snip1Rect", 1, {16667}}, {"snip2SameRect", 2, {16667, 0}}, {"snip2DiagRect", 2, {0, 16667}},
	{"pie", 2, {0, 16200000}}, {"arc", 2, {16200000, 0}}, {"chord", 2, {2700000, 16200000}}, {"blockArc", 3, {10800000, 0, 25000}}, {"leftBracket", 1, {8333}}, {"rightBracket", 1, {8333}}, {"leftBrace", 2, {8333, 50000}}, {"rightBrace", 2, {8333, 50000}},
	{"bentConnector3", 1, {50000}}, {"curvedConnector3", 1, {50000}}, {"mathPlus", 1, {23520}}, {"mathMinus", 1, {23520}}, {"corner", 2, {50000, 50000}}, {"halfFrame", 2, {33333, 33333}}, {"diagStripe", 1, {50000}}};
static const char *const plainly[] = {"rect", "ellipse", "rtTriangle", "diamond", "pentagon", "heart", "cloud", "line", "straightConnector1", "bentConnector2", "curvedConnector2", "lightningBolt", "sun", "moon", "smileyFace", "decagon", "heptagon", "dodecagon", "teardrop", "flowChartProcess",
	"flowChartDecision", "flowChartTerminator", "flowChartInputOutput", "flowChartConnector", "flowChartAlternateProcess", "flowChartPreparation", "flowChartManualOperation", "flowChartExtract", "flowChartMerge", "flowChartDocument", "flowChartMagneticDisk", "flowChartDelay", "flowChartOffpageConnector", "flowChartManualInput"};

int geom_adj(const char *g, int *adj)
{
	for (size_t i = 0; i < sizeof usual / sizeof *usual; i++)
		if (!strcmp(usual[i].g, g)) {
			memcpy(adj, usual[i].a, sizeof usual[i].a);
			return usual[i].n;
		}
	return 0;
}

int geom_known(const char *g)
{
	int a[8];
	for (size_t i = 0; i < sizeof plainly / sizeof *plainly; i++)
		if (!strcmp(plainly[i], g))
			return 1;
	return geom_adj(g, a) > 0;
}

int geom_open(const char *g)
{
	return !strcmp(g, "line") || strstr(g, "Connector1") || strstr(g, "Connector2") || strstr(g, "Connector3") || strstr(g, "Bracket") || strstr(g, "Brace") || !strcmp(g, "arc");
}

#define IS(t) (!strcmp(g, t))

/* The outlines by what they're like. Each family draws one of its own, w by h, and says whether it had it: g is its name, ss the shorter of
 * w and h, a what its handles set (parts of 1) */

static void own_path(const Shape *s, Path *p, double w, double h)
{
	part(p, 0);
	for (int i = 0; i < s->npath; i++) {
		const PathPoint *k = &s->path[i];
		if (k->op == P_MOVE && p->n > p->sub[p->nsub - 1].from)
			part(p, 0);
		if (k->op == P_CLOSE)
			p->sub[p->nsub - 1].closed = 1;
		else
			to(p, k->x * w, k->y * h);
	}
}

static int lines(const char *g, Path *p, double w, double h, const double *a)
{
	if (IS("line") || IS("straightConnector1"))
		part(p, 0), to(p, 0, 0), to(p, w, h);
	else if (IS("bentConnector2"))
		part(p, 0), to(p, 0, 0), to(p, w, 0), to(p, w, h);
	else if (IS("bentConnector3"))
		part(p, 0), to(p, 0, 0), to(p, w * a[0], 0), to(p, w * a[0], h), to(p, w, h);
	else if (!strncmp(g, "curvedConnector", 15)) {
		part(p, 0);
		for (int i = 0; i <= 24; i++) {
			double t = i / 24.0, u = 1 - t;
			if (g[15] == '2')
				to(p, 3 * u * u * t * w * 0.5 + 3 * u * t * t * w + t * t * t * w, 3 * u * t * t * h * 0.5 + t * t * t * h);
			else
				to(p, 3 * u * u * t * w * a[0] + 3 * u * t * t * w * a[0] + t * t * t * w, 3 * u * t * t * h + t * t * t * h);
		}
	} else
		return 0;
	return 1;
}

static int boxes(const char *g, Path *p, double w, double h, double ss, const double *a)   /* (and what's round: with their corners cut) */
{
	if (IS("ellipse") || IS("flowChartConnector"))
		part(p, 1), arc(p, w / 2, h / 2, w / 2, h / 2, 0, 360), p->n--;
	else if (IS("smileyFace")) {
		part(p, 1), arc(p, w / 2, h / 2, w / 2, h / 2, 0, 360), p->n--;
		part(p, 0), arc(p, w / 2, h * 0.52, w * 0.28, h * 0.26, 25, 130);
		part(p, 0), arc(p, w * 0.35, h * 0.37, w * 0.045, h * 0.045, 0, 360);
		part(p, 0), arc(p, w * 0.65, h * 0.37, w * 0.045, h * 0.045, 0, 360);
	} else if (IS("roundRect") || IS("flowChartAlternateProcess") || IS("flowChartTerminator")) {
		double r = ss * (IS("roundRect") ? fmin(a[0], 0.5) : IS("flowChartTerminator") ? 0.5 : 0.16667);
		round_box(p, w, h, r, r, r, r);
	} else if (IS("round1Rect"))
		round_box(p, w, h, 0, ss * a[0], 0, 0);
	else if (IS("round2SameRect"))
		round_box(p, w, h, ss * a[0], ss * a[0], ss * a[1], ss * a[1]);
	else if (IS("round2DiagRect"))
		round_box(p, w, h, ss * a[0], ss * a[1], ss * a[0], ss * a[1]);
	else if (IS("snip1Rect"))
		snip_box(p, w, h, 0, ss * a[0], 0, 0);
	else if (IS("snip2SameRect"))
		snip_box(p, w, h, ss * a[0], ss * a[0], ss * a[1], ss * a[1]);
	else if (IS("snip2DiagRect"))
		snip_box(p, w, h, ss * a[0], ss * a[1], ss * a[0], ss * a[1]);
	else
		return 0;
	return 1;
}

/* as many sides as it says, all alike: stretched to fill its box */
static void regular(Path *p, double w, double h, int k)
{
	double q[24], x0 = 2, x1 = -2, y0 = 2, y1 = -2;
	for (int i = 0; i < k; i++) {
		double t = (-90 + i * 360.0 / k + (k == 10 || k == 12 ? 180.0 / k : 0)) * M_PI / 180;
		q[2 * i] = cos(t), q[2 * i + 1] = sin(t);
		x0 = fmin(x0, q[2 * i]), x1 = fmax(x1, q[2 * i]), y0 = fmin(y0, q[2 * i + 1]), y1 = fmax(y1, q[2 * i + 1]);
	}
	for (int i = 0; i < k; i++)
		q[2 * i] = (q[2 * i] - x0) / (x1 - x0) * w, q[2 * i + 1] = (q[2 * i + 1] - y0) / (y1 - y0) * h;
	poly(p, q, k);
}

static int polygons(const char *g, Path *p, double w, double h, double ss, const double *a)
{
	if (IS("triangle") || IS("flowChartExtract")) {
		double x = IS("triangle") ? w * a[0] : w / 2;
		const double t[] = {0, h, x, 0, w, h};
		poly(p, t, 3);
	} else if (IS("flowChartMerge")) {
		const double t[] = {0, 0, w, 0, w / 2, h};
		poly(p, t, 3);
	} else if (IS("rtTriangle")) {
		const double t[] = {0, h, 0, 0, w, h};
		poly(p, t, 3);
	} else if (IS("diamond") || IS("flowChartDecision")) {
		const double t[] = {0, h / 2, w / 2, 0, w, h / 2, w / 2, h};
		poly(p, t, 4);
	} else if (IS("parallelogram") || IS("flowChartInputOutput")) {
		double x = IS("parallelogram") ? fmin(ss * a[0], w) : w / 5;
		const double t[] = {0, h, x, 0, w, 0, w - x, h};
		poly(p, t, 4);
	} else if (IS("trapezoid")) {
		double x = fmin(ss * a[0], w / 2);
		const double t[] = {0, h, x, 0, w - x, 0, w, h};
		poly(p, t, 4);
	} else if (IS("flowChartManualOperation")) {
		const double t[] = {0, 0, w, 0, w * 0.8, h, w * 0.2, h};
		poly(p, t, 4);
	} else if (IS("flowChartManualInput")) {
		const double t[] = {0, h * 0.2, w, 0, w, h, 0, h};
		poly(p, t, 4);
	} else if (IS("flowChartOffpageConnector")) {
		const double t[] = {0, 0, w, 0, w, h * 0.8, w / 2, h, 0, h * 0.8};
		poly(p, t, 5);
	} else if (IS("pentagon") || IS("heptagon") || IS("decagon") || IS("dodecagon"))
		regular(p, w, h, IS("pentagon") ? 5 : IS("heptagon") ? 7 : IS("decagon") ? 10 : 12);
	else if (IS("hexagon") || IS("flowChartPreparation")) {
		double x = IS("hexagon") ? fmin(ss * a[0], w / 2) : w * 0.2;
		const double t[] = {0, h / 2, x, 0, w - x, 0, w, h / 2, w - x, h, x, h};
		poly(p, t, 6);
	} else if (IS("octagon")) {
		double x = ss * a[0];
		snip_box(p, w, h, x, x, x, x);
	} else if (!strncmp(g, "star", 4)) {
		int k = atoi(g + 4);
		if (k == 5)
			star(p, w, h, 5, a[0] * 2, 1.05146, 1.10557);
		else
			star(p, w, h, k < 4 ? 4 : k > 100 ? 100 : k, a[0] * 2, k == 6 || k == 10 ? k == 6 ? 1.1547 : 1.05146 : 1, 1);
	} else
		return 0;
	return 1;
}

static int arrows(const char *g, Path *p, double w, double h, double ss, const double *a)
{
	double q[48];
	if (IS("rightArrow") || IS("leftArrow") || IS("upArrow") || IS("downArrow")) {
		int up = IS("upArrow") || IS("downArrow"), k = arrow(up ? h : w, up ? w : h, a[0], a[1], q);
		part(p, 1);
		for (int i = 0; i < k; i++) {
			double x = q[2 * i], y = q[2 * i + 1];
			up ? to(p, y, IS("upArrow") ? h - x : x) : to(p, IS("leftArrow") ? w - x : x, y);
		}
	} else if (IS("leftRightArrow") || IS("upDownArrow")) {
		int up = IS("upDownArrow");
		double L = up ? h : w, T = up ? w : h, dx = fmin(ss * a[1], L / 2), dy = T * a[0] / 2, y = T / 2;
		const double t[] = {0, y, dx, 0, dx, y - dy, L - dx, y - dy, L - dx, 0, L, y, L - dx, T, L - dx, y + dy, dx, y + dy, dx, T};
		part(p, 1);
		for (int i = 0; i < 10; i++)
			up ? to(p, t[2 * i + 1], t[2 * i]) : to(p, t[2 * i], t[2 * i + 1]);
	} else if (IS("notchedRightArrow")) {
		int k = arrow(w, h, a[0], a[1], q);
		poly(p, q, k), to(p, fmin(ss * a[1], w) * a[0], h / 2);
	} else if (IS("chevron") || IS("homePlate")) {
		double x = fmin(ss * a[0], w);
		const double t[] = {0, 0, w - x, 0, w, h / 2, w - x, h, 0, h, x, h / 2};
		poly(p, t, IS("chevron") ? 6 : 5);
	} else
		return 0;
	return 1;
}

static int crosses_and_frames(const char *g, Path *p, double w, double h, double ss, const double *a)
{
	if (IS("plus")) {
		double x = ss * fmin(a[0], 0.5);
		const double t[] = {0, x, x, x, x, 0, w - x, 0, w - x, x, w, x, w, h - x, w - x, h - x, w - x, h, x, h, x, h - x, 0, h - x};
		poly(p, t, 12);
	} else if (IS("mathPlus") || IS("mathMinus")) {
		double t = ss * a[0] / 2, L = w * 0.3685, V = h * 0.3685, x = w / 2, y = h / 2;
		const double u[] = {x - L, y - t, x - t, y - t, x - t, y - V, x + t, y - V, x + t, y - t, x + L, y - t, x + L, y + t, x + t, y + t, x + t, y + V, x - t, y + V, x - t, y + t, x - L, y + t};
		const double m[] = {x - L, y - t, x + L, y - t, x + L, y + t, x - L, y + t};
		IS("mathPlus") ? poly(p, u, 12) : poly(p, m, 4);
	} else if (IS("corner") || IS("halfFrame") || IS("diagStripe")) {
		double t1 = ss * a[0], t2 = ss * a[1];
		const double c[] = {0, 0, t2, 0, t2, h - t1, w, h - t1, w, h, 0, h}, f[] = {0, 0, w, 0, w - t1 * w / h, t1, t2, t1, t2, h - t2 * h / w, 0, h}, d[] = {0, h * a[0], w * a[0], 0, w, 0, 0, h};
		IS("corner") ? poly(p, c, 6) : IS("halfFrame") ? poly(p, f, 6) : poly(p, d, 4);
	} else if (IS("donut")) {
		double r = ss * fmin(a[0], 0.5);
		part(p, 1), arc(p, w / 2, h / 2, w / 2, h / 2, 0, 360);
		part(p, 2), arc(p, w / 2, h / 2, w / 2 - r, h / 2 - r, 360, -360);   /* (2: a hole in the one before) */
	} else if (IS("frame")) {
		double r = ss * fmin(a[0], 0.5);
		const double o[] = {0, 0, w, 0, w, h, 0, h}, i[] = {r, r, r, h - r, w - r, h - r, w - r, r};
		poly(p, o, 4), poly(p, i, 4), p->sub[p->nsub - 1].closed = 2;
	} else
		return 0;
	return 1;
}

static void callout(const char *g, Path *p, double w, double h, double ss, const double *a)   /* (a box, or an ellipse, with a tail) */
{
	double x = w / 2 + w * a[0], y = h / 2 + h * a[1], dx = x - w / 2, dy = y - h / 2;
	if (IS("wedgeEllipseCallout")) {
		double t = atan2(dy / (h / 2), dx / (w / 2)) * 180 / M_PI;
		part(p, 1), arc(p, w / 2, h / 2, w / 2, h / 2, t + 11, 338), to(p, x, y);
		return;
	}
	int side = fabs(dx) * h > fabs(dy) * w ? dx < 0 ? 3 : 1 : dy < 0 ? 0 : 2;   /* (which edge the tail's from, top first) */
	double r = IS("wedgeRoundRectCallout") ? ss * 0.16667 : 0, u = side & 1 ? h : w, k = (side & 1 ? dy : dx) < 0 ? u * 7 / 24 : u * 17 / 24, e = u / 8;
	part(p, 1);
	r > 0 ? arc(p, r, r, r, r, 180, 90) : to(p, 0, 0);
	if (side == 0)
		to(p, k - e, 0), to(p, x, y), to(p, k + e, 0);
	r > 0 ? arc(p, w - r, r, r, r, 270, 90) : to(p, w, 0);
	if (side == 1)
		to(p, w, k - e), to(p, x, y), to(p, w, k + e);
	r > 0 ? arc(p, w - r, h - r, r, r, 0, 90) : to(p, w, h);
	if (side == 2)
		to(p, k + e, h), to(p, x, y), to(p, k - e, h);
	r > 0 ? arc(p, r, h - r, r, r, 90, 90) : to(p, 0, h);
	if (side == 3)
		to(p, 0, k + e), to(p, x, y), to(p, 0, k - e);
}

static void arc_shape(const char *g, Path *p, double w, double h, double ss, const double *a)
{
	double f = a[0] * 100000 / 60000, z = a[1] * 100000 / 60000, sw = fmod(z - f + 720, 360);
	sw = sw < 0.01 ? 360 : sw;
	if (IS("blockArc")) {
		double r = ss * fmin(a[2], 0.5);
		part(p, 1), arc(p, w / 2, h / 2, w / 2, h / 2, f, sw), arc(p, w / 2, h / 2, w / 2 - r, h / 2 - r, f + sw, -sw);
	} else {
		part(p, IS("arc") ? 0 : 1), arc(p, w / 2, h / 2, w / 2, h / 2, f, sw);
		if (IS("pie"))
			to(p, w / 2, h / 2);
	}
}

static void bracket(const char *g, Path *p, double w, double h, double ss, const double *a)
{
	int left = *g == 'l', brace = strstr(g, "Brace") != NULL;
	double r = fmin(ss * a[0], h / (brace ? 4 : 2)), m = h * a[1], from = p->n;
	part(p, 0);
	if (brace)
		arc(p, w, r, w / 2, r, 270, -90), arc(p, 0, m - r, w / 2, r, 0, 90), arc(p, 0, m + r, w / 2, r, 270, 90), arc(p, w, h - r, w / 2, r, 180, -90);
	else
		arc(p, w, r, w, r, 270, -90), arc(p, w, h - r, w, r, 180, -90);
	for (int i = (int)from; !left && i < p->n; i++)
		p->xy[2 * i] = w - p->xy[2 * i];
}

static int solids_and_arcs(const char *g, Path *p, double w, double h, double ss, const double *a)
{
	if (IS("can") || IS("flowChartMagneticDisk")) {
		double r = IS("can") ? fmin(ss * a[0], h) / 2 : h / 6;
		part(p, 1), arc(p, w / 2, r, w / 2, r, 180, 180), arc(p, w / 2, h - r, w / 2, r, 0, 180);
		part(p, 0), arc(p, w / 2, r, w / 2, r, 180, -180);
	} else if (IS("cube")) {
		double r = ss * a[0];
		const double o[] = {0, r, r, 0, w, 0, w, h - r, w - r, h, 0, h};
		poly(p, o, 6);
		part(p, 0), to(p, 0, r), to(p, w - r, r), to(p, w, 0);
		part(p, 0), to(p, w - r, r), to(p, w - r, h);
	} else if (IS("pie") || IS("arc") || IS("chord") || IS("blockArc"))
		arc_shape(g, p, w, h, ss, a);
	else if (strstr(g, "Bracket") || strstr(g, "Brace"))
		bracket(g, p, w, h, ss, a);
	else
		return 0;
	return 1;
}

static void cloud(Path *p, double w, double h)
{
	static const double c[][5] = {{0.17, 0.52, 0.165, 0.21, 0}, {0.25, 0.28, 0.17, 0.21, 0}, {0.47, 0.2, 0.16, 0.19, 0}, {0.7, 0.22, 0.17, 0.21, 0}, {0.84, 0.45, 0.155, 0.22, 0}, {0.76, 0.72, 0.18, 0.21, 0}, {0.53, 0.8, 0.17, 0.19, 0}, {0.29, 0.75, 0.17, 0.19, 0}};
	part(p, 1);
	for (int i = 0; i < 90; i++) {   /* (round it: the farthest any of them reaches) */
		double t = (180 + i * 4) * M_PI / 180, dx = cos(t), dy = sin(t), far = 0.2;
		for (int k = 0; k < 8; k++) {
			double A = dx * dx / (c[k][2] * c[k][2]) + dy * dy / (c[k][3] * c[k][3]), ex = 0.5 - c[k][0], ey = 0.5 - c[k][1];
			double B = 2 * (ex * dx / (c[k][2] * c[k][2]) + ey * dy / (c[k][3] * c[k][3])), C = ex * ex / (c[k][2] * c[k][2]) + ey * ey / (c[k][3] * c[k][3]) - 1, D = B * B - 4 * A * C;
			if (D > 0)
				far = fmax(far, (-B + sqrt(D)) / (2 * A));
		}
		to(p, (0.5 + dx * far) * w, (0.5 + dy * far) * h);
	}
}

static int pictures(const char *g, Path *p, double w, double h)
{
	if (IS("heart")) {
		part(p, 1);
		for (int i = 0; i < 60; i++) {
			double t = i * M_PI / 30, x = 16 * pow(sin(t), 3), y = 13 * cos(t) - 5 * cos(2 * t) - 2 * cos(3 * t) - cos(4 * t);
			to(p, (x + 16) / 32 * w, (12 - y) / 29 * h);
		}
	} else if (IS("cloud"))
		cloud(p, w, h);
	else if (IS("lightningBolt")) {
		static const double t[] = {8472, 0, 12860, 6080, 11050, 6797, 16577, 12007, 14767, 12877, 21600, 21600, 10012, 14915, 12222, 13987, 5022, 9705, 7602, 8382, 0, 3890};
		double q[22];
		for (int i = 0; i < 11; i++)
			q[2 * i] = t[2 * i] / 21600 * w, q[2 * i + 1] = t[2 * i + 1] / 21600 * h;
		poly(p, q, 11);
	} else if (IS("sun")) {
		star(p, w, h, 8, 0.66, 1, 1);
		part(p, 0), arc(p, w / 2, h / 2, w * 0.27, h * 0.27, 0, 360);
	} else if (IS("moon")) {
		part(p, 1), arc(p, w, h / 2, w, h / 2, 270, -180), arc(p, w * 1.15, h / 2, w * 0.65, h / 2, 103, 154);
	} else if (IS("teardrop")) {
		part(p, 1), arc(p, w / 2, h / 2, w / 2, h / 2, 0, 270), to(p, w, 0);
	} else if (IS("flowChartDelay")) {
		part(p, 1), to(p, 0, 0), arc(p, w / 2, h / 2, w / 2, h / 2, 270, 180), to(p, 0, h);
	} else if (IS("flowChartDocument")) {
		part(p, 1), to(p, 0, 0), to(p, w, 0), to(p, w, h * 0.82);
		for (int i = 1; i <= 20; i++)
			to(p, w * (1 - i / 20.0), h * (0.88 - 0.06 * cos(i * M_PI / 10) - 0.05 * sin(i * M_PI / 10) * (i < 10 ? 0.4 : 1.4)));
	} else
		return 0;
	return 1;
}

static void make(const Shape *s, Path *p)
{
	const char *g = s->geom;
	double w = s->w, h = s->h, ss = fmin(w, h), a[4] = {0};
	int adj[8] = {0}, n = geom_adj(g, adj);
	for (int i = 0; i < 4; i++)
		a[i] = (i < s->nadj && n ? s->adj[i] : adj[i]) / 100000.0;
	if (s->npath)
		own_path(s, p, w, h);
	else if (IS("wedgeRectCallout") || IS("wedgeRoundRectCallout") || IS("wedgeEllipseCallout"))
		callout(g, p, w, h, ss, a);
	else if (!lines(g, p, w, h, a) && !boxes(g, p, w, h, ss, a) && !polygons(g, p, w, h, ss, a) && !arrows(g, p, w, h, ss, a) &&
	         !crosses_and_frames(g, p, w, h, ss, a) && !solids_and_arcs(g, p, w, h, ss, a) && !pictures(g, p, w, h)) {   /* (one we haven't: its box) */
		const double t[] = {0, 0, w, 0, w, h, 0, h};
		poly(p, t, 4);
	}
}

void geom_path(const Shape *s, Path *p)
{
	p->n = p->nsub = 0;
	make(s, p);
	for (int i = 0; i < p->n; i++) {
		p->xy[2 * i] = s->flipx ? s->w - p->xy[2 * i] : p->xy[2 * i];
		p->xy[2 * i + 1] = s->flipy ? s->h - p->xy[2 * i + 1] : p->xy[2 * i + 1];
	}
}

void geom_text(const Shape *s, double r[4])
{
	const char *g = s->geom;
	double w = s->w, h = s->h, ss = fmin(w, h), x0 = 0, y0 = 0, x1 = 1, y1 = 1;
	int adj[8] = {0};
	geom_adj(g, adj);
	double a = (s->nadj ? s->adj[0] : adj[0]) / 100000.0, b = (s->nadj > 1 ? s->adj[1] : adj[1]) / 100000.0;
	if (s->npath)
		;
	else if (IS("ellipse") || IS("flowChartConnector") || IS("wedgeEllipseCallout") || IS("donut") || IS("smileyFace") || IS("teardrop"))
		x0 = y0 = 0.146, x1 = y1 = 0.854;
	else if (IS("roundRect") || IS("wedgeRoundRectCallout") || IS("flowChartAlternateProcess"))
		x0 = ss * (IS("roundRect") ? fmin(a, 0.5) : 0.16667) * 0.293 / w, y0 = x0 * w / h, x1 = 1 - x0, y1 = 1 - y0;
	else if (IS("triangle"))
		x0 = a / 2, x1 = a / 2 + 0.5, y0 = 0.5;
	else if (IS("rtTriangle"))
		x0 = 1.0 / 12, x1 = 7.0 / 12, y0 = 7.0 / 12, y1 = 11.0 / 12;
	else if (IS("diamond") || IS("flowChartDecision"))
		x0 = y0 = 0.25, x1 = y1 = 0.75;
	else if (IS("hexagon") || IS("octagon") || IS("plus") || IS("flowChartPreparation"))
		x0 = 0.12, x1 = 0.88, y0 = 0.12, y1 = 0.88;
	else if (IS("pentagon"))
		x0 = 0.19, x1 = 0.81, y0 = 0.25;
	else if (!strncmp(g, "star", 4))
		x0 = 0.31, x1 = 0.69, y0 = 0.38, y1 = 0.77;
	else if (IS("heart"))
		x0 = 0.17, x1 = 0.83, y0 = 0.22, y1 = 0.66;
	else if (IS("cloud"))
		x0 = 0.14, x1 = 0.8, y0 = 0.2, y1 = 0.8;
	else if (IS("rightArrow") || IS("leftArrow") || IS("leftRightArrow"))
		y0 = (1 - a) / 2, y1 = 1 - y0, x0 = IS("rightArrow") ? 0 : fmin(ss * b / w, 1) * (1 - a), x1 = IS("leftArrow") ? 1 : 1 - fmin(ss * b / w, 1) * (1 - a);
	else if (IS("upArrow") || IS("downArrow") || IS("upDownArrow"))
		x0 = (1 - a) / 2, x1 = 1 - x0, y0 = IS("downArrow") ? 0 : fmin(ss * b / h, 1) * (1 - a), y1 = IS("upArrow") ? 1 : 1 - fmin(ss * b / h, 1) * (1 - a);
	else if (IS("chevron"))
		x0 = fmin(ss * a / w, 0.45), x1 = 1 - x0;
	else if (IS("homePlate"))
		x1 = 1 - fmin(ss * a / w, 1) / 2;
	else if (IS("parallelogram") || IS("flowChartInputOutput") || IS("trapezoid"))
		x0 = 0.15, x1 = 0.85, y0 = 0.1, y1 = IS("trapezoid") ? 1 : 0.9;
	else if (IS("can"))
		y0 = fmin(ss * a, h) / h;
	else if (IS("cube"))
		y0 = ss * a / h, x1 = 1 - ss * a / w;
	else if (IS("frame"))
		x0 = ss * a / w, x1 = 1 - x0, y0 = ss * a / h, y1 = 1 - y0;
	r[0] = x0 * w, r[1] = y0 * h, r[2] = (x1 - x0) * w, r[3] = (y1 - y0) * h;
	if (s->flipy && !s->npath && (IS("triangle") || IS("can")))
		r[1] = h - r[1] - r[3];
}

/* ---------- the yellow handles ---------- */

int geom_handle(const Shape *s, int i, double *x, double *y)
{
	const char *g = s->geom;
	double w = s->w, h = s->h, ss = fmin(w, h), a[2];
	int adj[8] = {0}, n = geom_adj(g, adj);
	if (s->npath || i >= 2 || i >= n)
		return 0;
	for (int k = 0; k < 2; k++)
		a[k] = (k < s->nadj ? s->adj[k] : adj[k]) / 100000.0;
	if (IS("roundRect") || IS("round1Rect") || IS("snip1Rect") || IS("octagon") || IS("plus") || IS("hexagon") || IS("parallelogram") || IS("trapezoid") || IS("donut") || IS("frame") || IS("cube"))
		*x = ss * a[0], *y = IS("donut") ? h / 2 : 0;
	else if (IS("triangle"))
		*x = w * a[0], *y = 0;
	else if (IS("can"))
		*x = w / 2, *y = fmin(ss * a[0], h);
	else if (IS("chevron") || IS("homePlate"))
		*x = w - ss * a[0], *y = 0;
	else if (!strncmp(g, "star", 4))
		*x = w / 2, *y = h / 2 - h * fmin(a[0], 0.5);
	else if (IS("rightArrow") || IS("leftArrow") || IS("leftRightArrow") || IS("notchedRightArrow")) {
		if (i)
			*x = ss * a[1], *y = 0;
		else
			*x = IS("leftRightArrow") ? w / 2 : w, *y = h * (1 - a[0]) / 2;
		if ((IS("rightArrow") || IS("notchedRightArrow")))
			*x = i ? w - *x : 0;
	} else if (IS("upArrow") || IS("downArrow") || IS("upDownArrow")) {
		if (i)
			*y = IS("downArrow") ? h - ss * a[1] : ss * a[1], *x = 0;
		else
			*y = IS("upDownArrow") ? h / 2 : IS("upArrow") ? h : 0, *x = w * (1 - a[0]) / 2;
	} else if (strstr(g, "Callout")) {
		if (i)
			return 0;
		*x = w / 2 + w * a[0], *y = h / 2 + h * a[1];
	} else if (IS("bentConnector3") || IS("curvedConnector3")) {
		*x = w * a[0], *y = h / 2;
	} else
		return 0;
	*x = s->flipx ? w - *x : *x, *y = s->flipy ? h - *y : *y;
	return 1;
}

void geom_drag(Shape *s, int i, double x, double y)
{
	const char *g = s->geom;
	double w = s->w, h = s->h, ss = fmax(fmin(w, h), 1), v, top = 0.5;
	int adj[8] = {0}, n = geom_adj(g, adj);
	for (int k = s->nadj; k < n && k < 8; k++)
		s->adj[k] = adj[k];
	s->nadj = (uint8_t)(s->nadj > n ? s->nadj : n);
	x = s->flipx ? w - x : x, y = s->flipy ? h - y : y;
	if (strstr(g, "Callout")) {
		s->adj[0] = (int)((x - w / 2) / fmax(w, 1) * 100000), s->adj[1] = (int)((y - h / 2) / fmax(h, 1) * 100000);
		return;
	}
	if (IS("triangle") || IS("bentConnector3") || IS("curvedConnector3"))
		v = x / fmax(w, 1), top = IS("triangle") ? 1 : 3;
	else if (IS("can"))
		v = y / ss, top = h / ss;
	else if (IS("chevron") || IS("homePlate"))
		v = (w - x) / ss, top = w / ss;
	else if (!strncmp(g, "star", 4))
		v = (h / 2 - y) / fmax(h, 1);
	else if (IS("upArrow") || IS("downArrow") || IS("upDownArrow"))
		v = i ? (IS("downArrow") ? h - y : y) / ss : 1 - 2 * x / fmax(w, 1), top = i ? h / ss : 1;
	else if (strstr(g, "Arrow"))
		v = i ? (IS("leftArrow") || IS("leftRightArrow") ? x : w - x) / ss : 1 - 2 * y / fmax(h, 1), top = i ? w / ss : 1;
	else
		v = x / ss, top = IS("parallelogram") ? w / ss : IS("trapezoid") || IS("hexagon") ? w / 2 / ss : IS("cube") ? 1 : 0.5;
	double low = IS("bentConnector3") || IS("curvedConnector3") ? -2 : 0;
	s->adj[i] = (int)((v < low ? low : v > top ? top : v) * 100000);
}

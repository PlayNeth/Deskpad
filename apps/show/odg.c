/* Shapes as OpenDocument has them in its files (art.h): their places, fills, lines and outlines, read and written. */
#include "art.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

double odf_len(const char *v, double other)   /* (points) */
{
	char *e;
	if (!v || !*v)
		return other;
	double k = strtod(v, &e);
	if (e == v || !isfinite(k))
		return other;
	return !strncmp(e, "cm", 2) ? k * 72 / 2.54 : !strncmp(e, "mm", 2) ? k * 72 / 25.4 : !strncmp(e, "in", 2) ? k * 72 : !strncmp(e, "px", 2) ? k * 0.75 : !strncmp(e, "pc", 2) ? k * 12 : k;
}
double odf_lena(const Node *n, const char *k, double other) { return odf_len(at(n, k), other); }
uint32_t odf_color(const char *v, uint32_t other)
{
	return v && *v == '#' && strlen(v) == 7 ? (uint32_t)strtoul(v + 1, NULL, 16) : other;
}
static int same(const char *a, const char *b) { return a && b && !strcmp(a, b); }

/* ---------- fills and lines ---------- */

Paint odf_paint(const Odf *in, const Graphic *w, Paint other)
{
	Paint p = {0};
	double k = w->clear ? strtod(w->clear, NULL) : 100;
	if (!w->fill)
		return other;
	if (!strcmp(w->fill, "none"))
		return p;
	p = paint_solid(odf_color(w->color, 0x729fcf));
	if (!strcmp(w->fill, "gradient")) {
		const Node *g = in->style(in->arg, "gradient", w->shade);
		const char *st = at(g, "style"), *an = at(g, "angle");
		if (g) {
			double a = an ? strtod(an, NULL) : 0;
			uint32_t c0 = odf_color(at(g, "start-color"), 0), c1 = odf_color(at(g, "end-color"), 0xffffff);
			if (an && !strstr(an, "deg") && !strstr(an, "rad"))
				a /= 10;   /* (a number alone: tenths of a degree) */
			p.angle = (int16_t)(((90 - (int)lround(a)) % 360 + 360) % 360);
			int from = (int)fmin(fmax(at_num(g, "border", 0), 0), 90);
			p.kind = same(st, "linear") || same(st, "axial") || !st ? PAINT_SHADE : PAINT_ROUND, p.c = c0;
			for (const Node *q = g->kid; q && p.nstop < STOPS; q = q->next)
				if (is(q, "gradient-stop"))
					p.stop[p.nstop].c = odf_color(at(q, "color-value"), 0), p.stop[p.nstop++].at = (int)lround(fmin(fmax(at_num(q, "offset", 0), 0), 1) * 100);
			if (p.nstop < 2) {
				p.nstop = 0;
				if (same(st, "axial"))
					p.nstop = 3, p.stop[0].c = p.stop[2].c = c1, p.stop[1].c = c0, p.stop[1].at = 50, p.stop[2].at = 100;
				else
					p.nstop = 2, p.stop[0].c = c0, p.stop[0].at = from, p.stop[1].c = c1, p.stop[1].at = 100;
			}
			if (p.kind == PAINT_ROUND) {   /* (its own go from the edge in: the other way round) */
				p.angle = 0;
				for (int i = 0; i < p.nstop / 2; i++) {
					uint32_t t = p.stop[i].c;
					int m = p.stop[i].at;
					p.stop[i].c = p.stop[p.nstop - 1 - i].c, p.stop[p.nstop - 1 - i].c = t;
					p.stop[i].at = 100 - p.stop[p.nstop - 1 - i].at, p.stop[p.nstop - 1 - i].at = 100 - m;
				}
			}
		}
	} else if (!strcmp(w->fill, "bitmap")) {
		int pic = in->picture(in->arg, at(in->style(in->arg, "fill-image", w->image), "href"));
		p = pic ? (Paint){.kind = PAINT_PIC, .pic = pic} : paint_solid(0xd9d9d9);
	}
	p.clear = (uint8_t)(k < 0 || k > 100 ? 0 : 100 - k);
	return p;
}

void odf_graphic(const Node *g, Graphic *w, Shape *s)
{
	static const char *const pads[] = {"padding-left", "padding-top", "padding-right", "padding-bottom"};
	const char *v;
	if (!g)
		return;
#define TAKE(field, key) if ((v = at(g, key))) w->field = v
	TAKE(fill, "fill"); TAKE(color, "fill-color"); TAKE(shade, "fill-gradient-name"); TAKE(image, "fill-image-name"); TAKE(clear, "opacity"); TAKE(stroke, "stroke"); TAKE(line, "stroke-color"); TAKE(width, "stroke-width"); TAKE(dash, "stroke-dash"); TAKE(m0, "marker-start"); TAKE(m1, "marker-end");
	if ((v = at(g, "shadow")))
		w->shadow = !strcmp(v, "visible");
	if (!s)
		return;
	if ((v = at(g, "padding")))
		for (int i = 0; i < 4; i++)
			s->in[i] = (float)odf_len(v, 0);
	for (int i = 0; i < 4; i++)
		if ((v = at(g, pads[i])))
			s->in[i] = (float)odf_len(v, 0);
	if ((v = at(g, "textarea-vertical-align")))
		s->valign = !strcmp(v, "middle") ? 1 : !strcmp(v, "bottom") ? 2 : 0;
	if ((v = at(g, "auto-grow-height")))
		s->fit = !strcmp(v, "true") ? FIT_GROW : s->fit == FIT_GROW ? FIT_NONE : s->fit;
	if ((v = at(g, "fit-to-size")))
		s->fit = !strcmp(v, "shrink-to-fit") ? FIT_SHRINK : s->fit == FIT_SHRINK ? FIT_NONE : s->fit;
	if ((v = at(g, "wrap-option")))
		s->wrap = strcmp(v, "no-wrap") != 0;
	if ((v = at(g, "auto-grow-width")) && !strcmp(v, "true"))
		s->wrap = 0;
	if ((v = at(g, "mirror")))
		s->flipx = strstr(v, "horizontal") != NULL, s->flipy = strstr(v, "vertical") != NULL;
	if ((v = at(g, "clip")) && !strncmp(v, "rect(", 5)) {
		double q[4] = {0};
		const char *p = v + 5;
		for (int i = 0; i < 4 && *p && *p != ')'; i++) {   /* (top, right, bottom, left) */
			q[i] = odf_len(p, 0);
			p += strcspn(p, ", )"), p += strspn(p, ", ");
		}
		s->crop[0] = (float)q[3], s->crop[1] = (float)q[0], s->crop[2] = (float)q[1], s->crop[3] = (float)q[2];   /* (lengths, made parts once the picture's known) */
	}
}

static int tip_of(const char *m)
{
	return !m || !*m ? TIP_NONE : strstr(m, "ircle") ? TIP_ROUND : strstr(m, "iamond") || strstr(m, "quare") ? TIP_DIAMOND : strstr(m, "ine") || strstr(m, "pen") ? TIP_OPEN : TIP_ARROW;
}

void odf_line(const Odf *in, const Graphic *w, Shape *s)
{
	if (w->stroke)
		s->line = !strcmp(w->stroke, "none") ? AUTO_COLOR : odf_color(w->line, 0x3465a4);
	s->line_w = (float)odf_len(w->width, 0);
	s->line_w = s->line_w < 0.3f ? 0.5f : s->line_w;
	if (w->stroke && !strcmp(w->stroke, "dash")) {
		const Node *d = in->style(in->arg, "stroke-dash", w->dash);
		const char *a = at(d, "dots1-length");
		s->dash = !a || (strchr(a, '%') ? strtod(a, NULL) <= 150 : odf_len(a, 0) <= s->line_w * 1.5) ? 2 : 1;
	}
	s->tip0 = (uint8_t)tip_of(w->m0), s->tip1 = (uint8_t)tip_of(w->m1);
	s->shadow = (uint8_t)w->shadow;
}

/* ---------- where they are ---------- */

void odf_place(const Node *n, Shape *s)
{
	const char *t = at(n, "transform");
	s->x = odf_lena(n, "x", 0), s->y = odf_lena(n, "y", 0), s->w = odf_lena(n, "width", 0), s->h = odf_lena(n, "height", 0);
	if (!t)
		return;
	double a = 0, cx = s->x + s->w / 2, cy = s->y + s->h / 2;
	for (const char *p = t; *p;) {   /* (one after another, about the slide's corner) */
		p += strspn(p, " ,");
		const char *o = strchr(p, '(');
		if (!o)
			break;
		char *e;
		double u, v = 0;
		const char *q = o + 1;
		u = !strncmp(p, "translate", 9) ? odf_len(q, 0) : strtod(q, NULL);
		(void)strtod(q, &e), q = e + strcspn(e, " ,)"), q += strspn(q, " ,");
		if (*q != ')')
			v = !strncmp(p, "translate", 9) ? odf_len(q, 0) : strtod(q, NULL);
		if (!strncmp(p, "rotate", 6)) {
			double x = cx * cos(u) + cy * sin(u), y = -cx * sin(u) + cy * cos(u);
			cx = x, cy = y, a += u;
		} else if (!strncmp(p, "translate", 9))
			cx += u, cy += v;
		p = strchr(o, ')');
		if (!p)
			break;
		p++;
	}
	s->x = cx - s->w / 2, s->y = cy - s->h / 2, s->turn = isfinite(a) ? fmod(fmod(-a * 180 / M_PI, 360) + 360, 360) : 0;
	if (s->turn > 359.99)
		s->turn = 0;
}

/* ---------- outlines ---------- */

static const struct { const char *odf, *ours; } shapes_[] = {{"rectangle", "rect"}, {"round-rectangle", "roundRect"}, {"ellipse", "ellipse"}, {"isosceles-triangle", "triangle"}, {"right-triangle", "rtTriangle"}, {"diamond", "diamond"}, {"parallelogram", "parallelogram"}, {"trapezoid", "trapezoid"},
	{"pentagon", "pentagon"}, {"hexagon", "hexagon"}, {"octagon", "octagon"}, {"cross", "plus"}, {"ring", "donut"}, {"frame", "frame"}, {"can", "can"}, {"cube", "cube"}, {"star4", "star4"}, {"star5", "star5"}, {"star6", "star6"}, {"star8", "star8"}, {"star12", "star12"}, {"star24", "star24"},
	{"right-arrow", "rightArrow"}, {"left-arrow", "leftArrow"}, {"up-arrow", "upArrow"}, {"down-arrow", "downArrow"}, {"left-right-arrow", "leftRightArrow"}, {"up-down-arrow", "upDownArrow"}, {"chevron", "chevron"}, {"pentagon-right", "homePlate"}, {"notched-right-arrow", "notchedRightArrow"},
	{"heart", "heart"}, {"sun", "sun"}, {"moon", "moon"}, {"lightning", "lightningBolt"}, {"cloud", "cloud"}, {"smiley", "smileyFace"}, {"rectangular-callout", "wedgeRectCallout"}, {"round-rectangular-callout", "wedgeRoundRectCallout"}, {"round-callout", "wedgeEllipseCallout"},
	{"left-bracket", "leftBracket"}, {"right-bracket", "rightBracket"}, {"left-brace", "leftBrace"}, {"right-brace", "rightBrace"}, {"flowchart-process", "flowChartProcess"}, {"flowchart-decision", "flowChartDecision"}, {"flowchart-terminator", "flowChartTerminator"}, {"flowchart-data", "flowChartInputOutput"},
	{"flowchart-connector", "flowChartConnector"}, {"flowchart-alternate-process", "flowChartAlternateProcess"}, {"flowchart-preparation", "flowChartPreparation"}, {"flowchart-document", "flowChartDocument"}, {"flowchart-magnetic-disk", "flowChartMagneticDisk"}, {"flowchart-delay", "flowChartDelay"}};

/* an SVG path (svg:d) in a box, as parts of it */
static void svg_in(Shape *s, const char *d, const char *box)
{
	double b[4] = {0, 0, 1, 1}, x = 0, y = 0, sx0 = 0, sy0 = 0, hx = 0, hy = 0;
	if (!d || !box || sscanf(box, "%lf %lf %lf %lf", &b[0], &b[1], &b[2], &b[3]) != 4)
		return;
	b[2] = b[2] > 0 ? b[2] : 1, b[3] = b[3] > 0 ? b[3] : 1;
	char op = 'M', was = 0;
#define X(v) (((v) - b[0]) / b[2])
#define Y(v) (((v) - b[1]) / b[3])
	while (*d) {
		d += strspn(d, " ,\t\n\r");
		if (isalpha((unsigned char)*d))
			op = *d++;
		else if (!*d)
			break;
		int rel = islower((unsigned char)op), up = toupper((unsigned char)op), need = up == 'M' || up == 'L' || up == 'T' ? 2 : up == 'H' || up == 'V' ? 1 : up == 'C' ? 6 : up == 'S' || up == 'Q' ? 4 : up == 'A' ? 7 : 0;
		double q[8] = {0};
		for (int i = 0; i < need; i++) {
			char *e;
			d += strspn(d, " ,\t\n\r");
			q[i] = strtod(d, &e);
			if (e == d)
				return;
			d = e;
		}
		if (rel && need && up != 'A' && up != 'V' && up != 'H')
			for (int i = 0; i < need; i += 2)
				q[i] += x, q[i + 1] += y;
		if (up == 'Z') {
			path_point(s, 0, 0, P_CLOSE), x = sx0, y = sy0, op = 'M';   /* (it has no numbers: any there are aren't its) */
			continue;
		}
		if (up == 'M')
			path_point(s, X(q[0]), Y(q[1]), P_MOVE), x = sx0 = q[0], y = sy0 = q[1], op = rel ? 'l' : 'L';
		else if (up == 'L' || up == 'T')
			path_point(s, X(q[0]), Y(q[1]), P_LINE), x = q[0], y = q[1];
		else if (up == 'H')
			x = rel ? x + q[0] : q[0], path_point(s, X(x), Y(y), P_LINE);
		else if (up == 'V')
			y = rel ? y + q[0] : q[0], path_point(s, X(x), Y(y), P_LINE);
		else if (up == 'C' || up == 'S' || up == 'Q') {
			double c[6];
			if (up == 'C')
				memcpy(c, q, sizeof c);
			else if (up == 'S')
				c[0] = strchr("CS", was) && was ? 2 * x - hx : x, c[1] = strchr("CS", was) && was ? 2 * y - hy : y, c[2] = q[0], c[3] = q[1], c[4] = q[2], c[5] = q[3];
			else
				c[0] = x + 2.0 / 3 * (q[0] - x), c[1] = y + 2.0 / 3 * (q[1] - y), c[2] = q[2] + 2.0 / 3 * (q[0] - q[2]), c[3] = q[3] + 2.0 / 3 * (q[1] - q[3]), c[4] = q[2], c[5] = q[3];
			hx = c[2], hy = c[3];
			double k[6] = {X(c[0]), Y(c[1]), X(c[2]), Y(c[3]), X(c[4]), Y(c[5])};
			path_curve(s, X(x), Y(y), k), x = c[4], y = c[5];
		} else if (up == 'A') {
			x = rel ? x + q[5] : q[5], y = rel ? y + q[6] : q[6];
			path_point(s, X(x), Y(y), P_LINE);
		} else
			d++;
		was = (char)up;
	}
}

/* a custom shape's own path (draw:enhanced-path), its numbers worked out from its equations */
typedef struct { const Node *g; double mod[16], left, top, w, h; double eq[128]; const char *name[128]; int neq, deep; } Enh;
static double sum(Enh *e, const char **p);

static double value(Enh *e, const char **p)
{
	const char *t = *p += strspn(*p, " ,");
	double v = 0;
	char *z;
	int minus = 0;
	for (; *t == '-' || *t == ' '; t++)
		minus ^= *t == '-';
	if (minus || t != *p) {   /* (however many there are) */
		*p = t;
		v = *t ? value(e, p) : 0;
		return minus ? -v : v;
	}
	if (*t == '(') {
		*p = t + 1, v = sum(e, p), *p += strspn(*p, " ");
		*p += **p == ')';
		return v;
	}
	if (*t == '$') {
		int i = (int)strtol(t + 1, &z, 10);
		*p = z;
		return i >= 0 && i < 16 ? e->mod[i] : 0;
	}
	if (*t == '?') {
		size_t n = strcspn(++t, " ,+-*/()");
		*p = t + n;
		for (int i = 0; i < e->neq; i++)
			if (strlen(e->name[i]) == n && !strncmp(e->name[i], t, n))
				return e->eq[i];
		return 0;
	}
	if (isalpha((unsigned char)*t)) {
		size_t n = strspn(t, "abcdefghijklmnopqrstuvwxyz0123456789");
		*p = t + n;
		if (t[n] == '(') {
			double a[3] = {0};
			++*p;
			for (int i = 0; i < 3; i++) {
				a[i] = sum(e, p), *p += strspn(*p, " ");
				if (**p != ',')
					break;
				++*p;
			}
			*p += **p == ')';
			return !strncmp(t, "sqrt", n) ? sqrt(fmax(a[0], 0)) : !strncmp(t, "abs", n) ? fabs(a[0]) : !strncmp(t, "sin", n) ? sin(a[0]) : !strncmp(t, "cos", n) ? cos(a[0]) : !strncmp(t, "tan", n) ? tan(a[0]) : !strncmp(t, "atan2", n) ? atan2(a[0], a[1]) : !strncmp(t, "atan", n) ? atan(a[0]) : !strncmp(t, "min", n) ? fmin(a[0], a[1]) : !strncmp(t, "max", n) ? fmax(a[0], a[1]) : !strncmp(t, "if", n) ? a[0] > 0 ? a[1] : a[2] : 0;
		}
		return !strncmp(t, "left", n) ? e->left : !strncmp(t, "top", n) ? e->top : !strncmp(t, "right", n) ? e->left + e->w : !strncmp(t, "bottom", n) ? e->top + e->h : !strncmp(t, "width", n) || !strncmp(t, "logwidth", n) ? e->w : !strncmp(t, "height", n) || !strncmp(t, "logheight", n) ? e->h : !strncmp(t, "pi", n) ? M_PI : 0;
	}
	v = strtod(t, &z);
	*p = z == t ? t + (*t != 0) : z;
	return v;
}

static double product(Enh *e, const char **p)
{
	double v = value(e, p);
	for (;;) {
		*p += strspn(*p, " ");
		if (**p == '*')
			++*p, v *= value(e, p);
		else if (**p == '/') {
			++*p;
			double k = value(e, p);
			v = k ? v / k : 0;
		} else
			return v;
	}
}

static double sum(Enh *e, const char **p)
{
	if (++e->deep > 60) {
		e->deep--;
		*p += strlen(*p);
		return 0;
	}
	double v = product(e, p);
	for (;;) {
		*p += strspn(*p, " ");
		if (**p == '+')
			++*p, v += product(e, p);
		else if (**p == '-')
			++*p, v -= product(e, p);
		else {
			e->deep--;
			return v;
		}
	}
}

static void enhanced(const Node *g, Shape *s)
{
	static Enh e;
	const char *v = at(g, "viewBox"), *m = at(g, "modifiers"), *p = at(g, "enhanced-path");
	double b[4] = {0, 0, 21600, 21600}, x = 0, y = 0;
	memset(&e, 0, sizeof e);
	if (v)
		(void)sscanf(v, "%lf %lf %lf %lf", &b[0], &b[1], &b[2], &b[3]);
	if ((v = at(g, "sub-view-size")) && (b[2] <= 0 || b[3] <= 0))
		(void)sscanf(v, "%lf %lf", &b[2], &b[3]);
	e.g = g, e.left = b[0], e.top = b[1], e.w = b[2], e.h = b[3];
	if (e.w <= 0 || e.h <= 0)
		e.w = e.w > 0 ? e.w : s->w * 100, e.h = e.h > 0 ? e.h : s->h * 100;
	for (int i = 0; m && *m && i < 16; i++) {
		char *z;
		e.mod[i] = strtod(m, &z);
		if (z == m)
			break;
		m = z;
	}
	for (const Node *q = g ? g->kid : NULL; q && e.neq < 128; q = q->next)
		if (is(q, "equation") && at(q, "name") && at(q, "formula")) {
			const char *f = at(q, "formula");
			double r = sum(&e, &f);
			e.name[e.neq] = at(q, "name"), e.eq[e.neq++] = isfinite(r) ? r : 0;
		}
	char op = 'M';
	while (p && *p) {
		p += strspn(p, " ,\t\n");
		if (!*p)
			break;
		if (isupper((unsigned char)*p) && (!p[1] || strchr(" 0123456789-?$,", p[1])))
			op = *p++;
		else if (isalpha((unsigned char)*p) && !strchr("ltrbwhp", *p)) {
			p++;
			continue;
		}
		int need = strchr("ML", op) ? 2 : op == 'C' ? 6 : op == 'Q' ? 4 : strchr("TU", op) ? 6 : strchr("ABVW", op) ? 8 : strchr("XY", op) ? 2 : op == 'G' ? 4 : 0;
		if (op == 'Z')
			path_point(s, 0, 0, P_CLOSE);
		if (!need) {
			if (!strchr("ZNFS", op))
				p += strcspn(p, "MLCZNQTUABVWXYFSG");
			op = strchr("ZNFS", op) ? 'M' : op;
			if (isdigit((unsigned char)*p))
				p++;
			continue;
		}
		double q[8];
		p += strspn(p, " ,\t\n");
		if (!*p || isupper((unsigned char)*p))
			continue;
		for (int i = 0; i < need; i++) {
			p += strspn(p, " ,\t\n");
			q[i] = *p && !isupper((unsigned char)*p) ? value(&e, &p) : 0;
			q[i] = isfinite(q[i]) ? q[i] : 0;
		}
#define EX(a) (((a) - e.left) / e.w)
#define EY(a) (((a) - e.top) / e.h)
		if (op == 'M' || op == 'L')
			path_point(s, EX(q[0]), EY(q[1]), op == 'M' ? P_MOVE : P_LINE), x = q[0], y = q[1], op = 'L';
		else if (op == 'C' || op == 'Q') {
			double c[6] = {q[0], q[1], q[2], q[3], q[4], q[5]};
			if (op == 'Q')
				c[0] = x + 2.0 / 3 * (q[0] - x), c[1] = y + 2.0 / 3 * (q[1] - y), c[2] = q[2] + 2.0 / 3 * (q[0] - q[2]), c[3] = q[3] + 2.0 / 3 * (q[1] - q[3]), c[4] = q[2], c[5] = q[3];
			double k[6] = {EX(c[0]), EY(c[1]), EX(c[2]), EY(c[3]), EX(c[4]), EY(c[5])};
			path_curve(s, EX(x), EY(y), k), x = c[4], y = c[5];
		} else if (op == 'X' || op == 'Y') {   /* (a quarter of an ellipse, leaving across or down) */
			double k = 0.5523, c[6] = {op == 'X' ? x + (q[0] - x) * k : x, op == 'X' ? y : y + (q[1] - y) * k, op == 'X' ? q[0] : q[0] - (q[0] - x) * k, op == 'X' ? q[1] - (q[1] - y) * k : q[1], q[0], q[1]};
			double d[6] = {EX(c[0]), EY(c[1]), EX(c[2]), EY(c[3]), EX(c[4]), EY(c[5])};
			path_curve(s, EX(x), EY(y), d), x = q[0], y = q[1], op = op == 'X' ? 'Y' : 'X';
		} else {
			double cx, cy, rx, ry, a0, sw;
			if (op == 'G')
				rx = q[0], ry = q[1], a0 = q[2] * M_PI / 180, sw = q[3] * M_PI / 180, cx = x - rx * cos(a0), cy = y - ry * sin(a0);
			else if (op == 'T' || op == 'U')
				cx = q[0], cy = q[1], rx = q[2], ry = q[3], a0 = q[4] * M_PI / 180, sw = (q[5] - q[4]) * M_PI / 180;
			else {
				cx = (q[0] + q[2]) / 2, cy = (q[1] + q[3]) / 2, rx = fabs(q[2] - q[0]) / 2, ry = fabs(q[3] - q[1]) / 2;
				a0 = atan2((q[5] - cy) / fmax(ry, 1e-6), (q[4] - cx) / fmax(rx, 1e-6)), sw = atan2((q[7] - cy) / fmax(ry, 1e-6), (q[6] - cx) / fmax(rx, 1e-6)) - a0;
				int cw = op == 'W' || op == 'V';
				sw = cw ? sw <= 0 ? sw + 2 * M_PI : sw : sw >= 0 ? sw - 2 * M_PI : sw;
			}
			int n = 3 + (int)(fabs(sw) * 8);
			n = n > 120 ? 120 : n;
			for (int i = 0; i <= n; i++)
				x = cx + rx * cos(a0 + sw * i / n), y = cy + ry * sin(a0 + sw * i / n), path_point(s, EX(x), EY(y), !i && (op == 'U' || op == 'B' || op == 'V' || !s->npath) ? P_MOVE : P_LINE);
		}
	}
}

static int numbers(const char *m, double *q)   /* (up to 8 of them) */
{
	int n = 0;
	for (char *e; m && *m && n < 8; m = e) {
		q[n] = strtod(m, &e);
		if (e == m)
			break;
		q[n] = isfinite(q[n]) ? fmin(fmax(q[n], -1e8), 1e8) : 0, n++;
	}
	return n;
}

static void custom(const Node *g, Shape *s)
{
	const char *t = at(g, "type"), *m = at(g, "shape") ? at(g, "adjusted") : at(g, "modifiers"), *v;
	double q[8] = {0}, ss = fmax(fmin(s->w, s->h), 1);
	int n = 0, raw = 0;
	*s->geom = 0;
	if ((v = at(g, "mirror-horizontal")))
		s->flipx ^= !strcmp(v, "true");
	if ((v = at(g, "mirror-vertical")))
		s->flipy ^= !strcmp(v, "true");
	n = numbers(m, q);
	if (at(g, "shape"))   /* (written by us) */
		snprintf(s->geom, sizeof s->geom, "%.39s", at(g, "shape")), raw = 1;
	else if (t && !strncmp(t, "ooxml-", 6) && geom_known(t + 6))
		snprintf(s->geom, sizeof s->geom, "%.39s", t + 6), raw = 1;
	for (size_t i = 0; t && !raw && i < sizeof shapes_ / sizeof *shapes_; i++)
		if (!strcmp(shapes_[i].odf, t))
			snprintf(s->geom, sizeof s->geom, "%s", shapes_[i].ours);
	if (!*s->geom) {
		enhanced(g, s);
		if (!s->npath)
			snprintf(s->geom, sizeof s->geom, "rect");
		return;
	}
	int had[8] = {0}, k = geom_adj(s->geom, had);
	if (!k || !n)
		return;
	const char *o = s->geom;
	if (raw)
		for (int i = 0; i < n && i < k; i++)
			s->adj[i] = (int)q[i], s->nadj = (uint8_t)(i + 1);
	else if (strstr(o, "Callout") && n > 1)
		s->adj[0] = (int)((q[0] / 21600 - 0.5) * 1e5), s->adj[1] = (int)((q[1] / 21600 - 0.5) * 1e5), s->nadj = 2;
	else if ((!strcmp(o, "rightArrow") || !strcmp(o, "leftArrow") || !strcmp(o, "upArrow") || !strcmp(o, "downArrow") || !strcmp(o, "leftRightArrow") || !strcmp(o, "upDownArrow")) && n > 1) {
		int back = !strcmp(o, "rightArrow") || !strcmp(o, "downArrow"), up = strstr(o, "up") || !strcmp(o, "downArrow");
		s->adj[0] = (int)((1 - 2 * q[1] / 21600) * 1e5), s->adj[1] = (int)((back ? 21600 - q[0] : q[0]) / 21600 * (up ? s->h : s->w) / ss * 1e5), s->nadj = 2;
	} else if (!strcmp(o, "chevron") || !strcmp(o, "homePlate"))
		s->adj[0] = (int)((21600 - q[0]) / 21600 * s->w / ss * 1e5), s->nadj = 1;
	else if (!strcmp(o, "parallelogram") || !strcmp(o, "trapezoid") || !strcmp(o, "hexagon"))
		s->adj[0] = (int)(q[0] / 21600 * s->w / ss * 1e5), s->nadj = 1;
	else if (!strncmp(o, "star", 4))
		s->adj[0] = (int)((0.5 - q[0] / 21600) * 1e5), s->nadj = strcmp(o, "star5") ? 1 : 0;
	else if (!strcmp(o, "can"))
		s->adj[0] = (int)(q[0] / 21600 * s->h / ss * 1e5 * 2), s->nadj = 1;
	else if (!strcmp(o, "roundRect") || !strcmp(o, "triangle") || !strcmp(o, "octagon") || !strcmp(o, "plus") || !strcmp(o, "donut") || !strcmp(o, "frame") || !strcmp(o, "cube"))
		s->adj[0] = (int)(q[0] / 21600 * 1e5), s->nadj = 1;
}

/* which outline a shape has, by what it's called; a line, where it is too */
void odf_shape(const Node *n, Shape *s)
{
	if (is(n, "line") || is(n, "connector")) {
		double x0 = odf_lena(n, "x1", 0), y0 = odf_lena(n, "y1", 0), x1 = odf_lena(n, "x2", 0), y1 = odf_lena(n, "y2", 0);
		const char *t = at(n, "type");
		s->x = fmin(x0, x1), s->y = fmin(y0, y1), s->w = fabs(x1 - x0), s->h = fabs(y1 - y0), s->flipx = x1 < x0, s->flipy = y1 < y0;
		snprintf(s->geom, sizeof s->geom, "line");
		if (is(n, "connector") && !same(t, "line") && s->w > 1 && s->h > 1) {
			double q[8];
			snprintf(s->geom, sizeof s->geom, same(t, "curve") ? "curvedConnector3" : "bentConnector3");
			if (numbers(at(n, "adjusted"), q))
				s->adj[0] = (int)q[0], s->nadj = 1;
		}
	} else if (is(n, "ellipse") || is(n, "circle"))
		snprintf(s->geom, sizeof s->geom, "ellipse");
	else if (is(n, "rect")) {
		double r = odf_lena(n, "corner-radius", 0);
		if (r > 0)
			snprintf(s->geom, sizeof s->geom, "roundRect"), s->adj[0] = (int)(fmin(r / fmax(fmin(s->w, s->h), 1), 0.5) * 1e5), s->nadj = 1;
	} else if (is(n, "custom-shape"))
		custom(kid(n, "enhanced-geometry"), s);
	else if (is(n, "path"))
		*s->geom = 0, svg_in(s, at(n, "d"), at(n, "viewBox"));
	else if (is(n, "polygon") || is(n, "polyline")) {
		const char *p = at(n, "points"), *vb = at(n, "viewBox");
		double q[4] = {0, 0, 1, 1}, x, y;
		*s->geom = 0;
		if (vb)
			(void)sscanf(vb, "%lf %lf %lf %lf", &q[0], &q[1], &q[2], &q[3]);
		for (int i = 0, k; p && sscanf(p, " %lf , %lf%n", &x, &y, &k) == 2; i++, p += k)
			path_point(s, (x - q[0]) / (q[2] > 0 ? q[2] : 1), (y - q[1]) / (q[3] > 0 ? q[3] : 1), i ? P_LINE : P_MOVE);
		if (is(n, "polygon"))
			path_point(s, 0, 0, P_CLOSE);
		else
			snprintf(s->geom, sizeof s->geom, "line");   /* (open: nothing inside it) */
	}
	if (!*s->geom && !s->npath)
		snprintf(s->geom, sizeof s->geom, "rect");
}

/* ---------- written ---------- */

void buf_put(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
void buf_putf(Buf *b, const char *fmt, ...)
{
	char t[2048];
	va_list a;
	va_start(a, fmt);
	int n = vsnprintf(t, sizeof t, fmt, a);
	va_end(a);
	buf_add(b, t, n < 0 ? 0 : (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}

void buf_esc(Buf *b, const char *s, size_t n)
{
	size_t from = 0;
	for (size_t i = 0; i <= n; i++) {
		const char *r = i == n ? "" : s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" : s[i] == '"' ? "&quot;" : (unsigned char)s[i] < 32 && s[i] != '\t' && s[i] != '\n' ? "" : NULL;
		if (!r)
			continue;
		buf_add(b, s + from, i - from), buf_put(b, r), from = i + 1;
	}
}

#define CM(v) ((v) / 72 * 2.54)

void odf_fill_out(Buf *b, Buf *drawn, int *shades, const Paint *f, const Doc *d, const char *pics)
{
	switch (f->kind) {
	case PAINT_NONE: buf_put(b, " draw:fill=\"none\""); break;
	case PAINT_SOLID: buf_putf(b, " draw:fill=\"solid\" draw:fill-color=\"#%06x\"", f->c & 0xffffff); break;
	case PAINT_PIC:
		buf_putf(b, " draw:fill=\"bitmap\" draw:fill-image-name=\"Picture%d\" style:repeat=\"stretch\"", f->pic);
		buf_putf(drawn, "<draw:fill-image draw:name=\"Picture%d\" xlink:href=\"%s%d.%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", f->pic, pics, f->pic, d->pic[f->pic - 1].kind);
		break;
	default: {
		int n = ++*shades, round = f->kind == PAINT_ROUND, z = f->nstop - 1;
		buf_putf(b, " draw:fill=\"gradient\" draw:fill-gradient-name=\"Shade%d\"", n);
		buf_putf(drawn, "<draw:gradient draw:name=\"Shade%d\" draw:style=\"%s\" draw:start-color=\"#%06x\" draw:end-color=\"#%06x\" draw:start-intensity=\"100%%\" draw:end-intensity=\"100%%\" draw:angle=\"%ddeg\" draw:border=\"0%%\"%s>", n, round ? "rectangular" : "linear",
		     f->stop[round ? z : 0].c, f->stop[round ? 0 : z].c, round ? 0 : ((90 - f->angle) % 360 + 360) % 360, round ? " draw:cx=\"50%\" draw:cy=\"50%\"" : "");
		for (int i = 0; i < f->nstop; i++) {
			int k = round ? z - i : i;
			buf_putf(drawn, "<loext:gradient-stop svg:offset=\"%.2f\" loext:color-type=\"rgb\" loext:color-value=\"#%06x\"/>", (round ? 100 - f->stop[k].at : f->stop[k].at) / 100.0, f->stop[k].c);
		}
		buf_put(drawn, "</draw:gradient>");
	}
	}
	if (f->clear && f->kind)
		buf_putf(b, " draw:opacity=\"%d%%\"", 100 - f->clear);
}

void odf_place_out(Buf *b, const Shape *s)
{
	buf_putf(b, " svg:width=\"%.4fcm\" svg:height=\"%.4fcm\"", CM(s->w), CM(s->h));
	if (fabs(s->turn) < 0.001) {
		buf_putf(b, " svg:x=\"%.4fcm\" svg:y=\"%.4fcm\"", CM(s->x), CM(s->y));
		return;
	}
	double a = -s->turn * M_PI / 180, cx = s->w / 2, cy = s->h / 2, rx = cx * cos(a) + cy * sin(a), ry = -cx * sin(a) + cy * cos(a);
	buf_putf(b, " draw:transform=\"rotate (%.9f) translate (%.4fcm %.4fcm)\"", a, CM(s->x + cx - rx), CM(s->y + cy - ry));
}

static const char *const tips[] = {"", "Arrow", "Line_20_Arrow", "Circle", "Diamond"};

void odf_line_out(Buf *b, const Shape *s)
{
	if (s->line == AUTO_COLOR)
		buf_put(b, " draw:stroke=\"none\"");
	else
		buf_putf(b, " draw:stroke=\"%s\"%s svg:stroke-color=\"#%06x\" svg:stroke-width=\"%.4fcm\"", s->dash ? "dash" : "solid", s->dash == 2 ? " draw:stroke-dash=\"Dots\"" : s->dash ? " draw:stroke-dash=\"Dashes\"" : "", s->line & 0xffffff, CM(s->line_w));
	double tw = fmax(s->line_w * 3, 5);
	if (s->kind == SH_LINE) {
		if (s->tip0)
			buf_putf(b, " draw:marker-start=\"%s\" draw:marker-start-width=\"%.4fcm\"", tips[s->tip0 > 4 ? 1 : s->tip0], CM(tw));
		if (s->tip1)
			buf_putf(b, " draw:marker-end=\"%s\" draw:marker-end-width=\"%.4fcm\"", tips[s->tip1 > 4 ? 1 : s->tip1], CM(tw));
	}
	if (s->shadow)
		buf_put(b, " draw:shadow=\"visible\" draw:shadow-offset-x=\"0.106cm\" draw:shadow-offset-y=\"0.106cm\" draw:shadow-color=\"#000000\" draw:shadow-opacity=\"35%\"");
}

void odf_box_out(Buf *b, const Shape *s)   /* (how its text is in it) */
{
	static const char *const va[] = {"top", "middle", "bottom"};
	buf_putf(b, " fo:padding-left=\"%.4fcm\" fo:padding-top=\"%.4fcm\" fo:padding-right=\"%.4fcm\" fo:padding-bottom=\"%.4fcm\" draw:textarea-vertical-align=\"%s\"", CM(s->in[0]), CM(s->in[1]), CM(s->in[2]), CM(s->in[3]), va[s->valign > 2 ? 0 : s->valign]);
	buf_putf(b, " draw:auto-grow-height=\"%s\" draw:fit-to-size=\"%s\" fo:wrap-option=\"%s\"", s->fit == FIT_GROW ? "true" : "false", s->fit == FIT_SHRINK ? "shrink-to-fit" : "false", s->wrap ? "wrap" : "no-wrap");
	if (!s->wrap)
		buf_putf(b, " draw:auto-grow-width=\"%s\"", s->fit == FIT_GROW ? "true" : "false");
}

/* the arrowheads and dashes those lines name */
const char odf_tips[] =
	"<draw:marker draw:name=\"Arrow\" svg:viewBox=\"0 0 20 30\" svg:d=\"M10 0l-10 30h20z\"/><draw:marker draw:name=\"Line_20_Arrow\" draw:display-name=\"Line Arrow\" svg:viewBox=\"0 0 1122 2243\" svg:d=\"M0 2108v17 17l12 42 30 34 38 21 43 4 29-8 30-21 25-26 13-34 343-1532 339 1520 13 42 29 34 39 21 42 4 42-12 34-30 21-42v-39-12l-4 4-440-1998-9-42-25-39-38-25-43-8-42 8-38 25-26 39-8 42z\"/>"
	"<draw:marker draw:name=\"Circle\" svg:viewBox=\"0 0 1131 1131\" svg:d=\"M462 1118l-102-29-102-51-93-72-72-93-51-102-29-102-13-105 13-102 29-106 51-102 72-89 93-72 102-50 102-34 106-9 101 9 106 34 98 50 93 72 72 89 51 102 29 106 13 102-13 105-29 102-51 102-72 93-93 72-98 51-106 29-101 13z\"/><draw:marker draw:name=\"Diamond\" svg:viewBox=\"0 0 10 10\" svg:d=\"M5 0l5 5-5 5-5-5z\"/>"
	"<draw:stroke-dash draw:name=\"Dashes\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:distance=\"200%\"/><draw:stroke-dash draw:name=\"Dots\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"100%\" draw:distance=\"100%\"/>";

void odf_adjusted_out(Buf *b, const Shape *s)   /* (where its yellow handles are) */
{
	buf_put(b, " deskpad:adjusted=\"");
	for (int i = 0; i < s->nadj; i++)
		buf_putf(b, "%s%d", i ? " " : "", s->adj[i]);
	buf_put(b, "\"");
}

void odf_outline_out(Buf *b, const Shape *s)   /* (its geometry: the path itself, for any program) */
{
	Path g = {0};
	Shape k = *s;
	double r[4];
	k.flipx = k.flipy = 0;
	geom_path(&k, &g), geom_text(&k, r);
	buf_putf(b, "<draw:enhanced-geometry svg:viewBox=\"0 0 %ld %ld\" draw:type=\"", lround(s->w * 100), lround(s->h * 100));
	/* (a name of our own beside it for what it is: under PowerPoint's, LibreOffice puts the text elsewhere) */
	buf_put(b, s->npath ? "non-primitive\"" : !strcmp(s->geom, "rect") ? "rectangle\"" : !strcmp(s->geom, "ellipse") ? "ellipse\"" : "non-primitive\"");
	if (!s->npath)
		buf_put(b, " deskpad:shape=\""), buf_esc(b, s->geom, strlen(s->geom)), buf_put(b, "\"");
	if (s->nadj)
		odf_adjusted_out(b, s);
	if (s->flipx)
		buf_put(b, " draw:mirror-horizontal=\"true\"");
	if (s->flipy)
		buf_put(b, " draw:mirror-vertical=\"true\"");
	buf_putf(b, " draw:text-areas=\"%ld %ld %ld %ld\" draw:enhanced-path=\"", lround(r[0] * 100), lround(r[1] * 100), lround((r[0] + r[2]) * 100), lround((r[1] + r[3]) * 100));
	for (int i = 0; i < g.nsub; i++) {
		int from = g.sub[i].from, to = i + 1 < g.nsub ? g.sub[i + 1].from : g.n;
		for (int j = from; j < to; j++)
			buf_putf(b, "%s%ld %ld ", j == from ? "M " : j == from + 1 ? "L " : "", lround(g.xy[2 * j] * 100), lround(g.xy[2 * j + 1] * 100));
		if (g.sub[i].closed)
			buf_put(b, "Z ");
		if (i + 1 == g.nsub || g.sub[i + 1].closed != 2)   /* (a hole goes with the one before it) */
			buf_put(b, g.sub[i].closed ? "N " : "F N ");
	}
	buf_put(b, "\"/>");
	free(g.xy);
}

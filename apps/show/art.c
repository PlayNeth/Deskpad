/* Shapes as Office has them in its files, DrawingML (art.h): their colours, fills, lines and outlines, read and written. */
#include "../works/plotfile.h"
#include "art.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EMU 12700.0
#define E(v) lround((v) * EMU)

/* ---------- colours ---------- */

static uint32_t mix(uint32_t c, uint32_t with, double k)   /* (k of c) */
{
	uint32_t o = 0;
	for (int i = 0; i < 24; i += 8)
		o |= (uint32_t)lround((c >> i & 255) * k + (with >> i & 255) * (1 - k)) << i;
	return o;
}

/* lighter or darker, as light adds up rather than as it's numbered: what PowerPoint's tint and shade are */
uint32_t color_light(uint32_t c, double k, int up)
{
	uint32_t o = 0;
	for (int i = 0; i < 24; i += 8) {
		double v = (c >> i & 255) / 255.0;
		v = v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
		v = v * k + (up ? 1 - k : 0);
		v = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055;
		o |= (uint32_t)lround(fmin(fmax(v, 0), 1) * 255) << i;
	}
	return o;
}

/* a colour element (srgbClr, schemeClr...) with what's done to it; clear: how see-through, per cent */
static int color_in(const Art *in, const Node *n, uint32_t ph, uint32_t *c, int *clear)
{
	static const struct { const char *n; uint32_t c; } preset[] = {{"black", 0}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"gray", 0x808080}, {"orange", 0xffa500}, {"purple", 0x800080}, {"cyan", 0x00ffff}, {"magenta", 0xff00ff}, {"navy", 0x000080}};
	const char *v = at(n, "val");
	if (!n || !n->name)
		return 0;
	if (is(n, "srgbClr") && v)
		*c = (uint32_t)strtoul(v, NULL, 16) & 0xffffff;
	else if (is(n, "schemeClr") && v)
		*c = in->named(in->arg, v, ph);
	else if (is(n, "sysClr"))
		*c = at(n, "lastClr") ? (uint32_t)strtoul(at(n, "lastClr"), NULL, 16) & 0xffffff : v && strstr(v, "indow") && !strstr(v, "Text") ? 0xffffff : 0;
	else if (is(n, "prstClr") && v) {
		*c = 0x808080;
		for (size_t i = 0; i < sizeof preset / sizeof *preset; i++)
			if (!strcmp(preset[i].n, v))
				*c = preset[i].c;
	} else if (is(n, "scrgbClr"))
		*c = (uint32_t)(at_num(n, "r", 0) / 100000 * 255) << 16 | (uint32_t)(at_num(n, "g", 0) / 100000 * 255) << 8 | (uint32_t)(at_num(n, "b", 0) / 100000 * 255);
	else
		return 0;
	for (const Node *m = n->kid; m; m = m->next) {
		double k = at_num(m, "val", 0) / 100000;
		if (is(m, "lumMod"))
			*c = color_lum(*c, 1, k, is(m->next, "lumOff") ? at_num(m->next, "val", 0) / 100000 : 0);
		else if (is(m, "satMod"))
			*c = color_lum(*c, k, 1, 0);
		else if (is(m, "tint"))
			*c = color_light(*c, k, 1);
		else if (is(m, "shade"))
			*c = color_light(*c, k, 0);
		else if (is(m, "alpha") && clear)
			*clear = (int)lround((1 - k) * 100);
	}
	return 1;
}

int art_color_of(const Art *in, const Node *holder, uint32_t ph, uint32_t *c, int *clear)   /* (the colour in it) */
{
	for (const Node *k = holder ? holder->kid : NULL; k; k = k->next)
		if (color_in(in, k, ph, c, clear))
			return 1;
	return 0;
}

/* ---------- fills and lines ---------- */

int art_fill(const Art *in, const Node *holder, uint32_t ph, Paint *f, const Paint *group)   /* (1: it says) */
{
	for (const Node *n = holder ? holder->kid : NULL; n; n = n->next) {
		int clear = 0;
		uint32_t c = 0;
		if (is(n, "noFill")) {
			*f = (Paint){0};
			return 1;
		}
		if (is(n, "solidFill")) {
			*f = (Paint){0};
			if (art_color_of(in, n, ph, &c, &clear))
				*f = paint_solid(c), f->clear = (uint8_t)(clear < 0 ? 0 : clear > 100 ? 100 : clear);
			return 1;
		}
		if (is(n, "gradFill")) {
			Paint p = {.kind = PAINT_SHADE};
			double sum = 0;
			for (const Node *g = kid(n, "gsLst") ? kid(n, "gsLst")->kid : NULL; g; g = g->next)
				if (is(g, "gs") && p.nstop < STOPS && art_color_of(in, g, ph, &c, &clear))
					p.stop[p.nstop].c = c, p.stop[p.nstop++].at = (int)fmin(fmax(at_num(g, "pos", 0) / 1000, 0), 100), sum += clear, clear = 0;
			for (int i = 1; i < p.nstop; i++)   /* (in order) */
				for (int k = i; k > 0 && p.stop[k].at < p.stop[k - 1].at; k--) {
					int a = p.stop[k].at;
					uint32_t t = p.stop[k].c;
					p.stop[k] = p.stop[k - 1], p.stop[k - 1].at = a, p.stop[k - 1].c = t;
				}
			p.kind = kid(n, "path") ? PAINT_ROUND : PAINT_SHADE;
			p.angle = (int16_t)(at_num(kid(n, "lin"), "ang", 5400000) / 60000);
			p.c = p.nstop ? p.stop[0].c : 0, p.clear = (uint8_t)(p.nstop ? sum / p.nstop : 0);
			if (p.kind == PAINT_ROUND)   /* (PowerPoint's go from the middle out, and so do ours) */
				p.angle = 0;
			*f = p.nstop > 1 ? p : paint_solid(p.c);
			return 1;
		}
		if (is(n, "blipFill")) {
			int pic = in->picture(in->arg, at(kid(n, "blip"), "r:embed"));
			*f = pic ? (Paint){.kind = PAINT_PIC, .pic = pic} : paint_solid(0xd9d9d9);
			return 1;
		}
		if (is(n, "pattFill")) {
			uint32_t b = 0xffffff;
			c = 0;
			art_color_of(in, kid(n, "fgClr"), ph, &c, NULL), art_color_of(in, kid(n, "bgClr"), ph, &b, NULL);
			*f = paint_solid(mix(c, b, 0.4));
			return 1;
		}
		if (is(n, "grpFill")) {
			*f = group ? *group : (Paint){0};
			return 1;
		}
	}
	return 0;
}

void art_line(const Art *in, const Node *ln, uint32_t ph, Shape *s)
{
	static const struct { const char *n; int k; } tips[] = {{"triangle", TIP_ARROW}, {"stealth", TIP_ARROW}, {"arrow", TIP_OPEN}, {"oval", TIP_ROUND}, {"diamond", TIP_DIAMOND}};
	uint32_t c;
	if (!ln)
		return;
	if (at(ln, "w"))
		s->line_w = (float)(at_num(ln, "w", 9525) / EMU);
	if (kid(ln, "noFill"))
		s->line = AUTO_COLOR;
	else if (kid(ln, "solidFill")) {
		if (art_color_of(in, kid(ln, "solidFill"), ph, &c, NULL))
			s->line = c;
	} else if (kid_at(ln, "gradFill/gsLst/gs") && art_color_of(in, kid_at(ln, "gradFill/gsLst/gs"), ph, &c, NULL))
		s->line = c;
	const char *d = at(kid(ln, "prstDash"), "val");
	if (d)
		s->dash = !strcmp(d, "solid") ? 0 : strstr(d, "Dot") && !strstr(d, "ash") ? 2 : !strcmp(d, "dot") ? 2 : 1;
	for (int e = 0; e < 2; e++) {
		const char *t = at(kid(ln, e ? "tailEnd" : "headEnd"), "type");
		for (size_t i = 0; t && i < sizeof tips / sizeof *tips; i++)
			if (!strcmp(tips[i].n, t))
				*(e ? &s->tip1 : &s->tip0) = (uint8_t)tips[i].k;
	}
}

/* ---------- outlines ---------- */

typedef struct { char n[24]; double v; } Guide;
typedef struct { Guide g[200]; int n; double w, h; } Guides;

static double guide(const Guides *g, const char *t)
{
	if (!t || !*t)
		return 0;
	if (isdigit((unsigned char)*t) || *t == '-')
		return strtod(t, NULL);
	for (int i = g->n - 1; i >= 0; i--)
		if (!strcmp(g->g[i].n, t))
			return g->g[i].v;
	double w = g->w, h = g->h, ss = fmin(w, h), ls = fmax(w, h);
	const struct { const char *n; double v; } k[] = {{"w", w}, {"h", h}, {"r", w}, {"b", h}, {"hc", w / 2}, {"vc", h / 2}, {"ss", ss}, {"ls", ls}, {"cd2", 10800000}, {"cd4", 5400000}, {"cd8", 2700000}, {"3cd4", 16200000}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (!strcmp(k[i].n, t))
			return k[i].v;
	if (!strncmp(t, "wd", 2) || !strncmp(t, "hd", 2) || !strncmp(t, "ssd", 3)) {
		double by = strtod(t + (*t == 's' ? 3 : 2), NULL);
		return by ? (*t == 'w' ? w : *t == 'h' ? h : ss) / by : 0;
	}
	return 0;
}

static void guides_in(Guides *g, const Node *l)
{
	for (const Node *n = l ? l->kid : NULL; n && g->n < 200; n = n->next) {
		const char *f = at(n, "fmla"), *name = at(n, "name");
		char op[8] = "", a[3][32] = {"", "", ""};
		if (!f || !name || sscanf(f, "%7s %31s %31s %31s", op, a[0], a[1], a[2]) < 2)
			continue;
		double x = guide(g, a[0]), y = guide(g, a[1]), z = guide(g, a[2]), v = x, t = M_PI / 180 / 60000;
		if (!strcmp(op, "*/")) v = z ? x * y / z : 0;
		else if (!strcmp(op, "+-")) v = x + y - z;
		else if (!strcmp(op, "+/")) v = z ? (x + y) / z : 0;
		else if (!strcmp(op, "?:")) v = x > 0 ? y : z;
		else if (!strcmp(op, "abs")) v = fabs(x);
		else if (!strcmp(op, "sqrt")) v = sqrt(fmax(x, 0));
		else if (!strcmp(op, "max")) v = fmax(x, y);
		else if (!strcmp(op, "min")) v = fmin(x, y);
		else if (!strcmp(op, "pin")) v = y < x ? x : y > z ? z : y;
		else if (!strcmp(op, "sin")) v = x * sin(y * t);
		else if (!strcmp(op, "cos")) v = x * cos(y * t);
		else if (!strcmp(op, "tan")) v = x * tan(y * t);
		else if (!strcmp(op, "at2")) v = atan2(y, x) / t;
		else if (!strcmp(op, "mod")) v = sqrt(x * x + y * y + z * z);
		else if (!strcmp(op, "cat2")) v = x * cos(atan2(z, y));
		else if (!strcmp(op, "sat2")) v = x * sin(atan2(z, y));
		snprintf(g->g[g->n].n, sizeof g->g->n, "%.23s", name), g->g[g->n++].v = v;
	}
}

void art_outline(const Node *pr, Shape *s)
{
	const Node *pg = kid(pr, "prstGeom"), *cg = kid(pr, "custGeom");
	if (pg && at(pg, "prst")) {
		const char *p = at(pg, "prst");
		int had[8] = {0}, n = geom_adj(p, had);
		snprintf(s->geom, sizeof s->geom, "%.39s", p);
		for (const Node *g = kid(pg, "avLst") ? kid(pg, "avLst")->kid : NULL; g; g = g->next) {
			const char *f = at(g, "fmla"), *nm = at(g, "name");
			int i = nm && !strncmp(nm, "adj", 3) ? atoi(nm + 3) : 0;
			i = i ? i - 1 : 0;
			if (f && !strncmp(f, "val ", 4) && i >= 0 && i < 8) {
				for (int k = s->nadj; k <= i; k++)
					s->adj[k] = k < n ? had[k] : 0;
				s->adj[i] = atoi(f + 4), s->nadj = (uint8_t)(i + 1 > s->nadj ? i + 1 : s->nadj);
			}
		}
		return;
	}
	if (!cg)
		return;
	*s->geom = 0;
	for (const Node *p = kid(cg, "pathLst") ? kid(cg, "pathLst")->kid : NULL; p; p = p->next) {
		if (!is(p, "path"))
			continue;
		static Guides g;
		g.n = 0, g.w = s->w * EMU, g.h = s->h * EMU;
		guides_in(&g, kid(cg, "avLst")), guides_in(&g, kid(cg, "gdLst"));
		double w = at_num(p, "w", 0), h = at_num(p, "h", 0), x = 0, y = 0;
		w = w > 0 ? w : g.w > 0 ? g.w : 1, h = h > 0 ? h : g.h > 0 ? g.h : 1;
		for (const Node *c = p->kid; c; c = c->next) {
			double q[8];
			int n = 0;
			for (const Node *t = c->kid; t && n < 6; t = t->next)
				if (is(t, "pt"))
					q[n++] = guide(&g, at(t, "x")), q[n++] = guide(&g, at(t, "y"));
			if (is(c, "close"))
				path_point(s, 0, 0, P_CLOSE);
			else if (is(c, "moveTo") && n == 2)
				path_point(s, (x = q[0]) / w, (y = q[1]) / h, P_MOVE);
			else if (is(c, "lnTo") && n == 2)
				path_point(s, (x = q[0]) / w, (y = q[1]) / h, P_LINE);
			else if ((is(c, "cubicBezTo") && n == 6) || (is(c, "quadBezTo") && n == 4)) {
				if (n == 4)   /* (the same curve, with two handles) */
					q[6] = q[2], q[7] = q[3], q[4] = q[6], q[5] = q[7], q[2] = q[6] + 2.0 / 3 * (q[0] - q[6]), q[3] = q[7] + 2.0 / 3 * (q[1] - q[7]), q[0] = x + 2.0 / 3 * (q[0] - x), q[1] = y + 2.0 / 3 * (q[1] - y);
				path_curve(s, x / w, y / h, (const double[]){q[0] / w, q[1] / h, q[2] / w, q[3] / h, q[4] / w, q[5] / h});
				x = q[4], y = q[5];
			} else if (is(c, "arcTo")) {
				double rx = guide(&g, at(c, "wR")), ry = guide(&g, at(c, "hR")), st = guide(&g, at(c, "stAng")) / 60000 * M_PI / 180, sw = guide(&g, at(c, "swAng")) / 60000 * M_PI / 180;
				double cx = x - rx * cos(st), cy = y - ry * sin(st);
				int k = 4 + (int)(fabs(sw) * 8);
				k = k > 200 ? 200 : k;
				for (int i = 1; i <= k; i++)
					path_point(s, (x = cx + rx * cos(st + sw * i / k)) / w, (y = cy + ry * sin(st + sw * i / k)) / h, P_LINE);
			}
		}
	}
	if (!s->npath)
		snprintf(s->geom, sizeof s->geom, "rect");
}

/* ---------- where they are, and how their text is in them ---------- */

void art_box(const Node *b, Shape *s)   /* (bodyPr) */
{
	static const char *const ins[] = {"lIns", "tIns", "rIns", "bIns"};
	const char *v;
	if (!b)
		return;
	for (int i = 0; i < 4; i++)
		if ((v = at(b, ins[i])))
			s->in[i] = (float)(strtod(v, NULL) / EMU);
	if ((v = at(b, "anchor")))
		s->valign = !strcmp(v, "ctr") ? 1 : !strcmp(v, "b") ? 2 : 0;
	if ((v = at(b, "wrap")))
		s->wrap = strcmp(v, "none") != 0;
	if (kid(b, "normAutofit"))
		s->fit = FIT_SHRINK;
	else if (kid(b, "spAutoFit"))
		s->fit = FIT_GROW;
	else if (kid(b, "noAutofit"))
		s->fit = FIT_NONE;
}

void art_place(const Node *x, Shape *s)   /* (an xfrm) */
{
	const Node *o = kid(x, "off"), *e = kid(x, "ext");
	const char *v;
	if (!o || !e)
		return;
	s->x = at_num(o, "x", 0) / EMU, s->y = at_num(o, "y", 0) / EMU, s->w = at_num(e, "cx", 0) / EMU, s->h = at_num(e, "cy", 0) / EMU;
	s->turn = at_num(x, "rot", 0) / 60000;
	s->flipx = (v = at(x, "flipH")) && *v == '1', s->flipy = (v = at(x, "flipV")) && *v == '1';
}

void art_group_on(const Group *g, Shape *s)   /* (where it is, out of the groups it's in) */
{
	for (; g; g = g->up) {
		double cx = (s->x + s->w / 2 - g->cx) * g->sx + g->ox, cy = (s->y + s->h / 2 - g->cy) * g->sy + g->oy, mx = g->ox + g->w / 2, my = g->oy + g->h / 2;
		int side = fabs(fmod(fabs(s->turn), 180) - 90) < 45;   /* (lying on its side: its width goes down) */
		s->w *= side ? g->sy : g->sx, s->h *= side ? g->sx : g->sy;
		if (g->flipx)
			cx = 2 * mx - cx, s->flipx ^= 1, s->turn = -s->turn;
		if (g->flipy)
			cy = 2 * my - cy, s->flipy ^= 1, s->turn = -s->turn;
		if (g->turn) {
			double a = g->turn * M_PI / 180, dx = cx - mx, dy = cy - my;
			cx = mx + dx * cos(a) - dy * sin(a), cy = my + dx * sin(a) + dy * cos(a), s->turn += g->turn;
		}
		s->x = cx - s->w / 2, s->y = cy - s->h / 2;
	}
	s->turn = fmod(fmod(s->turn, 360) + 360, 360);
}

Group art_group(const Art *in, const Node *pr, const Group *up)
{
	const Node *x = kid(pr, "xfrm");
	Shape at0 = {0};
	Group k = {.up = up};
	art_place(x, &at0);
	double cw = at_num(kid(x, "chExt"), "cx", 0) / EMU, ch = at_num(kid(x, "chExt"), "cy", 0) / EMU;
	k.ox = at0.x, k.oy = at0.y, k.w = at0.w, k.h = at0.h, k.turn = at0.turn, k.flipx = at0.flipx, k.flipy = at0.flipy;
	k.cx = at_num(kid(x, "chOff"), "x", 0) / EMU, k.cy = at_num(kid(x, "chOff"), "y", 0) / EMU;
	k.sx = cw > 0 ? at0.w / cw : 1, k.sy = ch > 0 ? at0.h / ch : 1;
	if (!art_fill(in, pr, 0, &k.fill, up ? &up->fill : NULL) && up)
		k.fill = up->fill;
	return k;
}

/* ---------- written ---------- */

void art_color_out(ZipOut *z, uint32_t c, int clear)
{
	c = c == AUTO_COLOR ? 0 : c;
	if (clear)
		zip_printf(z, "<a:srgbClr val=\"%06X\"><a:alpha val=\"%d\"/></a:srgbClr>", c, (100 - clear) * 1000);
	else
		zip_printf(z, "<a:srgbClr val=\"%06X\"/>", c);
}

void art_fill_out(ZipOut *z, const Paint *f, const char *pic)
{
	switch (f->kind) {
	case PAINT_NONE: zip_put(z, "<a:noFill/>"); break;
	case PAINT_SOLID: zip_put(z, "<a:solidFill>"), art_color_out(z, f->c, f->clear), zip_put(z, "</a:solidFill>"); break;
	case PAINT_PIC: zip_printf(z, "<a:blipFill><a:blip r:embed=\"%s\"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>", pic); break;
	default:
		zip_put(z, "<a:gradFill rotWithShape=\"1\"><a:gsLst>");
		for (int i = 0; i < f->nstop; i++)
			zip_printf(z, "<a:gs pos=\"%d\">", f->stop[i].at * 1000), art_color_out(z, f->stop[i].c, f->clear), zip_put(z, "</a:gs>");
		zip_put(z, "</a:gsLst>");
		if (f->kind == PAINT_SHADE)
			zip_printf(z, "<a:lin ang=\"%d\" scaled=\"0\"/>", ((f->angle % 360 + 360) % 360) * 60000);
		else
			zip_put(z, "<a:path path=\"rect\"><a:fillToRect l=\"50000\" t=\"50000\" r=\"50000\" b=\"50000\"/></a:path>");
		zip_put(z, "</a:gradFill>");
	}
}

void art_outline_out(ZipOut *z, const Shape *s)
{
	if (s->npath) {
		zip_put(z, "<a:custGeom><a:avLst/><a:gdLst/><a:ahLst/><a:cxnLst/><a:rect l=\"0\" t=\"0\" r=\"r\" b=\"b\"/><a:pathLst><a:path w=\"1000000\" h=\"1000000\">");
		for (int i = 0; i < s->npath; i++) {
			const PathPoint *p = &s->path[i];
			if (p->op == P_CLOSE)
				zip_put(z, "<a:close/>");
			else
				zip_printf(z, "<a:%s><a:pt x=\"%ld\" y=\"%ld\"/></a:%s>", p->op == P_MOVE ? "moveTo" : "lnTo", lround(p->x * 1e6), lround(p->y * 1e6), p->op == P_MOVE ? "moveTo" : "lnTo");
		}
		zip_put(z, "</a:path></a:pathLst></a:custGeom>");
		return;
	}
	int had[8], n = geom_adj(s->geom, had);
	zip_put(z, "<a:prstGeom prst=\""), zip_text(z, *s->geom ? s->geom : "rect", strlen(*s->geom ? s->geom : "rect")), zip_put(z, "\"><a:avLst>");
	for (int i = 0; i < s->nadj; i++)
		zip_printf(z, "<a:gd name=\"adj%.*s\" fmla=\"val %d\"/>", n == 1 && s->nadj == 1 && strcmp(s->geom, "bentConnector3") && strcmp(s->geom, "curvedConnector3") ? 0 : 1, &"12345678"[i], s->adj[i]);
	zip_put(z, "</a:avLst></a:prstGeom>");
}

void art_line_out(ZipOut *z, const Shape *s)
{
	static const char *const tips[] = {"none", "triangle", "arrow", "oval", "diamond"};
	if (s->line == AUTO_COLOR) {
		zip_put(z, "<a:ln><a:noFill/></a:ln>");
		return;
	}
	zip_printf(z, "<a:ln w=\"%ld\"><a:solidFill>", E(s->line_w)), art_color_out(z, s->line, 0), zip_put(z, "</a:solidFill>");
	if (s->dash)
		zip_printf(z, "<a:prstDash val=\"%s\"/>", s->dash == 2 ? "sysDot" : "dash");
	if (s->kind == SH_LINE)
		zip_printf(z, "<a:headEnd type=\"%s\"/><a:tailEnd type=\"%s\"/>", tips[s->tip0 > 4 ? 0 : s->tip0], tips[s->tip1 > 4 ? 0 : s->tip1]);
	zip_put(z, "</a:ln>");
}

/* Conditional formats in files: .xlsx's (with what Excel 2010 added in a corner of its own, x14) and .ods's (LibreOffice's
 * way: OpenDocument itself has only the simplest of them). */
#include "files.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const compares[] = {"between", "notBetween", "equal", "notEqual", "greaterThan", "lessThan", "greaterThanOrEqual", "lessThanOrEqual"};
static const char *const dates[CD_KINDS] = {"today", "yesterday", "tomorrow", "last7Days", "thisWeek", "lastWeek", "nextWeek", "thisMonth", "lastMonth", "nextMonth"};
static const char *const marks[] = {"min", "max", "num", "percent", "percentile", "formula", "autoMin", "autoMax"};
/* (.xlsx's names for them: the kind, what of op says so) */
static const struct { const char *type, *op; int kind, is; } types[] = {{"cellIs", NULL, CF_CELL, 0}, {"expression", NULL, CF_FORMULA, 0}, {"containsText", "containsText", CF_TEXT, CT_HAS},
	{"notContainsText", "notContains", CF_TEXT, CT_HASNT}, {"beginsWith", "beginsWith", CF_TEXT, CT_BEGINS}, {"endsWith", "endsWith", CF_TEXT, CT_ENDS}, {"containsBlanks", NULL, CF_BLANK, 0},
	{"notContainsBlanks", NULL, CF_BLANK, 1}, {"containsErrors", NULL, CF_ERROR, 0}, {"notContainsErrors", NULL, CF_ERROR, 1}, {"timePeriod", NULL, CF_DATE, 0}, {"top10", NULL, CF_TOP, 0},
	{"aboveAverage", NULL, CF_AVERAGE, 0}, {"duplicateValues", NULL, CF_TWICE, 0}, {"uniqueValues", NULL, CF_TWICE, 1}, {"colorScale", NULL, CF_SCALE, 0}, {"dataBar", NULL, CF_BAR, 0},
	{"iconSet", NULL, CF_ICONS, 0}};

#define MANY(a) ((int)(sizeof (a) / sizeof *(a)))
static int which(const char *const *v, int n, const char *s, int none)
{
	for (int i = 0; s && i < n; i++)
		if (!strcmp(v[i], s))
			return i;
	return none;
}
static int set_named(const char *s)
{
	for (int i = 0; s && i < ICON_SETS; i++)
		if (!strcmp(icon_sets[i].name, s))
			return i;
	return -1;
}

/* ---------- as they're read ---------- */

static CondRaw *raw_new(CondIn *in, int slot)
{
	if (in->n == in->cap && !(in->v = realloc(in->v, (size_t)(in->cap = in->cap ? in->cap * 2 : 16) * sizeof *in->v)))
		abort();
	in->v[in->n] = (CondRaw){.c = {.lo = 10, .hi = 90}, .slot = slot, .dxf = -1, .order = in->n};
	return &in->v[in->n++];
}

static Mark *mark_new(CondRaw *r)
{
	if (r->c.nmark == MANY(r->c.mark))
		return NULL;
	return &r->c.mark[r->c.nmark++];
}

static void mark_says(CondRaw *r, const char *v)   /* (a number, or a formula) */
{
	Mark *m = r->c.nmark ? &r->c.mark[r->c.nmark - 1] : NULL;
	char *e;
	if (!m || !v || !*v || m->kind == MK_MIN || m->kind == MK_MAX || m->kind > MK_FORMULA)
		return;
	m->v = strtod(v, &e);
	if (*e)
		m->v = 0, free(r->says[r->c.nmark + 1]), r->says[r->c.nmark + 1] = strdup(v);
	else if (m->kind == MK_FORMULA)
		m->kind = MK_NUM;
}

static void place_add(CondRaw *r, Rect q)
{
	if (q.r1 < q.r0 || q.c1 < q.c0 || q.r0 < 0 || q.c0 < 0 || q.r1 >= ROWS || q.c1 >= COLS || r->c.nq >= 100000)
		return;
	if (!(r->c.nq & (r->c.nq - 1)) && !(r->c.q = realloc(r->c.q, (size_t)(r->c.nq ? r->c.nq * 2 : 1) * sizeof q)))
		abort();
	r->c.q[r->c.nq++] = q;
}

static void places_xlsx(CondRaw *r, const char *s)   /* ("A1:B9 D4") */
{
	while (s && *s) {
		Rect q;
		int n = cell_parse(s, &q.r0, &q.c0), m = 0;
		if (n) {
			q.r1 = q.r0, q.c1 = q.c0;
			if (s[n] == ':' && !(m = cell_parse(s + n + 1, &q.r1, &q.c1)))
				n = 0;
		} else {   /* (all of some columns, or rows) */
			char a[4] = "", z[4] = "", one[40];
			int r0, r1;
			if (sscanf(s, "%3[A-Z]:%3[A-Z]", a, z) == 2 && snprintf(one, sizeof one, "%s1:%s%d", a, z, ROWS) && cell_parse(one, &q.r0, &q.c0) && cell_parse(strchr(one, ':') + 1, &q.r1, &q.c1))
				n = 1;
			else if (sscanf(s, "%d:%d", &r0, &r1) == 2)
				q = (Rect){r0 - 1, 0, r1 - 1, COLS - 1}, n = 1;
		}
		if (n)
			place_add(r, q);
		s = strchr(s, ' ');
		s = s ? s + 1 : NULL;
	}
}

/* ---- .xlsx ---- */

/* what a look says, a piece at a time (between <dxf> and </dxf>) */
void dxf_part(Book *b, const Xml *x, const char *n, Dxf *d)
{
	const char *a = xml_attr(x, "val");
	int on = !a || (strcmp(a, "0") && strcmp(a, "false") && strcmp(a, "none"));
	static const struct { const char *n; int f; } fl[] = {{"b", S_BOLD}, {"i", S_ITALIC}, {"u", S_UNDER}, {"strike", S_STRIKE}};
	static const struct { const char *n; int s; } sides[] = {{"left", B_LEFT}, {"start", B_LEFT}, {"right", B_RIGHT}, {"end", B_RIGHT}, {"top", B_TOP}, {"bottom", B_BOTTOM}};
	uint32_t c;
	if (!strcmp(n, "font") || !strcmp(n, "fill") || !strcmp(n, "border"))
		d->in = *n == 'f' ? n[1] : 'b', d->side = -1;
	else if (!strcmp(n, "numFmt") && (a = xml_attr(x, "formatCode")))
		d->has |= HAS_FMT, d->s.fmt = book_fmt(b, a);
	else if (d->in == 'o') {
		for (int i = 0; i < MANY(fl); i++)
			if (!strcmp(n, fl[i].n))
				d->has |= (unsigned)fl[i].f, d->s.flags = (uint16_t)(on ? d->s.flags | fl[i].f : d->s.flags & ~fl[i].f);
		if (!strcmp(n, "color") && color_in(b, x, &c))
			d->has |= S_COLOR, d->s.flags |= S_COLOR, d->s.color = c;
	} else if (d->in == 'i') {   /* (its colour's the one behind; in a pattern, the one in front, for want of the other) */
		int back = !strcmp(n, "bgColor");
		if (!strcmp(n, "patternFill"))
			d->solid = (a = xml_attr(x, "patternType")) && !strcmp(a, "solid");
		else if (!strcmp(n, "color") && color_in(b, x, &c)) {   /* (one that goes from one colour to another: what they come to together, for want of it) */
			d->stops++, d->has |= S_FILL, d->s.flags |= S_FILL, d->s.fill = 0;
			for (int i = 16, k = 0; k < 3; i -= 8)
				d->sum[k] += c >> i & 255, d->s.fill = d->s.fill << 8 | d->sum[k++] / (uint32_t)d->stops;
		} else if ((back || (!strcmp(n, "fgColor") && d->solid && !(d->has & S_FILL))) && color_in(b, x, &c))
			d->has |= S_FILL, d->s.flags |= S_FILL, d->s.fill = c;
	} else if (d->in == 'b') {
		if (!strcmp(n, "color") && d->side >= 0)
			(void)color_in(b, x, &d->s.bcolor[d->side]);
		for (int i = 0; i < MANY(sides); i++)
			if (!strcmp(n, sides[i].n)) {
				d->side = sides[i].s, d->s.border[d->side] = (uint8_t)line_in(xml_attr(x, "style"));
				d->has |= d->s.border[d->side] ? (unsigned)HAS_EDGE << d->side : 0;
			}
	}
}

static void rule_in(CondIn *in, const Xml *x, int slot)
{
	const char *t = xml_attr(x, "type"), *a;
	CondRaw *r = raw_new(in, slot);
	Cond *c = &r->c;
	int k = 0;
	r->x14 = in->x14, r->prio = attr_num(x, "priority", 1e9), r->dxf = (int)attr_num(x, "dxfId", -1);
	if ((a = xml_attr(x, "id")))
		snprintf(r->id, sizeof r->id, "%s", a);
	while (t && k < MANY(types) && strcmp(types[k].type, t))
		k++;
	if (!t || k == MANY(types)) {
		r->bad = 1;
		return;
	}
	c->kind = types[k].kind, c->op = types[k].is, c->stop = attr_on(x, "stopIfTrue", 0);
	a = xml_attr(x, "text");
	if (c->kind == CF_CELL)
		c->op = which(compares, MANY(compares), xml_attr(x, "operator"), CO_EQ);
	else if (c->kind == CF_TEXT && a)
		c->text = strdup(a);
	else if (c->kind == CF_DATE)
		c->op = which(dates, CD_KINDS, xml_attr(x, "timePeriod"), 0);
	else if (c->kind == CF_TOP)
		c->op = attr_on(x, "bottom", 0) * CO_BOTTOM | attr_on(x, "percent", 0) * CO_PERCENT, c->n = (int)between(attr_num(x, "rank", 10), 1, 1000000);
	else if (c->kind == CF_AVERAGE)
		c->op = !attr_on(x, "aboveAverage", 1) * CO_BELOW | attr_on(x, "equalAverage", 0) * CO_EVEN, c->n = (int)between(attr_num(x, "stdDev", 0), 0, 9);
}

/* a piece of a sheet: 1 when it's one of ours */
int cond_part(CondIn *in, Book *b, int slot, const Xml *x, int k)
{
	const char *n = k == XML_TEXT ? "" : xml_local(x->name), *a;
	if (k == XML_TEXT) {
		if (in->saying)
			text_add(&in->t, x->text, x->ntext);
		return in->on;
	}
	if (!strcmp(n, "conditionalFormatting")) {
		if (k == XML_START) {
			in->on = 1, in->x14 = strncmp(x->name, "x14:", 4) == 0, in->from = in->n;
			free(in->where), in->where = (a = xml_attr(x, "sqref")) ? strdup(a) : NULL;
			return 1;
		}
		for (int i = in->from; i < in->n; i++)
			places_xlsx(&in->v[i], in->where);
		in->on = 0, in->look = NULL;
		return 1;
	}
	if (!in->on)
		return 0;
	CondRaw *r = in->n > in->from ? &in->v[in->n - 1] : NULL;
	Cond *c = r ? &r->c : NULL;
	int sqref = !strcmp(n, "sqref"), says = !strcmp(n, "formula") || !strcmp(n, "f");
	if (k == XML_END) {
		if (sqref)
			free(in->where), in->where = strdup(text_of(&in->t));
		else if (says && r) {
			if (c->nmark)
				mark_says(r, text_of(&in->t));
			else if (r->nsays < 2 && in->t.n)
				free(r->says[r->nsays]), r->says[r->nsays++] = strdup(in->t.p);
		} else if (!strcmp(n, "id") && r)
			snprintf(r->id, sizeof r->id, "%s", text_of(&in->t));
		else if (!strcmp(n, "dxf") && r && in->look)
			c->has = in->dxf.has, c->look = in->dxf.s, b->lost |= in->dxf.stops ? LOSE_LOOK : 0, in->look = NULL;
		in->saying = 0;
		return 1;
	}
	if (in->look)
		dxf_part(b, x, n, &in->dxf);
	else if (sqref || says || !strcmp(n, "id"))
		in->saying = 1, in->t.n = 0;
	else if (!strcmp(n, "cfRule"))
		rule_in(in, x, slot);
	else if (!c)
		;
	else if (!strcmp(n, "dxf"))
		in->dxf = (Dxf){0}, in->look = c;
	else if (!strcmp(n, "cfvo")) {
		Mark *m = mark_new(r);
		if (m) {
			m->kind = which(marks, MANY(marks), xml_attr(x, "type"), MK_NUM), m->above = !attr_on(x, "gte", 1);
			mark_says(r, xml_attr(x, "val"));
		}
	} else if (!strcmp(n, "color")) {
		if (r->ncolor < 3)
			(void)color_in(b, x, &c->color[r->ncolor++]);
	} else if (!strcmp(n, "dataBar")) {
		c->lo = (int)between(attr_num(x, "minLength", 10), 0, 100), c->hi = (int)between(attr_num(x, "maxLength", 90), 0, 100), c->hide = !attr_on(x, "showValue", 1);
		c->smooth = attr_on(x, "gradient", 1), c->axis = !in->x14 ? 0 : (a = xml_attr(x, "axisPosition")) && !strcmp(a, "none") ? 0 : a && !strcmp(a, "middle") ? 2 : 1;
		c->color[1] = in->x14 ? 0xff0000 : 0;
	} else if (!strcmp(n, "negativeFillColor"))
		(void)color_in(b, x, &c->color[1]);
	else if (!strcmp(n, "axisColor"))
		(void)color_in(b, x, &c->color[2]);
	else if (!strcmp(n, "fillColor"))
		(void)color_in(b, x, &c->color[0]), r->ncolor = 1;
	else if (!strcmp(n, "iconSet")) {
		int s = set_named((a = xml_attr(x, "iconSet")) ? a : "3TrafficLights1");
		c->icons = s < 0 ? 3 : s, c->back = attr_on(x, "reverse", 0), c->hide = !attr_on(x, "showValue", 1);
	} else if (!strcmp(n, "cfIcon") && r->nicon < 5) {
		int s = set_named(xml_attr(x, "iconSet")), i = (int)attr_num(x, "iconId", 0);
		c->own[r->nicon][0] = (signed char)(s < 0 || i < 0 || i >= icon_sets[s].n ? -1 : s + 1), c->own[r->nicon++][1] = (signed char)(s < 0 || i < 0 || i > 4 ? 0 : i);
	}
	return 1;
}

static int in_order(const void *a, const void *b)
{
	const CondRaw *x = a, *y = b;
	return x->slot != y->slot ? x->slot - y->slot : x->prio != y->prio ? (x->prio > y->prio) - (x->prio < y->prio) : x->order - y->order;
}

/* all of a file's read: each put in its sheet, its formulas made */
void cond_finish(CondIn *in, Book *b, const Dxf *dxf, int ndxf, int dialect)
{
	for (int i = 0; i < in->n; i++) {   /* (a bar's, or icons', finer points: said apart) */
		CondRaw *x = &in->v[i];
		for (int j = 0; x->x14 && *x->id && j < in->n; j++) {
			CondRaw *o = &in->v[j];
			if (o->x14 || o->slot != x->slot || strcmp(o->id, x->id) || o->c.kind != x->c.kind)
				continue;
			Cond c = x->c;
			if (x->c.kind != CF_BAR || c.nmark < 2)
				break;
			if (!x->ncolor)
				c.color[0] = o->c.color[0];
			c.q = o->c.q, c.nq = o->c.nq, c.stop = o->c.stop, o->c.q = NULL, o->c.nq = 0, o->bad = 2;
			free(x->c.q), x->c = c, x->prio = o->prio;
			break;
		}
	}
	if (in->n)
		qsort(in->v, (size_t)in->n, sizeof *in->v, in_order);
	for (int i = 0; i < in->n; i++) {
		CondRaw *r = &in->v[i];
		Cond *c = &r->c;
		if (r->dxf >= 0 && r->dxf < ndxf && !c->has)
			c->has = dxf[r->dxf].has, c->look = dxf[r->dxf].s, b->lost |= dxf[r->dxf].stops ? LOSE_LOOK : 0;
		int ok = !r->bad && c->nq, n = c->nmark;
		if (c->kind == CF_CELL || c->kind == CF_FORMULA)
			ok = ok && r->says[0] && cond_formula(b, c, r->slot, 0, r->says[0], dialect) && (c->kind != CF_CELL || c->op > CO_OUTSIDE || (r->says[1] && cond_formula(b, c, r->slot, 1, r->says[1], dialect)));
		else if (c->kind < CF_TOP && ok) {
			if (!r->says[0] || !cond_formula(b, c, r->slot, 0, r->says[0], dialect))
				cond_set_says(b, c, r->slot);
			ok = c->f[0] != 0;
		} else if (c->kind == CF_SCALE)
			ok = ok && (n == 2 || n == 3) && r->ncolor == n;
		else if (c->kind == CF_BAR) {
			ok = ok && n == 2;
			if (dialect == D_XLSX && !r->x14)   /* (Excel 2007's: the same below 0) */
				c->color[1] = c->color[0];
		} else if (c->kind == CF_ICONS)
			ok = ok && n == icon_sets[c->icons].n;
		for (int k = 0; ok && k < n; k++)
			if (r->says[2 + k] && !cond_formula(b, c, r->slot, 2 + k, r->says[2 + k], dialect))
				ok = 0;
		for (int k = 0; k < 7; k++)
			free(r->says[k]);
		if (!ok) {
			b->lost |= r->bad == 2 ? 0 : LOST_COND;
			cond_free(c);
			continue;
		}
		Cond *to = cond_add(b->tab[r->slot], -1);
		*to = *c;
	}
	free(in->v), free(in->where), free(in->t.p);
	*in = (CondIn){0};
}

/* ---------- written: .xlsx ---------- */

#define X14 "http://schemas.microsoft.com/office/spreadsheetml/2009/9/main"
static int apart(const Book *b, const Cond *c, int slot)   /* (one only Excel 2010's corner can have) */
{
	int own = 0;
	for (int i = 0; i < 5; i++)
		own |= c->own[i][0];
	return c->kind != CF_BAR && ((c->kind == CF_ICONS && (own || c->icons >= 17)) || cond_elsewhere(b, c, slot));
}

static void color_out(ZipOut *z, const char *tag, uint32_t c) { zip_printf(z, "<%s rgb=\"FF%06X\"/>", tag, c & 0xffffff); }

static void dxf_out(const Book *b, ZipOut *z, const Cond *c, const char *tag, int fmt)
{
	static const char *const line[] = {"none", "thin", "medium", "thick", "dashed", "dotted", "double"}, *const side[] = {"left", "right", "top", "bottom"};
	static const int as[4] = {B_LEFT, B_RIGHT, B_TOP, B_BOTTOM};
	const Style *s = &c->look;
	zip_printf(z, "<%s>", tag);
	if (c->has & (S_BOLD | S_ITALIC | S_UNDER | S_STRIKE | S_COLOR)) {
		zip_put(z, "<font>");
		if (c->has & S_BOLD) zip_put(z, s->flags & S_BOLD ? "<b/>" : "<b val=\"0\"/>");
		if (c->has & S_ITALIC) zip_put(z, s->flags & S_ITALIC ? "<i/>" : "<i val=\"0\"/>");
		if (c->has & S_STRIKE) zip_put(z, s->flags & S_STRIKE ? "<strike/>" : "<strike val=\"0\"/>");
		if (c->has & S_UNDER) zip_put(z, s->flags & S_UNDER ? "<u/>" : "<u val=\"none\"/>");
		if (c->has & S_COLOR) color_out(z, "color", s->color);
		zip_put(z, "</font>");
	}
	if (c->has & HAS_FMT) {
		const char *f = *b->fmt[s->fmt] ? b->fmt[s->fmt] : "General";
		zip_printf(z, "<numFmt numFmtId=\"%d\" formatCode=\"", fmt), zip_text(z, f, strlen(f)), zip_put(z, "\"/>");
	}
	if (c->has & S_FILL)
		zip_put(z, "<fill><patternFill>"), color_out(z, "bgColor", s->fill), zip_put(z, "</patternFill></fill>");
	if (c->has & HAS_EDGE * 15) {
		zip_put(z, "<border>");
		for (int i = 0; i < 4; i++)
			if (c->has & (unsigned)HAS_EDGE << as[i])
				zip_printf(z, "<%s style=\"%s\">", side[i], line[s->border[as[i]]]), color_out(z, "color", s->bcolor[as[i]]), zip_printf(z, "</%s>", side[i]);
		zip_put(z, "</border>");
	}
	zip_printf(z, "</%s>", tag);
}

void dxfs_out(const Book *b, ZipOut *z, int old)   /* (in the order the sheets' own rules ask for them) */
{
	int n = old ? b->nold_dxf : 0;
	for (int pass = 0; pass < 2; pass++) {
		if (pass)
			zip_printf(z, "<dxfs count=\"%d\">", n), zip_put(z, old && b->nold_dxf ? b->old_dxf : "");
		for (int i = 0; i < b->ntab; i++) {
			const Tab *t = b->tab[b->order[i]];
			for (int k = 0; k < t->ncond; k++)
				if (t->cond[k].has && !apart(b, &t->cond[k], b->order[i]))
					pass ? dxf_out(b, z, &t->cond[k], "dxf", b->fmt0 + t->cond[k].look.fmt) : (void)n++;
		}
	}
	zip_put(z, "</dxfs>");
}

static void says_out(const Book *b, ZipOut *z, uint32_t f, const Cond *c, int slot, const char *tag)
{
	int r, col;
	if (!f)
		return;
	cond_corner(c, &r, &col);
	char *t = formula_text(b, f - 1, r, GC(slot, col), D_XLSX);
	if (tag)
		zip_printf(z, "<%s>", tag);
	zip_text(z, t, strlen(t)), free(t);
	if (tag)
		zip_printf(z, "</%s>", tag);
}

static void marks_out(const Book *b, ZipOut *z, const Cond *c, int slot, int x14)
{
	char n[40];
	for (int i = 0; i < c->nmark; i++) {
		const Mark *m = &c->mark[i];
		int kind = x14 || m->kind < MK_AUTO_MIN ? m->kind : m->kind == MK_AUTO_MIN ? MK_MIN : MK_MAX, val = kind > MK_MAX && kind < MK_AUTO_MIN;
		zip_printf(z, x14 ? "<x14:cfvo type=\"%s\"" : "<cfvo type=\"%s\"", marks[kind]);
		if (val && !x14) {
			zip_put(z, " val=\"");
			m->f ? says_out(b, z, m->f, c, slot, NULL) : zip_put(z, num_text(m->v, n, sizeof n));
			zip_put(z, "\"");
		}
		if (m->above)
			zip_put(z, " gte=\"0\"");
		if (val && x14) {
			zip_put(z, "><xm:f>");
			m->f ? says_out(b, z, m->f, c, slot, NULL) : zip_put(z, num_text(m->v, n, sizeof n));
			zip_put(z, "</xm:f></x14:cfvo>");
		} else
			zip_put(z, "/>");
	}
}

static void places_out(ZipOut *z, const Cond *c)
{
	char a[40], e[40];
	for (int i = 0; i < c->nq; i++) {
		cell_name(a, sizeof a, c->q[i].r0, c->q[i].c0), cell_name(e, sizeof e, c->q[i].r1, c->q[i].c1);
		zip_printf(z, i ? " %s" : "%s", a);
		if (strcmp(a, e))
			zip_printf(z, ":%s", e);
	}
}

static void rule_out(const Book *b, ZipOut *z, const Cond *c, int slot, int prio, int x14, int dxf)
{
	int k = 0;
	const char *p = x14 ? "x14:" : "";
	while (types[k].kind != c->kind || ((c->kind == CF_TEXT || c->kind == CF_BLANK || c->kind == CF_ERROR || c->kind == CF_TWICE) && types[k].is != c->op))
		k++;
	zip_printf(z, "<%scfRule type=\"%s\"", p, types[k].type);
	if (dxf >= 0)
		zip_printf(z, " dxfId=\"%d\"", dxf);
	zip_printf(z, " priority=\"%d\"%s", prio, c->stop && c->kind < CF_SCALE ? " stopIfTrue=\"1\"" : "");
	if (c->kind == CF_CELL)
		zip_printf(z, " operator=\"%s\"", compares[c->op & 7]);
	if (types[k].op) {
		zip_printf(z, " operator=\"%s\"", types[k].op);
		if (c->text)
			zip_put(z, " text=\""), zip_text(z, c->text, strlen(c->text)), zip_put(z, "\"");
	}
	if (c->kind == CF_DATE)
		zip_printf(z, " timePeriod=\"%s\"", dates[c->op]);
	if (c->kind == CF_TOP)
		zip_printf(z, "%s%s rank=\"%d\"", c->op & CO_PERCENT ? " percent=\"1\"" : "", c->op & CO_BOTTOM ? " bottom=\"1\"" : "", c->n);
	if (c->kind == CF_AVERAGE) {
		zip_printf(z, "%s%s", c->op & CO_BELOW ? " aboveAverage=\"0\"" : "", c->op & CO_EVEN ? " equalAverage=\"1\"" : "");
		if (c->n)
			zip_printf(z, " stdDev=\"%d\"", c->n);
	}
	if (x14)
		zip_printf(z, " id=\"{D5E4A1C0-0000-4000-8000-%04X%08X}\">", slot & 0xffff, (unsigned)prio);
	else
		zip_put(z, ">");
	if (c->kind < CF_TOP)
		says_out(b, z, c->f[0], c, slot, x14 ? "xm:f" : "formula"), says_out(b, z, c->kind == CF_CELL && c->op < CO_EQ ? c->f[1] : 0, c, slot, x14 ? "xm:f" : "formula");
	if (x14 && c->has && c->kind < CF_SCALE)
		dxf_out(b, z, c, "x14:dxf", b->fmt0 + c->look.fmt);
	if (c->kind == CF_SCALE) {
		zip_printf(z, "<%scolorScale>", p), marks_out(b, z, c, slot, x14);
		for (int i = 0; i < c->nmark; i++)
			color_out(z, x14 ? "x14:color" : "color", c->color[i]);
		zip_printf(z, "</%scolorScale>", p);
	} else if (c->kind == CF_BAR && !x14) {
		zip_put(z, c->hide ? "<dataBar showValue=\"0\">" : "<dataBar>"), marks_out(b, z, c, slot, 0), color_out(z, "color", c->color[0]);
		zip_printf(z, "</dataBar><extLst><ext xmlns:x14=\"" X14 "\" uri=\"{B025F937-C7B1-47D3-B67F-A62EFF666E3E}\"><x14:id>{D5E4A1C0-0000-4000-8000-%04X%08X}</x14:id></ext></extLst>", slot & 0xffff, (unsigned)prio);
	} else if (c->kind == CF_BAR) {
		zip_printf(z, "<x14:dataBar minLength=\"%d\" maxLength=\"%d\"%s%s%s>", c->lo, c->hi, c->hide ? " showValue=\"0\"" : "", c->smooth ? "" : " gradient=\"0\"",
		           c->axis == 0 ? " axisPosition=\"none\"" : c->axis == 2 ? " axisPosition=\"middle\"" : "");
		marks_out(b, z, c, slot, 1), color_out(z, "x14:negativeFillColor", c->color[1]);
		if (c->axis)
			color_out(z, "x14:axisColor", c->color[2]);
		zip_put(z, "</x14:dataBar>");
	} else if (c->kind == CF_ICONS) {
		int own = 0;
		for (int i = 0; i < c->nmark; i++)
			own |= c->own[i][0];
		zip_printf(z, "<%siconSet iconSet=\"%s\"%s%s%s>", p, icon_sets[c->icons].name, c->hide ? " showValue=\"0\"" : "", c->back ? " reverse=\"1\"" : "", own ? " custom=\"1\"" : "");
		marks_out(b, z, c, slot, x14);
		for (int i = 0; own && i < c->nmark; i++)
			zip_printf(z, "<x14:cfIcon iconSet=\"%s\" iconId=\"%d\"/>", c->own[i][0] < 0 ? "NoIcons" : icon_sets[c->own[i][0] ? c->own[i][0] - 1 : c->icons].name, c->own[i][0] < 0 ? 0 : c->own[i][0] ? c->own[i][1] : i);
		zip_printf(z, "</%siconSet>", p);
	}
	zip_printf(z, "</%scfRule>", p);
}

void conds_out_xlsx(const Book *b, ZipOut *z, int slot, int *dxf)   /* (dxf: the next look's number) */
{
	const Tab *t = b->tab[slot];
	for (int i = 0; i < t->ncond; i++) {
		const Cond *c = &t->cond[i];
		if (apart(b, c, slot))
			continue;
		zip_put(z, "<conditionalFormatting sqref=\""), places_out(z, c), zip_put(z, "\">");
		rule_out(b, z, c, slot, i + 1, 0, c->has ? (*dxf)++ : -1);
		zip_put(z, "</conditionalFormatting>");
	}
}

void conds_ext_xlsx(const Book *b, ZipOut *z, int slot)   /* (at a sheet's end) */
{
	const Tab *t = b->tab[slot];
	int some = 0;
	for (int i = 0; i < t->ncond; i++) {
		const Cond *c = &t->cond[i];
		if (c->kind != CF_BAR && !apart(b, c, slot))
			continue;
		if (!some++)
			zip_put(z, "<extLst><ext xmlns:x14=\"" X14 "\" uri=\"{78C0D931-6437-407d-A8EE-F0AAD7539E65}\"><x14:conditionalFormattings>");
		zip_put(z, "<x14:conditionalFormatting xmlns:xm=\"http://schemas.microsoft.com/office/excel/2006/main\">");
		rule_out(b, z, c, slot, i + 1, 1, -1);
		zip_put(z, "<xm:sqref>"), places_out(z, c), zip_put(z, "</xm:sqref></x14:conditionalFormatting>");
	}
	if (some)
		zip_put(z, "</x14:conditionalFormattings></ext></extLst>");
}

/* ---- .ods ---- */

static const char *const ods_dates[CD_KINDS] = {"today", "yesterday", "tomorrow", "last-7-days", "this-week", "last-week", "next-week", "this-month", "last-month", "next-month"};
static const char *const ods_marks[] = {"minimum", "maximum", "number", "percent", "percentile", "formula", "auto-minimum", "auto-maximum"};
static const char *const ods_compares[] = {"between(", "not-between(", "=", "!=", ">", "<", ">=", "<="};
/* (one of its words, and what's in brackets after it) */
static const struct { const char *w; int kind, op; } ods_words[] = {{"formula-is(", CF_FORMULA, 0}, {"contains-text(", CF_TEXT, CT_HAS}, {"not-contains-text(", CF_TEXT, CT_HASNT}, {"begins-with(", CF_TEXT, CT_BEGINS},
	{"ends-with(", CF_TEXT, CT_ENDS}, {"is-error", CF_ERROR, 0}, {"is-no-error", CF_ERROR, 1}, {"duplicate", CF_TWICE, 0}, {"unique", CF_TWICE, 1}, {"top-elements(", CF_TOP, 0},
	{"bottom-elements(", CF_TOP, CO_BOTTOM}, {"top-percent(", CF_TOP, CO_PERCENT}, {"bottom-percent(", CF_TOP, CO_BOTTOM | CO_PERCENT}, {"above-average", CF_AVERAGE, 0}, {"below-average", CF_AVERAGE, CO_BELOW},
	{"above-equal-average", CF_AVERAGE, CO_EVEN}, {"below-equal-average", CF_AVERAGE, CO_BELOW | CO_EVEN}};

static uint32_t hex_of(const char *a, uint32_t none) { return a && *a == '#' && strlen(a) == 7 ? (uint32_t)strtoul(a + 1, NULL, 16) : none; }

static void condition_in(CondRaw *r, const char *v)
{
	Cond *c = &r->c;
	size_t l = strlen(v), n;
	for (int i = 0; i < MANY(ods_words); i++) {
		if (strncmp(v, ods_words[i].w, n = strlen(ods_words[i].w)) || (ods_words[i].w[n - 1] == '(' ? v[l - 1] != ')' : l != n))
			continue;
		c->kind = ods_words[i].kind, c->op = ods_words[i].op;
		char *w = ods_words[i].w[n - 1] == '(' ? strndup(v + n, l - n - 1) : NULL;
		size_t m = w ? strlen(w) : 0;
		if (c->kind == CF_TOP)
			c->n = (int)between(w ? strtod(w, NULL) : 10, 1, 1000000);
		else if (c->kind == CF_TEXT && m > 1 && *w == '"' && w[m - 1] == '"') {   /* (plain: its " once each) */
			size_t k = 0;
			c->text = malloc(m);
			for (size_t j = 1; c->text && j < m - 1; j++)
				if (j < 2 || w[j] != '"' || w[j - 1] != '"')
					c->text[k++] = w[j];
			if (c->text)
				c->text[k] = 0;
		} else if (c->kind == CF_TEXT && w && c->nq) {   /* (what another cell says) */
			static const char *const as[4][3] = {{"NOT(ISERROR(SEARCH(", ";", ")))"}, {"ISERROR(SEARCH(", ";", "))"}, {"LEFT(", ";LEN(", "))="}, {"RIGHT(", ";LEN(", "))="}};
			char at[24], *o = malloc(2 * m + 100);
			int row, col, turn = c->op >= CT_BEGINS;
			cond_corner(c, &row, &col), cell_name(at, sizeof at, row, col);
			const char *const *q = as[c->op];
			if (o && turn)
				snprintf(o, 2 * m + 100, "%s[.%s]%s%s%s%s", q[0], at, q[1], w, q[2], w);
			else if (o)
				snprintf(o, 2 * m + 100, "%s%s%s[.%s]%s", q[0], w, q[1], at, q[2]);
			r->says[0] = o;
		} else if (c->kind == CF_FORMULA && w)
			r->says[0] = w, w = NULL;
		free(w);
		return;
	}
	for (int i = 0; i < 2; i++)
		if (!strncmp(v, ods_compares[i], n = strlen(ods_compares[i])) && v[l - 1] == ')') {   /* (its two, at the comma that isn't in anything) */
			int deep = 0, quoted = 0;
			const char *p = v + n;
			for (; *p; p++) {
				quoted ^= *p == '"';
				deep += quoted ? 0 : *p == '(' || *p == '[' || *p == '{' ? 1 : *p == ')' || *p == ']' || *p == '}' ? -1 : 0;
				if (*p == ',' && !quoted && !deep)
					break;
			}
			c->kind = CF_CELL, c->op = i, r->bad = !*p;
			if (*p)
				r->says[0] = strndup(v + n, (size_t)(p - v) - n), r->says[1] = strndup(p + 1, (size_t)(v + l - 1 - p - 1));
			return;
		}
	c->kind = CF_CELL, r->bad = 1;
	for (int i = MANY(ods_compares) - 1; i > 1 && r->bad; i--)   /* (the longer ones first) */
		if (!strncmp(v, ods_compares[i], n = strlen(ods_compares[i])) && v[n])
			c->op = i, r->says[0] = strdup(v + n), r->bad = 0;
}

int cond_part_ods(CondIn *in, Book *b, const Xml *x, int k, LookOf look, void *arg)
{
	if (k == XML_TEXT || strncmp(x->name, "calcext:", 8))
		return 0;
	const char *n = x->name + 8, *a;
	if (!strcmp(n, "conditional-format")) {
		in->on = k == XML_START, in->from = in->n;
		free(in->where), in->where = in->on && (a = xml_attr(x, "calcext:target-range-address")) ? strdup(a) : NULL;
		return 1;
	}
	if (!in->on || k != XML_START)
		return in->on;
	int rule = !strcmp(n, "condition") || !strcmp(n, "color-scale") || !strcmp(n, "data-bar") || !strcmp(n, "icon-set") || !strcmp(n, "date-is"), slot = -1;
	if (rule) {
		if (in->n > in->from)   /* (the first of them that's so is all there is) */
			in->v[in->n - 1].c.stop = 1;
		CondRaw *r = raw_new(in, 0);
		for (const char *p = in->where; p && *p;) {
			char one[600];
			size_t l = 0;
			Rect q;
			while (*p == ' ')
				p++;
			for (int quoted = 0; *p && (quoted || *p != ' '); p++) {
				quoted ^= *p == '\'';
				if (l < sizeof one - 1)
					one[l++] = *p;
			}
			one[l] = 0;
			if (l && place_ods(b, one, &slot, &q))
				place_add(r, q), r->slot = slot;
		}
	}
	CondRaw *r = in->n > in->from ? &in->v[in->n - 1] : NULL;
	if (!r)
		return 1;
	Cond *c = &r->c;
	const char *st = xml_attr(x, "calcext:apply-style-name");
	st = st ? st : xml_attr(x, "calcext:style");
	const Dxf *d = rule && st ? look(arg, st) : NULL;
	if (d)
		c->has = d->has, c->look = d->s;
	if (!strcmp(n, "condition"))
		(a = xml_attr(x, "calcext:value")) && *a ? condition_in(r, a) : (void)(r->bad = 1);
	else if (!strcmp(n, "date-is"))
		c->kind = CF_DATE, c->op = which(ods_dates, CD_KINDS, xml_attr(x, "calcext:date"), 0);
	else if (!strcmp(n, "color-scale"))
		c->kind = CF_SCALE;
	else if (!strcmp(n, "data-bar")) {
		c->kind = CF_BAR, c->lo = (int)between(attr_num(x, "calcext:min-length", 0), 0, 100), c->hi = (int)between(attr_num(x, "calcext:max-length", 100), 0, 100);
		c->smooth = !(a = xml_attr(x, "calcext:gradient")) || *a != 'f', c->hide = (a = xml_attr(x, "calcext:show-value")) && *a == 'f';
		c->axis = !(a = xml_attr(x, "calcext:axis-position")) ? 1 : !strcmp(a, "none") ? 0 : !strcmp(a, "middle") ? 2 : 1;
		c->color[0] = hex_of(xml_attr(x, "calcext:positive-color"), 0x0000ff), c->color[1] = hex_of(xml_attr(x, "calcext:negative-color"), 0xff0000), c->color[2] = hex_of(xml_attr(x, "calcext:axis-color"), 0);
	} else if (!strcmp(n, "icon-set")) {
		int s = set_named(xml_attr(x, "calcext:icon-set-type"));
		c->kind = CF_ICONS, c->icons = s < 0 ? 0 : s, r->bad = s < 0, c->hide = (a = xml_attr(x, "calcext:show-value")) && *a == 'f';
	} else if (!strcmp(n, "custom-iconset") && r->nicon < 5) {   /* (which icon each is, before where each begins) */
		int s = set_named(xml_attr(x, "calcext:custom-iconset-name")), i = (int)attr_num(x, "calcext:custom-iconset-index", 0), some = s >= 0 && i >= 0 && i < icon_sets[s].n;
		c->own[r->nicon][0] = (signed char)(some ? s + 1 : -1), c->own[r->nicon++][1] = (signed char)(some ? i : 0);
	} else if (!strcmp(n, "formatting-entry") || !strcmp(n, "color-scale-entry")) {
		Mark *m = mark_new(r);
		if (!m)
			return 1;
		m->kind = which(ods_marks, MANY(ods_marks), xml_attr(x, "calcext:type"), MK_NUM), mark_says(r, xml_attr(x, "calcext:value"));
		if (n[0] == 'c' && r->ncolor < 3)
			c->color[r->ncolor++] = hex_of(xml_attr(x, "calcext:color"), 0);
		c->hide |= (a = xml_attr(x, "calcext:show-value")) && *a == 'f';
	}
	return 1;
}

static void says_ods(const Book *b, ZipOut *z, uint32_t f, const Cond *c, int slot)
{
	int r, col;
	if (!f)
		return;
	cond_corner(c, &r, &col);
	char *t = formula_text(b, f - 1, r, GC(slot, col), D_ODF);
	zip_text(z, t, strlen(t)), free(t);
}

static int same_places(const Cond *a, const Cond *b) { return a->nq == b->nq && !memcmp(a->q, b->q, (size_t)a->nq * sizeof *a->q); }

/* (first: its first look's number: they're Cond0, Cond1 and so on, in the workbook's order) */
void conds_out_ods(const Book *b, ZipOut *z, int slot, int first)
{
	const Tab *t = b->tab[slot];
	char n[40], style[40];
	int looks = first;
	if (!t->ncond)
		return;
	zip_put(z, "<calcext:conditional-formats>");
	for (int i = 0; i < t->ncond; i++) {
		const Cond *c = &t->cond[i];
		snprintf(style, sizeof style, c->has ? "Cond%d" : "Default", looks), looks += c->has != 0;
		if (!i || !t->cond[i - 1].stop || !same_places(c, &t->cond[i - 1])) {
			zip_put(z, i ? "</calcext:conditional-format>" : "");
			zip_put(z, "<calcext:conditional-format calcext:target-range-address=\"");
			for (int k = 0; k < c->nq; k++) {
				zip_put(z, k ? " " : "");
				corner_ods(z, t, c->q[k].r0, c->q[k].c0), zip_put(z, ":"), corner_ods(z, t, c->q[k].r1, c->q[k].c1);
			}
			zip_put(z, "\">");
		}
		if (c->kind == CF_DATE)
			zip_printf(z, "<calcext:date-is calcext:style=\"%s\" calcext:date=\"%s\"/>", style, ods_dates[c->op]);
		else if (c->kind < CF_SCALE) {
			int w = 0;
			zip_printf(z, "<calcext:condition calcext:apply-style-name=\"%s\" calcext:value=\"", style);
			while (w < MANY(ods_words) && (ods_words[w].kind != c->kind || ods_words[w].op != c->op))
				w++;
			if (c->kind == CF_CELL) {
				zip_text(z, ods_compares[c->op & 7], strlen(ods_compares[c->op & 7])), says_ods(b, z, c->f[0], c, slot);
				if (c->op <= CO_OUTSIDE)
					zip_put(z, ","), says_ods(b, z, c->f[1], c, slot), zip_put(z, ")");
			} else if (c->kind == CF_FORMULA || c->kind == CF_BLANK || (c->kind == CF_TEXT && !c->text) || w == MANY(ods_words))
				zip_put(z, "formula-is("), says_ods(b, z, c->f[0], c, slot), zip_put(z, ")");
			else {
				zip_put(z, ods_words[w].w);
				if (c->kind == CF_TOP)
					zip_printf(z, "%d)", c->n);
				if (c->kind == CF_TEXT) {
					zip_put(z, "&quot;");
					for (const char *p = c->text; *p; p++)
						zip_text(z, *p == '"' ? "\"\"" : p, *p == '"' ? 2 : 1);
					zip_put(z, "&quot;)");
				}
			}
			int r, col;
			cond_corner(c, &r, &col);
			zip_put(z, "\" calcext:base-cell-address=\""), corner_ods(z, t, r, col), zip_put(z, "\"/>");
		} else {
			const char *tag = c->kind == CF_SCALE ? "color-scale" : c->kind == CF_BAR ? "data-bar" : "icon-set";
			int own = c->back;
			for (int k = 0; k < c->nmark; k++)
				own |= c->own[k][0];
			zip_printf(z, "<calcext:%s", tag);
			if (c->kind == CF_BAR)
				zip_printf(z, " calcext:min-length=\"%d\" calcext:max-length=\"%d\" calcext:negative-color=\"#%06x\" calcext:positive-color=\"#%06x\" calcext:axis-color=\"#%06x\"%s%s", c->lo, c->hi, c->color[1],
				           c->color[0], c->color[2], c->smooth ? "" : " calcext:gradient=\"false\"", c->axis == 0 ? " calcext:axis-position=\"none\"" : c->axis == 2 ? " calcext:axis-position=\"middle\"" : "");
			if (c->kind == CF_ICONS)
				zip_printf(z, " calcext:icon-set-type=\"%s\"%s", icon_sets[c->icons].name, own ? " calcext:custom=\"true\"" : "");
			zip_put(z, c->hide && c->kind == CF_BAR ? " calcext:show-value=\"false\">" : ">");
			for (int k = 0; k < c->nmark && c->kind == CF_ICONS && own; k++) {
				int o = c->back ? c->nmark - 1 - k : k, s = c->own[o][0];   /* (none: an icon that no set has) */
				zip_printf(z, "<calcext:custom-iconset calcext:custom-iconset-name=\"%s\" calcext:custom-iconset-index=\"%d\"/>", icon_sets[s > 0 ? s - 1 : c->icons].name, s < 0 ? -1 : s ? c->own[o][1] : o);
			}
			for (int k = 0; k < c->nmark; k++) {
				const Mark *m = &c->mark[k];
				zip_printf(z, "<calcext:%s calcext:value=\"", c->kind == CF_SCALE ? "color-scale-entry" : "formatting-entry");
				m->f ? says_ods(b, z, m->f, c, slot) : zip_put(z, num_text(m->v, n, sizeof n));
				zip_printf(z, "\" calcext:type=\"%s\"", ods_marks[m->kind]);
				if (c->kind == CF_SCALE)
					zip_printf(z, " calcext:color=\"#%06x\"", c->color[k]);
				zip_put(z, c->kind == CF_ICONS && c->hide && !k ? " calcext:show-value=\"false\"/>" : "/>");
			}
			zip_printf(z, "</calcext:%s>", tag);
		}
	}
	zip_put(z, "</calcext:conditional-format></calcext:conditional-formats>");
}

void cond_looks_ods(const Book *b, ZipOut *z)   /* (their looks: styles by name, among the document's) */
{
	int n = 0;
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		for (int k = 0; k < t->ncond; k++) {
			const Cond *c = &t->cond[k];
			const Style *s = &c->look;
			if (!c->has)
				continue;
			zip_printf(z, "<style:style style:name=\"Cond%d\" style:family=\"table-cell\" style:parent-style-name=\"Default\"", n++);
			if (c->has & HAS_FMT && s->fmt)
				zip_printf(z, " style:data-style-name=\"N%d\"", s->fmt);
			zip_put(z, "><style:table-cell-properties");
			if (c->has & S_FILL)
				zip_printf(z, " fo:background-color=\"#%06x\"", s->fill);
			for (int e = 0; e < 4; e++)
				if (c->has & (unsigned)HAS_EDGE << e)
					border_ods(z, s, e);
			zip_put(z, "/><style:text-properties");
			if (c->has & S_COLOR)
				zip_printf(z, " fo:color=\"#%06x\"", s->color);
			if (c->has & S_BOLD) zip_printf(z, " fo:font-weight=\"%s\"", s->flags & S_BOLD ? "bold" : "normal");
			if (c->has & S_ITALIC) zip_printf(z, " fo:font-style=\"%s\"", s->flags & S_ITALIC ? "italic" : "normal");
			if (c->has & S_UNDER) zip_printf(z, " style:text-underline-style=\"%s\"", s->flags & S_UNDER ? "solid" : "none");
			if (c->has & S_STRIKE) zip_printf(z, " style:text-line-through-style=\"%s\"", s->flags & S_STRIKE ? "solid" : "none");
			zip_put(z, "/></style:style>");
		}
	}
}

/* Charts as files keep them, and where they and the pictures are: .xlsx's own kind of XML, and .ods's (a document of its own within it). */
#include "../works/plotfile.h"
#include "files.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

double between(double v, double a, double z) { return v > a ? v < z ? v : z : a; }

int px_across(const Tab *t, int c)
{
	return col_hidden(t, c) ? 0 : col_own(t, c) ? col_own(t, c) : t->defw ? t->defw : USUAL_W;
}
int px_down(const Tab *t, int r) { return row_hidden(t, r) ? 0 : r < t->nrh && t->rh[r] ? t->rh[r] : t->defh ? t->defh : USUAL_H; }

/* a place as a file writes it ('A sheet'!$B$2:$B$9), to where it is; slot: the sheet it's on when it doesn't say */
static int place_in(Book *b, const char *t, int slot, int dialect, Place *p)
{
	while (*t == ' ' || *t == '=')
		t++;
	Rect q;
	int s;
	p->slot = -1;
	if (!place_parse(b, t, GC(slot, 0), dialect, &s, &q) || s >= b->nslot || !b->tab[s])
		return 0;
	q.r1 = q.r1 - q.r0 > 100000 ? b->tab[s]->maxrow > q.r0 ? b->tab[s]->maxrow : q.r0 : q.r1;   /* (all of a column: what there is of it) */
	*p = (Place){s, q};
	return 1;
}

static void sheet_name(Text *o, const Book *b, int slot)
{
	text_add(o, "'", 1);
	for (const char *q = b->tab[slot]->name; *q; q++)
		text_add(o, *q == '\'' ? "''" : q, *q == '\'' ? 2 : 1);
	text_add(o, "'", 1);
}

static void place_text(Text *o, const Book *b, const Place *p, int ods)
{
	char n[2][16];
	cell_name(n[0], 16, p->q.r0, p->q.c0), cell_name(n[1], 16, p->q.r1, p->q.c1);
	for (int i = 0; i < 2; i++) {
		int l = (int)strcspn(n[i], "0123456789");
		if (i && p->q.r0 == p->q.r1 && p->q.c0 == p->q.c1)
			break;
		if (i)
			text_add(o, ":", 1);
		if (!i || ods)
			sheet_name(o, b, p->slot), text_add(o, ods ? "." : "!", 1);
		text_printf(o, "$%.*s$%s", l, n[i], n[i] + l);
	}
}

static int real(const Book *b, const Place *p) { return p->slot >= 0 && p->slot < b->nslot && b->tab[p->slot] != NULL; }
static int cells_of(const Place *p) { return (p->q.r1 - p->q.r0 + 1) * (p->q.c1 - p->q.c0 + 1); }

/* ---------- a chart over cells, and one as files have it ---------- */

static char *taken(char **s)
{
	char *t = *s;
	*s = NULL;
	return t;
}

/* p's as a chart of the book's: its cells are where p says they are; p's gone then */
static void chart_of(Book *b, Plot *p, int slot, int dialect, Chart *c)
{
	c->kind = p->kind, c->stack = p->stack, c->legend = p->legend, c->points = p->points, c->joined = p->joined, c->labels = p->labels != 0, c->grid = p->grid, c->hide = p->hide, c->filled = p->filled, c->fixed = p->fixed;
	memcpy(c->lim, p->lim, sizeof c->lim);
	c->title = taken(&p->title), c->xname = taken(&p->xname), c->yname = taken(&p->yname), c->zname = taken(&p->zname);
	for (int i = 0; i < p->m; i++) {
		PlotSeries *q = &p->s[i];
		Series *s = series_add(c);
		Place *const to[REFS] = {&s->name, &s->cats, &s->vals};
		for (int k = 0; k < REFS; k++)
			if (q->ref[k])
				(void)place_in(b, q->ref[k], slot, dialect, to[k]);
		s->color = q->color, s->as = q->as, s->pile = q->pile, s->second = q->second;
		if (s->name.slot < 0)
			s->text = taken(&q->name);
	}
	plot_free(p);
}

/* and the other way: what's to be written of it (plot_free) */
static Plot plot_of(const Book *b, const Chart *c, int ods)
{
	Plot p = {.kind = c->kind, .stack = c->stack, .legend = c->legend, .points = c->points, .joined = c->joined, .grid = c->grid, .hide = c->hide, .filled = c->filled, .fixed = c->fixed, .back = 0xffffffffu, .size = 9, .head = 13};
	p.labels = !c->labels ? 0 : c->kind == CH_PIE || c->kind == CH_RING ? SAY_PART : SAY_VALUE;
	memcpy(p.lim, c->lim, sizeof p.lim);
	p.title = c->title ? strdup(c->title) : NULL, p.xname = c->xname ? strdup(c->xname) : NULL, p.yname = c->yname ? strdup(c->yname) : NULL, p.zname = c->zname ? strdup(c->zname) : NULL;
	for (int i = 0; i < c->n; i++) {
		const Series *s = &c->s[i];
		const Place *const at[REFS] = {&s->name, &s->cats, &s->vals};
		PlotSeries *q = plot_series(&p);
		for (int k = 0; k < REFS; k++)
			if (real(b, at[k])) {
				Text t = {0};
				place_text(&t, b, at[k], ods), q->ref[k] = t.p;
			}
		q->as = s->as, q->pile = s->pile, q->second = s->second;
		q->color = s->color, q->name = s->text ? strdup(s->text) : NULL, q->cells = cells_of(&s->vals);
		q->dates = q->ref[REF_CATS] && book_val(b, GC(s->cats.slot, s->cats.q.c0), s->cats.q.r0).t == T_NUM;
	}
	p.n = p.m ? p.s[0].cells : 0;
	return p;
}

static int chart_in_xlsx(Book *b, const Zip *z, const char *path, int slot, const uint32_t *theme, Chart *c)
{
	Plot p = {0};
	int odd = plot_in_xml(z, path, theme, 0, &p);
	chart_of(b, &p, slot, D_XLSX, c);
	return odd;
}

void chart_out_xlsx(const Book *b, ZipOut *z, const Chart *c)
{
	Plot p = plot_of(b, c, 0);
	plot_out_xml(z, &p, NULL), plot_free(&p);
}

static int yes(const char *v) { return v && (*v == '1' || *v == 't'); }
static int anchor(const char *n) { return !strcmp(n, "twoCellAnchor") || !strcmp(n, "oneCellAnchor") || !strcmp(n, "absoluteAnchor"); }
static const char *rel_id(const Xml *x, const char *k)   /* ("r:id", whatever its prefix is here) */
{
	for (int i = 0; i < x->nat; i++)
		if (strchr(x->at[i].k, ':') && !strcmp(xml_local(x->at[i].k), k))
			return x->at[i].v;
	return NULL;
}

/* a sheet's drawing: where its charts and pictures are (rel: "xl/charts/chart3.xml" of each relation) */
void drawing_in_xlsx(Book *b, const Zip *z, const char *path, int slot, const uint32_t *theme)
{
	struct { char id[32], to[200]; } *rel = NULL;
	char name[300];
	const char *base = strrchr(path, '/');
	ZipIn f;
	Xml x;
	int k, nrel = 0, side = 0, val[2][4] = {{0}}, *to = NULL, group = 0, in_pic = 0, keeps = 0;   /* (from, to: column, how far in, row, how far down) */
	double ext[2] = {0, 0}, own[2] = {0, 0}, pos[2] = {0, 0};   /* (own: a picture's, as its shape has it) */
	Tab *t = b->tab[slot];
	snprintf(name, sizeof name, "%.*s/_rels/%s.rels", base ? (int)(base - path) : 0, path, base ? base + 1 : path);
	if (zip_entry(z, name, &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0)
		if (k == XML_START && nrel < 1 << 16 && !strcmp(xml_local(x.name), "Relationship") && xml_attr(&x, "Id") && xml_attr(&x, "Target")) {
			const char *g = xml_attr(&x, "Target"), *mode = xml_attr(&x, "TargetMode");
			if (!(nrel & (nrel - 1)) && !(rel = realloc(rel, (size_t)(nrel ? nrel * 2 : 1) * sizeof *rel)))
				abort();
			snprintf(rel[nrel].id, sizeof rel->id, "%s", xml_attr(&x, "Id"));
			if (mode && !strcmp(mode, "External"))   /* (a file of its own somewhere, an address) */
				*rel[nrel++].to = 0;
			else
				snprintf(rel[nrel++].to, sizeof rel->to, "%s%s", *g == '/' ? "" : !strncmp(g, "../", 3) ? "xl/" : "xl/drawings/", *g == '/' ? g + 1 : !strncmp(g, "../", 3) ? g + 3 : g);
		}
	xml_close(&x), zip_end(&f);
	if (zip_entry(z, path, &f) != 0) {
		free(rel);
		return;
	}
	const char *part = NULL, *id;   /* (the chart's, the picture's) */
	Chart one = {0};
	int pics = 0;
	Text tx = {0};
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (to)
				text_add(&tx, x.text, x.ntext);
			continue;
		}
		const char *n = xml_local(x.name), *a;
		int on = k == XML_START;
		if (on && anchor(n)) {
			memset(val, 0, sizeof val), ext[0] = ext[1] = own[0] = own[1] = pos[0] = pos[1] = 0, part = NULL, side = group = in_pic = pics = 0;
			chart_free(&one);
			keeps = (a = xml_attr(&x, "editAs")) && strcmp(a, "twoCell");
		} else if (!strcmp(n, "from") || !strcmp(n, "to"))
			side = on ? *n == 'f' ? 1 : 2 : 0;
		else if (side && (!strcmp(n, "col") || !strcmp(n, "colOff") || !strcmp(n, "row") || !strcmp(n, "rowOff"))) {
			if (on)
				to = &val[side - 1][(*n == 'r') * 2 + (n[3] == 'O')], tx.n = 0;
			else if (to)
				*to = (int)(n[3] == 'O' ? between(strtod(text_of(&tx), NULL) / 9525, -1e5, 1e5) : between(strtod(text_of(&tx), NULL), -1, 2e6)), to = NULL;
		} else if (!strcmp(n, "grpSp"))
			group += on ? 1 : -1, b->lost |= LOST_SHAPE;
		else if (!strcmp(n, "pic")) {
			in_pic = on && !group && !pics++;
			b->lost |= on && group ? LOST_PICTURE : 0;
		} else if (!on)
			;
		else if (!strcmp(n, "pos") && !in_pic)
			pos[0] = attr_num(&x, "x", 0) / 9525, pos[1] = attr_num(&x, "y", 0) / 9525;
		else if (!strcmp(n, "ext") && xml_attr(&x, "cx")) {
			double *v = in_pic ? own : ext;
			if (v[0] <= 0)
				v[0] = attr_num(&x, "cx", 0) / 9525, v[1] = attr_num(&x, "cy", 0) / 9525;
		} else if (!strcmp(n, "sp") || !strcmp(n, "cxnSp") || !strcmp(n, "contentPart"))
			b->lost |= LOST_SHAPE;
		else if (!strcmp(n, "hlinkClick"))
			b->lost |= LOST_LINK;
		else if (in_pic && !strcmp(n, "cNvPr") && (a = xml_attr(&x, "descr")) && *a)
			free(one.alt), one.alt = strdup(a);
		else if (in_pic && !strcmp(n, "xfrm")) {
			one.turn = fmod(fmod(attr_num(&x, "rot", 0) / 60000, 360) + 360, 360), one.turn = isfinite(one.turn) ? one.turn : 0;
			one.flip = yes(xml_attr(&x, "flipH")) | yes(xml_attr(&x, "flipV")) << 1;
		} else if (in_pic && !strcmp(n, "srcRect")) {
			static const char *const edge[] = {"l", "t", "r", "b"};
			for (int i = 0; i < 4; i++)
				one.crop[i] = between(attr_num(&x, edge[i], 0) / 100000, -1, 0.99);
		} else if ((!strcmp(n, "chart") && (id = rel_id(&x, "id"))) || (in_pic && !strcmp(n, "blip") && (id = rel_id(&x, "embed"))))
			for (int j = 0; j < nrel; j++)
				if (!strcmp(rel[j].id, id))
					part = rel[j].to;
		if (on || !anchor(n))
			continue;
		if (pics && !group && !(one.pic = part ? pic_in(b, z, part) : NULL))
			b->lost |= LOST_PICTURE;
		if (!part || (pics && !one.pic))
			continue;
		int odd = 0;
		Chart *c = chart_add(t);
		if (pics)
			*c = one, one = (Chart){0};
		else
			odd = chart_in_xlsx(b, z, part, slot, theme, c);
		if (odd < 0 || (!c->n && !c->pic) || val[0][0] < 0 || val[0][0] >= COLS || val[0][2] < 0 || val[0][2] >= ROWS) {
			b->lost |= c->pic ? LOST_PICTURE : LOST_CHART;
			chart_drop(t, t->nchart - 1);
			continue;
		}
		b->lost |= odd ? LOST_CHART : 0;
		c->c = val[0][0], c->x = val[0][1], c->r = val[0][2], c->y = val[0][3];
		double w = -c->x, h = -c->y;
		if (val[1][0] || val[1][2]) {
			for (int i = c->c; i < val[1][0] && i < COLS && w < 5000; i++)
				w += px_across(t, i);
			for (int i = c->r; i < val[1][2] && i < ROWS && h < 5000; i++)
				h += px_down(t, i);
			w += val[1][1], h += val[1][3];
		} else
			w = ext[0], h = ext[1];
		double x0 = c->x, y0 = c->y;
		if (n[0] == 'a')   /* (from the sheet's corner) */
			c->r = c->c = 0, x0 = pos[0], y0 = pos[1];
		if (c->pic && aside(c)) {   /* (its cells are those it's over lying down) */
			double v = w;
			x0 += (w - h) / 2, y0 += (h - w) / 2, w = h, h = v;
		}
		if (c->pic && own[0] >= 1 && own[1] >= 1 && (keeps || !val[1][2] || w < 1 || h < 1))   /* (not the cells' business: exactly so big, about the same middle when it's turned) */
			x0 += aside(c) ? (w - own[0]) / 2 : 0, y0 += aside(c) ? (h - own[1]) / 2 : 0, w = own[0], h = own[1];
		double least = c->pic ? 4 : 40;
		c->w = (int)between(w + (c->pic ? 0.5 : 0), least, 6000), c->h = (int)between(h + (c->pic ? 0.5 : 0), least, 6000);
		if (c->pic || n[0] == 'a')
			settle(t, c, x0, y0);
	}
	xml_close(&x), zip_end(&f), free(tx.p), free(rel), chart_free(&one);
}

static void place_out(ZipOut *z, const Tab *t, const Chart *c)
{
	Chart q = {.r = c->r, .c = c->c, .x = c->x, .y = c->y};
	int w = c->w, h = c->h;
	if (c->pic && aside(c))
		w = c->h, h = c->w, settle(t, &q, c->x + (c->w - w) / 2.0, c->y + (c->h - h) / 2.0);
	zip_printf(z, "<xdr:oneCellAnchor><xdr:from><xdr:col>%d</xdr:col><xdr:colOff>%d</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%d</xdr:rowOff></xdr:from><xdr:ext cx=\"%d\" cy=\"%d\"/>", q.c, q.x * 9525, q.r, q.y * 9525, w * 9525, h * 9525);
}

void drawing_out_xlsx(ZipOut *z, const Tab *t)   /* (the relations of what's on it are rId1, rId2...) */
{
	zip_put(z, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">");
	for (int i = 0; i < t->nchart; i++) {
		const Chart *c = &t->chart[i];
		place_out(z, t, c);
		if (c->pic) {
			static const char *const edge[] = {"l", "t", "r", "b"};
			zip_printf(z, "<xdr:pic><xdr:nvPicPr><xdr:cNvPr id=\"%d\" name=\"Picture %d\"", i + 2, i + 1);
			if (c->alt)
				zip_put(z, " descr=\""), zip_text(z, c->alt, strlen(c->alt)), zip_put(z, "\"");
			zip_printf(z, "/><xdr:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></xdr:cNvPicPr></xdr:nvPicPr><xdr:blipFill><a:blip xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" r:embed=\"rId%d\"/><a:srcRect", i + 1);
			for (int k = 0; k < 4; k++)
				if (fabs(c->crop[k]) > 1e-5)
					zip_printf(z, " %s=\"%ld\"", edge[k], lround(c->crop[k] * 100000));
			zip_put(z, "/><a:stretch><a:fillRect/></a:stretch></xdr:blipFill><xdr:spPr><a:xfrm");
			if (c->turn > 0)
				zip_printf(z, " rot=\"%ld\"", lround(c->turn * 60000));
			zip_printf(z, "%s%s><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></xdr:spPr></xdr:pic><xdr:clientData/></xdr:oneCellAnchor>",
			           c->flip & 1 ? " flipH=\"1\"" : "", c->flip & 2 ? " flipV=\"1\"" : "", c->w * 9525, c->h * 9525);
			continue;
		}
		zip_printf(z, "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%d\" name=\"Chart %d\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/></xdr:xfrm><a:graphic>"
		              "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/chart\"><c:chart xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
		              "r:id=\"rId%d\"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:oneCellAnchor>", i + 2, i + 1, i + 1);
	}
	zip_put(z, "</xdr:wsDr>");
}

int charts_in(const Tab *t)
{
	int n = 0;
	for (int i = 0; i < t->nchart; i++)
		n += !t->chart[i].pic;
	return n;
}

/* ---------- .ods ---------- */

int chart_in_ods(Book *b, const Zip *z, const char *dir, int slot, Chart *c)
{
	char path[300], *r;
	Plot p = {0};
	snprintf(path, sizeof path, "%.280s/content.xml", dir);
	int odd = plot_in_odf(z, path, 0, &p);
	for (int i = 0; i < p.m; i++)   /* (a place as formulas have it: in brackets) */
		for (int k = 0; k < REFS; k++)
			if (p.s[i].ref[k] && (r = malloc(strlen(p.s[i].ref[k]) + 3)))
				sprintf(r, "[%s]", p.s[i].ref[k]), free(p.s[i].ref[k]), p.s[i].ref[k] = r;
	chart_of(b, &p, slot, D_ODF, c);
	return odd;
}

void chart_out_ods(const Book *b, ZipOut *z, const Chart *c, const char *ns)
{
	Plot p = plot_of(b, c, 1);
	plot_out_odf(z, &p, ns, c->w / 96.0, c->h / 96.0), plot_free(&p);
}

/* the ranges it reads, for .ods's link to them */
void chart_ranges_ods(const Book *b, ZipOut *z, const Chart *c)
{
	Text t = {0};
	for (int i = 0; i < c->n; i++)
		for (int k = 0; k < REFS; k++) {
			const Place *p = k == REF_NAME ? &c->s[i].name : k == REF_CATS ? &c->s[i].cats : &c->s[i].vals;
			if (!real(b, p) || (k == REF_CATS && i))
				continue;
			if (t.n)
				text_add(&t, " ", 1);
			place_text(&t, b, p, 1);
		}
	zip_text(z, text_of(&t), t.n), free(t.p);
}

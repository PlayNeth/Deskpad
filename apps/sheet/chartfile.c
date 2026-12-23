/* Charts as files keep them: .xlsx's own kind of XML, and .ods's (a document of its own within it). */
#include "../works/plotfile.h"
#include "files.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
	c->kind = p->kind, c->stack = p->stack, c->legend = p->legend, c->points = p->points, c->joined = p->joined, c->labels = p->labels != 0, c->grid = p->grid, c->hide = p->hide, c->fixed = p->fixed;
	memcpy(c->lim, p->lim, sizeof c->lim);
	c->title = taken(&p->title), c->xname = taken(&p->xname), c->yname = taken(&p->yname);
	for (int i = 0; i < p->m; i++) {
		PlotSeries *q = &p->s[i];
		Series *s = series_add(c);
		Place *const to[REFS] = {&s->name, &s->cats, &s->vals};
		for (int k = 0; k < REFS; k++)
			if (q->ref[k])
				(void)place_in(b, q->ref[k], slot, dialect, to[k]);
		s->color = q->color;
		if (s->name.slot < 0)
			s->text = taken(&q->name);
	}
	plot_free(p);
}

/* and the other way: what's to be written of it (plot_free) */
static Plot plot_of(const Book *b, const Chart *c, int ods)
{
	Plot p = {.kind = c->kind, .stack = c->stack, .legend = c->legend, .points = c->points, .joined = c->joined, .grid = c->grid, .hide = c->hide, .fixed = c->fixed, .back = 0xffffffffu, .size = 9, .head = 13};
	p.labels = !c->labels ? 0 : c->kind == CH_PIE || c->kind == CH_RING ? SAY_PART : SAY_VALUE;
	memcpy(p.lim, c->lim, sizeof p.lim);
	p.title = c->title ? strdup(c->title) : NULL, p.xname = c->xname ? strdup(c->xname) : NULL, p.yname = c->yname ? strdup(c->yname) : NULL;
	for (int i = 0; i < c->n; i++) {
		const Series *s = &c->s[i];
		const Place *const at[REFS] = {&s->name, &s->cats, &s->vals};
		PlotSeries *q = plot_series(&p);
		for (int k = 0; k < REFS; k++)
			if (real(b, at[k])) {
				Text t = {0};
				place_text(&t, b, at[k], ods), q->ref[k] = t.p;
			}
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
	plot_out_xml(z, &p), plot_free(&p);
}

/* a sheet's drawing: where its charts are (rel: "xl/charts/chart3.xml" of each relation) */
void drawing_in_xlsx(Book *b, const Zip *z, const char *path, int slot, const uint32_t *theme)
{
	struct { char id[32], to[128]; } rel[256];
	char name[300];
	const char *base = strrchr(path, '/');
	ZipIn f;
	Xml x;
	int k, nrel = 0, side = 0, val[2][4] = {{0}}, *to = NULL;   /* (from, to: column, how far in, row, how far down) */
	double ext[2] = {0, 0};
	Tab *t = b->tab[slot];
	snprintf(name, sizeof name, "%.*s/_rels/%s.rels", base ? (int)(base - path) : 0, path, base ? base + 1 : path);
	if (zip_entry(z, name, &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0)
		if (k == XML_START && nrel < 256 && !strcmp(xml_local(x.name), "Relationship") && xml_attr(&x, "Id") && xml_attr(&x, "Target")) {
			const char *g = xml_attr(&x, "Target");
			snprintf(rel[nrel].id, sizeof rel->id, "%s", xml_attr(&x, "Id"));
			snprintf(rel[nrel++].to, sizeof rel->to, "%s%s", *g == '/' ? "" : !strncmp(g, "../", 3) ? "xl/" : "xl/drawings/", *g == '/' ? g + 1 : !strncmp(g, "../", 3) ? g + 3 : g);
		}
	xml_close(&x), zip_end(&f);
	if (zip_entry(z, path, &f) != 0)
		return;
	char chart[128] = "";
	Text tx = {0};
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (to)
				text_add(&tx, x.text, x.ntext);
			continue;
		}
		const char *n = xml_local(x.name);
		int on = k == XML_START;
		if (on && strstr(n, "CellAnchor"))
			memset(val, 0, sizeof val), ext[0] = ext[1] = 0, *chart = 0, side = 0;
		else if (!strcmp(n, "from") || !strcmp(n, "to"))
			side = on ? *n == 'f' ? 1 : 2 : 0;
		else if (side && (!strcmp(n, "col") || !strcmp(n, "colOff") || !strcmp(n, "row") || !strcmp(n, "rowOff"))) {
			if (on)
				to = &val[side - 1][(*n == 'r') * 2 + (n[3] == 'O')], tx.n = 0;
			else if (to) {
				double v = strtod(text_of(&tx), NULL);
				*to = (int)(n[3] == 'O' ? v / 9525 : v), to = NULL;
			}
		} else if (on && !strcmp(n, "ext") && xml_attr(&x, "cx") && ext[0] <= 0)
			ext[0] = attr_num(&x, "cx", 0) / 9525, ext[1] = attr_num(&x, "cy", 0) / 9525;
		else if (on && (!strcmp(n, "pic") || !strcmp(n, "sp") || !strcmp(n, "grpSp") || !strcmp(n, "cxnSp")))
			b->lost |= LOST_PICTURE;
		else if (on && !strcmp(n, "chart"))
			for (int i = 0; i < x.nat; i++)
				if (!strcmp(xml_local(x.at[i].k), "id"))
					for (int j = 0; j < nrel; j++)
						if (!strcmp(rel[j].id, x.at[i].v))
							memcpy(chart, rel[j].to, sizeof chart);
		if (!on && strstr(n, "CellAnchor") && *chart) {
			Chart *c = chart_add(t);
			int odd = chart_in_xlsx(b, z, chart, slot, theme, c);
			if (odd < 0 || !c->n || val[0][0] < 0 || val[0][0] >= COLS || val[0][2] < 0 || val[0][2] >= ROWS) {
				chart_drop(t, t->nchart - 1);
				b->lost |= LOST_CHART;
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
			c->w = w < 40 ? 40 : w > 6000 ? 6000 : (int)w, c->h = h < 40 ? 40 : h > 6000 ? 6000 : (int)h;
		}
	}
	xml_close(&x), zip_end(&f), free(tx.p);
}

void drawing_out_xlsx(ZipOut *z, const Tab *t)   /* (its charts' relations are rId1, rId2...) */
{
	zip_put(z, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">");
	for (int i = 0; i < t->nchart; i++) {
		const Chart *c = &t->chart[i];
		zip_printf(z, "<xdr:oneCellAnchor><xdr:from><xdr:col>%d</xdr:col><xdr:colOff>%d</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%d</xdr:rowOff></xdr:from><xdr:ext cx=\"%d\" cy=\"%d\"/>", c->c, c->x * 9525, c->r, c->y * 9525, c->w * 9525, c->h * 9525);
		zip_printf(z, "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%d\" name=\"Chart %d\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/></xdr:xfrm><a:graphic>"
		              "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/chart\"><c:chart xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
		              "r:id=\"rId%d\"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:oneCellAnchor>", i + 2, i + 1, i + 1);
	}
	zip_put(z, "</xdr:wsDr>");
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

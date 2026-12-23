/* Charts as files keep them: .xlsx's own kind of XML, and .ods's (a document of its own within it). */
#include "files.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t usual[] = {0x3a6ea5, 0xd9762b, 0x5b9a4b, 0xc9a227, 0x8a5aa8, 0xb8413b, 0x3c9ea0, 0x7a7a7a, 0x8fb4dc, 0xf0b27a, 0xa3cf97, 0xe6cf73};
uint32_t chart_color(const Series *s, int i) { return s && s->color ? s->color & 0xffffff : usual[i % 12]; }

int px_across(const Tab *t, int c)
{
	int w = c < t->ncw && t->cw[c] ? t->cw[c] : t->defw ? t->defw : USUAL_W;
	return w == 1 ? 0 : w;
}
int px_down(const Tab *t, int r) { return row_hidden(t, r) ? 0 : r < t->nrh && t->rh[r] ? t->rh[r] : t->defh ? t->defh : USUAL_H; }

/* a place as a file writes it ('A sheet'!$B$2:$B$9), to where it is; slot: the sheet it's on when it doesn't say */
static int place_in(Book *b, const char *t, int slot, int dialect, Place *p)
{
	while (*t == ' ' || *t == '=')
		t++;
	int64_t f = formula_compile(b, t, 0, GC(slot, 0), dialect);
	const Formula *g = f < 0 ? NULL : &b->f[f];
	p->slot = -1;
	if (!g || g->n < 1 || g->n > 2 || (g->code[0].op != O_REF && g->code[0].op != O_RANGE) || g->code[0].fl & DEAD)
		return 0;
	const Op *a = &g->code[0], *z = &g->code[g->n - 1];
	Rect q = {a->a, a->b, z->a, z->b};
	int s = a->n ? a->n - 1 : slot;
	if (s >= b->nslot || !b->tab[s] || q.r0 < 0 || q.c0 < 0 || q.r1 < q.r0 || q.c1 < q.c0)
		return 0;
	q.r1 = q.r1 - q.r0 > 100000 ? b->tab[s]->maxrow > q.r0 ? b->tab[s]->maxrow : q.r0 : q.r1;   /* (all of a column: what there is of it) */
	*p = (Place){s, q};
	return 1;
}

static void sheet_name(ZipOut *z, const Book *b, int slot)
{
	zip_put(z, "'");
	for (const char *q = b->tab[slot]->name; *q; q++)
		zip_text(z, *q == '\'' ? "''" : q, *q == '\'' ? 2 : 1);
	zip_put(z, "'");
}

static void place_out(ZipOut *z, const Book *b, const Place *p, int ods)
{
	char n[2][16];
	cell_name(n[0], 16, p->q.r0, p->q.c0), cell_name(n[1], 16, p->q.r1, p->q.c1);
	for (int i = 0; i < 2; i++) {
		size_t l = strcspn(n[i], "0123456789");
		if (i && p->q.r0 == p->q.r1 && p->q.c0 == p->q.c1)
			break;
		if (i)
			zip_put(z, ":");
		if (!i || ods)
			sheet_name(z, b, p->slot), zip_put(z, ods ? "." : "!");
		zip_printf(z, "$%.*s$%s", (int)l, n[i], n[i] + l);
	}
}

static int real(const Book *b, const Place *p) { return p->slot >= 0 && p->slot < b->nslot && b->tab[p->slot] != NULL; }

/* ---------- .xlsx ---------- */

static const struct { const char *n; int kind, odd; } plots[] = {{"barChart", CH_COLUMN, 0}, {"bar3DChart", CH_COLUMN, 0}, {"lineChart", CH_LINE, 0}, {"line3DChart", CH_LINE, 0}, {"areaChart", CH_AREA, 0}, {"area3DChart", CH_AREA, 0},
	{"pieChart", CH_PIE, 0}, {"pie3DChart", CH_PIE, 0}, {"ofPieChart", CH_PIE, 1}, {"doughnutChart", CH_RING, 0}, {"scatterChart", CH_SCATTER, 0}, {"bubbleChart", CH_SCATTER, 1}, {"radarChart", CH_LINE, 1}, {"stockChart", CH_LINE, 1},
	{"surfaceChart", CH_AREA, 1}, {"surface3DChart", CH_AREA, 1}};

static int chart_in_xlsx(Book *b, const Zip *z, const char *path, int slot, const uint32_t *theme, Chart *c)
{
	ZipIn f;
	Xml x;
	Text t = {0};
	enum { NO, NAME, CATS, VALS } what = NO;
	int k, kinds = 0, axis = 0, title = 0, text = 0, form = 0, labels = 0, lit = 0, odd = 0, marker = 0;   /* (axis: 1 across, 2 up; lit: within a series' own colour) */
	Series *s = NULL;
	if (zip_entry(z, path, &f) != 0)
		return -1;
	c->legend = CH_NO_LEGEND, c->grid = 0;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (text || form)
				text_add(&t, x.text, x.ntext);
			continue;
		}
		const char *n = xml_local(x.name), *v = k == XML_START ? xml_attr(&x, "val") : NULL;
		int on = k == XML_START, yes = v && (*v == '1' || *v == 't');
		for (size_t i = 0; i < sizeof plots / sizeof *plots; i++)
			if (on && !strcmp(n, plots[i].n)) {
				if (!kinds++)
					c->kind = plots[i].kind;
				else if (c->kind != plots[i].kind)   /* (two kinds in one: all of it as the first) */
					odd = 1;
				odd |= plots[i].odd;
			}
		if (!strcmp(n, "title"))
			title = on ? axis ? axis + 1 : 1 : 0, t.n = on ? 0 : t.n;
		if (!strcmp(n, "ser")) {
			s = on ? series_add(c) : NULL, lit = 0;
			continue;
		}
		if (!strcmp(n, "catAx") || !strcmp(n, "dateAx") || !strcmp(n, "valAx"))
			axis = !on ? 0 : *n != 'v' ? 1 : c->kind == CH_SCATTER && !axis ? 3 : 2;   /* (3: which it is, its place says) */
		else if (axis == 3 && !strcmp(n, "axPos") && v)
			axis = *v == 'b' || *v == 't' ? 1 : 2;
		else if (on && axis == 2 && !strcmp(n, "majorGridlines"))
			c->grid = 1;
		else if (!strcmp(n, "tx") && s && !labels)
			what = on ? NAME : NO;
		else if (!strcmp(n, "cat") || !strcmp(n, "xVal"))
			what = on ? CATS : NO;
		else if (!strcmp(n, "val") || !strcmp(n, "yVal"))
			what = on ? VALS : NO;
		else if (!strcmp(n, "dLbls"))
			labels = on;
		else if (labels && yes && (!strcmp(n, "showVal") || !strcmp(n, "showPercent")))
			c->labels = 1;
		else if (!strcmp(n, "barDir") && v && !strcmp(v, "bar"))
			c->kind = c->kind == CH_COLUMN ? CH_BAR : c->kind;
		else if (!strcmp(n, "grouping") && v)
			c->stack = !strcmp(v, "stacked") ? CH_STACKED : !strcmp(v, "percentStacked") ? CH_FULL : CH_SIDE;
		else if (!strcmp(n, "marker"))
			marker = on;
		else if (marker && !strcmp(n, "symbol") && v && strcmp(v, "none"))
			c->points = 1;
		else if (!strcmp(n, "legend") && on)
			c->legend = CH_RIGHT;
		else if (!strcmp(n, "legendPos") && v)
			c->legend = *v == 'b' ? CH_BELOW : *v == 't' && !v[1] ? CH_ABOVE : CH_RIGHT;
		else if (!strcmp(n, "spPr") && s && !marker && !labels)
			lit = on;
		else if (lit && on && s && !s->color && !strcmp(n, "srgbClr") && v)
			s->color = 0xff000000u | ((uint32_t)strtoul(v, NULL, 16) & 0xffffff);
		else if (lit && on && s && !s->color && !strcmp(n, "schemeClr") && v && !strncmp(v, "accent", 6) && v[6] >= '1' && v[6] <= '6')
			s->color = 0xff000000u | theme[4 + v[6] - '1'];
		else if (!strcmp(n, "dPt"))   /* (one point's own colour: not kept) */
			lit = 0;
		else if (!strcmp(n, "f")) {
			form = on;
			if (on)
				t.n = 0;
			else if (s && what && t.n)
				(void)place_in(b, t.p, slot, D_XLSX, what == NAME ? &s->name : what == CATS ? &s->cats : &s->vals);
			t.n = 0;
		} else if (title && !strcmp(n, "t"))
			text = on;
		else if (title && !on && !strcmp(n, "p") && t.n)
			text_add(&t, " ", 1);
		else if (s && what == NAME && !strcmp(n, "v")) {   /* (its name written there; one from a cell is that) */
			text = on;
			if (!on && t.n && s->name.slot < 0)
				free(s->text), s->text = strdup(t.p);
			t.n = 0;
		}
		if (!on && !strcmp(n, "title") && t.n) {
			while (t.n && t.p[t.n - 1] == ' ')
				t.p[--t.n] = 0;
			char **to = axis == 0 ? &c->title : axis == 1 ? &c->xname : &c->yname;
			free(*to), *to = strdup(t.p), t.n = 0;
		}
	}
	int bad = k < 0 || f.bad || !kinds;
	xml_close(&x), zip_end(&f), free(t.p);
	if (c->kind == CH_SCATTER)
		c->stack = 0;
	return bad ? -1 : odd;
}

static void rich(ZipOut *z, const char *t, int size, int turned)
{
	zip_printf(z, "<c:title><c:tx><c:rich><a:bodyPr%s/><a:p><a:pPr><a:defRPr sz=\"%d\" b=\"1\"/></a:pPr><a:r><a:rPr sz=\"%d\" b=\"1\"/><a:t>", turned ? " rot=\"-5400000\" vert=\"horz\"" : "", size, size);
	zip_text(z, t, strlen(t));
	zip_put(z, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
}

static void color_out(ZipOut *z, uint32_t c, int line)
{
	zip_printf(z, line ? "<c:spPr><a:ln w=\"28575\" cap=\"rnd\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill><a:round/></a:ln></c:spPr>" : "<c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></c:spPr>", c & 0xffffff);
}

void chart_out_xlsx(const Book *b, ZipOut *z, const Chart *c)
{
	static const char *const group[] = {"clustered", "stacked", "percentStacked"}, *const plot[] = {"barChart", "barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart"};
	int bars = c->kind == CH_COLUMN || c->kind == CH_BAR, round = c->kind == CH_PIE || c->kind == CH_RING, xy = c->kind == CH_SCATTER;
	zip_put(z, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
	           "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><c:roundedCorners val=\"0\"/><c:chart>");
	if (c->title && *c->title)
		rich(z, c->title, 1300, 0);
	zip_printf(z, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/><c:%s>", !c->title || !*c->title, plot[c->kind]);
	if (bars)
		zip_printf(z, "<c:barDir val=\"%s\"/>", c->kind == CH_BAR ? "bar" : "col");
	if (xy)
		zip_put(z, "<c:scatterStyle val=\"lineMarker\"/>");
	else if (!round)
		zip_printf(z, "<c:grouping val=\"%s\"/>", c->stack ? group[c->stack] : bars ? "clustered" : "standard");
	zip_printf(z, "<c:varyColors val=\"%d\"/>", round);
	for (int i = 0; i < c->n; i++) {
		const Series *s = &c->s[i];
		zip_printf(z, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", i, i);
		if (real(b, &s->name))
			zip_put(z, "<c:tx><c:strRef><c:f>"), place_out(z, b, &s->name, 0), zip_put(z, "</c:f></c:strRef></c:tx>");
		else if (s->text)
			zip_put(z, "<c:tx><c:v>"), zip_text(z, s->text, strlen(s->text)), zip_put(z, "</c:v></c:tx>");
		if (xy)
			zip_put(z, "<c:spPr><a:ln w=\"19050\"><a:noFill/></a:ln></c:spPr>");
		else if (!round)
			color_out(z, chart_color(s, i), c->kind == CH_LINE);
		if (bars)
			zip_put(z, "<c:invertIfNegative val=\"0\"/>");
		if (xy || (c->kind == CH_LINE && c->points)) {
			zip_put(z, "<c:marker><c:symbol val=\"circle\"/><c:size val=\"6\"/>"), color_out(z, chart_color(s, i), 0), zip_put(z, "</c:marker>");
		} else if (c->kind == CH_LINE)
			zip_put(z, "<c:marker><c:symbol val=\"none\"/></c:marker>");
		for (int j = 0; round && !i && j < (s->vals.q.r1 - s->vals.q.r0 + 1) * (s->vals.q.c1 - s->vals.q.c0 + 1) && j < 60; j++) {
			zip_printf(z, "<c:dPt><c:idx val=\"%d\"/><c:bubble3D val=\"0\"/>", j);
			color_out(z, chart_color(NULL, j), 0), zip_put(z, "</c:dPt>");
		}
		if (c->labels)
			zip_printf(z, "<c:dLbls><c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", !round, round);
		if (real(b, &s->cats)) {
			Val v = book_val(b, GC(s->cats.slot, s->cats.q.c0), s->cats.q.r0);
			const char *ref = v.t == T_NUM ? "numRef" : "strRef", *as = xy ? "xVal" : "cat";
			zip_printf(z, "<c:%s><c:%s><c:f>", as, ref), place_out(z, b, &s->cats, 0), zip_printf(z, "</c:f></c:%s></c:%s>", ref, as);
		}
		if (real(b, &s->vals))
			zip_printf(z, "<c:%s><c:numRef><c:f>", xy ? "yVal" : "val"), place_out(z, b, &s->vals, 0), zip_printf(z, "</c:f></c:numRef></c:%s>", xy ? "yVal" : "val");
		if (c->kind == CH_LINE || xy)
			zip_put(z, "<c:smooth val=\"0\"/>");
		zip_put(z, "</c:ser>");
	}
	if (bars)
		zip_printf(z, "<c:gapWidth val=\"%d\"/>%s", 43 * (c->stack || !c->n ? 1 : c->n), c->stack ? "<c:overlap val=\"100\"/>" : "");
	if (c->kind == CH_LINE)
		zip_put(z, "<c:marker val=\"1\"/>");
	if (round)
		zip_put(z, c->kind == CH_RING ? "<c:firstSliceAng val=\"0\"/><c:holeSize val=\"55\"/>" : "<c:firstSliceAng val=\"0\"/>");
	else
		zip_put(z, "<c:axId val=\"1001\"/><c:axId val=\"1002\"/>");
	zip_printf(z, "</c:%s>", plot[c->kind]);
	for (int i = 0; i < 2 && !round; i++) {   /* (what they're of; how much) */
		const char *t = i ? c->yname : c->xname;
		int foot = (c->kind == CH_BAR) == i;
		zip_printf(z, "<c:%s><c:axId val=\"%d\"/><c:scaling><c:orientation val=\"%s\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>", i || xy ? "valAx" : "catAx", 1001 + i, c->kind == CH_BAR && !i ? "maxMin" : "minMax", foot ? "b" : "l");
		if (c->grid && (i || xy))
			zip_put(z, "<c:majorGridlines><c:spPr><a:ln w=\"6350\"><a:solidFill><a:srgbClr val=\"D6D6D6\"/></a:solidFill></a:ln></c:spPr></c:majorGridlines>");
		if (t && *t)
			rich(z, t, 900, !foot);
		zip_printf(z, "<c:numFmt formatCode=\"%s\" sourceLinked=\"%d\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"%s\"/><c:crossAx val=\"%d\"/><c:crosses val=\"%s\"/>", c->stack == CH_FULL && i ? "0%" : "General",
		           !(c->stack == CH_FULL && i), i || xy ? "nextTo" : "low", 1002 - i, c->kind == CH_BAR && i ? "max" : "autoZero");
		if (!i && !xy)
			zip_put(z, "<c:auto val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl val=\"0\"/>");
		else if (i)
			zip_printf(z, "<c:crossBetween val=\"%s\"/>", c->kind == CH_AREA || xy ? "midCat" : "between");
		zip_printf(z, "</c:%s>", i || xy ? "valAx" : "catAx");
	}
	zip_put(z, "</c:plotArea>");
	if (c->legend)
		zip_printf(z, "<c:legend><c:legendPos val=\"%s\"/><c:overlay val=\"0\"/></c:legend>", c->legend == CH_BELOW ? "b" : c->legend == CH_ABOVE ? "t" : "r");
	zip_put(z, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart></c:chartSpace>");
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

static const char *const classes[CH_KINDS] = {"chart:bar", "chart:bar", "chart:line", "chart:area", "chart:circle", "chart:ring", "chart:scatter"};

int chart_in_ods(Book *b, const Zip *z, const char *dir, int slot, Chart *c)
{
	typedef struct { char name[64]; int upright, stacked, full, points, labels; uint32_t fill, line; } Look;
	char path[300];
	ZipIn f;
	Xml x;
	Look *look = NULL;
	Text t = {0};
	Place cats = {.slot = -1};
	int k, n = 0, dim = -1, title = 0, text = 0, odd = 0, any = 0;
	Series *s = NULL;
	snprintf(path, sizeof path, "%.280s/content.xml", dir);
	if (zip_entry(z, path, &f) != 0)
		return -1;
	c->legend = CH_NO_LEGEND, c->grid = 0;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (text)
				text_add(&t, x.text, x.ntext);
			continue;
		}
		const char *g = x.name, *a;
		int on = k == XML_START;
		Place p;
		char r[700];
		const Look *l = NULL;
		if (on && (a = xml_attr(&x, "chart:style-name")))
			for (int i = 0; i < n; i++)
				l = !strcmp(look[i].name, a) ? &look[i] : l;
#define AT(key, to) ((a = xml_attr(&x, key)) && (snprintf(r, sizeof r, "[%.690s]", a), place_in(b, r, slot, D_ODF, &p)) ? (void)((to) = p) : (void)0)
		if (on && !strcmp(g, "style:style") && (a = xml_attr(&x, "style:name"))) {
			if (!(look = realloc(look, (size_t)(n + 1) * sizeof *look)))
				abort();
			look[n] = (Look){.points = -1};
			snprintf(look[n++].name, sizeof look->name, "%s", a);
		} else if (on && n && !strcmp(g, "style:chart-properties")) {
			Look *q = &look[n - 1];
			q->upright = (a = xml_attr(&x, "chart:vertical")) && *a == 't';
			q->stacked = (a = xml_attr(&x, "chart:stacked")) && *a == 't';
			q->full = (a = xml_attr(&x, "chart:percentage")) && *a == 't';
			if ((a = xml_attr(&x, "chart:symbol-type")))
				q->points = strcmp(a, "none") != 0;
			q->labels = (a = xml_attr(&x, "chart:data-label-number")) && strcmp(a, "none");
		} else if (on && n && !strcmp(g, "style:graphic-properties")) {
			if ((a = xml_attr(&x, "draw:fill-color")) && *a == '#')
				look[n - 1].fill = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
			if ((a = xml_attr(&x, "svg:stroke-color")) && *a == '#')
				look[n - 1].line = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
		} else if (on && !strcmp(g, "chart:chart") && (a = xml_attr(&x, "chart:class"))) {
			int i = 0;
			while (i < CH_KINDS && strcmp(classes[i], a))
				i++;
			odd |= i == CH_KINDS, c->kind = i == CH_KINDS ? CH_LINE : i, any = 1;
		} else if (on && !strcmp(g, "chart:legend"))
			c->legend = !(a = xml_attr(&x, "chart:legend-position")) ? CH_RIGHT : !strcmp(a, "bottom") ? CH_BELOW : !strcmp(a, "top") ? CH_ABOVE : CH_RIGHT;
		else if (on && !strcmp(g, "chart:plot-area") && l) {
			c->kind = c->kind == CH_COLUMN && l->upright ? CH_BAR : c->kind;
			c->stack = l->full ? CH_FULL : l->stacked ? CH_STACKED : CH_SIDE;
			c->points = l->points > 0;
		} else if (!strcmp(g, "chart:axis"))
			dim = !on ? -1 : (a = xml_attr(&x, "chart:dimension")) && *a == 'y';
		else if (on && !strcmp(g, "chart:grid") && dim == 1)
			c->grid = 1;
		else if (on && !strcmp(g, "chart:categories"))
			AT("table:cell-range-address", cats);
		else if (!strcmp(g, "chart:series")) {
			s = on ? series_add(c) : NULL;
			if (!on)
				continue;
			AT("chart:values-cell-range-address", s->vals);
			AT("chart:label-cell-address", s->name);
			if ((a = xml_attr(&x, "chart:class")) && strcmp(a, classes[c->kind]) && !(c->kind == CH_RING && !strcmp(a, classes[CH_PIE])))
				odd = 1;
			if (l) {
				s->color = c->kind == CH_LINE || c->kind == CH_SCATTER ? l->line : l->fill;
				c->labels |= l->labels;
				c->points |= l->points > 0;
			}
		} else if (on && s && !strcmp(g, "chart:domain"))
			AT("table:cell-range-address", s->cats);
		else if (!strcmp(g, "chart:title"))
			title = on, t.n = on ? 0 : t.n;
		else if (title && !strcmp(g, "text:p"))
			text = on;
		if (!on && !strcmp(g, "chart:title") && t.n) {
			char **to = dim < 0 ? &c->title : dim ? &c->yname : &c->xname;
			free(*to), *to = strdup(t.p), t.n = 0;
		}
		if (on && !strcmp(g, "table:table"))   /* (its own copy of the cells: not needed) */
			break;
	}
	int bad = k < 0 || f.bad || !any;
	xml_close(&x), zip_end(&f), free(t.p), free(look);
	for (int i = 0; i < c->n; i++) {
		if (c->kind != CH_SCATTER)
			c->s[i].cats = cats;
		else if (i && c->s[i].cats.slot < 0)
			c->s[i].cats = c->s[i - 1].cats;
	}
	return bad ? -1 : odd;
}

void chart_out_ods(const Book *b, ZipOut *z, const Chart *c, const char *ns)
{
	int round = c->kind == CH_PIE || c->kind == CH_RING, xy = c->kind == CH_SCATTER;
	zip_printf(z, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content %s xmlns:chart=\"urn:oasis:names:tc:opendocument:xmlns:chart:1.0\" xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><office:automatic-styles>", ns);
	zip_put(z, "<style:style style:name=\"box\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#aaaaaa\" draw:fill=\"solid\" draw:fill-color=\"#ffffff\"/></style:style>");
	zip_printf(z, "<style:style style:name=\"plot\" style:family=\"chart\"><style:chart-properties chart:include-hidden-cells=\"false\" chart:auto-position=\"true\" chart:auto-size=\"true\" chart:angle-offset=\"90\" chart:vertical=\"%s\" chart:stacked=\"%s\" chart:percentage=\"%s\"%s/></style:style>",
	           c->kind == CH_BAR ? "true" : "false", c->stack == CH_STACKED ? "true" : "false", c->stack == CH_FULL ? "true" : "false", c->kind == CH_LINE ? c->points ? " chart:symbol-type=\"automatic\"" : " chart:symbol-type=\"none\"" : "");
	zip_put(z, "<style:style style:name=\"head\" style:family=\"chart\"><style:text-properties fo:font-size=\"13pt\" fo:font-weight=\"bold\"/></style:style><style:style style:name=\"side\" style:family=\"chart\">"
	           "<style:chart-properties style:rotation-angle=\"90\"/><style:text-properties fo:font-size=\"9pt\" fo:font-weight=\"bold\"/></style:style><style:style style:name=\"foot\" style:family=\"chart\"><style:text-properties fo:font-size=\"9pt\" fo:font-weight=\"bold\"/></style:style>");
	zip_printf(z, "<style:style style:name=\"ax\" style:family=\"chart\"><style:chart-properties chart:display-label=\"true\" chart:axis-label-position=\"outside-start\"%s/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties fo:font-size=\"9pt\"/></style:style>", c->kind == CH_BAR ? " chart:reverse-direction=\"true\"" : "");
	zip_printf(z, "<style:style style:name=\"ay\" style:family=\"chart\"><style:chart-properties chart:display-label=\"true\"%s/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties fo:font-size=\"9pt\"/></style:style>",
	           c->kind == CH_BAR ? " chart:axis-position=\"end\"" : round ? " chart:reverse-direction=\"true\"" : "");   /* (a pie, clockwise) */
	zip_put(z, "<style:style style:name=\"grid\" style:family=\"chart\"><style:graphic-properties svg:stroke-color=\"#d6d6d6\"/></style:style>"
	           "<style:style style:name=\"bare\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties fo:font-size=\"9pt\"/></style:style>");
	for (int i = 0; i < c->n; i++) {
		uint32_t co = chart_color(&c->s[i], i) & 0xffffff;
		zip_printf(z, "<style:style style:name=\"s%d\" style:family=\"chart\"><style:chart-properties", i);
		if (c->labels)
			zip_printf(z, " chart:data-label-number=\"%s\"", round ? "percentage" : "value");
		if (xy || (c->kind == CH_LINE && c->points))
			zip_put(z, " chart:symbol-type=\"named-symbol\" chart:symbol-name=\"circle\" chart:symbol-width=\"0.08in\" chart:symbol-height=\"0.08in\"");
		else if (c->kind == CH_LINE)
			zip_put(z, " chart:symbol-type=\"none\"");
		zip_printf(z, "/><style:graphic-properties draw:stroke=\"%s\" svg:stroke-width=\"0.03in\" svg:stroke-color=\"#%06x\" draw:fill=\"solid\" draw:fill-color=\"#%06x\"/></style:style>", c->kind == CH_LINE ? "solid" : "none", co, co);
	}
	int points = c->n && round ? (c->s[0].vals.q.r1 - c->s[0].vals.q.r0 + 1) * (c->s[0].vals.q.c1 - c->s[0].vals.q.c0 + 1) : 0;
	points = points > 60 ? 60 : points;
	for (int j = 0; j < points; j++)
		zip_printf(z, "<style:style style:name=\"p%d\" style:family=\"chart\"><style:graphic-properties draw:fill=\"solid\" draw:fill-color=\"#%06x\"/></style:style>", j, chart_color(NULL, j) & 0xffffff);
	zip_printf(z, "</office:automatic-styles><office:body><office:chart><chart:chart svg:width=\"%.4fin\" svg:height=\"%.4fin\" xlink:href=\"..\" xlink:type=\"simple\" chart:class=\"%s\" chart:style-name=\"box\">", c->w / 96.0, c->h / 96.0, classes[c->kind]);
	if (c->title && *c->title)
		zip_put(z, "<chart:title chart:style-name=\"head\"><text:p>"), zip_text(z, c->title, strlen(c->title)), zip_put(z, "</text:p></chart:title>");
	if (c->legend)
		zip_printf(z, "<chart:legend chart:legend-position=\"%s\" chart:style-name=\"bare\"/>", c->legend == CH_BELOW ? "bottom" : c->legend == CH_ABOVE ? "top" : "end");
	zip_put(z, "<chart:plot-area chart:style-name=\"plot\"");
	if (c->n && real(b, &c->s[0].name) + real(b, &c->s[0].cats))
		zip_printf(z, " chart:data-source-has-labels=\"%s\"", real(b, &c->s[0].name) ? real(b, &c->s[0].cats) ? "both" : "row" : "column");
	zip_put(z, ">");
	for (int i = 0; i < 2; i++) {
		const char *t = i ? c->yname : c->xname;
		zip_printf(z, "<chart:axis chart:dimension=\"%s\" chart:name=\"primary-%s\" chart:style-name=\"%s\">", i ? "y" : "x", i ? "y" : "x", i ? "ay" : "ax");
		if (t && *t && !round)
			zip_printf(z, "<chart:title chart:style-name=\"%s\"><text:p>", (c->kind == CH_BAR) == i ? "foot" : "side"), zip_text(z, t, strlen(t)), zip_put(z, "</text:p></chart:title>");
		if (!i && c->n && !xy && real(b, &c->s[0].cats))
			zip_put(z, "<chart:categories table:cell-range-address=\""), place_out(z, b, &c->s[0].cats, 1), zip_put(z, "\"/>");
		if (c->grid && !round && (i || xy))
			zip_put(z, "<chart:grid chart:style-name=\"grid\" chart:class=\"major\"/>");
		zip_put(z, "</chart:axis>");
	}
	for (int i = 0; i < c->n; i++) {
		const Series *s = &c->s[i];
		if (!real(b, &s->vals))
			continue;
		zip_printf(z, "<chart:series chart:style-name=\"s%d\" chart:class=\"%s\" chart:values-cell-range-address=\"", i, classes[c->kind == CH_RING ? CH_PIE : c->kind]), place_out(z, b, &s->vals, 1)   /* (a ring's series are a pie's) */, zip_put(z, "\"");
		if (real(b, &s->name))
			zip_put(z, " chart:label-cell-address=\""), place_out(z, b, &s->name, 1), zip_put(z, "\"");
		zip_put(z, ">");
		if (xy && real(b, &s->cats))
			zip_put(z, "<chart:domain table:cell-range-address=\""), place_out(z, b, &s->cats, 1), zip_put(z, "\"/>");
		for (int j = 0; !i && j < points; j++)
			zip_printf(z, "<chart:data-point chart:style-name=\"p%d\"/>", j);
		if (!(round && !i))
			zip_printf(z, "<chart:data-point chart:repeated=\"%d\"/>", (s->vals.q.r1 - s->vals.q.r0 + 1) * (s->vals.q.c1 - s->vals.q.c0 + 1));
		zip_put(z, "</chart:series>");
	}
	zip_put(z, "<chart:wall chart:style-name=\"bare\"/></chart:plot-area></chart:chart></office:chart></office:body></office:document-content>");
}

/* the ranges it reads, for .ods's link to them */
void chart_ranges_ods(const Book *b, ZipOut *z, const Chart *c)
{
	int some = 0;
	for (int i = 0; i < c->n; i++)
		for (int k = 0; k < 3; k++) {
			const Place *p = k == 0 ? &c->s[i].name : k == 1 ? &c->s[i].cats : &c->s[i].vals;
			if (!real(b, p) || (k == 1 && i))
				continue;
			if (some++)
				zip_put(z, " ");
			place_out(z, b, p, 1);
		}
}

/* PowerPoint's files, written (.pptx): a master, its layouts and a theme for each design that's used, and each slide's shapes
 * with all they need said in them. */
#include "../../common/i18n.h"
#include "../../common/version.h"
#include "../works/plotfile.h"
#include "deckfile.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define E(v) lround((v) * 12700)
#define NS "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\""
#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define EMPTY_TREE "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"

typedef struct { Deck *d; ZipOut *z; char *rel; size_t nrel, crel; int rels, id; int *pic; int link[4000]; uint32_t word[4000]; int nlink; const ChartDoc **chart; int nchart, put; } Out;   /* (pic: each picture's relation in this part; link: each address's; chart: all there are, in the order they're met, put of them so far) */

static const char *const kinds[LAY_KINDS] = {"title", "obj", "twoObj", "titleOnly", "blank"};

/* ---- a part's relations, gathered as it's written ---- */

static void rel_begin(Out *o)
{
	o->nrel = 0, o->rels = 0, o->nlink = 0;
	memset(o->pic, 0, ((size_t)o->d->pool->npic + 1) * sizeof *o->pic);
}

static void rel_text(Out *o, const char *s)
{
	size_t n = strlen(s);
	if (o->nrel + n + 1 > o->crel && !(o->rel = realloc(o->rel, o->crel = (o->nrel + n + 256) * 2)))
		abort();
	memcpy(o->rel + o->nrel, s, n + 1), o->nrel += n;
}

static int rel_add(Out *o, const char *kind, const char *to, int outside)
{
	char t[400];
	snprintf(t, sizeof t, "<Relationship Id=\"rId%d\" Type=\"" REL "%s\" Target=\"", ++o->rels, kind);
	rel_text(o, t);
	for (const char *s = to; *s; s++) {
		char c[2] = {*s, 0};
		rel_text(o, *s == '&' ? "&amp;" : *s == '<' ? "&lt;" : *s == '"' ? "&quot;" : c);
	}
	rel_text(o, outside ? "\" TargetMode=\"External\"/>" : "\"/>");
	return o->rels;
}

static void rel_end(Out *o, const char *name)
{
	zip_begin(o->z, name, 1);
	zip_put(o->z, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
	if (o->nrel)
		zip_write(o->z, o->rel, o->nrel);
	zip_put(o->z, "</Relationships>");
}

static int pic_rel(Out *o, int pic)
{
	char t[64];
	if (!o->pic[pic]) {
		snprintf(t, sizeof t, "../media/image%d.%s", pic, o->d->pool->pic[pic - 1].kind);
		o->pic[pic] = rel_add(o, "image", t, 0);
	}
	return o->pic[pic];
}

static int link_rel(Out *o, uint32_t word)
{
	for (int i = 0; i < o->nlink; i++)
		if (o->word[i] == word)
			return o->link[i];
	if (o->nlink == 4000)
		return 0;
	o->word[o->nlink] = word;
	const char *to = o->d->pool->word[word];
	int slide = link_goes(o->d, to, 0);
	char t[64];
	snprintf(t, sizeof t, "../slides/slide%d.xml", slide + 1);
	return o->link[o->nlink++] = slide >= 0 ? rel_add(o, "slide", t, 0) : rel_add(o, "hyperlink", to, 1);
}

/* what a click does: an address, a slide, or one that's found as it's shown (the next one...); nothing, when it's to a slide
 * that isn't there any more */
static void click(Out *o, uint32_t word)
{
	const char *to = word ? o->d->pool->word[word] : "";
	for (int i = 0; i < JUMPS; i++)
		if (!strcmp(to, jumps[i].to)) {
			zip_printf(o->z, "<a:hlinkClick r:id=\"\" action=\"ppaction://hlinkshowjump?jump=%s\"/>", jumps[i].pptx);
			return;
		}
	int slide = !strncmp(to, "#slide-", 7), r = !*to || (slide && link_goes(o->d, to, 0) < 0) ? 0 : link_rel(o, word);
	if (r)
		zip_printf(o->z, "<a:hlinkClick r:id=\"rId%d\"%s/>", r, slide ? " action=\"ppaction://hlinksldjump\"" : "");
}

/* ---- paint ---- */

static void color(Out *o, uint32_t c, int clear)
{
	c = c == AUTO_COLOR ? 0 : c;
	if (clear)
		zip_printf(o->z, "<a:srgbClr val=\"%06X\"><a:alpha val=\"%d\"/></a:srgbClr>", c, (100 - clear) * 1000);
	else
		zip_printf(o->z, "<a:srgbClr val=\"%06X\"/>", c);
}

static void paint(Out *o, const Paint *f)
{
	ZipOut *z = o->z;
	switch (f->kind) {
	case PAINT_NONE: zip_put(z, "<a:noFill/>"); break;
	case PAINT_SOLID: zip_put(z, "<a:solidFill>"), color(o, f->c, f->clear), zip_put(z, "</a:solidFill>"); break;
	case PAINT_PIC: zip_printf(z, "<a:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>", pic_rel(o, f->pic)); break;
	default:
		zip_put(z, "<a:gradFill rotWithShape=\"1\"><a:gsLst>");
		for (int i = 0; i < f->nstop; i++)
			zip_printf(z, "<a:gs pos=\"%d\">", f->stop[i].at * 1000), color(o, f->stop[i].c, f->clear), zip_put(z, "</a:gs>");
		zip_put(z, "</a:gsLst>");
		if (f->kind == PAINT_SHADE)
			zip_printf(z, "<a:lin ang=\"%d\" scaled=\"0\"/>", ((f->angle % 360 + 360) % 360) * 60000);
		else
			zip_put(z, "<a:path path=\"rect\"><a:fillToRect l=\"50000\" t=\"50000\" r=\"50000\" b=\"50000\"/></a:path>");
		zip_put(z, "</a:gradFill>");
	}
}

/* ---- text ---- */

static void look(Out *o, const Look *l, const char *tag)
{
	ZipOut *z = o->z;
	zip_printf(z, "<a:%s lang=\"%s\" sz=\"%d\" b=\"%d\" i=\"%d\"", tag, "en-US", l->size * 50, (l->flags & L_BOLD) != 0, (l->flags & L_ITALIC) != 0);
	zip_printf(z, " u=\"%s\" strike=\"%s\"", l->flags & L_UNDER ? "sng" : "none", l->flags & L_STRIKE ? "sngStrike" : "noStrike");
	if (l->flags & (L_CAPS | L_SMALL))
		zip_printf(z, " cap=\"%s\"", l->flags & L_CAPS ? "all" : "small");
	if (l->flags & (L_SUP | L_SUB))
		zip_printf(z, " baseline=\"%d\"", l->flags & L_SUP ? 30000 : -25000);
	zip_put(z, " dirty=\"0\"><a:solidFill>"), color(o, l->color, 0), zip_put(z, "</a:solidFill>");
	if (l->back != AUTO_COLOR)
		zip_put(z, "<a:highlight>"), color(o, l->back, 0), zip_put(z, "</a:highlight>");
	static const char *const for_[] = {"latin", "cs"};
	for (int i = 0; i < 2; i++)
		zip_printf(z, "<a:%s typeface=\"", for_[i]), zip_text(z, l->font, strlen(l->font)), zip_put(z, "\"/>");
	if (strcmp(tag, "endParaRPr"))
		click(o, l->link);
	zip_printf(z, "</a:%s>", tag);
}

static void spaces(Out *o, const Set *s)
{
	ZipOut *z = o->z;
	if (s->spacing == SP_EXACT || s->spacing == SP_LEAST)
		zip_printf(z, "<a:lnSpc><a:spcPts val=\"%d\"/></a:lnSpc>", s->line * 5);
	else
		zip_printf(z, "<a:lnSpc><a:spcPct val=\"%ld\"/></a:lnSpc>", lround(s->line * 100000.0 / 240));
	zip_printf(z, "<a:spcBef><a:spcPts val=\"%d\"/></a:spcBef><a:spcAft><a:spcPts val=\"%d\"/></a:spcAft>", s->before * 5, s->after * 5);
}

static void setting(Out *o, const Set *s, const char *tag, const Look *defaults)
{
	static const char *const al[] = {"l", "ctr", "r", "just"}, *const from_right[] = {"r", "ctr", "l", "just"}, *const nums[] = {"", "arabic", "alphaLc", "alphaUc", "romanLc", "romanUc"}, *const tk[] = {"l", "ctr", "r", "dec"};
	ZipOut *z = o->z;
	zip_printf(z, "<a:%s marL=\"%ld\" marR=\"%ld\" indent=\"%ld\" algn=\"%s\" rtl=\"%d\"", tag, lround(s->left * 635.0), lround(s->right * 635.0), lround(s->first * 635.0), s->rtl ? from_right[s->align & 3] : al[s->align & 3], s->rtl != 0);
	if (!strcmp(tag, "pPr"))
		zip_printf(z, " lvl=\"%d\"", s->level);
	zip_put(z, ">"), spaces(o, s);
	const ListLevel *v = s->list && s->list <= o->d->pool->nlist ? &o->d->pool->list[s->list - 1].lv[s->level] : NULL;
	if (!v || v->kind == N_NOTHING)
		zip_put(z, "<a:buNone/>");
	else if (v->kind == N_BULLET)
		zip_put(z, "<a:buFont typeface=\"Arial\"/><a:buChar char=\""), zip_text(z, v->text, strlen(v->text)), zip_put(z, "\"/>");
	else {
		size_t n = strlen(v->text);
		zip_put(z, "<a:buFont typeface=\"+mj-lt\"/>");
		zip_printf(z, "<a:buAutoNum type=\"%s%s\"", nums[v->kind], n && v->text[n - 1] == ')' ? "ParenR" : n && v->text[n - 1] == '.' ? "Period" : v->kind == N_DECIMAL ? "Plain" : "Period");
		if (v->from > 1)
			zip_printf(z, " startAt=\"%d\"", v->from);
		zip_put(z, "/>");
	}
	if (s->ntab) {
		zip_put(z, "<a:tabLst>");
		for (int i = 0; i < s->ntab; i++)
			zip_printf(z, "<a:tab pos=\"%ld\" algn=\"%s\"/>", lround(s->tab[i].at * 635.0), tk[s->tab[i].kind & 3]);
		zip_put(z, "</a:tabLst>");
	}
	if (defaults)
		look(o, defaults, "defRPr");
	zip_printf(z, "</a:%s>", tag);
}

static void paragraph(Out *o, const Para *p)
{
	ZipOut *z = o->z;
	const Doc *d = o->d->pool;
	zip_put(z, "<a:p>"), setting(o, &d->set[p->set], "pPr", NULL);
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		int e = p->run[r].end;
		while (a < e) {
			if (p->t[a] == '\n') {
				zip_put(z, "<a:br>"), look(o, l, "rPr"), zip_put(z, "</a:br>"), a++;
				continue;
			}
			if (l->field && !strncmp(p->t + a, OBJECT, 3)) {
				char t[256];
				if (l->field != FIELD_PAGE && l->field != FIELD_DATE) {   /* (it has none of the others: what it says now) */
					field_text(d, l->field, 0, t, sizeof t);
					if (*t)
						zip_put(z, "<a:r>"), look(o, l, "rPr"), zip_put(z, "<a:t>"), zip_text(z, t, strlen(t)), zip_put(z, "</a:t></a:r>");
					a += 3;
					continue;
				}
				static const char *const id[] = {"{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}", "{5BCAD085-E8A6-8845-BD4E-CB4CCA059FC4}"};
				int page = l->field == FIELD_PAGE;
				field_text(d, l->field, 0, t, sizeof t);
				zip_printf(z, "<a:fld id=\"%s\" type=\"%s\">", id[!page], page ? "slidenum" : "datetime1"), look(o, l, "rPr");
				zip_put(z, "<a:t>"), zip_text(z, page ? "\xe2\x80\xb9#\xe2\x80\xba" : t, strlen(page ? "\xe2\x80\xb9#\xe2\x80\xba" : t)), zip_put(z, "</a:t></a:fld>"), a += 3;
				continue;
			}
			int k = a;
			while (k < e && p->t[k] != '\n')
				k++;
			zip_put(z, "<a:r>"), look(o, l, "rPr"), zip_put(z, "<a:t>"), zip_text(z, p->t + a, (size_t)(k - a)), zip_put(z, "</a:t></a:r>");
			a = k;
		}
	}
	look(o, &d->look[p->nrun ? p->run[p->nrun - 1].look : p->look], "endParaRPr");
	zip_put(z, "</a:p>");
}

static void body(Out *o, const Shape *s, const char *tag)
{
	static const char *const an[] = {"t", "ctr", "b"};
	ZipOut *z = o->z;
	zip_printf(z, "<%s><a:bodyPr wrap=\"%s\" lIns=\"%ld\" tIns=\"%ld\" rIns=\"%ld\" bIns=\"%ld\" rtlCol=\"0\" anchor=\"%s\">", tag, s->wrap ? "square" : "none", E(s->in[0]), E(s->in[1]), E(s->in[2]), E(s->in[3]), an[s->valign > 2 ? 0 : s->valign]);
	if (s->fit == FIT_SHRINK) {
		static TextLay t;
		text_lay(o->d, s, 0, &t);
		if (t.k < 0.999)
			zip_printf(z, "<a:normAutofit fontScale=\"%ld\" lnSpcReduction=\"0\"/>", lround(t.k * 100000));
		else
			zip_put(z, "<a:normAutofit/>");
	} else
		zip_put(z, s->fit == FIT_GROW ? "<a:spAutoFit/>" : "<a:noAutofit/>");
	zip_put(z, "</a:bodyPr><a:lstStyle/>");
	for (int i = 0; i < s->text.n; i++)
		paragraph(o, &s->text.p[i]);
	if (!s->text.n)
		zip_put(z, "<a:p><a:endParaRPr lang=\"en-US\"/></a:p>");
	zip_printf(z, "</%s>", tag);
}

/* ---- shapes ---- */

static void place(Out *o, const Shape *s, const char *tag)
{
	zip_printf(o->z, "<%s", tag);
	if (fabs(s->turn) > 0.001)
		zip_printf(o->z, " rot=\"%ld\"", lround(s->turn * 60000));
	if (s->flipx)
		zip_put(o->z, " flipH=\"1\"");
	if (s->flipy)
		zip_put(o->z, " flipV=\"1\"");
	zip_printf(o->z, "><a:off x=\"%ld\" y=\"%ld\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></%s>", E(s->x), E(s->y), E(s->w), E(s->h), tag);
}

static void geometry(Out *o, const Shape *s)
{
	ZipOut *z = o->z;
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

static void outline(Out *o, const Shape *s)
{
	static const char *const tips[] = {"none", "triangle", "arrow", "oval", "diamond"};
	ZipOut *z = o->z;
	if (s->line == AUTO_COLOR) {
		zip_put(z, "<a:ln><a:noFill/></a:ln>");
		return;
	}
	zip_printf(z, "<a:ln w=\"%ld\"><a:solidFill>", E(s->line_w)), color(o, s->line, 0), zip_put(z, "</a:solidFill>");
	if (s->dash)
		zip_printf(z, "<a:prstDash val=\"%s\"/>", s->dash == 2 ? "sysDot" : "dash");
	if (s->kind == SH_LINE)
		zip_printf(z, "<a:headEnd type=\"%s\"/><a:tailEnd type=\"%s\"/>", tips[s->tip0 > 4 ? 0 : s->tip0], tips[s->tip1 > 4 ? 0 : s->tip1]);
	zip_put(z, "</a:ln>");
}

static void named(Out *o, const Shape *s, const char *other)
{
	char t[96];
	int id = ++o->id;
	if (*s->name)
		snprintf(t, sizeof t, "%s", s->name);
	else
		snprintf(t, sizeof t, "%s %d", other, id);
	zip_printf(o->z, "<p:cNvPr id=\"%d\" name=\"", id), zip_text(o->z, t, strlen(t));
	if (s->alt)
		zip_put(o->z, "\" descr=\""), zip_text(o->z, s->alt, strlen(s->alt));
	zip_put(o->z, "\">"), click(o, s->link), zip_put(o->z, "</p:cNvPr>");
}

static void table(Out *o, const Shape *s)
{
	static const char *const an[] = {"t", "ctr", "b"}, *const side[] = {"lnL", "lnR", "lnT", "lnB"};
	ZipOut *z = o->z;
	const Table *t = s->table;
	zip_put(z, "<p:graphicFrame><p:nvGraphicFramePr>"), named(o, s, "Table"), zip_put(z, "<p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr><p:nvPr/></p:nvGraphicFramePr>");
	place(o, s, "p:xfrm");
	zip_printf(z, "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr%s><a:tableStyleId>{2D5ABB26-0587-4C30-8999-92F81FD0307C}</a:tableStyleId></a:tblPr><a:tblGrid>", t->head ? " firstRow=\"1\"" : "");
	for (int c = 0; c < t->cols; c++)
		zip_printf(z, "<a:gridCol w=\"%ld\"/>", lround(t->width[c] * 635.0));
	zip_put(z, "</a:tblGrid>");
	double *row = malloc((size_t)t->rows * sizeof *row);
	if (!row)
		abort();
	table_heights(o->d, s, 0, row);
	int i = 0;
	for (int r = 0; r < t->rows; r++) {
		zip_printf(z, "<a:tr h=\"%ld\">", E(row[r]));
		for (int c = 0; c < t->cols; c++) {
			const CellLook *l = cell_of(t, r, c);
			zip_put(z, "<a:tc");
			if (l->gone) {   /* (which way it's covered: from the left, from above, or both) */
				int left = 0, above = 0;
				for (int a = r; a >= 0; a--)
					for (int b = c; b >= 0; b--) {
						const CellLook *q = cell_of(t, a, b);
						if (!q->gone && a + q->down > r && b + q->across > c)
							left = b < c, above = a < r;
					}
				if (left)
					zip_put(z, " hMerge=\"1\"");
				if (above)
					zip_put(z, " vMerge=\"1\"");
			}
			if (!l->gone && l->across > 1)
				zip_printf(z, " gridSpan=\"%d\"", l->across);
			if (!l->gone && l->down > 1)
				zip_printf(z, " rowSpan=\"%d\"", l->down);
			zip_put(z, "><a:txBody><a:bodyPr/><a:lstStyle/>");
			int some = 0;
			for (; i < s->text.n && s->text.p[i].row == r && s->text.p[i].col == c; i++)
				paragraph(o, &s->text.p[i]), some = 1;
			if (!some)
				zip_put(z, "<a:p><a:endParaRPr lang=\"en-US\"/></a:p>");
			zip_printf(z, "</a:txBody><a:tcPr marL=\"%ld\" marR=\"%ld\" anchor=\"%s\">", lround(t->pad * 635.0), lround(t->pad * 635.0), an[l->valign > 2 ? 0 : l->valign]);
			for (int k = 0; k < 4; k++)
				if (t->line)
					zip_printf(z, "<a:%s w=\"%ld\"><a:solidFill>", side[k], E(t->line / 8.0)), color(o, t->color, 0), zip_printf(z, "</a:solidFill></a:%s>", side[k]);
			Paint f = l->fill == AUTO_COLOR ? (Paint){0} : paint_solid(l->fill);
			paint(o, &f);
			zip_put(z, "</a:tcPr></a:tc>");
		}
		zip_put(z, "</a:tr>");
	}
	free(row);
	zip_put(z, "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>");
}

/* ---- charts: their own parts, or made of what they show, with a workbook to change them by, when they're ours or came from another kind of file ---- */

static void chart_name(char *t, size_t n, const ChartDoc *c, int num, int k)   /* (a part's, within ppt/) */
{
	const char *ext = k ? strrchr(c->part[k].name, '.') : ".xml";
	if (k)
		snprintf(t, n, "%.60s/chart%d_%d%.12s", c->part[k].dir, num, k, ext ? ext : ".bin");
	else
		snprintf(t, n, "charts/chart%d.xml", num);
}

static void charts_met(Out *o, const Shape *s, int n)
{
	for (int i = 0; i < n; i++)
		if (s[i].chart) {
			if (!(o->chart = realloc(o->chart, (size_t)(o->nchart + 1) * sizeof *o->chart)))
				abort();
			o->chart[o->nchart++] = s[i].chart;
		}
}

static void chart_types(Out *o)
{
	char t[120];
	for (int i = 0; i < o->nchart; i++) {
		const ChartDoc *c = o->chart[i];
		for (int k = 0; k < (c->from == DECK_PPTX ? c->npart : 1); k++) {
			chart_name(t, sizeof t, c, i + 1, k), zip_printf(o->z, "<Override PartName=\"/ppt/%s\" ContentType=\"", t);
			const char *type = k ? c->part[k].type : "application/vnd.openxmlformats-officedocument.drawingml.chart+xml";
			zip_text(o->z, type, strlen(type)), zip_put(o->z, "\"/>");
		}
		if (c->from != DECK_PPTX)
			zip_printf(o->z, "<Override PartName=\"/ppt/embeddings/chart%d_1.xlsx\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet\"/>", i + 1);
	}
}

static void chart_parts(Out *o)
{
	char t[120], to[140];
	for (int i = 0; i < o->nchart; i++) {
		const ChartDoc *c = o->chart[i];
		if (c->from != DECK_PPTX) {
			snprintf(t, sizeof t, "ppt/charts/chart%d.xml", i + 1), zip_begin(o->z, t, 1), plot_out_xml(o->z, &c->plot, "rId1");
			snprintf(t, sizeof t, "ppt/charts/_rels/chart%d.xml.rels", i + 1), zip_begin(o->z, t, 1);
			zip_printf(o->z, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL "package\" Target=\"../embeddings/chart%d_1.xlsx\"/></Relationships>", i + 1);
			snprintf(t, sizeof t, "ppt/embeddings/chart%d_1.xlsx", i + 1), zip_begin(o->z, t, 0), plot_book(o->z, &c->plot);
			continue;
		}
		for (int k = 0; k < c->npart; k++) {
			const ChartPart *p = &c->part[k];
			chart_name(t, sizeof t, c, i + 1, k);
			snprintf(to, sizeof to, "ppt/%s", t), zip_begin(o->z, to, 1), zip_write(o->z, p->data, p->n);
			if (!p->nlink)
				continue;
			const char *base = strrchr(to, '/') + 1;
			char rels[200];
			snprintf(rels, sizeof rels, "%.*s_rels/%s.rels", (int)(base - to), to, base), zip_begin(o->z, rels, 1);
			zip_put(o->z, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
			for (int j = 0; j < p->nlink; j++) {   /* (by the names it has for them itself) */
				const ChartLink *l = &p->link[j];
				zip_put(o->z, "<Relationship Id=\""), zip_text(o->z, l->id, strlen(l->id)), zip_put(o->z, "\" Type=\""), zip_text(o->z, l->kind, strlen(l->kind)), zip_put(o->z, "\" Target=\"");
				if (l->part < 0)
					zip_text(o->z, l->to, strlen(l->to)), zip_put(o->z, "\" TargetMode=\"External\"/>");
				else
					chart_name(t, sizeof t, c, i + 1, l->part), zip_printf(o->z, "../%s\"/>", t);
			}
			zip_put(o->z, "</Relationships>");
		}
	}
}

static void chart(Out *o, const Shape *s)
{
	char t[60];
	ZipOut *z = o->z;
	zip_put(z, "<p:graphicFrame><p:nvGraphicFramePr>"), named(o, s, "Chart"), zip_put(z, "<p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>");
	place(o, s, "p:xfrm");
	snprintf(t, sizeof t, "../charts/chart%d.xml", ++o->put);
	zip_printf(z, "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/chart\"><c:chart xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" r:id=\"rId%d\"/></a:graphicData></a:graphic></p:graphicFrame>", rel_add(o, "chart", t, 0));
}

static void shape(Out *o, const Shape *s, int first, int idx)
{
	static const char *const ph[] = {"", "title", "subTitle", "", "dt", "ftr", "sldNum"};
	ZipOut *z = o->z;
	if (s->kind == SH_TABLE) {
		table(o, s);
		return;
	}
	if (s->kind == SH_CHART) {
		chart(o, s);
		return;
	}
	if (s->kind == SH_PIC) {
		static const char *const side[] = {"l", "t", "r", "b"};
		if (!s->pic)
			return;
		zip_put(z, "<p:pic><p:nvPicPr>"), named(o, s, "Picture"), zip_put(z, "<p:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr><p:nvPr/></p:nvPicPr>");
		zip_printf(z, "<p:blipFill><a:blip r:embed=\"rId%d\"/><a:srcRect", pic_rel(o, s->pic));
		for (int i = 0; i < 4; i++)
			if (fabsf(s->crop[i]) > 1e-5f)
				zip_printf(z, " %s=\"%ld\"", side[i], lround(s->crop[i] * 100000));
		zip_put(z, "/><a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr>");
	} else if (s->kind == SH_LINE)
		zip_put(z, "<p:cxnSp><p:nvCxnSpPr>"), named(o, s, "Line"), zip_put(z, "<p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr><p:spPr>");
	else {
		zip_put(z, "<p:sp><p:nvSpPr>"), named(o, s, s->hold ? "Text" : "Shape");
		zip_put(z, s->hold ? "<p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr>" : "<p:cNvSpPr/><p:nvPr>");
		if (s->hold == HOLD_BODY)
			zip_printf(z, "<p:ph idx=\"%d\"/>", idx);
		else if (s->hold)
			zip_printf(z, "<p:ph type=\"%s\"%s/>", s->hold == HOLD_TITLE && first ? "ctrTitle" : ph[s->hold > 6 ? 0 : s->hold], s->hold == HOLD_SUBTITLE ? " idx=\"1\"" : s->hold == HOLD_DATE ? " sz=\"half\" idx=\"10\"" : s->hold == HOLD_FOOTER ? " sz=\"quarter\" idx=\"11\"" : s->hold == HOLD_NUMBER ? " sz=\"quarter\" idx=\"12\"" : "");
		zip_put(z, "</p:nvPr></p:nvSpPr><p:spPr>");
	}
	place(o, s, "a:xfrm"), geometry(o, s);
	if (s->kind != SH_PIC)
		paint(o, s->kind == SH_LINE ? &(Paint){0} : &s->fill);
	outline(o, s);
	if (s->shadow)
		zip_put(z, "<a:effectLst><a:outerShdw blurRad=\"25400\" dist=\"53882\" dir=\"2700000\" algn=\"tl\" rotWithShape=\"0\"><a:prstClr val=\"black\"><a:alpha val=\"35000\"/></a:prstClr></a:outerShdw></a:effectLst>");
	zip_put(z, "</p:spPr>");
	if (s->kind == SH_SHAPE)
		body(o, s, "p:txBody");
	zip_put(z, s->kind == SH_PIC ? "</p:pic>" : s->kind == SH_LINE ? "</p:cxnSp>" : "</p:sp>");
}

static void shapes(Out *o, const Shape *s, int n, int first)
{
	int b = 1;
	for (int i = 0; i < n; i++)
		shape(o, &s[i], first, s[i].hold == HOLD_BODY ? b++ : 0);
}

static void back(Out *o, const Paint *f)
{
	if (f->kind)
		zip_put(o->z, "<p:bg><p:bgPr>"), paint(o, f), zip_put(o->z, "<a:effectLst/></p:bgPr></p:bg>");
}

/* ---- the theme, the master and the layouts of a design ---- */

static void theme(Out *o, const char *part, const char *name, const uint32_t *c, const char *head, const char *text)
{
	static const char *const n[C_COLORS] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
	ZipOut *z = o->z;
	zip_begin(z, part, 1);
	zip_put(z, HEAD "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\""), zip_text(z, name, strlen(name)), zip_put(z, "\"><a:themeElements><a:clrScheme name=\""), zip_text(z, name, strlen(name)), zip_put(z, "\">");
	for (int i = 0; i < C_COLORS; i++)
		zip_printf(z, "<a:%s><a:srgbClr val=\"%06X\"/></a:%s>", n[i], c[i] & 0xffffff, n[i]);
	zip_put(z, "</a:clrScheme><a:fontScheme name=\"Deskpad\"><a:majorFont><a:latin typeface=\""), zip_text(z, head, strlen(head)), zip_put(z, "\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:majorFont><a:minorFont><a:latin typeface=\""), zip_text(z, text, strlen(text));
	zip_put(z, "\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:minorFont></a:fontScheme><a:fmtScheme name=\"Deskpad\"><a:fillStyleLst>");
#define THREE(t) t t t
	zip_put(z, THREE("<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>") "</a:fillStyleLst><a:lnStyleLst>");
	for (int i = 1; i < 4; i++)
		zip_printf(z, "<a:ln w=\"%d\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln>", i * 6350);
	zip_put(z, "</a:lnStyleLst><a:effectStyleLst>" THREE("<a:effectStyle><a:effectLst/></a:effectStyle>") "</a:effectStyleLst><a:bgFillStyleLst>" THREE("<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>") "</a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>");
}

static void holder(Out *o, const Design *g, int hold, int first, const double *r, int idx, const char *says)   /* (a place for a slide's text) */
{
	Shape s = shape_new(SH_SHAPE, r[0], r[1], r[2], r[3]);
	s.hold = (uint8_t)hold, s.fit = FIT_SHRINK, s.valign = hold == HOLD_TITLE ? first ? 2 : 1 : 0;
	Para *p = text_push(&s.text);
	para_free(p), *p = hold_para(o->d, g, hold, first);
	para_add(p, says, (int)strlen(says), p->look);
	shape(o, &s, first, idx);
	shape_free(&s);
}

static void master(Out *o, int g, int num)
{
	static const char *const names[LAY_KINDS] = {"Title Slide", "Title and Content", "Two Content", "Title Only", "Blank"};
	const Design *k = &o->d->design[g];
	ZipOut *z = o->z;
	char t[120], tl[64];
	int lays[LAY_KINDS];
	const char *title = "Click to edit Master title style", *words = "Click to edit Master text styles";
	snprintf(t, sizeof t, "ppt/theme/theme%d.xml", num);
	theme(o, t, k->name, k->color, k->head, k->body);
	rel_begin(o);
	for (int i = 0; i < LAY_KINDS; i++)
		snprintf(t, sizeof t, "../slideLayouts/slideLayout%d.xml", (num - 1) * LAY_KINDS + i + 1), lays[i] = rel_add(o, "slideLayout", t, 0);
	snprintf(tl, sizeof tl, "../theme/theme%d.xml", num), rel_add(o, "theme", tl, 0);
	snprintf(t, sizeof t, "ppt/slideMasters/slideMaster%d.xml", num), zip_begin(z, t, 1);
	o->id = 1;
	zip_put(z, HEAD "<p:sldMaster " NS "><p:cSld>"), back(o, &k->back), zip_put(z, "<p:spTree>" EMPTY_TREE);
	shapes(o, k->s, k->n, 0);
	holder(o, k, HOLD_TITLE, 0, k->at[2], 0, title);
	{   /* (the master's text is of the kind "body", by its name) */
		Shape s = shape_new(SH_SHAPE, k->at[3][0], k->at[3][1], k->at[3][2], k->at[3][3]);
		s.fit = FIT_SHRINK;
		Para *p = text_push(&s.text);
		para_free(p), *p = hold_para(o->d, k, HOLD_BODY, 0), para_add(p, words, (int)strlen(words), p->look);
		zip_put(z, "<p:sp><p:nvSpPr>"), named(o, &s, "Text"), zip_put(z, "<p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr><p:spPr>");
		place(o, &s, "a:xfrm"), geometry(o, &s), zip_put(z, "</p:spPr>"), body(o, &s, "p:txBody"), zip_put(z, "</p:sp>");
		shape_free(&s);
	}
	zip_put(z, "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/><p:sldLayoutIdLst>");
	for (int i = 0; i < LAY_KINDS; i++)
		zip_printf(z, "<p:sldLayoutId id=\"%u\" r:id=\"rId%d\"/>", 2147483648u + (unsigned)((num - 1) * (LAY_KINDS + 1) + i + 1), lays[i]);
	zip_put(z, "</p:sldLayoutIdLst><p:txStyles><p:titleStyle>");
	Para q = hold_para(o->d, k, HOLD_TITLE, 0);
	setting(o, &o->d->pool->set[q.set], "lvl1pPr", &o->d->pool->look[q.look]), para_free(&q);
	zip_put(z, "</p:titleStyle><p:bodyStyle>");
	q = hold_para(o->d, k, HOLD_BODY, 0);
	Look l = o->d->pool->look[q.look];
	Set s = o->d->pool->set[q.set];
	para_free(&q);
	for (int i = 0; i < 9; i++) {
		Look v = l;
		char tag[24];
		v.size = (uint16_t)(l.size * level_part[i] / 100), level_set(o->d, &s, i, N_BULLET), snprintf(tag, sizeof tag, "lvl%dpPr", i + 1);
		setting(o, &s, tag, &v);
	}
	zip_put(z, "</p:bodyStyle><p:otherStyle/></p:txStyles></p:sldMaster>");
	snprintf(t, sizeof t, "ppt/slideMasters/_rels/slideMaster%d.xml.rels", num), rel_end(o, t);
	double two[2][4], gap = o->d->w * 0.02;
	memcpy(two[0], k->at[3], sizeof two[0]), memcpy(two[1], k->at[3], sizeof two[1]);
	two[0][2] = two[1][2] = (k->at[3][2] - gap) / 2, two[1][0] = k->at[3][0] + two[0][2] + gap;
	for (int i = 0; i < LAY_KINDS; i++) {
		int n = (num - 1) * LAY_KINDS + i + 1;
		rel_begin(o), snprintf(t, sizeof t, "../slideMasters/slideMaster%d.xml", num), rel_add(o, "slideMaster", t, 0);
		snprintf(t, sizeof t, "ppt/slideLayouts/slideLayout%d.xml", n), zip_begin(z, t, 1), o->id = 1;
		zip_printf(z, HEAD "<p:sldLayout " NS " type=\"%s\" preserve=\"1\"><p:cSld name=\"%s\"><p:spTree>" EMPTY_TREE, kinds[i], names[i]);
		if (i != LAY_EMPTY)
			holder(o, k, HOLD_TITLE, i == LAY_TITLE, k->at[i == LAY_TITLE ? 0 : 2], 0, title);
		if (i == LAY_TITLE)
			holder(o, k, HOLD_SUBTITLE, 1, k->at[1], 1, "Click to edit Master subtitle style");
		if (i == LAY_CONTENT)
			holder(o, k, HOLD_BODY, 0, k->at[3], 1, words);
		if (i == LAY_TWO)
			holder(o, k, HOLD_BODY, 0, two[0], 1, words), holder(o, k, HOLD_BODY, 0, two[1], 2, words);
		zip_put(z, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>");
		snprintf(t, sizeof t, "ppt/slideLayouts/_rels/slideLayout%d.xml.rels", n), rel_end(o, t);
	}
}

static void transition(Out *o, const Slide *s)
{
	static const char *const how[] = {"", "<p:fade/>", "<p:push dir=\"l\"/>", "<p:wipe dir=\"r\"/>", "<p:cover dir=\"l\"/>", "<p:split orient=\"vert\" dir=\"out\"/>"};
	if (!s->trans && s->stay <= 0)
		return;
	const char *spd = s->secs > 1.1f ? "slow" : s->secs > 0.6f ? "med" : "fast";
	char adv[48] = "";
	if (s->stay > 0)
		snprintf(adv, sizeof adv, " advTm=\"%ld\"", lround(s->stay * 1000));
	zip_printf(o->z, "<mc:AlternateContent xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\"><mc:Choice xmlns:p14=\"http://schemas.microsoft.com/office/powerpoint/2010/main\" Requires=\"p14\"><p:transition spd=\"%s\" p14:dur=\"%ld\"%s>%s</p:transition></mc:Choice><mc:Fallback><p:transition spd=\"%s\"%s>%s</p:transition></mc:Fallback></mc:AlternateContent>",
	           spd, lround(s->secs * 1000), adv, how[s->trans], spd, adv, how[s->trans]);
}

static int has_notes(const Slide *s)
{
	for (int i = 0; i < s->notes.n; i++)
		if (s->notes.p[i].n)
			return 1;
	return 0;
}

int pptx_save(Deck *d, const char *path)
{
	char t[160], now[32];
	time_t clock = time(NULL);
	int *num = calloc((size_t)d->ndesign + 1, sizeof *num), masters = 0, notes = 0;
	Out o = {.d = d, .pic = calloc((size_t)d->pool->npic + 1, sizeof *o.pic)};
	if (!num || !o.pic)
		abort();
	if (!(o.z = zip_make(path))) {
		free(num), free(o.pic);
		return -1;
	}
	ZipOut *z = o.z;
	for (int i = 0; i < d->n; i++) {
		if (!num[d->slide[i]->design])
			num[d->slide[i]->design] = ++masters;
		notes |= has_notes(d->slide[i]);
	}
	for (int i = 0; i < d->ndesign; i++)
		if (num[i])
			charts_met(&o, d->design[i].s, d->design[i].n);
	for (int i = 0; i < d->n; i++)
		charts_met(&o, d->slide[i]->s, d->slide[i]->n);
	strftime(now, sizeof now, "%Y-%m-%dT%H:%M:%SZ", gmtime(&clock));
	zip_begin(z, "[Content_Types].xml", 1);
	zip_put(z, HEAD "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	           PIC_TYPES);
#define P "application/vnd.openxmlformats-officedocument.presentationml."
	zip_put(z, "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"" P "presentation.main+xml\"/><Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/><Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>");
	for (int i = 1; i <= masters + notes; i++)
		zip_printf(z, "<Override PartName=\"/ppt/theme/theme%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.theme+xml\"/>", i);
	for (int i = 1; i <= masters; i++)
		zip_printf(z, "<Override PartName=\"/ppt/slideMasters/slideMaster%d.xml\" ContentType=\"" P "slideMaster+xml\"/>", i);
	for (int i = 1; i <= masters * LAY_KINDS; i++)
		zip_printf(z, "<Override PartName=\"/ppt/slideLayouts/slideLayout%d.xml\" ContentType=\"" P "slideLayout+xml\"/>", i);
	for (int i = 0; i < d->n; i++) {
		zip_printf(z, "<Override PartName=\"/ppt/slides/slide%d.xml\" ContentType=\"" P "slide+xml\"/>", i + 1);
		if (has_notes(d->slide[i]))
			zip_printf(z, "<Override PartName=\"/ppt/notesSlides/notesSlide%d.xml\" ContentType=\"" P "notesSlide+xml\"/>", i + 1);
	}
	if (notes)
		zip_put(z, "<Override PartName=\"/ppt/notesMasters/notesMaster1.xml\" ContentType=\"" P "notesMaster+xml\"/>");
	chart_types(&o), zip_put(z, "</Types>");
	zip_begin(z, "_rels/.rels", 1);
	zip_put(z, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL "officeDocument\" Target=\"ppt/presentation.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/><Relationship Id=\"rId3\" Type=\"" REL "extended-properties\" Target=\"docProps/app.xml\"/></Relationships>");
	zip_begin(z, "docProps/core.xml", 1);
	zip_put(z, HEAD "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>");
	zip_text(z, d->title, strlen(d->title)), zip_printf(z, "</dc:title><dcterms:modified xsi:type=\"dcterms:W3CDTF\">%s</dcterms:modified></cp:coreProperties>", now);
	zip_begin(z, "docProps/app.xml", 1);
	zip_put(z, HEAD "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>Deskpad Show " DESKPAD_VERSION "</Application></Properties>");
	/* the presentation */
	rel_begin(&o);
	int m0 = 0, s0 = 0, n0 = 0;
	for (int i = 1; i <= masters; i++) {
		snprintf(t, sizeof t, "slideMasters/slideMaster%d.xml", i);
		int r = rel_add(&o, "slideMaster", t, 0);
		m0 = m0 ? m0 : r;
	}
	for (int i = 1; i <= d->n; i++) {
		snprintf(t, sizeof t, "slides/slide%d.xml", i);
		int r = rel_add(&o, "slide", t, 0);
		s0 = s0 ? s0 : r;
	}
	if (notes)
		n0 = rel_add(&o, "notesMaster", "notesMasters/notesMaster1.xml", 0);
	rel_add(&o, "theme", "theme/theme1.xml", 0);
	zip_begin(z, "ppt/presentation.xml", 1);
	zip_put(z, HEAD "<p:presentation " NS " saveSubsetFonts=\"1\"><p:sldMasterIdLst>");
	for (int i = 0; i < masters; i++)
		zip_printf(z, "<p:sldMasterId id=\"%u\" r:id=\"rId%d\"/>", 2147483648u + (unsigned)(i * (LAY_KINDS + 1)), m0 + i);
	zip_put(z, "</p:sldMasterIdLst>");
	if (notes)
		zip_printf(z, "<p:notesMasterIdLst><p:notesMasterId r:id=\"rId%d\"/></p:notesMasterIdLst>", n0);
	zip_put(z, "<p:sldIdLst>");
	for (int i = 0; i < d->n; i++)
		zip_printf(z, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 256 + i, s0 + i);
	zip_printf(z, "</p:sldIdLst><p:sldSz cx=\"%ld\" cy=\"%ld\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/></p:presentation>", E(d->w), E(d->h));
	rel_end(&o, "ppt/_rels/presentation.xml.rels");
	for (int i = 0; i < d->ndesign; i++)
		if (num[i])
			master(&o, i, num[i]);
	if (notes) {
		const Design *g = &d->design[d->slide[0]->design];
		static const uint32_t plain[C_COLORS] = {0, 0xffffff, 0x44546a, 0xe7e6e6, 0x4472c4, 0xed7d31, 0xa5a5a5, 0xffc000, 0x5b9bd5, 0x70ad47, 0x0563c1, 0x954f72};
		snprintf(t, sizeof t, "ppt/theme/theme%d.xml", masters + 1), theme(&o, t, "Notes", plain, g->head, g->body);
		rel_begin(&o), snprintf(t, sizeof t, "../theme/theme%d.xml", masters + 1), rel_add(&o, "theme", t, 0);
		zip_begin(z, "ppt/notesMasters/notesMaster1.xml", 1);
		zip_put(z, HEAD "<p:notesMaster " NS "><p:cSld><p:bg><p:bgPr><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill><a:effectLst/></p:bgPr></p:bg><p:spTree>" EMPTY_TREE
		           "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\" idx=\"2\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"1143000\"/><a:ext cx=\"5486400\" cy=\"3086100\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr></p:sp>"
		           "<p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Notes\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" sz=\"quarter\" idx=\"3\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"4400550\"/><a:ext cx=\"5486400\" cy=\"3600450\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr><p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:rPr lang=\"en-US\"/><a:t>Notes</a:t></a:r></a:p></p:txBody></p:sp>"
		           "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/></p:notesMaster>");
		rel_end(&o, "ppt/notesMasters/_rels/notesMaster1.xml.rels");
	}
	for (int i = 0; i < d->n; i++) {
		const Slide *s = d->slide[i];
		int kind = s->layout < 0 || s->layout >= LAY_KINDS ? LAY_EMPTY : s->layout;
		rel_begin(&o);
		snprintf(t, sizeof t, "../slideLayouts/slideLayout%d.xml", (num[s->design] - 1) * LAY_KINDS + kind + 1), rel_add(&o, "slideLayout", t, 0);
		if (has_notes(s))
			snprintf(t, sizeof t, "../notesSlides/notesSlide%d.xml", i + 1), rel_add(&o, "notesSlide", t, 0);
		snprintf(t, sizeof t, "ppt/slides/slide%d.xml", i + 1), zip_begin(z, t, 1), o.id = 1;
		zip_printf(z, HEAD "<p:sld " NS "%s%s><p:cSld>", s->plain ? " showMasterSp=\"0\"" : "", s->hidden ? " show=\"0\"" : "");
		back(&o, &s->back), zip_put(z, "<p:spTree>" EMPTY_TREE), shapes(&o, s->s, s->n, kind == LAY_TITLE);
		zip_put(z, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr>"), transition(&o, s), zip_put(z, "</p:sld>");
		snprintf(t, sizeof t, "ppt/slides/_rels/slide%d.xml.rels", i + 1), rel_end(&o, t);
		if (!has_notes(s))
			continue;
		rel_begin(&o), rel_add(&o, "notesMaster", "../notesMasters/notesMaster1.xml", 0), snprintf(t, sizeof t, "../slides/slide%d.xml", i + 1), rel_add(&o, "slide", t, 0);
		snprintf(t, sizeof t, "ppt/notesSlides/notesSlide%d.xml", i + 1), zip_begin(z, t, 1);
		zip_put(z, HEAD "<p:notes " NS "><p:cSld><p:spTree>" EMPTY_TREE "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\"/></p:nvPr></p:nvSpPr><p:spPr/></p:sp><p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Notes\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/>");
		for (int k = 0; k < s->notes.n; k++)
			paragraph(&o, &s->notes.p[k]);
		zip_put(z, "</p:txBody></p:sp></p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:notes>");
		snprintf(t, sizeof t, "ppt/notesSlides/_rels/notesSlide%d.xml.rels", i + 1), rel_end(&o, t);
	}
	for (int i = 0; i < d->pool->npic; i++) {   /* (those that are on a slide or behind one) */
		int used = 0;
		for (int k = 0; k < d->n && !used; k++) {
			used = d->slide[k]->back.kind == PAINT_PIC && d->slide[k]->back.pic == i + 1;
			for (int j = 0; j < d->slide[k]->n && !used; j++)
				used = d->slide[k]->s[j].pic == i + 1 || (d->slide[k]->s[j].fill.kind == PAINT_PIC && d->slide[k]->s[j].fill.pic == i + 1);
		}
		for (int k = 0; k < d->ndesign && !used; k++) {
			used = num[k] && d->design[k].back.kind == PAINT_PIC && d->design[k].back.pic == i + 1;
			for (int j = 0; num[k] && j < d->design[k].n && !used; j++)
				used = d->design[k].s[j].pic == i + 1 || (d->design[k].s[j].fill.kind == PAINT_PIC && d->design[k].s[j].fill.pic == i + 1);
		}
		if (!used)
			continue;
		snprintf(t, sizeof t, "ppt/media/image%d.%s", i + 1, d->pool->pic[i].kind), zip_begin(z, t, 0);
		zip_write(z, d->pool->pic[i].data, d->pool->pic[i].n);
	}
	chart_parts(&o);
	free(num), free(o.pic), free(o.rel), free(o.chart);
	return zip_make_end(z);
}
